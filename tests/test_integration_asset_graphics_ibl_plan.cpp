// #290 part 4: planIblUpload and the checks around it are CPU only. The plan turns an
// asset::IblData into the description of up to three images (a six-layer cube with every mip
// level, an optional irradiance cube, a two-channel LUT), the view and sampler descriptions, the
// packed SH9 and the named errors. No Vulkan Instance or device is created. Every expected value
// is written out here from the documented rules, not computed with the code under test.
#include <terreate/integration/asset_graphics/ibl_upload.hpp>
#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

using asset::PixelFormat;

const char *test_name = "integration.asset_graphics.ibl_plan";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

static_assert(std::is_error_code_enum_v<ag::IblUploadError>);
static_assert(!std::is_copy_constructible_v<ag::IblImages>);
static_assert(std::is_nothrow_move_constructible_v<ag::IblImages>);
static_assert(!std::is_copy_constructible_v<ag::IblGpu>);
static_assert(std::is_nothrow_move_constructible_v<ag::IblGpu>);
static_assert(!std::is_copy_constructible_v<ag::IblUploadSubmission>);
static_assert(std::is_copy_constructible_v<ag::IblUploadPlan>);

// The GPU layout of the SH9 coefficients: nine vec4, the std140 array stride, no padding.
static_assert(sizeof(ag::GpuSh9) == 144);
static_assert(alignof(ag::GpuSh9) == 4);
static_assert(offsetof(ag::GpuSh9, coefficients) == 0);
static_assert(std::is_standard_layout_v<ag::GpuSh9>);
static_assert(std::is_trivially_copyable_v<ag::GpuSh9>);
static_assert(sizeof(std::array<float, 4>) == 16);

// ---- Fixtures ----

struct Shape {
  std::uint32_t side;
  std::uint32_t mips;
  std::uint32_t layers;
};

asset::ImageData makeImage(PixelFormat format, const Shape &shape) {
  const auto [side, mips, layers] = shape;
  asset::ImageData image;
  image.format = format;
  image.interpretation = asset::ColorInterpretation::linear;
  image.alpha = asset::AlphaMode::none;
  image.extent = {side, side, 1};
  image.array_layers = layers;
  image.mip_levels = mips;
  auto layout = terreate::unwrap(asset::packedLayout(format, image.extent, mips, layers));
  image.data.assign(layout.byte_size, std::byte{0});
  image.subresources = std::move(layout.subresources);
  return image;
}

asset::Sh9Coefficients someSh() {
  asset::Sh9Coefficients sh;
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      sh.rgb[k][c] = static_cast<double>(k) * 0.5 - static_cast<double>(c);
  return sh;
}

asset::IblData makeData(std::uint32_t side, std::uint32_t mips) {
  asset::IblData data(makeImage(PixelFormat::rgba32f, {side, mips, 6}),
                      asset::RoughnessMipMapping::linear_in_mip,
                      makeImage(PixelFormat::rg32f, {8, 1, 1}), 2.5, asset::kIdentityRotation);
  data.irradiance_sh = someSh();
  return data;
}

ag::IblUploadDescription describe() { return {}; }

std::uint64_t fnv1a(std::span<const std::byte> bytes) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const std::byte b : bytes) {
    hash ^= static_cast<std::uint64_t>(std::to_integer<unsigned>(b));
    hash *= 1099511628211ULL;
  }
  return hash;
}

// The FNV-1a hash of the 144 bytes of packSh9ForGpu(someSh()): pinned.
constexpr std::uint64_t kPackedGolden = 0xc328b1f30f435515ULL;

// ---- The packed SH9 ----

void packing() {
  const ag::GpuSh9 packed = ag::packSh9ForGpu(someSh());
  // Written out: element k is (0.5 k, 0.5 k - 1, 0.5 k - 2, 0).
  for (std::size_t k = 0; k < 9; ++k) {
    const float base = static_cast<float>(k) * 0.5F;
    check(packed.coefficients[k][0] == base && packed.coefficients[k][1] == base - 1.0F &&
              packed.coefficients[k][2] == base - 2.0F && packed.coefficients[k][3] == 0.0F,
          "SH element " + std::to_string(k) + " is (r, g, b, 0)");
  }
  // The same bytes the hand-written float array has, and a pinned hash of them.
  std::array<float, 36> expected{};
  for (std::size_t k = 0; k < 9; ++k) {
    expected[k * 4 + 0] = static_cast<float>(k) * 0.5F;
    expected[k * 4 + 1] = static_cast<float>(k) * 0.5F - 1.0F;
    expected[k * 4 + 2] = static_cast<float>(k) * 0.5F - 2.0F;
    expected[k * 4 + 3] = 0.0F;
  }
  bool same_values = true;
  for (std::size_t k = 0; k < 9; ++k) {
    for (std::size_t c = 0; c < 4; ++c)
      same_values = same_values && packed.coefficients[k][c] == expected[k * 4 + c];
  }
  check(same_values, "the packed values are nine consecutive vec4");
  const auto hash = fnv1a(std::as_bytes(std::span{&packed, 1}));
  check(hash == kPackedGolden, "the FNV-1a hash of the packed bytes is the pinned value");
  // The coefficient index and the channel are not mixed up: a single non-zero coefficient.
  asset::Sh9Coefficients single;
  single.rgb[6][2] = 7.0;
  const ag::GpuSh9 one = ag::packSh9ForGpu(single);
  bool only = true;
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 4; ++c)
      only = only && (one.coefficients[k][c] == ((k == 6 && c == 2) ? 7.0F : 0.0F));
  check(only, "coefficient 6, channel blue is element 6, component z");
  // Rounding to the nearest float.
  asset::Sh9Coefficients rounded;
  rounded.rgb[0][0] = 0.1;
  check(ag::packSh9ForGpu(rounded).coefficients[0][0] == 0.1F, "double to float rounds to nearest");
}

// ---- The plan ----

void planSpecularOnly() {
  const auto data = makeData(4, 3);
  const auto plan = ag::planIblUpload(data, describe());
  if (!check(bool(plan), "planIblUpload of a valid value"))
    return;
  const auto &s = plan->specular;
  check(s.format == vk::Format::eR32G32B32A32Sfloat && s.image.format == s.format,
        "the specular cube is R32G32B32A32_SFLOAT");
  check(s.image.dimensions == vk::ImageType::e2D && s.image.extent == vk::Extent3D(4, 4, 1),
        "the specular cube is a 4x4 2D image");
  check(s.image.array_layers == 6 && s.image.mip_levels == 3, "six layers and all three levels");
  check(s.image.flags == vk::ImageCreateFlagBits::eCubeCompatible,
        "the specular image is exactly eCubeCompatible");
  check(s.image.samples == vk::SampleCountFlagBits::e1 &&
            s.image.tiling == vk::ImageTiling::eOptimal &&
            s.image.initial_layout == vk::ImageLayout::eUndefined,
        "one sample, optimal tiling, undefined initial layout");
  check(s.image.usage == (vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled),
        "usage is transfer destination and sampled");
  check(s.mip_generation == ag::MipGeneration::none && !s.generated.has_value() &&
            s.blit_steps.empty(),
        "no mip generation");
  check(s.copy_layout == vk::ImageLayout::eTransferDstOptimal &&
            s.final_layout == vk::ImageLayout::eTransferDstOptimal && s.transition_barriers.empty(),
        "the default states no transition");
  // One copy region per (mip, layer), layer-major, the extent of the level.
  if (check(s.subresources.size() == 18, "18 subresources (6 layers x 3 levels)")) {
    const std::uint32_t side[3] = {4, 2, 1};
    std::size_t offset = 0;
    bool ok = true;
    for (std::uint32_t layer = 0; layer < 6; ++layer) {
      for (std::uint32_t mip = 0; mip < 3; ++mip) {
        const auto &entry = s.subresources[layer * 3 + mip];
        const std::size_t bytes = static_cast<std::size_t>(side[mip]) * side[mip] * 16;
        ok = ok && entry.layer == layer && entry.mip == mip && entry.data_offset == offset &&
             entry.byte_count == bytes &&
             entry.row_pitch == static_cast<std::size_t>(side[mip]) * 16 &&
             entry.region.imageSubresource.mipLevel == mip &&
             entry.region.imageSubresource.baseArrayLayer == layer &&
             entry.region.imageSubresource.layerCount == 1 &&
             entry.region.imageExtent.width == side[mip] &&
             entry.region.imageExtent.height == side[mip] && entry.region.imageExtent.depth == 1 &&
             entry.region.bufferRowLength == side[mip];
        offset += bytes;
      }
    }
    check(ok, "every (layer, mip) has the offset, size, pitch and copy region of its level");
  }
  check(!plan->irradiance.has_value(), "no irradiance cube");
  const ag::GpuSh9 expected_sh = ag::packSh9ForGpu(someSh());
  check(plan->irradiance_sh.has_value() &&
            plan->irradiance_sh.value_or(ag::GpuSh9{}).coefficients == expected_sh.coefficients,
        "the SH9 is packed from irradiance_sh");
  check(plan->specular_mip_count == 3 &&
            plan->roughness_mapping == asset::RoughnessMipMapping::linear_in_mip &&
            plan->intensity == 2.5 && plan->rotation == asset::kIdentityRotation,
        "mip count, mapping, intensity and rotation are carried");
  const auto &l = plan->brdf_lut;
  check(l.format == vk::Format::eR32G32Sfloat && l.image.extent == vk::Extent3D(8, 8, 1) &&
            l.image.array_layers == 1 && l.image.mip_levels == 1 &&
            l.image.flags == vk::ImageCreateFlags{} && l.subresources.size() == 1,
        "the LUT is an 8x8 R32G32_SFLOAT 2D image with one layer, one level and no flags");
  check(l.subresources[0].byte_count == std::size_t{512}, "the LUT has 8 bytes per texel");
  check(plan->finalLayout() == vk::ImageLayout::eTransferDstOptimal,
        "finalLayout is the copy layout");
}

void planWithIrradianceCube() {
  auto data = makeData(4, 3);
  data.irradiance_sh.reset();
  data.irradiance_cube = makeImage(PixelFormat::rgba32f, {2, 2, 6});
  const auto plan = ag::planIblUpload(data, describe());
  if (!check(bool(plan), "planIblUpload with an irradiance cube"))
    return;
  check(!plan->irradiance_sh.has_value(), "no packed SH without irradiance_sh");
  if (!check(plan->irradiance.has_value(), "the irradiance cube is planned") || !plan->irradiance)
    return;
  const auto &i = *plan->irradiance;
  check(i.format == vk::Format::eR32G32B32A32Sfloat && i.image.extent == vk::Extent3D(2, 2, 1) &&
            i.image.array_layers == 6 && i.image.mip_levels == 2 &&
            i.image.flags == vk::ImageCreateFlagBits::eCubeCompatible &&
            i.subresources.size() == 12,
        "the irradiance cube is a cube-compatible 2x2 image with six layers and two levels");
  // Both diffuse terms: both are planned.
  data.irradiance_sh = someSh();
  const auto both = ag::planIblUpload(data, describe());
  check(both && both->irradiance && both->irradiance_sh, "both diffuse terms are planned");
}

void planOptions() {
  auto data = makeData(4, 3);
  ag::IblUploadDescription description;
  description.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  description.allocation.required_flags = vk::MemoryPropertyFlagBits::eDeviceLocal;
  data.irradiance_cube = makeImage(PixelFormat::rgba32f, {4, 1, 6});
  const auto plan = ag::planIblUpload(data, description);
  if (!check(bool(plan), "planIblUpload with a transition"))
    return;
  if (!plan->irradiance)
    return;
  const std::array<const ag::ImageUploadPlan *, 3> all{&plan->specular, &*plan->irradiance,
                                                       &plan->brdf_lut};
  for (const auto *image : all) {
    check(image->image.usage ==
              (vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled |
               vk::ImageUsageFlagBits::eTransferSrc),
          "extra usage is added");
    check(image->image.allocation.required_flags == vk::MemoryPropertyFlagBits::eDeviceLocal,
          "the allocation is forwarded");
    check(image->final_layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
              image->layout_transition == ag::LayoutTransition::shader_read_only &&
              image->transition_barriers.size() == 1,
          "one barrier to the shader read layout");
    const auto &barrier = image->transition_barriers.front();
    check(barrier.old_layout == vk::ImageLayout::eTransferDstOptimal &&
              barrier.new_layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
              barrier.dst_stage == vk::PipelineStageFlagBits2::eComputeShader &&
              barrier.dst_access == vk::AccessFlagBits2::eShaderSampledRead &&
              barrier.subresource_range.levelCount == image->image.mip_levels &&
              barrier.subresource_range.layerCount == image->image.array_layers &&
              barrier.subresource_range.baseMipLevel == 0 &&
              barrier.subresource_range.baseArrayLayer == 0,
          "the barrier covers every level and layer, to the consumer stage");
  }
  check(plan->finalLayout() == vk::ImageLayout::eShaderReadOnlyOptimal,
        "finalLayout follows the transition");
}

// ---- The description of views and samplers ----

void descriptions() {
  auto data = makeData(8, 4);
  data.irradiance_cube = makeImage(PixelFormat::rgba32f, {4, 3, 6});
  const auto plan = terreate::unwrap(ag::planIblUpload(data, describe()));
  const auto view = ag::iblSpecularViewDescription(plan);
  check(view.view_type == vk::ImageViewType::eCube &&
            view.format == vk::Format::eR32G32B32A32Sfloat,
        "the specular view is an eCube view in the image's format");
  check(view.subresource_range.aspectMask == vk::ImageAspectFlagBits::eColor &&
            view.subresource_range.baseMipLevel == 0 && view.subresource_range.levelCount == 4 &&
            view.subresource_range.baseArrayLayer == 0 && view.subresource_range.layerCount == 6,
        "the specular view covers every level and the six faces");
  check(view.components.r == vk::ComponentSwizzle::eIdentity &&
            view.components.a == vk::ComponentSwizzle::eIdentity,
        "the specular view has no swizzle");
  const auto irradiance_view = ag::iblIrradianceViewDescription(plan);
  check(irradiance_view && irradiance_view->view_type == vk::ImageViewType::eCube &&
            irradiance_view->subresource_range.levelCount == 3 &&
            irradiance_view->subresource_range.layerCount == 6,
        "the irradiance view covers the three levels of that cube");
  const auto brdf_view = ag::iblBrdfViewDescription(plan);
  check(brdf_view.view_type == vk::ImageViewType::e2D &&
            brdf_view.format == vk::Format::eR32G32Sfloat &&
            brdf_view.subresource_range.levelCount == 1 &&
            brdf_view.subresource_range.layerCount == 1,
        "the LUT view is a 2D R32G32_SFLOAT view of the one level");

  const auto sampler = ag::iblSpecularSamplerDescription(plan);
  check(sampler.mag_filter == vk::Filter::eLinear && sampler.min_filter == vk::Filter::eLinear &&
            sampler.mipmap_mode == vk::SamplerMipmapMode::eLinear,
        "the specular sampler is trilinear");
  check(sampler.address_mode_u == vk::SamplerAddressMode::eClampToEdge &&
            sampler.address_mode_v == vk::SamplerAddressMode::eClampToEdge &&
            sampler.address_mode_w == vk::SamplerAddressMode::eClampToEdge,
        "the specular sampler clamps to edge");
  check(sampler.min_lod == 0.0F && sampler.max_lod == 3.0F && sampler.mip_lod_bias == 0.0F &&
            !sampler.anisotropy_enable && !sampler.compare_enable &&
            !sampler.unnormalized_coordinates,
        "minLod 0, maxLod = mip_count - 1 = 3, no bias, anisotropy, compare or unnormalized");
  const auto irradiance_sampler = ag::iblIrradianceSamplerDescription(plan);
  check(irradiance_sampler && irradiance_sampler->mipmap_mode == vk::SamplerMipmapMode::eLinear &&
            irradiance_sampler->max_lod == 2.0F,
        "the irradiance sampler is trilinear with maxLod = its levels - 1");
  const auto lut_sampler = ag::iblBrdfSamplerDescription(plan);
  check(lut_sampler.mag_filter == vk::Filter::eLinear &&
            lut_sampler.min_filter == vk::Filter::eLinear &&
            lut_sampler.mipmap_mode == vk::SamplerMipmapMode::eNearest &&
            lut_sampler.address_mode_u == vk::SamplerAddressMode::eClampToEdge &&
            lut_sampler.address_mode_v == vk::SamplerAddressMode::eClampToEdge &&
            lut_sampler.min_lod == 0.0F && lut_sampler.max_lod == 0.0F,
        "the LUT sampler is linear with clamp to edge and one level");
  // A plan without an irradiance cube has none of its descriptions.
  const auto plain = terreate::unwrap(ag::planIblUpload(makeData(4, 1), describe()));
  check(!ag::iblIrradianceViewDescription(plain) && !ag::iblIrradianceSamplerDescription(plain),
        "no irradiance cube, no irradiance view or sampler");
  check(ag::iblSpecularSamplerDescription(plain).max_lod == 0.0F, "one level has maxLod 0");
}

// ---- The device checks with synthetic properties ----

graphics::FormatProperties properties(vk::Format format, vk::FormatFeatureFlags2 optimal) {
  graphics::FormatProperties result;
  result.format = format;
  result.optimal_tiling = optimal;
  return result;
}

void supportChecks() {
  const auto plan = terreate::unwrap(ag::planIblUpload(makeData(4, 3), describe()));
  const auto full = vk::FormatFeatureFlagBits2::eSampledImage |
                    vk::FormatFeatureFlagBits2::eTransferDst |
                    vk::FormatFeatureFlagBits2::eSampledImageFilterLinear;
  const auto rgba = properties(vk::Format::eR32G32B32A32Sfloat, full);
  const auto rg = properties(vk::Format::eR32G32Sfloat, full);
  check(bool(ag::checkIblSupport(plan, {rgba, rg})), "full support is accepted");
  // No linear filter for rgba32f / rg32f: the named error, distinct from a missing format.
  const auto no_filter = full & ~vk::FormatFeatureFlagBits2::eSampledImageFilterLinear;
  const auto rgba_nf = properties(vk::Format::eR32G32B32A32Sfloat, no_filter);
  const auto rg_nf = properties(vk::Format::eR32G32Sfloat, no_filter);
  check(hasError(ag::checkIblSupport(plan, {rgba_nf, rg}),
                 ag::IblUploadError::linear_filter_unsupported),
        "rgba32f without linear filtering is linear_filter_unsupported");
  check(hasError(ag::checkIblSupport(plan, {rgba, rg_nf}),
                 ag::IblUploadError::linear_filter_unsupported),
        "rg32f without linear filtering is linear_filter_unsupported");
  const auto no_sampled = full & ~vk::FormatFeatureFlagBits2::eSampledImage;
  check(hasError(ag::checkIblSupport(plan,
                                     {properties(vk::Format::eR32G32B32A32Sfloat, no_sampled), rg}),
                 ag::IblUploadError::device_format_unsupported),
        "rgba32f that cannot be sampled is device_format_unsupported");
  const auto no_dst = full & ~vk::FormatFeatureFlagBits2::eTransferDst;
  check(hasError(ag::checkIblSupport(plan, {rgba, properties(vk::Format::eR32G32Sfloat, no_dst)}),
                 ag::IblUploadError::device_format_unsupported),
        "rg32f that cannot be a transfer destination is device_format_unsupported");
  // A missing format feature wins over a missing filter for the same format.
  check(hasError(ag::checkIblSupport(plan, {properties(vk::Format::eR32G32B32A32Sfloat, {}), rg}),
                 ag::IblUploadError::device_format_unsupported),
        "no features at all is device_format_unsupported");
  // Properties of another format, or of the wrong slot.
  check(hasError(ag::checkIblSupport(plan, {rg, rg}), ag::IblUploadError::plan_mismatch),
        "the rgba32f slot holding rg32f properties is plan_mismatch");
  check(hasError(ag::checkIblSupport(plan, {rgba, rgba}), ag::IblUploadError::plan_mismatch),
        "the rg32f slot holding rgba32f properties is plan_mismatch");
  // Linear tiling features are not enough.
  graphics::FormatProperties linear_only;
  linear_only.format = vk::Format::eR32G32B32A32Sfloat;
  linear_only.linear_tiling = full;
  check(hasError(ag::checkIblSupport(plan, {linear_only, rg}),
                 ag::IblUploadError::device_format_unsupported),
        "only linear tiling features is not enough");
}

void limitChecks() {
  auto data = makeData(8, 4);
  data.irradiance_cube = makeImage(PixelFormat::rgba32f, {16, 1, 6});
  const auto plan = terreate::unwrap(ag::planIblUpload(data, describe()));
  vk::PhysicalDeviceLimits limits;
  limits.maxImageDimension2D = 16384;
  limits.maxImageDimensionCube = 16384;
  limits.maxImageArrayLayers = 2048;
  check(bool(ag::checkIblLimits(plan, limits)), "generous limits are accepted");
  limits.maxImageDimensionCube = 16;
  check(bool(ag::checkIblLimits(plan, limits)), "a cube exactly at the limit is accepted");
  limits.maxImageDimensionCube = 15;
  check(hasError(ag::checkIblLimits(plan, limits), ag::IblUploadError::image_dimension_exceeded),
        "the irradiance cube above maxImageDimensionCube is image_dimension_exceeded");
  limits.maxImageDimensionCube = 7;
  check(hasError(ag::checkIblLimits(plan, limits), ag::IblUploadError::image_dimension_exceeded),
        "the specular cube above maxImageDimensionCube is image_dimension_exceeded");
  limits.maxImageDimensionCube = 16384;
  limits.maxImageDimension2D = 7;
  check(hasError(ag::checkIblLimits(plan, limits), ag::IblUploadError::image_dimension_exceeded),
        "the LUT above maxImageDimension2D is image_dimension_exceeded");
  limits.maxImageDimension2D = 8;
  check(bool(ag::checkIblLimits(plan, limits)), "the LUT exactly at the limit is accepted");
  limits.maxImageArrayLayers = 5;
  check(hasError(ag::checkIblLimits(plan, limits), ag::IblUploadError::array_layers_exceeded),
        "a device with fewer than six layers is array_layers_exceeded");
  limits.maxImageArrayLayers = 6;
  check(bool(ag::checkIblLimits(plan, limits)), "exactly six layers are accepted");
}

// ---- Errors ----

void planErrors() {
  {
    auto data = makeData(4, 3);
    data.irradiance_sh.reset();
    check(hasError(ag::planIblUpload(data, describe()), asset::IblError::missing_irradiance),
          "an invalid IblData is its IblError, unchanged");
    data.specular_cube.extent = {0, 0, 1};
    check(hasError(ag::planIblUpload(data, describe()), asset::ImageDataError::zero_extent),
          "an invalid image is its ImageDataError, unchanged");
  }
  {
    auto description = describe();
    description.layout_transition = static_cast<ag::LayoutTransition>(9);
    check(hasError(ag::planIblUpload(makeData(4, 3), description),
                   ag::IblUploadError::invalid_description),
          "an undefined layout transition is invalid_description");
    description.layout_transition = ag::LayoutTransition::shader_read_only;
    description.consumer_stages = {};
    check(hasError(ag::planIblUpload(makeData(4, 3), description),
                   ag::IblUploadError::invalid_description),
          "a transition without consumer stages is invalid_description");
  }
  {
    // The IblData checks come first: an invalid value is reported even with a bad description.
    auto data = makeData(4, 3);
    data.intensity = -1.0;
    auto description = describe();
    description.layout_transition = static_cast<ag::LayoutTransition>(9);
    check(hasError(ag::planIblUpload(data, description), asset::IblError::invalid_intensity),
          "validate(IblData) is checked before the description");
  }
  {
    auto data = makeData(4, 3);
    auto big = someSh();
    big.rgb[2][1] = 1e300;
    data.irradiance_sh = big;
    check(hasError(ag::planIblUpload(data, describe()), ag::IblUploadError::sh_out_of_float_range),
          "a coefficient beyond float is sh_out_of_float_range");
    big.rgb[2][1] = -static_cast<double>(std::numeric_limits<float>::max());
    data.irradiance_sh = big;
    check(bool(ag::planIblUpload(data, describe())), "the largest float magnitude is accepted");
  }
  {
    // A padded row pitch that is not a multiple of the texel size is the unchanged
    // ImageUploadError of planImageUpload.
    auto data = makeData(4, 1);
    data.specular_cube.subresources[0].row_pitch = 4 * 16 + 4;
    data.specular_cube.data.resize(data.specular_cube.data.size() + 64);
    check(hasError(ag::planIblUpload(data, describe()), ag::ImageUploadError::unaligned_row_pitch),
          "an unaligned row pitch is the ImageUploadError of planImageUpload");
  }
  {
    // The category and the messages.
    check(std::string(ag::ibl_upload_error_category().name()) ==
              "terreate.integration.asset_graphics.ibl_upload",
          "the category name");
    for (int value = 1; value <= 8; ++value) {
      const auto message = make_error_code(static_cast<ag::IblUploadError>(value)).message();
      check(!message.empty() && message != "unknown IBL upload error",
            "IblUploadError value " + std::to_string(value) + " has a message");
    }
    check(static_cast<int>(ag::IblUploadError::invalid_description) == 1 &&
              static_cast<int>(ag::IblUploadError::wait_timeout) == 8,
          "the error values are 1 to 8");
  }
}

// ---- Items need images: the plan-only mismatch rules that need no device ----

void planPlainData() {
  // The plan is plain data and copyable; a copy is the same plan.
  const auto plan = terreate::unwrap(ag::planIblUpload(makeData(4, 3), describe()));
  ag::IblUploadPlan copy = plan;
  copy.intensity = 9.0;
  check(copy.specular.subresources.size() == plan.specular.subresources.size() &&
            copy.specular_mip_count == plan.specular_mip_count,
        "the plan is copyable plain data");
  vk::PhysicalDeviceLimits limits;
  limits.maxImageDimension2D = 64;
  limits.maxImageDimensionCube = 64;
  limits.maxImageArrayLayers = 64;
  check(bool(ag::checkIblLimits(copy, limits)), "a valid edit (intensity 9) is accepted");
  copy.intensity = std::numeric_limits<double>::quiet_NaN();
  check(hasError(ag::checkIblLimits(copy, limits), ag::IblUploadError::plan_mismatch),
        "a NaN intensity in an edited plan is plan_mismatch");
  copy.intensity = -1.0;
  check(hasError(ag::checkIblLimits(copy, limits), ag::IblUploadError::plan_mismatch),
        "a negative intensity in an edited plan is plan_mismatch");
  copy.intensity = 1.0;
  copy.rotation[4] = std::numeric_limits<double>::infinity();
  check(hasError(ag::checkIblLimits(copy, limits), ag::IblUploadError::plan_mismatch),
        "an infinite rotation entry in an edited plan is plan_mismatch");
  // The conveniences map their description to the explicit one.
  ag::IblUploadConvenienceDescription convenience;
  check(convenience.layout_transition == ag::LayoutTransition::shader_read_only,
        "the convenience default is shader_read_only");
  convenience.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  convenience.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  const auto mapped = ag::toIblUploadDescription(convenience);
  check(mapped.extra_usage == vk::ImageUsageFlagBits::eTransferSrc &&
            mapped.layout_transition == ag::LayoutTransition::shader_read_only &&
            mapped.consumer_stages == vk::PipelineStageFlagBits2::eComputeShader,
        "toIblUploadDescription copies the fields");
}

} // namespace

int main() {
  packing();
  planSpecularOnly();
  planWithIrradianceCube();
  planOptions();
  descriptions();
  supportChecks();
  limitChecks();
  planErrors();
  planPlainData();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ibl_plan=PASS\n", test_name);
  return EXIT_SUCCESS;
}
