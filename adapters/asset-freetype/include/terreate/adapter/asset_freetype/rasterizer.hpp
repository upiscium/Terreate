#ifndef TERREATE_ADAPTER_ASSET_FREETYPE_RASTERIZER_HPP
#define TERREATE_ADAPTER_ASSET_FREETYPE_RASTERIZER_HPP

#include <cstdint>
#include <memory>
#include <optional>
#include <system_error>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/font.hpp>
#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/glyph_outline.hpp>
#include <terreate/core/result.hpp>

/// The FreeType Adapter (#527): opens one TrueType or OpenType face from application-provided bytes
/// and describes it as an `asset::FontFace`. It implements the font contracts of Asset
/// (`asset::FontSource`, `asset::FontFace`, `asset::FontLimits`, `asset::DecodeLimits`) with one
/// backend, FreeType, which is a private implementation detail: no public header includes it and
/// a consumer of Asset alone needs no FreeType.
///
/// The Adapter reads only the bytes it is given. It never opens a file, creates no thread, keeps no
/// global state and reads no environment variable (in particular not FreeType's
/// `FREETYPE_PROPERTIES`). Besides opening, it looks up glyphs (`glyphIndex`), reads glyph
/// metrics (`metrics`), rasterizes coverage bitmaps (`rasterize`) and reads glyph outlines as the
/// Asset `asset::GlyphOutline` (`outline`). Distance fields are not part of this header.
///
/// FreeType is NOT sandboxed and has no time bound. This Adapter is a baseline decoder, not a
/// hardened one: fonts from untrusted sources should be processed in a separate, restricted
/// process. See the architecture page (asset_freetype.md).
namespace terreate::adapter::asset_freetype {

/// The failures of this Adapter. Values start at 1; new values are appended, never reordered.
/// A size failure of the input is the shared `asset::DecodeError::input_too_large`, a failure
/// of the resulting description is the Asset `asset::FontError`; both are returned unchanged.
enum class FreetypeError : std::uint8_t {
  /// The bytes are not a valid font: too short, truncated or corrupt for their container.
  malformed_font = 1,
  /// The container is not one this Adapter opens (WOFF, WOFF2 and unrecognized signatures; the
  /// message names it).
  unsupported_container,
  /// The face is not a scalable outline face (for example a bitmap-only font).
  unsupported_font_kind,
  /// A glyph cannot be rasterized or read as an outline because it is not an outline glyph (for
  /// example a glyph that only exists as a bitmap or in a color format). Not produced by `open`.
  unsupported_glyph,
  /// `FontSource::face_index` is not a face of the container, or selects a named instance
  /// (a nonzero upper 16 bits).
  invalid_face_index,
  /// `FontSource::container` names a container that the bytes contradict.
  container_mismatch,
  /// An option is not allowed (the `FontOpenOptions::id` is 0).
  invalid_option,
  /// The backend's memory budget (`FreetypeLimits::max_memory_bytes`) or an allocation failed.
  out_of_memory,
  /// A count or size is above a limit the Adapter checks: while opening (the number of faces of a
  /// collection, the number of coverage ranges) or while rasterizing or reading an outline (the
  /// points or contours of a glyph outline, `RasterLimits::max_em_pixels`); the message names it.
  limit_exceeded,
  /// FreeType reported an error that has no more specific name; the FreeType error code is in the
  /// message (the raw code is never part of the API).
  backend_failure,
  /// The FreeType library loaded at run time is not the release of the headers the Adapter was
  /// built with.
  backend_version_mismatch,
  /// A FontRasterizer that was moved from was used (checked by `FontRasterizer::check`).
  invalid_rasterizer,
};

/// The category of FreetypeError codes (name "terreate.adapter.asset_freetype").
[[nodiscard]] auto freetype_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a FreetypeError.
[[nodiscard]] auto make_error_code(FreetypeError error) noexcept -> std::error_code;

/// The bounds this Adapter puts on the backend itself (the bounds of the font description are
/// `asset::FontLimits`, those of the input `asset::DecodeLimits`). Like them, a value-initialized
/// FreetypeLimits holds the conservative numbers below and `defaultFreetypeLimits()` returns them.
/// Fields are appended when later work needs them.
struct FreetypeLimits {
  /// The most memory FreeType may hold at once for one FontRasterizer, counted by the allocator
  /// the Adapter gives it (the copy of the input is not part of it): 64 MiB. Exceeding it makes
  /// the allocation fail and the operation report `FreetypeError::out_of_memory`.
  std::uint64_t max_memory_bytes = 64ULL * 1024 * 1024;
  /// The longest family, style or PostScript name kept in the description, in bytes: 256. A
  /// longer name is cut at a UTF-8 character boundary and the cut is recorded in a custom entry.
  std::uint32_t max_name_bytes = 256;
  /// The most points one glyph outline may have when it is rasterized or read by `outline`,
  /// checked right after FreeType loaded the glyph (composites included): 65535, the most a
  /// TrueType `maxp` can state. More makes `rasterize` and `outline` fail with
  /// `FreetypeError::limit_exceeded`.
  std::uint32_t max_outline_points = 65'535;
  /// The most contours one glyph outline may have when it is rasterized or read by `outline`:
  /// 4096. More makes `rasterize` and `outline` fail with `FreetypeError::limit_exceeded`.
  std::uint32_t max_contours = 4'096;
};

/// The conservative default limits (a value-initialized FreetypeLimits).
[[nodiscard]] auto defaultFreetypeLimits() noexcept -> FreetypeLimits;

/// What the first bytes of a font file say about its container.
struct FontContainerInfo {
  /// The container recognized from the signature: `ttf` (0x00010000 or `true`), `otf` (`OTTO`),
  /// `ttc` (`ttcf`), `woff` (`wOFF`), `woff2` (`wOF2`), or `unknown`.
  asset::FontContainer container = asset::FontContainer::unknown;
  /// The faces the container announces: the number in the header of a `ttc`, 1 for the other
  /// recognized containers, 0 for `unknown`.
  std::uint32_t face_count = 0;
};

/// Reads the signature (and, for a collection, the face count) of font bytes. It looks at the
/// first 4 (collection: 12) bytes only and calls no backend function, so it needs no FreeType at
/// run time and it does not validate the font.
///
/// Fails with `FreetypeError::malformed_font` for fewer than 4 bytes, or for a collection with
/// fewer than 12 bytes or a face count of 0. An unrecognized signature is not an error:
/// `container` is `unknown`.
[[nodiscard]] auto inspectFontContainer(asset::ByteView bytes)
    -> terreate::Result<FontContainerInfo>;

/// The options of one open. Plain data with documented defaults, except for the id.
struct FontOpenOptions {
  /// The identity of the opened face in the application's FontSet; required and not 0
  /// (`FreetypeError::invalid_option` otherwise).
  asset::FontId id{};
  /// The limits of the input (`max_input_bytes` is the one used). Inputs of 2 GiB and more are
  /// always refused, whatever the limit says, because FreeType takes a 32-bit-safe length.
  asset::DecodeLimits limits{};
  /// The limits of the description (`max_faces`, `max_glyphs_per_face`, `max_coverage_ranges`).
  asset::FontLimits font_limits{};
  /// The limits of the backend.
  FreetypeLimits ft_limits{};
};

/// How glyph outlines are fitted to the pixel grid when a glyph is rasterized. EXPLICIT: there is
/// no default (`RasterizeOptions` needs it). `FontScale::hinting_hint` is NOT consulted by
/// `rasterize`: this enum is the control.
enum class HintingMode : std::uint8_t {
  /// The outline is scaled and rendered as it is: no hinting of any kind. The result depends only
  /// on the outline, the size and the FreeType release's rasterizer. This is the mode to use
  /// unless you have a reason not to.
  none,
  /// The font's own hinting instructions are run (the TrueType bytecode interpreter of FreeType).
  /// That is a larger attack surface than `none`, because the font's program runs, and it is not
  /// the default. A font without instructions renders the same as `none`. A TrueType font with
  /// `head.flags` bit 3 set makes FreeType round the size to a whole number of pixels per em in
  /// this mode, as the TrueType specification asks (`none` never rounds it). The automatic
  /// hinter is not available: the Adapter removes that module.
  font_native,
};

/// The bounds `rasterize` puts on one call, so a hostile glyph or request cannot ask for unbounded
/// memory. Like the other limit structs a value-initialized RasterLimits holds the numbers below
/// and `defaultRasterLimits()` returns them. (The bounds on the outline itself,
/// `FreetypeLimits::max_outline_points` and `max_contours`, and on FreeType's memory are fixed when
/// the face is opened.)
struct RasterLimits {
  /// The largest accepted `FontScale::em_pixels`, in pixels per em: 1024. Compared after
  /// quantization to 26.6 (the size a `RasterKey` names), so two sizes that share a key are both
  /// accepted or both refused. Must be finite and in (0, 16384]; otherwise `rasterize` fails with
  /// `FreetypeError::invalid_option`. A larger em is `FreetypeError::limit_exceeded`.
  float max_em_pixels = 1024.0F;
  /// The largest width or height of the bitmap in pixels: 2048. Checked from the outline's
  /// bounding box BEFORE the bitmap is rendered. Exceeding it is
  /// `asset::DecodeError::dimension_exceeded`.
  std::uint32_t max_bitmap_dimension = 2'048;
  /// The largest pixel count (width * height) of the bitmap: 4194304 (2048 x 2048, 4 MiB as r8).
  /// Checked like `max_bitmap_dimension`; exceeding it is
  /// `asset::DecodeError::pixel_count_exceeded`.
  std::uint64_t max_bitmap_pixels = 4'194'304;
};

/// The conservative default limits (a value-initialized RasterLimits).
[[nodiscard]] auto defaultRasterLimits() noexcept -> RasterLimits;

/// The request of one `rasterize` call. All three members are required: `scale.em_pixels` has no
/// valid default, the hinting mode is a decision of the caller, and the caller states the limits
/// (`defaultRasterLimits()` for the conservative ones).
struct RasterizeOptions {
  /// The size: `em_pixels` must be finite and above 0 (`asset::validate(FontScale)`). It is
  /// quantized to 26.6 with `asset::quantizeEmPixels` (the `RasterKey` value) and that quantized
  /// size is what is rendered, so sizes with the same key give the same bitmap. `hinting_hint` is
  /// ignored (see `hinting`).
  asset::FontScale scale;
  /// How to fit the outline to the grid.
  HintingMode hinting;
  /// The bounds of this call.
  RasterLimits limits;

  /// All members are required.
  constexpr RasterizeOptions(const asset::FontScale &font_scale, HintingMode hinting_mode,
                             const RasterLimits &raster_limits) noexcept
      : scale(font_scale), hinting(hinting_mode), limits(raster_limits) {}
};

/// The request of one `outline` call. The limits are REQUIRED and have no default: the caller
/// states how large an outline it accepts (`asset::defaultOutlineLimits()` for the conservative
/// numbers).
struct OutlineOptions {
  /// The bounds on the size of the returned outline, applied as `asset::validate(GlyphOutline,
  /// OutlineLimits, FontFace)` applies them (contours, and points counted as OutlineLimits says).
  asset::OutlineLimits limits;

  /// The limits are required.
  explicit constexpr OutlineOptions(const asset::OutlineLimits &outline_limits) noexcept
      : limits(outline_limits) {}
};

/// One open font face: a move-only owner of ONE FreeType library and ONE face, plus a private copy
/// of the font bytes (FreeType reads them for as long as the face lives).
///
/// The library is created with an allocator that counts bytes against
/// `FreetypeLimits::max_memory_bytes`, with the default module set minus the Type 1, CID, PFR,
/// Type 42, Windows FNT, PCF and BDF drivers and the auto-hinter, and never reads the environment.
///
/// Threading: one FontRasterizer is for one thread at a time. Its methods are not safe for
/// concurrent calls, not even const ones, and it has no internal lock. Parallel use means one
/// FontRasterizer per thread (each is independent: FreeType keeps no process-wide state here).
///
/// A FontRasterizer that was moved from owns nothing: `valid()` is false, `check()` fails with
/// `FreetypeError::invalid_rasterizer`, and `face()` returns an empty description (id 0).
class FontRasterizer {
public:
  /// Opens the face `source.face_index` of `source.bytes`.
  ///
  /// The order is fixed and every step that can reject does so before the next allocates: the
  /// options (`invalid_option`), the input size (`asset::DecodeError::input_too_large` against
  /// `options.limits`, and always at 2 GiB), the signature (`malformed_font` for fewer than 4
  /// bytes, `container_mismatch` when `source.container` is not `unknown` and differs from it,
  /// `unsupported_container` for WOFF, WOFF2 and unrecognized signatures), the face index
  /// (`invalid_face_index` for a nonzero upper 16 bits, `limit_exceeded` for a collection of more
  /// than `font_limits.max_faces` faces, `invalid_face_index` for an index not below the face
  /// count), then the backend (library creation, the version check `backend_version_mismatch`, the
  /// face: `malformed_font`, `out_of_memory`, `backend_failure`), the kind (`unsupported_font_kind`
  /// unless scalable) and the description, which is checked with
  /// `asset::validate(FontFace, font_limits)` before it is returned (its `asset::FontError` is
  /// returned unchanged). A truncated, corrupt or hostile input fails with a named error; the
  /// Adapter never reads outside `source.bytes`. FreeType itself is not hardened (see above).
  ///
  /// `source.bytes` is copied; the caller may free it after the call. Bitmap strikes are never
  /// loaded.
  [[nodiscard]] static auto open(const asset::FontSource &source, const FontOpenOptions &options)
      -> terreate::Result<FontRasterizer>;

  FontRasterizer(const FontRasterizer &) = delete;
  FontRasterizer &operator=(const FontRasterizer &) = delete;
  /// Takes over the library, face and bytes; `other` becomes invalid.
  FontRasterizer(FontRasterizer &&other) noexcept;
  /// Releases the current face and library and takes over those of `other`.
  FontRasterizer &operator=(FontRasterizer &&other) noexcept;
  /// Releases the face and the library.
  ~FontRasterizer();

  /// Whether this object owns a face (false after it was moved from).
  [[nodiscard]] auto valid() const noexcept -> bool;
  /// Succeeds when `valid()`; otherwise fails with `FreetypeError::invalid_rasterizer`.
  [[nodiscard]] auto check() const -> terreate::Result<void>;

  /// The description of the face: an owning value read once at open and valid under
  /// `asset::validate(FontFace, FontLimits)`. The same bytes and options give the same value.
  ///
  /// The reference is valid as long as this object is not destroyed or moved from.
  ///
  /// Mapping (font units, y up): `units` is `units_per_EM`; `metrics.ascender`/`descender` are the
  /// face's; `line_gap` is `max(0, height - (ascender - descender))` (a clamp is recorded in the
  /// custom entry `freetype.line_gap_clamped`); `cap_height` and `x_height` come from the OS/2
  /// table when its version is at least 2 and the value is not negative, else they are empty; the
  /// underline values are the face's (a negative thickness is empty); `glyph_count` is the glyph
  /// count; `flags.scalable` is true, `flags.color` is `FT_HAS_COLOR` (with an `unsupported` entry
  /// `color_glyphs`: color glyphs are not rendered), `flags.variable` is `FT_HAS_MULTIPLE_MASTERS`
  /// (with an `unsupported` entry `variable_axes`: the default instance is described, no axis is
  /// ever set) and `flags.vertical` is `FT_HAS_VERTICAL`. `coverage` is the Unicode character map
  /// as merged ranges (none: empty, with an `unsupported` entry `cmap.no_unicode`). Custom entries,
  /// in this order: `freetype.version` (the library's release), `freetype.format`,
  /// `freetype.container` (`ttf`, `otf` or `ttc`), `freetype.face_index`, `freetype.num_faces`,
  /// `freetype.postscript_name` (when the face has one), and `freetype.line_gap_clamped`,
  /// `freetype.family_truncated`, `freetype.style_truncated`, `freetype.postscript_name_truncated`
  /// when they apply.
  [[nodiscard]] auto face() const noexcept -> const asset::FontFace &;

  /// The glyph the face's Unicode character map gives `codepoint`. An unmapped code point gives
  /// `GlyphId{0}` (the `.notdef` glyph); so does any value above U+10FFFF, a surrogate, and every
  /// code point of a face without a Unicode character map (`face().unsupported` then has the entry
  /// `cmap.no_unicode`). A mapped code point is below `face().glyph_count`. Only the Unicode map is
  /// used: no other encoding and no variation selector. Fails with
  /// `FreetypeError::invalid_rasterizer` after the object was moved from.
  ///
  /// Not const: FreeType's face is mutable state, so like every member this is for one thread at a
  /// time.
  [[nodiscard]] auto glyphIndex(char32_t codepoint) -> terreate::Result<asset::GlyphId>;

  /// The metrics of `glyph`, loaded unscaled and unhinted
  /// (`FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP`), so every number is in font
  /// units and the result does not depend on any size. The y axis points DOWN, as `GlyphMetrics`
  /// says: `bearing_y = -horiBearingY`, `bearing_x` is the left edge, `width` and `height` are the
  /// outline's bounding box, `advance_x` is the horizontal advance, `advance_y` is FreeType's
  /// vertical advance when the face has vertical metrics (`face().flags.vertical`) and 0
  /// otherwise. `has_outline` is true when FreeType loaded the glyph as an outline; `is_color` is
  /// always false (color glyphs are not supported); `custom` is empty. A glyph without ink (a
  /// space) has width 0 and height 0. The result passes `asset::validate(GlyphMetrics, FontFace)`.
  ///
  /// Fails with `asset::FontError::glyph_out_of_range` (the glyph is not below the glyph count),
  /// `asset::FontError::size_overflow` (a value does not fit int32),
  /// `FreetypeError::out_of_memory`, `FreetypeError::malformed_font` or
  /// `FreetypeError::backend_failure` (FreeType could not load the glyph) and
  /// `FreetypeError::invalid_rasterizer`.
  [[nodiscard]] auto metrics(asset::GlyphId glyph) -> terreate::Result<asset::GlyphMetrics>;

  /// Rasterizes `glyph` to an 8-bit coverage bitmap at the integer pen origin.
  ///
  /// The result is empty (`std::nullopt`) for a glyph without ink, because a `GlyphBitmap` cannot
  /// be empty (a space). Otherwise the bitmap is `GlyphRasterKind::coverage`, `PixelFormat::r8`,
  /// linear, alpha none, a single 2D layer with one mip level (rows top first, no padding),
  /// `key` is `{face().id, glyph}`, and it passes `asset::validate(GlyphBitmap)`. It covers the
  /// pixels of the outline's bounding box rounded outwards to whole pixels: `bearing_x_px` is the
  /// x of its left edge relative to the pen origin and `bearing_y_px` is the y of its TOP edge,
  /// y DOWN (FreeType's `bitmap_top` negated), exactly the `GlyphBitmap` convention. The origin is
  /// always the integer pixel position: there is no subpixel offset. Coverage 0 to 255 is
  /// FreeType's smooth (anti-aliased) rasterizer in normal mode: no LCD filtering, no gamma, no
  /// stem darkening, no emboldening or slant, no variation instance, no color strike.
  /// `custom` has `freetype.hinting` (`none` or `font_native`), the mode that was run (an invalid
  /// value is `invalid_option`).
  ///
  /// Order of the checks: the object is valid, `options.scale` (`asset::validate(FontScale)`, then
  /// `asset::quantizeEmPixels`), the limits (`FreetypeError::invalid_option` for an unusable
  /// `max_em_pixels`, `FreetypeError::limit_exceeded` above it), the glyph (`glyph_out_of_range`),
  /// then FreeType loads the glyph (the load can fail like `metrics`), a glyph that is not an
  /// outline fails with `FreetypeError::unsupported_glyph`, the outline's points and contours are
  /// checked (`FreetypeError::limit_exceeded`), the size of the bitmap is computed from the
  /// outline's bounding box and checked (`asset::DecodeError::dimension_exceeded` or
  /// `pixel_count_exceeded`, and `FreetypeError::out_of_memory` when the bitmap would not fit
  /// FreeType's remaining memory budget), and only then is the bitmap rendered.
  ///
  /// A call that fails leaves the object usable.
  [[nodiscard]] auto rasterize(asset::GlyphId glyph, const RasterizeOptions &options)
      -> terreate::Result<std::optional<asset::GlyphBitmap>>;

  /// The vector outline of `glyph` as an `asset::GlyphOutline`, in the face's font units, y DOWN,
  /// independent of any size.
  ///
  /// The glyph is loaded unscaled, unhinted and without bitmaps
  /// (`FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP`), so no font program runs and
  /// the numbers are the integers of the font file (composites already resolved by FreeType).
  /// The contours are read with FreeType's own contour rules (`FT_Outline_Decompose`):
  ///  - an on-curve point is the end of a `line` segment, a quadratic (TrueType) off-curve point
  ///    is the control point of a `quadratic` segment, and two cubic off-curve points followed by
  ///    an on-curve point are a `cubic` segment (CFF; see the architecture page: the cubic path
  ///    is not exercised by a test);
  ///  - between two consecutive quadratic off-curve points the implied on-curve point is their
  ///    midpoint; a coordinate sum that is odd is truncated toward zero (FreeType's integer
  ///    division) in the font file's y-up numbers, before y is negated;
  ///  - a contour that starts with an off-curve point starts at its last point when that is
  ///    on-curve, otherwise at the midpoint of its first and last point (same rounding);
  ///  - `y` is negated for every point (the contract is y down); the order of contours, points
  ///    and segments is kept, so the direction of every contour is reversed (TrueType: outer
  ///    S > 0, holes S < 0 in the contract's coordinates; see the `GlyphOutline` documentation and
  ///    the architecture page);
  ///  - every contour is `closed`; the closing line FreeType reports is NOT stored (the implicit
  ///    closing line of the contract replaces it), unless it would leave the contour without a
  ///    segment (a one-point contour keeps one zero-length `line`);
  ///  - unused points are {0, 0}; `fill_rule` is `non_zero` (FreeType's TrueType and CFF drivers
  ///    never ask for even-odd); `custom` is empty.
  /// A glyph without ink (a space) gives an outline without contours.
  ///
  /// The result passes `asset::validate(GlyphOutline, options.limits, face())` and is consistent
  /// with `metrics`: a glyph whose `GlyphMetrics::has_outline` is false fails with
  /// `unsupported_glyph`, and one whose is true succeeds unless a limit or an error below applies.
  ///
  /// Order of the checks: the object is valid (`FreetypeError::invalid_rasterizer`), the glyph
  /// (`asset::FontError::glyph_out_of_range`), FreeType loads the glyph (the load can fail like
  /// `metrics`: `out_of_memory`, `malformed_font`, `backend_failure`), a glyph that is not an
  /// outline fails with `FreetypeError::unsupported_glyph`, the FreeType outline's points and
  /// contours are checked against `FreetypeLimits` (`FreetypeError::limit_exceeded`), the contours
  /// against `options.limits` (`asset::FontError::outline_limit_exceeded`), the outline is
  /// converted (a coordinate that does not fit int32 is `asset::FontError::size_overflow`,
  /// FreeType refusing a malformed outline is `FreetypeError::malformed_font`), and finally
  /// `asset::validate` is applied (the points against `options.limits`
  /// `outline_limit_exceeded`; a coordinate beyond `asset::outline_coordinate_limit` is
  /// `asset::FontError::invalid_outline`). When both limit sets are exceeded, the
  /// `FreetypeLimits` error is reported because it is checked first.
  ///
  /// A call that fails leaves the object usable. Not const, for one thread at a time like every
  /// member.
  [[nodiscard]] auto outline(asset::GlyphId glyph, const OutlineOptions &options)
      -> terreate::Result<asset::GlyphOutline>;

private:
  struct Impl;
  explicit FontRasterizer(std::unique_ptr<Impl> impl) noexcept;
  std::unique_ptr<Impl> impl_;
};

} // namespace terreate::adapter::asset_freetype

namespace std {
/// Lets FreetypeError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::adapter::asset_freetype::FreetypeError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_FREETYPE_RASTERIZER_HPP
