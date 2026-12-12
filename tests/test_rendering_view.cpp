// #286 part 1: View, lookAt and the projection builders (view.hpp). CPU-only: links
// Terreate::Rendering (and so Geometry and Core) alone. Expected matrices are computed by hand
// with parameters chosen so that every entry is exact in binary32 (see the comments). The
// perspectiveFov tests compare with a tolerance because std::tan depends on the libm; the Tan,
// look and orthographic builders use + - * / and sqrt only and are pinned by a golden hash.
// Conventions: docs/architecture/rendering.md and docs/architecture/geometry.md.
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/view.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

#include "rendering_test_support.hpp"

namespace {
using namespace terreate::rendering;
namespace geometry = terreate::geometry;
using rendering_test::check;
using rendering_test::hasError;
using rendering_test::near;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr double kPi = 3.14159265358979323846;

constexpr ProjectionOptions z2o{
    .depth = DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false};
constexpr ProjectionOptions z2o_rev{
    .depth = DepthRange::zero_to_one, .reversed_z = true, .infinite_far = false};
constexpr ProjectionOptions z2o_inf{
    .depth = DepthRange::zero_to_one, .reversed_z = false, .infinite_far = true};
constexpr ProjectionOptions z2o_rev_inf{
    .depth = DepthRange::zero_to_one, .reversed_z = true, .infinite_far = true};
constexpr ProjectionOptions m1{
    .depth = DepthRange::minus_one_to_one, .reversed_z = false, .infinite_far = false};
constexpr ProjectionOptions m1_rev{
    .depth = DepthRange::minus_one_to_one, .reversed_z = true, .infinite_far = false};
constexpr ProjectionOptions m1_inf{
    .depth = DepthRange::minus_one_to_one, .reversed_z = false, .infinite_far = true};
constexpr ProjectionOptions m1_rev_inf{
    .depth = DepthRange::minus_one_to_one, .reversed_z = true, .infinite_far = true};

// A column-major matrix with the given non-zero entries.
struct Entries {
  float e0;
  float e5;
  float e10;
  float e11;
  float e14;
  float e15;
};

// A column-major matrix with the given non-zero entries.
Mat4 matrix(const Entries &entries) {
  Mat4 m{};
  m[0] = entries.e0;
  m[5] = entries.e5;
  m[10] = entries.e10;
  m[11] = entries.e11;
  m[14] = entries.e14;
  m[15] = entries.e15;
  return m;
}

// ---------------------------------------------------------------------------------------------

void testLookAt() {
  // Camera at the origin looking down -z with +y up: the view is the identity (exact).
  const auto identity_view = lookAt({0, 0, 0}, {0, 0, -1}, {0, 1, 0});
  check(identity_view && *identity_view == geometry::identity(), "default camera -> identity view");

  // Camera at (0, 0, 5) looking at the origin: translation (0, 0, -5).
  const auto back = lookAt({0, 0, 5}, {0, 0, 0}, {0, 1, 0});
  Mat4 expected = geometry::identity();
  expected[14] = -5.0F;
  check(back && *back == expected, "camera at +z 5 -> translation (0, 0, -5)");

  // Looking along world -x (the view of geometry_test_projections.hpp, viewLookNegativeX):
  // view x = -world z, view y = world y, view z = world x. Column 0 (image of world x) is
  // (0, 0, 1), column 2 (image of world z) is (-1, 0, 0). A point on the camera axis, world
  // (-3, 0, 0), is at view (0, 0, -3).
  const auto left = lookAt({0, 0, 0}, {-1, 0, 0}, {0, 1, 0});
  Mat4 look_left{};
  look_left[2] = 1.0F;
  look_left[5] = 1.0F;
  look_left[8] = -1.0F;
  look_left[15] = 1.0F;
  check(left && *left == look_left, "looking along -x");
  check(left && geometry::transformPoint(*left, {-3, 0, 0}) == Vec3{0.0F, 0.0F, -3.0F},
        "a point on the optical axis is at view (0, 0, -distance)");
  // Right-handed: world -z is to the camera's right when looking along -x?? Looking along -x with
  // +y up, the right-hand side is -z ... by hand: right = forward x up = (-1,0,0) x (0,1,0) =
  // (0*0 - 0*1, 0*0 - (-1)*0, -1*1 - 0*0) = (0, 0, -1). A point at world (0, 0, -2) is at view
  // x = +2.
  check(left && geometry::transformPoint(*left, {0, 0, -2}) == Vec3{2.0F, 0.0F, 0.0F},
        "the camera's right is forward x up (right-handed)");

  // A general camera: eye maps to the origin, target to (0, 0, -distance), +y up stays up,
  // and the rotation part is orthonormal with determinant +1.
  const Vec3 eye{3.0F, 4.0F, 5.0F};
  const Vec3 target{1.0F, 2.0F, 3.0F};
  const auto view = lookAt(eye, target, {0, 1, 0});
  if (check(view.has_value(), "general lookAt succeeds")) {
    const Vec3 at_eye = geometry::transformPoint(*view, eye);
    check(near(at_eye[0], 0, 1e-6) && near(at_eye[1], 0, 1e-6) && near(at_eye[2], 0, 1e-6),
          "the eye maps to the view origin");
    const Vec3 at_target = geometry::transformPoint(*view, target);
    const double distance = std::sqrt(12.0);
    check(near(at_target[0], 0, 1e-6) && near(at_target[1], 0, 1e-6) &&
              near(at_target[2], -distance, 1e-6),
          "the target maps to (0, 0, -distance)");
    const Vec3 above = geometry::transformPoint(*view, {eye[0], eye[1] + 1.0F, eye[2]});
    check(above[1] > 0.0F, "world +y is up in view space");
    const Vec3 c0{(*view)[0], (*view)[1], (*view)[2]};
    const Vec3 c1{(*view)[4], (*view)[5], (*view)[6]};
    const Vec3 c2{(*view)[8], (*view)[9], (*view)[10]};
    check(near(geometry::dot(c0, c0), 1, 2e-6) && near(geometry::dot(c1, c1), 1, 2e-6) &&
              near(geometry::dot(c2, c2), 1, 2e-6) && near(geometry::dot(c0, c1), 0, 2e-6) &&
              near(geometry::dot(c0, c2), 0, 2e-6) && near(geometry::dot(c1, c2), 0, 2e-6),
          "the rotation part is orthonormal");
    const Vec3 c = geometry::cross(c0, c1);
    check(near(c[0], c2[0], 2e-6) && near(c[1], c2[1], 2e-6) && near(c[2], c2[2], 2e-6),
          "determinant +1 (right-handed)");
    check((*view)[3] == 0.0F && (*view)[7] == 0.0F && (*view)[11] == 0.0F && (*view)[15] == 1.0F,
          "the bottom row is exactly (0, 0, 0, 1)");
    // Round trip: invertAffine gives the camera-to-world matrix and maps the origin to the eye.
    const auto inverse = geometry::invertAffine(*view);
    check(inverse && near(geometry::transformPoint(*inverse, {0, 0, 0})[0], 3.0, 1e-5) &&
              near(geometry::transformPoint(*inverse, {0, 0, 0})[2], 5.0, 1e-5),
          "invertAffine(view) maps the origin back to the eye");
    // lookTo with forward = target - eye is the same matrix; a non-orthogonal, non-unit up gives
    // the same as the orthogonal one.
    const auto to = lookTo(eye, {-2, -2, -2}, {0, 1, 0});
    check(to && *to == *view, "lookTo(eye, target - eye, up) == lookAt(eye, target, up)");
    const auto skew_up = lookAt(eye, target, {0.3F, 7.0F, -0.2F});
    const Vec3 above2 =
        skew_up ? geometry::transformPoint(*skew_up, {eye[0], eye[1] + 1.0F, eye[2]}) : Vec3{};
    check(skew_up && near(above2[0], 0, 0.5) && above2[1] > 0.0F,
          "up need not be orthogonal or unit");
  }

  // Errors.
  check(hasError(lookAt({1, 2, 3}, {1, 2, 3}, {0, 1, 0}), RenderingError::degenerate_view),
        "eye == target");
  check(hasError(lookTo({0, 0, 0}, {0, 0, 0}, {0, 1, 0}), RenderingError::degenerate_view),
        "zero forward");
  check(hasError(lookAt({0, 0, 0}, {0, 0, -1}, {0, 0, 0}), RenderingError::degenerate_view),
        "zero up");
  check(hasError(lookAt({0, 0, 0}, {0, 3, 0}, {0, 1, 0}), RenderingError::degenerate_view),
        "up parallel to forward");
  check(hasError(lookAt({0, 0, 0}, {0, -3, 0}, {0, 1, 0}), RenderingError::degenerate_view),
        "up antiparallel");
  // sin(angle) = 1e-7 is inside the parallel tolerance 1e-6, 1e-5 is outside.
  check(hasError(lookTo({0, 0, 0}, {0, 1, 0}, {1.0e-7F, 1, 0}), RenderingError::degenerate_view),
        "nearly parallel up (1e-7)");
  check(lookTo({0, 0, 0}, {0, 1, 0}, {1.0e-5F, 1, 0}).has_value(), "up at 1e-5 is accepted");
  check(hasError(lookAt({kNaN, 0, 0}, {0, 0, -1}, {0, 1, 0}), RenderingError::non_finite_input),
        "NaN eye");
  check(hasError(lookAt({0, 0, 0}, {0, kInf, -1}, {0, 1, 0}), RenderingError::non_finite_input),
        "infinite target");
  check(hasError(lookTo({0, 0, 0}, {0, 0, -1}, {0, kNaN, 0}), RenderingError::non_finite_input),
        "NaN up");
  // An eye so far away that the translation overflows a float.
  check(hasError(lookAt({3.0e38F, 3.0e38F, 3.0e38F}, {0, 0, 0}, {0, 1, 0}),
                 RenderingError::degenerate_view),
        "a translation beyond the float range");
}

void testPerspectiveTables() {
  // Parameters with exact results: tan(fov/2) = 0.5, aspect 2, near 1, far 3:
  // P[0] = 1 / (0.5 * 2) = 1, P[5] = -1 / 0.5 = -2. The depth coefficients, by hand with n = 1,
  // f = 3 (z_clip = a * z_view + b):
  //   zero_to_one standard     a = f / (n - f) = -1.5          b = n f / (n - f) = -1.5
  //   zero_to_one reversed     a = n / (f - n) = 0.5           b = n f / (f - n) = 1.5
  //   zero_to_one infinite     a = -1, b = -n = -1;   reversed a = 0, b = n = 1
  //   minus_one_to_one         a = -(f + n) / (f - n) = -2     b = -2 f n / (f - n) = -3
  //   minus_one_to_one reversed a = 2, b = 3
  //   minus_one_to_one infinite a = -1, b = -2 n = -2;  reversed a = 1, b = 2
  const PerspectiveTan p{0.5F, 2.0F, 1.0F, 3.0F};
  struct Case {
    ProjectionOptions options;
    float a;
    float b;
  };
  const Case cases[] = {{z2o, -1.5F, -1.5F},       {z2o_rev, 0.5F, 1.5F},   {z2o_inf, -1.0F, -1.0F},
                        {z2o_rev_inf, 0.0F, 1.0F}, {m1, -2.0F, -3.0F},      {m1_rev, 2.0F, 3.0F},
                        {m1_inf, -1.0F, -2.0F},    {m1_rev_inf, 1.0F, 2.0F}};
  int index = 0;
  for (const Case &c : cases) {
    const auto result = perspectiveTan(p, c.options);
    check(result && *result == matrix({1.0F, -2.0F, c.a, -1.0F, c.b, 0.0F}),
          "perspectiveTan hand-computed matrix, case " + std::to_string(index));
    ++index;
  }
  // The far distance is not read for an infinite far plane (even NaN), and is for a finite one.
  const PerspectiveTan nan_far{0.5F, 2.0F, 1.0F, kNaN};
  check(perspectiveTan(nan_far, z2o_inf).has_value(), "far is not read when infinite_far");
  check(hasError(perspectiveTan(nan_far, z2o), RenderingError::invalid_projection),
        "NaN far, finite");

  // perspectiveFov(fov_y) with fov_y = 2 * atan(0.5) agrees with perspectiveTan(0.5) up to the
  // libm tan (tolerance, not equality).
  const float fov = static_cast<float>(2.0 * std::atan(0.5));
  for (const Case &c : cases) {
    const auto by_fov = perspectiveFov({fov, 2.0F, 1.0F, 3.0F}, c.options);
    const auto by_tan = perspectiveTan(p, c.options);
    bool close = by_fov.has_value() && by_tan.has_value();
    for (std::size_t i = 0; close && i < 16; ++i) {
      close = near((*by_fov)[i], static_cast<double>((*by_tan)[i]),
                   1.0e-5 * (1.0 + std::fabs((*by_tan)[i])));
    }
    check(close, "perspectiveFov agrees with perspectiveTan within the libm tolerance");
  }
  // 90 degrees: tan(pi/4) = 1 within 1e-7.
  const auto right_angle = perspectiveFov({static_cast<float>(kPi / 2.0), 1.0F, 1.0F, 3.0F}, z2o);
  check(right_angle && near((*right_angle)[0], 1.0, 1e-6) && near((*right_angle)[5], -1.0, 1e-6),
        "fov 90 degrees, aspect 1 -> P[0] = 1, P[5] = -1");
}

// The depth that the matrix gives a point at view-space distance d in front of the camera.
double clipDepth(const Mat4 &p, double d) {
  const double z = p[10] * -d + p[14];
  const double w = p[11] * -d + p[15];
  return z / w;
}

void testDepthMapping() {
  // The defining property of every depth option: near -> near depth, far -> far depth.
  const PerspectiveTan p{0.75F, 1.5F, 0.25F, 80.0F};
  struct Case {
    ProjectionOptions options;
    double near_depth;
    double far_depth;
  };
  const Case cases[] = {{z2o, 0, 1},     {z2o_rev, 1, 0},     {m1, -1, 1},     {m1_rev, 1, -1},
                        {z2o_inf, 0, 1}, {z2o_rev_inf, 1, 0}, {m1_inf, -1, 1}, {m1_rev_inf, 1, -1}};
  for (const Case &c : cases) {
    const auto result = perspectiveTan(p, c.options);
    if (!check(result.has_value(), "perspective builds")) {
      continue;
    }
    check(near(0, clipDepth(*result, 0.25) - c.near_depth, 1e-6),
          "near plane maps to the near depth");
    if (c.options.infinite_far) {
      // At infinity the depth tends to the far depth: a huge distance is within 1e-4.
      check(near(0, clipDepth(*result, 1.0e6) - c.far_depth, 1e-5),
            "infinity maps to the far depth");
    } else {
      check(near(0, clipDepth(*result, 80.0) - c.far_depth, 1e-5),
            "far plane maps to the far depth");
    }
    // Monotone between near and far (strictly toward the far depth).
    const double mid = clipDepth(*result, 2.0);
    const double lo = std::fmin(c.near_depth, c.far_depth);
    const double hi = std::fmax(c.near_depth, c.far_depth);
    check(mid > lo && mid < hi, "depth is between near and far depth for a point between them");
  }
  // The same for the orthographic builder (w = 1).
  const Orthographic box{-2, 2, -1, 1, 1, 3};
  const Case ortho_cases[] = {{z2o, 0, 1}, {z2o_rev, 1, 0}, {m1, -1, 1}, {m1_rev, 1, -1}};
  for (const Case &c : ortho_cases) {
    const auto result = orthographic(box, c.options);
    if (!check(result.has_value(), "orthographic builds")) {
      continue;
    }
    check(near(0, clipDepth(*result, 1.0) - c.near_depth, 1e-6) &&
              near(0, clipDepth(*result, 3.0) - c.far_depth, 1e-6),
          "orthographic near and far map to the near and far depth");
  }
}

void testPerspectiveErrors() {
  const PerspectiveTan good{0.5F, 2.0F, 1.0F, 3.0F};
  const auto bad = [&](auto mutate, RenderingError error, const char *what) {
    PerspectiveTan p = good;
    mutate(p);
    check(hasError(perspectiveTan(p, z2o), error), what);
  };
  bad([](PerspectiveTan &p) { p.tan_half_fov_y = 0.0F; }, RenderingError::invalid_projection,
      "tan = 0");
  bad([](PerspectiveTan &p) { p.tan_half_fov_y = -0.5F; }, RenderingError::invalid_projection,
      "tan < 0");
  bad([](PerspectiveTan &p) { p.tan_half_fov_y = kNaN; }, RenderingError::invalid_projection,
      "tan NaN");
  bad([](PerspectiveTan &p) { p.tan_half_fov_y = kInf; }, RenderingError::invalid_projection,
      "tan inf");
  bad([](PerspectiveTan &p) { p.aspect = 0.0F; }, RenderingError::invalid_projection, "aspect 0");
  bad([](PerspectiveTan &p) { p.aspect = -1.0F; }, RenderingError::invalid_projection,
      "aspect < 0");
  bad([](PerspectiveTan &p) { p.near_distance = 0.0F; }, RenderingError::invalid_projection,
      "near 0");
  bad([](PerspectiveTan &p) { p.near_distance = -1.0F; }, RenderingError::invalid_projection,
      "near < 0");
  bad([](PerspectiveTan &p) { p.far_distance = 1.0F; }, RenderingError::invalid_projection,
      "far == near");
  bad([](PerspectiveTan &p) { p.far_distance = 0.5F; }, RenderingError::invalid_projection,
      "far < near");
  bad([](PerspectiveTan &p) { p.far_distance = kInf; }, RenderingError::invalid_projection,
      "far inf (finite)");
  bad([](PerspectiveTan &p) { p.tan_half_fov_y = 1.0e-39F; }, RenderingError::invalid_projection,
      "an element beyond the float range");
  // Infinite far with a near-only check still validates the rest.
  PerspectiveTan inf_bad = good;
  inf_bad.near_distance = 0.0F;
  check(hasError(perspectiveTan(inf_bad, z2o_inf), RenderingError::invalid_projection),
        "near 0, infinite far");

  // Options: zero-initialised and unnamed are invalid_option, and checked first.
  check(hasError(perspectiveTan(good, ProjectionOptions{}), RenderingError::invalid_option),
        "ProjectionOptions{}");
  // NOLINTBEGIN(clang-analyzer-optin.core.EnumCastOutOfRange)
  const ProjectionOptions unnamed{
      .depth = static_cast<DepthRange>(7), .reversed_z = false, .infinite_far = false};
  // NOLINTEND(clang-analyzer-optin.core.EnumCastOutOfRange)
  check(hasError(perspectiveTan(good, unnamed), RenderingError::invalid_option),
        "unnamed depth range");
  check(hasError(perspectiveFov({1.0F, 1.0F, 1.0F, 2.0F}, ProjectionOptions{}),
                 RenderingError::invalid_option),
        "perspectiveFov: invalid options");
  check(hasError(perspectiveFov({0.0F, 1.0F, 1.0F, 2.0F}, ProjectionOptions{}),
                 RenderingError::invalid_option),
        "perspectiveFov: invalid options win over a bad fov");

  // The field of view of perspectiveFov: strictly between 0 and pi.
  const auto fov = [&](float value) { return perspectiveFov({value, 1.0F, 1.0F, 3.0F}, z2o); };
  check(hasError(fov(0.0F), RenderingError::invalid_projection), "fov 0");
  check(hasError(fov(-0.5F), RenderingError::invalid_projection), "fov < 0");
  check(hasError(fov(static_cast<float>(kPi) + 0.001F), RenderingError::invalid_projection),
        "fov > pi");
  check(hasError(fov(kNaN), RenderingError::invalid_projection), "fov NaN");
  check(hasError(fov(kInf), RenderingError::invalid_projection), "fov inf");
  check(fov(1.0F).has_value() && fov(3.14F).has_value() && fov(0.001F).has_value(),
        "ordinary fov accepted");
}

void testOrthographic() {
  // l = -2, r = 2, b = -1, t = 1, n = 1, f = 3. By hand: P[0] = 2 / 4 = 0.5, P[5] = -2 / 2 = -1,
  // P[12] = P[13] = 0, P[15] = 1; zero_to_one: a = -1 / 2, b = -1 / 2 (reversed 0.5, 1.5);
  // minus_one_to_one: a = -2 / 2 = -1, b = -(3 + 1) / 2 = -2 (reversed 1, 2).
  const Orthographic box{-2.0F, 2.0F, -1.0F, 1.0F, 1.0F, 3.0F};
  struct Case {
    ProjectionOptions options;
    float a;
    float b;
  };
  for (const Case &c : {Case{z2o, -0.5F, -0.5F}, Case{z2o_rev, 0.5F, 1.5F}, Case{m1, -1.0F, -2.0F},
                        Case{m1_rev, 1.0F, 2.0F}}) {
    const auto result = orthographic(box, c.options);
    check(result && *result == matrix({0.5F, -1.0F, c.a, 0.0F, c.b, 1.0F}),
          "orthographic hand-computed matrix");
    // The offsets are +0 exactly (no negative zero in the golden hash).
    check(result && !std::signbit((*result)[12]) && !std::signbit((*result)[13]), "offsets are +0");
  }
  // Off-centre: l = 0, r = 4, b = 0, t = 2: x_clip = 0.5 x - 1, y_clip = -y + 1 (y flipped).
  const auto off = orthographic({0.0F, 4.0F, 0.0F, 2.0F, 1.0F, 3.0F}, z2o);
  check(off && (*off)[0] == 0.5F && (*off)[12] == -1.0F && (*off)[5] == -1.0F && (*off)[13] == 1.0F,
        "off-centre box: translation entries");
  check(off && geometry::transformPoint(*off, {0, 0, 0})[0] == -1.0F &&
            geometry::transformPoint(*off, {4, 2, 0})[0] == 1.0F &&
            geometry::transformPoint(*off, {0, 0, 0})[1] == 1.0F &&
            geometry::transformPoint(*off, {4, 2, 0})[1] == -1.0F,
        "the box edges map to clip +-1 with y flipped (view-up is clip -y)");
  // A near plane at or behind the camera is fine for an orthographic projection.
  check(orthographic({-1, 1, -1, 1, -2, 2}, z2o).has_value(),
        "negative near is valid for orthographic");

  check(hasError(orthographic(box, z2o_inf), RenderingError::invalid_option),
        "orthographic has no infinite far");
  check(hasError(orthographic(box, ProjectionOptions{}), RenderingError::invalid_option),
        "invalid options");
  const auto bad = [&](Orthographic o, const char *what) {
    check(hasError(orthographic(o, z2o), RenderingError::invalid_projection), what);
  };
  bad({2, -2, -1, 1, 1, 3}, "right < left");
  bad({1, 1, -1, 1, 1, 3}, "right == left");
  bad({-2, 2, 1, -1, 1, 3}, "top < bottom");
  bad({-2, 2, -1, 1, 3, 3}, "far == near");
  bad({-2, 2, -1, 1, 3, 1}, "far < near");
  bad({-2, kNaN, -1, 1, 1, 3}, "NaN right");
  bad({-2, 2, -1, 1, 1, kInf}, "infinite far");
  bad({-1.0e-40F, 1.0e-40F, -1, 1, 1, 3}, "2 / (r - l) beyond the float range");
}

void testView() {
  const auto look = lookAt({0, 0, 5}, {0, 0, 0}, {0, 1, 0});
  const auto proj = perspectiveTan({0.5F, 2.0F, 1.0F, 3.0F}, z2o);
  if (!check(look && proj, "view parts build")) {
    return;
  }
  const auto view = makeView(*look, *proj, z2o);
  if (!check(view.has_value(), "makeView accepts a lookAt matrix and a projection")) {
    return;
  }
  check(view->view == *look && view->projection == *proj &&
            view->options.depth == DepthRange::zero_to_one && !view->options.reversed_z &&
            !view->options.infinite_far,
        "View holds the three parts it was given");
  check(viewProjection(*view) == geometry::multiply(*proj, *look),
        "viewProjection is projection * view");
  const auto inverse = inverseViewProjection(*view);
  if (check(inverse.has_value(), "the view-projection inverts")) {
    const Mat4 product = geometry::multiply(*inverse, viewProjection(*view));
    bool identity_ok = true;
    for (std::size_t i = 0; i < 16; ++i) {
      identity_ok =
          identity_ok && near(product[i], static_cast<double>(geometry::identity()[i]), 1e-5);
    }
    check(identity_ok, "inverseViewProjection * viewProjection is the identity");
  }

  Mat4 projective_view = *look;
  projective_view[11] = -1.0F;
  check(hasError(makeView(projective_view, *proj, z2o), RenderingError::invalid_matrix),
        "view must be affine");
  Mat4 nan_projection = *proj;
  nan_projection[0] = kNaN;
  check(hasError(makeView(*look, nan_projection, z2o), RenderingError::non_finite_input),
        "NaN projection");
  Mat4 inf_view = *look;
  inf_view[14] = kInf;
  check(hasError(makeView(inf_view, *proj, z2o), RenderingError::non_finite_input),
        "infinite view");
  check(hasError(makeView(*look, *proj, ProjectionOptions{}), RenderingError::invalid_option),
        "invalid options");

  // A singular projection builds a View but its inverse fails with Geometry's error, passed
  // through.
  const auto flat = makeView(*look, Mat4{}, z2o);
  check(flat && rendering_test::hasForeignError(inverseViewProjection(*flat),
                                                geometry::GeometryError::singular_matrix),
        "singular view-projection: Geometry's error");

  // The Geometry options are field-by-field the same as the projection options.
  const ProjectionOptions mixed{
      .depth = DepthRange::minus_one_to_one, .reversed_z = true, .infinite_far = true};
  const auto fo = frustumOptions(mixed, true);
  const auto fo2 = frustumOptions(mixed, false);
  check(fo.depth == DepthRange::minus_one_to_one && fo.reversed_z && fo.normalize_planes &&
            !fo2.normalize_planes,
        "frustumOptions copies depth and reversed_z");
  const auto uo = unprojectOptions(mixed);
  check(uo.depth == DepthRange::minus_one_to_one && uo.reversed_z && uo.infinite_far,
        "unprojectOptions");
  static_assert(frustumOptions(z2o_rev, false).reversed_z && !unprojectOptions(z2o).infinite_far);
  // A zero-initialised ProjectionOptions maps to a zero depth, which Geometry refuses too.
  check(frustumOptions(ProjectionOptions{}, true).depth == static_cast<DepthRange>(0),
        "the zero depth stays invalid through the conversion");
}

// ---------------------------------------------------------------------------------------------
// Golden hash: look and the Tan / orthographic builders are bit-reproducible.
// ---------------------------------------------------------------------------------------------

std::uint64_t goldenHash() {
  std::uint64_t hash = rendering_test::fnv_offset;
  rendering_test::Lcg rng(0x286CA3E2A5EED001ULL);
  const auto hashMatrix = [&hash](const terreate::Result<Mat4> &m) {
    rendering_test::hashFloat(hash, m ? 1.0F : 0.0F);
    if (m) {
      for (const float v : *m) {
        rendering_test::hashFloat(hash, v);
      }
    }
  };
  const ProjectionOptions all[] = {z2o, z2o_rev, z2o_inf, z2o_rev_inf,
                                   m1,  m1_rev,  m1_inf,  m1_rev_inf};
  for (int round = 0; round < 64; ++round) {
    const Vec3 eye{rng.next(-8, 8), rng.next(-8, 8), rng.next(-8, 8)};
    const Vec3 target{rng.next(-8, 8), rng.next(-8, 8), rng.next(-8, 8)};
    const Vec3 up{rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)};
    hashMatrix(lookAt(eye, target, up));
    hashMatrix(lookTo(eye, target, up));
    const PerspectiveTan p{rng.next(0.1F, 3.0F), rng.next(0.5F, 3.0F), rng.next(0.01F, 1.0F),
                           rng.next(2.0F, 500.0F)};
    for (const ProjectionOptions &options : all) {
      hashMatrix(perspectiveTan(p, options));
      const Orthographic o{rng.next(-9, -1), rng.next(1, 9),  rng.next(-9, -1),
                           rng.next(1, 9),   rng.next(-1, 1), rng.next(2, 100)};
      hashMatrix(orthographic(o, options)); // the infinite-far options are errors: hashed as 0
    }
  }
  return hash;
}

// Captured under Nix GCC with -ffp-contract=off (see docs/architecture/rendering.md, "Numerics").
constexpr std::uint64_t golden_hash = 0x4fdc5c62d721b919ULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  check(first == goldenHash(), "the golden sequence is repeatable");
  if (!check(first == golden_hash, "the golden hash of the fixed sequence")) {
    std::fprintf(stderr, "%s: golden=0x%016llx\n", rendering_test::test_name,
                 static_cast<unsigned long long>(first));
  }
}

} // namespace

int main() {
  rendering_test::test_name = "rendering.view";
  testLookAt();
  testPerspectiveTables();
  testDepthMapping();
  testPerspectiveErrors();
  testOrthographic();
  testView();
  testDeterminism();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: view=PASS\n", rendering_test::test_name);
  return 0;
}
