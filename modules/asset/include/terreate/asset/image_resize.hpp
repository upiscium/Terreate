#ifndef TERREATE_ASSET_IMAGE_RESIZE_HPP
#define TERREATE_ASSET_IMAGE_RESIZE_HPP

#include <cstdint>
#include <optional>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/asset/image_process.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The reconstruction filter of `resizeImage`. Asset has no preferred filter:
/// the application chooses one (see `ResizeOptions::filter`), and every
/// enumerator is a plain, documented definition with its own trade-off. The
/// kernels are defined mathematically in docs/architecture/asset.md.
enum class ResizeFilter : std::uint8_t {
  /// The source pixel that contains the centre of the destination pixel.
  /// Never blends, so it keeps hard edges and values; aliases when shrinking.
  nearest,
  /// Area average: the mean of the source image over the footprint of the
  /// destination pixel (exact overlap weights). Interpolating only for the
  /// identity size; for an exact 2:1 reduction it is the 2x2 mean of
  /// `generateMipChain`.
  box,
  /// Tent kernel of radius 1 (bilinear interpolation when enlarging).
  triangle,
  /// Catmull-Rom cubic of radius 2 (bicubic with a = -0.5): sharp, interpolating,
  /// has a small negative lobe (overshoot).
  catmull_rom,
  /// Mitchell-Netravali cubic (B = C = 1/3) of radius 2: soft, few ringing
  /// artifacts, NOT interpolating (the identity size blurs slightly).
  mitchell,
  /// Lanczos windowed sinc with 3 lobes (radius 3): sharpest, interpolating,
  /// the most ringing.
  lanczos3,
};

/// What `resizeImage` produces. `width`, `height` and `filter` have no usable
/// default: leaving them unset is an error, so that no resize happens without
/// the application's choice.
struct ResizeOptions {
  /// The width of the result in pixels (at least 1; 0, the unset value, is
  /// `ImageProcessError::invalid_extent`).
  std::uint32_t width = 0;
  /// The height of the result in pixels (at least 1; 0 is `invalid_extent`).
  std::uint32_t height = 0;
  /// The filter. Required: when empty, `resizeImage` fails with
  /// `ImageProcessError::filter_not_selected`; a value that is not an enumerator
  /// is `invalid_filter`. Asset never picks one.
  std::optional<ResizeFilter> filter;
  /// Only for `ColorInterpretation::normal_map` images with at least three
  /// components: after filtering, the first three components are decoded as a
  /// vector (`2 * value / max - 1`), scaled to length 1 and encoded again (the
  /// same rule as `MipChainOptions::renormalize_normals`). Ignored for every other
  /// image. Default true.
  bool renormalize_normals = true;
  /// Only for `ColorInterpretation::srgb` images: filter the stored (encoded)
  /// values as if they were linear numbers, instead of the default of filtering in
  /// linear light (decode, filter, encode). Faster and sometimes expected for
  /// non-photographic data; it darkens or brightens blended edges. Ignored for
  /// every other image.
  bool filter_in_stored_space = false;
  /// The limits of the result: `width`, `height` (depth 1) are checked with
  /// `checkImageSize` before anything is allocated. The defaults are those of
  /// `DecodeLimits`; raising them is the application's act.
  DecodeLimits limits{};
  /// The largest temporary buffer in bytes (the double-precision intermediate
  /// image of the horizontal pass, `width * source height * channels * 8` bytes,
  /// with 7 channels for straight alpha and the component count otherwise),
  /// checked before it is allocated. Default 256 MiB; above it the result is
  /// `ImageProcessError::intermediate_too_large`.
  std::uint64_t max_intermediate_bytes = 256ULL * 1024 * 1024;
};

/// Resizes the base mip level of every layer of `image` to
/// `options.width x options.height` on the CPU and returns a NEW, tightly packed,
/// validated ImageData with exactly one mip level. `image` is only read. Nothing
/// is resized unless the application calls this function.
///
/// Input: a valid image of any format, interpretation, alpha mode and pitches,
/// with depth 1 (a 3D image is `ImageProcessError::unsupported_volume`). Any
/// array layer count: every layer is resized on its own and equals the result of
/// resizing that layer as a single image. An input with `mip_levels > 1` is
/// accepted: only level 0 of each layer is read and the result has ONE level;
/// regenerate levels with `generateMipChain`.
///
/// Result: the same format, interpretation, alpha mode, array layer count,
/// `custom` and `unsupported` lists; extent `width x height x 1`; `mip_levels`
/// 1; the table from `packedLayout`. The same size as the input is not
/// short-cut: the filter runs (nearest, box, triangle, catmull_rom and lanczos3
/// reproduce the input exactly, mitchell does not).
///
/// The method, exactly (kernels, mapping, normalization, edge rule, working
/// space, alpha, rounding, intermediate precision and the determinism rules) is
/// in docs/architecture/asset.md "Image resize". In short: separable, a
/// horizontal pass into a double buffer then a vertical pass; source position
/// `(dst + 0.5) * (n / m) - 0.5`; the kernel is widened by the scale factor when
/// shrinking; weights are normalized per output pixel; samples outside the image
/// are the edge pixel; accumulation in double in a fixed order; integer results
/// rounded half up and clamped to the range; float results not clamped.
///
/// Errors: the `ImageDataError` of `validate(image)` unchanged;
/// `ImageProcessError::filter_not_selected`, `invalid_filter`, `invalid_extent`,
/// `unsupported_volume`, `intermediate_too_large`; `DecodeError::dimension_exceeded`
/// and `pixel_count_exceeded` for a target beyond `options.limits`;
/// `ImageDataError::size_overflow` for a result size that does not fit
/// `std::size_t`. All are reported before the result or the intermediate buffer
/// is allocated. Allocation failure throws `std::bad_alloc`.
[[nodiscard]] auto resizeImage(const ImageData &image, const ResizeOptions &options)
    -> terreate::Result<ImageData>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_IMAGE_RESIZE_HPP
