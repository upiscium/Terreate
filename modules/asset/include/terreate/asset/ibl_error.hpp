#ifndef TERREATE_ASSET_IBL_ERROR_HPP
#define TERREATE_ASSET_IBL_ERROR_HPP

#include <cstdint>
#include <system_error>

namespace terreate::asset {

/// The failures that the CPU image-based lighting functions of Asset report themselves (#290:
/// `ibl_sh.hpp` and the later IBL headers). Failures of an input image are `ImageDataError` (from
/// `validate`); a requested size beyond the `DecodeLimits` is `DecodeError::dimension_exceeded`
/// or `pixel_count_exceeded` (from `checkImageSize`); both are reported unchanged and before any
/// heavy loop. Values start at 1; new values are appended at the END (never reorder, never reuse a
/// value), so that the IBL headers of #290 can extend the enumeration one after the other.
enum class IblError : std::uint8_t {
  /// An input that must be one cube is not: a layer count other than 6, or a
  /// face that is not square.
  invalid_cube = 1,
  /// The pixel format is not one the function reads (`projectRadianceSh9` reads `rgba32f`).
  unsupported_format,
  /// The colour interpretation is not `linear` (radiance is linear light; a decode of sRGB is
  /// the caller's explicit step, `convertImage`).
  invalid_interpretation,
  /// An option value is out of range (for example a `max_radiance` that is not finite and
  /// positive).
  invalid_option,
  /// A texel read by the function is NaN or infinite.
  non_finite_input,
  /// A size computation does not fit, or a dimension is above 2^30.
  size_overflow,
  /// A direction is the zero vector or has a NaN or infinite component.
  invalid_direction,
  /// `SpecularPrefilterOptions::mip_count` is 0 or above the length of the full mip chain of
  /// `base_face_size` (`maxMipLevels`).
  invalid_mip_count,
  /// `SpecularPrefilterOptions::sample_counts` does not have `mip_count` entries, or an entry
  /// for a mip level of 1 or above is 0.
  invalid_sample_counts,
  /// The result of the operation would have more bytes than the option `max_output_bytes`
  /// allows.
  output_too_large,
  /// The operation would evaluate more samples than the option `max_total_samples` allows.
  sample_limit_exceeded,
  /// `IblData` has neither `irradiance_sh` nor `irradiance_cube`: the diffuse term needs at least
  /// one of them (#290, `ibl_data.hpp`).
  missing_irradiance,
  /// `IblData::specular_mip_count` is not the number of mip levels of `specular_cube`.
  mip_count_mismatch,
  /// `IblData::brdf_lut` is not a square, single-layer, single-level, linear `rg32f` image.
  invalid_brdf_lut,
  /// `IblData::intensity` is NaN, infinite or negative.
  invalid_intensity,
  /// `IblData::rotation` has a NaN or infinite entry, or is not a proper rotation (orthonormal
  /// with determinant +1 within the documented tolerance).
  invalid_rotation,
};

/// The category of IblError codes (name "terreate.asset.ibl").
[[nodiscard]] auto ibl_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of an IblError.
[[nodiscard]] auto make_error_code(IblError error) noexcept -> std::error_code;

} // namespace terreate::asset

namespace std {
/// Lets IblError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::IblError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_IBL_ERROR_HPP
