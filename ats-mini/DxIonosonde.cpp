#include "DxIonosonde.h"
#ifdef ARDUINO
#include "Utils.h"
#endif

#include <cJSON.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>

namespace dx {
namespace {
uint32_t parseTime(const char *s)
{
  if(!s || (strlen(s) != 19 && strlen(s) != 20) || (s[19] && s[19] != 'Z')) return 0;
  for(unsigned i = 0; i < 19; ++i)
  {
    const char separator = i == 4 || i == 7 ? '-' : i == 10 ? 'T' : i == 13 || i == 16 ? ':' : 0;
    if(separator ? s[i] != separator : s[i] < '0' || s[i] > '9') return 0;
  }
  std::tm input{};
  if(sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &input.tm_year, &input.tm_mon, &input.tm_mday,
            &input.tm_hour, &input.tm_min, &input.tm_sec) != 6 ||
     input.tm_year < 2000 || input.tm_year > 2100) return 0;
#ifdef ARDUINO
  uint32_t epoch;
  return clockUTCDateTimeToEpoch(input.tm_year, input.tm_mon, input.tm_mday, input.tm_hour,
                                 input.tm_min, input.tm_sec, &epoch) ? epoch : 0;
#else
  input.tm_year -= 1900;
  --input.tm_mon;
  auto normalized = input;
#ifdef _WIN32
  const auto epoch = _mkgmtime(&normalized);
#else
  const auto epoch = timegm(&normalized);
#endif
  return epoch > 0 && uint64_t(epoch) <= UINT32_MAX &&
    normalized.tm_year == input.tm_year && normalized.tm_mon == input.tm_mon &&
    normalized.tm_mday == input.tm_mday && normalized.tm_hour == input.tm_hour &&
    normalized.tm_min == input.tm_min && normalized.tm_sec == input.tm_sec ? uint32_t(epoch) : 0;
#endif
}

double number(const cJSON *item, bool allowString = false)
{
  if(cJSON_IsNumber(item)) return item->valuedouble;
  if(!allowString || !cJSON_IsString(item) || !*item->valuestring) return NAN;
  char *end;
  const auto result = strtod(item->valuestring, &end);
  return *end || end == item->valuestring ? NAN : result;
}
}

bool IonosondeReader::readObject()
{
  item[used] = 0;
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> doc(cJSON_ParseWithOpts(item, nullptr, true), cJSON_Delete);
  if(!doc) return false;
  const auto *station = cJSON_GetObjectItemCaseSensitive(doc.get(), "station");
  if(!cJSON_IsObject(station) || !cJSON_GetObjectItemCaseSensitive(doc.get(), "fof2")) return false;
  const auto *code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(station, "code"));
  const auto lat = number(cJSON_GetObjectItemCaseSensitive(station, "latitude"), true);
  const auto lon = number(cJSON_GetObjectItemCaseSensitive(station, "longitude"), true);
  const auto utc = parseTime(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(doc.get(), "time")));
  const auto quality = number(cJSON_GetObjectItemCaseSensitive(doc.get(), "cs"));
  const auto fof2 = number(cJSON_GetObjectItemCaseSensitive(doc.get(), "fof2"));
  const auto muf = number(cJSON_GetObjectItemCaseSensitive(doc.get(), "mufd"));
  if(!code || !*code || strlen(code) >= sizeof(Sounding::code) ||
     !(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 360) ||
     !utc || utc > now || now - utc > SoundingAge ||
     !(quality >= SoundingQuality && quality <= 100 && quality == int(quality)) ||
     !(fof2 >= 0.5 && fof2 <= 25 && muf > fof2 && muf <= 80)) return true;
  const auto location = Location{int32_t(lround(lat * 1e6)), int32_t(lround(std::remainder(lon, 360) * 1e6))};
  unsigned match = 0;
  while(match < data.count && strcmp(code, data.stations[match].code) &&
        (location.latitude != data.stations[match].location.latitude ||
         location.longitude != data.stations[match].location.longitude)) ++match;
  if(match < data.count)
  {
    const auto &old = data.stations[match];
    if(old.utc > utc || (old.utc == utc && old.quality >= quality)) return true;
  }
  else if(data.count == SoundingLimit) return false;
  else ++data.count;
  auto &entry = data.stations[match];
  entry = {location, utc, float(fof2), float(muf), uint8_t(quality), {}};
  strcpy(entry.code, code);
  return true;
}

bool IonosondeReader::write(const char *bytes, size_t count)
{
  for(size_t i = 0; i < count; ++i)
  {
    const char c = bytes[i];
    if(state == State::Error) return false;
    if(state != State::Object)
    {
      if(c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
      if(state == State::Start && c == '[') { state = State::First; continue; }
      if((state == State::First || state == State::Separator) && c == ']') { state = State::End; continue; }
      if(state == State::Separator && c == ',') { state = State::Next; continue; }
      if((state != State::First && state != State::Next) || c != '{')
        { state = State::Error; return false; }
      state = State::Object;
      used = 0;
    }
    if(used + 1 == sizeof(item) || !c) { state = State::Error; return false; }
    item[used++] = c;
    if(quoted)
    {
      if(escaped) escaped = false;
      else if(c == '\\') escaped = true;
      else if(c == '"') quoted = false;
    }
    else if(c == '"') quoted = true;
    else if(c == '{' || c == '[')
    {
      if(depth == sizeof(brackets)) { state = State::Error; return false; }
      brackets[depth++] = c;
    }
    else if(c == '}' || c == ']')
    {
      if(!depth || brackets[--depth] != (c == '}' ? '{' : '[')) { state = State::Error; return false; }
      if(!depth)
      {
        if(!readObject()) { state = State::Error; return false; }
        state = State::Separator;
      }
    }
  }
  return true;
}
}
