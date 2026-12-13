#pragma once

#ifdef ATS_ADC1_MOD

#ifdef LILYGO_SI473X
#error "ADC1_MOD requires an ATS Mini V4/V4B with a parallel display."
#endif

#include <stdint.h>
#include <WString.h>

bool digitalRunning();
bool digitalCzech();
bool digitalTick();
void digitalStop();
void digitalDiscontinuity();
void digitalSetRfBusy(bool busy);
struct DigitalRfChange {
  DigitalRfChange() { digitalSetRfBusy(true); }
  ~DigitalRfChange() { digitalSetRfBusy(false); }
};
void digitalRotate(int16_t amount);
bool digitalClick(bool shortPress);
bool digitalPhysicalShortPress();
bool digitalLongPress();
void digitalDraw();
String digitalExport();
String digitalSpectrumCsv();

#endif
