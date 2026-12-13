#include <terreate/rendering/light.hpp>

#include <array>
#include <cmath>
#include <expected>
#include <string>

#include <terreate/geometry/matrix_ops.hpp>

#include "make_error.hpp"

namespace terreate::rendering {
namespace {

using detail::makeError;

bool finite(const Vec3 &v) { return geometry::isFinite(v); }

bool finite(const std::optional<float> &v) { return !v || geometry::isFinite(*v); }

bool inUnit(float v) { return v >= 0.0F && v <= 1.0F; }

bool colorInUnit(const Vec3 &c) { return inUnit(c[0]) && inUnit(c[1]) && inUnit(c[2]); }

// | |d| - 1 | <= tolerance, with the binary64 sqrt of the sum of squares (finite input).
bool unitLength(const Vec3 &d) {
  const double sum = (static_cast<double>(d[0]) * static_cast<double>(d[0]) +
                      static_cast<double>(d[1]) * static_cast<double>(d[1])) +
                     static_cast<double>(d[2]) * static_cast<double>(d[2]);
  return std::fabs(std::sqrt(sum) - 1.0) <= light_direction_tolerance;
}

Result<void> nonFinite(const char *operation, const char *what) {
  return std::unexpected(makeError(RenderingError::non_finite_input, operation,
                                   std::string(what) + " is NaN or infinite"));
}

Result<void> badValue(const char *operation, const char *what) {
  return std::unexpected(makeError(RenderingError::invalid_light_value, operation,
                                   std::string(what) + " is out of range"));
}

Result<void> badDirection(const char *operation) {
  return std::unexpected(makeError(RenderingError::invalid_light_direction, operation,
                                   "the direction is not of unit length within the tolerance"));
}

// The members shared by every kind: finiteness, then range.
Result<void> checkFinite(const Vec3 &color, float intensity, const std::optional<float> &range,
                         const char *operation) {
  if (!finite(color))
    return nonFinite(operation, "the color");
  if (!geometry::isFinite(intensity))
    return nonFinite(operation, "the intensity");
  if (!finite(range))
    return nonFinite(operation, "the range");
  return {};
}

Result<void> checkRanges(const Vec3 &color, float intensity, const std::optional<float> &range,
                         const char *operation) {
  if (!colorInUnit(color))
    return badValue(operation, "the color");
  if (!(intensity >= 0.0F))
    return badValue(operation, "the intensity");
  if (range && !(*range > 0.0F))
    return badValue(operation, "the range");
  return {};
}

} // namespace

auto validate(const DirectionalLight &light) -> Result<void> {
  constexpr const char *operation = "rendering::validate(DirectionalLight)";
  if (auto r = checkFinite(light.color, light.intensity, std::nullopt, operation); !r)
    return r;
  if (!finite(light.direction))
    return nonFinite(operation, "the direction");
  if (auto r = checkRanges(light.color, light.intensity, std::nullopt, operation); !r)
    return r;
  if (!unitLength(light.direction))
    return badDirection(operation);
  return {};
}

auto validate(const PointLight &light) -> Result<void> {
  constexpr const char *operation = "rendering::validate(PointLight)";
  if (auto r = checkFinite(light.color, light.intensity, light.range, operation); !r)
    return r;
  if (!finite(light.position))
    return nonFinite(operation, "the position");
  return checkRanges(light.color, light.intensity, light.range, operation);
}

auto validate(const SpotLight &light) -> Result<void> {
  constexpr const char *operation = "rendering::validate(SpotLight)";
  if (auto r = checkFinite(light.color, light.intensity, light.range, operation); !r)
    return r;
  if (!finite(light.position))
    return nonFinite(operation, "the position");
  if (!finite(light.direction))
    return nonFinite(operation, "the direction");
  if (!geometry::isFinite(light.inner_cone_angle) || !geometry::isFinite(light.outer_cone_angle)) {
    return nonFinite(operation, "a cone angle");
  }
  if (auto r = checkRanges(light.color, light.intensity, light.range, operation); !r)
    return r;
  // The rule of Asset's validation: 0 <= inner < outer <= pi / 2.
  if (light.inner_cone_angle < 0.0F || !(light.outer_cone_angle > light.inner_cone_angle) ||
      light.outer_cone_angle > light_max_cone_angle) {
    return badValue(operation, "the cone angles");
  }
  if (!unitLength(light.direction))
    return badDirection(operation);
  return {};
}

auto validate(const Light &light) -> Result<void> {
  return std::visit([](const auto &concrete) { return validate(concrete); }, light);
}

auto lightPosition(const Mat4 &world) noexcept -> Vec3 { return {world[12], world[13], world[14]}; }

auto lightDirection(const Mat4 &world) -> Result<Vec3> {
  constexpr const char *operation = "rendering::lightDirection";
  const Vec3 column{world[8], world[9], world[10]};
  if (!finite(column)) {
    return std::unexpected(makeError(RenderingError::non_finite_input, operation,
                                     "the third matrix column is NaN or infinite"));
  }
  if (column[0] == 0.0F && column[1] == 0.0F && column[2] == 0.0F) {
    return std::unexpected(makeError(RenderingError::invalid_light_direction, operation,
                                     "the third matrix column is zero: no direction"));
  }
  // -Z of the node: the negated column. normalize cannot fail on a finite non-zero vector.
  auto unit = geometry::normalize({0.0F - column[0], 0.0F - column[1], 0.0F - column[2]});
  if (!unit) {
    return std::unexpected(makeError(RenderingError::invalid_light_direction, operation,
                                     "the third matrix column cannot be normalised"));
  }
  return *unit;
}

namespace {

Result<void> checkPlacement(const Mat4 &world, bool reads_position, bool reads_direction,
                            const char *operation) {
  if (reads_position && !finite(lightPosition(world))) {
    return nonFinite(operation, "the translation");
  }
  if (reads_direction) {
    const Vec3 column{world[8], world[9], world[10]};
    if (!finite(column))
      return nonFinite(operation, "the third matrix column");
  }
  if (!geometry::isAffine(world)) {
    return std::unexpected(
        makeError(RenderingError::invalid_matrix, operation, "the world matrix is not affine"));
  }
  return {};
}

// The part of a Transform a light kind uses (the same parts its Mat4 path reads): the translation
// (elements 12 to 14) for a position, the rotation and the z scale (the third column) for a
// direction. The unused parts are replaced by the identity values, so that validate(Transform) sees
// only what the kind uses: a NaN in an unused part is not seen, as with a Mat4.
Transform usedParts(const Transform &world, bool reads_position, bool reads_direction) {
  Transform used;
  if (reads_position)
    used.translation = world.translation;
  if (reads_direction) {
    used.rotation = world.rotation;
    used.scale[2] = world.scale[2];
  }
  return used;
}

} // namespace

auto makeDirectionalLight(const Mat4 &world, const Vec3 &color, float intensity)
    -> Result<DirectionalLight> {
  constexpr const char *operation = "rendering::makeDirectionalLight";
  if (auto r = checkPlacement(world, false, true, operation); !r)
    return std::unexpected(r.error());
  auto direction = lightDirection(world);
  if (!direction)
    return std::unexpected(direction.error());
  DirectionalLight light{color, intensity, *direction};
  if (auto r = validate(light); !r)
    return std::unexpected(r.error());
  return light;
}

auto makeDirectionalLight(const Transform &world, const Vec3 &color, float intensity)
    -> Result<DirectionalLight> {
  if (auto r = validate(usedParts(world, false, true)); !r)
    return std::unexpected(r.error());
  return makeDirectionalLight(toMatrix(usedParts(world, false, true)), color, intensity);
}

auto makePointLight(const Mat4 &world, const Vec3 &color, float intensity,
                    std::optional<float> range) -> Result<PointLight> {
  constexpr const char *operation = "rendering::makePointLight";
  if (auto r = checkPlacement(world, true, false, operation); !r)
    return std::unexpected(r.error());
  PointLight light{color, intensity, range, lightPosition(world)};
  if (auto r = validate(light); !r)
    return std::unexpected(r.error());
  return light;
}

auto makePointLight(const Transform &world, const Vec3 &color, float intensity,
                    std::optional<float> range) -> Result<PointLight> {
  if (auto r = validate(usedParts(world, true, false)); !r)
    return std::unexpected(r.error());
  return makePointLight(toMatrix(usedParts(world, true, false)), color, intensity, range);
}

auto makeSpotLight(const Mat4 &world, const Vec3 &color, float intensity,
                   std::optional<float> range, float inner_cone_angle, float outer_cone_angle)
    -> Result<SpotLight> {
  constexpr const char *operation = "rendering::makeSpotLight";
  if (auto r = checkPlacement(world, true, true, operation); !r)
    return std::unexpected(r.error());
  auto direction = lightDirection(world);
  if (!direction)
    return std::unexpected(direction.error());
  SpotLight light{color,      intensity,        range,           lightPosition(world),
                  *direction, inner_cone_angle, outer_cone_angle};
  if (auto r = validate(light); !r)
    return std::unexpected(r.error());
  return light;
}

auto makeSpotLight(const Transform &world, const Vec3 &color, float intensity,
                   std::optional<float> range, float inner_cone_angle, float outer_cone_angle)
    -> Result<SpotLight> {
  if (auto r = validate(usedParts(world, true, true)); !r)
    return std::unexpected(r.error());
  return makeSpotLight(toMatrix(usedParts(world, true, true)), color, intensity, range,
                       inner_cone_angle, outer_cone_angle);
}

} // namespace terreate::rendering
