#ifdef ATS_ADC1_MOD

#include <Arduino.h>
#include <AtsOpenDsp.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <new>
#include "Common.h"
#include "Digital.h"
#include "DxStations.h"
#include "DxConditions.h"
#include "DxHfActivity.h"
#include "DxLog.h"
#include "DigitalEngine.h"
#include "Menu.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"

namespace {

using digital::Mode;
using digital::State;
int activityMode(Mode mode)
{
  switch(mode) {
    case Mode::Ft8: return 0;
    case Mode::Ft4: return 1;
    case Mode::Ft2: return 2;
    case Mode::Wspr: return 3;
    case Mode::Js8: return 4;
    default: return -1;
  }
}
digital::Config settings;
bool czech = false;
bool setupMenu = false;
bool editing = false;
bool monochrome = false;
bool cwBrowse = false;
int option = 0;
int row = 0;
unsigned rfDepth = 0;
Mode watchMode = Mode::Back;
uint32_t watchDial;
dx::Location dxHome;
enum class StationView { Waterfall, List, Radar, World };
StationView stationView = StationView::Waterfall;
int visibleHistoryCount;
dx::MapView stationMap;

std::atomic<bool> faxAutoOffset{true};
auto faxPolarity = wefaxTuning::Polarity::Auto;
std::mutex faxTuneMutex;
WefaxTuneStatus faxTune;
wefaxTuning::Dial faxOriginal;

void loadFaxTuning()
{
  static bool loaded = false;
  if(loaded) return;
  loaded = true;
  Preferences settings;
  if(!settings.begin("wefax", true, STORAGE_PARTITION)) return;
  faxAutoOffset = settings.getBool("autoOffset", true);
  const auto polarity = settings.getUChar("polarity", 0);
  if(polarity <= uint8_t(wefaxTuning::Polarity::Reverse)) faxPolarity = wefaxTuning::Polarity(polarity);
}

void publishFaxTune(const WefaxTuneStatus &status)
{
  const std::lock_guard<std::mutex> lock(faxTuneMutex);
  faxTune = status;
}

bool restoreFaxTune()
{
  // The receiver thread is the sole writer; web diagnostics take a locked copy.
  auto tune = faxTune;
  if(tune.state != WefaxTuneState::Active) return tune.state != WefaxTuneState::RestoreFailed;
  const auto original = faxOriginal;
  faxOriginal = {};
  if(original.hz && !applyWefaxDial(original, original.gridKhz != tune.dial.gridKhz)) {
    tune.state = WefaxTuneState::RestoreFailed;
    tune.dial = {};
    publishFaxTune(tune);
    return false;
  }
  publishFaxTune({});
  return true;
}

bool prepareFaxTune(digital::Config &active)
{
  loadFaxTuning();
  const int sideband = currentMode == USB ? 1 : currentMode == LSB ? -1 : 0;
  active.faxReverse = wefaxTuning::reverse(faxPolarity, sideband);
  WefaxTuneStatus tune{WefaxTuneState::Active, currentFrequency, {}, sideband, faxAutoOffset, active.faxReverse};
  if(!faxAutoOffset) {
    tune.dial.hz = currentFrequency;
  } else if(!sideband) {
    tune.state = WefaxTuneState::NeedsSsb;
  } else {
    const auto *band = getCurrentBand();
    const int calibration = sideband > 0 ? band->usbCal : band->lsbCal;
    const auto original = wefaxTuning::plan(currentFrequency, band->minimumFreq, band->maximumFreq, calibration, sideband, false);
    const auto target = wefaxTuning::plan(currentFrequency, band->minimumFreq, band->maximumFreq, calibration, sideband, true);
    if(!original.hz || !target.hz) tune.state = WefaxTuneState::OutOfBand;
    else if(!applyWefaxDial(target, target.gridKhz != original.gridKhz)) {
      const bool restored = applyWefaxDial(original, true);
      tune.state = restored ? WefaxTuneState::TuneFailed : WefaxTuneState::RestoreFailed;
      if(restored) tune.dial = original;
    } else {
      faxOriginal = original;
      tune.dial = target;
    }
  }
  publishFaxTune(tune);
  if(tune.state != WefaxTuneState::Active) return false;
  digital::setDial(tune.dial.hz, sideband);
  return true;
}

constexpr int FaxOffsetField = 20;
constexpr int TimeSyncField = 21;
constexpr int DepthField = 22;
constexpr int SstvFormatField = 23;
constexpr int SstvAfcField = 24;
constexpr int SstvRepairField = 25;
constexpr int FaxRepairField = 26;
constexpr int DwdShiftField = 27;
constexpr int HellToneField = 28;
constexpr int FramedToneField = 29;
constexpr int Js8RateField = 30;
constexpr int KeyboardPolarityField = 31;
constexpr int Js8CompressionField = 32;
constexpr int CwRepairField = 33;
constexpr int FaxHorizontalField = 34;
constexpr int LastField = FaxHorizontalField;
constexpr const char *js8Rates[] = {"Normal", "Slow", "Fast", "JS8 40"};
constexpr unsigned faxRates[] = {0, 60, 90, 100, 120, 180, 240};
constexpr int sstvFormats[] = {ats::SstvNoMidFrame, ats::SstvAutoMidFrame, 8, 12, 44, 40, 60, 56, 95, 96, 94};
constexpr int ChartX = 8;
constexpr int ChartY = 37;
constexpr int ChartWidth = digital::SpectrumBins * 2;

const char *tr(const char *en, const char *cs) { return czech ? cs : en; }

const char *modeName(Mode mode) {
  switch(mode) {
    case Mode::Spectrum: return tr("Spectrum", "Spektrum");
    case Mode::Ft8: return "FT8";
    case Mode::Ft4: return "FT4";
    case Mode::Ft2: return "FT2";
    case Mode::Cw: return "CW";
    case Mode::Rtty: return "RTTY";
    case Mode::RttyDwd: return "RTTY DWD";
    case Mode::Navtex: return "NAVTEX";
    case Mode::Psk31: return "PSK31";
    case Mode::Psk63: return "PSK63";
    case Mode::Psk125: return "PSK125";
    case Mode::Psk250: return "PSK250";
    case Mode::Dtmf: return "DTMF";
    case Mode::Sstv: return "SSTV";
    case Mode::Wefax: return "WEFAX";
    case Mode::Wspr: return "WSPR";
    case Mode::FeldHell: return "Feld Hell";
    case Mode::Packet1200: return "Packet/APRS";
    case Mode::Js8: return "JS8";
    case Mode::Jt9: return "JT9A";
    case Mode::Jt65A: return "JT65A";
    case Mode::Jt65B: return "JT65B";
    case Mode::Fst4: return "FST4-60";
    case Mode::Fst4w: return "FST4W-120";
    case Mode::Mfsk16: return "MFSK16";
    case Mode::Olivia: return "Olivia 32/1000";
    case Mode::Domino11: return "DominoEX 11";
    case Mode::Domino16: return "DominoEX 16";
    case Mode::Mt63Short: return "MT63-1000S";
    case Mode::Mt63Long: return "MT63-1000L";
    case Mode::Jtty: return "JTTY 3.2 RC1";
    case Mode::Back: return tr("Back", "Zpet");
  }
  return "";
}

const char *stateName(State state) {
  switch(state) {
    case State::Idle: return tr("Ready", "Pripraveno");
    case State::Starting: return tr("Starting ADC", "Start ADC");
    case State::Receiving: return tr("Receiving", "Prijem");
    case State::WaitingUtc: return tr("Set UTC / Wi-Fi time", "Nastavte cas UTC");
    case State::Gap: return tr("Audio gap", "Vypadek audia");
    case State::Busy: return tr("Decoder backlog", "Dekoder nestiha");
    case State::Error: return tr("ADC/DSP error", "Chyba ADC/DSP");
  }
  return "";
}

void drawText(const char *text, int x, int y, const lgfx::IFont *font = FONT_SMALL) {
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TFT_WHITE, TH.bg);
  spr.drawString(text, x, y, font);
}

void drawSignal(digital::Signal signal, int x, int y) {
  using digital::Signal;
  const char *label = tr("Seeking signal", "Hledam signal");
  switch(signal) {
    case Signal::Tone: label = tr("CW tone", "Ton CW"); break;
    case Signal::Carrier: label = tr("PSK carrier", "Nosna PSK"); break;
    case Signal::Fsk: label = tr("FSK tones", "Tony FSK"); break;
    case Signal::Data: label = tr("Data decoded", "Data prijata"); break;
    case Signal::Sync: label = settings.mode == Mode::Cw ? tr("CW lock", "CW zamek")
                                                        : tr("FT sync", "FT synchronizace"); break;
    case Signal::Vis: label = tr("VIS received", "VIS prijat"); break;
    case Signal::Phasing: label = tr("Fax phasing", "Fazovani faxu"); break;
    case Signal::Apt: label = tr("Fax APT start", "Start APT faxu"); break;
    case Signal::Video: label = tr("Image signal", "Obrazovy signal"); break;
    case Signal::WsprSync: label = tr("WSPR sync", "WSPR synchronizace"); break;
    case Signal::PacketSync: label = tr("AX.25 sync", "AX.25 synchronizace"); break;
    case Signal::FramedSync: label = tr("Frame sync", "Synchr. ramce"); break;
    case Signal::HellTiming: label = tr("Hell timing", "Casovani Hell"); break;
    case Signal::None: break;
  }
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(signal >= Signal::WsprSync ? TFT_GREEN :
                   signal != Signal::None ? TFT_YELLOW : TFT_WHITE, TH.bg);
  spr.drawString(label, x, y, FONT_DEFAULT);
}

const char *fieldName(int index) {
  switch(index) {
    case 0: return tr("Language", "Jazyk");
    case 1: return tr("CW tone", "Ton CW");
    case 2: return tr("CW speed", "Rychlost CW");
    case 3: return tr("PSK tone", "Ton PSK");
    case 4: return "RTTY mark";
    case 5: return tr("RTTY baud", "RTTY rychlost");
    case 6: return tr("RTTY polarity", "RTTY polarita");
    case 7: return tr("RTTY shift", "RTTY zdvih");
    case 8: return "RTTY AFC";
    case 9: return tr("Waterfall palette", "Paleta waterfallu");
    case 10: return tr("Waterfall rate", "Rychlost waterfallu");
    case 11: return tr("Waterfall range", "Rozsah waterfallu");
    case 12: return tr("NAVTEX mark", "Ton NAVTEX");
    case 13: return tr("NAVTEX polarity", "NAVTEX polarita");
    case 14: return tr("NAVTEX station", "NAVTEX stanice");
    case 15: return tr("NAVTEX subject", "NAVTEX typ");
    case 16: return tr("WEFAX line rate", "WEFAX radky/min");
    case 17: return tr("WEFAX start", "WEFAX zacatek");
    case 18: return tr("WEFAX polarity", "WEFAX polarita");
    case 19: return tr("WEFAX slant", "WEFAX sklon");
    case TimeSyncField: return tr("Time sync", "Synchronizace casu");
    case DepthField: return tr("FT decode depth", "FT hloubka analyzy");
    case CwRepairField: return tr("CW decode depth", "CW hloubka analyzy");
    case SstvFormatField: return tr("SSTV without VIS", "SSTV bez VIS");
    case SstvAfcField: return "SSTV AFC";
    case SstvRepairField: return tr("SSTV row repair", "SSTV oprava radku");
    case FaxRepairField: return tr("WEFAX row repair", "WEFAX oprava radku");
    case FaxOffsetField: return tr("WEFAX Auto offset", "WEFAX auto posun");
    case FaxHorizontalField: return tr("WEFAX horizontal", "WEFAX posun obrazu");
    case DwdShiftField: return tr("DWD shift", "DWD zdvih");
    case HellToneField: return tr("Feld Hell tone", "Ton Feld Hell");
    case FramedToneField: return tr("Receive audio center", "Audio stred prijmu");
    case Js8RateField: return tr("JS8 speed", "Rychlost JS8");
    case KeyboardPolarityField: return tr("MFSK polarity", "Polarita MFSK");
    case Js8CompressionField: return tr("Compressed JS8", "Komprimovane JS8");
  }
  return "";
}

void fieldValue(int index, char *out, size_t size) {
  constexpr const char *bauds[] = {"45.45", "50", "75", "100"};
  constexpr const char *syncModes[] = {"AUTO", "SIGNAL", "UTC"};
  constexpr const char *depths[] = {"FAST", "NORMAL", "DEEP", "AUTO DEEP"};
  switch(index) {
    case 0: snprintf(out, size, "%s", czech ? "CZ" : "EN"); break;
    case 1: {
      const auto tone = settings.cwRepair && settings.cwDeepTone != UINT16_MAX ? settings.cwDeepTone : settings.cwTone;
      if(tone) snprintf(out, size, "%u Hz", tone);
      else snprintf(out, size, "%s", settings.cwRepair ? (settings.cwDeepMulti ? "Auto x3 DEEP" : "Auto x1 DEEP") :
                    settings.cwMulti ? "Auto x3" : "Auto x1");
      break;
    }
    case 2: if(settings.cwWpm) snprintf(out, size, "%u WPM", settings.cwWpm); else snprintf(out, size, "Auto"); break;
    case 3: snprintf(out, size, "%u Hz", settings.pskTone); break;
    case 4: snprintf(out, size, "%u Hz", settings.mark); break;
    case 5: snprintf(out, size, "%s Bd", bauds[settings.baud]); break;
    case 6: snprintf(out, size, "%s", settings.reverse ? tr("Reverse", "Obracena") : tr("Normal", "Normalni")); break;
    case 7: snprintf(out, size, "%u Hz", settings.shift); break;
    case 8: snprintf(out, size, "%u Hz", settings.afc); break;
    case 9: snprintf(out, size, "%s", monochrome ? tr("Gray", "Seda") : tr("Color", "Barva")); break;
    case 10: snprintf(out, size, "%u / s", settings.waterfallRate); break;
    case 11: snprintf(out, size, "%u dB", settings.waterfallRange); break;
    case 12: snprintf(out, size, "%u Hz", settings.navtexMark); break;
    case 13:
      snprintf(out, size, "%s", settings.navtexReverse ? tr("Reverse", "Obracena") : tr("Normal", "Normalni"));
      break;
    case 14:
    case 15: {
      const char filter = index == 14 ? settings.navtexStation : settings.navtexSubject;
      if(filter) snprintf(out, size, "%c", filter);
      else snprintf(out, size, "%s", tr("All", "Vse"));
      break;
    }
    case 16:
      if(settings.faxLpm) snprintf(out, size, "%u LPM", settings.faxLpm);
      else snprintf(out, size, "%s", settings.faxRepair && settings.faxAutoPhase ? "AUTO" : "120 (NORMAL)");
      break;
    case 17: snprintf(out, size, "%s", settings.faxAutoPhase ? tr("Phasing", "Fazovani") : tr("Manual", "Rucne")); break;
    case 18: snprintf(out, size, "%s", faxPolarity == wefaxTuning::Polarity::Auto ? "Auto" :
      faxPolarity == wefaxTuning::Polarity::Reverse ? tr("Reverse", "Obracena") : tr("Normal", "Normalni")); break;
    case FaxOffsetField: snprintf(out, size, "%s", faxAutoOffset ? "ON" : "OFF"); break;
    case FaxHorizontalField: snprintf(out, size, "%+d px", settings.faxHorizontal); break;
    case 19: snprintf(out, size, "%+.1f px", settings.faxSlant * 0.1); break;
    case TimeSyncField: snprintf(out, size, "%s", syncModes[unsigned(settings.timeSync)]); break;
    case DepthField: snprintf(out, size, "%s", depths[unsigned(settings.depth)]); break;
    case CwRepairField: snprintf(out, size, "%s", settings.cwRepair ? "AUTO DEEP" : "NORMAL"); break;
    case SstvFormatField:
      snprintf(out, size, "%s", settings.sstvMidFrameVis == ats::SstvNoMidFrame ? tr("Off", "Vyp") :
               settings.sstvMidFrameVis == ats::SstvAutoMidFrame ? "AUTO" :
               ats::sstvName(settings.sstvMidFrameVis));
      break;
    case SstvAfcField: snprintf(out, size, "%s", settings.sstvAfc ? "AUTO" : tr("Off", "Vyp")); break;
    case SstvRepairField: snprintf(out, size, "%s", settings.sstvRepair ? "AUTO DEEP" : "NORMAL"); break;
    case FaxRepairField: snprintf(out, size, "%s", settings.faxRepair ? "AUTO DEEP" : "NORMAL"); break;
    case DwdShiftField: snprintf(out, size, "%u Hz", settings.dwdShift); break;
    case HellToneField: snprintf(out, size, "%u Hz", settings.hellTone); break;
    case FramedToneField: snprintf(out, size, "%u Hz", settings.framedTone); break;
    case Js8RateField: snprintf(out, size, "%s", js8Rates[settings.js8Rate]); break;
    case KeyboardPolarityField: snprintf(out, size, "%s", settings.keyboardReverse ?
                                        tr("Reverse", "Obracena") : tr("Normal", "Normalni")); break;
    case Js8CompressionField: snprintf(out, size, "%s", settings.expandJs8 ?
                                       tr("Decoded text", "Dekodovany text") : tr("Frame code", "Kod ramce")); break;
  }
}

void adjust(int amount) {
  switch(option) {
    case 0: czech = !czech; break;
    case 1: {
      if(settings.cwRepair) {
        const auto tone = settings.cwDeepTone != UINT16_MAX ? settings.cwDeepTone : settings.cwTone;
        const int low = ats::CwAcquisition::minTone;
        const int high = isSSB() ? std::min(int(getCurrentBandwidth()->hz), ats::CwAcquisition::maxTone) :
                                  ats::CwAcquisition::maxTone;
        const int selection = tone ? (tone - low) / 10 + 2 : settings.cwDeepMulti;
        const int next = std::clamp(selection + amount, 0, 2 + (high - low) / 10);
        settings.cwDeepTone = next >= 2 ? low + 10 * (next - 2) : 0;
        if(next < 2) settings.cwDeepMulti = next == 1;
        break;
      }
      const int low = ats::CwAcquisition::minTone;
      const int high = isSSB() ? std::min(int(getCurrentBandwidth()->hz), ats::CwAcquisition::maxTone) :
                                ats::CwAcquisition::maxTone;
      const int selection = settings.cwTone ? (settings.cwTone - low) / 10 + 2 : !settings.cwMulti;
      const int next = std::clamp(selection + amount, 0, 2 + (high - low) / 10);
      settings.cwTone = next >= 2 ? low + 10 * (next - 2) : 0;
      if(next < 2) settings.cwMulti = next == 0;
      break;
    }
    case 2: {
      const int selection = settings.cwWpm ? settings.cwWpm - 4 : 0;
      const int next = std::clamp(selection + amount, 0, 56);
      settings.cwWpm = next ? next + 4 : 0;
      break;
    }
    case 3: settings.pskTone = std::clamp(settings.pskTone + 10 * amount, 300, 2900); break;
    case 4: settings.mark = std::clamp(settings.mark + 5 * amount, 300, 3000 - int(settings.shift)); break;
    case 5: settings.baud = std::clamp(settings.baud + amount, 0, 3); break;
    case 6: settings.reverse = !settings.reverse; break;
    case 7: settings.shift = std::clamp(settings.shift + 5 * amount, 70, std::min(850, 3000 - int(settings.mark))); break;
    case 8: settings.afc = std::clamp(settings.afc + 5 * amount, 0, 100); break;
    case 9: monochrome = !monochrome; break;
    case 10: settings.waterfallRate = std::clamp(settings.waterfallRate + amount, 4, 12); break;
    case 11: settings.waterfallRange = std::clamp(settings.waterfallRange + 5 * amount, 50, 100); break;
    case 12: settings.navtexMark = std::clamp(settings.navtexMark + 5 * amount, 300, 2900); break;
    case 13: settings.navtexReverse = !settings.navtexReverse; break;
    case 14:
    case 15: {
      char &filter = option == 14 ? settings.navtexStation : settings.navtexSubject;
      const int letter = filter ? filter - 'A' + 1 : 0;
      const int next = std::clamp(letter + amount, 0, 26);
      filter = next ? 'A' + next - 1 : '\0';
      break;
    }
    case 16: {
      const auto index = std::find(std::begin(faxRates), std::end(faxRates), settings.faxLpm) - faxRates;
      settings.faxLpm = faxRates[std::clamp(int(index) + amount, 0, int(std::size(faxRates)) - 1)];
      break;
    }
    case 17: settings.faxAutoPhase = !settings.faxAutoPhase; break;
    case 18: {
      faxPolarity = wefaxTuning::Polarity(std::clamp(int(faxPolarity) + amount, 0, 2));
      Preferences preferences;
      if(preferences.begin("wefax", false, STORAGE_PARTITION)) preferences.putUChar("polarity", uint8_t(faxPolarity));
      break;
    }
    case FaxOffsetField: {
      const bool next = amount > 0;
      if(faxAutoOffset == next) break;
      faxAutoOffset = next;
      Preferences preferences;
      if(preferences.begin("wefax", false, STORAGE_PARTITION)) preferences.putBool("autoOffset", faxAutoOffset);
      break;
    }
    case 19: settings.faxSlant = std::clamp(settings.faxSlant + amount, -40, 40); break;
    case TimeSyncField: settings.timeSync = digital::TimeSync(std::clamp(int(settings.timeSync) + amount, 0, 2)); break;
    case DepthField: {
      constexpr digital::Depth order[] = {digital::Depth::Fast, digital::Depth::Normal,
                                         digital::Depth::AutoDeep, digital::Depth::Deep};
      const auto index = std::find(std::begin(order), std::end(order), settings.depth) - std::begin(order);
      settings.depth = order[std::clamp(int(index) + amount, 0, 3)];
      break;
    }
    case SstvFormatField: {
      constexpr int count = sizeof(sstvFormats) / sizeof(sstvFormats[0]);
      const auto index = std::find(sstvFormats, sstvFormats + count, settings.sstvMidFrameVis) - sstvFormats;
      settings.sstvMidFrameVis = sstvFormats[std::clamp(int(index) + amount, 0, count - 1)];
      break;
    }
    case SstvAfcField: settings.sstvAfc = !settings.sstvAfc; break;
    case SstvRepairField: settings.sstvRepair = !settings.sstvRepair; break;
    case CwRepairField: settings.cwRepair = amount > 0; break;
    case FaxRepairField: settings.faxRepair = !settings.faxRepair; break;
    case FaxHorizontalField: settings.faxHorizontal = std::clamp(int(settings.faxHorizontal) + amount * 4, -288, 288); break;
    case DwdShiftField: settings.dwdShift = settings.dwdShift == 450 ? 85 : 450; break;
    case HellToneField: settings.hellTone = std::clamp(settings.hellTone + 10 * amount, 300, 2900); break;
    case FramedToneField:
      settings.framedTone = std::clamp(settings.framedTone + amount, digital::isMt63(settings.mode) ? 600 : 300, 2700);
      break;
    case Js8RateField: settings.js8Rate = std::clamp(settings.js8Rate + amount, 0, 3); break;
    case KeyboardPolarityField: settings.keyboardReverse = !settings.keyboardReverse; break;
    case Js8CompressionField: settings.expandJs8 = !settings.expandJs8; break;
  }
}

uint16_t intensity(uint8_t value) {
  if(monochrome) return spr.color565(value, value, value);
  return spr.color565(value > 128 ? (value - 128) * 2 : 0, value, value < 128 ? value * 2 : 255);
}

const digital::Result &historyAt(const digital::Snapshot &snapshot, int position) {
  return snapshot.history[(snapshot.head + digital::HistoryRows - 1 - position) % digital::HistoryRows];
}

struct ResultLocation {
  dx::Location point;
  char grid[9]{};
  uint32_t age = 0;
  const char *entity = nullptr;
  unsigned cq = 0, itu = 0;
};

ResultLocation resultLocation(const digital::Snapshot &data, const digital::Result &entry, bool selected)
{
  ResultLocation position{};
  if(dx::locator(entry.grid, position.point)) {
    strlcpy(position.grid, entry.grid, sizeof(position.grid));
    return position;
  }
  const auto utc = uint32_t(entry.utcUs / 1000000);
  if(utc && entry.sender[0]) {
    const digital::Result *prior = nullptr;
    for(unsigned i = 0; i < data.count; ++i) {
      const auto &candidate = historyAt(data, i);
      if(candidate.utcUs && candidate.utcUs < entry.utcUs &&
         entry.utcUs - candidate.utcUs <= 86400 * 1000000LL &&
         (!prior || candidate.utcUs > prior->utcUs) &&
         !strcmp(candidate.sender, entry.sender) && dx::locator(candidate.grid, position.point))
        prior = &candidate;
    }
    if(prior) {
      strlcpy(position.grid, prior->grid, sizeof(position.grid));
      position.age = std::max<uint32_t>(1, (entry.utcUs - prior->utcUs) / 1000000);
      return position;
    }
  }
  if(entry.sender[0] && dx::heardLocator(entry.sender, utc, position.grid, position.age) &&
     dx::locator(position.grid, position.point)) return position;
  if(!selected || !entry.sender[0]) return position;
  static char lastCall[sizeof(entry.sender)]{};
  static dx::Entity entity{};
  static uint32_t lastLookup;
  if(strcmp(lastCall, entry.sender) || millis() - lastLookup >= 10000) {
    strlcpy(lastCall, entry.sender, sizeof(lastCall));
    lastLookup = millis();
    entity = {};
    char call[sizeof(lastCall)];
    strlcpy(call, lastCall, sizeof(call));
    if(char *ssid = strchr(call, '-')) *ssid = 0;
    if(!dx::callsignEntity(call, entity)) entity = {};
  }
  if(entity.name[0]) {
    position.point = entity.point;
    position.entity = entity.name;
    position.cq = entity.cq;
    position.itu = entity.itu;
  }
  return position;
}

void locationLabel(char *text, size_t size, const ResultLocation &position)
{
  if(position.entity) snprintf(text, size, "CTY ~%.17s CQ%u ITU%u", position.entity, position.cq, position.itu);
  else if(position.age) snprintf(text, size, "%s %s %lu min", position.grid, tr("heard", "prijato"),
                                (unsigned long)(position.age / 60));
  else if(position.grid[0]) snprintf(text, size, "%s %s", position.grid, tr("grid centre", "stred lokatoru"));
  else strlcpy(text, tr("No coordinates", "Bez souradnic"), size);
}

void drawResults(const digital::Snapshot &data) {
  if(settings.mode != data.mode) return;
  const bool cw = data.mode == Mode::Cw;
  if(cw && settings.cwMultiple()) {
    constexpr uint16_t colors[] = {TFT_YELLOW, TFT_CYAN, TFT_PINK};
    spr.setTextDatum(TL_DATUM);
    for(unsigned i = 0; i < data.cwChannels.size(); ++i) {
      const auto &lane = data.cwChannels[i];
      const digital::Result *entry = nullptr;
      for(int j = row; j < data.count && !entry; ++j) {
        const auto &candidate = historyAt(data, j);
        if(candidate.cwChannel == i + 1 && (row > 0 || !data.cwAcquireAvailable ||
                                            candidate.cwChannelGeneration == lane.generation)) entry = &candidate;
      }
      if(lane.toneHz > 0) {
        const int marker = ChartX + lroundf(lane.toneHz * 2 / digital::SpectrumBinHz);
        if(marker >= ChartX && marker < ChartX + ChartWidth)
          spr.drawFastVLine(marker, ChartY, lane.sync == ats::CwSync::Acquiring ? 8 : 20, colors[i]);
      }
      const bool showingHistory = row > 0;
      const float hz = entry && (showingHistory || !lane.toneHz) ? entry->hz : lane.toneHz;
      const float wpm = entry && (showingHistory || !lane.toneHz) ? entry->metric : lane.wpm;
      char label[22], line[65];
      if(hz && wpm) {
        if(settings.cwDeepMultiple() && lane.quality > 0 && !lane.recovered && !showingHistory)
          snprintf(label, sizeof(label), "%.0fHz %.0f Q%.1f", hz, wpm, lane.quality);
        else snprintf(label, sizeof(label), "%.0fHz %.0f%s", hz, wpm,
                      lane.recovered ? " D" : lane.sync == ats::CwSync::Holdover ? " ~" : "");
      }
      else if(hz) snprintf(label, sizeof(label), "%.0fHz", hz);
      else snprintf(label, sizeof(label), "%s", tr("Search", "Hledani"));
      const bool sameTone = showingHistory || !lane.toneHz || (entry && fabsf(entry->hz - lane.toneHz) < 55);
      const char *text = entry && sameTone ? entry->text : "";
      const size_t length = strlen(text);
      if(length > 34) text += length - 34;
      snprintf(line, sizeof(line), "%u  %-12s  %s", i + 1, label, text);
      spr.setTextColor(colors[i]);
      spr.drawString(line, ChartX, 109 + 13 * i, FONT_DEFAULT);
    }
    return;
  }
  if(cw) {
    const char *state = data.cwSync == ats::CwSync::Acquiring ? tr("Tone", "Ton") :
                        data.cwSync == ats::CwSync::Locked ? tr("CW lock", "CW zamek") :
                        data.cwSync == ats::CwSync::Holdover ? tr("CW gap", "CW mezera") : tr("Search", "Hledani");
    char rate[14] = "-- WPM";
    if(data.cwWpm > 0) snprintf(rate, sizeof(rate), "%.0f WPM", data.cwWpm);
    char meta[54];
    if(settings.cwRepair && !data.cwToneHz && data.cwAcquireTone > 0) {
      snprintf(meta, sizeof(meta), "DEEP %.0f Hz %.0f WPM", data.cwAcquireTone, data.cwAcquireWpm);
      const int marker = ChartX + lroundf(data.cwAcquireTone * 2 / digital::SpectrumBinHz);
      spr.drawFastVLine(marker, ChartY, 20, TFT_YELLOW);
    } else if(data.cwToneHz > 0) {
      snprintf(meta, sizeof(meta), "%s %.0f Hz %s Q %.2f", state, data.cwToneHz, rate, data.cwQuality);
      const int marker = ChartX + lroundf(data.cwToneHz * 2 / digital::SpectrumBinHz);
      spr.drawFastVLine(marker, ChartY, 20, TFT_YELLOW);
    } else snprintf(meta, sizeof(meta), "%s %s", state, rate);
    drawText(meta, ChartX, 107, FONT_DEFAULT);
  }
  if(!data.count) return;
  const bool ft = digital::isFt(data.mode);
  const int selected = std::min(row, int(data.count) - 1);
  const auto &active = historyAt(data, selected);
  char meta[65];
  if(ft) {
    char snr[16] = "SNR --";
    if(isfinite(active.snrDb)) snprintf(snr, sizeof(snr), "SNR~%+.0f", active.snrDb);
    if(active.utcUs) {
      const time_t stamp = active.utcUs / 1000000;
      tm utc{};
      gmtime_r(&stamp, &utc);
      snprintf(meta, sizeof(meta), "%02d:%02d:%02dZ %.0f Hz DT~%+.2fs %s", utc.tm_hour, utc.tm_min,
               utc.tm_sec, active.hz, active.dt, snr);
    } else {
      snprintf(meta, sizeof(meta), "%s %.0f Hz %s", tr("Signal", "Signal"), active.hz, snr);
    }
  } else if(data.mode == Mode::Wspr) {
    if(active.utcUs) {
      const time_t stamp = active.utcUs / 1000000;
      tm utc{};
      gmtime_r(&stamp, &utc);
      snprintf(meta, sizeof(meta), "%02d:%02dZ %.1f Hz %+.1f Hz", utc.tm_hour, utc.tm_min, active.hz, active.driftHz);
    } else {
      snprintf(meta, sizeof(meta), "%s %.1f Hz %+.1f Hz", tr("Signal", "Signal"), active.hz, active.driftHz);
    }
  } else if(data.mode == Mode::Packet1200) {
    snprintf(meta, sizeof(meta), "%s", tr("AX.25 FCS OK   /packets.tsv", "AX.25 FCS OK   /packets.tsv"));
  } else if(digital::isStreamingDecoder(data.mode)) {
    snprintf(meta, sizeof(meta), "%s  %.1f Hz", modeName(data.mode), active.hz);
  } else if(data.mode == Mode::Dtmf) {
    snprintf(meta, sizeof(meta), "%s", tr("Detected keys", "Rozpoznane klavesy"));
  } else if(!cw) {
    snprintf(meta, sizeof(meta), "%.0f Hz  %.2f Bd", active.hz, active.metric);
  }
  if(!cw) drawText(meta, ChartX, 107, FONT_DEFAULT);
  const bool stationDetails = digital::hasStationFields(data.mode);
  for(int i = 0; i < (stationDetails ? 2 : 3) && selected + i < data.count; ++i) {
    const auto &entry = historyAt(data, selected + i);
    char line[51];
    snprintf(line, sizeof(line), "%c %.47s", i == 0 ? '>' : ' ', entry.text);
    drawText(line, ChartX, 119 + 10 * i, FONT_DEFAULT);
  }
  if(stationDetails) {
    const auto position = resultLocation(data, active, true);
    const auto bearing = dx::direction(dxHome, position.point);
    char rf[21] = "";
    if(active.rfHz) snprintf(rf, sizeof(rf), "RF %lu Hz", (unsigned long)active.rfHz);
    if(position.grid[0] && !position.age && std::isfinite(bearing.azimuth))
      snprintf(meta, sizeof(meta), "%s %.0f km %.0f deg  %s", active.grid,
               bearing.kilometres, bearing.azimuth, rf);
    else {
      char label[44];
      locationLabel(label, sizeof(label), position);
      snprintf(meta, sizeof(meta), "%s  %s", label, rf);
    }
    drawText(meta, ChartX, 140, FONT_DEFAULT);
  }
  if(!cw && stationView == StationView::Waterfall && active.hz >= 0 && active.hz < 3000) {
    const int marker = ChartX + lroundf(active.hz * 2 / digital::SpectrumBinHz);
    spr.drawFastVLine(marker, ChartY, 20, TFT_YELLOW);
  }
}

void drawImage(const digital::Snapshot &data) {
  constexpr int ImageY = 26;
  constexpr int InfoX = ChartX + digital::ImagePreviewWidth + 10;
  constexpr unsigned PreviewRows = 128;
  const bool fax = settings.mode == Mode::Wefax;
  const auto image = digital::imageInfo(settings.mode);
  const bool active = digitalRunning();
  const bool currentFrame = image.limit != 0;
  char line[52];
  if(currentFrame) {
    lgfx::rgb565_t pixels[digital::ImagePreviewWidth];
    uint16_t colors[digital::ImagePreviewWidth];
    const unsigned start = fax && image.rows > PreviewRows * 2 ? image.rows - PreviewRows * 2 : 0;
    for(unsigned y = 0; y < PreviewRows && start + y * 2 < image.rows; ++y) {
      if(!digital::imagePreviewRow(settings.mode, image.serial, start + y * 2, colors)) break;
      for(unsigned x = 0; x < digital::ImagePreviewWidth; ++x) pixels[x] = colors[x];
      spr.pushImage(ChartX, ImageY + y, digital::ImagePreviewWidth, 1, pixels);
    }
    if(fax) snprintf(line, sizeof(line), "WEFAX  %u LPM", image.fax.lpm ? image.fax.lpm : settings.faxLpm);
    else snprintf(line, sizeof(line), "%s  VIS %u", ats::sstvName(image.vis), image.vis);
    drawText(line, InfoX, ImageY);
    snprintf(line, sizeof(line), "%u / %u", image.rows, image.limit);
    drawText(line, InfoX, ImageY + 22);
    if(image.cropped) {
      drawText(tr("Row limit reached", "Dosazen limit radku"), InfoX, ImageY + 33, FONT_DEFAULT);
    } else if(!fax && (image.missing || image.uncertain || image.repaired)) {
      snprintf(line, sizeof(line), "%s %u  %s %u  %s %u",
               tr("Miss", "Chybi"), image.missing, tr("Weak", "Nejist"), image.uncertain,
               tr("Fixed", "Opr"), image.repaired);
      drawText(line, InfoX, ImageY + 33, FONT_DEFAULT);
    } else if(image.partial) {
      if(image.missing)
        snprintf(line, sizeof(line), "%s %u", tr("Missing rows:", "Chybi radku:"), image.missing);
      else snprintf(line, sizeof(line), "%s", tr("Partial image", "Castecny snimek"));
      drawText(line, InfoX, ImageY + 33, FONT_DEFAULT);
    } else if(image.repaired) {
      snprintf(line, sizeof(line), "%s %u", tr("Repaired", "Opraveno"), image.repaired);
      drawText(line, InfoX, ImageY + 33, FONT_DEFAULT);
    }
    if(image.complete || (image.interrupted && image.rows))
      drawText(fax ? "BMP: /wefax.bmp" : "BMP: /sstv.bmp", InfoX, ImageY + 47, FONT_DEFAULT);
    else if(image.interrupted) drawText(tr("Image interrupted", "Snimek prerusen"), InfoX, ImageY + 43, FONT_DEFAULT);
    if(active) drawSignal(data.signal, InfoX, ImageY + 11);
  } else {
    const char *waiting = fax ? (settings.faxAutoPhase ? tr("Waiting for phasing", "Cekam na fazovani")
                                                     : tr("Starting WEFAX", "Spoustim WEFAX"))
                              : settings.sstvMidFrameVis == ats::SstvNoMidFrame ? tr("Waiting for VIS", "Cekam na VIS") :
                                tr("Looking for sync", "Hledam synchronizaci");
    const char *status = data.state == State::Error && data.mode == settings.mode ? stateName(data.state) :
                         active ? waiting : tr("Click to start", "Kliknutim spustit");
    if(active && data.signal != digital::Signal::None) drawSignal(data.signal, ChartX, ImageY + 11);
    else drawText(status, ChartX, ImageY + 11);
  }
  if(active) {
    if(!fax) {
      const char *depth = image.deepActive ? "AUTO DEEP" : settings.sstvRepair ? "NORMAL (PSRAM)" : "NORMAL";
      if(settings.sstvAfc) snprintf(line, sizeof(line), "%s  %+d Hz", depth, image.afcHz);
      else snprintf(line, sizeof(line), "%s", depth);
      if(image.grayscale) {
        const auto length = strlen(line);
        snprintf(line + length, sizeof(line) - length, " %s", tr("Gray", "Seda"));
      }
      drawText(line, InfoX, ImageY + 55, FONT_DEFAULT);
    }
    snprintf(line, sizeof(line), "%.0f dBFS  ADC %lu  DSP %lu", data.rmsDbfs,
             (unsigned long)data.adcDiscontinuities, (unsigned long)data.decoderDrops);
    drawText(line, InfoX, ImageY + 65, FONT_DEFAULT);
    drawText(fax ? tr("Click: save and stop   Short: mute", "Klik: ulozit a stop   Kratky: ztlumit")
                 : tr("Click: stop   Short: mute", "Klik: stop   Kratky: ztlumit"), ChartX, 160, FONT_DEFAULT);
  } else {
    drawText(tr("Click: start   Hold: settings", "Klik: start   Drzet: nastaveni"), ChartX, 160, FONT_DEFAULT);
  }
  if(fax) {
    if(active) {
      static constexpr const char *locks[] = {"SEARCH", "CANDIDATE", "LOCK", "HOLDOVER", "END"};
      if(settings.faxRepair && !image.fax.deepAvailable && settings.faxAutoPhase)
        snprintf(line, sizeof(line), "NORMAL (PSRAM)");
      else snprintf(line, sizeof(line), "%s%s %+d Hz %u%%", locks[unsigned(image.fax.lock)], image.fax.iq ? " IQ" : "",
                    image.fax.afcHz, image.fax.confidence);
      drawText(line, InfoX, ImageY + 55, FONT_DEFAULT);
      if(image.fax.midFrame) drawText(tr("Phase uncertain", "Faze nejista"), InfoX, ImageY + 73, FONT_DEFAULT);
    }
    const auto tune = digitalWefaxTuneStatus();
    const uint32_t nominal = tune.nominalHz ? tune.nominalHz : currentFrequency;
    snprintf(line, sizeof(line), "RF %lu.%03lu kHz", (unsigned long)(nominal / 1000), (unsigned long)(nominal % 1000));
    drawText(line, InfoX, ImageY + 81, FONT_DEFAULT);
    if(tune.state == WefaxTuneState::Active) {
      snprintf(line, sizeof(line), "%s %lu.%03lu kHz", tune.sideband > 0 ? "USB" : tune.sideband < 0 ? "LSB" : "Dial",
               (unsigned long)(tune.dial.hz / 1000), (unsigned long)(tune.dial.hz % 1000));
      drawText(line, InfoX, ImageY + 93, FONT_DEFAULT);
      drawText(tune.reverse ? tr("Reverse polarity", "Obracena polarita") : tr("Normal polarity", "Normalni polarita"),
               InfoX, ImageY + 105, FONT_DEFAULT);
    } else {
      const char *status = tune.state == WefaxTuneState::RestoreFailed ? tr("Restore failed", "Navrat selhal") :
                           tune.state == WefaxTuneState::TuneFailed ? tr("Tuning failed", "Ladeni selhalo") :
                           tune.state == WefaxTuneState::OutOfBand ? tr("Offset outside band", "Posun mimo pasmo") :
                           faxAutoOffset && !isSSB() ? tr("Select USB or LSB", "Zvolte USB nebo LSB") :
                           faxAutoOffset ? "Auto offset ON" : "Auto offset OFF";
      drawText(status, InfoX, ImageY + 93, FONT_DEFAULT);
    }
  }
}

void drawHell(const digital::Snapshot &data) {
  constexpr unsigned scale = 2;
  constexpr unsigned width = digital::HellWidth / scale;
  constexpr int top = 52;
  constexpr unsigned height = 2 * ats::HellRows;
  static std::array<uint8_t, width * ats::HellRows> columns;
  const bool active = digitalRunning();
  char line[48];
  if(active) {
    drawText(stateName(data.state), ChartX, 24, FONT_DEFAULT);
    drawSignal(data.signal, 214, 24);
  } else {
    drawText(data.state == State::Error ? stateName(data.state) :
             tr("Turn to select decoder or Back", "Otacenim vyberte dekoder nebo Zpet"), ChartX, 24, FONT_DEFAULT);
  }
  snprintf(line, sizeof(line), "%u Hz", settings.hellTone);
  drawText(line, ChartX, 39, FONT_DEFAULT);

  const unsigned count = digital::hellPreview(columns.data(), width);
  spr.fillRect(ChartX, top, width * scale, height * scale, TFT_WHITE);
  for(unsigned x = 0; x < count; ++x) {
    for(unsigned y = 0; y < ats::HellRows; ++y) {
      const auto gray = columns[x * ats::HellRows + y];
      if(gray == 255) continue;
      const auto color = spr.color565(gray, gray, gray);
      spr.fillRect(ChartX + x * scale, top + y * scale, scale, scale, color);
      spr.fillRect(ChartX + x * scale, top + (y + ats::HellRows) * scale, scale, scale, color);
    }
  }
  if(count) drawText("/hell.bmp", ChartX, top + height * scale + 8, FONT_DEFAULT);
  drawText(active ? tr("Click: stop    Short: mute", "Klik: stop    Kratky: ztlumit") :
                    tr("Click: start    Hold: settings", "Klik: start    Drzet: nastaveni"), ChartX, 155, FONT_DEFAULT);
}

void drawSetup() {
  char line[56];
  const int first = std::clamp(option - 4, 0, LastField - 6);
  for(int i = first; i <= first + 6; ++i) {
    char value[22];
    fieldValue(i, value, sizeof(value));
    snprintf(line, sizeof(line), "%c %-21s %s", i == option ? (editing ? '*' : '>') : ' ',
             fieldName(i), value);
    drawText(line, ChartX, 30 + (i - first) * 16);
  }
  drawText(tr("Click: edit/apply   Short: back", "Klik: upravit/ulozit   Kratky: zpet"), ChartX, 152);
}

void openSetup() {
  loadFaxTuning();
  setupMenu = true;
  editing = false;
  option = digital::usesTimeSync(settings.mode) ? TimeSyncField :
           settings.mode == Mode::Cw ? CwRepairField :
           settings.mode == Mode::Js8 ? Js8RateField : digital::isTunedDecoder(settings.mode) ? FramedToneField :
           settings.mode == Mode::FeldHell ? HellToneField :
           settings.mode == Mode::Sstv ? SstvFormatField : settings.mode == Mode::Wefax ? FaxOffsetField : 0;
}

} // namespace

bool digitalRunning() { return digital::running(); }
WefaxTuneStatus digitalWefaxTuneStatus() {
  const std::lock_guard<std::mutex> lock(faxTuneMutex);
  auto status = faxTune;
  if(status.state == WefaxTuneState::Idle) status.automatic = faxAutoOffset;
  return status;
}
bool digitalBeforeTune() {
  if(faxTune.state == WefaxTuneState::Active) digitalStop();
  return faxTune.state != WefaxTuneState::RestoreFailed;
}
void digitalTuneRecovered() {
  if(faxTune.state != WefaxTuneState::Idle) publishFaxTune({});
}
bool digitalCzech() { return czech; }
void digitalDiscontinuity() { digital::invalidate(); }
void digitalSetRfBusy(bool busy) {
  if(busy) ++rfDepth;
  else if(rfDepth) --rfDepth;
  if(!rfDepth) {
    digital::setDial(currentFrequency, currentMode == USB ? 1 : currentMode == LSB ? -1 : 0);
    const auto upper = isSSB() ? std::min(unsigned(getCurrentBandwidth()->hz), unsigned(ats::CwAcquisition::maxTone)) :
                                unsigned(ats::CwAcquisition::maxTone);
    digital::setCwUpper(upper);
  }
  digital::setRfBusy(rfDepth != 0);
}

void digitalStop() {
  digital::stop();
  receiverCaptureAudio(false);
  restoreFaxTune();
}

bool digitalWatchStart(uint8_t decoder, uint32_t hz)
{
  if(decoder < 1 || decoder > 3 || !usesAdc1Audio() || rfDepth || !digital::idle() ||
     !clockGetDate(nullptr, nullptr, nullptr, nullptr)) return false;
  if(!restoreFaxTune()) return false;
  const auto configMode = decoder == 1 ? Mode::Ft8 : decoder == 2 ? Mode::Ft4 : Mode::Wspr;
  auto config = settings;
  config.mode = configMode;
  config.timeSync = digital::TimeSync::Utc;
  config.depth = digital::Depth::Normal;
  dxHome = dx::home();
  digital::setDial(hz, currentMode == LSB ? -1 : 1);
  if(!digital::start(config)) return false;
  watchMode = configMode;
  watchDial = hz;
  receiverCaptureAudio(true);
  return true;
}

void digitalWatchStop()
{
  if(watchMode == Mode::Back) return;
  digitalStop();
  watchMode = Mode::Back;
}

bool digitalWatchIdle() { return digital::idle(); }

bool digitalTick() {
  if(!usesAdc1Audio()) return false;
  loadFaxTuning();
  if(currentCmd != CMD_DIGITAL && watchMode == Mode::Back && digitalRunning()) digitalStop();
  digital::poll(clockAvailable());
  if(!digitalRunning()) {
    receiverCaptureAudio(false);
    restoreFaxTune();
  }
  static uint32_t logAt, logSequence, logOptInSequence;
  static bool autoWasEnabled = false;
  const bool autoEnabled = dx::autoLog();
  if(autoEnabled && !autoWasEnabled) digital::stationResultsSince(logOptInSequence, nullptr, 0);
  autoWasEnabled = autoEnabled;
  const bool dated = clockGetDate(nullptr, nullptr, nullptr, nullptr);
  const uint32_t utc = dated ? time(nullptr) : 0;
  const bool watch = watchMode != Mode::Back;
  dx::hfMonitor(watch ? watchDial : currentFrequency,
                digital::digitalMonitoring() ? activityMode(watch ? watchMode : settings.mode) : -1, utc);
  if(millis() - logAt >= 250) {
    logAt = millis();
    const uint32_t previousSequence = logSequence;
    digital::Result rows[6];
    const unsigned count = digital::stationResultsSince(logSequence, rows, ITEM_COUNT(rows));
    if(count && previousSequence && uint32_t(rows[0].sequence - previousSequence) > 1)
      dx::hfLost(utc);
    for(unsigned i = 0; i < count; ++i) {
      const auto &row = rows[i];
      const auto mode = activityMode(row.mode);
      if(mode >= 0)
        dx::hfNote(mode, row.rfHz, dated ? row.utcUs / 1000000 : 0, row.sender, row.grid, row.snrDb, dxHome);
      dx::noteHeard(uint8_t(row.mode), row.utcUs / 1000000, row.rfHz, row.snrDb, row.sender, row.grid);
      if(autoEnabled && int32_t(row.sequence - logOptInSequence) > 0)
        dx::logDecoded(uint8_t(row.mode), row.utcUs / 1000000, row.rfHz, row.hz, row.snrDb, row.dt,
                 row.sender, row.grid, row.report, dxHome);
    }
  }
  static uint32_t lastDraw;
  static uint32_t lastMapSequence;
  if(currentCmd != CMD_DIGITAL) return false;
  const bool world = stationView == StationView::World;
  const bool ftMap = world && digital::isFt(settings.mode) && digitalRunning();
  const uint32_t now = millis();
  if(now - lastDraw < (world && !ftMap ? 1000 : 180)) return false;
  if(ftMap && lastMapSequence == logSequence && now - lastDraw < 10000) return false;
  lastMapSequence = logSequence;
  lastDraw = now;
  return true;
}

void digitalRotate(int16_t amount) {
  if(digitalRunning()) {
    if(settings.mode == Mode::Cw && !cwBrowse && isSSB()) {
      if(updateFrequency(currentFrequency + int64_t(amount) * 10, false)) {
        clearStationInfo();
        prefsRequestSave(SAVE_CUR_BAND);
      }
    } else if(!digital::isImage(settings.mode)) row = std::clamp(row + amount, 0, std::max(0, visibleHistoryCount - 1));
  } else if(setupMenu && editing) adjust(amount);
  else if(setupMenu) option = std::clamp(option + amount, 0, LastField);
  else {
    const int modes = int(Mode::Back) + 1;
    settings.mode = Mode(((int(settings.mode) + amount) % modes + modes) % modes);
  }
}

bool digitalAdjustMap(int16_t amount) {
  if(stationView != StationView::World) return false;
  stationMap.adjust(amount);
  return true;
}

bool digitalClick(bool shortPress) {
  if(!usesAdc1Audio()) return false;
  if(digitalRunning()) {
    if(shortPress) {
      if(stationView == StationView::World) stationMap.nextControl();
      else muteOn(MUTE_MAIN, !muteOn(MUTE_MAIN));
    }
    else {
      if(settings.mode == Mode::Wefax) digital::finishWefax();
      digitalStop();
    }
  } else if(setupMenu) {
    if(shortPress) setupMenu = editing = false;
    else editing = !editing;
  } else if(shortPress) openSetup();
  else if(settings.mode == Mode::Back) currentCmd = CMD_NONE;
  else if(!rfDepth && !dx::conditionsBusy() && !etmActive()) {
    // APT can end on the decoder task between two receiver-loop ticks.
    if(!restoreFaxTune()) return true;
    row = 0;
    cwBrowse = false;
    visibleHistoryCount = 0;
    stationView = StationView::Waterfall;
    stationMap = {};
    if(digital::hasStationFields(settings.mode)) dxHome = dx::home();
    digital::setDial(currentFrequency, currentMode == USB ? 1 : currentMode == LSB ? -1 : 0);
    auto active = settings;
    if(active.mode == Mode::Wefax && !active.faxLpm && (!active.faxRepair || !active.faxAutoPhase)) active.faxLpm = 120;
    if(active.mode == Mode::Wefax && !prepareFaxTune(active)) return true;
    if(active.mode == Mode::Cw) {
      if(active.cwRepair && active.cwDeepTone != UINT16_MAX) active.cwTone = active.cwDeepTone;
      if(isSSB()) active.cwAcquireUpper = std::min(unsigned(getCurrentBandwidth()->hz), unsigned(ats::CwAcquisition::maxTone));
      if(active.cwTone > active.cwAcquireUpper) active.cwTone = 0;
    }
    if(digital::start(active)) receiverCaptureAudio(true);
    else restoreFaxTune();
  }
  return true;
}

bool digitalPhysicalShortPress() {
  if(currentCmd != CMD_DIGITAL || !usesAdc1Audio()) return false;
  if(setupMenu || digitalRunning()) return digitalClick(true);
  muteOn(MUTE_MAIN, !muteOn(MUTE_MAIN));
  return true;
}

bool digitalLongPress() {
  if(currentCmd != CMD_DIGITAL || !usesAdc1Audio()) return false;
  if(!digitalRunning()) openSetup();
  else if(settings.mode == Mode::Cw && isSSB()) {
    cwBrowse = !cwBrowse;
    row = 0;
  }
  else if(digital::hasStationFields(settings.mode)) {
    stationView = StationView((int(stationView) + 1) % 4);
    if(stationView == StationView::Radar && digital::isFt(settings.mode)) stationView = StationView::World;
  }
  return true;
}

void digitalDraw() {
  static digital::Snapshot data;
  digital::snapshot(data);
  visibleHistoryCount = data.count;
  char line[65];
  if(digitalRunning() && digital::hasStationFields(settings.mode) && stationView == StationView::World) {
    const int selected = data.count ? std::min(row, int(data.count) - 1) : -1;
    static ResultLocation locations[digital::HistoryRows];
    static unsigned mapCount, mapHead;
    static uint32_t mapRefresh, mapSequence;
    const uint32_t now = millis();
    const uint32_t sequence = data.count ? historyAt(data, 0).sequence : 0;
    if(!digital::isFt(data.mode) || mapCount != data.count || mapHead != data.head ||
       mapSequence != sequence || now - mapRefresh >= 10000) {
      mapCount = data.count;
      mapHead = data.head;
      mapSequence = sequence;
      mapRefresh = now;
      for(int i = 0; i < data.count; ++i) locations[i] = resultLocation(data, historyAt(data, i), false);
    }
    ResultLocation position = selected >= 0 ? locations[selected] : ResultLocation{};
    if(selected >= 0 && !position.point.valid()) position = resultLocation(data, historyAt(data, selected), true);
    dx::Location points[digital::HistoryRows];
    for(int i = 0; i < data.count; ++i) points[i] = i == selected ? position.point : locations[i].point;
    snprintf(line, sizeof(line), "%s / %s", modeName(settings.mode), tr("World map", "Mapa sveta"));
    dx::drawDxMap(line, dxHome, points, data.count, position.point, stationMap, !position.entity);
    char details[64] = "";
    if(selected >= 0) {
      const auto &entry = historyAt(data, selected);
      char label[43];
      locationLabel(label, sizeof(label), position);
      snprintf(line, sizeof(line), "%.11s %s", entry.sender, label);
      const auto path = dx::direction(dxHome, position.point);
      char measured[33] = "", clock[12] = "", level[13] = "", frequency[17] = "";
      if(!position.entity && std::isfinite(path.azimuth))
        snprintf(measured, sizeof(measured), "%.0fkm %.0fdeg %s ", stationMap.longPath ?
                 2 * dx::Pi * dx::EarthRadiusKm - path.kilometres : path.kilometres,
                 std::fmod(path.azimuth + (stationMap.longPath ? 180 : 0), 360.),
                 stationMap.longPath ? "LP" : "SP");
      if(entry.utcUs) {
        const time_t stamp = entry.utcUs / 1000000;
        tm utc{};
        if(gmtime_r(&stamp, &utc)) strftime(clock, sizeof(clock), " %H:%MZ", &utc);
      }
      if(std::isfinite(entry.snrDb)) snprintf(level, sizeof(level), " %+.0f dB", entry.snrDb);
      if(entry.rfHz) snprintf(frequency, sizeof(frequency), "%luHz", (unsigned long)entry.rfHz);
      snprintf(details, sizeof(details), "%.28s%s%s%s", measured, frequency, clock, level);
    } else strlcpy(line, tr("Waiting for signals", "Cekam na signal"), sizeof(line));
    char controls[64];
    snprintf(controls, sizeof(controls), "%s | %s", stationMap.label(czech),
             tr("Hold adjust  2s spectrum", "Drzet uprava  2s spektrum"));
    dx::dxMapCaption(line, details, controls);
    return;
  }
  snprintf(line, sizeof(line), "ADC1 Audio / %s", modeName(settings.mode));
  drawText(line, ChartX, 3);
  snprintf(line, sizeof(line), "%lu Hz %s", (unsigned long)currentFrequency, bandModeDesc[currentMode]);
  drawText(line, 204, 6, FONT_DEFAULT);
  if(setupMenu) { drawSetup(); return; }
  if(settings.mode == Mode::FeldHell) { drawHell(data); return; }
  if(digital::isImage(settings.mode)) { drawImage(data); return; }

  if(!digitalRunning()) {
    drawText(tr("Turn to select decoder or Back", "Otacenim vyberte dekoder nebo Zpet"), ChartX, 39);
    drawText(tr("Click: start   Hold: settings", "Klik: start   Drzet: nastaveni"), ChartX, 61);
    if(rfDepth) drawText(tr("Radio setup incomplete", "Nedokoncene nastaveni prijimace"), ChartX, 86);
    else if(data.state == State::Error) drawText(stateName(data.state), ChartX, 86);
    drawResults(data);
    return;
  }

  const bool quiet = volume == 0 || muteOn(MUTE_MAIN) || muteOn(MUTE_SQUELCH);
  const bool ft = digital::isFt(settings.mode);
  const bool wspr = settings.mode == Mode::Wspr;
  const bool timed = settings.timeSync != digital::TimeSync::Signal && clockAvailable();
  const char *clockLabel = !(ft || wspr) ? "" : timed ? (ntpIsAvailable() ? "NTP" : "UTC~") :
                           settings.timeSync == digital::TimeSync::Utc ? "" : "SIGNAL";
  const bool cwDeep = settings.mode == Mode::Cw && settings.cwRepair;
  const bool autoDeep = cwDeep || (ft && settings.depth == digital::Depth::AutoDeep);
  char recovered[24] = "";
  if(cwDeep && data.cwAcquireRecovered) snprintf(recovered, sizeof(recovered), "AUTO DEEP +%lu",
                                               (unsigned long)data.cwAcquireRecovered);
  const char *depthLabel = cwDeep && settings.cwDeepMultiple() ? (data.cwAcquireAvailable ? "Auto x3 DEEP" : "Auto x3 NORMAL") :
                           settings.mode == Mode::Cw && settings.cwMultiple() ? tr("Up to 3 tones", "Az 3 tony") :
                           !autoDeep ? "" : recovered[0] ? recovered : data.deepAvailable ? "AUTO DEEP" :
                           cwDeep ? tr("NORMAL (no DEEP)", "NORMAL (bez DEEP)") : "NORMAL";
  char wsprLabel[24] = "";
  if(wspr) {
    if(data.wsprSeconds < ats::WsprStream::frameSeconds)
      snprintf(wsprLabel, sizeof(wsprLabel), "WSPR %u/%u s", data.wsprSeconds, ats::WsprStream::frameSeconds);
    else if(data.wsprSearching)
      snprintf(wsprLabel, sizeof(wsprLabel), "%s", tr("Decoding", "Dekodovani"));
  }
  snprintf(line, sizeof(line), "%s  %s  %s  %s", stateName(data.state), clockLabel, wspr ? wsprLabel : depthLabel,
           quiet ? tr("listen off", "poslech vyp") : "");
  drawText(line, ChartX, 22, FONT_DEFAULT);
  if(digital::hasStationFields(settings.mode) && stationView == StationView::List) {
    const int first = data.count ? std::min(row, int(data.count) - 1) : 0;
    for(int i = first; i < data.count && i - first < 6; ++i) {
      const auto &entry = historyAt(data, i);
      char label[42];
      locationLabel(label, sizeof(label), resultLocation(data, entry, i == first));
      if(entry.sender[0]) snprintf(line, sizeof(line), "%.11s  %s", entry.sender, label);
      else snprintf(line, sizeof(line), "%.24s  %.20s", entry.text, label);
      drawText(line, ChartX, 39 + 11 * (i - first), FONT_DEFAULT);
    }
    drawResults(data);
    drawText(digital::isFt(settings.mode) ? tr("Hold 2s: world map", "Drzet 2s: mapa sveta") :
                                           tr("Hold 2s: radar", "Drzet 2s: radar"), ChartX, 155, FONT_DEFAULT);
    return;
  }
  if(digital::hasStationFields(settings.mode) && stationView == StationView::Radar) {
    drawText(tr("Locator radar    Hold 2s: world map", "Radar lokatoru    Drzet 2s: mapa sveta"), ChartX, 39, FONT_DEFAULT);
    if(dxHome.valid()) {
      constexpr int RadarX = 129, RadarY = 76, Radius = 27;
      constexpr double ScaleKm = 10000;
      const int selected = data.count ? std::min(row, int(data.count) - 1) : -1;
      dx::Location points[digital::HistoryRows];
      for(int i = 0; i < data.count; ++i) points[i] = resultLocation(data, historyAt(data, i), false).point;
      dx::radarStations(dxHome, points, data.count, selected >= 0 ? points[selected] : dx::Location{},
                        RadarX, RadarY, Radius, ScaleKm);
    } else drawText(tr("Set location on DX web page", "Nastavte polohu na webu DX"), ChartX, 63, FONT_DEFAULT);
    drawResults(data);
    return;
  }
  for(int i = 0; i < digital::SpectrumBins; ++i) {
    const uint8_t level = data.waterfall[0][i];
    if(level) spr.drawFastVLine(ChartX + 2 * i, ChartY + 19 - level * 19 / 255, 1 + level * 19 / 255, TFT_CYAN);
  }
  for(int y = 0; y < digital::SpectrumRows; ++y) {
    for(int x = 0; x < digital::SpectrumBins; ++x) {
      const uint8_t level = data.waterfall[y][x];
      if(level) spr.drawFastHLine(ChartX + 2 * x, ChartY + 22 + y, 2, intensity(level));
    }
  }
  spr.drawFastHLine(ChartX, ChartY + 44, ChartWidth, TFT_DARKGREY);
  for(int hz = 0; hz <= 3000; hz += 1000) {
    const int x = ChartX + hz * 2 / digital::SpectrumBinHz;
    snprintf(line, sizeof(line), "%d", hz);
    drawText(line, x, ChartY + 46, FONT_DEFAULT);
  }
  snprintf(line, sizeof(line), "ADC %lu  RF %lu  DSP %lu  %s %u", (unsigned long)data.adcDiscontinuities,
           (unsigned long)data.rfDiscontinuities, (unsigned long)data.decoderDrops, tr("rail", "limit"), data.rail);
  drawText(line, ChartX, 96, FONT_DEFAULT);
  if(settings.mode != Mode::Spectrum) drawSignal(data.signal, 214, 96);
  snprintf(line, sizeof(line), "%.0f dBFS", data.rmsDbfs);
  drawText(line, 275, 48, FONT_DEFAULT);
  if(data.maxDecodeUs) {
    snprintf(line, sizeof(line), "%.2f s", data.maxDecodeUs / 1e6);
    drawText(line, 275, 58, FONT_DEFAULT);
  }
  if(data.adcStackFree) {
    snprintf(line, sizeof(line), "A %lu B", (unsigned long)data.adcStackFree);
    drawText(line, 270, 69, FONT_DEFAULT);
  }
  if(data.decoderStackFree) {
    snprintf(line, sizeof(line), "D %lu B", (unsigned long)data.decoderStackFree);
    drawText(line, 270, 79, FONT_DEFAULT);
  }
  drawResults(data);
  if(settings.mode == Mode::Cw && isSSB()) {
    drawText(cwBrowse ? tr("Turn: history   Hold 2s: tune", "Otocit: historie   Drzet 2s: ladit") :
                        tr("Turn: tune 10 Hz   Hold 2s: history", "Otocit: ladit 10 Hz   Drzet 2s: historie"),
             ChartX, 155, FONT_DEFAULT);
  } else drawText(digital::hasStationFields(settings.mode) ? tr("Click: stop   Short: mute   Hold 2s: list", "Klik: stop   Kratky: ztlumit   Drzet 2s: seznam") :
           tr("Click: stop   Short: mute   Hold+turn: volume", "Klik: stop   Kratky: ztlumit   Drzet+otocit: hlasitost"),
           ChartX, 155, FONT_DEFAULT);
}

String digitalExport() {
  const auto data = std::unique_ptr<digital::Snapshot>(new(std::nothrow) digital::Snapshot);
  if(!data) return {};
  digital::snapshot(*data);
  String content = "mode\tutc_epoch_us\taudio_hz\tdt_estimate_s\tsnr_estimate_db_2500hz\tsync_score_or_speed\ttext\tsignal_mono_us\tdecode_quality\tdrift_hz\trf_hz\tsender\tlocator\treport\tcw_channel\tcw_channel_generation\n";
  if(!content.reserve(3600)) return {};
  for(int i = data->count - 1; i >= 0; --i) {
    const auto &item = historyAt(*data, i);
    char line[256];
    const char *mode = modeName(data->mode);
    snprintf(line, sizeof(line), "%s\t%lld\t%.1f\t%+.3f\t%.1f\t%.2f\t%s\t%lld\t%.3f\t%.2f\t%lu\t%s\t%s\t%s\t%u\t%lu\n",
             mode, (long long)item.utcUs, item.hz, item.dt, item.snrDb, item.metric, item.text,
             (long long)item.signalUs, item.quality, item.driftHz, (unsigned long)item.rfHz, item.sender, item.grid, item.report,
             item.cwChannel, (unsigned long)item.cwChannelGeneration);
    content += line;
  }
  return content;
}

String digitalSpectrumCsv() {
  const auto data = std::unique_ptr<digital::Snapshot>(new(std::nothrow) digital::Snapshot);
  if(!data) return {};
  digital::snapshot(*data);
  if(!data->spectrumValid) return {};
  String content = "sample_mono_us,utc_epoch_us,utc_valid,frequency_hz,level_dbfs,floor_dbfs,pcm_sample_index,stream_epoch\n";
  if(!content.reserve(11500)) return {};
  for(int bin = 0; bin < digital::SpectrumBins; ++bin) {
    const float dbfs = (data->waterfall[0][bin] / 255.0f - 1.0f) * data->waterfallRange;
    char line[112];
    snprintf(line, sizeof(line), "%lld,%lld,%u,%.3f,%.2f,-%u,%llu,%lu\n", (long long)data->spectrumSampleUs,
             (long long)data->spectrumUtcUs, unsigned(data->spectrumUtcUs != 0), bin * digital::SpectrumBinHz,
             dbfs, data->waterfallRange, (unsigned long long)data->spectrumSampleIndex,
             (unsigned long)data->spectrumGeneration);
    content += line;
  }
  return content;
}

#endif
