#include "RadioFont.h"

#include <algorithm>

namespace radioFont {
namespace {
struct Glyph {
  uint16_t code;
  uint16_t offset[3];
  uint8_t advance[3];
};
struct Composition {
  uint32_t pair;
  uint16_t result;
};

#include "RadioFontGlyphs.inc"

const Glyph *lookup(uint16_t code)
{
  const auto *end = glyphs + sizeof(glyphs) / sizeof(*glyphs);
  const auto *found = std::lower_bound(glyphs, end, code,
      [](const Glyph &glyph, uint16_t value) { return glyph.code < value; });
  return found != end && found->code == code ? found : nullptr;
}

uint16_t composition(uint16_t base, uint16_t mark)
{
  const uint32_t key = (uint32_t(base) << 16) | mark;
  const auto *end = compositions + sizeof(compositions) / sizeof(*compositions);
  const auto *found = std::lower_bound(compositions, end, key,
      [](const Composition &entry, uint32_t value) { return entry.pair < value; });
  return found != end && found->pair == key ? found->result : 0;
}

uint16_t decode(const char *&text)
{
  const uint8_t first = *text++;
  if(first < 0x80) return first;
  const unsigned length = first >= 0xc2 && first <= 0xdf ? 2 :
                         first >= 0xe0 && first <= 0xef ? 3 :
                         first >= 0xf0 && first <= 0xf4 ? 4 : 0;
  if(!length) return '?';
  uint32_t value = first & (0x7f >> length);
  for(unsigned i = 1; i < length; ++i) {
    const uint8_t next = *text;
    if((next & 0xc0) != 0x80) return '?';
    value = (value << 6) | (next & 63);
    ++text;
  }
  if(length == 4 || (length == 3 && value < 0x800) || (value >= 0xd800 && value <= 0xdfff)) return '?';
  return value;
}

char *encode(char *out, uint16_t code)
{
  if(code >= 0x800) *out++ = char(0xe0 | (code >> 12));
  if(code >= 0x80) *out++ = char((code < 0x800 ? 0xc0 : 0x80) | ((code >> 6) & 63));
  *out++ = char(code < 0x80 ? code : 0x80 | (code & 63));
  return out;
}
}

const Font Default{lgfx::fonts::Font0, 0};
const Font Small{lgfx::fonts::Font2, 1};
const Font Large{lgfx::fonts::Font4, 2};

void Font::getDefaultMetric(lgfx::FontMetrics *metrics) const
{
  original_.getDefaultMetric(metrics);
}

bool Font::updateFontMetric(lgfx::FontMetrics *metrics, uint16_t code) const
{
  if(code < 128) return original_.updateFontMetric(metrics, code);
  const auto *glyph = lookup(code);
  if(!glyph) return original_.updateFontMetric(metrics, '?');
  metrics->x_advance = metrics->width = glyph->advance[role_];
  return true;
}

size_t Font::drawChar(lgfx::LGFXBase *gfx, int32_t x, int32_t y, uint16_t code,
                      const lgfx::TextStyle *style, lgfx::FontMetrics *metrics, int32_t &filled) const
{
  if(code < 128) return original_.drawChar(gfx, x, y, code, style, metrics, filled);
  const auto *glyph = lookup(code);
  if(!glyph) return original_.drawChar(gfx, x, y, '?', style, metrics, filled);
  const auto *bits = bitmaps[role_] + glyph->offset[role_];
  // A one-glyph native RLE font keeps the original sprite drawing semantics.
  const lgfx::RLEfont bitmap{&bits, &glyph->advance[role_], 0, original_.height, original_.baseline};
  return bitmap.drawChar(gfx, x, y, ' ', style, metrics, filled);
}

void compose(char *text)
{
  auto *out = text;
  const char *input = text;
  while(*input) {
    auto code = decode(input);
    while(*input) {
      auto *next = input;
      const auto mark = decode(next);
      if(mark < 0x300 || mark > 0x36f) break;
      if(const auto combined = composition(code, mark)) code = combined;
      input = next;
    }
    if(code < 0x300 || code > 0x36f) out = encode(out, code);
  }
  *out = 0;
}
}
