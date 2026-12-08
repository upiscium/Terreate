#ifndef TERREATE_ASSET_IBL_SAMPLING_HPP
#define TERREATE_ASSET_IBL_SAMPLING_HPP

// Private to the Asset library (not installed): the importance-sampling building blocks shared by
// the CPU image-based lighting code (#290): the split-sum BRDF LUT (ibl_brdf.cpp) and the
// specular prefilter that follows it. The formulas and conventions are documented in
// docs/architecture/asset.md, "Split-sum BRDF integration LUT".
//
// Determinism: every function uses binary64 + - * / sqrt floor and the series sinPi / cosPi of
// image_math.hpp, in a fixed order. No libm transcendental function is called. Asset is compiled
// with -ffp-contract=off. The only branches depend on comparisons of binary64 values (exact).

#include "image_math.hpp"

#include <array>
#include <cmath>
#include <cstdint>

namespace terreate::asset::detail {

using Vec3 = std::array<double, 3>;

inline double dot(const Vec3 &a, const Vec3 &b) noexcept {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline Vec3 cross(const Vec3 &a, const Vec3 &b) noexcept {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// v / |v|; the caller guarantees v is not the zero vector.
inline Vec3 normalize(const Vec3 &v) noexcept {
  const double length = std::sqrt(dot(v, v));
  return {v[0] / length, v[1] / length, v[2] / length};
}

// A point of the unit square, the sample of a 2D low-discrepancy set.
struct Point2 {
  double u1 = 0.0; // drives the azimuth phi
  double u2 = 0.0; // drives the polar angle
};

// Which point of a set of `count` points: 0 <= index < count.
struct SampleIndex {
  std::uint32_t index = 0;
  std::uint32_t count = 1;
};

// The radical inverse in base 2 (van der Corput) of `bits`: the 32 bits reversed, times 2^-32.
// Exact: the reversed word is an integer below 2^32 (exactly representable) and 2^-32 is a power
// of two, so the result is the exact binary fraction 0.b0 b1 ... b31 in [0, 1 - 2^-32].
inline double radicalInverseVdc(std::uint32_t bits) noexcept {
  bits = (bits << 16U) | (bits >> 16U);
  bits = ((bits & 0x55555555U) << 1U) | ((bits & 0xAAAAAAAAU) >> 1U);
  bits = ((bits & 0x33333333U) << 2U) | ((bits & 0xCCCCCCCCU) >> 2U);
  bits = ((bits & 0x0F0F0F0FU) << 4U) | ((bits & 0xF0F0F0F0U) >> 4U);
  bits = ((bits & 0x00FF00FFU) << 8U) | ((bits & 0xFF00FF00U) >> 8U);
  return static_cast<double>(bits) * (1.0 / 4294967296.0);
}

// (index >= count, as used by the specular prefilter with a sequence offset, wraps u1
// periodically.) The Hammersley point `index` of a set of `count` points: (index / count,
// radicalInverse(index)). The division is correctly rounded (index / count is below 1, so u1 in [0,
// 1)); u2 in [0, 1).
inline Point2 hammersley(const SampleIndex &sample) noexcept {
  return {static_cast<double>(sample.index) / static_cast<double>(sample.count),
          radicalInverseVdc(sample.index)};
}

// The GGX (Trowbridge-Reitz) half vector for the sample `xi` and `alpha = roughness^2`, in the
// TANGENT frame whose +z axis is the surface normal (the normal is (0, 0, 1)).
//   D(h)         = alpha^2 / (pi ((n.h)^2 (alpha^2 - 1) + 1)^2)
//   pdf(h)       = D(h) (n.h)
//   cos(theta)   = sqrt((1 - u2) / (1 + (alpha^2 - 1) u2))     (inverts the CDF of pdf in theta)
//   sin(theta)   = sqrt(1 - cos^2(theta))
//   phi          = 2 pi u1, so cos(phi) = cosPi(2 u1), sin(phi) = sinPi(2 u1)
//   h            = (sin(theta) cos(phi), sin(theta) sin(phi), cos(theta))
// For u2 in [0, 1) and alpha > 0 the denominator is (1 - u2) + alpha^2 u2 > 0 and cos(theta) > 0.
// The result is a unit vector within a few 1e-16 and has z > 0.
inline Vec3 importanceSampleGgxTangent(const Point2 &xi, double alpha) noexcept {
  const double a2 = alpha * alpha;
  const double cos_theta = std::sqrt((1.0 - xi.u2) / (1.0 + (a2 - 1.0) * xi.u2));
  const double sin_theta = std::sqrt(std::fmax(0.0, 1.0 - cos_theta * cos_theta));
  const double phi_turns = 2.0 * xi.u1; // phi = pi * phi_turns
  return {sin_theta * cosPi(phi_turns), sin_theta * sinPi(phi_turns), cos_theta};
}

// An orthonormal right-handed frame (tangent x bitangent = normal).
struct TangentFrame {
  Vec3 tangent{};
  Vec3 bitangent{};
  Vec3 normal{};
};

// The frame of the unit vector `n`, by a fixed rule: the helper axis is +x when |n.z| >= 0.999
// and +z otherwise (a comparison of binary64 values, exact); tangent = normalize(helper x n),
// bitangent = n x tangent. For n = (0, 0, 1) the tangent is (0, -1, 0) and the bitangent
// (1, 0, 0).
inline TangentFrame makeTangentFrame(const Vec3 &n) noexcept {
  const Vec3 helper = std::fabs(n[2]) < 0.999 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0};
  const Vec3 tangent = normalize(cross(helper, n));
  return {tangent, cross(n, tangent), n};
}

// v given in the tangent frame (x along tangent, y along bitangent, z along normal), in world
// space.
inline Vec3 tangentToWorld(const TangentFrame &frame, const Vec3 &v) noexcept {
  return {v[0] * frame.tangent[0] + v[1] * frame.bitangent[0] + v[2] * frame.normal[0],
          v[0] * frame.tangent[1] + v[1] * frame.bitangent[1] + v[2] * frame.normal[1],
          v[0] * frame.tangent[2] + v[1] * frame.bitangent[2] + v[2] * frame.normal[2]};
}

// importanceSampleGgxTangent expressed around the unit normal `n`.
inline Vec3 importanceSampleGgx(const Point2 &xi, double alpha, const Vec3 &n) noexcept {
  return tangentToWorld(makeTangentFrame(n), importanceSampleGgxTangent(xi, alpha));
}

} // namespace terreate::asset::detail

#endif // TERREATE_ASSET_IBL_SAMPLING_HPP
