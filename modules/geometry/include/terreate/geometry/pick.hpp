#ifndef TERREATE_GEOMETRY_PICK_HPP
#define TERREATE_GEOMETRY_PICK_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <terreate/core/result.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/ray.hpp>
#include <terreate/geometry/shapes.hpp>

namespace terreate::geometry {

/// A viewport in PIXELS with the Vulkan convention: the origin `(x, y)` is the TOP-LEFT corner
/// and `y` grows DOWN, as in `VkViewport` and in window and mouse coordinates of GLFW. Invariant:
/// finite, `width > 0`, `height > 0`.
struct Viewport {
  /// The left edge, in pixels.
  float x;
  /// The top edge, in pixels.
  float y;
  /// The width, in pixels; positive.
  float width;
  /// The height, in pixels; positive.
  float height;
};

/// A point in framebuffer pixels, in the same space as `Viewport`. Integer coordinates are pixel
/// CORNERS: the centre of the pixel in column `i` and row `j` is `(i + 0.5, j + 0.5)`, which is
/// what Vulkan rasterisation samples. A cursor position from the window system is usually
/// fractional and is passed as it is; a caller that picks "the pixel `(i, j)`" passes `i + 0.5`.
struct ScreenPoint {
  /// The horizontal coordinate, to the right.
  float x;
  /// The vertical coordinate, DOWN.
  float y;
};

/// How `screenToRay` reads the matrix. Every field is required (a zero-initialised value is
/// refused with `invalid_option`).
struct UnprojectOptions {
  /// The depth range of the projection inside the matrix; 0 is invalid.
  DepthRange depth;
  /// `true` for a reversed-Z projection (near plane at the larger depth). Same meaning as
  /// `FrustumOptions::reversed_z`.
  bool reversed_z;
  /// `true` when the projection has an INFINITE far plane (no far plane exists, so no far point
  /// can be unprojected): the second point is then taken at the HALF of the depth range
  /// (`z = 0.5` for `zero_to_one`, `z = 0` for `minus_one_to_one`; the point at twice the near
  /// distance in a perspective projection), the ray gets `t_max = +infinity` and `t = 1` is that
  /// half-depth point. `false` for a finite far plane or an orthographic projection. A finite
  /// matrix described with `true` is harmless (the ray just ends at `t = infinity`); an infinite
  /// one described with `false` unprojects the far point at infinity, which is `w = 0` up to
  /// rounding and is reported as `degenerate_ray` or gives a meaningless ray: say what the matrix
  /// is.
  bool infinite_far;
};

/// The ray through a pixel. `inverse_view_proj` is the inverse of `projection * view` (clip from
/// world; Geometry conventions: column vectors, Vulkan clip space). Maths: `ndc_x = 2 * (x -
/// viewport.x) / viewport.width - 1` and `ndc_y = 2 * (y - viewport.y) / viewport.height - 1`
/// WITHOUT a flip (Vulkan clip `y` points down like the screen); `z` at the near depth and at the
/// far depth (`0` and `1` for `zero_to_one`, `-1` and `1` for `minus_one_to_one`, swapped when
/// `reversed_z`); each point is `inverse_view_proj * (ndc_x, ndc_y, z, 1)` in binary64 and
/// divided by its `w`.
///
/// Result: `origin` = the near point (on the near plane), `direction` = far point minus near point,
/// NOT normalised (its length is the distance between the planes along that ray), `t_min = 0`,
/// `t_max = 1` (the far plane; `+infinity` when `options.infinite_far`). So `t = 0` is on the
/// near plane and `t = 1` on the far plane; use `normalizedRay` for distances. A pixel outside
/// the viewport gives a ray that is simply outside the frustum (no clamp). Whether the cursor is
/// a pixel centre is the caller's business, see `ScreenPoint`.
///
/// Errors (`GeometryError`): `invalid_viewport` for a viewport that is not finite or has a size
/// that is not positive; `invalid_option` for `options.depth` outside the enumeration;
/// `non_finite_input` for a NaN or infinite `point` or matrix element; `degenerate_ray` when an
/// unprojected point has `w == 0` or does not fit in a `float`, or the two points coincide.
[[nodiscard]] auto screenToRay(const Viewport &viewport, const ScreenPoint &point,
                               const Mat4 &inverse_view_proj, const UnprojectOptions &options)
    -> Result<Ray>;

/// `screenToRay` for the matrix `projection * view` itself: it is inverted with `invert` (binary64
/// Gauss-Jordan). The inverse costs more than the unprojection; when picking several points per
/// frame invert once and call `screenToRay`. Errors: those of `screenToRay` and `singular_matrix`
/// (or `non_finite_input`) from `invert`.
[[nodiscard]] auto screenToRayFromViewProj(const Viewport &viewport, const ScreenPoint &point,
                                           const Mat4 &view_proj, const UnprojectOptions &options)
    -> Result<Ray>;

/// A target of the coarse picking phase: an opaque application id and the box of the target in
/// WORLD space. Geometry owns no scene: the application builds the list (or keeps one) and
/// updates the boxes (`transformAabb`) when objects move.
struct PickTarget {
  /// The application's own identifier (an entity id, a handle, an index). Never interpreted.
  std::uint64_t id;
  /// The box in the space of the ray; valid (`validate`), not checked by the pick functions.
  Aabb world_aabb;
};

/// The result of the coarse picking phase.
struct PickHit {
  /// The `id` of the target.
  std::uint64_t id;
  /// The position of the target in the span given to the pick function.
  std::size_t index;
  /// The first parameter at which the ray is inside the box, in the units of the ray (`rayAabb`:
  /// `t_min` when the origin is inside). It is a bound on the true hit distance of the contents,
  /// not the distance of a surface point: refine with `rayMesh` when the box is not the shape.
  float t_near;
};

/// The target whose box the ray enters first (smallest `t_near`), or `std::nullopt` when no box is
/// hit or `targets` is empty. Equal `t_near` goes to the smaller INDEX (the order of `targets`).
/// A linear scan in the order of `targets` with `rayAabb`; not validated (a NaN box is a miss).
/// This is the COARSE phase: a box hit is not a surface hit, see `rayMesh` and
/// docs/architecture/geometry.md for the precise phase.
[[nodiscard]] auto pickNearestAabb(const Ray &ray, std::span<const PickTarget> targets) noexcept
    -> std::optional<PickHit>;

/// Every target whose box the ray hits, written to `out_hits` sorted by `(t_near, index)`
/// ascending; returns the number written. CAPACITY RULE (as `cullAabbs`): `out_hits.size()` must
/// be at least `targets.size()`, checked up front whatever the number of hits, else
/// `output_too_small` and nothing is written. Deterministic. Not validated.
[[nodiscard]] auto pickSortedAabbs(const Ray &ray, std::span<const PickTarget> targets,
                                   std::span<PickHit> out_hits) -> Result<std::size_t>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_PICK_HPP
