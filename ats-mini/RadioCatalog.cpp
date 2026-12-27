#include "RadioCatalog.h"

#ifdef ATS_UNIVERSAL
#include "Common.h"
#include "Storage.h"
#include "Utils.h"
#include <Preferences.h>
#include <climits>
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
#include <utility>

namespace radioCatalog {
namespace {
constexpr char pool[] = "all.api.radio-browser.info";
constexpr unsigned responseLimit = 32768;
std::mutex mutex;
Entry *history = nullptr;
unsigned historyCount = 0;
struct SavedHistoryEntry { internetRadio::Station station; char uuid[37]; };
constexpr char historyKey[] = "history1";
bool historyLoaded = false, historyDirty = false;
unsigned long historyDue = 0;
struct Request {
  Filter filter;
  unsigned offset, generation;
  char value[65]{};
  char name[65]{};
};
struct BrowseContext {
  Status current;
  std::atomic<unsigned> generation{0};
  Entry *entries = nullptr;
  unsigned rawCount = 0;
  uint32_t visibleRows = 0;
  Entry *previous = nullptr;
  unsigned previousCount = 0, previousVisible = 0;
  uint32_t previousRows = 0;
  Request pending{}, recent{}, shown{};
  Entry *prefetched = nullptr;
  unsigned prefetchedCount = 0;
  unsigned prefetchedTotal = unknownTotal;
  bool prefetchedMore = false;
  bool prefetchPending = false;
  bool prefetchRunning = false;
  std::atomic<unsigned> prefetchEpoch{0};
};
BrowseContext contexts[2];
BrowseContext &browse(Surface surface) { return contexts[static_cast<unsigned>(surface)]; }
bool workerActive = false;
char clickQueue[8][37]{};
unsigned clickCount = 0;
char logoUuid[37]{};
std::atomic<unsigned> logoGeneration{0};
Logo logo;
LogoState logoState = LogoState::Idle;
char lookupUuid[37]{};
char lookupUrl[513]{};
std::atomic<unsigned> lookupGeneration{0};
bool lookupDone = false;
char preferred[64]{};
char servers[5][64]{};
unsigned serverCount = 0;
std::atomic<unsigned long> retryAt{0};
std::atomic<unsigned> playbackRequests{0}, memoryOrAudioDeferrals{0}, maxConnectMs{0};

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

bool allocateHistory()
{
  if(history) return true;
  history = static_cast<Entry *>(heap_caps_malloc(pageSize * sizeof(Entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if(history) for(unsigned i = 0; i < pageSize; ++i) new (history + i) Entry;
  return history;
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

bool audioWindow(bool starting)
{
  constexpr auto caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  if(heap_caps_get_largest_free_block(caps) < 24576 || heap_caps_get_free_size(caps) < 40000) return false;
  return !internetRadio::busy() || internetRadio::bufferMs() >= (starting ? 1200u : 550u);
}

int download(const char *host, const char *path, const std::atomic<unsigned> *epoch, unsigned id, char *body,
             unsigned limit = responseLimit, unsigned *length = nullptr,
             ats::localfm::StreamUrl *location = nullptr, bool idleOnly = false)
{
  const auto current = [&] {
    return (!epoch || id == epoch->load()) && (!idleOnly || !internetRadio::busy()) &&
           (epoch != &logoGeneration || internetRadio::bufferMs() != 0);
  };
  const auto deferred = [] { ++memoryOrAudioDeferrals; return -1; };
  const auto waitStart = millis();
  while(current() && WiFi.status() == WL_CONNECTED && !audioWindow(true)) {
    if(!internetRadio::busy() || millis() - waitStart >= 12000) return deferred();
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  if(!current() || WiFi.status() != WL_CONNECTED) return 0;
  const auto started = millis();
  char url[ats::localfm::StreamHeaders::maxUrl + 96], tlsName[254], authority[256];
  if(host) {
    if(snprintf(url, sizeof(url), "https://%s%s", host, path) >= int(sizeof(url))) return 0;
  } else if(std::string_view(path).substr(0, 8) != "https://" ||
            !ats::localfm::pinPublicStreamUrl(path, tlsName, authority, url, sizeof(url))) return 0;
  if(!current() || millis() - started >= 9000) return 0;
  if(!audioWindow(true)) return deferred();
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
  if(!current() || !audioWindow(true)) {
    esp_http_client_cleanup(client);
    return current() ? deferred() : 0;
  }
  if(internetRadio::busy()) ++playbackRequests;
  const auto connectStart = millis();
  const auto opened = esp_http_client_open(client, 0);
  maxConnectMs = std::max(maxConnectMs.load(), unsigned(millis() - connectStart));
  if(opened == ESP_OK && current()) {
    const auto declared = esp_http_client_fetch_headers(client);
    const int code = esp_http_client_get_status_code(client);
    if(code == 200 && declared <= limit) {
      unsigned used = 0;
      while(used < limit && current() && audioWindow(false) && millis() - started < 9000 &&
            !esp_http_client_is_complete_data_received(client)) {
        const auto n = esp_http_client_read(client, body + used, std::min(1024u, limit - used));
        if(n <= 0 || (!length && memchr(body + used, 0, n))) break;
        used += n;
      }
      if(used && current() && esp_http_client_is_complete_data_received(client)) {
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
  return !result && current() && !audioWindow(false) ? deferred() : result;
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

void addCategory(Entry *result, unsigned &count, const cJSON *item, Filter filter)
{
  const char *name = stringField(item, "name");
  const bool country = filter == Filter::Countries;
  const char *key = country ? stringField(item, "iso_3166_1") : name;
  if(!*name || !*key || strlen(key) > 64 ||
     (country && (strlen(key) != 2 || strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") != 2))) return;
  auto &entry = result[count++];
  strlcpy(entry.station.url, key, sizeof(entry.station.url));
  ats::localfm::copyRadioText(entry.station.name, sizeof(entry.station.name), name);
  const auto *total = cJSON_GetObjectItemCaseSensitive(item, "stationcount");
  entry.stationCount = cJSON_IsNumber(total) && total->valueint > 0 ? total->valueint :
                       strtoul(stringField(item, "stationcount"), nullptr, 10);
  if(country) strlcpy(entry.country, key, sizeof(entry.country));
}

void encodeQuery(std::string_view value, char (&encoded)[193])
{
  unsigned length = 0;
  static constexpr char hex[] = "0123456789ABCDEF";
  for(unsigned char c : value) {
    if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
       c == '-' || c == '_' || c == '.' || c == '~') encoded[length++] = c;
    else {
      encoded[length++] = '%';
      encoded[length++] = hex[c >> 4];
      encoded[length++] = hex[c & 15];
    }
  }
  encoded[length] = 0;
}

void query(const Request &request, char *path, size_t capacity)
{
  if(category(request.filter)) {
    static constexpr const char *endpoints[] = {"countries", "tags", "languages"};
    const auto index = static_cast<unsigned>(request.filter) - static_cast<unsigned>(Filter::Countries);
    snprintf(path, capacity, "/json/%s?hidebroken=true&limit=%u&offset=%u&order=name", endpoints[index], pageSize, request.offset);
    return;
  }
  char encoded[193], name[193];
  encodeQuery(request.value, encoded);
  encodeQuery(request.name, name);
  static constexpr const char *keys[] = {"", "name", "countrycode", "tag", "language", ""};
  const auto *key = keys[static_cast<unsigned>(request.filter)];
  snprintf(path, capacity, "/json/stations/search?hidebroken=true&limit=%u&offset=%u&order=%s%s%s%s%s%s%s%s",
           pageSize, request.offset, request.filter == Filter::Popular ? "clickcount&reverse=true" : "name",
           *key ? "&" : "", key, *key ? "=" : "", encoded,
           request.filter == Filter::Tag ? "&tagExact=true" : request.filter == Filter::Language ? "&languageExact=true" : "",
           *name ? "&name=" : "", name);
}

State fetch(const Request &request, const std::atomic<unsigned> &epoch, char *body, Entry *result, unsigned &count,
            bool &more, unsigned &total, bool idleOnly = false)
{
  if(WiFi.status() != WL_CONNECTED) return State::Offline;
  if(!clockGetDate(nullptr, nullptr, nullptr, nullptr)) return State::Clock;
  if(retryAt && static_cast<int32_t>(retryAt - millis()) > 0) return State::Limited;
  if(!serverCount && !idleOnly) {
    const auto discovery = download(pool, "/json/servers", &epoch, request.generation, body,
                                    responseLimit, nullptr, nullptr, idleOnly);
    if(discovery < 0) return State::AudioBusy;
    if(discovery == 429) return State::Limited;
    if(discovery == 200 && !parseList(body, 64, [](const cJSON *item) {
      const auto *name = stringField(item, "name");
      if(serverCount < 5 && trustedHost(name)) strlcpy(servers[serverCount++], name, sizeof(servers[0]));
    })) serverCount = 0;
  }
  char path[512];
  query(request, path, sizeof(path));
  const char *hosts[] = {*preferred ? preferred : serverCount ? servers[esp_random() % serverCount] : pool,
                         "de1.api.radio-browser.info", "fi1.api.radio-browser.info", pool};
  const char *tried[3]{};
  unsigned attempts = 0;
  for(const char *host : hosts) {
    if(request.generation != epoch || attempts == (idleOnly ? 1u : 3u)) break;
    if(std::any_of(tried, tried + attempts, [host](const char *name) { return !strcmp(host, name); })) continue;
    tried[attempts++] = host;
    const int status = download(host, path, &epoch, request.generation, body,
                                responseLimit, nullptr, nullptr, idleOnly);
    if(status < 0) return State::AudioBusy;
    if(status == 429) return State::Limited;
    if(status != 200) continue;
    unsigned received = 0;
    count = 0;
    if(!parseList(body, pageSize, [&](const cJSON *item) {
      ++received;
      const auto before = count;
      if(category(request.filter)) addCategory(result, count, item, request.filter);
      else addStation(result, count, item);
      if(count > before) result[before].position = request.offset + received;
    }))
      return State::Invalid;
    if(host != preferred) strlcpy(preferred, host, sizeof(preferred));
    more = received == pageSize;
    total = !more ? request.offset + received : unknownTotal;
    return State::Ready;
  }
  return State::Http;
}

LogoState fetchLogo(const char *uuid, unsigned epoch, char *body, unsigned &size, const char *&type)
{
  using namespace ats::localfm;
  if(!body || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 24576)
    return LogoState::Memory;
  if(WiFi.status() != WL_CONNECTED || !clockGetDate(nullptr, nullptr, nullptr, nullptr) ||
     (retryAt && static_cast<int32_t>(retryAt - millis()) > 0)) return LogoState::Unavailable;
  char path[80];
  StreamUrl url{};
  snprintf(path, sizeof(path), "/json/stations/byuuid?uuids=%s", uuid);
  if(download(*preferred ? preferred : pool, path, &logoGeneration, epoch, body) != 200 ||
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
    const auto code = download(nullptr, url.data(), &logoGeneration, epoch, body, responseLimit, &size, &location);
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

void invalidatePrefetch(BrowseContext &context)
{
  ++context.prefetchEpoch;
  context.prefetchPending = false;
  context.prefetchRunning = false;
  heap_caps_free(context.prefetched);
  context.prefetched = nullptr;
}

bool appearsOnPage(const BrowseContext &context, const Entry &entry)
{
  return !category(context.shown.filter) && context.entries &&
         std::any_of(context.entries, context.entries + context.rawCount, [&](const Entry &previous) {
           return !strcasecmp(previous.uuid, entry.uuid);
         });
}

void clearPrevious(BrowseContext &context)
{
  heap_caps_free(context.previous);
  context.previous = nullptr;
  context.previousVisible = 0;
}

void showPage(BrowseContext &context, const Request &request, Entry *entries, unsigned count, bool more,
              unsigned total, bool restore = false, uint32_t restoredRows = 0)
{
  static_assert(pageSize <= 32);
  const auto &previous = context.shown;
  const bool sameQuery = context.entries && request.filter == previous.filter &&
      !strcmp(request.value, previous.value) && !strcmp(request.name, previous.name);
  const bool forward = sameQuery && request.offset >= pageSize && request.offset - pageSize == previous.offset;
  const bool backward = sameQuery && previous.offset >= pageSize && previous.offset - pageSize == request.offset;
  const auto oldRows = context.visibleRows;
  unsigned visible = 0;
  context.visibleRows = 0;
  for(unsigned i = 0; i < count; ++i) {
    if(restore ? !(restoredRows & (uint32_t(1) << i)) : forward && appearsOnPage(context, entries[i])) continue;
    context.visibleRows |= uint32_t(1) << i;
    ++visible;
  }
  clearPrevious(context);
  if(&context == &contexts[0] && forward) {
    context.previous = std::exchange(context.entries, nullptr);
    context.previousCount = context.rawCount;
    context.previousVisible = context.current.count;
    context.previousRows = oldRows;
  } else if(&context == &contexts[0] && backward) {
    invalidatePrefetch(context);
    context.prefetched = std::exchange(context.entries, nullptr);
    context.prefetchedCount = context.rawCount;
    context.prefetchedMore = context.current.more;
    context.prefetchedTotal = context.current.total;
  }
  heap_caps_free(context.entries);
  context.rawCount = count;
  context.entries = entries;
  context.shown = request;
  if(total == unknownTotal && sameQuery && (forward || backward) &&
     (!count || entries[count - 1].position <= context.current.total)) total = context.current.total;
  context.current = {State::Ready, request.generation, visible, request.offset, more, request.filter};
  context.current.total = total;
  context.prefetchPending = more && !context.prefetched && request.offset <= UINT_MAX - pageSize;
}

void worker(void *)
{
  unsigned turn = 0;
  for(;;) {
    Request request{};
    auto *context = &contexts[turn];
    char uuid[37]{};
    char image[37]{};
    unsigned imageGeneration = 0;
    char lookup[37]{};
    unsigned lookupId = 0;
    bool prefetch = false;
    {
      const std::lock_guard<std::mutex> guard(mutex);
      if(!context->pending.generation) context = &contexts[1 - turn];
      request = context->pending;
      context->pending.generation = 0;
      turn = context == &contexts[0] ? 1 : 0;
      if(clickCount && !internetRadio::busy() && !request.generation && !*logoUuid) {
        memcpy(uuid, clickQueue[0], sizeof(uuid));
        --clickCount;
        memmove(clickQueue, clickQueue + 1, clickCount * sizeof(clickQueue[0]));
      }
      std::swap(image, logoUuid);
      imageGeneration = logoGeneration;
      if(!request.generation && *lookupUuid) {
        std::swap(lookup, lookupUuid);
        lookupId = lookupGeneration;
      }
      if(!request.generation && !*uuid && !*image && !*lookup && !internetRadio::busy() && audioWindow(true)) {
        if(!context->prefetchPending) context = &contexts[context == &contexts[0] ? 1 : 0];
        if(context->prefetchPending) {
          prefetch = true;
          context->prefetchPending = false;
          context->prefetchRunning = true;
          request = context->shown;
          request.offset += pageSize;
          request.generation = ++context->prefetchEpoch;
        }
      }
      if(!request.generation && !*uuid && !*image && !*lookup) { workerActive = false; break; }
    }
    auto *body = static_cast<char *>(heap_caps_malloc(responseLimit + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if(request.generation) {
      auto *result = static_cast<Entry *>(heap_caps_calloc(pageSize, sizeof(Entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if(result) for(unsigned i = 0; i < pageSize; ++i) new (result + i) Entry;
      unsigned count = 0;
      bool more = false;
      unsigned total = unknownTotal;
      const auto &epoch = prefetch ? context->prefetchEpoch : context->generation;
      const auto state = body && result ? fetch(request, epoch, body, result, count, more, total, prefetch) : State::Memory;
      const std::lock_guard<std::mutex> guard(mutex);
      if(prefetch) {
        context->prefetchRunning = false;
        if(request.generation == context->prefetchEpoch && state == State::Ready &&
           context->pending.generation && context->pending.offset == request.offset) {
          const auto requested = context->pending;
          context->pending.generation = 0;
          showPage(*context, requested, result, count, more, total);
          result = nullptr;
        } else if(request.generation == context->prefetchEpoch && state == State::Ready && !internetRadio::busy()) {
          heap_caps_free(context->prefetched);
          context->prefetched = result;
          context->prefetchedCount = count;
          context->prefetchedMore = more;
          context->prefetchedTotal = total;
          result = nullptr;
        }
      } else if(request.generation == context->generation) {
        context->current.state = state;
        if(state == State::Ready) {
          showPage(*context, request, result, count, more, total);
          result = nullptr;
        }
      }
      heap_caps_free(result);
    }
    if(*lookup) {
      char path[80], url[513]{};
      snprintf(path, sizeof(path), "/json/stations/byuuid?uuids=%s", lookup);
      if(body && clockGetDate(nullptr, nullptr, nullptr, nullptr) &&
         (!retryAt || static_cast<int32_t>(retryAt - millis()) <= 0) &&
         download(*preferred ? preferred : pool, path, &lookupGeneration, lookupId, body,
                  responseLimit, nullptr, nullptr, true) == 200) {
        if(!parseList(body, 1, [&](const cJSON *item) {
          if(strcasecmp(stringField(item, "stationuuid"), lookup)) return;
          const auto *candidate = stringField(item, "url_resolved");
          if(!*candidate) candidate = stringField(item, "url");
          if(ats::localfm::validStreamUrl(candidate)) strlcpy(url, candidate, sizeof(url));
        })) url[0] = 0;
      }
      const std::lock_guard<std::mutex> guard(mutex);
      if(lookupId == lookupGeneration) {
        memcpy(lookupUrl, url, sizeof(url));
        lookupDone = true;
      }
    }
    if(body && *uuid && WiFi.status() == WL_CONNECTED && clockGetDate(nullptr, nullptr, nullptr, nullptr) &&
       !internetRadio::busy() && (!retryAt || static_cast<int32_t>(retryAt - millis()) <= 0)) {
      char path[48];
      snprintf(path, sizeof(path), "/json/url/%s", uuid);
      download(*preferred ? preferred : pool, path, nullptr, 0, body, responseLimit, nullptr, nullptr, true);
    }
    if(*image) {
      unsigned size = 0;
      const char *type = nullptr;
      const auto state = fetchLogo(image, imageGeneration, body, size, type);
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

bool enqueue(BrowseContext &context, Request request, bool replace = false)
{
  // A requested page takes priority over speculative work on either screen.
  for(auto &other : contexts) if(&other != &context) ++other.prefetchEpoch;
  invalidatePrefetch(context);
  request.generation = ++context.generation;
  context.recent = context.pending = request;
  if(replace) {
    clearPrevious(context);
    heap_caps_free(std::exchange(context.entries, nullptr));
    context.rawCount = context.visibleRows = 0;
    context.shown = request;
    context.current = {State::Loading, request.generation, 0, request.offset, false, request.filter};
  } else context.current.state = State::Loading;
  if(ensureWorker()) return true;
  context.pending.generation = 0;
  context.current.state = State::Memory;
  return false;
}
}

bool search(Filter filter, std::string_view value, unsigned offset, Surface surface)
{
  Request request{filter, offset, 0};
  if(value.size() >= sizeof(request.value) || value.find('\0') != value.npos || filter > Filter::Languages ||
     (filter == Filter::Country && (value.size() != 2 || value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != value.npos)))
    return false;
  const std::lock_guard<std::mutex> guard(mutex);
  std::copy(value.begin(), value.end(), request.value);
  return enqueue(browse(surface), request, true);
}

bool searchWithin(unsigned generation, std::string_view name, Surface surface)
{
  const std::lock_guard<std::mutex> guard(mutex);
  auto &context = browse(surface);
  auto request = context.shown;
  if(!generation || context.generation != generation || context.current.state != State::Ready ||
     !canRefine(request.filter) || name.size() >= sizeof(request.name) || name.find('\0') != name.npos)
    return false;
  request.offset = 0;
  std::copy(name.begin(), name.end(), request.name);
  request.name[name.size()] = 0;
  return enqueue(context, request, true);
}

bool page(bool next, Surface surface)
{
  const std::lock_guard<std::mutex> guard(mutex);
  auto &context = browse(surface);
  const auto &current = context.current;
  if(current.state == State::Loading || (next ? !current.more || current.offset > UINT_MAX - pageSize : !current.offset))
    return false;
  auto request = context.shown;
  request.offset = next ? request.offset + pageSize : request.offset - pageSize;
  if(!next && context.previous && context.current.state == State::Ready) {
    auto *entries = std::exchange(context.previous, nullptr);
    request.generation = ++context.generation;
    context.recent = request;
    showPage(context, request, entries, context.previousCount, true, unknownTotal, true, context.previousRows);
    return true;
  }
  if(next && context.prefetched && context.current.state == State::Ready) {
    auto *entries = context.prefetched;
    context.prefetched = nullptr;
    invalidatePrefetch(context);
    request.generation = ++context.generation;
    context.recent = request;
    showPage(context, request, entries, context.prefetchedCount, context.prefetchedMore, context.prefetchedTotal);
    if(context.prefetchPending) ensureWorker();
    return true;
  }
  if(next && context.prefetchRunning && context.current.state == State::Ready) {
    request.generation = ++context.generation;
    context.recent = context.pending = request;
    context.current.state = State::Loading;
    return true;
  }
  return enqueue(context, request);
}

bool refresh(Surface surface)
{
  const std::lock_guard<std::mutex> guard(mutex);
  auto &context = browse(surface);
  return context.current.state != State::Loading && context.recent.generation && enqueue(context, context.recent);
}

void cancel(Surface surface)
{
  const std::lock_guard<std::mutex> guard(mutex);
  auto &context = browse(surface);
  invalidatePrefetch(context);
  clearPrevious(context);
  ++context.generation;
  context.current = {};
  context.pending.generation = 0;
  context.recent.generation = 0;
  heap_caps_free(context.entries);
  context.entries = nullptr;
}

Status status(Surface surface)
{
  const std::lock_guard<std::mutex> guard(mutex);
  const auto &context = browse(surface);
  auto result = context.current;
  if(surface == Surface::Receiver) {
    result.before = context.previousVisible;
    result.nextCached = context.prefetched != nullptr;
    if(result.nextCached && context.prefetchedTotal != unknownTotal) result.total = context.prefetchedTotal;
    result.nextPending = context.prefetchPending || context.prefetchRunning;
    if(context.prefetched)
      for(unsigned i = 0; i < context.prefetchedCount && result.after < 3; ++i)
        result.after += !appearsOnPage(context, context.prefetched[i]);
  }
  return result;
}

bool readAdjacent(unsigned generation, int index, Entry &entry)
{
  const std::lock_guard<std::mutex> guard(mutex);
  const auto &context = browse(Surface::Receiver);
  if(generation != context.current.generation) return false;
  if(index < 0 && context.previous) {
    index += int(context.previousVisible);
    if(index < 0) return false;
    for(unsigned i = 0; i < context.previousCount; ++i)
      if((context.previousRows & (uint32_t(1) << i)) && index-- == 0) {
        entry = context.previous[i];
        return true;
      }
  } else if(index >= 0 && context.prefetched) {
    for(unsigned i = 0; i < context.prefetchedCount; ++i)
      if(!appearsOnPage(context, context.prefetched[i]) && index-- == 0) {
        entry = context.prefetched[i];
        return true;
      }
  }
  return false;
}
NetworkStats networkStats() { return {playbackRequests.load(), memoryOrAudioDeferrals.load(), maxConnectMs.load()}; }

bool read(unsigned id, unsigned index, Entry &entry, Surface surface)
{
  const std::lock_guard<std::mutex> guard(mutex);
  const auto &context = browse(surface);
  if(!context.entries || id != context.current.generation || index >= context.current.count) return false;
  for(unsigned row = 0; row < context.rawCount; ++row) {
    if(!(context.visibleRows & (uint32_t(1) << row))) continue;
    if(index-- == 0) {
      entry = context.entries[row];
      return true;
    }
  }
  return false;
}

void playbackEnded()
{
  const std::lock_guard<std::mutex> guard(mutex);
  for(auto &context : contexts) invalidatePrefetch(context);
  auto &receiver = browse(Surface::Receiver);
  receiver.prefetchPending = receiver.current.state == State::Ready && receiver.current.more &&
                             receiver.current.offset <= UINT_MAX - pageSize;
  if(clickCount || receiver.prefetchPending) ensureWorker();
}

unsigned requestStationUrl(const char *uuid)
{
  if(!validUuid(uuid)) return 0;
  const std::lock_guard<std::mutex> guard(mutex);
  if(!ensureWorker()) return 0;
  for(auto &context : contexts) ++context.prefetchEpoch;
  strlcpy(lookupUuid, uuid, sizeof(lookupUuid));
  lookupDone = false;
  return ++lookupGeneration;
}

bool stationUrlResult(unsigned generation, char (&url)[513])
{
  const std::lock_guard<std::mutex> guard(mutex);
  if(generation != lookupGeneration) {
    url[0] = 0;
    return true;
  }
  if(!lookupDone) return false;
  memcpy(url, lookupUrl, sizeof(url));
  return true;
}

void reportPlay(const internetRadio::Station &station, const char *uuid)
{
  if(!validUuid(uuid)) return;
  const std::lock_guard<std::mutex> guard(mutex);
  if(allocateHistory()) {
    unsigned at = 0;
    while(at < historyCount && strcasecmp(history[at].uuid, uuid)) ++at;
    if(at == historyCount && historyCount < pageSize) ++historyCount;
    at = std::min(at, pageSize - 1);
    std::move_backward(history, history + at, history + at + 1);
    history[0] = {};
    history[0].station = station;
    strlcpy(history[0].uuid, uuid, sizeof(history[0].uuid));
    historyDirty = true;
  }
  if(clickCount < std::size(clickQueue)) strlcpy(clickQueue[clickCount++], uuid, sizeof(clickQueue[0]));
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
  historyLoaded = historyDirty = true;
}

void serviceHistory()
{
  // Only called by the receiver thread while audio and digital capture are idle.
  const std::lock_guard<std::mutex> guard(mutex);
  if((historyLoaded && !historyDirty) || static_cast<int32_t>(historyDue - millis()) > 0) return;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return;
#endif
  historyDue = millis() + 20000;
  Preferences settings;
  if(!settings.begin("internetRadio", false, STORAGE_PARTITION)) return;
  if(!historyLoaded) {
    if(historyDirty) { historyLoaded = true; return; }
    const auto bytes = settings.getBytesLength(historyKey);
    if(!bytes || bytes % sizeof(SavedHistoryEntry) || bytes > pageSize * sizeof(SavedHistoryEntry)) {
      historyLoaded = true;
      return;
    }
    auto *data = static_cast<SavedHistoryEntry *>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if(!data) return;
    if(allocateHistory() && settings.getBytes(historyKey, data, bytes) == bytes) {
      historyCount = 0;
      for(unsigned i = 0; i < bytes / sizeof(*data); ++i) {
        const auto &item = data[i];
        if(item.uuid[36] || !validUuid(item.uuid) || !memchr(item.station.name, 0, sizeof(item.station.name)) ||
           !memchr(item.station.url, 0, sizeof(item.station.url)) || !ats::localfm::validStreamUrl(item.station.url)) continue;
        auto &entry = history[historyCount++];
        entry.station = item.station;
        memcpy(entry.uuid, item.uuid, sizeof(entry.uuid));
      }
      historyLoaded = true;
    }
    heap_caps_free(data);
    return;
  }
  if(!historyCount) {
    historyDirty = settings.isKey(historyKey) && !settings.remove(historyKey);
    return;
  }
  const auto bytes = historyCount * sizeof(SavedHistoryEntry);
  auto *data = static_cast<SavedHistoryEntry *>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if(!data) return;
  for(unsigned i = 0; i < historyCount; ++i) {
    data[i].station = history[i].station;
    memcpy(data[i].uuid, history[i].uuid, sizeof(data[i].uuid));
  }
  historyDirty = settings.putBytes(historyKey, data, bytes) != bytes;
  heap_caps_free(data);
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
