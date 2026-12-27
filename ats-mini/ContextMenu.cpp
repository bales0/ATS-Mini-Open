#include "ContextMenu.h"
#include "Common.h"
#include "Digital.h"
#include "Draw.h"
#include "InternetRadio.h"
#include "Menu.h"
#include "Themes.h"
#include "Utils.h"

namespace contextMenu {

State radioState;

bool active()
{
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return false;
#endif
  return uiLayoutIdx == UI_CONTEXT && currentCmd == CMD_NONE && !sleepOn();
}

void drawPanelRow(const Rect &panel, int y, const char *label, const char *value, bool selected, bool editing)
{
  if(selected) {
    spr.fillRoundRect(panel.x + 3, y, panel.width - 6, 19, 3, TH.menu_hl_bg);
    if(editing) spr.fillRect(panel.x + 7, y + 6, 5, 6, TH.menu_hl_text);
    else spr.fillTriangle(panel.x + 7, y + 5, panel.x + 7, y + 13, panel.x + 12, y + 9, TH.menu_hl_text);
  }
  const int available = panel.width - 24 - spr.textWidth(value, FONT_DEFAULT);
  const auto *font = spr.textWidth(label, FONT_SMALL) <= available ? FONT_SMALL : FONT_DEFAULT;
  spr.setTextColor(selected ? TH.menu_hl_text : TH.text);
  spr.setTextDatum(TL_DATUM);
  spr.drawString(label, panel.x + 16, y + (font == FONT_SMALL ? 1 : 6), font);
  spr.setTextDatum(TR_DATUM);
  spr.drawString(value, panel.x + panel.width - 6, y + 6, FONT_DEFAULT);
}

void drawRadio()
{
#ifdef ATS_ADC1_MOD
  const bool czech = digitalCzech();
#else
  constexpr bool czech = false;
#endif
  const auto focus = radioState.focus();
  const auto area = layout(DISPLAY_WIDTH, DISPLAY_HEIGHT, focus == Focus::Fullscreen);
  const auto &content = area.content;
  const auto &panel = area.panel;
  const int center = content.x + content.width / 2;
  constexpr int inset = 6;

  spr.setClipRect(area.status.x, area.status.y, area.status.width, area.status.height);
  drawSaveIndicator(134, SAVE_OFFSET_Y);
  drawBleIndicator(198, BLE_OFFSET_Y);
  const bool hasVoltage = drawBattery(BATT_OFFSET_X, BATT_OFFSET_Y);
  drawWiFiIndicator(hasVoltage ? WIFI_OFFSET_X : BATT_OFFSET_X - 13, WIFI_OFFSET_Y);
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TH.menu_hdr);
  char text[48];
  snprintf(text, sizeof(text), "%s · VFO %c", bandModeDesc[currentMode], vfoIdx ? 'B' : 'A');
  spr.drawString(text, inset, 4, FONT_DEFAULT);
  spr.clearClipRect();

  spr.setClipRect(content.x, content.y, content.width, content.height);
  const auto &item = radioItems[static_cast<unsigned>(radioState.selected())];
  const char *hint = focus == Focus::Fullscreen ? (czech ? "Ladění · klik: panel" : "Tune · click: panel") :
                     focus == Focus::Edit ? (czech ? item.czech : item.english) :
                                           (czech ? "Výběr v menu" : "Menu selection");
  spr.setTextDatum(TC_DATUM);
  spr.setTextColor(focus == Focus::Select ? TH.text_muted : TH.freq_hl_sel);
  spr.drawString(hint, center, content.y + 3, FONT_DEFAULT);
  const char *unit = currentMode == FM ? "MHz" : "kHz";
  if(currentMode == FM) {
    const auto hundredths = (currentFrequency + 5000) / 10000;
    snprintf(text, sizeof(text), "%lu.%02lu", static_cast<unsigned long>(hundredths / 100),
             static_cast<unsigned long>(hundredths % 100));
  }
  else
    snprintf(text, sizeof(text), "%lu.%03lu", static_cast<unsigned long>(currentFrequency / 1000),
             static_cast<unsigned long>(currentFrequency % 1000));
  const auto *frequencyFont = spr.textWidth(text, FONT_DIGITS) + 2 * inset <= content.width ? FONT_DIGITS : FONT_LARGE;
  const int unitWidth = spr.textWidth(unit, FONT_DEFAULT);
  auto drawFrequencyFont = frequencyFont;
  if(spr.textWidth(text, frequencyFont) + unitWidth + 3 * inset > content.width) drawFrequencyFont = FONT_LARGE;
  const int digits = spr.textWidth(text, drawFrequencyFont);
  const int left = center - (digits + inset + unitWidth) / 2;
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TH.freq_text);
  spr.drawString(text, left, content.y + 15, drawFrequencyFont);
  spr.setTextColor(TH.funit_text);
  spr.drawString(unit, left + digits + inset, content.y + (drawFrequencyFont == FONT_DIGITS ? 48 : 31), FONT_DEFAULT);

  drawSMeter(getStrength(rssi), inset, 82);
  drawStereoIndicator(inset, 82, currentMode == FM && fmStereoIdx != FM_STEREO_MONO && rx.getCurrentPilot());
  snprintf(text, sizeof(text), "%lu Hz", static_cast<unsigned long>(getCurrentStep()->step));
  spr.setTextDatum(TR_DATUM);
  spr.setTextColor(TH.text_muted);
  spr.drawString(text, content.x + content.width - inset, 86, FONT_DEFAULT);
  if(!drawStatus(center, 100, true)) {
    const auto *name = getStationName();
    if(*name) {
      spr.setTextDatum(TC_DATUM);
      spr.setTextColor(TH.rds_text);
      spr.drawString(name + (static_cast<unsigned char>(*name) == 0xff), center, 99, FONT_SMALL);
    }
    drawRadioText(*name ? 115 : 99, *name ? 116 : 112, center, true);
  }
  drawScale(currentFrequency, content.width);
  spr.clearClipRect();

  if(!panel.width) return;
  spr.setClipRect(panel.x, panel.y, panel.width, panel.height);
  spr.drawFastVLine(panel.x, panel.y, panel.height, TH.menu_border);
  int y = panel.y + 3;
  for(const auto &row : radioItems) {
    const bool selected = row.id == radioState.selected();
    const char *label = czech ? row.czech : row.english;
    const char *value = "";
    if(row.id == Item::Volume) {
      snprintf(text, sizeof(text), "%u", unsigned(volume));
      value = text;
    } else if(row.id == Item::Mute && muteOn(MUTE_MAIN)) value = czech ? "Ano" : "On";
    else if(row.kind == Kind::Navigation) value = ">";
    drawPanelRow(panel, y, label, value, selected, focus == Focus::Edit);
    y += Layout::rowHeight;
  }
  spr.clearClipRect();
}

} // namespace contextMenu
