#include "Web.h"
#include "Common.h"
#include "DxStations.h"
#include "DxLog.h"
#include "DxConditions.h"
#include "Digital.h"
#include "InternetRadio.h"
#ifdef ATS_ADC1_MOD
#include "DigitalEngine.h"
#include <AtsOpenDsp.h>
#include <algorithm>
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
  switch(digital::startRecording(seconds, currentFrequency, currentMode)) {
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

static void webDx()
{
  static const char *page = R"HTML(
<H1>DX</H1>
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
<P>FM: {{fm}}. AM/SW: {{sw}}.</P>
<P>Upload a converted ATDX file. A successful upload is checked on the receiver before replacing the existing file. Reload this page for the result.</P>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/fm">
<LABEL>FM <INPUT TYPE="file" NAME="database" ACCEPT=".atdx" REQUIRED></LABEL>
<BUTTON>Upload FM</BUTTON> <A HREF="/dx/fm">Download FM</A>
</FORM>
<FORM METHOD="POST" ENCTYPE="multipart/form-data" ACTION="/dx/sw">
<LABEL>AM/SW <INPUT TYPE="file" NAME="database" ACCEPT=".atdx" REQUIRED></LABEL>
<BUTTON>Upload AM/SW</BUTTON> <A HREF="/dx/sw">Download AM/SW</A>
</FORM>
<H2>RX DX log</H2>
<P><A HREF="/dx/log.csv">Download CSV</A>. FT8 automatic logging: {{autolog}}.</P>
<FORM METHOD="POST" ACTION="/dx/log">
<BUTTON NAME="action" VALUE="enable">Enable FT8 auto log</BUTTON>
<BUTTON NAME="action" VALUE="disable">Disable FT8 auto log</BUTTON>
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
)HTML";
  server.on("/dx", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto position = dx::home();
    const auto hfMinutes = dx::hfAutoMinutes();
    request->send(200, "text/html", webPage(page, "DX", {
      {"lat", position.valid() ? String(position.latitude / 1e6, 6) : String()},
      {"lon", position.valid() ? String(position.longitude / 1e6, 6) : String()},
      {"fm", dx::databaseStatus(dx::Kind::Fm)}, {"sw", dx::databaseStatus(dx::Kind::Shortwave)},
      {"autolog", dx::autoLog() ? "on" : "off"}, {"hfauto", hfMinutes ? "on" : "off"},
      {"hfminutes", String(hfMinutes ? hfMinutes : 60)}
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

  server.on("/dx/hf-auto", HTTP_POST, [](AsyncWebServerRequest *request) {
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
    if(!dx::setHfAuto(minutes)) return request->send(503, "text/plain", "Settings unavailable");
    request->redirect("/dx");
  });
  server.on("/dx/log.csv", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    if(!diskAvailable() || !LittleFS.exists(dx::logPath)) return request->send(404);
    request->send(LittleFS, dx::logPath, "text/csv", true);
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

  for(auto kind : {dx::Kind::Fm, dx::Kind::Shortwave})
  {
    const char *route = kind == dx::Kind::Fm ? "/dx/fm" : "/dx/sw";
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
        static std::atomic<bool> receiving{false};
        if(request->_tempObject || !filename.endsWith(".atdx")) return request->send(400);
        if(receiving.exchange(true)) return request->send(409, "text/plain", "Database upload busy");
        if(LittleFS.exists(dx::pendingPath(kind)))
        {
          receiving = false;
          return request->send(409, "text/plain", "Database verification still pending");
        }
#ifdef ATS_LOCAL_FM_LAB
        if(!internetRadio::takeLabFlash(false))
        {
          receiving = false;
          return request->send(409, "text/plain", "Local FM active");
        }
#endif
        request->onDisconnect([request, kind]() {
          request->_tempFile.close();
          LittleFS.remove(dx::uploadPath(kind));
#ifdef ATS_LOCAL_FM_LAB
          internetRadio::releaseLabFlash(false);
#endif
          receiving = false;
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
  server.on("/internet-radio", HTTP_GET, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    static const char title[] = "Internet radio / Internetové rádio";
    static const char body[] PROGMEM = R"HTML(
{{{navigation}}}
<H1>{{title}}</H1>
<FORM METHOD="POST" ACTION="/internet-radio" CLASS="CENTER">
  <LABEL>Station / Stanice <SELECT NAME="slot"><OPTION>1</OPTION><OPTION>2</OPTION><OPTION>3</OPTION></SELECT></LABEL>
  <LABEL>MP3 stream URL <INPUT NAME="url" TYPE="url" MAXLENGTH="512" REQUIRED></LABEL>
  <BUTTON>Save URL / Uložit URL</BUTTON>
</FORM>
<P CLASS="CENTER">Start the PCM test on the receiver. Test PCM spusťte na přijímači.</P>
<H2>PCM test / Test PCM</H2>
<P>{{status_en}} / {{status_cs}}</P>
<DL>
  <DT>Decoded time / Délka dekódovaného audia</DT><DD>{{seconds}} s</DD>
  <DT>Bitrate / Datový tok</DT><DD>{{bitrate}}</DD>
  <DT>Peak PCM buffer / Nejvyšší zaplnění PCM fronty</DT><DD>{{buffer}} ms</DD>
  <DT>Reconnect attempts / Pokusy o obnovení spojení</DT><DD>{{reconnects}}</DD>
  <DT>Station name / Název stanice</DT><DD>{{station}}</DD>
  <DT>Stream title / Název pořadu či skladby</DT><DD>{{stream_title}}</DD>
</DL>
<P><A HREF="/internet-radio">Refresh status / Obnovit stav</A></P>
)HTML";
    char station[97], streamTitle[129];
    internetRadio::copyStationName(station, sizeof(station));
    internetRadio::copyStreamTitle(streamTitle, sizeof(streamTitle));
    const auto bitrate = internetRadio::bitrate();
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
        {"station", *station ? station : "—"},
        {"stream_title", *streamTitle ? streamTitle : "—"}
      }, {
        {"navigation", [](String &out) { webNavigation(out, "/internet-radio"); }}
      }));
    if(!response) return request->send(503, "text/plain", "Unable to load radio status.");
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  });
  server.on("/internet-radio", HTTP_POST, [](AsyncWebServerRequest *request) {
    if(!webIsAuthenticated(request)) return request->requestAuthentication();
    const auto* param = request->getParam("url", true);
    const auto* slot = request->getParam("slot", true);
    if(!param || !slot || slot->value().length() != 1)
      return request->send(400, "text/plain", "Invalid HTTP(S) URL.");
    const auto result = internetRadio::setUrl(slot->value()[0] - '1', {param->value().c_str(), param->value().length()});
    switch(result)
    {
      case internetRadio::Save::Busy: return request->send(409, "text/plain", "Stop the PCM test first.");
      case internetRadio::Save::Invalid: return request->send(400, "text/plain", "Invalid URL or station.");
      case internetRadio::Save::StorageError: return request->send(503, "text/plain", "Unable to save the URL.");
      case internetRadio::Save::Ok: return request->redirect("/internet-radio");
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
    char json[1500];
    snprintf(json, sizeof(json),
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
             "\"wspr_pcm_seconds\":%u,\"wspr_searching\":%s,\"wspr_expired_starts\":%lu,\"wspr_work_max_us\":%lu,"
             "\"packet_frames\":%lu,\"packet_bad_fcs_candidates\":%lu,\"packet_malformed_candidates\":%lu}\n",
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
             data->wsprSeconds, data->wsprSearching ? "true" : "false",
             (unsigned long)data->wsprExpiredStarts, (unsigned long)data->wsprWorkMaxUs,
             (unsigned long)data->packetFrames, (unsigned long)data->packetBadFcs, (unsigned long)data->packetMalformed);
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
