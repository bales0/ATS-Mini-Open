#include "InternetRadio.h"

#ifdef ATS_UNIVERSAL

#include "Common.h"
#include "Digital.h"
#include "DigitalEngine.h"
#include "LocalFmOutput.h"
#include "../dsp/local_fm/model/fm_channels.h"
#include "Menu.h"
#include "Storage.h"
#include "Utils.h"
#include <esp_stream.h>
#include <stream_decoder.h>

#include <WiFi.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <atomic>
#ifdef ATS_LOCAL_FM_DIAG
#include <cinttypes>
#endif
#include <cstring>
#include <mutex>
#include <new>

namespace internetRadio {
namespace {

using namespace ats::localfm;

enum class State { Idle, Connecting, Buffering, Decoding, Reconnecting, Done, Canceled, NoUrl, NoWifi, NoClock,
                   NoMemory, Busy, Network, HttpStatus, Format, Ended,
                   LabChannel, LabOccupied, LabTuneFailed, LabOutput, LabDrop, LabPlaying, LabFinished,
                   LabRestoreFailed, LabTunerError };
constexpr std::int64_t idleTimeout = 8 * 1000 * 1000;

struct Job {
  explicit Job(PreEmphasis emphasis) : decoder(ring.data(), ring.size(), 2048, emphasis) {}

  std::array<std::int16_t, 8192> ring;
  std::array<std::int16_t, 256> pcm;
  std::array<std::uint8_t, 3072> bytes;
  StreamDecoder decoder;
};

std::mutex stationMutex;
StreamUrl activeUrl{};
PreEmphasis activeEmphasis = PreEmphasis::Us50;
std::uint32_t activeTargetSamples;
constexpr const char* stationKeys[] = {"station1", "station2", "station3"};
static_assert(sizeof(stationKeys) / sizeof(*stationKeys) == stationCount);
std::array<char, 97> stationName{};
std::array<char, 129> streamTitle{};
std::atomic<bool> running{false};
EspStreamStop canceled;
std::atomic<State> state{State::Idle};
std::atomic<std::uint32_t> delivered{0};
std::atomic<unsigned> kbps{0};
std::atomic<unsigned> peakFrames{0};
std::atomic<unsigned> reconnects{0};
std::atomic<int> responseCode{0};
#ifdef ATS_LOCAL_FM_LAB
FmOutput fmOutput;
std::atomic<bool> radioOwned{false};
std::atomic<State> labFailure{State::Idle};
std::atomic<bool> labStarted{false};
std::atomic<std::uint32_t> labFrequency{0};
std::uint32_t labCcirFrequency = defaultChannel(false);
std::uint32_t labOirtFrequency = defaultChannel(true);
bool labUseOirt;
std::uint16_t labPreviousFrequency;
bool labRestoreNeeded;
std::uint32_t labReportFrequency;
enum class LabCheck { Tune, Settle, WaitOutput, Allowed };
LabCheck labCheck = LabCheck::Tune;
std::uint32_t labTunedAt = 0, labLastQualityAt = 0;
LabAudioStatus labAudio{};
bool transitionMute = false, previousSquelch = false, labTone = false;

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
  int64_t started = 0;
  bool tone = false, oirt = false;
  std::array<Sample, 8> samples{};
} labTrace;
ReceiverTrace savedLabTrace;
State savedLabState;
FmOutput::Result savedTxResult;

void sampleReceiver(const char* stage)
{
  if(currentMode != FM || labTrace.count >= labTrace.samples.size()) return;
  auto& value = labTrace.samples[labTrace.count++];
  value.stage = stage;
  value.us = esp_timer_get_time() - labTrace.started;
  value.tune = rx.readFmStatus(FM_TUNE_STATUS);
  value.rsq = rx.readFmStatus(FM_RSQ_STATUS);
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
  FmOutput::printDiagnostics(labTrace.id);
}
#endif

bool labChannelQuiet()
{
  if(labUseOirt)
  {
    const auto reply = rx.readFmStatus(FM_RSQ_STATUS);
    if(!reply.valid()) {
      labFailure = State::LabTunerError;
      return false;
    }
    return reply.bytes[4] <= 12 && reply.bytes[5] <= 3;
  }
  rx.getCurrentReceivedSignalQuality();
  return rx.getCurrentRSSI() <= 12 && rx.getCurrentSNR() <= 3;
}

struct OutputSession {
  bool opened = false;
  ~OutputSession() { if(opened) fmOutput.release(); }
};

State outputResult()
{
  switch(fmOutput.result())
  {
    case FmOutput::Result::Stopped: return State::Canceled;
    case FmOutput::Result::Finished: return State::LabFinished;
    case FmOutput::Result::Underrun: return State::LabDrop;
    default: return State::LabOutput;
  }
}

bool openOutput(OutputSession& output)
{
  if(canceled.requested()) return false;
  output.opened = fmOutput.start(labFrequency);
  labStarted = output.opened;
  return output.opened;
}

bool feedOutput(const std::int16_t* samples, std::size_t count)
{
  std::size_t written = 0;
  while(written < count && !canceled.requested() && !fmOutput.done())
    written += fmOutput.push(samples + written, count - written);
  if(fmOutput.result() == FmOutput::Result::Playing) state = State::LabPlaying;
  return !canceled.requested() && !fmOutput.done();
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
    if(!feedOutput(pcm.data(), pcm.size())) return outputResult();
  }
  return drainOutput();
}
#endif

State run(Job& job, const StreamUrl& url, std::uint32_t targetSamples)
{
  EspStream source(canceled);
  const auto error = source.open(url.data());
  if(error == EspStream::Error::Canceled) return State::Canceled;
  if(error == EspStream::Error::OutOfMemory) return State::NoMemory;
  if(error == EspStream::Error::Content || error == EspStream::Error::Playlist) return State::Format;
  if(error == EspStream::Error::Status)
  {
    responseCode = source.status();
    return State::HttpStatus;
  }
  if(error != EspStream::Error::None) return State::Network;

  {
    std::lock_guard<std::mutex> lock(stationMutex);
    stationName = source.headers().station;
  }
  const auto icyInterval = source.headers().interval;
  job.decoder.start(icyInterval);
  state = State::Buffering;
#ifdef ATS_LOCAL_FM_LAB
  OutputSession output;
  if(labFrequency && !openOutput(output)) return State::LabOutput;
#endif
  std::size_t offset = 0, size = 0;
  auto deadline = esp_timer_get_time() + idleTimeout;
  unsigned steps = 0;
  while(!canceled.requested())
  {
    if(WiFi.status() != WL_CONNECTED || esp_timer_get_time() >= deadline) return State::Network;
#ifdef ATS_LOCAL_FM_LAB
    if(output.opened && fmOutput.done()) return outputResult();
#endif
    using Step = StreamDecoder::Step;
    const auto step = job.decoder.step();
    if(step == Step::End)
    {
#ifdef ATS_LOCAL_FM_LAB
      if(output.opened) return drainOutput();
#endif
      return delivered.load() ? State::Ended : State::Format;
    }
    if(step == Step::Invalid) return State::Format;
    if(step == Step::Input)
    {
      if(offset == size)
      {
        offset = 0;
        // The SDK waits for the requested byte count. Bound each read during
        // playback so a low-bitrate stream cannot drain the entire PCM queue.
        auto request = job.bytes.size();
#ifdef ATS_LOCAL_FM_LAB
        if(output.opened) request = 256;
#endif
        switch(source.read(job.bytes.data(), request, size))
        {
          case EspStream::Read::Waiting: vTaskDelay(1); continue;
          case EspStream::Read::End:
            if(!job.decoder.finish()) return State::Format;
            continue;
          case EspStream::Read::Failed: return State::Network;
          case EspStream::Read::Canceled: return State::Canceled;
          case EspStream::Read::Data: break;
        }
      }
      const auto accepted = job.decoder.push(job.bytes.data() + offset, size - offset);
      if(!accepted) return State::Format;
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
        kbps = job.decoder.mp3().bitrate();
        deadline = esp_timer_get_time() + idleTimeout;
#ifdef ATS_LOCAL_FM_LAB
        if(output.opened) { if(!feedOutput(job.pcm.data(), count)) return outputResult(); }
        else
#endif
        {
          if(!delivered.load()) state = State::Decoding;
          if(delivered.fetch_add(count) + count >= targetSamples) return State::Done;
        }
      }
    }
    if(++steps % 8 == 0) vTaskDelay(1);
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
    for(unsigned attempt = 0; attempt < 4; ++attempt)
    {
      if(attempt)
      {
        reconnects = attempt;
        state = State::Reconnecting;
        const auto resumeAt = esp_timer_get_time() + (500000LL << (attempt - 1));
        while(!canceled.requested() && esp_timer_get_time() < resumeAt) vTaskDelay(pdMS_TO_TICKS(40));
        if(canceled.requested()) break;
        if(WiFi.status() != WL_CONNECTED) continue;
        delivered = kbps = 0;
        {
          std::lock_guard<std::mutex> lock(stationMutex);
          stationName.front() = streamTitle.front() = '\0';
        }
        state = State::Connecting;
      }
      result = run(*job, url, targetSamples);
#ifdef ATS_LOCAL_FM_LAB
      if(labFrequency) break;
#endif
      if(result != State::Network) break;
    }
    job->~Job();
    heap_caps_free(memory);
  }
#ifdef ATS_LOCAL_FM_LAB
  if(const auto failure = labFailure.load(); failure != State::Idle) state = failure;
  else
#endif
    state = canceled.requested() ? State::Canceled : result;
  running = false;
  vTaskDelete(nullptr);
}

} // namespace

Save setUrl(unsigned slot, std::string_view url)
{
  if(slot >= stationCount || !validStreamUrl(url)) return Save::Invalid;
  std::lock_guard<std::mutex> lock(stationMutex);
  if(running.load()) return Save::Busy;
  StreamUrl copy{};
  std::copy(url.begin(), url.end(), copy.begin());
  Preferences settings;
  if(!settings.begin("internetRadio", false, STORAGE_PARTITION)) return Save::StorageError;
  StreamUrl previous{};
  settings.getString(stationKeys[slot], previous.data(), previous.size());
  const bool saved = url == previous.data() || settings.putString(stationKeys[slot], copy.data()) == url.size();
  return saved ? Save::Ok : Save::StorageError;
}

static void startSession(unsigned slot, unsigned seconds, bool playback, bool tone)
{
  std::lock_guard<std::mutex> lock(stationMutex);
  if(running.load()) return;
#ifdef ATS_LOCAL_FM_LAB
  if(ownsRadio()) return;
  labAudio = {};
  labFrequency = 0;
  labStarted = false;
#endif
  delivered = kbps = 0;
  peakFrames = reconnects = 0;
  responseCode = 0;
  stationName.front() = streamTitle.front() = '\0';
  if(slot >= stationCount) return;
  activeUrl.front() = '\0';
  if(!tone) {
    Preferences settings;
    if(settings.begin("internetRadio", true, STORAGE_PARTITION))
      settings.getString(stationKeys[slot], activeUrl.data(), activeUrl.size());
    if(!validStreamUrl(activeUrl.data())) { state = State::NoUrl; return; }
    if(WiFi.status() != WL_CONNECTED) { state = State::NoWifi; return; }
  }
  if(digitalRunning()) { state = State::Busy; return; }
  if(std::string_view(activeUrl.data()).substr(0, 8) == "https://" && !clockGetDate(nullptr, nullptr, nullptr, nullptr))
  { state = State::NoClock; return; }
#ifdef ATS_LOCAL_FM_LAB
  labFailure = State::Idle;
  labTone = tone;
  labCheck = LabCheck::Tune;
  if(playback)
  {
    if(currentMode != FM) { state = State::LabChannel; return; }
    if(!digital::idle()) { state = State::Busy; return; }
    if(!fmOutput.backlightReady()) { state = State::LabOutput; return; }
    labFrequency = labChannel();
    labPreviousFrequency = getReceiverFrequency(currentFrequency);
    labRestoreNeeded = false;
    previousSquelch = muteOn(MUTE_SQUELCH);
    radioOwned = true;
    transitionMute = true;
    muteOn(MUTE_TEMP, true, true);
  }
#else
  (void)playback;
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
}

void start(unsigned slot, unsigned seconds) { startSession(slot, seconds, false, false); }

void stop()
{
  if(running.load()) {
#ifdef ATS_LOCAL_FM_LAB
    if(radioOwned.load()) fmOutput.requestStop();
#endif
    canceled.request();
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
unsigned peakBufferMs() { return peakFrames.load() * 1000 / PcmTransport::outputRate; }
unsigned reconnectAttempts() { return reconnects.load(); }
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
  labTrace.tone = tone;
  labTrace.oirt = labUseOirt;
  labTrace.started = esp_timer_get_time();
  FmOutput::resetDiagnostics();
  sampleReceiver("start");
#endif
  labReportFrequency = labChannel();
  startSession(slot, 0, true, tone);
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
bool setLabBand(bool oirt)
{
  if(ownsRadio() || busy()) return false;
  labUseOirt = oirt;
  return true;
}
LabAudioStatus labAudioStatus() { return labAudio; }
bool ownsRadio() { return radioOwned.load(); }
#ifdef ATS_LOCAL_FM_DIAG
void noteLabPreferenceWrite()
{
  if(ownsRadio()) ++labTrace.preferenceWrites;
}
#endif

static void checkLabChannel()
{
  const auto readFrequency = []() -> uint16_t {
    if(!labUseOirt) return rx.readTunedFrequency();
    const auto reply = rx.readFmStatus(FM_TUNE_STATUS);
    if(reply.valid()) return reply.frequency();
    labFailure = State::LabTunerError;
    return 0;
  };
  const auto reject = [](State reason) {
    if(labFailure == State::Idle) labFailure = reason;
    stop();
  };
  switch(labCheck)
  {
    case LabCheck::Tune: {
      const auto frequency = getReceiverFrequency(labFrequency.load());
      const bool inFm = currentMode == FM;
      const auto actual = inFm ? readFrequency() : 0;
      if(!inFm || (labUseOirt && !actual)) { reject(State::LabTuneFailed); return; }
      const bool needsTune = actual != frequency;
      labRestoreNeeded = inFm && (needsTune || frequency != labPreviousFrequency);
      if(!inFm || (needsTune && !rx.setFrequencyConfirmed(frequency))) {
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
      if(labChannelQuiet()) labCheck = LabCheck::WaitOutput;
      else reject(State::LabOccupied);
      return;
    case LabCheck::WaitOutput:
      if(fmOutput.result() != FmOutput::Result::Ready || millis() - labTunedAt < 175) return;
#ifdef ATS_LOCAL_FM_DIAG
      sampleReceiver("before_allow");
#endif
      if(currentMode != FM || readFrequency() != getReceiverFrequency(labFrequency.load())) {
        reject(State::LabTuneFailed);
      } else if(labChannelQuiet()) {
        labCheck = LabCheck::Allowed;
        fmOutput.allowOutput();
      } else reject(State::LabOccupied);
      return;
    case LabCheck::Allowed:
      return;
  }
}

void tickLab()
{
  if(ownsRadio() && !busy())
  {
    muteOn(MUTE_TEMP, true, true);
    if(labRestoreNeeded && currentMode == FM)
    {
      uint16_t frequency;
      if(labUseOirt) {
        const auto reply = rx.readFmStatus(FM_TUNE_STATUS);
        frequency = reply.valid() ? reply.frequency() : 0;
      } else frequency = rx.readTunedFrequency();
      if((!frequency && labUseOirt) ||
         (frequency != labPreviousFrequency && !rx.setFrequencyConfirmed(labPreviousFrequency)))
        state = State::LabRestoreFailed;
    }
    muteOn(MUTE_SQUELCH, previousSquelch);
    muteOn(MUTE_TEMP, false, true);
    transitionMute = false;
#ifdef ATS_LOCAL_FM_DIAG
    sampleReceiver("restored");
#endif
    radioOwned = false;
  }
  if(labReportFrequency && !ownsRadio() && !busy())
  {
#ifdef ATS_LOCAL_FM_DIAG
    if(!savedLabTrace.id) {
      savedLabTrace = labTrace;
      savedLabState = state.load();
      savedTxResult = labStarted ? fmOutput.result() : FmOutput::Result::Idle;
      FmOutput::saveDiagnostics();
    }
#endif
    if(usbModeIdx == USB_OFF && Serial)
    {
      char line[64];
      const auto length = snprintf(line, sizeof(line), "Local FM %lu kHz - %s\r\n",
                                   static_cast<unsigned long>(labReportFrequency / 1000), description());
      if(length > 0 && length < int(sizeof(line)) && Serial.availableForWrite() >= length)
        Serial.write(reinterpret_cast<const uint8_t*>(line), length);
    }
    labReportFrequency = 0;
  }
#ifdef ATS_LOCAL_FM_DIAG
  if(savedLabTrace.id && !ownsRadio() && !busy() && usbModeIdx == USB_OFF && Serial && Serial.availableForWrite() > 0) {
    printLabTrace();
    savedLabTrace.id = 0;
  }
#endif
  if(!ownsRadio() || !busy()) return;
  if(!canceled.requested()) checkLabChannel();
  const bool mute = canceled.requested() || fmOutput.result() != FmOutput::Result::Playing;
  if(mute != transitionMute)
  {
    if(!mute) muteOn(MUTE_SQUELCH, false);
    muteOn(MUTE_TEMP, mute, true);
    transitionMute = mute;
#ifdef ATS_LOCAL_FM_DIAG
    if(!mute) sampleReceiver("playing");
#endif
  }
  if(!mute && (!labAudio.measured || millis() - labLastQualityAt >= 300))
  {
#ifdef ATS_LOCAL_FM_DIAG
    if(labAudio.measured && labTrace.count < labTrace.samples.size() - 1) sampleReceiver("running");
#endif
    const bool audioMuted = volume == 0 || muteOn(MUTE_MAIN) || muteOn(MUTE_TEMP);
    if(labUseOirt) {
      const auto reply = rx.readFmStatus(FM_RSQ_STATUS);
      if(!reply.valid()) {
        labAudio = {};
        labFailure = State::LabTunerError;
        stop();
        return;
      }
      labAudio = {true, audioMuted, reply.bytes[4], reply.bytes[5]};
    } else {
      rx.getCurrentReceivedSignalQuality();
      labAudio = {true, audioMuted, rx.getCurrentRSSI(), rx.getCurrentSNR()};
    }
    labLastQualityAt = millis();
  }
}

bool stopForPower()
{
  stop();
  const auto deadline = millis() + 100;
  while(radioOwned.load() && !fmOutput.done() && int32_t(deadline - millis()) > 0) delay(1);
  return !radioOwned.load() || fmOutput.done();
}
#endif

static void copyMetadata(char* output, unsigned size, const char* value)
{
  if(!size) return;
  std::lock_guard<std::mutex> lock(stationMutex);
  const auto count = std::min<std::size_t>(size - 1, std::strlen(value));
  std::memcpy(output, value, count);
  output[count] = '\0';
}

void copyStationName(char* name, unsigned size) { copyMetadata(name, size, stationName.data()); }
void copyStreamTitle(char* title, unsigned size) { copyMetadata(title, size, streamTitle.data()); }

const char* description(bool czech)
{
  if(running.load() && canceled.requested()) return czech ? "Zastavuji" : "Stopping";
  switch(state.load())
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
    case State::Network: return czech ? "Chyba site/TLS" : "Network/TLS error";
    case State::HttpStatus: return czech ? "Chyba odpovedi" : "HTTP response error";
    case State::Format: return czech ? "Chyba formatu" : "Invalid stream";
    case State::LabChannel: return czech ? "Prepnete do FM" : "Switch to FM";
    case State::LabOccupied: return czech ? "Kanal obsazen" : "Channel occupied";
    case State::LabTuneFailed: return czech ? "Ladeni nepotvrzeno" : "Tune not confirmed";
    case State::LabOutput: return czech ? "Chyba Local FM" : "Local FM error";
    case State::LabDrop: return czech ? "Vypadek Local FM" : "Local FM underrun";
    case State::LabPlaying: return czech ? "Hraje Local FM" : "Local FM playing";
    case State::LabFinished: return czech ? "Local FM dohralo" : "Local FM finished";
    case State::LabRestoreFailed: return czech ? "Obnova ladeni selhala" : "Could not retune back";
    case State::LabTunerError: return czech ? "Chyba cteni tuneru" : "Tuner read error";
  }
  return "";
}

} // namespace internetRadio

#endif
