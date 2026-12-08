// The OPTIONAL font path of examples/text (`--font <file>`), built only with the FreeType Adapter
// (TERREATE_BUILD_ADAPTER_ASSET_FREETYPE). It gives the same SceneContent as the hand-built
// shapes of text_content.hpp, from a TrueType or OpenType file:
//
//   file bytes -> FontRasterizer::open -> for each printable ASCII code point:
//     glyphIndex, metrics (the advance), rasterize (a coverage bitmap at 32 px per em) and outline
//     -> generateGlyphField (an msdf bitmap, baked at 32 px per em) -> packAtlas (the field with
//     PadFill::replicate_edge) -> two asset::GlyphAtlas values.
//
// THIS IS NOT SHAPING. The text is a string of ASCII characters; each character is one glyph (the
// glyph the font's Unicode map gives it) and the pen moves by that glyph's advance from the font's
// metrics: no kerning, no ligatures, no clusters, no bidirectional text, no fallback face. Real
// text goes through a shaper (#301) that fills the placements; this file only shows the path from
// a font file to an atlas that the glyph renderer draws.
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_FONT_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_FONT_HPP

#include "text_content.hpp"

#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/asset/decode.hpp>
#include <terreate/asset/glyph_field.hpp>
#include <terreate/asset/glyph_outline.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace text_example {
namespace ft = terreate::adapter::asset_freetype;

namespace font_detail {

/// What was read from the font for the glyphs of the ASCII subset.
struct FontGlyphs {
  std::vector<asset::GlyphBitmap> field{};
  std::vector<asset::GlyphBitmap> coverage{};
  std::map<std::uint32_t, GlyphAdvance> advances{}; // by glyph id
  std::vector<asset::GlyphKey> blank{};
};

[[nodiscard]] inline terreate::Error problem(std::string_view what) {
  return terreate::Error(std::make_error_code(std::errc::invalid_argument), std::string(what));
}

/// The msdf field of one glyph, baked at `bake_em`. A glyph without ink gives no bitmap.
[[nodiscard]] inline terreate::Result<std::optional<asset::GlyphBitmap>>
fieldOf(ft::FontRasterizer &rasterizer, asset::GlyphId glyph) {
  const auto outline = rasterizer.outline(glyph, ft::OutlineOptions(asset::defaultOutlineLimits()));
  if (!outline)
    return std::unexpected(outline.error());
  asset::FieldRequest request;
  request.outline = &*outline;
  request.units = rasterizer.face().units;
  request.key = asset::GlyphKey{rasterizer.face().id, glyph};
  request.kind = asset::GlyphRasterKind::msdf;
  request.em_pixels = bake_em;
  request.range_px = field_range_px;
  request.pad_px = field_pad_px;
  request.edge_value = 0.5F;
  request.is_signed = true;
  request.format = asset::PixelFormat::rgba8;
  request.flatten_tolerance_px = 0.005F;
  // Real fonts overlap contours and come in both winding conventions: let the generator find out.
  request.contour_direction = asset::ContourDirection::from_largest_contour;
  request.overlap_policy = asset::OverlapPolicy::accept_artifacts;
  request.limits = asset::defaultFieldLimits();
  request.corner_turn_rad = 0.5F;
  request.edge_coloring = asset::EdgeColoring::simple;
  request.error_correction = asset::ErrorCorrection::none;
  auto field = asset::generateGlyphField(request);
  if (!field)
    return std::unexpected(field.error());
  return std::move(field->bitmap);
}

/// The coverage bitmap of one glyph at `bake_em`; no bitmap for a glyph without ink.
[[nodiscard]] inline terreate::Result<std::optional<asset::GlyphBitmap>>
coverageOf(ft::FontRasterizer &rasterizer, asset::GlyphId glyph) {
  asset::FontScale scale;
  scale.em_pixels = bake_em;
  const ft::RasterizeOptions options{scale, ft::HintingMode::none, ft::defaultRasterLimits()};
  return rasterizer.rasterize(glyph, options);
}

/// Reads one code point: its glyph, its advance as a fraction of the em, and its bitmaps.
[[nodiscard]] inline terreate::Result<void> readGlyph(ft::FontRasterizer &rasterizer,
                                                      char32_t codepoint, FontGlyphs &out) {
  const auto glyph = rasterizer.glyphIndex(codepoint);
  if (!glyph)
    return std::unexpected(glyph.error());
  if (out.advances.contains(glyph->value))
    return {}; // several code points may share a glyph (.notdef)
  const auto metrics = rasterizer.metrics(*glyph);
  if (!metrics)
    return std::unexpected(metrics.error());
  const float units_per_em = static_cast<float>(rasterizer.face().units.units_per_em);
  const asset::GlyphKey key{rasterizer.face().id, *glyph};
  out.advances[glyph->value] = {key, static_cast<float>(metrics->advance_x) / units_per_em};
  auto field = fieldOf(rasterizer, *glyph);
  if (!field)
    return std::unexpected(field.error());
  auto coverage = coverageOf(rasterizer, *glyph);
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

[[nodiscard]] inline terreate::Result<asset::GlyphAtlas>
pack(std::span<const asset::GlyphBitmap> bitmaps, asset::GlyphRasterKind kind,
     asset::PadFill fill) {
  std::vector<asset::RasterKey> keys;
  for (const auto &bitmap : bitmaps) {
    auto key = asset::makeRasterKey(bitmap.key, kind, bake_em);
    if (!key)
      return std::unexpected(key.error());
    keys.push_back(*key);
  }
  const asset::AtlasPackPolicy policy{
      .padding_px = 1, .allow_rotate = false, .page_extent = {512, 512}, .max_pages = 2};
  const asset::PackOptions options{policy,
                                   asset::defaultAtlasLimits(),
                                   asset::PackAlgorithm::shelf,
                                   fill,
                                   kind,
                                   bitmaps.empty() ? std::nullopt : bitmaps.front().df};
  return asset::packAtlas(bitmaps, keys, options);
}

/// The glyphs of `text` as a line: each character one glyph with its advance.
[[nodiscard]] inline terreate::Result<std::vector<GlyphAdvance>>
lineOf(ft::FontRasterizer &rasterizer, const FontGlyphs &glyphs, std::string_view text) {
  std::vector<GlyphAdvance> line;
  for (const char c : text) {
    const auto glyph = rasterizer.glyphIndex(static_cast<char32_t>(static_cast<unsigned char>(c)));
    if (!glyph)
      return std::unexpected(glyph.error());
    const auto found = glyphs.advances.find(glyph->value);
    if (found == glyphs.advances.end())
      return std::unexpected(problem("a character of the text is outside the ASCII subset"));
    line.push_back(found->second);
  }
  return line;
}

} // namespace font_detail

/// The content of `--font`: the printable ASCII subset (U+0020 to U+007E) as an msdf atlas and a
/// coverage atlas at 32 px per em, and `text` drawn at 32, 64 and 96 px as the hand-built shapes
/// are. `bytes` is the whole font file; `name` is only for the output.
[[nodiscard]] inline terreate::Result<SceneContent>
fontContent(std::span<const std::byte> bytes, std::string_view name, std::string_view text) {
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity(std::string(name));
  source.bytes = bytes;
  ft::FontOpenOptions open_options;
  open_options.id = asset::FontId{1};
  auto rasterizer = ft::FontRasterizer::open(source, open_options);
  if (!rasterizer)
    return std::unexpected(rasterizer.error());

  font_detail::FontGlyphs glyphs;
  for (char32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint) {
    if (auto read = font_detail::readGlyph(*rasterizer, codepoint, glyphs); !read)
      return std::unexpected(read.error());
  }
  SceneContent content;
  content.source = "font file " + std::string(name) + " (msdf from the outlines, no shaping)";
  content.blank = glyphs.blank;
  auto field =
      font_detail::pack(glyphs.field, asset::GlyphRasterKind::msdf, asset::PadFill::replicate_edge);
  if (!field)
    return std::unexpected(field.error());
  auto coverage =
      font_detail::pack(glyphs.coverage, asset::GlyphRasterKind::coverage, asset::PadFill::zero);
  if (!coverage)
    return std::unexpected(coverage.error());
  content.field = std::move(*field);
  content.coverage = std::move(*coverage);

  const auto line = font_detail::lineOf(*rasterizer, glyphs, text);
  if (!line)
    return std::unexpected(line.error());
  const auto digit = font_detail::lineOf(*rasterizer, glyphs, "01");
  if (!digit)
    return std::unexpected(digit.error());
  constexpr std::array<std::uint8_t, 4> warm{255, 235, 190, 255};
  constexpr std::array<std::uint8_t, 4> cool{120, 200, 255, 255};
  const auto row = [&](AtlasSlot atlas, float em, float baseline) {
    TextRow text_row;
    text_row.atlas = atlas;
    text_row.em_pixels = em;
    text_row.x = 20.0F;
    text_row.y = baseline;
    text_row.glyphs = *line;
    text_row.color = atlas == AtlasSlot::field ? warm : cool;
    if (atlas == AtlasSlot::coverage) {
      text_row.scale =
          em == bake_em ? ag::CoverageScalePolicy::exact : ag::CoverageScalePolicy::scale;
      text_row.pixel_snap = em == bake_em;
    }
    return text_row;
  };
  content.rows = {row(AtlasSlot::field, 32.0F, 34.0F),  row(AtlasSlot::coverage, 32.0F, 70.0F),
                  row(AtlasSlot::field, 64.0F, 134.0F), row(AtlasSlot::coverage, 64.0F, 206.0F),
                  row(AtlasSlot::field, 96.0F, 300.0F), row(AtlasSlot::coverage, 96.0F, 396.0F)};
  content.counter.zero = (*digit)[0].glyph;
  content.counter.one = (*digit)[1].glyph;
  content.counter.advance_em = std::max((*digit)[0].advance_em, (*digit)[1].advance_em);
  content.counter.em_pixels = 32.0F;
  content.counter.x = 20.0F;
  content.counter.y = 462.0F;
  content.counter.color = {255, 150, 150, 200};
  return content;
}

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_FONT_HPP
