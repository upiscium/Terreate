#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>

#include <terreate/graphics/buffer.hpp>

// Observe the real VMA boundary. Successful creation and every destruction
// always reach VMA; only explicit native error results may be injected.
namespace {
struct NativeOwner {
  VmaAllocator allocator = VK_NULL_HANDLE;
  VkBuffer buffer = VK_NULL_HANDLE;
  VmaAllocation allocation = VK_NULL_HANDLE;
};
std::array<NativeOwner, 16> live_owners{};
unsigned creation_calls = 0;
unsigned destruction_calls = 0;
bool ownership_violation = false;
bool prerequisite_blocked = false;
bool assertion_failed = false;
std::optional<VkResult> injected_failure;
// Host access calls: counted, their arguments recorded, and an explicit native error result may be
// injected (never success). Everything else reaches VMA unchanged.
unsigned map_calls = 0;
unsigned flush_calls = 0;
unsigned invalidate_calls = 0;
std::optional<VkResult> injected_map_failure;
std::optional<VkResult> injected_flush_failure;
std::optional<VkResult> injected_invalidate_failure;
VkDeviceSize last_flush_offset = 0;
VkDeviceSize last_flush_size = 0;
VkDeviceSize last_invalidate_offset = 0;
VkDeviceSize last_invalidate_size = 0;
VkBufferCreateInfo observed_buffer_info{};
VmaAllocationCreateInfo observed_allocation_info{};
} // namespace

// GNU ld's --wrap protocol requires these reserved spellings.
// NOLINTBEGIN(bugprone-reserved-identifier)
extern "C" VkResult __real_vmaCreateBuffer(VmaAllocator, const VkBufferCreateInfo *,
                                           const VmaAllocationCreateInfo *, VkBuffer *,
                                           VmaAllocation *, VmaAllocationInfo *);
extern "C" void __real_vmaDestroyBuffer(VmaAllocator, VkBuffer, VmaAllocation);
extern "C" VkResult __real_vmaMapMemory(VmaAllocator, VmaAllocation, void **);
extern "C" VkResult __real_vmaFlushAllocation(VmaAllocator, VmaAllocation, VkDeviceSize,
                                              VkDeviceSize);
extern "C" VkResult __real_vmaInvalidateAllocation(VmaAllocator, VmaAllocation, VkDeviceSize,
                                                   VkDeviceSize);

extern "C" VkResult __wrap_vmaMapMemory(VmaAllocator allocator, VmaAllocation allocation,
                                        void **data) {
  ++map_calls;
  if (injected_map_failure) {
    const auto result = *injected_map_failure;
    injected_map_failure.reset();
    *data = nullptr;
    return result;
  }
  return __real_vmaMapMemory(allocator, allocation, data);
}

extern "C" VkResult __wrap_vmaFlushAllocation(VmaAllocator allocator, VmaAllocation allocation,
                                              VkDeviceSize offset, VkDeviceSize size) {
  ++flush_calls;
  last_flush_offset = offset;
  last_flush_size = size;
  if (injected_flush_failure) {
    const auto result = *injected_flush_failure;
    injected_flush_failure.reset();
    return result;
  }
  return __real_vmaFlushAllocation(allocator, allocation, offset, size);
}

extern "C" VkResult __wrap_vmaInvalidateAllocation(VmaAllocator allocator, VmaAllocation allocation,
                                                   VkDeviceSize offset, VkDeviceSize size) {
  ++invalidate_calls;
  last_invalidate_offset = offset;
  last_invalidate_size = size;
  if (injected_invalidate_failure) {
    const auto result = *injected_invalidate_failure;
    injected_invalidate_failure.reset();
    return result;
  }
  return __real_vmaInvalidateAllocation(allocator, allocation, offset, size);
}

extern "C" VkResult __wrap_vmaCreateBuffer(VmaAllocator allocator,
                                           const VkBufferCreateInfo *buffer_info,
                                           const VmaAllocationCreateInfo *allocation_info,
                                           VkBuffer *buffer, VmaAllocation *allocation,
                                           VmaAllocationInfo *info) {
  ++creation_calls;
  observed_buffer_info = *buffer_info;
  observed_allocation_info = *allocation_info;
  if (injected_failure) {
    const auto result = injected_failure.value_or(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    injected_failure.reset();
    *buffer = VK_NULL_HANDLE;
    *allocation = VK_NULL_HANDLE;
    return result;
  }
  const auto result =
      __real_vmaCreateBuffer(allocator, buffer_info, allocation_info, buffer, allocation, info);
  if (result == VK_SUCCESS) {
    for (auto &owner : live_owners) {
      if (owner.buffer == VK_NULL_HANDLE) {
        owner = {allocator, *buffer, *allocation};
        return result;
      }
    }
    ownership_violation = true;
  }
  return result;
}

extern "C" void __wrap_vmaDestroyBuffer(VmaAllocator allocator, VkBuffer buffer,
                                        VmaAllocation allocation) {
  if (buffer != VK_NULL_HANDLE || allocation != VK_NULL_HANDLE) {
    ++destruction_calls;
    bool found = false;
    for (auto &owner : live_owners) {
      if (owner.buffer == buffer && owner.allocation == allocation &&
          owner.allocator == allocator && buffer != VK_NULL_HANDLE) {
        owner = {};
        found = true;
        break;
      }
    }
    ownership_violation |= !found;
  }
  __real_vmaDestroyBuffer(allocator, buffer, allocation);
}
// NOLINTEND(bugprone-reserved-identifier)

namespace {
using namespace terreate::graphics;

static_assert(!std::copy_constructible<Buffer>);
static_assert(!std::is_copy_assignable_v<Buffer>);
static_assert(std::movable<Buffer>);
static_assert(std::is_nothrow_move_constructible_v<Buffer>);
static_assert(std::is_nothrow_move_assignable_v<Buffer>);
static_assert(noexcept(std::declval<const Buffer &>().nativeDevice()));
static_assert(
    noexcept(std::declval<const Buffer &>().correlatedWith(std::declval<const Device &>())));

[[nodiscard]] bool check(bool condition, const char *message) {
  if (!condition) {
    assertion_failed = true;
    std::fprintf(stderr, "graphics.buffer: assertion=FAIL: %s\n", message);
  }
  return condition;
}

[[nodiscard]] bool blocked(const char *message) {
  prerequisite_blocked = true;
  std::fprintf(stderr, "graphics.buffer: validation=BLOCKED: %s\n", message);
  return false;
}

[[nodiscard]] bool blocked(const char *message, const terreate::Error &error) {
  std::fprintf(stderr, "graphics.buffer: prerequisite error category=%s code=%d\n",
               error.code().category().name(), error.code().value());
  return blocked(message);
}

enum class TestOutcome : std::uint8_t { pass, fail, blocked };

[[nodiscard]] TestOutcome classifyOutcome(bool passed, bool blocked_setup,
                                          bool failed_assertion) noexcept {
  if (passed)
    return TestOutcome::pass;
  if (failed_assertion || !blocked_setup)
    return TestOutcome::fail;
  return TestOutcome::blocked;
}

[[nodiscard]] bool test_buffers(const Instance &instance, const PhysicalDeviceCandidate &candidate,
                                Device &device, const DevicePlan &device_plan,
                                Allocator &allocator) {
  bool passed = true;
  BufferDescription request;
  request.size = 256;
  request.usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst;
  request.allocation.usage = VMA_MEMORY_USAGE_AUTO;
  request.allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
  request.allocation.required_flags = vk::MemoryPropertyFlagBits::eHostVisible;

  const auto before_rejection = creation_calls;
  auto invalid_request = request;
  invalid_request.size = 0;
  passed &= check(!createBuffer(allocator, invalid_request), "zero size accepted");
  invalid_request = request;
  invalid_request.usage = {};
  passed &= check(!createBuffer(allocator, invalid_request), "empty usage accepted");
  passed &=
      check(creation_calls == before_rejection, "invalid descriptions reached native creation");

  // Native failures are injected at the external VMA boundary, never success.
  for (const auto result : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
    injected_failure = result;
    const auto before_destroy = destruction_calls;
    const auto failed = createBuffer(allocator, request);
    const auto code = vk::make_error_code(static_cast<vk::Result>(result));
    passed &= check(!failed && failed.error().code() == code &&
                        failed.error().code().value() == static_cast<int>(result) &&
                        failed.error().code().category() == code.category(),
                    "production creation lost structured native VkResult");
    passed &= check(!injected_failure && destruction_calls == before_destroy,
                    "failed creation destroyed a nonexistent owner");
    injected_failure.reset();
  }

  VmaTotalStatistics baseline{};
  vmaCalculateStatistics(allocator.nativeHandle(), &baseline);
  const auto before_destroy = destruction_calls;
  {
    auto first = createBuffer(allocator, request);
    auto second = createBuffer(allocator, request);
    if (!first || !second) {
      return check(false, "subject Buffer creation failed after Vulkan prerequisites");
    }
    passed &= check(first->valid() && second->valid() && first->nativeHandle() != vk::Buffer{} &&
                        first->nativeHandle() != second->nativeHandle(),
                    "explicit creation did not produce distinct native owners");
    passed &= check(first->nativeDevice() == device.nativeHandle() &&
                        second->nativeDevice() == device.nativeHandle() &&
                        first->correlatedWith(device) && second->correlatedWith(device),
                    "Buffer native provenance differs from owning logical Device");
    const auto *configuration = first->configuration();
    if (!check(configuration != nullptr, "live Buffer has no configuration")) {
      return false;
    }
    passed &=
        check(configuration->requested.size == request.size &&
                  configuration->requested.usage == request.usage &&
                  configuration->size == request.size && configuration->usage == request.usage,
              "requested/effective size or usage differs");
    passed &=
        check(observed_buffer_info.size == request.size &&
                  observed_buffer_info.usage == static_cast<VkBufferUsageFlags>(request.usage) &&
                  observed_allocation_info.usage == request.allocation.usage &&
                  observed_allocation_info.flags == request.allocation.flags &&
                  observed_allocation_info.requiredFlags ==
                      static_cast<VkMemoryPropertyFlags>(request.allocation.required_flags),
              "native creation changed requested allocation policy");
    request.size = 128;
    passed &= check(configuration->requested.size == 256 && configuration->size == 256,
                    "configuration borrowed mutable caller description");
    request.size = 256;

    const auto allocation = first->nativeAllocation();
    VmaAllocationInfo native_info{};
    vmaGetAllocationInfo(allocator.nativeHandle(), allocation, &native_info);
    VkMemoryPropertyFlags properties = 0;
    vmaGetAllocationMemoryProperties(allocator.nativeHandle(), allocation, &properties);
    passed &= check(allocation != VK_NULL_HANDLE && native_info.deviceMemory != VK_NULL_HANDLE &&
                        native_info.size >= request.size &&
                        (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0,
                    "borrowed allocation/memory observations are invalid");
    const auto observed = first->allocationInfo();
    passed &= check(observed && observed->native.deviceMemory == native_info.deviceMemory &&
                        observed->native.offset == native_info.offset &&
                        observed->native.size == native_info.size &&
                        observed->memory_properties == vk::MemoryPropertyFlags{properties},
                    "borrowed allocation information differs from native VMA memory");
    VmaTotalStatistics live{};
    vmaCalculateStatistics(allocator.nativeHandle(), &live);
    passed &= check(live.total.statistics.allocationCount ==
                        baseline.total.statistics.allocationCount + 2,
                    "two Buffer owners did not own two live allocations");

    // A mapping is a borrowed CPU view, not an upload or GPU synchronization.
    // All accesses below happen while the owner and every parent remain live.
    auto mapping = first->map();
    if (!mapping) {
      return check(false, "subject Buffer host-visible mapping failed after creation");
    }
    auto *bytes = static_cast<unsigned char *>(*mapping);
    if (!check(bytes != nullptr, "successful map returned null")) {
      return false;
    }
    for (std::size_t index = 0; index < 256; ++index) {
      bytes[index] = static_cast<unsigned char>(index ^ 0xA5U);
    }
    passed &= check(first->flush(3, 17).has_value(), "unaligned allocation-relative flush failed");
    passed &= check(first->flush().has_value(), "whole allocation flush failed");
    passed &= check(first->invalidate(3, 17).has_value(),
                    "unaligned allocation-relative invalidate failed");
    passed &= check(first->invalidate().has_value(), "whole allocation invalidate failed");
    for (std::size_t index = 0; index < 256; ++index) {
      passed &= check(bytes[index] == static_cast<unsigned char>(index ^ 0xA5U),
                      "genuine mapped read/write round trip differs");
    }
    passed &= check(!first->flush(257, 1) && !first->invalidate(257, 1) && !first->flush(255, 2) &&
                        !first->invalidate(255, 2) &&
                        !first->flush(3, std::numeric_limits<vk::DeviceSize>::max() - 1) &&
                        !first->invalidate(3, std::numeric_limits<vk::DeviceSize>::max() - 1),
                    "out-of-bounds/overflowing mapped range accepted");
    passed &= check(first->unmap().has_value(), "explicit unmap failed");
    // bytes is expired now and is never read again, including after moves.
    passed &= check(!first->unmap(), "unmap without a mapping accepted");
    auto remapping = first->map();
    if (!check(remapping.has_value(), "remap after explicit unmap failed")) {
      return false;
    }
    passed &= check(static_cast<unsigned char *>(*remapping)[42] ==
                        static_cast<unsigned char>(42U ^ 0xA5U),
                    "remap did not retain CPU data");

    // Transfer CPU ownership while mapped. Do not reuse the borrowed remapping
    // view after the move; the new owner must be able to release that mapping.
    const auto handle = first->nativeHandle();
    Buffer moved = std::move(*first);
    passed &= check(!first->valid() && first->nativeHandle() == vk::Buffer{} &&
                        first->nativeAllocation() == VK_NULL_HANDLE &&
                        first->nativeDevice() == vk::Device{} && !first->correlatedWith(device) &&
                        first->configuration() == nullptr && moved.nativeHandle() == handle &&
                        moved.correlatedWith(device) && moved.nativeAllocation() == allocation &&
                        destruction_calls == before_destroy,
                    "move construction duplicated/destroyed coupled ownership");
    passed &= check(moved.unmap().has_value(), "mapped ownership did not follow move construction");
    passed &= check(!first->map() && !first->unmap() && !first->flush() && !first->invalidate(),
                    "moved-from operations did not return errors");
    *second = std::move(moved);
    // Moved-from observations/operations are explicitly part of the contract.
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    passed &= check(!moved.valid() && moved.nativeDevice() == vk::Device{} &&
                        !moved.correlatedWith(device) && second->nativeHandle() == handle &&
                        second->nativeAllocation() == allocation &&
                        second->correlatedWith(device) && destruction_calls == before_destroy + 1,
                    "move assignment failed to destroy only the displaced owner");
  }
  VmaTotalStatistics after{};
  vmaCalculateStatistics(allocator.nativeHandle(), &after);
  passed &= check(
      !ownership_violation && destruction_calls == before_destroy + 2 &&
          after.total.statistics.allocationCount == baseline.total.statistics.allocationCount &&
          after.total.statistics.allocationBytes == baseline.total.statistics.allocationBytes,
      "exactly-once destruction did not restore live allocation statistics");

  // Some UMA devices expose only host-visible types. Such a topology cannot
  // exercise this optional negative branch; it is reported, never fabricated.
  bool tested_non_host_visible = false;
  const auto types = allocator.memoryTypes();
  for (std::size_t index = 0; index < types.size(); ++index) {
    if (static_cast<bool>(types[index].propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible)) {
      continue;
    }
    auto device_request = request;
    device_request.allocation.flags = 0;
    device_request.allocation.required_flags = vk::MemoryPropertyFlags{};
    device_request.allocation.memory_type_bits = std::uint32_t{1} << index;
    auto device_buffer = createBuffer(allocator, device_request);
    if (!device_buffer) {
      continue; // A physical type need not be compatible with this buffer.
    }
    tested_non_host_visible = true;
    passed &= check(!device_buffer->map() && !device_buffer->flush() &&
                        !device_buffer->invalidate() && !device_buffer->unmap(),
                    "non-host-visible allocation accepted host access");
    break;
  }
  if (!tested_non_host_visible) {
    std::puts("graphics.buffer: non-host-visible=UNAVAILABLE (optional memory topology)");
  }
  passed &= check(!ownership_violation, "native Buffer/allocation ownership pair mismatch");
  // Distinct VMA allocators can share one logical Device. Conversely, another
  // logical Device created from the same physical GPU must not correlate.
  const auto before_provenance_destroy = destruction_calls;
  {
    auto sibling_allocator = createAllocator(instance, candidate, device);
    if (!sibling_allocator) {
      return blocked("sibling Allocator unavailable for Device provenance",
                     sibling_allocator.error());
    }
    auto primary = createBuffer(allocator, request);
    auto sibling = createBuffer(*sibling_allocator, request);
    if (!check(primary.has_value() && sibling.has_value(),
               "Buffer creation across same-Device allocators failed")) {
      return false;
    }
    VmaAllocatorInfo primary_origin{};
    VmaAllocatorInfo sibling_origin{};
    vmaGetAllocatorInfo(allocator.nativeHandle(), &primary_origin);
    vmaGetAllocatorInfo(sibling_allocator->nativeHandle(), &sibling_origin);
    passed &= check(primary->nativeAllocator() != sibling->nativeAllocator() &&
                        primary_origin.device == sibling_origin.device &&
                        primary->nativeDevice() == device.nativeHandle() &&
                        sibling->nativeDevice() == device.nativeHandle() &&
                        primary->correlatedWith(device) && sibling->correlatedWith(device),
                    "same-Device provenance was mistaken for allocator identity");

    const auto native_device = device.nativeHandle();
    Device moved_device = std::move(device);
    // A wrapper move preserves the native Device used by live VMA children.
    // Intentionally test the moved-from Device contract.
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    passed &= check(
        !device.valid() && !primary->correlatedWith(device) && !sibling->correlatedWith(device) &&
            moved_device.nativeHandle() == native_device && primary->correlatedWith(moved_device) &&
            sibling->correlatedWith(moved_device),
        "Device wrapper move changed native Buffer provenance");
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    device = std::move(moved_device);
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    passed &= check(!moved_device.valid() && primary->correlatedWith(device) &&
                        sibling->correlatedWith(device),
                    "Device wrapper move-back did not preserve Buffer correlation");

    auto foreign_device = createDevice(instance, device_plan);
    if (!foreign_device) {
      return blocked("second logical Device unavailable for Device provenance",
                     foreign_device.error());
    }
    passed &= check(foreign_device->nativeHandle() != device.nativeHandle(),
                    "same-physical-GPU logical Devices unexpectedly share a handle");
    auto foreign_allocator = createAllocator(instance, candidate, *foreign_device);
    if (!foreign_allocator) {
      return blocked("foreign Allocator unavailable for Device provenance",
                     foreign_allocator.error());
    }
    auto foreign = createBuffer(*foreign_allocator, request);
    if (!check(foreign.has_value(), "foreign logical Device Buffer creation failed")) {
      return false;
    }
    passed &=
        check(foreign->nativeDevice() == foreign_device->nativeHandle() &&
                  foreign->correlatedWith(*foreign_device) && !foreign->correlatedWith(device) &&
                  !primary->correlatedWith(*foreign_device) &&
                  !sibling->correlatedWith(*foreign_device) &&
                  primary->nativeDevice() != foreign->nativeDevice(),
              "cross-Device provenance was not rejected");
  }
  passed &= check(!ownership_violation && destruction_calls == before_provenance_destroy + 3,
                  "provenance fixture lost or double-destroyed Buffer owners");
  // Moving a parent is only exercised after every child and mapping is gone.
  // A borrowed, moved-from allocator must be rejected before reaching VMA.
  Allocator moved_allocator = std::move(allocator);
  const auto before_invalid_parent = creation_calls;
  // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  passed &= check(!createBuffer(allocator, request) && creation_calls == before_invalid_parent,
                  "moved-from Allocator accepted Buffer creation");
  allocator = std::move(moved_allocator);
  return passed;
}

// Error propagation and unchanged wrapper state for the native host access calls (#379). The
// error is injected at the VMA boundary; the Buffer must return the native VkResult as a
// structured code and keep its map state exactly as it was.
[[nodiscard]] bool sameNativeError(const terreate::Error &error, VkResult result) {
  const auto code = vk::make_error_code(static_cast<vk::Result>(result));
  return error.code() == code && error.code().value() == static_cast<int>(result) &&
         error.code().category() == code.category();
}

[[nodiscard]] bool test_native_failure_paths(Allocator &allocator) {
  bool passed = true;
  BufferDescription request;
  request.size = 256;
  request.usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst;
  request.allocation.usage = VMA_MEMORY_USAGE_AUTO;
  request.allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
  request.allocation.required_flags = vk::MemoryPropertyFlagBits::eHostVisible;
  auto buffer = createBuffer(allocator, request);
  if (!check(buffer.has_value(), "failure-path Buffer creation failed"))
    return false;

  // vmaMapMemory: the VkResult is preserved and the Buffer stays unmapped and usable.
  for (const auto result : {VK_ERROR_MEMORY_MAP_FAILED, VK_ERROR_OUT_OF_HOST_MEMORY}) {
    const auto before = map_calls;
    injected_map_failure = result;
    const auto failed = buffer->map();
    passed &= check(!failed && sameNativeError(failed.error(), result) && map_calls == before + 1,
                    "map lost the native VkResult");
    passed &= check(!buffer->mapped() && buffer->mappedData() == nullptr,
                    "a failed map changed the mapped state");
    passed &= check(!buffer->unmap() && !buffer->flush() && !buffer->invalidate(),
                    "a failed map left the Buffer in a mapped-like state");
  }
  auto mapping = buffer->map();
  if (!check(mapping.has_value() && buffer->mapped(), "map after injected failures failed"))
    return false;
  void *const view = buffer->mappedData();

  // vmaFlushAllocation / vmaInvalidateAllocation: the VkResult is preserved, the mapping and its
  // address are untouched, and the next call works.
  for (const auto result : {VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_HOST_MEMORY}) {
    auto before = flush_calls;
    injected_flush_failure = result;
    const auto flush_failed = buffer->flush(8, 16);
    passed &=
        check(!flush_failed && sameNativeError(flush_failed.error(), result) &&
                  flush_calls == before + 1 && last_flush_offset == 8 && last_flush_size == 16,
              "flush lost the native VkResult or changed the range");
    passed &= check(buffer->mapped() && buffer->mappedData() == view,
                    "a failed flush changed the mapped state");
    before = invalidate_calls;
    injected_invalidate_failure = result;
    const auto invalidate_failed = buffer->invalidate(8, 16);
    passed &= check(!invalidate_failed && sameNativeError(invalidate_failed.error(), result) &&
                        invalidate_calls == before + 1 && last_invalidate_offset == 8 &&
                        last_invalidate_size == 16,
                    "invalidate lost the native VkResult or changed the range");
    passed &= check(buffer->mapped() && buffer->mappedData() == view,
                    "a failed invalidate changed the mapped state");
  }
  passed &= check(buffer->flush(8, 16).has_value() && buffer->invalidate(8, 16).has_value(),
                  "cache maintenance did not work after injected failures");

  // Rejected ranges never reach VMA, and accepted ranges reach it exactly as given
  // (allocation-relative; VMA aligns them to nonCoherentAtomSize itself).
  const auto flushes = flush_calls;
  const auto invalidates = invalidate_calls;
  passed &= check(!buffer->flush(0, 0) && !buffer->invalidate(0, 0) && !buffer->flush(256, 1) &&
                      !buffer->invalidate(256, 1) && !buffer->flush(1, 256) &&
                      !buffer->invalidate(1, 256) &&
                      !buffer->flush(0, std::numeric_limits<vk::DeviceSize>::max() - 1) &&
                      !buffer->invalidate(0, std::numeric_limits<vk::DeviceSize>::max() - 1) &&
                      !buffer->flush(std::numeric_limits<vk::DeviceSize>::max(), 1) &&
                      !buffer->invalidate(std::numeric_limits<vk::DeviceSize>::max(), 1),
                  "an empty, out-of-bounds or overflowing range was accepted");
  passed &= check(flush_calls == flushes && invalidate_calls == invalidates,
                  "a rejected range reached native cache maintenance");
  struct Range {
    vk::DeviceSize offset;
    vk::DeviceSize size;
    vk::DeviceSize expected_size;
  };
  for (const auto &range : {Range{0, 1, 1}, Range{3, 17, 17}, Range{255, 1, 1}, Range{0, 256, 256},
                            Range{0, VK_WHOLE_SIZE, 256}, Range{10, VK_WHOLE_SIZE, 246}}) {
    passed &= check(buffer->flush(range.offset, range.size).has_value() &&
                        last_flush_offset == range.offset && last_flush_size == range.expected_size,
                    "flush range was not forwarded as given");
    passed &= check(buffer->invalidate(range.offset, range.size).has_value() &&
                        last_invalidate_offset == range.offset &&
                        last_invalidate_size == range.expected_size,
                    "invalidate range was not forwarded as given");
  }
  passed &= check(buffer->unmap().has_value() && !buffer->mapped(), "unmap after failure paths");
  return passed;
}

// The first host-visible, NON-coherent memory type that can hold a Buffer is selected explicitly
// and exercised; its index and properties are logged. A device without such a type is reported as
// UNAVAILABLE and nothing is claimed (#379).
[[nodiscard]] bool test_non_coherent(const PhysicalDeviceCandidate &candidate,
                                     Allocator &allocator) {
  bool passed = true;
  const auto types = allocator.memoryTypes();
  std::size_t host_visible = 0;
  std::size_t non_coherent = 0;
  for (const auto &type : types) {
    const bool visible =
        static_cast<bool>(type.propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible);
    host_visible += visible ? 1U : 0U;
    non_coherent +=
        (visible && !(type.propertyFlags & vk::MemoryPropertyFlagBits::eHostCoherent)) ? 1U : 0U;
  }
  const auto &capabilities = candidate.capabilities();
  std::printf("graphics.buffer: environment device=\"%s\" memory-types=%zu host-visible=%zu "
              "non-coherent-host-visible=%zu nonCoherentAtomSize=%llu\n",
              capabilities.properties.deviceName.data(), types.size(), host_visible, non_coherent,
              static_cast<unsigned long long>(capabilities.properties.limits.nonCoherentAtomSize));

  for (std::size_t index = 0; index < types.size(); ++index) {
    const auto properties = types[index].propertyFlags;
    if (!(properties & vk::MemoryPropertyFlagBits::eHostVisible) ||
        (properties & vk::MemoryPropertyFlagBits::eHostCoherent))
      continue;
    BufferDescription request;
    request.size = 256;
    request.usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst;
    request.allocation.usage = VMA_MEMORY_USAGE_AUTO;
    request.allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
    request.allocation.required_flags = vk::MemoryPropertyFlagBits::eHostVisible;
    request.allocation.memory_type_bits = std::uint32_t{1} << index;
    auto buffer = createBuffer(allocator, request);
    if (!buffer)
      continue; // A physical type need not be compatible with this buffer.
    const auto observed = buffer->allocationInfo();
    if (!check(observed.has_value() &&
                   (observed->memory_properties & vk::MemoryPropertyFlagBits::eHostVisible) &&
                   !(observed->memory_properties & vk::MemoryPropertyFlagBits::eHostCoherent),
               "the selected memory type is not host-visible and non-coherent"))
      return false;
    std::printf("graphics.buffer: non-coherent=EXERCISED memory-type=%zu properties=\"%s\"\n",
                index, vk::to_string(observed->memory_properties).c_str());
    auto mapping = buffer->map();
    if (!check(mapping.has_value(), "mapping the non-coherent allocation failed"))
      return false;
    auto *bytes = static_cast<unsigned char *>(*mapping);
    for (std::size_t i = 0; i < 256; ++i)
      bytes[i] = static_cast<unsigned char>(i ^ 0x5AU);
    // Unaligned and boundary ranges: forwarded as given; VMA rounds them to nonCoherentAtomSize.
    passed &=
        check(buffer->flush(3, 17).has_value() && last_flush_offset == 3 && last_flush_size == 17 &&
                  buffer->flush(255, 1).has_value() && last_flush_offset == 255 &&
                  last_flush_size == 1 && buffer->flush().has_value() && last_flush_size == 256,
              "non-coherent flush ranges failed or were changed");
    passed &= check(buffer->invalidate(3, 17).has_value() && last_invalidate_offset == 3 &&
                        last_invalidate_size == 17 && buffer->invalidate(255, 1).has_value() &&
                        last_invalidate_offset == 255 && last_invalidate_size == 1 &&
                        buffer->invalidate().has_value() && last_invalidate_size == 256,
                    "non-coherent invalidate ranges failed or were changed");
    const auto flushes = flush_calls;
    const auto invalidates = invalidate_calls;
    passed &= check(!buffer->flush(256, 1) && !buffer->invalidate(256, 1) && !buffer->flush(0, 0) &&
                        !buffer->invalidate(0, 0) && flush_calls == flushes &&
                        invalidate_calls == invalidates,
                    "non-coherent boundary violations reached native cache maintenance");
    // The CPU view survives the maintenance calls (this is not a GPU synchronization claim).
    for (std::size_t i = 0; i < 256; ++i)
      passed &= check(bytes[i] == static_cast<unsigned char>(i ^ 0x5AU),
                      "non-coherent mapped data changed");
    passed &= check(buffer->unmap().has_value(), "unmap of the non-coherent allocation failed");
    return passed;
  }
  std::printf("graphics.buffer: non-coherent=UNAVAILABLE (no host-visible, non-coherent memory "
              "type could hold a Buffer on this device; nothing is claimed)\n");
  return passed;
}

[[nodiscard]] bool test_headless() {
  const auto capabilities = queryInstanceCapabilities();
  if (!capabilities) {
    return blocked("Vulkan loader capabilities unavailable");
  }
  InstanceDescription description;
  description.api_version = VK_API_VERSION_1_0;
  const auto plan = resolveInstance(description, *capabilities);
  if (!plan) {
    return blocked("headless Instance resolution unavailable");
  }
  auto instance = createInstance(*plan);
  if (!instance) {
    return blocked("headless Instance creation unavailable");
  }
  const auto inventory = queryPhysicalDevices(*instance);
  if (!inventory || inventory->empty()) {
    return blocked("no physical device for genuine native coverage");
  }
  // Prefer a physical device with host-visible memory rather than assuming
  // discrete, unified, coherent, or non-coherent memory topology.
  for (const auto &candidate : *inventory) {
    const auto &memory = candidate.capabilities().memory_properties;
    bool host_visible = false;
    for (std::uint32_t index = 0; index < memory.memoryTypeCount; ++index) {
      host_visible |= static_cast<bool>(memory.memoryTypes[index].propertyFlags &
                                        vk::MemoryPropertyFlagBits::eHostVisible);
    }
    if (!host_visible) {
      continue;
    }
    DeviceDescription device_description;
    const auto &families = candidate.capabilities().queue_families;
    for (std::size_t index = 0; index < families.size(); ++index) {
      const auto flags =
          families[index].queueFlags & (vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute |
                                        vk::QueueFlagBits::eTransfer);
      if (families[index].queueCount != 0 && static_cast<bool>(flags)) {
        DeviceQueueRequest queue;
        queue.caller_id = "buffer-test";
        queue.required_flags = flags;
        queue.allowed_family_indices = {index};
        device_description.queue_requests.push_back(std::move(queue));
        break;
      }
    }
    if (device_description.queue_requests.empty()) {
      continue;
    }
    const auto device_plan = resolveDevice(candidate, device_description);
    if (!device_plan) {
      continue;
    }
    auto device = createDevice(*instance, *device_plan);
    if (!device) {
      continue;
    }
    auto allocator = createAllocator(*instance, candidate, *device);
    if (!allocator) {
      continue;
    }
    // No commands are submitted. Every mapping and Buffer is released inside
    // the callee before Allocator, Device, inventory and Instance die here.
    // A CPU move/destructor cannot establish completion of application GPU use;
    // callers must establish that separately. No waitIdle/retirement is needed.
    const bool buffers = test_buffers(*instance, candidate, *device, *device_plan, *allocator);
    const bool failures = test_native_failure_paths(*allocator);
    const bool coherency = test_non_coherent(candidate, *allocator);
    return buffers && failures && coherency;
  }
  return blocked("no usable device with essential host-visible memory");
}
} // namespace

int main() {
  // Deterministic classification matrix, including failure-before-blockage.
  // This runs even when Vulkan prerequisites are unavailable.
  const bool classification_ok =
      check(classifyOutcome(true, false, false) == TestOutcome::pass &&
                classifyOutcome(false, true, false) == TestOutcome::blocked &&
                classifyOutcome(false, false, true) == TestOutcome::fail &&
                classifyOutcome(false, true, true) == TestOutcome::fail,
            "FAIL/BLOCKED outcome precedence is incorrect");
  const bool native_passed = test_headless();
  const bool passed = classification_ok && native_passed;
  switch (classifyOutcome(passed, prerequisite_blocked, assertion_failed)) {
  case TestOutcome::pass:
    std::puts("graphics.buffer: headless-buffer=PASS");
    break;
  case TestOutcome::blocked:
    std::fputs("graphics.buffer: headless-buffer=BLOCKED; prerequisite unavailable\n", stderr);
    break;
  case TestOutcome::fail:
    std::fputs("graphics.buffer: headless-buffer=FAIL; assertion=FAIL\n", stderr);
    break;
  }
  return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
