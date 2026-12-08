#ifndef TERREATE_GEOMETRY_BOUNDS_HPP
#define TERREATE_GEOMETRY_BOUNDS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

#include <terreate/core/result.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

namespace terreate::geometry {

/// The largest allowed relative deviation of the linear part of a matrix from a uniform scale
/// times a rotation, for `transformObb`: the three columns must have lengths within this relative
/// distance of the longest one, and each pair of columns must have `|dot| <= tolerance * |a| *
/// |b|`.
inline constexpr double similarity_tolerance = 1.0e-5;

/// The indices of an indexed mesh: either 16-bit or 32-bit, borrowed (the caller keeps the data
/// alive for the duration of the call).
using IndexSpan = std::variant<std::span<const std::uint16_t>, std::span<const std::uint32_t>>;

/// The exact bounds of a set of positions: the smallest `Aabb` that contains every vertex.
///
/// `positions` holds consecutive vertices of `stride_floats` floats each; the position `(x, y, z)`
/// is at the start of each vertex (`stride_floats` may be larger than 3 for an interleaved layout:
/// the floats after the position are ignored). The result is exact, with no rounding: it is the
/// component-wise minimum and maximum of the input floats.
///
/// This computes STATIC bounds from the positions given, normally the bind pose of a mesh. A
/// skinned or morphed mesh has animated bounds that this does not know (#320, #321): pass the
/// bounds of the rest pose only when the application accepts that, or enlarge them itself.
///
/// Errors (`GeometryError`): `invalid_option` when `stride_floats < 3` or `positions.size()` is
/// not a multiple of `stride_floats`; `invalid_extent` when there is no vertex (an empty box is
/// not representable); `non_finite_input` when a position component is NaN or infinite.
[[nodiscard]] auto computeAabb(std::span<const float> positions, std::size_t stride_floats)
    -> Result<Aabb>;

/// The bounds of the vertices REFERENCED by `indices[first, first + count)`: an indexed primitive
/// (or a sub-mesh range). Same layout, exactness and caveat as the non-indexed overload; a vertex
/// that no index in the range references is ignored (it is not checked for finiteness either).
/// An index equal to the maximum of its type is an ordinary index (no primitive-restart value is
/// recognised).
///
/// Errors: those of the non-indexed overload for the layout; `invalid_extent` when `count == 0`;
/// `index_out_of_range` when `[first, first + count)` is not inside the index span, or an index in
/// the range is not below the vertex count `positions.size() / stride_floats`; `non_finite_input`
/// for a referenced non-finite position.
[[nodiscard]] auto computeAabb(std::span<const float> positions, std::size_t stride_floats,
                               const IndexSpan &indices, std::size_t first, std::size_t count)
    -> Result<Aabb>;

/// The smallest box that contains `lhs` and `rhs` (exact: component-wise min and max).
[[nodiscard]] constexpr auto merge(const Aabb &lhs, const Aabb &rhs) noexcept -> Aabb {
  return {{std::min(lhs.min[0], rhs.min[0]), std::min(lhs.min[1], rhs.min[1]),
           std::min(lhs.min[2], rhs.min[2])},
          {std::max(lhs.max[0], rhs.max[0]), std::max(lhs.max[1], rhs.max[1]),
           std::max(lhs.max[2], rhs.max[2])}};
}

/// The box `box` enlarged to contain `point` (exact).
[[nodiscard]] constexpr auto expand(const Aabb &box, const Vec3 &point) noexcept -> Aabb {
  return {{std::min(box.min[0], point[0]), std::min(box.min[1], point[1]),
           std::min(box.min[2], point[2])},
          {std::max(box.max[0], point[0]), std::max(box.max[1], point[1]),
           std::max(box.max[2], point[2])}};
}

/// True when `point` is inside `box`, the faces included (`min <= point <= max` on every axis).
[[nodiscard]] constexpr auto contains(const Aabb &box, const Vec3 &point) noexcept -> bool {
  return point[0] >= box.min[0] && point[0] <= box.max[0] && point[1] >= box.min[1] &&
         point[1] <= box.max[1] && point[2] >= box.min[2] && point[2] <= box.max[2];
}

/// True when `inner` is entirely inside `outer`, the faces included: a box contains itself.
[[nodiscard]] constexpr auto contains(const Aabb &outer, const Aabb &inner) noexcept -> bool {
  return contains(outer, inner.min) && contains(outer, inner.max);
}

/// True when the two boxes share at least one point. Boxes that only TOUCH (a shared face, edge or
/// corner) DO overlap, so a conservative caller never misses a contact.
[[nodiscard]] constexpr auto overlaps(const Aabb &lhs, const Aabb &rhs) noexcept -> bool {
  return lhs.min[0] <= rhs.max[0] && lhs.max[0] >= rhs.min[0] && lhs.min[1] <= rhs.max[1] &&
         lhs.max[1] >= rhs.min[1] && lhs.min[2] <= rhs.max[2] && lhs.max[2] >= rhs.min[2];
}

/// The centre of the box, `(min + max) / 2`, accumulated in binary64 and rounded to nearest once
/// (so it does not overflow for a box from -3e38 to 3e38).
[[nodiscard]] constexpr auto aabbCenter(const Aabb &box) noexcept -> Vec3 {
  return {
      static_cast<float>((static_cast<double>(box.min[0]) + static_cast<double>(box.max[0])) * 0.5),
      static_cast<float>((static_cast<double>(box.min[1]) + static_cast<double>(box.max[1])) * 0.5),
      static_cast<float>((static_cast<double>(box.min[2]) + static_cast<double>(box.max[2])) *
                         0.5)};
}

/// The half size of the box, `(max - min) / 2`, in binary64 rounded to nearest once. Because it is
/// rounded to nearest, `aabbCenter +- aabbHalfExtent` may differ from `min`/`max` by one ulp: use
/// `min` and `max` when a bound that must not shrink is needed.
[[nodiscard]] constexpr auto aabbHalfExtent(const Aabb &box) noexcept -> Vec3 {
  return {
      static_cast<float>((static_cast<double>(box.max[0]) - static_cast<double>(box.min[0])) * 0.5),
      static_cast<float>((static_cast<double>(box.max[1]) - static_cast<double>(box.min[1])) * 0.5),
      static_cast<float>((static_cast<double>(box.max[2]) - static_cast<double>(box.min[2])) *
                         0.5)};
}

/// The smallest sphere that contains the spheres `lhs` and `rhs`. When one sphere contains the
/// other (distance of the centres plus the smaller radius at most the larger radius; equal spheres
/// included) the larger one is returned unchanged. Otherwise the centre lies on the line between
/// the centres, at distance `R - lhs.radius` from `lhs.center` where `R = (d + r1 + r2) / 2`, all
/// in binary64. The centre is rounded to nearest to `float`, and the radius is then recomputed
/// from the ROUNDED centre as the larger of `|centre - lhs.center| + r1` and
/// `|centre - rhs.center| + r2`, rounded UP to `float`: the result always contains both inputs
/// (up to binary64 rounding) and is at most a few `float` ulps larger than the exact smallest
/// sphere. No validation (hot path): a negative radius or a NaN gives an unspecified sphere.
[[nodiscard]] auto merge(const Sphere &lhs, const Sphere &rhs) noexcept -> Sphere;

/// The sphere around `box`: the centre is `aabbCenter(box)` and the radius is the largest
/// distance from that (rounded) centre to a corner, the half diagonal, rounded UP to `float`, so
/// that every corner is inside. Not validated.
[[nodiscard]] auto aabbToSphere(const Aabb &box) noexcept -> Sphere;

/// The box around `sphere`: `center +- radius` per axis, computed in binary64 and rounded outward
/// (the minimum down, the maximum up), so the box contains the sphere's own bounding cube. Not
/// validated.
[[nodiscard]] auto sphereToAabb(const Sphere &sphere) noexcept -> Aabb;

/// The exact box around an oriented box: on each axis, `center +- sum_i |axes[i][axis]| *
/// half_extent[i]`, in binary64 with the minimum rounded down and the maximum rounded up to
/// `float` (conservative). Not validated: the axes are used as given.
[[nodiscard]] auto obbToAabb(const Obb &box) noexcept -> Aabb;

/// The box that contains the image of `box` under an AFFINE matrix: the EXACT Arvo method for a
/// general affine matrix (rotation, non-uniform and negative scale, shear). With the linear part
/// `L` (the upper-left 3x3) and translation `t` (elements 12..14), on each output axis `r`:
/// `min'[r] = t[r] + sum_j min(L[r][j] * min[j], L[r][j] * max[j])` and `max'[r]` with `max` in
/// place of `min`. That is the tightest axis-aligned box of the eight transformed corners, and it
/// is computed without forming them. The products are exact in binary64; the three terms are
/// added in the order `((a0 + a1) + a2) + t`.
///
/// Conservative rounding rule: the binary64 minimum is rounded DOWN and the maximum UP to
/// `float` (directed rounding by one `float` step at most when the binary64 value is not a
/// `float`; no step when it is). The result therefore contains the eight transformed corners
/// computed in binary64 and exceeds the exact box by at most about two `float` ulps per face
/// (measured below one). A rotation by a multiple of 90 degrees of a `float` box is exact.
///
/// Errors (`GeometryError`): `non_finite_input` for a NaN or infinite input element or a result
/// that does not fit in a `float`; `invalid_extent` for a box whose minimum is above its maximum;
/// `invalid_matrix` when the bottom row is not `(0, 0, 0, 1)` within `affine_row_tolerance`.
[[nodiscard]] auto transformAabb(const Mat4 &matrix, const Aabb &box) -> Result<Aabb>;

/// The sphere that contains the image of `sphere` under an AFFINE matrix: the centre is
/// transformed as a point (`transformPoint`) and the radius is multiplied by an UPPER BOUND of the
/// largest stretch of the linear part `L`: `sqrt(max_i sum_j |G[i][j]|)` where `G = L^T * L` (the
/// Gershgorin bound of the largest eigenvalue of `G`, in binary64), rounded UP. It is exact for a
/// uniform scale times a rotation or reflection (the dominant case; `G = s^2 * identity`) and
/// conservative otherwise. The maximum COLUMN norm, which is what one might expect, is NOT an upper
/// bound for a non-uniform scale applied after a rotation (`diag(2, 1, 1) * R`), which is why this
/// bound is used. The radius never shrinks the sphere below the true image. For a strongly
/// non-uniform scale the result is a loose sphere: use `transformAabb` instead.
///
/// Errors: `non_finite_input` (input or a result that does not fit in a `float`); `invalid_radius`
/// for a negative radius; `invalid_matrix` for a bottom row other than `(0, 0, 0, 1)`.
[[nodiscard]] auto transformSphere(const Mat4 &matrix, const Sphere &sphere) -> Result<Sphere>;

/// The image of an oriented box under a matrix whose linear part is a UNIFORM scale times a
/// rotation or reflection (the three columns are mutually perpendicular and of equal length within
/// `similarity_tolerance`, relative): the centre is transformed as a point, each axis is the
/// normalised image of the old axis, and each half extent is multiplied by the largest column
/// length, rounded up. The axes of the result are not validated again: they are orthonormal to
/// within the deviation of the input plus about `similarity_tolerance`. NOT guaranteed to contain
/// the exact image: the centre and axes are rounded to nearest and the matrix may deviate from a
/// similarity by `similarity_tolerance`, so the box can miss the image by about
/// `similarity_tolerance` of its extent plus a few `float` ulps. For a guaranteed bound use
/// `transformAabb(matrix, obbToAabb(box))`.
///
/// For any other affine matrix (non-uniform scale, shear) the image of an oriented box is not an
/// oriented box with these axes: use `transformAabb(matrix, obbToAabb(box))`, which is
/// conservative.
///
/// Errors: those of `validate(const Obb &)` (`non_finite_input`, `invalid_extent`, `invalid_axes`;
/// the input must be a valid box); `invalid_axes` also when an axis maps to zero; `invalid_matrix`
/// for a projective bottom row, a degenerate (zero-length column) or non-similarity linear part.
[[nodiscard]] auto transformObb(const Mat4 &matrix, const Obb &box) -> Result<Obb>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_BOUNDS_HPP
