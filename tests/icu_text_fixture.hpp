#ifndef TERREATE_TESTS_ICU_TEXT_FIXTURE_HPP
#define TERREATE_TESTS_ICU_TEXT_FIXTURE_HPP

// A hand-built ShapeResult for UTF-8 text of any script, for the ICU Adapter tests (no font file):
// one glyph per code point in font 1 of text_layout_fixture.hpp (1000 units per em, so at 10 px per
// em: a full-width character of U+2E80 and above 10 px, a space 2.5 px, a line terminator 6 px,
// any other character 5 px; the glyph id is the code point and the cluster its byte offset).
#include <terreate/asset/text_shape.hpp>

#include <cstdint>
#include <string>
#include <vector>

#include "text_layout_fixture.hpp"

namespace icu_text_fixture {
namespace asset = terreate::asset;

// Empty (and a failure of the decode in `ok`) for ill-formed text.
inline asset::ShapeResult shapeByCodepoint(const std::string &text, bool &ok) {
  std::vector<asset::DecodedCodepoint> cps;
  ok = asset::decodeUtf8(text, asset::Utf8Policy::error, cps, asset::defaultShapeLimits())
           .has_value();
  asset::ShapeResult result;
  if (!ok)
    return result;
  asset::ShapedRun run;
  run.font = asset::FontId{1};
  run.units = asset::FontUnits{1000};
  run.direction = asset::Direction::ltr;
  run.script = asset::kScriptZyyy;
  run.bidi_level = 0;
  run.text_begin = 0;
  run.text_end = static_cast<std::uint32_t>(text.size());
  run.glyph_begin = 0;
  for (const auto &cp : cps) {
    asset::ShapedGlyph glyph;
    glyph.glyph = {asset::FontId{1}, asset::GlyphId{static_cast<std::uint32_t>(cp.cp)}};
    if (cp.cp == U' ')
      glyph.x_advance = 250;
    else if (cp.cp == U'\n' || cp.cp == U'\r')
      glyph.x_advance = 600;
    else if (cp.cp >= 0x2E80)
      glyph.x_advance = 1000;
    else
      glyph.x_advance = 500;
    glyph.cluster = cp.byte_offset;
    result.glyphs.push_back(glyph);
  }
  run.glyph_end = static_cast<std::uint32_t>(result.glyphs.size());
  result.runs.push_back(run);
  return result;
}

} // namespace icu_text_fixture

#endif // TERREATE_TESTS_ICU_TEXT_FIXTURE_HPP
