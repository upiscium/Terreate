// #325: the KTX2 container parser of Asset. This test links Terreate::Asset alone; it needs no
// Vulkan, no Graphics, no display and no OS- or linker-specific mechanism. Files are built by hand
// from the KTX 2.0 layout (80-byte header and index, level index, data format descriptor, key/value
// data, global data, level data), so every expected value is known without the parser's help.
#include <terreate/asset/ktx2.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.ktx2";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Asset public headers must not pull in Vulkan or GLFW"
#endif

using Bytes = std::vector<std::byte>;

template <typename T> bool hasError(const terreate::Result<T> &result, DecodeError error) {
  return !result && result.error().code() == make_error_code(error);
}

void put32(Bytes &out, std::uint64_t at, std::uint32_t value) {
  for (std::uint32_t i = 0; i < 4; ++i)
    out[at + i] = static_cast<std::byte>((value >> (8U * i)) & 0xFFU);
}
void put64(Bytes &out, std::uint64_t at, std::uint64_t value) {
  put32(out, at, static_cast<std::uint32_t>(value & 0xFFFFFFFFU));
  put32(out, at + 4, static_cast<std::uint32_t>(value >> 32U));
}

// What a fixture file says. Defaults: an 8x8 2D Basis ETC1S texture with a full chain.
struct Spec {
  std::uint32_t vk_format = 0;
  std::uint32_t width = 8;
  std::uint32_t height = 8;
  std::uint32_t depth = 0;
  std::uint32_t layers = 0;
  std::uint32_t faces = 1;
  std::uint32_t levels = 4;
  std::uint32_t scheme = 1; // BasisLZ
  std::uint8_t model = 163; // ETC1S
  std::uint8_t transfer = 2;
  std::uint8_t flags = 0;
  std::uint32_t block = 4;
};

// Layout: header, level index, descriptor (44 bytes), key/value data (8), global data (12, only
// with BasisLZ), then the levels (level i has 16 * (stored - i) bytes), so the last byte of the
// file is the last byte of a level and every truncation cuts something the parser needs.
Bytes build(const Spec &s) {
  const std::uint32_t stored = s.levels == 0 ? 1U : s.levels;
  const std::uint64_t index_end = 80 + 24ULL * stored;
  const std::uint64_t dfd = index_end;
  const std::uint64_t kvd = dfd + 44;
  const std::uint64_t sgd = kvd + 8;
  const std::uint64_t sgd_len = s.scheme == 1 ? 12 : 0;
  std::uint64_t at = sgd + sgd_len;
  std::vector<std::uint64_t> offsets;
  std::vector<std::uint64_t> lengths;
  for (std::uint32_t i = 0; i < stored; ++i) {
    offsets.push_back(at);
    lengths.push_back(16ULL * (stored - i));
    at += lengths.back();
  }
  Bytes out(at, std::byte{0});
  const std::array<std::uint8_t, 12> id{0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32,
                                        0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};
  for (std::size_t i = 0; i < id.size(); ++i)
    out[i] = static_cast<std::byte>(id[i]);
  put32(out, 12, s.vk_format);
  put32(out, 16, 1);
  put32(out, 20, s.width);
  put32(out, 24, s.height);
  put32(out, 28, s.depth);
  put32(out, 32, s.layers);
  put32(out, 36, s.faces);
  put32(out, 40, s.levels);
  put32(out, 44, s.scheme);
  put32(out, 48, static_cast<std::uint32_t>(dfd));
  put32(out, 52, 44);
  put32(out, 56, static_cast<std::uint32_t>(kvd));
  put32(out, 60, 8);
  put64(out, 64, sgd_len != 0 ? sgd : 0);
  put64(out, 72, sgd_len);
  for (std::uint32_t i = 0; i < stored; ++i) {
    put64(out, 80 + 24ULL * i, offsets[i]);
    put64(out, 88 + 24ULL * i, lengths[i]);
    put64(out, 96 + 24ULL * i, s.scheme == 1 ? 0 : lengths[i]); // BasisLZ: 0, as in real files
    for (std::uint64_t k = 0; k < lengths[i]; ++k)
      out[offsets[i] + k] =
          static_cast<std::byte>((static_cast<std::uint64_t>(i) * 31U + k) & 0xFFU);
  }
  put32(out, dfd, 44);                    // total size
  put32(out, dfd + 4, 0);                 // vendor 0, descriptor type 0 (basic)
  put32(out, dfd + 8, 2U | (40U << 16U)); // version 2, block size 40
  put32(out, dfd + 12,
        static_cast<std::uint32_t>(s.model) | (1U << 8U) /* BT.709 */ |
            (static_cast<std::uint32_t>(s.transfer) << 16U) |
            (static_cast<std::uint32_t>(s.flags) << 24U));
  put32(out, dfd + 16, (s.block - 1U) | ((s.block - 1U) << 8U));
  return out;
}

terreate::Result<CompressedImageSource> parse(const Bytes &bytes, const DecodeLimits &limits = {}) {
  return parseKtx2(DecodeInput{bytes, makeSourceIdentity("assets/test.ktx2")}, limits);
}

// A success is internally consistent: every range of the result lies inside its copy of the file.
bool consistent(const CompressedImageSource &image) {
  bool ok = !image.levels.empty() && image.extent.width >= 1 && image.extent.height >= 1 &&
            image.extent.depth >= 1 && image.layers >= 1 && (image.faces == 1 || image.faces == 6);
  for (std::size_t i = 0; i < image.levels.size(); ++i)
    ok = ok && image.levelBytes(i).size() == image.levels[i].byte_length;
  ok =
      ok && image.bytes(image.data_format_descriptor).size() == image.data_format_descriptor.length;
  return ok;
}

void validFiles() {
  const Bytes basis = build({});
  const auto result = parse(basis);
  if (check(result.has_value(), "a Basis ETC1S file parses")) {
    check(result->vk_format == 0 && result->extent == ImageExtent{8, 8, 1} && result->layers == 1 &&
              result->faces == 1 && !result->generate_mips &&
              result->supercompression == Ktx2Supercompression::basis_lz &&
              result->color_model == Ktx2ColorModel::etc1s && result->isSrgb() &&
              result->transfer_function == 2 && result->color_primaries == 1 &&
              !result->premultiplied_alpha &&
              result->block_dimensions == std::array<std::uint32_t, 3>{4, 4, 1},
          "the header and descriptor fields are read");
    check(result->levels.size() == 4 && result->levels[0].byte_length == 64 &&
              result->levels[3].byte_length == 16 &&
              result->levels[0].uncompressed_byte_length == 0,
          "the level index is read, base level first");
    check(result->global_data.length == 12 && result->key_value_data.length == 8 &&
              result->data_format_descriptor.length == 44,
          "the descriptor, key/value and global data ranges are read");
    check(result->data == basis && consistent(*result),
          "the result is a consistent copy of the file");
    const auto level0 = result->levelBytes(0);
    check(level0.size() == 64 && std::to_integer<int>(level0[0]) == 0 &&
              std::to_integer<int>(level0[5]) == 5,
          "levelBytes gives the stored bytes of a level");
    check(result->levelBytes(4).empty() && result->bytes(Ktx2Range{1ULL << 40, 4}).empty(),
          "an out-of-range level or range gives an empty view");
  }

  Spec bc7;
  bc7.vk_format = 145; // VK_FORMAT_BC7_SRGB_BLOCK
  bc7.scheme = 0;
  bc7.model = 1;
  const auto compressed = parse(build(bc7));
  if (check(compressed.has_value(), "a block-compressed file without supercompression parses"))
    check(compressed->vk_format == 145 && compressed->color_model == Ktx2ColorModel::rgbsda &&
              compressed->supercompression == Ktx2Supercompression::none &&
              compressed->global_data.length == 0,
          "a native format keeps its vkFormat and has no global data");

  Spec uastc;
  uastc.scheme = 2; // Zstandard
  uastc.model = 166;
  uastc.levels = 1;
  uastc.width = 4;
  uastc.height = 4;
  const auto zstd = parse(build(uastc));
  if (check(zstd.has_value(), "a Zstandard UASTC file parses"))
    check(zstd->supercompression == Ktx2Supercompression::zstd &&
              zstd->color_model == Ktx2ColorModel::uastc,
          "the supercompression and the UASTC model are read");

  Spec generate;
  generate.levels = 0;
  generate.scheme = 0;
  const auto generated = parse(build(generate));
  if (check(generated.has_value(), "levelCount 0 parses"))
    check(generated->generate_mips && generated->levels.size() == 1,
          "levelCount 0 asks the reader to generate the chain and stores one level");

  Spec cube;
  cube.faces = 6;
  cube.depth = 0;
  cube.layers = 2;
  cube.scheme = 0;
  const auto cubes = parse(build(cube));
  if (check(cubes.has_value(), "an array of cube maps parses"))
    check(cubes->faces == 6 && cubes->layers == 2, "faces and layers are read");

  Spec line;
  line.height = 0;
  line.width = 8;
  line.levels = 4;
  line.scheme = 0;
  const auto one_d = parse(build(line));
  if (check(one_d.has_value(), "a 1D texture parses"))
    check(one_d->extent == ImageExtent{8, 1, 1}, "a height of 0 is a 1D texture");

  Spec volume;
  volume.depth = 8;
  volume.scheme = 0;
  const auto three_d = parse(build(volume));
  if (check(three_d.has_value(), "a 3D texture parses"))
    check(three_d->extent == ImageExtent{8, 8, 8}, "the depth is read");

  Spec premultiplied;
  premultiplied.flags = 1;
  premultiplied.transfer = 1;
  const auto flags = parse(build(premultiplied));
  if (check(flags.has_value(), "a premultiplied linear file parses"))
    check(flags->premultiplied_alpha && !flags->isSrgb(),
          "the premultiplied flag and the linear transfer function are read");
}

void malformedFiles() {
  const Bytes good = build({});
  // Every truncation fails: the file ends in level data, so something is always missing.
  bool all_truncations_fail = true;
  for (std::size_t length = 0; length < good.size(); ++length) {
    const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
    all_truncations_fail = all_truncations_fail && !parse(cut).has_value();
  }
  check(all_truncations_fail, "every truncation of a file is refused");

  Bytes bad_id = good;
  bad_id[0] = std::byte{0};
  check(hasError(parse(bad_id), DecodeError::malformed_input), "a wrong identifier");

  const auto patched32 = [&](std::uint64_t at, std::uint32_t value) {
    Bytes bytes = good;
    put32(bytes, at, value);
    return bytes;
  };
  const auto patched64 = [&](std::uint64_t at, std::uint64_t value) {
    Bytes bytes = good;
    put64(bytes, at, value);
    return bytes;
  };
  check(hasError(parse(patched32(36, 3)), DecodeError::malformed_input), "faceCount 3");
  {
    Bytes bytes = good;
    put32(bytes, 36, 6);
    put32(bytes, 24, 4); // a cube map that is not square
    check(hasError(parse(bytes), DecodeError::malformed_input), "a cube map that is not square");
  }
  check(hasError(parse(patched32(40, 5)), DecodeError::malformed_input),
        "more levels than an 8x8 texture has");
  check(hasError(parse(patched32(40, 33)), DecodeError::malformed_input), "levelCount 33");
  check(hasError(parse(patched32(44, 7)), DecodeError::unsupported_input),
        "an unknown supercompression scheme");
  check(hasError(parse(patched32(20, 0)), DecodeError::dimension_exceeded), "a width of 0");
  {
    Bytes bytes = good;
    put32(bytes, 28, 4);
    put32(bytes, 32, 2);
    check(hasError(parse(bytes), DecodeError::malformed_input), "an array of 3D textures");
  }
  // Level index entries: offset past the end, a range that overflows, inside the header, length 0.
  check(hasError(parse(patched64(80, ~0ULL)), DecodeError::malformed_input),
        "a level offset near 2^64");
  check(hasError(parse(patched64(88, ~0ULL)), DecodeError::malformed_input),
        "a level length near 2^64");
  check(hasError(parse(patched64(80, 4)), DecodeError::malformed_input),
        "a level inside the header");
  check(hasError(parse(patched64(88, 0)), DecodeError::malformed_input), "a level of length 0");
  {
    Spec plain;
    plain.scheme = 0;
    Bytes bytes = build(plain);
    put64(bytes, 96, 1); // uncompressed size differs from the stored size
    check(hasError(parse(bytes), DecodeError::malformed_input),
          "different stored and uncompressed sizes without supercompression");
  }
  {
    Spec zstd;
    zstd.scheme = 2;
    Bytes bytes = build(zstd);
    put64(bytes, 96, 0); // only BasisLZ may have an uncompressed length of 0
    check(hasError(parse(bytes), DecodeError::malformed_input),
          "an uncompressed length of 0 without BasisLZ");
  }
  // The descriptor.
  check(hasError(parse(patched32(52, 0)), DecodeError::malformed_input), "no descriptor");
  check(hasError(parse(patched32(48, 0xFFFFFFF0U)), DecodeError::malformed_input),
        "a descriptor offset near 2^32");
  {
    Bytes bytes = good;
    const std::uint64_t dfd = 80 + 24ULL * 4;
    put32(bytes, dfd, 40); // total size differs from the byte length
    check(hasError(parse(bytes), DecodeError::malformed_input), "a descriptor total size mismatch");
    bytes = good;
    put32(bytes, dfd + 4, 1); // vendor 1
    check(hasError(parse(bytes), DecodeError::malformed_input), "a descriptor of another vendor");
    bytes = good;
    put32(bytes, dfd + 8, 2U | (4000U << 16U)); // block size past the descriptor
    check(hasError(parse(bytes), DecodeError::malformed_input),
          "a basic block larger than the descriptor");
  }
  check(hasError(parse(patched64(72, 0)), DecodeError::malformed_input),
        "BasisLZ without global data");
  check(hasError(parse(patched64(64, ~0ULL)), DecodeError::malformed_input),
        "a global data offset near 2^64");
  check(hasError(parse(patched32(60, 0xFFFFFFFFU)), DecodeError::malformed_input),
        "a key/value length near 2^32");
}

void limits() {
  const Bytes good = build({});
  DecodeLimits small;
  small.max_input_bytes = good.size() - 1;
  check(hasError(parse(good, small), DecodeError::input_too_large), "an input above the limit");
  DecodeLimits narrow;
  narrow.max_dimension = 4;
  check(hasError(parse(good, narrow), DecodeError::dimension_exceeded),
        "a dimension above the limit");
  DecodeLimits few;
  few.max_pixels = 32;
  check(hasError(parse(good, few), DecodeError::pixel_count_exceeded),
        "a pixel count above the limit");
  // A huge declared extent is refused by the limits before anything is allocated from it.
  Bytes huge = good;
  put32(huge, 20, 0x7FFFFFFFU);
  put32(huge, 24, 0x7FFFFFFFU);
  check(hasError(parse(huge), DecodeError::dimension_exceeded), "a huge extent");
}

// Every single-byte change of the header, index and descriptor either fails or gives a
// consistent result; nothing crashes or reads outside the input (run under the sanitizers of the
// project's debug build when they are on).
void mutations() {
  const Bytes good = build({});
  const std::size_t checked = 80 + 24 * 4 + 44;
  std::size_t accepted = 0;
  bool all_consistent = true;
  for (std::size_t at = 0; at < checked; ++at) {
    for (const std::uint8_t value : {std::uint8_t{0x00}, std::uint8_t{0xFF}, std::uint8_t{0x80}}) {
      Bytes bytes = good;
      bytes[at] = static_cast<std::byte>(value);
      const auto result = parse(bytes);
      if (result) {
        ++accepted;
        all_consistent = all_consistent && consistent(*result);
      }
    }
  }
  check(all_consistent, "every accepted mutation gives a consistent result");
  check(accepted > 0, "some mutations (unused or harmless bytes) are still accepted");
}

} // namespace

int main() noexcept {
  try {
    validFiles();
    malformedFiles();
    limits();
    mutations();
  } catch (...) {
    std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped a test\n", test_name);
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ktx2=PASS\n", test_name);
  return EXIT_SUCCESS;
}
