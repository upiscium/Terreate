#ifndef TERREATE_TESTS_BIDI_EXAMPLE_FIXTURE_HPP
#define TERREATE_TESTS_BIDI_EXAMPLE_FIXTURE_HPP

// The font and the paragraph of the bidi case of tests/test_example_text_scene.cpp (#560 part 2).
// No font file with Hebrew or Arabic glyphs is available to the tests, so this is the fixture font
// of font_fixture_builder.hpp (the glyphs 1 space, 2 'A', 3 'B', 4 'C', 5 'D', 6 'E', and the
// extra outline glyphs 7 'F' and 8 'G') with a REPLACEMENT cmap that maps three Hebrew letters and
// the two brackets onto them. The letters are only stand-ins: the shapes are the fixture's boxes,
// but the code points are real Hebrew (class R) and real brackets, so the bidi stage, the shaper
// (which mirrors the brackets of a right to left run through the cmap) and the layout do what they
// do for Hebrew text. Every glyph is 1024 font units wide (a letter at 32 px per em is 32 px), the
// space 512 (16 px).
//
//   U+05D0 -> 2 (the fixture's solid box)  U+05D1 -> 5  U+05D2 -> 6   '(' -> 7  ')' -> 8   ' ' -> 1
//   'A' -> 3  'B' -> 4
//   '0' -> 3  '1' -> 4   (the digits of the frame counter, drawn as letters)
//
// Std-only, no HarfBuzz and no ICU.
#include <cstdint>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "font_fixture_builder.hpp"
#include "font_layout_fixture.hpp"

namespace bidi_example_fixture {
namespace fx = terreate::tests::fontfixture;

inline constexpr std::uint32_t glyph_space = 1;
inline constexpr std::uint32_t glyph_a = 3;
inline constexpr std::uint32_t glyph_b = 4;
inline constexpr std::uint32_t glyph_alef = 2;
inline constexpr std::uint32_t glyph_bet = 5;
inline constexpr std::uint32_t glyph_gimel = 6;
inline constexpr std::uint32_t glyph_open = 7;  // the glyph of '('
inline constexpr std::uint32_t glyph_close = 8; // the glyph of ')'

[[nodiscard]] inline fx::Bytes font() {
  const std::map<std::uint16_t, std::uint16_t> cmap{
      {0x0020, glyph_space}, {0x0028, glyph_open}, {0x0029, glyph_close}, {0x0030, glyph_a},
      {0x0031, glyph_b},     {0x0041, glyph_a},    {0x0042, glyph_b},     {0x05D0, glyph_alef},
      {0x05D1, glyph_bet},   {0x05D2, glyph_gimel}};
  std::vector<fx::detail::Table> tables;
  tables.push_back({"cmap", fx::layout::buildCmap4(cmap)});
  return fx::layout::withTables(fx::build({.extra_outline_glyphs = true}), std::move(tables));
}

// Three Hebrew words and Latin: "אבג בא(ג)ב גאב AB" (alef bet gimel, bet alef open gimel close
// bet, gimel alef bet, then A B). The first strong character is Hebrew, so the paragraph is right
// to left; "AB" is level 2. Bytes: the first word 0..5, a space 6, the second word 7..16 (the
// brackets are one byte), a space 17, the third word 18..23, a space 24, "AB" 25..26.
inline constexpr std::string_view paragraph = "אבג בא(ג)ב גאב AB";

} // namespace bidi_example_fixture

#endif // TERREATE_TESTS_BIDI_EXAMPLE_FIXTURE_HPP
