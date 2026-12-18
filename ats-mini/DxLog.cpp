#include "DxLog.h"
#include "Common.h"
#include "Digital.h"
#include "DxDatabaseUpdate.h"
#include "DxHfActivity.h"
#include "DxStations.h"
#include "InternetRadio.h"
#include "Menu.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <atomic>
#include <algorithm>
#include <ctime>
#include <memory>
#include <mutex>

namespace dx {
namespace {
constexpr unsigned Limit = 192 * 1024;
constexpr unsigned Capacity = 48;
constexpr char Columns[] = "utc_epoch_s,mode,rf_hz,identity,source,rssi,snr,snr_db,dt_s,audio_hz,locator,km,azimuth,report\r\n";
constexpr char heardTemporary[] = "/dx-heard.tmp";
constexpr uint32_t maxLocatorAge = 30 * 86400;
HeardStation *heard = nullptr;
unsigned heardCount, heardNext;
bool heardDirty = false;

struct Row {
  uint32_t time, hz;
  float audio, snr, dt;
  Direction path;
  uint8_t mode, rssi, rsqSnr;
  bool decoded, selected;
  char identity[32], grid[9], report[8];
};
Row *queue = nullptr;
unsigned used = 0, head = 0, dropped = 0;
const char *message = "";
std::atomic<bool> logFt8Enabled{false};
std::mutex logLock;

struct LogTransfer {
  const bool held = takeDatabaseTransfer();
  ~LogTransfer() { if(held) releaseDatabaseTransfer(); }
};

bool readHeard(const char *path, HeardStation *rows, unsigned &count)
{
  fs::File file = LittleFS.open(path, "r");
  HeardHeader header{};
  if(!file || file.read(reinterpret_cast<uint8_t *>(&header), sizeof(header)) != sizeof(header) ||
     !validHeardHeader(header, file.size()))
    return false;
  const size_t size = header.count * sizeof(HeardStation);
  auto *bytes = reinterpret_cast<uint8_t *>(rows);
  if(file.read(bytes, size) != size || !validHeardRows(header, rows)) return false;
  count = header.count;
  return true;
}

bool initHeard()
{
  if(heard) return true;
  if(!diskAvailable()) return false;
  heard = static_cast<HeardStation *>(ps_calloc(HeardCapacity, sizeof(HeardStation)));
  if(!heard) return false;
  if(LittleFS.exists(heardPath)) readHeard(heardPath, heard, heardCount);
  return true;
}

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

void enqueue(const Row &row)
{
  if(!queue) queue = static_cast<Row *>(ps_malloc(sizeof(Row) * Capacity));
  if(!queue || used >= Capacity) { ++dropped; message = "Queue full"; return; }
  queue[(head + used) % Capacity] = row;
  ++used;
  message = "RX queued";
}

void decimal(char (&text)[20], double value, const char *format)
{
  text[0] = 0;
  if(std::isfinite(value)) snprintf(text, sizeof(text), format, value);
}

void csvText(char (&text)[70], const char *value)
{
  size_t end = 0;
  text[end++] = '"';
  if(*value && strchr("=+-@", *value)) text[end++] = '\'';
  for(; *value && end + 2 < sizeof(text); ++value)
  {
    if(*value == '"') text[end++] = '"';
    const auto byte = uint8_t(*value);
    text[end++] = byte < 32 || byte == 127 ? ' ' : *value;
  }
  text[end++] = '"';
  text[end] = 0;
}

bool writeRow(fs::File &file, const Row &row)
{
  char id[70], utc[14] = "", rf[14] = "", rssiText[4] = "", snrText[4] = "";
  char db[20], timing[20], audio[20], km[20], azimuth[20];
  csvText(id, row.identity);
  if(row.time) snprintf(utc, sizeof(utc), "%lu", (unsigned long)row.time);
  if(row.hz) snprintf(rf, sizeof(rf), "%lu", (unsigned long)row.hz);
  if(!row.decoded)
  {
    snprintf(rssiText, sizeof(rssiText), "%u", row.rssi);
    snprintf(snrText, sizeof(snrText), "%u", row.rsqSnr);
  }
  decimal(db, row.snr, "%.1f");
  decimal(timing, row.dt, "%.2f");
  decimal(audio, row.audio, "%.1f");
  decimal(km, row.path.kilometres, "%.1f");
  decimal(azimuth, row.path.azimuth, "%.0f");
  char line[270];
  const int count = snprintf(line, sizeof(line), "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\r\n",
    utc, row.decoded ? heardMode(row.mode) : bandModeDesc[row.mode], rf, id,
    row.decoded ? "decoded_rx" : row.selected ? "user_heard_selected_db" : "user_heard_rx",
    rssiText, snrText, db, timing, audio,
    row.grid, km, azimuth, row.report);
  return count > 0 && size_t(count) < sizeof(line) && file.write(reinterpret_cast<const uint8_t *>(line), count) == size_t(count);
}
} // namespace

const char *heardMode(uint8_t mode)
{
  using digital::Mode;
  switch(Mode(mode))
  {
    case Mode::Ft8: return "FT8";
    case Mode::Ft4: return "FT4";
    case Mode::Ft2: return "FT2";
    case Mode::Wspr: return "WSPR";
    case Mode::Js8: return "JS8";
    case Mode::Jt9: return "JT9";
    case Mode::Jt65A: return "JT65A";
    case Mode::Jt65B: return "JT65B";
    case Mode::Fst4: return "FST4";
    case Mode::Fst4w: return "FST4W";
    case Mode::Jtty: return "JTTY";
    case Mode::Packet1200: return "AX.25";
    default: return "";
  }
}

int heardBandOf(uint32_t hz)
{
  return hfBandOf(hz);
}

const char *heardBand(unsigned band)
{
  if(band < HfBandCount) return HfBands[band];
  return "";
}

void noteHeard(uint8_t mode, uint32_t utc, uint32_t hz, float snr, const char *call, const char *grid)
{
  if(!ats::stationCall(call) || !digital::hasStationFields(digital::Mode(mode))) return;
  const std::lock_guard<std::mutex> lock(logLock);
  if(!heard) return;
  unsigned index = 0;
  while(index < heardCount && (heard[index].mode != mode || strcmp(heard[index].call, call))) ++index;
  if(index == heardCount)
  {
    if(heardCount < HeardCapacity) ++heardCount;
    else
    {
      index = heardNext;
      heardNext = (heardNext + 1) % HeardCapacity;
      for(unsigned i = 0; i < heardCount; ++i)
        if(heard[i].lastUtc && heard[index].lastUtc && heard[i].lastUtc < heard[index].lastUtc) index = i;
    }
    heard[index] = {};
    heard[index].mode = mode;
    heard[index].bestSnr = UnknownSnr;
    strlcpy(heard[index].call, call, sizeof(heard[index].call));
  }
  auto &row = heard[index];
  const int band = heardBandOf(hz);
  if(band >= 0) row.bands |= 1u << band;
  if(row.count < UINT32_MAX) ++row.count;
  if(utc && (!row.firstUtc || utc < row.firstUtc)) row.firstUtc = utc;
  if(utc >= row.lastUtc && hz) row.hz = hz;
  if(utc > row.lastUtc) row.lastUtc = utc;
  const auto snrTenths = std::isfinite(snr) && std::abs(snr) <= 100 ? lround(snr * 10) : UnknownSnr;
  if(snrTenths > row.bestSnr) row.bestSnr = snrTenths;
  Location point;
  if(utc >= row.locatorUtc && locator(grid, point))
  {
    strlcpy(row.grid, grid, sizeof(row.grid));
    row.locatorUtc = utc;
  }
  heardDirty = true;
}

bool heardLocator(const char *call, uint32_t utc, char (&grid)[9], uint32_t &age)
{
  if(!utc || !*call) return false;
  const std::lock_guard<std::mutex> lock(logLock);
  const HeardStation *previous = nullptr;
  for(unsigned i = 0; i < heardCount; ++i)
  {
    const auto &row = heard[i];
    if(row.locatorUtc && row.locatorUtc < utc && utc - row.locatorUtc <= maxLocatorAge &&
       (!previous || row.locatorUtc > previous->locatorUtc) && !strcmp(call, row.call)) previous = &row;
  }
  if(!previous) return false;
  strlcpy(grid, previous->grid, sizeof(grid));
  age = utc - previous->locatorUtc;
  return true;
}

unsigned copyHeard(HeardStation *output, unsigned capacity)
{
  const std::lock_guard<std::mutex> lock(logLock);
  const unsigned count = std::min(capacity, heardCount);
  if(count) memcpy(output, heard, count * sizeof(*output));
  return count;
}

bool clearHeard()
{
  if(receiverBusy() || !diskAvailable()) return false;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  const std::lock_guard<std::mutex> lock(logLock);
  if(LittleFS.exists(heardPath) && !LittleFS.remove(heardPath)) return false;
  heardCount = heardNext = 0;
  heardDirty = false;
  return true;
}

bool importHeard(const char *path)
{
  if(receiverBusy() || !diskAvailable()) return false;
  const std::lock_guard<std::mutex> lock(logLock);
  std::unique_ptr<HeardStation, decltype(&free)> candidate(
      static_cast<HeardStation *>(ps_malloc(HeardCapacity * sizeof(HeardStation))), free);
  unsigned count = 0;
  if(!candidate || !initHeard() || !readHeard(path, candidate.get(), count) || receiverBusy() ||
     !LittleFS.rename(path, heardPath)) return false;
  memcpy(heard, candidate.get(), count * sizeof(HeardStation));
  heardCount = count;
  heardNext = 0;
  heardDirty = false;
  return true;
}

bool flushHeard()
{
  if(receiverBusy() || !diskAvailable()) return false;
  const LogTransfer transfer;
  if(!transfer.held) return false;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  const std::lock_guard<std::mutex> lock(logLock);
  if(!initHeard()) return false;
  if(!heardDirty) return LittleFS.exists(heardPath);
  const size_t size = heardCount * sizeof(HeardStation);
  const auto total = LittleFS.totalBytes(), usedBytes = LittleFS.usedBytes();
  if(usedBytes >= total || total - usedBytes < 65536 + 4096 + size + sizeof(HeardHeader)) return false;
  const auto *bytes = reinterpret_cast<const uint8_t *>(heard);
  const HeardHeader header{HeardMagic, sizeof(HeardStation), heardCount, crc32(0, bytes, size)};
  auto file = LittleFS.open(heardTemporary, "w");
  if(!file) return false;
  const bool written = file.write(reinterpret_cast<const uint8_t *>(&header), sizeof(header)) == sizeof(header) &&
                       file.write(bytes, size) == size;
  file.close();
  if(!written || !LittleFS.rename(heardTemporary, heardPath))
  {
    LittleFS.remove(heardTemporary);
    return false;
  }
  heardDirty = false;
  return true;
}

void logInit()
{
  initHeard();
  Preferences settings;
  if(settings.begin("dx", true, STORAGE_PARTITION)) logFt8Enabled = settings.getBool("AutoFt8");
}

bool autoLog() { return logFt8Enabled.load(); }

bool setAutoLog(bool enable)
{
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Preferences settings;
  if(!settings.begin("dx", false, STORAGE_PARTITION) || !settings.putBool("AutoFt8", enable)) return false;
  logFt8Enabled = enable;
  return true;
}

bool clearLog()
{
  if(!diskAvailable()) return false;
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  const std::lock_guard<std::mutex> lock(logLock);
  if(LittleFS.exists(logPath) && !LittleFS.remove(logPath)) return false;
  used = head = dropped = 0;
  message = "Log cleared";
  return true;
}

void logReceived()
{
  if(receiverBusy() || etmActive() || !diskAvailable()) return;
  Row row{};
  row.time = clockAvailable() ? uint32_t(time(nullptr)) : 0;
  row.hz = currentFrequency;
  row.mode = currentMode;
  row.rssi = rssi;
  row.rsqSnr = snr;
  row.audio = row.dt = row.snr = NAN;
  row.path = {NAN, NAN};
  row.selected = selectedTransmitter(row.identity, sizeof(row.identity), row.path);
  if(!row.selected && currentMode == FM) strlcpy(row.identity, getLiveRdsName(), sizeof(row.identity));
  if(!row.identity[0] && currentMode == FM && getStableRdsPiCode())
    snprintf(row.identity, sizeof(row.identity), "PI %04X", getStableRdsPiCode());
  const std::lock_guard<std::mutex> lock(logLock);
  enqueue(row);
}

void logDecoded(uint8_t mode, uint32_t utc, uint32_t hz, float audio, float snrDb, float dt,
            const char *call, const char *grid, const char *report, Location origin)
{
  if(!autoLog() || !diskAvailable() || !*call) return;
  struct Recent { uint32_t at, hz; uint8_t mode; char call[12], grid[9], report[8]; };
  static Recent recent[16];
  static unsigned next = 0;
  const auto when = millis();
  for(const auto &item : recent)
    if(item.mode == mode && when - item.at < 120000 && std::abs(int64_t(item.hz) - hz) < 20 &&
       !strcmp(item.call, call) && !strcmp(item.grid, grid) && !strcmp(item.report, report)) return;
  auto &item = recent[next++ % ITEM_COUNT(recent)];
  item.at = when;
  item.hz = hz;
  item.mode = mode;
  strlcpy(item.call, call, sizeof(item.call));
  strlcpy(item.grid, grid, sizeof(item.grid));
  strlcpy(item.report, report, sizeof(item.report));
  Row row{};
  row.decoded = true;
  row.mode = mode;
  row.time = utc;
  row.hz = hz;
  row.audio = audio;
  row.snr = snrDb;
  row.dt = dt;
  Location point;
  if(*grid) locator(grid, point);
  row.path = direction(origin, point);
  strlcpy(row.identity, call, sizeof(row.identity));
  strlcpy(row.grid, grid, sizeof(row.grid));
  strlcpy(row.report, report, sizeof(row.report));
  const std::lock_guard<std::mutex> lock(logLock);
  enqueue(row);
}

bool logTick()
{
  static uint32_t last;
  static uint32_t lastHistory;
  if(millis() - last < 2500 || receiverBusy() || etmActive() || !diskAvailable()) return false;
  last = millis();
  if(last - lastHistory >= 60000 || !lastHistory)
  {
    lastHistory = last;
    flushHeard();
  }
  const std::lock_guard<std::mutex> lock(logLock);
  if(!used) return false;
  const LogTransfer transfer;
  if(!transfer.held) return false;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  const auto total = LittleFS.totalBytes(), allocated = LittleFS.usedBytes();
  if(allocated >= total || total - allocated < 65536)
  {
    message = "LittleFS log reserve reached";
    return true;
  }
  auto file = LittleFS.open(logPath, "a");
  if(!file || file.size() + 270 > Limit)
  {
    message = "Log full or unavailable";
    return true;
  }
  if(!file.size() && file.print(Columns) != sizeof(Columns) - 1)
  {
    message = "Log write failed";
    return true;
  }
  for(unsigned n = 0; n < 4 && used && file.size() + 270 <= Limit; ++n)
  {
    if(!writeRow(file, queue[head])) { message = "Log write failed"; return true; }
    head = (head + 1) % Capacity;
    --used;
  }
  file.close();
  message = used ? "Writing RX queue" : "RX saved";
  return true;
}

void drawLog(int x, int y, int width)
{
  const std::lock_guard<std::mutex> lock(logLock);
  spr.fillRoundRect(x, y, width, 110, 4, TH.menu_bg);
  spr.drawRoundRect(x, y, width, 110, 4, TH.menu_border);
  spr.setTextDatum(MC_DATUM);
  const int cx = x + width / 2;
  spr.setTextColor(TH.menu_hdr);
  spr.drawString("RX DX log", cx, y + 11, FONT_SMALL);
  spr.setTextColor(TH.menu_item);
  spr.drawString(autoLog() ? "Digital auto log on" : "Digital auto log off", cx, y + 29, FONT_DEFAULT);
  char text[38];
  snprintf(text, sizeof(text), "Queued %u  dropped %u", used, dropped);
  spr.drawString(text, cx, y + 43, FONT_DEFAULT);
  spr.drawString(message, cx, y + 56, FONT_DEFAULT);
  spr.drawString("CSV and settings on DX web", cx, y + 74, FONT_DEFAULT);
  spr.drawString("Hold: log heard station", cx, y + 99, FONT_DEFAULT);
}
} // namespace dx
