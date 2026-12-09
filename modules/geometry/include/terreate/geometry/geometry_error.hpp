#ifndef TERREATE_GEOMETRY_GEOMETRY_ERROR_HPP
#define TERREATE_GEOMETRY_GEOMETRY_ERROR_HPP

#include <cstdint>
#include <system_error>

namespace terreate::geometry {

/// The failures that the validating functions of Geometry report (#326, #327). Hot-path
/// functions (the culling and picking tests of the later parts) never validate and never return
/// these: a caller validates a value once, when it builds it, with `validate` or a `make*`
/// factory. Values start at 1; new values are appended at the END (never reorder, never reuse a
/// value), so that later parts can extend the enumeration one after the other.
enum class GeometryError : std::uint8_t {
  /// A component of an input is NaN or infinite.
  non_finite_input = 1,
  /// An extent is invalid: a box whose minimum is above its maximum on some axis, or a
  /// negative half extent.
  invalid_extent,
  /// A sphere radius is negative.
  invalid_radius,
  /// The axes of an oriented box are not orthonormal within `orthonormal_tolerance`.
  invalid_axes,
  /// A plane normal is zero, or not unit length within `unit_normal_tolerance` (`validate`).
  invalid_plane,
  /// A vector that must have a direction has length zero.
  zero_length_vector,
  /// A matrix cannot be inverted: a pivot is zero or below the documented relative threshold
  /// (`invert`, `invertAffine`), or the inverse does not fit in a `float`.
  singular_matrix,
  /// A vertex index is not below the vertex count, or an index range lies outside the index span
  /// (`computeAabb`).
  index_out_of_range,
  /// A matrix is not of the class the function accepts: a projective bottom row where an affine
  /// matrix is required, or a linear part that is not a uniform scale times a rotation
  /// (`transformObb`).
  invalid_matrix,
  /// An argument that selects a layout or a mode is invalid: a position stride below 3 floats, or a
  /// position span whose size is not a multiple of the stride.
  invalid_option,
};

/// The category of GeometryError codes (name "terreate.geometry").
[[nodiscard]] auto geometry_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a GeometryError.
[[nodiscard]] auto make_error_code(GeometryError error) noexcept -> std::error_code;

} // namespace terreate::geometry

namespace std {
/// Lets GeometryError convert to std::error_code.
template <> struct is_error_code_enum<terreate::geometry::GeometryError> : true_type {};
} // namespace std

#endif // TERREATE_GEOMETRY_GEOMETRY_ERROR_HPP
