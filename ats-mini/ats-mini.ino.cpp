# 1 "C:\\Users\\alesb\\AppData\\Local\\Temp\\tmp20h_18e4"
#include <Arduino.h>
# 1 "C:/Dokumenty/GitHub/ATSMiniOpen_zaloha/ats-mini/ats-mini.ino"




#include "Common.h"
#include "Digital.h"
#include <Wire.h>
#include "Rotary.h"
#include "Button.h"
#include "Menu.h"
#include "Memories.h"
#include "Patches.h"
#include "Draw.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"
#include "EIBI.h"
#include "UsbMode.h"
#include "BleMode.h"
#include "TcpMode.h"
#include "Splash.h"
#include "Web.h"
#include <stdlib.h>
#include <time.h>


#define MIN_ELAPSED_TIME 5
#define MIN_ELAPSED_RSSI_TIME 200
#define ELAPSED_COMMAND 10000
#define DEFAULT_VOLUME 35
#define DEFAULT_SLEEP 0
#define RDS_CHECK_TIME 250
#define SEEK_TIMEOUT 600000
#define SCHEDULE_CHECK_TIME 2000





int8_t agcIdx = 0;
uint8_t disableAgc = 0;
int8_t agcNdx = 0;
int8_t softMuteMaxAttIdx = 4;

volatile bool seekStop = false;
bool pushAndRotate = false;

long elapsedRSSI = millis();
long elapsedButton = millis();

long lastStrengthCheck = millis();
long lastRDSCheck = millis();
long lastScheduleCheck = millis();

long elapsedCommand = millis();
volatile int16_t encoderCount = 0;
volatile int16_t encoderCountAccel = 0;
uint32_t currentFrequency;


int8_t FmAgcIdx = 0;
int8_t AmAgcIdx = 0;
int8_t SsbAgcIdx = 0;


int8_t AmAvcIdx = 48;
int8_t SsbAvcIdx = 48;
bool ssbAvcHold = false;
bool autoAntennaCapacitor = false;


int8_t AmSoftMuteIdx = 4;
int8_t SsbSoftMuteIdx = 4;


uint8_t volume = DEFAULT_VOLUME;
uint8_t currentSquelch[4] = {0};
uint8_t FmRegionIdx = 0;

uint16_t currentBrt = 130;
uint16_t currentSleep = DEFAULT_SLEEP;
long elapsedSleep = millis();
bool dialVolume = false;
bool encoderAcceleration = true;
bool zoomMenu = false;
int8_t scrollDirection = 1;
#if defined(LILYGO_SI473X)
bool encoderHalfStep = true;
#else
bool encoderHalfStep = false;
#endif


uint32_t background_timer = millis();




uint16_t currentCmd = CMD_NONE;
uint8_t currentMode = FM;

uint8_t rssi = 0;
uint8_t snr = 0;




Rotary encoder = Rotary(ENCODER_PIN_B, ENCODER_PIN_A, encoderHalfStep);
ButtonTracker pb1 = ButtonTracker();
LGFX tft;
LGFX_Sprite spr(&tft);
SI4735_fixed rx;
void setup();
int16_t accelerateEncoder(int8_t dir);
ICACHE_RAM_ATTR void rotaryEncoder();
void setEncoderHalfStep(bool enabled);
uint32_t consumeEncoderCounts();
uint16_t getReceiverFrequency(uint32_t freq);
int getCurrentBFO();
static void applyBFO();
void useBand(Band *band);
bool updateFrequency(int64_t newFreq, bool wrap);
bool consumeAbortPending();
void showFrequencySeek(uint16_t freq);
bool seekStation(bool up);
bool doSeek(int16_t enc, int16_t enca);
bool doTune(int16_t enc);
bool doDigit(int16_t enc);
bool clickFreq(bool shortPress);
bool processRssiSnr();
bool handleRotation(int16_t enc, int16_t accelerated, bool pressed);
bool handleClick(bool shortPress);
void loop();
#line 117 "C:/Dokumenty/GitHub/ATSMiniOpen_zaloha/ats-mini/ats-mini.ino"
void setup()
{

  setenv("TZ", "UTC0", 1);
  tzset();


  Serial.begin(115200);


  pinMode(ENCODER_PUSH_BUTTON, INPUT_PULLUP);
  pinMode(ENCODER_PIN_A, INPUT_PULLUP);
  pinMode(ENCODER_PIN_B, INPUT_PULLUP);


  pinMode(PIN_AMP_EN, OUTPUT);
  digitalWrite(PIN_AMP_EN, !AMP_ENABLE_LEVEL);


  if(AUDIO_MUTE >= 0)
  {
    pinMode(AUDIO_MUTE, OUTPUT);
    digitalWrite(AUDIO_MUTE, LOW);
  }


  pinMode(PIN_POWER_ON, OUTPUT);
  digitalWrite(PIN_POWER_ON, HIGH);
  delay(100);


  Wire.begin(ESP32_I2C_SDA, ESP32_I2C_SCL);



  ledcAttach(PIN_LCD_BL, 16000, 8);
  ledcWrite(PIN_LCD_BL, 0);


  tft.init();
  tft.setRotation(3);

  tft.fillScreen(TH.bg);
  spr.setPsram(true);
  spr.setColorDepth(16);
  spr.createSprite(DISPLAY_WIDTH, DISPLAY_HEIGHT);
  spr.setTextDatum(MC_DATUM);
  spr.setFont(&lgfx::fonts::Orbitron_Light_24);
  spr.setTextColor(TH.text, TH.bg);



  if(digitalRead(ENCODER_PUSH_BUTTON)==LOW)
  {
    nvsErase();
    diskInit(true);

    ledcWrite(PIN_LCD_BL, 255);
    tft.setTextSize(2);
    tft.setTextColor(TH.text, TH.bg);
    tft.println(getVersion(true));
    tft.println();
    tft.setTextColor(TH.text_warn, TH.bg);
    tft.print("Resetting Preferences");
    while(digitalRead(ENCODER_PUSH_BUTTON) == LOW) delay(100);
  }


  diskInit();
#ifdef ATS_UNIVERSAL
  loadHardwareProfile();
  batteryFactor = defaultBatteryFactor();
#endif

  if(!ESP.getPsramSize() || !memoriesInit()) {
    ledcWrite(PIN_LCD_BL, 255);
    tft.setTextSize(2);
    tft.setTextColor(TH.text_warn, TH.bg);
    tft.println("PSRAM not detected");
#ifdef CONFIG_SPIRAM_MODE_OCT
    tft.println("(try the QSPI f/w version)");
#else
    tft.println("(try the OSPI f/w version)");
#endif
  while(1);
  }



  rx.setI2CFastModeCustom(800000UL);


  int16_t si4735Addr = rx.getDeviceI2CAddress(RESET_PIN);
  if(!si4735Addr)
  {
    ledcWrite(PIN_LCD_BL, 255);
    tft.setTextSize(2);
    tft.setTextColor(TH.text_warn, TH.bg);
    tft.println("Si4732 not detected");
    while(1);
  }

  rx.setup(RESET_PIN, MW_BAND_TYPE);






  if(!prefsLoad(SAVE_SETTINGS|SAVE_VERIFY))
  {

    prefsSave(SAVE_SETTINGS);

    spr.fillSprite(TH.bg);
    ledcWrite(PIN_LCD_BL, currentBrt);
    drawAboutHelp(0);

    while(digitalRead(ENCODER_PUSH_BUTTON)!=LOW) delay(100);
    while(digitalRead(ENCODER_PUSH_BUTTON)==LOW) delay(100);
  }

  if(AUDIO_MUTE >= 0) digitalWrite(AUDIO_MUTE, audioClamp ? HIGH : LOW);


  offTimerRestart();


  if(!prefsLoad(SAVE_MEMORIES|SAVE_VERIFY)) prefsSave(SAVE_MEMORIES);


  if(!prefsLoad(SAVE_BANDS|SAVE_VERIFY)) prefsSave(SAVE_BANDS);


  if(AUDIO_MUTE >= 0) enableAmp();

  patchesInit();


  initVfo();
  delay(50);
#ifdef ATS_ADC1_MOD
  if(usesAdc1Audio()) receiverAudioRefresh(true);
  else
#endif
    rx.setVolume(volume);
  rx.setMaxSeekTime(SEEK_TIMEOUT);


  if(splashDraw())
  {
    ledcWrite(PIN_LCD_BL, currentBrt);
    delay(3000);
  }
  drawScreen();
  ledcWrite(PIN_LCD_BL, currentBrt);




  attachInterrupt(digitalPinToInterrupt(ENCODER_PIN_A), rotaryEncoder, CHANGE);
  attachInterrupt(digitalPinToInterrupt(ENCODER_PIN_B), rotaryEncoder, CHANGE);

  receiverName = prefsReceiverName();
  if(receiverName.isEmpty()) receiverName = RECEIVER_NAME;


  netInit(wifiModeIdx);


  bleInit(bleModeIdx);
}


int16_t accelerateEncoder(int8_t dir)
{
  const uint32_t speedThresholds[] = {350, 60, 45, 35, 25};
  const uint16_t accelFactors[] = {1, 2, 4, 8, 16};
  static uint32_t lastEncoderTime = 0;
  static uint32_t lastSpeed = speedThresholds[0];
  static uint16_t lastAccelFactor = accelFactors[0];
  static int8_t lastEncoderDir = 0;

  uint32_t currentTime = millis();
  lastSpeed = ((currentTime - lastEncoderTime) * 7 + lastSpeed * 3) / 10;


  if (lastSpeed > speedThresholds[0] || lastEncoderDir != dir) {
    lastSpeed = speedThresholds[0];
    lastAccelFactor = accelFactors[0];
  } else {

    for (int8_t i = LAST_ITEM(speedThresholds); i >= 0; i--) {
      if (lastSpeed <= speedThresholds[i] && lastAccelFactor < accelFactors[i]) {
        lastAccelFactor = accelFactors[i];
        break;
      }
    }
  }
  lastEncoderTime = currentTime;
  lastEncoderDir = dir;


  return(dir * lastAccelFactor);
}
# 330 "C:/Dokumenty/GitHub/ATSMiniOpen_zaloha/ats-mini/ats-mini.ino"
ICACHE_RAM_ATTR void rotaryEncoder()
{

  uint8_t encoderStatus = encoder.process();
  if(encoderStatus)
  {
    int8_t delta = encoderStatus==DIR_CW? 1 : -1;
    int16_t accelDelta = accelerateEncoder(delta);


    if(abs(encoderCount) < 5)
    {
      encoderCount += delta;
      encoderCountAccel += accelDelta;
    }


    seekStop = true;
  }
}

void setEncoderHalfStep(bool enabled)
{
  noInterrupts();
  encoder.setHalfStep(enabled);
  encoderHalfStep = enabled;
  encoderCount = 0;
  encoderCountAccel = 0;
  interrupts();
}

uint32_t consumeEncoderCounts()
{
  int16_t encCount, encCountAccel;
  noInterrupts();
  encCount = encoderCount;
  encCountAccel = encoderCountAccel;
  encoderCount = 0;
  encoderCountAccel = 0;
  interrupts();
  return ((uint32_t)encCountAccel << 16) | ((uint16_t)encCount & 0xFFFF);
}



uint16_t getReceiverFrequency(uint32_t freq)
{
  if(isSSB())
  {
    const Band *band = getCurrentBand();
    const uint32_t spacing = 2 * MAX_BFO;
    freq = ((freq + MAX_BFO) / spacing) * spacing;
    freq = constrain(freq, band->minimumFreq, band->maximumFreq);
  }
  return freqFromHz(freq, currentMode);
}

int getCurrentBFO()
{
  return isSSB()? (int32_t)currentFrequency - (int32_t)freqToHz(getReceiverFrequency(currentFrequency), currentMode) : 0;
}

static void applyBFO()
{
  const Band *band = getCurrentBand();
  int calibration = currentMode == USB? band->usbCal : currentMode == LSB? band->lsbCal : 0;
  rx.setSSBBfo(-(getCurrentBFO() + calibration));
}




void useBand(Band *band)
{
#ifdef ATS_ADC1_MOD
  DigitalRfChange audioChange;
#endif

  currentMode = band->bandMode;
  uint16_t receiverFreq = getReceiverFrequency(band->currentFreq);
  currentFrequency = isSSB()? band->currentFreq : freqToHz(receiverFreq, currentMode);

  band->currentFreq = currentFrequency;
  uint16_t minFreq = freqFromHz(band->minimumFreq, currentMode);
  uint16_t maxFreq = freqFromHz(band->maximumFreq, currentMode);
  ssbAvcHold = false;

  if(band->bandMode==FM)
  {

    rx.setFM(minFreq, maxFreq, receiverFreq, freqFromHz(getCurrentStep()->step, currentMode));

    rx.setSeekFmLimits(minFreq, maxFreq);



    rx.setSeekFmRssiThreshold(5);
    rx.setSeekFmSNRThreshold(2);

    rx.setFMDeEmphasis(fmRegions[FmRegionIdx].value);
    applyFmStereo();
    rx.RdsInit();
    rx.setRdsConfig(getRDSMode()!=RDS_OFF, 2, 2, 2, 2);
    rx.setGpioCtl(1, 0, 0);
    rx.setGpio(0, 0, 0);
  }
  else
  {

    if(band->bandMode==AM)
    {
      rx.setAM(minFreq, maxFreq, receiverFreq, freqFromHz(getCurrentStep()->step, currentMode));


      rx.setSeekAmRssiThreshold(10);
      rx.setSeekAmSNRThreshold(3);
    }
    else
    {

      rx.setSSB(minFreq, maxFreq, receiverFreq, 0, currentMode);

      rx.setSSBConfig(getCurrentBandwidth()->idx, 1, 0, 1, 0, 1);


    }


    bool automatic = autoAntennaCapacitor &&
      (band->bandType == MW_BAND_TYPE || band->bandType == LW_BAND_TYPE);
    bool changed = rx.configureAntennaCapacitor(automatic);
    bool tuned = changed ? rx.setFrequencyConfirmed(receiverFreq)
                         : rx.waitFrequencyConfirmed(receiverFreq);
    if(!tuned) return;
    if(isSSB()) applyBFO();


    rx.setGpioCtl(1, 0, 0);

    rx.setGpio(1, 0, 0);

    rx.setSeekAmLimits(minFreq, maxFreq);
  }


  doStep(0);

  doSoftMute(0);

  doAgc(0);

  doAvc(0);

  delay(100);

  rssi = 0;
  snr = 0;
}




bool updateFrequency(int64_t newFreq, bool wrap)
{
  Band *band = getCurrentBand();
  if(newFreq < band->minimumFreq)
  {
    if(!wrap) return false; else newFreq = band->maximumFreq;
  }
  else if(newFreq > band->maximumFreq)
  {
    if(!wrap) return false; else newFreq = band->minimumFreq;
  }

  uint16_t receiverFreq = getReceiverFrequency(newFreq);
#ifdef ATS_ADC1_MOD
  DigitalRfChange audioChange;
#endif
  if(!isSSB() || receiverFreq != getReceiverFrequency(currentFrequency))
  {
    if(!rx.setFrequencyConfirmed(receiverFreq)) return false;
    if(isSSB()) doAgc(0);
  }

  currentFrequency = isSSB()? newFreq : freqToHz(receiverFreq, currentMode);
  if(isSSB()) applyBFO();
  band->currentFreq = currentFrequency;
  return true;
}


bool consumeAbortPending()
{
  if(seekStop)
  {
    seekStop = false;
    return true;
  }
  if(bleConsumeAbortPending(bleModeIdx)) return true;
  if(usbConsumeAbortPending(usbModeIdx)) return true;
  if(tcpConsumeAbortPending(tcpModeIdx)) return true;



  if(pb1.update(digitalRead(ENCODER_PUSH_BUTTON) == LOW, 0).isPressed)
  {

    while(pb1.update(digitalRead(ENCODER_PUSH_BUTTON) == LOW).isPressed)
      delay(100);
    return true;
  }

  return false;
}


void showFrequencySeek(uint16_t freq)
{
  currentFrequency = freqToHz(freq, currentMode);
  drawScreen();
}


bool seekStation(bool up)
{
  if(currentMode != FM && currentMode != AM) return false;
  muteOn(MUTE_TEMP, true);
  clearStationInfo();
  rssi = snr = 0;


  seekStop = false;
  if(!consumeAbortPending())
  {
    const uint32_t savedFrequency = currentFrequency;
    rx.seekStationProgress(showFrequencySeek, consumeAbortPending, up ? 1 : 0);
    const uint32_t target = freqToHz(rx.getCurrentFrequency(), currentMode);

    currentFrequency = savedFrequency;
    updateFrequency(target, true);
  }

  clearStationInfo();
  identifyFrequency(currentFrequency);
  muteOn(MUTE_TEMP, false);
  return true;
}




bool doSeek(int16_t enc, int16_t enca)
{
  const bool scheduleSeek = seekMode() == SEEK_SCHEDULE;
  if(!scheduleSeek && !isSSB()) return seekStation(enc > 0);


  muteOn(MUTE_TEMP, true);
  if(!scheduleSeek)
  {
    updateFrequency(currentFrequency + (int64_t)enca * getCurrentStep()->step, true);
  }
  else if(enc)
  {
    uint8_t hour, minute;

    clockGetHM(&hour, &minute);

    size_t offset = -1;
    const StationSchedule *schedule = enc > 0 ?
      eibiNext(freqFromHz(currentFrequency, currentMode), hour, minute, &offset) :
      eibiPrev(freqFromHz(currentFrequency, currentMode), hour, minute, &offset);

    if(schedule) updateFrequency(schedule->freq * 1000, false);
  }


  clearStationInfo();

  identifyFrequency(currentFrequency);

  muteOn(MUTE_TEMP, false);
  return(true);
}




bool doTune(int16_t enc)
{
  int32_t step = getCurrentStep()->step;
  int32_t stepAdjust = currentFrequency % step;
  if(currentMode == FM && step == 200000) stepAdjust = (stepAdjust + 100000) % step;
  step = !stepAdjust? step : enc>0? step - stepAdjust : stepAdjust;
  updateFrequency(currentFrequency + (int64_t)step * enc, true);


  clearStationInfo();

  identifyFrequency(currentFrequency);

  return(true);
}




bool doDigit(int16_t enc)
{
  bool updated = updateFrequency(currentFrequency + (int64_t)enc * getFreqInputStep(), false);

  if (updated) {

    clearStationInfo();

    identifyFrequency(currentFrequency);
  }


  return(updated);
}


bool clickFreq(bool shortPress)
{
  if (shortPress) {
    bool updated = updateFrequency(currentFrequency - currentFrequency % getFreqInputStep(), false);

    if (updated) {
      prefsRequestSave(SAVE_CUR_BAND);

      clearStationInfo();

      identifyFrequency(currentFrequency);
    }
    return true;
  }
  return false;
}

bool processRssiSnr()
{
  static uint32_t updateCounter = 0;
  bool needRedraw = false;

  rx.getCurrentReceivedSignalQuality();
  int newRSSI = rx.getCurrentRSSI();
  int newSNR = rx.getCurrentSNR();


  uint8_t squelchValue = currentSquelch[currentMode] & 0x7f;
  uint8_t squelchParam = (currentSquelch[currentMode] & 0x80)? newSNR:newRSSI;
  if(squelchValue)
  {
    if(squelchParam >= squelchValue && muteOn(MUTE_SQUELCH))
    {
      muteOn(MUTE_SQUELCH, false);
    }
    else if(squelchParam < squelchValue && !muteOn(MUTE_SQUELCH))
    {
      muteOn(MUTE_SQUELCH, true);
    }
  }
  else if(muteOn(MUTE_SQUELCH))
  {
    muteOn(MUTE_SQUELCH, false);
  }


  if(!(updateCounter++ & 7))
  {

    if(newRSSI != rssi)
    {
      rssi = newRSSI;
      needRedraw = true;
    }

    if(newSNR != snr)
    {
      snr = newSNR;
      needRedraw = true;
    }
  }
  return needRedraw;
}


bool handleRotation(int16_t enc, int16_t accelerated, bool pressed)
{
  if(!enc || (sleepOn() && sleepModeIdx == SLEEP_LOCKED)) return false;
  if(!encoderAcceleration) accelerated = enc;
  bool changed = false;
  if(pressed)
  {
    switch(currentCmd)
    {
#ifdef ATS_ADC1_MOD
      case CMD_DIGITAL:
        if(digitalRunning()) { doVolume(accelerated); changed = true; }
        break;
#endif
      case CMD_NONE:
      case CMD_TUNE:
        currentCmd = CMD_FREQ;
        changed = true;
        break;
      case CMD_FREQ:
        doSelectDigit(enc);
        changed = true;
        break;
      case CMD_SEEK:
        changed = doTune(enc);
        prefsRequestSave(SAVE_CUR_BAND);
        break;
    }
  }
  else
  {
    uint16_t cmd = currentCmd;
    if(cmd == CMD_NONE) cmd = dialVolume ? CMD_VOLUME : CMD_TUNE;
    switch(cmd)
    {
      case CMD_TUNE:
      case CMD_SCAN:
        changed = doTune(accelerated);
        prefsRequestSave(SAVE_CUR_BAND);
        break;
      case CMD_FREQ:
        changed = doDigit(enc);
        prefsRequestSave(SAVE_CUR_BAND);
        break;
      case CMD_SEEK:
        changed = doSeek(enc, accelerated);
        prefsRequestSave(SAVE_CUR_BAND);
        break;
      default:
        changed = doSideBar(cmd, enc, accelerated);
        break;
    }
  }
  elapsedSleep = elapsedCommand = millis();
  return changed;
}


bool handleClick(bool shortPress)
{
  const uint16_t shortcut = dialVolume ? CMD_TUNE : CMD_VOLUME;
  elapsedSleep = elapsedCommand = millis();
  if(sleepOn())
  {
    if(currentSleep)
      sleepOn(false);
    else if(sleepModeIdx == SLEEP_UNLOCKED)
    {
      if(shortPress && currentCmd == CMD_NONE)
        currentCmd = shortcut;
      else if(currentCmd == CMD_TUNE)
        currentCmd = CMD_NONE;
      else if(currentCmd == CMD_VOLUME)
        clickHandler(currentCmd, shortPress);
    }
    else return false;
  }
  else if(!clickHandler(currentCmd, shortPress))
  {
    if(currentCmd != CMD_NONE)
      currentCmd = CMD_NONE;
    else
      currentCmd = shortPress ? shortcut : CMD_MENU;
  }

  elapsedSleep = elapsedCommand = millis();
  return true;
}




void loop()
{
#ifdef ATS_ADC1_MOD
  batteryTick();
  receiverAudioRefresh();
#endif
  webScreenshotTick();
  offTimerTick();
  bool needRedraw = false;
  uint32_t encCounts = consumeEncoderCounts();
  int16_t encCount = (int16_t)(encCounts & 0xFFFF);
  int16_t encCountAccel = (int16_t)(encCounts >> 16);
  ButtonTracker::State button = pb1.update(digitalRead(ENCODER_PUSH_BUTTON) == LOW);

  if(encCount && sleepOn() && sleepModeIdx == SLEEP_LOCKED)
    encCount = encCountAccel = 0;


  static bool physicalPushAndRotate = false;
  if(encCount && button.isPressed) physicalPushAndRotate = true;
  if(!button.isPressed) physicalPushAndRotate = false;

  if(encCount)
    needRedraw |= handleRotation(encCount, encCountAccel, button.isPressed);
  else if(!physicalPushAndRotate && button.isLongPressed)
  {
    sleepOn(!sleepOn());
    elapsedSleep = elapsedCommand = millis();
  }
  else if(!physicalPushAndRotate && (button.wasClicked || button.wasShortPressed))
    needRedraw |= handleClick(button.wasShortPressed);


  needRedraw |= usbLoop(usbModeIdx);
  needRedraw |= bleLoop(bleModeIdx);
  needRedraw |= tcpLoop(tcpModeIdx);
  uint32_t currentTime = millis();
  const bool heldRotation = physicalPushAndRotate || blePushAndRotate();
  needRedraw |= heldRotation != pushAndRotate;
  pushAndRotate = heldRotation;
  if(pushAndRotate) elapsedSleep = elapsedCommand = currentTime;


  if((currentTime - elapsedCommand) > ELAPSED_COMMAND)
  {
    if(currentCmd != CMD_NONE && currentCmd != CMD_SEEK && currentCmd != CMD_SCAN && currentCmd != CMD_MEMORY
#ifdef ATS_ADC1_MOD
       && currentCmd != CMD_DIGITAL
#endif
      )
    {
      currentCmd = CMD_NONE;
      needRedraw = true;
    }

    elapsedCommand = currentTime;
  }


  if(currentSleep && !sleepOn() && ((currentTime - elapsedSleep) > currentSleep * 1000))
  {
    sleepOn(true);

    elapsedSleep = elapsedCommand = currentTime = millis();
  }

  if((currentTime - elapsedRSSI) > MIN_ELAPSED_RSSI_TIME)
  {
    needRedraw |= processRssiSnr();
    elapsedRSSI = currentTime;
  }


  if((currentTime - lastRDSCheck) > RDS_CHECK_TIME)
  {
    needRedraw |= (currentMode == FM) && checkRds();
    lastRDSCheck = currentTime;
  }


  if((currentTime - lastScheduleCheck) > SCHEDULE_CHECK_TIME)
  {
    needRedraw |= identifyFrequency(currentFrequency, true);
    lastScheduleCheck = currentTime;
  }



  prefsTickTime();


  needRedraw |= webTick();
  needRedraw |= netTickTime();


  needRedraw |= clockUpdate();
#ifdef ATS_ADC1_MOD
  needRedraw |= digitalTick();
#endif



  if(needRedraw) background_timer = currentTime;
  if((currentTime - background_timer) > BACKGROUND_REFRESH_TIME)
  {
    if(currentCmd == CMD_NONE || currentCmd == CMD_TUNE) needRedraw = true;
    background_timer = currentTime;
  }


  needRedraw |= statusTick(millis());


  if(needRedraw) drawScreen();


  delay(5);
}