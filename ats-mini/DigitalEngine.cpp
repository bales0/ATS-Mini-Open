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
#include <bitset>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include "Digital.h"
#include "DigitalEngine.h"
#include "DxFormat.h"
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
constexpr size_t HistorySamples = 8 * Rate;
constexpr size_t HistoryCopySamples = 64;
constexpr size_t FtTailSamples = 9600;
constexpr int FftSize = 512;
constexpr int WindowBuffers = 2;
constexpr int StreamBuffers = 8;
constexpr size_t StreamSamples = 3840;
constexpr size_t CwSamples = Rate / 10;
constexpr size_t ImageWindowSamples = Rate / 8;
constexpr size_t PacketWindowSamples = Rate / 25;
static_assert(ats::SstvWidth == 2 * ImagePreviewWidth);
constexpr uint32_t RfSettleMs = 150;
constexpr adc_channel_t AudioChannel = ADC_CHANNEL_3; // GPIO4

struct Window {
  uint8_t index;
  uint16_t clockRevision;
  uint32_t generation;
  int64_t utcUs;
  int64_t sampleUs;
  uint64_t sampleIndex;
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
  std::atomic<uint16_t> clockRevision{0};
  std::atomic<uint32_t> generation{0};
  std::atomic<uint32_t> dial{0};
  std::atomic<uint16_t> cwUpper{2700};
  std::atomic<uint32_t> cwFocusCommand{0}; // Tone and revision, written by the receiver loop.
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
uint32_t stationSequence;

void reportSignal(uint32_t generation, Signal signal, int64_t sampleUs, int64_t holdUs) {
  const int64_t until = sampleUs + holdUs;
  portENTER_CRITICAL(&snapshotLock);
  if(session.requested && generation == session.generation &&
     (signal == Signal::None || output.signalUntilUs <= sampleUs || signal >= output.signal)) {
    output.signal = signal;
    output.signalUntilUs = signal == Signal::None ? 0 : until;
  }
  portEXIT_CRITICAL(&snapshotLock);
}
struct ImageReception {
  std::shared_ptr<ReceivedImage> image;
  std::shared_ptr<const ReceivedImage> saved;
  ImageInfo info{};
  uint32_t generation = 0;
  bool startedPartial = false;
};
std::mutex imageMutex;
ImageReception sstv, wefax;
std::weak_ptr<const ReceivedImage> retiredSstv;
struct HellReception {
  std::unique_ptr<uint8_t, decltype(&std::free)> columns{nullptr, &std::free};
  std::weak_ptr<const ReceivedImage> download;
  unsigned head = 0, count = 0;
};
HellReception hell;
constexpr unsigned PacketLogCount = 8;
struct PacketLog {
  int64_t monoUs, utcUs;
  unsigned size, addresses;
};
std::mutex packetMutex;
std::unique_ptr<uint8_t, decltype(&std::free)> packetBytes{nullptr, &std::free};
std::array<PacketLog, PacketLogCount> packetLog{};
unsigned packetHead = 0, packetCount = 0;

bool startPackets() {
  const std::lock_guard<std::mutex> guard(packetMutex);
  if(!packetBytes)
    packetBytes.reset(static_cast<uint8_t *>(heap_caps_malloc(PacketLogCount * ats::PacketMaxBytes,
                                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  if(!packetBytes) return false;
  packetHead = packetCount = 0;
  return true;
}

unsigned hellPosition(unsigned behind) {
  return (hell.head + HellWidth - behind) % HellWidth;
}

bool startHell() {
  const std::lock_guard<std::mutex> guard(imageMutex);
  if(!hell.columns)
    hell.columns.reset(static_cast<uint8_t *>(heap_caps_malloc(HellWidth * ats::HellRows,
                                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
  if(!hell.columns) return false;
  hell.head = hell.count = 0;
  return true;
}

void publishHell(void *context, const ats::HellColumn &pixels, bool active) {
  const auto generation = *static_cast<const uint32_t *>(context);
  {
    const std::lock_guard<std::mutex> guard(imageMutex);
    if(!session.requested || generation != session.generation) return;
    memcpy(hell.columns.get() + hell.head * ats::HellRows, pixels.data(), ats::HellRows);
    hell.head = (hell.head + 1) % HellWidth;
    hell.count = std::min(HellWidth, hell.count + 1);
  }
  if(active) reportSignal(generation, Signal::HellTiming, esp_timer_get_time(), 450000);
}
std::bitset<616> sstvMissingRows, sstvUncertainRows;
std::atomic<int> sstvAfcHz{0};
std::atomic<bool> sstvDeepActive{false};
std::bitset<ats::WefaxMaxRows> faxMissingRows;
std::mutex recordingMutex;
std::shared_ptr<Recording> activeRecording;
std::shared_ptr<const Recording> readyRecording;
std::atomic<bool> recordingRequested{false};
uint32_t recordingId = 0;

struct CaptureHistory {
  using Status = ats::PcmRangeStatus;
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  std::atomic<bool> enabled{false};
  int16_t *pcm = nullptr;
  ats::PcmHistory ring{nullptr, HistorySamples};
  uint32_t revision = 0;

  bool allocate(size_t scratchSamples = FtTailSamples) {
    constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    constexpr size_t reserve = MaxRecordingSeconds * Rate * sizeof(int16_t) + 64 * 1024;
    if(heap_caps_get_largest_free_block(caps) < (HistorySamples + scratchSamples) * sizeof(int16_t) + reserve)
      return false;
    auto *storage = static_cast<int16_t *>(heap_caps_malloc(HistorySamples * sizeof(int16_t), caps));
    if(!storage) return false;
    portENTER_CRITICAL(&lock);
    pcm = storage;
    ring = ats::PcmHistory(pcm, HistorySamples);
    ++revision;
    enabled = true;
    portEXIT_CRITICAL(&lock);
    return true;
  }

  void release() {
    portENTER_CRITICAL(&lock);
    enabled = false;
    auto *old = pcm;
    pcm = nullptr;
    ring = ats::PcmHistory(nullptr, HistorySamples);
    ++revision;
    portEXIT_CRITICAL(&lock);
    free(old);
  }

  void append(uint64_t index, uint32_t epoch, const int16_t *samples, size_t count) {
    // A collision can leave a hole in optional history. It cannot stall LIVE.
    if(!count || !portTRY_ENTER_CRITICAL(&lock, 0)) return;
    if(epoch == session.generation) ring.append(index, epoch, samples, count);
    portEXIT_CRITICAL(&lock);
  }

  Status copySegment(uint64_t start, size_t count, uint32_t epoch, int16_t *dst,
                     bool (*cancel)(void *), void *context) {
    if(!dst) return Status::NoMemory;
    if(cancel(context)) return Status::Cancelled;
    const uint64_t end = start + count;
    portENTER_CRITICAL(&lock);
    const auto expectedRevision = revision;
    Status status = ring.status(start, end, epoch);
    portEXIT_CRITICAL(&lock);
    for(size_t copied = 0; status == Status::Ready && copied < count;) {
      if(cancel(context)) return Status::Cancelled;
      const auto step = std::min(HistoryCopySamples, count - copied);
      portENTER_CRITICAL(&lock);
      status = revision == expectedRevision ? ring.copy(start + copied, step, epoch, dst + copied) : Status::NoMemory;
      portEXIT_CRITICAL(&lock);
      copied += step;
    }
    if(status != Status::Ready) return status;
    if(cancel(context)) return Status::Cancelled;
    portENTER_CRITICAL(&lock);
    status = revision == expectedRevision ? ring.status(start, end, epoch) : Status::NoMemory;
    portEXIT_CRITICAL(&lock);
    return status;
  }
};

CaptureHistory history;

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

void recordFrame(const int16_t *samples, size_t count, uint64_t firstIndex, int64_t firstUs, int64_t firstUtc,
                 int64_t lastUs, uint32_t generation) {
  if(!count) return;
  const std::unique_lock<std::mutex> guard(recordingMutex, std::try_to_lock);
  if(!guard || !activeRecording || generation != session.generation || !session.requested) return;
  auto &record = *activeRecording;
  if(record.generation != generation || (record.samples && firstIndex != record.firstSampleIndex + record.samples)) {
    sealRecordingLocked(true);
    return;
  }
  if(!record.samples) {
    record.firstSampleIndex = firstIndex;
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

void saveImage(ImageReception &reception) {
  if(&reception == &sstv && reception.saved != reception.image) retiredSstv = reception.saved;
  reception.saved = reception.image;
}

void interruptImageLocked(Mode mode) {
  auto &reception = imageReception(mode);
  auto &info = reception.info;
  if(!reception.image || !info.limit || info.complete || info.interrupted) return;
  info.interrupted = true;
  if(info.rows) {
    info.partial = true;
    reception.image->height = info.rows;
    reception.image->partial = true;
    reception.image->repaired = info.repaired;
    reception.image->cropped = info.cropped;
    saveImage(reception);
  }
}

void interruptImage(Mode mode) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  interruptImageLocked(mode);
}

void interruptImageAtGap(Mode mode, uint32_t generation) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  if(imageReception(mode).generation == generation) interruptImageLocked(mode);
}

bool currentImageWindow(uint32_t generation) {
  return session.requested && generation == session.generation;
}

bool beginImage(Mode mode, uint32_t generation, unsigned vis, unsigned width, unsigned limit, bool partial = false) {
  if(!currentImageWindow(generation)) return false;
  if(mode == Mode::Sstv) {
    const std::lock_guard<std::mutex> guard(imageMutex);
    if(!retiredSstv.expired()) return false;
    if(sstv.image != sstv.saved) {
      sstv.image.reset();
      sstv.info.rows = sstv.info.limit = 0;
    }
  }
  auto next = std::make_shared<ReceivedImage>();
  next->width = width;
  constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  if(mode == Mode::Wefax)
    next->gray.reset(static_cast<uint8_t *>(heap_caps_malloc(width * limit, caps)));
  else {
    const size_t bytes = width * limit * sizeof(uint16_t);
    if(width == ats::SstvWidth || heap_caps_get_largest_free_block(caps) >= bytes + 65536)
      next->color.reset(static_cast<uint16_t *>(heap_caps_malloc(bytes, caps)));
    if(!next->color && width > ats::SstvWidth) {
      next->width = ats::SstvWidth;
      next->color.reset(static_cast<uint16_t *>(heap_caps_malloc(next->width * limit * sizeof(uint16_t), caps)));
    }
  }
  if(!next->gray && !next->color) {
    if(mode == Mode::Sstv) return false;
    throw std::bad_alloc();
  }

  const std::lock_guard<std::mutex> guard(imageMutex);
  if(!currentImageWindow(generation)) return false;
  auto &reception = imageReception(mode);
  reception.generation = generation;
  reception.image = std::move(next);
  reception.startedPartial = partial;
  reception.info = {reception.info.serial + 1, vis, 0, limit, false, false, partial, 0, 0, false};
  if(mode == Mode::Sstv) {
    sstvMissingRows.reset();
    sstvUncertainRows.reset();
  }
  else faxMissingRows.reset();
  return true;
}

void completeImage(ImageReception &reception) {
  auto &info = reception.info;
  if(!reception.image || !info.rows || info.interrupted || info.complete) return;
  reception.image->height = info.rows;
  reception.image->partial = info.partial;
  reception.image->repaired = info.repaired;
  reception.image->cropped = info.cropped;
  saveImage(reception);
  info.complete = true;
}

struct ImageReceptionContext {
  uint32_t generation;
  uint64_t origin = 0;
  int64_t deadline = 0;
  bool accepted = false;

  static bool cancelled(void *context) {
    const auto &state = *static_cast<const ImageReceptionContext *>(context);
    return !currentImageWindow(state.generation) || uxQueueMessagesWaiting(session.windows) != 0 ||
           esp_timer_get_time() >= state.deadline;
  }

  static bool read(void *context, uint64_t sample, size_t count, int16_t *pcm) {
    const auto &state = *static_cast<const ImageReceptionContext *>(context);
    return history.copySegment(state.origin + sample, count, state.generation, pcm,
                               cancelled, context) == CaptureHistory::Status::Ready;
  }
};

void publishSstv(void *context, ats::SstvEvent event, unsigned vis, unsigned row, const uint8_t *rgb,
                 const ats::SstvBlockMask *blocks, const ats::SstvRowUpdate *next) {
  auto &state = *static_cast<ImageReceptionContext *>(context);
  const uint32_t generation = state.generation;
  if(event == ats::SstvEvent::Started || event == ats::SstvEvent::StartedPartial) {
    reportSignal(generation, event == ats::SstvEvent::Started ? Signal::Vis : Signal::Video,
                 esp_timer_get_time(), 1000000);
    state.accepted = beginImage(Mode::Sstv, generation, vis, ats::sstvWidth(vis), ats::sstvHeight(vis),
                                event == ats::SstvEvent::StartedPartial);
    return;
  }
  const std::lock_guard<std::mutex> guard(imageMutex);
  auto &info = sstv.info;
  if(!state.accepted || !currentImageWindow(generation) || !sstv.image ||
     info.vis != vis || info.interrupted || info.complete) return;
  if(event == ats::SstvEvent::Interrupted) {
    reportSignal(generation, Signal::None, 0, 0);
    interruptImageLocked(Mode::Sstv);
    return;
  }
  if(event == ats::SstvEvent::Finished) {
    completeImage(sstv);
    return;
  }
  const auto publishRow = [&](unsigned row, ats::SstvEvent event, const uint8_t *rgb,
                              const ats::SstvBlockMask *blocks) {
    const bool enhancement = event == ats::SstvEvent::EnhancedRow || event == ats::SstvEvent::GrayscaleRow;
    const bool correction = enhancement || event == ats::SstvEvent::RepairedRow || event == ats::SstvEvent::RefinedRow;
    if(row >= info.limit || (correction ? row >= info.rows : row != info.rows)) return;
    if(correction && !enhancement && !sstvMissingRows.test(row) && !sstvUncertainRows.test(row)) return;
    const unsigned width = sstv.image->width;
    auto *pixels = sstv.image->color.get() + row * width;
    if(event == ats::SstvEvent::MissingRow) {
      std::fill_n(pixels, width, uint16_t(0));
      ++info.missing;
      info.partial = true;
      sstvMissingRows.set(row);
    } else {
      reportSignal(generation, Signal::Video, esp_timer_get_time(), 1200000);
      const unsigned sourceWidth = ats::sstvWidth(vis);
      for(unsigned x = 0; x < width; ++x) {
        const auto source = x * sourceWidth / width;
        if(blocks && !blocks->test(source / ats::SstvQualityBlock)) continue;
        const auto *color = rgb + 3 * source;
        pixels[x] = uint16_t((color[0] & 0xf8) << 8 | (color[1] & 0xfc) << 3 | color[2] >> 3);
      }
    }
    if(correction) {
      if(enhancement) {
        if(sstvMissingRows.test(row)) {
          sstvMissingRows.reset(row);
          sstvUncertainRows.set(row);
          --info.missing;
          ++info.uncertain;
        }
        info.grayscale |= event == ats::SstvEvent::GrayscaleRow;
        info.partial |= info.grayscale;
        return;
      }
      if(event == ats::SstvEvent::RefinedRow) return;
      if(sstvMissingRows.test(row)) --info.missing;
      if(sstvUncertainRows.test(row)) --info.uncertain;
      sstvMissingRows.reset(row);
      sstvUncertainRows.reset(row);
      ++info.repaired;
      info.partial = sstv.startedPartial || info.missing || info.uncertain || info.grayscale;
    } else {
      if(event == ats::SstvEvent::UncertainRow) {
        sstvUncertainRows.set(row);
        ++info.uncertain;
        info.partial = true;
      }
      ++info.rows;
    }
  };
  publishRow(row, event, rgb, blocks);
  if(next) publishRow(row + 1, next->event, next->rgb, next->blocks);
}

void publishWefax(void *context, ats::WefaxEvent event, unsigned row, const uint8_t *gray) {
  auto &state = *static_cast<ImageReceptionContext *>(context);
  const uint32_t generation = state.generation;
  if(event == ats::WefaxEvent::AptStart || event == ats::WefaxEvent::Phasing || event == ats::WefaxEvent::Video) {
    const auto signal = event == ats::WefaxEvent::AptStart ? Signal::Apt :
                        event == ats::WefaxEvent::Phasing ? Signal::Phasing : Signal::Video;
    reportSignal(generation, signal,
                 esp_timer_get_time(), 1800000);
    return;
  }
  if(event == ats::WefaxEvent::Started) {
    state.accepted = beginImage(Mode::Wefax, generation, 0, ats::WefaxWidth, ats::WefaxMaxRows, row || !session.config.faxAutoPhase);
    return;
  }
  const std::lock_guard<std::mutex> guard(imageMutex);
  auto &info = wefax.info;
  if(!state.accepted || !currentImageWindow(generation) || !wefax.image || info.interrupted || info.complete) return;
  if(event == ats::WefaxEvent::Finished || event == ats::WefaxEvent::Cropped) {
    info.rows = std::min(info.rows, row);
    info.cropped = event == ats::WefaxEvent::Cropped;
    info.partial |= info.cropped;
    completeImage(wefax);
    session.requested = false;
  } else if((event == ats::WefaxEvent::Row || event == ats::WefaxEvent::MissingRow) &&
            row == info.rows && row < info.limit) {
    auto *pixels = wefax.image->gray.get() + row * ats::WefaxWidth;
    if(event == ats::WefaxEvent::MissingRow) {
      std::fill_n(pixels, ats::WefaxWidth, uint8_t(0));
      faxMissingRows.set(row);
      ++info.missing;
      info.partial = true;
    } else memcpy(pixels, gray, ats::WefaxWidth);
    ++info.rows;
  } else if(event == ats::WefaxEvent::RepairedRow && row < info.rows && faxMissingRows.test(row)) {
    memcpy(wefax.image->gray.get() + row * ats::WefaxWidth, gray, ats::WefaxWidth);
    faxMissingRows.reset(row);
    --info.missing;
    ++info.repaired;
    info.partial = wefax.startedPartial || info.missing != 0;
  } else if(event == ats::WefaxEvent::RefinedBlock) {
    constexpr unsigned width = ats::WefaxRepairBlock, blocks = ats::WefaxWidth / width;
    const unsigned line = row / blocks;
    if(line >= info.rows || faxMissingRows.test(line)) return;
    auto *pixels = wefax.image->gray.get() + line * ats::WefaxWidth + (row % blocks) * width;
    for(unsigned i = 0; i < width; ++i) if(gray[width + i]) pixels[i] = gray[i];
  }
}

int64_t slotDuration(Mode mode) {
  if(mode == Mode::Ft8) return 15000000;
  return mode == Mode::Ft4 ? 7500000 : 3750000;
}

bool isRtty(Mode mode) { return mode == Mode::Rtty || mode == Mode::RttyDwd; }

bool isPsk(Mode mode) {
  return mode == Mode::Psk31 || mode == Mode::Psk63 || mode == Mode::Psk125 || mode == Mode::Psk250;
}

bool isTextWindow(Mode mode) {
  return mode == Mode::Navtex || isPsk(mode);
}

size_t windowSize(Mode mode) {
  if(mode == Mode::Cw) return CwSamples;
  if(usesTimeSync(mode) || mode == Mode::Dtmf) return StreamSamples;
  if(isRtty(mode)) return Rate / 2;
  if(mode == Mode::Packet1200) return PacketWindowSamples;
  if(isStreamingDecoder(mode)) return StreamSamples;
  if(isImage(mode) || mode == Mode::FeldHell) return ImageWindowSamples;
  return isTextWindow(mode) ? ats::textWindowPlan(Rate, isPsk(mode)).capacity() : 0;
}

void setState(State state) {
  portENTER_CRITICAL(&snapshotLock);
  if(state == State::Idle || state == State::Error || session.requested) output.state = state;
  if(state == State::Error) output.spectrumValid = false;
  portEXIT_CRITICAL(&snapshotLock);
}

enum class InputGap { Adc, Rf };

void reportInputGap(InputGap reason) {
  portENTER_CRITICAL(&snapshotLock);
  if(session.requested) {
    ++session.generation;
    if(reason == InputGap::Adc) ++output.adcDiscontinuities;
    else ++output.rfDiscontinuities;
    output.state = State::Gap;
    output.spectrumValid = false;
    output.signal = Signal::None;
    output.signalUntilUs = 0;
    output.cwToneHz = output.cwWpm = output.cwQuality = 0;
    output.cwAcquireTone = output.cwAcquireWpm = 0;
    output.cwSync = ats::CwSync::Searching;
    output.cwChannels = {};
    memset(output.waterfall, 0, sizeof(output.waterfall));
  }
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
  uint64_t centerIndex = 0;
  uint16_t centerClockRevision = 0;
  int64_t lastMarkUs = 0, lastSpaceUs = 0;
  unsigned toneFrames = 0;

  Spectrum() {
    for(size_t i = 0; i < hann.size(); ++i)
      hann[i] = 0.5f - 0.5f * cosf(2.0f * float(M_PI) * i / FftSize);
  }
  ~Spectrum() { free(fft); }
  void reset() { resetFrame(); lastMarkUs = lastSpaceUs = 0; toneFrames = 0; }
  void resetFrame() { phase = rail = 0; powerSum = 0; }

  Signal inspectSignal() {
    const auto &cfg = session.config;
    const auto mode = cfg.mode;
    const bool psk = isPsk(mode);
    const bool fsk = isRtty(mode) || mode == Mode::Navtex;
    if(!psk && !fsk) return Signal::None;
    const float mark = mode == Mode::Navtex ? cfg.navtexMark : cfg.mark;
    const float space = mode == Mode::Navtex ? mark - 170 : mark + (mode == Mode::RttyDwd ? cfg.dwdShift : cfg.shift);
    const float fskWidth = std::min<float>(std::abs(space - mark) / 3, 32 + cfg.afc);
    float total = 0, markPower = 0, spacePower = 0;
    const auto powerAt = [&](int i) { return bins[i].r * bins[i].r + bins[i].i * bins[i].i; };
    for(int i = 9; i < SpectrumBins; ++i) {
      const float power = powerAt(i);
      const float hz = i * SpectrumBinHz;
      total += power;
      if(fsk) {
        if(std::abs(hz - mark) <= fskWidth) markPower += power;
        if(std::abs(hz - space) <= fskWidth) spacePower += power;
      }
    }
    if(fsk) {
      if(total > .002f && markPower > .20f * total) lastMarkUs = centerUs;
      if(total > .002f && spacePower > .20f * total) lastSpaceUs = centerUs;
      return lastMarkUs && lastSpaceUs && centerUs - std::min(lastMarkUs, lastSpaceUs) < 400000 ?
             Signal::Fsk : Signal::None;
    }
    const float target = cfg.pskTone;
    const float halfWidth = mode == Mode::Psk250 ? 180 : mode == Mode::Psk125 ? 97 : mode == Mode::Psk63 ? 65 : 45;
    float narrow = 0;
    for(int i = std::max(9, int((target - halfWidth) / SpectrumBinHz)); i < SpectrumBins; ++i) {
      if(i * SpectrumBinHz > target + halfWidth) break;
      if(i * SpectrumBinHz >= target - halfWidth) narrow += powerAt(i);
    }
    if(total > .002f && narrow > .55f * total) toneFrames = std::min(3U, toneFrames + 1);
    else toneFrames = 0;
    return toneFrames >= 3 ? Signal::Carrier : Signal::None;
  }

  void push(int16_t value, uint64_t sampleIndex, int64_t sampleUs, int64_t utcUs, uint32_t generation) {
    const float normalized = value * (1.0f / 32768);
    powerSum += normalized * normalized;
    if(phase < FftSize) input[phase] = normalized * hann[phase];
    if(phase == FftSize / 2) {
      centerIndex = sampleIndex;
      centerUs = sampleUs;
      centerUtc = utcUs;
      centerClockRevision = session.clockRevision;
    }
    ++phase;
    if(phase < refreshSamples) return;
    kiss_fftr(fft, input.data(), bins.data());
    const auto signal = inspectSignal();
    if(signal != Signal::None) reportSignal(generation, signal, centerUs, 700000);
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
      output.spectrumUtcUs = centerClockRevision == session.clockRevision ? centerUtc : NoUtc;
      output.spectrumSampleIndex = centerIndex;
      output.spectrumGeneration = generation;
      output.spectrumValid = true;
    }
    portEXIT_CRITICAL(&snapshotLock);
    resetFrame();
  }
};

struct Capture {
  const Mode mode = session.config.mode;
  const size_t limit = windowSize(mode);
  const bool text = isTextWindow(mode);
  const ats::TextWindowPlan textPlan = ats::textWindowPlan(Rate, isPsk(mode));
  ats::PcmDecimator downsample{InputRate};
  size_t count = 0;
  int buffer = -1;
  int nextBuffer = -1;
  size_t overlapCopied = 0;
  uint32_t generation = session.generation;
  int64_t windowUtc = NoUtc;
  int64_t windowUs = 0;
  uint64_t nextSampleIndex = 0;
  uint64_t windowIndex = 0;
  uint16_t windowClockRevision = 0, nextClockRevision = 0;
  int64_t nextWindowUtc = NoUtc;
  int64_t nextWindowUs = 0;
  float baseline = 2048;
  bool baselineSet = false;
  bool overlap = false;

  void reset(uint32_t epoch) {
    if(buffer >= 0) session.owned[buffer] = false;
    if(nextBuffer >= 0) session.owned[nextBuffer] = false;
    buffer = -1;
    nextBuffer = -1;
    overlapCopied = 0;
    count = 0;
    windowUtc = NoUtc;
    windowUs = 0;
    baselineSet = false;
    overlap = false;
    downsample.reset();
    generation = epoch;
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

  void push(int16_t sample, uint64_t sampleIndex, int64_t sampleUs, int64_t utcUs) {
    if(!limit) return;
    if(!count) {
      windowUtc = utcUs;
      windowUs = sampleUs;
      windowIndex = sampleIndex;
      windowClockRevision = session.clockRevision;
      buffer = claimBuffer();
    }
    if(buffer >= 0) session.buffers[buffer][count] = sample;
    const size_t size = text && !overlap ? limit - textPlan.before : limit;
    const size_t stride = text ? size - textPlan.overlap() : size;
    if(text && buffer >= 0 && count >= stride) {
      const size_t shared = count - stride;
      if(!shared) {
        nextWindowUs = sampleUs;
        nextWindowUtc = utcUs;
        nextClockRevision = session.clockRevision;
      }
      if(nextBuffer < 0) nextBuffer = claimBuffer();
      if(nextBuffer >= 0) {
        // Catch up if the preceding decoder still held the spare buffer.
        const size_t copied = std::min<size_t>(shared + 1 - overlapCopied, 32);
        memcpy(session.buffers[nextBuffer] + overlapCopied,
               session.buffers[buffer] + stride + overlapCopied, copied * sizeof(sample));
        overlapCopied += copied;
      }
    }
    if(++count != size) return;

    const Window window{uint8_t(buffer), windowClockRevision, generation, windowUtc, windowUs, windowIndex, size,
                        overlap ? textPlan.before : 0};
    const bool delivered = buffer >= 0 && xQueueSend(session.windows, &window, 0) == pdTRUE;
    if(!delivered && buffer >= 0) session.owned[buffer] = false;
    if(!delivered || overlapCopied != textPlan.overlap()) {
      if(nextBuffer >= 0) session.owned[nextBuffer] = false;
      nextBuffer = -1;
    }
    const uint32_t queued = uxQueueMessagesWaiting(session.windows);
    portENTER_CRITICAL(&snapshotLock);
    output.decoderQueueHighWater = std::max(output.decoderQueueHighWater, queued);
    if(!delivered) ++output.decoderDrops;
    else if(text && nextBuffer < 0) ++output.decoderOverlapLosses;
    if((!delivered || (text && nextBuffer < 0)) && session.requested && generation == session.generation) {
      output.state = State::Busy;
    }
    portEXIT_CRITICAL(&snapshotLock);
    buffer = nextBuffer;
    nextBuffer = -1;
    overlapCopied = 0;
    overlap = buffer >= 0;
    count = overlap ? textPlan.overlap() : 0;
    if(overlap) {
      windowIndex += stride;
      windowUs = nextWindowUs;
      windowUtc = nextWindowUtc;
      windowClockRevision = nextClockRevision;
    }
  }
};

int64_t utcOffset() {
  timeval tv{};
  gettimeofday(&tv, nullptr);
  return int64_t(tv.tv_sec) * Microseconds + tv.tv_usec - esp_timer_get_time();
}

struct SampleClock {
  static constexpr int64_t MeasurementUs = 10 * Microseconds;
  uint64_t rawCount = 0;
  uint64_t anchorCount = 0;
  uint64_t intervalCount = 0;
  int64_t anchorUs = 0;
  int64_t intervalStamp = 0;
  uint32_t cpuMhz = 0;
  uint32_t intervals = 0;
  double rateSum = 0;
  float minRate = 0, maxRate = 0;

  void reset() { anchorUs = intervalStamp = 0; }

  void checkCpu() {
    const uint32_t frequency = getCpuFrequencyMhz();
    if(cpuMhz == frequency) return;
    cpuMhz = frequency;
    intervalStamp = 0;
    intervals = 0;
    rateSum = 0;
    portENTER_CRITICAL(&snapshotLock);
    output.cpuMhz = frequency;
    output.adcRateIntervals = 0;
    output.adcRateHz = output.adcRateSpreadHz = 0;
    portEXIT_CRITICAL(&snapshotLock);
  }

  int64_t frameEnd(int64_t stamp) {
    rawCount += FrameSamples;
    if(!anchorUs) {
      anchorCount = rawCount;
      anchorUs = stamp;
    }
    const int64_t nominal = anchorUs + int64_t(rawCount - anchorCount) * Microseconds / InputRate;
    // Keep DMA jitter out of individual PCM timestamps. Slew the monotonic anchor only.
    const int64_t correction = std::clamp((stamp - nominal) / 8, int64_t(-12), int64_t(12));
    anchorUs += correction;
    if(!intervalStamp || stamp - intervalStamp >= MeasurementUs) {
      if(intervalStamp) {
        const float rate = double(rawCount - intervalCount) * Microseconds / (stamp - intervalStamp);
        minRate = intervals ? std::min(minRate, rate) : rate;
        maxRate = intervals ? std::max(maxRate, rate) : rate;
        rateSum += rate;
        ++intervals;
        portENTER_CRITICAL(&snapshotLock);
        output.adcRateIntervals = intervals;
        output.adcRateHz = rateSum / intervals;
        output.adcRateSpreadHz = maxRate - minRate;
        portEXIT_CRITICAL(&snapshotLock);
      }
      intervalCount = rawCount;
      intervalStamp = stamp;
    }
    return nominal + correction;
  }
};

void captureTask(void *) {
  Capture capture;
  SampleClock clock;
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
  clock.checkCpu();
  if(error == ESP_OK && session.requested) {
    error = adc_continuous_start(adc);
    started = error == ESP_OK;
  }
  while(started && session.requested) {
    alignas(adc_digi_output_data_t) uint8_t frame[FrameBytes];
    uint32_t bytes = 0;
    error = adc_continuous_read(adc, frame, sizeof(frame), &bytes, 30);
    const int64_t processingStart = esp_timer_get_time();
    const bool overflow = takeOverflow();
    if(error == ESP_ERR_TIMEOUT && !overflow && ++emptyReads < 4) continue;
    int64_t stamp = 0;
    if(overflow || error != ESP_OK || bytes != FrameBytes ||
       xQueueReceive(session.stamps, &stamp, 0) != pdTRUE || takeOverflow()) {
      reportInputGap(InputGap::Adc);
      capture.reset(session.generation);
      spectrum->reset();
      clock.reset();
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
      clock.checkCpu();
      const auto remaining = uxTaskGetStackHighWaterMark(nullptr);
      portENTER_CRITICAL(&snapshotLock);
      output.adcStackFree = remaining;
      portEXIT_CRITICAL(&snapshotLock);
      framesUntilStackCheck = 375;
    }
    // Recovery after a missed DMA timestamp or after a scheduling break.
    if(lastStamp && (stamp <= lastStamp || stamp - lastStamp >= 12000)) {
      reportInputGap(InputGap::Adc);
      if(stamp <= lastStamp) continue;
    }
    lastStamp = stamp;
    const uint32_t epoch = session.generation;
    const bool paused = session.rfBusy || uint32_t(millis() - session.settleSince) < RfSettleMs;
    int64_t newOffset = offset;
    if(session.haveClock) {
      if(!offset || stamp - lastClockCheck > 100000) {
        newOffset = utcOffset();
        lastClockCheck = stamp;
      }
    } else {
      newOffset = 0;
    }
    if((offset == 0) != (newOffset == 0) || std::abs(newOffset - offset) > 200000) {
      portENTER_CRITICAL(&snapshotLock);
      ++session.clockRevision;
      output.spectrumUtcUs = NoUtc;
      portEXIT_CRITICAL(&snapshotLock);
    }
    offset = newOffset;
    if(paused != wasPaused || capture.generation != epoch) {
      capture.reset(epoch);
      spectrum->reset();
      clock.reset();
    }
    wasPaused = paused;
    if(paused) continue;
    State receiving = State::Receiving;
    if(usesTimeSync(capture.mode) && session.config.timeSync == TimeSync::Utc && !offset) receiving = State::WaitingUtc;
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
    if(!valid) { reportInputGap(InputGap::Adc); continue; }
    if(capture.generation != session.generation) continue;
    const int64_t frameEndUs = clock.frameEnd(stamp);
    spectrum->rail += rail;
    const bool record = recordingRequested;
    const bool retain = history.enabled;
    int16_t recorded[FrameSamples * Rate / InputRate + 1];
    size_t recordedCount = 0;
    const uint64_t firstRecordIndex = capture.nextSampleIndex;
    int64_t firstRecordUs = 0, firstRecordUtc = 0, lastRecordUs = 0;
    for(int i = 0; i < FrameSamples; ++i) {
      const auto sample = capture.downsample.push(pcm[i]);
      if(!sample) continue;
      const int64_t lag = (FrameSamples - 1 - i + ats::PcmDecimator::delay) * Microseconds / InputRate;
      const uint64_t sampleIndex = capture.nextSampleIndex++;
      const int64_t sampleUs = frameEndUs - lag;
      const int64_t utcUs = offset ? sampleUs + offset : NoUtc;
      if(record || retain) {
        if(!recordedCount) {
          firstRecordUs = sampleUs;
          firstRecordUtc = utcUs;
        }
        recorded[recordedCount++] = *sample;
        lastRecordUs = sampleUs;
      }
      capture.push(*sample, sampleIndex, sampleUs, utcUs);
      spectrum->push(*sample, sampleIndex, sampleUs, utcUs, capture.generation);
    }
    if(retain) history.append(firstRecordIndex, capture.generation, recorded, recordedCount);
    if(record) recordFrame(recorded, recordedCount, firstRecordIndex, firstRecordUs, firstRecordUtc, lastRecordUs,
                           capture.generation);
    const uint32_t elapsed = esp_timer_get_time() - processingStart;
    portENTER_CRITICAL(&snapshotLock);
    output.maxCaptureUs = std::max(output.maxCaptureUs, elapsed);
    if(elapsed > FrameSamples * Microseconds / InputRate) ++output.captureDeadlineMisses;
    portEXIT_CRITICAL(&snapshotLock);
  }
  capture.reset(session.generation);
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
             int64_t signalUs = 0, float duplicateHz = 18, bool requireCurrentClock = false,
             float duplicateCenterHz = NAN, float quality = NAN, float driftHz = NAN, bool appendText = false,
             const ats::StationFields *station = nullptr, uint8_t cwChannel = 0, uint32_t cwGeneration = 0) {
  if(text.empty()) return;
  size_t pos = 0;
  do {
    Result result{window.utcUs, hz, dt, snrDb, metric, {}, signalUs, quality, driftHz};
    result.cwChannel = cwChannel;
    result.cwChannelGeneration = cwGeneration;
    size_t written = 0;
    const size_t width = isFt(session.config.mode) ? sizeof(result.text) - 1 : 47;
    while(pos < text.size() && written < width) {
      const unsigned char value = text[pos++];
      result.text[written++] = value >= 32 && value < 127 ? value : ' ';
    }
    portENTER_CRITICAL(&snapshotLock);
    if(session.requested && window.generation == session.generation) {
      if(station && !session.rfBusy) {
        const uint32_t dial = session.dial;
        const int sideband = int(dial & 3) - 1;
        result.rfHz = dx::sidebandFrequency(dial >> 2, sideband, hz);
        if(!result.rfHz && sideband == 0) result.rfHz = dial >> 2;
        std::memcpy(result.sender, station->sender, sizeof(result.sender));
        std::memcpy(result.grid, station->grid, sizeof(result.grid));
        std::memcpy(result.report, station->report, sizeof(result.report));
        result.mode = session.config.mode;
      }
      const bool clockCurrent = window.clockRevision == session.clockRevision && session.haveClock;
      if(!clockCurrent && (requireCurrentClock || (usesTimeSync(session.config.mode) && session.config.timeSync == TimeSync::Utc))) {
        portEXIT_CRITICAL(&snapshotLock);
        return;
      }
      if(!clockCurrent) {
        result.utcUs = NoUtc;
        if(usesTimeSync(session.config.mode)) result.dt = NAN;
      }
      bool duplicate = false;
      if(signalUs && isFt(session.config.mode)) {
        const float center = std::isfinite(duplicateCenterHz) ? duplicateCenterHz : hz;
        for(unsigned i = 0; i < output.count; ++i) {
          const auto &previous = output.history[(historyWrite + HistoryRows - 1 - i) % HistoryRows];
          if(std::abs(previous.signalUs - signalUs) < 400000 && std::abs(previous.hz - center) < duplicateHz &&
             strcmp(previous.text, result.text) == 0) {
            duplicate = true;
            break;
          }
        }
      }
      if(appendText && output.count) {
        for(unsigned i = 0; i < (cwChannel ? output.count : 1u); ++i) {
          auto &previous = output.history[(historyWrite + HistoryRows - 1 - i) % HistoryRows];
          if(previous.cwChannel != cwChannel || previous.cwChannelGeneration != cwGeneration) continue;
          const auto size = std::strlen(previous.text);
          if(size + written <= width) {
            std::memcpy(previous.text + size, result.text, written + 1);
            previous.hz = result.hz;
            previous.metric = result.metric;
            previous.quality = result.quality;
            previous.signalUs = result.signalUs;
            duplicate = true;
          }
          break;
        }
      }
      appendText = false;
      if(!duplicate) {
        if(station && (isFt(session.config.mode) || result.sender[0] || result.grid[0])) {
          if(!++stationSequence) ++stationSequence;
          result.sequence = stationSequence;
        }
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
  uint32_t messageId = 0;
  struct Completed { uint32_t id; int64_t time; };
  std::array<Completed, 8> completed{};
  size_t next = 0;

  std::string consume(std::string_view text, const Config &cfg, int64_t time) {
    std::string output;
    for(char ch : text) {
      pending += ch;
      if(pending.size() == 9 && pending.compare(0, 5, "ZCZC ") == 0 &&
         pending[5] >= 'A' && pending[5] <= 'Z' && pending[6] >= 'A' && pending[6] <= 'Z' &&
         pending[7] >= '0' && pending[7] <= '9' && pending[8] >= '0' && pending[8] <= '9') {
        accepted = (!cfg.navtexStation || pending[5] == cfg.navtexStation) &&
                   (!cfg.navtexSubject || pending[6] == cfg.navtexSubject);
        messageId = 0;
        if(pending[7] != '0' || pending[8] != '0') {
          for(size_t i = 5; i < 9; ++i) messageId = (messageId << 8) | uint8_t(pending[i]);
          const auto duplicate = std::any_of(completed.begin(), completed.end(), [&](const Completed &entry) {
            return entry.id == messageId && time - entry.time < 600 * int64_t(Microseconds);
          });
          accepted = accepted && !duplicate;
        }
        if(accepted) output += pending;
        pending.clear();
      } else if(pending.size() >= 5 &&
                (pending.compare(pending.size() - 5, 5, "\rNNNN") == 0 ||
                 pending.compare(pending.size() - 5, 5, "\nNNNN") == 0)) {
        if(accepted) {
          output += pending;
          if(messageId) {
            completed[next] = {messageId, time};
            next = (next + 1) % completed.size();
          }
        }
        accepted = false;
        messageId = 0;
        pending.clear();
      } else if(pending.size() == 9) {
        if(accepted) output += pending.front();
        pending.erase(0, 1);
      }
    }
    return output;
  }
};

bool ftUsesUtc(const Window &window) {
  return window.utcUs && window.clockRevision == session.clockRevision &&
         session.haveClock && session.config.timeSync != TimeSync::Signal;
}

void publishFt(Window window, const ats::Ft8Message &message, int64_t origin, float retryHz = NAN) {
  const Config &cfg = session.config;
  const bool ft8 = cfg.mode == Mode::Ft8;
  const bool ft2 = cfg.mode == Mode::Ft2;
  const int64_t period = slotDuration(cfg.mode);
  const int64_t analysisDelay = ft8 ? 160000 : ft2 ? 24000 : 48000;
  const int64_t nominalStart = ft2 ? 0 : 500000;
  const int64_t maxDt = ft8 ? 1400000 : ft2 ? 400000 : 800000;
  const int64_t utcCorrection = window.utcUs ? window.utcUs - window.sampleUs : 0;
  const bool retry = std::isfinite(retryHz);
  const bool requireCurrentClock = retry && window.utcUs && cfg.timeSync != TimeSync::Signal;
  const bool useUtc = ftUsesUtc(window);
  if(requireCurrentClock && !useUtc) return;
  const auto signalUs = origin + int64_t(std::llround(message.offsetSeconds * Microseconds)) - analysisDelay;
  window.utcUs = NoUtc;
  float dt = NAN;
  if(useUtc) {
    const int64_t utcStart = signalUs + utcCorrection - nominalStart;
    const int64_t slot = (utcStart + period / 2) / period * period;
    const int64_t error = utcStart - slot;
    if(std::abs(error) <= maxDt) {
      window.utcUs = slot;
      dt = float(error) / Microseconds;
    }
  }
  if(cfg.timeSync != TimeSync::Utc || window.utcUs) {
    reportSignal(window.generation, Signal::Data,
                 window.sampleUs + int64_t(window.size) * Microseconds / Rate, 1400000);
    const auto protocol = ft8 ? ats::FtProtocol::Ft8 : ft2 ? ats::FtProtocol::Ft2 : ats::FtProtocol::Ft4;
    publish(window, message.audioHz, dt, message.snrDb, message.syncScore, message.text, signalUs,
            retry ? ats::ftRetryFrequencyTolerance(protocol) : 18, requireCurrentClock, retryHz,
            NAN, NAN, false, &message.station);
  }
}

struct FtFollowUp {
  ats::FtDriftRetries pending;
  std::unique_ptr<int16_t, decltype(&std::free)> scratch{nullptr, &std::free};
  bool enabled = false;
  size_t next = 0;
  Window source{};
  uint64_t originIndex = 0;
  int64_t originUs = 0, enqueuedUs = 0, expiresUs = 0, nextRunUs = 0;

  void discard() {
    if(next == pending.count) return;
    portENTER_CRITICAL(&snapshotLock);
    output.deepSkipped += pending.count - next;
    portEXIT_CRITICAL(&snapshotLock);
    next = pending.count;
  }

  struct Attempt {
    uint32_t generation;
    int64_t deadline;
    uint16_t clockRevision;
    bool timedByUtc;
  };

  static bool current(const Attempt &attempt) {
    return session.requested && attempt.generation == session.generation &&
           (!attempt.timedByUtc || (attempt.clockRevision == session.clockRevision && session.haveClock));
  }

  static bool cancelled(void *context) {
    const auto &attempt = *static_cast<const Attempt *>(context);
    return !current(attempt) ||
           uxQueueMessagesWaiting(session.windows) != 0 || esp_timer_get_time() >= attempt.deadline;
  }

  enum class TailResult { Refined, Unavailable, Gap, Overwritten, Cancelled, Inconclusive };

  TailResult refineTail(const ats::FtDriftRetry &candidate, ats::Ft8Message &message, Attempt &attempt) {
    const auto mode = session.config.mode;
    const auto protocol = mode == Mode::Ft8 ? ats::FtProtocol::Ft8 : mode == Mode::Ft4 ? ats::FtProtocol::Ft4 : ats::FtProtocol::Ft2;
    const auto tail = ats::ftSyncTail(protocol);
    if(candidate.endSample < tail.beforeEnd || tail.samples > FtTailSamples) return TailResult::Inconclusive;
    const uint64_t start = originIndex + candidate.endSample - tail.beforeEnd;
    switch(history.copySegment(start, tail.samples, source.generation, scratch.get(), cancelled, &attempt)) {
      case ats::PcmRangeStatus::Ready: break;
      case ats::PcmRangeStatus::Gap: return TailResult::Gap;
      case ats::PcmRangeStatus::Overwritten: return TailResult::Overwritten;
      case ats::PcmRangeStatus::StaleEpoch:
      case ats::PcmRangeStatus::Cancelled: return TailResult::Cancelled;
      default: return TailResult::Unavailable;
    }
    const auto refined = ats::refineFtSyncTail(protocol, scratch.get(), tail.samples, message.audioHz, cancelled, &attempt);
    if(cancelled(&attempt)) return TailResult::Cancelled;
    if(!refined) return TailResult::Inconclusive;
    message.audioHz = *refined;
    return TailResult::Refined;
  }

  void run() {
    if(next == pending.count) return;
    const int64_t now = esp_timer_get_time();
    Attempt attempt{source.generation, std::min(expiresUs, now + 24000), source.clockRevision,
                    source.utcUs && session.config.timeSync != TimeSync::Signal};
    if(now >= expiresUs || !current(attempt) || !enabled) {
      discard();
      return;
    }
    if(now < nextRunUs || uxQueueMessagesWaiting(session.windows)) return;
    auto &candidate = pending.jobs[next++];
    std::optional<ats::Ft8Message> message;
    bool noMemory = false;
    try {
      message = candidate.decode(cancelled, &attempt);
    } catch(const std::bad_alloc &) {
      noMemory = true;
      enabled = false;
      history.release();
      scratch.reset();
    }
    const bool interrupted = noMemory || cancelled(&attempt);
    const int64_t tailStart = esp_timer_get_time();
    const auto tail = !interrupted && message ? refineTail(candidate, *message, attempt) : TailResult::Cancelled;
    const int64_t finished = esp_timer_get_time();
    const uint32_t elapsed = finished - now;
    nextRunUs = now + std::max<int64_t>(80000, 8LL * elapsed);
    portENTER_CRITICAL(&snapshotLock);
    output.deepAvailable = enabled;
    ++output.deepAttempts;
    output.deepMaxUs = std::max(output.deepMaxUs, elapsed);
    output.deepWaitMaxUs = std::max(output.deepWaitMaxUs, uint32_t(now - enqueuedUs));
    if(interrupted) ++output.deepSkipped;
    else if(message) {
      ++output.deepDecoded;
      output.pcmMaxUs = std::max(output.pcmMaxUs, uint32_t(finished - tailStart));
      switch(tail) {
        case TailResult::Refined: ++output.pcmRefined; break;
        case TailResult::Unavailable: ++output.pcmUnavailable; break;
        case TailResult::Gap: ++output.pcmGaps; break;
        case TailResult::Overwritten: ++output.pcmOverwritten; break;
        case TailResult::Cancelled: ++output.pcmCancelled; break;
        case TailResult::Inconclusive: ++output.pcmInconclusive; break;
      }
    }
    portEXIT_CRITICAL(&snapshotLock);
    if(!interrupted && message && current(attempt)) publishFt(source, *message, originUs, candidate.audioHz);
  }
};

void decodeFt(const Window &window, ats::Ft8Decoder &ft, bool continuous, FtFollowUp &followUp) {
  const Config &cfg = session.config;
  if(!continuous) {
    ft.reset();
    followUp.discard();
    reportSignal(window.generation, Signal::None, 0, 0);
  }
  const bool search = ftUsesUtc(window) || cfg.timeSync != TimeSync::Utc;
  const auto depth = cfg.depth == Depth::Fast ? ats::FtDepth::Fast :
                     cfg.depth == Depth::Deep ? ats::FtDepth::Deep : ats::FtDepth::Normal;
  const auto *pcm = session.buffers[window.index];
  for(size_t pos = 0; pos < window.size;) {
    const auto count = std::min(ft.samplesUntilSearch(), window.size - pos);
    const auto buffered = ft.bufferedSamples();
    const int64_t origin = window.sampleUs + (int64_t(pos) - int64_t(buffered)) * Microseconds / Rate;
    ft.append(pcm + pos, count, true);
    pos += count;
    if(ft.takeSync()) {
      const int64_t sampleUs = window.sampleUs + int64_t(pos) * Microseconds / Rate;
      reportSignal(window.generation, Signal::Sync, sampleUs,
                   cfg.mode == Mode::Ft8 ? 6300000 : cfg.mode == Mode::Ft4 ? 1900000 : 1100000);
    }
    if(ft.samplesUntilSearch()) continue;
    followUp.discard();
    const bool idle = uxQueueMessagesWaiting(session.windows) == 0;
    auto *jobs = followUp.enabled && idle ? &followUp.pending : nullptr;
    const auto messages = ft.search(depth, search, jobs);
    if(jobs) {
      followUp.next = 0;
      followUp.source = window;
      followUp.originIndex = window.sampleIndex + pos - count - buffered;
      followUp.originUs = origin;
      followUp.enqueuedUs = esp_timer_get_time();
      followUp.expiresUs = window.sampleUs + int64_t(window.size) * Microseconds / Rate + 600000;
    }
    for(const auto &message : messages) publishFt(window, message, origin);
  }
}

void publishText(const Window &window, const ats::TextDecode &message) {
  if(message.text.empty()) return;
  const int64_t end = window.sampleUs + int64_t(window.size) * Microseconds / Rate;
  reportSignal(window.generation, Signal::Data, end, 1400000);
  publish(window, message.toneHz, 0.0f, NAN, message.speed, message.text, end, 18, false, NAN, message.quality);
}

struct CwFollowUp {
  std::unique_ptr<ats::CwRepairWorkspace, decltype(&std::free)> scratch;
  ats::CwRepair repair;
  std::unique_ptr<ats::CwAcquisition> acquisition;
  bool multiple;
  struct Lane {
    CwChannelStatus status{};
    uint64_t published = 0;
  };
  std::array<Lane, CwChannels> lanes{};
  bool &newLine;
  Window latest{};
  uint32_t revision = 0;
  uint64_t clockStableFrom = 0;
  uint64_t nextAcquisition = 0, recoveredFrom = 0, recoveredUntil = 0;
  uint64_t publishedUntil = 0, strongUntil = 0;
  float recoveredTone = 0;
  float observedTone = 0;
  unsigned weakMarks = 0;
  int64_t acquisitionDeadline = 0;
  unsigned recoveredCharacters = 0;

  CwFollowUp(ats::CwRepairWorkspace *storage, bool manualTone, bool &line, bool multi)
    : scratch(storage, &std::free), repair(*storage, manualTone), multiple(multi), newLine(line) {
    portENTER_CRITICAL(&history.lock);
    revision = history.revision;
    portEXIT_CRITICAL(&history.lock);
  }

  void publishLane(const ats::CwEvent &event, bool recovered) {
    if(event.channel >= lanes.size() || !event.channelGeneration || latest.generation != session.generation) return;
    auto &lane = lanes[event.channel];
    if(lane.status.generation && event.channelGeneration < lane.status.generation) return;
    const bool newIdentity = lane.status.generation != event.channelGeneration;
    if(newIdentity) lane = {};
    if(event.end <= lane.published || event.begin + 240 < lane.published || (!lane.published && event.character == ' ')) return;
    auto window = latest;
    const auto offset = (int64_t(event.end) - int64_t(window.sampleIndex)) * Microseconds / Rate;
    if(window.utcUs) window.utcUs = event.end >= clockStableFrom ? window.utcUs + offset : NoUtc;
    reportSignal(window.generation, Signal::Data, esp_timer_get_time(), 450000);
    publish(window, event.toneHz, 0, NAN, event.wpm, std::string(1, event.character), window.sampleUs + offset,
            18, false, NAN, event.quality, NAN, lane.published != 0, nullptr, event.channel + 1, event.channelGeneration);
    lane.published = event.end;
    const bool newCharacter = recovered && event.character != ' ';
    lane.status = {event.toneHz, event.wpm, ats::CwSync::Locked, event.channelGeneration,
                   std::isfinite(event.quality) ? event.quality : lane.status.quality, recovered,
                   lane.status.recoveredChars + newCharacter};
    if(newCharacter) ++recoveredCharacters;
  }

  std::array<CwChannelStatus, CwChannels> laneStatus() const {
    std::array<CwChannelStatus, CwChannels> out{};
    const auto now = latest.sampleIndex + latest.size;
    for(unsigned i = 0; i < lanes.size(); ++i) {
      const auto &lane = lanes[i];
      if(now > lane.published + 6 * Rate) continue;
      out[i] = lane.status;
      if(now > lane.published + Rate) out[i].sync = ats::CwSync::Holdover;
    }
    return out;
  }

  void publishCharacter(const ats::CwEvent &event, bool recovered) {
    if(event.end < publishedUntil) return;
    auto window = latest;
    const auto time = window.sampleUs + (int64_t(event.end) - int64_t(window.sampleIndex)) * Microseconds / Rate;
    const auto ready = recovered ? esp_timer_get_time() :
                       window.sampleUs + (int64_t(event.ready) - int64_t(window.sampleIndex)) * Microseconds / Rate;
    if(recovered && window.utcUs)
      window.utcUs = event.end >= clockStableFrom ? window.utcUs + time - window.sampleUs : NoUtc;
    reportSignal(window.generation, Signal::Data, ready, 450000);
    publish(window, event.toneHz, 0, NAN, event.wpm, std::string(1, event.character), time,
            18, false, NAN, event.quality, NAN, !newLine);
    publishedUntil = std::max(publishedUntil, event.end);
    newLine = false;
  }

  static void publishEvent(void *context, const ats::CwEvent &event) {
    static_cast<CwFollowUp *>(context)->publishCharacter(event, false);
  }

  void setLatest(const Window &window) {
    if((!latest.size || latest.clockRevision != window.clockRevision) && window.utcUs)
      clockStableFrom = window.sampleIndex;
    latest = window;
  }

  static void accept(void *context, const ats::CwEvent &event) {
    auto &job = *static_cast<CwFollowUp *>(context);
    if(job.multiple) {
      auto tagged = event;
      if(job.acquisition && job.acquisition->assignLive(job.latest.generation, tagged))
        job.publishLane(tagged, false);
      return;
    }
    if(job.acquisition) {
      if(event.end + 240 >= job.recoveredFrom && event.begin < job.recoveredUntil &&
         event.end <= job.recoveredUntil + 240 && fabsf(event.toneHz - job.recoveredTone) < 45) return;
      if(event.character != ' ') {
        const bool unstable = job.observedTone > 0 && fabsf(event.toneHz - job.observedTone) >= 28;
        job.observedTone = event.toneHz;
        if(event.uncertain || !std::isfinite(event.quality) || event.quality < .58f || unstable)
          job.weakMarks = std::min(job.weakMarks + 2, 6u);
        else if(job.weakMarks)
          --job.weakMarks;
        else {
          job.strongUntil = event.ready + 2 * Rate;
          job.acquisition->cancel();
        }
      }
    }
    job.repair.submit(event, publishEvent, context);
  }

  static void publishRecovered(void *context, const ats::CwEvent &event) {
    auto &job = *static_cast<CwFollowUp *>(context);
    if(job.multiple) { job.publishLane(event, true); return; }
    if(!session.requested || job.latest.generation != session.generation || event.end <= job.publishedUntil) return;
    // History is append-only. An older or partly overlapping result must not
    // displace even an uncertain character that has already been published.
    if(event.begin + 240 < job.publishedUntil) return;
    if(event.character == ' ' && job.newLine) return;
    if(!job.recoveredUntil || event.begin > job.recoveredUntil + Rate || fabsf(event.toneHz - job.recoveredTone) >= 45) {
      job.recoveredFrom = event.begin;
      job.recoveredTone = event.toneHz;
      job.newLine = true;
    }
    job.recoveredUntil = event.end;
    if(event.character != ' ') ++job.recoveredCharacters;
    portENTER_CRITICAL(&snapshotLock);
    if(session.requested && job.latest.generation == session.generation) {
      output.cwAcquireTone = event.toneHz;
      output.cwAcquireWpm = event.wpm;
    }
    portEXIT_CRITICAL(&snapshotLock);
    job.publishCharacter(event, true);
  }

  void resetAcquisition(uint64_t sampleIndex) {
    if(!acquisition) return;
    acquisition->cancel();
    nextAcquisition = sampleIndex + ats::CwAcquisition::windowSamples;
    recoveredFrom = recoveredUntil = 0;
    recoveredTone = 0;
    publishedUntil = strongUntil = 0;
    observedTone = 0;
    weakMarks = 0;
    lanes = {};
  }

  bool pending() const { return repair.pending() || (acquisition && acquisition->pending()); }

  static bool cancelled(void *context) {
    const auto &job = *static_cast<const CwFollowUp *>(context);
    return !session.requested || job.latest.generation != session.generation ||
           uxQueueMessagesWaiting(session.windows) != 0;
  }

  static ats::PcmRangeStatus read(void *context, uint64_t begin, uint64_t end, uint32_t epoch,
                                  uint64_t offset, size_t count, int16_t *out) {
    auto &job = *static_cast<CwFollowUp *>(context);
    if(!session.requested || epoch != session.generation) return ats::PcmRangeStatus::Cancelled;
    if(cancelled(context)) return ats::PcmRangeStatus::Pending;
    portENTER_CRITICAL(&history.lock);
    const auto status = history.revision == job.revision ? history.ring.status(begin, end, epoch)
                                                         : ats::PcmRangeStatus::NoMemory;
    portEXIT_CRITICAL(&history.lock);
    if(status != ats::PcmRangeStatus::Ready || !count) return status;
    const auto copied = history.copySegment(offset, count, epoch, out, cancelled, context);
    if(copied == ats::PcmRangeStatus::Cancelled && session.requested && epoch == session.generation)
      return ats::PcmRangeStatus::Pending;
    return copied;
  }

  void update(uint32_t elapsed, bool available) const {
    const auto &stats = repair.stats();
    const auto acquired = acquisition ? acquisition->stats() : ats::CwAcquisition::Stats{};
    const auto bytes = acquisition ? acquisition->workspaceBytes() : 0;
    portENTER_CRITICAL(&snapshotLock);
    output.deepAvailable = available;
    output.deepAttempts = stats.attempts;
    output.deepDecoded = stats.accepted;
    output.deepSkipped = stats.expired + stats.overloaded;
    output.deepMaxUs = std::max(output.deepMaxUs, elapsed);
    output.deepWaitMaxUs = uint64_t(stats.peakHoldSamples) * Microseconds / Rate;
    output.pcmRefined = stats.accepted;
    output.pcmUnavailable = stats.unavailable + !available;
    output.pcmGaps = stats.gaps;
    output.pcmOverwritten = stats.overwritten;
    output.pcmCancelled = stats.cancelled;
    output.pcmInconclusive = stats.rejected;
    output.cwDeepCompleted = stats.completed;
    output.cwDeepExpired = stats.expired;
    output.cwDeepOverloaded = stats.overloaded;
    output.cwDeepSamples = stats.samplesRead;
    output.cwDeepMerged = stats.merged;
    output.cwAcquireAvailable = available && bool(acquisition);
    output.cwAcquireAttempts = acquired.attempts;
    output.cwAcquireRejected = acquired.rejected;
    output.cwAcquireRecovered = recoveredCharacters;
    output.cwAcquireExpired = acquired.expired;
    output.cwAcquireLost = acquired.lost;
    output.cwAcquireBytes = bytes;
    output.cwAcquireSpectra = acquired.spectra;
    output.cwAcquireReusedSpectra = acquired.reusedSpectra;
    output.cwAcquireReusedFrames = acquired.reusedFrames;
    output.cwAcquireCandidates = acquired.candidates;
    output.cwAcquireTracked = acquired.tracked;
    portEXIT_CRITICAL(&snapshotLock);
  }

  uint64_t sampleClock(int64_t nowUs) const {
    const auto elapsedSamples = std::max<int64_t>(0, nowUs - latest.sampleUs) * Rate / Microseconds;
    return latest.sampleIndex + std::max<uint64_t>(latest.size, elapsedSamples);
  }

  void run() {
    if(!latest.size) return;
    if(!session.requested || latest.generation != session.generation) {
      repair.reset(session.generation, latest.sampleIndex + latest.size);
      resetAcquisition(latest.sampleIndex + latest.size);
      update(0, history.enabled);
      return;
    }
    if((!repair.pending() && !acquisition) || uxQueueMessagesWaiting(session.windows)) return;
    const int64_t started = esp_timer_get_time();
    if(repair.pending()) repair.work(sampleClock(started), read, this, publishEvent, this);
    else if(acquisition && history.enabled) {
      const auto end = latest.sampleIndex + latest.size;
      if(acquisition->pending() && started >= acquisitionDeadline) acquisition->cancel(true);
      if(!acquisition->pending() && end >= nextAcquisition && (multiple || end >= strongUntil || weakMarks >= 4)) {
        acquisition->start(latest.generation, end);
        nextAcquisition = end + 2 * Rate;
        acquisitionDeadline = started + 1500000;
      }
      if(acquisition->pending()) acquisition->work(read, this, publishRecovered, this);
    }
    update(esp_timer_get_time() - started, history.enabled);
  }
};

void decodeWindow(const Window &window, NavtexFramer &navtex) {
  const Config &cfg = session.config;
  const ats::AudioView view{session.buffers[window.index], window.size, Rate};
  ats::TextDecode message;
  const ats::TextRange textRange{window.textBegin, window.textBegin + ats::textWindowPlan(Rate, isPsk(cfg.mode)).step};
  switch(cfg.mode) {
    case Mode::Navtex: {
      if(!window.textBegin) navtex = {};
      const float mark = cfg.navtexMark;
      const float space = mark - 170;
      message = ats::decodeNavtexBlock(view, cfg.navtexReverse ? space : mark, cfg.navtexReverse ? mark : space,
                                       textRange, navtex.figures);
      if(!message.text.empty()) message.text = navtex.consume(message.text, cfg, window.sampleUs);
      break;
    }
    case Mode::Psk31:
    case Mode::Psk63:
    case Mode::Psk125:
    case Mode::Psk250:
      message = ats::decodePsk(view, cfg.pskTone, cfg.mode == Mode::Psk31 ? 31.25 :
                               cfg.mode == Mode::Psk63 ? 62.5 : cfg.mode == Mode::Psk125 ? 125.0 : 250.0, textRange);
      break;
    default:
      return;
  }
  publishText(window, message);
}

struct WsprReception {
  Window latest{};
  uint64_t originIndex = 0;
  int64_t originUs = 0;

  static void report(void *context, const ats::WsprMessage &message) {
    const auto &rx = *static_cast<const WsprReception *>(context);
    auto window = rx.latest;
    const auto sync = session.config.timeSync;
    const int64_t startUs = llround(message.startSeconds * Microseconds);
    const int64_t signalUs = rx.originUs + startUs;
    int64_t slot = NoUtc;
    float dt = NAN;
    if(window.utcUs && window.clockRevision == session.clockRevision && session.haveClock && sync != TimeSync::Signal) {
      constexpr int64_t period = 120 * Microseconds;
      const auto elapsed = int64_t(window.sampleIndex - rx.originIndex) * Microseconds / Rate;
      const auto utcStart = window.utcUs - elapsed + startUs;
      const auto nearest = (utcStart - Microseconds + period / 2) / period * period;
      const auto difference = utcStart - (nearest + Microseconds);
      if(std::abs(difference) <= 4500000) {
        slot = nearest;
        dt = float(difference) / Microseconds;
      }
    }
    if(sync == TimeSync::Utc && !slot) return;
    window.utcUs = slot;
    reportSignal(window.generation, Signal::Data, esp_timer_get_time(), 2200000);
    publish(window, message.audioHz, dt, NAN, message.sync, message.text, signalUs, 18,
            sync == TimeSync::Utc, NAN, message.confidence, message.driftHz, false, &message.station);
  }
};

struct PacketReception {
  Window latest{};
  uint64_t originIndex = 0;
  int64_t originUs = 0;

  static void report(void *context, const ats::PacketFrame &packet) {
    const auto &rx = *static_cast<const PacketReception *>(context);
    auto window = rx.latest;
    const auto elapsed = int64_t(window.sampleIndex - rx.originIndex) * Microseconds / Rate;
    const auto sampleUs = int64_t(packet.endSample) * Microseconds / Rate;
    const auto mono = rx.originUs + sampleUs;
    const auto utc = window.utcUs && window.clockRevision == session.clockRevision && session.haveClock ?
                     window.utcUs - elapsed + sampleUs : NoUtc;
    {
      const std::lock_guard<std::mutex> guard(packetMutex);
      if(!session.requested || window.generation != session.generation) return;
      memcpy(packetBytes.get() + packetHead * ats::PacketMaxBytes, packet.bytes.data(), packet.size);
      packetLog[packetHead] = {mono, utc, packet.size, packet.addresses};
      packetHead = (packetHead + 1) % PacketLogCount;
      packetCount = std::min(packetCount + 1, PacketLogCount);
    }
    window.utcUs = utc;
    reportSignal(window.generation, Signal::Data, mono, 1400000);
    ats::StationFields station{};
    const auto text = ats::formatPacket(packet, &station);
    publish(window, 1700, NAN, NAN, ats::PacketStream::baud, text.substr(0, 94), mono,
            18, false, NAN, NAN, NAN, false, &station);
  }
};

struct FramedReception {
  Window latest{};
  uint64_t originIndex = 0;
  int64_t originUs = 0;

  static void report(void *context, const ats::FramedFskMessage &frame) {
    const auto &rx = *static_cast<const FramedReception *>(context);
    auto window = rx.latest;
    const auto relative = int64_t(frame.startSample) * Microseconds / Rate;
    const auto elapsed = int64_t(window.sampleIndex - rx.originIndex) * Microseconds / Rate;
    const auto start = rx.originUs + relative;
    if(window.utcUs) window.utcUs += relative - elapsed;
    reportSignal(window.generation, Signal::Data, esp_timer_get_time(), 1600000);
    publish(window, frame.audioHz, NAN, NAN, frame.syncScore, frame.text, start,
            18, false, NAN, NAN, NAN, false, &frame.station);
  }
};

struct KeyboardReception {
  std::string text;
  int64_t lastPublish = 0;

  static void report(void *context, char value) {
    auto &reception = *static_cast<KeyboardReception *>(context);
    if(reception.text.size() < 160) reception.text += value;
  }

  void update(const Window &window, float center) {
    const auto now = window.sampleUs + int64_t(window.size) * Microseconds / Rate;
    if(text.empty() || (now - lastPublish < Microseconds && text.size() < 34 && text.back() != '\n')) return;
    publishText(window, {std::move(text), center, 0, NAN});
    text.clear();
    lastPublish = now;
  }
};

ats::FramedFskMode framedMode(Mode mode, unsigned js8Rate) {
  using Profile = ats::FramedFskMode;
  switch(mode) {
    case Mode::Jt9: return Profile::Jt9;
    case Mode::Jt65A: return Profile::Jt65A;
    case Mode::Jt65B: return Profile::Jt65B;
    case Mode::Fst4: return Profile::Fst4_60;
    case Mode::Fst4w: return Profile::Fst4w_120;
    case Mode::Jtty: return Profile::Jtty;
    default: return static_cast<Profile>(std::min(js8Rate, 3U));
  }
}

ats::KeyboardFskMode keyboardMode(Mode mode) {
  using Profile = ats::KeyboardFskMode;
  switch(mode) {
    case Mode::Olivia: return Profile::Olivia32_1000;
    case Mode::Domino11: return Profile::Domino11;
    case Mode::Domino16: return Profile::Domino16;
    default: return Profile::Mfsk16;
  }
}

void updateWspr(const ats::WsprStream &decoder, uint32_t workUs = 0) {
  const auto seconds = decoder.collectedSeconds();
  const auto expired = decoder.expiredStarts();
  const auto searching = decoder.searching();
  portENTER_CRITICAL(&snapshotLock);
  output.wsprSeconds = seconds;
  output.wsprExpiredStarts = expired;
  output.wsprSearching = searching;
  output.wsprWorkMaxUs = std::max(output.wsprWorkMaxUs, workUs);
  portEXIT_CRITICAL(&snapshotLock);
}

void decoderTask(void *) {
  std::unique_ptr<ats::Ft8Decoder> ft;
  std::unique_ptr<ats::WsprStream> wspr;
  WsprReception wsprReception;
  std::unique_ptr<ats::HellStream> hellDecoder;
  uint32_t hellGeneration = 0;
  std::unique_ptr<ats::PacketStream> packets;
  PacketReception packetReception;
  std::unique_ptr<ats::FramedFskStream> framed;
  FramedReception framedReception;
  std::unique_ptr<ats::KeyboardFskStream> keyboard;
  std::unique_ptr<ats::Mt63Stream> mt63;
  KeyboardReception keyboardReception;
  FtFollowUp followUp;
  std::unique_ptr<ats::DtmfDecoder> dtmf;
  std::unique_ptr<ats::CwStream> cw;
  std::unique_ptr<CwFollowUp> cwFollowUp;
  std::unique_ptr<ats::RttyStream> rtty;
  NavtexFramer navtex;
  std::unique_ptr<ats::SstvStream> sstvDecoder;
  std::unique_ptr<int16_t, decltype(&std::free)> imageScratch{nullptr, &std::free};
  ImageReceptionContext imageContext{session.generation};
  size_t imageScratchSamples = 0;
  std::unique_ptr<ats::WefaxStream> faxDecoder;
  const auto &cfg = session.config;
  uint64_t expectedIndex = 0;
  uint32_t previousGeneration = 0;
  bool havePrevious = false;
  bool cwNewLine = true;
  uint32_t seenCwFocus = 0;
  uint16_t activeCwFocus = 0;
  const auto overlap = isTextWindow(cfg.mode) ? ats::textWindowPlan(Rate, isPsk(cfg.mode)).overlap() : 0;
  try {
    if(isFt(cfg.mode)) {
      const auto protocol = cfg.mode == Mode::Ft8 ? ats::FtProtocol::Ft8 :
                            cfg.mode == Mode::Ft4 ? ats::FtProtocol::Ft4 : ats::FtProtocol::Ft2;
      ft = std::make_unique<ats::Ft8Decoder>(protocol);
      if(cfg.depth == Depth::AutoDeep) {
        const std::lock_guard<std::mutex> guard(recordingMutex);
        if(session.requested && !activeRecording && history.allocate()) {
          constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
          followUp.scratch.reset(static_cast<int16_t *>(heap_caps_malloc(FtTailSamples * sizeof(int16_t), caps)));
          if(!followUp.scratch) history.release();
        }
        followUp.enabled = true;
        portENTER_CRITICAL(&snapshotLock);
        output.deepAvailable = true;
        portEXIT_CRITICAL(&snapshotLock);
      }
    } else if(cfg.mode == Mode::Wspr) {
      wspr = std::make_unique<ats::WsprStream>(WsprReception::report, &wsprReception);
    } else if(cfg.mode == Mode::FeldHell) {
      hellDecoder = std::make_unique<ats::HellStream>(Rate, cfg.hellTone, publishHell, &hellGeneration);
    } else if(cfg.mode == Mode::Packet1200) {
      packets = std::make_unique<ats::PacketStream>(Rate, PacketReception::report, &packetReception);
    } else if(isFramedFsk(cfg.mode)) {
      framed = std::make_unique<ats::FramedFskStream>(framedMode(cfg.mode, cfg.js8Rate), FramedReception::report,
                                                    &framedReception, cfg.framedTone, cfg.expandJs8);
    } else if(isKeyboardFsk(cfg.mode)) {
      keyboard = std::make_unique<ats::KeyboardFskStream>(keyboardMode(cfg.mode), cfg.framedTone,
                                                        KeyboardReception::report, &keyboardReception, cfg.keyboardReverse);
    } else if(isMt63(cfg.mode)) {
      mt63 = std::make_unique<ats::Mt63Stream>(std::max(600U, unsigned(cfg.framedTone)), cfg.mode == Mode::Mt63Long,
                                            KeyboardReception::report, &keyboardReception);
    } else if(cfg.mode == Mode::Cw) {
      static_assert(CwChannels == ats::CwStream::channels);
      cw = std::make_unique<ats::CwStream>(Rate, cfg.cwTone, cfg.cwWpm, cfg.cwMultiple(), true, cfg.cwAcquireUpper);
      if(cfg.cwRepair) {
        const std::lock_guard<std::mutex> guard(recordingMutex);
        constexpr auto bytes = sizeof(ats::CwRepairWorkspace);
        if(session.requested && !activeRecording && history.allocate(bytes / sizeof(int16_t))) {
          auto *scratch = static_cast<ats::CwRepairWorkspace *>(
            heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
          if(scratch) {
            new(scratch) ats::CwRepairWorkspace;
            cwFollowUp.reset(new(std::nothrow) CwFollowUp(scratch, cfg.cwTone != 0, cwNewLine, cfg.cwDeepMultiple()));
            if(!cwFollowUp) std::free(scratch);
            else {
              try { cwFollowUp->acquisition = std::make_unique<ats::CwAcquisition>(cfg.cwTone, cfg.cwWpm,
                                                                                 cfg.cwAcquireUpper, cfg.cwDeepMultiple()); }
              catch(const std::bad_alloc &) { /* Keep the existing character repair available. */ }
              if(cfg.cwDeepMultiple() && !cwFollowUp->acquisition) cwFollowUp.reset();
            }
          }
          if(!cwFollowUp) history.release();
        }
        portENTER_CRITICAL(&snapshotLock);
        output.deepAvailable = bool(cwFollowUp);
        if(!cwFollowUp) ++output.pcmUnavailable;
        portEXIT_CRITICAL(&snapshotLock);
      }
    } else if(cfg.mode == Mode::Dtmf) {
      dtmf = std::make_unique<ats::DtmfDecoder>(Rate);
    } else if(isRtty(cfg.mode)) {
      constexpr float bauds[] = {45.454545f, 50.0f, 75.0f, 100.0f};
      const bool dwd = cfg.mode == Mode::RttyDwd;
      const float space = cfg.mark + (dwd ? cfg.dwdShift : cfg.shift);
      rtty = std::make_unique<ats::RttyStream>(Rate, cfg.reverse ? space : cfg.mark,
                                              cfg.reverse ? cfg.mark : space, dwd ? 50.0f : bauds[cfg.baud], cfg.afc);
    } else if(isImage(cfg.mode)) {
      const bool sstvMode = cfg.mode == Mode::Sstv;
      imageScratchSamples = sstvMode ? ats::SstvRepairSamples : ats::WefaxRepairSamples;
      if(sstvMode ? cfg.sstvRepair : cfg.faxRepair) {
        const std::lock_guard<std::mutex> guard(recordingMutex);
        if(session.requested && !activeRecording && history.allocate(imageScratchSamples)) {
          constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
          imageScratch.reset(static_cast<int16_t *>(heap_caps_malloc(imageScratchSamples * sizeof(int16_t), caps)));
          if(!imageScratch) history.release();
        }
      }
      if(sstvMode) {
        sstvDecoder = std::make_unique<ats::SstvStream>(Rate, publishSstv, &imageContext,
                                                       cfg.sstvMidFrameVis, cfg.sstvAfc, bool(imageScratch));
        sstvAfcHz = 0;
        sstvDeepActive = sstvDecoder->repairActive();
        if(imageScratch && !sstvDeepActive) {
          const std::lock_guard<std::mutex> guard(recordingMutex);
          imageScratch.reset();
          history.release();
        }
      } else
        faxDecoder = std::make_unique<ats::WefaxStream>(Rate, cfg.faxLpm, cfg.faxSlant * 0.1, cfg.faxReverse,
                                                       cfg.faxAutoPhase, publishWefax, &imageContext, bool(imageScratch), cfg.faxHorizontal);
    }
  } catch(const std::exception &) {
    session.requested = false;
    setState(State::Error);
  }
  while(session.requested) {
    Window window{};
    const auto wait = ((wspr && wspr->searching()) || (cwFollowUp && cwFollowUp->pending()))
                    ? TickType_t(1) : pdMS_TO_TICKS(40);
    if(xQueueReceive(session.windows, &window, wait) != pdTRUE) {
      if(cwFollowUp) cwFollowUp->run();
      if(ft) followUp.run();
      if(wspr && havePrevious && previousGeneration == session.generation && wspr->searching()) {
        const auto started = esp_timer_get_time();
        const auto deadline = started + 4500;
        const auto priorSync = wspr->syncEvidence();
        while(session.requested && previousGeneration == session.generation && !uxQueueMessagesWaiting(session.windows) &&
              esp_timer_get_time() < deadline && wspr->work()) {}
        if(wspr->syncEvidence() > priorSync && wspr->syncEvidence() >= .37f)
          reportSignal(previousGeneration, Signal::WsprSync, esp_timer_get_time(), 2400000);
        updateWspr(*wspr, esp_timer_get_time() - started);
      }
      if(imageScratch) {
        imageContext.deadline = esp_timer_get_time() + 18000;
        const auto repair = [&](auto &decoder) {
          decoder->runRepair(imageScratch.get(), imageScratchSamples, ImageReceptionContext::read,
                             ImageReceptionContext::cancelled, &imageContext);
        };
        if(sstvDecoder) {
          repair(sstvDecoder);
          sstvAfcHz = sstvDecoder->afcHz();
        }
        else repair(faxDecoder);
      }
      continue;
    }
    if(session.requested && window.generation == session.generation) {
      const int64_t started = esp_timer_get_time();
      try {
        const bool continuous = havePrevious && previousGeneration == window.generation &&
                                expectedIndex == window.sampleIndex;
        const bool knownImageGap = isImage(cfg.mode) && havePrevious && previousGeneration == window.generation &&
                                  window.sampleIndex > expectedIndex && window.sampleIndex - expectedIndex <= 2 * Rate;
        if(knownImageGap) {
          const auto missing = window.sampleIndex - expectedIndex;
          if(sstvDecoder) sstvDecoder->skip(missing);
          else faxDecoder->skip(missing);
        } else if(!continuous && isImage(cfg.mode)) {
          reportSignal(window.generation, Signal::None, 0, 0);
          if(havePrevious) {
            interruptImageAtGap(cfg.mode, previousGeneration);
            if(sstvDecoder) sstvDecoder->reset();
            else faxDecoder->reset();
          }
          imageContext = {window.generation, window.sampleIndex};
        }
        const bool restarted = !continuous && havePrevious;
        previousGeneration = window.generation;
        expectedIndex = window.sampleIndex + window.size - overlap;
        havePrevious = true;
        if(ft) {
          decodeFt(window, *ft, continuous, followUp);
        } else if(wspr) {
          if(!continuous) {
            wspr->reset();
            wsprReception.originIndex = window.sampleIndex;
            wsprReception.originUs = window.sampleUs;
            reportSignal(window.generation, Signal::None, 0, 0);
          }
          wsprReception.latest = window;
          wspr->push({session.buffers[window.index], window.size, Rate});
          updateWspr(*wspr);
        } else if(hellDecoder) {
          hellGeneration = window.generation;
          if(!continuous) {
            hellDecoder->reset();
            reportSignal(window.generation, Signal::None, 0, 0);
            if(restarted) {
              ats::HellColumn blank;
              blank.fill(255);
              publishHell(&hellGeneration, blank, false);
            }
          }
          hellDecoder->push({session.buffers[window.index], window.size, Rate});
        } else if(framed) {
          if(!continuous) {
            framed->reset();
            framedReception.originIndex = window.sampleIndex;
            framedReception.originUs = window.sampleUs;
            reportSignal(window.generation, Signal::None, 0, 0);
          }
          framedReception.latest = window;
          framed->push({session.buffers[window.index], window.size, Rate});
          if(framed->syncing())
            reportSignal(window.generation, Signal::FramedSync, esp_timer_get_time(), 650000);
        } else if(keyboard || mt63) {
          if(!continuous) {
            keyboardReception = {};
            reportSignal(window.generation, Signal::None, 0, 0);
          }
          const ats::AudioView audio{session.buffers[window.index], window.size, Rate};
          const auto receive = [&](auto &decoder) {
            if(!continuous) decoder->reset();
            decoder->push(audio);
            return decoder->syncing();
          };
          if(keyboard ? receive(keyboard) : receive(mt63))
            reportSignal(window.generation, Signal::FramedSync, esp_timer_get_time(), 650000);
          keyboardReception.update(window, cfg.framedTone);
        } else if(packets) {
          if(!continuous) {
            packets->reset();
            packetReception.originIndex = window.sampleIndex;
            packetReception.originUs = window.sampleUs;
            reportSignal(window.generation, Signal::None, 0, 0);
          }
          packetReception.latest = window;
          packets->push({session.buffers[window.index], window.size, Rate});
          if(packets->syncing())
            reportSignal(window.generation, Signal::PacketSync, window.sampleUs + window.size * Microseconds / Rate, 350000);
          const auto stats = packets->stats();
          portENTER_CRITICAL(&snapshotLock);
          output.packetFrames = stats.frames;
          output.packetBadFcs = stats.badFcs;
          output.packetMalformed = stats.malformed;
          portEXIT_CRITICAL(&snapshotLock);
        } else if(cw) {
          const uint32_t focusCommand = session.cwFocusCommand.load();
          bool focusChanged = false;
          if(focusCommand != seenCwFocus) {
            seenCwFocus = focusCommand;
            const uint16_t focus = focusCommand;
            const auto upper = session.cwUpper.load();
            bool failed = focus && (focus < ats::CwAcquisition::minTone || focus > upper);
            if(!failed && focus != activeCwFocus) {
              const float tone = focus ? focus : cfg.cwTone;
              try {
                auto stream = std::make_unique<ats::CwStream>(Rate, tone, cfg.cwWpm,
                                                               !focus && cfg.cwMultiple(), true, upper);
                std::unique_ptr<ats::CwAcquisition> acquisition;
                if(cwFollowUp && cwFollowUp->acquisition)
                  acquisition = std::make_unique<ats::CwAcquisition>(tone, cfg.cwWpm, upper,
                                                                     !focus && cfg.cwDeepMultiple());
                cw = std::move(stream);
                if(cwFollowUp) {
                  cwFollowUp->repair.reset(window.generation, window.sampleIndex, tone != 0);
                  cwFollowUp->multiple = !focus && cfg.cwDeepMultiple();
                  cwFollowUp->acquisition = std::move(acquisition);
                  cwFollowUp->latest = {};
                }
                activeCwFocus = focus;
                focusChanged = true;
              } catch(const std::bad_alloc &) {
                failed = true;
              }
            }
            portENTER_CRITICAL(&snapshotLock);
            if(session.requested && window.generation == session.generation) {
              output.cwFocusHz = activeCwFocus;
              output.cwFocusFailed = failed;
            }
            portEXIT_CRITICAL(&snapshotLock);
          }
          if(!continuous || focusChanged) {
            const auto upper = session.cwUpper.load();
            cw->setUpperTone(upper);
            cw->reset(window.sampleIndex);
            if(cwFollowUp) {
              if(cwFollowUp->latest.generation == window.generation)
                cwFollowUp->repair.finish(window.sampleIndex, CwFollowUp::publishEvent, cwFollowUp.get());
              cwFollowUp->repair.reset(window.generation, window.sampleIndex);
              cwFollowUp->resetAcquisition(window.sampleIndex);
              if(cwFollowUp->acquisition) cwFollowUp->acquisition->setUpperTone(upper);
            }
            cwNewLine = true;
            reportSignal(window.generation, Signal::None, 0, 0);
          }
          struct CwOutput {
            std::string text;
            uint64_t end = 0;
            float toneHz = 0, wpm = 0, quality = 0;
            bool first = false;
          };
          std::array<CwOutput, CwChannels> results;
          const ats::AudioView audio{session.buffers[window.index], window.size, Rate};
          if(cwFollowUp && !history.enabled) {
            cwFollowUp->setLatest(window);
            cwFollowUp->repair.finish(window.sampleIndex, CwFollowUp::publishEvent, cwFollowUp.get());
            cwFollowUp->update(0, false);
            cwFollowUp.reset();
          }
          if(cwFollowUp) {
            cwFollowUp->setLatest(window);
            // Keep the hold deadline even when LIVE blocks keep the task busy.
            if(cwFollowUp->repair.expire(cwFollowUp->sampleClock(started), CwFollowUp::publishEvent,
                                         cwFollowUp.get())) cwFollowUp->update(0, true);
            cw->push(audio, CwFollowUp::accept, cwFollowUp.get());
          } else {
            cw->push(audio, [](void *context, const ats::CwEvent &event) {
              auto &received = (*static_cast<decltype(results) *>(context))[event.channel];
              received.text += event.character;
              received.end = event.end;
              received.toneHz = event.toneHz;
              received.wpm = event.wpm;
              received.quality = event.quality;
              received.first |= event.first;
            }, &results);
          }
          const auto status = cw->status();
          const int64_t end = window.sampleUs + int64_t(window.size) * Microseconds / Rate;
          if(status.sync == ats::CwSync::Acquiring)
            reportSignal(window.generation, Signal::Tone, end, 450000);
          else if(status.sync == ats::CwSync::Locked)
            reportSignal(window.generation, Signal::Sync, end, 450000);
          std::array<CwChannelStatus, CwChannels> channels{};
          for(unsigned i = 0; i < results.size(); ++i) {
            const auto lane = cw->channelStatus(i);
            channels[i] = {lane.toneHz, lane.wpm, lane.sync};
            const auto &result = results[i];
            if(result.text.empty()) continue;
            const auto time = window.sampleUs + (int64_t(result.end) - int64_t(window.sampleIndex)) * Microseconds / Rate;
            reportSignal(window.generation, Signal::Data, end, 450000);
            const bool multi = !activeCwFocus && cfg.cwMultiple();
            publish(window, result.toneHz, 0, NAN, result.wpm, result.text, time, 18, false, NAN,
                    result.quality, NAN, multi ? !result.first : !cwNewLine, nullptr, multi ? i + 1 : 0);
            cwNewLine = false;
          }
          portENTER_CRITICAL(&snapshotLock);
          if(session.requested && window.generation == session.generation) {
            output.cwToneHz = status.toneHz;
            output.cwWpm = status.wpm;
            output.cwQuality = status.quality;
            output.cwSync = status.sync;
            output.cwChannels = cwFollowUp && cwFollowUp->multiple ? cwFollowUp->laneStatus() : channels;
          }
          portEXIT_CRITICAL(&snapshotLock);
        } else if(rtty) {
          if(!continuous) rtty->reset();
          publishText(window, rtty->push({session.buffers[window.index], window.size, Rate}));
        } else if(dtmf) {
          if(!continuous) dtmf->reset();
          const ats::AudioView audio{session.buffers[window.index], window.size, Rate};
          auto digits = dtmf->push(audio);
          publishText(window, {std::move(digits), NAN, NAN, dtmf->quality()});
        } else if(isImage(cfg.mode)) {
          if(sstvDecoder) {
            sstvDecoder->push(session.buffers[window.index], window.size);
            sstvAfcHz = sstvDecoder->afcHz();
          }
          else {
            faxDecoder->push(session.buffers[window.index], window.size);
            const auto status = faxDecoder->status();
            const std::lock_guard<std::mutex> guard(imageMutex);
            if(window.generation == session.generation) wefax.info.fax = status;
          }
        } else {
          if(!continuous) navtex = {};
          decodeWindow(window, navtex);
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
  followUp.discard();
  history.release();
  imageScratch.reset();
  followUp.scratch.reset();
  portENTER_CRITICAL(&snapshotLock);
  output.deepAvailable = false;
  portEXIT_CRITICAL(&snapshotLock);
  faxDecoder.reset();
  sstvDecoder.reset();
  dtmf.reset();
  cwFollowUp.reset();
  cw.reset();
  rtty.reset();
  wspr.reset();
  hellDecoder.reset();
  packets.reset();
  framed.reset();
  keyboard.reset();
  mt63.reset();
  ft.reset();
  session.decoding = false;
  vTaskDelete(nullptr);
}

void clearResources() {
  history.release();
  if(session.windows) { vQueueDelete(session.windows); session.windows = nullptr; }
  if(session.stamps) { vQueueDelete(session.stamps); session.stamps = nullptr; }
  for(auto &buffer : session.buffers) { free(buffer); buffer = nullptr; }
}

} // namespace

ImageInfo imageInfo(Mode mode) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  const auto &reception = imageReception(mode);
  auto info = reception.info;
  if(reception.image) info.previewSourceWidth = reception.image->width;
  if(mode == Mode::Sstv) {
    info.afcHz = sstvAfcHz;
    info.deepActive = sstvDeepActive;
  }
  return info;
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

std::shared_ptr<const ReceivedImage> exportImage(Mode mode, bool &busy) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  const auto &reception = imageReception(mode);
  busy = mode == Mode::Sstv && reception.saved &&
         reception.saved.use_count() > (reception.saved == reception.image ? 2 : 1);
  return busy ? nullptr : reception.saved;
}

unsigned hellPreview(uint8_t *columns, unsigned capacity) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  const unsigned count = std::min(capacity, hell.count);
  for(unsigned x = 0; x < count; ++x)
    memcpy(columns + x * ats::HellRows, hell.columns.get() + hellPosition(count - x) * ats::HellRows, ats::HellRows);
  return count;
}

String exportPackets() {
  const std::lock_guard<std::mutex> guard(packetMutex);
  String content;
  size_t capacity = 64;
  for(unsigned i = 0; i < packetCount; ++i) capacity += 64 + 4 * packetLog[i].size;
  if(!content.reserve(capacity)) return {};
  content = "utc_epoch_us\tstream_end_mono_us\tbytes\tframe\n";
  try {
    for(unsigned i = 0; i < packetCount; ++i) {
      const unsigned index = (packetHead + PacketLogCount - packetCount + i) % PacketLogCount;
      const auto &record = packetLog[index];
      ats::PacketFrame frame{};
      frame.size = record.size;
      frame.addresses = record.addresses;
      memcpy(frame.bytes.data(), packetBytes.get() + index * ats::PacketMaxBytes, frame.size);
      char header[64];
      snprintf(header, sizeof(header), "%lld\t%lld\t%u\t",
               (long long)record.utcUs, (long long)record.monoUs, frame.size);
      content += header;
      content += ats::formatPacket(frame).c_str();
      content += '\n';
    }
  } catch(const std::bad_alloc &) {
    return {};
  }
  return content;
}

std::shared_ptr<const ReceivedImage> exportHell(bool &busy) {
  const std::lock_guard<std::mutex> guard(imageMutex);
  busy = !hell.download.expired();
  if(busy || !hell.count) return {};
  try {
    auto image = std::make_shared<ReceivedImage>();
    image->width = (hell.count + 3) & ~3U;
    image->height = 2 * ats::HellRows;
    image->gray.reset(static_cast<uint8_t *>(heap_caps_malloc(image->width * image->height,
                                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    if(!image->gray) {
      busy = true;
      return {};
    }
    for(unsigned y = 0; y < image->height; ++y) {
      auto *dest = image->gray.get() + y * image->width;
      for(unsigned x = 0; x < hell.count; ++x)
        dest[x] = hell.columns.get()[hellPosition(hell.count - x) * ats::HellRows + y % ats::HellRows];
      std::fill(dest + hell.count, dest + image->width, uint8_t(255));
    }
    hell.download = image;
    return image;
  } catch(const std::bad_alloc &) {
    busy = true;
    return {};
  }
}

void finishWefax() {
  const std::lock_guard<std::mutex> guard(imageMutex);
  if(currentImageWindow(wefax.generation) && session.config.mode == Mode::Wefax && !wefax.info.complete) {
    wefax.info.partial = true;
    completeImage(wefax);
  }
}

RecordStart startRecording(unsigned seconds, uint32_t frequencyHz, uint8_t receiverMode) {
  if(!seconds || seconds > MaxRecordingSeconds) return RecordStart::InvalidDuration;
  if(!session.requested) return RecordStart::Inactive;
  const std::lock_guard<std::mutex> guard(recordingMutex);
  if(!session.requested) return RecordStart::Inactive;
  const uint32_t generation = session.generation;
  if(activeRecording || (readyRecording && readyRecording.use_count() > 1)) return RecordStart::Busy;
  std::shared_ptr<Recording> next;
  try {
    next = std::make_shared<Recording>();
  } catch(const std::bad_alloc &) {
    return RecordStart::NoMemory;
  }
  next->capacity = seconds * Rate;
  constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  const size_t bytes = next->capacity * sizeof(int16_t);
  next->pcm.reset(static_cast<int16_t *>(heap_caps_malloc(bytes, caps)));
  if(!next->pcm && history.enabled) {
    history.release();
    next->pcm.reset(static_cast<int16_t *>(heap_caps_malloc(bytes, caps)));
  }
  if(!next->pcm) return RecordStart::NoMemory;
  if(!session.requested || generation != session.generation) return RecordStart::Inactive;
  next->id = ++recordingId;
  next->frequencyHz = frequencyHz;
  next->generation = generation;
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
  session.cwUpper = config.cwAcquireUpper;
  session.cwFocusCommand = config.cwFocusHz;
  session.settleSince = millis();
  session.rfBusy = false;
  takeOverflow();
  session.stamps = xQueueCreate(32, sizeof(int64_t));
  const size_t samples = windowSize(config.mode);
  session.bufferCount = usesTimeSync(config.mode) || isStreamingDecoder(config.mode) || config.mode == Mode::Cw ||
                        config.mode == Mode::Dtmf || config.mode == Mode::Packet1200 ?
                        StreamBuffers : WindowBuffers;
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
  if(!session.stamps || (samples && (!session.windows || !buffersReady)) ||
     (config.mode == Mode::FeldHell && !startHell()) ||
     (config.mode == Mode::Packet1200 && !startPackets())) {
    clearResources();
    setState(State::Error);
    return false;
  }
  for(auto &owned : session.owned) owned = false;
  ++session.generation;
  if(isImage(config.mode)) {
    const std::lock_guard<std::mutex> guard(imageMutex);
    auto &reception = imageReception(config.mode);
    reception.image.reset();
    if(config.mode == Mode::Wefax) reception.saved.reset();
    reception.info = {reception.info.serial + 1, 0, 0, 0, false, false, false, 0, 0, false};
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
#ifdef ATS_LOCAL_FM_LAB
bool idle() { return !session.requested && !session.capturing && !session.decoding; }
#endif

void poll(bool validUtc) {
  session.haveClock = validUtc;
  static uint32_t observedGeneration = 0;
  const uint32_t generation = session.generation;
  if(observedGeneration != generation) {
    observedGeneration = generation;
    if(recordingRequested) {
      const std::lock_guard<std::mutex> guard(recordingMutex);
      if(activeRecording && activeRecording->generation != session.generation) sealRecordingLocked(true);
    }
    if(isImage(session.config.mode)) {
      const std::lock_guard<std::mutex> guard(imageMutex);
      if(imageReception(session.config.mode).generation != session.generation) interruptImageLocked(session.config.mode);
    }
  }
  if(!session.adcFault && !session.requested && !session.capturing && !session.decoding) clearResources();
}

void invalidate() {
  if(!session.requested) return;
  session.settleSince = millis();
  reportInputGap(InputGap::Rf);
}

void setRfBusy(bool busy) {
  if(session.rfBusy.exchange(busy) != busy) invalidate();
}

void setDial(uint32_t hz, int sideband) {
  session.dial = (hz << 2) | uint32_t(sideband + 1);
}
void setCwUpper(uint16_t hz) { session.cwUpper = hz; }

bool setCwFocus(uint16_t hz) {
  if(!session.requested || session.config.mode != Mode::Cw ||
     (hz && (hz < ats::CwAcquisition::minTone || hz > session.cwUpper.load()))) return false;
  const uint32_t revision = (session.cwFocusCommand.load() + 0x10000u) & 0xffff0000u;
  session.cwFocusCommand = revision | hz;
  return true;
}

bool digitalMonitoring() {
  if(!session.requested || session.rfBusy || !session.capturing) return false;
  portENTER_CRITICAL(&snapshotLock);
  const bool active = output.state == State::Receiving || output.state == State::Busy;
  portEXIT_CRITICAL(&snapshotLock);
  return active;
}

void snapshot(Snapshot &copy) {
  portENTER_CRITICAL(&snapshotLock);
  copy = output;
  copy.head = historyWrite;
  copy.pcmHistoryAvailable = history.enabled;
  portEXIT_CRITICAL(&snapshotLock);
  if(copy.signalUntilUs <= esp_timer_get_time()) copy.signal = Signal::None;
}

unsigned stationResultsSince(uint32_t &sequence, Result *results, unsigned capacity) {
  unsigned count = 0;
  portENTER_CRITICAL(&snapshotLock);
  if(!capacity) sequence = stationSequence;
  else {
    for(unsigned i = 0; i < output.count && count < capacity; ++i) {
      const auto &entry = output.history[(historyWrite + HistoryRows - output.count + i) % HistoryRows];
      if(!entry.sequence || int32_t(entry.sequence - sequence) <= 0) continue;
      results[count++] = entry;
      sequence = entry.sequence;
    }
  }
  portEXIT_CRITICAL(&snapshotLock);
  return count;
}

} // namespace digital
#endif
