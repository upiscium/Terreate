// The BIDIRECTIONAL paragraph path of examples/text (`--bidi --font <file> [--width <px>]
// [--rtl]`), built only with the FreeType, HarfBuzz and ICU Adapters (TERREATE_EXAMPLE_TEXT_BIDI).
// It is the full chain of #560, over the same font bytes in FreeType (the glyph bitmaps) and
// HarfBuzz (the shaping):
//
//   UTF-8 text -> icu::resolveBidi (UAX #9 paragraphs and levels) -> asset::shapeBidiText
//   (HarfBuzz, one piece per level run, each in the direction of its level; the shaper mirrors
//   the brackets of a right to left piece) -> icu::lineBreakOpportunities (UAX #14) ->
//   asset::layoutBidiLines (greedy line breaking in LOGICAL order, rules L1 and L2 per line,
//   BidiAlignment::start) -> placeBidiLayout (pixels, one GlyphPlacement per glyph) -> the glyph
//   renderer.
//
// BidiAlignment::start puts a right to left paragraph at the RIGHT edge of the wrap width and a
// left to right paragraph at the left one. The rows are two (the `--text` path has four): the msdf
// at `em` and the exact coverage raster at the bake size (32 px), the second laid out again at its
// own size below the first, so a long paragraph at a large `--em` can reach the frame counter at
// the bottom.
//
// WHAT IS NOT HERE: the result is not justified, and there is no caret, selection or hit testing
// (no map from a pixel to a text offset). A paragraph is shaped with ONE script (a request has
// one: Asset does not itemize by script, `declaredScript` picks it), so a text that mixes Arabic
// and Hebrew is shaped with the Arabic features. The fonts must contain the glyphs of the text:
// a code point no font covers is drawn as the first font's `.notdef`. No vertical text, no line
// break tailoring for a language (the root rules of ICU).
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_BIDI_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_BIDI_HPP

#include "text_shaped.hpp"

#include <terreate/adapter/asset_harfbuzz/shaper.hpp>
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_bidi_layout.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace text_example {
namespace hbz = terreate::adapter::asset_harfbuzz;
namespace icu = terreate::adapter::asset_icu;

/// The paragraph `--bidi` draws without `--text`: Latin, Hebrew, Arabic, digits and a bracket pair
/// inside right to left text (written as UTF-8 escapes: the source stays ASCII). It begins with a
/// Latin letter, so its direction is left to right unless `--rtl` forces it.
inline constexpr std::string_view default_bidi_text =
    "Terreate שלום עולם (אבג) and "
    "مرحبا بالعالم in 2026, with "
    "enough words to wrap in the middle of a right to left run.";

/// The fonts of the bidi path: the FreeType rasterizers (ids 1, 2, ... in the order of the files;
/// the first is the requested font) and one HarfBuzz face for each file with the SAME id, made from
/// the same bytes. Created in place by `openBidiShaping`, never copied or moved (the shaper is
/// bound to a ShaperView while it is used, and the rasterizers are pointed to by the source).
struct BidiShaping {
  BidiShaping() = default;
  BidiShaping(const BidiShaping &) = delete;
  BidiShaping &operator=(const BidiShaping &) = delete;
  BidiShaping(BidiShaping &&) = delete;
  BidiShaping &operator=(BidiShaping &&) = delete;
  ~BidiShaping() = default;

  Shaping base{};
  std::optional<hbz::HarfbuzzShaper> harfbuzz{};
};

/// Opens every file in FreeType (`openShaping`) and in HarfBuzz under the same ids.
[[nodiscard]] inline terreate::Result<void> openBidiShaping(std::span<const FontFile> files,
                                                            BidiShaping &out) {
  if (auto opened = openShaping(files, out.base); !opened)
    return opened;
  auto shaper = hbz::HarfbuzzShaper::create();
  if (!shaper)
    return std::unexpected(shaper.error());
  out.harfbuzz.emplace(std::move(*shaper));
  std::uint32_t id = 1;
  for (const FontFile &file : files) {
    asset::FontSource source;
    source.identity = asset::makeSourceIdentity(file.name);
    source.bytes = file.bytes;
    hbz::FaceOptions options;
    options.id = asset::FontId{id++};
    if (auto added = out.harfbuzz->addFace(source, options); !added)
      return added;
  }
  return {};
}

namespace bidi_detail {

[[nodiscard]] inline bool inRange(char32_t cp, char32_t first, char32_t last) {
  return cp >= first && cp <= last;
}

} // namespace bidi_detail

/// The one script a paragraph is shaped with: `Arab` when it holds an Arabic letter (the joining
/// forms need it), else `Hebr` when it holds a Hebrew one, else `Latn`. Asset shapes a request
/// with ONE script, so this is a documented simplification, not a script itemizer.
[[nodiscard]] inline terreate::Result<asset::ScriptTag>
declaredScript(std::string_view text, const asset::ShapeLimits &limits) {
  std::vector<asset::DecodedCodepoint> codepoints;
  if (auto decoded = asset::decodeUtf8(text, asset::Utf8Policy::error, codepoints, limits);
      !decoded)
    return std::unexpected(decoded.error());
  bool hebrew = false;
  for (const asset::DecodedCodepoint &decoded : codepoints) {
    const char32_t cp = decoded.cp;
    if (bidi_detail::inRange(cp, 0x0600, 0x06FF) || bidi_detail::inRange(cp, 0x0750, 0x077F) ||
        bidi_detail::inRange(cp, 0xFB50, 0xFDFF) || bidi_detail::inRange(cp, 0xFE70, 0xFEFF))
      return asset::makeScriptTag("Arab");
    hebrew = hebrew || bidi_detail::inRange(cp, 0x0590, 0x05FF);
  }
  return hebrew ? asset::makeScriptTag("Hebr") : asset::makeScriptTag("Latn");
}

/// What the bidi stage and the shaper made of a text, before any line is broken: the glyphs in
/// logical run order with their levels, the paragraphs for `layoutBidiLines` and the break
/// opportunities.
struct BidiShaped {
  asset::ShapeResult shaped{};
  std::vector<asset::BidiParagraph> paragraphs{};
  std::vector<asset::BreakOpportunity> breaks{};
};

/// Resolves the levels (a right to left base direction for every paragraph when `force_rtl`, else
/// the first strong character of each), shapes the level runs with HarfBuzz and finds the break
/// opportunities. Ill-formed UTF-8 is an error.
[[nodiscard]] inline terreate::Result<BidiShaped>
shapeBidiParagraphs(BidiShaping &shaping, std::string_view text, bool force_rtl) {
  const asset::ShapeLimits limits = asset::defaultShapeLimits();
  BidiShaped out;
  icu::BidiResult levels;
  const icu::BidiOptions bidi_options(force_rtl ? icu::ParagraphDirection::rtl
                                                : icu::ParagraphDirection::auto_first_strong,
                                      asset::Utf8Policy::error);
  if (auto resolved = icu::resolveBidi(text, bidi_options, limits, levels); !resolved)
    return std::unexpected(resolved.error());
  for (const icu::BidiParagraph &paragraph : levels.paragraphs)
    out.paragraphs.push_back({paragraph.text_begin, paragraph.text_end, paragraph.base_level});

  const auto script = declaredScript(text, limits);
  if (!script)
    return std::unexpected(script.error());
  // `request.direction` is not used by shapeBidiText (each piece takes its level's direction).
  const asset::ShapeRequest request(text, asset::FontId{1}, asset::Direction::ltr, *script,
                                    asset::LanguageTag{}, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  auto selector = [](char32_t codepoint, asset::FontId requested, const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  };
  auto shaped = asset::shapeBidiText(
      request, levels.runs, shaping.base.set, asset::FallbackSelector::bind(selector),
      asset::ShaperView::bind(*shaping.harfbuzz), hbz::HarfbuzzShaper::capabilities(), limits);
  if (!shaped)
    return std::unexpected(shaped.error());
  out.shaped = std::move(*shaped);

  const icu::LineBreakOptions break_options(asset::LanguageTag{}, icu::LineBreakStrictness::normal,
                                            asset::Utf8Policy::error);
  if (auto broken = icu::lineBreakOpportunities(text, break_options, limits, out.breaks); !broken)
    return std::unexpected(broken.error());
  return out;
}

/// Where and how the paragraph is drawn.
struct BidiParagraphOptions {
  /// The size of the msdf row, pixels per em (the exact coverage row is at the bake size).
  float em_pixels;
  /// The wrap width and the box of the alignment, pixels, finite and above 0.
  float max_width_px;
};

namespace bidi_detail {

/// The distance between the top of the first row and the second, and from the left edge.
inline constexpr float margin_px = 20.0F;
inline constexpr float top_px = 10.0F;

/// Lays the paragraphs out at `em` and `max_width_px`, aligned to their start edge, lines as high
/// as their fonts say. A word wider than the width gets a line of its own (it overflows).
[[nodiscard]] inline terreate::Result<asset::BidiTextLayout>
layoutAt(const BidiShaped &shaped, std::string_view text, const asset::FontSet &set, float em,
         float max_width_px) {
  const asset::BidiLayoutOptions options(max_width_px, asset::BidiAlignment::start, em,
                                         asset::LineHeight::fromFonts(),
                                         asset::OverflowPolicy::allow, 1024);
  return asset::layoutBidiLines(shaped.shaped, text, asset::Utf8Policy::error, shaped.paragraphs,
                                shaped.breaks, set, options, asset::defaultShapeLimits());
}

/// One row: the layout placed at the origin by `placeBidiLayout`.
[[nodiscard]] inline terreate::Result<TextRow> rowOf(const BidiShaped &shaped,
                                                     const asset::BidiTextLayout &layout,
                                                     const asset::FontSet &set, TextRow row,
                                                     float origin_y, ag::PenRounding rounding) {
  row.x = margin_px;
  row.y = origin_y;
  std::vector<ag::GlyphPlacement> placed;
  const ag::PlaceLayoutOptions options(ag::LayoutOrigin{row.x, origin_y}, row.color, rounding);
  if (auto done = ag::placeBidiLayout(shaped.shaped, layout, set, options, placed); !done)
    return std::unexpected(done.error());
  row.placed = std::move(placed);
  return row;
}

} // namespace bidi_detail

/// The content of `--bidi`: `text` (UTF-8) as one or more paragraphs, shaped and laid out at
/// `options.max_width_px` and drawn twice: the msdf at `options.em_pixels` from the top, and, below
/// it, the exact coverage raster at 32 px (the pen of each glyph rounded to whole pixels). The
/// glyphs of the text, and the digits of the counter, are baked into both atlases. `force_rtl`
/// makes every paragraph right to left; otherwise each takes the direction of its first strong
/// character. The errors of the stages (invalid UTF-8, a font without a face, a layout limit) are
/// returned as they are.
[[nodiscard]] inline terreate::Result<SceneContent>
bidiContent(BidiShaping &shaping, std::string_view text, bool force_rtl,
            const BidiParagraphOptions &options, std::string_view source_name) {
  if (!std::isfinite(options.em_pixels) || !(options.em_pixels > 0.0F) ||
      options.em_pixels > 256.0F)
    return std::unexpected(font_detail::problem("--em must be above 0 and at most 256"));
  if (!std::isfinite(options.max_width_px) || !(options.max_width_px > 0.0F))
    return std::unexpected(font_detail::problem("--width must be finite and above 0"));
  const auto shaped = shapeBidiParagraphs(shaping, text, force_rtl);
  if (!shaped)
    return std::unexpected(shaped.error());
  const asset::FontSet &set = shaping.base.set;
  const auto field_layout =
      bidi_detail::layoutAt(*shaped, text, set, options.em_pixels, options.max_width_px);
  if (!field_layout)
    return std::unexpected(field_layout.error());
  const auto coverage_layout =
      bidi_detail::layoutAt(*shaped, text, set, bake_em, options.max_width_px);
  if (!coverage_layout)
    return std::unexpected(coverage_layout.error());

  SceneContent content;
  if (auto counted = shaped_detail::fillCounter(shaping.base, content); !counted)
    return std::unexpected(counted.error());
  if (auto baked = shaped_detail::bakeAtlases(shaping.base, shaped->shaped, content); !baked)
    return std::unexpected(baked.error());

  TextRow field;
  field.atlas = AtlasSlot::field;
  field.em_pixels = options.em_pixels;
  field.color = {255, 235, 190, 255};
  auto field_row = bidi_detail::rowOf(*shaped, *field_layout, set, field, bidi_detail::top_px,
                                      ag::PenRounding::none);
  if (!field_row)
    return std::unexpected(field_row.error());
  TextRow coverage;
  coverage.atlas = AtlasSlot::coverage;
  coverage.em_pixels = bake_em;
  coverage.color = {120, 200, 255, 255};
  coverage.scale = ag::CoverageScalePolicy::exact;
  coverage.pixel_snap = true;
  const float coverage_top = bidi_detail::top_px + field_layout->height_px + bidi_detail::margin_px;
  auto coverage_row = bidi_detail::rowOf(*shaped, *coverage_layout, set, coverage, coverage_top,
                                         ag::PenRounding::round_pen_to_pixel);
  if (!coverage_row)
    return std::unexpected(coverage_row.error());
  content.rows.push_back(std::move(*field_row));
  content.rows.push_back(std::move(*coverage_row));
  content.source = "bidirectional paragraph from " +
                   std::to_string(shaping.base.rasterizers.size()) + " font file(s) " +
                   std::string(source_name) + " (" + std::to_string(field_layout->lines.size()) +
                   " line(s) at width " + std::to_string(static_cast<int>(options.max_width_px)) +
                   " px, HarfBuzz and ICU, not justified, no caret mapping)";
  return content;
}

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_BIDI_HPP
