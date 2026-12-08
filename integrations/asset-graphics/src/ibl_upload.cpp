#include <terreate/integration/asset_graphics/ibl_upload.hpp>

#include <cfloat>
#include <cmath>
#include <new>
#include <string>
#include <utility>

namespace terreate::integration::asset_graphics {
namespace {

class IblUploadErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.ibl_upload";
  }
  std::string message(int value) const override {
    switch (static_cast<IblUploadError>(value)) {
    case IblUploadError::invalid_description:
      return "the description holds an undefined or invalid value";
    case IblUploadError::sh_out_of_float_range:
      return "an SH9 coefficient does not fit a float";
    case IblUploadError::linear_filter_unsupported:
      return "the device cannot sample the format with a linear filter";
    case IblUploadError::device_format_unsupported:
      return "the device cannot sample or transfer into the format";
    case IblUploadError::array_layers_exceeded:
      return "the device allows fewer than six array layers";
    case IblUploadError::image_dimension_exceeded:
      return "an image is larger than the device's image dimension limit";
    case IblUploadError::plan_mismatch:
      return "the plan, the data, the images or the format properties are not consistent with "
             "each other";
    case IblUploadError::wait_timeout:
      return "the fence did not signal within the timeout";
    }
    return "unknown IBL upload error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
template <typename Code>
terreate::Error fail(Code error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

constexpr vk::Format kCubeFormat = vk::Format::eR32G32B32A32Sfloat;
constexpr vk::Format kLutFormat = vk::Format::eR32G32Sfloat;
constexpr std::uint32_t kFaces = 6;

constexpr vk::ImageCreateFlags cubeFlags() noexcept {
  return vk::ImageCreateFlagBits::eCubeCompatible;
}

// What is wrong with one cube image plan, or an empty string.
std::string cubeProblem(const ImageUploadPlan &plan, const char *name) {
  const auto &image = plan.image;
  if (plan.format != kCubeFormat || image.format != kCubeFormat)
    return std::string(name) + " is not R32G32B32A32_SFLOAT";
  if (image.flags != cubeFlags())
    return std::string(name) + " is not exactly eCubeCompatible";
  if (image.array_layers != kFaces || image.extent.width != image.extent.height ||
      image.extent.depth != 1)
    return std::string(name) + " is not a square image of six layers";
  if (plan.mip_generation != MipGeneration::none)
    return std::string(name) + " generates mips (the levels are the prefilter's)";
  return {};
}

std::string lutProblem(const ImageUploadPlan &plan) {
  const auto &image = plan.image;
  if (plan.format != kLutFormat || image.format != kLutFormat)
    return "brdf_lut is not R32G32_SFLOAT";
  if (image.flags != vk::ImageCreateFlags{})
    return "brdf_lut has creation flags";
  if (image.array_layers != 1 || image.mip_levels != 1 ||
      image.extent.width != image.extent.height || image.extent.depth != 1)
    return "brdf_lut is not a square image of one layer and one level";
  if (plan.mip_generation != MipGeneration::none)
    return "brdf_lut generates mips";
  return {};
}

// Whether two image plans state the same transition: the choice, the final layout and the
// consumer stages of the barriers.
bool sameTransition(const ImageUploadPlan &a, const ImageUploadPlan &b) {
  if (a.layout_transition != b.layout_transition || a.final_layout != b.final_layout ||
      a.transition_barriers.size() != b.transition_barriers.size())
    return false;
  for (std::size_t i = 0; i < a.transition_barriers.size(); ++i) {
    if (a.transition_barriers[i].dst_stage != b.transition_barriers[i].dst_stage)
      return false;
  }
  return true;
}

// What is wrong with the plan on its own (the per-image consistency is checked again by the
// functions of image_upload.hpp that each step calls), or an empty string.
std::string planProblem(const IblUploadPlan &plan) {
  if (auto problem = cubeProblem(plan.specular, "specular"); !problem.empty())
    return problem;
  if (plan.specular.image.mip_levels != plan.specular_mip_count)
    return "specular_mip_count is not the number of levels of the specular image";
  if (plan.irradiance) {
    if (auto problem = cubeProblem(*plan.irradiance, "irradiance"); !problem.empty())
      return problem;
    if (!sameTransition(*plan.irradiance, plan.specular))
      return "the images do not share one layout transition";
  }
  if (auto problem = lutProblem(plan.brdf_lut); !problem.empty())
    return problem;
  if (!sameTransition(plan.brdf_lut, plan.specular))
    return "the images do not share one layout transition";
  if (!std::isfinite(plan.intensity) || plan.intensity < 0.0)
    return "intensity is not finite and at least 0";
  for (const double entry : plan.rotation) {
    if (!std::isfinite(entry))
      return "rotation has a non-finite entry";
  }
  return {};
}

bool cubeImageMatches(const graphics::Image &image) {
  const auto *configuration = image.configuration();
  return configuration != nullptr && configuration->flags == cubeFlags();
}

bool lutImageMatches(const graphics::Image &image) {
  const auto *configuration = image.configuration();
  return configuration != nullptr && configuration->flags == vk::ImageCreateFlags{};
}

std::string imagesProblem(const IblUploadPlan &plan, const IblImages &images) {
  if (plan.irradiance.has_value() != images.irradiance.has_value())
    return "the images and the plan differ in having an irradiance cube";
  if (!cubeImageMatches(images.specular) ||
      (images.irradiance && !cubeImageMatches(*images.irradiance)) ||
      !lutImageMatches(images.brdf_lut))
    return "an image is invalid or its creation flags differ from the plan's";
  return {};
}

graphics::SamplerDescription trilinearCubeSampler(std::uint32_t levels) {
  graphics::SamplerDescription sampler;
  sampler.mag_filter = vk::Filter::eLinear;
  sampler.min_filter = vk::Filter::eLinear;
  sampler.mipmap_mode = vk::SamplerMipmapMode::eLinear;
  sampler.address_mode_u = vk::SamplerAddressMode::eClampToEdge;
  sampler.address_mode_v = vk::SamplerAddressMode::eClampToEdge;
  sampler.address_mode_w = vk::SamplerAddressMode::eClampToEdge;
  sampler.min_lod = 0.0F;
  sampler.max_lod = static_cast<float>(levels > 0 ? levels - 1 : 0);
  return sampler;
}

graphics::ImageViewDescription cubeView(const ImageUploadPlan &plan) {
  graphics::ImageViewDescription view;
  view.view_type = vk::ImageViewType::eCube;
  view.format = plan.format;
  view.subresource_range = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0,
                                                     plan.image.mip_levels, 0, kFaces};
  return view;
}

// The support rule of one format; `name` is for the detail.
terreate::Result<void> checkFormat(vk::Format expected,
                                   const graphics::FormatProperties &properties, const char *name) {
  constexpr const char *operation = "checkIblSupport";
  if (properties.format != expected)
    return std::unexpected(
        fail(IblUploadError::plan_mismatch, operation,
             std::string("the properties for ") + name + " are those of another format"));
  if (!properties.supports(vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits2::eSampledImage |
                                                          vk::FormatFeatureFlagBits2::eTransferDst))
    return std::unexpected(
        fail(IblUploadError::device_format_unsupported, operation,
             std::string(name) + " cannot be sampled or copied into with optimal tiling"));
  if (!properties.supports(vk::ImageTiling::eOptimal,
                           vk::FormatFeatureFlagBits2::eSampledImageFilterLinear))
    return std::unexpected(fail(IblUploadError::linear_filter_unsupported, operation,
                                std::string(name) + " cannot be sampled with a linear filter"));
  return {};
}

} // namespace

const std::error_category &ibl_upload_error_category() noexcept {
  static const IblUploadErrorCategory category;
  return category;
}
std::error_code make_error_code(IblUploadError error) noexcept {
  return {static_cast<int>(error), ibl_upload_error_category()};
}

auto packSh9ForGpu(const asset::Sh9Coefficients &coefficients) noexcept -> GpuSh9 {
  GpuSh9 packed;
  for (std::size_t k = 0; k < 9; ++k) {
    packed.coefficients[k] = {static_cast<float>(coefficients.rgb[k][0]),
                              static_cast<float>(coefficients.rgb[k][1]),
                              static_cast<float>(coefficients.rgb[k][2]), 0.0F};
  }
  return packed;
}

auto planIblUpload(const asset::IblData &data, const IblUploadDescription &description)
    -> terreate::Result<IblUploadPlan> {
  constexpr const char *operation = "planIblUpload";
  if (auto valid = asset::validate(data); !valid)
    return std::unexpected(std::move(valid.error()));
  if (description.layout_transition != LayoutTransition::none &&
      description.layout_transition != LayoutTransition::shader_read_only)
    return std::unexpected(fail(IblUploadError::invalid_description, operation,
                                "layout_transition is not an enumerator"));
  if (description.layout_transition == LayoutTransition::shader_read_only &&
      !description.consumer_stages)
    return std::unexpected(fail(IblUploadError::invalid_description, operation,
                                "shader_read_only needs at least one consumer stage"));

  ImageUploadDescription image_description;
  image_description.extra_usage = description.extra_usage;
  image_description.allocation = description.allocation;
  image_description.mip_generation = MipGeneration::none;
  image_description.layout_transition = description.layout_transition;
  image_description.consumer_stages = description.consumer_stages;

  IblUploadPlan plan;
  auto specular = planImageUpload(data.specular_cube, image_description);
  if (!specular)
    return std::unexpected(std::move(specular.error()));
  plan.specular = std::move(*specular);
  plan.specular.image.flags = cubeFlags();
  if (data.irradiance_cube) {
    auto irradiance = planImageUpload(*data.irradiance_cube, image_description);
    if (!irradiance)
      return std::unexpected(std::move(irradiance.error()));
    plan.irradiance = std::move(*irradiance);
    plan.irradiance->image.flags = cubeFlags();
  }
  auto lut = planImageUpload(data.brdf_lut, image_description);
  if (!lut)
    return std::unexpected(std::move(lut.error()));
  plan.brdf_lut = std::move(*lut);

  if (data.irradiance_sh) {
    for (const auto &coefficient : data.irradiance_sh->rgb) {
      for (const double value : coefficient) {
        if (std::fabs(value) > static_cast<double>(FLT_MAX))
          return std::unexpected(fail(IblUploadError::sh_out_of_float_range, operation,
                                      "an irradiance_sh coefficient does not fit a float"));
      }
    }
    plan.irradiance_sh = packSh9ForGpu(*data.irradiance_sh);
  }
  plan.specular_mip_count = data.specular_mip_count;
  plan.roughness_mapping = data.roughness_mapping;
  plan.intensity = data.intensity;
  plan.rotation = data.rotation;
  return plan;
}

auto createIblImages(const graphics::Allocator &allocator, const IblUploadPlan &plan)
    -> terreate::Result<IblImages> {
  if (auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, "createIblImages", problem));
  auto specular = createImage(allocator, plan.specular);
  if (!specular)
    return std::unexpected(std::move(specular.error()));
  std::optional<graphics::Image> irradiance;
  if (plan.irradiance) {
    auto made = createImage(allocator, *plan.irradiance);
    if (!made)
      return std::unexpected(std::move(made.error()));
    irradiance.emplace(std::move(*made));
  }
  auto lut = createImage(allocator, plan.brdf_lut);
  if (!lut)
    return std::unexpected(std::move(lut.error()));
  return IblImages{std::move(*specular), std::move(irradiance), std::move(*lut)};
}

auto iblUploadItems(const IblUploadPlan &plan, const asset::IblData &data, const IblImages &images)
    -> terreate::Result<std::vector<graphics::ImageUploadItem>> {
  constexpr const char *operation = "iblUploadItems";
  if (auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, operation, problem));
  if (auto problem = imagesProblem(plan, images); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, operation, problem));
  if (data.irradiance_cube.has_value() != plan.irradiance.has_value() ||
      data.specular_mip_count != plan.specular_mip_count)
    return std::unexpected(fail(IblUploadError::plan_mismatch, operation,
                                "the data differs from the one the plan was made from"));
  auto items = imageUploadItems(plan.specular, data.specular_cube, images.specular);
  if (!items)
    return std::unexpected(std::move(items.error()));
  if (plan.irradiance && data.irradiance_cube && images.irradiance) {
    auto more = imageUploadItems(*plan.irradiance, *data.irradiance_cube, *images.irradiance);
    if (!more)
      return std::unexpected(std::move(more.error()));
    items->insert(items->end(), more->begin(), more->end());
  }
  auto lut = imageUploadItems(plan.brdf_lut, data.brdf_lut, images.brdf_lut);
  if (!lut)
    return std::unexpected(std::move(lut.error()));
  items->insert(items->end(), lut->begin(), lut->end());
  return items;
}

auto recordIblUploadTransition(const graphics::Device &device,
                               const graphics::CommandBuffer &command, const IblUploadPlan &plan,
                               const IblImages &images) -> terreate::Result<void> {
  constexpr const char *operation = "recordIblUploadTransition";
  if (auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, operation, problem));
  if (auto problem = imagesProblem(plan, images); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, operation, problem));
  if (plan.specular.layout_transition == LayoutTransition::none)
    return std::unexpected(fail(ImageUploadError::no_transition, operation,
                                "the plan was made with LayoutTransition::none"));
  if (auto moved = recordImageUploadTransition(device, command, plan.specular, images.specular);
      !moved)
    return moved;
  if (plan.irradiance && images.irradiance) {
    if (auto moved =
            recordImageUploadTransition(device, command, *plan.irradiance, *images.irradiance);
        !moved)
      return moved;
  }
  return recordImageUploadTransition(device, command, plan.brdf_lut, images.brdf_lut);
}

auto iblSpecularViewDescription(const IblUploadPlan &plan) -> graphics::ImageViewDescription {
  return cubeView(plan.specular);
}

auto iblIrradianceViewDescription(const IblUploadPlan &plan)
    -> std::optional<graphics::ImageViewDescription> {
  if (!plan.irradiance)
    return std::nullopt;
  return cubeView(*plan.irradiance);
}

auto iblBrdfViewDescription(const IblUploadPlan &plan) -> graphics::ImageViewDescription {
  graphics::ImageViewDescription view;
  view.view_type = vk::ImageViewType::e2D;
  view.format = plan.brdf_lut.format;
  view.subresource_range = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  return view;
}

auto iblSpecularSamplerDescription(const IblUploadPlan &plan) -> graphics::SamplerDescription {
  return trilinearCubeSampler(plan.specular_mip_count);
}

auto iblIrradianceSamplerDescription(const IblUploadPlan &plan)
    -> std::optional<graphics::SamplerDescription> {
  if (!plan.irradiance)
    return std::nullopt;
  return trilinearCubeSampler(plan.irradiance->image.mip_levels);
}

auto iblBrdfSamplerDescription(const IblUploadPlan &) -> graphics::SamplerDescription {
  graphics::SamplerDescription sampler;
  sampler.mag_filter = vk::Filter::eLinear;
  sampler.min_filter = vk::Filter::eLinear;
  sampler.mipmap_mode = vk::SamplerMipmapMode::eNearest;
  sampler.address_mode_u = vk::SamplerAddressMode::eClampToEdge;
  sampler.address_mode_v = vk::SamplerAddressMode::eClampToEdge;
  sampler.address_mode_w = vk::SamplerAddressMode::eClampToEdge;
  sampler.min_lod = 0.0F;
  sampler.max_lod = 0.0F;
  return sampler;
}

auto checkIblSupport(const IblUploadPlan &plan, const IblFormatProperties &properties)
    -> terreate::Result<void> {
  if (auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, "checkIblSupport", problem));
  if (auto specular = checkFormat(plan.specular.format, properties.rgba32f, "R32G32B32A32_SFLOAT");
      !specular)
    return specular;
  return checkFormat(plan.brdf_lut.format, properties.rg32f, "R32G32_SFLOAT");
}

auto checkIblLimits(const IblUploadPlan &plan, const vk::PhysicalDeviceLimits &limits)
    -> terreate::Result<void> {
  constexpr const char *operation = "checkIblLimits";
  if (auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(IblUploadError::plan_mismatch, operation, problem));
  if (limits.maxImageArrayLayers < kFaces)
    return std::unexpected(fail(IblUploadError::array_layers_exceeded, operation,
                                "the device allows fewer than six array layers"));
  const auto side = [](const ImageUploadPlan &image) { return image.image.extent.width; };
  if (side(plan.specular) > limits.maxImageDimensionCube ||
      (plan.irradiance && side(*plan.irradiance) > limits.maxImageDimensionCube))
    return std::unexpected(fail(IblUploadError::image_dimension_exceeded, operation,
                                "a cube is wider than maxImageDimensionCube"));
  if (side(plan.brdf_lut) > limits.maxImageDimension2D)
    return std::unexpected(fail(IblUploadError::image_dimension_exceeded, operation,
                                "the BRDF LUT is wider than maxImageDimension2D"));
  return {};
}

} // namespace terreate::integration::asset_graphics
