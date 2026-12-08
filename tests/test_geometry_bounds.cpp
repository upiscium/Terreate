// #327: bounds computation, merge and transform of bounding volumes, and the matrix inverse
// (bounds.hpp, matrix_ops.hpp). CPU-only: this test links Terreate::Geometry alone (no Asset, no
// Vulkan, no display). Every expected value is computed by hand or by an independent binary64
// reference written in this file (not by the library); the golden hash pins the exact bits of a
// fixed sequence of results. Conventions: docs/architecture/geometry.md.
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry public headers must not pull in Vulkan or GLFW"
#endif

namespace {
using namespace terreate::geometry;

const char *test_name = "geometry.bounds";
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

// ---------------------------------------------------------------------------------------------
// Test helpers (independent of the library).
// ---------------------------------------------------------------------------------------------

using Vec3d = std::array<double, 3>;

Mat4 translationMatrix(const Vec3 &offset) {
  Mat4 m = identity();
  m[12] = offset[0];
  m[13] = offset[1];
  m[14] = offset[2];
  return m;
}

Mat4 scalingMatrix(const Vec3 &factors) {
  Mat4 m = identity();
  m[0] = factors[0];
  m[5] = factors[1];
  m[10] = factors[2];
  return m;
}

// A rotation about a unit axis by an angle (Rodrigues), rounded to float. Test-only: uses cos/sin.
Mat4 rotationMatrix(const Vec3d &axis, double angle) {
  const double c = std::cos(angle);
  const double s = std::sin(angle);
  const double t = 1.0 - c;
  const double x = axis[0];
  const double y = axis[1];
  const double z = axis[2];
  const double rows[3][3] = {{t * x * x + c, t * x * y - s * z, t * x * z + s * y},
                             {t * x * y + s * z, t * y * y + c, t * y * z - s * x},
                             {t * x * z - s * y, t * y * z + s * x, t * z * z + c}};
  Mat4 m = identity();
  for (std::size_t row = 0; row < 3; ++row) {
    for (std::size_t column = 0; column < 3; ++column) {
      m[column * 4 + row] = static_cast<float>(rows[row][column]);
    }
  }
  return m;
}

// The matrix applied to a point in binary64, in a different summation order than the library
// (translation first, columns last to first), so that the test is an independent reference.
Vec3d applyDouble(const Mat4 &m, const Vec3d &p) {
  Vec3d out{};
  for (std::size_t row = 0; row < 3; ++row) {
    double sum = static_cast<double>(m[12 + row]);
    sum += static_cast<double>(m[8 + row]) * p[2];
    sum += static_cast<double>(m[4 + row]) * p[1];
    sum += static_cast<double>(m[row]) * p[0];
    out[row] = sum;
  }
  return out;
}

std::array<Vec3d, 8> cornersOf(const Aabb &box) {
  std::array<Vec3d, 8> corners{};
  for (std::size_t index = 0; index < 8; ++index) {
    corners[index] = {static_cast<double>(((index & 1U) != 0U) ? box.max[0] : box.min[0]),
                      static_cast<double>(((index & 2U) != 0U) ? box.max[1] : box.min[1]),
                      static_cast<double>(((index & 4U) != 0U) ? box.max[2] : box.min[2])};
  }
  return corners;
}

struct BoxD {
  Vec3d min;
  Vec3d max;
};

// The exact box of the eight transformed corners, in binary64.
BoxD referenceTransformedBox(const Mat4 &m, const Aabb &box) {
  BoxD result{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
  for (const Vec3d &corner : cornersOf(box)) {
    const Vec3d moved = applyDouble(m, corner);
    for (std::size_t axis = 0; axis < 3; ++axis) {
      result.min[axis] = std::min(result.min[axis], moved[axis]);
      result.max[axis] = std::max(result.max[axis], moved[axis]);
    }
  }
  return result;
}

// The spacing of floats at `value` (one ulp).
double ulpOf(double value) {
  const auto f = static_cast<float>(std::fabs(value));
  return static_cast<double>(std::nextafter(f, kInf) - f);
}

// A linear congruential generator: fixed, exactly representable floats in [low, high).
class Lcg {
public:
  float next(float low, float high) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto top = static_cast<std::uint32_t>(state_ >> 40); // 24 bits
    return static_cast<float>(top) / 16777216.0F * (high - low) + low;
  }

private:
  std::uint64_t state_ = 0x2545F4914F6CDD1DULL;
};

// A random affine matrix: a rotation (unit axis from the generator) times per-axis scales in
// [0.5, 2], with a translation in [-10, 10]. Well conditioned (condition <= 4).
Mat4 randomAffine(Lcg &rng) {
  Vec3d axis{rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F) + 2.0F};
  const double norm = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
  for (double &component : axis) {
    component /= norm;
  }
  const Mat4 rotation = rotationMatrix(axis, static_cast<double>(rng.next(-3.0F, 3.0F)));
  const Mat4 scaling =
      scalingMatrix({rng.next(0.5F, 2.0F), rng.next(0.5F, 2.0F), rng.next(0.5F, 2.0F)});
  return multiply(translationMatrix(
                      {rng.next(-10.0F, 10.0F), rng.next(-10.0F, 10.0F), rng.next(-10.0F, 10.0F)}),
                  multiply(rotation, scaling));
}

// A random general 4x4 matrix, diagonally dominant so that it is well conditioned.
Mat4 randomGeneral(Lcg &rng) {
  Mat4 m{};
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      m[column * 4 + row] = rng.next(-1.0F, 1.0F) + (row == column ? 3.0F : 0.0F);
    }
  }
  return m;
}

// The largest |a * b - identity| element, in binary64.
double identityResidual(const Mat4 &a, const Mat4 &b) {
  double worst = 0.0;
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      double sum = 0.0;
      for (std::size_t k = 0; k < 4; ++k) {
        sum += static_cast<double>(a[k * 4 + row]) * static_cast<double>(b[column * 4 + k]);
      }
      worst = std::max(worst, std::fabs(sum - (row == column ? 1.0 : 0.0)));
    }
  }
  return worst;
}

// ---------------------------------------------------------------------------------------------
// computeAabb
// ---------------------------------------------------------------------------------------------

void testComputeAabb() {
  // Three vertices, stride 3: min (-1, -2, 0), max (4, 5, 7).
  const std::array<float, 9> tight{1, 2, 3, -1, 5, 0, 4, -2, 7};
  const auto box = computeAabb(tight, 3);
  check(box.has_value() && box->min == Vec3{-1, -2, 0} && box->max == Vec3{4, 5, 7},
        "computeAabb, stride 3");

  // Interleaved stride 5: the two floats after each position are ignored, even NaN and huge ones.
  const std::array<float, 10> interleaved{1, 2, 3, 1000, kNaN, -1, 5, 0, -1000, kInf};
  const auto inter = computeAabb(interleaved, 5);
  check(inter.has_value() && inter->min == Vec3{-1, 2, 0} && inter->max == Vec3{1, 5, 3},
        "computeAabb ignores the floats after the position");

  // A single vertex is a zero-size box.
  const std::array<float, 3> one{2, 3, 4};
  const auto point = computeAabb(one, 3);
  check(point.has_value() && point->min == point->max && point->min == Vec3{2, 3, 4},
        "one vertex is a point box");

  // The cube of Asset's box primitive (side 1, centred at the origin) and the extreme points of a
  // sphere of radius 1: the bounds are computed by hand, with no Asset include.
  std::vector<float> cube;
  for (int corner = 0; corner < 8; ++corner) {
    cube.push_back((corner & 1) != 0 ? 0.5F : -0.5F);
    cube.push_back((corner & 2) != 0 ? 0.5F : -0.5F);
    cube.push_back((corner & 4) != 0 ? 0.5F : -0.5F);
  }
  const auto cube_box = computeAabb(cube, 3);
  check(cube_box.has_value() && cube_box->min == Vec3{-0.5F, -0.5F, -0.5F} &&
            cube_box->max == Vec3{0.5F, 0.5F, 0.5F},
        "the unit cube");
  const std::array<float, 18> sphere{0, 1, 0, 0, -1, 0, 1, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, -1};
  const auto sphere_box = computeAabb(sphere, 3);
  check(sphere_box.has_value() && sphere_box->min == Vec3{-1, -1, -1} &&
            sphere_box->max == Vec3{1, 1, 1},
        "the extreme points of a unit sphere");

  // Errors.
  check(hasError(computeAabb(std::span<const float>{}, 3), GeometryError::invalid_extent),
        "empty positions");
  check(hasError(computeAabb(tight, 2), GeometryError::invalid_option), "stride below 3");
  check(hasError(computeAabb(tight, 0), GeometryError::invalid_option), "stride 0");
  check(hasError(computeAabb(std::span<const float>(tight).first(8), 3),
                 GeometryError::invalid_option),
        "size not a multiple of the stride");
  check(hasError(computeAabb(std::span<const float>(tight).first(4), 3),
                 GeometryError::invalid_option),
        "a trailing partial vertex");
  const std::array<float, 6> with_nan{0, 0, 0, 1, kNaN, 1};
  const std::array<float, 6> with_inf{0, 0, 0, 1, 1, -kInf};
  check(hasError(computeAabb(with_nan, 3), GeometryError::non_finite_input), "NaN position");
  check(hasError(computeAabb(with_inf, 3), GeometryError::non_finite_input), "infinite position");
  // A misaligned span: a stride-3 view that starts one float in is a different (valid) layout, and
  // a size that is not a multiple is refused; the data itself is not reinterpreted.
  const std::array<float, 10> shifted{99, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  const auto misaligned = computeAabb(std::span<const float>(shifted).subspan(1), 3);
  check(misaligned.has_value() && misaligned->min == Vec3{1, 2, 3} &&
            misaligned->max == Vec3{7, 8, 9},
        "a span that starts at an offset is read from its first element");
  check(hasError(computeAabb(shifted, 3), GeometryError::invalid_option),
        "ten floats are not a multiple of 3");

  // Indexed.
  const std::array<float, 12> vertices{0, 0, 0, 10, 0, 0, 0, 20, 0, 0, 0, 30};
  const std::array<std::uint16_t, 5> narrow{0, 1, 2, 3, 1};
  const std::array<std::uint32_t, 5> wide{0, 1, 2, 3, 1};
  const auto all16 =
      computeAabb(vertices, 3, IndexSpan{std::span<const std::uint16_t>(narrow)}, 0, 5);
  check(all16.has_value() && all16->min == Vec3{0, 0, 0} && all16->max == Vec3{10, 20, 30},
        "indexed, u16, all indices");
  const auto sub32 =
      computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(wide)}, 1, 2);
  check(sub32.has_value() && sub32->min == Vec3{0, 0, 0} && sub32->max == Vec3{10, 20, 0},
        "indexed, u32, a sub-range (indices 1 and 2)");
  const auto last = computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(wide)}, 4, 1);
  check(last.has_value() && last->min == Vec3{10, 0, 0} && last->max == Vec3{10, 0, 0},
        "indexed, the last index only");
  // An unreferenced vertex is ignored, even when it is not finite.
  const std::array<float, 9> unreferenced{0, 0, 0, kNaN, kNaN, kNaN, 1, 1, 1};
  const std::array<std::uint16_t, 2> pair{0, 2};
  const auto skipped =
      computeAabb(unreferenced, 3, IndexSpan{std::span<const std::uint16_t>(pair)}, 0, 2);
  check(skipped.has_value() && skipped->max == Vec3{1, 1, 1},
        "an unreferenced NaN vertex is ignored");
  const std::array<std::uint16_t, 2> hits_nan{0, 1};
  check(hasError(
            computeAabb(unreferenced, 3, IndexSpan{std::span<const std::uint16_t>(hits_nan)}, 0, 2),
            GeometryError::non_finite_input),
        "a referenced NaN vertex");

  // Index errors.
  const std::array<std::uint16_t, 3> bad16{0, 4, 1}; // vertex count is 4: index 4 is out of range
  const std::array<std::uint32_t, 2> bad32{3, 0xFFFFFFFFU};
  check(hasError(computeAabb(vertices, 3, IndexSpan{std::span<const std::uint16_t>(bad16)}, 0, 3),
                 GeometryError::index_out_of_range),
        "u16 index equal to the vertex count");
  check(
      computeAabb(vertices, 3, IndexSpan{std::span<const std::uint16_t>(bad16)}, 0, 1).has_value(),
      "the out-of-range index is outside the requested range");
  check(hasError(computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(bad32)}, 0, 2),
                 GeometryError::index_out_of_range),
        "u32 index 0xFFFFFFFF");
  check(hasError(computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(wide)}, 3, 3),
                 GeometryError::index_out_of_range),
        "range past the end of the index span");
  check(hasError(computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(wide)}, 6, 1),
                 GeometryError::index_out_of_range),
        "first past the end of the index span");
  check(hasError(computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(wide)},
                             std::numeric_limits<std::size_t>::max(), 2),
                 GeometryError::index_out_of_range),
        "first + count that would overflow");
  check(hasError(computeAabb(vertices, 3, IndexSpan{std::span<const std::uint32_t>(wide)}, 0, 0),
                 GeometryError::invalid_extent),
        "an index count of zero");
  // Indexed with an interleaved stride of 5: the vertex offset is index * 5.
  const std::array<float, 15> padded{0, 0, 0, 9, 9, 1, 2, 3, 9, 9, -4, 5, 6, 9, 9};
  const std::array<std::uint16_t, 2> padded_indices{2, 1};
  const auto interleaved_box =
      computeAabb(padded, 5, IndexSpan{std::span<const std::uint16_t>(padded_indices)}, 0, 2);
  check(interleaved_box.has_value() && interleaved_box->min == Vec3{-4, 2, 3} &&
            interleaved_box->max == Vec3{1, 5, 6},
        "indexed, stride 5");
  check(hasError(computeAabb(vertices, 2, IndexSpan{std::span<const std::uint32_t>(wide)}, 0, 1),
                 GeometryError::invalid_option),
        "indexed, stride below 3");
  check(hasError(computeAabb(std::span<const float>{}, 3,
                             IndexSpan{std::span<const std::uint32_t>(wide)}, 0, 1),
                 GeometryError::index_out_of_range),
        "indexed, no vertex at all");
}

// ---------------------------------------------------------------------------------------------
// merge, contains, overlaps, sphere conversions
// ---------------------------------------------------------------------------------------------

void testBoxOperations() {
  const Aabb a{{0, 0, 0}, {2, 2, 2}};
  const Aabb b{{1, -1, 1}, {3, 1, 5}};
  const Aabb merged = merge(a, b);
  check(merged.min == Vec3{0, -1, 0} && merged.max == Vec3{3, 2, 5}, "merge of overlapping boxes");
  check(merge(a, a).min == a.min && merge(a, a).max == a.max, "merge with itself");
  const Aabb far{{10, 10, 10}, {11, 11, 11}};
  check(merge(a, far).min == Vec3{0, 0, 0} && merge(a, far).max == Vec3{11, 11, 11},
        "merge of disjoint boxes spans the gap");

  const Aabb grown = expand(a, {-1, 5, 1});
  check(grown.min == Vec3{-1, 0, 0} && grown.max == Vec3{2, 5, 2}, "expand by a point");
  check(expand(a, {1, 1, 1}).min == a.min && expand(a, {1, 1, 1}).max == a.max,
        "expand by an inside point does nothing");

  check(contains(a, Vec3{1, 1, 1}), "point inside");
  check(contains(a, Vec3{0, 0, 0}) && contains(a, Vec3{2, 2, 2}) && contains(a, Vec3{2, 0, 1}),
        "points on the faces and corners are inside (inclusive)");
  check(!contains(a, Vec3{2.0001F, 1, 1}) && !contains(a, Vec3{1, -0.0001F, 1}),
        "points just outside");
  check(!contains(a, Vec3{kNaN, 1, 1}), "a NaN point is not contained");
  check(contains(a, a), "a box contains itself");
  check(contains(a, Aabb{{0.5F, 0.5F, 0.5F}, {1, 1, 1}}), "nested box");
  check(contains(a, Aabb{{0, 0, 0}, {2, 2, 1}}), "nested box sharing faces");
  check(!contains(Aabb{{0.5F, 0.5F, 0.5F}, {1, 1, 1}}, a),
        "the inner box does not contain the outer");
  check(!contains(a, b), "partially overlapping boxes do not contain each other");

  check(overlaps(a, b) && overlaps(b, a), "overlapping boxes");
  check(overlaps(a, Aabb{{2, 0, 0}, {3, 2, 2}}), "touching on a face overlaps");
  check(overlaps(a, Aabb{{2, 2, 2}, {3, 3, 3}}), "touching at a corner overlaps");
  check(overlaps(a, Aabb{{2, 2, 0}, {3, 3, 2}}), "touching along an edge overlaps");
  check(!overlaps(a, Aabb{{2.0001F, 0, 0}, {3, 2, 2}}), "a small gap does not overlap");
  check(!overlaps(a, far) && !overlaps(far, a), "disjoint boxes");
  check(overlaps(a, Aabb{{0.5F, 0.5F, 0.5F}, {1, 1, 1}}), "nested boxes overlap");
  check(!overlaps(a, Aabb{{0, 0, 3}, {2, 2, 4}}), "disjoint on one axis only");

  const Aabb off{{1, 2, 3}, {4, 6, 9}};
  check(aabbCenter(off) == Vec3{2.5F, 4, 6} && aabbHalfExtent(off) == Vec3{1.5F, 2, 3},
        "center and half extent");
  // The centre of a box from -3e38 to 3e38 does not overflow.
  const Aabb wide{{-3.0e38F, -3.0e38F, -3.0e38F}, {3.0e38F, 3.0e38F, 3.0e38F}};
  check(aabbCenter(wide) == Vec3{0, 0, 0}, "center of a huge box");
}

void testSphereOperations() {
  // Disjoint, along x: distance 4, radii 1 and 1 -> centre (2, 0, 0), radius 3.
  const Sphere left{{0, 0, 0}, 1};
  const Sphere right{{4, 0, 0}, 1};
  const Sphere both = merge(left, right);
  check(both.center == Vec3{2, 0, 0} && both.radius == 3.0F, "merge of two disjoint spheres");
  const Sphere reversed = merge(right, left);
  check(reversed.center == Vec3{2, 0, 0} && reversed.radius == 3.0F, "merge is symmetric here");

  // Different radii: r1 = 1 at 0, r2 = 3 at (6, 0, 0). Extent -1 .. 9 -> centre 4, radius 5.
  const Sphere unequal = merge(Sphere{{0, 0, 0}, 1}, Sphere{{6, 0, 0}, 3});
  check(unequal.center == Vec3{4, 0, 0} && unequal.radius == 5.0F, "merge of unequal spheres");

  // Nested: the larger sphere is returned unchanged.
  const Sphere big{{0, 0, 0}, 5};
  const Sphere small{{1, 0, 0}, 1};
  check(merge(big, small).center == big.center && merge(big, small).radius == 5.0F,
        "a sphere containing the other");
  check(merge(small, big).center == big.center && merge(small, big).radius == 5.0F,
        "nested, arguments swapped");
  // Internally tangent: the small one touches the big one from inside.
  const Sphere tangent{{4, 0, 0}, 1};
  check(merge(big, tangent).radius == 5.0F && merge(big, tangent).center == big.center,
        "internally tangent");
  // Equal spheres.
  check(merge(big, big).center == big.center && merge(big, big).radius == 5.0F, "equal spheres");
  // Zero radius: two points, and a point inside a sphere.
  const Sphere points = merge(Sphere{{0, 0, 0}, 0}, Sphere{{2, 0, 0}, 0});
  check(points.center == Vec3{1, 0, 0} && points.radius == 1.0F, "two points");
  check(merge(big, Sphere{{1, 0, 0}, 0}).radius == 5.0F, "a point inside a sphere");
  check(merge(Sphere{{3, 4, 0}, 0}, Sphere{{3, 4, 0}, 0}).radius == 0.0F, "the same point twice");

  // Containment of both inputs for 500 random pairs, and near-minimality: the radius is not above
  // (d + r1 + r2) / 2 by more than a few ulps.
  Lcg rng;
  bool contained = true;
  bool tight = true;
  for (int round = 0; round < 500; ++round) {
    const Sphere first{{rng.next(-20, 20), rng.next(-20, 20), rng.next(-20, 20)}, rng.next(0, 5)};
    const Sphere second{{rng.next(-20, 20), rng.next(-20, 20), rng.next(-20, 20)}, rng.next(0, 5)};
    const Sphere result = merge(first, second);
    for (const Sphere &input : {first, second}) {
      const double dx =
          static_cast<double>(result.center[0]) - static_cast<double>(input.center[0]);
      const double dy =
          static_cast<double>(result.center[1]) - static_cast<double>(input.center[1]);
      const double dz =
          static_cast<double>(result.center[2]) - static_cast<double>(input.center[2]);
      const double reach =
          std::sqrt(dx * dx + dy * dy + dz * dz) + static_cast<double>(input.radius);
      contained = contained && reach <= static_cast<double>(result.radius);
    }
    const double ex = static_cast<double>(second.center[0]) - static_cast<double>(first.center[0]);
    const double ey = static_cast<double>(second.center[1]) - static_cast<double>(first.center[1]);
    const double ez = static_cast<double>(second.center[2]) - static_cast<double>(first.center[2]);
    const double d = std::sqrt(ex * ex + ey * ey + ez * ez);
    const double exact = std::max(
        {(d + static_cast<double>(first.radius) + static_cast<double>(second.radius)) * 0.5,
         static_cast<double>(first.radius), static_cast<double>(second.radius)});
    tight = tight && static_cast<double>(result.radius) <= exact + 4.0 * ulpOf(exact);
  }
  check(contained, "random merged spheres contain both inputs");
  check(tight, "random merged spheres are within 4 ulps of the smallest sphere");

  // aabbToSphere: the cube 0..2 x 0..4 x 0..4 has centre (1, 2, 2) and half diagonal 3 (exact).
  const Sphere enclosing = aabbToSphere(Aabb{{0, 0, 0}, {2, 4, 4}});
  check(enclosing.center == Vec3{1, 2, 2} && enclosing.radius == 3.0F, "aabbToSphere, exact case");
  // The cube -1..1: half diagonal sqrt(3), not a float: the radius is rounded up.
  const Sphere cube = aabbToSphere(Aabb{{-1, -1, -1}, {1, 1, 1}});
  const double root3 = std::sqrt(3.0);
  check(cube.center == Vec3{0, 0, 0} && static_cast<double>(cube.radius) >= root3 &&
            static_cast<double>(cube.radius) <= root3 + 2.0 * ulpOf(root3),
        "aabbToSphere, radius rounded up");
  check(aabbToSphere(Aabb{{3, 3, 3}, {3, 3, 3}}).radius == 0.0F, "aabbToSphere of a point box");

  // sphereToAabb: exact for representable values; the box contains the sphere.
  const Aabb around = sphereToAabb(Sphere{{1, 2, 3}, 0.5F});
  check(around.min == Vec3{0.5F, 1.5F, 2.5F} && around.max == Vec3{1.5F, 2.5F, 3.5F},
        "sphereToAabb, exact case");
  const Aabb thin = sphereToAabb(Sphere{{0.1F, 0.2F, 0.3F}, 0.1F});
  check(static_cast<double>(thin.min[0]) <= static_cast<double>(0.1F) - static_cast<double>(0.1F) &&
            static_cast<double>(thin.max[1]) >=
                static_cast<double>(0.2F) + static_cast<double>(0.1F),
        "sphereToAabb rounds outward");
}

// ---------------------------------------------------------------------------------------------
// obbToAabb, transformAabb, transformSphere, transformObb
// ---------------------------------------------------------------------------------------------

void testObb() {
  // An axis-aligned box.
  const Obb straight{{1, 2, 3}, {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}, {1, 2, 3}};
  const Aabb straight_box = obbToAabb(straight);
  check(straight_box.min == Vec3{0, 0, 0} && straight_box.max == Vec3{2, 4, 6},
        "obbToAabb, aligned");
  // Rotated 90 degrees about z (axis 0 -> +y, axis 1 -> -x): the x extent comes from
  // half_extent[1].
  const Obb quarter{{1, 2, 3}, {Vec3{0, 1, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1}}, {1, 2, 3}};
  const Aabb quarter_box = obbToAabb(quarter);
  check(quarter_box.min == Vec3{-1, 1, 0} && quarter_box.max == Vec3{3, 3, 6},
        "obbToAabb, quarter turn is exact");
  // 45 degrees about z, unit half extents (1, 1, 1): x and y extents are sqrt(2) rounded up.
  const auto h = static_cast<float>(std::sqrt(0.5));
  const Obb eighth{{0, 0, 0}, {Vec3{h, h, 0}, Vec3{-h, h, 0}, Vec3{0, 0, 1}}, {1, 1, 1}};
  const Aabb eighth_box = obbToAabb(eighth);
  const double hd = static_cast<double>(h);
  check(static_cast<double>(eighth_box.max[0]) >= 2.0 * hd &&
            static_cast<double>(eighth_box.max[0]) <= 2.0 * hd + 2.0 * ulpOf(2.0 * hd) &&
            eighth_box.min[0] == -eighth_box.max[0] && eighth_box.max[2] == 1.0F,
        "obbToAabb, 45 degrees");

  const Mat4 turn = rotationMatrix({0, 0, 1}, 1.5707963267948966);
  // transformObb: uniform scale 2 times a rotation of 30 degrees, plus a translation.
  const Mat4 similarity =
      multiply(translationMatrix({5, 6, 7}),
               multiply(rotationMatrix({0, 0, 1}, 0.5235987755982988), scalingMatrix({2, 2, 2})));
  const auto moved = transformObb(similarity, straight);
  if (check(moved.has_value(), "transformObb accepts a similarity")) {
    const Vec3 expected_center = transformPoint(similarity, straight.center);
    check(moved->center == expected_center, "transformObb centre");
    check(std::fabs(static_cast<double>(moved->half_extent[0]) - 2.0) <= 1.0e-6 &&
              std::fabs(static_cast<double>(moved->half_extent[1]) - 4.0) <= 1.0e-6 &&
              std::fabs(static_cast<double>(moved->half_extent[2]) - 6.0) <= 1.0e-6,
          "transformObb scales the half extents by the uniform scale");
    check(validate(*moved).has_value(), "the transformed box is a valid Obb");
    // Every transformed corner of the original box lies in the new box (to float accuracy).
    const Aabb original = obbToAabb(straight);
    const Aabb bound = obbToAabb(*moved);
    bool inside = true;
    for (const Vec3d &corner : cornersOf(original)) {
      const Vec3d image = applyDouble(similarity, corner);
      for (std::size_t axis = 0; axis < 3; ++axis) {
        inside = inside && image[axis] >= static_cast<double>(bound.min[axis]) - 1.0e-4 &&
                 image[axis] <= static_cast<double>(bound.max[axis]) + 1.0e-4;
      }
    }
    check(inside, "the transformed corners are inside the bound of the new box");
    // The new axes are the images of the old ones: the first axis is the rotation of +x by 30
    // degrees.
    check(std::fabs(static_cast<double>(moved->axes[0][0]) - std::cos(0.5235987755982988)) <=
                  1.0e-6 &&
              std::fabs(static_cast<double>(moved->axes[0][1]) - std::sin(0.5235987755982988)) <=
                  1.0e-6,
          "transformObb rotates the axes");
  }
  // A quarter-turn with scale 1 maps axes exactly.
  const auto quarter_moved = transformObb(turn, straight);
  check(quarter_moved.has_value() &&
            std::fabs(static_cast<double>(quarter_moved->axes[0][1]) - 1.0) <= 1.0e-7,
        "transformObb by a quarter turn");
  // A reflection (scale -1 on x) is a valid similarity (a mirrored axis set is a valid Obb).
  check(transformObb(scalingMatrix({-1, 1, 1}), straight).has_value(), "a reflection is accepted");
  check(transformObb(scalingMatrix({-3, 3, 3}), straight).has_value(), "a negative uniform scale");

  // Rejected.
  check(hasError(transformObb(scalingMatrix({2, 1, 1}), straight), GeometryError::invalid_matrix),
        "a non-uniform scale is rejected");
  Mat4 shear = identity();
  shear[4] = 0.5F; // x' = x + 0.5 y
  check(hasError(transformObb(shear, straight), GeometryError::invalid_matrix),
        "a shear is rejected");
  Mat4 projective = identity();
  projective[11] = -1.0F;
  check(hasError(transformObb(projective, straight), GeometryError::invalid_matrix),
        "a projective matrix is rejected");
  check(hasError(transformObb(scalingMatrix({0, 0, 0}), straight), GeometryError::invalid_matrix),
        "a zero linear part is rejected");
  Mat4 nearly = scalingMatrix({1, 1.00001F, 1}); // 1e-5 relative: just above the tolerance
  check(hasError(transformObb(nearly, straight), GeometryError::invalid_matrix),
        "a scale deviation above similarity_tolerance is rejected");
  check(transformObb(scalingMatrix({1, 1.000001F, 1}), straight).has_value(),
        "a scale deviation of 1e-6 is accepted");
  Mat4 bad = identity();
  bad[0] = kNaN;
  check(hasError(transformObb(bad, straight), GeometryError::non_finite_input), "NaN matrix");
  Obb stretched_axis = straight;
  stretched_axis.axes[0] = {2, 0, 0};
  check(hasError(transformObb(identity(), stretched_axis), GeometryError::invalid_axes),
        "a non-unit axis is refused (the box would shrink)");
  Obb negative = straight;
  negative.half_extent[1] = -1.0F;
  check(hasError(transformObb(identity(), negative), GeometryError::invalid_extent),
        "negative half extent");
  Obb nan_box = straight;
  nan_box.center[0] = kNaN;
  check(hasError(transformObb(identity(), nan_box), GeometryError::non_finite_input), "NaN box");
}

void testTransformAabb() {
  const Aabb box{{1, 2, 3}, {4, 6, 9}};
  const auto same = transformAabb(identity(), box);
  check(same.has_value() && same->min == box.min && same->max == box.max, "identity");

  const auto moved = transformAabb(translationMatrix({10, -20, 0.5F}), box);
  check(moved.has_value() && moved->min == Vec3{11, -18, 3.5F} && moved->max == Vec3{14, -14, 9.5F},
        "translation is exact");

  // 90 degrees about z (column-major: column 0 = (0, 1, 0), column 1 = (-1, 0, 0)):
  // x' = -y in [-6, -2], y' = x in [1, 4], z' = z.
  Mat4 about_z = identity();
  about_z[0] = 0;
  about_z[1] = 1;
  about_z[4] = -1;
  about_z[5] = 0;
  const auto rz = transformAabb(about_z, box);
  check(rz.has_value() && rz->min == Vec3{-6, 1, 3} && rz->max == Vec3{-2, 4, 9},
        "a quarter turn about z is exact");
  // 90 degrees about x: y' = -z in [-9, -3], z' = y in [2, 6].
  Mat4 about_x = identity();
  about_x[5] = 0;
  about_x[6] = 1;
  about_x[9] = -1;
  about_x[10] = 0;
  const auto rx = transformAabb(about_x, box);
  check(rx.has_value() && rx->min == Vec3{1, -9, 2} && rx->max == Vec3{4, -3, 6},
        "a quarter turn about x is exact");
  // 90 degrees about y: x' = z in [3, 9], z' = -x in [-4, -1].
  Mat4 about_y = identity();
  about_y[0] = 0;
  about_y[2] = -1;
  about_y[8] = 1;
  about_y[10] = 0;
  const auto ry = transformAabb(about_y, box);
  check(ry.has_value() && ry->min == Vec3{3, 2, -4} && ry->max == Vec3{9, 6, -1},
        "a quarter turn about y is exact");

  // Non-uniform scale including a negative one: x' = 2x in [2, 8], y' = -3y in [-18, -6],
  // z' = 0.5 z in [1.5, 4.5].
  const auto scaled = transformAabb(scalingMatrix({2, -3, 0.5F}), box);
  check(scaled.has_value() && scaled->min == Vec3{2, -18, 1.5F} && scaled->max == Vec3{8, -6, 4.5F},
        "non-uniform scale with a negative factor");
  // A zero scale collapses an axis to the translation.
  const auto flat = transformAabb(scalingMatrix({1, 0, 1}), box);
  check(flat.has_value() && flat->min[1] == 0.0F && flat->max[1] == 0.0F, "a zero scale");

  // General rotations and shears against the eight corners in binary64: the result contains every
  // corner and exceeds the exact box by at most 2 ulps per face (one for the rounding outward of
  // the binary64 value, one for the error of the binary64 sums).
  Lcg rng;
  bool contains_all = true;
  bool tight = true;
  double worst_excess = 0.0;
  for (int round = 0; round < 300; ++round) {
    Mat4 m = randomAffine(rng);
    if (round % 3 == 0) {
      m[4] += 0.3F; // a shear
    }
    const Aabb source{{rng.next(-5, 0), rng.next(-5, 0), rng.next(-5, 0)},
                      {rng.next(0, 5), rng.next(0, 5), rng.next(0, 5)}};
    const auto result = transformAabb(m, source);
    if (!check(result.has_value(), "transformAabb of a random affine matrix")) {
      continue;
    }
    const BoxD exact = referenceTransformedBox(m, source);
    for (std::size_t axis = 0; axis < 3; ++axis) {
      const auto lo = static_cast<double>(result->min[axis]);
      const auto hi = static_cast<double>(result->max[axis]);
      contains_all = contains_all && lo <= exact.min[axis] && hi >= exact.max[axis];
      const double excess = std::max(exact.min[axis] - lo, hi - exact.max[axis]);
      worst_excess = std::max(worst_excess, excess / ulpOf(std::max(std::fabs(lo), std::fabs(hi))));
      tight = tight && exact.min[axis] - lo <= 2.0 * ulpOf(lo) &&
              hi - exact.max[axis] <= 2.0 * ulpOf(hi);
    }
  }
  check(contains_all, "the result contains the eight corners computed in binary64");
  check(tight, "the over-coverage is at most 2 ulps per face");
  std::printf("%s: info: worst transformAabb over-coverage %.3f ulp\n", test_name, worst_excess);

  // Rejections.
  Mat4 projection = identity();
  projection[11] = -1.0F;
  projection[15] = 0.0F;
  check(hasError(transformAabb(projection, box), GeometryError::invalid_matrix),
        "a projection matrix");
  Mat4 w_scaled = identity();
  w_scaled[15] = 2.0F;
  check(hasError(transformAabb(w_scaled, box), GeometryError::invalid_matrix), "w != 1");
  Mat4 slightly_off = identity();
  slightly_off[3] = 5.0e-7F;
  check(transformAabb(slightly_off, box).has_value(), "a bottom row within the tolerance");
  slightly_off[3] = 5.0e-6F;
  check(hasError(transformAabb(slightly_off, box), GeometryError::invalid_matrix),
        "a bottom row beyond the tolerance");
  Mat4 nan_matrix = identity();
  nan_matrix[12] = kNaN;
  check(hasError(transformAabb(nan_matrix, box), GeometryError::non_finite_input), "NaN matrix");
  check(hasError(transformAabb(identity(), Aabb{{kNaN, 0, 0}, {1, 1, 1}}),
                 GeometryError::non_finite_input),
        "NaN box");
  check(hasError(transformAabb(identity(), Aabb{{2, 0, 0}, {1, 1, 1}}),
                 GeometryError::invalid_extent),
        "inverted box");
  check(hasError(
            transformAabb(scalingMatrix({1.0e38F, 1, 1}), Aabb{{-1.0e38F, 0, 0}, {1.0e38F, 1, 1}}),
            GeometryError::non_finite_input),
        "a result that does not fit in a float");
}

void testTransformSphere() {
  const Sphere sphere{{1, 2, 3}, 2};
  const auto same = transformSphere(identity(), sphere);
  check(same.has_value() && same->center == sphere.center && same->radius == 2.0F, "identity");
  const auto moved = transformSphere(translationMatrix({10, 0, -3}), sphere);
  check(moved.has_value() && moved->center == Vec3{11, 2, 0} && moved->radius == 2.0F,
        "translation is exact");
  const auto doubled = transformSphere(scalingMatrix({3, 3, 3}), sphere);
  check(doubled.has_value() && doubled->center == Vec3{3, 6, 9} && doubled->radius == 6.0F,
        "uniform scale 3");
  const auto mirrored = transformSphere(scalingMatrix({-2, -2, -2}), sphere);
  check(mirrored.has_value() && mirrored->radius == 4.0F, "a negative uniform scale");
  // The non-uniform case uses the largest stretch: diag(2, 1, 1) gives the factor 2.
  const auto stretched = transformSphere(scalingMatrix({2, 1, 0.5F}), sphere);
  check(stretched.has_value() && stretched->radius == 4.0F,
        "a non-uniform scale uses the largest factor");

  // Conservative containment: points on the sphere map inside the transformed sphere, also for a
  // non-uniform scale applied after a rotation (where the largest column norm would be too small).
  Lcg rng;
  bool contained = true;
  bool tight_similarity = true;
  for (int round = 0; round < 200; ++round) {
    const bool similar = round % 2 == 0;
    Mat4 m = randomAffine(rng);
    if (similar) {
      const double scale_factor = static_cast<double>(rng.next(0.5F, 3.0F));
      Vec3d axis{rng.next(-1, 1), rng.next(-1, 1), rng.next(1, 2)};
      const double norm = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
      for (double &component : axis) {
        component /= norm;
      }
      const auto uniform = static_cast<float>(scale_factor);
      m = multiply(translationMatrix({rng.next(-10, 10), rng.next(-10, 10), rng.next(-10, 10)}),
                   multiply(rotationMatrix(axis, static_cast<double>(rng.next(-3, 3))),
                            scalingMatrix({uniform, uniform, uniform})));
    }
    const Sphere source{{rng.next(-5, 5), rng.next(-5, 5), rng.next(-5, 5)}, rng.next(0.1F, 4)};
    const auto result = transformSphere(m, source);
    if (!check(result.has_value(), "transformSphere of a random affine matrix")) {
      continue;
    }
    const Vec3d center = {static_cast<double>(result->center[0]),
                          static_cast<double>(result->center[1]),
                          static_cast<double>(result->center[2])};
    for (int sample = 0; sample < 40; ++sample) {
      Vec3d direction{rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)};
      const double norm = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] +
                                    direction[2] * direction[2]);
      if (norm < 1.0e-3) {
        continue;
      }
      Vec3d point{};
      for (std::size_t axis = 0; axis < 3; ++axis) {
        point[axis] = static_cast<double>(source.center[axis]) +
                      static_cast<double>(source.radius) * direction[axis] / norm;
      }
      const Vec3d image = applyDouble(m, point);
      const double dx = image[0] - center[0];
      const double dy = image[1] - center[1];
      const double dz = image[2] - center[2];
      contained = contained &&
                  std::sqrt(dx * dx + dy * dy + dz * dz) <= static_cast<double>(result->radius);
    }
    if (similar) {
      // For a uniform scale times a rotation the radius is the scale times the radius, to about
      // 1e-6 relative (the error of the float rotation matrix) plus the centre's rounding.
      const double scale_factor = std::sqrt(static_cast<double>(m[0]) * static_cast<double>(m[0]) +
                                            static_cast<double>(m[1]) * static_cast<double>(m[1]) +
                                            static_cast<double>(m[2]) * static_cast<double>(m[2]));
      tight_similarity =
          tight_similarity &&
          static_cast<double>(result->radius) <=
              static_cast<double>(source.radius) * scale_factor * (1.0 + 1.0e-6) + 1.0e-5;
    }
  }
  check(contained, "sampled points of the sphere map inside the transformed sphere");
  check(tight_similarity, "a similarity keeps the radius tight (scale * radius within 1e-6)");

  // The counter-example of the largest column norm: diag(2, 1, 1) * R(45 degrees about z). Its
  // columns have norm sqrt(2.5), but the largest stretch is 2.
  const Mat4 skewed =
      multiply(scalingMatrix({2, 1, 1}), rotationMatrix({0, 0, 1}, 0.7853981633974483));
  const auto skew = transformSphere(skewed, Sphere{{0, 0, 0}, 1});
  check(skew.has_value() && skew->radius >= 2.0F, "the radius covers the largest stretch of S * R");

  Mat4 projection = identity();
  projection[11] = -1.0F;
  check(hasError(transformSphere(projection, sphere), GeometryError::invalid_matrix), "projective");
  Mat4 nan_matrix = identity();
  nan_matrix[0] = kNaN;
  check(hasError(transformSphere(nan_matrix, sphere), GeometryError::non_finite_input),
        "NaN matrix");
  check(hasError(transformSphere(identity(), Sphere{{0, kNaN, 0}, 1}),
                 GeometryError::non_finite_input),
        "NaN sphere");
  check(hasError(transformSphere(identity(), Sphere{{0, 0, 0}, -1}), GeometryError::invalid_radius),
        "negative radius");
  check(hasError(
            transformSphere(scalingMatrix({1.0e38F, 1.0e38F, 1.0e38F}), Sphere{{0, 0, 0}, 1.0e38F}),
            GeometryError::non_finite_input),
        "a radius that does not fit in a float");
}

// ---------------------------------------------------------------------------------------------
// invert, invertAffine, transpose
// ---------------------------------------------------------------------------------------------

void testInvert() {
  const auto id = invert(identity());
  check(id.has_value() && *id == identity(), "inverse of the identity");
  const auto aid = invertAffine(identity());
  check(aid.has_value() && *aid == identity(), "invertAffine of the identity");

  const Mat4 move = translationMatrix({1, -2, 3});
  const auto back = invert(move);
  check(back.has_value() && *back == translationMatrix({-1, 2, -3}), "inverse of a translation");
  const auto aback = invertAffine(move);
  check(aback.has_value() && *aback == translationMatrix({-1, 2, -3}),
        "invertAffine of a translation");

  const auto scaled = invert(scalingMatrix({2, 4, 8}));
  check(scaled.has_value() && *scaled == scalingMatrix({0.5F, 0.25F, 0.125F}),
        "inverse of a scale");
  const auto negative = invertAffine(scalingMatrix({-2, 1, 0.5F}));
  check(negative.has_value() && *negative == scalingMatrix({-0.5F, 1, 2}),
        "inverse of a negative scale");

  // A quarter turn: the inverse is the transpose, exactly.
  Mat4 quarter = identity();
  quarter[0] = 0;
  quarter[1] = 1;
  quarter[4] = -1;
  quarter[5] = 0;
  const auto turned = invert(quarter);
  check(turned.has_value() && *turned == transpose(quarter),
        "inverse of a quarter turn is the transpose");
  check(transpose(transpose(move)) == move && transpose(move)[3] == 1.0F &&
            transpose(move)[12] == 0.0F,
        "transpose");

  // A rotation with translation and scale: the inverse composes to the identity.
  const Mat4 trs = multiply(translationMatrix({3, 4, 5}),
                            multiply(rotationMatrix({0, 0.6, 0.8}, 0.7), scalingMatrix({2, 3, 4})));
  const auto trs_inverse = invert(trs);
  check(trs_inverse.has_value() && identityResidual(trs, *trs_inverse) <= 2.0e-6,
        "the inverse of a translation-rotation-scale");

  // A projection matrix (not affine): invert works, invertAffine refuses.
  Mat4 projection{};
  projection[0] = 1.5F;
  projection[5] = -2.0F;
  projection[10] = -1.0020020F;
  projection[11] = -1.0F;
  projection[14] = -0.2002002F;
  const auto projection_inverse = invert(projection);
  check(projection_inverse.has_value() &&
            identityResidual(projection, *projection_inverse) <= 1.0e-5,
        "the inverse of a perspective projection");
  check(hasError(invertAffine(projection), GeometryError::invalid_matrix),
        "invertAffine refuses a projection");

  // 1000 random well-conditioned affine matrices and 1000 general ones: M * inverse(M) is the
  // identity within a stated bound, and invertAffine agrees with invert.
  Lcg rng;
  double worst_affine = 0.0;
  double worst_general = 0.0;
  double worst_disagreement = 0.0;
  bool all_ok = true;
  for (int round = 0; round < 1000; ++round) {
    const Mat4 m = randomAffine(rng);
    const auto general = invert(m);
    const auto affine = invertAffine(m);
    if (!general || !affine) {
      all_ok = false;
      continue;
    }
    worst_affine = std::max(worst_affine, identityResidual(m, *general));
    worst_affine = std::max(worst_affine, identityResidual(m, *affine));
    for (std::size_t k = 0; k < 16; ++k) {
      const double a = static_cast<double>((*general)[k]);
      const double b = static_cast<double>((*affine)[k]);
      worst_disagreement =
          std::max(worst_disagreement, std::fabs(a - b) / std::max(1.0, std::fabs(a)));
    }
    const Mat4 g = randomGeneral(rng);
    const auto g_inverse = invert(g);
    if (!g_inverse) {
      all_ok = false;
      continue;
    }
    worst_general = std::max(worst_general, identityResidual(g, *g_inverse));
  }
  check(all_ok, "every random well-conditioned matrix inverts");
  check(worst_affine <= 2.0e-6, "affine: |M * inverse(M) - I| <= 2e-6");
  check(worst_general <= 5.0e-7, "general: |M * inverse(M) - I| <= 5e-7");
  check(worst_disagreement <= 2.0e-6, "invertAffine agrees with invert within 2e-6 (relative)");
  std::printf("%s: info: worst residual affine %.3g general %.3g, invert vs invertAffine %.3g\n",
              test_name, worst_affine, worst_general, worst_disagreement);

  // Singular matrices.
  Mat4 zero_row = identity();
  zero_row[1] = 0;
  zero_row[5] = 0;
  zero_row[9] = 0;
  zero_row[13] = 0; // row 1 is all zero
  check(hasError(invert(zero_row), GeometryError::singular_matrix), "a zero row");
  check(hasError(invertAffine(zero_row), GeometryError::singular_matrix), "a zero row (affine)");
  Mat4 duplicate = identity();
  duplicate[1] = 1.0F; // row 1 becomes (1, 0, 0, 0), equal to row 0
  duplicate[5] = 0.0F;
  check(hasError(invert(duplicate), GeometryError::singular_matrix), "duplicate rows");
  Mat4 proportional = identity();
  proportional[0] = 1;
  proportional[4] = 2;
  proportional[8] = 3;
  proportional[1] = 3;
  proportional[5] = 6;
  proportional[9] = 9; // row 1 is three times row 0
  check(hasError(invert(proportional), GeometryError::singular_matrix), "proportional rows");
  check(hasError(invertAffine(proportional), GeometryError::singular_matrix),
        "proportional rows (affine)");
  Mat4 zeros{};
  check(hasError(invert(zeros), GeometryError::singular_matrix), "the zero matrix");
  check(hasError(invertAffine(zeros), GeometryError::invalid_matrix),
        "the zero matrix is not affine");
  check(hasError(invertAffine(scalingMatrix({0, 0, 0})), GeometryError::singular_matrix),
        "a zero linear part");

  // The threshold: a pivot of 1e-11 of the largest element is inverted, 1e-13 is singular.
  check(invert(scalingMatrix({1, 1, 1.0e-11F})).has_value(), "pivot 1e-11 is accepted");
  check(hasError(invert(scalingMatrix({1, 1, 1.0e-13F})), GeometryError::singular_matrix),
        "pivot 1e-13 is singular");
  check(invertAffine(scalingMatrix({1, 1, 1.0e-11F})).has_value(), "affine: 1e-11 is accepted");
  check(hasError(invertAffine(scalingMatrix({1, 1, 1.0e-13F})), GeometryError::singular_matrix),
        "affine: 1e-13 is singular");
  // The threshold is relative: a small uniform scale is fine, also with a large translation.
  Mat4 small = scalingMatrix({1.0e-6F, 1.0e-6F, 1.0e-6F});
  small[12] = 1.0e3F;
  check(invert(small).has_value() && invertAffine(small).has_value(),
        "a small scale far from the origin");
  // The inverse does not fit in a float.
  Mat4 tiny{};
  tiny[0] = 1.0e-39F;
  tiny[5] = 1.0e-39F;
  tiny[10] = 1.0e-39F;
  tiny[15] = 1.0e-39F; // every pivot is the largest element: only the overflow can refuse it
  check(hasError(invert(tiny), GeometryError::singular_matrix), "an inverse that overflows float");
  check(hasError(invertAffine(scalingMatrix({1.0e-39F, 1.0e-39F, 1.0e-39F})),
                 GeometryError::singular_matrix),
        "an inverse that overflows float (affine)");

  Mat4 nan_matrix = identity();
  nan_matrix[5] = kNaN;
  Mat4 inf_matrix = identity();
  inf_matrix[12] = kInf;
  check(hasError(invert(nan_matrix), GeometryError::non_finite_input), "NaN");
  check(hasError(invert(inf_matrix), GeometryError::non_finite_input), "infinity");
  check(hasError(invertAffine(nan_matrix), GeometryError::non_finite_input), "NaN (affine)");
}

// ---------------------------------------------------------------------------------------------
// Performance sanity and determinism
// ---------------------------------------------------------------------------------------------

void testPerformance() {
  const Mat4 m = multiply(translationMatrix({1, 2, 3}), rotationMatrix({0, 0.6, 0.8}, 0.4));
  Aabb box{{-1, -2, -3}, {4, 5, 6}};
  double checksum = 0.0;
  const auto start = std::chrono::steady_clock::now();
  constexpr int calls = 1000000;
  for (int call = 0; call < calls; ++call) {
    const auto result = transformAabb(m, box);
    if (!result) {
      check(false, "transformAabb failed in the performance loop");
      return;
    }
    checksum += static_cast<double>(result->max[0]);
    box.max[0] += 1.0e-6F;
  }
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("%s: info: 1e6 transformAabb calls in %.3f s (checksum %.1f)\n", test_name, seconds,
              checksum);
  // Loose: a build with sanitizers or no optimisation is still far below this.
  check(seconds < 30.0, "1e6 transformAabb calls take under 30 seconds");
}

constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
constexpr std::uint64_t fnv_prime = 1099511628211ULL;

void hashFloat(std::uint64_t &hash, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof bits);
  for (int shift = 0; shift < 32; shift += 8) {
    hash ^= static_cast<std::uint8_t>(bits >> shift);
    hash *= fnv_prime;
  }
}

void hashCode(std::uint64_t &hash, const terreate::Result<Mat4> &result) {
  if (result) {
    for (const float v : *result) {
      hashFloat(hash, v);
    }
  } else {
    hashFloat(hash, static_cast<float>(result.error().code().value()));
  }
}

// A fixed sequence of results: no libm transcendental function is involved (the similarity is a
// fixed 3-4-5 rotation), so the hash does not depend on a libm.
std::uint64_t goldenHash() {
  std::uint64_t hash = fnv_offset;
  Lcg rng;
  Mat4 rotation = identity();
  rotation[0] = 0.6F;
  rotation[1] = 0.8F;
  rotation[4] = -0.8F;
  rotation[5] = 0.6F;
  for (int round = 0; round < 64; ++round) {
    Mat4 m = identity();
    for (std::size_t column = 0; column < 3; ++column) {
      for (std::size_t row = 0; row < 3; ++row) {
        m[column * 4 + row] = rng.next(-2, 2);
      }
      m[12 + column] = rng.next(-8, 8);
    }
    const Aabb box{{rng.next(-4, 0), rng.next(-4, 0), rng.next(-4, 0)},
                   {rng.next(0, 4), rng.next(0, 4), rng.next(0, 4)}};
    const Sphere sphere{{rng.next(-4, 4), rng.next(-4, 4), rng.next(-4, 4)}, rng.next(0, 3)};
    const Sphere other{{rng.next(-4, 4), rng.next(-4, 4), rng.next(-4, 4)}, rng.next(0, 3)};
    const float uniform = rng.next(0.25F, 3.0F);
    const Mat4 similarity =
        multiply(translationMatrix({rng.next(-8, 8), rng.next(-8, 8), rng.next(-8, 8)}),
                 multiply(rotation, scalingMatrix({uniform, uniform, uniform})));
    const Obb obb{sphere.center,
                  {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}},
                  {rng.next(0, 2), rng.next(0, 2), rng.next(0, 2)}};

    if (const auto moved = transformAabb(m, box)) {
      for (const float v : moved->min) {
        hashFloat(hash, v);
      }
      for (const float v : moved->max) {
        hashFloat(hash, v);
      }
    }
    if (const auto moved = transformSphere(m, sphere)) {
      hashFloat(hash, moved->radius);
      for (const float v : moved->center) {
        hashFloat(hash, v);
      }
    }
    if (const auto moved = transformObb(similarity, obb)) {
      for (const float v : moved->half_extent) {
        hashFloat(hash, v);
      }
      for (const Vec3 &axis : moved->axes) {
        for (const float v : axis) {
          hashFloat(hash, v);
        }
      }
      for (const float v : moved->center) {
        hashFloat(hash, v);
      }
    }
    const Sphere merged = merge(sphere, other);
    hashFloat(hash, merged.radius);
    for (const float v : merged.center) {
      hashFloat(hash, v);
    }
    const Sphere around = aabbToSphere(box);
    hashFloat(hash, around.radius);
    const Aabb cube = sphereToAabb(sphere);
    for (const float v : cube.min) {
      hashFloat(hash, v);
    }
    for (const float v : cube.max) {
      hashFloat(hash, v);
    }
    const Aabb from_obb = obbToAabb(obb);
    hashFloat(hash, from_obb.max[0]);
    hashCode(hash, invert(m));
    hashCode(hash, invertAffine(similarity));
    std::array<float, 12> positions{};
    for (float &component : positions) {
      component = rng.next(-6, 6);
    }
    if (const auto bounds = computeAabb(positions, 3)) {
      hashFloat(hash, bounds->min[1]);
      hashFloat(hash, bounds->max[2]);
    }
  }
  return hash;
}

// Captured under Nix GCC with -ffp-contract=off. The same value is required under Debian GCC and
// with -ffp-contract=on/fast and -mfma: see docs/architecture/geometry.md, "Numerics".
constexpr std::uint64_t golden_hash = 0x7679035075d4fe45ULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  const std::uint64_t second = goldenHash();
  check(first == second, "the golden sequence is repeatable");
  std::printf("%s: info: golden=0x%016llx\n", test_name, static_cast<unsigned long long>(first));
  check(first == golden_hash, "the golden hash of the fixed sequence");
}

} // namespace

int main() {
  testComputeAabb();
  testBoxOperations();
  testSphereOperations();
  testObb();
  testTransformAabb();
  testTransformSphere();
  testInvert();
  testPerformance();
  testDeterminism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: bounds=PASS\n", test_name);
  return 0;
}
