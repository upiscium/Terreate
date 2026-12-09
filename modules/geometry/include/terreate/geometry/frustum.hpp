#ifndef TERREATE_GEOMETRY_FRUSTUM_HPP
#define TERREATE_GEOMETRY_FRUSTUM_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <terreate/core/result.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/intersection.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

namespace terreate::geometry {

/// The meaning of the clip-space depth `z / w` a projection matrix produces. EXPLICIT everywhere:
/// no function has a default, and the value 0 (a zero-initialised `FrustumOptions`) is invalid.
enum class DepthRange : std::uint8_t {
  /// `z / w` in `[0, 1]`: Vulkan, Direct3D, Metal. The clip-space of the Geometry conventions.
  zero_to_one = 1,
  /// `z / w` in `[-1, 1]`: OpenGL. A projection of that form, with the Vulkan `y` flip applied, is
  /// accepted so that an application with such a matrix can still cull.
  minus_one_to_one,
};

/// How `extractFrustum` reads a view-projection matrix. EVERY field is required: Geometry guesses
/// neither the depth range nor the direction of depth from the matrix. Build it with a designated
/// initialiser naming all three fields; the two `bool` fields of an initialiser that omits them are
/// `false` (that is the C++ rule, and the library cannot see it), but the zero value of the
/// `depth` field is refused (`GeometryError::invalid_option`), so a zero-initialised or
/// value-initialised `FrustumOptions{}` is invalid and a forgotten `depth` is caught.
struct FrustumOptions {
  /// The depth range of the matrix. Required: 0 is invalid.
  DepthRange depth;
  /// `true` when the projection maps the near plane to the LARGER depth (`z / w = 1` at near and
  /// 0 at far for `zero_to_one`; 1 at near and -1 at far for `minus_one_to_one`): "reversed Z". The
  /// roles of the near and far planes are swapped when reading the matrix, so that `near_plane` is
  /// always the plane nearer to the camera.
  bool reversed_z;
  /// `true`: every plane is divided by the length of its normal (binary64, rounded once to
  /// `float`), so that `dot(normal, p) + d` is a signed distance and `Frustum::normalized` is
  /// `true`. `false`: the planes stay as the matrix rows produce them. Classification is
  /// conservative either way; only spheres and distances need the normalised form.
  bool normalize_planes;
};

/// The index of each plane in `Frustum::planes`: THE CONTRACT ORDER, fixed forever. The first
/// four are named after the CLIP-SPACE bound they express, not after a direction in the world:
/// Vulkan clip `y` points DOWN, so `y_min` (`y_clip >= -w`) is the TOP edge of the image and
/// `y_max` (`y_clip <= w`) the BOTTOM edge. "left" and "right" are the `x` bounds of clip space
/// (the left and right edges of the image). `near_plane` is the plane nearer to the camera and
/// `far_plane` the one farther away, regardless of `reversed_z`. The order is also the layout of
/// the oracle for GPU culling (#357): six `vec4` `(normal.xyz, d)` in this order.
enum class FrustumPlane : std::uint8_t {
  /// `x_clip >= -w`: the left edge of the image.
  left = 0,
  /// `x_clip <= w`: the right edge of the image.
  right,
  /// `y_clip >= -w`: the TOP edge of the image (clip `y` points down in Vulkan).
  y_min,
  /// `y_clip <= w`: the BOTTOM edge of the image.
  y_max,
  /// The plane nearer to the camera.
  near_plane,
  /// The plane farther from the camera. Absent (zeroed, not counted) for an infinite far plane.
  far_plane,
};

/// The number of planes a `Frustum` holds.
inline constexpr std::size_t frustum_plane_capacity = 6;

/// The relative size below which the normal of the far plane counts as zero: the far plane is then
/// at infinity (`extractFrustum`). It is compared with the larger of the lengths of the xyz parts
/// of the rows `r3` and `r2` of the matrix. A finite far plane whose near/far ratio exceeds about
/// 1e6 cannot be told from an infinite one in `float` matrices anyway; treating it as infinite
/// only drops a plane, which never makes a result less conservative.
inline constexpr double infinite_far_tolerance = 1.0e-6;

/// A view frustum as inward-pointing planes in the contract order of `FrustumPlane`. A point is
/// inside when `dot(normal, p) + d >= 0` for every counted plane. Plain data: `extractFrustum`
/// builds it, a hand-built value is allowed (keep `normalized` truthful). A value-initialised
/// `Frustum` has no plane and contains everything.
struct Frustum {
  /// The planes in the order of `FrustumPlane`. Planes at an index `>= plane_count` are ignored.
  std::array<Plane, frustum_plane_capacity> planes;
  /// The number of planes to test, from the front: 6, or 5 when the far plane is at infinity
  /// (then `planes[5]` is zeroed). A value above 6 is treated as 6.
  std::uint32_t plane_count;
  /// `true` when every counted plane has a unit normal (within the `float` rounding of the
  /// normalisation, about 1e-7). `classify(const Frustum &, const Sphere &)` needs this to read
  /// `dot(normal, c) + d` as a distance; when it is `false` it scales the radius by the normal
  /// length, so the result stays correct (one `sqrt` more per plane).
  bool normalized;
};

/// The plane `which` of `frustum` (the caller guarantees `which` is a named value).
[[nodiscard]] constexpr auto frustumPlane(const Frustum &frustum, FrustumPlane which) noexcept
    -> const Plane & {
  return frustum.planes[static_cast<std::size_t>(which)];
}

/// Extracts the six planes of the frustum of a view-projection matrix `clip = M * p` (Gribb and
/// Hartmann): with `r0..r3` the ROWS of `M` (`r_i = (m[i], m[4 + i], m[8 + i], m[12 + i])`
/// for the column-major `m[column * 4 + row]`), the planes, before normalisation, are:
///
/// - `left` (`x >= -w`) `r3 + r0`; `right` (`x <= w`) `r3 - r0`; `y_min` (`y >= -w`) `r3 + r1`;
///   `y_max` (`y <= w`) `r3 - r1`, for every option.
/// - `zero_to_one`, standard: `near_plane = r2` (`z >= 0`), `far_plane = r3 - r2` (`z <= w`).
/// - `zero_to_one`, reversed: `near_plane = r3 - r2` (`z <= w`), `far_plane = r2` (`z >= 0`).
/// - `minus_one_to_one`, standard: `near_plane = r3 + r2` (`z >= -w`), `far_plane = r3 - r2`.
/// - `minus_one_to_one`, reversed: `near_plane = r3 - r2`, `far_plane = r3 + r2`.
///
/// The sums are formed in binary64 and rounded once to `float`; with `normalize_planes` each
/// plane (normal and `d`) is first divided by the length of its normal (`sqrt` in binary64).
/// `M` is whatever the caller multiplied: `P * V` for the world-space planes of a camera (world
/// points are inside), `P * V * Model` for planes in the space of the model.
///
/// INFINITE FAR PLANE. Let `n_far` be the xyz part of the far-side row (the `far_plane` row of the
/// table) and `s` the larger of the lengths of the xyz parts of `r3` and `r2`. When
/// `length(n_far) <= infinite_far_tolerance * s` the far plane is at infinity (the standard
/// infinite-far projection gives `(0, 0, 0, near)` exactly): `plane_count` is 5 and `planes[5]` is
/// zeroed, provided its offset is not negative. With a negative offset and a normal that is tiny
/// but not zero it is an ordinary (finite) plane; with a negative offset and an exactly zero normal
/// (it would exclude everything) the result is `degenerate_frustum`, like every other plane with a
/// zero normal.
///
/// Errors (`GeometryError`): `invalid_option` when `options.depth` is not a named `DepthRange`;
/// `non_finite_input` for a NaN or infinite element of `view_proj`; `degenerate_frustum` as
/// above (the all-zero matrix, a plane with a zero normal, or an offset that overflows `float`).
[[nodiscard]] auto extractFrustum(const Mat4 &view_proj, const FrustumOptions &options)
    -> Result<Frustum>;

/// The eight corners of the frustum, from the INVERSE of the view-projection matrix (`invert` or
/// `invertAffine` of the matrix given to `extractFrustum`): each corner of the clip-space cube is
/// transformed by `inverse_view_proj`, then divided by `w`, in binary64, rounded once to `float`.
/// Order (a contract, for DebugDraw #331): the four corners of the NEAR plane, then the four of the
/// FAR plane, each ring in the order `(x_min, y_min)`, `(x_max, y_min)`, `(x_max, y_max)`,
/// `(x_min, y_max)` of clip space (on the image, for Vulkan: top-left, top-right, bottom-right,
/// bottom-left), so that corner `i` and corner `i + 4` lie on one edge of the frustum. `options`
/// selects which clip depth is "near" (see `FrustumOptions`); `normalize_planes` is ignored.
///
/// An infinite far plane has no finite far corners: a far corner whose `w` is exactly 0 is
/// `degenerate_frustum`, but a matrix in `float` usually leaves a tiny non-zero `w` and a huge
/// finite corner instead. Do not use this function for an infinite-far projection.
///
/// Errors: `invalid_option`; `non_finite_input` (a non-finite element, or a result that does not
/// fit in a `float`); `degenerate_frustum` (`w = 0`).
[[nodiscard]] auto frustumCorners(const Mat4 &inverse_view_proj, const FrustumOptions &options)
    -> Result<std::array<Vec3, 8>>;

namespace detail {

/// The number of planes to read from `frustum` (clamped to the capacity).
[[nodiscard]] inline auto countedPlanes(const Frustum &frustum) noexcept -> std::size_t {
  return std::min<std::size_t>(frustum.plane_count, frustum_plane_capacity);
}

/// `((nx * x + ny * y) + nz * z) + d` in binary64: each product of two `float` is exact in
/// binary64, so a compiler that contracts the sum into an FMA gives the same bits.
[[nodiscard]] inline auto planeValue(const Plane &plane, double x, double y, double z) noexcept
    -> double {
  return ((static_cast<double>(plane.normal[0]) * x + static_cast<double>(plane.normal[1]) * y) +
          static_cast<double>(plane.normal[2]) * z) +
         static_cast<double>(plane.d);
}

/// The squared length of the normal of `plane` in binary64 (exact products, fixed order).
[[nodiscard]] inline auto normalLengthSquared(const Plane &plane) noexcept -> double {
  return (static_cast<double>(plane.normal[0]) * static_cast<double>(plane.normal[0]) +
          static_cast<double>(plane.normal[1]) * static_cast<double>(plane.normal[1])) +
         static_cast<double>(plane.normal[2]) * static_cast<double>(plane.normal[2]);
}

} // namespace detail

/// Classifies an axis-aligned box against a frustum. HOT PATH: no validation, no allocation.
///
/// Per plane the box vertex farthest along the normal (p-vertex) and the one farthest against it
/// (n-vertex) are evaluated in binary64. `p < 0` for some plane: `outside` (the box is entirely on
/// the negative side of that plane). Otherwise `n > 0` for every plane: `inside`. Anything else,
/// including a box that only TOUCHES a plane (`p == 0` or `n == 0`), is `intersecting`.
///
/// Conservative: the test uses the six planes only, so a box near an edge or corner of the
/// frustum can be reported `intersecting` while it lies outside (the classic false positive);
/// `outside` is never reported for a box that overlaps the frustum (up to the binary64 rounding of
/// the plane value, about 1e-16 relative). The result does not depend on whether the planes are
/// normalised. A box with a NaN component is `intersecting` (visible): the comparisons are false.
/// Requires `min <= max` for meaning; no other check.
[[nodiscard]] inline auto classify(const Frustum &frustum, const Aabb &box) noexcept
    -> Intersection {
  bool all_inside = true;
  const std::size_t count = detail::countedPlanes(frustum);
  for (std::size_t index = 0; index < count; ++index) {
    const Plane &plane = frustum.planes[index];
    const auto pick = [&plane, &box](std::size_t axis, bool positive) {
      const bool use_max = (plane.normal[axis] >= 0.0F) == positive;
      return static_cast<double>(use_max ? box.max[axis] : box.min[axis]);
    };
    const double positive_value =
        detail::planeValue(plane, pick(0, true), pick(1, true), pick(2, true));
    if (positive_value < 0.0) {
      return Intersection::outside;
    }
    const double negative_value =
        detail::planeValue(plane, pick(0, false), pick(1, false), pick(2, false));
    all_inside = all_inside && negative_value > 0.0;
  }
  return all_inside ? Intersection::inside : Intersection::intersecting;
}

/// Classifies a sphere against a frustum. HOT PATH: no validation. Per plane, with
/// `s = dot(normal, center) + d` (binary64): `s < -radius` is `outside`; `s > radius` for every
/// plane is `inside`; else `intersecting` (`s == -radius` or `s == radius` touches:
/// `intersecting`).
///
/// NORMALISED PLANES. `s` is a distance only for unit normals. When `frustum.normalized` is
/// `false` the radius is multiplied by the length of each plane normal (binary64 `sqrt`, one more
/// per plane), so the result is correct for any scale of the planes; when `true` the normals
/// are trusted to be unit, which they are only to about 1e-7 relative (the `float` rounding of the
/// normalisation): a sphere that overlaps a plane by less than that can be reported `outside`. A
/// hand-built `Frustum` must set `normalized` truthfully (the zero
/// value is the safe one). Requires `radius >= 0`; a NaN input gives `intersecting`.
[[nodiscard]] inline auto classify(const Frustum &frustum, const Sphere &sphere) noexcept
    -> Intersection {
  bool all_inside = true;
  const std::size_t count = detail::countedPlanes(frustum);
  const auto radius = static_cast<double>(sphere.radius);
  for (std::size_t index = 0; index < count; ++index) {
    const Plane &plane = frustum.planes[index];
    const double distance = detail::planeValue(plane, static_cast<double>(sphere.center[0]),
                                               static_cast<double>(sphere.center[1]),
                                               static_cast<double>(sphere.center[2]));
    double reach = radius;
    if (!frustum.normalized) {
      reach = radius * std::sqrt(detail::normalLengthSquared(plane));
    }
    if (distance < -reach) {
      return Intersection::outside;
    }
    all_inside = all_inside && distance > reach;
  }
  return all_inside ? Intersection::inside : Intersection::intersecting;
}

/// Classifies an oriented box against a frustum. HOT PATH: no validation. Per plane, with
/// `s = dot(normal, center) + d` and the projected radius `r = sum_i |dot(normal, axes[i])| *
/// half_extent[i]` (binary64, fixed order): `s < -r` is `outside`, `s > r` for every plane is
/// `inside`, else `intersecting` (touching included). Exact for the axes given (they need not be
/// perfectly unit). The same plane-only conservative false positives as the box test apply
/// (docs/architecture/geometry.md, "Accuracy limits"). The result does not depend on whether the
/// planes are normalised. Requires `half_extent >= 0`; a NaN input gives `intersecting`. The
/// `reach` sum multiplies a binary64 value by a `float`, so a consumer built with FMA contraction
/// can differ from the reference in the last bit at an exact boundary (still conservative to
/// rounding error).
[[nodiscard]] inline auto classify(const Frustum &frustum, const Obb &box) noexcept
    -> Intersection {
  bool all_inside = true;
  const std::size_t count = detail::countedPlanes(frustum);
  for (std::size_t index = 0; index < count; ++index) {
    const Plane &plane = frustum.planes[index];
    const double distance =
        detail::planeValue(plane, static_cast<double>(box.center[0]),
                           static_cast<double>(box.center[1]), static_cast<double>(box.center[2]));
    const auto projected = [&plane, &box](std::size_t axis) {
      const double along = (static_cast<double>(plane.normal[0]) * box.axes[axis][0] +
                            static_cast<double>(plane.normal[1]) * box.axes[axis][1]) +
                           static_cast<double>(plane.normal[2]) * box.axes[axis][2];
      return std::fabs(along) * static_cast<double>(box.half_extent[axis]);
    };
    const double reach = (projected(0) + projected(1)) + projected(2);
    if (distance < -reach) {
      return Intersection::outside;
    }
    all_inside = all_inside && distance > reach;
  }
  return all_inside ? Intersection::inside : Intersection::intersecting;
}

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_FRUSTUM_HPP
