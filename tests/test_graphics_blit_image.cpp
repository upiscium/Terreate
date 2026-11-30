#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/transfer_commands.hpp>

#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/submission.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>

namespace {
using namespace terreate::graphics;
int failures = 0;
std::size_t blit_calls = 0;
std::size_t implicit_idle_calls = 0;
bool check(bool pass, const char *label) {
  if (!pass) {
    ++failures;
    std::fprintf(stderr, "graphics.blit_image: assertion=FAIL %s\n", label);
  }
  return pass;
}
int blocked(const char *reason) {
  std::fprintf(stderr, "graphics.blit_image: environment=BLOCKED %s\n", reason);
  return EXIT_FAILURE;
}
bool transferError(const terreate::Result<void> &value, TransferCommandError error) {
  return !value && value.error().code() == make_error_code(error);
}
struct NativeFence {
  VkDevice device = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  ~NativeFence() {
    if (fence)
      vkDestroyFence(device, fence, nullptr);
  }
};
} // namespace

// NOLINTBEGIN(bugprone-reserved-identifier)
extern "C" void __real_vkCmdBlitImage2(VkCommandBuffer, const VkBlitImageInfo2 *);
extern "C" VkResult __real_vkDeviceWaitIdle(VkDevice);
extern "C" void __wrap_vkCmdBlitImage2(VkCommandBuffer command, const VkBlitImageInfo2 *info) {
  ++blit_calls;
  __real_vkCmdBlitImage2(command, info);
}
extern "C" VkResult __wrap_vkDeviceWaitIdle(VkDevice device) {
  ++implicit_idle_calls;
  return __real_vkDeviceWaitIdle(device);
}
// NOLINTEND(bugprone-reserved-identifier)

namespace {
VkImageMemoryBarrier2 transition(const Image &image, const ImageBarrierDescription &description) {
  auto barrier = imageBarrier(image, description);
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return barrier;
}
VkImageMemoryBarrier2 toTransferDst(const Image &image) {
  return transition(image, {.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                            .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                            .dst_access = vk::AccessFlagBits2::eTransferWrite,
                            .new_layout = vk::ImageLayout::eTransferDstOptimal});
}
VkImageMemoryBarrier2 toTransferSrc(const Image &image) {
  return transition(image, {.src_stage = vk::PipelineStageFlagBits2::eTransfer,
                            .src_access = vk::AccessFlagBits2::eTransferWrite,
                            .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                            .dst_access = vk::AccessFlagBits2::eTransferRead,
                            .old_layout = vk::ImageLayout::eTransferDstOptimal,
                            .new_layout = vk::ImageLayout::eTransferSrcOptimal});
}
VkImageBlit2 blitTo(std::int32_t destination_size) {
  VkImageBlit2 region{VK_STRUCTURE_TYPE_IMAGE_BLIT_2};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.srcOffsets[1] = {4, 4, 1};
  region.dstOffsets[1] = {destination_size, destination_size, 1};
  return region;
}

int exercise(Instance &instance, const PhysicalDeviceCandidate &candidate, Device &device,
             Queue queue) {
  auto properties = queryFormatProperties(instance, candidate, vk::Format::eR8G8B8A8Unorm);
  if (!properties || !properties->supportsBlit(vk::ImageTiling::eOptimal, vk::Filter::eLinear))
    return blocked("R8G8B8A8Unorm optimal tiling does not support a linear blit");
  check(properties->supportsBlit(vk::ImageTiling::eOptimal, vk::Filter::eNearest),
        "linear blit support implies nearest blit support");
  check(!properties->supportsBlit(vk::ImageTiling::eLinear, vk::Filter::eNearest) ||
            properties->supports(vk::ImageTiling::eLinear, vk::FormatFeatureFlagBits2::eBlitSrc),
        "supportsBlit agrees with supports for linear tiling");

  CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(queue.familyIndex());
  pool_description.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
  auto pool = createCommandPool(device, pool_description);
  if (!pool)
    return blocked("create command pool");
  auto command = pool->allocatePrimary();
  if (!command)
    return blocked("allocate command buffer");
  auto allocator = createAllocator(instance, candidate, device);
  if (!allocator)
    return blocked("create VMA allocator");

  BufferDescription buffer_desc;
  buffer_desc.size = 64;
  buffer_desc.usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst;
  buffer_desc.allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
  buffer_desc.allocation.required_flags = vk::MemoryPropertyFlagBits::eHostVisible;
  auto upload = createBuffer(*allocator, buffer_desc);
  auto readback_same = createBuffer(*allocator, buffer_desc);
  auto readback_half = createBuffer(*allocator, buffer_desc);
  if (!upload || !readback_same || !readback_half)
    return blocked("create host-visible VMA Buffers");

  ImageDescription image_desc;
  image_desc.format = vk::Format::eR8G8B8A8Unorm;
  image_desc.extent = vk::Extent3D{4, 4, 1};
  image_desc.usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
  auto source = createImage(*allocator, image_desc);
  auto same = createImage(*allocator, image_desc);
  image_desc.extent = vk::Extent3D{2, 2, 1};
  auto half = createImage(*allocator, image_desc);
  image_desc.usage = vk::ImageUsageFlagBits::eTransferDst;
  auto no_src_usage = createImage(*allocator, image_desc);
  if (!source || !same || !half || !no_src_usage)
    return blocked("create transfer Images");

  const std::array<VkImageBlit2, 1> identity{blitTo(4)};
  const auto not_recording =
      recordBlitImage(device, *command, *source, vk::ImageLayout::eTransferSrcOptimal, *same,
                      vk::ImageLayout::eTransferDstOptimal, identity, vk::Filter::eNearest);
  check(transferError(not_recording, TransferCommandError::not_recording),
        "blit requires recording state");
  if (!command->begin())
    return blocked("begin command buffer");

  const auto record = [&](std::span<const VkImageBlit2> regions, vk::Filter filter) {
    return recordBlitImage(device, *command, *source, vk::ImageLayout::eTransferSrcOptimal, *same,
                           vk::ImageLayout::eTransferDstOptimal, regions, filter);
  };
  check(transferError(record({}, vk::Filter::eNearest), TransferCommandError::missing_regions),
        "empty regions are rejected");
  check(
      transferError(record(identity, vk::Filter::eCubicEXT), TransferCommandError::invalid_filter),
      "cubic filter is rejected");
  check(transferError(recordBlitImage(device, *command, *no_src_usage,
                                      vk::ImageLayout::eTransferSrcOptimal, *same,
                                      vk::ImageLayout::eTransferDstOptimal, identity,
                                      vk::Filter::eNearest),
                      TransferCommandError::missing_usage),
        "a source without transfer-src usage is rejected");
  VkImageBlit2 bad = identity[0];
  bad.pNext = &bad;
  check(transferError(record(std::span{&bad, 1}, vk::Filter::eNearest),
                      TransferCommandError::invalid_region),
        "non-null pNext is rejected");
  bad = identity[0];
  bad.dstOffsets[1].x = 5;
  check(transferError(record(std::span{&bad, 1}, vk::Filter::eNearest),
                      TransferCommandError::invalid_region),
        "a box outside the level is rejected");
  bad = identity[0];
  bad.srcOffsets[1].y = 0;
  check(transferError(record(std::span{&bad, 1}, vk::Filter::eNearest),
                      TransferCommandError::invalid_region),
        "an empty box is rejected");
  bad = identity[0];
  bad.dstSubresource.mipLevel = 1;
  check(transferError(record(std::span{&bad, 1}, vk::Filter::eNearest),
                      TransferCommandError::invalid_region),
        "a level outside the Image is rejected");
  bad = identity[0];
  bad.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
  check(transferError(record(std::span{&bad, 1}, vk::Filter::eNearest),
                      TransferCommandError::invalid_region),
        "different source and destination aspects are rejected");
  check(blit_calls == 0, "rejected blits did not reach Vulkan");

  // 4x4 pattern: texel (x, y) of every channel = (x + 4 * y) * 16 + channel.
  std::array<std::byte, 64> pixels{};
  for (std::size_t i = 0; i < 16; ++i)
    for (std::size_t c = 0; c < 4; ++c)
      pixels[i * 4 + c] = static_cast<std::byte>(i * 16 + c * 3);
  auto mapped = upload->map();
  if (!mapped)
    return blocked("map upload Buffer");
  std::memcpy(*mapped, pixels.data(), pixels.size());
  if (!upload->flush() || !upload->unmap())
    return blocked("flush and unmap upload Buffer");

  constexpr VkPipelineStageFlags2 transfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  const std::array<VkImageMemoryBarrier2, 3> initial{toTransferDst(*source), toTransferDst(*same),
                                                     toTransferDst(*half)};
  if (!recordBarriers(device, *command, BarrierDescription{.images = initial}))
    return blocked("record initial layouts");
  VkBufferImageCopy2 upload_region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  upload_region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  upload_region.imageExtent = {4, 4, 1};
  if (!recordCopyBufferToImage(device, *command, *upload, *source,
                               vk::ImageLayout::eTransferDstOptimal, std::span{&upload_region, 1}))
    return blocked("record upload");
  const auto to_src = toTransferSrc(*source);
  if (!recordBarriers(device, *command, BarrierDescription{.images = std::span{&to_src, 1}}))
    return blocked("record source transition");

  // Identity blit (nearest): must be bit-exact. Halving blit (linear): 4x4 -> 2x2 samples at the
  // centre of each 2x2 block, so each texel is the block average (tolerance 1 for rounding).
  if (!check(bool(record(identity, vk::Filter::eNearest)), "identity blit records"))
    return blocked("record identity blit");
  const std::array<VkImageBlit2, 1> halve{blitTo(2)};
  if (!check(bool(recordBlitImage(device, *command, *source, vk::ImageLayout::eTransferSrcOptimal,
                                  *half, vk::ImageLayout::eTransferDstOptimal, halve,
                                  vk::Filter::eLinear)),
             "halving blit records"))
    return blocked("record halving blit");

  const std::array<VkImageMemoryBarrier2, 2> to_read{toTransferSrc(*same), toTransferSrc(*half)};
  if (!recordBarriers(device, *command, BarrierDescription{.images = to_read}))
    return blocked("record readback transitions");
  VkBufferImageCopy2 read_same = upload_region;
  VkBufferImageCopy2 read_half = upload_region;
  read_half.imageExtent = {2, 2, 1};
  if (!recordCopyImageToBuffer(device, *command, *same, vk::ImageLayout::eTransferSrcOptimal,
                               *readback_same, std::span{&read_same, 1}) ||
      !recordCopyImageToBuffer(device, *command, *half, vk::ImageLayout::eTransferSrcOptimal,
                               *readback_half, std::span{&read_half, 1}))
    return blocked("record readbacks");
  VkMemoryBarrier2 host_read{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  host_read.srcStageMask = transfer;
  host_read.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  host_read.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
  host_read.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
  if (!recordBarriers(device, *command, BarrierDescription{.memory = std::span{&host_read, 1}}))
    return blocked("record host barrier");
  if (!command->end())
    return blocked("end command buffer");

  const auto native_device = static_cast<VkDevice>(device.nativeHandle());
  NativeFence fence{native_device};
  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if (vkCreateFence(native_device, &fence_info, nullptr, &fence.fence) != VK_SUCCESS)
    return blocked("create submission fence");
  std::array<const CommandBuffer *, 1> commands{&*command};
  int domain = 0;
  CompletionDescription completion;
  completion.device = &device;
  completion.queue = queue;
  completion.requested = {&domain, 1};
  completion.effective = {&domain, 1};
  completion.condition = FenceCompletionCondition{vk::Fence{fence.fence}};
  SubmissionDescription submission;
  submission.command_buffers = commands;
  submission.fence = vk::Fence{fence.fence};
  submission.completion = completion;
  auto receipt = submit(device, queue, submission);
  if (!receipt)
    return blocked("native submission");
  const auto outcome = receipt->wait(std::numeric_limits<std::uint64_t>::max());
  if (!outcome || outcome->state != SubmissionCompletionState::completed)
    return blocked("native submission fence completion");

  auto mapped_same = readback_same->map();
  auto mapped_half = readback_half->map();
  if (!mapped_same || !mapped_half || !readback_same->invalidate() || !readback_half->invalidate())
    return blocked("map and invalidate readbacks");
  check(std::memcmp(*mapped_same, pixels.data(), pixels.size()) == 0,
        "identity nearest blit is bit-exact");
  const auto *half_bytes = static_cast<const std::uint8_t *>(*mapped_half);
  const auto *source_bytes = reinterpret_cast<const std::uint8_t *>(pixels.data());
  bool within_tolerance = true;
  for (std::size_t y = 0; y < 2; ++y)
    for (std::size_t x = 0; x < 2; ++x)
      for (std::size_t c = 0; c < 4; ++c) {
        int sum = 0;
        for (std::size_t dy = 0; dy < 2; ++dy)
          for (std::size_t dx = 0; dx < 2; ++dx)
            sum += source_bytes[((2 * y + dy) * 4 + 2 * x + dx) * 4 + c];
        const int expected = (sum + 2) / 4;
        const int actual = half_bytes[(y * 2 + x) * 4 + c];
        if (actual < expected - 1 || actual > expected + 1)
          within_tolerance = false;
      }
  check(within_tolerance, "linear 4x4 to 2x2 blit equals the 2x2 block average (tolerance 1)");
  if (!readback_same->unmap() || !readback_half->unmap())
    return blocked("unmap readbacks");

  check(blit_calls == 2, "exactly one native blit per accepted call");
  check(implicit_idle_calls == 0, "record and submit have no hidden device idle");
  if (failures == 0)
    std::puts("graphics.blit_image: headless-blit=PASS");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int run() {
  auto caps = queryInstanceCapabilities();
  if (!caps)
    return blocked("instance capabilities");
  InstanceDescription instance_desc;
  instance_desc.api_version = VK_API_VERSION_1_3;
  auto instance_plan = resolveInstance(instance_desc, *caps);
  if (!instance_plan)
    return blocked("Vulkan 1.3 instance");
  auto instance = createInstance(*instance_plan);
  if (!instance)
    return blocked("instance creation");
  auto candidates = queryPhysicalDevices(*instance);
  if (!candidates)
    return blocked("physical device enumeration");
  for (const auto &candidate : *candidates) {
    const auto &families = candidate.capabilities().queue_families;
    for (std::size_t i = 0; i < families.size(); ++i) {
      if (families[i].queueCount == 0 || !(families[i].queueFlags & vk::QueueFlagBits::eGraphics))
        continue;
      DeviceDescription desc;
      desc.required_features_13.synchronization2 = VK_TRUE;
      DeviceQueueRequest request;
      request.caller_id = "blit";
      request.required_flags = vk::QueueFlagBits::eGraphics;
      request.allowed_family_indices = {i};
      desc.queue_requests.push_back(request);
      auto plan = resolveDevice(candidate, desc);
      if (!plan)
        continue;
      auto device = createDevice(*instance, *plan);
      if (!device)
        return blocked("logical Device creation");
      return exercise(*instance, candidate, *device, device->queue("blit"));
    }
  }
  return blocked("no graphics/synchronization2 Vulkan Device");
}
} // namespace

int main() { return run(); }
