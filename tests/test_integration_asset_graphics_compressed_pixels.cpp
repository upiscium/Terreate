// #325: pixel-level verification of the compressed texture path on the GPU. The test
// integration.asset_graphics.compressed proves the UPLOAD is byte exact (the blocks come back as
// they went in); it cannot tell whether the transcoded blocks DECODE to the right pixels. This test
// does: for every tiny real fixture of tests/basisu_fixtures.hpp (ETC1S and UASTC; with alpha; mip
// chains; an array, a cube map and a cube map array; a 10x6 image that is not a multiple of the
// block size) it
//   1. transcodes the fixture to every block format the device can sample (BC1 RGB, BC3, BC4, BC5,
//      BC7 and, where the device supports them, ETC2 RGB/RGBA and ASTC 4x4) and to rgba8, the
//      reference (the decoded source, `CompressedFormat::rgba8`);
//   2. uploads both through the explicit compressed upload steps (planCompressedImageUpload,
//      createImage, compressedImageUploadItems, the upload batch, the shader_read_only transition);
//   3. creates an e2DArray ImageView and a nearest Sampler for each (one layer per face; the sRGB
//      data is fetched through the sRGB format, which the hardware decodes, for both images, so the
//      comparison is in the same, linear, space) and runs a COMPUTE shader
//      (tests/texel_fetch_shader.hpp) that texelFetches every texel of every (level, layer) and
//      writes it as four floats to a storage buffer, which is read back;
//   4. compares the block format with the reference, per channel, for the channels the format
//      stores: BC1 and ETC2 RGB: r g b; BC3, BC7, ETC2 RGBA, ASTC: r g b a; BC4: r; BC5: r and g
//      against the reference's r and a (BC5 holds the red and ALPHA of the source, see
//      docs/architecture/asset_basisu.md).
// The largest error (0..255 scale: the difference of the fetched floats times 255; for sRGB data
// the floats are linear) of every (fixture, format) must stay within the bounds of boundFor, and so
// must its mean.
//
// Tolerances, chosen AFTER measuring on two devices (an NVIDIA GPU and Mesa llvmpipe), per target
// format and per source codec. The reference is the transcoder's own rgba8 decode of the same
// blocks, so the error is the loss of the transcode to the block format (and of the hardware's
// decode), not of the source codec. The bounds leave headroom over the measured maxima (see
// boundFor) but are far below what a swapped channel, level, layer or face gives, which the
// NEGATIVE CONTROLS prove on every device that exercises a format: each control must break a
// bound of its format, or the test fails (a test that cannot fail proves nothing).
//
// A format the device cannot sample (checkCompressedFormatSupport) is SKIP with the reason, never
// PASS; ETC2 and ASTC are SKIP on every device that does not support them. The test runs on EVERY
// usable device (tests/gpu_device_loop.hpp); the summary lines name the device. To run on one
// device only: VK_LOADER_DRIVERS_SELECT='lvp*' (llvmpipe), or the vendor's driver name. The
// validation layer must be available and stay silent.
#include <terreate/adapter/asset_basisu/transcoder.hpp>
#include <terreate/asset/ktx2.hpp>
#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>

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

#include "basisu_fixtures.hpp"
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
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;
namespace bu = terreate::adapter::asset_basisu;
namespace fx = basisu_fixtures;

using asset::ColorInterpretation;
using asset::CompressedFormat;

const char *test_name = "integration.asset_graphics.compressed_pixels";
int failures = 0;
constexpr std::uint64_t wait_ns = 10'000'000'000;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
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

// ---- The tolerances -------------------------------------------------------------------------

enum class Codec : std::uint8_t { uastc, etc1s };

// What is accepted for one (target format, source codec): the largest per-channel error of any
// texel and the mean error over every compared value of one fixture (0..255 scale). A defect makes
// the test fail when it breaks EITHER bound; the mean catches a defect whose worst texel happens to
// be small, the maximum one that is local.
struct Bound {
  double max_error;
  double mean_error;
};

// The bounds, measured on an NVIDIA GeForce RTX 4080 and on Mesa llvmpipe (their maxima differ by
// less than 1) over the fixtures of tests/basisu_fixtures.hpp, with headroom over the larger
// measurement (a third or more, except the maximum of BC1/BC3 from UASTC, 9%, where the mean bound
// carries the check; the measured values are in docs/architecture/asset_basisu.md):
//                        measured max / mean (UASTC)     measured max / mean (ETC1S)
//   bc7_rgba                  6.0 / 0.63                      69.7 / 7.8   (see below)
//   bc5_rg                    7.0 / 1.75                       3.3 / 1.1
//   bc4_r                     9.5 / 2.87                       4.0 / 1.4
//   bc3_rgba, bc1_rgb       128.5 / 19.3 (bc1)               8.0 / 1.4
// BC1 and BC3 (whose color is BC1) are the most lossy from UASTC: four colors per 4x4 block cannot
// follow the two-dimensional gradients of the fixtures, which is the format's, not the path's.
// BC7 from ETC1S is far less exact than BC1 from ETC1S (the ETC1S to BC7 conversion of the
// upstream transcoder is an approximation; BC1 is nearly exact), and the bound says so: a swapped
// layer or face does NOT have to be found by the ETC1S rows, the negative controls (which use the
// UASTC fixtures and their tighter bounds) prove that order and channels are right.
// ETC2 and ASTC are not measured (no device here supports them): where a device does support them
// they are held to the loosest bound of their codec, which is PROVISIONAL.
Bound boundFor(CompressedFormat format, Codec codec) {
  const bool uastc = codec == Codec::uastc;
  switch (format) {
  case CompressedFormat::bc7_rgba:
    return uastc ? Bound{8.0, 1.0} : Bound{90.0, 10.0};
  case CompressedFormat::bc5_rg:
    return uastc ? Bound{10.0, 2.5} : Bound{6.0, 2.0};
  case CompressedFormat::bc4_r:
    return uastc ? Bound{12.0, 3.7} : Bound{6.0, 2.0};
  case CompressedFormat::bc1_rgb:
  case CompressedFormat::bc3_rgba:
    return uastc ? Bound{140.0, 24.0} : Bound{12.0, 2.0};
  case CompressedFormat::rgba8:
  case CompressedFormat::etc2_rgb:
  case CompressedFormat::etc2_rgba:
  case CompressedFormat::astc_4x4_rgba:
    break;
  }
  return uastc ? Bound{140.0, 24.0} : Bound{90.0, 10.0}; // unmeasured: provisional
}

// ---- What is compared -----------------------------------------------------------------------

// Pairs of (channel of the block format, channel of the reference rgba8): 0 r, 1 g, 2 b, 3 a.
struct ChannelPair {
  int block;
  int reference;
};
std::vector<ChannelPair> channelsOf(CompressedFormat format) {
  switch (format) {
  case CompressedFormat::bc1_rgb:
  case CompressedFormat::etc2_rgb:
    return {{0, 0}, {1, 1}, {2, 2}};
  case CompressedFormat::bc4_r:
    return {{0, 0}};
  case CompressedFormat::bc5_rg:
    return {{0, 0}, {1, 3}}; // red and ALPHA of the source
  default:
    return {{0, 0}, {1, 1}, {2, 2}, {3, 3}};
  }
}

const char *shortName(CompressedFormat format) {
  switch (format) {
  case CompressedFormat::rgba8:
    return "rgba8";
  case CompressedFormat::bc1_rgb:
    return "bc1_rgb";
  case CompressedFormat::bc3_rgba:
    return "bc3_rgba";
  case CompressedFormat::bc4_r:
    return "bc4_r";
  case CompressedFormat::bc5_rg:
    return "bc5_rg";
  case CompressedFormat::bc7_rgba:
    return "bc7_rgba";
  case CompressedFormat::etc2_rgb:
    return "etc2_rgb";
  case CompressedFormat::etc2_rgba:
    return "etc2_rgba";
  case CompressedFormat::astc_4x4_rgba:
    return "astc_4x4_rgba";
  }
  return "?";
}

// Every texel of an image as the shader fetched it: four floats per texel, in the order array
// layer, level, row, column.
struct Fetched {
  std::uint32_t levels = 0;
  std::uint32_t layers = 0; // array layers: layers * faces of the data
  std::vector<asset::ImageExtent> extents;
  std::vector<std::size_t> first; // first texel of (array layer, level)
  std::vector<float> values;

  [[nodiscard]] const float *texel(std::uint32_t layer, std::uint32_t level, std::uint32_t x,
                                   std::uint32_t y) const {
    const auto width = static_cast<std::size_t>(extents[level].width);
    return values.data() +
           (first[static_cast<std::size_t>(layer) * levels + level] + y * width + x) * 4;
  }
};

struct Stats {
  double max_error = 0.0; // 0..255 scale; NaN (a texel nothing wrote) counts as 1000
  double sum = 0.0;
  std::size_t count = 0;
  [[nodiscard]] double mean() const { return count == 0 ? 0.0 : sum / static_cast<double>(count); }
  void add(double error) {
    max_error = std::max(max_error, error);
    sum += error;
    ++count;
  }
};

// Compares one (layer, level) of `block` with one (layer, level) of `reference` over the extent
// the two share, for the channel pairs.
void compareLevel(const Fetched &block, std::uint32_t block_layer, std::uint32_t block_level,
                  const Fetched &reference, std::uint32_t reference_layer,
                  std::uint32_t reference_level, const std::vector<ChannelPair> &pairs,
                  Stats &stats) {
  const auto width =
      std::min(block.extents[block_level].width, reference.extents[reference_level].width);
  const auto height =
      std::min(block.extents[block_level].height, reference.extents[reference_level].height);
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      const float *a = block.texel(block_layer, block_level, x, y);
      const float *b = reference.texel(reference_layer, reference_level, x, y);
      for (const auto &pair : pairs) {
        const double difference =
            std::fabs(static_cast<double>(a[pair.block]) - static_cast<double>(b[pair.reference]));
        stats.add(std::isnan(difference) ? 1000.0 : difference * 255.0);
      }
    }
  }
}

// ---- Upload and fetch -----------------------------------------------------------------------

struct Uploaded {
  ag::CompressedImageUploadPlan plan;
  graphics::Image image;
};

// The explicit steps, as the Integration documents them; the image is in ShaderReadOnlyOptimal
// for the compute stage and the GPU work is complete on return. Null (and a failed check) when a
// step fails.
std::unique_ptr<Uploaded> upload(Gpu &gpu, const asset::CompressedImageData &data,
                                 const std::string &label) {
  ag::CompressedImageUploadDescription description;
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  auto plan = ag::planCompressedImageUpload(data, description);
  if (!check(bool(plan), label + ": plan"))
    return nullptr;
  auto image = ag::createImage(gpu.allocator, *plan);
  if (!check(bool(image), label + ": createImage"))
    return nullptr;
  auto items = ag::compressedImageUploadItems(*plan, data, *image);
  if (!check(bool(items), label + ": compressedImageUploadItems"))
    return nullptr;
  auto staging = graphics::prepareUploadBatch(gpu.allocator,
                                              graphics::UploadBatchDescription{.images = *items});
  if (!check(bool(staging), label + ": prepareUploadBatch"))
    return nullptr;
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!check(bool(pool), label + ": CommandPool"))
    return nullptr;
  auto command = pool->allocatePrimary();
  graphics::ImageBarrierDescription to_copy;
  to_copy.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
  to_copy.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
  to_copy.dst_access = vk::AccessFlagBits2::eTransferWrite;
  to_copy.old_layout = vk::ImageLayout::eUndefined;
  to_copy.new_layout = plan->copy_layout;
  to_copy.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, plan->image.mip_levels, 0, plan->image.array_layers};
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit) &&
                 graphics::recordImageBarrier(gpu.device, *command, *image, to_copy) &&
                 graphics::recordUploadBatch(gpu.device, *command, *staging) &&
                 ag::recordCompressedImageUploadTransition(gpu.device, *command, *plan, *image) &&
                 command->end(),
             label + ": recording the upload"))
    return nullptr;
  auto fence = graphics::createFence(gpu.device, {});
  if (!check(bool(fence), label + ": Fence"))
    return nullptr;
  static constexpr int domain = 0;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(gpu.device, gpu.queue, *fence, {&domain, 1},
                                        {.command_buffers = commands});
  if (!receipt)
    std::_Exit(blocked("upload submission failed"));
  mustWait(*fence, "the upload Fence did not prove the GPU work complete");
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  graphics::RetirementQueue retirement;
  check(retirement.retire(*staging, uses) && retirement.collect() && retirement.requireEmpty(),
        label + ": staging retired");
  return std::make_unique<Uploaded>(Uploaded{std::move(*plan), std::move(*image)});
}

// What the shader needs, made once per device.
struct FetchKit {
  const graphics::DescriptorSetLayout &set_layout;
  const graphics::PipelineLayout &layout;
  const graphics::ComputePipeline &pipeline;
  const graphics::Sampler &sampler;
};

// Fetches every texel of every (array layer, level) of `uploaded` with the compute shader.
bool fetchAll(Gpu &gpu, const FetchKit &kit, const Uploaded &uploaded,
              const asset::CompressedImageData &data, Fetched &out, const std::string &label) {
  const auto &plan = uploaded.plan;
  out = Fetched{};
  out.levels = plan.image.mip_levels;
  out.layers = plan.image.array_layers;
  std::size_t texels = 0;
  for (std::uint32_t level = 0; level < out.levels; ++level)
    out.extents.push_back(data.levelExtent(level));
  for (std::uint32_t layer = 0; layer < out.layers; ++layer) {
    for (std::uint32_t level = 0; level < out.levels; ++level) {
      out.first.push_back(texels);
      texels += static_cast<std::size_t>(out.extents[level].width) * out.extents[level].height;
    }
  }
  const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(texels) * 4 * sizeof(float);

  graphics::ImageViewDescription view_description;
  view_description.view_type = vk::ImageViewType::e2DArray;
  view_description.format = plan.format;
  view_description.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, out.levels, 0, out.layers};
  auto view = graphics::createImageView(gpu.device, uploaded.image, view_description);
  if (!check(bool(view), label + ": e2DArray ImageView"))
    return false;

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
      graphics::combinedImageSamplerWrite(0, uploaded.image, *view, kit.sampler,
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
  for (std::uint32_t layer = 0; recorded && layer < out.layers; ++layer) {
    for (std::uint32_t level = 0; recorded && level < out.levels; ++level) {
      const auto extent = out.extents[level];
      const std::array<std::uint32_t, 5> push{
          level, layer, extent.width, extent.height,
          static_cast<std::uint32_t>(
              out.first[static_cast<std::size_t>(layer) * out.levels + level])};
      recorded = graphics::recordPushConstants(gpu.device, *command, kit.layout,
                                               vk::ShaderStageFlagBits::eCompute, 0,
                                               std::as_bytes(std::span{push})) &&
                 graphics::recordDispatch(gpu.device, *command, (extent.width + 7) / 8,
                                          (extent.height + 7) / 8, 1);
    }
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
  out.values.resize(texels * 4);
  std::memcpy(out.values.data(), back.data(), static_cast<std::size_t>(bytes));
  graphics::RetirementQueue retirement;
  const bool retired = static_cast<bool>(retirement.retire(*readback, uses));
  const auto collected = retirement.collect();
  check(retired && collected && retirement.requireEmpty(), label + ": the readback is retired");
  return true;
}

// ---- The fixtures and the comparison --------------------------------------------------------

struct Fixture {
  const char *name;
  std::span<const std::uint8_t> bytes;
  bool alpha;
  Codec codec;
};

const std::array<Fixture, 12> fixtures = {{
    {"etc1s_rgb_16x16", fx::etc1s_rgb_16x16, false, Codec::etc1s},
    {"etc1s_rgba_16x16", fx::etc1s_rgba_16x16, true, Codec::etc1s},
    {"etc1s_array2_16x16", fx::etc1s_array2_16x16, true, Codec::etc1s},
    {"uastc_rgb_16x16", fx::uastc_rgb_16x16, false, Codec::uastc},
    {"uastc_rgb_10x6", fx::uastc_rgb_10x6, false, Codec::uastc},
    {"uastc_rgba_8x8", fx::uastc_rgba_8x8, true, Codec::uastc},
    {"uastc_rgba_8x8_raw", fx::uastc_rgba_8x8_raw, true, Codec::uastc},
    {"uastc_array2_8x8", fx::uastc_array2_8x8, true, Codec::uastc},
    {"uastc_cube_8x8", fx::uastc_cube_8x8, false, Codec::uastc},
    {"etc1s_cube_8x8", fx::etc1s_cube_8x8, false, Codec::etc1s},
    {"uastc_cubearray2_8x8", fx::uastc_cubearray2_8x8, false, Codec::uastc},
    {"uastc_rgb_10x6_raw", fx::uastc_rgb_10x6_raw, false, Codec::uastc},
}};

constexpr std::array targets{
    CompressedFormat::bc1_rgb,   CompressedFormat::bc3_rgba,      CompressedFormat::bc4_r,
    CompressedFormat::bc5_rg,    CompressedFormat::bc7_rgba,      CompressedFormat::etc2_rgb,
    CompressedFormat::etc2_rgba, CompressedFormat::astc_4x4_rgba,
};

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

// The request for `target` from a source: the one- and two-channel targets need an explicit linear
// interpretation, alpha is dropped on purpose for the RGB-only targets.
asset::TranscodeRequest requestFor(CompressedFormat target, bool alpha) {
  asset::TranscodeRequest request;
  request.target = target;
  request.discard_alpha = alpha && !asset::hasAlpha(target);
  if (asset::componentCount(target) < 3)
    request.interpretation = ColorInterpretation::linear;
  return request;
}

// One format on one device: the worst error per (format, interpretation, source codec).
struct Worst {
  Stats stats;
  std::string fixture; // where the maximum happened
};
using WorstMap = std::map<std::string, Worst>;

std::string keyOf(CompressedFormat format, ColorInterpretation interpretation, Codec codec) {
  std::string key = shortName(format);
  key.append(interpretation == ColorInterpretation::srgb ? " sRGB" : " linear");
  key.append(codec == Codec::uastc ? " from UASTC" : " from ETC1S");
  return key;
}

// Swaps two images (same level, same size) of the data: the bytes of (layer a, face a) and
// (layer b, face b) at every level. The tamper of the layer and face negative controls.
struct ImageId {
  std::uint32_t layer;
  std::uint32_t face;
};
bool swapImages(asset::CompressedImageData &data, const ImageId &a, const ImageId &b) {
  for (std::uint32_t level = 0; level < data.levels.size(); ++level) {
    const auto first = data.imageBytes(level, a.layer, a.face);
    const auto second = data.imageBytes(level, b.layer, b.face);
    if (!first || !second || first->size() != second->size())
      return false;
    const auto offset_a = static_cast<std::size_t>(first->data() - data.data.data());
    const auto offset_b = static_cast<std::size_t>(second->data() - data.data.data());
    const auto length = first->size();
    std::swap_ranges(data.data.begin() + static_cast<std::ptrdiff_t>(offset_a),
                     data.data.begin() + static_cast<std::ptrdiff_t>(offset_a + length),
                     data.data.begin() + static_cast<std::ptrdiff_t>(offset_b));
  }
  return true;
}

struct Controls {
  std::size_t channel = 0;
  std::size_t level = 0;
  std::size_t layer = 0;
  std::size_t face = 0;
};

// A control passes when the defect it makes breaks a bound of the format (the same predicate that
// fails a real comparison).
bool breaks(const Stats &stats, const Bound &bound) {
  return stats.max_error > bound.max_error || stats.mean() > bound.mean_error;
}
void expectBreaks(const Stats &stats, const Bound &bound, const std::string &label) {
  std::printf("%s: negative control %s: max error %.2f mean %.3f (bounds %.1f, %.1f)\n", test_name,
              label.c_str(), stats.max_error, stats.mean(), bound.max_error, bound.mean_error);
  check(breaks(stats, bound), "negative control " + label + " must break a bound");
}

// Everything for one (fixture, target) on one device. Returns false on a failed step.
bool exercise(Gpu &gpu, const FetchKit &kit, const Fixture &fixture, CompressedFormat target,
              WorstMap &worst, std::set<std::string> &exercised, std::set<std::string> &skipped,
              Controls &controls) {
  const auto source = parsed(fixture.bytes);
  if (target == CompressedFormat::bc5_rg && !fixture.alpha)
    return true; // BC5 takes red and alpha of the source: a source without alpha is refused
  const std::string label = std::string(fixture.name) + " -> " + shortName(target);
  const auto block = bu::transcodeKtx2(source, requestFor(target, fixture.alpha));
  if (!check(bool(block), label + ": transcodeKtx2"))
    return false;
  asset::TranscodeRequest reference_request;
  reference_request.target = CompressedFormat::rgba8;
  reference_request.interpretation = block->interpretation;
  const auto reference = bu::transcodeKtx2(source, reference_request);
  if (!check(bool(reference), label + ": transcodeKtx2 to rgba8"))
    return false;
  if (!check(block->extent.width == reference->extent.width &&
                 block->extent.height == reference->extent.height &&
                 block->levels.size() == reference->levels.size() &&
                 block->layers == reference->layers && block->faces == reference->faces,
             label + ": the block data and the reference have the same shape"))
    return false;

  const auto plan = ag::planCompressedImageUpload(*block);
  if (!check(bool(plan), label + ": plan"))
    return false;
  const auto properties =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, plan->format);
  if (!check(bool(properties), label + ": queryFormatProperties"))
    return false;
  if (const auto support = ag::checkCompressedFormatSupport(*plan, *properties); !support) {
    std::printf("%s: device=%s format=%s SKIP reason=no optimal-tiling sampled-image and "
                "transfer-dst support (%s)\n",
                test_name, gpu.name.c_str(), vk::to_string(plan->format).c_str(), label.c_str());
    skipped.insert(vk::to_string(plan->format));
    return true;
  }

  const auto reference_upload = upload(gpu, *reference, label + " (reference)");
  const auto block_upload = upload(gpu, *block, label);
  if (!reference_upload || !block_upload)
    return false;
  Fetched reference_pixels;
  Fetched block_pixels;
  if (!fetchAll(gpu, kit, *reference_upload, *reference, reference_pixels,
                label + " (reference)") ||
      !fetchAll(gpu, kit, *block_upload, *block, block_pixels, label))
    return false;

  const auto pairs = channelsOf(target);
  Stats stats;
  for (std::uint32_t layer = 0; layer < block_pixels.layers; ++layer)
    for (std::uint32_t level = 0; level < block_pixels.levels; ++level)
      compareLevel(block_pixels, layer, level, reference_pixels, layer, level, pairs, stats);
  const Bound bound = boundFor(target, fixture.codec);
  std::printf("%s: device=%s %s %s: max error %.2f mean %.3f over %zu values (bounds %.1f, %.1f)\n",
              test_name, gpu.name.c_str(), label.c_str(),
              block->interpretation == ColorInterpretation::srgb ? "sRGB" : "linear",
              stats.max_error, stats.mean(), stats.count, bound.max_error, bound.mean_error);
  check(stats.count > 0 && !breaks(stats, bound),
        label + ": the decoded texels differ from the reference by more than the tolerance");
  auto &entry = worst[keyOf(target, block->interpretation, fixture.codec)];
  if (stats.max_error >= entry.stats.max_error)
    entry.fixture = fixture.name;
  entry.stats.max_error = std::max(entry.stats.max_error, stats.max_error);
  entry.stats.sum += stats.sum;
  entry.stats.count += stats.count;
  exercised.insert(shortName(target));

  // The negative controls (each must break a bound of the format; see the top of the file).
  // They run on the first fixtures that have what they swap, on every format the device exercises.
  if (std::strcmp(fixture.name, "uastc_rgba_8x8") == 0) {
    // Channel: a wrong mapping. Red against the reference's blue; for BC5 the second component
    // against the reference's green instead of its ALPHA (the documented mapping).
    const std::vector<ChannelPair> wrong = target == CompressedFormat::bc5_rg
                                               ? std::vector<ChannelPair>{{1, 1}}
                                               : std::vector<ChannelPair>{{0, 2}};
    Stats swapped;
    for (std::uint32_t level = 0; level < block_pixels.levels; ++level)
      compareLevel(block_pixels, 0, level, reference_pixels, 0, level, wrong, swapped);
    expectBreaks(swapped, bound, label + " wrong channel mapping");
    ++controls.channel;
    // Level: level l of the block format against level l + 1 of the reference (a swapped level).
    Stats shifted;
    for (std::uint32_t level = 0; level + 1 < block_pixels.levels; ++level)
      compareLevel(block_pixels, 0, level, reference_pixels, 0, level + 1, pairs, shifted);
    expectBreaks(shifted, bound, label + " level against the next level");
    ++controls.level;
  }
  const bool several_images = block_pixels.layers > 1;
  if (several_images && (std::strcmp(fixture.name, "uastc_array2_8x8") == 0 ||
                         std::strcmp(fixture.name, "uastc_cube_8x8") == 0 ||
                         std::strcmp(fixture.name, "uastc_cubearray2_8x8") == 0)) {
    // Layer / face: swap two images in the data BEFORE the upload, so the whole path is wrong,
    // then compare with the unswapped reference. Arrays swap the layers; a cube swaps two faces.
    auto tampered = *block;
    const bool layers = block->layers > 1;
    if (!check(layers ? swapImages(tampered, {0, 0}, {1, 0}) : swapImages(tampered, {0, 0}, {0, 1}),
               label + ": the control can swap two images"))
      return false;
    const auto tampered_upload = upload(gpu, tampered, label + " (swapped)");
    Fetched tampered_pixels;
    if (!tampered_upload ||
        !fetchAll(gpu, kit, *tampered_upload, tampered, tampered_pixels, label + " (swapped)"))
      return false;
    Stats swapped;
    for (std::uint32_t layer = 0; layer < block_pixels.layers; ++layer)
      for (std::uint32_t level = 0; level < block_pixels.levels; ++level)
        compareLevel(tampered_pixels, layer, level, reference_pixels, layer, level, pairs, swapped);
    expectBreaks(swapped, bound, label + (layers ? " two layers swapped" : " two faces swapped"));
    if (layers)
      ++controls.layer;
    else
      ++controls.face;
  }
  return true;
}

// Builds the shader's kit and runs everything on one device.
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
  auto sampler = graphics::createSampler(gpu.device, {}); // nearest, clamp: texelFetch ignores it
  if (!sampler)
    std::_Exit(blocked("Sampler"));
  const FetchKit kit{*set_layout, *layout, *pipeline, *sampler};

  const int failures_before = failures;
  WorstMap worst;
  std::set<std::string> exercised;
  std::set<std::string> skipped;
  Controls controls;
  for (const auto &fixture : fixtures)
    for (const auto target : targets)
      if (!exercise(gpu, kit, fixture, target, worst, exercised, skipped, controls))
        return DeviceOutcome::failed;
  for (const auto &[key, entry] : worst) {
    std::printf("%s: device=%s worst %s: max error %.2f (at %s) mean %.3f over %zu values\n",
                test_name, gpu.name.c_str(), key.c_str(), entry.stats.max_error,
                entry.fixture.c_str(), entry.stats.mean(), entry.stats.count);
  }
  const auto join = [](const std::set<std::string> &names) {
    std::string text;
    for (const auto &name : names)
      text.append(text.empty() ? "" : ",").append(name);
    return text;
  };
  std::printf("%s: device=%s pixel-verified=%s\n%s: device=%s skipped=%s\n", test_name,
              gpu.name.c_str(), join(exercised).c_str(), test_name, gpu.name.c_str(),
              join(skipped).c_str());
  std::printf("%s: device=%s negative-controls channel=%zu level=%zu layer=%zu face=%zu\n",
              test_name, gpu.name.c_str(), controls.channel, controls.level, controls.layer,
              controls.face);
  if (failures != failures_before)
    return DeviceOutcome::failed;
  if (exercised.empty()) {
    std::printf("%s: device=%s SKIP reason=the device supports no block-compressed format for "
                "sampled images\n",
                test_name, gpu.name.c_str());
    return DeviceOutcome::skipped;
  }
  // The controls ran for each block format that was exercised with the fixtures they need.
  check(controls.channel > 0 && controls.level > 0 && controls.layer > 0 && controls.face > 0,
        "every kind of negative control ran on the device");
  return DeviceOutcome::passed;
}

} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "pixels", "terreate-asset-graphics-compressed-pixels"}, runDevice);
  return failures == 0 ? status : EXIT_FAILURE;
}
