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
  /// A light value is out of range (`validate` of a light, the light builders): a colour component
  /// outside 0..1, a negative intensity, a range that is not above 0, or cone angles that do not
  /// satisfy `0 <= inner < outer <= pi / 2`.
  invalid_light_value,
  /// A light direction is unusable: not of unit length within `light_direction_tolerance`, or a
  /// placement matrix whose third column is zero so there is no direction to derive.
  invalid_light_direction,
  /// An index handed to a draw-order function (`sortByDepth`) does not name an element of the
  /// depth array.
  index_out_of_range,
  /// A material value is out of range (`validate` of a `Material`, #289): a factor outside 0..1
  /// where glTF says so, or a negative emissive strength or alpha cutoff.
  invalid_material_value,
  /// A texture slot does not fit its place (#289): its colour-space role is not the role of the
  /// material member that holds it.
  invalid_texture_slot,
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
