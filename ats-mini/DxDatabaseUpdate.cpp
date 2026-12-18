#include "DxDatabaseUpdate.h"
#include "DxStations.h"
#include "DxManifest.h"

#include "Common.h"
#include "Digital.h"
#if defined(ATS_ADC1_MOD) && defined(ATS_LOCAL_FM_LAB)
#include "DigitalEngine.h"
#endif
#include "InternetRadio.h"
#include "Storage.h"
#include "Utils.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <atomic>
#include <ctime>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <mbedtls/sha256.h>

namespace dx {
namespace {

constexpr Kind kinds[] = {Kind::Fm, Kind::Shortwave, Kind::Cty};
constexpr size_t manifestLimit = 1536, reserve = 65536;
constexpr uint32_t timeout = 45000;
enum class Update {
  Idle, Downloading, Queued, Current, Installed, Failed, Cancelled, ManifestError, NoSpace, PayloadError
};
struct Settings {
  char url[240];
  uint32_t minutes;
};
struct Source {
  std::atomic<Update> result{Update::Idle};
  std::atomic<uint32_t> success{0};
  std::atomic<bool> requested{false};
  char etag[96]{};
  uint32_t checksum = 0, next = 0;
  unsigned failures = 0;
} sources[3];
struct Job {
  Kind kind;
  Settings settings;
  uint32_t started;
  char sentEtag[96], receivedEtag[96];
  uint32_t checksum, installedSource;
} job;
std::atomic<bool> transfer{false}, running{false}, cancelled{false};
std::atomic<unsigned> generation{1};
std::atomic<Update> completed{Update::Idle};

Source &state(Kind kind) { return sources[unsigned(kind) - 1]; }

bool receiverBusy()
{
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

bool httpsUrl(const char *url)
{
  if(strncmp(url, "https://", 8) || strlen(url) >= sizeof(Settings::url)) return false;
  const char *path = strchr(url + 8, '/');
  if(!path || path == url + 8 || !path[1] || strpbrk(url, "@\\?#")) return false;
  for(const char *p = url; *p; ++p)
    if(uint8_t(*p) <= ' ' || uint8_t(*p) >= 127) return false;
  return true;
}

Settings readSettings(Kind kind)
{
  Settings result{};
  Preferences settings;
  if(settings.begin("dx-update", true, STORAGE_PARTITION))
    settings.getBytes(databaseKindName(kind), &result, sizeof(result));
  if(!memchr(result.url, 0, sizeof(result.url)) || !httpsUrl(result.url) ||
     (result.minutes && (result.minutes < 15 || result.minutes > 10080))) return {};
  return result;
}

bool stopped()
{
  return cancelled || millis() - job.started >= timeout;
}

bool haveClock() { return clockGetDate(nullptr, nullptr, nullptr, nullptr); }

esp_err_t manifestHeader(esp_http_client_event_t *event)
{
  if(event->event_id == HTTP_EVENT_ON_HEADER && event->header_key && event->header_value &&
     !strcasecmp(event->header_key, "ETag") && strlen(event->header_value) < sizeof(job.receivedEtag) &&
     !strpbrk(event->header_value, "\r\n"))
    strlcpy(job.receivedEtag, event->header_value, sizeof(job.receivedEtag));
  return ESP_OK;
}

template<typename Writer>
int download(const char *url, size_t limit, bool manifest, Writer write)
{
  if(stopped()) return 0;
  esp_http_client_config_t config{};
  config.url = url;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.timeout_ms = 3000;
  config.disable_auto_redirect = true;
  if(manifest) config.event_handler = manifestHeader;
  auto client = esp_http_client_init(&config);
  if(!client) return 0;
  if(manifest && job.sentEtag[0]) esp_http_client_set_header(client, "If-None-Match", job.sentEtag);
  int result = 0;
  if(esp_http_client_open(client, 0) == ESP_OK && !stopped())
  {
    const auto declared = esp_http_client_fetch_headers(client);
    const int code = esp_http_client_get_status_code(client);
    if(code == 304 && manifest && job.sentEtag[0]) result = 304;
    else if(code == 200 && declared <= int64_t(limit))
    {
      uint8_t buffer[1024];
      size_t used = 0;
      while(!stopped() && !esp_http_client_is_complete_data_received(client))
      {
        const int count = esp_http_client_read(client, reinterpret_cast<char *>(buffer), sizeof(buffer));
        if(count == 0 && esp_http_client_is_complete_data_received(client)) break;
        if(count <= 0 || size_t(count) > limit - used || stopped() || !write(buffer, size_t(count)))
        {
          used = 0;
          break;
        }
        used += count;
      }
      if(!stopped() && used && (manifest || used == limit) &&
         esp_http_client_is_complete_data_received(client)) result = 200;
    }
  }
  esp_http_client_cleanup(client);
  return result;
}

Update fetchPackage()
{
  char json[manifestLimit + 1]{};
  size_t used = 0;
  const int code = download(job.settings.url, manifestLimit, true, [&](const uint8_t *data, size_t count) {
    if(memchr(data, 0, count)) return false;
    memcpy(json + used, data, count);
    used += count;
    return true;
  });
  if(code == 304) return Update::Current;
  Manifest manifest{};
  if(stopped()) return Update::Failed;
  if(code != 200 || !parseManifest(json, job.kind, manifest)) return Update::ManifestError;
  if(manifest.source < job.installedSource) return Update::ManifestError;
  if(job.kind == Kind::Shortwave)
  {
    const time_t now = time(nullptr);
    struct tm utc{};
    if(!gmtime_r(&now, &utc)) return Update::ManifestError;
    const unsigned date = (utc.tm_year + 1900) * 10000 + (utc.tm_mon + 1) * 100 + utc.tm_mday;
    if(!dateInRange(date, manifest.first, manifest.last)) return Update::ManifestError;
  }
  char url[sizeof(Settings::url) + sizeof(manifest.payload)];
  const int directory = strrchr(job.settings.url, '/') - job.settings.url + 1;
  snprintf(url, sizeof(url), "%.*s%s", directory, job.settings.url, manifest.payload);

#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return Update::Failed;
#endif
  const char *temporary = uploadPath(job.kind);
  const char *pending = pendingPath(job.kind);
  LittleFS.remove(temporary);
  if(LittleFS.exists(pending)) return Update::Failed;
  const auto total = LittleFS.totalBytes(), allocated = LittleFS.usedBytes();
  const size_t required = (manifest.size + 4095) / 4096 * 4096 + 4096;
  if(allocated >= total || total - allocated <= reserve || required > total - allocated - reserve)
    return Update::NoSpace;
  fs::File file = LittleFS.open(temporary, "w+");
  if(!file) return Update::Failed;
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  bool ok = mbedtls_sha256_starts(&sha, 0) == 0 &&
            download(url, manifest.size, false, [&](const uint8_t *data, size_t count) {
              return !receiverBusy() && mbedtls_sha256_update(&sha, data, count) == 0 &&
                     file.write(data, count) == count;
            }) == 200;
  uint8_t actual[32], bytes[headerSize];
  Header header{};
  ok = ok && mbedtls_sha256_finish(&sha, actual) == 0 &&
       !memcmp(actual, manifest.digest, sizeof(actual)) && !stopped() && file.seek(0) &&
       file.read(bytes, sizeof(bytes)) == sizeof(bytes) && parseHeader(bytes, manifest.size, job.kind, header) &&
       bytes[4] == manifest.version && header.source == manifest.source && header.validFrom == manifest.first &&
       header.validUntil == manifest.last && !strcmp(header.coverage, manifest.coverage);
  mbedtls_sha256_free(&sha);
  file.close();
  if(ok && LittleFS.rename(temporary, pending))
  {
    job.checksum = header.checksum;
    return Update::Queued;
  }
  LittleFS.remove(temporary);
  return Update::PayloadError;
}

void worker(void *)
{
  const auto result = fetchPackage();
  completed = cancelled && result != Update::Queued ? Update::Cancelled : result;
  vTaskDelete(nullptr);
}

void finish(Kind kind, Update result)
{
  auto &source = state(kind);
  source.result = result;
  if(result == Update::Installed || result == Update::Current)
  {
    source.failures = 0;
    const auto now = time(nullptr);
    if(now > 0) source.success = uint32_t(now);
    if(result == Update::Installed)
    {
      strlcpy(source.etag, job.receivedEtag, sizeof(source.etag));
      source.checksum = job.checksum;
    }
    source.next = millis() + std::max<uint32_t>(job.settings.minutes, 1) * 60000;
  }
  else
  {
    if(source.failures < 6) ++source.failures;
    source.next = millis() + (30000u << source.failures);
  }
}

} // namespace

bool takeDatabaseTransfer() { return !transfer.exchange(true); }
bool databaseTransferActive() { return transfer; }
void releaseDatabaseTransfer() { transfer = false; }

bool setDatabaseUpdate(Kind kind, const char *url, unsigned minutes)
{
  if((*url && !httpsUrl(url)) || (minutes && (!*url || minutes < 15 || minutes > 10080)) ||
     receiverBusy() || databaseTransferActive() || state(kind).result == Update::Queued) return false;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Settings config{};
  strlcpy(config.url, url, sizeof(config.url));
  config.minutes = minutes;
  Preferences settings;
  if(!settings.begin("dx-update", false, STORAGE_PARTITION) ||
     settings.putBytes(databaseKindName(kind), &config, sizeof(config)) != sizeof(config)) return false;
  ++generation;
  return true;
}

unsigned databaseUpdateInterval(Kind kind) { return readSettings(kind).minutes; }
uint32_t databaseUpdateSuccess(Kind kind) { return state(kind).success; }
void databaseManifestUrl(Kind kind, char (&url)[240])
{
  const auto config = readSettings(kind);
  strlcpy(url, config.url, sizeof(url));
}

bool requestDatabaseUpdate(Kind kind)
{
  if(!readSettings(kind).url[0]) return false;
  state(kind).requested = true;
  return true;
}

void cancelDatabaseUpdate()
{
  cancelled = true;
  for(auto &source : sources) source.requested = false;
}

const char *databaseUpdateStatus(Kind kind)
{
  const auto &source = state(kind);
  if(source.requested) return "Requested";
  switch(source.result.load())
  {
    case Update::Downloading: return "Downloading";
    case Update::Queued: return "Verifying";
    case Update::Current: return "Already current";
    case Update::Installed: return "Installed";
    case Update::Cancelled: return "Cancelled";
    case Update::ManifestError: return "HTTPS or manifest check failed";
    case Update::NoSpace: return "Insufficient LittleFS space";
    case Update::PayloadError: return "Download or package check failed";
    case Update::Failed: return "Update failed";
    default: return "Idle";
  }
}

void databaseUpdateVerified(Kind kind, bool success)
{
  if(kind == job.kind && state(kind).result == Update::Queued)
    finish(kind, success ? Update::Installed : Update::Failed);
}

void tickDatabaseUpdate()
{
  if(running)
  {
    if(receiverBusy() || etmActive() || WiFi.status() != WL_CONNECTED || !haveClock()) cancelled = true;
    const auto result = completed.exchange(Update::Idle);
    if(result == Update::Idle) return;
    running = false;
    releaseDatabaseTransfer();
    if(result == Update::Queued) state(job.kind).result = result;
    else finish(job.kind, result);
  }
  static Settings settings[3]{};
  static unsigned loaded;
  const auto now = millis();
  if(receiverBusy() || etmActive() || WiFi.status() != WL_CONNECTED || !diskAvailable() || !haveClock()) return;
  if(generation != loaded)
  {
    loaded = generation;
    for(auto kind : kinds)
    {
      auto &saved = settings[unsigned(kind) - 1];
      const auto config = readSettings(kind);
      if(strcmp(config.url, saved.url))
      {
        state(kind).etag[0] = 0;
        state(kind).next = 0;
      }
      saved = config;
    }
  }
  for(auto kind : kinds)
  {
    auto &source = state(kind);
    const auto &config = settings[unsigned(kind) - 1];
    if(!config.url[0] || (!source.requested && !config.minutes) ||
       (source.next && int32_t(now - source.next) < 0)) continue;
    if(!takeDatabaseTransfer()) return;
    bool pending = false;
    for(auto candidate : kinds) pending |= LittleFS.exists(pendingPath(candidate));
    if(pending)
    {
      releaseDatabaseTransfer();
      return;
    }
    source.requested = false;
    job = {};
    job.kind = kind;
    job.settings = config;
    job.started = now;
    Header header;
    size_t size;
    if(databaseMetadata(kind, header, size))
    {
      job.installedSource = header.source;
      if(header.checksum == source.checksum)
        strlcpy(job.sentEtag, source.etag, sizeof(job.sentEtag));
    }
    source.result = Update::Downloading;
    cancelled = false;
    running = true;
    if(xTaskCreate(worker, "dx-db-https", 8192, nullptr, 1, nullptr) != pdPASS)
      completed = Update::Failed;
    break;
  }
}

} // namespace dx
