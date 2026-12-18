#include "DxHfActivity.h"
#include "Common.h"
#include "Digital.h"
#include "DxDatabaseUpdate.h"
#include "InternetRadio.h"
#include "Storage.h"

#include <LittleFS.h>
#include <algorithm>
#include <ctime>

namespace dx {
int hfBandOf(uint32_t hz)
{
  constexpr uint32_t edges[HfBandCount][2] = {
    {1800000,2000000}, {3500000,4000000}, {7000000,7300000}, {10100000,10150000},
    {14000000,14350000}, {18068000,18168000}, {21000000,21450000}, {24890000,24990000},
    {28000000,29700000}, {5250000,5450000}, {50000000,54000000}
  };
  for(unsigned i = 0; i < HfBandCount; ++i)
    if(hz >= edges[i][0] && hz <= edges[i][1]) return i;
  return -1;
}

namespace {
constexpr char path[] = "/hf-activity.bin";
constexpr char temporary[] = "/hf-activity.tmp";
constexpr uint32_t magic = 0x31414648;
constexpr uint32_t saveInterval = 30 * 60 * 1000;
struct ActivityHeader { uint32_t format, count, size, crc, lostBefore; };
struct Journal {
  HfBucket buckets[HfBucketCount];
  uint32_t undated[HfModeCount][HfBandCount];
  uint32_t lostBefore;
  unsigned count;
  bool dirty;
};
Journal *journal;

Journal *store()
{
  if(!journal) journal = static_cast<Journal *>(ps_calloc(1, sizeof(Journal)));
  return journal;
}

HfBucket *bucket(uint8_t mode, unsigned band, uint32_t utc)
{
  auto *data = store();
  if(!data) return nullptr;
  const auto before = data->lostBefore;
  auto *entry = hfBucketFor(data->buckets, data->count, data->lostBefore, mode, band, utc);
  if(before != data->lostBefore) data->dirty = true;
  return entry;
}

uint32_t hashCall(const char *text)
{
  uint32_t hash = 2166136261u;
  while(*text) hash = (hash ^ uint8_t(*text++)) * 16777619u;
  return hash ^ (hash >> 16);
}

uint32_t checksum(ActivityHeader header, const uint8_t *bytes)
{
  header.crc = 0;
  return crc32(crc32(0, reinterpret_cast<const uint8_t *>(&header), sizeof(header)),
               bytes, header.count * sizeof(HfBucket));
}
}

void hfActivityInit()
{
  if(!diskAvailable() || !LittleFS.exists(path)) return;
  auto *data = store();
  if(!data) return;
  auto file = LittleFS.open(path, "r");
  ActivityHeader header{};
  if(!file || file.read(reinterpret_cast<uint8_t *>(&header), sizeof(header)) != sizeof(header) ||
     header.format != magic || header.size != sizeof(HfBucket) || header.count > HfBucketCount ||
     file.size() != sizeof(header) + header.count * header.size) return;
  const size_t size = header.count * header.size;
  auto *bytes = reinterpret_cast<uint8_t *>(data->buckets);
  if(file.read(bytes, size) != size || checksum(header, bytes) != header.crc) return;
  for(unsigned i = 0; i < header.count; ++i)
  {
    const auto &entry = data->buckets[i];
    if(entry.band >= HfBandCount || entry.mode >= HfModeCount || entry.reserved ||
       entry.start % HfBucketSeconds || entry.listenedMs > HfBucketSeconds * 1000 ||
       (entry.last && (entry.last < entry.start || entry.last - entry.start >= HfBucketSeconds))) return;
    for(unsigned j = 0; j < i; ++j)
      if(data->buckets[j].start == entry.start && data->buckets[j].band == entry.band &&
         data->buckets[j].mode == entry.mode) return;
  }
  data->count = header.count;
  data->lostBefore = header.lostBefore;
}

void hfMonitor(uint32_t dial, int mode, uint32_t utc)
{
  static uint32_t previousMs, previousUtc;
  static int previousBand = -1, previousMode = -1;
  static uint32_t cursor;
  static uint32_t cursorStart;
  const uint32_t now = millis(), elapsed = now - previousMs;
  const int band = mode >= 0 && mode < int(HfModeCount) ? hfBandOf(dial) : -1;
  if(band >= 0 && band == previousBand && mode == previousMode && utc && previousUtc &&
     elapsed <= 2000 && utc >= previousUtc && utc - previousUtc <= 2 &&
     std::abs(int64_t(utc) * 1000 - int64_t(previousUtc) * 1000 - elapsed) < 1500)
  {
    uint32_t left = elapsed;
    while(left)
    {
      const auto delta = std::min(left, HfBucketSeconds * 1000 - cursor);
      if(auto *entry = bucket(mode, band, cursorStart))
      {
        entry->listenedMs = std::min<uint32_t>(HfBucketSeconds * 1000, entry->listenedMs + delta);
        journal->dirty = true;
      }
      cursor += delta;
      if(cursor == HfBucketSeconds * 1000)
      {
        cursor = 0;
        cursorStart += HfBucketSeconds;
      }
      left -= delta;
    }
    cursorStart = utc / HfBucketSeconds * HfBucketSeconds;
    if(cursor / 1000 != utc % HfBucketSeconds) cursor = (utc % HfBucketSeconds) * 1000 + cursor % 1000;
  }
  else
  {
    if(journal && utc && previousUtc && (utc < previousUtc || utc - previousUtc > elapsed / 1000 + 2))
    {
      journal->lostBefore = std::max(journal->lostBefore, std::max(utc, previousUtc));
      journal->dirty = true;
    }
    cursor = (utc % HfBucketSeconds) * 1000;
    cursorStart = utc / HfBucketSeconds * HfBucketSeconds;
  }
  previousMs = now;
  previousUtc = utc;
  previousMode = mode;
  previousBand = band;
}

void hfLost(uint32_t utc)
{
  if(utc && store())
  {
    journal->lostBefore = std::max(journal->lostBefore, utc);
    journal->dirty = true;
  }
}

void hfNote(uint8_t mode, uint32_t rf, uint32_t utc, const char *call, const char *grid, float snr, Location home)
{
  const int band = hfBandOf(rf);
  if(band < 0 || mode >= HfModeCount) return;
  if(!utc)
  {
    if(auto *data = store())
      if(data->undated[mode][band] != UINT32_MAX) ++data->undated[mode][band];
    return;
  }
  struct Recent { uint32_t utc, hash, hz; uint8_t mode; };
  static Recent recent[24];
  static unsigned next;
  const uint32_t hash = *call ? hashCall(call) : 0;
  for(const auto &prior : recent)
    if(hash && prior.hash == hash && prior.mode == mode && prior.utc == utc &&
       std::abs(int64_t(prior.hz) - rf) <= 6) return;
  auto *entry = bucket(mode, band, utc);
  if(!entry) return;
  recent[next++ % ITEM_COUNT(recent)] = {utc, hash, rf, mode};
  if(entry->decodes < UINT32_MAX) ++entry->decodes;
  entry->last = std::max(entry->last, utc);
  if(*call) entry->calls |= UINT64_C(1) << (hash % 64);
  Location remote;
  if(locator(grid, remote)) entry->kilometres = std::fmax(entry->kilometres, direction(home, remote).kilometres);
  if(std::isfinite(snr)) entry->snr = std::fmax(entry->snr, snr);
  journal->dirty = true;
}

HfActivitySummary hfActivity(unsigned band, uint32_t start, uint32_t now, unsigned mode)
{
  HfActivitySummary result{0, 0, 0, 0, NAN, NAN, false, false};
  if(!journal || !now) return result;
  result.partial = journal->lostBefore > start;
  uint64_t mask = 0;
  uint32_t listened = 0;
  for(unsigned i = 0; i < journal->count; ++i)
  {
    const auto &entry = journal->buckets[i];
    if(entry.band != band || entry.mode != mode || entry.start > now || entry.start + HfBucketSeconds <= start) continue;
    if(entry.start < start) { result.partial = true; continue; }
    listened += entry.listenedMs;
    result.decodes += std::min(UINT32_MAX - result.decodes, entry.decodes);
    result.last = std::max(result.last, entry.last);
    result.kilometres = std::fmax(result.kilometres, entry.kilometres);
    result.snr = std::fmax(result.snr, entry.snr);
    mask |= entry.calls;
  }
  result.monitoredSeconds = listened / 1000;
  result.calls = estimateHfCalls(mask);
  result.saturated = mask == UINT64_MAX;
  return result;
}

unsigned hfUndated(unsigned band, unsigned mode)
{
  return journal && band < HfBandCount && mode < HfModeCount ? journal->undated[mode][band] : 0;
}

void hfActivityTick()
{
  static uint32_t last;
  if(!journal || !journal->dirty || !diskAvailable() || etmActive() || millis() - last < saveInterval) return;
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return;
#endif
#ifdef ATS_UNIVERSAL
  if(internetRadio::busy()) return;
#endif
  if(!takeDatabaseTransfer()) return;
  last = millis();
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) { releaseDatabaseTransfer(); return; }
#endif
  const auto total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
  const size_t size = journal->count * sizeof(HfBucket);
  if(used < total && total - used > 65536 + 4096 + size)
  {
    auto file = LittleFS.open(temporary, "w");
    if(file)
    {
      const auto *bytes = reinterpret_cast<const uint8_t *>(journal->buckets);
      ActivityHeader header{magic, journal->count, sizeof(HfBucket), 0, journal->lostBefore};
      header.crc = checksum(header, bytes);
      const bool written = file.write(reinterpret_cast<const uint8_t *>(&header), sizeof(header)) == sizeof(header) &&
                           file.write(bytes, size) == size;
      file.close();
      if(written && LittleFS.rename(temporary, path)) journal->dirty = false;
      else LittleFS.remove(temporary);
    }
  }
  releaseDatabaseTransfer();
}
}
