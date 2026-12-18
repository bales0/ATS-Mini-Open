#pragma once

#include "DxFormat.h"

#include <cJSON.h>

namespace dx {

constexpr std::size_t packageLimit = 8 * 1024 * 1024;

inline const char *databaseKindName(Kind kind)
{
  const char *keys[] = {"fm", "sw", "cty"};
  return keys[unsigned(kind) - 1];
}

struct Manifest {
  size_t size;
  unsigned version, source, first, last;
  char payload[96], coverage[32];
  uint8_t digest[32];
};

inline bool parseManifest(const char *data, Kind expected, Manifest &manifest)
{
  auto *json = cJSON_ParseWithOpts(data, nullptr, true);
  if(!json) return false;
  auto field = [&](const char *key) { return cJSON_GetObjectItemCaseSensitive(json, key); };
  auto integer = [&](const char *key, unsigned limit, auto &out) {
    const auto *item = field(key);
    if(!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) || item->valuedouble < 0 ||
       item->valuedouble > limit || item->valuedouble != unsigned(item->valuedouble)) return false;
    out = unsigned(item->valuedouble);
    return true;
  };
  auto copy = [&](const char *key, auto &out) {
    const char *value = cJSON_GetStringValue(field(key));
    if(!value || !*value || strlen(value) >= sizeof(out)) return false;
    std::memcpy(out, value, std::strlen(value) + 1);
    return true;
  };
  unsigned schema;
  char digest[65], kind[8];
  bool valid = integer("schema", 1, schema) && schema == 1 &&
               integer("size", packageLimit, manifest.size) && manifest.size > headerSize &&
               integer("version", 2, manifest.version) && manifest.version &&
               (manifest.version == 1 || expected == Kind::Shortwave) &&
               integer("source_date", 99991231, manifest.source) &&
               integer("valid_from", 99991231, manifest.first) &&
               integer("valid_until", 99991231, manifest.last) &&
               dateValid(manifest.source) && (!manifest.first || dateValid(manifest.first)) &&
               (!manifest.last || dateValid(manifest.last)) &&
               (!manifest.first || !manifest.last || manifest.first <= manifest.last) &&
               copy("kind", kind) && !strcmp(kind, databaseKindName(expected)) &&
               copy("coverage", manifest.coverage) && copy("sha256", digest) && strlen(digest) == 64 &&
               copy("payload", manifest.payload) && manifest.payload[0] != '.' &&
               strspn(manifest.payload, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.") ==
                 strlen(manifest.payload);
  auto hex = [](char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for(size_t i = 0; valid && i < sizeof(manifest.digest); ++i)
  {
    const int high = hex(digest[2 * i]), low = hex(digest[2 * i + 1]);
    valid = high >= 0 && low >= 0;
    if(valid) manifest.digest[i] = high * 16 + low;
  }
  cJSON_Delete(json);
  return valid;
}

} // namespace dx
