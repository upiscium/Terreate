// The SHAPED text path of examples/text (`--font <file> [--font <file>] --text "<utf8>"`), built
// only with the FreeType Adapter (TERREATE_BUILD_ADAPTER_ASSET_FREETYPE). Where text_font.hpp draws
// an ASCII string by hand (one glyph per byte, the pen moving by the font's advance), this file
// goes through the text shaping chain of #301:
//
//   UTF-8 text -> shapeText (SimpleShaper over a FreetypeGlyphSource, selectFallbackByCoverage
//   over the loaded fonts) -> asset::ShapeResult (font units) -> placeShaped (pixels, one
//   GlyphPlacement per glyph) -> buildGlyphInstances -> the glyph renderer.
//
// The first font is the REQUESTED font, every further one a FALLBACK: a code point the first font
// does not cover is shaped with the first later font that does, and its glyph keeps that font's
// FontId all the way to the atlas.
//
// WHAT IS NOT HERE: SimpleShaper is the reference shaper. It makes one glyph per code point from
// the font's Unicode map and the horizontal advance: no kerning, no ligatures, no mark
// positioning, no bidirectional text, no complex scripts (Arabic joining, Indic reordering). A
// declared direction or script it does not serve is rejected with a named error
// (`unsupported_direction`, `unsupported_script`); text of such a script that is declared as
// Latin is NOT detected and is drawn glyph by glyph, wrongly. The HarfBuzz Adapter (#301 part 5,
// AdapterAssetHarfbuzz) is a ShaperView for the same chain; `--text` stays on SimpleShaper, and
// `--bidi` (text_bidi.hpp, which reuses the helpers of shaped_detail) uses HarfBuzz.
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_SHAPED_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_SHAPED_HPP

#include "text_font.hpp"

#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/asset/text_shaper.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace text_example {

/// A `GlyphSourceView` target over FreeType: the glyph the Unicode map of a font gives a code
/// point, and the advance of a glyph, in the font units of THAT font (`GlyphMetrics::advance_x`,
/// loaded unscaled and unhinted, so it does not depend on any size).
///
/// It holds one `FontRasterizer` per `FontId` as a NON-OWNING pointer: the rasterizers must outlive
/// the source and must not be moved while it is in use. A `FontRasterizer` is move-only and for
/// ONE thread at a time (FreeType's face is mutable state), so this source, and every shaping call
/// that uses it, is single-threaded too. Both functions are not const for the same reason.
class FreetypeGlyphSource {
public:
  /// Registers `rasterizer` under its own `face().id`. A second font with the same id replaces the
  /// first.
  void add(ft::FontRasterizer &rasterizer) { fonts_[rasterizer.face().id.value] = &rasterizer; }

  /// `FontRasterizer::glyphIndex` of the font (glyph 0 for an unmapped code point), or
  /// `asset::TextShapeError::unknown_font` for a font that was not added.
  [[nodiscard]] terreate::Result<asset::GlyphId> glyphIndex(asset::FontId font,
                                                            char32_t codepoint) {
    ft::FontRasterizer *rasterizer = find(font);
    if (rasterizer == nullptr)
      return unknown(font);
    return rasterizer->glyphIndex(codepoint);
  }

  /// `FontRasterizer::metrics(glyph).advance_x` of the font, in its font units.
  [[nodiscard]] terreate::Result<std::int32_t> glyphAdvance(asset::FontId font,
                                                            asset::GlyphId glyph) {
    ft::FontRasterizer *rasterizer = find(font);
    if (rasterizer == nullptr)
      return unknown(font);
    const auto metrics = rasterizer->metrics(glyph);
    if (!metrics)
      return std::unexpected(metrics.error());
    return metrics->advance_x;
  }

private:
  [[nodiscard]] ft::FontRasterizer *find(asset::FontId font) const {
    const auto found = fonts_.find(font.value);
    return found == fonts_.end() ? nullptr : found->second;
  }
  [[nodiscard]] static std::unexpected<terreate::Error> unknown(asset::FontId font) {
    return std::unexpected(terreate::Error(
        asset::make_error_code(asset::TextShapeError::unknown_font), "FreetypeGlyphSource",
        "font " + std::to_string(font.value) + " has no rasterizer"));
  }

  std::map<std::uint32_t, ft::FontRasterizer *> fonts_{};
};

/// One font file of the shaped path: the whole file and a name for the output.
struct FontFile {
  std::span<const std::byte> bytes{};
  std::string name{};
};

/// What a shaped string is made of: the opened fonts (ids 1, 2, ... in the order of the files; the
/// first is the requested font), their set (the others are its fallback chain) and the source.
/// Move-only through the rasterizers; the source points into `rasterizers`, so a Shaping is
/// created in place by `openShaping` and not copied or moved.
struct Shaping {
  Shaping() = default;
  Shaping(const Shaping &) = delete;
  Shaping &operator=(const Shaping &) = delete;
  Shaping(Shaping &&) = delete;
  Shaping &operator=(Shaping &&) = delete;
  ~Shaping() = default;

  std::vector<ft::FontRasterizer> rasterizers{};
  asset::FontSet set{};
  FreetypeGlyphSource source{};
};

/// Opens every file (ids 1..n) into `out` and builds its FontSet: the faces as FreeType describes
/// them, the fallback chain being the faces after the first, in order.
[[nodiscard]] inline terreate::Result<void> openShaping(std::span<const FontFile> files,
                                                        Shaping &out) {
  if (files.empty())
    return std::unexpected(font_detail::problem("no font file"));
  out.rasterizers.reserve(files.size());
  std::uint32_t id = 1;
  for (const FontFile &file : files) {
    asset::FontSource source;
    source.identity = asset::makeSourceIdentity(file.name);
    source.bytes = file.bytes;
    ft::FontOpenOptions options;
    options.id = asset::FontId{id++};
    auto rasterizer = ft::FontRasterizer::open(source, options);
    if (!rasterizer)
      return std::unexpected(rasterizer.error());
    out.rasterizers.push_back(std::move(*rasterizer));
  }
  for (ft::FontRasterizer &rasterizer : out.rasterizers) {
    out.set.faces.push_back(rasterizer.face());
    out.source.add(rasterizer);
    if (rasterizer.face().id != asset::FontId{1})
      out.set.fallback_chain.push_back(rasterizer.face().id);
  }
  return {};
}

/// Shapes `text` (UTF-8, ill-formed input is an error) as ONE request: the first font, left to
/// right, `script` (the caller's declaration: SimpleShaper cannot detect it), no language, no
/// features; a code point no font covers becomes the first font's `.notdef`.
[[nodiscard]] inline terreate::Result<asset::ShapeResult>
shapeWith(Shaping &shaping, std::string_view text, asset::ScriptTag script) {
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(shaping.source)};
  const asset::ShapeRequest request(text, asset::FontId{1}, asset::Direction::ltr, script,
                                    asset::LanguageTag{}, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  auto selector = [](char32_t codepoint, asset::FontId requested, const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  };
  return asset::shapeText(request, shaping.set, asset::FallbackSelector::bind(selector),
                          asset::ShaperView::bind(simple), asset::SimpleShaper::capabilities(),
                          asset::defaultShapeLimits());
}

namespace shaped_detail {

/// The glyphs a result uses (and the digits of the counter, from the first font), once each.
[[nodiscard]] inline std::set<asset::GlyphKey> usedGlyphs(const asset::ShapeResult &shaped,
                                                          const CounterLine &counter) {
  std::set<asset::GlyphKey> keys;
  for (const asset::ShapedGlyph &glyph : shaped.glyphs)
    keys.insert(glyph.glyph);
  keys.insert(counter.zero);
  keys.insert(counter.one);
  return keys;
}

/// Bakes one glyph of `shaping` into the two bitmap lists; a glyph without ink is blank.
[[nodiscard]] inline terreate::Result<void> bakeGlyph(Shaping &shaping, const asset::GlyphKey &key,
                                                      font_detail::FontGlyphs &out) {
  if (key.font.value == 0 || key.font.value > shaping.rasterizers.size())
    return std::unexpected(font_detail::problem("a glyph of a font that was not opened"));
  ft::FontRasterizer &rasterizer = shaping.rasterizers[key.font.value - 1U];
  auto field = font_detail::fieldOf(rasterizer, key.glyph);
  if (!field)
    return std::unexpected(field.error());
  auto coverage = font_detail::coverageOf(rasterizer, key.glyph);
  if (!coverage)
    return std::unexpected(coverage.error());
  if (!field->has_value() || !coverage->has_value()) {
    out.blank.push_back(key);
    return {};
  }
  out.field.push_back(std::move(**field));
  out.coverage.push_back(std::move(**coverage));
  return {};
}

/// The frame counter of `content`: the digits `0` and `1` of the first font, at the fixed place
/// and size every shaped path uses (the bidi path of text_bidi.hpp shares it).
[[nodiscard]] inline terreate::Result<void> fillCounter(Shaping &shaping, SceneContent &content) {
  // The digits of the counter come from the first font: its glyphs for '0' and '1'.
  ft::FontRasterizer &first = shaping.rasterizers.front();
  const auto zero = first.glyphIndex(U'0');
  const auto one = first.glyphIndex(U'1');
  if (!zero)
    return std::unexpected(zero.error());
  if (!one)
    return std::unexpected(one.error());
  content.counter.zero = asset::GlyphKey{first.face().id, *zero};
  content.counter.one = asset::GlyphKey{first.face().id, *one};
  const auto zero_metrics = first.metrics(*zero);
  const auto one_metrics = first.metrics(*one);
  if (!zero_metrics)
    return std::unexpected(zero_metrics.error());
  if (!one_metrics)
    return std::unexpected(one_metrics.error());
  content.counter.advance_em =
      static_cast<float>(std::max(zero_metrics->advance_x, one_metrics->advance_x)) /
      static_cast<float>(first.face().units.units_per_em);
  content.counter.em_pixels = 32.0F;
  content.counter.x = 20.0F;
  content.counter.y = 462.0F;
  content.counter.color = {255, 150, 150, 200};
  return {};
}

/// Bakes the glyphs `shaped` uses and the counter's digits (so `fillCounter` comes first) into the
/// msdf atlas and the coverage atlas of `content`, and lists the glyphs without ink.
[[nodiscard]] inline terreate::Result<void>
bakeAtlases(Shaping &shaping, const asset::ShapeResult &shaped, SceneContent &content) {
  font_detail::FontGlyphs baked;
  for (const asset::GlyphKey &key : usedGlyphs(shaped, content.counter)) {
    if (auto done = bakeGlyph(shaping, key, baked); !done)
      return std::unexpected(done.error());
  }
  auto field =
      font_detail::pack(baked.field, asset::GlyphRasterKind::msdf, asset::PadFill::replicate_edge);
  if (!field)
    return std::unexpected(field.error());
  auto coverage =
      font_detail::pack(baked.coverage, asset::GlyphRasterKind::coverage, asset::PadFill::zero);
  if (!coverage)
    return std::unexpected(coverage.error());
  content.field = std::move(*field);
  content.coverage = std::move(*coverage);
  content.blank = std::move(baked.blank);
  return {};
}

/// The rows of the shaped content. The string is placed with `placeShaped` at the rows' pens:
/// the distance field at `em` and at `bake_em`, the coverage raster exact at `bake_em` (its glyphs
/// rounded to whole pixels, half up) and stretched to `em`.
[[nodiscard]] inline terreate::Result<std::vector<TextRow>>
shapedRows(const asset::ShapeResult &shaped, const asset::FontSet &set, float em) {
  constexpr std::array<std::uint8_t, 4> warm{255, 235, 190, 255};
  constexpr std::array<std::uint8_t, 4> cool{120, 200, 255, 255};
  struct Spec {
    AtlasSlot atlas;
    float em_pixels;
    float baseline;
    ag::PenRounding rounding;
  };
  const std::array<Spec, 4> specs{
      {{AtlasSlot::field, em, 10.0F + em, ag::PenRounding::none},
       {AtlasSlot::field, bake_em, 30.0F + em + bake_em, ag::PenRounding::none},
       {AtlasSlot::coverage, bake_em, 40.0F + em + (2.0F * bake_em),
        ag::PenRounding::round_pen_to_pixel},
       {AtlasSlot::coverage, em, 50.0F + (2.0F * em) + (2.0F * bake_em), ag::PenRounding::none}}};
  std::vector<TextRow> rows;
  for (const Spec &spec : specs) {
    // At the baked size the stretched coverage line would be the exact one again (and a subpixel
    // pen is not allowed there): skip it.
    if (spec.atlas == AtlasSlot::coverage && spec.rounding == ag::PenRounding::none &&
        spec.em_pixels == bake_em)
      continue;
    TextRow row;
    row.atlas = spec.atlas;
    row.em_pixels = spec.em_pixels;
    row.x = 20.0F;
    row.y = spec.baseline;
    row.color = spec.atlas == AtlasSlot::field ? warm : cool;
    if (spec.atlas == AtlasSlot::coverage) {
      row.scale = spec.em_pixels == bake_em ? ag::CoverageScalePolicy::exact
                                            : ag::CoverageScalePolicy::scale;
      row.pixel_snap = spec.em_pixels == bake_em;
    }
    std::vector<ag::GlyphPlacement> placed;
    const ag::PlaceOptions options(ag::PenOrigin{row.x, row.y}, row.em_pixels, row.color,
                                   spec.rounding);
    if (auto done = ag::placeShaped(shaped, set, options, placed); !done)
      return std::unexpected(done.error());
    row.placed = std::move(placed);
    rows.push_back(std::move(row));
  }
  return rows;
}

} // namespace shaped_detail

/// The content of `--text`: `text` shaped by `shaping` (opened by `openShaping`), its glyphs baked
/// as an msdf atlas and a coverage atlas at `bake_em` (only the glyphs the text uses, plus the
/// digits `0` and `1` of the first font for the frame counter), and four rows of the string drawn
/// from placements made by `placeShaped`: the field at `em_pixels` and at 32, the coverage raster
/// at 32 (exact) and at `em_pixels` (stretched). `script` is the declared script of the text.
/// The shaping error of an unsupported input (for example `unsupported_script`) is returned as it
/// is.
[[nodiscard]] inline terreate::Result<SceneContent>
shapedContent(Shaping &shaping, std::string_view text, asset::ScriptTag script, float em_pixels,
              std::string_view source_name) {
  if (!std::isfinite(em_pixels) || !(em_pixels > 0.0F) || em_pixels > 256.0F)
    return std::unexpected(font_detail::problem("--em must be above 0 and at most 256"));
  const auto shaped = shapeWith(shaping, text, script);
  if (!shaped)
    return std::unexpected(shaped.error());

  SceneContent content;
  if (auto counted = shaped_detail::fillCounter(shaping, content); !counted)
    return std::unexpected(counted.error());
  if (auto baked = shaped_detail::bakeAtlases(shaping, *shaped, content); !baked)
    return std::unexpected(baked.error());
  auto rows = shaped_detail::shapedRows(*shaped, shaping.set, em_pixels);
  if (!rows)
    return std::unexpected(rows.error());
  content.rows = std::move(*rows);
  content.source = "shaped text from " + std::to_string(shaping.rasterizers.size()) +
                   " font file(s) " + std::string(source_name) +
                   " (SimpleShaper: no kerning, ligatures, bidi or complex scripts)";
  return content;
}

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_SHAPED_HPP
