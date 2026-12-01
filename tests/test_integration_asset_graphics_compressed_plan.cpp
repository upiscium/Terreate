// #325 step 3: planCompressedImageUpload is CPU only. It builds the observable plan from an
// asset::CompressedImageData: the Vulkan format (sRGB and linear variants), the image
// description, the copy layout, one copy region per (mip, layer, face) with its byte offset and
// count, and the named errors. checkCompressedFormatSupport is CPU only too. No Vulkan Instance
// or device is created; no OS- or linker-specific mechanism is used. (The checks that need an
// image or an allocator, such as plan_mismatch on an edited plan, are in the GPU test
// integration.asset_graphics.compressed.)
#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>
#include <terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

using asset::ColorInterpretation;
using asset::CompressedFormat;

const char *test_name = "integration.asset_graphics.compressed_plan";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

static_assert(std::is_error_code_enum_v<ag::CompressedImageUploadError>);
static_assert(static_cast<int>(ag::CompressedImageUploadError::no_vulkan_format) == 1 &&
              static_cast<int>(ag::CompressedImageUploadError::size_overflow) == 2 &&
              static_cast<int>(ag::CompressedImageUploadError::unsupported_option) == 3 &&
              static_cast<int>(ag::CompressedImageUploadError::plan_mismatch) == 4 &&
              static_cast<int>(ag::CompressedImageUploadError::no_transition) == 5 &&
              static_cast<int>(ag::CompressedImageUploadError::format_unsupported) == 6 &&
              static_cast<int>(ag::CompressedImageUploadError::wait_timeout) == 7);

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

struct Shape {
  std::uint32_t width = 4;
  std::uint32_t height = 4;
  std::uint32_t levels = 1;
  std::uint32_t layers = 1;
  std::uint32_t faces = 1;
};

// A valid CompressedImageData of the given shape with a deterministic byte pattern. Any bytes are
// valid block data for an upload.
asset::CompressedImageData makeData(CompressedFormat format, ColorInterpretation interpretation,
                                    const Shape &shape) {
  asset::CompressedImageData data;
  data.format = format;
  data.interpretation = interpretation;
  data.alpha = asset::hasAlpha(format) ? asset::AlphaMode::straight : asset::AlphaMode::none;
  data.extent = {shape.width, shape.height, 1};
  data.layers = shape.layers;
  data.faces = shape.faces;
  std::size_t offset = 0;
  for (std::uint32_t level = 0; level < shape.levels; ++level) {
    const auto extent = asset::mipExtent(data.extent, level);
    const std::size_t one = asset::imageByteSize(format, extent.width, extent.height).value_or(0);
    const std::size_t length = one * shape.layers * shape.faces;
    data.levels.push_back({offset, length});
    offset += length;
  }
  data.data.resize(offset);
  for (std::size_t i = 0; i < offset; ++i)
    data.data[i] = static_cast<std::byte>((i * 31U + 7U) & 255U);
  return data;
}

// The mapping table: every CompressedFormat with the interpretations it allows, and the refusals.
void mappingTable() {
  struct Row {
    CompressedFormat format;
    vk::Format linear;
    vk::Format srgb; // eUndefined: the format has no sRGB variant
  };
  const std::array rows{
      Row{CompressedFormat::rgba8, vk::Format::eR8G8B8A8Unorm, vk::Format::eR8G8B8A8Srgb},
      Row{CompressedFormat::bc1_rgb, vk::Format::eBc1RgbUnormBlock, vk::Format::eBc1RgbSrgbBlock},
      Row{CompressedFormat::bc3_rgba, vk::Format::eBc3UnormBlock, vk::Format::eBc3SrgbBlock},
      Row{CompressedFormat::bc4_r, vk::Format::eBc4UnormBlock, vk::Format::eUndefined},
      Row{CompressedFormat::bc5_rg, vk::Format::eBc5UnormBlock, vk::Format::eUndefined},
      Row{CompressedFormat::bc7_rgba, vk::Format::eBc7UnormBlock, vk::Format::eBc7SrgbBlock},
      Row{CompressedFormat::etc2_rgb, vk::Format::eEtc2R8G8B8UnormBlock,
          vk::Format::eEtc2R8G8B8SrgbBlock},
      Row{CompressedFormat::etc2_rgba, vk::Format::eEtc2R8G8B8A8UnormBlock,
          vk::Format::eEtc2R8G8B8A8SrgbBlock},
      Row{CompressedFormat::astc_4x4_rgba, vk::Format::eAstc4x4UnormBlock,
          vk::Format::eAstc4x4SrgbBlock},
  };
  for (const auto &row : rows) {
    const std::string name = std::to_string(static_cast<int>(row.format));
    const auto linear =
        ag::planCompressedImageUpload(makeData(row.format, ColorInterpretation::linear, {}));
    check(linear && linear->format == row.linear && linear->image.format == row.linear &&
              linear->source_format == row.format &&
              linear->interpretation == ColorInterpretation::linear,
          "format " + name + ": linear maps to the UNORM format");
    if (row.srgb == vk::Format::eUndefined) {
      check(hasError(
                ag::planCompressedImageUpload(makeData(row.format, ColorInterpretation::srgb, {})),
                asset::CompressedImageError::interpretation_not_allowed),
            "format " + name + ": srgb is refused by name (no sRGB variant), not changed");
    } else {
      const auto srgb =
          ag::planCompressedImageUpload(makeData(row.format, ColorInterpretation::srgb, {}));
      check(srgb && srgb->format == row.srgb && srgb->image.format == row.srgb,
            "format " + name + ": srgb maps to the SRGB format");
    }
    if (asset::interpretationAllowed(row.format, ColorInterpretation::normal_map)) {
      const auto normal =
          ag::planCompressedImageUpload(makeData(row.format, ColorInterpretation::normal_map, {}));
      check(normal && normal->format == row.linear,
            "format " + name + ": normal_map maps to the UNORM format");
    } else {
      check(hasError(ag::planCompressedImageUpload(
                         makeData(row.format, ColorInterpretation::normal_map, {})),
                     asset::CompressedImageError::interpretation_not_allowed),
            "format " + name + ": normal_map needs two components");
    }
  }
}

// One entry per (mip, layer, face): offsets, byte counts and regions of a 10x6 BC7 image whose
// levels are not multiples of the block size (10x6, 5x3, 2x1, 1x1), two layers.
void offsetsAndRegions() {
  const auto data =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {10, 6, 4, 2, 1});
  const auto plan = ag::planCompressedImageUpload(data);
  if (!check(bool(plan), "the BC7 plan"))
    return;
  check(plan->image.extent == vk::Extent3D{10, 6, 1} && plan->image.mip_levels == 4 &&
            plan->image.array_layers == 2 && plan->image.dimensions == vk::ImageType::e2D &&
            plan->image.samples == vk::SampleCountFlagBits::e1 &&
            plan->image.tiling == vk::ImageTiling::eOptimal &&
            plan->image.initial_layout == vk::ImageLayout::eUndefined &&
            plan->image.usage ==
                (vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled) &&
            plan->copy_layout == vk::ImageLayout::eTransferDstOptimal &&
            plan->final_layout == vk::ImageLayout::eTransferDstOptimal &&
            plan->layout_transition == ag::LayoutTransition::none &&
            plan->transition_barriers.empty() && plan->layers == 2 && plan->faces == 1,
        "the image description states the data, the usage and the copy layout");
  if (!check(plan->subresources.size() == 8, "one entry per mip and layer"))
    return;
  struct Expected {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t row_length;
    std::size_t bytes;
  };
  const std::array<Expected, 4> expected{{
      {10, 6, 12, std::size_t{3} * 2 * 16}, // 3x2 blocks
      {5, 3, 8, std::size_t{2} * 1 * 16},   // 2x1 blocks, the level edge is inside the last block
      {2, 1, 4, 16},                        // smaller than a block in both axes
      {1, 1, 4, 16},
  }};
  std::size_t index = 0;
  for (std::uint32_t layer = 0; layer < 2; ++layer) {
    for (std::uint32_t mip = 0; mip < 4; ++mip, ++index) {
      const auto &entry = plan->subresources[index];
      const auto &want = expected[mip];
      const auto bytes = data.imageBytes(mip, layer, 0);
      const std::string where = "mip " + std::to_string(mip) + " layer " + std::to_string(layer);
      check(entry.mip == mip && entry.layer == layer && entry.face == 0,
            where + ": array-layer-major order");
      check(bytes && entry.byte_count == want.bytes && entry.byte_count == bytes->size() &&
                entry.data_offset == static_cast<std::size_t>(bytes->data() - data.data.data()),
            where + ": the offset and count are the image's bytes in the data");
      const auto &region = entry.region;
      check(region.sType == VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2 && region.pNext == nullptr &&
                region.bufferOffset == 0 && region.bufferRowLength == want.row_length &&
                region.bufferImageHeight == 0 &&
                region.imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
                region.imageSubresource.mipLevel == mip &&
                region.imageSubresource.baseArrayLayer == layer &&
                region.imageSubresource.layerCount == 1 && region.imageOffset.x == 0 &&
                region.imageOffset.y == 0 && region.imageOffset.z == 0 &&
                region.imageExtent.width == want.width &&
                region.imageExtent.height == want.height && region.imageExtent.depth == 1,
            where + ": the copy region is the level extent in texels with a block-multiple row");
      check(region.bufferRowLength % 4 == 0,
            where + ": bufferRowLength is a multiple of the block width");
    }
  }
  // Layer 1 follows layer 0 in the data (KTX2 order inside a level: layer by layer).
  check(plan->subresources[4].data_offset == data.levels[0].offset + 96 &&
            plan->subresources[5].data_offset == data.levels[1].offset + 32,
        "layer 1 of a level follows layer 0 inside the level");
}

// Other block sizes and the uncompressed rgba8 (one-texel blocks).
void otherFormats() {
  // 8-byte blocks: BC1 5x3 is 2x1 blocks.
  const auto bc1 = ag::planCompressedImageUpload(
      makeData(CompressedFormat::bc1_rgb, ColorInterpretation::srgb, {5, 3, 1, 1, 1}));
  check(bc1 && bc1->subresources.size() == 1 && bc1->subresources[0].byte_count == 16 &&
            bc1->subresources[0].region.bufferRowLength == 8 &&
            bc1->subresources[0].region.imageExtent.width == 5 &&
            bc1->subresources[0].region.imageExtent.height == 3,
        "a 5x3 BC1 image is 2x1 blocks of 8 bytes, uploaded with its true extent");
  // A one-texel image of a 16-byte block format.
  const auto tiny = ag::planCompressedImageUpload(
      makeData(CompressedFormat::astc_4x4_rgba, ColorInterpretation::linear, {1, 1, 1, 1, 1}));
  check(tiny && tiny->subresources.size() == 1 && tiny->subresources[0].byte_count == 16 &&
            tiny->subresources[0].region.bufferRowLength == 4 &&
            tiny->subresources[0].region.imageExtent.width == 1,
        "an image smaller than a block is one block");
  // rgba8: the block is one texel, so the row length is the width and the bytes are tight.
  const auto rgba = ag::planCompressedImageUpload(
      makeData(CompressedFormat::rgba8, ColorInterpretation::srgb, {5, 3, 3, 1, 1}));
  if (check(bool(rgba) && rgba->subresources.size() == 3, "an rgba8 plan")) {
    check(rgba->subresources[0].byte_count == 60 &&
              rgba->subresources[0].region.bufferRowLength == 5 &&
              rgba->subresources[1].byte_count == std::size_t{2} * 1 * 4 &&
              rgba->subresources[1].region.bufferRowLength == 2 &&
              rgba->subresources[2].byte_count == 4,
          "rgba8 rows are tight texels, as in the uncompressed upload");
  }
  // 4x4 aligned multi-level image: no level is cut.
  const auto aligned = ag::planCompressedImageUpload(
      makeData(CompressedFormat::etc2_rgba, ColorInterpretation::linear, {16, 8, 5, 1, 1}));
  if (check(bool(aligned) && aligned->subresources.size() == 5, "an aligned ETC2 plan")) {
    check(aligned->subresources[0].byte_count == std::size_t{4} * 2 * 16 &&
              aligned->subresources[0].region.bufferRowLength == 16 &&
              aligned->subresources[1].byte_count == std::size_t{2} * 1 * 16 &&
              aligned->subresources[1].region.bufferRowLength == 8 &&
              aligned->subresources[4].region.imageExtent.width == 1,
          "the levels of an aligned image are counted in blocks");
  }
}

// Cube maps and arrays: array layer = layer * faces + face, faces in the order of the data.
void facesAndLayers() {
  const auto data =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::linear, {8, 8, 3, 2, 6});
  const auto plan = ag::planCompressedImageUpload(data);
  if (!check(bool(plan) && plan->image.array_layers == 12 && plan->layers == 2 &&
                 plan->faces == 6 && plan->subresources.size() == 36,
             "a cube array of two layers is 12 array layers, 3 mips each"))
    return;
  bool mapped = true;
  std::size_t index = 0;
  for (std::uint32_t array_layer = 0; array_layer < 12; ++array_layer) {
    for (std::uint32_t mip = 0; mip < 3; ++mip, ++index) {
      const auto &entry = plan->subresources[index];
      const auto bytes = data.imageBytes(mip, array_layer / 6, array_layer % 6);
      mapped = mapped && entry.layer == array_layer / 6 && entry.face == array_layer % 6 &&
               entry.mip == mip && entry.region.imageSubresource.baseArrayLayer == array_layer &&
               bytes &&
               entry.data_offset == static_cast<std::size_t>(bytes->data() - data.data.data());
    }
  }
  check(mapped, "array layer layer*6+face holds face `face` of layer `layer`, in data order");
  check(plan->image.dimensions == vk::ImageType::e2D, "faces are array layers of a 2D image");
  // Six faces make the image cube-compatible (the plan states it); one face never does.
  check(plan->image.flags == vk::ImageCreateFlagBits::eCubeCompatible,
        "six faces set eCubeCompatible in the plan");
  const auto single = ag::planCompressedImageUpload(
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::linear, {8, 8, 3, 2, 1}));
  check(single && !single->image.flags, "one face leaves the creation flags empty");
  const auto one_cube = ag::planCompressedImageUpload(
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::linear, {8, 8, 1, 1, 6}));
  check(one_cube && one_cube->image.flags == vk::ImageCreateFlagBits::eCubeCompatible &&
            one_cube->image.array_layers == 6,
        "a cube map is six layers and cube-compatible");
}

void descriptionFields() {
  const auto data =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 2, 1, 1});
  ag::CompressedImageUploadDescription description;
  description.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  description.allocation.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  const auto plan = ag::planCompressedImageUpload(data, description);
  check(plan &&
            plan->image.usage ==
                (vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled |
                 vk::ImageUsageFlagBits::eTransferSrc) &&
            plan->image.allocation.flags == VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
        "extra usage is added, the allocation is carried");
}

void errors() {
  // An invalid image is the asset error, unchanged.
  auto bad = makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 2, 1, 1});
  bad.levels[1].byte_length -= 1;
  check(hasError(ag::planCompressedImageUpload(bad),
                 asset::CompressedImageError::level_size_mismatch),
        "a level of the wrong size is level_size_mismatch, unchanged");
  auto zero = makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 1});
  zero.extent.width = 0;
  check(hasError(ag::planCompressedImageUpload(zero), asset::CompressedImageError::zero_extent),
        "a zero extent is zero_extent, unchanged");
  auto truncated = makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 1});
  truncated.data.pop_back();
  check(hasError(ag::planCompressedImageUpload(truncated),
                 asset::CompressedImageError::level_out_of_bounds),
        "data shorter than its levels is level_out_of_bounds, unchanged");
  auto faces = makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 1});
  faces.faces = 3;
  check(hasError(ag::planCompressedImageUpload(faces),
                 asset::CompressedImageError::invalid_face_count),
        "three faces are invalid_face_count, unchanged");
  auto undefined_format =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 1});
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  undefined_format.format = static_cast<CompressedFormat>(200);
  check(!ag::planCompressedImageUpload(undefined_format),
        "an undefined format value is an error, never a Vulkan format");

  // Choices.
  const auto data =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 1});
  ag::CompressedImageUploadDescription description;
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  description.layout_transition = static_cast<ag::LayoutTransition>(99);
  check(hasError(ag::planCompressedImageUpload(data, description),
                 ag::CompressedImageUploadError::unsupported_option),
        "an undefined layout_transition is unsupported_option");
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = {};
  check(hasError(ag::planCompressedImageUpload(data, description),
                 ag::CompressedImageUploadError::unsupported_option),
        "a transition without consumer stages is unsupported_option");
  description.layout_transition = ag::LayoutTransition::none;
  check(bool(ag::planCompressedImageUpload(data, description)),
        "consumer_stages is ignored without a transition");

  // The error category.
  const auto code = make_error_code(ag::CompressedImageUploadError::format_unsupported);
  check(std::string(code.category().name()) ==
                "terreate.integration.asset_graphics.compressed_image_upload" &&
            !code.message().empty() && code.message() != "unknown compressed image upload error",
        "the error category has a name and messages");
  for (int value = 1; value <= 7; ++value)
    check(make_error_code(static_cast<ag::CompressedImageUploadError>(value)).message() !=
              "unknown compressed image upload error",
          "every error value has a message");
}

void transitionPlan() {
  const auto data =
      makeData(CompressedFormat::etc2_rgb, ColorInterpretation::srgb, {8, 8, 3, 2, 1});
  ag::CompressedImageUploadDescription description;
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  const auto plan = ag::planCompressedImageUpload(data, description);
  if (!check(bool(plan) && plan->transition_barriers.size() == 1, "a plan with a transition"))
    return;
  const auto &barrier = plan->transition_barriers.front();
  check(plan->layout_transition == ag::LayoutTransition::shader_read_only &&
            plan->final_layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
            plan->copy_layout == vk::ImageLayout::eTransferDstOptimal &&
            barrier.old_layout == vk::ImageLayout::eTransferDstOptimal &&
            barrier.new_layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
            barrier.src_stage == vk::PipelineStageFlagBits2::eTransfer &&
            barrier.src_access == vk::AccessFlagBits2::eTransferWrite &&
            barrier.dst_stage == vk::PipelineStageFlagBits2::eFragmentShader &&
            barrier.dst_access == vk::AccessFlagBits2::eShaderSampledRead &&
            barrier.subresource_range.aspectMask == vk::ImageAspectFlagBits::eColor &&
            barrier.subresource_range.baseMipLevel == 0 &&
            barrier.subresource_range.levelCount == 3 &&
            barrier.subresource_range.baseArrayLayer == 0 &&
            barrier.subresource_range.layerCount == 2 &&
            barrier.src_queue_family == VK_QUEUE_FAMILY_IGNORED &&
            barrier.dst_queue_family == VK_QUEUE_FAMILY_IGNORED,
        "the barrier covers every mip and array layer, transfer write to sampled read");
  description.consumer_stages =
      vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eComputeShader;
  const auto other = ag::planCompressedImageUpload(data, description);
  check(other && other->transition_barriers.front().dst_stage ==
                     (vk::PipelineStageFlagBits2::eVertexShader |
                      vk::PipelineStageFlagBits2::eComputeShader),
        "consumer_stages is the destination stage");
}

// The beginner convenience (compressed_image_upload_convenience.hpp), CPU side: the documented
// default (the sampled layout, unlike the explicit description), the plan that states it and the
// errors passed through. The GPU paths are in integration.asset_graphics.compressed.
void convenienceDefaults() {
  static_assert(!std::is_copy_constructible_v<ag::CompressedImageUploadSubmission>);
  static_assert(std::is_move_constructible_v<ag::CompressedImageUploadSubmission>);
  static_assert(!std::is_copy_constructible_v<ag::CompressedImageUploadResult>);
  const auto data =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 3, 1, 1});

  // The explicit description keeps `none`; the convenience description asks for the sampled
  // layout, and has the other fields of the explicit one.
  check(ag::CompressedImageUploadDescription{}.layout_transition == ag::LayoutTransition::none,
        "the explicit description defaults to no transition");
  const ag::CompressedImageUploadConvenienceDescription defaults;
  check(defaults.layout_transition == ag::LayoutTransition::shader_read_only,
        "the convenience description defaults to shader_read_only");
  check(defaults.consumer_stages == vk::PipelineStageFlagBits2::eFragmentShader &&
            !defaults.extra_usage,
        "the default consumer is the fragment shader, with no extra usage");

  const auto plan = ag::planCompressedImageUploadWithDefaults(data, {});
  if (check(bool(plan), "the default plan")) {
    check(plan->layout_transition == ag::LayoutTransition::shader_read_only &&
              plan->final_layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
              plan->copy_layout == vk::ImageLayout::eTransferDstOptimal &&
              plan->transition_barriers.size() == 1 &&
              plan->transition_barriers.front().new_layout ==
                  vk::ImageLayout::eShaderReadOnlyOptimal &&
              plan->transition_barriers.front().dst_stage ==
                  vk::PipelineStageFlagBits2::eFragmentShader,
          "the default plan states one barrier to ShaderReadOnlyOptimal for the fragment shader");
    check(plan->format == vk::Format::eBc7SrgbBlock && plan->image.mip_levels == 3 &&
              !plan->image.flags,
          "the data's own format and levels, no creation flags for one face");
  }

  // The same as the explicit steps with the transition named.
  ag::CompressedImageUploadDescription explicit_description;
  explicit_description.layout_transition = ag::LayoutTransition::shader_read_only;
  const auto explicit_plan = ag::planCompressedImageUpload(data, explicit_description);
  if (plan && check(bool(explicit_plan), "the explicit plan")) {
    check(explicit_plan->final_layout == plan->final_layout &&
              explicit_plan->subresources.size() == plan->subresources.size() &&
              explicit_plan->transition_barriers.size() == plan->transition_barriers.size() &&
              explicit_plan->image.usage == plan->image.usage &&
              explicit_plan->image.flags == plan->image.flags &&
              explicit_plan->format == plan->format,
          "the convenience plan equals the explicit plan with the transition named");
  }

  // The choices carry over; none keeps the copy layout.
  ag::CompressedImageUploadConvenienceDescription other;
  other.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  other.allocation.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  other.consumer_stages = vk::PipelineStageFlagBits2::eComputeShader;
  const auto converted = ag::toCompressedImageUploadDescription(other);
  check(converted.extra_usage == other.extra_usage &&
            converted.allocation.flags == other.allocation.flags &&
            converted.consumer_stages == other.consumer_stages &&
            converted.layout_transition == ag::LayoutTransition::shader_read_only,
        "toCompressedImageUploadDescription carries every choice");
  const auto other_plan = ag::planCompressedImageUploadWithDefaults(data, other);
  check(other_plan && (other_plan->image.usage & vk::ImageUsageFlagBits::eTransferSrc) &&
            other_plan->transition_barriers.size() == 1 &&
            other_plan->transition_barriers.front().dst_stage ==
                vk::PipelineStageFlagBits2::eComputeShader,
        "the extra usage and the consumer stages reach the plan");
  ag::CompressedImageUploadConvenienceDescription none;
  none.layout_transition = ag::LayoutTransition::none;
  const auto none_plan = ag::planCompressedImageUploadWithDefaults(data, none);
  check(none_plan && none_plan->transition_barriers.empty() &&
            none_plan->final_layout == vk::ImageLayout::eTransferDstOptimal,
        "none states no transition and keeps the copy layout");

  // Six faces: the plan says cube-compatible.
  const auto cube = ag::planCompressedImageUploadWithDefaults(
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 6}), {});
  check(cube && cube->image.flags == vk::ImageCreateFlagBits::eCubeCompatible,
        "six faces give a cube-compatible image through the convenience too");

  // Errors are those of the explicit steps, unchanged.
  ag::CompressedImageUploadConvenienceDescription no_stages;
  no_stages.consumer_stages = {};
  check(hasError(ag::planCompressedImageUploadWithDefaults(data, no_stages),
                 ag::CompressedImageUploadError::unsupported_option),
        "empty consumer stages with the default transition are unsupported_option");
  auto zero = data;
  zero.extent.width = 0;
  check(hasError(ag::planCompressedImageUploadWithDefaults(zero, {}),
                 asset::CompressedImageError::zero_extent),
        "an invalid image is the Asset error, unchanged");
  check(ag::make_error_code(ag::CompressedImageUploadError::wait_timeout).category() ==
                ag::compressed_image_upload_error_category() &&
            !ag::make_error_code(ag::CompressedImageUploadError::wait_timeout).message().empty(),
        "wait_timeout has a message in the compressed upload category");
}

// The CPU support check: sampled image and transfer destination with optimal tiling.
void supportCheck() {
  const auto data =
      makeData(CompressedFormat::bc7_rgba, ColorInterpretation::srgb, {8, 8, 1, 1, 1});
  const auto plan = ag::planCompressedImageUpload(data);
  if (!check(bool(plan), "a plan to check"))
    return;
  graphics::FormatProperties supported;
  supported.format = plan->format;
  supported.optimal_tiling =
      vk::FormatFeatureFlagBits2::eSampledImage | vk::FormatFeatureFlagBits2::eTransferDst;
  check(bool(ag::checkCompressedFormatSupport(*plan, supported)),
        "sampled image and transfer dst with optimal tiling are supported");
  supported.optimal_tiling |= vk::FormatFeatureFlagBits2::eTransferSrc;
  check(bool(ag::checkCompressedFormatSupport(*plan, supported)), "extra features do not matter");

  auto only_sampled = supported;
  only_sampled.optimal_tiling = vk::FormatFeatureFlagBits2::eSampledImage;
  check(hasError(ag::checkCompressedFormatSupport(*plan, only_sampled),
                 ag::CompressedImageUploadError::format_unsupported),
        "no transfer dst is format_unsupported");
  auto only_transfer = supported;
  only_transfer.optimal_tiling = vk::FormatFeatureFlagBits2::eTransferDst;
  check(hasError(ag::checkCompressedFormatSupport(*plan, only_transfer),
                 ag::CompressedImageUploadError::format_unsupported),
        "no sampled image is format_unsupported");
  auto linear_only = supported;
  linear_only.optimal_tiling = {};
  linear_only.linear_tiling =
      vk::FormatFeatureFlagBits2::eSampledImage | vk::FormatFeatureFlagBits2::eTransferDst;
  check(hasError(ag::checkCompressedFormatSupport(*plan, linear_only),
                 ag::CompressedImageUploadError::format_unsupported),
        "linear-tiling features do not count");
  auto other_format = supported;
  other_format.format = vk::Format::eBc3SrgbBlock;
  check(hasError(ag::checkCompressedFormatSupport(*plan, other_format),
                 ag::CompressedImageUploadError::format_unsupported),
        "the properties of another format are format_unsupported");
  check(hasError(ag::checkCompressedFormatSupport(*plan, {}),
                 ag::CompressedImageUploadError::format_unsupported),
        "empty properties are format_unsupported");
}

} // namespace

int main() {
  mappingTable();
  offsetsAndRegions();
  otherFormats();
  facesAndLayers();
  descriptionFields();
  errors();
  transitionPlan();
  supportCheck();
  convenienceDefaults();
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("integration.asset_graphics.compressed_plan: plan=PASS");
  return EXIT_SUCCESS;
}
