#ifndef TERREATE_RENDERING_LIGHT_HPP
#define TERREATE_RENDERING_LIGHT_HPP

#include <optional>
#include <variant>

#include <terreate/core/result.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>

namespace terreate::rendering {

/// Punctual lights of glTF `KHR_lights_punctual` as CPU-side values (#286 part 2). The units are
/// glTF's and Asset's `LightData`: a directional light's `intensity` is in lux, a point or spot
/// light's in candela, and `color` is linear RGB. A light holds its position and direction
/// EXPLICITLY in world space (no node reference, no matrix): `DirectionalLight` has a direction
/// only, `PointLight` a position only, `SpotLight` both, so a property that a kind does not have
/// cannot be stored. There is no GPU layout, no attenuation function, no shading and no shadow
/// here; the numbers are what a renderer reads.

/// The largest allowed deviation of the length of a stored light direction from 1 (`validate`):
/// `| |direction| - 1 | <= light_direction_tolerance`. The helpers below store directions
/// normalised to `float` precision, which is far inside it.
inline constexpr double light_direction_tolerance = 1.0e-3;

/// The largest spot cone angle, pi / 2, as the `float` that Asset's validation compares with.
inline constexpr float light_max_cone_angle = 1.57079632679489661923F;

/// A directional light: parallel rays from infinitely far, travelling along `direction`.
struct DirectionalLight {
  /// Linear RGB, each component in 0..1.
  Vec3 color{1.0F, 1.0F, 1.0F};
  /// Illuminance in lux; finite and at least 0.
  float intensity = 1.0F;
  /// The world-space direction the light TRAVELS (from the light towards the lit surface), unit
  /// length within `light_direction_tolerance`. The negative of the direction towards the light.
  Vec3 direction{0.0F, 0.0F, -1.0F};

  [[nodiscard]] friend bool operator==(const DirectionalLight &,
                                       const DirectionalLight &) = default;
};

/// A point light: emits in all directions from `position`.
struct PointLight {
  /// Linear RGB, each component in 0..1.
  Vec3 color{1.0F, 1.0F, 1.0F};
  /// Luminous intensity in candela; finite and at least 0.
  float intensity = 1.0F;
  /// The distance at which the light stops contributing, or none for no limit; finite and above 0.
  std::optional<float> range;
  /// The world-space position; finite.
  Vec3 position{0.0F, 0.0F, 0.0F};

  [[nodiscard]] friend bool operator==(const PointLight &, const PointLight &) = default;
};

/// A spot light: emits in a cone from `position` along `direction`.
struct SpotLight {
  /// Linear RGB, each component in 0..1.
  Vec3 color{1.0F, 1.0F, 1.0F};
  /// Luminous intensity in candela; finite and at least 0.
  float intensity = 1.0F;
  /// The distance at which the light stops contributing, or none for no limit; finite and above 0.
  std::optional<float> range;
  /// The world-space position; finite.
  Vec3 position{0.0F, 0.0F, 0.0F};
  /// The world-space direction of the cone axis (the way the light travels), unit length within
  /// `light_direction_tolerance`.
  Vec3 direction{0.0F, 0.0F, -1.0F};
  /// The angle from the axis where the falloff begins, in radians; at least 0 and below
  /// `outer_cone_angle`.
  float inner_cone_angle = 0.0F;
  /// The angle from the axis where the light ends, in radians; above `inner_cone_angle` and at most
  /// `light_max_cone_angle`. The defaults are glTF's (0 and pi / 4).
  float outer_cone_angle = 0.78539816339744830962F;

  [[nodiscard]] friend bool operator==(const SpotLight &, const SpotLight &) = default;
};

/// Any one punctual light.
using Light = std::variant<DirectionalLight, PointLight, SpotLight>;

/// Checks the invariants documented on the member and returns the first violation. Order: every
/// component of the light first (`non_finite_input` for a NaN or infinite value, including an
/// infinite `range`), then `invalid_light_value` (a colour component outside 0..1, a negative
/// intensity, a range that is not above 0, cone angles that violate `0 <= inner < outer <=
/// pi / 2`), then `invalid_light_direction` (a direction whose length is not within
/// `light_direction_tolerance` of 1, including the zero vector). These are the limits of Asset's
/// validation of `LightData`.
[[nodiscard]] auto validate(const DirectionalLight &light) -> Result<void>;
[[nodiscard]] auto validate(const PointLight &light) -> Result<void>;
[[nodiscard]] auto validate(const SpotLight &light) -> Result<void>;
[[nodiscard]] auto validate(const Light &light) -> Result<void>;

/// The world-space position of a light placed by `world`: its translation, elements 12 to 14.
/// HOT PATH: no validation, no failure.
[[nodiscard]] auto lightPosition(const Mat4 &world) noexcept -> Vec3;

/// The world-space direction a light placed by `world` shines along: glTF's rule, the light shines
/// along the node's local -Z, so this is the normalised NEGATIVE third column (elements 8 to 10)
/// of the matrix, i.e. the image of the local -Z axis. The linear part is read as it is: a rotation
/// turns the direction, a positive scale only changes the length that is normalised away, and a
/// NEGATIVE scale on z flips it, exactly as the transformed -Z axis flips; a mirror in x or y
/// alone leaves it unchanged. Only elements 8 to 10 are read.
///
/// Errors: `non_finite_input` for a NaN or infinite element read; `invalid_light_direction` when
/// the column is zero (a zero z scale), so there is no direction.
[[nodiscard]] auto lightDirection(const Mat4 &world) -> Result<Vec3>;

/// Builders of a validated world-space light from a placement. Each takes the placement as a
/// `Mat4` (the world matrix of the node: elements 12 to 14 are the position, the third column the
/// direction; the bottom row must be `(0, 0, 0, 1)` within `geometry::affine_row_tolerance`, else
/// `invalid_matrix`) or as a `Transform` (validated, then `toMatrix`), and the remaining members as
/// arguments. The result is the same as filling the struct by hand and calling `validate`; any
/// error of `lightDirection` or `validate` is returned. Only the parts a kind has are read: a
/// directional light ignores the translation and a point light the rotation (a NaN there is not
/// seen). The placement is checked first (non-finite part read, then `invalid_matrix` for a bottom
/// row that is not affine, a NaN there included, then the direction), and only then the light's own
/// values by `validate`, so a zero third column is reported before a bad colour. A `Transform`
/// argument is checked the same way and by the same parts: only what the kind uses (directional:
/// the rotation, which must be finite and of unit length within `quaternion_length_tolerance`, and
/// the z scale; point: the translation; spot: all of these), with `non_finite_input` or
/// `invalid_rotation`; the unused parts (and the x and y scale) are not seen, as with a `Mat4`. The
/// one difference is the quaternion length, which only a `Transform` can show: a Mat4 of the same
/// transform (toMatrix divides by |q|^2) succeeds for a non-unit quaternion.
[[nodiscard]] auto makeDirectionalLight(const Mat4 &world, const Vec3 &color, float intensity)
    -> Result<DirectionalLight>;
[[nodiscard]] auto makeDirectionalLight(const Transform &world, const Vec3 &color, float intensity)
    -> Result<DirectionalLight>;
[[nodiscard]] auto makePointLight(const Mat4 &world, const Vec3 &color, float intensity,
                                  std::optional<float> range) -> Result<PointLight>;
[[nodiscard]] auto makePointLight(const Transform &world, const Vec3 &color, float intensity,
                                  std::optional<float> range) -> Result<PointLight>;
[[nodiscard]] auto makeSpotLight(const Mat4 &world, const Vec3 &color, float intensity,
                                 std::optional<float> range, float inner_cone_angle,
                                 float outer_cone_angle) -> Result<SpotLight>;
[[nodiscard]] auto makeSpotLight(const Transform &world, const Vec3 &color, float intensity,
                                 std::optional<float> range, float inner_cone_angle,
                                 float outer_cone_angle) -> Result<SpotLight>;

} // namespace terreate::rendering

#endif // TERREATE_RENDERING_LIGHT_HPP
