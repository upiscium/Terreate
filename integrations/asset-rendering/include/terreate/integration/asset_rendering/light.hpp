#ifndef TERREATE_INTEGRATION_ASSET_RENDERING_LIGHT_HPP
#define TERREATE_INTEGRATION_ASSET_RENDERING_LIGHT_HPP

#include <terreate/asset/model_data.hpp>
#include <terreate/core/result.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/transform.hpp>

namespace terreate::integration::asset_rendering {

/// Converts an Asset `LightData` and its WORLD placement into a world-space `rendering::Light`
/// (#286 part 3). CPU only, no Vulkan include. The placement is the world matrix (or the world
/// `Transform`) of the node that carries the light; the application computes it from its own node
/// hierarchy, this bridge does not.
///
/// The mapping is exact: `LightData::type` selects `DirectionalLight`, `PointLight` or `SpotLight`;
/// `color`, `intensity` (lux or candela on both sides) and `range` are copied; a spot light copies
/// `inner_cone_angle` and `outer_cone_angle`; the position and the direction come from the
/// placement through Rendering's builders (`makeDirectionalLight`, `makePointLight`,
/// `makeSpotLight`), so glTF's rule applies: the light shines along the node's local -Z, i.e. the
/// normalised negative third column of the matrix. Members a kind does not have are not read: the
/// cone angles of a directional or point light, the `name` (a `Light` has none), and the `range` of
/// a directional light except for the check below (a directional light has no range to store).
///
/// Errors (all `rendering::RenderingError`, in this order of precedence; the first is returned):
///  1. `invalid_option`: `type` is not one of the three named values.
///  2. The errors of the placement and of the light that Rendering's builder returns, unchanged:
///     `non_finite_input` (a non-finite placement part that is read, or a non-finite colour,
///     intensity, range or cone angle), `invalid_matrix` (a bottom row that is not affine; `Mat4`
///     overloads only), `invalid_rotation` (a bad quaternion in a `Transform`),
///     `invalid_light_direction` (a zero third column), then `invalid_light_value` (a colour
///     component outside 0..1, a negative intensity, a range that is not above 0, cone angles that
///     violate `0 <= inner < outer <= pi / 2`).
///  3. A directional light with a `range`: Asset's validation still checks it, so the bridge does
///     too, after the errors above: a non-finite range gives `non_finite_input`, a range that is
///     not above 0 gives `invalid_light_value`. A valid range is dropped.
///
/// Where the two validations differ: Asset's `validate(ModelData)` reports EVERY bad light value,
/// a NaN or infinity included, as `ModelDataError::invalid_light_value`. Rendering separates a
/// non-finite value (`non_finite_input`) from an out-of-range one (`invalid_light_value`), and
/// this bridge returns Rendering's code unchanged: a NaN colour gives `non_finite_input` here
/// though `asset::validate` calls it `invalid_light_value`. Asset also reports an invalid `type` as
/// `invalid_enum`; here it is `invalid_option`. A light that `asset::validate` accepts is accepted
/// here whenever the placement is valid and the light is a valid kind of its own (a point light
/// with garbage cone angles is accepted by both, as they are unread).
[[nodiscard]] auto toLight(const asset::LightData &light, const geometry::Mat4 &world)
    -> Result<rendering::Light>;

/// The same with the world placement as a `rendering::Transform`: validated like the `Mat4` of the
/// same transform, i.e. only the parts the kind uses (see `rendering::makeDirectionalLight`), with
/// the errors of Rendering's builders returned unchanged.
[[nodiscard]] auto toLight(const asset::LightData &light, const rendering::Transform &world)
    -> Result<rendering::Light>;

} // namespace terreate::integration::asset_rendering

#endif // TERREATE_INTEGRATION_ASSET_RENDERING_LIGHT_HPP
