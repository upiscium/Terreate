// #325 step 2: the CompressedFormat helpers and the CompressedImageData contract of Asset. This
// test links Terreate::Asset alone; it needs no Vulkan, no Graphics, no display, no transcoder and
// no OS- or linker-specific mechanism. Every expected size is computed by hand from the block
// layouts of the formats.
#include <terreate/asset/compressed_image.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.compressed_image";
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

bool hasError(const terreate::Result<void> &result, CompressedImageError error) {
  return !result && result.error().code() == make_error_code(error);
}

// A valid image of `format` and `extent` with `levels` levels, `layers` layers and `faces` faces,
// every level exactly the size the format implies.
struct Shape {
  std::uint32_t levels;
  std::uint32_t layers;
  std::uint32_t faces;
};

CompressedImageData makeImage(CompressedFormat format, const ImageExtent &extent, Shape shape) {
  const auto [levels, layers, faces] = shape;
  CompressedImageData image;
  image.format = format;
  image.interpretation = ColorInterpretation::linear;
  image.extent = extent;
  image.layers = layers;
  image.faces = faces;
  std::size_t offset = 0;
  for (std::uint32_t level = 0; level < levels; ++level) {
    const ImageExtent size = mipExtent(extent, level);
    const auto one = imageByteSize(format, size.width, size.height);
    const std::size_t bytes = static_cast<std::size_t>(one.value_or(0)) * layers * faces;
    image.levels.push_back({offset, bytes});
    offset += bytes;
  }
  image.data.assign(offset, std::byte{0});
  return image;
}

void formats() {
  struct Row {
    CompressedFormat format;
    std::uint32_t block_width;
    std::uint32_t bytes;
    std::uint32_t components;
  };
  const Row rows[] = {
      {CompressedFormat::rgba8, 1, 4, 4},          {CompressedFormat::bc1_rgb, 4, 8, 3},
      {CompressedFormat::bc3_rgba, 4, 16, 4},      {CompressedFormat::bc4_r, 4, 8, 1},
      {CompressedFormat::bc5_rg, 4, 16, 2},        {CompressedFormat::bc7_rgba, 4, 16, 4},
      {CompressedFormat::etc2_rgb, 4, 8, 3},       {CompressedFormat::etc2_rgba, 4, 16, 4},
      {CompressedFormat::astc_4x4_rgba, 4, 16, 4},
  };
  for (const Row &row : rows) {
    check(blockWidth(row.format) == row.block_width && blockHeight(row.format) == row.block_width,
          "block size of a format");
    check(bytesPerBlock(row.format) == row.bytes, "bytes per block of a format");
    check(componentCount(row.format) == row.components, "component count of a format");
    check(hasAlpha(row.format) == (row.components == 4), "alpha follows the component count");
    check(isBlockCompressed(row.format) == (row.format != CompressedFormat::rgba8),
          "only rgba8 is not block compressed");
  }
  static_assert(bytesPerBlock(CompressedFormat::bc7_rgba) == 16, "constexpr helper");
  static_assert(blockWidth(CompressedFormat::rgba8) == 1, "constexpr helper");

  // sRGB needs three or four components; a normal map needs two or more; linear is always fine.
  check(!interpretationAllowed(CompressedFormat::bc4_r, ColorInterpretation::srgb),
        "bc4 has no sRGB");
  check(!interpretationAllowed(CompressedFormat::bc5_rg, ColorInterpretation::srgb),
        "bc5 has no sRGB");
  check(interpretationAllowed(CompressedFormat::bc5_rg, ColorInterpretation::normal_map),
        "bc5 holds a normal map");
  check(!interpretationAllowed(CompressedFormat::bc4_r, ColorInterpretation::normal_map),
        "bc4 cannot hold a normal map");
  check(interpretationAllowed(CompressedFormat::bc4_r, ColorInterpretation::linear),
        "bc4 is linear data");
  check(interpretationAllowed(CompressedFormat::bc1_rgb, ColorInterpretation::srgb),
        "bc1 has an sRGB variant");

  // One image: whole blocks, padded.
  check(imageByteSize(CompressedFormat::bc7_rgba, 16, 16) == 256U, "16x16 bc7 is 16 blocks");
  check(imageByteSize(CompressedFormat::bc1_rgb, 10, 6) == 48U, "10x6 bc1 is 3x2 blocks of 8");
  check(imageByteSize(CompressedFormat::bc7_rgba, 1, 1) == 16U, "1x1 bc7 is one block");
  check(imageByteSize(CompressedFormat::rgba8, 10, 6) == 240U, "10x6 rgba8 is 60 texels");
  check(imageByteSize(CompressedFormat::bc7_rgba, 0, 8) == 0U, "a zero dimension has no bytes");
  // The largest extent of rgba8 overflows 64 bits (2^32 * 2^32 * 4), bc7 does as well (2^60 * 16).
  constexpr std::uint32_t max32 = std::numeric_limits<std::uint32_t>::max();
  check(!imageByteSize(CompressedFormat::rgba8, max32, max32), "rgba8 at 2^32 x 2^32 overflows");
  check(!imageByteSize(CompressedFormat::bc7_rgba, max32, max32), "bc7 at 2^32 x 2^32 overflows");
  check(imageByteSize(CompressedFormat::bc1_rgb, max32, 1).has_value(),
        "a wide image does not overflow");
}

void validImages() {
  const auto valid = [](const CompressedImageData &image, const std::string &what) {
    const auto result = validate(image);
    check(result.has_value(), what + ": " + (result ? "" : result.error().detail()));
  };
  valid(makeImage(CompressedFormat::bc7_rgba, {16, 16, 1}, {5, 1, 1}), "16x16 bc7 with 5 levels");
  valid(makeImage(CompressedFormat::bc1_rgb, {10, 6, 1}, {4, 1, 1}), "10x6 bc1, partial blocks");
  valid(makeImage(CompressedFormat::rgba8, {10, 6, 1}, {4, 1, 1}), "10x6 rgba8");
  valid(makeImage(CompressedFormat::astc_4x4_rgba, {8, 8, 1}, {4, 1, 6}), "an 8x8 cube map");
  valid(makeImage(CompressedFormat::etc2_rgba, {8, 8, 1}, {1, 2, 1}), "an array of 2 layers");
  valid(makeImage(CompressedFormat::bc5_rg, {8, 8, 1}, {1, 3, 6}), "3 cube layers");

  // imageBytes finds each image at the KTX2 order: layer by layer, face by face.
  CompressedImageData cube = makeImage(CompressedFormat::bc7_rgba, {8, 8, 1}, {2, 2, 6});
  for (std::size_t i = 0; i < cube.data.size(); ++i)
    cube.data[i] = static_cast<std::byte>(i % 251U);
  const auto first = cube.imageBytes(0, 0, 0);
  const auto next_face = cube.imageBytes(0, 0, 1);
  const auto next_layer = cube.imageBytes(0, 1, 0);
  const auto last = cube.imageBytes(1, 1, 5);
  if (check(first && next_face && next_layer && last, "images of a cube array are found")) {
    check(first->size() == 64U, "an 8x8 bc7 image is 64 bytes");
    check(next_face->data() == first->data() + 64, "faces follow each other");
    check(next_layer->data() == first->data() + std::ptrdiff_t{6} * 64,
          "layers follow after all faces");
    check(last->size() == 16U, "a 4x4 bc7 image is 16 bytes");
    check(last->data() + last->size() == cube.data.data() + cube.data.size(),
          "the last image ends at the end of the data");
  }
  check(!cube.imageBytes(2, 0, 0) && !cube.imageBytes(0, 2, 0) && !cube.imageBytes(0, 0, 6),
        "indices outside the image are refused");
}

void invalidImages() {
  const auto base = [] { return makeImage(CompressedFormat::bc7_rgba, {16, 16, 1}, {5, 1, 1}); };
  {
    CompressedImageData image = base();
    image.extent.width = 0;
    check(hasError(validate(image), CompressedImageError::zero_extent), "zero width");
  }
  {
    CompressedImageData image = base();
    image.extent.depth = 4;
    check(hasError(validate(image), CompressedImageError::invalid_depth), "a 3D image");
  }
  {
    CompressedImageData image = base();
    image.layers = 0;
    check(hasError(validate(image), CompressedImageError::invalid_layer_count), "0 layers");
  }
  {
    CompressedImageData image = base();
    image.faces = 3;
    check(hasError(validate(image), CompressedImageError::invalid_face_count), "3 faces");
  }
  {
    CompressedImageData image = makeImage(CompressedFormat::bc7_rgba, {16, 8, 1}, {1, 1, 6});
    check(hasError(validate(image), CompressedImageError::cube_not_square), "a non-square cube");
  }
  {
    CompressedImageData image = base();
    image.levels.clear();
    check(hasError(validate(image), CompressedImageError::invalid_level_count), "no levels");
  }
  {
    CompressedImageData image = makeImage(CompressedFormat::bc7_rgba, {16, 16, 1}, {6, 1, 1});
    check(hasError(validate(image), CompressedImageError::invalid_level_count),
          "more levels than the chain of 16x16 (5)");
  }
  {
    CompressedImageData image = makeImage(CompressedFormat::bc5_rg, {8, 8, 1}, {1, 1, 1});
    image.interpretation = ColorInterpretation::srgb;
    check(hasError(validate(image), CompressedImageError::interpretation_not_allowed),
          "sRGB on bc5");
  }
  {
    CompressedImageData image = makeImage(CompressedFormat::bc1_rgb, {8, 8, 1}, {1, 1, 1});
    image.alpha = AlphaMode::straight;
    check(hasError(validate(image), CompressedImageError::alpha_mode_not_allowed),
          "alpha mode on bc1 rgb");
  }
  {
    CompressedImageData image = base();
    image.levels[1].byte_length += 16;
    image.data.resize(image.data.size() + 16);
    check(hasError(validate(image), CompressedImageError::level_size_mismatch),
          "a level one block too long");
  }
  {
    CompressedImageData image = base();
    image.levels[2].byte_length -= 1;
    check(hasError(validate(image), CompressedImageError::level_size_mismatch),
          "a level one byte short");
  }
  {
    CompressedImageData image = makeImage(CompressedFormat::bc7_rgba, {8, 8, 1}, {1, 2, 1});
    image.levels[0].byte_length = 64; // one layer's worth for two layers
    check(hasError(validate(image), CompressedImageError::level_size_mismatch),
          "a level that ignores the layer count");
  }
  {
    CompressedImageData image = base();
    image.data.resize(image.data.size() - 1);
    check(hasError(validate(image), CompressedImageError::level_out_of_bounds),
          "data one byte short");
  }
  {
    CompressedImageData image = base();
    image.levels[0].offset = std::numeric_limits<std::size_t>::max() - 8;
    check(hasError(validate(image), CompressedImageError::level_out_of_bounds),
          "an offset that would wrap");
  }
  {
    // A huge declared extent: the size computation overflows, it is not computed with wrapping.
    CompressedImageData image;
    image.format = CompressedFormat::rgba8;
    image.interpretation = ColorInterpretation::linear;
    image.extent = {std::numeric_limits<std::uint32_t>::max(),
                    std::numeric_limits<std::uint32_t>::max(), 1};
    image.levels.push_back({0, 0});
    check(hasError(validate(image), CompressedImageError::size_overflow),
          "an extent whose byte size overflows");
  }
  {
    CompressedImageData image = base();
    check(image.imageBytes(0, 0, 0).has_value(), "an image of a valid level is found");
    image.levels[0].byte_length = 1;
    check(!image.imageBytes(0, 0, 0), "imageBytes refuses an inconsistent level");
  }
}

void errorCategory() {
  const std::error_code code = make_error_code(CompressedImageError::level_size_mismatch);
  check(std::string(code.category().name()) == "terreate.asset.compressed_image",
        "the category name");
  check(!code.message().empty() && code.message() != "unknown compressed image error",
        "every code has a message");
  const TranscodeLimits limits;
  check(limits.max_output_bytes == 256ULL * 1024 * 1024 && limits.max_images == 4096,
        "documented defaults of the limits");
  const TranscodeRequest request;
  check(!request.interpretation.has_value() && !request.discard_alpha,
        "a request carries the source's interpretation and keeps alpha by default");
}

} // namespace

int main() noexcept {
  try {
    formats();
    validImages();
    invalidImages();
    errorCategory();
  } catch (...) {
    std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped a test\n", test_name);
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: compressed-image=PASS\n", test_name);
  return EXIT_SUCCESS;
}
