#include "DxConditions.h"
#include "Common.h"
#include "Digital.h"
#if defined(ATS_ADC1_MOD) && defined(ATS_LOCAL_FM_LAB)
#include "DigitalEngine.h"
#endif
#include "DxStations.h"
#include "DxHfActivity.h"
#include "DxSolar.h"
#include "InternetRadio.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <algorithm>
#include <ctime>
#include <memory>

namespace dx {
namespace {

constexpr unsigned BodyLimit = 8192;
constexpr uint32_t LegacyCacheVersion = 0x44584132;
constexpr uint32_t PreviousCacheVersion = 0x44584133;
constexpr uint32_t CacheVersion = 0x44584134;
constexpr unsigned Hours = 24;
constexpr unsigned Samples = 12;
struct Sample {
  uint32_t utc;
  float value;
};
struct Reading {
  uint32_t version{}, kind{}, fetched{}, measured{}, secondTime{}, checksum{};
  int32_t latitude{}, longitude{};
  float values[12]{};
  uint32_t firstHour{}, firstDay{};
  float temperature[Hours]{}, precipitation[Hours]{};
  float windDirection = NAN, gust = NAN, pressure = NAN;
  Sample history[3][Samples]{};
  Sample ssn{}, wind{}, bz{};
  uint32_t xrayTime{}, scaleTime{};
  char xray[8]{};
  uint8_t scales[3]{};
};
constexpr size_t LegacySize = offsetof(Reading, firstHour);
constexpr size_t PreviousSize = offsetof(Reading, ssn);
Reading current[2], download;
Location weatherLocation;
Location hfLocation;
bool weather = true;
std::atomic<int> worker{0};
std::atomic<bool> cancel{false};
std::atomic<unsigned> hfAuto{0};
std::atomic<bool> hfAutoLoaded{false};
const char *messages[2] = {"", ""};
uint32_t nextRequest[2]{};
unsigned failures[2]{};
enum class HfPage { Overview, Greyline, History, Activity, SpaceWeather };
HfPage hfPage = HfPage::Overview;
unsigned activityBand = 4;
bool greylineZoom;
uint32_t lastHfSuccessMs;
bool gotHfThisBoot;

bool inRange(double number, double minimum, double maximum)
{
  return std::isfinite(number) && number >= minimum && number <= maximum;
}

bool boundedJson(const char *text)
{
  int depth = 0;
  bool quoted = false, escaped = false;
  for(; *text; ++text)
  {
    if(quoted)
    {
      if(escaped) escaped = false;
      else if(*text == '\\') escaped = true;
      else if(*text == '"') quoted = false;
    }
    else if(*text == '"') quoted = true;
    else if(*text == '[' || *text == '{') { if(++depth > 12) return false; }
    else if(*text == ']' || *text == '}') { if(--depth < 0) return false; }
  }
  return !quoted && !depth;
}

bool readWeather(const char *text, Reading &result)
{
  if(!boundedJson(text)) return false;
  std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(cJSON_ParseWithOpts(text, nullptr, true), cJSON_Delete);
  const cJSON *now = cJSON_GetObjectItemCaseSensitive(json.get(), "current");
  const cJSON *daily = cJSON_GetObjectItemCaseSensitive(json.get(), "daily");
  auto number = [](const cJSON *entry) { return cJSON_IsNumber(entry) ? entry->valuedouble : NAN; };
  const auto timestamp = number(cJSON_GetObjectItemCaseSensitive(now, "time"));
  if(!inRange(timestamp, 1577836800, UINT32_MAX)) return false;
  result.measured = timestamp;
  const char *fields[] = {"temperature_2m", "precipitation", "wind_speed_10m"};
  constexpr float low[] = {-100, 0, 0}, high[] = {75, 1000, 600};
  for(unsigned i = 0; i < 3; ++i)
  {
    const auto value = number(cJSON_GetObjectItemCaseSensitive(now, fields[i]));
    if(!inRange(value, low[i], high[i])) return false;
    result.values[i] = value;
  }
  const char *forecast[] = {"temperature_2m_min", "temperature_2m_max", "precipitation_probability_max"};
  for(unsigned column = 0; column < 3; ++column)
  {
    const auto *days = cJSON_GetObjectItemCaseSensitive(daily, forecast[column]);
    for(unsigned day = 0; day < 3; ++day)
    {
      const auto value = number(cJSON_GetArrayItem(days, day));
      if(!inRange(value, column < 2 ? -100 : 0, column < 2 ? 75 : 100)) return false;
      result.values[3 + day * 3 + column] = value;
    }
  }
  auto epoch = [&](const cJSON *item) -> uint32_t {
    const auto value = number(item);
    return inRange(value, 1577836800, UINT32_MAX) ? uint32_t(value) : 0;
  };
  result.firstDay = epoch(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(daily, "time"), 0));
  auto optional = [&](const char *name, double lo, double hi) {
    const auto value = number(cJSON_GetObjectItemCaseSensitive(now, name));
    return inRange(value, lo, hi) ? float(value) : NAN;
  };
  result.windDirection = optional("wind_direction_10m", 0, 360);
  result.gust = optional("wind_gusts_10m", 0, 600);
  result.pressure = optional("pressure_msl", 800, 1150);
  const auto *hourly = cJSON_GetObjectItemCaseSensitive(json.get(), "hourly");
  const auto *times = cJSON_GetObjectItemCaseSensitive(hourly, "time");
  const auto *temps = cJSON_GetObjectItemCaseSensitive(hourly, "temperature_2m");
  const auto *rain = cJSON_GetObjectItemCaseSensitive(hourly, "precipitation");
  result.firstHour = epoch(cJSON_GetArrayItem(times, 0));
  if(result.firstHour > UINT32_MAX - Hours * 3600) result.firstHour = 0;
  for(unsigned i = 0; i < Hours; ++i)
  {
    const auto timestampHour = epoch(cJSON_GetArrayItem(times, i));
    const auto temp = number(cJSON_GetArrayItem(temps, i));
    const auto amount = number(cJSON_GetArrayItem(rain, i));
    const bool matching = result.firstHour && timestampHour == result.firstHour + i * 3600;
    result.temperature[i] = matching && inRange(temp, -100, 75) ? float(temp) : NAN;
    result.precipitation[i] = matching && inRange(amount, 0, 1000) ? float(amount) : NAN;
  }
  return true;
}

int monthFrom(const char *name)
{
  static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  for(int m = 0; m < 12; ++m)
    if(!strncasecmp(months[m], name, 3)) return m + 1;
  return 0;
}

bool readHf(const char *text, Reading &result)
{
  int year, day, hhmm, solarDay, kDay, kTime;
  float sfi, a, kp;
  char issueMonth[10]{}, solarMonth[10]{}, kMonth[10]{};
  const char *issued = strstr(text, ":Issued:");
  const char *daily = strstr(text, "Solar-terrestrial indices for ");
  const char *solar = strstr(text, "Solar flux ");
  const char *geomagnetic = strstr(text, "The estimated planetary K-index");
  if(!issued || !daily || !solar || !geomagnetic ||
     sscanf(issued, ":Issued: %d %9s %d %d UTC", &year, issueMonth, &day, &hhmm) != 4 ||
     sscanf(daily, "Solar-terrestrial indices for %d %9s", &solarDay, solarMonth) != 2 ||
     sscanf(solar, "Solar flux %f and estimated planetary A-index %f", &sfi, &a) != 2 ||
     sscanf(geomagnetic, "The estimated planetary K-index at %d UTC on %d %9s was %f",
            &kTime, &kDay, kMonth, &kp) != 4) return false;
  const int baseMonth = monthFrom(issueMonth), sMonth = monthFrom(solarMonth), kMonthNumber = monthFrom(kMonth);
  uint32_t first, second, issue;
  if(!baseMonth || !sMonth || !kMonthNumber || !inRange(sfi, 50, 500) || !inRange(a, 0, 400) ||
     !inRange(kp, 0, 9) || !clockUTCDateTimeToEpoch(year, baseMonth, day, hhmm / 100, hhmm % 100, 0, &issue) ||
     !clockUTCDateTimeToEpoch(year - (sMonth > baseMonth), sMonth, solarDay, 0, 0, 0, &first) ||
     !clockUTCDateTimeToEpoch(year - (kMonthNumber > baseMonth), kMonthNumber, kDay, kTime / 100, kTime % 100, 0, &second) ||
     first > issue || second > issue || issue - first > 3 * 86400 || issue - second > 86400)
    return false;
  result.measured = first;
  result.secondTime = second;
  result.values[0] = sfi;
  result.values[1] = a;
  result.values[2] = kp;
  return true;
}

const char *cachePath(bool wx) { return wx ? "/dx-weather.bin" : "/dx-hf.bin"; }

bool validCache(Reading value, unsigned kind, size_t size)
{
  const uint32_t checksum = value.checksum;
  value.checksum = 0;
  const bool version = size == LegacySize ? value.version == LegacyCacheVersion :
    size == PreviousSize ? value.version == PreviousCacheVersion : value.version == CacheVersion;
  return version && value.kind == kind && value.fetched && value.measured &&
    checksum == crc32(0, reinterpret_cast<const uint8_t *>(&value), size);
}

void addSample(Sample (&series)[Samples], Sample value, bool replace = true)
{
  if(!value.utc || !std::isfinite(value.value)) return;
  for(unsigned i = 0; i < Samples; ++i)
  {
    if(series[i].utc == value.utc)
    {
      if(replace) series[i] = value;
      return;
    }
  }
  if(value.utc < series[0].utc) return;
  unsigned insert = 0;
  while(insert + 1 < Samples && series[insert + 1].utc < value.utc)
  {
    series[insert] = series[insert + 1];
    ++insert;
  }
  series[insert] = value;
}

uint32_t parseUtc(const char *text)
{
  if(!text || strlen(text) < 19 || strlen(text) > 20 || (text[10] != 'T' && text[10] != ' ') ||
     (text[19] && text[19] != 'Z')) return 0;
  int y, m, d, h, min, sec, end = 0;
  uint32_t utc;
  return sscanf(text, "%4d-%2d-%2d%*c%2d:%2d:%2d%n", &y, &m, &d, &h, &min, &sec, &end) == 6 &&
    end == 19 && clockUTCDateTimeToEpoch(y, m, d, h, min, sec, &utc) ? utc : 0;
}

const cJSON *field(const cJSON *object, const char *name)
{
  return cJSON_GetObjectItemCaseSensitive(object, name);
}

const char *stringField(const cJSON *object, const char *name)
{
  return cJSON_GetStringValue(field(object, name));
}

void readDaily(const char *body, Reading &data, bool solar)
{
  for(const char *line = body; line && *line; )
  {
    const char *end = strchr(line, '\n');
    const size_t size = end ? size_t(end - line) : strlen(line);
    if(size < 160 && size >= (solar ? 20u : 63u) && *line >= '0' && *line <= '9')
    {
      char row[160];
      memcpy(row, line, size);
      row[size] = 0;
      int year, month, day, value, ssn;
      uint32_t utc;
      if(sscanf(row, "%d %d %d", &year, &month, &day) == 3 &&
         clockUTCDateTimeToEpoch(year, month, day, 0, 0, 0, &utc))
      {
        if(solar && sscanf(row + 10, "%d %d", &value, &ssn) == 2)
        {
          if(inRange(value, 50, 500)) addSample(data.history[0], {utc, float(value)});
          if(inRange(ssn, 0, 1000) && utc >= data.ssn.utc) data.ssn = {utc, float(ssn)};
        }
        else if(!solar)
        {
          row[63] = 0; // Fixed-width NOAA column: estimated planetary daily A.
          if(sscanf(row + 56, "%d", &value) == 1 && inRange(value, 0, 400))
            addSample(data.history[1], {utc, float(value)});
        }
      }
    }
    line = end ? end + 1 : nullptr;
  }
}

enum class HfFeed { Kp, Solar, Geomagnetic, Wind, Bz, Xray, Scales };
struct Feed { HfFeed type; const char *url; };
constexpr Feed Feeds[] = {
  {HfFeed::Kp, "https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json"},
  {HfFeed::Solar, "https://services.swpc.noaa.gov/text/daily-solar-indices.txt"},
  {HfFeed::Geomagnetic, "https://services.swpc.noaa.gov/text/daily-geomagnetic-indices.txt"},
  {HfFeed::Wind, "https://services.swpc.noaa.gov/products/summary/solar-wind-speed.json"},
  {HfFeed::Bz, "https://services.swpc.noaa.gov/products/summary/solar-wind-mag-field.json"},
  {HfFeed::Xray, "https://services.swpc.noaa.gov/json/goes/primary/xray-flares-latest.json"},
  {HfFeed::Scales, "https://services.swpc.noaa.gov/products/noaa-scales.json"},
};

void readHfFeed(HfFeed feed, const char *body, Reading &data)
{
  if(feed == HfFeed::Solar || feed == HfFeed::Geomagnetic)
  {
    readDaily(body, data, feed == HfFeed::Solar);
    return;
  }
  if(!boundedJson(body)) return;
  std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(cJSON_ParseWithOpts(body, nullptr, true), cJSON_Delete);
  if(feed == HfFeed::Scales)
  {
    const auto *observed = field(json.get(), "0");
    const auto *date = stringField(observed, "DateStamp"), *time = stringField(observed, "TimeStamp");
    if(!date || !time || strlen(date) != 10 || strlen(time) != 8) return;
    char stamp[20];
    snprintf(stamp, sizeof(stamp), "%.10sT%.8s", date, time);
    uint8_t scales[3];
    constexpr const char *names[] = {"R", "S", "G"};
    for(unsigned i = 0; i < 3; ++i)
    {
      const auto *value = stringField(field(observed, names[i]), "Scale");
      scales[i] = value && *value >= '0' && *value <= '5' && !value[1] ? uint8_t(*value - '0') : 255;
    }
    if(const auto utc = parseUtc(stamp))
    {
      data.scaleTime = utc;
      memcpy(data.scales, scales, sizeof(scales));
    }
    return;
  }
  const cJSON *row = nullptr;
  cJSON_ArrayForEach(row, json.get())
  {
    const auto utc = parseUtc(stringField(row, "time_tag"));
    if(!utc) continue;
    if(feed == HfFeed::Xray)
    {
      const auto *value = stringField(row, "current_class");
      if(value && *value && strchr("ABCMX", *value) && strlen(value) < sizeof(data.xray) &&
         strspn(value + 1, "0123456789.") == strlen(value) - 1 && utc >= data.xrayTime)
      {
        strlcpy(data.xray, value, sizeof(data.xray));
        data.xrayTime = utc;
      }
      continue;
    }
    const bool kp = feed == HfFeed::Kp;
    const bool wind = feed == HfFeed::Wind;
    const auto *reading = field(row, kp ? "Kp" : wind ? "proton_speed" : "bz_gsm");
    if(!cJSON_IsNumber(reading)) continue;
    const auto value = reading->valuedouble;
    if(kp)
    {
      const auto *stations = field(row, "station_count");
      if(cJSON_IsNumber(stations) && stations->valueint > 0 && inRange(value, 0, 9))
        addSample(data.history[2], {utc, float(value)});
    }
    else if(inRange(value, wind ? 100 : -200, wind ? 3000 : 200))
    {
      auto &target = wind ? data.wind : data.bz;
      if(utc >= target.utc) target = {utc, float(value)};
    }
  }
}

void mergeHf(Reading &value, const Reading &previous)
{
  for(unsigned i = 0; i < 3; ++i)
  {
    for(const auto sample : previous.history[i]) addSample(value.history[i], sample, false);
    addSample(value.history[i], {i == 2 ? previous.secondTime : previous.measured, previous.values[i]}, false);
    addSample(value.history[i], {i == 2 ? value.secondTime : value.measured, value.values[i]}, false);
  }
  if(value.ssn.utc < previous.ssn.utc) value.ssn = previous.ssn;
  if(value.wind.utc < previous.wind.utc) value.wind = previous.wind;
  if(value.bz.utc < previous.bz.utc) value.bz = previous.bz;
  if(value.xrayTime < previous.xrayTime)
  {
    value.xrayTime = previous.xrayTime;
    memcpy(value.xray, previous.xray, sizeof(value.xray));
  }
  if(value.scaleTime < previous.scaleTime)
  {
    value.scaleTime = previous.scaleTime;
    memcpy(value.scales, previous.scales, sizeof(value.scales));
  }
}

bool fetch(const char *url, char *buffer, uint32_t started)
{
  if(cancel || millis() - started >= 24000) return false;
  esp_http_client_config_t config{};
  config.url = url;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.timeout_ms = 3000;
  config.disable_auto_redirect = true;
  const auto client = esp_http_client_init(&config);
  if(!client) return false;
  size_t used = 0;
  bool complete = false;
  if(esp_http_client_open(client, 0) == ESP_OK && !cancel)
  {
    const auto declared = esp_http_client_fetch_headers(client);
    if(declared <= BodyLimit && esp_http_client_get_status_code(client) == 200)
    {
      while(!cancel && millis() - started < 24000 && used <= BodyLimit)
      {
        const int count = esp_http_client_read(client, buffer + used, BodyLimit + 1 - used);
        if(count <= 0) break;
        used += count;
        if(esp_http_client_is_complete_data_received(client)) break;
      }
      complete = !cancel && used > 0 && used <= BodyLimit &&
                 esp_http_client_is_complete_data_received(client);
    }
  }
  esp_http_client_cleanup(client);
  if(complete) buffer[used] = 0;
  return complete;
}

void downloadConditions(void *argument)
{
  const bool wx = argument != nullptr;
  char url[460];
  if(wx)
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,precipitation,wind_speed_10m,wind_direction_10m,wind_gusts_10m,pressure_msl"
             "&daily=temperature_2m_min,temperature_2m_max,precipitation_probability_max"
             "&hourly=temperature_2m,precipitation&forecast_hours=24&forecast_days=3&timezone=GMT&timeformat=unixtime",
             weatherLocation.latitude / 1e6, weatherLocation.longitude / 1e6);
  else strlcpy(url, "https://services.swpc.noaa.gov/text/wwv.txt", sizeof(url));
  auto buffer = static_cast<char *>(heap_caps_malloc(BodyLimit + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  bool ok = false;
  if(buffer)
  {
    const uint32_t started = millis();
    if(fetch(url, buffer, started)) ok = wx ? readWeather(buffer, download) : readHf(buffer, download);
    if(ok && !wx)
      for(const auto &feed : Feeds)
        if(fetch(feed.url, buffer, started)) readHfFeed(feed.type, buffer, download);
    heap_caps_free(buffer);
  }
  ok = ok && !cancel;
  if(ok)
  {
    if(wx)
    {
      download.latitude = weatherLocation.latitude;
      download.longitude = weatherLocation.longitude;
    }
    download.fetched = time(nullptr);
  }
  worker = cancel ? 4 : ok ? 2 : 3;
  vTaskDelete(nullptr);
}

} // namespace

bool conditionsBusy() { return worker.load() == 1; }

void cancelConditions()
{
  if(conditionsBusy()) cancel = true;
}

unsigned hfAutoMinutes()
{
  if(!hfAutoLoaded)
  {
    Preferences prefs;
    if(prefs.begin("dx", true, STORAGE_PARTITION))
    {
      const auto minutes = prefs.getUShort("HfPeriod", 0);
      hfAuto = minutes >= 15 && minutes <= 240 ? minutes : 0;
    }
    hfAutoLoaded = true;
  }
  return hfAuto;
}

bool setHfAuto(unsigned minutes)
{
  if(minutes && (minutes < 15 || minutes > 240)) return false;
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Preferences prefs;
  if(!prefs.begin("dx", false, STORAGE_PARTITION) || !prefs.putUShort("HfPeriod", minutes)) return false;
  hfAuto = minutes;
  hfAutoLoaded = true;
  return true;
}

void rotateConditions(int amount)
{
  if(!weather)
    hfPage = HfPage((int(hfPage) + amount % 5 + 5) % 5);
}

void adjustConditions(int amount)
{
  if(weather) return;
  if(hfPage == HfPage::Activity)
    activityBand = (int(activityBand) + amount % int(HfBandCount) + int(HfBandCount)) % int(HfBandCount);
  else if(hfPage == HfPage::Greyline && amount) greylineZoom = !greylineZoom;
}

void openConditions(bool wx)
{
  weather = wx;
  if(!wx)
  {
    hfLocation = home();
    hfPage = HfPage::Overview;
    hfAutoMinutes();
  }
  const unsigned kind = !wx;
  if(!current[kind].fetched && diskAvailable())
  {
    auto file = LittleFS.open(cachePath(wx), "r");
    if(file && (file.size() == sizeof(Reading) || file.size() == PreviousSize || file.size() == LegacySize))
    {
      Reading value{};
      const auto size = file.size();
      if(file.read(reinterpret_cast<uint8_t *>(&value), size) == size && validCache(value, kind, size))
        current[kind] = value;
    }
  }
}

static bool receiverBusy()
{
  if(etmActive()) return true;
#ifdef ATS_UNIVERSAL
  if(internetRadio::busy()) return true;
#endif
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return true;
#endif
#if defined(ATS_ADC1_MOD) && defined(ATS_LOCAL_FM_LAB)
  if(!digital::idle()) return true;
#elif defined(ATS_ADC1_MOD)
  if(digitalRunning()) return true;
#endif
  return false;
}

void refreshConditions()
{
  const unsigned kind = !weather;
  auto &message = messages[kind];
  if(conditionsBusy()) { cancelConditions(); message = "Cancelling"; return; }
  if(worker.load()) { message = "Pending cache"; return; }
  if(WiFi.status() != WL_CONNECTED) { message = "Connect Wi-Fi first"; return; }
  if(!clockAvailable()) { message = "Set UTC before HTTPS"; return; }
  if(receiverBusy()) { message = "Receiver busy"; return; }
  if(nextRequest[kind] && int32_t(millis() - nextRequest[kind]) < 0)
    { message = "Wait before retry"; return; }
  if(weather)
  {
    weatherLocation = home();
    if(!weatherLocation.valid()) { message = "Set location on DX web page"; return; }
  }
  download = {};
  download.version = CacheVersion;
  download.kind = kind;
  cancel = false;
  worker = 1;
  message = "Downloading";
  if(xTaskCreate(downloadConditions, "dx-https", 6144, weather ? &weatherLocation : nullptr, 1, nullptr) != pdPASS)
  {
    worker = 0;
    message = "No memory for HTTPS";
  }
}

bool conditionsTick(bool visible)
{
  const auto state = worker.load();
  if(state == 1)
  {
    if(!visible || WiFi.status() != WL_CONNECTED || !clockAvailable() || receiverBusy()) cancelConditions();
    return false;
  }
  static time_t lastMinute = -1;
  if(!state)
  {
    const time_t minute = clockAvailable() ? time(nullptr) / 60 : -1;
    const bool redraw = visible && lastMinute != minute;
    lastMinute = minute;
    const uint32_t interval = hfAuto.load() * 60000u;
    if(!visible || weather || !interval || WiFi.status() != WL_CONNECTED || !clockAvailable() || receiverBusy())
      return redraw;
    const uint32_t now = millis();
    const auto age = time(nullptr) - current[1].fetched;
    if((nextRequest[1] && int32_t(now - nextRequest[1]) < 0) ||
       (gotHfThisBoot && now - lastHfSuccessMs < interval) ||
       (current[1].fetched && age >= 0 && age < interval / 1000)) return redraw;
    refreshConditions();
    return true;
  }
  const auto kind = download.kind;
  auto &message = messages[kind];
  if(state == 2 && !cancel && (kind == 0 || (download.secondTime <= download.fetched &&
      download.secondTime >= current[kind].secondTime && download.measured >= current[kind].measured)))
  {
#ifdef ATS_LOCAL_FM_LAB
    internetRadio::FlashWriteGuard flash;
    if(!flash) return false;
#endif
    if(receiverBusy()) return false;
    if(kind == 1)
    {
      mergeHf(download, current[kind]);
      gotHfThisBoot = true;
      lastHfSuccessMs = millis();
    }
    download.checksum = 0;
    download.checksum = crc32(0, reinterpret_cast<const uint8_t *>(&download), sizeof(download));
    current[kind] = download;
    failures[kind] = 0;
    message = "Updated";
    if(diskAvailable())
    {
      auto file = LittleFS.open("/dx-conditions.tmp", "w");
      const bool written = file && file.write(reinterpret_cast<const uint8_t *>(&download), sizeof(download)) == sizeof(download);
      file.close();
      if(!written || !LittleFS.rename("/dx-conditions.tmp", cachePath(!kind)))
      {
        message = "Cache write failed";
        LittleFS.remove("/dx-conditions.tmp");
      }
    }
  }
  else if(state == 4 || cancel) message = "Cancelled";
  else
  {
    if(failures[kind] < 4) ++failures[kind];
    message = state == 2 ? "NOAA data out of date" : "Download failed";
  }
  nextRequest[kind] = millis() + (30000u << failures[kind]);
  worker = 0;
  return visible;
}

namespace {

void label(const char *text, int x, int y, uint16_t color, const lgfx::IFont *font = FONT_DEFAULT)
{
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(color);
  spr.drawString(text, x, y, font);
}

void stamp(char *text, size_t size, uint32_t epoch, const char *format)
{
  const time_t time = epoch;
  struct tm utc{};
  if(epoch && gmtime_r(&time, &utc)) strftime(text, size, format, &utc);
  else strlcpy(text, "--", size);
}

void drawWeatherChart(const Reading &data)
{
  constexpr int Left = 9, Right = 195, Top = 78, Bottom = 130;
  float lo = INFINITY, hi = -INFINITY, rainMax = 0;
  bool haveRain = false;
  for(unsigned i = 0; i < Hours; ++i)
  {
    if(std::isfinite(data.temperature[i]))
    {
      lo = std::min(lo, data.temperature[i]);
      hi = std::max(hi, data.temperature[i]);
    }
    if(std::isfinite(data.precipitation[i]))
    {
      haveRain = true;
      rainMax = std::max(rainMax, data.precipitation[i]);
    }
  }
  if(!data.firstHour || (!std::isfinite(lo) && !haveRain))
  {
    label("Hourly forecast unavailable", Left, 100, TH.text_muted);
    return;
  }
  char text[38];
  if(std::isfinite(lo))
  {
    snprintf(text, sizeof(text), "Temp %.0f..%.0f C", lo, hi);
    label(text, Left, 65, TFT_YELLOW);
  }
  if(haveRain)
  {
    snprintf(text, sizeof(text), "Precip %.1f mm", rainMax);
    label(text, 101, 65, TFT_CYAN);
  }
  spr.drawRect(Left, Top, Right - Left + 1, Bottom - Top + 1, TH.menu_border);
  const float span = std::max(1.0f, hi - lo);
  int previousY = -1, previousX = 0;
  for(unsigned i = 0; i < Hours; ++i)
  {
    const int x = Left + 4 + i * (Right - Left - 8) / (Hours - 1);
    if(haveRain && !std::isfinite(data.precipitation[i]))
      spr.drawFastHLine(x - 2, Bottom - 2, 5, TH.text_muted);
    if(std::isfinite(data.precipitation[i]) && rainMax > 0)
    {
      const int height = lroundf(data.precipitation[i] / rainMax * (Bottom - Top - 4));
      if(height) spr.fillRect(x - 2, Bottom - height, 5, height, 0x0496);
    }
  }
  for(unsigned i = 0; i < Hours; ++i)
  {
    const int x = Left + 4 + i * (Right - Left - 8) / (Hours - 1);
    if(!std::isfinite(data.temperature[i])) { previousY = -1; continue; }
    const int y = Bottom - 4 - lroundf((data.temperature[i] - lo) / span * (Bottom - Top - 8));
    if(previousY >= 0) spr.drawLine(previousX, previousY, x, y, TFT_YELLOW);
    spr.fillCircle(x, y, 1, TFT_YELLOW);
    previousX = x;
    previousY = y;
  }
  stamp(text, sizeof(text), data.firstHour, "%d %b %H:%MZ");
  label(text, Left, 134, TH.text_muted);
  stamp(text, sizeof(text), data.firstHour + (Hours - 1) * 3600, "%d %b %H:%MZ");
  label(text, 132, 134, TH.text_muted);
}

void drawWeather(const Reading &data)
{
  const auto *v = data.values;
  char text[60];
  snprintf(text, sizeof(text), "%.1f C   %.1f mm", v[0], v[1]);
  label(text, 9, 29, TH.text, FONT_SMALL);
  stamp(text, sizeof(text), data.measured, "%H:%MZ");
  label(text, 157, 36, TH.text_muted);
  snprintf(text, sizeof(text), "Wind %.0f km/h", v[2]);
  if(std::isfinite(data.windDirection))
  {
    const char *const compass[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    const auto offset = strlen(text);
    snprintf(text + offset, sizeof(text) - offset, " %s", compass[lroundf(data.windDirection / 45) % 8]);
  }
  if(std::isfinite(data.gust))
  {
    const auto offset = strlen(text);
    snprintf(text + offset, sizeof(text) - offset, "   Gust %.0f", data.gust);
  }
  label(text, 9, 47, TH.text);
  label("3-day forecast", 210, 30, TH.menu_hdr, FONT_SMALL);
  for(unsigned day = 0; day < 3; ++day)
  {
    const int y = 52 + day * 26;
    char date[14];
    if(data.firstDay) stamp(date, sizeof(date), data.firstDay + day * 86400, "%a %d %b");
    else snprintf(date, sizeof(date), "Day %u", day + 1);
    label(date, 210, y, TH.text_muted);
    snprintf(text, sizeof(text), "%.0f..%.0f C   %.0f%%", v[3 + day * 3], v[4 + day * 3], v[5 + day * 3]);
    label(text, 210, y + 10, TH.text);
  }
  if(std::isfinite(data.pressure))
  {
    snprintf(text, sizeof(text), "MSL %.0f hPa", data.pressure);
    label(text, 210, 133, TH.text_muted);
  }
  drawWeatherChart(data);
}

const char *age(uint32_t utc, uint32_t limit)
{
  if(!clockAvailable()) return "Age ?";
  if(!utc) return "No data";
  const auto elapsed = time(nullptr) - utc;
  if(elapsed < 0) return "Time mismatch";
  return elapsed > limit ? "Stale" : "Current";
}

void drawOverview(const Reading &data)
{
  char text[52], date[23];
  if(data.fetched)
  {
    snprintf(text, sizeof(text), "SFI %.0f     Kp %.2f     A %.0f", data.values[0], data.values[2], data.values[1]);
    label(text, 9, 29, TH.text, FONT_SMALL);
    stamp(date, sizeof(date), data.secondTime, "%d %b %H:%MZ");
    const bool current = clockAvailable() && time(nullptr) >= data.secondTime && time(nullptr) - data.secondTime <= 6 * 3600;
    const char *state = !current ? "Geomag unknown" : data.values[2] >= 5 ? "Geomag storm" :
                        data.values[2] >= 4 ? "Geomag active" : "Geomag below Kp 4";
    snprintf(text, sizeof(text), "%s | Kp %s (%s)", state, date, age(data.secondTime, 6 * 3600));
    label(text, 9, 49, TH.text);
    stamp(date, sizeof(date), data.measured, "%d %b UTC");
    snprintf(text, sizeof(text), "Daily SFI / A %s (%s)", date, age(data.measured, 3 * 86400));
    label(text, 9, 61, TH.text_muted);
  }
  else label("No cached NOAA measurements", 9, 34, TH.text);
  label("Band estimate / route model unavailable", 9, 79, TH.menu_hdr);
  for(unsigned i = 0; i < HfBandCount; ++i)
  {
    const int x = 9 + (i / 3) * 104, y = 94 + (i % 3) * 14;
    snprintf(text, sizeof(text), "%s  UNKNOWN", HfBands[i]);
    label(text, x, y, TH.text);
  }
}

void drawGreyline()
{
  const time_t now = time(nullptr);
  struct tm utc{};
  const bool valid = clockAvailable() && gmtime_r(&now, &utc);
  if(!valid)
  {
    drawWorldMap("Greyline / UTC unavailable", hfLocation, nullptr, greylineZoom);
    worldCaption("Set UTC to show day, twilight and night", "Turn: pages  Hold+turn: zoom  Click: back");
    return;
  }
  static time_t sunMinute = -1;
  static SolarPosition sun{};
  if(now / 60 != sunMinute)
  {
    sunMinute = now / 60;
    const int year = utc.tm_year + 1900;
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    sun = sunPosition(leap ? 366 : 365, utc.tm_yday, utc.tm_hour + utc.tm_min / 60.0);
  }
  drawWorldMap(greylineZoom && hfLocation.valid() ? "Greyline / QTH zoom" : "Greyline / UTC", hfLocation, &sun, greylineZoom);
  worldMarker({int32_t(sun.latitude * 1e6), int32_t(sun.longitude * 1e6)}, true);
  char text[53];
  if(!hfLocation.valid()) snprintf(text, sizeof(text), "%02d:%02dZ  Set QTH for sunrise/sunset", utc.tm_hour, utc.tm_min);
  else
  {
    const auto event = nextSolarEvent(hfLocation, sun);
    const auto elevation = std::asin(std::fmax(-1.0, std::fmin(1.0, solarSine(hfLocation, sun)))) / Degree;
    if(event.type == SolarEvent::Type::PolarDay || event.type == SolarEvent::Type::PolarNight)
      snprintf(text, sizeof(text), "%02d:%02dZ   QTH %s", utc.tm_hour, utc.tm_min,
               event.type == SolarEvent::Type::PolarDay ? "polar day" : "polar night");
    else
      snprintf(text, sizeof(text), "%02d:%02dZ  Sun %.0f deg  %s ~%uh%02um", utc.tm_hour, utc.tm_min, elevation,
               event.type == SolarEvent::Type::Rise ? "rise" : "set", event.minutes / 60, event.minutes % 60);
  }
  worldCaption(text, "Turn: pages  Hold+turn: zoom  Click: back");
}

void drawActivity()
{
  char text[57], date[23];
  const uint32_t now = clockAvailable() ? uint32_t(time(nullptr)) : 0;
  snprintf(text, sizeof(text), "%s FT8 / this boot", HfBands[activityBand]);
  label(text, 9, 29, TH.text, FONT_SMALL);
  label("Window    Heard   Calls    Monitoring    Best SNR", 9, 51, TH.text_muted);
  constexpr unsigned windows[] = {900, 3600, 86400};
  const char *const names[] = {"15 min", "60 min", "24 h"};
  HfActivitySummary day{};
  for(unsigned i = 0; i < 3; ++i)
  {
    const auto data = hfActivity(activityBand, now > windows[i] ? now - windows[i] : 0, now);
    if(i == 2) day = data;
    const int y = 67 + i * 15;
    if(!data.monitoredSeconds && !data.decodes)
      snprintf(text, sizeof(text), "%-9s %s", names[i], now ? "Not monitored" : "UTC unavailable");
    else
    {
      char snr[10] = "--";
      if(std::isfinite(data.snr)) snprintf(snr, sizeof(snr), "%+.0f dB", data.snr);
      snprintf(text, sizeof(text), "%-9s %5u   %5u   %5um%02us    %s", names[i], data.decodes, data.calls,
               data.monitoredSeconds / 60, data.monitoredSeconds % 60, snr);
    }
    label(text, 9, y, TH.text);
  }
  stamp(date, sizeof(date), day.last, "%d %b %H:%MZ");
  char path[13] = "--";
  if(std::isfinite(day.kilometres)) snprintf(path, sizeof(path), "%.0f km", day.kilometres);
  snprintf(text, sizeof(text), "Last %s  Max %s  No UTC %u", date, path, hfUndated(activityBand));
  label(text, 9, 116, TH.text);
  uint32_t etmTime;
  const auto count = etmLastCount(etmTime);
  stamp(date, sizeof(date), etmTime, "%d %b %H:%MZ");
  if(etmTime || count) snprintf(text, sizeof(text), "ETM / separate scan: %u hits @ %s", count, date);
  else strlcpy(text, "ETM / no saved scan", sizeof(text));
  label(text, 9, 130, TH.text_muted);
  label(hfActivityLimited() ? "Limited history | Hold+turn: band" : "Hold+turn: band  |  Zero means no decode", 9, 145, TH.text_muted);
}

void drawSpaceWeather(const Reading &data)
{
  char text[50], date[23], value[15];
  const char *const names[] = {"Sunspot number", "Wind speed", "Bz GSM", "GOES X-ray class", "NOAA scales (obs.)"};
  const char *const units[] = {"", " km/s", " nT"};
  const char *const hints[] = {"Daily SWPC count", "Solar wind proton speed", "Negative Bz points south", "Reported X-ray class", "R radio / S radiation / G geomag"};
  const Sample samples[] = {data.ssn, data.wind, data.bz, {data.xrayTime, 0}, {data.scaleTime, 0}};
  constexpr uint32_t limits[] = {3 * 86400, 1800, 1800, 3600, 3600};
  for(unsigned i = 0; i < 5; ++i)
  {
    const auto utc = samples[i].utc;
    const int y = 30 + 22 * i;
    label(names[i], 9, y, TH.menu_hdr);
    strlcpy(value, "--", sizeof(value));
    if(utc && i < 3) snprintf(value, sizeof(value), "%.0f%s", samples[i].value, units[i]);
    else if(utc && i == 3) strlcpy(value, data.xray, sizeof(value));
    else if(utc)
    {
      char scale[3];
      for(unsigned j = 0; j < 3; ++j) scale[j] = data.scales[j] <= 5 ? char('0' + data.scales[j]) : '-';
      snprintf(value, sizeof(value), "R%c S%c G%c", scale[0], scale[1], scale[2]);
    }
    label(value, 126, y, TH.text);
    stamp(date, sizeof(date), utc, "%d %b %H:%MZ");
    snprintf(text, sizeof(text), "%s %s", date, age(utc, limits[i]));
    label(text, 201, y, TH.text);
    label(hints[i], 9, y + 9, TH.text_muted);
  }
}

void drawHfHistory(const Reading &data)
{
  const char *const names[] = {"Solar flux (sfu)", "Planetary A", "Planetary Kp"};
  const uint16_t colors[] = {TFT_YELLOW, TFT_GREEN, TFT_CYAN};
  const uint32_t now = clockAvailable() ? uint32_t(time(nullptr)) : data.fetched;
  for(unsigned metric = 0; metric < 3; ++metric)
  {
    const bool kp = metric == 2;
    const uint32_t width = kp ? 86400 : 7 * 86400;
    const uint32_t start = now >= width ? now - width : 0;
    const int top = 29 + metric * 39, left = 128, right = 304, bottom = top + 21;
    char text[32];
    label(names[metric], 9, top, TH.text_muted);
    const auto &series = data.history[metric];
    const Sample latest = series[Samples - 1];
    if(latest.utc) snprintf(text, sizeof(text), kp ? "%.2f" : "%.0f", latest.value);
    else strlcpy(text, "--", sizeof(text));
    label(text, 9, top + 10, colors[metric], FONT_SMALL);
    stamp(text, sizeof(text), latest.utc, "%d %b %H:%MZ");
    label(text, 53, top + 15, TH.text);
    spr.drawRect(left, top, right - left + 1, bottom - top + 1, TH.menu_border);
    float hi = 1;
    for(const auto point : series)
      if(point.utc && point.utc >= start && point.utc <= now) hi = std::fmax(hi, point.value);
    if(kp) hi = 9;
    int prevX = 0, prevY = 0;
    const uint32_t gap = kp ? 3 * 3600 : 86400;
    uint32_t previousTime = 0;
    for(const auto point : series)
    {
      if(!point.utc || point.utc < start || point.utc > now || !std::isfinite(point.value)) continue;
      const int x = left + 3 + uint64_t(point.utc - start) * (right - left - 6) / width;
      const int y = bottom - 2 - lroundf(point.value / hi * (bottom - top - 4));
      if(previousTime && point.utc - previousTime <= gap) spr.drawLine(prevX, prevY, x, y, colors[metric]);
      spr.fillCircle(x, y, 1, colors[metric]);
      prevX = x;
      prevY = y;
      previousTime = point.utc;
    }
    if(!previousTime) label("No samples in window", left + 8, top + 7, TH.text_muted);
    snprintf(text, sizeof(text), "%s UTC history", kp ? "24h" : "7d");
    label(text, left, bottom + 3, TH.text_muted);
    snprintf(text, sizeof(text), "0..%.0f", hi);
    label(text, right - 37, bottom + 3, TH.text_muted);
  }
}
} // namespace

void drawConditions()
{
  const auto &data = current[!weather];
  if(!weather && hfPage == HfPage::Greyline) { drawGreyline(); return; }
  const char *const titles[] = {"HF Overview", "Greyline", "Solar History", "Band Activity", "Space Weather"};
  char text[55];
  label(weather ? "Weather" : titles[int(hfPage)], 9, 4, TH.menu_hdr, FONT_SMALL);
  label(weather ? "Open-Meteo" : hfPage == HfPage::Activity ? "Local reception" : "NOAA SWPC", 210, 8, TH.text_muted);
  spr.drawFastHLine(8, 24, 304, TH.menu_border);
  if(weather)
  {
    if(data.fetched)
    {
      snprintf(text, sizeof(text), "%.2f / %.2f", data.latitude / 1e6, data.longitude / 1e6);
      label(text, 94, 8, TH.text_muted);
      drawWeather(data);
    }
    else label("No cached data", 9, 55, TH.text);
  }
  else switch(hfPage)
  {
    case HfPage::Overview: drawOverview(data); break;
    case HfPage::History: drawHfHistory(data); break;
    case HfPage::Activity: drawActivity(); break;
    case HfPage::SpaceWeather: drawSpaceWeather(data); break;
    case HfPage::Greyline: break;
  }
  if(hfPage != HfPage::Activity || weather)
  {
    if(data.fetched)
    {
      char date[20];
      stamp(date, sizeof(date), data.fetched, "%d %b %H:%MZ");
      snprintf(text, sizeof(text), "Fetch %s | %s", date, WiFi.status() == WL_CONNECTED ? "Wi-Fi" : "Offline");
      label(text, 9, 149, TH.text_muted);
    }
    if(*messages[!weather]) label(messages[!weather], 181, 149, TH.text_warn);
  }
  label(weather ? "Click: back   Hold: send location & refresh" :
        conditionsBusy() ? "Turn: pages  Click: back  Hold: cancel" : "Turn: pages  Click: back  Hold: refresh",
        9, 160, TH.text);
}
} // namespace dx
