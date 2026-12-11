#include <terreate/geometry/ray.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <optional>
#include <utility>

#include "make_error.hpp"
#include "ray_kernels.hpp"

namespace terreate::geometry {
namespace {

using detail::Vec3d;

constexpr double float_max = static_cast<double>(std::numeric_limits<float>::max());

auto fitsFloat(double value) noexcept -> bool { return std::fabs(value) <= float_max; }

auto nonFinite(const char *operation, const char *what) -> Error {
  return detail::makeError(GeometryError::non_finite_input, operation, what);
}

auto degenerate(const char *operation, const char *what) -> Error {
  return detail::makeError(GeometryError::degenerate_ray, operation, what);
}

auto isZero(const Vec3 &value) noexcept -> bool {
  return value[0] == 0.0F && value[1] == 0.0F && value[2] == 0.0F;
}

// The interval of one slab (one axis): false when the ray misses it for good. An axis with a zero
// direction component does not constrain the parameter when the origin is inside the slab.
struct ParamRange {
  double enter;
  double exit;
};

auto clipSlab(double origin, double direction, double low, double high, ParamRange &range) noexcept
    -> bool {
  if (direction == 0.0) {
    return origin >= low && origin <= high;
  }
  double first = (low - origin) / direction;
  double second = (high - origin) / direction;
  if (first > second) {
    std::swap(first, second);
  }
  if (!(first <= second)) {
    return false; // NaN
  }
  range.enter = first > range.enter ? first : range.enter;
  range.exit = second < range.exit ? second : range.exit;
  return true;
}

// The interval `[enter, exit]` rounded to float. An empty or NaN interval, or one that starts
// beyond the largest float, is a miss; an exit beyond the largest float is infinity (the ray
// has no end that a float can name).
auto finishInterval(double enter, double exit) noexcept -> std::optional<RayInterval> {
  if (!(enter <= exit) || !(enter <= float_max)) {
    return std::nullopt;
  }
  return RayInterval{static_cast<float>(enter), exit <= float_max
                                                    ? static_cast<float>(exit)
                                                    : std::numeric_limits<float>::infinity()};
}

auto toVec3(const Vec3d &value) noexcept -> Vec3 {
  return {static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2])};
}

// The sum of the first three columns applied to `vector`, in the order of `transformPoint`,
// optionally with the translation column.
auto applyColumns(const Mat4 &matrix, const Vec3d &vector, bool translate) noexcept -> Vec3d {
  Vec3d result{};
  for (std::size_t row = 0; row < 3; ++row) {
    double sum = (static_cast<double>(matrix[row]) * vector[0] +
                  static_cast<double>(matrix[4 + row]) * vector[1]) +
                 static_cast<double>(matrix[8 + row]) * vector[2];
    if (translate) {
      sum += static_cast<double>(matrix[12 + row]);
    }
    result[row] = sum;
  }
  return result;
}

} // namespace

namespace detail {

auto checkRay(const Ray &ray, const char *operation) -> Result<void> {
  if (!isFinite(ray.origin) || !isFinite(ray.direction)) {
    return std::unexpected(nonFinite(operation, "the origin or the direction is NaN or infinite"));
  }
  if (!std::isfinite(ray.t_min) || std::isnan(ray.t_max) ||
      ray.t_max == -std::numeric_limits<float>::infinity()) {
    return std::unexpected(nonFinite(operation, "t_min or t_max is not a number in range"));
  }
  if (isZero(ray.direction)) {
    return std::unexpected(degenerate(operation, "the direction is zero"));
  }
  if (ray.t_min < 0.0F) {
    return std::unexpected(degenerate(operation, "t_min is negative"));
  }
  if (ray.t_max < ray.t_min) {
    return std::unexpected(degenerate(operation, "t_max is below t_min"));
  }
  return {};
}

} // namespace detail

auto makeRay(const Ray &candidate) -> Result<Ray> {
  if (auto checked = detail::checkRay(candidate, "geometry::makeRay"); !checked) {
    return std::unexpected(checked.error());
  }
  return candidate;
}

auto normalizedRay(const Ray &ray) -> Result<Ray> {
  constexpr const char *operation = "geometry::normalizedRay";
  if (auto checked = detail::checkRay(ray, operation); !checked) {
    return std::unexpected(checked.error());
  }
  const Vec3d direction = detail::widen(ray.direction);
  const double norm = std::sqrt(detail::dotProduct(direction, direction));
  const double scaled_min = static_cast<double>(ray.t_min) * norm;
  const bool infinite_end = std::isinf(ray.t_max);
  const double scaled_max = infinite_end ? 0.0 : static_cast<double>(ray.t_max) * norm;
  if (!fitsFloat(scaled_min) || !fitsFloat(scaled_max)) {
    return std::unexpected(
        nonFinite(operation, "a scaled parameter bound does not fit in a float"));
  }
  return Ray{ray.origin,
             {static_cast<float>(direction[0] / norm), static_cast<float>(direction[1] / norm),
              static_cast<float>(direction[2] / norm)},
             static_cast<float>(scaled_min),
             infinite_end ? ray.t_max : static_cast<float>(scaled_max)};
}

auto transformRay(const Mat4 &matrix, const Ray &ray) -> Result<Ray> {
  constexpr const char *operation = "geometry::transformRay";
  if (!isFinite(matrix)) {
    return std::unexpected(nonFinite(operation, "a matrix element is NaN or infinite"));
  }
  if (!isAffine(matrix)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_matrix, operation,
                                             "the bottom row is not (0, 0, 0, 1)"));
  }
  const Vec3d origin = applyColumns(matrix, detail::widen(ray.origin), true);
  const Vec3d direction = applyColumns(matrix, detail::widen(ray.direction), false);
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (!fitsFloat(origin[axis]) || !fitsFloat(direction[axis])) {
      return std::unexpected(
          nonFinite(operation, "the ray is not finite or the result does not fit in a float"));
    }
  }
  const Vec3 new_direction = toVec3(direction);
  if (isZero(new_direction)) {
    return std::unexpected(degenerate(operation, "the transformed direction is zero"));
  }
  return Ray{toVec3(origin), new_direction, ray.t_min, ray.t_max};
}

auto rayAabb(const Ray &ray, const Aabb &box) noexcept -> std::optional<RayInterval> {
  ParamRange range{static_cast<double>(ray.t_min), static_cast<double>(ray.t_max)};
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (!clipSlab(static_cast<double>(ray.origin[axis]), static_cast<double>(ray.direction[axis]),
                  static_cast<double>(box.min[axis]), static_cast<double>(box.max[axis]), range)) {
      return std::nullopt;
    }
  }
  return finishInterval(range.enter, range.exit);
}

auto raySphere(const Ray &ray, const Sphere &sphere) noexcept -> std::optional<RayInterval> {
  const Vec3d direction = detail::widen(ray.direction);
  const double length_squared = detail::dotProduct(direction, direction);
  const auto radius = static_cast<double>(sphere.radius);
  if (!(length_squared > 0.0) || !(radius >= 0.0)) {
    return std::nullopt;
  }
  const Vec3d offset = detail::subtract(detail::widen(ray.origin), detail::widen(sphere.center));
  const double closest = -detail::dotProduct(offset, direction) / length_squared;
  const Vec3d perpendicular = {offset[0] + closest * direction[0],
                               offset[1] + closest * direction[1],
                               offset[2] + closest * direction[2]};
  const double remaining = radius * radius - detail::dotProduct(perpendicular, perpendicular);
  if (!(remaining >= 0.0)) {
    return std::nullopt;
  }
  const double half_chord = std::sqrt(remaining / length_squared);
  const double t_in = closest - half_chord;
  const double t_out = closest + half_chord;
  const double enter =
      t_in > static_cast<double>(ray.t_min) ? t_in : static_cast<double>(ray.t_min);
  const double exit =
      t_out < static_cast<double>(ray.t_max) ? t_out : static_cast<double>(ray.t_max);
  return finishInterval(enter, exit);
}

auto rayTriangle(const Ray &ray, const Triangle &triangle, const TriangleOptions &options) noexcept
    -> std::optional<TriangleHit> {
  return detail::intersectTriangle(ray, triangle, options);
}

} // namespace terreate::geometry
