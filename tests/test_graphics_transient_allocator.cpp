// Transient Buffer/Image pools (#329).
//
// `cpu` needs no device: error category, move-only/empty lease states and plain value defaults.
// (A SubmissionReceipt can only come from a real submission, so the evidence paths are GPU-only.)
//
// `gpu` runs on headless Instances, requires the validation layer (without it the test fails, it
// never passes) and exercises per physical device with a compute queue family: acquire, a real
// submission, release with its receipt, collect that keeps a parked resource while the fence status
// is injected as NOT_READY and frees it after real completion, reuse of the SAME native handle
// without a new native allocation, the compatibility and size-bucket rules, Images likewise,
// trim, budget_exceeded, reset, and the misuse errors. It also counts native vmaCreateBuffer calls
// of a repeated-use loop with and without the pool (VMA keeps no cumulative counter, so the
// calls are counted by a link-time wrap; live allocations come from queryMemoryStatistics).
#include <terreate/graphics/transient_allocator.hpp>

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/memory_statistics.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
using namespace terreate::graphics;
using Error = TransientAllocatorError;

const char *test_name = "graphics.transient_allocator.cpu";
int failures = 0;
std::size_t native_buffer_creates = 0;
std::size_t native_image_creates = 0;
VkFence forced_fence = VK_NULL_HANDLE;
std::optional<VkResult> forced_result;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}
int blocked(const char *message) {
  std::fprintf(stderr, "%s: validation=BLOCKED: %s\n", test_name, message);
  std::fflush(stderr);
  return EXIT_FAILURE;
}

template <typename T> bool hasError(const terreate::Result<T> &result, Error error) {
  return !result && result.error().code() == make_error_code(error);
}

static_assert(std::is_error_code_enum_v<Error>);
static_assert(!std::is_copy_constructible_v<TransientBuffer>);
static_assert(!std::is_copy_constructible_v<TransientImage>);
static_assert(std::is_nothrow_move_constructible_v<TransientBuffer>);
static_assert(std::is_nothrow_move_assignable_v<TransientBuffer>);
static_assert(std::is_nothrow_move_constructible_v<TransientImage>);
static_assert(!std::is_default_constructible_v<TransientBufferPool>);
static_assert(!std::is_copy_constructible_v<TransientBufferPool>);
static_assert(std::is_nothrow_move_constructible_v<TransientBufferPool>);
static_assert(!std::is_copy_constructible_v<TransientImagePool>);
static_assert(std::is_nothrow_move_constructible_v<TransientImagePool>);

int cpuTest() {
  const std::error_code first = Error::invalid_parent;
  const std::error_code last = Error::allocation_failed;
  check(first.category() == transient_allocator_error_category() && first != last &&
            std::string_view{transient_allocator_error_category().name()} ==
                "terreate.graphics.transient_allocator" &&
            first.message() == "invalid or moved-from Allocator" &&
            make_error_code(Error::budget_exceeded).message() ==
                "creating a new resource would exceed the pool byte budget",
        "named category and messages");
  check(std::error_code{99, transient_allocator_error_category()}.message() ==
            "unknown transient allocator error",
        "an unknown value has a fallback message");

  TransientBuffer buffer_lease;
  TransientImage image_lease;
  check(!buffer_lease.valid() && buffer_lease.buffer() == nullptr && !buffer_lease.reused() &&
            buffer_lease.poolId() == 0 && !image_lease.valid() && image_lease.image() == nullptr &&
            image_lease.poolId() == 0,
        "a default lease is empty");
  const TransientBuffer moved = std::move(buffer_lease);
  check(!moved.valid() && !buffer_lease.valid(), // NOLINT(bugprone-use-after-move)
        "a moved-from lease stays empty");

  const TransientBufferPoolDescription buffer_pool;
  const TransientImagePoolDescription image_pool;
  const TransientTrimPolicy trim;
  const TransientPoolStatistics stats;
  check(buffer_pool.size_policy == TransientSizePolicy::exact && !buffer_pool.byte_budget &&
            !image_pool.byte_budget && trim.mode == TransientTrimMode::all &&
            stats.leased_count == 0 && stats.created_count == 0 && stats.high_water_bytes == 0,
        "documented defaults: exact sizes, no budget, trim all, zero statistics");
  if (failures == 0)
    std::puts("graphics.transient_allocator.cpu: cpu=PASS");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

// ---------------------------------------------------------------------------------------------
// GPU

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
        std::fprintf(stderr, "graphics.transient_allocator: validation message: %s\n",
                     event.message.c_str());
        warnings_or_errors.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

int identity_domain = 0;

std::optional<Device> makeDevice(const Instance &instance, const PhysicalDeviceCandidate &candidate,
                                 std::size_t family) {
  DeviceDescription description;
  description.required_features_13.synchronization2 = VK_TRUE;
  DeviceQueueRequest request;
  request.caller_id = "transient";
  request.required_flags = vk::QueueFlagBits::eCompute;
  request.allowed_family_indices = {family};
  description.queue_requests.push_back(request);
  const auto plan = resolveDevice(candidate, description);
  if (!plan)
    return std::nullopt;
  auto device = createDevice(instance, *plan);
  if (!device)
    return std::nullopt;
  return std::move(*device);
}

struct Gpu {
  const Device &device;
  Queue queue;
  CommandPool pool;
  std::vector<Fence> fences;
  std::uint64_t serial = 0;
};

// Records `record(native command buffer)`, submits it with a fresh Fence and returns the receipt
// without waiting: the application decides when to wait.
template <typename Record> std::optional<SubmissionReceipt> submitUse(Gpu &gpu, Record record) {
  auto command = gpu.pool.allocatePrimary();
  if (!command || !command->begin())
    return std::nullopt;
  record(static_cast<VkCommandBuffer>(command->nativeHandle()));
  if (!command->end())
    return std::nullopt;
  auto fence = createFence(gpu.device, {});
  if (!fence)
    return std::nullopt;
  gpu.fences.push_back(std::move(*fence));
  const std::array<const CommandBuffer *, 1> buffers{&*command};
  auto receipt = submitFenced(gpu.device, gpu.queue, gpu.fences.back(),
                              CompletionIdentity{&identity_domain, ++gpu.serial},
                              {.command_buffers = buffers});
  if (!receipt)
    return std::nullopt;
  // The command buffer may be freed with its pool only after completion; it is kept in the pool.
  return *receipt;
}

bool waitFor(const SubmissionReceipt &receipt) {
  const auto done = receipt.wait(std::numeric_limits<std::uint64_t>::max());
  return done && done->state == SubmissionCompletionState::completed;
}

void fillBuffer(VkCommandBuffer command, const Buffer &buffer) {
  vkCmdFillBuffer(command, buffer.nativeBuffer(), 0, VK_WHOLE_SIZE, 0x5A5A5A5AU);
}

void clearImage(VkCommandBuffer command, const Image &image) {
  // The application's own layout knowledge: a reused Image is transitioned from UNDEFINED.
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = 0;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image.nativeImage();
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &barrier);
  const VkClearColorValue color{{0.25F, 0.5F, 0.75F, 1.0F}};
  vkCmdClearColorImage(command, image.nativeImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color,
                       1, &barrier.subresourceRange);
}

BufferDescription bufferDescription(vk::DeviceSize size) {
  BufferDescription description;
  description.size = size;
  description.usage = vk::BufferUsageFlagBits::eTransferDst;
  description.allocation = bufferAllocationFor(BufferMemoryIntent::device_local);
  return description;
}
ImageDescription imageDescription(std::uint32_t width) {
  ImageDescription description;
  description.format = vk::Format::eR8G8B8A8Unorm;
  description.extent = vk::Extent3D{width, width, 1};
  description.usage = vk::ImageUsageFlagBits::eTransferDst;
  description.allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
  return description;
}

std::uint32_t liveAllocations(const Allocator &allocator) {
  const auto stats = queryMemoryStatistics(allocator);
  return stats ? stats->total.statistics.allocation_count : 0xFFFFFFFFU;
}

// Buffer pool: lifecycle, reuse, rules, trim, budget, reset, misuse.
int bufferTest(Gpu &gpu, const Allocator &allocator) {
  auto pool_result = createTransientBufferPool(allocator);
  auto other_result = createTransientBufferPool(allocator);
  if (!pool_result || !other_result)
    return blocked("transient Buffer pools");
  auto &pool = *pool_result;
  auto &other = *other_result;
  check(pool.valid() && pool.id() != 0 && pool.id() != other.id() && pool.pendingCount() == 0 &&
            pool.requireNoPending() && pool.description() != nullptr,
        "a new pool is valid, has its own identity and nothing pending");

  const auto base_allocations = liveAllocations(allocator);
  auto lease = pool.acquire(bufferDescription(4096));
  if (!lease)
    return blocked("first acquire");
  check(lease->valid() && !lease->reused() && lease->buffer() != nullptr &&
            lease->poolId() == pool.id() && lease->requested().size == 4096 &&
            pool.pendingCount() == 1 && liveAllocations(allocator) == base_allocations + 1,
        "a first acquire creates one native allocation and reports a lease");
  const auto native_one = lease->buffer()->nativeHandle();
  auto first_stats = pool.statistics();
  check(first_stats.leased_count == 1 && first_stats.leased_bytes >= 4096 &&
            first_stats.created_count == 1 && first_stats.reused_count == 0 &&
            first_stats.high_water_bytes == first_stats.leased_bytes,
        "statistics show one leased, one created");

  auto use = submitUse(gpu, [&](VkCommandBuffer c) { fillBuffer(c, *lease->buffer()); });
  if (!use)
    return blocked("submit a fill");
  const auto use_fence = static_cast<VkFence>(gpu.fences.back().nativeHandle());

  // Misuse leaves the lease valid.
  const std::array<SubmissionReceipt, 1> evidence{*use};
  auto foreign_lease = other.acquire(bufferDescription(4096));
  if (!foreign_lease)
    return blocked("foreign lease");
  check(hasError(pool.release(*foreign_lease, evidence), Error::lease_not_from_pool) &&
            foreign_lease->valid(),
        "a lease of another pool is refused and stays valid");
  check(hasError(pool.release(*lease, {}), Error::missing_completion) && lease->valid(),
        "release without receipts is refused (releaseUnused is the explicit alternative)");
  TransientBuffer empty;
  check(hasError(pool.release(empty, evidence), Error::already_released) &&
            hasError(pool.releaseUnused(empty), Error::already_released),
        "an empty lease cannot be released");

  // Park with real evidence. The pool does not wait and does not poll in release.
  if (!check(pool.release(*lease, evidence).has_value() && !lease->valid(),
             "release with a receipt parks the Buffer and empties the lease"))
    return EXIT_FAILURE;
  check(hasError(pool.release(*lease, evidence), Error::already_released),
        "a second release of the same lease is already_released");
  auto parked_stats = pool.statistics();
  check(parked_stats.parked_count == 1 && parked_stats.leased_count == 0 &&
            parked_stats.parked_bytes == first_stats.leased_bytes && pool.pendingCount() == 1 &&
            hasError(pool.requireNoPending(), Error::pending_resources) &&
            hasError(pool.reset(), Error::pending_resources),
        "parked resources count as pending and block reset");

  // Collect while the fence status is injected as NOT_READY: stays parked, nothing is reused.
  forced_fence = use_fence;
  forced_result = VK_NOT_READY;
  const auto not_ready = pool.collect(1);
  check(not_ready && not_ready->freed == 0 && not_ready->still_parked == 1 &&
            pool.statistics().free_count == 0,
        "collect before completion keeps the resource parked");
  auto unproven = pool.acquire(bufferDescription(4096));
  check(unproven && !unproven->reused() && unproven->buffer()->nativeHandle() != native_one &&
            liveAllocations(allocator) == base_allocations + 3,
        "an unproven resource is not reused: a new allocation is created instead");
  forced_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  const auto poll_error = pool.collect(2);
  check(!poll_error &&
            poll_error.error().code() == vk::make_error_code(vk::Result::eErrorOutOfHostMemory) &&
            pool.statistics().parked_count == 1,
        "a native poll error is returned unchanged and nothing moves");
  forced_result.reset();
  forced_fence = VK_NULL_HANDLE;

  if (!waitFor(*use))
    return blocked("real completion of the fill");
  const auto collected = pool.collect(3);
  check(collected && collected->freed == 1 && collected->still_parked == 0 &&
            pool.statistics().free_count == 1 && pool.statistics().parked_count == 0,
        "collect after real completion frees exactly the proven resource");

  // Reuse: same native handle, no new allocation. (`unproven` and `foreign_lease` hold two.)
  const auto before_reuse = liveAllocations(allocator);
  auto reused = pool.acquire(bufferDescription(4096));
  check(reused && reused->reused() && reused->buffer()->nativeHandle() == native_one &&
            liveAllocations(allocator) == before_reuse && pool.statistics().reused_count == 1 &&
            pool.statistics().created_count == 2,
        "the reused lease holds the earlier native handle and VMA shows no new allocation");

  // Compatibility: any difference is a new Buffer. Same description is reused.
  if (!check(pool.releaseUnused(*reused).has_value(), "releaseUnused frees at once"))
    return EXIT_FAILURE;
  auto bigger = pool.acquire(bufferDescription(4097));
  auto other_usage_description = bufferDescription(4096);
  other_usage_description.usage |= vk::BufferUsageFlagBits::eTransferSrc;
  auto other_usage = pool.acquire(other_usage_description);
  auto other_allocation_description = bufferDescription(4096);
  other_allocation_description.allocation =
      bufferAllocationFor(BufferMemoryIntent::host_random_access);
  auto other_allocation = pool.acquire(other_allocation_description);
  check(bigger && !bigger->reused() && other_usage && !other_usage->reused() && other_allocation &&
            !other_allocation->reused() && pool.statistics().free_count == 1,
        "different size, usage superset or allocation never reuses a free Buffer");
  auto again = pool.acquire(bufferDescription(4096));
  check(again && again->reused() && again->buffer()->nativeHandle() == native_one,
        "the identical description is reused");
  check(hasError(pool.acquire(bufferDescription(0)), Error::invalid_description),
        "size zero is invalid_description");

  // Size buckets.
  TransientBufferPoolDescription bucket_description;
  bucket_description.size_policy = TransientSizePolicy::power_of_two;
  auto bucket_result = createTransientBufferPool(allocator, bucket_description);
  if (!bucket_result)
    return blocked("power-of-two pool");
  auto &buckets = *bucket_result;
  auto thousand = buckets.acquire(bufferDescription(1000));
  if (!thousand)
    return blocked("bucket acquire");
  const auto bucket_handle = thousand->buffer()->nativeHandle();
  check(thousand->buffer()->configuration()->size == 1024 && thousand->requested().size == 1000,
        "a power-of-two pool creates the bucket size and records the requested size");
  check(buckets.releaseUnused(*thousand).has_value(), "bucket releaseUnused");
  auto six_hundred = buckets.acquire(bufferDescription(600));
  auto two_thousand = buckets.acquire(bufferDescription(2000));
  check(six_hundred && six_hundred->reused() &&
            six_hundred->buffer()->nativeHandle() == bucket_handle &&
            six_hundred->requested().size == 600 &&
            six_hundred->buffer()->configuration()->size == 1024 && two_thousand &&
            !two_thousand->reused() && two_thousand->buffer()->configuration()->size == 2048,
        "600 bytes reuses the 1024 bucket; 2000 bytes needs the 2048 bucket");
  check(hasError(buckets.acquire(bufferDescription((std::uint64_t{1} << 63) + 1)),
                 Error::invalid_description),
        "a size without a representable bucket is invalid_description");

  // Trim by generation, by bytes and all. Generations come from the application.
  auto trim_result = createTransientBufferPool(allocator);
  if (!trim_result)
    return blocked("trim pool");
  auto &trimmed = *trim_result;
  std::array<TransientBuffer, 3> held;
  for (std::size_t i = 0; i < held.size(); ++i) {
    auto acquired = trimmed.acquire(bufferDescription(1024 * (i + 1)));
    if (!acquired)
      return blocked("trim acquire");
    held[i] = std::move(*acquired);
  }
  const auto empty_collect = trimmed.collect(10);
  check(empty_collect && empty_collect->freed == 0, "collect with nothing parked is a no-op");
  check(trimmed.releaseUnused(held[0]).has_value(), "free #0 at generation 10");
  check(trimmed.collect(20).has_value() && trimmed.releaseUnused(held[1]).has_value() &&
            trimmed.releaseUnused(held[2]).has_value(),
        "free #1 and #2 at generation 20");
  const auto before_trim = trimmed.statistics();
  check(before_trim.free_count == 3 && before_trim.leased_count == 0,
        "three free resources before trim");
  const auto by_generation = trimmed.trim({TransientTrimMode::freed_before_generation, 15});
  check(by_generation && by_generation->destroyed == 1 && trimmed.statistics().free_count == 2 &&
            by_generation->destroyed_bytes ==
                before_trim.free_bytes - trimmed.statistics().free_bytes,
        "trim by generation destroys only resources freed before it");
  const auto by_bytes = trimmed.trim({TransientTrimMode::free_bytes_over, 0});
  check(by_bytes && by_bytes->destroyed == 2 && trimmed.statistics().free_count == 0,
        "trim to zero free bytes destroys the rest");
  check(hasError(trimmed.trim({std::bit_cast<TransientTrimMode>(std::uint8_t{77}), 0}),
                 Error::invalid_trim_policy),
        "an unknown trim mode is invalid_trim_policy");
  auto reacquired = trimmed.acquire(bufferDescription(1024));
  check(reacquired && !reacquired->reused() && trimmed.statistics().destroyed_count == 3,
        "a trimmed resource is gone: acquire creates a new one");
  check(trimmed.releaseUnused(*reacquired).has_value() &&
            trimmed.trim({TransientTrimMode::all, 0})->destroyed == 1,
        "trim all");

  // Budget: new creation fails by name; the application collects/trims; the pool never does.
  TransientBufferPoolDescription budget_description;
  auto probe = createTransientBufferPool(allocator);
  if (!probe)
    return blocked("budget probe pool");
  auto probe_lease = probe->acquire(bufferDescription(4096));
  if (!probe_lease)
    return blocked("budget probe acquire");
  const auto unit = probe->statistics().leased_bytes;
  if (!check(probe->releaseUnused(*probe_lease).has_value(), "probe release"))
    return EXIT_FAILURE;
  budget_description.byte_budget = 2 * unit;
  auto budget_result = createTransientBufferPool(allocator, budget_description);
  if (!budget_result)
    return blocked("budget pool");
  auto &budgeted = *budget_result;
  auto b1 = budgeted.acquire(bufferDescription(4096));
  auto b2 = budgeted.acquire(bufferDescription(4096));
  const auto created_before = budgeted.statistics().created_count;
  const auto b3 = budgeted.acquire(bufferDescription(4096));
  check(b1 && b2 && hasError(b3, Error::budget_exceeded) &&
            budgeted.statistics().created_count == created_before &&
            budgeted.statistics().leased_count == 2 &&
            budgeted.statistics().high_water_bytes == 2 * unit,
        "a third Buffer over the budget is budget_exceeded and the pool is unchanged");
  check(budgeted.releaseUnused(*b1).has_value(), "free one under budget");
  const auto different = budgeted.acquire(bufferDescription(8192));
  check(hasError(different, Error::budget_exceeded) && budgeted.statistics().free_count == 1,
        "a free Buffer that does not match is not trimmed implicitly");
  check(budgeted.trim({TransientTrimMode::all, 0}).has_value(), "the application trims");
  const auto fits = budgeted.acquire(bufferDescription(4096));
  check(fits.has_value() && !fits->reused(), "after trimming, a new Buffer fits the budget");
  check(budgeted.acquire(bufferDescription(4096)).has_value() == false,
        "and the next one is over budget again");

  // Reset: only without leased or parked resources, and it zeroes the totals.
  auto reset_result = createTransientBufferPool(allocator);
  if (!reset_result)
    return blocked("reset pool");
  auto &resettable = *reset_result;
  auto r1 = resettable.acquire(bufferDescription(512));
  if (!r1)
    return blocked("reset acquire");
  check(hasError(resettable.reset(), Error::pending_resources), "reset with a lease is refused");
  check(resettable.releaseUnused(*r1).has_value() && resettable.reset().has_value(),
        "reset succeeds with only free resources");
  const auto reset_stats = resettable.statistics();
  check(reset_stats.free_count == 0 && reset_stats.created_count == 0 &&
            reset_stats.high_water_bytes == 0 && resettable.pendingCount() == 0,
        "reset destroys free resources and zeroes statistics");

  // A moved-from pool is a named error.
  // NOLINTBEGIN(bugprone-use-after-move)
  const TransientBufferPool taken = std::move(other);
  check(!other.valid() && hasError(other.acquire(bufferDescription(64)), Error::invalid_pool) &&
            hasError(other.collect(0), Error::invalid_pool) &&
            hasError(other.trim({}), Error::invalid_pool) &&
            hasError(other.reset(), Error::invalid_pool) &&
            hasError(other.requireNoPending(), Error::invalid_pool) && taken.valid() &&
            other.pendingCount() == 0,
        "a moved-from pool answers invalid_pool");
  // NOLINTEND(bugprone-use-after-move)

  // Everything the GPU used is complete before the pools are destroyed.
  if (!check(pool.collect(4).has_value(), "final collect"))
    return EXIT_FAILURE;
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int imageTest(Gpu &gpu, const Allocator &allocator) {
  auto pool_result = createTransientImagePool(allocator);
  if (!pool_result)
    return blocked("transient Image pool");
  auto &pool = *pool_result;
  const auto base = liveAllocations(allocator);
  auto lease = pool.acquire(imageDescription(64));
  if (!lease)
    return blocked("Image acquire");
  check(lease->valid() && !lease->reused() && lease->knownLayout() == vk::ImageLayout::eUndefined &&
            liveAllocations(allocator) == base + 1,
        "a new Image reports its initial layout and creates one allocation");
  const auto native = lease->image()->nativeHandle();
  auto use = submitUse(gpu, [&](VkCommandBuffer c) { clearImage(c, *lease->image()); });
  if (!use)
    return blocked("submit an Image clear");
  const std::array<SubmissionReceipt, 1> evidence{*use};
  const auto use_fence = static_cast<VkFence>(gpu.fences.back().nativeHandle());
  if (!check(pool.release(*lease, evidence).has_value(), "release the Image with its receipt"))
    return EXIT_FAILURE;
  forced_fence = use_fence;
  forced_result = VK_NOT_READY;
  const auto pending = pool.collect(1);
  forced_result.reset();
  forced_fence = VK_NULL_HANDLE;
  check(pending && pending->freed == 0 && pending->still_parked == 1 &&
            pool.statistics().parked_count == 1,
        "an Image stays parked before completion");
  if (!waitFor(*use))
    return blocked("real completion of the Image clear");
  const auto done = pool.collect(2);
  check(done && done->freed == 1, "an Image is freed after real completion");

  const auto before = liveAllocations(allocator);
  auto reused = pool.acquire(imageDescription(64));
  check(reused && reused->reused() && reused->image()->nativeHandle() == native &&
            !reused->knownLayout().has_value() && liveAllocations(allocator) == before,
        "the reused Image is the same native handle, with an unknown layout and no new allocation");
  // The documented rule for a reused Image: transition from UNDEFINED again. Validation is silent.
  auto second = submitUse(gpu, [&](VkCommandBuffer c) { clearImage(c, *reused->image()); });
  if (!second)
    return blocked("second Image use");
  const std::array<SubmissionReceipt, 1> second_evidence{*second};
  check(pool.release(*reused, second_evidence).has_value() && waitFor(*second) &&
            pool.collect(3).has_value(),
        "a reused Image is usable again from UNDEFINED");

  // Compatibility: every field.
  auto smaller = pool.acquire(imageDescription(32));
  auto other_usage_description = imageDescription(64);
  other_usage_description.usage |= vk::ImageUsageFlagBits::eTransferSrc;
  auto other_usage = pool.acquire(other_usage_description);
  auto other_format_description = imageDescription(64);
  other_format_description.format = vk::Format::eB8G8R8A8Unorm;
  auto other_format = pool.acquire(other_format_description);
  check(smaller && !smaller->reused() && other_usage && !other_usage->reused() && other_format &&
            !other_format->reused() && pool.statistics().free_count == 1,
        "a different extent, usage or format never reuses a free Image");
  auto exact = pool.acquire(imageDescription(64));
  check(exact && exact->reused() && exact->image()->nativeHandle() == native,
        "the identical Image description is reused");

  // Image budget: an over-budget creation is rolled back and reported.
  auto budget_probe = createTransientImagePool(allocator);
  if (!budget_probe)
    return blocked("Image budget probe");
  auto probe_image = budget_probe->acquire(imageDescription(64));
  if (!probe_image)
    return blocked("Image budget probe acquire");
  const auto image_bytes = budget_probe->statistics().leased_bytes;
  TransientImagePoolDescription budget_description;
  budget_description.byte_budget = image_bytes;
  auto budget_result = createTransientImagePool(allocator, budget_description);
  if (!budget_result)
    return blocked("Image budget pool");
  auto first = budget_result->acquire(imageDescription(64));
  const auto live_before_rejected = liveAllocations(allocator);
  const auto creates_before_rejected = native_image_creates;
  const auto second_image = budget_result->acquire(imageDescription(64));
  check(first && hasError(second_image, Error::budget_exceeded) &&
            budget_result->statistics().leased_count == 1 &&
            budget_result->statistics().created_count == 2 &&
            budget_result->statistics().destroyed_count == 1 &&
            native_image_creates == creates_before_rejected + 1 &&
            liveAllocations(allocator) == live_before_rejected,
        "an Image over budget is created, destroyed again and reported by name");

  check(pool.collect(4).has_value(), "final Image collect");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

// Several receipts: ALL must be complete. Image misuse and a Buffer moved out of its lease.
int evidenceTest(Gpu &gpu, const Allocator &allocator) {
  auto buffers = createTransientBufferPool(allocator);
  auto images = createTransientImagePool(allocator);
  auto other_images = createTransientImagePool(allocator);
  if (!buffers || !images || !other_images)
    return blocked("evidence pools");
  auto lease = buffers->acquire(bufferDescription(2048));
  if (!lease)
    return blocked("evidence acquire");
  auto first = submitUse(gpu, [&](VkCommandBuffer c) { fillBuffer(c, *lease->buffer()); });
  auto second = submitUse(gpu, [&](VkCommandBuffer c) { fillBuffer(c, *lease->buffer()); });
  const auto second_fence = static_cast<VkFence>(gpu.fences.back().nativeHandle());
  if (!first || !second || !waitFor(*first) || !waitFor(*second))
    return blocked("two real submissions");
  const std::array<SubmissionReceipt, 2> both{*first, *second};
  if (!check(buffers->release(*lease, both).has_value(), "release with two receipts"))
    return EXIT_FAILURE;
  forced_fence = second_fence;
  forced_result = VK_NOT_READY;
  const auto partial = buffers->collect(1);
  check(partial && partial->freed == 0 && partial->still_parked == 1,
        "one pending receipt of two keeps the resource parked");
  forced_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  check(!buffers->collect(2) && buffers->statistics().parked_count == 1,
        "a poll error on the second receipt moves nothing");
  forced_result.reset();
  forced_fence = VK_NULL_HANDLE;
  const auto freed = buffers->collect(3);
  check(freed && freed->freed == 1, "all receipts complete frees it");

  // A Buffer moved out of its lease makes the lease invalid.
  auto again = buffers->acquire(bufferDescription(2048));
  if (!again)
    return blocked("acquire for the moved-out check");
  const auto accounted = buffers->statistics().leased_bytes;
  std::optional<Buffer> stolen;
  stolen.emplace(std::move(*again->buffer()));
  check(!again->valid() && hasError(buffers->releaseUnused(*again), Error::already_released) &&
            buffers->statistics().leased_bytes == accounted,
        "a Buffer moved out of a lease leaves an invalid lease and no accounting change");

  // Image misuse.
  auto image = images->acquire(imageDescription(16));
  auto foreign = other_images->acquire(imageDescription(16));
  if (!image || !foreign)
    return blocked("Image evidence leases");
  auto use = submitUse(gpu, [&](VkCommandBuffer c) { clearImage(c, *image->image()); });
  if (!use)
    return blocked("Image evidence use");
  const std::array<SubmissionReceipt, 1> evidence{*use};
  check(hasError(images->release(*foreign, evidence), Error::lease_not_from_pool) &&
            foreign->valid() && hasError(images->release(*image, {}), Error::missing_completion) &&
            image->valid(),
        "Image misuse is refused and leaves the lease valid");
  check(images->release(*image, evidence).has_value() && waitFor(*use) &&
            hasError(images->release(*image, evidence), Error::already_released) &&
            images->collect(1).has_value() && images->statistics().free_count == 1,
        "Image release, double release and collect");
  check(images->trim({TransientTrimMode::all, 0})->destroyed == 1 && images->reset().has_value() &&
            images->statistics().created_count == 0,
        "Image trim and reset");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

// The measurable use case: N frames of "acquire, use, release with a receipt, wait, collect".
int overheadTest(Gpu &gpu, const Allocator &allocator) {
  constexpr std::size_t frames = 32;
  const auto desc = bufferDescription(1U << 16);

  // Baseline: create and destroy a Buffer per frame.
  const auto creates_before_baseline = native_buffer_creates;
  for (std::size_t frame = 0; frame < frames; ++frame) {
    auto buffer = createBuffer(allocator, desc);
    if (!buffer)
      return blocked("baseline createBuffer");
    auto use = submitUse(gpu, [&](VkCommandBuffer c) { fillBuffer(c, *buffer); });
    if (!use || !waitFor(*use))
      return blocked("baseline use");
  }
  const auto baseline_creates = native_buffer_creates - creates_before_baseline;

  auto pool = createTransientBufferPool(allocator);
  if (!pool)
    return blocked("overhead pool");
  const auto creates_before_pool = native_buffer_creates;
  for (std::size_t frame = 0; frame < frames; ++frame) {
    auto lease = pool->acquire(desc);
    if (!lease)
      return blocked("pool acquire");
    auto use = submitUse(gpu, [&](VkCommandBuffer c) { fillBuffer(c, *lease->buffer()); });
    if (!use)
      return blocked("pool use");
    const std::array<SubmissionReceipt, 1> evidence{*use};
    if (!pool->release(*lease, evidence) || !waitFor(*use) || !pool->collect(frame))
      return blocked("pool release/collect");
  }
  const auto pooled_creates = native_buffer_creates - creates_before_pool;
  const auto stats = pool->statistics();
  std::printf("graphics.transient_allocator: note=native vmaCreateBuffer calls over %zu frames: "
              "create/destroy=%zu, pooled=%zu (reused %llu)\n",
              frames, baseline_creates, pooled_creates,
              static_cast<unsigned long long>(stats.reused_count));
  check(baseline_creates == frames && pooled_creates == 1 && stats.created_count == 1 &&
            stats.reused_count == frames - 1 && stats.free_count == 1,
        "the pool makes one native allocation for 32 frames, create/destroy makes 32");
  const auto live = queryMemoryStatistics(allocator);
  check(live && live->total.statistics.allocation_count >= 1,
        "one live allocation is the pooled one");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int exercise(const Instance &instance, const PhysicalDeviceCandidate &candidate,
             std::size_t family) {
  auto device = makeDevice(instance, candidate, family);
  if (!device)
    return blocked("a logical Device with synchronization2");
  auto allocator = createAllocator(instance, candidate, *device);
  if (!allocator)
    return blocked("VMA Allocator");
  const auto queue = device->queue("transient");
  if (!queue.valid())
    return blocked("the planned queue");
  CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(family);
  auto command_pool = createCommandPool(*device, pool_description);
  if (!command_pool)
    return blocked("a CommandPool");
  Gpu gpu{*device, queue, std::move(*command_pool), {}, 0};
  gpu.fences.reserve(256);
  if (const auto status = bufferTest(gpu, *allocator); status != EXIT_SUCCESS)
    return status;
  if (const auto status = imageTest(gpu, *allocator); status != EXIT_SUCCESS)
    return status;
  if (const auto status = evidenceTest(gpu, *allocator); status != EXIT_SUCCESS)
    return status;
  if (const auto status = overheadTest(gpu, *allocator); status != EXIT_SUCCESS)
    return status;
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int gpuTest() {
  const auto capabilities = queryInstanceCapabilities();
  if (!capabilities)
    return blocked("Vulkan loader capability query");
  if (!hasName(capabilities->available_layers, "VK_LAYER_KHRONOS_validation") ||
      !hasName(capabilities->available_extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
    return blocked("VK_LAYER_KHRONOS_validation and Debug Utils required");
  InstanceDescription description;
  description.api_version = VK_API_VERSION_1_3;
  description.application_name = "terreate-transient-allocator";
  description.required_layers = {"VK_LAYER_KHRONOS_validation"};
  description.debug_utils = DebugUtilsMode::required;
  const auto plan = resolveInstance(description, *capabilities);
  if (!plan || !plan->debugUtilsEnabled())
    return blocked("Vulkan 1.3 Instance with Debug Utils");
  ValidationRecorder recorder;
  auto instance = createInstance(*plan, terreate::DiagnosticSinkView::bind(recorder));
  if (!instance)
    return blocked("headless Vulkan Instance");

  // Prove that validation messages actually reach the recorder.
  const auto native_instance = static_cast<VkInstance>(instance->nativeHandle());
  const auto emit = reinterpret_cast<PFN_vkSubmitDebugUtilsMessageEXT>(
      vkGetInstanceProcAddr(native_instance, "vkSubmitDebugUtilsMessageEXT"));
  if (!emit)
    return blocked("Debug Utils callback cannot be probed");
  VkDebugUtilsMessengerCallbackDataEXT probe{
      VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT};
  probe.pMessageIdName = "terreate-transient-allocator-validation-probe";
  probe.pMessage = "test-only validation warning sent through Vulkan Debug Utils";
  emit(native_instance, VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT,
       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, &probe);
  if (!check(recorder.warnings_or_errors.load() == 1, "validation sink receives native probe"))
    return EXIT_FAILURE;
  recorder.warnings_or_errors.store(0);

  const auto candidates = queryPhysicalDevices(*instance);
  if (!candidates || candidates->empty())
    return blocked("headless PhysicalDevice inventory");
  std::size_t exercised = 0;
  for (const auto &candidate : *candidates) {
    const auto &properties = candidate.capabilities().properties;
    const auto &families = candidate.capabilities().queue_families;
    std::optional<std::size_t> chosen;
    for (std::size_t index = 0; index < families.size() && !chosen; ++index)
      if (families[index].queueCount != 0 &&
          (families[index].queueFlags & vk::QueueFlagBits::eCompute))
        chosen = index;
    if (!chosen) {
      std::printf("graphics.transient_allocator: note=SKIP %s has no compute queue family\n",
                  properties.deviceName.data());
      continue;
    }
    std::printf("graphics.transient_allocator: note=device %s, queue family %zu\n",
                properties.deviceName.data(), chosen.value_or(0));
    if (const auto status = exercise(*instance, candidate, chosen.value_or(0));
        status != EXIT_SUCCESS)
      return status;
    ++exercised;
  }
  if (exercised == 0)
    return blocked("no physical device with a compute queue family");
  std::puts("graphics.transient_allocator: note=every device with a compute queue family was "
            "exercised; nothing skipped");
  if (!check(recorder.warnings_or_errors.load() == 0,
             "no validation warnings/errors including teardown"))
    return EXIT_FAILURE;
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("graphics.transient_allocator: validation-layer=PASS");
  std::puts("graphics.transient_allocator: transient-allocator=PASS");
  return EXIT_SUCCESS;
}
} // namespace

// NOLINTBEGIN(bugprone-reserved-identifier)
extern "C" VkResult __real_vmaCreateBuffer(VmaAllocator, const VkBufferCreateInfo *,
                                           const VmaAllocationCreateInfo *, VkBuffer *,
                                           VmaAllocation *, VmaAllocationInfo *);
extern "C" VkResult __wrap_vmaCreateBuffer(VmaAllocator allocator,
                                           const VkBufferCreateInfo *buffer_info,
                                           const VmaAllocationCreateInfo *allocation_info,
                                           VkBuffer *buffer, VmaAllocation *allocation,
                                           VmaAllocationInfo *info) {
  ++native_buffer_creates;
  return __real_vmaCreateBuffer(allocator, buffer_info, allocation_info, buffer, allocation, info);
}
extern "C" VkResult __real_vmaCreateImage(VmaAllocator, const VkImageCreateInfo *,
                                          const VmaAllocationCreateInfo *, VkImage *,
                                          VmaAllocation *, VmaAllocationInfo *);
extern "C" VkResult __wrap_vmaCreateImage(VmaAllocator allocator,
                                          const VkImageCreateInfo *image_info,
                                          const VmaAllocationCreateInfo *allocation_info,
                                          VkImage *image, VmaAllocation *allocation,
                                          VmaAllocationInfo *info) {
  ++native_image_creates;
  return __real_vmaCreateImage(allocator, image_info, allocation_info, image, allocation, info);
}
extern "C" VkResult __real_vkGetFenceStatus(VkDevice, VkFence);
extern "C" VkResult __wrap_vkGetFenceStatus(VkDevice device, VkFence fence) {
  if (forced_result && forced_fence == fence)
    return *forced_result;
  return __real_vkGetFenceStatus(device, fence);
}
// NOLINTEND(bugprone-reserved-identifier)

int main(int argc, char **argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "gpu";
  if (mode == "cpu")
    return cpuTest();
  if (mode == "gpu") {
    test_name = "graphics.transient_allocator";
    return gpuTest();
  }
  std::fprintf(stderr, "usage: terreate_graphics_transient_allocator_tests [cpu|gpu]\n");
  return EXIT_FAILURE;
}
