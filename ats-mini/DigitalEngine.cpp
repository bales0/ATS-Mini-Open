#ifdef ATS_ADC1_MOD

#include <Arduino.h>
#include <AtsOpenDsp.h>
#include <esp_adc/adc_continuous.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <sys/time.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include "Digital.h"
#include "DigitalEngine.h"
#include "HardwareProfile.h"

namespace digital {
namespace {

constexpr int InputRate = 48000;
constexpr int Rate = ats::Ft8Decoder::sampleRate;
static_assert(Rate == RecordingRate);
constexpr int FrameBytes = 512;
constexpr int DmaPoolBytes = 8192;
constexpr int FrameSamples = FrameBytes / SOC_ADC_DIGI_RESULT_BYTES;
constexpr int64_t Microseconds = 1000000;
constexpr int64_t NoUtc = 0;
constexpr int FftSize = 512;
constexpr int WindowBuffers = 2;
constexpr int StreamBuffers = 8;
constexpr size_t StreamSamples = 3840;
constexpr int TextWindowSamples = 4 * Rate;
constexpr size_t ImageWindowSamples = Rate / 8;
static_assert(ats::SstvWidth == 2 * ImagePreviewWidth);
constexpr int TextLookBehind = 2 * Rate;
constexpr int TextLookAhead = Rate;
constexpr int TextOverlap = TextLookBehind + TextLookAhead;
constexpr uint32_t RfSettleMs = 150;
constexpr adc_channel_t AudioChannel = ADC_CHANNEL_3; // GPIO4

struct Window {
  uint8_t index;
  uint32_t generation;
  int64_t utcUs;
  int64_t sampleUs;
  uint32_t sequence;
  size_t size;
  size_t textBegin;
};

struct Session {
  Config config;
  std::atomic<bool> requested{false};
  std::atomic<bool> capturing{false};
  std::atomic<bool> decoding{false};
  std::atomic<bool> haveClock{false};
  std::atomic<bool> rfBusy{false};
  std::atomic<bool> adcFault{false};
  std::atomic<uint32_t> generation{0};
  std::atomic<uint32_t> settleSince{0};
  std::array<int16_t *, StreamBuffers> buffers{};
  std::array<std::atomic<bool>, StreamBuffers> owned{};
  int bufferCount = 0;
  QueueHandle_t windows = nullptr;
  QueueHandle_t stamps = nullptr;
  bool adcOverflow = false;
};

Session session;
portMUX_TYPE irqLock = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE snapshotLock = portMUX_INITIALIZER_UNLOCKED;
Snapshot output{};
uint8_t historyWrite;
struct ImageReception {
  std::shared_ptr<ReceivedImage> image;
  std::shared_ptr<const ReceivedImage> saved;
  ImageInfo info{};
};
std::mutex imageMutex;
ImageReception sstv, wefax;
std::mutex recordingMutex;
std::shared_ptr<Recording> activeRecording;
std::shared_ptr<const Recording> readyRecording;
std::atomic<bool> recordingRequested{false};
uint32_t recordingId = 0;

void sealRecordingLocked(bool interrupted) {
  if(activeRecording->samples) {
    activeRecording->interrupted = interrupted;
    readyRecording = std::move(activeRecording);
  } else {
    activeRecording.reset();
  }
  recordingRequested = false;
}

void interruptRecording() {
  if(!recordingRequested) return;
  const std::lock_guard<std::mutex> guard(recordingMutex);
  if(activeRecording) sealRecordingLocked(true);
}

void recordFrame(const int16_t *samples, size_t count, int64_t firstUs, int64_t firstUtc, int64_t lastUs,
                 uint32_t generation) {
  if(!count) return;
  const std::lock_guard<std::mutex> guard(recordingMutex);
  if(!activeRecording || generation != session.generation || !session.requested) return;
  auto &record = *activeRecording;
  if(!record.samples) {
    record.firstSampleUs = firstUs;
    record.firstUtcUs = firstUtc;
  }
  const size_t copied = std::min(count, record.capacity - record.samples);
  memcpy(record.pcm.get() + record.samples, samples, copied * sizeof(*samples));
  for(size_t i = 0; i < copied; ++i) {
    const int value = samples[i];
    record.power += uint64_t(value * value);
    record.peak = std::max(record.peak, unsigned(std::abs(value)));
  }
  record.samples += copied;
  record.lastSampleUs = lastUs - int64_t(count - copied) * Microseconds / Rate;
  if(record.samples == record.capacity) sealRecordingLocked(false);
}

ImageReception &imageReception(Mode mode) {
  return mode == Mode::Wefax ? wefax : sstv;
}

void interruptImageLocked(Mode mode) {
  auto &reception = imageReception(mode);
  auto &info = reception.info;
  if(!info.limit || info.complete || info.interrupted) return;
  info.interrupted = true;
  if(mode == Mode::Sstv && info.rows) {
    info.partial = true;
    reception.image->height = info.rows;
    reception.image->partial = true;
    reception.saved = reception.image;
  }
}

void interruptImage(Mode mode) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  interruptImageLocked(mode);
}

bool currentImageWindow(uint32_t generation) {
  return session.requested && generation == session.generation;
}

void beginImage(Mode mode, uint32_t generation, unsigned vis, unsigned width, unsigned limit, bool partial = false) {
  if(!currentImageWindow(generation)) return;
  auto next = std::make_shared<ReceivedImage>();
  next->width = width;
  constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  if(mode == Mode::Wefax)
    next->gray.reset(static_cast<uint8_t *>(heap_caps_malloc(width * limit, caps)));
  else
    next->color.reset(static_cast<uint16_t *>(heap_caps_malloc(width * limit * sizeof(uint16_t), caps)));
  if(!next->gray && !next->color) throw std::bad_alloc();

  const std::lock_guard<std::mutex> guard(imageMutex);
  if(!currentImageWindow(generation)) return;
  auto &reception = imageReception(mode);
  reception.image = std::move(next);
  reception.info = {reception.info.serial + 1, vis, 0, limit, false, false, partial, 0};
}

void completeImage(ImageReception &reception) {
  auto &info = reception.info;
  if(!reception.image || !info.rows || info.interrupted || info.complete) return;
  reception.image->height = info.rows;
  reception.image->partial = info.partial;
  reception.saved = reception.image;
  info.complete = true;
}

void publishSstv(void *context, ats::SstvEvent event, unsigned vis, unsigned row, const uint8_t *rgb) {
  const uint32_t generation = *static_cast<const uint32_t *>(context);
  if(event == ats::SstvEvent::Started || event == ats::SstvEvent::StartedPartial) {
    beginImage(Mode::Sstv, generation, vis, ats::SstvWidth, ats::sstvHeight(vis),
               event == ats::SstvEvent::StartedPartial);
    return;
  }
  const std::lock_guard<std::mutex> guard(imageMutex);
  auto &info = sstv.info;
  if(!currentImageWindow(generation) || !sstv.image || info.vis != vis || info.interrupted || info.complete) return;
  if(event == ats::SstvEvent::Interrupted) {
    interruptImageLocked(Mode::Sstv);
    return;
  }
  if(row != info.rows || row >= info.limit) return;
  auto *pixels = sstv.image->color.get() + row * ats::SstvWidth;
  if(event == ats::SstvEvent::MissingRow) {
    std::fill_n(pixels, ats::SstvWidth, uint16_t(0));
    ++info.missing;
    info.partial = true;
  } else {
    for(unsigned x = 0; x < ats::SstvWidth; ++x) {
      const auto *color = rgb + 3 * x;
      pixels[x] = uint16_t((color[0] & 0xf8) << 8 | (color[1] & 0xfc) << 3 | color[2] >> 3);
    }
  }
  if(++info.rows == info.limit) completeImage(sstv);
}

void publishWefax(void *context, ats::WefaxEvent event, unsigned row, const uint8_t *gray) {
  const uint32_t generation = *static_cast<const uint32_t *>(context);
  if(event == ats::WefaxEvent::Started) {
    beginImage(Mode::Wefax, generation, 0, ats::WefaxWidth, ats::WefaxMaxRows);
    return;
  }
  const std::lock_guard<std::mutex> guard(imageMutex);
  auto &info = wefax.info;
  if(!currentImageWindow(generation) || !wefax.image || info.interrupted || info.complete) return;
  if(event == ats::WefaxEvent::Finished) {
    completeImage(wefax);
    session.requested = false;
  } else if(row == info.rows && row < info.limit) {
    memcpy(wefax.image->gray.get() + row * ats::WefaxWidth, gray, ats::WefaxWidth);
    ++info.rows;
  }
}

int64_t slotDuration(Mode mode) {
  if(mode == Mode::Ft8) return 15000000;
  return mode == Mode::Ft4 ? 7500000 : 3750000;
}

bool isTextWindow(Mode mode) { return !isFt(mode) && !isImage(mode) && mode != Mode::Dtmf; }

size_t windowSize(Mode mode) {
  if(isFt(mode) || mode == Mode::Dtmf) return StreamSamples;
  if(isImage(mode)) return ImageWindowSamples;
  return mode == Mode::Spectrum ? 0 : TextWindowSamples + TextOverlap;
}

void setState(State state) {
  portENTER_CRITICAL(&snapshotLock);
  if(state == State::Idle || state == State::Error || session.requested) output.state = state;
  if(state == State::Error) output.spectrumValid = false;
  portEXIT_CRITICAL(&snapshotLock);
}

void reportGap(State state) {
  ++session.generation;
  interruptRecording();
  if(isImage(session.config.mode)) interruptImage(session.config.mode);
  portENTER_CRITICAL(&snapshotLock);
  ++output.gaps;
  output.state = state;
  output.spectrumValid = false;
  memset(output.waterfall, 0, sizeof(output.waterfall));
  portEXIT_CRITICAL(&snapshotLock);
}

bool IRAM_ATTR frameDone(adc_continuous_handle_t, const adc_continuous_evt_data_t *, void *) {
  const int64_t stamp = esp_timer_get_time();
  BaseType_t woken = pdFALSE;
  if(xQueueSendFromISR(session.stamps, &stamp, &woken) != pdTRUE) {
    portENTER_CRITICAL_ISR(&irqLock);
    session.adcOverflow = true;
    portEXIT_CRITICAL_ISR(&irqLock);
  }
  return woken == pdTRUE;
}

bool IRAM_ATTR poolOverflow(adc_continuous_handle_t, const adc_continuous_evt_data_t *, void *) {
  portENTER_CRITICAL_ISR(&irqLock);
  session.adcOverflow = true;
  portEXIT_CRITICAL_ISR(&irqLock);
  return false;
}

bool takeOverflow() {
  portENTER_CRITICAL(&irqLock);
  const bool overflow = session.adcOverflow;
  session.adcOverflow = false;
  portEXIT_CRITICAL(&irqLock);
  return overflow;
}

esp_err_t initAdc(adc_continuous_handle_t &adc) {
  adc_continuous_handle_cfg_t pool{};
  pool.max_store_buf_size = DmaPoolBytes;
  pool.conv_frame_size = FrameBytes;
  esp_err_t error = adc_continuous_new_handle(&pool, &adc);
  if(error != ESP_OK) return error;

  adc_digi_pattern_config_t channel{};
  channel.atten = ADC_ATTEN_DB_6;
  channel.channel = AudioChannel;
  channel.unit = ADC_UNIT_1;
  channel.bit_width = ADC_BITWIDTH_12;
  adc_continuous_config_t config{};
  config.pattern_num = 1;
  config.adc_pattern = &channel;
  config.sample_freq_hz = InputRate;
  config.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  config.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
  adc_continuous_evt_cbs_t callbacks{};
  callbacks.on_conv_done = frameDone;
  callbacks.on_pool_ovf = poolOverflow;
  error = adc_continuous_config(adc, &config);
  if(error == ESP_OK) error = adc_continuous_register_event_callbacks(adc, &callbacks, nullptr);
  return error;
}

struct Spectrum {
  const int refreshSamples = Rate / session.config.waterfallRate;
  const float range = session.config.waterfallRange;
  kiss_fftr_cfg fft = kiss_fftr_alloc(FftSize, 0, nullptr, nullptr);
  std::array<float, FftSize> input{};
  std::array<float, FftSize> hann{};
  std::array<kiss_fft_cpx, FftSize / 2 + 1> bins{};
  int phase = 0;
  float powerSum = 0;
  uint16_t rail = 0;
  int64_t centerUs = 0;
  int64_t centerUtc = NoUtc;

  Spectrum() {
    for(size_t i = 0; i < hann.size(); ++i)
      hann[i] = 0.5f - 0.5f * cosf(2.0f * float(M_PI) * i / FftSize);
  }
  ~Spectrum() { free(fft); }
  void reset() { phase = rail = 0; powerSum = 0; }

  void push(int16_t value, int64_t sampleUs, int64_t utcUs, uint32_t generation) {
    const float normalized = value * (1.0f / 32768);
    powerSum += normalized * normalized;
    if(phase < FftSize) input[phase] = normalized * hann[phase];
    if(phase == FftSize / 2) { centerUs = sampleUs; centerUtc = utcUs; }
    ++phase;
    if(phase < refreshSamples) return;
    kiss_fftr(fft, input.data(), bins.data());
    uint8_t row[SpectrumBins];
    for(int i = 0; i < SpectrumBins; ++i) {
      const auto &bin = bins[i];
      const float power = (bin.r * bin.r + bin.i * bin.i) * (16.0f / (FftSize * FftSize));
      const float db = 10.0f * log10f(std::max(power, 1e-10f));
      row[i] = uint8_t(std::clamp((db + range) * (255.0f / range), 0.0f, 255.0f));
    }
    const float rmsDbfs = 10.0f * log10f(std::max(powerSum / phase, 1e-10f));
    portENTER_CRITICAL(&snapshotLock);
    if(session.requested && generation == session.generation) {
      // The top row is the newest FFT. The display reads a bounded snapshot.
      memmove(output.waterfall[1], output.waterfall[0], sizeof(output.waterfall) - sizeof(row));
      memcpy(output.waterfall[0], row, sizeof(row));
      output.rail = rail;
      output.rmsDbfs = rmsDbfs;
      output.spectrumSampleUs = centerUs;
      output.spectrumUtcUs = centerUtc;
      output.spectrumValid = true;
    }
    portEXIT_CRITICAL(&snapshotLock);
    reset();
  }
};

struct Capture {
  const Mode mode = session.config.mode;
  const size_t limit = windowSize(mode);
  ats::PcmDecimator downsample{InputRate};
  size_t count = 0;
  int buffer = -1;
  uint32_t generation = session.generation;
  int64_t windowUtc = NoUtc;
  int64_t windowUs = 0;
  uint32_t sequence = 0;
  float baseline = 2048;
  bool baselineSet = false;
  bool overlap = false;

  void reset() {
    if(buffer >= 0) session.owned[buffer] = false;
    buffer = -1;
    count = 0;
    windowUtc = NoUtc;
    windowUs = 0;
    baselineSet = false;
    overlap = false;
    downsample.reset();
    generation = session.generation;
  }

  int claimBuffer() {
    for(int i = 0; i < session.bufferCount; ++i) {
      if(!session.owned[i]) {
        session.owned[i] = true;
        return i;
      }
    }
    return -1;
  }

  void push(int16_t sample, int64_t sampleUs, int64_t utcUs) {
    if(!limit) return;
    if(!count) {
      windowUtc = utcUs;
      windowUs = sampleUs;
      buffer = claimBuffer();
    }
    if(buffer >= 0) session.buffers[buffer][count] = sample;
    const bool text = isTextWindow(mode);
    const size_t size = text && !overlap ? limit - TextLookBehind : limit;
    if(++count != size) return;

    const Window window{uint8_t(buffer), generation, windowUtc, windowUs, sequence++, size,
                        overlap ? size_t(TextLookBehind) : 0};
    int nextBuffer = text && buffer >= 0 ? claimBuffer() : -1;
    if(nextBuffer >= 0) memcpy(session.buffers[nextBuffer], session.buffers[buffer] + size - TextOverlap,
                               TextOverlap * sizeof(sample));
    const bool delivered = buffer >= 0 && xQueueSend(session.windows, &window, 0) == pdTRUE;
    if(!delivered) {
      if(buffer >= 0) session.owned[buffer] = false;
      if(nextBuffer >= 0) session.owned[nextBuffer] = false;
      nextBuffer = -1;
    }
    if(!delivered || (text && nextBuffer < 0)) {
      portENTER_CRITICAL(&snapshotLock);
      ++output.skipped;
      output.state = State::Busy;
      portEXIT_CRITICAL(&snapshotLock);
      if(isImage(mode)) reportGap(State::Busy);
    }
    buffer = nextBuffer;
    overlap = buffer >= 0;
    count = overlap ? TextOverlap : 0;
    if(overlap) {
      constexpr int64_t textStep = int64_t(TextWindowSamples) * Microseconds / Rate;
      windowUs += textStep;
      if(windowUtc) windowUtc += textStep;
    }
  }
};

int64_t utcOffset() {
  timeval tv{};
  gettimeofday(&tv, nullptr);
  return int64_t(tv.tv_sec) * Microseconds + tv.tv_usec - esp_timer_get_time();
}

void captureTask(void *) {
  Capture capture;
  auto spectrum = std::unique_ptr<Spectrum>(new(std::nothrow) Spectrum);
  adc_continuous_handle_t adc = nullptr;
  esp_err_t error = spectrum && spectrum->fft ? initAdc(adc) : ESP_ERR_NO_MEM;
  bool started = false;
  int64_t offset = 0;
  int64_t lastStamp = 0;
  int64_t lastClockCheck = 0;
  unsigned emptyReads = 0;
  unsigned framesUntilStackCheck = 375;
  bool wasPaused = false;
  if(error == ESP_OK && session.requested) {
    error = adc_continuous_start(adc);
    started = error == ESP_OK;
  }
  while(started && session.requested) {
    alignas(adc_digi_output_data_t) uint8_t frame[FrameBytes];
    uint32_t bytes = 0;
    error = adc_continuous_read(adc, frame, sizeof(frame), &bytes, 30);
    if(error == ESP_ERR_TIMEOUT && !takeOverflow() && ++emptyReads < 4) continue;
    int64_t stamp = 0;
    if(error != ESP_OK || bytes != FrameBytes ||
       xQueueReceive(session.stamps, &stamp, 0) != pdTRUE || takeOverflow()) {
      reportGap(State::Gap);
      capture.reset();
      spectrum->reset();
      error = adc_continuous_stop(adc);
      if(error != ESP_OK) break;
      started = false;
      xQueueReset(session.stamps);
      takeOverflow();
      error = adc_continuous_flush_pool(adc);
      if(error != ESP_OK || !session.requested) break;
      if(emptyReads >= 4) { error = ESP_ERR_TIMEOUT; break; }
      error = adc_continuous_start(adc);
      started = error == ESP_OK;
      lastStamp = 0;
      continue;
    }
    emptyReads = 0;
    if(--framesUntilStackCheck == 0) {
      const auto remaining = uxTaskGetStackHighWaterMark(nullptr);
      portENTER_CRITICAL(&snapshotLock);
      output.adcStackFree = remaining;
      portEXIT_CRITICAL(&snapshotLock);
      framesUntilStackCheck = 375;
    }
    // Recovery after a missed DMA timestamp or after a scheduling break.
    if(lastStamp && (stamp <= lastStamp || stamp - lastStamp >= 12000)) reportGap(State::Gap);
    lastStamp = stamp;
    const bool paused = session.rfBusy || uint32_t(millis() - session.settleSince) < RfSettleMs;
    if(session.haveClock) {
      if(!offset || stamp - lastClockCheck > 100000) {
        offset = utcOffset();
        lastClockCheck = stamp;
      }
    } else if(offset) {
      offset = 0;
    }
    if(paused != wasPaused || capture.generation != session.generation) {
      capture.reset();
      spectrum->reset();
    }
    wasPaused = paused;
    if(paused) continue;
    State receiving = State::Receiving;
    if(isFt(capture.mode) && session.config.timeSync == TimeSync::Utc && !offset) receiving = State::WaitingUtc;
    setState(receiving);
    int16_t pcm[FrameSamples];
    uint16_t rail = 0;
    bool valid = true;
    for(int i = 0; i < FrameSamples; ++i) {
      adc_digi_output_data_t data;
      memcpy(&data, frame + i * SOC_ADC_DIGI_RESULT_BYTES, sizeof(data));
      if(data.type2.unit != ADC_UNIT_1 || data.type2.channel != AudioChannel) {
        valid = false;
        break;
      }
      const int raw = data.type2.data;
      rail += raw == 0 || raw == 4095;
      if(!capture.baselineSet) { capture.baseline = raw; capture.baselineSet = true; }
      capture.baseline += (raw - capture.baseline) * (1.0f / 512);
      pcm[i] = int16_t(std::clamp((raw - capture.baseline) * 16.0f, -32768.0f, 32767.0f));
    }
    if(!valid) { reportGap(State::Gap); continue; }
    spectrum->rail += rail;
    const bool record = recordingRequested;
    int16_t recorded[FrameSamples * Rate / InputRate + 1];
    size_t recordedCount = 0;
    int64_t firstRecordUs = 0, firstRecordUtc = 0, lastRecordUs = 0;
    for(int i = 0; i < FrameSamples; ++i) {
      const auto sample = capture.downsample.push(pcm[i]);
      if(!sample) continue;
      const int64_t lag = (FrameSamples - 1 - i + ats::PcmDecimator::delay) * Microseconds / InputRate;
      const int64_t sampleUs = stamp - lag;
      const int64_t utcUs = offset ? sampleUs + offset : NoUtc;
      if(record) {
        if(!recordedCount) {
          firstRecordUs = sampleUs;
          firstRecordUtc = utcUs;
        }
        recorded[recordedCount++] = *sample;
        lastRecordUs = sampleUs;
      }
      capture.push(*sample, sampleUs, utcUs);
      spectrum->push(*sample, sampleUs, utcUs, capture.generation);
    }
    if(record) recordFrame(recorded, recordedCount, firstRecordUs, firstRecordUtc, lastRecordUs, capture.generation);
  }
  capture.reset();
  if(started && adc_continuous_stop(adc) != ESP_OK) error = ESP_ERR_INVALID_STATE;
  if(adc && adc_continuous_deinit(adc) != ESP_OK) {
    session.adcFault = true; // Keep callback storage alive until reset.
    error = ESP_ERR_INVALID_STATE;
  }
  const bool failed = session.requested && error != ESP_OK;
  session.requested = false;
  interruptRecording();
  if(failed) {
    if(isImage(capture.mode)) interruptImage(capture.mode);
    setState(State::Error);
  }
  spectrum.reset();
  session.capturing = false;
  vTaskDelete(nullptr);
}

void publish(const Window &window, float hz, float dt, float snrDb, float metric, const std::string &text,
             int64_t signalUs = 0) {
  if(text.empty()) return;
  size_t pos = 0;
  do {
    Result result{window.utcUs, hz, dt, snrDb, metric, {}, signalUs};
    size_t written = 0;
    const size_t width = isFt(session.config.mode) ? sizeof(result.text) - 1 : 47;
    while(pos < text.size() && written < width) {
      const unsigned char value = text[pos++];
      result.text[written++] = value >= 32 && value < 127 ? value : ' ';
    }
    portENTER_CRITICAL(&snapshotLock);
    if(session.requested && window.generation == session.generation) {
      bool duplicate = false;
      if(signalUs) {
        for(unsigned i = 0; i < output.count; ++i) {
          const auto &previous = output.history[(historyWrite + HistoryRows - 1 - i) % HistoryRows];
          if(std::abs(previous.signalUs - signalUs) < 400000 && std::abs(previous.hz - hz) < 18 &&
             strcmp(previous.text, result.text) == 0) {
            duplicate = true;
            break;
          }
        }
      }
      if(!duplicate) {
        output.history[historyWrite] = result;
        historyWrite = (historyWrite + 1) % HistoryRows;
        if(output.count < HistoryRows) ++output.count;
      }
    }
    portEXIT_CRITICAL(&snapshotLock);
  } while(pos < text.size());
}

struct NavtexFramer {
  bool figures = false;
  bool accepted = false;
  std::string pending;

  std::string consume(std::string_view text, const Config &cfg) {
    std::string output;
    for(char ch : text) {
      pending += ch;
      if(pending.size() == 9 && pending.compare(0, 5, "ZCZC ") == 0 &&
         pending[5] >= 'A' && pending[5] <= 'Z' && pending[6] >= 'A' && pending[6] <= 'Z' &&
         pending[7] >= '0' && pending[7] <= '9' && pending[8] >= '0' && pending[8] <= '9') {
        accepted = (!cfg.navtexStation || pending[5] == cfg.navtexStation) &&
                   (!cfg.navtexSubject || pending[6] == cfg.navtexSubject);
        if(accepted) output += pending;
        pending.clear();
      } else if(pending.size() >= 5 &&
                (pending.compare(pending.size() - 5, 5, "\rNNNN") == 0 ||
                 pending.compare(pending.size() - 5, 5, "\nNNNN") == 0)) {
        if(accepted) output += pending;
        accepted = false;
        pending.clear();
      } else if(pending.size() == 9) {
        if(accepted) output += pending.front();
        pending.erase(0, 1);
      }
    }
    return output;
  }
};

void decodeFt(const Window &window, ats::Ft8Decoder &ft, bool continuous) {
  const Config &cfg = session.config;
  if(!continuous) ft.reset();
  const bool ft8 = cfg.mode == Mode::Ft8;
  const bool ft2 = cfg.mode == Mode::Ft2;
  const int64_t period = slotDuration(cfg.mode);
  const int64_t analysisDelay = ft8 ? 160000 : ft2 ? 24000 : 48000;
  const int64_t nominalStart = ft2 ? 0 : 500000;
  const int64_t maxDt = ft8 ? 1400000 : ft2 ? 400000 : 800000;
  const int64_t utcCorrection = window.utcUs ? window.utcUs - window.sampleUs : 0;
  const bool useUtc = window.utcUs && cfg.timeSync != TimeSync::Signal;
  const bool search = useUtc || cfg.timeSync != TimeSync::Utc;
  const auto depth = cfg.depth == Depth::Fast ? ats::FtDepth::Fast :
                     cfg.depth == Depth::Deep ? ats::FtDepth::Deep : ats::FtDepth::Normal;
  const auto *pcm = session.buffers[window.index];
  for(size_t pos = 0; pos < window.size;) {
    const auto count = std::min(ft.samplesUntilSearch(), window.size - pos);
    const int64_t origin = window.sampleUs +
        (int64_t(pos) - int64_t(ft.bufferedSamples())) * Microseconds / Rate;
    ft.append(pcm + pos, count);
    pos += count;
    if(ft.samplesUntilSearch()) continue;
    for(const auto &message : ft.search(depth, search)) {
      const auto signalUs = origin + int64_t(std::llround(message.offsetSeconds * Microseconds)) - analysisDelay;
      Window result = window;
      result.utcUs = 0;
      float dt = NAN;
      if(useUtc) {
        const int64_t utcStart = signalUs + utcCorrection - nominalStart;
        const int64_t slot = (utcStart + period / 2) / period * period;
        const int64_t error = utcStart - slot;
        if(std::abs(error) <= maxDt) {
          result.utcUs = slot;
          dt = float(error) / Microseconds;
        }
      }
      if(cfg.timeSync != TimeSync::Utc || result.utcUs)
        publish(result, message.audioHz, dt, message.snrDb, message.syncScore, message.text, signalUs);
    }
  }
}

void decodeWindow(const Window &window, bool &rttyFigures, NavtexFramer &navtex) {
  const Config &cfg = session.config;
  const ats::AudioView view{session.buffers[window.index], window.size, Rate};
  ats::TextDecode message;
  const ats::TextRange textRange{window.textBegin, window.textBegin + TextWindowSamples};
  if(!window.textBegin) rttyFigures = false;
  switch(cfg.mode) {
    case Mode::Cw:
      message = ats::decodeCw(view, cfg.cwTone, cfg.cwWpm, textRange);
      break;
    case Mode::Rtty:
    case Mode::RttyDwd: {
      const bool dwd = cfg.mode == Mode::RttyDwd;
      constexpr float bauds[] = {45.454545f, 50.0f, 75.0f, 100.0f};
      const float mark = cfg.mark;
      const float space = cfg.mark + (dwd ? 450 : cfg.shift);
      const float baud = dwd ? 50.0f : bauds[cfg.baud];
      message = ats::decodeRtty(view, cfg.reverse ? space : mark, cfg.reverse ? mark : space, baud, cfg.afc,
                                textRange, &rttyFigures);
      break;
    }
    case Mode::Navtex: {
      if(!window.textBegin) navtex = {};
      const float mark = cfg.navtexMark;
      const float space = mark - 170;
      message = ats::decodeNavtexBlock(view, cfg.navtexReverse ? space : mark, cfg.navtexReverse ? mark : space,
                                       textRange, navtex.figures);
      if(message.text.empty()) navtex = {};
      else message.text = navtex.consume(message.text, cfg);
      break;
    }
    case Mode::Psk31:
    case Mode::Psk63:
    case Mode::Psk125:
      message = ats::decodePsk(view, cfg.pskTone, cfg.mode == Mode::Psk31 ? 31.25 :
                               cfg.mode == Mode::Psk63 ? 62.5 : 125.0, textRange);
      break;
    default:
      return;
  }
  publish(window, message.toneHz, 0.0f, NAN, message.speed, message.text);
}

void decoderTask(void *) {
  std::unique_ptr<ats::Ft8Decoder> ft;
  std::unique_ptr<ats::DtmfDecoder> dtmf;
  bool rttyFigures = false;
  NavtexFramer navtex;
  std::unique_ptr<ats::SstvStream> sstvDecoder;
  std::unique_ptr<ats::WefaxStream> faxDecoder;
  uint32_t imageGeneration = session.generation;
  const auto &cfg = session.config;
  uint32_t previousSequence = 0, previousGeneration = 0;
  bool havePrevious = false;
  try {
    if(isFt(cfg.mode)) {
      const auto protocol = cfg.mode == Mode::Ft8 ? ats::FtProtocol::Ft8 :
                            cfg.mode == Mode::Ft4 ? ats::FtProtocol::Ft4 : ats::FtProtocol::Ft2;
      ft = std::make_unique<ats::Ft8Decoder>(protocol);
    } else if(cfg.mode == Mode::Dtmf) {
      dtmf = std::make_unique<ats::DtmfDecoder>(Rate);
    } else if(cfg.mode == Mode::Sstv) {
      sstvDecoder = std::make_unique<ats::SstvStream>(Rate, publishSstv, &imageGeneration,
                                                     cfg.sstvMidFrameVis, cfg.sstvAfc);
    } else if(cfg.mode == Mode::Wefax) {
      faxDecoder = std::make_unique<ats::WefaxStream>(Rate, cfg.faxLpm, cfg.faxSlant * 0.1, cfg.faxReverse,
                                                     cfg.faxAutoPhase, publishWefax, &imageGeneration);
    }
  } catch(const std::exception &) {
    session.requested = false;
    setState(State::Error);
  }
  while(session.requested) {
    Window window{};
    if(xQueueReceive(session.windows, &window, pdMS_TO_TICKS(40)) != pdTRUE) continue;
    if(session.requested && window.generation == session.generation) {
      const int64_t started = esp_timer_get_time();
      try {
        const bool continuous = havePrevious && previousGeneration == window.generation &&
                                previousSequence + 1 == window.sequence;
        previousGeneration = window.generation;
        previousSequence = window.sequence;
        havePrevious = true;
        if(ft) {
          decodeFt(window, *ft, continuous);
        } else if(dtmf) {
          if(!continuous) dtmf->reset();
          const ats::AudioView audio{session.buffers[window.index], window.size, Rate};
          publish(window, NAN, NAN, NAN, NAN, dtmf->push(audio));
        } else if(isImage(cfg.mode)) {
          if(imageGeneration != window.generation) {
            if(sstvDecoder) sstvDecoder->reset();
            else faxDecoder->reset();
            imageGeneration = window.generation;
          }
          if(sstvDecoder) sstvDecoder->push(session.buffers[window.index], window.size);
          else faxDecoder->push(session.buffers[window.index], window.size);
        } else {
          decodeWindow(window, rttyFigures, navtex);
        }
      } catch(const std::exception &) {
        session.requested = false;
        if(isImage(cfg.mode)) interruptImage(cfg.mode);
        setState(State::Error);
      }
      const auto remaining = uxTaskGetStackHighWaterMark(nullptr);
      const uint32_t elapsed = esp_timer_get_time() - started;
      portENTER_CRITICAL(&snapshotLock);
      output.maxDecodeUs = std::max(output.maxDecodeUs, elapsed);
      output.decoderStackFree = remaining;
      portEXIT_CRITICAL(&snapshotLock);
    }
    session.owned[window.index] = false;
    vTaskDelay(1);
  }
  faxDecoder.reset();
  sstvDecoder.reset();
  dtmf.reset();
  ft.reset();
  session.decoding = false;
  vTaskDelete(nullptr);
}

void clearResources() {
  if(session.windows) { vQueueDelete(session.windows); session.windows = nullptr; }
  if(session.stamps) { vQueueDelete(session.stamps); session.stamps = nullptr; }
  for(auto &buffer : session.buffers) { free(buffer); buffer = nullptr; }
}

} // namespace

ImageInfo imageInfo(Mode mode) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  return imageReception(mode).info;
}

bool imagePreviewRow(Mode mode, uint32_t serial, unsigned row, uint16_t *pixels) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  const auto &reception = imageReception(mode);
  const auto &image = reception.image;
  if(!image || serial != reception.info.serial || row >= reception.info.rows) return false;
  const unsigned offset = row * image->width;
  for(unsigned x = 0; x < ImagePreviewWidth; ++x) {
    const unsigned source = offset + x * image->width / ImagePreviewWidth;
    if(image->gray) {
      const auto value = image->gray.get()[source];
      pixels[x] = uint16_t((value & 0xf8) << 8 | (value & 0xfc) << 3 | value >> 3);
    } else {
      pixels[x] = image->color.get()[source];
    }
  }
  return true;
}

std::shared_ptr<const ReceivedImage> exportImage(Mode mode) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  return imageReception(mode).saved;
}

void finishWefax() {
  const std::lock_guard<std::mutex> guard(imageMutex);
  if(session.requested && session.config.mode == Mode::Wefax) completeImage(wefax);
}

RecordStart startRecording(unsigned seconds, uint32_t frequencyHz, uint8_t receiverMode) {
  if(!seconds || seconds > MaxRecordingSeconds) return RecordStart::InvalidDuration;
  if(!session.requested) return RecordStart::Inactive;
  const std::lock_guard<std::mutex> guard(recordingMutex);
  if(!session.requested) return RecordStart::Inactive;
  if(activeRecording || (readyRecording && readyRecording.use_count() > 1)) return RecordStart::Busy;
  std::shared_ptr<Recording> next;
  try {
    next = std::make_shared<Recording>();
  } catch(const std::bad_alloc &) {
    return RecordStart::NoMemory;
  }
  next->capacity = seconds * Rate;
  next->pcm.reset(static_cast<int16_t *>(heap_caps_malloc(next->capacity * sizeof(int16_t),
                                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  if(!next->pcm) return RecordStart::NoMemory;
  next->id = ++recordingId;
  next->frequencyHz = frequencyHz;
  next->receiverMode = receiverMode;
  readyRecording.reset();
  activeRecording = std::move(next);
  recordingRequested = true;
  return RecordStart::Started;
}

std::shared_ptr<const Recording> lastRecording() {
  const std::lock_guard<std::mutex> guard(recordingMutex);
  return readyRecording;
}

bool start(const Config &config) {
  if(!usesAdc1Audio()) return false;
  if(session.adcFault || session.capturing || session.decoding || session.requested || config.mode == Mode::Back) return false;
  clearResources();
  session.config = config;
  session.settleSince = millis();
  session.rfBusy = false;
  takeOverflow();
  session.stamps = xQueueCreate(32, sizeof(int64_t));
  const size_t samples = windowSize(config.mode);
  session.bufferCount = isFt(config.mode) || config.mode == Mode::Dtmf ? StreamBuffers : WindowBuffers;
  bool buffersReady = true;
  if(samples) {
    session.windows = xQueueCreate(session.bufferCount, sizeof(Window));
    for(int i = 0; i < session.bufferCount; ++i) {
      session.buffers[i] = static_cast<int16_t *>(heap_caps_malloc(samples * sizeof(int16_t),
                                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if(!session.buffers[i]) {
        buffersReady = false;
        break;
      }
    }
  }
  if(!session.stamps || (samples && (!session.windows || !buffersReady))) {
    clearResources();
    setState(State::Error);
    return false;
  }
  for(auto &owned : session.owned) owned = false;
  if(isImage(config.mode)) {
    const std::lock_guard<std::mutex> guard(imageMutex);
    auto &reception = imageReception(config.mode);
    reception.image.reset();
    if(config.mode == Mode::Wefax) reception.saved.reset();
    reception.info = {reception.info.serial + 1, 0, 0, 0, false, false, false, 0};
  }
  portENTER_CRITICAL(&snapshotLock);
  memset(&output, 0, sizeof(output));
  output.state = State::Starting;
  output.mode = config.mode;
  output.waterfallRange = config.waterfallRange;
  output.rmsDbfs = -100;
  historyWrite = 0;
  portEXIT_CRITICAL(&snapshotLock);
  session.requested = true;
  session.decoding = samples != 0;
  if(session.decoding && xTaskCreatePinnedToCore(decoderTask, "audio-decode", 16384, nullptr, 1, nullptr, 0) != pdPASS) {
    session.requested = session.decoding = false;
    clearResources();
    setState(State::Error);
    return false;
  }
  session.capturing = true;
  if(xTaskCreatePinnedToCore(captureTask, "audio-adc", 6144, nullptr, 3, nullptr, 1) != pdPASS) {
    session.requested = session.capturing = false;
    setState(State::Error);
    return false;
  }
  return true;
}

void stop() {
  session.requested = false;
  interruptRecording();
  if(isImage(session.config.mode)) interruptImage(session.config.mode);
  portENTER_CRITICAL(&snapshotLock);
  output.state = State::Idle;
  output.spectrumValid = false;
  portEXIT_CRITICAL(&snapshotLock);
}

bool running() { return session.requested; }

void poll(bool validUtc) {
  session.haveClock = validUtc;
  if(!session.adcFault && !session.requested && !session.capturing && !session.decoding) clearResources();
}

void invalidate() {
  if(!session.requested) return;
  session.settleSince = millis();
  reportGap(State::Gap);
}

void setRfBusy(bool busy) {
  if(session.rfBusy.exchange(busy) != busy) invalidate();
}

void snapshot(Snapshot &copy) {
  portENTER_CRITICAL(&snapshotLock);
  copy = output;
  copy.head = historyWrite;
  portEXIT_CRITICAL(&snapshotLock);
}

} // namespace digital
#endif
