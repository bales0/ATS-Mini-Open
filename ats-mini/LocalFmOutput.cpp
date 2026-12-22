#include "LocalFmOutput.h"

#ifdef ATS_LOCAL_FM_LAB
#include "Common.h"
#include "../dsp/local_fm/model/fm_channels.h"
#include "../dsp/local_fm/model/fm_waveform.cpp"

#include <algorithm>
#include <array>
#include <driver/gpio.h>
#include <driver/i2s_std.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/task.h>
#include <memory>
#ifdef ATS_LOCAL_FM_DIAG
#include <cinttypes>
#include <soc/gpio_reg.h>
#include <soc/io_mux_reg.h>
#include <soc/soc.h>
#endif

namespace ats::localfm {
namespace {

static_assert(PIN_LCD_BL == 38, "Local FM requires the V4/V4B backlight routing");
constexpr auto pin = static_cast<gpio_num_t>(PIN_LCD_BL);
constexpr std::size_t pcmBytesPerSecond = FmWaveform::pcmRate * sizeof(std::int16_t);
constexpr std::size_t streamQueueOptions[] = {4 * pcmBytesPerSecond, 240000, 144000};
constexpr std::size_t sampleBlock = 48;
constexpr std::size_t wordBlock = FmWaveform::wordsPerSecond / 1000;
constexpr unsigned dmaFrames = 500, dmaBuffers = 8;
constexpr std::uint32_t dmaBytes = dmaFrames * 2 * sizeof(std::uint32_t);
constexpr std::uint32_t serialBytesPerSecond = FmWaveform::serialRate / 8;
constexpr auto ioTicks = pdMS_TO_TICKS(20);

#ifdef ATS_LOCAL_FM_DIAG
enum class Api { Allocate, Pin, Init, Drive, Callback, Preload, Enable, Write, Disable, Release, Restore };
struct PinState {
  uint32_t mux, matrix, enable;
};
PinState pinState()
{
  return {REG_READ(IO_MUX_GPIO38_REG), REG_READ(GPIO_FUNC38_OUT_SEL_CFG_REG),
          (REG_READ(GPIO_ENABLE1_REG) >> (PIN_LCD_BL - 32)) & 1u};
}
struct OutputTrace {
  PinState before{}, detached{}, routed{}, active{}, restored{};
  i2s_chan_info_t info{};
  int infoError = ESP_ERR_INVALID_STATE;
  uint32_t calls = 0, failures = 0;
  int firstApi = -1, firstError = 0;
  uint32_t frames = 0, words = 0, preloaded = 0, written = 0, starvation = 0, shortWrites = 0;
  uint32_t peak = 0, generatedWord = 0, packMaxUs = 0, writeMaxUs = 0;
  uint64_t pcmSquares = 0;
  uint32_t pcmProbed = 0;
  uint32_t prefill = 0, stack = 0, internal = 0, largest = 0, psram = 0, dmaHeap = 0;
  int64_t enabledAt = 0, stoppedAt = 0;
} trace;
OutputTrace savedTrace;
struct DmaTrace {
  uint32_t blocks, overflows, sampled, nonzero, signature;
  uint64_t bytes;
} savedDma;
esp_err_t record(Api api, esp_err_t result)
{
  const auto bit = 1u << static_cast<unsigned>(api);
  trace.calls |= bit;
  if(result != ESP_OK) {
    trace.failures |= bit;
    if(trace.firstApi < 0) {
      trace.firstApi = static_cast<int>(api);
      trace.firstError = result;
    }
  }
  return result;
}
#define LFM_CALL(api, expression) record(Api::api, (expression))
#else
#define LFM_CALL(api, expression) (expression)
#endif

struct DmaStatus {
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  std::uint32_t sent = 0;
  bool starved = false;
  uint64_t bytes = 0;
  uint32_t sampled = 0, nonzero = 0, firstWord = 0, nextProbe = 1;
#ifdef ATS_LOCAL_FM_DIAG
  uint32_t overflow = 0, signature = 0;
#endif
  void reset()
  {
    portENTER_CRITICAL(&lock);
    sent = 0;
    starved = false;
    bytes = 0;
    sampled = nonzero = firstWord = 0;
    nextProbe = 1;
#ifdef ATS_LOCAL_FM_DIAG
    overflow = signature = 0;
#endif
    portEXIT_CRITICAL(&lock);
  }
  bool snapshot(std::uint32_t& blocks)
  {
    portENTER_CRITICAL(&lock);
    blocks = sent;
    const bool underrun = starved;
    portEXIT_CRITICAL(&lock);
    return underrun;
  }
};

// Keep callback storage alive even if the driver cannot release its channel.
DmaStatus dma;

bool IRAM_ATTR dmaBlockSent(i2s_chan_handle_t, i2s_event_data_t* event, void* context)
{
  auto& dma = *static_cast<DmaStatus*>(context);
  portENTER_CRITICAL_ISR(&dma.lock);
  ++dma.sent;
  dma.bytes += event->size;
  if(dma.sent == dma.nextProbe) {
    dma.nextProbe += 257; // Walk across the descriptor ring over successive probes.
    if(event->dma_buf && event->size >= 4 * sizeof(uint32_t)) {
      // Sample only while the driver still owns the completed descriptor.
      const auto* words = static_cast<const uint32_t*>(event->dma_buf);
      if(!dma.sampled) dma.firstWord = words[0];
      ++dma.sampled;
      dma.nonzero += (words[0] | words[1] | words[2] | words[3]) != 0;
#ifdef ATS_LOCAL_FM_DIAG
      dma.signature = (dma.signature << 1) ^ words[0] ^ words[1] ^ words[2] ^ words[3];
#endif
    }
  }
  portEXIT_CRITICAL_ISR(&dma.lock);
  return false;
}

bool IRAM_ATTR dmaQueueOverflow(i2s_chan_handle_t, i2s_event_data_t*, void* context)
{
  auto& dma = *static_cast<DmaStatus*>(context);
  portENTER_CRITICAL_ISR(&dma.lock);
  dma.starved = true;
#ifdef ATS_LOCAL_FM_DIAG
  ++dma.overflow;
#endif
  portEXIT_CRITICAL_ISR(&dma.lock);
  return false;
}

struct PinLease {
  std::uint32_t duty = 0;
  gpio_drive_cap_t drive = GPIO_DRIVE_CAP_DEFAULT;
  bool detached = false;
  bool take()
  {
    duty = ledcRead(PIN_LCD_BL);
    if(gpio_get_drive_capability(pin, &drive) != ESP_OK) return false;
    if(!ledcDetach(PIN_LCD_BL)) return false;
    detached = true;
    if(gpio_set_direction(pin, GPIO_MODE_OUTPUT) != ESP_OK) return false;
    gpio_set_level(pin, 0);
    return gpio_set_drive_capability(pin, GPIO_DRIVE_CAP_0) == ESP_OK;
  }
  bool restore()
  {
    if(!detached) return true;
    gpio_reset_pin(pin);
    return ledcAttach(PIN_LCD_BL, 16000, 8) && ledcWrite(PIN_LCD_BL, duty) &&
           gpio_set_drive_capability(pin, drive) == ESP_OK;
  }
};

struct Channel {
  i2s_chan_handle_t handle = nullptr;
  bool enabled = false;
  bool close()
  {
    const auto stopped = !enabled || LFM_CALL(Disable, i2s_channel_disable(handle)) == ESP_OK;
    const auto released = !handle || LFM_CALL(Release, i2s_del_channel(handle)) == ESP_OK;
    return stopped && released;
  }
};

} // namespace

#ifdef ATS_LOCAL_FM_DIAG
void FmOutput::resetDiagnostics()
{
  trace = {};
  dma.reset();
}

void FmOutput::saveDiagnostics()
{
  savedTrace = trace;
  portENTER_CRITICAL(&dma.lock);
  savedDma = {dma.sent, dma.overflow, dma.sampled, dma.nonzero, dma.signature, dma.bytes};
  portEXIT_CRITICAL(&dma.lock);
}

void FmOutput::printDiagnostics(unsigned session)
{
  const auto& trace = savedTrace;
  const auto printPin = [session](const char* stage, PinState state) {
    Serial.printf("LFM_DIAG id=%u gpio=%s mux=%08" PRIx32 " matrix=%08" PRIx32 " oe=%" PRIu32 "\n",
                  session, stage, state.mux, state.matrix, state.enable);
  };
  Serial.printf("LFM_DIAG id=%u tx port=%d info_err=%d clock=%u src_hz=%" PRIu32
                " mclk=%" PRIu32 " bclk=%" PRIu32 " dma_capacity=%" PRIu32 " calls=%" PRIx32
                " failures=%" PRIx32 " first=%d:%d\n",
                session, trace.info.id, trace.infoError, trace.info.clk_src, trace.info.sclk_hz,
                trace.info.mclk_hz, trace.info.bclk_hz, trace.info.total_dma_buf_size,
                trace.calls, trace.failures, trace.firstApi, trace.firstError);
  printPin("before", trace.before);
  printPin("detached", trace.detached);
  printPin("routed", trace.routed);
  printPin("active", trace.active);
  printPin("restored", trace.restored);
  const auto& [blocks, overflows, sampled, nonzero, signature, bytes] = savedDma;
  Serial.printf("LFM_DIAG id=%u dma blocks=%" PRIu32 " bytes=%" PRIu64 " overflow=%" PRIu32
                " sampled=%" PRIu32 " nonzero=%" PRIu32 " signature=%08" PRIx32 " active_us=%" PRId64
                " starvation=%" PRIu32 " short_write=%" PRIu32 "\n",
                session, blocks, bytes, overflows, sampled, nonzero, signature,
                trace.enabledAt ? trace.stoppedAt - trace.enabledAt : 0, trace.starvation, trace.shortWrites);
  Serial.printf("LFM_DIAG id=%u pcm frames=%" PRIu32 " probed=%" PRIu32 " sampled_peak=%" PRIu32
                " sampled_square_sum=%" PRIu64 " words=%" PRIu32 " sample_word=%08" PRIx32
                " prefill=%" PRIu32 " preload=%" PRIu32 " write=%" PRIu32 " pack_max_us=%" PRIu32
                " write_max_us=%" PRIu32 " stack=%" PRIu32 " internal=%" PRIu32 " largest=%" PRIu32
                " psram=%" PRIu32 " dma_heap=%" PRIu32 "\n",
                session, trace.frames, trace.pcmProbed, trace.peak, trace.pcmSquares,
                trace.words, trace.generatedWord, trace.prefill,
                trace.preloaded, trace.written, trace.packMaxUs, trace.writeMaxUs, trace.stack,
                trace.internal, trace.largest, trace.psram, trace.dmaHeap);
}
#endif

FmOutput::Summary FmOutput::summary() const
{
  portENTER_CRITICAL(&dma.lock);
  const Summary result{bclkHz_, dma.sent, dma.sampled, dma.nonzero, dma.firstWord, dma.bytes, activeUs_};
  portEXIT_CRITICAL(&dma.lock);
  return result;
}

bool FmOutput::supports(std::uint32_t hz)
{
  return canModulateChannel(hz, 45000);
}

bool FmOutput::start(std::uint32_t hz, bool stream, unsigned deviation)
{
  if(!supports(hz) || !done() || storage_ || !backlightReady()) return false;
  bclkHz_ = 0;
  activeUs_ = 0;
  dma.reset();
  auto reserve = [this](std::size_t bytes) {
    storage_ = static_cast<std::uint8_t*>(heap_caps_malloc(bytes + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    return storage_ != nullptr;
  };
  std::size_t queueBytes = 32768;
  if(stream)
  {
    for(auto bytes : streamQueueOptions)
    {
      if(!reserve(bytes)) continue;
      queueBytes = bytes;
      break;
    }
  }
  else reserve(queueBytes);
  if(!storage_) return false;
  prefillBytes_ = stream ? queueBytes * 3 / 4 : 24000;
  queue_ = xStreamBufferCreateStatic(queueBytes + 1, sizeof(std::int16_t), storage_, &queueControl_);
  if(!queue_) { release(); return false; }
  frequency_ = hz;
  deviation_ = deviation;
  stop_ = finished_ = permitted_ = false;
  played_ = 0;
  peakBufferMs_ = bufferMs_ = 0;
  done_ = false;
  result_ = Result::Buffering;
  if(xTaskCreatePinnedToCore(task, "local-fm", 6144, this, 4, nullptr, 1) == pdPASS) return true;
  done_ = true;
  result_ = Result::HardwareError;
  release();
  return false;
}

std::size_t FmOutput::push(const std::int16_t* samples, std::size_t frames)
{
  if(!queue_ || done() || stop_) return 0;
  const auto bytes = xStreamBufferSend(queue_, samples, frames * sizeof(*samples), pdMS_TO_TICKS(2));
  const auto queuedMs = unsigned(xStreamBufferBytesAvailable(queue_) * 1000 / pcmBytesPerSecond);
  if(queuedMs > peakBufferMs_.load()) peakBufferMs_ = queuedMs;
  return bytes / sizeof(*samples);
}

void FmOutput::release()
{
  requestStop();
  while(!done()) vTaskDelay(1);
  if(queue_) vStreamBufferDelete(queue_);
  queue_ = nullptr;
  heap_caps_free(storage_);
  storage_ = nullptr;
  bufferMs_ = 0;
}

void FmOutput::task(void* arg)
{
  auto* self = static_cast<FmOutput*>(arg);
  self->result_ = self->output();
  self->done_ = true;
  vTaskDelete(nullptr);
}

FmOutput::Result FmOutput::output()
{
  std::unique_ptr<std::uint32_t, decltype(&heap_caps_free)> table(static_cast<std::uint32_t*>(
      heap_caps_malloc(FmWaveform::tableWords * sizeof(std::uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), heap_caps_free);
  std::unique_ptr<std::uint32_t, decltype(&heap_caps_free)> words(static_cast<std::uint32_t*>(
      heap_caps_malloc(wordBlock * sizeof(std::uint32_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)), heap_caps_free);
  FmWaveform waveform;
  if(!words || !table) return Result::HardwareError;
  while(xStreamBufferBytesAvailable(queue_) < prefillBytes_ && !finished_ && !stop_) vTaskDelay(1);
#ifdef ATS_LOCAL_FM_DIAG
  trace.prefill = xStreamBufferBytesAvailable(queue_);
#endif
  if(stop_) return Result::Stopped;
  if(xStreamBufferBytesAvailable(queue_) < sampleBlock * sizeof(std::int16_t)) return Result::Finished;
  result_ = Result::Ready;
  while(!permitted_ && !stop_) vTaskDelay(1);
  if(stop_) return Result::Stopped;
  const auto carrier = channelCarrier(frequency_);
  if(!waveform.configure(table.get(), FmWaveform::tableWords, carrier.hz, deviation_, carrier.inverted))
    return Result::HardwareError;

  Channel channel;
  PinLease lease;
  int64_t enabledAt = 0;
  const auto run = [&]() {
    i2s_chan_config_t config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    config.dma_desc_num = dmaBuffers;
    config.dma_frame_num = dmaFrames;
    config.auto_clear_after_cb = true;
    if(LFM_CALL(Allocate, i2s_new_channel(&config, &channel.handle, nullptr)) != ESP_OK) return Result::HardwareError;
#ifdef ATS_LOCAL_FM_DIAG
    trace.before = pinState();
#endif
    if(LFM_CALL(Pin, lease.take() ? ESP_OK : ESP_FAIL) != ESP_OK) return Result::HardwareError;
#ifdef ATS_LOCAL_FM_DIAG
    trace.detached = pinState();
#endif
    i2s_std_config_t format{};
    format.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(FmWaveform::serialRate / 64);
    format.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
    format.slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    format.gpio_cfg.mclk = format.gpio_cfg.bclk = format.gpio_cfg.ws = format.gpio_cfg.din = I2S_GPIO_UNUSED;
    format.gpio_cfg.dout = pin;
    if(LFM_CALL(Init, i2s_channel_init_std_mode(channel.handle, &format)) != ESP_OK) return Result::HardwareError;
    if(LFM_CALL(Drive, gpio_set_drive_capability(pin, GPIO_DRIVE_CAP_0)) != ESP_OK) return Result::HardwareError;
    i2s_chan_info_t info{};
    const auto infoError = i2s_channel_get_info(channel.handle, &info);
    if(infoError == ESP_OK) bclkHz_ = info.bclk_hz;
#ifdef ATS_LOCAL_FM_DIAG
    trace.routed = pinState();
    trace.infoError = infoError;
    trace.info = info;
#endif
    i2s_event_callbacks_t callbacks{};
    callbacks.on_sent = dmaBlockSent;
    callbacks.on_send_q_ovf = dmaQueueOverflow;
    if(LFM_CALL(Callback, i2s_channel_register_event_callback(channel.handle, &callbacks, &dma)) != ESP_OK)
      return Result::HardwareError;

    const auto enable = [&]() {
      const auto result = LFM_CALL(Enable, i2s_channel_enable(channel.handle));
      if(result == ESP_OK) {
        enabledAt = esp_timer_get_time();
#ifdef ATS_LOCAL_FM_DIAG
        trace.enabledAt = enabledAt;
        trace.active = pinState();
#endif
      }
      return result == ESP_OK;
    };
    std::array<std::int16_t, sampleBlock> pcm{};
    std::uint32_t submitted = 0, sent = 0;
    std::uint64_t submittedBytes = 0;
    const auto refresh = [&]() {
      const auto underrun = dma.snapshot(sent);
      const auto transmittedBytes = std::uint64_t(sent) * dmaBytes;
      const auto frames = transmittedBytes * FmWaveform::pcmRate / serialBytesPerSecond;
      played_ = std::min<std::uint64_t>(submitted, frames);
      if(played() && result() == Result::Ready) result_ = Result::Playing;
      return underrun;
    };
    // Prime the complete DMA queue. Its buffer size is a multiple of the packed
    // block size only in aggregate. Send any remainder after enabling.
    while(!stop_) {
      if(refresh()) return Result::Underrun;
      std::size_t bytes = 0;
      const auto readStart = xTaskGetTickCount();
      auto *block = reinterpret_cast<std::uint8_t*>(pcm.data());
      do {
        const auto elapsed = xTaskGetTickCount() - readStart;
        const auto wait = finished_ || elapsed >= ioTicks ? 0 : ioTicks - elapsed;
        const auto received = xStreamBufferReceive(queue_, block + bytes, sizeof(pcm) - bytes, wait);
        bytes += received;
        if(!received) break;
      } while(!stop_ && bytes < sizeof(pcm));
      bufferMs_ = xStreamBufferBytesAvailable(queue_) * 1000 / pcmBytesPerSecond;
      if(stop_) break;
      if(bytes != sizeof(pcm)) {
        if(!finished_) {
#ifdef ATS_LOCAL_FM_DIAG
          ++trace.starvation;
#endif
          return Result::Starved;
        }
        if(!bytes) {
          if(!submitted) return Result::Finished;
          if(!channel.enabled)
          {
            if(stop_) return Result::Stopped;
            if(!enable()) return Result::HardwareError;
            channel.enabled = true;
          }
          const auto deadline = millis() + 20;
          while(!stop_)
          {
            refresh();
            if(std::uint64_t(sent) * dmaBytes >= submittedBytes) return Result::Finished;
            if(static_cast<std::int32_t>(deadline - millis()) <= 0) return Result::Underrun;
            vTaskDelay(1);
          }
          return Result::Stopped;
        }
        std::fill(pcm.begin() + bytes / sizeof(pcm[0]), pcm.end(), 0);
      }
#ifdef ATS_LOCAL_FM_DIAG
      const auto packStart = esp_timer_get_time();
#endif
      const auto packed = waveform.pack(pcm.data(), pcm.size(), words.get(), wordBlock);
#ifdef ATS_LOCAL_FM_DIAG
      trace.packMaxUs = std::max(trace.packMaxUs, uint32_t(esp_timer_get_time() - packStart));
      if((trace.frames % (48 * 128)) == 0) {
        for(const auto sample : pcm) {
          trace.peak = std::max(trace.peak, uint32_t(std::abs(int(sample))));
          trace.pcmSquares += int32_t(sample) * int32_t(sample);
        }
        trace.pcmProbed += pcm.size();
        if(packed.words) trace.generatedWord = *words;
      }
      trace.frames += bytes / sizeof(pcm[0]);
      trace.words += packed.words;
#endif
      if(packed.pcm != pcm.size()) return Result::HardwareError;
      const auto dataBytes = packed.words * sizeof(std::uint32_t);
      std::size_t written = 0;
      if(!channel.enabled) {
        const auto status = LFM_CALL(Preload, i2s_channel_preload_data(channel.handle, words.get(), dataBytes, &written));
#ifdef ATS_LOCAL_FM_DIAG
        trace.preloaded += written;
#endif
        if(status != ESP_OK)
          return Result::HardwareError;
        if(written == dataBytes) {
          submitted += bytes / sizeof(pcm[0]);
          submittedBytes += dataBytes;
          continue;
        }
        if(stop_) break;
        if(!enable()) return Result::HardwareError;
        channel.enabled = true;
      }
      std::size_t sent = 0;
      const auto* data = reinterpret_cast<const std::uint8_t*>(words.get()) + written;
#ifdef ATS_LOCAL_FM_DIAG
      const auto writeStart = esp_timer_get_time();
#endif
      const auto status = LFM_CALL(Write, i2s_channel_write(channel.handle, data, dataBytes - written, &sent, 20));
#ifdef ATS_LOCAL_FM_DIAG
      trace.writeMaxUs = std::max(trace.writeMaxUs, uint32_t(esp_timer_get_time() - writeStart));
      trace.written += sent;
      trace.shortWrites += sent != dataBytes - written;
#endif
      if(status != ESP_OK || sent != dataBytes - written) return Result::Underrun;
      submitted += bytes / sizeof(pcm[0]);
      submittedBytes += dataBytes;
    }
    return Result::Stopped;
  };
  const auto result = run();
  const auto closed = channel.close();
  const auto stoppedAt = esp_timer_get_time();
  if(enabledAt) activeUs_ = stoppedAt - enabledAt;
  const auto restored = LFM_CALL(Restore, lease.restore() ? ESP_OK : ESP_FAIL) == ESP_OK;
#ifdef ATS_LOCAL_FM_DIAG
  trace.stoppedAt = stoppedAt;
  trace.restored = pinState();
  trace.stack = uxTaskGetStackHighWaterMark(nullptr);
  trace.internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  trace.largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  trace.psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  trace.dmaHeap = heap_caps_get_free_size(MALLOC_CAP_DMA);
#endif
  backlightReady_ = closed && restored;
  return backlightReady() ? result : Result::HardwareError;
}

} // namespace ats::localfm
#endif
