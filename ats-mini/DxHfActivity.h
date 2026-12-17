#pragma once

#include "DxFormat.h"

namespace dx {
constexpr const char *HfBands[] = {"160m", "80m", "40m", "30m", "20m", "17m", "15m", "12m", "10m"};
constexpr unsigned HfBandCount = sizeof(HfBands) / sizeof(*HfBands);
struct HfActivitySummary {
  unsigned monitoredSeconds, decodes, calls;
  uint32_t last;
  float kilometres, snr;
};
void hfMonitorFt8(uint32_t dial, bool active, uint32_t utc);
void hfNoteFt8(uint32_t rf, uint32_t utc, const char *call, const char *grid, float snr, Location home);
HfActivitySummary hfActivity(unsigned band, uint32_t start, uint32_t now);
unsigned hfUndated(unsigned band);
bool hfActivityLimited();
}
