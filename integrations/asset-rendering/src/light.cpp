#include <terreate/integration/asset_rendering/light.hpp>

#include <cmath>
#include <expected>
#include <optional>
#include <string>
#include <utility>

#include <terreate/core/error.hpp>
#include <terreate/rendering/rendering_error.hpp>

namespace terreate::integration::asset_rendering {
namespace {

using rendering::RenderingError;

template <typename Placement>
auto convert(const asset::LightData &light, const Placement &world) -> Result<rendering::Light> {
  const rendering::Vec3 color{light.color[0], light.color[1], light.color[2]};
  switch (light.type) {
  case asset::LightType::directional: {
    auto built = rendering::makeDirectionalLight(world, color, light.intensity);
    if (!built)
      return std::unexpected(std::move(built.error()));
    // Asset checks the range of every kind; a directional light cannot store one.
    if (light.range) {
      if (!std::isfinite(*light.range)) {
        return std::unexpected(Error{make_error_code(RenderingError::non_finite_input),
                                     "asset_rendering::toLight",
                                     "the range of a directional light is NaN or infinite"});
      }
      if (!(*light.range > 0.0F)) {
        return std::unexpected(Error{make_error_code(RenderingError::invalid_light_value),
                                     "asset_rendering::toLight",
                                     "the range of a directional light is not above 0"});
      }
    }
    return rendering::Light{*built};
  }
  case asset::LightType::point: {
    auto built = rendering::makePointLight(world, color, light.intensity, light.range);
    if (!built)
      return std::unexpected(std::move(built.error()));
    return rendering::Light{*built};
  }
  case asset::LightType::spot: {
    auto built = rendering::makeSpotLight(world, color, light.intensity, light.range,
                                          light.inner_cone_angle, light.outer_cone_angle);
    if (!built)
      return std::unexpected(std::move(built.error()));
    return rendering::Light{*built};
  }
  }
  return std::unexpected(Error{make_error_code(RenderingError::invalid_option),
                               "asset_rendering::toLight",
                               "the light type is not directional, point or spot"});
}

} // namespace

auto toLight(const asset::LightData &light, const geometry::Mat4 &world)
    -> Result<rendering::Light> {
  return convert(light, world);
}

auto toLight(const asset::LightData &light, const rendering::Transform &world)
    -> Result<rendering::Light> {
  return convert(light, world);
}

} // namespace terreate::integration::asset_rendering
