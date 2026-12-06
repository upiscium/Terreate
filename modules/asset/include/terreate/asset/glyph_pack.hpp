#ifndef TERREATE_ASSET_GLYPH_PACK_HPP
#define TERREATE_ASSET_GLYPH_PACK_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/core/result.hpp>

// CPU-only glyph atlas packing (#343, part 2): a deterministic shelf packer over the glyph atlas
// contract of glyph_atlas.hpp. No Vulkan, Graphics or third-party include. Errors are PackError
// values (category "terreate.asset.glyph_pack"); FontError is not extended.
//
// PADDING, two different things that are independent of each other:
//   * AtlasPackPolicy::padding_px is OUTSIDE padding BETWEEN glyphs: an entry's `rect` is its
//     `content` grown by padding_px on all four sides (rect.w == content.w + 2 * padding_px), the
//     content lies inside the rect.
//   * DistanceFieldInfo::pad_px is padding INSIDE the glyph bitmap: the border of the bitmap that
//     holds field values outside the glyph box. It is part of the bitmap, so it is part of the
//     content (and of PackItem::width/height).

namespace terreate::asset {

/// The failures of glyph packing. Values start at 1; new values are appended (never reordered).
/// Failures of the delegated validators of glyph_atlas.hpp (validate(GlyphBitmap) of an input
/// bitmap, validate(AtlasPackPolicy), validate(DistanceFieldInfo)) are returned as the FontError
/// they raise, unchanged; everything else uses these values.
enum class PackError : std::uint8_t {
  /// The items need more than `policy.max_pages` pages.
  atlas_full = 1,
  /// One item, with its padding, does not fit an empty page.
  glyph_too_large,
  /// Input bitmaps do not agree in PixelFormat, ColorInterpretation or AlphaMode (the pages of
  /// one atlas share one format).
  mixed_format,
  /// Input bitmaps do not agree in their DistanceFieldInfo, or differ from `options.df` (a
  /// GlyphAtlas has exactly one).
  mixed_distance_field_info,
  /// A PackOptions member breaks a rule: an unknown enumerator, `df` missing for a distance-field
  /// kind or present for another kind.
  invalid_option,
  /// A PackItem breaks a rule: font 0, em_q6 0, a size of 0, a bearing plus size beyond int32; or
  /// an input bitmap does not match the plan entry it is blitted into.
  invalid_pack_item,
  /// Two items (or two raster keys of the bitmap form) have the same RasterKey.
  duplicate_item,
  /// The atlas a packer returned does not conform: validate(GlyphAtlas) with the overlap check
  /// failed (the underlying code is in the message), the pages are not empty, an item is missing
  /// or extra, or an entry's rect, content, page or bearings do not follow the item and policy
  /// (padding conformance).
  invalid_pack_result,
  /// An item's or bitmap's kind differs from `options.kind`, or the kind of an input bitmap
  /// differs from the kind of its raster key.
  kind_mismatch,
  /// There are more items than `limits.max_entries`.
  limit_exceeded,
  /// The plan given to blitAtlas is not usable: it has pixels already, it fails validate(), its
  /// kind, page extent or df differs from the options, or its entries and the bitmaps do not pair
  /// up one to one.
  invalid_plan,
  /// An AtlasPackerView was used without a bound callable.
  packer_not_bound,
  /// The bound packer threw an exception (its what() is in the message).
  packer_failed,
  /// A size computation (page bytes, page count times page bytes) does not fit std::size_t.
  size_overflow,
};

/// The category of PackError codes (name "terreate.asset.glyph_pack").
[[nodiscard]] auto glyph_pack_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a PackError.
[[nodiscard]] auto make_error_code(PackError error) noexcept -> std::error_code;

/// One glyph to place: what it is called and how large its content is, nothing else. The pixels
/// are not needed to plan (a plan can be made before rasterization).
struct PackItem {
  /// The glyph, kind and size; unique among the items; `raster.kind` equals `options.kind`.
  RasterKey raster{};
  /// Width of the content in pixels, WITHOUT the pack padding; at least 1. For a distance field
  /// this includes the bitmap's own `pad_px` border.
  std::uint32_t width = 0;
  /// Height of the content in pixels, WITHOUT the pack padding; at least 1.
  std::uint32_t height = 0;
  /// Copied to the entry unchanged (the GlyphBitmap convention: left edge from the pen origin).
  std::int32_t bearing_x_px = 0;
  /// Copied to the entry unchanged (the GlyphBitmap convention: top edge from the pen origin,
  /// y DOWN).
  std::int32_t bearing_y_px = 0;
};

/// The built-in packing algorithms. Only the shelf packer exists; a skyline or max-rects packer
/// is a later, append-only addition (or an application's own AtlasPackerView).
enum class PackAlgorithm : std::uint8_t {
  /// Deterministic shelf packing, see packShelf.
  shelf,
};

/// What fills the padding gutter (the ring of `rect` around `content`) when pixels are written.
/// REQUIRED, no default.
enum class PadFill : std::uint8_t {
  /// The gutter stays zero (the page background is zero). For an UNSIGNED distance field zero
  /// means "on the edge", and for a signed one "far outside"; with filtering this can leak a
  /// halo into the neighbour, so zero is not recommended for distance fields.
  zero,
  /// Every gutter pixel copies the nearest pixel of the content: a pixel beside an edge of the
  /// content copies the content pixel in the same row (or column) at that edge, and a CORNER
  /// gutter pixel (diagonal to the content) copies the content corner pixel. In other words each
  /// gutter pixel (x, y) takes the content pixel (clamp(x, content.x, content.right - 1),
  /// clamp(y, content.y, content.bottom - 1)). Recommended for distance fields.
  replicate_edge,
};

/// All the choices of a pack call. EXPLICIT: construct it with every value, there is no default
/// policy, algorithm, fill or kind.
struct PackOptions {
  /// The page size, outside padding, page count limit and rotation (must be false).
  AtlasPackPolicy policy;
  /// The bounds (pages, entries, page dimension); checked before anything is allocated.
  AtlasLimits limits;
  /// The built-in algorithm. Ignored when an AtlasPackerView is given (still required to be an
  /// enumerator).
  PackAlgorithm algorithm;
  /// The padding gutter content; used when pixels are written (packAtlas, blitAtlas), ignored by
  /// planAtlas (still required to be an enumerator).
  PadFill fill;
  /// What the pixels mean; every item and bitmap must have this kind.
  GlyphRasterKind kind;
  /// The distance-field description of the atlas: present for the distance-field kinds (and equal
  /// to every bitmap's), absent otherwise.
  std::optional<DistanceFieldInfo> df;

  /// All values are required.
  PackOptions(const AtlasPackPolicy &pack_policy, const AtlasLimits &atlas_limits,
              PackAlgorithm pack_algorithm, PadFill pad_fill, GlyphRasterKind raster_kind,
              const std::optional<DistanceFieldInfo> &field)
      : policy(pack_policy), limits(atlas_limits), algorithm(pack_algorithm), fill(pad_fill),
        kind(raster_kind), df(field) {}
};

/// A small, non-owning, synchronous view of an application-provided packer, modelled on
/// ResourceResolverView. The bound target (an object with `operator()`, a lambda, a function
/// pointer object) is borrowed: it must outlive this view and every call. Binding allocates
/// nothing and takes an object lvalue (not a temporary, not a const object).
///
/// The target is called as `Result<GlyphAtlas>(std::span<const PackItem>, const PackOptions &)`
/// and may throw (packer_failed; a std::bad_alloc propagates). It receives items and options that
/// already passed the input checks of planAtlas (valid, unique keys, every item fits an empty
/// page), in the caller's order, and returns a PLAN: no pixels, one entry per item. Whatever it
/// returns is untrusted: planAtlas runs checkPackResult on it.
class AtlasPackerView {
private:
  using Callback = terreate::Result<GlyphAtlas> (*)(std::span<const PackItem>, const PackOptions &,
                                                    void *);

  constexpr AtlasPackerView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(std::span<const PackItem> items, const PackOptions &options, void *state)
      -> terreate::Result<GlyphAtlas> {
    return std::invoke(*static_cast<Target *>(state), items, options);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: packing through it fails with PackError::packer_not_bound.
  constexpr AtlasPackerView() noexcept = default;

  /// Binds a borrowed callable object without allocating or taking ownership.
  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_invocable_r_v<terreate::Result<GlyphAtlas>, Target &,
                                   std::span<const PackItem>, const PackOptions &>
  [[nodiscard]] static constexpr AtlasPackerView bind(Target &target) noexcept {
    return AtlasPackerView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  /// Whether a packer is bound.
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// Calls the bound packer (PackError::packer_not_bound when unbound; an exception becomes
  /// packer_failed). The result is returned as the packer produced it, unchecked.
  [[nodiscard]] auto pack(std::span<const PackItem> items, const PackOptions &options) const
      -> terreate::Result<GlyphAtlas>;
};

/// Builds the pack items of rasterized glyphs. `rasters[i]` names `bitmaps[i]` (a GlyphBitmap has
/// no pixel size, so the RasterKey, which carries `em_q6`, comes alongside; for a distance field
/// by convention `em_q6` is `df.em_pixels` quantized).
///
/// Checks, in this order for each index: the spans have equal length (invalid_pack_item);
/// validate(GlyphBitmap) (the FontError it raises, unchanged); `rasters[i].glyph == bitmaps[i].key`
/// (invalid_pack_item) and `rasters[i].kind == bitmaps[i].kind` (kind_mismatch); then, against
/// bitmap 0: PixelFormat, interpretation and alpha equal (mixed_format) and `df` equal
/// (mixed_distance_field_info). The messages name the index. Item i is the content size and
/// bearings of bitmap i; the width and height of the item are those of the bitmap.
[[nodiscard]] auto makePackItems(std::span<const GlyphBitmap> bitmaps,
                                 std::span<const RasterKey> rasters)
    -> terreate::Result<std::vector<PackItem>>;

/// The built-in shelf packer. Returns a plan (no pixels) and does NOT run checkPackResult; use
/// planAtlas for the checked result. It validates its inputs exactly like planAtlas, in this
/// order and each failing for the first violation by index:
///
/// 1. options: `algorithm`, `fill`, `kind` are enumerators, `df` present exactly for a
///    distance-field kind and valid (invalid_option, or the FontError of
///    validate(DistanceFieldInfo)), validate(policy, limits) (FontError: rotation_not_supported for
///    allow_rotate, invalid_atlas_page, limit_exceeded);
/// 2. `items.size() <= limits.max_entries` (limit_exceeded);
/// 3. each item (invalid_pack_item, kind_mismatch);
/// 4. duplicate RasterKeys (duplicate_item; names both indices), before any placement;
/// 5. each item, with padding, fits an empty page (glyph_too_large; names the lowest index).
///
/// ALGORITHM. Items are sorted by (height descending, width descending, RasterKey ascending);
/// keys are unique, so the order is total and the result does not depend on the order of `items`.
/// Items are placed in that order, FIRST FIT by page: for each page from 0, the topmost shelf that
/// is tall enough and has room (leftmost position: shelves are filled left to right); else a new
/// shelf below the last one on that page, if the page has the height; else the next page. A new
/// page is opened when the item fits no open page, up to `policy.max_pages`; beyond that the whole
/// call fails with atlas_full naming the item's index in `items`. Shelf height is the height of
/// the first item put on it (the tallest, since heights are sorted descending). No partial result.
///
/// `GlyphAtlas::entries` are ordered in PLACEMENT order (the sort order), not in input order. The
/// entries are `{raster, rect, content, page, bearings}` with `rect = content grown by
/// padding_px on all sides`; `pages` is empty; `page_extent` is `policy.page_extent`; the atlas
/// holds exactly the pages the entries use (no page is trimmed: every page, also the last, has
/// `policy.page_extent`).
///
/// COMPLEXITY. n items, s shelves in all pages: O(n log n) for the sort and the duplicate check
/// plus O(n * s) for the shelf search (s is at most about max_pages * page_height /
/// smallest_item_height). Memory O(n + s). Nothing is allocated before the limits are checked.
[[nodiscard]] auto packShelf(std::span<const PackItem> items, const PackOptions &options)
    -> terreate::Result<GlyphAtlas>;

/// Checks that `atlas` is a conforming pack plan of `items` under `options`, regardless of who
/// produced it. Reports the first violation as invalid_pack_result (the message names the entry
/// or item index): `kind`, `page_extent` and `df` equal the options'; `pages` is empty; the entry
/// count equals the item count and every entry matches exactly one item by RasterKey, once
/// (nothing missing, nothing extra); each entry's `content` has the item's width and height, its
/// bearings equal the item's, its `rect` equals `content` grown by `policy.padding_px` on all
/// four sides, and its `page` is below `policy.max_pages`; and finally
/// `validate(atlas, {options.limits, check_overlap = true})` (wrapped, the underlying code and
/// message are in the message). Custom entries and the order of entries are not constrained.
/// O(n log n).
[[nodiscard]] auto checkPackResult(const GlyphAtlas &atlas, std::span<const PackItem> items,
                                   const PackOptions &options) -> terreate::Result<void>;

/// Plans the atlas with the built-in algorithm of `options.algorithm` and ALWAYS runs
/// checkPackResult on the result (a built-in result passes by construction; the check is the
/// safety net). The result has no pixels (`pages` empty), which is a legal atlas. Fails like
/// packShelf, or checkPackResult.
[[nodiscard]] auto planAtlas(std::span<const PackItem> items, const PackOptions &options)
    -> terreate::Result<GlyphAtlas>;

/// Plans the atlas with an application packer. The same input checks as packShelf run first
/// (the packer never sees an invalid or duplicated item), then the packer is called, then
/// checkPackResult runs on whatever it returned, so a packer that overlaps entries, leaves a
/// page, gets the padding wrong or drops an item is rejected with invalid_pack_result. An unbound
/// view fails with packer_not_bound.
[[nodiscard]] auto planAtlas(std::span<const PackItem> items, const PackOptions &options,
                             AtlasPackerView packer) -> terreate::Result<GlyphAtlas>;

/// Writes the pixels of a plan. `plan` is consumed (taken by value). `rasters[i]` names
/// `bitmaps[i]` as in makePackItems.
///
/// Checks: makePackItems(bitmaps, rasters); every bitmap has `options.kind` (kind_mismatch) and
/// its `df` equals `options.df` (mixed_distance_field_info); the plan has NO pixels and conforms
/// (checkPackResult against the items, a failure is invalid_plan with the cause in the message);
/// plan entries and bitmaps pair up by RasterKey one to one (invalid_plan; a duplicate raster
/// key is duplicate_item). Sizes are checked in 64-bit arithmetic before any allocation
/// (size_overflow).
///
/// The result has one page per page index the plan uses (`max(entry.page) + 1`, none for an empty
/// plan), each an ImageData of `plan.page_extent` (never trimmed), one 2D layer, one mip level, the
/// PixelFormat, interpretation and alpha of the bitmaps, tightly packed, background ZERO (all
/// bytes 0, which is 0.0 for the float formats). Each bitmap is copied row by row through the
/// subresource layout of its image (a padded row pitch is honoured, the padding bytes are not
/// copied) into `entry.content`; then the gutter (`rect` minus `content`) is filled as
/// `options.fill` says. Memory is `pages * page_extent.width * page_extent.height * pixel size`;
/// it is bounded by the limits (`max_pages`, `max_page_dimension`) and the pixel size, and
/// allocation failure throws std::bad_alloc like the rest of Asset.
/// Time O(n log n) plus the bytes written (content bytes plus gutter bytes).
[[nodiscard]] auto blitAtlas(GlyphAtlas plan, std::span<const GlyphBitmap> bitmaps,
                             std::span<const RasterKey> rasters, const PackOptions &options)
    -> terreate::Result<GlyphAtlas>;

/// planAtlas (with the built-in algorithm) followed by blitAtlas: the atlas with pixels.
[[nodiscard]] auto packAtlas(std::span<const GlyphBitmap> bitmaps,
                             std::span<const RasterKey> rasters, const PackOptions &options)
    -> terreate::Result<GlyphAtlas>;

/// planAtlas (with `packer`) followed by blitAtlas.
[[nodiscard]] auto packAtlas(std::span<const GlyphBitmap> bitmaps,
                             std::span<const RasterKey> rasters, const PackOptions &options,
                             AtlasPackerView packer) -> terreate::Result<GlyphAtlas>;

} // namespace terreate::asset

namespace std {
/// Lets PackError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::PackError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_GLYPH_PACK_HPP
