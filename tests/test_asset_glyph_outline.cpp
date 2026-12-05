// #527 (Asset part): the CPU-side glyph outline contract. This test links Terreate::Asset alone;
// it needs no Vulkan, no Graphics, no Platform, no display and no font file: every outline is
// built by hand and every expected number was computed by hand from the rules documented in
// glyph_outline.hpp and docs/architecture/asset.md "Glyph outline contract".
#include <terreate/asset/glyph_outline.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.glyph_outline";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, FontError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T>
bool failsWith(const terreate::Result<T> &result, FontError error, const std::string &field,
               const std::string &what) {
  const bool ok =
      hasError(result, error) && result.error().detail().find(field) != std::string::npos;
  return check(ok, what + " (field '" + field + "', detail '" +
                       (result ? std::string("<success>") : result.error().detail()) + "')");
}

FontFace makeFace() {
  FontFace face;
  face.id = {7};
  face.units = {1000};
  face.glyph_count = 4;
  return face;
}

OutlineSegment line(OutlinePoint end) {
  return OutlineSegment{OutlineSegmentKind::line, {}, {}, end};
}

// Twice the signed area of the polygon through start and every end point, closing line included:
// the S of glyph_outline.hpp on the raw numbers.
std::int64_t signedArea2(const OutlineContour &contour) {
  std::int64_t sum = 0;
  OutlinePoint from = contour.start;
  const auto step = [&sum, &from](OutlinePoint to) {
    sum += std::int64_t{from.x} * to.y - std::int64_t{to.x} * from.y;
    from = to;
  };
  for (const OutlineSegment &segment : contour.segments)
    step(segment.end);
  step(contour.start);
  return sum;
}

// A square of side 100 sitting on the baseline, in this contract's y-down space, with the
// direction of a TrueType outer contour: up, right, down (clockwise in a y-up font file).
OutlineContour square() {
  OutlineContour contour;
  contour.start = {0, 0};
  contour.segments = {line({0, -100}), line({100, -100}), line({100, 0})};
  return contour;
}

// An inner square (a hole) with the direction of a TrueType hole (counter-clockwise in a
// y-up font file).
OutlineContour hole() {
  OutlineContour contour;
  contour.start = {25, -25};
  contour.segments = {line({75, -25}), line({75, -75}), line({25, -75})};
  return contour;
}

GlyphOutline squareOutline() {
  GlyphOutline outline;
  outline.glyph = {1};
  outline.contours = {square()};
  return outline;
}

// --- errors -----------------------------------------------------------------------------------

void errorValues() {
  check(static_cast<int>(FontError::rotation_not_supported) == 23,
        "the earlier values are unchanged");
  check(static_cast<int>(FontError::invalid_outline) == 24 &&
            static_cast<int>(FontError::outline_limit_exceeded) == 25,
        "the new values are appended in order");
  for (int value = 24; value <= 25; ++value) {
    const std::error_code code = make_error_code(static_cast<FontError>(value));
    check(std::string(code.category().name()) == "terreate.asset.font" && !code.message().empty() &&
              code.message() != "unknown font error",
          "category and message of font error " + std::to_string(value));
  }
}

// --- representation ---------------------------------------------------------------------------

void representation() {
  static_assert(std::is_copy_constructible_v<GlyphOutline> &&
                std::is_copy_assignable_v<GlyphOutline>);
  static_assert(std::is_aggregate_v<OutlineLimits>);
  const OutlineSegment defaults{};
  check(defaults.kind == OutlineSegmentKind::line && defaults.c1 == OutlinePoint{} &&
            defaults.c2 == OutlinePoint{} && defaults.end == OutlinePoint{},
        "a default segment is a line with all points {0, 0}");
  const OutlineContour contour_default{};
  check(contour_default.closed && contour_default.segments.empty(),
        "a default contour is closed and empty");
  const GlyphOutline outline_default{};
  check(outline_default.fill_rule == OutlineFillRule::non_zero &&
            outline_default.contours.empty() && outline_default.glyph.value == 0,
        "a default outline is empty, non-zero fill, glyph 0");

  GlyphOutline original = squareOutline();
  original.contours.push_back(hole());
  original.custom.push_back({"source", std::string("test")});
  GlyphOutline copy = original;
  check(copy == original, "a copy is equal");
  copy.contours[1].segments[2].end.x += 1;
  check(!(copy == original), "the copy is independent of the original");
  check(original.contours[1].segments[2].end.x == 25,
        "the original is unchanged by the copy's edit");
  copy = original;
  copy.fill_rule = OutlineFillRule::even_odd;
  check(!(copy == original), "the fill rule takes part in equality");
  copy = original;
  copy.contours[0].closed = false;
  check(!(copy == original), "the closed flag takes part in equality");
  copy = original;
  copy.contours[0].segments[0].kind = OutlineSegmentKind::quadratic;
  check(!(copy == original), "the kind takes part in equality");
  copy = original;
  copy.glyph = {2};
  check(!(copy == original), "the glyph takes part in equality");
  copy = original;
  copy.custom[0].key = "other";
  check(!(copy == original), "custom takes part in equality");
}

// --- orientation convention -------------------------------------------------------------------

void orientationConvention() {
  // y-up font file square, clockwise (TrueType outer): (0,0) (0,100) (100,100) (100,0). Flipping
  // y keeps the point order and gives the contract's square.
  check(signedArea2(square()) == 20'000,
        "a TrueType-style outer contour has S > 0 in y-down space");
  check(signedArea2(hole()) == -5'000, "a TrueType-style hole has S < 0 in y-down space");
  // A CFF-style outer contour (counter-clockwise in a y-up file) is the reverse order.
  OutlineContour cff;
  cff.start = {0, 0};
  cff.segments = {line({100, 0}), line({100, -100}), line({0, -100})};
  check(signedArea2(cff) == -20'000, "a CFF-style outer contour has S < 0 in y-down space");
}

// --- valid outlines ---------------------------------------------------------------------------

void validOutlines() {
  const FontFace face = makeFace();
  const OutlineLimits limits = defaultOutlineLimits();
  check(validate(squareOutline(), limits, face).has_value(), "a square is valid");

  GlyphOutline triangle;
  triangle.glyph = {0};
  OutlineContour tri;
  tri.start = {0, 0};
  tri.segments = {line({50, -100}), line({100, 0})};
  triangle.contours = {tri};
  check(validate(triangle, limits, face).has_value(), "a triangle (glyph 0, .notdef) is valid");

  GlyphOutline curve;
  curve.glyph = {3};
  OutlineContour round;
  round.start = {0, 0};
  round.segments = {
      OutlineSegment{OutlineSegmentKind::quadratic, {50, -100}, {}, {100, 0}},
      OutlineSegment{OutlineSegmentKind::cubic, {100, 50}, {0, 50}, {0, 0}},
  };
  curve.contours = {round};
  check(validate(curve, limits, face).has_value(),
        "a contour with a quadratic and a cubic is valid");
  check(validate(curve, limits, face).has_value(), "validate is repeatable");

  GlyphOutline ring = squareOutline();
  ring.contours.push_back(hole());
  ring.custom = {{"a", std::string("x")}, {"b", std::vector<std::byte>{std::byte{1}}}};
  check(validate(ring, limits, face).has_value(),
        "a square with a hole and custom entries is valid");

  GlyphOutline repeated = squareOutline();
  repeated.contours[0].segments.push_back(line({0, 0}));
  check(validate(repeated, limits, face).has_value(),
        "a last end equal to start (explicit closing line) is valid");

  GlyphOutline open = squareOutline();
  open.contours[0].closed = false;
  check(validate(open, limits, face).has_value(), "an open contour is valid");

  GlyphOutline even_odd = squareOutline();
  even_odd.fill_rule = OutlineFillRule::even_odd;
  check(validate(even_odd, limits, face).has_value(), "even_odd is valid");

  GlyphOutline none;
  none.glyph = {2};
  check(validate(none, limits, face).has_value(), "an outline without contours is valid");
  check(validate(none, OutlineLimits{0, 0}, face).has_value(),
        "an outline without contours fits zero limits");
}

// --- rules ------------------------------------------------------------------------------------

void ruleViolations() {
  const FontFace face = makeFace();
  const OutlineLimits limits = defaultOutlineLimits();

  GlyphOutline outline = squareOutline();
  outline.glyph = {4};
  failsWith(validate(outline, limits, face), FontError::glyph_out_of_range, "glyph_count",
            "a glyph id equal to glyph_count is refused");
  outline.glyph = {std::numeric_limits<std::uint32_t>::max()};
  check(hasError(validate(outline, limits, face), FontError::glyph_out_of_range),
        "the largest glyph id is refused");

  outline = squareOutline();
  outline.fill_rule = static_cast<OutlineFillRule>(std::uint8_t{9});
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "fill_rule",
            "an unknown fill rule is refused");

  outline = squareOutline();
  outline.contours[0].segments.clear();
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "contours[0].segments",
            "an empty contour is refused");
  outline = squareOutline();
  outline.contours.push_back(OutlineContour{});
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "contours[1].segments",
            "an empty second contour is named by index");

  outline = squareOutline();
  outline.contours[0].segments[1].kind = static_cast<OutlineSegmentKind>(std::uint8_t{5});
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[1].kind",
            "an unknown segment kind is refused");

  outline = squareOutline();
  outline.contours[0].segments[2].c1 = {1, 0};
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[2].c1",
            "a line with a nonzero c1 is refused");
  outline = squareOutline();
  outline.contours[0].segments[0].c2 = {0, 1};
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[0].c2",
            "a line with a nonzero c2 is refused");
  outline = squareOutline();
  outline.contours[0].segments[0] =
      OutlineSegment{OutlineSegmentKind::quadratic, {10, -10}, {5, 5}, {20, 0}};
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[0].c2",
            "a quadratic with a nonzero c2 is refused");
  outline.contours[0].segments[0].c2 = {};
  check(validate(outline, limits, face).has_value(), "the quadratic is valid once c2 is {0, 0}");

  // The safe coordinate range, at and beyond its edge, for every point of every kind.
  check(outline_coordinate_limit == 536'870'912, "the documented coordinate limit is 2^29");
  const std::int32_t edge = outline_coordinate_limit;
  outline = squareOutline();
  outline.contours[0].start = {edge, -edge};
  outline.contours[0].segments[0].end = {-edge, edge};
  check(validate(outline, limits, face).has_value(), "coordinates at +-2^29 are valid");

  outline = squareOutline();
  outline.contours[0].start.x = edge + 1;
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "contours[0].start",
            "a start x above the limit is refused");
  outline = squareOutline();
  outline.contours[0].start.y = -edge - 1;
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "contours[0].start",
            "a start y below the limit is refused");
  outline = squareOutline();
  outline.contours[0].segments[1].end.y = std::numeric_limits<std::int32_t>::min();
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[1].end",
            "INT32_MIN as an end point is refused");
  outline = squareOutline();
  outline.contours[0].segments[2] =
      OutlineSegment{OutlineSegmentKind::quadratic, {edge + 1, 0}, {}, {0, 0}};
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[2].c1/c2",
            "a quadratic c1 beyond the limit is refused");
  outline.contours[0].segments[2] =
      OutlineSegment{OutlineSegmentKind::cubic, {0, 0}, {0, edge + 1}, {0, 0}};
  failsWith(validate(outline, limits, face), FontError::invalid_outline, "segments[2].c1/c2",
            "a cubic c2 beyond the limit is refused");

  outline = squareOutline();
  outline.custom = {{"", std::string("x")}};
  failsWith(validate(outline, limits, face), FontError::invalid_custom_entry, "custom[0].key",
            "an empty custom key is refused");
  outline.custom = {{"k", std::string("x")}, {"k", std::string("y")}};
  failsWith(validate(outline, limits, face), FontError::invalid_custom_entry, "'k'",
            "a repeated custom key is refused");

  // The first violation wins, in the documented order: glyph, then contour rules, then custom.
  outline = squareOutline();
  outline.glyph = {9};
  outline.contours[0].segments.clear();
  check(hasError(validate(outline, limits, face), FontError::glyph_out_of_range),
        "the glyph id is checked before the contours");
  outline.glyph = {1};
  outline.custom = {{"", std::string("x")}};
  check(hasError(validate(outline, limits, face), FontError::invalid_outline),
        "contour rules are checked before custom keys");
}

// --- limits -----------------------------------------------------------------------------------

void limitRules() {
  const FontFace face = makeFace();
  const OutlineLimits defaults = defaultOutlineLimits();
  check(defaults.max_contours == 1'024 && defaults.max_points == 65'536,
        "the default limits are documented");
  const OutlineLimits zero{};
  check(zero.max_contours == 0 && zero.max_points == 0, "value-initialized limits are all zero");
  check(hasError(validate(squareOutline(), zero, face), FontError::outline_limit_exceeded),
        "zero limits refuse any contour");

  GlyphOutline two = squareOutline();
  two.contours.push_back(hole());
  // Points: each contour has 1 start + 3 lines = 4; two contours = 8.
  check(validate(two, OutlineLimits{2, 8}, face).has_value(), "exactly at both limits is valid");
  failsWith(validate(two, OutlineLimits{1, 8}, face), FontError::outline_limit_exceeded,
            "max_contours", "one contour too many");
  failsWith(validate(two, OutlineLimits{2, 7}, face), FontError::outline_limit_exceeded,
            "max_points", "one point too many");
  failsWith(validate(two, OutlineLimits{2, 7}, face), FontError::outline_limit_exceeded,
            "contours[1]", "the contour that crosses the point limit is named");

  // Point counting by kind: a cubic adds 3, a quadratic 2, a line 1, a start 1.
  GlyphOutline mixed;
  mixed.glyph = {1};
  OutlineContour contour;
  contour.segments = {line({10, 0}),
                      OutlineSegment{OutlineSegmentKind::quadratic, {10, 10}, {}, {0, 10}},
                      OutlineSegment{OutlineSegmentKind::cubic, {-5, 5}, {-5, 0}, {0, 0}}};
  mixed.contours = {contour};
  // 1 (start) + 1 + 2 + 3 = 7 points.
  check(validate(mixed, OutlineLimits{1, 7}, face).has_value(), "7 points fit max_points 7");
  failsWith(validate(mixed, OutlineLimits{1, 6}, face), FontError::outline_limit_exceeded,
            "segments[2]", "the cubic that crosses the limit is named");

  // A hostile outline is refused without reading all of it: the contour count is checked first.
  GlyphOutline many = squareOutline();
  many.contours.assign(2'000, square());
  failsWith(validate(many, defaults, face), FontError::outline_limit_exceeded, "max_contours",
            "2000 contours are above the default limit");
  many.contours.assign(1'024, square());
  check(validate(many, defaults, face).has_value(),
        "1024 four-point contours are within the defaults");
  many.contours.assign(1'024, square());
  many.contours[0].segments.assign(70'000, line({1, 1}));
  failsWith(validate(many, defaults, face), FontError::outline_limit_exceeded, "max_points",
            "70000 segments are above the default point limit");
}

// --- control box ------------------------------------------------------------------------------

void controlBox() {
  const auto box = outlineControlBox(squareOutline());
  check(box.has_value() && *box == OutlineBox{0, -100, 100, 100},
        "the square's box is x 0, y -100, 100 x 100 (exact for lines)");

  GlyphOutline curve;
  curve.glyph = {1};
  OutlineContour round;
  round.start = {0, 0};
  round.segments = {OutlineSegment{OutlineSegmentKind::quadratic, {50, -100}, {}, {100, 0}}};
  curve.contours = {round};
  const auto curve_box = outlineControlBox(curve);
  // The curve peaks at y = -50 (t = 1/2) but the control point is at y = -100: conservative.
  check(curve_box.has_value() && *curve_box == OutlineBox{0, -100, 100, 100},
        "the box is the control polygon's box, larger than the exact -50 peak");

  curve.contours[0].segments[0] =
      OutlineSegment{OutlineSegmentKind::cubic, {-20, 30}, {120, -40}, {100, 0}};
  const auto cubic_box = outlineControlBox(curve);
  check(cubic_box.has_value() && *cubic_box == OutlineBox{-20, -40, 140, 70},
        "both cubic control points take part");

  // Points a kind does not use do not take part in the box.
  GlyphOutline stray = squareOutline();
  stray.contours[0].segments[0].c1 = {9'999, 9'999};
  const auto stray_box = outlineControlBox(stray);
  check(stray_box.has_value() && *stray_box == OutlineBox{0, -100, 100, 100},
        "an unused point is ignored by the box");

  const auto none = outlineControlBox(GlyphOutline{});
  check(hasError(none, FontError::invalid_outline), "an outline without a point has no box");

  GlyphOutline wide = squareOutline();
  wide.contours[0].start = {std::numeric_limits<std::int32_t>::min(), 0};
  wide.contours[0].segments[0].end = {std::numeric_limits<std::int32_t>::max(), 0};
  check(hasError(outlineControlBox(wide), FontError::size_overflow),
        "a width beyond 32 bits is size_overflow");

  GlyphOutline far = squareOutline();
  far.contours[0].start = {outline_coordinate_limit, outline_coordinate_limit};
  far.contours[0].segments[0].end = {-outline_coordinate_limit, -outline_coordinate_limit};
  const auto far_box = outlineControlBox(far);
  check(far_box.has_value() && far_box->width >= 0 && far_box->height >= 0 &&
            far_box->width == 1'073'741'824,
        "a box of valid coordinates is at most 2^30 wide and fits 32 bits");
}

} // namespace

int main() {
  errorValues();
  representation();
  orientationConvention();
  validOutlines();
  ruleViolations();
  limitRules();
  controlBox();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph-outline=PASS\n", test_name);
  return EXIT_SUCCESS;
}
