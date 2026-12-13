// #286 part 3: the Asset-Rendering Integration (transform.hpp, light.hpp). CPU-only: it links
// Terreate::IntegrationAssetRendering (Asset, Rendering, Geometry, Core) and nothing else. Expected
// values are written by hand: the matrices use rotations whose entries are exact in binary, and
// the directions use the textbook rotation of -Z. There is no golden hash: the conversions are
// copies and calls of Rendering's own, already pinned, functions.
#include <terreate/asset/model_data.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/integration/asset_rendering/light.hpp>
#include <terreate/integration/asset_rendering/transform.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <variant>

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
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: asset_rendering=PASS\n", rendering_test::test_name);
  return 0;
}
