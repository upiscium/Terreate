// #327: batch culling of boxes and spheres (cull.hpp) and the determinism of the whole frustum
// pipeline. CPU-only: this test links Terreate::Geometry alone. The expected results are the
// per-element `classify` results (checked on their own in geometry.frustum) and hand-built boxes;
// the golden hash pins the exact bits of the planes and of every result for a fixed scene.
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/cull.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "geometry_test_projections.hpp"

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry public headers must not pull in Vulkan or GLFW"
#endif

namespace {
using namespace terreate::geometry;

const char *test_name = "geometry.cull";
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
constexpr std::uint32_t untouched = 0xDEADBEEFU;

class Lcg {
public:
  float next(float low, float high) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto top = static_cast<std::uint32_t>(state_ >> 40);
    return static_cast<float>(top) / 16777216.0F * (high - low) + low;
  }

private:
  std::uint64_t state_ = 0x1234ABCD5678EF01ULL;
};

// The frustum x in [-2, 2], y in [-1, 1], z in [-5, -1] (exact orthographic matrix).
Frustum boxFrustum() {
  const geometry_test::ProjectionSpec spec{
      DepthRange::zero_to_one, false, false, 2.0F, 1.0F, 1.0F, 5.0F};
  const auto frustum = extractFrustum(
      geometry_test::orthographic(spec),
      {.depth = DepthRange::zero_to_one, .reversed_z = false, .normalize_planes = true});
  if (!check(frustum.has_value(), "the box frustum extracts")) {
    return {};
  }
  return *frustum;
}

Aabb unitBoxAt(float x, float y, float z) {
  return {{x - 0.5F, y - 0.5F, z - 0.5F}, {x + 0.5F, y + 0.5F, z + 0.5F}};
}

// ---------------------------------------------------------------------------------------------

void testAabbCulling() {
  const Frustum frustum = boxFrustum();
  // 0 inside, 1 outside (left), 2 touching the right plane (visible), 3 outside (behind), 4 inside.
  const std::vector<Aabb> boxes{unitBoxAt(0, 0, -3), unitBoxAt(-4, 0, -3), unitBoxAt(2.5F, 0, -3),
                                unitBoxAt(0, 0, 2), unitBoxAt(1, 0, -4)};
  std::vector<std::uint32_t> out(boxes.size(), untouched);
  auto count = cullAabbs(frustum, boxes, out);
  if (check(count.has_value(), "cullAabbs succeeds")) {
    check(*count == 3, "three boxes are visible");
    check(out[0] == 0 && out[1] == 2 && out[2] == 4, "indices ascending, in input order");
    check(out[3] == untouched && out[4] == untouched, "nothing is written past the count");
  }
  // Empty input: zero visible, an empty output is enough.
  auto empty = cullAabbs(frustum, std::span<const Aabb>{}, std::span<std::uint32_t>{});
  check(empty && *empty == 0, "empty input");
  // Capacity: required up front for the whole span, whatever the visible count.
  std::vector<std::uint32_t> small(boxes.size() - 1, untouched);
  const auto refused = cullAabbs(frustum, boxes, small);
  check(hasError(refused, GeometryError::output_too_small),
        "capacity below the box count is output_too_small");
  check(small[0] == untouched, "nothing written on output_too_small");
  std::vector<std::uint32_t> exact(boxes.size(), untouched);
  check(cullAabbs(frustum, boxes, exact).has_value(), "capacity equal to the box count is enough");
  std::vector<std::uint32_t> large(boxes.size() + 7, untouched);
  count = cullAabbs(frustum, boxes, large);
  check(count && *count == 3 && large[3] == untouched, "a larger buffer is fine");
  // All visible and none visible.
  const std::vector<Aabb> all(10, unitBoxAt(0, 0, -3));
  std::vector<std::uint32_t> all_out(10, untouched);
  count = cullAabbs(frustum, all, all_out);
  check(count && *count == 10 && all_out[9] == 9, "all visible");
  const std::vector<Aabb> none(10, unitBoxAt(50, 0, -3));
  count = cullAabbs(frustum, none, all_out);
  check(count && *count == 0, "none visible");
  // NaN boxes are visible by design.
  const std::vector<Aabb> nan_boxes{unitBoxAt(50, 0, -3),
                                    {{kNaN, 0, -3}, {kNaN, 1, -3}},
                                    unitBoxAt(50, 0, -3),
                                    {{0, 0, -3}, {kNaN, 1, -3}}};
  std::vector<std::uint32_t> nan_out(4, untouched);
  count = cullAabbs(frustum, nan_boxes, nan_out);
  check(count && *count == 2 && nan_out[0] == 1 && nan_out[1] == 3, "NaN boxes are visible");
}

void testSubranges() {
  Lcg rng;
  const Frustum frustum = boxFrustum();
  std::vector<Aabb> boxes;
  for (int index = 0; index < 1000; ++index) {
    const Vec3 center{rng.next(-6.0F, 6.0F), rng.next(-3.0F, 3.0F), rng.next(-9.0F, 3.0F)};
    const Vec3 half{rng.next(0.0F, 1.0F), rng.next(0.0F, 1.0F), rng.next(0.0F, 1.0F)};
    boxes.push_back({sub(center, half), add(center, half)});
  }
  std::vector<std::uint32_t> full(boxes.size(), untouched);
  const auto full_count = cullAabbs(frustum, boxes, full);
  if (!check(full_count.has_value(), "full cull")) {
    return;
  }
  std::printf("%s: info: %zu of 1000 boxes visible\n", test_name, *full_count);
  check(*full_count > 20 && *full_count < 900, "the scene has visible and culled boxes");
  // The results of consecutive ranges concatenate to the full result (indices stay absolute).
  std::vector<std::uint32_t> joined;
  const std::array<std::size_t, 5> cuts{0, 1, 333, 334, 1000};
  for (std::size_t part = 0; part + 1 < cuts.size(); ++part) {
    std::vector<std::uint32_t> piece(cuts[part + 1] - cuts[part], untouched);
    const auto piece_count =
        cullAabbs(frustum, boxes, cuts[part], cuts[part + 1] - cuts[part], piece);
    if (!check(piece_count.has_value(), "a range cull succeeds")) {
      return;
    }
    joined.insert(joined.end(), piece.begin(),
                  piece.begin() + static_cast<std::ptrdiff_t>(*piece_count));
  }
  check(joined.size() == *full_count, "ranges concatenate to the full count");
  check(std::equal(joined.begin(), joined.end(), full.begin()),
        "ranges concatenate to the full indices");
  // Range errors.
  std::vector<std::uint32_t> out(boxes.size(), untouched);
  check(hasError(cullAabbs(frustum, boxes, 1001, 0, out), GeometryError::index_out_of_range),
        "first beyond the span");
  check(hasError(cullAabbs(frustum, boxes, 990, 11, out), GeometryError::index_out_of_range),
        "range beyond the span");
  check(hasError(cullAabbs(frustum, boxes, 1, std::numeric_limits<std::size_t>::max(), out),
                 GeometryError::index_out_of_range),
        "an overflowing count is refused, not wrapped");
  const auto zero_range = cullAabbs(frustum, boxes, 1000, 0, std::span<std::uint32_t>{});
  check(zero_range && *zero_range == 0, "an empty range at the end is valid");
  std::vector<std::uint32_t> short_out(9, untouched);
  check(hasError(cullAabbs(frustum, boxes, 10, 10, short_out), GeometryError::output_too_small),
        "the capacity is checked against the range count");
  check(cullAabbs(frustum, boxes, 10, 9, short_out).has_value(),
        "a range of the capacity succeeds");
}

void testClassifyBatches() {
  Lcg rng;
  const Frustum frustum = boxFrustum();
  std::vector<Aabb> boxes;
  std::vector<Sphere> spheres;
  for (int index = 0; index < 500; ++index) {
    const Vec3 center{rng.next(-6.0F, 6.0F), rng.next(-3.0F, 3.0F), rng.next(-9.0F, 3.0F)};
    const Vec3 half{rng.next(0.0F, 1.0F), rng.next(0.0F, 1.0F), rng.next(0.0F, 1.0F)};
    boxes.push_back({sub(center, half), add(center, half)});
    spheres.push_back({center, half[0]});
  }
  std::vector<Intersection> results(boxes.size(), Intersection::inside);
  check(classifyAabbs(frustum, boxes, results).has_value(), "classifyAabbs succeeds");
  bool consistent = true;
  for (std::size_t index = 0; index < boxes.size(); ++index) {
    consistent = consistent && results[index] == classify(frustum, boxes[index]);
  }
  check(consistent, "the tri-state output equals classify per box");
  std::vector<Intersection> part(100, Intersection::inside);
  check(classifyAabbs(frustum, boxes, 200, 100, part).has_value(), "classifyAabbs with a range");
  bool range_consistent = true;
  for (std::size_t offset = 0; offset < part.size(); ++offset) {
    range_consistent = range_consistent && part[offset] == results[200 + offset];
  }
  check(range_consistent, "a range of tri-states equals the same slice of the full result");
  std::vector<Intersection> tiny(10, Intersection::inside);
  check(hasError(classifyAabbs(frustum, boxes, tiny), GeometryError::output_too_small),
        "classifyAabbs capacity");
  check(hasError(classifyAabbs(frustum, boxes, 450, 51, part), GeometryError::index_out_of_range),
        "classifyAabbs range");
  // The visible list is exactly the non-outside entries.
  std::vector<std::uint32_t> visible(boxes.size(), untouched);
  const auto count = cullAabbs(frustum, boxes, visible);
  std::size_t expected = 0;
  bool listed = count.has_value();
  for (std::size_t index = 0; index < boxes.size() && listed; ++index) {
    if (results[index] != Intersection::outside) {
      listed = listed && visible[expected] == index;
      ++expected;
    }
  }
  check(listed && count && *count == expected,
        "cullAabbs lists exactly the boxes that are not outside");
  // Spheres.
  std::vector<std::uint32_t> sphere_visible(spheres.size(), untouched);
  std::vector<Intersection> sphere_results(spheres.size(), Intersection::inside);
  const auto sphere_count = cullSpheres(frustum, spheres, sphere_visible);
  check(classifySpheres(frustum, spheres, sphere_results).has_value(), "classifySpheres succeeds");
  std::size_t sphere_expected = 0;
  bool sphere_ok = sphere_count.has_value();
  for (std::size_t index = 0; index < spheres.size() && sphere_ok; ++index) {
    sphere_ok = sphere_ok && sphere_results[index] == classify(frustum, spheres[index]);
    if (sphere_results[index] != Intersection::outside) {
      sphere_ok = sphere_ok && sphere_visible[sphere_expected] == index;
      ++sphere_expected;
    }
  }
  check(sphere_ok && sphere_count && *sphere_count == sphere_expected,
        "spheres: cull and classify agree with classify");
  std::vector<std::uint32_t> sphere_part(50, untouched);
  const auto part_count = cullSpheres(frustum, spheres, 100, 50, sphere_part);
  check(part_count.has_value() && (*part_count == 0 || sphere_part[0] >= 100),
        "a sphere range writes absolute indices");
  check(hasError(cullSpheres(frustum, spheres, sphere_part), GeometryError::output_too_small),
        "cullSpheres capacity");
  check(hasError(cullSpheres(frustum, spheres, 400, 101, sphere_part),
                 GeometryError::index_out_of_range),
        "cullSpheres range");
  check(hasError(classifySpheres(frustum, spheres, 0, 500, part), GeometryError::output_too_small),
        "classifySpheres capacity");
  check(classifySpheres(frustum, spheres, 100, 100, part).has_value(),
        "classifySpheres with a range");
  check(
      hasError(classifySpheres(frustum, spheres, 499, 2, part), GeometryError::index_out_of_range),
      "classifySpheres range");
}

// ---------------------------------------------------------------------------------------------
// Performance and determinism
// ---------------------------------------------------------------------------------------------

constexpr std::uint64_t fnv_offset = 14695981039346656037ULL;
constexpr std::uint64_t fnv_prime = 1099511628211ULL;

void hashBytes(std::uint64_t &hash, std::uint32_t bits) {
  for (int shift = 0; shift < 32; shift += 8) {
    hash ^= static_cast<std::uint8_t>(bits >> shift);
    hash *= fnv_prime;
  }
}

void hashFloat(std::uint64_t &hash, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof bits);
  hashBytes(hash, bits);
}

std::vector<Aabb> scene(std::size_t size) {
  Lcg rng;
  std::vector<Aabb> boxes;
  boxes.reserve(size);
  for (std::size_t index = 0; index < size; ++index) {
    const Vec3 center{rng.next(-60.0F, 60.0F), rng.next(-40.0F, 40.0F), rng.next(-90.0F, 30.0F)};
    const Vec3 half{rng.next(0.0F, 4.0F), rng.next(0.0F, 4.0F), rng.next(0.0F, 4.0F)};
    boxes.push_back({sub(center, half), add(center, half)});
  }
  return boxes;
}

void testPerformance() {
  const Frustum frustum = boxFrustum();
  const geometry_test::ProjectionSpec spec{
      DepthRange::zero_to_one, false, false, 1.5F, 1.0F, 1.0F, 100.0F};
  const auto perspective = extractFrustum(
      geometry_test::perspective(spec),
      {.depth = DepthRange::zero_to_one, .reversed_z = false, .normalize_planes = true});
  const std::vector<Aabb> boxes = scene(100000);
  std::vector<std::uint32_t> out(boxes.size(), untouched);
  std::size_t checksum = 0;
  const auto start = std::chrono::steady_clock::now();
  for (int round = 0; round < 10; ++round) {
    const auto count = cullAabbs(perspective ? *perspective : frustum, boxes, out);
    checksum += count ? *count : 0;
  }
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf(
      "%s: info: 10 x cullAabbs of 100000 boxes in %.4f s (%.1f us per 100k, checksum %zu)\n",
      test_name, seconds, seconds * 1.0e5, checksum);
  check(checksum > 0, "the performance scene has visible boxes");
  // Loose: even an unoptimised, sanitised build is far below this.
  check(seconds < 30.0, "10 x 100000 box culls take under 30 seconds");
}

// Fixed scene: four depth combinations of a perspective frustum, an infinite one and an
// orthographic one, a rotated view; the hash covers the plane bits, the tri-state of 10000 boxes,
// spheres and oriented boxes, and the cull outputs.
std::uint64_t goldenHash() {
  std::uint64_t hash = fnv_offset;
  const std::vector<Aabb> boxes = scene(10000);
  Mat4 view = identity();
  view[0] = 0.6F; // a fixed 3-4-5 rotation about y plus a translation: no libm function
  view[2] = -0.8F;
  view[8] = 0.8F;
  view[10] = 0.6F;
  view[12] = 1.5F;
  view[13] = -0.5F;
  view[14] = -2.0F;
  const std::array<std::pair<DepthRange, bool>, 4> combos{{{DepthRange::zero_to_one, false},
                                                           {DepthRange::zero_to_one, true},
                                                           {DepthRange::minus_one_to_one, false},
                                                           {DepthRange::minus_one_to_one, true}}};
  for (const auto &[depth, reversed] : combos) {
    for (int kind = 0; kind < 3; ++kind) {
      const geometry_test::ProjectionSpec spec{depth, reversed, kind == 1, 1.5F,
                                               1.0F,  1.0F,     100.0F};
      const Mat4 projection =
          kind == 2 ? geometry_test::orthographic(spec) : geometry_test::perspective(spec);
      for (const bool normalize : {true, false}) {
        const auto frustum =
            extractFrustum(multiply(projection, view),
                           {.depth = depth, .reversed_z = reversed, .normalize_planes = normalize});
        if (!frustum) {
          hashBytes(hash, 0xFFFFFFFFU);
          continue;
        }
        hashBytes(hash, frustum->plane_count);
        for (const Plane &plane : frustum->planes) {
          hashFloat(hash, plane.normal[0]);
          hashFloat(hash, plane.normal[1]);
          hashFloat(hash, plane.normal[2]);
          hashFloat(hash, plane.d);
        }
        std::vector<std::uint32_t> visible(boxes.size());
        const auto count = cullAabbs(*frustum, boxes, visible);
        hashBytes(hash, static_cast<std::uint32_t>(count ? *count : 0));
        for (std::size_t index = 0; index < boxes.size(); ++index) {
          const Aabb &box = boxes[index];
          hashBytes(hash, static_cast<std::uint32_t>(classify(*frustum, box)));
          if (index % 4 == 0) {
            const Sphere sphere{aabbCenter(box), 2.0F};
            hashBytes(hash, static_cast<std::uint32_t>(classify(*frustum, sphere)));
          }
          if (index % 8 == 0) {
            const Obb obb{aabbCenter(box),
                          {Vec3{0.6F, 0.8F, 0.0F}, Vec3{-0.8F, 0.6F, 0.0F}, Vec3{0.0F, 0.0F, 1.0F}},
                          {1.0F, 2.0F, 0.5F}};
            hashBytes(hash, static_cast<std::uint32_t>(classify(*frustum, obb)));
          }
        }
        for (std::size_t index = 0; count && index < *count; ++index) {
          hashBytes(hash, visible[index]);
        }
      }
    }
  }
  return hash;
}

// Captured under Nix GCC with -ffp-contract=off; required identical under Debian GCC and the
// -ffp-contract=off builds with -mfma / -mavx2 (docs/architecture/geometry.md, "Numerics").
constexpr std::uint64_t golden_hash = 0x712111cd0f27baa1ULL;

void testDeterminism() {
  const std::uint64_t first = goldenHash();
  const std::uint64_t second = goldenHash();
  check(first == second, "the golden scene is repeatable");
  std::printf("%s: info: golden=0x%016llx\n", test_name, static_cast<unsigned long long>(first));
  check(first == golden_hash, "the golden hash of the fixed scene");
}

} // namespace

int main() {
  testAabbCulling();
  testSubranges();
  testClassifyBatches();
  testPerformance();
  testDeterminism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: cull=PASS\n", test_name);
  return 0;
}
