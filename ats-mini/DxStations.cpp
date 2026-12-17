#include "DxStations.h"

#include "Common.h"
#include "Digital.h"
#include "InternetRadio.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <atomic>
#include <ctime>

namespace dx {
namespace {

enum class Status { Empty, Checking, Ready, Invalid, WriteError };
std::atomic<Status> status[2]{Status::Empty, Status::Empty};
bool verified[2]{};

struct Verification {
  fs::File file;
  Header header{};
  Kind kind = Kind::Fm;
  bool pending = false;
  bool crcComplete = false;
  uint32_t crc = 0;
  uint32_t previousHz = 0;
  uint32_t index = 0;
} verify;

struct Selection {
  Header header{};
  Record record{};
  Kind kind = Kind::Fm;
  uint32_t hz = 0, first = 0, end = 0, selected = 0, next = 0, matches = 0, piMatches = 0;
  int advance = 0;
  uint16_t pi = 0;
  unsigned minute = 0, weekday = 0, date = 0;
  bool clock = false, seasonal = true, radar = false, ready = false, manual = false;
  Location origin;
  double bestDistance = INFINITY;
  bool bestPi = false;
  Direction radarPoints[24]{};
  unsigned radarCount = 0;
  char text[6][maxTextSize]{};
  char ps[9]{};
} info;

int slot(Kind kind) { return kind == Kind::Fm ? 0 : 1; }

bool readHeader(fs::File &file, Kind kind, Header &header)
{
  uint8_t bytes[headerSize];
  return file && file.read(bytes, sizeof(bytes)) == sizeof(bytes) &&
         parseHeader(bytes, file.size(), kind, header);
}

bool readRecord(fs::File &file, const Header &header, Kind kind, uint32_t index, Record &record)
{
  uint8_t bytes[maxRecordSize];
  return index < header.count && file.seek(headerSize + index * header.recordSize) &&
         file.read(bytes, header.recordSize) == header.recordSize &&
         parseRecord(bytes, kind, file.size() - header.strings, record);
}

bool readText(fs::File &file, const Header &header, uint32_t offset, char (&text)[maxTextSize])
{
  text[0] = 0;
  if(!offset) return true;
  if(!file.seek(header.strings + offset - 1) || file.read() != 0) return false;
  const size_t count = file.read(reinterpret_cast<uint8_t *>(text), sizeof(text));
  for(size_t i = 0; i < count; ++i)
  {
    if(!text[i]) return true;
    if(uint8_t(text[i]) < 32 || uint8_t(text[i]) == 127) break;
  }
  text[0] = 0;
  return false;
}

void finishVerification(bool valid)
{
  const auto kind = verify.kind;
  const auto i = slot(kind);
  verify.file.close();
  if(verify.pending)
  {
#ifdef ATS_LOCAL_FM_LAB
    internetRadio::FlashWriteGuard flash;
    if(!flash) return; // Pending file can be verified again after Local FM releases flash.
#endif
    if(valid && !LittleFS.rename(pendingPath(kind), databasePath(kind)))
    {
      status[i] = Status::WriteError;
      LittleFS.remove(pendingPath(kind));
      return;
    }
    if(!valid) LittleFS.remove(pendingPath(kind));
  }
  if(valid)
  {
    verified[i] = true;
    status[i] = Status::Ready;
    info.hz = 0;
  }
  else status[i] = Status::Invalid;
}

bool startVerification(Kind kind, bool pending)
{
  verify = {};
  verify.kind = kind;
  verify.pending = pending;
  verify.file = LittleFS.open(pending ? pendingPath(kind) : databasePath(kind), "r");
  if(!verify.file) return false;
  status[slot(kind)] = Status::Checking;
  if(!readHeader(verify.file, kind, verify.header) || !verify.file.seek(0))
    finishVerification(false);
  return true;
}

void verifyChunk()
{
  const auto &header = verify.header;
  uint8_t bytes[1024];
  if(!verify.crcComplete)
  {
    const size_t offset = verify.file.position();
    const size_t left = verify.file.size() - offset;
    size_t count = left < sizeof(bytes) ? left : sizeof(bytes);
    if(offset == 0) count = headerSize;
    else if(offset < header.strings)
    {
      const size_t remaining = header.strings - offset;
      if(count > remaining) count = remaining;
      count -= count % header.recordSize;
    }
    if(!count || verify.file.read(bytes, count) != count) return finishVerification(false);
    if(offset == 0) std::memset(bytes + 16, 0, 4);
    else if(offset < header.strings)
    {
      for(size_t at = 0; at < count; at += header.recordSize)
      {
        Record record;
        if(!parseRecord(bytes + at, verify.kind, verify.file.size() - header.strings, record) ||
           record.hz < verify.previousHz) return finishVerification(false);
        verify.previousHz = record.hz;
      }
    }
    else if((offset == header.strings && bytes[0]) || (count == left && bytes[count - 1]))
      return finishVerification(false);
    verify.crc = crc32(verify.crc, bytes, count);
    if(count == left)
    {
      if(verify.crc != header.checksum) return finishVerification(false);
      verify.crcComplete = true;
    }
    return;
  }
  // Check all string references in an uploaded file before replacing the active file.
  for(unsigned budget = 0; verify.index < header.count && budget < 8; ++budget, ++verify.index)
  {
    Record record;
    if(!readRecord(verify.file, header, verify.kind, verify.index, record))
      return finishVerification(false);
    char field[maxTextSize];
    for(auto offsetInStrings : record.text)
      if(!readText(verify.file, header, offsetInStrings, field)) return finishVerification(false);
  }
  if(verify.index == header.count) finishVerification(true);
}

bool bound(fs::File &file, const Header &header, Kind kind, uint32_t hz, bool upper, uint32_t &index)
{
  uint32_t start = upper ? index : 0, end = header.count;
  while(start < end)
  {
    const uint32_t mid = start + (end - start) / 2;
    Record entry;
    if(!readRecord(file, header, kind, mid, entry)) return false;
    if(entry.hz < hz || (upper && entry.hz == hz)) start = mid + 1;
    else end = mid;
  }
  index = start;
  return true;
}

bool readSelection(fs::File &file)
{
  if(!readRecord(file, info.header, info.kind, info.selected, info.record)) return false;
  for(unsigned i = 0; i < 6; ++i)
    if(!readText(file, info.header, info.record.text[i], info.text[i])) return false;
  return true;
}

bool available(const Record &entry)
{
  return info.kind == Kind::Fm || !info.clock || !info.seasonal ||
         onAir(entry.start, entry.end, entry.days, info.weekday, info.minute);
}

void stepInfo(fs::File &file)
{
  for(unsigned budget = 0; !info.ready && info.next < info.end && budget < 12; ++budget, ++info.next)
  {
    Record entry;
    if(!readRecord(file, info.header, info.kind, info.next, entry))
    {
      info.ready = true;
      info.matches = 0;
      return;
    }
    if(!available(entry)) continue;
    const bool match = info.pi && entry.pi == info.pi;
    info.piMatches += match;
    const double km = direction(info.origin, entry.point).kilometres;
    if(info.radarCount < ITEM_COUNT(info.radarPoints))
    {
      const auto bearing = direction(info.origin, entry.point);
      if(std::isfinite(bearing.azimuth)) info.radarPoints[info.radarCount++] = bearing;
    }
    const bool stronger = entry.erp != unknownErp &&
                          (info.record.erp == unknownErp || entry.erp > info.record.erp);
    if(!info.matches || match > info.bestPi ||
       (match == info.bestPi && (km < info.bestDistance ||
          ((km == info.bestDistance || (std::isnan(km) && std::isinf(info.bestDistance))) && stronger))))
    {
      info.selected = info.next;
      info.bestPi = match;
      info.bestDistance = std::isnan(km) ? INFINITY : km;
      info.record = entry;
    }
    ++info.matches;
  }
  if(info.next == info.end && !info.ready)
  {
    info.ready = true;
    if(info.matches && !readSelection(file)) info.matches = 0;
  }
  if(!info.ready || !info.advance || info.matches < 2) return;
  for(unsigned budget = 0; budget < 12; ++budget)
  {
    if(info.advance > 0) info.next = info.next + 1 < info.end ? info.next + 1 : info.first;
    else info.next = info.next > info.first ? info.next - 1 : info.end - 1;
    Record entry;
    if(!readRecord(file, info.header, info.kind, info.next, entry))
    {
      info.advance = 0;
      return;
    }
    if(!available(entry)) continue;
    info.selected = info.next;
    info.advance = 0;
    info.manual = true;
    if(!readSelection(file)) info.matches = 0;
    return;
  }
}

bool streaming()
{
#ifdef ATS_UNIVERSAL
  if(internetRadio::busy()) return true;
#endif
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return true;
#endif
  return false;
}

} // namespace

const char *databasePath(Kind kind) { return slot(kind) ? "/dx-sw.atdx" : "/dx-fm.atdx"; }
const char *pendingPath(Kind kind) { return slot(kind) ? "/dx-sw.pending" : "/dx-fm.pending"; }
const char *uploadPath(Kind kind) { return slot(kind) ? "/dx-sw.upload" : "/dx-fm.upload"; }

const char *databaseStatus(Kind kind)
{
  switch(status[slot(kind)].load())
  {
    case Status::Checking: return "Checking database";
    case Status::Ready: return "Verified database";
    case Status::Invalid: return "Invalid database";
    case Status::WriteError: return "Database write error";
    default: return "No verified database";
  }
}

Location home()
{
  Location point;
  Preferences settings;
  if(settings.begin("dx", true, STORAGE_PARTITION))
    settings.getBytes("Location", &point, sizeof(point));
  return point.valid() ? point : Location{};
}

bool setHome(Location position)
{
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Preferences settings;
  if(!settings.begin("dx", false, STORAGE_PARTITION)) return false;
  return settings.putBytes("Location", &position, sizeof(position)) == sizeof(position);
}

void openInfo() { info = {}; }

void rotateInfo(int amount)
{
  if(!info.ready || info.matches < 2 || !amount) return;
  if(!info.advance) info.next = info.selected;
  info.advance = amount > 0 ? 1 : -1;
}

void toggleRadar() { info.radar = !info.radar; }

bool channelName(uint32_t hz, Kind kind, char (&name)[maxTextSize])
{
  if(!verified[slot(kind)]) return false;
  auto file = LittleFS.open(databasePath(kind), "r");
  Header header;
  uint32_t first;
  if(!readHeader(file, kind, header) || !bound(file, header, kind, hz, false, first)) return false;
  uint32_t end = first;
  Record entry;
  return bound(file, header, kind, hz, true, end) && end - first == 1 &&
         readRecord(file, header, kind, first, entry) && readText(file, header, entry.text[0], name);
}

bool selectedTransmitter(char *id, std::size_t capacity, Direction &path)
{
  const bool fm = currentMode == FM;
  const uint32_t hz = fm ? freqToHz(getReceiverFrequency(currentFrequency), currentMode) : currentFrequency;
  if(streaming() || !info.ready || !info.manual || !info.matches || info.hz != hz ||
     info.kind != (fm ? Kind::Fm : Kind::Shortwave) || (fm && info.pi != getStableRdsPiCode())) return false;
  if(!fm && info.clock)
  {
    const time_t now = time(nullptr);
    struct tm utc{};
    if(!clockAvailable() || !gmtime_r(&now, &utc) ||
       info.date != unsigned((utc.tm_year + 1900) * 10000 + (utc.tm_mon + 1) * 100 + utc.tm_mday) ||
       !available(info.record) || !onAir(info.record.start, info.record.end, info.record.days,
                                       (utc.tm_wday + 6) % 7, utc.tm_hour * 60 + utc.tm_min)) return false;
  }
  strlcpy(id, info.text[3], capacity);
  path = direction(info.origin, info.record.point);
  return true;
}

void radarGrid(int x, int y, int radius)
{
  spr.drawCircle(x, y, radius, TH.menu_border);
  spr.drawCircle(x, y, radius / 2, TH.menu_border);
  spr.drawLine(x, y - radius, x, y + radius, TH.menu_border);
  spr.drawLine(x - radius, y, x + radius, y, TH.menu_border);
  spr.drawString("N", x + 7, y - radius - 4, FONT_DEFAULT);
}

void radarPoint(Direction path, int x, int y, int radius, double scale, bool selected)
{
  if(!std::isfinite(path.azimuth)) return;
  const double angle = path.azimuth * 0.017453292519943295;
  const double offset = fmin(1.0, path.kilometres / scale) * radius;
  spr.fillCircle(x + lround(offset * sin(angle)), y - lround(offset * cos(angle)),
                 selected ? 3 : 2, selected ? TH.menu_hdr : TH.menu_item);
}

bool tick(bool visible)
{
  if(!diskAvailable() || streaming()) return false;
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
  static uint32_t lastTick;
  if(millis() - lastTick < 25) return false;
  lastTick = millis();

  if(verify.file) verifyChunk();
  else
  {
    static uint32_t lastPending;
    if(lastTick - lastPending >= 750)
    {
      lastPending = lastTick;
      for(auto kind : {Kind::Fm, Kind::Shortwave})
        if(LittleFS.exists(pendingPath(kind)) && startVerification(kind, true)) break;
    }
  }
  if(!visible) return false;

  const auto kind = currentMode == FM ? Kind::Fm : Kind::Shortwave;
  const uint32_t hz = kind == Kind::Fm ? freqToHz(getReceiverFrequency(currentFrequency), currentMode)
                                      : currentFrequency;
  const int i = slot(kind);
  if(!verified[i])
  {
    if(!verify.file && lastTick % 250 < 25 && status[i] != Status::Invalid && status[i] != Status::WriteError)
      startVerification(kind, false);
    return lastTick % 250 < 25;
  }
  const uint16_t pi = kind == Kind::Fm ? getStableRdsPiCode() : 0;
  const bool clock = clockAvailable();
  const time_t now = time(nullptr);
  struct tm utc{};
  if(clock) gmtime_r(&now, &utc);
  const unsigned date = clock ? (utc.tm_year + 1900) * 10000 + (utc.tm_mon + 1) * 100 + utc.tm_mday : 0;
  const unsigned minute = utc.tm_hour * 60 + utc.tm_min;

  if(info.hz != hz || info.kind != kind || info.pi != pi ||
     (kind == Kind::Shortwave && (info.date != date || info.minute != minute || info.clock != clock)))
  {
    const bool radar = info.radar;
    info = {};
    info.radar = radar;
    info.hz = hz;
    info.kind = kind;
    info.pi = pi;
    info.date = date;
    info.clock = clock;
    info.minute = minute;
    info.weekday = (utc.tm_wday + 6) % 7;
    info.origin = home();
    fs::File file = LittleFS.open(databasePath(kind), "r");
    if(!readHeader(file, kind, info.header) || !bound(file, info.header, kind, hz, false, info.first))
    {
      verified[i] = false;
      status[i] = Status::Invalid;
      return true;
    }
    info.end = info.first;
    if(!bound(file, info.header, kind, hz, true, info.end))
    {
      verified[i] = false;
      status[i] = Status::Invalid;
      return true;
    }
    info.seasonal = (!info.header.validFrom || date >= info.header.validFrom) &&
                    (!info.header.validUntil || date <= info.header.validUntil);
    info.next = info.first;
    stepInfo(file);
    return true;
  }
  if(kind == Kind::Fm) strlcpy(info.ps, getLiveRdsName(), sizeof(info.ps));
  if(info.ready && !info.advance) return lastTick % 250 < 25;
  fs::File file = LittleFS.open(databasePath(kind), "r");
  if(file) stepInfo(file);
  return true;
}

void drawInfo(int x, int y, int width)
{
  spr.fillRoundRect(x, y, width, 110, 4, TH.menu_bg);
  spr.drawRoundRect(x, y, width, 110, 4, TH.menu_border);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.menu_hdr);
  const int cx = x + width / 2;
  const bool fm = currentMode == FM;
  spr.drawString(fm ? "FM Station Info" : "EiBi+ Station Info", cx, y + 10, FONT_SMALL);
  spr.setTextColor(TH.menu_item);
  auto line = [&](const char *text, int row) {
    char shortText[maxTextSize];
    strlcpy(shortText, text, sizeof(shortText));
    auto length = strlen(shortText);
    while(length && spr.textWidth(shortText, FONT_DEFAULT) > width - 8)
    {
      while(length > 1 && (uint8_t(shortText[length - 1]) & 0xc0) == 0x80) --length;
      shortText[--length] = 0;
    }
    spr.drawString(shortText, cx, y + row, FONT_DEFAULT);
  };
  char text[maxTextSize];
  snprintf(text, sizeof(text), "%lu.%03lu kHz  R%u S%u", (unsigned long)(currentFrequency / 1000),
           (unsigned long)(currentFrequency % 1000), rssi, snr);
  line(text, 24);
  if(streaming()) return line("Receiver busy", 48);
  if(!verified[slot(fm ? Kind::Fm : Kind::Shortwave)])
    return line(databaseStatus(fm ? Kind::Fm : Kind::Shortwave), 48);
  if(!info.ready) return line("Reading candidates", 48);
  if(!info.matches)
  {
    line(fm ? "Unknown transmitter" : "No scheduled candidates", 52);
    return;
  }
  const auto path = direction(info.origin, info.record.point);
  if(info.radar)
  {
    if(!info.radarCount && std::isnan(path.azimuth)) return line("No bearing available", 54);
    const int cy = y + 66, radius = 30;
    const double scale = fm ? 500 : 10000;
    radarGrid(cx, cy, radius);
    for(unsigned i = 0; i < info.radarCount; ++i)
      radarPoint(info.radarPoints[i], cx, cy, radius, scale, false);
    radarPoint(path, cx, cy, radius, scale, true);
    if(std::isnan(path.azimuth)) strlcpy(text, "Selected site unavailable", sizeof(text));
    else snprintf(text, sizeof(text), "%.0f km / %.0f deg", path.kilometres, path.azimuth);
    return line(text, 103);
  }

  line(info.text[0], 38);
  snprintf(text, sizeof(text), "%.60s %.16s", info.text[1], info.text[2]);
  line(text, 49);
  if(fm)
  {
    if(info.pi) snprintf(text, sizeof(text), "PI %04X  PS %.8s", info.pi, info.ps);
    else snprintf(text, sizeof(text), "No stable PI  PS %.8s", info.ps);
  }
  else if(!info.clock) snprintf(text, sizeof(text), "UTC unknown - all schedules");
  else if(!info.seasonal) snprintf(text, sizeof(text), "Outside database season");
  else snprintf(text, sizeof(text), "%02u:%02u-%02u:%02u UTC %.10s %.12s",
                info.record.start / 60, info.record.start % 60, info.record.end / 60,
                info.record.end % 60, info.text[4], info.text[5]);
  line(text, 60);
  if(!std::isnan(path.azimuth))
    snprintf(text, sizeof(text), "%.0f km  %.0f deg", path.kilometres, path.azimuth);
  else snprintf(text, sizeof(text), "%s", info.origin.valid() ? "Bearing unavailable" : "Set home on DX web page");
  if(fm && info.record.erp != unknownErp)
  {
    const auto length = strlen(text);
    snprintf(text + length, sizeof(text) - length, "  %lu W", (unsigned long)info.record.erp);
  }
  line(text, 71);
  const char *identity = info.manual ? "Manual candidate" :
    fm && info.pi && info.record.pi == info.pi ? (info.piMatches > 1 ? "Shared RDS PI" : "RDS PI match") :
    info.matches > 1 ? "Multiple candidates" : "Database candidate";
  snprintf(text, sizeof(text), "%s (%lu)", identity, (unsigned long)info.matches);
  line(text, 83);
  line("Rotate: browse  Hold: radar", 100);
}

} // namespace dx
