// #344 part 2: the GPU proof of the glyph atlas upload. For every legal (atlas kind, page format,
// interpretation, alpha) combination the device can use, a two page atlas with a known pixel
// pattern (tests/glyph_atlas_fixture.hpp; the pages have padded row pitches that the plan removes)
//   1. is planned (planGlyphAtlasUpload), checked against the device (checkGlyphAtlasSupport,
//      checkGlyphAtlasLimits), created (createGlyphAtlasImage) and uploaded with the explicit steps
//      (glyphAtlasUploadItems, the upload batch, the shader_read_only transition);
//   2. gets the ImageView and the Sampler the plan describes (glyphAtlasViewDescription,
//      glyphAtlasSamplerDescription): an e2DArray view over both layers, with the R/B swizzle of
//      color_bgra, and the linear clamp sampler of the baseline shader;
//   3. is read back through that view with the COMPUTE shader of tests/texel_fetch_shader.hpp
//      (texelFetch of every texel of every layer of the sampler2DArray, four floats per texel into
//      a storage buffer), and every value is compared with the value computed here from the
//      pattern: 8-bit data must come back as the exact byte, float data bit for bit, sRGB data
//      through the sRGB decode, color_bgra with R and B swapped by the view, rgb8 data as rgba8
//      with alpha 1.0 (255). A negative control proves that the comparison can fail: for
//      color_bgra the values must DIFFER from the unswapped expectation.
// A combination the device cannot use (checkGlyphAtlasSupport, checkGlyphAtlasLimits) is SKIP with
// the reason, never PASS; real-hardware coverage is tracked in #539. Further, the convenience
// layer (uploadGlyphAtlasBlocking and submitGlyphAtlasUpload with the application's own command
// buffer, fence and retirement) is exercised for two formats, and the plan_mismatch rules of the
// explicit steps are checked with a device. The test runs on EVERY usable device
// (tests/gpu_device_loop.hpp), the validation layer must be available and stay silent.
#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/compute_pipeline.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_write.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/retirement.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/upload_batch.hpp>

#include "glyph_atlas_fixture.hpp"
#include "gpu_device_loop.hpp"
#include "texel_fetch_shader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;
namespace gf = glyph_fixture;

using asset::AlphaMode;
using asset::ColorInterpretation;
using asset::GlyphRasterKind;
using asset::PixelFormat;

const char *test_name = "integration.asset_graphics.glyph_atlas_upload";
int failures = 0;
constexpr std::uint64_t wait_ns = 10'000'000'000;
constexpr std::uint32_t kPages = 2;
constexpr std::uint32_t kWidth = 10; // not a multiple of the 8x8 workgroup
constexpr std::uint32_t kHeight = 6;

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

int blocked(const char *message) { return gpu_loop::blockedBy(test_name, message); }

struct Gpu {
  graphics::Instance &instance;
  const graphics::PhysicalDeviceCandidate &candidate;
  graphics::Device &device;
  graphics::Allocator &allocator;
  graphics::Queue queue;
  std::string name;
};

void mustWait(const graphics::Fence &fence, const char *what) {
  const auto waited = fence.wait(wait_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied)
    std::_Exit(blocked(what));
}

// ---- The combinations -----------------------------------------------------------------------

struct Combination {
  const char *name;
  GlyphRasterKind kind;
  PixelFormat format;
  ColorInterpretation interpretation;
  AlphaMode alpha;
};

constexpr auto combinations = std::to_array<Combination>({
    {"coverage-r8", GlyphRasterKind::coverage, PixelFormat::r8, ColorInterpretation::linear,
     AlphaMode::none},
    {"sdf-r8", GlyphRasterKind::sdf, PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none},
    {"sdf-r32f", GlyphRasterKind::sdf, PixelFormat::r32f, ColorInterpretation::linear,
     AlphaMode::none},
    {"psdf-r8", GlyphRasterKind::psdf, PixelFormat::r8, ColorInterpretation::linear,
     AlphaMode::none},
    {"psdf-r32f", GlyphRasterKind::psdf, PixelFormat::r32f, ColorInterpretation::linear,
     AlphaMode::none},
    {"msdf-rgb8", GlyphRasterKind::msdf, PixelFormat::rgb8, ColorInterpretation::linear,
     AlphaMode::none},
    {"msdf-rgba8", GlyphRasterKind::msdf, PixelFormat::rgba8, ColorInterpretation::linear,
     AlphaMode::none},
    {"msdf-rgba32f", GlyphRasterKind::msdf, PixelFormat::rgba32f, ColorInterpretation::linear,
     AlphaMode::none},
    {"mtsdf-rgba8", GlyphRasterKind::mtsdf, PixelFormat::rgba8, ColorInterpretation::linear,
     AlphaMode::none},
    {"mtsdf-rgba32f", GlyphRasterKind::mtsdf, PixelFormat::rgba32f, ColorInterpretation::linear,
     AlphaMode::none},
    {"color-srgb-straight", GlyphRasterKind::color_bgra, PixelFormat::rgba8,
     ColorInterpretation::srgb, AlphaMode::straight},
    {"color-srgb-premultiplied", GlyphRasterKind::color_bgra, PixelFormat::rgba8,
     ColorInterpretation::srgb, AlphaMode::premultiplied},
    {"color-linear-straight", GlyphRasterKind::color_bgra, PixelFormat::rgba8,
     ColorInterpretation::linear, AlphaMode::straight},
    {"color-linear-premultiplied", GlyphRasterKind::color_bgra, PixelFormat::rgba8,
     ColorInterpretation::linear, AlphaMode::premultiplied},
});

gf::AtlasSpec specOf(const Combination &combination) {
  const std::size_t pad = asset::isFloat(combination.format) ? 8 : 3;
  return {.kind = combination.kind,
          .format = combination.format,
          .interpretation = combination.interpretation,
          .alpha = combination.alpha,
          .pages = kPages,
          .width = kWidth,
          .height = kHeight,
          .pad = pad};
}

ag::GlyphAtlasUploadDescription descriptionFor() {
  ag::GlyphAtlasUploadDescription description{ag::Rgb8Policy::expand_to_rgba8, 0.5F};
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  return description;
}

ag::GlyphAtlasUploadConvenienceDescription convenienceFor() {
  ag::GlyphAtlasUploadConvenienceDescription description{ag::Rgb8Policy::expand_to_rgba8, 0.5F};
  description.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  return description;
}

// ---- The expected values --------------------------------------------------------------------

// The sRGB encoding of a linear value: what a sampler's decode is undone with, so that an sRGB
// image is compared as the byte it was stored as (the decode of a sampler is not exact: it is
// within half a byte step after encoding, see toleranceOf).
double linearToSrgb(double value) {
  const double clamped = std::clamp(value, 0.0, 1.0);
  return clamped <= 0.0031308 ? clamped * 12.92 : 1.055 * std::pow(clamped, 1.0 / 2.4) - 0.055;
}

using Texel = std::array<double, 4>;

// What the shader must fetch for the texel (page, y, x) of the atlas of `spec`, as stored (the
// byte / 255 of 8-bit data: an sRGB image is compared after encoding the fetched value again): the
// stored components (a missing green and blue are 0 and a missing alpha is 1, as texelFetch returns
// them), an rgb8 alpha of 255 (1.0), and, when `swap` is set, the red and blue components exchanged
// (the view of color_bgra).
Texel expectedTexel(const gf::AtlasSpec &spec, const gf::TexelId &id, bool swap) {
  const auto bytes = gf::texelBytes(spec.format, id);
  const std::size_t components = asset::componentCount(spec.format);
  Texel texel{0.0, 0.0, 0.0, 1.0};
  for (std::size_t c = 0; c < components; ++c) {
    if (asset::isFloat(spec.format)) {
      float value = 0.0F;
      std::memcpy(&value, bytes.data() + c * sizeof(float), sizeof(float));
      texel[c] = static_cast<double>(value);
    } else {
      texel[c] = static_cast<double>(std::to_integer<int>(bytes[c])) / 255.0;
    }
  }
  if (swap)
    std::swap(texel[0], texel[2]);
  return texel;
}

struct Comparison {
  std::size_t compared = 0;
  std::size_t mismatches = 0;
  double max_error = 0.0;
};

// The tolerance of component `c`: float data must be exact; an 8-bit unorm value must be the exact
// byte / 255 (1e-6 absorbs the float rounding of the division); the colour components of sRGB data
// are encoded again and must round to the same byte (within 0.45 of a byte step, the measured
// error of the decode on two devices is 0.34 of a step; the alpha is linear).
double toleranceOf(const gf::AtlasSpec &spec, std::size_t component) {
  if (asset::isFloat(spec.format))
    return 0.0;
  const bool decoded = spec.interpretation == ColorInterpretation::srgb && component < 3;
  return decoded ? 0.45 / 255.0 : 1e-6;
}

// Every texel the shader fetched: four floats, layer-major, row-major.
Comparison compareAll(const std::vector<float> &fetched, const gf::AtlasSpec &spec, bool swap) {
  Comparison result;
  const bool srgb = spec.interpretation == ColorInterpretation::srgb;
  for (std::uint32_t page = 0; page < spec.pages; ++page) {
    for (std::uint32_t y = 0; y < spec.height; ++y) {
      for (std::uint32_t x = 0; x < spec.width; ++x) {
        const std::size_t index =
            ((static_cast<std::size_t>(page) * spec.height + y) * spec.width + x) * 4;
        const auto expected = expectedTexel(spec, {page, y, x, 0}, swap);
        for (std::size_t c = 0; c < 4; ++c) {
          const double raw = static_cast<double>(fetched[index + c]);
          const double observed = srgb && c < 3 ? linearToSrgb(raw) : raw;
          const double difference = std::fabs(observed - expected[c]);
          ++result.compared;
          if (std::isnan(difference) || difference > toleranceOf(spec, c)) {
            ++result.mismatches;
            result.max_error =
                std::isnan(difference) ? 1000.0 : std::max(result.max_error, difference);
          } else {
            result.max_error = std::max(result.max_error, difference);
          }
        }
      }
    }
  }
  return result;
}

// ---- Upload and fetch -----------------------------------------------------------------------

// What the shader needs, made once per device.
struct FetchKit {
  const graphics::DescriptorSetLayout &set_layout;
  const graphics::PipelineLayout &layout;
  const graphics::ComputePipeline &pipeline;
};

struct AtlasRef {
  const graphics::Image &image;
  const graphics::ImageView &view;
  const graphics::Sampler &sampler;
};

// Records, submits and waits for the explicit upload steps; the image is in
// ShaderReadOnlyOptimal for the compute stage and the GPU work is complete on return.
bool uploadExplicit(Gpu &gpu, const ag::GlyphAtlasUploadPlan &plan, const graphics::Image &image,
                    const std::string &label) {
  auto items = ag::glyphAtlasUploadItems(plan, image);
  if (!check(bool(items), label + ": glyphAtlasUploadItems"))
    return false;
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
  graphics::ImageBarrierDescription to_copy;
  to_copy.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
  to_copy.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
  to_copy.dst_access = vk::AccessFlagBits2::eTransferWrite;
  to_copy.old_layout = vk::ImageLayout::eUndefined;
  to_copy.new_layout = plan.upload.copy_layout;
  to_copy.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, plan.upload.image.mip_levels, 0,
                                plan.upload.image.array_layers};
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit) &&
                 graphics::recordImageBarrier(gpu.device, *command, image, to_copy) &&
                 graphics::recordUploadBatch(gpu.device, *command, *staging) &&
                 ag::recordGlyphAtlasUploadTransition(gpu.device, *command, plan, image) &&
                 command->end(),
             label + ": recording the upload"))
    return false;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": Fence"))
    return false;
  static constexpr int domain = 0;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(gpu.device, gpu.queue, *fence, {&domain, 1},
                                        {.command_buffers = commands});
  if (!receipt)
    std::_Exit(blocked("upload submission failed"));
  mustWait(*fence, "the upload Fence did not prove the GPU work complete");
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  graphics::RetirementQueue retirement;
  return check(retirement.retire(*staging, uses) && retirement.collect() &&
                   retirement.requireEmpty(),
               label + ": staging retired");
}

// Fetches every texel of every layer of `atlas` (kPages layers of kWidth x kHeight, one level)
// with the compute shader: four floats per texel, layer-major.
bool fetchAll(Gpu &gpu, const FetchKit &kit, const AtlasRef &atlas, std::vector<float> &out,
              const std::string &label) {
  const std::size_t texels = static_cast<std::size_t>(kPages) * kWidth * kHeight;
  const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(texels) * 4 * sizeof(float);

  graphics::BufferDescription buffer_description;
  buffer_description.size = bytes;
  buffer_description.usage = vk::BufferUsageFlagBits::eStorageBuffer |
                             vk::BufferUsageFlagBits::eTransferSrc |
                             vk::BufferUsageFlagBits::eTransferDst;
  auto buffer = graphics::createBuffer(gpu.allocator, buffer_description);
  if (!check(bool(buffer), label + ": storage Buffer"))
    return false;
  auto pool = graphics::createDescriptorPool(
      gpu.device,
      {1,
       {},
       {{vk::DescriptorType::eCombinedImageSampler, 1}, {vk::DescriptorType::eStorageBuffer, 1}}});
  if (!check(bool(pool), label + ": DescriptorPool"))
    return false;
  auto set = pool->allocate(kit.set_layout);
  if (!check(bool(set), label + ": DescriptorSet"))
    return false;
  const std::array<graphics::DescriptorWriteDescription, 2> writes{
      graphics::combinedImageSamplerWrite(0, atlas.image, atlas.view, atlas.sampler,
                                          vk::ImageLayout::eShaderReadOnlyOptimal),
      graphics::storageBufferWrite(1, *buffer)};
  if (!check(bool(graphics::updateDescriptorSet(gpu.device, kit.set_layout, *set, writes)),
             label + ": updateDescriptorSet"))
    return false;

  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto command_pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(command_pool), label + ": CommandPool"))
    return false;
  auto command = command_pool->allocatePrimary();
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
             label + ": begin"))
    return false;
  // A pattern no texel can have (a quiet NaN) first, so a texel the shader did not write is seen.
  vkCmdFillBuffer(static_cast<VkCommandBuffer>(command->nativeHandle()), buffer->nativeBuffer(), 0,
                  VK_WHOLE_SIZE, 0x7FC00000U);
  VkMemoryBarrier2 to_compute{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_compute.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_compute.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  to_compute.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  to_compute.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  const std::array<const graphics::DescriptorSet *, 1> bound{&*set};
  bool recorded =
      graphics::recordBarriers(gpu.device, *command, {.memory = std::span{&to_compute, 1}}) &&
      graphics::recordBindPipeline(gpu.device, *command, kit.pipeline) &&
      graphics::recordBindDescriptorSets(gpu.device, *command, vk::PipelineBindPoint::eCompute,
                                         kit.layout, 0, bound, {});
  for (std::uint32_t layer = 0; recorded && layer < kPages; ++layer) {
    const std::array<std::uint32_t, 5> push{
        0, layer, kWidth, kHeight,
        static_cast<std::uint32_t>(static_cast<std::size_t>(layer) * kWidth * kHeight)};
    recorded =
        graphics::recordPushConstants(gpu.device, *command, kit.layout,
                                      vk::ShaderStageFlagBits::eCompute, 0,
                                      std::as_bytes(std::span{push})) &&
        graphics::recordDispatch(gpu.device, *command, (kWidth + 7) / 8, (kHeight + 7) / 8, 1);
  }
  if (!check(recorded, label + ": recording the fetch"))
    return false;

  const std::array<graphics::BufferReadbackItem, 1> reads{
      graphics::BufferReadbackItem{&*buffer, 0, bytes}};
  auto readback = graphics::prepareReadbackBatch(
      gpu.allocator, graphics::ReadbackBatchDescription{.buffers = reads});
  if (!check(bool(readback), label + ": prepareReadbackBatch"))
    return false;
  VkMemoryBarrier2 to_transfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_transfer.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  to_transfer.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  to_transfer.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_transfer.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
  VkMemoryBarrier2 to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_host.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
  to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
  if (!check(
          graphics::recordBarriers(gpu.device, *command, {.memory = std::span{&to_transfer, 1}}) &&
              graphics::recordReadbackBatch(gpu.device, *command, *readback) &&
              graphics::recordBarriers(gpu.device, *command, {.memory = std::span{&to_host, 1}}) &&
              command->end(),
          label + ": readback recording"))
    return false;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": Fence"))
    return false;
  static constexpr int domain = 0;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(gpu.device, gpu.queue, *fence, {&domain, 1},
                                        {.command_buffers = commands});
  if (!receipt)
    std::_Exit(blocked("fetch submission failed"));
  mustWait(*fence, "the fetch Fence did not prove the GPU work complete");
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  auto copied = graphics::tryCopyCompletedReadbackBatch(gpu.device, *readback, uses);
  if (!check(bool(copied), label + ": the completed readback is copied"))
    return false;
  const auto back = copied->dataFor(0);
  if (!check(back.size() >= bytes, label + ": the readback holds every texel"))
    return false;
  out.resize(texels * 4);
  std::memcpy(out.data(), back.data(), static_cast<std::size_t>(bytes));
  graphics::RetirementQueue retirement;
  const bool retired = static_cast<bool>(retirement.retire(*readback, uses));
  const auto collected = retirement.collect();
  return check(retired && collected && retirement.requireEmpty(),
               label + ": the readback is retired");
}

// Fetches `atlas` and compares it with the pattern of `spec`.
bool verify(Gpu &gpu, const FetchKit &kit, const AtlasRef &atlas, const gf::AtlasSpec &spec,
            const std::string &label) {
  std::vector<float> fetched;
  if (!fetchAll(gpu, kit, atlas, fetched, label))
    return false;
  const bool swap = spec.kind == GlyphRasterKind::color_bgra;
  const auto result = compareAll(fetched, spec, swap);
  std::printf("%s: device=%s %s: compared %zu values, max error %.3g\n", test_name,
              gpu.name.c_str(), label.c_str(), result.compared, result.max_error);
  bool ok = check(result.mismatches == 0, label + ": every texel equals the pattern (" +
                                              std::to_string(result.mismatches) + " of " +
                                              std::to_string(result.compared) + " values differ)");
  if (swap) {
    // Negative control: without the view's swizzle the stored order B, G, R, A would be seen, and
    // that must not match: the comparison can fail, and the swap is the view's doing.
    const auto unswapped = compareAll(fetched, spec, false);
    ok = check(unswapped.mismatches > 0, label + ": the view really swaps red and blue") && ok;
  }
  return ok;
}

// ---- One combination ------------------------------------------------------------------------

enum class Outcome : std::uint8_t { exercised, skipped, failed };

// Whether the device can run `plan`; false (with the reason printed) means SKIP, and `failed` is
// set for an answer that is not a capability.
bool deviceAccepts(Gpu &gpu, const ag::GlyphAtlasUploadPlan &plan, const Combination &combination,
                   bool &failed) {
  const auto properties = graphics::queryFormatProperties(gpu.instance, gpu.candidate, plan.format);
  if (!check(bool(properties), std::string(combination.name) + ": queryFormatProperties")) {
    failed = true;
    return false;
  }
  const auto support = ag::checkGlyphAtlasSupport(plan, *properties);
  if (!support) {
    const bool capability =
        support.error().code() ==
            make_error_code(ag::GlyphAtlasUploadError::device_format_unsupported) ||
        support.error().code() ==
            make_error_code(ag::GlyphAtlasUploadError::linear_filter_unsupported);
    if (!check(capability, std::string(combination.name) +
                               ": checkGlyphAtlasSupport: " + support.error().code().message()))
      failed = true;
    std::printf("%s: device=%s SKIP format=%s reason=%s (%s)\n", test_name, gpu.name.c_str(),
                combination.name, support.error().code().message().c_str(),
                vk::to_string(plan.format).c_str());
    return false;
  }
  const auto limits =
      ag::checkGlyphAtlasLimits(plan, gpu.candidate.capabilities().properties.limits);
  if (!limits) {
    std::printf("%s: device=%s SKIP format=%s reason=%s\n", test_name, gpu.name.c_str(),
                combination.name, limits.error().code().message().c_str());
    return false;
  }
  return true;
}

Outcome exerciseCombination(Gpu &gpu, const FetchKit &kit, const Combination &combination) {
  const std::string label = combination.name;
  const auto spec = specOf(combination);
  const auto atlas = gf::makeAtlas(spec);
  auto plan = ag::planGlyphAtlasUpload(atlas, descriptionFor());
  if (!check(bool(plan), label + ": plan"))
    return Outcome::failed;
  bool failed = false;
  if (!deviceAccepts(gpu, *plan, combination, failed))
    return failed ? Outcome::failed : Outcome::skipped;

  auto image = ag::createGlyphAtlasImage(gpu.allocator, *plan);
  if (!check(bool(image), label + ": createGlyphAtlasImage"))
    return Outcome::failed;
  const auto *configuration = image->configuration();
  if (!check(configuration != nullptr && configuration->format == plan->format &&
                 configuration->array_layers == kPages && configuration->mip_levels == 1 &&
                 configuration->extent.width == kWidth && configuration->extent.height == kHeight &&
                 configuration->dimensions == vk::ImageType::e2D,
             label + ": the image is the one the plan describes"))
    return Outcome::failed;
  auto view = graphics::createImageView(gpu.device, *image, ag::glyphAtlasViewDescription(*plan));
  if (!check(bool(view), label + ": e2DArray ImageView"))
    return Outcome::failed;
  auto sampler = graphics::createSampler(gpu.device, ag::glyphAtlasSamplerDescription(*plan));
  if (!check(bool(sampler), label + ": Sampler"))
    return Outcome::failed;
  const auto *view_configuration = view->configuration();
  if (!check(view_configuration != nullptr &&
                 view_configuration->effective.view_type == vk::ImageViewType::e2DArray &&
                 view_configuration->effective.format == plan->format &&
                 view_configuration->effective.subresource_range.layerCount == kPages,
             label + ": the view covers every layer in the plan's format"))
    return Outcome::failed;
  if (!uploadExplicit(gpu, *plan, *image, label))
    return Outcome::failed;
  if (!verify(gpu, kit, {*image, *view, *sampler}, spec, label))
    return Outcome::failed;
  return Outcome::exercised;
}

// ---- The convenience layer ------------------------------------------------------------------

bool exerciseConvenience(Gpu &gpu, const FetchKit &kit, const Combination &combination,
                         bool blocking) {
  const std::string label =
      std::string(combination.name) + (blocking ? " (blocking)" : " (submit)");
  const auto spec = specOf(combination);
  const auto atlas = gf::makeAtlas(spec);
  const auto description = convenienceFor();
  if (blocking) {
    auto result = ag::uploadGlyphAtlasBlocking(gpu.device, gpu.allocator, gpu.queue, atlas, wait_ns,
                                               description);
    if (!check(bool(result), label + ": uploadGlyphAtlasBlocking"))
      return false;
    check(result->plan.upload.final_layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
              result->atlas.params.page_count == kPages && result->atlas.uv_inset_texels == 0.5F &&
              result->atlas.params.page_w == static_cast<float>(kWidth),
          label + ": the result carries the plan's state");
    return verify(gpu, kit, {result->atlas.image, result->atlas.view, result->atlas.sampler}, spec,
                  label);
  }
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": CommandPool"))
    return false;
  auto command = pool->allocatePrimary();
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(command && fence && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
             label + ": command buffer and fence"))
    return false;
  static constexpr int domain = 0;
  auto submission = ag::submitGlyphAtlasUpload(gpu.device, gpu.allocator, gpu.queue, *command,
                                               *fence, {&domain, 1}, atlas, description);
  if (!check(bool(submission), label + ": submitGlyphAtlasUpload"))
    return false;
  mustWait(*fence, "the convenience Fence did not prove the GPU work complete");
  graphics::RetirementQueue retirement;
  const std::array<graphics::SubmissionReceipt, 1> uses{submission->receipt};
  bool ok = check(retirement.retire(submission->staging, uses) && retirement.collect() &&
                      retirement.requireEmpty(),
                  label + ": staging retired");
  ok =
      verify(gpu, kit, {submission->atlas.image, submission->atlas.view, submission->atlas.sampler},
             spec, label) &&
      ok;
  return ok;
}

// ---- plan_mismatch --------------------------------------------------------------------------

void planMismatch(Gpu &gpu) {
  const auto atlas = gf::makeAtlas({.pages = kPages, .width = kWidth, .height = kHeight});
  auto plan = terreate::unwrap(ag::planGlyphAtlasUpload(atlas, descriptionFor()));
  auto image = ag::createGlyphAtlasImage(gpu.allocator, plan);
  if (!check(bool(image), "plan_mismatch: the consistent plan creates an image"))
    return;
  check(bool(ag::glyphAtlasUploadItems(plan, *image)),
        "plan_mismatch: the consistent plan gives items");

  const auto mismatch = [&](const char *what, const ag::GlyphAtlasUploadPlan &bad) {
    check(hasError(ag::createGlyphAtlasImage(gpu.allocator, bad),
                   ag::GlyphAtlasUploadError::plan_mismatch),
          std::string("createGlyphAtlasImage: ") + what);
    check(
        hasError(ag::glyphAtlasUploadItems(bad, *image), ag::GlyphAtlasUploadError::plan_mismatch),
        std::string("glyphAtlasUploadItems: ") + what);
  };
  auto bad = plan;
  bad.format = vk::Format::eR32Sfloat;
  mismatch("a format that is not the pixels' format", bad);
  bad = plan;
  bad.view_swizzle.r = vk::ComponentSwizzle::eB;
  mismatch("a swizzle that is not the kind's", bad);
  bad = plan;
  bad.params.page_count = kPages + 1;
  mismatch("a page count that is not the layer count", bad);
  bad = plan;
  bad.params.premultiplied = true;
  mismatch("premultiplied that is not the alpha mode", bad);
  bad = plan;
  bad.upload.image.array_layers = 1;
  mismatch("an image with another layer count", bad);
  bad = plan;
  bad.params.page_w = static_cast<float>(kWidth + 1);
  mismatch("a page width that is not the extent", bad);
  bad = plan;
  bad.uv_inset_texels = -1.0F;
  mismatch("an inset below 0", bad);
  bad = plan;
  bad.upload.mip_generation = ag::MipGeneration::cpu_box;
  mismatch("mip generation", bad);
  bad = plan;
  bad.pixels.data.clear();
  check(hasError(ag::glyphAtlasUploadItems(bad, *image), ag::GlyphAtlasUploadError::plan_mismatch),
        "glyphAtlasUploadItems: pixels that are not a valid image");

  // An image made from another plan (one page) is not the destination of this plan.
  const auto one_page = terreate::unwrap(ag::planGlyphAtlasUpload(
      gf::makeAtlas({.pages = 1, .width = kWidth, .height = kHeight}), descriptionFor()));
  auto other = ag::createGlyphAtlasImage(gpu.allocator, one_page);
  if (check(bool(other), "plan_mismatch: the one page image is created")) {
    const auto items = ag::glyphAtlasUploadItems(plan, *other);
    check(!items, "glyphAtlasUploadItems: an image with another layer count is refused");
  }
}

// ---- The device -----------------------------------------------------------------------------

gpu_loop::DeviceOutcome runDevice(gpu_loop::DeviceRun &run) {
  using gpu_loop::DeviceOutcome;
  Gpu gpu{run.instance, run.candidate, run.device, run.allocator, run.queue, run.device_name};
  const graphics::DescriptorSetLayoutDescription set_description{
      {{0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eCompute},
       {1, vk::DescriptorType::eStorageBuffer, 1, vk::ShaderStageFlagBits::eCompute}}};
  auto set_layout = graphics::createDescriptorSetLayout(gpu.device, set_description);
  if (!set_layout)
    std::_Exit(blocked("DescriptorSetLayout"));
  const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*set_layout};
  auto layout = graphics::createPipelineLayout(
      gpu.device, set_layouts,
      {{vk::PushConstantRange{vk::ShaderStageFlagBits::eCompute, 0,
                              texel_fetch_shader::push_constant_bytes}}});
  const auto binary = graphics::SpirvBinary::fromWords(texel_fetch_shader::words);
  if (!layout || !binary)
    std::_Exit(blocked("PipelineLayout and the SPIR-V of the fetch shader"));
  auto shader = graphics::createShaderModule(gpu.device, *binary);
  if (!shader)
    std::_Exit(blocked("ShaderModule"));
  auto pipeline = graphics::createComputePipeline(gpu.device, *shader, *layout,
                                                  graphics::ComputePipelineDescription{"main"});
  if (!pipeline)
    std::_Exit(blocked("ComputePipeline"));
  const FetchKit kit{*set_layout, *layout, *pipeline};

  const int failures_before = failures;
  std::size_t exercised = 0;
  std::size_t skipped = 0;
  std::vector<const Combination *> usable;
  for (const auto &combination : combinations) {
    const auto outcome = exerciseCombination(gpu, kit, combination);
    if (outcome == Outcome::exercised) {
      ++exercised;
      usable.push_back(&combination);
    } else if (outcome == Outcome::skipped) {
      ++skipped;
    } else {
      return DeviceOutcome::failed;
    }
  }
  std::printf("%s: device=%s exercised=%zu skipped=%zu\n", test_name, gpu.name.c_str(), exercised,
              skipped);
  if (exercised > 0) {
    planMismatch(gpu);
    // The convenience layer, with the first usable 8-bit combination and the first usable colour
    // one (the swizzle and the sRGB view are made by the convenience too).
    bool blocking_done = false;
    bool submit_done = false;
    for (const auto *combination : usable) {
      const bool color = combination->kind == GlyphRasterKind::color_bgra;
      if (!blocking_done && !color) {
        blocking_done = true;
        exerciseConvenience(gpu, kit, *combination, true);
      } else if (!submit_done && color) {
        submit_done = true;
        exerciseConvenience(gpu, kit, *combination, false);
      }
    }
  }
  if (failures != failures_before)
    return DeviceOutcome::failed;
  if (exercised == 0) {
    std::printf("%s: device=%s SKIP reason=the device supports none of the glyph atlas formats\n",
                test_name, gpu.name.c_str());
    return DeviceOutcome::skipped;
  }
  return DeviceOutcome::passed;
}

} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "glyph_atlas_upload", "terreate-asset-graphics-glyph-atlas-upload"}, runDevice);
  return failures == 0 ? status : EXIT_FAILURE;
}
