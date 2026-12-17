#include "DxLog.h"
#include "Common.h"
#include "Digital.h"
#include "DxStations.h"
#include "InternetRadio.h"
#include "Menu.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <atomic>
#include <ctime>
#include <mutex>

namespace dx {
namespace {
constexpr unsigned Limit = 192 * 1024;
constexpr unsigned Capacity = 48;
constexpr char Columns[] = "utc_epoch_s,mode,rf_hz,identity,source,rssi,snr,snr_db,dt_s,audio_hz,locator,km,azimuth,report\r\n";

struct Row {
  uint32_t time, hz;
  float audio, snr, dt;
  Direction path;
  uint8_t mode, rssi, rsqSnr;
  bool ft8, selected;
  char identity[32], grid[5], report[8];
};
Row *queue = nullptr;
unsigned used = 0, head = 0, dropped = 0;
const char *message = "";
std::atomic<bool> logFt8Enabled{false};
std::mutex logLock;

bool busy()
{
#ifdef ATS_UNIVERSAL
  if(internetRadio::busy()) return true;
#endif
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return true;
#endif
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return true;
#endif
  return etmActive();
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
  if(!row.ft8)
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
    utc, row.ft8 ? "FT8" : bandModeDesc[row.mode], rf, id,
    row.ft8 ? "decoded_rx" : row.selected ? "user_heard_selected_db" : "user_heard_rx",
    rssiText, snrText, db, timing, audio,
    row.grid, km, azimuth, row.report);
  return count > 0 && size_t(count) < sizeof(line) && file.write(reinterpret_cast<const uint8_t *>(line), count) == size_t(count);
}
} // namespace

void logInit()
{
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
  if(busy() || !diskAvailable()) return;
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

void logFt8(uint32_t utc, uint32_t hz, float audio, float snrDb, float dt,
            const char *call, const char *grid, const char *report, Location origin)
{
  if(!autoLog() || !diskAvailable() || !*call) return;
  struct Recent { uint32_t at, hz; char call[12], grid[5], report[8]; };
  static Recent recent[16];
  static unsigned next = 0;
  const auto when = millis();
  for(const auto &item : recent)
    if(when - item.at < 120000 && std::abs(int64_t(item.hz) - hz) < 20 &&
       !strcmp(item.call, call) && !strcmp(item.grid, grid) && !strcmp(item.report, report)) return;
  auto &item = recent[next++ % ITEM_COUNT(recent)];
  item.at = when;
  item.hz = hz;
  strlcpy(item.call, call, sizeof(item.call));
  strlcpy(item.grid, grid, sizeof(item.grid));
  strlcpy(item.report, report, sizeof(item.report));
  Row row{};
  row.ft8 = true;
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
  if(millis() - last < 2500 || busy() || !diskAvailable()) return false;
  last = millis();
  const std::lock_guard<std::mutex> lock(logLock);
  if(!used) return false;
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
  spr.drawString(autoLog() ? "FT8 auto log on" : "FT8 auto log off", cx, y + 29, FONT_DEFAULT);
  char text[38];
  snprintf(text, sizeof(text), "Queued %u  dropped %u", used, dropped);
  spr.drawString(text, cx, y + 43, FONT_DEFAULT);
  spr.drawString(message, cx, y + 56, FONT_DEFAULT);
  spr.drawString("CSV and settings on DX web", cx, y + 74, FONT_DEFAULT);
  spr.drawString("Hold: log heard station", cx, y + 99, FONT_DEFAULT);
}
} // namespace dx
