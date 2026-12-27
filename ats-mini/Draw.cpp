#include "Common.h"
#include "Digital.h"
#include "Themes.h"
#include "Storage.h"
#include "Utils.h"
#include "Menu.h"
#include "BleMode.h"
#include "Draw.h"
#include "ContextMenu.h"
#include "InternetRadio.h"
#include "DxConditions.h"
#include "RdsText.h"
#include "DxStations.h"

//
// Draw preferences write indicator
//
void drawSaveIndicator(int x, int y)
{
  if(prefsAreWritten() || switchThemeEditor())
  {
    // Draw preferences write request icon
    spr.fillRect(x+3, y+2, 3, 5, TH.save_icon);
    spr.fillTriangle(x+1, y+7, x+7, y+7, x+4, y+10, TH.save_icon);
    spr.drawLine(x, y+12, x, y+13, TH.save_icon);
    spr.drawLine(x, y+13, x+8, y+13, TH.save_icon);
    spr.drawLine(x+8, y+13, x+8, y+12, TH.save_icon);
  }
}

//
// Draw Bluetooth indicator
//
void drawBleIndicator(int x, int y)
{
  int8_t status = getBleStatus();

  // If need to draw BLE icon...
  if(status || switchThemeEditor())
  {
    uint16_t color = (status>0) ? TH.rf_icon_conn : TH.rf_icon;

    // For the editor, alternate between BLE states every ~8 seconds
    if(switchThemeEditor())
      color = millis()&0x2000? TH.rf_icon_conn : TH.rf_icon;

    spr.drawLine(x+3, y+1, x+3, y+13, color);
    spr.drawLine(x+3, y+1, x+6, y+4, color);
    spr.drawLine(x+6, y+4, x, y+10, color);
    spr.drawLine(x, y+4, x+6, y+10, color);
    spr.drawLine(x+6, y+10, x+3, y+13, color);
  }
}

//
// Draw WiFi indicator
//
void drawWiFiIndicator(int x, int y)
{
  int8_t status = getWiFiStatus();

  // If need to draw WiFi icon...
  if(status || switchThemeEditor())
  {
    uint16_t color = (status>0) ? TH.rf_icon_conn : TH.rf_icon;

    // For the editor, alternate between WiFi states every ~8 seconds
    if(switchThemeEditor())
      color = millis()&0x2000? TH.rf_icon_conn : TH.rf_icon;

    spr.fillArc(x, 15+y, 14, 13, 240, 300, color);
    spr.fillArc(x, 15+y, 9, 8, 240, 300, color);
    spr.fillArc(x, 15+y, 4, 3, 240, 300, color);
  }
}

//
// Draw operation status
//
bool drawStatus(int x, int y, bool compact)
{
  if(statusLines[0][0] || statusLines[1][0])
  {
    // Draw two lines of operation status
    spr.setTextDatum(TC_DATUM);
    spr.setTextColor(TH.rds_text);
    const auto *font = compact ? FONT_DEFAULT : FONT_SMALL;
    spr.drawString(statusLines[0], x, y, font);
    spr.drawString(statusLines[1], x, y + (compact ? 9 : 17), font);
    return(true);
  }

  return(false);
}

static void drawTextBox(const char *text)
{
  const int left = MENU_OFFSET_X + MENU_WIDTH + 2;
  const int width = 176;
  spr.fillSmoothRoundRect(left + 1, RDS_OFFSET_Y - 2, width - 2, 26, 4, TH.menu_bg);
  spr.setTextDatum(TC_DATUM);
  spr.setTextColor(TH.menu_item);
  spr.drawString(text, left + width / 2, RDS_OFFSET_Y, FONT_LARGE);
  spr.drawRoundRect(left, RDS_OFFSET_Y - 3, width, 28, 4, TH.menu_border);
}

//
// Draw zoomed menu item
//
void drawZoomedMenu(const char *text)
{
  if(!zoomMenu) return;
  drawTextBox(text);
}

//
// Show overlay message in large letters
//
void drawMessage(const char *msg)
{
  if(sleepOn()) return;

  drawTextBox(msg);
  spr.pushSprite(0, 0);
}

//
// Draw band and mode indicators
//
void drawBandAndMode(const char *band, const char *mode, int x, int y)
{
  spr.setTextDatum(TC_DATUM);
  spr.setTextColor(TH.band_text);
  uint16_t band_width = spr.drawString(band, x, y);

  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TH.mode_text);
  uint16_t mode_width = spr.drawString(mode, x + band_width / 2 + 12, y + 8, FONT_SMALL);

  spr.drawRoundRect(x + band_width / 2 + 8, y + 7, mode_width + 8, 17, 4, TH.mode_border);

  int vfoX = x + band_width / 2 + mode_width + 20;
  spr.drawRoundRect(vfoX, y + 7, 17, 17, 4, TH.mode_border);
  spr.setTextDatum(TC_DATUM);
  spr.drawString(vfoIdx? "B" : "A", vfoX + 9, y + 8, FONT_SMALL);
}

//
// Draw radio text
//
void drawRadioText(int y, int ymax, int center, bool compact)
{
  const char *rt = getRadioText();

  // Draw potentially multi-line radio text
  spr.setTextDatum(TC_DATUM);
  spr.setTextColor(TH.rds_text);
  const auto *font = compact ? FONT_DEFAULT : FONT_SMALL;
  for(; *rt && (y<ymax) ; y+=(compact ? 9 : 17), rt+=strlen(rt)+1)
  {
    char text[64 * 3 + 1];
    rds::toUtf8(rt, text, sizeof(text), 64);
    spr.drawString(text, center, y, font);
  }

  // Show program info if we have it and there is enough space
  if((y<ymax) && *getProgramInfo())
    spr.drawString(getProgramInfo(), center, y, font);
}

//
// Draw frequency
//
void drawFrequency(uint32_t freq, int x, int y, int ux, int uy, uint8_t hl)
{
  struct Line { int x, y, w; };

  const Line hlDigitsFM[] =
  {
    { x - 30 - 32 * 0 -  0, y + 28, 27 }, //         .01
    { x - 30 - 32 * 0 - 16, y + 28, 27 + 16 }, //    .05
    { x - 30 - 32 * 1 -  0, y + 28, 27 }, //         .10
    { x - 30 - 32 * 1 - 22, y + 28, 27 + 22 }, //    .50
    { x - 30 - 32 * 2 - 12, y + 28, 27 }, //        1.00
    { x - 30 - 32 * 2 - 28, y + 28, 27 + 16 }, //   5.00
    { x - 30 - 32 * 3 - 12, y + 28, 27 }, //       10.00
    { x - 30 - 32 * 3 - 28, y + 28, 27 + 16 }, //  50.00
    { x - 30 - 32 * 4 +  4, y + 28, 11 }, //      100.00
  };

  const Line hlDigitsAMSSB[] =
  {
    { x + 12 + 14 * 2 -  0, y + 28, 12 }, //           .001
    { x + 12 + 14 * 2 -  7, y + 28, 12 + 7 }, //       .005
    { x + 12 + 14 * 1 -  0, y + 28, 12 }, //           .010
    { x + 12 + 14 * 1 -  7, y + 28, 12 + 7 }, //       .050
    { x + 12 + 14 * 0 -  0, y + 28, 12 }, //           .100
    { x + 12 + 14 * 0 - 11, y + 28, 12 + 11 }, //      .500
    { x - 30 - 32 * 0 -  0, y + 28, 27 }, //          1.000
    { x - 30 - 32 * 0 - 16, y + 28, 27 + 16 }, //     5.000
    { x - 30 - 32 * 1 -  0, y + 28, 27 }, //         10.000
    { x - 30 - 32 * 1 - 16, y + 28, 27 + 16 }, //    50.000
    { x - 30 - 32 * 2 -  0, y + 28, 27 }, //        100.000
    { x - 30 - 32 * 2 - 16, y + 28, 27 + 16 }, //   500.000
    { x - 30 - 32 * 3 -  0, y + 28, 27 }, //       1000.000
    { x - 30 - 32 * 3 - 16, y + 28, 27 + 16 }, //  5000.000
    { x - 30 - 32 * 4 -  0, y + 28, 27 }, //      10000.000
  };

  // Top bit specifies if the digit selector is on
  bool selectOn = hl & 0x80;
  const struct Line *li;

  // Lower 7 bits specify the selected digit
  hl &= 0x7F;

  spr.setTextDatum(MR_DATUM);
  spr.setTextColor(TH.freq_text);

  if(currentMode==FM)
  {
    // Determine where underscore is located
    li = hl<ITEM_COUNT(hlDigitsFM)? &hlDigitsFM[hl] : 0;

    // FM frequency
    spr.drawFloat(freq/1000000.0, 2, x, y, FONT_DIGITS);
    spr.setTextDatum(L_BASELINE);
    spr.setTextColor(TH.funit_text);
    // Orbitron's M/H extend 17 pixels above the baseline.
    spr.drawString("MHz", ux, uy + 17);
  }
  else
  {
    // Determine where underscore is located
    li = hl<ITEM_COUNT(hlDigitsAMSSB)? &hlDigitsAMSSB[hl] : 0;

    if(isSSB())
    {
      // SSB frequency
      char text[32];
      sprintf(text, "%3.3lu", freq / 1000);
      spr.drawString(text, x, y, FONT_DIGITS);
      spr.setTextDatum(ML_DATUM);
      sprintf(text, ".%3.3lu", freq % 1000);
      spr.drawString(text, 4+x, 17+y, FONT_LARGE);
    }
    else
    {
      // AM frequency
      spr.drawNumber(freq / 1000, x, y, FONT_DIGITS);
      spr.setTextDatum(ML_DATUM);
      spr.drawString(".000", 4+x, 17+y, FONT_LARGE);
    }

    // SSB/AM frequencies are measured in kHz
    spr.setTextDatum(L_BASELINE);
    spr.setTextColor(TH.funit_text);
    // The lowercase k extends 19 pixels above the baseline.
    spr.drawString("kHz", ux, uy + 19);
  }

  // If drawing an underscore...
  if(li)
  {
    if(selectOn)
    {
      spr.fillRoundRect(li->x + 1, li->y - 1, li->w - 2, 3, 1, TH.freq_hl_sel);
      spr.fillTriangle(li->x, li->y, li->x + 2, li->y - 2, li->x + 2, li->y + 2, TH.freq_hl_sel);
      spr.fillTriangle(li->x + li->w - 1, li->y, li->x + li->w - 3, li->y - 2, li->x + li->w - 3, li->y + 2, TH.freq_hl_sel);
    }
    else
    {
      spr.fillRoundRect(li->x, li->y - 1, li->w, 3, 1, TH.freq_hl);
    }
  }
}

//
// Draw tuner scale
//
static void drawFmScale(uint32_t freq, int width)
{
  constexpr uint32_t step = 100000;
  constexpr int tickPixels = 8;
  constexpr int labelMargin = 32;
  constexpr uint32_t edgeLabelSpacing = 6 * step;
  const FmScaleAxis axis{fmReception.load(), 200000};
  const auto tuned = axis.position(freq);
  const auto scaleX = [&](uint32_t hz) {
    return width / 2 + int((int64_t(axis.position(hz)) - tuned) * tickPixels / step);
  };
  for(bool oirt : {true, false})
  {
    if(!axis.includes(oirt)) continue;
    const auto range = fmRange(oirt);
    const int left = scaleX(range.low);
    const int hiddenTicks = left < -labelMargin ? (-labelMargin - left) / tickPixels : 0;
    uint32_t tick = ((range.low + step - 1) / step + hiddenTicks) * step;
    for(; tick <= range.high; tick += step)
    {
      const int x = scaleX(tick);
      if(x >= width + labelMargin) break;
      if(tick == range.low || tick == range.high) continue;
      const bool major = tick % (10 * step) == 0;
      const bool middle = tick % (5 * step) == 0;
      const int top = major ? 150 : middle ? 155 : 160;
      const auto color = x == width / 2 ? TH.scale_pointer : TH.scale_line;
      spr.drawFastVLine(x, top, 170 - top, color);
      if(middle) spr.drawFastVLine(x + 1, top, 170 - top, color);
      if(major && tick - range.low >= edgeLabelSpacing && range.high - tick >= edgeLabelSpacing)
        spr.drawFloat(tick / 1000000.0, 1, x, 140, FONT_SMALL);
    }

    for(bool high : {false, true})
    {
      const auto edge = high ? range.high : range.low;
      const int x = scaleX(edge);
      if(x < -labelMargin || x >= width + labelMargin) continue;
      spr.drawFastVLine(x, 150, 20, x == width / 2 ? TH.scale_pointer : TH.scale_line);
      spr.setTextDatum(high ? MR_DATUM : ML_DATUM);
      spr.drawFloat(edge / 1000000.0, 1, x, 140, FONT_SMALL);
      spr.setTextDatum(MC_DATUM);
    }
  }
}

void drawScale(uint32_t freq, int width)
{
  // Scale pointer
  const int center = width / 2;
  spr.fillTriangle(center - 4, 120, center, 130, center + 4, 120, TH.scale_pointer);
  spr.drawLine(center, 130, center, 169, TH.scale_pointer);

  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TH.scale_text);

  if(currentMode == FM) return drawFmScale(freq, width);

  // Extra frequencies to draw outside the screen boundaries
  // (ensures frequency numbers don't disappear at the edges)
  int16_t slack = 3;

  // Scale offset
  const uint32_t step = 10000;
  int16_t offset = (uint64_t)(freq % step) * 8 / step + slack * 8;

  // Start drawing frequencies from the left
  const auto halfTicks = center / 8;
  int64_t tickFreq = ((int64_t)(freq / step) - halfTicks - slack) * step;

  // Get band edges
  const Band *band = getCurrentBand();
  uint32_t minFreq = band->minimumFreq;
  uint32_t maxFreq = band->maximumFreq;

  for(int i=0 ; i<(slack + width / 8 + 1 + slack) ; i++, tickFreq+=step)
  {
    int16_t x = i * 8 - offset + center % 8;
    if(tickFreq >= minFreq && tickFreq <= maxFreq)
    {
      uint16_t lineColor = (i==halfTicks) && (!offset || (!(tickFreq % (5 * step)) && offset==1))?
        TH.scale_pointer : TH.scale_line;

      if((tickFreq % (10 * step)) == 0)
      {
        spr.drawLine(x, 169, x, 150, lineColor);
        spr.drawLine(x + 1, 169, x + 1, 150, lineColor);
        if(tickFreq >= 1000000)
          spr.drawFloat(tickFreq / 1000000.0, 3, x, 140, FONT_SMALL);
        else
          spr.drawNumber(tickFreq / 1000, x, 140, FONT_SMALL);
      }
      else if((tickFreq % (5 * step)) == 0 && (tickFreq % (10 * step)) != 0)
      {
        spr.drawLine(x, 169, x, 155, lineColor);
        spr.drawLine(x + 1, 169, x + 1, 155, lineColor);
      }
      else
      {
        spr.drawLine(x, 169, x, 160, lineColor);
      }
    }
  }
}

//
// Draw S-meter
//
void drawSMeter(int strength, int x, int y)
{
  spr.drawTriangle(x + 1, y + 1, x + 11, y + 1, x + 6, y + 6, TH.smeter_icon);
  spr.drawLine(x + 6, y + 1, x + 6, y + 14, TH.smeter_icon);

  for(int i=0 ; i<17 ; i++)
  {
    if(i<10 && i<strength)
      spr.fillRect(15+x + (i*4), 2+y, 2, 12, TH.smeter_bar);
    else if(i<strength)
      spr.fillRect(15+x + (i*4), 2+y, 2, 12, TH.smeter_bar_plus);
    else
      spr.fillRect(15+x + (i*4), 2+y, 2, 12, TH.smeter_bar_empty);
  }
}

//
// Draw stereo indicator
//
void drawStereoIndicator(int x, int y, bool stereo)
{
  if(stereo)
  {
    // Split S-meter into two rows
    spr.fillRect(15 + x, 7 + y, 4 * 17 - 2, 2, TH.bg);
  }
  // Add an "else" statement here to draw a mono indicator
}

//
// Draw RDS station name (also CB channel, etc)
//
void drawStationName(const char *name, int x, int y)
{
  spr.setTextDatum(TC_DATUM);
  spr.setTextColor(TH.rds_text);
  spr.drawString(name, x, y, FONT_LARGE);
}

//
// Draw long (EIBI) station name
//
void drawLongStationName(const char *name, int x, int y)
{
  int width = spr.textWidth(name, FONT_SMALL);
  spr.setTextColor(TH.rds_text);

  if((x + width) >= 320)
  {
    spr.setTextDatum(TL_DATUM);
    spr.drawString(name, x, y, FONT_SMALL);
  }
  else if(width <= 60)
  {
    spr.setTextDatum(TC_DATUM);
    spr.drawString(name, x + (320 - x) / 3, y, FONT_SMALL);
  }
  else
  {
    spr.setTextDatum(TC_DATUM);
    spr.drawString(name, x + (320 - x + width) / 4, y, FONT_SMALL);
  }
}

//
// Draw scan graphs
//
void drawScanGraphs(uint32_t freq)
{
  // Scale offset
  const uint32_t step = currentMode == FM ? 100000 : 10000;
  int16_t offset = (uint64_t)(freq % step) * 8 / step;

  // Start drawing frequencies from the left
  int64_t tickFreq = ((int64_t)(freq / step) - 20) * step;

  // Get band edges
  const Band *band = getCurrentBand();
  uint32_t minFreq = band->minimumFreq;
  uint32_t maxFreq = band->maximumFreq;

  for(int i=0 ; i<41 ; i++, tickFreq+=step)
  {
    int16_t x = i * 8 - offset;

    if(tickFreq >= minFreq && tickFreq <= maxFreq)
    {
      if((tickFreq % (5 * step)) == 0) {
        for(int y=0; y<42; y+=2) {
          spr.drawPixel(x, 169-y, TH.scan_grid);
        }
      }

      if((tickFreq+step) <= maxFreq) {
        for(int xd=x; xd<(x+8); xd+=2) {
          spr.drawPixel(xd, 169-40, TH.scan_grid);
          spr.drawPixel(xd, 169-30, TH.scan_grid);
          spr.drawPixel(xd, 169-20, TH.scan_grid);
          spr.drawPixel(xd, 169-10, TH.scan_grid);
          spr.drawPixel(xd, 169-0, TH.scan_grid);
        }
        int snr1 = 40 * scanGetSNR(tickFreq);
        int snr2 = 40 * scanGetSNR(tickFreq+step);
        spr.drawLine(x, 169-snr1, x+8, 169-snr2, TH.scan_snr);
        int rssi1 = 40 * scanGetRSSI(tickFreq);
        int rssi2 = 40 * scanGetRSSI(tickFreq+step);
        spr.drawLine(x, 169-rssi1, x+8, 169-rssi2, TH.scan_rssi);
      }
    }
  }
  // Scale pointer
  spr.fillTriangle(156, 125, 160, 130, 164, 125, TH.scale_pointer);
  spr.drawLine(160, 130, 160, 169, TH.scale_pointer);
}

//
// Draw screen according to given command
//
void drawScreen()
{
  if(sleepOn()) return;

  // Clear screen buffer
  spr.fillSprite(TH.bg);

#ifdef ATS_LOCAL_FM_LAB
  if(currentCmd == CMD_STREAM_DIAG) {
    drawInternetRadioScreen();
    spr.pushSprite(0, 0);
    return;
  }
  if(internetRadio::ownsRadio()) {
    const bool czech = digitalCzech();
    const auto tune = internetRadio::labTuning();
    const auto audio = internetRadio::labAudioStatus();
    const bool confirmed = tune.confirmed && millis() - tune.measuredAt < 1200;
    char line[48];
    drawBattery(BATT_OFFSET_X, BATT_OFFSET_Y);
    spr.setTextDatum(MC_DATUM);
    spr.setTextColor(TH.freq_text);
    spr.drawString(internetRadio::labOirt() ? "LOCAL FM OIRT" : "LOCAL FM CCIR", 221, 35, FONT_DEFAULT);
    const auto khz = (confirmed ? tune.confirmed : tune.requested) / 1000;
    snprintf(line, sizeof(line), "%s%lu.%02lu MHz", confirmed ? "" : (czech ? "Cil " : "Target "),
             static_cast<unsigned long>(khz / 1000), static_cast<unsigned long>((khz % 1000) / 10));
    spr.drawString(line, 221, 69, FONT_DEFAULT);
    spr.drawString(tune.tone ? (czech ? "Ton 1 kHz" : "1 kHz tone") : "Internet radio", 221, 86, FONT_SMALL);
    if(audio.measured && confirmed)
      snprintf(line, sizeof(line), "R%u S%u%s", audio.rssi, audio.snr, audio.muted ? " MUTE" : "");
    else snprintf(line, sizeof(line), "R-- S--");
    spr.drawString(line, 221, 104, FONT_DEFAULT);
    if(confirmed && tune.confirmed != tune.requested) {
      const auto target = tune.requested / 1000;
      snprintf(line, sizeof(line), "%s %lu.%02lu MHz", czech ? "Cil" : "Target",
               static_cast<unsigned long>(target / 1000), static_cast<unsigned long>((target % 1000) / 10));
      spr.drawString(line, 221, 130, FONT_SMALL);
    }
    else if(!confirmed && internetRadio::busy())
      spr.drawString(czech ? "Ladim" : "Tuning", 221, 130, FONT_SMALL);
    spr.drawString(internetRadio::description(czech), 221, 155, FONT_SMALL);
    drawSideBar(CMD_LOCAL_FM_LAB, MENU_OFFSET_X, MENU_OFFSET_Y);
    spr.pushSprite(0, 0);
    return;
  }
#endif

#ifdef ATS_ADC1_MOD
  if(currentCmd == CMD_DIGITAL) {
    digitalDraw();
    spr.pushSprite(0, 0);
    return;
  }
#endif

  if(currentCmd == CMD_WEATHER || currentCmd == CMD_HF_CONDITIONS ||
     (currentCmd == CMD_STATION_INFO && dx::stationMapVisible()))
  {
    if(currentCmd == CMD_STATION_INFO) dx::drawStationMap();
    else dx::drawConditions();
    spr.pushSprite(0, 0);
    return;
  }

  // About screen is a special case
  if(currentCmd==CMD_ABOUT)
  {
    drawAbout();
    return;
  }

  if(contextMenu::active())
  {
    contextMenu::drawRadio();
    spr.pushSprite(0, 0);
    return;
  }

  switch(uiLayoutIdx)
  {
    case UI_SMETER:
      drawLayoutSmeter();
      break;
    default:
      drawLayoutDefault();
      break;
  }

  spr.pushSprite(0, 0);
}
