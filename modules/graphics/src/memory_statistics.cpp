#include <terreate/graphics/memory_statistics.hpp>

#include <algorithm>
#include <limits>

namespace terreate::graphics {
namespace {
MemoryAllocationStatistics convert(const VmaStatistics &native) {
  return {native.blockCount, native.allocationCount, native.blockBytes, native.allocationBytes};
}
MemoryDetailedStatistics convert(const VmaDetailedStatistics &native) {
  MemoryDetailedStatistics out;
  out.statistics = convert(native.statistics);
  out.unused_range_count = native.unusedRangeCount;
  if (native.statistics.allocationCount != 0) {
    out.allocation_size_min = native.allocationSizeMin;
    out.allocation_size_max = native.allocationSizeMax;
  }
  if (native.unusedRangeCount != 0) {
    out.unused_range_size_min = native.unusedRangeSizeMin;
    out.unused_range_size_max = native.unusedRangeSizeMax;
  }
  return out;
}
} // namespace

auto queryMemoryBudgets(const Allocator &allocator, const MeasurementIdentity &identity)
    -> terreate::Result<MemoryBudgets> {
  const auto native = allocator.budgets();
  if (!native)
    return std::unexpected(native.error());
  const auto heaps = allocator.memoryHeaps();
  MemoryBudgets out;
  out.identity = identity;
  out.source = native->memory_budget_enabled ? MemoryBudgetSource::memory_budget_extension
                                             : MemoryBudgetSource::vma_estimate;
  const auto count = std::min<std::size_t>(native->heap_count, heaps.size());
  out.heaps.reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    const auto &budget = native->heaps[index];
    MemoryHeapBudget heap;
    heap.heap_index = static_cast<std::uint32_t>(index);
    heap.heap_size = heaps[index].size;
    heap.heap_flags = heaps[index].flags;
    heap.statistics = convert(budget.statistics);
    heap.usage = budget.usage;
    heap.budget = budget.budget;
    out.heaps.push_back(heap);
  }
  return out;
}

auto queryMemoryStatistics(const Allocator &allocator, const MeasurementIdentity &identity)
    -> terreate::Result<MemoryStatistics> {
  const auto native = allocator.statistics();
  if (!native)
    return std::unexpected(native.error());
  const auto heaps = allocator.memoryHeaps();
  const auto types = allocator.memoryTypes();
  MemoryStatistics out;
  out.identity = identity;
  out.total = convert(native->total);
  out.heaps.reserve(heaps.size());
  for (std::size_t index = 0; index < heaps.size() && index < VK_MAX_MEMORY_HEAPS; ++index)
    out.heaps.push_back({static_cast<std::uint32_t>(index), convert(native->memoryHeap[index])});
  out.types.reserve(types.size());
  for (std::size_t index = 0; index < types.size() && index < VK_MAX_MEMORY_TYPES; ++index)
    out.types.push_back({static_cast<std::uint32_t>(index), types[index].heapIndex,
                         types[index].propertyFlags, convert(native->memoryType[index])});
  return out;
}
} // namespace terreate::graphics
