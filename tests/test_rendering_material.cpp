// #289 part 1: the CPU PBR material (material.hpp). CPU-only: this test links Terreate::Rendering
// (and so Geometry and Core) and nothing else. Expected values are written by hand: the defaults
// table is pinned member by member against the glTF 2.0 specification, and every validation error
// and the order of the errors are exercised. Conventions: docs/architecture/rendering.md.
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/rendering_error.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <type_traits>

#include "rendering_test_support.hpp"

namespace {
using namespace terreate::rendering;
using rendering_test::check;
using rendering_test::hasError;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

static_assert(std::is_aggregate_v<Material>);
static_assert(std::is_aggregate_v<TextureSlot>);

TextureSlot slot(TextureRole role, std::size_t texture = 0) {
  TextureSlot s;
  s.texture = texture;
  s.role = role;
  return s;
}

// A material with every slot set to the role of its place.
Material full() {
  Material m = defaultMaterial();
  m.base_color_texture = slot(TextureRole::srgb_color, 1);
  m.metallic_roughness_texture = slot(TextureRole::linear_data, 2);
  m.normal_texture = slot(TextureRole::normal_map, 3);
  m.occlusion_texture = slot(TextureRole::linear_data, 4);
  m.emissive_texture = slot(TextureRole::srgb_color, 5);
  return m;
}

// ---------------------------------------------------------------------------------------------

void testDefaults() {
  const Material m = defaultMaterial();
  // The glTF 2.0 default material, one row per member of the table in material.hpp.
  check(m.base_color_factor == Color4{1.0F, 1.0F, 1.0F, 1.0F}, "base colour factor (1,1,1,1)");
  check(m.metallic_factor == 1.0F, "metallic factor 1");
  check(m.roughness_factor == 1.0F, "roughness factor 1");
  check(m.normal_scale == 1.0F, "normal scale 1");
  check(m.occlusion_strength == 1.0F, "occlusion strength 1");
  check(m.emissive_factor == Vec3{0.0F, 0.0F, 0.0F}, "emissive factor (0,0,0)");
  check(m.emissive_strength == 1.0F, "emissive strength 1");
  check(m.alpha_mode == AlphaMode::opaque, "alpha mode opaque");
  check(m.alpha_cutoff == 0.5F, "alpha cutoff 0.5");
  check(!m.double_sided, "single sided");
  check(!m.unlit, "lit");
  check(!m.base_color_texture && !m.metallic_roughness_texture && !m.normal_texture &&
            !m.occlusion_texture && !m.emissive_texture,
        "no texture slot");
  check(static_cast<bool>(validate(m)), "the default material is valid");
  check(defaultMaterial() == m, "the factory is deterministic");

  // The struct's own numeric defaults are the same numbers; only the policy enum has none.
  const Material raw;
  check(raw.alpha_mode == AlphaMode{}, "a bare Material has no alpha mode");
  check(static_cast<std::uint8_t>(raw.alpha_mode) == 0, "the missing alpha mode is 0");
  Material same = raw;
  same.alpha_mode = AlphaMode::opaque;
  check(same == m, "the members other than alpha_mode default to glTF's values");
  check(hasError(validate(raw), RenderingError::invalid_option),
        "a material without an alpha mode is invalid");

  // Enum values are fixed (they are part of the contract).
  check(static_cast<int>(AlphaMode::opaque) == 1 && static_cast<int>(AlphaMode::mask) == 2 &&
            static_cast<int>(AlphaMode::blend) == 3,
        "AlphaMode values");
  check(static_cast<int>(TextureRole::srgb_color) == 1 &&
            static_cast<int>(TextureRole::linear_data) == 2 &&
            static_cast<int>(TextureRole::normal_map) == 3,
        "TextureRole values");
  check(static_cast<std::uint8_t>(TextureSlot{}.role) == 0, "a bare slot has no role");
  const TextureTransform t;
  check(t.offset == std::array<float, 2>{0.0F, 0.0F} && t.rotation == 0.0F &&
            t.scale == std::array<float, 2>{1.0F, 1.0F} && !t.texcoord,
        "the default texture transform is the identity");
}

void testValid() {
  check(static_cast<bool>(validate(full())), "every slot with its own role is valid");

  // Boundary values of the ranges are valid.
  Material m = defaultMaterial();
  m.base_color_factor = {0.0F, 1.0F, 0.0F, 1.0F};
  m.metallic_factor = 0.0F;
  m.roughness_factor = 0.0F;
  m.occlusion_strength = 0.0F;
  m.emissive_factor = {1.0F, 0.0F, 1.0F};
  m.emissive_strength = 0.0F;
  m.alpha_cutoff = 0.0F;
  check(static_cast<bool>(validate(m)), "the ends of every range are valid");
  m.emissive_strength = 1000.0F;
  m.alpha_cutoff = 7.0F;
  m.normal_scale = -3.0F;
  check(static_cast<bool>(validate(m)),
        "emissive strength and alpha cutoff are not capped, normal scale may be negative");
  m.alpha_mode = AlphaMode::mask;
  check(static_cast<bool>(validate(m)), "mask is valid");
  m.alpha_mode = AlphaMode::blend;
  check(static_cast<bool>(validate(m)), "blend is valid");

  // The texture index and the texcoord set are the application's: any value is accepted.
  Material big = defaultMaterial();
  TextureSlot s = slot(TextureRole::srgb_color, std::numeric_limits<std::size_t>::max());
  s.texcoord = std::numeric_limits<std::uint32_t>::max();
  big.base_color_texture = s;
  check(static_cast<bool>(validate(big)), "any texture index and texcoord is accepted");

  // A zero scale of a transform is a valid transform.
  TextureTransform zero;
  zero.scale = {0.0F, 0.0F};
  Material z = defaultMaterial();
  z.base_color_texture = slot(TextureRole::srgb_color);
  z.base_color_texture->transform = zero;
  check(static_cast<bool>(validate(z)), "a zero scale is accepted");
}

void testEffectiveTexcoord() {
  TextureSlot s = slot(TextureRole::srgb_color);
  s.texcoord = 2;
  check(effectiveTexcoord(s) == 2, "no transform: the slot's set");
  s.transform = TextureTransform{};
  check(effectiveTexcoord(s) == 2, "a transform without an override: the slot's set");
  s.transform->texcoord = 5;
  check(effectiveTexcoord(s) == 5, "the transform's set replaces the slot's");
  s.transform->texcoord = 0;
  check(effectiveTexcoord(s) == 0, "an override of 0 is an override");
  static_assert(effectiveTexcoord(TextureSlot{}) == 0);
}

// Each value below is just outside its range, with the code it gets.
void testRanges() {
  const auto with = [](auto &&edit) {
    Material m = defaultMaterial();
    edit(m);
    return validate(m);
  };
  const RenderingError bad = RenderingError::invalid_material_value;
  for (int i = 0; i < 4; ++i) {
    check(hasError(with([i](Material &m) { m.base_color_factor[i] = -0.01F; }), bad),
          "base colour component below 0");
    check(hasError(with([i](Material &m) { m.base_color_factor[i] = 1.01F; }), bad),
          "base colour component above 1");
  }
  for (int i = 0; i < 3; ++i) {
    check(hasError(with([i](Material &m) { m.emissive_factor[i] = -0.01F; }), bad),
          "emissive component below 0");
    check(hasError(with([i](Material &m) { m.emissive_factor[i] = 1.01F; }), bad),
          "emissive component above 1");
  }
  check(hasError(with([](Material &m) { m.metallic_factor = -0.01F; }), bad), "metallic < 0");
  check(hasError(with([](Material &m) { m.metallic_factor = 1.01F; }), bad), "metallic > 1");
  check(hasError(with([](Material &m) { m.roughness_factor = -0.01F; }), bad), "roughness < 0");
  check(hasError(with([](Material &m) { m.roughness_factor = 1.01F; }), bad), "roughness > 1");
  check(hasError(with([](Material &m) { m.occlusion_strength = -0.01F; }), bad), "occlusion < 0");
  check(hasError(with([](Material &m) { m.occlusion_strength = 1.01F; }), bad), "occlusion > 1");
  check(hasError(with([](Material &m) { m.emissive_strength = -0.01F; }), bad),
        "emissive strength < 0");
  check(hasError(with([](Material &m) { m.alpha_cutoff = -0.01F; }), bad), "alpha cutoff < 0");
}

void testNonFinite() {
  const auto with = [](auto &&edit) {
    Material m = defaultMaterial();
    edit(m);
    return validate(m);
  };
  const RenderingError nf = RenderingError::non_finite_input;
  for (const float v : {kNaN, kInf, -kInf}) {
    check(hasError(with([v](Material &m) { m.base_color_factor[3] = v; }), nf), "base colour");
    check(hasError(with([v](Material &m) { m.metallic_factor = v; }), nf), "metallic");
    check(hasError(with([v](Material &m) { m.roughness_factor = v; }), nf), "roughness");
    check(hasError(with([v](Material &m) { m.normal_scale = v; }), nf), "normal scale");
    check(hasError(with([v](Material &m) { m.occlusion_strength = v; }), nf), "occlusion");
    check(hasError(with([v](Material &m) { m.emissive_factor[2] = v; }), nf), "emissive factor");
    check(hasError(with([v](Material &m) { m.emissive_strength = v; }), nf), "emissive strength");
    check(hasError(with([v](Material &m) { m.alpha_cutoff = v; }), nf), "alpha cutoff");
    // Every transform member of every slot.
    for (int field = 0; field < 5; ++field) {
      Material m = full();
      std::optional<TextureSlot> *slots[] = {&m.base_color_texture, &m.metallic_roughness_texture,
                                             &m.normal_texture, &m.occlusion_texture,
                                             &m.emissive_texture};
      const TextureRole roles[] = {TextureRole::srgb_color, TextureRole::linear_data,
                                   TextureRole::normal_map, TextureRole::linear_data,
                                   TextureRole::srgb_color};
      TextureSlot &target = slots[field]->emplace(slot(roles[field]));
      target.transform = TextureTransform{};
      TextureTransform &tt = *target.transform;
      tt.offset[1] = v;
      check(hasError(validate(m), nf), "transform offset of every slot");
      tt.offset[1] = 0.0F;
      tt.rotation = v;
      check(hasError(validate(m), nf), "transform rotation of every slot");
      tt.rotation = 0.0F;
      tt.scale[0] = v;
      check(hasError(validate(m), nf), "transform scale of every slot");
    }
  }
  // An infinite emissive strength is non-finite, not "out of range".
  check(hasError(with([](Material &m) { m.emissive_strength = kInf; }), nf),
        "infinite strength is non_finite_input");
}

void testSlotRoles() {
  const RenderingError wrong = RenderingError::invalid_texture_slot;
  const auto swap = [](std::optional<TextureSlot> Material::*place, TextureRole role) {
    Material m = defaultMaterial();
    m.*place = slot(role);
    return validate(m);
  };
  using M = Material;
  check(hasError(swap(&M::base_color_texture, TextureRole::linear_data), wrong), "base/linear");
  check(hasError(swap(&M::base_color_texture, TextureRole::normal_map), wrong), "base/normal");
  check(hasError(swap(&M::emissive_texture, TextureRole::linear_data), wrong), "emissive/linear");
  check(hasError(swap(&M::emissive_texture, TextureRole::normal_map), wrong), "emissive/normal");
  check(hasError(swap(&M::metallic_roughness_texture, TextureRole::srgb_color), wrong),
        "metallic-roughness/srgb");
  check(hasError(swap(&M::metallic_roughness_texture, TextureRole::normal_map), wrong),
        "metallic-roughness/normal");
  check(hasError(swap(&M::occlusion_texture, TextureRole::srgb_color), wrong), "occlusion/srgb");
  check(hasError(swap(&M::occlusion_texture, TextureRole::normal_map), wrong), "occlusion/normal");
  check(hasError(swap(&M::normal_texture, TextureRole::srgb_color), wrong), "normal/srgb");
  check(hasError(swap(&M::normal_texture, TextureRole::linear_data), wrong), "normal/linear");
  // A role that is not a named value (0, or a stray number) is invalid_option.
  for (const std::uint8_t raw : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{255}}) {
    Material m = defaultMaterial();
    m.normal_texture = slot(std::bit_cast<TextureRole>(raw));
    check(hasError(validate(m), RenderingError::invalid_option), "an unnamed role");
  }
  Material none = defaultMaterial();
  none.base_color_texture = TextureSlot{};
  check(hasError(validate(none), RenderingError::invalid_option),
        "a slot built without a role is invalid");
  // An unnamed alpha mode.
  for (const std::uint8_t raw : {std::uint8_t{0}, std::uint8_t{4}, std::uint8_t{200}}) {
    Material m = defaultMaterial();
    m.alpha_mode = std::bit_cast<AlphaMode>(raw);
    check(hasError(validate(m), RenderingError::invalid_option), "an unnamed alpha mode");
  }
}

void testErrorOrder() {
  // Non-finite before an unnamed enum before a range before a role mismatch.
  Material m = defaultMaterial();
  m.base_color_texture = slot(TextureRole::normal_map); // role mismatch
  m.metallic_factor = 2.0F;                             // out of range
  m.alpha_mode = AlphaMode{};                           // unnamed
  m.normal_scale = kNaN;                                // non-finite
  check(hasError(validate(m), RenderingError::non_finite_input), "non-finite is first");
  m.normal_scale = 1.0F;
  check(hasError(validate(m), RenderingError::invalid_option), "the unnamed enum is second");
  m.alpha_mode = AlphaMode::blend;
  check(hasError(validate(m), RenderingError::invalid_material_value), "the range is third");
  m.metallic_factor = 1.0F;
  check(hasError(validate(m), RenderingError::invalid_texture_slot), "the role is last");
  m.base_color_texture = slot(TextureRole::srgb_color);
  check(static_cast<bool>(validate(m)), "and then it is valid");

  // A NaN in a later member is reported before an out-of-range earlier one.
  Material n = defaultMaterial();
  n.base_color_factor[0] = 5.0F;
  n.alpha_cutoff = kNaN;
  check(hasError(validate(n), RenderingError::non_finite_input),
        "a NaN anywhere comes before any range");
}

void testErrorValues() {
  // The values are part of the contract: appended at the end.
  check(static_cast<int>(RenderingError::index_out_of_range) == 10, "index_out_of_range is 10");
  check(static_cast<int>(RenderingError::invalid_material_value) == 11,
        "invalid_material_value is 11");
  check(static_cast<int>(RenderingError::invalid_texture_slot) == 12, "invalid_texture_slot is 12");
  check(make_error_code(RenderingError::invalid_material_value).message() ==
            "a material value is out of range",
        "invalid_material_value message");
  check(make_error_code(RenderingError::invalid_texture_slot).message() ==
            "a texture slot does not fit its place in the material",
        "invalid_texture_slot message");
  check(make_error_code(RenderingError::invalid_texture_slot).category() ==
            rendering_error_category(),
        "the category");
}

} // namespace

int main() {
  rendering_test::test_name = "rendering.material";
  testDefaults();
  testValid();
  testEffectiveTexcoord();
  testRanges();
  testNonFinite();
  testSlotRoles();
  testErrorOrder();
  testErrorValues();
  if (rendering_test::failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL (%d)\n", rendering_test::test_name,
                 rendering_test::failures);
    return 1;
  }
  std::printf("%s: material=PASS\n", rendering_test::test_name);
  return 0;
}
