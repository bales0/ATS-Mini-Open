#include "RadioCatalog.h"

#ifdef ATS_UNIVERSAL
#include "Common.h"
#include "Utils.h"
#include <radio_text.h>
#include <stream_headers.h>
#include <catalog_json.h>
#include <esp_stream.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <new>

namespace radioCatalog {
namespace {
constexpr char pool[] = "all.api.radio-browser.info";
constexpr unsigned responseLimit = 32768;
std::mutex mutex;
Status current;
std::atomic<unsigned> generation{0};
Entry *entries = nullptr;
Entry *history = nullptr;
unsigned historyCount = 0;
struct Request {
  Filter filter;
  unsigned offset, generation;
  char value[65]{};
};
Request pending{};
Request recent{};
bool workerActive = false;
char clickUuid[37]{};
char logoUuid[37]{};
unsigned logoGeneration = 0;
Logo logo;
LogoState logoState = LogoState::Idle;
char preferred[64]{};
char servers[5][64]{};
unsigned serverCount = 0;
std::atomic<unsigned long> retryAt{0};

bool validUuid(const char *id)
{
  if(strlen(id) != 36) return false;
  for(unsigned i = 0; i != 36; ++i) {
    if(i == 8 || i == 13 || i == 18 || i == 23) {
      if(id[i] != '-') return false;
    } else if(!isxdigit(static_cast<unsigned char>(id[i]))) return false;
  }
  return true;
}

bool trustedHost(const char *name)
{
  const std::string_view host(name), suffix(".api.radio-browser.info");
  if(host.size() <= suffix.size() || host.size() >= sizeof(preferred) ||
     host.substr(host.size() - suffix.size()) != suffix) return false;
  for(char ch : host.substr(0, host.size() - suffix.size()))
    if(!(ch >= 'a' && ch <= 'z') && !(ch >= '0' && ch <= '9') && ch != '-') return false;
  return true;
}

struct ResponseHeaders {
  unsigned retry = 0;
  ats::localfm::StreamUrl *location = nullptr;
};

esp_err_t header(esp_http_client_event_t *event)
{
  if(event->event_id != HTTP_EVENT_ON_HEADER || !event->header_key || !event->header_value) return ESP_OK;
  auto &headers = *static_cast<ResponseHeaders *>(event->user_data);
  if(!strcasecmp(event->header_key, "Retry-After")) {
    char *end;
    const auto seconds = strtoul(event->header_value, &end, 10);
    if(!*end && seconds) headers.retry = std::min(seconds, 3600ul);
  } else if(headers.location && !strcasecmp(event->header_key, "Location") &&
            strlcpy(headers.location->data(), event->header_value, headers.location->size()) >= headers.location->size()) {
    headers.location->front() = 0;
  }
  return ESP_OK;
}

int download(const char *host, const char *path, unsigned id, char *body,
             unsigned limit = responseLimit, unsigned *length = nullptr,
             ats::localfm::StreamUrl *location = nullptr)
{
  char url[ats::localfm::StreamHeaders::maxUrl + 32], tlsName[254], authority[256];
  if(host) {
    if(snprintf(url, sizeof(url), "https://%s%s", host, path) >= int(sizeof(url))) return 0;
  } else if(std::string_view(path).substr(0, 8) != "https://" ||
            !ats::localfm::pinPublicStreamUrl(path, tlsName, authority, url, sizeof(url))) return 0;
  const auto started = millis();
  ResponseHeaders headers{0, location};
  esp_http_client_config_t config{};
  config.url = url;
  if(!host) config.common_name = tlsName;
  config.user_agent = "ATS-Mini-Open/2.50 (Radio Browser catalog)";
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.disable_auto_redirect = true;
  config.timeout_ms = 2500;
  config.event_handler = header;
  config.user_data = &headers;
  auto client = esp_http_client_init(&config);
  if(!client) return 0;
  if(!host && esp_http_client_set_header(client, "Host", authority) != ESP_OK) {
    esp_http_client_cleanup(client);
    return 0;
  }
  int result = 0;
  if(esp_http_client_open(client, 0) == ESP_OK && (!id || id == generation)) {
    const auto declared = esp_http_client_fetch_headers(client);
    const int code = esp_http_client_get_status_code(client);
    if(code == 200 && declared <= limit) {
      unsigned used = 0;
      while(used < limit && (!id || id == generation) && millis() - started < 9000 &&
            !esp_http_client_is_complete_data_received(client)) {
        const auto n = esp_http_client_read(client, body + used, std::min(1024u, limit - used));
        if(n <= 0 || (!length && memchr(body + used, 0, n))) break;
        used += n;
      }
      if(used && (!id || id == generation) && esp_http_client_is_complete_data_received(client)) {
        body[used] = 0;
        if(length) *length = used;
        result = 200;
      } else if(location && used == limit) result = 413;
    } else if(location && (code == 301 || code == 302 || code == 303 || code == 307 || code == 308)) {
      result = code;
    } else if(location && code == 200) {
      result = 413;
    } else if(!location && (code == 429 || (code >= 500 && headers.retry))) {
      retryAt = millis() + (headers.retry ? headers.retry : 30u) * 1000ul;
      result = 429;
    }
  }
  esp_http_client_cleanup(client);
  return result;
}

const char *stringField(const cJSON *item, const char *name)
{
  const auto *value = cJSON_GetObjectItemCaseSensitive(item, name);
  return cJSON_IsString(value) && value->valuestring ? value->valuestring : "";
}

// Keep cJSON's transient allocation bounded to one object with shallow nesting.
template<typename Consume>
bool parseList(char *text, unsigned limit, Consume consume)
{
  return ats::localfm::splitCatalogObjects(text, limit, [&](std::string_view field) {
    auto *end = text + (field.data() - text) + field.size();
    const char saved = *end;
    *end = 0;
    auto *object = cJSON_ParseWithOpts(field.data(), nullptr, true);
    *end = saved;
    if(!object) return false;
    consume(object);
    cJSON_Delete(object);
    return true;
  });
}

void addStation(Entry *result, unsigned &count, const cJSON *item)
{
  const char *uuid = stringField(item, "stationuuid");
  const char *url = stringField(item, "url_resolved");
  if(!*url) url = stringField(item, "url");
  const char *name = stringField(item, "name");
  const auto *check = cJSON_GetObjectItemCaseSensitive(item, "lastcheckok");
  if(!validUuid(uuid) || !*name || !ats::localfm::validStreamUrl(url) ||
     (cJSON_IsNumber(check) && !check->valueint)) return;
  for(unsigned i = 0; i < count; ++i) if(!strcasecmp(result[i].uuid, uuid)) return;
  auto &entry = result[count++];
  strlcpy(entry.uuid, uuid, sizeof(entry.uuid));
  strlcpy(entry.station.url, url, sizeof(entry.station.url));
  ats::localfm::copyRadioText(entry.station.name, sizeof(entry.station.name), name);
  ats::localfm::copyRadioText(entry.codec, sizeof(entry.codec), stringField(item, "codec"));
  strlcpy(entry.country, stringField(item, "countrycode"), sizeof(entry.country));
  const auto *rate = cJSON_GetObjectItemCaseSensitive(item, "bitrate");
  const auto *hls = cJSON_GetObjectItemCaseSensitive(item, "hls");
  entry.bitrate = cJSON_IsNumber(rate) && rate->valueint >= 0 ? rate->valueint : 0;
  entry.hls = cJSON_IsNumber(hls) && hls->valueint == 1;
}

void query(const Request &request, char *path, size_t capacity)
{
  char encoded[193];
  unsigned length = 0;
  static constexpr char hex[] = "0123456789ABCDEF";
  for(unsigned char c : std::string_view(request.value)) {
    if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
       c == '-' || c == '_' || c == '.' || c == '~') encoded[length++] = c;
    else {
      encoded[length++] = '%';
      encoded[length++] = hex[c >> 4];
      encoded[length++] = hex[c & 15];
    }
  }
  encoded[length] = 0;
  static constexpr const char *keys[] = {"", "name", "countrycode", "tag", "language"};
  const auto *key = keys[static_cast<unsigned>(request.filter)];
  snprintf(path, capacity, "/json/stations/search?hidebroken=true&limit=%u&offset=%u&order=clickcount&reverse=true%s%s%s%s",
           pageSize, request.offset, *key ? "&" : "", key, *key ? "=" : "", encoded);
}

State fetch(const Request &request, char *body, Entry *result, unsigned &count, bool &more)
{
  if(WiFi.status() != WL_CONNECTED) return State::Offline;
  if(!clockGetDate(nullptr, nullptr, nullptr, nullptr)) return State::Clock;
  if(internetRadio::busy() && heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 24576)
    return State::Memory;
  if(retryAt && static_cast<int32_t>(retryAt - millis()) > 0) return State::Limited;
  if(!serverCount && download(pool, "/json/servers", request.generation, body) == 200) {
    if(!parseList(body, 64, [](const cJSON *item) {
      const auto *name = stringField(item, "name");
      if(serverCount < 5 && trustedHost(name)) strlcpy(servers[serverCount++], name, sizeof(servers[0]));
    })) serverCount = 0;
  }
  char path[340];
  query(request, path, sizeof(path));
  const char *hosts[] = {*preferred ? preferred : serverCount ? servers[esp_random() % serverCount] : pool,
                         serverCount > 1 ? servers[esp_random() % serverCount] : "de1.api.radio-browser.info",
                         "fi1.api.radio-browser.info"};
  for(const char *host : hosts) {
    if(request.generation != generation) break;
    const int status = download(host, path, request.generation, body);
    if(status == 429) return State::Limited;
    if(status != 200) continue;
    unsigned received = 0;
    count = 0;
    if(!parseList(body, pageSize, [&](const cJSON *item) { ++received; addStation(result, count, item); }))
      return State::Invalid;
    strlcpy(preferred, host, sizeof(preferred));
    more = received == pageSize;
    return State::Ready;
  }
  return State::Http;
}

LogoState fetchLogo(const char *uuid, char *body, unsigned &size, const char *&type)
{
  using namespace ats::localfm;
  if(!body || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 24576)
    return LogoState::Memory;
  if(WiFi.status() != WL_CONNECTED || !clockGetDate(nullptr, nullptr, nullptr, nullptr) ||
     (retryAt && static_cast<int32_t>(retryAt - millis()) > 0)) return LogoState::Unavailable;
  char path[80];
  StreamUrl url{};
  snprintf(path, sizeof(path), "/json/stations/byuuid?uuids=%s", uuid);
  if(download(*preferred ? preferred : pool, path, 0, body) != 200 ||
     !parseList(body, 1, [&](const cJSON *item) {
       if(strcasecmp(stringField(item, "stationuuid"), uuid)) return;
       const std::string_view favicon = stringField(item, "favicon");
       if(!validStreamUrl(favicon)) return;
       if(favicon.substr(0, 7) == "http://") {
         if(snprintf(url.data(), url.size(), "https://%s", favicon.data() + 7) >= int(url.size())) url.front() = 0;
       } else strlcpy(url.data(), favicon.data(), url.size());
     })) return LogoState::Unavailable;
  if(!url.front()) return LogoState::Missing;
  for(unsigned hop = 0; hop <= 2; ++hop) {
    StreamUrl location{};
    const auto code = download(nullptr, url.data(), 0, body, responseLimit, &size, &location);
    if(code == 200) {
      if(size >= 8 && !memcmp(body, "\x89PNG\r\n\x1a\n", 8)) type = "image/png";
      else if(size >= 3 && !memcmp(body, "\xff\xd8\xff", 3)) type = "image/jpeg";
      return type ? LogoState::Ready : LogoState::Unsupported;
    }
    if(code == 413) return LogoState::Unsupported;
    if(hop == 2 || !location.front() || !resolveStreamUrl(url.data(), location.data(), url)) break;
  }
  return LogoState::Unavailable;
}

void worker(void *)
{
  for(;;) {
    Request request;
    char uuid[37]{};
    char image[37]{};
    unsigned imageGeneration = 0;
    {
      const std::lock_guard<std::mutex> guard(mutex);
      request = pending;
      pending.generation = 0;
      std::swap(uuid, clickUuid);
      std::swap(image, logoUuid);
      imageGeneration = logoGeneration;
      if(!request.generation && !*uuid && !*image) { workerActive = false; break; }
    }
    auto *body = static_cast<char *>(heap_caps_malloc(responseLimit + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if(request.generation) {
      auto *result = static_cast<Entry *>(heap_caps_calloc(pageSize, sizeof(Entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if(result) for(unsigned i = 0; i < pageSize; ++i) new (result + i) Entry;
      unsigned count = 0;
      bool more = false;
      const auto state = body && result ? fetch(request, body, result, count, more) : State::Memory;
      const std::lock_guard<std::mutex> guard(mutex);
      if(request.generation == generation) {
        heap_caps_free(entries);
        entries = state == State::Ready ? result : nullptr;
        current = {state, request.generation, state == State::Ready ? count : 0, request.offset, more};
        if(entries) result = nullptr;
      }
      heap_caps_free(result);
    }
    if(body && *uuid && WiFi.status() == WL_CONNECTED && clockGetDate(nullptr, nullptr, nullptr, nullptr) &&
       (!retryAt || static_cast<int32_t>(retryAt - millis()) <= 0)) {
      char path[48];
      snprintf(path, sizeof(path), "/json/url/%s", uuid);
      download(*preferred ? preferred : pool, path, generation, body);
    }
    if(*image) {
      unsigned size = 0;
      const char *type = nullptr;
      const auto state = fetchLogo(image, body, size, type);
      const std::lock_guard<std::mutex> guard(mutex);
      if(imageGeneration == logoGeneration) {
        logoState = state;
        if(state == LogoState::Ready) {
          auto *compact = static_cast<char *>(heap_caps_realloc(body, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
          logo = {std::shared_ptr<const uint8_t>(reinterpret_cast<uint8_t *>(compact ? compact : body), heap_caps_free),
                  size, type};
          body = nullptr;
        }
      }
    }
    heap_caps_free(body);
  }
  vTaskDelete(nullptr);
}

bool ensureWorker()
{
  if(workerActive) return true;
  workerActive = xTaskCreate(worker, "radioCatalog", 6144, nullptr, 0, nullptr) == pdPASS;
  return workerActive;
}
}

bool search(Filter filter, std::string_view value, unsigned offset)
{
  if(value.size() >= sizeof(pending.value) || value.find('\0') != value.npos || offset > 20000 ||
     static_cast<unsigned>(filter) > static_cast<unsigned>(Filter::Language) ||
     (filter == Filter::Country && (value.size() != 2 || value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != value.npos)))
    return false;
  const std::lock_guard<std::mutex> guard(mutex);
  pending = {filter, offset, ++generation};
  std::copy(value.begin(), value.end(), pending.value);
  recent = pending;
  heap_caps_free(entries);
  entries = nullptr;
  current = {State::Loading, generation, 0, offset};
  if(ensureWorker()) return true;
  pending.generation = 0;
  current.state = State::Memory;
  return false;
}

bool page(bool next)
{
  Request request;
  {
    const std::lock_guard<std::mutex> guard(mutex);
    if(current.state != State::Ready || (next ? !current.more : !current.offset)) return false;
    request = recent;
  }
  return search(request.filter, request.value, next ? request.offset + pageSize : request.offset - pageSize);
}

void cancel()
{
  const std::lock_guard<std::mutex> guard(mutex);
  current = {State::Idle, ++generation};
  pending.generation = 0;
  heap_caps_free(entries);
  entries = nullptr;
}

Status status() { const std::lock_guard<std::mutex> guard(mutex); return current; }

bool read(unsigned id, unsigned index, Entry &entry)
{
  const std::lock_guard<std::mutex> guard(mutex);
  if(!entries || id != current.generation || index >= current.count) return false;
  entry = entries[index];
  return true;
}

void reportPlay(const internetRadio::Station &station, const char *uuid)
{
  if(!validUuid(uuid)) return;
  const std::lock_guard<std::mutex> guard(mutex);
  if(!history) {
    history = static_cast<Entry *>(heap_caps_malloc(pageSize * sizeof(Entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if(history) for(unsigned i = 0; i < pageSize; ++i) new (history + i) Entry;
  }
  if(history) {
    unsigned at = 0;
    while(at < historyCount && strcasecmp(history[at].uuid, uuid)) ++at;
    if(at == historyCount && historyCount < pageSize) ++historyCount;
    at = std::min(at, pageSize - 1);
    std::move_backward(history, history + at, history + at + 1);
    history[0] = {};
    history[0].station = station;
    strlcpy(history[0].uuid, uuid, sizeof(history[0].uuid));
  }
  strlcpy(clickUuid, uuid, sizeof(clickUuid));
  ensureWorker();
}

unsigned recentCount() { const std::lock_guard<std::mutex> guard(mutex); return historyCount; }

bool readRecent(unsigned index, Entry &entry)
{
  const std::lock_guard<std::mutex> guard(mutex);
  if(index >= historyCount) return false;
  entry = history[index];
  return true;
}

void clearRecent()
{
  const std::lock_guard<std::mutex> guard(mutex);
  heap_caps_free(history);
  history = nullptr;
  historyCount = 0;
}

void clearLogo()
{
  const std::lock_guard<std::mutex> guard(mutex);
  ++logoGeneration;
  logoUuid[0] = 0;
  logoState = LogoState::Idle;
  logo = {};
}

void requestPlayingLogo(const char *uuid)
{
  if(!validUuid(uuid)) return;
  const std::lock_guard<std::mutex> guard(mutex);
  strlcpy(logoUuid, uuid, sizeof(logoUuid));
  logoState = ensureWorker() ? LogoState::Loading : LogoState::Memory;
  if(logoState == LogoState::Memory) logoUuid[0] = 0;
}

LogoState logoStatus() { const std::lock_guard<std::mutex> guard(mutex); return logoState; }

Logo readLogo()
{
  const std::lock_guard<std::mutex> guard(mutex);
  return logo;
}
}
#endif
