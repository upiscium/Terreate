#include <terreate/rendering/material.hpp>

#include <array>
#include <expected>
#include <string>

#include "make_error.hpp"

namespace terreate::rendering {
namespace {

using detail::makeError;

constexpr const char *operation = "rendering::validate(Material)";

bool finite(float v) { return geometry::isFinite(v); }

template <std::size_t N> bool finite(const std::array<float, N> &values) {
  for (const float v : values)
    if (!finite(v))
      return false;
  return true;
}

bool inUnit(float v) { return v >= 0.0F && v <= 1.0F; }

template <std::size_t N> bool inUnit(const std::array<float, N> &values) {
  for (const float v : values)
    if (!inUnit(v))
      return false;
  return true;
}

bool named(AlphaMode mode) {
  return mode == AlphaMode::opaque || mode == AlphaMode::mask || mode == AlphaMode::blend;
}

bool named(TextureRole role) {
  return role == TextureRole::srgb_color || role == TextureRole::linear_data ||
         role == TextureRole::normal_map;
}

// One slot of the material with the role its place requires.
struct Place {
  const std::optional<TextureSlot> *slot;
  TextureRole role;
  const char *field;
};

std::array<Place, 5> places(const Material &m) {
  return {{
      {&m.base_color_texture, TextureRole::srgb_color, "base_color_texture"},
      {&m.metallic_roughness_texture, TextureRole::linear_data, "metallic_roughness_texture"},
      {&m.normal_texture, TextureRole::normal_map, "normal_texture"},
      {&m.occlusion_texture, TextureRole::linear_data, "occlusion_texture"},
      {&m.emissive_texture, TextureRole::srgb_color, "emissive_texture"},
  }};
}

Result<void> fail(RenderingError code, const std::string &what, const char *problem) {
  return std::unexpected(makeError(code, operation, what + " " + problem));
}

} // namespace

auto defaultMaterial() noexcept -> Material {
  Material m;
  m.base_color_factor = {1.0F, 1.0F, 1.0F, 1.0F};
  m.base_color_texture = std::nullopt;
  m.metallic_factor = 1.0F;
  m.roughness_factor = 1.0F;
  m.metallic_roughness_texture = std::nullopt;
  m.normal_texture = std::nullopt;
  m.normal_scale = 1.0F;
  m.occlusion_texture = std::nullopt;
  m.occlusion_strength = 1.0F;
  m.emissive_factor = {0.0F, 0.0F, 0.0F};
  m.emissive_texture = std::nullopt;
  m.emissive_strength = 1.0F;
  m.alpha_mode = AlphaMode::opaque;
  m.alpha_cutoff = 0.5F;
  m.double_sided = false;
  m.unlit = false;
  return m;
}

auto validate(const Material &m) -> Result<void> {
  constexpr RenderingError non_finite = RenderingError::non_finite_input;
  constexpr const char *nan_text = "is NaN or infinite";
  if (!finite(m.base_color_factor))
    return fail(non_finite, "base_color_factor", nan_text);
  if (!finite(m.metallic_factor))
    return fail(non_finite, "metallic_factor", nan_text);
  if (!finite(m.roughness_factor))
    return fail(non_finite, "roughness_factor", nan_text);
  if (!finite(m.normal_scale))
    return fail(non_finite, "normal_scale", nan_text);
  if (!finite(m.occlusion_strength))
    return fail(non_finite, "occlusion_strength", nan_text);
  if (!finite(m.emissive_factor))
    return fail(non_finite, "emissive_factor", nan_text);
  if (!finite(m.emissive_strength))
    return fail(non_finite, "emissive_strength", nan_text);
  if (!finite(m.alpha_cutoff))
    return fail(non_finite, "alpha_cutoff", nan_text);
  const auto all_places = places(m);
  for (const Place &place : all_places) {
    if (*place.slot && (*place.slot)->transform) {
      const TextureTransform &t = *(*place.slot)->transform;
      if (!finite(t.offset) || !finite(t.rotation) || !finite(t.scale))
        return fail(non_finite, std::string(place.field) + ".transform", nan_text);
    }
  }

  if (!named(m.alpha_mode))
    return fail(RenderingError::invalid_option, "alpha_mode", "is not a named value");
  for (const Place &place : all_places)
    if (*place.slot && !named((*place.slot)->role))
      return fail(RenderingError::invalid_option, std::string(place.field) + ".role",
                  "is not a named value");

  constexpr RenderingError bad = RenderingError::invalid_material_value;
  if (!inUnit(m.base_color_factor))
    return fail(bad, "base_color_factor", "is outside 0..1");
  if (!inUnit(m.metallic_factor))
    return fail(bad, "metallic_factor", "is outside 0..1");
  if (!inUnit(m.roughness_factor))
    return fail(bad, "roughness_factor", "is outside 0..1");
  if (!inUnit(m.emissive_factor))
    return fail(bad, "emissive_factor", "is outside 0..1");
  if (m.emissive_strength < 0.0F)
    return fail(bad, "emissive_strength", "is negative");
  if (!inUnit(m.occlusion_strength))
    return fail(bad, "occlusion_strength", "is outside 0..1");
  if (m.alpha_cutoff < 0.0F)
    return fail(bad, "alpha_cutoff", "is negative");

  for (const Place &place : all_places)
    if (*place.slot && (*place.slot)->role != place.role)
      return fail(RenderingError::invalid_texture_slot, std::string(place.field) + ".role",
                  "is not the role of this place");
  return {};
}

} // namespace terreate::rendering
