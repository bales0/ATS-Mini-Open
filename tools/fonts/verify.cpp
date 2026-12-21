// Host raster check using LovyanGFX sprites. See NOTICE.md for the setup.
#include "RadioFont.h"
#include "RdsText.h"
#include "dsp/local_fm/icy_stream.h"
#include "dsp/local_fm/radio_text.h"

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
constexpr int Width = 320, Height = 170;

void require(bool condition, const char *what)
{
  if(!condition) throw std::runtime_error(what);
}

void save(lgfx::LGFX_Sprite &sprite, const std::filesystem::path &file)
{
  std::ofstream out(file, std::ios::binary);
  out << "P6\n" << sprite.width() << ' ' << sprite.height() << "\n255\n";
  for(int y = 0; y < sprite.height(); ++y) {
    for(int x = 0; x < sprite.width(); ++x) {
      const auto rgb = sprite.readPixelRGB(x, y);
      char pixel[] = {char(rgb.r), char(rgb.g), char(rgb.b)};
      out.write(pixel, sizeof(pixel));
    }
  }
  require(bool(out), "could not save sprite");
}

void draw(lgfx::LGFX_Sprite &sprite, const char *text, const lgfx::IFont *font, int variant)
{
  sprite.clearClipRect();
  sprite.fillScreen(0x102536u);
  sprite.setTextColor(0xece274u, variant & 1 ? 0x262626u : 0xece274u);
  sprite.setTextSize(variant & 2 ? .75f : 1);
  sprite.setTextPadding(variant & 4 ? 61 : 0);
  sprite.setTextDatum(variant & 4 ? lgfx::MC_DATUM : lgfx::TL_DATUM);
  if(variant & 8) sprite.setClipRect(29, 22, 126, 16);
  sprite.drawString(text, 24, 21, font);
}

void verifyText()
{
  char rds[4] = "!";
  const char ebu[] = {7, char(0xa9), 0};
  rds::toUtf8(ebu, rds, sizeof(rds), 2);
  require(!std::strcmp(rds, "Ș"), "RDS emitted a split Euro glyph or lost Ș");
  rds::toUtf8(ebu, rds, 0, 2);
  require(!std::strcmp(rds, "Ș"), "zero-length destination modified");
  rds::toUtf8(ebu, rds, 2, 2);
  require(!*rds, "RDS emitted a split two-byte glyph");

  char metadata[48];
  ats::localfm::copyRadioText(metadata, sizeof(metadata), "\x8e\x80");
  require(!std::strcmp(metadata, "Ž€"), "Windows-1252 conversion");
  ats::localfm::copyRadioText(metadata, 3, "€");
  require(!*metadata, "metadata emitted a split three-byte glyph");
  char decomposed[] = "Příliš Ş Ώ";
  radioFont::compose(decomposed);
  require(!std::strcmp(decomposed, "Příliš Ş Ώ"), "display composition");
  char malformed[] = "\xed\xa0\x80" "B\xe2";
  radioFont::compose(malformed);
  require(!std::strcmp(malformed, "?B?"), "display invalid UTF-8 fallback");
  char supplementary[] = "Text 😀";
  radioFont::compose(supplementary);
  require(!std::strcmp(supplementary, "Text ?"), "display supplementary fallback");

  ats::localfm::IcyStream icy;
  icy.reset(1);
  std::string payload = "StreamTitle='São Paulo – Ж';";
  payload.resize((payload.size() + 15) / 16 * 16);
  auto sink = [](void *, const std::uint8_t *, std::size_t n) { return n; };
  std::uint8_t header[] = {0, static_cast<std::uint8_t>(payload.size() / 16)};
  icy.push(header, 1, sink, nullptr);
  icy.push(header + 1, 1, sink, nullptr);
  for(unsigned char byte : payload) icy.push(&byte, 1, sink, nullptr);
  require(icy.title() == "São Paulo – Ж", "split ICY bytes lost UTF-8");
}
}

int main(int argc, char **argv)
{
  if(argc != 2) return 2;
  const std::filesystem::path path(argv[1]);
  std::filesystem::create_directories(path);
  lgfx::LGFX_Sprite before, after;
  before.setColorDepth(16);
  after.setColorDepth(16);
  require(before.createSprite(Width, Height) && after.createSprite(Width, Height), "sprite allocation");
  const std::array<const lgfx::IFont*, 3> native{&lgfx::fonts::Font0, &lgfx::fonts::Font2, &lgfx::fonts::Font4};
  const std::array<const lgfx::IFont*, 3> extended{&radioFont::Default, &radioFont::Small, &radioFont::Large};
  unsigned comparisons = 0;
  for(unsigned role = 0; role < native.size(); ++role) {
    for(unsigned code = 32; code <= 127; ++code) {
      char glyph[] = {char(code), 0};
      const char *text = code == 127 ? "ATS Mini / 14 230 kHz. () AZxy" : glyph;
      for(int variant = 0; variant < 16; ++variant) {
        draw(before, text, native[role], variant);
        draw(after, text, extended[role], variant);
        require(before.fontHeight(native[role]) == after.fontHeight(extended[role]), "ASCII height");
        require(before.textWidth(text, native[role]) == after.textWidth(text, extended[role]), "ASCII width");
        require(!std::memcmp(before.getBuffer(), after.getBuffer(), Width * Height * 2), "ASCII raster");
        ++comparisons;
      }
    }
  }
  verifyText();
  for(const auto *font : extended) {
    for(const char *sample : {"Příliš žluťoučký kůň", "Ľúbim ťa", "Zażółć gęślą jaźń",
                              "Straße", "Ångström", "őű", "ȘȚ", "€ – „text“", "Αθήνα", "Київ"}) {
      after.clearClipRect();
      after.setTextSize(1);
      after.setTextPadding(0);
      after.setTextDatum(lgfx::TL_DATUM);
      require(after.drawString(sample, 0, 0, font) == after.textWidth(sample, font), "Unicode width");
    }
    draw(before, "?", font, 0);
    draw(after, "中", font, 0);
    require(!std::memcmp(before.getBuffer(), after.getBuffer(), Width * Height * 2), "unsupported glyph fallback");
  }

  for(int variant = 0; variant < 3; ++variant) {
    const bool localized = variant == 1;
    const bool unicode = variant == 2;
    const auto &fonts = unicode ? extended : native;
    after.clearClipRect();
    after.fillScreen(0x102536u);
    after.setTextDatum(lgfx::TL_DATUM);
    after.setTextPadding(0);
    after.setTextSize(1);
    after.setTextColor(0xd0ecf0u);
    after.drawString("FM / RDS", 10, 4, fonts[1]);
    after.setTextSize(localized ? 2 : 1);
    after.drawString(unicode ? "Český rozhlas – Rádio" : "Cesky rozhlas - Radio", 10, 28,
                     localized ? &lgfx::fonts::efontJA_12 : fonts[2]);
    after.setTextSize(1);
    after.drawString(unicode ? "Příliš žluťoučký kůň úpěl ďábelské ódy." : "Prilis zlutoucky kun upel dabelske ody.",
                     10, 56, localized ? &lgfx::fonts::efontJA_12 : fonts[1]);
    after.drawString(unicode ? "Ľúbim ťa · Zażółć gęślą jaźń · Straße · Ångström" : "Station list / program",
                     10, 79, fonts[0]);
    after.drawString(unicode ? "őű · ȘȚ · € – „text“ · Ελληνικά · Русский" : "Status: RDS / ICY / USB",
                     10, 93, fonts[0]);
    after.drawString(unicode ? "Łódź · Göteborg · Αθήνα · Київ" : "Stream title / metadata",
                     10, 113, localized ? &lgfx::fonts::efontJA_12 : fonts[1]);
    save(after, path / (variant == 0 ? "roles-before.ppm" : variant == 1 ? "roles-efont.ppm" : "roles-unicode.ppm"));
  }
  std::cout << comparisons << " identical ASCII renders with matching metrics; RDS, UTF-8 and ICY checks passed\n";
  after.setTextSize(1);
  after.setTextDatum(lgfx::TL_DATUM);
  const char *sample = "Příliš žluťoučký kůň / Αθήνα";
  constexpr unsigned Runs = 10000;
  for(const auto *font : {static_cast<const lgfx::IFont*>(&lgfx::fonts::efontJA_12), extended[1]}) {
    size_t checksum = 0;
    const auto start = std::chrono::steady_clock::now();
    for(unsigned i = 0; i < Runs; ++i) checksum += after.textWidth(sample, font);
    const auto measured = std::chrono::steady_clock::now();
    for(unsigned i = 0; i < Runs; ++i) checksum += after.drawString(sample, 10, 12, font);
    const auto drawn = std::chrono::steady_clock::now();
    using Microseconds = std::chrono::duration<double, std::micro>;
    std::cout << (font == extended[1] ? "Font2 Unicode" : "efontJA_12")
              << " host textWidth us=" << Microseconds(measured - start).count() / Runs
              << " drawString us=" << Microseconds(drawn - measured).count() / Runs
              << " checksum=" << checksum << '\n';
  }
}
