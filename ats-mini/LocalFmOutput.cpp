#include "LocalFmOutput.h"

#ifdef ATS_LOCAL_FM_LAB
#include "Common.h"
#include "../dsp/local_fm/model/fm_waveform.cpp"

#include <algorithm>
#include <array>
#include <driver/gpio.h>
#include <driver/i2s_std.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <freertos/task.h>
#include <memory>

namespace ats::localfm {
namespace {

static_assert(PIN_LCD_BL == 38, "Local FM requires the V4/V4B backlight routing");
constexpr auto pin = static_cast<gpio_num_t>(PIN_LCD_BL);
constexpr std::size_t queueBytes = 32768;
constexpr std::size_t prefillBytes = 24000;
constexpr std::size_t sampleBlock = 48;
constexpr std::size_t wordBlock = FmWaveform::wordsPerSecond / 1000;
constexpr unsigned dmaFrames = 500, dmaBuffers = 8;
constexpr std::uint32_t dmaBytes = dmaFrames * 2 * sizeof(std::uint32_t);
constexpr std::uint32_t serialBytesPerSecond = FmWaveform::serialRate / 8;
constexpr auto ioTicks = pdMS_TO_TICKS(20);

struct DmaStatus {
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  std::uint32_t sent = 0;
  bool starved = false;
  void reset()
  {
    portENTER_CRITICAL(&lock);
    sent = 0;
    starved = false;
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

bool IRAM_ATTR dmaBlockSent(i2s_chan_handle_t, i2s_event_data_t*, void* context)
{
  auto& dma = *static_cast<DmaStatus*>(context);
  portENTER_CRITICAL_ISR(&dma.lock);
  ++dma.sent;
  portEXIT_CRITICAL_ISR(&dma.lock);
  return false;
}

bool IRAM_ATTR dmaQueueOverflow(i2s_chan_handle_t, i2s_event_data_t*, void* context)
{
  auto& dma = *static_cast<DmaStatus*>(context);
  portENTER_CRITICAL_ISR(&dma.lock);
  dma.starved = true;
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
    const auto stopped = !enabled || i2s_channel_disable(handle) == ESP_OK;
    const auto released = !handle || i2s_del_channel(handle) == ESP_OK;
    return stopped && released;
  }
};

} // namespace

bool FmOutput::supports(std::uint32_t hz)
{
  return hz >= minimumHz && hz <= maximumHz && (hz - minimumHz) % stepHz == 0;
}

bool FmOutput::start(std::uint32_t hz)
{
  if(!supports(hz) || !done() || storage_ || !backlightReady()) return false;
  storage_ = static_cast<std::uint8_t*>(heap_caps_malloc(queueBytes + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if(!storage_) return false;
  queue_ = xStreamBufferCreateStatic(queueBytes + 1, sizeof(std::int16_t), storage_, &queueControl_);
  if(!queue_) { release(); return false; }
  frequency_ = hz;
  stop_ = finished_ = permitted_ = false;
  played_ = 0;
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
  return xStreamBufferSend(queue_, samples, frames * sizeof(*samples), pdMS_TO_TICKS(2)) / sizeof(*samples);
}

void FmOutput::release()
{
  requestStop();
  while(!done()) vTaskDelay(1);
  if(queue_) vStreamBufferDelete(queue_);
  queue_ = nullptr;
  heap_caps_free(storage_);
  storage_ = nullptr;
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
  if(!words || !waveform.configure(table.get(), FmWaveform::tableWords, frequency_ - 80000000, 25000))
    return Result::HardwareError;
  while(xStreamBufferBytesAvailable(queue_) < prefillBytes && !finished_ && !stop_) vTaskDelay(1);
  if(stop_) return Result::Stopped;
  if(xStreamBufferBytesAvailable(queue_) < sampleBlock * sizeof(std::int16_t)) return Result::Finished;
  result_ = Result::Ready;
  while(!permitted_ && !stop_) vTaskDelay(1);
  if(stop_) return Result::Stopped;

  Channel channel;
  PinLease lease;
  dma.reset();
  const auto run = [&]() {
    i2s_chan_config_t config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    config.dma_desc_num = dmaBuffers;
    config.dma_frame_num = dmaFrames;
    config.auto_clear_after_cb = true;
    if(i2s_new_channel(&config, &channel.handle, nullptr) != ESP_OK || !lease.take()) return Result::HardwareError;
    i2s_std_config_t format{};
    format.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(FmWaveform::serialRate / 64);
    format.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
    format.slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    format.gpio_cfg.mclk = format.gpio_cfg.bclk = format.gpio_cfg.ws = format.gpio_cfg.din = I2S_GPIO_UNUSED;
    format.gpio_cfg.dout = pin;
    if(i2s_channel_init_std_mode(channel.handle, &format) != ESP_OK) return Result::HardwareError;
    if(gpio_set_drive_capability(pin, GPIO_DRIVE_CAP_0) != ESP_OK) return Result::HardwareError;
    i2s_event_callbacks_t callbacks{};
    callbacks.on_sent = dmaBlockSent;
    callbacks.on_send_q_ovf = dmaQueueOverflow;
    if(i2s_channel_register_event_callback(channel.handle, &callbacks, &dma) != ESP_OK)
      return Result::HardwareError;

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
      auto bytes = xStreamBufferReceive(queue_, pcm.data(), sizeof(pcm), ioTicks);
      if(stop_) break;
      if(bytes != sizeof(pcm)) {
        if(!finished_) return Result::Underrun;
        if(!bytes) {
          if(!submitted) return Result::Finished;
          if(!channel.enabled)
          {
            if(stop_) return Result::Stopped;
            if(i2s_channel_enable(channel.handle) != ESP_OK) return Result::HardwareError;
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
      const auto packed = waveform.pack(pcm.data(), pcm.size(), words.get(), wordBlock);
      if(packed.pcm != pcm.size()) return Result::HardwareError;
      const auto dataBytes = packed.words * sizeof(std::uint32_t);
      std::size_t written = 0;
      if(!channel.enabled) {
        if(i2s_channel_preload_data(channel.handle, words.get(), dataBytes, &written) != ESP_OK)
          return Result::HardwareError;
        if(written == dataBytes) {
          submitted += bytes / sizeof(pcm[0]);
          submittedBytes += dataBytes;
          continue;
        }
        if(stop_) break;
        if(i2s_channel_enable(channel.handle) != ESP_OK) return Result::HardwareError;
        channel.enabled = true;
      }
      std::size_t sent = 0;
      const auto* data = reinterpret_cast<const std::uint8_t*>(words.get()) + written;
      if(i2s_channel_write(channel.handle, data, dataBytes - written, &sent, 20) != ESP_OK ||
         sent != dataBytes - written) return Result::Underrun;
      submitted += bytes / sizeof(pcm[0]);
      submittedBytes += dataBytes;
    }
    return Result::Stopped;
  };
  const auto result = run();
  const auto closed = channel.close();
  const auto restored = lease.restore();
  backlightReady_ = closed && restored;
  return backlightReady() ? result : Result::HardwareError;
}

} // namespace ats::localfm
#endif
