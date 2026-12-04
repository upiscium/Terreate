#ifndef TERREATE_ASSET_IMAGE_PROCESS_HPP
#define TERREATE_ASSET_IMAGE_PROCESS_HPP

#include <cstdint>
#include <system_error>

namespace terreate::asset {

/// The failures that CPU image processing reports itself, shared by every
/// processing function of Asset (`resizeImage`, `convertImage` and the cubemap functions of
/// `image_cube.hpp`). Failures of the input image are
/// `ImageDataError` (unchanged, from `validate`); a requested size beyond the
/// `DecodeLimits` is `DecodeError::dimension_exceeded` or `pixel_count_exceeded`
/// (unchanged, from `checkImageSize`); a size that does not fit `std::size_t` is
/// `ImageDataError::size_overflow` (from `packedLayout`). All of these are
/// reported before anything is allocated. Values start at 1; new values are
/// appended.
enum class ImageProcessError : std::uint8_t {
  /// A requested extent is 0 in a dimension.
  invalid_extent = 1,
  /// A filter value is not an enumerator of `ResizeFilter`.
  invalid_filter,
  /// The caller did not select a filter: Asset has no default filter.
  filter_not_selected,
  /// The pixel format is not handled by the function (none today: every
  /// `PixelFormat` is handled; this is for formats added later).
  unsupported_format,
  /// The input is a 3D image (depth above 1) and the function does not process
  /// volumes.
  unsupported_volume,
  /// The temporary memory of the operation would exceed its named limit
  /// (`ResizeOptions::max_intermediate_bytes`).
  intermediate_too_large,
  /// A dimension above 2^30, or a size computation of the operation that does not
  /// fit `std::uint64_t`.
  size_overflow,
  /// `ConvertOptions::format` is empty: Asset never chooses the target format.
  format_not_selected,
  /// A target format, interpretation or alpha mode is not an enumerator of its type.
  invalid_target,
  /// The target has more components than the source and `ConvertOptions::added_color` is
  /// empty: Asset has no default for the added components.
  fill_not_selected,
  /// `ConvertOptions::added_color` is not an enumerator of `AddedColor`.
  invalid_fill,
  /// The conversion is not defined (between `normal_map` and another interpretation).
  unsupported_conversion,
  /// The result would be larger than `ConvertOptions::max_output_bytes`.
  output_too_large,
  /// The layer count (or the number of face images) of a cube is not a positive multiple of 6.
  invalid_cube_layers,
  /// A cube face is not square.
  cube_not_square,
  /// The extent of an image does not match the requested `CubeLayout`, or the layout value is
  /// not an enumerator.
  invalid_layout,
  /// The face images of a list differ in format, interpretation, alpha mode or extent, or have
  /// more than one layer or a depth above 1.
  face_mismatch,
};

/// The category of ImageProcessError codes (name "terreate.asset.image_process").
[[nodiscard]] auto image_process_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of an ImageProcessError.
[[nodiscard]] auto make_error_code(ImageProcessError error) noexcept -> std::error_code;

} // namespace terreate::asset

namespace std {
/// Lets ImageProcessError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::ImageProcessError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_IMAGE_PROCESS_HPP
