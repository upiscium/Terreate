// What examples/text draws, as CPU data: no Vulkan, no window. A SceneContent is two glyph
// atlases (one distance field, one coverage raster, both baked at one size) and the lines of
// text placed in them. The default content is HAND BUILT: five simple analytic shapes (a bar, a
// ring, a disc, a square and a triangle) stand in for glyphs, so the example needs no font file,
// no FreeType and no network. text_font.hpp builds the same structure from a font file.
//
// Nothing here is shaping. A line is a list of glyphs with an advance each, placed left to right
// from a pen position: the application (or, one day, a shaper, #301) decides which glyphs and
// where; the library draws what it is told.
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_CONTENT_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_CONTENT_HPP

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/glyph_pack.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>
#include <terreate/integration/asset_graphics/glyph_placement.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace text_example {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;

/// The bake: both atlases are made at 32 pixels per em. A distance field is then drawn at any
/// size; the coverage raster is exact only at 32.
inline constexpr float bake_em = 32.0F;
/// The distance field ramp: 4 bake pixels on each side of the edge (`px_range` is twice that).
inline constexpr float field_range_px = 4.0F;
/// The border of a field bitmap that holds the field outside the shape.
inline constexpr std::uint32_t field_pad_px = 4;

/// Which atlas a line is drawn from.
enum class AtlasSlot : std::uint8_t { field, coverage };

/// One glyph of a line: which glyph, and how far the pen moves after it, as a fraction of the em
/// (the advance in pixels is `advance_em * em_pixels`).
struct GlyphAdvance {
  asset::GlyphKey glyph{};
  float advance_em = 0.0F;
};

/// A line of text: glyphs of one atlas drawn at one size from the pen (`x`, `y` on the baseline,
/// pixels, y down).
struct TextRow {
  AtlasSlot atlas = AtlasSlot::field;
  float em_pixels = 0.0F;
  float x = 0.0F;
  float y = 0.0F;
  std::vector<GlyphAdvance> glyphs{};
  std::array<std::uint8_t, 4> color{255, 255, 255, 255};
  /// `exact` needs a coverage raster of this size; `scale` stretches the one raster (blurry).
  ag::CoverageScalePolicy scale = ag::CoverageScalePolicy::exact;
  bool pixel_snap = false;
  /// Placements made by a shaper glue (`placeShaped`, text_shaped.hpp). When present,
  /// `rowPlacements` returns them as they are and `glyphs`, `x` and `y` are only informative.
  std::optional<std::vector<ag::GlyphPlacement>> placed{};
};

/// The line that changes every frame: the frame number in binary, most significant bit first,
/// one glyph per bit (`one` for 1, `zero` for 0), drawn from the field atlas.
struct CounterLine {
  asset::GlyphKey zero{};
  asset::GlyphKey one{};
  float advance_em = 0.0F;
  float em_pixels = 0.0F;
  float x = 0.0F;
  float y = 0.0F;
  std::uint32_t bits = 8;
  std::array<std::uint8_t, 4> color{255, 255, 255, 255};
};

struct SceneContent {
  asset::GlyphAtlas field{};
  asset::GlyphAtlas coverage{};
  std::vector<TextRow> rows{};
  CounterLine counter{};
  /// Glyphs without ink (a space): placed, but they have no entry in an atlas.
  std::vector<asset::GlyphKey> blank{};
  /// One line for the output: where the content came from.
  std::string source{};
};

// ---- The hand-built shapes -------------------------------------------------------------------

enum class Shape : std::uint8_t { bar, ring, disc, square, triangle };
inline constexpr std::array<Shape, 5> all_shapes{Shape::bar, Shape::ring, Shape::disc,
                                                 Shape::square, Shape::triangle};

/// Every shape bitmap is 32 x 32 texels: the shape lives in the middle 24 x 24 and the 4 texel
/// border is the field's padding. The bitmap's bottom edge minus the padding is the baseline, so
/// the top of the bitmap is 28 pixels above it (bearing_y = -28) and the pen moves 28 pixels.
inline constexpr std::uint32_t shape_bitmap_extent = 32;
inline constexpr std::int32_t shape_bearing_y = -28;
inline constexpr float shape_advance_em = 28.0F / bake_em;

[[nodiscard]] inline asset::GlyphKey shapeKey(Shape shape) {
  return asset::GlyphKey{asset::FontId{1}, asset::GlyphId{static_cast<std::uint32_t>(shape) + 1U}};
}

/// The signed distance, in bake pixels and positive inside, of `shape` at the centre of texel
/// (`x`, `y`) of its bitmap. Exact where the shape is convex and the point is inside or near an
/// edge, which is where a distance field is read.
[[nodiscard]] inline float shapeDistance(Shape shape, std::uint32_t x, std::uint32_t y) {
  const float px = static_cast<float>(x) + 0.5F - 16.0F;
  const float py = static_cast<float>(y) + 0.5F - 16.0F;
  const auto box = [&](float half_x, float half_y) {
    const float qx = std::fabs(px) - half_x;
    const float qy = std::fabs(py) - half_y;
    const float outside = std::hypot(std::max(qx, 0.0F), std::max(qy, 0.0F));
    const float inside = std::min(std::max(qx, qy), 0.0F);
    return -(outside + inside);
  };
  const float radius = std::hypot(px, py);
  switch (shape) {
  case Shape::bar:
    return box(4.0F, 12.0F);
  case Shape::square:
    return box(10.0F, 10.0F);
  case Shape::disc:
    return 12.0F - radius;
  case Shape::ring:
    return 3.0F - std::fabs(radius - 9.0F);
  case Shape::triangle: {
    // Apex (0, -12), base corners (-12, 12) and (12, 12): the smallest of the three inward
    // distances to the edge lines.
    const float root5 = std::sqrt(5.0F);
    const float base = 12.0F - py;
    const float left = ((2.0F * px) + py + 12.0F) / root5;
    const float right = ((-2.0F * px) + py + 12.0F) / root5;
    return std::min(base, std::min(left, right));
  }
  }
  return 0.0F;
}

[[nodiscard]] inline std::uint8_t toByte(float value) {
  return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

/// The bitmap of one shape as a distance field (`sdf`: 0.5 at the edge, one unit of stored value
/// per `2 * field_range_px` pixels) or as coverage (an anti-aliased fill, one pixel wide ramp).
[[nodiscard]] inline asset::GlyphBitmap shapeBitmap(Shape shape, asset::GlyphRasterKind kind) {
  asset::GlyphBitmap bitmap;
  bitmap.key = shapeKey(shape);
  bitmap.kind = kind;
  bitmap.bearing_x_px = 0;
  bitmap.bearing_y_px = shape_bearing_y;
  bitmap.image.format = asset::PixelFormat::r8;
  bitmap.image.interpretation = asset::ColorInterpretation::linear;
  bitmap.image.extent = {shape_bitmap_extent, shape_bitmap_extent, 1};
  bitmap.image.data.resize(std::size_t{shape_bitmap_extent} * shape_bitmap_extent);
  for (std::uint32_t y = 0; y < shape_bitmap_extent; ++y) {
    for (std::uint32_t x = 0; x < shape_bitmap_extent; ++x) {
      const float distance = shapeDistance(shape, x, y);
      const float value = kind == asset::GlyphRasterKind::sdf
                              ? 0.5F + (distance / (2.0F * field_range_px))
                              : 0.5F + distance;
      bitmap.image.data[(std::size_t{y} * shape_bitmap_extent) + x] =
          static_cast<std::byte>(toByte(value));
    }
  }
  bitmap.image.subresources.push_back(
      {0, 0, 0, shape_bitmap_extent, std::size_t{shape_bitmap_extent} * shape_bitmap_extent});
  if (kind == asset::GlyphRasterKind::sdf) {
    bitmap.df = asset::DistanceFieldInfo{.range_px = field_range_px,
                                         .em_pixels = bake_em,
                                         .is_signed = true,
                                         .edge_value = 0.5F,
                                         .pad_px = field_pad_px};
  }
  return bitmap;
}

/// Packs `bitmaps` (all of `kind`, baked at `bake_em`) with the library's shelf packer. The pages
/// are small on purpose (three glyphs across, one row): five glyphs need two pages, so the
/// example exercises the page of a `GlyphInstance` and the array layers of the atlas image.
[[nodiscard]] inline terreate::Result<asset::GlyphAtlas>
packShapes(std::span<const asset::GlyphBitmap> bitmaps, asset::GlyphRasterKind kind,
           asset::PadFill fill, const asset::AtlasExtent &page_extent, std::uint32_t max_pages) {
  std::vector<asset::RasterKey> keys;
  keys.reserve(bitmaps.size());
  for (const auto &bitmap : bitmaps) {
    auto key = asset::makeRasterKey(bitmap.key, kind, bake_em);
    if (!key)
      return std::unexpected(key.error());
    keys.push_back(*key);
  }
  const asset::AtlasPackPolicy policy{
      .padding_px = 1, .allow_rotate = false, .page_extent = page_extent, .max_pages = max_pages};
  const asset::PackOptions options{
      policy,
      asset::defaultAtlasLimits(),
      asset::PackAlgorithm::shelf,
      fill,
      kind,
      kind == asset::GlyphRasterKind::sdf
          ? std::optional<asset::DistanceFieldInfo>{asset::DistanceFieldInfo{
                .range_px = field_range_px,
                .em_pixels = bake_em,
                .is_signed = true,
                .edge_value = 0.5F,
                .pad_px = field_pad_px}}
          : std::nullopt};
  return asset::packAtlas(bitmaps, keys, options);
}

/// The default content: the five shapes as an `sdf` atlas and as a coverage atlas, and the lines
/// of the example. A distance field line is drawn at 32, 64 and 96 pixels per em from the ONE
/// 32 pixel bake; the coverage line is drawn at 32 (exact, one texel per pixel) and then stretched
/// to 64 and 96 (the `scale` policy) to show what a raster does when it is magnified.
[[nodiscard]] inline terreate::Result<SceneContent> handBuiltContent() {
  std::vector<asset::GlyphBitmap> field_bitmaps;
  std::vector<asset::GlyphBitmap> coverage_bitmaps;
  for (const Shape shape : all_shapes) {
    field_bitmaps.push_back(shapeBitmap(shape, asset::GlyphRasterKind::sdf));
    coverage_bitmaps.push_back(shapeBitmap(shape, asset::GlyphRasterKind::coverage));
  }
  SceneContent content;
  content.source = "hand-built shapes (no font file)";
  // 104 x 40 pages: three 34 x 34 entries (a 32 x 32 bitmap and 1 texel of padding around it) fit
  // across one row, so two pages are needed for five glyphs.
  auto field = packShapes(field_bitmaps, asset::GlyphRasterKind::sdf,
                          asset::PadFill::replicate_edge, {104, 40}, 2);
  if (!field)
    return std::unexpected(field.error());
  auto coverage = packShapes(coverage_bitmaps, asset::GlyphRasterKind::coverage,
                             asset::PadFill::zero, {104, 40}, 2);
  if (!coverage)
    return std::unexpected(coverage.error());
  content.field = std::move(*field);
  content.coverage = std::move(*coverage);

  std::vector<GlyphAdvance> word;
  for (const Shape shape : all_shapes)
    word.push_back({shapeKey(shape), shape_advance_em});
  constexpr std::array<std::uint8_t, 4> warm{255, 235, 190, 255};
  constexpr std::array<std::uint8_t, 4> cool{120, 200, 255, 255};
  const auto row = [&](AtlasSlot atlas, float em, float baseline) {
    TextRow line;
    line.atlas = atlas;
    line.em_pixels = em;
    line.x = 20.0F;
    line.y = baseline;
    line.glyphs = word;
    line.color = atlas == AtlasSlot::field ? warm : cool;
    if (atlas == AtlasSlot::coverage) {
      // Exact at the baked size (and snapped to whole pixels so the texels meet the pixels 1:1),
      // stretched everywhere else.
      line.scale = em == bake_em ? ag::CoverageScalePolicy::exact : ag::CoverageScalePolicy::scale;
      line.pixel_snap = em == bake_em;
    }
    return line;
  };
  content.rows = {row(AtlasSlot::field, 32.0F, 34.0F),  row(AtlasSlot::coverage, 32.0F, 70.0F),
                  row(AtlasSlot::field, 64.0F, 134.0F), row(AtlasSlot::coverage, 64.0F, 206.0F),
                  row(AtlasSlot::field, 96.0F, 300.0F), row(AtlasSlot::coverage, 96.0F, 396.0F)};
  content.counter.zero = shapeKey(Shape::ring);
  content.counter.one = shapeKey(Shape::bar);
  content.counter.advance_em = shape_advance_em;
  content.counter.em_pixels = 32.0F;
  content.counter.x = 20.0F;
  content.counter.y = 462.0F;
  content.counter.color = {255, 150, 150, 200};
  return content;
}

// ---- Placements ------------------------------------------------------------------------------

/// The placements of one row: the glyphs left to right, each at the pen, the pen moving by the
/// glyph's advance at the row's size. Plain arithmetic: this is the whole of the "layout".
[[nodiscard]] inline std::vector<ag::GlyphPlacement> rowPlacements(const TextRow &row) {
  if (row.placed)
    return *row.placed;
  std::vector<ag::GlyphPlacement> placements;
  placements.reserve(row.glyphs.size());
  float pen = row.x;
  for (const GlyphAdvance &glyph : row.glyphs) {
    placements.push_back({glyph.glyph, pen, row.y, row.em_pixels, row.color});
    pen += glyph.advance_em * row.em_pixels;
  }
  return placements;
}

/// The placements of the counter line for `frame`: the low `bits` bits of the frame number,
/// most significant first.
[[nodiscard]] inline std::vector<ag::GlyphPlacement> counterPlacements(const CounterLine &line,
                                                                       std::uint64_t frame) {
  std::vector<ag::GlyphPlacement> placements;
  placements.reserve(line.bits);
  float pen = line.x;
  for (std::uint32_t i = 0; i < line.bits; ++i) {
    const std::uint32_t shift = line.bits - 1U - i;
    const bool set = ((frame >> shift) & 1U) != 0U;
    placements.push_back({set ? line.one : line.zero, pen, line.y, line.em_pixels, line.color});
    pen += line.advance_em * line.em_pixels;
  }
  return placements;
}

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_CONTENT_HPP
