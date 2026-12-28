#include <driver/rtc_io.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include "Storage.h"
#include "BleMode.h"
#include "Common.h"
#include "Themes.h"
#include "Button.h"
#include "Utils.h"
#include "Menu.h"
#include "Draw.h"
#include "Digital.h"
#include "InternetRadio.h"

#include <sys/time.h>
#include <time.h>

extern ButtonTracker pb1;

// Current sleep status, returned by sleepOn()
static bool sleep_on = false;
#ifdef ATS_LOCAL_FM_LAB
static bool pendingSleep, pendingShutdown;

void receiverPowerTick()
{
  if(internetRadio::ownsRadio()) return;
  if(pendingShutdown) {
    pendingShutdown = false;
    receiverShutdown();
  }
  if(pendingSleep) {
    pendingSleep = false;
    sleepOn(true);
  }
}
#endif

// esp_timer includes time spent in light sleep and is independent of the clock.
uint16_t offTimerMinutes = 0;
static int64_t offTimerDeadline = 0;

static int64_t offTimerRemainingUs()
{
  int64_t remaining = offTimerDeadline - esp_timer_get_time();
  return offTimerDeadline && remaining > 0 ? remaining : 0;
}

void offTimerRestart()
{
  offTimerDeadline = offTimerMinutes ? esp_timer_get_time() + (int64_t)offTimerMinutes * 60000000 : 0;
}

uint16_t offTimerRemainingMinutes()
{
  return (offTimerRemainingUs() + 59999999) / 60000000;
}

static void holdOutput(int pin, int level)
{
  if(pin < 0) return;
  pinMode(pin, OUTPUT);
  digitalWrite(pin, level);
  gpio_hold_en((gpio_num_t)pin);
}

void receiverShutdown()
{
#ifdef ATS_LOCAL_FM_LAB
  if(!internetRadio::stopForPower()) { pendingShutdown = true; return; }
#endif
#ifdef ATS_UNIVERSAL
  internetRadio::stop();
#endif
  muteOn(MUTE_FORCE, true, true);
#ifdef ATS_ADC1_MOD
  digitalStop();
#endif
  netStop();
  bleStop();
  prefsSave();
  rx.powerDown();
  ledcWrite(PIN_LCD_BL, 0);
  tft.sleep();
  delay(120);

  // Keep the receiver supply, amplifier, and backlight off in deep sleep.
  ledcDetach(PIN_LCD_BL);
  holdOutput(PIN_LCD_BL, LOW);
  holdOutput(PIN_AMP_EN, !AMP_ENABLE_LEVEL);
  holdOutput(PIN_POWER_ON, LOW);
  gpio_deep_sleep_hold_en();

  // Discard both the encoder wake and any pending light-sleep timer wake.
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  rtc_gpio_pullup_dis((gpio_num_t)ENCODER_PUSH_BUTTON);
  rtc_gpio_pulldown_dis((gpio_num_t)ENCODER_PUSH_BUTTON);
  rtc_gpio_deinit((gpio_num_t)ENCODER_PUSH_BUTTON);
  pinMode(ENCODER_PUSH_BUTTON, INPUT);
  pinMode(ENCODER_PIN_A, INPUT);
  pinMode(ENCODER_PIN_B, INPUT);
  esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_OFF);
  esp_deep_sleep_start();
}

void offTimerTick()
{
  if(offTimerDeadline && !offTimerRemainingUs()) receiverShutdown();
}

// Time
static bool clockHasBeenSet = false;

// Status is owned by the main task, including updates from network operations.
char statusLines[2][96];
static bool statusDirty = false;
static uint32_t statusStarted;
static uint32_t statusDuration;

void statusShow(const char *line1, const char *line2, uint32_t duration)
{
  strlcpy(statusLines[0], line1? line1 : "", sizeof(statusLines[0]));
  strlcpy(statusLines[1], line2? line2 : "", sizeof(statusLines[1]));
  statusStarted = millis();
  statusDuration = (statusLines[0][0] || statusLines[1][0])? duration : 0;
  statusDirty = true;
}

bool statusTick(uint32_t now)
{
  if(statusDuration && (uint32_t)(now - statusStarted) >= statusDuration)
  {
    statusLines[0][0] = statusLines[1][0] = '\0';
    statusDuration = 0;
    statusDirty = true;
  }

  bool changed = statusDirty;
  statusDirty = false;
  return(changed);
}

//
// Get firmware version and build time, as a string
//
const char *getVersion(bool shorter)
{
  static char versionString[35] = "\0";

  sprintf(versionString, "%s%sv%1.1d.%2.2d %s",
    shorter ? "" : RECEIVER_NAME,
    shorter ? "" : " ",
    VER_APP / 100,
    VER_APP % 100,
    __DATE__
  );

  return(versionString);
}

//
// HTTP User-Agent for downloads
//
String getUserAgent()
{
  return("ATS-Mini/" + String(getVersion(true)) + " (+" FIRMWARE_URL ")");
}

//
// Get MAC address
//
const char *getMACAddress()
{
  static char macString[20] = "\0";

  if(!macString[0])
  {
    uint64_t mac = ESP.getEfuseMac();
    sprintf(
      macString,
      "%02X:%02X:%02X:%02X:%02X:%02X",
      (uint8_t)mac,
      (uint8_t)(mac >> 8),
      (uint8_t)(mac >> 16),
      (uint8_t)(mac >> 24),
      (uint8_t)(mac >> 32),
      (uint8_t)(mac >> 40)
    );
  }
  return(macString);
}

std::atomic<bool> ampClassD{ampClassFixedD};

// Startup and hardware mute both hold the amp off for more than 100 us.
#ifdef ATS_LOCAL_FM_LAB
static std::atomic<bool> playbackAudioHeld{false};

void holdReceiverPlaybackAudio(bool hold)
{
  playbackAudioHeld = hold;
  if(hold) digitalWrite(PIN_AMP_EN, !AMP_ENABLE_LEVEL);
}
#endif

void enableAmp()
{
#ifdef ATS_LOCAL_FM_LAB
  if(playbackAudioHeld) return;
#endif
  if(digitalRead(PIN_AMP_EN) == AMP_ENABLE_LEVEL) return;
  if(!ampClassFixedD && ampClassD)
  {
    // NS4160 Class D needs two rising edges with short HIGH and LOW intervals.
    // See the NS4160 datasheet: https://esp32-si4732.github.io/ats-mini/hardware.html#datasheets
    noInterrupts();
    gpio_set_level((gpio_num_t)PIN_AMP_EN, HIGH);
    delayMicroseconds(5);
    gpio_set_level((gpio_num_t)PIN_AMP_EN, LOW);
    delayMicroseconds(5);
    gpio_set_level((gpio_num_t)PIN_AMP_EN, HIGH);
    interrupts();
  }
  else digitalWrite(PIN_AMP_EN, AMP_ENABLE_LEVEL);
}

bool setAmpClassD(bool classD)
{
  if(ampClassFixedD || ampClassD == classD) return false;
  ampClassD = classD;
  if(digitalRead(PIN_AMP_EN) == AMP_ENABLE_LEVEL)
  {
    digitalWrite(PIN_AMP_EN, !AMP_ENABLE_LEVEL);
    delayMicroseconds(200);
    enableAmp();
  }
  return true;
}

//
// Mute sound on (x=1) or off (x=0), or get current status (x=2)
// With a hardware clamp, leave the amplifier powered to avoid an enable thump.
//
#ifdef ATS_ADC1_MOD
namespace {
struct AudioPolicy {
  bool manual = false;
  bool squelch = false;
  bool forced = false;
  bool capture = false;
  bool reconfiguring = false;
  bool hard = false;
  int lastVolume = -1;
  uint32_t ampChangedAt = 0;
  bool ampSettling = false;
} audioPolicy;
}

void receiverAudioRefresh(bool reconfigured) {
  if(!usesAdc1Audio()) return;
  auto &audio = audioPolicy;
  const bool listenMute = audio.manual || audio.squelch || volume == 0;
  const bool rfMute = audio.forced || audio.reconfiguring
#ifdef ATS_LOCAL_FM_LAB
                      || playbackAudioHeld
#endif
    ;
  const bool hard = rfMute || (!audio.capture && (audio.manual || audio.squelch));
  const bool ampOff = rfMute || listenMute;
  if(ampOff || audio.hard != hard || reconfigured) digitalWrite(PIN_AMP_EN, !AMP_ENABLE_LEVEL);
  // Keep the ADC level stable when the volume knob only mutes the speaker.
  const int level = audio.capture && volume == 0 ? (audio.lastVolume > 0 ? audio.lastVolume : 20) : volume;
  if(reconfigured || audio.lastVolume != level) {
    if(audio.lastVolume >= 0 && audio.lastVolume != level) digitalDiscontinuity();
    rx.setVolume(level);
    audio.lastVolume = level;
  }
  if(reconfigured || audio.hard != hard) {
    if(AUDIO_MUTE >= 0) digitalWrite(AUDIO_MUTE, hard && audioClamp ? HIGH : LOW);
    rx.setAudioMute(hard);
    audio.hard = hard;
    audio.ampChangedAt = millis();
    audio.ampSettling = true;
  }
  if(audio.ampSettling && millis() - audio.ampChangedAt >= 50) audio.ampSettling = false;
  if(!ampOff && !audio.ampSettling) enableAmp();
}

void receiverCaptureAudio(bool enabled) {
  if(!usesAdc1Audio()) return;
  if(audioPolicy.capture == enabled) return;
  audioPolicy.capture = enabled;
  receiverAudioRefresh(true);
}

static bool muteModified(uint8_t mode, int x, bool muteAmp) {
  (void)muteAmp;
  auto &audio = audioPolicy;
  if(x == 0 || x == 1) {
    if(mode == MUTE_MAIN) audio.manual = x;
    else if(mode == MUTE_SQUELCH) audio.squelch = x;
    else if(mode == MUTE_FORCE) audio.forced = x;
    else if(mode == MUTE_TEMP && audio.reconfiguring != bool(x)) {
      audio.reconfiguring = x;
      digitalSetRfBusy(audio.reconfiguring);
    }
    receiverAudioRefresh(mode == MUTE_TEMP || mode == MUTE_FORCE);
  }
  if(mode == MUTE_MAIN) return audio.manual;
  if(mode == MUTE_SQUELCH) return audio.squelch;
  return audio.hard;
}
#endif
#if !defined(ATS_ADC1_MOD) || defined(ATS_UNIVERSAL)
static bool muteStock(uint8_t mode, int x, bool muteAmp)
{
  static bool manual = false;
  static bool squelch = false;
  static bool muted = false;

  if(x==0 || x==1)
  {
    if(mode == MUTE_MAIN) manual = x;
    if(mode == MUTE_SQUELCH) squelch = x;

    bool next = manual || squelch;
    if(mode == MUTE_FORCE) next = x;
    if(mode == MUTE_TEMP && x) next = true;
#ifdef ATS_LOCAL_FM_LAB
    next |= playbackAudioHeld;
#endif

    // Reconfiguration can reset chip mute. Always reapply it for temporary and forced mutes.
    if(next != muted || mode == MUTE_TEMP || mode == MUTE_FORCE)
    {
      muted = next;
      const bool hasClamp = AUDIO_MUTE >= 0 && audioClamp;
      const bool ampOff = muted && (muteAmp || !hasClamp);
      if(ampOff) digitalWrite(PIN_AMP_EN, !AMP_ENABLE_LEVEL);
      if(AUDIO_MUTE >= 0) digitalWrite(AUDIO_MUTE, muted && hasClamp ? HIGH : LOW);
      delay(50);
      rx.setAudioMute(muted);
      if(!ampOff) enableAmp();
    }
  }

  if(mode == MUTE_MAIN) return manual;
  if(mode == MUTE_SQUELCH) return squelch;
  return muted;
}
#endif

#ifdef ATS_LOCAL_FM_LAB
static bool requestedMute[MUTE_TEMP + 1];
bool muteRequested(uint8_t mode) { return requestedMute[mode]; }
#endif

bool muteOn(uint8_t mode, int x, bool muteAmp) {
#ifdef ATS_LOCAL_FM_LAB
  if(mode <= MUTE_TEMP && (x == 0 || x == 1)) requestedMute[mode] = x;
#endif
#ifdef ATS_UNIVERSAL
  return usesAdc1Audio() ? muteModified(mode, x, muteAmp) : muteStock(mode, x, muteAmp);
#elif defined(ATS_ADC1_MOD)
  return muteModified(mode, x, muteAmp);
#else
  return muteStock(mode, x, muteAmp);
#endif
}

//
// Turn sleep on (1) or off (0), or get current status (2)
//
bool sleepOn(int x)
{
#ifdef ATS_LOCAL_FM_LAB
  if(x == 1 && !internetRadio::stopForPower()) { pendingSleep = true; return sleep_on; }
#endif
#ifdef ATS_UNIVERSAL
  if(x == 1) internetRadio::stop();
#endif
  if((x==1) && !sleep_on)
  {
#ifdef ATS_ADC1_MOD
    digitalStop();
#endif
    sleep_on = true;
    ledcWrite(PIN_LCD_BL, 0);
    spr.fillSprite(TFT_BLACK);
    spr.pushSprite(0, 0);
    tft.sleep();
    delay(120); // Allow sleep entry before a possible immediate wake.

    // Wait till the button is released to prevent immediate wakeup
    while(pb1.update(digitalRead(ENCODER_PUSH_BUTTON) == LOW).isPressed)
      delay(100);

    if(sleepModeIdx == SLEEP_LIGHT)
    {
      // Disable WiFi
      netStop();

      // Unmute squelch
      if(!usesAdc1Audio() && muteOn(MUTE_SQUELCH) && !muteOn(MUTE_MAIN)) muteOn(MUTE_FORCE, false);

      while(true)
      {
        offTimerTick();
        bool timedWake = offTimerDeadline != 0;
        // Never miss expiry if the deadline passes between this and the tick.
        if(timedWake) esp_sleep_enable_timer_wakeup(max(offTimerRemainingUs(), (int64_t)1));
        esp_sleep_enable_ext0_wakeup((gpio_num_t)ENCODER_PUSH_BUTTON, LOW);
        rtc_gpio_pullup_en((gpio_num_t)ENCODER_PUSH_BUTTON);
        rtc_gpio_pulldown_dis((gpio_num_t)ENCODER_PUSH_BUTTON);
        esp_light_sleep_start();

        // A timer wake shuts down without restoring the display or networking.
        if(timedWake) esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
        offTimerTick();
        if(esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER) continue;
        if(currentSleep) break; // Short click is enough to exit from sleep if timeout is enabled

        // Wait for a long press, otherwise enter the sleep again
        pb1.reset(); // Reset the button state (its timers could be stale due to CPU sleep)

        bool wasLongPressed = false;
        while(true)
        {
          ButtonTracker::State pb1st = pb1.update(digitalRead(ENCODER_PUSH_BUTTON) == LOW, 0);
          wasLongPressed |= pb1st.isLongPressed;
          if(wasLongPressed || !pb1st.isPressed) break;
          delay(100);
        }

        if(wasLongPressed) break;
      }
      // Reenable the pin as well as the display
      rtc_gpio_pullup_dis((gpio_num_t)ENCODER_PUSH_BUTTON);
      rtc_gpio_pulldown_dis((gpio_num_t)ENCODER_PUSH_BUTTON);
      rtc_gpio_deinit((gpio_num_t)ENCODER_PUSH_BUTTON);
      pinMode(ENCODER_PUSH_BUTTON, INPUT_PULLUP);
      if(!usesAdc1Audio() && muteOn(MUTE_SQUELCH) && !muteOn(MUTE_MAIN)) muteOn(MUTE_FORCE, true);
      sleepOn(false);
      // Enable WiFi
      netInit(wifiModeIdx);
    }
  }
  else if((x==0) && sleep_on)
  {
    sleep_on = false;
    tft.wakeup();
    delay(120); // Let the panel stabilize before redrawing and enabling the backlight.
    drawScreen();
    ledcWrite(PIN_LCD_BL, currentBrt);
    // Wait till the button is released to prevent the main loop clicks
    pb1.reset(); // Reset the button state (its timers could be stale due to CPU sleep)
    while(pb1.update(digitalRead(ENCODER_PUSH_BUTTON) == LOW, 0).isPressed)
      delay(100);
  }

  return(sleep_on);
}

//
// Set and count time
//

bool clockAvailable()
{
  return(clockHasBeenSet);
}

const char *clockGet()
{
  static char text[6];
  if(switchThemeEditor()) return("00:00");
  if(!clockHasBeenSet) return(NULL);

  time_t now = time(NULL) + getCurrentUTCOffset() * 15 * 60;
  struct tm tm;
  gmtime_r(&now, &tm);
  sprintf(text, "%02d:%02d", tm.tm_hour, tm.tm_min);
  return(text);
}

bool clockGetHM(uint8_t *hours, uint8_t *minutes)
{
  if(!clockHasBeenSet) return(false);

  time_t now = time(NULL);
  struct tm tm;
  gmtime_r(&now, &tm);

  if(hours) *hours = tm.tm_hour;
  if(minutes) *minutes = tm.tm_min;
  return(true);
}

bool clockGetDate(uint16_t *year, uint8_t *month, uint8_t *day, uint8_t *weekday)
{
  if(!clockHasBeenSet) return(false);

  time_t now = time(NULL);
  struct tm tm;
  gmtime_r(&now, &tm);
  if(tm.tm_year + 1900 < CLOCK_MIN_YEAR) return(false);

  now += getCurrentUTCOffset() * 15 * 60;
  gmtime_r(&now, &tm);

  if(year) *year = tm.tm_year + 1900;
  if(month) *month = tm.tm_mon + 1;
  if(day) *day = tm.tm_mday;
  if(weekday) *weekday = tm.tm_wday == 0? 7 : tm.tm_wday;
  return(true);
}

bool clockUTCDateTimeToEpoch(int year, int month, int day, int hour, int minute, int second, uint32_t *epoch)
{
  if(!epoch || year < CLOCK_MIN_YEAR) return(false);

  struct tm fields = {};
  fields.tm_year = year - 1900;
  fields.tm_mon = month - 1;
  fields.tm_mday = day;
  fields.tm_hour = hour;
  fields.tm_min = minute;
  fields.tm_sec = second;

  time_t value = mktime(&fields);
  if(value < 0 || value > UINT32_MAX ||
     fields.tm_year != year - 1900 || fields.tm_mon != month - 1 || fields.tm_mday != day ||
     fields.tm_hour != hour || fields.tm_min != minute || fields.tm_sec != second)
    return(false);

  *epoch = value;
  return(true);
}

// SNTP has already updated system time; do not set it again from a stale sample.
void clockTimeSynchronized()
{
  clockHasBeenSet = true;
  identifyFrequency(currentFrequency);
}

void clockReset()
{
  clockHasBeenSet = false;
}

bool clockUpdate()
{
  static time_t lastMinute = -1;
  if(!clockHasBeenSet) return(false);

  time_t minute = time(NULL) / 60;
  if(minute == lastMinute) return(false);

  lastMinute = minute;
  return(true);
}

bool clockSetEpoch(uint32_t epoch)
{
  time_t now = epoch;
  bool changed = !clockHasBeenSet || time(NULL) / 60 != now / 60;
  struct timeval tv = { now, 0 };

  if(settimeofday(&tv, NULL)) return(false);
  clockHasBeenSet = true;

  if(changed)
    identifyFrequency(currentFrequency);

  return(changed);
}

//
// Check if given frequency in Hz belongs to given band
//
bool isFreqInBand(const Band *band, uint32_t freqHz)
{
  return freqHz >= band->minimumFreq && freqHz <= band->maximumFreq &&
         (band->bandType != FM_BAND_TYPE || fmCanTune(freqHz));
}

//
// Convert a frequency from Hz to mode-specific units
//
uint16_t freqFromHz(uint32_t freq, uint8_t mode)
{
  return(mode == FM ? freq / 10000 : freq / 1000);
}

//
// Convert a frequency from mode-specific units to Hz
//
uint32_t freqToHz(uint16_t freq, uint8_t mode)
{
  return(mode == FM ? freq * 10000 : freq * 1000);
}

//
// Get S-level signal strength from RSSI value
//
int getStrength(int rssi)
{
  // Preview normal, strong-signal and empty bar colors together.
  if(switchThemeEditor()) return(13);

  if(currentMode!=FM)
  {
    // dBuV to S point conversion HF
    if (rssi <=  1) return  1; // S0
    if (rssi <=  2) return  2; // S1
    if (rssi <=  3) return  3; // S2
    if (rssi <=  4) return  4; // S3
    if (rssi <= 10) return  5; // S4
    if (rssi <= 16) return  6; // S5
    if (rssi <= 22) return  7; // S6
    if (rssi <= 28) return  8; // S7
    if (rssi <= 34) return  9; // S8
    if (rssi <= 44) return 10; // S9
    if (rssi <= 54) return 11; // S9 +10
    if (rssi <= 64) return 12; // S9 +20
    if (rssi <= 74) return 13; // S9 +30
    if (rssi <= 84) return 14; // S9 +40
    if (rssi <= 94) return 15; // S9 +50
    if (rssi <= 95) return 16; // S9 +60
    return                 17; //>S9 +60
  }
  else
  {
    // dBuV to S point conversion FM
    if (rssi <=  1) return  1; // S0
    if (rssi <=  2) return  7; // S6
    if (rssi <=  8) return  8; // S7
    if (rssi <= 14) return  9; // S8
    if (rssi <= 24) return 10; // S9
    if (rssi <= 34) return 11; // S9 +10
    if (rssi <= 44) return 12; // S9 +20
    if (rssi <= 54) return 13; // S9 +30
    if (rssi <= 64) return 14; // S9 +40
    if (rssi <= 74) return 15; // S9 +50
    if (rssi <= 76) return 16; // S9 +60
    return                 17; //>S9 +60
  }
}
