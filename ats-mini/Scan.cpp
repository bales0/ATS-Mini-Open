#include "Common.h"
#include "Utils.h"
#include "Menu.h"
#include "Digital.h"
#include "DxConditions.h"
#include "DxStations.h"
#include "InternetRadio.h"
#include "Themes.h"

#include <ctime>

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
    uint8_t rssi, snr;
    if(!scanMeasure(freq, rssi, snr)) return(false);
    if(!sample(freqToHz(freqFromHz(freq, currentMode), currentMode), rssi, snr, context)) return(false);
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
  int64_t freq = ((int64_t)(centerFreq / step) - SCAN_POINTS / 2) * step;
  const int64_t span = (int64_t)step * (SCAN_POINTS - 1);
  if(freq + span > band->maximumFreq) freq = band->maximumFreq - span;
  if(freq < band->minimumFreq) freq = band->minimumFreq;
  scanStartFreq = freq;
  const uint32_t end = freq + span > band->maximumFreq ? band->maximumFreq : freq + span;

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

enum class EtmPhase { Idle, Tuning, Settling };
struct EtmPoint {
  uint32_t hz;
  uint8_t rssi, snr;
};

EtmPoint etmPoints[64];
unsigned etmCount = 0;
int etmSelected = -1;
EtmPhase etmPhase = EtmPhase::Idle;
uint32_t etmOriginal, etmFrequency, etmEnd, etmStep, etmStarted, etmPoll;
uint32_t etmLastRedraw;
uint8_t etmBand, etmMode, etmRssi;
bool etmCancel = false;
time_t etmUtc = 0;
const char *etmStatus = "Hold: scan this band";
char etmName[dx::maxTextSize]{};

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
  if(digitalRunning()) return true;
#endif
  return false;
}

void etmTune()
{
  rx.setFrequency(freqFromHz(etmFrequency, etmMode));
  etmStarted = etmPoll = millis();
  etmPhase = EtmPhase::Tuning;
}

void etmFinish(const char *message)
{
  // The receiver's saved frequency and VFO were left intact during measurements.
  // A concurrent remote retune takes precedence over the original dial.
  const bool restored = updateFrequency(currentFrequency, false);
  muteOn(MUTE_TEMP, false);
  etmPhase = EtmPhase::Idle;
  etmStatus = restored ? message : "Restore error";
}

void etmStart()
{
  if(etmUnavailable()) { etmStatus = "Receiver busy"; return; }
  if(currentMode != AM && currentMode != FM) { etmStatus = "Select AM or FM"; return; }
  const auto *band = getCurrentBand();
  const uint32_t unit = currentMode == FM ? 10000 : 1000;
  etmStep = getCurrentStep()->step;
  if(etmStep < unit) etmStep = unit;
  etmStep = (etmStep + unit - 1) / unit * unit;
  const uint32_t interval = (band->maximumFreq - band->minimumFreq + 1023) / 1024;
  const uint32_t minimumStep = (interval + unit - 1) / unit * unit;
  if(etmStep < minimumStep) etmStep = minimumStep;
  etmFrequency = (band->minimumFreq + unit - 1) / unit * unit;
  etmEnd = band->maximumFreq;
  if(etmFrequency > etmEnd) { etmStatus = "Invalid band"; return; }
  etmCount = 0;
  etmSelected = -1;
  etmCancel = false;
  etmBand = bandIdx;
  etmMode = currentMode;
  etmOriginal = currentFrequency;
  etmUtc = clockAvailable() ? time(nullptr) : 0;
  etmRssi = currentSquelch[currentMode] > 12 ? currentSquelch[currentMode] : 12;
  etmStatus = "Scanning";
  muteOn(MUTE_TEMP, true);
  etmTune();
}

} // namespace

bool etmActive() { return etmPhase != EtmPhase::Idle; }
unsigned etmLastCount(uint32_t &utc)
{
  utc = etmUtc;
  return etmCount;
}

bool etmTick()
{
  if(!etmActive()) return false;
  if(etmCancel || currentCmd != CMD_ETM || currentFrequency != etmOriginal ||
     bandIdx != etmBand || currentMode != etmMode || sleepOn() || etmUnavailable())
  {
    etmFinish("Scan cancelled");
    return true;
  }
  const uint32_t now = millis();
  if(etmPhase == EtmPhase::Tuning)
  {
    if(now - etmStarted >= TUNE_TIMEOUT_MS)
    {
      etmFinish("Tune timeout");
      return true;
    }
    if(now - etmPoll < TUNE_POLL_INTERVAL_MS) return false;
    etmPoll = now;
    if(!rx.pollTuneStatus()) return false;
    etmPhase = EtmPhase::Settling;
    return false;
  }
  if(now - etmPoll < 25) return false;
  if(rx.getCurrentFrequency() != freqFromHz(etmFrequency, etmMode))
  {
    etmFinish("Tune mismatch");
    return true;
  }
  rx.getCurrentReceivedSignalQuality();
  const uint8_t level = rx.getCurrentRSSI(), noise = rx.getCurrentSNR();
  if(level >= etmRssi && noise >= 4) etmPoints[etmCount++] = {etmFrequency, level, noise};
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
  spr.drawString("ETM", cx, y + 10, FONT_SMALL);
  spr.setTextColor(TH.menu_item);
  spr.drawString(etmStatus, cx, y + 28, FONT_DEFAULT);
  char line[35];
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
