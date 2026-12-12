// #286 part 1: matrices built by Rendering, handed to Geometry's `extractFrustum` and
// `screenToRay` with the SAME options (frustumOptions / unprojectOptions of one
// ProjectionOptions), must classify known points and give known rays for every combination of
// depth range x reversed Z x (finite, infinite far), and for the orthographic projection. The
// expected answers come from the camera geometry written here (a point at distance d along the
// view direction with lateral offsets), not from the matrices. CPU-only.
// Conventions: docs/architecture/rendering.md and docs/architecture/geometry.md.
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/pick.hpp>
#include <terreate/geometry/ray.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "rendering_test_support.hpp"

namespace {
using namespace terreate::rendering;
namespace geometry = terreate::geometry;
using rendering_test::check;

using Vec3d = std::array<double, 3>;

Vec3d sub(const Vec3d &a, const Vec3d &b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3d axpy(const Vec3d &a, double s, const Vec3d &b) {
  return {a[0] + s * b[0], a[1] + s * b[1], a[2] + s * b[2]};
}
double dotd(const Vec3d &a, const Vec3d &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3d crossd(const Vec3d &a, const Vec3d &b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
Vec3d normalized(const Vec3d &a) {
  const double l = std::sqrt(dotd(a, a));
  return {a[0] / l, a[1] / l, a[2] / l};
}
Vec3 toFloat(const Vec3d &a) {
  return {static_cast<float>(a[0]), static_cast<float>(a[1]), static_cast<float>(a[2])};
}

struct Combo {
  ProjectionOptions options;
  std::string name;
};

std::vector<Combo> perspectiveCombos() {
  std::vector<Combo> combos;
  for (const DepthRange depth : {DepthRange::zero_to_one, DepthRange::minus_one_to_one}) {
    for (const bool reversed : {false, true}) {
      for (const bool infinite : {false, true}) {
        combos.push_back({{.depth = depth, .reversed_z = reversed, .infinite_far = infinite},
                          std::string(depth == DepthRange::zero_to_one ? "z2o" : "m1") +
                              (reversed ? "/reversed" : "/standard") +
                              (infinite ? "/infinite" : "/finite")});
      }
    }
  }
  return combos;
}

// The camera basis written independently of the library.
struct Camera {
  Vec3d eye;
  Vec3d forward;
  Vec3d right;
  Vec3d up;
};

Camera makeCamera(const Vec3d &eye, const Vec3d &target) {
  Camera c{};
  c.eye = eye;
  c.forward = normalized(sub(target, eye));
  c.right = normalized(crossd(c.forward, {0.0, 1.0, 0.0}));
  c.up = crossd(c.right, c.forward);
  return c;
}

// The world point at distance `d` along the view direction with lateral offsets in units of the
// half extent at that distance (`x_fraction`: +1 is the right edge, `y_fraction`: +1 is the top).
struct Spot {
  double half_x;
  double half_y;
  double x_fraction;
  double y_fraction;
};

Vec3d pointAt(const Camera &c, double d, const Spot &spot) {
  Vec3d p = axpy(c.eye, d, c.forward);
  p = axpy(p, spot.x_fraction * spot.half_x, c.right);
  return axpy(p, spot.y_fraction * spot.half_y, c.up);
}

constexpr double kTan = 0.5;    // tan(fov_y / 2)
constexpr double kAspect = 2.0; // width / height
constexpr double kNear = 1.0;
constexpr double kFar = 50.0;

geometry::Intersection classifyPoint(const geometry::Frustum &frustum, const Vec3d &p) {
  return geometry::classify(frustum, geometry::Sphere{toFloat(p), 0.001F});
}

void testPerspectiveFrustum() {
  const Camera cam = makeCamera({5.0, 4.0, 6.0}, {-1.0, 1.0, 0.5});
  for (const Combo &combo : perspectiveCombos()) {
    const auto look = lookAt(toFloat(cam.eye), {-1.0F, 1.0F, 0.5F}, {0.0F, 1.0F, 0.0F});
    const auto proj = perspectiveTan({static_cast<float>(kTan), static_cast<float>(kAspect),
                                      static_cast<float>(kNear), static_cast<float>(kFar)},
                                     combo.options);
    if (!check(look && proj, combo.name + ": builds")) {
      continue;
    }
    const auto view = makeView(*look, *proj, combo.options);
    if (!check(view.has_value(), combo.name + ": makeView")) {
      continue;
    }
    const auto frustum =
        geometry::extractFrustum(viewProjection(*view), frustumOptions(view->options, true));
    if (!check(frustum.has_value(), combo.name + ": extractFrustum accepts the matrix")) {
      continue;
    }
    check(frustum->plane_count == (combo.options.infinite_far ? 5U : 6U),
          combo.name + ": plane count");

    int checked = 0;
    for (const double d : {0.5, 1.5, 10.0, 45.0, 60.0, 5000.0}) {
      const double half_y = d * kTan;
      const double half_x = half_y * kAspect;
      for (const double fx : {0.0, 0.6, -0.6, 1.4, -1.4}) {
        for (const double fy : {0.0, 0.6, -0.6, 1.4, -1.4}) {
          const bool in_depth = d > kNear && (combo.options.infinite_far || d < kFar);
          const bool expected_inside = in_depth && std::fabs(fx) < 1.0 && std::fabs(fy) < 1.0;
          const Vec3d p = pointAt(cam, d, {half_x, half_y, fx, fy});
          const auto result = classifyPoint(*frustum, p);
          const bool inside = result != geometry::Intersection::outside;
          if (inside != expected_inside) {
            check(false, combo.name + ": point at d=" + std::to_string(d) +
                             " fx=" + std::to_string(fx) + " fy=" + std::to_string(fy) +
                             " classified " + (inside ? "visible" : "outside"));
          }
          ++checked;
        }
      }
    }
    check(checked == 150, combo.name + ": all points examined");
    // A point behind the camera is outside.
    check(classifyPoint(*frustum, axpy(cam.eye, -3.0, cam.forward)) ==
              geometry::Intersection::outside,
          combo.name + ": behind the camera");
    // A box that straddles the near plane intersects; a box fully inside is inside.
    const Vec3d centre = pointAt(cam, 10.0, {10.0 * kTan * kAspect, 10.0 * kTan, 0.0, 0.0});
    const geometry::Aabb small{toFloat(axpy(centre, -0.1, {1.0, 1.0, 1.0})),
                               toFloat(axpy(centre, 0.1, {1.0, 1.0, 1.0}))};
    check(geometry::classify(*frustum, small) == geometry::Intersection::inside,
          combo.name + ": box inside");
    const Vec3d on_near = axpy(cam.eye, kNear, cam.forward);
    const geometry::Aabb across{toFloat(axpy(on_near, -0.05, {1.0, 1.0, 1.0})),
                                toFloat(axpy(on_near, 0.05, {1.0, 1.0, 1.0}))};
    check(geometry::classify(*frustum, across) == geometry::Intersection::intersecting,
          combo.name + ": box on the near plane");
  }
}

void testWrongOptionsAreDetected() {
  // The options are not decorative: reading a finite matrix as "infinite far" drops the far
  // plane, reading a zero_to_one matrix as minus_one_to_one changes the near plane. A point past
  // the far plane then is visible, which the correct options reject.
  const Camera cam = makeCamera({0.0, 0.0, 10.0}, {0.0, 0.0, 0.0});
  const ProjectionOptions options{
      .depth = DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false};
  const auto look = lookAt({0, 0, 10}, {0, 0, 0}, {0, 1, 0});
  const auto proj = perspectiveTan({0.5F, 2.0F, 1.0F, 50.0F}, options);
  if (!check(look && proj, "builds")) {
    return;
  }
  const Mat4 vp = geometry::multiply(*proj, *look);
  const Vec3d far_point = axpy(cam.eye, 80.0, cam.forward);
  const auto right = geometry::extractFrustum(vp, frustumOptions(options, true));
  check(right && classifyPoint(*right, far_point) == geometry::Intersection::outside,
        "correct options: past far is outside");
  // Reversed Z read of the same matrix: near and far swap, the point between them stays visible but
  // a point past the far plane is judged against the wrong plane pair.
  const auto reversed_read = geometry::extractFrustum(
      vp, frustumOptions(
              {.depth = DepthRange::zero_to_one, .reversed_z = true, .infinite_far = false}, true));
  check(reversed_read.has_value() &&
            geometry::frustumPlane(*reversed_read, geometry::FrustumPlane::near_plane).d !=
                geometry::frustumPlane(*right, geometry::FrustumPlane::near_plane).d,
        "a mismatching reversed_z changes the plane roles (so the options must be stated "
        "truthfully)");
}

// The pixel of a world point, from an independent forward transformation with the view and
// projection matrices (double precision): clip = P * V * p, ndc = clip / w, pixel without a flip.
bool toPixel(const View &view, const geometry::Viewport &viewport, const Vec3d &p,
             geometry::ScreenPoint &pixel) {
  const Mat4 vp = viewProjection(view);
  double clip[4];
  for (int row = 0; row < 4; ++row) {
    clip[row] = (static_cast<double>(vp[row]) * p[0] + static_cast<double>(vp[4 + row]) * p[1]) +
                static_cast<double>(vp[8 + row]) * p[2] + static_cast<double>(vp[12 + row]);
  }
  if (!(clip[3] > 0.0)) {
    return false;
  }
  pixel.x = static_cast<float>(viewport.x + (clip[0] / clip[3] + 1.0) * 0.5 * viewport.width);
  pixel.y = static_cast<float>(viewport.y + (clip[1] / clip[3] + 1.0) * 0.5 * viewport.height);
  return true;
}

double distanceToRay(const geometry::Ray &ray, const Vec3d &p) {
  const Vec3d o{ray.origin[0], ray.origin[1], ray.origin[2]};
  const Vec3d d = normalized({ray.direction[0], ray.direction[1], ray.direction[2]});
  const Vec3d v = sub(p, o);
  const Vec3d closest = axpy(o, dotd(v, d), d);
  const Vec3d diff = sub(p, closest);
  return std::sqrt(dotd(diff, diff));
}

void testScreenToRay() {
  const Camera cam = makeCamera({5.0, 4.0, 6.0}, {-1.0, 1.0, 0.5});
  const geometry::Viewport viewport{10.0F, 20.0F, 200.0F, 100.0F}; // aspect 2, off-origin
  for (const Combo &combo : perspectiveCombos()) {
    const auto look = lookAt(toFloat(cam.eye), {-1.0F, 1.0F, 0.5F}, {0.0F, 1.0F, 0.0F});
    const auto proj = perspectiveTan({static_cast<float>(kTan), static_cast<float>(kAspect),
                                      static_cast<float>(kNear), static_cast<float>(kFar)},
                                     combo.options);
    if (!check(look && proj, combo.name + ": builds")) {
      continue;
    }
    const auto view = makeView(*look, *proj, combo.options);
    const auto inverse = view ? inverseViewProjection(*view)
                              : terreate::Result<Mat4>(std::unexpected(terreate::Error{{}}));
    if (!check(view && inverse, combo.name + ": view and inverse")) {
      continue;
    }
    const auto options = unprojectOptions(view->options);

    // Round trip: a world point -> pixel -> ray passes through the point.
    for (const double d : {2.0, 10.0, 30.0}) {
      for (const double fx : {0.0, 0.7, -0.7}) {
        for (const double fy : {0.0, 0.5, -0.5}) {
          const Vec3d p = pointAt(cam, d, {d * kTan * kAspect, d * kTan, fx, fy});
          geometry::ScreenPoint pixel{};
          if (!check(toPixel(*view, viewport, p, pixel), combo.name + ": point projects")) {
            continue;
          }
          const auto ray = geometry::screenToRay(viewport, pixel, *inverse, options);
          if (!check(ray.has_value(), combo.name + ": screenToRay succeeds")) {
            continue;
          }
          check(distanceToRay(*ray, p) < 2.0e-3 * (1.0 + d),
                combo.name + ": the ray passes through the picked point (d=" + std::to_string(d) +
                    ")");
          // The ray points away from the camera (its direction has a positive forward component).
          check(dotd({ray->direction[0], ray->direction[1], ray->direction[2]}, cam.forward) > 0.0,
                combo.name + ": the ray points forward");
        }
      }
    }

    // The centre pixel: origin on the near plane on the optical axis, direction along forward.
    const geometry::ScreenPoint centre{110.0F, 70.0F};
    const auto middle = geometry::screenToRay(viewport, centre, *inverse, options);
    if (check(middle.has_value(), combo.name + ": centre ray")) {
      const Vec3d expected_origin = axpy(cam.eye, kNear, cam.forward);
      const Vec3d o{middle->origin[0], middle->origin[1], middle->origin[2]};
      const Vec3d off = sub(o, expected_origin);
      check(std::sqrt(dotd(off, off)) < 1.0e-4, combo.name + ": origin is on the near plane");
      const Vec3d dir =
          normalized({middle->direction[0], middle->direction[1], middle->direction[2]});
      check(dotd(dir, cam.forward) > 1.0 - 1.0e-6,
            combo.name + ": centre direction is the view direction");
      check(combo.options.infinite_far == std::isinf(middle->t_max),
            combo.name + ": t_max is infinite exactly when the far plane is");
    }

    // The y flip and handedness end to end: the TOP pixel row (y = viewport.y) looks toward the
    // camera's up side, the LEFT column (x = viewport.x) toward its left.
    const auto top = geometry::screenToRay(viewport, {110.0F, 20.0F}, *inverse, options);
    const auto left = geometry::screenToRay(viewport, {10.0F, 70.0F}, *inverse, options);
    if (check(top && left, combo.name + ": edge rays")) {
      const Vec3d top_dir = normalized({top->direction[0], top->direction[1], top->direction[2]});
      const Vec3d left_dir =
          normalized({left->direction[0], left->direction[1], left->direction[2]});
      // Half of the field of view: the angle to the axis has tangent 0.5 (top) and 1.0 (left).
      check(dotd(top_dir, cam.up) > 0.0 && std::fabs(dotd(top_dir, cam.right)) < 1.0e-5 &&
                std::fabs(dotd(top_dir, cam.up) / dotd(top_dir, cam.forward) - kTan) < 1.0e-4,
            combo.name + ": the top pixel row looks up with tan(fov/2)");
      check(dotd(left_dir, cam.right) < 0.0 && std::fabs(dotd(left_dir, cam.up)) < 1.0e-5 &&
                std::fabs(-dotd(left_dir, cam.right) / dotd(left_dir, cam.forward) -
                          kTan * kAspect) < 1.0e-4,
            combo.name + ": the left pixel column looks left with tan(fov/2) * aspect");
    }

    // screenToRayFromViewProj with the same options gives the same ray (up to inversion rounding).
    const auto direct =
        geometry::screenToRayFromViewProj(viewport, centre, viewProjection(*view), options);
    check(direct.has_value() && middle.has_value() &&
              distanceToRay(*direct, {middle->origin[0], middle->origin[1], middle->origin[2]}) <
                  1.0e-3,
          combo.name + ": screenToRayFromViewProj agrees");
  }
}

void testOrthographic() {
  // A camera at (0, 0, 5) looking down -z: the view box is [-2, 2] x [-1, 1] in x and y, depth
  // [1, 3] in front of the camera, i.e. world z in [2, 4].
  const auto look = lookAt({0, 0, 5}, {0, 0, 0}, {0, 1, 0});
  if (!check(look.has_value(), "ortho camera")) {
    return;
  }
  for (const DepthRange depth : {DepthRange::zero_to_one, DepthRange::minus_one_to_one}) {
    for (const bool reversed : {false, true}) {
      const ProjectionOptions options{
          .depth = depth, .reversed_z = reversed, .infinite_far = false};
      const std::string name = std::string(depth == DepthRange::zero_to_one ? "z2o" : "m1") +
                               (reversed ? "/reversed" : "/standard") + "/orthographic";
      const auto proj = orthographic({-2.0F, 2.0F, -1.0F, 1.0F, 1.0F, 3.0F}, options);
      const auto view = proj ? makeView(*look, *proj, options)
                             : terreate::Result<View>(std::unexpected(terreate::Error{{}}));
      if (!check(view.has_value(), name + ": builds")) {
        continue;
      }
      const auto frustum =
          geometry::extractFrustum(viewProjection(*view), frustumOptions(view->options, true));
      if (!check(frustum.has_value(), name + ": extractFrustum")) {
        continue;
      }
      const auto visible = [&](float x, float y, float z) {
        return geometry::classify(*frustum, geometry::Sphere{{x, y, z}, 0.001F}) !=
               geometry::Intersection::outside;
      };
      check(visible(0, 0, 3), name + ": the box centre is visible");
      check(visible(1.8F, 0.9F, 2.2F) && visible(-1.8F, -0.9F, 3.8F),
            name + ": inside the corners");
      check(!visible(2.5F, 0, 3) && !visible(-2.5F, 0, 3) && !visible(0, 1.5F, 3) &&
                !visible(0, -1.5F, 3),
            name + ": outside the sides");
      check(!visible(0, 0, 4.5F), name + ": closer than the near distance");
      check(!visible(0, 0, 1.5F), name + ": beyond the far distance");
      check(!visible(0, 0, 6.0F), name + ": behind the camera");

      // The ray through the pixel at the top-left corner: parallel to the view direction (an
      // orthographic ray), starting on the near plane at the top-left of the box.
      const auto inverse = inverseViewProjection(*view);
      const geometry::Viewport viewport{0.0F, 0.0F, 400.0F, 100.0F};
      const auto ray = inverse
                           ? geometry::screenToRay(viewport, {0.0F, 0.0F}, *inverse,
                                                   unprojectOptions(view->options))
                           : terreate::Result<geometry::Ray>(std::unexpected(terreate::Error{{}}));
      if (check(ray.has_value(), name + ": screenToRay")) {
        check(std::fabs(ray->origin[0] + 2.0F) < 1e-5F &&
                  std::fabs(ray->origin[1] - 1.0F) < 1e-5F &&
                  std::fabs(ray->origin[2] - 4.0F) < 1e-5F,
              name + ": the top-left pixel starts at the top-left of the near plane");
        const Vec3d dir = normalized({ray->direction[0], ray->direction[1], ray->direction[2]});
        check(std::fabs(dir[0]) < 1e-6 && std::fabs(dir[1]) < 1e-6 && dir[2] < -0.999999,
              name + ": an orthographic ray is parallel to the view direction");
      }
    }
  }
}

// A Transform of a model composed with the view: model-space clip planes (the `P * V * M` of the
// Geometry docs) classify model-space points.
void testModelSpaceFrustum() {
  const ProjectionOptions options{
      .depth = DepthRange::zero_to_one, .reversed_z = true, .infinite_far = true};
  const auto look = lookAt({0, 0, 10}, {0, 0, 0}, {0, 1, 0});
  const auto proj = perspectiveTan({1.0F, 1.0F, 0.5F, 1.0F}, options);
  if (!check(look && proj, "builds")) {
    return;
  }
  const auto view = makeView(*look, *proj, options);
  Transform model;
  model.translation = {100.0F, 0.0F, 0.0F};
  const Mat4 mvp = geometry::multiply(viewProjection(*view), toMatrix(model));
  const auto frustum = geometry::extractFrustum(mvp, frustumOptions(options, true));
  if (!check(view && frustum.has_value(), "model-space frustum")) {
    return;
  }
  // The model origin is at world (100, 0, 0): outside the world frustum, but the model-space point
  // (0, 0, 0) of this model is where the model sits, and (-100, 0, 0) in model space is world 0.
  check(geometry::classify(*frustum, geometry::Sphere{{-100.0F, 0.0F, 0.0F}, 0.01F}) !=
            geometry::Intersection::outside,
        "model-space point that lands on the optical axis is visible");
  check(geometry::classify(*frustum, geometry::Sphere{{0.0F, 0.0F, 0.0F}, 0.01F}) ==
            geometry::Intersection::outside,
        "the model origin (world x = 100) is outside");
}

} // namespace

int main() {
  rendering_test::test_name = "rendering.integration";
  testPerspectiveFrustum();
  testWrongOptionsAreDetected();
  testScreenToRay();
  testOrthographic();
  testModelSpaceFrustum();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: integration=PASS\n", rendering_test::test_name);
  return 0;
}
