#ifndef TERREATE_GRAPHICS_TRANSIENT_ALLOCATOR_HPP
#define TERREATE_GRAPHICS_TRANSIENT_ALLOCATOR_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <terreate/core/result.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/submission.hpp>

namespace terreate::graphics {

/// Named errors of the transient pools. Buffer/Image creation errors (`BufferError`,
/// `ImageError`) are returned unchanged by `acquire`; native poll errors (including
/// `VK_ERROR_DEVICE_LOST`) are returned unchanged by `collect`.
enum class TransientAllocatorError : std::uint8_t {
  /// The borrowed Allocator is moved-from.
  invalid_parent = 1,
  /// The pool itself is moved-from.
  invalid_pool,
  invalid_description,
  /// The lease was acquired from another pool.
  lease_not_from_pool,
  /// The lease is empty: already released, moved-from, or never filled.
  already_released,
  /// `release` needs a nonempty receipt span. Use `releaseUnused` for "no GPU use".
  missing_completion,
  invalid_completion,
  /// A receipt belongs to another logical Device than the resource or than the other receipts.
  device_mismatch,
  /// Creating a NEW resource would exceed `byte_budget`.
  budget_exceeded,
  /// `reset` while resources are leased or parked.
  pending_resources,
  invalid_trim_policy,
  allocation_failed,
};

[[nodiscard]] const std::error_category &transient_allocator_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(TransientAllocatorError error) noexcept;

/// How a Buffer request's size selects a reusable Buffer.
enum class TransientSizePolicy : std::uint8_t {
  /// A free Buffer is reused only for the identical size. Default.
  exact,
  /// The pool creates and matches Buffers of `bit_ceil(size)` bytes. A request is served by any
  /// free Buffer of its bucket; the lease's Buffer may be larger than requested
  /// (`buffer()->configuration()->size` is the real size, `requested().size` the asked one).
  power_of_two,
};

struct TransientBufferPoolDescription {
  TransientSizePolicy size_policy = TransientSizePolicy::exact;
  /// Optional limit on the VMA allocation bytes of every live resource of this pool (leased,
  /// parked and free). Creating a new resource that would exceed it is `budget_exceeded`; the pool
  /// never trims or collects implicitly to make room.
  std::optional<std::uint64_t> byte_budget{};
};
struct TransientImagePoolDescription {
  /// Same meaning as `TransientBufferPoolDescription::byte_budget`.
  std::optional<std::uint64_t> byte_budget{};
};

/// A plain snapshot. Bytes are the VMA allocation sizes (`VmaAllocationInfo::size`).
/// "leased": handed out and not yet released. "parked": released with receipts, completion not yet
/// observed by `collect`. "free": provably complete (or declared unused), available for reuse.
struct TransientPoolStatistics {
  std::size_t leased_count = 0;
  std::size_t parked_count = 0;
  std::size_t free_count = 0;
  std::uint64_t leased_bytes = 0;
  std::uint64_t parked_bytes = 0;
  std::uint64_t free_bytes = 0;
  /// Totals since construction or the last `reset()`.
  std::uint64_t created_count = 0;
  std::uint64_t reused_count = 0;
  std::uint64_t destroyed_count = 0;
  /// Highest value of leased + parked + free bytes seen.
  std::uint64_t high_water_bytes = 0;
};

/// What `collect` did: how many parked resources became free, how many stayed parked.
struct TransientCollectReport {
  std::size_t freed = 0;
  std::size_t still_parked = 0;
};

enum class TransientTrimMode : std::uint8_t {
  /// Destroy every free resource. `value` is ignored.
  all,
  /// Destroy free resources, those freed earliest first, until at most `value` free bytes remain.
  free_bytes_over,
  /// Destroy free resources whose free generation is below `value`.
  freed_before_generation,
};
struct TransientTrimPolicy {
  TransientTrimMode mode = TransientTrimMode::all;
  std::uint64_t value = 0;
};
struct TransientTrimReport {
  std::size_t destroyed = 0;
  std::uint64_t destroyed_bytes = 0;
};

class TransientBufferPool;
class TransientImagePool;

/// A move-only lease of one Buffer. The Buffer's contents are UNDEFINED (never cleared), also
/// when reused. A lease that is destroyed or move-assigned over without `release` destroys its
/// Buffer like any Buffer would (the application must have proven completion); the pool is not
/// told and keeps counting it as leased. `valid()` is false after `release`/`releaseUnused` and
/// after a move.
class TransientBuffer final {
public:
  TransientBuffer() noexcept = default;
  TransientBuffer(const TransientBuffer &) = delete;
  TransientBuffer &operator=(const TransientBuffer &) = delete;
  TransientBuffer(TransientBuffer &&other) noexcept;
  TransientBuffer &operator=(TransientBuffer &&other) noexcept;
  ~TransientBuffer() = default;

  [[nodiscard]] bool valid() const noexcept { return buffer_ && buffer_->valid(); }
  /// Null when the lease is empty.
  [[nodiscard]] Buffer *buffer() noexcept { return buffer_ ? &*buffer_ : nullptr; }
  [[nodiscard]] const Buffer *buffer() const noexcept { return buffer_ ? &*buffer_ : nullptr; }
  /// The description passed to `acquire`.
  [[nodiscard]] const BufferDescription &requested() const noexcept { return requested_; }
  /// True when the Buffer was served from the free list rather than newly created.
  [[nodiscard]] bool reused() const noexcept { return reused_; }
  /// Identity of the issuing pool (0 for an empty lease). Not a pointer; never dereferenced.
  [[nodiscard]] std::uint64_t poolId() const noexcept { return pool_id_; }

private:
  friend class TransientBufferPool;
  std::optional<Buffer> buffer_{};
  BufferDescription requested_{};
  std::uint64_t pool_id_ = 0;
  std::uint64_t bytes_ = 0;
  bool reused_ = false;
};

/// A move-only lease of one Image. The Image's contents and LAYOUT are not tracked by the
/// library. A new Image is in `requested().initial_layout`; a reused Image is in a layout the
/// library does not know: `knownLayout()` is empty, and the application must transition it from
/// its own knowledge, or from `eUndefined` (discarding the contents). Same destruction rule as
/// `TransientBuffer`.
class TransientImage final {
public:
  TransientImage() noexcept = default;
  TransientImage(const TransientImage &) = delete;
  TransientImage &operator=(const TransientImage &) = delete;
  TransientImage(TransientImage &&other) noexcept;
  TransientImage &operator=(TransientImage &&other) noexcept;
  ~TransientImage() = default;

  [[nodiscard]] bool valid() const noexcept { return image_ && image_->valid(); }
  [[nodiscard]] Image *image() noexcept { return image_ ? &*image_ : nullptr; }
  [[nodiscard]] const Image *image() const noexcept { return image_ ? &*image_ : nullptr; }
  [[nodiscard]] const ImageDescription &requested() const noexcept { return requested_; }
  [[nodiscard]] bool reused() const noexcept { return reused_; }
  /// The layout the library knows: the requested initial layout for a new Image, empty for a
  /// reused one.
  [[nodiscard]] std::optional<vk::ImageLayout> knownLayout() const noexcept {
    return reused_ ? std::nullopt : std::optional<vk::ImageLayout>{requested_.initial_layout};
  }
  [[nodiscard]] std::uint64_t poolId() const noexcept { return pool_id_; }

private:
  friend class TransientImagePool;
  std::optional<Image> image_{};
  ImageDescription requested_{};
  std::uint64_t pool_id_ = 0;
  std::uint64_t bytes_ = 0;
  bool reused_ = false;
};

/// Application-owned pool of reusable Buffers. An explicit instance: no global, no thread, no
/// frame numbers of its own. NOT thread-safe: all calls on one pool (and on its leases) are
/// externally synchronized by the application.
///
/// Lifecycle: acquire -> (application uses it) -> release(lease, receipts) [parked] ->
/// collect(generation) [free, only if every receipt is natively complete] -> acquire reuses it ->
/// trim(policy) destroys free ones. The pool never waits and never decides that the GPU is done:
/// only `SubmissionReceipt::poll()` evidence moves a resource to the free list.
///
/// Reuse rule: a free Buffer matches a request with the same `usage`, the same `allocation`
/// (every field) and the same size bucket (see `TransientSizePolicy`).
///
/// The Allocator is borrowed and must outlive the pool and its leases. Destroying the pool
/// destroys its free AND parked Buffers; the application must have proven completion of the
/// parked ones (check `pendingCount()` / `requireNoPending()` first). Outstanding leases are
/// independent objects and are not affected. Movable; a moved-from pool answers `invalid_pool`.
class TransientBufferPool final {
public:
  TransientBufferPool() = delete;
  TransientBufferPool(const TransientBufferPool &) = delete;
  TransientBufferPool &operator=(const TransientBufferPool &) = delete;
  TransientBufferPool(TransientBufferPool &&) noexcept;
  TransientBufferPool &operator=(TransientBufferPool &&) noexcept;
  ~TransientBufferPool();

  [[nodiscard]] bool valid() const noexcept { return implementation_ != nullptr; }
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] std::uint64_t id() const noexcept;
  [[nodiscard]] const TransientBufferPoolDescription *description() const noexcept;

  /// Reuses a free compatible Buffer (most recently freed first) or creates one through
  /// `createBuffer`. Never collects or trims. `budget_exceeded` leaves the pool unchanged.
  [[nodiscard]] terreate::Result<TransientBuffer> acquire(const BufferDescription &description);

  /// Gives the lease back with every GPU use of it that may still be in flight (the same
  /// receipt rule as `RetirementQueue::retire`: all receipts name one live Device that is the
  /// Buffer's Device). The Buffer is parked until `collect` observes all receipts complete.
  /// On any error the lease is unchanged and still valid.
  [[nodiscard]] terreate::Result<void> release(TransientBuffer &lease,
                                               std::span<const SubmissionReceipt> uses);
  /// The application's promise that no submitted work ever touched this Buffer since `acquire`.
  /// The Buffer becomes free immediately. Breaking the promise is a contract violation.
  [[nodiscard]] terreate::Result<void> releaseUnused(TransientBuffer &lease);

  /// One nonblocking `poll()` per receipt of every parked Buffer. A Buffer becomes free only if
  /// ALL its receipts completed. A native poll error changes nothing and is returned unchanged.
  /// `generation` is an application counter: freed Buffers are stamped with it (the library
  /// never advances it).
  [[nodiscard]] terreate::Result<TransientCollectReport> collect(std::uint64_t generation);

  /// Destroys free Buffers per policy. Parked and leased Buffers are never touched.
  [[nodiscard]] terreate::Result<TransientTrimReport> trim(const TransientTrimPolicy &policy);

  /// Destroys every free Buffer and zeroes the totals. Only allowed with no leased and no parked
  /// Buffers, else `pending_resources`. There is no forced variant.
  [[nodiscard]] terreate::Result<void> reset();

  [[nodiscard]] TransientPoolStatistics statistics() const noexcept;
  /// Leased plus parked Buffers: the ones the pool cannot offer for reuse. Zero for a moved-from
  /// pool.
  [[nodiscard]] std::size_t pendingCount() const noexcept;
  [[nodiscard]] terreate::Result<void> requireNoPending() const;

private:
  struct Impl;
  explicit TransientBufferPool(std::unique_ptr<Impl>) noexcept;
  std::unique_ptr<Impl> implementation_;
  friend auto createTransientBufferPool(const Allocator &, const TransientBufferPoolDescription &)
      -> terreate::Result<TransientBufferPool>;
};

/// Application-owned pool of reusable Images. Same rules as `TransientBufferPool`. Reuse rule: a
/// free Image matches a request with identical format, extent, dimensions, mip levels, array
/// layers, samples, tiling, usage, initial layout, creation flags and allocation.
class TransientImagePool final {
public:
  TransientImagePool() = delete;
  TransientImagePool(const TransientImagePool &) = delete;
  TransientImagePool &operator=(const TransientImagePool &) = delete;
  TransientImagePool(TransientImagePool &&) noexcept;
  TransientImagePool &operator=(TransientImagePool &&) noexcept;
  ~TransientImagePool();

  [[nodiscard]] bool valid() const noexcept { return implementation_ != nullptr; }
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] std::uint64_t id() const noexcept;
  [[nodiscard]] const TransientImagePoolDescription *description() const noexcept;

  /// A newly created Image's allocation size is only known after creation, so an over-budget
  /// Image is created and destroyed again before `budget_exceeded` is returned (it was never
  /// used by the GPU).
  [[nodiscard]] terreate::Result<TransientImage> acquire(const ImageDescription &description);
  [[nodiscard]] terreate::Result<void> release(TransientImage &lease,
                                               std::span<const SubmissionReceipt> uses);
  [[nodiscard]] terreate::Result<void> releaseUnused(TransientImage &lease);
  [[nodiscard]] terreate::Result<TransientCollectReport> collect(std::uint64_t generation);
  [[nodiscard]] terreate::Result<TransientTrimReport> trim(const TransientTrimPolicy &policy);
  [[nodiscard]] terreate::Result<void> reset();
  [[nodiscard]] TransientPoolStatistics statistics() const noexcept;
  [[nodiscard]] std::size_t pendingCount() const noexcept;
  [[nodiscard]] terreate::Result<void> requireNoPending() const;

private:
  struct Impl;
  explicit TransientImagePool(std::unique_ptr<Impl>) noexcept;
  std::unique_ptr<Impl> implementation_;
  friend auto createTransientImagePool(const Allocator &, const TransientImagePoolDescription &)
      -> terreate::Result<TransientImagePool>;
};

/// The Allocator is only borrowed (it must outlive the pool); a moved-from one is
/// `invalid_parent`.
[[nodiscard]] auto createTransientBufferPool(const Allocator &allocator,
                                             const TransientBufferPoolDescription &description = {})
    -> terreate::Result<TransientBufferPool>;
[[nodiscard]] auto createTransientImagePool(const Allocator &allocator,
                                            const TransientImagePoolDescription &description = {})
    -> terreate::Result<TransientImagePool>;

} // namespace terreate::graphics

namespace std {
template <> struct is_error_code_enum<terreate::graphics::TransientAllocatorError> : true_type {};
} // namespace std

#endif // TERREATE_GRAPHICS_TRANSIENT_ALLOCATOR_HPP
