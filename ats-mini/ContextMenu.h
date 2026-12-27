#pragma once

#include <array>
#include <cstdint>

namespace contextMenu {

struct Rect { int x, y, width, height; };
struct Layout {
  static constexpr int rowHeight = 21;
  Rect status, content, panel;
};

inline constexpr Layout layout(int width, int height, bool fullscreen = false)
{
  const int panelWidth = fullscreen ? 0 : 112;
  const int split = width - panelWidth;
  return {{0, 0, width, 16}, {0, 16, split, height - 16}, {split, 16, panelWidth, height - 16}};
}

enum class Item { Tune, Volume, Mute, Frequency, Tools, Fullscreen, Sleep };
enum class Kind { Continuous, Action, Navigation };
enum class Focus { Select, Edit, Fullscreen };
enum class Action { None, Tune, Volume, Mute, Frequency, Tools, Sleep };

enum class DecoderItem : uint8_t {
  Run, Mode, Tune, Volume, Mute, Settings, History, Channel, View, Map, Fullscreen, Back, Count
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

void drawPanelRow(const Rect &panel, int y, const char *label, const char *value, bool selected, bool editing);

struct Definition {
  Item id;
  Kind kind;
  Action action;
  const char *english, *czech;
};

inline constexpr std::array<Definition, 7> radioItems{{
  {Item::Tune, Kind::Continuous, Action::Tune, "Tune", "Ladění"},
  {Item::Volume, Kind::Continuous, Action::Volume, "Volume", "Hlasitost"},
  {Item::Mute, Kind::Action, Action::Mute, "Mute", "Ztlumit"},
  {Item::Frequency, Kind::Navigation, Action::Frequency, "Frequency", "Frekvence"},
  {Item::Tools, Kind::Navigation, Action::Tools, "Tools", "Nástroje"},
  {Item::Fullscreen, Kind::Navigation, Action::None, "Fullscreen", "Celá plocha"},
  {Item::Sleep, Kind::Action, Action::Sleep, "Sleep", "Uspat"},
}};

class State {
public:
  Item selected() const { return radioItems[index_].id; }
  Focus focus() const { return focus_; }

  Action rotate(int16_t delta)
  {
    if(!delta) return Action::None;
    if(focus_ == Focus::Fullscreen) return Action::Tune;
    if(focus_ == Focus::Edit) return radioItems[index_].action;
    const int count = radioItems.size();
    index_ = (index_ + delta % count + count) % count;
    return Action::None;
  }

  Action click()
  {
    if(focus_ != Focus::Select) {
      focus_ = Focus::Select;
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
    if(focus_ == Focus::Select) {
      index_ = 0;
      focus_ = Focus::Edit;
    } else focus_ = Focus::Select;
  }

private:
  int index_ = 0;
  Focus focus_ = Focus::Edit;
};

extern State radioState;
bool active();
void drawRadio();

} // namespace contextMenu
