#include <terreate/asset/ktx2.hpp>

#include <algorithm>
#include <bit>
#include <new>
#include <string>
#include <utility>

namespace terreate::asset {
namespace {

constexpr const char *kOp = "parseKtx2";
// «KTX 20»\r\n\x1A\n
constexpr std::array<std::uint8_t, 12> identifier{0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32,
                                                  0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};
constexpr std::uint64_t header_size = 80; // identifier, header fields and index
constexpr std::uint64_t level_entry_size = 24;
constexpr std::uint64_t basic_block_min_size = 24; // the fixed part of the basic descriptor block
constexpr std::uint32_t max_stored_levels = 32;

Error makeError(DecodeError error, const std::string &detail) {
  try {
    return Error{make_error_code(error), kOp, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

auto malformed(const std::string &detail) {
  return std::unexpected(makeError(DecodeError::malformed_input, detail));
}

// Little-endian reads; the caller has checked that the bytes exist.
std::uint32_t u32(ByteView bytes, std::uint64_t at) noexcept {
  std::uint32_t value = 0;
  for (std::uint32_t i = 0; i < 4; ++i)
    value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[at + i])) << (8U * i);
  return value;
}

std::uint64_t u64(ByteView bytes, std::uint64_t at) noexcept {
  return static_cast<std::uint64_t>(u32(bytes, at)) |
         (static_cast<std::uint64_t>(u32(bytes, at + 4)) << 32U);
}

// A range lies inside a file of `size` bytes and after the level index.
bool inside(std::uint64_t offset, std::uint64_t length, std::uint64_t size,
            std::uint64_t first_allowed) noexcept {
  return offset >= first_allowed && length <= size && offset <= size - length;
}

Ktx2ColorModel colorModelOf(std::uint8_t value) noexcept {
  switch (value) {
  case 1:
    return Ktx2ColorModel::rgbsda;
  case 163:
    return Ktx2ColorModel::etc1s;
  case 166:
    return Ktx2ColorModel::uastc;
  default:
    return Ktx2ColorModel::other;
  }
}

} // namespace

auto CompressedImageSource::bytes(const Ktx2Range &range) const noexcept -> ByteView {
  if (range.length == 0 || range.length > data.size() || range.offset > data.size() - range.length)
    return {};
  return ByteView{data}.subspan(static_cast<std::size_t>(range.offset),
                                static_cast<std::size_t>(range.length));
}

auto CompressedImageSource::levelBytes(std::size_t index) const noexcept -> ByteView {
  if (index >= levels.size())
    return {};
  return bytes(Ktx2Range{levels[index].offset, levels[index].byte_length});
}

auto parseKtx2(const DecodeInput &input, const DecodeLimits &limits)
    -> terreate::Result<CompressedImageSource> {
  const ByteView bytes = input.bytes;
  if (auto size = checkInputSize(bytes, limits); !size)
    return std::unexpected(std::move(size.error()));
  if (bytes.size() < header_size)
    return malformed("the input is shorter than the 80-byte KTX2 header");
  for (std::size_t i = 0; i < identifier.size(); ++i)
    if (std::to_integer<std::uint8_t>(bytes[i]) != identifier[i])
      return malformed("the input does not start with the KTX2 identifier");
  const std::uint64_t size = bytes.size();

  CompressedImageSource out;
  out.vk_format = u32(bytes, 12);
  out.type_size = u32(bytes, 16);
  const std::uint32_t width = u32(bytes, 20);
  const std::uint32_t height = u32(bytes, 24);
  const std::uint32_t depth = u32(bytes, 28);
  const std::uint32_t layer_count = u32(bytes, 32);
  const std::uint32_t face_count = u32(bytes, 36);
  const std::uint32_t level_count = u32(bytes, 40);
  const std::uint32_t scheme = u32(bytes, 44);
  const std::uint32_t dfd_offset = u32(bytes, 48);
  const std::uint32_t dfd_length = u32(bytes, 52);
  const std::uint32_t kvd_offset = u32(bytes, 56);
  const std::uint32_t kvd_length = u32(bytes, 60);
  const std::uint64_t sgd_offset = u64(bytes, 64);
  const std::uint64_t sgd_length = u64(bytes, 72);

  // The extent: a height of 0 is a 1D texture, a depth of 0 a texture that is not 3D.
  out.extent = ImageExtent{width, height == 0 ? 1U : height, depth == 0 ? 1U : depth};
  if (auto extent = checkImageSize(out.extent.width, out.extent.height, out.extent.depth, limits);
      !extent)
    return std::unexpected(std::move(extent.error()));
  if (face_count != 1 && face_count != 6)
    return malformed("faceCount is " + std::to_string(face_count) + ", not 1 or 6");
  if (face_count == 6 && (depth != 0 || height != width))
    return malformed("a cube map must be a square 2D texture");
  if (depth != 0 && layer_count != 0)
    return malformed("an array of 3D textures is not defined");
  if (layer_count > limits.max_dimension)
    return malformed("layerCount " + std::to_string(layer_count) + " is above the dimension limit");
  out.layers = layer_count == 0 ? 1U : layer_count;
  out.faces = face_count;

  // Level count: 0 asks the reader to generate the chain; otherwise at most the full chain.
  const std::uint32_t largest =
      std::max(out.extent.width, std::max(out.extent.height, out.extent.depth));
  const std::uint32_t full_chain = static_cast<std::uint32_t>(std::bit_width(largest));
  out.generate_mips = level_count == 0;
  const std::uint32_t stored = level_count == 0 ? 1U : level_count;
  if (stored > max_stored_levels || stored > full_chain)
    return malformed("levelCount " + std::to_string(level_count) +
                     " is more than the extent has levels (" + std::to_string(full_chain) + ")");

  switch (scheme) {
  case 0:
    out.supercompression = Ktx2Supercompression::none;
    break;
  case 1:
    out.supercompression = Ktx2Supercompression::basis_lz;
    break;
  case 2:
    out.supercompression = Ktx2Supercompression::zstd;
    break;
  case 3:
    out.supercompression = Ktx2Supercompression::zlib;
    break;
  default:
    return std::unexpected(makeError(DecodeError::unsupported_input,
                                     "supercompressionScheme " + std::to_string(scheme) +
                                         " is not one this parser names"));
  }

  // The level index follows the header; every other block comes after it.
  const std::uint64_t index_end = header_size + level_entry_size * stored;
  if (index_end > size)
    return malformed("the level index runs past the end of the input");
  out.levels.reserve(stored);
  for (std::uint32_t i = 0; i < stored; ++i) {
    const std::uint64_t at = header_size + level_entry_size * i;
    Ktx2Level level;
    level.offset = u64(bytes, at);
    level.byte_length = u64(bytes, at + 8);
    level.uncompressed_byte_length = u64(bytes, at + 16);
    const std::string where = "level " + std::to_string(i);
    // BasisLZ stores slices described by the global data; its uncompressed length is 0.
    const bool basis_lz = out.supercompression == Ktx2Supercompression::basis_lz;
    if (level.byte_length == 0 || (level.uncompressed_byte_length == 0 && !basis_lz))
      return malformed(where + " has a length of 0");
    if (!inside(level.offset, level.byte_length, size, index_end))
      return malformed(where + " lies outside the file or inside the header");
    if (out.supercompression == Ktx2Supercompression::none &&
        level.byte_length != level.uncompressed_byte_length)
      return malformed(where + " has different stored and uncompressed sizes without "
                               "supercompression");
    out.levels.push_back(level);
  }

  // The Data Format Descriptor is required; its basic block says the color model and block size.
  if (dfd_length < 4 + basic_block_min_size || !inside(dfd_offset, dfd_length, size, index_end))
    return malformed("the data format descriptor is missing or outside the file");
  out.data_format_descriptor = Ktx2Range{dfd_offset, dfd_length};
  if (u32(bytes, dfd_offset) != dfd_length)
    return malformed("the data format descriptor's total size differs from its byte length");
  const std::uint64_t block = static_cast<std::uint64_t>(dfd_offset) + 4;
  const std::uint32_t word0 = u32(bytes, block);
  const std::uint32_t word1 = u32(bytes, block + 4);
  const std::uint32_t block_size = word1 >> 16U;
  if ((word0 & 0x1FFFFU) != 0 || (word0 >> 17U) != 0)
    return malformed("the first descriptor block is not a basic block of the Khronos vendor");
  if (block_size < basic_block_min_size || block_size > dfd_length - 4)
    return malformed("the basic descriptor block's size is outside the descriptor");
  const std::uint32_t word2 = u32(bytes, block + 8);
  const std::uint32_t word3 = u32(bytes, block + 12);
  out.color_model = colorModelOf(static_cast<std::uint8_t>(word2 & 0xFFU));
  out.color_primaries = static_cast<std::uint8_t>((word2 >> 8U) & 0xFFU);
  out.transfer_function = static_cast<std::uint8_t>((word2 >> 16U) & 0xFFU);
  out.premultiplied_alpha = ((word2 >> 24U) & 1U) != 0;
  out.block_dimensions = {(word3 & 0xFFU) + 1U, ((word3 >> 8U) & 0xFFU) + 1U,
                          ((word3 >> 16U) & 0xFFU) + 1U};

  if (kvd_length != 0) {
    if (!inside(kvd_offset, kvd_length, size, index_end))
      return malformed("the key/value data lies outside the file");
    out.key_value_data = Ktx2Range{kvd_offset, kvd_length};
  }
  if (sgd_length != 0) {
    if (!inside(sgd_offset, sgd_length, size, index_end))
      return malformed("the supercompression global data lies outside the file");
    out.global_data = Ktx2Range{sgd_offset, sgd_length};
  } else if (out.supercompression == Ktx2Supercompression::basis_lz) {
    return malformed("BasisLZ supercompression needs global data");
  }

  out.data.assign(bytes.begin(), bytes.end());
  return out;
}

} // namespace terreate::asset
