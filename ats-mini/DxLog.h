#pragma once

#include "DxFormat.h"

namespace dx {
constexpr const char *logPath = "/dx-rx.csv";
void logInit();
bool autoLog();
bool setAutoLog(bool enable);
bool clearLog();
void logReceived();
void logFt8(uint32_t utc, uint32_t hz, float audio, float snr, float dt,
            const char *call, const char *grid, const char *report, Location origin);
bool logTick();
void drawLog(int x, int y, int width);
}
