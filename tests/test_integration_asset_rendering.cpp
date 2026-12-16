// #286 part 3 and #289 part 1: the Asset-Rendering Integration (transform.hpp, light.hpp,
// material.hpp). CPU-only: it links Terreate::IntegrationAssetRendering (Asset, Rendering,
// Geometry, Core) and nothing else. Expected values are written by hand: the matrices use rotations
// whose entries are exact in binary, and the directions use the textbook rotation of -Z. There is
// no golden hash: the conversions are copies and calls of Rendering's own, already pinned,
// functions.
#include <terreate/asset/model_data.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/integration/asset_rendering/light.hpp>
#include <terreate/integration/asset_rendering/material.hpp>
#include <terreate/integration/asset_rendering/transform.hpp>
#include <terreate/integration/asset_rendering/world.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "rendering_test_support.hpp"

namespace {
namespace bridge = terreate::integration::asset_rendering;
namespace asset = terreate::asset;
namespace geometry = terreate::geometry;
namespace rendering = terreate::rendering;
using rendering::RenderingError;
using rendering_test::check;
using rendering_test::hasError;
using rendering_test::near;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kHalfPi = 1.57079632679489661923F;
constexpr float kSqrtHalf = 0.70710678118654752440F;

bool vecNear(const rendering::Vec3 &v, double x, double y, double z, double tolerance) {
  return near(v[0], x, tolerance) && near(v[1], y, tolerance) && near(v[2], z, tolerance);
}

asset::LightData makeLight(asset::LightType type) {
  asset::LightData light;
  light.type = type;
  light.color = {0.5F, 0.25F, 1.0F};
  light.intensity = 3.0F;
  return light;
}

// ---------------------------------------------------------------------------------------------

void testTrs() {
  asset::TrsTransform trs;
  trs.translation = {1.0F, -2.0F, 3.5F};
  trs.rotation = {0.1F, 0.2F, 0.3F, 0.4F};
  trs.scale = {-2.0F, 0.5F, 7.0F};
  const rendering::Transform t = bridge::toTransform(trs);
  check(t.translation == rendering::Vec3{1.0F, -2.0F, 3.5F}, "translation copied exactly");
  check(t.rotation == rendering::Quat{0.1F, 0.2F, 0.3F, 0.4F}, "rotation copied exactly");
  check(t.scale == rendering::Vec3{-2.0F, 0.5F, 7.0F}, "scale copied exactly");
  check(bridge::toMat4(trs) == rendering::toMatrix(t), "toMat4(TRS) is Rendering's toMatrix");

  // The default TRS is the identity.
  check(bridge::toTransform(asset::TrsTransform{}) == rendering::Transform{},
        "the default TRS is the default Transform");
  check(bridge::toMat4(asset::TrsTransform{}) == geometry::identity(), "the default TRS is I");

  // Hand-computed: the quaternion (0, 1, 0, 0) is a half turn about Y (R = diag(-1, 1, -1), exact).
  asset::TrsTransform half_turn;
  half_turn.translation = {1.0F, 2.0F, 3.0F};
  half_turn.rotation = {0.0F, 1.0F, 0.0F, 0.0F};
  half_turn.scale = {2.0F, 3.0F, 4.0F};
  const geometry::Mat4 expected{-2.0F, 0.0F, 0.0F,  0.0F, 0.0F, 3.0F, 0.0F, 0.0F,
                                0.0F,  0.0F, -4.0F, 0.0F, 1.0F, 2.0F, 3.0F, 1.0F};
  check(bridge::toMat4(half_turn) == expected, "T * R * S of a half turn, exactly");

  // Pure translation and pure scale.
  asset::TrsTransform move;
  move.translation = {5.0F, 6.0F, 7.0F};
  const auto mm = bridge::toMat4(move);
  check(mm[12] == 5.0F && mm[13] == 6.0F && mm[14] == 7.0F && mm[0] == 1.0F && mm[5] == 1.0F &&
            mm[10] == 1.0F && mm[15] == 1.0F,
        "translation lands in elements 12 to 14");

  // A non-finite or non-unit quaternion is not repaired: the result is what Rendering gives, and
  // rendering::validate reports it.
  asset::TrsTransform bad;
  bad.rotation = {0.0F, 0.0F, 0.0F, 2.0F};
  check(bridge::toTransform(bad).rotation == rendering::Quat{0.0F, 0.0F, 0.0F, 2.0F},
        "a non-unit quaternion is copied, not normalised");
  check(hasError(rendering::validate(bridge::toTransform(bad)), RenderingError::invalid_rotation),
        "rendering::validate reports the converted bad quaternion");
}

void testMatrixAndNode() {
  asset::MatrixTransform m;
  for (std::size_t i = 0; i < 16; ++i)
    m.matrix[i] = static_cast<float>(i) * 1.5F - 3.0F;
  check(bridge::toMat4(m) == m.matrix, "the 16 floats are copied in order");
  check(bridge::toMat4(asset::MatrixTransform{}) == geometry::identity(),
        "the default MatrixTransform is I");

  // The translation is elements 12 to 14 on both sides.
  asset::MatrixTransform translated;
  translated.matrix[12] = 4.0F;
  translated.matrix[13] = 5.0F;
  translated.matrix[14] = 6.0F;
  check(rendering::Vec3{bridge::toMat4(translated)[12], bridge::toMat4(translated)[13],
                        bridge::toMat4(translated)[14]} == rendering::Vec3{4.0F, 5.0F, 6.0F},
        "translation elements keep their place");

  asset::TrsTransform trs;
  trs.translation = {1.0F, 2.0F, 3.0F};
  trs.scale = {2.0F, 2.0F, 2.0F};
  const asset::NodeTransform as_trs = trs;
  const asset::NodeTransform as_matrix = m;
  check(bridge::toMat4(as_trs) == bridge::toMat4(trs), "NodeTransform TRS -> Mat4");
  check(bridge::toMat4(as_matrix) == m.matrix, "NodeTransform matrix -> Mat4");
  check(bridge::toMat4(asset::NodeTransform{}) == geometry::identity(),
        "the default NodeTransform is I");

  const auto exact = bridge::exactTransform(as_trs);
  check(exact && *exact == bridge::toTransform(trs), "exactTransform(TRS) is the Transform");
  check(!bridge::exactTransform(as_matrix), "exactTransform(matrix) has no value");
}

// ---------------------------------------------------------------------------------------------

void testDirectional() {
  const auto light = makeLight(asset::LightType::directional);
  auto r = bridge::toLight(light, geometry::identity());
  const auto *d = r ? std::get_if<rendering::DirectionalLight>(&*r) : nullptr;
  check(d != nullptr, "directional -> DirectionalLight");
  if (d == nullptr)
    return;
  check(d->color == rendering::Vec3{0.5F, 0.25F, 1.0F} && d->intensity == 3.0F,
        "colour and intensity (lux) copied");
  check(d->direction == rendering::Vec3{0.0F, 0.0F, -1.0F}, "identity placement shines along -Z");

  // The translation of a directional light is not read.
  auto moved = bridge::toLight(
      light, rendering::toMatrix(rendering::Transform{.translation = {9.0F, 9.0F, 9.0F}}));
  check(moved && std::get<rendering::DirectionalLight>(*moved) == *d,
        "a directional light ignores the translation");

  // A Transform placement is validated like the Mat4 of the same transform: only the parts the
  // kind uses. A directional light does not read the translation, a point light not the rotation.
  const rendering::Transform nan_translation{.translation = {kNaN, 0.0F, 0.0F}};
  const rendering::Transform nan_rotation{.rotation = {kNaN, 0.0F, 0.0F, 1.0F}};
  check(bridge::toLight(light, nan_translation).has_value() &&
            bridge::toLight(light, rendering::toMatrix(nan_translation)).has_value(),
        "directional: a NaN translation is not seen in either form");
  check(hasError(bridge::toLight(light, nan_rotation), RenderingError::non_finite_input) &&
            hasError(bridge::toLight(light, rendering::toMatrix(nan_rotation)),
                     RenderingError::non_finite_input),
        "directional: a NaN rotation is seen in either form");
  const auto point = makeLight(asset::LightType::point);
  check(bridge::toLight(point, nan_rotation).has_value() &&
            bridge::toLight(point, rendering::toMatrix(nan_rotation)).has_value(),
        "point: a NaN rotation is not seen in either form");
  check(hasError(bridge::toLight(point, nan_translation), RenderingError::non_finite_input) &&
            hasError(bridge::toLight(point, rendering::toMatrix(nan_translation)),
                     RenderingError::non_finite_input),
        "point: a NaN translation is seen in either form");
  const auto spot_light = makeLight(asset::LightType::spot);
  check(hasError(bridge::toLight(spot_light, nan_translation), RenderingError::non_finite_input) &&
            hasError(bridge::toLight(spot_light, rendering::toMatrix(nan_translation)),
                     RenderingError::non_finite_input) &&
            hasError(bridge::toLight(spot_light, nan_rotation), RenderingError::non_finite_input) &&
            hasError(bridge::toLight(spot_light, rendering::toMatrix(nan_rotation)),
                     RenderingError::non_finite_input),
        "spot: both are seen in either form");

  // A valid range cannot be stored and is dropped; a bad one is an error (Asset checks it).
  auto with_range = light;
  with_range.range = 5.0F;
  auto dropped = bridge::toLight(with_range, geometry::identity());
  check(dropped && std::get<rendering::DirectionalLight>(*dropped) == *d,
        "a valid range is dropped");
  with_range.range = 0.0F;
  check(hasError(bridge::toLight(with_range, geometry::identity()),
                 RenderingError::invalid_light_value),
        "a directional range of 0 is invalid_light_value");
  with_range.range = kNaN;
  check(
      hasError(bridge::toLight(with_range, geometry::identity()), RenderingError::non_finite_input),
      "a directional NaN range is non_finite_input");
  with_range.range = kInf;
  check(
      hasError(bridge::toLight(with_range, geometry::identity()), RenderingError::non_finite_input),
      "a directional infinite range is non_finite_input");

  // Cone angles are not read for a directional light, even when they would be invalid on a spot.
  auto cones = light;
  cones.inner_cone_angle = 5.0F;
  cones.outer_cone_angle = -1.0F;
  check(bridge::toLight(cones, geometry::identity()).has_value(),
        "cone angles of a directional light are not read");
}

void testPoint() {
  auto light = makeLight(asset::LightType::point);
  const rendering::Transform placement{.translation = {1.0F, 2.0F, 3.0F}};

  auto none = bridge::toLight(light, placement);
  const auto *p = none ? std::get_if<rendering::PointLight>(&*none) : nullptr;
  check(p != nullptr, "point -> PointLight");
  if (p != nullptr) {
    check(p->position == rendering::Vec3{1.0F, 2.0F, 3.0F}, "position is the translation");
    check(!p->range, "no range stays none");
    check(p->color == rendering::Vec3{0.5F, 0.25F, 1.0F} && p->intensity == 3.0F,
          "colour and intensity (cd) copied");
  }

  light.range = 12.5F;
  auto some = bridge::toLight(light, placement);
  const auto *q = some ? std::get_if<rendering::PointLight>(&*some) : nullptr;
  check(q != nullptr && q->range && *q->range == 12.5F, "a range is copied exactly");

  // The rotation of a point light is not read (a NaN there is not seen); cone angles neither.
  geometry::Mat4 odd = geometry::identity();
  odd[8] = kNaN;
  light.inner_cone_angle = 9.0F;
  check(bridge::toLight(light, odd).has_value(), "a point light reads neither rotation nor cones");

  light.range = -1.0F;
  check(hasError(bridge::toLight(light, placement), RenderingError::invalid_light_value),
        "a negative range is invalid_light_value");
  light.range = 0.0F;
  check(hasError(bridge::toLight(light, placement), RenderingError::invalid_light_value),
        "a range of 0 is invalid_light_value");
}

void testSpot() {
  auto light = makeLight(asset::LightType::spot);
  light.range = 20.0F;
  light.inner_cone_angle = 0.25F;
  light.outer_cone_angle = 0.5F;

  auto r = bridge::toLight(light, rendering::Transform{.translation = {1.0F, 2.0F, 3.0F}});
  const auto *s = r ? std::get_if<rendering::SpotLight>(&*r) : nullptr;
  check(s != nullptr, "spot -> SpotLight");
  if (s != nullptr) {
    check(s->inner_cone_angle == 0.25F && s->outer_cone_angle == 0.5F, "cone angles copied");
    check(s->range && *s->range == 20.0F, "range copied");
    check(s->position == rendering::Vec3{1.0F, 2.0F, 3.0F} &&
              s->direction == rendering::Vec3{0.0F, 0.0F, -1.0F},
          "position and direction from the placement");
  }

  // The limits of the cone: 0 <= inner < outer <= pi / 2, exactly as in Asset's validation.
  const auto spot = [&](float inner, float outer) {
    auto l = makeLight(asset::LightType::spot);
    l.inner_cone_angle = inner;
    l.outer_cone_angle = outer;
    return bridge::toLight(l, geometry::identity());
  };
  check(spot(0.0F, kHalfPi).has_value(), "inner 0 and outer pi / 2 are accepted");
  check(spot(0.0F, std::nextafter(0.0F, 1.0F)).has_value(), "outer just above inner is accepted");
  check(hasError(spot(0.5F, 0.5F), RenderingError::invalid_light_value),
        "inner == outer is invalid");
  check(hasError(spot(0.6F, 0.5F), RenderingError::invalid_light_value),
        "inner > outer is invalid");
  check(hasError(spot(-0.1F, 0.5F), RenderingError::invalid_light_value),
        "negative inner is invalid");
  check(hasError(spot(0.0F, std::nextafter(kHalfPi, 2.0F)), RenderingError::invalid_light_value),
        "outer above pi / 2 is invalid");
  check(hasError(spot(0.0F, kNaN), RenderingError::non_finite_input),
        "NaN outer is non_finite_input");
  check(hasError(spot(kInf, kInf), RenderingError::non_finite_input),
        "infinite inner is non_finite_input");
  // The default values of Asset's LightData are a valid spot (glTF's 0 and pi / 4).
  check(bridge::toLight(makeLight(asset::LightType::spot), geometry::identity()).has_value(),
        "the glTF default cone is accepted");
}

void testGltfLikeNode() {
  // A glTF node as a decoder gives it: a spot light on a node rotated by -90 degrees about X (the
  // quaternion (-sin 45, 0, 0, cos 45)) and moved to (1, 2, 3). The light shines along local -Z,
  // which that rotation turns to world -Y: straight down.
  asset::TrsTransform node;
  node.translation = {1.0F, 2.0F, 3.0F};
  node.rotation = {-kSqrtHalf, 0.0F, 0.0F, kSqrtHalf};
  auto light = makeLight(asset::LightType::spot);
  light.range = 8.0F;

  const geometry::Mat4 world = bridge::toMat4(node);
  auto r = bridge::toLight(light, world);
  const auto *s = r ? std::get_if<rendering::SpotLight>(&*r) : nullptr;
  check(s != nullptr, "the node's light is a SpotLight");
  if (s != nullptr) {
    check(s->position == rendering::Vec3{1.0F, 2.0F, 3.0F}, "world position is the translation");
    check(vecNear(s->direction, 0.0, -1.0, 0.0, 1e-6), "world direction is -Y");
    check(rendering::validate(*r).has_value(), "the result validates");
  }
  // The Transform overload gives the same light as the Mat4 overload.
  auto via_transform = bridge::toLight(light, bridge::toTransform(node));
  check(via_transform && *via_transform == *r, "Transform and Mat4 placements agree");

  // Rotation about Y by +90 degrees turns -Z into -X (a directional light).
  asset::TrsTransform yaw;
  yaw.rotation = {0.0F, kSqrtHalf, 0.0F, kSqrtHalf};
  auto dir = bridge::toLight(makeLight(asset::LightType::directional), bridge::toMat4(yaw));
  check(dir && vecNear(std::get<rendering::DirectionalLight>(*dir).direction, -1, 0, 0, 1e-6),
        "Ry(90) turns -Z to -X");

  // A half turn about Y (exact) turns -Z into +Z, and a negative z scale also flips it.
  asset::TrsTransform flip;
  flip.rotation = {0.0F, 1.0F, 0.0F, 0.0F};
  auto back = bridge::toLight(makeLight(asset::LightType::directional), bridge::toMat4(flip));
  check(back && std::get<rendering::DirectionalLight>(*back).direction ==
                    rendering::Vec3{0.0F, 0.0F, 1.0F},
        "a half turn about Y gives +Z");
  asset::TrsTransform mirror_z;
  mirror_z.scale = {1.0F, 1.0F, -2.0F};
  auto mz = bridge::toLight(makeLight(asset::LightType::directional), bridge::toMat4(mirror_z));
  check(mz && std::get<rendering::DirectionalLight>(*mz).direction ==
                  rendering::Vec3{0.0F, 0.0F, 1.0F},
        "a negative z scale flips the direction");

  // A matrix node gives the same as the TRS it was built from.
  asset::MatrixTransform as_matrix;
  as_matrix.matrix = world;
  auto from_matrix = bridge::toLight(light, bridge::toMat4(asset::NodeTransform{as_matrix}));
  check(from_matrix && *from_matrix == *r, "a MatrixTransform node gives the same light");
}

void testErrors() {
  const geometry::Mat4 id = geometry::identity();

  // Invalid Asset values, each with the code Rendering reports.
  auto bad = makeLight(asset::LightType::point);
  bad.color = {1.5F, 0.0F, 0.0F};
  check(hasError(bridge::toLight(bad, id), RenderingError::invalid_light_value),
        "colour above 1 -> invalid_light_value");
  bad.color = {0.0F, -0.5F, 0.0F};
  check(hasError(bridge::toLight(bad, id), RenderingError::invalid_light_value),
        "negative colour -> invalid_light_value");
  bad = makeLight(asset::LightType::point);
  bad.intensity = -1.0F;
  check(hasError(bridge::toLight(bad, id), RenderingError::invalid_light_value),
        "negative intensity -> invalid_light_value");
  bad.intensity = 0.0F;
  check(bridge::toLight(bad, id).has_value(), "intensity 0 is valid");

  // Non-finite: Asset says invalid_light_value, the bridge says non_finite_input (documented).
  bad = makeLight(asset::LightType::point);
  bad.color = {kNaN, 0.0F, 0.0F};
  check(hasError(bridge::toLight(bad, id), RenderingError::non_finite_input), "NaN colour");
  bad = makeLight(asset::LightType::point);
  bad.intensity = kInf;
  check(hasError(bridge::toLight(bad, id), RenderingError::non_finite_input), "infinite intensity");
  bad = makeLight(asset::LightType::point);
  bad.range = kInf;
  check(hasError(bridge::toLight(bad, id), RenderingError::non_finite_input), "infinite range");

  // The same NaN colour as Asset's own validation reports it.
  asset::ModelData model;
  model.lights.push_back(bad);
  model.lights.back().range.reset();
  model.lights.back().color = {kNaN, 0.0F, 0.0F};
  const auto asset_result = asset::validate(model);
  check(!asset_result && asset_result.error().code() ==
                             make_error_code(asset::ModelDataError::invalid_light_value),
        "Asset reports the NaN colour as invalid_light_value");

  // An unnamed type.
  auto unnamed = makeLight(asset::LightType::point);
  unnamed.type = std::bit_cast<asset::LightType>(std::uint8_t{7});
  check(hasError(bridge::toLight(unnamed, id), RenderingError::invalid_option),
        "an unknown LightType -> invalid_option");

  // Placement errors are propagated unchanged, and come before the light's own values.
  const auto spot = makeLight(asset::LightType::spot);
  geometry::Mat4 nan_position = id;
  nan_position[13] = kNaN;
  check(hasError(bridge::toLight(spot, nan_position), RenderingError::non_finite_input),
        "NaN position -> non_finite_input");
  geometry::Mat4 projective = id;
  projective[3] = 0.5F;
  check(hasError(bridge::toLight(spot, projective), RenderingError::invalid_matrix),
        "a non-affine bottom row -> invalid_matrix");
  const auto zero_z = rendering::toMatrix(rendering::Transform{.scale = {1.0F, 1.0F, 0.0F}});
  check(hasError(bridge::toLight(spot, zero_z), RenderingError::invalid_light_direction),
        "a zero z scale -> invalid_light_direction");
  auto bad_colour = spot;
  bad_colour.color = {2.0F, 0.0F, 0.0F};
  check(hasError(bridge::toLight(bad_colour, zero_z), RenderingError::invalid_light_direction),
        "the placement is reported before a bad colour");
  check(hasError(bridge::toLight(spot, rendering::Transform{.rotation = {0.0F, 0.0F, 0.0F, 2.0F}}),
                 RenderingError::invalid_rotation),
        "a bad quaternion in a Transform placement -> invalid_rotation");
  check(hasError(bridge::toLight(spot, rendering::Transform{.translation = {kNaN, 0.0F, 0.0F}}),
                 RenderingError::non_finite_input),
        "a NaN Transform -> non_finite_input");
  // The directional range check comes after the placement errors.
  auto directional = makeLight(asset::LightType::directional);
  directional.range = -1.0F;
  check(hasError(bridge::toLight(directional, zero_z), RenderingError::invalid_light_direction),
        "the placement is reported before a bad directional range");
}

// ---------------------------------------------------------------------------------------------
// #289 part 1: toMaterial.

using bridge::IgnoredExtension;

// a texture index and a set, named at each call
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
asset::TextureRef ref(std::size_t texture, std::uint32_t texcoord) {
  asset::TextureRef r;
  r.texture = texture;
  r.texcoord = texcoord;
  return r;
}

void testMaterialDefaults() {
  // The default asset material converts to the default rendering material, with nothing ignored.
  const auto converted = bridge::toMaterial(asset::MaterialData{});
  check(static_cast<bool>(converted), "the default asset material converts");
  if (!converted)
    return;
  check(converted->material == rendering::defaultMaterial(),
        "MaterialData{} is defaultMaterial() (the defaults are the same table)");
  check(converted->ignored.empty() && converted->ignored.bits == 0, "nothing is ignored");
  check(bridge::list(converted->ignored).empty(), "the list is empty");
}

void testMaterialFields() {
  asset::MaterialData m;
  m.name = "painted";
  m.base_color_factor = {0.1F, 0.2F, 0.3F, 0.4F};
  m.base_color_texture = ref(7, 1);
  m.metallic_factor = 0.25F;
  m.roughness_factor = 0.75F;
  m.metallic_roughness_texture = ref(8, 2);
  m.normal_texture = ref(9, 3);
  m.normal_scale = -1.5F;
  m.emissive_factor = {0.5F, 0.0F, 1.0F};
  m.emissive_texture = ref(10, 4);
  m.emissive_strength = 12.0F;
  m.unlit = true;
  m.occlusion_texture = ref(11, 5);
  m.occlusion_strength = 0.125F;
  m.alpha_mode = asset::MaterialAlphaMode::mask;
  m.alpha_cutoff = 0.75F;
  m.double_sided = true;

  const auto converted = bridge::toMaterial(m);
  check(static_cast<bool>(converted), "a full material converts");
  if (!converted)
    return;
  const rendering::Material &r = converted->material;
  check(r.base_color_factor == rendering::Color4{0.1F, 0.2F, 0.3F, 0.4F}, "base colour factor");
  check(r.metallic_factor == 0.25F, "metallic");
  check(r.roughness_factor == 0.75F, "roughness");
  check(r.normal_scale == -1.5F, "normal scale");
  check(r.emissive_factor == rendering::Vec3{0.5F, 0.0F, 1.0F}, "emissive factor");
  check(r.emissive_strength == 12.0F, "emissive strength");
  check(r.unlit, "unlit");
  check(r.occlusion_strength == 0.125F, "occlusion strength");
  check(r.alpha_mode == rendering::AlphaMode::mask, "alpha mode");
  check(r.alpha_cutoff == 0.75F, "alpha cutoff");
  check(r.double_sided, "double sided");

  // Every slot: index, set and the role that glTF fixes for its place.
  using rendering::TextureRole;
  check(r.base_color_texture && r.base_color_texture->texture == 7 &&
            r.base_color_texture->texcoord == 1 &&
            r.base_color_texture->role == TextureRole::srgb_color &&
            !r.base_color_texture->transform,
        "base colour slot, srgb");
  check(r.metallic_roughness_texture && r.metallic_roughness_texture->texture == 8 &&
            r.metallic_roughness_texture->texcoord == 2 &&
            r.metallic_roughness_texture->role == TextureRole::linear_data,
        "metallic-roughness slot, linear");
  check(r.normal_texture && r.normal_texture->texture == 9 && r.normal_texture->texcoord == 3 &&
            r.normal_texture->role == TextureRole::normal_map,
        "normal slot, normal map");
  check(r.emissive_texture && r.emissive_texture->texture == 10 &&
            r.emissive_texture->texcoord == 4 &&
            r.emissive_texture->role == TextureRole::srgb_color,
        "emissive slot, srgb");
  check(r.occlusion_texture && r.occlusion_texture->texture == 11 &&
            r.occlusion_texture->texcoord == 5 &&
            r.occlusion_texture->role == TextureRole::linear_data,
        "occlusion slot, linear");
  check(converted->ignored.empty(), "none of these is an ignored extension");

  // No texture stays no texture, slot by slot.
  asset::MaterialData some;
  some.normal_texture = ref(0, 0);
  const auto only_normal = bridge::toMaterial(some);
  check(only_normal && !only_normal->material.base_color_texture &&
            !only_normal->material.metallic_roughness_texture &&
            only_normal->material.normal_texture && !only_normal->material.occlusion_texture &&
            !only_normal->material.emissive_texture,
        "only the normal slot is set");
}

void testMaterialAlphaModes() {
  const std::pair<asset::MaterialAlphaMode, rendering::AlphaMode> modes[] = {
      {asset::MaterialAlphaMode::opaque, rendering::AlphaMode::opaque},
      {asset::MaterialAlphaMode::mask, rendering::AlphaMode::mask},
      {asset::MaterialAlphaMode::blend, rendering::AlphaMode::blend},
  };
  for (const auto &[from, to] : modes) {
    asset::MaterialData m;
    m.alpha_mode = from;
    const auto converted = bridge::toMaterial(m);
    check(converted && converted->material.alpha_mode == to, "alpha mode mapped");
  }
  asset::MaterialData unnamed;
  unnamed.alpha_mode = std::bit_cast<asset::MaterialAlphaMode>(std::uint8_t{9});
  check(hasError(bridge::toMaterial(unnamed), RenderingError::invalid_option),
        "an unnamed alpha mode is invalid_option (asset: invalid_enum)");
}

void testMaterialTextureTransform() {
  asset::MaterialData m;
  m.base_color_texture = ref(3, 2);
  m.base_color_texture->transform = asset::TextureTransform{{0.5F, -0.25F}, 1.5F, {2.0F, 0.0F}};
  m.normal_texture = ref(4, 0);
  m.normal_texture->transform = asset::TextureTransform{};
  const auto converted = bridge::toMaterial(m);
  check(static_cast<bool>(converted), "transforms convert");
  if (!converted)
    return;
  const auto &base = converted->material.base_color_texture;
  check(base && base->transform, "the transform is kept");
  if (base && base->transform) {
    check(base->transform->offset == std::array<float, 2>{0.5F, -0.25F}, "offset");
    check(base->transform->rotation == 1.5F, "rotation");
    check(base->transform->scale == std::array<float, 2>{2.0F, 0.0F}, "scale (zero is valid)");
    check(!base->transform->texcoord, "the transform's own texcoord is already in the slot");
  }
  check(base && base->texcoord == 2 && rendering::effectiveTexcoord(*base) == 2,
        "the texcoord set is the TextureRef's (Asset folded the extension's in)");
  // An identity transform is kept as a present identity, not turned into none.
  const auto &normal = converted->material.normal_texture;
  check(normal && normal->transform && *normal->transform == rendering::TextureTransform{},
        "an identity transform stays a transform");
  // A texture without a transform has none.
  asset::MaterialData plain;
  plain.emissive_texture = ref(1, 1);
  const auto p = bridge::toMaterial(plain);
  check(p && p->material.emissive_texture && !p->material.emissive_texture->transform,
        "no transform stays none");
}

void testMaterialIgnoredExtensions() {
  struct Case {
    IgnoredExtension extension;
    const char *name;
    void (*set)(asset::MaterialData &);
  };
  const Case cases[] = {
      {IgnoredExtension::ior, "KHR_materials_ior", [](asset::MaterialData &m) { m.ior = 1.5F; }},
      {IgnoredExtension::specular, "KHR_materials_specular",
       [](asset::MaterialData &m) { m.specular = asset::SpecularData{}; }},
      {IgnoredExtension::transmission, "KHR_materials_transmission",
       [](asset::MaterialData &m) { m.transmission = asset::TransmissionData{}; }},
      {IgnoredExtension::volume, "KHR_materials_volume",
       [](asset::MaterialData &m) { m.volume = asset::VolumeData{}; }},
      {IgnoredExtension::clearcoat, "KHR_materials_clearcoat",
       [](asset::MaterialData &m) { m.clearcoat = asset::ClearcoatData{}; }},
      {IgnoredExtension::sheen, "KHR_materials_sheen",
       [](asset::MaterialData &m) { m.sheen = asset::SheenData{}; }},
      {IgnoredExtension::iridescence, "KHR_materials_iridescence",
       [](asset::MaterialData &m) { m.iridescence = asset::IridescenceData{}; }},
      {IgnoredExtension::dispersion, "KHR_materials_dispersion",
       [](asset::MaterialData &m) { m.dispersion = 0.0F; }},
      {IgnoredExtension::anisotropy, "KHR_materials_anisotropy",
       [](asset::MaterialData &m) { m.anisotropy = asset::AnisotropyData{}; }},
      {IgnoredExtension::diffuse_transmission, "KHR_materials_diffuse_transmission",
       [](asset::MaterialData &m) { m.diffuse_transmission = asset::DiffuseTransmissionData{}; }},
  };
  std::uint16_t seen = 0;
  for (const Case &c : cases) {
    asset::MaterialData m;
    c.set(m);
    const auto converted = bridge::toMaterial(m);
    check(static_cast<bool>(converted), std::string("converts with ") + c.name);
    if (!converted)
      continue;
    check(converted->ignored.has(c.extension), std::string("reported: ") + c.name);
    check(converted->ignored.bits == static_cast<std::uint16_t>(c.extension),
          std::string("only that one: ") + c.name);
    check(bridge::list(converted->ignored) == std::vector<IgnoredExtension>{c.extension},
          std::string("listed: ") + c.name);
    check(bridge::name(c.extension) == c.name, std::string("the glTF name of ") + c.name);
    check(bridge::ignoredExtensions(m) == converted->ignored, "the free function agrees");
    // The rendering material is the default one: the extension changed nothing in it.
    check(converted->material == rendering::defaultMaterial(),
          std::string("the material is untouched by ") + c.name);
    check((seen & static_cast<std::uint16_t>(c.extension)) == 0, "the bits are distinct");
    seen = static_cast<std::uint16_t>(seen | static_cast<std::uint16_t>(c.extension));
  }
  check(seen == 0x3FF, "ten extensions, ten bits");

  // All together, in declaration order, with unlit and the supported extensions.
  asset::MaterialData all;
  for (const Case &c : cases)
    c.set(all);
  all.unlit = true;
  all.emissive_strength = 3.0F;
  all.base_color_texture = ref(0, 0);
  all.base_color_texture->transform = asset::TextureTransform{};
  const auto converted = bridge::toMaterial(all);
  check(static_cast<bool>(converted), "all together converts");
  if (converted) {
    check(converted->ignored.bits == 0x3FF, "all ten are reported, also for an unlit material");
    const auto listed = bridge::list(converted->ignored);
    check(listed.size() == 10 && listed.front() == IgnoredExtension::ior &&
              listed.back() == IgnoredExtension::diffuse_transmission,
          "listed in declaration order");
    check(converted->material.unlit && converted->material.emissive_strength == 3.0F &&
              converted->material.base_color_texture &&
              converted->material.base_color_texture->transform,
          "the supported extensions are mapped, not ignored");
  }
  check(bridge::name(static_cast<IgnoredExtension>(0x4000)).empty(),
        "an unknown value has no name");
  check(bridge::ignoredExtensions(asset::MaterialData{}).empty(), "none present, none ignored");

  // Presence only: the payload of an ignored extension is not read, so a bad one does not fail.
  asset::MaterialData bad_payload;
  bad_payload.ior = kNaN;
  bad_payload.volume = asset::VolumeData{};
  bad_payload.volume->thickness_factor = -1.0F;
  bad_payload.clearcoat = asset::ClearcoatData{};
  bad_payload.clearcoat->texture = ref(99, 0);
  const auto lenient = bridge::toMaterial(bad_payload);
  check(lenient && lenient->ignored.has(IgnoredExtension::ior) &&
            lenient->ignored.has(IgnoredExtension::volume) &&
            lenient->ignored.has(IgnoredExtension::clearcoat),
        "an invalid payload of an ignored extension is reported as present, not validated");
}

void testMaterialErrors() {
  const auto with = [](auto &&edit) {
    asset::MaterialData m;
    edit(m);
    return bridge::toMaterial(m);
  };
  const RenderingError nf = RenderingError::non_finite_input;
  const RenderingError bad = RenderingError::invalid_material_value;
  // Where Asset says invalid_material_value for both, Rendering separates NaN from out of range.
  check(hasError(with([](asset::MaterialData &m) { m.base_color_factor[1] = kNaN; }), nf),
        "NaN base colour: non_finite_input");
  check(hasError(with([](asset::MaterialData &m) { m.base_color_factor[1] = 1.5F; }), bad),
        "base colour above 1: invalid_material_value");
  check(hasError(with([](asset::MaterialData &m) { m.metallic_factor = -0.5F; }), bad), "metallic");
  check(hasError(with([](asset::MaterialData &m) { m.roughness_factor = kInf; }), nf), "roughness");
  check(hasError(with([](asset::MaterialData &m) { m.normal_scale = kNaN; }), nf), "normal scale");
  check(hasError(with([](asset::MaterialData &m) { m.emissive_factor[0] = 2.0F; }), bad),
        "emissive factor");
  check(hasError(with([](asset::MaterialData &m) { m.emissive_strength = -1.0F; }), bad),
        "emissive strength");
  check(hasError(with([](asset::MaterialData &m) { m.occlusion_strength = 2.0F; }), bad),
        "occlusion strength");
  check(hasError(with([](asset::MaterialData &m) { m.alpha_cutoff = -0.1F; }), bad),
        "alpha cutoff");
  check(hasError(with([](asset::MaterialData &m) { m.alpha_cutoff = kNaN; }), nf),
        "NaN alpha cutoff");
  check(hasError(with([](asset::MaterialData &m) {
                   m.base_color_texture = ref(0, 0);
                   m.base_color_texture->transform = asset::TextureTransform{};
                   m.base_color_texture->transform->rotation = kNaN;
                 }),
                 nf),
        "a NaN transform value: non_finite_input (asset: invalid_material_value)");
  check(hasError(with([](asset::MaterialData &m) {
                   m.occlusion_texture = ref(0, 0);
                   m.occlusion_texture->transform = asset::TextureTransform{};
                   m.occlusion_texture->transform->scale[1] = kInf;
                 }),
                 nf),
        "an infinite transform scale");
  // A non-finite value comes before an unnamed alpha mode and before a range error.
  check(hasError(with([](asset::MaterialData &m) {
                   m.alpha_mode = std::bit_cast<asset::MaterialAlphaMode>(std::uint8_t{7});
                   m.metallic_factor = 5.0F;
                   m.normal_scale = kNaN;
                 }),
                 nf),
        "the order of Rendering's validate");
  check(hasError(with([](asset::MaterialData &m) {
                   m.alpha_mode = std::bit_cast<asset::MaterialAlphaMode>(std::uint8_t{7});
                   m.metallic_factor = 5.0F;
                 }),
                 RenderingError::invalid_option),
        "an unnamed alpha mode before a range error");

  // Not checked by the bridge: the texture index (no ModelData), and the texcoord set.
  asset::MaterialData far_index;
  far_index.base_color_texture = ref(1000000, 4000000000U);
  const auto kept = bridge::toMaterial(far_index);
  check(kept && kept->material.base_color_texture &&
            kept->material.base_color_texture->texture == 1000000 &&
            kept->material.base_color_texture->texcoord == 4000000000U,
        "the texture index and set are copied unchecked");

  // A value that asset::validate accepts at the ends of the ranges converts.
  asset::MaterialData edge;
  edge.base_color_factor = {0.0F, 0.0F, 0.0F, 0.0F};
  edge.metallic_factor = 0.0F;
  edge.emissive_strength = 0.0F;
  edge.alpha_cutoff = 0.0F;
  check(static_cast<bool>(bridge::toMaterial(edge)), "the ends of the ranges convert");
}

// ---------------------------------------------------------------------------------------------
// worldPlacements (world.hpp). Expected values are computed by hand: translations, a half turn
// about Y (R = diag(-1, 1, -1)), scales and a shear matrix are all exact in binary floating point.

asset::TrsTransform trsAt(float x, float y, float z) {
  asset::TrsTransform trs;
  trs.translation = {x, y, z};
  return trs;
}

// A model with `node_count` empty nodes. glTF mesh 0 has two primitives (primitive 0 with material
// 0, primitive 1 with none), glTF mesh 1 has one (primitive 2, material 1). `meshes` has 3 entries.
asset::ModelData skeleton(std::size_t node_count) {
  asset::ModelData model;
  model.meshes.resize(3);
  model.materials.resize(2);
  model.primitives = {{0, 0}, {1, std::nullopt}, {2, 1}};
  model.model_meshes = {{"two", {0, 1}}, {"one", {2}}};
  model.lights.resize(1);
  model.nodes.resize(node_count);
  return model;
}

bool pointNear(const geometry::Mat4 &world, const geometry::Vec3 &p, double x, double y, double z) {
  const geometry::Vec3 q = geometry::transformPoint(world, p);
  return near(q[0], x, 1e-6) && near(q[1], y, 1e-6) && near(q[2], z, 1e-6);
}

void testWorldEmptyAndNoScene() {
  const auto empty = bridge::worldPlacements(asset::ModelData{});
  check(empty && empty->primitives.empty() && empty->lights.empty() && !empty->scene,
        "an empty model gives an empty result");

  // No scene: every parentless node is a root, in index order. Node 0 (a root) has the child 2;
  // node 1 is a second root; node 2 is the child of node 0, so it is not a root.
  asset::ModelData model = skeleton(3);
  model.nodes[0].transform = trsAt(1.0F, 2.0F, 3.0F);
  model.nodes[0].children = {2};
  model.nodes[0].mesh = 1;
  model.nodes[1].transform = trsAt(0.0F, 0.0F, -4.0F);
  model.nodes[1].mesh = 1; // instancing: mesh 1 is on node 0 and on node 1
  model.nodes[2].transform = trsAt(10.0F, 0.0F, 0.0F);
  model.nodes[2].mesh = 0;
  const auto result = bridge::worldPlacements(model);
  check(static_cast<bool>(result), "a model with no scene is walked");
  if (!result)
    return;
  check(!result->scene, "no scene was selected");
  // Pre-order: node 0, its child node 2 (two primitives), then root node 1.
  check(result->primitives.size() == 4, "one entry per primitive of each mesh node");
  if (result->primitives.size() != 4)
    return;
  const auto &p = result->primitives;
  check(p[0].node == 0 && p[0].model_mesh == 1 && p[0].primitive == 2 && p[0].mesh == 2 &&
            p[0].material == std::optional<std::size_t>{1},
        "the indices of the first entry");
  check(pointNear(p[0].world, {0.0F, 0.0F, 0.0F}, 1.0, 2.0, 3.0), "node 0 world origin");
  check(p[1].node == 2 && p[1].model_mesh == 0 && p[1].primitive == 0 && p[1].mesh == 0 &&
            p[1].material == std::optional<std::size_t>{0},
        "the first primitive of mesh 0");
  check(p[2].node == 2 && p[2].primitive == 1 && p[2].mesh == 1 && !p[2].material,
        "the second primitive of mesh 0, no material");
  check(pointNear(p[1].world, {0.0F, 0.0F, 0.0F}, 11.0, 2.0, 3.0) && p[1].world == p[2].world,
        "the child is placed by parent * local, both primitives share the node's matrix");
  check(p[3].node == 1 && p[3].model_mesh == 1 && p[3].primitive == 2 &&
            pointNear(p[3].world, {1.0F, 1.0F, 1.0F}, 1.0, 1.0, -3.0),
        "the second root instances mesh 1 at its own place");
  check(p[0].primitive == p[3].primitive && p[0].world != p[3].world,
        "an instanced mesh gives two entries with different matrices");

  // A cycle with no parentless node has no root: nothing is walked (and nothing loops).
  asset::ModelData loop = skeleton(2);
  loop.nodes[0].children = {1};
  loop.nodes[1].children = {0};
  loop.nodes[0].mesh = 0;
  const auto none = bridge::worldPlacements(loop);
  check(none && none->primitives.empty(), "no parentless node, no root");
}

void testWorldHierarchy() {
  // Nested: a half turn about Y at (1, 0, 0) carries a child at (0, 0, 5) that carries a scaled
  // grandchild at (1, 0, 0) with mesh 1 and a light. R = diag(-1, 1, -1).
  asset::ModelData model = skeleton(3);
  asset::TrsTransform turn = trsAt(1.0F, 0.0F, 0.0F);
  turn.rotation = {0.0F, 1.0F, 0.0F, 0.0F};
  model.nodes[0].transform = turn;
  model.nodes[0].children = {1};
  model.nodes[1].transform = trsAt(0.0F, 0.0F, 5.0F);
  model.nodes[1].children = {2};
  asset::TrsTransform scaled = trsAt(1.0F, 0.0F, 0.0F);
  scaled.scale = {2.0F, 3.0F, 4.0F};
  model.nodes[2].transform = scaled;
  model.nodes[2].mesh = 1;
  model.nodes[2].light = 0;
  model.scenes = {{"s", {0}}};
  const auto result = bridge::worldPlacements(model);
  check(result && result->scene == std::optional<std::size_t>{0}, "scene 0 is walked");
  if (!result || result->primitives.size() != 1 || result->lights.size() != 1) {
    check(false, "one primitive and one light");
    return;
  }
  const auto &world = result->primitives[0].world;
  // child origin = (1,0,0) + R (0,0,5) = (1,0,-5); grandchild origin = child * (1,0,0) =
  // (1,0,-5) + R (1,0,0) = (0,0,-5); its axes are R * diag(2,3,4): the point (1,1,1) goes to
  // (0,0,-5) + R (2,3,4) = (-2, 3, -9).
  check(pointNear(world, {0.0F, 0.0F, 0.0F}, 0.0, 0.0, -5.0), "grandchild origin");
  check(pointNear(world, {1.0F, 1.0F, 1.0F}, -2.0, 3.0, -9.0), "grandchild axes (turn and scale)");
  check(result->lights[0].world == world && result->lights[0].node == 2 &&
            result->lights[0].light == 0,
        "the light has the world matrix of its node");
  // It is the Mat4 product, in this association order.
  const auto expected =
      geometry::multiply(geometry::multiply(bridge::toMat4(model.nodes[0].transform),
                                            bridge::toMat4(model.nodes[1].transform)),
                         bridge::toMat4(model.nodes[2].transform));
  check(world == expected, "world = ((n0 * n1) * n2) as a Mat4 product");

  // A matrix node keeps its shear: x' = x + y (column 1 is (1, 1, 0)), below a scale of 2.
  asset::ModelData shear = skeleton(2);
  asset::TrsTransform twice;
  twice.scale = {2.0F, 2.0F, 2.0F};
  shear.nodes[0].transform = twice;
  shear.nodes[0].children = {1};
  asset::MatrixTransform matrix;
  matrix.matrix = {1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 0.0F,
                   0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
  shear.nodes[1].transform = matrix;
  shear.nodes[1].mesh = 1;
  const auto sheared = bridge::worldPlacements(shear);
  check(sheared && sheared->primitives.size() == 1, "a matrix node is walked");
  if (sheared && sheared->primitives.size() == 1) {
    // (0,1,0) -> shear (1,1,0) -> scale (2,2,0); and (1,0,0) stays (2,0,0).
    check(pointNear(sheared->primitives[0].world, {0.0F, 1.0F, 0.0F}, 2.0, 2.0, 0.0),
          "the shear is kept");
    check(pointNear(sheared->primitives[0].world, {1.0F, 0.0F, 0.0F}, 2.0, 0.0, 0.0),
          "the shear leaves x alone");
  }
}

void testWorldSceneSelection() {
  // Two scenes: scene 0 has node 0, scene 1 has node 1. Node 2 is in none of them.
  asset::ModelData model = skeleton(3);
  for (std::size_t i = 0; i < 3; ++i) {
    model.nodes[i].mesh = 1;
    model.nodes[i].transform = trsAt(static_cast<float>(i + 1), 0.0F, 0.0F);
  }
  model.scenes = {{"a", {0}}, {"b", {1}}};
  const auto first = bridge::worldPlacements(model);
  check(first && first->scene == std::optional<std::size_t>{0} && first->primitives.size() == 1 &&
            first->primitives[0].node == 0,
        "no default scene: scenes[0]");
  model.default_scene = 1;
  const auto second = bridge::worldPlacements(model);
  check(second && second->scene == std::optional<std::size_t>{1} &&
            second->primitives.size() == 1 && second->primitives[0].node == 1 &&
            pointNear(second->primitives[0].world, {0.0F, 0.0F, 0.0F}, 2.0, 0.0, 0.0),
        "default_scene is used, node 2 is in no scene");
  // Several roots keep the order of the scene.
  model.scenes[1].roots = {2, 0};
  const auto order = bridge::worldPlacements(model);
  check(order && order->primitives.size() == 2 && order->primitives[0].node == 2 &&
            order->primitives[1].node == 0,
        "roots are visited in the scene's order");
}

void testWorldDeepAndPreOrder() {
  // A chain of 200000 nodes (an explicit stack: no recursion limit), each one unit up in +Y.
  constexpr std::size_t depth = 200000;
  asset::ModelData chain = skeleton(depth);
  for (std::size_t i = 0; i < depth; ++i) {
    chain.nodes[i].transform = trsAt(0.0F, 1.0F, 0.0F);
    if (i + 1 < depth)
      chain.nodes[i].children = {i + 1};
  }
  chain.nodes[depth - 1].mesh = 1;
  const auto result = bridge::worldPlacements(chain);
  check(result && result->primitives.size() == 1 &&
            pointNear(result->primitives[0].world, {0.0F, 0.0F, 0.0F}, 0.0,
                      static_cast<double>(depth), 0.0),
        "a very deep chain accumulates exactly");

  // Pre-order with siblings: 0 -> (1 -> 3, 2).
  asset::ModelData tree = skeleton(4);
  tree.nodes[0].children = {1, 2};
  tree.nodes[1].children = {3};
  for (auto &node : tree.nodes)
    node.mesh = 1;
  const auto walked = bridge::worldPlacements(tree);
  check(walked && walked->primitives.size() == 4 && walked->primitives[0].node == 0 &&
            walked->primitives[1].node == 1 && walked->primitives[2].node == 3 &&
            walked->primitives[3].node == 2,
        "depth-first pre-order, children in order");
}

void testWorldErrors() {
  using asset::ModelDataError;
  const auto fails = [](const asset::ModelData &model, ModelDataError code) {
    const auto result = bridge::worldPlacements(model);
    return rendering_test::hasForeignError(result, code);
  };
  asset::ModelData good = skeleton(2);
  good.nodes[0].children = {1};
  good.nodes[1].mesh = 0;
  good.nodes[1].light = 0;
  good.scenes = {{"s", {0}}};
  check(static_cast<bool>(bridge::worldPlacements(good)), "the base model of the error cases");

  const auto mutated = [&](auto &&change) {
    asset::ModelData m = good;
    change(m);
    return m;
  };
  check(fails(mutated([](asset::ModelData &m) { m.default_scene = 1; }),
              ModelDataError::index_out_of_range),
        "default_scene out of range");
  check(fails(mutated([](asset::ModelData &m) { m.scenes[0].roots = {5}; }),
              ModelDataError::index_out_of_range),
        "scene root out of range");
  check(fails(mutated([](asset::ModelData &m) { m.nodes[0].children = {1, 9}; }),
              ModelDataError::index_out_of_range),
        "child out of range");
  check(fails(mutated([](asset::ModelData &m) {
                m.scenes.clear();
                m.nodes[0].children = {9};
              }),
              ModelDataError::index_out_of_range),
        "child out of range, no scene");
  check(fails(mutated([](asset::ModelData &m) { m.nodes[1].mesh = 2; }),
              ModelDataError::index_out_of_range),
        "node mesh out of range");
  check(fails(mutated([](asset::ModelData &m) { m.nodes[1].light = 1; }),
              ModelDataError::index_out_of_range),
        "node light out of range");
  check(fails(mutated([](asset::ModelData &m) { m.model_meshes[0].primitives = {0, 7}; }),
              ModelDataError::index_out_of_range),
        "mesh primitive out of range");
  check(fails(mutated([](asset::ModelData &m) { m.primitives[1].mesh = 3; }),
              ModelDataError::index_out_of_range),
        "primitive geometry out of range");
  check(fails(mutated([](asset::ModelData &m) { m.primitives[0].material = 2; }),
              ModelDataError::index_out_of_range),
        "primitive material out of range");
  check(fails(mutated([](asset::ModelData &m) { m.nodes[1].children = {0}; }),
              ModelDataError::multiple_parents),
        "a cycle through the root is reached twice");
  check(fails(mutated([](asset::ModelData &m) { m.scenes[0].roots = {0, 0}; }),
              ModelDataError::multiple_parents),
        "a repeated root");
  check(fails(mutated([](asset::ModelData &m) { m.scenes[0].roots = {0, 1}; }),
              ModelDataError::multiple_parents),
        "a root that is also a child");
  check(fails(mutated([](asset::ModelData &m) {
                m.nodes.resize(3);
                m.nodes[0].children = {1, 2};
                m.nodes[2].children = {1};
              }),
              ModelDataError::multiple_parents),
        "a node with two parents");
}
} // namespace

int main() {
  rendering_test::test_name = "integration.asset_rendering";
  testTrs();
  testMatrixAndNode();
  testDirectional();
  testPoint();
  testSpot();
  testGltfLikeNode();
  testErrors();
  testMaterialDefaults();
  testMaterialFields();
  testMaterialAlphaModes();
  testMaterialTextureTransform();
  testMaterialIgnoredExtensions();
  testMaterialErrors();
  testWorldEmptyAndNoScene();
  testWorldHierarchy();
  testWorldSceneSelection();
  testWorldDeepAndPreOrder();
  testWorldErrors();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: asset_rendering=PASS\n", rendering_test::test_name);
  return 0;
}
