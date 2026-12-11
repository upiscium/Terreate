// Projection and view matrices for the Geometry culling tests, written here from the Vulkan
// conventions (not taken from the library): column-major `m[column * 4 + row]`, column vectors,
// right-handed view space looking down -z, clip `y` pointing DOWN, depth in [0, 1] or [-1, 1],
// optional reversed Z, optional infinite far plane. Parameters are the half extents of the near
// plane (`half_width`, `half_height`) so that no libm function is needed and every value is exact.
#ifndef TERREATE_TESTS_GEOMETRY_TEST_PROJECTIONS_HPP
#define TERREATE_TESTS_GEOMETRY_TEST_PROJECTIONS_HPP

#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/matrix.hpp>

namespace geometry_test {

using terreate::geometry::DepthRange;
using terreate::geometry::Mat4;

struct ProjectionSpec {
  DepthRange depth;
  bool reversed_z;
  bool infinite_far;
  float half_width;
  float half_height;
  float near_distance;
  float far_distance;
};

/// `clip = P * view_point`, `z_clip = a * z_view + b`, `w = -z_view` (perspective).
inline Mat4 perspective(const ProjectionSpec &spec) {
  const float n = spec.near_distance;
  const float f = spec.far_distance;
  float a = 0.0F;
  float b = 0.0F;
  if (spec.depth == DepthRange::zero_to_one) {
    if (spec.infinite_far) {
      a = spec.reversed_z ? 0.0F : -1.0F;
      b = spec.reversed_z ? n : -n;
    } else if (spec.reversed_z) {
      a = n / (f - n);
      b = n * f / (f - n);
    } else {
      a = f / (n - f);
      b = n * f / (n - f);
    }
  } else {
    if (spec.infinite_far) {
      a = spec.reversed_z ? 1.0F : -1.0F;
      b = spec.reversed_z ? 2.0F * n : -2.0F * n;
    } else {
      a = -(f + n) / (f - n);
      b = -2.0F * f * n / (f - n);
      if (spec.reversed_z) {
        a = -a;
        b = -b;
      }
    }
  }
  Mat4 m{};
  m[0] = n / spec.half_width;
  m[5] = -n / spec.half_height; // Vulkan: clip y points down
  m[10] = a;
  m[11] = -1.0F;
  m[14] = b;
  return m;
}

/// An orthographic projection (`w = 1`); `infinite_far` is ignored (there is none).
inline Mat4 orthographic(const ProjectionSpec &spec) {
  const float n = spec.near_distance;
  const float f = spec.far_distance;
  float a = 0.0F;
  float b = 0.0F;
  if (spec.depth == DepthRange::zero_to_one) {
    if (spec.reversed_z) {
      a = 1.0F / (f - n);
      b = f / (f - n);
    } else {
      a = -1.0F / (f - n);
      b = -n / (f - n);
    }
  } else {
    a = -2.0F / (f - n);
    b = -(f + n) / (f - n);
    if (spec.reversed_z) {
      a = -a;
      b = -b;
    }
  }
  Mat4 m{};
  m[0] = 1.0F / spec.half_width;
  m[5] = -1.0F / spec.half_height;
  m[10] = a;
  m[14] = b;
  m[15] = 1.0F;
  return m;
}

/// A view matrix of a camera at `eye` looking along -z of the world (no rotation).
inline Mat4 viewTranslation(const terreate::geometry::Vec3 &eye) {
  Mat4 m = terreate::geometry::identity();
  m[12] = -eye[0];
  m[13] = -eye[1];
  m[14] = -eye[2];
  return m;
}

/// A view matrix of a camera at the origin turned 90 degrees to the left (looking along world
/// -x, +y up): view x = -world z, view y = world y, view z = world x. Exact entries.
inline Mat4 viewLookNegativeX() {
  Mat4 m{};
  m[2] = 1.0F;  // column 0 (image of world x): view z
  m[5] = 1.0F;  // column 1 (image of world y): view y
  m[8] = -1.0F; // column 2 (image of world z): view x = -z
  m[15] = 1.0F;
  return m;
}

} // namespace geometry_test

#endif // TERREATE_TESTS_GEOMETRY_TEST_PROJECTIONS_HPP
