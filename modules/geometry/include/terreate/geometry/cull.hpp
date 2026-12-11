#ifndef TERREATE_GEOMETRY_CULL_HPP
#define TERREATE_GEOMETRY_CULL_HPP

#include <cstddef>
#include <cstdint>
#include <span>

#include <terreate/core/result.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/intersection.hpp>
#include <terreate/geometry/shapes.hpp>

namespace terreate::geometry {

// BATCH CULLING CONTRACT (shared by the functions below).
//
// - A linear scan, in input order, on the calling thread: Geometry starts no thread and keeps no
//   state. To use several threads, split the input with the `(first, count)` overloads and call
//   them from the application's own tasks, each with its own output span; the indices written are
//   always positions in the WHOLE input span, so the results of consecutive ranges concatenate to
//   the result of the full range.
// - The visible list holds the indices of the boxes whose classification is not `outside`
//   (`intersecting` and `inside`), ascending, in input order. Deterministic.
// - CAPACITY RULE: `out_visible.size()` (or `out_results.size()`) must be at least the number of
//   boxes examined (`count`; the whole span for the overloads without a range), checked up
//   front in O(1): otherwise `output_too_small` and nothing is written. The rule does not depend
//   on how many boxes turn out visible, so a caller sizes the buffer once.
// - An element that is not finite (NaN) classifies as `intersecting`, hence VISIBLE: conservative
// by
//   design; the batch functions do not validate their input.
// - Indices are `std::uint32_t`: a range whose last index does not fit is `index_out_of_range`.
//
// Errors (`GeometryError`): `index_out_of_range` for a range outside the input span or an index
// above 2^32 - 1; `output_too_small` as above.

/// Writes the indices of the boxes of `aabbs` that are not `outside` `frustum` into `out_visible`
/// and returns how many were written. See the contract above.
[[nodiscard]] auto cullAabbs(const Frustum &frustum, std::span<const Aabb> aabbs,
                             std::span<std::uint32_t> out_visible) -> Result<std::size_t>;

/// As `cullAabbs` for the boxes `[first, first + count)` of `aabbs`; the indices written are
/// positions in `aabbs` (they start at `first`).
[[nodiscard]] auto cullAabbs(const Frustum &frustum, std::span<const Aabb> aabbs, std::size_t first,
                             std::size_t count, std::span<std::uint32_t> out_visible)
    -> Result<std::size_t>;

/// Writes the tri-state of every box of `aabbs` into `out_results` (`out_results[i]` for box `i`).
/// `out_results.size()` must be at least `aabbs.size()`.
[[nodiscard]] auto classifyAabbs(const Frustum &frustum, std::span<const Aabb> aabbs,
                                 std::span<Intersection> out_results) -> Result<void>;

/// As `classifyAabbs` for `[first, first + count)`: `out_results[k]` is the result of box
/// `first + k`; `out_results.size()` must be at least `count`.
[[nodiscard]] auto classifyAabbs(const Frustum &frustum, std::span<const Aabb> aabbs,
                                 std::size_t first, std::size_t count,
                                 std::span<Intersection> out_results) -> Result<void>;

/// As `cullAabbs` for spheres (`classify(const Frustum &, const Sphere &)`).
[[nodiscard]] auto cullSpheres(const Frustum &frustum, std::span<const Sphere> spheres,
                               std::span<std::uint32_t> out_visible) -> Result<std::size_t>;

/// As `cullAabbs` with a range, for spheres.
[[nodiscard]] auto cullSpheres(const Frustum &frustum, std::span<const Sphere> spheres,
                               std::size_t first, std::size_t count,
                               std::span<std::uint32_t> out_visible) -> Result<std::size_t>;

/// As `classifyAabbs` for spheres.
[[nodiscard]] auto classifySpheres(const Frustum &frustum, std::span<const Sphere> spheres,
                                   std::span<Intersection> out_results) -> Result<void>;

/// As `classifyAabbs` with a range, for spheres.
[[nodiscard]] auto classifySpheres(const Frustum &frustum, std::span<const Sphere> spheres,
                                   std::size_t first, std::size_t count,
                                   std::span<Intersection> out_results) -> Result<void>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_CULL_HPP
