#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_TEXTURE_UPLOAD_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_TEXTURE_UPLOAD_HPP

#include <cstdint>
#include <system_error>

#include <terreate/asset/image_data.hpp>
#include <terreate/asset/model_data.hpp>
#include <terreate/core/result.hpp>
#include <terreate/graphics/sampler.hpp>

/// Small, pure helpers that put an Asset texture on the GPU by the ROLE of its slot (base colour,
/// metallic-roughness, normal, ...) instead of by whatever the decoder guessed. They sit next to
/// `image_upload.hpp`: nothing here creates a Vulkan object, records a command, uploads, waits or
/// generates mips. The usual explicit steps (`planImageUpload`, `createImage`,
/// `imageUploadItems`) take the `asset::ImageData` returned by `withTextureRole`, and
/// `samplerDescription` gives plain data for `graphics::createSampler`.
///
/// `TextureRole` has the same meaning as `terreate::rendering::TextureRole`; this Integration
/// cannot include Rendering, so it has its own enumeration.
namespace terreate::integration::asset_graphics {

/// How the texture of a material slot is meant to be read. Value 0 is invalid.
enum class TextureRole : std::uint8_t {
  /// Colour data stored sRGB-encoded (for example base colour, emissive); sampled as sRGB.
  srgb_color = 1,
  /// Data used as stored, linearly (for example metallic-roughness, occlusion).
  linear_data,
  /// A tangent-space normal map, stored linearly.
  normal_map,
};

/// The failures of the texture helpers. Values start at 1; new values are appended.
enum class TextureUploadError : std::uint8_t {
  /// The role is not one of the `TextureRole` enumerators (0 or beyond `normal_map`).
  invalid_role = 1,
  /// The pixel format does not allow the interpretation the role implies (the rules of
  /// `asset::validate`: sRGB needs an 8-bit format; a normal map needs an integer format with at
  /// least two components; float formats are linear only).
  role_not_allowed,
};

/// The category of TextureUploadError codes (name
/// "terreate.integration.asset_graphics.texture_upload").
[[nodiscard]] auto texture_upload_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a TextureUploadError.
[[nodiscard]] auto make_error_code(TextureUploadError error) noexcept -> std::error_code;

/// The interpretation of the pixel bytes a role implies: srgb_color is `srgb`, linear_data is
/// `linear`, normal_map is `normal_map`. An undefined role gives `linear` (the caller of the
/// checked functions below gets `invalid_role` instead).
[[nodiscard]] constexpr auto interpretationFor(TextureRole role) noexcept
    -> asset::ColorInterpretation {
  switch (role) {
  case TextureRole::srgb_color:
    return asset::ColorInterpretation::srgb;
  case TextureRole::linear_data:
    return asset::ColorInterpretation::linear;
  case TextureRole::normal_map:
    return asset::ColorInterpretation::normal_map;
  }
  return asset::ColorInterpretation::linear;
}

/// The Vulkan format `planImageUpload` chooses for an image of `format` whose interpretation is
/// `interpretationFor(role)`. Pure CPU; nothing is created.
///
/// - r8, rg8, rgba8: srgb_color gives R8_SRGB, R8G8_SRGB, R8G8B8A8_SRGB; linear_data and
///   normal_map (rg8, rgba8 only) give the UNORM format.
/// - r16, rg16, rgba16: R16_UNORM, R16G16_UNORM, R16G16B16A16_UNORM (linear_data; normal_map with
///   rg16, rgba16).
/// - r32f, rg32f, rgba32f: R32_SFLOAT, R32G32_SFLOAT, R32G32B32A32_SFLOAT (linear_data only).
///
/// Errors, checked in this order: `TextureUploadError::invalid_role` (undefined role);
/// `TextureUploadError::role_not_allowed` (the format does not allow the interpretation);
/// `ImageUploadError::unsupported_format` (rgb8, which has no portable Vulkan format).
[[nodiscard]] auto textureFormat(asset::PixelFormat format, TextureRole role)
    -> terreate::Result<vk::Format>;

/// Gives `image` the interpretation of `role` and checks the result. THE ROLE WINS over whatever
/// `ImageData::interpretation` the decoder set: a PNG decoded as srgb that is used as a
/// metallic-roughness texture (`linear_data`) becomes linear, so `planImageUpload` then chooses a
/// UNORM format.
///
/// On a mismatch no pixel is converted and no byte changes; only the way the bytes are interpreted
/// (and with it the Vulkan format of the plan) changes. The result is checked with
/// `asset::validate`; its `asset::ImageDataError` (for example `interpretation_not_allowed` for
/// srgb_color on a 16-bit image or normal_map on a float image) is returned unchanged. An
/// undefined role gives `TextureUploadError::invalid_role`.
///
/// `image` is taken by value: move it in (`withTextureRole(std::move(image), role)`) to avoid a
/// copy of the pixels; the returned image then owns the very same buffer. On error the image is
/// gone; pass a copy if it is still needed. Nothing is uploaded and no mips are generated: the
/// `MipGeneration` stays the caller's explicit choice in `ImageUploadDescription`.
[[nodiscard]] auto withTextureRole(asset::ImageData image, TextureRole role)
    -> terreate::Result<asset::ImageData>;

/// The plain `graphics::SamplerDescription` for `sampler`. Pure; no sampler is created.
///
/// - `min_filter`, `mag_filter`: nearest or linear to `vk::Filter::eNearest` or `eLinear`.
/// - `mipmap_mode`: `none` is `eNearest` with `min_lod` 0 and `max_lod` 0 (the base level only);
///   `nearest` is `eNearest` and `linear` is `eLinear`, both with `min_lod` 0 and `max_lod` =
///   `vk::LodClampNone` when `mip_levels` is 0, otherwise `mip_levels - 1`.
/// - `wrap_u`, `wrap_v`: repeat, mirrored_repeat, clamp_to_edge to `eRepeat`, `eMirroredRepeat`,
///   `eClampToEdge`; `address_mode_w` is `eClampToEdge`.
/// - No anisotropy, no compare, `mip_lod_bias` 0, the default border colour, normalized
///   coordinates.
///
/// `asset::SamplerData{}` (all defaults: linear, linear, linear mipmaps, repeat) is the glTF
/// "no sampler" default an application can use for a texture without a sampler. Anisotropy and the
/// other fields stay editable in the returned plain data before `graphics::createSampler`.
/// `mip_levels` is the level count of the image the sampler is used with (0 for "no limit").
[[nodiscard]] auto samplerDescription(const asset::SamplerData &sampler,
                                      std::uint32_t mip_levels = 0) -> graphics::SamplerDescription;

} // namespace terreate::integration::asset_graphics

namespace std {
/// Lets TextureUploadError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::TextureUploadError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_TEXTURE_UPLOAD_HPP
