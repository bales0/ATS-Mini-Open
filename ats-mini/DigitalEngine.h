#pragma once

#include <stdint.h>
#include <array>
#include <cstdlib>
#include <memory>
#include <AtsOpenDsp.h>

class String;
namespace ats { enum class CwSync : uint8_t; }

namespace digital {

enum class Mode : uint8_t {
  Spectrum, Ft8, Ft4, Ft2, Cw, Rtty, RttyDwd, Navtex, Psk31, Psk63, Psk125, Psk250, Dtmf, Sstv, Wefax, Wspr, FeldHell,
  Packet1200, Js8, Jt9, Jt65A, Jt65B, Fst4, Fst4w, Mfsk16, Olivia, Domino11, Domino16, Mt63Short, Mt63Long, Jtty,
  Back
};
inline constexpr bool isFt(Mode mode) {
  return mode == Mode::Ft8 || mode == Mode::Ft4 || mode == Mode::Ft2;
}
inline constexpr bool isImage(Mode mode) { return mode == Mode::Sstv || mode == Mode::Wefax; }
inline constexpr bool isFramedFsk(Mode mode) {
  return mode == Mode::Js8 || mode == Mode::Jt9 || mode == Mode::Jt65A || mode == Mode::Jt65B ||
         mode == Mode::Fst4 || mode == Mode::Fst4w || mode == Mode::Jtty;
}
inline constexpr bool isKeyboardFsk(Mode mode) {
  return mode == Mode::Mfsk16 || mode == Mode::Olivia || mode == Mode::Domino11 || mode == Mode::Domino16;
}
inline constexpr bool isMt63(Mode mode) { return mode == Mode::Mt63Short || mode == Mode::Mt63Long; }
inline constexpr bool isTunedDecoder(Mode mode) {
  return (isFramedFsk(mode) && mode != Mode::Js8) || isKeyboardFsk(mode) || isMt63(mode);
}
inline constexpr bool isStreamingDecoder(Mode mode) {
  return isFramedFsk(mode) || isKeyboardFsk(mode) || isMt63(mode);
}
inline constexpr bool usesTimeSync(Mode mode) { return isFt(mode) || mode == Mode::Wspr; }
inline constexpr bool hasStationFields(Mode mode) {
  return isFt(mode) || mode == Mode::Wspr || isFramedFsk(mode) || mode == Mode::Packet1200;
}
enum class State : uint8_t { Idle, Starting, Receiving, WaitingUtc, Gap, Busy, Error };
enum class Signal : uint8_t { None, Tone, Carrier, Fsk, WsprSync, PacketSync, FramedSync, Data, Sync, Vis, Apt, Phasing, Video, HellTiming };
enum class TimeSync : uint8_t { Auto, Signal, Utc };
enum class Depth : uint8_t { Fast, Normal, Deep, AutoDeep };
struct Config {
  Mode mode = Mode::Spectrum;
  TimeSync timeSync = TimeSync::Auto;
  Depth depth = Depth::Normal;
  uint16_t cwTone = 0;
  uint8_t cwWpm = 0;
  bool cwRepair = false;
  uint16_t cwDeepTone = UINT16_MAX; // Inherit the normal tone until DEEP gets its own choice.
  uint16_t cwAcquireUpper = 2700;
  uint16_t cwFocusHz = 0;
  bool cwMulti = true;
  bool cwDeepMulti = false;
  bool cwDeepMultiple() const { return cwRepair && cwDeepMulti && !(cwDeepTone == UINT16_MAX ? cwTone : cwDeepTone); }
  bool cwMultiple() const { return cwRepair ? cwDeepMultiple() : cwMulti && !cwTone; }
  uint16_t pskTone = 1000;
  uint16_t hellTone = 1000;
  uint16_t framedTone = 1500;
  uint8_t js8Rate = 0;
  bool expandJs8 = true;
  bool keyboardReverse = false;
  uint16_t mark = 2125;
  uint16_t shift = 170;
  uint16_t dwdShift = 450;
  uint16_t navtexMark = 1585;
  char navtexStation = '\0';
  char navtexSubject = '\0';
  bool navtexReverse = false;
  uint8_t baud = 0;
  uint8_t afc = 30;
  unsigned faxLpm = 120;
  int8_t faxSlant = 0; // Tenths of a pixel per line.
  int16_t faxHorizontal = 0;
  bool faxReverse = false;
  bool faxAutoPhase = true;
  bool faxRepair = false;
  int16_t sstvMidFrameVis = -1;
  bool sstvAfc = true;
  bool sstvRepair = false;
  uint8_t waterfallRate = 12;
  uint8_t waterfallRange = 90;
  bool reverse = false;
};

constexpr int SpectrumBins = 128;
constexpr int SpectrumRows = 22;
constexpr int HistoryRows = 20;
constexpr unsigned CwChannels = 3;
constexpr float SpectrumBinHz = 12000.0f / 512;

struct Result {
  int64_t utcUs;
  float hz;
  float dt;
  float snrDb;
  float metric;
  char text[96];
  int64_t signalUs;
  float quality;
  float driftHz;
  uint32_t rfHz = 0;
  uint32_t sequence = 0;
  char sender[12]{};
  char grid[9]{};
  char report[8]{};
  Mode mode = Mode::Spectrum;
  uint8_t cwChannel = 0;
  uint32_t cwChannelGeneration = 0;
};

struct CwChannelStatus {
  float toneHz = 0, wpm = 0;
  ats::CwSync sync{};
  uint32_t generation = 0;
  float quality = 0;
  bool recovered = false;
  uint32_t recoveredChars = 0;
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
  uint32_t cwDeepCompleted, cwDeepExpired, cwDeepOverloaded, cwDeepSamples, cwDeepMerged;
  uint32_t cwAcquireAttempts, cwAcquireRejected, cwAcquireRecovered, cwAcquireExpired, cwAcquireLost, cwAcquireBytes;
  uint32_t cwAcquireSpectra, cwAcquireReusedSpectra, cwAcquireReusedFrames, cwAcquireCandidates, cwAcquireTracked;
  float cwAcquireTone, cwAcquireWpm;
  bool cwAcquireAvailable;
  uint32_t wsprExpiredStarts;
  uint32_t wsprWorkMaxUs;
  uint32_t packetFrames, packetBadFcs, packetMalformed;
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
  float cwToneHz, cwWpm, cwQuality;
  uint16_t cwFocusHz;
  bool cwFocusFailed;
  std::array<CwChannelStatus, CwChannels> cwChannels;
  uint16_t rail;
  uint8_t head;
  uint8_t count;
  uint8_t wsprSeconds;
  uint8_t waterfallRange;
  bool spectrumValid;
  bool deepAvailable;
  bool pcmHistoryAvailable;
  bool wsprSearching;
  State state;
  Signal signal;
  Mode mode;
  ats::CwSync cwSync;
};

constexpr unsigned ImagePreviewWidth = 160;
constexpr unsigned HellWidth = 304;

struct ImageInfo {
  uint32_t serial;
  unsigned vis, rows, limit;
  bool interrupted, complete;
  bool partial;
  unsigned missing;
  unsigned repaired;
  bool cropped;
  unsigned uncertain = 0;
  int afcHz = 0;
  bool deepActive = false;
  bool grayscale = false;
  ats::WefaxStatus fax{};
  unsigned previewSourceWidth = 0;
};

struct ReceivedImage {
  std::unique_ptr<uint16_t, decltype(&std::free)> color{nullptr, &std::free};
  std::unique_ptr<uint8_t, decltype(&std::free)> gray{nullptr, &std::free};
  unsigned width = 0, height = 0;
  unsigned repaired = 0;
  bool cropped = false;
  bool partial = false;
};

ImageInfo imageInfo(Mode mode);
bool imagePreviewRow(Mode mode, uint32_t serial, unsigned row, uint16_t *pixels);
std::shared_ptr<const ReceivedImage> exportImage(Mode mode, bool &busy);
unsigned hellPreview(uint8_t *columns, unsigned capacity);
std::shared_ptr<const ReceivedImage> exportHell(bool &busy);
String exportPackets();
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
#ifdef ATS_LOCAL_FM_LAB
bool idle();
#endif
void poll(bool validUtc);
void invalidate();
void setRfBusy(bool busy);
void setDial(uint32_t hz, int sideband);
void setCwUpper(uint16_t hz);
bool setCwFocus(uint16_t hz);
bool digitalMonitoring();
void snapshot(Snapshot &output);
unsigned stationResultsSince(uint32_t &sequence, Result *results, unsigned capacity);

} // namespace digital
