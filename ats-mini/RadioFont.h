#pragma once

#include <LovyanGFX.hpp>

namespace radioFont {
class Font final : public lgfx::IFont {
public:
  constexpr Font(const lgfx::BaseFont &original, unsigned role) : original_(original), role_(role) {}

  font_type_t getType() const override { return original_.getType(); }
  void getDefaultMetric(lgfx::FontMetrics *metrics) const override;
  bool updateFontMetric(lgfx::FontMetrics *metrics, uint16_t code) const override;
  size_t drawChar(lgfx::LGFXBase *gfx, int32_t x, int32_t y, uint16_t code,
                  const lgfx::TextStyle *style, lgfx::FontMetrics *metrics, int32_t &filled) const override;

private:
  const lgfx::BaseFont &original_;
  unsigned role_;
};

extern const Font Default;
extern const Font Small;
extern const Font Large;

// Operates on a display copy. Composition and replacement never grow it.
void compose(char *text);
}
