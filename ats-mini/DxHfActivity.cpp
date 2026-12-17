#include "DxHfActivity.h"
#include <Arduino.h>
#include <algorithm>

namespace dx {
namespace {
int bandOf(uint32_t hz)
{
  constexpr uint32_t edges[HfBandCount][2] = {
    {1800000,2000000}, {3500000,4000000}, {7000000,7300000}, {10100000,10150000},
    {14000000,14350000}, {18068000,18168000}, {21000000,21450000}, {24890000,24990000},
    {28000000,29700000}
  };
  for(unsigned i = 0; i < HfBandCount; ++i)
    if(hz >= edges[i][0] && hz <= edges[i][1]) return i;
  return -1;
}

constexpr unsigned EventCount = 768, RunCount = 256;
struct Event { uint32_t utc, hash, hz; float snr, km; uint8_t band; };
struct Run { uint32_t start, end; uint8_t band; };
struct Journal {
  Event events[EventCount];
  Run runs[RunCount];
  unsigned eventHead{}, runHead{}, eventCount{}, runCount{};
  uint32_t undated[HfBandCount]{};
  uint32_t seen[2048]{};
  bool limited{};
};
Journal *journal;
Journal *store()
{
  if(!journal) journal = static_cast<Journal *>(ps_calloc(1, sizeof(Journal)));
  return journal;
}

uint32_t hashCall(const char *text)
{
  uint32_t hash = 2166136261u;
  while(*text) hash = (hash ^ uint8_t(*text++)) * 16777619u;
  return hash;
}
}

void hfMonitorFt8(uint32_t dial, bool active, uint32_t utc)
{
  static uint32_t previous;
  static uint32_t lastValid;
  static int previousBand = -1;
  const int band = active && utc ? bandOf(dial) : -1;
  if(band == previousBand && utc == previous) return;
  const auto from = previous;
  const int oldBand = previousBand;
  previous = utc;
  previousBand = band;
  if(journal && utc && lastValid && utc < lastValid)
  {
    journal->eventCount = journal->eventHead = journal->runCount = journal->runHead = 0;
    journal->limited = true;
  }
  if(utc) lastValid = utc;
  if(band < 0 || oldBand != band || utc != from + 1) return;
  auto *data = store();
  if(!data) return;
  auto &last = data->runs[(data->runHead + RunCount - 1) % RunCount];
  if(data->runCount && last.band == band && last.end == from)
  {
    last.end = utc;
    return;
  }
  data->runs[data->runHead] = {from, utc, uint8_t(band)};
  data->runHead = (data->runHead + 1) % RunCount;
  if(data->runCount < RunCount) ++data->runCount;
  else data->limited = true;
}

void hfNoteFt8(uint32_t rf, uint32_t utc, const char *call, const char *grid, float snr, Location home)
{
  const int band = bandOf(rf);
  if(band < 0) return;
  auto *data = store();
  if(!data) return;
  if(!utc) { ++data->undated[band]; return; }
  const uint32_t id = *call ? hashCall(call) : 0;
  for(unsigned i = 0; id && i < std::min(data->eventCount, 32u); ++i)
  {
    const auto &entry = data->events[(data->eventHead + EventCount - 1 - i) % EventCount];
    if(entry.utc == utc && entry.hash == id && std::abs(int64_t(entry.hz) - rf) <= 6) return;
  }
  Location remote;
  const float km = *grid && locator(grid, remote) ? direction(home, remote).kilometres : NAN;
  data->events[data->eventHead] = {utc, id, rf, snr, km, uint8_t(band)};
  data->eventHead = (data->eventHead + 1) % EventCount;
  if(data->eventCount < EventCount) ++data->eventCount;
  else data->limited = true;
}

HfActivitySummary hfActivity(unsigned band, uint32_t start, uint32_t now)
{
  HfActivitySummary result{0, 0, 0, 0, NAN, NAN};
  if(!journal || !now) return result;
  for(unsigned i = 0; i < journal->runCount; ++i)
  {
    const auto &run = journal->runs[i];
    if(run.band != band || run.end <= start || run.start >= now) continue;
    result.monitoredSeconds += std::min(run.end, now) - std::max(run.start, start);
  }
  auto &seen = journal->seen;
  memset(seen, 0, sizeof(seen));
  for(unsigned i = 0; i < journal->eventCount; ++i)
  {
    const auto &event = journal->events[i];
    if(event.band != band || event.utc < start || event.utc > now) continue;
    ++result.decodes;
    result.last = std::max(result.last, event.utc);
    result.kilometres = std::fmax(result.kilometres, event.km);
    result.snr = std::fmax(result.snr, event.snr);
    if(!event.hash) continue;
    unsigned slot = event.hash % 2048;
    while(seen[slot] && seen[slot] != event.hash) slot = (slot + 1) % 2048;
    if(!seen[slot]) { seen[slot] = event.hash; ++result.calls; }
  }
  return result;
}

unsigned hfUndated(unsigned band) { return journal && band < HfBandCount ? journal->undated[band] : 0; }
bool hfActivityLimited() { return journal && journal->limited; }
} // namespace dx
