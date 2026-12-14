#ifndef TERREATE_INTEGRATION_ASSET_RENDERING_MATERIAL_HPP
#define TERREATE_INTEGRATION_ASSET_RENDERING_MATERIAL_HPP

#include <cstdint>
#include <string_view>
#include <vector>

#include <terreate/asset/model_data.hpp>
#include <terreate/core/result.hpp>
#include <terreate/rendering/material.hpp>

namespace terreate::integration::asset_rendering {

/// The glTF material extensions of `asset::MaterialData` that the first PBR shader does NOT
/// render (#289 part 1). Each value is one bit of `IgnoredExtensions`. The supported extensions
/// (`KHR_texture_transform`, `KHR_materials_emissive_strength`, `KHR_materials_unlit`) are mapped
/// into `rendering::Material` and never listed here.
enum class IgnoredExtension : std::uint16_t {
  ior = 1U << 0,                  ///< `KHR_materials_ior`
  specular = 1U << 1,             ///< `KHR_materials_specular`
  transmission = 1U << 2,         ///< `KHR_materials_transmission`
  volume = 1U << 3,               ///< `KHR_materials_volume`
  clearcoat = 1U << 4,            ///< `KHR_materials_clearcoat`
  sheen = 1U << 5,                ///< `KHR_materials_sheen`
  iridescence = 1U << 6,          ///< `KHR_materials_iridescence`
  dispersion = 1U << 7,           ///< `KHR_materials_dispersion`
  anisotropy = 1U << 8,           ///< `KHR_materials_anisotropy`
  diffuse_transmission = 1U << 9, ///< `KHR_materials_diffuse_transmission`
};

/// The set of ignored extensions of one material, as a bitmask of `IgnoredExtension` values. A
/// default value is the empty set.
struct IgnoredExtensions {
  std::uint16_t bits = 0;

  /// Whether `extension` is in the set.
  [[nodiscard]] constexpr bool has(IgnoredExtension extension) const noexcept {
    return (bits & static_cast<std::uint16_t>(extension)) != 0;
  }
  /// Whether no extension is in the set.
  [[nodiscard]] constexpr bool empty() const noexcept { return bits == 0; }

  [[nodiscard]] friend bool operator==(const IgnoredExtensions &,
                                       const IgnoredExtensions &) = default;
};

/// The glTF name of an extension ("KHR_materials_ior" and so on); an empty view for a value that
/// is not one of the named ones.
[[nodiscard]] auto name(IgnoredExtension extension) noexcept -> std::string_view;

/// The members of `extensions` in the declaration order of `IgnoredExtension`.
[[nodiscard]] auto list(IgnoredExtensions extensions) -> std::vector<IgnoredExtension>;

/// The extensions present in `material` (its optional member is set) that `toMaterial` does not
/// map. Presence only: the payload is neither read nor validated here. It does not depend on
/// `unlit`: an unlit material still reports its extensions, though Asset says they have no effect
/// on it.
[[nodiscard]] auto ignoredExtensions(const asset::MaterialData &material) noexcept
    -> IgnoredExtensions;

/// What `toMaterial` returns: the material and what was left out.
struct MaterialConversion {
  /// The converted, validated material.
  rendering::Material material;
  /// The extensions that are present in the source and not represented in `material`, so the
  /// application can see what the first PBR shader will not render. Never silently dropped.
  IgnoredExtensions ignored;
};

/// Converts an Asset `MaterialData` into a `rendering::Material` (#289 part 1). CPU only, no
/// Vulkan include, no GPU object, no image is read.
///
/// The mapping is exact: `base_color_factor`, `metallic_factor`, `roughness_factor`,
/// `normal_scale`, `occlusion_strength`, `emissive_factor`, `emissive_strength` (the
/// `KHR_materials_emissive_strength` scale), `alpha_cutoff`, `double_sided` and `unlit`
/// (`KHR_materials_unlit`) are copied; `MaterialAlphaMode` opaque, mask and blend map to the
/// `rendering::AlphaMode` of the same name. Each `TextureRef` becomes a `rendering::TextureSlot`:
/// `texture` (the index into `ModelData::textures`, which becomes the application's texture index
/// as it is) and `texcoord` are copied, `KHR_texture_transform` (`offset`, `rotation`, `scale`) is
/// copied, an empty `std::optional<TextureRef>` stays empty. The transform's own `texCoord` is
/// already folded into `TextureRef::texcoord` by Asset, so the slot's transform `texcoord` stays
/// empty. The `name` is not carried (a `Material` has none).
///
/// The colour-space role of every slot is FIXED BY glTF and set by the bridge, not read from the
/// image: base colour and emissive are `srgb_color`, metallic-roughness and occlusion are
/// `linear_data`, normal is `normal_map`. The bridge does not look at `ImageData::interpretation`
/// (Asset says one image may serve several roles); the GPU layer picks the format of an image from
/// the role of the slot that uses it.
///
/// Extensions that are not mapped (`ior`, `specular`, `transmission`, `volume`, `clearcoat`,
/// `sheen`, `iridescence`, `dispersion`, `anisotropy`, `diffuse_transmission`) are never silently
/// dropped: those present are in `MaterialConversion::ignored`. Their payload (including their
/// texture references) is neither read nor validated by this function; `asset::validate` still
/// checks it.
///
/// The result is `rendering::validate`d, so every error is a `rendering::RenderingError` returned
/// unchanged: `non_finite_input` (a NaN or infinite factor, strength, cutoff or transform value),
/// `invalid_option` (an unnamed `MaterialAlphaMode`), then `invalid_material_value` (a colour
/// component, metallic, roughness or occlusion strength outside 0..1, a negative emissive strength
/// or alpha cutoff). The slot roles are set by the bridge, so `invalid_texture_slot` cannot occur.
///
/// Where the two validations differ: `asset::validate(ModelData)` reports every bad material
/// value, a NaN or infinity included, as `ModelDataError::invalid_material_value`, and an unnamed
/// alpha mode as `invalid_enum`. Rendering separates a non-finite value (`non_finite_input`) from
/// an out-of-range one (`invalid_material_value`) and an unnamed enum is `invalid_option`; the
/// bridge returns Rendering's code unchanged, so a NaN base colour is `non_finite_input` here.
/// Asset's checks that need the whole model are not made here: the texture index is not checked
/// against `ModelData::textures` (`index_out_of_range`; the application owns the table), the
/// extension payloads are not checked, and the texcoord set is not checked against a mesh. A
/// material that `asset::validate` accepts is accepted here (the mapped values are the same
/// checks).
[[nodiscard]] auto toMaterial(const asset::MaterialData &material) -> Result<MaterialConversion>;

} // namespace terreate::integration::asset_rendering

#endif // TERREATE_INTEGRATION_ASSET_RENDERING_MATERIAL_HPP
