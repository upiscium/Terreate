#ifndef TERREATE_ASSET_IBL_SH_HPP
#define TERREATE_ASSET_IBL_SH_HPP

#include <array>
#include <cstdint>
#include <optional>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/ibl_error.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The coefficients of a function on the sphere in the first nine real spherical harmonics (bands
/// 0 to 2), one triple (r, g, b) per basis function. The order is the usual one of graphics
/// (Ramamoorthi and Hanrahan, "An Efficient Representation for Irradiance Environment Maps";
/// Sloan, "Stupid Spherical Harmonics Tricks"), index `k`:
///
/// | k | name | basis function of the unit direction (x, y, z) |
/// | - | --- | --- |
/// | 0 | L00 | `0.282095` = 1 / (2 sqrt(pi)) |
/// | 1 | L1-1 | `0.488603 * y` = sqrt(3) / (2 sqrt(pi)) y |
/// | 2 | L10 | `0.488603 * z` |
/// | 3 | L11 | `0.488603 * x` |
/// | 4 | L2-2 | `1.092548 * x * y` = sqrt(15) / (2 sqrt(pi)) x y |
/// | 5 | L2-1 | `1.092548 * y * z` |
/// | 6 | L20 | `0.315392 * (3 z^2 - 1)` = sqrt(5) / (4 sqrt(pi)) (3 z^2 - 1) |
/// | 7 | L21 | `1.092548 * x * z` |
/// | 8 | L22 | `0.546274 * (x^2 - y^2)` = sqrt(15) / (4 sqrt(pi)) (x^2 - y^2) |
///
/// There is no Condon-Shortley phase (every constant is positive; `Y(1,-1)` is `y`, `Y(1,0)` is
/// `z`, `Y(1,1)` is `x`). The basis is orthonormal on the unit sphere: the integral of
/// `Y_i * Y_j` over the sphere is 1 for i = j and 0 otherwise. The direction space is the one of
/// `cubeDirection` in `image_cube.hpp` (the Vulkan cube map space: `+X` right, `+Y` up and `+Z`
/// forward on the side faces, a left-handed frame); a renderer with another handedness must map
/// its directions into this space (negating one axis of the vector before `evaluateSh9`
/// reflects the function, see docs/architecture/asset.md).
struct Sh9Coefficients {
  /// `rgb[k][c]`: coefficient `k` (the table above) of channel `c` (0 red, 1 green, 2 blue).
  std::array<std::array<double, 3>, 9> rgb{};
};

/// The decisions of `projectRadianceSh9`. There is no default for either member: the caller
/// states the clamp decision and the limits explicitly.
struct IrradianceSh9Options {
  /// The clamp decision is a constructor argument: `std::nullopt` = no clamp; a value = the
  /// largest radiance one channel of one texel may have (see `max_radiance`).
  IrradianceSh9Options(std::optional<double> clamp, const DecodeLimits &decode_limits) noexcept
      : max_radiance(clamp), limits(decode_limits) {}

  /// `std::nullopt`: texels are used as stored. A value `m` (finite and above 0, otherwise
  /// `IblError::invalid_option`): every colour channel of every texel is replaced by
  /// `min(channel, m)` BEFORE the projection (per channel, not per luminance, so the hue of a
  /// clamped texel changes; the sun of an HDR sky is the usual reason). A negative stored value
  /// is not changed. The clamp is applied to the stored (linear) radiance in the unit of the
  /// image; Asset assigns no exposure (#291).
  std::optional<double> max_radiance;
  /// `face_size` (both dimensions, depth 1) is checked with `checkImageSize` before anything is
  /// read. Defaults are those of `DecodeLimits`, copied by the caller.
  DecodeLimits limits;
};

/// A texel of a cube face image.
struct CubeTexel {
  /// Column in the face image, 0 at the left.
  std::uint32_t x = 0;
  /// Row in the face image, 0 at the top.
  std::uint32_t y = 0;
};

/// The solid angle in steradians of one texel of a cube face of `face_size x face_size` texels,
/// computed EXACTLY (the area of the spherical quadrilateral that the texel's rectangle on the
/// face plane subtends from the cube centre): with `F(a, b) = atan2(a b, sqrt(1 + a^2 + b^2))`
/// and the texel edges `a0 < a1`, `b0 < b1` in [-1, 1], the solid angle is
/// `F(a1, b1) - F(a0, b1) - F(a1, b0) + F(a0, b0)`. It is the same for the six faces. The sum
/// over all `6 * face_size^2` texels is `4 pi` to about 3e-14 absolute (2e-15 relative) for sizes
/// up to 64 (the sum telescopes); one weight has an absolute error of about 1e-16, so a single
/// weight is accurate to about 1e-16 / dOmega relative (1e-9 at `N = 4096`, meaningless above `N`
/// of about 1e5). Returns 0 for `face_size == 0` or a texel outside the face; the function does not
/// check any limit (it is O(1)).
[[nodiscard]] auto cubeTexelSolidAngle(std::uint32_t face_size, CubeTexel texel) noexcept -> double;

/// The nine basis functions of `Sh9Coefficients` at `direction`, which must be a UNIT vector
/// (not checked: the function is a polynomial in the components and does not normalize). Only
/// `+ - *` are used.
[[nodiscard]] auto sh9Basis(const std::array<double, 3> &direction) noexcept
    -> std::array<double, 9>;

/// Projects the RADIANCE of an environment cube onto the SH basis:
/// `L_k = integral over the sphere of L(w) Y_k(w) dw`, evaluated as the sum over every texel of
/// every face of `dOmega(texel) * L(texel) * Y_k(direction of the texel centre)` (a midpoint
/// rule with the exact solid angle per texel, accumulated in binary64 in the fixed order face
/// `+X ... -Z`, row top to bottom, column left to right). The direction of a texel centre is
/// `cubeDirection(face, (x + 0.5) / N, (y + 0.5) / N)` normalized with one `sqrt`. The result is
/// RADIANCE coefficients (a uniform environment `L` gives `L00 = 2 sqrt(pi) L`, `L * 3.5449`);
/// it is not irradiance: call `convolveCosineSh9` for that.
///
/// `cube` must be ONE cube: a 2D image (depth 1) with exactly 6 layers (a cube array is
/// `invalid_cube`: split it with `cubeToFaces` or take the layers of one cube), square faces,
/// format `rgba32f` (the RGB components are used, alpha is ignored whatever the alpha mode; other
/// formats are `unsupported_format`: convert first with `convertImage`), interpretation `linear`.
/// Only mip level 0 is read. Radiance is not sRGB: the texels are used as stored (no gamma
/// handling, no exposure, no tone mapping).
///
/// Errors, in this order: the `ImageDataError` of `validate(cube)`; `invalid_option`;
/// `DecodeError::dimension_exceeded` / `pixel_count_exceeded` (the `limits`, checked before any
/// texel is read); `invalid_cube`; `invalid_interpretation`; `unsupported_format`;
/// `size_overflow` (a dimension above 2^30); `non_finite_input` (a NaN or infinite R, G or B
/// texel, found in the fixed order, nothing is returned). The cost is `6 N^2` texels, each with
/// one `atan2` and nine basis products: about 40 ns per texel measured (6 x 128^2 texels in a few
/// ms), proportional to `N^2`.
[[nodiscard]] auto projectRadianceSh9(const ImageData &cube, const IrradianceSh9Options &options)
    -> terreate::Result<Sh9Coefficients>;

/// Convolves RADIANCE coefficients with the clamped cosine lobe of a Lambertian surface: band
/// `l` is multiplied by `A_l` with `A_0 = pi`, `A_1 = 2 pi / 3`, `A_2 = pi / 4` (Ramamoorthi and
/// Hanrahan). After it `evaluateSh9` returns the IRRADIANCE `E(n) = integral over the hemisphere
/// around n of L(w) max(n . w, 0) dw` (W/m^2 for radiance in W/(m^2 sr)); for a uniform
/// environment `L` that is `E = pi L`. The library returns `E(n)`, NOT `E / pi`: the outgoing
/// radiance of a Lambertian surface with albedo `rho` is `rho / pi * E(n)`, and the division by
/// `pi` is the caller's (or the shader's) step. Pure arithmetic, never fails.
[[nodiscard]] auto convolveCosineSh9(const Sh9Coefficients &radiance) noexcept -> Sh9Coefficients;

/// The function of `coefficients` in direction `direction`: `sum_k c_k Y_k(n)` per channel, in
/// the order k = 0 to 8, with `n = direction / |direction|` (the direction need NOT be
/// normalized; it is scaled by its largest component before the `sqrt`, so very small and very
/// large directions work). Whether the result is radiance or irradiance depends on
/// whether `convolveCosineSh9` was applied; the type does not tell. The result is not clamped
/// (a band-2 truncation of a bright environment can be slightly negative).
///
/// Errors: `IblError::invalid_direction` (the zero vector, or a NaN or infinite component).
[[nodiscard]] auto evaluateSh9(const Sh9Coefficients &coefficients,
                               const std::array<double, 3> &direction)
    -> terreate::Result<std::array<double, 3>>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_IBL_SH_HPP
