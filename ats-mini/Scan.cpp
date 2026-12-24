#include "Common.h"
#include "Utils.h"
#include "Menu.h"
#include "Digital.h"
#include "DxConditions.h"
#include "DxHfActivity.h"
#include "DxStations.h"
#include "InternetRadio.h"
#include "Themes.h"
#include "Storage.h"
#include "RdsText.h"

#include <ctime>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <Preferences.h>
#include <sys/time.h>

#define SCAN_POINTS      200 // Number of frequencies to scan

struct ScanPoint
{
  uint8_t rssi;
  uint8_t snr;
};

static ScanPoint *scanData = nullptr;

static bool scanDataReady = false;

static uint32_t scanStartFreq; // Hz
static uint32_t scanStep;      // Hz
static uint16_t scanCount;
static uint8_t  scanMinRSSI;
static uint8_t  scanMaxRSSI;
static uint8_t  scanMinSNR;
static uint8_t  scanMaxSNR;

static inline uint8_t min(uint8_t a, uint8_t b) { return(a<b? a:b); }
static inline uint8_t max(uint8_t a, uint8_t b) { return(a>b? a:b); }

float scanGetRSSI(uint32_t freq)
{
  // Input frequency must be in range of existing data
  if(!scanDataReady || (freq<scanStartFreq) || ((freq-scanStartFreq)/scanStep>=scanCount))
    return(0.0);

  uint8_t result = scanData[(freq - scanStartFreq) / scanStep].rssi;
  return((result - scanMinRSSI) / (float)(scanMaxRSSI - scanMinRSSI + 1));
}

float scanGetSNR(uint32_t freq)
{
  // Input frequency must be in range of existing data
  if(!scanDataReady || (freq<scanStartFreq) || ((freq-scanStartFreq)/scanStep>=scanCount))
    return(0.0);

  uint8_t result = scanData[(freq - scanStartFreq) / scanStep].snr;
  return((result - scanMinSNR) / (float)(scanMaxSNR - scanMinSNR + 1));
}

// Tune and sample one point, yielding while waiting for completion.
static bool scanMeasure(uint32_t freq, uint8_t& rssi, uint8_t& snr)
{
  if(consumeAbortPending()) return(false);
  const uint32_t started = millis();
  uint32_t lastPoll = started;
  const uint16_t target = freqFromHz(freq, currentMode);
  rx.setFrequency(target);

  for(;;)
  {
    if(consumeAbortPending() || millis() - started >= TUNE_TIMEOUT_MS) return(false);
    if(millis() - lastPoll >= TUNE_POLL_INTERVAL_MS)
    {
      lastPoll = millis();
      if(rx.pollTuneStatus()) break;
    }
    delay(1);
  }

  // Do not attach measurements to a stale or unexpected frequency.
  if(rx.getCurrentFrequency() != target) return(false);
  rx.getCurrentReceivedSignalQuality();
  rssi = rx.getCurrentRSSI();
  snr = rx.getCurrentSNR();
  return(true);
}

bool scanSweep(uint32_t from, uint32_t to, uint32_t step, ScanSample sample, void *context)
{
  dx::cancelConditions();
  const Band *band = getCurrentBand();
  if(!step || !sample || from > to ||
     !isFreqInBand(band, from) || !isFreqInBand(band, to)) return(false);

  for(uint32_t freq = from;; freq += step)
  {
    if(currentMode != FM || fmCanTune(freq))
    {
      uint8_t rssi, snr;
      if(!scanMeasure(freq, rssi, snr)) return(false);
      if(!sample(freqToHz(freqFromHz(freq, currentMode), currentMode), rssi, snr, context)) return(false);
    }
    // Subtraction avoids overflow and allows an end not aligned to the step.
    if(to - freq < step) return(true);
    delay(1);
  }
}

static bool scanStore(uint32_t freq, uint8_t rssi, uint8_t snr, void *context)
{
  (void)freq;
  (void)context;
  scanData[scanCount++] = {rssi, snr};
  scanMinRSSI = min(rssi, scanMinRSSI);
  scanMaxRSSI = max(rssi, scanMaxRSSI);
  scanMinSNR = min(snr, scanMinSNR);
  scanMaxSNR = max(snr, scanMaxSNR);
  return(true);
}

// Run a local graph scan, retaining up to SCAN_POINTS samples for drawing.
void scanRun(uint32_t centerFreq, uint32_t step)
{
  if(!step) return;
#ifdef ATS_ADC1_MOD
  if(!digitalBeforeTune()) return;
#endif
  if(!scanData)
  {
    scanData = static_cast<ScanPoint *>(ps_malloc(SCAN_POINTS * sizeof(*scanData)));
    if(!scanData) return;
  }

  scanDataReady = false;
  scanStep = step;
  scanCount = 0;
  scanMinRSSI = scanMinSNR = 255;
  scanMaxRSSI = scanMaxSNR = 0;

  const Band *band = getCurrentBand();
  const auto range = currentMode == FM ? fmRange(fmRange(true).contains(centerFreq)) :
                                       FmReceiveRange{band->minimumFreq, band->maximumFreq};
  int64_t freq = ((int64_t)(centerFreq / step) - SCAN_POINTS / 2) * step;
  const int64_t span = (int64_t)step * (SCAN_POINTS - 1);
  if(freq + span > range.high) freq = range.high - span;
  if(freq < range.low) freq = range.low;
  scanStartFreq = freq;
  const uint32_t end = freq + span > range.high ? range.high : freq + span;

  const uint32_t savedFrequency = currentFrequency;
  muteOn(MUTE_TEMP, true);
  seekStop = false;
  // Scan without the SSB tuning or calibration offset.
  if(isSSB()) rx.setSSBBfo(0);
  scanSweep(scanStartFreq, end, step, scanStore, nullptr);
  if(isSSB()) rx.setFrequencyConfirmed(getReceiverFrequency(savedFrequency));
  // Restore the derived BFO and calibration before unmuting.
  updateFrequency(savedFrequency, false);
  muteOn(MUTE_TEMP, false);
  scanDataReady = scanCount != 0;
}

namespace {

enum class EtmPhase { Idle, Tuning, Settling, Listening, Stopping };
struct EtmPoint {
  uint32_t hz, utc, bandwidth;
  uint8_t rssi, snr;
};
struct EtmHistory { EtmPoint point; uint8_t mode, decoder; bool watch; };
std::mutex etmLock;
std::atomic<int> etmCommand{-2};
constexpr unsigned EtmHistoryCapacity = 128;
EtmHistory *etmHistory;
unsigned etmHistoryNext, etmHistoryCount;
EtmProfile profile{};
int armedSlot = -1;
unsigned watchIndex;
uint32_t intervalAt, listenAt;
uint32_t listenDuration;
bool decoderOwned;
const char *stopMessage;
bool watching = false, originalMute = false, originalSquelchMute = false;

EtmPoint etmPoints[64];
unsigned etmCount = 0;
int etmSelected = -1;
EtmPhase etmPhase = EtmPhase::Idle;
uint32_t etmOriginal, etmFrequency, etmEnd, etmStep, etmStarted, etmPoll;
uint32_t etmLastRedraw;
uint8_t etmBand, etmMode, etmRssi;
uint8_t etmSnr;
bool etmCancel = false;
time_t etmUtc = 0;
const char *etmStatus = "Hold: scan this band";
char etmName[dx::maxTextSize]{};

const char *profileKey(unsigned slot) { return slot ? "Profile2" : "Profile1"; }

bool validProfile(const EtmProfile &p)
{
  return p.firstHz <= p.lastHz && p.lastHz <= 110000000 && p.stepHz <= 110000000 &&
         p.count <= ITEM_COUNT(p.watchHz) && p.dwellSeconds >= 1 && p.dwellSeconds <= 300 &&
         p.intervalMinutes <= 1440 && p.utcStart < 1440 && p.utcEnd < 1440 &&
         p.minRssi <= 127 && p.minSnr <= 127 && p.decoder <= 3;
}

uint32_t measurementTime()
{
  return clockGetDate(nullptr, nullptr, nullptr, nullptr) ? time(nullptr) : 0;
}

const char *expectedBeacon(uint32_t hz, uint32_t utc)
{
  constexpr uint32_t frequencies[] = {14100000,18110000,21150000,24930000,28200000};
  constexpr const char *calls[] = {"4U1UN","VE8AT","W6WX","KH6RS","ZL6B","VK6RBP","JA2IGY","RR9O","VR2B",
                                   "4S7B","ZS6DN","5Z4B","4X6TU","OH2B","CS3B","LU4AA","OA4B","YV5B"};
  if(!utc) return nullptr;
  for(unsigned i = 0; i < ITEM_COUNT(frequencies); ++i)
    if(hz == frequencies[i]) return calls[(utc / 10 + ITEM_COUNT(calls) - i) % ITEM_COUNT(calls)];
  return nullptr;
}

bool etmUnavailable()
{
  if(dx::conditionsBusy()) return true;
#ifdef ATS_UNIVERSAL
  if(internetRadio::busy()) return true;
#endif
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return true;
#endif
#ifdef ATS_ADC1_MOD
  if(digitalRunning() && !decoderOwned) return true;
#endif
  return false;
}

void etmTune()
{
  muteOn(MUTE_TEMP, true);
  rx.setFrequency(getReceiverFrequency(etmFrequency));
  etmStarted = etmPoll = millis();
  etmPhase = EtmPhase::Tuning;
}

void etmFinish(const char *message)
{
  // The receiver's saved frequency and VFO were left intact during measurements.
  // A concurrent remote retune takes precedence over the original dial.
  const bool restored = rx.setFrequencyConfirmed(getReceiverFrequency(currentFrequency));
  if(restored && isSSB())
  {
    doAgc(0);
    setDialBFO(currentFrequency);
  }
  if(restored && currentMode == FM) clearStationInfo();
  muteOn(MUTE_TEMP, originalMute);
  if(watching) muteOn(MUTE_SQUELCH, originalSquelchMute);
  etmPhase = EtmPhase::Idle;
  etmStatus = restored ? message : "Restore error";
}

bool etmStart(bool watch = false, bool configured = false)
{
  if(etmUnavailable()) { etmStatus = "Receiver busy"; return false; }
  const bool decodedWatch = watch && profile.decoder;
  if(decodedWatch)
  {
#ifdef ATS_ADC1_MOD
    if(!isSSB() || !digitalWatchIdle() || !measurementTime()) { etmStatus = "Watch needs SSB and UTC"; return false; }
#else
    etmStatus = "Decoder unavailable";
    return false;
#endif
  }
  else if(currentMode != AM && currentMode != FM) { etmStatus = "Select AM or FM"; return false; }
  const auto *band = getCurrentBand();
  const uint32_t start = configured && profile.firstHz && fmCanTune(profile.firstHz) ? profile.firstHz : currentFrequency;
  const auto range = currentMode == FM ? fmRange(fmRange(true).contains(start)) :
                                       FmReceiveRange{band->minimumFreq, band->maximumFreq};
  const uint32_t unit = currentMode == FM ? 10000 : 1000;
  etmStep = configured && profile.stepHz ? profile.stepHz : getCurrentStep()->step;
  if(etmStep < unit) etmStep = unit;
  etmStep = (etmStep + unit - 1) / unit * unit;
  const uint32_t interval = (range.high - range.low + 1023) / 1024;
  const uint32_t minimumStep = (interval + unit - 1) / unit * unit;
  if(etmStep < minimumStep) etmStep = minimumStep;
  etmFrequency = (range.low + unit - 1) / unit * unit;
  etmEnd = range.high;
  if(configured && profile.lastHz)
  {
    if(profile.firstHz > etmFrequency) etmFrequency = (profile.firstHz + unit - 1) / unit * unit;
    if(profile.lastHz < etmEnd) etmEnd = profile.lastHz;
  }
  if(watch)
  {
    if(!profile.count) return false;
    for(unsigned i = 0; i < profile.count; ++i)
      if(profile.watchHz[i] < band->minimumFreq || profile.watchHz[i] > band->maximumFreq ||
         (!decodedWatch && profile.watchHz[i] % unit)) { etmStatus = "Check watch band/raster"; return false; }
    watchIndex = 0;
    etmFrequency = profile.watchHz[0];
  }
  else if(etmFrequency > etmEnd) { etmStatus = "Invalid band"; return false; }
  etmCount = 0;
  etmSelected = -1;
  etmCancel = false;
  etmBand = bandIdx;
  etmMode = currentMode;
  etmOriginal = currentFrequency;
  etmUtc = measurementTime();
  etmRssi = configured ? profile.minRssi : std::max<int>(currentSquelch[currentMode], 12);
  etmSnr = configured ? profile.minSnr : 4;
  etmStatus = watch ? "Band Watch" : "Scanning";
  watching = watch;
  originalMute = muteOn(MUTE_TEMP);
  originalSquelchMute = muteOn(MUTE_SQUELCH);
  etmTune();
  return true;
}

} // namespace

bool etmActive() { return etmPhase != EtmPhase::Idle; }

bool etmConfigure(unsigned slot, const EtmProfile &settings)
{
  if(slot > 1 || !validProfile(settings)) return false;
#ifdef ATS_ADC1_MOD
  if(digitalRunning()) return false;
#endif
#ifdef ATS_LOCAL_FM_LAB
  internetRadio::FlashWriteGuard flash;
  if(!flash) return false;
#endif
  Preferences stored;
  return stored.begin("etm", false, STORAGE_PARTITION) &&
         stored.putBytes(profileKey(slot), &settings, sizeof(settings)) == sizeof(settings);
}

void etmRequest(int action) { etmCommand = action; }

String etmExport()
{
  const std::lock_guard<std::mutex> lock(etmLock);
  String csv = "utc_epoch_s,rf_hz,mode,bandwidth_hz,rssi,snr,source,decoder\r\n";
  if(!csv.reserve(80 + etmHistoryCount * 60)) return {};
  constexpr const char *names[] = {"", "FT8", "FT4", "WSPR"};
  for(unsigned i = 0; i < etmHistoryCount; ++i)
  {
    const auto &row = etmHistory[(etmHistoryNext + EtmHistoryCapacity - etmHistoryCount + i) % EtmHistoryCapacity];
    char text[74];
    snprintf(text, sizeof(text), "%lu,%lu,%s,%lu,%u,%u,%s,%s\r\n", (unsigned long)row.point.utc,
             (unsigned long)row.point.hz, bandModeDesc[row.mode], (unsigned long)row.point.bandwidth,
             row.point.rssi, row.point.snr, row.watch ? "watch" : "scan", names[row.decoder]);
    csv += text;
  }
  return csv;
}
unsigned etmLastCount(uint32_t &utc)
{
  utc = etmUtc;
  return etmCount;
}

bool etmTick()
{
  const int command = etmCommand.exchange(-2);
  if(command == -1) { armedSlot = -1; etmCancel = true; }
  if(command >= 0 && command <= 3 && !etmActive() && !etmUnavailable() && !sleepOn() &&
     (currentCmd == CMD_NONE || currentCmd == CMD_ETM))
  {
    Preferences stored;
    profile = {};
    if(stored.begin("etm", true, STORAGE_PARTITION) &&
       stored.getBytes(profileKey(command % 2), &profile, sizeof(profile)) == sizeof(profile) && validProfile(profile))
    {
      currentCmd = CMD_ETM;
      if(command < 2) { armedSlot = -1; return etmStart(false, true); }
      armedSlot = command % 2;
      intervalAt = millis();
      etmStatus = "Watch armed";
    }
  }
  if(!etmActive())
  {
    if(currentCmd != CMD_ETM) armedSlot = -1;
    if(armedSlot < 0 || sleepOn() || etmUnavailable() || int32_t(millis() - intervalAt) < 0)
    {
      static uint32_t previousSecond;
      const uint32_t second = millis() / 1000;
      if(currentCmd != CMD_ETM || sleepOn() || previousSecond == second) return false;
      previousSecond = second;
      return true;
    }
    if(!dx::watchUtcAllowed(profile.utcStart, profile.utcEnd, measurementTime())) return false;
    if(!etmStart(true, true)) armedSlot = -1;
    return true;
  }
  const bool interrupted = etmCancel || currentCmd != CMD_ETM || currentFrequency != etmOriginal ||
                           bandIdx != etmBand || currentMode != etmMode || sleepOn() || etmUnavailable()
#ifdef ATS_ADC1_MOD
                           || (etmPhase == EtmPhase::Listening && decoderOwned &&
                               (!digitalRunning() || !measurementTime()))
#endif
                           ;
  if(interrupted)
  {
    armedSlot = -1;
    stopMessage = "Scan cancelled";
    if(etmPhase != EtmPhase::Stopping)
    {
#ifdef ATS_ADC1_MOD
      if(decoderOwned) digitalWatchStop();
#endif
      etmPhase = EtmPhase::Stopping;
    }
  }
  if(etmPhase == EtmPhase::Stopping)
  {
#ifdef ATS_ADC1_MOD
    if(decoderOwned && !digitalWatchIdle()) return false;
#endif
    decoderOwned = false;
    if(stopMessage) { etmFinish(stopMessage); return true; }
  }
  const uint32_t now = millis();
  if(etmPhase == EtmPhase::Listening && now - listenAt < listenDuration) return false;
  if(etmPhase == EtmPhase::Tuning)
  {
    if(now - etmStarted >= TUNE_TIMEOUT_MS)
    {
      armedSlot = -1;
      etmFinish("Tune timeout");
      return true;
    }
    if(now - etmPoll < TUNE_POLL_INTERVAL_MS) return false;
    etmPoll = now;
    if(!rx.pollTuneStatus()) return false;
    etmPhase = EtmPhase::Settling;
    return false;
  }
  if(etmPhase == EtmPhase::Settling && now - etmPoll < 25) return false;
  if(etmPhase != EtmPhase::Stopping && rx.getCurrentFrequency() != getReceiverFrequency(etmFrequency))
  {
    armedSlot = -1;
#ifdef ATS_ADC1_MOD
    if(decoderOwned)
    {
      digitalWatchStop();
      stopMessage = "Tune mismatch";
      etmPhase = EtmPhase::Stopping;
      return true;
    }
#endif
    etmFinish("Tune mismatch");
    return true;
  }
  if(watching && etmPhase == EtmPhase::Settling)
  {
    etmPhase = EtmPhase::Listening;
    listenAt = now;
    listenDuration = profile.dwellSeconds * 1000u;
#ifdef ATS_ADC1_MOD
    if(profile.decoder)
    {
      doAgc(0);
      setDialBFO(etmFrequency);
      if(!digitalWatchStart(profile.decoder, etmFrequency))
      {
        armedSlot = -1;
        etmFinish("Decoder start failed");
        return true;
      }
      decoderOwned = true;
      timeval utc{};
      gettimeofday(&utc, nullptr);
      const uint64_t utcMs = uint64_t(utc.tv_sec) * 1000 + utc.tv_usec / 1000;
      listenDuration = dx::watchDurationMs(profile.decoder, listenDuration, utcMs);
    }
#endif
    muteOn(MUTE_SQUELCH, false);
    muteOn(MUTE_TEMP, originalMute);
    return true;
  }
  if(watching && etmPhase == EtmPhase::Listening)
  {
#ifdef ATS_ADC1_MOD
    if(decoderOwned)
    {
      digitalWatchStop();
      stopMessage = nullptr;
      etmPhase = EtmPhase::Stopping;
      return true;
    }
#endif
  }
  rx.getCurrentReceivedSignalQuality();
  const uint8_t level = rx.getCurrentRSSI(), noise = rx.getCurrentSNR();
  if(watching || (level >= etmRssi && noise >= etmSnr))
  {
    const EtmPoint point{etmFrequency, measurementTime(), getCurrentBandwidth()->hz, level, noise};
    etmPoints[etmCount++] = point;
    const std::lock_guard<std::mutex> lock(etmLock);
    if(!etmHistory) etmHistory = static_cast<EtmHistory *>(ps_malloc(EtmHistoryCapacity * sizeof(EtmHistory)));
    if(etmHistory)
    {
      etmHistory[etmHistoryNext] = {point, etmMode, watching ? profile.decoder : uint8_t(0), watching};
      etmHistoryNext = (etmHistoryNext + 1) % EtmHistoryCapacity;
      if(etmHistoryCount < EtmHistoryCapacity) ++etmHistoryCount;
    }
  }
  if(watching)
  {
    if(++watchIndex >= profile.count)
    {
      if(!profile.intervalMinutes) armedSlot = -1;
      else intervalAt = now + profile.intervalMinutes * 60000u;
      etmFinish(armedSlot < 0 ? "Watch complete" : "Waiting for interval");
    }
    else { etmFrequency = profile.watchHz[watchIndex]; etmTune(); }
    return true;
  }
  if(etmCount == ITEM_COUNT(etmPoints)) etmFinish("Result limit reached");
  else if(etmEnd - etmFrequency < etmStep) etmFinish("Scan complete");
  else
  {
    etmFrequency += etmStep;
    etmTune();
    if(now - etmLastRedraw < 250) return false;
    etmLastRedraw = now;
  }
  return true;
}

void etmClick(bool shortPress)
{
  if(armedSlot >= 0 && !etmActive()) { armedSlot = -1; etmStatus = "Watch cancelled"; return; }
  if(etmActive()) { etmCancel = true; return; }
  if(shortPress) { etmStart(); return; }
  if(etmSelected < 0 || !etmCount)
  {
    currentCmd = CMD_SETTINGS;
    return;
  }
  if(bandIdx != etmBand || currentMode != etmMode || etmUnavailable())
  {
    etmStatus = "Return to scanned band";
    return;
  }
  if(updateFrequency(etmPoints[etmSelected].hz, false))
  {
    clearStationInfo();
    identifyFrequency(currentFrequency);
    currentCmd = CMD_NONE;
  }
  else etmStatus = "Tune error";
}

void etmRotate(int amount)
{
  if(armedSlot >= 0 && !etmActive()) { armedSlot = -1; etmStatus = "Watch cancelled"; return; }
  if(etmActive()) { etmCancel = true; return; }
  if(etmCount)
  {
    const int choices = int(etmCount) + 1;
    etmSelected = ((etmSelected + 1 + amount % choices + choices) % choices) - 1;
    etmName[0] = 0;
    if(etmSelected >= 0)
      dx::channelName(etmPoints[etmSelected].hz, etmMode == FM ? dx::Kind::Fm : dx::Kind::Shortwave, etmName);
  }
}

void etmDraw(int x, int y, int width)
{
  spr.fillRoundRect(x, y, width, 110, 4, TH.menu_bg);
  spr.drawRoundRect(x, y, width, 110, 4, TH.menu_border);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.menu_hdr);
  const int cx = x + width / 2;
  spr.drawString("ETM+ / Band Watch", cx, y + 10, FONT_SMALL);
  spr.setTextColor(TH.menu_item);
  spr.drawString(etmStatus, cx, y + 28, FONT_DEFAULT);
  char line[54];
  if(etmCount && etmSelected >= 0)
  {
    const auto &point = etmPoints[etmSelected];
    snprintf(line, sizeof(line), "%lu kHz  R%u S%u", (unsigned long)(point.hz / 1000), point.rssi, point.snr);
    spr.drawString(line, cx, y + 46, FONT_DEFAULT);
    snprintf(line, sizeof(line), "%d/%u  %.17s", etmSelected + 1, etmCount, etmName);
    spr.drawString(line, cx, y + 59, FONT_DEFAULT);
  }
  else if(etmActive())
  {
    spr.drawString("Click or turn: cancel", cx, y + 46, FONT_DEFAULT);
    snprintf(line, sizeof(line), "%lu kHz  Found %u", (unsigned long)(etmFrequency / 1000), etmCount);
    spr.drawString(line, cx, y + 59, FONT_DEFAULT);
  }
  else if(currentMode == FM)
  {
    const auto pi = getStableRdsPiCode();
    if(pi)
    {
      char name[25];
      rds::toUtf8(getLiveRdsName(), name, sizeof(name), 8);
      snprintf(line, sizeof(line), "PI %04X  PS %s", pi, name);
    }
    else strlcpy(line, "PI not stable", sizeof(line));
    spr.drawString(line, cx, y + 44, FONT_DEFAULT);
    rdsAnalysis(line, sizeof(line));
    spr.drawString(line, cx, y + 57, FONT_DEFAULT);
    if(!etmUtc && !etmCount)
    {
      char text[29 * 3 + 1];
      rds::toUtf8(getRadioText(), text, sizeof(text), 29);
      spr.drawString(text, cx, y + 70, FONT_DEFAULT);
    }
  }
  else if(const auto *beacon = expectedBeacon(currentFrequency, measurementTime()))
  {
    snprintf(line, sizeof(line), "IBP slot %s  R%u S%u", beacon, rssi, snr);
    spr.drawString(line, cx, y + 46, FONT_DEFAULT);
    spr.drawString("Scheduled | measured channel", cx, y + 60, FONT_DEFAULT);
  }
  else spr.drawString("Click: back", cx, y + 46, FONT_DEFAULT);
  if(etmUtc)
  {
    struct tm utc{};
    gmtime_r(&etmUtc, &utc);
    strftime(line, sizeof(line), "%m-%d %H:%M UTC", &utc);
    spr.drawString(line, cx, y + 73, FONT_DEFAULT);
  }
  else if(etmCount) spr.drawString("UTC unknown", cx, y + 73, FONT_DEFAULT);
  if(!etmActive())
  {
    if(etmSelected >= 0) spr.drawString("Click: tune", cx, y + 88, FONT_DEFAULT);
    spr.drawString("Hold: new scan", cx, y + 100, FONT_DEFAULT);
  }
}
