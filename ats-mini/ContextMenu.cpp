#include "ContextMenu.h"
#include "Common.h"
#include "Digital.h"
#include "Draw.h"
#include "InternetRadio.h"
#include "Memories.h"
#include "Menu.h"
#include "Storage.h"
#include "Themes.h"
#include "Utils.h"
#include <algorithm>

namespace contextMenu {

State radioState;

namespace {
Page page = Page::Closed;
int selectedRow = 0;
Memory memorySource;
uint8_t deleteSlot;
Memory deleteExpected;
uint16_t optionCommand;
Page optionsParent = Page::Closed;
int optionsParentRow;
bool decoderPicker = false;
constexpr uint32_t ScrollInterval = 60;
char scrollLabel[64];
uint32_t scrollStart, lastScroll;
bool scrolling;

int pageCount()
{
  if(page == Page::Memory) return getTotalMemories();
  if(page == Page::MemoryDelete) return 1;
  if(page == Page::Options) return receiverOptions(optionCommand).count;
#ifdef ATS_ADC1_MOD
  if(page == Page::Decoders) return digitalDecoderCount();
#endif
  return receiverPageCount(page);
}

const char *memoryLabel(int row)
{
  static char label[32];
  if(page == Page::MemoryDelete) {
    snprintf(label, sizeof(label), "Delete %02u", unsigned(deleteSlot) + 1);
    return label;
  }
  const auto memory = getMemory(row);
  const char *name = memory.name + strspn(memory.name, " ");
  if(!memory.freq) snprintf(label, sizeof(label), "%02d Empty", row + 1);
  else if(*name) snprintf(label, sizeof(label), "%02d %.9s", row + 1, name);
  else {
    const char *mode = memory.mode <= AM ? bandModeDesc[memory.mode] : "?";
    if(memory.mode == FM)
      snprintf(label, sizeof(label), "%02d %lu.%02lu %s", row + 1, (unsigned long)(memory.freq / 1000000),
               (unsigned long)(memory.freq / 10000 % 100), mode);
    else if(memory.freq % 1000)
      snprintf(label, sizeof(label), "%02d %lu.%03lu %s", row + 1, (unsigned long)(memory.freq / 1000),
               (unsigned long)(memory.freq % 1000), mode);
    else snprintf(label, sizeof(label), "%02d %lu %s", row + 1, (unsigned long)(memory.freq / 1000), mode);
  }
  return label;
}

void previewMemory(int row)
{
  const bool slot = row < getTotalMemories();
  const Memory memory = slot ? getMemory(row) : Memory{};
  const auto previous = memoryIdx;
  if(slot) memoryIdx = row;
  const auto &target = memory.freq ? memory : memorySource;
  if(target.mode > AM || !tuneToMemory(&target)) {
    memoryIdx = previous;
    statusShow("Memory unavailable");
    return;
  }
  clearStationInfo();
  identifyFrequency(currentFrequency);
}

void saveMemory(uint8_t slot)
{
  const auto memory = getMemory(slot);
  if(memory.freq == memorySource.freq && memory.band == memorySource.band && memory.mode == memorySource.mode)
    return;
  if(!replaceMemoryIfUnchanged(slot, memory, memorySource)) {
    statusShow("Memory changed");
    return;
  }
  prefsRequestSave(SAVE_MEMORIES);
  previewMemory(slot);
  statusShow("Memory saved");
}
}

uint32_t radioAvailability()
{
  uint32_t available = UINT32_MAX;
#ifdef ATS_ADC1_MOD
  if(!usesAdc1Audio()) available &= ~radioItemBit(Item::Decoders);
#else
  available &= ~radioItemBit(Item::Decoders);
#endif
#ifndef ATS_UNIVERSAL
  available &= ~radioItemBit(Item::InternetRadio);
#endif
  return available;
}

bool active()
{
#ifdef ATS_LOCAL_FM_LAB
  if(internetRadio::ownsRadio()) return false;
#endif
  return currentCmd == CMD_NONE && !sleepOn();
}

bool radioEditor()
{
  if(sleepOn()) return false;
#ifdef ATS_LOCAL_FM_LAB
  if(currentCmd == CMD_LOCAL_FM_DEV) return true;
#endif
  char value[36];
  return editorValue(currentCmd, value, sizeof(value)) != nullptr;
}

bool navigationOpen()
{
  return page != Page::Closed && currentCmd == (decoderPicker ? CMD_DIGITAL : CMD_NONE);
}

void openNavigation(Page next)
{
  if(next == Page::Memory && page != Page::MemoryDelete)
    memorySource = {currentFrequency, uint8_t(bandIdx), currentMode, {}};
  page = next;
  decoderPicker = next == Page::Decoders && currentCmd == CMD_DIGITAL;
  selectedRow = std::max(0, receiverPageSelection(next));
  if(next == Page::Memory) selectedRow = std::min(int(memoryIdx), getTotalMemories() - 1);
  else if(next == Page::MemoryDelete) selectedRow = 1;
#ifdef ATS_ADC1_MOD
  if(next == Page::Decoders) selectedRow = digitalDecoderIndex();
#endif
  scrollLabel[0] = 0;
}

void adoptLegacyMenu()
{
  if(currentCmd == CMD_MENU || currentCmd == CMD_SETTINGS) {
    const Page next = currentCmd == CMD_MENU ? Page::Closed : Page::Settings;
    currentCmd = CMD_NONE;
    if(page != next || decoderPicker) openNavigation(next);
    if(next == Page::Closed && radioState.focus() != Focus::Select) radioState.click();
  } else if(const auto choices = receiverOptions(currentCmd); choices.count) {
    optionsParent = page == Page::Options ? optionsParent : page;
    optionsParentRow = page == Page::Options ? optionsParentRow : selectedRow;
    optionCommand = currentCmd;
    currentCmd = CMD_NONE;
    openNavigation(Page::Options);
    selectedRow = std::clamp(choices.active, 0, choices.count - 1);
  }
}

void navigate(int16_t amount, bool back, Hold hold)
{
  const int count = pageCount();
  const int previousRow = selectedRow;
  selectedRow = std::clamp(selectedRow + int(amount) * scrollDirection, 0, count);
  if(amount) {
    if(page == Page::Memory && selectedRow != previousRow) previewMemory(selectedRow);
    return;
  }
  if(page == Page::MemoryDelete) {
    if(!back && selectedRow == 0) {
      if(replaceMemoryIfUnchanged(deleteSlot, deleteExpected, {})) {
        prefsRequestSave(SAVE_MEMORIES);
      } else statusShow("Memory changed");
    }
    openNavigation(Page::Memory);
    selectedRow = deleteSlot;
    previewMemory(selectedRow);
    return;
  }
  if(page == Page::Memory && selectedRow < count) {
    if(hold == Hold::Long) {
      const auto memory = getMemory(selectedRow);
      if(memory.freq) {
        deleteExpected = memory;
        deleteSlot = selectedRow;
        openNavigation(Page::MemoryDelete);
      }
      return;
    } else if(hold == Hold::Short) {
      saveMemory(selectedRow);
      return;
    } else if(!back) {
      previewMemory(selectedRow);
      openNavigation(Page::Closed);
      return;
    }
  }
  if(page == Page::Options) {
    const int row = selectedRow;
    openNavigation(optionsParent);
    selectedRow = optionsParentRow;
    if(!back && row < count) applyReceiverOption(optionCommand, row);
    return;
  }
  if(back || selectedRow == count) {
    if(page == Page::Attenuation) openNavigation(Page::Agc);
    else if(page == Page::VfoCopy) openNavigation(Page::Vfo);
    else openNavigation(Page::Closed);
    return;
  }
#ifdef ATS_ADC1_MOD
  if(page == Page::Decoders) {
    const int choice = selectedRow;
    openNavigation(Page::Closed);
    digitalSelectDecoder(choice);
    return;
  }
#endif
  if(page == Page::Agc && selectedRow == 2) openNavigation(Page::Attenuation);
  else if(page == Page::Vfo && selectedRow == 2) openNavigation(Page::VfoCopy);
  else {
    openReceiverPageItem(page, selectedRow);
    if(page == Page::Agc || page == Page::Bandwidth || page == Page::Vfo || page == Page::VfoCopy)
      openNavigation(Page::Closed);
  }
}

void beginPanelFrame() { scrolling = false; }

bool tick(uint32_t now)
{
  if(decoderPicker && currentCmd != CMD_DIGITAL)
    openNavigation(Page::Closed);
  if(!scrolling || sleepOn() || now - lastScroll < ScrollInterval || now - scrollStart < 800) return false;
  lastScroll = now;
  return true;
}

void drawPanelRow(const Rect &panel, int y, const char *label, const char *value, bool selected, bool editing,
                  bool stacked, bool applied)
{
  if(selected) {
    const Rect cursor{panel.x + 1, y - 1, panel.width - 2, Layout::rowHeight + 1};
    spr.fillRoundRect(cursor.x, cursor.y, cursor.width, cursor.height, 3, TH.menu_hl_bg);
    const auto outline = editing ? TFT_GREEN : TH.menu_hl_text;
    spr.drawRoundRect(cursor.x, cursor.y, cursor.width, cursor.height, 3, outline);
    if(editing)
      spr.drawRoundRect(cursor.x + 1, cursor.y + 1, cursor.width - 2, cursor.height - 2, 2, outline);
  }
  if(applied) spr.fillRect(panel.x + 3, y + 4, 2, Layout::rowHeight - 9, TFT_GREEN);
  const int available = panel.width - 15 - (stacked ? 0 : spr.textWidth(value, FONT_DEFAULT));
  const int excess = spr.textWidth(label, FONT_DEFAULT) - available;
  int offset = 0;
  if(selected) {
    scrolling = excess > 0;
    if(strcmp(label, scrollLabel)) {
      strlcpy(scrollLabel, label, sizeof(scrollLabel));
      scrollStart = millis();
    }
    if(scrolling) {
      const int steps = (millis() - scrollStart) / ScrollInterval;
      constexpr int pause = 14;
      const int leg = pause + excess;
      const int position = steps % (2 * leg);
      offset = position < leg ? std::max(0, position - pause) :
               excess - std::max(0, position - leg - pause);
    }
  }
  spr.setTextColor(selected ? TH.menu_hl_text : TH.text);
  spr.setTextDatum(TL_DATUM);
  int32_t clipX, clipY, clipWidth, clipHeight;
  spr.getClipRect(&clipX, &clipY, &clipWidth, &clipHeight);
  spr.setClipRect(panel.x + 7, y, available, Layout::rowHeight - 1);
  spr.drawString(label, panel.x + 7 - offset, y + (stacked ? 1 : 5), FONT_DEFAULT);
  spr.setClipRect(clipX, clipY, clipWidth, clipHeight);
  spr.setTextDatum(TR_DATUM);
  spr.drawString(value, panel.x + panel.width - 6, y + (stacked ? 9 : 5), FONT_DEFAULT);
}

void drawOptionList(const Rect &panel, int count, int cursor, int active,
                    const char *(*label)(int), const char *backLabel)
{
  const int visible = panel.height / Layout::rowHeight;
  const int first = firstRow(cursor, count + 1, visible);
  spr.setClipRect(panel.x, panel.y, panel.width, panel.height);
  spr.drawFastVLine(panel.x, panel.y, panel.height, TH.menu_border);
  for(int row = first; row <= count && row < first + visible; ++row)
    drawPanelRow(panel, panel.y + 3 + (row - first) * Layout::rowHeight,
                 row == count ? backLabel : label(row), "", row == cursor, false, false, row == active);
  const int x = panel.x + panel.width - 4;
  if(first) spr.fillTriangle(x - 2, panel.y + 4, x + 2, panel.y + 4, x, panel.y + 1, TH.text_muted);
  if(first + visible <= count) {
    const int y = panel.y + panel.height - 2;
    spr.fillTriangle(x - 2, y - 3, x + 2, y - 3, x, y, TH.text_muted);
  }
  spr.clearClipRect();
}

bool drawNavigation(const Rect &panel, bool czech)
{
  if(!navigationOpen()) return false;
  const int count = pageCount();
  selectedRow = std::min(selectedRow, count);
  int applied = page == Page::Options ? receiverOptions(optionCommand).active : receiverPageSelection(page);
  if(page == Page::Memory && getMemory(memoryIdx).freq) applied = memoryIdx;
#ifdef ATS_ADC1_MOD
  if(page == Page::Decoders) applied = digitalDecoderIndex();
#endif
  const auto labels = [](int row) -> const char * {
#ifdef ATS_ADC1_MOD
    const bool czech = digitalCzech();
    if(page == Page::Decoders) return digitalDecoderName(row);
#else
    constexpr bool czech = false;
#endif
    if(page == Page::Options) return receiverOptions(optionCommand, row).label;
    if(page == Page::Memory || page == Page::MemoryDelete) return memoryLabel(row);
    return receiverPageLabel(page, row, czech);
  };
  drawOptionList(panel, count, selectedRow, applied, labels, czech ? "Zpět" : "Back");
  return true;
}

void drawRadio()
{
#ifdef ATS_ADC1_MOD
  const bool czech = digitalCzech();
#else
  constexpr bool czech = false;
#endif
  const bool dedicated = currentCmd != CMD_NONE && currentCmd != CMD_TUNE && currentCmd != CMD_FREQ;
  const auto focus = currentCmd == CMD_NONE ? radioState.focus() : Focus::Select;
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
  snprintf(text, sizeof(text), "%s %s · VFO %c", getCurrentBand()->bandName, bandModeDesc[currentMode], vfoIdx ? 'B' : 'A');
  spr.setClipRect(area.status.x, area.status.y, 130, area.status.height);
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
  const bool digitTuning = currentCmd == CMD_FREQ || (currentCmd == CMD_NONE && radioState.digitTuning());
  const unsigned digitPosition = digitTuning ? std::min(9u, unsigned(getFreqInputPos()) / 2) : 0;
  const unsigned digitsShown = strlen(text) - 1; // Exclude the decimal point.
  if(digitTuning && digitPosition >= digitsShown) {
    const unsigned padding = digitPosition + 1 - digitsShown;
    memmove(text + padding, text, digitsShown + 2);
    memset(text, '0', padding);
  }
  const auto *frequencyFont = spr.textWidth(text, FONT_DIGITS) + 2 * inset <= content.width ? FONT_DIGITS : FONT_LARGE;
  const int unitWidth = spr.textWidth(unit, FONT_DEFAULT);
  auto drawFrequencyFont = frequencyFont;
  if(spr.textWidth(text, frequencyFont) + unitWidth + 3 * inset > content.width) drawFrequencyFont = FONT_LARGE;
  const int digits = spr.textWidth(text, drawFrequencyFont);
  const int left = center - (digits + inset + unitWidth) / 2;
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TH.freq_text);
  spr.drawString(text, left, content.y + 15, drawFrequencyFont);
  if(digitTuning) {
    int index = strlen(text) - 1;
    for(unsigned remaining = digitPosition; index > 0 && remaining; --remaining) {
      if(text[--index] == '.') --index;
    }
    const char digit = text[index];
    text[index] = '\0';
    const int start = left + spr.textWidth(text, drawFrequencyFont);
    text[index] = digit;
    const char digitText[] = {digit, '\0'};
    const int width = spr.textWidth(digitText, drawFrequencyFont);
    const int y = content.y + 15 + spr.fontHeight(drawFrequencyFont);
    spr.fillRoundRect(start + 1, y, width - 2, 2, 1, pushAndRotate ? TH.freq_hl_sel : TH.freq_hl);
  }
  spr.setTextColor(TH.funit_text);
  spr.drawString(unit, left + digits + inset, content.y + (drawFrequencyFont == FONT_DIGITS ? 48 : 31), FONT_DEFAULT);

  drawSMeter(getStrength(rssi), inset, 82);
  drawStereoIndicator(inset, 82, currentMode == FM && fmStereoIdx != FM_STEREO_MONO && rx.getCurrentPilot());
  snprintf(text, sizeof(text), "%lu Hz", static_cast<unsigned long>(
           digitTuning ? getFreqInputStep() : getCurrentStep()->step));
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
  if(currentCmd == CMD_SCAN) drawScanGraphs(currentFrequency, content.width);
  else drawScale(currentFrequency, content.width);
  spr.clearClipRect();

  if(!panel.width || drawNavigation(panel, czech)) return;
  spr.setClipRect(panel.x, panel.y, panel.width, panel.height);
  spr.drawFastVLine(panel.x, panel.y, panel.height, TH.menu_border);
#ifdef ATS_LOCAL_FM_LAB
  if(currentCmd == CMD_LOCAL_FM_DEV) {
    drawInternetSettings(panel);
    spr.clearClipRect();
    return;
  }
#endif
  char value[36];
  if(const auto *label = editorValue(currentCmd, value, sizeof(value))) {
    const int top = panel.y + 3;
    drawPanelRow(panel, top, label, "", false, false);
    drawPanelRow(panel, top + Layout::rowHeight, value, "", true, true);
    spr.clearClipRect();
    return;
  }
  if(dedicated) {
    spr.clearClipRect();
    drawSideBar(currentCmd, panel.x, panel.y);
    return;
  }
  const uint32_t available = radioAvailability();
  const Definition *rows[radioItems.size()];
  int count = 0, selectedRow = 0;
  for(const auto &item : radioItems) {
    if(!(available & radioItemBit(item.id))) continue;
    if(item.id == radioState.selected()) selectedRow = count;
    rows[count++] = &item;
  }
  const int visible = panel.height / Layout::rowHeight;
  const int first = firstRow(selectedRow, count, visible);
  int y = panel.y + 3;
  for(int i = first; i < count && i < first + visible; ++i) {
    const auto &row = *rows[i];
    const bool selected = row.id == radioState.selected();
    const char *label = czech ? row.czech : row.english;
    const char *value = "";
    if(row.id == Item::Volume) {
      snprintf(text, sizeof(text), "%u", unsigned(volume));
      value = text;
    } else if(row.id == Item::Mute && muteOn(MUTE_MAIN)) value = czech ? "Ano" : "On";
    else if(row.id == Item::Agc) value = agcIdx ? "Off" : "On";
    else if(row.id == Item::Vfo) value = vfoIdx ? "B" : "A";
    else if(currentMode == FM && (row.id == Item::Avc || row.id == Item::SoftMute)) value = "AM/SSB";
    else if(row.id == Item::Mode) value = bandModeDesc[currentMode];
    drawPanelRow(panel, y, label, value, selected, focus == Focus::Edit);
    y += Layout::rowHeight;
  }
  const int x = panel.x + panel.width - 4;
  if(first) spr.fillTriangle(x - 2, panel.y + 4, x + 2, panel.y + 4, x, panel.y + 1, TH.text_muted);
  if(first + visible < count) {
    const int y = panel.y + panel.height - 2;
    spr.fillTriangle(x - 2, y - 3, x + 2, y - 3, x, y, TH.text_muted);
  }
  spr.clearClipRect();
}

} // namespace contextMenu
