#pragma once

#include "DxFormat.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cJSON.h>

namespace dx {

struct DrapSummary {
  uint32_t utc{};
  uint16_t cells[9][18]{};

  uint16_t regional(Location position) const
  {
    const unsigned y = std::min(8u, unsigned((position.latitude + 90000000) / 20000000));
    const unsigned x = ((position.longitude + 180000000) / 20000000) % 18;
    return cells[y][x];
  }
};

enum class AlertKind : uint8_t { Watch, Warning, Alert, Cancel };
struct SpaceAlert {
  uint32_t issue{}, starts{}, expires{}, serial{}, cancels{};
  AlertKind kind{};
  char code[7]{}, title[43]{};
};
struct SpaceWeather {
  uint32_t version{0x44585331};
  uint32_t checksum{};
  DrapSummary drap;
  uint32_t alertsChecked{};
  SpaceAlert alerts[6]{};
};

class DrapReader {
public:
  bool write(const char *data, size_t count)
  {
    for(size_t i = 0; i < count; ++i)
    {
      if(data[i] == '\r') continue;
      if(data[i] == '\n')
      {
        row[used] = 0;
        if(!readRow()) return false;
        used = 0;
      }
      else if(data[i] && used < sizeof(row) - 1) row[used++] = data[i];
      else return false;
    }
    return true;
  }

  bool finish()
  {
    row[used] = 0;
    return (!used || readRow()) && header && rows == 90 && summary.utc;
  }
  DrapSummary summary;

private:
  char row[512]{};
  unsigned used{}, rows{};
  bool header{};

  bool readRow()
  {
    if(!strncmp(row, "# Product Valid At :", 20))
    {
      int y, m, d, h, min, end{};
      return !summary.utc && sscanf(row + 20, "%d-%d-%d %d:%d UTC%n", &y, &m, &d, &h, &min, &end) == 5 &&
             end && !row[20 + end] && clockUTCDateTimeToEpoch(y, m, d, h, min, 0, &summary.utc);
    }
    const char *part = row + strspn(row, " \t");
    if(!*part || *part == '#' || strspn(part, "-") == strlen(part)) return true;
    char *end;
    if(!header)
    {
      for(int longitude = -178; longitude <= 178; longitude += 4)
      {
        if(strtol(part, &end, 10) != longitude || part == end) return false;
        part = end;
      }
      header = !part[strspn(part, " \t")];
      return header;
    }
    const long latitude = strtol(part, &end, 10);
    if(part == end || rows >= 90 || latitude != 89 - 2 * int(rows)) return false;
    part = end + strspn(end, " \t");
    if(*part++ != '|') return false;
    for(int longitude = -178; longitude <= 178; longitude += 4)
    {
      const auto frequency = strtof(part, &end);
      if(part == end || !std::isfinite(frequency) || frequency < 0 || frequency > 100) return false;
      auto &cell = summary.cells[(latitude + 90) / 20][(longitude + 180) / 20];
      cell = std::max(cell, uint16_t(std::lround(frequency * 10)));
      part = end;
    }
    ++rows;
    return !part[strspn(part, " \t")];
  }
};

inline uint32_t swpcTime(const char *text)
{
  static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  int y, d, hhmm, end{};
  char name[4]{};
  if(!text || sscanf(text, " %d %3s %d %4d UTC%n", &y, name, &d, &hhmm, &end) != 4 ||
     !end || !strchr("\r\n", text[end])) return 0;
  for(unsigned i = 0; i < 12; ++i)
    if(!strcmp(months[i], name))
    {
      uint32_t utc{};
      return clockUTCDateTimeToEpoch(y, i + 1, d, hhmm / 100, hhmm % 100, 0, &utc) ? utc : 0;
    }
  return 0;
}

class AlertReader {
public:
  explicit AlertReader(uint32_t now) : now(now) {}

  bool write(const char *data, size_t size)
  {
    for(size_t i = 0; i < size; ++i)
    {
      const char c = data[i];
      if(!c) return false;
      if(state == State::Object)
      {
        if(used == sizeof(item) - 1) return false;
        item[used++] = c;
        if(quoted)
        {
          if(escaped) escaped = false;
          else if(c == '\\') escaped = true;
          else if(c == '"') quoted = false;
        }
        else if(c == '"') quoted = true;
        else if(c == '{' || c == '[' || c == ']') return false;
        else if(c == '}')
        {
          item[used] = 0;
          if(!readItem()) return false;
          state = State::Separator;
        }
      }
      else if(c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
      else if(state == State::Start && c == '[') state = State::First;
      else if((state == State::First || state == State::Next) && c == '{')
      {
        item[0] = c;
        used = 1;
        state = State::Object;
      }
      else if(state == State::Separator && c == ',') state = State::Next;
      else if((state == State::First || state == State::Separator) && c == ']') state = State::Done;
      else return false;
    }
    return true;
  }

  bool finish(SpaceWeather &data)
  {
    if(state != State::Done) return false;
    std::sort(entries, entries + count, [](const auto &a, const auto &b) {
      return a.issue == b.issue ? a.serial > b.serial : a.issue > b.issue;
    });
    std::fill(std::begin(data.alerts), std::end(data.alerts), SpaceAlert{});
    unsigned stored = 0;
    for(unsigned i = 0; i < count && stored < sizeof(data.alerts) / sizeof(*data.alerts); ++i)
    {
      const auto &a = entries[i];
      if(a.kind == AlertKind::Cancel || a.expires <= now) continue;
      bool superseded = false;
      for(unsigned j = 0; j < i; ++j)
        if(!strcmp(entries[j].code, a.code) &&
           (entries[j].cancels == a.serial ||
            (a.kind == AlertKind::Watch && entries[j].kind == AlertKind::Watch))) superseded = true;
      if(!superseded) data.alerts[stored++] = a;
    }
    data.alertsChecked = now;
    return true;
  }

private:
  enum class State { Start, First, Object, Separator, Next, Done };
  State state{};
  bool quoted{}, escaped{};
  unsigned used{}, count{};
  uint32_t now;
  char item[6144]{};
  SpaceAlert entries[64]{};

  static const char *line(const char *text, const char *key)
  {
    const auto length = strlen(key);
    for(const char *p = text; p && *p; )
    {
      if(!strncmp(p, key, length)) return p + length;
      p = strchr(p, '\n');
      if(p) ++p;
    }
    return nullptr;
  }

  uint32_t watchExpiry(const char *message, uint32_t issue)
  {
    const char *start = line(message, "Highest Storm Level Predicted by Day:");
    if(!start) return 0;
    start += strspn(start, " \r\n\t");
    const time_t base = issue;
    struct tm utc{};
    if(!gmtime_r(&base, &utc)) return 0;
    uint32_t last{};
    for(const char *p = start; *p && *p != '\n'; ++p)
    {
      char month[4]{};
      int day, end{};
      if(sscanf(p, "%3[A-Zabcdefghijklmnopqrstuvwxyz] %2d :%n", month, &day, &end) != 2 || !end) continue;
      char date[32];
      snprintf(date, sizeof(date), "%d %s %d 0000 UTC", utc.tm_year + 1900, month, day);
      auto midnight = swpcTime(date);
      if(midnight && midnight + 86400 < issue && utc.tm_mon == 11 && !strcmp(month, "Jan"))
      {
        snprintf(date, sizeof(date), "%d Jan %d 0000 UTC", utc.tm_year + 1901, day);
        midnight = swpcTime(date);
      }
      if(midnight && midnight + 86400 >= issue && midnight < issue + 7 * 86400)
        last = std::max(last, midnight + 86400);
      p += end - 1;
    }
    return last;
  }

  bool readItem()
  {
    auto *json = cJSON_ParseWithOpts(item, nullptr, true);
    if(!json) return false;
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "message"));
    char code[7]{};
    const auto *codeLine = message ? line(message, "Space Weather Message Code:") : nullptr;
    if(codeLine) codeLine += strspn(codeLine, " \t");
    const bool valid = codeLine && strspn(codeLine, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == 6 &&
                       strchr("\r\n", codeLine[6]);
    if(valid) memcpy(code, codeLine, 6);
    const bool accepted = valid && add(code, message);
    cJSON_Delete(json);
    return accepted;
  }

  bool add(const char *code, const char *message)
  {
    SpaceAlert a;
    a.issue = swpcTime(line(message, "Issue Time:"));
    const auto serial = line(message, "Serial Number:");
    if(!a.issue || a.issue > now + 300 || !serial || sscanf(serial, " %u", &a.serial) != 1 || !a.serial)
      return false;
    if(now > a.issue + 8 * 86400) return true;
    strlcpy(a.code, code, sizeof(a.code));
    const char *headline = nullptr;
    const char *const labels[] = {"WATCH:", "WARNING:", "ALERT:", "CANCEL WATCH:"};
    for(unsigned i = 0; i < 4; ++i)
      if((headline = line(message, labels[i]))) { a.kind = AlertKind(i); break; }
    if(!headline && (headline = line(message, "CANCEL WARNING:"))) a.kind = AlertKind::Cancel;
    if(!headline) return true;
    a.starts = a.issue;
    switch(a.kind)
    {
      case AlertKind::Watch: a.expires = watchExpiry(message, a.issue); break;
      case AlertKind::Warning:
        if(const auto starts = swpcTime(line(message, "Valid From:"))) a.starts = starts;
        a.expires = swpcTime(line(message, "Now Valid Until:"));
        if(!a.expires) a.expires = swpcTime(line(message, "Valid To:"));
        break;
      case AlertKind::Alert: a.expires = a.issue + 86400; break;
      case AlertKind::Cancel:
        if(const auto cancel = line(message, "Cancel Serial Number:")) sscanf(cancel, " %u", &a.cancels);
        break;
    }
    headline += strspn(headline, " \t");
    for(unsigned i = 0; i < sizeof(a.title) - 1 && headline[i] >= 32 && headline[i] < 127; ++i)
      a.title[i] = headline[i];
    for(unsigned i = 0; i < count; ++i)
      if(a.serial == entries[i].serial && !strcmp(a.code, entries[i].code))
      {
        if(a.issue > entries[i].issue) entries[i] = a;
        return true;
      }
    if(count == sizeof(entries) / sizeof(*entries)) return false;
    entries[count++] = a;
    return true;
  }
};

} // namespace dx
