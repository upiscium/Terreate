#include <terreate/graphics/transient_allocator.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace terreate::graphics {
namespace {
class TransientAllocatorErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.graphics.transient_allocator"; }
  std::string message(int value) const override {
    switch (static_cast<TransientAllocatorError>(value)) {
    case TransientAllocatorError::invalid_parent:
      return "invalid or moved-from Allocator";
    case TransientAllocatorError::invalid_pool:
      return "invalid or moved-from transient pool";
    case TransientAllocatorError::invalid_description:
      return "invalid transient resource description";
    case TransientAllocatorError::lease_not_from_pool:
      return "lease was acquired from another pool";
    case TransientAllocatorError::already_released:
      return "lease is empty (already released or moved from)";
    case TransientAllocatorError::missing_completion:
      return "nonempty explicit receipt set required (use releaseUnused for no GPU use)";
    case TransientAllocatorError::invalid_completion:
      return "invalid borrowed submission completion";
    case TransientAllocatorError::device_mismatch:
      return "receipts must belong to one logical Device, the resource's Device";
    case TransientAllocatorError::budget_exceeded:
      return "creating a new resource would exceed the pool byte budget";
    case TransientAllocatorError::pending_resources:
      return "pool still has leased or parked resources";
    case TransientAllocatorError::invalid_trim_policy:
      return "unknown trim mode";
    case TransientAllocatorError::allocation_failed:
      return "transient pool metadata allocation failed";
    }
    return "unknown transient allocator error";
  }
};

terreate::Error makeError(TransientAllocatorError error, const char *operation) {
  return terreate::Error{make_error_code(error), operation,
                         "transient allocator operation rejected"};
}
std::unexpected<terreate::Error> fail(TransientAllocatorError error, const char *operation) {
  return std::unexpected(makeError(error, operation));
}

std::uint64_t nextPoolId() noexcept {
  static std::atomic<std::uint64_t> counter{1};
  return counter.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t allocationBytes(const Buffer &buffer) {
  const auto info = buffer.allocationInfo();
  return info ? static_cast<std::uint64_t>(info->native.size) : 0;
}
std::uint64_t allocationBytes(const Image &image) {
  const auto info = image.allocationInfo();
  return info ? static_cast<std::uint64_t>(info->native.size) : 0;
}

template <class A> bool sameAllocation(const A &lhs, const A &rhs) {
  return lhs.usage == rhs.usage && lhs.flags == rhs.flags &&
         lhs.required_flags == rhs.required_flags && lhs.preferred_flags == rhs.preferred_flags &&
         lhs.memory_type_bits == rhs.memory_type_bits;
}
bool compatible(const BufferDescription &key, const BufferDescription &wanted) {
  return key.size == wanted.size && key.usage == wanted.usage &&
         sameAllocation(key.allocation, wanted.allocation);
}
bool compatible(const ImageDescription &key, const ImageDescription &wanted) {
  return key.format == wanted.format && key.extent == wanted.extent &&
         key.dimensions == wanted.dimensions && key.mip_levels == wanted.mip_levels &&
         key.array_layers == wanted.array_layers && key.samples == wanted.samples &&
         key.tiling == wanted.tiling && key.usage == wanted.usage &&
         key.initial_layout == wanted.initial_layout && key.flags == wanted.flags &&
         sameAllocation(key.allocation, wanted.allocation);
}

/// One resource owned by a pool, free or parked.
template <class Resource, class Description> struct Slot {
  Resource resource;
  Description key;
  std::uint64_t bytes = 0;
  /// Generation at which it became free (free slots only).
  std::uint64_t generation = 0;
  std::vector<SubmissionReceipt> receipts;
};

/// Receipt rule shared with RetirementQueue::retire: nonempty, each receipt names a live Device
/// with a correlated Queue and valid identities, and all name the same Device. Additionally that
/// Device must be the resource's own.
std::optional<TransientAllocatorError> validateEvidence(std::span<const SubmissionReceipt> uses,
                                                        vk::Device resource_device) {
  if (uses.empty())
    return TransientAllocatorError::missing_completion;
  const Device *device = nullptr;
  for (const auto &receipt : uses) {
    const auto &description = receipt.completion();
    if (!description.device || !description.device->valid() || !description.queue.valid() ||
        !description.queue.correlatedWith(*description.device) || !description.requested.valid() ||
        !description.effective.valid())
      return TransientAllocatorError::invalid_completion;
    if (!device)
      device = description.device;
    if (description.device != device || description.device->nativeHandle() != resource_device)
      return TransientAllocatorError::device_mismatch;
  }
  return std::nullopt;
}

/// The state machine shared by both pools. All mutation that can throw happens before noexcept
/// moves, so a failed call leaves the pool and the lease unchanged.
template <class Resource, class Description> struct Core {
  using SlotType = Slot<Resource, Description>;
  std::vector<SlotType> free;
  std::vector<SlotType> parked;
  std::size_t leased_count = 0;
  std::uint64_t leased_bytes = 0;
  std::uint64_t created = 0;
  std::uint64_t reused = 0;
  std::uint64_t destroyed = 0;
  std::uint64_t high_water = 0;
  std::uint64_t last_generation = 0;

  [[nodiscard]] std::uint64_t liveBytes() const {
    std::uint64_t total = leased_bytes;
    for (const auto &slot : free)
      total += slot.bytes;
    for (const auto &slot : parked)
      total += slot.bytes;
    return total;
  }
  [[nodiscard]] static bool exceeds(std::optional<std::uint64_t> budget, std::uint64_t live,
                                    std::uint64_t add) {
    return budget && (add > *budget || live > *budget - add);
  }
  std::optional<SlotType> takeFree(const Description &wanted) {
    for (std::size_t i = free.size(); i > 0; --i) {
      if (compatible(free[i - 1].key, wanted)) {
        SlotType slot = std::move(free[i - 1]);
        free.erase(free.begin() + static_cast<std::ptrdiff_t>(i - 1));
        return slot;
      }
    }
    return std::nullopt;
  }
  void noteLeased(std::uint64_t bytes, bool was_reused) {
    ++leased_count;
    leased_bytes += bytes;
    ++(was_reused ? reused : created);
    high_water = std::max(high_water, liveBytes());
  }

  /// Takes ownership of `resource` into the parked list (receipts nonempty) or the free list.
  terreate::Result<void> giveBack(Resource &resource, std::uint64_t bytes, const Description &key,
                                  std::span<const SubmissionReceipt> uses, bool unused) {
    try {
      std::vector<SubmissionReceipt> receipts;
      if (!unused)
        receipts.assign(uses.begin(), uses.end());
      auto &target = unused ? free : parked;
      target.reserve(target.size() + 1);
      target.push_back(
          SlotType{std::move(resource), key, bytes, last_generation, std::move(receipts)});
    } catch (const std::bad_alloc &) {
      return fail(TransientAllocatorError::allocation_failed, "release");
    }
    --leased_count;
    leased_bytes -= bytes;
    return {};
  }

  terreate::Result<TransientCollectReport> collect(std::uint64_t generation) {
    std::vector<bool> ready;
    try {
      ready.assign(parked.size(), false);
      free.reserve(free.size() + parked.size());
    } catch (const std::bad_alloc &) {
      return fail(TransientAllocatorError::allocation_failed, "collect");
    }
    // Phase one: poll everything. A failed native poll (device lost included) changes nothing.
    for (std::size_t i = 0; i < parked.size(); ++i) {
      bool all = true;
      for (const auto &receipt : parked[i].receipts) {
        const auto observation = receipt.poll();
        if (!observation)
          return std::unexpected(observation.error());
        if (observation->state != SubmissionCompletionState::completed)
          all = false;
      }
      ready[i] = all;
    }
    // Phase two: noexcept moves only.
    last_generation = generation;
    std::size_t kept = 0;
    std::size_t freed = 0;
    for (std::size_t i = 0; i < parked.size(); ++i) {
      if (ready[i]) {
        parked[i].generation = generation;
        parked[i].receipts.clear();
        free.push_back(std::move(parked[i]));
        ++freed;
      } else {
        if (kept != i)
          parked[kept] = std::move(parked[i]);
        ++kept;
      }
    }
    parked.erase(parked.begin() + static_cast<std::ptrdiff_t>(kept), parked.end());
    return TransientCollectReport{freed, parked.size()};
  }

  terreate::Result<TransientTrimReport> trim(const TransientTrimPolicy &policy) {
    TransientTrimReport report;
    switch (policy.mode) {
    case TransientTrimMode::all:
      for (const auto &slot : free)
        report.destroyed_bytes += slot.bytes;
      report.destroyed = free.size();
      free.clear();
      break;
    case TransientTrimMode::free_bytes_over: {
      std::uint64_t remaining = 0;
      for (const auto &slot : free)
        remaining += slot.bytes;
      std::size_t count = 0;
      while (count < free.size() && remaining > policy.value) {
        remaining -= free[count].bytes;
        report.destroyed_bytes += free[count].bytes;
        ++count;
      }
      free.erase(free.begin(), free.begin() + static_cast<std::ptrdiff_t>(count));
      report.destroyed = count;
      break;
    }
    case TransientTrimMode::freed_before_generation:
      report.destroyed = std::erase_if(free, [&](const SlotType &slot) {
        if (slot.generation >= policy.value)
          return false;
        report.destroyed_bytes += slot.bytes;
        return true;
      });
      break;
    default:
      return fail(TransientAllocatorError::invalid_trim_policy, "trim");
    }
    destroyed += report.destroyed;
    return report;
  }

  terreate::Result<void> reset() {
    if (leased_count != 0 || !parked.empty())
      return fail(TransientAllocatorError::pending_resources, "reset");
    free.clear();
    created = reused = destroyed = high_water = 0;
    return {};
  }

  [[nodiscard]] TransientPoolStatistics statistics() const noexcept {
    TransientPoolStatistics stats;
    stats.leased_count = leased_count;
    stats.leased_bytes = leased_bytes;
    stats.parked_count = parked.size();
    stats.free_count = free.size();
    for (const auto &slot : parked)
      stats.parked_bytes += slot.bytes;
    for (const auto &slot : free)
      stats.free_bytes += slot.bytes;
    stats.created_count = created;
    stats.reused_count = reused;
    stats.destroyed_count = destroyed;
    stats.high_water_bytes = high_water;
    return stats;
  }
};

constexpr std::uint64_t max_pow2_size = std::uint64_t{1} << 63;
} // namespace

const std::error_category &transient_allocator_error_category() noexcept {
  static const TransientAllocatorErrorCategory category;
  return category;
}
std::error_code make_error_code(TransientAllocatorError error) noexcept {
  return {static_cast<int>(error), transient_allocator_error_category()};
}

// ---------------------------------------------------------------------------------------------
// Leases

TransientBuffer::TransientBuffer(TransientBuffer &&other) noexcept
    : buffer_(std::move(other.buffer_)), requested_(other.requested_), pool_id_(other.pool_id_),
      bytes_(other.bytes_), reused_(other.reused_) {
  other.buffer_.reset();
}
TransientBuffer &TransientBuffer::operator=(TransientBuffer &&other) noexcept {
  if (this != &other) {
    buffer_ = std::move(other.buffer_);
    other.buffer_.reset();
    requested_ = other.requested_;
    pool_id_ = other.pool_id_;
    bytes_ = other.bytes_;
    reused_ = other.reused_;
  }
  return *this;
}
TransientImage::TransientImage(TransientImage &&other) noexcept
    : image_(std::move(other.image_)), requested_(other.requested_), pool_id_(other.pool_id_),
      bytes_(other.bytes_), reused_(other.reused_) {
  other.image_.reset();
}
TransientImage &TransientImage::operator=(TransientImage &&other) noexcept {
  if (this != &other) {
    image_ = std::move(other.image_);
    other.image_.reset();
    requested_ = other.requested_;
    pool_id_ = other.pool_id_;
    bytes_ = other.bytes_;
    reused_ = other.reused_;
  }
  return *this;
}

// ---------------------------------------------------------------------------------------------
// Buffer pool

struct TransientBufferPool::Impl {
  const Allocator *allocator = nullptr;
  TransientBufferPoolDescription description{};
  std::uint64_t id = 0;
  Core<Buffer, BufferDescription> core{};

  /// The description a Buffer of this request is created with and matched by.
  [[nodiscard]] BufferDescription key(const BufferDescription &requested) const {
    auto result = requested;
    if (description.size_policy == TransientSizePolicy::power_of_two)
      result.size = std::bit_ceil(static_cast<std::uint64_t>(requested.size));
    return result;
  }
};

TransientBufferPool::TransientBufferPool(std::unique_ptr<Impl> impl) noexcept
    : implementation_(std::move(impl)) {}
TransientBufferPool::TransientBufferPool(TransientBufferPool &&) noexcept = default;
TransientBufferPool &TransientBufferPool::operator=(TransientBufferPool &&) noexcept = default;
TransientBufferPool::~TransientBufferPool() = default;

std::uint64_t TransientBufferPool::id() const noexcept {
  return implementation_ ? implementation_->id : 0;
}
const TransientBufferPoolDescription *TransientBufferPool::description() const noexcept {
  return implementation_ ? &implementation_->description : nullptr;
}

auto createTransientBufferPool(const Allocator &allocator,
                               const TransientBufferPoolDescription &description)
    -> terreate::Result<TransientBufferPool> {
  if (!allocator.valid())
    return fail(TransientAllocatorError::invalid_parent, "createTransientBufferPool");
  if (description.size_policy != TransientSizePolicy::exact &&
      description.size_policy != TransientSizePolicy::power_of_two)
    return fail(TransientAllocatorError::invalid_description, "createTransientBufferPool");
  try {
    auto impl = std::make_unique<TransientBufferPool::Impl>();
    impl->allocator = &allocator;
    impl->description = description;
    impl->id = nextPoolId();
    return TransientBufferPool{std::move(impl)};
  } catch (const std::bad_alloc &) {
    return fail(TransientAllocatorError::allocation_failed, "createTransientBufferPool");
  }
}

terreate::Result<TransientBuffer> TransientBufferPool::acquire(const BufferDescription &requested) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "acquire");
  auto &impl = *implementation_;
  if (!impl.allocator->valid())
    return fail(TransientAllocatorError::invalid_parent, "acquire");
  if (requested.size == 0 || (impl.description.size_policy == TransientSizePolicy::power_of_two &&
                              requested.size > max_pow2_size))
    return fail(TransientAllocatorError::invalid_description, "acquire");
  const auto key = impl.key(requested);
  TransientBuffer lease;
  lease.requested_ = requested;
  lease.pool_id_ = impl.id;
  if (auto slot = impl.core.takeFree(key)) {
    lease.buffer_.emplace(std::move(slot->resource));
    lease.reused_ = true;
    lease.bytes_ = slot->bytes;
    impl.core.noteLeased(slot->bytes, true);
    return lease;
  }
  const auto live = impl.core.liveBytes();
  if (impl.core.exceeds(impl.description.byte_budget, live, key.size))
    return fail(TransientAllocatorError::budget_exceeded, "acquire");
  auto created = createBuffer(*impl.allocator, key);
  if (!created)
    return std::unexpected(created.error());
  const auto bytes = allocationBytes(*created);
  if (impl.core.exceeds(impl.description.byte_budget, live, bytes)) {
    // The allocation exceeded its requested size past the budget; it was never used.
    ++impl.core.created;
    ++impl.core.destroyed;
    return fail(TransientAllocatorError::budget_exceeded, "acquire");
  }
  lease.buffer_.emplace(std::move(*created));
  lease.bytes_ = bytes;
  impl.core.noteLeased(bytes, false);
  return lease;
}

terreate::Result<void> TransientBufferPool::release(TransientBuffer &lease,
                                                    std::span<const SubmissionReceipt> uses) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "release");
  auto &impl = *implementation_;
  auto *held = lease.buffer();
  if (!held || !held->valid())
    return fail(TransientAllocatorError::already_released, "release");
  if (lease.pool_id_ != impl.id)
    return fail(TransientAllocatorError::lease_not_from_pool, "release");
  if (const auto problem = validateEvidence(uses, held->nativeDevice()))
    return fail(*problem, "release");
  auto result = impl.core.giveBack(*held, lease.bytes_, impl.key(lease.requested_), uses, false);
  if (result)
    lease.buffer_.reset();
  return result;
}

terreate::Result<void> TransientBufferPool::releaseUnused(TransientBuffer &lease) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "releaseUnused");
  auto &impl = *implementation_;
  auto *held = lease.buffer();
  if (!held || !held->valid())
    return fail(TransientAllocatorError::already_released, "releaseUnused");
  if (lease.pool_id_ != impl.id)
    return fail(TransientAllocatorError::lease_not_from_pool, "releaseUnused");
  auto result = impl.core.giveBack(*held, lease.bytes_, impl.key(lease.requested_), {}, true);
  if (result)
    lease.buffer_.reset();
  return result;
}

terreate::Result<TransientCollectReport> TransientBufferPool::collect(std::uint64_t generation) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "collect");
  return implementation_->core.collect(generation);
}
terreate::Result<TransientTrimReport> TransientBufferPool::trim(const TransientTrimPolicy &policy) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "trim");
  return implementation_->core.trim(policy);
}
terreate::Result<void> TransientBufferPool::reset() {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "reset");
  return implementation_->core.reset();
}
TransientPoolStatistics TransientBufferPool::statistics() const noexcept {
  return implementation_ ? implementation_->core.statistics() : TransientPoolStatistics{};
}
std::size_t TransientBufferPool::pendingCount() const noexcept {
  return implementation_ ? implementation_->core.leased_count + implementation_->core.parked.size()
                         : 0;
}
terreate::Result<void> TransientBufferPool::requireNoPending() const {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "requireNoPending");
  if (pendingCount() != 0)
    return fail(TransientAllocatorError::pending_resources, "requireNoPending");
  return {};
}

// ---------------------------------------------------------------------------------------------
// Image pool

struct TransientImagePool::Impl {
  const Allocator *allocator = nullptr;
  TransientImagePoolDescription description{};
  std::uint64_t id = 0;
  Core<Image, ImageDescription> core{};
};

TransientImagePool::TransientImagePool(std::unique_ptr<Impl> impl) noexcept
    : implementation_(std::move(impl)) {}
TransientImagePool::TransientImagePool(TransientImagePool &&) noexcept = default;
TransientImagePool &TransientImagePool::operator=(TransientImagePool &&) noexcept = default;
TransientImagePool::~TransientImagePool() = default;

std::uint64_t TransientImagePool::id() const noexcept {
  return implementation_ ? implementation_->id : 0;
}
const TransientImagePoolDescription *TransientImagePool::description() const noexcept {
  return implementation_ ? &implementation_->description : nullptr;
}

auto createTransientImagePool(const Allocator &allocator,
                              const TransientImagePoolDescription &description)
    -> terreate::Result<TransientImagePool> {
  if (!allocator.valid())
    return fail(TransientAllocatorError::invalid_parent, "createTransientImagePool");
  try {
    auto impl = std::make_unique<TransientImagePool::Impl>();
    impl->allocator = &allocator;
    impl->description = description;
    impl->id = nextPoolId();
    return TransientImagePool{std::move(impl)};
  } catch (const std::bad_alloc &) {
    return fail(TransientAllocatorError::allocation_failed, "createTransientImagePool");
  }
}

terreate::Result<TransientImage> TransientImagePool::acquire(const ImageDescription &requested) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "acquire");
  auto &impl = *implementation_;
  if (!impl.allocator->valid())
    return fail(TransientAllocatorError::invalid_parent, "acquire");
  TransientImage lease;
  lease.requested_ = requested;
  lease.pool_id_ = impl.id;
  if (auto slot = impl.core.takeFree(requested)) {
    lease.image_.emplace(std::move(slot->resource));
    lease.reused_ = true;
    lease.bytes_ = slot->bytes;
    impl.core.noteLeased(slot->bytes, true);
    return lease;
  }
  auto created = createImage(*impl.allocator, requested);
  if (!created)
    return std::unexpected(created.error());
  const auto bytes = allocationBytes(*created);
  if (impl.core.exceeds(impl.description.byte_budget, impl.core.liveBytes(), bytes)) {
    ++impl.core.created;
    ++impl.core.destroyed;
    return fail(TransientAllocatorError::budget_exceeded, "acquire");
  }
  lease.image_.emplace(std::move(*created));
  lease.bytes_ = bytes;
  impl.core.noteLeased(bytes, false);
  return lease;
}

terreate::Result<void> TransientImagePool::release(TransientImage &lease,
                                                   std::span<const SubmissionReceipt> uses) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "release");
  auto &impl = *implementation_;
  auto *held = lease.image();
  if (!held || !held->valid())
    return fail(TransientAllocatorError::already_released, "release");
  if (lease.pool_id_ != impl.id)
    return fail(TransientAllocatorError::lease_not_from_pool, "release");
  if (const auto problem = validateEvidence(uses, held->nativeDevice()))
    return fail(*problem, "release");
  auto result = impl.core.giveBack(*held, lease.bytes_, lease.requested_, uses, false);
  if (result)
    lease.image_.reset();
  return result;
}

terreate::Result<void> TransientImagePool::releaseUnused(TransientImage &lease) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "releaseUnused");
  auto &impl = *implementation_;
  auto *held = lease.image();
  if (!held || !held->valid())
    return fail(TransientAllocatorError::already_released, "releaseUnused");
  if (lease.pool_id_ != impl.id)
    return fail(TransientAllocatorError::lease_not_from_pool, "releaseUnused");
  auto result = impl.core.giveBack(*held, lease.bytes_, lease.requested_, {}, true);
  if (result)
    lease.image_.reset();
  return result;
}

terreate::Result<TransientCollectReport> TransientImagePool::collect(std::uint64_t generation) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "collect");
  return implementation_->core.collect(generation);
}
terreate::Result<TransientTrimReport> TransientImagePool::trim(const TransientTrimPolicy &policy) {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "trim");
  return implementation_->core.trim(policy);
}
terreate::Result<void> TransientImagePool::reset() {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "reset");
  return implementation_->core.reset();
}
TransientPoolStatistics TransientImagePool::statistics() const noexcept {
  return implementation_ ? implementation_->core.statistics() : TransientPoolStatistics{};
}
std::size_t TransientImagePool::pendingCount() const noexcept {
  return implementation_ ? implementation_->core.leased_count + implementation_->core.parked.size()
                         : 0;
}
terreate::Result<void> TransientImagePool::requireNoPending() const {
  if (!implementation_)
    return fail(TransientAllocatorError::invalid_pool, "requireNoPending");
  if (pendingCount() != 0)
    return fail(TransientAllocatorError::pending_resources, "requireNoPending");
  return {};
}
} // namespace terreate::graphics
