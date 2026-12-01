#ifndef TERREATE_GRAPHICS_MEMORY_STATISTICS_HPP
#define TERREATE_GRAPHICS_MEMORY_STATISTICS_HPP

#include <cstdint>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/measurement.hpp>
#include <vulkan/vulkan.hpp>

namespace terreate::graphics {

/// Where `MemoryHeapBudget::usage` and `budget` came from.
enum class MemoryBudgetSource : std::uint8_t {
  /// VMA's own estimate (the Allocator was created without
  /// `VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT`): `usage` is the bytes of the
  /// device memory blocks VMA allocated and `budget` is 80% of the heap size.
  /// Neither is a driver or operating system figure.
  vma_estimate,
  /// Read from `VK_EXT_memory_budget` through VMA (the flag was part of the
  /// Allocator's effective flags, which requires the extension enabled on the
  /// Device). VMA refreshes the driver values after a number of allocation
  /// operations and extrapolates between refreshes, so they are an estimate of
  /// the current process, not a synchronized reading.
  memory_budget_extension,
};

/// The counters VMA keeps for allocations (`VmaStatistics`).
struct MemoryAllocationStatistics {
  std::uint32_t block_count = 0;
  std::uint32_t allocation_count = 0;
  /// Bytes of `VkDeviceMemory` blocks allocated from the driver.
  std::uint64_t block_bytes = 0;
  /// Bytes occupied by VMA allocations (at most `block_bytes`).
  std::uint64_t allocation_bytes = 0;
};

/// One Vulkan memory heap of the Allocator's physical device.
struct MemoryHeapBudget {
  std::uint32_t heap_index = 0;
  /// `VkMemoryHeap::size` and flags.
  std::uint64_t heap_size = 0;
  vk::MemoryHeapFlags heap_flags{};
  MemoryAllocationStatistics statistics{};
  /// Estimated bytes in use by the process in this heap. Usually at least
  /// `statistics.block_bytes` with the extension (other objects use memory too).
  std::uint64_t usage = 0;
  /// Estimated bytes the process may use; `budget - usage` is roughly what can
  /// still be allocated. Exceeding it is allowed by the API but discouraged.
  std::uint64_t budget = 0;
};

/// A value copied at call time. `identity` is the optional label passed by the
/// application.
struct MemoryBudgets {
  MeasurementIdentity identity{};
  MemoryBudgetSource source = MemoryBudgetSource::vma_estimate;
  /// One entry per heap, in heap index order.
  std::vector<MemoryHeapBudget> heaps{};
};

/// Statistics plus the allocation size ranges of `VmaDetailedStatistics`. When
/// `allocation_count == 0` the allocation size range is 0..0 (VMA's own sentinel,
/// the maximum value as minimum, is normalized away); likewise for unused ranges.
struct MemoryDetailedStatistics {
  MemoryAllocationStatistics statistics{};
  std::uint32_t unused_range_count = 0;
  std::uint64_t allocation_size_min = 0;
  std::uint64_t allocation_size_max = 0;
  std::uint64_t unused_range_size_min = 0;
  std::uint64_t unused_range_size_max = 0;
};

struct MemoryHeapStatistics {
  std::uint32_t heap_index = 0;
  MemoryDetailedStatistics detail{};
};

struct MemoryTypeStatistics {
  std::uint32_t type_index = 0;
  std::uint32_t heap_index = 0;
  vk::MemoryPropertyFlags property_flags{};
  MemoryDetailedStatistics detail{};
};

/// A value copied at call time: the totals and the breakdown per heap and per
/// memory type, in index order.
struct MemoryStatistics {
  MeasurementIdentity identity{};
  MemoryDetailedStatistics total{};
  std::vector<MemoryHeapStatistics> heaps{};
  std::vector<MemoryTypeStatistics> types{};
};

/// One `vmaGetHeapBudgets`, copied into a plain value. Cheap (no block walk).
/// Nothing is retained, polled or cached: the application calls it when it wants
/// a reading. A moved-from Allocator gives `AllocatorError::invalid_allocator`.
/// Like every Allocator observation, it is externally synchronized by the caller.
[[nodiscard]] auto queryMemoryBudgets(const Allocator &allocator,
                                      const MeasurementIdentity &identity = {})
    -> terreate::Result<MemoryBudgets>;

/// One `vmaCalculateStatistics`, copied into a plain value. Unlike the budgets
/// this walks every VMA block under VMA's lock, so its cost grows with the
/// number of allocations; call it at the moments you choose to measure, not per
/// frame by default. Same error and synchronization rules as `queryMemoryBudgets`.
[[nodiscard]] auto queryMemoryStatistics(const Allocator &allocator,
                                         const MeasurementIdentity &identity = {})
    -> terreate::Result<MemoryStatistics>;

} // namespace terreate::graphics

#endif // TERREATE_GRAPHICS_MEMORY_STATISTICS_HPP
