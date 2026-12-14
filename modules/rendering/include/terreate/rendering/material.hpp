#ifndef TERREATE_RENDERING_MATERIAL_HPP
#define TERREATE_RENDERING_MATERIAL_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <terreate/core/result.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>

namespace terreate::rendering {

/// The glTF metallic-roughness material as a THIN CPU-side value (#289 part 1). It holds the
/// RESOLVED numbers a renderer needs and a DESCRIPTION of each texture slot, not images: a slot
/// names a texture by an index of the APPLICATION's own texture table (this module knows no
/// images, no samplers and no Asset type), a texture coordinate set, an optional
/// `KHR_texture_transform` and the colour-space role of the slot. No GPU object, no descriptor,
/// no shader and no upload happens here; binding a `Material` to the GPU is a later part and a
/// custom material or shader path never needs this type.
///
/// The factors are LINEAR values, as in glTF and Asset's `MaterialData`; the colour-space role of
/// a slot says how the TEXTURE of that slot must be interpreted, so that a GPU layer can pick the
/// image format (an sRGB format for `srgb_color`, a UNORM format for the others).

/// A linear RGBA colour (the base colour factor).
using Color4 = std::array<float, 4>;

/// How the texels of a slot's texture are to be read. glTF fixes the role of every slot, so
/// `validate` rejects a slot whose role is not the one of its place in the material. 0 is invalid
/// (a role is required: the slot has no default).
enum class TextureRole : std::uint8_t {
  /// Colour data stored in the sRGB transfer function: the base colour (alpha is linear) and the
  /// emissive slots. A GPU layer reads it through an sRGB format so sampling returns linear.
  srgb_color = 1,
  /// Non-colour data that is used as stored: the metallic-roughness (roughness in green,
  /// metalness in blue) and occlusion (red) slots. Read through a UNORM format.
  linear_data,
  /// A tangent-space normal map: linear, three components decoded as `2 * x - 1`. Read through a
  /// UNORM format, never sRGB.
  normal_map,
};

/// A 2D transform of the texture coordinates (glTF `KHR_texture_transform`): applied to the
/// coordinates of the slot's set before sampling as `uv' = T(offset) * R(rotation) * S(scale) *
/// uv` (scaled, then rotated counter-clockwise about the origin, then translated). The identity is
/// the default. Every value must be finite; a zero scale is allowed (it is a valid, if useless,
/// transform).
struct TextureTransform {
  /// The translation, in texture coordinate units.
  std::array<float, 2> offset{0.0F, 0.0F};
  /// The rotation about the origin, in radians, counter-clockwise.
  float rotation = 0.0F;
  /// The scale along u and v.
  std::array<float, 2> scale{1.0F, 1.0F};
  /// glTF's `texCoord` of the extension: when set, it REPLACES `TextureSlot::texcoord` as the set
  /// that is read. Asset already folds it into `TextureRef::texcoord`, so the Asset bridge leaves
  /// it empty; `effectiveTexcoord` returns the set to read in either case.
  std::optional<std::uint32_t> texcoord;

  [[nodiscard]] friend bool operator==(const TextureTransform &,
                                       const TextureTransform &) = default;
};

/// The description of one texture slot of a material. A material holds `std::optional<TextureSlot>`
/// per place: an empty optional is "no texture" (the factor alone applies).
struct TextureSlot {
  /// An index into the application's own texture table. This module gives it no meaning and never
  /// dereferences it; any value is accepted by `validate`.
  std::size_t texture = 0;
  /// The texture coordinate set (glTF `texCoord`, the `TEXCOORD_n` attribute).
  std::uint32_t texcoord = 0;
  /// The texture coordinate transform, or none for the identity.
  std::optional<TextureTransform> transform;
  /// How the texels are to be read. Required: 0 is invalid. Must be the role of the material
  /// place that holds the slot (see `TextureRole`).
  TextureRole role{};

  [[nodiscard]] friend bool operator==(const TextureSlot &, const TextureSlot &) = default;
};

/// The texture coordinate set that is read for `slot`: the transform's `texcoord` when it names
/// one, else `slot.texcoord`. HOT PATH: no validation, no failure.
[[nodiscard]] constexpr auto effectiveTexcoord(const TextureSlot &slot) noexcept -> std::uint32_t {
  return slot.transform && slot.transform->texcoord ? *slot.transform->texcoord : slot.texcoord;
}

/// How a material's alpha is used (glTF `alphaMode`). Required: 0 is invalid, so a `Material` has
/// no hidden alpha policy; `defaultMaterial()` sets it explicitly. Terreate's values are
/// glTF's names.
enum class AlphaMode : std::uint8_t {
  /// The alpha is ignored; the surface is opaque.
  opaque = 1,
  /// The surface is fully opaque or fully transparent, decided by comparing the alpha with
  /// `Material::alpha_cutoff` (alpha at or above the cutoff is opaque).
  mask,
  /// The alpha blends the surface with what is behind it.
  blend,
};

/// A material. The numeric members have glTF's default values (listed in `defaultMaterial`); the
/// policy member `alpha_mode` has none and is required.
struct Material {
  /// Linear RGBA base colour factor, each component in 0..1. Multiplied with the base colour
  /// texture (role `srgb_color`) when there is one.
  Color4 base_color_factor{1.0F, 1.0F, 1.0F, 1.0F};
  /// The base colour texture slot (role `srgb_color`), or none.
  std::optional<TextureSlot> base_color_texture;
  /// The metalness factor, in 0..1.
  float metallic_factor = 1.0F;
  /// The roughness factor, in 0..1.
  float roughness_factor = 1.0F;
  /// The metallic-roughness texture slot (role `linear_data`: roughness in green, metalness in
  /// blue), or none. Multiplied with the factors.
  std::optional<TextureSlot> metallic_roughness_texture;
  /// The tangent-space normal texture slot (role `normal_map`), or none.
  std::optional<TextureSlot> normal_texture;
  /// The scale of the normal texture's x and y; any finite value.
  float normal_scale = 1.0F;
  /// The occlusion texture slot (role `linear_data`: occlusion in red), or none.
  std::optional<TextureSlot> occlusion_texture;
  /// How strongly the occlusion texture applies, in 0..1.
  float occlusion_strength = 1.0F;
  /// Linear RGB emissive factor, each component in 0..1.
  Vec3 emissive_factor{0.0F, 0.0F, 0.0F};
  /// The emissive texture slot (role `srgb_color`), or none.
  std::optional<TextureSlot> emissive_texture;
  /// The scale of the emissive colour (glTF `KHR_materials_emissive_strength`): the emitted
  /// radiance is `emissive_factor * emissive_texture * emissive_strength`, so emission can exceed
  /// 1. Finite and at least 0; 1 is the value without the extension.
  float emissive_strength = 1.0F;
  /// How alpha is used. Required: 0 is invalid.
  AlphaMode alpha_mode{};
  /// The alpha threshold of `AlphaMode::mask`; finite and at least 0. Stored and validated for
  /// every mode, read only for `mask`.
  float alpha_cutoff = 0.5F;
  /// Whether back faces are drawn too (and shaded with the flipped normal).
  bool double_sided = false;
  /// glTF `KHR_materials_unlit`: the surface shows its base colour (factor, texture and vertex
  /// colour) without lighting; the lighting members are kept but have no effect.
  bool unlit = false;

  [[nodiscard]] friend bool operator==(const Material &, const Material &) = default;
};

/// glTF's default material, every value written out (the numbers of the glTF 2.0 specification
/// for a material with no property set, and of `asset::MaterialData{}`):
///
/// | member | value |
/// | --- | --- |
/// | `base_color_factor` | `(1, 1, 1, 1)` |
/// | `metallic_factor` | 1 |
/// | `roughness_factor` | 1 |
/// | `normal_scale` | 1 |
/// | `occlusion_strength` | 1 |
/// | `emissive_factor` | `(0, 0, 0)` |
/// | `emissive_strength` | 1 |
/// | `alpha_mode` | `AlphaMode::opaque` |
/// | `alpha_cutoff` | 0.5 |
/// | `double_sided` | false |
/// | `unlit` | false |
/// | every texture slot | none |
///
/// The result passes `validate`.
[[nodiscard]] auto defaultMaterial() noexcept -> Material;

/// Checks the invariants documented on the members and returns the first violation. Order:
///  1. `non_finite_input`: a NaN or infinite factor, scale, strength, cutoff, or texture transform
///     value (infinity in any of them, including `alpha_cutoff` and `emissive_strength`).
///  2. `invalid_option`: `alpha_mode` or a slot's `role` is not a named value.
///  3. `invalid_material_value`: a colour component, `metallic_factor`, `roughness_factor`,
///     `occlusion_strength` outside 0..1; a negative `emissive_strength` or `alpha_cutoff`.
///  4. `invalid_texture_slot`: a slot whose `role` is not the role of its place (`srgb_color` for
///     the base colour and emissive slots, `linear_data` for metallic-roughness and occlusion,
///     `normal_map` for the normal slot).
/// The texture index and the texcoord set are not checked: they belong to the application.
/// These are the limits of Asset's validation of `MaterialData`, with the separation of
/// non-finite from out-of-range values that Rendering makes everywhere.
[[nodiscard]] auto validate(const Material &material) -> Result<void>;

} // namespace terreate::rendering

#endif // TERREATE_RENDERING_MATERIAL_HPP
