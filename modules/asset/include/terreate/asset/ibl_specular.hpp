#ifndef TERREATE_ASSET_IBL_SPECULAR_HPP
#define TERREATE_ASSET_IBL_SPECULAR_HPP

#include <cstdint>
#include <optional>
#include <span>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/ibl_error.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// How the roughness of the prefiltered environment depends on the mip level of the result.
/// An enumeration so that other mappings can be appended later (never reorder or reuse a value).
enum class RoughnessMipMapping : std::uint8_t {
  /// `roughness = mip / (mip_count - 1)`: level 0 is roughness 0 (a mirror: the environment
  /// itself), the last level is roughness 1. A shader that knows `mip_count` samples the cube
  /// with `textureLod(cube, R, roughness * (mip_count - 1))`. With `mip_count == 1` only the
  /// mirror level exists.
  linear_in_mip = 1,
};

/// The decisions of `prefilterSpecular`. Nothing here has a usable default: the clamp decision
/// and the limits are constructor arguments (as for `IrradianceSh9Options`), and every other
/// member starts at a value that `prefilterSpecular` refuses, so that an omitted member is an
/// error and not a silent policy (`sequence_offset` is the one member for which 0 is also a
/// valid choice; set it explicitly anyway).
struct SpecularPrefilterOptions {
  /// `max_radiance`: `std::nullopt` = no clamp; a value = see the member. `decode_limits`: see
  /// `limits`.
  SpecularPrefilterOptions(std::optional<double> clamp, const DecodeLimits &decode_limits) noexcept
      : max_radiance(clamp), limits(decode_limits) {}

  /// The number of mip levels of the result, from 1 to `maxMipLevels` of the base extent
  /// (`base_face_size`); otherwise `IblError::invalid_mip_count`. 0 (the initial value) is not
  /// selected. With 1 the result has only level 0 (the copy or resampling of the input).
  std::uint32_t mip_count = 0;
  /// The side of the faces of level 0 of the result in texels (at least 1; 0, the initial value,
  /// is `IblError::invalid_option`). It does not depend on the size of the input: when it is
  /// equal to the size of the input, level 0 is the input's texels (a byte-exact copy of the
  /// RGB values when there is no clamp); otherwise level 0 is the input resampled by one
  /// bilinear evaluation of the input at every texel centre direction (point-evaluated, with
  /// seam-aware neighbour addressing; no prefiltering, so a large reduction aliases: reduce the
  /// input first with a resize if that matters). Level `m` has the side
  /// `max(1, base_face_size >> m)` (the `mipExtent` rule of `ImageData`: halved rounding down,
  /// never below 1).
  std::uint32_t base_face_size = 0;
  /// The number of GGX importance samples per output texel for every mip level; the size must be
  /// `mip_count` (otherwise `IblError::invalid_sample_counts`). Entry 0 is not used (level 0 is a
  /// copy or resampling) and may be anything including 0; every entry from level 1 on must be at
  /// least 1. The span is only read during the call.
  std::span<const std::uint32_t> sample_counts{};
  /// Level `m` has the roughness given by this mapping; a value that is not an enumerator is
  /// `IblError::invalid_option`. The initial value 0 is not selected.
  RoughnessMipMapping roughness_mapping{};
  /// `std::nullopt`: texels are used as stored. A value `m` (finite and above 0, otherwise
  /// `IblError::invalid_option`): every colour channel of every texel READ FROM THE INPUT is
  /// replaced by `min(channel, m)` before it is used, in every level including level 0 (one
  /// rule, so level 0 is the clamped copy). A negative stored value is not changed. The clamp is
  /// applied to the stored (linear) radiance in the unit of the image.
  std::optional<double> max_radiance;
  /// The sample `i` (0 to `sample_counts[m] - 1`) of a texel uses the Hammersley index
  /// `sequence_offset + i` of a set of `sample_counts[m]` points: `(k / n, radicalInverse(k))`
  /// with `k = sequence_offset + i`, `n = sample_counts[m]`. Different offsets give independent
  /// estimates of the same integral (useful for variance measurement); 0 is the plain Hammersley
  /// set. `sequence_offset + sample_counts[m] - 1` must fit `std::uint32_t` for every level of 1
  /// or above (otherwise `IblError::invalid_option`).
  std::uint32_t sequence_offset = 0;
  /// `base_face_size` (both dimensions, depth 1) and the face size of the input are checked with
  /// `checkImageSize` before anything is read.
  DecodeLimits limits;
  /// The largest result in bytes (all faces of all levels, `16` bytes per texel), checked before
  /// allocation: above it `IblError::output_too_large`. 0 (the initial value) allows nothing.
  std::uint64_t max_output_bytes = 0;
  /// The largest number of GGX samples (and so of cube fetches with importance sampling) the
  /// call may evaluate: the sum over the levels `m >= 1` of `6 * size_m^2 * sample_counts[m]`,
  /// checked before any work: above it `IblError::sample_limit_exceeded`. The `6 * base^2`
  /// fetches of the resampling of level 0 are bounded by `max_output_bytes` instead and are not
  /// counted here. 0 (the initial value) allows no level above 0.
  std::uint64_t max_total_samples = 0;
};

/// Prefilters an environment cube for the specular term of image-based lighting (the first sum
/// of the split-sum approximation, Karis 2013) on the CPU: a cube with `mip_count` levels in
/// which level `m` holds the environment convolved with a GGX lobe of roughness
/// `m / (mip_count - 1)` (`RoughnessMipMapping::linear_in_mip`), for `N = V = R` (the
/// reflection vector is the normal; the stretching of the lobe at grazing angles is not
/// modelled). The formulas, conventions, the estimator and its bias, the costs measured and a
/// shader sample are in docs/architecture/asset.md, "Specular prefilter".
///
/// Input: ONE cube: a 2D image (depth 1) with exactly 6 layers (a cube array is
/// `invalid_cube`), square faces, format `rgba32f` (RGB is read, alpha is ignored whatever the
/// alpha mode), interpretation `linear`. Only mip level 0 is read. The input is not changed.
///
/// Result: format `rgba32f`, `linear`, `AlphaMode::none`, extent `base_face_size` squared,
/// 6 layers (layer = face, order +X, -X, +Y, -Y, +Z, -Z), `mip_count` levels, tightly packed
/// (`packedLayout`); alpha is 1 in every texel (the input alpha is dropped); `custom` and
/// `unsupported` are empty. The result passes `validate`.
///
/// Level 0 is the input (see `base_face_size`; the clamp applies). For a level `m >= 1`,
/// roughness `r = m / (mip_count - 1)`, `alpha = r^2` (Karis; not an option): for every texel,
/// with `N` = the unit direction of the texel centre (`cubeDirection` of the centre, normalized
/// with one `sqrt`) and `V = N`, the `sample_counts[m]` GGX half vectors `H_i` (Hammersley
/// points, `importanceSampleGgx` in the tangent frame of `N`) give `L_i = 2 (V.H_i) H_i - V`;
/// samples with `N.L_i <= 0` are skipped; the radiance `c_i` at `L_i` (bilinear, level 0 of the
/// input, taps beyond a face edge read from the neighbouring faces) is averaged with weight
/// `N.L_i`: `result = sum(c_i N.L_i) / sum(N.L_i)`. The estimator is self-normalized: a uniform
/// environment is reproduced exactly; it is biased by O(1/n) in general. If every sample is
/// skipped (the sum of weights is 0), the result is the radiance at `N` (the bilinear fetch).
///
/// Errors, in this order: the `ImageDataError` of `validate(cube)`; `invalid_option`
/// (`base_face_size`, `roughness_mapping`, `max_radiance`); `invalid_mip_count`;
/// `invalid_sample_counts` (the size) and then, level by level from 1 up, `invalid_sample_counts`
/// (an entry of 0) or `invalid_option` (`sequence_offset` too large for that level);
/// `DecodeError::dimension_exceeded` /
/// `pixel_count_exceeded` (the `limits` for `base_face_size` and for the input face size);
/// `invalid_cube`; `invalid_interpretation`; `unsupported_format`; `size_overflow` (a face size
/// above 2^30, or a size computation that does not fit); `output_too_large`;
/// `sample_limit_exceeded`; `non_finite_input` (a NaN or infinite R, G or B texel of level 0
/// of the input). All are reported before the result is allocated and before any filtering.
/// Allocation failure throws `std::bad_alloc`. Deterministic: binary64 with only `+ - * / sqrt`
/// and fixed series (no libm transcendental function), a fixed evaluation order (level, face,
/// row, column, sample), no threads.
///
/// Cost: `sum over m >= 1 of 6 * size_m^2 * sample_counts[m]` samples (see `max_total_samples`),
/// each one tens of nanoseconds: measured numbers are in the documentation.
[[nodiscard]] auto prefilterSpecular(const ImageData &cube, const SpecularPrefilterOptions &options)
    -> terreate::Result<ImageData>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_IBL_SPECULAR_HPP
