#ifndef TERREATE_ASSET_IMAGE_CONVERT_HPP
#define TERREATE_ASSET_IMAGE_CONVERT_HPP

#include <cstdint>
#include <optional>

#include <terreate/asset/image_data.hpp>
#include <terreate/asset/image_process.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// How `convertImage` fills the components that the target has and the source has not. Asset
/// has no default: when components are added, `ConvertOptions::added_color` is required. An
/// added alpha component is always the maximum value of the target (opaque: 255, 65535 or 1.0)
/// and is not affected by this choice.
enum class AddedColor : std::uint8_t {
  /// Added green and blue components are 0.
  zero,
  /// Added green and blue components are a copy of the red component of the result (the
  /// stored value, so `r8` to `rgb8` gives gray for any interpretation).
  copy_red,
};

/// What `convertImage` produces. `format` has no usable default and `added_color` is required
/// whenever the target has more components than the source: leaving them unset is an error, so
/// that no conversion happens without the application's choice.
struct ConvertOptions {
  /// The target pixel format. Required: when empty, `convertImage` fails with
  /// `ImageProcessError::format_not_selected`; a value that is not an enumerator is
  /// `invalid_target`.
  std::optional<PixelFormat> format;
  /// The target interpretation. When empty the source interpretation is kept (the metadata is
  /// preserved, not guessed); when the kept or given value is not allowed for the target format
  /// (`srgb` needs an 8-bit format, `normal_map` an integer format with two or more components)
  /// the result is `ImageProcessError::unsupported_format`. A change between `srgb` and
  /// `linear` converts the values with the sRGB transfer function; a change from or to
  /// `normal_map` is `unsupported_conversion`.
  std::optional<ColorInterpretation> interpretation;
  /// The target alpha mode. When empty the source mode is kept, except that it becomes `none`
  /// when the target format has no alpha component (the alpha component is dropped, see the
  /// documentation). A given `straight` or `premultiplied` needs an rgba target format, else
  /// `unsupported_format`. A change between `straight` and `premultiplied` converts the colors;
  /// any other change relabels (values are not changed).
  std::optional<AlphaMode> alpha;
  /// How to fill added components. Required when the target has more components than the
  /// source, else `fill_not_selected`; a value that is not an enumerator is `invalid_fill`.
  /// Ignored (but still checked for being an enumerator) when no component is added.
  std::optional<AddedColor> added_color;
  /// The largest result in bytes (`packedLayout` byte size of the target), checked before
  /// anything is allocated; above it the result is `ImageProcessError::output_too_large`. The
  /// extent is not limited (the source already exists in memory); a conversion to a wider
  /// format makes the result up to 16 times larger than the source. Default 1 GiB.
  std::uint64_t max_output_bytes = 1ULL << 30;
};

/// Converts every pixel of every layer and mip level of `image` to the target format,
/// interpretation and alpha mode of `options` on the CPU and returns a NEW, tightly packed,
/// validated ImageData. `image` is only read. Nothing converts unless the application calls
/// this function.
///
/// Result: `extent`, `array_layers`, `mip_levels`, `custom` and `unsupported` are those of the
/// input (the whole mip structure is converted, unlike `resizeImage`); `format`,
/// `interpretation` and `alpha` are the target's; the table is the tight one from
/// `packedLayout`, whatever the pitches of the input were (the input is read through its
/// subresource table). 3D images are converted too (a conversion is pointwise). When the target
/// equals the source in format, interpretation and alpha mode, the result is a byte-exact
/// tightly packed copy.
///
/// The rules, exactly (the width change, component removal and addition, the sRGB transfer
/// functions and the 8-bit table, the alpha conversion, the rounding and the determinism rules)
/// are in docs/architecture/asset.md "Format conversion". In short: components are 0..1 values
/// (unsigned normalized integers `x / max`, floats as they are); a change between `srgb` and
/// `linear` applies the exact sRGB transfer function to the color components (alpha is always
/// linear); a change between `straight` and `premultiplied` multiplies or divides the colors
/// by alpha in linear light; added components follow `added_color`; trailing components are
/// dropped; integer results are rounded half up, clamped to the range, NaN becomes 0; float
/// results are never clamped.
///
/// There is no channel reordering and no conversion to or from `normal_map` in this function.
///
/// Errors, in the order checked: the `ImageDataError` of `validate(image)` unchanged;
/// `ImageProcessError::format_not_selected`, `invalid_target`, `unsupported_conversion`,
/// `unsupported_format` (the target combination is one that `validate` would refuse),
/// `fill_not_selected`, `invalid_fill`; `ImageDataError::size_overflow` for a result that does
/// not fit `std::size_t`; `output_too_large`. All are reported before the result is allocated;
/// allocation failure throws `std::bad_alloc`.
[[nodiscard]] auto convertImage(const ImageData &image, const ConvertOptions &options)
    -> terreate::Result<ImageData>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_IMAGE_CONVERT_HPP
