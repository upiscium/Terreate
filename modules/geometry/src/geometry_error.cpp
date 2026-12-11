#include <terreate/geometry/geometry_error.hpp>

#include <string>

namespace terreate::geometry {
namespace {

class GeometryErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.geometry"; }
  std::string message(int value) const override {
    if (value < 1 || value > 14) {
      return "unknown geometry error";
    }
    switch (static_cast<GeometryError>(value)) {
    case GeometryError::non_finite_input:
      return "an input component is NaN or infinite";
    case GeometryError::invalid_extent:
      return "an extent is inverted or negative";
    case GeometryError::invalid_radius:
      return "the radius is negative";
    case GeometryError::invalid_axes:
      return "the axes are not orthonormal within the tolerance";
    case GeometryError::invalid_plane:
      return "the plane normal is zero or not unit length";
    case GeometryError::zero_length_vector:
      return "the vector has length zero";
    case GeometryError::singular_matrix:
      return "the matrix is singular";
    case GeometryError::index_out_of_range:
      return "an index is out of range";
    case GeometryError::invalid_matrix:
      return "the matrix is not of the accepted class";
    case GeometryError::invalid_option:
      return "an argument selecting a layout or mode is invalid";
    case GeometryError::output_too_small:
      return "an output span is too small";
    case GeometryError::degenerate_frustum:
      return "the matrix does not describe a frustum";
    case GeometryError::degenerate_ray:
      return "the ray has no usable direction or parameter range";
    case GeometryError::invalid_viewport:
      return "the viewport has a non-positive or non-finite size";
    }
    return "unknown geometry error";
  }
};

} // namespace

auto geometry_error_category() noexcept -> const std::error_category & {
  static const GeometryErrorCategory category;
  return category;
}

auto make_error_code(GeometryError error) noexcept -> std::error_code {
  return {static_cast<int>(error), geometry_error_category()};
}

} // namespace terreate::geometry
