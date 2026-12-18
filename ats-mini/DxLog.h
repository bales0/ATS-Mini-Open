#pragma once

#include "DxFormat.h"
#include "DigitalEngine.h"
#include "../dsp/ft8/station_fields.h"

namespace dx {
constexpr const char *heardPath = "/dx-heard.bin";
constexpr unsigned HeardCapacity = 128;
struct HeardStation {
  uint32_t firstUtc, lastUtc, locatorUtc, hz, count, bands;
  int16_t bestSnr;
  uint8_t mode, reserved;
  char call[12], grid[9], padding[3];
};
constexpr int16_t UnknownSnr = INT16_MIN;
constexpr uint32_t HeardMagic = 0x31485844; // DXH1
struct HeardHeader { uint32_t magic, recordSize, count, checksum; };
static_assert(sizeof(HeardStation) == 52 && sizeof(HeardHeader) == 16);

inline bool validHeardHeader(const HeardHeader &header, std::size_t fileSize)
{
  return header.magic == HeardMagic && header.recordSize == sizeof(HeardStation) &&
         header.count <= HeardCapacity && fileSize == sizeof(header) + header.count * sizeof(HeardStation);
}

inline bool validHeardRows(const HeardHeader &header, const HeardStation *rows)
{
  if(header.count > HeardCapacity || crc32(0, reinterpret_cast<const uint8_t *>(rows),
                                             header.count * sizeof(*rows)) != header.checksum) return false;
  for(unsigned i = 0; i < header.count; ++i)
  {
    const auto &row = rows[i];
    Location point;
    if(!std::memchr(row.call, 0, sizeof(row.call)) || !ats::stationCall(row.call) ||
       !std::memchr(row.grid, 0, sizeof(row.grid)) ||
       (row.grid[0] ? !locator(row.grid, point) : row.locatorUtc != 0) ||
       !row.count || !digital::hasStationFields(digital::Mode(row.mode)) ||
       row.reserved || row.padding[0] || row.padding[1] || row.padding[2] ||
       row.firstUtc > row.lastUtc || row.locatorUtc > row.lastUtc ||
       (row.bestSnr != UnknownSnr && (row.bestSnr < -1000 || row.bestSnr > 1000))) return false;
    for(unsigned j = 0; j < i; ++j)
      if(row.mode == rows[j].mode && !std::strcmp(row.call, rows[j].call)) return false;
  }
  return true;
}

bool heardLocator(const char *call, uint32_t utc, char (&grid)[9], uint32_t &age);
unsigned copyHeard(HeardStation *output, unsigned capacity);
void noteHeard(uint8_t mode, uint32_t utc, uint32_t hz, float snr, const char *call, const char *grid);
bool clearHeard();
bool importHeard(const char *path);
bool flushHeard();
const char *heardMode(uint8_t mode);
const char *heardBand(unsigned band);
int heardBandOf(uint32_t hz);
constexpr const char *logPath = "/dx-rx.csv";
void logInit();
bool autoLog();
bool setAutoLog(bool enable);
bool clearLog();
void logReceived();
void logDecoded(uint8_t mode, uint32_t utc, uint32_t hz, float audio, float snr, float dt,
            const char *call, const char *grid, const char *report, Location origin);
bool logTick();
void drawLog(int x, int y, int width);
}
