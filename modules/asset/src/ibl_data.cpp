#include <terreate/asset/ibl_data.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <utility>

namespace terreate::asset {
namespace {

// Error construction allocates; on exhaustion a code-only Error is returned.
Error makeError(IblError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

constexpr const char *kOperation = "validate(IblData)";

// One cube: depth 1, six layers, square, rgba32f, linear. `member` names it in the detail.
Result<void> checkCube(const ImageData &cube, const char *member) {
  if (auto valid = validate(cube); !valid) {
    return std::unexpected(std::move(valid.error()));
  }
  if (cube.extent.depth != 1 || cube.array_layers != 6 || cube.extent.width != cube.extent.height)
    return std::unexpected(
        makeError(IblError::invalid_cube, kOperation,
                  std::string(member) + " is not one cube of six square layers with depth 1"));
  if (cube.format != PixelFormat::rgba32f)
    return std::unexpected(makeError(IblError::unsupported_format, kOperation,
                                     std::string(member) + " is not rgba32f"));
  if (cube.interpretation != ColorInterpretation::linear)
    return std::unexpected(makeError(IblError::invalid_interpretation, kOperation,
                                     std::string(member) + " is not linear"));
  return {};
}

Result<void> checkLut(const ImageData &lut) {
  if (auto valid = validate(lut); !valid) {
    return std::unexpected(std::move(valid.error()));
  }
  if (lut.format != PixelFormat::rg32f || lut.interpretation != ColorInterpretation::linear ||
      lut.extent.depth != 1 || lut.array_layers != 1 || lut.mip_levels != 1 ||
      lut.extent.width != lut.extent.height)
    return std::unexpected(
        makeError(IblError::invalid_brdf_lut, kOperation,
                  "brdf_lut is not a square linear rg32f image with one layer and one mip level"));
  return {};
}

double determinant(const std::array<double, 9> &m) noexcept {
  return (m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6])) +
         m[2] * (m[3] * m[7] - m[4] * m[6]);
}

Result<void> checkScalarsAndRotation(double intensity, const std::array<double, 9> &r) {
  if (!std::isfinite(intensity) || intensity < 0.0)
    return std::unexpected(makeError(IblError::invalid_intensity, kOperation,
                                     "intensity is not finite and at least 0"));
  for (const double entry : r) {
    if (!std::isfinite(entry))
      return std::unexpected(
          makeError(IblError::invalid_rotation, kOperation, "rotation has a non-finite entry"));
  }
  for (std::size_t i = 0; i < 3; ++i) {
    for (std::size_t j = 0; j < 3; ++j) {
      const double dot =
          (r[3 * i] * r[3 * j] + r[3 * i + 1] * r[3 * j + 1]) + r[3 * i + 2] * r[3 * j + 2];
      if (std::fabs(dot - (i == j ? 1.0 : 0.0)) > kRotationTolerance)
        return std::unexpected(makeError(IblError::invalid_rotation, kOperation,
                                         "rotation is not orthonormal (R * R^T differs from the "
                                         "identity by more than kRotationTolerance)"));
    }
  }
  if (std::fabs(determinant(r) - 1.0) > kRotationTolerance)
    return std::unexpected(makeError(IblError::invalid_rotation, kOperation,
                                     "rotation is not a proper rotation (its determinant is not "
                                     "+1: a mirror is refused)"));
  return {};
}

// The first non-finite float component of a validated float image, as an error; nothing when all
// are finite. Reads every (mip, layer) row by row (the row pitch may exceed the tight size).
Result<void> checkFinite(const ImageData &image, const char *member) {
  const std::size_t components = componentCount(image.format);
  for (std::uint32_t layer = 0; layer < image.array_layers; ++layer) {
    for (std::uint32_t mip = 0; mip < image.mip_levels; ++mip) {
      const auto *entry = image.find(mip, layer);
      auto bytes = image.bytes(mip, layer);
      if (entry == nullptr || !bytes)
        return std::unexpected(
            makeError(IblError::size_overflow, kOperation, "a subresource cannot be read"));
      const auto extent = image.mipExtent(mip);
      for (std::uint32_t y = 0; y < extent.height; ++y) {
        const std::byte *row = bytes->data() + static_cast<std::size_t>(y) * entry->row_pitch;
        const std::size_t count = static_cast<std::size_t>(extent.width) * components;
        for (std::size_t c = 0; c < count; ++c) {
          float value = 0.0F;
          std::memcpy(&value, row + c * sizeof(float), sizeof value);
          if (!std::isfinite(value))
            return std::unexpected(
                makeError(IblError::non_finite_input, kOperation,
                          std::string(member) + " has a NaN or infinite texel component (mip " +
                              std::to_string(mip) + ", layer " + std::to_string(layer) + ")"));
        }
      }
    }
  }
  return {};
}

} // namespace

auto validate(const IblData &data) -> Result<void> {
  if (auto cube = checkCube(data.specular_cube, "specular_cube"); !cube)
    return cube;
  if (data.specular_mip_count != data.specular_cube.mip_levels)
    return std::unexpected(
        makeError(IblError::mip_count_mismatch, kOperation,
                  "specular_mip_count is " + std::to_string(data.specular_mip_count) +
                      " but specular_cube has " + std::to_string(data.specular_cube.mip_levels) +
                      " mip levels"));
  if (data.roughness_mapping != RoughnessMipMapping::linear_in_mip)
    return std::unexpected(
        makeError(IblError::invalid_option, kOperation, "roughness_mapping is not an enumerator"));
  if (!data.irradiance_sh && !data.irradiance_cube)
    return std::unexpected(makeError(IblError::missing_irradiance, kOperation,
                                     "neither irradiance_sh nor irradiance_cube is present"));
  if (data.irradiance_cube) {
    if (auto cube = checkCube(*data.irradiance_cube, "irradiance_cube"); !cube)
      return cube;
  }
  if (data.irradiance_sh) {
    for (const auto &coefficient : data.irradiance_sh->rgb) {
      for (const double value : coefficient) {
        if (!std::isfinite(value))
          return std::unexpected(makeError(IblError::non_finite_input, kOperation,
                                           "irradiance_sh has a NaN or infinite coefficient"));
      }
    }
  }
  if (auto lut = checkLut(data.brdf_lut); !lut)
    return lut;
  if (auto numbers = checkScalarsAndRotation(data.intensity, data.rotation); !numbers)
    return numbers;
  if (auto finite = checkFinite(data.specular_cube, "specular_cube"); !finite)
    return finite;
  if (data.irradiance_cube) {
    if (auto finite = checkFinite(*data.irradiance_cube, "irradiance_cube"); !finite)
      return finite;
  }
  return checkFinite(data.brdf_lut, "brdf_lut");
}

auto buildIblData(const ImageData &environment, const IblBuildOptions &options) -> Result<IblData> {
  if (auto numbers = checkScalarsAndRotation(options.intensity, options.rotation); !numbers)
    return std::unexpected(std::move(numbers.error()));
  auto radiance = projectRadianceSh9(environment, options.sh);
  if (!radiance)
    return std::unexpected(std::move(radiance.error()));
  const Sh9Coefficients irradiance = convolveCosineSh9(*radiance);
  auto specular = prefilterSpecular(environment, options.specular);
  if (!specular)
    return std::unexpected(std::move(specular.error()));
  auto lut = integrateBrdfLut(options.brdf);
  if (!lut)
    return std::unexpected(std::move(lut.error()));
  IblData data(std::move(*specular), options.specular.roughness_mapping, std::move(*lut),
               options.intensity, options.rotation);
  data.irradiance_sh = irradiance;
  if (auto valid = validate(data); !valid)
    return std::unexpected(std::move(valid.error()));
  return data;
}

} // namespace terreate::asset
