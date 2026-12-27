#include "InternetRadio.h"
#include "RadioCatalog.h"
#include "DxConditions.h"

#ifdef ATS_UNIVERSAL

#include "Common.h"
#include "Digital.h"
#include "DigitalEngine.h"
#include "LocalFmOutput.h"
#include "../dsp/local_fm/model/fm_channels.h"
#include "Menu.h"
#include "Patches.h"
#include "Storage.h"
#include "Utils.h"
#include <esp_stream.h>
#include <radio_text.h>
#include <station_playlist.h>
#include <stream_decoder.h>

#include <WiFi.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>

namespace internetRadio {
namespace {

using namespace ats::localfm;

enum class State { Idle, Connecting, Buffering, Decoding, Reconnecting, Done, Canceled, NoUrl, NoWifi, NoClock,
                   NoMemory, Busy, Network, Certificate, Tls, HttpStatus, Unsupported, Format, Ended,
                   HlsInit, HlsEncrypted, HlsFormat, HlsRange, HlsDiscontinuity, HlsLimit, HlsCodec,
                   HlsDrm, HlsSegment, Timeout, BadPlaylist, DecodeError,
                   LabChannel, LabOccupied, LabNoFreeChannel, LabTuneFailed, LabOutput, LabDrop, LabPlaying, LabFinished,
                   LabTunerError, LabFlashBusy, PresetLookup, PresetNoUpdate };

struct Job {
  explicit Job(PreEmphasis emphasis) : decoder(ring.data(), ring.size(), 2048, emphasis) {}

  std::array<std::int16_t, 8192> ring;
  std::array<std::int16_t, 256> pcm;
  std::array<std::uint8_t, 3072> bytes;
  StreamDecoder decoder;
};

std::mutex stationMutex;
StreamUrl activeUrl{};
bool activePublicOnly = false;
char activeLogoUuid[37]{};
bool activeHistoryPending = false;
char activeSelectedName[65]{};
PreEmphasis activeEmphasis = PreEmphasis::Us50;
std::uint32_t activeTargetSamples;
constexpr const char* oldStationKeys[] = {"station1", "station2", "station3"};
static_assert(sizeof(Station{}.url) == StreamUrl{}.size());
std::atomic<unsigned> revision{0};
std::array<char, 97> stationName{};
std::array<char, 129> streamTitle{};
std::atomic<bool> running{false};
EspStreamStop canceled;
std::atomic<State> state{State::Idle};
std::atomic<std::uint32_t> delivered{0};
std::atomic<unsigned> kbps{0};
std::atomic<unsigned> peakFrames{0};
std::atomic<unsigned> reconnects{0};
constexpr unsigned unknownBufferMs = 0xffffffffu;
std::atomic<unsigned> minimumQueued{unknownBufferMs}, maxNetworkRead{0}, starvation{0}, dmaUnderruns{0};
std::atomic<int> responseCode{0};
std::mutex timingMutex;
EspStream::Diagnostics transportTiming;
int transportStatus = 0;
std::atomic<State> retryReason{State::Idle};
std::atomic<unsigned> decoderUs{0}, outputUs{0}, workerStack{0}, stopAt{0}, workerStopMs{0}, restoreMs{0};
#ifdef ATS_LOCAL_FM_LAB
FmOutput fmOutput;
std::atomic<bool> radioOwned{false};
std::atomic<int> labFlash{0};
std::atomic<State> labFailure{State::Idle};
std::atomic<bool> labStarted{false};
std::atomic<std::uint32_t> labFrequency{0};
std::uint32_t labCcirFrequency = defaultChannel(false);
std::uint32_t labOirtFrequency = defaultChannel(true);
bool labUseOirt;
unsigned deviationKhz = 25;
struct LabReceiver {
  int band;
  uint8_t mode;
  uint32_t hz;
  uint16_t coarse;
  int bfo;
  bool avcHold, squelch, forced, temporary;
} previous;
bool labRestoreNeeded, modeChanged;
std::atomic<bool> restoreFailed{false};
LabTuning tuning{};
SI4735_fixed::FmStatusReply lastTune{}, lastRsq{};
std::uint32_t labReportFrequency;
std::uint32_t labReportReadback;
std::array<char, 224> labReportLine;
std::size_t labReportLength = 0, labReportOffset = 0;
enum class LabCheck { Tune, Settle, WaitOutput, Allowed };
LabCheck labCheck = LabCheck::Tune;
std::uint32_t labTunedAt = 0, labLastQualityAt = 0;
LabAudioStatus labAudio{};
bool transitionMute = false, labTone = false;
bool recoverPlayback = false;
bool autoChannel, playbackScreenVisible;
FmChannelOrder searchOrder;
unsigned searchIndex;

FmChannelOrder playbackOrder()
{
  switch(fmReception.load())
  {
    case FmReception::Ccir: return FmChannelOrder::OirtFirst;
    case FmReception::Oirt: return FmChannelOrder::CcirFirst;
    default: return FmChannelOrder::Spectrum;
  }
}

#ifdef ATS_LOCAL_FM_DIAG
struct ReceiverTrace {
  struct Sample {
    const char* stage = nullptr;
    uint32_t us = 0;
    SI4735_fixed::FmStatusReply tune{}, rsq{};
    uint8_t audio = 0, volume = 0;
  };
  unsigned id = 0, count = 0, preferenceWrites = 0;
  uint32_t requested = 0, previous = 0;
  uint8_t mode = 0;
  int bfo = 0;
  bool restoreError = false;
  int64_t started = 0;
  bool tone = false, oirt = false;
  std::array<Sample, 8> samples{};
} labTrace;
ReceiverTrace savedLabTrace;
State savedLabState;
FmOutput::Result savedTxResult;

void sampleReceiver(const char* stage)
{
  if(labTrace.count >= labTrace.samples.size()) return;
  auto& value = labTrace.samples[labTrace.count++];
  value.stage = stage;
  value.us = esp_timer_get_time() - labTrace.started;
  value.tune = lastTune;
  value.rsq = lastRsq;
  value.volume = volume;
  value.audio = (muteOn(MUTE_MAIN) ? 1 : 0) | (muteOn(MUTE_SQUELCH) ? 2 : 0) |
                (muteOn(MUTE_FORCE) ? 4 : 0) | (muteOn(MUTE_TEMP) ? 8 : 0) |
                (digitalRead(PIN_AMP_EN) ? 16 : 0) |
                (AUDIO_MUTE >= 0 && digitalRead(AUDIO_MUTE) ? 32 : 0);
}

void printLabTrace()
{
  const auto& labTrace = savedLabTrace;
  Serial.printf("LFM_DIAG id=%u build=%s %s flash=%" PRIu32 " psram=%" PRIu32 " cpu_mhz=%" PRIu32
                " requested_hz=%" PRIu32 " previous_hz=%" PRIu32 " oirt=%u tone=%u state=%u tx_result=%u prefs_writes=%u\n",
                labTrace.id, __DATE__, __TIME__, ESP.getFlashChipSize(), ESP.getPsramSize(),
                getCpuFrequencyMhz(), labTrace.requested, labTrace.previous,
                labTrace.oirt, labTrace.tone, static_cast<unsigned>(savedLabState), static_cast<unsigned>(savedTxResult),
                labTrace.preferenceWrites);
  const auto reply = [](unsigned id, const char* stage, const char* type, uint32_t us,
                       const SI4735_fixed::FmStatusReply& value) {
    const auto* b = value.bytes;
    Serial.printf("LFM_DIAG id=%u stage=%s us=%" PRIu32 " %s valid_io=%u err=%u bytes=%u raw=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                  id, stage, us, type, value.valid(), value.error, value.count, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
  };
  for(unsigned i = 0; i < labTrace.count; ++i)
  {
    const auto& value = labTrace.samples[i];
    reply(labTrace.id, value.stage, "tune", value.us, value.tune);
    reply(labTrace.id, value.stage, "rsq", value.us, value.rsq);
    Serial.printf("LFM_DIAG id=%u stage=%s volume=%u audio_flags=%02x\n",
                  labTrace.id, value.stage, value.volume, value.audio);
  }
  Serial.printf("LFM_DIAG id=%u previous_mode=%u bfo_hz=%d restore_error=%u\n",
                labTrace.id, labTrace.mode, labTrace.bfo, labTrace.restoreError);
  FmOutput::printDiagnostics(labTrace.id);
}
#endif

bool readLabSignal()
{
  lastRsq = rx.readLabSignalStatus();
  if(!lastRsq.valid()) {
    labFailure = State::LabTunerError;
    return false;
  }
  return true;
}

bool labChannelQuiet() { return readLabSignal() && rx.getCurrentRSSI() <= 12 && rx.getCurrentSNR() <= 3; }

uint16_t labReadFrequency(uint8_t mode)
{
  lastTune = rx.readLabTuneStatus(mode == FM);
  const auto coarse = lastTune.valid() ? lastTune.frequency() : 0;
  tuning.confirmed = coarse && mode == FM ? uint32_t(coarse) * 10000 : 0;
  tuning.measuredAt = millis();
  return coarse;
}

struct OutputSession {
  bool opened = false;
  bool failureCounted = false;
  unsigned refills = 0;
  void countFailure() {
    if(failureCounted || !fmOutput.done()) return;
    failureCounted = true;
    if(fmOutput.result() == FmOutput::Result::Starved) ++starvation;
    if(fmOutput.result() == FmOutput::Result::Underrun) ++dmaUnderruns;
  }
  ~OutputSession() { if(opened) { countFailure(); fmOutput.release(); } }
};

State outputResult()
{
  switch(fmOutput.result())
  {
    case FmOutput::Result::Stopped: return State::Canceled;
    case FmOutput::Result::Finished: return State::LabFinished;
    case FmOutput::Result::Starved:
    case FmOutput::Result::Underrun: return State::LabDrop;
    default: return State::LabOutput;
  }
}

bool openOutput(OutputSession& output)
{
  if(canceled.requested()) return false;
  output.opened = fmOutput.start(labFrequency, !labTone, deviationKhz * 1000);
  output.failureCounted = false;
  labStarted = output.opened;
  return output.opened;
}

bool ensureOutput(OutputSession& output)
{
  if(!fmOutput.done()) return true;
  output.countFailure();
  if(!recoverPlayback || canceled.requested() || fmOutput.result() != FmOutput::Result::Starved) return false;
  if(fmOutput.played() >= 30 * PcmTransport::outputRate) output.refills = 0;
  if(output.refills >= 2) return false;
  ++output.refills;
  state = State::Buffering;
  fmOutput.release();
  output.opened = false;
  return openOutput(output);
}

bool feedOutput(OutputSession& output, const std::int16_t* samples, std::size_t count)
{
  std::size_t written = 0;
  while(written < count && !canceled.requested())
  {
    if(!ensureOutput(output)) return false;
    written += fmOutput.push(samples + written, count - written);
  }
  if(fmOutput.result() == FmOutput::Result::Playing) state = State::LabPlaying;
  return !canceled.requested();
}

State drainOutput()
{
  fmOutput.finish();
  while(!fmOutput.done() && !canceled.requested())
  {
    if(fmOutput.result() == FmOutput::Result::Playing) state = State::LabPlaying;
    vTaskDelay(1);
  }
  return canceled.requested() ? State::Canceled : outputResult();
}

State playTone()
{
  // One period of a 1 kHz tone sampled at 48 kHz, at 10% of PCM full scale.
  constexpr std::array<std::int16_t, 48> tone{
    0, 428, 848, 1254, 1638, 1995, 2317, 2600, 2838, 3028, 3165, 3249,
    3277, 3249, 3165, 3028, 2838, 2600, 2317, 1995, 1638, 1254, 848, 428,
    0, -428, -848, -1254, -1638, -1995, -2317, -2600, -2838, -3028, -3165, -3249,
    -3277, -3249, -3165, -3028, -2838, -2600, -2317, -1995, -1639, -1254, -848, -428
  };
  constexpr unsigned durationMs = 3000, fadeMs = 20;
  OutputSession output;
  if(!openOutput(output)) return State::LabOutput;
  state = State::Buffering;
  std::array<std::int16_t, tone.size()> pcm;
  for(unsigned ms = 0; ms < durationMs; ++ms)
  {
    const unsigned gain = std::min({fadeMs, ms, durationMs - 1 - ms});
    for(unsigned i = 0; i < tone.size(); ++i)
      pcm[i] = static_cast<std::int16_t>(static_cast<int>(tone[i]) * static_cast<int>(gain) / static_cast<int>(fadeMs));
    if(!feedOutput(output, pcm.data(), pcm.size())) return outputResult();
  }
  return drainOutput();
}
#endif

void publishTransport(const EspStream &source)
{
  const auto current = source.diagnostics();
  const std::lock_guard<std::mutex> lock(timingMutex);
  transportTiming.dnsUs = std::max(transportTiming.dnsUs, current.dnsUs);
  transportTiming.connectUs = std::max(transportTiming.connectUs, current.connectUs);
  transportTiming.headersUs = std::max(transportTiming.headersUs, current.headersUs);
  transportTiming.phase = current.phase;
  transportTiming.kind = current.phase == EspStream::Phase::Stream ? source.content() : current.kind;
  transportStatus = source.status();
}

State streamError(EspStream::Error error, const EspStream &source, unsigned &retryAfter)
{
  if(error == EspStream::Error::Canceled) return State::Canceled;
  if(error == EspStream::Error::OutOfMemory) return State::NoMemory;
  if(error == EspStream::Error::Certificate) return State::Certificate;
  if(error == EspStream::Error::Tls) return State::Tls;
  if(error == EspStream::Error::Content) return State::Unsupported;
  if(error == EspStream::Error::HlsInit) return State::HlsInit;
  if(error == EspStream::Error::HlsEncrypted) return State::HlsEncrypted;
  if(error == EspStream::Error::HlsFormat) return State::HlsFormat;
  if(error == EspStream::Error::HlsRange) return State::HlsRange;
  if(error == EspStream::Error::HlsDiscontinuity) return State::HlsDiscontinuity;
  if(error == EspStream::Error::HlsLimit) return State::HlsLimit;
  if(error == EspStream::Error::HlsCodec) return State::HlsCodec;
  if(error == EspStream::Error::HlsDrm) return State::HlsDrm;
  if(error == EspStream::Error::HlsSegment) return State::HlsSegment;
  if(error == EspStream::Error::Timeout) return State::Timeout;
  if(error == EspStream::Error::Playlist) return State::BadPlaylist;
  if(error == EspStream::Error::InvalidUrl || error == EspStream::Error::Headers) return State::Format;
  if(error == EspStream::Error::Status)
  {
    responseCode = source.status();
    retryAfter = source.headers().retryAfter;
    return State::HttpStatus;
  }
  return State::Network;
}

State run(Job& job, const StreamUrl& url, std::uint32_t targetSamples, unsigned &retryAfter)
{
  EspStream source(canceled, activePublicOnly, static_cast<HlsQuality>(hlsQuality()));
  const auto error = source.open(url.data());
  publishTransport(source);
  if(error != EspStream::Error::None) return streamError(error, source, retryAfter);

  {
    std::lock_guard<std::mutex> lock(stationMutex);
    stationName = source.headers().station;
  }
  const auto icyInterval = source.headers().interval;
  if(!job.decoder.start(icyInterval, source.content(), source.frameConfig())) return State::NoMemory;
  state = State::Buffering;
#ifdef ATS_LOCAL_FM_LAB
  OutputSession output;
  if(labFrequency && !openOutput(output)) return State::LabOutput;
#endif
  std::size_t offset = 0, size = 0;
  bool decoderBoundary = false;
  auto deadline = esp_timer_get_time() + source.idleTimeoutUs();
  unsigned steps = 0;
  while(!canceled.requested())
  {
#ifdef ATS_LOCAL_FM_LAB
    if(output.opened && fmOutput.result() == FmOutput::Result::Playing)
      minimumQueued = std::min(minimumQueued.load(), fmOutput.bufferMs());
#endif
    if(WiFi.status() != WL_CONNECTED) return State::NoWifi;
    if(esp_timer_get_time() >= deadline) return State::Timeout;
#ifdef ATS_LOCAL_FM_LAB
    if(output.opened && !ensureOutput(output)) return outputResult();
#endif
    using Step = StreamDecoder::Step;
    const auto decodeStarted = esp_timer_get_time();
    const auto step = job.decoder.step();
    decoderUs = std::max(decoderUs.load(), unsigned(esp_timer_get_time() - decodeStarted));
    if(step == Step::End)
    {
      if(decoderBoundary) {
        if(!job.decoder.start(0, source.content(), source.frameConfig())) return State::NoMemory;
        decoderBoundary = false;
        continue;
      }
#ifdef ATS_LOCAL_FM_LAB
      if(output.opened) return drainOutput();
#endif
      return delivered.load() ? State::Ended : State::Format;
    }
    if(step == Step::Invalid)
      return source.content() == StreamHeaders::Content::AacFrames ? State::HlsCodec : State::DecodeError;
    if(step == Step::Input)
    {
      if(offset == size)
      {
        offset = 0;
        // The SDK waits for the requested byte count. Bound each read during
        // playback so a low-bitrate stream cannot drain the entire PCM queue.
        auto request = job.bytes.size();
#ifdef ATS_LOCAL_FM_LAB
        if(source.content() == StreamHeaders::Content::Wave || source.content() == StreamHeaders::Content::L16)
          request = 1024;
        else if(output.opened && source.content() != StreamHeaders::Content::Flac &&
           source.content() != StreamHeaders::Content::FlacFrames &&
           source.content() != StreamHeaders::Content::Ts) request = 256;
#endif
        const auto readStart = esp_timer_get_time();
        source.setBufferedMs(bufferMs());
        const auto readResult = source.read(job.bytes.data(), request, size);
        maxNetworkRead = std::max(maxNetworkRead.load(), unsigned((esp_timer_get_time() - readStart) / 1000));
        switch(readResult)
        {
          case EspStream::Read::Waiting: vTaskDelay(1); continue;
          case EspStream::Read::Boundary:
            if(!job.decoder.finish()) return State::HlsDiscontinuity;
            decoderBoundary = true;
            continue;
          case EspStream::Read::End:
            if(!job.decoder.finish()) return State::Format;
            continue;
          case EspStream::Read::Failed:
            publishTransport(source);
            if(source.status() >= 400 && source.diagnostics().error == EspStream::Error::None)
              return streamError(EspStream::Error::Status, source, retryAfter);
            return streamError(source.diagnostics().error, source, retryAfter);
          case EspStream::Read::Canceled: return State::Canceled;
          case EspStream::Read::Data: break;
        }
      }
      const auto accepted = job.decoder.push(job.bytes.data() + offset, size - offset);
      if(!accepted) return State::DecodeError;
      offset += accepted;
      if(icyInterval)
      {
        const auto title = job.decoder.title();
        std::lock_guard<std::mutex> lock(stationMutex);
        std::copy(title.begin(), title.end(), streamTitle.begin());
        streamTitle[title.size()] = '\0';
      }
    }

    if(job.decoder.pcm().queued() >= job.pcm.size() || job.decoder.pcm().state() == PcmState::Draining)
    {
      auto count = job.decoder.read(job.pcm.data(), job.pcm.size());
      if(count)
      {
        const auto highWater = static_cast<unsigned>(job.decoder.pcm().stats().highWater);
        if(highWater > peakFrames.load()) peakFrames = highWater;
        kbps = job.decoder.bitrate();
        deadline = esp_timer_get_time() + source.idleTimeoutUs();
#ifdef ATS_LOCAL_FM_LAB
        if(output.opened) {
          const auto started = esp_timer_get_time();
          const bool fed = feedOutput(output, job.pcm.data(), count);
          outputUs = std::max(outputUs.load(), unsigned(esp_timer_get_time() - started));
          if(!fed) return outputResult();
          deadline = esp_timer_get_time() + source.idleTimeoutUs();
        }
        else
#endif
        {
          if(!delivered.load()) state = State::Decoding;
          if(delivered.fetch_add(count) + count >= targetSamples) return State::Done;
        }
      }
    }
    if(++steps % 8 == 0) vTaskDelay(1);
    if(steps % 256 == 0) {
      publishTransport(source);
      workerStack = uxTaskGetStackHighWaterMark(nullptr);
    }
  }
  return State::Canceled;
}

void worker(void*)
{
  StreamUrl url;
  PreEmphasis emphasis;
  std::uint32_t targetSamples;
  {
    std::lock_guard<std::mutex> lock(stationMutex);
    url = activeUrl;
    emphasis = activeEmphasis;
    targetSamples = activeTargetSamples;
  }
  State result = State::NoMemory;
#ifdef ATS_LOCAL_FM_LAB
  if(labTone) result = playTone();
  else
#endif
  if(auto* memory = heap_caps_malloc(sizeof(Job), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
  {
    auto* job = new(memory) Job(emphasis);
    unsigned retryAfter = 0;
    for(unsigned attempt = 0; attempt < 4; ++attempt)
    {
      if(attempt)
      {
        reconnects = attempt;
        state = State::Reconnecting;
        const auto waitUs = std::max(500000LL << (attempt - 1), 1000000LL * retryAfter);
        const auto resumeAt = esp_timer_get_time() + waitUs + esp_random() % 250000;
        while(!canceled.requested() && esp_timer_get_time() < resumeAt) vTaskDelay(pdMS_TO_TICKS(40));
        if(canceled.requested()) break;
        if(WiFi.status() != WL_CONNECTED) { result = State::Network; continue; }
        delivered = kbps = 0;
        {
          std::lock_guard<std::mutex> lock(stationMutex);
          stationName.front() = streamTitle.front() = '\0';
        }
        state = State::Connecting;
      }
      retryAfter = 0;
      responseCode = 0;
      result = run(*job, url, targetSamples, retryAfter);
      const auto code = responseCode.load();
      if(code == 429 && !retryAfter) retryAfter = 5;
      bool retry = result == State::Network || result == State::Tls || result == State::Timeout || result == State::NoWifi ||
                   (result == State::HttpStatus && (code == 429 || code >= 500) && retryAfter <= 30);
#ifdef ATS_LOCAL_FM_LAB
      if(labFrequency)
        retry = recoverPlayback && (retry || result == State::LabDrop);
#endif
      if(!retry) break;
      if(attempt < 3) retryReason = result;
    }
    job->~Job();
    heap_caps_free(memory);
  }
#ifdef ATS_LOCAL_FM_LAB
  if(const auto failure = labFailure.load(); failure != State::Idle) state = failure;
  else
#endif
    state = canceled.requested() ? State::Canceled : result;
  workerStack = uxTaskGetStackHighWaterMark(nullptr);
  if(const auto stopped = stopAt.load()) workerStopMs = millis() - stopped;
  running = false;
  radioCatalog::playbackEnded();
  vTaskDelete(nullptr);
}

void stationKey(unsigned slot, char (&key)[12])
{
  snprintf(key, sizeof(key), "preset%u", slot);
}

struct CatalogPreset { Station station; char uuid[37]; };

constexpr unsigned legacyStationCount = 16;

bool readLegacyPreset(Preferences& settings, unsigned slot, Station& station, char *uuid = nullptr,
                bool *publicOnly = nullptr)
{
  station = {};
  if(slot >= legacyStationCount) return false;
  char key[12];
  stationKey(slot, key);
  if(settings.getType(key) == PT_BLOB)
  {
    // An empty blob-backed preset shadows the legacy URL after deletion.
    if(settings.getBytesLength(key) == sizeof(CatalogPreset)) {
      CatalogPreset record{};
      if(settings.getBytes(key, &record, sizeof(record)) != sizeof(record) ||
         (record.uuid[0] && strnlen(record.uuid, sizeof(record.uuid)) != 36)) return false;
      station = record.station;
      if(uuid) memcpy(uuid, record.uuid, sizeof(record.uuid));
      if(publicOnly) *publicOnly = true;
    } else if(settings.getBytes(key, &station, sizeof(station)) != sizeof(station)) return false;
  }
  else if(slot < std::size(oldStationKeys) && settings.isKey(oldStationKeys[slot]))
  {
    settings.getString(oldStationKeys[slot], station.url, sizeof(station.url));
    snprintf(station.name, sizeof(station.name), "Station %u", slot + 1);
  }
  return memchr(station.name, 0, sizeof(station.name)) && memchr(station.url, 0, sizeof(station.url)) &&
         validStreamUrl(station.url);
}

struct PresetRecord {
  Station station;
  char uuid[37]{};
  uint8_t id = 0, group = 0, publicOnly = 0;
  char resolved[513]{};
};

struct PresetHeader {
  uint32_t version = 1, generation = 0, count = 0, crc = 0;
};

static_assert(sizeof(PresetRecord) == 1131 && sizeof(PresetHeader) == 16);
constexpr const char *presetPaths[] = {"/inet-presets-a.bin", "/inet-presets-b.bin"};
constexpr const char *presetTemporary = "/inet-presets.tmp";
std::mutex presetMutex;
StationList presetIndex;
uint32_t presetGeneration = 0;
int presetBank = -1;
bool presetsLoaded = false, presetsDamaged = false;

uint32_t presetHeaderCrc(const PresetHeader &header)
{
  return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(&header), offsetof(PresetHeader, crc));
}

bool inspectPresetFile(const char *path, PresetHeader &header, StationList &index)
{
  auto file = LittleFS.open(path, FILE_READ);
  if(!file || file.read(reinterpret_cast<uint8_t *>(&header), sizeof(header)) != sizeof(header) ||
     header.version != 1 || header.count > stationCount ||
     file.size() != sizeof(header) + header.count * sizeof(PresetRecord)) return false;
  uint32_t crc = presetHeaderCrc(header);
  bool seen[stationCount]{};
  for(unsigned i = 0; i < header.count; ++i) {
    PresetRecord record;
    auto *bytes = reinterpret_cast<uint8_t *>(&record);
    if(file.read(bytes, sizeof(record)) != sizeof(record) || record.id >= stationCount || seen[record.id] ||
       record.group > stationGroupCount || record.publicOnly > 1 || (!record.publicOnly && *record.uuid) ||
       (*record.uuid && strnlen(record.uuid, sizeof(record.uuid)) != 36) ||
       !record.station.name[0] || !memchr(record.station.name, 0, sizeof(record.station.name)) ||
       !memchr(record.station.url, 0, sizeof(record.station.url)) || !validStreamUrl(record.station.url) ||
       !memchr(record.resolved, 0, sizeof(record.resolved)) ||
       (*record.resolved && (!*record.uuid || !validStreamUrl(record.resolved))))
      return false;
    seen[record.id] = true;
    index.ids[i] = record.id;
    index.groups[i] = record.group;
    crc = esp_rom_crc32_le(crc, bytes, sizeof(record));
  }
  index.count = header.count;
  return crc == header.crc;
}

void loadPresets()
{
  if(presetsLoaded) return;
  presetIndex = {};
  if(diskAvailable()) {
    presetsLoaded = true;
    bool foundFile = false;
    for(unsigned bank = 0; bank < std::size(presetPaths); ++bank) {
      if(!LittleFS.exists(presetPaths[bank])) continue;
      foundFile = true;
      PresetHeader header;
      StationList index;
      if(inspectPresetFile(presetPaths[bank], header, index) &&
         (presetBank < 0 || static_cast<int32_t>(header.generation - presetGeneration) > 0)) {
        presetGeneration = header.generation;
        presetBank = bank;
        presetIndex = index;
      }
    }
    presetsDamaged = foundFile && presetBank < 0;
    if(presetBank >= 0) {
      revision = presetGeneration;
      return;
    }
  }
  Preferences settings;
  Station station;
  if(settings.begin("internetRadio", true, STORAGE_PARTITION)) {
    for(unsigned id = 0; id < legacyStationCount; ++id)
      if(readLegacyPreset(settings, id, station)) presetIndex.ids[presetIndex.count++] = id;
  }
}

bool readRecordAt(unsigned position, PresetRecord &record, File *bank = nullptr, Preferences *legacy = nullptr)
{
  if(position >= presetIndex.count) return false;
  const auto id = presetIndex.ids[position];
  if(presetBank >= 0) {
    File local;
    if(!bank) {
      local = LittleFS.open(presetPaths[presetBank], FILE_READ);
      bank = &local;
    }
    return *bank && bank->seek(sizeof(PresetHeader) + position * sizeof(record)) &&
           bank->read(reinterpret_cast<uint8_t *>(&record), sizeof(record)) == sizeof(record) && record.id == id;
  }
  Preferences local;
  if(!legacy) {
    if(!local.begin("internetRadio", true, STORAGE_PARTITION)) return false;
    legacy = &local;
  }
  record = {};
  record.id = id;
  bool publicOnly = false;
  const bool valid = readLegacyPreset(*legacy, id, record.station, record.uuid, &publicOnly);
  if(valid && !record.station.name[0]) snprintf(record.station.name, sizeof(record.station.name), "Station %u", id + 1);
  record.publicOnly = publicOnly;
  return valid;
}

unsigned presetPosition(unsigned id)
{
  return std::find(presetIndex.ids, presetIndex.ids + presetIndex.count, id) - presetIndex.ids;
}

bool readPreset(unsigned id, Station &station, char *uuid = nullptr, bool *publicOnly = nullptr, bool playback = false,
                unsigned *version = nullptr)
{
  const std::lock_guard<std::mutex> lock(presetMutex);
  loadPresets();
  PresetRecord record;
  if(!readRecordAt(presetPosition(id), record)) return false;
  station = record.station;
  if(playback && *record.resolved) strlcpy(station.url, record.resolved, sizeof(station.url));
  if(uuid) memcpy(uuid, record.uuid, sizeof(record.uuid));
  if(publicOnly) *publicOnly = record.publicOnly;
  if(version) *version = revision.load();
  return true;
}

bool commitPresets(const StationList &next, const PresetRecord *changes, unsigned changeCount)
{
  if(!diskAvailable() || presetsDamaged) return false;
  struct RemoveTemporary {
    ~RemoveTemporary() { if(LittleFS.exists(presetTemporary)) LittleFS.remove(presetTemporary); }
  } removeTemporary;
  auto tmp = LittleFS.open(presetTemporary, FILE_WRITE);
  PresetHeader header{1, presetGeneration + 1, next.count, 0};
  if(!tmp || tmp.write(reinterpret_cast<const uint8_t *>(&header), sizeof(header)) != sizeof(header))
    return false;
  auto bank = presetBank >= 0 ? LittleFS.open(presetPaths[presetBank], FILE_READ) : File{};
  Preferences legacy;
  if(presetBank < 0 && presetIndex.count && !legacy.begin("internetRadio", true, STORAGE_PARTITION))
    return false;
  uint32_t crc = presetHeaderCrc(header);
  for(unsigned i = 0; i < next.count; ++i) {
    const auto id = next.ids[i];
    PresetRecord record;
    const auto *changed = std::find_if(changes, changes + changeCount,
                                     [id](const PresetRecord &item) { return item.id == id; });
    if(changed != changes + changeCount) record = *changed;
    else if(!readRecordAt(presetPosition(id), record, &bank, &legacy)) return false;
    const auto *bytes = reinterpret_cast<const uint8_t *>(&record);
    if(tmp.write(bytes, sizeof(record)) != sizeof(record)) return false;
    crc = esp_rom_crc32_le(crc, bytes, sizeof(record));
  }
  header.crc = crc;
  if(!tmp.seek(0) || tmp.write(reinterpret_cast<const uint8_t *>(&header), sizeof(header)) != sizeof(header))
    return false;
  tmp.close();
  bank.close();
  StationList verified;
  PresetHeader written;
  if(!inspectPresetFile(presetTemporary, written, verified) || written.crc != header.crc ||
     written.generation != header.generation) return false;
  const int destination = presetBank == 0 ? 1 : 0;
  const auto *path = presetPaths[destination];
  if((LittleFS.exists(path) && !LittleFS.remove(path)) || !LittleFS.rename(presetTemporary, path)) return false;
  presetGeneration = header.generation;
  presetBank = destination;
  presetIndex = verified;
  revision = presetGeneration;
  return true;
}

enum class PresetEdit { Save, Remove, Rename, Arrange, Resolve };

Save changePreset(unsigned id, PresetEdit edit, const Station &station = {}, const char *uuid = nullptr,
                  unsigned group = 0, int move = 0, unsigned expected = UINT32_MAX)
{
  std::lock_guard<std::mutex> lock(presetMutex);
#ifdef ATS_LOCAL_FM_LAB
  FlashWriteGuard flash;
  if(!flash) return Save::Busy;
#endif
  if(running.load() || digitalRunning()) return Save::Busy;
  loadPresets();
  if(expected != UINT32_MAX && revision.load() != expected) return Save::Changed;
  auto next = presetIndex;
  auto position = presetPosition(id);
  PresetRecord record;
  if(id == stationCount && edit == PresetEdit::Save) {
    if(uuid) {
      auto bank = presetBank >= 0 ? LittleFS.open(presetPaths[presetBank], FILE_READ) : File{};
      Preferences legacy;
      if(presetBank < 0 && next.count && !legacy.begin("internetRadio", true, STORAGE_PARTITION))
        return Save::StorageError;
      for(unsigned i = 0; i < next.count; ++i) {
        PresetRecord existing;
        if(!readRecordAt(i, existing, &bank, &legacy)) return Save::StorageError;
        if((*uuid && !strcasecmp(existing.uuid, uuid)) || !strcmp(existing.station.url, station.url))
          return Save::Ok;
      }
    }
    if(next.count == stationCount) return Save::Full;
    bool occupied[stationCount]{};
    for(unsigned i = 0; i < next.count; ++i) occupied[next.ids[i]] = true;
    id = std::find(std::begin(occupied), std::end(occupied), false) - std::begin(occupied);
    position = next.count++;
    next.ids[position] = id;
    record.id = id;
  } else if(!readRecordAt(position, record)) return Save::Invalid;

  if(edit == PresetEdit::Save) {
    if(uuid || strcmp(record.station.url, station.url)) {
      record.publicOnly = uuid != nullptr;
      strlcpy(record.uuid, uuid ? uuid : "", sizeof(record.uuid));
      record.resolved[0] = 0;
    }
    record.station = station;
  } else if(edit == PresetEdit::Remove) {
    std::move(next.ids + position + 1, next.ids + next.count, next.ids + position);
    --next.count;
  } else if(edit == PresetEdit::Rename) {
    strlcpy(record.station.name, station.name, sizeof(record.station.name));
  } else if(edit == PresetEdit::Resolve) {
    if(!uuid || strcasecmp(record.uuid, uuid) || !validStreamUrl(station.url)) return Save::Invalid;
    strlcpy(record.resolved, station.url, sizeof(record.resolved));
  } else {
    record.group = group;
    if(move < 0 && position != 0) std::swap(next.ids[position - 1], next.ids[position]);
    if(move > 0 && position + 1 < next.count) std::swap(next.ids[position + 1], next.ids[position]);
  }
  return commitPresets(next, &record, 1) ? Save::Ok : Save::StorageError;
}

} // namespace

bool readStation(unsigned slot, Station& station)
{
  return readPreset(slot, station);
}

unsigned snapshotStations(Station (&stations)[stationCount])
{
  std::lock_guard<std::mutex> lock(presetMutex);
  loadPresets();
  auto bank = presetBank >= 0 ? LittleFS.open(presetPaths[presetBank], FILE_READ) : File{};
  Preferences legacy;
  if(presetBank < 0 && presetIndex.count && !legacy.begin("internetRadio", true, STORAGE_PARTITION))
    return stationCount + 1;
  for(unsigned i = 0; i < presetIndex.count; ++i) {
    PresetRecord record;
    if(!readRecordAt(i, record, &bank, &legacy)) return stationCount + 1;
    stations[i] = record.station;
  }
  return presetIndex.count;
}

StationList stationList()
{
  std::lock_guard<std::mutex> lock(presetMutex);
  loadPresets();
  auto index = presetIndex;
  index.revision = revision.load();
  return index;
}

unsigned stationRevision() { return revision.load(); }

Save saveStation(unsigned slot, std::string_view name, std::string_view url, unsigned expected)
{
  Station station;
  if(slot > stationCount || name.empty() || name.size() >= sizeof(station.name) || !validStreamUrl(url) ||
     std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
    return Save::Invalid;
  std::copy(name.begin(), name.end(), station.name);
  std::copy(url.begin(), url.end(), station.url);
  return changePreset(slot, PresetEdit::Save, station, nullptr, 0, 0, expected);
}

Save renameStation(unsigned slot, std::string_view name, unsigned expected)
{
  Station station;
  if(slot >= stationCount || name.empty() || name.size() >= sizeof(station.name) ||
     std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
    return Save::Invalid;
  std::copy(name.begin(), name.end(), station.name);
  return changePreset(slot, PresetEdit::Rename, station, nullptr, 0, 0, expected);
}

Save arrangeStation(unsigned slot, unsigned group, int move, unsigned expected)
{
  return slot < stationCount && group <= stationGroupCount ?
         changePreset(slot, PresetEdit::Arrange, {}, nullptr, group, move, expected) : Save::Invalid;
}

Save deleteStation(unsigned slot, unsigned expected)
{
  return slot < stationCount ?
         changePreset(slot, PresetEdit::Remove, {}, nullptr, 0, 0, expected) : Save::Invalid;
}

Save saveCatalogStation(const Station &station, const char *uuid)
{
  return strlen(uuid) == 36 && validStreamUrl(station.url) && station.name[0] ?
         changePreset(stationCount, PresetEdit::Save, station, uuid) : Save::Invalid;
}

Save savePlaylistStations(const PlaylistStation *stations, unsigned count)
{
  if(!count || count > stationCount) return Save::Invalid;
  std::lock_guard<std::mutex> lock(presetMutex);
#ifdef ATS_LOCAL_FM_LAB
  FlashWriteGuard flash;
  if(!flash) return Save::Busy;
#endif
  if(running.load() || digitalRunning()) return Save::Busy;
  loadPresets();
  auto next = presetIndex;
  auto *memory = heap_caps_malloc(count * sizeof(PresetRecord), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if(!memory) return Save::StorageError;
  const std::unique_ptr<PresetRecord, decltype(&heap_caps_free)> records(static_cast<PresetRecord *>(memory), heap_caps_free);
  bool duplicate[stationCount]{}, occupied[stationCount]{};
  auto bank = presetBank >= 0 ? LittleFS.open(presetPaths[presetBank], FILE_READ) : File{};
  Preferences legacy;
  if(presetBank < 0 && next.count && !legacy.begin("internetRadio", true, STORAGE_PARTITION)) return Save::StorageError;
  for(unsigned i = 0; i < next.count; ++i) {
    PresetRecord current;
    if(!readRecordAt(i, current, &bank, &legacy)) return Save::StorageError;
    occupied[current.id] = true;
    for(unsigned j = 0; j < count; ++j)
      if(!strcmp(stations[j].url.data(), current.station.url)) duplicate[j] = true;
  }
  bank.close();
  legacy.end();
  unsigned used = 0, id = 0;
  for(unsigned i = 0; i < count; ++i) {
    if(duplicate[i]) continue;
    if(next.count == stationCount) return Save::Full;
    while(occupied[id]) ++id;
    auto *record = new (records.get() + used++) PresetRecord;
    record->id = id;
    record->publicOnly = true;
    strlcpy(record->station.name, stations[i].name, sizeof(record->station.name));
    strlcpy(record->station.url, stations[i].url.data(), sizeof(record->station.url));
    next.ids[next.count++] = id++;
  }
  return !used || commitPresets(next, records.get(), used) ? Save::Ok : Save::StorageError;
}

namespace {
#ifdef ATS_LOCAL_FM_LAB
std::atomic<unsigned> autoRefreshSlot{stationCount};
std::atomic<unsigned> autoRefreshRevision{0};
std::atomic<bool> cancelRefresh{false};
#endif
}

static void startSession(unsigned slot, unsigned seconds, uint32_t playbackHz, bool tone,
                         bool recover = false, bool automatic = false, const Station *catalog = nullptr,
                         const char *catalogUuid = nullptr)
{
  std::lock_guard<std::mutex> lock(stationMutex);
  if(running.load()) return;
#ifdef ATS_LOCAL_FM_LAB
  if(ownsRadio()) return;
  autoRefreshSlot = stationCount;
  labAudio = {};
  labFrequency = 0;
  labStarted = false;
#endif
  delivered = kbps = 0;
  peakFrames = reconnects = 0;
  retryReason = State::Idle;
  decoderUs = outputUs = workerStack = stopAt = workerStopMs = restoreMs = 0;
  {
    const std::lock_guard<std::mutex> timingLock(timingMutex);
    transportTiming = {};
    transportStatus = 0;
  }
  minimumQueued = unknownBufferMs;
  maxNetworkRead = starvation = dmaUnderruns = 0;
  responseCode = 0;
  stationName.front() = streamTitle.front() = '\0';
  if(!catalog && slot >= stationCount) return;
  activeUrl.front() = '\0';
  activePublicOnly = false;
  activeLogoUuid[0] = 0;
  activeHistoryPending = false;
  activeSelectedName[0] = 0;
  radioCatalog::clearLogo();
  char uuid[37]{};
  unsigned presetVersion = 0;
  Station station;
  if(!tone) {
    if(catalog) {
      station = *catalog;
      strlcpy(uuid, catalogUuid, sizeof(uuid));
      activePublicOnly = true;
    } else if(!readPreset(slot, station, uuid, &activePublicOnly, true, &presetVersion))
    { state = State::NoUrl; return; }
    std::copy_n(station.url, activeUrl.size(), activeUrl.begin());
    strlcpy(activeSelectedName, station.name, sizeof(activeSelectedName));
    if(WiFi.status() != WL_CONNECTED) { state = State::NoWifi; return; }
  }
  if(digitalRunning()) { state = State::Busy; return; }
  if(dx::conditionsBusy() || etmActive()) { state = State::Busy; return; }
  if(std::string_view(activeUrl.data()).substr(0, 8) == "https://" && !clockGetDate(nullptr, nullptr, nullptr, nullptr))
  { state = State::NoClock; return; }
#ifdef ATS_LOCAL_FM_LAB
  labFailure = State::Idle;
  labTone = tone;
  recoverPlayback = recover;
  labCheck = LabCheck::Tune;
  if(playbackHz)
  {
    if(!digital::idle()) { state = State::Busy; return; }
    if(!fmOutput.backlightReady()) { state = State::LabOutput; return; }
    if(!FmOutput::supports(playbackHz)) { state = State::LabChannel; return; }
    if(!takeLabFlash(true)) { state = State::LabFlashBusy; return; }
    uint8_t patch;
    bool patchBusy;
    patchesSnapshot(patch, patchBusy);
    if(patchBusy) {
      releaseLabFlash(true);
      state = State::LabFlashBusy;
      return;
    }
    labFrequency = playbackHz;
    autoChannel = automatic;
    searchOrder = playbackOrder();
    searchIndex = 0;
    tuning = {playbackHz, 0, 0, tone};
    lastRsq = {};
    const auto coarse = labReadFrequency(currentMode);
    if(!coarse || coarse != getReceiverFrequency(currentFrequency)) {
#ifdef ATS_LOCAL_FM_DIAG
      sampleReceiver("snapshot_failed");
#endif
      releaseLabFlash(true);
      state = coarse ? State::LabTuneFailed : State::LabTunerError;
      return;
    }
    previous = {bandIdx, currentMode, currentFrequency, coarse, getCurrentBFO(), ssbAvcHold, muteOn(MUTE_SQUELCH),
                muteRequested(MUTE_FORCE), muteRequested(MUTE_TEMP)};
#ifdef ATS_LOCAL_FM_DIAG
    labTrace.bfo = previous.bfo;
    sampleReceiver("start");
#endif
    labRestoreNeeded = restoreFailed = modeChanged = false;
    radioOwned = true;
    transitionMute = true;
    holdReceiverPlaybackAudio(true);
    muteOn(MUTE_TEMP, true, true);
  }
#else
  (void)playbackHz;
  (void)recover;
  (void)automatic;
#endif
  activeEmphasis = fmRegions[FmRegionIdx].value == 2 ? PreEmphasis::Us75 : PreEmphasis::Us50;
  activeTargetSamples = seconds * PcmTransport::outputRate;
  canceled.reset();
  running = true;
  state = State::Connecting;
  if(xTaskCreate(worker, "streamDiag", tone ? 6144 : 24576, nullptr, 1, nullptr) != pdPASS)
  {
    state = State::NoMemory;
    running = false;
  }
  else if(*uuid) {
#ifdef ATS_LOCAL_FM_LAB
    strlcpy(activeLogoUuid, uuid, sizeof(activeLogoUuid));
    activeHistoryPending = true;
    if(!catalog && recover) {
      autoRefreshRevision = presetVersion;
      autoRefreshSlot = slot;
    }
#endif
  }
}

void start(unsigned slot, unsigned seconds) { startSession(slot, seconds, 0, false); }

void stop()
{
#ifdef ATS_LOCAL_FM_LAB
  autoRefreshSlot = stationCount;
  cancelRefresh = true;
#endif
  if(running.load()) {
    unsigned unset = 0;
    stopAt.compare_exchange_strong(unset, millis());
    canceled.request();
    radioCatalog::clearLogo();
#ifdef ATS_LOCAL_FM_LAB
    if(radioOwned.load()) fmOutput.requestStop();
#endif
  }
}

bool busy() { return running.load(); }
std::uint32_t secondsDecoded()
{
#ifdef ATS_LOCAL_FM_LAB
  if(labFrequency) return labStarted.load() ? fmOutput.played() / PcmTransport::outputRate : 0;
#endif
  return delivered.load() / PcmTransport::outputRate;
}
unsigned bitrate() { return kbps.load(); }
unsigned peakBufferMs()
{
#ifdef ATS_LOCAL_FM_LAB
  if(labFrequency && labStarted.load()) return fmOutput.peakBufferMs();
#endif
  return peakFrames.load() * 1000 / PcmTransport::outputRate;
}
unsigned reconnectAttempts() { return reconnects.load(); }
unsigned bufferMs() {
#ifdef ATS_LOCAL_FM_LAB
  if(state.load() == State::LabPlaying && !canceled.requested() && !fmOutput.done()) return fmOutput.bufferMs();
#endif
  return 0;
}
unsigned minimumBufferMs() { const auto ms = minimumQueued.load(); return ms == unknownBufferMs ? 0 : ms; }
unsigned maxReadMs() { return maxNetworkRead.load(); }
unsigned starvationCount() { return starvation.load(); }
unsigned dmaUnderrunCount() { return dmaUnderruns.load(); }
unsigned hlsQuality()
{
  Preferences settings;
  if(!settings.begin("internetRadio", true, STORAGE_PARTITION)) return 0;
  return std::min(settings.getUChar("HlsQuality", 0), static_cast<uint8_t>(HlsQuality::High));
}

Save setHlsQuality(unsigned quality)
{
  if(quality > unsigned(HlsQuality::High)) return Save::Invalid;
  const std::lock_guard<std::mutex> lock(stationMutex);
#ifdef ATS_LOCAL_FM_LAB
  FlashWriteGuard flash;
  if(!flash) return Save::Busy;
#endif
  if(busy() || digitalRunning()) return Save::Busy;
  Preferences settings;
  if(!settings.begin("internetRadio", false, STORAGE_PARTITION) ||
     settings.putUChar("HlsQuality", quality) != 1) return Save::StorageError;
  return Save::Ok;
}

bool requestStationLogo() {
  std::lock_guard<std::mutex> lock(stationMutex);
  if(!*activeLogoUuid || !bufferMs()) return false;
  radioCatalog::requestPlayingLogo(activeLogoUuid);
  return true;
}
int httpStatus() { return responseCode.load(); }

#ifdef ATS_LOCAL_FM_LAB
void startLab(unsigned slot, bool tone)
{
  if(busy() || ownsRadio()) return;
#ifdef ATS_LOCAL_FM_DIAG
  static unsigned session;
  labTrace = {};
  labTrace.id = ++session;
  labTrace.requested = labChannel();
  labTrace.previous = currentFrequency;
  labTrace.mode = currentMode;
  labTrace.tone = tone;
  labTrace.oirt = labUseOirt;
  labTrace.started = esp_timer_get_time();
  FmOutput::resetDiagnostics();
#endif
  labReportFrequency = labChannel();
  labReportReadback = 0;
  startSession(slot, 0, labChannel(), tone);
}

uint32_t fixedPlaybackChannel()
{
  Preferences settings;
  if(!settings.begin("internetRadio", true, STORAGE_PARTITION)) return 0;
  const auto hz = settings.getUInt("FixedFmHz", 0);
  return canModulateChannel(hz, 45000) ? hz : 0;
}

Save setPlaybackChannel(uint32_t hz)
{
  if(hz && !canModulateChannel(hz, 45000)) return Save::Invalid;
  std::lock_guard<std::mutex> lock(stationMutex);
  FlashWriteGuard flash;
  if(!flash || busy() || digitalRunning()) return Save::Busy;
  Preferences settings;
  if(!settings.begin("internetRadio", false, STORAGE_PARTITION) ||
     settings.putUInt("FixedFmHz", hz) != sizeof(hz)) return Save::StorageError;
  ++revision;
  return Save::Ok;
}

uint32_t playbackChannel()
{
  if(const auto hz = fixedPlaybackChannel()) return hz;
  return rankedChannel(0, playbackOrder());
}

unsigned playbackChoiceCount()
{
  return 1 + rankedChannelCount; // Auto
}

uint32_t playbackChoice(unsigned index)
{
  return index ? rankedChannel(index - 1) : 0;
}

void setPlaybackScreenVisible(bool visible)
{
  if(playbackScreenVisible == visible) return;
  playbackScreenVisible = visible;
  if(ownsRadio()) return;
  holdReceiverPlaybackAudio(visible);
  if(sleepOn()) return;
  if(!visible && muteRequested(MUTE_FORCE)) muteOn(MUTE_FORCE, true, true);
  else muteOn(MUTE_TEMP, muteRequested(MUTE_TEMP), true);
}

void startPlayback(unsigned slot)
{
  cancelRefresh = true;
  const auto fixed = fixedPlaybackChannel();
  startSession(slot, 0, fixed ? fixed : rankedChannel(0, playbackOrder()), false, true, !fixed);
}

namespace {
Station pendingCatalogStation;
char pendingCatalogUuid[37]{};
unsigned manualRefreshSlot = stationCount, manualRefreshRevision = 0;
struct PresetRefresh {
  unsigned slot = stationCount, revision = 0, lookup = 0;
  State previous = State::Idle;
  Station candidate;
  char uuid[37]{};
  bool trial = false, heard = false;
};
PresetRefresh refresh;
std::atomic<uint32_t> refreshAfter{0};

bool urlFailure(State result)
{
  switch(result) {
    case State::HttpStatus:
      return responseCode == 401 || responseCode == 403 || responseCode == 404 || responseCode == 410;
    case State::Network: case State::Tls: case State::Timeout: case State::Unsupported:
    case State::Format: case State::BadPlaylist: case State::DecodeError: case State::Ended:
      return true;
    default: return false;
  }
}

void tickPresetRefresh()
{
  if(cancelRefresh.exchange(false)) {
    if(refresh.lookup && !refresh.trial) state = refresh.previous;
    if(!refresh.heard) refresh.slot = stationCount;
  }
  if(refresh.slot < stationCount && refresh.trial && bufferMs() && fmOutput.played() >= 4800)
    refresh.heard = true;
  if(busy() || ownsRadio() || digitalRunning()) return;

  if(refresh.slot < stationCount && refresh.trial) {
    if(refresh.heard) {
      const auto result = changePreset(refresh.slot, PresetEdit::Resolve, refresh.candidate, refresh.uuid,
                                       0, 0, refresh.revision);
      if(result == Save::Busy) return;
    }
    refresh.slot = stationCount;
    return;
  }
  if(refresh.slot < stationCount) {
    char url[513];
    if(!radioCatalog::stationUrlResult(refresh.lookup, url)) return;
    if(!*url || !strcmp(refresh.candidate.url, url) || refresh.revision != stationRevision()) {
      state = refresh.previous;
      refresh.slot = stationCount;
      return;
    }
    strlcpy(refresh.candidate.url, url, sizeof(refresh.candidate.url));
    const auto fixed = fixedPlaybackChannel();
    startSession(stationCount, 0, fixed ? fixed : rankedChannel(0, playbackOrder()), false,
                 false, !fixed, &refresh.candidate, refresh.uuid);
    refresh.trial = busy() || ownsRadio();
    if(refresh.trial) currentCmd = CMD_STREAM_DIAG;
    else refresh.slot = stationCount;
    return;
  }

  auto slot = autoRefreshSlot.exchange(stationCount);
  const bool automatic = slot < stationCount && urlFailure(state.load());
  if(!automatic) slot = stationCount;
  unsigned expected = autoRefreshRevision;
  bool manual = false;
  {
    const std::lock_guard<std::mutex> lock(stationMutex);
    if(manualRefreshSlot < stationCount) {
      slot = std::exchange(manualRefreshSlot, stationCount);
      expected = manualRefreshRevision;
      manual = true;
    }
  }
  if(slot >= stationCount || WiFi.status() != WL_CONNECTED || sleepOn() ||
     (refreshAfter && static_cast<int32_t>(millis() - refreshAfter) < 0)) return;
  refresh = {};
  if(!readPreset(slot, refresh.candidate, refresh.uuid, nullptr, true, &refresh.revision) ||
     !*refresh.uuid || expected != refresh.revision) return;
  refresh.lookup = radioCatalog::requestStationUrl(refresh.uuid);
  if(!refresh.lookup) return;
  refresh.slot = slot;
  refresh.previous = manual ? State::PresetNoUpdate : state.load();
  refreshAfter = millis() + 60000;
  state = State::PresetLookup;
}
}

bool refreshPresetUrl(unsigned slot, unsigned expected)
{
  const std::lock_guard<std::mutex> lock(stationMutex);
  Station station;
  char uuid[37]{};
  const auto after = refreshAfter.load();
  if(busy() || ownsRadio() || manualRefreshSlot < stationCount ||
     (after && static_cast<int32_t>(millis() - after) < 0) || WiFi.status() != WL_CONNECTED ||
     !readPreset(slot, station, uuid, nullptr, false, &manualRefreshRevision) || !*uuid)
    return false;
  if(expected != UINT32_MAX && expected != manualRefreshRevision) return false;
  manualRefreshSlot = slot;
  return true;
}

bool queueCatalogPlayback(const Station &station, const char *uuid)
{
  if(strlen(uuid) != 36 || !validStreamUrl(station.url) || sleepOn()) return false;
  {
    const std::lock_guard<std::mutex> lock(stationMutex);
    if(*pendingCatalogUuid || labRestoreFailed()) return false;
    pendingCatalogStation = station;
    strlcpy(pendingCatalogUuid, uuid, sizeof(pendingCatalogUuid));
    cancelRefresh = true;
    manualRefreshSlot = stationCount;
    if(busy()) stop();
  }
  return true;
}

void cancelCatalogPlayback()
{
  const std::lock_guard<std::mutex> lock(stationMutex);
  pendingCatalogUuid[0] = 0;
  manualRefreshSlot = stationCount;
  stop();
}
std::uint32_t labChannel(bool oirt) { return oirt ? labOirtFrequency : labCcirFrequency; }
std::uint32_t labChannel() { return labChannel(labUseOirt); }
bool setLabChannel(std::uint32_t hz, bool oirt)
{
  if(ownsRadio() || !channelGrid(oirt).contains(hz)) return false;
  (oirt ? labOirtFrequency : labCcirFrequency) = hz;
  return true;
}
bool labOirt() { return labUseOirt; }
unsigned localFmDeviationKhz() { return deviationKhz; }
bool setLocalFmDeviationKhz(unsigned khz)
{
  if(ownsRadio() || busy() || (khz != 25 && khz != 35 && khz != 45)) return false;
  deviationKhz = khz;
  return true;
}
bool setLabBand(bool oirt)
{
  if(ownsRadio() || busy()) return false;
  labUseOirt = oirt;
  return true;
}
LabAudioStatus labAudioStatus() { return labAudio; }
bool ownsRadio() { return radioOwned.load(); }
LabTuning labTuning() { return tuning; }
bool searchingPlaybackChannel()
{
  return ownsRadio() && busy() && autoChannel && !canceled.requested() &&
         (labCheck == LabCheck::Tune || labCheck == LabCheck::Settle);
}
bool labRestoreFailed() { return restoreFailed; }
void retryLabRestore() { restoreFailed = false; }

bool takeLabFlash(bool receiver)
{
  auto users = labFlash.load();
  while(users >= 0 && (!receiver || users == 0))
    if(labFlash.compare_exchange_weak(users, receiver ? -1 : users + 1)) return true;
  return false;
}

void releaseLabFlash(bool receiver)
{
  if(receiver) labFlash = 0;
  else --labFlash;
}
#ifdef ATS_LOCAL_FM_DIAG
void noteLabPreferenceWrite()
{
  if(ownsRadio()) ++labTrace.preferenceWrites;
}
#endif

static bool searchNextChannel()
{
  if(!autoChannel) return false;
  const auto next = rankedChannel(++searchIndex, searchOrder);
  if(!next) return false;
  labFrequency = next;
  tuning.requested = next;
  tuning.confirmed = 0;
  labAudio = {};
  labCheck = LabCheck::Tune;
  return true;
}

static void checkLabChannel()
{
  const auto reject = [](State reason) {
    if(labFailure == State::Idle) labFailure = reason;
    stop();
  };
  const auto checkQuiet = [&] {
    if(labChannelQuiet()) return true;
    if(!lastRsq.valid()) reject(State::LabTunerError);
    else if(!searchNextChannel()) reject(autoChannel ? State::LabNoFreeChannel : State::LabOccupied);
    return false;
  };
  switch(labCheck)
  {
    case LabCheck::Tune: {
      const auto hz = labFrequency.load();
      const uint16_t frequency = hz / 10000;
      if(currentMode != FM) {
        int vhf = 0;
        while(vhf < getTotalBands() && bands[vhf].bandType != FM_BAND_TYPE) ++vhf;
        if(vhf == getTotalBands()) { reject(State::LabChannel); return; }
        labRestoreNeeded = modeChanged = true;
        if(!configureLocalFmBand(vhf, FM, hz)) { reject(State::LabTuneFailed); return; }
        if(!usesAdc1Audio()) rx.setVolume(volume);
        muteOn(MUTE_TEMP, true, true);
      } else if(labReadFrequency(FM) != frequency) {
        labRestoreNeeded = true;
        if(!rx.setFrequencyConfirmed(frequency)) { reject(State::LabTuneFailed); return; }
      }
      if(labReadFrequency(FM) != frequency) {
        if(!lastTune.valid()) labFailure = State::LabTunerError;
        reject(State::LabTuneFailed);
        return;
      }
      labTunedAt = millis();
#ifdef ATS_LOCAL_FM_DIAG
      sampleReceiver("tuned");
#endif
      labCheck = LabCheck::Settle;
      return;
    }
    case LabCheck::Settle:
      if(millis() - labTunedAt < 100) return;
      if(checkQuiet()) labCheck = LabCheck::WaitOutput;
#ifdef ATS_LOCAL_FM_DIAG
      sampleReceiver("settled");
#endif
      return;
    case LabCheck::WaitOutput:
      if(fmOutput.result() != FmOutput::Result::Ready || millis() - labTunedAt < 175) return;
      if(currentMode != FM || labReadFrequency(FM) != labFrequency.load() / 10000) {
        reject(lastTune.valid() ? State::LabTuneFailed : State::LabTunerError);
      } else if(checkQuiet()) {
        labCheck = LabCheck::Allowed;
        fmOutput.allowOutput(labFrequency);
      }
#ifdef ATS_LOCAL_FM_DIAG
      sampleReceiver("before_allow");
#endif
      return;
    case LabCheck::Allowed:
      if(fmOutput.awaitingPermission())
      {
        if(currentMode != FM || labReadFrequency(FM) != labFrequency.load() / 10000)
          reject(lastTune.valid() ? State::LabTuneFailed : State::LabTunerError);
        else if(checkQuiet()) fmOutput.allowOutput(labFrequency);
      }
      return;
  }
}

void tickLab()
{
  tickPresetRefresh();
  if(!busy() && !ownsRadio() && !digitalRunning()) radioCatalog::serviceHistory();
  Station station;
  char uuid[37]{};
  {
    const std::lock_guard<std::mutex> lock(stationMutex);
    if(activeHistoryPending && bufferMs() && fmOutput.played()) {
      Station heard;
      strlcpy(heard.url, activeUrl.data(), sizeof(heard.url));
      strlcpy(heard.name, activeSelectedName, sizeof(heard.name));
      radioCatalog::reportPlay(heard, activeLogoUuid);
      activeHistoryPending = false;
    }
    if(*pendingCatalogUuid && !busy() && !ownsRadio()) {
      station = pendingCatalogStation;
      std::swap(uuid, pendingCatalogUuid);
    }
  }
  if(*uuid) {
    const auto fixed = fixedPlaybackChannel();
    startSession(stationCount, 0, fixed ? fixed : rankedChannel(0, playbackOrder()), false, true, !fixed, &station, uuid);
    if(busy() || ownsRadio()) currentCmd = CMD_STREAM_DIAG;
  }
  if(ownsRadio() && !busy() && !restoreFailed)
  {
    holdReceiverPlaybackAudio(true);
    if(labReportFrequency) labReportReadback = tuning.confirmed;
    muteOn(MUTE_TEMP, true, true);
    bool restored = fmOutput.backlightReady();
    if(restored && labRestoreNeeded)
    {
      if(modeChanged) {
        restored = configureLocalFmBand(previous.band, previous.mode, previous.hz);
        if(restored && previous.avcHold) {
          ssbAvcHold = true;
          rx.setSSBAutomaticVolumeControl(false);
        }
      } else if(labReadFrequency(FM) != previous.coarse) {
        restored = rx.setFrequencyConfirmed(previous.coarse);
      }
      if(restored) restored = labReadFrequency(previous.mode) == previous.coarse && getCurrentBFO() == previous.bfo;
    }
    if(!usesAdc1Audio()) rx.setVolume(volume);
    muteOn(MUTE_TEMP, true, true);
    restoreFailed = !restored;
    if(restoreFailed) {
      const std::lock_guard<std::mutex> lock(stationMutex);
      pendingCatalogUuid[0] = 0;
    }
#ifdef ATS_LOCAL_FM_DIAG
    labTrace.restoreError = restoreFailed;
    sampleReceiver(restored ? "restored" : "restore_failed");
#endif
    if(!restored) return;
    currentFrequency = previous.hz;
    clearStationInfo();
    identifyFrequency(currentFrequency);
    muteOn(MUTE_SQUELCH, previous.squelch);
    if(previous.forced) muteOn(MUTE_TEMP, previous.temporary, true);
    holdReceiverPlaybackAudio(playbackScreenVisible);
    if(previous.forced) muteOn(MUTE_FORCE, true, true);
    else muteOn(MUTE_TEMP, previous.temporary, true);
    transitionMute = false;
    if(const auto stopped = stopAt.load()) restoreMs = millis() - stopped;
    radioOwned = false;
    releaseLabFlash(true);
  }
  if(labReportFrequency && (!ownsRadio() || restoreFailed) && !busy())
  {
#ifdef ATS_LOCAL_FM_DIAG
    if(!savedLabTrace.id) {
      savedLabTrace = labTrace;
      savedLabState = state.load();
      savedTxResult = labStarted ? fmOutput.result() : FmOutput::Result::Idle;
      FmOutput::saveDiagnostics();
    }
#endif
    if(!labReportLength && usbModeIdx == USB_OFF)
    {
      const auto tx = labStarted ? fmOutput.summary() : FmOutput::Summary{};
      const auto length = snprintf(labReportLine.data(), labReportLine.size(),
        "Local FM %" PRIu32 " kHz - %s rx_hz=%" PRIu32 " r=%d s=%d mute=%d bclk_hz=%" PRIu32
        " tx_us=%" PRIu64 " dma=%" PRIu32 " bytes=%" PRIu64 " sample_nz=%" PRIu32 "/%" PRIu32
        " word=%08" PRIx32 " restore_err=%u\r\n",
        uint32_t(labReportFrequency / 1000), description(), labReportReadback,
        labAudio.measured ? int(labAudio.rssi) : -1, labAudio.measured ? int(labAudio.snr) : -1,
        labAudio.measured ? int(labAudio.muted) : -1, tx.bclkHz, tx.activeUs, tx.blocks, tx.bytes,
        tx.nonzero, tx.sampled, tx.firstWord, unsigned(restoreFailed));
      if(length > 0 && std::size_t(length) < labReportLine.size()) labReportLength = length;
    }
    labReportFrequency = 0;
  }
  if((!ownsRadio() || restoreFailed) && !busy() && labReportLength && usbModeIdx == USB_OFF && Serial)
  {
    const int available = Serial.availableForWrite();
    if(available > 0) {
      const auto count = std::min<std::size_t>(available, labReportLength - labReportOffset);
      labReportOffset += Serial.write(reinterpret_cast<const uint8_t*>(labReportLine.data() + labReportOffset), count);
      if(labReportOffset == labReportLength) labReportLength = labReportOffset = 0;
    }
  }
#ifdef ATS_LOCAL_FM_DIAG
  if(savedLabTrace.id && !labReportLength && (!ownsRadio() || restoreFailed) && !busy() &&
     usbModeIdx == USB_OFF && Serial && Serial.availableForWrite() > 0) {
    printLabTrace();
    savedLabTrace.id = 0;
  }
#endif
  if(!ownsRadio() || !busy()) return;
  const bool mute = canceled.requested() || fmOutput.result() != FmOutput::Result::Playing;
  if(mute != transitionMute)
  {
    holdReceiverPlaybackAudio(mute || previous.forced);
    if(!mute && !previous.forced && !previous.temporary) muteOn(MUTE_SQUELCH, false);
    muteOn(MUTE_TEMP, mute || previous.temporary, true);
    if(previous.forced) muteOn(MUTE_FORCE, true, true);
    transitionMute = mute;
#ifdef ATS_LOCAL_FM_DIAG
    if(!mute) sampleReceiver("playing");
#endif
  }
  if(!canceled.requested()) checkLabChannel();
  if(!mute && (!labAudio.measured || millis() - labLastQualityAt >= 300))
  {
    if(millis() - tuning.measuredAt >= 750 && labReadFrequency(FM) != labFrequency.load() / 10000) {
      labFailure = lastTune.valid() ? State::LabTuneFailed : State::LabTunerError;
      labAudio = {};
      stop();
      return;
    }
    if(!readLabSignal()) {
      labAudio = {};
      stop();
      return;
    }
#ifdef ATS_LOCAL_FM_DIAG
    if(labAudio.measured && labTrace.count < labTrace.samples.size() - 1) sampleReceiver("running");
#endif
    const bool audioMuted = volume == 0 || muteOn(MUTE_MAIN) || muteOn(MUTE_TEMP);
    labAudio = {true, audioMuted, rx.getCurrentRSSI(), rx.getCurrentSNR()};
    labLastQualityAt = millis();
  }
}

bool stopForPower()
{
  stop();
  return !ownsRadio();
}
#endif

static void copyMetadata(char* output, unsigned size, const char* value)
{
  if(!size) return;
  std::lock_guard<std::mutex> lock(stationMutex);
  copyRadioText(output, size, value);
}

void copyStationName(char* name, unsigned size) { copyMetadata(name, size, stationName.data()); }
void copyStreamTitle(char* title, unsigned size) { copyMetadata(title, size, streamTitle.data()); }
void copySelectedName(char* name, unsigned size) { copyMetadata(name, size, activeSelectedName); }

static const char* describeState(State value, bool czech)
{
  switch(value)
  {
    case State::Idle: return czech ? "Pripraveno" : "Ready";
    case State::Connecting: return czech ? "Pripojuji" : "Connecting";
    case State::Buffering: return czech ? "Plnim buffer" : "Buffering";
    case State::Decoding: return czech ? "Dekodovani" : "Decoding";
    case State::Reconnecting: return czech ? "Obnovuji spojeni" : "Reconnecting";
    case State::Done: return czech ? "PCM overeno" : "PCM decoded";
    case State::Ended: return czech ? "Stream skoncil" : "Stream ended";
    case State::Canceled: return czech ? "Zastaveno" : "Stopped";
    case State::NoUrl: return czech ? "Zadejte URL" : "Set stream URL";
    case State::NoWifi: return czech ? "Pripojte Wi-Fi" : "Connect Wi-Fi";
    case State::NoClock: return czech ? "Nastavte cas" : "Set the clock";
    case State::NoMemory: return czech ? "Malo pameti" : "Out of memory";
    case State::Busy: return czech ? "Ukoncete dekoder" : "Stop digital audio";
    case State::Network: return czech ? "Vypadek spojeni" : "Connection interrupted";
    case State::Certificate: return czech ? "Certifikat HTTPS" : "HTTPS certificate error";
    case State::Tls: return czech ? "Chyba navazani TLS" : "TLS handshake failed";
    case State::HttpStatus: return czech ? "Chyba odpovedi" : "HTTP response error";
    case State::Unsupported: return czech ? "Format nepodporovan" : "Unsupported stream format";
    case State::HlsInit: return czech ? "HLS: fMP4 / init segment" : "HLS: unsupported init segment";
    case State::HlsEncrypted: return czech ? "HLS: chyba šifrování" : "HLS: encryption error";
    case State::HlsFormat: return czech ? "Nepodporovana varianta HLS" : "Unsupported HLS variant";
    case State::HlsRange: return czech ? "HLS: rozsah bajtu" : "HLS: unsupported byte range";
    case State::HlsDiscontinuity: return czech ? "HLS: preruseni sekvence" : "HLS: discontinuity";
    case State::HlsLimit: return czech ? "HLS: prekrocen limit" : "HLS: limit exceeded";
    case State::HlsCodec: return czech ? "HLS: neznamy kodek" : "HLS: unsupported codec";
    case State::HlsDrm: return czech ? "HLS: ochrana obsahu" : "HLS: protected content";
    case State::HlsSegment: return czech ? "HLS: poskozeny segment" : "HLS: damaged segment";
    case State::Timeout: return czech ? "Vyprsel cas streamu" : "Stream timed out";
    case State::BadPlaylist: return czech ? "Neplatny playlist" : "Invalid playlist";
    case State::DecodeError: return czech ? "Chyba dekodovani zvuku" : "Audio decode error";
    case State::Format: return czech ? "Neplatna data streamu" : "Invalid stream data";
    case State::LabChannel: return czech ? "Neplatny kanal LAB" : "Invalid LAB channel";
    case State::LabOccupied: return czech ? "Kanal obsazen" : "Channel occupied";
    case State::LabNoFreeChannel: return czech ? "Zadny volny kanal" : "No free channel";
    case State::LabTuneFailed: return czech ? "Ladeni nepotvrzeno" : "Tune not confirmed";
    case State::LabOutput: return czech ? "Chyba Local FM" : "Local FM error";
    case State::LabDrop: return czech ? "Vypadek Local FM" : "Local FM underrun";
    case State::LabPlaying: return czech ? "Hraje Local FM" : "Local FM playing";
    case State::PresetLookup: return czech ? "Hledám novou adresu stanice" : "Looking up station URL";
    case State::PresetNoUpdate: return czech ? "Adresa stanice beze změny" : "Station URL unchanged";
    case State::LabFinished: return czech ? "Local FM dohralo" : "Local FM finished";
    case State::LabTunerError: return czech ? "Chyba cteni tuneru" : "Tuner read error";
    case State::LabFlashBusy: return czech ? "Ukladani / aktualizace" : "Storage / update busy";
  }
  return "";
}

const char* description(bool czech)
{
  if(running.load() && canceled.requested()) return czech ? "Zastavuji" : "Stopping";
  return describeState(state.load(), czech);
}

Timing timing()
{
  constexpr const char *phases[] = {"HTTP stream", "HLS playlist", "HLS init", "HLS segment"};
  constexpr const char *kinds[] = {"MP3", "AAC", "Ogg", "FLAC", "fMP4 FLAC", "fMP4 Opus", "MPEG-TS", "Playlist",
                                   "fMP4 HE-AAC", "WAV PCM16", "L16", "—"};
  static_assert(std::size(kinds) == unsigned(StreamHeaders::Content::Unsupported) + 1);
  const auto reason = retryReason.load();
  const std::lock_guard<std::mutex> lock(timingMutex);
  return {transportTiming.dnsUs, transportTiming.connectUs, transportTiming.headersUs, decoderUs, outputUs,
          workerStopMs, restoreMs, workerStack, transportStatus,
          phases[unsigned(transportTiming.phase)], kinds[unsigned(transportTiming.kind)],
          reason == State::Idle ? "—" : describeState(reason, false),
          reason == State::Idle ? "—" : describeState(reason, true)};
}

} // namespace internetRadio

#endif
