#include <terreate/rendering/rendering_error.hpp>

#include <string>

namespace terreate::rendering {
namespace {

class RenderingErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.rendering"; }
  std::string message(int value) const override {
    switch (static_cast<RenderingError>(value)) {
    case RenderingError::non_finite_input:
      return "an input component is NaN or infinite";
    case RenderingError::invalid_rotation:
      return "the rotation quaternion is not of unit length within the tolerance";
    case RenderingError::singular_matrix:
      return "the matrix is singular";
    case RenderingError::degenerate_view:
      return "the view has no usable direction";
    case RenderingError::invalid_projection:
      return "a projection parameter is out of range";
    case RenderingError::invalid_option:
      return "an argument selecting a mode is invalid";
    case RenderingError::invalid_matrix:
      return "the matrix is not of the accepted class";
    case RenderingError::invalid_light_value:
      return "a light value is out of range";
    case RenderingError::invalid_light_direction:
      return "a light direction is not usable";
    case RenderingError::index_out_of_range:
      return "an index is outside the array it refers to";
    case RenderingError::invalid_material_value:
      return "a material value is out of range";
    case RenderingError::invalid_texture_slot:
      return "a texture slot does not fit its place in the material";
    }
    return "unknown rendering error";
  }
};

} // namespace

auto rendering_error_category() noexcept -> const std::error_category & {
  static const RenderingErrorCategory category;
  return category;
}

auto make_error_code(RenderingError error) noexcept -> std::error_code {
  return {static_cast<int>(error), rendering_error_category()};
}

} // namespace terreate::rendering
