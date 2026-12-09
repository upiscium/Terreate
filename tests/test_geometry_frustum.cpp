// #327: frustum extraction, `frustumCorners` and the tri-state classification of boxes, spheres and
// oriented boxes (frustum.hpp). CPU-only: this test links Terreate::Geometry alone. Projection
// matrices are built IN THIS TEST from the Vulkan conventions (geometry_test_projections.hpp), and
// the expected planes, corners and point memberships are computed by hand or by an independent
// clip-space reference written here (not by the library). Conventions:
// docs/architecture/geometry.md.
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "geometry_test_projections.hpp"

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry public headers must not pull in Vulkan or GLFW"
#endif

namespace {
using namespace terreate::geometry;
using geometry_test::ProjectionSpec;

const char *test_name = "geometry.frustum";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, GeometryError error) {
  return !result && result.error().code() == make_error_code(error);
}

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

using Vec3d = std::array<double, 3>;

struct Combo {
  DepthRange depth;
  bool reversed;
};

constexpr std::array<Combo, 4> combos{{{DepthRange::zero_to_one, false},
                                       {DepthRange::zero_to_one, true},
                                       {DepthRange::minus_one_to_one, false},
                                       {DepthRange::minus_one_to_one, true}}};

std::string comboName(const Combo &combo) {
  return std::string(combo.depth == DepthRange::zero_to_one ? "0..1" : "-1..1") +
         (combo.reversed ? " reversed" : " standard");
}

FrustumOptions optionsOf(const Combo &combo, bool normalize) {
  return {.depth = combo.depth, .reversed_z = combo.reversed, .normalize_planes = normalize};
}

struct Shape {
  float half_width;
  float half_height;
  float near_distance;
  float far_distance;
};

ProjectionSpec specOf(const Combo &combo, bool infinite, const Shape &shape) {
  return {combo.depth,       combo.reversed,      infinite,          shape.half_width,
          shape.half_height, shape.near_distance, shape.far_distance};
}

Frustum extractOrFail(const Mat4 &matrix, const FrustumOptions &options, const std::string &what) {
  const auto frustum = extractFrustum(matrix, options);
  if (!check(frustum.has_value(), "extractFrustum succeeds: " + what)) {
    return {};
  }
  return *frustum;
}

double planeDistance(const Plane &plane, const Vec3d &point) {
  return ((static_cast<double>(plane.normal[0]) * point[0] +
           static_cast<double>(plane.normal[1]) * point[1]) +
          static_cast<double>(plane.normal[2]) * point[2]) +
         static_cast<double>(plane.d);
}

// The smallest signed plane value over the counted planes.
double minDistance(const Frustum &frustum, const Vec3d &point) {
  double smallest = std::numeric_limits<double>::infinity();
  for (std::uint32_t index = 0; index < frustum.plane_count; ++index) {
    smallest = std::fmin(smallest, planeDistance(frustum.planes[index], point));
  }
  return smallest;
}

// Independent reference: the clip-space volume of a view-projection matrix. Returns the smallest
// slack (positive inside) of the six clip conditions, x, y in [-w, w] and depth per range.
double clipSlack(const Mat4 &matrix, DepthRange depth, const Vec3d &point) {
  std::array<double, 4> clip{};
  for (std::size_t row = 0; row < 4; ++row) {
    clip[row] = ((static_cast<double>(matrix[row]) * point[0] +
                  static_cast<double>(matrix[4 + row]) * point[1]) +
                 static_cast<double>(matrix[8 + row]) * point[2]) +
                static_cast<double>(matrix[12 + row]);
  }
  const double w = clip[3];
  const double low = depth == DepthRange::zero_to_one ? 0.0 : -w;
  return std::fmin(
      std::fmin(std::fmin(clip[0] + w, w - clip[0]), std::fmin(clip[1] + w, w - clip[1])),
      std::fmin(clip[2] - low, w - clip[2]));
}

class Lcg {
public:
  float next(float low, float high) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto top = static_cast<std::uint32_t>(state_ >> 40);
    return static_cast<float>(top) / 16777216.0F * (high - low) + low;
  }

private:
  std::uint64_t state_ = 0x9E3779B97F4A7C15ULL;
};

bool isNear(double actual, double expected, double tolerance) {
  return std::fabs(actual - expected) <= tolerance;
}

struct Expected {
  Vec3 normal;
  float d;
};

bool planeIs(const Plane &plane, const Expected &expected, double tolerance) {
  return isNear(plane.normal[0], expected.normal[0], tolerance) &&
         isNear(plane.normal[1], expected.normal[1], tolerance) &&
         isNear(plane.normal[2], expected.normal[2], tolerance) &&
         isNear(plane.d, expected.d, tolerance * (1.0 + std::fabs(expected.d)));
}

std::string planeText(const Plane &plane) {
  return "(" + std::to_string(plane.normal[0]) + ", " + std::to_string(plane.normal[1]) + ", " +
         std::to_string(plane.normal[2]) + "; " + std::to_string(plane.d) + ")";
}

void expectPlanes(const Frustum &frustum, const std::array<Expected, 6> &expected, double tolerance,
                  const std::string &what) {
  for (std::size_t index = 0; index < 6; ++index) {
    check(planeIs(frustum.planes[index], expected[index], tolerance),
          what + ": plane " + std::to_string(index) + " is " + planeText(frustum.planes[index]));
  }
}

// ---------------------------------------------------------------------------------------------
// Options, errors
// ---------------------------------------------------------------------------------------------

void testOptionsAndErrors() {
  const Mat4 matrix =
      geometry_test::orthographic(specOf(combos[0], false, {2.0F, 1.0F, 1.0F, 5.0F}));
  check(hasError(extractFrustum(matrix, FrustumOptions{}), GeometryError::invalid_option),
        "a value-initialised FrustumOptions is invalid");
  check(hasError(extractFrustum(matrix, {.reversed_z = true, .normalize_planes = true}),
                 GeometryError::invalid_option),
        "a designated initialiser that forgets the depth is invalid");
  check(hasError(frustumCorners(matrix, FrustumOptions{}), GeometryError::invalid_option),
        "frustumCorners refuses the zero options too");
  const FrustumOptions good{
      .depth = DepthRange::zero_to_one, .reversed_z = false, .normalize_planes = true};
  Mat4 broken = matrix;
  broken[5] = kNaN;
  check(hasError(extractFrustum(broken, good), GeometryError::non_finite_input), "NaN matrix");
  broken[5] = kInf;
  check(hasError(extractFrustum(broken, good), GeometryError::non_finite_input), "infinite matrix");
  check(hasError(extractFrustum(Mat4{}, good), GeometryError::degenerate_frustum),
        "the all-zero matrix is degenerate");
  Mat4 flat{};
  flat[15] = 1.0F;
  check(hasError(extractFrustum(flat, good), GeometryError::degenerate_frustum),
        "a matrix whose side planes have a zero normal is degenerate");
  // The identity matrix is the clip cube itself: a valid orthographic frustum x, y in [-1, 1],
  // z in [0, 1].
  const auto identity_frustum = extractFrustum(identity(), good);
  if (check(identity_frustum.has_value(), "identity extracts")) {
    expectPlanes(*identity_frustum,
                 {{{{1, 0, 0}, 1},
                   {{-1, 0, 0}, 1},
                   {{0, 1, 0}, 1},
                   {{0, -1, 0}, 1},
                   {{0, 0, 1}, 0},
                   {{0, 0, -1}, 1}}},
                 0.0, "identity");
    check(identity_frustum->plane_count == 6 && identity_frustum->normalized, "identity counts");
  }
  Mat4 huge = identity();
  huge[0] = 3.0e38F;
  huge[3] = 3.0e38F;
  check(hasError(extractFrustum(huge, {.depth = DepthRange::zero_to_one,
                                       .reversed_z = false,
                                       .normalize_planes = false}),
                 GeometryError::degenerate_frustum),
        "a plane that does not fit in a float is degenerate");
}

// ---------------------------------------------------------------------------------------------
// Planes of orthographic and perspective projections, all four depth combinations
// ---------------------------------------------------------------------------------------------

void testOrthographicPlanes() {
  // Half extents 2 and 1, depth 1..5: every value is a power of two or an exact quotient, so the
  // planes are exact. World space is view space (identity view).
  const Shape shape{2.0F, 1.0F, 1.0F, 5.0F};
  for (const Combo &combo : combos) {
    const Mat4 matrix = geometry_test::orthographic(specOf(combo, false, shape));
    const Frustum frustum = extractOrFail(matrix, optionsOf(combo, true), comboName(combo));
    // Clip y points down: y_min (y_clip >= -w) is world y <= 1, normal (0, -1, 0).
    expectPlanes(frustum,
                 {{{{1, 0, 0}, 2},
                   {{-1, 0, 0}, 2},
                   {{0, -1, 0}, 1},
                   {{0, 1, 0}, 1},
                   {{0, 0, -1}, -1},
                   {{0, 0, 1}, 5}}},
                 0.0, "orthographic " + comboName(combo));
    check(frustum.plane_count == 6 && frustum.normalized,
          "orthographic has six planes: " + comboName(combo));
    // The same camera moved to (1, 2, 3): every plane shifts by the translation.
    const Mat4 moved = multiply(matrix, geometry_test::viewTranslation({1.0F, 2.0F, 3.0F}));
    expectPlanes(extractOrFail(moved, optionsOf(combo, true), comboName(combo)),
                 {{{{1, 0, 0}, 1},
                   {{-1, 0, 0}, 3},
                   {{0, -1, 0}, 3},
                   {{0, 1, 0}, -1},
                   {{0, 0, -1}, 2},
                   {{0, 0, 1}, 2}}},
                 0.0, "orthographic moved " + comboName(combo));
    // Without normalisation the planes are the rows combinations, positive multiples of the
    // normalised ones, and `normalized` says so.
    const Frustum raw = extractOrFail(matrix, optionsOf(combo, false), comboName(combo));
    check(!raw.normalized && raw.plane_count == 6, "unnormalised flag: " + comboName(combo));
    check(raw.planes[0].normal == Vec3{0.5F, 0.0F, 0.0F} && raw.planes[0].d == 1.0F,
          "the unnormalised left plane is (0.5, 0, 0; 1): " + planeText(raw.planes[0]));
  }
}

void testPerspectivePlanes() {
  // A 90 degree square frustum (half extents 1 at distance 1), depth 1..100. All four depth
  // combinations, finite and infinite, describe the SAME volume, so the normalised planes agree.
  const double s = 1.0 / std::sqrt(2.0);
  const auto h = static_cast<float>(s);
  for (const Combo &combo : combos) {
    for (const bool infinite : {false, true}) {
      const Mat4 matrix =
          geometry_test::perspective(specOf(combo, infinite, {1.0F, 1.0F, 1.0F, 100.0F}));
      const Frustum frustum = extractOrFail(matrix, optionsOf(combo, true),
                                            comboName(combo) + (infinite ? " infinite" : ""));
      // left: x >= z; right: x <= -z; y_min (the TOP of the image, clip y >= -w): y <= -z;
      // y_max (the BOTTOM of the image): y >= z. World up is +y.
      const std::array<Expected, 6> expected{{{{h, 0, -h}, 0},
                                              {{-h, 0, -h}, 0},
                                              {{0, -h, -h}, 0},
                                              {{0, h, -h}, 0},
                                              {{0, 0, -1}, -1},
                                              {{0, 0, 1}, 100}}};
      const std::string what = "perspective " + comboName(combo) + (infinite ? " infinite" : "");
      for (std::size_t index = 0; index < (infinite ? 5U : 6U); ++index) {
        check(planeIs(frustum.planes[index], expected[index], 1.0e-5),
              what + ": plane " + std::to_string(index) + " is " +
                  planeText(frustum.planes[index]));
      }
      check(frustum.plane_count == (infinite ? 5U : 6U), what + ": plane count");
      if (infinite) {
        const Plane &last = frustum.planes[5];
        check(last.normal == Vec3{0, 0, 0} && last.d == 0.0F, what + ": planes[5] is zeroed");
      }
    }
  }
  // The contract order and the clip-space naming, spelled out for the documentation: a point above
  // the camera axis (world +y) is on the positive side of y_max?  At z = -2 the image spans
  // y in [-2, 2]; y = 3 is above the top edge, i.e. outside y_min (the TOP edge, y_clip >= -w).
  const Combo combo = combos[0];
  const Frustum frustum =
      extractOrFail(geometry_test::perspective(specOf(combo, false, {1.0F, 1.0F, 1.0F, 100.0F})),
                    optionsOf(combo, true), "naming");
  check(planeDistance(frustumPlane(frustum, FrustumPlane::y_min), {0, 3, -2}) < 0.0,
        "world +y beyond the image top violates y_min (clip y >= -w)");
  check(planeDistance(frustumPlane(frustum, FrustumPlane::y_max), {0, 3, -2}) > 0.0,
        "world +y beyond the image top satisfies y_max");
  check(static_cast<std::size_t>(FrustumPlane::left) == 0 &&
            static_cast<std::size_t>(FrustumPlane::right) == 1 &&
            static_cast<std::size_t>(FrustumPlane::y_min) == 2 &&
            static_cast<std::size_t>(FrustumPlane::y_max) == 3 &&
            static_cast<std::size_t>(FrustumPlane::near_plane) == 4 &&
            static_cast<std::size_t>(FrustumPlane::far_plane) == 5,
        "the plane order is the contract order");
  // A rotated view: the camera at the origin looking along world -x. The near plane is x <= -1.
  const Mat4 rotated =
      multiply(geometry_test::perspective(specOf(combo, false, {1.0F, 1.0F, 1.0F, 100.0F})),
               geometry_test::viewLookNegativeX());
  const Frustum looking = extractOrFail(rotated, optionsOf(combo, true), "look -x");
  check(planeIs(frustumPlane(looking, FrustumPlane::near_plane), {{-1, 0, 0}, -1}, 1.0e-6),
        "near plane of a camera looking along -x");
  check(planeIs(frustumPlane(looking, FrustumPlane::far_plane), {{1, 0, 0}, 100}, 1.0e-5),
        "far plane of a camera looking along -x");
}

void testInfiniteFarRule() {
  const Combo combo = combos[0];
  const FrustumOptions options = optionsOf(combo, true);
  const Mat4 infinite = geometry_test::perspective(specOf(combo, true, {1.0F, 1.0F, 1.0F, 1.0F}));
  const auto base = extractFrustum(infinite, options);
  check(base && base->plane_count == 5, "infinite far: five planes");
  // zero_to_one standard: the far normal is (0, 0, -1 - m[10]); the scale is 1.
  Mat4 nearly = infinite;
  nearly[10] = -1.0F - 5.0e-7F; // relative 5e-7 < 1e-6: still infinite
  const auto still_infinite = extractFrustum(nearly, options);
  check(still_infinite && still_infinite->plane_count == 5, "a far normal of 5e-7 counts as zero");
  nearly[10] = -1.0F - 2.0e-6F; // relative 2e-6 > 1e-6: a finite far plane
  const auto finite = extractFrustum(nearly, options);
  check(finite && finite->plane_count == 6, "a far normal of 2e-6 is a plane");
  if (finite) {
    check(finite->planes[5].normal[2] > 0.99F, "the far plane normal is normalised");
  }
  // An infinite far side that excludes every point (negative offset) is not a frustum.
  Mat4 empty = infinite;
  empty[14] = 1.0F;
  check(hasError(extractFrustum(empty, options), GeometryError::degenerate_frustum),
        "a far side with no normal and a negative offset is degenerate");
  // A tiny non-zero far normal with a negative offset is an ordinary far plane, not an error.
  Mat4 far_away = infinite;
  far_away[10] = -1.0F - 5.0e-7F;
  far_away[14] = 1.0F;
  const auto kept = extractFrustum(far_away, options);
  check(kept && kept->plane_count == 6, "a tiny far normal with a negative offset stays a plane");
  // An orthographic frustum never has an infinite far plane.
  const auto ortho = extractFrustum(
      geometry_test::orthographic(specOf(combo, false, {2.0F, 1.0F, 1.0F, 5.0F})), options);
  check(ortho && ortho->plane_count == 6, "orthographic keeps six planes");
  // A very distant finite far plane (ratio 1e5) is still a plane.
  const auto distant = extractFrustum(
      geometry_test::perspective(specOf(combo, false, {1.0F, 1.0F, 1.0F, 1.0e5F})), options);
  check(distant && distant->plane_count == 6, "a far/near ratio of 1e5 keeps the far plane");
}

// ---------------------------------------------------------------------------------------------
// Points: planes against an independent clip-space reference, and NDC unprojection
// ---------------------------------------------------------------------------------------------

void testPointsAgainstReference() {
  Lcg rng;
  const Shape shape{1.5F, 1.0F, 1.0F, 20.0F};
  const std::array<Mat4, 3> views{geometry_test::viewTranslation({0.5F, -0.25F, 2.0F}),
                                  geometry_test::viewLookNegativeX(),
                                  multiply(geometry_test::viewLookNegativeX(),
                                           geometry_test::viewTranslation({-3.0F, 1.0F, 1.0F}))};
  for (const Combo &combo : combos) {
    for (int kind = 0; kind < 3; ++kind) {
      const bool ortho = kind == 2;
      const bool infinite = kind == 1;
      const ProjectionSpec spec = specOf(combo, infinite, shape);
      const Mat4 projection =
          ortho ? geometry_test::orthographic(spec) : geometry_test::perspective(spec);
      for (const Mat4 &view : views) {
        const Mat4 matrix = multiply(projection, view);
        for (const bool normalize : {true, false}) {
          const std::string what = comboName(combo) +
                                   (ortho      ? " ortho"
                                    : infinite ? " infinite"
                                               : " persp") +
                                   (normalize ? " normalised" : " raw");
          const Frustum frustum = extractOrFail(matrix, optionsOf(combo, normalize), what);
          int inside_seen = 0;
          int outside_seen = 0;
          for (int sample = 0; sample < (ortho ? 40000 : 3000); ++sample) {
            const Vec3d point{rng.next(-25.0F, 25.0F), rng.next(-25.0F, 25.0F),
                              rng.next(-25.0F, 25.0F)};
            const double slack = clipSlack(matrix, combo.depth, point);
            const double distance = minDistance(frustum, point);
            // Skip points within a hair of the boundary (the reference and the planes round
            // differently there); the infinite far plane has no reference slack to compare, so
            // skip points beyond the finite far distance of the reference.
            if (std::fabs(slack) < 1.0e-3 || std::fabs(distance) < 1.0e-3) {
              continue;
            }
            const bool inside_reference = slack > 0.0;
            if (!check((distance > 0.0) == inside_reference,
                       what + ": point membership disagrees")) {
              return;
            }
            inside_seen += inside_reference ? 1 : 0;
            outside_seen += inside_reference ? 0 : 1;
          }
          check(inside_seen > (ortho ? 5 : 20) && outside_seen > 20,
                what + ": the sample has inside and outside points");
        }
      }
    }
  }
}

// Unprojects a point of the clip cube with the library inverse, in binary64.
Vec3d unproject(const Mat4 &inverse, const Vec3d &ndc) {
  std::array<double, 4> out{};
  for (std::size_t row = 0; row < 4; ++row) {
    out[row] = ((static_cast<double>(inverse[row]) * ndc[0] +
                 static_cast<double>(inverse[4 + row]) * ndc[1]) +
                static_cast<double>(inverse[8 + row]) * ndc[2]) +
               static_cast<double>(inverse[12 + row]);
  }
  return {out[0] / out[3], out[1] / out[3], out[2] / out[3]};
}

void testNdcInterpolation() {
  Lcg rng;
  const Shape shape{1.5F, 1.0F, 1.0F, 20.0F};
  const Mat4 view = multiply(geometry_test::viewLookNegativeX(),
                             geometry_test::viewTranslation({-3.0F, 1.0F, 1.0F}));
  for (const Combo &combo : combos) {
    for (int kind = 0; kind < 3; ++kind) {
      const bool ortho = kind == 2;
      const bool infinite = kind == 1;
      const ProjectionSpec spec = specOf(combo, infinite, shape);
      const Mat4 matrix = multiply(
          ortho ? geometry_test::orthographic(spec) : geometry_test::perspective(spec), view);
      const auto inverse = invert(matrix);
      if (!check(inverse.has_value(), "the view-projection is invertible")) {
        continue;
      }
      const Frustum frustum = extractOrFail(matrix, optionsOf(combo, true), comboName(combo));
      const double low = combo.depth == DepthRange::zero_to_one ? 0.0 : -1.0;
      const std::string what = comboName(combo) + (ortho      ? " ortho"
                                                   : infinite ? " infinite"
                                                              : " persp");
      for (int sample = 0; sample < 500; ++sample) {
        // Strictly inside the clip cube (a margin of 2% of the range on every side; for the
        // infinite frustum the depth stops short of the far plane, which unprojects to infinity).
        const double depth_fraction = static_cast<double>(rng.next(0.02F, infinite ? 0.9F : 0.98F));
        const double z = low + (1.0 - low) * depth_fraction;
        const Vec3d inside{static_cast<double>(rng.next(-0.98F, 0.98F)),
                           static_cast<double>(rng.next(-0.98F, 0.98F)), z};
        check(minDistance(frustum, unproject(*inverse, inside)) > 0.0,
              what + ": an NDC interior point is inside every plane");
        // Outside: one coordinate pushed beyond the cube by at least 5%.
        Vec3d outside = inside;
        const auto axis = static_cast<std::size_t>(sample % 3);
        const double sign = (sample / 3) % 2 == 0 ? 1.0 : -1.0;
        if (axis == 2) {
          outside[2] = sign > 0.0 ? 1.05 : low - 0.05;
          if (infinite && sign > 0.0) {
            continue; // beyond the infinite far plane there is no outside
          }
        } else {
          outside[axis] = sign * 1.05;
        }
        check(minDistance(frustum, unproject(*inverse, outside)) < 0.0,
              what + ": an NDC exterior point violates a plane");
      }
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Corners
// ---------------------------------------------------------------------------------------------

void testCorners() {
  // Camera at (1, 2, 3) looking along -z; half extents (2, 1) at near 1; near 1, far 5.
  const Shape shape{2.0F, 1.0F, 1.0F, 5.0F};
  const Mat4 view = geometry_test::viewTranslation({1.0F, 2.0F, 3.0F});
  for (const Combo &combo : combos) {
    const Mat4 matrix = multiply(geometry_test::perspective(specOf(combo, false, shape)), view);
    const auto inverse = invert(matrix);
    if (!check(inverse.has_value(), "invertible")) {
      continue;
    }
    const auto corners = frustumCorners(*inverse, optionsOf(combo, true));
    if (!check(corners.has_value(), "frustumCorners succeeds: " + comboName(combo))) {
      continue;
    }
    // At view depth d the half extents are (2 d, d). Clip y points down: y_min is the TOP.
    const std::array<double, 2> depths{1.0, 5.0};
    for (std::size_t index = 0; index < 8; ++index) {
      const double d = depths[index / 4];
      const double sx = (index % 4 == 1 || index % 4 == 2) ? 1.0 : -1.0;
      const double sy =
          (index % 4 == 2 || index % 4 == 3) ? -1.0 : 1.0; // y_max (+1 clip) is world down
      const Vec3d expected{1.0 + sx * 2.0 * d, 2.0 + sy * d, 3.0 - d};
      for (std::size_t axis = 0; axis < 3; ++axis) {
        check(isNear((*corners)[index][axis], expected[axis],
                     2.0e-4 * (1.0 + std::fabs(expected[axis]))),
              "corner " + std::to_string(index) + " axis " + std::to_string(axis) + " of " +
                  comboName(combo));
      }
    }
    // Every corner lies on three planes and inside the other three, within the float rounding.
    const Frustum frustum = extractOrFail(matrix, optionsOf(combo, true), "corner frustum");
    for (const Vec3 &corner : *corners) {
      const Vec3d point{corner[0], corner[1], corner[2]};
      check(minDistance(frustum, point) > -2.0e-4,
            "a corner is not outside any plane: " + comboName(combo));
      int on_plane = 0;
      for (const Plane &plane : frustum.planes) {
        on_plane += std::fabs(planeDistance(plane, point)) < 2.0e-4 ? 1 : 0;
      }
      check(on_plane == 3, "a corner lies on three planes: " + comboName(combo));
      // A small box around the corner touches the frustum; a box just outside along the line from
      // the centre of the frustum through the corner is outside at least one plane.
      const Vec3 low{corner[0] - 2.0e-3F, corner[1] - 2.0e-3F, corner[2] - 2.0e-3F};
      const Vec3 high{corner[0] + 2.0e-3F, corner[1] + 2.0e-3F, corner[2] + 2.0e-3F};
      check(classify(frustum, Aabb{low, high}) != Intersection::outside,
            "a box around a corner is not outside");
      check(classify(frustum, Aabb{low, high}) != Intersection::inside,
            "a box around a corner is not inside");
      const Vec3d centre{1.0, 2.0, 0.0}; // on the axis, half way between near and far
      const Vec3d away{point[0] - centre[0], point[1] - centre[1], point[2] - centre[2]};
      const double norm = std::sqrt(away[0] * away[0] + away[1] * away[1] + away[2] * away[2]);
      const Vec3 shifted{static_cast<float>(point[0] + away[0] / norm * 0.5),
                         static_cast<float>(point[1] + away[1] / norm * 0.5),
                         static_cast<float>(point[2] + away[2] / norm * 0.5)};
      const Aabb beyond{{shifted[0] - 1.0e-3F, shifted[1] - 1.0e-3F, shifted[2] - 1.0e-3F},
                        {shifted[0] + 1.0e-3F, shifted[1] + 1.0e-3F, shifted[2] + 1.0e-3F}};
      check(classify(frustum, beyond) == Intersection::outside,
            "a box just beyond a corner is outside");
    }
  }
  check(hasError(frustumCorners(Mat4{}, optionsOf(combos[0], true)),
                 GeometryError::degenerate_frustum),
        "w = 0 at a corner is degenerate_frustum");
  Mat4 bad = identity();
  bad[3] = kNaN;
  check(hasError(frustumCorners(bad, optionsOf(combos[0], true)), GeometryError::non_finite_input),
        "a NaN matrix is refused by frustumCorners");
  // The identity unprojects the clip cube onto itself: z of the near ring is 0 (reversed: 1).
  const auto cube = frustumCorners(identity(), optionsOf(combos[0], true));
  if (check(cube.has_value(), "the identity corners")) {
    check((*cube)[0] == Vec3{-1, -1, 0} && (*cube)[1] == Vec3{1, -1, 0} &&
              (*cube)[2] == Vec3{1, 1, 0} && (*cube)[3] == Vec3{-1, 1, 0} &&
              (*cube)[4] == Vec3{-1, -1, 1} && (*cube)[7] == Vec3{-1, 1, 1},
          "the corner order is near ring then far ring in clip order");
  }
  const auto reversed = frustumCorners(identity(), optionsOf(combos[3], true));
  if (check(reversed.has_value(), "the reversed identity corners")) {
    check((*reversed)[0] == Vec3{-1, -1, 1} && (*reversed)[4] == Vec3{-1, -1, -1},
          "reversed -1..1: the near ring has the larger depth");
  }
}

// ---------------------------------------------------------------------------------------------
// Classification
// ---------------------------------------------------------------------------------------------

const char *name(Intersection value) {
  switch (value) {
  case Intersection::outside:
    return "outside";
  case Intersection::intersecting:
    return "intersecting";
  case Intersection::inside:
    return "inside";
  }
  return "?";
}

void expectClass(const Frustum &frustum, const Aabb &box, Intersection expected,
                 const std::string &what) {
  const Intersection actual = classify(frustum, box);
  check(actual == expected, what + ": expected " + name(expected) + " got " + name(actual));
}

// The frustum x in [-2, 2], y in [-1, 1], z in [-5, -1] of the exact orthographic matrix.
Frustum boxFrustum(bool normalize) {
  const Combo combo = combos[0];
  return extractOrFail(geometry_test::orthographic(specOf(combo, false, {2.0F, 1.0F, 1.0F, 5.0F})),
                       optionsOf(combo, normalize), "box frustum");
}

void testClassifyAabb() {
  for (const bool normalize : {true, false}) {
    const Frustum frustum = boxFrustum(normalize);
    const std::string tag = normalize ? "normalised: " : "raw: ";
    expectClass(frustum, {{-0.5F, -0.5F, -4.0F}, {0.5F, 0.5F, -2.0F}}, Intersection::inside,
                tag + "inside");
    // Fully outside each of the six planes, by one unit.
    expectClass(frustum, {{-4.0F, -0.5F, -4.0F}, {-3.0F, 0.5F, -2.0F}}, Intersection::outside,
                tag + "outside left");
    expectClass(frustum, {{3.0F, -0.5F, -4.0F}, {4.0F, 0.5F, -2.0F}}, Intersection::outside,
                tag + "outside right");
    expectClass(frustum, {{-0.5F, -3.0F, -4.0F}, {0.5F, -2.0F, -2.0F}}, Intersection::outside,
                tag + "outside y_min side");
    expectClass(frustum, {{-0.5F, 2.0F, -4.0F}, {0.5F, 3.0F, -2.0F}}, Intersection::outside,
                tag + "outside y_max side");
    expectClass(frustum, {{-0.5F, -0.5F, 0.0F}, {0.5F, 0.5F, 1.0F}}, Intersection::outside,
                tag + "behind near");
    expectClass(frustum, {{-0.5F, -0.5F, -8.0F}, {0.5F, 0.5F, -6.0F}}, Intersection::outside,
                tag + "beyond far");
    // Straddling each plane.
    expectClass(frustum, {{-3.0F, -0.5F, -4.0F}, {-1.0F, 0.5F, -2.0F}}, Intersection::intersecting,
                tag + "straddle left");
    expectClass(frustum, {{1.0F, -0.5F, -4.0F}, {3.0F, 0.5F, -2.0F}}, Intersection::intersecting,
                tag + "straddle right");
    expectClass(frustum, {{-0.5F, -2.0F, -4.0F}, {0.5F, 0.0F, -2.0F}}, Intersection::intersecting,
                tag + "straddle y_min");
    expectClass(frustum, {{-0.5F, 0.0F, -4.0F}, {0.5F, 2.0F, -2.0F}}, Intersection::intersecting,
                tag + "straddle y_max");
    expectClass(frustum, {{-0.5F, -0.5F, -2.0F}, {0.5F, 0.5F, 0.0F}}, Intersection::intersecting,
                tag + "straddle near");
    expectClass(frustum, {{-0.5F, -0.5F, -7.0F}, {0.5F, 0.5F, -4.0F}}, Intersection::intersecting,
                tag + "straddle far");
    // Touching from outside: a face, an edge, a vertex (touching is intersecting, never outside).
    expectClass(frustum, {{-3.0F, -0.5F, -4.0F}, {-2.0F, 0.5F, -2.0F}}, Intersection::intersecting,
                tag + "face touches left");
    expectClass(frustum, {{-0.5F, -0.5F, -6.0F}, {0.5F, 0.5F, -5.0F}}, Intersection::intersecting,
                tag + "face touches far");
    expectClass(frustum, {{-0.5F, -0.5F, -1.0F}, {0.5F, 0.5F, 0.0F}}, Intersection::intersecting,
                tag + "face touches near");
    expectClass(frustum, {{-3.0F, 1.0F, -4.0F}, {-2.0F, 2.0F, -2.0F}}, Intersection::intersecting,
                tag + "edge touches left and y_max");
    expectClass(frustum, {{-3.0F, 1.0F, -1.0F}, {-2.0F, 2.0F, 0.0F}}, Intersection::intersecting,
                tag + "vertex touches three planes");
    // Touching from inside: a face on the plane is not strictly inside.
    expectClass(frustum, {{-2.0F, -0.5F, -4.0F}, {0.5F, 0.5F, -2.0F}}, Intersection::intersecting,
                tag + "inside face on left");
    // The box equal to the frustum is intersecting (touches all six planes from the inside).
    expectClass(frustum, {{-2.0F, -1.0F, -5.0F}, {2.0F, 1.0F, -1.0F}}, Intersection::intersecting,
                tag + "the frustum itself");
    // A box that contains the whole frustum.
    expectClass(frustum, {{-100.0F, -100.0F, -100.0F}, {100.0F, 100.0F, 100.0F}},
                Intersection::intersecting, tag + "contains the frustum");
    // A zero-size box (a point): inside, on a plane, outside.
    expectClass(frustum, {{0.0F, 0.0F, -3.0F}, {0.0F, 0.0F, -3.0F}}, Intersection::inside,
                tag + "point inside");
    expectClass(frustum, {{2.0F, 0.0F, -3.0F}, {2.0F, 0.0F, -3.0F}}, Intersection::intersecting,
                tag + "point on a plane");
    expectClass(frustum, {{2.5F, 0.0F, -3.0F}, {2.5F, 0.0F, -3.0F}}, Intersection::outside,
                tag + "point outside");
    // NaN is visible (the comparisons are false); the call does not crash.
    expectClass(frustum, {{kNaN, 0.0F, -3.0F}, {kNaN, 1.0F, -3.0F}}, Intersection::intersecting,
                tag + "NaN box");
    expectClass(frustum, {{-kInf, -kInf, -kInf}, {kInf, kInf, kInf}}, Intersection::intersecting,
                tag + "infinite box");
  }
  // Perspective, 45 degrees (half extents 1 at distance 1), depth 1..5, raw planes (exact
  // integers).
  const Combo combo = combos[0];
  const Frustum persp =
      extractOrFail(geometry_test::perspective(specOf(combo, false, {1.0F, 1.0F, 1.0F, 5.0F})),
                    optionsOf(combo, false), "perspective");
  // The apex: the camera position is outside (the near plane truncates the pyramid).
  expectClass(persp, {{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}}, Intersection::outside,
              "the apex is outside");
  // On the near boundary on the axis: touching the near plane only.
  expectClass(persp, {{0.0F, 0.0F, -1.0F}, {0.0F, 0.0F, -1.0F}}, Intersection::intersecting,
              "on the near plane");
  expectClass(persp, {{-0.5F, -0.5F, -3.0F}, {0.5F, 0.5F, -2.0F}}, Intersection::inside,
              "inside the pyramid");
  // KNOWN CONSERVATIVE FALSE POSITIVE: a box beyond the far-left edge. Its p-vertex is on the inner
  // side of the left plane (x_max - z_min = 1) and of the far plane (z_max + 5 = 1), yet the two
  // half-spaces do not meet inside the box: no point of the box has x >= z and z >= -5, because
  // x <= -6 and z >= -5 would need x >= z >= -5. The six-plane test cannot see that, so it reports
  // `intersecting` (documented, never `outside`-wrongly).
  const Aabb corner_box{{-8.0F, -0.1F, -7.0F}, {-6.0F, 0.1F, -4.0F}};
  expectClass(persp, corner_box, Intersection::intersecting,
              "false positive near the far-left edge");
  bool any_inside = false;
  for (int ix = 0; ix <= 20; ++ix) {
    for (int iz = 0; iz <= 30; ++iz) {
      const Vec3d point{-8.0 + 0.1 * ix, 0.0, -7.0 + 0.1 * iz};
      any_inside = any_inside || minDistance(persp, point) >= 0.0;
    }
  }
  check(!any_inside, "the false-positive box really is outside the frustum (grid of points)");
  // The infinite frustum has five planes: a box very far away is not outside.
  const Frustum infinite =
      extractOrFail(geometry_test::perspective(specOf(combo, true, {1.0F, 1.0F, 1.0F, 5.0F})),
                    optionsOf(combo, false), "infinite");
  expectClass(infinite, {{-1.0F, -1.0F, -1.0e7F}, {1.0F, 1.0F, -9.0e6F}}, Intersection::inside,
              "far inside an infinite frustum");
  expectClass(infinite, {{-1.0F, -1.0F, -2.0F}, {1.0F, 1.0F, -1.5F}}, Intersection::inside,
              "inside an infinite frustum");
  expectClass(infinite, {{-1.0F, -1.0F, 1.0F}, {1.0F, 1.0F, 2.0F}}, Intersection::outside,
              "behind an infinite frustum");
  // plane_count 0 holds everything; a count above 6 is read as 6; planes[5] is ignored at 5.
  Frustum none{};
  expectClass(none, {{-1.0F, -1.0F, -1.0F}, {1.0F, 1.0F, 1.0F}}, Intersection::inside,
              "no plane: inside");
  Frustum excess = boxFrustum(true);
  excess.plane_count = 99;
  expectClass(excess, {{-0.5F, -0.5F, -4.0F}, {0.5F, 0.5F, -2.0F}}, Intersection::inside,
              "plane_count above 6 reads six");
  Frustum five = boxFrustum(true);
  five.plane_count = 5;
  expectClass(five, {{-0.5F, -0.5F, -8.0F}, {0.5F, 0.5F, -6.0F}}, Intersection::inside,
              "a count of 5 ignores planes[5]");
}

void expectSphere(const Frustum &frustum, const Sphere &sphere, Intersection expected,
                  const std::string &what) {
  const Intersection actual = classify(frustum, sphere);
  check(actual == expected, what + ": expected " + name(expected) + " got " + name(actual));
}

void testClassifySphere() {
  for (const bool normalize : {true, false}) {
    const Frustum frustum = boxFrustum(normalize);
    const std::string tag = normalize ? "normalised: " : "raw: ";
    expectSphere(frustum, {{0.0F, 0.0F, -3.0F}, 0.5F}, Intersection::inside, tag + "inside");
    expectSphere(frustum, {{0.0F, 0.0F, -3.0F}, 0.75F}, Intersection::inside,
                 tag + "inside, margin 0.25");
    expectSphere(frustum, {{0.0F, 0.0F, -3.0F}, 1.0F}, Intersection::intersecting,
                 tag + "tangent to y_min and y_max from inside");
    expectSphere(frustum, {{0.0F, 0.0F, -3.0F}, 1.25F}, Intersection::intersecting,
                 tag + "straddles y");
    expectSphere(frustum, {{0.0F, 0.0F, -7.0F}, 1.0F}, Intersection::outside, tag + "beyond far");
    expectSphere(frustum, {{0.0F, 0.0F, -6.0F}, 1.0F}, Intersection::intersecting,
                 tag + "tangent to far from outside");
    expectSphere(frustum, {{0.0F, 0.0F, 0.0F}, 0.5F}, Intersection::outside, tag + "behind near");
    expectSphere(frustum, {{-3.5F, 0.0F, -3.0F}, 1.0F}, Intersection::outside, tag + "left");
    expectSphere(frustum, {{-3.0F, 0.0F, -3.0F}, 1.0F}, Intersection::intersecting,
                 tag + "tangent to left from outside");
    expectSphere(frustum, {{2.0F, 0.0F, -3.0F}, 1.0F}, Intersection::intersecting,
                 tag + "centre on the right plane");
    expectSphere(frustum, {{0.0F, 3.0F, -3.0F}, 1.5F}, Intersection::outside, tag + "above");
    expectSphere(frustum, {{0.0F, 0.0F, -3.0F}, 0.0F}, Intersection::inside,
                 tag + "a point sphere inside");
    expectSphere(frustum, {{2.0F, 0.0F, -3.0F}, 0.0F}, Intersection::intersecting,
                 tag + "a point sphere on a plane");
    expectSphere(frustum, {{kNaN, 0.0F, -3.0F}, 1.0F}, Intersection::intersecting,
                 tag + "NaN centre");
    expectSphere(frustum, {{0.0F, 0.0F, -3.0F}, kNaN}, Intersection::intersecting,
                 tag + "NaN radius");
  }
  // The design for planes that are not unit: an unnormalised frustum gives the SAME answers as the
  // normalised one (the radius is scaled by the normal length), checked on random spheres of a
  // skewed perspective frustum; a frustum that claims `normalized` on non-unit planes is NOT valid.
  Lcg rng;
  const Combo combo = combos[0];
  const Mat4 matrix =
      multiply(geometry_test::perspective(specOf(combo, false, {1.5F, 1.0F, 1.0F, 20.0F})),
               geometry_test::viewTranslation({0.5F, 0.25F, 2.0F}));
  const Frustum unit = extractOrFail(matrix, optionsOf(combo, true), "unit");
  const Frustum raw = extractOrFail(matrix, optionsOf(combo, false), "raw");
  int differing = 0;
  int inside_count = 0;
  int outside_count = 0;
  Frustum lying = raw;
  lying.normalized = true;
  int lying_wrong = 0;
  for (int sample = 0; sample < 4000; ++sample) {
    const Sphere sphere{{rng.next(-20.0F, 20.0F), rng.next(-20.0F, 20.0F), rng.next(-25.0F, 5.0F)},
                        rng.next(0.0F, 3.0F)};
    const Intersection a = classify(unit, sphere);
    const Intersection b = classify(raw, sphere);
    differing += a != b ? 1 : 0;
    inside_count += a == Intersection::inside ? 1 : 0;
    outside_count += a == Intersection::outside ? 1 : 0;
    lying_wrong += classify(lying, sphere) != a ? 1 : 0;
  }
  check(differing == 0, "an unnormalised frustum classifies spheres like the normalised one");
  check(inside_count > 20 && outside_count > 100,
        "the sphere sample has inside and outside results");
  check(lying_wrong > 0, "a Frustum that claims normalized on raw planes is NOT valid for spheres "
                         "(documented misuse)");
}

Obb rotatedBox(const Vec3 &center, const Vec3 &half_extent) {
  const auto c = static_cast<float>(1.0 / std::sqrt(2.0)); // 45 degrees about z
  return {center, {Vec3{c, c, 0.0F}, Vec3{-c, c, 0.0F}, Vec3{0.0F, 0.0F, 1.0F}}, half_extent};
}

void expectObb(const Frustum &frustum, const Obb &box, Intersection expected,
               const std::string &what) {
  const Intersection actual = classify(frustum, box);
  check(actual == expected, what + ": expected " + name(expected) + " got " + name(actual));
}

void testClassifyObb() {
  for (const bool normalize : {true, false}) {
    const Frustum frustum = boxFrustum(normalize);
    const std::string tag = normalize ? "normalised: " : "raw: ";
    // A cube of half extent 0.5 turned 45 degrees about z reaches 0.7071 along x and y.
    expectObb(frustum, rotatedBox({0.0F, 0.0F, -3.0F}, {0.5F, 0.5F, 0.5F}), Intersection::inside,
              tag + "inside");
    // Along y the half extent is 1.0 for a half extent 0.7071 cube: the cube touches y = +-1 at its
    // corner.
    expectObb(frustum, rotatedBox({0.0F, 0.0F, -3.0F}, {0.8F, 0.8F, 0.5F}),
              Intersection::intersecting, tag + "its rotated corners reach beyond y");
    // The same box reaches 1.13 along x: centre at x = 3.2 leaves 2 - 3.2 = -1.2 < -1.13: outside.
    expectObb(frustum, rotatedBox({3.2F, 0.0F, -3.0F}, {0.8F, 0.8F, 0.5F}), Intersection::outside,
              tag + "rotated, beyond the right plane");
    // At 3.0 the corner reaches x = 3.0 - 1.13 = 1.87 < 2: straddling the right plane.
    expectObb(frustum, rotatedBox({3.0F, 0.0F, -3.0F}, {0.8F, 0.8F, 0.5F}),
              Intersection::intersecting, tag + "rotated, straddling the right plane");
    // Half extent 0.5 reaches 0.7071 along x: at x = 2.8 the distance to the plane is -0.8:
    // outside; at x = 2.6 it is -0.6 > -0.7071: its corner pokes through, intersecting.
    expectObb(frustum, rotatedBox({2.8F, 0.0F, -3.0F}, {0.5F, 0.5F, 0.5F}), Intersection::outside,
              tag + "reach 0.7071 < 0.8");
    expectObb(frustum, rotatedBox({2.6F, 0.0F, -3.0F}, {0.5F, 0.5F, 0.5F}),
              Intersection::intersecting, tag + "reach 0.7071 > 0.6");
  }
  // With identity axes an Obb classifies like the Aabb with the same extents, on random boxes.
  Lcg rng;
  const Frustum frustum = boxFrustum(true);
  int mismatches = 0;
  for (int sample = 0; sample < 3000; ++sample) {
    const Vec3 center{rng.next(-4.0F, 4.0F), rng.next(-3.0F, 3.0F), rng.next(-8.0F, 2.0F)};
    const Vec3 half{rng.next(0.0F, 2.0F), rng.next(0.0F, 2.0F), rng.next(0.0F, 2.0F)};
    const Obb obb{center, {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}, half};
    const Aabb aabb{sub(center, half), add(center, half)};
    mismatches += classify(frustum, obb) != classify(frustum, aabb) ? 1 : 0;
  }
  check(mismatches == 0, "an axis-aligned Obb classifies like the Aabb");
}

// ---------------------------------------------------------------------------------------------
// Conservativeness against sampled points (the no-false-outside rule)
// ---------------------------------------------------------------------------------------------

void testConservativeSamples() {
  Lcg rng;
  const Shape shape{1.5F, 1.0F, 1.0F, 20.0F};
  const Mat4 view = multiply(geometry_test::viewLookNegativeX(),
                             geometry_test::viewTranslation({-3.0F, 1.0F, 1.0F}));
  for (const Combo &combo : combos) {
    const Mat4 matrix = multiply(geometry_test::perspective(specOf(combo, false, shape)), view);
    const Frustum frustum = extractOrFail(matrix, optionsOf(combo, true), comboName(combo));
    int outside_boxes = 0;
    int inside_boxes = 0;
    for (int sample = 0; sample < 3000; ++sample) {
      const Vec3 center{rng.next(-30.0F, 10.0F), rng.next(-15.0F, 15.0F), rng.next(-15.0F, 15.0F)};
      const Vec3 half{rng.next(0.0F, 3.0F), rng.next(0.0F, 3.0F), rng.next(0.0F, 3.0F)};
      const Aabb box{sub(center, half), add(center, half)};
      const Intersection result = classify(frustum, box);
      bool any_inside = false;
      bool all_inside = true;
      for (int corner = 0; corner < 27; ++corner) {
        const auto fraction = [corner](int divisor) {
          return 0.5 * static_cast<double>((corner / divisor) % 3);
        };
        const Vec3d point{box.min[0] + (box.max[0] - box.min[0]) * fraction(1),
                          box.min[1] + (box.max[1] - box.min[1]) * fraction(3),
                          box.min[2] + (box.max[2] - box.min[2]) * fraction(9)};
        const double slack = clipSlack(matrix, combo.depth, point);
        any_inside = any_inside || slack > 1.0e-4;
        all_inside = all_inside && slack > -1.0e-4;
      }
      if (any_inside) {
        check(result != Intersection::outside,
              comboName(combo) + ": a box with a point inside the frustum is not outside");
      }
      if (result == Intersection::inside) {
        check(all_inside, comboName(combo) + ": an inside box has every sample inside");
      }
      outside_boxes += result == Intersection::outside ? 1 : 0;
      inside_boxes += result == Intersection::inside ? 1 : 0;
      // The sphere around the box is outside only if no sampled box point is inside it either.
      const Sphere around{
          center, std::sqrt(half[0] * half[0] + half[1] * half[1] + half[2] * half[2]) * 1.0001F};
      if (any_inside) {
        check(classify(frustum, around) != Intersection::outside,
              comboName(combo) + ": the bounding sphere of a visible box is not outside");
      }
    }
    check(outside_boxes > 100 && inside_boxes > 5,
          comboName(combo) + ": the sample has outside and inside boxes");
  }
}

} // namespace

int main() {
  testOptionsAndErrors();
  testOrthographicPlanes();
  testPerspectivePlanes();
  testInfiniteFarRule();
  testPointsAgainstReference();
  testNdcInterpolation();
  testCorners();
  testClassifyAabb();
  testClassifySphere();
  testClassifyObb();
  testConservativeSamples();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: frustum=PASS\n", test_name);
  return 0;
}
