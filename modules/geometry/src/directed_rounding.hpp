#ifndef TERREATE_GEOMETRY_SRC_DIRECTED_ROUNDING_HPP
#define TERREATE_GEOMETRY_SRC_DIRECTED_ROUNDING_HPP

#include <cmath>
#include <limits>

namespace terreate::geometry::detail {

/// The largest `float` that is not above `value` (round toward minus infinity). A value that is a
/// `float` is returned unchanged; NaN stays NaN; a value above the largest `float` gives the
/// largest `float`; a value below the most negative `float` gives minus infinity. A value outside
/// the `float` range is handled before any conversion (the conversion is undefined for it).
/// `std::nextafter` is exact and deterministic (it is not a transcendental function).
[[nodiscard]] inline auto roundDown(double value) noexcept -> float {
  constexpr auto largest = static_cast<double>(std::numeric_limits<float>::max());
  if (value > largest) {
    return std::numeric_limits<float>::max();
  }
  if (value < -largest) {
    return -std::numeric_limits<float>::infinity();
  }
  auto result = static_cast<float>(value);
  if (static_cast<double>(result) > value) {
    result = std::nextafter(result, -std::numeric_limits<float>::infinity());
  }
  return result;
}

/// The smallest `float` that is not below `value` (round toward plus infinity). A value above
/// the largest `float` gives infinity; one below the most negative `float` gives the most negative
/// `float`.
[[nodiscard]] inline auto roundUp(double value) noexcept -> float {
  constexpr auto largest = static_cast<double>(std::numeric_limits<float>::max());
  if (value > largest) {
    return std::numeric_limits<float>::infinity();
  }
  if (value < -largest) {
    return -std::numeric_limits<float>::max();
  }
  auto result = static_cast<float>(value);
  if (static_cast<double>(result) < value) {
    result = std::nextafter(result, std::numeric_limits<float>::infinity());
  }
  return result;
}

} // namespace terreate::geometry::detail

#endif // TERREATE_GEOMETRY_SRC_DIRECTED_ROUNDING_HPP
