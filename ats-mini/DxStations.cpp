#include "DxStations.h"
#include "DxWorldLand.h"
#include "DxWorldCoast.h"
#include "DxSolar.h"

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
  bool clock = false, seasonal = true, ready = false, manual = false;
  Location origin;
  double bestDistance = INFINITY;
  bool bestPi = false;
  Location radarPoints[24]{};
  unsigned radarCount = 0;
  char text[6][maxTextSize]{};
  char ps[9]{};
} info;
enum class StationView { List, Radar, World };
StationView stationView = StationView::List;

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
      if(entry.point.valid()) info.radarPoints[info.radarCount++] = entry.point;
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

void openInfo()
{
  info = {};
  stationView = StationView::List;
}

void rotateInfo(int amount)
{
  if(!info.ready || info.matches < 2 || !amount) return;
  if(!info.advance) info.next = info.selected;
  info.advance = amount > 0 ? 1 : -1;
}

void nextStationView()
{
  stationView = StationView((int(stationView) + 1) % 3);
}

bool stationMapVisible() { return stationView == StationView::World; }

namespace {
constexpr int MapX = (DISPLAY_WIDTH - WorldWidth) / 2;
constexpr int MapY = 19;
double viewLon, viewLat, viewScale = 1;
int sourceX[WorldWidth];

int worldX(int32_t longitude)
{
  const double lon = longitude / 1e6 - viewLon;
  const double delta = viewScale == 1 ? lon : std::remainder(lon, 360);
  return MapX + int(std::floor((180 + delta * viewScale) * (WorldWidth - 1) / 360));
}

int worldY(int32_t latitude)
{
  return MapY + int(std::floor((90 - (latitude / 1e6 - viewLat) * viewScale) * (WorldHeight - 1) / 180));
}
}

void drawWorldMap(const char *title, Location origin, const SolarPosition *sun, bool zoom)
{
  zoom = zoom && origin.valid();
  viewScale = zoom ? 2 : 1;
  viewLon = zoom ? origin.longitude / 1e6 : 0;
  viewLat = zoom ? std::fmax(-45, std::fmin(45, origin.latitude / 1e6)) : 0;
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.menu_hdr);
  spr.drawString(title, DISPLAY_WIDTH / 2, 9, FONT_SMALL);
  static float hourCos[WorldWidth];
  static double cachedLongitude = NAN;
  static double cachedViewLon = NAN, cachedScale = NAN;
  if(cachedViewLon != viewLon || cachedScale != viewScale || (sun && cachedLongitude != sun->longitude))
  {
    cachedLongitude = sun ? sun->longitude : NAN;
    cachedViewLon = viewLon;
    cachedScale = viewScale;
    for(int x = 0; x < WorldWidth; ++x)
    {
      const auto lon = viewLon + (360.0 * (x + .5) / WorldWidth - 180) / viewScale;
      sourceX[x] = int(std::floor((lon + 540) * WorldWidth / 360)) % WorldWidth;
      if(sun) hourCos[x] = std::cos((lon - sun->longitude) * Degree);
    }
  }
  const double sinDecl = sun ? std::sin(sun->latitude * Degree) : 0;
  const double cosDecl = sun ? std::cos(sun->latitude * Degree) : 0;
  constexpr uint16_t colors[] = {0x0926, 0x4bce, 0x0044, 0x2129, 0x3230, 0x7450};
  for(int y = 0; y < WorldHeight; ++y)
  {
    const double lat = viewLat + (90 - 180.0 * (y + .5) / WorldHeight) / viewScale;
    const double latitude = lat * Degree;
    const int row = int((90 - lat) * WorldHeight / 180);
    const float vertical = std::sin(latitude) * sinDecl, horizontal = std::cos(latitude) * cosDecl;
    int start = 0, previous = -1;
    for(int x = 0; x <= WorldWidth; ++x)
    {
      int color = -1;
      if(x < WorldWidth)
      {
        const int col = sourceX[x];
        const bool land = WorldLand[row][col / 8] & (0x80 >> (col % 8));
        const float altitude = sun ? vertical + horizontal * hourCos[x] : 1;
        color = land + (altitude >= 0 ? 0 : altitude < -0.10452846f ? 2 : 4);
      }
      if(color != previous)
      {
        if(previous >= 0) spr.drawFastHLine(MapX + start, MapY + y, x - start, colors[previous]);
        start = x;
        previous = color;
      }
    }
  }
  for(int lon = -120; lon <= 120; lon += 60)
  {
    const auto x = worldX(lon * 1000000);
    if(x >= MapX && x < MapX + WorldWidth) spr.drawFastVLine(x, MapY, WorldHeight, 0x3a6a);
  }
  for(int lat = -60; lat <= 60; lat += 30)
  {
    const auto y = worldY(lat * 1000000);
    if(y >= MapY && y < MapY + WorldHeight) spr.drawFastHLine(MapX, y, WorldWidth, 0x3a6a);
  }
  if(zoom)
  {
    spr.setClipRect(MapX, MapY, WorldWidth, WorldHeight);
    int lastX = 0, lastY = 0;
    bool connected = false;
    for(const auto point : WorldCoast)
    {
      if(point.lon == 32767) { connected = false; continue; }
      const auto x = worldX(point.lon * 10000), y = worldY(point.lat * 10000);
      if(connected && std::abs(x - lastX) < WorldWidth)
        spr.drawLine(lastX, lastY, x, y, 0x6d53);
      lastX = x;
      lastY = y;
      connected = true;
    }
    spr.clearClipRect();
  }
  if(origin.valid())
  {
    const int x = worldX(origin.longitude), y = worldY(origin.latitude);
    spr.drawFastHLine(x - 4, y, 9, TFT_CYAN);
    spr.drawFastVLine(x, y - 4, 9, TFT_CYAN);
  }
}

void worldMarker(Location point, bool selected)
{
  if(!point.valid()) return;
  const int x = worldX(point.longitude), y = worldY(point.latitude);
  if(x < MapX || x >= MapX + WorldWidth || y < MapY || y >= MapY + WorldHeight) return;
  spr.fillCircle(x, y, selected ? 4 : 2, selected ? TFT_YELLOW : TFT_WHITE);
}

void worldCaption(const char *caption, const char *controls)
{
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.text);
  spr.drawString(caption, DISPLAY_WIDTH / 2, 142, FONT_DEFAULT);
  spr.setTextColor(TH.text_muted);
  spr.drawString(controls, DISPLAY_WIDTH / 2, 160, FONT_DEFAULT);
}

void drawStationMap()
{
  drawWorldMap(currentMode == FM ? "FM / World map" : "EiBi+ / World map", info.origin);
  char caption[52];
  if(streaming()) strlcpy(caption, "Receiver busy", sizeof(caption));
  else if(!info.ready || !info.matches)
    strlcpy(caption, !info.ready ? databaseStatus(currentMode == FM ? Kind::Fm : Kind::Shortwave)
                               : "No candidates", sizeof(caption));
  else
  {
    for(unsigned i = 0; i < info.radarCount; ++i) worldMarker(info.radarPoints[i]);
    worldMarker(info.record.point, true);
    const auto path = direction(info.origin, info.record.point);
    if(std::isfinite(path.azimuth))
      snprintf(caption, sizeof(caption), "%.24s  %.0f km / %.0f deg", info.text[0], path.kilometres, path.azimuth);
    else if(info.record.point.valid())
      snprintf(caption, sizeof(caption), "%.22s  %.1f / %.1f", info.text[0],
               info.record.point.latitude / 1e6, info.record.point.longitude / 1e6);
    else snprintf(caption, sizeof(caption), "%.25s  No coordinates", info.text[0]);
  }
  worldCaption(caption, "Cyan: home  Turn: select  Hold: list");
}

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
    info = {};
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
  if(stationView == StationView::Radar)
  {
    if(!info.origin.valid()) return line("Set home on DX web page", 54);
    if(!info.radarCount && std::isnan(path.azimuth)) return line("No bearing available", 54);
    const int cy = y + 66, radius = 30;
    const double scale = fm ? 500 : 10000;
    radarGrid(cx, cy, radius);
    for(unsigned i = 0; i < info.radarCount; ++i)
      radarPoint(direction(info.origin, info.radarPoints[i]), cx, cy, radius, scale, false);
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
