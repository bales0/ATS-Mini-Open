#include "../ContextMenu.h"
#include <cassert>

int main()
{
  using namespace contextMenu;
  constexpr auto standard = layout(320, 170);
  static_assert(standard.status.height == 16 && standard.content.width == 208);
  static_assert(standard.panel.x == 208 && standard.panel.width == 112 && standard.panel.height == 154);
  static_assert(radioItems.size() * Layout::rowHeight <= standard.panel.height);
  static_assert(layout(320, 170, true).content.width == 320 && !layout(320, 170, true).panel.width);

  State menu;
  assert(menu.focus() == Focus::Edit && menu.selected() == Item::Tune);
  assert(menu.rotate(20) == Action::Tune);
  assert(menu.rotate(0) == Action::None);
  assert(menu.click() == Action::None && menu.focus() == Focus::Select);
  assert(menu.rotate(1) == Action::None && menu.selected() == Item::Volume);
  assert(menu.click() == Action::None && menu.focus() == Focus::Edit);
  assert(menu.rotate(-32000) == Action::Volume);
  menu.back();
  assert(menu.focus() == Focus::Select && menu.selected() == Item::Volume);
  assert(menu.rotate(1) == Action::None && menu.click() == Action::Mute);
  assert(menu.rotate(1) == Action::None && menu.click() == Action::Frequency);
  assert(menu.rotate(1) == Action::None && menu.click() == Action::Tools);
  assert(menu.rotate(1) == Action::None && menu.click() == Action::None && menu.focus() == Focus::Fullscreen);
  assert(menu.rotate(1) == Action::Tune);
  assert(menu.click() == Action::None && menu.focus() == Focus::Select && menu.selected() == Item::Fullscreen);
  assert(menu.rotate(1) == Action::None && menu.click() == Action::Sleep);
  assert(menu.rotate(32767) == Action::None && menu.selected() == Item::Sleep);
  assert(menu.rotate(-32768) == Action::None && menu.selected() == Item::Fullscreen);
  menu.back();
  assert(menu.focus() == Focus::Edit && menu.selected() == Item::Tune);

  constexpr auto stopped = decoderBit(DecoderItem::Run) | decoderBit(DecoderItem::Mode) |
                           decoderBit(DecoderItem::Volume) | decoderBit(DecoderItem::Fullscreen) |
                           decoderBit(DecoderItem::Back);
  constexpr auto receiving = decoderBit(DecoderItem::Run) | decoderBit(DecoderItem::History) |
                             decoderBit(DecoderItem::Fullscreen) | decoderBit(DecoderItem::Back);
  DecoderState decoder;
  assert(decoder.selected == DecoderItem::Run && decoder.focus == Focus::Select);
  decoder.move(2, stopped);
  assert(decoder.selected == DecoderItem::Volume);
  decoder.focus = Focus::Edit;
  decoder.move(2, stopped);
  assert(decoder.selected == DecoderItem::Volume);
  decoder.update(receiving);
  assert(decoder.selected == DecoderItem::Run && decoder.focus == Focus::Select);
  decoder.move(32767, receiving);
  assert(decoder.selected == DecoderItem::Back);
  decoder.move(-2, receiving);
  assert(decoder.selected == DecoderItem::History);
  decoder.focus = Focus::Fullscreen;
  assert(decoder.back() && decoder.selected == DecoderItem::History && decoder.focus == Focus::Select);
  assert(!decoder.back());
  decoder.update(stopped & ~decoderBit(DecoderItem::Run));
  assert(decoder.selected == DecoderItem::Mode);
  static_assert(firstRow(0, 12, 7) == 0 && firstRow(6, 12, 7) == 3 && firstRow(11, 12, 7) == 5);
  static_assert(firstRow(2, 4, 7) == 0);
}
