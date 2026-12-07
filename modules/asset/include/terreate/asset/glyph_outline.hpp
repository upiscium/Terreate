#ifndef TERREATE_ASSET_GLYPH_OUTLINE_HPP
#define TERREATE_ASSET_GLYPH_OUTLINE_HPP

#include <cstdint>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

// CPU-only glyph outline contract (#527, Asset part). Errors are the FontError values of
// font.hpp (category "terreate.asset.font"). No Vulkan, Graphics or third-party include.

namespace terreate::asset {

/// How a generator decides which side of a closed contour is inside.
enum class OutlineFillRule : std::uint8_t {
  /// A point is inside when the contours wind around it a nonzero number of times (TrueType,
  /// CFF/PostScript). Direction matters: a hole runs against its outer contour.
  non_zero,
  /// A point is inside when a ray from it crosses the contours an odd number of times. The
  /// planned FreeType adapter does not produce it; the enumerator exists so
  /// a source that needs it can say so.
  even_odd,
};

/// The kind of one outline segment: how many points it has and what curve it draws.
enum class OutlineSegmentKind : std::uint8_t {
  /// A straight line from the current point to `end`.
  line,
  /// A quadratic Bezier (TrueType "conic") from the current point, with control point `c1`,
  /// to `end`.
  quadratic,
  /// A cubic Bezier (CFF/PostScript) from the current point, with control points `c1` and
  /// `c2`, to `end`.
  cubic,
};

/// A point of an outline: integer font units (the FontUnits of the face), y DOWN.
struct OutlinePoint {
  /// The x coordinate, to the right of the pen origin.
  std::int32_t x = 0;
  /// The y coordinate, DOWN from the baseline (a point above the baseline is negative).
  std::int32_t y = 0;

  /// Points are equal when both coordinates are equal.
  [[nodiscard]] friend constexpr bool operator==(const OutlinePoint &,
                                                 const OutlinePoint &) noexcept = default;
};

/// One segment of a contour. The segment starts at the previous segment's `end` (the first
/// segment starts at the contour's `start`).
///
/// A fixed-size record keeps a contour a single `std::vector` without a second index array. Only
/// the points the `kind` uses are meaningful: `line` uses `end`; `quadratic` uses `c1` and `end`;
/// `cubic` uses `c1`, `c2` and `end`. The unused points MUST be {0, 0}: the representation of a
/// curve is then unique, so `==` compares outlines by meaning and validate() reports a nonzero
/// unused point instead of ignoring it.
struct OutlineSegment {
  /// The kind; selects which points are used.
  OutlineSegmentKind kind = OutlineSegmentKind::line;
  /// The first control point (quadratic, cubic); {0, 0} for a line.
  OutlinePoint c1{};
  /// The second control point (cubic); {0, 0} for a line and a quadratic.
  OutlinePoint c2{};
  /// The end point; the next segment starts here.
  OutlinePoint end{};

  /// Segments are equal when kind and all three points are equal.
  [[nodiscard]] friend constexpr bool operator==(const OutlineSegment &,
                                                 const OutlineSegment &) noexcept = default;
};

/// One contour: a start point and one or more segments.
///
/// When `closed` is true the contour is closed by an IMPLICIT straight line from the last
/// segment's `end` back to `start`: the closing line is NOT stored as a segment, and it is
/// zero-length (so absent) when the last `end` equals `start`. A source that repeats the start
/// point as the last `end` therefore stays valid. An open contour has no implicit line and
/// encloses nothing; fill rules apply to closed contours only, and what a generator does with an
/// open one is its decision (font files produce closed contours only).
struct OutlineContour {
  /// The first point of the contour.
  OutlinePoint start{};
  /// The segments in order; at least 1 (an empty contour is invalid).
  std::vector<OutlineSegment> segments{};
  /// Whether the contour is closed (see above).
  bool closed = true;

  /// Contours are equal when start, segments and closed flag are equal.
  [[nodiscard]] friend bool operator==(const OutlineContour &, const OutlineContour &) = default;
};

/// The vector outline of one glyph, as plain, owning, copyable data (#527).
///
/// COORDINATES are int32 font units of the glyph's face with y DOWN, the same space as
/// GlyphMetrics: the baseline is y = 0, the pen origin x = 0, and a glyph rising above the
/// baseline has negative y (so the top of the box in GlyphMetrics is `bearing_y = -top` of the
/// font file, and a point's y here is minus its font-file y). A font file (TrueType, CFF,
/// FreeType) stores y UP; a decoder adapter negates y and keeps the order of points and contours.
///
/// DIRECTION. Negating y mirrors the shape, so it reverses the direction of every contour. Use
/// the signed area S = sum over the points (x[i] * y[i+1] - x[i+1] * y[i]) of the raw
/// numbers (closing line included): S is positive for counter-clockwise in a y UP plane and
/// negative for clockwise there; in this y DOWN space the sign is inverted.
///  - TrueType (glyf, fill non_zero): in the font file outer contours are clockwise (S < 0) and
///    holes counter-clockwise (S > 0). In this contract: outer contours S > 0, holes S < 0.
///  - CFF / PostScript (fill non_zero): in the font file outer contours are counter-clockwise
///    (S > 0), holes clockwise. In this contract: outer contours S < 0, holes S > 0 (measured with
///    the FreeType Adapter on an OpenType/CFF fixture, #534).
///  - Drawn on a screen whose y axis points down (the picture is the same as the font file in a
///    y-up plane): a TrueType outer contour reads clockwise, a CFF outer contour counter-clockwise.
///  - S is computed here over the polygon through `start` and every segment's control and end
///  points
///    (closing line included). It is exact for lines; for curves it is a control-polygon estimate
///    whose sign matches the true direction for ordinary glyph contours, but a consumer that needs
///    a guarantee flattens the curves first.
/// validate() does NOT check direction (a source may be any of these, and even_odd does not
/// depend on it). A consumer that needs one direction, such as the MSDF generator (#343), reads
/// `fill_rule` and the signed area and normalizes (reverses contours) itself.
///
/// The outline is a value: it holds no pointer, no backend object and no reference to the font
/// bytes. Const reads (validate, outlineControlBox, copy) are thread-safe; writing needs
/// external synchronization. Members are public so a decoder can assemble it; nothing is
/// guaranteed until validate() succeeds, and nothing is repaired.
struct GlyphOutline {
  /// The glyph in its face; below the face's glyph count.
  GlyphId glyph{};
  /// The contours; may be empty (a glyph with an outline but no ink).
  std::vector<OutlineContour> contours{};
  /// How the contours fill: see OutlineFillRule.
  OutlineFillRule fill_rule = OutlineFillRule::non_zero;
  /// Backend- or format-specific information; keys not empty, unique.
  std::vector<CustomEntry> custom{};

  /// Outlines are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const GlyphOutline &, const GlyphOutline &) = default;
};

/// The largest absolute coordinate validate() accepts: 2^29 font units. A difference of two
/// accepted coordinates (a box width) is at most 2^30 and a sum of two accepted coordinates is
/// within std::int32_t, so integer arithmetic of a consumer on a few coordinates cannot overflow;
/// it is the same bound as fontUnitsToPixels' exact range. Real fonts use a few thousand.
inline constexpr std::int32_t outline_coordinate_limit = 536'870'912;

/// The bounds validation applies to the size of an outline, so a hostile one cannot ask for
/// unbounded work. A SEPARATE struct from FontLimits (font.hpp), like AtlasLimits, so that a
/// merged public type does not change. The members have NO default initializers: a
/// value-initialized OutlineLimits is all zero and accepts only outlines without contours, and
/// defaultOutlineLimits() returns conservative numbers. validate() takes the limits explicitly
/// and never picks them itself.
struct OutlineLimits {
  /// The most contours of one outline.
  std::uint32_t max_contours;
  /// The most points of one outline, counting each contour's `start` and every control and end
  /// point of every segment (a line adds 1, a quadratic 2, a cubic 3).
  std::uint32_t max_points;
};

/// The conservative default limits: 1024 contours and 65536 points (the TrueType per-glyph
/// maxima are 65535 points; real glyphs have tens of contours and at most thousands of points).
[[nodiscard]] auto defaultOutlineLimits() noexcept -> OutlineLimits;

/// Checks the outline of a glyph of `face` (the face should itself be valid), in this order,
/// reporting the first violation (never repairing); the message names the contour and segment
/// index:
///  1. `outline.glyph` below `face.glyph_count` (FontError::glyph_out_of_range);
///  2. `fill_rule` is an enumerator (invalid_outline);
///  3. at most `limits.max_contours` contours (outline_limit_exceeded);
///  4. each contour in order: at least 1 segment (invalid_outline); `start` within
///     +-outline_coordinate_limit; each segment: `kind` an enumerator, the unused points {0, 0},
///     every used point within +-outline_coordinate_limit (invalid_outline), and the running point
///     total (see OutlineLimits) not above `limits.max_points` (outline_limit_exceeded);
///  5. the custom keys (invalid_custom_entry).
/// An outline with no contours is valid (glyphs without ink). The direction of contours and the
/// relation to GlyphMetrics are not checked.
[[nodiscard]] auto validate(const GlyphOutline &outline, const OutlineLimits &limits,
                            const FontFace &face) -> terreate::Result<void>;

/// An integer box in the GlyphMetrics layout: top-left corner (`x`, `y`) with y DOWN, spanning
/// `width` right and `height` down; `width` and `height` are not negative.
struct OutlineBox {
  /// The left edge.
  std::int32_t x = 0;
  /// The top edge (y down).
  std::int32_t y = 0;
  /// The width.
  std::int32_t width = 0;
  /// The height.
  std::int32_t height = 0;

  /// Boxes are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const OutlineBox &,
                                                 const OutlineBox &) noexcept = default;
};

/// The box of all points (start, control and end points) of all contours: the bounding box of
/// the control polygon. It is CONSERVATIVE: a Bezier curve lies inside the convex hull of its
/// control points, so the box contains the whole outline; it equals the exact ink box when
/// there are only lines, and is larger when a control point lies outside the curve's own extent
/// (so the exact box of a rasterizer, such as GlyphMetrics, lies inside it). It uses no
/// floating point and no curve math, and is deterministic.
///
/// The outline is not validated: the caller validates first. Fails with invalid_outline when
/// there is no point (no contour), and with size_overflow when a width or height does not fit
/// std::int32_t (only possible for coordinates outside outline_coordinate_limit).
[[nodiscard]] auto outlineControlBox(const GlyphOutline &outline) -> terreate::Result<OutlineBox>;

} // namespace terreate::asset

#endif
