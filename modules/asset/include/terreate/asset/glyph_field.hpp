#ifndef TERREATE_ASSET_GLYPH_FIELD_HPP
#define TERREATE_ASSET_GLYPH_FIELD_HPP

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <type_traits>

#include <terreate/asset/font.hpp>
#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/glyph_outline.hpp>
#include <terreate/core/result.hpp>

// CPU-only, dependency-free glyph distance-field generation (#343, part 1): the request/result
// contract and the true single-channel distance field (GlyphRasterKind::sdf). No Vulkan, Graphics,
// FreeType, msdfgen or other third-party include. The generator is a stateless free function.

namespace terreate::asset {

/// The failures of glyph field generation. Values start at 1; new values are appended, never
/// reordered. Failures of the MATH of a request are reported here (category
/// "terreate.asset.glyph_field"); FontError is not extended.
enum class FieldError : std::uint8_t {
  /// A request member is not valid: a NaN, a zero or negative number, a null outline, a font id
  /// of 0, a value that is not an enumerator, or a member the caller never set (see FieldRequest).
  invalid_option = 1,
  /// The kind is a distance-field kind this generator does not produce yet (psdf, msdf, mtsdf).
  unsupported_kind,
  /// The outline breaks a documented rule (see generateGlyphField): an unknown kind or fill rule,
  /// an empty or open contour, a nonzero unused point, a coordinate beyond +-2^29, or
  /// ContourDirection::from_largest_contour on an outline whose contours have no area.
  invalid_outline,
  /// Two flattened segments of different contours, or two non-neighbouring segments of one
  /// contour, touch or cross, and the request says OverlapPolicy::reject.
  overlap_detected,
  /// The work of the request (distance evaluations, or segment pair tests for the overlap check)
  /// is above FieldLimits::max_work.
  work_limit_exceeded,
  /// A backend option name is not known to the generator. The generator never ignores one.
  unknown_option,
  /// A count or size is above its FieldLimits value: the bitmap's width, height or pixel count,
  /// or the outline's contours or points.
  limit_exceeded,
  /// The kind, the pixel format and the (linear, no alpha) interpretation are not an allowed
  /// combination of rasterKindAllows().
  format_not_allowed,
  /// A size or position does not fit its type (a bearing outside int32, a count above 2^64).
  size_overflow,
  /// A memory allocation failed.
  out_of_memory,
};

/// The category of FieldError codes (name "terreate.asset.glyph_field").
[[nodiscard]] auto field_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a FieldError.
[[nodiscard]] auto make_error_code(FieldError error) noexcept -> std::error_code;

/// The direction convention of the outer contours of the outline, in the signed area S of
/// glyph_outline.hpp (computed over the flattened contour, y DOWN): TrueType outlines are
/// `outer_area_positive`, CFF outlines `outer_area_negative`. Values start at 1: a
/// value-initialized member (0) is not an enumerator and is rejected, so the caller always decides.
/// The true distance field (`sdf`) does not depend on the direction (its sign comes from the fill
/// rule), so the value is validated and recorded in FieldEffective; the multi-channel kinds
/// (a later part of #343) read it.
enum class ContourDirection : std::uint8_t {
  /// Outer contours have S > 0 (TrueType in this contract).
  outer_area_positive = 1,
  /// Outer contours have S < 0 (CFF in this contract).
  outer_area_negative,
  /// The direction of the contour of largest absolute area (ties: the lowest index) is the outer
  /// direction; FieldEffective::contour_direction reports which one that was.
  from_largest_contour,
};

/// What to do when contours of the outline overlap (touch or cross, including a contour that
/// crosses itself). Values start at 1; 0 is not an enumerator and is rejected.
enum class OverlapPolicy : std::uint8_t {
  /// Fail with FieldError::overlap_detected.
  reject = 1,
  /// Generate the field and report the overlap in FieldEffective. The true distance field is
  /// correct under overlap (the sign comes from the winding number or the even-odd parity); a
  /// multi-channel field (a later part of #343) may show artifacts.
  accept_artifacts,
};

/// The bounds a request is checked against BEFORE anything is allocated, so a hostile outline or
/// size cannot ask for unbounded memory or time. The numeric members have NO default initializers:
/// a value-initialized FieldLimits is all zero and every request fails (a limit of 0
/// is reported as invalid_option, "limits not set"); defaultFieldLimits() returns conservative
/// numbers. No function picks limits itself.
struct FieldLimits {
  /// The largest bitmap width or height in pixels, padding included.
  std::uint32_t max_bitmap_dimension;
  /// The largest number of pixels of the bitmap (width * height), padding included.
  std::uint64_t max_bitmap_pixels;
  /// The largest amount of work in units of one point-segment distance evaluation: the number of
  /// pixels times the number of flattened segments. The same number also bounds the number of
  /// segment pair tests of the overlap check.
  std::uint64_t max_work;
  /// The largest number of flattened segments of one curve (quadratic or cubic). A curve that
  /// would need more is flattened with this many and the looser error bound is reported in
  /// FieldEffective::flatten_error_bound_px.
  std::uint32_t max_segments_per_curve;
  /// The bounds on the size of the outline (contours, and points counted as OutlineLimits says).
  OutlineLimits outline;
};

/// The conservative default limits: bitmaps up to 2048 x 2048 and 4194304 pixels, 2^30 units of
/// work, 256 segments per curve, and defaultOutlineLimits() for the outline.
[[nodiscard]] auto defaultFieldLimits() noexcept -> FieldLimits;

/// A backend-specific option, the escape hatch for what the contract does not model (like
/// ShaderBackendOption of the shader compiler). Names and values are the backend's own
/// vocabulary. The built-in generator (backend "terreate.asset.reference") defines NO option, so
/// every name is refused with FieldError::unknown_option: an option is never silently ignored. A
/// future adapter (for example msdfgen) may accept names of its own.
struct FieldBackendOption {
  /// The option name.
  std::string_view name{};
  /// The option value.
  std::string_view value{};
};

/// One request to generate the distance field of one glyph. EVERY member is explicit: there is no
/// plausible default for any of them. A value-initialized or partially set request is rejected
/// where it can be told (a null pointer, 0, NaN, a font id of 0, an enumerator value 0, zero
/// limits); `is_signed` and `pad_px` have no invalid state, so a forgotten one is NOT detected:
/// set all members, with designated initializers.
///
/// The request borrows `outline` and the memory of `backend_options`; both must stay valid for the
/// call. Nothing is retained after it returns.
struct FieldRequest {
  /// The outline to turn into a field; borrowed; not null.
  const GlyphOutline *outline = nullptr;
  /// The design grid of the face the outline belongs to: `units_per_em` is what scales font
  /// units to pixels; at least 1. (Nothing else of the FontFace is needed; the glyph's box is
  /// taken from the outline, not from GlyphMetrics.)
  FontUnits units{};
  /// The glyph the bitmap will name; `key.font` not 0 and `key.glyph` equal to `outline->glyph`.
  GlyphKey key{};
  /// What the pixels mean. Only `sdf` is generated by this part; psdf, msdf and mtsdf fail with
  /// FieldError::unsupported_kind, the other kinds with invalid_option.
  GlyphRasterKind kind = GlyphRasterKind::coverage;
  /// The size in pixels per em; finite, above 0. It is quantized with quantizeEmPixels() and the
  /// effective size is `em_q6 / 64` (reported in FieldEffective), so two sizes less than 1/64 px
  /// apart give identical fields.
  float em_pixels = std::numeric_limits<float>::quiet_NaN();
  /// The distance range in bitmap pixels (DistanceFieldInfo::range_px); finite, above 0.
  float range_px = std::numeric_limits<float>::quiet_NaN();
  /// The border in pixels around the glyph's box that holds field values outside the glyph
  /// (DistanceFieldInfo::pad_px). The bitmap includes it on all four sides.
  std::uint32_t pad_px = 0;
  /// The stored value at the outline (DistanceFieldInfo::edge_value): finite, 0..1.
  float edge_value = std::numeric_limits<float>::quiet_NaN();
  /// Whether the field stores the side (inside above `edge_value`) or only the distance.
  bool is_signed = false;
  /// The pixel format of the bitmap; must satisfy rasterKindAllows(kind, format, linear, none):
  /// `r8` or `r32f` for sdf.
  PixelFormat format = PixelFormat::rgba8;
  /// The largest distance in OUTPUT pixels between a curve and the polyline that replaces it;
  /// finite, above 0. The generator uses a segment count from a conservative bound, so the
  /// polyline is never farther than this (unless FieldLimits::max_segments_per_curve caps it,
  /// which FieldEffective reports); the field differs from the true field by at most this
  /// distance.
  float flatten_tolerance_px = std::numeric_limits<float>::quiet_NaN();
  /// The direction convention of the outline; see ContourDirection.
  ContourDirection contour_direction = ContourDirection{};
  /// What to do on overlapping contours; see OverlapPolicy.
  OverlapPolicy overlap_policy = OverlapPolicy{};
  /// The bounds; see FieldLimits. No default.
  FieldLimits limits{};
  /// Backend-specific options; borrowed; the built-in generator accepts none (an entry is
  /// FieldError::unknown_option).
  std::span<const FieldBackendOption> backend_options{};
};

/// What the generator actually did, so the result can be inspected and reproduced.
struct FieldEffective {
  /// The generator's name: "terreate.asset.reference" for the built-in one. A static string.
  std::string_view backend{};
  /// The generator's version; 1 for the first release of "terreate.asset.reference". It changes
  /// when the output bytes of a request may change.
  std::uint32_t backend_version = 0;
  /// The quantized size: `quantizeEmPixels(em_pixels)`.
  std::uint32_t em_q6 = 0;
  /// The effective size in pixels per em: `em_q6 / 64` (the value of `df.em_pixels`).
  float em_pixels = 0.0F;
  /// The requested flatten tolerance in output pixels, as given.
  float flatten_tolerance_px = 0.0F;
  /// The guaranteed largest distance between any curve and its polyline, in output pixels: at most
  /// `flatten_tolerance_px` unless `curves_capped` is above 0, and 0 for an outline of lines only.
  double flatten_error_bound_px = 0.0;
  /// The number of curves that needed more segments than FieldLimits::max_segments_per_curve.
  std::uint32_t curves_capped = 0;
  /// The convention actually used: the requested one, or for from_largest_contour the direction
  /// found. Absent only for from_largest_contour when no contour was examined (no ink).
  std::optional<ContourDirection> contour_direction{};
  /// Whether any two flattened segments of different contours, or two non-neighbouring segments
  /// of one contour, touch or cross (an overlap). Only meaningful when a bitmap was generated.
  bool overlap_detected = false;
  /// The number of flattened segments (line, quadratic and cubic segments after flattening, and
  /// the implicit closing lines).
  std::uint64_t segments_flattened = 0;
  /// The distance evaluations done: pixels times segments (the quantity FieldLimits::max_work
  /// bounds).
  std::uint64_t work = 0;
};

/// The result of generateGlyphField.
struct FieldResult {
  /// The field, or std::nullopt for a glyph without ink (an outline without contours, or a
  /// control box of zero width or height), like FontRasterizer::rasterize: an ImageData cannot be
  /// empty. It is a valid GlyphBitmap (validate succeeds): one layer, one mip level, linear, no
  /// alpha, `df` filled from the request.
  std::optional<GlyphBitmap> bitmap{};
  /// What was done.
  FieldEffective effective{};
};

/// Generates the distance field of one glyph on the CPU. Stateless, thread-safe (no hidden state,
/// no global); the same request gives the same bytes on every platform (see below).
///
/// CHECKS, in this order, each before anything is allocated: the request members (invalid_option,
/// unsupported_kind, format_not_allowed, unknown_option), the outline (invalid_outline,
/// limit_exceeded), the extent against FieldLimits (limit_exceeded, size_overflow), then the
/// work (work_limit_exceeded), then the overlap policy (overlap_detected).
///
/// GEOMETRY. A font unit becomes `x * em / units_per_em` pixels (`em` = `em_q6 / 64`; one
/// multiplication and one division in binary64). Lines stay; each quadratic and cubic segment is
/// replaced by `n` chords, with n from the second differences of its control polygon (D = P0 - 2 P1
/// + P2 for a quadratic: n = ceil(sqrt(|D| / (4 tol))); M = max(|P0 - 2 P1 + P2|, |P1 - 2 P2 + P3|)
/// for a cubic: n = ceil(sqrt(3 M / (4 tol))); at least 1, at most max_segments_per_curve), and the
/// chord points are the Bernstein polynomial at t = i / n. The chord error of uniform parameters
/// is at most h^2 / 8 times the maximum second derivative, which gives these n. Closed contours
/// get their implicit closing line. An open contour is invalid_outline.
///
/// The BITMAP covers the control box of the outline in pixels (the exact box for lines) grown
/// by `pad_px` on every side and rounded outward to whole pixels: its left edge is
/// `floor(min x) - pad_px` and its top `floor(min y) - pad_px` (y down, like the outline),
/// `bearing_x_px` and `bearing_y_px` are exactly these two numbers, and the right and bottom
/// edges are `ceil(max) + pad_px`. This is the placement of a coverage bitmap of the FreeType
/// adapter (`bearing_x_px = bitmap_left`, `bearing_y_px = -bitmap_top`) plus the padding, up to the
/// 1/64 px rounding FreeType applies to the outline before rounding outward (a coordinate within
/// 1/128 px above an integer may differ by one pixel).
/// The pixel (column c, row r) is sampled at its centre (left + c + 0.5, top + r + 0.5).
///
/// DISTANCE. d is the smallest distance from the sample point to any flattened segment, ties
/// broken by (contour index, segment index) (the first wins), computed in binary64 with + - * /
/// and sqrt only. SIGN. The point is inside by the outline's fill rule on the flattened closed
/// polygon: non_zero (winding number not 0) or even_odd (odd crossing count); independent of
/// the direction of contours. The signed distance `s` is `+d` inside and `-d` outside.
///
/// VALUE, the reading of DistanceFieldInfo: `v = clamp(edge_value + s / (2 * range_px), 0, 1)`,
/// with `s` replaced by `d` for an unsigned field. r8 stores `floor(v * 255 + 0.5)`; r32f stores
/// `v` converted from binary64 to float with one rounding. With edge_value 0.5 the value
/// saturates at `s = +-range_px`.
///
/// OVERLAP. Every pair of segments of different contours (and every non-neighbouring pair of
/// one contour) is tested for touching or crossing with a deterministic orientation predicate,
/// pairs are bounded by max_work. See OverlapPolicy.
///
/// DETERMINISM. Only binary64 + - * / sqrt floor ceil are used (no libm transcendental
/// function), in a fixed order; Asset is compiled with -ffp-contract=off.
///
/// WORK. pixels * segments and the number of segment pairs are at most FieldLimits::max_work.
[[nodiscard]] auto generateGlyphField(const FieldRequest &request) -> terreate::Result<FieldResult>;

} // namespace terreate::asset

namespace std {
/// Lets FieldError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::FieldError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_GLYPH_FIELD_HPP
