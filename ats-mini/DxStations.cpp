#include "DxStations.h"
#include "DxDatabaseUpdate.h"
#include "DxWorldLand.h"
#include "DxWorldCoast.h"
#include "DxWorldBorders.h"
#include "DxSolar.h"

#include "Common.h"
#include "Digital.h"
#include "EIBI.h"
#include "InternetRadio.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <atomic>
#include <algorithm>
#include <array>
#include <ctime>
#include <cstring>

namespace dx {
namespace {

enum class Status { Empty, Checking, Ready, Invalid, WriteError };
std::atomic<Status> status[3]{};
std::atomic<bool> verified[3]{};
bool checked[3]{};
constexpr Kind kinds[] = {Kind::Fm, Kind::Shortwave, Kind::Cty};

struct Verification {
  fs::File file;
  Header header{};
  Kind kind = Kind::Fm;
  bool pending = false;
  bool crcComplete = false;
  uint32_t crc = 0;
  uint32_t previousHz = 0;
  char previousAlias[maxTextSize]{};
  uint32_t index = 0;
} verify;

struct Selection {
  Header header{};
  Record record{};
  Kind kind = Kind::Fm;
  uint32_t hz = 0, first = 0, end = 0, selected = 0, next = 0, matches = 0, piMatches = 0;
  int advance = 0;
  uint16_t pi = 0;
  unsigned minute = 0, weekday = 0, date = 0, yesterday = 0;
  bool clock = false, seasonal = true, ready = false, manual = false;
  bool legacy = false;
  size_t legacyOffset = SIZE_MAX, legacyFirst = SIZE_MAX;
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
MapView stationMap;
std::atomic<unsigned> locationRevision;

unsigned slot(Kind kind) { return unsigned(kind) - 1; }

unsigned utcDate(const struct tm &utc)
{
  return (utc.tm_year + 1900) * 10000 + (utc.tm_mon + 1) * 100 + utc.tm_mday;
}

bool scheduleTime(struct tm &utc, unsigned &date, unsigned &yesterday)
{
  if(!clockGetDate(nullptr, nullptr, nullptr, nullptr)) return false;
  const time_t now = time(nullptr);
  const time_t previous = now - 86400;
  struct tm day{};
  if(!gmtime_r(&now, &utc) || !gmtime_r(&previous, &day)) return false;
  date = utcDate(utc);
  yesterday = utcDate(day);
  return true;
}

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
         parseRecord(bytes, kind, file.size() - header.strings, record, header.recordSize);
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
      databaseUpdateVerified(kind, false);
      return;
    }
    if(!valid) LittleFS.remove(pendingPath(kind));
  }
  if(!verify.pending || valid) checked[i] = true;
  if(valid)
  {
    verified[i] = true;
    status[i] = Status::Ready;
    info.hz = 0;
  }
  else status[i] = Status::Invalid;
  if(verify.pending) databaseUpdateVerified(kind, valid);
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
        if(!parseRecord(bytes + at, verify.kind, verify.file.size() - header.strings, record, header.recordSize) ||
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
    if(verify.kind == Kind::Cty)
    {
      if(!readText(verify.file, header, record.text[1], field) ||
         std::strcmp(verify.previousAlias, field) >= 0) return finishVerification(false);
      const char *alias = field + (field[0] == '=');
      if(!*alias || std::strspn(alias, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/") != std::strlen(alias))
        return finishVerification(false);
      strlcpy(verify.previousAlias, field, sizeof(verify.previousAlias));
    }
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
  return info.kind == Kind::Fm || (info.clock &&
         scheduled(info.header, entry, info.weekday, info.minute, info.date, info.yesterday));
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

bool legacyInfo(uint32_t hz, const struct tm &utc, unsigned date)
{
  if(hz % 1000 || hz / 1000 > UINT16_MAX || !eibiLegacyAvailable()) return false;
  const unsigned minute = utc.tm_hour * 60 + utc.tm_min;
  if(info.legacy && info.hz == hz && info.date == date && info.minute == minute && !info.advance)
    return false;
  const StationSchedule *entry;
  if(info.legacy && info.hz == hz && info.date == date && info.minute == minute && info.matches)
  {
    entry = eibiAtSameFreq(utc.tm_hour, utc.tm_min, &info.legacyOffset, false);
    if(!entry)
    {
      info.legacyOffset = info.legacyFirst;
      entry = eibiAtSameFreq(utc.tm_hour, utc.tm_min, &info.legacyOffset, true);
    }
  }
  else
  {
    info = {};
    info.kind = Kind::Shortwave;
    info.hz = hz;
    info.date = date;
    info.minute = minute;
    info.clock = true;
    info.origin = home();
    entry = eibiLookup(hz / 1000, utc.tm_hour, utc.tm_min, &info.legacyOffset);
    info.legacyFirst = info.legacyOffset;
  }
  info.advance = 0;
  info.legacy = info.ready = true;
  info.matches = entry ? 1 : 0;
  if(entry)
  {
    strlcpy(info.text[0], entry->name, sizeof(info.text[0]));
    info.record.start = entry->start_h * 60 + entry->start_m;
    info.record.end = entry->end_h * 60 + entry->end_m;
  }
  return true;
}

} // namespace

const char *databasePath(Kind kind)
{
  const char *paths[] = {"/dx-fm.atdx", "/dx-sw.atdx", "/dx-cty.atdx"};
  return paths[slot(kind)];
}

const char *pendingPath(Kind kind)
{
  const char *paths[] = {"/dx-fm.pending", "/dx-sw.pending", "/dx-cty.pending"};
  return paths[slot(kind)];
}

const char *uploadPath(Kind kind)
{
  const char *paths[] = {"/dx-fm.upload", "/dx-sw.upload", "/dx-cty.upload"};
  return paths[slot(kind)];
}

bool databaseMetadata(Kind kind, Header &header, std::size_t &size)
{
  if(!verified[slot(kind)] || !diskAvailable()) return false;
  fs::File file = LittleFS.open(databasePath(kind), "r");
  if(!readHeader(file, kind, header)) return false;
  size = file.size();
  return true;
}

const char *databaseStatus(Kind kind)
{
  switch(status[slot(kind)].load())
  {
    case Status::Checking: return "Checking database";
    case Status::Ready: return "Verified database";
    case Status::Invalid: return verified[slot(kind)] ? "Update rejected; previous database active" : "Invalid database";
    case Status::WriteError: return verified[slot(kind)] ? "Update failed; previous database active" : "Database write error";
    default: return "No verified database";
  }
}

bool scheduleAvailable() { return verified[slot(Kind::Shortwave)]; }

bool indexedSchedule(ScheduleSearch search, uint16_t frequency, size_t *offset,
                     StationSchedule &entry, bool &active)
{
  constexpr auto kind = Kind::Shortwave;
  constexpr size_t indexed = SIZE_MAX / 2 + 1;
  const bool tagged = offset && *offset != SIZE_MAX && (*offset & indexed);
  active = false;
  if(!scheduleAvailable() || !diskAvailable() || streaming()) return false;
  struct tm utc{};
  unsigned date, yesterday;
  if(!scheduleTime(utc, date, yesterday)) return false;
  fs::File file = LittleFS.open(databasePath(kind), "r");
  Header header;
  if(!readHeader(file, kind, header)) return false;
  active = dateInRange(date, header.validFrom, header.validUntil);
  if(!active && !dateInRange(yesterday, header.validFrom, header.validUntil)) return false;
  const auto minute = utc.tm_hour * 60 + utc.tm_min;
  const auto weekday = (utc.tm_wday + 6) % 7;
  const bool same = search == ScheduleSearch::Same || search == ScheduleSearch::NextSame;
  const bool previous = search == ScheduleSearch::Previous;
  uint32_t at = 0;
  uint32_t hz = uint32_t(frequency) * 1000;
  Record record;
  if(same)
  {
    if(!tagged) return false;
    at = *offset & ~indexed;
    if(!readRecord(file, header, kind, at, record)) return false;
    hz = record.hz;
    if(hz != uint32_t(frequency) * 1000) return false;
    if(search == ScheduleSearch::NextSame) ++at;
  }
  else
  {
    if(!bound(file, header, kind, hz, search == ScheduleSearch::Next, at)) return false;
    if(previous)
    {
      if(!at) return false;
      --at;
    }
  }
  for(; at < header.count; at = previous ? at - 1 : at + 1)
  {
    if(!readRecord(file, header, kind, at, record)) return false;
    if((same || search == ScheduleSearch::Exact) && record.hz != hz) return false;
    if(record.hz % 1000 || !scheduled(header, record, weekday, minute, date, yesterday)) continue;
    char name[maxTextSize];
    if(!readText(file, header, record.text[0], name)) return false;
    active = true;
    if(offset) *offset = indexed | at;
    entry.freq = record.hz / 1000;
    entry.start_h = record.start / 60;
    entry.start_m = record.start % 60;
    entry.end_h = record.end / 60;
    entry.end_m = record.end % 60;
    size_t length = std::min(strlen(name), sizeof(entry.name) - 1);
    while(length && (uint8_t(name[length]) & 0xc0) == 0x80) --length;
    memcpy(entry.name, name, length);
    entry.name[length] = 0;
    return true;
  }
  return false;
}

bool callsignEntity(const char *call, Entity &entity)
{
  constexpr auto kind = Kind::Cty;
  if(!verified[slot(kind)] || !diskAvailable() || streaming()) return false;
  fs::File file = LittleFS.open(databasePath(kind), "r");
  Header header;
  if(!readHeader(file, kind, header)) return false;
  return resolveCallsign(call, [&](const char *alias) {
    uint32_t low = 0, high = header.count;
    while(low < high)
    {
      const auto mid = low + (high - low) / 2;
      Record record;
      char field[maxTextSize];
      if(!readRecord(file, header, kind, mid, record) || !readText(file, header, record.text[1], field))
        return false;
      const auto order = strcmp(field, alias);
      if(order < 0) low = mid + 1;
      else if(order > 0) high = mid;
      else
      {
        entity.point = record.point;
        entity.cq = record.start;
        entity.itu = record.end;
        return readText(file, header, record.text[0], entity.name) &&
               readText(file, header, record.text[3], entity.code);
      }
    }
    return false;
  });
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
  if(settings.putBytes("Location", &position, sizeof(position)) != sizeof(position)) return false;
  ++locationRevision;
  return true;
}

void openInfo()
{
  info = {};
  stationView = StationView::List;
  stationMap = {};
}

void rotateInfo(int amount)
{
  if(info.legacy && info.matches && amount)
  {
    info.advance = 1;
    return;
  }
  if(!info.ready || info.matches < 2 || !amount) return;
  if(!info.advance) info.next = info.selected;
  info.advance = amount > 0 ? 1 : -1;
}

void nextStationView()
{
  stationView = StationView((int(stationView) + 1) % 3);
}

bool stationMapVisible() { return stationView == StationView::World; }
bool adjustStationMap(int amount)
{
  if(!stationMapVisible()) return false;
  stationMap.adjust(amount);
  return true;
}

bool controlStationMap()
{
  if(!stationMapVisible()) return false;
  stationMap.nextControl();
  return true;
}

void MapView::nextControl() { control = (control + 1) % 6; }

void MapView::adjust(int amount)
{
  if(!amount) return;
  const auto previousPreset = preset;
  const int previousZoom = zoom, previousEast = east, previousNorth = north;
  switch(control)
  {
    case 0:
      preset = MapPreset((int(preset) + amount % 5 + 5) % 5);
      zoom = east = north = 0;
      break;
    case 1: zoom = std::clamp(zoom + amount, -6, 12); break;
    case 2: east = (east + amount * 3) % 360; break;
    case 3: north = std::clamp(north + amount * 3, -90, 90); break;
    case 4: borders = !borders; break;
    case 5: longPath = !longPath; break;
  }
  if(preset != previousPreset || zoom != previousZoom || east != previousEast || north != previousNorth) {
    lastMotion = millis();
    redrawDetail = true;
  }
}

bool MapView::takeSettledRedraw(uint32_t now)
{
  if(!redrawDetail || now - lastMotion < settleMs) return false;
  redrawDetail = false;
  return true;
}

bool MapView::preview(uint32_t now)
{
  takeSettledRedraw(now);
  return redrawDetail;
}

const char *MapView::label(bool czech) const
{
  switch(control)
  {
    case 1: return czech ? "Meritko" : "Zoom";
    case 2: return czech ? "Posun V/Z" : "Pan E/W";
    case 3: return czech ? "Posun S/J" : "Pan N/S";
    case 4: return borders ? (czech ? "Hranice zap" : "Borders on") : (czech ? "Hranice vyp" : "Borders off");
    case 5: return longPath ? (czech ? "Dlouha trasa" : "Long path") : (czech ? "Kratka trasa" : "Short path");
  }
  switch(preset)
  {
    case MapPreset::Fit: return czech ? "Vsechny body" : "Fit all";
    case MapPreset::Detail: return czech ? "Vybrany bod" : "Selected";
    case MapPreset::Europe: return czech ? "Evropa" : "Europe";
    case MapPreset::Azimuthal: return czech ? "Azimutalni" : "Azimuthal";
    default: return czech ? "Svet" : "World";
  }
}

namespace {
int mapWidth = WorldWidth, mapHeight = WorldHeight;
int mapX = (DISPLAY_WIDTH - WorldWidth) / 2;

void setMapViewport(int width)
{
  if(width <= 0) width = DISPLAY_WIDTH;
  mapWidth = std::clamp(width - 16, 1, WorldWidth);
  mapHeight = std::max(1, WorldHeight * mapWidth / WorldWidth);
  mapX = (width - mapWidth) / 2;
}
constexpr int MapY = 19;
double viewLon, viewLat, viewScale = 1;
int sourceX[WorldWidth];
Location azimuthOrigin;
int azimuthRadius = WorldHeight / 2 - 2;
double azimuthScale = 1;
double azimuthSinLat, azimuthCosLat, azimuthMinDot;

int worldX(int32_t longitude)
{
  const double lon = longitude / 1e6 - viewLon;
  const double delta = std::remainder(lon, 360);
  return mapX + int(std::floor((180 + delta * viewScale) * (mapWidth - 1) / 360));
}

int worldY(int32_t latitude)
{
  return MapY + int(std::floor((90 - (latitude / 1e6 - viewLat) * viewScale) * (mapHeight - 1) / 180));
}

bool mapPixel(Location point, int &x, int &y)
{
  if(!point.valid()) return false;
  if(azimuthOrigin.valid())
  {
    const double lat = point.latitude * (Degree / 1e6);
    const double delta = (point.longitude - azimuthOrigin.longitude) * (Degree / 1e6);
    const double sinLat = std::sin(lat), cosLat = std::cos(lat);
    const double meridian = cosLat * std::cos(delta);
    const double dot = azimuthSinLat * sinLat + azimuthCosLat * meridian;
    if(azimuthMinDot > -1 && dot < azimuthMinDot) return false;
    const double east = cosLat * std::sin(delta);
    const double north = azimuthCosLat * sinLat - azimuthSinLat * meridian;
    const double cross = std::sqrt(east * east + north * north);
    const double radius = std::atan2(cross, dot) * (azimuthRadius * azimuthScale / Pi);
    const double scale = cross < 1e-12 ? 0 : radius / cross;
    x = mapX + mapWidth / 2 + lround(east * scale);
    // At an antipode there is no unique azimuth. Mark it on the south rim.
    y = MapY + mapHeight / 2 + (cross < 1e-12 ? lround(radius) : -lround(north * scale));
  }
  else
  {
    x = worldX(point.longitude);
    y = worldY(point.latitude);
  }
  return x >= mapX && x < mapX + mapWidth && y >= MapY && y < MapY + mapHeight;
}

void mapTitle(const char *title)
{
  if(!title) return;
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.menu_hdr);
  spr.drawString(title, mapX + mapWidth / 2, 9, FONT_SMALL);
}

// Cache the background only. Markers, the selected path and captions are drawn on top.
struct BackdropCache {
  uint16_t *pixels = static_cast<uint16_t *>(ps_malloc(WorldWidth * WorldHeight * sizeof(uint16_t)));
  std::array<double, 7> key{};
  int width = 0;
  bool valid = false;
};

BackdropCache &backdropCache()
{
  static BackdropCache cache;
  return cache;
}

template<typename Draw>
void mapBackdrop(const std::array<double, 7> &key, Draw draw)
{
  auto &cache = backdropCache();
  auto *screen = static_cast<uint16_t *>(spr.getBuffer());
  if(!cache.pixels || !screen) { draw(); return; }
  const bool hit = cache.valid && cache.width == mapWidth && key == cache.key;
  if(!hit) draw();
  for(int y = 0; y < mapHeight; ++y)
  {
    auto *row = screen + (y + MapY) * DISPLAY_WIDTH + mapX;
    auto *saved = cache.pixels + y * mapWidth;
    if(hit) memcpy(row, saved, mapWidth * sizeof(*row));
    else memcpy(saved, row, mapWidth * sizeof(*row));
  }
  cache.key = key;
  cache.width = mapWidth;
  cache.valid = true;
}
}

static void drawRectangularBackdrop(const SolarPosition *sun, bool borders, bool preview)
{
  static float hourCos[WorldWidth];
  static int cachedWidth;
  static double cachedLongitude = NAN;
  static double cachedViewLon = NAN, cachedScale = NAN;
  if(cachedWidth != mapWidth || cachedViewLon != viewLon || cachedScale != viewScale ||
     (sun && cachedLongitude != sun->longitude))
  {
    cachedLongitude = sun ? sun->longitude : NAN;
    cachedViewLon = viewLon;
    cachedWidth = mapWidth;
    cachedScale = viewScale;
    for(int x = 0; x < mapWidth; ++x)
    {
      const auto lon = viewLon + (360.0 * (x + .5) / mapWidth - 180) / viewScale;
      sourceX[x] = int(std::floor((lon + 540) * LandWidth / 360)) % LandWidth;
      if(sun) hourCos[x] = std::cos((lon - sun->longitude) * Degree);
    }
  }
  const double sinDecl = sun ? std::sin(sun->latitude * Degree) : 0;
  const double cosDecl = sun ? std::cos(sun->latitude * Degree) : 0;
  constexpr uint16_t colors[] = {0x0926, 0x4bce, 0x0044, 0x2129, 0x3230, 0x7450};
  for(int y = 0; y < mapHeight; ++y)
  {
    const double lat = viewLat + (90 - 180.0 * (y + .5) / mapHeight) / viewScale;
    const double latitude = lat * Degree;
    const int row = int((90 - lat) * LandHeight / 180);
    const float vertical = std::sin(latitude) * sinDecl, horizontal = std::cos(latitude) * cosDecl;
    int start = 0, previous = -1;
    for(int x = 0; x <= mapWidth; ++x)
    {
      int color = -1;
      if(x < mapWidth)
      {
        const int col = sourceX[x];
        const bool land = WorldLand[row][col / 8] & (0x80 >> (col % 8));
        const float altitude = sun ? vertical + horizontal * hourCos[x] : 1;
        color = land + (altitude >= 0 ? 0 : altitude < -0.10452846f ? 2 : 4);
      }
      if(color != previous)
      {
        if(previous >= 0) spr.drawFastHLine(mapX + start, MapY + y, x - start, colors[previous]);
        start = x;
        previous = color;
      }
    }
  }
  for(int lon = -120; lon <= 120; lon += 60)
  {
    const auto x = worldX(lon * 1000000);
    if(x >= mapX && x < mapX + mapWidth) spr.drawFastVLine(x, MapY, mapHeight, 0x3a6a);
  }
  for(int lat = -60; lat <= 60; lat += 30)
  {
    const auto y = worldY(lat * 1000000);
    if(y >= MapY && y < MapY + mapHeight) spr.drawFastHLine(mapX, y, mapWidth, 0x3a6a);
  }
  if(!preview && (viewScale > 1 || borders))
  {
    spr.setClipRect(mapX, MapY, mapWidth, mapHeight);
    const auto lines = [](const auto &coast, uint16_t color) {
      int lastX = 0, lastY = 0;
      bool connected = false;
      for(const auto point : coast)
      {
        if(point.lon == 32767) { connected = false; continue; }
        const auto x = worldX(point.lon * 10000), y = worldY(point.lat * 10000);
        if(connected && std::abs(x - lastX) < mapWidth * viewScale / 2 &&
           (x >= mapX || lastX >= mapX) && (x < mapX + mapWidth || lastX < mapX + mapWidth) &&
           (y >= MapY || lastY >= MapY) && (y < MapY + mapHeight || lastY < MapY + mapHeight))
          spr.drawLine(lastX, lastY, x, y, color);
        lastX = x;
        lastY = y;
        connected = true;
      }
    };
    if(viewScale > 1) lines(WorldCoast, 0x6d53);
    if(borders) lines(WorldBorders, 0x8c71);
    spr.clearClipRect();
  }
}

static void drawRectangularMap(const char *title, Location origin, const SolarPosition *sun, MapExtent extent,
                               bool borders = false, bool preview = false)
{
  azimuthOrigin = {};
  viewScale = extent.scale;
  viewLon = std::remainder(extent.longitude, 360.);
  viewLat = std::clamp(extent.latitude, -90 + 90 / viewScale, 90 - 90 / viewScale);
  mapTitle(title);
  mapBackdrop({0, viewLon, viewLat, viewScale, sun ? sun->longitude : 999, sun ? sun->latitude : 999,
               double(borders * 2 + preview)}, [&] { drawRectangularBackdrop(sun, borders, preview); });
  int x, y;
  if(mapPixel(origin, x, y))
  {
    spr.drawFastHLine(x - 4, y, 9, TFT_CYAN);
    spr.drawFastVLine(x, y - 4, 9, TFT_CYAN);
  }
}

void drawWorldMap(const char *title, Location origin, const SolarPosition *sun, bool zoom)
{
  setMapViewport(DISPLAY_WIDTH);
  const bool local = zoom && origin.valid();
  drawRectangularMap(title, origin, sun, local ? MapExtent{origin.longitude / 1e6, origin.latitude / 1e6, 2}
                                               : MapExtent{0, 0, 1});
}

void worldMarker(Location point, bool selected)
{
  int x, y;
  if(mapPixel(point, x, y)) spr.fillCircle(x, y, selected ? 4 : 2, selected ? TFT_YELLOW : TFT_WHITE);
}

void worldCaption(const char *caption, const char *controls)
{
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.text);
  spr.drawString(caption, DISPLAY_WIDTH / 2, 142, FONT_DEFAULT);
  spr.setTextColor(TH.text_muted);
  spr.drawString(controls, DISPLAY_WIDTH / 2, 160, FONT_DEFAULT);
}

void dxMapCaption(const char *caption, const char *details, const char *controls, int viewportWidth)
{
  const int width = viewportWidth > 0 ? viewportWidth : DISPLAY_WIDTH;
  const int top = viewportWidth > 0 ? MapY + mapHeight + 10 : 137;
  spr.setClipRect(0, top - 5, width, DISPLAY_HEIGHT - top + 5);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.text);
  spr.drawString(caption, width / 2, top, FONT_DEFAULT);
  spr.drawString(details, width / 2, top + 13, FONT_DEFAULT);
  spr.setTextColor(TH.text_muted);
  if(controls) spr.drawString(controls, width / 2, top + 26, FONT_DEFAULT);
  spr.clearClipRect();
}

namespace {
struct MapCluster { int16_t x, y; uint8_t count; };
void addCluster(MapCluster (&clusters)[24], unsigned &used, int x, int y)
{
  for(unsigned i = 0; i < used; ++i)
    if(std::abs(x - clusters[i].x) <= 5 && std::abs(y - clusters[i].y) <= 5)
    {
      ++clusters[i].count;
      return;
    }
  if(used < ITEM_COUNT(clusters)) clusters[used++] = {int16_t(x), int16_t(y), 1};
}

void drawClusters(const MapCluster *clusters, unsigned used)
{
  spr.setTextDatum(MC_DATUM);
  for(unsigned i = 0; i < used; ++i)
  {
    const auto &point = clusters[i];
    if(point.count == 1) spr.fillCircle(point.x, point.y, 2, TFT_WHITE);
    else
    {
      spr.fillCircle(point.x, point.y, 6, TH.menu_bg);
      spr.drawCircle(point.x, point.y, 6, TFT_WHITE);
      spr.setTextColor(TFT_WHITE);
      char count[4];
      snprintf(count, sizeof(count), "%u", point.count);
      spr.drawString(count, point.x, point.y, FONT_DEFAULT);
    }
  }
}

void drawMapPath(Location origin, Location selected, bool longPath)
{
  const auto path = direction(origin, selected);
  if(!std::isfinite(path.azimuth) || path.kilometres < 1) return;
  const double length = longPath ? 2 * Pi * EarthRadiusKm - path.kilometres : path.kilometres;
  const double bearing = path.azimuth + (longPath ? 180 : 0);
  int previousX = 0, previousY = 0;
  bool previousVisible = false;
  for(unsigned i = 0; i <= 40; ++i)
  {
    const auto point = destination(origin, bearing, length * i / 40);
    int x, y;
    const bool visible = mapPixel(point, x, y);
    if(visible && previousVisible && std::abs(x - previousX) < mapWidth / 3 &&
       std::abs(y - previousY) < mapHeight / 3)
      spr.drawLine(previousX, previousY, x, y, 0x07d0);
    if(visible) { previousX = x; previousY = y; }
    previousVisible = visible;
  }
}
}

void drawDxMap(const char *title, Location origin, const Location *points, unsigned count,
               Location selected, MapView &view, bool drawPath, int viewportWidth)
{
  setMapViewport(viewportWidth);
  const bool preview = view.preview(millis());
  const auto preset = view.preset;
  const Location anchor = selected.valid() ? selected : origin;
  if(preset == MapPreset::Azimuthal && origin.valid())
  {
    azimuthOrigin = origin;
    azimuthRadius = mapHeight / 2 - 2;
    const auto selectedPath = direction(origin, selected);
    const double maxZoom = std::isfinite(selectedPath.kilometres) && selectedPath.kilometres > 0 ?
                           Pi * EarthRadiusKm / selectedPath.kilometres : 8.;
    azimuthScale = std::clamp(std::pow(1.2, view.zoom), 1., std::clamp(maxZoom, 1., 8.));
    const double lat = origin.latitude * (Degree / 1e6);
    azimuthSinLat = std::sin(lat);
    azimuthCosLat = std::cos(lat);
    azimuthMinDot = std::cos(std::min(Pi, Pi * (1 + .01 / azimuthRadius) / azimuthScale));
    mapTitle(title);
    mapBackdrop({1, double(origin.latitude), double(origin.longitude), azimuthScale,
                 double(view.borders), double(TH.bg), double(preview)}, [&] {
      const int x = mapX + mapWidth / 2, y = MapY + mapHeight / 2;
      spr.fillCircle(x, y, azimuthRadius, 0x0926);
      spr.drawCircle(x, y, azimuthRadius, 0x636c);
      for(int r = 1; r <= 3; ++r) spr.drawCircle(x, y, azimuthRadius * r / 4, 0x3a6a);
      const auto lines = [preview](const auto &linework, uint16_t color) {
        int lastX = 0, lastY = 0;
        bool connected = false;
        unsigned vertex = 0;
        for(const auto point : linework)
        {
          if(point.lon == 32767) { connected = false; vertex = 0; continue; }
          if(preview && vertex++ % 4) continue;
          int px, py;
          if(!mapPixel({point.lat * 10000, point.lon * 10000}, px, py)) { connected = false; continue; }
          if(connected && std::abs(lastX - px) + std::abs(lastY - py) < azimuthRadius / 2)
            spr.drawLine(lastX, lastY, px, py, color);
          lastX = px;
          lastY = py;
          connected = true;
        }
      };
      lines(WorldCoast, 0x6d53);
      if(view.borders && !preview) lines(WorldBorders, 0x8c71);
      spr.drawFastHLine(x - 4, y, 9, TFT_CYAN);
      spr.drawFastVLine(x, y - 4, 9, TFT_CYAN);
    });
  }
  else
  {
    MapExtent extent{0, 0, 1};
    if(preset == MapPreset::Fit) extent = fitMap(points, count, origin.valid() ? origin : anchor);
    if(preset == MapPreset::Detail && anchor.valid())
      extent = {anchor.longitude / 1e6, anchor.latitude / 1e6, 5};
    if(preset == MapPreset::Europe) extent = {15, 52, 4};
    extent.scale = std::clamp(extent.scale * std::pow(1.2, view.zoom), 1., 16.);
    extent.longitude += view.east;
    extent.latitude += view.north;
    if(selected.valid() && !view.east && !view.north)
    {
      const auto dx = std::remainder(selected.longitude / 1e6 - extent.longitude, 360.);
      const auto dy = selected.latitude / 1e6 - extent.latitude;
      const auto xBound = 171 / extent.scale, yBound = 84 / extent.scale;
      extent.longitude += dx - std::clamp(dx, -xBound, xBound);
      extent.latitude += dy - std::clamp(dy, -yBound, yBound);
    }
    const time_t stamp = time(nullptr);
    struct tm utc{};
    SolarPosition sun{};
    const bool dated = clockGetDate(nullptr, nullptr, nullptr, nullptr) && gmtime_r(&stamp, &utc);
    if(dated)
    {
      const int year = utc.tm_year + 1900;
      const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
      sun = sunPosition(leap ? 366 : 365, utc.tm_yday, utc.tm_hour + utc.tm_min / 60.);
    }
    drawRectangularMap(title, origin, dated ? &sun : nullptr, extent, view.borders, preview);
  }
  spr.setClipRect(mapX, MapY, mapWidth, mapHeight);
  if(drawPath && !preview) drawMapPath(origin, selected, view.longPath);
  MapCluster clusters[24]{};
  unsigned used = 0;
  for(unsigned i = 0; i < count; ++i)
  {
    int x, y;
    if(mapPixel(points[i], x, y)) addCluster(clusters, used, x, y);
  }
  drawClusters(clusters, used);
  worldMarker(selected, true);
  spr.clearClipRect();
}

void drawStationMap()
{
  const auto point = info.ready && info.matches && !streaming() ? info.record.point : Location{};
  drawDxMap(currentMode == FM ? "FM / World map" : "EiBi+ / World map", info.origin,
            info.radarPoints, info.ready && !streaming() ? info.radarCount : 0, point, stationMap);
  char caption[52];
  char details[64] = "";
  if(streaming()) strlcpy(caption, "Receiver busy", sizeof(caption));
  else if(!info.ready || !info.matches)
    strlcpy(caption, !info.ready ? databaseStatus(currentMode == FM ? Kind::Fm : Kind::Shortwave)
                               : "No candidates", sizeof(caption));
  else
  {
    const auto path = direction(info.origin, info.record.point);
    if(std::isfinite(path.azimuth))
      snprintf(caption, sizeof(caption), "%.24s %.0f km / %.0f deg %s", info.text[0],
               stationMap.longPath ? 2 * Pi * EarthRadiusKm - path.kilometres : path.kilometres,
               std::fmod(path.azimuth + (stationMap.longPath ? 180 : 0), 360.),
               stationMap.longPath ? "LP" : "SP");
    else if(info.record.point.valid())
      snprintf(caption, sizeof(caption), "%.22s  %.1f / %.1f", info.text[0],
               info.record.point.latitude / 1e6, info.record.point.longitude / 1e6);
    else snprintf(caption, sizeof(caption), "%.25s  No coordinates", info.text[0]);
    snprintf(details, sizeof(details), "%s %lu Hz  R%u S%u", info.legacy ? "Legacy" : currentMode == FM ? "FM DB" : "EiBi+",
             (unsigned long)currentFrequency, rssi, snr);
  }
  char controls[64];
  snprintf(controls, sizeof(controls), "%s | Turn select, hold+turn adjust, 2s option", stationMap.label());
  dxMapCaption(caption, details, controls);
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

void radarStations(Location origin, const Location *points, unsigned count, Location selected,
                   int x, int y, int radius, double scale)
{
  radarGrid(x, y, radius);
  MapCluster clusters[24]{};
  unsigned used = 0;
  for(unsigned i = 0; i < count; ++i)
  {
    const auto path = direction(origin, points[i]);
    if(!std::isfinite(path.azimuth)) continue;
    const double angle = path.azimuth * Degree;
    const double distance = std::fmin(1., path.kilometres / scale) * radius;
    addCluster(clusters, used, x + lround(distance * std::sin(angle)), y - lround(distance * std::cos(angle)));
  }
  drawClusters(clusters, used);
  const auto path = direction(origin, selected);
  if(std::isfinite(path.azimuth)) radarPoint(path, x, y, radius, scale, true);
  else if(std::isfinite(path.kilometres)) spr.drawCircle(x, y, 4, TFT_YELLOW);
}

bool tick(bool visible)
{
  tickDatabaseUpdate();
  if(visible && stationMapVisible() && stationMap.takeSettledRedraw(millis())) return true;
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
      for(auto kind : kinds)
        if(!checked[slot(kind)] && LittleFS.exists(databasePath(kind)) && startVerification(kind, false)) break;
      if(!verify.file && !databaseTransferActive())
        for(auto kind : kinds)
          if(LittleFS.exists(pendingPath(kind)) && startVerification(kind, true)) break;
    }
  }
  if(!visible) return false;

  static unsigned displayedLocation;
  const unsigned revision = locationRevision;
  if(revision != displayedLocation)
  {
    displayedLocation = revision;
    info.hz = 0;
  }
  const auto kind = currentMode == FM ? Kind::Fm : Kind::Shortwave;
  const uint32_t hz = kind == Kind::Fm ? freqToHz(getReceiverFrequency(currentFrequency), currentMode)
                                      : currentFrequency;
  const int i = slot(kind);
  struct tm utc{};
  unsigned date = 0, yesterday = 0;
  const bool clock = scheduleTime(utc, date, yesterday);
  if(!verified[i])
  {
    if(kind == Kind::Shortwave && clock && legacyInfo(hz, utc, date)) return true;
    if(!verify.file && lastTick % 250 < 25 && status[i] != Status::Invalid && status[i] != Status::WriteError)
      startVerification(kind, false);
    return lastTick % 250 < 25;
  }
  const uint16_t pi = kind == Kind::Fm ? getStableRdsPiCode() : 0;
  const unsigned minute = utc.tm_hour * 60 + utc.tm_min;
  if(kind == Kind::Shortwave && info.legacy && info.hz == hz && info.date == date &&
     info.minute == minute && clock) return legacyInfo(hz, utc, date);

  if(info.hz != hz || info.kind != kind || info.pi != pi ||
     (kind == Kind::Shortwave && (info.date != date || info.minute != minute || info.clock != clock)))
  {
    info = {};
    info.hz = hz;
    info.kind = kind;
    info.pi = pi;
    info.date = date;
    info.yesterday = yesterday;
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
    info.seasonal = dateInRange(date, info.header.validFrom, info.header.validUntil) ||
                    dateInRange(yesterday, info.header.validFrom, info.header.validUntil);
    info.next = info.first;
    stepInfo(file);
    if(kind == Kind::Shortwave && clock && info.ready && !info.matches &&
       !dateInRange(date, info.header.validFrom, info.header.validUntil)) legacyInfo(hz, utc, date);
    return true;
  }
  if(kind == Kind::Fm) strlcpy(info.ps, getLiveRdsName(), sizeof(info.ps));
  if(info.ready && !info.advance) return lastTick % 250 < 25;
  fs::File file = LittleFS.open(databasePath(kind), "r");
  if(file) stepInfo(file);
  if(kind == Kind::Shortwave && clock && info.ready && !info.matches &&
     !dateInRange(date, info.header.validFrom, info.header.validUntil)) legacyInfo(hz, utc, date);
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
  if(!fm && info.legacy)
  {
    line("Legacy Schedule", 49);
    line(info.matches ? info.text[0] : "No scheduled candidates", 63);
    if(info.matches) line("Rotate: browse", 82);
    return;
  }
  if(!verified[slot(fm ? Kind::Fm : Kind::Shortwave)])
    return line(databaseStatus(fm ? Kind::Fm : Kind::Shortwave), 48);
  if(!info.ready) return line("Reading candidates", 48);
  if(!info.matches)
  {
    line(fm ? "Unknown transmitter" : !info.clock ? "UTC unavailable" :
         !info.seasonal ? "Outside database season" : "No scheduled candidates", 52);
    return;
  }
  const auto path = direction(info.origin, info.record.point);
  if(stationView == StationView::Radar)
  {
    if(!info.origin.valid()) return line("Set home on DX web page", 54);
    if(!info.radarCount && std::isnan(path.azimuth)) return line("No bearing available", 54);
    const int cy = y + 66, radius = 30;
    const double scale = fm ? 500 : 10000;
    radarStations(info.origin, info.radarPoints, info.radarCount, info.record.point, cx, cy, radius, scale);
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
