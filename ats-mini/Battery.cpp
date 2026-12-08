#include "Common.h"
#include "Themes.h"
#include "Utils.h"

#ifdef ATS_ADC1_MOD
#include <algorithm>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#endif
#if !defined(ATS_ADC1_MOD) || defined(ATS_UNIVERSAL)
#define VBAT_MON  4                 // GPIO04 -- Battery Monitor PIN
#define BATT_ADC_READS          10  // ADC reads for average calculation (Maximum value = 16 to avoid rollover in average calculation)
#endif
#define BATT_SOC_LEVEL1      3.680  // Battery SOC voltage for 25%
#define BATT_SOC_LEVEL2      3.780  // Battery SOC voltage for 50%
#define BATT_SOC_LEVEL3      3.880  // Battery SOC voltage for 75%
#define BATT_SOC_HYST_2      0.020  // Battery SOC hyteresis voltage divided by 2

// State machine used for battery state of charge (SOC) detection with
// hysteresis (Default = Illegal state)
static uint8_t batteryState = 255;

float batteryFactor = defaultBatteryFactor();

#ifdef ATS_ADC1_MOD
namespace {
constexpr adc_channel_t BatteryChannel = ADC_CHANNEL_1; // ADC2 GPIO12
constexpr auto BatteryAttenuation = ADC_ATTEN_DB_12;
constexpr uint32_t BatteryStaleMs = 30000;
std::atomic<uint32_t> lastBatteryUpdate{0};
std::atomic<int> batteryNodeMv{0};

bool batteryInit(adc_oneshot_unit_handle_t &unit, adc_cali_handle_t &calibration) {
  adc_oneshot_unit_init_cfg_t unitConfig{};
  unitConfig.unit_id = ADC_UNIT_2;
  if(adc_oneshot_new_unit(&unitConfig, &unit) != ESP_OK) return false;
  adc_oneshot_chan_cfg_t channel{};
  channel.atten = BatteryAttenuation;
  channel.bitwidth = ADC_BITWIDTH_12;
  if(adc_oneshot_config_channel(unit, BatteryChannel, &channel) != ESP_OK) return false;
  adc_cali_curve_fitting_config_t config{};
  config.unit_id = ADC_UNIT_2;
  config.chan = BatteryChannel;
  config.atten = BatteryAttenuation;
  config.bitwidth = channel.bitwidth;
  return adc_cali_create_scheme_curve_fitting(&config, &calibration) == ESP_OK;
}
}

void batteryTick() {
  if(!usesAdc1Audio()) return;
  static adc_oneshot_unit_handle_t unit = nullptr;
  static adc_cali_handle_t calibration = nullptr;
  static const bool ready = batteryInit(unit, calibration);
  if(!ready) return;
  static uint32_t nextRead = 0;
  static unsigned attempts = 0, count = 0;
  static int values[16];
  const uint32_t now = millis();
  if(int32_t(now - nextRead) < 0) return;
  int raw = 0;
  ++attempts;
  if(adc_oneshot_read(unit, BatteryChannel, &raw) == ESP_OK && raw > 0 && raw < 4095) values[count++] = raw;
  if(count < 16 && attempts < 64) {
    nextRead = now + 5 + (attempts * 7) % 16;
    return;
  }
  if(count >= 8) {
    std::sort(values, values + count);
    const int median = (values[(count - 1) / 2] + values[count / 2]) / 2;
    int mv = 0;
    if(adc_cali_raw_to_voltage(calibration, median, &mv) == ESP_OK && mv > 0) {
      const int previous = batteryNodeMv;
      const bool recent = previous && now - lastBatteryUpdate <= BatteryStaleMs;
      lastBatteryUpdate = now;
      batteryNodeMv = recent ? (3 * previous + mv) / 4 : mv;
    }
  }
  attempts = count = 0;
  nextRead = now + 5000;
}

static float batteryReadModified() {
  const int mv = batteryNodeMv;
  return mv && millis() - lastBatteryUpdate <= BatteryStaleMs ? mv : NAN;
}
#endif
#if !defined(ATS_ADC1_MOD) || defined(ATS_UNIVERSAL)
static float batteryReadStock()
{
  int sum = 0;
  for(int i=0 ; i<BATT_ADC_READS ; i++) sum += analogRead(VBAT_MON);
  return (float)sum / BATT_ADC_READS;
}
#endif

static float batteryReadADC() {
#ifdef ATS_UNIVERSAL
  return usesAdc1Audio() ? batteryReadModified() : batteryReadStock();
#elif defined(ATS_ADC1_MOD)
  return batteryReadModified();
#else
  return batteryReadStock();
#endif
}

float batteryMonitor(float factor)
{
  return batteryReadADC() * factor / 1000;
}

float batteryCalibrationFactor(float measuredVolts)
{
  float adc = batteryReadADC();
  if(!isfinite(adc) || adc <= 0 || adc >= 4095) return 0;
  return measuredVolts * 1000 / adc;
}

//
// Show battery voltage and status at the given screen coordinates.
// Return true if voltage was drawn.
//
bool drawBattery(int x, int y)
{
  if(sleepOn()) return false;

  float batteryVolts = batteryMonitor();
#ifdef ATS_ADC1_MOD
  if(!isfinite(batteryVolts)) {
    spr.setTextDatum(TR_DATUM);
    spr.setTextColor(TH.batt_voltage);
    spr.drawString("-- V", x + 24, y, FONT_SMALL);
    return false;
  }
#endif

  // State machine
  // SOC (%)      batteryState
  //  0 to 25           0
  // 25 to 50           1
  // 50 to 75           2
  // 75 to 100          3
  switch(batteryState)
  {
    case 0:
      if      (batteryVolts > (BATT_SOC_LEVEL1 + BATT_SOC_HYST_2)) batteryState = 1;   // State 0 > 1
      break;
    case 1:
      if      (batteryVolts > (BATT_SOC_LEVEL2 + BATT_SOC_HYST_2)) batteryState = 2;   // State 1 > 2
      else if (batteryVolts < (BATT_SOC_LEVEL1 - BATT_SOC_HYST_2)) batteryState = 0;   // State 1 > 0
      break;
    case 2:
      if      (batteryVolts > (BATT_SOC_LEVEL3 + BATT_SOC_HYST_2)) batteryState = 3;   // State 2 > 3
      else if (batteryVolts < (BATT_SOC_LEVEL2 - BATT_SOC_HYST_2)) batteryState = 1;   // State 2 > 1
      break;
    case 3:
      if      (batteryVolts < (BATT_SOC_LEVEL3 - BATT_SOC_HYST_2)) batteryState = 2;   // State 3 > 2
      break;
    default:
      if      (batteryState > 3) batteryState = 0;                                // State (Illegal) > 0
      break;
  }

  // Set display information
  spr.drawRoundRect(x, y + 1, 28, 14, 3, TH.batt_border);
  spr.drawLine(x + 29, y + 5, x + 29, y + 10, TH.batt_border);
  spr.drawLine(x + 30, y + 6, x + 30, y + 9, TH.batt_border);

  spr.setTextDatum(TR_DATUM);
  spr.setTextColor(TH.batt_voltage);

  if(switchThemeEditor())
  {
    // Alternate between five battery states every 10 seconds
    batteryState = (millis() % 50000u) / 10000u;
    batteryVolts = batteryState >= 4 ? 4.5 : 4.0;
  }

  // The hardware has a load sharing circuit to allow simultaneous charge and power
  // With USB(5V) connected the voltage reading will be approx. VBUS - Diode Drop = 4.65V
  // If the average voltage is greater than 4.3V, show ligtning on the display
  if(batteryVolts > 4.3)
  {
    spr.fillRoundRect(x + 2, y + 3, 24, 10, 2, TH.batt_charge);
    spr.drawLine(x + 9 + 8, y + 1, x + 9 + 6, y + 1 + 5, TH.bg);
    spr.drawLine(x + 9 + 6, y + 1 + 5, x + 9 + 10, y + 1 + 5, TH.bg);
    spr.drawLine(x + 9 + 11, y + 1 + 6, x + 9 + 4, y + 1 + 13, TH.bg);
    spr.drawLine(x + 9 + 2, y + 1 + 13, x + 9 + 4, y + 1 + 8, TH.bg);
    spr.drawLine(x + 9 + 4, y + 1 + 8, x + 9 + 0, y + 1 + 8, TH.bg);
    spr.drawLine(x + 9 - 1, y + 1 + 7, x + 9 + 6, y + 1 + 0, TH.bg);
    spr.fillTriangle(x + 9 + 7, y + 1, x + 9 + 4, y + 1 + 6, x + 9, y + 1 + 7, TH.batt_icon);
    spr.fillTriangle(x + 9 + 5, y + 1 + 6, x + 9 + 10, y + 1 + 6, x + 9 + 3, y + 1 + 13, TH.batt_icon);
    spr.fillRect(x + 9 + 1, y + 1 + 6, 9, 2, TH.batt_icon);
    spr.drawPixel(x + 9 + 3, y + 1 + 12, TH.batt_icon);
    return false;
  }
  else
  {
    char voltage[8];
    uint16_t color;
    int level;

    // Text representation of the voltage
    snprintf(voltage, sizeof(voltage), "%.02fV", batteryVolts);

    // Battery bar color and width
    switch(batteryState)
    {
      case 0:
        color = TH.batt_low;
        level = 6;
        break;
      case 1:
        color = TH.batt_full;
        level = 12;
        break;
      case 2:
        color = TH.batt_full;
        level = 18;
        break;
      case 3:
      default:
        color = TH.batt_full;
        level = 24;
        break;
    }

    spr.fillRoundRect(x + 2, y + 3, level, 10, 2, color);
    spr.drawString(voltage, x - 3, y, FONT_SMALL);
    return true;
  }
}
