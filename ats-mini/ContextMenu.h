#pragma once

#include <array>
#include <cstdint>

namespace contextMenu {

struct Rect { int x, y, width, height; };
struct Layout {
  static constexpr int rowHeight = 18;
  Rect status, content, panel;
};

inline constexpr Layout layout(int width, int height, bool fullscreen = false)
{
  const int panelWidth = fullscreen ? 0 : 88;
  const int split = width - panelWidth;
  return {{0, 0, width, 16}, {0, 16, split, height - 16}, {split, 16, panelWidth, height - 16}};
}

enum class Item { Tune, Volume, Decoders, InternetRadio, Seek, Scan, Memory, Settings,
                  Mute, Agc, Bandwidth, Avc, Band, Mode, Squelch, SoftMute, Vfo, Step, Fullscreen, Sleep };
enum class Kind { Continuous, Action, Navigation };
enum class Focus { Select, Edit, Fullscreen };
enum class Hold { None, Short, Long };
enum class Action { None, Tune, Volume, Decoders, InternetRadio, Seek, Scan, Memory, Settings,
                    Mute, Agc, Bandwidth, Avc, Band, Mode, Squelch, SoftMute, Vfo, Step, Sleep };
enum class Page { Closed, Options, Agc, Attenuation, Bandwidth, Vfo, VfoCopy, Settings, Decoders, Memory, MemoryDelete };

enum class DecoderItem : uint8_t {
  Run, Mode, Tune, Volume, Mute, FocusTone, AutoTone, Settings, History, Channel, View, Map, Fullscreen, Back, Count
};

inline constexpr unsigned decoderBit(DecoderItem item) { return 1u << unsigned(item); }

class DecoderState {
public:
  DecoderItem selected = DecoderItem::Run;
  Focus focus = Focus::Select;

  void update(unsigned available)
  {
    if(!(available & decoderBit(selected))) {
      selected = DecoderItem::Run;
      if(focus == Focus::Edit) focus = Focus::Select;
      if(available && !(available & decoderBit(selected))) {
        while(!(available & decoderBit(selected)) && selected != DecoderItem::Count)
          selected = DecoderItem(unsigned(selected) + 1);
      }
    }
  }

  void move(int delta, unsigned available)
  {
    if(focus != Focus::Select || !delta || !available) return;
    constexpr int size = int(DecoderItem::Count);
    const int step = delta > 0 ? 1 : -1;
    int index = int(selected);
    while(delta && index + step >= 0 && index + step < size) {
      index += step;
      const auto item = DecoderItem(index);
      if(available & decoderBit(item)) {
        selected = item;
        delta -= step;
      }
    }
  }

  bool back()
  {
    if(focus == Focus::Select) return false;
    focus = Focus::Select;
    return true;
  }
};

inline constexpr int firstRow(int selected, int count, int visible)
{
  const int centered = selected - visible / 2;
  const int last = count > visible ? count - visible : 0;
  return centered < 0 ? 0 : centered > last ? last : centered;
}

void drawPanelRow(const Rect &panel, int y, const char *label, const char *value, bool selected, bool editing,
                  bool stacked = false, bool applied = false);
void beginPanelFrame();
bool tick(uint32_t now);
bool navigationOpen();
void openNavigation(Page page);
void navigate(int16_t amount, bool back, Hold hold = Hold::None);
bool drawNavigation(const Rect &panel, bool czech);
int receiverPageCount(Page page);
int receiverPageSelection(Page page);
const char *receiverPageLabel(Page page, int row, bool czech);
void openReceiverPageItem(Page page, int row);
void openMainItem(Action action);
void adoptLegacyMenu();
struct Options {
  int count = 0;
  int active = -1;
  const char *label = nullptr;
};
Options receiverOptions(uint16_t command, int row = -1);
void applyReceiverOption(uint16_t command, int row);
void drawOptionList(const Rect &panel, int count, int cursor, int active,
                    const char *(*label)(int), const char *backLabel = "Back");

struct Definition {
  Item id;
  Kind kind;
  Action action;
  const char *english, *czech;
};

inline constexpr uint32_t radioItemBit(Item item) { return 1u << unsigned(item); }

inline constexpr std::array<Definition, 20> radioItems{{
  {Item::Tune, Kind::Continuous, Action::Tune, "Tune", "Ladění"},
  {Item::Volume, Kind::Continuous, Action::Volume, "Volume", "Hlasitost"},
  {Item::Decoders, Kind::Navigation, Action::Decoders, "Decoders", "Dekodéry"},
  {Item::InternetRadio, Kind::Navigation, Action::InternetRadio, "Internet radio", "Internetové rádio"},
  {Item::Seek, Kind::Navigation, Action::Seek, "Seek", "Vyhledat"},
  {Item::Scan, Kind::Navigation, Action::Scan, "Scan", "Projít pásmo"},
  {Item::Memory, Kind::Navigation, Action::Memory, "Memory", "Paměti"},
  {Item::Settings, Kind::Navigation, Action::Settings, "Settings", "Nastavení"},
  {Item::Mute, Kind::Action, Action::Mute, "Mute", "Ztlumit"},
  {Item::Agc, Kind::Navigation, Action::Agc, "AGC", "AGC"},
  {Item::Bandwidth, Kind::Navigation, Action::Bandwidth, "Bandwidth", "Šířka filtru"},
  {Item::Avc, Kind::Navigation, Action::Avc, "AVC", "AVC"},
  {Item::Band, Kind::Navigation, Action::Band, "Band", "Pásmo"},
  {Item::Mode, Kind::Navigation, Action::Mode, "Mode", "Modulace"},
  {Item::Squelch, Kind::Navigation, Action::Squelch, "Squelch", "Šumová brána"},
  {Item::SoftMute, Kind::Navigation, Action::SoftMute, "SoftMute", "Potlačení šumu"},
  {Item::Vfo, Kind::Navigation, Action::Vfo, "VFO A/B", "VFO A/B"},
  {Item::Step, Kind::Navigation, Action::Step, "Step", "Krok"},
  {Item::Fullscreen, Kind::Navigation, Action::None, "Fullscreen", "Celá plocha"},
  {Item::Sleep, Kind::Action, Action::Sleep, "Sleep", "Uspat"},
}};

class State {
public:
  Item selected() const { return radioItems[index_].id; }
  Focus focus() const { return focus_; }
  bool tuning() const { return focus_ == Focus::Fullscreen || (focus_ == Focus::Edit && selected() == Item::Tune); }
  bool digitTuning() const { return tuning() && digitTuning_; }
  void selectDigit() { digitTuning_ = true; }

  Action rotate(int16_t delta, uint32_t available = UINT32_MAX)
  {
    if(!delta) return Action::None;
    if(focus_ == Focus::Fullscreen) return Action::Tune;
    if(focus_ == Focus::Edit) return radioItems[index_].action;
    constexpr int size = radioItems.size();
    int count = 0;
    for(const auto &item : radioItems)
      if(available & radioItemBit(item.id)) ++count;
    if(!count) return Action::None;
    const int step = delta > 0 ? 1 : -1;
    for(int left = delta % count; left; ) {
      index_ = (index_ + step + size) % size;
      if(available & radioItemBit(selected())) left -= step;
    }
    return Action::None;
  }

  Action click()
  {
    if(focus_ != Focus::Select) {
      focus_ = Focus::Select;
      digitTuning_ = false;
      return Action::None;
    }
    const auto &item = radioItems[index_];
    if(item.kind == Kind::Continuous) focus_ = Focus::Edit;
    else if(item.id == Item::Fullscreen) focus_ = Focus::Fullscreen;
    else return item.action;
    return Action::None;
  }

  void back()
  {
    digitTuning_ = false;
    if(focus_ == Focus::Select) {
      index_ = 0;
      focus_ = Focus::Edit;
    } else focus_ = Focus::Select;
  }

private:
  int index_ = 0;
  Focus focus_ = Focus::Edit;
  bool digitTuning_ = false;
};

extern State radioState;
uint32_t radioAvailability();
bool active();
bool radioEditor();
const char *editorValue(uint16_t command, char *value, unsigned capacity);
void drawInternetSettings(const Rect &panel);
void drawRadio();

} // namespace contextMenu
