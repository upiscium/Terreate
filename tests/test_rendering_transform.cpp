// #286 part 1: Transform (transform.hpp). CPU-only: this test links Terreate::Rendering (and so
// Geometry and Core) and nothing else. Expected values are computed by hand (see the comments) or
// by an independent formula written here; the golden hash pins the exact bits of a fixed sequence
// of results of the arithmetic-only functions. Conventions: docs/architecture/rendering.md and
// docs/architecture/geometry.md.
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

#include "rendering_test_support.hpp"

namespace {
using namespace terreate::rendering;
namespace geometry = terreate::geometry;
using rendering_test::check;
using rendering_test::hasError;
using rendering_test::near;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

// The same matrix `m[column * 4 + row]` element access, for readability.
float at(const Mat4 &m, int row, int column) {
  return m[static_cast<std::size_t>(column) * 4 + static_cast<std::size_t>(row)];
}

bool exactly(const Mat4 &actual, const Mat4 &expected) { return actual == expected; }

bool closeTo(const Mat4 &actual, const Mat4 &expected, double tolerance) {
  for (std::size_t i = 0; i < 16; ++i) {
    if (!near(actual[i], static_cast<double>(expected[i]), tolerance)) {
      return false;
    }
  }
  return true;
}

// The rotation of a vector by a quaternion with the textbook formula, in binary64, independent of
// toMatrix: v' = v + 2w (q x v) + 2 q x (q x v) for a UNIT quaternion q = (x, y, z; w).
std::array<double, 3> rotateByQuaternion(const Quat &q, const Vec3 &v) {
  const std::array<double, 3> u{q[0], q[1], q[2]};
  const double w = q[3];
  const auto cross = [](const std::array<double, 3> &a, const std::array<double, 3> &b) {
    return std::array<double, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                                 a[0] * b[1] - a[1] * b[0]};
  };
  const std::array<double, 3> vd{v[0], v[1], v[2]};
  const auto t = cross(u, vd);
  const auto tt = cross(u, t);
  return {vd[0] + 2.0 * (w * t[0] + tt[0]), vd[1] + 2.0 * (w * t[1] + tt[1]),
          vd[2] + 2.0 * (w * t[2] + tt[2])};
}

// ---------------------------------------------------------------------------------------------

void testToMatrixExact() {
  // The default transform is the identity and the matrix is exactly the identity.
  check(exactly(toMatrix(Transform{}), geometry::identity()), "identity transform -> identity");

  // Translation only: elements 12..14, bottom row (0, 0, 0, 1).
  Transform t;
  t.translation = {1.0F, 2.0F, 3.0F};
  Mat4 expected = geometry::identity();
  expected[12] = 1.0F;
  expected[13] = 2.0F;
  expected[14] = 3.0F;
  check(exactly(toMatrix(t), expected), "translation lands in elements 12..14");

  // Scale only: the diagonal.
  Transform s;
  s.scale = {2.0F, 3.0F, 4.0F};
  check(exactly(toMatrix(s), Mat4{2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1}),
        "scale fills the diagonal");

  // 180 degrees about x, q = (1, 0, 0, 0): diag(1, -1, -1). (s = 1; R11 = 1 - 2(0 + 0) = 1 ...
  // by hand: R00 = 1 - 2(y2 + z2) = 1, R11 = 1 - 2(x2 + z2) = -1, R22 = 1 - 2(x2 + y2) = -1.)
  Transform rx;
  rx.rotation = {1.0F, 0.0F, 0.0F, 0.0F};
  check(exactly(toMatrix(rx), Mat4{1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1}),
        "q = (1, 0, 0, 0) is diag(1, -1, -1)");

  // q = (0.5, 0.5, 0.5, 0.5): 120 degrees about (1, 1, 1), the cyclic permutation x -> y -> z -> x.
  // By hand with s = 1: R00 = 1 - 2(0.25 + 0.25) = 0, R01 = 2(0.25 - 0.25) = 0,
  // R02 = 2(0.25 + 0.25) = 1, R10 = 2(0.25 + 0.25) = 1, R11 = 0, R12 = 2(0.25 - 0.25) = 0,
  // R20 = 0, R21 = 1, R22 = 0. Column 0 is (R00, R10, R20) = (0, 1, 0): x maps to y.
  Transform cyc;
  cyc.rotation = {0.5F, 0.5F, 0.5F, 0.5F};
  check(exactly(toMatrix(cyc), Mat4{0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1}),
        "q = (.5, .5, .5, .5) is the cyclic permutation (x -> y -> z -> x)");
  check(geometry::transformPoint(toMatrix(cyc), {1.0F, 0.0F, 0.0F}) == Vec3{0.0F, 1.0F, 0.0F} &&
            geometry::transformPoint(toMatrix(cyc), {0.0F, 1.0F, 0.0F}) == Vec3{0.0F, 0.0F, 1.0F},
        "the cyclic permutation moves x to y and y to z (right-handed, counter-clockwise)");

  // T * R * S: scale first, then rotate, then translate. q = (0, 0, 1, 0) is 180 degrees about z
  // (x -> -x, y -> -y). The point (1, 0, 0) with scale 2 becomes (2, 0, 0), rotates to (-2, 0, 0)
  // and moves to (8, 0, 0) with the translation (10, 0, 0).
  Transform trs;
  trs.translation = {10.0F, 0.0F, 0.0F};
  trs.rotation = {0.0F, 0.0F, 1.0F, 0.0F};
  trs.scale = {2.0F, 2.0F, 2.0F};
  check(geometry::transformPoint(toMatrix(trs), {1.0F, 0.0F, 0.0F}) == Vec3{8.0F, 0.0F, 0.0F},
        "T * R * S applies the scale first, then the rotation, then the translation");
  // With a NON-uniform scale the order shows: scale (2, 1, 1), 180 about z: (0, 1, 0) -> (0, 1, 0)
  // by S, -> (0, -1, 0) by R.
  Transform order;
  order.rotation = {0.0F, 0.0F, 1.0F, 0.0F};
  order.scale = {2.0F, 3.0F, 1.0F};
  check(geometry::transformPoint(toMatrix(order), {1.0F, 1.0F, 0.0F}) == Vec3{-2.0F, -3.0F, 0.0F},
        "the scale is applied in the local axes before the rotation");
  check(at(toMatrix(order), 0, 0) == -2.0F && at(toMatrix(order), 1, 1) == -3.0F,
        "column j of the matrix is column j of R times scale[j]");

  // Compile-time-free results are noexcept.
  static_assert(noexcept(toMatrix(Transform{})));
  static_assert(noexcept(compose(Transform{}, Transform{})));
}

void testToMatrixProperties() {
  // Against the textbook rotation formula, and the matrix of a unit quaternion is orthonormal
  // with determinant +1, for fixed pseudo-random unit quaternions.
  rendering_test::Lcg rng(0x51ED0286A11CE5ULL);
  double worst = 0.0;
  double worst_orthonormal = 0.0;
  for (int round = 0; round < 200; ++round) {
    Quat q{rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F),
           rng.next(-1.0F, 1.0F)};
    const double length =
        std::sqrt(static_cast<double>(q[0]) * q[0] + static_cast<double>(q[1]) * q[1] +
                  static_cast<double>(q[2]) * q[2] + static_cast<double>(q[3]) * q[3]);
    for (float &component : q) {
      component = static_cast<float>(component / length);
    }
    Transform t;
    t.rotation = q;
    const Mat4 m = toMatrix(t);
    const Vec3 v{rng.next(-5.0F, 5.0F), rng.next(-5.0F, 5.0F), rng.next(-5.0F, 5.0F)};
    const auto expected = rotateByQuaternion(q, v);
    const Vec3 actual = geometry::transformPoint(m, v);
    for (std::size_t i = 0; i < 3; ++i) {
      worst = std::fmax(worst, std::fabs(static_cast<double>(actual[i]) - expected[i]));
    }
    // Columns are unit and mutually orthogonal; the third is the cross product of the first two
    // (determinant +1, not a mirror).
    const Vec3 c0{m[0], m[1], m[2]};
    const Vec3 c1{m[4], m[5], m[6]};
    const Vec3 c2{m[8], m[9], m[10]};
    worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(geometry::dot(c0, c0) - 1.0));
    worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(geometry::dot(c1, c1) - 1.0));
    worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(geometry::dot(c2, c2) - 1.0));
    worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(geometry::dot(c0, c1)));
    worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(geometry::dot(c0, c2)));
    worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(geometry::dot(c1, c2)));
    const Vec3 c = geometry::cross(c0, c1);
    for (std::size_t i = 0; i < 3; ++i) {
      worst_orthonormal = std::fmax(worst_orthonormal, std::fabs(c[i] - c2[i]));
    }
  }
  check(worst < 2.0e-6, "toMatrix agrees with the textbook rotation formula");
  check(worst_orthonormal < 2.0e-6, "the rotation of a unit quaternion is orthonormal, det +1");

  // A quaternion inside the 1e-3 tolerance (not exactly unit) still gives an orthonormal matrix:
  // toMatrix divides by |q|^2.
  Transform loose;
  loose.rotation = {0.0F, 0.0F, 0.6F * 1.0009F, 0.8F * 1.0009F};
  check(validate(loose).has_value(), "length 1.0009 is inside the tolerance");
  const Mat4 m = toMatrix(loose);
  const Vec3 c0{m[0], m[1], m[2]};
  const Vec3 c1{m[4], m[5], m[6]};
  check(near(geometry::dot(c0, c0), 1.0, 2.0e-6) && near(geometry::dot(c1, c1), 1.0, 2.0e-6) &&
            near(geometry::dot(c0, c1), 0.0, 2.0e-6),
        "a quaternion inside the tolerance still gives an orthonormal matrix");
  // The rotation angle of (0, 0, 0.6, 0.8): cos = 0.8^2 - 0.6^2 = 0.28, sin = 2 * 0.6 * 0.8 = 0.96.
  check(near(m[0], 0.28, 2.0e-6) && near(m[1], 0.96, 2.0e-6) && near(m[4], -0.96, 2.0e-6) &&
            near(m[5], 0.28, 2.0e-6),
        "q = (0, 0, 0.6, 0.8) rotates by cos 0.28, sin 0.96 about z");

  // A NaN or zero quaternion is not turned into an error by the hot path: NaN elements.
  Transform zero;
  zero.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
  check(std::isnan(toMatrix(zero)[0]),
        "a zero quaternion propagates NaN (no validation on the hot path)");
}

void testCompose() {
  Transform parent;
  parent.translation = {1.0F, 0.0F, 0.0F};
  parent.rotation = {0.0F, 0.0F, 1.0F, 0.0F}; // 180 about z
  parent.scale = {2.0F, 2.0F, 2.0F};
  Transform child;
  child.translation = {0.0F, 3.0F, 0.0F};
  child.scale = {1.0F, 1.0F, 5.0F};
  const Mat4 composed = compose(parent, child);
  check(exactly(composed, geometry::multiply(toMatrix(parent), toMatrix(child))),
        "compose is multiply(toMatrix(parent), toMatrix(child))");
  // The child's origin (0, 0, 0) -> (0, 3, 0) in the parent space -> scaled (0, 6, 0) -> rotated
  // 180 about z (0, -6, 0) -> translated (1, -6, 0). The child's z unit point (0, 0, 1) -> z scale
  // 5 -> (0, 3, 5) -> (0, 6, 10) -> (0, -6, 10) -> (1, -6, 10).
  check(geometry::transformPoint(composed, {0.0F, 0.0F, 0.0F}) == Vec3{1.0F, -6.0F, 0.0F},
        "compose applies the child first");
  check(geometry::transformPoint(composed, {0.0F, 0.0F, 1.0F}) == Vec3{1.0F, -6.0F, 10.0F},
        "compose applies the child's scale then the parent's");
  const Mat4 other = compose(child, parent);
  check(!exactly(other, composed), "compose is not commutative");
  check(exactly(compose(Transform{}, child), toMatrix(child)) &&
            exactly(compose(child, Transform{}), toMatrix(child)),
        "the identity transform is neutral");

  // A non-uniform scale followed by a rotation is not a TRS: the composed matrix has a shear
  // (its columns are not orthogonal), which is why compose returns a Mat4.
  Transform rotate45;
  rotate45.rotation = {0.0F, 0.0F, 0.38268343F, 0.9238795F}; // 45 degrees about z
  Transform stretch;
  stretch.scale = {2.0F, 1.0F, 1.0F};
  const Mat4 sheared = compose(stretch, rotate45); // scale after rotating
  const Vec3 c0{sheared[0], sheared[1], sheared[2]};
  const Vec3 c1{sheared[4], sheared[5], sheared[6]};
  check(std::fabs(geometry::dot(c0, c1)) > 0.1F, "scale after rotation shears: not a TRS");
}

void testValidate() {
  check(validate(Transform{}).has_value(), "the identity transform is valid");
  Transform t;
  t.translation = {1.0F, 2.0F, 3.0F};
  t.scale = {0.0F, -1.0F, 1.0F};
  check(validate(t).has_value(), "zero and negative scale are valid values");

  for (int component = 0; component < 3; ++component) {
    Transform bad;
    bad.translation[static_cast<std::size_t>(component)] = kNaN;
    check(hasError(validate(bad), RenderingError::non_finite_input), "NaN translation");
    bad = Transform{};
    bad.scale[static_cast<std::size_t>(component)] = kInf;
    check(hasError(validate(bad), RenderingError::non_finite_input), "infinite scale");
  }
  for (int component = 0; component < 4; ++component) {
    Transform bad;
    bad.rotation = {0.0F, 0.0F, 0.0F, 1.0F};
    bad.rotation[static_cast<std::size_t>(component)] = -kInf;
    check(hasError(validate(bad), RenderingError::non_finite_input), "infinite rotation");
  }

  Transform zero;
  zero.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
  check(hasError(validate(zero), RenderingError::invalid_rotation),
        "the zero quaternion is invalid");
  Transform quarter;
  quarter.rotation = {0.0F, 0.0F, 0.0F, 1.002F};
  check(hasError(validate(quarter), RenderingError::invalid_rotation),
        "length 1.002 is outside 1e-3");
  quarter.rotation = {0.0F, 0.0F, 0.0F, 0.998F};
  check(hasError(validate(quarter), RenderingError::invalid_rotation),
        "length 0.998 is outside 1e-3");
  quarter.rotation = {0.0F, 0.0F, 0.0F, 1.0005F};
  check(validate(quarter).has_value(), "length 1.0005 is inside 1e-3");
  quarter.rotation = {0.0F, 0.0F, 0.0F, 0.9995F};
  check(validate(quarter).has_value(), "length 0.9995 is inside 1e-3");
  // The documented tolerance is the one of Asset's model validation.
  check(quaternion_length_tolerance == 1.0e-3, "the quaternion tolerance is 1e-3");

  // The error carries the operation and the category name.
  const auto failed = validate(zero);
  check(!failed && !failed.error().context().empty() &&
            std::string(failed.error().code().category().name()) == "terreate.rendering",
        "an error carries its operation and the category terreate.rendering");
}

void testNormalMatrix() {
  const auto columnMajor = [](const Mat3 &n, int row, int column) {
    return n[static_cast<std::size_t>(column) * 3 + static_cast<std::size_t>(row)];
  };

  // diag(2, 4, 8): by hand the cofactors are (32, 16, 8) and det = 64: N = diag(1/2, 1/4, 1/8).
  Transform s;
  s.scale = {2.0F, 4.0F, 8.0F};
  const auto n = normalMatrix(toMatrix(s));
  check(n && *n == Mat3{0.5F, 0, 0, 0, 0.25F, 0, 0, 0, 0.125F}, "normal matrix of diag(2, 4, 8)");

  // The translation and the bottom row are ignored.
  Transform translated = s;
  translated.translation = {100.0F, -50.0F, 7.0F};
  const auto n2 = normalMatrix(toMatrix(translated));
  check(n2 && n && *n2 == *n, "the translation does not change the normal matrix");

  // For a pure rotation the normal matrix is the rotation itself (inverse transpose of an
  // orthogonal matrix): the cyclic permutation.
  Transform cyc;
  cyc.rotation = {0.5F, 0.5F, 0.5F, 0.5F};
  const auto nr = normalMatrix(toMatrix(cyc));
  check(nr && *nr == Mat3{0, 1, 0, 0, 0, 1, 1, 0, 0},
        "normal matrix of a rotation is the rotation");

  // A mirror keeps its sign (it is not corrected): scale (-1, 1, 1).
  Transform mirror;
  mirror.scale = {-1.0F, 1.0F, 1.0F};
  const auto nm = normalMatrix(toMatrix(mirror));
  check(nm && *nm == Mat3{-1, 0, 0, 0, 1, 0, 0, 0, 1}, "a mirror gives a mirror normal matrix");

  // The defining property under a non-uniform scale AND a rotation: a normal stays perpendicular
  // to the transformed tangents. Surface through the origin with normal (1, 1, 0) and tangents
  // (1, -1, 0) and (0, 0, 1), under T * R * S with S = (3, 1, 0.5) and a rotation.
  Transform general;
  general.translation = {4.0F, -2.0F, 9.0F};
  general.rotation = {0.18257419F, 0.36514837F, 0.54772256F, 0.73029674F}; // (1, 2, 3, 4) / sqrt 30
  general.scale = {3.0F, 1.0F, 0.5F};
  const Mat4 model = toMatrix(general);
  const auto ng = normalMatrix(model);
  if (check(ng.has_value(), "the normal matrix of a general TRS exists")) {
    const Mat3 linear{model[0], model[1], model[2], model[4], model[5],
                      model[6], model[8], model[9], model[10]};
    const Vec3 normal{1.0F, 1.0F, 0.0F};
    const Vec3 tangent_a{1.0F, -1.0F, 0.0F};
    const Vec3 tangent_b{0.0F, 0.0F, 1.0F};
    const Vec3 transformed_normal = transformVector(*ng, normal);
    check(
        near(geometry::dot(transformed_normal, transformVector(linear, tangent_a)), 0.0, 1.0e-5) &&
            near(geometry::dot(transformed_normal, transformVector(linear, tangent_b)), 0.0,
                 1.0e-5),
        "the transformed normal stays perpendicular to the transformed tangents");
    // The model matrix itself would NOT keep it perpendicular here.
    const Vec3 wrong = transformVector(linear, normal);
    check(std::fabs(geometry::dot(wrong, transformVector(linear, tangent_a))) > 0.1F,
          "the model matrix alone does not preserve perpendicularity (the reason for N)");
    // N * M3 is the inverse transpose: (N^T) * M3 == identity.
    double worst = 0.0;
    for (int row = 0; row < 3; ++row) {
      for (int column = 0; column < 3; ++column) {
        double sum = 0.0;
        for (int k = 0; k < 3; ++k) {
          sum += static_cast<double>(columnMajor(*ng, k, row)) * columnMajor(linear, k, column);
        }
        worst = std::fmax(worst, std::fabs(sum - (row == column ? 1.0 : 0.0)));
      }
    }
    check(worst < 2.0e-6, "transpose(N) * M3 is the identity");
  }

  // transformVector by hand: M = columns (1, 2, 3), (4, 5, 6), (7, 8, 9), v = (1, 0, -1):
  // x = 1*1 + 4*0 + 7*(-1) = -6, y = 2 + 0 - 8 = -6, z = 3 + 0 - 9 = -6.
  check(transformVector(Mat3{1, 2, 3, 4, 5, 6, 7, 8, 9}, {1.0F, 0.0F, -1.0F}) ==
            Vec3{-6.0F, -6.0F, -6.0F},
        "transformVector is M * v with column-major m[column * 3 + row]");

  // Errors.
  Transform flat;
  flat.scale = {1.0F, 1.0F, 0.0F};
  check(hasError(normalMatrix(toMatrix(flat)), RenderingError::singular_matrix),
        "zero scale is singular");
  check(hasError(normalMatrix(Mat4{}), RenderingError::singular_matrix),
        "the zero matrix is singular");
  Transform thin;
  thin.scale = {1.0F, 1.0F, 1.0e-13F};
  check(hasError(normalMatrix(toMatrix(thin)), RenderingError::singular_matrix),
        "det below 1e-12 * scale^3 is singular");
  Transform ok;
  ok.scale = {1.0F, 1.0F, 1.0e-10F};
  const auto thin_ok = normalMatrix(toMatrix(ok));
  check(thin_ok && near(columnMajor(*thin_ok, 2, 2), 1.0e10, 1.0e4),
        "det above the threshold is inverted");
  Mat4 nan_matrix = geometry::identity();
  nan_matrix[5] = kNaN;
  check(hasError(normalMatrix(nan_matrix), RenderingError::non_finite_input), "NaN element");
  // The NaN in the bottom row or translation is not read.
  Mat4 ignored = geometry::identity();
  ignored[3] = kNaN;
  ignored[12] = kInf;
  check(normalMatrix(ignored).has_value(), "the bottom row and translation are not read");
  // Two equal columns (column 1 = column 0 = (1, 0, 0)) are singular.
  Mat4 rank_two = geometry::identity();
  rank_two[4] = 1.0F;
  rank_two[5] = 0.0F;
  check(hasError(normalMatrix(rank_two), RenderingError::singular_matrix),
        "two equal columns are singular");
}

// ---------------------------------------------------------------------------------------------
// Golden hash: the arithmetic-only functions have bit-reproducible results.
// ---------------------------------------------------------------------------------------------

std::uint64_t goldenHash() {
  std::uint64_t hash = rendering_test::fnv_offset;
  rendering_test::Lcg rng(0x286F10A7C0DE5EEDULL);
  const auto hashMatrix = [&hash](const Mat4 &m) {
    for (const float v : m) {
      rendering_test::hashFloat(hash, v);
    }
  };
  for (int round = 0; round < 64; ++round) {
    Transform a;
    a.translation = {rng.next(-8.0F, 8.0F), rng.next(-8.0F, 8.0F), rng.next(-8.0F, 8.0F)};
    a.rotation = {rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F),
                  rng.next(-1.0F, 1.0F)}; // not unit: toMatrix divides by |q|^2
    a.scale = {rng.next(0.25F, 4.0F), rng.next(0.25F, 4.0F), rng.next(0.25F, 4.0F)};
    Transform b;
    b.translation = {rng.next(-8.0F, 8.0F), rng.next(-8.0F, 8.0F), rng.next(-8.0F, 8.0F)};
    b.rotation = {rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F), rng.next(-1.0F, 1.0F),
                  rng.next(-1.0F, 1.0F)};
    b.scale = {rng.next(0.25F, 4.0F), rng.next(0.25F, 4.0F), rng.next(0.25F, 4.0F)};
    hashMatrix(toMatrix(a));
    hashMatrix(compose(a, b));
    const auto normal = normalMatrix(toMatrix(a));
    if (normal) {
      for (const float v : *normal) {
        rendering_test::hashFloat(hash, v);
      }
      for (const float v : transformVector(*normal, b.translation)) {
        rendering_test::hashFloat(hash, v);
      }
    }
  }
  return hash;
}

// Captured under Nix GCC with -ffp-contract=off (see docs/architecture/rendering.md, "Numerics").
constexpr std::uint64_t golden_hash = 0x5d3baa1debede6d0ULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  check(first == goldenHash(), "the golden sequence is repeatable");
  if (!check(first == golden_hash, "the golden hash of the fixed sequence")) {
    std::fprintf(stderr, "%s: golden=0x%016llx\n", rendering_test::test_name,
                 static_cast<unsigned long long>(first));
  }
}

void testErrorCategory() {
  const std::error_category &category = rendering_error_category();
  check(std::string(category.name()) == "terreate.rendering", "category name");
  check(static_cast<int>(RenderingError::non_finite_input) == 1 &&
            static_cast<int>(RenderingError::invalid_rotation) == 2 &&
            static_cast<int>(RenderingError::singular_matrix) == 3 &&
            static_cast<int>(RenderingError::degenerate_view) == 4 &&
            static_cast<int>(RenderingError::invalid_projection) == 5 &&
            static_cast<int>(RenderingError::invalid_option) == 6 &&
            static_cast<int>(RenderingError::invalid_matrix) == 7 &&
            static_cast<int>(RenderingError::invalid_light_value) == 8 &&
            static_cast<int>(RenderingError::invalid_light_direction) == 9 &&
            static_cast<int>(RenderingError::index_out_of_range) == 10 &&
            static_cast<int>(RenderingError::invalid_material_value) == 11 &&
            static_cast<int>(RenderingError::invalid_texture_slot) == 12,
        "error values are fixed (append only)");
  for (int value = 1; value <= 12; ++value) {
    check(!category.message(value).empty() && category.message(value) != "unknown rendering error",
          "every named value has a message");
  }
  check(category.message(0) == "unknown rendering error" &&
            category.message(13) == "unknown rendering error",
        "an unnamed value has the unknown message");
  const std::error_code code = RenderingError::invalid_rotation;
  check(code == make_error_code(RenderingError::invalid_rotation) && code.category() == category &&
            code.value() == 2,
        "RenderingError converts to std::error_code");
}

} // namespace

int main() {
  rendering_test::test_name = "rendering.transform";
  testToMatrixExact();
  testToMatrixProperties();
  testCompose();
  testValidate();
  testNormalMatrix();
  testDeterminism();
  testErrorCategory();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: transform=PASS\n", rendering_test::test_name);
  return 0;
}
