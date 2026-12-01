#include <terreate/adapter/asset_basisu/transcoder.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "basisu_backend.hpp"

namespace terreate::adapter::asset_basisu {
namespace {

namespace asset = terreate::asset;

constexpr std::uint64_t kU64Max = std::numeric_limits<std::uint64_t>::max();
// Every limit of the backend that does not come from the application: Basis Universal supports
// textures up to 16384 texels on a side and (in this Adapter) 16 mip levels.
constexpr std::uint32_t backend_max_dimension = 16'384;
constexpr std::uint32_t backend_max_levels = 16;
// A Basis Universal block of UASTC is 16 bytes and covers 4x4 texels.
constexpr std::uint32_t uastc_block_bytes = 16;
constexpr std::uint32_t basis_block_size = 4;

// ---------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------

class BasisuTranscodeErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.asset_basisu"; }
  std::string message(int value) const override {
    switch (static_cast<BasisuTranscodeError>(value)) {
    case BasisuTranscodeError::malformed_basisu:
      return "the KTX2 source is empty, truncated, inconsistent or corrupt";
    case BasisuTranscodeError::unsupported_basisu:
      return "the KTX2 source is not Basis Universal ETC1S or UASTC LDR 4x4 2D data";
    case BasisuTranscodeError::unsupported_target:
      return "the target format does not fit the source or the request";
    case BasisuTranscodeError::limit_exceeded:
      return "a transcode limit is exceeded";
    case BasisuTranscodeError::out_of_memory:
      return "an allocation failed while transcoding";
    }
    return "unknown Basis Universal transcode error";
  }
};

constexpr const char *operation = "transcodeKtx2";

auto makeError(BasisuTranscodeError code, const std::string &detail) -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

auto fail(BasisuTranscodeError code, const std::string &detail)
    -> std::unexpected<terreate::Error> {
  return std::unexpected(makeError(code, detail));
}

// ---------------------------------------------------------------------------------------
// One-time backend initialization
// ---------------------------------------------------------------------------------------

// basisu_transcoder_init() fills global tables and must run exactly once (a second call is a
// diagnostic, not a crash, but a concurrent first call is a data race): call_once makes the
// first transcode on any thread do it and every other wait for it.
void initializeBackend() {
  static std::once_flag once;
  std::call_once(once, [] { basist::basisu_transcoder_init(); });
}

// ---------------------------------------------------------------------------------------
// The plan: everything that is known and checked before the backend or an allocation is touched
// ---------------------------------------------------------------------------------------

struct Plan {
  // The size of one image of each level of the result, and the offset of the level.
  std::vector<std::uint64_t> image_bytes;
  std::vector<std::uint64_t> level_offsets;
  std::uint64_t images_per_level = 0;
  std::uint64_t total_bytes = 0;
};

auto targetFormat(asset::CompressedFormat target) -> basist::transcoder_texture_format {
  switch (target) {
  case asset::CompressedFormat::rgba8:
    return basist::transcoder_texture_format::cTFRGBA32;
  case asset::CompressedFormat::bc1_rgb:
    return basist::transcoder_texture_format::cTFBC1_RGB;
  case asset::CompressedFormat::bc3_rgba:
    return basist::transcoder_texture_format::cTFBC3_RGBA;
  case asset::CompressedFormat::bc4_r:
    return basist::transcoder_texture_format::cTFBC4_R;
  case asset::CompressedFormat::bc5_rg:
    return basist::transcoder_texture_format::cTFBC5_RG;
  case asset::CompressedFormat::bc7_rgba:
    return basist::transcoder_texture_format::cTFBC7_RGBA;
  case asset::CompressedFormat::etc2_rgb:
    return basist::transcoder_texture_format::cTFETC1_RGB;
  case asset::CompressedFormat::etc2_rgba:
    return basist::transcoder_texture_format::cTFETC2_RGBA;
  case asset::CompressedFormat::astc_4x4_rgba:
    return basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
  }
  return basist::transcoder_texture_format::cTFTotalTextureFormats;
}

auto knownTarget(asset::CompressedFormat target) -> bool {
  return targetFormat(target) != basist::transcoder_texture_format::cTFTotalTextureFormats;
}

auto checkSource(const asset::CompressedImageSource &source, const asset::TranscodeLimits &limits)
    -> terreate::Result<void> {
  // Size of the file: against the limit, and against what the backend can address (32 bits).
  if (source.data.empty())
    return fail(BasisuTranscodeError::malformed_basisu, "the source has no data");
  if (source.data.size() > limits.max_input_bytes)
    return fail(BasisuTranscodeError::limit_exceeded,
                "the source is " + std::to_string(source.data.size()) + " bytes, the limit is " +
                    std::to_string(limits.max_input_bytes));
  if (source.data.size() > std::numeric_limits<std::uint32_t>::max())
    return fail(BasisuTranscodeError::limit_exceeded,
                "the source is larger than the 4 GiB the transcoder addresses");

  // Kinds this Adapter does not transcode.
  if (source.vk_format != 0)
    return fail(BasisuTranscodeError::unsupported_basisu,
                "the file holds the GPU format " + std::to_string(source.vk_format) +
                    ", not Basis Universal data (vkFormat is not 0)");
  if (source.color_model != asset::Ktx2ColorModel::etc1s &&
      source.color_model != asset::Ktx2ColorModel::uastc)
    return fail(BasisuTranscodeError::unsupported_basisu,
                "the color model is neither Basis Universal ETC1S nor UASTC LDR 4x4");
  if (source.extent.depth != 1)
    return fail(BasisuTranscodeError::unsupported_basisu, "3D textures are not supported (depth " +
                                                              std::to_string(source.extent.depth) +
                                                              ")");
  if (source.generate_mips)
    return fail(BasisuTranscodeError::unsupported_basisu,
                "the file asks the reader to generate the mip levels (levelCount 0)");
  if (source.block_dimensions != std::array<std::uint32_t, 3>{4, 4, 1})
    return fail(BasisuTranscodeError::unsupported_basisu, "the block dimensions are not 4x4x1");
  const bool etc1s = source.color_model == asset::Ktx2ColorModel::etc1s;
  if (etc1s) {
    if (source.supercompression != asset::Ktx2Supercompression::basis_lz)
      return fail(BasisuTranscodeError::malformed_basisu,
                  "ETC1S data needs BasisLZ supercompression");
  } else if (source.supercompression != asset::Ktx2Supercompression::none &&
             source.supercompression != asset::Ktx2Supercompression::zstd) {
    return fail(BasisuTranscodeError::unsupported_basisu,
                "UASTC data supports no or Zstandard supercompression only");
  }

  // The extent, layer, face and level counts against the limits and each other.
  const asset::ImageExtent &extent = source.extent;
  if (extent.width == 0 || extent.height == 0)
    return fail(BasisuTranscodeError::malformed_basisu, "a dimension of the extent is 0");
  if (extent.width > limits.max_dimension || extent.height > limits.max_dimension)
    return fail(BasisuTranscodeError::limit_exceeded,
                "the extent " + std::to_string(extent.width) + "x" + std::to_string(extent.height) +
                    " is above the dimension limit " + std::to_string(limits.max_dimension));
  if (extent.width > backend_max_dimension || extent.height > backend_max_dimension)
    return fail(BasisuTranscodeError::limit_exceeded, "the extent is above the " +
                                                          std::to_string(backend_max_dimension) +
                                                          " texels the transcoder supports");
  if (static_cast<std::uint64_t>(extent.width) * extent.height > limits.max_pixels)
    return fail(BasisuTranscodeError::limit_exceeded,
                "the base level has more than " + std::to_string(limits.max_pixels) + " pixels");
  if (source.layers == 0)
    return fail(BasisuTranscodeError::malformed_basisu, "0 array layers");
  if (source.faces != 1 && source.faces != 6)
    return fail(BasisuTranscodeError::malformed_basisu,
                std::to_string(source.faces) + " faces, not 1 or 6");
  if (source.faces == 6 && extent.width != extent.height)
    return fail(BasisuTranscodeError::malformed_basisu, "a cube map is not square");
  if (source.levels.empty() || source.levels.size() > asset::maxMipLevels(extent))
    return fail(BasisuTranscodeError::malformed_basisu,
                std::to_string(source.levels.size()) + " levels do not fit the extent");
  if (source.levels.size() > backend_max_levels)
    return fail(BasisuTranscodeError::limit_exceeded,
                "more than " + std::to_string(backend_max_levels) + " mip levels");
  const std::uint64_t images = static_cast<std::uint64_t>(source.layers) * source.faces *
                               static_cast<std::uint64_t>(source.levels.size());
  if (images > limits.max_images)
    return fail(BasisuTranscodeError::limit_exceeded,
                std::to_string(images) + " images (levels * layers * faces), the limit is " +
                    std::to_string(limits.max_images));
  return {};
}

// The size of every level of the result, from the extent and counts only; and, for UASTC, the
// level sizes the file declares against the sizes its extent implies (so the backend is never
// asked to allocate what a header merely claims).
auto planOutput(const asset::CompressedImageSource &source, const asset::TranscodeRequest &request)
    -> terreate::Result<Plan> {
  const asset::TranscodeLimits &limits = request.limits;
  Plan plan;
  plan.images_per_level = static_cast<std::uint64_t>(source.layers) * source.faces;
  for (std::uint32_t level = 0; level < source.levels.size(); ++level) {
    const asset::ImageExtent size = asset::mipExtent(source.extent, level);
    const auto one = asset::imageByteSize(request.target, size.width, size.height);
    if (!one || (*one != 0 && plan.images_per_level > kU64Max / *one))
      return fail(BasisuTranscodeError::limit_exceeded,
                  "the size of level " + std::to_string(level) + " does not fit 64 bits");
    const std::uint64_t level_bytes = *one * plan.images_per_level;
    if (level_bytes > kU64Max - plan.total_bytes)
      return fail(BasisuTranscodeError::limit_exceeded, "the result size does not fit 64 bits");
    plan.image_bytes.push_back(*one);
    plan.level_offsets.push_back(plan.total_bytes);
    plan.total_bytes += level_bytes;
  }
  if (plan.total_bytes > limits.max_output_bytes)
    return fail(BasisuTranscodeError::limit_exceeded,
                "the result is " + std::to_string(plan.total_bytes) + " bytes, the limit is " +
                    std::to_string(limits.max_output_bytes));
  if (plan.total_bytes > std::numeric_limits<std::size_t>::max())
    return fail(BasisuTranscodeError::limit_exceeded, "the result does not fit the address space");

  // One UASTC image of a level is blocks_x * blocks_y 16-byte blocks; the level holds all layers
  // and faces. Without supercompression that is the stored size, with Zstandard the size after
  // decompression (which is what the backend allocates). Checked after the output limit, so a huge
  // extent is refused for its size first.
  if (source.color_model == asset::Ktx2ColorModel::uastc) {
    for (std::uint32_t level = 0; level < source.levels.size(); ++level) {
      const asset::ImageExtent size = asset::mipExtent(source.extent, level);
      const std::uint64_t blocks =
          static_cast<std::uint64_t>(asset::blockCount(size.width, basis_block_size)) *
          asset::blockCount(size.height, basis_block_size);
      const std::uint64_t implied = blocks * uastc_block_bytes * plan.images_per_level;
      const asset::Ktx2Level &entry = source.levels[level];
      const bool zstd = source.supercompression == asset::Ktx2Supercompression::zstd;
      const std::uint64_t declared = zstd ? entry.uncompressed_byte_length : entry.byte_length;
      if (declared != implied)
        return fail(BasisuTranscodeError::malformed_basisu,
                    "level " + std::to_string(level) + " declares " + std::to_string(declared) +
                        " bytes of UASTC data, its extent implies " + std::to_string(implied));
      if (zstd && implied > limits.max_working_bytes)
        return fail(BasisuTranscodeError::limit_exceeded,
                    "level " + std::to_string(level) + " needs " + std::to_string(implied) +
                        " bytes of working memory, the limit is " +
                        std::to_string(limits.max_working_bytes));
    }
  }
  return plan;
}

// The backend's reading of the header must agree with the source: the source's counts decided the
// output layout above, so a file that says something else is refused, not transcoded.
auto crossCheck(const basist::ktx2_transcoder &backend, const asset::CompressedImageSource &source)
    -> terreate::Result<void> {
  const bool etc1s = source.color_model == asset::Ktx2ColorModel::etc1s;
  if ((etc1s && !backend.is_etc1s()) || (!etc1s && !backend.is_uastc()))
    return fail(BasisuTranscodeError::malformed_basisu,
                "the file's data is not the format its descriptor names");
  const std::uint32_t scheme = backend.get_header().m_supercompression_scheme;
  const std::uint32_t expected_scheme =
      source.supercompression == asset::Ktx2Supercompression::basis_lz ? basist::KTX2_SS_BASISLZ
      : source.supercompression == asset::Ktx2Supercompression::zstd   ? basist::KTX2_SS_ZSTANDARD
                                                                       : basist::KTX2_SS_NONE;
  if (scheme != expected_scheme)
    return fail(BasisuTranscodeError::malformed_basisu,
                "the file's supercompression differs from the source's");
  if (backend.get_width() != source.extent.width || backend.get_height() != source.extent.height)
    return fail(BasisuTranscodeError::malformed_basisu,
                "the file's extent differs from the source's");
  if (backend.get_levels() != source.levels.size())
    return fail(BasisuTranscodeError::malformed_basisu,
                "the file's level count differs from the source's");
  if (backend.get_faces() != source.faces)
    return fail(BasisuTranscodeError::malformed_basisu,
                "the file's face count differs from the source's");
  if (std::max<std::uint32_t>(backend.get_layers(), 1U) != source.layers)
    return fail(BasisuTranscodeError::malformed_basisu,
                "the file's layer count differs from the source's");
  const auto &index = backend.get_level_index();
  if (index.size() != source.levels.size())
    return fail(BasisuTranscodeError::malformed_basisu, "the level index has the wrong size");
  for (std::size_t level = 0; level < source.levels.size(); ++level) {
    if (index[level].m_byte_offset.get_uint64() != source.levels[level].offset ||
        index[level].m_byte_length.get_uint64() != source.levels[level].byte_length ||
        index[level].m_uncompressed_byte_length.get_uint64() !=
            source.levels[level].uncompressed_byte_length)
      return fail(BasisuTranscodeError::malformed_basisu,
                  "the file's level " + std::to_string(level) +
                      " differs from the source's level table");
  }
  return {};
}

auto checkTarget(const asset::CompressedImageSource &source, const asset::TranscodeRequest &request,
                 bool source_has_alpha) -> terreate::Result<asset::ColorInterpretation> {
  const asset::CompressedFormat target = request.target;
  if (!knownTarget(target))
    return fail(BasisuTranscodeError::unsupported_target,
                "the target format " + std::to_string(static_cast<unsigned>(target)) +
                    " is not one this Adapter knows");
  const asset::ColorInterpretation interpretation = request.interpretation.value_or(
      source.isSrgb() ? asset::ColorInterpretation::srgb : asset::ColorInterpretation::linear);
  if (!asset::interpretationAllowed(target, interpretation))
    return fail(BasisuTranscodeError::unsupported_target,
                "the target format cannot hold the interpretation (sRGB needs a format with "
                "three or four components; set request.interpretation to say what the data is)");
  if (source_has_alpha && !asset::hasAlpha(target) && asset::componentCount(target) == 3 &&
      !request.discard_alpha)
    return fail(BasisuTranscodeError::unsupported_target,
                "the source has alpha but the target has none; choose a target with alpha or set "
                "request.discard_alpha");
  if (target == asset::CompressedFormat::bc5_rg && !source_has_alpha)
    return fail(BasisuTranscodeError::unsupported_target,
                "bc5_rg takes red and alpha of the source (the Basis Universal convention for "
                "normal maps) and the source has no alpha channel");
  return interpretation;
}

auto transcodeImpl(const asset::CompressedImageSource &source,
                   const asset::TranscodeRequest &request)
    -> terreate::Result<asset::CompressedImageData> {
  if (auto checked = checkSource(source, request.limits); !checked)
    return std::unexpected(std::move(checked.error()));
  if (!knownTarget(request.target))
    return fail(BasisuTranscodeError::unsupported_target,
                "the target format " + std::to_string(static_cast<unsigned>(request.target)) +
                    " is not one this Adapter knows");
  auto plan = planOutput(source, request);
  if (!plan)
    return std::unexpected(std::move(plan.error()));

  initializeBackend();
  auto backend = std::make_unique<basist::ktx2_transcoder>();
  if (!backend->init(source.data.data(), static_cast<std::uint32_t>(source.data.size())))
    return fail(BasisuTranscodeError::malformed_basisu,
                "the transcoder rejected the KTX2 header, level index or descriptor");
  if (auto crossed = crossCheck(*backend, source); !crossed)
    return std::unexpected(std::move(crossed.error()));
  const bool has_alpha = backend->get_has_alpha() != 0;
  const auto interpretation = checkTarget(source, request, has_alpha);
  if (!interpretation)
    return std::unexpected(interpretation.error());

  // The global data (ETC1S codebooks, bounded by constants of the format) is decoded before the
  // result is allocated, so a corrupt file does not cost the result buffer.
  if (!backend->start_transcoding())
    return fail(BasisuTranscodeError::malformed_basisu,
                "the transcoder rejected the supercompression global data");

  // Only now is anything allocated for the result.
  asset::CompressedImageData result;
  result.format = request.target;
  result.interpretation = *interpretation;
  result.alpha = (has_alpha && asset::hasAlpha(request.target))
                     ? (source.premultiplied_alpha ? asset::AlphaMode::premultiplied
                                                   : asset::AlphaMode::straight)
                     : asset::AlphaMode::none;
  result.extent = source.extent;
  result.layers = source.layers;
  result.faces = source.faces;
  result.data.resize(static_cast<std::size_t>(plan->total_bytes));
  for (std::size_t level = 0; level < source.levels.size(); ++level)
    result.levels.push_back(
        {static_cast<std::size_t>(plan->level_offsets[level]),
         static_cast<std::size_t>(plan->image_bytes[level] * plan->images_per_level)});

  const basist::transcoder_texture_format format = targetFormat(request.target);
  const bool block_target = asset::isBlockCompressed(request.target);
  // Level by level: the transcoder keeps the Zstandard-decompressed data of the current level.
  for (std::uint32_t level = 0; level < source.levels.size(); ++level) {
    const asset::ImageExtent size = asset::mipExtent(source.extent, level);
    const std::uint64_t image_bytes = plan->image_bytes[level];
    // The size of the buffer the transcoder is told: blocks for a block format, texels otherwise.
    const std::uint64_t buffer_units = block_target
                                           ? image_bytes / asset::bytesPerBlock(request.target)
                                           : static_cast<std::uint64_t>(size.width) * size.height;
    if (buffer_units > std::numeric_limits<std::uint32_t>::max())
      return fail(BasisuTranscodeError::limit_exceeded, "an image is too large for the transcoder");
    std::uint64_t offset = plan->level_offsets[level];
    for (std::uint32_t layer = 0; layer < source.layers; ++layer) {
      for (std::uint32_t face = 0; face < source.faces; ++face) {
        std::byte *destination = result.data.data() + static_cast<std::size_t>(offset);
        if (!backend->transcode_image_level(level, layer, face, destination,
                                            static_cast<std::uint32_t>(buffer_units), format))
          return fail(BasisuTranscodeError::malformed_basisu,
                      "the transcoder failed on level " + std::to_string(level) + ", layer " +
                          std::to_string(layer) + ", face " + std::to_string(face));
        offset += image_bytes;
      }
    }
  }

  if (auto valid = asset::validate(result); !valid)
    return std::unexpected(std::move(valid.error()));
  return result;
}

} // namespace

auto basisu_transcode_error_category() noexcept -> const std::error_category & {
  static const BasisuTranscodeErrorCategory category;
  return category;
}

auto make_error_code(BasisuTranscodeError error) noexcept -> std::error_code {
  return {static_cast<int>(error), basisu_transcode_error_category()};
}

auto transcodeKtx2(const asset::CompressedImageSource &source,
                   const asset::TranscodeRequest &request)
    -> terreate::Result<asset::CompressedImageData> {
  try {
    return transcodeImpl(source, request);
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(BasisuTranscodeError::out_of_memory)});
  } catch (const std::exception &error) {
    return fail(BasisuTranscodeError::malformed_basisu,
                std::string("the backend or a container threw: ") + error.what());
  }
}

} // namespace terreate::adapter::asset_basisu
