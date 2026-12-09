#ifndef TERREATE_ASSET_IBL_DATA_HPP
#define TERREATE_ASSET_IBL_DATA_HPP

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

#include <terreate/asset/ibl_brdf.hpp>
#include <terreate/asset/ibl_error.hpp>
#include <terreate/asset/ibl_sh.hpp>
#include <terreate/asset/ibl_specular.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The identity of `IblData::rotation`: no rotation of the environment. Row-major.
inline constexpr std::array<double, 9> kIdentityRotation{1.0, 0.0, 0.0, 0.0, 1.0,
                                                         0.0, 0.0, 0.0, 1.0};

/// The largest absolute difference allowed (per entry) between `R * R^T` and the identity, and
/// between the determinant and 1, in `validate(IblData)`: 1e-6. It admits a matrix that was
/// built in `float` (about 1e-7) and refuses a scaled, sheared or mirrored one.
inline constexpr double kRotationTolerance = 1e-6;

/// Applies a row-major 3x3 matrix to a direction: `out[i] = sum_j m[3 * i + j] * v[j]`. Plain
/// binary64 arithmetic (the sums in the order `j = 0, 1, 2`), no normalization.
[[nodiscard]] constexpr auto rotateDirection(const std::array<double, 9> &m,
                                             const std::array<double, 3> &v) noexcept
    -> std::array<double, 3> {
  return {(m[0] * v[0] + m[1] * v[1]) + m[2] * v[2], (m[3] * v[0] + m[4] * v[1]) + m[5] * v[2],
          (m[6] * v[0] + m[7] * v[1]) + m[8] * v[2]};
}

/// Everything an application needs to light a surface from one environment, as GPU-free plain
/// data (#290): the diffuse term, the prefiltered specular cube, the BRDF lookup and the two
/// application-owned numbers that apply to all of them. Nothing here is a GPU object; the
/// Asset-Graphics Integration (`ibl_upload.hpp`) uploads it. Nothing else depends on it: the
/// parts (`projectRadianceSh9`, `prefilterSpecular`, `integrateBrdfLut`) are usable without it.
///
/// `validate(const IblData&)` checks a value; `buildIblData` makes one from an environment cube.
///
/// What each member holds (the documentation in docs/architecture/asset.md has the formulas):
///
/// - `irradiance_sh`: the COSINE-CONVOLVED IRRADIANCE `E(n)` coefficients, that is the result of
///   `convolveCosineSh9(projectRadianceSh9(...))`, so that `evaluateSh9(*irradiance_sh, n)` is
///   `E(n) = integral over the hemisphere of L(w) max(n . w, 0) dw`, NOT `E / pi` and NOT the
///   radiance coefficients. The type `Sh9Coefficients` is the same for all three, so `validate`
///   cannot tell them apart: the name of this member is the contract. A Lambertian surface of
///   albedo `rho` reflects `rho / pi * E(n)`.
/// - `irradiance_cube`: an alternative (or additional) diffuse term as a cube of the same
///   irradiance `E(n)` per direction `n` (not divided by `pi`), `rgba32f`, linear, six layers; a
///   mip chain is allowed and kept as given. Asset has no function that makes one: it comes from
///   the application (for example a convolution it ran itself or on the GPU).
///   At least one of `irradiance_sh` and `irradiance_cube` must be present; which one the
///   shader uses is the application's choice (both may be present).
/// - `specular_cube`: the output of `prefilterSpecular`: `rgba32f`, linear, six layers (+X, -X,
///   +Y, -Y, +Z, -Z), square, `specular_mip_count` levels with roughness given by
///   `roughness_mapping`.
/// - `specular_mip_count`: equal to `specular_cube.mip_levels` (`validate` checks it); recorded
///   so that a consumer maps roughness to a level without looking at the image.
/// - `roughness_mapping`: how roughness maps to a mip level (`RoughnessMipMapping`). With
///   `linear_in_mip`: `lod = roughness * (specular_mip_count - 1)`.
/// - `brdf_lut`: the output of `integrateBrdfLut`: `rg32f`, linear, square, one layer and one
///   level; R = `A`, G = `B`, X = `NdotV`, Y = roughness (row 0 = the lowest roughness).
/// - `intensity`: an application-owned scalar that the shader multiplies into BOTH the diffuse
///   and the specular environment term (a multiplier of the radiance of the environment, for
///   example to match the exposure of the scene). Finite and at least 0. Asset has no exposure
///   and no default: you state it. 1 leaves the environment as stored.
/// - `rotation`: a proper rotation `R`, 3x3, ROW-MAJOR (`rotation[3 * i + j]` is row `i`,
///   column `j`). CONVENTION: the shader first computes `d_env = R * d_world` (see
///   `rotateDirection`) from the world direction `d_world` (the normal for the diffuse term, the
///   reflection vector for the specular term) and looks up the environment with `d_env`, in the
///   direction space of the cube (the Vulkan cube map convention of `image_cube.hpp`). So the
///   identity leaves the environment as it is; `R` maps world directions into the environment's
///   own frame; the environment as seen from the world is rotated by `R^T = R^-1`. The SH
///   evaluation (`evaluateSh9(irradiance_sh, R * n)`) and the cube lookups use the same rule.
///   Asset does not rotate any data: the cubes and the SH coefficients are stored in the
///   environment's own frame.
///
/// Validity is checked by `validate`; a plain struct can be built with any value, and nothing
/// is repaired.
struct IblData {
  /// The diffuse term as SH9 coefficients of the cosine-convolved IRRADIANCE `E(n)` (see above).
  std::optional<Sh9Coefficients> irradiance_sh;
  /// The diffuse term as an irradiance cube (see above).
  std::optional<ImageData> irradiance_cube;
  /// The number of mip levels of `specular_cube` (declared before it so that the constructor
  /// can read it from the argument).
  std::uint32_t specular_mip_count;
  /// The prefiltered specular environment.
  ImageData specular_cube;
  /// How roughness maps to a mip level of `specular_cube`.
  RoughnessMipMapping roughness_mapping;
  /// The split-sum BRDF lookup.
  ImageData brdf_lut;
  /// The application-owned multiplier of the environment light.
  double intensity;
  /// The rotation of the lookup direction, row-major (see above).
  std::array<double, 9> rotation;

  /// The required members are constructor arguments (`intensity` and `rotation` have no default:
  /// the application states them; `kIdentityRotation` is the identity). `specular_mip_count`
  /// is taken from `cube.mip_levels`. The diffuse term is set afterwards (`irradiance_sh`
  /// and/or `irradiance_cube`); until then `validate` reports `IblError::missing_irradiance`.
  IblData(ImageData cube, RoughnessMipMapping mapping, ImageData lut, double intensity_scale,
          const std::array<double, 9> &rotation_matrix)
      : specular_mip_count(cube.mip_levels), specular_cube(std::move(cube)),
        roughness_mapping(mapping), brdf_lut(std::move(lut)), intensity(intensity_scale),
        rotation(rotation_matrix) {}
};

/// Checks the invariants of `data` and reports the first violation, with the member in the
/// Error's detail. Nothing is repaired. Checked in this order:
///
/// 1. `specular_cube`: `ImageDataError` from `validate(ImageData)`; then one cube (depth 1,
///    exactly 6 layers, square: `IblError::invalid_cube`), `rgba32f` (`unsupported_format`),
///    `linear` (`invalid_interpretation`);
/// 2. `specular_mip_count` equal to `specular_cube.mip_levels` (`mip_count_mismatch`);
/// 3. `roughness_mapping` an enumerator (`invalid_option`);
/// 4. the diffuse term: at least one of `irradiance_sh` and `irradiance_cube`
///    (`missing_irradiance`); `irradiance_cube`, when present, as the specular cube (any mip
///    count); the SH coefficients finite (`non_finite_input`);
/// 5. `brdf_lut`: `ImageDataError`; then `rg32f`, linear, square, depth 1, one layer, one level
///    (`invalid_brdf_lut`);
/// 6. `intensity` finite and at least 0 (`invalid_intensity`);
/// 7. `rotation`: finite, `|R R^T - I| <= kRotationTolerance` per entry and
///    `|det R - 1| <= kRotationTolerance` (`invalid_rotation`; a mirror, a scale or a shear is
///    refused);
/// 8. every texel component of the cubes and of the LUT finite (`non_finite_input`).
///
/// It cannot tell what the SH coefficients mean (radiance, irradiance `E` or `E / pi`): that is
/// the contract of the member name. It reads every texel once (step 8).
[[nodiscard]] auto validate(const IblData &data) -> terreate::Result<void>;

/// The decisions of `buildIblData`. Nothing has a default: the option structures of the three
/// steps are passed as they are (each has its own explicit, required members), and `buildIblData`
/// only forwards them.
struct IblBuildOptions {
  /// How the SH9 irradiance is projected (clamp and limits).
  IrradianceSh9Options sh;
  /// How the specular cube is prefiltered (mips, sample counts, clamp, limits ...). Its
  /// `roughness_mapping` is recorded in the result.
  SpecularPrefilterOptions specular;
  /// How the BRDF LUT is integrated (size, sample count, limits).
  BrdfLutOptions brdf;
  /// The `IblData::intensity` of the result.
  double intensity;
  /// The `IblData::rotation` of the result (row-major; `kIdentityRotation`).
  std::array<double, 9> rotation;

  /// Every member is required (no default constructor).
  IblBuildOptions(const IrradianceSh9Options &sh_options,
                  const SpecularPrefilterOptions &specular_options,
                  const BrdfLutOptions &brdf_options, double intensity_scale,
                  const std::array<double, 9> &rotation_matrix)
      : sh(sh_options), specular(specular_options), brdf(brdf_options), intensity(intensity_scale),
        rotation(rotation_matrix) {}
};

/// Builds an `IblData` from an environment cube with the CPU functions of #290, in order:
/// `projectRadianceSh9(environment, options.sh)` then `convolveCosineSh9` (the result is
/// `irradiance_sh`, the IRRADIANCE), `prefilterSpecular(environment, options.specular)`,
/// `integrateBrdfLut(options.brdf)`; `irradiance_cube` stays empty. Their errors are returned
/// unchanged; `intensity` and `rotation` are checked FIRST (`invalid_intensity`,
/// `invalid_rotation`), before any expensive step, and `validate` of the result runs last. The
/// environment must be what those functions accept (one linear `rgba32f` cube
/// of six square layers); only level 0 is read. It adds no policy: every number comes from the
/// options.
[[nodiscard]] auto buildIblData(const ImageData &environment, const IblBuildOptions &options)
    -> terreate::Result<IblData>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_IBL_DATA_HPP
