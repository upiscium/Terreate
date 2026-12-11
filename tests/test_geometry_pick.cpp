// #328: screen picking (pick.hpp): `screenToRay` against forward projections built in this test
// (geometry_test_projections.hpp, the Vulkan conventions), the AABB pick helpers, and the recipe
// of the documentation (coarse AABB phase, then `transformRay` and `rayMesh`). CPU-only: this test
// links Terreate::Geometry alone. A pixel is computed from a world point with an independent
// forward transformation written here, and the ray must pass through that point.
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/pick.hpp>
#include <terreate/geometry/ray.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "geometry_test_projections.hpp"

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry public headers must not pull in Vulkan or GLFW"
#endif

namespace {
using namespace terreate::geometry;

const char *test_name = "geometry.pick";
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

class Lcg {
public:
  float next(float low, float high) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto top = static_cast<std::uint32_t>(state_ >> 40);
    return static_cast<float>(top) / 16777216.0F * (high - low) + low;
  }

private:
  std::uint64_t state_ = 0x5EED0328CAFEF00DULL;
};

using Vec3d = std::array<double, 3>;

// ---------------------------------------------------------------------------------------------
// The forward projection, independent of the library
// ---------------------------------------------------------------------------------------------

struct Ndc {
  double x;
  double y;
  double z;
  double w;
};

// `P * (V * (point, 1))` in binary64 with the column-major layout.
Ndc forward(const Mat4 &projection, const Mat4 &view, const Vec3 &point) {
  const std::array<double, 4> world{static_cast<double>(point[0]), static_cast<double>(point[1]),
                                    static_cast<double>(point[2]), 1.0};
  const auto apply = [](const Mat4 &matrix, const std::array<double, 4> &vector) {
    std::array<double, 4> result{};
    for (std::size_t row = 0; row < 4; ++row) {
      for (std::size_t column = 0; column < 4; ++column) {
        result[row] += static_cast<double>(matrix[column * 4 + row]) * vector[column];
      }
    }
    return result;
  };
  const auto clip = apply(projection, apply(view, world));
  return {clip[0] / clip[3], clip[1] / clip[3], clip[2] / clip[3], clip[3]};
}

// The distance from `point` to the line of `ray`.
double distanceToLine(const Ray &ray, const Vec3 &point) {
  const Vec3d offset{static_cast<double>(point[0]) - static_cast<double>(ray.origin[0]),
                     static_cast<double>(point[1]) - static_cast<double>(ray.origin[1]),
                     static_cast<double>(point[2]) - static_cast<double>(ray.origin[2])};
  const Vec3d direction{static_cast<double>(ray.direction[0]),
                        static_cast<double>(ray.direction[1]),
                        static_cast<double>(ray.direction[2])};
  const Vec3d cross{offset[1] * direction[2] - offset[2] * direction[1],
                    offset[2] * direction[0] - offset[0] * direction[2],
                    offset[0] * direction[1] - offset[1] * direction[0]};
  return std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2]) /
         std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] +
                   direction[2] * direction[2]);
}

struct Camera {
  const char *name;
  Mat4 view;
  Vec3 inside_point; // a point in front of the camera
};

struct Case {
  geometry_test::ProjectionSpec spec;
  bool perspective;
};

UnprojectOptions optionsOf(const Case &projection) {
  return {.depth = projection.spec.depth,
          .reversed_z = projection.spec.reversed_z,
          .infinite_far = projection.spec.infinite_far && projection.perspective};
}

Mat4 projectionOf(const Case &projection) {
  return projection.perspective ? geometry_test::perspective(projection.spec)
                                : geometry_test::orthographic(projection.spec);
}

std::vector<Case> allProjections() {
  std::vector<Case> cases;
  for (const DepthRange depth : {DepthRange::zero_to_one, DepthRange::minus_one_to_one}) {
    for (const bool reversed : {false, true}) {
      for (const bool perspective : {true, false}) {
        for (const bool infinite : {false, true}) {
          if (!perspective && infinite) {
            continue; // an orthographic projection has no infinite far plane
          }
          cases.push_back({{depth, reversed, infinite, 1.0F, 0.75F, 0.5F, 100.0F}, perspective});
        }
      }
    }
  }
  return cases;
}

std::vector<Camera> cameras() {
  return {{"translated", geometry_test::viewTranslation({1, 2, 5}), {1.25F, 2.5F, -7}},
          {"looking along -x", geometry_test::viewLookNegativeX(), {-9, 0.25F, -0.5F}}};
}

const Viewport screen{100.0F, 50.0F, 640.0F, 480.0F};

// A pixel (float) for the NDC position; the ndc y is NOT flipped.
ScreenPoint pixelOf(const Viewport &viewport, double ndc_x, double ndc_y) {
  return {static_cast<float>(static_cast<double>(viewport.x) +
                             (ndc_x + 1.0) * 0.5 * static_cast<double>(viewport.width)),
          static_cast<float>(static_cast<double>(viewport.y) +
                             (ndc_y + 1.0) * 0.5 * static_cast<double>(viewport.height))};
}

double nearDepth(const Case &projection) {
  const double low = projection.spec.depth == DepthRange::zero_to_one ? 0.0 : -1.0;
  return projection.spec.reversed_z ? 1.0 : low;
}

double farDepth(const Case &projection) {
  const double low = projection.spec.depth == DepthRange::zero_to_one ? 0.0 : -1.0;
  const double far = projection.spec.reversed_z ? low : 1.0;
  return (projection.spec.infinite_far && projection.perspective)
             ? (far + nearDepth(projection)) * 0.5
             : far;
}

void testRoundTrip() {
  int rays = 0;
  for (const Case &projection : allProjections()) {
    const Mat4 projection_matrix = projectionOf(projection);
    for (const Camera &camera : cameras()) {
      const std::string label =
          std::string(camera.name) + (projection.perspective ? " perspective" : " ortho") +
          (projection.spec.reversed_z ? " reversed" : "") +
          (projection.spec.infinite_far ? " infinite" : "") +
          (projection.spec.depth == DepthRange::zero_to_one ? " [0,1]" : " [-1,1]");
      const Mat4 view_proj = multiply(projection_matrix, camera.view);
      const auto inverse = invert(view_proj);
      if (!check(inverse.has_value(), "the view-projection inverts: " + label)) {
        continue;
      }
      const UnprojectOptions options = optionsOf(projection);
      Lcg rng;
      for (int round = 0; round < 40; ++round) {
        // A point in front of the camera: jitter the sample point along the view axes.
        Vec3 point = camera.inside_point;
        point[0] += rng.next(-0.5F, 0.5F);
        point[1] += rng.next(-0.5F, 0.5F);
        point[2] += rng.next(-0.5F, 0.5F);
        const Ndc ndc = forward(projection_matrix, camera.view, point);
        if (std::fabs(ndc.x) > 1.0 || std::fabs(ndc.y) > 1.0 || ndc.w <= 0.0) {
          if (projection.perspective || std::fabs(ndc.x) > 3.0) {
            continue; // outside the screen or behind the camera: nothing to check
          }
        }
        const ScreenPoint pixel = pixelOf(screen, ndc.x, ndc.y);
        const auto ray = screenToRay(screen, pixel, *inverse, options);
        if (!check(ray.has_value(), "screenToRay succeeds: " + label)) {
          continue;
        }
        ++rays;
        const double distance = distanceToLine(*ray, point);
        check(distance < 2.0e-3,
              "the ray passes through the point (" + std::to_string(distance) + "): " + label);
        check(ray->t_min == 0.0F && ray->t_max == (options.infinite_far ? kInf : 1.0F),
              "t range of the ray: " + label);
        // t = 0 on the near plane, t = 1 on the far plane (or the half-depth point).
        const Ndc at_near = forward(projection_matrix, camera.view, ray->origin);
        check(std::fabs(at_near.z - nearDepth(projection)) < 2.0e-3,
              "origin at the near depth: " + label);
        const Vec3 at_one = add(ray->origin, ray->direction);
        const Ndc at_far = forward(projection_matrix, camera.view, at_one);
        check(std::fabs(at_far.z - farDepth(projection)) < 2.0e-3,
              "t = 1 at the far depth: " + label);
        // The ray stays on the pixel: both ends project to it.
        check(std::fabs(at_near.x - ndc.x) < 2.0e-3 && std::fabs(at_near.y - ndc.y) < 2.0e-3 &&
                  std::fabs(at_far.x - ndc.x) < 2.0e-3 && std::fabs(at_far.y - ndc.y) < 2.0e-3,
              "both ends project to the pixel: " + label);
      }
    }
  }
  check(rays > 300, "the round trip is not vacuous");
}

void testPixelConventions() {
  const Case projection{{DepthRange::zero_to_one, false, false, 1.0F, 0.75F, 0.5F, 100.0F}, true};
  const Mat4 view = geometry_test::viewTranslation({0, 0, 0});
  const Mat4 view_proj = multiply(projectionOf(projection), view);
  const auto inverse = invert(view_proj);
  if (!check(inverse.has_value(), "inverse")) {
    return;
  }
  const UnprojectOptions options = optionsOf(projection);
  // The four corners and the centre of the viewport are NDC (+-1, +-1) and (0, 0), no flip.
  struct Corner {
    ScreenPoint pixel;
    double ndc_x;
    double ndc_y;
  };
  const std::array<Corner, 5> corners{Corner{{100, 50}, -1, -1}, Corner{{740, 50}, 1, -1},
                                      Corner{{100, 530}, -1, 1}, Corner{{740, 530}, 1, 1},
                                      Corner{{420, 290}, 0, 0}};
  for (const Corner &corner : corners) {
    const auto ray = screenToRay(screen, corner.pixel, *inverse, options);
    if (!check(ray.has_value(), "a corner pixel")) {
      continue;
    }
    const Ndc ndc =
        forward(projectionOf(projection), view, add(ray->origin, scale(ray->direction, 0.5F)));
    check(std::fabs(ndc.x - corner.ndc_x) < 1e-4 && std::fabs(ndc.y - corner.ndc_y) < 1e-4,
          "the corner pixel has the NDC of its corner");
  }
  // The pixel coordinates grow downward like clip y: a point ABOVE the axis (view +y) is in the
  // upper half of the image (smaller y).
  const Ndc above = forward(projectionOf(projection), view, {0, 1, -5});
  check(above.y < 0.0, "view +y has negative clip y (Vulkan)");
  const ScreenPoint upper = pixelOf(screen, above.x, above.y);
  check(upper.y < screen.y + screen.height * 0.5F,
        "above the axis is the upper half of the screen");
  const auto up_ray = screenToRay(screen, upper, *inverse, options);
  check(up_ray && up_ray->direction[1] > 0.0F, "the ray of an upper pixel points up in the view");
  // A pixel centre is the caller's job: half a pixel moves the ray by half a pixel.
  const auto left = screenToRay(screen, {420.0F, 290.0F}, *inverse, options);
  const auto centred = screenToRay(screen, {420.5F, 290.5F}, *inverse, options);
  check(left && centred && left->direction[0] < centred->direction[0],
        "the pixel is the point given, no hidden 0.5");
  // The viewport offset matters: the same pixel, a viewport at the origin, a different ray.
  const auto at_origin = screenToRay({0, 0, 640, 480}, {420.0F, 290.0F}, *inverse, options);
  check(at_origin && left && at_origin->direction != left->direction,
        "the viewport offset is used");
  // The direction is not normalised: its length is the near-to-far distance along the ray.
  check(left && length(left->direction) > 99.0F, "the direction spans the near to far planes");
  // A pixel outside the viewport is not clamped.
  check(screenToRay(screen, {-500.0F, -500.0F}, *inverse, options).has_value(),
        "outside the viewport");
}

void testScreenErrors() {
  const Case projection{{DepthRange::zero_to_one, false, false, 1.0F, 0.75F, 0.5F, 100.0F}, true};
  const Mat4 view_proj =
      multiply(projectionOf(projection), geometry_test::viewTranslation({0, 0, 0}));
  const auto inverse = invert(view_proj);
  if (!check(inverse.has_value(), "inverse")) {
    return;
  }
  const UnprojectOptions options = optionsOf(projection);
  const ScreenPoint centre{420.0F, 290.0F};
  check(hasError(screenToRay({0, 0, 0, 480}, centre, *inverse, options),
                 GeometryError::invalid_viewport),
        "zero width");
  check(hasError(screenToRay({0, 0, 640, -1}, centre, *inverse, options),
                 GeometryError::invalid_viewport),
        "negative height");
  check(hasError(screenToRay({kNaN, 0, 640, 480}, centre, *inverse, options),
                 GeometryError::invalid_viewport),
        "NaN viewport");
  check(hasError(screenToRay({0, 0, kInf, 480}, centre, *inverse, options),
                 GeometryError::invalid_viewport),
        "infinite viewport");
  check(
      hasError(screenToRay(screen, {kNaN, 0}, *inverse, options), GeometryError::non_finite_input),
      "NaN pixel");
  Mat4 nan_matrix = *inverse;
  nan_matrix[3] = kNaN;
  check(hasError(screenToRay(screen, centre, nan_matrix, options), GeometryError::non_finite_input),
        "NaN matrix");
  check(hasError(screenToRay(screen, centre, *inverse, UnprojectOptions{}),
                 GeometryError::invalid_option),
        "zero-initialised options");
  // A zero inverse: w = 0.
  check(hasError(screenToRay(screen, centre, Mat4{}, options), GeometryError::degenerate_ray),
        "w = 0");
  // A projective matrix that maps the near point to infinity: w = 0 at the near depth.
  Mat4 at_infinity = identity();
  at_infinity[15] = 0.0F;
  at_infinity[11] = 1.0F; // w = z + 0 ... w depends on z: zero at z = 0 (the near depth)
  check(hasError(screenToRay(screen, centre, at_infinity, options), GeometryError::degenerate_ray),
        "the near point at infinity");
  // The two points coincide: a matrix that ignores z.
  Mat4 flat = identity();
  flat[10] = 0.0F;
  check(hasError(screenToRay(screen, centre, flat, options), GeometryError::degenerate_ray),
        "near and far coincide");
  // From view-projection: the inverse is computed and equal to the explicit path.
  const auto direct = screenToRayFromViewProj(screen, centre, view_proj, options);
  const auto explicit_path = screenToRay(screen, centre, *inverse, options);
  check(direct && explicit_path && direct->origin == explicit_path->origin &&
            direct->direction == explicit_path->direction,
        "screenToRayFromViewProj inverts with invert");
  check(hasError(screenToRayFromViewProj(screen, centre, Mat4{}, options),
                 GeometryError::singular_matrix),
        "a singular view-projection");
  check(hasError(screenToRayFromViewProj({0, 0, 0, 0}, centre, view_proj, options),
                 GeometryError::invalid_viewport),
        "viewport error from the convenience function");
}

// ---------------------------------------------------------------------------------------------
// The pick helpers
// ---------------------------------------------------------------------------------------------

Aabb boxAt(float x) { return {{x - 0.5F, -0.5F, -0.5F}, {x + 0.5F, 0.5F, 0.5F}}; }

void testPickHelpers() {
  // Ids are NOT the indices: 100 + 7 * index.
  const std::vector<PickTarget> targets{{900, boxAt(10)}, {907, boxAt(4)},  {914, boxAt(7)},
                                        {921, boxAt(4)},  {928, boxAt(-6)}, {935, boxAt(50)}};
  const Ray ray{{0, 0, 0}, {1, 0, 0}, 0.0F, 20.0F};
  const auto nearest = pickNearestAabb(ray, targets);
  check(nearest && nearest->id == 907 && nearest->index == 1 && nearest->t_near == 3.5F,
        "the nearest box, ties to the smaller index");
  check(!pickNearestAabb(ray, std::span<const PickTarget>{}), "no targets");
  check(!pickNearestAabb({{0, 5, 0}, {1, 0, 0}, 0.0F, 20.0F}, targets), "no box hit");
  // Origin inside two boxes: both t_near == t_min, the smaller index.
  const std::vector<PickTarget> nested{{1, {{-1, -1, -1}, {2, 2, 2}}},
                                       {2, {{-2, -2, -2}, {3, 3, 3}}}};
  const auto inside = pickNearestAabb({{0, 0, 0}, {1, 0, 0}, 0.0F, kInf}, nested);
  check(inside && inside->id == 1 && inside->t_near == 0.0F, "origin inside two boxes");
  // t range limits the pick.
  check(!pickNearestAabb({{0, 0, 0}, {1, 0, 0}, 0.0F, 3.0F}, targets), "t_max before every box");
  // A NaN box is never picked.
  const std::vector<PickTarget> with_nan{{5, {{kNaN, 0, 0}, {1, 1, 1}}}, {6, boxAt(4)}};
  const auto skipped = pickNearestAabb(ray, with_nan);
  check(skipped && skipped->id == 6 && skipped->index == 1, "a NaN box is a miss");

  // Sorted output.
  std::array<PickHit, 6> out{};
  const auto count = pickSortedAabbs(ray, targets, out);
  // Four boxes: the one behind the origin and the one beyond t_max are not hit.
  if (check(count.has_value() && *count == 4, "four of the six boxes are hit")) {
    check(out[0].id == 907 && out[1].id == 921 && out[2].id == 914 && out[3].id == 900,
          "sorted by t_near, then index");
    check(out[0].index == 1 && out[1].index == 3 && out[2].index == 2 && out[3].index == 0,
          "indices of the sorted hits");
    check(out[0].t_near == 3.5F && out[1].t_near == 3.5F && out[2].t_near == 6.5F &&
              out[3].t_near == 9.5F,
          "t_near of the sorted hits");
  }
  // Capacity: the number of targets, whatever the hits.
  std::array<PickHit, 5> small{};
  small[0].id = 4242;
  check(hasError(pickSortedAabbs(ray, targets, small), GeometryError::output_too_small),
        "capacity below the target count");
  check(small[0].id == 4242, "nothing written on output_too_small");
  const auto none = pickSortedAabbs(ray, std::span<const PickTarget>{}, std::span<PickHit>{});
  check(none && *none == 0, "empty input needs no capacity");
  const auto no_hit = pickSortedAabbs({{0, 5, 0}, {1, 0, 0}, 0.0F, 20.0F}, targets, out);
  check(no_hit && *no_hit == 0, "no box hit");
  // Same result as the nearest helper.
  const auto sorted_again = pickSortedAabbs(ray, targets, out);
  check(sorted_again && nearest.has_value() && *sorted_again > 0 && out[0].id == nearest->id,
        "sorted[0] is the nearest");
}

// The recipe of docs/architecture/geometry.md: the coarse phase on world boxes, the precise phase
// on local meshes through `transformRay`.
const std::array<float, 24> cube_positions{-1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1,
                                           -1, -1, 1,  1, -1, 1,  1, 1, 1,  -1, 1, 1};
const std::array<std::uint32_t, 36> cube_indices{0, 3, 2, 0, 2, 1, 4, 5, 6, 4, 6, 7,
                                                 0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2,
                                                 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5};

struct Placed {
  std::uint64_t id;
  Mat4 world_from_local;
};

void testPickRecipe() {
  // Object 11: the cube turned 45 degrees about z, at the origin. Object 22: the cube at (-1, 3.4,
  // 0).
  Mat4 turned = identity();
  const float c = 0.70710678F;
  turned[0] = c;
  turned[1] = c;
  turned[4] = -c;
  turned[5] = c;
  Mat4 moved = identity();
  moved[12] = -1.5F;
  moved[13] = 3.4F;
  const std::vector<Placed> objects{{11, turned}, {22, moved}};
  const auto local_bounds = computeAabb(cube_positions, 3);
  if (!check(local_bounds.has_value(), "local bounds")) {
    return;
  }
  std::vector<PickTarget> targets;
  for (const Placed &object : objects) {
    const auto world = transformAabb(object.world_from_local, *local_bounds);
    if (!check(world.has_value(), "world bounds")) {
      return;
    }
    targets.push_back({object.id, *world});
  }
  // The ray follows x + y = 2.4: it crosses the corner of the first box, but misses the cube.
  const Ray ray{{5.2F, -2.8F, 0}, {-1, 1, 0}, 0.0F, kInf};
  const auto coarse = pickNearestAabb(ray, targets);
  check(coarse && coarse->id == 11, "the coarse phase picks the bigger box of the turned cube");
  const MeshRayOptions options{{CullMode::back, 1.0e-12}, true};
  float best = kInf;
  std::uint64_t picked_id = 0;
  std::array<PickHit, 2> candidates{};
  const auto count = pickSortedAabbs(ray, targets, candidates);
  if (!check(count && *count == 2, "both boxes are candidates")) {
    return;
  }
  for (std::size_t slot = 0; slot < *count; ++slot) {
    const Placed &object = objects[candidates[slot].index];
    const auto local_matrix = invertAffine(object.world_from_local);
    if (!check(local_matrix.has_value(), "the placement inverts")) {
      return;
    }
    const auto local_ray = transformRay(*local_matrix, ray);
    if (!check(local_ray.has_value(), "the ray transforms into local space")) {
      return;
    }
    const auto hit = rayMesh(*local_ray, cube_positions, 3,
                             IndexSpan{std::span<const std::uint32_t>(cube_indices)}, options);
    if (hit && hit->has_value() && (**hit).t < best) {
      best = (**hit).t;
      picked_id = candidates[slot].id;
    }
  }
  check(picked_id == 22, "the precise phase rejects the turned cube and picks the other");
  // The distance of the hit: the world point at t lies on the surface (y = 2.4 of the second cube).
  check(std::fabs(best - 5.7F) < 1e-3F, "the hit parameter is the world parameter");
}

// ---------------------------------------------------------------------------------------------
// Determinism
// ---------------------------------------------------------------------------------------------

constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
constexpr std::uint64_t fnv_prime = 1099511628211ULL;

void hashBits(std::uint64_t &hash, std::uint32_t bits) {
  for (int shift = 0; shift < 32; shift += 8) {
    hash ^= static_cast<std::uint8_t>(bits >> shift);
    hash *= fnv_prime;
  }
}

void hashFloat(std::uint64_t &hash, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof bits);
  hashBits(hash, bits);
}

std::uint64_t goldenHash() {
  std::uint64_t hash = fnv_offset;
  Lcg rng;
  for (const Case &projection : allProjections()) {
    const Mat4 view_proj = multiply(projectionOf(projection), geometry_test::viewLookNegativeX());
    const auto inverse = invert(view_proj);
    if (!inverse) {
      hashBits(hash, 0xBAD0U);
      continue;
    }
    for (int round = 0; round < 200; ++round) {
      const ScreenPoint pixel{rng.next(60, 780), rng.next(20, 560)};
      const auto ray = screenToRay(screen, pixel, *inverse, optionsOf(projection));
      hashBits(hash, ray ? 1U : 0U);
      if (ray) {
        for (const float value : ray->origin) {
          hashFloat(hash, value);
        }
        for (const float value : ray->direction) {
          hashFloat(hash, value);
        }
        hashFloat(hash, ray->t_max);
      }
    }
  }
  std::vector<PickTarget> targets;
  for (std::uint64_t id = 0; id < 40; ++id) {
    const Vec3 center{rng.next(-10, 10), rng.next(-10, 10), rng.next(-10, 10)};
    const Vec3 half{rng.next(0.1F, 2), rng.next(0.1F, 2), rng.next(0.1F, 2)};
    targets.push_back({id * 3 + 1, {sub(center, half), add(center, half)}});
  }
  std::vector<PickHit> out(targets.size());
  for (int round = 0; round < 2000; ++round) {
    const Ray ray{{rng.next(-12, 12), rng.next(-12, 12), rng.next(-12, 12)},
                  {rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)},
                  0.0F,
                  kInf};
    const auto nearest = pickNearestAabb(ray, targets);
    hashBits(hash, nearest ? static_cast<std::uint32_t>(nearest->index) + 1U : 0U);
    const auto count = pickSortedAabbs(ray, targets, out);
    if (count) {
      hashBits(hash, static_cast<std::uint32_t>(*count));
      for (std::size_t slot = 0; slot < *count; ++slot) {
        hashBits(hash, static_cast<std::uint32_t>(out[slot].index));
        hashFloat(hash, out[slot].t_near);
      }
    }
  }
  return hash;
}

constexpr std::uint64_t golden_hash = 0xd5d61f1bd584d886ULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  const std::uint64_t second = goldenHash();
  check(first == second, "the golden scene is repeatable");
  std::printf("%s: info: golden=0x%016llx\n", test_name, static_cast<unsigned long long>(first));
  check(first == golden_hash, "the golden hash of the fixed scene");
}

} // namespace

int main() {
  testRoundTrip();
  testPixelConventions();
  testScreenErrors();
  testPickHelpers();
  testPickRecipe();
  testDeterminism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: pick=PASS\n", test_name);
  return 0;
}
