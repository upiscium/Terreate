#ifndef TERREATE_TESTS_BIDI_SHAPING_FIXTURE_HPP
#define TERREATE_TESTS_BIDI_SHAPING_FIXTURE_HPP

// Hand-built fonts and a small right-to-left capable shaper for the bidi tests (#560), with no font
// file. Font 1 (1000 units per em) covers ASCII, Hebrew (U+05D0..U+05EA) and the Arabic block
// U+0600..U+06FF except the Arabic-Indic digits; font 2 (2048 units per em) covers only the
// Arabic-Indic digits U+0660..U+0669 and is the fallback. A glyph id is the code point (0 for a
// code point the face does not cover), and every advance is 500 units in font 1, 1000 in font 2
// (the code points are told apart by their glyph ids and clusters, not by their advances).
#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shaper.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace bidi_shaping_fixture {
namespace asset = terreate::asset;

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
inline asset::FontFace makeFace(std::uint32_t id, std::uint16_t units,
                                std::vector<asset::CodepointRange> ranges) {
  asset::FontFace face;
  face.id = asset::FontId{id};
  face.units = asset::FontUnits{units};
  face.metrics.ascender = 800;
  face.metrics.descender = -200;
  face.glyph_count = 0x10000;
  face.coverage.ranges = std::move(ranges);
  return face;
}

inline asset::FontSet makeSet() {
  asset::FontSet set;
  set.faces.push_back(
      makeFace(1, 1000, {{0x20, 0x7E}, {0x5D0, 0x5EA}, {0x600, 0x65F}, {0x66A, 0x6FF}}));
  set.faces.push_back(makeFace(2, 2048, {{0x660, 0x669}}));
  set.fallback_chain = {asset::FontId{2}};
  return set;
}

struct Source {
  terreate::Result<asset::GlyphId> glyphIndex(asset::FontId font, char32_t codepoint) const {
    const auto value = static_cast<std::uint32_t>(codepoint);
    const bool covered =
        font.value == 1 ? ((value >= 0x20 && value <= 0x7E) || (value >= 0x5D0 && value <= 0x5EA) ||
                           (value >= 0x600 && value <= 0x65F) || (value >= 0x66A && value <= 0x6FF))
                        : (value >= 0x660 && value <= 0x669);
    return asset::GlyphId{covered ? value : 0};
  }
  terreate::Result<std::int32_t> glyphAdvance(asset::FontId font, asset::GlyphId) const {
    return font.value == 1 ? 500 : 1000;
  }
};

// A shaper that serves both directions: the SimpleShaper's glyphs, and for an rtl run (the
// direction in the hints) in the reverse, visual order with the clusters decreasing, as the
// contract wants. It counts its calls and records the directions it was asked for.
class LevelShaper {
public:
  explicit LevelShaper(asset::GlyphSourceView source) : simple_(source) {}

  [[nodiscard]] static constexpr auto capabilities() noexcept -> asset::ShaperCapabilities {
    asset::ShaperCapabilities caps;
    caps.bidi = true;
    return caps;
  }

  terreate::Result<void> operator()(const asset::TextRun &run,
                                    std::span<const asset::DecodedCodepoint> codepoints,
                                    const asset::RunShapeHints &hints, asset::ShapedRunOut &out) {
    ++calls;
    directions.push_back(hints.direction);
    asset::RunShapeHints ltr = hints;
    ltr.direction = asset::Direction::ltr; // SimpleShaper shapes in logical order
    const std::size_t before = out.glyphs.size();
    if (auto done = simple_(run, codepoints, ltr, out); !done)
      return done;
    if (hints.direction == asset::Direction::rtl)
      std::reverse(out.glyphs.begin() + static_cast<std::ptrdiff_t>(before), out.glyphs.end());
    return {};
  }

  std::size_t calls = 0;
  std::vector<asset::Direction> directions{};

private:
  asset::SimpleShaper simple_;
};

} // namespace bidi_shaping_fixture

#endif // TERREATE_TESTS_BIDI_SHAPING_FIXTURE_HPP
