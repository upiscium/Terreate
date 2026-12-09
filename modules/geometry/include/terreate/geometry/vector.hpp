#ifndef TERREATE_GEOMETRY_VECTOR_HPP
#define TERREATE_GEOMETRY_VECTOR_HPP

#include <array>
#include <cmath>

#include <terreate/core/result.hpp>
#include <terreate/geometry/geometry_error.hpp>

/// CPU-only geometry math for bounds, culling and picking (#326, #327). The conventions of the
/// whole component (handedness, clip space, matrix layout, numerics, conservative semantics) are
/// fixed in docs/architecture/geometry.md. Nothing in this namespace refers to Asset, Vulkan,
/// Graphics or any GPU handle, and nothing starts a thread or keeps global state.
///
/// Numerics rule of every function of this component: values are binary32 (`float`); a sum or a
/// difference of products is accumulated in binary64 in a FIXED order and rounded to `float`
/// exactly once; only `+ - * /` and `sqrt` are used. A product of two floats is exact in
/// binary64, so a compiler that contracts `a * b + c` into a fused multiply-add cannot change a
/// result of the header-only functions either.
///
/// These functions never validate (a hot path stays free of branches that a caller has
/// already settled): NaN and infinity propagate as the IEEE 754 arithmetic says. `normalize` is
/// the one exception, because a direction without a length has no result to propagate.
namespace terreate::geometry {

/// A point, a direction or a vector in three dimensions. Plain data: `x`, `y`, `z` in elements 0,
/// 1, 2.
using Vec3 = std::array<float, 3>;

/// True when `value` is neither NaN nor infinite.
[[nodiscard]] constexpr auto isFinite(float value) noexcept -> bool { return std::isfinite(value); }

/// True when all three components are finite.
[[nodiscard]] constexpr auto isFinite(const Vec3 &value) noexcept -> bool {
  return isFinite(value[0]) && isFinite(value[1]) && isFinite(value[2]);
}

/// The dot product. Accumulated as `(l0*r0 + l1*r1) + l2*r2` in binary64 and rounded once.
[[nodiscard]] constexpr auto dot(const Vec3 &lhs, const Vec3 &rhs) noexcept -> float {
  const double sum = (static_cast<double>(lhs[0]) * static_cast<double>(rhs[0]) +
                      static_cast<double>(lhs[1]) * static_cast<double>(rhs[1])) +
                     static_cast<double>(lhs[2]) * static_cast<double>(rhs[2]);
  return static_cast<float>(sum);
}

/// The cross product `lhs x rhs` in a right-handed space: `cross({1,0,0}, {0,1,0}) == {0,0,1}`.
/// Each component is a difference of two products, formed in binary64 and rounded once.
[[nodiscard]] constexpr auto cross(const Vec3 &lhs, const Vec3 &rhs) noexcept -> Vec3 {
  const auto x = static_cast<double>(lhs[1]) * static_cast<double>(rhs[2]) -
                 static_cast<double>(lhs[2]) * static_cast<double>(rhs[1]);
  const auto y = static_cast<double>(lhs[2]) * static_cast<double>(rhs[0]) -
                 static_cast<double>(lhs[0]) * static_cast<double>(rhs[2]);
  const auto z = static_cast<double>(lhs[0]) * static_cast<double>(rhs[1]) -
                 static_cast<double>(lhs[1]) * static_cast<double>(rhs[0]);
  return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
}

/// The component-wise sum `lhs + rhs` (one rounding per component).
[[nodiscard]] constexpr auto add(const Vec3 &lhs, const Vec3 &rhs) noexcept -> Vec3 {
  return {lhs[0] + rhs[0], lhs[1] + rhs[1], lhs[2] + rhs[2]};
}

/// The component-wise difference `lhs - rhs` (one rounding per component).
[[nodiscard]] constexpr auto sub(const Vec3 &lhs, const Vec3 &rhs) noexcept -> Vec3 {
  return {lhs[0] - rhs[0], lhs[1] - rhs[1], lhs[2] - rhs[2]};
}

/// The vector multiplied by a scalar (one rounding per component).
[[nodiscard]] constexpr auto scale(const Vec3 &vector, float factor) noexcept -> Vec3 {
  return {vector[0] * factor, vector[1] * factor, vector[2] * factor};
}

/// The Euclidean length: the square root of the binary64 sum of squares, rounded once to `float`.
/// A length above the largest `float` is infinity (the result type cannot hold it); `normalize`
/// does not have that limit.
[[nodiscard]] auto length(const Vec3 &vector) noexcept -> float;

/// The vector divided by its length, computed in binary64 and rounded once per component.
///
/// Errors (`GeometryError`): `non_finite_input` when a component is NaN or infinite;
/// `zero_length_vector` when all components are zero. A tiny non-zero vector (down to the smallest
/// subnormal `float`) and a huge one (up to the largest `float`) normalize without overflow.
[[nodiscard]] auto normalize(const Vec3 &vector) -> Result<Vec3>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_VECTOR_HPP
