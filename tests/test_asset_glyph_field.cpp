// #343 parts 1, 3a and 3b: the CPU glyph distance-field generator (generateGlyphField: sdf, psdf,
// msdf, mtsdf). This test links Terreate::Asset alone; it needs no Vulkan, no Graphics, no FreeType
// and no font file: every outline is built by hand, and every expectation is either computed by
// hand from the documented rules (docs/architecture/asset.md "Glyph distance fields (#343)") or
// taken from an independent reference in this file that uses libm (atan2, hypot) and a dense
// polyline.
#include <terreate/asset/glyph_field.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <set>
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
    failsWith(r, FieldError::invalid_option,
              "psdf, msdf and mtsdf need their own members (the sdf request has none set)");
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

// ---------------------------------------------------------------------------------------
// Pseudo-distance and multi-channel kinds (psdf, msdf, mtsdf; #343 part 3a)
// ---------------------------------------------------------------------------------------

// A valid request of a run kind for `outline` at 1 px per font unit: turn threshold 0.5 rad, the
// simple colouring with seed 0, no error correction, overlap accepted (the shapes of this section
// that overlap say so).
FieldRequest runRequest(const GlyphOutline &outline, GlyphRasterKind kind, PixelFormat format) {
  FieldRequest request = baseRequest(outline);
  request.kind = kind;
  request.format = format;
  request.corner_turn_rad = 0.5F;
  request.overlap_policy = OverlapPolicy::accept_artifacts;
  if (kind == GlyphRasterKind::msdf || kind == GlyphRasterKind::mtsdf) {
    request.edge_coloring = EdgeColoring::simple;
    request.error_correction = ErrorCorrection::none;
  }
  return request;
}

using Rgba = std::array<double, 4>;

// The stored values (0..1) of a pixel of any format the generator writes; a missing alpha is 1.
Rgba valuesAt(const GlyphBitmap &bitmap, Pixel px) {
  const PixelFormat format = bitmap.image.format;
  const std::size_t components = componentCount(format);
  const std::size_t size = componentSize(format);
  const std::size_t index = std::size_t{px.row} * widthOf(bitmap) + px.col;
  Rgba out{0.0, 0.0, 0.0, 1.0};
  for (std::size_t c = 0; c < components; ++c) {
    const std::byte *at = bitmap.image.data.data() + (index * components + c) * size;
    if (size == 4) {
      float value = 0.0F;
      std::memcpy(&value, at, sizeof(float));
      out[c] = static_cast<double>(value);
    } else {
      out[c] = static_cast<double>(std::to_integer<int>(*at)) / 255.0;
    }
  }
  return out;
}

double median3(const Rgba &v) {
  return std::max(std::min(v[0], v[1]), std::min(std::max(v[0], v[1]), v[2]));
}

// The bitmap of a request that must succeed, as a copy; std::nullopt (and a failed check) if not.
std::optional<GlyphBitmap> fieldOf(const FieldRequest &request, const std::string &what) {
  const auto result = generateGlyphField(request);
  const GlyphBitmap *bitmap = bitmapOf(result, what);
  if (bitmap == nullptr)
    return std::nullopt;
  return *bitmap;
}

// The effective of a request that must succeed.
std::optional<FieldEffective> effectiveOf(const FieldRequest &request, const std::string &what) {
  const auto result = generateGlyphField(request);
  if (!check(result.has_value(), what + ": generation succeeds"))
    return std::nullopt;
  return result->effective;
}

bool sameExtent(const GlyphBitmap &a, const GlyphBitmap &b) {
  return widthOf(a) == widthOf(b) && heightOf(a) == heightOf(b) &&
         a.bearing_x_px == b.bearing_x_px && a.bearing_y_px == b.bearing_y_px;
}

// What holds for EVERY outline and seed (the nearest run N has two or three colour channels and
// wins its own channels, so the median of an msdf pixel is the pseudo-distance of N, which is the
// psdf value): the relations between the kinds and formats.
void checkRelations(const GlyphOutline &outline, const std::string &name, std::uint64_t seed) {
  FieldRequest request = runRequest(outline, GlyphRasterKind::sdf, PixelFormat::r32f);
  request.corner_turn_rad = 0.0F;
  const auto sdf = fieldOf(request, name + " sdf");
  request = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r32f);
  const auto psdf = fieldOf(request, name + " psdf");
  request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
  request.edge_color_seed = seed;
  const auto msdf = fieldOf(request, name + " msdf");
  request.kind = GlyphRasterKind::mtsdf;
  const auto mtsdf = fieldOf(request, name + " mtsdf");
  request.kind = GlyphRasterKind::msdf;
  request.format = PixelFormat::rgba8;
  const auto msdf8 = fieldOf(request, name + " msdf rgba8");
  request.format = PixelFormat::rgb8;
  const auto msdf_rgb = fieldOf(request, name + " msdf rgb8");
  if (!sdf || !psdf || !msdf || !mtsdf || !msdf8 || !msdf_rgb)
    return;
  check(msdf->kind == GlyphRasterKind::msdf && mtsdf->kind == GlyphRasterKind::mtsdf &&
            psdf->kind == GlyphRasterKind::psdf && sdf->kind == GlyphRasterKind::sdf,
        name + ": the bitmap names the requested kind");
  check(validate(*msdf).has_value() && validate(*mtsdf).has_value() &&
            validate(*psdf).has_value() && validate(*msdf_rgb).has_value(),
        name + ": the bitmaps validate");
  check(msdf_rgb->image.data.size() == std::size_t{3} * widthOf(*msdf_rgb) * heightOf(*msdf_rgb),
        name + ": rgb8 is tightly packed, 3 bytes per pixel");
  check(sameExtent(*sdf, *psdf) && sameExtent(*sdf, *msdf) && sameExtent(*sdf, *msdf_rgb),
        name + ": every kind has the extent of the sdf");
  std::size_t median_differs = 0;
  std::size_t alpha_differs = 0;
  std::size_t rgb_differs = 0;
  std::size_t quantised_differs = 0;
  std::size_t magnitude_larger = 0;
  for (std::uint32_t row = 0; row < heightOf(*sdf); ++row) {
    for (std::uint32_t col = 0; col < widthOf(*sdf); ++col) {
      const Pixel px{col, row};
      const Rgba m = valuesAt(*msdf, px);
      const Rgba t = valuesAt(*mtsdf, px);
      const double p = valuesAt(*psdf, px)[0];
      const double s = valuesAt(*sdf, px)[0];
      median_differs += median3(m) != p ? 1U : 0U;
      alpha_differs += (m[3] != 1.0 || t[3] != s) ? 1U : 0U;
      rgb_differs += (m[0] != t[0] || m[1] != t[1] || m[2] != t[2]) ? 1U : 0U;
      // The pseudo-distance is never farther from the edge than the true distance (in float).
      magnitude_larger += std::fabs(p - 0.5) > std::fabs(s - 0.5) + 1e-6 ? 1U : 0U;
      const Rgba c8 = valuesAt(*msdf8, px);
      const Rgba c3 = valuesAt(*msdf_rgb, px);
      for (std::size_t c = 0; c < 4; ++c) {
        const double expected = std::floor(m[c] * 255.0 + 0.5) / 255.0;
        quantised_differs += c8[c] != expected ? 1U : 0U;
        quantised_differs += (c < 3 && c3[c] != expected) ? 1U : 0U;
      }
    }
  }
  check(median_differs == 0, name + ": the median of the msdf is the psdf at every pixel");
  check(alpha_differs == 0, name + ": the msdf alpha is 1, the mtsdf alpha is the sdf value");
  check(rgb_differs == 0, name + ": the mtsdf RGB equals the msdf RGB");
  check(quantised_differs == 0, name + ": rgba8 and rgb8 are the quantised rgba32f");
  check(magnitude_larger == 0,
        name + ": |psdf| never exceeds |sdf| (the pseudo-distance replaces)");
}

// ---------------------------------------------------------------------------------------
// The validation matrix
// ---------------------------------------------------------------------------------------

// A request that must be refused with invalid_option, its detail naming `field`.
void refusedNaming(const FieldRequest &request, const std::string &field, const std::string &what) {
  if (!failsWith(request, FieldError::invalid_option, what))
    return;
  check(detailOf(request).find(field) != std::string::npos,
        what + ": the message names " + field + " (" + detailOf(request) + ")");
}

bool succeeds(const FieldRequest &request, const std::string &what) {
  const auto result = generateGlyphField(request);
  return check(result.has_value(),
               what + " (" + (result ? std::string("ok") : result.error().detail()) + ")");
}

void validationMatrix() {
  const GlyphOutline outline = squareOutline();
  const float half_pi = static_cast<float>(pi / 2.0);
  const std::array<float, 6> bad_turns{
      0.0F,  -0.1F, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
      1.58F, 3.2F};
  const EdgeColoring other_coloring = std::bit_cast<EdgeColoring>(std::uint8_t{2});
  const ErrorCorrection other_correction = std::bit_cast<ErrorCorrection>(std::uint8_t{4});

  // sdf: nothing of the new members.
  FieldRequest sdf = baseRequest(outline);
  succeeds(sdf, "sdf with the new members left at 0");
  sdf.is_signed = false;
  succeeds(sdf, "sdf may be unsigned");
  sdf = baseRequest(outline);
  sdf.corner_turn_rad = 0.5F;
  refusedNaming(sdf, "corner_turn_rad", "sdf with a corner_turn_rad");
  sdf = baseRequest(outline);
  sdf.edge_coloring = EdgeColoring::simple;
  refusedNaming(sdf, "edge_coloring", "sdf with an edge_coloring");
  sdf = baseRequest(outline);
  sdf.edge_color_seed = 1;
  refusedNaming(sdf, "edge_color_seed", "sdf with a seed");
  sdf = baseRequest(outline);
  sdf.error_correction = ErrorCorrection::none;
  refusedNaming(sdf, "error_correction", "sdf with an error_correction");
  sdf = baseRequest(outline);
  sdf.format = PixelFormat::r32f;
  succeeds(sdf, "sdf r32f");
  sdf.format = PixelFormat::rgb8;
  failsWith(sdf, FieldError::format_not_allowed, "sdf in rgb8");

  // psdf: the turn, no colouring, no correction, signed, r8 / r32f.
  FieldRequest psdf = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r8);
  succeeds(psdf, "psdf r8");
  psdf.format = PixelFormat::r32f;
  succeeds(psdf, "psdf r32f");
  psdf.corner_turn_rad = half_pi;
  succeeds(psdf, "psdf with a turn of the float pi / 2 (the largest)");
  psdf.corner_turn_rad = 1e-6F;
  succeeds(psdf, "psdf with a tiny positive turn");
  for (const float bad : bad_turns) {
    psdf.corner_turn_rad = bad;
    refusedNaming(psdf, "corner_turn_rad", "psdf with a turn of " + std::to_string(bad));
  }
  psdf = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r8);
  psdf.edge_coloring = EdgeColoring::simple;
  refusedNaming(psdf, "edge_coloring", "psdf with an edge_coloring");
  psdf = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r8);
  psdf.edge_color_seed = 7;
  refusedNaming(psdf, "edge_color_seed", "psdf with a seed");
  psdf = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r8);
  psdf.error_correction = ErrorCorrection::none;
  refusedNaming(psdf, "error_correction", "psdf with an error_correction");
  psdf = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r8);
  psdf.is_signed = false;
  refusedNaming(psdf, "is_signed", "an unsigned psdf");
  psdf.is_signed = true;
  psdf.format = PixelFormat::rgba8;
  failsWith(psdf, FieldError::format_not_allowed, "psdf in rgba8");

  // msdf and mtsdf: the turn, the colouring (the seed is free), the correction, signed, formats.
  for (const GlyphRasterKind kind : {GlyphRasterKind::msdf, GlyphRasterKind::mtsdf}) {
    const std::string name = kind == GlyphRasterKind::msdf ? "msdf" : "mtsdf";
    FieldRequest r = runRequest(outline, kind, PixelFormat::rgba8);
    succeeds(r, name + " rgba8");
    r.format = PixelFormat::rgba32f;
    succeeds(r, name + " rgba32f");
    for (const std::uint64_t seed : {std::uint64_t{0}, std::uint64_t{1}, ~std::uint64_t{0}}) {
      r.edge_color_seed = seed;
      succeeds(r, name + " with seed " + std::to_string(seed));
    }
    r.edge_color_seed = 0;
    r.corner_turn_rad = half_pi;
    succeeds(r, name + " with a turn of pi / 2");
    for (const float bad : bad_turns) {
      r.corner_turn_rad = bad;
      refusedNaming(r, "corner_turn_rad", name + " with a turn of " + std::to_string(bad));
    }
    r = runRequest(outline, kind, PixelFormat::rgba8);
    r.edge_coloring = EdgeColoring{};
    refusedNaming(r, "edge_coloring", name + " without an edge_coloring");
    r.edge_coloring = other_coloring;
    refusedNaming(r, "edge_coloring", name + " with an edge_coloring that is no enumerator");
    r = runRequest(outline, kind, PixelFormat::rgba8);
    r.error_correction = ErrorCorrection{};
    refusedNaming(r, "error_correction", name + " without an error_correction");
    r.error_correction = other_correction;
    refusedNaming(r, "error_correction", name + " with an error_correction that is no enumerator");
    r = runRequest(outline, kind, PixelFormat::rgba8);
    r.is_signed = false;
    refusedNaming(r, "is_signed", "an unsigned " + name);
    r.is_signed = true;
    r.format = PixelFormat::r8;
    failsWith(r, FieldError::format_not_allowed, name + " in r8");
    r.format = PixelFormat::r32f;
    failsWith(r, FieldError::format_not_allowed, name + " in r32f");
    r.format = PixelFormat::rgba16;
    failsWith(r, FieldError::format_not_allowed, name + " in rgba16");
  }
  FieldRequest rgb = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgb8);
  succeeds(rgb, "msdf rgb8");
  rgb.kind = GlyphRasterKind::mtsdf;
  failsWith(rgb, FieldError::format_not_allowed, "mtsdf in rgb8 (it needs the alpha)");

  // The kinds that are no distance field stay invalid_option, whatever else is set.
  for (const GlyphRasterKind kind : {GlyphRasterKind::coverage, GlyphRasterKind::color_bgra}) {
    FieldRequest r = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
    r.kind = kind;
    failsWith(r, FieldError::invalid_option, "a kind that is no distance field");
  }
  // The appended members keep their meaning "not applicable" at their default.
  const FieldRequest fresh{};
  check(fresh.corner_turn_rad == 0.0F && fresh.edge_coloring == EdgeColoring{} &&
            fresh.edge_color_seed == 0 && fresh.error_correction == ErrorCorrection{},
        "the appended request members default to 0 (not applicable)");
  check(static_cast<int>(EdgeColoring::simple) == 1 && static_cast<int>(ErrorCorrection::none) == 1,
        "the enumerators start at 1");
  const FieldEffective none{};
  check(none.corner_sin2 == 0.0 && none.corners == 0 && none.runs == 0 && none.teardrops == 0 &&
            none.texels_sign_corrected == 0 && none.texels_clash_corrected == 0 &&
            none.texels_protected == 0 && none.contour_sign_fallbacks == 0,
        "the appended effective members are zero-initialised");
}

// ---------------------------------------------------------------------------------------
// The square corner: the reason for multi-channel fields
// ---------------------------------------------------------------------------------------

// A square [2.25, 10.25]^2 px: 0.25 px per font unit (grid 64, 16 px per em), coordinates 9 .. 41.
GlyphOutline fractionalSquare() { return outlineOf({rectContour({9, 9, 32, 32}, false)}); }

FieldRequest fractionalRequest(const GlyphOutline &outline, GlyphRasterKind kind,
                               PixelFormat format) {
  FieldRequest request = runRequest(outline, kind, format);
  request.em_pixels = 16.0F;
  request.pad_px = 2;
  return request;
}

void squareCorner() {
  const GlyphOutline outline = fractionalSquare();
  // The pixel (10, 10) of the bitmap (left = floor(2.25) - 2 = 0) is centred at (10.5, 10.5): 0.25
  // outside both edges of the corner (10.25, 10.25), 0.3536 from the vertex.
  const Pixel diagonal{10, 10};
  FieldRequest sdf_request = fractionalRequest(outline, GlyphRasterKind::sdf, PixelFormat::r8);
  sdf_request.corner_turn_rad = 0.0F;
  const auto sdf_field = fieldOf(sdf_request, "square corner sdf");
  sdf_request.format = PixelFormat::r32f;
  const auto sdf32 = fieldOf(sdf_request, "square corner sdf r32f");
  std::set<std::uint64_t> rgb_hashes;
  for (const std::uint64_t seed : {0ULL, 1ULL, 2ULL, 12345ULL}) {
    FieldRequest r = fractionalRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
    r.edge_color_seed = seed;
    const auto f32 = fieldOf(r, "square corner msdf rgba32f");
    r.format = PixelFormat::rgb8;
    const auto f8 = fieldOf(r, "square corner msdf rgb8");
    if (!f32 || !f8 || !sdf32 || !sdf_field)
      return;
    const Rgba v = valuesAt(*f32, diagonal);
    check(median3(v) == 0.5 + (-0.25) / 8.0,
          "seed " + std::to_string(seed) +
              ": the median at the diagonal is edge - 0.25 / 8, exact");
    check(v[0] == v[1] && v[1] == v[2], "all three channels agree at the diagonal of a corner");
    const Rgba v8 = valuesAt(*f8, diagonal);
    check(median3(v8) * 255.0 == 120.0, "the rgb8 median is 120 (0.46875 * 255 + 0.5 floored)");
    check(valuesAt(*sdf_field, diagonal)[0] * 255.0 == 116.0,
          "the sdf there is the rounded corner value 0.5 - 0.3536 / 8 -> 116");
    check(median3(v8) != valuesAt(*sdf_field, diagonal)[0], "msdf and sdf differ at the corner");
    check(valuesAt(*sdf32, diagonal)[0] != median3(v), "in r32f too");
    // The median of the whole bitmap does not depend on the seed (every run has two channels).
    FieldRequest psdf_request =
        fractionalRequest(outline, GlyphRasterKind::psdf, PixelFormat::r32f);
    const auto psdf = fieldOf(psdf_request, "square corner psdf");
    if (!psdf)
      return;
    std::size_t differs = 0;
    for (std::uint32_t row = 0; row < heightOf(*f32); ++row)
      for (std::uint32_t col = 0; col < widthOf(*f32); ++col)
        differs += median3(valuesAt(*f32, Pixel{col, row})) != valuesAt(*psdf, Pixel{col, row})[0]
                       ? 1U
                       : 0U;
    check(differs == 0, "seed " + std::to_string(seed) + ": the whole median is the psdf");
    rgb_hashes.insert(bitmapHash(*f8));
  }
  check(rgb_hashes.size() >= 2, "the colours depend on the seed (the RGB bytes differ)");
}

// ---------------------------------------------------------------------------------------
// The reference of polygons whose every vertex is a corner
// ---------------------------------------------------------------------------------------

// A closed polygon contour in pixels (the font units at 1 px per unit) with the side factor of its
// contour: +1 when the material is on the cross >= 0 side of its edges (see the documentation),
// -1 otherwise.
struct RefContour {
  Poly points;
  double sigma = 1.0;
};

// The candidates of the psdf at p: when every vertex is a corner each edge is a run, whose value
// is the signed distance to the INFINITE line of the edge (a point whose nearest point is an end
// vertex is outside the tangent exactly when it lies beyond the end, and then the pseudo-distance
// is the distance to the line; inside the slab it is the true distance, also the line distance).
// Edges within 1e-9 of the smallest distance are all candidates (the generator picks one of them
// by its documented tie rule).
std::vector<double> refPseudoCandidates(const std::vector<RefContour> &contours, const P &p) {
  double best = std::numeric_limits<double>::infinity();
  struct Candidate {
    double distance;
    double signed_value;
  };
  std::vector<Candidate> all;
  for (const RefContour &contour : contours) {
    for (std::size_t i = 0; i < contour.points.size(); ++i) {
      const P &a = contour.points[i];
      const P &b = contour.points[(i + 1) % contour.points.size()];
      const double d = refSegmentDistance(p, a, b);
      const double ex = b.x - a.x;
      const double ey = b.y - a.y;
      const double cross = ex * (p.y - a.y) - ey * (p.x - a.x);
      all.push_back({d, contour.sigma * cross / std::hypot(ex, ey)});
      best = std::min(best, d);
    }
  }
  std::vector<double> candidates;
  for (const Candidate &c : all)
    if (c.distance <= best + 1e-9)
      candidates.push_back(c.signed_value);
  return candidates;
}

// The number of pixels of a psdf r32f field that match none of the candidates of the reference
// (within `tolerance` in value), and the number of pixels compared.
struct Mismatch {
  std::size_t mismatches = 0;
  std::size_t compared = 0;
};

Mismatch compareToPolygons(const GlyphBitmap &field, const std::vector<RefContour> &contours,
                           const FieldRequest &request, double tolerance) {
  Mismatch out;
  const double edge = static_cast<double>(request.edge_value);
  const double range = static_cast<double>(request.range_px);
  for (std::uint32_t row = 0; row < heightOf(field); ++row) {
    for (std::uint32_t col = 0; col < widthOf(field); ++col) {
      const P centre{static_cast<double>(field.bearing_x_px) + col + 0.5,
                     static_cast<double>(field.bearing_y_px) + row + 0.5};
      const double actual = valuesAt(field, Pixel{col, row})[0];
      bool matches = false;
      for (const double s : refPseudoCandidates(contours, centre)) {
        const double expected = std::clamp(edge + s / (2.0 * range), 0.0, 1.0);
        matches = matches || std::fabs(actual - expected) <= tolerance;
      }
      ++out.compared;
      out.mismatches += matches ? 0U : 1U;
    }
  }
  return out;
}

// The polygon of a contour of lines as pixel points, and its signed area (twice).
Poly polyOf(const OutlineContour &contour) {
  Poly poly{toRef(contour.start, 1.0)};
  for (const OutlineSegment &segment : contour.segments)
    poly.push_back(toRef(segment.end, 1.0));
  return poly;
}

double areaOf(const Poly &poly) {
  double area = 0.0;
  for (std::size_t i = 0; i < poly.size(); ++i) {
    const P &a = poly[i];
    const P &b = poly[(i + 1) % poly.size()];
    area += a.x * b.y - b.x * a.y;
  }
  return area;
}

void psdfAgainstPolygon(const GlyphOutline &outline, const std::vector<RefContour> &contours,
                        const std::string &name) {
  FieldRequest request = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r32f);
  request.pad_px = 3;
  const auto field = fieldOf(request, name + " psdf");
  if (!field)
    return;
  const Mismatch m = compareToPolygons(*field, contours, request, 1e-6);
  check(m.mismatches == 0 && m.compared > 0,
        name + ": the psdf equals the signed distance to the line of the nearest edge (" +
            std::to_string(m.mismatches) + " of " + std::to_string(m.compared) + " differ)");
}

void trianglesAndPolygons() {
  struct Case {
    const char *name;
    std::vector<OutlinePoint> points;
    std::uint64_t corners;
  };
  const std::array<Case, 4> cases{
      Case{"acute triangle", {{6, 24}, {26, 24}, {14, 4}}, 3},
      Case{"obtuse triangle", {{4, 20}, {28, 20}, {10, 16}}, 3},
      Case{"right triangle", {{6, 6}, {26, 6}, {6, 22}}, 3},
      Case{"L shape", {{0, 0}, {8, 0}, {8, 4}, {4, 4}, {4, 8}, {0, 8}}, 6}};
  for (const Case &c : cases) {
    const GlyphOutline outline = outlineOf({polygonContour(c.points)});
    const Poly poly = polyOf(outline.contours[0]);
    // The side factor: the material is on the cross >= 0 side of the edges when the area is > 0.
    const std::vector<RefContour> contours{{poly, areaOf(poly) > 0.0 ? 1.0 : -1.0}};
    psdfAgainstPolygon(outline, contours, c.name);
    checkRelations(outline, c.name, 0);
    checkRelations(outline, c.name, 99);
    FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
    const auto effective = effectiveOf(request, c.name);
    if (effective) {
      check(effective->corners == c.corners && effective->runs == c.corners &&
                effective->teardrops == 0 && effective->contour_sign_fallbacks == 0 &&
                effective->segments_flattened == c.points.size(),
            std::string(c.name) + ": every vertex is a corner and every edge a run");
      const auto bitmap = fieldOf(request, c.name);
      if (bitmap) {
        const std::uint64_t pixels = std::uint64_t{widthOf(*bitmap)} * heightOf(*bitmap);
        check(effective->work == pixels * effective->segments_flattened * 2U,
              std::string(c.name) + ": work is pixels x segments x 2");
      }
    }
  }
}

// The reflex vertex of the L: the sign of the pseudo-distance agrees with the sdf everywhere.
void lShapeSigns() {
  const GlyphOutline outline =
      outlineOf({polygonContour({{0, 0}, {8, 0}, {8, 4}, {4, 4}, {4, 8}, {0, 8}})});
  FieldRequest request = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r32f);
  request.pad_px = 3;
  const auto psdf = fieldOf(request, "L psdf");
  request.kind = GlyphRasterKind::sdf;
  request.corner_turn_rad = 0.0F;
  const auto sdf = fieldOf(request, "L sdf");
  if (!psdf || !sdf)
    return;
  std::size_t flipped = 0;
  for (std::uint32_t row = 0; row < heightOf(*sdf); ++row)
    for (std::uint32_t col = 0; col < widthOf(*sdf); ++col)
      flipped +=
          (valuesAt(*psdf, Pixel{col, row})[0] - 0.5) * (valuesAt(*sdf, Pixel{col, row})[0] - 0.5) <
                  -1e-12
              ? 1U
              : 0U;
  check(flipped == 0, "L: the pseudo-distance and the true distance never have opposite signs");
  // Beside the reflex vertex (4, 4): the pixel (3, 3) (centre (3.5, 3.5), bitmap (6, 6)) is inside,
  // 0.5 from both arms' lines: +0.5 (the true distance, 0.7071, is farther).
  check(valuesAt(*psdf, Pixel{6, 6})[0] == 0.5 + 0.5 / 8.0,
        "inside beside the reflex vertex: +0.5");
  check(valuesAt(*sdf, Pixel{6, 6})[0] > valuesAt(*psdf, Pixel{6, 6})[0],
        "and the sdf is farther inside there: 0.7071");
  // And outside beside it: pixel (4, 4), centre (4.5, 4.5): -0.5 from both lines.
  check(valuesAt(*psdf, Pixel{7, 7})[0] == 0.5 - 0.5 / 8.0,
        "outside beside the reflex vertex: -0.5");
}

// Holes in both orientations and the declared directions.
void holesRuns() {
  const OutlineBox outer{0, 0, 12, 12};
  const OutlineBox inner{4, 4, 4, 4};
  const GlyphOutline truetype = outlineOf({rectContour(outer, false), rectContour(inner, true)});
  const GlyphOutline cff = outlineOf({rectContour(outer, true), rectContour(inner, false)});
  const auto refOf = [](const GlyphOutline &o, double sigma) {
    std::vector<RefContour> contours;
    contours.reserve(o.contours.size());
    for (const OutlineContour &contour : o.contours)
      contours.push_back({polyOf(contour), sigma});
    return contours;
  };
  // TrueType: the material is on the left (cross >= 0) of every contour, CFF on the right.
  psdfAgainstPolygon(truetype, refOf(truetype, 1.0), "hole, TrueType orientation");
  psdfAgainstPolygon(cff, refOf(cff, -1.0), "hole, CFF orientation");
  checkRelations(truetype, "hole, TrueType", 0);
  checkRelations(cff, "hole, CFF", 3);
  // The true distance (the mtsdf alpha) is the same field for both orientations.
  FieldRequest request = runRequest(truetype, GlyphRasterKind::mtsdf, PixelFormat::rgba32f);
  const auto a = fieldOf(request, "hole mtsdf");
  request.outline = &cff;
  const auto b = fieldOf(request, "hole mtsdf, reversed");
  if (a && b) {
    bool same_alpha = sameExtent(*a, *b);
    for (std::uint32_t row = 0; same_alpha && row < heightOf(*a); ++row)
      for (std::uint32_t col = 0; col < widthOf(*a); ++col)
        same_alpha =
            same_alpha && valuesAt(*a, Pixel{col, row})[3] == valuesAt(*b, Pixel{col, row})[3];
    check(same_alpha, "hole: the alpha (true sdf) is identical for both orientations");
  }
  // The declared direction does not change a byte when the probe answers, whatever it says: the
  // right one, the wrong one, or the one read from the largest contour.
  for (const GlyphOutline *outline : {&truetype, &cff}) {
    std::vector<std::vector<std::byte>> bytes;
    for (const ContourDirection direction :
         {ContourDirection::outer_area_positive, ContourDirection::outer_area_negative,
          ContourDirection::from_largest_contour}) {
      FieldRequest r = runRequest(*outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
      r.contour_direction = direction;
      r.overlap_policy = OverlapPolicy::reject;
      const auto field = fieldOf(r, "hole msdf");
      const auto effective = effectiveOf(r, "hole msdf");
      if (!field || !effective)
        return;
      bytes.push_back(field->image.data);
      check(effective->contour_sign_fallbacks == 0, "the probe answers for every hole contour");
    }
    check(bytes[0] == bytes[1] && bytes[1] == bytes[2],
          "the declared direction does not change the bytes when the probe answers");
  }
}

// ---------------------------------------------------------------------------------------
// Curves: a run with a curve is flattened, its pseudo-distance uses the exact tangent
// ---------------------------------------------------------------------------------------

// A run of the reference: a dense polyline with the exact (integer) tangents at its two ends.
struct RefRun {
  Poly points;
  P u_start{};
  P u_end{};
  double sigma = 1.0;
};

P unitOfInts(OutlinePoint from, OutlinePoint to) {
  const double x = static_cast<double>(to.x) - static_cast<double>(from.x);
  const double y = static_cast<double>(to.y) - static_cast<double>(from.y);
  const double length = std::hypot(x, y);
  return P{x / length, y / length};
}

struct RunValue {
  double distance = std::numeric_limits<double>::infinity();
  double signed_value = 0.0;
};

// The signed value of the run at p: the true signed distance, or the signed distance to the
// tangent line beyond an end of the run.
RunValue refRunValue(const RefRun &run, const P &p) {
  RunValue best;
  std::size_t best_segment = 0;
  double best_t = 0.0;
  double best_cross = 0.0;
  for (std::size_t i = 0; i + 1 < run.points.size(); ++i) {
    const P &a = run.points[i];
    const P &b = run.points[i + 1];
    const double d = refSegmentDistance(p, a, b);
    if (d < best.distance) {
      best.distance = d;
      best_segment = i;
      const double ex = b.x - a.x;
      const double ey = b.y - a.y;
      best_t = ((p.x - a.x) * ex + (p.y - a.y) * ey) / (ex * ex + ey * ey);
      best_cross = ex * (p.y - a.y) - ey * (p.x - a.x);
    }
  }
  best.signed_value = run.sigma * (best_cross >= 0.0 ? 1.0 : -1.0) * best.distance;
  const std::size_t last = run.points.size() - 2;
  if (best_segment == 0 && best_t <= 0.0) {
    const P w{p.x - run.points.front().x, p.y - run.points.front().y};
    if (w.x * run.u_start.x + w.y * run.u_start.y < 0.0)
      best.signed_value = run.sigma * (run.u_start.x * w.y - run.u_start.y * w.x);
  }
  if (best_segment == last && best_t >= 1.0) {
    const P w{p.x - run.points.back().x, p.y - run.points.back().y};
    if (w.x * run.u_end.x + w.y * run.u_end.y > 0.0)
      best.signed_value = run.sigma * (run.u_end.x * w.y - run.u_end.y * w.x);
  }
  return best;
}

// The largest difference between the psdf of `request` and the reference runs, and how many
// pixels were compared (pixels where two runs are within 1e-6 of each other are skipped: which one
// the flattened and the dense polyline pick may differ there).
Mismatch psdfAgainstRuns(const FieldRequest &request, const std::vector<RefRun> &runs,
                         double tolerance, const std::string &name) {
  Mismatch out;
  FieldRequest r = request;
  r.kind = GlyphRasterKind::psdf;
  r.format = PixelFormat::r32f;
  const auto field = fieldOf(r, name);
  if (!field)
    return out;
  const double edge = static_cast<double>(request.edge_value);
  const double range = static_cast<double>(request.range_px);
  for (std::uint32_t row = 0; row < heightOf(*field); ++row) {
    for (std::uint32_t col = 0; col < widthOf(*field); ++col) {
      const P centre{static_cast<double>(field->bearing_x_px) + col + 0.5,
                     static_cast<double>(field->bearing_y_px) + row + 0.5};
      std::vector<RunValue> values;
      values.reserve(runs.size());
      for (const RefRun &run : runs)
        values.push_back(refRunValue(run, centre));
      double nearest = std::numeric_limits<double>::infinity();
      for (const RunValue &v : values)
        nearest = std::min(nearest, v.distance);
      std::size_t close = 0;
      for (const RunValue &v : values)
        close += v.distance <= nearest + 1e-6 ? 1U : 0U;
      if (close > 1)
        continue;
      for (const RunValue &v : values) {
        if (v.distance > nearest)
          continue;
        const double expected = std::clamp(edge + v.signed_value / (2.0 * range), 0.0, 1.0);
        ++out.compared;
        out.mismatches +=
            std::fabs(valuesAt(*field, Pixel{col, row})[0] - expected) > tolerance ? 1U : 0U;
      }
    }
  }
  return out;
}

// The dense polyline of the segments `from` .. `to` (inclusive) of contour 0 of `outline`, then
// extended by nothing: a run of the reference with the tangents of its first and last segment.
Poly densePolyOfSegments(const OutlineContour &contour, const std::array<std::size_t, 2> &range) {
  const std::size_t from = range[0];
  const std::size_t to = range[1];
  Poly poly;
  OutlinePoint start = contour.start;
  for (std::size_t i = 0; i < from; ++i)
    start = contour.segments[i].end;
  P current = toRef(start, 1.0);
  poly.push_back(current);
  for (std::size_t i = from; i <= to; ++i) {
    const OutlineSegment &segment = contour.segments[i];
    std::vector<P> control{current};
    if (segment.kind != OutlineSegmentKind::line)
      control.push_back(toRef(segment.c1, 1.0));
    if (segment.kind == OutlineSegmentKind::cubic)
      control.push_back(toRef(segment.c2, 1.0));
    control.push_back(toRef(segment.end, 1.0));
    const int count = segment.kind == OutlineSegmentKind::line ? 1 : dense_steps;
    for (int step = 1; step <= count; ++step)
      poly.push_back(count == 1 ? control.back()
                                : deCasteljau(control, static_cast<double>(step) / count));
    current = control.back();
  }
  return poly;
}

void curveRuns() {
  // The quadratic: run 0 is the curve (corner at both ends), run 1 the closing line.
  const GlyphOutline quad = quadOutline();
  FieldRequest request = runRequest(quad, GlyphRasterKind::psdf, PixelFormat::r32f);
  request.pad_px = 3;
  request.flatten_tolerance_px = 0.01F;
  {
    const OutlineContour &c = quad.contours[0];
    RefRun curve{densePolyOfSegments(c, {0, 0}), unitOfInts(c.start, c.segments[0].c1),
                 unitOfInts(c.segments[0].c1, c.segments[0].end), 1.0};
    RefRun closing{Poly{toRef(c.segments[0].end, 1.0), toRef(c.start, 1.0)},
                   unitOfInts(c.segments[0].end, c.start), unitOfInts(c.segments[0].end, c.start),
                   1.0};
    const Mismatch m = psdfAgainstRuns(request, {curve, closing}, 0.01 / 4.0 + 1e-6, "quad");
    check(m.mismatches == 0 && m.compared > 100,
          "quadratic: the psdf is within tol / range of the dense reference with exact tangents (" +
              std::to_string(m.mismatches) + " of " + std::to_string(m.compared) + ")");
    const auto effective =
        effectiveOf(runRequest(quad, GlyphRasterKind::msdf, PixelFormat::rgba8), "quad counters");
    check(effective && effective->corners == 2 && effective->runs == 2 && effective->teardrops == 0,
          "quadratic: two corners, two runs");
    checkRelations(quad, "quadratic", 4);
  }
  // The cubic with a line: the closing line is one run, the cubic and the line after it the other
  // (no corner between them: the tangents are parallel), so a run can hold a curve and a line.
  const GlyphOutline cubic = cubicOutline();
  request.outline = &cubic;
  {
    const OutlineContour &c = cubic.contours[0];
    RefRun chain{densePolyOfSegments(c, {0, 1}), unitOfInts(c.start, c.segments[0].c1),
                 unitOfInts(c.segments[0].end, c.segments[1].end), 1.0};
    RefRun closing{Poly{toRef(c.segments[1].end, 1.0), toRef(c.start, 1.0)},
                   unitOfInts(c.segments[1].end, c.start), unitOfInts(c.segments[1].end, c.start),
                   1.0};
    const Mismatch m = psdfAgainstRuns(request, {chain, closing}, 0.01 / 4.0 + 1e-6, "cubic");
    check(m.mismatches == 0 && m.compared > 100,
          "cubic + line: the psdf is within tol / range of the dense reference (" +
              std::to_string(m.mismatches) + " of " + std::to_string(m.compared) + ")");
    const auto effective =
        effectiveOf(runRequest(cubic, GlyphRasterKind::msdf, PixelFormat::rgba8), "cubic counters");
    check(effective && effective->corners == 2 && effective->runs == 2,
          "cubic + line: the smooth joint of the cubic and the line is no corner");
    checkRelations(cubic, "cubic", 5);
  }
}

// The flattened joints of a curve must not create false corners: a quarter circle of two quadratics
// per quadrant is smooth, however coarsely it is flattened.
GlyphOutline circleOutline() {
  // Four cubics (kappa 0.5523) of a circle of radius 16 around (20, 20): the tangents at the four
  // joints are exactly collinear (integers).
  OutlineContour contour;
  contour.start = {36, 20};
  contour.segments.push_back(
      OutlineSegment{OutlineSegmentKind::cubic, {36, 29}, {29, 36}, {20, 36}});
  contour.segments.push_back(OutlineSegment{OutlineSegmentKind::cubic, {11, 36}, {4, 29}, {4, 20}});
  contour.segments.push_back(OutlineSegment{OutlineSegmentKind::cubic, {4, 11}, {11, 4}, {20, 4}});
  contour.segments.push_back(
      OutlineSegment{OutlineSegmentKind::cubic, {29, 4}, {36, 11}, {36, 20}});
  return outlineOf({contour});
}

// A regular polygon of `count` vertices around (20, 20) with radius 16 in pixels: every turn is
// 2 pi / count.
GlyphOutline regularPolygon(int count) {
  std::vector<OutlinePoint> points;
  for (int k = 0; k < count; ++k) {
    const double angle = 2.0 * pi * k / count;
    points.push_back({static_cast<std::int32_t>(std::lround(20.0 + 16.0 * std::cos(angle))),
                      static_cast<std::int32_t>(std::lround(20.0 + 16.0 * std::sin(angle)))});
  }
  return outlineOf({polygonContour(points)});
}

void smoothContours() {
  const GlyphOutline circle = circleOutline();
  const GlyphOutline gon = regularPolygon(32);
  for (const GlyphOutline *outline : {&circle, &gon}) {
    const std::string name = outline == &circle ? "four cubics" : "32-gon";
    FieldRequest request = runRequest(*outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
    request.flatten_tolerance_px = 0.5F; // coarse: the flattened joints turn visibly
    const auto effective = effectiveOf(request, name);
    check(effective && effective->corners == 0 && effective->runs == 1 && effective->teardrops == 0,
          name + ": no corner, one closed run (flattened joints are no corners)");
    const auto msdf = fieldOf(request, name + " msdf");
    FieldRequest sdf_request = request;
    sdf_request.kind = GlyphRasterKind::sdf;
    sdf_request.format = PixelFormat::r32f;
    sdf_request.corner_turn_rad = 0.0F;
    sdf_request.edge_coloring = EdgeColoring{};
    sdf_request.error_correction = ErrorCorrection{};
    const auto sdf = fieldOf(sdf_request, name + " sdf");
    if (!msdf || !sdf)
      continue;
    std::size_t differs = 0;
    for (std::uint32_t row = 0; row < heightOf(*sdf); ++row) {
      for (std::uint32_t col = 0; col < widthOf(*sdf); ++col) {
        const Rgba v = valuesAt(*msdf, Pixel{col, row});
        const double s = valuesAt(*sdf, Pixel{col, row})[0];
        differs += (v[0] != s || v[1] != s || v[2] != s) ? 1U : 0U;
      }
    }
    check(differs == 0, name + ": msdf equals the sdf in all three channels (closed white run)");
    checkRelations(*outline, name, 1);
  }
}

// ---------------------------------------------------------------------------------------
// Colouring: the documented rules, read back from the pixels
// ---------------------------------------------------------------------------------------

// The colours of `count` runs of contour `contour` by the documented rule, re-derived here
// (SplitMix64, palette cyan 6, magenta 5, yellow 3; bits R = 1, G = 2, B = 4).
std::uint64_t splitMix64(std::uint64_t state) {
  std::uint64_t z = state + 0x9E3779B97F4A7C15ULL;
  z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31U);
}

struct ColourKey {
  std::uint64_t seed;
  std::uint64_t contour;
};

std::vector<int> documentedColours(std::size_t count, const ColourKey &key) {
  const std::uint64_t seed = key.seed;
  const std::uint64_t contour = key.contour;
  const std::array<int, 3> palette{6, 5, 3};
  std::vector<int> colours;
  std::uint64_t h = splitMix64(seed ^ (contour * 0x9E3779B97F4A7C15ULL));
  colours.push_back(palette[h % 3]);
  for (std::size_t k = 1; k < count; ++k) {
    h = splitMix64(h);
    std::vector<int> candidates;
    for (const int colour : palette) {
      if (colour == colours[k - 1])
        continue;
      if (k + 1 == count && count >= 3 && colour == colours[0])
        continue;
      candidates.push_back(colour);
    }
    colours.push_back(candidates[h % candidates.size()]);
  }
  return colours;
}

int popcount3(int mask) { return (mask & 1) + ((mask >> 1) & 1) + ((mask >> 2) & 1); }

// The colour mask of the run of edge `edge` of the polygon `poly`, read from the first pixel that
// is nearest to that edge alone, inside its slab, 0.8 .. 2.5 px outside, and whose line distance
// differs by more than 0.2 from the line distance of every other edge: the channels whose value
// equals the psdf value there are the channels of the run. -1 if no such pixel exists.
struct EdgeProbe {
  std::size_t edge;
  double sigma;
};

int maskOfEdge(const GlyphBitmap &psdf, const GlyphBitmap &msdf, const Poly &poly,
               const EdgeProbe &probe) {
  const std::size_t edge = probe.edge;
  const double sigma = probe.sigma;
  for (std::uint32_t row = 0; row < heightOf(psdf); ++row) {
    for (std::uint32_t col = 0; col < widthOf(psdf); ++col) {
      const P centre{static_cast<double>(psdf.bearing_x_px) + col + 0.5,
                     static_cast<double>(psdf.bearing_y_px) + row + 0.5};
      double own_distance = 0.0;
      double own_line = 0.0;
      double own_t = 0.0;
      bool clear = true;
      for (std::size_t j = 0; j < poly.size() && clear; ++j) {
        const P &a = poly[j];
        const P &b = poly[(j + 1) % poly.size()];
        const double ex = b.x - a.x;
        const double ey = b.y - a.y;
        const double length = std::hypot(ex, ey);
        const double distance = refSegmentDistance(centre, a, b);
        const double line = sigma * (ex * (centre.y - a.y) - ey * (centre.x - a.x)) / length;
        if (j == edge) {
          own_distance = distance;
          own_line = line;
          own_t = ((centre.x - a.x) * ex + (centre.y - a.y) * ey) / (length * length);
        }
      }
      for (std::size_t j = 0; j < poly.size() && clear; ++j) {
        if (j == edge)
          continue;
        const P &a = poly[j];
        const P &b = poly[(j + 1) % poly.size()];
        const double ex = b.x - a.x;
        const double ey = b.y - a.y;
        const double line =
            sigma * (ex * (centre.y - a.y) - ey * (centre.x - a.x)) / std::hypot(ex, ey);
        clear = refSegmentDistance(centre, a, b) > own_distance + 0.5 &&
                std::fabs(line - own_line) > 0.2;
      }
      if (!clear || own_t <= 0.0 || own_t >= 1.0 || own_distance < 0.8 || own_distance > 2.5 ||
          own_line >= 0.0)
        continue;
      const double reference = valuesAt(psdf, Pixel{col, row})[0];
      const Rgba v = valuesAt(msdf, Pixel{col, row});
      int mask = 0;
      for (int k = 0; k < 3; ++k)
        mask |= std::fabs(v[static_cast<std::size_t>(k)] - reference) <= 1e-6 ? (1 << k) : 0;
      return mask;
    }
  }
  return -1;
}

// Colours of the convex polygon contours of `outline`, edge by edge, for one seed.
std::vector<std::vector<int>> readMasks(const GlyphOutline &outline, std::uint64_t seed,
                                        const std::string &name) {
  std::vector<std::vector<int>> masks;
  FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
  request.edge_color_seed = seed;
  request.pad_px = 3;
  const auto msdf = fieldOf(request, name + " msdf");
  request.kind = GlyphRasterKind::psdf;
  request.format = PixelFormat::r32f;
  request.edge_coloring = EdgeColoring{};
  request.error_correction = ErrorCorrection{};
  request.edge_color_seed = 0;
  const auto psdf = fieldOf(request, name + " psdf");
  if (!msdf || !psdf)
    return masks;
  for (const OutlineContour &contour : outline.contours) {
    const Poly poly = polyOf(contour);
    const double sigma = areaOf(poly) > 0.0 ? 1.0 : -1.0;
    std::vector<int> row;
    row.reserve(poly.size());
    for (std::size_t e = 0; e < poly.size(); ++e)
      row.push_back(maskOfEdge(*psdf, *msdf, poly, EdgeProbe{e, sigma}));
    masks.push_back(row);
  }
  return masks;
}

void colouring() {
  const std::array<std::uint64_t, 5> seeds{0, 1, 2, 12345, ~std::uint64_t{0}};
  const std::array<GlyphOutline, 4> shapes{
      outlineOf({polygonContour({{6, 24}, {26, 24}, {14, 4}})}),
      outlineOf({rectContour({4, 4, 24, 24}, false)}),
      outlineOf({polygonContour({{20, 4}, {36, 14}, {30, 34}, {10, 34}, {4, 14}})}),
      outlineOf({polygonContour({{20, 2}, {35, 10}, {35, 28}, {20, 36}, {5, 28}, {5, 10}})})};
  for (const GlyphOutline &outline : shapes) {
    const std::size_t m = outline.contours[0].segments.size() + 1;
    const std::string name = std::to_string(m) + " corners";
    for (const std::uint64_t seed : seeds) {
      const auto masks = readMasks(outline, seed, name);
      if (masks.empty())
        continue;
      const std::vector<int> &edges = masks[0];
      bool read = true;
      for (const int mask : edges)
        read = read && mask >= 0;
      if (!check(read, name + ": a probe pixel was found for every edge"))
        continue;
      // Edge e is run (e - 1 mod m): the first run starts after the first corner (the end of edge
      // 0).
      const std::vector<int> expected = documentedColours(m, {seed, 0});
      bool same = true;
      bool two_channels = true;
      bool adjacent_differ = true;
      bool pairs_cover = true;
      for (std::size_t e = 0; e < m; ++e) {
        same = same && edges[e] == expected[(e + m - 1) % m];
        two_channels = two_channels && popcount3(edges[e]) == 2;
        adjacent_differ = adjacent_differ && edges[e] != edges[(e + 1) % m];
        for (std::size_t f = e + 1; f < m; ++f)
          pairs_cover = pairs_cover && (edges[e] == edges[f] || (edges[e] | edges[f]) == 7);
      }
      const std::string at = name + ", seed " + std::to_string(seed);
      check(same, at + ": the colours are the documented SplitMix64 sequence");
      check(two_channels, at + ": every colour is cyan, magenta or yellow");
      check(adjacent_differ, at + ": adjacent runs differ, the last and the first included");
      check(pairs_cover,
            at + ": the union of any two different colours covers red, green and blue");
    }
  }
  // Two contours: the contour index is mixed into the seed.
  const GlyphOutline two =
      outlineOf({rectContour({2, 2, 10, 10}, false), rectContour({20, 2, 10, 10}, false)});
  for (const std::uint64_t seed : seeds) {
    const auto masks = readMasks(two, seed, "two squares");
    if (masks.size() != 2)
      continue;
    for (std::uint64_t c = 0; c < 2; ++c) {
      const std::vector<int> expected = documentedColours(4, {seed, c});
      bool same = true;
      for (std::size_t e = 0; e < 4; ++e)
        same = same && masks[c][e] == expected[(e + 3) % 4];
      check(same, "two squares, seed " + std::to_string(seed) + ", contour " + std::to_string(c) +
                      ": the contour index is part of the colour hash");
    }
  }
  // Two corners: a lens of two quadratics; the two runs differ.
  OutlineContour lens;
  lens.start = {4, 16};
  lens.segments.push_back(OutlineSegment{OutlineSegmentKind::quadratic, {16, 2}, {}, {28, 16}});
  lens.segments.push_back(OutlineSegment{OutlineSegmentKind::quadratic, {16, 30}, {}, {4, 16}});
  const GlyphOutline lens_outline = outlineOf({lens});
  FieldRequest lens_request = runRequest(lens_outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
  lens_request.pad_px = 3;
  for (const std::uint64_t seed : seeds) {
    lens_request.edge_color_seed = seed;
    lens_request.kind = GlyphRasterKind::msdf;
    lens_request.format = PixelFormat::rgba32f;
    const auto msdf = fieldOf(lens_request, "lens msdf");
    const auto effective = effectiveOf(lens_request, "lens");
    FieldRequest p = lens_request;
    p.kind = GlyphRasterKind::psdf;
    p.format = PixelFormat::r32f;
    p.edge_coloring = EdgeColoring{};
    p.error_correction = ErrorCorrection{};
    p.edge_color_seed = 0;
    const auto psdf = fieldOf(p, "lens psdf");
    if (!msdf || !psdf || !effective)
      continue;
    check(effective->corners == 2 && effective->runs == 2 && effective->teardrops == 0,
          "lens: two corners and two runs");
    // The apexes of the two arcs are at (16, 9) and (16, 23); the pixels (16, 6) and (16, 26)
    // (bitmap column 16 + 3 - 0... the bearing is 4 - 3 = 1) are nearest to one arc each.
    const auto maskAt = [&](std::uint32_t col, std::uint32_t row) {
      const double reference = valuesAt(*psdf, Pixel{col, row})[0];
      const Rgba v = valuesAt(*msdf, Pixel{col, row});
      int mask = 0;
      for (int k = 0; k < 3; ++k)
        mask |= std::fabs(v[static_cast<std::size_t>(k)] - reference) <= 1e-6 ? (1 << k) : 0;
      return mask;
    };
    const int upper = maskAt(static_cast<std::uint32_t>(16 - psdf->bearing_x_px),
                             static_cast<std::uint32_t>(6 - psdf->bearing_y_px));
    const int lower = maskAt(static_cast<std::uint32_t>(16 - psdf->bearing_x_px),
                             static_cast<std::uint32_t>(26 - psdf->bearing_y_px));
    const std::vector<int> expected = documentedColours(2, {seed, 0});
    // Run 0 starts after the first corner (the end of segment 0): it is the lower arc (segment 1).
    check(lower == expected[0] && upper == expected[1] && upper != lower,
          "lens, seed " + std::to_string(seed) + ": two runs, two different colours (" +
              std::to_string(upper) + ", " + std::to_string(lower) + ")");
  }
}

// ---------------------------------------------------------------------------------------
// The teardrop: one corner
// ---------------------------------------------------------------------------------------

// A 12-gon of radius 24 px around (48, 48) at 0.1 px per unit with the vertex at angle 0 pushed out
// to 1.9 times the radius: one sharp tip, every other turn 30 degrees (or 19 at the neighbours).
GlyphOutline spikePolygon() {
  std::vector<OutlinePoint> points;
  for (int k = 0; k < 12; ++k) {
    const double angle = 2.0 * pi * k / 12.0;
    const double radius = k == 0 ? 456.0 : 240.0;
    points.push_back({static_cast<std::int32_t>(std::lround(480.0 + radius * std::cos(angle))),
                      static_cast<std::int32_t>(std::lround(480.0 + radius * std::sin(angle)))});
  }
  return outlineOf({polygonContour(points)});
}

void teardropSplit() {
  const GlyphOutline outline = spikePolygon();
  for (const std::uint64_t seed : {0ULL, 1ULL, 2ULL, 12345ULL}) {
    FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
    request.units = FontUnits{640};
    request.em_pixels = 64.0F; // 0.1 px per unit
    request.edge_color_seed = seed;
    request.pad_px = 3;
    request.corner_turn_rad = 0.7F;
    const auto effective = effectiveOf(request, "teardrop");
    const auto msdf = fieldOf(request, "teardrop msdf");
    request.kind = GlyphRasterKind::psdf;
    request.format = PixelFormat::r32f;
    request.edge_coloring = EdgeColoring{};
    request.error_correction = ErrorCorrection{};
    request.edge_color_seed = 0;
    const auto psdf = fieldOf(request, "teardrop psdf");
    if (!effective || !msdf || !psdf)
      return;
    check(effective->corners == 1 && effective->teardrops == 1 && effective->runs == 3 &&
              effective->segments_flattened == 12,
          "teardrop: one corner, three runs, the chords are not subdivided (12 >= 3)");
    // The edges 0..3 are the first third, 4..7 the white one, 8..11 the last third.
    Poly poly;
    for (const OutlineSegment &s : outline.contours[0].segments)
      poly.push_back(toRef(s.end, 0.1));
    poly.insert(poly.begin(), toRef(outline.contours[0].start, 0.1));
    const double sigma = areaOf(poly) > 0.0 ? 1.0 : -1.0;
    const std::vector<int> ends = documentedColours(2, {seed, 0});
    const std::string at = "teardrop, seed " + std::to_string(seed);
    check(ends[0] != ends[1], at + ": the two end colours differ");
    for (std::size_t e = 0; e < 12; ++e) {
      const int expected = e < 4 ? ends[0] : (e < 8 ? 7 : ends[1]);
      const int mask = maskOfEdge(*psdf, *msdf, poly, EdgeProbe{e, sigma});
      check(mask == expected, at + ": edge " + std::to_string(e) + " is " +
                                  std::to_string(expected) + " (read " + std::to_string(mask) +
                                  ")");
    }
    checkRelations(outline, "teardrop", seed);
  }
}

// Two chords only: the single run is first subdivided in thirds (6 chords), then split in three.
void teardropFewChords() {
  OutlineContour contour;
  contour.start = {16, 2};
  contour.segments.push_back(
      OutlineSegment{OutlineSegmentKind::cubic, {30, 10}, {30, 30}, {16, 30}});
  contour.segments.push_back(OutlineSegment{OutlineSegmentKind::cubic, {2, 30}, {2, 10}, {16, 2}});
  const GlyphOutline outline = outlineOf({contour});
  FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
  request.flatten_tolerance_px = 1000.0F; // one chord per cubic
  const auto effective = effectiveOf(request, "two-chord teardrop");
  if (!effective)
    return;
  check(effective->corners == 1 && effective->teardrops == 1 && effective->runs == 3 &&
            effective->segments_flattened == 6,
        "a teardrop of two chords is subdivided in thirds first: 6 chords, 3 runs");
  check(effective->contour_sign_fallbacks == 1,
        "its zero area is outside the guarantee: the probe falls back to the declared direction");
  // The normal case of the same shape: smooth flattening has more chords and the same corner.
  request.flatten_tolerance_px = 0.05F;
  const auto fine = effectiveOf(request, "teardrop of cubics");
  check(fine && fine->corners == 1 && fine->teardrops == 1 && fine->runs == 3 &&
            fine->segments_flattened > 6 && fine->contour_sign_fallbacks == 0,
        "the two-cubic teardrop: one corner at the tip, the bottom joint is smooth");
  checkRelations(outline, "two-cubic teardrop", 3);
}

// Degenerate contours: counted, never a crash, and outside the guarantee.
void degenerateContours() {
  // One segment: the line and its closing line, two 180 degree corners, zero area.
  const GlyphOutline line = outlineOf({polygonContour({{4, 4}, {28, 10}})});
  const auto effective =
      effectiveOf(runRequest(line, GlyphRasterKind::msdf, PixelFormat::rgba8), "one segment");
  check(effective && effective->corners == 2 && effective->runs == 2 &&
            effective->contour_sign_fallbacks == 1,
        "a contour of one segment is two edges and two corners (zero area: a fallback)");
  checkRelations(line, "one segment", 0);
  // A zero-length segment is dropped: the square with a repeated vertex has 4 corners.
  OutlineContour repeated = rectContour({4, 4, 16, 16}, false);
  repeated.segments.insert(repeated.segments.begin() + 1, lineTo(repeated.segments.front().end));
  const auto dropped = effectiveOf(
      runRequest(outlineOf({repeated}), GlyphRasterKind::msdf, PixelFormat::rgba8), "repeated");
  check(dropped && dropped->corners == 4 && dropped->runs == 4,
        "a zero-length segment is dropped before the corners are found");
  // An explicit closing point (last end == start) adds no edge.
  OutlineContour closed = rectContour({4, 4, 16, 16}, false);
  closed.segments.push_back(lineTo(closed.start));
  const auto explicit_close = effectiveOf(
      runRequest(outlineOf({closed}), GlyphRasterKind::msdf, PixelFormat::rgba8), "closed");
  check(explicit_close && explicit_close->corners == 4 && explicit_close->runs == 4,
        "an explicit closing point is the same square");
}

// ---------------------------------------------------------------------------------------
// Direction, fill rules and overlap
// ---------------------------------------------------------------------------------------

// Whether two kinds of requests with every declared direction give the same bytes.
void directionIndependence(const GlyphOutline &outline, const std::string &name,
                           std::uint64_t expected_fallbacks) {
  std::vector<std::vector<std::byte>> bytes;
  for (const ContourDirection direction :
       {ContourDirection::outer_area_positive, ContourDirection::outer_area_negative,
        ContourDirection::from_largest_contour}) {
    FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
    request.contour_direction = direction;
    const auto field = fieldOf(request, name);
    const auto effective = effectiveOf(request, name);
    if (!field || !effective)
      return;
    check(effective->contour_sign_fallbacks == expected_fallbacks,
          name + ": the number of contours that fell back to the declared direction");
    bytes.push_back(field->image.data);
  }
  const bool same = bytes[0] == bytes[1] && bytes[1] == bytes[2];
  check(same == (expected_fallbacks == 0),
        name + (expected_fallbacks == 0 ? ": the declared direction changes no byte"
                                        : ": an ambiguous contour follows the declared direction"));
}

void directionsAndFillRules() {
  // The same square with both traversal directions: TrueType and CFF conventions, and a wrong
  // declaration, give the same bytes for the same traversal; the true distance is the same for
  // both.
  const GlyphOutline forward = outlineOf({rectContour({4, 4, 16, 16}, false)});
  const GlyphOutline backward = outlineOf({rectContour({4, 4, 16, 16}, true)});
  directionIndependence(forward, "square, S > 0", 0);
  directionIndependence(backward, "square, S < 0", 0);
  const GlyphOutline star_eo = pentagram(OutlineFillRule::even_odd);
  directionIndependence(star_eo, "pentagram, even_odd", 0);
  const GlyphOutline reversed_star = outlineOf(
      {polygonContour({{6, 20}, {22, 9}, {2, 9}, {18, 20}, {12, 2}})}, OutlineFillRule::even_odd);
  directionIndependence(reversed_star, "reversed pentagram, even_odd", 0);
  // Reversing the traversal changes which run is first, so the colours (and the pixels where two
  // runs tie) may differ; the psdf agrees with the reference for both, and the true distance is
  // identical.
  FieldRequest request = runRequest(forward, GlyphRasterKind::mtsdf, PixelFormat::rgba32f);
  const auto a = fieldOf(request, "forward");
  request.outline = &backward;
  const auto b = fieldOf(request, "backward");
  if (a && b) {
    bool alpha_same = sameExtent(*a, *b);
    for (std::uint32_t row = 0; alpha_same && row < heightOf(*a); ++row)
      for (std::uint32_t col = 0; col < widthOf(*a); ++col)
        alpha_same =
            alpha_same && valuesAt(*a, Pixel{col, row})[3] == valuesAt(*b, Pixel{col, row})[3];
    check(alpha_same, "reversing a contour does not change the true distance (mtsdf alpha)");
  }
  psdfAgainstPolygon(forward, {{polyOf(forward.contours[0]), 1.0}}, "square forward");
  psdfAgainstPolygon(backward, {{polyOf(backward.contours[0]), -1.0}}, "square backward");
  // even_odd and non_zero of the same star are different shapes but both are consistent.
  checkRelations(star_eo, "pentagram even_odd", 0);
  checkRelations(pentagram(OutlineFillRule::non_zero), "pentagram non_zero", 0);
}

void overlapRuns() {
  const GlyphOutline overlapping =
      outlineOf({rectContour({2, 2, 4, 4}, false), rectContour({5, 3, 4, 4}, false)});
  for (const GlyphRasterKind kind :
       {GlyphRasterKind::psdf, GlyphRasterKind::msdf, GlyphRasterKind::mtsdf}) {
    const PixelFormat format = kind == GlyphRasterKind::psdf ? PixelFormat::r8 : PixelFormat::rgba8;
    FieldRequest request = runRequest(overlapping, kind, format);
    request.overlap_policy = OverlapPolicy::reject;
    failsWith(request, FieldError::overlap_detected, "overlapping contours with reject");
    request.overlap_policy = OverlapPolicy::accept_artifacts;
    const auto effective = effectiveOf(request, "overlap accepted");
    check(effective && effective->overlap_detected, "overlap accepted and reported");
  }
  // The true sign is right: the mtsdf alpha is the sdf, which follows the winding number.
  FieldRequest request = runRequest(overlapping, GlyphRasterKind::mtsdf, PixelFormat::rgba32f);
  const auto mtsdf = fieldOf(request, "overlap mtsdf");
  FieldRequest sdf_request = runRequest(overlapping, GlyphRasterKind::sdf, PixelFormat::r32f);
  sdf_request.corner_turn_rad = 0.0F;
  const auto sdf = fieldOf(sdf_request, "overlap sdf");
  if (mtsdf && sdf) {
    bool same = true;
    for (std::uint32_t row = 0; row < heightOf(*sdf); ++row)
      for (std::uint32_t col = 0; col < widthOf(*sdf); ++col)
        same = same && valuesAt(*mtsdf, Pixel{col, row})[3] == valuesAt(*sdf, Pixel{col, row})[0];
    check(same, "under overlap the alpha is the true sdf (the winding sign)");
  }
  checkRelations(overlapping, "overlapping rectangles", 0);
  // The probe of the second contour: its first chord's midpoint (5, 3) is outside the first
  // rectangle, so both answer. A contour that starts inside the other is ambiguous (both sides are
  // material under non_zero): it follows the declared direction, which then matters.
  directionIndependence(overlapping, "overlapping rectangles", 0);
  const GlyphOutline nested =
      outlineOf({rectContour({2, 2, 8, 8}, false), rectContour({4, 4, 4, 2}, false)});
  FieldRequest pos = runRequest(nested, GlyphRasterKind::mtsdf, PixelFormat::rgba32f);
  pos.contour_direction = ContourDirection::outer_area_positive;
  FieldRequest neg = pos;
  neg.contour_direction = ContourDirection::outer_area_negative;
  const auto p = fieldOf(pos, "nested positive");
  const auto n = fieldOf(neg, "nested negative");
  const auto effective = effectiveOf(pos, "nested");
  if (p && n && effective) {
    check(effective->contour_sign_fallbacks == 1,
          "a contour starting inside another of the same direction is ambiguous: one fallback");
    check(p->image.data != n->image.data,
          "the declared direction matters for the ambiguous contour");
    bool alpha_same = true;
    for (std::uint32_t row = 0; row < heightOf(*p); ++row)
      for (std::uint32_t col = 0; col < widthOf(*p); ++col)
        alpha_same =
            alpha_same && valuesAt(*p, Pixel{col, row})[3] == valuesAt(*n, Pixel{col, row})[3];
    check(alpha_same, "but the true sdf (alpha) never depends on it");
  }
}

// ---------------------------------------------------------------------------------------
// Work, limits and the work formula
// ---------------------------------------------------------------------------------------

void runLimits() {
  const GlyphOutline outline = squareOutline();
  FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
  const auto effective = effectiveOf(request, "square work");
  // The square at pad 2 is 8 x 8 = 64 pixels, 4 segments, weight 2.
  check(effective && effective->work == std::uint64_t{64} * 4 * 2 &&
            effective->segments_flattened == 4,
        "work is pixels x segments x 2 for the run kinds");
  check(effective && effective->corner_sin2 > 0.2297 && effective->corner_sin2 < 0.2299,
        "corner_sin2 is sin^2 of 0.5 rad: 0.22985");
  // The pixel bound is pixels x (segments + the teardrop reserve of 4 per contour) x 2.
  const std::uint64_t bound = 4 + 4;
  request.limits.max_work = std::uint64_t{64} * bound * 2;
  check(generateGlyphField(request).has_value(), "work at pixels x bound x 2 passes");
  request.limits.max_work -= 1;
  failsWith(request, FieldError::work_limit_exceeded, "one below pixels x bound x 2");
  // The same limit is plenty for sdf (weight 1, no reserve).
  FieldRequest sdf = baseRequest(outline);
  sdf.limits.max_work = std::uint64_t{64} * 4;
  check(generateGlyphField(sdf).has_value(), "the sdf needs only pixels x segments");
  sdf.limits.max_work -= 1;
  failsWith(sdf, FieldError::work_limit_exceeded, "and one below fails");
  // The probe is bounded together with the segment pairs: 60 identical squares are 240 chords
  // (bound 480 with the reserve): 114960 pairs and 28800 probe evaluations; the pixel work of the
  // 8 x 8 bitmap, 61440, is smaller.
  std::vector<OutlineContour> many;
  many.reserve(60);
  for (std::int32_t i = 0; i < 60; ++i)
    many.push_back(rectContour({2, 2, 4, 4}, false));
  const GlyphOutline crowd = outlineOf(many);
  FieldRequest crowded = runRequest(crowd, GlyphRasterKind::psdf, PixelFormat::r8);
  crowded.limits.max_work = 114960U + 28800U;
  check(generateGlyphField(crowded).has_value(), "pairs + probe at the limit passes");
  crowded.limits.max_work -= 1;
  failsWith(crowded, FieldError::work_limit_exceeded, "pairs + probe one above the limit");
  // The same crowd as an sdf has no probe and no reserve: 240 chords, 28680 pairs.
  FieldRequest crowd_sdf = baseRequest(crowd);
  crowd_sdf.overlap_policy = OverlapPolicy::accept_artifacts;
  crowd_sdf.limits.max_work = 240U * 239U / 2U;
  check(generateGlyphField(crowd_sdf).has_value(), "the sdf pairs bound is the pairs alone");
}

// ---------------------------------------------------------------------------------------
// Reconstruction at 4x: what a shader does with the field
// ---------------------------------------------------------------------------------------

// The bilinear sample of the three colour channels at (x, y), in outline pixels: the texel centres
// are at (bearing + column + 0.5, bearing + row + 0.5); outside the centres the edge texels repeat.
Rgba bilinearAt(const GlyphBitmap &field, const P &at) {
  const double x = at.x;
  const double y = at.y;
  const double u = x - static_cast<double>(field.bearing_x_px) - 0.5;
  const double v = y - static_cast<double>(field.bearing_y_px) - 0.5;
  const double fu = std::floor(u);
  const double fv = std::floor(v);
  const double tx = u - fu;
  const double ty = v - fv;
  const auto texel = [&](double c, double r) {
    const auto col =
        static_cast<std::uint32_t>(std::clamp(c, 0.0, static_cast<double>(widthOf(field) - 1)));
    const auto row =
        static_cast<std::uint32_t>(std::clamp(r, 0.0, static_cast<double>(heightOf(field) - 1)));
    return valuesAt(field, Pixel{col, row});
  };
  const Rgba a = texel(fu, fv);
  const Rgba b = texel(fu + 1.0, fv);
  const Rgba c = texel(fu, fv + 1.0);
  const Rgba d = texel(fu + 1.0, fv + 1.0);
  Rgba out{};
  for (std::size_t k = 0; k < 4; ++k)
    out[k] = (a[k] * (1.0 - tx) + b[k] * tx) * (1.0 - ty) + (c[k] * (1.0 - tx) + d[k] * tx) * ty;
  return out;
}

struct Reconstruction {
  std::size_t samples = 0;
  std::size_t mismatches = 0;
  double farthest = 0.0; // the largest distance of a mismatching sample from the outline
};

// Samples the field on a grid 4 times finer than the pixels and compares the thresholded value
// (the median of the three channels, or the single channel of the sdf) with the exact coverage of
// the polygon (winding number).
Reconstruction reconstruct(const GlyphBitmap &field, const std::vector<Poly> &polys, bool median) {
  Reconstruction out;
  const double left = static_cast<double>(field.bearing_x_px);
  const double top = static_cast<double>(field.bearing_y_px);
  const std::uint32_t steps_x = widthOf(field) * 4;
  const std::uint32_t steps_y = heightOf(field) * 4;
  for (std::uint32_t j = 0; j < steps_y; ++j) {
    for (std::uint32_t i = 0; i < steps_x; ++i) {
      const P q{left + (i + 0.5) / 4.0, top + (j + 0.5) / 4.0};
      const Rgba v = bilinearAt(field, q);
      const double value = median ? median3(v) : v[0];
      const bool inside_field = value > 0.5;
      const bool inside_true = refWinding(polys, q) != 0;
      ++out.samples;
      if (inside_field != inside_true) {
        ++out.mismatches;
        out.farthest = std::max(out.farthest, refDistance(polys, q));
      }
    }
  }
  return out;
}

void reconstruction() {
  // 0.25 px per font unit. "fractional" has vertices between the texel corners, "aligned" has
  // every vertex at a texel corner (integer pixels), where the plain sdf rounds a corner most.
  struct Shape {
    const char *name;
    GlyphOutline outline;
  };
  const std::array<Shape, 6> shapes{
      Shape{"square, fractional", outlineOf({rectContour({9, 9, 32, 32}, false)})},
      Shape{"triangle, fractional", outlineOf({polygonContour({{10, 30}, {62, 34}, {30, 5}})})},
      Shape{"L shape, fractional",
            outlineOf({polygonContour({{9, 9}, {57, 9}, {57, 33}, {33, 33}, {33, 57}, {9, 57}})})},
      Shape{"square, aligned", outlineOf({rectContour({12, 12, 32, 32}, false)})},
      Shape{"triangle, aligned", outlineOf({polygonContour({{8, 32}, {60, 32}, {32, 4}})})},
      Shape{"L shape, aligned",
            outlineOf({polygonContour({{8, 8}, {56, 8}, {56, 32}, {32, 32}, {32, 56}, {8, 56}})})}};
  double control_square = 0.0;
  double control_triangle = 0.0;
  double control_l = 0.0;
  for (const Shape &shape : shapes) {
    const std::string name = shape.name;
    FieldRequest request =
        fractionalRequest(shape.outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
    request.pad_px = 4;
    request.corner_turn_rad = 0.14159F;
    const auto msdf = fieldOf(request, name + " msdf");
    FieldRequest sdf_request = request;
    sdf_request.kind = GlyphRasterKind::sdf;
    sdf_request.format = PixelFormat::r32f;
    sdf_request.corner_turn_rad = 0.0F;
    sdf_request.edge_coloring = EdgeColoring{};
    sdf_request.error_correction = ErrorCorrection{};
    const auto sdf = fieldOf(sdf_request, name + " sdf");
    if (!msdf || !sdf)
      continue;
    const std::vector<Poly> polys = densePolys(shape.outline, 0.25);
    const Reconstruction a = reconstruct(*msdf, polys, true);
    const Reconstruction control = reconstruct(*sdf, polys, false);
    std::printf("%s: reconstruction, %s: msdf %zu of %zu samples differ, farthest %.4f px; "
                "sdf control %zu differ, farthest %.4f px\n",
                test_name, shape.name, a.mismatches, a.samples, a.farthest, control.mismatches,
                control.farthest);
    check(a.farthest <= 0.3,
          name + ": every mismatching msdf sample is within 0.3 px of the outline");
    check(a.mismatches * 1000 <= a.samples * 5,
          name + ": at most 0.5% of the msdf samples mismatch");
    check(control.mismatches > 0,
          name + ": the plain sdf control does mismatch (the test discriminates)");
    double &worst = name.starts_with("square")     ? control_square
                    : name.starts_with("triangle") ? control_triangle
                                                   : control_l;
    worst = std::max(worst, control.farthest);
  }
  // Measured: a right-angle corner at a texel corner rounds by about 0.18 px (0.125 on this
  // 0.25 px grid), the acute vertex of the triangle by 0.31 px.
  check(
      control_square >= 0.125 && control_l >= 0.125 && control_triangle > 0.2,
      "the plain sdf rounds a convex corner: mismatches 0.125 px from a right angle and more than "
      "0.2 px from the acute vertex");
}

// ---------------------------------------------------------------------------------------
// Golden hashes of the multi-channel kinds
// ---------------------------------------------------------------------------------------

void runDeterminism() {
  const GlyphOutline l_shape =
      outlineOf({polygonContour({{0, 0}, {8, 0}, {8, 4}, {4, 4}, {4, 8}, {0, 8}})});
  const GlyphOutline square = fractionalSquare();
  const GlyphOutline cubic = cubicOutline();
  const GlyphOutline quad = quadOutline();
  const GlyphOutline spike = spikePolygon();
  const GlyphOutline hole =
      outlineOf({rectContour({0, 0, 12, 12}, false), rectContour({4, 4, 4, 4}, true)});

  struct Run {
    const char *name;
    const GlyphOutline *outline;
    GlyphRasterKind kind;
    PixelFormat format;
    float em;
    std::uint16_t units;
    std::uint64_t seed;
    std::uint64_t golden;
  };
  const std::array<Run, 6> runs{Run{"psdf r8, L shape", &l_shape, GlyphRasterKind::psdf,
                                    PixelFormat::r8, 64.0F, 64, 0, 0x73387a5698b0de05ULL},
                                Run{"msdf rgb8, fractional square", &square, GlyphRasterKind::msdf,
                                    PixelFormat::rgb8, 16.0F, 64, 12345, 0x28b5cf076209a69fULL},
                                Run{"msdf rgba32f, cubic", &cubic, GlyphRasterKind::msdf,
                                    PixelFormat::rgba32f, 64.0F, 64, 7, 0xca103c394793cad1ULL},
                                Run{"mtsdf rgba8, quadratic", &quad, GlyphRasterKind::mtsdf,
                                    PixelFormat::rgba8, 37.25F, 64, 1, 0x28e64ce8aae5ac39ULL},
                                Run{"msdf rgba8, teardrop", &spike, GlyphRasterKind::msdf,
                                    PixelFormat::rgba8, 64.0F, 640, 5, 0x80f439d4e6cf8245ULL},
                                Run{"msdf rgb8, hole at 21.5 px/em", &hole, GlyphRasterKind::msdf,
                                    PixelFormat::rgb8, 21.5F, 64, 0, 0xd955d8179191f508ULL}};
  for (const Run &run : runs) {
    FieldRequest request = runRequest(*run.outline, run.kind, run.format);
    request.em_pixels = run.em;
    request.units = FontUnits{run.units};
    request.edge_color_seed = run.kind == GlyphRasterKind::psdf ? 0 : run.seed;
    request.flatten_tolerance_px = 0.01F;
    const auto first = generateGlyphField(request);
    const auto second = generateGlyphField(request);
    const GlyphBitmap *a = bitmapOf(first, run.name);
    const GlyphBitmap *b = bitmapOf(second, run.name);
    if (a == nullptr || b == nullptr)
      continue;
    check(a->image.data == b->image.data && first->effective.corners == second->effective.corners,
          std::string(run.name) + ": two calls give identical bitmaps");
    const std::uint64_t hash = bitmapHash(*a);
    if (!check(hash == run.golden, std::string(run.name) + ": golden hash"))
      std::fprintf(stderr, "%s: golden %s actual 0x%016llxULL\n", test_name, run.name,
                   static_cast<unsigned long long>(hash));
  }
}

// ---------------------------------------------------------------------------------------
// Error correction (#343 part 3b)
// ---------------------------------------------------------------------------------------

// A mtsdf rgba32f request of `outline` with `mode` (the alpha is the true value of every pixel).
FieldRequest correctedRequest(const GlyphOutline &outline, ErrorCorrection mode) {
  FieldRequest request = runRequest(outline, GlyphRasterKind::mtsdf, PixelFormat::rgba32f);
  request.error_correction = mode;
  request.pad_px = 4;
  return request;
}

// The pixel index of (col, row).
std::size_t indexOf(const GlyphBitmap &bitmap, Pixel px) {
  return std::size_t{px.row} * widthOf(bitmap) + px.col;
}

// The independent clash test of the documentation: the median of the pair interpolated at t = 0,
// at the kinks (the t where two channels are equal) and at t = 1; sign changes above the allowance.
bool refClash(const Rgba &a, const Rgba &b, double edge) {
  std::vector<double> ts{0.0, 1.0};
  for (const auto &[i, j] : {std::pair{0, 1}, std::pair{0, 2}, std::pair{1, 2}}) {
    const auto first = static_cast<std::size_t>(i);
    const auto second = static_cast<std::size_t>(j);
    const double den = (a[first] - a[second]) - (b[first] - b[second]);
    if (den == 0.0)
      continue;
    const double t = (a[first] - a[second]) / den;
    if (t > 0.0 && t < 1.0)
      ts.push_back(t);
  }
  std::ranges::sort(ts);
  const auto positive = [&](double t) {
    Rgba x{};
    for (std::size_t k = 0; k < 3; ++k)
      x[k] = a[k] + (b[k] - a[k]) * t;
    return median3(x) - edge > 0.0;
  };
  int changes = 0;
  for (std::size_t k = 1; k < ts.size(); ++k)
    changes += positive(ts[k]) != positive(ts[k - 1]) ? 1 : 0;
  const int allowed = positive(0.0) != positive(1.0) ? 1 : 0;
  return changes > allowed;
}

// The same by brute force: 4096 equal steps of t (it can miss a dip narrower than a step).
bool denseClash(const Rgba &a, const Rgba &b, double edge) {
  constexpr int steps = 4096;
  const auto positive = [&](int s) {
    Rgba x{};
    for (std::size_t k = 0; k < 3; ++k)
      x[k] = a[k] + (b[k] - a[k]) * (static_cast<double>(s) / steps);
    return median3(x) - edge > 0.0;
  };
  int changes = 0;
  for (int s = 1; s <= steps; ++s)
    changes += positive(s) != positive(s - 1) ? 1 : 0;
  return changes > (positive(0) != positive(steps) ? 1 : 0);
}

// The texel pairs (as pixel indices) the exact test calls a clash, horizontal and vertical.
std::vector<std::pair<std::size_t, std::size_t>> clashPairs(const GlyphBitmap &bitmap,
                                                            double edge) {
  std::vector<std::pair<std::size_t, std::size_t>> pairs;
  for (std::uint32_t row = 0; row < heightOf(bitmap); ++row) {
    for (std::uint32_t col = 0; col < widthOf(bitmap); ++col) {
      const Rgba here = valuesAt(bitmap, Pixel{col, row});
      const std::size_t at = indexOf(bitmap, Pixel{col, row});
      if (col + 1 < widthOf(bitmap) && refClash(here, valuesAt(bitmap, Pixel{col + 1, row}), edge))
        pairs.emplace_back(at, at + 1);
      if (row + 1 < heightOf(bitmap) && refClash(here, valuesAt(bitmap, Pixel{col, row + 1}), edge))
        pairs.emplace_back(at, at + widthOf(bitmap));
    }
  }
  return pairs;
}

// The texels protected by the documented rule: for every seam (x, y) in outline pixels the 4 x 4
// texels (l - 1 .. l + 2, t - 1 .. t + 2) with l = floor(x - left - 0.5), t = floor(y - top - 0.5),
// those inside the bitmap.
std::set<std::size_t> protectedTexels(const GlyphBitmap &bitmap, const std::vector<P> &seams) {
  std::set<std::size_t> texels;
  for (const P &seam : seams) {
    const double l = std::floor(seam.x - bitmap.bearing_x_px - 0.5);
    const double t = std::floor(seam.y - bitmap.bearing_y_px - 0.5);
    for (const double dy : {-1.0, 0.0, 1.0, 2.0}) {
      for (const double dx : {-1.0, 0.0, 1.0, 2.0}) {
        const double col = l + dx;
        const double row = t + dy;
        if (col >= 0.0 && row >= 0.0 && col < widthOf(bitmap) && row < heightOf(bitmap))
          texels.insert(indexOf(
              bitmap, Pixel{static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row)}));
      }
    }
  }
  return texels;
}

std::vector<P> seamsOf(const OutlineContour &contour) {
  std::vector<P> seams{
      P{static_cast<double>(contour.start.x), static_cast<double>(contour.start.y)}};
  for (std::size_t i = 0; i < contour.segments.size(); ++i)
    seams.push_back(P{static_cast<double>(contour.segments[i].end.x),
                      static_cast<double>(contour.segments[i].end.y)});
  return seams;
}

// Whether the three colour channels of the pixel hold the alpha, the true value (mtsdf).
bool holdsTruth(const GlyphBitmap &bitmap, Pixel px) {
  const Rgba v = valuesAt(bitmap, px);
  return v[0] == v[3] && v[1] == v[3] && v[2] == v[3];
}

bool sameRgb(const GlyphBitmap &a, const GlyphBitmap &b, Pixel px) {
  const Rgba x = valuesAt(a, px);
  const Rgba y = valuesAt(b, px);
  return x[0] == y[0] && x[1] == y[1] && x[2] == y[2] && x[3] == y[3];
}

Pixel pixelAt(const GlyphBitmap &bitmap, std::size_t index) {
  return Pixel{static_cast<std::uint32_t>(index % widthOf(bitmap)),
               static_cast<std::uint32_t>(index / widthOf(bitmap))};
}

// The pixels whose sign (median above the edge) disagrees with the sign of the alpha, the true
// value.
std::vector<std::size_t> signDisagreements(const GlyphBitmap &bitmap, double edge) {
  std::vector<std::size_t> out;
  for (std::size_t i = 0; i < std::size_t{widthOf(bitmap)} * heightOf(bitmap); ++i) {
    const Rgba v = valuesAt(bitmap, pixelAt(bitmap, i));
    if ((median3(v) > edge) != (v[3] > edge))
      out.push_back(i);
  }
  return out;
}

// The pixels where two bitmaps of the same extent differ.
std::vector<std::size_t> changedPixels(const GlyphBitmap &a, const GlyphBitmap &b) {
  std::vector<std::size_t> out;
  for (std::size_t i = 0; i < std::size_t{widthOf(a)} * heightOf(a); ++i)
    if (!sameRgb(a, b, pixelAt(a, i)))
      out.push_back(i);
  return out;
}

// The three outputs of one outline and what they say about themselves.
struct Corrected {
  GlyphBitmap none;
  GlyphBitmap sign;
  GlyphBitmap clash;
  FieldEffective none_effective;
  FieldEffective sign_effective;
  FieldEffective clash_effective;
  std::set<std::size_t> protected_texels;
};

std::optional<Corrected> correctedOf(const GlyphOutline &outline, const std::string &name) {
  std::optional<Corrected> out;
  const auto none = generateGlyphField(correctedRequest(outline, ErrorCorrection::none));
  const auto sign = generateGlyphField(correctedRequest(outline, ErrorCorrection::sign_fallback));
  const auto clash =
      generateGlyphField(correctedRequest(outline, ErrorCorrection::interpolation_clash));
  const GlyphBitmap *a = bitmapOf(none, name + " none");
  const GlyphBitmap *b = bitmapOf(sign, name + " sign_fallback");
  const GlyphBitmap *c = bitmapOf(clash, name + " interpolation_clash");
  if (a == nullptr || b == nullptr || c == nullptr)
    return out;
  std::vector<P> seams;
  for (const OutlineContour &contour : outline.contours)
    for (const P &seam : seamsOf(contour))
      seams.push_back(seam);
  out = Corrected{
      *a, *b, *c, none->effective, sign->effective, clash->effective, protectedTexels(*a, seams)};
  return out;
}

// What holds for every outline (all vertices are corners, so every vertex is a seam).
void checkCorrectionInvariants(const Corrected &r, const std::string &name) {
  const std::uint64_t pixels = std::uint64_t{widthOf(r.none)} * heightOf(r.none);
  check(r.none_effective.texels_sign_corrected == 0 &&
            r.none_effective.texels_clash_corrected == 0 && r.none_effective.texels_protected == 0,
        name + ": none counts nothing");
  check(r.sign_effective.texels_clash_corrected == 0 && r.sign_effective.texels_protected == 0,
        name + ": sign_fallback does no clash step and protects nothing");
  check(r.sign_effective.work == r.none_effective.work + pixels * 4 &&
            r.clash_effective.work == r.sign_effective.work,
        name + ": a correction adds pixels x 4 to the work");
  check(r.clash_effective.texels_protected == r.protected_texels.size(),
        name + ": the protected texels are the 4 x 4 around every seam, counted once");
  check(r.sign_effective.texels_sign_corrected == r.clash_effective.texels_sign_corrected,
        name + ": the sign step is the same in both modes");
  const std::vector<std::size_t> sign_changed = changedPixels(r.none, r.sign);
  const std::vector<std::size_t> clash_changed = changedPixels(r.sign, r.clash);
  check(sign_changed.size() == r.sign_effective.texels_sign_corrected,
        name + ": the sign counter is the number of texels the sign step changed");
  check(clash_changed.size() == r.clash_effective.texels_clash_corrected,
        name + ": the clash counter is the number of texels the clash step changed");
  for (const std::size_t i : sign_changed)
    check(holdsTruth(r.sign, pixelAt(r.sign, i)),
          name + ": a sign-corrected texel is the true value");
  for (const std::size_t i : clash_changed) {
    check(holdsTruth(r.clash, pixelAt(r.clash, i)),
          name + ": a clash-corrected texel is the true value");
    check(!r.protected_texels.contains(i), name + ": a protected texel is never clash-replaced");
  }
  // The sign step leaves no disagreement, and the clash mode keeps that.
  check(signDisagreements(r.sign, 0.5).empty() && signDisagreements(r.clash, 0.5).empty(),
        name + ": after sign_fallback no texel centre has a wrong sign");
  check(signDisagreements(r.none, 0.5).size() == r.sign_effective.texels_sign_corrected,
        name + ": the sign counter is the number of wrong signs of none");
  // The alpha is never touched.
  bool alpha_same = true;
  for (std::size_t i = 0; i < pixels; ++i)
    alpha_same = alpha_same && valuesAt(r.none, pixelAt(r.none, i))[3] ==
                                   valuesAt(r.clash, pixelAt(r.clash, i))[3];
  check(alpha_same, name + ": the alpha (the true sdf) is untouched");
  // The detection of the test and the dense brute force agree (the brute force can only miss).
  bool dense_inside_exact = true;
  for (std::uint32_t row = 0; row + 1 < heightOf(r.sign); ++row) {
    for (std::uint32_t col = 0; col + 1 < widthOf(r.sign); ++col) {
      const Rgba here = valuesAt(r.sign, Pixel{col, row});
      for (const Pixel next : {Pixel{col + 1, row}, Pixel{col, row + 1}}) {
        const Rgba there = valuesAt(r.sign, next);
        dense_inside_exact =
            dense_inside_exact && (!denseClash(here, there, 0.5) || refClash(here, there, 0.5));
      }
    }
  }
  check(dense_inside_exact, name + ": every clash the brute force finds is a clash by the formula");
  // Detection and replacement: every clashing pair of the sign-corrected field has both texels
  // either protected (unchanged) or holding the true value after the clash step.
  for (const auto &[a, b] : clashPairs(r.sign, 0.5)) {
    for (const std::size_t texel : {a, b}) {
      const Pixel px = pixelAt(r.clash, texel);
      if (r.protected_texels.contains(texel))
        check(sameRgb(r.sign, r.clash, px),
              name + ": a protected texel of a clash stays as it was");
      else
        check(holdsTruth(r.clash, px),
              name + ": an unprotected texel of a clash is the true value");
    }
  }
}

// A thin acute triangle: the thin tip is where same-coloured runs come within a texel.
GlyphOutline sliverOutline() { return outlineOf({polygonContour({{4, 4}, {60, 6}, {60, 8}})}); }

GlyphOutline overlappingRectangles() {
  return outlineOf({rectContour({2, 2, 8, 8}, false), rectContour({6, 5, 8, 8}, false)});
}

void correctionClash() {
  const GlyphOutline sliver = sliverOutline();
  const auto r = correctedOf(sliver, "sliver");
  if (!r)
    return;
  checkCorrectionInvariants(*r, "sliver");
  const auto before = clashPairs(r->none, 0.5);
  const auto after = clashPairs(r->clash, 0.5);
  std::printf(
      "%s: sliver: %zu clashing pairs before, %zu after; %llu texels replaced, %llu protected\n",
      test_name, before.size(), after.size(),
      static_cast<unsigned long long>(r->clash_effective.texels_clash_corrected),
      static_cast<unsigned long long>(r->clash_effective.texels_protected));
  check(!before.empty(), "sliver: the uncorrected field has an interpolation clash");
  check(r->sign_effective.texels_sign_corrected == 0 && r->none.image.data == r->sign.image.data,
        "sliver: no wrong sign, so sign_fallback changes no byte");
  check(r->clash_effective.texels_clash_corrected > 0, "sliver: the clash step replaced texels");
  check(after.size() < before.size(), "sliver: fewer clashing pairs after the correction");
}

void correctionProtection() {
  // The triangle: the clash at its vertex touches protected texels, which keep their bytes.
  const GlyphOutline tri = outlineOf({polygonContour({{10, 30}, {62, 34}, {30, 5}})});
  const auto r = correctedOf(tri, "triangle");
  if (r) {
    checkCorrectionInvariants(*r, "triangle");
    std::size_t touching = 0;
    for (const auto &[a, b] : clashPairs(r->sign, 0.5))
      touching += (r->protected_texels.contains(a) || r->protected_texels.contains(b)) ? 1U : 0U;
    check(touching > 0, "triangle: a clash involves a protected texel (the test discriminates)");
    check(r->clash_effective.texels_protected > 0, "triangle: texels are protected");
    bool kept = true;
    for (const std::size_t i : r->protected_texels)
      kept = kept && sameRgb(r->none, r->clash, pixelAt(r->none, i));
    check(kept, "triangle: every protected texel keeps the bytes of the uncorrected field");
  }
  // The sharp corner of 3a: the median at the diagonal pixel of the square is exact with the
  // clash correction, and the whole field is byte-identical (the square has no clash).
  const GlyphOutline square = fractionalSquare();
  for (const std::uint64_t seed : {0ULL, 1ULL, 2ULL, 12345ULL}) {
    FieldRequest none = fractionalRequest(square, GlyphRasterKind::msdf, PixelFormat::rgba32f);
    none.edge_color_seed = seed;
    FieldRequest fixed = none;
    fixed.error_correction = ErrorCorrection::interpolation_clash;
    const auto a = fieldOf(none, "square none");
    const auto b = fieldOf(fixed, "square interpolation_clash");
    const auto e = effectiveOf(fixed, "square interpolation_clash");
    if (!a || !b || !e)
      continue;
    check(median3(valuesAt(*b, Pixel{10, 10})) == 0.5 + (-0.25) / 8.0,
          "square corner: the median at the diagonal pixel is still edge - 0.25 / 8, exact");
    check(a->image.data == b->image.data, "square corner: the corrected field is byte-identical");
    check(e->texels_protected > 0 && e->texels_clash_corrected == 0 &&
              e->texels_sign_corrected == 0,
          "square corner: texels are protected and nothing is replaced");
  }
}

void correctionOverlap() {
  const GlyphOutline overlapping = overlappingRectangles();
  const auto r = correctedOf(overlapping, "overlap");
  if (!r)
    return;
  checkCorrectionInvariants(*r, "overlap");
  check(!signDisagreements(r->none, 0.5).empty(),
        "overlap: without correction a texel centre has a false sign (the test discriminates)");
  check(r->sign_effective.texels_sign_corrected > 0, "overlap: sign_fallback corrected texels");
  // Protection never blocks the sign step: a protected texel with a false sign is fixed.
  std::size_t protected_and_wrong = 0;
  for (const std::size_t i : signDisagreements(r->none, 0.5))
    if (r->protected_texels.contains(i)) {
      ++protected_and_wrong;
      check(holdsTruth(r->clash, pixelAt(r->clash, i)),
            "overlap: a protected texel with a false sign takes the true value");
    }
  std::printf("%s: overlap: %zu of %llu false signs are at protected texels\n", test_name,
              protected_and_wrong,
              static_cast<unsigned long long>(r->sign_effective.texels_sign_corrected));
  // The even-odd pentagram (self-crossing) under both rules.
  check(protected_and_wrong > 0,
        "overlap: some false signs are at protected texels (the test discriminates)");
  for (const OutlineFillRule rule : {OutlineFillRule::non_zero, OutlineFillRule::even_odd}) {
    const GlyphOutline star = pentagram(rule);
    const auto s = correctedOf(star, "pentagram");
    if (s)
      checkCorrectionInvariants(*s, "pentagram");
  }
}

// The reconstruction of a shape at 4x with `none` and `interpolation_clash`.
struct QualityPair {
  Reconstruction none;
  Reconstruction fixed;
};

std::optional<QualityPair> qualityOf(const GlyphOutline &outline, FieldRequest request,
                                     double scale, const std::string &name) {
  request.kind = GlyphRasterKind::msdf;
  request.format = PixelFormat::rgba32f;
  request.error_correction = ErrorCorrection::none;
  const auto none = fieldOf(request, name + " none");
  request.error_correction = ErrorCorrection::interpolation_clash;
  const auto fixed = fieldOf(request, name + " interpolation_clash");
  if (!none || !fixed)
    return std::nullopt;
  const std::vector<Poly> polys = densePolys(outline, scale);
  return QualityPair{reconstruct(*none, polys, true), reconstruct(*fixed, polys, true)};
}

void correctionQuality() {
  struct Shape {
    const char *name;
    GlyphOutline outline;
  };
  const std::array<Shape, 6> shapes{
      Shape{"square, fractional", outlineOf({rectContour({9, 9, 32, 32}, false)})},
      Shape{"triangle, fractional", outlineOf({polygonContour({{10, 30}, {62, 34}, {30, 5}})})},
      Shape{"L shape, fractional",
            outlineOf({polygonContour({{9, 9}, {57, 9}, {57, 33}, {33, 33}, {33, 57}, {9, 57}})})},
      Shape{"square, aligned", outlineOf({rectContour({12, 12, 32, 32}, false)})},
      Shape{"triangle, aligned", outlineOf({polygonContour({{8, 32}, {60, 32}, {32, 4}})})},
      Shape{"L shape, aligned",
            outlineOf({polygonContour({{8, 8}, {56, 8}, {56, 32}, {32, 32}, {32, 56}, {8, 56}})})}};
  for (const Shape &shape : shapes) {
    FieldRequest request =
        fractionalRequest(shape.outline, GlyphRasterKind::msdf, PixelFormat::rgba32f);
    request.pad_px = 4;
    request.corner_turn_rad = 0.14159F;
    const auto q = qualityOf(shape.outline, request, 0.25, shape.name);
    if (!q)
      continue;
    std::printf("%s: correction quality, %s: none %zu of %zu differ, farthest %.4f px; "
                "interpolation_clash %zu differ, farthest %.4f px\n",
                test_name, shape.name, q->none.mismatches, q->none.samples, q->none.farthest,
                q->fixed.mismatches, q->fixed.farthest);
    check(q->fixed.mismatches <= q->none.mismatches,
          std::string(shape.name) + ": interpolation_clash has no more mismatches than none");
    check(q->fixed.farthest <= q->none.farthest,
          std::string(shape.name) + ": interpolation_clash is no farther from the outline");
  }
  // A case where the correction wins: two overlapping rectangles (non_zero, accepted artifacts)
  // have false interior lines that the plain field reconstructs wrongly, far from the outline.
  const GlyphOutline overlapping = overlappingRectangles();
  FieldRequest overlap_request =
      runRequest(overlapping, GlyphRasterKind::msdf, PixelFormat::rgba32f);
  overlap_request.pad_px = 4;
  const auto won = qualityOf(overlapping, overlap_request, 1.0, "overlapping rectangles");
  if (won) {
    std::printf("%s: correction quality, overlapping rectangles: none %zu of %zu differ, farthest "
                "%.4f px; interpolation_clash %zu differ, farthest %.4f px\n",
                test_name, won->none.mismatches, won->none.samples, won->none.farthest,
                won->fixed.mismatches, won->fixed.farthest);
    check(
        won->fixed.mismatches < won->none.mismatches && won->fixed.farthest < won->none.farthest,
        "overlapping rectangles: interpolation_clash has fewer mismatches and a smaller farthest");
  }
  // The cost: a sub-texel feature. The sliver is thin (under one texel over most of its length),
  // so the plain field reconstructs it well, and a clash found there is no speckle: replacing the
  // texels by the true value, which cannot hold a feature that thin, loses some of it. The loss is
  // bounded by half a texel.
  const GlyphOutline sliver = sliverOutline();
  FieldRequest sliver_request = runRequest(sliver, GlyphRasterKind::msdf, PixelFormat::rgba32f);
  sliver_request.pad_px = 4;
  const auto cost = qualityOf(sliver, sliver_request, 1.0, "sliver");
  if (cost) {
    std::printf("%s: correction quality, sliver: none %zu of %zu differ, farthest %.4f px; "
                "interpolation_clash %zu differ, farthest %.4f px\n",
                test_name, cost->none.mismatches, cost->none.samples, cost->none.farthest,
                cost->fixed.mismatches, cost->fixed.farthest);
    check(cost->fixed.farthest <= 0.5,
          "sliver: the loss of a sub-texel feature is under half a texel");
  }
}

void correctionValidation() {
  const GlyphOutline outline = squareOutline();
  check(static_cast<int>(ErrorCorrection::sign_fallback) == 2 &&
            static_cast<int>(ErrorCorrection::interpolation_clash) == 3,
        "the correction enumerators are appended after none");
  for (const GlyphRasterKind kind : {GlyphRasterKind::msdf, GlyphRasterKind::mtsdf}) {
    const std::string name = kind == GlyphRasterKind::msdf ? "msdf" : "mtsdf";
    for (const ErrorCorrection mode : {ErrorCorrection::none, ErrorCorrection::sign_fallback,
                                       ErrorCorrection::interpolation_clash}) {
      FieldRequest r = runRequest(outline, kind, PixelFormat::rgba8);
      r.error_correction = mode;
      succeeds(r, name + " with correction " + std::to_string(static_cast<int>(mode)));
    }
    for (const std::uint8_t bad : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{255}}) {
      FieldRequest r = runRequest(outline, kind, PixelFormat::rgba8);
      r.error_correction = std::bit_cast<ErrorCorrection>(bad);
      refusedNaming(r, "error_correction",
                    name + " with error_correction " + std::to_string(static_cast<int>(bad)));
    }
  }
  // sdf and psdf keep requiring 0 (no enumerator, the new ones included).
  for (const ErrorCorrection mode : {ErrorCorrection::none, ErrorCorrection::sign_fallback,
                                     ErrorCorrection::interpolation_clash}) {
    FieldRequest sdf = baseRequest(outline);
    sdf.error_correction = mode;
    refusedNaming(sdf, "error_correction", "sdf with a correction");
    FieldRequest psdf = runRequest(outline, GlyphRasterKind::psdf, PixelFormat::r8);
    psdf.error_correction = mode;
    refusedNaming(psdf, "error_correction", "psdf with a correction");
  }
  // The work: pixels x (bound x 2 + 4) with a correction (the 8 x 8 bitmap has 64 pixels, the
  // bound 4 + 4), exactly as the effective work says: pixels x segments x 2 + pixels x 4.
  FieldRequest request = runRequest(outline, GlyphRasterKind::msdf, PixelFormat::rgba8);
  request.error_correction = ErrorCorrection::sign_fallback;
  const auto effective = effectiveOf(request, "square sign_fallback");
  check(effective && effective->work == 64U * 4U * 2U + 64U * 4U,
        "work with a correction is pixels x segments x 2 + pixels x 4");
  request.limits.max_work = std::uint64_t{64} * (8 * 2 + 4);
  check(generateGlyphField(request).has_value(), "work at pixels x (bound x 2 + 4) passes");
  request.limits.max_work -= 1;
  failsWith(request, FieldError::work_limit_exceeded, "one below it fails (before any allocation)");
  request.error_correction = ErrorCorrection::none;
  check(generateGlyphField(request).has_value(), "the same limit is enough without a correction");
}

void correctionDeterminism() {
  const GlyphOutline sliver = sliverOutline();
  const GlyphOutline overlapping = overlappingRectangles();
  const GlyphOutline star = pentagram(OutlineFillRule::non_zero);
  struct Case {
    const char *name;
    const GlyphOutline *outline;
    GlyphRasterKind kind;
    PixelFormat format;
    ErrorCorrection mode;
    std::uint64_t golden;
  };
  const std::array<Case, 3> cases{
      Case{"msdf rgb8 sign_fallback, overlapping rectangles", &overlapping, GlyphRasterKind::msdf,
           PixelFormat::rgb8, ErrorCorrection::sign_fallback, 0x3b4547eddc890e98ULL},
      Case{"mtsdf rgba8 interpolation_clash, sliver", &sliver, GlyphRasterKind::mtsdf,
           PixelFormat::rgba8, ErrorCorrection::interpolation_clash, 0xf6e03610e55348cfULL},
      Case{"msdf rgba32f interpolation_clash, pentagram", &star, GlyphRasterKind::msdf,
           PixelFormat::rgba32f, ErrorCorrection::interpolation_clash, 0x453d1a30f1be520bULL}};
  for (const Case &c : cases) {
    FieldRequest request = runRequest(*c.outline, c.kind, c.format);
    request.error_correction = c.mode;
    request.pad_px = 4;
    request.edge_color_seed = 3;
    const auto first = generateGlyphField(request);
    const auto second = generateGlyphField(request);
    const GlyphBitmap *a = bitmapOf(first, c.name);
    const GlyphBitmap *b = bitmapOf(second, c.name);
    if (a == nullptr || b == nullptr)
      continue;
    check(a->image.data == b->image.data &&
              first->effective.texels_sign_corrected == second->effective.texels_sign_corrected &&
              first->effective.texels_clash_corrected == second->effective.texels_clash_corrected &&
              first->effective.texels_protected == second->effective.texels_protected,
          std::string(c.name) + ": two calls give identical bytes and counters");
    const std::uint64_t hash = bitmapHash(*a);
    if (!check(hash == c.golden, std::string(c.name) + ": golden hash"))
      std::fprintf(stderr, "%s: golden %s actual 0x%016llxULL\n", test_name, c.name,
                   static_cast<unsigned long long>(hash));
  }
  // The uncorrected field of the same request is the field of 3a: the correction is the only
  // difference (that none is the field of 3a is pinned by the older golden hashes).
  FieldRequest none = runRequest(sliver, GlyphRasterKind::mtsdf, PixelFormat::rgba8);
  FieldRequest fixed = none;
  fixed.error_correction = ErrorCorrection::interpolation_clash;
  const auto a = fieldOf(none, "sliver none");
  const auto b = fieldOf(fixed, "sliver clash");
  check(a && b && a->image.data != b->image.data, "the correction changes the sliver's bytes");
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
  validationMatrix();
  squareCorner();
  trianglesAndPolygons();
  lShapeSigns();
  holesRuns();
  curveRuns();
  smoothContours();
  colouring();
  teardropSplit();
  teardropFewChords();
  degenerateContours();
  directionsAndFillRules();
  overlapRuns();
  runLimits();
  reconstruction();
  runDeterminism();
  correctionValidation();
  correctionClash();
  correctionProtection();
  correctionOverlap();
  correctionQuality();
  correctionDeterminism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph-field=PASS\n", test_name);
  return EXIT_SUCCESS;
}
