#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_INDEX_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_INDEX_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/core/result.hpp>
#include <terreate/integration/asset_graphics/glyph_placement.hpp>

// The CPU-only glyph index and instance data of the glyph renderer (#344, part 1): a lookup of an
// atlas by RasterKey, and the per-glyph instance records a vertex shader reads. No Vulkan,
// Graphics or third-party include.

namespace terreate::integration::asset_graphics {

/// What a glyph quad needs from one atlas entry, derived once by `GlyphIndex::build`.
///
/// The atlas entry's CONTENT rectangle is the glyph's whole bitmap (for a distance field the
/// bitmap already includes its `pad_px` border) and the bearings are those of that bitmap: the
/// quad that shows the glyph covers exactly the content rectangle, positioned from the pen origin
/// by the bearings. The entry's padding gutter (`rect` minus `content`) is never drawn.
struct GlyphQuadInfo {
  /// Left edge of the content in the page, `asset::uvFromRect(content, page_extent, inset)`.
  float u0 = 0.0F;
  /// Top edge of the content (v grows DOWN the page, like the rows of the image).
  float v0 = 0.0F;
  /// Right edge of the content.
  float u1 = 0.0F;
  /// Bottom edge of the content.
  float v1 = 0.0F;
  /// X of the content's left edge relative to the pen origin, pixels (the entry's value).
  std::int32_t bearing_x = 0;
  /// Y of the content's TOP edge relative to the pen origin, pixels, y DOWN: a glyph above the
  /// baseline has a NEGATIVE value (the entry's value, which is `-top` of FreeType).
  std::int32_t bearing_y = 0;
  /// The width of the content in texels (and of the quad at scale 1); at least 1.
  std::uint32_t w = 0;
  /// The height of the content in texels; at least 1.
  std::uint32_t h = 0;
  /// The page of the atlas the content is on.
  std::uint32_t page = 0;
};

/// A lookup of the glyphs of one `asset::GlyphAtlas`, by `asset::RasterKey`. A value type: it OWNS
/// copies of everything it needs (the entries' rectangles, bearings and UV and the atlas's kind,
/// extent and distance-field description) and does NOT borrow the atlas, which may be changed or
/// destroyed after `build`. It holds no pixels and no GPU object.
///
/// Const reads (`find`, the accessors, `buildGlyphInstances`) are thread-safe; copying and moving
/// are ordinary. A default-constructed index is empty (`find` always returns nullptr); `build`
/// never returns an empty one.
class GlyphIndex {
public:
  /// An empty index with no glyph.
  GlyphIndex() = default;

  /// Indexes `atlas`, validating it first with `asset::validate(atlas, {limits, false})`: the
  /// atlas limits are the DEFAULT ones (`asset::defaultAtlasLimits()`), and the overlap check is
  /// OFF (overlapping entries cannot make a quad wrong, only the pixels of the neighbour; it is
  /// the packer's contract, checked by `asset::checkPackResult`). A failure of the validation is
  /// returned as the `asset::FontError` it raises, unchanged.
  ///
  /// `uv_inset_texels` is the inset of `asset::uvFromRect`: 0 for the exact content rectangle, or
  /// for example 0.5 to keep bilinear filtering from reading the neighbour. It only shrinks the
  /// UV; the quad still covers the whole content. It has no default. An invalid value or an
  /// inset that does not fit a glyph is the `FontError` of `uvFromRect`.
  ///
  /// An atlas without entries fails with `GlyphInstanceError::empty_atlas`. An atlas without pixel
  /// pages (a pack plan) is accepted: the index needs geometry only. Allocation failure throws
  /// `std::bad_alloc`.
  [[nodiscard]] static auto build(const asset::GlyphAtlas &atlas, float uv_inset_texels)
      -> terreate::Result<GlyphIndex>;

  /// Like `build` with the atlas limits given by the caller (an atlas with more pages, entries
  /// or a larger page than the defaults).
  [[nodiscard]] static auto build(const asset::GlyphAtlas &atlas, float uv_inset_texels,
                                  const asset::AtlasLimits &limits) -> terreate::Result<GlyphIndex>;

  /// The quad data of `key`, or nullptr. The pointer is valid until the index is changed or
  /// destroyed. O(1) expected; nothing is copied.
  [[nodiscard]] auto find(const asset::RasterKey &key) const noexcept -> const GlyphQuadInfo *;

  /// What the pixels of every glyph mean (the atlas's kind).
  [[nodiscard]] auto kind() const noexcept -> asset::GlyphRasterKind { return kind_; }

  /// How the distance fields were generated: present exactly for the distance-field kinds.
  [[nodiscard]] auto df() const noexcept -> const std::optional<asset::DistanceFieldInfo> & {
    return df_;
  }

  /// The raster size glyphs are drawn from, as 26.6 fixed point, when there is exactly one:
  /// for a distance-field atlas `quantizeEmPixels(df.em_pixels)` (the convention of the RasterKey
  /// of a field; an entry baked at another size simply is not found); for coverage (and colour)
  /// the common `em_q6` of the entries, absent when the entries have several sizes.
  [[nodiscard]] auto bakeEmQ6() const noexcept -> std::optional<std::uint32_t> {
    return bake_em_q6_;
  }

  /// The number of pages the entries use: the highest entry page plus 1. It is what a GPU upload
  /// needs to hold; the atlas's own `pages` may be absent (a plan) or hold more.
  [[nodiscard]] auto pageCount() const noexcept -> std::uint32_t { return page_count_; }

  /// The size of every page, in texels.
  [[nodiscard]] auto pageExtent() const noexcept -> asset::AtlasExtent { return page_extent_; }

  /// The number of indexed glyphs; at least 1 for an index returned by `build`.
  [[nodiscard]] auto size() const noexcept -> std::size_t { return infos_.size(); }

private:
  asset::GlyphRasterKind kind_ = asset::GlyphRasterKind::coverage;
  std::optional<asset::DistanceFieldInfo> df_{};
  std::optional<std::uint32_t> bake_em_q6_{};
  std::uint32_t page_count_ = 0;
  asset::AtlasExtent page_extent_{};
  std::unordered_map<asset::RasterKey, std::uint32_t> lookup_{};
  std::vector<GlyphQuadInfo> infos_{};
};

/// One glyph quad as the vertex shader reads it, one record per glyph with per-instance rate: the
/// application draws 4 vertices (or 6, as it prefers) per instance and expands the corners itself.
///
/// The layout is FIXED and checked by static assertions: 40 bytes, no padding, trivially
/// copyable and standard layout, with the members at offsets 0, 8, 16, 32 and 36. They are the
/// offsets of the vertex attributes (`R32G32Sfloat`, `R32G32Sfloat`, `R32G32B32A32Sfloat`,
/// `R8G8B8A8Unorm`, `R32Uint`) that the draw part of #344 declares.
struct GlyphInstance {
  /// Pixel position of the quad's TOP-LEFT corner, y DOWN.
  std::array<float, 2> position{};
  /// Width and height of the quad in pixels.
  std::array<float, 2> size{};
  /// Texture rectangle `(u0, v0, u1, v1)` of the content, v growing down the page.
  std::array<float, 4> uv{};
  /// The placement's colour, unconverted.
  std::array<std::uint8_t, 4> color{};
  /// The atlas page.
  std::uint32_t page = 0;
};

static_assert(sizeof(GlyphInstance) == 40, "GlyphInstance is 40 bytes");
static_assert(alignof(GlyphInstance) == 4, "GlyphInstance is 4-byte aligned");
static_assert(offsetof(GlyphInstance, position) == 0);
static_assert(offsetof(GlyphInstance, size) == 8);
static_assert(offsetof(GlyphInstance, uv) == 16);
static_assert(offsetof(GlyphInstance, color) == 32);
static_assert(offsetof(GlyphInstance, page) == 36);
static_assert(std::is_trivially_copyable_v<GlyphInstance>);
static_assert(std::is_standard_layout_v<GlyphInstance>);
static_assert(sizeof(GlyphInstance) ==
                  sizeof(float) * (2 + 2 + 4) + sizeof(std::uint8_t) * 4 + sizeof(std::uint32_t),
              "GlyphInstance has no padding bytes");

/// Turns shaped placements into instance records and APPENDS them to `out`.
///
/// For each placement, in order:
///
/// 1. The placement is checked: `x`, `y` and `em_pixels` finite and
///    `em_pixels` above 0 (`invalid_placement`); only for coverage and colour with
///    `CoverageScalePolicy::exact`, `quantizeEmPixels(em_pixels)` must also be valid (below 1/128
///    is `invalid_placement`, above about 67 million is `size_overflow`). The detail names the
///    index.
/// 2. The lookup key is `{glyph, index.kind(), em_q6}` with `em_q6` chosen by the kind:
///    - distance-field kinds: the bake size, `index.bakeEmQ6()`; the draw scale is
///      `k = em_pixels / df.em_pixels` (the field is resolution independent);
///    - coverage and colour with `CoverageScalePolicy::exact`: `quantizeEmPixels(em_pixels)`, and
///      `k = 1`;
///    - coverage and colour with `CoverageScalePolicy::scale`: the atlas's single size
///      `index.bakeEmQ6()` (`invalid_options` when there is none) and `k = em_pixels / (em_q6 /
///      64)`: the bitmap is scaled, blurry for `k` other than 1.
/// 3. A glyph with no entry follows the policies: listed in `blank_glyphs` (counted
///    `skipped_blank`), else `MissingGlyphPolicy` (error, skip, or the `.notdef` of the same font
///    at the same key).
/// 4. The quad. With the entry's bearings `bx`, `by` (the content's top-left corner relative to the
///    pen origin, y down: `by` is NEGATIVE for ink above the baseline), content size `w`, `h` and
///    `k`, evaluated in IEEE binary64 in this fixed order and each result rounded ONCE to float
///    (round to nearest, ties to even):
///    `position.x = fma(bx, k, x)`, `position.y = fma(by, k, y)` (a single rounding),
///    `size = (w * k, h * k)`. With `pixel_snap`, the position is `floor(p + 0.5)` first. `uv` is
///    the entry's `(u0, v0, u1, v1)` as stored in the index, `page` the entry's page, `color` the
///    placement's. The same inputs give the same bytes on every platform. A position or size
///    beyond the float range is `size_overflow`.
///
/// Strong guarantee: on a failure `out` is left as it was (its size and contents; its capacity may
/// have grown) and no report is returned; on `std::bad_alloc` the exception propagates and `out` is
/// unchanged. The report counts every placement exactly once.
///
/// What it does not do: no shaping, no line layout, no clipping, no sorting and no deduplication of
/// the placements, no GPU object and no upload. Const reads of `index` are thread-safe; `out` needs
/// external synchronization. O(n log m) for n placements and m blank glyphs.
[[nodiscard]] auto
buildGlyphInstances(const GlyphIndex &index, std::span<const GlyphPlacement> placements,
                    const GlyphQuadOptions &options, std::vector<GlyphInstance> &out)
    -> terreate::Result<GlyphBuildReport>;

/// The width, in SCREEN pixels, over which a distance field goes from 0 to 1 when it is drawn at
/// `draw_em_pixels` per em: `2 * df.range_px * (draw_em_pixels / df.em_pixels)`, evaluated in
/// binary64 and rounded once to float.
///
/// The factor 2: `DistanceFieldInfo` stores `v = clamp(edge_value + d / (2 * range_px), 0, 1)` for
/// a signed distance `d` in bake pixels, so the field saturates at `d = +-range_px` and the whole
/// 0..1 ramp spans `2 * range_px` bake pixels (the msdfgen convention, where the "pixel range" is
/// the full width of the ramp). Scaling by the draw scale `k` gives the ramp's width on screen.
///
/// The value is NOT clamped: it may be below 1 for a small draw size. A shader should use
/// `max(value, 1.0)` so that the anti-aliasing never gets sharper than one pixel (the baseline
/// shader of the draw part does).
///
/// Fails with `GlyphInstanceError::invalid_placement` when `draw_em_pixels` is not finite or not
/// above 0, with the `asset::FontError` of `asset::validate(DistanceFieldInfo)` when `df` is
/// invalid, and with `size_overflow` when the result does not fit a float.
[[nodiscard]] auto screenPxRange(const asset::DistanceFieldInfo &df, float draw_em_pixels)
    -> terreate::Result<float>;

} // namespace terreate::integration::asset_graphics

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_INDEX_HPP
