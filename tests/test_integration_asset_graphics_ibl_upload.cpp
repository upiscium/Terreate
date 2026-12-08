// #290 part 4: the GPU proof of the IBL upload. A small asset::IblData (a 4x4 specular cube with
// three mip levels, a 2x2 irradiance cube with two levels, an 8x8 BRDF LUT; every (layer, mip) of
// every image has its own distinct float pattern)
//   1. is planned (planIblUpload), checked against the device (checkIblSupport, checkIblLimits),
//      created (createIblImages: the cube images are cube compatible) and uploaded with the
//      explicit steps (iblUploadItems, the upload batch, the shader_read_only transition);
//   2. gets the eCube views covering every level, the e2D LUT view and the samplers the plan
//      describes (created with validation active: the cube views prove that the image is cube
//      compatible);
//   3. is read back with the COMPUTE shader of tests/texel_fetch_shader.hpp through an e2DArray
//   view
//      of the SAME image (that shader reads a sampler2DArray: no shader that samples a cube exists
//      in the repository, and none is added here, so the eCube view itself is created and checked
//      but not sampled): texelFetch of every texel of every (layer, mip) of every image, compared
//      with the pattern BIT FOR BIT (the float is fetched, not filtered). A negative control proves
//      that the comparison can fail (a layer must not equal the pattern of another layer).
// A device that cannot sample or copy the float formats, or cannot filter them linearly
// (checkIblSupport), is SKIP with the reason, never PASS; real-hardware coverage of float cube
// filtering belongs to the owner. The convenience layer (uploadIblBlocking and submitIblUpload) is
// exercised too, and the plan_mismatch rules of the explicit steps are checked with a device. The
// test runs on EVERY usable device (tests/gpu_device_loop.hpp), the validation layer must be
// available and stay silent.
#include <terreate/integration/asset_graphics/ibl_upload.hpp>
#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>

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

#include "gpu_device_loop.hpp"
#include "texel_fetch_shader.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

const char *test_name = "integration.asset_graphics.ibl_upload";
int failures = 0;
constexpr std::uint64_t wait_ns = 10'000'000'000;
constexpr std::uint32_t kSpecularSide = 4;
constexpr std::uint32_t kSpecularMips = 3;
constexpr std::uint32_t kIrradianceSide = 2;
constexpr std::uint32_t kIrradianceMips = 2;
constexpr std::uint32_t kLutSide = 8;
constexpr std::uint32_t kFaces = 6;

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

// ---- The data -------------------------------------------------------------------------------

// A float no other (seed, mip, layer, index) has within one image: exactly representable, normal,
// finite, and different for every index of a subresource (up to 8191 of them).
float patternValue(std::uint32_t seed, std::uint32_t mip, std::uint32_t layer, std::size_t index) {
  const std::size_t key =
      (static_cast<std::size_t>(seed) * 131 + static_cast<std::size_t>(mip) * 17 + layer) * 4099 +
      index;
  return 1.0F + static_cast<float>(key % 8191) * 0.5F;
}

std::uint32_t sideOf(std::uint32_t base, std::uint32_t mip) { return std::max(1U, base >> mip); }

struct Shape {
  std::uint32_t side;
  std::uint32_t mips;
  std::uint32_t layers;
};

asset::ImageData makePatterned(asset::PixelFormat format, const Shape &shape, std::uint32_t seed) {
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
  const std::size_t components = asset::componentCount(format);
  for (std::uint32_t layer = 0; layer < layers; ++layer) {
    for (std::uint32_t mip = 0; mip < mips; ++mip) {
      const auto *entry = image.find(mip, layer);
      const std::uint32_t level_side = sideOf(side, mip);
      for (std::uint32_t y = 0; y < level_side; ++y) {
        for (std::uint32_t x = 0; x < level_side; ++x) {
          for (std::size_t c = 0; c < components; ++c) {
            const std::size_t texel = static_cast<std::size_t>(y) * level_side + x;
            const float value = patternValue(seed, mip, layer, texel * components + c);
            std::memcpy(image.data.data() + entry->offset +
                            static_cast<std::size_t>(y) * entry->row_pitch +
                            (static_cast<std::size_t>(x) * components + c) * sizeof(float),
                        &value, sizeof value);
          }
        }
      }
    }
  }
  return image;
}

asset::Sh9Coefficients someSh() {
  asset::Sh9Coefficients sh;
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      sh.rgb[k][c] = static_cast<double>(k) * 0.5 - static_cast<double>(c);
  return sh;
}

constexpr std::uint32_t kSpecularSeed = 1;
constexpr std::uint32_t kIrradianceSeed = 2;
constexpr std::uint32_t kLutSeed = 3;

asset::IblData makeData(bool with_irradiance_cube) {
  asset::IblData data(makePatterned(asset::PixelFormat::rgba32f,
                                    {kSpecularSide, kSpecularMips, kFaces}, kSpecularSeed),
                      asset::RoughnessMipMapping::linear_in_mip,
                      makePatterned(asset::PixelFormat::rg32f, {kLutSide, 1, 1}, kLutSeed), 0.75,
                      asset::kIdentityRotation);
  data.irradiance_sh = someSh();
  if (with_irradiance_cube)
    data.irradiance_cube = makePatterned(
        asset::PixelFormat::rgba32f, {kIrradianceSide, kIrradianceMips, kFaces}, kIrradianceSeed);
  return data;
}

ag::IblUploadDescription descriptionFor() {
  ag::IblUploadDescription description;
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  return description;
}

ag::IblUploadConvenienceDescription convenienceFor() {
  ag::IblUploadConvenienceDescription description;
  description.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  return description;
}

// ---- Upload and fetch -----------------------------------------------------------------------

struct FetchKit {
  const graphics::DescriptorSetLayout &set_layout;
  const graphics::PipelineLayout &layout;
  const graphics::ComputePipeline &pipeline;
};

// One (mip, layer) to fetch: where its texels start in the output (four floats per texel).
struct Fetch {
  std::uint32_t mip = 0;
  std::uint32_t layer = 0;
  std::uint32_t side = 0;
  std::size_t first = 0;
};

struct ImageRef {
  const graphics::Image &image;
  const graphics::ImageView &array_view;
  const graphics::Sampler &sampler;
};

// Records, submits and waits for the explicit upload steps; the images are in
// ShaderReadOnlyOptimal for the compute stage and the GPU work is complete on return.
bool uploadExplicit(Gpu &gpu, const ag::IblUploadPlan &plan, const asset::IblData &data,
                    const ag::IblImages &images, const std::string &label) {
  auto items = ag::iblUploadItems(plan, data, images);
  if (!check(bool(items), label + ": iblUploadItems"))
    return false;
  const std::size_t expected_items = plan.specular.subresources.size() +
                                     (plan.irradiance ? plan.irradiance->subresources.size() : 0) +
                                     plan.brdf_lut.subresources.size();
  check(items->size() == expected_items, label + ": one item per subresource of every image");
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
  if (!check(command && command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
             label + ": begin"))
    return false;
  const auto to_copy = [&](const ag::ImageUploadPlan &image_plan, const graphics::Image &image) {
    graphics::ImageBarrierDescription barrier;
    barrier.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
    barrier.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
    barrier.dst_access = vk::AccessFlagBits2::eTransferWrite;
    barrier.old_layout = vk::ImageLayout::eUndefined;
    barrier.new_layout = image_plan.copy_layout;
    barrier.subresource_range =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, image_plan.image.mip_levels,
                                  0, image_plan.image.array_layers};
    return graphics::recordImageBarrier(gpu.device, *command, image, barrier);
  };
  bool recorded =
      to_copy(plan.specular, images.specular) && to_copy(plan.brdf_lut, images.brdf_lut);
  if (plan.irradiance && images.irradiance)
    recorded = recorded && to_copy(*plan.irradiance, *images.irradiance);
  recorded = recorded && graphics::recordUploadBatch(gpu.device, *command, *staging) &&
             ag::recordIblUploadTransition(gpu.device, *command, plan, images) && command->end();
  if (!check(recorded, label + ": recording the upload"))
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

// Fetches `list` of `image` with the compute shader: four floats per texel, in `out`.
bool fetchAll(Gpu &gpu, const FetchKit &kit, const ImageRef &image, std::span<const Fetch> list,
              std::size_t texels, std::vector<float> &out, const std::string &label) {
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
      graphics::combinedImageSamplerWrite(0, image.image, image.array_view, image.sampler,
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
  for (const auto &fetch : list) {
    if (!recorded)
      break;
    const std::array<std::uint32_t, 5> push{fetch.mip, fetch.layer, fetch.side, fetch.side,
                                            static_cast<std::uint32_t>(fetch.first)};
    recorded = graphics::recordPushConstants(gpu.device, *command, kit.layout,
                                             vk::ShaderStageFlagBits::eCompute, 0,
                                             std::as_bytes(std::span{push})) &&
               graphics::recordDispatch(gpu.device, *command, (fetch.side + 7) / 8,
                                        (fetch.side + 7) / 8, 1);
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

bool sameBits(float a, float b) {
  return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

// Fetches every (mip, layer) of `image` (`components` of them are data, the rest are texelFetch's
// 0, 0, 1 defaults) and compares every value with the pattern of `seed`, bit for bit.
struct Expect {
  std::uint32_t seed;
  Shape shape;
  std::size_t components;
};

bool verifyImage(Gpu &gpu, const FetchKit &kit, const ImageRef &image, const Expect &expect,
                 const std::string &label) {
  const auto [seed, shape, components] = expect;
  const auto [base_side, mips, layers] = shape;
  std::vector<Fetch> list;
  std::size_t texels = 0;
  for (std::uint32_t layer = 0; layer < layers; ++layer) {
    for (std::uint32_t mip = 0; mip < mips; ++mip) {
      const std::uint32_t side = sideOf(base_side, mip);
      list.push_back({mip, layer, side, texels});
      texels += static_cast<std::size_t>(side) * side;
    }
  }
  std::vector<float> fetched;
  if (!fetchAll(gpu, kit, image, list, texels, fetched, label))
    return false;
  std::size_t compared = 0;
  std::size_t mismatches = 0;
  for (const auto &fetch : list) {
    for (std::uint32_t y = 0; y < fetch.side; ++y) {
      for (std::uint32_t x = 0; x < fetch.side; ++x) {
        const std::size_t texel = static_cast<std::size_t>(y) * fetch.side + x;
        for (std::size_t c = 0; c < 4; ++c) {
          const float expected =
              c < components ? patternValue(seed, fetch.mip, fetch.layer, texel * components + c)
                             : (c == 3 ? 1.0F : 0.0F);
          ++compared;
          if (!sameBits(fetched[(fetch.first + texel) * 4 + c], expected))
            ++mismatches;
        }
      }
    }
  }
  std::printf("%s: device=%s %s: compared %zu values in %zu (layer, mip) subresources\n", test_name,
              gpu.name.c_str(), label.c_str(), compared, list.size());
  bool ok = check(mismatches == 0, label + ": every texel equals the pattern bit for bit (" +
                                       std::to_string(mismatches) + " of " +
                                       std::to_string(compared) + " values differ)");
  if (layers > 1) {
    // Negative control: layer 0 mip 0 must not equal the pattern of layer 1 mip 0 (the layers
    // are different, so a swapped or duplicated layer would be seen).
    std::size_t differing = 0;
    const auto &first = list.front();
    for (std::size_t t = 0; t < static_cast<std::size_t>(first.side) * first.side; ++t) {
      if (!sameBits(fetched[(first.first + t) * 4], patternValue(seed, 0, 1, t * components)))
        ++differing;
    }
    ok = check(differing > 0, label + ": the comparison can fail (layer 0 is not layer 1)") && ok;
  }
  return ok;
}

// The e2DArray view of the whole image the fetch shader reads (any image, also a cube image).
struct Range {
  std::uint32_t mips;
  std::uint32_t layers;
};

terreate::Result<graphics::ImageView> arrayView(Gpu &gpu, const graphics::Image &image,
                                                vk::Format format, const Range &range) {
  graphics::ImageViewDescription description;
  description.view_type = vk::ImageViewType::e2DArray;
  description.format = format;
  description.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, range.mips, 0, range.layers};
  return graphics::createImageView(gpu.device, image, description);
}

// Fetches and compares all the images of an environment (images in ShaderReadOnlyOptimal).
bool verifyEnvironment(Gpu &gpu, const FetchKit &kit, const ag::IblImages &images,
                       const graphics::Sampler &sampler, bool has_irradiance,
                       const std::string &label) {
  auto specular_view =
      arrayView(gpu, images.specular, vk::Format::eR32G32B32A32Sfloat, {kSpecularMips, kFaces});
  auto lut_view = arrayView(gpu, images.brdf_lut, vk::Format::eR32G32Sfloat, {1, 1});
  if (!check(specular_view && lut_view, label + ": the e2DArray views of the images"))
    return false;
  bool ok =
      verifyImage(gpu, kit, {images.specular, *specular_view, sampler},
                  {kSpecularSeed, {kSpecularSide, kSpecularMips, kFaces}, 4}, label + " specular");
  ok = verifyImage(gpu, kit, {images.brdf_lut, *lut_view, sampler}, {kLutSeed, {kLutSide, 1, 1}, 2},
                   label + " LUT") &&
       ok;
  if (has_irradiance) {
    if (!images.irradiance) {
      check(false, label + ": the irradiance image exists");
      return false;
    }
    auto view = arrayView(gpu, *images.irradiance, vk::Format::eR32G32B32A32Sfloat,
                          {kIrradianceMips, kFaces});
    if (!check(bool(view), label + ": the e2DArray view of the irradiance cube"))
      return false;
    ok = verifyImage(gpu, kit, {*images.irradiance, *view, sampler},
                     {kIrradianceSeed, {kIrradianceSide, kIrradianceMips, kFaces}, 4},
                     label + " irradiance") &&
         ok;
  }
  return ok;
}

// ---- One configuration ----------------------------------------------------------------------

enum class Outcome : std::uint8_t { exercised, skipped, failed };

// Whether the device can run `plan`; false (with the reason printed) means SKIP, and `failed` is
// set for an answer that is not a capability.
bool deviceAccepts(Gpu &gpu, const ag::IblUploadPlan &plan, bool &failed) {
  const auto rgba =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, vk::Format::eR32G32B32A32Sfloat);
  const auto rg =
      graphics::queryFormatProperties(gpu.instance, gpu.candidate, vk::Format::eR32G32Sfloat);
  if (!check(bool(rgba) && bool(rg), "queryFormatProperties")) {
    failed = true;
    return false;
  }
  const auto support = ag::checkIblSupport(plan, {*rgba, *rg});
  if (!support) {
    const bool capability =
        support.error().code() == make_error_code(ag::IblUploadError::device_format_unsupported) ||
        support.error().code() == make_error_code(ag::IblUploadError::linear_filter_unsupported);
    if (!check(capability, "checkIblSupport: " + support.error().code().message()))
      failed = true;
    std::printf("%s: device=%s SKIP reason=%s (%s)\n", test_name, gpu.name.c_str(),
                support.error().code().message().c_str(), support.error().detail().c_str());
    return false;
  }
  const auto limits = ag::checkIblLimits(plan, gpu.candidate.capabilities().properties.limits);
  if (!limits) {
    std::printf("%s: device=%s SKIP reason=%s\n", test_name, gpu.name.c_str(),
                limits.error().code().message().c_str());
    return false;
  }
  return true;
}

// The cube views and the samplers of a plan on a device, with their effective state checked.
bool exerciseViews(Gpu &gpu, const ag::IblUploadPlan &plan, const ag::IblImages &images,
                   const std::string &label) {
  auto specular_view =
      graphics::createImageView(gpu.device, images.specular, ag::iblSpecularViewDescription(plan));
  if (!check(bool(specular_view), label + ": the eCube view of the specular cube (every level)"))
    return false;
  const auto *configuration = specular_view->configuration();
  bool ok = check(configuration != nullptr &&
                      configuration->effective.view_type == vk::ImageViewType::eCube &&
                      configuration->effective.subresource_range.levelCount == kSpecularMips &&
                      configuration->effective.subresource_range.layerCount == kFaces &&
                      configuration->effective.format == vk::Format::eR32G32B32A32Sfloat,
                  label + ": the specular view is an eCube view of every level and face");
  if (const auto irradiance_description = ag::iblIrradianceViewDescription(plan);
      images.irradiance && irradiance_description) {
    auto view = graphics::createImageView(gpu.device, *images.irradiance, *irradiance_description);
    ok = check(bool(view) && view->configuration() != nullptr &&
                   view->configuration()->effective.view_type == vk::ImageViewType::eCube &&
                   view->configuration()->effective.subresource_range.levelCount == kIrradianceMips,
               label + ": the eCube view of the irradiance cube") &&
         ok;
  }
  auto lut_view =
      graphics::createImageView(gpu.device, images.brdf_lut, ag::iblBrdfViewDescription(plan));
  ok = check(bool(lut_view) && lut_view->configuration() != nullptr &&
                 lut_view->configuration()->effective.view_type == vk::ImageViewType::e2D,
             label + ": the e2D view of the LUT") &&
       ok;
  // A cube view of the (non-cube) LUT is refused before the native call: the flag is what makes
  // the difference, and the plan sets it only for the cubes.
  graphics::ImageViewDescription bad;
  bad.view_type = vk::ImageViewType::eCube;
  bad.format = vk::Format::eR32G32Sfloat;
  bad.subresource_range = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  ok = check(!graphics::createImageView(gpu.device, images.brdf_lut, bad),
             label + ": a cube view of the LUT is refused") &&
       ok;
  auto specular_sampler =
      graphics::createSampler(gpu.device, ag::iblSpecularSamplerDescription(plan));
  auto lut_sampler = graphics::createSampler(gpu.device, ag::iblBrdfSamplerDescription(plan));
  ok = check(bool(specular_sampler) && bool(lut_sampler), label + ": the samplers are created") &&
       ok;
  if (specular_sampler && specular_sampler->configuration() != nullptr) {
    const auto &effective = specular_sampler->configuration()->effective;
    ok = check(effective.mipmap_mode == vk::SamplerMipmapMode::eLinear &&
                   effective.min_filter == vk::Filter::eLinear &&
                   effective.max_lod >= static_cast<float>(kSpecularMips - 1),
               label + ": the specular sampler is trilinear with the full LOD range") &&
         ok;
  }
  return ok;
}

Outcome exerciseExplicit(Gpu &gpu, const FetchKit &kit, bool with_irradiance_cube) {
  const std::string label = with_irradiance_cube ? "explicit with irradiance cube" : "explicit";
  const auto data = makeData(with_irradiance_cube);
  auto plan = ag::planIblUpload(data, descriptionFor());
  if (!check(bool(plan), label + ": plan"))
    return Outcome::failed;
  bool failed = false;
  if (!deviceAccepts(gpu, *plan, failed))
    return failed ? Outcome::failed : Outcome::skipped;

  auto images = ag::createIblImages(gpu.allocator, *plan);
  if (!check(bool(images), label + ": createIblImages"))
    return Outcome::failed;
  const auto *configuration = images->specular.configuration();
  if (!check(configuration != nullptr && configuration->format == vk::Format::eR32G32B32A32Sfloat &&
                 configuration->array_layers == kFaces &&
                 configuration->mip_levels == kSpecularMips &&
                 configuration->extent.width == kSpecularSide &&
                 (configuration->flags & vk::ImageCreateFlagBits::eCubeCompatible) &&
                 configuration->dimensions == vk::ImageType::e2D,
             label + ": the specular image is the cube-compatible one the plan describes"))
    return Outcome::failed;
  const auto *lut_configuration = images->brdf_lut.configuration();
  if (!check(lut_configuration != nullptr &&
                 lut_configuration->format == vk::Format::eR32G32Sfloat &&
                 lut_configuration->array_layers == 1 && lut_configuration->mip_levels == 1 &&
                 !lut_configuration->flags,
             label + ": the LUT image is the plain 2D one the plan describes"))
    return Outcome::failed;
  if (!check(images->irradiance.has_value() == with_irradiance_cube,
             label + ": the irradiance image exists exactly when planned"))
    return Outcome::failed;
  if (!exerciseViews(gpu, *plan, *images, label))
    return Outcome::failed;
  if (!uploadExplicit(gpu, *plan, data, *images, label))
    return Outcome::failed;
  auto sampler = graphics::createSampler(gpu.device, {});
  if (!check(bool(sampler), label + ": a nearest Sampler for the fetch"))
    return Outcome::failed;
  if (!verifyEnvironment(gpu, kit, *images, *sampler, with_irradiance_cube, label))
    return Outcome::failed;
  return Outcome::exercised;
}

// ---- The convenience layer ------------------------------------------------------------------

bool exerciseConvenience(Gpu &gpu, const FetchKit &kit, bool blocking) {
  const std::string label = blocking ? "convenience (blocking)" : "convenience (submit)";
  const auto data = makeData(true);
  const auto description = convenienceFor();
  auto sampler = graphics::createSampler(gpu.device, {});
  if (!check(bool(sampler), label + ": a nearest Sampler for the fetch"))
    return false;
  if (blocking) {
    auto result =
        ag::uploadIblBlocking(gpu.device, gpu.allocator, gpu.queue, data, wait_ns, description);
    if (!check(bool(result), label + ": uploadIblBlocking"))
      return false;
    check(result->plan.finalLayout() == vk::ImageLayout::eShaderReadOnlyOptimal &&
              result->gpu.specular_mip_count == kSpecularMips && result->gpu.intensity == 0.75 &&
              result->gpu.rotation == asset::kIdentityRotation && result->gpu.irradiance_sh &&
              result->gpu.irradiance_view && result->gpu.irradiance_sampler &&
              result->gpu.images.irradiance &&
              result->gpu.roughness_mapping == asset::RoughnessMipMapping::linear_in_mip,
          label + ": the result carries the plan's state");
    check(result->gpu.specular_view.configuration() != nullptr &&
              result->gpu.specular_view.configuration()->effective.view_type ==
                  vk::ImageViewType::eCube &&
              result->gpu.specular_sampler.configuration() != nullptr &&
              result->gpu.specular_sampler.configuration()->effective.mipmap_mode ==
                  vk::SamplerMipmapMode::eLinear,
          label + ": the convenience made the cube view and the trilinear sampler");
    return verifyEnvironment(gpu, kit, result->gpu.images, *sampler, true, label);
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
  auto submission = ag::submitIblUpload(gpu.device, gpu.allocator, gpu.queue, *command, *fence,
                                        {&domain, 1}, data, description);
  if (!check(bool(submission), label + ": submitIblUpload"))
    return false;
  mustWait(*fence, "the convenience Fence did not prove the GPU work complete");
  graphics::RetirementQueue retirement;
  const std::array<graphics::SubmissionReceipt, 1> uses{submission->receipt};
  bool ok = check(retirement.retire(submission->staging, uses) && retirement.collect() &&
                      retirement.requireEmpty(),
                  label + ": staging retired");
  ok = verifyEnvironment(gpu, kit, submission->gpu.images, *sampler, true, label) && ok;
  return ok;
}

// The convenience without an irradiance cube: the optional members are empty.
bool exerciseConvenienceWithoutCube(Gpu &gpu, const FetchKit &kit) {
  const std::string label = "convenience without irradiance cube";
  const auto data = makeData(false);
  auto sampler = graphics::createSampler(gpu.device, {});
  if (!check(bool(sampler), label + ": a nearest Sampler for the fetch"))
    return false;
  auto result =
      ag::uploadIblBlocking(gpu.device, gpu.allocator, gpu.queue, data, wait_ns, convenienceFor());
  if (!check(bool(result), label + ": uploadIblBlocking"))
    return false;
  check(!result->gpu.images.irradiance && !result->gpu.irradiance_view &&
            !result->gpu.irradiance_sampler && result->gpu.irradiance_sh.has_value(),
        label + ": no irradiance image, view or sampler; the SH is present");
  return verifyEnvironment(gpu, kit, result->gpu.images, *sampler, false, label);
}

// ---- plan_mismatch --------------------------------------------------------------------------

void planMismatch(Gpu &gpu) {
  const auto data = makeData(true);
  auto plan = terreate::unwrap(ag::planIblUpload(data, descriptionFor()));
  auto images = ag::createIblImages(gpu.allocator, plan);
  if (!check(bool(images), "plan_mismatch: the consistent plan creates images"))
    return;
  check(bool(ag::iblUploadItems(plan, data, *images)),
        "plan_mismatch: the consistent plan gives items");

  const auto mismatch = [&](const char *what, const ag::IblUploadPlan &bad) {
    check(hasError(ag::createIblImages(gpu.allocator, bad), ag::IblUploadError::plan_mismatch),
          std::string("createIblImages: ") + what);
    check(hasError(ag::iblUploadItems(bad, data, *images), ag::IblUploadError::plan_mismatch),
          std::string("iblUploadItems: ") + what);
  };
  auto bad = plan;
  bad.specular.image.flags = {};
  mismatch("a specular image that is not cube compatible", bad);
  bad = plan;
  bad.specular.image.flags = vk::ImageCreateFlagBits::eCubeCompatible;
  bad.brdf_lut.image.flags = vk::ImageCreateFlagBits::eCubeCompatible;
  mismatch("a LUT with the cube flag", bad);
  bad = plan;
  bad.specular_mip_count = 2;
  mismatch("a mip count that is not the image's", bad);
  bad = plan;
  bad.specular.image.array_layers = 12;
  mismatch("a specular image with twelve layers", bad);
  bad = plan;
  bad.specular.format = vk::Format::eR32Sfloat;
  mismatch("a format that is not rgba32f", bad);
  bad = plan;
  if (bad.irradiance)
    bad.irradiance->layout_transition = ag::LayoutTransition::none;
  mismatch("images that do not share one transition", bad);
  bad = plan;
  bad.specular.mip_generation = ag::MipGeneration::cpu_box;
  mismatch("mip generation", bad);

  // Data that is not the one the plan was made from.
  auto other = makeData(false);
  check(hasError(ag::iblUploadItems(plan, other, *images), ag::IblUploadError::plan_mismatch),
        "iblUploadItems: data without the irradiance cube the plan has");
  auto fewer = makeData(true);
  fewer.specular_cube = makePatterned(asset::PixelFormat::rgba32f, {kSpecularSide, 2, kFaces}, 1);
  fewer.specular_mip_count = 2;
  check(!ag::iblUploadItems(plan, fewer, *images),
        "iblUploadItems: data with another mip count is refused");

  // Images made from a plan without the irradiance cube, or from a plain (non-cube) plan.
  auto no_cube_plan = terreate::unwrap(ag::planIblUpload(makeData(false), descriptionFor()));
  auto no_cube_images = ag::createIblImages(gpu.allocator, no_cube_plan);
  if (check(bool(no_cube_images), "plan_mismatch: images without the irradiance cube")) {
    check(hasError(ag::iblUploadItems(plan, data, *no_cube_images),
                   ag::IblUploadError::plan_mismatch),
          "iblUploadItems: images that lack the irradiance cube");
  }
  auto plain_plan = terreate::unwrap(ag::planImageUpload(data.specular_cube, {}));
  auto plain = ag::createImage(gpu.allocator, plain_plan);
  if (check(bool(plain), "plan_mismatch: a plain image is created")) {
    ag::IblImages wrong{std::move(*plain), std::nullopt, std::move(images->brdf_lut)};
    check(hasError(ag::iblUploadItems(no_cube_plan, makeData(false), wrong),
                   ag::IblUploadError::plan_mismatch),
          "iblUploadItems: a specular image without eCubeCompatible is refused");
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
  const auto first = exerciseExplicit(gpu, kit, false);
  if (first == Outcome::failed)
    return DeviceOutcome::failed;
  if (first == Outcome::skipped) {
    // The reason was printed by deviceAccepts.
    return failures == failures_before ? DeviceOutcome::skipped : DeviceOutcome::failed;
  }
  if (exerciseExplicit(gpu, kit, true) == Outcome::failed)
    return DeviceOutcome::failed;
  planMismatch(gpu);
  exerciseConvenience(gpu, kit, true);
  exerciseConvenience(gpu, kit, false);
  exerciseConvenienceWithoutCube(gpu, kit);
  return failures == failures_before ? DeviceOutcome::passed : DeviceOutcome::failed;
}

} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "ibl_upload", "terreate-asset-graphics-ibl-upload"}, runDevice);
  return failures == 0 ? status : EXIT_FAILURE;
}
