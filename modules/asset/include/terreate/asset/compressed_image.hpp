#ifndef TERREATE_ASSET_COMPRESSED_IMAGE_HPP
#define TERREATE_ASSET_COMPRESSED_IMAGE_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <system_error>
#include <vector>

#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The GPU formats a compressed image can be in. Each value names one block layout; none is a
/// Vulkan type (converting is the job of the Asset-Graphics Integration, #325 step 3), and
/// whether the device can sample a format is the application's question to Graphics
/// (`graphics::queryFormatProperties` / `graphics::firstSupportedFormat`), asked before it picks
/// the target of a transcode. The library never picks another format when a target does not fit
/// a source or a device: that is an error, and the application chooses again.
enum class CompressedFormat : std::uint8_t {
  /// Not compressed: four 8-bit unsigned normalized components r, g, b, a per texel, rows
  /// top-first, tightly packed. A block is one texel. It is a target the **application** chooses
  /// (for a device that supports no compressed format, or to inspect pixels); the library never
  /// falls back to it.
  rgba8,
  /// BC1 (DXT1), RGB without alpha: 8 bytes per 4x4 block.
  bc1_rgb,
  /// BC3 (DXT5), RGBA: 16 bytes per 4x4 block.
  bc3_rgba,
  /// BC4, one channel (red): 8 bytes per 4x4 block.
  bc4_r,
  /// BC5, two channels (red and green): 16 bytes per 4x4 block.
  bc5_rg,
  /// BC7, RGBA: 16 bytes per 4x4 block.
  bc7_rgba,
  /// ETC2 RGB8 without alpha: 8 bytes per 4x4 block.
  etc2_rgb,
  /// ETC2 RGBA8 (with EAC alpha): 16 bytes per 4x4 block.
  etc2_rgba,
  /// ASTC LDR 4x4, RGBA: 16 bytes per 4x4 block.
  astc_4x4_rgba,
};

/// The width in texels of one block of `format` (1 for rgba8, 4 for the block formats).
[[nodiscard]] constexpr auto blockWidth(CompressedFormat format) noexcept -> std::uint32_t {
  return format == CompressedFormat::rgba8 ? 1U : 4U;
}

/// The height in texels of one block of `format` (1 for rgba8, 4 for the block formats).
[[nodiscard]] constexpr auto blockHeight(CompressedFormat format) noexcept -> std::uint32_t {
  return format == CompressedFormat::rgba8 ? 1U : 4U;
}

/// The size in bytes of one block of `format` (4 for the one-texel block of rgba8).
[[nodiscard]] constexpr auto bytesPerBlock(CompressedFormat format) noexcept -> std::uint32_t {
  switch (format) {
  case CompressedFormat::rgba8:
    return 4;
  case CompressedFormat::bc1_rgb:
  case CompressedFormat::bc4_r:
  case CompressedFormat::etc2_rgb:
    return 8;
  case CompressedFormat::bc3_rgba:
  case CompressedFormat::bc5_rg:
  case CompressedFormat::bc7_rgba:
  case CompressedFormat::etc2_rgba:
  case CompressedFormat::astc_4x4_rgba:
    return 16;
  }
  return 0;
}

/// Whether the format is block-compressed (every format but rgba8).
[[nodiscard]] constexpr auto isBlockCompressed(CompressedFormat format) noexcept -> bool {
  return format != CompressedFormat::rgba8;
}

/// The number of color components the format stores: 1 (bc4_r), 2 (bc5_rg), 3 (bc1_rgb,
/// etc2_rgb) or 4.
[[nodiscard]] constexpr auto componentCount(CompressedFormat format) noexcept -> std::uint32_t {
  switch (format) {
  case CompressedFormat::bc4_r:
    return 1;
  case CompressedFormat::bc5_rg:
    return 2;
  case CompressedFormat::bc1_rgb:
  case CompressedFormat::etc2_rgb:
    return 3;
  case CompressedFormat::rgba8:
  case CompressedFormat::bc3_rgba:
  case CompressedFormat::bc7_rgba:
  case CompressedFormat::etc2_rgba:
  case CompressedFormat::astc_4x4_rgba:
    return 4;
  }
  return 0;
}

/// Whether the format has an alpha channel (rgba8, bc3_rgba, bc7_rgba, etc2_rgba,
/// astc_4x4_rgba).
[[nodiscard]] constexpr auto hasAlpha(CompressedFormat format) noexcept -> bool {
  return componentCount(format) == 4;
}

/// Whether a color interpretation can describe data in `format`: `linear` always; `srgb` for
/// the formats with three or four color components (the two- and one-channel formats have no
/// sRGB variant on any GPU API); `normal_map` for formats with at least two components.
[[nodiscard]] constexpr auto interpretationAllowed(CompressedFormat format,
                                                   ColorInterpretation interpretation) noexcept
    -> bool {
  switch (interpretation) {
  case ColorInterpretation::linear:
    return true;
  case ColorInterpretation::srgb:
    return componentCount(format) >= 3;
  case ColorInterpretation::normal_map:
    return componentCount(format) >= 2;
  }
  return false;
}

/// The number of blocks along one dimension of `size` texels: `ceil(size / block)`. 0 when
/// `size` or `block` is 0.
[[nodiscard]] constexpr auto blockCount(std::uint32_t size, std::uint32_t block) noexcept
    -> std::uint32_t {
  if (size == 0 || block == 0)
    return 0;
  return static_cast<std::uint32_t>((static_cast<std::uint64_t>(size) + block - 1U) / block);
}

/// The size in bytes of one 2D image (one layer of one face of one mip level) of `format` and
/// `width` x `height` texels: `ceil(width / bw) * ceil(height / bh) * bytes per block`. An image
/// that is not a multiple of the block size is padded to whole blocks. `nullopt` when the size does
/// not fit 64 bits; 0 when a dimension is 0.
[[nodiscard]] auto imageByteSize(CompressedFormat format, std::uint32_t width,
                                 std::uint32_t height) noexcept -> std::optional<std::uint64_t>;

/// Where one mip level lives in `CompressedImageData::data`.
struct CompressedImageLevel {
  /// Byte offset of the level's first image inside `CompressedImageData::data`.
  std::size_t offset = 0;
  /// The size in bytes of the whole level: `layers * faces` images, each
  /// `imageByteSize(format, level width, level height)` bytes.
  std::size_t byte_length = 0;

  /// Levels are equal when offset and length are equal.
  [[nodiscard]] friend bool operator==(const CompressedImageLevel &,
                                       const CompressedImageLevel &) = default;
};

/// A CPU-side image in a GPU block format: the result of a transcode, and a separate type from
/// `ImageData` on purpose (ImageData is pixels, with pixel pitches, mip generation and read-back
/// that make no sense for blocks). It holds no GPU handle and is an owning, copyable value.
///
/// Layout: one byte vector, one entry of `levels` per mip level (level 0, the largest, first).
/// A level holds its images in the order of KTX2: layer by layer, and inside a layer face by
/// face; each image is one 2D grid of whole blocks, rows of blocks top-first, tightly packed.
/// `imageBytes` finds one image. Nothing is guaranteed until `validate` succeeds; nothing is
/// repaired.
struct CompressedImageData {
  /// The GPU block format of the data.
  CompressedFormat format = CompressedFormat::bc7_rgba;
  /// How the values are interpreted (carried from the source unless the transcode request
  /// overrides it).
  ColorInterpretation interpretation = ColorInterpretation::srgb;
  /// How alpha relates to color; `none` for a format without alpha or a source without alpha.
  AlphaMode alpha = AlphaMode::none;
  /// The size of mip level 0 in texels (depth is 1: 3D textures are not supported).
  ImageExtent extent{};
  /// The number of array layers (at least 1).
  std::uint32_t layers = 1;
  /// The number of faces per layer: 1, or 6 for a cube map (the extent is then square).
  std::uint32_t faces = 1;
  /// One entry per mip level, level 0 first.
  std::vector<CompressedImageLevel> levels;
  /// The bytes of all levels.
  std::vector<std::byte> data;

  /// The block width in texels (`blockWidth(format)`).
  [[nodiscard]] auto blockWidth() const noexcept -> std::uint32_t {
    return terreate::asset::blockWidth(format);
  }
  /// The block height in texels (`blockHeight(format)`).
  [[nodiscard]] auto blockHeight() const noexcept -> std::uint32_t {
    return terreate::asset::blockHeight(format);
  }
  /// The extent of mip level `level` (each dimension halved per level, never below 1).
  [[nodiscard]] auto levelExtent(std::uint32_t level) const noexcept -> ImageExtent {
    return mipExtent(extent, level);
  }

  /// The bytes of one image: layer `layer`, face `face` of mip level `level`. Fails with
  /// CompressedImageError::invalid_image_index for an index outside the image,
  /// level_size_mismatch / level_out_of_bounds / size_overflow when the level does not fit the
  /// format, the extent or `data`. The span is valid until the image is changed or destroyed.
  [[nodiscard]] auto imageBytes(std::uint32_t level, std::uint32_t layer, std::uint32_t face) const
      -> terreate::Result<std::span<const std::byte>>;
};

/// The failures of CompressedImageData validation. Values start at 1; new values are appended.
/// The `Error::detail` names the offending field or level.
enum class CompressedImageError : std::uint8_t {
  /// A dimension of the extent is 0.
  zero_extent = 1,
  /// The depth is not 1 (3D textures are not supported).
  invalid_depth,
  /// `layers` is 0.
  invalid_layer_count,
  /// `faces` is neither 1 nor 6.
  invalid_face_count,
  /// A cube map (6 faces) whose width and height differ.
  cube_not_square,
  /// The level count is 0 or exceeds the full mip chain of the extent.
  invalid_level_count,
  /// The format does not allow the color interpretation (see `interpretationAllowed`).
  interpretation_not_allowed,
  /// Alpha mode straight or premultiplied on a format without alpha.
  alpha_mode_not_allowed,
  /// A level's byte length is not what the format, the level extent, the layers and the faces
  /// imply.
  level_size_mismatch,
  /// A level reaches past the end of `data`.
  level_out_of_bounds,
  /// A size computation does not fit 64 bits or std::size_t.
  size_overflow,
  /// `imageBytes` was asked for a level, layer or face that the image does not have.
  invalid_image_index,
};

/// The category of CompressedImageError codes (name "terreate.asset.compressed_image").
[[nodiscard]] auto compressed_image_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a CompressedImageError.
[[nodiscard]] auto make_error_code(CompressedImageError error) noexcept -> std::error_code;

/// Checks the invariants of a compressed image and reports the first violation: non-zero extent
/// with depth 1, at least one layer, 1 or 6 faces (a cube map is square), a level count within
/// the mip chain, the interpretation and the alpha mode allowed for the format, and every level's
/// byte length equal to `layers * faces * imageByteSize(...)` of its extent and inside `data`
/// (computed without overflow). Overlap between levels is not checked.
[[nodiscard]] auto validate(const CompressedImageData &image) -> terreate::Result<void>;

/// The limits of one transcode. They are checked before anything is allocated, from the counts
/// and sizes the source declares, so a few hostile bytes cannot ask for gigabytes. Raising a limit
/// is the application's explicit act. A limit of 0 allows none of the thing.
struct TranscodeLimits {
  /// The largest source file (`CompressedImageSource::data`): 256 MiB.
  std::uint64_t max_input_bytes = 256ULL * 1024 * 1024;
  /// The largest result (`CompressedImageData::data`, all levels, layers and faces): 256 MiB.
  std::uint64_t max_output_bytes = 256ULL * 1024 * 1024;
  /// The largest memory the transcoder may need for the decompressed data of one supercompressed
  /// level (Zstandard): 256 MiB. It is computed from the extent, not read from the file.
  std::uint64_t max_working_bytes = 256ULL * 1024 * 1024;
  /// The largest width or height: 16384.
  std::uint32_t max_dimension = 16'384;
  /// The largest pixel count (width * height) of the base level: 67108864 (8192 x 8192).
  std::uint64_t max_pixels = 67'108'864ULL;
  /// The largest number of images (levels * layers * faces): 4096.
  std::uint32_t max_images = 4096;
};

/// What the application asks of a transcode.
struct TranscodeRequest {
  /// The GPU format to produce. Chosen by the application, normally from
  /// `graphics::firstSupportedFormat`; the transcode never substitutes another format.
  CompressedFormat target = CompressedFormat::bc7_rgba;
  /// The color interpretation of the result; empty means the source's (a sRGB transfer function
  /// gives `srgb`, otherwise `linear`). A value the target format does not allow (`srgb` for
  /// bc4_r and bc5_rg) is refused, not changed.
  std::optional<ColorInterpretation> interpretation{};
  /// Set to accept dropping the alpha of a source that has alpha when the target has no alpha
  /// channel (bc1_rgb, etc2_rgb). Without it that combination is refused.
  bool discard_alpha = false;
  /// The limits in force.
  TranscodeLimits limits{};
};

} // namespace terreate::asset

namespace std {
/// Lets CompressedImageError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::CompressedImageError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_COMPRESSED_IMAGE_HPP
