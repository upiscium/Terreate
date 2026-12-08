#ifndef TERREATE_ASSET_IBL_BRDF_HPP
#define TERREATE_ASSET_IBL_BRDF_HPP

#include <array>
#include <cstdint>
#include <system_error>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The failures `integrateBrdfLut` reports itself. A `size` above `BrdfLutOptions::limits` is the
/// `DecodeError` of `checkImageSize` (unchanged), a size that does not fit `std::size_t` is
/// `ImageDataError::size_overflow` (from `packedLayout`); both are reported before anything is
/// allocated. Values start at 1; new values are appended.
enum class BrdfLutError : std::uint8_t {
  /// `BrdfLutOptions::size` is 0 (not selected): Asset has no default size.
  invalid_size = 1,
  /// `BrdfLutOptions::sample_count` is 0 (not selected): Asset has no default sample count.
  invalid_sample_count,
};

/// The category of BrdfLutError codes (name "terreate.asset.ibl_brdf").
[[nodiscard]] auto ibl_brdf_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a BrdfLutError.
[[nodiscard]] auto make_error_code(BrdfLutError error) noexcept -> std::error_code;

/// The request of `integrateBrdfLut`. `size` and `sample_count` have no default: 0 means "not
/// selected" and is refused (`BrdfLutError::invalid_size` / `invalid_sample_count`).
struct BrdfLutOptions {
  /// The width and height of the LUT in texels, 1 to `limits.max_dimension`. Required.
  std::uint32_t size = 0;
  /// The number of Hammersley samples integrated per texel, at least 1. Required. The cost is
  /// `size * size * sample_count` evaluations of the integrand.
  std::uint32_t sample_count = 0;
  /// `size` (both dimensions, depth 1) is checked with `checkImageSize` before anything is
  /// allocated: the result has `size * size * 8` bytes. Defaults are those of `DecodeLimits`.
  DecodeLimits limits{};
};

/// One point of the LUT domain, for `integrateBrdfTexel`.
struct BrdfTexel {
  /// The cosine of the angle between the surface normal and the view direction, in (0, 1].
  double ndotv = 1.0;
  /// The perceptual roughness in (0, 1]; the GGX `alpha` is `roughness * roughness`.
  double roughness = 1.0;
};

/// The smallest `BrdfTexel::ndotv` that `integrateBrdfTexel` uses (2^-16): a smaller or NaN value
/// is raised to it, which keeps the divisions by `ndotv` finite. The centre of the first texel
/// of a LUT of fewer than 32768 texels is above it (the default `max_dimension` is 16384), so the
/// LUT never reaches the clamp.
inline constexpr double kBrdfMinNdotV = 1.0 / 65536.0;
/// The smallest `BrdfTexel::roughness` that `integrateBrdfTexel` uses (2^-16), so that `alpha`
/// stays above 0. A value above 1 is lowered to 1; a NaN is raised to the minimum.
inline constexpr double kBrdfMinRoughness = 1.0 / 65536.0;

/// The split-sum integral at one point: `{A, B}` such that the specular reflectance of a surface
/// with normal-incidence reflectance `F0` is `F0 * A + B` (see docs/architecture/asset.md,
/// "Split-sum BRDF integration LUT", for the formulas). It averages `sample_count` Hammersley
/// samples (the sample `i` of `n` is `(i / n, radicalInverse(i))`) in binary64 with only
/// `+ - * / sqrt` and fixed series, so the result is the same on every platform. `ndotv` and
/// `roughness` are clamped to `[kBrdfMinNdotV, 1]` and `[kBrdfMinRoughness, 1]` (NaN to the
/// minimum). `sample_count` 0 gives `{0, 0}`.
[[nodiscard]] auto integrateBrdfTexel(const BrdfTexel &texel, std::uint32_t sample_count) noexcept
    -> std::array<double, 2>;

/// Integrates the split-sum BRDF LUT: a `size x size` image, one layer, one mip level, format
/// `rg32f`, `ColorInterpretation::linear`, `AlphaMode::none`. Texel `(x, y)` (column `x`, row
/// `y`, row 0 first in memory) holds `integrateBrdfTexel({(x + 0.5) / size, (y + 0.5) / size},
/// sample_count)`: the X axis is `NdotV`, the Y axis is roughness and ROW 0 (the top of the image)
/// is the LOWEST roughness. Channel R is the scale `A`, channel G the bias `B`; a shader
/// computes `F0 * A + B` from `texture(lut, vec2(NdotV, roughness)).rg`. Each value is computed
/// in binary64 and rounded once to float. Deterministic and independent of threads (none are
/// used).
///
/// Errors: `BrdfLutError::invalid_size` (size 0), `invalid_sample_count`; the `DecodeError` of
/// `checkImageSize` for a `size` above `options.limits`; `ImageDataError::size_overflow` when
/// the byte size does not fit `std::size_t`. All are reported before the result is allocated.
/// Allocation failure throws `std::bad_alloc`. There is no cancellation: the call runs
/// `size * size * sample_count` integrand evaluations.
[[nodiscard]] auto integrateBrdfLut(const BrdfLutOptions &options) -> terreate::Result<ImageData>;

} // namespace terreate::asset

namespace std {
/// Lets BrdfLutError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::BrdfLutError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_IBL_BRDF_HPP
