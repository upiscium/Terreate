// #325 step 2: the Basis Universal Adapter transcodes the Basis data of a KTX2 file into a GPU
// block format. CPU-only: it links the Adapter (and so Asset) alone, with no Vulkan, no Graphics,
// no file system and no OS-, compiler- or linker-specific mechanism. The fixtures are tiny real
// files made once with the upstream `basisu` tool (tests/basisu_fixtures.hpp says how); the test
// computes the source pixels they were made from and compares transcoded output against them.
// The fixtures cover ETC1S and UASTC (with and without Zstandard), arrays, cube maps and a cube map
// array (layers and faces together), with several levels.
//
// The tolerance of the lossy comparisons. ETC1S and UASTC are lossy, and a transcode to rgba8
// decodes the supercompressed blocks, so the rgba8 result is compared with the source pixels per
// channel (0..255). The smooth gradients of the fixtures were measured with the pinned Basis
// Universal 2.50; the bounds below leave headroom over the measured maxima but would still catch a
// wrong channel, a flipped row, a wrong layer or face, or a wrong level:
//   UASTC (level 0)  max |error| <= 32 (measured maximum 23, on the alpha ramp of an 8x8 image;
//                    at most 14 on the opaque fixtures)
//   ETC1S (level 0)  max |error| <= 64 (measured maximum 46: ETC1S has one base color per 4x4 block
//                    and a luma-only modifier, so a ramp in one channel is coarse)
// The mean error must stay below a quarter of the bound (measured at most 8.8). A swapped layer,
// face or channel, or a flipped row, gives errors of 100 to 255.
// Block formats are not compared with pixels except BC1 and BC4, which the test decodes itself
// and compares with the rgba8 transcode of the same source: max |error| <= 96 for BC1 (measured
// maximum 70 for UASTC with alpha, 2 for ETC1S) and 32 for BC4 (measured maximum 6). The others are
// checked for size, layout and consistency between formats.
#include <terreate/adapter/asset_basisu/transcoder.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "basisu_fixtures.hpp"

#if defined(BASISU_FORCE_DEVEL_MESSAGES) || defined(BASISD_VERSION_STRING)
#error "No public header of the Adapter may include a Basis Universal header"
#endif

namespace {
namespace asset = terreate::asset;
namespace bu = terreate::adapter::asset_basisu;
namespace fx = basisu_fixtures;

const char *test_name = "adapter.asset_basisu";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

using Result = terreate::Result<asset::CompressedImageData>;

// The tolerances of the lossy comparisons (see the top of the file), per channel, 0..255.
constexpr int uastc_bound = 32;
constexpr int etc1s_bound = 64;
// ETC1S cube map: six faces share the codebooks of one file and each face inverts or keeps a whole
// channel ramp, which one base color and a luma-only modifier per 4x4 block cannot follow (measured
// maximum 95, mean 20.1; the mean bound is a quarter of this one as for the others). The order of
// the faces does not rest on this bound: see layersAndFaces (each face is closest to its own
// source).
constexpr int etc1s_cube_bound = 112;

bool failedWith(const Result &result, bu::BasisuTranscodeError error, const std::string &what) {
  if (!check(!result.has_value(), what + ": must fail"))
    return false;
  return check(result.error().code() == make_error_code(error),
               what + ": wrong error: " + result.error().code().message() + " / " +
                   result.error().detail());
}

// ---------------------------------------------------------------------------------------
// The fixtures and the pixels they were made from
// ---------------------------------------------------------------------------------------

struct Fixture {
  const char *name;
  std::span<const std::uint8_t> bytes;
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t layers;
  std::uint32_t faces;
  std::uint32_t levels;
  bool alpha;
  bool srgb;
  bool uastc;
  bool zstd;
};

const std::array<Fixture, 12> fixtures = {{
    {"etc1s_rgb_16x16", fx::etc1s_rgb_16x16, 16, 16, 1, 1, 5, false, true, false, false},
    {"etc1s_rgba_16x16", fx::etc1s_rgba_16x16, 16, 16, 1, 1, 5, true, true, false, false},
    {"etc1s_array2_16x16", fx::etc1s_array2_16x16, 16, 16, 2, 1, 1, true, true, false, false},
    {"uastc_rgb_16x16", fx::uastc_rgb_16x16, 16, 16, 1, 1, 5, false, false, true, true},
    {"uastc_rgb_10x6", fx::uastc_rgb_10x6, 10, 6, 1, 1, 4, false, false, true, true},
    {"uastc_rgba_8x8", fx::uastc_rgba_8x8, 8, 8, 1, 1, 4, true, true, true, true},
    {"uastc_rgba_8x8_raw", fx::uastc_rgba_8x8_raw, 8, 8, 1, 1, 1, true, true, true, false},
    {"uastc_array2_8x8", fx::uastc_array2_8x8, 8, 8, 2, 1, 1, true, true, true, true},
    {"uastc_cube_8x8", fx::uastc_cube_8x8, 8, 8, 1, 6, 4, false, false, true, true},
    {"etc1s_cube_8x8", fx::etc1s_cube_8x8, 8, 8, 1, 6, 4, false, true, false, false},
    {"uastc_cubearray2_8x8", fx::uastc_cubearray2_8x8, 8, 8, 2, 6, 4, false, false, true, true},
    {"uastc_rgb_10x6_raw", fx::uastc_rgb_10x6_raw, 10, 6, 1, 1, 4, false, false, true, false},
}};

struct Rgba {
  int r = 0;
  int g = 0;
  int b = 0;
  int a = 0;
};

// The source pixel formula of tests/tools/make_basisu_fixtures.sh.
struct Size {
  std::uint32_t width;
  std::uint32_t height;
};
struct Texel {
  std::uint32_t x;
  std::uint32_t y;
};

Rgba sourcePixel(Size size, unsigned variant, Texel texel) {
  const auto w = static_cast<int>(size.width);
  const auto h = static_cast<int>(size.height);
  const auto xi = static_cast<int>(texel.x);
  const auto yi = static_cast<int>(texel.y);
  Rgba p;
  p.r = xi * 255 / (w - 1);
  p.g = yi * 255 / (h - 1);
  p.b = 64 + (xi + yi) * 127 / (w + h - 2);
  p.a = 255 - (xi + yi) * 191 / (w + h - 2);
  if ((variant & 1U) != 0)
    p.r = 255 - p.r;
  if ((variant & 2U) != 0)
    p.g = 255 - p.g;
  if ((variant & 4U) != 0)
    p.b = 255 - p.b;
  if ((variant & 8U) != 0) { // the channels rotate: (r, g, b) -> (g, b, r)
    const int t = p.r;
    p.r = p.g;
    p.g = p.b;
    p.b = t;
  }
  return p;
}

// The variant of an image of a fixture: layer l of an array is variant l; face f of a cube is
// variant f; a plain image is variant 0. A cube map array has the images 0..11 in the order
// layer * 6 + face, made from the variants 0..5 and 8..13 (twelve pairwise distinct pictures).
unsigned variantOf(const Fixture &fixture, std::uint32_t layer, std::uint32_t face) {
  if (fixture.faces == 6 && fixture.layers > 1) {
    const unsigned index = layer * 6U + face;
    return index < 6U ? index : index + 2U;
  }
  return fixture.faces == 6 ? face : layer;
}

// The bound on the maximum error of a fixture's rgba8 level 0 (the mean must stay below a quarter).
int boundOf(const Fixture &fixture) {
  if (fixture.uastc)
    return uastc_bound;
  return fixture.faces == 6 ? etc1s_cube_bound : etc1s_bound;
}

asset::ByteView view(std::span<const std::uint8_t> bytes) { return std::as_bytes(bytes); }

asset::CompressedImageSource parsed(const Fixture &fixture) {
  asset::DecodeInput input;
  input.bytes = view(fixture.bytes);
  auto source = asset::parseKtx2(input);
  if (!source) {
    check(false, std::string("parseKtx2 must accept the fixture ") + fixture.name + ": " +
                     source.error().detail());
    std::abort();
  }
  return std::move(*source);
}

asset::TranscodeRequest requestFor(asset::CompressedFormat target) {
  asset::TranscodeRequest request;
  request.target = target;
  return request;
}

constexpr std::array<asset::CompressedFormat, 9> all_targets = {
    asset::CompressedFormat::rgba8,         asset::CompressedFormat::bc1_rgb,
    asset::CompressedFormat::bc3_rgba,      asset::CompressedFormat::bc4_r,
    asset::CompressedFormat::bc5_rg,        asset::CompressedFormat::bc7_rgba,
    asset::CompressedFormat::etc2_rgb,      asset::CompressedFormat::etc2_rgba,
    asset::CompressedFormat::astc_4x4_rgba,
};

// The request that a given target needs for a given fixture to succeed: the RGB-only targets
// need the application to accept dropping alpha, sRGB data needs an explicit interpretation for
// the one- and two-channel targets.
asset::TranscodeRequest workingRequest(const Fixture &fixture, asset::CompressedFormat target) {
  asset::TranscodeRequest request = requestFor(target);
  request.discard_alpha = fixture.alpha;
  if (asset::componentCount(target) < 3)
    request.interpretation = asset::ColorInterpretation::linear;
  return request;
}

// Whether the target can work at all for the fixture (bc5 takes red and alpha).
bool targetFits(const Fixture &fixture, asset::CompressedFormat target) {
  return target != asset::CompressedFormat::bc5_rg || fixture.alpha;
}

// ---------------------------------------------------------------------------------------
// Every target of every fixture
// ---------------------------------------------------------------------------------------

void everyTarget() {
  for (const Fixture &fixture : fixtures) {
    const asset::CompressedImageSource source = parsed(fixture);
    for (const asset::CompressedFormat target : all_targets) {
      const std::string what =
          std::string(fixture.name) + " -> format " + std::to_string(static_cast<unsigned>(target));
      if (!targetFits(fixture, target))
        continue;
      const Result result = bu::transcodeKtx2(source, workingRequest(fixture, target));
      if (!check(result.has_value(), what + ": " + (result ? "" : result.error().detail())))
        continue;
      const asset::CompressedImageData &image = *result;
      check(image.format == target, what + ": format");
      check(image.extent.width == fixture.width && image.extent.height == fixture.height &&
                image.extent.depth == 1,
            what + ": extent");
      check(image.layers == fixture.layers && image.faces == fixture.faces,
            what + ": layers/faces");
      check(image.levels.size() == fixture.levels, what + ": level count");
      check(asset::validate(image).has_value(), what + ": validate");
      // Sizes: every level is layers * faces images of whole blocks, back to back.
      std::size_t expected_total = 0;
      for (std::uint32_t level = 0; level < image.levels.size(); ++level) {
        const asset::ImageExtent size = asset::mipExtent(image.extent, level);
        const std::uint64_t one = asset::imageByteSize(target, size.width, size.height).value_or(0);
        const std::size_t level_bytes = one * fixture.layers * fixture.faces;
        check(image.levels[level].byte_length == level_bytes, what + ": level size");
        check(image.levels[level].offset == expected_total, what + ": level offset");
        expected_total += level_bytes;
      }
      check(image.data.size() == expected_total, what + ": total size");
      // The interpretation is carried from the source unless the request says otherwise.
      const bool narrow = asset::componentCount(target) < 3;
      check(image.interpretation == (narrow         ? asset::ColorInterpretation::linear
                                     : fixture.srgb ? asset::ColorInterpretation::srgb
                                                    : asset::ColorInterpretation::linear),
            what + ": interpretation");
      const bool alpha_out = fixture.alpha && asset::hasAlpha(target);
      check(image.alpha == (alpha_out ? asset::AlphaMode::straight : asset::AlphaMode::none),
            what + ": alpha mode");
      // Block data is not all zero (the buffer was written to).
      check(std::any_of(image.data.begin(), image.data.end(),
                        [](std::byte b) { return b != std::byte{0}; }),
            what + ": data was written");
    }
  }
}

// ---------------------------------------------------------------------------------------
// rgba8 against the source pixels
// ---------------------------------------------------------------------------------------

struct Error {
  int max = 0;
  double mean = 0;
};

Error compareLevel0(const Fixture &fixture, const asset::CompressedImageData &image, bool alpha) {
  int worst = 0;
  double sum = 0;
  std::size_t count = 0;
  for (std::uint32_t layer = 0; layer < image.layers; ++layer) {
    for (std::uint32_t face = 0; face < image.faces; ++face) {
      const auto bytes = image.imageBytes(0, layer, face);
      if (!check(bytes.has_value(), "imageBytes of an rgba8 result"))
        return {};
      const unsigned variant = variantOf(fixture, layer, face);
      for (std::uint32_t y = 0; y < fixture.height; ++y) {
        for (std::uint32_t x = 0; x < fixture.width; ++x) {
          const Rgba want = sourcePixel({fixture.width, fixture.height}, variant, {x, y});
          const std::size_t at = (static_cast<std::size_t>(y) * fixture.width + x) * 4;
          const int got[4] = {
              std::to_integer<int>((*bytes)[at]), std::to_integer<int>((*bytes)[at + 1]),
              std::to_integer<int>((*bytes)[at + 2]), std::to_integer<int>((*bytes)[at + 3])};
          const int wants[4] = {want.r, want.g, want.b, alpha ? want.a : 255};
          for (int c = 0; c < 4; ++c) {
            const int diff = std::abs(got[c] - wants[c]);
            worst = std::max(worst, diff);
            sum += diff;
            ++count;
          }
        }
      }
    }
  }
  return {worst, count == 0 ? 0.0 : sum / static_cast<double>(count)};
}

void rgba8PixelsMatchTheSource() {
  const bool verbose = std::getenv("TERREATE_BASISU_TEST_VERBOSE") != nullptr;
  for (const Fixture &fixture : fixtures) {
    const asset::CompressedImageSource source = parsed(fixture);
    const Result result = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::rgba8));
    if (!check(result.has_value(), std::string(fixture.name) + ": rgba8 transcode"))
      continue;
    const Error error = compareLevel0(fixture, *result, fixture.alpha);
    if (verbose)
      std::printf("%s: %s max error %d mean %.2f\n", test_name, fixture.name, error.max,
                  error.mean);
    const int bound = boundOf(fixture);
    check(error.max <= bound, std::string(fixture.name) + ": max error " +
                                  std::to_string(error.max) + " is above " + std::to_string(bound));
    check(error.mean <= bound / 4.0, std::string(fixture.name) + ": mean error is small");
    // An image without alpha decodes to opaque alpha; with alpha the corner values differ.
    const auto bytes = result->imageBytes(0, 0, 0);
    if (bytes) {
      check(fixture.alpha || std::to_integer<int>((*bytes)[3]) == 255, "opaque source: alpha 255");
      if (fixture.alpha) {
        const std::size_t last = (static_cast<std::size_t>(fixture.width) * fixture.height - 1) * 4;
        check(std::to_integer<int>((*bytes)[3]) > 220 &&
                  std::to_integer<int>((*bytes)[last + 3]) < 110,
              std::string(fixture.name) + ": the alpha ramp runs from opaque to transparent");
      }
    }
  }
}

// Every level of the chain decodes: a lower level is a smoothed copy of the one above it, so its
// pixels are in the same range, and it has the size of its level.
void rgba8LowerLevels() {
  const Fixture &fixture = fixtures[3]; // uastc_rgb_16x16, 5 levels
  const asset::CompressedImageSource source = parsed(fixture);
  const Result result = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::rgba8));
  if (!check(result.has_value(), "rgba8 of the mip chain"))
    return;
  for (std::uint32_t level = 0; level < 5; ++level) {
    const auto bytes = result->imageBytes(level, 0, 0);
    if (!check(bytes.has_value(), "imageBytes of a level"))
      continue;
    const std::uint32_t size = 16U >> level;
    check(bytes->size() == static_cast<std::size_t>(size) * size * 4, "the level has its size");
    // Red grows to the right in every level (a flipped or unrelated level would not).
    const int left = std::to_integer<int>((*bytes)[0]);
    const int right = std::to_integer<int>((*bytes)[(static_cast<std::size_t>(size) - 1) * 4]);
    check(size == 1 || right > left + 100 / static_cast<int>(1U << level) - 1,
          "red grows to the right in level " + std::to_string(level));
  }
}

// The mean per-channel error of one decoded rgba8 image (level 0) against the source of `variant`.
double meanErrorToVariant(const Fixture &fixture, std::span<const std::byte> bytes,
                          unsigned variant) {
  double sum = 0;
  for (std::uint32_t y = 0; y < fixture.height; ++y) {
    for (std::uint32_t x = 0; x < fixture.width; ++x) {
      const Rgba want = sourcePixel({fixture.width, fixture.height}, variant, {x, y});
      const std::size_t at = (static_cast<std::size_t>(y) * fixture.width + x) * 4;
      sum += std::abs(std::to_integer<int>(bytes[at]) - want.r) +
             std::abs(std::to_integer<int>(bytes[at + 1]) - want.g) +
             std::abs(std::to_integer<int>(bytes[at + 2]) - want.b);
    }
  }
  return sum / (3.0 * fixture.width * fixture.height);
}

// Layers and faces: each image of the array and of the cube map holds its own pixels.
void layersAndFaces() {
  for (const Fixture &fixture : fixtures) {
    if (fixture.layers == 1 && fixture.faces == 1)
      continue;
    const asset::CompressedImageSource source = parsed(fixture);
    const Result result = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::rgba8));
    if (!check(result.has_value(), std::string(fixture.name) + ": rgba8 of layers/faces"))
      continue;
    const Error error = compareLevel0(fixture, *result, fixture.alpha);
    check(error.max <= boundOf(fixture),
          std::string(fixture.name) + ": every layer/face matches its own source");
    // The order: every image (layer, face) is closer to the source of its own variant than to the
    // source of any other variant of the fixture (a swapped pair of faces is off by a mean of
    // 20 to 100, so the comparison is made on the decoded pixels, not on a tolerance).
    for (std::uint32_t layer = 0; layer < fixture.layers; ++layer) {
      for (std::uint32_t face = 0; face < fixture.faces; ++face) {
        const auto bytes = result->imageBytes(0, layer, face);
        if (!check(bytes.has_value(), "an image of the fixture"))
          return;
        const unsigned own = variantOf(fixture, layer, face);
        const double own_error = meanErrorToVariant(fixture, *bytes, own);
        for (std::uint32_t other_layer = 0; other_layer < fixture.layers; ++other_layer) {
          for (std::uint32_t other_face = 0; other_face < fixture.faces; ++other_face) {
            const unsigned other = variantOf(fixture, other_layer, other_face);
            if (other == own)
              continue;
            check(meanErrorToVariant(fixture, *bytes, other) > own_error,
                  std::string(fixture.name) + ": layer " + std::to_string(layer) + " face " +
                      std::to_string(face) + " is closest to its own picture, not to layer " +
                      std::to_string(other_layer) + " face " + std::to_string(other_face));
          }
        }
      }
    }
    // Distinct images: the first pixel (red, green, blue) of every pair of images differs by at
    // least 40 in some channel, so a swap of any two faces or layers is not hidden (the pictures
    // differ by whole channel inversions or rotations, 191 or more apart where they differ).
    std::vector<std::array<int, 3>> firsts;
    for (std::uint32_t layer = 0; layer < fixture.layers; ++layer) {
      for (std::uint32_t face = 0; face < fixture.faces; ++face) {
        const auto bytes = result->imageBytes(0, layer, face);
        if (!check(bytes.has_value(), "an image of the fixture"))
          return;
        firsts.push_back({std::to_integer<int>((*bytes)[0]), std::to_integer<int>((*bytes)[1]),
                          std::to_integer<int>((*bytes)[2])});
      }
    }
    for (std::size_t i = 0; i < firsts.size(); ++i) {
      for (std::size_t j = i + 1; j < firsts.size(); ++j) {
        int far = 0;
        for (std::size_t c = 0; c < 3; ++c)
          far = std::max(far, std::abs(firsts[i][c] - firsts[j][c]));
        check(far >= 40, std::string(fixture.name) + ": images " + std::to_string(i) + " and " +
                             std::to_string(j) + " must differ");
      }
    }
  }
}

// The same UASTC picture with and without Zstandard (uastc_rgb_10x6 and uastc_rgb_10x6_raw, four
// levels each) transcodes to identical output for every target: supercompression changes the
// file, not the texels.
void zstdOnlyChangesTheContainer() {
  if (!check(std::string(fixtures[4].name) == "uastc_rgb_10x6" &&
                 std::string(fixtures[11].name) == "uastc_rgb_10x6_raw",
             "the fixture indexes of the zstd comparison"))
    return;
  const asset::CompressedImageSource compressed = parsed(fixtures[4]); // uastc_rgb_10x6
  const asset::CompressedImageSource raw = parsed(fixtures[11]);       // uastc_rgb_10x6_raw
  check(compressed.levels.size() == 4 && raw.levels.size() == 4,
        "both 10x6 files have four levels");
  for (const asset::CompressedFormat target : all_targets) {
    if (!targetFits(fixtures[4], target))
      continue;
    const std::string what =
        "zstd or not -> format " + std::to_string(static_cast<unsigned>(target));
    const Result a = bu::transcodeKtx2(compressed, workingRequest(fixtures[4], target));
    const Result b = bu::transcodeKtx2(raw, workingRequest(fixtures[11], target));
    if (!check(a && b, what + ": both transcode"))
      continue;
    check(a->data == b->data && a->levels.size() == b->levels.size(),
          what + ": identical blocks with and without Zstandard");
  }
}

// A 10x6 image is not a multiple of the block size: the rgba8 result has exactly its pixels, the
// block formats are padded to whole blocks.
void partialBlocks() {
  const Fixture &fixture = fixtures[4]; // uastc_rgb_10x6
  const asset::CompressedImageSource source = parsed(fixture);
  const Result rgba = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::rgba8));
  const Result bc7 = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::bc7_rgba));
  if (!check(rgba && bc7, "10x6 transcodes"))
    return;
  check(rgba->levels[0].byte_length == std::size_t{10} * 6 * 4, "10x6 rgba8 is exactly 60 texels");
  check(bc7->levels[0].byte_length == std::size_t{3} * 2 * 16, "10x6 bc7 is 3x2 blocks");
  check(rgba->levels[1].byte_length == std::size_t{5} * 3 * 4, "the next level is 5x3");
  check(bc7->levels[1].byte_length == std::size_t{2} * 1 * 16, "5x3 bc7 is 2x1 blocks");
  check(compareLevel0(fixture, *rgba, false).max <= uastc_bound, "10x6 pixels match the source");
}

// ---------------------------------------------------------------------------------------
// Block formats against each other and against rgba8
// ---------------------------------------------------------------------------------------

// BC1 (DXT1) block decode; 4 bytes per texel of the 4x4 block, rgba.
void decodeBc1(const std::byte *block, std::array<Rgba, 16> &out) {
  const auto u16 = [&](int i) {
    return static_cast<int>(std::to_integer<unsigned>(block[i]) |
                            (std::to_integer<unsigned>(block[i + 1]) << 8U));
  };
  const int c0 = u16(0);
  const int c1 = u16(2);
  const auto expand = [](int c) {
    const int r = (c >> 11) & 31;
    const int g = (c >> 5) & 63;
    const int b = c & 31;
    return Rgba{(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2), 255};
  };
  std::array<Rgba, 4> palette{};
  palette[0] = expand(c0);
  palette[1] = expand(c1);
  const auto mix = [](const Rgba &a, const Rgba &b, int wa, int wb, int div) {
    return Rgba{(a.r * wa + b.r * wb) / div, (a.g * wa + b.g * wb) / div,
                (a.b * wa + b.b * wb) / div, 255};
  };
  if (c0 > c1) {
    palette[2] = mix(palette[0], palette[1], 2, 1, 3);
    palette[3] = mix(palette[0], palette[1], 1, 2, 3);
  } else {
    palette[2] = mix(palette[0], palette[1], 1, 1, 2);
    palette[3] = Rgba{0, 0, 0, 0};
  }
  unsigned bits = 0;
  for (int i = 0; i < 4; ++i)
    bits |= std::to_integer<unsigned>(block[4 + i]) << (8U * static_cast<unsigned>(i));
  for (unsigned i = 0; i < 16; ++i)
    out[i] = palette[(bits >> (2U * i)) & 3U];
}

// BC4 block decode: the 16 red values.
void decodeBc4(const std::byte *block, std::array<int, 16> &out) {
  const int a0 = std::to_integer<int>(block[0]);
  const int a1 = std::to_integer<int>(block[1]);
  std::array<int, 8> palette{};
  palette[0] = a0;
  palette[1] = a1;
  if (a0 > a1) {
    for (int i = 1; i < 7; ++i)
      palette[static_cast<std::size_t>(i) + 1] = ((7 - i) * a0 + i * a1) / 7;
  } else {
    for (int i = 1; i < 5; ++i)
      palette[static_cast<std::size_t>(i) + 1] = ((5 - i) * a0 + i * a1) / 5;
    palette[6] = 0;
    palette[7] = 255;
  }
  std::uint64_t bits = 0;
  for (unsigned i = 0; i < 6; ++i)
    bits |= static_cast<std::uint64_t>(std::to_integer<unsigned>(block[2 + i])) << (8U * i);
  for (unsigned i = 0; i < 16; ++i)
    out[i] = palette[(bits >> (3U * i)) & 7U];
}

void blockFormats() {
  for (const Fixture &fixture : fixtures) {
    if (fixture.layers != 1 || fixture.faces != 1)
      continue;
    const asset::CompressedImageSource source = parsed(fixture);
    const Result rgba = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::rgba8));
    const Result bc1 =
        bu::transcodeKtx2(source, workingRequest(fixture, asset::CompressedFormat::bc1_rgb));
    const Result bc4 =
        bu::transcodeKtx2(source, workingRequest(fixture, asset::CompressedFormat::bc4_r));
    const Result bc3 = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::bc3_rgba));
    const Result etc_rgb =
        bu::transcodeKtx2(source, workingRequest(fixture, asset::CompressedFormat::etc2_rgb));
    const Result etc_rgba =
        bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::etc2_rgba));
    if (!check(rgba && bc1 && bc4 && bc3 && etc_rgb && etc_rgba,
               std::string(fixture.name) + ": block transcodes"))
      continue;
    const std::string what = fixture.name;
    // BC1 and BC4 decoded here, against the rgba8 transcode of the same source (texel by texel,
    // block rows top-first, so a flipped or shuffled block order is caught).
    int worst1 = 0;
    int worst4 = 0;
    const std::uint32_t bw = (fixture.width + 3) / 4;
    const std::uint32_t bh = (fixture.height + 3) / 4;
    for (std::uint32_t by = 0; by < bh; ++by) {
      for (std::uint32_t bx = 0; bx < bw; ++bx) {
        std::array<Rgba, 16> c1{};
        std::array<int, 16> r4{};
        decodeBc1(bc1->data.data() + (static_cast<std::size_t>(by) * bw + bx) * 8, c1);
        decodeBc4(bc4->data.data() + (static_cast<std::size_t>(by) * bw + bx) * 8, r4);
        for (std::uint32_t ty = 0; ty < 4; ++ty) {
          for (std::uint32_t tx = 0; tx < 4; ++tx) {
            const std::uint32_t x = bx * 4 + tx;
            const std::uint32_t y = by * 4 + ty;
            if (x >= fixture.width || y >= fixture.height)
              continue;
            const std::size_t at = (static_cast<std::size_t>(y) * fixture.width + x) * 4;
            const Rgba &p = c1[ty * 4 + tx];
            const auto ref = [&](std::size_t c) {
              return std::to_integer<int>(rgba->data[at + c]);
            };
            worst1 = std::max(
                {worst1, std::abs(p.r - ref(0)), std::abs(p.g - ref(1)), std::abs(p.b - ref(2))});
            worst4 = std::max(worst4, std::abs(r4[ty * 4 + tx] - ref(0)));
          }
        }
      }
    }
    if (std::getenv("TERREATE_BASISU_TEST_VERBOSE") != nullptr)
      std::printf("%s: %s BC1 max %d BC4 max %d\n", test_name, fixture.name, worst1, worst4);
    check(worst1 <= 96, what + ": BC1 decodes close to rgba8 (max " + std::to_string(worst1) + ")");
    check(worst4 <= 32, what + ": BC4 decodes close to rgba8 (max " + std::to_string(worst4) + ")");
    // BC3 is a BC4 alpha block then a BC1 block; ETC2 RGBA is an EAC alpha block then an ETC1
    // block: their color halves are the RGB-only targets of the same source.
    bool bc3_color = true;
    bool etc_color = true;
    for (std::size_t block = 0; block < static_cast<std::size_t>(bw) * bh; ++block) {
      for (std::size_t i = 0; i < 8; ++i) {
        bc3_color = bc3_color && bc3->data[block * 16 + 8 + i] == bc1->data[block * 8 + i];
        etc_color = etc_color && etc_rgba->data[block * 16 + 8 + i] == etc_rgb->data[block * 8 + i];
      }
    }
    check(bc3_color, what + ": the color half of BC3 is the BC1 result");
    check(etc_color, what + ": the color half of ETC2 RGBA is the ETC2 RGB result");
  }
}

// ---------------------------------------------------------------------------------------
// Refusals: the library never changes the target or the meaning silently
// ---------------------------------------------------------------------------------------

void refusals() {
  const asset::CompressedImageSource alpha_source = parsed(fixtures[1]);  // etc1s rgba, sRGB
  const asset::CompressedImageSource opaque_source = parsed(fixtures[0]); // etc1s rgb, sRGB
  const asset::CompressedImageSource linear_source = parsed(fixtures[3]); // uastc rgb, linear

  // A target without alpha for a source with alpha.
  for (const auto target : {asset::CompressedFormat::bc1_rgb, asset::CompressedFormat::etc2_rgb})
    failedWith(bu::transcodeKtx2(alpha_source, requestFor(target)),
               bu::BasisuTranscodeError::unsupported_target, "an RGB target for alpha");
  {
    asset::TranscodeRequest request = requestFor(asset::CompressedFormat::bc1_rgb);
    request.discard_alpha = true;
    const Result result = bu::transcodeKtx2(alpha_source, request);
    check(result && result->alpha == asset::AlphaMode::none,
          "discard_alpha accepts the loss and the result has no alpha");
  }
  // An opaque source needs no such flag.
  check(bu::transcodeKtx2(opaque_source, requestFor(asset::CompressedFormat::bc1_rgb)).has_value(),
        "an RGB target for an opaque source");

  // bc5 needs the source's second channel (alpha).
  failedWith(bu::transcodeKtx2(linear_source, requestFor(asset::CompressedFormat::bc5_rg)),
             bu::BasisuTranscodeError::unsupported_target, "bc5 for a source without alpha");
  {
    asset::TranscodeRequest request = requestFor(asset::CompressedFormat::bc5_rg);
    request.interpretation = asset::ColorInterpretation::normal_map;
    const Result result = bu::transcodeKtx2(alpha_source, request);
    check(result && result->interpretation == asset::ColorInterpretation::normal_map,
          "bc5 for a source with alpha and an explicit normal map interpretation");
  }

  // sRGB data into a target without an sRGB variant: refused unless the application says what the
  // data is.
  failedWith(bu::transcodeKtx2(opaque_source, requestFor(asset::CompressedFormat::bc4_r)),
             bu::BasisuTranscodeError::unsupported_target, "sRGB source to bc4 without a choice");
  {
    asset::TranscodeRequest request = requestFor(asset::CompressedFormat::bc4_r);
    request.interpretation = asset::ColorInterpretation::linear;
    check(bu::transcodeKtx2(opaque_source, request).has_value(),
          "sRGB source to bc4 with an explicit linear interpretation");
    request.interpretation = asset::ColorInterpretation::normal_map;
    failedWith(bu::transcodeKtx2(opaque_source, request),
               bu::BasisuTranscodeError::unsupported_target, "a normal map in one channel");
  }
  // The linear source's default interpretation is linear; an explicit sRGB overrides it.
  {
    const Result linear =
        bu::transcodeKtx2(linear_source, requestFor(asset::CompressedFormat::bc7_rgba));
    check(linear && linear->interpretation == asset::ColorInterpretation::linear,
          "a linear source gives linear data");
    asset::TranscodeRequest request = requestFor(asset::CompressedFormat::bc7_rgba);
    request.interpretation = asset::ColorInterpretation::srgb;
    const Result srgb = bu::transcodeKtx2(linear_source, request);
    check(srgb && srgb->interpretation == asset::ColorInterpretation::srgb,
          "an explicit interpretation is honored");
  }
  // Premultiplied alpha is carried.
  {
    asset::CompressedImageSource source = alpha_source;
    source.premultiplied_alpha = true;
    const Result bc7 = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::bc7_rgba));
    check(bc7 && bc7->alpha == asset::AlphaMode::premultiplied, "premultiplied alpha is carried");
  }
  // A format value that is not one of the enumerators.
  failedWith(
      bu::transcodeKtx2(opaque_source, requestFor(static_cast<asset::CompressedFormat>(200))),
      bu::BasisuTranscodeError::unsupported_target, "an unknown target");
}

// Sources this Adapter does not transcode, built by editing a parsed fixture.
void unsupportedSources() {
  const asset::CompressedImageSource base = parsed(fixtures[3]); // uastc, zstd
  const auto target = requestFor(asset::CompressedFormat::bc7_rgba);
  const auto refused = [&](const asset::CompressedImageSource &source,
                           bu::BasisuTranscodeError error, const std::string &what) {
    failedWith(bu::transcodeKtx2(source, target), error, what);
  };
  {
    auto source = base;
    source.vk_format = 37; // VK_FORMAT_R8G8B8A8_UNORM: a native-format KTX2, not Basis data
    refused(source, bu::BasisuTranscodeError::unsupported_basisu, "a native GPU format");
  }
  {
    auto source = base;
    source.color_model = asset::Ktx2ColorModel::rgbsda;
    refused(source, bu::BasisuTranscodeError::unsupported_basisu, "another color model");
  }
  {
    auto source = base;
    source.extent.depth = 4;
    refused(source, bu::BasisuTranscodeError::unsupported_basisu, "a 3D texture");
  }
  {
    auto source = base;
    source.supercompression = asset::Ktx2Supercompression::zlib;
    refused(source, bu::BasisuTranscodeError::unsupported_basisu, "zlib supercompression");
  }
  {
    auto source = base;
    source.generate_mips = true;
    refused(source, bu::BasisuTranscodeError::unsupported_basisu, "levels to be generated");
  }
  {
    auto source = base;
    source.block_dimensions = {6, 6, 1};
    refused(source, bu::BasisuTranscodeError::unsupported_basisu, "a block size other than 4x4");
  }
  {
    auto source = parsed(fixtures[0]); // etc1s
    source.supercompression = asset::Ktx2Supercompression::zstd;
    refused(source, bu::BasisuTranscodeError::malformed_basisu, "ETC1S without BasisLZ");
  }
}

// Sources that contradict themselves or their data are malformed, not transcoded.
void inconsistentSources() {
  const auto target = requestFor(asset::CompressedFormat::bc7_rgba);
  for (const Fixture &fixture : fixtures) {
    const asset::CompressedImageSource base = parsed(fixture);
    const auto malformed = [&](const asset::CompressedImageSource &source, const char *what) {
      failedWith(bu::transcodeKtx2(source, target), bu::BasisuTranscodeError::malformed_basisu,
                 std::string(fixture.name) + ": " + what);
    };
    {
      auto source = base;
      source.extent.width += 4; // the file's header says otherwise
      malformed(source, "a wider extent than the file");
    }
    {
      auto source = base;
      source.extent.height = 0;
      malformed(source, "a zero height");
    }
    {
      auto source = base;
      source.layers += 1;
      malformed(source, "an extra layer");
    }
    {
      auto source = base;
      source.layers = 0;
      malformed(source, "no layers");
    }
    {
      auto source = base;
      source.faces = 3;
      malformed(source, "3 faces");
    }
    {
      auto source = base;
      source.levels.clear();
      malformed(source, "no levels");
    }
    {
      auto source = base;
      source.levels.push_back(source.levels.back());
      malformed(source, "an extra level");
    }
    {
      auto source = base;
      source.levels[0].offset += 1;
      malformed(source, "a level table that differs from the file");
    }
    {
      auto source = base;
      source.levels[0].byte_length -= 1;
      malformed(source, "a shorter level than the file says");
    }
    {
      auto source = base;
      source.data.clear();
      malformed(source, "no data");
    }
    {
      auto source = base;
      source.data.resize(source.data.size() / 2); // truncated data under an intact level table
      const Result result = bu::transcodeKtx2(source, target);
      check(!result.has_value(), std::string(fixture.name) + ": truncated data is refused");
    }
    if (fixture.uastc) {
      auto source = base;
      source.levels[0].uncompressed_byte_length += 16;
      if (fixture.zstd)
        malformed(source, "a Zstandard level that declares more data than its extent implies");
    }
  }
}

// ---------------------------------------------------------------------------------------
// Limits: checked before anything is allocated
// ---------------------------------------------------------------------------------------

void limits() {
  const asset::CompressedImageSource zstd_source =
      parsed(fixtures[3]); // uastc zstd 16x16, 5 levels
  const asset::CompressedImageSource etc_source = parsed(fixtures[0]);
  const auto limited = [](asset::CompressedFormat target, auto &&edit) {
    asset::TranscodeRequest request = requestFor(target);
    edit(request.limits);
    return request;
  };
  const auto exceeded = [&](const asset::CompressedImageSource &source,
                            const asset::TranscodeRequest &request, const char *what) {
    failedWith(bu::transcodeKtx2(source, request), bu::BasisuTranscodeError::limit_exceeded, what);
  };
  exceeded(
      etc_source,
      limited(asset::CompressedFormat::rgba8, [](auto &l) { l.max_output_bytes = 16 * 16 * 4; }),
      "an output limit one byte below the mip chain");
  check(bu::transcodeKtx2(etc_source, limited(asset::CompressedFormat::rgba8,
                                              [](auto &l) { l.max_output_bytes = 1364; }))
            .has_value(),
        "an output limit exactly the size of the chain (1024 + 256 + 64 + 16 + 4)");
  exceeded(etc_source,
           limited(asset::CompressedFormat::rgba8, [](auto &l) { l.max_output_bytes = 1363; }),
           "an output limit of one byte less");
  exceeded(etc_source,
           limited(asset::CompressedFormat::bc7_rgba, [](auto &l) { l.max_output_bytes = 0; }),
           "an output limit of 0");
  exceeded(etc_source,
           limited(asset::CompressedFormat::bc7_rgba,
                   [size = etc_source.data.size()](auto &l) { l.max_input_bytes = size - 1; }),
           "an input limit below the file");
  exceeded(etc_source,
           limited(asset::CompressedFormat::bc7_rgba, [](auto &l) { l.max_dimension = 8; }),
           "a dimension limit below the extent");
  exceeded(etc_source,
           limited(asset::CompressedFormat::bc7_rgba, [](auto &l) { l.max_pixels = 255; }),
           "a pixel limit below the extent");
  exceeded(etc_source,
           limited(asset::CompressedFormat::bc7_rgba, [](auto &l) { l.max_images = 4; }),
           "an image limit below the level count");
  exceeded(zstd_source,
           limited(asset::CompressedFormat::bc7_rgba, [](auto &l) { l.max_working_bytes = 255; }),
           "a working memory limit below the largest Zstandard level");
  check(bu::transcodeKtx2(zstd_source, limited(asset::CompressedFormat::bc7_rgba,
                                               [](auto &l) { l.max_working_bytes = 256; }))
            .has_value(),
        "a working memory limit exactly the largest level (16 blocks of 16 bytes)");

  // A hostile source: a huge declared extent. The defaults refuse it by the pixel limit; with the
  // limits raised the output size (computed, not allocated) is what stops it; with every limit
  // raised the file is refused because it does not say what its extent implies. In no case is
  // anything near the declared size allocated.
  asset::CompressedImageSource huge = zstd_source;
  huge.extent.width = 16'384;
  huge.extent.height = 16'384;
  exceeded(huge, requestFor(asset::CompressedFormat::rgba8),
           "a 16384x16384 extent, default limits");
  asset::TranscodeRequest raised = requestFor(asset::CompressedFormat::rgba8);
  raised.limits.max_pixels = std::numeric_limits<std::uint64_t>::max();
  exceeded(huge, raised, "a 16384x16384 extent, raised pixel limit: the output limit stops it");
  raised.limits.max_output_bytes = std::numeric_limits<std::uint64_t>::max();
  raised.limits.max_working_bytes = std::numeric_limits<std::uint64_t>::max();
  raised.limits.max_dimension = std::numeric_limits<std::uint32_t>::max();
  failedWith(bu::transcodeKtx2(huge, raised), bu::BasisuTranscodeError::malformed_basisu,
             "a 16384x16384 extent, every limit raised: the file does not say it");
  huge.extent.width = std::numeric_limits<std::uint32_t>::max();
  huge.extent.height = std::numeric_limits<std::uint32_t>::max();
  exceeded(huge, raised, "a 2^32 extent, every limit raised: beyond what the backend supports");
  // Many layers: the image count is refused, not the allocation attempted.
  asset::CompressedImageSource layered = zstd_source;
  layered.layers = 65'535;
  exceeded(layered, requestFor(asset::CompressedFormat::bc7_rgba), "65535 layers");
  layered.layers = std::numeric_limits<std::uint32_t>::max();
  exceeded(layered, requestFor(asset::CompressedFormat::bc7_rgba), "2^32-1 layers");
  asset::TranscodeRequest everything = requestFor(asset::CompressedFormat::bc7_rgba);
  everything.limits.max_images = std::numeric_limits<std::uint32_t>::max();
  everything.limits.max_output_bytes = std::numeric_limits<std::uint64_t>::max();
  everything.limits.max_working_bytes = std::numeric_limits<std::uint64_t>::max();
  const Result many = bu::transcodeKtx2(layered, everything);
  check(!many.has_value(), "2^32-1 layers with every limit raised is still refused (inconsistent)");
}

// ---------------------------------------------------------------------------------------
// Hostile files
// ---------------------------------------------------------------------------------------

// Parses (as an application would) and transcodes; either step may refuse. A result must be valid.
struct Counts {
  std::size_t parsed = 0;
  std::size_t transcoded = 0;
};

void parseAndTranscode(const std::vector<std::byte> &file, asset::CompressedFormat target,
                       Counts &counts) {
  asset::DecodeInput input;
  input.bytes = file;
  const auto source = asset::parseKtx2(input);
  if (!source)
    return;
  ++counts.parsed;
  asset::TranscodeRequest request = requestFor(target);
  request.discard_alpha = true;
  request.interpretation = asset::ColorInterpretation::linear;
  const Result result = bu::transcodeKtx2(*source, request);
  if (result) {
    ++counts.transcoded;
    if (!asset::validate(*result))
      check(false, "an accepted hostile file gives a valid image");
  }
}

void truncations() {
  for (const Fixture &fixture : fixtures) {
    Counts counts;
    const auto full = view(fixture.bytes);
    for (std::size_t length = 0; length < full.size(); ++length) {
      const std::vector<std::byte> cut(full.begin(),
                                       full.begin() + static_cast<std::ptrdiff_t>(length));
      parseAndTranscode(cut, asset::CompressedFormat::bc7_rgba, counts);
      // The same prefix under an intact, parsed description of the whole file: the Adapter must
      // not trust the description over the bytes.
      asset::CompressedImageSource source = parsed(fixture);
      source.data.assign(cut.begin(), cut.end());
      const Result result = bu::transcodeKtx2(source, requestFor(asset::CompressedFormat::rgba8));
      check(!result.has_value(), std::string(fixture.name) + ": a truncated file at " +
                                     std::to_string(length) + " bytes is refused");
    }
    check(counts.transcoded == 0, std::string(fixture.name) + ": no truncation transcodes");
  }
}

void mutations() {
  Counts counts;
  std::size_t total = 0;
  const std::array<std::uint8_t, 3> flips = {0xFF, 0x01, 0x80};
  std::size_t round = 0;
  for (const Fixture &fixture : fixtures) {
    const auto full = view(fixture.bytes);
    for (std::size_t at = 0; at < full.size(); ++at) {
      for (const std::uint8_t flip : flips) {
        std::vector<std::byte> file(full.begin(), full.end());
        file[at] ^= static_cast<std::byte>(flip);
        // Every target in turn, so all transcode paths see damaged data.
        parseAndTranscode(file, all_targets[round % all_targets.size()], counts);
        ++round;
        ++total;
      }
    }
  }
  check(total > 10000, "the mutation test ran over the fixtures");
  check(counts.parsed > 0 && counts.transcoded > 0,
        "some mutations (unused or harmless bytes, damaged pixel data) are still accepted");
  if (std::getenv("TERREATE_BASISU_TEST_VERBOSE") != nullptr)
    std::printf("%s: mutations total %zu parsed %zu transcoded %zu\n", test_name, total,
                counts.parsed, counts.transcoded);
}

// Edits of a parsed description (the parse checks are not between the edit and the Adapter):
// every numeric field of the source is pushed to boundary values.
void fieldMutations() {
  const std::array<std::uint32_t, 6> values = {
      0, 1, 2, 4097, 65'536, std::numeric_limits<std::uint32_t>::max()};
  for (const Fixture &fixture : fixtures) {
    const asset::CompressedImageSource base = parsed(fixture);
    const auto run = [&](const asset::CompressedImageSource &source, const char *field) {
      for (const auto target :
           {asset::CompressedFormat::bc7_rgba, asset::CompressedFormat::rgba8}) {
        const Result result = bu::transcodeKtx2(source, requestFor(target));
        if (result && !asset::validate(*result))
          check(false, std::string("a valid result for an edited ") + field);
      }
    };
    for (const std::uint32_t value : values) {
      auto source = base;
      source.extent.width = value;
      run(source, "width");
      source = base;
      source.extent.height = value;
      run(source, "height");
      source = base;
      source.layers = value;
      run(source, "layers");
      source = base;
      source.faces = value;
      run(source, "faces");
      source = base;
      source.type_size = value;
      run(source, "type_size");
      for (std::size_t level = 0; level < base.levels.size(); ++level) {
        source = base;
        source.levels[level].offset = value;
        run(source, "level offset");
        source = base;
        source.levels[level].byte_length = value;
        run(source, "level length");
        source = base;
        source.levels[level].uncompressed_byte_length = value;
        run(source, "level uncompressed length");
      }
    }
  }
}

// ---------------------------------------------------------------------------------------
// Thread safety, errors
// ---------------------------------------------------------------------------------------

// Run first: the one-time backend initialization is raced by the first calls.
void concurrentFirstUse() {
  std::atomic<int> ok{0};
  std::vector<std::thread> threads;
  threads.reserve(8);
  for (int i = 0; i < 8; ++i) {
    threads.emplace_back([&ok, i] {
      const Fixture &fixture = fixtures[static_cast<std::size_t>(i) % fixtures.size()];
      asset::DecodeInput input;
      input.bytes = view(fixture.bytes);
      const auto source = asset::parseKtx2(input);
      if (!source)
        return;
      const Result result = bu::transcodeKtx2(*source, requestFor(asset::CompressedFormat::rgba8));
      if (result && asset::validate(*result))
        ok.fetch_add(1);
    });
  }
  for (std::thread &thread : threads)
    thread.join();
  check(ok.load() == 8, "eight concurrent first transcodes all succeed");
}

void errorCategory() {
  const std::error_code code = make_error_code(bu::BasisuTranscodeError::unsupported_target);
  check(std::string(code.category().name()) == "terreate.adapter.asset_basisu", "category name");
  for (const auto error :
       {bu::BasisuTranscodeError::malformed_basisu, bu::BasisuTranscodeError::unsupported_basisu,
        bu::BasisuTranscodeError::unsupported_target, bu::BasisuTranscodeError::limit_exceeded,
        bu::BasisuTranscodeError::out_of_memory}) {
    const std::string message = make_error_code(error).message();
    check(!message.empty() && message != "unknown Basis Universal transcode error",
          "every code has a message");
  }
}

} // namespace

int main() noexcept {
  try {
    concurrentFirstUse();
    everyTarget();
    rgba8PixelsMatchTheSource();
    rgba8LowerLevels();
    layersAndFaces();
    zstdOnlyChangesTheContainer();
    partialBlocks();
    blockFormats();
    refusals();
    unsupportedSources();
    inconsistentSources();
    limits();
    truncations();
    mutations();
    fieldMutations();
    errorCategory();
  } catch (const std::exception &e) {
    std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped a test: %s\n", test_name,
                 e.what());
    return EXIT_FAILURE;
  } catch (...) {
    std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped a test\n", test_name);
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: basisu=PASS\n", test_name);
  return EXIT_SUCCESS;
}
