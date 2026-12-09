#include <terreate/asset/ibl_error.hpp>

#include <string>

namespace terreate::asset {
namespace {

class IblErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.ibl"; }
  std::string message(int value) const override {
    switch (static_cast<IblError>(value)) {
    case IblError::invalid_cube:
      return "the input is not one cube with square faces";
    case IblError::unsupported_format:
      return "the pixel format is not supported by this operation";
    case IblError::invalid_interpretation:
      return "the colour interpretation is not linear";
    case IblError::invalid_option:
      return "an option value is out of range";
    case IblError::non_finite_input:
      return "an input texel is NaN or infinite";
    case IblError::size_overflow:
      return "a size computation of the operation overflows";
    case IblError::invalid_direction:
      return "the direction is zero or not finite";
    case IblError::invalid_mip_count:
      return "the mip count is 0 or above the full mip chain";
    case IblError::invalid_sample_counts:
      return "the sample counts do not match the mip count or a count is 0";
    case IblError::output_too_large:
      return "the result is larger than the allowed output size";
    case IblError::sample_limit_exceeded:
      return "the total sample count is above the allowed limit";
    case IblError::missing_irradiance:
      return "the IBL data has neither irradiance SH coefficients nor an irradiance cube";
    case IblError::mip_count_mismatch:
      return "the specular mip count differs from the mip levels of the specular cube";
    case IblError::invalid_brdf_lut:
      return "the BRDF LUT is not a square single-level linear rg32f image";
    case IblError::invalid_intensity:
      return "the intensity is not finite and at least 0";
    case IblError::invalid_rotation:
      return "the rotation is not finite or not a proper rotation matrix";
    }
    return "unknown image-based lighting error";
  }
};

} // namespace

auto ibl_error_category() noexcept -> const std::error_category & {
  static const IblErrorCategory category;
  return category;
}

auto make_error_code(IblError error) noexcept -> std::error_code {
  return {static_cast<int>(error), ibl_error_category()};
}

} // namespace terreate::asset
