#ifndef TERREATE_GRAPHICS_UPLOAD_BATCH_HPP
#define TERREATE_GRAPHICS_UPLOAD_BATCH_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <system_error>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/image.hpp>
#include <type_traits>
#include <utility>
#include <vector>

namespace terreate::graphics {

enum class UploadError : std::uint8_t {
  invalid_allocator = 1,
  empty_batch,
  invalid_destination,
  invalid_payload,
  missing_usage,
  invalid_range,
  unaligned_copy,
  allocator_mismatch,
  overlapping_writes,
  allocation_failed,
  invalid_batch,
  invalid_device,
  invalid_command_buffer,
  not_recording,
  parent_mismatch,
  protected_recording,
  unsupported_image,
  unsupported_layout,
  invalid_image_region,
  invalid_image_footprint,
  overlapping_image_regions,
  conflicting_image_layouts,
};

[[nodiscard]] const std::error_category &upload_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(UploadError error) noexcept;

struct BufferUploadItem {
  // Borrowed until recordUploadBatch returns. The caller owns all targets and
  // must keep them alive through every GPU use, including after submission.
  const Buffer *destination = nullptr;
  vk::DeviceSize destination_offset = 0;
  // Copied into staging during prepareUploadBatch; never retained as a span.
  std::span<const std::byte> bytes{};
};

/// A `BufferUploadItem` for the bytes of a typed contiguous range (the application's vertex or
/// index data: a `std::array`, a `std::vector` or a `std::span`), written at `destination_offset`
/// of `destination`. The bytes are copied during `prepareUploadBatch`, so `data` only has to live
/// until then (a temporary container is refused: the item would point into it after the
/// statement; a `std::span` of a living container is allowed). The element type must be trivially
/// copyable.
template <std::ranges::contiguous_range Range>
  requires std::ranges::sized_range<Range> &&
           (std::is_lvalue_reference_v<Range> || std::ranges::borrowed_range<Range>)
[[nodiscard]] BufferUploadItem uploadItem(const Buffer &destination, Range &&data,
                                          vk::DeviceSize destination_offset = 0) noexcept {
  using Element = std::ranges::range_value_t<Range>;
  static_assert(std::is_trivially_copyable_v<Element>, "uploaded data must be trivially copyable");
  BufferUploadItem item;
  item.destination = &destination;
  item.destination_offset = destination_offset;
  item.bytes =
      std::as_bytes(std::span<const Element>{std::ranges::data(data), std::ranges::size(data)});
  return item;
}

[[nodiscard]] inline BufferAllocationDescription defaultUploadStagingAllocation() noexcept {
  return bufferAllocationFor(BufferMemoryIntent::host_sequential_write);
}

/// Bounded Phase B: 2D, sample-count 1, one layer per operation, with explicit
/// VkBufferImageCopy2 pitch and mip/extent, for these color formats:
/// - uncompressed single-plane: R8, R8G8 and R8G8B8A8 as UNORM and SRGB, R16, R16G16 and
///   R16G16B16A16 UNORM, and R32, R32G32 and R32G32B32A32 SFLOAT (a block is one texel, its size
///   from the Vulkan-Hpp format traits);
/// - block-compressed with 4x4 blocks (#325): BC1 RGB, BC3, BC7, ETC2 RGB8 and ETC2 RGBA8 (UNORM
/// and
///   SRGB), ASTC 4x4 (UNORM and SRGB), BC4 UNORM and BC5 UNORM. The allow-list is explicit: other
///   compressed formats stay refused.
/// Multi-plane, 3D, depth/stencil, packed and integer formats stay refused.
/// For a block format the footprint is counted in blocks: the number of blocks covering the region
/// (`ceil(extent / block extent)` per axis) times the block size, with `bufferRowLength` and
/// `bufferImageHeight` in texels and multiples of the block extent. A region starts on a block
/// boundary and has a whole number of blocks per axis unless it reaches the end of the mip level
/// (a 5x3 level is one region of 2x1 blocks). The staging offset is a multiple of the block size
/// (the texel size when uncompressed) and of 4.
/// The input region's bufferOffset must be zero: prepare assigns its own
/// staging offset. The byte span must have exactly the footprint in blocks
/// (texels when uncompressed) times the block (texel) size. No image layout
/// transition is invented or recorded.
/// Destination is borrowed and must survive recording + all GPU use.
struct ImageUploadItem {
  const Image *destination = nullptr;
  vk::ImageLayout copy_layout = vk::ImageLayout::eTransferDstOptimal;
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  // Exact accessible footprint, including any inter-row padding; copied
  // during prepare and never retained.
  std::span<const std::byte> bytes{};
};

struct UploadBatchDescription {
  std::span<const BufferUploadItem> buffers{};
  // Caller-overridable; the chosen description and actual memory properties
  // are observable on PreparedUploadBatch and its staging Buffer.
  BufferAllocationDescription staging_allocation = defaultUploadStagingAllocation();
  // Appended to preserve existing Phase A positional aggregate initialization.
  std::span<const ImageUploadItem> images{};
};

struct PreparedBufferUpload {
  const Buffer *destination = nullptr;
  vk::DeviceSize staging_offset = 0;
  vk::DeviceSize destination_offset = 0;
  vk::DeviceSize size = 0;
};

struct PreparedImageUpload {
  const Image *destination = nullptr;
  // Detect accidental replacement of a borrowed Image wrapper after prepare.
  VkImage expected_image = VK_NULL_HANDLE;
  vk::ImageLayout copy_layout = vk::ImageLayout::eTransferDstOptimal;
  // Snapshotted native region; bufferOffset is the EFFECTIVE staging offset.
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  vk::DeviceSize payload_bytes = 0;
};

/// Move-only owner of the Staging Buffer plus snapshots of the copy commands.
/// Target resources and Allocator are only borrowed. A recorded command may
/// reference staging until ALL submitted GPU uses complete: destroying or
/// displacing this owner early is a caller contract violation, not tracked.
///
/// After a successful explicit submit(), move this owner into the caller's
/// RetirementQueue using the REAL SubmissionReceipt(s) for every GPU use.
/// If submission fails, keep staging alive and perform explicit recovery.
/// No implicit submit, wait, completion token, global resource tracker, or
/// destructor wait is implemented. Native device/parent lifetime is borrowed.
/// The move/destructor contract satisfies RetirementQueue::retire() requirements.
class PreparedUploadBatch final {
public:
  PreparedUploadBatch() = delete;
  PreparedUploadBatch(const PreparedUploadBatch &) = delete;
  PreparedUploadBatch &operator=(const PreparedUploadBatch &) = delete;
  PreparedUploadBatch(PreparedUploadBatch &&) noexcept = default;
  PreparedUploadBatch &operator=(PreparedUploadBatch &&) noexcept = default;
  ~PreparedUploadBatch() = default;

  [[nodiscard]] bool valid() const noexcept {
    return staging_ && staging_->valid() && (!copies_.empty() || !images_.empty());
  }
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] const Buffer *stagingBuffer() const noexcept {
    if (!staging_.has_value())
      return nullptr;
    const Buffer *buffer = &*staging_;
    return buffer->valid() && (!copies_.empty() || !images_.empty()) ? buffer : nullptr;
  }
  [[nodiscard]] std::span<const PreparedBufferUpload> copies() const noexcept {
    return valid() ? std::span<const PreparedBufferUpload>{copies_}
                   : std::span<const PreparedBufferUpload>{};
  }
  [[nodiscard]] std::span<const PreparedImageUpload> images() const noexcept {
    return valid() ? std::span<const PreparedImageUpload>{images_}
                   : std::span<const PreparedImageUpload>{};
  }
  [[nodiscard]] const BufferAllocationDescription *requestedStagingAllocation() const noexcept {
    return valid() ? &requested_allocation_ : nullptr;
  }

private:
  PreparedUploadBatch(Buffer &&staging, std::vector<PreparedBufferUpload> &&copies,
                      std::vector<PreparedImageUpload> &&images,
                      BufferAllocationDescription requested) noexcept
      : staging_(std::in_place, std::move(staging)), copies_(std::move(copies)),
        images_(std::move(images)), requested_allocation_(requested) {}

  std::optional<Buffer> staging_{};
  std::vector<PreparedBufferUpload> copies_{};
  std::vector<PreparedImageUpload> images_{};
  BufferAllocationDescription requested_allocation_{};

  friend auto prepareUploadBatch(const Allocator &, const UploadBatchDescription &)
      -> terreate::Result<PreparedUploadBatch>;
};

/// Validates Buffer and bounded Image regions (uncompressed and block-compressed) and exact Image
/// byte footprints before allocating. Staging offsets are generated explicitly. Copies every byte
/// span into one host-visible VMA staging Buffer and performs explicit map -> copy -> flush ->
/// unmap; no input span is retained. Native Buffer creation, mapping and flush failures propagate
/// unchanged; caller-owned targets are never modified and no GPU work is recorded.
[[nodiscard]] auto prepareUploadBatch(const Allocator &allocator,
                                      const UploadBatchDescription &description)
    -> terreate::Result<PreparedUploadBatch>;

/// Prevalidates the complete batch, then records one vkCmdCopyBuffer2 per
/// Buffer item and one vkCmdCopyBufferToImage2 per Image item through #264.
/// No layout transitions, barriers, queue selection, submit or waiting.
/// All destination Buffer wrappers must remain stable between prepare/record.
/// Device ownership of Buffers is not observable through Buffer::nativeDevice:
/// the application must supply the correct Device and compatible Queue.
/// Native vkCmd* calls return void and command recording is NOT transactional.
[[nodiscard]] auto recordUploadBatch(const Device &device, const CommandBuffer &command,
                                     const PreparedUploadBatch &batch) -> terreate::Result<void>;

} // namespace terreate::graphics

namespace std {
template <> struct is_error_code_enum<terreate::graphics::UploadError> : true_type {};
} // namespace std

#endif // TERREATE_GRAPHICS_UPLOAD_BATCH_HPP
