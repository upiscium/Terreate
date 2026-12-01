#ifndef TERREATE_ASSET_KTX2_HPP
#define TERREATE_ASSET_KTX2_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The supercompression of the level data of a KTX2 file (the field of the file header).
enum class Ktx2Supercompression : std::uint8_t {
  /// The levels are stored as they are.
  none,
  /// Basis Universal ETC1S with BasisLZ; the global data holds the tables and slice descriptions.
  basis_lz,
  /// Each level is compressed with Zstandard.
  zstd,
  /// Each level is compressed with zlib.
  zlib,
};

/// What the Data Format Descriptor's color model says (the field `colorModel` of its basic block).
/// Basis Universal data has `vk_format` 0 and one of the first two models below; the target GPU
/// format is chosen later, by the application.
enum class Ktx2ColorModel : std::uint8_t {
  /// The descriptor does not say (0), or a model this parser does not name.
  other,
  /// Ordinary channels (red, green, blue, alpha, ...): `KHR_DF_MODEL_RGBSDA`.
  rgbsda,
  /// Basis Universal ETC1S: `KHR_DF_MODEL_ETC1S`.
  etc1s,
  /// Basis Universal UASTC: `KHR_DF_MODEL_UASTC`.
  uastc,
};

/// One entry of the level index: where a mip level is in the file.
struct Ktx2Level {
  /// Byte offset of the level data from the start of the file.
  std::uint64_t offset = 0;
  /// Stored size in bytes (compressed when there is supercompression).
  std::uint64_t byte_length = 0;
  /// Size after the supercompression is removed; equal to `byte_length` without it, and 0 for
  /// BasisLZ (whose slices the global data describes).
  std::uint64_t uncompressed_byte_length = 0;

  /// Levels are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const Ktx2Level &, const Ktx2Level &) = default;
};

/// A byte range of the file (`offset` from its start); a range of length 0 is empty.
struct Ktx2Range {
  /// Byte offset from the start of the file.
  std::uint64_t offset = 0;
  /// Length in bytes.
  std::uint64_t length = 0;

  /// Ranges are equal when offset and length are equal.
  [[nodiscard]] friend bool operator==(const Ktx2Range &, const Ktx2Range &) = default;
};

/// A KTX2 container read into memory, **not decoded**: the levels are still in the form the file
/// stores them (block-compressed, Basis Universal, or supercompressed). It says what is in the file
/// and where; turning it into a GPU format is a separate, explicit step (#325).
///
/// The structure is checked when it is parsed (`parseKtx2`), so a result is internally consistent:
/// every range lies inside `data`, the level count fits the extent, and the counts respect the
/// limits. What is *not* checked is anything that needs the format's block layout (that a level's
/// byte length equals the size its `vk_format` implies) or the data itself; later steps do that.
struct CompressedImageSource {
  /// The Vulkan format number of the file (`vkFormat`), or 0 (`VK_FORMAT_UNDEFINED`) for Basis
  /// Universal data, whose target format is chosen later. It is an integer so that Asset stays free
  /// of Vulkan.
  std::uint32_t vk_format = 0;
  /// The size in bytes of the basic data unit for byte-swapping (`typeSize`); 1 for compressed
  /// and Basis Universal data.
  std::uint32_t type_size = 1;
  /// Width, height and depth in texels; a 1D texture has height 1 and a 2D texture depth 1.
  ImageExtent extent{};
  /// The number of array layers (1 when the file is not an array).
  std::uint32_t layers = 1;
  /// The number of faces: 1, or 6 for a cube map (then each layer is a cube).
  std::uint32_t faces = 1;
  /// True when the file stores only the base level and asks the reader to generate the others
  /// (`levelCount` 0); `levels` then has one entry.
  bool generate_mips = false;
  /// How the level data is compressed.
  Ktx2Supercompression supercompression = Ktx2Supercompression::none;
  /// The color model of the data format descriptor.
  Ktx2ColorModel color_model = Ktx2ColorModel::other;
  /// The transfer function number of the descriptor: 1 linear, 2 sRGB (`KHR_DF_TRANSFER_*`); 0
  /// means unspecified.
  std::uint8_t transfer_function = 0;
  /// The color primaries number of the descriptor (`KHR_DF_PRIMARIES_*`); 0 means unspecified.
  std::uint8_t color_primaries = 0;
  /// True when the descriptor says the color is premultiplied by alpha.
  bool premultiplied_alpha = false;
  /// The texel block size (x, y, z) in texels, from the descriptor (1, 1, 1 for uncompressed).
  std::array<std::uint32_t, 3> block_dimensions{1, 1, 1};
  /// One entry per mip level, level 0 (the largest) first, in the file's index order.
  std::vector<Ktx2Level> levels;
  /// Where the Data Format Descriptor, the key/value data and the supercompression global data are
  /// (the ranges may be empty for the last two).
  Ktx2Range data_format_descriptor{};
  Ktx2Range key_value_data{};
  Ktx2Range global_data{};
  /// The whole file, copied; every range above points into it.
  std::vector<std::byte> data;

  /// The stored bytes of level `index`, or an empty view when `index` is out of range.
  [[nodiscard]] auto levelBytes(std::size_t index) const noexcept -> ByteView;
  /// The bytes of a range of the file, or an empty view when the range is not inside `data`.
  [[nodiscard]] auto bytes(const Ktx2Range &range) const noexcept -> ByteView;
  /// Whether the color is sRGB-encoded according to the descriptor (`transfer_function` 2).
  [[nodiscard]] auto isSrgb() const noexcept -> bool { return transfer_function == 2; }
};

/// Parses the container of a KTX2 file without decoding any level. The input is hostile: the input
/// size is checked against `limits` first, the header, level index and descriptor are
/// bounds-checked against the input size with overflow-safe arithmetic, the dimensions against
/// `limits.max_dimension` and `limits.max_pixels`, and nothing is allocated from a count before it
/// is validated (the result holds one copy of the input and at most 32 level entries).
///
/// Errors (`DecodeError`): `input_too_large`, `dimension_exceeded`, `pixel_count_exceeded` for the
/// limits; `malformed_input` for a file that is not KTX2 or is truncated or inconsistent (a range
/// outside the file, a level count the extent cannot have, a cube map that is not square, a missing
/// or inconsistent descriptor, a level whose stored and uncompressed sizes differ without
/// supercompression); `unsupported_input` for a supercompression scheme this parser does not name.
/// The detail says which field. Thread-safe: no global state.
[[nodiscard]] auto parseKtx2(const DecodeInput &input, const DecodeLimits &limits = {})
    -> terreate::Result<CompressedImageSource>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_KTX2_HPP
