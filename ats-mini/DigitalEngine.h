#pragma once

#include <stdint.h>
#include <cstdlib>
#include <memory>

namespace digital {

enum class Mode : uint8_t { Spectrum, Ft8, Ft4, Ft2, Cw, Rtty, RttyDwd, Navtex, Psk31, Sstv, Wefax, Back };
inline constexpr bool isFt(Mode mode) {
  return mode == Mode::Ft8 || mode == Mode::Ft4 || mode == Mode::Ft2;
}
inline constexpr bool isImage(Mode mode) { return mode == Mode::Sstv || mode == Mode::Wefax; }
enum class State : uint8_t { Idle, Starting, Receiving, WaitingUtc, WaitingSlot, Gap, Busy, Error };
struct Config {
  Mode mode = Mode::Spectrum;
  uint16_t cwTone = 0;
  uint8_t cwWpm = 0;
  uint16_t pskTone = 1000;
  uint16_t mark = 2125;
  uint16_t shift = 170;
  uint16_t navtexMark = 1585;
  char navtexStation = '\0';
  char navtexSubject = '\0';
  bool navtexReverse = false;
  uint8_t baud = 0;
  uint8_t afc = 30;
  unsigned faxLpm = 120;
  int8_t faxSlant = 0; // Tenths of a pixel per line.
  bool faxReverse = false;
  bool faxAutoPhase = true;
  uint8_t waterfallRate = 12;
  uint8_t waterfallRange = 90;
  bool reverse = false;
};

constexpr int SpectrumBins = 128;
constexpr int SpectrumRows = 22;
constexpr int HistoryRows = 20;
constexpr float SpectrumBinHz = 12000.0f / 512;

struct Result {
  int64_t utcUs;
  float hz;
  float dt;
  float snrDb;
  float metric;
  char text[96];
};

struct Snapshot {
  uint8_t waterfall[SpectrumRows][SpectrumBins];
  Result history[HistoryRows];
  uint32_t gaps;
  uint32_t skipped;
  uint32_t maxDecodeUs;
  uint32_t adcStackFree;
  uint32_t decoderStackFree;
  int64_t spectrumSampleUs;
  int64_t spectrumUtcUs;
  float rmsDbfs;
  uint16_t rail;
  uint8_t head;
  uint8_t count;
  uint8_t waterfallRange;
  bool spectrumValid;
  State state;
  Mode mode;
};

constexpr unsigned ImagePreviewWidth = 160;

struct ImageInfo {
  uint32_t serial;
  unsigned vis, rows, limit;
  bool interrupted, complete;
};

struct ReceivedImage {
  std::unique_ptr<uint16_t, decltype(&std::free)> color{nullptr, &std::free};
  std::unique_ptr<uint8_t, decltype(&std::free)> gray{nullptr, &std::free};
  unsigned width = 0, height = 0;
};

ImageInfo imageInfo(Mode mode);
bool imagePreviewRow(Mode mode, uint32_t serial, unsigned row, uint16_t *pixels);
std::shared_ptr<const ReceivedImage> completedImage(Mode mode);
void finishWefax();

bool start(const Config &config);
void stop();
bool running();
void poll(bool validUtc);
void invalidate();
void setRfBusy(bool busy);
void snapshot(Snapshot &output);

} // namespace digital
