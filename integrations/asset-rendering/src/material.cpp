#include <terreate/integration/asset_rendering/material.hpp>

#include <expected>
#include <optional>
#include <utility>

#include <terreate/core/error.hpp>
#include <terreate/rendering/rendering_error.hpp>

namespace terreate::integration::asset_rendering {
namespace {

using rendering::RenderingError;

std::optional<rendering::TextureSlot> toSlot(const std::optional<asset::TextureRef> &ref,
                                             rendering::TextureRole role) {
  if (!ref)
    return std::nullopt;
  rendering::TextureSlot slot;
  slot.texture = ref->texture;
  slot.texcoord = ref->texcoord;
  if (ref->transform) {
    rendering::TextureTransform transform;
    transform.offset = ref->transform->offset;
    transform.rotation = ref->transform->rotation;
    transform.scale = ref->transform->scale;
    slot.transform = transform;
  }
  slot.role = role;
  return slot;
}

constexpr std::uint16_t bit(IgnoredExtension extension) {
  return static_cast<std::uint16_t>(extension);
}

constexpr IgnoredExtension all_extensions[] = {
    IgnoredExtension::ior,          IgnoredExtension::specular,
    IgnoredExtension::transmission, IgnoredExtension::volume,
    IgnoredExtension::clearcoat,    IgnoredExtension::sheen,
    IgnoredExtension::iridescence,  IgnoredExtension::dispersion,
    IgnoredExtension::anisotropy,   IgnoredExtension::diffuse_transmission,
};

} // namespace

auto name(IgnoredExtension extension) noexcept -> std::string_view {
  switch (extension) {
  case IgnoredExtension::ior:
    return "KHR_materials_ior";
  case IgnoredExtension::specular:
    return "KHR_materials_specular";
  case IgnoredExtension::transmission:
    return "KHR_materials_transmission";
  case IgnoredExtension::volume:
    return "KHR_materials_volume";
  case IgnoredExtension::clearcoat:
    return "KHR_materials_clearcoat";
  case IgnoredExtension::sheen:
    return "KHR_materials_sheen";
  case IgnoredExtension::iridescence:
    return "KHR_materials_iridescence";
  case IgnoredExtension::dispersion:
    return "KHR_materials_dispersion";
  case IgnoredExtension::anisotropy:
    return "KHR_materials_anisotropy";
  case IgnoredExtension::diffuse_transmission:
    return "KHR_materials_diffuse_transmission";
  }
  return {};
}

auto list(IgnoredExtensions extensions) -> std::vector<IgnoredExtension> {
  std::vector<IgnoredExtension> result;
  for (const IgnoredExtension extension : all_extensions)
    if (extensions.has(extension))
      result.push_back(extension);
  return result;
}

auto ignoredExtensions(const asset::MaterialData &m) noexcept -> IgnoredExtensions {
  IgnoredExtensions set;
  if (m.ior)
    set.bits |= bit(IgnoredExtension::ior);
  if (m.specular)
    set.bits |= bit(IgnoredExtension::specular);
  if (m.transmission)
    set.bits |= bit(IgnoredExtension::transmission);
  if (m.volume)
    set.bits |= bit(IgnoredExtension::volume);
  if (m.clearcoat)
    set.bits |= bit(IgnoredExtension::clearcoat);
  if (m.sheen)
    set.bits |= bit(IgnoredExtension::sheen);
  if (m.iridescence)
    set.bits |= bit(IgnoredExtension::iridescence);
  if (m.dispersion)
    set.bits |= bit(IgnoredExtension::dispersion);
  if (m.anisotropy)
    set.bits |= bit(IgnoredExtension::anisotropy);
  if (m.diffuse_transmission)
    set.bits |= bit(IgnoredExtension::diffuse_transmission);
  return set;
}

auto toMaterial(const asset::MaterialData &m) -> Result<MaterialConversion> {
  rendering::Material material = rendering::defaultMaterial();
  material.base_color_factor = m.base_color_factor;
  material.base_color_texture = toSlot(m.base_color_texture, rendering::TextureRole::srgb_color);
  material.metallic_factor = m.metallic_factor;
  material.roughness_factor = m.roughness_factor;
  material.metallic_roughness_texture =
      toSlot(m.metallic_roughness_texture, rendering::TextureRole::linear_data);
  material.normal_texture = toSlot(m.normal_texture, rendering::TextureRole::normal_map);
  material.normal_scale = m.normal_scale;
  material.occlusion_texture = toSlot(m.occlusion_texture, rendering::TextureRole::linear_data);
  material.occlusion_strength = m.occlusion_strength;
  material.emissive_factor = {m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]};
  material.emissive_texture = toSlot(m.emissive_texture, rendering::TextureRole::srgb_color);
  material.emissive_strength = m.emissive_strength;
  material.alpha_cutoff = m.alpha_cutoff;
  material.double_sided = m.double_sided;
  material.unlit = m.unlit;
  switch (m.alpha_mode) {
  case asset::MaterialAlphaMode::opaque:
    material.alpha_mode = rendering::AlphaMode::opaque;
    break;
  case asset::MaterialAlphaMode::mask:
    material.alpha_mode = rendering::AlphaMode::mask;
    break;
  case asset::MaterialAlphaMode::blend:
    material.alpha_mode = rendering::AlphaMode::blend;
    break;
  default:
    // An unnamed value stays the invalid 0 of rendering::AlphaMode, which validate reports.
    material.alpha_mode = rendering::AlphaMode{};
    break;
  }
  if (auto valid = rendering::validate(material); !valid)
    return std::unexpected(std::move(valid.error()));
  return MaterialConversion{std::move(material), ignoredExtensions(m)};
}

} // namespace terreate::integration::asset_rendering
