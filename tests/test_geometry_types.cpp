// #326/#327: the CPU-only value types and helpers of Geometry (geometry_error.hpp, vector.hpp,
// matrix.hpp, shapes.hpp, intersection.hpp). This test links Terreate::Geometry alone; it needs no
// Asset, no Vulkan, no Graphics, no Platform and no display. Every expected value is computed by
// hand (see the comments), independently of the library; the golden hash pins the exact bits of a
// fixed sequence of results. Conventions: docs/architecture/geometry.md.
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/intersection.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry public headers must not pull in Vulkan or GLFW"
#endif

namespace {
using namespace terreate::geometry;

const char *test_name = "geometry.types";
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

// The same checks at compile time: the pure helpers are constexpr.
static_assert(dot({1.0F, 2.0F, 3.0F}, {4.0F, 5.0F, 6.0F}) == 32.0F);
static_assert(cross({1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}) == Vec3{0.0F, 0.0F, 1.0F});
static_assert(multiply(identity(), identity()) == identity());
static_assert(transformPoint(identity(), {1.0F, 2.0F, 3.0F}) == Vec3{1.0F, 2.0F, 3.0F});
static_assert(static_cast<int>(GeometryError::non_finite_input) == 1);
static_assert(static_cast<int>(GeometryError::zero_length_vector) == 6);
static_assert(static_cast<int>(Intersection::outside) == 0 &&
              static_cast<int>(Intersection::intersecting) == 1 &&
              static_cast<int>(Intersection::inside) == 2);

// A column-major matrix with the given translation (elements 12..14).
Mat4 translation(const Vec3 &offset) {
  Mat4 m = identity();
  m[12] = offset[0];
  m[13] = offset[1];
  m[14] = offset[2];
  return m;
}

Mat4 uniformScale(float s) {
  Mat4 m = identity();
  m[0] = s;
  m[5] = s;
  m[10] = s;
  return m;
}

void testVectors() {
  // dot: 1*4 + 2*5 + 3*6 = 32.
  check(dot({1, 2, 3}, {4, 5, 6}) == 32.0F, "dot");
  check(dot({1, 0, 0}, {0, 1, 0}) == 0.0F, "dot of perpendicular vectors");
  // cross: (2*6 - 3*5, 3*4 - 1*6, 1*5 - 2*4) = (-3, 6, -3); x cross y = z; y cross x = -z.
  check(cross({1, 2, 3}, {4, 5, 6}) == Vec3{-3, 6, -3}, "cross of two general vectors");
  check(cross({1, 0, 0}, {0, 1, 0}) == Vec3{0, 0, 1}, "x cross y is z (right-handed)");
  check(cross({0, 1, 0}, {1, 0, 0}) == Vec3{0, 0, -1}, "y cross x is -z");
  check(cross({0, 1, 0}, {0, 0, 1}) == Vec3{1, 0, 0}, "y cross z is x");
  check(cross({2, 2, 2}, {2, 2, 2}) == Vec3{0, 0, 0}, "a vector crossed with itself is zero");
  check(add({1, 2, 3}, {10, 20, 30}) == Vec3{11, 22, 33}, "add");
  check(sub({10, 20, 30}, {1, 2, 3}) == Vec3{9, 18, 27}, "sub");
  check(scale({1, -2, 3}, 2.0F) == Vec3{2, -4, 6}, "scale");
  // length: sqrt(3^2 + 4^2 + 12^2) = sqrt(169) = 13; the zero vector has length 0.
  check(length({3, 4, 12}) == 13.0F, "length of (3, 4, 12)");
  check(length({0, 0, 0}) == 0.0F, "length of zero");
  // A length above the largest float is infinity (documented).
  check(std::isinf(length({3.0e38F, 3.0e38F, 3.0e38F})), "an unrepresentable length is infinity");

  const auto unit = normalize({0, 3, 4});
  check(unit.has_value() && (*unit)[0] == 0.0F && std::fabs((*unit)[1] - 0.6F) <= 1.0e-7F &&
            std::fabs((*unit)[2] - 0.8F) <= 1.0e-7F,
        "normalize (0, 3, 4) = (0, 0.6, 0.8)");
  const auto along = normalize({0, 0, -7});
  check(along.has_value() && *along == Vec3{0, 0, -1}, "normalize along an axis is exact");
  const auto tiny = normalize({std::numeric_limits<float>::denorm_min(), 0, 0});
  check(tiny.has_value() && *tiny == Vec3{1, 0, 0}, "normalize of the smallest subnormal");
  const auto huge = normalize({2.0e38F, 2.0e38F, 0});
  check(huge.has_value() && std::fabs((*huge)[0] - 0.70710678F) <= 1.0e-7F &&
            (*huge)[0] == (*huge)[1] && (*huge)[2] == 0.0F,
        "normalize of a huge vector does not overflow");
  check(hasError(normalize({0, 0, 0}), GeometryError::zero_length_vector), "normalize zero");
  check(hasError(normalize({-0.0F, 0, 0}), GeometryError::zero_length_vector), "normalize -0");
  check(hasError(normalize({kNaN, 1, 1}), GeometryError::non_finite_input), "normalize NaN");
  check(hasError(normalize({1, kInf, 1}), GeometryError::non_finite_input), "normalize inf");
  check(hasError(normalize({1, 1, -kInf}), GeometryError::non_finite_input), "normalize -inf");

  check(isFinite(1.0F) && !isFinite(kNaN) && !isFinite(kInf) && !isFinite(-kInf), "isFinite float");
  check(isFinite(Vec3{1, 2, 3}) && !isFinite(Vec3{1, kNaN, 3}) && !isFinite(Vec3{kInf, 0, 0}),
        "isFinite Vec3");
  Mat4 bad = identity();
  bad[15] = kNaN;
  check(isFinite(identity()) && !isFinite(bad), "isFinite Mat4");
}

void testMatrices() {
  check(identity()[0] == 1.0F && identity()[5] == 1.0F && identity()[10] == 1.0F &&
            identity()[15] == 1.0F && identity()[12] == 0.0F && identity()[1] == 0.0F,
        "identity");

  // Column-major layout, against a glTF node `matrix` (the glTF 2.0 specification stores the
  // translation of a node matrix in elements 12, 13 and 14): a pure translation (10, 20, 30).
  const Mat4 gltf_translation = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 20, 30, 1};
  check(transformPoint(gltf_translation, {0, 0, 0}) == Vec3{10, 20, 30},
        "a glTF matrix translates by elements 12..14");
  check(transformPoint(gltf_translation, {1, 2, 3}) == Vec3{11, 22, 33}, "translate a point");
  // A glTF scale (2, 3, 4) sits on the diagonal; a point is scaled per axis.
  const Mat4 gltf_scale = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1};
  check(transformPoint(gltf_scale, {1, 1, 1}) == Vec3{2, 3, 4}, "scale a point");
  // A rotation by +90 degrees about +Z (right-handed): the images of x, y are the COLUMNS
  // (0, 1, 0) and (-1, 0, 0), stored in elements 0..2 and 4..6.
  const Mat4 rotate_z = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  check(transformPoint(rotate_z, {1, 0, 0}) == Vec3{0, 1, 0}, "rotate x to y");
  check(transformPoint(rotate_z, {0, 1, 0}) == Vec3{-1, 0, 0}, "rotate y to -x");
  check(transformPoint(rotate_z, {0, 0, 5}) == Vec3{0, 0, 5}, "rotate keeps the axis");
  // The bottom row (elements 3, 7, 11, 15) is ignored by transformPoint (documented, affine).
  Mat4 with_bottom = gltf_translation;
  with_bottom[3] = 5.0F;
  with_bottom[7] = 6.0F;
  with_bottom[11] = 7.0F;
  with_bottom[15] = 2.0F;
  check(transformPoint(with_bottom, {1, 2, 3}) == Vec3{11, 22, 33}, "the bottom row is ignored");

  // multiply: the right operand is applied first. T(1,2,3) after S(2): (1,1,1) -> (2,2,2) ->
  // (3,4,5).
  const Mat4 t = translation({1, 2, 3});
  const Mat4 s = uniformScale(2.0F);
  check(transformPoint(multiply(t, s), {1, 1, 1}) == Vec3{3, 4, 5}, "T * S applies S first");
  // S after T: (1,1,1) -> (2,3,4) -> (4,6,8).
  check(transformPoint(multiply(s, t), {1, 1, 1}) == Vec3{4, 6, 8}, "S * T applies T first");
  check(multiply(t, s)[12] == 1.0F && multiply(s, t)[12] == 2.0F, "the translation of a product");
  check(multiply(identity(), t) == t && multiply(t, identity()) == t, "identity is neutral");

  // A matrix with elements A[r][c] = 4c + r + 1 stored column-major (m[c*4 + r] = c*4 + r + 1).
  // (A*A)[0][0] = 1*1 + 5*2 + 9*3 + 13*4 = 90, (A*A)[1][2] = 2*9 + 6*10 + 10*11 + 14*12 = 356
  // (element 9), (A*A)[3][3] = 4*13 + 8*14 + 12*15 + 16*16 = 600 (element 15).
  Mat4 a{};
  for (std::size_t i = 0; i < 16; ++i) {
    a[i] = static_cast<float>(i + 1);
  }
  const Mat4 aa = multiply(a, a);
  check(aa[0] == 90.0F && aa[9] == 356.0F && aa[15] == 600.0F, "multiply of known matrices");
  // Rotation composed with itself four times is the identity.
  Mat4 r = identity();
  for (int i = 0; i < 4; ++i) {
    r = multiply(rotate_z, r);
  }
  check(r == identity(), "four quarter turns are the identity");
}

void testShapes() {
  // Aabb.
  check(validate(Aabb{{0, 0, 0}, {1, 2, 3}}).has_value(), "a valid box");
  check(validate(Aabb{{1, 1, 1}, {1, 1, 1}}).has_value(), "a box of zero size is valid");
  check(hasError(validate(Aabb{{0, 3, 0}, {1, 2, 3}}), GeometryError::invalid_extent),
        "an inverted box");
  check(hasError(validate(Aabb{{0, 0, 0}, {1, 1, -1}}), GeometryError::invalid_extent),
        "an inverted box on z");
  check(hasError(validate(Aabb{{kNaN, 0, 0}, {1, 1, 1}}), GeometryError::non_finite_input),
        "a NaN box");
  check(hasError(validate(Aabb{{0, 0, 0}, {1, kInf, 1}}), GeometryError::non_finite_input),
        "an infinite box");
  const auto box = makeAabb(Aabb{{-1, -2, -3}, {1, 2, 3}});
  check(box.has_value() && box->min == Vec3{-1, -2, -3} && box->max == Vec3{1, 2, 3}, "makeAabb");
  check(hasError(makeAabb(Aabb{{2, 0, 0}, {1, 1, 1}}), GeometryError::invalid_extent),
        "makeAabb refuses an inverted box");

  // Sphere.
  check(validate(Sphere{{1, 2, 3}, 0.0F}).has_value(), "a sphere of radius 0");
  check(validate(Sphere{{1, 2, 3}, 2.5F}).has_value(), "a valid sphere");
  check(hasError(validate(Sphere{{0, 0, 0}, -0.5F}), GeometryError::invalid_radius),
        "a negative radius");
  check(hasError(validate(Sphere{{0, 0, 0}, kNaN}), GeometryError::non_finite_input),
        "a NaN radius");
  check(hasError(validate(Sphere{{0, 0, 0}, kInf}), GeometryError::non_finite_input),
        "an infinite radius");
  check(hasError(validate(Sphere{{0, kNaN, 0}, 1}), GeometryError::non_finite_input),
        "a NaN centre");
  check(makeSphere(Sphere{{0, 0, 0}, 1}).has_value(), "makeSphere");
  check(hasError(makeSphere(Sphere{{0, 0, 0}, -1}), GeometryError::invalid_radius),
        "makeSphere refuses a negative radius");

  // Obb: the identity axes, then a rotation of 90 degrees about z (axes swap, still orthonormal).
  const Obb axis_aligned{{0, 0, 0}, {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}, {1, 2, 3}};
  check(validate(axis_aligned).has_value(), "a valid axis-aligned Obb");
  const Obb turned{{5, 5, 5}, {Vec3{0, 1, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1}}, {1, 1, 1}};
  check(validate(turned).has_value(), "a valid turned Obb");
  const Obb mirrored{{0, 0, 0}, {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, -1}}, {1, 1, 1}};
  check(validate(mirrored).has_value(), "a mirrored axis set is still valid");
  Obb almost = axis_aligned;
  almost.axes[0] = {1.00005F, 0, 0}; // within the tolerance of 1e-4
  check(validate(almost).has_value(), "an axis within the tolerance");
  Obb long_axis = axis_aligned;
  long_axis.axes[1] = {0, 1.001F, 0};
  check(hasError(validate(long_axis), GeometryError::invalid_axes), "an axis that is too long");
  Obb short_axis = axis_aligned;
  short_axis.axes[2] = {0, 0, 0.5F};
  check(hasError(validate(short_axis), GeometryError::invalid_axes), "an axis that is too short");
  Obb zero_axis = axis_aligned;
  zero_axis.axes[0] = {0, 0, 0};
  check(hasError(validate(zero_axis), GeometryError::invalid_axes), "a zero axis");
  Obb skew = axis_aligned;
  skew.axes[1] = {0.6F, 0.8F, 0}; // unit length but not perpendicular to axes[0]
  check(hasError(validate(skew), GeometryError::invalid_axes), "axes that are not perpendicular");
  Obb same = axis_aligned;
  same.axes[1] = {1, 0, 0};
  check(hasError(validate(same), GeometryError::invalid_axes), "two equal axes");
  Obb negative = axis_aligned;
  negative.half_extent = {1, -1, 1};
  check(hasError(validate(negative), GeometryError::invalid_extent), "a negative half extent");
  Obb nan_center = axis_aligned;
  nan_center.center = {kNaN, 0, 0};
  check(hasError(validate(nan_center), GeometryError::non_finite_input), "a NaN Obb centre");
  Obb inf_axis = axis_aligned;
  inf_axis.axes[0] = {kInf, 0, 0};
  check(hasError(validate(inf_axis), GeometryError::non_finite_input), "an infinite Obb axis");
  Obb nan_extent = axis_aligned;
  nan_extent.half_extent = {1, kNaN, 1};
  check(hasError(validate(nan_extent), GeometryError::non_finite_input), "a NaN half extent");
  check(makeObb(turned).has_value(), "makeObb");
  check(hasError(makeObb(skew), GeometryError::invalid_axes), "makeObb refuses skew axes");

  // Plane: inside is dot(n, p) + d >= 0.
  const Plane up{{0, 1, 0}, -2.0F}; // the plane y = 2, positive side above
  check(validate(up).has_value(), "a valid plane");
  check(dot(up.normal, {0, 3, 0}) + up.d >= 0.0F, "a point above the plane is inside");
  check(dot(up.normal, {0, 2, 0}) + up.d >= 0.0F, "a point on the plane is inside (>= 0)");
  check(!(dot(up.normal, {0, 1, 0}) + up.d >= 0.0F), "a point below the plane is outside");
  check(hasError(validate(Plane{{0, 0, 0}, 1}), GeometryError::invalid_plane), "a zero normal");
  check(hasError(validate(Plane{{0, 2, 0}, 1}), GeometryError::invalid_plane),
        "a normal that is not unit length");
  check(hasError(validate(Plane{{kNaN, 1, 0}, 1}), GeometryError::non_finite_input),
        "a NaN normal");
  check(hasError(validate(Plane{{0, 1, 0}, kInf}), GeometryError::non_finite_input),
        "an infinite offset");
  // makePlane normalizes: 2y - 4 = 0 is the plane y = 2, i.e. normal (0,1,0), d = -2.
  const auto made = makePlane(Plane{{0, 2, 0}, -4.0F});
  check(made.has_value() && made->normal == Vec3{0, 1, 0} && made->d == -2.0F,
        "makePlane normalizes the equation");
  check(hasError(makePlane(Plane{{0, 0, 0}, 1}), GeometryError::invalid_plane),
        "makePlane refuses a zero normal");
  check(hasError(makePlane(Plane{{kNaN, 0, 0}, 1}), GeometryError::non_finite_input),
        "makePlane refuses NaN");
  check(hasError(makePlane(Plane{{1.0e-30F, 0, 0}, 1.0e30F}), GeometryError::invalid_plane),
        "makePlane refuses an offset that overflows");
  const auto kept = makePlane(up);
  check(kept.has_value() && kept->normal == up.normal && kept->d == up.d,
        "makePlane keeps a unit plane");
}

void testErrors() {
  const auto &category = geometry_error_category();
  check(std::string(category.name()) == "terreate.geometry", "the category name");
  for (int value = 1; value <= 10; ++value) {
    check(!category.message(value).empty() && category.message(value) != "unknown geometry error",
          "every value has a message");
  }
  check(category.message(0) == "unknown geometry error" &&
            category.message(257) == "unknown geometry error" &&
            category.message(11) == "unknown geometry error",
        "an unknown value has the unknown message");
  const std::error_code code = GeometryError::invalid_plane;
  check(code == make_error_code(GeometryError::invalid_plane) && code.category() == category &&
            code.value() == 5,
        "GeometryError converts to std::error_code");
  const auto failed = normalize({0, 0, 0});
  check(!failed && !failed.error().context().empty(), "an error carries its operation");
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

// A linear congruential generator: the inputs are fixed, exactly representable floats in [-8, 8).
class Lcg {
public:
  float next() {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto top = static_cast<std::uint32_t>(state_ >> 40); // 24 bits
    return static_cast<float>(top) / 16777216.0F * 16.0F - 8.0F;
  }

private:
  std::uint64_t state_ = 0x2545F4914F6CDD1DULL;
};

std::uint64_t goldenHash() {
  std::uint64_t hash = fnv_offset;
  Lcg rng;
  for (int round = 0; round < 64; ++round) {
    const Vec3 a{rng.next(), rng.next(), rng.next()};
    const Vec3 b{rng.next(), rng.next(), rng.next()};
    Mat4 m{};
    Mat4 n{};
    for (auto &element : m) {
      element = rng.next();
    }
    for (auto &element : n) {
      element = rng.next();
    }
    hashFloat(hash, dot(a, b));
    for (const float v : cross(a, b)) {
      hashFloat(hash, v);
    }
    hashFloat(hash, length(a));
    const auto unit = normalize(b);
    if (unit) {
      for (const float v : *unit) {
        hashFloat(hash, v);
      }
    }
    for (const float v : multiply(m, n)) {
      hashFloat(hash, v);
    }
    for (const float v : transformPoint(m, a)) {
      hashFloat(hash, v);
    }
    const auto plane = makePlane(Plane{b, a[0]});
    if (plane) {
      for (const float v : plane->normal) {
        hashFloat(hash, v);
      }
      hashFloat(hash, plane->d);
    }
  }
  return hash;
}

// Captured under Nix GCC with -ffp-contract=off. The same value is required with -ffp-contract=on
// and =fast and with -march=native (FMA): see docs/architecture/geometry.md, "Numerics".
constexpr std::uint64_t golden_hash = 0x2f3df9f4632e73bfULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  const std::uint64_t second = goldenHash();
  check(first == second, "the golden sequence is repeatable");
  if (!check(first == golden_hash, "the golden hash of the fixed sequence")) {
    std::fprintf(stderr, "%s: golden=0x%016llx\n", test_name,
                 static_cast<unsigned long long>(first));
  }
}

} // namespace

int main() {
  testVectors();
  testMatrices();
  testShapes();
  testErrors();
  testDeterminism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: types=PASS\n", test_name);
  return 0;
}
