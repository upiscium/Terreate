#ifndef TERREATE_ASSET_GLYPH_ATLAS_HPP
#define TERREATE_ASSET_GLYPH_ATLAS_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

// CPU-only glyph bitmap and atlas contracts (#342, part 2). Errors are the FontError values
// of font.hpp (category "terreate.asset.font"). No Vulkan, Graphics or third-party include.

namespace terreate::asset {

/// What the pixels of a glyph bitmap or an atlas page MEAN. The kind is separate from the
/// PixelFormat that stores them: the same r8 bytes may be coverage or a distance field.
/// rasterKindAllows() lists the legal combinations.
enum class GlyphRasterKind : std::uint8_t {
  /// Anti-aliased coverage (an A8 mask): 0 is empty, 1 is fully covered.
  coverage,
  /// A single-channel signed (or unsigned) distance field.
  sdf,
  /// A single-channel pseudo-distance field (distance to the edge's extension, sharper corners
  /// than a true distance field).
  psdf,
  /// A three-channel multi-channel distance field (the median of the channels is the distance).
  msdf,
  /// Multi-channel distance field plus a true distance field in alpha.
  mtsdf,
  /// A colored glyph (emoji, COLR, sbix): four 8-bit components in memory order B, G, R, A.
  color_bgra,
};

/// Whether `kind` is one of sdf, psdf, msdf, mtsdf: the kinds that need a DistanceFieldInfo.
[[nodiscard]] constexpr auto isDistanceFieldKind(GlyphRasterKind kind) noexcept -> bool {
  return kind == GlyphRasterKind::sdf || kind == GlyphRasterKind::psdf ||
         kind == GlyphRasterKind::msdf || kind == GlyphRasterKind::mtsdf;
}

/// Whether pixels of `format`, `interpretation` and `alpha` may hold glyphs of `kind`.
///
/// | kind | format | interpretation | alpha |
/// | --- | --- | --- | --- |
/// | coverage | r8 | linear | none |
/// | sdf, psdf | r8, r32f | linear | none |
/// | msdf | rgb8, rgba8, rgba32f | linear | none |
/// | mtsdf | rgba8, rgba32f | linear | none |
/// | color_bgra | rgba8 (memory order B, G, R, A) | srgb or linear | straight or premultiplied |
///
/// Everything else is refused, and so is a value that is not an enumerator. For color_bgra the
/// first component slot of `rgba8` holds BLUE and the third holds RED: PixelFormat has no BGRA
/// enumerator, and the Asset-Graphics side maps the bytes to a BGRA format or swizzles.
[[nodiscard]] auto rasterKindAllows(GlyphRasterKind kind, PixelFormat format,
                                    ColorInterpretation interpretation, AlphaMode alpha) noexcept
    -> bool;

/// How a distance field was generated and how its values are to be read. EXPLICIT: the numeric
/// members have no plausible default (a value-initialized DistanceFieldInfo is invalid:
/// range_px, em_pixels and edge_value fail validate). `is_signed` and `pad_px` have no invalid
/// state, so a forgotten one is NOT detected: set all five members, with designated initializers.
///
/// Reference reading of a stored value `v` for a signed distance `d` in bitmap pixels (positive
/// inside the glyph): `v = clamp(edge_value + d / (2 * range_px), 0, 1)`; for edge_value 0.5 the
/// field saturates at `d = +-range_px`. For an unsigned field `d` is replaced by `|d|`. The
/// library never evaluates this; it is the meaning a generator (#343) and a shader agree on.
struct DistanceFieldInfo {
  /// The distance in bitmap pixels at which the stored value saturates; finite, above 0.
  float range_px = 0.0F;
  /// The pixels-per-em the field was generated at; finite, above 0.
  float em_pixels = 0.0F;
  /// Whether the field encodes the side (inside/outside) as well as the magnitude.
  bool is_signed = false;
  /// The stored value at the outline, 0..1 (0.5 for the usual signed field); finite. The default
  /// is NaN so that an unset value is rejected.
  float edge_value = std::numeric_limits<float>::quiet_NaN();
  /// The width in pixels of the border of the bitmap that holds field values outside the glyph
  /// box. The border is part of the bitmap's extent: `2 * pad_px` is below its width and height.
  std::uint32_t pad_px = 0;

  /// Equal when all members are equal (a NaN `edge_value` is never equal).
  [[nodiscard]] friend bool operator==(const DistanceFieldInfo &,
                                       const DistanceFieldInfo &) noexcept = default;
};

/// Checks a DistanceFieldInfo: `range_px` and `em_pixels` finite and above 0, `edge_value` finite
/// in 0..1 (FontError::invalid_distance_field_info). The message names the field.
[[nodiscard]] auto validate(const DistanceFieldInfo &info) -> terreate::Result<void>;

/// One rasterized glyph as plain, owning data: the glyph, how its pixels are to be read, the
/// pixels, and where the bitmap sits relative to the pen.
///
/// A glyph without ink (a space) has no bitmap: an ImageData cannot be empty. Nothing is
/// guaranteed until validate() succeeds. Backend facts go into `custom`.
struct GlyphBitmap {
  /// The glyph the bitmap shows (font not 0).
  GlyphKey key{};
  /// What the pixels mean.
  GlyphRasterKind kind = GlyphRasterKind::coverage;
  /// The pixels: a single 2D layer with one mip level. Rows run top-first.
  ImageData image{};
  /// X of the bitmap's left edge relative to the pen origin, in pixels (any sign).
  std::int32_t bearing_x_px = 0;
  /// Y of the bitmap's top edge relative to the pen origin, in pixels, y DOWN (the GlyphMetrics
  /// convention): a bitmap above the baseline has a negative value. For a distance field the
  /// bitmap includes its `pad_px` border, and the bearing is that of the padded bitmap.
  std::int32_t bearing_y_px = 0;
  /// Required for the distance-field kinds, absent otherwise.
  std::optional<DistanceFieldInfo> df{};
  /// Backend- or format-specific information; keys not empty, unique.
  std::vector<CustomEntry> custom{};
};

/// Checks a GlyphBitmap and reports the first violation, in this order: `key.font` not 0
/// (invalid_font_id); the image (validate(ImageData), wrapped as invalid_bitmap with the
/// underlying code and detail in the message), then one layer, one mip level and depth 1
/// (invalid_bitmap); kind is an enumerator and kind x format x interpretation x alpha is allowed
/// (invalid_raster_kind); `df` present for a distance-field kind (missing_distance_field_info) and
/// absent otherwise (invalid_distance_field_info), valid (validate(DistanceFieldInfo)) and
/// `2 * pad_px` below the width and the height (invalid_distance_field_info); the custom keys
/// (invalid_custom_entry); `bearing_x_px + width` and `bearing_y_px + height` within int32
/// (size_overflow).
[[nodiscard]] auto validate(const GlyphBitmap &bitmap) -> terreate::Result<void>;

/// The size of an atlas page in pixels (an atlas page is always 2D).
struct AtlasExtent {
  /// Width in pixels; at least 1 in a valid atlas.
  std::uint32_t width = 0;
  /// Height in pixels; at least 1 in a valid atlas.
  std::uint32_t height = 0;

  /// Equal when both dimensions are equal.
  [[nodiscard]] friend constexpr bool operator==(const AtlasExtent &,
                                                 const AtlasExtent &) noexcept = default;
};

/// A rectangle of an atlas page in integer pixels, top-left origin (y grows downward, like the
/// rows of an ImageData): pixels `x <= px < x + w`, `y <= py < y + h`. This is the source of
/// truth of where a glyph is; UV is derived from it by uvFromRect and is stored nowhere.
struct AtlasRect {
  /// The left edge.
  std::uint32_t x = 0;
  /// The top edge.
  std::uint32_t y = 0;
  /// The width in pixels.
  std::uint32_t w = 0;
  /// The height in pixels.
  std::uint32_t h = 0;

  /// The exclusive right edge `x + w`, in 64 bits so it cannot wrap.
  [[nodiscard]] constexpr auto right() const noexcept -> std::uint64_t {
    return std::uint64_t{x} + std::uint64_t{w};
  }
  /// The exclusive bottom edge `y + h`, in 64 bits so it cannot wrap.
  [[nodiscard]] constexpr auto bottom() const noexcept -> std::uint64_t {
    return std::uint64_t{y} + std::uint64_t{h};
  }

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const AtlasRect &,
                                                 const AtlasRect &) noexcept = default;
};

/// Whether `inner` lies entirely inside `outer` (both edges, 64-bit arithmetic).
[[nodiscard]] constexpr auto contains(const AtlasRect &outer, const AtlasRect &inner) noexcept
    -> bool {
  return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
         inner.bottom() <= outer.bottom();
}

/// Whether two rectangles share at least one pixel. Rectangles are half-open, so rectangles that
/// only touch (`a.right() == b.x`) do not overlap; an empty rectangle overlaps nothing.
[[nodiscard]] constexpr auto overlaps(const AtlasRect &a, const AtlasRect &b) noexcept -> bool {
  return a.w != 0 && a.h != 0 && b.w != 0 && b.h != 0 && a.x < b.right() && b.x < a.right() &&
         a.y < b.bottom() && b.y < a.bottom();
}

/// Texture coordinates derived from an AtlasRect: `u` runs left to right and `v` TOP to bottom
/// (v 0 is the first row of the page, matching ImageData rows and MeshData UV).
struct AtlasUv {
  /// The left edge.
  float u0 = 0.0F;
  /// The top edge.
  float v0 = 0.0F;
  /// The right edge.
  float u1 = 0.0F;
  /// The bottom edge.
  float v1 = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const AtlasUv &,
                                                 const AtlasUv &) noexcept = default;
};

/// Derives the texture coordinates of `rect` on a page of size `page`.
///
/// Pixel EDGES are used, with no half-texel offset: `u0 = (x + inset) / W`, `v0 = (y + inset) / H`,
/// `u1 = (x + w - inset) / W`, `v1 = (y + h - inset) / H`, where W and H are the page width and
/// height and `inset` is `inset_texels`. The numerators and the division are evaluated in IEEE
/// binary64 (the numerator is exact for `inset_texels` 0) and each coordinate is rounded once to
/// float (round to nearest, ties to even). The result therefore is a pure function of its
/// arguments: the same on every platform, in 0..1, and, for `inset_texels` 0, exactly 0 or 1 for an
/// edge on the page border. A rect that fills the page gives `{0, 0, 1, 1}`.
///
/// `inset_texels` has no default: pass 0 for the exact rectangle, or for example 0.5 to keep
/// bilinear filtering from reading the neighbouring glyph (callers that need it choose it).
///
/// Fails with invalid_atlas_page (a page dimension is 0), atlas_rect_out_of_bounds (the rect is
/// empty, reaches past the page, or `2 * inset_texels` is not below the rect's width and height)
/// or invalid_scale (`inset_texels` not finite or negative). With a page above 2^24 pixels in
/// a dimension two texels may map to one float; AtlasLimits keeps pages far below that.
[[nodiscard]] auto uvFromRect(const AtlasRect &rect, const AtlasExtent &page, float inset_texels)
    -> terreate::Result<AtlasUv>;

/// Quantizes a pixels-per-em value to 26.6 fixed point, the integer used in a RasterKey:
/// `floor(em_pixels * 64 + 0.5)` (half up), evaluated in binary64 (the product is exact).
/// So two sizes less than 1/64 px apart usually share a key, and 16.0 is 1024.
///
/// Fails with invalid_scale (not finite, not above 0, or the result is 0 because `em_pixels` is
/// below 1/128) or size_overflow (the result does not fit uint32, `em_pixels` above about
/// 67108863.99).
[[nodiscard]] auto quantizeEmPixels(float em_pixels) -> terreate::Result<std::uint32_t>;

/// The pixels-per-em of a 26.6 value: `em_q6 / 64`, exact in binary64 and rounded once to float
/// (exact up to 2^18 px). The inverse of quantizeEmPixels for values it returned.
[[nodiscard]] auto dequantizeEmPixels(std::uint32_t em_q6) noexcept -> float;

/// What names one rasterized glyph in an atlas: the glyph, what its pixels mean, and the size it
/// was rasterized at. Everything is an integer, so equality, ordering and hash never depend on
/// float bits.
struct RasterKey {
  /// The glyph.
  GlyphKey glyph{};
  /// What the pixels mean.
  GlyphRasterKind kind = GlyphRasterKind::coverage;
  /// The size in pixels per em as 26.6 fixed point (quantizeEmPixels); at least 1 in a valid key.
  /// For a distance-field atlas this is by convention the generation size, `df.em_pixels`
  /// quantized; that is not checked.
  std::uint32_t em_q6 = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const RasterKey &,
                                                 const RasterKey &) noexcept = default;
  /// Ordered by glyph (font, then glyph id), then kind, then em_q6.
  [[nodiscard]] friend constexpr auto operator<=>(const RasterKey &,
                                                  const RasterKey &) noexcept = default;
};

/// Makes the RasterKey of `glyph` rasterized as `kind` at `em_pixels` (quantizeEmPixels; fails
/// like it).
[[nodiscard]] auto makeRasterKey(GlyphKey glyph, GlyphRasterKind kind, float em_pixels)
    -> terreate::Result<RasterKey>;

/// The bounds validation applies to counts and page sizes, so a hostile atlas cannot ask for
/// unbounded work. A SEPARATE struct from FontLimits (font.hpp): the font limits describe faces,
/// and adding members to FontLimits would change a merged public type and tie every font check
/// to atlas numbers. Like FontLimits, a value-initialized AtlasLimits holds the numbers below
/// and defaultAtlasLimits() returns them; validate() takes the limits explicitly.
struct AtlasLimits {
  /// The most pages an atlas or a pack policy may have: 64.
  std::uint32_t max_pages = 64;
  /// The most entries one atlas may have: 1048576.
  std::uint32_t max_entries = 1'048'576;
  /// The largest page width or height: 16384.
  std::uint32_t max_page_dimension = 16'384;
};

/// The conservative default limits (a value-initialized AtlasLimits).
[[nodiscard]] auto defaultAtlasLimits() noexcept -> AtlasLimits;

/// The rules a packer (#343 or an application) packs by. TYPE ONLY: the library has no packer;
/// a packer reads this and produces a GlyphAtlas, and validate(GlyphAtlas) checks the outcome.
struct AtlasPackPolicy {
  /// Pixels reserved around each glyph (on all four sides) inside its entry's `rect`.
  std::uint32_t padding_px = 0;
  /// Whether a packer may rotate glyphs by 90 degrees. Must be false: no entry can say it is
  /// rotated yet (validate gives rotation_not_supported).
  bool allow_rotate = false;
  /// The size of every page.
  AtlasExtent page_extent{};
  /// The most pages the packer may create.
  std::uint32_t max_pages = 0;
};

/// Checks a pack policy against the limits: `allow_rotate` false (rotation_not_supported),
/// both page dimensions in 1..`limits.max_page_dimension` and `2 * padding_px` below both
/// (invalid_atlas_page), `max_pages` in 1..`limits.max_pages` (invalid_atlas_page for 0,
/// limit_exceeded above).
[[nodiscard]] auto validate(const AtlasPackPolicy &policy, const AtlasLimits &limits)
    -> terreate::Result<void>;

/// One glyph placed in an atlas.
struct GlyphAtlasEntry {
  /// Which glyph, kind and size; unique in the atlas.
  RasterKey raster{};
  /// The whole area the entry reserves on its page, padding included. Entries of one page do not
  /// overlap in `rect`.
  AtlasRect rect{};
  /// The glyph's own pixels (the bitmap): not empty and inside `rect`. Sample this area (see
  /// uvFromRect); the part of `rect` outside it is padding.
  AtlasRect content{};
  /// The page index; below `pages.size()` when pages are present.
  std::uint32_t page = 0;
  /// X of `content`'s left edge relative to the pen origin, in pixels (the GlyphBitmap value).
  std::int32_t bearing_x_px = 0;
  /// Y of `content`'s top edge relative to the pen origin, pixels, y DOWN (the GlyphBitmap value).
  std::int32_t bearing_y_px = 0;
  /// Backend- or packer-specific information; keys not empty, unique.
  std::vector<CustomEntry> custom{};
};

/// A glyph atlas as plain, owning, copyable data: pages of pixels (optional), and where each glyph
/// is. It holds ONE kind of glyph (every entry's `raster.kind` is `kind`) and no GPU object.
///
/// `pages` may be EMPTY: an atlas without pixels is a legal pack plan (entry positions only), for
/// a packer that runs before rasterization, or a test. When pages are present there is one per
/// page, each of `page_extent`. Entries are stored in pack order; `find` is a linear search, an
/// application with many lookups builds its own index (for example a
/// `std::unordered_map<RasterKey, std::size_t>` with the provided hash). Const reads are
/// thread-safe; writing needs external synchronization.
struct GlyphAtlas {
  /// What the pixels of every entry mean.
  GlyphRasterKind kind = GlyphRasterKind::coverage;
  /// The size of every page; both dimensions at least 1.
  AtlasExtent page_extent{};
  /// The page pixels, owning; empty for a plan without pixels. Each is a single 2D layer of
  /// `page_extent`, one mip level, and the format of the others, allowed for `kind`.
  std::vector<ImageData> pages{};
  /// The placed glyphs.
  std::vector<GlyphAtlasEntry> entries{};
  /// How the distance fields of the atlas were generated: required for the distance-field kinds,
  /// absent otherwise.
  std::optional<DistanceFieldInfo> df{};
  /// Backend- or packer-specific information; keys not empty, unique.
  std::vector<CustomEntry> custom{};

  /// The first entry whose `raster` equals `key`, or nullptr. The pointer is valid until the atlas
  /// is changed. O(n); nothing is copied.
  [[nodiscard]] auto find(const RasterKey &key) const noexcept -> const GlyphAtlasEntry *;
};

/// How validate(GlyphAtlas) runs. There is NO default: the constructor needs both values, so the
/// cost of the overlap check is always a decision of the caller.
struct AtlasValidateOptions {
  /// The bounds of the atlas.
  AtlasLimits limits;
  /// Whether to check that no two entries of one page overlap (O(n log n)). Without it the other
  /// rules (bounds, duplicates, pages) are still checked.
  bool check_overlap;

  /// Both values are required.
  constexpr AtlasValidateOptions(const AtlasLimits &atlas_limits, bool overlap_check) noexcept
      : limits(atlas_limits), check_overlap(overlap_check) {}
};

/// Checks a GlyphAtlas and reports the first violation with the offending field or entry index in
/// the message. Nothing is repaired. Order: `kind` is an enumerator; page extent in
/// 1..`limits.max_page_dimension` (invalid_atlas_page); `df` present exactly for the
/// distance-field kinds and valid (missing_distance_field_info, invalid_distance_field_info);
/// custom keys (invalid_custom_entry); page count and entry count within the limits
/// (limit_exceeded); each page (invalid_atlas_page: invalid ImageData, not one 2D layer and one
/// mip, extent differs from `page_extent`, format differs from page 0; invalid_raster_kind: the
/// format is not allowed for `kind`); each entry in index order (invalid_font_id;
/// invalid_raster_kind: the entry's kind differs; invalid_scale: `em_q6` is 0; invalid_atlas_page:
/// `page` not below the page count, or, without pixels, not below `limits.max_pages`;
/// atlas_rect_out_of_bounds: `content` or `rect` is empty, `rect` is not inside the page, `content`
/// not inside `rect`; size_overflow: a bearing plus the content size does not fit int32;
/// invalid_custom_entry); duplicate RasterKeys (duplicate_atlas_entry, the message names both
/// indices, O(n)); and with `check_overlap` the overlap of `rect`s of one page
/// (atlas_rect_overlap).
///
/// The overlap check sorts the rectangles of each page by left edge and sweeps them left to
/// right, keeping the rectangles that cross the sweep line in an ordered set by top edge;
/// each new rectangle is compared with its two neighbours there. That is O(n log n) and finds an
/// overlap if one exists. It reports the first overlap the sweep meets: the later-starting entry
/// in the sweep and the earlier one it hits, both by index, deterministically (it is not
/// necessarily the lowest index pair).
[[nodiscard]] auto validate(const GlyphAtlas &atlas, const AtlasValidateOptions &options)
    -> terreate::Result<void>;

} // namespace terreate::asset

namespace std {
/// Hash of a RasterKey: the GlyphKey hash mixed with `kind` and `em_q6` (a 64-bit multiply-xor
/// mix, the same on every platform with a 64-bit size_t; integers only).
template <> struct hash<terreate::asset::RasterKey> {
  /// The hash of the key.
  [[nodiscard]] auto operator()(const terreate::asset::RasterKey &key) const noexcept -> size_t {
    constexpr uint64_t kMul = 0x9E3779B97F4A7C15ULL;
    uint64_t h = static_cast<uint64_t>(hash<terreate::asset::GlyphKey>{}(key.glyph));
    h ^= ((static_cast<uint64_t>(key.em_q6) << 8U) | static_cast<uint64_t>(key.kind)) * kMul;
    h ^= h >> 32U;
    h *= kMul;
    h ^= h >> 29U;
    return static_cast<size_t>(h);
  }
};
} // namespace std

#endif // TERREATE_ASSET_GLYPH_ATLAS_HPP
