#include <Arduino.h>
#include <SI4735.h>
#include <WiFi.h>
#include <Wire.h>
#include <algorithm>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_continuous.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <inttypes.h>

#if !CONFIG_IDF_TARGET_ESP32S3
#error "The ADC1 probe pin map requires an ATS Mini V4/V4B with ESP32-S3."
#endif

constexpr int AudioPin = 4;
constexpr int BatteryPin = 12;
constexpr adc_channel_t AudioChannel = ADC_CHANNEL_3;
constexpr adc_channel_t BatteryChannel = ADC_CHANNEL_1;
constexpr adc_atten_t BatteryAttenuation = ADC_ATTEN_DB_12;
constexpr int AmpEnablePin = 10;
constexpr int ClampPin = 3;
constexpr int ReceiverPowerPin = 15;
constexpr int ReceiverResetPin = 16;
constexpr int SclPin = 17;
constexpr int SdaPin = 18;
constexpr uint32_t SampleRate = 48000;
constexpr uint32_t FrameSize = 512;
constexpr uint32_t PoolSize = 8192;
constexpr uint32_t RecordSamples = 15 * SampleRate;
constexpr int64_t RecordTimeoutUs = 20000000;
constexpr size_t BatterySamples = 16;
constexpr size_t BatteryMinimum = 8;
constexpr size_t BatteryAttempts = 64;

static SI4735 receiver;
static adc_continuous_handle_t capture;
static bool captureRunning;
static adc_oneshot_unit_handle_t battery;
static adc_cali_handle_t batteryCalibration;
static portMUX_TYPE overflowLock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t overflows;
static bool receiverReady;
static bool hardMute;
static bool clampActive;
static bool wifiActive;
static uint16_t frequency = 10000;
static uint64_t samplesTotal;
static int64_t windowStart;

struct AudioWindow {
  uint32_t count = 0;
  uint32_t invalid = 0;
  uint32_t rail = 0;
  uint16_t minimum = 4095;
  uint16_t maximum = 0;
  uint64_t sum = 0;
};

static AudioWindow audio;
static int16_t *recording;

static void reportError(const char *operation, esp_err_t error) {
  Serial.printf("%s: %s\n", operation, esp_err_to_name(error));
}

static bool IRAM_ATTR onOverflow(adc_continuous_handle_t,
                                const adc_continuous_evt_data_t *, void *) {
  portENTER_CRITICAL_ISR(&overflowLock);
  ++overflows;
  portEXIT_CRITICAL_ISR(&overflowLock);
  return false;
}

static uint32_t takeOverflows() {
  portENTER_CRITICAL(&overflowLock);
  const uint32_t count = overflows;
  overflows = 0;
  portEXIT_CRITICAL(&overflowLock);
  return count;
}

static esp_err_t releaseCapture() {
  if (!captureRunning) return ESP_ERR_INVALID_STATE;
  captureRunning = false;
  esp_err_t error = adc_continuous_stop(capture);
  if (error == ESP_OK) error = adc_continuous_deinit(capture);
  if (error == ESP_OK) capture = nullptr;
  return error;
}

static void stopCapture() {
  if (!captureRunning) return;
  const esp_err_t error = releaseCapture();
  if (error == ESP_OK) {
    Serial.printf("Audio stopped: samples=%" PRIu64 ", pending_overflows=%" PRIu32 "\n",
                  samplesTotal + audio.count, takeOverflows());
  } else {
    reportError("Could not stop ADC1; reset the probe", error);
  }
}

static bool startCapture() {
  if (capture) return false;
  adc_continuous_handle_cfg_t pool = {};
  pool.max_store_buf_size = PoolSize;
  pool.conv_frame_size = FrameSize;
  esp_err_t error = adc_continuous_new_handle(&pool, &capture);
  if (error != ESP_OK) {
    reportError("ADC1 allocation", error);
    return false;
  }

  adc_digi_pattern_config_t channel = {};
  channel.atten = ADC_ATTEN_DB_6;
  channel.channel = AudioChannel;
  channel.unit = ADC_UNIT_1;
  channel.bit_width = ADC_BITWIDTH_12;
  adc_continuous_config_t config = {};
  config.pattern_num = 1;
  config.adc_pattern = &channel;
  config.sample_freq_hz = SampleRate;
  config.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  config.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
  adc_continuous_evt_cbs_t callbacks = {};
  callbacks.on_pool_ovf = onOverflow;

  error = adc_continuous_config(capture, &config);
  if (error == ESP_OK) error = adc_continuous_register_event_callbacks(capture, &callbacks, nullptr);
  takeOverflows();
  windowStart = esp_timer_get_time();
  if (error == ESP_OK) error = adc_continuous_start(capture);
  if (error != ESP_OK) {
    reportError("ADC1 start", error);
    const esp_err_t cleanup = adc_continuous_deinit(capture);
    if (cleanup != ESP_OK) reportError("ADC1 cleanup; reset the probe", cleanup);
    else capture = nullptr;
    return false;
  }

  captureRunning = true;
  audio = AudioWindow{};
  samplesTotal = 0;
  return true;
}

static void startRecording() {
  if (capture) {
    Serial.println("PCM1 ERROR ADC busy; stop measurement with x, or reset the probe after an ADC failure");
    return;
  }
  recording = static_cast<int16_t *>(heap_caps_malloc(RecordSamples * sizeof(*recording),
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!recording) {
    Serial.println("PCM1 ERROR insufficient contiguous PSRAM for 15 seconds");
    return;
  }
  Serial.print("\nPCM1 CAPTURE\n");
  if (!startCapture()) {
    free(recording);
    recording = nullptr;
    Serial.println("PCM1 ERROR ADC start failed");
  }
}

static bool sendPcm(const uint8_t *data, size_t remaining, uint32_t started) {
  while (remaining && millis() - started < 30000) {
    const int space = Serial.availableForWrite();
    if (space <= 0) {
      delay(1);
      continue;
    }
    const size_t count = std::min({remaining, size_t{1024}, static_cast<size_t>(space)});
    const size_t sent = Serial.write(data, count);
    data += sent;
    remaining -= sent;
    if (sent < count) delay(1);
  }
  return remaining == 0;
}

static void finishRecording(const char *failure) {
  const int64_t elapsed = esp_timer_get_time() - windowStart;
  const esp_err_t error = releaseCapture();
  const uint32_t overflowEvents = takeOverflows();
  if (error != ESP_OK) failure = "ADC stop failed; reset the probe";
  else if (overflowEvents) failure = "ADC pool overflow; recording discarded";
  if (failure) {
    Serial.printf("\nPCM1 ERROR %s\n", failure);
  } else {
    const size_t bytes = RecordSamples * sizeof(*recording);
    const auto *pcm = reinterpret_cast<const uint8_t *>(recording);
    const uint32_t crc = esp_rom_crc32_le(0, pcm, bytes);
    char header[128];
    const int length = snprintf(header, sizeof(header), "\nPCM1 DATA %" PRIu32 " %" PRIu32 " %" PRId64
                                " %" PRIu32 " %08" PRIx32 "\n",
                                SampleRate, RecordSamples, elapsed, audio.rail, crc);
    const uint32_t started = millis();
    if (length > 0 && static_cast<size_t>(length) < sizeof(header) &&
        sendPcm(reinterpret_cast<const uint8_t *>(header), length, started)) {
      sendPcm(pcm, bytes, started);
    }
  }
  free(recording);
  recording = nullptr;
}

static void pollCapture() {
  if (!captureRunning) return;
  alignas(adc_digi_output_data_t) uint8_t frame[FrameSize];
  for (int batch = 0; batch < 16; ++batch) {
    uint32_t bytes = 0;
    const esp_err_t error = adc_continuous_read(capture, frame, sizeof(frame), &bytes, 0);
    if (error == ESP_ERR_TIMEOUT) break;
    if (error != ESP_OK) {
      if (recording) finishRecording("ADC read failed; recording discarded");
      else {
        reportError("ADC1 read failure; audio window invalid", error);
        stopCapture();
      }
      return;
    }
    if (bytes % SOC_ADC_DIGI_RESULT_BYTES != 0) {
      if (recording) {
        finishRecording("invalid ADC frame; recording discarded");
        return;
      }
      ++audio.invalid;
    }
    for (uint32_t offset = 0; offset + SOC_ADC_DIGI_RESULT_BYTES <= bytes;
         offset += SOC_ADC_DIGI_RESULT_BYTES) {
      adc_digi_output_data_t sample;
      memcpy(&sample, &frame[offset], sizeof(sample));
      if (sample.type2.unit != ADC_UNIT_1 || sample.type2.channel != AudioChannel) {
        if (recording) {
          finishRecording("unexpected ADC channel; recording discarded");
          return;
        }
        ++audio.invalid;
        continue;
      }
      const uint16_t value = sample.type2.data;
      audio.rail += value == 0 || value == 4095;
      if (recording) {
        recording[audio.count++] = static_cast<int16_t>((static_cast<int>(value) - 2048) * 16);
        if (audio.count == RecordSamples) {
          finishRecording(nullptr);
          return;
        }
        continue;
      }
      ++audio.count;
      audio.minimum = std::min(audio.minimum, value);
      audio.maximum = std::max(audio.maximum, value);
      audio.sum += value;
    }
  }

  const int64_t now = esp_timer_get_time();
  if (recording) {
    if (now - windowStart >= RecordTimeoutUs) finishRecording("ADC recording timed out");
    return;
  }
  if (now - windowStart < 1000000) return;
  const uint32_t overflowEvents = takeOverflows();
  samplesTotal += audio.count;
  const bool valid = audio.count && !audio.invalid && !overflowEvents;
  Serial.printf("audio t_us=%" PRId64 " n=%" PRIu32 " total=%" PRIu64 " rate=%.1f min=%d mean=%.1f max=%d "
                "rail=%" PRIu32 " invalid=%" PRIu32 " pool_overflow=%" PRIu32 " valid=%u\n",
                now, audio.count, samplesTotal,
                audio.count * 1000000.0 / (now - windowStart),
                audio.count ? audio.minimum : -1,
                audio.count ? static_cast<double>(audio.sum) / audio.count : -1.0,
                audio.count ? audio.maximum : -1, audio.rail, audio.invalid, overflowEvents,
                static_cast<unsigned>(valid));
  audio = AudioWindow{};
  windowStart = now;
}

static void initBattery() {
  adc_oneshot_unit_init_cfg_t unitConfig = {};
  unitConfig.unit_id = ADC_UNIT_2;
  esp_err_t error = adc_oneshot_new_unit(&unitConfig, &battery);
  if (error != ESP_OK) {
    reportError("ADC2 allocation", error);
    return;
  }
  adc_oneshot_chan_cfg_t channelConfig = {};
  channelConfig.atten = BatteryAttenuation;
  channelConfig.bitwidth = ADC_BITWIDTH_12;
  error = adc_oneshot_config_channel(battery, BatteryChannel, &channelConfig);
  if (error != ESP_OK) {
    reportError("ADC2 config", error);
    adc_oneshot_del_unit(battery);
    battery = nullptr;
    return;
  }

  adc_cali_curve_fitting_config_t config = {};
  config.unit_id = ADC_UNIT_2;
  config.chan = BatteryChannel;
  config.atten = BatteryAttenuation;
  config.bitwidth = ADC_BITWIDTH_12;
  error = adc_cali_create_scheme_curve_fitting(&config, &batteryCalibration);
  if (error != ESP_OK) reportError("ADC2 calibration unavailable; raw counts only", error);
}

static void pollBattery() {
  if (!battery) return;
  static uint32_t nextRead;
  static uint32_t lastValid;
  static bool hasValid;
  static int values[BatterySamples];
  static size_t attempts, count, timeouts, failures;
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - nextRead) < 0) return;

  int raw = 0;
  const esp_err_t error = adc_oneshot_read(battery, BatteryChannel, &raw);
  ++attempts;
  if (error == ESP_ERR_TIMEOUT) ++timeouts;
  else if (error != ESP_OK || raw <= 0 || raw >= 4095) ++failures;
  else values[count++] = raw;

  if (count < BatterySamples && attempts < BatteryAttempts) {
    nextRead = now + 5 + (attempts * 7) % 16;
    return;
  }
  if (!recording) {
    Serial.printf("battery GPIO12 n=%zu attempts=%zu timeouts=%zu errors_or_rails=%zu",
                  count, attempts, timeouts, failures);
  }
  if (count >= BatteryMinimum) {
    if (!recording) {
      std::sort(values, values + count);
      const int median = (values[(count - 1) / 2] + values[count / 2]) / 2;
      int millivolts = 0;
      Serial.printf(" median_raw=%d", median);
      if (batteryCalibration && adc_cali_raw_to_voltage(batteryCalibration, median, &millivolts) == ESP_OK) {
        Serial.printf(" node_mV=%d", millivolts);
      }
    }
    lastValid = now;
    hasValid = true;
  } else if (!recording) {
    Serial.printf(" invalid=1 stale=%u", static_cast<unsigned>(!hasValid || now - lastValid >= 30000));
    if (hasValid) Serial.printf(" last_valid_age_ms=%lu", static_cast<unsigned long>(now - lastValid));
  }
  if (!recording) Serial.println();
  attempts = count = timeouts = failures = 0;
  nextRead = now + 5000;
}

static void tune(int direction) {
  if (capture) {
    Serial.println("Stop capture (x) before retuning.");
    return;
  }
  if (!receiverReady) {
    digitalWrite(ReceiverPowerPin, HIGH);
    delay(100);
    Wire.begin(SdaPin, SclPin, 100000);
    if (!receiver.getDeviceI2CAddress(ReceiverResetPin)) {
      digitalWrite(ReceiverPowerPin, LOW);
      Serial.println("Si4732 absent; receiver power disabled.");
      return;
    }
    receiver.setup(ReceiverResetPin, FM_CURRENT_MODE);
    receiverReady = true;
  }
  frequency = std::max(8750, std::min(10800, frequency + direction * 10));
  receiver.setFM(8750, 10800, frequency, 10);
  receiver.setVolume(20);
  receiver.setAudioMute(hardMute);
  Serial.printf("FM %.2f MHz, RX_VOLUME=20, AMP_EN=0\n", frequency / 100.0);
}

static void toggleWifi() {
  if (wifiActive) {
    WiFi.softAPdisconnect(true);
    wifiActive = false;
    Serial.println("Wi-Fi off");
    return;
  }
  char password[17];
  snprintf(password, sizeof(password), "%08lx%08lx", static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()));
  wifiActive = WiFi.softAP("ATS-Mini-ADC1-Probe", password, 6, 0, 1);
  if (wifiActive) {
    Serial.printf("Lab AP ATS-Mini-ADC1-Probe, WPA key %s, IP %s\n", password,
                  WiFi.softAPIP().toString().c_str());
  } else {
    WiFi.mode(WIFI_OFF);
    Serial.println("Could not start lab AP");
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(AudioPin, INPUT);
  pinMode(BatteryPin, INPUT);
  pinMode(AmpEnablePin, OUTPUT);
  digitalWrite(AmpEnablePin, LOW);
  pinMode(ClampPin, OUTPUT);
  digitalWrite(ClampPin, LOW);
  pinMode(ReceiverPowerPin, OUTPUT);
  digitalWrite(ReceiverPowerPin, LOW);
  WiFi.persistent(false);
  initBattery();
}

void loop() {
  pollCapture();
  pollBattery();
  if (Serial.available() > 0) {
    const int command = Serial.read();
    if (recording) {
      if (command == 'x') finishRecording("recording cancelled");
      delay(1);
      return;
    }
    switch (command) {
      case 's':
        if (startCapture()) Serial.println("Audio started: ADC1 GPIO4, 48000 samples/s nominal, 6 dB, raw 12-bit");
        break;
      case 'p': startRecording(); break;
      case 'x': stopCapture(); break;
      case 'f': tune(0); break;
      case '+': tune(1); break;
      case '-': tune(-1); break;
      case 'w': toggleWifi(); break;
      case 'c':
        clampActive = !clampActive;
        digitalWrite(ClampPin, clampActive ? HIGH : LOW);
        Serial.printf("Analog clamp=%u\n", static_cast<unsigned>(clampActive));
        break;
      case 'm':
        if (receiverReady) {
          hardMute = !hardMute;
          receiver.setAudioMute(hardMute);
          Serial.printf("Receiver hard mute=%u\n", static_cast<unsigned>(hardMute));
        }
        break;
      case '?':
        Serial.printf("ADC1_MOD probe flash=%" PRIu32 " psram=%" PRIu32 " heap=%" PRIu32 ", AMP_EN=0\n",
                      ESP.getFlashChipSize(), ESP.getPsramSize(), ESP.getFreeHeap());
        Serial.println("f FM, +/- tune 100 kHz, s audio stats, p record 15 s PCM, x stop, w lab Wi-Fi AP, c clamp, m hard mute");
        break;
    }
  }
  delay(1);
}
