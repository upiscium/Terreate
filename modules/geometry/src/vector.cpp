#include <terreate/geometry/vector.hpp>

#include <cmath>
#include <expected>

#include "make_error.hpp"

namespace terreate::geometry {
namespace {

double squaredLength(const Vec3 &vector) {
  const auto x = static_cast<double>(vector[0]);
  const auto y = static_cast<double>(vector[1]);
  const auto z = static_cast<double>(vector[2]);
  return (x * x + y * y) + z * z;
}

} // namespace

auto length(const Vec3 &vector) noexcept -> float {
  return static_cast<float>(std::sqrt(squaredLength(vector)));
}

auto normalize(const Vec3 &vector) -> Result<Vec3> {
  constexpr const char *operation = "geometry::normalize";
  if (!isFinite(vector)) {
    return std::unexpected(detail::makeError(GeometryError::non_finite_input, operation,
                                             "a component is NaN or infinite"));
  }
  const double squared = squaredLength(vector);
  if (squared == 0.0) {
    return std::unexpected(
        detail::makeError(GeometryError::zero_length_vector, operation, "all components are zero"));
  }
  const double norm = std::sqrt(squared);
  return Vec3{static_cast<float>(static_cast<double>(vector[0]) / norm),
              static_cast<float>(static_cast<double>(vector[1]) / norm),
              static_cast<float>(static_cast<double>(vector[2]) / norm)};
}

} // namespace terreate::geometry
