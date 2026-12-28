#pragma once

#ifdef ATS_ADC1_MOD

#ifdef LILYGO_SI473X
#error "ADC1_MOD requires an ATS Mini V4/V4B with a parallel display."
#endif

#include <stdint.h>
#include <WString.h>
#include "WefaxTuning.h"

bool digitalRunning();
bool digitalCzech();
bool digitalTick();
void digitalStop();
enum class WefaxTuneState : uint8_t { Idle, Active, NeedsSsb, OutOfBand, TuneFailed, RestoreFailed };
struct WefaxTuneStatus {
  WefaxTuneState state = WefaxTuneState::Idle;
  uint32_t nominalHz = 0;
  wefaxTuning::Dial dial;
  int sideband = 0;
  bool automatic = true;
  bool reverse = false;
};
WefaxTuneStatus digitalWefaxTuneStatus();
bool digitalBeforeTune();
void digitalTuneRecovered();
bool applyWefaxDial(const wefaxTuning::Dial &dial, bool retune);
void digitalDiscontinuity();
void digitalSetRfBusy(bool busy);
struct DigitalRfChange {
  DigitalRfChange() { digitalSetRfBusy(true); }
  ~DigitalRfChange() { digitalSetRfBusy(false); }
};
void digitalRotate(int16_t amount);
bool digitalAdjustMap(int16_t amount);
bool digitalWatchStart(uint8_t decoder, uint32_t hz);
void digitalWatchStop();
bool digitalWatchIdle();
bool digitalClick(bool shortPress);
bool digitalPhysicalShortPress();
bool digitalLongPress();
bool digitalContextActive();
void digitalContextInput(int16_t amount, int16_t accelerated, bool back);
int digitalDecoderCount();
const char *digitalDecoderName(int index);
int digitalDecoderIndex();
void digitalSelectDecoder(int index);
void digitalDraw();
String digitalExport();
String digitalSpectrumCsv();

#endif
