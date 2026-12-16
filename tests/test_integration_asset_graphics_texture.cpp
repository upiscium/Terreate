// Texture role helpers (textureFormat, withTextureRole, samplerDescription) are CPU only: no
// Vulkan Instance or device is created. textureFormat is cross-checked against planImageUpload.
#include <cstring>
#include <terreate/integration/asset_graphics/image_upload.hpp>
#include <terreate/integration/asset_graphics/texture_upload.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <utility>

namespace {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;

// A value that is not an enumerator, made without a cast the analyzer can see through.
ag::TextureRole rawRole(std::uint8_t value) {
  ag::TextureRole role{};
  std::memcpy(&role, &value, sizeof(role));
  return role;
}

const char *test_name = "integration.asset_graphics.texture";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

static_assert(std::is_error_code_enum_v<ag::TextureUploadError>);
static_assert(ag::interpretationFor(ag::TextureRole::srgb_color) ==
              asset::ColorInterpretation::srgb);
static_assert(ag::interpretationFor(ag::TextureRole::linear_data) ==
              asset::ColorInterpretation::linear);
static_assert(ag::interpretationFor(ag::TextureRole::normal_map) ==
              asset::ColorInterpretation::normal_map);
static_assert(static_cast<int>(ag::TextureRole::srgb_color) == 1);

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

constexpr std::array roles{ag::TextureRole::srgb_color, ag::TextureRole::linear_data,
                           ag::TextureRole::normal_map};
constexpr std::array formats{asset::PixelFormat::r8,     asset::PixelFormat::rg8,
                             asset::PixelFormat::rgb8,   asset::PixelFormat::rgba8,
                             asset::PixelFormat::r16,    asset::PixelFormat::rg16,
                             asset::PixelFormat::rgba16, asset::PixelFormat::r32f,
                             asset::PixelFormat::rg32f,  asset::PixelFormat::rgba32f};

asset::ImageData makeImage(asset::PixelFormat format, asset::ColorInterpretation interpretation,
                           std::uint32_t width = 4, std::uint32_t height = 4) {
  asset::ImageData image;
  image.format = format;
  image.interpretation = interpretation;
  image.extent = {width, height, 1};
  auto layout = terreate::unwrap(asset::packedLayout(format, image.extent, 1, 1));
  image.subresources = std::move(layout.subresources);
  image.data.resize(layout.byte_size);
  for (std::size_t i = 0; i < image.data.size(); ++i)
    image.data[i] = static_cast<std::byte>((i * 37U + 5U) & 255U);
  return image;
}

void samplerMapping() {
  using asset::SamplerFilter;
  using asset::SamplerMipmapMode;
  using asset::SamplerWrap;
  for (const auto filter : {SamplerFilter::nearest, SamplerFilter::linear}) {
    const vk::Filter expected =
        filter == SamplerFilter::nearest ? vk::Filter::eNearest : vk::Filter::eLinear;
    asset::SamplerData data;
    data.min_filter = filter;
    data.mag_filter = SamplerFilter::nearest;
    auto description = ag::samplerDescription(data);
    check(description.min_filter == expected && description.mag_filter == vk::Filter::eNearest,
          "min filter maps, mag filter independent");
    data.min_filter = SamplerFilter::nearest;
    data.mag_filter = filter;
    description = ag::samplerDescription(data);
    check(description.mag_filter == expected && description.min_filter == vk::Filter::eNearest,
          "mag filter maps, min filter independent");
  }
  struct Wrap {
    SamplerWrap wrap;
    vk::SamplerAddressMode mode;
  };
  for (const auto row :
       {Wrap{SamplerWrap::repeat, vk::SamplerAddressMode::eRepeat},
        Wrap{SamplerWrap::mirrored_repeat, vk::SamplerAddressMode::eMirroredRepeat},
        Wrap{SamplerWrap::clamp_to_edge, vk::SamplerAddressMode::eClampToEdge}}) {
    asset::SamplerData data;
    data.wrap_u = row.wrap;
    data.wrap_v = SamplerWrap::repeat;
    auto description = ag::samplerDescription(data);
    check(description.address_mode_u == row.mode &&
              description.address_mode_v == vk::SamplerAddressMode::eRepeat,
          "wrap_u maps");
    data.wrap_u = SamplerWrap::repeat;
    data.wrap_v = row.wrap;
    description = ag::samplerDescription(data);
    check(description.address_mode_v == row.mode &&
              description.address_mode_u == vk::SamplerAddressMode::eRepeat,
          "wrap_v maps");
    check(description.address_mode_w == vk::SamplerAddressMode::eClampToEdge,
          "address_mode_w is clamp to edge");
  }

  asset::SamplerData none;
  none.mipmap_mode = SamplerMipmapMode::none;
  for (const std::uint32_t levels : {0U, 1U, 7U}) {
    const auto d = ag::samplerDescription(none, levels);
    check(d.mipmap_mode == vk::SamplerMipmapMode::eNearest && d.min_lod == 0.0F &&
              d.max_lod == 0.0F,
          "mipmap none samples the base level only, whatever the level count");
  }
  asset::SamplerData nearest;
  nearest.mipmap_mode = SamplerMipmapMode::nearest;
  asset::SamplerData linear;
  linear.mipmap_mode = SamplerMipmapMode::linear;
  check(ag::samplerDescription(nearest).mipmap_mode == vk::SamplerMipmapMode::eNearest,
        "mipmap nearest");
  check(ag::samplerDescription(linear).mipmap_mode == vk::SamplerMipmapMode::eLinear,
        "mipmap linear");
  for (const auto &data : {nearest, linear}) {
    check(ag::samplerDescription(data).max_lod == vk::LodClampNone &&
              ag::samplerDescription(data, 0).min_lod == 0.0F,
          "level count 0 means no clamp");
    check(ag::samplerDescription(data, 1).max_lod == 0.0F, "one level: max_lod 0");
    check(ag::samplerDescription(data, 5).max_lod == 4.0F, "five levels: max_lod 4");
  }

  // The fields the helper never sets stay at the plain defaults.
  const auto d = ag::samplerDescription(asset::SamplerData{}, 3);
  check(d.min_filter == vk::Filter::eLinear && d.mag_filter == vk::Filter::eLinear &&
            d.mipmap_mode == vk::SamplerMipmapMode::eLinear &&
            d.address_mode_u == vk::SamplerAddressMode::eRepeat &&
            d.address_mode_v == vk::SamplerAddressMode::eRepeat,
        "SamplerData{} is the glTF default sampling");
  check(!d.anisotropy_enable && d.max_anisotropy == 1.0F && !d.compare_enable &&
            d.compare_op == vk::CompareOp::eNever && d.mip_lod_bias == 0.0F &&
            d.border_color == vk::BorderColor::eFloatTransparentBlack &&
            !d.unnormalized_coordinates,
        "no anisotropy, no compare, no bias, default border, normalized coordinates");
}

void formatTable() {
  using ag::TextureRole;
  using asset::PixelFormat;
  auto format = [](PixelFormat f, TextureRole r) { return ag::textureFormat(f, r); };
  struct Row {
    PixelFormat format;
    TextureRole role;
    vk::Format expected;
  };
  const std::array rows{
      Row{PixelFormat::r8, TextureRole::srgb_color, vk::Format::eR8Srgb},
      Row{PixelFormat::r8, TextureRole::linear_data, vk::Format::eR8Unorm},
      Row{PixelFormat::rg8, TextureRole::srgb_color, vk::Format::eR8G8Srgb},
      Row{PixelFormat::rg8, TextureRole::linear_data, vk::Format::eR8G8Unorm},
      Row{PixelFormat::rg8, TextureRole::normal_map, vk::Format::eR8G8Unorm},
      Row{PixelFormat::rgba8, TextureRole::srgb_color, vk::Format::eR8G8B8A8Srgb},
      Row{PixelFormat::rgba8, TextureRole::linear_data, vk::Format::eR8G8B8A8Unorm},
      Row{PixelFormat::rgba8, TextureRole::normal_map, vk::Format::eR8G8B8A8Unorm},
      Row{PixelFormat::r16, TextureRole::linear_data, vk::Format::eR16Unorm},
      Row{PixelFormat::rg16, TextureRole::linear_data, vk::Format::eR16G16Unorm},
      Row{PixelFormat::rg16, TextureRole::normal_map, vk::Format::eR16G16Unorm},
      Row{PixelFormat::rgba16, TextureRole::linear_data, vk::Format::eR16G16B16A16Unorm},
      Row{PixelFormat::rgba16, TextureRole::normal_map, vk::Format::eR16G16B16A16Unorm},
      Row{PixelFormat::r32f, TextureRole::linear_data, vk::Format::eR32Sfloat},
      Row{PixelFormat::rg32f, TextureRole::linear_data, vk::Format::eR32G32Sfloat},
      Row{PixelFormat::rgba32f, TextureRole::linear_data, vk::Format::eR32G32B32A32Sfloat},
  };
  for (const auto &row : rows) {
    const auto result = format(row.format, row.role);
    check(result && *result == row.expected, "textureFormat table row");
  }

  check(hasError(format(PixelFormat::r8, TextureRole::normal_map),
                 ag::TextureUploadError::role_not_allowed),
        "normal_map needs two components");
  check(hasError(format(PixelFormat::r16, TextureRole::srgb_color),
                 ag::TextureUploadError::role_not_allowed),
        "srgb_color on a 16-bit format");
  check(hasError(format(PixelFormat::rgba32f, TextureRole::srgb_color),
                 ag::TextureUploadError::role_not_allowed),
        "srgb_color on a float format");
  check(hasError(format(PixelFormat::rg32f, TextureRole::normal_map),
                 ag::TextureUploadError::role_not_allowed),
        "normal_map on a float format");
  check(hasError(format(PixelFormat::rgb8, TextureRole::srgb_color),
                 ag::ImageUploadError::unsupported_format),
        "rgb8 is unsupported_format");
  check(hasError(format(PixelFormat::rgb8, TextureRole::linear_data),
                 ag::ImageUploadError::unsupported_format),
        "rgb8 linear is unsupported_format");
  for (const auto f : formats) {
    check(hasError(format(f, rawRole(0)), ag::TextureUploadError::invalid_role),
          "role 0 is invalid_role");
    check(hasError(format(f, rawRole(4)), ag::TextureUploadError::invalid_role),
          "role 4 is invalid_role");
  }
}

// textureFormat must agree with planImageUpload for every format and role.
void crossCheck() {
  for (const auto format : formats) {
    for (const auto role : roles) {
      const auto image = makeImage(format, ag::interpretationFor(role));
      const auto predicted = ag::textureFormat(format, role);
      const auto plan = ag::planImageUpload(image, {});
      if (predicted) {
        check(plan && plan->format == *predicted, "textureFormat equals the plan format");
      } else if (predicted.error().code() ==
                 make_error_code(ag::ImageUploadError::unsupported_format)) {
        check(hasError(plan, ag::ImageUploadError::unsupported_format),
              "unsupported_format matches the plan");
      } else {
        check(hasError(predicted, ag::TextureUploadError::role_not_allowed) && !plan &&
                  plan.error().code() ==
                      make_error_code(asset::ImageDataError::interpretation_not_allowed),
              "role_not_allowed matches asset::validate");
      }
    }
  }
}

void withRole() {
  using asset::ColorInterpretation;
  using asset::PixelFormat;
  // A decoder-sRGB image used as linear data becomes UNORM; bytes are untouched.
  const auto original = makeImage(PixelFormat::rgba8, ColorInterpretation::srgb);
  check(ag::planImageUpload(original, {})->format == vk::Format::eR8G8B8A8Srgb, "starts sRGB");
  auto linear = ag::withTextureRole(original, ag::TextureRole::linear_data);
  if (check(bool(linear), "sRGB image can be used as linear data")) {
    check(linear->interpretation == ColorInterpretation::linear, "interpretation is linear");
    check(ag::planImageUpload(*linear, {})->format == vk::Format::eR8G8B8A8Unorm,
          "the plan format is UNORM");
    check(linear->data == original.data && linear->subresources == original.subresources &&
              linear->extent == original.extent && linear->format == original.format,
          "pixel bytes and layout are unchanged");
  }
  check(original.interpretation == ColorInterpretation::srgb, "the lvalue overload copies");

  // Normal map and back to sRGB.
  auto normal = ag::withTextureRole(original, ag::TextureRole::normal_map);
  check(normal && normal->interpretation == ColorInterpretation::normal_map, "normal map role");
  auto srgb = ag::withTextureRole(makeImage(PixelFormat::rg8, ColorInterpretation::linear),
                                  ag::TextureRole::srgb_color);
  check(srgb && srgb->interpretation == ColorInterpretation::srgb, "srgb role");

  // Refusals return the asset::ImageDataError unchanged.
  check(hasError(ag::withTextureRole(makeImage(PixelFormat::r16, ColorInterpretation::linear),
                                     ag::TextureRole::srgb_color),
                 asset::ImageDataError::interpretation_not_allowed),
        "srgb_color on a 16-bit image");
  check(hasError(ag::withTextureRole(makeImage(PixelFormat::rgba32f, ColorInterpretation::linear),
                                     ag::TextureRole::normal_map),
                 asset::ImageDataError::interpretation_not_allowed),
        "normal_map on a float image");
  check(hasError(ag::withTextureRole(makeImage(PixelFormat::r8, ColorInterpretation::linear),
                                     ag::TextureRole::normal_map),
                 asset::ImageDataError::interpretation_not_allowed),
        "normal_map on a one-component image");
  check(hasError(ag::withTextureRole(original, rawRole(0)), ag::TextureUploadError::invalid_role),
        "role 0 is invalid_role");
  check(hasError(ag::withTextureRole(original, rawRole(9)), ag::TextureUploadError::invalid_role),
        "role 9 is invalid_role");
  // Another invariant of the image is still reported by validate.
  auto broken = makeImage(PixelFormat::rgba8, ColorInterpretation::srgb);
  broken.extent.width = 0;
  check(hasError(ag::withTextureRole(std::move(broken), ag::TextureRole::srgb_color),
                 asset::ImageDataError::zero_extent),
        "validate errors are returned unchanged");

  // Moved in: the same buffer comes out (no copy of the pixels).
  auto moved = makeImage(PixelFormat::rgba8, ColorInterpretation::srgb, 64, 64);
  const std::byte *pointer = moved.data.data();
  auto result = ag::withTextureRole(std::move(moved), ag::TextureRole::linear_data);
  check(result && result->data.data() == pointer, "the moved-in overload does not copy pixels");
  check(result && result->mip_levels == 1, "no mips are generated");
}

} // namespace

int main() {
  samplerMapping();
  formatTable();
  crossCheck();
  withRole();
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("integration.asset_graphics.texture: texture=PASS");
  return EXIT_SUCCESS;
}
