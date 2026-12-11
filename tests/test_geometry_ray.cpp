// #328: rays (ray.hpp): the ray value, the slab, sphere and triangle tests, the brute-force mesh
// queries, `transformRay` and the determinism of the whole pipeline. CPU-only: this test links
// Terreate::Geometry alone. Expected values are hand-computed or come from independent binary64
// reference code written in this test (plane intersection and Ericson's barycentric
// coordinates for the triangle, the twelve triangles of a box mesh for the slab).
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/ray.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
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

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry public headers must not pull in Vulkan or GLFW"
#endif

namespace {
using namespace terreate::geometry;

const char *test_name = "geometry.ray";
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
  std::uint32_t nextIndex(std::uint32_t bound) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>((state_ >> 33) % bound);
  }

private:
  std::uint64_t state_ = 0x0BADC0DE12345678ULL;
};

bool near(float actual, double expected, double tolerance) {
  return std::fabs(static_cast<double>(actual) - expected) <= tolerance;
}

Ray rayOf(const Vec3 &origin, const Vec3 &direction) { return {origin, direction, 0.0F, kInf}; }

const TriangleOptions both_faces{CullMode::none, 1.0e-12};
const TriangleOptions back_culled{CullMode::back, 1.0e-12};
const TriangleOptions front_culled{CullMode::front, 1.0e-12};

// ---------------------------------------------------------------------------------------------
// The ray value
// ---------------------------------------------------------------------------------------------

void testRayValue() {
  const Ray good{{1, 2, 3}, {0, 0, -2}, 0.0F, 10.0F};
  const auto made = makeRay(good);
  check(made && made->direction == good.direction && made->t_max == 10.0F,
        "a valid ray is returned");
  check(makeRay(rayOf({0, 0, 0}, {0, 1, 0})).has_value(), "t_max = infinity is valid");
  check(hasError(makeRay({{kNaN, 0, 0}, {0, 0, 1}, 0.0F, 1.0F}), GeometryError::non_finite_input),
        "NaN origin");
  check(hasError(makeRay({{0, 0, 0}, {0, kInf, 1}, 0.0F, 1.0F}), GeometryError::non_finite_input),
        "infinite direction");
  check(hasError(makeRay({{0, 0, 0}, {0, 0, 1}, kNaN, 1.0F}), GeometryError::non_finite_input),
        "NaN t_min");
  check(hasError(makeRay({{0, 0, 0}, {0, 0, 1}, 0.0F, kNaN}), GeometryError::non_finite_input),
        "NaN t_max");
  check(hasError(makeRay({{0, 0, 0}, {0, 0, 1}, 0.0F, -kInf}), GeometryError::non_finite_input),
        "-infinity t_max");
  check(hasError(makeRay({{0, 0, 0}, {0, 0, 0}, 0.0F, 1.0F}), GeometryError::degenerate_ray),
        "zero direction");
  check(hasError(makeRay({{0, 0, 0}, {-0.0F, 0, 0}, 0.0F, 1.0F}), GeometryError::degenerate_ray),
        "negative-zero direction");
  check(hasError(makeRay({{0, 0, 0}, {0, 0, 1}, -1.0F, 1.0F}), GeometryError::degenerate_ray),
        "negative t_min");
  check(hasError(makeRay({{0, 0, 0}, {0, 0, 1}, 2.0F, 1.0F}), GeometryError::degenerate_ray),
        "t_max below t_min");
  check(makeRay({{0, 0, 0}, {0, 0, 1}, 1.0F, 1.0F}).has_value(), "t_min == t_max is valid");

  // normalizedRay: unit direction, the parameter bounds scale with the length, same points.
  const auto unit = normalizedRay({{1, 2, 3}, {0, 3, 4}, 1.0F, 4.0F});
  if (check(unit.has_value(), "normalizedRay of a valid ray")) {
    check(near(unit->direction[1], 0.6, 1e-7) && near(unit->direction[2], 0.8, 1e-7),
          "the direction is divided by its length");
    check(unit->t_min == 5.0F && unit->t_max == 20.0F, "t_min and t_max are multiplied by 5");
    // The point at t = 4 of the old ray is the point at t = 20 of the new one.
    check(near(unit->origin[2] + unit->t_max * unit->direction[2], 3.0 + 4.0 * 4.0, 1e-5),
          "the same end point");
  }
  const auto endless = normalizedRay(rayOf({0, 0, 0}, {0, 0, 2}));
  check(endless && endless->t_max == kInf && endless->direction == Vec3{0, 0, 1},
        "an infinite t_max stays infinite");
  check(hasError(normalizedRay(rayOf({0, 0, 0}, {0, 0, 0})), GeometryError::degenerate_ray),
        "normalizedRay of a zero direction");
  check(hasError(normalizedRay({{0, 0, 0}, {0, 0, 1e30F}, 0.0F, 1.0e30F}),
                 GeometryError::non_finite_input),
        "a scaled bound that does not fit in a float");
}

// ---------------------------------------------------------------------------------------------
// rayAabb
// ---------------------------------------------------------------------------------------------

const Aabb cube{{-1, -1, -1}, {1, 1, 1}};

void testAabbFaces() {
  // Head-on at each of the six faces, from outside: enters at 4, leaves at 6.
  for (std::size_t axis = 0; axis < 3; ++axis) {
    for (const float side : {-1.0F, 1.0F}) {
      Vec3 origin{0.25F, -0.5F, 0.125F};
      Vec3 direction{0, 0, 0};
      origin[axis] = 5.0F * side;
      direction[axis] = -side;
      const auto hit = rayAabb(rayOf(origin, direction), cube);
      check(hit && hit->t_near == 4.0F && hit->t_far == 6.0F,
            "head-on at axis " + std::to_string(axis) + " side " + std::to_string(side));
    }
  }
  // From inside: starts inside, t_near == t_min.
  const auto inside = rayAabb(rayOf({0, 0, 0}, {1, 0, 0}), cube);
  check(inside && inside->t_near == 0.0F && inside->t_far == 1.0F, "from inside");
  const auto shifted = rayAabb({{0, 0, 0}, {1, 0, 0}, 0.5F, kInf}, cube);
  check(shifted && shifted->t_near == 0.5F && shifted->t_far == 1.0F, "t_near is t_min inside");
  // The direction is not normalised: t is in units of the direction.
  const auto doubled = rayAabb(rayOf({-5, 0, 0}, {2, 0, 0}), cube);
  check(doubled && doubled->t_near == 2.0F && doubled->t_far == 3.0F, "t in units of d");
  // Negative directions on all axes, diagonal.
  const auto diagonal = rayAabb(rayOf({3, 3, 3}, {-1, -1, -1}), cube);
  check(diagonal && diagonal->t_near == 2.0F && diagonal->t_far == 4.0F, "negative diagonal");
  // Behind the box.
  check(!rayAabb(rayOf({5, 0, 0}, {1, 0, 0}), cube), "box behind the origin");
  check(!rayAabb(rayOf({0, 5, 0}, {1, 0, 0}), cube), "ray passing beside the box");
}

void testAabbBoundaries() {
  // Grazing an edge (the line lies in the faces x = -1 and... y = 1, z = 1): inclusive hit.
  const auto edge = rayAabb(rayOf({-5, 1, 1}, {1, 0, 0}), cube);
  check(edge && edge->t_near == 4.0F && edge->t_far == 6.0F, "along an edge is a hit");
  // Touching a single vertex: the line (2 - s, 1, s) meets the box only at (1, 1, 1).
  const auto vertex = rayAabb(rayOf({2, 1, 0}, {-1, 0, 1}), cube);
  check(vertex && vertex->t_near == 1.0F && vertex->t_far == 1.0F, "touching a vertex is a hit");
  // Touching a face from the side (the line lies in the plane x = 1).
  check(rayAabb(rayOf({1, -5, 0}, {0, 1, 0}), cube).has_value(), "in the plane of a face");
  // One ulp outside is a miss.
  const float above = std::nextafter(1.0F, 2.0F);
  check(!rayAabb(rayOf({2, above, 0}, {-1, 0, 1}), cube), "one ulp beside the vertex line");
  check(!rayAabb(rayOf({-5, above, 1}, {1, 0, 0}), cube), "one ulp beside the edge");
  check(!rayAabb(rayOf({above, -5, 0}, {0, 1, 0}), cube), "one ulp beside the face plane");
  // The origin on the surface counts as inside.
  const auto surface = rayAabb(rayOf({1, 0, 0}, {1, 0, 0}), cube);
  check(surface && surface->t_near == 0.0F && surface->t_far == 0.0F, "origin on a face, leaving");
  const auto entering = rayAabb(rayOf({1, 0, 0}, {-1, 0, 0}), cube);
  check(entering && entering->t_near == 0.0F && entering->t_far == 2.0F, "origin on a face, in");
}

void testAabbParallelAndClipping() {
  // A zero (or negative-zero) component: the origin must be inside the slab, no 0 * inf.
  const auto parallel = rayAabb(rayOf({0.5F, 0.5F, -5}, {0, 0, 1}), cube);
  check(parallel && parallel->t_near == 4.0F && parallel->t_far == 6.0F, "parallel axes inside");
  const auto negative_zero = rayAabb(rayOf({0.5F, 0.5F, -5}, {-0.0F, -0.0F, 1}), cube);
  check(negative_zero && negative_zero->t_near == 4.0F, "negative-zero components inside");
  check(!rayAabb(rayOf({1.5F, 0.5F, -5}, {0, 0, 1}), cube), "parallel axis outside the slab");
  check(!rayAabb(rayOf({1.5F, 0.5F, -5}, {-0.0F, 0, 1}), cube), "-0 axis outside the slab");
  check(!rayAabb(rayOf({-1.5F, 0.5F, -5}, {-0.0F, 0, 1}), cube), "-0 axis outside, low side");
  // A zero direction is a hit only from inside, with the whole [t_min, t_max].
  const auto still = rayAabb({{0, 0, 0}, {0, 0, 0}, 0.0F, 7.0F}, cube);
  check(still && still->t_near == 0.0F && still->t_far == 7.0F, "zero direction inside");
  check(!rayAabb(rayOf({5, 0, 0}, {0, 0, 0}), cube), "zero direction outside");
  // Clipping to [t_min, t_max].
  const auto clipped_near = rayAabb({{-5, 0, 0}, {1, 0, 0}, 5.0F, 100.0F}, cube);
  check(clipped_near && clipped_near->t_near == 5.0F && clipped_near->t_far == 6.0F, "t_min clips");
  const auto clipped_far = rayAabb({{-5, 0, 0}, {1, 0, 0}, 0.0F, 5.0F}, cube);
  check(clipped_far && clipped_far->t_near == 4.0F && clipped_far->t_far == 5.0F, "t_max clips");
  check(!rayAabb({{-5, 0, 0}, {1, 0, 0}, 7.0F, kInf}, cube), "t_min beyond the box");
  check(!rayAabb({{-5, 0, 0}, {1, 0, 0}, 0.0F, 3.0F}, cube), "t_max before the box");
  const auto touching = rayAabb({{-5, 0, 0}, {1, 0, 0}, 0.0F, 4.0F}, cube);
  check(touching && touching->t_near == 4.0F && touching->t_far == 4.0F, "t_max at the face");
  // An infinite t_max: unbounded where no axis bounds it.
  const auto endless = rayAabb(rayOf({0, 0, 0}, {0, 0, 0}), cube);
  check(endless && endless->t_far == kInf, "infinite t_max inside with a zero direction");
  // A box of zero size on every axis, and on one axis.
  const Aabb point{{0, 0, 0}, {0, 0, 0}};
  const auto through = rayAabb(rayOf({-1, 0, 0}, {1, 0, 0}), point);
  check(through && through->t_near == 1.0F && through->t_far == 1.0F, "ray through a point box");
  check(!rayAabb(rayOf({-1, 0.1F, 0}, {1, 0, 0}), point), "ray beside a point box");
  const Aabb sheet{{-1, -1, 0}, {1, 1, 0}};
  const auto sheet_hit = rayAabb(rayOf({0.5F, 0.5F, 3}, {0, 0, -1}), sheet);
  check(sheet_hit && sheet_hit->t_near == 3.0F && sheet_hit->t_far == 3.0F, "a flat box");
  check(!rayAabb(rayOf({0.5F, 0.5F, 3}, {1, 0, 0}), sheet), "parallel to a flat box");
  // NaN: unspecified but safe, in practice a miss.
  check(!rayAabb(rayOf({kNaN, 0, 0}, {1, 0, 0}), cube), "NaN origin");
  check(!rayAabb(rayOf({-5, 0, 0}, {kNaN, 0, 0}), cube), "NaN direction");
  check(!rayAabb(rayOf({-5, 0, 0}, {1, 0, 0}), {{kNaN, -1, -1}, {1, 1, 1}}), "NaN box");
  // Large values do not overflow: the quotient is formed in binary64.
  const auto huge = rayAabb(rayOf({-3.0e38F, 0, 0}, {1.0e-30F, 0, 0}), {{-1, -1, -1}, {1, 1, 1}});
  check(!huge.has_value() || huge->t_near <= huge->t_far, "huge quotients are safe");
}

// ---------------------------------------------------------------------------------------------
// raySphere
// ---------------------------------------------------------------------------------------------

void testSphere() {
  const Sphere ball{{1, 2, 3}, 2.0F};
  const auto head_on = raySphere(rayOf({-5, 2, 3}, {1, 0, 0}), ball);
  check(head_on && head_on->t_near == 4.0F && head_on->t_far == 8.0F, "head-on");
  const auto scaled = raySphere(rayOf({-5, 2, 3}, {2, 0, 0}), ball);
  check(scaled && scaled->t_near == 2.0F && scaled->t_far == 4.0F, "t in units of d");
  check(!raySphere(rayOf({-5, 5.5F, 3}, {1, 0, 0}), ball), "miss");
  const auto tangent = raySphere(rayOf({-5, 4, 3}, {1, 0, 0}), ball);
  check(tangent && tangent->t_near == 6.0F && tangent->t_far == 6.0F, "tangent is a hit");
  check(!raySphere(rayOf({-5, std::nextafter(4.0F, 5.0F), 3}, {1, 0, 0}), ball),
        "one ulp beyond the tangent");
  const auto inside = raySphere(rayOf({1, 2, 3}, {1, 0, 0}), ball);
  check(inside && inside->t_near == 0.0F && inside->t_far == 2.0F, "origin inside");
  const auto inside_clipped = raySphere({{1, 2, 3}, {1, 0, 0}, 0.0F, 1.0F}, ball);
  check(inside_clipped && inside_clipped->t_far == 1.0F, "t_max clips inside");
  check(!raySphere(rayOf({5, 2, 3}, {1, 0, 0}), ball), "sphere behind the origin");
  check(!raySphere({{-5, 2, 3}, {1, 0, 0}, 0.0F, 3.0F}, ball), "sphere beyond t_max");
  check(!raySphere({{-5, 2, 3}, {1, 0, 0}, 9.0F, kInf}, ball), "sphere before t_min");
  // Oblique direction, not unit: compare with the analytic chord.
  const auto oblique = raySphere(rayOf({-5, 2, 3}, {4, 3, 0}), {{1, 2, 3}, 4.0F});
  if (check(oblique.has_value(), "oblique ray hits") && oblique) {
    // |oc + t d|^2 = r^2 with oc = (-6, 0, 0), d = (4, 3, 0): 25 t^2 - 48 t + 36 - 16 = 0.
    const double disc = std::sqrt(48.0 * 48.0 - 4.0 * 25.0 * 20.0);
    check(near(oblique->t_near, (48.0 - disc) / 50.0, 1e-6) &&
              near(oblique->t_far, (48.0 + disc) / 50.0, 1e-6),
          "oblique chord");
  }
  // The stable form: far away, a ray that barely enters the unit sphere. y = 1 - 2^-24.
  const float shallow = std::nextafter(1.0F, 0.0F);
  const auto grazing = raySphere(rayOf({-64, shallow, 0}, {1, 0, 0}), {{0, 0, 0}, 1.0F});
  if (check(grazing.has_value(), "a shallow chord is a hit") && grazing) {
    const double half =
        std::sqrt(1.0 - static_cast<double>(shallow) * static_cast<double>(shallow));
    check(near(grazing->t_near, 64.0 - half, 8.0e-6) && near(grazing->t_far, 64.0 + half, 8.0e-6),
          "the shallow chord is accurate");
  }
  check(!raySphere(rayOf({-64, std::nextafter(1.0F, 2.0F), 0}, {1, 0, 0}), {{0, 0, 0}, 1.0F}),
        "just outside, far away");
  // A point-sphere, a negative radius, a zero direction, NaN.
  const auto point = raySphere(rayOf({-1, 0, 0}, {1, 0, 0}), {{0, 0, 0}, 0.0F});
  check(point && point->t_near == 1.0F && point->t_far == 1.0F, "radius 0");
  check(!raySphere(rayOf({-1, 0, 0}, {1, 0, 0}), {{0, 0, 0}, -1.0F}), "negative radius");
  check(!raySphere(rayOf({0, 0, 0}, {0, 0, 0}), {{0, 0, 0}, 1.0F}), "zero direction");
  check(!raySphere(rayOf({kNaN, 0, 0}, {1, 0, 0}), {{0, 0, 0}, 1.0F}), "NaN origin");
  check(!raySphere(rayOf({-5, 0, 0}, {1, 0, 0}), {{0, kNaN, 0}, 1.0F}), "NaN centre");
}

// ---------------------------------------------------------------------------------------------
// rayTriangle
// ---------------------------------------------------------------------------------------------

// Counter-clockwise seen from +z; the front normal is +z.
const Triangle flat{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};

Ray downAt(float x, float y) { return rayOf({x, y, 2}, {0, 0, -1}); }

void testTriangleBasics() {
  const auto interior = rayTriangle(downAt(0.25F, 0.25F), flat, both_faces);
  check(interior && interior->t == 2.0F && interior->u == 0.25F && interior->v == 0.25F &&
            interior->front_face,
        "interior, from the front");
  const auto u_only = rayTriangle(downAt(0.75F, 0.125F), flat, both_faces);
  check(u_only && u_only->u == 0.75F && u_only->v == 0.125F, "u is the weight of v1");
  // From the back.
  const Ray up = rayOf({0.25F, 0.25F, -2}, {0, 0, 1});
  const auto behind = rayTriangle(up, flat, both_faces);
  check(behind && behind->t == 2.0F && !behind->front_face, "from the back, cull none");
  check(!rayTriangle(up, flat, back_culled), "from the back, back culled");
  check(rayTriangle(up, flat, front_culled).has_value(), "from the back, front culled: hit");
  check(rayTriangle(downAt(0.25F, 0.25F), flat, back_culled).has_value(),
        "from the front, back culled: hit");
  check(!rayTriangle(downAt(0.25F, 0.25F), flat, front_culled), "from the front, front culled");
  // The same triangle with the opposite winding is seen the other way round.
  const Triangle flipped{{0, 0, 0}, {0, 1, 0}, {1, 0, 0}};
  const auto flipped_hit = rayTriangle(downAt(0.25F, 0.25F), flipped, both_faces);
  check(flipped_hit && !flipped_hit->front_face, "clockwise from above is the back");
  // Edges and vertices are INCLUSIVE.
  check(rayTriangle(downAt(0.5F, 0.0F), flat, both_faces).has_value(), "edge v0-v1");
  check(rayTriangle(downAt(0.0F, 0.5F), flat, both_faces).has_value(), "edge v0-v2");
  check(rayTriangle(downAt(0.5F, 0.5F), flat, both_faces).has_value(), "edge v1-v2");
  check(rayTriangle(downAt(0.0F, 0.0F), flat, both_faces).has_value(), "vertex v0");
  check(rayTriangle(downAt(1.0F, 0.0F), flat, both_faces).has_value(), "vertex v1");
  check(rayTriangle(downAt(0.0F, 1.0F), flat, both_faces).has_value(), "vertex v2");
  const auto corner = rayTriangle(downAt(1.0F, 0.0F), flat, both_faces);
  check(corner && corner->u == 1.0F && corner->v == 0.0F, "barycentric coordinates of v1");
  // Just outside by a tiny amount.
  check(!rayTriangle(downAt(-1.0e-20F, 0.25F), flat, both_faces), "outside the edge v0-v2");
  check(!rayTriangle(downAt(0.25F, -1.0e-20F), flat, both_faces), "outside the edge v0-v1");
  check(!rayTriangle(downAt(0.5000001F, 0.5000001F), flat, both_faces), "outside the edge v1-v2");
  check(!rayTriangle(downAt(1.0000001F, 0.0F), flat, both_faces), "beyond the vertex v1");
  // Parallel.
  check(!rayTriangle(rayOf({-1, 0.25F, 0}, {1, 0, 0}), flat, both_faces), "parallel, in the plane");
  check(!rayTriangle(rayOf({-1, 0.25F, 1}, {1, 0, 0}), flat, both_faces), "parallel, above");
  // t range: inclusive on both ends, nothing behind the origin.
  check(!rayTriangle({{0.25F, 0.25F, 2}, {0, 0, -1}, 3.0F, kInf}, flat, both_faces),
        "t_min beyond");
  check(!rayTriangle({{0.25F, 0.25F, 2}, {0, 0, -1}, 0.0F, 1.0F}, flat, both_faces),
        "t_max before");
  check(rayTriangle({{0.25F, 0.25F, 2}, {0, 0, -1}, 2.0F, 2.0F}, flat, both_faces).has_value(),
        "t_min == t == t_max");
  check(!rayTriangle(rayOf({0.25F, 0.25F, -2}, {0, 0, -1}), flat, both_faces), "triangle behind");
  // The direction is not normalised: t in units of d.
  const auto stretched = rayTriangle(rayOf({0.25F, 0.25F, 2}, {0, 0, -4}), flat, both_faces);
  check(stretched && stretched->t == 0.5F, "t in units of d");
  // A degenerate triangle never hits.
  check(!rayTriangle(downAt(0.25F, 0.0F), {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}, both_faces),
        "a collinear triangle");
  // NaN is a miss.
  check(!rayTriangle(downAt(kNaN, 0.25F), flat, both_faces), "NaN origin");
  check(!rayTriangle(downAt(0.25F, 0.25F), {{kNaN, 0, 0}, {1, 0, 0}, {0, 1, 0}}, both_faces),
        "NaN vertex");
}

void testTriangleEpsilonAndScale() {
  // det = |d| * 1 for flat and d = (0, 0, -s): the threshold is on s.
  const Ray slow = rayOf({0.25F, 0.25F, 2}, {0, 0, -0.5F});
  check(!rayTriangle(slow, flat, {CullMode::none, 0.5}), "|det| == epsilon is parallel");
  check(rayTriangle(slow, flat, {CullMode::none, 0.4999}).has_value(), "|det| above epsilon");
  check(rayTriangle(slow, flat, {CullMode::none, 0.0}).has_value(), "epsilon 0");
  check(!rayTriangle(slow, flat, {CullMode::none, kNaN}), "NaN epsilon misses");
  // A large triangle (1e6) and a small one (1e-6), the same shape.
  const Triangle big{{0, 0, 0}, {1.0e6F, 0, 0}, {0, 1.0e6F, 0}};
  const auto big_hit = rayTriangle(rayOf({2.5e5F, 2.5e5F, 5e5F}, {0, 0, -1}), big, both_faces);
  check(big_hit && big_hit->t == 5.0e5F && big_hit->u == 0.25F && big_hit->v == 0.25F,
        "large coordinates");
  const float e = 0x1p-20F; // dyadic: det is exactly 2^-40
  const Triangle small{{0, 0, 0}, {e, 0, 0}, {0, e, 0}};
  const Ray small_ray = rayOf({e / 4, e / 4, e / 2}, {0, 0, -1});
  check(!rayTriangle(small_ray, small, {CullMode::none, 0x1p-40}), "det == epsilon is parallel");
  const auto small_hit = rayTriangle(small_ray, small, {CullMode::none, 1.0e-30});
  check(small_hit && near(small_hit->t, 0x1p-21, 1e-12) && near(small_hit->u, 0.25, 1e-6),
        "small coordinates with an epsilon that fits them");
}

// Independent reference: intersect the plane, then Ericson's barycentric coordinates.
struct RefHit {
  bool hit = false;
  double t = 0.0;
  double u = 0.0;
  double v = 0.0;
  bool front = false;
  double margin = 0.0; // the smallest barycentric slack, to skip borderline cases
};

using Vec3d = std::array<double, 3>;

Vec3d widen(const Vec3 &value) {
  return {static_cast<double>(value[0]), static_cast<double>(value[1]),
          static_cast<double>(value[2])};
}
Vec3d minus(const Vec3d &lhs, const Vec3d &rhs) {
  return {lhs[0] - rhs[0], lhs[1] - rhs[1], lhs[2] - rhs[2]};
}
double dotd(const Vec3d &lhs, const Vec3d &rhs) {
  return lhs[0] * rhs[0] + lhs[1] * rhs[1] + lhs[2] * rhs[2];
}
Vec3d crossd(const Vec3d &lhs, const Vec3d &rhs) {
  return {lhs[1] * rhs[2] - lhs[2] * rhs[1], lhs[2] * rhs[0] - lhs[0] * rhs[2],
          lhs[0] * rhs[1] - lhs[1] * rhs[0]};
}

RefHit referenceTriangle(const Ray &ray, const Triangle &triangle) {
  RefHit result;
  const Vec3d origin = widen(ray.origin);
  const Vec3d direction = widen(ray.direction);
  const Vec3d vertex0 = widen(triangle.v0);
  const Vec3d edge1 = minus(widen(triangle.v1), vertex0);
  const Vec3d edge2 = minus(widen(triangle.v2), vertex0);
  const Vec3d normal = crossd(edge1, edge2);
  const double denominator = dotd(normal, direction);
  if (denominator == 0.0) {
    return result;
  }
  const double t = dotd(normal, minus(vertex0, origin)) / denominator;
  const Vec3d point = {origin[0] + t * direction[0], origin[1] + t * direction[1],
                       origin[2] + t * direction[2]};
  const Vec3d offset = minus(point, vertex0);
  const double d00 = dotd(edge1, edge1);
  const double d01 = dotd(edge1, edge2);
  const double d11 = dotd(edge2, edge2);
  const double d20 = dotd(offset, edge1);
  const double d21 = dotd(offset, edge2);
  const double det = d00 * d11 - d01 * d01;
  result.u = (d11 * d20 - d01 * d21) / det;
  result.v = (d00 * d21 - d01 * d20) / det;
  result.t = t;
  result.front = denominator < 0.0;
  result.margin = std::min({result.u, result.v, 1.0 - result.u - result.v});
  result.hit = result.margin >= 0.0;
  return result;
}

void testTriangleAgainstReference() {
  Lcg rng;
  int hits = 0;
  int compared = 0;
  for (int round = 0; round < 20000; ++round) {
    const Triangle triangle{{rng.next(-2, 2), rng.next(-2, 2), rng.next(-2, 2)},
                            {rng.next(-2, 2), rng.next(-2, 2), rng.next(-2, 2)},
                            {rng.next(-2, 2), rng.next(-2, 2), rng.next(-2, 2)}};
    const Ray ray{{rng.next(-3, 3), rng.next(-3, 3), rng.next(-3, 3)},
                  {rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)},
                  0.0F,
                  kInf};
    const RefHit expected = referenceTriangle(ray, triangle);
    const auto actual = rayTriangle(ray, triangle, {CullMode::none, 1.0e-12});
    const bool in_range = expected.t >= 0.0;
    if (std::fabs(expected.margin) < 1.0e-6 || std::fabs(expected.t) < 1.0e-6) {
      continue; // borderline: the two formulations may round differently
    }
    ++compared;
    const bool expect_hit = expected.hit && in_range;
    if (!check(actual.has_value() == expect_hit, "the hit/miss decision agrees")) {
      break;
    }
    if (actual) {
      ++hits;
      check(near(actual->t, expected.t, 1e-5 * std::max(1.0, std::fabs(expected.t))) &&
                near(actual->u, expected.u, 1e-5) && near(actual->v, expected.v, 1e-5),
            "t, u and v agree with the reference");
      check(actual->front_face == expected.front, "the front-face flag is dot(d, n) < 0");
      // Culling follows the flag.
      check(rayTriangle(ray, triangle, back_culled).has_value() == actual->front_face,
            "back culling keeps exactly the front faces");
      check(rayTriangle(ray, triangle, front_culled).has_value() == !actual->front_face,
            "front culling keeps exactly the back faces");
    }
  }
  check(hits > 200 && compared > 15000, "the random test is not vacuous: hits " +
                                            std::to_string(hits) + " compared " +
                                            std::to_string(compared));
}

// ---------------------------------------------------------------------------------------------
// Meshes
// ---------------------------------------------------------------------------------------------

// The cube [-1, 1]^3: eight vertices and twelve outward, counter-clockwise triangles; the faces
// in the order -z, +z, -y, +y, -x, +x (two triangles each, sharing the diagonal).
const std::array<float, 24> cube_positions{-1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1,
                                           -1, -1, 1,  1, -1, 1,  1, 1, 1,  -1, 1, 1};
const std::array<std::uint32_t, 36> cube_indices{0, 3, 2, 0, 2, 1, 4, 5, 6, 4, 6, 7,
                                                 0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2,
                                                 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5};

std::vector<std::uint16_t> narrowIndices(std::span<const std::uint32_t> wide) {
  std::vector<std::uint16_t> narrow;
  for (const std::uint32_t index : wide) {
    narrow.push_back(static_cast<std::uint16_t>(index));
  }
  return narrow;
}

// The triangle list of the indexed cube, unrolled.
std::vector<float> unrolledCube(std::size_t stride) {
  std::vector<float> positions;
  for (const std::uint32_t index : cube_indices) {
    for (std::size_t component = 0; component < stride; ++component) {
      positions.push_back(
          component < 3 ? cube_positions[static_cast<std::size_t>(index) * 3 + component] : 99.0F);
    }
  }
  return positions;
}

constexpr MeshRayOptions plain{{CullMode::none, 1.0e-12}, true};

const MeshHit *hitOf(const terreate::Result<std::optional<MeshHit>> &result) {
  if (result.has_value() && result->has_value()) {
    return &**result;
  }
  return nullptr;
}

void testCubeMesh() {
  const std::span<const float> positions(cube_positions);
  const IndexSpan wide{std::span<const std::uint32_t>(cube_indices)};
  const auto nearest = rayMesh(rayOf({0.3F, 0.2F, -5}, {0, 0, 1}), positions, 3, wide, plain);
  const MeshHit *hit_ptr = hitOf(nearest);
  if (check(hit_ptr != nullptr, "a ray through the cube hits")) {
    const MeshHit &hit = *hit_ptr;
    check(hit.t == 4.0F && hit.front_face && (hit.triangle_index == 0 || hit.triangle_index == 1),
          "the nearest hit is on the -z face, from the front");
  }
  // Culling front faces leaves the back of the far face.
  const MeshRayOptions front_only{{CullMode::front, 1.0e-12}, true};
  const auto far_side = rayMesh(rayOf({0.3F, 0.2F, -5}, {0, 0, 1}), positions, 3, wide, front_only);
  const MeshHit *far_ptr = hitOf(far_side);
  if (check(far_ptr != nullptr, "front culling still finds the far face")) {
    check(far_ptr->t == 6.0F && !far_ptr->front_face &&
              (far_ptr->triangle_index == 2 || far_ptr->triangle_index == 3),
          "the far face, from the back");
  }
  // A miss is nullopt inside a success.
  const auto missed = rayMesh(rayOf({3, 3, -5}, {0, 0, 1}), positions, 3, wide, plain);
  check(missed && !missed->has_value(), "a miss is not an error");
  // From inside: the exit is a back face; culled by back culling.
  const auto inside = rayMesh(rayOf({0, 0, 0}, {0, 0, 1}), positions, 3, wide, plain);
  check(inside && inside->has_value() && !(**inside).front_face && (**inside).t == 1.0F,
        "from inside the hit is a back face");
  const MeshRayOptions back_only{{CullMode::back, 1.0e-12}, true};
  const auto culled = rayMesh(rayOf({0, 0, 0}, {0, 0, 1}), positions, 3, wide, back_only);
  check(culled && !culled->has_value(), "from inside, back faces culled: nothing");
  // t range.
  const auto short_ray =
      rayMesh({{0.3F, 0.2F, -5}, {0, 0, 1}, 0.0F, 3.0F}, positions, 3, wide, plain);
  check(short_ray && !short_ray->has_value(), "t_max before the cube");

  // Equal t on a shared edge: the smaller triangle index (triangles 0 and 1 share the diagonal
  // of the -z face; 2 and 3 that of the +z face).
  const auto tie = rayMesh(rayOf({0.5F, 0.5F, -5}, {0, 0, 1}), positions, 3, wide, plain);
  check(tie && tie->has_value() && (**tie).triangle_index == 0 && (**tie).t == 4.0F,
        "a tie goes to the smaller index");
  const auto tie_back = rayMesh(rayOf({0.5F, 0.5F, 5}, {0, 0, -1}), positions, 3, wide, plain);
  check(tie_back && tie_back->has_value() && (**tie_back).triangle_index == 2,
        "a tie from the other side: triangles 2 and 3");
  // Through a vertex: three faces share (1, 1, 1): the smallest index of those hit.
  const auto vertex = rayMesh(rayOf({2, 2, 2}, {-1, -1, -1}), positions, 3, wide, plain);
  check(vertex && vertex->has_value() && (**vertex).t == 1.0F, "through a corner");

  // rayMeshAll: sorted by (t, index) with the capacity rule.
  std::array<MeshHit, 12> all{};
  const auto count = rayMeshAll(rayOf({0.5F, 0.5F, -5}, {0, 0, 1}), positions, 3, wide, plain, all);
  if (check(count.has_value() && *count == 4, "four hits through the two diagonals")) {
    check(all[0].triangle_index == 0 && all[1].triangle_index == 1 && all[2].triangle_index == 2 &&
              all[3].triangle_index == 3 && all[0].t == 4.0F && all[2].t == 6.0F,
          "sorted by (t, index)");
  }
  std::array<MeshHit, 11> small{};
  small[0].triangle_index = 777;
  check(hasError(rayMeshAll(rayOf({0, 0, -5}, {0, 0, 1}), positions, 3, wide, plain, small),
                 GeometryError::output_too_small),
        "capacity below the triangle count");
  check(small[0].triangle_index == 777, "nothing is written on output_too_small");
  std::array<MeshHit, 12> none{};
  const auto no_hits = rayMeshAll(rayOf({3, 3, -5}, {0, 0, 1}), positions, 3, wide, plain, none);
  check(no_hits && *no_hits == 0, "no hits");
}

void testIndexVariants() {
  const std::vector<std::uint16_t> narrow = narrowIndices(cube_indices);
  const std::vector<float> flat_positions = unrolledCube(3);
  // An interleaved layout: position, then two floats of something else.
  std::vector<float> interleaved;
  for (std::size_t vertex = 0; vertex < 8; ++vertex) {
    for (std::size_t component = 0; component < 5; ++component) {
      interleaved.push_back(component < 3 ? cube_positions[vertex * 3 + component] : kNaN);
    }
  }
  Lcg rng;
  int compared = 0;
  for (int round = 0; round < 500; ++round) {
    const Ray ray{{rng.next(-3, 3), rng.next(-3, 3), rng.next(-3, 3)},
                  {rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)},
                  0.0F,
                  kInf};
    const auto wide = rayMesh(ray, cube_positions, 3,
                              IndexSpan{std::span<const std::uint32_t>(cube_indices)}, plain);
    const auto small =
        rayMesh(ray, cube_positions, 3, IndexSpan{std::span<const std::uint16_t>(narrow)}, plain);
    const auto unrolled = rayMesh(ray, flat_positions, 3, plain);
    const auto strided = rayMesh(ray, interleaved, 5,
                                 IndexSpan{std::span<const std::uint32_t>(cube_indices)}, plain);
    if (!check(wide && small && unrolled && strided, "every variant succeeds")) {
      return;
    }
    const auto same = [&wide](const terreate::Result<std::optional<MeshHit>> &other) {
      if (wide->has_value() != (*other).has_value()) {
        return false;
      }
      return !wide->has_value() ||
             ((**wide).triangle_index == (**other).triangle_index && (**wide).t == (**other).t &&
              (**wide).u == (**other).u && (**wide).v == (**other).v &&
              (**wide).front_face == (**other).front_face);
    };
    check(same(small), "u16 equals u32");
    check(same(unrolled), "non-indexed equals indexed");
    check(same(strided), "an interleaved stride equals the packed one");
    compared += wide->has_value() ? 1 : 0;
  }
  check(compared > 20, "some of the rays hit: " + std::to_string(compared));
}

void testMeshErrors() {
  const std::span<const float> positions(cube_positions);
  const IndexSpan wide{std::span<const std::uint32_t>(cube_indices)};
  const Ray ray = rayOf({0, 0, -5}, {0, 0, 1});
  check(hasError(rayMesh(ray, positions, 2, wide, plain), GeometryError::invalid_option),
        "stride below 3");
  check(hasError(rayMesh(ray, positions.first(23), 3, wide, plain), GeometryError::invalid_option),
        "positions not a multiple of the stride");
  const IndexSpan four{std::span<const std::uint32_t>(cube_indices).first(4)};
  check(hasError(rayMesh(ray, positions, 3, four, plain), GeometryError::invalid_option),
        "index count not a multiple of 3");
  check(hasError(rayMesh(ray, positions.first(12), 3, plain), GeometryError::invalid_option),
        "non-indexed vertex count 4 is not a multiple of 3");
  std::array<std::uint32_t, 36> bad = cube_indices;
  bad[35] = 8;
  const IndexSpan bad_span{std::span<const std::uint32_t>(bad)};
  check(hasError(rayMesh(ray, positions, 3, bad_span, plain), GeometryError::index_out_of_range),
        "an index equal to the vertex count");
  const MeshRayOptions unchecked{{CullMode::none, 1.0e-12}, false};
  check(
      hasError(rayMesh(ray, positions, 3, bad_span, unchecked), GeometryError::index_out_of_range),
      "the index range is checked also with validate_input false");
  const std::array<std::uint16_t, 3> bad16{0, 1, 65535};
  check(
      hasError(rayMesh(ray, positions, 3, IndexSpan{std::span<const std::uint16_t>(bad16)}, plain),
               GeometryError::index_out_of_range),
      "a u16 index above the vertex count");
  // Non-finite positions.
  std::array<float, 24> nan_positions = cube_positions;
  nan_positions[0] = kNaN;
  check(hasError(rayMesh(ray, nan_positions, 3, wide, plain), GeometryError::non_finite_input),
        "NaN position, validate_input true");
  const auto tolerated = rayMesh(ray, nan_positions, 3, wide, unchecked);
  check(tolerated.has_value(), "NaN position, validate_input false: no error, no crash");
  std::array<float, 24> unused_nan = cube_positions;
  unused_nan[0] = kNaN;
  const std::array<std::uint32_t, 3> one_triangle{1, 2, 6};
  check(rayMesh(ray, unused_nan, 3, IndexSpan{std::span<const std::uint32_t>(one_triangle)}, plain)
            .has_value(),
        "an unreferenced NaN position is not checked");
  // Options and ray.
  check(hasError(rayMesh(ray, positions, 3, wide, MeshRayOptions{}), GeometryError::invalid_option),
        "zero-initialised options");
  check(hasError(rayMesh(ray, positions, 3, wide, {{CullMode::none, -1.0}, true}),
                 GeometryError::invalid_option),
        "negative epsilon");
  check(hasError(
            rayMesh(ray, positions, 3, wide, {{CullMode::none, static_cast<double>(kNaN)}, true}),
            GeometryError::invalid_option),
        "NaN epsilon");
  check(hasError(rayMesh(rayOf({0, 0, 0}, {0, 0, 0}), positions, 3, wide, plain),
                 GeometryError::degenerate_ray),
        "a zero direction is an error, not a miss");
  check(hasError(rayMesh(rayOf({kNaN, 0, 0}, {0, 0, 1}), positions, 3, wide, plain),
                 GeometryError::non_finite_input),
        "a NaN ray");
  std::array<MeshHit, 12> out{};
  check(hasError(rayMeshAll(ray, positions, 2, wide, plain, out), GeometryError::invalid_option),
        "rayMeshAll validates like rayMesh");
  // More validation: an out-of-range cull mode, rayMeshAll on the other overloads, a t beyond
  // float.
  const auto bogus_cull = std::bit_cast<CullMode>(std::uint8_t{9});
  check(hasError(rayMesh(ray, positions, 3, wide, MeshRayOptions{{bogus_cull, 1.0e-12}, true}),
                 GeometryError::invalid_option),
        "cull mode outside the enumeration");
  const std::vector<float> unrolled = unrolledCube(3);
  std::array<MeshHit, 12> all_out{};
  const auto flat_all = rayMeshAll(rayOf({0.5F, 0.5F, -5}, {0, 0, 1}), unrolled, 3, plain, all_out);
  check(flat_all && *flat_all == 4 && all_out[0].triangle_index == 0, "rayMeshAll non-indexed");
  const std::vector<std::uint16_t> narrow = narrowIndices(cube_indices);
  const auto narrow_all =
      rayMeshAll(rayOf({0.5F, 0.5F, -5}, {0, 0, 1}), positions, 3,
                 IndexSpan{std::span<const std::uint16_t>(narrow)}, plain, all_out);
  check(narrow_all && *narrow_all == 4 && all_out[3].triangle_index == 3, "rayMeshAll u16");
  check(hasError(rayMeshAll(ray, positions, 3, bad_span, unchecked, all_out),
                 GeometryError::index_out_of_range),
        "rayMeshAll index range");
  check(hasError(rayMeshAll(ray, nan_positions, 3, wide, plain, all_out),
                 GeometryError::non_finite_input),
        "rayMeshAll non-finite position");
  check(hasError(rayMeshAll(ray, positions, 3, four, plain, std::span<MeshHit>{}),
                 GeometryError::invalid_option),
        "the multiple-of-3 error wins over the capacity error");
  const Triangle wide_triangle{{-1.0e30F, -1.0e30F, 0}, {1.0e30F, -1.0e30F, 0}, {0, 1.0e30F, 0}};
  const auto huge_t =
      rayTriangle(rayOf({0, 0, 3.0e38F}, {0, 0, -1.0e-30F}), wide_triangle, {CullMode::none, 0.0});
  check(!huge_t.has_value(), "a t beyond the float range is a miss");
  // An empty mesh has no hit.
  const auto empty = rayMesh(ray, std::span<const float>{}, 3, plain);
  check(empty && !empty->has_value(), "an empty mesh");
}

// An octahedron subdivided once: 32 triangles, vertices normalised onto the unit sphere
// (outward, counter-clockwise).
struct Sphere32 {
  std::vector<float> positions;
  std::vector<std::uint32_t> indices;
};

Sphere32 buildSphere32() {
  Sphere32 mesh;
  const std::array<Vec3, 6> base{Vec3{1, 0, 0},  Vec3{-1, 0, 0}, Vec3{0, 1, 0},
                                 Vec3{0, -1, 0}, Vec3{0, 0, 1},  Vec3{0, 0, -1}};
  // Counter-clockwise from outside.
  const std::array<std::array<std::uint32_t, 3>, 8> faces{
      {{0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4}, {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}}};
  std::vector<Vec3> vertices(base.begin(), base.end());
  const auto midpoint = [&vertices](std::uint32_t first, std::uint32_t second) {
    const Vec3 a = vertices[first];
    const Vec3 b = vertices[second];
    const Vec3d sum{static_cast<double>(a[0]) + static_cast<double>(b[0]),
                    static_cast<double>(a[1]) + static_cast<double>(b[1]),
                    static_cast<double>(a[2]) + static_cast<double>(b[2])};
    const double norm = std::sqrt(dotd(sum, sum));
    vertices.push_back({static_cast<float>(sum[0] / norm), static_cast<float>(sum[1] / norm),
                        static_cast<float>(sum[2] / norm)});
    return static_cast<std::uint32_t>(vertices.size() - 1);
  };
  for (const auto &face : faces) {
    const std::uint32_t m01 = midpoint(face[0], face[1]);
    const std::uint32_t m12 = midpoint(face[1], face[2]);
    const std::uint32_t m20 = midpoint(face[2], face[0]);
    for (const auto &triangle : {std::array<std::uint32_t, 3>{face[0], m01, m20},
                                 std::array<std::uint32_t, 3>{m01, face[1], m12},
                                 std::array<std::uint32_t, 3>{m20, m12, face[2]},
                                 std::array<std::uint32_t, 3>{m01, m12, m20}}) {
      mesh.indices.insert(mesh.indices.end(), triangle.begin(), triangle.end());
    }
  }
  for (const Vec3 &vertex : vertices) {
    mesh.positions.insert(mesh.positions.end(), vertex.begin(), vertex.end());
  }
  return mesh;
}

void testSphereMesh() {
  const Sphere32 mesh = buildSphere32();
  check(mesh.indices.size() == 96, "32 triangles");
  const IndexSpan indices{std::span<const std::uint32_t>(mesh.indices)};
  // Through the centre from outside, along each axis: the sphere is entered at about 1 - e.
  const auto axis = rayMesh(rayOf({0, 0, 5}, {0, 0, -1}), mesh.positions, 3, indices, plain);
  check(axis && axis->has_value() && near((**axis).t, 4.0, 1e-6) && (**axis).front_face,
        "along an axis the surface is at the vertex");
  Lcg rng;
  int hits = 0;
  for (int round = 0; round < 2000; ++round) {
    const Vec3 origin{rng.next(-3, 3), rng.next(-3, 3), rng.next(-3, 3)};
    const Vec3 direction{rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)};
    const Ray ray = rayOf(origin, direction);
    const auto hit = rayMesh(ray, mesh.positions, 3, indices, plain);
    // Reference: the best of the independent triangle formulation over all 32 triangles.
    double best = std::numeric_limits<double>::infinity();
    bool borderline = false;
    for (std::size_t triangle = 0; triangle < 32; ++triangle) {
      const auto vertexAt = [&mesh, &triangle](std::size_t corner) {
        const std::size_t base = static_cast<std::size_t>(mesh.indices[triangle * 3 + corner]) * 3;
        return Vec3{mesh.positions[base], mesh.positions[base + 1], mesh.positions[base + 2]};
      };
      const RefHit reference = referenceTriangle(ray, {vertexAt(0), vertexAt(1), vertexAt(2)});
      borderline = borderline || (std::fabs(reference.margin) < 1e-6 && reference.t > 0);
      if (reference.hit && reference.t >= 0.0) {
        best = std::min(best, reference.t);
      }
    }
    if (borderline) {
      continue;
    }
    if (!check(hit.has_value(), "the mesh query succeeds")) {
      return;
    }
    check(hit->has_value() == std::isfinite(best), "hit/miss agrees with the reference");
    if (hit->has_value() && std::isfinite(best)) {
      ++hits;
      check(near((**hit).t, best, 1e-5 * std::max(1.0, best)), "the nearest t agrees");
    }
  }
  check(hits > 50, "enough rays hit the sphere mesh: " + std::to_string(hits));
}

// ---------------------------------------------------------------------------------------------
// transformRay
// ---------------------------------------------------------------------------------------------

// world_from_local = translate(1, -2, 3) * rotateZ(90 degrees) * scale(2, 0.5, 3), exact entries.
Mat4 worldFromLocal() {
  Mat4 matrix{};
  // Columns: image of local x (scaled 2, rotated to +y), of local y (0.5, rotated to -x), of z.
  matrix[1] = 2.0F;
  matrix[4] = -0.5F;
  matrix[10] = 3.0F;
  matrix[12] = 1.0F;
  matrix[13] = -2.0F;
  matrix[14] = 3.0F;
  matrix[15] = 1.0F;
  return matrix;
}

void testTransformRay() {
  const Ray ray{{1, 2, 3}, {0.5F, -1, 2}, 0.5F, 9.0F};
  const auto same = transformRay(identity(), ray);
  check(same && same->origin == ray.origin && same->direction == ray.direction &&
            same->t_min == 0.5F && same->t_max == 9.0F,
        "the identity changes nothing");
  Mat4 shift = identity();
  shift[12] = 10;
  shift[13] = 20;
  shift[14] = 30;
  const auto moved = transformRay(shift, ray);
  check(moved && moved->origin == Vec3{11, 22, 33} && moved->direction == ray.direction,
        "translation moves the origin only");
  // The direction is not renormalised under a scale, t_min and t_max are copied.
  const auto scaled = transformRay(worldFromLocal(), rayOf({0, 0, 0}, {1, 0, 0}));
  check(scaled && scaled->direction == Vec3{0, 2, 0} && scaled->origin == Vec3{1, -2, 3} &&
            scaled->t_max == kInf,
        "the direction is scaled, not renormalised");
  // Errors.
  Mat4 projective = identity();
  projective[15] = 2.0F;
  check(hasError(transformRay(projective, ray), GeometryError::invalid_matrix), "not affine");
  Mat4 nan_matrix = identity();
  nan_matrix[0] = kNaN;
  check(hasError(transformRay(nan_matrix, ray), GeometryError::non_finite_input), "NaN matrix");
  Mat4 flatten = identity();
  flatten[0] = 0;
  check(hasError(transformRay(flatten, rayOf({0, 0, 0}, {1, 0, 0})), GeometryError::degenerate_ray),
        "a direction collapsed to zero");
  check(hasError(transformRay(identity(), rayOf({kNaN, 0, 0}, {1, 0, 0})),
                 GeometryError::non_finite_input),
        "a NaN ray");

  // The recipe: a local mesh placed in the world, a world ray; the local query's t is the world
  // t. The reference intersects the world-space copy of the triangles with the world ray.
  const Mat4 placement = worldFromLocal();
  const auto inverse = invertAffine(placement);
  if (!check(inverse.has_value(), "the placement inverts")) {
    return;
  }
  std::vector<float> world_positions;
  for (std::size_t vertex = 0; vertex < 8; ++vertex) {
    const Vec3 world =
        transformPoint(placement, {cube_positions[vertex * 3], cube_positions[vertex * 3 + 1],
                                   cube_positions[vertex * 3 + 2]});
    world_positions.insert(world_positions.end(), world.begin(), world.end());
  }
  const IndexSpan indices{std::span<const std::uint32_t>(cube_indices)};
  Lcg rng;
  int hits = 0;
  for (int round = 0; round < 3000; ++round) {
    const Ray world_ray = rayOf({rng.next(-12, 12), rng.next(-12, 12), rng.next(-12, 12)},
                                {rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)});
    const auto local_ray = transformRay(*inverse, world_ray);
    if (!check(local_ray.has_value(), "the world ray transforms to local space")) {
      return;
    }
    const auto local_hit = rayMesh(*local_ray, cube_positions, 3, indices, plain);
    const auto world_hit = rayMesh(world_ray, world_positions, 3, indices, plain);
    if (!check(local_hit && world_hit, "both queries succeed")) {
      return;
    }
    // Skip rays that pass within rounding of an edge of the (float-rounded) world cube.
    if (local_hit->has_value() != world_hit->has_value()) {
      continue;
    }
    if (local_hit->has_value()) {
      ++hits;
      check(near((**local_hit).t, (**world_hit).t,
                 2.0e-4 * std::max(1.0, std::fabs(static_cast<double>((**world_hit).t)))),
            "the local hit parameter is the world hit parameter");
    }
  }
  check(hits > 20, "enough transformed rays hit: " + std::to_string(hits));
}

// ---------------------------------------------------------------------------------------------
// Cross-check: the slab against the twelve triangles of the box
// ---------------------------------------------------------------------------------------------

void testSlabAgainstTriangles() {
  Lcg rng;
  const std::span<const float> positions(cube_positions);
  const IndexSpan indices{std::span<const std::uint32_t>(cube_indices)};
  std::array<MeshHit, 12> all{};
  int mismatches = 0;
  int hits = 0;
  for (int round = 0; round < 100000; ++round) {
    Vec3 direction{rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)};
    for (float &component : direction) {
      if (std::fabs(component) < 0.1F) {
        component = 0.1F * (component < 0 ? -1.0F : 1.0F);
      }
      if (rng.nextIndex(10) == 0) {
        component = 0.0F; // an axis-parallel ray from time to time
      }
    }
    if (direction == Vec3{0, 0, 0}) {
      direction = {1, 0, 0};
    }
    const Vec3 origin{rng.next(-4, 4), rng.next(-4, 4), rng.next(-4, 4)};
    const Ray ray{origin, direction, 0.0F, 1000.0F};
    const auto slab = rayAabb(ray, cube);
    const auto count = rayMeshAll(ray, positions, 3, indices, plain, all);
    if (!check(count.has_value(), "rayMeshAll succeeds")) {
      return;
    }
    const bool inside = contains(cube, origin);
    bool agrees = true;
    if (*count == 0) {
      agrees = !slab.has_value();
    } else {
      const float expected_near = inside ? 0.0F : all[0].t;
      const float expected_far = all[*count - 1].t;
      agrees = slab.has_value() && near(slab->t_near, expected_near, 1.0e-4) &&
               near(slab->t_far, expected_far, 1.0e-4);
      hits += agrees ? 1 : 0;
    }
    mismatches += agrees ? 0 : 1;
  }
  check(mismatches == 0, "the slab agrees with the twelve triangles (" +
                             std::to_string(mismatches) + " mismatches)");
  check(hits > 5000, "enough rays hit the box");
}

// ---------------------------------------------------------------------------------------------
// Performance and determinism
// ---------------------------------------------------------------------------------------------

void testPerformance() {
  // A 100 x 50 grid of quads in z = 0 with a gentle relief: 10000 triangles.
  constexpr std::size_t columns = 100;
  constexpr std::size_t rows = 50;
  std::vector<float> positions;
  std::vector<std::uint32_t> indices;
  for (std::size_t row = 0; row <= rows; ++row) {
    for (std::size_t column = 0; column <= columns; ++column) {
      positions.push_back(static_cast<float>(column) * 0.1F);
      positions.push_back(static_cast<float>(row) * 0.1F);
      positions.push_back(0.05F * static_cast<float>((column * 7 + row * 3) % 5));
    }
  }
  const auto stride = static_cast<std::uint32_t>(columns + 1);
  for (std::uint32_t row = 0; row < rows; ++row) {
    for (std::uint32_t column = 0; column < columns; ++column) {
      const std::uint32_t first = row * stride + column;
      for (const std::uint32_t index :
           {first, first + 1, first + stride, first + 1, first + stride + 1, first + stride}) {
        indices.push_back(index);
      }
    }
  }
  check(indices.size() == 30000, "10000 triangles");
  const IndexSpan span{std::span<const std::uint32_t>(indices)};
  const MeshRayOptions options{{CullMode::none, 1.0e-12}, true};
  Lcg rng;
  int hits = 0;
  const auto start = std::chrono::steady_clock::now();
  for (int round = 0; round < 100; ++round) {
    const Ray ray = rayOf({rng.next(0, 10), rng.next(0, 5), 3},
                          {rng.next(-0.1F, 0.1F), rng.next(-0.1F, 0.1F), -1});
    const auto hit = rayMesh(ray, positions, 3, span, options);
    hits += (hit && hit->has_value()) ? 1 : 0;
  }
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("%s: info: 100 rays x 10000 triangles (validated) took %.1f ms, %d hits\n", test_name,
              seconds * 1000.0, hits);
  check(hits > 50, "the rays hit the grid");
  check(seconds < 30.0, "the brute-force queries finish within a loose bound");
}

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

void hashInterval(std::uint64_t &hash, const std::optional<RayInterval> &interval) {
  hashBits(hash, interval.has_value() ? 1U : 0U);
  if (interval) {
    hashFloat(hash, interval->t_near);
    hashFloat(hash, interval->t_far);
  }
}

void hashMeshHit(std::uint64_t &hash, const terreate::Result<std::optional<MeshHit>> &result) {
  hashBits(hash, result && result->has_value() ? 1U : 0U);
  if (result && result->has_value()) {
    const MeshHit &hit = **result;
    hashBits(hash, hit.triangle_index);
    hashFloat(hash, hit.t);
    hashFloat(hash, hit.u);
    hashFloat(hash, hit.v);
    hashBits(hash, hit.front_face ? 1U : 0U);
  }
}

std::uint64_t goldenHash() {
  std::uint64_t hash = fnv_offset;
  Lcg rng;
  const Sphere32 sphere_mesh = buildSphere32();
  const std::array<Aabb, 3> boxes{cube, Aabb{{0.5F, -2, -0.25F}, {3, 0.25F, 1.5F}},
                                  Aabb{{-3, -3, -3}, {-2.5F, 3, 3}}};
  const Sphere ball{{0.25F, 0.5F, -0.75F}, 1.25F};
  const IndexSpan cube_span{std::span<const std::uint32_t>(cube_indices)};
  const IndexSpan sphere_span{std::span<const std::uint32_t>(sphere_mesh.indices)};
  for (int round = 0; round < 5000; ++round) {
    const Ray ray{{rng.next(-4, 4), rng.next(-4, 4), rng.next(-4, 4)},
                  {rng.next(-1, 1), rng.next(-1, 1), rng.next(-1, 1)},
                  rng.next(0, 1),
                  round % 3 == 0 ? kInf : rng.next(2, 12)};
    for (const Aabb &box : boxes) {
      hashInterval(hash, rayAabb(ray, box));
    }
    hashInterval(hash, raySphere(ray, ball));
    for (const TriangleOptions &options : {both_faces, back_culled, front_culled}) {
      const auto triangle = rayTriangle(ray, {{-1, -1, 0.5F}, {2, -1, 0}, {0, 2, -0.5F}}, options);
      hashBits(hash, triangle ? 1U : 0U);
      if (triangle) {
        hashFloat(hash, triangle->t);
        hashFloat(hash, triangle->u);
        hashFloat(hash, triangle->v);
        hashBits(hash, triangle->front_face ? 1U : 0U);
      }
    }
    const MeshRayOptions culled{{CullMode::back, 1.0e-12}, true};
    hashMeshHit(hash, rayMesh(ray, cube_positions, 3, cube_span, plain));
    hashMeshHit(hash, rayMesh(ray, cube_positions, 3, cube_span, culled));
    hashMeshHit(hash, rayMesh(ray, sphere_mesh.positions, 3, sphere_span, plain));
    const auto local = transformRay(worldFromLocal(), ray);
    if (local) {
      for (const float value : local->origin) {
        hashFloat(hash, value);
      }
      for (const float value : local->direction) {
        hashFloat(hash, value);
      }
    }
  }
  return hash;
}

constexpr std::uint64_t golden_hash = 0x4160c6292e6efdefULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  const std::uint64_t second = goldenHash();
  check(first == second, "the golden scene is repeatable");
  std::printf("%s: info: golden=0x%016llx\n", test_name, static_cast<unsigned long long>(first));
  check(first == golden_hash, "the golden hash of the fixed scene");
}

} // namespace

int main() {
  testRayValue();
  testAabbFaces();
  testAabbBoundaries();
  testAabbParallelAndClipping();
  testSphere();
  testTriangleBasics();
  testTriangleEpsilonAndScale();
  testTriangleAgainstReference();
  testCubeMesh();
  testIndexVariants();
  testMeshErrors();
  testSphereMesh();
  testTransformRay();
  testSlabAgainstTriangles();
  testPerformance();
  testDeterminism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: ray=PASS\n", test_name);
  return 0;
}
