#ifndef TERREATE_GEOMETRY_SHAPES_HPP
#define TERREATE_GEOMETRY_SHAPES_HPP

#include <array>

#include <terreate/core/result.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/vector.hpp>

namespace terreate::geometry {

/// The largest allowed deviation of an `Obb` axis from unit length and of the dot product of two
/// axes from zero (`validate(const Obb &)`). It is far above the error of a rotation matrix built
/// in `float` (about 1e-6) and far below a deviation that would change a culling result visibly.
inline constexpr float orthonormal_tolerance = 1.0e-4F;

/// The largest allowed deviation of the length of a `Plane` normal from 1
/// (`validate(const Plane &)`).
inline constexpr float unit_normal_tolerance = 1.0e-4F;

/// An axis-aligned box, in the space of whoever built it. Invariant: every component is finite and
/// `min <= max` on every axis (a box of zero size on an axis is valid). An empty or inverted box is
/// NOT representable as a valid value: `validate` and `makeAabb` refuse it.
struct Aabb {
  /// The corner with the smallest coordinates.
  Vec3 min;
  /// The corner with the largest coordinates.
  Vec3 max;
};

/// A sphere. Invariant: the centre and the radius are finite and `radius >= 0` (a point is a
/// sphere of radius 0).
struct Sphere {
  /// The centre.
  Vec3 center;
  /// The radius, not negative.
  float radius;
};

/// An oriented box. Invariant: everything is finite, every `half_extent` component is `>= 0`, and
/// `axes` are orthonormal within `orthonormal_tolerance` (each of unit length, pairwise
/// perpendicular). Handedness is not checked: a mirrored set of axes is a valid box.
struct Obb {
  /// The centre.
  Vec3 center;
  /// The three box axes (unit vectors) in the space of the centre.
  std::array<Vec3, 3> axes;
  /// The distance from the centre to each face pair, along `axes[i]`.
  Vec3 half_extent;
};

/// A plane `dot(normal, p) + d = 0`. A point is INSIDE (on the positive side) when
/// `dot(normal, p) + d >= 0`. Invariant: finite, and `normal` has unit length within
/// `unit_normal_tolerance`, so that `dot(normal, p) + d` is the signed distance of `p`.
struct Plane {
  /// The unit normal, pointing to the inside.
  Vec3 normal;
  /// The offset: minus the distance of the origin along the normal.
  float d;
};

/// Checks the invariant of an `Aabb`.
///
/// Errors (`GeometryError`): `non_finite_input` for a NaN or infinite component; `invalid_extent`
/// when `min` exceeds `max` on some axis.
[[nodiscard]] auto validate(const Aabb &box) -> Result<void>;
/// Checks the invariant of a `Sphere`.
///
/// Errors: `non_finite_input`; `invalid_radius` for a negative radius.
[[nodiscard]] auto validate(const Sphere &sphere) -> Result<void>;
/// Checks the invariant of an `Obb`.
///
/// Errors: `non_finite_input`; `invalid_extent` for a negative half extent; `invalid_axes` when an
/// axis is not unit length or two axes are not perpendicular within `orthonormal_tolerance`.
[[nodiscard]] auto validate(const Obb &box) -> Result<void>;
/// Checks the invariant of a `Plane`.
///
/// Errors: `non_finite_input`; `invalid_plane` for a zero normal or a normal whose length differs
/// from 1 by more than `unit_normal_tolerance`.
[[nodiscard]] auto validate(const Plane &plane) -> Result<void>;

/// Returns `candidate` when `validate(candidate)` succeeds, otherwise the error of `validate`.
[[nodiscard]] auto makeAabb(const Aabb &candidate) -> Result<Aabb>;
/// Returns `candidate` when `validate(candidate)` succeeds, otherwise the error of `validate`.
[[nodiscard]] auto makeSphere(const Sphere &candidate) -> Result<Sphere>;
/// Returns `candidate` when `validate(candidate)` succeeds, otherwise the error of `validate`.
[[nodiscard]] auto makeObb(const Obb &candidate) -> Result<Obb>;
/// Builds a valid `Plane` from a plane of ANY non-zero normal length by dividing the normal and
/// `d` by the length of the normal (in binary64, rounded once), so that the same plane given with
/// a scaled equation, as the rows of a matrix produce, becomes a unit-normal plane.
///
/// Errors: `non_finite_input`; `invalid_plane` for a zero normal, or when `d` divided by the
/// normal length does not fit in a `float`.
[[nodiscard]] auto makePlane(const Plane &candidate) -> Result<Plane>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_SHAPES_HPP
