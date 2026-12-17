#include "DxConditions.h"
#include "Common.h"
#include "Digital.h"
#include "DxStations.h"
#include "InternetRadio.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

#include <LittleFS.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <ctime>
#include <memory>

namespace dx {
namespace {

constexpr unsigned BodyLimit = 4096;
constexpr uint32_t CacheVersion = 0x44584132;
struct Reading {
  uint32_t version{}, kind{}, fetched{}, measured{}, secondTime{}, checksum{};
  int32_t latitude{}, longitude{};
  float values[12]{};
};
Reading current[2], download;
Location weatherLocation;
bool weather = true;
std::atomic<int> worker{0};
const char *message = "";
uint32_t nextRequest[2]{};
unsigned failures[2]{};

struct Body { char *bytes; size_t length; uint32_t started; };
esp_err_t collect(esp_http_client_event_t *event)
{
  auto &body = *static_cast<Body *>(event->user_data);
  if(millis() - body.started >= 12000) return ESP_FAIL;
  if(event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
  if(event->data_len < 0 || size_t(event->data_len) > BodyLimit - body.length) return ESP_FAIL;
  memcpy(body.bytes + body.length, event->data, event->data_len);
  body.length += event->data_len;
  return ESP_OK;
}

bool inRange(double number, double minimum, double maximum)
{
  return std::isfinite(number) && number >= minimum && number <= maximum;
}

bool readWeather(const char *text, Reading &result)
{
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
  uint32_t first, second;
  if(!baseMonth || !sMonth || !kMonthNumber || !inRange(sfi, 50, 500) || !inRange(a, 0, 400) ||
     !inRange(kp, 0, 9) ||
     !clockUTCDateTimeToEpoch(year - (sMonth > baseMonth), sMonth, solarDay, 0, 0, 0, &first) ||
     !clockUTCDateTimeToEpoch(year - (kMonthNumber > baseMonth), kMonthNumber, kDay, kTime / 100, kTime % 100, 0, &second))
    return false;
  result.measured = first;
  result.secondTime = second;
  result.values[0] = sfi;
  result.values[1] = a;
  result.values[2] = kp;
  return true;
}

const char *cachePath(bool wx) { return wx ? "/dx-weather.bin" : "/dx-hf.bin"; }

bool validCache(Reading value, unsigned kind)
{
  const uint32_t checksum = value.checksum;
  value.checksum = 0;
  return value.version == CacheVersion && value.kind == kind && value.fetched && value.measured &&
    checksum == crc32(0, reinterpret_cast<const uint8_t *>(&value), sizeof(value));
}

void downloadConditions(void *argument)
{
  const bool wx = argument != nullptr;
  char url[430];
  if(wx)
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,precipitation,wind_speed_10m"
             "&daily=temperature_2m_min,temperature_2m_max,precipitation_probability_max"
             "&forecast_days=3&timezone=GMT&timeformat=unixtime",
             weatherLocation.latitude / 1e6, weatherLocation.longitude / 1e6);
  else strlcpy(url, "https://services.swpc.noaa.gov/text/wwv.txt", sizeof(url));
  auto buffer = static_cast<char *>(heap_caps_malloc(BodyLimit + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  bool ok = false;
  if(buffer)
  {
    Body body{buffer, 0, millis()};
    esp_http_client_config_t config{};
    config.url = url;
    config.event_handler = collect;
    config.user_data = &body;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.timeout_ms = 4000;
    config.disable_auto_redirect = true;
    if(auto client = esp_http_client_init(&config))
    {
      if(esp_http_client_perform(client) == ESP_OK && esp_http_client_get_status_code(client) == 200 &&
         esp_http_client_is_complete_data_received(client))
      {
        buffer[body.length] = 0;
        ok = wx ? readWeather(buffer, download) : readHf(buffer, download);
      }
      esp_http_client_cleanup(client);
    }
    heap_caps_free(buffer);
  }
  if(ok)
  {
    if(wx)
    {
      download.latitude = weatherLocation.latitude;
      download.longitude = weatherLocation.longitude;
    }
    download.fetched = time(nullptr);
    download.checksum = crc32(0, reinterpret_cast<const uint8_t *>(&download), sizeof(download));
  }
  worker = ok ? 2 : 3;
  vTaskDelete(nullptr);
}

} // namespace

bool conditionsBusy() { return worker.load() == 1; }

void openConditions(bool wx)
{
  weather = wx;
  message = "";
  const unsigned kind = !wx;
  if(!current[kind].fetched && diskAvailable())
  {
    auto file = LittleFS.open(cachePath(wx), "r");
    if(file && file.size() == sizeof(Reading))
    {
      Reading value{};
      if(file.read(reinterpret_cast<uint8_t *>(&value), sizeof(value)) == sizeof(value) && validCache(value, kind))
        current[kind] = value;
    }
  }
}

void refreshConditions()
{
  if(worker.load()) { message = "Download busy"; return; }
  if(WiFi.status() != WL_CONNECTED) { message = "Connect Wi-Fi first"; return; }
  if(!clockAvailable()) { message = "Set UTC before HTTPS"; return; }
#ifdef ATS_UNIVERSAL
  if(internetRadio::busy()) { message = "Receiver busy"; return; }
#endif
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) { message = "Receiver busy"; return; }
#endif
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) { message = "Decoder active"; return; }
#endif
  const unsigned kind = !weather;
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
  if(state < 2) return false;
  const auto kind = download.kind;
  if(state == 2)
  {
    current[kind] = download;
    failures[kind] = 0;
    message = "Updated";
    if(diskAvailable())
    {
#ifdef ATS_LOCAL_FM_LAB
      internetRadio::FlashWriteGuard flash;
      if(!flash) return false;
#endif
#ifdef ATS_ADC1_MOD
      if(digitalRunning()) return false;
#endif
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
  else
  {
    if(failures[kind] < 4) ++failures[kind];
    message = "Download failed";
  }
  nextRequest[kind] = millis() + (30000u << failures[kind]);
  worker = 0;
  return visible;
}

void drawConditions(int x, int y, int width)
{
  const auto &data = current[!weather];
  const auto *value = data.values;
  spr.fillRoundRect(x, y, width, 110, 4, TH.menu_bg);
  spr.drawRoundRect(x, y, width, 110, 4, TH.menu_border);
  spr.setTextDatum(MC_DATUM);
  const int cx = x + width / 2;
  spr.setTextColor(TH.menu_hdr);
  spr.drawString(weather ? "Weather" : "HF conditions", cx, y + 10, FONT_SMALL);
  spr.setTextColor(TH.menu_item);
  auto line = [&](const char *text, int row) { spr.drawString(text, cx, y + row, FONT_DEFAULT); };
  char text[38];
  if(weather && data.fetched)
  {
    snprintf(text, sizeof(text), "Open-Meteo %.2f %.2f", data.latitude / 1e6, data.longitude / 1e6);
    line(text, 23);
  }
  else line(weather ? "Open-Meteo" : "NOAA SWPC / WWV", 23);
  if(data.fetched)
  {
    const auto age = time(nullptr) - data.fetched;
    const char *freshness = !clockAvailable() || age < 0 ? "Age ?" :
      age >= (weather ? 3600 : 21600) ? "Stale" : "Cache";
    const time_t stamp = data.fetched;
    struct tm utc{};
    gmtime_r(&stamp, &utc);
    snprintf(text, sizeof(text), "%s %02d-%02d %02d:%02dZ", freshness,
             utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min);
    line(text, 33);
    if(weather)
    {
      snprintf(text, sizeof(text), "%.0f C  %.1f mm  %.0f km/h", value[0], value[1], value[2]);
      line(text, 45);
      for(unsigned d = 0; d < 3; ++d)
      {
        snprintf(text, sizeof(text), "+%u d: %.0f..%.0f C  %.0f %%", d, value[3 + d * 3],
                 value[4 + d * 3], value[5 + d * 3]);
        line(text, 56 + d * 10);
      }
    }
    else
    {
      snprintf(text, sizeof(text), "SFI %.0f  A %.0f", value[0], value[1]);
      line(text, 45);
      const time_t measured = data.measured, kTime = data.secondTime;
      gmtime_r(&measured, &utc);
      strftime(text, sizeof(text), "%Y-%m-%d UTC", &utc);
      line(text, 56);
      gmtime_r(&kTime, &utc);
      snprintf(text, sizeof(text), "Kp %.2f  %02d-%02d %02d:%02dZ", value[2], utc.tm_mon + 1,
               utc.tm_mday, utc.tm_hour, utc.tm_min);
      line(text, 68);
    }
  }
  else line("No cached data", 46);
  if(*message) line(message, 87);
  line(weather ? "Hold: send location" : "Hold: refresh", 101);
}
} // namespace dx
