#ifndef TERREATE_RENDERING_VIEW_HPP
#define TERREATE_RENDERING_VIEW_HPP

#include <terreate/core/result.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/pick.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>

namespace terreate::rendering {

using geometry::DepthRange;
using geometry::Mat4;
using geometry::Vec3;

/// The smallest accepted sine of the angle between the forward direction and the up vector of
/// `lookAt` / `lookTo`: when `|forward x up| <= view_parallel_tolerance * |forward| * |up|` the
/// two are parallel for practical purposes and the view is `degenerate_view` (the "right" axis
/// would be rounding noise).
inline constexpr double view_parallel_tolerance = 1.0e-6;

/// How a projection matrix maps view-space depth to clip-space depth. EVERY field is required:
/// no builder has a default and none guesses it. The same value is what Geometry needs to read
/// the matrix back (`frustumOptions`, `unprojectOptions`), so the caller states it once. Build it
/// with a designated initialiser naming all three fields; the zero value of `depth` is refused
/// (`RenderingError::invalid_option`), so a zero- or value-initialised `ProjectionOptions{}` is
/// invalid and a forgotten `depth` is caught (the two `bool`s of an initialiser that omits them
/// are `false`, which is the C++ rule and cannot be detected).
struct ProjectionOptions {
  /// The clip-space depth range: `zero_to_one` is Vulkan, `minus_one_to_one` is OpenGL (with the
  /// Vulkan `y` flip still applied). Required: 0 is invalid.
  DepthRange depth;
  /// `true` maps the near plane to the LARGER depth (1 at near, 0 at far for `zero_to_one`; 1 at
  /// near, -1 at far for `minus_one_to_one`), the "reversed Z" that spends float precision well.
  bool reversed_z;
  /// `true` for a perspective projection with NO far plane (the far distance is unused). It is
  /// an error (`invalid_option`) for an orthographic projection, which has no infinite form.
  bool infinite_far;
};

/// The `FrustumOptions` that read a matrix built with `options`: `extractFrustum(viewProjection(v),
/// frustumOptions(v.options, true))`. `normalize_planes` is the choice of the caller (see
/// `geometry::FrustumOptions`); it is not a property of the projection.
[[nodiscard]] constexpr auto frustumOptions(const ProjectionOptions &options,
                                            bool normalize_planes) noexcept
    -> geometry::FrustumOptions {
  return {.depth = options.depth,
          .reversed_z = options.reversed_z,
          .normalize_planes = normalize_planes};
}

/// The `UnprojectOptions` that read a matrix built with `options` (`geometry::screenToRay`).
[[nodiscard]] constexpr auto unprojectOptions(const ProjectionOptions &options) noexcept
    -> geometry::UnprojectOptions {
  return {.depth = options.depth,
          .reversed_z = options.reversed_z,
          .infinite_far = options.infinite_far};
}

/// A symmetric perspective projection given by the VERTICAL field of view in RADIANS. The
/// horizontal extent follows from `aspect` (width / height).
struct PerspectiveFov {
  /// The full vertical field of view, radians; strictly between 0 and pi.
  float fov_y;
  /// The width divided by the height of the image; positive.
  float aspect;
  /// The distance of the near plane in front of the camera; positive.
  float near_distance;
  /// The distance of the far plane; greater than `near_distance` and finite. Not read when
  /// `ProjectionOptions::infinite_far` is true.
  float far_distance;
};

/// A symmetric perspective projection given by `tan(fov_y / 2)` directly (the "focal scale":
/// the half height of the image plane at distance 1). Nothing but `+ - * /` is used, so the result
/// is bit-reproducible on every libm.
struct PerspectiveTan {
  /// `tan(fov_y / 2)`: finite and positive.
  float tan_half_fov_y;
  /// The width divided by the height of the image; positive.
  float aspect;
  /// The distance of the near plane in front of the camera; positive.
  float near_distance;
  /// The distance of the far plane; greater than `near_distance` and finite. Not read when
  /// `ProjectionOptions::infinite_far` is true.
  float far_distance;
};

/// An orthographic projection of the box `[left, right] x [bottom, top]` in view-space `x` and
/// `y` (`y` UP in view space, as everywhere in the Geometry conventions) and the depth interval
/// `[near_distance, far_distance]` measured along the viewing direction (view-space `z` of a point
/// at distance `d` is `-d`). The same `y` flip as the perspective matrices is applied, so the
/// image is not upside down in Vulkan clip space.
struct Orthographic {
  /// The left edge in view space.
  float left;
  /// The right edge; greater than `left`.
  float right;
  /// The bottom edge in view space.
  float bottom;
  /// The top edge; greater than `bottom`.
  float top;
  /// The near distance. Unlike a perspective projection it may be zero or negative (a box that
  /// reaches behind the camera).
  float near_distance;
  /// The far distance; greater than `near_distance`.
  float far_distance;
};

/// The view matrix of a camera at `eye` looking along `forward`, with `up` as the approximate
/// up direction. A RIGHT-handed view space looking down -z with +y up: with `f =
/// normalize(forward)`, `r = normalize(f x up)` and `u = r x f`, the ROWS of the rotation part are
/// `r`, `u` and `-f`, and the translation is `(-dot(r, eye), -dot(u, eye), dot(f, eye))`. The
/// bottom row is exactly
/// `(0, 0, 0, 1)`, so `geometry::invertAffine` inverts it. `forward` and `up` need not be unit or
/// orthogonal. Computed in binary64 with `+ - * /` and `sqrt` only and rounded once to `float`.
///
/// Errors: `non_finite_input` for a NaN or infinite component; `degenerate_view` when `forward`
/// is zero, when `up` is zero or parallel to `forward` within `view_parallel_tolerance`, or when
/// a result does not fit in a `float`.
[[nodiscard]] auto lookTo(const Vec3 &eye, const Vec3 &forward, const Vec3 &up) -> Result<Mat4>;

/// `lookTo(eye, target - eye, up)`; the difference is formed in binary64. `eye == target` is
/// `degenerate_view`.
[[nodiscard]] auto lookAt(const Vec3 &eye, const Vec3 &target, const Vec3 &up) -> Result<Mat4>;

/// A perspective projection from the vertical field of view in radians. The tangent is
/// `std::tan(0.5 * fov_y)` evaluated in binary64 (so the matrix depends on the libm in use, in
/// the last bit; tests compare it with a tolerance) and is then used like `PerspectiveTan` uses
/// its value without an intermediate rounding to `float`. For a bit-reproducible matrix use
/// `perspectiveTan`.
///
/// The matrix is `clip = P * p` with `w = -z_view`, the `y` axis flipped for Vulkan (`P[5] < 0`),
/// column-major. With `t` the tangent, `n` and `f` the distances: `P[0] = 1 / (t * aspect)`,
/// `P[5] = -1 / t`, `P[11] = -1`, `P[15] = 0` and `P[10] = a`, `P[14] = b` with (`z_clip = a *
/// z_view + b`):
///
/// | depth, reversed, far | `a` | `b` |
/// | --- | --- | --- |
/// | `zero_to_one`, standard, finite | `f / (n - f)` | `(n * f) / (n - f)` |
/// | `zero_to_one`, reversed, finite | `n / (f - n)` | `(n * f) / (f - n)` |
/// | `zero_to_one`, standard, infinite | `-1` | `-n` |
/// | `zero_to_one`, reversed, infinite | `0` | `n` |
/// | `minus_one_to_one`, standard, finite | `-(f + n) / (f - n)` | `((-2 * f) * n) / (f - n)` |
/// | `minus_one_to_one`, reversed, finite | `(f + n) / (f - n)` | `-(((-2 * f) * n) / (f - n))` |
/// | `minus_one_to_one`, standard, infinite | `-1` | `-2 * n` |
/// | `minus_one_to_one`, reversed, infinite | `1` | `2 * n` |
///
/// Errors: `invalid_option` for an unnamed `options.depth`; `invalid_projection` when `fov_y` is
/// not strictly between 0 and pi, `aspect` or `near_distance` is not positive, a finite far plane
/// is not finite or not greater than `near_distance`, a parameter is NaN or infinite, or an
/// element of the matrix does not fit in a `float`.
[[nodiscard]] auto perspectiveFov(const PerspectiveFov &parameters,
                                  const ProjectionOptions &options) -> Result<Mat4>;

/// The same matrix from `tan(fov_y / 2)` given directly; only `+ - * /`, bit-reproducible. The
/// table of `perspectiveFov` applies with `t = tan_half_fov_y`. Errors as `perspectiveFov`, with
/// `invalid_projection` for a `tan_half_fov_y` that is not finite and positive.
[[nodiscard]] auto perspectiveTan(const PerspectiveTan &parameters,
                                  const ProjectionOptions &options) -> Result<Mat4>;

/// An orthographic projection (column-major, `w = 1`, `y` flipped for Vulkan):
/// `P[0] = 2 / (r - l)`, `P[5] = -2 / (t - b)`, `P[12] = -(r + l) / (r - l)`, `P[13] = (t + b) /
/// (t - b)`, `P[15] = 1`, and `P[10] = a`, `P[14] = b` with, for `zero_to_one`: `a = -1 / (f - n)`,
/// `b = -n / (f - n)` (reversed: `a = 1 / (f - n)`, `b = f / (f - n)`); for `minus_one_to_one`:
/// `a = -2 / (f - n)`, `b = -(f + n) / (f - n)` (reversed: both negated). Binary64, one rounding.
///
/// Errors: `invalid_option` for an unnamed `options.depth` or `options.infinite_far == true`
/// (an orthographic projection has no infinite form); `invalid_projection` for a NaN or infinite
/// parameter, `right <= left`, `top <= bottom`, `far_distance <= near_distance`, or an element
/// that does not fit in a `float`.
[[nodiscard]] auto orthographic(const Orthographic &parameters, const ProjectionOptions &options)
    -> Result<Mat4>;

/// A camera's view and projection matrices with the options that describe the projection. Plain,
/// inspectable data: it is the whole of the camera state that culling and picking need, so the
/// same value feeds `geometry::extractFrustum` (through `viewProjection` and `frustumOptions`) and
/// `geometry::screenToRay` (through `inverseViewProjection` and `unprojectOptions`) without
/// restating the depth range, reversed Z or infinite far plane. Rendering keeps no state: the
/// caller owns the value and rebuilds it when the camera moves.
struct View {
  /// World to view (affine; see `lookAt`).
  Mat4 view;
  /// View to clip (see the projection builders).
  Mat4 projection;
  /// How `projection` maps depth. Must describe `projection` truthfully.
  ProjectionOptions options;
};

/// Builds a `View` after checking that both matrices are finite (`non_finite_input`), that `view`
/// is affine within `geometry::affine_row_tolerance` (`invalid_matrix`) and that `options.depth` is
/// a named value (`invalid_option`). It cannot check that `options` matches `projection`: pass the
/// options the projection was built with.
[[nodiscard]] auto makeView(const Mat4 &view, const Mat4 &projection,
                            const ProjectionOptions &options) -> Result<View>;

/// `projection * view`: world to clip, `clip = P * V * p`. Multiply by a model matrix on the right
/// (`geometry::multiply`) for model-space clip coordinates. HOT PATH: no validation.
[[nodiscard]] auto viewProjection(const View &view) noexcept -> Mat4;

/// The inverse of `viewProjection(view)` (`geometry::invert`), the matrix `geometry::screenToRay`
/// takes. The errors are Geometry's, passed through unchanged: `GeometryError::non_finite_input`
/// and `GeometryError::singular_matrix`.
[[nodiscard]] auto inverseViewProjection(const View &view) -> Result<Mat4>;

} // namespace terreate::rendering

#endif // TERREATE_RENDERING_VIEW_HPP
