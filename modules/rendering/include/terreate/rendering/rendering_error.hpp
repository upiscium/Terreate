#ifndef TERREATE_RENDERING_RENDERING_ERROR_HPP
#define TERREATE_RENDERING_RENDERING_ERROR_HPP

#include <cstdint>
#include <system_error>

namespace terreate::rendering {

/// The failures that the validating and building functions of Rendering report (#286). The
/// per-object functions that are called every frame (`toMatrix`, `compose`, `viewProjection`)
/// never validate and never return these. Values start at 1; new values are appended at the END
/// (never reorder, never reuse a value), so that later parts can extend the enumeration.
enum class RenderingError : std::uint8_t {
  /// A component of an input is NaN or infinite.
  non_finite_input = 1,
  /// A rotation quaternion is not within `quaternion_length_tolerance` of unit length
  /// (including the zero quaternion).
  invalid_rotation,
  /// A matrix cannot be inverted (`normalMatrix`): the upper-left 3x3 is singular under the
  /// documented rule, or the result does not fit in a `float`.
  singular_matrix,
  /// A view matrix cannot be built (`lookAt`, `lookTo`): the eye coincides with the target (or
  /// the forward direction is zero), the up vector is zero or parallel to the forward direction,
  /// or a result does not fit in a `float`.
  degenerate_view,
  /// A projection cannot be built (`perspectiveFov`, `perspectiveTan`, `orthographic`): a
  /// parameter is outside its documented range (field of view, aspect, near, far, an empty
  /// extent), or a result does not fit in a `float`.
  invalid_projection,
  /// An argument that selects a mode is invalid: a `DepthRange` that is not a named value, or an
  /// infinite far plane requested for an orthographic projection.
  invalid_option,
  /// A matrix is not of the class the function accepts: a view matrix whose bottom row is not
  /// `(0, 0, 0, 1)` within `geometry::affine_row_tolerance` (`makeView`).
  invalid_matrix,
};

/// The category of RenderingError codes (name "terreate.rendering").
[[nodiscard]] auto rendering_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a RenderingError.
[[nodiscard]] auto make_error_code(RenderingError error) noexcept -> std::error_code;

} // namespace terreate::rendering

namespace std {
/// Lets RenderingError convert to std::error_code.
template <> struct is_error_code_enum<terreate::rendering::RenderingError> : true_type {};
} // namespace std

#endif // TERREATE_RENDERING_RENDERING_ERROR_HPP
