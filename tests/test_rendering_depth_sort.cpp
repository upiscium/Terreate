// #287 part 2: the view-space depth keys and the stable depth sort (depth_sort.hpp). CPU-only:
// links Terreate::Rendering alone. Every expected depth is computed by hand with a camera whose
// matrix entries are exact in binary32 (axis-aligned lookAt/lookTo), so the comparisons are exact.
// What is pinned: the depth is the distance along the viewing direction (not the Euclidean
// distance), is the same for every projection, and orders objects like the clip-space depth of
// every ProjectionOptions (reversed Z flips the clip direction, not the key); the sort is stable,
// handles both orders, subsets, duplicates, infinities and NaN keys (last, counted) explicitly, is
// deterministic, and refuses a bad index or a bad order without touching the array.
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/depth_sort.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/view.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

#include "rendering_test_support.hpp"

namespace {
using namespace terreate::rendering;
namespace geometry = terreate::geometry;
using rendering_test::check;
using rendering_test::hasError;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kMax = std::numeric_limits<float>::max();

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

// A camera at `eye` looking along `forward` (`up` +y) with the projection `kind` built with
// `options`: "perspective" or "orthographic".
View makeCamera(const geometry::Vec3 &eye, const geometry::Vec3 &forward, bool perspective,
                const ProjectionOptions &options) {
  const auto view = lookTo(eye, forward, {0.0F, 1.0F, 0.0F});
  const auto projection = perspective
                              ? perspectiveTan({1.0F, 1.5F, 0.5F, 100.0F}, options)
                              : orthographic({-4.0F, 4.0F, -3.0F, 3.0F, 0.5F, 100.0F}, options);
  check(view.has_value() && projection.has_value(), "the test camera is built");
  const auto made = makeView(*view, *projection, options);
  check(made.has_value(), "the test View is built");
  return *made;
}

// The clip-space depth (z / w) of a world point, as the GPU sees it.
float clipDepth(const View &view, const geometry::Vec3 &point) {
  const geometry::Mat4 vp = viewProjection(view);
  const std::array<float, 4> p{point[0], point[1], point[2], 1.0F};
  std::array<float, 4> clip{};
  for (std::size_t row = 0; row < 4; ++row)
    for (std::size_t column = 0; column < 4; ++column)
      clip[row] += vp[(column * 4) + row] * p[column];
  return clip[2] / clip[3];
}

// ---- The depth of a point, a box and a sphere -------------------------------------------------

void testPointDepth() {
  // Eye (0, 0, 5) looking down -z: z_view = z - 5, so the depth is 5 - z.
  const View view = makeCamera({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, true, z2o);
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, 0.0F}) == 5.0F, "the origin is 5 in front");
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, -3.0F}) == 8.0F, "z = -3 is 8 in front");
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, 5.0F}) == 0.0F, "the eye's plane is 0");
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, 6.0F}) == -1.0F,
        "behind the camera is negative");
  // Planar, not Euclidean: the sideways offset does not change the key.
  check(viewDepth(view, geometry::Vec3{100.0F, -50.0F, 1.0F}) == 4.0F,
        "x and y do not change the depth (distance along the forward axis)");

  // Another camera: eye (1, 2, 3) looking along +x: depth = x - 1.
  const View sideways = makeCamera({1.0F, 2.0F, 3.0F}, {1.0F, 0.0F, 0.0F}, true, z2o);
  check(viewDepth(sideways, geometry::Vec3{4.0F, 9.0F, 9.0F}) == 3.0F, "looking along +x: 4 - 1");
  check(viewDepth(sideways, geometry::Vec3{-1.0F, 0.0F, 0.0F}) == -2.0F, "behind: -1 - 1");

  // A camera that is turned by 45 degrees about y: a point at (3, 0, 0) from the eye along the
  // forward axis is 3 in front, and one at the same Euclidean distance to the side is 0.
  const float h = std::sqrt(0.5F);
  const View diagonal = makeCamera({0.0F, 0.0F, 0.0F}, {h, 0.0F, -h}, true, z2o);
  check(rendering_test::near(viewDepth(diagonal, geometry::Vec3{3.0F * h, 0.0F, -3.0F * h}), 3.0,
                             1e-5),
        "along a diagonal forward axis the depth is the distance");
  check(rendering_test::near(viewDepth(diagonal, geometry::Vec3{3.0F * h, 0.0F, 3.0F * h}), 0.0,
                             1e-5),
        "a point at the side is on the camera's plane: depth 0 although 3 away");
}

void testBoundsDepth() {
  const View view = makeCamera({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, true, z2o);
  const geometry::Aabb box{{-1.0F, -1.0F, -4.0F}, {1.0F, 1.0F, -2.0F}}; // centre (0, 0, -3)
  check(viewDepth(view, box) == 8.0F, "the Aabb depth is that of its centre");
  const geometry::Aabb elongated{{-1.0F, -1.0F, -4.0F}, {1.0F, 1.0F, 6.0F}}; // centre z = 1
  check(viewDepth(view, elongated) == 4.0F, "the extent is not used, only the centre");
  const geometry::Aabb huge{{-3.0e38F, -3.0e38F, -3.0e38F}, {3.0e38F, 3.0e38F, 3.0e38F}};
  check(viewDepth(view, huge) == 5.0F, "a huge box has the centre 0 (binary64 sum, no overflow)");
  const geometry::Aabb point_box{{2.0F, 2.0F, 2.0F}, {2.0F, 2.0F, 2.0F}};
  check(viewDepth(view, point_box) == 3.0F, "a box of zero size is its point");

  const geometry::Sphere sphere{{0.0F, 0.0F, -3.0F}, 100.0F};
  check(viewDepth(view, sphere) == 8.0F, "the Sphere depth is that of its centre, radius ignored");
  const geometry::Sphere unit{{7.0F, -7.0F, 2.0F}, 0.0F};
  check(viewDepth(view, unit) == viewDepth(view, geometry::Vec3{7.0F, -7.0F, 2.0F}),
        "a Sphere of radius 0 is its point");
}

void testDegenerateDepth() {
  const View view = makeCamera({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, true, z2o);
  check(std::isnan(viewDepth(view, geometry::Vec3{kNaN, 0.0F, 0.0F})), "NaN x gives NaN");
  check(std::isnan(viewDepth(view, geometry::Vec3{0.0F, kNaN, 0.0F})),
        "NaN y gives NaN (documented: the key is NaN although y has weight 0)");
  check(std::isnan(viewDepth(view, geometry::Vec3{0.0F, 0.0F, kNaN})), "NaN z gives NaN");
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, -kInf}) == kInf, "z = -inf is +inf deep");
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, kInf}) == -kInf, "z = +inf is -inf deep");
  check(std::isnan(viewDepth(view, geometry::Vec3{kInf, 0.0F, 0.0F})),
        "x = inf meets a zero row entry: NaN (documented)");
  check(std::isnan(viewDepth(view, geometry::Aabb{{kNaN, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}})),
        "a NaN corner gives NaN");
  // The sum of the two infinite corners is NaN-free in binary64 only when they differ; the
  // documented result for (-inf, +inf) is NaN (inf - inf).
  check(std::isnan(viewDepth(view, geometry::Aabb{{0.0F, 0.0F, -kInf}, {1.0F, 1.0F, kInf}})),
        "an infinite box (-inf, +inf) gives NaN");
  check(viewDepth(view, geometry::Vec3{0.0F, 0.0F, -kMax}) == kMax,
        "the largest float: 5 + max rounds back to max, not to infinity or NaN");

  View broken = view;
  broken.view[14] = kNaN;
  check(std::isnan(viewDepth(broken, geometry::Vec3{0.0F, 0.0F, 0.0F})),
        "a NaN in the view matrix gives NaN");
  // The projection and the options are not read: a View with a NaN projection has the same depth.
  View other_projection = view;
  other_projection.projection[0] = kNaN;
  other_projection.options = z2o_rev;
  check(viewDepth(other_projection, geometry::Vec3{0.0F, 0.0F, 0.0F}) == 5.0F,
        "the projection and the options are not read");
}

// ---- The depth is the key for every projection
// ---------------------------------------------------

void testEveryProjection() {
  const std::array<float, 6> zs{4.0F,  3.0F,   -1.0F,
                                -5.0F, -20.0F, -60.0F}; // depth 1, 2, 6, 10, 25, 65
  const std::array<float, 6> expected{1.0F, 2.0F, 6.0F, 10.0F, 25.0F, 65.0F};
  struct Case {
    const char *name;
    bool perspective;
    ProjectionOptions options;
  };
  const std::array<Case, 8> cases{{{"perspective z2o", true, z2o},
                                   {"perspective z2o reversed", true, z2o_rev},
                                   {"perspective z2o infinite far", true, z2o_inf},
                                   {"perspective z2o reversed infinite far", true, z2o_rev_inf},
                                   {"perspective -1..1", true, m1},
                                   {"perspective -1..1 reversed", true, m1_rev},
                                   {"orthographic z2o", false, z2o},
                                   {"orthographic z2o reversed", false, z2o_rev}}};
  for (const Case &c : cases) {
    const View view = makeCamera({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, c.perspective, c.options);
    std::vector<float> keys;
    std::vector<float> clips;
    for (const float z : zs) {
      keys.push_back(viewDepth(view, geometry::Vec3{0.5F, -0.25F, z}));
      clips.push_back(clipDepth(view, geometry::Vec3{0.5F, -0.25F, z}));
    }
    for (std::size_t i = 0; i < zs.size(); ++i)
      check(keys[i] == expected[i], std::string(c.name) + ": the depth does not depend on the "
                                                          "projection");
    // The clip depth is monotone in the view depth, upwards for standard Z and downwards for
    // reversed Z; the order by the key is the order by the clip depth in the right direction.
    bool monotone = true;
    for (std::size_t i = 1; i < zs.size(); ++i)
      monotone =
          monotone && (c.options.reversed_z ? clips[i] < clips[i - 1] : clips[i] > clips[i - 1]);
    check(monotone, std::string(c.name) + ": the clip depth is monotone in the view depth, in the "
                                          "direction of reversed_z");

    // Sorting by the key gives the far-to-near order whatever the clip direction is.
    std::vector<std::uint32_t> order;
    order = {2, 5, 0, 4, 1, 3};
    const auto bad = sortByDepth(order, keys, DepthSortOrder::back_to_front);
    check(bad.has_value() && *bad == 0, std::string(c.name) + ": sorted without NaN");
    check((order == std::vector<std::uint32_t>{5, 4, 3, 2, 1, 0}),
          std::string(c.name) + ": back to front is the farthest first");
  }
}

// ---- The sort
// ------------------------------------------------------------------------------------

std::vector<std::uint32_t> iota(std::size_t n) {
  std::vector<std::uint32_t> v(n);
  std::iota(v.begin(), v.end(), 0U);
  return v;
}

void testSortOrders() {
  const std::vector<float> depth{3.0F, 1.0F, 4.0F, 1.5F, 5.0F, 9.0F, 2.5F};
  auto order = iota(depth.size());
  auto sorted = sortByDepth(order, depth, DepthSortOrder::back_to_front);
  check(sorted && *sorted == 0, "back_to_front succeeds");
  check((order == std::vector<std::uint32_t>{5, 4, 2, 0, 6, 3, 1}),
        "back_to_front: 9, 5, 4, 3, 2.5, 1.5, 1");
  order = iota(depth.size());
  sorted = sortByDepth(order, depth, DepthSortOrder::front_to_back);
  check(sorted && *sorted == 0, "front_to_back succeeds");
  check((order == std::vector<std::uint32_t>{1, 3, 6, 0, 2, 4, 5}),
        "front_to_back: 1, 1.5, 2.5, 3, 4, 5, 9");

  // An empty array and a single entry.
  std::vector<std::uint32_t> none;
  sorted = sortByDepth(none, depth, DepthSortOrder::back_to_front);
  check(sorted && *sorted == 0, "an empty index array is valid");
  std::vector<std::uint32_t> one{4};
  sorted = sortByDepth(one, depth, DepthSortOrder::front_to_back);
  check(sorted && one == std::vector<std::uint32_t>{4}, "one entry stays");
  sorted = sortByDepth(none, std::span<const float>{}, DepthSortOrder::back_to_front);
  check(sorted && *sorted == 0, "an empty index array with empty depths is valid");

  // A subset in any order, with a repeated index: only the named entries move.
  std::vector<std::uint32_t> subset{6, 1, 5, 1, 0};
  sorted = sortByDepth(subset, depth, DepthSortOrder::back_to_front);
  check(sorted && (subset == std::vector<std::uint32_t>{5, 0, 6, 1, 1}),
        "a subset with a repeat: 9, 3, 2.5, 1, 1");
}

void testStability() {
  // Equal keys keep their order from before the call, in both orders.
  const std::vector<float> depth{2.0F, 1.0F, 2.0F, 1.0F, 2.0F, -0.0F, 0.0F, 1.0F};
  auto order = iota(depth.size());
  auto sorted = sortByDepth(order, depth, DepthSortOrder::back_to_front);
  check(sorted && (order == std::vector<std::uint32_t>{0, 2, 4, 1, 3, 7, 5, 6}),
        "back_to_front: ties keep the input order (-0 equals +0)");
  order = iota(depth.size());
  sorted = sortByDepth(order, depth, DepthSortOrder::front_to_back);
  check(sorted && (order == std::vector<std::uint32_t>{5, 6, 1, 3, 7, 0, 2, 4}),
        "front_to_back: ties keep the input order (-0 equals +0)");
  // The tie order follows the array the application gives: a reversed input reverses the ties.
  order = {4, 2, 0};
  sorted = sortByDepth(order, depth, DepthSortOrder::back_to_front);
  check(sorted && (order == std::vector<std::uint32_t>{4, 2, 0}),
        "ties follow the order the application put them in");

  // Against an explicit reference on many keys with many ties: (key, position) lexicographic.
  rendering_test::Lcg random{7};
  std::vector<float> keys(500);
  for (float &key : keys)
    key = std::floor(random.next(0.0F, 12.0F)); // twelve distinct values: lots of ties
  for (const DepthSortOrder direction :
       {DepthSortOrder::back_to_front, DepthSortOrder::front_to_back}) {
    auto indices = iota(keys.size());
    std::reverse(indices.begin(), indices.begin() + 200); // not the identity
    auto reference = indices;
    std::vector<std::size_t> position(keys.size());
    for (std::size_t i = 0; i < indices.size(); ++i)
      position[indices[i]] = i;
    std::sort(reference.begin(), reference.end(), [&](std::uint32_t a, std::uint32_t b) {
      if (keys[a] != keys[b])
        return direction == DepthSortOrder::back_to_front ? keys[a] > keys[b] : keys[a] < keys[b];
      return position[a] < position[b];
    });
    const auto result = sortByDepth(indices, keys, direction);
    check(result && *result == 0 && indices == reference,
          "500 keys with ties equal the (key, position) reference");
    // Deterministic: sorting an already sorted array and re-sorting give the same array.
    auto again = indices;
    const auto repeated = sortByDepth(again, keys, direction);
    check(repeated && again == indices, "sorting a sorted array changes nothing");
  }
}

void testNonFiniteKeys() {
  // Infinities are values; NaN goes last in both orders, stably, and is counted.
  const std::vector<float> depth{1.0F, kNaN, kInf, -kInf, kNaN, 0.5F, kNaN};
  auto order = iota(depth.size());
  auto sorted = sortByDepth(order, depth, DepthSortOrder::back_to_front);
  check(sorted && *sorted == 3, "back_to_front reports three NaN keys");
  check((order == std::vector<std::uint32_t>{2, 0, 5, 3, 1, 4, 6}),
        "back_to_front: +inf, 1, 0.5, -inf, then the NaNs in their input order");
  order = iota(depth.size());
  sorted = sortByDepth(order, depth, DepthSortOrder::front_to_back);
  check(sorted && *sorted == 3, "front_to_back reports three NaN keys");
  check((order == std::vector<std::uint32_t>{3, 5, 0, 2, 1, 4, 6}),
        "front_to_back: -inf, 0.5, 1, +inf, then the NaNs in their input order");
  // All NaN: the array is unchanged and the count is its size.
  const std::vector<float> all_nan(4, kNaN);
  order = {3, 1, 2, 0};
  sorted = sortByDepth(order, all_nan, DepthSortOrder::back_to_front);
  check(sorted && *sorted == 4 && (order == std::vector<std::uint32_t>{3, 1, 2, 0}),
        "all NaN keys: unchanged, counted");
  // A NaN from a real object: a box with a NaN corner is sorted last, the others in order.
  const View view = makeCamera({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, true, z2o);
  const std::array<geometry::Aabb, 3> boxes{{{{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}},
                                             {{kNaN, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}},
                                             {{0.0F, 0.0F, -4.0F}, {0.0F, 0.0F, -4.0F}}}};
  std::vector<float> keys;
  keys.reserve(boxes.size());
  for (const auto &box : boxes)
    keys.push_back(viewDepth(view, box));
  order = iota(boxes.size());
  sorted = sortByDepth(order, keys, DepthSortOrder::back_to_front);
  check(sorted && *sorted == 1 && (order == std::vector<std::uint32_t>{2, 0, 1}),
        "the object with the NaN bounds goes last");
}

void testSortErrors() {
  const std::vector<float> depth{1.0F, 2.0F, 3.0F};
  std::vector<std::uint32_t> order{2, 0, 3, 1};
  const auto original = order;
  check(hasError(sortByDepth(order, depth, DepthSortOrder::back_to_front),
                 RenderingError::index_out_of_range),
        "an index equal to the size is out of range");
  check(order == original, "an out-of-range index leaves the array untouched");
  order = {2, 0, 0xFFFFFFFFU};
  check(hasError(sortByDepth(order, depth, DepthSortOrder::front_to_back),
                 RenderingError::index_out_of_range),
        "the largest index is out of range");
  order = {2, 0, 1};
  check(hasError(sortByDepth(order, depth, std::bit_cast<DepthSortOrder>(std::uint8_t{0})),
                 RenderingError::invalid_option),
        "order 0 is invalid: there is no default");
  check(hasError(sortByDepth(order, depth, std::bit_cast<DepthSortOrder>(std::uint8_t{3})),
                 RenderingError::invalid_option),
        "order 3 is invalid");
  check((order == std::vector<std::uint32_t>{2, 0, 1}), "a bad order leaves the array untouched");
  std::vector<std::uint32_t> any{0};
  check(hasError(sortByDepth(any, std::span<const float>{}, DepthSortOrder::back_to_front),
                 RenderingError::index_out_of_range),
        "an index into empty depths is out of range");
}

// A transparent draw order end to end: three panes in a row seen from a camera, drawn far to near.
void testEndToEnd() {
  const View view = makeCamera({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, -1.0F}, true, z2o_rev);
  const std::array<geometry::Sphere, 4> objects{{{{0.0F, 0.0F, 1.0F}, 0.5F},
                                                 {{0.0F, 0.0F, -2.0F}, 0.5F},
                                                 {{0.0F, 0.0F, 3.0F}, 0.5F},
                                                 {{0.0F, 0.0F, -2.0F}, 2.0F}}};
  std::vector<float> depth;
  depth.reserve(objects.size());
  for (const auto &object : objects)
    depth.push_back(viewDepth(view, object));
  check((depth == std::vector<float>{4.0F, 7.0F, 2.0F, 7.0F}), "the four depths");
  auto order = iota(objects.size());
  const auto sorted = sortByDepth(order, depth, DepthSortOrder::back_to_front);
  check(sorted && (order == std::vector<std::uint32_t>{1, 3, 0, 2}),
        "far to near, the two at equal depth in index order");
  order = iota(objects.size());
  check(sortByDepth(order, depth, DepthSortOrder::front_to_back).has_value() &&
            (order == std::vector<std::uint32_t>{2, 0, 1, 3}),
        "near to far for opaque objects");
}

} // namespace

int main() {
  rendering_test::test_name = "rendering.depth_sort";
  testPointDepth();
  testBoundsDepth();
  testDegenerateDepth();
  testEveryProjection();
  testSortOrders();
  testStability();
  testNonFiniteKeys();
  testSortErrors();
  testEndToEnd();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: depth_sort=PASS\n", rendering_test::test_name);
  return 0;
}
