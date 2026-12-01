#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_COMPRESSED_IMAGE_UPLOAD_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_COMPRESSED_IMAGE_UPLOAD_HPP

#include <cstddef>
#include <cstdint>
#include <system_error>
#include <vector>

#include <terreate/asset/compressed_image.hpp>
#include <terreate/core/result.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/upload_batch.hpp>
#include <terreate/integration/asset_graphics/image_upload.hpp>

/// Uploads an `asset::CompressedImageData` (block-compressed texels, for example the result of the
/// Basis Universal transcoder) to the GPU, through the public APIs only (#325, step 3). It has the
/// same explicit steps as the uncompressed image upload (`image_upload.hpp`), and nothing in them
/// records a command, submits work, waits, creates an `ImageView` or a `Sampler`, generates mips or
/// transitions a layout (unless `LayoutTransition` is named):
///
/// 1. `planCompressedImageUpload` describes the conversion on the CPU. The result,
///    `CompressedImageUploadPlan`, is the observable effective state: the Vulkan format, the image
///    description, the copy layout and one copy region per (mip, layer, face).
/// 2. `createImage` creates the `graphics::Image` the plan describes.
/// 3. `compressedImageUploadItems` gives the `graphics::ImageUploadItem` values the application
///    hands to `graphics::prepareUploadBatch`.
///
/// Optional: `checkCompressedFormatSupport` asks whether a device can sample the format (CPU only),
/// and `recordCompressedImageUploadTransition` records the opt-in barrier to the sampled layout.
///
/// **No mip generation.** Block data cannot be filtered on the CPU or blitted on the GPU, so every
/// level of the data is uploaded as it is (generate the levels before the transcode, or store them
/// in the file). There is no option for it in the description.
///
/// **Faces and layers.** The image is a 2D image whose `array_layers` is `layers * faces`. Image
/// array layer `layer * faces + face` holds face `face` of layer `layer`: layers are consecutive
/// groups of `faces` array layers, and inside a group the faces keep the order of the data (for a
/// cube map: +X, -X, +Y, -Y, +Z, -Z, which is also the face order of a Vulkan cube map and the
/// layer order of a cube-map-array view). When the data has **six faces** the plan sets
/// `graphics::ImageDescription::flags` to `vk::ImageCreateFlagBits::eCubeCompatible` automatically
/// (and to nothing otherwise; the application cannot choose, because six faces are a cube and one
/// face never is), so `graphics::createImageView` accepts an `eCube` view of six layers and, with
/// the `imageCubeArray` feature enabled, an `eCubeArray` view of a multiple of six layers;
/// `e2DArray` and `e2D` views work either way. Creating views is the application's choice and is
/// not done here.
///
/// The application keeps the timing, the queue, the barriers (the plan states the layout the copy
/// needs; record the transitions with `graphics::imageBarrier`) and the retirement. The convenience
/// layer for compressed data is `compressed_image_upload_convenience.hpp`
/// (`submitCompressedImageUpload`, `uploadCompressedImageBlocking`); `image_upload_convenience.hpp`
/// does not handle it.
namespace terreate::integration::asset_graphics {

/// What to create and how. Plain data with documented defaults.
struct CompressedImageUploadDescription {
  /// Usage added to the image. `eTransferDst` and `eSampled` are always set; add for example
  /// `eTransferSrc` to read it back.
  vk::ImageUsageFlags extra_usage{};
  /// Memory of the image. The default (VMA automatic selection of an optimally tiled image) is
  /// device local where the device has such memory.
  graphics::ImageAllocationDescription allocation{};
  /// The layout transition the plan states after the upload. `none` (the default) states no
  /// transition; `shader_read_only` states a barrier to `eShaderReadOnlyOptimal`.
  LayoutTransition layout_transition = LayoutTransition::none;
  /// Only with `LayoutTransition::shader_read_only`: the pipeline stages that read the image after
  /// the transition (the destination stage of the barrier). Empty is `unsupported_option` when a
  /// transition is requested. Ignored with `none`.
  vk::PipelineStageFlags2 consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;
};

/// One (mip, layer, face) of the image: where its bytes are in `CompressedImageData::data` and the
/// native copy region that places them.
struct CompressedImageUploadSubresource {
  /// The mip level.
  std::uint32_t mip = 0;
  /// The layer of the data.
  std::uint32_t layer = 0;
  /// The face of the layer (0 when the data has one face).
  std::uint32_t face = 0;
  /// Byte offset of the image's first block in `CompressedImageData::data`.
  std::size_t data_offset = 0;
  /// Number of bytes uploaded: exactly `asset::imageByteSize` of the level extent (whole blocks,
  /// tightly packed).
  std::size_t byte_count = 0;
  /// The region handed to `graphics::prepareUploadBatch`: color aspect, this mip, array layer
  /// `layer * faces + face` (one layer), the extent of the level in texels (not rounded up to
  /// blocks: a 5x3 level has extent 5x3 and reaches the edge of the level, which Vulkan allows),
  /// `bufferRowLength` = blocks per row times the block width (a multiple of the block extent, in
  /// texels), `bufferImageHeight` 0. `bufferOffset` is 0 because `prepareUploadBatch` chooses its
  /// own staging offset (a multiple of the block size and of 4).
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
};

/// The result of `planCompressedImageUpload`: everything that will be created and uploaded, as
/// plain values the application can inspect, copy and edit before the next step. No Vulkan object
/// exists yet, and the plan holds no texel data: the upload items borrow the bytes from the
/// `CompressedImageData` the plan was made from (see `compressedImageUploadItems`).
struct CompressedImageUploadPlan {
  /// The Vulkan format (see `planCompressedImageUpload` for the mapping).
  vk::Format format = vk::Format::eUndefined;
  /// The `asset::CompressedFormat` of the data the plan was made from.
  asset::CompressedFormat source_format = asset::CompressedFormat::bc7_rgba;
  /// The color interpretation of the data the plan was made from.
  asset::ColorInterpretation interpretation = asset::ColorInterpretation::srgb;
  /// The layers of the data (`image.array_layers == layers * faces`).
  std::uint32_t layers = 1;
  /// The faces per layer of the data: 1, or 6 for a cube map.
  std::uint32_t faces = 1;
  /// The image `createImage` will create: format, extent, `mip_levels`, `array_layers`, 2D, one
  /// sample, optimal tiling, usage (always `eTransferDst | eSampled` plus the extra usage),
  /// undefined initial layout and the allocation. `flags` is `eCubeCompatible` when `faces == 6`
  /// and empty otherwise (see the faces note above).
  graphics::ImageDescription image;
  /// The layout the copy requires: `eTransferDstOptimal`. Before `graphics::recordUploadBatch` the
  /// application must move every subresource from `eUndefined` to this layout with
  /// `graphics::imageBarrier`, and after the upload to the layout it needs next.
  vk::ImageLayout copy_layout = vk::ImageLayout::eTransferDstOptimal;
  /// One entry per (mip, layer, face), array-layer-major: array layer 0 with mips 0..n-1, then
  /// array layer 1, and so on (array layer = `layer * faces + face`). Every level of the data is
  /// uploaded as it is.
  std::vector<CompressedImageUploadSubresource> subresources;
  /// The transition the description named; `none` by default.
  LayoutTransition layout_transition = LayoutTransition::none;
  /// The layout every subresource is in once the upload batch and, if requested, the transition
  /// have executed: `copy_layout` with `none`, `eShaderReadOnlyOptimal` with `shader_read_only`.
  vk::ImageLayout final_layout = vk::ImageLayout::eTransferDstOptimal;
  /// The barrier descriptions the transition implies, for `graphics::imageBarrier` (empty with
  /// `none`). With `shader_read_only` there is exactly one, covering every mip and array layer:
  /// `eTransferDstOptimal` to `eShaderReadOnlyOptimal`, `eTransfer`/`eTransferWrite` to the
  /// description's `consumer_stages`/`eShaderSampledRead`, no queue family ownership transfer. The
  /// scope is one queue and one submission order, as for `ImageUploadPlan::transition_barriers`.
  /// The application may change `dst_stage` before recording; any other edit makes the plan
  /// inconsistent (`plan_mismatch`).
  std::vector<graphics::ImageBarrierDescription> transition_barriers;
};

/// The failures of this part of the Integration. An image that fails `asset::validate` is not in
/// this list: its `asset::CompressedImageError` is returned unchanged (for example
/// `interpretation_not_allowed` for sRGB data in a one- or two-channel format). Errors of
/// `graphics::createImage` and `graphics::recordBarriers` are also returned unchanged. Values
/// start at 1; new values are appended.
enum class CompressedImageUploadError : std::uint8_t {
  /// The format and color interpretation have no Vulkan format. `asset::validate` rejects the
  /// combinations a format cannot express first, so this is a second line of defense for a format
  /// value that is not defined.
  no_vulkan_format = 1,
  /// A size does not fit its Vulkan field (a row longer than 2^31 - 1 bytes, or more array layers
  /// than 2^32 - 1).
  size_overflow,
  /// A choice holds a value that is not defined (`layout_transition`) or a required field is empty
  /// (`consumer_stages` with a transition).
  unsupported_option,
  /// A plan is not self-consistent, or the data or the `Image` is not the one the plan was made
  /// for.
  plan_mismatch,
  /// `recordCompressedImageUploadTransition` was given a plan made without a transition
  /// (`LayoutTransition::none`): there is nothing to record.
  no_transition,
  /// `checkCompressedFormatSupport`: the device does not support the plan's format as a sampled
  /// image and transfer destination with optimal tiling (or the properties are those of another
  /// format).
  format_unsupported,
  /// `uploadCompressedImageBlocking` (`compressed_image_upload_convenience.hpp`): the fence did
  /// not signal within the timeout.
  wait_timeout,
};

/// The category of CompressedImageUploadError codes (name
/// "terreate.integration.asset_graphics.compressed_image_upload").
[[nodiscard]] auto compressed_image_upload_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a CompressedImageUploadError.
[[nodiscard]] auto make_error_code(CompressedImageUploadError error) noexcept -> std::error_code;

/// Step 1, CPU only: describes how `image` becomes a Vulkan image and its copy regions. Nothing is
/// created and no Vulkan function is called.
///
/// Checks run in this order: `asset::validate(image)` (its error is returned unchanged), the
/// choices (`unsupported_option`), the format (`no_vulkan_format`), the sizes (`size_overflow`).
/// Nothing is repaired.
///
/// Format mapping, by `asset::CompressedFormat` and color interpretation (`srgb` gives the SRGB
/// variant; `linear` and `normal_map` give the UNORM variant; a format with no sRGB variant is
/// never given `srgb`, because `asset::validate` refuses that combination):
///
/// - rgba8 (uncompressed, one texel per block): R8G8B8A8_SRGB / R8G8B8A8_UNORM, as the uncompressed
///   upload;
/// - bc1_rgb: BC1_RGB_SRGB_BLOCK / BC1_RGB_UNORM_BLOCK;
/// - bc3_rgba: BC3_SRGB_BLOCK / BC3_UNORM_BLOCK;
/// - bc4_r: BC4_UNORM_BLOCK (linear and normal_map only);
/// - bc5_rg: BC5_UNORM_BLOCK (linear and normal_map only);
/// - bc7_rgba: BC7_SRGB_BLOCK / BC7_UNORM_BLOCK;
/// - etc2_rgb: ETC2_R8G8B8_SRGB_BLOCK / ETC2_R8G8B8_UNORM_BLOCK;
/// - etc2_rgba: ETC2_R8G8B8A8_SRGB_BLOCK / ETC2_R8G8B8A8_UNORM_BLOCK;
/// - astc_4x4_rgba: ASTC_4x4_SRGB_BLOCK / ASTC_4x4_UNORM_BLOCK.
///
/// The alpha mode is not part of the plan (Vulkan has no such property). Whether the device
/// supports the format for these usages is not checked here (`checkCompressedFormatSupport` with
/// `graphics::queryFormatProperties`); `createImage` reports what the device refuses. Allocation
/// failure throws `std::bad_alloc`.
[[nodiscard]] auto
planCompressedImageUpload(const asset::CompressedImageData &image,
                          const CompressedImageUploadDescription &description = {})
    -> terreate::Result<CompressedImageUploadPlan>;

/// Step 2: creates the image the plan describes with `graphics::createImage`, exactly as
/// `plan.image` says. No data is copied, no GPU work is recorded and no `ImageView` or `Sampler` is
/// created; the image is in `eUndefined`. A plan that is not self-consistent gives
/// `CompressedImageUploadError::plan_mismatch`; creation errors are returned unchanged.
[[nodiscard]] auto createImage(const graphics::Allocator &allocator,
                               const CompressedImageUploadPlan &plan)
    -> terreate::Result<graphics::Image>;

/// Step 3: the upload items for `graphics::prepareUploadBatch`, one per entry of
/// `plan.subresources`, each with `plan.copy_layout`. The items borrow from the arguments: `bytes`
/// points into `image.data` and `destination` is `&destination`. Keep `image` alive and unchanged
/// until `graphics::prepareUploadBatch` has returned (it copies the bytes into staging and keeps no
/// span), and keep `destination` alive and in place through every GPU use.
/// `CompressedImageUploadError::plan_mismatch` when `image` is not the one the plan was made from
/// (format mapping, extent, levels, layers, faces or any subresource range differs), the plan is
/// not self-consistent or `destination` is invalid or not the image created from the plan; the
/// `asset::CompressedImageError` of `asset::validate(image)` when the data is not valid.
[[nodiscard]] auto compressedImageUploadItems(const CompressedImageUploadPlan &plan,
                                              const asset::CompressedImageData &image,
                                              const graphics::Image &destination)
    -> terreate::Result<std::vector<graphics::ImageUploadItem>>;

/// Optional step 4, recording only: records the barrier of `plan.transition_barriers` for `image`
/// with `graphics::recordBarriers` (one `vkCmdPipelineBarrier2`), moving every subresource from the
/// copy layout to `plan.final_layout`. Record it after `graphics::recordUploadBatch` in the same
/// command buffer; the image must be in `plan.copy_layout` then. It does not submit, wait, create
/// or retire anything and does not transfer queue family ownership.
///
/// The equivalent lower-level code, with `range` covering every mip and array layer:
///
/// ```
/// graphics::ImageBarrierDescription barrier;
/// barrier.src_stage = vk::PipelineStageFlagBits2::eTransfer;
/// barrier.src_access = vk::AccessFlagBits2::eTransferWrite;
/// barrier.dst_stage = vk::PipelineStageFlagBits2::eFragmentShader;
/// barrier.dst_access = vk::AccessFlagBits2::eShaderSampledRead;
/// barrier.old_layout = vk::ImageLayout::eTransferDstOptimal;
/// barrier.new_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
/// barrier.subresource_range = range;
/// graphics::recordImageBarrier(device, command, image, barrier);
/// ```
///
/// Errors: `CompressedImageUploadError::no_transition` when the plan states none;
/// `plan_mismatch` when the plan is not self-consistent or `image` is invalid or not the image
/// created from the plan; the errors of `graphics::recordBarriers` otherwise.
[[nodiscard]] auto recordCompressedImageUploadTransition(const graphics::Device &device,
                                                         const graphics::CommandBuffer &command,
                                                         const CompressedImageUploadPlan &plan,
                                                         const graphics::Image &image)
    -> terreate::Result<void>;

/// Whether the device can sample and copy into the plan's format: `properties` (from
/// `graphics::queryFormatProperties` for `plan.format`) must support `eSampledImage` and
/// `eTransferDst` with optimal tiling. `CompressedImageUploadError::format_unsupported` otherwise.
/// CPU only. Not done by the plan, because only the application holds the device.
[[nodiscard]] auto checkCompressedFormatSupport(const CompressedImageUploadPlan &plan,
                                                const graphics::FormatProperties &properties)
    -> terreate::Result<void>;

} // namespace terreate::integration::asset_graphics

namespace std {
/// Lets CompressedImageUploadError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::CompressedImageUploadError>
    : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_COMPRESSED_IMAGE_UPLOAD_HPP
