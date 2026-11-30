// #481: explicit, opt-in GPU mip generation (MipGeneration::gpu_blit) on a real device.
//
// The source is a single-level 8x8 rgba8 linear (unorm) image with two layers (layer 0 has padded
// rows). The expected bytes are made without the Integration's help: the base level as it is, and
// each further level as the 2x2 average of the one before, rounded half up. A linear blit that
// halves a level exactly samples the centre of each 2x2 block, so it equals that average up to
// rounding; the tolerance is stated below (3 per channel, because the rounding of up to three
// chained levels adds up). The base level is uploaded and must be bit-exact.
// The explicit steps are recorded as the documentation says (plan with gpu_blit, createImage, the
// application's own barrier, the upload batch, recordImageMipBlit, recordImageUploadTransition, its
// own fence and retirement), once with the shader-read transition and once without, and with the
// full chain and with two levels. Every level and layer is read back and compared. The plan must
// show the blit steps before anything is created. The convenience layer refuses gpu_blit.
//
// GPU test on a headless Instance (no window system). A device that cannot blit the format linearly
// is reported as SKIP with the reason, never as PASS. The validation layer must be available:
// without it the test fails, and it must stay silent. No linker or platform mechanism is used.
#include <terreate/integration/asset_graphics/image_upload.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/retirement.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/transfer_commands.hpp>
#include <terreate/graphics/upload_batch.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

const char *test_name = "integration.asset_graphics.mip_blit";
int failures = 0;
std::size_t tested_formats = 0;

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
  std::printf("%s: mip_blit=SKIP reason=%s\n", test_name, reason);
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

// Reads every (mip, layer) of `image`, which is in `layout` and whose upload is complete, back
// with the explicit Graphics API, in a command buffer and fence of its own. The output is the
// tight rows of each subresource, like `tightBytes`. The readback buffer pads each subresource
// to 16 bytes, but the copies never write those padding bytes and a new buffer is not zeroed
// (a driver may hand out recycled memory), so the padding is dropped and never compared.
bool readBack(Gpu &gpu, const graphics::Image &image, const ag::ImageUploadPlan &plan,
              vk::ImageLayout layout, std::size_t texel_size, std::vector<std::byte> &out,
              const std::string &label) {
  std::vector<std::size_t> offsets;
  std::size_t total = 0;
  const std::size_t texel = texel_size;
  for (const auto &entry : plan.subresources) {
    const std::size_t tight = static_cast<std::size_t>(entry.region.imageExtent.width) *
                              entry.region.imageExtent.height * texel;
    offsets.push_back(total);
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

  // Leave the layout the upload stated (an old layout that is not the image's actual one is a
  // validation error). The upload is complete (the fence was waited on), so nothing needs to
  // be made available here.
  graphics::ImageBarrierDescription to_read;
  to_read.src_stage = vk::PipelineStageFlagBits2::eAllCommands;
  to_read.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
  to_read.dst_access = vk::AccessFlagBits2::eTransferRead;
  to_read.old_layout = layout;
  to_read.new_layout = vk::ImageLayout::eTransferSrcOptimal;
  to_read.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, plan.image.mip_levels, 0, plan.image.array_layers};
  if (!check(bool(graphics::recordImageBarrier(gpu.device, *command, image, to_read)),
             label + ": the stated layout -> transfer src"))
    return false;
  for (std::size_t i = 0; i < offsets.size(); ++i) {
    const auto &entry = plan.subresources[i];
    VkBufferImageCopy2 copy{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
    copy.bufferOffset = offsets[i];
    copy.imageSubresource = entry.region.imageSubresource;
    copy.imageExtent = entry.region.imageExtent;
    if (!check(bool(graphics::recordCopyImageToBuffer(gpu.device, *command, image,
                                                      vk::ImageLayout::eTransferSrcOptimal, *buffer,
                                                      std::span{&copy, 1})),
               label + ": copy a subresource into the buffer"))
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
  if (!check(back.size() >= total, label + ": the readback holds every subresource"))
    return false;
  out.clear();
  for (std::size_t i = 0; i < offsets.size(); ++i) {
    const auto &extent = plan.subresources[i].region.imageExtent;
    const std::size_t tight = static_cast<std::size_t>(extent.width) * extent.height * texel;
    out.insert(out.end(), back.begin() + static_cast<std::ptrdiff_t>(offsets[i]),
               back.begin() + static_cast<std::ptrdiff_t>(offsets[i] + tight));
  }
  graphics::RetirementQueue retirement;
  const bool retired = static_cast<bool>(retirement.retire(*readback, uses));
  const auto collected = retirement.collect();
  check(retired && collected && collected->collected == 1 && retirement.requireEmpty(),
        label + ": the readback staging is retired");
  return true;
}

constexpr std::uint32_t full_levels = 4; // 8x8 down to 1x1

// One level, two layers, 8x8, linear rgba8. Layer 0 has one texel of padding per row.
asset::ImageData makeImage(std::uint32_t extent = 8) {
  constexpr std::uint32_t layers = 2;
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.interpretation = asset::ColorInterpretation::linear;
  image.alpha = asset::AlphaMode::straight;
  image.extent = {extent, extent, 1};
  image.mip_levels = 1;
  image.array_layers = layers;
  const std::size_t texel = asset::byteSize(image.format);
  std::size_t offset = 0;
  for (std::uint32_t layer = 0; layer < layers; ++layer) {
    const std::size_t pitch = (extent + (layer == 0 ? 1U : 0U)) * texel;
    image.subresources.push_back({0, layer, offset, pitch, pitch * extent});
    offset += pitch * extent;
  }
  image.data.resize(offset);
  for (std::size_t i = 0; i < offset; ++i)
    image.data[i] = static_cast<std::byte>((i * 37U + 11U) & 0xFFU);
  return image;
}

graphics::ImageBarrierDescription copyBarrier(const ag::ImageUploadPlan &plan) {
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

// The expected bytes of every (layer, mip) in layer-major order, tight rows: the base level as it
// is, every other level the rounded 2x2 average of the one before.
std::vector<std::byte> expectedBytes(const asset::ImageData &data, std::uint32_t levels) {
  std::vector<std::byte> out;
  for (std::uint32_t layer = 0; layer < data.array_layers; ++layer) {
    const auto base = data.bytes(0, layer);
    const auto *entry = data.find(0, layer);
    std::uint32_t size = data.extent.width;
    std::vector<std::uint8_t> level;
    for (std::uint32_t y = 0; y < size; ++y)
      for (std::uint32_t x = 0; x < size * 4; ++x)
        level.push_back(static_cast<std::uint8_t>((*base)[y * entry->row_pitch + x]));
    for (std::uint32_t mip = 0; mip < levels; ++mip) {
      for (const auto value : level)
        out.push_back(static_cast<std::byte>(value));
      if (mip + 1 == levels)
        break;
      const std::uint32_t half = size / 2;
      std::vector<std::uint8_t> next;
      for (std::uint32_t y = 0; y < half; ++y)
        for (std::uint32_t x = 0; x < half; ++x)
          for (std::uint32_t c = 0; c < 4; ++c) {
            const auto at = [&](std::uint32_t dx, std::uint32_t dy) {
              return static_cast<unsigned>(level[((2 * y + dy) * size + 2 * x + dx) * 4 + c]);
            };
            next.push_back(
                static_cast<std::uint8_t>((at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1) + 2U) / 4U));
          }
      level = std::move(next);
      size = half;
    }
  }
  return out;
}

// The largest difference per channel between two equally long byte vectors over [begin, end).
unsigned maxDifference(const std::vector<std::byte> &a, const std::vector<std::byte> &b,
                       std::size_t begin, std::size_t end) {
  unsigned worst = 0;
  for (std::size_t i = begin; i < end && i < a.size() && i < b.size(); ++i) {
    const auto x = static_cast<unsigned>(a[i]);
    const auto y = static_cast<unsigned>(b[i]);
    worst = std::max(worst, x > y ? x - y : y - x);
  }
  return worst;
}

constexpr unsigned tolerance = 3;

// Plan, create, upload, blit, transition (or not), submit, wait, read back and compare.
bool gpuBlitPath(Gpu &gpu, const asset::ImageData &data, ag::LayoutTransition transition,
                 std::uint32_t levels, const std::string &label) {
  const std::uint32_t expected_levels = levels == 0 ? full_levels : levels;
  ag::ImageUploadDescription description;
  description.layout_transition = transition;
  description.mip_generation = ag::MipGeneration::gpu_blit;
  description.mip_options.levels = levels;
  auto plan = ag::planImageUpload(data, description);
  if (!check(bool(plan), label + ": plan"))
    return false;
  const bool shader_read = transition == ag::LayoutTransition::shader_read_only;
  check(plan->image.mip_levels == expected_levels && plan->subresources.size() == 2 &&
            plan->subresources[0].mip == 0 && plan->subresources[1].mip == 0 &&
            plan->blit_steps.size() == expected_levels - 1 && !plan->generated &&
            (plan->image.usage & vk::ImageUsageFlagBits::eTransferSrc) &&
            plan->final_layout == (shader_read ? vk::ImageLayout::eShaderReadOnlyOptimal
                                               : vk::ImageLayout::eTransferSrcOptimal) &&
            plan->blit_filter == vk::Filter::eLinear,
        label + ": the plan shows the levels, the steps and the layout");
  for (std::size_t i = 0; i < plan->blit_steps.size(); ++i) {
    const auto &step = plan->blit_steps[i];
    check(step.source_mip == i && step.destination_mip == i + 1 &&
              step.barrier.old_layout == vk::ImageLayout::eTransferDstOptimal &&
              step.barrier.new_layout == vk::ImageLayout::eTransferSrcOptimal &&
              step.region.srcSubresource.layerCount == 2 &&
              step.region.dstOffsets[1].x == static_cast<std::int32_t>(8U >> (i + 1)),
          label + ": a blit step names its levels, barrier and extent");
  }
  if (shader_read)
    check(plan->transition_barriers.size() == 1 &&
              plan->transition_barriers[0].old_layout == vk::ImageLayout::eTransferSrcOptimal,
          label + ": the transition starts from the layout the chain leaves");

  const auto properties =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, plan->format);
  if (!properties)
    return check(false, label + ": queryFormatProperties");
  const auto support = ag::checkMipBlitSupport(*plan, *properties);
  if (!support) {
    std::printf("%s: %s SKIP reason=no linear blit support for the format\n", test_name,
                label.c_str());
    return true;
  }
  ++tested_formats;

  auto image = ag::createImage(gpu.allocator, *plan);
  if (!check(bool(image), label + ": createImage"))
    return false;
  auto items = ag::imageUploadItems(*plan, data, *image);
  if (!check(bool(items) && items->size() == 2, label + ": only the base level is uploaded"))
    return false;

  // An inconsistent plan is refused on the real image (createImage as well).
  const auto mismatch = [&](auto edit, const char *what) {
    auto forged = *plan;
    edit(forged);
    check(hasError(ag::imageUploadItems(forged, data, *image), ag::ImageUploadError::plan_mismatch),
          label + ": " + what);
    check(hasError(ag::createImage(gpu.allocator, forged), ag::ImageUploadError::plan_mismatch),
          label + ": createImage: " + what);
  };
  mismatch([](ag::ImageUploadPlan &p) { p.blit_steps.pop_back(); }, "a missing blit step");
  mismatch([](ag::ImageUploadPlan &p) { p.blit_steps[0].destination_mip = 2; },
           "a blit step that names another level");
  mismatch([](ag::ImageUploadPlan &p) { p.blit_steps[0].region.dstOffsets[1].x = 1; },
           "a blit step with another extent");
  mismatch([](ag::ImageUploadPlan &p) { p.blit_filter = vk::Filter::eNearest; },
           "another blit filter");
  mismatch([](ag::ImageUploadPlan &p) { p.mip_generation = ag::MipGeneration::none; },
           "a none plan that has blit steps");
  mismatch([](ag::ImageUploadPlan &p) { p.image.usage &= ~vk::ImageUsageFlagBits::eTransferSrc; },
           "a gpu_blit plan without transfer-src usage");

  auto staging = graphics::prepareUploadBatch(gpu.allocator,
                                              graphics::UploadBatchDescription{.images = *items});
  if (!check(bool(staging), label + ": prepareUploadBatch"))
    return false;
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": CommandPool"))
    return false;
  auto command = pool->allocatePrimary();
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit) &&
                 graphics::recordImageBarrier(gpu.device, *command, *image, copyBarrier(*plan)) &&
                 graphics::recordUploadBatch(gpu.device, *command, *staging) &&
                 ag::recordImageMipBlit(gpu.device, *command, *plan, *image),
             label + ": recording up to the mip chain"))
    return false;
  if (shader_read &&
      !check(bool(ag::recordImageUploadTransition(gpu.device, *command, *plan, *image)),
             label + ": recordImageUploadTransition"))
    return false;
  if (!check(bool(command->end()), label + ": end"))
    return false;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": Fence"))
    return false;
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

  // The readback lists every level of the image: the layout plan of a CPU chain with the same
  // number of levels (only its extents and order are used).
  asset::MipChainOptions options;
  options.levels = expected_levels;
  auto chain = asset::generateMipChain(data, options);
  if (!check(bool(chain), label + ": generateMipChain for the layout"))
    return false;
  const auto layout = ag::planImageUpload(*chain);
  if (!check(bool(layout) && layout->image.mip_levels == expected_levels, label + ": layout plan"))
    return false;
  std::vector<std::byte> actual;
  if (!readBack(gpu, *image, *layout, plan->final_layout, asset::byteSize(data.format), actual,
                label))
    return false;
  const auto expected = expectedBytes(data, expected_levels);
  if (!check(actual.size() == expected.size(), label + ": the readback has every level"))
    return false;
  constexpr std::size_t base_bytes = 256;
  const std::size_t per_layer = expected.size() / 2;
  check(maxDifference(actual, expected, 0, base_bytes) == 0 &&
            maxDifference(actual, expected, per_layer, per_layer + base_bytes) == 0,
        label + ": the uploaded base level is bit-exact");
  const unsigned worst =
      std::max(maxDifference(actual, expected, base_bytes, per_layer),
               maxDifference(actual, expected, per_layer + base_bytes, expected.size()));
  check(worst <= tolerance, label + ": the generated levels equal the 2x2 average (tolerance " +
                                std::to_string(tolerance) + ", worst " + std::to_string(worst) +
                                ")");
  std::printf("%s: %s worst-difference=%u\n", test_name, label.c_str(), worst);
  return failures == 0;
}

// What is refused, with the error unchanged, and nothing is created.
void errorsPass(Gpu &gpu) {
  ag::ImageUploadDescription named;
  named.mip_generation = ag::MipGeneration::gpu_blit;
  const auto one_size = ag::planImageUpload(makeImage(1), named);
  check(hasError(one_size, ag::ImageUploadError::unsupported_option),
        "a 1x1 image has no level to generate: unsupported_option");
  const auto flat = makeImage();
  const auto chain = asset::generateMipChain(flat);
  if (check(bool(chain), "a chain to refuse"))
    check(hasError(ag::planImageUpload(*chain, named), asset::MipChainError::already_has_mips),
          "an image that already has mips is the MipChainError, unchanged");
  named.mip_options.levels = full_levels + 1;
  check(hasError(ag::planImageUpload(flat, named), asset::MipChainError::invalid_level_count),
        "more levels than the image has is the MipChainError, unchanged");
  named.mip_options.levels = 0;
  ag::ImageUploadConvenienceDescription convenience;
  convenience.mip_generation = ag::MipGeneration::gpu_blit;
  const auto refused =
      ag::uploadImageBlocking(gpu.device, gpu.allocator, gpu.queue, flat, wait_ns, convenience);
  check(hasError(refused, ag::ImageUploadError::unsupported_option),
        "the convenience refuses gpu_blit");

  const auto none_plan = ag::planImageUpload(flat);
  auto properties =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, vk::Format::eR8G8B8A8Unorm);
  if (check(bool(none_plan) && bool(properties), "a plan without gpu_blit and its properties")) {
    check(hasError(ag::checkMipBlitSupport(*none_plan, *properties),
                   ag::ImageUploadError::no_mip_blit),
          "checkMipBlitSupport: a plan without gpu_blit is no_mip_blit");
    auto blit_plan = ag::planImageUpload(flat, named);
    graphics::FormatProperties none_supported;
    none_supported.format = blit_plan ? blit_plan->format : vk::Format::eUndefined;
    check(blit_plan && hasError(ag::checkMipBlitSupport(*blit_plan, none_supported),
                                ag::ImageUploadError::blit_unsupported),
          "checkMipBlitSupport: a format without blit features is blit_unsupported");
  }
}

int exercise(Gpu &gpu, ValidationRecorder &recorder) {
  errorsPass(gpu);
  const auto data = makeImage();
  if (!gpuBlitPath(gpu, data, ag::LayoutTransition::shader_read_only, 0, "full chain, shader read"))
    return EXIT_FAILURE;
  if (!gpuBlitPath(gpu, data, ag::LayoutTransition::none, 0, "full chain, no transition"))
    return EXIT_FAILURE;
  if (!gpuBlitPath(gpu, data, ag::LayoutTransition::none, 2, "two levels, no transition"))
    return EXIT_FAILURE;
  check(recorder.warnings_or_errors.load() == 0, "the validation layer reports nothing");
  if (failures != 0)
    return EXIT_FAILURE;
  if (tested_formats == 0)
    return skip("the device cannot blit rgba8 unorm linearly");
  std::printf("%s: mip_blit=PASS validation-layer=PASS\n", test_name);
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
  description.application_name = "terreate-asset-graphics-mip-blit";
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
