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
#include "DxForecast.h"
#include "DxPropagation.h"
#include "DxDatabaseUpdate.h"
#include "DxSpace.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <esp_tls.h>
#include <http_parser.h>
#include <lwip/dns.h>
#include <lwip/tcpip.h>
#include <atomic>
#include <algorithm>
#include <ctime>
#include <memory>

namespace dx {
namespace {

constexpr unsigned BodyLimit = 8192;
constexpr unsigned ConditionsStackSize = 12 * 1024;
constexpr uint32_t ConditionsBudget = 24000;
constexpr unsigned DefaultHfPeriod = 60;
constexpr uint32_t LegacyCacheVersion = 0x44584132;
constexpr uint32_t PreviousCacheVersion = 0x44584133;
constexpr uint32_t ExtendedCacheVersion = 0x44584134;
constexpr uint32_t CacheVersion = 0x44584135;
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
  uint8_t zone{};
  uint32_t days[7]{};
  float forecast[7][4]{};
  float humidity = NAN, dewPoint = NAN;
  int32_t dailyOffset{};
};
constexpr size_t LegacySize = offsetof(Reading, firstHour);
constexpr size_t PreviousSize = offsetof(Reading, ssn);
static_assert(offsetof(Reading, days) % 4 == 0);
constexpr size_t ExtendedSize = offsetof(Reading, days);
Reading current[2], download;
SpaceWeather space, spaceDownload;
constexpr const char *SpacePath = "/dx-space.bin";
bool spaceLoaded, spaceChanged, hfChanged;
Location weatherLocation;
Location hfLocation;
bool weather = true;
std::atomic<int> worker{0};
std::atomic<bool> cancel{false};
std::atomic<unsigned> hfAuto{0};
std::atomic<bool> hfAutoLoaded{false};
bool hfEntryUpdate{}, hfNoaaAttempt{};
bool weatherLocal = false;
bool weatherNeedsCheck;
const char *messages[2] = {"", ""};
uint32_t nextRequest[2]{};
unsigned failures[2]{};
enum class HfPage { Overview, Greyline, History, Activity, SpaceWeather, Imported, Count };
HfPage hfPage = HfPage::Overview;
unsigned activityBand = 4;
unsigned activityMode;
bool greylineZoom;
uint32_t lastWeatherSuccessMs;
bool gotWeatherThisBoot;
constexpr const char *RoutePath = "/dx-routes.hfr";
constexpr const char *RouteDownloadPath = "/dx-routes-net.tmp";
std::atomic<bool> routesDirty{true};
std::atomic<unsigned> routeGeneration{0};
unsigned downloadedAtGeneration;
char routeSource[HfRouteUrlSize];
size_t routeDownloadSize;
std::unique_ptr<uint8_t, decltype(&heap_caps_free)> routeDownload(nullptr, heap_caps_free);
std::unique_ptr<RouteRecord, decltype(&heap_caps_free)> routes(nullptr, heap_caps_free);
unsigned routeCount, routeSelection, matchingRoutes, alertSelection;
constexpr const char *IonosondePath = "/dx-ion.bin";
std::unique_ptr<IonosondeData, decltype(&heap_caps_free)> ionosphere(nullptr, heap_caps_free);
std::unique_ptr<IonosondeData, decltype(&heap_caps_free)> ionDownload(nullptr, heap_caps_free);
bool ionLoaded{}, ionAttempt{}, ionChanged{};
uint32_t ionNext{}, ionRetry{}, ionNewest{}, noaaNext{}, noaaRetry{};
const char *ionMessage = "Waiting for data";
unsigned propagationRoute{};
PropagationEstimate propagation;
uint32_t propagationMinute = UINT32_MAX;
uint32_t hfLocationCheck, hfAutoCheck;
bool hfOnline;

IonosondeData *allocateIonosonde()
{
  auto *memory = heap_caps_calloc(1, sizeof(IonosondeData), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return memory ? new(memory) IonosondeData{} : nullptr;
}

uint32_t newestSounding(const IonosondeData &data)
{
  uint32_t newest = 0;
  for(unsigned i = 0; i < data.count; ++i) newest = std::max(newest, data.stations[i].utc);
  return newest;
}

void loadIonosonde()
{
  if(ionLoaded || !diskAvailable()) return;
  auto file = LittleFS.open(IonosondePath, "r");
  if(!file || file.size() != sizeof(IonosondeData)) { ionLoaded = true; return; }
  ionosphere.reset(allocateIonosonde());
  if(!ionosphere) return;
  ionLoaded = true;
  const bool read = file.read(reinterpret_cast<uint8_t *>(ionosphere.get()), sizeof(IonosondeData)) ==
                    sizeof(IonosondeData);
  const auto expected = ionosphere->checksum;
  ionosphere->checksum = 0;
  if(!read || ionosphere->version != IonosondeVersion || !ionosphere->fetched ||
     !ionosphere->count || ionosphere->count > SoundingLimit ||
     expected != crc32(0, reinterpret_cast<const uint8_t *>(ionosphere.get()), sizeof(IonosondeData)))
    ionosphere.reset();
  else
  {
    ionNewest = newestSounding(*ionosphere);
    ionMessage = "Cached";
  }
}

bool validRouteUrl(const char *url)
{
  if(strncmp(url, "https://", 8) || strlen(url) >= HfRouteUrlSize) return false;
  const char *host = url + 8;
  const auto hostSize = strcspn(host, "/?");
  if(!hostSize || memchr(host, '@', hostSize)) return false;
  for(auto p = reinterpret_cast<const unsigned char *>(host); *p; ++p)
    if(*p <= 32 || *p >= 127 || *p == '#' || *p == '\\') return false;
  return true;
}

template<typename Read> unsigned readRoutes(size_t size, Read read, bool load = false)
{
  RouteHeader header{};
  if(size < sizeof(header) || size > RouteLimit || !read(&header, sizeof(header)) ||
     memcmp(header.magic, "HFR1", 4) || header.reserved || !header.count || header.count > 1024 ||
     size != sizeof(header) + header.count * sizeof(RouteRecord)) return 0;
  std::unique_ptr<RouteRecord, decltype(&heap_caps_free)> records(nullptr, heap_caps_free);
  if(load)
  {
    records.reset(static_cast<RouteRecord *>(heap_caps_malloc(header.count * sizeof(RouteRecord),
                                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    if(!records) return 0;
  }
  RouteRecord previous{};
  uint32_t checksum{};
  for(unsigned i = 0; i < header.count; ++i)
  {
    RouteRecord record{};
    auto *bytes = reinterpret_cast<uint8_t *>(&record);
    if(!read(bytes, sizeof(record)) || !record.valid() ||
       (i && previous.key() >= record.key())) return 0;
    checksum = crc32(checksum, bytes, sizeof(record));
    if(load) new(records.get() + i) RouteRecord(record);
    previous = record;
  }
  if(checksum != header.checksum) return 0;
  if(load) routes = std::move(records);
  return header.count;
}

unsigned readRouteFile(const char *path, bool load = false)
{
  auto file = LittleFS.open(path, "r");
  return file ? readRoutes(file.size(), [&](void *bytes, size_t count) {
    return file.read(static_cast<uint8_t *>(bytes), count) == count;
  }, load) : 0;
}

void routesChanged()
{
  ++routeGeneration;
  routesDirty = true;
}

bool cacheRouteDownload()
{
  if(!diskAvailable() || !takeDatabaseTransfer()) return false;
  const bool saved = [&] {
    if(downloadedAtGeneration != routeGeneration.load()) return false;
    auto active = LittleFS.open(RoutePath, "r");
    if(active && active.size() == routeDownloadSize)
    {
      uint8_t bytes[256];
      size_t offset = 0;
      while(offset < routeDownloadSize)
      {
        const auto count = std::min(sizeof(bytes), routeDownloadSize - offset);
        if(active.read(bytes, count) != count || memcmp(bytes, routeDownload.get() + offset, count)) break;
        offset += count;
      }
      if(offset == routeDownloadSize) return true;
    }
    active.close();
    LittleFS.remove(RouteDownloadPath);
    const auto total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
    if(used >= total || total - used < routeDownloadSize + 65536) return false;
    auto file = LittleFS.open(RouteDownloadPath, "w");
    const bool written = file && file.write(routeDownload.get(), routeDownloadSize) == routeDownloadSize;
    file.close();
    if(!written || !LittleFS.rename(RouteDownloadPath, RoutePath))
    {
      LittleFS.remove(RouteDownloadPath);
      return false;
    }
    routesChanged();
    return true;
  }();
  releaseDatabaseTransfer();
  return saved;
}

void loadRoutes()
{
  routes.reset();
  routeCount = diskAvailable() ? readRouteFile(RoutePath, true) : 0;
  routeSelection = 0;
}

const RouteRecord *selectedRoute()
{
  const time_t now = time(nullptr);
  struct tm utc{};
  matchingRoutes = 0;
  if(!hfLocation.valid() || !clockAvailable() || !gmtime_r(&now, &utc)) return nullptr;
  const RouteRecord *first = nullptr, *option = nullptr;
  for(unsigned i = 0; i < routeCount; ++i)
  {
    const auto &route = routes.get()[i];
    if(route.year != utc.tm_year + 1900 || route.month != utc.tm_mon + 1 || route.hour != utc.tm_hour ||
       std::abs(route.rx.latitude - hfLocation.latitude) > 100000 ||
       direction(route.rx, hfLocation).kilometres > 10) continue;
    if(!first) first = &route;
    if(matchingRoutes++ == routeSelection) option = &route;
  }
  if(option) return option;
  routeSelection = 0;
  return first;
}

unsigned activeAlerts(const SpaceAlert **out)
{
  if(!clockAvailable()) return 0;
  const uint32_t now = time(nullptr);
  if(!space.alertsChecked || space.alertsChecked > now + 300) return 0;
  unsigned count = 0;
  for(const auto &alert : space.alerts)
    if(alert.issue && alert.issue <= now + 300 && alert.expires > now) out[count++] = &alert;
  return count;
}

struct WeatherPermission {
  Location location;
  uint32_t minutes{};
};

WeatherPermission weatherPermission()
{
  Preferences prefs;
  WeatherPermission permission;
  if(prefs.begin("dx", true, STORAGE_PARTITION) &&
     prefs.getBytesLength("WeatherAuto") == sizeof(permission))
    prefs.getBytes("WeatherAuto", &permission, sizeof(permission));
  if(!permission.location.valid() || permission.minutes < 15 || permission.minutes > 240)
    return {};
  return permission;
}

bool sameLocation(Location a, Location b)
{
  return a.latitude == b.latitude && a.longitude == b.longitude;
}

Location roundedWeather(Location position)
{
  if(!position.valid()) return {};
  return {int32_t(std::lround(position.latitude / 10000.0)) * 10000,
          int32_t(std::lround(position.longitude / 10000.0)) * 10000};
}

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
  if(!inRange(timestamp, 1577836800, UINT32_MAX) || std::floor(timestamp) != timestamp) return false;
  result.measured = timestamp;
  const char *fields[] = {"temperature_2m", "precipitation", "wind_speed_10m"};
  constexpr float low[] = {-100, 0, 0}, high[] = {75, 1000, 600};
  for(unsigned i = 0; i < 3; ++i)
  {
    const auto value = number(cJSON_GetObjectItemCaseSensitive(now, fields[i]));
    if(!inRange(value, low[i], high[i])) return false;
    result.values[i] = value;
  }
  auto epoch = [&](const cJSON *item) -> uint32_t {
    const auto value = number(item);
    return inRange(value, 1577836800, UINT32_MAX) && std::floor(value) == value ? uint32_t(value) : 0;
  };
  const auto *days = cJSON_GetObjectItemCaseSensitive(daily, "time");
  const auto offset = number(cJSON_GetObjectItemCaseSensitive(json.get(), "utc_offset_seconds"));
  if(inRange(offset, -50400, 50400)) result.dailyOffset = int32_t(offset);
  const char *zone = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json.get(), "timezone"));
  if(zone && (!strcmp(zone, "Europe/Prague") || !strcmp(zone, "Europe/Bratislava") ||
              !strcmp(zone, "Europe/Berlin") || !strcmp(zone, "Europe/Vienna") ||
              !strcmp(zone, "Europe/Warsaw"))) result.zone = 1;
  const char *columns[] = {"temperature_2m_min", "temperature_2m_max",
                           "precipitation_probability_max", "wind_speed_10m_max"};
  constexpr float minimum[] = {-100, -100, 0, 0}, maximum[] = {75, 75, 100, 600};
  for(unsigned day = 0; day < 7; ++day)
  {
    result.days[day] = epoch(cJSON_GetArrayItem(days, day));
    if(day && (!result.days[day - 1] || !inRange(double(result.days[day]) - result.days[day - 1], 82800, 90000)))
      result.days[day] = 0;
    for(unsigned column = 0; column < 4; ++column)
    {
      const auto value = number(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(daily, columns[column]), day));
      result.forecast[day][column] = result.days[day] && inRange(value, minimum[column], maximum[column]) ?
                                     float(value) : NAN;
      if(day < 3 && column < 3) result.values[3 + day * 3 + column] = result.forecast[day][column];
    }
    if(result.forecast[day][0] > result.forecast[day][1])
      result.forecast[day][0] = result.forecast[day][1] = NAN;
  }
  result.firstDay = result.days[0];
  auto optional = [&](const char *name, double lo, double hi) {
    const auto value = number(cJSON_GetObjectItemCaseSensitive(now, name));
    return inRange(value, lo, hi) ? float(value) : NAN;
  };
  result.windDirection = optional("wind_direction_10m", 0, 360);
  result.gust = optional("wind_gusts_10m", 0, 600);
  result.pressure = optional("pressure_msl", 800, 1150);
  result.humidity = optional("relative_humidity_2m", 0, 100);
  result.dewPoint = optional("dew_point_2m", -100, 75);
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
    size == PreviousSize ? value.version == PreviousCacheVersion :
    size == ExtendedSize ? value.version == ExtendedCacheVersion : value.version == CacheVersion;
  return version && value.kind == kind && value.fetched && (kind || value.measured) &&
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
    if(const auto utc = parseUtc(stamp); utc && utc >= data.scaleTime)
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

struct ConditionsWorkspace {
  char response[BodyLimit + 1];
  char chunk[512];
  char weatherUrl[460];
  DrapReader drap;
  Reading scratch;
};

uint32_t conditionsRemaining(uint32_t started)
{
  const uint32_t elapsed = millis() - started;
  return !cancel && elapsed < ConditionsBudget ? ConditionsBudget - elapsed : 0;
}

// lwIP owns each pending callback until it completes, even after the worker stops waiting.
struct ConditionsDns {
  enum { Free, Pending, Ready, Abandoned };
  std::atomic<int> state{Free};
  const char *host{};
  ip_addr_t address{};
};
ConditionsDns conditionsDns[2];

void conditionsDnsResult(const char *, const ip_addr_t *address, void *argument)
{
  auto &request = *static_cast<ConditionsDns *>(argument);
  request.address = address ? *address : ip_addr_t{};
  int pending = ConditionsDns::Pending;
  if(!request.state.compare_exchange_strong(pending, ConditionsDns::Ready))
    request.state = ConditionsDns::Free;
}

void conditionsDnsStart(void *argument)
{
  auto &request = *static_cast<ConditionsDns *>(argument);
  ip_addr_t address{};
  const auto result = dns_gethostbyname_addrtype(request.host, &address, conditionsDnsResult, argument,
                                                 LWIP_DNS_ADDRTYPE_IPV4);
  if(result != ERR_INPROGRESS) conditionsDnsResult(request.host, result == ERR_OK ? &address : nullptr, argument);
}

bool resolveConditions(const char *host, uint32_t started, char (&address)[16])
{
  for(auto &request : conditionsDns)
  {
    if(request.state != ConditionsDns::Free) continue;
    request.host = host;
    request.state = ConditionsDns::Pending;
    if(tcpip_try_callback(conditionsDnsStart, &request) != ERR_OK)
      { request.state = ConditionsDns::Free; return false; }
    const uint32_t dnsStart = millis();
    while(request.state == ConditionsDns::Pending && conditionsRemaining(started) && millis() - dnsStart < 3000)
      vTaskDelay(pdMS_TO_TICKS(20));
    int pending = ConditionsDns::Pending;
    if(request.state.compare_exchange_strong(pending, ConditionsDns::Abandoned)) return false;
    const bool ok = !ip_addr_isany(&request.address) && ipaddr_ntoa_r(&request.address, address, sizeof(address));
    request.state = ConditionsDns::Free;
    return ok;
  }
  return false;
}

uint32_t retryDelay(const char *header)
{
  while(*header == ' ' || *header == '\t') ++header;
  char *end;
  if(*header >= '0' && *header <= '9')
  {
    const auto seconds = strtoul(header, &end, 10);
    if(!*end) return std::min(seconds, 86400ul) * 1000;
  }
  struct tm utc{};
  const auto suffix = strptime(header, "%a, %d %b %Y %H:%M:%S GMT", &utc);
  const auto now = time(nullptr);
  if(!suffix || *suffix) return 0;
  uint32_t epoch;
  if(!clockUTCDateTimeToEpoch(utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
                              utc.tm_min, utc.tm_sec, &epoch)) return 0;
  return epoch > now ? std::min<time_t>(epoch - now, 86400) * 1000 : 0;
}

struct ConditionsResponse {
  void *writer;
  bool (*write)(void *, const char *, size_t);
  size_t limit, used{};
  uint32_t retry{};
  char field[32]{}, value[64]{};
  unsigned fieldLen{}, valueLen{};
  bool readingValue{}, headers{}, complete{}, encoded{};

  void finishHeader()
  {
    if(fieldLen >= sizeof(field)) return;
    field[fieldLen] = 0;
    if(!strcasecmp(field, "Content-Encoding") &&
       (valueLen >= sizeof(value) || strcasecmp(value, "identity"))) encoded = true;
    if(valueLen < sizeof(value) && !strcasecmp(field, "Retry-After")) retry = retryDelay(value);
  }
};

bool fetchBounded(const char *host, const char *path, uint32_t started, char (&chunk)[512],
                  ConditionsResponse &response, uint32_t *retry)
{
  char address[16];
  if(!resolveConditions(host, started, address)) return false;
  const auto remaining = conditionsRemaining(started);
  if(!remaining) return false;
  const uint32_t transferStart = millis();
  const auto active = [&] { return conditionsRemaining(started) && millis() - transferStart < 4000; };
  esp_tls_cfg_t config{};
  config.non_block = true;
  config.timeout_ms = std::min<uint32_t>(4000, remaining);
  config.common_name = host;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  const std::unique_ptr<esp_tls_t, decltype(&esp_tls_conn_destroy)> tls(esp_tls_init(), esp_tls_conn_destroy);
  if(!tls) return false;
  int connected = 0;
  while(active() && (connected = esp_tls_conn_new_async(address, strlen(address), 443, &config, tls.get())) == 0)
    vTaskDelay(pdMS_TO_TICKS(20));
  if(connected != 1 || !active()) return false;
  const int length = snprintf(chunk, sizeof(chunk),
    "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ATS-Mini-Open\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n", path, host);
  if(length <= 0 || size_t(length) >= sizeof(chunk)) return false;
  int sent = 0;
  while(sent < length && active())
  {
    const auto count = esp_tls_conn_write(tls.get(), chunk + sent, length - sent);
    if(count > 0) sent += count;
    else if(count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE)
      vTaskDelay(pdMS_TO_TICKS(20));
    else return false;
  }
  if(sent != length) return false;
  http_parser parser{};
  http_parser_init(&parser, HTTP_RESPONSE);
  parser.data = &response;
  static const http_parser_settings settings = [] {
    http_parser_settings result{};
    result.on_header_field = [](http_parser *p, const char *bytes, size_t count) {
      auto &r = *static_cast<ConditionsResponse *>(p->data);
      if(r.headers) return 0;
      if(r.readingValue)
      {
        r.finishHeader();
        r.fieldLen = r.valueLen = 0;
        r.value[0] = 0;
        r.readingValue = false;
      }
      if(r.fieldLen + count < sizeof(r.field)) memcpy(r.field + r.fieldLen, bytes, count);
      r.fieldLen += count;
      return 0;
    };
    result.on_header_value = [](http_parser *p, const char *bytes, size_t count) {
      auto &r = *static_cast<ConditionsResponse *>(p->data);
      if(r.headers) return 0;
      r.readingValue = true;
      if(r.valueLen + count < sizeof(r.value))
      {
        memcpy(r.value + r.valueLen, bytes, count);
        r.value[r.valueLen + count] = 0;
      }
      r.valueLen += count;
      return 0;
    };
    result.on_headers_complete = [](http_parser *p) {
      auto &r = *static_cast<ConditionsResponse *>(p->data);
      r.finishHeader();
      r.headers = true;
      return p->status_code == 200 && !r.encoded &&
             (p->content_length == UINT64_MAX || p->content_length <= r.limit) ? 0 : -1;
    };
    result.on_body = [](http_parser *p, const char *bytes, size_t count) {
      auto &r = *static_cast<ConditionsResponse *>(p->data);
      if(cancel || count > r.limit - r.used || !r.write(r.writer, bytes, count)) return -1;
      r.used += count;
      return 0;
    };
    result.on_message_complete = [](http_parser *p) {
      static_cast<ConditionsResponse *>(p->data)->complete = true;
      return 0;
    };
    return result;
  }();
  size_t headerBudget = 8192;
  while(active() && !response.complete)
  {
    const auto count = esp_tls_conn_read(tls.get(), chunk, sizeof(chunk));
    if(count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE)
    {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if(count < 0 || (!response.headers && size_t(count) > headerBudget)) break;
    if(!response.headers) headerBudget -= count;
    const auto parsed = http_parser_execute(&parser, &settings, chunk, count);
    if(HTTP_PARSER_ERRNO(&parser) != HPE_OK || parsed != size_t(count)) break;
    if(!count) break;
  }
  if(retry && (parser.status_code == 429 || parser.status_code == 503)) *retry = std::max(*retry, response.retry);
  return active() && HTTP_PARSER_ERRNO(&parser) == HPE_OK && response.complete && response.used &&
         parser.status_code == 200;
}

template<typename Write> bool fetchBody(const char *url, uint32_t started, size_t limit,
                                        char (&chunk)[512], Write write, uint32_t *retry = nullptr)
{
  if(!conditionsRemaining(started)) return false;
  constexpr const char *noaa = "services.swpc.noaa.gov", *kc2g = "prop.kc2g.com";
  const auto *path = strchr(url + 8, '/');
  const char *host = nullptr;
  if(path)
    for(const char *known : {noaa, kc2g})
      if(size_t(path - (url + 8)) == strlen(known) && !strncmp(url + 8, known, strlen(known))) host = known;
  if(host)
  {
    ConditionsResponse response{&write, [](void *context, const char *data, size_t size) {
      return (*static_cast<Write *>(context))(data, size);
    }, limit};
    return fetchBounded(host, path, started, chunk, response, retry);
  }
  esp_http_client_config_t config{};
  config.url = url;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.timeout_ms = std::min<uint32_t>(3000, conditionsRemaining(started));
  if(!config.timeout_ms) return false;
  config.disable_auto_redirect = true;
  uint32_t retryAfter = 0;
  config.user_data = &retryAfter;
  config.event_handler = [](esp_http_client_event_t *event) -> esp_err_t {
    if(event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Retry-After"))
      *static_cast<uint32_t *>(event->user_data) = retryDelay(event->header_value);
    return ESP_OK;
  };
  const auto client = esp_http_client_init(&config);
  if(!client) return false;
  esp_http_client_set_header(client, "Accept-Encoding", "identity");
  size_t used = 0;
  bool complete = false;
  auto setReadTimeout = [&] {
    const auto remaining = conditionsRemaining(started);
    return remaining && esp_http_client_set_timeout_ms(client, std::min<uint32_t>(3000, remaining)) == ESP_OK;
  };
  if(esp_http_client_open(client, 0) == ESP_OK && setReadTimeout())
  {
    const auto declared = esp_http_client_fetch_headers(client);
    const auto status = esp_http_client_get_status_code(client);
    if(retry && (status == 429 || status == 503)) *retry = std::max(*retry, retryAfter);
    if((declared < 0 || uint64_t(declared) <= limit) && status == 200)
    {
      bool valid = true;
      while(setReadTimeout())
      {
        const int count = esp_http_client_read(client, chunk, sizeof(chunk));
        if(count <= 0) break;
        if(size_t(count) > limit - used || !write(chunk, count)) { valid = false; break; }
        used += count;
        if(esp_http_client_is_complete_data_received(client)) break;
      }
      complete = valid && conditionsRemaining(started) && used > 0 &&
                 esp_http_client_is_complete_data_received(client);
    }
  }
  esp_http_client_cleanup(client);
  return complete;
}

void downloadIonosonde(uint32_t started, uint32_t now, ConditionsWorkspace &work)
{
  if(!ionAttempt) return;
  ionDownload.reset(allocateIonosonde());
  const auto memory = std::unique_ptr<void, decltype(&heap_caps_free)>(
    heap_caps_malloc(sizeof(IonosondeReader), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
  if(!ionDownload || !memory) return;
  auto &reader = *new(memory.get()) IonosondeReader(*ionDownload, now);
  ionChanged = fetchBody("https://prop.kc2g.com/api/stations.json", started, 80 * 1024, work.chunk,
                         [&](const char *bytes, size_t count) { return reader.write(bytes, count); }, &ionRetry) &&
               reader.finish();
  reader.~IonosondeReader();
  if(ionChanged) ionDownload->fetched = now;
  else ionDownload.reset();
}

bool fetch(const char *url, ConditionsWorkspace &work, uint32_t started)
{
  size_t used = 0;
  const bool complete = fetchBody(url, started, BodyLimit, work.chunk, [&](const char *bytes, size_t count) {
    memcpy(work.response + used, bytes, count);
    used += count;
    return true;
  }, download.kind ? &noaaRetry : nullptr);
  if(complete) work.response[used] = 0;
  return complete;
}

void downloadRoutes(uint32_t started, ConditionsWorkspace &work)
{
  if(!routeSource[0] || !conditionsRemaining(started)) return;
  routeDownload.reset(static_cast<uint8_t *>(heap_caps_malloc(RouteLimit, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  if(!routeDownload) return;
  size_t used = 0;
  if(fetchBody(routeSource, started, RouteLimit, work.chunk, [&](const char *bytes, size_t count) {
    memcpy(routeDownload.get() + used, bytes, count);
    used += count;
    return true;
  }))
  {
    size_t offset = 0;
    if(readRoutes(used, [&](void *bytes, size_t count) {
      if(count > used - offset) return false;
      memcpy(bytes, routeDownload.get() + offset, count);
      offset += count;
      return true;
    })) routeDownloadSize = used;
  }
  if(!routeDownloadSize) routeDownload.reset();
}

void downloadSpace(uint32_t started, uint32_t now, ConditionsWorkspace &work)
{
  auto &drap = work.drap;
  if(fetchBody("https://services.swpc.noaa.gov/text/drap_global_frequencies.txt", started, 60 * 1024,
               work.chunk,
               [&](const char *bytes, size_t size) { return drap.write(bytes, size); }, &noaaRetry) &&
     drap.finish() && drap.summary.utc <= now + 300 && drap.summary.utc >= spaceDownload.drap.utc &&
     now <= drap.summary.utc + 1800)
  {
    spaceDownload.drap = drap.summary;
    spaceChanged = true;
  }
  auto *memory = heap_caps_malloc(sizeof(AlertReader), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if(!memory) return;
  auto *alerts = new(memory) AlertReader(now);
  if(fetchBody("https://services.swpc.noaa.gov/products/alerts.json", started, 128 * 1024,
               work.chunk,
               [&](const char *bytes, size_t size) { return alerts->write(bytes, size); }, &noaaRetry) &&
     now >= spaceDownload.alertsChecked && alerts->finish(spaceDownload)) spaceChanged = true;
  alerts->~AlertReader();
  heap_caps_free(memory);
}

void downloadConditions(void *argument)
{
  const bool wx = argument != nullptr;
  bool ok = false;
  const uint32_t started = millis(), now = time(nullptr);
  if(auto *memory = heap_caps_malloc(sizeof(ConditionsWorkspace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
  {
    auto &work = *new(memory) ConditionsWorkspace;
    if(wx)
    {
      snprintf(work.weatherUrl, sizeof(work.weatherUrl),
               "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
               "&current=temperature_2m,precipitation,wind_speed_10m,wind_direction_10m,wind_gusts_10m,pressure_msl,relative_humidity_2m,dew_point_2m"
               "&daily=temperature_2m_min,temperature_2m_max,precipitation_probability_max,wind_speed_10m_max"
               "&hourly=temperature_2m,precipitation&forecast_hours=24&forecast_days=7&timezone=auto&timeformat=unixtime",
               weatherLocation.latitude / 1e6, weatherLocation.longitude / 1e6);
      ok = fetch(work.weatherUrl, work, started) && readWeather(work.response, download) &&
           download.measured <= now + 3600;
    }
    else
    {
      downloadIonosonde(started, now, work);
      if(hfNoaaAttempt)
      {
        auto &wwv = work.scratch;
        if(fetch("https://services.swpc.noaa.gov/text/wwv.txt", work, started) && readHf(work.response, wwv) &&
           wwv.secondTime <= now && wwv.secondTime >= download.secondTime && wwv.measured >= download.measured)
        {
          download.measured = wwv.measured;
          download.secondTime = wwv.secondTime;
          std::copy_n(wwv.values, 3, download.values);
          ok = true;
        }
        downloadRoutes(started, work);
        if(!noaaRetry) downloadSpace(started, now, work);
        work.scratch = download;
        for(const auto &feed : Feeds)
          if(!noaaRetry && fetch(feed.url, work, started)) readHfFeed(feed.type, work.response, download);
        hfChanged = ok || memcmp(&work.scratch, &download, sizeof(download)) != 0;
      }
      ok = hfChanged || spaceChanged || routeDownloadSize || ionChanged;
    }
    work.~ConditionsWorkspace();
    heap_caps_free(memory);
  }
  ok = ok && !cancel;
  if(ok)
  {
    if(wx)
    {
      download.latitude = weatherLocation.latitude;
      download.longitude = weatherLocation.longitude;
    }
    if(wx || hfChanged) download.fetched = time(nullptr);
  }
  worker = cancel ? 4 : ok ? 2 : 3;
  vTaskDelete(nullptr);
}

} // namespace

bool conditionsBusy() { return worker.load() == 1; }

std::size_t routeUploadLimit() { return RouteLimit; }

bool installHfRoutes()
{
  if(!readRouteFile(routeUpload) || !LittleFS.rename(routeUpload, RoutePath)) return false;
  routesChanged();
  return true;
}

void hfRouteUrl(char (&url)[HfRouteUrlSize])
{
  url[0] = 0;
  Preferences prefs;
  if(prefs.begin("dx", true, STORAGE_PARTITION) && prefs.isKey("HfrUrl"))
    prefs.getString("HfrUrl", url, sizeof(url));
  if(!validRouteUrl(url)) url[0] = 0;
}

bool setHfRouteUrl(const char *url)
{
  if((*url && !validRouteUrl(url)) || worker.load()) return false;
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Preferences prefs;
  if(!prefs.begin("dx", false, STORAGE_PARTITION)) return false;
  if(*url) return prefs.putString("HfrUrl", url) == strlen(url);
  return !prefs.isKey("HfrUrl") || prefs.remove("HfrUrl");
}

void cancelConditions()
{
  if(conditionsBusy()) cancel = true;
}

unsigned hfAutoMinutes()
{
  if(!hfAutoLoaded)
  {
    hfAuto = DefaultHfPeriod;
    Preferences prefs;
    if(prefs.begin("dx", true, STORAGE_PARTITION))
    {
      const auto minutes = prefs.getUShort("HfPeriod", DefaultHfPeriod);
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
  {
    constexpr int pages = int(HfPage::Count);
    hfPage = HfPage((int(hfPage) + amount % pages + pages) % pages);
  }
}

void adjustConditions(int amount)
{
  if(weather)
  {
    if(amount) weatherLocal = !weatherLocal;
    return;
  }
  if(hfPage == HfPage::Activity)
    {
      constexpr int options = HfModeCount * HfBandCount;
      const auto position = (int(activityMode * HfBandCount + activityBand) + amount % options + options) % options;
      activityBand = position % HfBandCount;
      activityMode = position / HfBandCount;
    }
  else if(hfPage == HfPage::Greyline && amount) greylineZoom = !greylineZoom;
  else if(hfPage == HfPage::Overview && amount)
  {
    constexpr int options = 2 * PropagationTargetCount;
    propagationRoute = (int(propagationRoute) + amount % options + options) % options;
    propagationMinute = UINT32_MAX;
  }
  else if(hfPage == HfPage::Imported && amount)
  {
    if(selectedRoute())
      routeSelection = (int(routeSelection) + amount % int(matchingRoutes) + int(matchingRoutes)) % int(matchingRoutes);
  }
  else if(hfPage == HfPage::SpaceWeather && amount)
  {
    const SpaceAlert *alerts[6];
    const int views = 2 + activeAlerts(alerts);
    alertSelection = (int(alertSelection % views) + amount % views + views) % views;
  }
}

void openConditions(bool wx)
{
  weather = wx;
  weatherNeedsCheck = wx;
  if(!wx)
  {
    hfLocation = home();
    hfLocationCheck = millis();
    hfAutoCheck = hfLocationCheck - 1000;
    hfOnline = WiFi.status() == WL_CONNECTED;
    hfPage = HfPage::Overview;
    hfEntryUpdate = true;
    propagationMinute = UINT32_MAX;
    hfAutoMinutes();
    loadIonosonde();
    if(routesDirty.exchange(false) || !routes) loadRoutes();
    if(!spaceLoaded && diskAvailable())
    {
      auto file = LittleFS.open(SpacePath, "r");
      if(file && file.size() == sizeof(space) &&
         file.read(reinterpret_cast<uint8_t *>(&space), sizeof(space)) == sizeof(space))
      {
        const auto expected = space.checksum;
        space.checksum = 0;
        if(space.version != SpaceWeather{}.version ||
           expected != crc32(0, reinterpret_cast<const uint8_t *>(&space), sizeof(space))) space = {};
      }
      spaceLoaded = true;
    }
  }
  const unsigned kind = !wx;
  if(!current[kind].fetched && diskAvailable())
  {
    auto file = LittleFS.open(cachePath(wx), "r");
    if(file && (file.size() == sizeof(Reading) || file.size() == ExtendedSize ||
                file.size() == PreviousSize || file.size() == LegacySize))
    {
      Reading value{};
      const auto size = file.size();
      if(file.read(reinterpret_cast<uint8_t *>(&value), size) == size && validCache(value, kind, size))
      {
        if(size != sizeof(Reading)) value.zone = 0;
        current[kind] = value;
      }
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

unsigned weatherAutoMinutes()
{
  const auto permission = weatherPermission();
  return sameLocation(permission.location, home()) ? permission.minutes : 0;
}

bool setWeatherAuto(unsigned minutes)
{
  const auto position = minutes ? home() : Location{};
  if(minutes && (minutes < 15 || minutes > 240 || !position.valid())) return false;
  if(receiverBusy()) return false;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Preferences prefs;
  const WeatherPermission permission{position, minutes};
  return prefs.begin("dx", false, STORAGE_PARTITION) &&
         prefs.putBytes("WeatherAuto", &permission, sizeof(permission)) == sizeof(permission);
}

static bool requestReady(uint32_t now, uint32_t next)
{
  return !next || int32_t(now - next) >= 0;
}

static void startConditions(Location permitted = {}, bool automatic = false)
{
  const unsigned kind = !weather;
  auto &message = messages[kind];
  if(conditionsBusy()) { cancelConditions(); message = "Cancelling"; return; }
  if(worker.load()) { message = "Pending cache"; return; }
  if(WiFi.status() != WL_CONNECTED) { message = "Connect Wi-Fi first"; return; }
  if(!clockAvailable()) { message = "Set UTC before HTTPS"; return; }
  if(receiverBusy()) { message = "Receiver busy"; return; }
  const uint32_t now = millis();
  if(!requestReady(now, nextRequest[kind]))
    { message = "Wait before retry"; return; }
  if(weather)
  {
    const auto position = home();
    if(permitted.valid() && !sameLocation(position, permitted)) return;
    weatherLocation = roundedWeather(permitted.valid() ? permitted : position);
    if(!weatherLocation.valid()) { message = "Set location on DX web page"; return; }
  }
  download = kind ? current[kind] : Reading{};
  if(kind)
  {
    const uint32_t period = (hfAuto.load() ? hfAuto.load() : DefaultHfPeriod) * 60u;
    const auto utc = time(nullptr);
    auto expired = [&](uint32_t fetched) { return !fetched || utc < fetched || utc - fetched >= period; };
    hfNoaaAttempt = requestReady(now, noaaNext) && (!automatic || expired(current[kind].fetched));
    const bool oldSoundings = !ionNewest || utc < ionNewest || utc - ionNewest >= SoundingAge;
    ionAttempt = requestReady(now, ionNext) &&
      (!automatic || !ionosphere || expired(ionosphere->fetched) || oldSoundings);
    if(!hfNoaaAttempt && !ionAttempt)
    {
      if(!automatic) message = "Wait before retry";
      else if(requestReady(now, noaaNext) && requestReady(now, ionNext)) hfEntryUpdate = false;
      return;
    }
    spaceDownload = space;
    hfRouteUrl(routeSource);
    downloadedAtGeneration = routeGeneration.load();
  }
  routeDownloadSize = 0;
  ionChanged = false;
  ionRetry = noaaRetry = 0;
  spaceChanged = hfChanged = false;
  download.version = CacheVersion;
  download.kind = kind;
  cancel = false;
  worker = 1;
  message = "Downloading";
  if(xTaskCreate(downloadConditions, "dx-https", ConditionsStackSize,
                 weather ? &weatherLocation : nullptr, 1, nullptr) != pdPASS)
  {
    worker = 0;
    message = "No memory for HTTPS";
    nextRequest[kind] = now + 30000;
  }
}

void refreshConditions() { startConditions(); }

bool conditionsTick(bool visible)
{
  if(!visible && routes)
  {
    routes.reset();
    routeCount = 0;
  }
  const bool modelChanged = visible && !weather && routesDirty.exchange(false);
  if(modelChanged) loadRoutes();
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
    bool redraw = visible && (lastMinute != minute || modelChanged || weatherNeedsCheck);
    weatherNeedsCheck = false;
    lastMinute = minute;
    if(visible && !weather)
    {
      const auto online = WiFi.status() == WL_CONNECTED;
      if(hfOnline != online)
      {
        hfOnline = online;
        redraw = true;
      }
      if(millis() - hfLocationCheck >= 1000)
      {
        hfLocationCheck = millis();
        const auto position = home();
        if(!sameLocation(hfLocation, position))
        {
          hfLocation = position;
          propagationMinute = UINT32_MAX;
          redraw = true;
        }
      }
      if(hfPage == HfPage::Overview && clockAvailable() && !receiverBusy() &&
         propagationMinute != uint32_t(minute))
      {
        const auto now = time(nullptr);
        struct tm utc{};
        propagation = {};
        if(ionosphere && gmtime_r(&now, &utc))
        {
          const int year = utc.tm_year + 1900;
          const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
          const auto sun = sunPosition(leap ? 366 : 365, utc.tm_yday, utc.tm_hour + utc.tm_min / 60.0);
          propagation = estimatePropagation(*ionosphere, now, hfLocation,
                                             PropagationTargets[propagationRoute / 2].location, propagationRoute % 2, sun);
        }
        propagationMinute = minute;
        redraw = true;
      }
    }
    if(!visible || !clockAvailable() || WiFi.status() != WL_CONNECTED || receiverBusy() ||
       (weather && !redraw))
      return redraw;
    if(!weather)
    {
      const uint32_t now = millis();
      if((hfEntryUpdate || hfAuto.load()) && now - hfAutoCheck >= 1000 && requestReady(now, nextRequest[1]))
      {
        hfAutoCheck = now;
        startConditions({}, true);
        return conditionsBusy() || redraw;
      }
      return redraw;
    }
    const auto permission = weatherPermission();
    if(!sameLocation(permission.location, home())) return redraw;
    const uint32_t interval = permission.minutes * 60000u;
    if(!interval) return redraw;
    const uint32_t now = millis();
    const auto &cached = current[0];
    const auto age = time(nullptr) - cached.fetched;
    const bool same = sameLocation(roundedWeather(permission.location), {cached.latitude, cached.longitude});
    if(!requestReady(now, nextRequest[0]) ||
       (same && gotWeatherThisBoot && now - lastWeatherSuccessMs < interval) ||
       (same && cached.fetched && age >= 0 && age < interval / 1000)) return redraw;
    startConditions(permission.location);
    return true;
  }
  const auto kind = download.kind;
  auto &message = messages[kind];
  const auto pendingIonAge = ionChanged ? newestSounding(*ionDownload) : 0;
  if(pendingIonAge < ionNewest) ionChanged = false;
  if(state == 2 && !cancel)
  {
#ifdef ATS_LOCAL_FM_LAB
    internetRadio::FlashWriteGuard flash;
    if(!flash) return false;
#endif
    if(receiverBusy()) return false;
    if(kind == 1 && hfChanged)
      mergeHf(download, current[kind]);
    else if(!kind)
    {
      gotWeatherThisBoot = true;
      lastWeatherSuccessMs = millis();
    }
    failures[kind] = 0;
    message = "Updated";
    auto save = [&](auto &value, const char *tmp, const char *path) {
      value.checksum = 0;
      value.checksum = crc32(0, reinterpret_cast<const uint8_t *>(&value), sizeof(value));
      if(!diskAvailable()) return;
      auto file = LittleFS.open(tmp, "w");
      const bool written = file && file.write(reinterpret_cast<const uint8_t *>(&value), sizeof(value)) == sizeof(value);
      file.close();
      if(!written || !LittleFS.rename(tmp, path))
      {
        message = "Cache write failed";
        LittleFS.remove(tmp);
      }
    };
    if(kind == 0 || hfChanged)
    {
      save(download, "/dx-conditions.tmp", cachePath(!kind));
      current[kind] = download;
    }
    if(kind && spaceChanged)
    {
      save(spaceDownload, "/dx-space.tmp", SpacePath);
      space = spaceDownload;
    }
    if(kind && ionChanged)
    {
      save(*ionDownload, "/dx-ion.tmp", IonosondePath);
      ionosphere.swap(ionDownload);
      ionNewest = pendingIonAge;
      ionLoaded = true;
      propagationMinute = UINT32_MAX;
    }
    if(kind && hfNoaaAttempt && routeSource[0])
    {
      if(!routeDownloadSize) message = "Route download failed";
      else if(!cacheRouteDownload()) message = "Route cache unchanged";
    }
  }
  else if(state == 4 || cancel) message = "Cancelled";
  else
  {
    if(failures[kind] < 4) ++failures[kind];
    message = state == 2 ? "NOAA data out of date" : "Download failed";
  }
  routeDownload.reset();
  routeDownloadSize = 0;
  ionDownload.reset();
  if(kind)
  {
    if(hfNoaaAttempt) noaaNext = millis() + std::max<uint32_t>(noaaRetry, hfChanged && !cancel ? 30000 : 300000);
    if(ionAttempt)
    {
      const bool updated = ionChanged && !cancel;
      ionNext = millis() + std::max<uint32_t>(ionRetry, updated ? 900000 : 300000);
      if(state != 4 && !cancel) ionMessage = updated ? "Current" : ionRetry ? "Rate limited" : "Source unavailable";
    }
    hfEntryUpdate = false;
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

void weatherStamp(char *text, size_t size, const Reading &data, uint32_t epoch)
{
  const time_t time = epoch;
  struct tm utc{};
  if(epoch && weatherLocal && data.zone && gmtime_r(&time, &utc))
  {
    auto lastSunday = [&](int month, unsigned day) {
      uint32_t boundary{};
      if(!clockUTCDateTimeToEpoch(utc.tm_year + 1900, month, day, 1, 0, 0, &boundary)) return uint32_t(0);
      const time_t end = boundary;
      struct tm weekday{};
      gmtime_r(&end, &weekday);
      return boundary - weekday.tm_wday * 86400;
    };
    const auto spring = lastSunday(3, 31), autumn = lastSunday(10, 31);
    if(spring && autumn)
    {
      const bool summer = epoch >= spring && epoch < autumn;
      stamp(text, size, epoch + (summer ? 7200 : 3600), summer ? "%H:%M CEST" : "%H:%M CET");
      return;
    }
  }
  stamp(text, size, epoch, "%H:%MZ");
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
  weatherStamp(text, sizeof(text), data, data.firstHour);
  label(text, Left, 134, TH.text_muted);
  weatherStamp(text, sizeof(text), data, data.firstHour + (Hours - 1) * 3600);
  label(text, 132, 134, TH.text_muted);
}

void drawWeather(const Reading &data)
{
  const auto *v = data.values;
  char text[60];
  snprintf(text, sizeof(text), "%.1f C   %.1f mm", v[0], v[1]);
  label(text, 9, 29, TH.text, FONT_SMALL);
  weatherStamp(text, sizeof(text), data, data.measured);
  label(text, 137, 36, TH.text_muted);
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
  label(text, 9, 45, TH.text);
  char rh[8] = "--", dew[8] = "--", pressure[8] = "--";
  if(std::isfinite(data.humidity)) snprintf(rh, sizeof(rh), "%.0f%%", data.humidity);
  if(std::isfinite(data.dewPoint)) snprintf(dew, sizeof(dew), "%.0fC", data.dewPoint);
  if(std::isfinite(data.pressure)) snprintf(pressure, sizeof(pressure), "%.0f", data.pressure);
  snprintf(text, sizeof(text), "RH %s DP %s MSL %s hPa", rh, dew, pressure);
  label(text, 9, 55, TH.text_muted);
  label("7-day forecast", 201, 30, TH.menu_hdr, FONT_SMALL);
  label("Min/Max C   Rain   km/h", 201, 48, TH.text_muted);
  for(unsigned day = 0; day < 7; ++day)
  {
    const bool legacy = !data.days[0] && day < 3 && data.version != CacheVersion;
    const auto dayTime = data.days[day] ? uint32_t(int64_t(data.days[day]) + data.dailyOffset) :
                         legacy && data.firstDay ? data.firstDay + day * 86400 : 0;
    char date[8], cells[4][8] = {"--", "--", "--", "--"};
    if(dayTime) stamp(date, sizeof(date), dayTime, "%a");
    else snprintf(date, sizeof(date), "%u", day + 1);
    for(unsigned i = 0; i < 4; ++i)
    {
      const auto value = legacy && i < 3 ? v[3 + day * 3 + i] :
                         data.days[day] ? data.forecast[day][i] : NAN;
      if(std::isfinite(value)) snprintf(cells[i], sizeof(cells[i]), i == 2 ? "%.0f%%" : "%.0f", value);
    }
    snprintf(text, sizeof(text), "%s %s/%s %s %s", date, cells[0], cells[1], cells[2], cells[3]);
    label(text, 201, 59 + day * 12, dayTime ? TH.text : TH.text_muted);
  }
  label("Tropo unavailable", 201, 141, TH.text_muted);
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
  char text[70], date[23];
  if(data.secondTime)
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
  const bool utc = clockAvailable();
  const auto now = utc ? time(nullptr) : 0;
  const bool valid = utc && hfLocation.valid() && propagationMinute != UINT32_MAX;
  const bool complete = valid && propagation.covered && propagation.covered == propagation.hops &&
                        now >= propagation.oldest && now - propagation.oldest <= SoundingAge;
  const auto &target = PropagationTargets[propagationRoute / 2];
  snprintf(text, sizeof(text), "%s / %s%s", target.name, propagationRoute % 2 ? "long" : "short",
           valid && propagation.hops ? "" : " path");
  label(text, 9, 73, TH.menu_hdr);
  if(valid && propagation.hops)
  {
    if(std::isfinite(propagation.azimuth))
      snprintf(text, sizeof(text), "%.0f km / %.0f deg / %u/%u sunlit", propagation.kilometres, propagation.azimuth,
               propagation.sunlit, propagation.hops);
    else snprintf(text, sizeof(text), "%.0f km / %u/%u sunlit", propagation.kilometres, propagation.sunlit, propagation.hops);
    label(text, 129, 73, TH.text_muted);
  }
  if(complete)
  {
    snprintf(text, sizeof(text), "MUF %.1f-%.1f MHz  %ld min  Q%u / %.0f km",
             propagation.lowerMuf, propagation.upperMuf, long((now - propagation.oldest) / 60),
             propagation.quality, propagation.farthestStationKm);
    label(text, 9, 86, TH.text);
  }
  else
  {
    const char *reason = !utc ? "UTC unavailable" : !hfLocation.valid() ? "Set QTH" :
      conditionsBusy() && ionAttempt ? "Loading" : !ionosphere && WiFi.status() != WL_CONNECTED ? "No Wi-Fi" :
      !ionosphere ? ionMessage : !ionNewest || now < ionNewest || now - ionNewest >= SoundingAge ?
      "Stale cache" : !valid || !propagation.hops ? "Path unavailable" :
      propagation.covered == 0 ? "No path coverage" : "Partial coverage";
    snprintf(text, sizeof(text), "KC2G: %s", reason);
    label(text, 9, 86, TH.text_warn);
  }
  constexpr const char *bands[] = {"160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m"};
  constexpr float frequencies[] = {1.9f, 3.65f, 5.357f, 7.1f, 10.12f, 14.15f, 18.1f, 21.2f, 24.94f, 28.5f};
  for(unsigned i = 0; i < sizeof(bands) / sizeof(*bands); ++i)
  {
    const auto mhz = frequencies[i];
    const char *state = i == 0 ? "MF" : !complete ? "?" :
      mhz < propagation.lowerMuf ? "below" : mhz > propagation.upperMuf ? "above" : "near";
    snprintf(text, sizeof(text), "%s %s", bands[i], state);
    label(text, 9 + (i % 5) * 62, 99 + (i / 5) * 13, TH.text);
  }
  const bool nvis = valid && propagation.localUtc && now >= propagation.localUtc &&
                    now - propagation.localUtc <= SoundingAge;
  if(nvis) snprintf(text, sizeof(text), "NVIS foF2 %.1f MHz / Hold+turn: route", propagation.localFof2);
  else snprintf(text, sizeof(text), "NVIS unavailable / Hold+turn: route");
  label(text, 9, 128, TH.text_muted);
  char fetched[15];
  stamp(fetched, sizeof(fetched), ionosphere ? ionosphere->fetched : 0, "%H:%MZ");
  stamp(date, sizeof(date), now, "%H:%MZ");
  if(hfLocation.valid())
    snprintf(text, sizeof(text), "%.2f %.2f / %s / KC2G fetch %s",
             hfLocation.latitude / 1e6, hfLocation.longitude / 1e6, date, fetched);
  else snprintf(text, sizeof(text), "%s / KC2G fetch %s", date, fetched);
  label(text, 9, 138, TH.text_muted);
}

void drawImported()
{
  char text[52];
  if(const auto *prediction = selectedRoute())
  {
    const auto &route = *prediction;
    snprintf(text, sizeof(text), "P.533 %s / %s path", route.target, route.path ? "long" : "short");
    label(text, 9, 74, TH.menu_hdr);
    const int band = hfBandOf(route.hz);
    snprintf(text, sizeof(text), "%s  %.3f MHz  %02uZ / %04u-%02u", band >= 0 ? HfBands[band] : "HF",
             route.hz / 1e6, route.hour, route.year, route.month);
    label(text, 9, 87, TH.text);
    if(route.basicMufHz && route.operationalMufHz)
    {
      snprintf(text, sizeof(text), "MUF %.2f / operational %.2f MHz", route.basicMufHz / 1e6, route.operationalMufHz / 1e6);
      label(text, 9, 100, TH.text);
    }
    else label("MUF incomplete", 9, 100, TH.text_muted);
    const bool meets = route.reliability >= route.required * 100;
    snprintf(text, sizeof(text), "Basic REL %.2f%% (target %u%%)  %s", route.reliability / 100.0,
             route.required, meets ? "MEETS" : "BELOW");
    label(text, 9, 113, meets ? TH.text : TH.text_warn);
    label("Monthly model  |  Other frequencies UNKNOWN", 9, 126, TH.text_muted);
    label("Hold+turn: target/path/frequency", 9, 137, TH.text_muted);
    return;
  }
  label(!clockAvailable() ? "Set UTC for route model" : !hfLocation.valid() ? "Set receiver QTH" :
        routeCount ? "No P.533 result for this QTH / UTC slot" : "No optional P.533 reports",
        9, 79, TH.menu_hdr);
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
  const uint32_t now = clockGetDate(nullptr, nullptr, nullptr, nullptr) ? uint32_t(time(nullptr)) : 0;
  snprintf(text, sizeof(text), "%s %s / RX history", HfBands[activityBand], HfModes[activityMode]);
  label(text, 9, 29, TH.text, FONT_SMALL);
  label("Window    Heard   Calls~   Monitoring    Best SNR", 9, 51, TH.text_muted);
  constexpr unsigned windows[] = {900, 3600, 86400};
  const char *const names[] = {"15 min", "60 min", "24 h"};
  HfActivitySummary day{};
  for(unsigned i = 0; i < 3; ++i)
  {
    const auto data = hfActivity(activityBand, now > windows[i] ? now - windows[i] : 0, now, activityMode);
    if(i == 2) day = data;
    const int y = 67 + i * 15;
    if(!data.monitoredSeconds && !data.decodes)
      snprintf(text, sizeof(text), "%-9s %s", names[i], now ? "Not monitored" : "UTC unavailable");
    else
    {
      char snr[10] = "--";
      if(std::isfinite(data.snr)) snprintf(snr, sizeof(snr), "%+.0f dB", data.snr);
      snprintf(text, sizeof(text), "%-6s %c %5u   %4u%c   %5um%02us    %s", names[i], data.partial ? '*' : ' ',
               data.decodes, data.calls, data.saturated ? '+' : ' ',
               data.monitoredSeconds / 60, data.monitoredSeconds % 60, snr);
    }
    label(text, 9, y, TH.text);
  }
  stamp(date, sizeof(date), day.last, "%d %b %H:%MZ");
  char path[13] = "--";
  if(std::isfinite(day.kilometres)) snprintf(path, sizeof(path), "%.0f km", day.kilometres);
  snprintf(text, sizeof(text), "Last %s  Max %s  No UTC %u", date, path, hfUndated(activityBand, activityMode));
  label(text, 9, 116, TH.text);
  uint32_t etmTime;
  const auto count = etmLastCount(etmTime);
  stamp(date, sizeof(date), etmTime, "%d %b %H:%MZ");
  if(etmTime || count) snprintf(text, sizeof(text), "ETM / separate scan: %u hits @ %s", count, date);
  else strlcpy(text, "ETM / no saved scan", sizeof(text));
  label(text, 9, 130, TH.text_muted);
  label("* Partial window  |  Hold+turn: band/mode", 9, 145, TH.text_muted);
}

void drawSpaceWeather(const Reading &data)
{
  char text[50], date[23], value[15];
  const SpaceAlert *alerts[6];
  const unsigned count = activeAlerts(alerts);
  if(alertSelection >= count + 2) alertSelection = 1;
  if(alertSelection == 1)
  {
    label("D-RAP  /  modeled D-region absorption", 9, 32, TH.menu_hdr);
    if(space.drap.utc)
    {
      unsigned peak = 0;
      for(const auto &row : space.drap.cells)
        for(const auto cell : row) peak = std::max(peak, unsigned(cell));
      snprintf(text, sizeof(text), "Global maximum %.1f MHz", peak / 10.0);
      label(text, 9, 49, TH.text, FONT_SMALL);
      if(hfLocation.valid())
      {
        snprintf(text, sizeof(text), "QTH 20 x 20 deg cell max %.1f MHz", space.drap.regional(hfLocation) / 10.0);
        label(text, 9, 69, TH.text);
      }
      label("Estimated highest frequency with 1 dB loss", 9, 82, TH.text_muted);
      stamp(date, sizeof(date), space.drap.utc, "%d %b %H:%MZ");
      snprintf(text, sizeof(text), "Model %s  %s", date, age(space.drap.utc, 900));
      label(text, 9, 96, TH.text);
    }
    else label("No cached D-RAP grid", 9, 55, TH.text_muted);
    stamp(date, sizeof(date), space.alertsChecked, "%d %b %H:%MZ");
    snprintf(text, sizeof(text), "NOAA alerts %u  |  Checked %s", count, date);
    label(text, 9, 115, TH.text);
    label("foF2: no ionosonde data", 9, 128, TH.text_muted);
    label("Hold+turn: observations / D-RAP / alerts", 9, 139, TH.text_muted);
    return;
  }
  if(alertSelection > 1)
  {
    const auto &alert = *alerts[alertSelection - 2];
    const char *kinds[] = {"WATCH", "WARNING", "ALERT"};
    snprintf(text, sizeof(text), "%s %s  #%u  [%u/%u]", kinds[unsigned(alert.kind)], alert.code,
             alert.serial, alertSelection - 1, count);
    label(text, 9, 33, TH.menu_hdr, FONT_SMALL);
    label(alert.title, 9, 55, TH.text);
    stamp(date, sizeof(date), alert.issue, "%d %b %H:%MZ");
    snprintf(text, sizeof(text), "Issued %s", date);
    label(text, 9, 73, TH.text);
    stamp(date, sizeof(date), alert.starts, "%d %b %H:%MZ");
    snprintf(text, sizeof(text), "From %s", date);
    label(text, 9, 87, TH.text);
    stamp(date, sizeof(date), alert.expires, "%d %b %H:%MZ");
    snprintf(text, sizeof(text), "%s %s", alert.kind == AlertKind::Alert ? "Shown until" : "Expires", date);
    label(text, 9, 101, TH.text);
    stamp(date, sizeof(date), space.alertsChecked, "%d %b %H:%MZ");
    snprintf(text, sizeof(text), "Feed %s  %s", date, age(space.alertsChecked, 3600));
    label(text, 9, 117, TH.text_muted);
    label("Hold+turn: observations / D-RAP / alerts", 9, 134, TH.text_muted);
    return;
  }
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
  label("Hold+turn: D-RAP / alerts", 9, 139, TH.text_muted);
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
  const char *const titles[] = {"HF Overview", "Greyline", "Solar History", "Band Activity", "Space Weather", "Imported P.533"};
  char text[55];
  label(weather ? "Weather" : titles[int(hfPage)], 9, 4, TH.menu_hdr, FONT_SMALL);
  label(weather ? "Open-Meteo" : hfPage == HfPage::Activity ? "Local reception" :
        hfPage == HfPage::Overview ? "MUF estimate" : hfPage == HfPage::Imported ? "Local HFR" : "NOAA SWPC",
        210, 8, TH.text_muted);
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
    case HfPage::Imported: drawImported(); break;
    case HfPage::Count:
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
  label(weather ? "Click: back  Hold: send & refresh  Hold+turn: time" :
        conditionsBusy() ? "Turn: pages  Click: back  Hold: cancel" : "Turn: pages  Click: back  Hold: refresh",
        9, 160, TH.text);
}
} // namespace dx
