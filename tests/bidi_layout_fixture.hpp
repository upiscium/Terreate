#ifndef TERREATE_TESTS_BIDI_LAYOUT_FIXTURE_HPP
#define TERREATE_TESTS_BIDI_LAYOUT_FIXTURE_HPP

// Hand-built shaped text with bidi levels for the layoutBidiLines and placeBidiLayout tests (#560
// part 2), on the fonts of text_layout_fixture.hpp (at 10 pixels per em: a letter 5 px, a space
// 2.5 px, a line terminator or tab 6 px, ascent 8, descent 2, gap 1). No font file and no bidi
// stage: a glyph per code point, a right to left run (odd level) in reverse, visual order with
// decreasing clusters, as a shaper writes it. In the proxies the letters A..Z stand for Hebrew
// letters (U+05D0 + the letter's index, two bytes each in UTF-8) and a..z are Latin letters.
#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>

#include "text_layout_fixture.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace bidi_layout_fixture {
namespace asset = terreate::asset;
namespace fx = text_layout_fixture;
using namespace terreate::asset;

// Hebrew letters stand for A..Z in the proxies.
inline char32_t fromProxy(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char32_t>(0x05D0 + (c - 'A'))
                              : static_cast<char32_t>(c);
}
inline char toProxy(char32_t cp) {
  if (cp >= 0x05D0 && cp < 0x05D0 + 26)
    return static_cast<char>('A' + (cp - 0x05D0));
  if (cp == U' ')
    return '_';
  if (cp == U'\n' || cp == U'\t')
    return '$';
  return static_cast<char>(cp);
}

struct Piece {
  std::string proxy; // A..Z Hebrew, others as they are
  std::uint8_t level;
  std::uint32_t font = 1;
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
inline std::int32_t advanceOf(std::uint32_t font, char32_t cp) {
  if (cp == U' ')
    return fx::spaceAdvance(font);
  if (cp == U'\n' || cp == U'\t')
    return fx::terminatorAdvance(font);
  return fx::letterAdvance(font);
}

struct Built {
  ShapeResult shaped;
  std::string text;
  std::vector<char32_t> chars;       // per code point
  std::vector<std::uint32_t> begins; // byte offset of each code point
  std::vector<std::uint32_t> run_of; // run of each code point
};

// One glyph per code point. A right to left run (odd level) lists them in reverse. The glyph id is
// the code point, or its index plus one when `ids_by_index`.
inline Built build(const std::vector<Piece> &pieces, bool ids_by_index = false) {
  Built built;
  for (const Piece &piece : pieces) {
    ShapedRun run;
    run.font = FontId{piece.font};
    run.units = FontUnits{piece.font == 1 ? std::uint16_t{1000} : std::uint16_t{2048}};
    run.direction = (piece.level & 1U) != 0 ? Direction::rtl : Direction::ltr;
    run.script = kScriptLatn;
    run.bidi_level = piece.level;
    run.text_begin = static_cast<std::uint32_t>(built.text.size());
    const std::size_t first = built.chars.size();
    for (const char c : piece.proxy) {
      const char32_t cp = fromProxy(c);
      built.begins.push_back(static_cast<std::uint32_t>(built.text.size()));
      built.chars.push_back(cp);
      built.run_of.push_back(static_cast<std::uint32_t>(built.shaped.runs.size()));
      if (!encodeUtf8(cp, built.text))
        built.text.clear();
    }
    run.text_end = static_cast<std::uint32_t>(built.text.size());
    run.glyph_begin = static_cast<std::uint32_t>(built.shaped.glyphs.size());
    const std::size_t count = built.chars.size() - first;
    for (std::size_t k = 0; k < count; ++k) {
      const std::size_t at = first + (run.direction == Direction::rtl ? count - 1 - k : k);
      ShapedGlyph glyph;
      const std::uint32_t id = ids_by_index ? static_cast<std::uint32_t>(at) + 1U
                                            : static_cast<std::uint32_t>(built.chars[at]);
      glyph.glyph = {FontId{piece.font}, GlyphId{id}};
      glyph.x_advance = advanceOf(piece.font, built.chars[at]);
      glyph.cluster = built.begins[at];
      built.shaped.glyphs.push_back(glyph);
    }
    run.glyph_end = static_cast<std::uint32_t>(built.shaped.glyphs.size());
    built.shaped.runs.push_back(run);
  }
  return built;
}

// A value that is not an enumerator, to test that it is refused.
template <typename E> E invalidEnum(std::underlying_type_t<E> value) {
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  return static_cast<E>(value);
}

inline std::vector<BidiParagraph> oneParagraph(const Built &built, std::uint8_t level) {
  return {{0, static_cast<std::uint32_t>(built.text.size()), level}};
}

inline std::vector<asset::BreakOpportunity> simpleBreaks(const std::string &text) {
  std::vector<asset::BreakOpportunity> out;
  const auto made = asset::simpleBreakOpportunities(text, asset::Utf8Policy::error,
                                                    asset::defaultShapeLimits(), out);
  if (!made)
    out.clear();
  return out;
}

} // namespace bidi_layout_fixture

#endif // TERREATE_TESTS_BIDI_LAYOUT_FIXTURE_HPP
