// #325 step 3: a block-compressed asset::CompressedImageData goes to the GPU through the explicit
// steps (planCompressedImageUpload, createImage, compressedImageUploadItems, the application's own
// barrier, graphics::prepareUploadBatch / recordUploadBatch, the optional
// recordCompressedImageUploadTransition, its own fence and retirement) and is read back with the
// Graphics API and compared byte for byte with the data.
//
// The data comes from two places. Hand-made data has a pattern of bytes (any bytes are valid
// blocks for a copy; the GPU does not decode them) in a shape that is not a multiple of the block
// size (10x6 with 4 levels: 10x6, 5x3, 2x1, 1x1) for every format and interpretation, and a cube
// array (8x8, 3 levels, 2 layers of 6 faces). When the Basis Universal Adapter is built, real
// transcoder output is uploaded too: the tiny KTX2 fixtures of tests/basisu_fixtures.hpp,
// transcoded to each target. The readback is made independently of the plan: it derives the array
// layer of every image from (layer, face) with the documented rule `layer * faces + face`.
//
// A format the device cannot sample and copy into (checkCompressedFormatSupport) or read back
// from is reported as SKIP with the reason, never as PASS; the test is SKIP when no
// block-compressed format could be exercised. The validation layer must be available: without it
// the test fails, and it must stay silent. GPU test on a headless Instance. No linker or platform
// mechanism is used.
#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>
#include <terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp>

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/retirement.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/transfer_commands.hpp>
#include <terreate/graphics/upload_batch.hpp>

#if defined(TERREATE_TEST_WITH_BASISU)
#include <terreate/adapter/asset_basisu/transcoder.hpp>
#include <terreate/asset/ktx2.hpp>

#include "basisu_fixtures.hpp"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

using asset::ColorInterpretation;
using asset::CompressedFormat;

const char *test_name = "integration.asset_graphics.compressed";
int failures = 0;
std::set<std::string> exercised_formats; // block-compressed Vulkan formats that passed
std::set<std::string> skipped_formats;   // with the reason, for the summary
bool tampered_once = false;
std::size_t cube_images_viewed = 0; // uploads of six-face data whose eCube views were created
std::set<std::string> convenience_formats; // formats that passed through the convenience layer

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

int blocked(const char *message) {
  std::fprintf(stderr, "%s: validation=BLOCKED: %s\n", test_name, message);
  std::fflush(stderr);
  return EXIT_FAILURE;
}

int skip(const char *reason) {
  std::printf("%s: compressed=SKIP reason=%s\n", test_name, reason);
  return EXIT_SUCCESS;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

bool hasName(const std::vector<std::string> &names, std::string_view wanted) {
  return std::ranges::any_of(names, [&](const auto &name) { return name == wanted; });
}

struct ValidationRecorder {
  std::atomic<std::size_t> warnings_or_errors{0};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    if (event.severity != terreate::DiagnosticSeverity::warning &&
        event.severity != terreate::DiagnosticSeverity::error)
      return;
    for (const auto &category : event.categories) {
      if (category == "VALIDATION") {
        std::fprintf(stderr, "%s: validation message: %s\n", test_name, event.message.c_str());
        warnings_or_errors.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

constexpr std::uint64_t wait_ns = 10'000'000'000;

struct Gpu {
  graphics::Instance &instance;
  const graphics::PhysicalDeviceCandidate &candidate;
  graphics::Device &device;
  graphics::Allocator &allocator;
  graphics::Queue queue;
};

// Waits on the fence or ends the test as BLOCKED.
void mustWait(const graphics::Fence &fence, const char *what) {
  const auto waited = fence.wait(wait_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied)
    std::_Exit(blocked(what));
}

struct Shape {
  std::uint32_t width = 4;
  std::uint32_t height = 4;
  std::uint32_t levels = 1;
  std::uint32_t layers = 1;
  std::uint32_t faces = 1;
};

// A valid CompressedImageData of the given shape with a deterministic byte pattern.
asset::CompressedImageData makeData(CompressedFormat format, ColorInterpretation interpretation,
                                    const Shape &shape) {
  asset::CompressedImageData data;
  data.format = format;
  data.interpretation = interpretation;
  data.alpha = asset::hasAlpha(format) ? asset::AlphaMode::straight : asset::AlphaMode::none;
  data.extent = {shape.width, shape.height, 1};
  data.layers = shape.layers;
  data.faces = shape.faces;
  std::size_t offset = 0;
  for (std::uint32_t level = 0; level < shape.levels; ++level) {
    const auto extent = asset::mipExtent(data.extent, level);
    const std::size_t one = asset::imageByteSize(format, extent.width, extent.height).value_or(0);
    const std::size_t length = one * shape.layers * shape.faces;
    data.levels.push_back({offset, length});
    offset += length;
  }
  data.data.resize(offset);
  for (std::size_t i = 0; i < offset; ++i)
    data.data[i] = static_cast<std::byte>(((i * 131U) ^ (i >> 3U) ^ 0x5AU) & 255U);
  return data;
}

// Every image of the data in the order layer, face, mip: the independent description of what the
// image must hold. The array layer is the documented rule, not the plan's region.
struct ImageRef {
  std::uint32_t level;
  std::uint32_t layer;
  std::uint32_t face;
  std::uint32_t array_layer;
};
std::vector<ImageRef> imagesOf(const asset::CompressedImageData &data) {
  std::vector<ImageRef> refs;
  for (std::uint32_t layer = 0; layer < data.layers; ++layer)
    for (std::uint32_t face = 0; face < data.faces; ++face)
      for (std::uint32_t level = 0; level < data.levels.size(); ++level)
        refs.push_back({level, layer, face, layer * data.faces + face});
  return refs;
}

// Reads every image of `image` (which is in `layout`, upload complete) back with the explicit
// Graphics API into `out`: the tight blocks of each image, one after the other in the order of
// `imagesOf`. The readback buffer pads each image to 16 bytes (a block size multiple); the padding
// is never copied into `out`.
bool readBack(Gpu &gpu, const graphics::Image &image, const asset::CompressedImageData &data,
              vk::ImageLayout layout, std::vector<std::byte> &out, const std::string &label) {
  const auto refs = imagesOf(data);
  std::vector<std::size_t> offsets;
  std::vector<std::size_t> sizes;
  std::size_t total = 0;
  for (const auto &ref : refs) {
    const auto extent = data.levelExtent(ref.level);
    const std::size_t tight =
        asset::imageByteSize(data.format, extent.width, extent.height).value_or(0);
    offsets.push_back(total);
    sizes.push_back(tight);
    total += (tight + 15U) / 16U * 16U;
  }
  graphics::BufferDescription buffer_description;
  buffer_description.size = total;
  buffer_description.usage =
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc;
  auto buffer = graphics::createBuffer(gpu.allocator, buffer_description);
  if (!check(bool(buffer), label + ": readback source buffer"))
    return false;
  const std::array<graphics::BufferReadbackItem, 1> reads{
      graphics::BufferReadbackItem{&*buffer, 0, total}};
  auto readback = graphics::prepareReadbackBatch(
      gpu.allocator, graphics::ReadbackBatchDescription{.buffers = reads});
  if (!check(bool(readback), label + ": prepareReadbackBatch"))
    return false;

  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": readback CommandPool"))
    return false;
  auto command = pool->allocatePrimary();
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
             label + ": begin readback CommandBuffer"))
    return false;

  graphics::ImageBarrierDescription to_read;
  to_read.src_stage = vk::PipelineStageFlagBits2::eAllCommands;
  to_read.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
  to_read.dst_access = vk::AccessFlagBits2::eTransferRead;
  to_read.old_layout = layout;
  to_read.new_layout = vk::ImageLayout::eTransferSrcOptimal;
  to_read.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, static_cast<std::uint32_t>(data.levels.size()), 0,
      data.layers * data.faces};
  if (!check(bool(graphics::recordImageBarrier(gpu.device, *command, image, to_read)),
             label + ": the stated layout -> transfer src"))
    return false;
  for (std::size_t i = 0; i < refs.size(); ++i) {
    const auto extent = data.levelExtent(refs[i].level);
    VkBufferImageCopy2 copy{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
    copy.bufferOffset = offsets[i];
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, refs[i].level, refs[i].array_layer, 1};
    copy.imageExtent = {extent.width, extent.height, 1};
    if (!check(bool(graphics::recordCopyImageToBuffer(gpu.device, *command, image,
                                                      vk::ImageLayout::eTransferSrcOptimal, *buffer,
                                                      std::span{&copy, 1})),
               label + ": copy an image into the buffer"))
      return false;
  }
  VkMemoryBarrier2 to_readback{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_readback.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_readback.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  to_readback.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_readback.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
  if (!check(bool(graphics::recordBarriers(gpu.device, *command,
                                           {.memory = std::span{&to_readback, 1}})),
             label + ": image copies -> readback barrier"))
    return false;
  if (!check(bool(graphics::recordReadbackBatch(gpu.device, *command, *readback)),
             label + ": recordReadbackBatch"))
    return false;
  VkMemoryBarrier2 to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_host.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
  to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
  if (!check(graphics::recordBarriers(gpu.device, *command, {.memory = std::span{&to_host, 1}}) &&
                 command->end(),
             label + ": readback -> host barrier and end"))
    return false;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": readback Fence"))
    return false;
  static constexpr int domain = 0;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(gpu.device, gpu.queue, *fence, {&domain, 1},
                                        {.command_buffers = commands});
  if (!receipt)
    std::_Exit(blocked("readback submission failed"));
  mustWait(*fence, "the readback Fence did not prove the GPU work complete");
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  auto copied = graphics::tryCopyCompletedReadbackBatch(gpu.device, *readback, uses);
  if (!check(bool(copied), label + ": the completed readback is copied"))
    return false;
  const auto back = copied->dataFor(0);
  if (!check(back.size() >= total, label + ": the readback holds every image"))
    return false;
  out.clear();
  for (std::size_t i = 0; i < offsets.size(); ++i)
    out.insert(out.end(), back.begin() + static_cast<std::ptrdiff_t>(offsets[i]),
               back.begin() + static_cast<std::ptrdiff_t>(offsets[i] + sizes[i]));
  graphics::RetirementQueue retirement;
  const bool retired = static_cast<bool>(retirement.retire(*readback, uses));
  const auto collected = retirement.collect();
  check(retired && collected && collected->collected == 1 && retirement.requireEmpty(),
        label + ": the readback staging is retired");
  return true;
}

graphics::ImageBarrierDescription copyBarrier(const ag::CompressedImageUploadPlan &plan) {
  graphics::ImageBarrierDescription to_copy;
  to_copy.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
  to_copy.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
  to_copy.dst_access = vk::AccessFlagBits2::eTransferWrite;
  to_copy.old_layout = vk::ImageLayout::eUndefined;
  to_copy.new_layout = plan.copy_layout;
  to_copy.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, plan.image.mip_levels, 0, plan.image.array_layers};
  return to_copy;
}

// An edited plan or mismatching data must be refused as plan_mismatch by every step that takes
// them, before anything is created or recorded.
void tamperChecks(Gpu &gpu, const ag::CompressedImageUploadPlan &plan,
                  const asset::CompressedImageData &data, const graphics::Image &image,
                  const std::string &label) {
  const auto mismatch = [&](auto edit, const char *what) {
    auto forged = plan;
    edit(forged);
    check(hasError(ag::createImage(gpu.allocator, forged),
                   ag::CompressedImageUploadError::plan_mismatch),
          label + ": createImage: " + what);
    check(hasError(ag::compressedImageUploadItems(forged, data, image),
                   ag::CompressedImageUploadError::plan_mismatch),
          label + ": items: " + what);
  };
  using Plan = ag::CompressedImageUploadPlan;
  mismatch([](Plan &p) { p.format = vk::Format::eR8G8B8A8Unorm; }, "another format");
  mismatch([](Plan &p) { p.image.format = vk::Format::eR8G8B8A8Unorm; },
           "an image format that is not the plan's");
  mismatch([](Plan &p) { p.interpretation = ColorInterpretation::normal_map; },
           "an interpretation that maps to another format (or none)");
  mismatch([](Plan &p) { p.image.array_layers += 1; }, "array_layers that are not layers*faces");
  mismatch([](Plan &p) { p.faces = p.faces == 1 ? 6U : 1U; }, "faces that are not the image's");
  mismatch([](Plan &p) { p.image.flags ^= vk::ImageCreateFlagBits::eCubeCompatible; },
           "cube compatibility that does not follow the faces");
  mismatch([](Plan &p) { p.image.flags |= vk::ImageCreateFlagBits::eMutableFormat; },
           "a creation flag the plan never sets");
  mismatch([](Plan &p) { p.image.mip_levels += 1; }, "another mip count");
  mismatch([](Plan &p) { p.image.mip_levels = 40; }, "more mips than the extent has");
  mismatch([](Plan &p) { p.image.initial_layout = vk::ImageLayout::eTransferDstOptimal; },
           "an initial layout other than undefined");
  mismatch([](Plan &p) { p.image.extent.width += 1; }, "another extent");
  mismatch([](Plan &p) { p.image.usage &= ~vk::ImageUsageFlagBits::eSampled; }, "no sampled usage");
  mismatch([](Plan &p) { p.image.samples = vk::SampleCountFlagBits::e4; }, "multisampling");
  mismatch([](Plan &p) { p.copy_layout = vk::ImageLayout::eGeneral; }, "another copy layout");
  mismatch([](Plan &p) { p.subresources.pop_back(); }, "a missing subresource");
  mismatch([](Plan &p) { std::swap(p.subresources.front(), p.subresources.back()); },
           "subresources out of order");
  mismatch([](Plan &p) { p.subresources[0].byte_count += 16; }, "another byte count");
  mismatch([](Plan &p) { p.subresources[0].region.bufferRowLength += 4; }, "another row length");
  mismatch([](Plan &p) { p.subresources[0].region.bufferOffset = 16; }, "a staging offset");
  mismatch([](Plan &p) { p.subresources[0].region.imageExtent.width += 1; }, "another extent");
  mismatch([](Plan &p) { p.subresources[0].region.imageOffset.x = 4; }, "an image offset");
  mismatch([](Plan &p) { p.subresources[0].region.imageSubresource.baseArrayLayer = 1; },
           "another array layer");
  mismatch([](Plan &p) { p.subresources[0].region.imageSubresource.mipLevel = 1; },
           "another mip level");
  mismatch([](Plan &p) { p.subresources[0].region.pNext = &p; }, "a chained region");
  mismatch(
      [](Plan &p) {
        p.layout_transition = p.layout_transition == ag::LayoutTransition::none
                                  ? ag::LayoutTransition::shader_read_only
                                  : ag::LayoutTransition::none;
      },
      "the other transition choice without its barriers and layout");
  mismatch(
      [](Plan &p) {
        p.final_layout = p.final_layout == vk::ImageLayout::eShaderReadOnlyOptimal
                             ? vk::ImageLayout::eTransferDstOptimal
                             : vk::ImageLayout::eShaderReadOnlyOptimal;
      },
      "another final layout");
  mismatch([](Plan &p) { p.transition_barriers.emplace_back(); }, "an extra barrier");
  mismatch(
      [](Plan &p) {
        if (!p.transition_barriers.empty())
          p.transition_barriers.front().new_layout = vk::ImageLayout::eGeneral;
        else
          p.transition_barriers.emplace_back();
      },
      "a barrier to another layout");

  // The data and the image the items are made for.
  auto other = data;
  other.extent.width += 4;
  check(hasError(ag::compressedImageUploadItems(plan, other, image),
                 asset::CompressedImageError::level_size_mismatch) ||
            hasError(ag::compressedImageUploadItems(plan, other, image),
                     ag::CompressedImageUploadError::plan_mismatch),
        label + ": items: data of another extent is refused");
  auto shifted = data;
  shifted.data.insert(shifted.data.begin(), 16, std::byte{0});
  for (auto &level : shifted.levels)
    level.offset += 16;
  check(hasError(ag::compressedImageUploadItems(plan, shifted, image),
                 ag::CompressedImageUploadError::plan_mismatch),
        label + ": items: data with other offsets is plan_mismatch");
  auto fewer = data;
  if (fewer.levels.size() > 1) {
    fewer.levels.pop_back();
    check(!ag::compressedImageUploadItems(plan, fewer, image),
          label + ": items: data with fewer levels is refused");
  }
  auto invalid = data;
  invalid.data.pop_back();
  check(hasError(ag::compressedImageUploadItems(plan, invalid, image),
                 asset::CompressedImageError::level_out_of_bounds),
        label + ": items: invalid data is the asset error, unchanged");
  auto linear_variant = data;
  linear_variant.interpretation = data.interpretation == ColorInterpretation::srgb
                                      ? ColorInterpretation::linear
                                      : ColorInterpretation::srgb;
  if (asset::interpretationAllowed(linear_variant.format, linear_variant.interpretation) &&
      linear_variant.format != CompressedFormat::rgba8)
    check(hasError(ag::compressedImageUploadItems(plan, linear_variant, image),
                   ag::CompressedImageUploadError::plan_mismatch),
          label + ": items: data of the other interpretation is plan_mismatch");

  // An image that is not the one the plan describes.
  // Rebuild a consistent one-level plan from the data instead of editing by hand.
  auto one_level = data;
  one_level.levels.resize(1);
  one_level.data.resize(one_level.levels[0].offset + one_level.levels[0].byte_length);
  const auto other_plan = ag::planCompressedImageUpload(one_level);
  if (check(bool(other_plan), label + ": a plan of one level")) {
    check(hasError(ag::compressedImageUploadItems(*other_plan, one_level, image),
                   ag::CompressedImageUploadError::plan_mismatch) ||
              data.levels.size() == 1,
          label + ": items: an image with another mip count is plan_mismatch");
  }
}

enum class Outcome : std::uint8_t { passed, skipped, failed };

// The plan and the created image carry the cube flag exactly when the data has six faces, and the
// views follow: eCube of each cube of six layers (and eCubeArray of all of them when the device
// enabled imageCubeArray) for six faces; a cube view is refused before the native call for one
// face. The validation layer must stay silent (checked at the end of the test).
void cubeViewChecks(Gpu &gpu, const ag::CompressedImageUploadPlan &plan,
                    const graphics::Image &image, const std::string &label) {
  const bool cube = plan.faces == 6;
  const auto *configuration = image.configuration();
  check(plan.image.flags == (cube ? vk::ImageCreateFlags{vk::ImageCreateFlagBits::eCubeCompatible}
                                  : vk::ImageCreateFlags{}) &&
            configuration != nullptr && configuration->flags == plan.image.flags,
        label + ": the plan and the image state eCubeCompatible exactly for six faces");
  graphics::ImageViewDescription view;
  view.format = plan.format;
  view.view_type = vk::ImageViewType::eCube;
  view.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, plan.image.mip_levels, 0, 6};
  if (!cube) {
    check(hasError(graphics::createImageView(gpu.device, image, view),
                   graphics::ImageViewError::unsupported_configuration) ||
              plan.image.array_layers < 6,
          label + ": a cube view of a one-face image is refused by name");
    return;
  }
  for (std::uint32_t index = 0; index < plan.layers; ++index) {
    view.subresource_range.baseArrayLayer = 6 * index;
    const auto made = graphics::createImageView(gpu.device, image, view);
    check(made && made->configuration() != nullptr &&
              made->configuration()->effective.view_type == vk::ImageViewType::eCube &&
              made->correlatedWith(image),
          label + ": an eCube view of cube " + std::to_string(index));
  }
  if (gpu.device.plan()->enabledFeatures10().imageCubeArray) {
    view.view_type = vk::ImageViewType::eCubeArray;
    view.subresource_range.baseArrayLayer = 0;
    view.subresource_range.layerCount = plan.image.array_layers;
    check(bool(graphics::createImageView(gpu.device, image, view)),
          label + ": an eCubeArray view of every cube");
  }
}

// Plan, create, upload, transition (or not), submit, wait, read back and compare.
Outcome uploadAndCompare(Gpu &gpu, const asset::CompressedImageData &data,
                         ag::LayoutTransition transition, const std::string &label) {
  ag::CompressedImageUploadDescription description;
  description.layout_transition = transition;
  description.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  auto plan = ag::planCompressedImageUpload(data, description);
  if (!check(bool(plan), label + ": plan"))
    return Outcome::failed;
  const bool shader_read = transition == ag::LayoutTransition::shader_read_only;
  const std::uint32_t levels = static_cast<std::uint32_t>(data.levels.size());
  check(plan->image.mip_levels == levels && plan->image.array_layers == data.layers * data.faces &&
            plan->subresources.size() ==
                static_cast<std::size_t>(levels) * data.layers * data.faces &&
            plan->final_layout == (shader_read ? vk::ImageLayout::eShaderReadOnlyOptimal
                                               : vk::ImageLayout::eTransferDstOptimal),
        label + ": the plan shows the levels, layers, faces and the layout");

  const auto properties =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, plan->format);
  if (!check(bool(properties), label + ": queryFormatProperties"))
    return Outcome::failed;
  const std::string format_name = vk::to_string(plan->format);
  if (const auto support = ag::checkCompressedFormatSupport(*plan, *properties); !support) {
    std::printf("%s: format=%s SKIP reason=no optimal-tiling sampled-image and transfer-dst "
                "support (%s)\n",
                test_name, format_name.c_str(), label.c_str());
    skipped_formats.insert(format_name);
    return Outcome::skipped;
  }
  if (!properties->supports(vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits2::eTransferSrc)) {
    std::printf("%s: format=%s SKIP reason=no optimal-tiling transfer-src support for the "
                "readback (%s)\n",
                test_name, format_name.c_str(), label.c_str());
    skipped_formats.insert(format_name);
    return Outcome::skipped;
  }

  auto image = ag::createImage(gpu.allocator, *plan);
  if (!check(bool(image), label + ": createImage although the format is supported"))
    return Outcome::failed;
  auto items = ag::compressedImageUploadItems(*plan, data, *image);
  if (!check(bool(items) && items->size() == plan->subresources.size(),
             label + ": one upload item per subresource"))
    return Outcome::failed;
  if (!tampered_once) {
    tampered_once = true;
    tamperChecks(gpu, *plan, data, *image, label);
  }
  cubeViewChecks(gpu, *plan, *image, label);
  if (data.faces == 6)
    ++cube_images_viewed;

  auto staging = graphics::prepareUploadBatch(gpu.allocator,
                                              graphics::UploadBatchDescription{.images = *items});
  if (!check(bool(staging), label + ": prepareUploadBatch"))
    return Outcome::failed;
  bool staged = true;
  for (const auto &copy : staging->images())
    staged = staged &&
             copy.region.bufferOffset % std::max(4U, asset::bytesPerBlock(data.format)) == 0 &&
             copy.destination == &*image;
  check(staged, label + ": the staging offsets are multiples of the block size and of 4");

  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": CommandPool"))
    return Outcome::failed;
  auto command = pool->allocatePrimary();
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit) &&
                 graphics::recordImageBarrier(gpu.device, *command, *image, copyBarrier(*plan)) &&
                 graphics::recordUploadBatch(gpu.device, *command, *staging),
             label + ": recording the barrier and the upload"))
    return Outcome::failed;
  if (shader_read) {
    if (!check(bool(ag::recordCompressedImageUploadTransition(gpu.device, *command, *plan, *image)),
               label + ": recordCompressedImageUploadTransition"))
      return Outcome::failed;
  } else {
    check(hasError(ag::recordCompressedImageUploadTransition(gpu.device, *command, *plan, *image),
                   ag::CompressedImageUploadError::no_transition),
          label + ": a plan without a transition is no_transition");
  }
  if (!check(bool(command->end()), label + ": end"))
    return Outcome::failed;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": Fence"))
    return Outcome::failed;
  static constexpr int domain = 0;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(gpu.device, gpu.queue, *fence, {&domain, 1},
                                        {.command_buffers = commands});
  if (!receipt)
    std::_Exit(blocked("submission failed"));
  mustWait(*fence, "the Fence did not prove the GPU work complete");
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  graphics::RetirementQueue retirement;
  check(retirement.retire(*staging, uses) && retirement.collect() && retirement.requireEmpty(),
        label + ": staging retired");

  std::vector<std::byte> actual;
  if (!readBack(gpu, *image, data, plan->final_layout, actual, label))
    return Outcome::failed;
  std::vector<std::byte> expected;
  for (const auto &ref : imagesOf(data)) {
    const auto bytes = data.imageBytes(ref.level, ref.layer, ref.face);
    if (!check(bool(bytes), label + ": imageBytes"))
      return Outcome::failed;
    expected.insert(expected.end(), bytes->begin(), bytes->end());
  }
  const bool equal = actual.size() == expected.size() &&
                     std::memcmp(actual.data(), expected.data(), expected.size()) == 0;
  check(equal, label + ": the read-back bytes equal the data, byte for byte");
  if (equal && data.format != CompressedFormat::rgba8)
    exercised_formats.insert(format_name);
  std::printf("%s: format=%s %s %s\n", test_name, format_name.c_str(), label.c_str(),
              equal ? "PASS" : "FAIL");
  return equal ? Outcome::passed : Outcome::failed;
}

// ---- The convenience layer (compressed_image_upload_convenience.hpp), through both paths ----

std::vector<std::byte> tightBytesOf(const asset::CompressedImageData &data) {
  std::vector<std::byte> expected;
  for (const auto &ref : imagesOf(data)) {
    const auto bytes = data.imageBytes(ref.level, ref.layer, ref.face);
    if (bytes)
      expected.insert(expected.end(), bytes->begin(), bytes->end());
  }
  return expected;
}

std::uint64_t liveAllocations(Gpu &gpu) {
  VmaTotalStatistics statistics{};
  vmaCalculateStatistics(gpu.allocator.nativeHandle(), &statistics);
  return statistics.total.statistics.allocationCount;
}

// The application's support decision is required: properties that do not support the format
// (here: none at all, and the properties of another format) are format_unsupported before anything
// is created (no allocation, the command buffer untouched), on both entry points.
void convenienceRefusals(Gpu &gpu, const asset::CompressedImageData &data,
                         const graphics::FormatProperties &actual, const std::string &label) {
  const auto plan = ag::planCompressedImageUploadWithDefaults(data, {});
  if (!check(bool(plan), label + ": plan for the refusals"))
    return;
  graphics::FormatProperties none;
  none.format = plan->format;
  graphics::FormatProperties other = actual;
  other.format = plan->format == vk::Format::eBc7SrgbBlock ? vk::Format::eBc3SrgbBlock
                                                           : vk::Format::eBc7SrgbBlock;
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": a CommandPool for the refusals"))
    return;
  auto command = pool->allocatePrimary();
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(command && fence && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
             label + ": a command buffer for the refusals"))
    return;
  static constexpr int domain = 0;
  const auto allocations = liveAllocations(gpu);
  for (const auto *properties : {&none, &other}) {
    const auto submitted = ag::submitCompressedImageUpload(
        gpu.device, gpu.allocator, gpu.queue, *command, *fence, {&domain, 1}, data, *properties);
    check(hasError(submitted, ag::CompressedImageUploadError::format_unsupported),
          label + ": submitCompressedImageUpload refuses unsupported properties by name");
    check(command->state() == graphics::CommandBufferState::recording &&
              liveAllocations(gpu) == allocations,
          label + ": nothing is recorded or created before the refusal");
    const auto blocking = ag::uploadCompressedImageBlocking(gpu.device, gpu.allocator, gpu.queue,
                                                            data, *properties, wait_ns);
    check(hasError(blocking, ag::CompressedImageUploadError::format_unsupported) &&
              liveAllocations(gpu) == allocations,
          label + ": uploadCompressedImageBlocking refuses them too, creating nothing");
  }
}

// (a) submitCompressedImageUpload: no wait inside, the test waits and retires itself.
bool convenienceSubmit(Gpu &gpu, const asset::CompressedImageData &data,
                       const graphics::FormatProperties &properties,
                       ag::LayoutTransition transition, const std::string &label) {
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": CommandPool"))
    return false;
  auto command = pool->allocatePrimary();
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
             label + ": begin"))
    return false;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": Fence"))
    return false;
  ag::CompressedImageUploadConvenienceDescription description;
  description.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  description.layout_transition = transition;
  static constexpr int domain = 0;
  auto submission =
      ag::submitCompressedImageUpload(gpu.device, gpu.allocator, gpu.queue, *command, *fence,
                                      {&domain, 1}, data, properties, description);
  if (!check(bool(submission), label + ": submitCompressedImageUpload")) {
    if (!submission)
      std::fprintf(stderr, "%s: %s\n", test_name, submission.error().code().message().c_str());
    return false;
  }
  check(submission->plan.layout_transition == transition && command->isExecutable() &&
            submission->plan.image.flags ==
                (data.faces == 6 ? vk::ImageCreateFlags{vk::ImageCreateFlagBits::eCubeCompatible}
                                 : vk::ImageCreateFlags{}),
        label + ": the plan records the transition and the creation flags, the command is ended");
  const std::array<graphics::SubmissionReceipt, 1> uses{submission->receipt};
  graphics::RetirementQueue retirement;
  if (!check(retirement.retire(submission->staging, uses) && retirement.pendingCount() == 1,
             label + ": the staging owner is retired with the receipt")) {
    mustWait(*fence, "the Fence did not prove the GPU work complete");
    return false;
  }
  mustWait(*fence, "the Fence did not prove the GPU work complete");
  const auto collected = retirement.collect();
  check(collected && collected->collected == 1 && retirement.requireEmpty(),
        label + ": the staging is collected only once the Fence has signaled");
  std::vector<std::byte> actual;
  if (!readBack(gpu, submission->image, data, submission->plan.final_layout, actual, label))
    return false;
  return check(actual == tightBytesOf(data), label + ": the image holds the data, byte for byte");
}

// (b) uploadCompressedImageBlocking: complete and in the final layout on return.
bool convenienceBlocking(Gpu &gpu, const asset::CompressedImageData &data,
                         const graphics::FormatProperties &properties,
                         ag::LayoutTransition transition, const std::string &label) {
  ag::CompressedImageUploadConvenienceDescription description;
  description.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  description.layout_transition = transition;
  auto result = ag::uploadCompressedImageBlocking(gpu.device, gpu.allocator, gpu.queue, data,
                                                  properties, wait_ns, description);
  if (!check(bool(result), label + ": uploadCompressedImageBlocking")) {
    if (!result)
      std::fprintf(stderr, "%s: %s\n", test_name, result.error().code().message().c_str());
    return false;
  }
  check(result->plan.layout_transition == transition, label + ": the plan records the transition");
  cubeViewChecks(gpu, result->plan, result->image, label);
  std::vector<std::byte> actual;
  if (!readBack(gpu, result->image, data, result->plan.final_layout, actual, label))
    return false;
  return check(actual == tightBytesOf(data), label + ": the image holds the data, byte for byte");
}

// One data set through both convenience paths and both layouts, when the device supports the
// format with transfer-src (for the readback); otherwise SKIP with the reason, and the refusal
// with the device's own properties.
bool convenience(Gpu &gpu, const asset::CompressedImageData &data, const std::string &label) {
  const auto plan = ag::planCompressedImageUploadWithDefaults(data, {});
  if (!check(bool(plan), label + ": plan"))
    return false;
  const auto properties =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, plan->format);
  if (!check(bool(properties), label + ": queryFormatProperties"))
    return false;
  const std::string format_name = vk::to_string(plan->format);
  convenienceRefusals(gpu, data, *properties, label);
  const bool usable =
      properties->supports(vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits2::eSampledImage |
                                                          vk::FormatFeatureFlagBits2::eTransferDst |
                                                          vk::FormatFeatureFlagBits2::eTransferSrc);
  if (!usable) {
    // The device's own answer is what the convenience is given. When it lacks sampling or
    // transfer-dst (a real unsupported format), the convenience refuses by name.
    if (!properties->supports(vk::ImageTiling::eOptimal,
                              vk::FormatFeatureFlagBits2::eSampledImage |
                                  vk::FormatFeatureFlagBits2::eTransferDst)) {
      const auto refused = ag::uploadCompressedImageBlocking(gpu.device, gpu.allocator, gpu.queue,
                                                             data, *properties, wait_ns);
      check(hasError(refused, ag::CompressedImageUploadError::format_unsupported),
            label + ": the device's own properties of an unsupported format are refused by name");
    }
    std::printf("%s: convenience format=%s SKIP reason=no optimal-tiling sampled-image, "
                "transfer-dst and transfer-src support (%s)\n",
                test_name, format_name.c_str(), label.c_str());
    skipped_formats.insert(format_name);
    return true;
  }
  for (const auto transition :
       {ag::LayoutTransition::shader_read_only, ag::LayoutTransition::none}) {
    const std::string suffix =
        transition == ag::LayoutTransition::none ? " none" : " shader_read_only";
    const std::string submit_label = (label + " submit").append(suffix);
    const std::string blocking_label = (label + " blocking").append(suffix);
    if (!convenienceSubmit(gpu, data, *properties, transition, submit_label) ||
        !convenienceBlocking(gpu, data, *properties, transition, blocking_label))
      return false;
  }
  convenience_formats.insert(format_name);
  std::printf("%s: convenience format=%s %s PASS\n", test_name, format_name.c_str(), label.c_str());
  return true;
}

bool convenienceChecks(Gpu &gpu) {
  // Block formats in a shape that is not a multiple of the block, and a cube array.
  for (const auto format : {CompressedFormat::bc7_rgba, CompressedFormat::bc3_rgba,
                            CompressedFormat::etc2_rgba, CompressedFormat::astc_4x4_rgba}) {
    const std::string name = std::to_string(static_cast<int>(format));
    if (!convenience(gpu, makeData(format, ColorInterpretation::srgb, {10, 6, 4, 1, 1}),
                     "convenience hand-made 10x6 format " + name))
      return false;
    if (!convenience(gpu, makeData(format, ColorInterpretation::linear, {8, 8, 3, 2, 6}),
                     "convenience hand-made cube array format " + name))
      return false;
  }
  return true;
}

constexpr std::array all_formats{
    CompressedFormat::rgba8,    CompressedFormat::bc1_rgb,   CompressedFormat::bc3_rgba,
    CompressedFormat::bc4_r,    CompressedFormat::bc5_rg,    CompressedFormat::bc7_rgba,
    CompressedFormat::etc2_rgb, CompressedFormat::etc2_rgba, CompressedFormat::astc_4x4_rgba,
};

// Hand-made data: every format with every interpretation it allows (srgb, linear), in a shape that
// is not a multiple of the block size.
bool handMade(Gpu &gpu) {
  std::size_t index = 0;
  for (const auto format : all_formats) {
    for (const auto interpretation : {ColorInterpretation::srgb, ColorInterpretation::linear}) {
      if (!asset::interpretationAllowed(format, interpretation))
        continue;
      const auto data = makeData(format, interpretation, {10, 6, 4, 1, 1});
      const auto transition =
          (index++ % 2 == 0) ? ag::LayoutTransition::shader_read_only : ag::LayoutTransition::none;
      const std::string label = std::string("hand-made 10x6 format ") +
                                std::to_string(static_cast<int>(format)) +
                                (interpretation == ColorInterpretation::srgb ? " srgb" : " linear");
      if (uploadAndCompare(gpu, data, transition, label) == Outcome::failed)
        return false;
    }
  }
  // A cube array: two layers of six faces, three levels (8x8, 4x4, 2x2), on the first block format
  // the device supports.
  for (const auto format : {CompressedFormat::bc7_rgba, CompressedFormat::astc_4x4_rgba,
                            CompressedFormat::etc2_rgba, CompressedFormat::bc3_rgba}) {
    const auto data = makeData(format, ColorInterpretation::linear, {8, 8, 3, 2, 6});
    const auto outcome =
        uploadAndCompare(gpu, data, ag::LayoutTransition::shader_read_only,
                         "hand-made cube array format " + std::to_string(static_cast<int>(format)));
    if (outcome == Outcome::failed)
      return false;
  }
  return true;
}

#if defined(TERREATE_TEST_WITH_BASISU)
namespace bu = terreate::adapter::asset_basisu;
namespace fx = basisu_fixtures;

asset::CompressedImageSource parsed(std::span<const std::uint8_t> bytes) {
  asset::DecodeInput input;
  input.bytes = std::as_bytes(bytes);
  auto source = asset::parseKtx2(input);
  if (!source) {
    check(false, "parseKtx2 must accept the fixture: " + source.error().detail());
    std::abort();
  }
  return std::move(*source);
}

// Real transcoder output: the fixture to every target, with the interpretation of the source where
// the target allows it (the one- and two-channel targets need an explicit linear), alpha dropped
// for the RGB-only targets.
bool transcoded(Gpu &gpu, const char *name, std::span<const std::uint8_t> bytes, bool alpha,
                bool all_targets, ag::LayoutTransition transition) {
  const auto source = parsed(bytes);
  for (const auto target : all_formats) {
    if (!all_targets && target != CompressedFormat::bc7_rgba &&
        target != CompressedFormat::astc_4x4_rgba && target != CompressedFormat::etc2_rgba)
      continue;
    if (target == CompressedFormat::bc5_rg && !alpha)
      continue; // BC5 takes red and alpha of the source
    asset::TranscodeRequest request;
    request.target = target;
    request.discard_alpha = alpha;
    if (asset::componentCount(target) < 3)
      request.interpretation = ColorInterpretation::linear;
    const auto result = bu::transcodeKtx2(source, request);
    const std::string label =
        std::string("transcoded ") + name + " format " + std::to_string(static_cast<int>(target));
    if (!check(bool(result), label + ": transcodeKtx2"))
      return false;
    if (uploadAndCompare(gpu, *result, transition, label) == Outcome::failed)
      return false;
  }
  return true;
}

bool fromFixtures(Gpu &gpu) {
  return transcoded(gpu, "uastc_rgba_8x8", fx::uastc_rgba_8x8, true, true,
                    ag::LayoutTransition::shader_read_only) &&
         transcoded(gpu, "uastc_rgb_10x6", fx::uastc_rgb_10x6, false, true,
                    ag::LayoutTransition::none) &&
         transcoded(gpu, "uastc_array2_8x8", fx::uastc_array2_8x8, true, false,
                    ag::LayoutTransition::shader_read_only) &&
         transcoded(gpu, "uastc_cube_8x8", fx::uastc_cube_8x8, false, false,
                    ag::LayoutTransition::shader_read_only) &&
         transcoded(gpu, "etc1s_cube_8x8", fx::etc1s_cube_8x8, false, false,
                    ag::LayoutTransition::shader_read_only) &&
         transcoded(gpu, "uastc_cubearray2_8x8", fx::uastc_cubearray2_8x8, false, false,
                    ag::LayoutTransition::none) &&
         transcoded(gpu, "uastc_rgb_10x6_raw", fx::uastc_rgb_10x6_raw, false, false,
                    ag::LayoutTransition::shader_read_only);
}
#endif

int exercise(Gpu &gpu, ValidationRecorder &recorder) {
  if (!handMade(gpu) || !convenienceChecks(gpu))
    return EXIT_FAILURE;
#if defined(TERREATE_TEST_WITH_BASISU)
  if (!fromFixtures(gpu))
    return EXIT_FAILURE;
  std::printf("%s: source=hand-made+transcoded\n", test_name);
#else
  std::printf("%s: source=hand-made (the Basis Universal Adapter is not built)\n", test_name);
#endif
  check(recorder.warnings_or_errors.load() == 0, "the validation layer reports nothing");
  if (failures != 0)
    return EXIT_FAILURE;
  std::string exercised;
  for (const auto &name : exercised_formats)
    exercised += (exercised.empty() ? "" : ",") + name;
  std::string skipped;
  for (const auto &name : skipped_formats)
    skipped += (skipped.empty() ? "" : ",") + name;
  std::string convenient;
  for (const auto &name : convenience_formats)
    convenient += (convenient.empty() ? "" : ",") + name;
  std::printf("%s: convenience-exercised=%s\n", test_name, convenient.c_str());
  std::printf("%s: exercised=%s\n%s: skipped=%s\n%s: cube-views=%zu uploads of six-face data\n",
              test_name, exercised.c_str(), test_name, skipped.c_str(), test_name,
              cube_images_viewed);
  if (exercised_formats.empty())
    return skip("the device supports no block-compressed format for sampled images and transfers");
  std::printf("%s: compressed=PASS validation-layer=PASS\n", test_name);
  return EXIT_SUCCESS;
}

int gpuTest() {
  const auto capabilities = graphics::queryInstanceCapabilities();
  if (!capabilities)
    return blocked("Vulkan loader capability query");
  if (!hasName(capabilities->available_layers, "VK_LAYER_KHRONOS_validation") ||
      !hasName(capabilities->available_extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
    return blocked("the validation layer and VK_EXT_debug_utils are required");
  graphics::InstanceDescription description;
  description.api_version = VK_API_VERSION_1_3;
  description.application_name = "terreate-asset-graphics-compressed";
  description.required_layers = {"VK_LAYER_KHRONOS_validation"};
  description.debug_utils = graphics::DebugUtilsMode::required;
  const auto plan = graphics::resolveInstance(description, *capabilities);
  if (!plan)
    return blocked("Vulkan 1.3 Instance");
  ValidationRecorder recorder;
  auto instance = graphics::createInstance(*plan, terreate::DiagnosticSinkView::bind(recorder));
  if (!instance)
    return blocked("Vulkan Instance");
  auto inventory = graphics::queryPhysicalDevices(*instance);
  if (!inventory)
    return blocked("physical device enumeration");

  for (const auto &candidate : *inventory) {
    graphics::DeviceDescription request;
    graphics::DeviceQueueRequest queue_request;
    queue_request.caller_id = "main";
    queue_request.strength = graphics::RequirementStrength::required;
    queue_request.required_flags = vk::QueueFlagBits::eGraphics;
    request.queue_requests = {queue_request};
    request.required_features_13.synchronization2 = VK_TRUE;
    request.optional_features.imageCubeArray = VK_TRUE; // for the eCubeArray view, when present
    const auto device_plan = graphics::resolveDevice(candidate, request);
    if (!device_plan)
      continue;
    int status = EXIT_FAILURE;
    {
      auto device = graphics::createDevice(*instance, *device_plan);
      if (!device)
        return blocked("Device with synchronization2");
      const graphics::Queue queue = device->queue("main");
      if (!queue.valid())
        return blocked("graphics Queue");
      auto allocator = graphics::createAllocator(*instance, candidate, *device);
      if (!allocator)
        return blocked("Allocator");
      Gpu gpu{*instance, candidate, *device, *allocator, queue};
      status = exercise(gpu, recorder);
    }
    if (status != EXIT_SUCCESS)
      return status;
    check(recorder.warnings_or_errors.load() == 0,
          "the validation layer reports nothing after destruction");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  return skip("no device with a graphics queue and synchronization2");
}

} // namespace

int main() { return gpuTest(); }
