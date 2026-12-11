#pragma once

#include <stdint.h>
#include <cstdlib>
#include <memory>

namespace digital {

enum class Mode : uint8_t { Spectrum, Ft8, Ft4, Ft2, Cw, Rtty, RttyDwd, Navtex, Psk31, Psk63, Psk125, Dtmf, Sstv, Wefax, Back };
inline constexpr bool isFt(Mode mode) {
  return mode == Mode::Ft8 || mode == Mode::Ft4 || mode == Mode::Ft2;
}
inline constexpr bool isImage(Mode mode) { return mode == Mode::Sstv || mode == Mode::Wefax; }
enum class State : uint8_t { Idle, Starting, Receiving, WaitingUtc, Gap, Busy, Error };
enum class Signal : uint8_t { None, Tone, Carrier, Fsk, Data, Sync, Vis, Phasing, Video };
enum class TimeSync : uint8_t { Auto, Signal, Utc };
enum class Depth : uint8_t { Fast, Normal, Deep, AutoDeep };
struct Config {
  Mode mode = Mode::Spectrum;
  TimeSync timeSync = TimeSync::Auto;
  Depth depth = Depth::Normal;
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
  int16_t sstvMidFrameVis = -1;
  bool sstvAfc = true;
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
  int64_t signalUs;
};

struct Snapshot {
  uint8_t waterfall[SpectrumRows][SpectrumBins];
  Result history[HistoryRows];
  uint32_t adcDiscontinuities;
  uint32_t rfDiscontinuities;
  uint32_t decoderDrops;
  uint32_t decoderOverlapLosses;
  uint32_t decoderQueueHighWater;
  uint32_t maxCaptureUs;
  uint32_t captureDeadlineMisses;
  uint32_t adcRateIntervals;
  uint32_t cpuMhz;
  uint32_t deepAttempts;
  uint32_t deepDecoded;
  uint32_t deepSkipped;
  uint32_t deepMaxUs;
  uint32_t deepWaitMaxUs;
  uint32_t pcmRefined;
  uint32_t pcmUnavailable;
  uint32_t pcmGaps;
  uint32_t pcmOverwritten;
  uint32_t pcmCancelled;
  uint32_t pcmInconclusive;
  uint32_t pcmMaxUs;
  float adcRateHz;
  float adcRateSpreadHz;
  uint32_t maxDecodeUs;
  uint32_t adcStackFree;
  uint32_t decoderStackFree;
  int64_t spectrumSampleUs;
  int64_t spectrumUtcUs;
  int64_t signalUntilUs;
  uint64_t spectrumSampleIndex;
  uint32_t spectrumGeneration;
  float rmsDbfs;
  uint16_t rail;
  uint8_t head;
  uint8_t count;
  uint8_t waterfallRange;
  bool spectrumValid;
  bool deepAvailable;
  bool pcmHistoryAvailable;
  State state;
  Signal signal;
  Mode mode;
};

constexpr unsigned ImagePreviewWidth = 160;

struct ImageInfo {
  uint32_t serial;
  unsigned vis, rows, limit;
  bool interrupted, complete;
  bool partial;
  unsigned missing;
};

struct ReceivedImage {
  std::unique_ptr<uint16_t, decltype(&std::free)> color{nullptr, &std::free};
  std::unique_ptr<uint8_t, decltype(&std::free)> gray{nullptr, &std::free};
  unsigned width = 0, height = 0;
  bool partial = false;
};

ImageInfo imageInfo(Mode mode);
bool imagePreviewRow(Mode mode, uint32_t serial, unsigned row, uint16_t *pixels);
std::shared_ptr<const ReceivedImage> exportImage(Mode mode);
void finishWefax();

constexpr unsigned RecordingRate = 12000;
constexpr unsigned MaxRecordingSeconds = 15;
struct Recording {
  std::unique_ptr<int16_t, decltype(&std::free)> pcm{nullptr, &std::free};
  uint32_t id = 0, frequencyHz = 0;
  uint32_t generation = 0;
  uint8_t receiverMode = 0;
  size_t capacity = 0, samples = 0;
  int64_t firstSampleUs = 0, firstUtcUs = 0, lastSampleUs = 0;
  uint64_t firstSampleIndex = 0;
  uint64_t power = 0;
  unsigned peak = 0;
  bool interrupted = false;
};

enum class RecordStart { Started, Busy, Inactive, NoMemory, InvalidDuration };
RecordStart startRecording(unsigned seconds, uint32_t frequencyHz, uint8_t receiverMode);
std::shared_ptr<const Recording> lastRecording();

bool start(const Config &config);
void stop();
bool running();
void poll(bool validUtc);
void invalidate();
void setRfBusy(bool busy);
void snapshot(Snapshot &output);

} // namespace digital
