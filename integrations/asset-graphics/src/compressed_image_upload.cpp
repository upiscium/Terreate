#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>

#include <limits>
#include <new>
#include <optional>
#include <string>
#include <utility>

namespace terreate::integration::asset_graphics {
namespace {

class CompressedImageUploadErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.compressed_image_upload";
  }
  std::string message(int value) const override {
    switch (static_cast<CompressedImageUploadError>(value)) {
    case CompressedImageUploadError::no_vulkan_format:
      return "the format and color interpretation have no Vulkan format";
    case CompressedImageUploadError::size_overflow:
      return "a size does not fit its Vulkan field";
    case CompressedImageUploadError::unsupported_option:
      return "a choice holds an undefined value or a required field is empty";
    case CompressedImageUploadError::plan_mismatch:
      return "the plan, the image data or the image are not consistent with each other";
    case CompressedImageUploadError::no_transition:
      return "the plan states no layout transition";
    case CompressedImageUploadError::format_unsupported:
      return "the device does not support the format as a sampled transfer destination";
    case CompressedImageUploadError::wait_timeout:
      return "the upload fence did not signal in time";
    }
    return "unknown compressed image upload error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(CompressedImageUploadError error, const char *operation,
                     const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

// The Vulkan format of a block format and color interpretation: the SRGB variant for `srgb`, the
// UNORM variant otherwise. Nothing for a format without the variant the interpretation needs.
std::optional<vk::Format> toVulkan(asset::CompressedFormat format,
                                   asset::ColorInterpretation interpretation) noexcept {
  const bool srgb = interpretation == asset::ColorInterpretation::srgb;
  switch (format) {
  case asset::CompressedFormat::rgba8:
    return srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm;
  case asset::CompressedFormat::bc1_rgb:
    return srgb ? vk::Format::eBc1RgbSrgbBlock : vk::Format::eBc1RgbUnormBlock;
  case asset::CompressedFormat::bc3_rgba:
    return srgb ? vk::Format::eBc3SrgbBlock : vk::Format::eBc3UnormBlock;
  case asset::CompressedFormat::bc4_r:
    if (srgb)
      return std::nullopt;
    return vk::Format::eBc4UnormBlock;
  case asset::CompressedFormat::bc5_rg:
    if (srgb)
      return std::nullopt;
    return vk::Format::eBc5UnormBlock;
  case asset::CompressedFormat::bc7_rgba:
    return srgb ? vk::Format::eBc7SrgbBlock : vk::Format::eBc7UnormBlock;
  case asset::CompressedFormat::etc2_rgb:
    return srgb ? vk::Format::eEtc2R8G8B8SrgbBlock : vk::Format::eEtc2R8G8B8UnormBlock;
  case asset::CompressedFormat::etc2_rgba:
    return srgb ? vk::Format::eEtc2R8G8B8A8SrgbBlock : vk::Format::eEtc2R8G8B8A8UnormBlock;
  case asset::CompressedFormat::astc_4x4_rgba:
    return srgb ? vk::Format::eAstc4x4SrgbBlock : vk::Format::eAstc4x4UnormBlock;
  }
  return std::nullopt;
}

constexpr std::uint64_t max31 = std::numeric_limits<std::int32_t>::max();

// The copy region of one image (one mip of one array layer). Nothing when a row does not fit the
// Vulkan limit (VUID 09108: a row in bytes fits 31 bits).
struct Geometry {
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  std::uint64_t bytes = 0;
};
std::optional<Geometry> geometryOf(asset::CompressedFormat format, const asset::ImageExtent &base,
                                   std::uint32_t mip, std::uint32_t array_layer) noexcept {
  const auto extent = asset::mipExtent(base, mip);
  const std::uint64_t blocks_x = asset::blockCount(extent.width, asset::blockWidth(format));
  const std::uint64_t row_bytes = blocks_x * asset::bytesPerBlock(format);
  const auto bytes = asset::imageByteSize(format, extent.width, extent.height);
  if (row_bytes > max31 || !bytes || *bytes > std::numeric_limits<std::size_t>::max())
    return std::nullopt;
  Geometry geometry;
  geometry.bytes = *bytes;
  geometry.region.bufferOffset = 0;
  geometry.region.bufferRowLength =
      static_cast<std::uint32_t>(blocks_x * asset::blockWidth(format));
  geometry.region.bufferImageHeight = 0;
  geometry.region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, array_layer, 1};
  geometry.region.imageOffset = {0, 0, 0};
  geometry.region.imageExtent = {extent.width, extent.height, 1};
  return geometry;
}

bool sameRegion(const VkBufferImageCopy2 &a, const VkBufferImageCopy2 &b) noexcept {
  return a.sType == b.sType && a.pNext == nullptr && b.pNext == nullptr &&
         a.bufferOffset == b.bufferOffset && a.bufferRowLength == b.bufferRowLength &&
         a.bufferImageHeight == b.bufferImageHeight &&
         a.imageSubresource.aspectMask == b.imageSubresource.aspectMask &&
         a.imageSubresource.mipLevel == b.imageSubresource.mipLevel &&
         a.imageSubresource.baseArrayLayer == b.imageSubresource.baseArrayLayer &&
         a.imageSubresource.layerCount == b.imageSubresource.layerCount &&
         a.imageOffset.x == b.imageOffset.x && a.imageOffset.y == b.imageOffset.y &&
         a.imageOffset.z == b.imageOffset.z && a.imageExtent.width == b.imageExtent.width &&
         a.imageExtent.height == b.imageExtent.height && a.imageExtent.depth == b.imageExtent.depth;
}

// The barrier `shader_read_only` implies for an image with these mips and array layers.
graphics::ImageBarrierDescription shaderReadBarrier(const graphics::ImageDescription &image,
                                                    vk::PipelineStageFlags2 consumer_stages) {
  graphics::ImageBarrierDescription barrier;
  barrier.src_stage = vk::PipelineStageFlagBits2::eTransfer;
  barrier.src_access = vk::AccessFlagBits2::eTransferWrite;
  barrier.dst_stage = consumer_stages;
  barrier.dst_access = vk::AccessFlagBits2::eShaderSampledRead;
  barrier.old_layout = vk::ImageLayout::eTransferDstOptimal;
  barrier.new_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
  barrier.subresource_range = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0,
                                                        image.mip_levels, 0, image.array_layers};
  barrier.src_queue_family = VK_QUEUE_FAMILY_IGNORED;
  barrier.dst_queue_family = VK_QUEUE_FAMILY_IGNORED;
  return barrier;
}

bool sameBarrier(const graphics::ImageBarrierDescription &a,
                 const graphics::ImageBarrierDescription &b) noexcept {
  const auto &ra = a.subresource_range;
  const auto &rb = b.subresource_range;
  return a.src_stage == b.src_stage && a.src_access == b.src_access && a.dst_stage == b.dst_stage &&
         a.dst_access == b.dst_access && a.old_layout == b.old_layout &&
         a.new_layout == b.new_layout && ra.aspectMask == rb.aspectMask &&
         ra.baseMipLevel == rb.baseMipLevel && ra.levelCount == rb.levelCount &&
         ra.baseArrayLayer == rb.baseArrayLayer && ra.layerCount == rb.layerCount &&
         a.src_queue_family == b.src_queue_family && a.dst_queue_family == b.dst_queue_family;
}

bool hasUsage(vk::ImageUsageFlags usage, vk::ImageUsageFlags needed) noexcept {
  return (usage & needed) == needed;
}

// A description of what is wrong with `plan`, or an empty string when it is consistent on its own:
// the format mapping, the image description, the required usage, the copy layout, the transition
// and one entry per (mip, array layer) in array-layer-major order whose regions and byte counts
// are the ones the extent implies.
std::string planProblem(const CompressedImageUploadPlan &plan) {
  const auto &image = plan.image;
  const auto mapped = toVulkan(plan.source_format, plan.interpretation);
  if (plan.format == vk::Format::eUndefined || !mapped || *mapped != plan.format ||
      image.format != plan.format)
    return "the format is not the one the source format and interpretation map to";
  if (image.dimensions != vk::ImageType::e2D || image.extent.depth != 1 ||
      image.extent.width == 0 || image.extent.height == 0)
    return "the image is not a 2D image of non-zero extent";
  if (image.mip_levels == 0 || plan.layers == 0 || (plan.faces != 1 && plan.faces != 6))
    return "the image has no mip level or layer, or the faces are neither 1 nor 6";
  if (static_cast<std::uint64_t>(plan.layers) * plan.faces != image.array_layers)
    return "array_layers is not layers times faces";
  if (image.mip_levels > asset::maxMipLevels({image.extent.width, image.extent.height, 1}))
    return "mip_levels is above the full mip chain of the extent";
  if (image.flags != (plan.faces == 6
                          ? vk::ImageCreateFlags{vk::ImageCreateFlagBits::eCubeCompatible}
                          : vk::ImageCreateFlags{}))
    return "the image flags are not eCubeCompatible exactly when the data has six faces";
  if (image.initial_layout != vk::ImageLayout::eUndefined)
    return "the image does not start in eUndefined";
  if (image.samples != vk::SampleCountFlagBits::e1)
    return "the image is multisampled";
  if (image.tiling != vk::ImageTiling::eOptimal)
    return "the image is not optimally tiled";
  if (!hasUsage(image.usage,
                vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled))
    return "image.usage lacks eTransferDst or eSampled";
  if (plan.copy_layout != vk::ImageLayout::eTransferDstOptimal)
    return "copy_layout is not eTransferDstOptimal";
  switch (plan.layout_transition) {
  case LayoutTransition::none:
    if (plan.final_layout != plan.copy_layout || !plan.transition_barriers.empty())
      return "a plan without a transition has a final layout or barriers of a transition";
    break;
  case LayoutTransition::shader_read_only:
    if (plan.final_layout != vk::ImageLayout::eShaderReadOnlyOptimal ||
        plan.transition_barriers.size() != 1 || !plan.transition_barriers.front().dst_stage ||
        !sameBarrier(plan.transition_barriers.front(),
                     shaderReadBarrier(image, plan.transition_barriers.front().dst_stage)))
      return "the transition barrier is not the one shader_read_only implies";
    break;
  default:
    return "layout_transition holds an undefined value";
  }
  const std::uint64_t expected = static_cast<std::uint64_t>(image.mip_levels) * image.array_layers;
  if (plan.subresources.size() != expected)
    return "the plan does not have one subresource per mip, layer and face";
  const asset::ImageExtent base{image.extent.width, image.extent.height, 1};
  for (std::size_t i = 0; i < plan.subresources.size(); ++i) {
    const auto &entry = plan.subresources[i];
    const auto array_layer = static_cast<std::uint32_t>(i / image.mip_levels);
    const auto mip = static_cast<std::uint32_t>(i % image.mip_levels);
    if (entry.mip != mip || entry.layer != array_layer / plan.faces ||
        entry.face != array_layer % plan.faces)
      return "the subresources are not in array-layer-major order";
    const auto geometry = geometryOf(plan.source_format, base, mip, array_layer);
    if (!geometry || entry.byte_count != geometry->bytes ||
        !sameRegion(entry.region, geometry->region))
      return "a subresource's region or byte count is not the one its mip implies";
  }
  return {};
}

bool configurationMatches(const graphics::Image &destination,
                          const CompressedImageUploadPlan &plan) {
  const auto *configuration = destination.configuration();
  return destination.valid() && configuration != nullptr &&
         configuration->format == plan.image.format &&
         configuration->dimensions == vk::ImageType::e2D &&
         configuration->extent == plan.image.extent &&
         configuration->mip_levels == plan.image.mip_levels &&
         configuration->array_layers == plan.image.array_layers &&
         configuration->samples == vk::SampleCountFlagBits::e1 &&
         configuration->flags == plan.image.flags &&
         hasUsage(configuration->usage, vk::ImageUsageFlagBits::eTransferDst);
}

} // namespace

const std::error_category &compressed_image_upload_error_category() noexcept {
  static const CompressedImageUploadErrorCategory category;
  return category;
}
std::error_code make_error_code(CompressedImageUploadError error) noexcept {
  return {static_cast<int>(error), compressed_image_upload_error_category()};
}

auto planCompressedImageUpload(const asset::CompressedImageData &image,
                               const CompressedImageUploadDescription &description)
    -> terreate::Result<CompressedImageUploadPlan> {
  constexpr const char *operation = "planCompressedImageUpload";
  if (const auto valid = asset::validate(image); !valid)
    return std::unexpected(valid.error());
  if (description.layout_transition != LayoutTransition::none &&
      description.layout_transition != LayoutTransition::shader_read_only)
    return std::unexpected(fail(CompressedImageUploadError::unsupported_option, operation,
                                "only LayoutTransition::none and shader_read_only are defined"));
  if (description.layout_transition == LayoutTransition::shader_read_only &&
      !description.consumer_stages)
    return std::unexpected(fail(CompressedImageUploadError::unsupported_option, operation,
                                "shader_read_only needs at least one consumer stage"));
  const auto format = toVulkan(image.format, image.interpretation);
  if (!format)
    return std::unexpected(fail(CompressedImageUploadError::no_vulkan_format, operation,
                                "the format has no Vulkan format for this color interpretation"));
  const std::uint64_t array_layers = static_cast<std::uint64_t>(image.layers) * image.faces;
  if (array_layers > std::numeric_limits<std::uint32_t>::max())
    return std::unexpected(fail(CompressedImageUploadError::size_overflow, operation,
                                "layers times faces does not fit 32 bits"));

  CompressedImageUploadPlan plan;
  plan.format = *format;
  plan.source_format = image.format;
  plan.interpretation = image.interpretation;
  plan.layers = image.layers;
  plan.faces = image.faces;
  plan.image.format = *format;
  plan.image.extent = vk::Extent3D{image.extent.width, image.extent.height, 1};
  plan.image.dimensions = vk::ImageType::e2D;
  plan.image.mip_levels = static_cast<std::uint32_t>(image.levels.size());
  plan.image.array_layers = static_cast<std::uint32_t>(array_layers);
  plan.image.samples = vk::SampleCountFlagBits::e1;
  plan.image.tiling = vk::ImageTiling::eOptimal;
  plan.image.usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled |
                     description.extra_usage;
  plan.image.initial_layout = vk::ImageLayout::eUndefined;
  plan.image.allocation = description.allocation;
  // Six faces (a cube map, or cubes of a cube map array) make the image cube-compatible, so an
  // eCube / eCubeArray view of it can be created; one face leaves the flags empty.
  plan.image.flags =
      image.faces == 6 ? vk::ImageCreateFlagBits::eCubeCompatible : vk::ImageCreateFlags{};

  plan.layout_transition = description.layout_transition;
  plan.final_layout = plan.copy_layout;
  if (description.layout_transition == LayoutTransition::shader_read_only) {
    plan.final_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
    plan.transition_barriers.push_back(shaderReadBarrier(plan.image, description.consumer_stages));
  }

  // The data is valid, so every level is inside `image.data` and the number of images is bounded
  // by its size.
  plan.subresources.reserve(static_cast<std::size_t>(plan.image.mip_levels) * array_layers);
  for (std::uint32_t array_layer = 0; array_layer < plan.image.array_layers; ++array_layer) {
    const std::uint32_t layer = array_layer / image.faces;
    const std::uint32_t face = array_layer % image.faces;
    for (std::uint32_t mip = 0; mip < plan.image.mip_levels; ++mip) {
      const auto bytes = image.imageBytes(mip, layer, face);
      if (!bytes)
        return std::unexpected(bytes.error());
      const auto geometry = geometryOf(image.format, image.extent, mip, array_layer);
      const std::string where = "mip " + std::to_string(mip) + " layer " + std::to_string(layer) +
                                " face " + std::to_string(face);
      if (!geometry)
        return std::unexpected(fail(CompressedImageUploadError::size_overflow, operation,
                                    where + ": a row exceeds 2^31 - 1 bytes"));
      CompressedImageUploadSubresource subresource;
      subresource.mip = mip;
      subresource.layer = layer;
      subresource.face = face;
      subresource.data_offset = static_cast<std::size_t>(bytes->data() - image.data.data());
      subresource.byte_count = bytes->size();
      subresource.region = geometry->region;
      plan.subresources.push_back(subresource);
    }
  }
  return plan;
}

auto createImage(const graphics::Allocator &allocator, const CompressedImageUploadPlan &plan)
    -> terreate::Result<graphics::Image> {
  if (const auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(CompressedImageUploadError::plan_mismatch, "createImage", problem));
  return graphics::createImage(allocator, plan.image);
}

auto compressedImageUploadItems(const CompressedImageUploadPlan &plan,
                                const asset::CompressedImageData &image,
                                const graphics::Image &destination)
    -> terreate::Result<std::vector<graphics::ImageUploadItem>> {
  constexpr const char *operation = "compressedImageUploadItems";
  if (const auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(CompressedImageUploadError::plan_mismatch, operation, problem));
  if (!configurationMatches(destination, plan))
    return std::unexpected(fail(CompressedImageUploadError::plan_mismatch, operation,
                                "the image is invalid or differs from the plan's image"));
  if (const auto valid = asset::validate(image); !valid)
    return std::unexpected(valid.error());
  const auto format = toVulkan(image.format, image.interpretation);
  if (!format || *format != plan.format || image.format != plan.source_format ||
      image.interpretation != plan.interpretation || image.extent.depth != 1 ||
      image.extent.width != plan.image.extent.width ||
      image.extent.height != plan.image.extent.height ||
      image.levels.size() != plan.image.mip_levels || image.layers != plan.layers ||
      image.faces != plan.faces)
    return std::unexpected(fail(CompressedImageUploadError::plan_mismatch, operation,
                                "the image data differs from the one the plan was made from"));

  std::vector<graphics::ImageUploadItem> items;
  items.reserve(plan.subresources.size());
  for (const auto &entry : plan.subresources) {
    const auto bytes = image.imageBytes(entry.mip, entry.layer, entry.face);
    if (!bytes ||
        static_cast<std::size_t>(bytes->data() - image.data.data()) != entry.data_offset ||
        bytes->size() != entry.byte_count)
      return std::unexpected(
          fail(CompressedImageUploadError::plan_mismatch, operation,
               "mip " + std::to_string(entry.mip) + " layer " + std::to_string(entry.layer) +
                   " face " + std::to_string(entry.face) + " differs from the plan's subresource"));
    graphics::ImageUploadItem item;
    item.destination = &destination;
    item.copy_layout = plan.copy_layout;
    item.region = entry.region;
    item.bytes = *bytes;
    items.push_back(item);
  }
  return items;
}

auto recordCompressedImageUploadTransition(const graphics::Device &device,
                                           const graphics::CommandBuffer &command,
                                           const CompressedImageUploadPlan &plan,
                                           const graphics::Image &image) -> terreate::Result<void> {
  constexpr const char *operation = "recordCompressedImageUploadTransition";
  if (const auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(CompressedImageUploadError::plan_mismatch, operation, problem));
  if (plan.layout_transition == LayoutTransition::none)
    return std::unexpected(fail(CompressedImageUploadError::no_transition, operation,
                                "the plan was made with LayoutTransition::none"));
  if (!configurationMatches(image, plan))
    return std::unexpected(fail(CompressedImageUploadError::plan_mismatch, operation,
                                "the image is invalid or differs from the plan's image"));
  std::vector<VkImageMemoryBarrier2> barriers;
  barriers.reserve(plan.transition_barriers.size());
  for (const auto &description : plan.transition_barriers)
    barriers.push_back(graphics::imageBarrier(image, description));
  return graphics::recordBarriers(device, command, {.images = barriers});
}

auto checkCompressedFormatSupport(const CompressedImageUploadPlan &plan,
                                  const graphics::FormatProperties &properties)
    -> terreate::Result<void> {
  constexpr const char *operation = "checkCompressedFormatSupport";
  if (properties.format != plan.format ||
      !properties.supports(vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits2::eSampledImage |
                                                          vk::FormatFeatureFlagBits2::eTransferDst))
    return std::unexpected(fail(CompressedImageUploadError::format_unsupported, operation,
                                "the format does not support sampling and transfer destination "
                                "with optimal tiling, or the properties are those of another "
                                "format"));
  return {};
}

} // namespace terreate::integration::asset_graphics
