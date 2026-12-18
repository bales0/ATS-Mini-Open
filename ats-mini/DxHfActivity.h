#pragma once

#include "DxFormat.h"
#include <algorithm>

namespace dx {
constexpr const char *HfBands[] = {"160m", "80m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "60m", "6m"};
constexpr const char *HfModes[] = {"FT8", "FT4", "FT2", "WSPR", "JS8"};
constexpr unsigned HfBandCount = sizeof(HfBands) / sizeof(*HfBands);
constexpr unsigned HfModeCount = sizeof(HfModes) / sizeof(*HfModes);
constexpr unsigned HfBucketSeconds = 300;
constexpr unsigned HfBucketCount = 768;
struct HfBucket {
  uint64_t calls;
  uint32_t start, last, listenedMs, decodes;
  float kilometres, snr;
  uint8_t band, mode;
  uint16_t reserved;
};
inline HfBucket *hfBucketFor(HfBucket *buckets, unsigned &count, uint32_t &lostBefore,
                             uint8_t mode, uint8_t band, uint32_t utc)
{
  if(!utc || band >= HfBandCount || mode >= HfModeCount || count > HfBucketCount) return nullptr;
  const uint32_t start = utc / HfBucketSeconds * HfBucketSeconds;
  unsigned oldest = 0;
  for(unsigned i = 0; i < count; ++i)
  {
    auto &entry = buckets[i];
    if(entry.start == start && entry.mode == mode && entry.band == band) return &entry;
    if(entry.start < buckets[oldest].start) oldest = i;
  }
  if(count == HfBucketCount)
  {
    const uint32_t end = std::min(start, buckets[oldest].start) + HfBucketSeconds;
    lostBefore = std::max(lostBefore, end);
    if(start < buckets[oldest].start) return nullptr;
  }
  else oldest = count++;
  buckets[oldest] = {0, start, 0, 0, 0, NAN, NAN, band, mode, 0};
  return &buckets[oldest];
}

inline bool watchUtcAllowed(unsigned from, unsigned until, uint32_t utc)
{
  if(from == until) return true;
  if(!utc) return false;
  const unsigned minute = utc / 60 % 1440;
  return from < until ? minute >= from && minute < until : minute >= from || minute < until;
}

inline uint32_t watchDurationMs(unsigned decoder, uint32_t dwell, uint64_t utcMs)
{
  const uint32_t period = decoder == 1 ? 15000 : decoder == 2 ? 7500 : 120000;
  const uint32_t guard = 1500u + period - uint32_t((utcMs + 1500) % period);
  const uint32_t frames = std::max<uint32_t>(1, (dwell + period - 1) / period);
  return guard + frames * period + (decoder == 3 ? 8000 : 3000);
}
inline unsigned estimateHfCalls(uint64_t mask)
{
  unsigned used = 0;
  for(; mask; mask &= mask - 1) ++used;
  return used == 64 ? 266 : std::lround(-64. * std::log1p(-double(used) / 64.));
}
int hfBandOf(uint32_t hz);
struct HfActivitySummary {
  unsigned monitoredSeconds, decodes, calls;
  uint32_t last;
  float kilometres, snr;
  bool partial, saturated;
};
void hfMonitor(uint32_t dial, int mode, uint32_t utc);
void hfLost(uint32_t utc);
void hfNote(uint8_t mode, uint32_t rf, uint32_t utc, const char *call, const char *grid, float snr, Location home);
HfActivitySummary hfActivity(unsigned band, uint32_t start, uint32_t now, unsigned mode = 0);
unsigned hfUndated(unsigned band, unsigned mode = 0);
void hfActivityInit();
void hfActivityTick();
}
