#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>

#include <cmath>
#include <new>
#include <string>
#include <utility>

namespace terreate::integration::rendering_graphics {
namespace {

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(rendering::RenderingError error, const char *operation,
                     const std::string &detail) {
  try {
    return terreate::Error{rendering::make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{rendering::make_error_code(error)};
  }
}

} // namespace

auto meshPushConstants(const geometry::Mat4 &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshPushConstants> {
  constexpr const char *operation = "meshPushConstants";
  if (!geometry::isFinite(model))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "model has a NaN or infinity"));
  for (const float component : base_color) {
    if (!std::isfinite(component))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "base_color has a NaN or infinity"));
  }
  const auto normal = rendering::normalMatrix(model);
  if (!normal)
    return std::unexpected(normal.error());
  MeshPushConstants constants;
  constants.model = model;
  for (std::size_t column = 0; column < 3; ++column) {
    for (std::size_t row = 0; row < 3; ++row)
      constants.normal[(column * 4) + row] = (*normal)[(column * 3) + row];
    constants.normal[(column * 4) + 3] = 0.0F;
  }
  constants.base_color = base_color;
  return constants;
}

auto meshPushConstants(const rendering::Transform &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshPushConstants> {
  if (const auto valid = rendering::validate(model); !valid)
    return std::unexpected(valid.error());
  return meshPushConstants(rendering::toMatrix(model), base_color);
}

auto meshFrameUniforms(const rendering::View &view, const rendering::DirectionalLight &light,
                       const geometry::Vec3 &ambient) -> terreate::Result<MeshFrameUniforms> {
  constexpr const char *operation = "meshFrameUniforms";
  if (!geometry::isFinite(view.view) || !geometry::isFinite(view.projection))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "the view or projection matrix has a NaN or infinity"));
  for (const float component : ambient) {
    if (!std::isfinite(component))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "ambient has a NaN or infinity"));
    if (component < 0.0F)
      return std::unexpected(fail(rendering::RenderingError::invalid_light_value, operation,
                                  "ambient has a negative component"));
  }
  if (const auto valid = rendering::validate(light); !valid)
    return std::unexpected(valid.error());
  MeshFrameUniforms uniforms;
  uniforms.view_projection = rendering::viewProjection(view);
  uniforms.light_direction = {light.direction[0], light.direction[1], light.direction[2], 0.0F};
  uniforms.light_color = {light.color[0], light.color[1], light.color[2], light.intensity};
  uniforms.ambient = {ambient[0], ambient[1], ambient[2], 0.0F};
  return uniforms;
}

} // namespace terreate::integration::rendering_graphics
