#include "Web.h"
#include "Common.h"
#include "DxStations.h"
#include "DxWorldLand.h"
#include "DxDatabaseUpdate.h"
#include "DxLog.h"
#include "DxConditions.h"
#include "Digital.h"
#include "InternetRadio.h"
#include "RadioCatalog.h"
#ifdef ATS_UNIVERSAL
#include <station_playlist.h>
#include <esp_heap_caps.h>
#endif
#ifdef ATS_ADC1_MOD
#include "DigitalEngine.h"
#include <AtsOpenDsp.h>
#include <array>
#include <cmath>
#include <esp_rom_crc.h>
#endif
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"
#include "Menu.h"
#include "Memories.h"
#include "Draw.h"
#include "Splash.h"
#include "Screenshot.h"
#include "BleMode.h"
#include "Patches.h"
#include "PageTemplate.h"
#include "PageCommon.h"
#include "PageStatus.h"
#include "PageMemory.h"
#include "PageConfig.h"
#include "PageWiFi.h"
#include "PagePatches.h"

#include <new>
#include <algorithm>
#include <memory>
#include <mutex>
#include <atomic>
#include <cerrno>
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <time.h>
#include <esp_heap_caps.h>

#define SPLASH_MAX_FILE_SIZE (512U * 1024U)

static bool webIsAuthenticated(AsyncWebServerRequest *request);

#ifdef ATS_UNIVERSAL
namespace {
using ats::localfm::PlaylistStation;
constexpr unsigned pastedPlaylistLimit = 10240;
using PlaylistPreview = std::unique_ptr<PlaylistStation, decltype(&heap_caps_free)>;
std::mutex playlistPreviewMutex;
PlaylistPreview playlistPreview(nullptr, heap_caps_free);
uint32_t playlistPreviewId = 0, playlistPreviewAt = 0;
unsigned playlistPreviewCount = 0;
struct PlaylistUpload {
  size_t used = 0;
  bool final = false;
  char text[ats::localfm::stationPlaylistLimit];
};
}
#endif

#ifdef ATS_ADC1_MOD
static const String webRecordingPage(bool started = false);

static void webRecordingDownload(AsyncWebServerRequest *request, bool wav) {
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
  if(!usesAdc1Audio()) return request->send(404);
  const auto recording = digital::lastRecording();
  if(!recording) return request->send(404, "text/plain", "No recording is ready.");

  AsyncWebServerResponse *response;
  if(wav) {
    std::array<uint8_t, 44> header{};
    const auto put32 = [&header](size_t at, uint32_t value) {
      for(unsigned i = 0; i < 4; ++i) header[at + i] = value >> (8 * i);
    };
    const size_t pcmBytes = recording->samples * sizeof(int16_t);
    const size_t fileSize = header.size() + pcmBytes;
    memcpy(header.data(), "RIFF", 4);
    put32(4, fileSize - 8);
    memcpy(header.data() + 8, "WAVEfmt ", 8);
    put32(16, 16);
    header[20] = header[22] = 1; // PCM, mono.
    put32(24, digital::RecordingRate);
    put32(28, digital::RecordingRate * 2);
    header[32] = 2;
    header[34] = 16;
    memcpy(header.data() + 36, "data", 4);
    put32(40, pcmBytes);
    response = request->beginResponse("audio/wav", fileSize,
        [recording, header, fileSize](uint8_t *buffer, size_t maxLen, size_t index) -> size_t {
          if(index >= fileSize) return 0;
          const size_t count = std::min(maxLen, fileSize - index);
          size_t written = 0;
          if(index < header.size()) {
            written = std::min(count, header.size() - index);
            memcpy(buffer, header.data() + index, written);
            index += written;
          }
          if(written < count)
            memcpy(buffer + written, reinterpret_cast<const uint8_t *>(recording->pcm.get()) + index - header.size(),
                   count - written);
          return count;
        });
  } else {
    const double meanPower = double(recording->power) / recording->samples;
    const uint32_t crc = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(recording->pcm.get()),
                                         recording->samples * sizeof(int16_t));
    const int64_t duration = recording->lastSampleUs - recording->firstSampleUs;
    char rms[18] = "null", measured[20] = "null";
    if(meanPower > 0) snprintf(rms, sizeof(rms), "%.2f", 10 * std::log10(meanPower / (32768.0 * 32768.0)));
    if(duration > 0) snprintf(measured, sizeof(measured), "%.3f", (recording->samples - 1) * 1e6 / duration);
    char json[620];
    snprintf(json, sizeof(json),
             "{\"recording_id\":%lu,\"firmware_version\":%u,\"source\":\"ADC1_MOD/decimated\","
             "\"frequency_hz\":%lu,\"receiver_mode\":%u,\"sample_rate_hz\":%u,\"estimated_rate_hz\":%s,"
             "\"sample_count\":%u,\"requested_samples\":%u,\"interrupted\":%s,\"utc_valid\":%s,"
             "\"first_sample_mono_us\":%lld,\"first_sample_utc_us\":%lld,\"last_sample_mono_us\":%lld,"
             "\"first_pcm_sample_index\":%llu,\"stream_epoch\":%lu,"
             "\"pcm_rms_dbfs\":%s,\"pcm_peak\":%u,\"pcm_crc32\":\"%08lx\"}\n",
             (unsigned long)recording->id, unsigned(VER_APP), (unsigned long)recording->frequencyHz,
             unsigned(recording->receiverMode), digital::RecordingRate, measured, unsigned(recording->samples),
             unsigned(recording->capacity), recording->interrupted ? "true" : "false",
             recording->firstUtcUs ? "true" : "false", (long long)recording->firstSampleUs,
             (long long)recording->firstUtcUs, (long long)recording->lastSampleUs,
             (unsigned long long)recording->firstSampleIndex, (unsigned long)recording->generation, rms, recording->peak,
             (unsigned long)crc);
    response = request->beginResponse(200, "application/json", json);
  }
  if(!response) return request->send(503);
  response->addHeader("Cache-Control", "no-store");
  response->addHeader("X-Recording-Id", String(recording->id));
  response->addHeader("Content-Disposition", wav ? "attachment; filename=ats-audio.wav" :
                      "attachment; filename=ats-audio.json");
  request->send(response);
}

static void webStartRecording(AsyncWebServerRequest *request) {
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return request->send(409, "text/plain", "Local FM is active.");
#endif
  if(!usesAdc1Audio()) return request->send(404);
  unsigned seconds = digital::MaxRecordingSeconds;
  if(request->hasParam("seconds", true)) {
    const String value = request->getParam("seconds", true)->value();
    if(!value.length() || value.length() > 2) return request->send(400, "text/plain", "Invalid duration.");
    for(unsigned i = 0; i < value.length(); ++i)
      if(value[i] < '0' || value[i] > '9') return request->send(400, "text/plain", "Invalid duration.");
    seconds = value.toInt();
  }
  const auto fax = digitalWefaxTuneStatus();
  const auto dial = fax.state == WefaxTuneState::Active ? fax.dial.hz : currentFrequency;
  switch(digital::startRecording(seconds, dial, currentMode)) {
    case digital::RecordStart::Started: return request->send(202, "text/html", webRecordingPage(true));
    case digital::RecordStart::Busy: return request->send(409, "text/plain", "Recording or download already active.");
    case digital::RecordStart::Inactive: return request->send(409, "text/plain", "Start Digital audio on the radio.");
    case digital::RecordStart::NoMemory: return request->send(503, "text/plain", "Insufficient memory.");
    case digital::RecordStart::InvalidDuration: return request->send(400, "text/plain", "Invalid duration.");
  }
}

static void webReceivedImage(AsyncWebServerRequest *request, digital::Mode mode) {
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
  if(!usesAdc1Audio()) return request->send(404);
  bool busy = false;
  const auto image = mode == digital::Mode::FeldHell ? digital::exportHell(busy) : digital::exportImage(mode, busy);
  if(busy) return request->send(503, "text/plain", "Image export is busy.");
  if(!image) return request->send(404, "text/plain", "No image available.");

  // Top-down 24-bit BMP. Export widths are aligned to four pixels.
  static_assert(ats::SstvWidth * 3 % 4 == 0 && ats::WefaxWidth * 3 % 4 == 0);
  std::array<uint8_t, 54> header{};
  const auto put32 = [&header](size_t offset, uint32_t value) {
    for(unsigned byte = 0; byte < 4; ++byte) header[offset + byte] = value >> (8 * byte);
  };
  const uint32_t pixelBytes = image->width * image->height * 3;
  const size_t size = header.size() + pixelBytes;
  header[0] = 'B';
  header[1] = 'M';
  put32(2, size);
  put32(10, header.size());
  put32(14, 40);
  put32(18, image->width);
  put32(22, uint32_t(0) - image->height);
  header[26] = 1;
  header[28] = 24;
  put32(34, pixelBytes);

  auto *response = request->beginResponse("image/bmp", size,
      [image, header, size](uint8_t *buffer, size_t maxLen, size_t index) -> size_t {
        if(index >= size) return 0;
        const size_t count = std::min(maxLen, size - index);
        size_t written = 0;
        if(index < header.size()) {
          written = std::min(count, header.size() - index);
          memcpy(buffer, header.data() + index, written);
          index += written;
        }
        for(; written < count; ++written, ++index) {
          const size_t byte = index - header.size();
          if(image->gray) {
            buffer[written] = image->gray.get()[byte / 3];
            continue;
          }
          const uint16_t color = image->color.get()[byte / 3];
          const unsigned component = byte % 3;
          if(component == 1) {
            const unsigned green = (color >> 5) & 63;
            buffer[written] = (green << 2) | (green >> 4);
          } else {
            const unsigned level = component == 0 ? color & 31 : color >> 11;
            buffer[written] = (level << 3) | (level >> 2);
          }
        }
        return count;
      });
  if(!response) return request->send(503);
  response->addHeader("Cache-Control", "no-store");
  if(image->partial) response->addHeader("X-Image-Partial", "1");
  if(image->cropped) response->addHeader("X-Image-Cropped", "1");
  if(image->repaired) response->addHeader("X-Image-Repaired-Rows", String(image->repaired));
  response->addHeader("Content-Disposition", mode == digital::Mode::FeldHell ? "attachment; filename=ats-hell.bmp" :
                      mode == digital::Mode::Wefax ?
                      (image->partial ? "attachment; filename=ats-wefax-partial.bmp" : "attachment; filename=ats-wefax.bmp") :
                      image->partial ?
                      "attachment; filename=ats-sstv-partial.bmp" : "attachment; filename=ats-sstv.bmp");
  request->send(response);
}
#endif

static String loginUsername = "";
static String loginPassword = "";
static AsyncWebServer server(80);

static void webSetConfig(AsyncWebServerRequest *request);
static void webSetWiFi(AsyncWebServerRequest *request);
static void webSetMemories(AsyncWebServerRequest *request);
static void webUploadSplash(AsyncWebServerRequest *request, const String &filename,
                            size_t index, uint8_t *data, size_t len, bool final);
static void webPatchesPage(AsyncWebServerRequest *request);
static void webPatchesComplete(AsyncWebServerRequest *request);
static void webUploadPatch(AsyncWebServerRequest *request, const String &filename,
                           size_t index, uint8_t *data, size_t len, bool final);
static bool webParseUTCDateTime(const String &text, uint32_t *epoch);

static String webPage(const char *body, const char *title, std::initializer_list<PageValue> values,
                      std::initializer_list<PageFragment> fragments = {});
static const String webRadioPage();
static const String webMemoryPage();
static const String webConfigPage();
static const String webWiFiPage();

// Apply Config settings on the main task, alongside receiver controls.
static struct
{
  std::mutex mutex;
  bool pending = false;
  int layout, region, stereo, brightness, sleepTimer, sleepMode, offTimer;
  int usbMode, tcpMode, bleMode, rds, wifiPowerDbm, blePowerDbm;
  int utcOffset, themeIndex;
  bool clamp, reverseScroll, halfStep, acceleration, zoom, autoCapacitor;
  int pendingAmpClass = -1; // A form may omit the amplifier setting.
  float pendingBatteryFactor = 0; // Zero until a calibration or reset is requested.
  bool setClock;
  uint32_t epoch;
} configSettings;

static std::atomic<int> pendingWiFiMode{-1};

struct SplashUploadState
{
  bool incomplete;
  bool tooLarge;
};

static bool webIsAuthenticated(AsyncWebServerRequest *request)
{
  return(loginUsername == "" || loginPassword == "" ||
         request->authenticate(loginUsername.c_str(), loginPassword.c_str()));
}

// One download owns the PSRAM buffer until completion, disconnect, or failure.
static struct
{
  enum State { Pending, Ready, Failed } state = Pending;
  std::mutex mutex;
  uint8_t *bmp = nullptr;
  char filename[sizeof("screenshot-yyyy-mm-dd-hh-mm-ss.bmp")];

  // Caller holds mutex, including on capture timeout or failure.
  void release()
  {
    free(bmp);
    bmp = nullptr;
  }
} screenshot;

static const char *webScreenshotAcquire()
{
  std::unique_lock<std::mutex> lock(screenshot.mutex);
  if(screenshot.bmp) return "A screenshot download is already in progress.";
  screenshot.bmp = (uint8_t *)heap_caps_malloc(BMP_FILE_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if(!screenshot.bmp) return "Unable to allocate screenshot buffer.";
  screenshot.state = screenshot.Pending;

  // Yield to the main loop, but do not hold up the async web task indefinitely.
  uint32_t started = millis();
  while(screenshot.state == screenshot.Pending && millis() - started < 1000)
  {
    lock.unlock();
    delay(1);
    lock.lock();
  }
  if(screenshot.state == screenshot.Ready) return nullptr;
  screenshot.release();
  return screenshot.state == screenshot.Pending ? "Receiver is busy. Try again." : "Unable to capture screenshot.";
}

static void webScreenshotRelease()
{
  std::lock_guard<std::mutex> lock(screenshot.mutex);
  screenshot.release();
}

void webScreenshotTick()
{
  // Capture between redraws. A timeout cancels pending work; once ready,
  // the buffer stays unchanged until the download ends.
  std::lock_guard<std::mutex> lock(screenshot.mutex);
  if(screenshot.bmp && screenshot.state == screenshot.Pending)
  {
    strcpy(screenshot.filename, "screenshot.bmp");
    if(clockGetDate(nullptr, nullptr, nullptr, nullptr))
    {
      time_t now = time(NULL) + getCurrentUTCOffset() * 15 * 60;
      struct tm fields;
      gmtime_r(&now, &fields);
      strftime(screenshot.filename, sizeof(screenshot.filename), "screenshot-%Y-%m-%d-%H-%M-%S.bmp", &fields);
    }
    screenshot.state = screenshotCaptureBmp(screenshot.bmp) ? screenshot.Ready : screenshot.Failed;
  }
}

// Apply queued web operations on the main task. Screenshot capture runs earlier
// in the loop so these potentially blocking operations cannot delay it.
bool webTick()
{
#ifdef ATS_UNIVERSAL
  {
    const std::unique_lock<std::mutex> lock(playlistPreviewMutex, std::try_to_lock);
    if(lock && playlistPreview && millis() - playlistPreviewAt >= 120000) playlistPreview.reset();
  }
#endif
  bool redraw = patchesTick();
  std::unique_lock<std::mutex> lock(configSettings.mutex);
  if(configSettings.pending)
  {
    utcOffsetIdx = configSettings.utcOffset;
    if(rdsModeIdx != configSettings.rds)
      doRDSMode(configSettings.rds - rdsModeIdx);
    if(configSettings.setClock) clockSetEpoch(configSettings.epoch);
    themeIdx = configSettings.themeIndex;
    scrollDirection = configSettings.reverseScroll? -1 : 1;
    zoomMenu = configSettings.zoom;
    setEncoderHalfStep(configSettings.halfStep);
    encoderAcceleration = configSettings.acceleration;
    uiLayoutIdx = configSettings.layout;
    if(FmRegionIdx != configSettings.region)
      doFmRegion(configSettings.region - FmRegionIdx);
    if(fmStereoIdx != configSettings.stereo)
      doFmStereo(configSettings.stereo - fmStereoIdx);
    if(configSettings.pendingBatteryFactor)
    {
      batteryFactor = configSettings.pendingBatteryFactor;
      configSettings.pendingBatteryFactor = 0;
    }
    currentBrt = configSettings.brightness;
    doBrt(0);
    currentSleep = configSettings.sleepTimer;
    sleepModeIdx = configSettings.sleepMode;
    if(offTimerMinutes != configSettings.offTimer)
    {
      offTimerMinutes = configSettings.offTimer;
      offTimerRestart();
    }
    if(wifiPowerDbm != configSettings.wifiPowerDbm)
    {
      int8_t previousPowerDbm = wifiPowerDbm.load();
      wifiPowerDbm = configSettings.wifiPowerDbm;
      if(!wifiApplyPower())
      {
        wifiPowerDbm = previousPowerDbm;
        wifiApplyPower();
        statusShow("Wi-Fi power failed", "Previous setting kept");
      }
    }
    if(blePowerDbm != configSettings.blePowerDbm)
    {
      blePowerDbm = configSettings.blePowerDbm;
      bleApplyPower();
    }
    usbModeIdx = configSettings.usbMode;
    tcpModeIdx = configSettings.tcpMode;
    if(configSettings.bleMode == BLE_UNPAIR_ALL || bleModeIdx != configSettings.bleMode)
    {
      bleModeIdx = configSettings.bleMode;
      bleInit(bleModeIdx);
    }
    if(audioClamp != configSettings.clamp)
    {
      audioClamp = configSettings.clamp;
      // Switch hardware mute methods if the receiver is currently muted.
#ifdef ATS_ADC1_MOD
      if(usesAdc1Audio()) receiverAudioRefresh(true);
      else
#endif
        if(AUDIO_MUTE >= 0 && muteOn(MUTE_FORCE)) muteOn(MUTE_FORCE, true);
    }
    if(configSettings.pendingAmpClass >= 0)
      setAmpClassD(configSettings.pendingAmpClass == 1);
    configSettings.pendingAmpClass = -1;
    if(autoAntennaCapacitor != configSettings.autoCapacitor)
    {
      autoAntennaCapacitor = configSettings.autoCapacitor;
      if(currentMode != FM) selectBand(bandIdx, false);
    }
    prefsRequestSave(SAVE_SETTINGS, true);
    configSettings.pending = false;
    redraw = true;
  }
  lock.unlock();

  int wifiMode = pendingWiFiMode.exchange(-1);
  if(wifiMode >= 0)
  {
    wifiModeIdx = wifiMode;
    prefsRequestSave(SAVE_SETTINGS, true);
    netInit(wifiModeIdx);
    redraw = true;
  }
  return redraw;
}

//
// Initialize internal web server
//
static bool dxCoordinate(const String &value, double limit, int32_t &coordinate)
{
  if(!value.length()) return false;
  char *end;
  const double number = strtod(value.c_str(), &end);
  if(end == value.c_str() || *end || !std::isfinite(number) || std::abs(number) > limit) return false;
  coordinate = std::lround(number * 1000000);
  return true;
}

namespace {
struct LogFilter {
  String mode;
  uint32_t since = 0;
  int band = -1;
};

struct FilteredLog {
  fs::File file;
  LogFilter filter;
  char line[272];
  size_t used = 0, delivered = 0;
  bool header = true;

  bool matches() {
    if(header) { header = false; return true; }
    const char *mode = strchr(line, ',');
    const char *hz = mode ? strchr(mode + 1, ',') : nullptr;
    if(!hz) return false;
    if(filter.since && strtoul(line, nullptr, 10) < filter.since) return false;
    if(filter.mode.length() && (size_t(hz - mode - 1) != filter.mode.length() ||
                               strncmp(mode + 1, filter.mode.c_str(), filter.mode.length()))) return false;
    return filter.band < 0 || dx::heardBandOf(strtoul(hz + 1, nullptr, 10)) == filter.band;
  }

  size_t next(uint8_t *out, size_t capacity) {
    size_t written = 0;
    unsigned budget = 32;
    while(written < capacity && budget)
    {
      if(delivered < used)
      {
        const auto count = std::min(capacity - written, used - delivered);
        memcpy(out + written, line + delivered, count);
        delivered += count;
        written += count;
        if(delivered < used) break;
      }
      if(!file.available()) break;
      used = delivered = 0;
      int byte;
      bool overflow = false;
      while((byte = file.read()) >= 0)
      {
        if(used + 1 < sizeof(line)) line[used++] = char(byte);
        else overflow = true;
        if(byte == '\n') break;
      }
      line[used] = 0;
      if(overflow || !matches()) delivered = used;
      --budget;
    }
    if(written) return written;
    return delivered < used || file.available() ? RESPONSE_TRY_AGAIN : 0;
  }
};

struct HeardResponse {
  std::unique_ptr<dx::HeardStation, decltype(&free)> data{
      static_cast<dx::HeardStation *>(ps_malloc(dx::HeardCapacity * sizeof(dx::HeardStation))), free};
  unsigned count = 0, index = 0;
  char line[240] = "[";
  size_t sent = 0, size = 1;
  bool finished = false;

  size_t next(uint8_t *out, size_t capacity) {
    size_t written = 0;
    while(written < capacity)
    {
      if(sent == size)
      {
        if(finished) break;
        sent = 0;
        if(index == count)
        {
          line[0] = ']';
          size = 1;
          finished = true;
        }
        else
        {
          const auto &row = data.get()[index];
          char snr[12] = "null";
          if(row.bestSnr != dx::UnknownSnr) snprintf(snr, sizeof(snr), "%.1f", row.bestSnr / 10.);
          dx::Location point;
          dx::locator(row.grid, point);
          size = snprintf(line, sizeof(line),
            "%s{\"call\":\"%s\",\"mode\":\"%s\",\"grid\":\"%s\",\"first\":%lu,\"last\":%lu,"
            "\"gridAt\":%lu,\"hz\":%lu,\"count\":%lu,\"bands\":%lu,\"snr\":%s,\"lat\":%ld,\"lon\":%ld}",
            index ? "," : "", row.call, dx::heardMode(row.mode), row.grid, (unsigned long)row.firstUtc,
            (unsigned long)row.lastUtc, (unsigned long)row.locatorUtc, (unsigned long)row.hz,
            (unsigned long)row.count, (unsigned long)row.bands, snr,
            (long)point.latitude, (long)point.longitude);
          ++index;
        }
      }
      const auto countBytes = std::min(capacity - written, size - sent);
      memcpy(out + written, line + sent, countBytes);
      sent += countBytes;
      written += countBytes;
    }
    return written;
  }
};

constexpr char heardUpload[] = "/dx-heard.upload";
constexpr size_t heardUploadLimit = sizeof(dx::HeardStation) * dx::HeardCapacity + 16;

void webDxHistory()
{
  static const char *page = R"HTML(
<H1>DX history</H1>
<FORM ID="filter">
<LABEL>Mode <SELECT ID="mode" NAME="mode"><OPTION VALUE="">All</OPTION><OPTION>FT8</OPTION><OPTION>FT4</OPTION><OPTION>FT2</OPTION><OPTION>WSPR</OPTION><OPTION>JS8</OPTION><OPTION>JT9</OPTION><OPTION>JT65A</OPTION><OPTION>JT65B</OPTION><OPTION>FST4</OPTION><OPTION>FST4W</OPTION><OPTION>JTTY</OPTION><OPTION>AX.25</OPTION></SELECT></LABEL>
<LABEL>Band <SELECT ID="band" NAME="band"><OPTION VALUE="">All</OPTION><OPTION>160m</OPTION><OPTION>80m</OPTION><OPTION>60m</OPTION><OPTION>40m</OPTION><OPTION>30m</OPTION><OPTION>20m</OPTION><OPTION>17m</OPTION><OPTION>15m</OPTION><OPTION>12m</OPTION><OPTION>10m</OPTION><OPTION>6m</OPTION></SELECT></LABEL>
<LABEL>Received within <SELECT ID="window"><OPTION VALUE="0">All time</OPTION><OPTION VALUE="3600">1 hour</OPTION><OPTION VALUE="86400">24 hours</OPTION><OPTION VALUE="604800">7 days</OPTION><OPTION VALUE="2592000">30 days</OPTION></SELECT></LABEL>
<A ID="csv" HREF="/dx/log.csv">Download filtered RX CSV</A>
</FORM>
<CANVAS ID="map" WIDTH="576" HEIGHT="224" STYLE="max-width:100%;height:auto" ARIA-LABEL="History map"></CANVAS>
<P ID="summary" ROLE="status">Loading</P>
<DIV STYLE="overflow-x:auto"><TABLE><THEAD><TR><TH>Call</TH><TH>Mode</TH><TH>Locator</TH><TH>Locator UTC</TH><TH>First UTC</TH><TH>Last UTC</TH><TH>Last RF Hz</TH><TH>Bands</TH><TH>Count</TH><TH>Best dB</TH></TR></THEAD><TBODY ID="rows"></TBODY></TABLE></DIV>
<P><A HREF="/dx/history.bin">Download history backup</A></P>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/history/import">
<LABEL>History backup <INPUT TYPE="file" NAME="history" ACCEPT=".bin" REQUIRED></LABEL>
<LABEL>Type REPLACE <INPUT NAME="confirm" MAXLENGTH="7" REQUIRED></LABEL>
<BUTTON>Restore history</BUTTON>
</FORM>
<FORM METHOD="POST" ACTION="/dx/history/clear">
<LABEL>Type CLEAR <INPUT NAME="confirm" MAXLENGTH="5" REQUIRED></LABEL>
<BUTTON>Clear history</BUTTON>
</FORM>
<SCRIPT>
(() => {
  const el = id => document.getElementById(id);
  const bands = ['160m','80m','40m','30m','20m','17m','15m','12m','10m','60m','6m'];
  const canvas = el('map'), ctx = canvas.getContext('2d');
  let land = null, all = [], selected = '', drawn = [];
  const utc = value => value ? new Date(value * 1000).toISOString().replace('T', ' ').slice(0, 16) : '—';
  const key = row => row.mode + '/' + row.call;
  function render() {
    const mode = el('mode').value, band = el('band').value, windowSeconds = Number(el('window').value);
    const since = windowSeconds ? Math.floor(Date.now() / 1000) - windowSeconds : 0;
    const query = new URLSearchParams();
    if (mode) query.set('mode', mode);
    if (band) query.set('band', band);
    if (since) query.set('since', since);
    el('csv').href = '/dx/log.csv?' + query;
    const rows = all.filter(row => (!mode || row.mode === mode) &&
      (!band || row.bands & (1 << bands.indexOf(band))) && row.last >= since);
    ctx.fillStyle = '#0a2439';
    ctx.fillRect(0, 0, 576, 224);
    if (land) {
      ctx.fillStyle = '#5b7467';
      for (let y = 0; y < 112; ++y) for (let x = 0; x < 288; ++x)
        if (land[y * 36 + (x >> 3)] & (128 >> (x & 7))) ctx.fillRect(2 * x, 2 * y, 2, 2);
    }
    drawn = [];
    for (const row of rows) {
      if (!row.grid || Math.abs(row.lat) > 90000000 || Math.abs(row.lon) > 180000000) continue;
      const x = (row.lon / 1e6 + 180) * 575 / 360, y = (90 - row.lat / 1e6) * 223 / 180;
      const group = drawn.find(p => Math.hypot(p.x - x, p.y - y) < 7);
      if (group) group.rows.push(row);
      else drawn.push({x, y, rows: [row]});
    }
    for (const p of drawn) {
      const chosen = p.rows.some(row => key(row) === selected);
      ctx.beginPath();
      ctx.fillStyle = chosen ? '#ffd547' : '#f3f5f7';
      ctx.arc(p.x, p.y, chosen ? 6 : 3, 0, 2 * Math.PI);
      ctx.fill();
      if (p.rows.length > 1) ctx.fillText(p.rows.length, p.x + 5, p.y - 2);
    }
    const body = el('rows');
    body.replaceChildren();
    for (const row of rows) {
      const tr = body.insertRow(), button = document.createElement('button');
      button.textContent = row.call;
      button.type = 'button';
      button.setAttribute('aria-pressed', key(row) === selected);
      button.onclick = () => { selected = key(row); render(); };
      tr.insertCell().append(button);
      const values = [row.mode, row.grid || '—', utc(row.gridAt), utc(row.first), utc(row.last),
        row.hz || '—', bands.filter((_, n) => row.bands & (1 << n)).join(' '),
        row.count, row.snr === null ? '—' : row.snr];
      for (const value of values) tr.insertCell().textContent = value;
    }
    const active = rows.find(row => key(row) === selected);
    el('summary').textContent = active ?
      active.call + ' ' + active.mode + ' · ' + (active.grid ? active.grid + ' centre · ' + utc(active.gridAt) : 'no coordinates') :
      rows.length + ' records · ' + drawn.length + ' locations';
  }
  el('filter').addEventListener('change', render);
  el('filter').addEventListener('submit', event => event.preventDefault());
  canvas.addEventListener('click', event => {
    const box = canvas.getBoundingClientRect();
    const x = (event.clientX - box.left) * 576 / box.width, y = (event.clientY - box.top) * 224 / box.height;
    const p = drawn.find(p => Math.hypot(p.x - x, p.y - y) < 9);
    if (p) { selected = key(p.rows[(p.rows.findIndex(row => key(row) === selected) + 1) % p.rows.length]); render(); }
  });
  Promise.all([
    fetch('/dx/history.json').then(response => { if (!response.ok) throw Error(); return response.json(); }),
    fetch('/dx/land').then(response => response.ok ? response.arrayBuffer() : null).catch(() => null)
  ]).then(([data, mask]) => {
    all = data.sort((a, b) => b.last - a.last);
    if (mask && mask.byteLength === 4032) land = new Uint8Array(mask);
    render();
  }).catch(() => { el('summary').textContent = 'History unavailable'; });
})();
</SCRIPT>
)HTML";
  server.on("/dx/history", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    request->send(200, "text/html", webPage(page, "DX history", {},
                                           {{"navigation", [](String &out) { webNavigation(out, "/dx"); }}}));
  });
  server.on("/dx/land", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    request->send(request->beginResponse(200, "application/octet-stream", &dx::WorldLand[0][0], sizeof(dx::WorldLand)));
  });
  server.on("/dx/history.json", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    auto state = std::make_shared<HeardResponse>();
    if(!state->data) return request->send(503);
    state->count = dx::copyHeard(state->data.get(), dx::HeardCapacity);
    request->send(request->beginChunkedResponse("application/json", [state](uint8_t *out, size_t length, size_t) {
      return state->next(out, length);
    }));
  });
  server.on("/dx/history.bin", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    dx::flushHeard();
    if(!LittleFS.exists(dx::heardPath)) return request->send(404);
    request->send(LittleFS, dx::heardPath, "application/octet-stream", true);
  });
  server.on("/dx/history/clear", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!request->hasParam("confirm", true) || request->getParam("confirm", true)->value() != "CLEAR")
      return request->send(400, "text/plain", "Type CLEAR to delete the history");
    if(!dx::takeDatabaseTransfer()) return request->send(409);
    const bool ok = dx::clearHeard();
    dx::releaseDatabaseTransfer();
    if(!ok) return request->send(409, "text/plain", "Stop reception before clearing history");
    request->redirect("/dx/history");
  });
  server.on("/dx/history/import", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(request->getResponse()) return;
    if(!request->_tempFile || !request->hasParam("history", true, true) ||
       !request->hasParam("confirm", true) || request->getParam("confirm", true)->value() != "REPLACE")
      return request->send(400, "text/plain", "Choose a history file and type REPLACE");
    request->_tempFile.close();
    if(!dx::importHeard(heardUpload)) return request->send(400, "text/plain", "Invalid backup or receiver busy");
    request->redirect("/dx/history");
  }, [](AsyncWebServerRequest *request, const String &, size_t index, uint8_t *bytes, size_t size, bool) {
    if(!webIsAuthenticated(request) || request->getResponse()) return;
#ifdef ATS_ADC1_MOD
    if(digitalRunning()) return request->send(409, "text/plain", "Stop the decoder before restoring history");
#endif
    if(!index)
    {
      if(request->_tempFile || request->contentLength() > heardUploadLimit + 1024) return request->send(400);
      if(!dx::takeDatabaseTransfer()) return request->send(409);
#ifdef ATS_LOCAL_FM_LAB
      if(!internetRadio::takeLabFlash(false))
      {
        dx::releaseDatabaseTransfer();
        return request->send(409);
      }
#endif
      request->onDisconnect([request]() {
        request->_tempFile.close();
        LittleFS.remove(heardUpload);
#ifdef ATS_LOCAL_FM_LAB
        internetRadio::releaseLabFlash(false);
#endif
        dx::releaseDatabaseTransfer();
      });
      request->client()->setRxTimeout(15);
      LittleFS.remove(heardUpload);
      const auto total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
      if(used >= total || total - used < 65536 + heardUploadLimit + 4096) return request->send(507);
      request->_tempFile = LittleFS.open(heardUpload, "w");
    }
    if(index > heardUploadLimit || size > heardUploadLimit - index || !request->_tempFile ||
       request->_tempFile.write(bytes, size) != size) request->send(507);
  });
}
} // namespace

static void webDx()
{
  static const char *page = R"HTML(
<H1>DX</H1>
<P><A HREF="/dx/monitor">ETM+ and Band Watch</A></P>
<FORM METHOD="POST" ACTION="/dx">
<H2>Receiver location</H2>
<P>Set latitude and longitude in decimal degrees, or enter a Maidenhead locator.</P>
<LABEL>Latitude <INPUT NAME="lat" VALUE="{{lat}}"></LABEL>
<LABEL>Longitude <INPUT NAME="lon" VALUE="{{lon}}"></LABEL>
<LABEL>Locator <INPUT NAME="grid" MAXLENGTH="8"></LABEL>
<BUTTON NAME="action" VALUE="save">Save position</BUTTON>
<BUTTON NAME="action" VALUE="clear">Clear position</BUTTON>
</FORM>
<H2>Offline databases</H2>
<P>FM: {{fm}}. AM/SW: {{sw}}. CTY: {{cty}}.</P>
<P>Upload a converted ATDX file. A successful upload is checked on the receiver before replacing the existing file. Reload this page for the result.</P>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/fm">
<LABEL>FM <INPUT TYPE="file" NAME="database" ACCEPT=".atdx" REQUIRED></LABEL>
<BUTTON>Upload FM</BUTTON> <A HREF="/dx/fm">Download FM</A>
</FORM>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/sw">
<LABEL>AM/SW <INPUT TYPE="file" NAME="database" ACCEPT=".atdx" REQUIRED></LABEL>
<BUTTON>Upload AM/SW</BUTTON> <A HREF="/dx/sw">Download AM/SW</A>
</FORM>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/cty">
<LABEL>CTY <INPUT TYPE="file" NAME="database" ACCEPT=".atdx" REQUIRED></LABEL>
<BUTTON>Upload CTY</BUTTON> <A HREF="/dx/cty">Download CTY</A>
</FORM>
<P><A HREF="/dx/databases">Installed database details</A></P>
<FORM METHOD="POST" ACTION="/dx/update">
<H3>HTTPS database updates</H3>
<LABEL>Database <SELECT NAME="kind"><OPTION VALUE="fm">FM</OPTION><OPTION VALUE="sw">AM/SW</OPTION><OPTION VALUE="cty">CTY</OPTION></SELECT></LABEL>
<LABEL>Manifest URL <INPUT TYPE="url" NAME="url" MAXLENGTH="239"></LABEL>
<LABEL>Interval in minutes (0 = manual) <INPUT TYPE="number" NAME="minutes" MIN="0" MAX="10080" VALUE="0"></LABEL>
<BUTTON NAME="action" VALUE="save">Save</BUTTON>
<BUTTON NAME="action" VALUE="refresh">Update now</BUTTON>
<BUTTON NAME="action" VALUE="cancel">Cancel updates</BUTTON>
</FORM>
<H2>RX DX log</H2>
<P><A HREF="/dx/history">History map and filters</A> · <A HREF="/dx/log.csv">Download CSV</A>. Digital automatic logging: {{autolog}}.</P>
<FORM METHOD="POST" ACTION="/dx/log">
<BUTTON NAME="action" VALUE="enable">Enable digital auto log</BUTTON>
<BUTTON NAME="action" VALUE="disable">Disable digital auto log</BUTTON>
</FORM>
<FORM METHOD="POST" ACTION="/dx/log">
<LABEL>Type CLEAR to delete the log <INPUT NAME="confirm" MAXLENGTH="5" REQUIRED></LABEL>
<BUTTON NAME="action" VALUE="clear">Delete log</BUTTON>
</FORM>
<H2>HF conditions</H2>
<P>Automatic refresh while the HF screen is open: {{hfauto}}.</P>
<FORM METHOD="POST" ACTION="/dx/hf-auto">
<LABEL>Interval (minutes) <INPUT TYPE="number" NAME="minutes" MIN="15" MAX="240" VALUE="{{hfminutes}}"></LABEL>
<BUTTON NAME="action" VALUE="enable">Enable</BUTTON>
<BUTTON NAME="action" VALUE="disable">Disable</BUTTON>
</FORM>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/hf-routes">
<LABEL>Local ITU-R P.533 route file <INPUT TYPE="file" NAME="routes" ACCEPT=".hfr" REQUIRED></LABEL>
<BUTTON>Replace route predictions</BUTTON>
</FORM>
<FORM METHOD="POST" ACTION="/dx/hf-route-url">
<LABEL>Optional HTTPS download URL for a prepared .hfr file
<INPUT TYPE="url" NAME="url" MAXLENGTH="239" VALUE="{{hfrurl}}"></LABEL>
<BUTTON>Save download URL</BUTTON>
<P>Leave blank to disable downloads. A saved URL is checked during HF refresh.</P>
</FORM>
<H2>Weather</H2>
<P>Automatic refresh while the Weather screen is open: {{wxauto}}.</P>
<FORM METHOD="POST" ACTION="/dx/weather-auto">
<LABEL>Interval (minutes) <INPUT TYPE="number" NAME="minutes" MIN="15" MAX="240" VALUE="{{wxminutes}}"></LABEL>
<BUTTON NAME="action" VALUE="enable">Allow sending the saved rounded location to Open-Meteo</BUTTON>
<BUTTON NAME="action" VALUE="disable">Disable</BUTTON>
</FORM>
)HTML";
  server.on("/dx", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto position = dx::home();
    const auto hfMinutes = dx::hfAutoMinutes();
    const auto weatherMinutes = dx::weatherAutoMinutes();
    char routeUrl[dx::HfRouteUrlSize];
    dx::hfRouteUrl(routeUrl);
    request->send(200, "text/html", webPage(page, "DX", {
      {"lat", position.valid() ? String(position.latitude / 1e6, 6) : String()},
      {"lon", position.valid() ? String(position.longitude / 1e6, 6) : String()},
      {"fm", dx::databaseStatus(dx::Kind::Fm)}, {"sw", dx::databaseStatus(dx::Kind::Shortwave)},
      {"cty", dx::databaseStatus(dx::Kind::Cty)},
      {"autolog", dx::autoLog() ? "on" : "off"}, {"hfauto", hfMinutes ? "on" : "off"},
      {"hfminutes", String(hfMinutes ? hfMinutes : 60)}, {"wxauto", weatherMinutes ? "on" : "off"},
      {"wxminutes", String(weatherMinutes ? weatherMinutes : 60)}, {"hfrurl", routeUrl}
    }, {{"navigation", [](String &out) { webNavigation(out, "/dx"); }}}));
  });
  server.on("/dx", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!request->hasParam("action", true)) return request->send(400);
    dx::Location position;
    const auto action = request->getParam("action", true)->value();
    if(action == "save")
    {
      if(!request->hasParam("grid", true) || !request->hasParam("lat", true) ||
         !request->hasParam("lon", true)) return request->send(400);
      auto grid = request->getParam("grid", true)->value();
      grid.trim();
      const bool valid = grid.length() ? dx::locator(grid.c_str(), position) :
        dxCoordinate(request->getParam("lat", true)->value(), 90, position.latitude) &&
        dxCoordinate(request->getParam("lon", true)->value(), 180, position.longitude);
      if(!valid) return request->send(400, "text/plain", "Invalid receiver location");
    }
    else if(action != "clear") return request->send(400);
    if(!dx::setHome(position)) return request->send(503, "text/plain", "Position save unavailable");
    request->redirect("/dx");
  });

  for(const char *route : {"/dx/hf-auto", "/dx/weather-auto"})
    server.on(route, HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!request->hasParam("action", true)) return request->send(400);
    const auto action = request->getParam("action", true)->value();
    if(action != "enable" && action != "disable") return request->send(400);
    unsigned minutes = 0;
    if(action == "enable")
    {
      if(!request->hasParam("minutes", true)) return request->send(400);
      const auto input = request->getParam("minutes", true)->value();
      const auto value = input.toInt();
      if(value < 15 || value > 240 || String(value) != input) return request->send(400);
      minutes = value;
    }
    const bool weather = request->url() == "/dx/weather-auto";
    if(weather && minutes && !dx::home().valid()) return request->send(400, "text/plain", "Save receiver location first");
    if(!(weather ? dx::setWeatherAuto(minutes) : dx::setHfAuto(minutes)))
      return request->send(503, "text/plain", "Settings unavailable");
    request->redirect("/dx");
  });
  server.on("/dx/hf-route-url", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto *param = request->getParam("url", true);
    if(!param) return request->send(400);
    auto url = param->value();
    url.trim();
    if(!dx::setHfRouteUrl(url.c_str()))
      return request->send(400, "text/plain", "Enter a direct HTTPS URL and stop any active update or receiver mode.");
    request->redirect("/dx");
  });
  server.on("/dx/hf-routes", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(request->getResponse()) return;
    if(!request->_tempFile || !request->hasParam("routes", true, true)) return request->send(400);
    request->_tempFile.close();
    if(!dx::installHfRoutes()) return request->send(400, "text/plain", "Invalid HF route file or storage unavailable");
    request->redirect("/dx");
  }, [](AsyncWebServerRequest *request, const String &filename, size_t index, uint8_t *bytes, size_t size, bool) {
    if(!webIsAuthenticated(request) || request->getResponse()) return;
#ifdef ATS_ADC1_MOD
    if(digitalRunning()) return request->send(409, "text/plain", "Stop the decoder before uploading route predictions");
#endif
    const auto limit = dx::routeUploadLimit();
    if(!index)
    {
      if(request->_tempFile || !filename.endsWith(".hfr") || request->contentLength() > limit + 1024)
        return request->send(400);
      if(!diskAvailable() || !dx::takeDatabaseTransfer()) return request->send(409);
#ifdef ATS_LOCAL_FM_LAB
      if(!internetRadio::takeLabFlash(false))
      {
        dx::releaseDatabaseTransfer();
        return request->send(409);
      }
#endif
      request->onDisconnect([request]() {
        request->_tempFile.close();
        LittleFS.remove(dx::routeUpload);
#ifdef ATS_LOCAL_FM_LAB
        internetRadio::releaseLabFlash(false);
#endif
        dx::releaseDatabaseTransfer();
      });
      request->client()->setRxTimeout(15);
      LittleFS.remove(dx::routeUpload);
      const auto total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
      if(used >= total || total - used <= 65536 || request->contentLength() > total - used - 65536)
        return request->send(507, "text/plain", "Insufficient LittleFS space for safe replacement");
      request->_tempFile = LittleFS.open(dx::routeUpload, "w");
    }
    if(index > limit || size > limit - index) return request->send(413);
    if(!request->_tempFile || request->_tempFile.write(bytes, size) != size) return request->send(507);
  });
  server.on("/dx/log.csv", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!diskAvailable() || !LittleFS.exists(dx::logPath)) return request->send(404);
    LogFilter filter;
    if(request->hasParam("mode")) filter.mode = request->getParam("mode")->value();
    if(filter.mode.length() > 8) return request->send(400);
    if(request->hasParam("band"))
    {
      const auto band = request->getParam("band")->value();
      for(unsigned i = 0; *dx::heardBand(i); ++i) if(band == dx::heardBand(i)) filter.band = int(i);
      if(filter.band < 0) return request->send(400);
    }
    if(request->hasParam("since"))
    {
      const auto value = request->getParam("since")->value();
      char *end;
      errno = 0;
      const auto since = strtoul(value.c_str(), &end, 10);
      if(errno || !value.length() || *end || value[0] < '0' || value[0] > '9') return request->send(400);
      filter.since = since;
    }
    if(!filter.mode.length() && filter.band < 0 && !filter.since)
      return request->send(LittleFS, dx::logPath, "text/csv", true);
    auto state = std::make_shared<FilteredLog>();
    state->file = LittleFS.open(dx::logPath);
    if(!state->file) return request->send(404);
    state->filter = filter;
    auto *response = request->beginChunkedResponse("text/csv", [state](uint8_t *out, size_t length, size_t) {
      return state->next(out, length);
    });
    response->addHeader("Content-Disposition", "attachment; filename=dx-rx-filtered.csv");
    request->send(response);
  });
  webDxHistory();
  server.on("/dx/monitor", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    static const char *page = R"HTML(
<H1>ETM+ and Band Watch</H1>
<P>Select the matching AM or FM band on the receiver before starting. Watch plays one frequency at a time.</P>
<FORM METHOD="POST" ACTION="/dx/monitor">
<LABEL>Profile <SELECT NAME="slot"><OPTION VALUE="0">1</OPTION><OPTION VALUE="1">2</OPTION></SELECT></LABEL>
<LABEL>Scan start Hz <INPUT NAME="first" TYPE="number" MIN="0" VALUE="0"></LABEL>
<LABEL>Scan end Hz <INPUT NAME="last" TYPE="number" MIN="0" VALUE="0"></LABEL>
<LABEL>Step Hz <INPUT NAME="step" TYPE="number" MIN="0" VALUE="0"></LABEL>
<LABEL>RSSI minimum <INPUT NAME="rssi" TYPE="number" MIN="0" MAX="127" VALUE="12"></LABEL>
<LABEL>SNR minimum <INPUT NAME="snr" TYPE="number" MIN="0" MAX="127" VALUE="4"></LABEL>
<LABEL>Watch frequencies Hz, comma separated <INPUT NAME="frequencies" MAXLENGTH="175"></LABEL>
<LABEL>Watch decoder <SELECT NAME="decoder"><OPTION VALUE="0">Off (AM/FM)</OPTION><OPTION VALUE="1">FT8</OPTION><OPTION VALUE="2">FT4</OPTION><OPTION VALUE="3">WSPR</OPTION></SELECT></LABEL>
<LABEL>Listen seconds <INPUT NAME="dwell" TYPE="number" MIN="1" MAX="300" VALUE="10"></LABEL>
<LABEL>Repeat minutes (0 for one pass) <INPUT NAME="interval" TYPE="number" MIN="0" MAX="1440" VALUE="0"></LABEL>
<LABEL>Start UTC minute <INPUT NAME="from" TYPE="number" MIN="0" MAX="1439" VALUE="0"></LABEL>
<LABEL>End UTC minute <INPUT NAME="until" TYPE="number" MIN="0" MAX="1439" VALUE="0"></LABEL>
<P>Use zero scan limits for the current band. Equal UTC bounds allow any time.</P>
<BUTTON NAME="action" VALUE="save">Save profile</BUTTON>
<BUTTON NAME="action" VALUE="scan">Scan saved profile</BUTTON>
<BUTTON NAME="action" VALUE="watch">Arm saved watch</BUTTON>
<BUTTON NAME="action" VALUE="stop">Stop</BUTTON>
</FORM>
<P><A HREF="/dx/monitor.csv">Download measurements</A></P>
)HTML";
    request->send(200, "text/html", webPage(page, "ETM+", {},
                                           {{"navigation", [](String &out) { webNavigation(out, "/dx"); }}}));
  });
  server.on("/dx/monitor.csv", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    request->send(200, "text/csv", etmExport());
  });
  server.on("/dx/monitor", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    auto parameter = [&](const char *name) {
      return request->hasParam(name, true) ? request->getParam(name, true)->value() : String();
    };
    auto integer = [](const String &value, unsigned maximum, auto &out) {
      if(!value.length() || value.length() > 9) return false;
      unsigned result = 0;
      for(unsigned i = 0; i < value.length(); ++i)
      {
        const char c = value[i];
        if(c < '0' || c > '9') return false;
        result = result * 10 + c - '0';
      }
      if(result > maximum) return false;
      out = result;
      return true;
    };
    const auto action = parameter("action");
    unsigned slot;
    if(action == "stop") etmRequest(-1);
    else if(!integer(parameter("slot"), 1, slot)) return request->send(400);
    else if(action == "scan" || action == "watch") etmRequest(slot + (action == "watch" ? 2 : 0));
    else if(action == "save")
    {
      EtmProfile profile{};
      if(!integer(parameter("first"), 110000000, profile.firstHz) ||
         !integer(parameter("last"), 110000000, profile.lastHz) ||
         !integer(parameter("step"), 110000000, profile.stepHz) ||
         !integer(parameter("dwell"), 300, profile.dwellSeconds) ||
         !integer(parameter("interval"), 1440, profile.intervalMinutes) ||
         !integer(parameter("from"), 1439, profile.utcStart) ||
         !integer(parameter("until"), 1439, profile.utcEnd) ||
         !integer(parameter("decoder"), 3, profile.decoder) ||
         !integer(parameter("rssi"), 127, profile.minRssi) ||
         !integer(parameter("snr"), 127, profile.minSnr)) return request->send(400);
      auto list = parameter("frequencies");
      list.trim();
      while(list.length())
      {
        const auto comma = list.indexOf(',');
        auto item = comma < 0 ? list : list.substring(0, comma);
        item.trim();
        if(profile.count == ITEM_COUNT(profile.watchHz) ||
           !integer(item, 110000000, profile.watchHz[profile.count]) || !profile.watchHz[profile.count])
          return request->send(400);
        ++profile.count;
        if(comma < 0) break;
        list = list.substring(comma + 1);
      }
      if(!etmConfigure(slot, profile)) return request->send(409, "text/plain", "Invalid profile or receiver busy");
    }
    else return request->send(400);
    request->redirect("/dx/monitor");
  });
  server.on("/dx/log", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!request->hasParam("action", true)) return request->send(400);
    const auto action = request->getParam("action", true)->value();
    if(action == "clear")
    {
      if(!request->hasParam("confirm", true) || request->getParam("confirm", true)->value() != "CLEAR")
        return request->send(400, "text/plain", "Type CLEAR to delete the RX log");
      if(!dx::clearLog()) return request->send(503, "text/plain", "Log unavailable");
    }
    else if(action == "enable" || action == "disable")
    {
      if(!dx::setAutoLog(action == "enable")) return request->send(503, "text/plain", "Settings unavailable");
    }
    else return request->send(400);
    request->redirect("/dx");
  });

  server.on("/dx/databases", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    String output;
    const char *names[] = {"FM", "AM/SW", "CTY"};
    for(auto kind : {dx::Kind::Fm, dx::Kind::Shortwave, dx::Kind::Cty})
    {
      output += names[unsigned(kind) - 1];
      output += ' ';
      output += dx::databaseStatus(kind);
      output += '\n';
      output += dx::databaseUpdateStatus(kind);
      output += " | Interval (minutes) ";
      output += String(dx::databaseUpdateInterval(kind));
      output += " | Last successful check (Unix UTC) ";
      output += String(dx::databaseUpdateSuccess(kind));
      output += '\n';
      char url[240];
      dx::databaseManifestUrl(kind, url);
      if(url[0])
      {
        output += "Manifest ";
        output += url;
        output += '\n';
      }
      dx::Header header;
      size_t size;
      if(!dx::databaseMetadata(kind, header, size)) continue;
      char details[180];
      snprintf(details, sizeof(details), "ATDX %u | %s | Source date %lu | Valid %lu to %lu | %lu records | %lu bytes\n",
               header.recordSize == 52 ? 2 : 1, header.coverage, (unsigned long)header.source,
               (unsigned long)header.validFrom, (unsigned long)header.validUntil,
               (unsigned long)header.count, (unsigned long)size);
      output += details;
    }
    request->send(200, "text/plain; charset=utf-8", output);
  });
  server.on("/dx/update", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!request->hasParam("action", true) || !request->hasParam("kind", true)) return request->send(400);
    const auto action = request->getParam("action", true)->value();
    const auto input = request->getParam("kind", true)->value();
    if(input != "fm" && input != "sw" && input != "cty") return request->send(400);
    const auto kind = input == "fm" ? dx::Kind::Fm : input == "sw" ? dx::Kind::Shortwave : dx::Kind::Cty;
    if(action == "cancel") dx::cancelDatabaseUpdate();
    else if(action == "refresh")
    {
      if(!dx::requestDatabaseUpdate(kind)) return request->send(400, "text/plain", "Save an HTTPS manifest URL first");
    }
    else if(action == "save")
    {
      if(!request->hasParam("minutes", true) || !request->hasParam("url", true)) return request->send(400);
      const auto interval = request->getParam("minutes", true)->value();
      const auto minutes = interval.toInt();
      if(minutes < 0 || String(minutes) != interval ||
         !dx::setDatabaseUpdate(kind, request->getParam("url", true)->value().c_str(), minutes))
        return request->send(400, "text/plain", "Invalid update settings or receiver busy");
    }
    else return request->send(400);
    request->redirect("/dx/databases");
  });
  for(auto kind : {dx::Kind::Fm, dx::Kind::Shortwave, dx::Kind::Cty})
  {
    const char *routes[] = {"/dx/fm", "/dx/sw", "/dx/cty"};
    const char *route = routes[unsigned(kind) - 1];
    server.on(route, HTTP_GET, [kind](AsyncWebServerRequest *request) {
      if(!webIsAuthenticated(request)) return request->requestAuthentication();
      if(!LittleFS.exists(dx::databasePath(kind))) return request->send(404);
      request->send(LittleFS, dx::databasePath(kind), "application/octet-stream", true);
    });
    server.on(route, HTTP_POST, [kind](AsyncWebServerRequest *request) {
      if(!webIsAuthenticated(request)) return request->requestAuthentication();
      if(request->getResponse()) return;
      if(!request->_tempObject || !request->hasParam("database", true, true))
        return request->send(400, "text/plain", "Select one ATDX file");
      request->_tempFile.close();
      if(!LittleFS.rename(dx::uploadPath(kind), dx::pendingPath(kind)))
        return request->send(503, "text/plain", "Could not queue database verification");
      request->redirect("/dx");
    }, [kind](AsyncWebServerRequest *request, const String &filename, size_t index,
             uint8_t *data, size_t len, bool) {
      if(!webIsAuthenticated(request) || request->getResponse()) return;
#ifdef ATS_ADC1_MOD
      if(digitalRunning()) return request->send(409, "text/plain", "Stop the decoder before updating databases");
#endif
      if(!index)
      {
        if(request->_tempObject || !filename.endsWith(".atdx")) return request->send(400);
        if(!dx::takeDatabaseTransfer()) return request->send(409, "text/plain", "Database transfer busy");
        if(LittleFS.exists(dx::pendingPath(kind)))
        {
          dx::releaseDatabaseTransfer();
          return request->send(409, "text/plain", "Database verification still pending");
        }
#ifdef ATS_LOCAL_FM_LAB
        if(!internetRadio::takeLabFlash(false))
        {
          dx::releaseDatabaseTransfer();
          return request->send(409, "text/plain", "Local FM active");
        }
#endif
        request->onDisconnect([request, kind]() {
          request->_tempFile.close();
          LittleFS.remove(dx::uploadPath(kind));
#ifdef ATS_LOCAL_FM_LAB
          internetRadio::releaseLabFlash(false);
#endif
          dx::releaseDatabaseTransfer();
        });
        request->client()->setRxTimeout(15);
        LittleFS.remove(dx::uploadPath(kind));
        const auto total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
        const auto needed = request->contentLength();
        if(used >= total || total - used <= 65536 || needed > total - used - 65536)
          return request->send(507, "text/plain", "Insufficient LittleFS space for safe replacement");
        request->_tempObject = calloc(1, 1);
        if(!request->_tempObject) return request->send(503);
        request->_tempFile = LittleFS.open(dx::uploadPath(kind), "w");
      }
      if(!request->_tempFile || request->_tempFile.write(data, len) != len)
        request->send(507, "text/plain", "Database write failed");
    });
  }
}

void webInit()
{
  // Reload authentication on each network initialization, but register routes once.
  prefs.begin("network", true, STORAGE_PARTITION);
  loginUsername = prefs.getString("loginusername", "");
  loginPassword = prefs.getString("loginpassword", "");
  prefs.end();

  static bool initialized = false;
  if(initialized) return;
  initialized = true;

  server.on("/", HTTP_ANY, [] (AsyncWebServerRequest *request) {
    request->send(200, "text/html", webRadioPage());
  });

  server.on("/memory", HTTP_GET, [] (AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    request->send(200, "text/html", webMemoryPage());
  });
  server.on("/memory", HTTP_POST, webSetMemories);

  server.on("/config", HTTP_ANY, [] (AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    request->send(200, "text/html", webConfigPage());
  });

  server.on("/wifi", HTTP_GET, [] (AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    request->send(200, "text/html", webWiFiPage());
  });
  server.on("/wifi", HTTP_POST, webSetWiFi);

#ifdef ATS_UNIVERSAL
  const auto catalogToken = []() -> const String & {
    static const String token = String(esp_random(), HEX) + "-" + String(esp_random(), HEX);
    return token;
  };
  const auto escapeCatalog = [](String &page, const char *text) {
    for(; *text; ++text) {
      switch(*text) {
        case '&': page += F("&amp;"); break;
        case '<': page += F("&lt;"); break;
        case '>': page += F("&gt;"); break;
        case '"': page += F("&quot;"); break;
        case '\'': page += F("&#39;"); break;
        default: page += *text; break;
      }
    }
  };
  server.on("/internet-radio/logo", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto logo = radioCatalog::readLogo();
    if(!logo.bytes) return request->send(404);
    auto *response = request->beginResponse(logo.type, logo.size, [logo](uint8_t *out, size_t length, size_t offset) {
      if(offset >= logo.size) return size_t{0};
      const auto count = std::min(length, logo.size - offset);
      memcpy(out, logo.bytes.get() + offset, count);
      return count;
    });
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("X-Content-Type-Options", "nosniff");
    request->send(response);
  });
  const auto exportStations = [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    struct Export {
      internetRadio::Station stations[internetRadio::stationCount];
      unsigned count = 0, record = 0;
      size_t position = 0, length = 0;
      char line[640];
    };
    auto *memory = heap_caps_malloc(sizeof(Export), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(!memory) return request->send(503);
    auto state = std::shared_ptr<Export>(new (memory) Export, heap_caps_free);
    state->count = internetRadio::snapshotStations(state->stations);
    if(state->count > internetRadio::stationCount) return request->send(503);
    const bool pls = request->url().endsWith(".pls");
    auto *response = request->beginChunkedResponse(pls ? "audio/x-scpls; charset=utf-8" : "audio/x-mpegurl; charset=utf-8",
      [state, pls](uint8_t *out, size_t capacity, size_t) -> size_t {
        size_t used = 0;
        while(used < capacity) {
          if(state->position == state->length) {
            if(state->record == 0) {
              const char *header = pls ? ats::localfm::plsHeader : "#EXTM3U\r\n";
              state->length = strlen(header);
              memcpy(state->line, header, state->length);
            } else if(state->record <= state->count) {
              const auto &station = state->stations[state->record - 1];
              state->length = pls ? ats::localfm::formatPlsEntry(state->line, state->record, station.name, station.url) :
                                    ats::localfm::formatM3uEntry(state->line, station.name, station.url);
            } else if(pls && state->record == state->count + 1)
              state->length = ats::localfm::formatPlsFooter(state->line, state->count);
            else break;
            ++state->record;
            state->position = 0;
          }
          const auto size = std::min(capacity - used, state->length - state->position);
          memcpy(out + used, state->line + state->position, size);
          state->position += size;
          used += size;
        }
        return used;
      });
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Content-Disposition", pls ? "attachment; filename=ats-stations.pls" :
                                                    "attachment; filename=ats-stations.m3u");
    request->send(response);
  };
  server.on("/internet-radio/export.m3u", HTTP_GET, exportStations);
  server.on("/internet-radio/export.pls", HTTP_GET, exportStations);
  server.on("/internet-radio/import", HTTP_POST, [catalogToken, escapeCatalog](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto *token = request->getParam("token", true);
    if(!token || token->value() != catalogToken()) return request->send(403);
    if(const auto *confirm = request->getParam("confirm", true)) {
      const std::lock_guard<std::mutex> lock(playlistPreviewMutex);
      if(!playlistPreview || confirm->value() != String(playlistPreviewId) ||
         millis() - playlistPreviewAt >= 120000) return request->send(409, "text/plain", "Import preview expired.");
      const auto result = internetRadio::savePlaylistStations(playlistPreview.get(), playlistPreviewCount);
      if(result == internetRadio::Save::Ok) {
        playlistPreview.reset();
        return request->redirect("/internet-radio");
      }
      if(result == internetRadio::Save::Full) return request->send(409, "text/plain", "Playlist exceeds free preset slots.");
      if(result == internetRadio::Save::Busy) return request->send(409, "text/plain", "Stop playback before importing.");
      return request->send(503, "text/plain", "Could not save the playlist.");
    }

    const auto *text = request->getParam("playlist", true);
    const auto *origin = request->getParam("origin", true);
    const auto *upload = static_cast<PlaylistUpload *>(request->_tempObject);
    if(!origin || origin->value().length() > 512) return request->send(400);
    if(!upload && request->contentLength() > 3 * (pastedPlaylistLimit + 512) + 128) return request->send(413);
    if(upload && (!upload->final || !request->hasParam("file", true, true))) return request->send(400);
    if(!upload && (!text || text->value().length() > pastedPlaylistLimit)) return request->send(400);
    const auto input = upload && upload->used ? std::string_view(upload->text, upload->used) :
                       text ? std::string_view(text->value().c_str(), text->value().length()) : std::string_view{};
    const unsigned limit = upload ? internetRadio::stationCount : 16;
    auto *storage = heap_caps_malloc(limit * sizeof(PlaylistStation), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if(!storage) return request->send(503);
    PlaylistPreview entries(static_cast<PlaylistStation *>(storage), heap_caps_free);
    for(unsigned i = 0; i < limit; ++i) new (entries.get() + i) PlaylistStation;
    unsigned count;
    const auto result = ats::localfm::parseStationPlaylist(input,
        {origin->value().c_str(), origin->value().length()}, entries.get(), limit, count);
    if(result != ats::localfm::PlaylistResult::Ok) {
      return request->send(400, "text/plain", result == ats::localfm::PlaylistResult::Hls ?
        "HLS belongs in the stream URL field / HLS patri do pole URL streamu" :
        "Invalid, empty or oversized playlist / Neplatny, prazdny nebo prilis velky seznam");
    }
    String page = F("<!doctype html><meta charset=utf-8><h1>Import preview / Náhled importu</h1><p>");
    page += count;
    page += F(" stations / stanic</p><ol>");
    for(unsigned i = 0; i < std::min(count, 12u); ++i) {
      page += F("<li>"); escapeCatalog(page, entries.get()[i].name); page += F("</li>");
    }
    if(count > 12) page += F("<li>…</li>");
    const auto id = esp_random();
    {
      const std::lock_guard<std::mutex> lock(playlistPreviewMutex);
      playlistPreview = std::move(entries);
      playlistPreviewId = id;
      playlistPreviewAt = millis();
      playlistPreviewCount = count;
    }
    page += F("</ol><form method=post><input type=hidden name=token value='"); page += catalogToken();
    page += F("'><button name=confirm value="); page += id;
    page += F(">Confirm / Potvrdit</button></form>"
              "<a href='/internet-radio/catalog'>Cancel / Zrušit</a>");
    auto *response = request->beginResponse(200, "text/html; charset=utf-8", page);
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  }, [catalogToken](AsyncWebServerRequest *request, const String &, size_t index,
                    uint8_t *bytes, size_t size, bool final) {
    if(!webIsAuthenticated(request)) return;
    const auto *token = request->getParam("token", true);
    if(!token || token->value() != catalogToken()) return;
    if(request->contentLength() > ats::localfm::stationPlaylistLimit + 4096 ||
       index > ats::localfm::stationPlaylistLimit || size > ats::localfm::stationPlaylistLimit - index)
      return request->send(413);
    if(!index) {
      if(request->_tempObject) return request->send(400);
      auto *memory = heap_caps_malloc(sizeof(PlaylistUpload), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if(!memory) return request->send(503);
      request->_tempObject = new (memory) PlaylistUpload;
    }
    auto *upload = static_cast<PlaylistUpload *>(request->_tempObject);
    if(!upload || upload->final || upload->used != index) return request->send(400);
    memcpy(upload->text + index, bytes, size);
    upload->used += size;
    upload->final = final;
  });
  server.on("/internet-radio/catalog", HTTP_GET, [catalogToken, escapeCatalog](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto status = radioCatalog::status(radioCatalog::Surface::Web);
    String page;
    page.reserve(7500);
    page = F("<!doctype html><meta charset=utf-8><title>Radio Browser</title>"
             "<h1>Radio Browser</h1><p><a href='/internet-radio'>Internet radio / Internetové rádio</a> · "
             "<a href='/internet-radio/catalog'>Refresh / Obnovit</a></p>");
    const auto hidden = [&] {
      page += F("<input type=hidden name=token value='"); page += catalogToken(); page += F("'>");
    };
    const auto escape = [&](const char *text) { escapeCatalog(page, text); };
    page += F("<form method=post>");
    hidden();
    page += F("<label>Filter <select name=filter><option value=0>Popular / Populární</option>"
              "<option value=1>Name / Název</option><option value=2>Country / Země (ISO)</option>"
              "<option value=3>Genre / Žánr</option><option value=4>Language / Jazyk</option>"
              "<option value=5>All stations / Všechny stanice</option><option value=6>Countries / Země</option>"
              "<option value=7>Genres / Žánry</option><option value=8>Languages / Jazyky</option></select></label> "
              "<input name=value maxlength=64><button name=action value=search>Search / Hledat</button>"
              "<button name=action value=cancel>Cancel / Zrušit</button>"
              "<button name=action value=stop>Stop</button></form>");
    if(status.state == radioCatalog::State::Ready && radioCatalog::canRefine(status.filter)) {
      page += F("<form method=post>");
      hidden();
      page += F("<input type=hidden name=generation value='"); page += status.generation;
      page += F("'><label>Search in category / Hledat v kategorii <input name=value maxlength=64></label>"
                "<button name=action value=refine>Search / Hledat</button></form>");
    }
    if(status.state == radioCatalog::State::Ready || status.count) {
      if(!status.count) page += F("<p>No results / Bez výsledků</p>");
      for(unsigned i = 0; i < status.count; ++i) {
        radioCatalog::Entry entry;
        if(!radioCatalog::read(status.generation, i, entry, radioCatalog::Surface::Web)) break;
        page += F("<form method=post>");
        hidden();
        page += F("<input type=hidden name=row value='");
        page += status.generation; page += ':'; page += i; page += F("'><b>");
        escape(entry.station.name); page += F("</b> ");
        if(radioCatalog::category(status.filter)) {
          page += entry.stationCount;
          page += F(" <button name=action value=open>Open / Otevřít</button></form>");
          continue;
        }
        escape(entry.country); page += ' '; escape(entry.codec);
        if(entry.bitrate) { page += ' '; page += entry.bitrate; page += F(" kbps"); }
        else page += F(" · bitrate unknown / neznámý");
#ifdef ATS_LOCAL_FM_LAB
        page += F(" <button name=action value=play>Play / Přehrát</button>");
#endif
        page += F(" <button name=action value=save>Save preset / Uložit předvolbu</button></form>");
      }
      page += F("<form method=post>");
      hidden();
      if(status.offset) page += F("<button name=action value=prev>Previous / Předchozí</button>");
      if(status.more) page += F("<button name=action value=next>Next / Další</button>");
      page += F("</form>");
    }
    if(status.state != radioCatalog::State::Ready) {
      const char *description = status.state == radioCatalog::State::Loading ? "Loading / Načítám" :
        status.state == radioCatalog::State::Clock ? "Clock needed for TLS / Nastavte čas" :
        status.state == radioCatalog::State::Offline ? "Wi-Fi offline" :
        status.state == radioCatalog::State::Limited ? "Try again later / Zkuste později" :
        status.state == radioCatalog::State::AudioBusy ? "Waiting for audio buffer / Čekám na rezervu zvuku" :
        status.state == radioCatalog::State::Memory ? "Low memory. Stop playback / Málo paměti. Zastavte přehrávání." :
        status.state == radioCatalog::State::Idle ? "" : "Catalog unavailable / Katalog nedostupný";
      page += F("<p>"); page += description; page += F("</p>");
      if(status.state != radioCatalog::State::Loading && status.state != radioCatalog::State::Idle) {
        page += F("<form method=post>"); hidden();
        page += F("<button name=action value=retry>Retry / Zkusit znovu</button></form>");
      }
    }
    page += F("<h2>Recent / Naposledy hrané</h2>");
    for(unsigned i = 0; i < radioCatalog::recentCount(); ++i) {
      radioCatalog::Entry entry;
      if(!radioCatalog::readRecent(i, entry)) continue;
      page += F("<form method=post>"); hidden();
      page += F("<input type=hidden name=uuid value='"); escape(entry.uuid); page += F("'>");
      escape(entry.station.name);
#ifdef ATS_LOCAL_FM_LAB
      page += F(" <button name=action value=recent>Play / Přehrát</button>");
#endif
      page += F("</form>");
    }
    page += F("<form method=post>"); hidden();
    page += F("<button name=action value=clear>Clear history / Smazat historii</button></form>"
              "<h2>M3U / PLS</h2><p><a href='/internet-radio/export.m3u'>Export M3U</a> · "
              "<a href='/internet-radio/export.pls'>Export PLS</a></p>"
              "<form method=post action='/internet-radio/import'>"); hidden();
    page += F("<label>Base URL / Zdrojová URL <input name=origin maxlength=512></label><br>"
              "<textarea name=playlist maxlength=");
    page += pastedPlaylistLimit;
    page += F(" rows=6 cols=48 required></textarea><br>"
              "<button>Preview / Náhled</button></form>");
    page += F("<form method=post enctype='multipart/form-data' action='/internet-radio/import'>"); hidden();
    page += F("<label>Base URL / Zdrojová URL <input name=origin maxlength=512></label><br>"
              "<label>Playlist file / Soubor seznamu <input name=file type=file accept='.m3u,.m3u8,.pls' required></label>"
              "<button>Preview file / Náhled souboru</button></form>");
    auto *response = request->beginResponse(200, "text/html; charset=utf-8", page);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Content-Security-Policy", "default-src 'none'; form-action 'self'; frame-ancestors 'none'");
    request->send(response);
  });
  server.on("/internet-radio/catalog", HTTP_POST, [catalogToken](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(request->contentLength() > 1024) return request->send(413);
    const auto *token = request->getParam("token", true);
    const auto *action = request->getParam("action", true);
    if(!token || token->value() != catalogToken() || !action) return request->send(403);
    const auto &op = action->value();
    constexpr auto surface = radioCatalog::Surface::Web;
    if(op == "cancel") radioCatalog::cancel(surface);
    else if(op == "retry") {
      if(!radioCatalog::refresh(surface)) return request->send(409);
    }
    else if(op == "logo") {
      if(!internetRadio::requestStationLogo()) return request->send(409, "text/plain", "Start a catalog station first / Nejprve spusťte katalogovou stanici");
      return request->redirect("/internet-radio");
    }
    else if(op == "hide-logo") {
      radioCatalog::clearLogo();
      return request->redirect("/internet-radio");
    }
    else if(op == "stop") {
#ifdef ATS_LOCAL_FM_LAB
      internetRadio::cancelCatalogPlayback();
#else
      internetRadio::stop();
#endif
    }
    else if(op == "clear") radioCatalog::clearRecent();
#ifdef ATS_LOCAL_FM_LAB
    else if(op == "recent") {
      const auto *uuid = request->getParam("uuid", true);
      radioCatalog::Entry entry;
      bool accepted = false;
      for(unsigned i = 0; uuid && i < radioCatalog::recentCount(); ++i) {
        if(radioCatalog::readRecent(i, entry) && uuid->value() == entry.uuid) {
          accepted = internetRadio::queueCatalogPlayback(entry.station, entry.uuid);
          break;
        }
      }
      if(!accepted) return request->send(409);
    }
#endif
    else if(op == "prev" || op == "next") {
      if(!radioCatalog::page(op == "next", surface)) return request->send(409);
    } else if(op == "refine") {
      const auto *version = request->getParam("generation", true);
      const auto *value = request->getParam("value", true);
      unsigned generation;
      char extra;
      if(!version || !value || sscanf(version->value().c_str(), "%u%c", &generation, &extra) != 1)
        return request->send(400);
      auto name = value->value();
      name.trim();
      if(!radioCatalog::searchWithin(generation, {name.c_str(), name.length()}, surface)) return request->send(409);
    } else if(op == "search") {
      const auto *filter = request->getParam("filter", true);
      const auto *value = request->getParam("value", true);
      if(!filter || !value || filter->value().length() != 1 || filter->value()[0] < '0' || filter->value()[0] > '8')
        return request->send(400);
      auto text = value->value();
      text.trim();
      const auto kind = static_cast<radioCatalog::Filter>(filter->value()[0] - '0');
      if(kind == radioCatalog::Filter::Country) text.toUpperCase();
      if(!radioCatalog::search(kind, {text.c_str(), text.length()}, 0, surface)) return request->send(400);
    } else if(op == "play" || op == "save" || op == "open") {
      const auto *row = request->getParam("row", true);
      unsigned generation, index;
      char extra;
      radioCatalog::Entry entry;
      if(!row || sscanf(row->value().c_str(), "%u:%u%c", &generation, &index, &extra) != 2 ||
         !radioCatalog::read(generation, index, entry, surface)) return request->send(409);
      if(op == "open") {
        if(*entry.uuid) return request->send(400);
        const auto category = radioCatalog::status(surface);
        if(category.generation != generation || !radioCatalog::category(category.filter)) return request->send(409);
        const auto kind = category.filter == radioCatalog::Filter::Countries ? radioCatalog::Filter::Country :
                          category.filter == radioCatalog::Filter::Tags ? radioCatalog::Filter::Tag : radioCatalog::Filter::Language;
        if(!radioCatalog::search(kind, entry.station.url, 0, surface)) return request->send(409);
      } else if(op == "save") {
        if(internetRadio::saveCatalogStation(entry.station, entry.uuid) != internetRadio::Save::Ok)
          return request->send(409, "text/plain", "Preset storage full or busy / Predvolby jsou plne nebo obsazene");
      }
#ifdef ATS_LOCAL_FM_LAB
      else if(!internetRadio::queueCatalogPlayback(entry.station, entry.uuid)) return request->send(409);
#else
      else return request->send(405);
#endif
    } else return request->send(400);
    request->redirect("/internet-radio/catalog");
  });
  server.on("/internet-radio", HTTP_GET, [catalogToken](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    static const char title[] = "Internet radio / Internetové rádio";
    static const char body[] PROGMEM = R"HTML(
{{{navigation}}}
<H1>{{title}}</H1>
{{{fm_output}}}
{{{hls_quality}}}
<H2>Stations / Stanice</H2>
{{{stations}}}
<FORM METHOD="POST" ACTION="/internet-radio">
  <LABEL>Name / Název <INPUT NAME="name" MAXLENGTH="64" REQUIRED></LABEL>
  <LABEL>MP3 / AAC / Ogg / FLAC / HLS URL <INPUT NAME="url" TYPE="url" MAXLENGTH="512" REQUIRED></LABEL>
  <BUTTON NAME="action" VALUE="add">Add station / Přidat stanici</BUTTON>
</FORM>
<H2>Playback / Přehrávání</H2>
<P>{{status_en}} / {{status_cs}}</P>
<DL>
  <DT>Decoded time / Délka dekódovaného audia</DT><DD>{{seconds}} s</DD>
  <DT>Bitrate / Datový tok</DT><DD>{{bitrate}}</DD>
  <DT>Peak PCM buffer / Nejvyšší zaplnění PCM fronty</DT><DD>{{buffer}} ms</DD>
  <DT>Reconnect attempts / Pokusy o obnovení spojení</DT><DD>{{reconnects}}</DD>
  <DT>PCM buffer current / minimum / Aktuální fronta a minimum</DT><DD>{{pcm_now}} / {{pcm_min}} ms</DD>
  <DT>Longest stream read / Nejdelší čtení streamu</DT><DD>{{read_max}} ms</DD>
  <DT>Stream phase, format and HTTP status / Fáze, formát a stav HTTP</DT><DD>{{source_phase}} / {{source_kind}} / {{source_http}}</DD>
  <DT>Max. public address lookup / connection incl. TLS / response headers</DT><DD>{{net_times}} µs</DD>
  <DT>Max. decode step / PCM queue write — dekódování / zápis PCM</DT><DD>{{audio_times}} µs</DD>
  <DT>Last reconnect reason / Důvod posledního obnovení</DT><DD>{{retry_en}} / {{retry_cs}}</DD>
  <DT>Stop to worker exit / tuner restored — Stop do ukončení úlohy / obnovy tuneru</DT><DD>{{worker_stop}} ms</DD>
  <DT>Catalog during playback / deferred requests / max. connect since boot</DT><DD>{{catalog_stats}}</DD>
  <DT>Minimum free worker stack / Minimum volného zásobníku</DT><DD>{{worker_stack}} B</DD>
  <DT>PCM starvation / DMA underruns / Výpadky PCM a DMA</DT><DD>{{pcm_drop}} / {{dma_drop}}</DD>
  <DT>Wi-Fi RSSI</DT><DD>{{wifi_rssi}} dBm</DD>
  <DT>Internal RAM free / boot minimum / largest block</DT><DD>{{dram}} B</DD>
  <DT>PSRAM free / boot minimum / largest block</DT><DD>{{psram}} B</DD>
  <DT>Station name / Název stanice</DT><DD>{{station}}</DD>
  <DT>Stream title / Název pořadu či skladby</DT><DD>{{stream_title}}</DD>
</DL>
{{{logo}}}
<FORM METHOD="POST" ACTION="/internet-radio/catalog"><INPUT TYPE="hidden" NAME="token" VALUE="{{logo_token}}"><BUTTON NAME="action" VALUE="logo">Load station logo / Načíst logo stanice</BUTTON> <BUTTON NAME="action" VALUE="hide-logo">Hide logo / Skrýt logo</BUTTON></FORM>
<P><A HREF="/internet-radio/catalog">Online catalog / Online katalog</A> · <A HREF="/internet-radio">Refresh status / Obnovit stav</A></P>
)HTML";
    char station[97], streamTitle[129];
    internetRadio::copyStationName(station, sizeof(station));
    internetRadio::copyStreamTitle(streamTitle, sizeof(streamTitle));
    const auto bitrate = internetRadio::bitrate();
    const auto timing = internetRadio::timing();
    const auto catalog = radioCatalog::networkStats();
    const auto heap = [](uint32_t caps) {
      return String(heap_caps_get_free_size(caps)) + " / " + String(heap_caps_get_minimum_free_size(caps)) +
             " / " + String(heap_caps_get_largest_free_block(caps));
    };
    String statusEn = internetRadio::description();
    String statusCs = internetRadio::description(true);
    if(const auto httpStatus = internetRadio::httpStatus(); httpStatus > 0) {
      statusEn += " (HTTP ";
      statusEn += httpStatus;
      statusEn += ')';
    }
    auto* response = request->beginResponse(200, "text/html; charset=utf-8",
      webPage(body, title, {
        {"title", title},
        {"status_en", statusEn},
        {"status_cs", statusCs},
        {"seconds", String(internetRadio::secondsDecoded())},
        {"bitrate", bitrate ? String(bitrate) + " kbps" : String("—")},
        {"buffer", String(internetRadio::peakBufferMs())},
        {"reconnects", String(internetRadio::reconnectAttempts())},
        {"pcm_now", String(internetRadio::bufferMs())},
        {"pcm_min", String(internetRadio::minimumBufferMs())},
        {"read_max", String(internetRadio::maxReadMs())},
        {"source_phase", timing.phase}, {"source_kind", timing.kind},
        {"source_http", timing.httpStatus ? String(timing.httpStatus) : String("—")},
        {"net_times", (timing.dnsUs ? String(timing.dnsUs) : String("—")) + " / " + String(timing.connectUs) + " / " + String(timing.headersUs)},
        {"audio_times", String(timing.decodeUs) + " / " + String(timing.feedUs)},
        {"retry_en", timing.retryReasonEn}, {"retry_cs", timing.retryReasonCs},
        {"worker_stop", String(timing.stopMs) + " / " + String(timing.restoreMs)}, {"worker_stack", String(timing.stackFree)},
        {"catalog_stats", String(catalog.duringPlayback) + " / " + String(catalog.deferred) + " / " + String(catalog.maxConnectMs) + " ms"},
        {"pcm_drop", String(internetRadio::starvationCount())},
        {"dma_drop", String(internetRadio::dmaUnderrunCount())},
        {"wifi_rssi", String(WiFi.RSSI())},
        {"dram", heap(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)},
        {"psram", heap(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)},
        {"logo_token", catalogToken()},
        {"station", *station ? station : "—"},
        {"stream_title", *streamTitle ? streamTitle : "—"}
      }, {
        {"navigation", [](String &out) { webNavigation(out, "/internet-radio"); }},
        {"logo", [](String &out) {
          using radioCatalog::LogoState;
          const char *status;
          switch(radioCatalog::logoStatus()) {
            case LogoState::Idle: return;
            case LogoState::Ready:
              out += R"HTML(<P><A HREF="/internet-radio/logo"><IMG SRC="/internet-radio/logo" WIDTH="80" ALT="Station logo / Logo stanice"></A></P>)HTML";
              return;
            case LogoState::Loading: status = "Loading / Načítá se"; break;
            case LogoState::Missing: status = "No logo in the catalog / Katalog logo neuvádí"; break;
            case LogoState::Unsupported: status = "Unsupported format or over 32 KiB / Nepodporovaný formát nebo více než 32 KiB"; break;
            case LogoState::Memory: status = "Low memory / Nedostatek paměti"; break;
            default: status = "Download unavailable / Stažení se nezdařilo"; break;
          }
          pageAppend(out, "<P>Station logo / Logo stanice — {{status}}</P>", {{"status", status}});
        }},
        {"stations", [request](String &out) {
          static const char item[] PROGMEM = R"HTML(
<FORM METHOD="POST" ACTION="/internet-radio">
  <INPUT TYPE="hidden" NAME="slot" VALUE="{{slot}}">
  <INPUT TYPE="hidden" NAME="revision" VALUE="{{revision}}">
  <INPUT TYPE="hidden" NAME="page" VALUE="{{page}}">
  <LABEL>Name / Název <INPUT NAME="name" VALUE="{{name}}" MAXLENGTH="64" REQUIRED></LABEL>
  <LABEL>MP3 / AAC / Ogg / FLAC / HLS URL <INPUT NAME="url" VALUE="{{url}}" TYPE="url" MAXLENGTH="512" REQUIRED></LABEL>
  <LABEL>Group / Skupina <INPUT NAME="group" TYPE="number" MIN="0" MAX="{{max_group}}" VALUE="{{group}}" REQUIRED></LABEL>
  <BUTTON NAME="action" VALUE="edit">Save / Uložit</BUTTON>
  <BUTTON NAME="action" VALUE="group">Set group / Nastavit skupinu</BUTTON>
  <BUTTON NAME="action" VALUE="up">Move up / Výše</BUTTON>
  <BUTTON NAME="action" VALUE="down">Move down / Níže</BUTTON>
  {{{refresh}}}
  <BUTTON NAME="action" VALUE="delete" FORMNOVALIDATE>Smazat / Delete</BUTTON>
</FORM>
)HTML";
          constexpr unsigned pageSize = 8;
          const auto index = internetRadio::stationList();
          unsigned page = 1;
          if(const auto *parameter = request->getParam("page"))
            page = std::clamp(parameter->value().toInt(), 1L, long(std::max(1u, (index.count + pageSize - 1) / pageSize)));
          pageAppend(out, "<P>{{count}} / {{capacity}} · 0 = No group / Bez skupiny</P>",
                     {{"count", String(index.count)}, {"capacity", String(internetRadio::stationCount)}});
          if(page > 1)
            pageAppend(out, "<A HREF='/internet-radio?page={{page}}'>Previous / Předchozí</A> ",
                       {{"page", String(page - 1)}});
          if(page * pageSize < index.count)
            pageAppend(out, "<A HREF='/internet-radio?page={{page}}'>Next / Další</A>", {{"page", String(page + 1)}});
          internetRadio::Station preset;
          for(unsigned i = (page - 1) * pageSize; i < std::min(index.count, page * pageSize); ++i) {
            if(internetRadio::readStation(index.ids[i], preset))
              pageAppend(out, item, {{"slot", String(index.ids[i] + 1)}, {"name", preset.name}, {"url", preset.url},
                         {"revision", String(index.revision)}, {"page", String(page)},
                         {"group", String(index.groups[i])}, {"max_group", String(internetRadio::stationGroupCount)}},
                         {{"refresh", [](String &html) {
#ifdef ATS_LOCAL_FM_LAB
                           html += F("<BUTTON NAME='action' VALUE='refresh-url' FORMNOVALIDATE>"
                                     "Refresh catalog URL / Obnovit adresu z katalogu</BUTTON>");
#else
                           (void)html;
#endif
                         }}});
          }
        }},
        {"hls_quality", [](String &out) {
          const auto selected = internetRadio::hlsQuality();
          pageAppend(out, R"HTML(
<FORM METHOD="POST" ACTION="/internet-radio">
  <LABEL>HLS quality / Kvalita HLS <SELECT NAME="quality">{{{choices}}}</SELECT></LABEL>
  <BUTTON NAME="action" VALUE="hls-quality">Save / Uložit</BUTTON>
</FORM>
)HTML", {}, {{"choices", [selected](String &choices) {
            const char *names[] = {"Auto", "Low / Nízká", "Standard / Standardní", "High / Vysoká"};
            for(unsigned i = 0; i < std::size(names); ++i)
              pageAppend(choices, R"HTML(<OPTION VALUE="{{id}}" {{selected}}>{{name}}</OPTION>)HTML",
                         {{"id", String(i)}, {"selected", i == selected ? "selected" : ""}, {"name", names[i]}});
          }}});
        }},
        {"fm_output", [](String &out) {
#ifdef ATS_LOCAL_FM_LAB
          const auto fixed = internetRadio::fixedPlaybackChannel();
          pageAppend(out, R"HTML(
<FORM METHOD="POST" ACTION="/internet-radio">
  <LABEL>Local FM channel / Kanál Local FM
    <SELECT NAME="channel">
      <OPTION VALUE="0" {{auto}}>Auto (other band first / nejdřív druhé pásmo)</OPTION>
      {{{channels}}}
    </SELECT>
  </LABEL>
  <BUTTON NAME="action" VALUE="channel">Save channel / Uložit kanál</BUTTON>
</FORM>
)HTML", {
            {"auto", fixed ? "" : "selected"}
          }, {
            {"channels", [fixed](String &choices) {
              const auto count = internetRadio::playbackChoiceCount();
              for(unsigned i = 1; i < count; ++i) {
                const auto hz = internetRadio::playbackChoice(i);
                if(hz) pageAppend(choices, R"HTML(<OPTION VALUE="{{hz}}" {{selected}}>{{label}} MHz</OPTION>)HTML",
                                  {{"hz", String(hz)}, {"selected", hz == fixed ? "selected" : ""},
                                   {"label", String(hz < 75000000 ? "OIRT " : "CCIR ") + String(hz / 1e6, 2)}});
              }
            }}
          });
#else
          (void)out;
#endif
        }}
      }));
    if(!response) return request->send(503, "text/plain", "Unable to load radio status.");
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  });
  server.on("/internet-radio", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto* actionParam = request->getParam("action", true);
    if(!actionParam) return request->send(400);
    const auto& action = actionParam->value();
    auto result = internetRadio::Save::Invalid;
    unsigned page = 1;
    if(action == "hls-quality")
    {
      const auto* param = request->getParam("quality", true);
      if(!param || param->value().length() != 1 || param->value()[0] < '0' || param->value()[0] > '3')
        return request->send(400);
      result = internetRadio::setHlsQuality(param->value()[0] - '0');
    }
    else
#ifdef ATS_LOCAL_FM_LAB
    if(action == "channel")
    {
      const auto* param = request->getParam("channel", true);
      if(!param) return request->send(400);
      const auto hz = param->value().toInt();
      if(hz >= 0 && String(hz) == param->value()) result = internetRadio::setPlaybackChannel(hz);
    }
    else
#endif
    {
      unsigned slot = internetRadio::stationCount;
      unsigned expected = UINT32_MAX;
      const bool arrange = action == "up" || action == "down" || action == "group";
      if(action == "edit" || action == "delete" || action == "refresh-url" || arrange)
      {
        const auto* param = request->getParam("slot", true);
        const auto* version = request->getParam("revision", true);
        char extra;
        if(!param || !version || sscanf(version->value().c_str(), "%u%c", &expected, &extra) != 1)
          return request->send(400);
        const auto value = param->value().toInt();
        if(value < 1 || value > long(internetRadio::stationCount) || String(value) != param->value())
          return request->send(400);
        slot = value - 1;
        if(const auto *selectedPage = request->getParam("page", true))
          page = std::clamp(selectedPage->value().toInt(), 1L, long(internetRadio::stationCount));
      }
      if(action == "delete") result = internetRadio::deleteStation(slot, expected);
#ifdef ATS_LOCAL_FM_LAB
      else if(action == "refresh-url") {
        if(!internetRadio::refreshPresetUrl(slot, expected))
          return request->send(409, "text/plain", "Requires an idle catalog preset and Wi-Fi. Wait one minute between URL checks.");
        result = internetRadio::Save::Ok;
      }
#endif
      else if(arrange) {
        const auto *parameter = request->getParam("group", true);
        if(!parameter) return request->send(400);
        const auto group = parameter->value().toInt();
        if(group < 0 || group > long(internetRadio::stationGroupCount) || String(group) != parameter->value())
          return request->send(400);
        result = internetRadio::arrangeStation(slot, group, action == "up" ? -1 : action == "down" ? 1 : 0, expected);
      }
      else if(action == "add" || action == "edit")
      {
        const auto* nameParam = request->getParam("name", true);
        const auto* urlParam = request->getParam("url", true);
        if(!nameParam || !urlParam) return request->send(400);
        auto name = nameParam->value(), url = urlParam->value();
        name.trim();
        url.trim();
        result = internetRadio::saveStation(slot, {name.c_str(), name.length()}, {url.c_str(), url.length()}, expected);
      }
    }
    switch(result)
    {
      case internetRadio::Save::Busy: return request->send(409, "text/plain", "Stop playback or the decoder, or wait for storage.");
      case internetRadio::Save::Invalid: return request->send(400, "text/plain", "Invalid station name, HTTP(S) URL, or band.");
      case internetRadio::Save::Full: return request->send(409, "text/plain", "All 250 station slots are occupied.");
      case internetRadio::Save::Changed: return request->send(409, "text/plain", "Preset list changed. Reload the page.");
      case internetRadio::Save::StorageError: return request->send(503, "text/plain", "Could not save internet radio settings.");
      case internetRadio::Save::Ok: return request->redirect(String("/internet-radio?page=") + page);
    }
  });
#endif

  server.on("/screenshot.bmp", HTTP_GET, [] (AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(const char *error = webScreenshotAcquire())
      return request->send(503, "text/plain", error);
    AsyncWebServerResponse *response = request->beginResponse(200, "image/bmp", screenshot.bmp, BMP_FILE_SIZE);
    if(!response)
    {
      webScreenshotRelease();
      return request->send(503, "text/plain", "Unable to start screenshot download.");
    }
    // The server closes the connection after the response; aborts release it too.
    request->onDisconnect(webScreenshotRelease);
    response->addHeader("Content-Disposition", String("attachment; filename=\"") + screenshot.filename + "\"");
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  });

  server.on("/splash.png", HTTP_GET, [] (AsyncWebServerRequest *request) {
    if(!LittleFS.exists(SPLASH_PATH))
      return request->send(404, "text/plain", "Not found");
    request->send(LittleFS, SPLASH_PATH, "image/png");
  });

#ifdef ATS_ADC1_MOD
  server.on("/recording", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!usesAdc1Audio()) return request->send(404);
    request->send(200, "text/html", webRecordingPage());
  });
  server.on("/recording", HTTP_POST, webStartRecording);
  server.on("/recording.wav", HTTP_GET, [](AsyncWebServerRequest *request) { webRecordingDownload(request, true); });
  server.on("/recording.json", HTTP_GET, [](AsyncWebServerRequest *request) { webRecordingDownload(request, false); });
  server.on("/sstv.bmp", HTTP_GET, [](AsyncWebServerRequest *request) {
    webReceivedImage(request, digital::Mode::Sstv);
  });
  server.on("/wefax.bmp", HTTP_GET, [](AsyncWebServerRequest *request) {
    webReceivedImage(request, digital::Mode::Wefax);
  });
  server.on("/hell.bmp", HTTP_GET, [](AsyncWebServerRequest *request) {
    webReceivedImage(request, digital::Mode::FeldHell);
  });
  server.on("/digital.tsv", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!usesAdc1Audio()) return request->send(404);
    const String content = digitalExport();
    if(content.isEmpty()) return request->send(503, "text/plain", "Decoder history unavailable.");
    AsyncWebServerResponse *response = request->beginResponse(200, "text/tab-separated-values", content);
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Content-Disposition", "attachment; filename=ats-digital.tsv");
    request->send(response);
  });
  server.on("/packets.tsv", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!usesAdc1Audio()) return request->send(404);
    const String content = digital::exportPackets();
    if(content.isEmpty()) return request->send(503, "text/plain", "Packet history unavailable.");
    auto *response = request->beginResponse(200, "text/tab-separated-values", content);
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Content-Disposition", "attachment; filename=ats-packets.tsv");
    request->send(response);
  });
  server.on("/spectrum.csv", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!usesAdc1Audio()) return request->send(404);
    const String content = digitalSpectrumCsv();
    if(content.isEmpty()) return request->send(503, "text/plain", "Live spectrum unavailable.");
    AsyncWebServerResponse *response = request->beginResponse(200, "text/csv", content);
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    response->addHeader("Content-Disposition", "attachment; filename=ats-spectrum.csv");
    request->send(response);
  });
  server.on("/digital.json", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!usesAdc1Audio()) return request->send(404);
    const auto data = std::unique_ptr<digital::Snapshot>(new(std::nothrow) digital::Snapshot);
    if(!data) return request->send(503);
    digital::snapshot(*data);
    char rate[24] = "null", spread[24] = "null";
    if(data->adcRateIntervals) snprintf(rate, sizeof(rate), "%.3f", data->adcRateHz);
    if(data->adcRateIntervals > 1) snprintf(spread, sizeof(spread), "%.3f", data->adcRateSpreadHz);
    char json[2816];
    int size = snprintf(json, sizeof(json),
             "{\"adc_input_discontinuities\":%lu,\"rf_discontinuities\":%lu,\"decoder_dropped_blocks\":%lu,"
             "\"decoder_overlap_losses\":%lu,\"decoder_queue_high_water\":%lu,\"capture_max_us\":%lu,"
             "\"capture_deadline_misses\":%lu,\"decode_max_us\":%lu,\"adc_stack_free_bytes\":%lu,"
             "\"decoder_stack_free_bytes\":%lu,\"cpu_mhz\":%lu,\"adc_nominal_hz\":48000,"
             "\"adc_estimated_hz\":%s,\"adc_measured_intervals\":%lu,\"adc_rate_spread_hz\":%s,"
             "\"auto_deep_available\":%s,\"deep_attempts\":%lu,\"deep_decoded\":%lu,"
             "\"deep_skipped\":%lu,\"deep_max_us\":%lu,\"deep_wait_max_us\":%lu,"
             "\"pcm_history_available\":%s,\"pcm_refined\":%lu,\"pcm_unavailable\":%lu,\"pcm_gap\":%lu,"
             "\"pcm_overwritten\":%lu,\"pcm_cancelled\":%lu,\"pcm_inconclusive\":%lu,\"pcm_max_us\":%lu,"
             "\"cw_deep_completed\":%lu,\"cw_deep_expired\":%lu,\"cw_deep_overloaded\":%lu,\"cw_deep_samples\":%lu,\"cw_deep_merged\":%lu,"
             "\"cw_acquire_available\":%s,\"cw_acquire_attempts\":%lu,\"cw_acquire_rejected\":%lu,"
             "\"cw_acquire_recovered\":%lu,\"cw_acquire_expired\":%lu,\"cw_acquire_lost\":%lu,\"cw_acquire_workspace_bytes\":%lu,"
             "\"cw_acquire_fft\":%lu,\"cw_acquire_fft_reused\":%lu,\"cw_acquire_envelope_reused\":%lu,\"cw_acquire_candidates\":%lu,"
             "\"cw_acquire_tracked\":%lu,"
             "\"wspr_pcm_seconds\":%u,\"wspr_searching\":%s,\"wspr_expired_starts\":%lu,\"wspr_work_max_us\":%lu,"
             "\"packet_frames\":%lu,\"packet_bad_fcs_candidates\":%lu,\"packet_malformed_candidates\":%lu,\"cw_channels\":[",
             (unsigned long)data->adcDiscontinuities, (unsigned long)data->rfDiscontinuities,
             (unsigned long)data->decoderDrops, (unsigned long)data->decoderOverlapLosses,
             (unsigned long)data->decoderQueueHighWater, (unsigned long)data->maxCaptureUs,
             (unsigned long)data->captureDeadlineMisses, (unsigned long)data->maxDecodeUs,
             (unsigned long)data->adcStackFree, (unsigned long)data->decoderStackFree, (unsigned long)data->cpuMhz,
             rate, (unsigned long)data->adcRateIntervals, spread, data->deepAvailable ? "true" : "false",
             (unsigned long)data->deepAttempts, (unsigned long)data->deepDecoded,
             (unsigned long)data->deepSkipped, (unsigned long)data->deepMaxUs, (unsigned long)data->deepWaitMaxUs,
             data->pcmHistoryAvailable ? "true" : "false", (unsigned long)data->pcmRefined,
             (unsigned long)data->pcmUnavailable, (unsigned long)data->pcmGaps, (unsigned long)data->pcmOverwritten,
             (unsigned long)data->pcmCancelled, (unsigned long)data->pcmInconclusive, (unsigned long)data->pcmMaxUs,
             (unsigned long)data->cwDeepCompleted, (unsigned long)data->cwDeepExpired,
             (unsigned long)data->cwDeepOverloaded, (unsigned long)data->cwDeepSamples, (unsigned long)data->cwDeepMerged,
             data->cwAcquireAvailable ? "true" : "false", (unsigned long)data->cwAcquireAttempts,
             (unsigned long)data->cwAcquireRejected, (unsigned long)data->cwAcquireRecovered,
             (unsigned long)data->cwAcquireExpired, (unsigned long)data->cwAcquireLost, (unsigned long)data->cwAcquireBytes,
             (unsigned long)data->cwAcquireSpectra, (unsigned long)data->cwAcquireReusedSpectra,
             (unsigned long)data->cwAcquireReusedFrames, (unsigned long)data->cwAcquireCandidates,
             (unsigned long)data->cwAcquireTracked,
             data->wsprSeconds, data->wsprSearching ? "true" : "false",
             (unsigned long)data->wsprExpiredStarts, (unsigned long)data->wsprWorkMaxUs,
             (unsigned long)data->packetFrames, (unsigned long)data->packetBadFcs, (unsigned long)data->packetMalformed);
    for(unsigned i = 0; i < data->cwChannels.size(); ++i) {
      if(size < 0 || size >= int(sizeof(json))) return request->send(503);
      const auto &lane = data->cwChannels[i];
      const int written = snprintf(json + size, sizeof(json) - size,
                       "%s{\"id\":%u,\"generation\":%lu,\"audio_hz\":%.1f,\"wpm\":%.1f,\"state\":%u,"
                       "\"quality\":%.3f,\"deep\":%s,\"recovered\":%lu}",
                       i ? "," : "", i + 1, (unsigned long)lane.generation, lane.toneHz, lane.wpm, unsigned(lane.sync),
                       lane.quality, lane.recovered ? "true" : "false", (unsigned long)lane.recoveredChars);
      if(written < 0 || written >= int(sizeof(json)) - size) return request->send(503);
      size += written;
    }
    if(size < 0 || size >= int(sizeof(json))) return request->send(503);
    const auto fax = digitalWefaxTuneStatus();
    const auto faxDecoder = digital::imageInfo(digital::Mode::Wefax).fax;
    static constexpr const char *faxStates[] = {"idle", "active", "needs_ssb", "out_of_band", "tune_failed", "restore_failed"};
    static constexpr const char *faxLocks[] = {"search", "candidate", "lock", "holdover", "end"};
    const int written = snprintf(json + size, sizeof(json) - size,
      "],\"wefax_tuning\":{\"state\":\"%s\",\"nominal_hz\":%lu,\"dial_hz\":%lu,\"grid_khz\":%u,"
      "\"bfo_hz\":%d,\"sideband\":%d,\"auto_offset\":%s,\"reverse\":%s},"
      "\"wefax_decoder\":{\"lock\":\"%s\",\"lpm\":%u,\"afc_hz\":%d,\"confidence\":%u,\"mid_frame\":%s,"
      "\"iq\":%s,\"line_us\":%u,\"integrated_pixels\":%u,\"refined_blocks\":%u}}\n",
      faxStates[unsigned(fax.state)], (unsigned long)fax.nominalHz, (unsigned long)fax.dial.hz, unsigned(fax.dial.gridKhz),
      fax.dial.bfoHz, fax.sideband, fax.automatic ? "true" : "false", fax.reverse ? "true" : "false",
      faxLocks[unsigned(faxDecoder.lock)], faxDecoder.lpm, faxDecoder.afcHz, faxDecoder.confidence,
      faxDecoder.midFrame ? "true" : "false", faxDecoder.iq ? "true" : "false", faxDecoder.lineUs,
      faxDecoder.integratedPixels, faxDecoder.repairedBlocks);
    if(written < 0 || written >= int(sizeof(json)) - size) return request->send(503);
    auto *response = request->beginResponse(200, "application/json", json);
    if(!response) return request->send(503);
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  });
#endif

  server.onNotFound([] (AsyncWebServerRequest *request) {
    request->send(404, "text/plain", "Not found");
  });

  // This method saves configuration form contents
  server.on("/setconfig", HTTP_POST, webSetConfig, webUploadSplash);

  server.on("/patches", HTTP_GET, webPatchesPage);
  server.on("/patches", HTTP_POST, webPatchesComplete, webUploadPatch);

  webDx();

  // Start web server
  server.begin();
}

static void webUploadSplash(AsyncWebServerRequest *request, const String &filename,
                            size_t index, uint8_t *data, size_t len, bool final)
{
  if(!webIsAuthenticated(request) || request->getResponse()) return;

  if(index == 0)
  {
    if(request->_tempObject) return request->send(400, "text/plain", "Select one splash image.");
#ifdef ATS_LOCAL_FM_LAB
    if(!internetRadio::takeLabFlash(false)) return request->send(409, "text/plain", "Local FM is active.");
#endif
    LittleFS.remove(SPLASH_TEMP_PATH);

    SplashUploadState *state = static_cast<SplashUploadState *>(calloc(1, sizeof(SplashUploadState)));
    if(!state) {
#ifdef ATS_LOCAL_FM_LAB
      internetRadio::releaseLabFlash(false);
#endif
      return request->send(503, "text/plain", "Not enough memory to receive the image.");
    }

    request->_tempObject = state;
    request->onDisconnect([request, state]() {
      if(state->incomplete)
        request->_tempFile.close();

      // Discard an upload that was not installed by webSetConfig().
      LittleFS.remove(SPLASH_TEMP_PATH);
#ifdef ATS_LOCAL_FM_LAB
      internetRadio::releaseLabFlash(false);
#endif
    });

    // The browser filter is only advisory, so enforce the extension here too.
    if(filename.endsWith(".png"))
    {
      request->_tempFile = LittleFS.open(SPLASH_TEMP_PATH, "w");
      state->incomplete = request->_tempFile;
    }
  }

  SplashUploadState *state = static_cast<SplashUploadState *>(request->_tempObject);

  if(request->_tempFile && len)
  {
    if((index + len) > SPLASH_MAX_FILE_SIZE)
    {
      state->tooLarge = true;
      state->incomplete = false;
      request->_tempFile.close();
      LittleFS.remove(SPLASH_TEMP_PATH);
    }
    else if(request->_tempFile.write(data, len) != len)
    {
      state->incomplete = false;
      request->_tempFile.close();
      LittleFS.remove(SPLASH_TEMP_PATH);
    }
  }

  if(final && request->_tempFile)
    request->_tempFile.close();

  if(final && state)
    state->incomplete = false;
}

static bool webConfigNumber(AsyncWebServerRequest *request, const char *name, int &value,
                            int minimum, int maximum, int step = 1)
{
  if(!request->hasParam(name, true)) return false;
  const String &text = request->getParam(name, true)->value();
  if(!text.length()) return false;
  int number = 0;
  for(size_t i = 0; i < text.length(); i++)
  {
    if(text[i] < '0' || text[i] > '9') return false;
    number = number * 10 + text[i] - '0';
    if(number > maximum) return false;
  }
  if(number < minimum || (number - minimum) % step) return false;
  value = number;
  return true;
}

// Accept only canonical integer strings and supported power values.
static bool webConfigPower(AsyncWebServerRequest *request, const char *name, int &value,
                           bool (*isValid)(int))
{
  if(!request->hasParam(name, true)) return false;
  const String &text = request->getParam(name, true)->value();
  if(!text.length() || text.length() > 4) return false;
  int power = text.toInt();
  if(text != String(power) || !isValid(power)) return false;
  value = power;
  return true;
}

void webSetConfig(AsyncWebServerRequest *request)
{
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return request->send(409, "text/plain", "Local FM is active.");
#endif

  int layout, region, stereo, brightness, sleepTimer, sleepMode, offTimer;
  int usbMode, tcpMode, bleMode, rds, wifiPowerDbm, blePowerDbm;
  int utcOffset, themeIndex;
  int ampClass = -1;
  if(request->hasParam("ampclass", true) && !webConfigNumber(request, "ampclass", ampClass, ampClassFixedD ? 1 : 0, 1))
    return request->send(400, "text/plain", "Invalid amplifier class.");

  if(!webConfigNumber(request, "uilayout", layout, 0, getTotalUILayouts() - 1) ||
     !webConfigNumber(request, "fmregion", region, 0, getTotalFMRegions() - 1) ||
     !webConfigNumber(request, "fmstereo", stereo, 0, getTotalFMStereoModes() - 1) ||
     !webConfigNumber(request, "brightness", brightness, 10, 255, 5) ||
     !webConfigNumber(request, "sleeptimer", sleepTimer, 0, 255, 5) ||
     !webConfigNumber(request, "sleepmode", sleepMode, 0, getTotalSleepModes() - 1) ||
     !webConfigNumber(request, "offtimer", offTimer, 0, 240, 5) ||
     !webConfigNumber(request, "usbmode", usbMode, 0, getTotalUSBModes() - 1) ||
     !webConfigNumber(request, "tcpmode", tcpMode, 0, getTotalTCPModes() - 1) ||
     !webConfigPower(request, "wifipower", wifiPowerDbm, wifiPowerValid) ||
     !webConfigPower(request, "blepower", blePowerDbm, blePowerValid) ||
     !webConfigNumber(request, "blemode", bleMode, 0, getTotalBluetoothModes() - 1) ||
     !webConfigNumber(request, "rds", rds, 0, getTotalRDSModes() - 1) ||
     !webConfigNumber(request, "utcoffset", utcOffset, 0, getTotalUTCOffsets() - 1) ||
     !webConfigNumber(request, "theme", themeIndex, 0, getTotalThemes() - 1))
    return request->send(400, "text/plain", "Invalid configuration value. Reload the Config page and try again.");

  auto *nameParam = request->getParam("receivername", true);
  if(nameParam && !receiverNameValid(nameParam->value()))
    return request->send(400, "text/plain", "Use up to 16 ASCII letters, digits, spaces or hyphens for the receiver name. Start and end with a letter or digit.");

  float factor = 0; // Preserve the current or pending factor on an ordinary save.
  if(request->hasParam("batteryvoltage", true))
  {
    const String &value = request->getParam("batteryvoltage", true)->value();
    if(value.length())
    {
      char *end;
      errno = 0;
      double volts = strtod(value.c_str(), &end);
      if(errno == ERANGE || end != value.c_str() + value.length() ||
         !(volts == 0 || (volts >= 3.0 && volts <= 4.2)))
        return request->send(400, "text/plain", "Enter 3.00 to 4.20 V to calibrate or 0 to restore the default.");
      factor = volts == 0 ? defaultBatteryFactor() : batteryCalibrationFactor(volts);
      if(!factor)
        return request->send(400, "text/plain", "Battery ADC reading is out of range.");
    }
  }

  uint32_t epoch;
  bool setClock = false;

  if(request->hasParam("datetime", true))
  {
    String dateTime = request->getParam("datetime", true)->value();
    if(dateTime != "")
    {
      if(!webParseUTCDateTime(dateTime, &epoch))
        return request->send(400, "text/plain", "Date/time must use the YYYY-mm-dd HH:MM:SS format and contain a valid UTC date and time.");
      setClock = true;
    }
  }

  bool deleteSplash = request->hasParam("deletesplash", true);
  auto *upload = request->getParam("splash", true, true);
  bool installSplash = !deleteSplash && upload && !upload->value().isEmpty();
  if(installSplash)
  {
    SplashUploadState *state = static_cast<SplashUploadState *>(request->_tempObject);
    if(state && state->tooLarge)
      return request->send(413, "text/plain", "The splash image must not exceed 512 KB.");

    if(!upload->value().endsWith(".png"))
      return request->send(400, "text/plain", "The splash image filename must end in .png.");

    if(!LittleFS.exists(SPLASH_TEMP_PATH))
      return request->send(500, "text/plain", "The splash image could not be stored.");

    String error = splashValidate();
    if(!error.isEmpty())
      return request->send(400, "text/plain", error);
  }

  if(nameParam && !prefsSaveReceiverName(nameParam->value()))
    return request->send(500, "text/plain", "Could not save the receiver name.");

  if((deleteSplash && LittleFS.exists(SPLASH_PATH) && !LittleFS.remove(SPLASH_PATH)) ||
     (installSplash && !LittleFS.rename(SPLASH_TEMP_PATH, SPLASH_PATH)))
  {
    String error = deleteSplash? "The splash image could not be deleted." : "The splash image could not be installed.";
    if(nameParam) error += " The receiver name was saved.";
    error += " Other settings were not applied.";
    return request->send(500, "text/plain", error);
  }

  {
    std::lock_guard<std::mutex> lock(configSettings.mutex);
    configSettings.utcOffset = utcOffset;
    configSettings.themeIndex = themeIndex;
    configSettings.reverseScroll = request->hasParam("scroll", true);
    configSettings.zoom = request->hasParam("zoom", true);
    configSettings.halfStep = request->hasParam("encoderhalfstep", true);
    configSettings.acceleration = request->hasParam("encoderacceleration", true);
    configSettings.rds = rds;
    configSettings.setClock = setClock;
    configSettings.epoch = setClock? epoch : 0;
    configSettings.layout = layout;
    configSettings.region = region;
    configSettings.stereo = stereo;
    if(factor) configSettings.pendingBatteryFactor = factor;
    configSettings.brightness = brightness;
    configSettings.sleepTimer = sleepTimer;
    configSettings.sleepMode = sleepMode;
    configSettings.offTimer = offTimer;
    configSettings.usbMode = usbMode;
    configSettings.tcpMode = tcpMode;
    configSettings.bleMode = bleMode;
    configSettings.wifiPowerDbm = wifiPowerDbm;
    configSettings.blePowerDbm = blePowerDbm;
    if(ampClass >= 0) configSettings.pendingAmpClass = ampClass;
    configSettings.clamp = request->hasParam("audioclamp", true);
    configSettings.autoCapacitor = request->hasParam("autoantcap", true);
    configSettings.pending = true;
  }

  // Show config page again
  request->redirect("/config");
}

static void webSetWiFi(AsyncWebServerRequest *request)
{
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return request->send(409, "text/plain", "Local FM is active.");
#endif

  int wifiMode;
  if(!webConfigNumber(request, "wifimode", wifiMode, 0, getTotalWiFiModes() - 1))
    return request->send(400, "text/plain", "Invalid Wi-Fi mode.");

  prefs.begin("network", false, STORAGE_PARTITION);

  // Save user name and password
  if(request->hasParam("username", true) && request->hasParam("password", true))
  {
    loginUsername = request->getParam("username", true)->value();
    loginPassword = request->getParam("password", true)->value();

    prefs.putString("loginusername", loginUsername);
    prefs.putString("loginpassword", loginPassword);
  }

  // Save SSIDs and their passwords
  bool haveSSID = false;
  for(int j=0 ; j<3 ; j++)
  {
    char nameSSID[16], namePASS[16];

    sprintf(nameSSID, "wifissid%d", j+1);
    sprintf(namePASS, "wifipass%d", j+1);

    if(request->hasParam(nameSSID, true) && request->hasParam(namePASS, true))
    {
      String ssid = request->getParam(nameSSID, true)->value();
      String pass = request->getParam(namePASS, true)->value();
      prefs.putString(nameSSID, ssid);
      prefs.putString(namePASS, pass);
      haveSSID |= ssid != "" && pass != "";
    }
  }

  // Save hidden SSID scanning preference
  bool wifiScanHidden = request->hasParam("wifiscanhidden", true);
  netSetScanHidden(wifiScanHidden);
  prefs.putBool("wifiscanhidden", wifiScanHidden);

  prefs.end();

  if(wifiMode != wifiModeIdx)
  {
    // Finish the response before switching off or reconfiguring its network.
    AsyncWebServerResponse *response = request->beginResponse(200, "text/plain",
      "Settings saved. Wi-Fi mode is changing. Reconnect to the receiver if needed. "
      "Off and Sync Only do not provide a web interface.");
    response->addHeader("Connection", "close");
    request->onDisconnect([wifiMode]() { pendingWiFiMode.store(wifiMode); });
    request->send(response);
    return;
  }

  request->redirect("/wifi");

  // If we are currently in AP mode, and infrastructure mode requested,
  // and there is at least one SSID / PASS pair, request network connection
  if(haveSSID && (wifiModeIdx>NET_AP_ONLY) && (WiFi.status()!=WL_CONNECTED))
    netRequestConnect();
}

static bool webParseUTCDateTime(const String &text, uint32_t *epoch)
{
  int year, month, day, hour, minute, second;
  return(epoch && text.length() == 19 &&
         sscanf(text.c_str(), "%4d-%2d-%2d %2d:%2d:%2d",
                &year, &month, &day, &hour, &minute, &second) == 6 &&
         clockUTCDateTimeToEpoch(year, month, day, hour, minute, second, epoch));
}

static String webPage(const char *body, const char *title, std::initializer_list<PageValue> values,
                      std::initializer_list<PageFragment> fragments)
{
  String page;
  pageReserve(page, sizeof(pageStart) + strlen(title) + strlen(body) + sizeof(pageEnd) + 64);
  pageAppend(page, pageStart, {{"title", title}});
  pageAppend(page, body, values, fragments);
  pageReserve(page, sizeof(pageEnd) + 64);
  // Snapshot after allocating the page, before the HTTP response copies it.
  multi_heap_info_t heap, psram;
  heap_caps_get_info(&heap, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  heap_caps_get_info(&psram, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  pageAppend(page, pageEnd, {
    {"heap_used", String(heap.total_allocated_bytes / 1024.0, 1)},
    {"heap_free", String(heap.total_free_bytes / 1024.0, 1)},
    {"psram_used", String(psram.total_allocated_bytes / 1024.0, 1)},
    {"psram_free", String(psram.total_free_bytes / 1024.0, 1)}
  });
  return page;
}

#ifdef ATS_ADC1_MOD
static const String webRecordingPage(bool started) {
  const auto recording = digital::lastRecording();
  const char *status = started ? "Recording requested. Check for the recording after the selected duration." :
      !recording ? "No recording is ready." : recording->interrupted ? "Partial recording ready." : "Recording ready.";
  return webPage(pageRecording, "Audio recording", {
    {"max_seconds", String(digital::MaxRecordingSeconds)}, {"status", status}
  }, {
    {"navigation", [](String &out) { webNavigation(out, "/recording"); }},
    {"downloads", [&recording](String &out) {
      if(recording) out += R"HTML(<P CLASS="CENTER"><A HREF="/recording.wav">Download WAV</A> |
        <A HREF="/recording.json">Download JSON</A></P>)HTML";
      else out += R"HTML(<P CLASS="CENTER"><A HREF="/recording">Check for a recording</A></P>)HTML";
    }}
  });
}
#endif

static float webBatteryVoltage()
{
  float factor;
  {
    std::lock_guard<std::mutex> lock(configSettings.mutex);
    factor = configSettings.pendingBatteryFactor ? configSettings.pendingBatteryFactor : batteryFactor;
  }
  return batteryMonitor(factor);
}

static const String webRadioPage()
{
  String ip = "";
  String ssid = "";
  String receiverTime = "Not synchronized";
  int offsetMinutes = getCurrentUTCOffset() * 15;
  int offsetMagnitude = abs(offsetMinutes);
  char utcOffset[10];
  snprintf(utcOffset, sizeof(utcOffset), "UTC%c%02d:%02d",
           offsetMinutes < 0? '-' : '+', offsetMagnitude / 60, offsetMagnitude % 60);
  String freq = currentMode == FM?
    String(currentFrequency / 1000000.0) + "MHz "
  : String(currentFrequency / 1000.0) + "kHz ";

  if(clockAvailable())
  {
    time_t localTime = time(NULL) + offsetMinutes * 60;
    struct tm fields;
    gmtime_r(&localTime, &fields);
    char text[20];

    strftime(text, sizeof(text),
             clockGetDate(NULL, NULL, NULL, NULL)? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S",
             &fields);

    receiverTime = text;
  }

  receiverTime += " (" + String(utcOffset) + ")";

  if(WiFi.status()==WL_CONNECTED)
  {
    ip = WiFi.localIP().toString();
    ssid = WiFi.SSID();
  }
  else
  {
    ip = WiFi.softAPIP().toString();
    ssid = receiverName;
  }

  return webPage(pageStatus, pageStatusTitle, {
    {"title", pageStatusTitle},
    {"ip", ip}, {"ssid", ssid},
    {"mac", String(getMACAddress())}, {"version", String(getVersion(true))},
    {"time", receiverTime}, {"band", getCurrentBand()->bandName},
    {"frequency", freq}, {"mode", bandModeDesc[currentMode]},
    {"rssi", String(rssi)}, {"snr", String(snr)}, {"battery", String(webBatteryVoltage())}
  }, {
    {"navigation", [](String &out) { webNavigation(out, "/"); }},
    {"recording", [](String &out) {
#ifdef ATS_ADC1_MOD
      if(usesAdc1Audio()) out += R"HTML(<P CLASS="CENTER"><A HREF="/recording">Audio recording</A></P>)HTML";
#endif
    }}
  });
}

static void webSetMemories(AsyncWebServerRequest *request)
{
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return request->send(409, "text/plain", "Local FM is active.");
#endif

  // Validate a complete replacement before modifying any live slots.
  Memory *pending = static_cast<Memory *>(ps_calloc(getTotalMemories(), sizeof(Memory)));
  if(!pending) return request->send(503, "text/plain", "Not enough memory to save the slots.");
  const char *error = nullptr;
  int slot = 0;
  for(; slot<getTotalMemories() ; slot++)
  {
    String suffix(slot);
    const auto *name = request->getParam("name" + suffix, true);
    const auto *band = request->getParam("band" + suffix, true);
    const auto *freq = request->getParam("freq" + suffix, true);
    const auto *mode = request->getParam("mode" + suffix, true);
    if(!name || !band || !freq || !mode)
    {
      error = "Missing slot fields.";
      break;
    }

    Memory &mem = pending[slot];
    const String &label = name->value();
    if(label.length() >= sizeof(mem.name)) error = "Names must be at most 9 characters.";
    for(size_t i=0 ; !error && i<label.length() ; i++)
      if((uint8_t)label[i]<0x20 || (uint8_t)label[i]>0x7e)
        error = "Names must contain printable ASCII characters.";
    if(error) break;
    memcpy(mem.name, label.c_str(), label.length());

    const String &number = freq->value();
    if(!number.length() || number.length()>10) error = "Invalid frequency in Hz.";
    uint64_t hz = 0;
    for(size_t i=0 ; !error && i<number.length() ; i++)
    {
      if(number[i]<'0' || number[i]>'9') error = "Invalid frequency in Hz.";
      else hz = hz * 10 + number[i] - '0';
    }
    if(hz>UINT32_MAX) error = "Frequency is out of range.";
    if(error) break;
    mem.freq = hz;

    mem.mode = AM;
    if(mode->value().length() || mem.freq)
    {
      mem.mode = 0xff;
      for(int i=0 ; i<getTotalModes() ; i++)
        if(mode->value() == bandModeDesc[i]) mem.mode = i;
      if(mem.mode == 0xff)
      {
        error = "Unknown mode.";
        break;
      }
    }

    mem.band = 0xff;
    for(int i=0 ; i<getTotalBands() ; i++)
    {
      if(band->value() != bands[i].bandName) continue;
      // Resolve duplicate band names using the frequency and mode.
      if(mem.freq && !isMemoryInBand(&bands[i], &mem)) continue;
      mem.band = i;
      break;
    }
    if(mem.band == 0xff)
    {
      if(!mem.freq && !band->value().length()) mem.band = 0;
      else
      {
        error = "Frequency or mode does not match the band.";
        break;
      }
    }
  }

  if(error)
  {
    free(pending);
    return request->send(400, "text/html", webPage(pageMemoryError, pageMemoryTitle, {
      {"title", pageMemoryTitle},
      {"slot", String(slot + 1)}, {"error", error}
    }));
  }

  setMemories(pending);
  free(pending);
  prefsRequestSave(SAVE_MEMORIES, true);
  request->redirect("/memory");
}

static const String webMemoryPage()
{
  return webPage(pageMemory, pageMemoryTitle, {
    {"title", pageMemoryTitle}, {"toolbar", pageMemoryToolbar}
  }, {
    {"navigation", [](String &out) { webNavigation(out, "/memory"); }},
    {"rows", [](String &out) {
      for(int j=0 ; j<MEMORY_COUNT ; j++)
      {
        const Memory mem = getMemory(j);
        const char *band = mem.freq && mem.band<getTotalBands()? bands[mem.band].bandName : "";
        char slot[4];
        snprintf(slot, sizeof(slot), "%02d", j+1);
        pageAppend(out, pageMemoryRow, {
          {"index", String(j)}, {"slot", slot}, {"name", mem.name}, {"frequency", String(mem.freq)},
          {"up_disabled", j==0? "DISABLED" : ""},
          {"down_disabled", j==getTotalMemories()-1? "DISABLED" : ""}
        }, {
          {"bands", [&](String &out) {
            for(int i=0 ; i<getTotalBands() ; i++)
            {
              bool duplicate = false;
              for(int k=0 ; k<i ; k++)
                if(!strcmp(bands[k].bandName, bands[i].bandName)) duplicate = true;
              if(duplicate) continue;
              pageAppend(out, pageMemoryOption, {
                {"value", bands[i].bandName}, {"selected", !strcmp(band, bands[i].bandName)? "SELECTED" : ""}
              });
            }
          }},
          {"modes", [&](String &out) {
            for(int i=0 ; i<getTotalModes() ; i++)
              pageAppend(out, pageMemoryOption, {
                {"value", bandModeDesc[i]}, {"selected", mem.freq && mem.mode==i? "SELECTED" : ""}
              });
          }}
        });
      }
    }}
  });
}

static void webConfigOptions(String &out, const char *const *labels, int count, int selected)
{
  for(int index = 0; index < count; index++)
  {
    pageAppend(out, pageConfigThemeOption, {
      {"value", String(index)}, {"selected", index==selected? "SELECTED" : ""}, {"label", labels[index]}
    });
  }
}

const String webConfigPage()
{
  int layout, region, stereo, brightness, sleepTimer, sleepMode, offTimer;
  int usbMode, tcpMode, bleMode, rds, wifiPowerDbm, blePowerDbm;
  int utcOffset, themeIndex;
  bool clamp, classD, reverseScroll, halfStep, acceleration, zoom, autoCapacitor;
  {
    // A redirect may arrive before the main task has applied the saved values.
    std::lock_guard<std::mutex> lock(configSettings.mutex);
    utcOffset = configSettings.pending ? configSettings.utcOffset : utcOffsetIdx;
    themeIndex = configSettings.pending ? configSettings.themeIndex : themeIdx;
    reverseScroll = configSettings.pending ? configSettings.reverseScroll : scrollDirection < 0;
    zoom = configSettings.pending ? configSettings.zoom : zoomMenu;
    halfStep = configSettings.pending ? configSettings.halfStep : encoderHalfStep;
    acceleration = configSettings.pending ? configSettings.acceleration : encoderAcceleration;
    rds = configSettings.pending ? configSettings.rds : rdsModeIdx;
    layout = configSettings.pending ? configSettings.layout : uiLayoutIdx;
    region = configSettings.pending ? configSettings.region : FmRegionIdx;
    stereo = configSettings.pending ? configSettings.stereo : fmStereoIdx;
    brightness = configSettings.pending ? configSettings.brightness : currentBrt;
    sleepTimer = configSettings.pending ? configSettings.sleepTimer : currentSleep;
    sleepMode = configSettings.pending ? configSettings.sleepMode : sleepModeIdx;
    offTimer = configSettings.pending ? configSettings.offTimer : offTimerMinutes;
    usbMode = configSettings.pending ? configSettings.usbMode : usbModeIdx;
    tcpMode = configSettings.pending ? configSettings.tcpMode : tcpModeIdx;
    bleMode = configSettings.pending ? configSettings.bleMode : bleModeIdx;
    if(bleMode == BLE_UNPAIR_ALL) bleMode = BLE_OFF;
    wifiPowerDbm = configSettings.pending ? configSettings.wifiPowerDbm : ::wifiPowerDbm.load();
    blePowerDbm = configSettings.pending ? configSettings.blePowerDbm : ::blePowerDbm;
    classD = configSettings.pendingAmpClass >= 0 ? configSettings.pendingAmpClass == 1 : ampClassD.load();
    clamp = configSettings.pending ? configSettings.clamp : audioClamp;
    autoCapacitor = configSettings.pending ? configSettings.autoCapacitor : autoAntennaCapacitor;
  }
  String splashResolution = String(spr.width()) + "x" + String(spr.height());

  String savedName = prefsReceiverName();
  String nextName = savedName.isEmpty()? String(RECEIVER_NAME) : savedName;
  String nameNotice;
  if(nextName != receiverName)
  {
    nameNotice = "After restart, open " + receiverHostname(nextName) + ".local.";
    if(wifiModeIdx == NET_AP_ONLY || wifiModeIdx == NET_AP_CONNECT)
      nameNotice += " Wi-Fi access point: " + nextName + ".";
  }

  return webPage(pageConfig, pageConfigTitle, {
    {"title", pageConfigTitle}, {"receiver_name", savedName}, {"name_notice", nameNotice},
    {"default_name", RECEIVER_NAME}, {"name_max", String(RECEIVER_NAME_MAX)},
    {"battery_voltage", String(webBatteryVoltage(), 2)},
    {"brightness", String(brightness)}, {"sleep_timer", String(sleepTimer)},
    {"off_timer", String(offTimer)}, {"audio_clamp", clamp? "CHECKED" : ""},
    {"amp_disabled", ampClassFixedD? "DISABLED" : ""},
    {"amp_d", classD? "SELECTED" : ""},
    {"auto_ant_cap", autoCapacitor? "CHECKED" : ""},
    {"scroll", reverseScroll? "CHECKED" : ""},
    {"encoder_acceleration", acceleration? "CHECKED" : ""},
    {"half_step", halfStep? "CHECKED" : ""}, {"zoom", zoom? "CHECKED" : ""},
    {"resolution", splashResolution}
  }, {
    {"navigation", [](String &out) { webNavigation(out, "/config"); }},
    {"usb_options", [&](String &out) { webConfigOptions(out, usbModeDesc, getTotalUSBModes(), usbMode); }},
    {"tcp_options", [&](String &out) { webConfigOptions(out, tcpModeDesc, getTotalTCPModes(), tcpMode); }},
    {"wifi_power_options", [&](String &out) {
      for(size_t i = 0; i < wifiPowerCount; i++)
      {
        int8_t powerDbm = wifiPowerOptions[i];
        pageAppend(out, pageConfigThemeOption, {
          {"value", String(powerDbm)}, {"selected", wifiPowerDbm==powerDbm? "SELECTED" : ""},
          {"label", String(powerDbm) + " dBm"}
        });
      }
    }},
    {"ble_power_options", [&](String &out) {
      for(size_t i = 0; i < blePowerCount; i++)
      {
        int8_t powerDbm = blePowerOptions[i].dbm;
        pageAppend(out, pageConfigThemeOption, {
          {"value", String(powerDbm)}, {"selected", blePowerDbm==powerDbm? "SELECTED" : ""},
          {"label", String(powerDbm) + " dBm"}
        });
      }
    }},
    {"ble_options", [&](String &out) { webConfigOptions(out, bleModeDesc, getTotalBluetoothModes(), bleMode); }},
    {"layout_options", [&](String &out) { webConfigOptions(out, uiLayoutDesc, getTotalUILayouts(), layout); }},
    {"rds_options", [&](String &out) {
      for(int i=0 ; i<getTotalRDSModes(); i++)
        pageAppend(out, pageConfigThemeOption, {
          {"value", String(i)}, {"selected", rds==i? "SELECTED" : ""}, {"label", rdsMode[i].desc}
        });
    }},
    {"region_options", [&](String &out) {
      for(int i=0 ; i<getTotalFMRegions(); i++)
        pageAppend(out, pageConfigThemeOption, {
          {"value", String(i)}, {"selected", region==i? "SELECTED" : ""}, {"label", fmRegions[i].desc}
        });
    }},
    {"stereo_options", [&](String &out) { webConfigOptions(out, fmStereoDesc, getTotalFMStereoModes(), stereo); }},
    {"sleep_options", [&](String &out) { webConfigOptions(out, sleepModeDesc, getTotalSleepModes(), sleepMode); }},
    {"utc_options", [&](String &out) {
      for(int i=0 ; i<getTotalUTCOffsets(); i++)
        pageAppend(out, pageConfigUtcOption, {
          {"value", String(i)}, {"minutes", String(utcOffsets[i].offset * 15)},
          {"selected", utcOffset==i? "SELECTED" : ""}, {"label", utcOffsets[i].desc}
        });
    }},
    {"theme_options", [&](String &out) {
      for(int i=0 ; i<getTotalThemes(); i++)
        pageAppend(out, pageConfigThemeOption, {
          {"value", String(i)}, {"selected", themeIndex==i? "SELECTED" : ""}, {"label", theme[i].name}
        });
    }},
    {"splash", [](String &out) {
      if(LittleFS.exists(SPLASH_PATH)) pageAppend(out, pageSplash, {{"version", String(millis())}});
      else out += "Not installed";
    }}
  });
}

static const String webWiFiPage()
{
  prefs.begin("network", true, STORAGE_PARTITION);
  String ssid1 = prefs.getString("wifissid1", "");
  String pass1 = prefs.getString("wifipass1", "");
  String ssid2 = prefs.getString("wifissid2", "");
  String pass2 = prefs.getString("wifipass2", "");
  String ssid3 = prefs.getString("wifissid3", "");
  String pass3 = prefs.getString("wifipass3", "");
  bool scanHidden = prefs.getBool("wifiscanhidden", false);
  prefs.end();

  return webPage(pageWiFi, pageWiFiTitle, {
    {"title", pageWiFiTitle},
    {"username", loginUsername}, {"password", loginPassword},
    {"ssid1", ssid1}, {"pass1", pass1}, {"ssid2", ssid2}, {"pass2", pass2},
    {"ssid3", ssid3}, {"pass3", pass3}, {"scan_hidden", scanHidden? "CHECKED" : ""}
  }, {
    {"navigation", [](String &out) { webNavigation(out, "/wifi"); }},
    {"wifi_options", [](String &out) {
      webConfigOptions(out, wifiModeDesc, getTotalWiFiModes(), wifiModeIdx);
    }}
  });
}

static PatchUpload *webPatchBegin(AsyncWebServerRequest *request)
{
  if(request->_tempObject) return static_cast<PatchUpload *>(request->_tempObject);
  PatchUpload *state = new(std::nothrow) PatchUpload();
  if(!state) return nullptr;
  request->_tempObject = state;
  request->onDisconnect([request, state]() {
    // Destroy the C++ upload context before the server frees _tempObject.
    request->_tempObject = nullptr;
    delete state;
  });
  if(!request->hasParam("slot", true) || !request->hasParam("action", true))
  {
    state->error = "Missing patch slot or action.";
    return state;
  }
  String slot = request->getParam("slot", true)->value();
  String action = request->getParam("action", true)->value();
  if(slot.length() != 1 || slot[0] < '0' || slot[0] > '3' ||
     action != "upload")
  {
    state->error = "Invalid patch slot or action.";
    return state;
  }
  uint8_t mode = PATCH_MODE_COUNT;
  if(request->hasParam("mode", true))
    for(uint8_t i = 0; i < PATCH_MODE_COUNT; i++)
      if(request->getParam("mode", true)->value() == patchModeNames[i]) mode = i;
  state->begin(slot[0] - '0', static_cast<PatchMode>(mode));
  return state;
}

static void webUploadPatch(AsyncWebServerRequest *request, const String &filename,
                           size_t index, uint8_t *data, size_t len, bool final)
{
  if(!webIsAuthenticated(request) || request->getResponse()) return;
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return request->send(409, "text/plain", "Local FM is active.");
#endif
  if(filename.isEmpty() && index == 0 && len == 0 && final) return;
  PatchUpload *state = webPatchBegin(request);
  if(!state) return request->send(503, "text/plain", "Not enough memory to process the patch set.");
  if(state->error) return;
  if(index == 0)
  {
    String extension = filename;
    extension.toLowerCase();
    if(!extension.endsWith(".bin"))
    {
      state->error = "Upload exactly one .bin patch file.";
      return;
    }
  }

  state->write(index, data, len, final);
}

static void webPatchesComplete(AsyncWebServerRequest *request)
{
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return request->send(409, "text/plain", "Local FM is active.");
#endif
  if(request->getResponse()) return;
  if(request->hasParam("delete", true))
  {
    PatchUpload *state = static_cast<PatchUpload *>(request->_tempObject);
    if(state)
    {
      // Discard any uploaded file and release its reservation before deletion.
      state->error = "Upload discarded.";
      state->finish();
    }
    const char *error = nullptr;
    String slot = request->hasParam("slot", true)? request->getParam("slot", true)->value() : "";
    if(slot.length() != 1 || slot[0] < '1' || slot[0] > '3') error = "Invalid patch slot.";
    else patchesDelete(slot[0] - '0', error);
    if(error) return request->send(400, "text/plain", error);
    return request->redirect("/patches");
  }
  if(!request->_tempObject)
  {
    if(!request->hasParam("slot", true) || !request->hasParam("action", true))
      return request->send(400, "text/plain", "Missing patch slot or action.");
    String slot = request->getParam("slot", true)->value();
    String action = request->getParam("action", true)->value();
    const char *error = nullptr;
    if(slot.length() != 1 || slot[0] < '0' || slot[0] > '3') error = "Invalid patch slot.";
    else if(action == "select") patchesRequestSelection(slot[0] - '0', error);
    else error = "Upload one complete .bin patch.";
    if(error) return request->send(400, "text/plain", error);
    return request->redirect("/patches");
  }
  PatchUpload *state = static_cast<PatchUpload *>(request->_tempObject);
  state->finish();
  if(state->error)
    return request->send(400, "text/plain", state->error);
  request->redirect("/patches");
}

static void webPatchesPage(AsyncWebServerRequest *request)
{
  if(!webIsAuthenticated(request)) return request->requestAuthentication();
  bool busy;
  uint8_t selected;
  patchesSnapshot(selected, busy);
  const String page = webPage(pagePatches, pagePatchesTitle, {
    {"title", pagePatchesTitle}, {"busy", busy? pagePatchesBusy : ""},
    {"disabled", busy? "DISABLED" : ""}
  }, {
    {"navigation", [](String &out) { webNavigation(out, "/patches"); }},
    {"options", [&](String &out) {
      for(uint8_t slot = 0; slot <= PATCH_SET_COUNT; slot++)
      {
        if(slot && !patchesModes(slot)) continue;
        pageAppend(out, pagePatchOption, {
          {"value", String(slot)}, {"selected", slot == selected? "SELECTED" : ""}, {"label", patchSetNames[slot]}
        });
      }
    }},
    {"sets", [&](String &out) {
      for(uint8_t slot = 1; slot <= PATCH_SET_COUNT; slot++)
      {
        const char *disabled = busy || selected == slot? "DISABLED" : "";
        uint8_t modes = patchesModes(slot);
        String installed;
        for(uint8_t mode = 0; mode < PATCH_MODE_COUNT; mode++)
        {
          if(mode) installed += " · ";
          installed += patchModeNames[mode];
          installed += (modes & (1U << mode))? ": uploaded" : ": Default";
        }
        pageAppend(out, pagePatchSet, {
          {"slot", String(slot)}, {"name", patchSetNames[slot]}, {"installed", installed}, {"disabled", disabled}
        }, {
          {"options", [](String &out) {
            for(uint8_t mode = 0; mode < PATCH_MODE_COUNT; mode++)
              pageAppend(out, pagePatchOption, {
                {"value", patchModeNames[mode]}, {"selected", ""}, {"label", patchModeNames[mode]}
              });
          }},
          {"delete", [&](String &out) {
            if(modes) pageAppend(out, pagePatchDelete, {{"slot", String(slot)}, {"disabled", disabled}});
          }}
        });
      }
    }}
  });
  AsyncWebServerResponse *response = request->beginResponse(200, "text/html", page);
  response->addHeader("Cache-Control", "no-store");
  if(busy) response->addHeader("Refresh", "2; url=/patches");
  request->send(response);
}
