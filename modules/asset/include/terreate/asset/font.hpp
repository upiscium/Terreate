#ifndef TERREATE_ASSET_FONT_HPP
#define TERREATE_ASSET_FONT_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The identity of one font face inside an application (#342).
///
/// A FontId is assigned by the application; there is no global
/// counter and no registry, so the same id may mean different faces in different sets. 0 is
/// never a valid id, so a default-constructed FontId means "no font".
struct FontId {
  /// The numeric id; 0 is invalid.
  std::uint32_t value = 0;

  /// Whether the id is not 0.
  [[nodiscard]] constexpr auto valid() const noexcept -> bool { return value != 0; }

  /// Ids are equal when their values are equal.
  [[nodiscard]] friend constexpr bool operator==(const FontId &, const FontId &) noexcept = default;
  /// Ids are ordered by value.
  [[nodiscard]] friend constexpr auto operator<=>(const FontId &,
                                                  const FontId &) noexcept = default;
};

/// The identity of one glyph inside one font face: the glyph index of the font file.
///
/// By convention 0 is the face's `.notdef` glyph; unlike FontId it is a valid glyph id.
/// A shaper (#301) reports glyphs as GlyphId values, which is all a renderer needs to look
/// a glyph up (see GlyphKey).
struct GlyphId {
  /// The glyph index inside the face (0 is `.notdef` by convention).
  std::uint32_t value = 0;

  /// Ids are equal when their values are equal.
  [[nodiscard]] friend constexpr bool operator==(const GlyphId &,
                                                 const GlyphId &) noexcept = default;
  /// Ids are ordered by value.
  [[nodiscard]] friend constexpr auto operator<=>(const GlyphId &,
                                                  const GlyphId &) noexcept = default;
};

/// The key of one glyph across faces: the face and the glyph inside it. It is what shaping
/// results (#301), glyph bitmaps and atlas entries use to name a glyph. It carries no size or
/// style: those belong to the request that rasterizes it.
struct GlyphKey {
  /// The face the glyph belongs to.
  FontId font{};
  /// The glyph inside the face.
  GlyphId glyph{};

  /// Keys are equal when font and glyph are equal.
  [[nodiscard]] friend constexpr bool operator==(const GlyphKey &,
                                                 const GlyphKey &) noexcept = default;
  /// Keys are ordered by font, then glyph.
  [[nodiscard]] friend constexpr auto operator<=>(const GlyphKey &,
                                                  const GlyphKey &) noexcept = default;
};

/// The failures of the font contracts. Values start at 1; new values are appended, never
/// reordered.
enum class FontError : std::uint8_t {
  /// A FontId is 0, repeated in a FontSet, or (for a selector) not in the set.
  invalid_font_id = 1,
  /// `FontUnits::units_per_em` is 0.
  zero_units_per_em,
  /// A FontMetrics value breaks a documented rule.
  invalid_font_metrics,
  /// A FontCoverage is not a sorted, non-overlapping list of valid ranges.
  invalid_coverage,
  /// A fallback chain has an invalid, unknown or repeated entry.
  invalid_fallback_chain,
  /// A glyph id is not below the face's glyph count.
  glyph_out_of_range,
  /// A GlyphMetrics value breaks a documented rule.
  invalid_glyph_metrics,
  /// A FontScale is not a finite positive pixel size per em.
  invalid_scale,
  /// A CustomEntry has an empty or repeated key, or an UnsupportedFeature has an empty kind.
  invalid_custom_entry,
  /// A computed value does not fit its type.
  size_overflow,
  /// A face's glyph count is 0 (a face has at least `.notdef`).
  invalid_glyph_count,
  /// A count is above its FontLimits value (or its AtlasLimits value, glyph_atlas.hpp).
  limit_exceeded,
  /// A FallbackSelector was used without a bound callable.
  selector_not_bound,
  /// No font of the set covers the requested code point.
  no_font_covers_codepoint,
  /// A GlyphRasterKind is not an enumerator, the pixel format, interpretation or alpha mode is
  /// not allowed for the kind, or an entry's kind differs from its atlas's (glyph_atlas.hpp).
  invalid_raster_kind,
  /// A distance-field kind has no DistanceFieldInfo.
  missing_distance_field_info,
  /// A DistanceFieldInfo breaks a documented rule, or is present for a kind without a field.
  invalid_distance_field_info,
  /// A GlyphBitmap's image is invalid (the underlying ImageData error is in the message) or is
  /// not a single 2D layer.
  invalid_bitmap,
  /// An atlas rectangle is empty, reaches past its page, or its content is not inside it.
  atlas_rect_out_of_bounds,
  /// Two entries of the same page reserve overlapping areas.
  atlas_rect_overlap,
  /// A page extent, a page image or a pack policy's page numbers are invalid.
  invalid_atlas_page,
  /// Two atlas entries have the same RasterKey.
  duplicate_atlas_entry,
  /// A pack policy asks for rotation (`allow_rotate`), which no contract supports yet.
  rotation_not_supported,
  /// A GlyphOutline breaks a documented rule (glyph_outline.hpp): an empty contour, an unknown
  /// kind or fill rule, a nonzero unused point, or a coordinate beyond the safe range.
  invalid_outline,
  /// An outline has more contours or points than its OutlineLimits allow (glyph_outline.hpp).
  outline_limit_exceeded,
};

/// The category of FontError codes (name "terreate.asset.font").
[[nodiscard]] auto font_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a FontError.
[[nodiscard]] auto make_error_code(FontError error) noexcept -> std::error_code;

/// The resolution of a font's design grid: how many font units make one em.
///
/// Every integer in FontMetrics and GlyphMetrics is in these units. Typical values are 1000
/// (CFF/OpenType) and 1024 or 2048 (TrueType).
struct FontUnits {
  /// Font units per em; at least 1 in a valid face.
  std::uint16_t units_per_em = 0;

  /// Units are equal when their values are equal.
  [[nodiscard]] friend constexpr bool operator==(const FontUnits &,
                                                 const FontUnits &) noexcept = default;
};

/// The vertical metrics of a face, in font units, in the font-file convention: y points UP
/// from the baseline, so the ascender is normally positive and the descender normally
/// negative. (GlyphMetrics uses y DOWN; see there.)
struct FontMetrics {
  /// The distance from the baseline to the top of the line; at least `descender`.
  std::int32_t ascender = 0;
  /// The (normally non-positive) distance from the baseline to the bottom of the line. A
  /// positive value is accepted: only `descender <= ascender` and `ascender - descender <=
  /// INT32_MAX` (so a line height cannot overflow) are required.
  std::int32_t descender = 0;
  /// The extra space between two lines; not negative.
  std::int32_t line_gap = 0;
  /// The height of capital letters, when the font says; not negative.
  std::optional<std::int32_t> cap_height{};
  /// The height of lowercase letters without ascenders, when the font says; not negative.
  std::optional<std::int32_t> x_height{};
  /// The position of the underline relative to the baseline (normally negative), when the
  /// font says. Any value.
  std::optional<std::int32_t> underline_position{};
  /// The thickness of the underline, when the font says; not negative.
  std::optional<std::int32_t> underline_thickness{};

  /// Metrics are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const FontMetrics &, const FontMetrics &) noexcept = default;
};

/// The pixel size a font is used at.
///
/// This is a request value, not a property of a face. Converting font units to pixels is done
/// by fontUnitsToPixels and fontUnitsToPixelsRounded; the conversion is the same for every
/// backend, so layout does not depend on the rasterizer.
struct FontScale {
  /// Pixels per em; finite and greater than 0 in a valid scale.
  float em_pixels = 0.0F;
  /// Whether the application would like the rasterizer to hint outlines to the pixel grid. A
  /// hint for backends only: the unit conversions ignore it, and a backend that cannot hint
  /// ignores it too.
  bool hinting_hint = false;

  /// Scales are equal when both members are equal.
  [[nodiscard]] friend constexpr bool operator==(const FontScale &,
                                                 const FontScale &) noexcept = default;
};

/// The container format of font bytes.
enum class FontContainer : std::uint8_t {
  /// Not known; a parser sniffs the bytes.
  unknown,
  /// TrueType (`glyf` outlines).
  ttf,
  /// OpenType with CFF or CFF2 outlines.
  otf,
  /// A TrueType/OpenType collection holding several faces.
  ttc,
  /// WOFF 1.
  woff,
  /// WOFF 2.
  woff2,
  /// A BDF bitmap font.
  bdf,
  /// A format the application names in its own terms (see FontSource::identity).
  custom,
};

/// The input of a font parser (#527): bytes plus the identity they came from.
///
/// This is a BORROWED view: `bytes` is not owned and the caller keeps the memory alive for the
/// duration of the parse call, exactly as for every decoder (see ByteView). Nothing derived from
/// a FontSource (FontFace, GlyphMetrics) keeps a pointer into `bytes`.
struct FontSource {
  /// Provenance of the bytes; metadata only.
  SourceIdentity identity{};
  /// The borrowed font bytes.
  ByteView bytes{};
  /// Which face of a collection to read (0 for a single-face file).
  std::uint32_t face_index = 0;
  /// The container format, or FontContainer::unknown to let the parser decide.
  FontContainer container = FontContainer::unknown;
};

/// Properties of a face that change what can be done with it.
struct FontFlags {
  /// The glyphs are outlines that can be rendered at any size (false for bitmap fonts).
  bool scalable = false;
  /// Some glyphs carry their own colors (COLR, sbix, CBDT, SVG ...).
  bool color = false;
  /// The face has variation axes.
  bool variable = false;
  /// The face has vertical-writing metrics.
  bool vertical = false;

  /// Flags are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const FontFlags &,
                                                 const FontFlags &) noexcept = default;
};

/// An inclusive range of Unicode scalar values.
struct CodepointRange {
  /// The first code point of the range.
  char32_t first = 0;
  /// The last code point of the range (inclusive); at most U+10FFFF, not below `first`.
  char32_t last = 0;

  /// Ranges are equal when both ends are equal.
  [[nodiscard]] friend constexpr bool operator==(const CodepointRange &,
                                                 const CodepointRange &) noexcept = default;
};

/// The code points a face can show, as ranges sorted by `first` that do not overlap
/// (adjacent ranges, `next.first == previous.last + 1`, are allowed and need not be merged).
///
/// The invariant is checked by validate(); covers() relies on it and, for an invalid list,
/// returns an unspecified answer (it reads only in-bounds elements and never fails).
struct FontCoverage {
  /// The ranges.
  std::vector<CodepointRange> ranges{};

  /// Whether `codepoint` is inside one of the ranges. O(log n).
  [[nodiscard]] auto covers(char32_t codepoint) const noexcept -> bool;

  /// Coverages are equal when their ranges are equal.
  [[nodiscard]] friend bool operator==(const FontCoverage &,
                                       const FontCoverage &) noexcept = default;
};

/// The explicit bounds validation applies to counts, so a hostile face description cannot ask
/// for unbounded work. Like DecodeLimits, a value-initialized FontLimits holds the conservative
/// numbers below and defaultFontLimits() returns them; validate() takes the limits explicitly
/// and never picks them itself.
struct FontLimits {
  /// The most faces one FontSet may hold: 256.
  std::uint32_t max_faces = 256;
  /// The largest glyph count of one face: 65536 (OpenType glyph ids are 16 bits).
  std::uint32_t max_glyphs_per_face = 65'536;
  /// The most ranges one FontCoverage may hold: 65536.
  std::uint32_t max_coverage_ranges = 65'536;
};

/// The conservative default limits (a value-initialized FontLimits).
[[nodiscard]] auto defaultFontLimits() noexcept -> FontLimits;

/// One font face as plain, owning, copyable data: what a parser (#527) learned about a face
/// and nothing that needs the font bytes or a live backend object.
///
/// Members are public so a parser can assemble it freely; nothing is guaranteed until
/// validate() succeeds, and nothing is repaired. Backend-specific facts go into `custom`
/// (never into a type-erased pointer), what the parser could not represent into `unsupported`.
struct FontFace {
  /// The identity of the face in its FontSet; not 0.
  FontId id{};
  /// The family name (for example "Noto Sans"); may be empty.
  std::string family{};
  /// The style name (for example "Bold Italic"); may be empty.
  std::string style{};
  /// The design grid.
  FontUnits units{};
  /// The vertical metrics, in font units.
  FontMetrics metrics{};
  /// The number of glyphs, including `.notdef` (glyph ids are `0..glyph_count-1`); at least 1.
  std::uint32_t glyph_count = 0;
  /// Properties of the face.
  FontFlags flags{};
  /// The code points the face has glyphs for.
  FontCoverage coverage{};
  /// Backend- or format-specific information the parser chose to keep; keys not empty, unique.
  std::vector<CustomEntry> custom{};
  /// Source features the parser could not represent; `kind` not empty.
  std::vector<UnsupportedFeature> unsupported{};
};

/// The metrics of one glyph, in font units (FontUnits of the face).
///
/// Unlike FontMetrics this uses a top-left origin with y pointing DOWN, the way a raster is
/// addressed: the bounding box is the rectangle whose top-left corner is at (`bearing_x`,
/// `bearing_y`) relative to the pen origin on the baseline and which spans `width` to the right
/// and `height` downwards. A glyph that rises above the baseline therefore has a negative
/// `bearing_y`. In terms of a font file's y-up bearings, `bearing_y = -top`.
struct GlyphMetrics {
  /// The glyph; below the face's glyph count.
  GlyphId glyph{};
  /// The pen advance along x, after drawing the glyph (any sign for vertical or reverse text).
  std::int32_t advance_x = 0;
  /// The pen advance along y (normally 0; y down).
  std::int32_t advance_y = 0;
  /// The x of the bounding box's left edge relative to the pen origin.
  std::int32_t bearing_x = 0;
  /// The y of the bounding box's top edge relative to the pen origin (y down).
  std::int32_t bearing_y = 0;
  /// The bounding box width; not negative. 0 for glyphs without ink (a space).
  std::int32_t width = 0;
  /// The bounding box height; not negative.
  std::int32_t height = 0;
  /// Whether an outline is available for the glyph.
  bool has_outline = false;
  /// Whether the glyph carries its own colors; needs FontFlags::color on the face.
  bool is_color = false;
  /// Backend- or format-specific information; keys not empty, unique.
  std::vector<CustomEntry> custom{};
};

/// A set of faces and the order in which they serve as fallbacks.
///
/// It is an owning, copyable value: the faces are stored by value and refer to nothing
/// outside the set. Const reads (`find`, `covers`, validate, selectFallbackByCoverage) are
/// thread-safe; writing needs external synchronization. The set stores no GlyphMetrics: glyph
/// metrics are per (face, size, rasterizer) data produced by a parser or rasterizer and are
/// checked against their face with validate(const GlyphMetrics &, const FontFace &).
struct FontSet {
  /// The faces; ids not 0 and unique.
  std::vector<FontFace> faces{};
  /// The faces to try, in order, when the requested one lacks a code point. A flat list: each
  /// entry is a valid id of a face of the set and appears once.
  std::vector<FontId> fallback_chain{};

  /// The face with id `id`, or nullptr. The pointer is valid until the set is changed. O(n).
  [[nodiscard]] auto find(FontId id) const noexcept -> const FontFace *;
};

/// Checks a FontCoverage against the limits: at most `limits.max_coverage_ranges` ranges
/// (FontError::limit_exceeded), each `first <= last <= 0x10FFFF` and each starting above the
/// end of the previous one (FontError::invalid_coverage). Reports the first violation.
[[nodiscard]] auto validate(const FontCoverage &coverage, const FontLimits &limits)
    -> terreate::Result<void>;

/// Checks a FontFace, in this order, reporting the first violation (never repairing):
/// id not 0 (invalid_font_id), `units_per_em >= 1` (zero_units_per_em), FontMetrics rules
/// (invalid_font_metrics), `1 <= glyph_count <= limits.max_glyphs_per_face` (invalid_glyph_count,
/// limit_exceeded), coverage (see validate(const FontCoverage &, const FontLimits &)), custom
/// keys and unsupported kinds (invalid_custom_entry). The message names the field.
[[nodiscard]] auto validate(const FontFace &face, const FontLimits &limits)
    -> terreate::Result<void>;

/// Checks a FontSet: at most `limits.max_faces` faces (limit_exceeded), every face valid, face
/// ids unique (invalid_font_id), and the fallback chain: every entry is not 0, names a face of
/// the set and appears once (invalid_fallback_chain). The chain is a flat list, so a cycle or a
/// self-reference can only show up as a repeated entry and is reported as such.
[[nodiscard]] auto validate(const FontSet &set, const FontLimits &limits) -> terreate::Result<void>;

/// Checks the metrics of a glyph of `face` (the face should itself be valid): `glyph` below
/// `face.glyph_count` (glyph_out_of_range), `width` and `height` not negative, `is_color` only
/// when `face.flags.color` (invalid_glyph_metrics), the box's right edge `bearing_x + width`
/// and bottom edge `bearing_y + height` within std::int32_t (size_overflow), and the custom keys
/// (invalid_custom_entry).
[[nodiscard]] auto validate(const GlyphMetrics &metrics, const FontFace &face)
    -> terreate::Result<void>;

/// Checks a FontScale: `em_pixels` finite and greater than 0 (FontError::invalid_scale).
[[nodiscard]] auto validate(const FontScale &scale) -> terreate::Result<void>;

/// Converts a length in font units to pixels: `units * em_pixels / units_per_em`, evaluated in
/// IEEE binary64 (one multiplication, one division, no libm call, no fused multiply-add) and
/// rounded once to float. For `|units| <= 2^29` the multiplication is exact in binary64, so
/// there is exactly one rounding in the division; beyond that the product is rounded too (still
/// deterministic, but not correctly rounded).
/// `scale.hinting_hint` is ignored.
///
/// Fails with zero_units_per_em, invalid_scale, or size_overflow (the result is not finite
/// as a float).
[[nodiscard]] auto fontUnitsToPixels(std::int32_t units, FontUnits font_units,
                                     const FontScale &scale) -> terreate::Result<float>;

/// Converts a length in font units to whole pixels: the binary64 quotient of
/// fontUnitsToPixels, rounded half up (toward positive infinity: 0.5 becomes 1, -0.5 becomes 0,
/// -1.5 becomes -1) to std::int32_t. Fails like fontUnitsToPixels, and with size_overflow
/// when the rounded value does not fit std::int32_t.
[[nodiscard]] auto fontUnitsToPixelsRounded(std::int32_t units, FontUnits font_units,
                                            const FontScale &scale)
    -> terreate::Result<std::int32_t>;

/// An application-provided fallback policy, as a non-owning view of a callable
/// `Result<FontId>(char32_t codepoint, FontId requested, const FontSet &set)`.
///
/// The library has no default policy except the reference function selectFallbackByCoverage.
/// Like ResourceResolverView, a selector never owns the callable: the caller keeps it alive for
/// as long as the selector is used, and the selector is cheap to copy. The callable's result
/// is returned as produced (it is not checked against the set); the callable must be
/// thread-safe when the selector is shared across threads. `bind` takes a non-const lvalue (a
/// temporary or a const object is refused at compile time). An exception thrown by the callable
/// propagates out of select() unchanged.
class FallbackSelector {
private:
  using Callback = terreate::Result<FontId> (*)(char32_t, FontId, const FontSet &, void *);

  constexpr FallbackSelector(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(char32_t codepoint, FontId requested, const FontSet &set, void *state)
      -> terreate::Result<FontId> {
    return std::invoke(*static_cast<Target *>(state), codepoint, requested, set);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound selector: selecting through it fails with FontError::selector_not_bound.
  constexpr FallbackSelector() noexcept = default;

  /// Binds a borrowed callable object without allocating or taking ownership.
  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_invocable_r_v<terreate::Result<FontId>, Target &, char32_t, FontId,
                                   const FontSet &>
  [[nodiscard]] static constexpr FallbackSelector bind(Target &target) noexcept {
    return FallbackSelector{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  /// Whether a callable is bound.
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// Calls the bound callable (FontError::selector_not_bound when unbound).
  [[nodiscard]] auto select(char32_t codepoint, FontId requested, const FontSet &set) const
      -> terreate::Result<FontId>;
};

/// The reference fallback policy: the face to use for `codepoint` when `requested` was asked.
///
/// Order: `requested` itself if it is in the set (FontError::invalid_font_id when it is not)
/// and covers the code point, then each entry of `set.fallback_chain` in order, whichever
/// covers it first. If no face does it fails with FontError::no_font_covers_codepoint: what to
/// draw instead (`.notdef` of the requested face, a replacement character) is the application's
/// decision. The set is not validated; an unknown chain entry is skipped.
[[nodiscard]] auto selectFallbackByCoverage(char32_t codepoint, FontId requested,
                                            const FontSet &set) -> terreate::Result<FontId>;

} // namespace terreate::asset

namespace std {
/// Lets FontError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::FontError> : true_type {};

/// Hash of a FontId.
template <> struct hash<terreate::asset::FontId> {
  /// The hash of the id's value.
  [[nodiscard]] auto operator()(const terreate::asset::FontId &id) const noexcept -> size_t {
    return hash<uint32_t>{}(id.value);
  }
};

/// Hash of a GlyphId.
template <> struct hash<terreate::asset::GlyphId> {
  /// The hash of the id's value.
  [[nodiscard]] auto operator()(const terreate::asset::GlyphId &id) const noexcept -> size_t {
    return hash<uint32_t>{}(id.value);
  }
};

/// Hash of a GlyphKey: the 64-bit value `font << 32 | glyph` through std::hash.
template <> struct hash<terreate::asset::GlyphKey> {
  /// The hash of the key.
  [[nodiscard]] auto operator()(const terreate::asset::GlyphKey &key) const noexcept -> size_t {
    const auto combined =
        (static_cast<uint64_t>(key.font.value) << 32U) | static_cast<uint64_t>(key.glyph.value);
    return hash<uint64_t>{}(combined);
  }
};
} // namespace std

#endif // TERREATE_ASSET_FONT_HPP
