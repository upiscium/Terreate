#include <terreate/asset/compressed_image.hpp>

#include <limits>
#include <new>
#include <string>

namespace terreate::asset {
namespace {

constexpr std::uint64_t kU64Max = std::numeric_limits<std::uint64_t>::max();

class CompressedImageErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.compressed_image"; }
  std::string message(int value) const override {
    switch (static_cast<CompressedImageError>(value)) {
    case CompressedImageError::zero_extent:
      return "a dimension of the extent is 0";
    case CompressedImageError::invalid_depth:
      return "the depth is not 1; 3D textures are not supported";
    case CompressedImageError::invalid_layer_count:
      return "the array layer count is 0";
    case CompressedImageError::invalid_face_count:
      return "the face count is neither 1 nor 6";
    case CompressedImageError::cube_not_square:
      return "a cube map is not square";
    case CompressedImageError::invalid_level_count:
      return "the mip level count is not valid for the extent";
    case CompressedImageError::interpretation_not_allowed:
      return "the color interpretation is not allowed for the format";
    case CompressedImageError::alpha_mode_not_allowed:
      return "the alpha mode needs a format with an alpha channel";
    case CompressedImageError::level_size_mismatch:
      return "a level's byte length does not match its format, extent, layers and faces";
    case CompressedImageError::level_out_of_bounds:
      return "a level reaches past the end of the data";
    case CompressedImageError::size_overflow:
      return "a size computation does not fit 64 bits";
    case CompressedImageError::invalid_image_index:
      return "the level, layer or face is outside the image";
    }
    return "unknown compressed image error";
  }
};

auto makeError(CompressedImageError error, const char *operation, const std::string &detail)
    -> terreate::Error {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

auto fail(CompressedImageError error, const char *operation, const std::string &detail)
    -> std::unexpected<terreate::Error> {
  return std::unexpected(makeError(error, operation, detail));
}

// The size in bytes of one level: layers * faces * image size, or nullopt on overflow.
auto levelByteSize(const CompressedImageData &image, std::uint32_t level)
    -> std::optional<std::uint64_t> {
  const ImageExtent extent = image.levelExtent(level);
  const auto one = imageByteSize(image.format, extent.width, extent.height);
  if (!one)
    return std::nullopt;
  const std::uint64_t count = static_cast<std::uint64_t>(image.layers) * image.faces;
  if (*one != 0 && count > kU64Max / *one)
    return std::nullopt;
  return *one * count;
}

} // namespace

auto compressed_image_error_category() noexcept -> const std::error_category & {
  static const CompressedImageErrorCategory category;
  return category;
}

auto make_error_code(CompressedImageError error) noexcept -> std::error_code {
  return {static_cast<int>(error), compressed_image_error_category()};
}

auto imageByteSize(CompressedFormat format, std::uint32_t width, std::uint32_t height) noexcept
    -> std::optional<std::uint64_t> {
  const std::uint64_t blocks_x = blockCount(width, blockWidth(format));
  const std::uint64_t blocks_y = blockCount(height, blockHeight(format));
  // Each factor is below 2^32, so the product of two fits 64 bits; the third needs a check.
  const std::uint64_t blocks = blocks_x * blocks_y;
  const std::uint64_t block_bytes = bytesPerBlock(format);
  if (blocks != 0 && block_bytes > kU64Max / blocks)
    return std::nullopt;
  return blocks * block_bytes;
}

auto CompressedImageData::imageBytes(std::uint32_t level, std::uint32_t layer,
                                     std::uint32_t face) const
    -> terreate::Result<std::span<const std::byte>> {
  constexpr const char *op = "CompressedImageData::imageBytes";
  if (level >= levels.size() || layer >= layers || face >= faces)
    return fail(CompressedImageError::invalid_image_index, op,
                "level " + std::to_string(level) + " layer " + std::to_string(layer) + " face " +
                    std::to_string(face));
  const auto expected = levelByteSize(*this, level);
  if (!expected)
    return fail(CompressedImageError::size_overflow, op, "level " + std::to_string(level));
  const CompressedImageLevel &entry = levels[level];
  if (*expected != entry.byte_length)
    return fail(CompressedImageError::level_size_mismatch, op, "level " + std::to_string(level));
  if (entry.offset > data.size() || entry.byte_length > data.size() - entry.offset)
    return fail(CompressedImageError::level_out_of_bounds, op, "level " + std::to_string(level));
  const auto one = imageByteSize(format, levelExtent(level).width, levelExtent(level).height);
  if (!one)
    return fail(CompressedImageError::size_overflow, op, "level " + std::to_string(level));
  // layer * faces + face < layers * faces, so the offset is inside the level, which fits size_t.
  const std::uint64_t index = static_cast<std::uint64_t>(layer) * faces + face;
  const std::uint64_t inside = index * *one;
  return std::span<const std::byte>(data).subspan(entry.offset + static_cast<std::size_t>(inside),
                                                  static_cast<std::size_t>(*one));
}

auto validate(const CompressedImageData &image) -> terreate::Result<void> {
  constexpr const char *op = "validate(CompressedImageData)";
  const ImageExtent &extent = image.extent;
  if (extent.width == 0 || extent.height == 0 || extent.depth == 0)
    return fail(CompressedImageError::zero_extent, op,
                std::to_string(extent.width) + "x" + std::to_string(extent.height) + "x" +
                    std::to_string(extent.depth));
  if (extent.depth != 1)
    return fail(CompressedImageError::invalid_depth, op, "depth " + std::to_string(extent.depth));
  if (image.layers == 0)
    return fail(CompressedImageError::invalid_layer_count, op, "0 array layers");
  if (image.faces != 1 && image.faces != 6)
    return fail(CompressedImageError::invalid_face_count, op,
                std::to_string(image.faces) + " faces");
  if (image.faces == 6 && extent.width != extent.height)
    return fail(CompressedImageError::cube_not_square, op,
                std::to_string(extent.width) + "x" + std::to_string(extent.height));
  const std::uint32_t max_levels = maxMipLevels(extent);
  if (image.levels.empty() || image.levels.size() > max_levels)
    return fail(CompressedImageError::invalid_level_count, op,
                std::to_string(image.levels.size()) + " levels, at most " +
                    std::to_string(max_levels));
  if (!interpretationAllowed(image.format, image.interpretation))
    return fail(
        CompressedImageError::interpretation_not_allowed, op,
        "the interpretation " + std::to_string(static_cast<unsigned>(image.interpretation)) +
            " does not fit the format " + std::to_string(static_cast<unsigned>(image.format)));
  if (image.alpha != AlphaMode::none && !hasAlpha(image.format))
    return fail(CompressedImageError::alpha_mode_not_allowed, op,
                "the format has no alpha channel");
  for (std::uint32_t level = 0; level < image.levels.size(); ++level) {
    const std::string where = "level " + std::to_string(level);
    const auto expected = levelByteSize(image, level);
    if (!expected)
      return fail(CompressedImageError::size_overflow, op, where);
    const CompressedImageLevel &entry = image.levels[level];
    if (*expected != entry.byte_length)
      return fail(CompressedImageError::level_size_mismatch, op,
                  where + ": " + std::to_string(entry.byte_length) + " bytes, the format implies " +
                      std::to_string(*expected));
    if (entry.offset > image.data.size() || entry.byte_length > image.data.size() - entry.offset)
      return fail(CompressedImageError::level_out_of_bounds, op,
                  where + ": ends past the " + std::to_string(image.data.size()) + " data bytes");
  }
  return {};
}

} // namespace terreate::asset
