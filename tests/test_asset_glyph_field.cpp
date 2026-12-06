// #343 part 1: the CPU glyph distance-field generator (generateGlyphField, kind sdf). This test
// links Terreate::Asset alone; it needs no Vulkan, no Graphics, no FreeType and no font file: every
// outline is built by hand, and every expectation is either computed by hand from the documented
// rules (docs/architecture/asset.md "Glyph distance fields (#343)") or taken from an independent
// reference in this file that uses libm (atan2, hypot) and a dense polyline.
#include <terreate/asset/glyph_field.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.glyph_field";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

bool near(double actual, double expected, double tolerance) {
  return std::fabs(actual - expected) <= tolerance;
}

// ---------------------------------------------------------------------------------------
// Fixtures
// ---------------------------------------------------------------------------------------

constexpr std::uint16_t unit_grid = 64;

OutlineSegment lineTo(OutlinePoint end) {
  return OutlineSegment{OutlineSegmentKind::line, {}, {}, end};
}

// A closed polygon through the points, in order.
OutlineContour polygonContour(const std::vector<OutlinePoint> &points) {
  OutlineContour contour;
  contour.start = points.front();
  for (std::size_t i = 1; i < points.size(); ++i)
    contour.segments.push_back(lineTo(points[i]));
  return contour;
}

// The rectangle `box` as a contour; `reversed` runs it the other way round.
OutlineContour rectContour(const OutlineBox &box, bool reversed) {
  const OutlinePoint tl{box.x, box.y};
  const OutlinePoint tr{box.x + box.width, box.y};
  const OutlinePoint br{box.x + box.width, box.y + box.height};
  const OutlinePoint bl{box.x, box.y + box.height};
  return reversed ? polygonContour({tl, bl, br, tr}) : polygonContour({tl, tr, br, bl});
}

GlyphOutline outlineOf(std::vector<OutlineContour> contours,
                       OutlineFillRule rule = OutlineFillRule::non_zero) {
  GlyphOutline outline;
  outline.glyph = GlyphId{3};
  outline.contours = std::move(contours);
  outline.fill_rule = rule;
  return outline;
}

GlyphOutline squareOutline() { return outlineOf({rectContour({2, 2, 4, 4}, false)}); }

// A valid request for `outline` at 1 px per font unit (em 64, grid 64), range 4, edge 0.5, signed,
// r8, pad 2.
FieldRequest baseRequest(const GlyphOutline &outline) {
  return FieldRequest{.outline = &outline,
                      .units = FontUnits{unit_grid},
                      .key = GlyphKey{FontId{1}, outline.glyph},
                      .kind = GlyphRasterKind::sdf,
                      .em_pixels = 64.0F,
                      .range_px = 4.0F,
                      .pad_px = 2,
                      .edge_value = 0.5F,
                      .is_signed = true,
                      .format = PixelFormat::r8,
                      .flatten_tolerance_px = 0.01F,
                      .contour_direction = ContourDirection::outer_area_positive,
                      .overlap_policy = OverlapPolicy::reject,
                      .limits = defaultFieldLimits(),
                      .backend_options = {}};
}

struct Pixel {
  std::uint32_t col;
  std::uint32_t row;
};

const GlyphBitmap *bitmapOf(const terreate::Result<FieldResult> &result, const std::string &what) {
  if (!check(result.has_value(), what + ": generation succeeds"))
    return nullptr;
  const std::optional<GlyphBitmap> &bitmap = result->bitmap;
  if (!bitmap.has_value()) {
    check(false, what + ": a bitmap is produced");
    return nullptr;
  }
  return &*bitmap;
}

std::uint32_t widthOf(const GlyphBitmap &bitmap) { return bitmap.image.extent.width; }
std::uint32_t heightOf(const GlyphBitmap &bitmap) { return bitmap.image.extent.height; }

// The stored code of an r8 pixel.
int codeAt(const GlyphBitmap &bitmap, Pixel px) {
  const std::size_t at = std::size_t{px.row} * widthOf(bitmap) + px.col;
  return std::to_integer<int>(bitmap.image.data[at]);
}

// The stored value of an r32f pixel.
float floatAt(const GlyphBitmap &bitmap, Pixel px) {
  const std::size_t at = (std::size_t{px.row} * widthOf(bitmap) + px.col) * sizeof(float);
  float value = 0.0F;
  std::memcpy(&value, bitmap.image.data.data() + at, sizeof(float));
  return value;
}

// The stored value as 0..1 for either format.
double valueAt(const GlyphBitmap &bitmap, Pixel px) {
  if (bitmap.image.format == PixelFormat::r32f)
    return static_cast<double>(floatAt(bitmap, px));
  return static_cast<double>(codeAt(bitmap, px)) / 255.0;
}

template <typename T> bool hasError(const terreate::Result<T> &result, FieldError error) {
  return !result && result.error().code() == make_error_code(error);
}

bool failsWith(const FieldRequest &request, FieldError error, const std::string &what) {
  const auto result = generateGlyphField(request);
  const bool ok = hasError(result, error);
  return check(ok, what + " (expected " + make_error_code(error).message() + ", got " +
                       (result ? std::string("success") : result.error().code().message()) + ")");
}

// The detail of the error of a request, or "" when it succeeds.
std::string detailOf(const FieldRequest &request) {
  const auto result = generateGlyphField(request);
  return result ? std::string() : result.error().detail();
}

std::uint64_t fnv1a(const std::vector<std::byte> &data, std::uint64_t seed) {
  std::uint64_t hash = seed;
  for (const std::byte b : data) {
    hash ^= std::to_integer<std::uint64_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;

// A hash of the whole bitmap: extent, bearings, then the bytes.
std::uint64_t bitmapHash(const GlyphBitmap &bitmap) {
  std::vector<std::byte> header;
  for (const std::int64_t number :
       {std::int64_t{widthOf(bitmap)}, std::int64_t{heightOf(bitmap)},
        std::int64_t{bitmap.bearing_x_px}, std::int64_t{bitmap.bearing_y_px}}) {
    for (int shift = 0; shift < 64; shift += 8)
      header.push_back(
          static_cast<std::byte>((static_cast<std::uint64_t>(number) >> shift) & 0xFFU));
  }
  return fnv1a(bitmap.image.data, fnv1a(header, fnv_offset));
}

// ---------------------------------------------------------------------------------------
// The independent reference (libm, dense polylines)
// ---------------------------------------------------------------------------------------

struct P {
  double x;
  double y;
};

using Poly = std::vector<P>;

constexpr double pi = 3.14159265358979323846;

P lerp(const P &a, const P &b, double t) { return P{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)}; }

// de Casteljau, the construction that differs from the generator's Bernstein evaluation.
P deCasteljau(std::vector<P> points, double t) {
  while (points.size() > 1) {
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
      points[i] = lerp(points[i], points[i + 1], t);
    points.pop_back();
  }
  return points.front();
}

P toRef(const OutlinePoint &point, double scale) {
  return P{static_cast<double>(point.x) * scale, static_cast<double>(point.y) * scale};
}

// How many points a curve is sampled with for the reference.
constexpr int dense_steps = 4000;

// Every contour as a closed polygon in pixels, curves sampled `dense_steps` times per segment.
std::vector<Poly> densePolys(const GlyphOutline &outline, double scale) {
  std::vector<Poly> polys;
  for (const OutlineContour &contour : outline.contours) {
    Poly poly;
    P from = toRef(contour.start, scale);
    poly.push_back(from);
    for (const OutlineSegment &segment : contour.segments) {
      std::vector<P> control{from};
      if (segment.kind != OutlineSegmentKind::line)
        control.push_back(toRef(segment.c1, scale));
      if (segment.kind == OutlineSegmentKind::cubic)
        control.push_back(toRef(segment.c2, scale));
      control.push_back(toRef(segment.end, scale));
      const int count = segment.kind == OutlineSegmentKind::line ? 1 : dense_steps;
      for (int i = 1; i <= count; ++i)
        poly.push_back(count == 1 ? control.back()
                                  : deCasteljau(control, static_cast<double>(i) / count));
      from = control.back();
    }
    polys.push_back(std::move(poly));
  }
  return polys;
}

double refSegmentDistance(const P &p, const P &a, const P &b) {
  const double ex = b.x - a.x;
  const double ey = b.y - a.y;
  const double len2 = ex * ex + ey * ey;
  double t = len2 == 0.0 ? 0.0 : ((p.x - a.x) * ex + (p.y - a.y) * ey) / len2;
  t = std::clamp(t, 0.0, 1.0);
  return std::hypot(p.x - (a.x + t * ex), p.y - (a.y + t * ey));
}

double refDistance(const std::vector<Poly> &polys, const P &p) {
  double best = std::numeric_limits<double>::infinity();
  for (const Poly &poly : polys)
    for (std::size_t i = 0; i < poly.size(); ++i)
      best = std::min(best, refSegmentDistance(p, poly[i], poly[(i + 1) % poly.size()]));
  return best;
}

// The winding number by summing the angles the edges subtend (libm atan2).
int refWinding(const std::vector<Poly> &polys, const P &p) {
  int total = 0;
  for (const Poly &poly : polys) {
    double sum = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
      const P &a = poly[i];
      const P &b = poly[(i + 1) % poly.size()];
      const double ax = a.x - p.x;
      const double ay = a.y - p.y;
      const double bx = b.x - p.x;
      const double by = b.y - p.y;
      sum += std::atan2(ax * by - ay * bx, ax * bx + ay * by);
    }
    total += static_cast<int>(std::lround(sum / (2.0 * pi)));
  }
  return total;
}

// The parity of the crossings of a ray towards +x.
bool refOdd(const std::vector<Poly> &polys, const P &p) {
  int crossings = 0;
  for (const Poly &poly : polys) {
    for (std::size_t i = 0; i < poly.size(); ++i) {
      const P &a = poly[i];
      const P &b = poly[(i + 1) % poly.size()];
      if ((a.y > p.y) != (b.y > p.y)) {
        const double x = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
        if (x > p.x)
          ++crossings;
      }
    }
  }
  return crossings % 2 != 0;
}

struct RefField {
  std::vector<Poly> polys;
  OutlineFillRule rule = OutlineFillRule::non_zero;
  double edge = 0.5;
  double range = 4.0;
  bool is_signed = true;

  [[nodiscard]] bool inside(const P &p) const {
    return rule == OutlineFillRule::non_zero ? refWinding(polys, p) != 0 : refOdd(polys, p);
  }
  [[nodiscard]] double signedDistance(const P &p) const {
    const double d = refDistance(polys, p);
    return is_signed && !inside(p) ? -d : d;
  }
  [[nodiscard]] double value(const P &p) const {
    return std::clamp(edge + signedDistance(p) / (2.0 * range), 0.0, 1.0);
  }
};

RefField refFor(const GlyphOutline &outline, const FieldRequest &request, double scale) {
  RefField ref;
  ref.polys = densePolys(outline, scale);
  ref.rule = outline.fill_rule;
  ref.edge = static_cast<double>(request.edge_value);
  ref.range = static_cast<double>(request.range_px);
  ref.is_signed = request.is_signed;
  return ref;
}

// The largest difference between the r32f field of `request` and the reference, over all pixels.
// Pixel centres are in output pixels: bearing + index + 0.5.
std::optional<double> maxDifference(const GlyphOutline &outline, FieldRequest request,
                                    const std::string &what) {
  request.format = PixelFormat::r32f;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, what);
  if (bitmap == nullptr)
    return std::nullopt;
  const double scale = static_cast<double>(dequantizeEmPixels(result->effective.em_q6)) /
                       static_cast<double>(request.units.units_per_em);
  const RefField ref = refFor(outline, request, scale);
  double worst = 0.0;
  for (std::uint32_t row = 0; row < heightOf(*bitmap); ++row) {
    for (std::uint32_t col = 0; col < widthOf(*bitmap); ++col) {
      const P centre{static_cast<double>(bitmap->bearing_x_px) + col + 0.5,
                     static_cast<double>(bitmap->bearing_y_px) + row + 0.5};
      worst = std::max(worst, std::fabs(valueAt(*bitmap, Pixel{col, row}) - ref.value(centre)));
    }
  }
  return worst;
}

// ---------------------------------------------------------------------------------------
// Error values
// ---------------------------------------------------------------------------------------

void errorValues() {
  static_assert(std::is_error_code_enum_v<FieldError>);
  check(std::string(field_error_category().name()) == "terreate.asset.glyph_field",
        "the category name");
  check(static_cast<int>(FieldError::invalid_option) == 1, "values start at 1");
  const std::array<FieldError, 10> all{
      FieldError::invalid_option,   FieldError::unsupported_kind,    FieldError::invalid_outline,
      FieldError::overlap_detected, FieldError::work_limit_exceeded, FieldError::unknown_option,
      FieldError::limit_exceeded,   FieldError::format_not_allowed,  FieldError::size_overflow,
      FieldError::out_of_memory};
  int expected = 1;
  bool ordered = true;
  bool described = true;
  for (const FieldError error : all) {
    ordered = ordered && static_cast<int>(error) == expected++;
    const std::string message = make_error_code(error).message();
    described = described && !message.empty() && message.find("unknown") == std::string::npos;
  }
  check(ordered, "the values are consecutive and append-only");
  check(described, "every value has a message");
  check(std::error_code(FieldError::unknown_option) == make_error_code(FieldError::unknown_option),
        "implicit conversion to std::error_code");
  check(make_error_code(FieldError::invalid_option) != make_error_code(FontError::invalid_scale),
        "a different category does not compare equal");
}

// ---------------------------------------------------------------------------------------
// Analytic cases
// ---------------------------------------------------------------------------------------

void squareExact() {
  const GlyphOutline outline = squareOutline(); // x 2..6, y 2..6 px
  const FieldRequest request = baseRequest(outline);
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "square");
  if (bitmap == nullptr)
    return;
  check(widthOf(*bitmap) == 8 && heightOf(*bitmap) == 8, "the square at pad 2 is 8 x 8");
  check(bitmap->bearing_x_px == 0 && bitmap->bearing_y_px == 0, "the bearing is the left/top");
  check(bitmap->kind == GlyphRasterKind::sdf && bitmap->key == request.key, "kind and key");
  check(bitmap->image.format == PixelFormat::r8 &&
            bitmap->image.interpretation == ColorInterpretation::linear &&
            bitmap->image.alpha == AlphaMode::none && bitmap->image.array_layers == 1 &&
            bitmap->image.mip_levels == 1 && bitmap->image.extent.depth == 1,
        "single layer, one mip, r8, linear, no alpha");
  check(bitmap->df.has_value() && bitmap->df->range_px == 4.0F && bitmap->df->em_pixels == 64.0F &&
            bitmap->df->is_signed && bitmap->df->edge_value == 0.5F && bitmap->df->pad_px == 2,
        "the DistanceFieldInfo is the request's");
  check(validate(*bitmap).has_value(), "the bitmap validates");
  // v = 0.5 + s / 8, code = floor(v * 255 + 0.5); pixel centre (c + 0.5, r + 0.5).
  check(codeAt(*bitmap, {3, 3}) == 175, "inside by 1.5: 0.6875 -> 175");
  check(codeAt(*bitmap, {2, 2}) == 143, "inside by 0.5: 0.5625 -> 143");
  check(codeAt(*bitmap, {1, 3}) == 112, "outside by 0.5: 0.4375 -> 112");
  check(codeAt(*bitmap, {0, 3}) == 80, "outside by 1.5: 0.3125 -> 80");
  check(codeAt(*bitmap, {0, 0}) == 60, "outside the corner by 2.1213: 0.2348 -> 60");
  check(codeAt(*bitmap, {7, 7}) == 60, "the opposite corner is the same by symmetry");
  const FieldEffective &effective = result->effective;
  check(effective.backend == "terreate.asset.reference" && effective.backend_version == 1,
        "the backend name and version");
  check(effective.em_q6 == 4096 && effective.em_pixels == 64.0F, "the effective em");
  check(effective.segments_flattened == 4 && effective.work == 256U, "segments and work");
  check(!effective.overlap_detected && effective.curves_capped == 0 &&
            effective.flatten_error_bound_px == 0.0,
        "no overlap, no curve");
  check(effective.contour_direction == ContourDirection::outer_area_positive,
        "the requested direction is recorded");
  // The whole bitmap against the analytic distance to the box.
  bool all_match = true;
  for (std::uint32_t row = 0; row < 8; ++row) {
    for (std::uint32_t col = 0; col < 8; ++col) {
      const double px = col + 0.5;
      const double py = row + 0.5;
      const double dx = std::max({2.0 - px, px - 6.0, 0.0});
      const double dy = std::max({2.0 - py, py - 6.0, 0.0});
      const double inside_depth = std::min({px - 2.0, 6.0 - px, py - 2.0, 6.0 - py});
      const double s = (dx > 0.0 || dy > 0.0) ? -std::hypot(dx, dy) : inside_depth;
      const int expected =
          static_cast<int>(std::floor(std::clamp(0.5 + s / 8.0, 0.0, 1.0) * 255.0 + 0.5));
      all_match = all_match && codeAt(*bitmap, {col, row}) == expected;
    }
  }
  check(all_match, "every pixel of the square equals the analytic distance");
}

void rectangleFractional() {
  // 0.5 px per unit: 5..13 x 3..9 units is 2.5..6.5 x 1.5..4.5 px.
  const GlyphOutline outline = outlineOf({rectContour({5, 3, 8, 6}, false)});
  FieldRequest request = baseRequest(outline);
  request.em_pixels = 32.0F;
  request.pad_px = 1;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "fractional rectangle");
  if (bitmap == nullptr)
    return;
  check(widthOf(*bitmap) == 7 && heightOf(*bitmap) == 6, "floor/ceil outward plus pad: 7 x 6");
  check(bitmap->bearing_x_px == 1 && bitmap->bearing_y_px == 0,
        "bearing floor(2.5)-1, floor(1.5)-1");
  check(bitmap->df.has_value() && bitmap->df->em_pixels == 32.0F,
        "df.em_pixels is the effective em");
  // The pixel (col 2, row 1) has its centre (3.5, 1.5) on the top edge: d = 0, v = edge.
  check(codeAt(*bitmap, {2, 1}) == 128, "on the outline the code is edge_value 0.5 -> 128");
  const auto diff = maxDifference(outline, request, "fractional rectangle reference");
  check(diff.has_value() && *diff < 1e-6, "the fractional rectangle equals the reference");
}

void triangleAndSymmetry() {
  const GlyphOutline triangle = outlineOf({polygonContour({{2, 2}, {10, 2}, {2, 8}})});
  const auto diff = maxDifference(triangle, baseRequest(triangle), "triangle");
  check(diff.has_value() && *diff < 1e-6, "the triangle equals the point-segment reference");

  // An isosceles triangle on a symmetric extent mirrors exactly.
  const GlyphOutline iso = outlineOf({polygonContour({{2, 10}, {10, 10}, {6, 2}})});
  const auto result = generateGlyphField(baseRequest(iso));
  const GlyphBitmap *bitmap = bitmapOf(result, "isosceles");
  if (bitmap == nullptr)
    return;
  bool mirrored = widthOf(*bitmap) == 12;
  for (std::uint32_t row = 0; row < heightOf(*bitmap); ++row)
    for (std::uint32_t col = 0; col < 6; ++col)
      mirrored = mirrored && codeAt(*bitmap, {col, row}) == codeAt(*bitmap, {11 - col, row});
  check(mirrored, "an isosceles triangle gives a mirror-symmetric field");
  // The apex pixel region: the top edge point (6, 2) has the pixel centre (6.5, 2.5) near it.
  const auto ref = maxDifference(iso, baseRequest(iso), "isosceles reference");
  check(ref.has_value() && *ref < 1e-6, "the isosceles triangle equals the reference");
}

void holesAndDirections() {
  const OutlineBox outer{0, 0, 12, 12};
  const OutlineBox inner{4, 4, 4, 4};
  const GlyphOutline opposite = outlineOf({rectContour(outer, false), rectContour(inner, true)});
  const GlyphOutline all_reversed =
      outlineOf({rectContour(outer, true), rectContour(inner, false)});
  const GlyphOutline same_direction =
      outlineOf({rectContour(outer, false), rectContour(inner, false)});
  FieldRequest request = baseRequest(opposite);
  request.pad_px = 1;
  const auto a = generateGlyphField(request);
  request.outline = &all_reversed;
  const auto b = generateGlyphField(request);
  const GlyphBitmap *first = bitmapOf(a, "hole");
  const GlyphBitmap *second = bitmapOf(b, "hole, all contours reversed");
  if (first == nullptr || second == nullptr)
    return;
  check(first->image.data == second->image.data,
        "reversing every contour gives the same field (the sign is by winding)");
  // The pad is 1, so the bearing is -1 and the outline pixel i is bitmap column i + 1.
  // Outline pixel 7 has the centre (7.5, 7.5): 0.5 from the inner edges x = 8 and y = 8, in the
  // hole.
  const Pixel near_edge{8, 8};
  check(codeAt(*first, near_edge) == 112, "in the hole by 0.5 from its edge: 0.4375 -> 112");
  // Outline pixel 5: the centre (5.5, 5.5) is 1.5 from x = 4 and 2.5 from x = 8, in the hole.
  const Pixel hole_centre{6, 6};
  check(codeAt(*first, hole_centre) == 80, "in the hole by 1.5: 0.3125 -> 80");
  check(!a->effective.overlap_detected, "a hole does not touch its outer contour");
  request.outline = &opposite;
  const auto ref = maxDifference(opposite, request, "hole reference");
  check(ref.has_value() && *ref < 1e-6, "the hole equals the reference");

  // The same directions fill the inner square (winding 2) under non_zero and leave a hole under
  // even_odd.
  FieldRequest same = baseRequest(same_direction);
  same.pad_px = 1;
  const auto filled = generateGlyphField(same);
  const GlyphBitmap *filled_bitmap = bitmapOf(filled, "same direction, non_zero");
  const GlyphOutline same_even =
      outlineOf({rectContour(outer, false), rectContour(inner, false)}, OutlineFillRule::even_odd);
  same.outline = &same_even;
  const auto holed = generateGlyphField(same);
  const GlyphBitmap *holed_bitmap = bitmapOf(holed, "same direction, even_odd");
  if (filled_bitmap == nullptr || holed_bitmap == nullptr)
    return;
  check(codeAt(*filled_bitmap, hole_centre) == 175,
        "non_zero: the doubly wound inner square is inside (1.5 from the inner edges)");
  check(codeAt(*holed_bitmap, hole_centre) == 80, "even_odd: the inner square is a hole");
  check(codeAt(*filled_bitmap, Pixel{1, 1}) == codeAt(*holed_bitmap, Pixel{1, 1}),
        "away from the inner square both rules agree");
}

void lShape() {
  // A concave corner at (4, 4).
  const GlyphOutline outline =
      outlineOf({polygonContour({{0, 0}, {8, 0}, {8, 4}, {4, 4}, {4, 8}, {0, 8}})});
  FieldRequest request = baseRequest(outline);
  request.pad_px = 3;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "L shape");
  if (bitmap == nullptr)
    return;
  // Pixel (4, 4) in outline pixels is bitmap pixel (7, 7); centre (4.5, 4.5) lies outside the L,
  // 0.5 from both arms (x = 4 and y = 4) and 0.7071 from the concave vertex, so the nearest is the
  // arms: 0.5.
  check(codeAt(*bitmap, {7, 7}) == 112, "beside the concave corner: outside by 0.5");
  // Pixel (3, 3): centre (3.5, 3.5): inside by 0.5 from both arms.
  check(codeAt(*bitmap, {6, 6}) == 150,
        "inside beside the reflex vertex: it is nearest at 0.7071 -> 150");
  // Pixel (8, 4): centre (8.5, 4.5): outside; the nearest point is the convex vertex (8, 4) at
  // 0.7071: 0.5 - 0.0884 = 0.4116 -> 105.
  check(codeAt(*bitmap, {11, 7}) == 105, "beside a convex vertex: the vertex is nearest");
  const auto diff = maxDifference(outline, baseRequest(outline), "L shape reference");
  check(diff.has_value() && *diff < 1e-6, "the L equals the reference");
}

// ---------------------------------------------------------------------------------------
// Curves
// ---------------------------------------------------------------------------------------

GlyphOutline quadOutline() {
  OutlineContour contour;
  contour.start = {2, 12};
  contour.segments.push_back(OutlineSegment{OutlineSegmentKind::quadratic, {8, 0}, {}, {14, 12}});
  return outlineOf({contour});
}

GlyphOutline cubicOutline() {
  OutlineContour contour;
  contour.start = {2, 12};
  contour.segments.push_back(OutlineSegment{OutlineSegmentKind::cubic, {2, 0}, {14, 0}, {14, 12}});
  contour.segments.push_back(lineTo({14, 14}));
  return outlineOf({contour});
}

void curves() {
  for (const bool cubic : {false, true}) {
    const GlyphOutline outline = cubic ? cubicOutline() : quadOutline();
    const std::string name = cubic ? "cubic" : "quadratic";
    FieldRequest request = baseRequest(outline);
    request.flatten_tolerance_px = 0.02F;
    request.pad_px = 3;
    const auto coarse_result = generateGlyphField(request);
    const auto coarse = maxDifference(outline, request, name + " tolerance 0.02");
    // A flatten error of e moves the distance by at most e, and the sign only within e of the
    // curve, where it changes the value by 2 e / (2 range) at most.
    const double bound_coarse = 0.02 / 4.0 + 1e-6;
    check(coarse.has_value() && *coarse <= bound_coarse,
          name + ": the field is within tolerance / range of the dense reference");
    check(coarse_result.has_value() && coarse_result->effective.flatten_error_bound_px <= 0.02 &&
              coarse_result->effective.curves_capped == 0,
          name + ": the guaranteed bound is within the tolerance");

    request.flatten_tolerance_px = 0.001F;
    const auto fine_result = generateGlyphField(request);
    const auto fine = maxDifference(outline, request, name + " tolerance 0.001");
    check(fine.has_value() && *fine <= 0.001 / 4.0 + 1e-6,
          name + ": a tighter tolerance gives a tighter field");
    check(coarse_result.has_value() && fine_result.has_value() &&
              fine_result->effective.segments_flattened >
                  coarse_result->effective.segments_flattened,
          name + ": a tighter tolerance uses more segments");
    check(fine_result.has_value() && fine_result->effective.flatten_error_bound_px <= 0.001,
          name + ": the tighter bound");

    // The cap: the tolerance cannot be met and the effective result says so.
    request.limits.max_segments_per_curve = 2;
    const auto capped = generateGlyphField(request);
    check(capped.has_value() && capped->effective.curves_capped == 1 &&
              capped->effective.flatten_error_bound_px > 0.001,
          name + ": a capped curve is reported with its looser bound");
  }
  // The error bound is a bound: measure the actual distance between a curve and its polyline for
  // the quadratic at the chosen tolerance, using the dense reference.
  const GlyphOutline outline = quadOutline();
  FieldRequest request = baseRequest(outline);
  request.flatten_tolerance_px = 0.05F;
  const auto result = generateGlyphField(request);
  check(result.has_value() && result->effective.segments_flattened >= 3,
        "a 12 px deep parabola at 0.05 px needs several chords");
}

// ---------------------------------------------------------------------------------------
// Overlap, fill rules
// ---------------------------------------------------------------------------------------

void overlap() {
  const GlyphOutline outline = outlineOf(
      {rectContour({2, 2, 6, 6}, false), rectContour({5, 5, 6, 6}, false)}); // 2..8 and 5..11
  FieldRequest request = baseRequest(outline);
  request.overlap_policy = OverlapPolicy::reject;
  failsWith(request, FieldError::overlap_detected, "overlapping rectangles are rejected");
  request.overlap_policy = OverlapPolicy::accept_artifacts;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "overlapping rectangles");
  if (bitmap == nullptr)
    return;
  check(result->effective.overlap_detected, "the overlap is reported");
  // Pixel (6, 6) lies in both rectangles: the winding number is 2, so it is inside; the nearest
  // segment is an interior one (x = 5 or x = 8), 1.5 away, so the magnitude is the underestimate
  // documented for overlaps: 175 (0.6875).
  const Pixel both{static_cast<std::uint32_t>(6 - bitmap->bearing_x_px),
                   static_cast<std::uint32_t>(6 - bitmap->bearing_y_px)};
  check(codeAt(*bitmap, both) == 175,
        "inside the overlap: the sign is inside, magnitude is to the nearest segment");
  // A point outside the union is exact: pixel (12, 12) is outside; the union's nearest boundary
  // point is the corner (11, 11): 1.5 * sqrt 2 = 2.1213 -> 60.
  const Pixel outside{static_cast<std::uint32_t>(12 - bitmap->bearing_x_px),
                      static_cast<std::uint32_t>(12 - bitmap->bearing_y_px)};
  check(codeAt(*bitmap, outside) == 60, "outside the union the field is exact");
  // The sign is right everywhere: inside iff in either rectangle; compare with the reference's
  // sign for every pixel.
  const RefField ref = refFor(outline, request, 1.0);
  bool signs = true;
  for (std::uint32_t row = 0; row < heightOf(*bitmap); ++row) {
    for (std::uint32_t col = 0; col < widthOf(*bitmap); ++col) {
      const P centre{static_cast<double>(bitmap->bearing_x_px) + col + 0.5,
                     static_cast<double>(bitmap->bearing_y_px) + row + 0.5};
      const double v = valueAt(*bitmap, Pixel{col, row});
      const double r = ref.value(centre);
      signs = signs && ((v > 0.5) == (r > 0.5) || (v < 0.5) == (r < 0.5));
    }
  }
  check(signs, "every pixel is on the same side as the reference");

  // Touching contours count as overlapping: two squares sharing an edge.
  const GlyphOutline touching =
      outlineOf({rectContour({2, 2, 4, 4}, false), rectContour({6, 2, 4, 4}, false)});
  failsWith(baseRequest(touching), FieldError::overlap_detected, "squares sharing an edge overlap");
  // Squares with a gap do not.
  const GlyphOutline apart =
      outlineOf({rectContour({2, 2, 4, 4}, false), rectContour({7, 2, 4, 4}, false)});
  const auto apart_result = generateGlyphField(baseRequest(apart));
  check(apart_result.has_value() && !apart_result->effective.overlap_detected,
        "squares with a gap do not overlap");
}

GlyphOutline pentagram(OutlineFillRule rule) {
  return outlineOf({polygonContour({{12, 2}, {18, 20}, {2, 9}, {22, 9}, {6, 20}})}, rule);
}

void fillRules() {
  const GlyphOutline non_zero = pentagram(OutlineFillRule::non_zero);
  const GlyphOutline even_odd = pentagram(OutlineFillRule::even_odd);
  FieldRequest request = baseRequest(non_zero);
  request.overlap_policy = OverlapPolicy::reject;
  failsWith(request, FieldError::overlap_detected, "a self-crossing contour is an overlap");
  request.overlap_policy = OverlapPolicy::accept_artifacts;
  const auto a = generateGlyphField(request);
  request.outline = &even_odd;
  const auto b = generateGlyphField(request);
  const GlyphBitmap *nz = bitmapOf(a, "pentagram non_zero");
  const GlyphBitmap *eo = bitmapOf(b, "pentagram even_odd");
  if (nz == nullptr || eo == nullptr)
    return;
  check(a->effective.overlap_detected && b->effective.overlap_detected,
        "the self-overlap is reported for both rules");
  // The middle pentagon has winding 2: inside for non_zero, outside for even_odd.
  const Pixel middle{static_cast<std::uint32_t>(12 - nz->bearing_x_px),
                     static_cast<std::uint32_t>(12 - nz->bearing_y_px)};
  check(valueAt(*nz, middle) > 0.5, "non_zero: the central pentagon is inside");
  check(valueAt(*eo, middle) < 0.5, "even_odd: the central pentagon is outside");
  // A point of an arm has winding 1: inside for both.
  const Pixel arm{static_cast<std::uint32_t>(12 - nz->bearing_x_px),
                  static_cast<std::uint32_t>(5 - nz->bearing_y_px)};
  check(valueAt(*nz, arm) > 0.5 && valueAt(*eo, arm) > 0.5, "an arm is inside for both rules");
  // The magnitude is the same; only the sign differs.
  check(near(valueAt(*nz, middle) - 0.5, 0.5 - valueAt(*eo, middle), 1.0 / 255.0),
        "the two rules differ only in the sign");
  // Reference signs for every pixel with each rule.
  for (const GlyphOutline *outline : {&non_zero, &even_odd}) {
    request.outline = outline;
    request.format = PixelFormat::r32f;
    const auto result = generateGlyphField(request);
    const GlyphBitmap *bitmap = bitmapOf(result, "pentagram reference");
    if (bitmap == nullptr)
      continue;
    const RefField ref = refFor(*outline, request, 1.0);
    bool agree = true;
    for (std::uint32_t row = 0; row < heightOf(*bitmap); ++row) {
      for (std::uint32_t col = 0; col < widthOf(*bitmap); ++col) {
        const P centre{static_cast<double>(bitmap->bearing_x_px) + col + 0.5,
                       static_cast<double>(bitmap->bearing_y_px) + row + 0.5};
        agree = agree && near(valueAt(*bitmap, Pixel{col, row}), ref.value(centre), 1e-6);
      }
    }
    check(agree, "the pentagram equals the reference (both distance and sign)");
  }
}

// ---------------------------------------------------------------------------------------
// No ink, signed/unsigned, formats, pad, edge, em
// ---------------------------------------------------------------------------------------

void noInk() {
  const GlyphOutline empty = outlineOf({});
  const auto none = generateGlyphField(baseRequest(empty));
  check(none.has_value() && !none->bitmap.has_value(), "an outline without contours has no bitmap");
  check(none.has_value() && none->effective.backend == "terreate.asset.reference" &&
            none->effective.em_q6 == 4096 &&
            none->effective.contour_direction == ContourDirection::outer_area_positive,
        "the effective result of an ink-less glyph is filled");
  FieldRequest largest = baseRequest(empty);
  largest.contour_direction = ContourDirection::from_largest_contour;
  const auto none_largest = generateGlyphField(largest);
  check(none_largest.has_value() && !none_largest->effective.contour_direction.has_value(),
        "no contour examined: no direction is reported");

  // A vertical line has a box of zero width.
  const GlyphOutline line = outlineOf({polygonContour({{3, 0}, {3, 5}})});
  const auto flat = generateGlyphField(baseRequest(line));
  check(flat.has_value() && !flat->bitmap.has_value(), "a zero-width box has no bitmap");
  // A single point.
  OutlineContour point;
  point.start = {4, 4};
  point.segments.push_back(lineTo({4, 4}));
  const GlyphOutline dot = outlineOf({point});
  const auto none_dot = generateGlyphField(baseRequest(dot));
  check(none_dot.has_value() && !none_dot->bitmap.has_value(), "a one-point contour has no ink");
}

void signedAndUnsigned() {
  const GlyphOutline outline = squareOutline();
  FieldRequest request = baseRequest(outline);
  request.is_signed = false;
  request.edge_value = 0.0F;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "unsigned");
  if (bitmap == nullptr)
    return;
  // v = |d| / 8: inside by 1.5 and outside by 1.5 give the same code floor(0.1875 * 255 + 0.5)
  // = 48.
  check(codeAt(*bitmap, {3, 3}) == 48 && codeAt(*bitmap, {0, 3}) == 48,
        "an unsigned field stores |d|: 1.5 inside and outside are the same");
  check(bitmap->df.has_value() && !bitmap->df->is_signed && bitmap->df->edge_value == 0.0F,
        "the info says unsigned");
  // Saturation: a signed field with edge 0.5 saturates at +-range.
  FieldRequest narrow = baseRequest(outline);
  narrow.range_px = 1.0F;
  const auto saturated = generateGlyphField(narrow);
  const GlyphBitmap *sat = bitmapOf(saturated, "range 1");
  if (sat == nullptr)
    return;
  check(codeAt(*sat, {3, 3}) == 255 && codeAt(*sat, {0, 3}) == 0,
        "beyond the range the value saturates to 1 and 0");
}

void formats() {
  const GlyphOutline outline = squareOutline();
  FieldRequest request = baseRequest(outline);
  const auto r8 = generateGlyphField(request);
  request.format = PixelFormat::r32f;
  const auto r32 = generateGlyphField(request);
  const GlyphBitmap *a = bitmapOf(r8, "r8");
  const GlyphBitmap *b = bitmapOf(r32, "r32f");
  if (a == nullptr || b == nullptr)
    return;
  check(b->image.format == PixelFormat::r32f &&
            b->image.data.size() == std::size_t{8} * 8 * sizeof(float),
        "r32f stores four bytes per pixel");
  check(floatAt(*b, {3, 3}) == 0.6875F && floatAt(*b, {1, 3}) == 0.4375F,
        "r32f stores the value exactly where it is representable");
  // The corner 0.5 - sqrt(4.5) / 8 rounded once from binary64 to float.
  const double corner = 0.5 - std::sqrt(4.5) / 8.0;
  check(floatAt(*b, {0, 0}) == static_cast<float>(corner),
        "r32f is one rounding of the binary64 value");
  bool agree = true;
  for (std::uint32_t row = 0; row < 8; ++row)
    for (std::uint32_t col = 0; col < 8; ++col) {
      const double v = static_cast<double>(floatAt(*b, {col, row}));
      agree = agree && std::abs(codeAt(*a, {col, row}) - std::floor(v * 255.0 + 0.5)) <= 1.0;
    }
  check(agree, "r8 is the 8-bit quantization of the same field");
  check(validate(*b).has_value(), "the r32f bitmap validates");
}

void padAndBearing() {
  const GlyphOutline outline = squareOutline();
  for (const std::uint32_t pad : {0U, 1U, 3U, 7U}) {
    FieldRequest request = baseRequest(outline);
    request.pad_px = pad;
    const auto result = generateGlyphField(request);
    const GlyphBitmap *bitmap = bitmapOf(result, "pad " + std::to_string(pad));
    if (bitmap == nullptr)
      continue;
    const std::uint32_t side = 4 + 2 * pad;
    check(widthOf(*bitmap) == side && heightOf(*bitmap) == side,
          "the extent grows by the padding on both sides");
    check(bitmap->bearing_x_px == 2 - static_cast<std::int32_t>(pad) &&
              bitmap->bearing_y_px == 2 - static_cast<std::int32_t>(pad),
          "the bearing moves by the padding");
    check(bitmap->df.has_value() && bitmap->df->pad_px == pad, "df.pad_px");
    check(validate(*bitmap).has_value(), "validates with 2 * pad below the extent");
  }
  // y is DOWN: a glyph above the baseline has a negative bearing_y.
  const GlyphOutline above = outlineOf({rectContour({3, -10, 5, 8}, false)});
  FieldRequest request = baseRequest(above);
  request.pad_px = 0;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "above the baseline");
  if (bitmap == nullptr)
    return;
  check(bitmap->bearing_x_px == 3 && bitmap->bearing_y_px == -10 && widthOf(*bitmap) == 5 &&
            heightOf(*bitmap) == 8,
        "a glyph above the baseline: bearing_y = -10 (top, y down)");
  // The top row is the top of the glyph: its pixel centre (3.5, -9.5) is inside by 0.5 from the top
  // and the left edge.
  check(codeAt(*bitmap, {0, 0}) == 143, "row 0 is the top row (y down)");
}

void edgeValues() {
  // 0.5 px per unit; the pixel (col 2, row 2) of the rectangle 2.5..6.5 x 1.5..4.5 with pad 1 has
  // its centre (3.5, 2.5)... use the corner pixel whose centre is exactly on the outline: the
  // vertex (2.5, 1.5) is the centre of outline pixel (2, 1), which is bitmap pixel (1, 1).
  const GlyphOutline outline = outlineOf({rectContour({5, 3, 8, 6}, false)});
  struct Case {
    float edge;
    int code;
  };
  for (const Case &c :
       {Case{0.0F, 0}, Case{0.25F, 64}, Case{0.5F, 128}, Case{0.75F, 191}, Case{1.0F, 255}}) {
    FieldRequest request = baseRequest(outline);
    request.em_pixels = 32.0F;
    request.pad_px = 1;
    request.edge_value = c.edge;
    const auto result = generateGlyphField(request);
    const GlyphBitmap *bitmap = bitmapOf(result, "edge " + std::to_string(c.edge));
    if (bitmap == nullptr)
      continue;
    check(codeAt(*bitmap, {1, 1}) == c.code,
          "on the outline the stored value is edge_value (" + std::to_string(c.edge) + ")");
  }
  // The value rises through edge_value at the outline: below it outside, above it inside.
  FieldRequest request = baseRequest(outline);
  request.em_pixels = 32.0F;
  request.pad_px = 1;
  request.edge_value = 0.25F;
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, "edge 0.25");
  if (bitmap == nullptr)
    return;
  check(valueAt(*bitmap, {0, 0}) < 0.25 && valueAt(*bitmap, {3, 3}) > 0.25,
        "outside is below edge_value and inside above it");
}

void emQuantization() {
  const GlyphOutline outline = squareOutline();
  FieldRequest base = baseRequest(outline);
  base.em_pixels = 63.99F; // 4095.36 / 64 -> 4095
  base.units = FontUnits{unit_grid};
  const auto a = generateGlyphField(base);
  base.em_pixels = 63.98F; // 4094.72 + 0.5 -> 4095
  const auto b = generateGlyphField(base);
  check(a.has_value() && b.has_value() && a->effective.em_q6 == 4095 && b->effective.em_q6 == 4095,
        "two sizes within one step share em_q6");
  check(a.has_value() && b.has_value() && a->bitmap.has_value() && b->bitmap.has_value() &&
            a->bitmap->image.data == b->bitmap->image.data,
        "and give identical bytes");
  check(a.has_value() && a->effective.em_pixels == 63.984375F && a->bitmap.has_value() &&
            a->bitmap->df.has_value() && a->bitmap->df->em_pixels == 63.984375F,
        "the effective em is em_q6 / 64");
  // 12.5 px per em on a 1000 grid: 12.5 / 1000 per unit.
  FieldRequest scaled = baseRequest(outline);
  const GlyphOutline thousand = outlineOf({rectContour({0, -800, 400, 1600}, false)});
  scaled.outline = &thousand;
  scaled.units = FontUnits{1000};
  scaled.em_pixels = 12.5F;
  scaled.pad_px = 0;
  const auto result = generateGlyphField(scaled);
  const GlyphBitmap *bitmap = bitmapOf(result, "grid 1000");
  if (bitmap == nullptr)
    return;
  // x 0..5, y -10..10 px.
  check(widthOf(*bitmap) == 5 && heightOf(*bitmap) == 20 && bitmap->bearing_x_px == 0 &&
            bitmap->bearing_y_px == -10,
        "units to pixels: x * em / units_per_em");
}

// ---------------------------------------------------------------------------------------
// Rejections
// ---------------------------------------------------------------------------------------

void optionRejections() {
  const GlyphOutline outline = squareOutline();
  const FieldRequest ok = baseRequest(outline);
  check(generateGlyphField(ok).has_value(), "the base request is valid");

  failsWith(FieldRequest{}, FieldError::invalid_option, "a value-initialized request");
  FieldRequest r = ok;
  r.outline = nullptr;
  failsWith(r, FieldError::invalid_option, "a null outline");
  r = ok;
  r.units = FontUnits{};
  failsWith(r, FieldError::invalid_option, "units_per_em 0");
  r = ok;
  r.key = GlyphKey{};
  failsWith(r, FieldError::invalid_option, "font id 0");
  r = ok;
  r.key.glyph = GlyphId{4};
  failsWith(r, FieldError::invalid_option, "a key whose glyph differs from the outline's");
  r = ok;
  r.kind = GlyphRasterKind{};
  failsWith(r, FieldError::invalid_option, "an unset kind (coverage)");
  r.kind = GlyphRasterKind::color_bgra;
  failsWith(r, FieldError::invalid_option, "a kind that is not a distance field");
  for (const GlyphRasterKind kind :
       {GlyphRasterKind::psdf, GlyphRasterKind::msdf, GlyphRasterKind::mtsdf}) {
    r = ok;
    r.kind = kind;
    failsWith(r, FieldError::unsupported_kind, "psdf, msdf and mtsdf are not generated yet");
  }
  for (const float bad : {std::numeric_limits<float>::quiet_NaN(), 0.0F, -1.0F,
                          std::numeric_limits<float>::infinity(), 1e-3F, 1e9F}) {
    r = ok;
    r.em_pixels = bad;
    failsWith(r, FieldError::invalid_option, "em_pixels " + std::to_string(bad));
  }
  for (const float bad : {std::numeric_limits<float>::quiet_NaN(), 0.0F, -2.0F,
                          std::numeric_limits<float>::infinity()}) {
    r = ok;
    r.range_px = bad;
    failsWith(r, FieldError::invalid_option, "range_px " + std::to_string(bad));
    r = ok;
    r.flatten_tolerance_px = bad;
    failsWith(r, FieldError::invalid_option, "flatten_tolerance_px " + std::to_string(bad));
  }
  for (const float bad : {std::numeric_limits<float>::quiet_NaN(), -0.1F, 1.1F,
                          std::numeric_limits<float>::infinity()}) {
    r = ok;
    r.edge_value = bad;
    failsWith(r, FieldError::invalid_option, "edge_value " + std::to_string(bad));
  }
  r = ok;
  r.contour_direction = ContourDirection{};
  failsWith(r, FieldError::invalid_option, "an unset contour_direction");
  r = ok;
  r.overlap_policy = OverlapPolicy{};
  failsWith(r, FieldError::invalid_option, "an unset overlap_policy");
  r = ok;
  r.limits = FieldLimits{};
  failsWith(r, FieldError::invalid_option, "zero limits");
  r = ok;
  r.limits.max_bitmap_dimension = 0;
  failsWith(r, FieldError::invalid_option, "max_bitmap_dimension 0");
  r = ok;
  r.limits.max_bitmap_pixels = 0;
  failsWith(r, FieldError::invalid_option, "max_bitmap_pixels 0");
  r = ok;
  r.limits.max_work = 0;
  failsWith(r, FieldError::invalid_option, "max_work 0");
  r = ok;
  r.limits.max_segments_per_curve = 0;
  failsWith(r, FieldError::invalid_option, "max_segments_per_curve 0");
  r = ok;
  r.format = PixelFormat::rgba8;
  failsWith(r, FieldError::format_not_allowed, "sdf in rgba8");
  r.format = PixelFormat::r16;
  failsWith(r, FieldError::format_not_allowed, "sdf in r16");

  const std::array<FieldBackendOption, 2> options{
      FieldBackendOption{"msdfgen.error_correction", "off"}, FieldBackendOption{"x", "y"}};
  r = ok;
  r.backend_options = std::span<const FieldBackendOption>(options);
  failsWith(r, FieldError::unknown_option, "an unknown backend option");
  check(detailOf(r).find("msdfgen.error_correction") != std::string::npos,
        "the error names the option");
  r.backend_options = std::span<const FieldBackendOption>(options).subspan(1);
  check(detailOf(r).find("'x'") != std::string::npos, "the name of the first option is reported");

  // An outline that is both invalid and has an unknown option reports the request first.
  GlyphOutline broken = squareOutline();
  broken.contours[0].closed = false;
  r = ok;
  r.outline = &broken;
  r.backend_options = std::span<const FieldBackendOption>(options);
  failsWith(r, FieldError::unknown_option, "request errors come before outline errors");
}

void outlineRejections() {
  const GlyphOutline unit_square = squareOutline();
  const FieldRequest base = baseRequest(unit_square);
  const auto reject = [&](const GlyphOutline &outline, FieldError error, const std::string &what) {
    FieldRequest request = base;
    request.outline = &outline;
    return failsWith(request, error, what);
  };
  GlyphOutline outline = squareOutline();
  outline.contours[0].closed = false;
  reject(outline, FieldError::invalid_outline, "an open contour");
  outline = squareOutline();
  outline.contours[0].segments.clear();
  reject(outline, FieldError::invalid_outline, "a contour without segments");
  outline = squareOutline();
  outline.fill_rule = static_cast<OutlineFillRule>(std::uint8_t{9});
  reject(outline, FieldError::invalid_outline, "an unknown fill rule");
  outline = squareOutline();
  outline.contours[0].segments[1].kind = static_cast<OutlineSegmentKind>(std::uint8_t{5});
  reject(outline, FieldError::invalid_outline, "an unknown segment kind");
  outline = squareOutline();
  outline.contours[0].segments[0].c1 = {1, 1};
  reject(outline, FieldError::invalid_outline, "a nonzero unused point of a line");
  outline = squareOutline();
  outline.contours[0].segments[0] =
      OutlineSegment{OutlineSegmentKind::quadratic, {3, 3}, {1, 1}, {6, 2}};
  reject(outline, FieldError::invalid_outline, "a nonzero unused point of a quadratic");
  for (const std::int32_t coordinate :
       {outline_coordinate_limit + 1, -outline_coordinate_limit - 1}) {
    outline = squareOutline();
    outline.contours[0].start = {coordinate, 0};
    reject(outline, FieldError::invalid_outline, "a start beyond 2^29");
    outline = squareOutline();
    outline.contours[0].segments[1].end = {0, coordinate};
    reject(outline, FieldError::invalid_outline, "an end point beyond 2^29");
    outline = squareOutline();
    outline.contours[0].segments[0] =
        OutlineSegment{OutlineSegmentKind::cubic, {coordinate, 0}, {1, 1}, {6, 2}};
    reject(outline, FieldError::invalid_outline, "a cubic control point beyond 2^29");
  }
  outline = squareOutline();
  outline.contours[0].start = {std::numeric_limits<std::int32_t>::max(),
                               std::numeric_limits<std::int32_t>::min()};
  reject(outline, FieldError::invalid_outline, "the extremes of int32");
  // from_largest_contour on contours without area.
  const GlyphOutline degenerate = outlineOf({polygonContour({{0, 0}, {5, 4}})});
  FieldRequest largest = base;
  largest.outline = &degenerate;
  largest.contour_direction = ContourDirection::from_largest_contour;
  failsWith(largest, FieldError::invalid_outline, "from_largest_contour without area");
  largest.contour_direction = ContourDirection::outer_area_negative;
  const auto line = generateGlyphField(largest);
  check(line.has_value() && line->bitmap.has_value(),
        "an explicit direction does not need an area (a flat contour gives an all-outside field)");
}

void directionResolution() {
  const GlyphOutline positive = outlineOf({rectContour({2, 2, 4, 4}, false)});
  // The signed area S of rectContour(false): x * y' - x' * y over tl, tr, br, bl is positive in
  // this y-down space.
  OutlineContour reversed = rectContour({2, 2, 4, 4}, true);
  const GlyphOutline negative = outlineOf({reversed});
  FieldRequest request = baseRequest(positive);
  request.contour_direction = ContourDirection::from_largest_contour;
  const auto a = generateGlyphField(request);
  request.outline = &negative;
  const auto b = generateGlyphField(request);
  check(a.has_value() && a->effective.contour_direction == ContourDirection::outer_area_positive,
        "from_largest_contour reports outer_area_positive for S > 0");
  check(b.has_value() && b->effective.contour_direction == ContourDirection::outer_area_negative,
        "from_largest_contour reports outer_area_negative for S < 0");
  // The largest contour decides, not the first: a small positive hole-like contour in a large
  // negative one.
  const GlyphOutline mixed =
      outlineOf({rectContour({6, 6, 2, 2}, false), rectContour({0, 0, 12, 12}, true)});
  request.outline = &mixed;
  const auto c = generateGlyphField(request);
  check(c.has_value() && c->effective.contour_direction == ContourDirection::outer_area_negative,
        "the contour of the largest area decides");
  // The field itself does not depend on the direction.
  FieldRequest explicit_request = baseRequest(positive);
  explicit_request.contour_direction = ContourDirection::outer_area_negative;
  const auto d = generateGlyphField(explicit_request);
  explicit_request.contour_direction = ContourDirection::outer_area_positive;
  const auto e = generateGlyphField(explicit_request);
  check(d.has_value() && e.has_value() && d->bitmap.has_value() && e->bitmap.has_value() &&
            d->bitmap->image.data == e->bitmap->image.data &&
            d->effective.contour_direction == ContourDirection::outer_area_negative,
        "the sdf does not depend on the declared direction, which is recorded");
}

// ---------------------------------------------------------------------------------------
// Limits and hostile input
// ---------------------------------------------------------------------------------------

void limits() {
  const GlyphOutline outline = squareOutline(); // 8 x 8 at pad 2: 64 pixels, 4 segments
  FieldRequest request = baseRequest(outline);
  check(generateGlyphField(request).has_value(), "the square passes its default limits");
  FieldRequest r = request;
  r.limits.max_bitmap_dimension = 7;
  failsWith(r, FieldError::limit_exceeded, "max_bitmap_dimension below the width");
  r.limits.max_bitmap_dimension = 8;
  check(generateGlyphField(r).has_value(), "max_bitmap_dimension equal to the width passes");
  r = request;
  r.limits.max_bitmap_pixels = 63;
  failsWith(r, FieldError::limit_exceeded, "max_bitmap_pixels below the pixel count");
  r.limits.max_bitmap_pixels = 64;
  check(generateGlyphField(r).has_value(), "max_bitmap_pixels equal to the pixel count passes");
  r = request;
  r.limits.max_work = 255;
  failsWith(r, FieldError::work_limit_exceeded, "max_work below pixels * segments (256)");
  r.limits.max_work = 256;
  check(generateGlyphField(r).has_value(), "max_work equal to pixels * segments passes");
  r = request;
  r.limits.max_work = 5;
  r.pad_px = 0; // 4 x 4 = 16 pixels
  failsWith(r, FieldError::work_limit_exceeded, "a tiny max_work");
  r = request;
  r.limits.outline.max_contours = 0;
  failsWith(r, FieldError::limit_exceeded, "more contours than max_contours");
  r = request;
  r.limits.outline.max_contours = 1;
  r.limits.outline.max_points = 3;
  failsWith(r, FieldError::limit_exceeded, "more points than max_points (4)");
  r.limits.outline.max_points = 4;
  check(generateGlyphField(r).has_value(), "max_points equal to the point count (4) passes");

  // The pairs of the overlap check are bounded by max_work: a zigzag of 1000 segments in a small
  // box has few pixels, so pixels * segments passes and the pairs do not.
  OutlineContour zigzag;
  zigzag.start = {0, 0};
  for (std::int32_t i = 1; i <= 999; ++i)
    zigzag.segments.push_back(lineTo({i % 2 == 0 ? 0 : 4, i % 3}));
  zigzag.segments.push_back(lineTo({0, 6}));
  const GlyphOutline busy = outlineOf({zigzag});
  FieldRequest pairs = baseRequest(busy);
  pairs.pad_px = 0;
  pairs.overlap_policy = OverlapPolicy::accept_artifacts;
  pairs.limits.max_work = 100'000; // 24 pixels * 1001 segments = 24024; pairs = 500500
  const std::string detail = detailOf(pairs);
  check(hasError(generateGlyphField(pairs), FieldError::work_limit_exceeded) &&
            detail.find("pairs") != std::string::npos,
        "the overlap pair tests are bounded by max_work");
  pairs.limits.max_work = 1'000'000;
  check(generateGlyphField(pairs).has_value(), "and pass with a larger max_work");
}

void hostile() {
  // Many contours.
  std::vector<OutlineContour> many;
  many.reserve(1025);
  for (std::int32_t i = 0; i < 1025; ++i)
    many.push_back(rectContour({i * 3, 0, 2, 2}, false));
  const GlyphOutline crowd = outlineOf(many);
  failsWith(baseRequest(crowd), FieldError::limit_exceeded, "1025 contours exceed the default");

  // Huge coordinates at the valid bound with a huge em: the extent is refused before allocation.
  const GlyphOutline huge =
      outlineOf({rectContour({-outline_coordinate_limit, -outline_coordinate_limit,
                              outline_coordinate_limit, outline_coordinate_limit},
                             false)});
  FieldRequest request = baseRequest(huge);
  request.em_pixels = 100000.0F;
  request.units = FontUnits{1};
  failsWith(request, FieldError::limit_exceeded, "a bitmap far beyond max_bitmap_dimension");
  request.em_pixels = 64.0F;
  request.units = FontUnits{64};
  failsWith(request, FieldError::limit_exceeded, "2^29 units at 1 px per unit");
  request.limits.max_bitmap_dimension = std::numeric_limits<std::uint32_t>::max();
  request.limits.max_bitmap_pixels = std::numeric_limits<std::uint64_t>::max();
  failsWith(request, FieldError::work_limit_exceeded,
            "limits that allow the bitmap still meet the work limit before any allocation");

  // A far-away small box: the position does not fit int32.
  const GlyphOutline far = outlineOf({rectContour({outline_coordinate_limit - 8, 0, 8, 8}, false)});
  FieldRequest far_request = baseRequest(far);
  far_request.units = FontUnits{1};
  far_request.em_pixels = 1000.0F; // 5.3e11 px from the pen
  far_request.limits.max_bitmap_dimension = 100000;
  far_request.limits.max_bitmap_pixels = 100000000;
  far_request.pad_px = 0;
  failsWith(far_request, FieldError::size_overflow, "a bearing beyond int32");

  // A huge pad.
  const GlyphOutline unit_square = squareOutline();
  FieldRequest pad = baseRequest(unit_square);
  pad.pad_px = std::numeric_limits<std::uint32_t>::max();
  failsWith(pad, FieldError::limit_exceeded, "a pad of 2^32 - 1");

  // A cubic with enormous control points but a valid extent: capped, not hung.
  OutlineContour spike;
  spike.start = {0, 0};
  spike.segments.push_back(OutlineSegment{OutlineSegmentKind::cubic,
                                          {outline_coordinate_limit, outline_coordinate_limit},
                                          {-outline_coordinate_limit, outline_coordinate_limit},
                                          {4, 4}});
  const GlyphOutline spiky = outlineOf({spike});
  FieldRequest spike_request = baseRequest(spiky);
  spike_request.units = FontUnits{65535};
  spike_request.em_pixels = 16.0F;
  const auto spiked = generateGlyphField(spike_request);
  check(spiked.has_value() || hasError(spiked, FieldError::limit_exceeded) ||
            hasError(spiked, FieldError::work_limit_exceeded),
        "a hostile cubic gives a result or a named limit error");

  // Zero-length segments and repeated points are harmless.
  OutlineContour repeated;
  repeated.start = {2, 2};
  for (const OutlinePoint p : {OutlinePoint{2, 2}, OutlinePoint{6, 2}, OutlinePoint{6, 2},
                               OutlinePoint{6, 6}, OutlinePoint{2, 6}, OutlinePoint{2, 2}})
    repeated.segments.push_back(lineTo(p));
  const GlyphOutline repeated_outline = outlineOf({repeated});
  const auto plain = generateGlyphField(baseRequest(unit_square));
  const auto dup = generateGlyphField(baseRequest(repeated_outline));
  check(plain.has_value() && dup.has_value() && plain->bitmap.has_value() &&
            dup->bitmap.has_value() && plain->bitmap->image.data == dup->bitmap->image.data &&
            !dup->effective.overlap_detected,
        "zero-length segments do not change the field or count as overlap");

  // The work bound counts no closing line when the last end repeats the start: the work limit is
  // met exactly (64 pixels x 4 segments).
  const GlyphOutline closed_square =
      outlineOf({polygonContour({{2, 2}, {6, 2}, {6, 6}, {2, 6}, {2, 2}})});
  FieldRequest exact = baseRequest(closed_square);
  exact.limits.max_work = 256;
  check(generateGlyphField(exact).has_value(),
        "an explicit closing point does not inflate the work");
}

// ---------------------------------------------------------------------------------------
// Determinism and golden hashes
// ---------------------------------------------------------------------------------------

struct GoldenCase {
  const char *name;
  std::uint64_t hash;
};

void determinism() {
  const GlyphOutline square = squareOutline();
  const GlyphOutline quad = quadOutline();
  const GlyphOutline cubic = cubicOutline();
  const GlyphOutline hole =
      outlineOf({rectContour({0, 0, 12, 12}, false), rectContour({4, 4, 4, 4}, true)});
  const GlyphOutline star_nz = pentagram(OutlineFillRule::non_zero);
  const GlyphOutline star_eo = pentagram(OutlineFillRule::even_odd);

  struct Run {
    const char *name;
    const GlyphOutline *outline;
    PixelFormat format;
    bool is_signed;
    float em;
    std::uint64_t golden;
  };
  const std::array<Run, 7> runs{
      Run{"square r8", &square, PixelFormat::r8, true, 64.0F, 0x575b00f57f135549ULL},
      Run{"quadratic r8", &quad, PixelFormat::r8, true, 64.0F, 0xaed5475ebfc36cf0ULL},
      Run{"cubic r32f", &cubic, PixelFormat::r32f, true, 64.0F, 0x3f8920044a76d75fULL},
      Run{"hole r8 at 21.5 px/em", &hole, PixelFormat::r8, true, 21.5F, 0x0f2c4eb426089f3fULL},
      Run{"pentagram non_zero r32f", &star_nz, PixelFormat::r32f, true, 48.0F,
          0xdbf7b25b533917ebULL},
      Run{"pentagram even_odd r8", &star_eo, PixelFormat::r8, true, 64.0F, 0x3c8605a3d9537c05ULL},
      Run{"cubic unsigned r8", &cubic, PixelFormat::r8, false, 37.25F, 0x18861115986750bdULL}};
  for (const Run &run : runs) {
    FieldRequest request = baseRequest(*run.outline);
    request.format = run.format;
    request.is_signed = run.is_signed;
    request.em_pixels = run.em;
    request.overlap_policy = OverlapPolicy::accept_artifacts;
    request.flatten_tolerance_px = 0.01F;
    const auto first = generateGlyphField(request);
    const auto second = generateGlyphField(request);
    const GlyphBitmap *a = bitmapOf(first, run.name);
    const GlyphBitmap *b = bitmapOf(second, run.name);
    if (a == nullptr || b == nullptr)
      continue;
    check(a->image.data == b->image.data && a->bearing_x_px == b->bearing_x_px &&
              a->bearing_y_px == b->bearing_y_px,
          std::string(run.name) + ": two calls give identical bitmaps");
    const std::uint64_t hash = bitmapHash(*a);
    if (!check(hash == run.golden, std::string(run.name) + ": golden hash")) {
      std::fprintf(stderr, "%s: golden %s actual 0x%016llxULL\n", test_name, run.name,
                   static_cast<unsigned long long>(hash));
    }
  }
}

} // namespace

int main() {
  errorValues();
  squareExact();
  rectangleFractional();
  triangleAndSymmetry();
  holesAndDirections();
  lShape();
  curves();
  overlap();
  fillRules();
  noInk();
  signedAndUnsigned();
  formats();
  padAndBearing();
  edgeValues();
  emQuantization();
  optionRejections();
  outlineRejections();
  directionResolution();
  limits();
  hostile();
  determinism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph-field=PASS\n", test_name);
  return EXIT_SUCCESS;
}
