// #286 part 2: punctual lights (light.hpp). CPU-only: this test links Terreate::Rendering (and so
// Geometry and Core) and nothing else. Expected values are written by hand (see the comments) or
// by an independent formula; the golden hash pins the exact bits of the derived directions, which
// use only + - * / and sqrt. Conventions: docs/architecture/rendering.md.
#include <terreate/geometry/matrix.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <variant>

#include "rendering_test_support.hpp"

namespace {
using namespace terreate::rendering;
namespace geometry = terreate::geometry;
using rendering_test::check;
using rendering_test::hasError;
using rendering_test::near;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr double kHalfSqrt = 0.70710678118654752440; // sin(45 degrees) = cos(45 degrees)
constexpr float kHalfPi = 1.57079632679489661923F;

bool vecNear(const Vec3 &v, double x, double y, double z, double tolerance) {
  return near(v[0], x, tolerance) && near(v[1], y, tolerance) && near(v[2], z, tolerance);
}

// Quaternion for a rotation of `degrees` about a unit axis, in float.
Quat axisAngle(const std::array<double, 3> &axis, double degrees) {
  const double half = degrees * 3.14159265358979323846 / 360.0;
  const double s = std::sin(half);
  return {static_cast<float>(axis[0] * s), static_cast<float>(axis[1] * s),
          static_cast<float>(axis[2] * s), static_cast<float>(std::cos(half))};
}

// v' = v + 2w (q x v) + 2 q x (q x v), the textbook rotation of v by a unit quaternion.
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

const Vec3 white{1.0F, 1.0F, 1.0F};

// ---------------------------------------------------------------------------------------------

void testDirectionRule() {
  // The identity placement: the light shines along -Z, exactly.
  auto identity = lightDirection(geometry::identity());
  check(identity && *identity == Vec3{0.0F, 0.0F, -1.0F}, "identity -> exactly (0, 0, -1)");

  // Rx(+90): the third column is (0, -sin, cos) = (0, -1, 0), so the direction is (0, +1, 0).
  Transform rx{.rotation = axisAngle({1, 0, 0}, 90.0)};
  auto dx = lightDirection(toMatrix(rx));
  check(dx && vecNear(*dx, 0, 1, 0, 1e-6), "Rx(90) turns -Z to +Y");

  // Ry(+90): the third column is (sin, 0, cos) = (1, 0, 0), so the direction is (-1, 0, 0).
  Transform ry{.rotation = axisAngle({0, 1, 0}, 90.0)};
  auto dy = lightDirection(toMatrix(ry));
  check(dy && vecNear(*dy, -1, 0, 0, 1e-6), "Ry(90) turns -Z to -X");

  // Rz leaves the Z axis alone.
  Transform rz{.rotation = axisAngle({0, 0, 1}, 37.0)};
  auto dz = lightDirection(toMatrix(rz));
  check(dz && vecNear(*dz, 0, 0, -1, 1e-6), "Rz keeps -Z");

  // Ry(180): -Z becomes +Z.
  Transform flip{.rotation = axisAngle({0, 1, 0}, 180.0)};
  auto df = lightDirection(toMatrix(flip));
  check(df && vecNear(*df, 0, 0, 1, 1e-6), "Ry(180) turns -Z to +Z");

  // An arbitrary unit quaternion against the independent textbook formula.
  const double n = std::sqrt(0.1 * 0.1 + 0.5 * 0.5 + 0.3 * 0.3 + 0.8 * 0.8);
  const Quat q{static_cast<float>(0.1 / n), static_cast<float>(0.5 / n),
               static_cast<float>(0.3 / n), static_cast<float>(0.8 / n)};
  auto da = lightDirection(toMatrix(Transform{.rotation = q}));
  const auto expected = rotateByQuaternion(q, {0.0F, 0.0F, -1.0F});
  check(da && vecNear(*da, expected[0], expected[1], expected[2], 2e-6),
        "an arbitrary rotation matches the textbook formula");

  // The result is a unit vector for a scaled and rotated placement.
  Transform scaled{.rotation = q, .scale = {10.0F, 0.25F, 7.0F}};
  auto ds = lightDirection(toMatrix(scaled));
  check(ds && near(geometry::length(*ds), 1.0, 1e-6),
        "a scaled placement still gives a unit vector");
  check(ds && vecNear(*ds, expected[0], expected[1], expected[2], 2e-6),
        "a positive scale does not change the direction");
}

void testScaleAndMirror() {
  // Positive non-uniform scale with Ry(90): the column is 5 * (1, 0, 0); x and y scales do not
  // touch the third column.
  Transform t{.rotation = axisAngle({0, 1, 0}, 90.0), .scale = {100.0F, 0.01F, 5.0F}};
  auto d = lightDirection(toMatrix(t));
  check(d && vecNear(*d, -1, 0, 0, 1e-6), "non-uniform positive scale: Ry(90) -> -X");

  // A mirror in x or y alone leaves the third column, and so the direction, unchanged.
  Transform mx{.scale = {-1.0F, 1.0F, 1.0F}};
  auto dmx = lightDirection(toMatrix(mx));
  check(dmx && *dmx == Vec3{0.0F, 0.0F, -1.0F}, "mirror in x keeps -Z");
  Transform mxy{.rotation = axisAngle({0, 1, 0}, 90.0), .scale = {-3.0F, -2.0F, 1.0F}};
  auto dmxy = lightDirection(toMatrix(mxy));
  check(dmxy && vecNear(*dmxy, -1, 0, 0, 1e-6), "mirror in x and y keeps the rotated direction");

  // A negative z scale flips the third column: the direction becomes +Z.
  Transform mz{.scale = {1.0F, 1.0F, -2.0F}};
  auto dmz = lightDirection(toMatrix(mz));
  check(dmz && *dmz == Vec3{0.0F, 0.0F, 1.0F}, "negative z scale flips to +Z");

  // A zero z scale has no direction.
  Transform zero{.scale = {1.0F, 1.0F, 0.0F}};
  check(hasError(lightDirection(toMatrix(zero)), RenderingError::invalid_light_direction),
        "zero z scale: invalid_light_direction");

  // Tiny and huge columns normalise without overflow or underflow.
  Mat4 tiny = geometry::identity();
  tiny[10] = 1.0e-30F;
  auto dt = lightDirection(tiny);
  check(dt && *dt == Vec3{0.0F, 0.0F, -1.0F}, "a tiny column normalises");
  Mat4 huge = geometry::identity();
  huge[10] = 3.0e38F;
  auto dh = lightDirection(huge);
  check(dh && *dh == Vec3{0.0F, 0.0F, -1.0F}, "a huge column normalises");
}

void testDirectionErrors() {
  Mat4 m = geometry::identity();
  m[9] = kNaN;
  check(hasError(lightDirection(m), RenderingError::non_finite_input), "NaN in the column");
  m = geometry::identity();
  m[8] = kInf;
  check(hasError(lightDirection(m), RenderingError::non_finite_input), "infinity in the column");
  // Only the third column is read: a NaN elsewhere is not seen by lightDirection.
  m = geometry::identity();
  m[0] = kNaN;
  m[12] = kNaN;
  check(lightDirection(m).has_value(), "lightDirection reads elements 8..10 only");
}

void testPosition() {
  Transform t{.translation = {1.5F, -2.0F, 3.25F},
              .rotation = axisAngle({0, 1, 0}, 40.0),
              .scale = {2.0F, 3.0F, 4.0F}};
  check(lightPosition(toMatrix(t)) == Vec3{1.5F, -2.0F, 3.25F}, "position is the translation");
  check(lightPosition(geometry::identity()) == Vec3{0.0F, 0.0F, 0.0F}, "identity position");
}

void testValidateDirectional() {
  DirectionalLight ok;
  check(validate(ok).has_value(), "the default directional light is valid");
  ok.intensity = 0.0F;
  ok.color = {0.0F, 0.5F, 1.0F};
  check(validate(ok).has_value(), "intensity 0 and colour at the limits are valid");

  DirectionalLight l;
  l.color = {1.0F, kNaN, 1.0F};
  check(hasError(validate(l), RenderingError::non_finite_input), "NaN colour");
  l = {};
  l.intensity = kInf;
  check(hasError(validate(l), RenderingError::non_finite_input), "infinite intensity");
  l = {};
  l.direction = {0.0F, kNaN, -1.0F};
  check(hasError(validate(l), RenderingError::non_finite_input), "NaN direction");
  l = {};
  l.color = {1.0F, 1.0F, 1.0001F};
  check(hasError(validate(l), RenderingError::invalid_light_value), "colour above 1");
  l.color = {-0.0001F, 0.0F, 0.0F};
  check(hasError(validate(l), RenderingError::invalid_light_value), "colour below 0");
  l = {};
  l.intensity = -1.0F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "negative intensity");
  l = {};
  l.direction = {0.0F, 0.0F, 0.0F};
  check(hasError(validate(l), RenderingError::invalid_light_direction), "zero direction");
  l.direction = {0.0F, 0.0F, -1.002F};
  check(hasError(validate(l), RenderingError::invalid_light_direction), "direction too long");
  l.direction = {0.0F, 0.0F, -0.998F};
  check(hasError(validate(l), RenderingError::invalid_light_direction), "direction too short");
  l.direction = {0.0F, 0.0F, -1.0005F};
  check(validate(l).has_value(), "direction within the tolerance");

  // Order: non-finite before value before direction.
  l = {};
  l.direction = {0.0F, 0.0F, 0.0F};
  l.intensity = -1.0F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "value before direction");
  l.color = {kNaN, 0.0F, 0.0F};
  check(hasError(validate(l), RenderingError::non_finite_input), "non-finite before value");
}

void testValidatePoint() {
  PointLight ok;
  check(validate(ok).has_value(), "the default point light is valid");
  ok.range = 0.001F;
  ok.position = {1e30F, -1e30F, 0.0F};
  check(validate(ok).has_value(), "a tiny range and a far position are valid");

  PointLight l;
  l.range = 0.0F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "zero range");
  l.range = -1.0F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "negative range");
  l.range = kInf;
  check(hasError(validate(l), RenderingError::non_finite_input), "infinite range");
  l.range = kNaN;
  check(hasError(validate(l), RenderingError::non_finite_input), "NaN range");
  l = {};
  l.position = {0.0F, kInf, 0.0F};
  check(hasError(validate(l), RenderingError::non_finite_input), "infinite position");
  l = {};
  l.color = {2.0F, 0.0F, 0.0F};
  check(hasError(validate(l), RenderingError::invalid_light_value), "colour above 1");
  l = {};
  l.intensity = -0.5F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "negative intensity");
}

void testValidateSpot() {
  SpotLight ok;
  check(validate(ok).has_value(), "the default spot light is valid");
  ok.inner_cone_angle = 0.0F;
  ok.outer_cone_angle = kHalfPi;
  check(validate(ok).has_value(), "inner 0 and outer pi/2 are valid");
  ok.inner_cone_angle = 1.5F;
  check(validate(ok).has_value(), "inner just below outer is valid");

  SpotLight l;
  l.inner_cone_angle = -0.1F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "negative inner");
  l = {};
  l.inner_cone_angle = l.outer_cone_angle;
  check(hasError(validate(l), RenderingError::invalid_light_value), "inner == outer");
  l = {};
  l.inner_cone_angle = 1.0F;
  l.outer_cone_angle = 0.5F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "inner above outer");
  l = {};
  l.outer_cone_angle = 1.5708F; // just above pi / 2 as a float
  check(hasError(validate(l), RenderingError::invalid_light_value), "outer above pi/2");
  l = {};
  l.outer_cone_angle = 0.0F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "outer 0 (not above inner 0)");
  l = {};
  l.outer_cone_angle = kNaN;
  check(hasError(validate(l), RenderingError::non_finite_input), "NaN outer");
  l = {};
  l.inner_cone_angle = kInf;
  check(hasError(validate(l), RenderingError::non_finite_input), "infinite inner");
  l = {};
  l.direction = {0.0F, 0.0F, 0.0F};
  check(hasError(validate(l), RenderingError::invalid_light_direction), "zero direction");
  l = {};
  l.direction = {kNaN, 0.0F, -1.0F};
  check(hasError(validate(l), RenderingError::non_finite_input), "NaN direction");
  l = {};
  l.position = {kNaN, 0.0F, 0.0F};
  check(hasError(validate(l), RenderingError::non_finite_input), "NaN position");
  l = {};
  l.range = -3.0F;
  check(hasError(validate(l), RenderingError::invalid_light_value), "negative range");

  // The variant dispatches to the right overload.
  Light any = SpotLight{};
  check(validate(any).has_value(), "variant: valid spot");
  any = SpotLight{.outer_cone_angle = 2.0F};
  check(hasError(validate(any), RenderingError::invalid_light_value), "variant: invalid spot");
  any = DirectionalLight{.intensity = -1.0F};
  check(hasError(validate(any), RenderingError::invalid_light_value), "variant: directional");
  any = PointLight{.range = 0.0F};
  check(hasError(validate(any), RenderingError::invalid_light_value), "variant: point");
}

void testBuilders() {
  Transform t{.translation = {1.0F, 2.0F, 3.0F}, .rotation = axisAngle({0, 1, 0}, 90.0)};

  auto spot = makeSpotLight(t, {1.0F, 0.5F, 0.25F}, 800.0F, 20.0F, 0.1F, 0.4F);
  check(spot.has_value(), "makeSpotLight(Transform)");
  if (spot) {
    check(spot->position == Vec3{1.0F, 2.0F, 3.0F}, "spot position");
    check(vecNear(spot->direction, -1, 0, 0, 1e-6), "spot direction");
    check(spot->color == Vec3{1.0F, 0.5F, 0.25F} && spot->intensity == 800.0F &&
              spot->range == std::optional<float>{20.0F} && spot->inner_cone_angle == 0.1F &&
              spot->outer_cone_angle == 0.4F,
          "spot members are passed through");
    check(validate(*spot).has_value(), "a built spot light is valid");
  }
  auto spotFromMat = makeSpotLight(toMatrix(t), white, 1.0F, std::nullopt, 0.0F, kHalfPi);
  check(spotFromMat && !spotFromMat->range && spotFromMat->position == Vec3{1.0F, 2.0F, 3.0F},
        "makeSpotLight(Mat4), no range");

  auto point = makePointLight(t, white, 100.0F, std::nullopt);
  check(point && point->position == Vec3{1.0F, 2.0F, 3.0F} && !point->range &&
            point->intensity == 100.0F,
        "makePointLight(Transform)");
  auto pointMat = makePointLight(toMatrix(t), white, 100.0F, 5.0F);
  check(pointMat && pointMat->range == std::optional<float>{5.0F}, "makePointLight(Mat4)");

  auto dir = makeDirectionalLight(t, white, 3.0F);
  check(dir && vecNear(dir->direction, -1, 0, 0, 1e-6) && dir->intensity == 3.0F,
        "makeDirectionalLight(Transform)");
  auto dirMat = makeDirectionalLight(toMatrix(t), white, 3.0F);
  check(dirMat && dirMat->direction == dir->direction, "makeDirectionalLight(Mat4)");

  // A mirrored, scaled placement uses the -Z rule of the matrix.
  Transform m{.translation = {0.0F, 4.0F, 0.0F},
              .rotation = axisAngle({1, 0, 0}, 90.0),
              .scale = {-2.0F, 3.0F, 0.5F}};
  auto ms = makeSpotLight(m, white, 1.0F, std::nullopt, 0.0F, 0.5F);
  check(ms && vecNear(ms->direction, 0, 1, 0, 1e-6) && ms->position == Vec3{0.0F, 4.0F, 0.0F},
        "mirrored and scaled placement");

  // A directional light ignores the translation, a point light the rotation: a NaN there is not
  // seen through the Mat4 overloads.
  Mat4 nanTranslation = geometry::identity();
  nanTranslation[12] = kNaN;
  check(makeDirectionalLight(nanTranslation, white, 1.0F).has_value(),
        "directional ignores the translation");
  Mat4 nanColumn = geometry::identity();
  nanColumn[9] = kNaN;
  check(makePointLight(nanColumn, white, 1.0F, std::nullopt).has_value(),
        "point ignores the rotation");
  check(hasError(makeDirectionalLight(nanColumn, white, 1.0F), RenderingError::non_finite_input),
        "directional sees a NaN column");
  check(hasError(makePointLight(nanTranslation, white, 1.0F, std::nullopt),
                 RenderingError::non_finite_input),
        "point sees a NaN translation");
  check(hasError(makeSpotLight(nanTranslation, white, 1.0F, std::nullopt, 0.0F, 0.5F),
                 RenderingError::non_finite_input),
        "spot sees a NaN translation");
}

void testBuilderErrors() {
  const Transform t;
  // The light's own validation.
  check(hasError(makePointLight(t, {2.0F, 0.0F, 0.0F}, 1.0F, std::nullopt),
                 RenderingError::invalid_light_value),
        "bad colour");
  check(hasError(makeDirectionalLight(t, white, -1.0F), RenderingError::invalid_light_value),
        "negative intensity");
  check(hasError(makePointLight(t, white, 1.0F, 0.0F), RenderingError::invalid_light_value),
        "zero range");
  check(hasError(makeSpotLight(t, white, 1.0F, std::nullopt, 0.5F, 0.5F),
                 RenderingError::invalid_light_value),
        "inner == outer");
  check(hasError(makeSpotLight(t, white, 1.0F, std::nullopt, 0.0F, 2.0F),
                 RenderingError::invalid_light_value),
        "outer above pi/2");
  check(hasError(makePointLight(t, white, kNaN, std::nullopt), RenderingError::non_finite_input),
        "NaN intensity");

  // An invalid Transform is reported by validate(Transform).
  check(hasError(makeSpotLight(Transform{.rotation = {0, 0, 0, 0}}, white, 1.0F, std::nullopt, 0.0F,
                               0.5F),
                 RenderingError::invalid_rotation),
        "invalid rotation");
  check(hasError(makeSpotLight(Transform{.translation = {kNaN, 0, 0}}, white, 1.0F, std::nullopt,
                               0.0F, 0.5F),
                 RenderingError::non_finite_input),
        "non-finite translation (spot reads it)");
  check(makeDirectionalLight(Transform{.translation = {kNaN, 0, 0}}, white, 1.0F).has_value(),
        "a directional light does not read the translation");
  check(hasError(makeDirectionalLight(Transform{.rotation = {0, 0, 0, 0}}, white, 1.0F),
                 RenderingError::invalid_rotation),
        "directional: invalid rotation");
  check(makePointLight(Transform{.rotation = {0, 0, 0, 0}}, white, 1.0F, std::nullopt).has_value(),
        "a point light does not read the rotation");

  // A degenerate direction: zero z scale (directional and spot), but a point light has none.
  const Transform flat{.scale = {1.0F, 1.0F, 0.0F}};
  check(hasError(makeDirectionalLight(flat, white, 1.0F), RenderingError::invalid_light_direction),
        "directional: zero z scale");
  check(hasError(makeSpotLight(flat, white, 1.0F, std::nullopt, 0.0F, 0.5F),
                 RenderingError::invalid_light_direction),
        "spot: zero z scale");
  check(makePointLight(flat, white, 1.0F, std::nullopt).has_value(), "point: zero z scale is fine");

  // A matrix that is not affine.
  Mat4 projective = geometry::identity();
  projective[3] = 0.5F;
  check(hasError(makePointLight(projective, white, 1.0F, std::nullopt),
                 RenderingError::invalid_matrix),
        "non-affine matrix");
  check(hasError(makeDirectionalLight(projective, white, 1.0F), RenderingError::invalid_matrix),
        "non-affine matrix (directional)");
  Mat4 nanRow = geometry::identity();
  nanRow[15] = kNaN;
  check(hasError(makePointLight(nanRow, white, 1.0F, std::nullopt), RenderingError::invalid_matrix),
        "NaN in the bottom row: invalid_matrix");
  // Placement errors come before the light's own values.
  check(hasError(makeDirectionalLight(flat, {kNaN, 0.0F, 0.0F}, 1.0F),
                 RenderingError::invalid_light_direction),
        "placement before values");
  auto flipped = makeDirectionalLight(Transform{.scale = {1.0F, 1.0F, -1.0F}}, white, 1.0F);
  check(flipped && flipped->direction == Vec3{0.0F, 0.0F, 1.0F}, "builder: negative z scale flips");
  Light nanPoint = PointLight{.position = {kNaN, 0.0F, 0.0F}};
  check(hasError(validate(nanPoint), RenderingError::non_finite_input), "variant: NaN point");
}

// ---------------------------------------------------------------------------------------------

constexpr std::uint64_t golden_hash = 0xe4d33adcd8679e3bULL;

std::uint64_t goldenHash() {
  std::uint64_t hash = rendering_test::fnv_offset;
  rendering_test::Lcg random(0x4C494748545F3236ULL);
  for (int i = 0; i < 64; ++i) {
    Transform t;
    t.translation = {random.next(-50.0F, 50.0F), random.next(-50.0F, 50.0F),
                     random.next(-50.0F, 50.0F)};
    const Vec3 axis{random.next(-1.0F, 1.0F), random.next(-1.0F, 1.0F), random.next(-1.0F, 1.0F)};
    const float angle = random.next(0.0F, 3.0F);
    const float axisLength = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    // The quaternion is only an input: the hash pins the arithmetic-only functions after it.
    const float s = 0.5F * angle;
    t.rotation = {axis[0] / axisLength * s, axis[1] / axisLength * s, axis[2] / axisLength * s,
                  1.0F - 0.5F * s * s};
    t.scale = {random.next(0.1F, 5.0F), random.next(0.1F, 5.0F), random.next(0.1F, 5.0F)};
    const Mat4 m = toMatrix(t);
    for (const float v : lightPosition(m))
      rendering_test::hashFloat(hash, v);
    auto d = lightDirection(m);
    if (!d)
      return 0;
    for (const float v : *d)
      rendering_test::hashFloat(hash, v);
  }
  return hash;
}

// The Transform and Mat4 builders see the same parts: for every kind and for inputs whose Mat4 is
// toMatrix(t), the result or the error is the same, whether or not a NaN sits in a part the kind
// does not use. (A non-unit quaternion is the one difference: only validate(Transform) knows the
// length, toMatrix normalises it; it is checked on its own in testBuilderErrors.)
void testTransformMat4Equivalence() {
  const float nan = kNaN;
  const std::array<Transform, 9> cases{
      Transform{},
      Transform{.translation = {1.0F, 2.0F, 3.0F}, .rotation = axisAngle({0, 1, 0}, 90.0)},
      Transform{.translation = {nan, 0.0F, 0.0F}},
      Transform{.rotation = {nan, 0.0F, 0.0F, 1.0F}},
      Transform{.scale = {nan, 1.0F, 1.0F}},
      Transform{.scale = {1.0F, nan, 1.0F}},
      Transform{.scale = {1.0F, 1.0F, nan}},
      Transform{.scale = {1.0F, 1.0F, 0.0F}},
      Transform{.translation = {nan, 0.0F, 0.0F}, .rotation = {0.0F, nan, 0.0F, 1.0F}}};
  const auto same = [](const auto &a, const auto &b) {
    if (a.has_value() != b.has_value())
      return false;
    return a ? *a == *b : a.error().code() == b.error().code();
  };
  int index = 0;
  for (const Transform &t : cases) {
    const Mat4 m = toMatrix(t);
    check(same(makeDirectionalLight(t, white, 2.0F), makeDirectionalLight(m, white, 2.0F)),
          "directional: Transform and Mat4 agree, case " + std::to_string(index));
    check(same(makePointLight(t, white, 2.0F, 5.0F), makePointLight(m, white, 2.0F, 5.0F)),
          "point: Transform and Mat4 agree, case " + std::to_string(index));
    check(same(makeSpotLight(t, white, 2.0F, 5.0F, 0.1F, 0.5F),
               makeSpotLight(m, white, 2.0F, 5.0F, 0.1F, 0.5F)),
          "spot: Transform and Mat4 agree, case " + std::to_string(index));
    ++index;
  }

  // The one difference that cannot be removed: a Transform has the invariant that its quaternion is
  // of unit length, which a Mat4 cannot show (toMatrix divides by |q|^2). A light kind that reads
  // the rotation (directional, spot) reports invalid_rotation for a Transform whose quaternion is
  // outside quaternion_length_tolerance (the zero quaternion included), where the Mat4 of the same
  // transform succeeds (a non-unit quaternion) or gives non_finite_input (the zero quaternion). A
  // point light does not read the rotation and sees neither. Inside the tolerance both agree.
  const Transform big{.rotation = {0.0F, 0.0F, 0.0F, 2.0F}};
  const Transform zero_q{.rotation = {0.0F, 0.0F, 0.0F, 0.0F}};
  const Transform near_unit{.rotation = {0.0F, 0.0F, 0.0F, 1.0005F}};
  check(hasError(makeDirectionalLight(big, white, 1.0F), RenderingError::invalid_rotation) &&
            makeDirectionalLight(toMatrix(big), white, 1.0F).has_value(),
        "directional: a non-unit quaternion is invalid_rotation only as a Transform");
  check(hasError(makeSpotLight(zero_q, white, 1.0F, std::nullopt, 0.0F, 0.5F),
                 RenderingError::invalid_rotation) &&
            hasError(makeSpotLight(toMatrix(zero_q), white, 1.0F, std::nullopt, 0.0F, 0.5F),
                     RenderingError::non_finite_input),
        "spot: the zero quaternion differs in the code");
  check(makePointLight(big, white, 1.0F, std::nullopt).has_value() &&
            makePointLight(zero_q, white, 1.0F, std::nullopt).has_value(),
        "point: the quaternion is not read");
  check(same(makeDirectionalLight(near_unit, white, 1.0F),
             makeDirectionalLight(toMatrix(near_unit), white, 1.0F)),
        "a quaternion inside the tolerance: both forms agree");

  // The pinned outcomes behind the table: what each kind does not read is not seen.
  const Transform nan_translation{.translation = {nan, 0.0F, 0.0F}};
  const Transform nan_rotation{.rotation = {nan, 0.0F, 0.0F, 1.0F}};
  const Transform nan_scale_xy{.scale = {nan, nan, 1.0F}};
  check(makeDirectionalLight(nan_translation, white, 1.0F).has_value(),
        "directional: NaN translation unseen");
  check(hasError(makePointLight(nan_translation, white, 1.0F, std::nullopt),
                 RenderingError::non_finite_input),
        "point: NaN translation seen");
  check(hasError(makeSpotLight(nan_translation, white, 1.0F, std::nullopt, 0.0F, 0.5F),
                 RenderingError::non_finite_input),
        "spot: NaN translation seen");
  check(hasError(makeDirectionalLight(nan_rotation, white, 1.0F), RenderingError::non_finite_input),
        "directional: NaN rotation seen");
  check(makePointLight(nan_rotation, white, 1.0F, std::nullopt).has_value(),
        "point: NaN rotation unseen");
  check(hasError(makeSpotLight(nan_rotation, white, 1.0F, std::nullopt, 0.0F, 0.5F),
                 RenderingError::non_finite_input),
        "spot: NaN rotation seen");
  check(makeDirectionalLight(nan_scale_xy, white, 1.0F).has_value(),
        "directional: NaN x/y scale unseen");
  check(makePointLight(nan_scale_xy, white, 1.0F, std::nullopt).has_value(),
        "point: NaN scale unseen");
  check(makeSpotLight(nan_scale_xy, white, 1.0F, std::nullopt, 0.0F, 0.5F).has_value(),
        "spot: NaN x/y scale unseen");
  // The check order is unchanged: the placement before the light values.
  check(hasError(
            makeDirectionalLight(Transform{.scale = {1.0F, 1.0F, 0.0F}}, {2.0F, 0.0F, 0.0F}, 1.0F),
            RenderingError::invalid_light_direction),
        "placement before values (Transform)");
  check(hasError(makeSpotLight(nan_translation, {2.0F, 0.0F, 0.0F}, 1.0F, std::nullopt, 0.0F, 0.5F),
                 RenderingError::non_finite_input),
        "placement before values (spot, Transform)");
}

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  check(first != 0 && first == goldenHash(), "the golden sequence is repeatable");
  if (!check(first == golden_hash, "the golden hash of the fixed sequence")) {
    std::fprintf(stderr, "%s: golden=0x%016llx\n", rendering_test::test_name,
                 static_cast<unsigned long long>(first));
  }
}

void testErrorValues() {
  check(static_cast<int>(RenderingError::invalid_light_value) == 8 &&
            static_cast<int>(RenderingError::invalid_light_direction) == 9,
        "the light error values are appended (8, 9)");
  const std::error_category &category = rendering_error_category();
  check(category.message(8) != "unknown rendering error" &&
            category.message(9) != "unknown rendering error" &&
            category.message(8) != category.message(9),
        "the light errors have messages");
}

} // namespace

int main() {
  rendering_test::test_name = "rendering.light";
  testDirectionRule();
  testScaleAndMirror();
  testDirectionErrors();
  testPosition();
  testValidateDirectional();
  testValidatePoint();
  testValidateSpot();
  testBuilders();
  testBuilderErrors();
  testTransformMat4Equivalence();
  testDeterminism();
  testErrorValues();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: light=PASS\n", rendering_test::test_name);
  return 0;
}
