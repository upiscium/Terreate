#ifndef TERREATE_RENDERING_DEPTH_SORT_HPP
#define TERREATE_RENDERING_DEPTH_SORT_HPP

#include <cstddef>
#include <cstdint>
#include <span>

#include <terreate/core/result.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/view.hpp>

/// Sort keys and a stable sort for the DRAW ORDER of see-through (and opaque) objects (#287). CPU
/// only, no GPU object, no state, no scene: the application owns the objects, their bounds and the
/// draw order; these functions only compute a number per object and reorder an index array the
/// application gives them.
///
/// ```
/// std::vector<float> depth(objects.size());
/// for (i ...) depth[i] = rendering::viewDepth(view, objects[i].world_bounds);
/// std::vector<std::uint32_t> order = <the indices of the visible transparent objects>;
/// rendering::sortByDepth(order, depth, rendering::DepthSortOrder::back_to_front);
/// for (auto i : order) draw(objects[i]);
/// ```
///
/// What "depth" is: the VIEW-SPACE depth of a point, its distance in FRONT of the camera measured
/// along the viewing direction. The view space of Rendering is right-handed and looks down -z, so
/// the depth is `-z_view`: positive in front of the camera, 0 on the camera's plane, negative
/// behind it, larger = farther. It does not depend on the projection at all: a perspective, an
/// orthographic, a reversed-Z or an infinite-far `View` of the same `view` matrix give the same
/// depth, and sorting by it orders objects exactly as the (monotone) clip-space depth does for
/// every `ProjectionOptions` (for reversed Z the clip depth runs the other way; the view depth is
/// the convention-free key). It is the distance along the camera's forward axis, NOT the
/// Euclidean distance to the eye: for an object at the edge of the picture the two differ, and
/// the planar one is what a depth test compares.
namespace terreate::rendering {

/// The direction of a depth sort. REQUIRED: there is no default and 0 is invalid
/// (`RenderingError::invalid_option`).
enum class DepthSortOrder : std::uint8_t {
  /// Farthest first (larger depth first). For see-through (alpha-blended) objects: the nearer
  /// surface must be blended over the farther one.
  back_to_front = 1,
  /// Nearest first (smaller depth first). For opaque objects: the depth test then rejects the
  /// hidden fragments early.
  front_to_back,
};

/// The view-space depth (see above) of `point`, a world-space point, for `view.view`:
/// `-(row 2 of the view matrix) * (point, 1)`, in binary64 and rounded once to `float`. HOT PATH:
/// no validation; the bottom row of `view.view` is not read (a view matrix is affine, which
/// `makeView` checks). `view.projection` and `view.options` are not read.
///
/// Degenerate input is NOT an error and has a defined result: a NaN component of `point` or of
/// the view matrix gives NaN; an infinite coordinate gives +-infinity, or NaN when it meets a zero
/// entry of the view matrix row (0 * infinity) or infinities cancel; a result beyond the range of
/// `float` becomes +-infinity. `sortByDepth` places NaN keys last; check with `std::isnan` when the
/// application wants to drop such an object.
[[nodiscard]] auto viewDepth(const View &view, const geometry::Vec3 &point) noexcept -> float;

/// The view-space depth of the CENTRE of `box`, `(min + max) / 2` formed in binary64 (so a box
/// from -3e38 to 3e38 has the centre 0, not infinity). Only the centre is used, not the extent: a
/// large box and a small one with the same centre have the same key. Same degenerate-input rules
/// as the point overload (a box with a NaN corner gives NaN).
[[nodiscard]] auto viewDepth(const View &view, const geometry::Aabb &box) noexcept -> float;

/// The view-space depth of the CENTRE of `sphere`; the radius is not used. Same rules as above.
[[nodiscard]] auto viewDepth(const View &view, const geometry::Sphere &sphere) noexcept -> float;

/// Reorders `indices`, an array the application provides (for example the indices of the visible
/// transparent objects after culling), so that `depth[indices[0]]`, `depth[indices[1]]`, ... run
/// in `order`: for `back_to_front` from the largest depth to the smallest, for `front_to_back`
/// from the smallest to the largest. `depth[i]` is the key of object `i` (`viewDepth`, or any
/// number the application computed). The sort is STABLE: entries with equal keys (`-0` equals
/// `+0`) keep their order from before the call, so the result is deterministic and the
/// application controls ties by ordering the array first (for example by an object id). Infinite
/// keys are ordinary values. `indices` may name an element more than once and need not name every
/// element of `depth`; the elements of `depth` are never changed.
///
/// NaN keys cannot be ordered: the entries whose key is NaN are moved to the END, in both orders,
/// keeping their relative order, and the number of them is returned (0 for a clean array), so
/// that the application can notice a broken transform without a failed frame.
///
/// Errors, checked BEFORE anything is changed (`indices` is untouched on error):
/// `index_out_of_range` when an index is not below `depth.size()`; `invalid_option` when `order`
/// is not an enumerator. An empty `indices` is valid and returns 0. May allocate a temporary
/// buffer (a stable sort needs one); with none available it still sorts, in place and slower.
/// `indices` and `depth` must not overlap.
[[nodiscard]] auto sortByDepth(std::span<std::uint32_t> indices, std::span<const float> depth,
                               DepthSortOrder order) -> Result<std::size_t>;

} // namespace terreate::rendering

#endif // TERREATE_RENDERING_DEPTH_SORT_HPP
