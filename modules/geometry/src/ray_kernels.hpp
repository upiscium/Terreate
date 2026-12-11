#ifndef TERREATE_GEOMETRY_SRC_RAY_KERNELS_HPP
#define TERREATE_GEOMETRY_SRC_RAY_KERNELS_HPP

#include <array>
#include <cmath>
#include <limits>
#include <optional>

#include <terreate/core/result.hpp>
#include <terreate/geometry/ray.hpp>

namespace terreate::geometry::detail {

using Vec3d = std::array<double, 3>;

[[nodiscard]] inline auto widen(const Vec3 &value) noexcept -> Vec3d {
  return {static_cast<double>(value[0]), static_cast<double>(value[1]),
          static_cast<double>(value[2])};
}

[[nodiscard]] inline auto subtract(const Vec3d &lhs, const Vec3d &rhs) noexcept -> Vec3d {
  return {lhs[0] - rhs[0], lhs[1] - rhs[1], lhs[2] - rhs[2]};
}

[[nodiscard]] inline auto dotProduct(const Vec3d &lhs, const Vec3d &rhs) noexcept -> double {
  return (lhs[0] * rhs[0] + lhs[1] * rhs[1]) + lhs[2] * rhs[2];
}

[[nodiscard]] inline auto crossProduct(const Vec3d &lhs, const Vec3d &rhs) noexcept -> Vec3d {
  return {lhs[1] * rhs[2] - lhs[2] * rhs[1], lhs[2] * rhs[0] - lhs[0] * rhs[2],
          lhs[0] * rhs[1] - lhs[1] * rhs[0]};
}

/// The Moller-Trumbore test of `rayTriangle` (see its documentation). Shared with the mesh
/// queries so that both give the same bits.
[[nodiscard]] inline auto intersectTriangle(const Ray &ray, const Triangle &triangle,
                                            const TriangleOptions &options) noexcept
    -> std::optional<TriangleHit> {
  const Vec3d origin = widen(ray.origin);
  const Vec3d direction = widen(ray.direction);
  const Vec3d vertex0 = widen(triangle.v0);
  const Vec3d edge1 = subtract(widen(triangle.v1), vertex0);
  const Vec3d edge2 = subtract(widen(triangle.v2), vertex0);
  const Vec3d pvec = crossProduct(direction, edge2);
  const double det = dotProduct(edge1, pvec);
  if (!(std::fabs(det) > options.epsilon) || !std::isfinite(det)) {
    return std::nullopt;
  }
  const bool front = det > 0.0;
  if ((options.cull == CullMode::back && !front) || (options.cull == CullMode::front && front)) {
    return std::nullopt;
  }
  // Work with the numerators scaled by the sign of det, so that the comparisons are against
  // |det| (the barycentric coordinates are numerator / |det|).
  const double sign = front ? 1.0 : -1.0;
  const double abs_det = std::fabs(det);
  const Vec3d tvec = subtract(origin, vertex0);
  const double u_num = dotProduct(tvec, pvec) * sign;
  if (!(u_num >= 0.0)) {
    return std::nullopt;
  }
  const Vec3d qvec = crossProduct(tvec, edge1);
  const double v_num = dotProduct(direction, qvec) * sign;
  if (!(v_num >= 0.0) || !(u_num + v_num <= abs_det)) {
    return std::nullopt;
  }
  const double t = (dotProduct(edge2, qvec) * sign) / abs_det;
  constexpr double float_max = static_cast<double>(std::numeric_limits<float>::max());
  if (!(t >= static_cast<double>(ray.t_min) && t <= static_cast<double>(ray.t_max) &&
        t <= float_max)) {
    return std::nullopt;
  }
  return TriangleHit{static_cast<float>(t), static_cast<float>(u_num / abs_det),
                     static_cast<float>(v_num / abs_det), front};
}

/// The validation of a ray that `makeRay` documents, with the error's operation name.
[[nodiscard]] auto checkRay(const Ray &ray, const char *operation) -> Result<void>;

} // namespace terreate::geometry::detail

#endif // TERREATE_GEOMETRY_SRC_RAY_KERNELS_HPP
