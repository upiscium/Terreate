#include <terreate/integration/asset_graphics/texture_upload.hpp>

#include <new>
#include <string>
#include <utility>

#include <terreate/integration/asset_graphics/image_upload.hpp>

namespace terreate::integration::asset_graphics {
namespace {

class TextureUploadErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.texture_upload";
  }
  std::string message(int value) const override {
    switch (static_cast<TextureUploadError>(value)) {
    case TextureUploadError::invalid_role:
      return "the texture role is not defined";
    case TextureUploadError::role_not_allowed:
      return "the pixel format does not allow the interpretation of the role";
    }
    return "unknown texture upload error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned.
template <typename E> terreate::Error fail(E error, const char *operation, const char *detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

bool roleDefined(TextureRole role) noexcept {
  return role == TextureRole::srgb_color || role == TextureRole::linear_data ||
         role == TextureRole::normal_map;
}

// The rules of asset::validate for interpretation against format.
bool interpretationAllowed(asset::PixelFormat format,
                           asset::ColorInterpretation interpretation) noexcept {
  switch (interpretation) {
  case asset::ColorInterpretation::srgb:
    return asset::componentSize(format) == 1;
  case asset::ColorInterpretation::linear:
    return true;
  case asset::ColorInterpretation::normal_map:
    return !asset::isFloat(format) && asset::componentCount(format) >= 2;
  }
  return false;
}

vk::Filter toFilter(asset::SamplerFilter filter) noexcept {
  return filter == asset::SamplerFilter::nearest ? vk::Filter::eNearest : vk::Filter::eLinear;
}

vk::SamplerAddressMode toAddress(asset::SamplerWrap wrap) noexcept {
  switch (wrap) {
  case asset::SamplerWrap::repeat:
    return vk::SamplerAddressMode::eRepeat;
  case asset::SamplerWrap::mirrored_repeat:
    return vk::SamplerAddressMode::eMirroredRepeat;
  case asset::SamplerWrap::clamp_to_edge:
    return vk::SamplerAddressMode::eClampToEdge;
  }
  return vk::SamplerAddressMode::eClampToEdge;
}

} // namespace

const std::error_category &texture_upload_error_category() noexcept {
  static const TextureUploadErrorCategory category;
  return category;
}
std::error_code make_error_code(TextureUploadError error) noexcept {
  return {static_cast<int>(error), texture_upload_error_category()};
}

auto textureFormat(asset::PixelFormat format, TextureRole role) -> terreate::Result<vk::Format> {
  constexpr const char *operation = "textureFormat";
  if (!roleDefined(role))
    return std::unexpected(fail(TextureUploadError::invalid_role, operation, "undefined role"));
  const auto interpretation = interpretationFor(role);
  if (!interpretationAllowed(format, interpretation))
    return std::unexpected(fail(TextureUploadError::role_not_allowed, operation,
                                "the pixel format does not allow the interpretation"));
  const bool srgb = interpretation == asset::ColorInterpretation::srgb;
  switch (format) {
  case asset::PixelFormat::r8:
    return srgb ? vk::Format::eR8Srgb : vk::Format::eR8Unorm;
  case asset::PixelFormat::rg8:
    return srgb ? vk::Format::eR8G8Srgb : vk::Format::eR8G8Unorm;
  case asset::PixelFormat::rgba8:
    return srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm;
  case asset::PixelFormat::r16:
    return vk::Format::eR16Unorm;
  case asset::PixelFormat::rg16:
    return vk::Format::eR16G16Unorm;
  case asset::PixelFormat::rgba16:
    return vk::Format::eR16G16B16A16Unorm;
  case asset::PixelFormat::r32f:
    return vk::Format::eR32Sfloat;
  case asset::PixelFormat::rg32f:
    return vk::Format::eR32G32Sfloat;
  case asset::PixelFormat::rgba32f:
    return vk::Format::eR32G32B32A32Sfloat;
  case asset::PixelFormat::rgb8:
    break;
  }
  return std::unexpected(fail(ImageUploadError::unsupported_format, operation,
                              "the pixel format has no portable Vulkan format"));
}

auto withTextureRole(asset::ImageData image, TextureRole role)
    -> terreate::Result<asset::ImageData> {
  if (!roleDefined(role))
    return std::unexpected(
        fail(TextureUploadError::invalid_role, "withTextureRole", "undefined role"));
  image.interpretation = interpretationFor(role);
  if (const auto valid = asset::validate(image); !valid)
    return std::unexpected(valid.error());
  return image;
}

auto samplerDescription(const asset::SamplerData &sampler, std::uint32_t mip_levels)
    -> graphics::SamplerDescription {
  graphics::SamplerDescription description;
  description.min_filter = toFilter(sampler.min_filter);
  description.mag_filter = toFilter(sampler.mag_filter);
  switch (sampler.mipmap_mode) {
  case asset::SamplerMipmapMode::none:
    description.mipmap_mode = vk::SamplerMipmapMode::eNearest;
    description.min_lod = 0.0F;
    description.max_lod = 0.0F;
    break;
  case asset::SamplerMipmapMode::nearest:
  case asset::SamplerMipmapMode::linear:
    description.mipmap_mode = sampler.mipmap_mode == asset::SamplerMipmapMode::linear
                                  ? vk::SamplerMipmapMode::eLinear
                                  : vk::SamplerMipmapMode::eNearest;
    description.min_lod = 0.0F;
    description.max_lod = mip_levels == 0 ? vk::LodClampNone : static_cast<float>(mip_levels - 1);
    break;
  }
  description.address_mode_u = toAddress(sampler.wrap_u);
  description.address_mode_v = toAddress(sampler.wrap_v);
  description.address_mode_w = vk::SamplerAddressMode::eClampToEdge;
  return description;
}

} // namespace terreate::integration::asset_graphics
