#ifndef TERREATE_GEOMETRY_MATRIX_HPP
#define TERREATE_GEOMETRY_MATRIX_HPP

#include <array>
#include <cstddef>

#include <terreate/geometry/vector.hpp>

namespace terreate::geometry {

/// A 4x4 matrix of `float` in COLUMN-MAJOR order: element `m[column * 4 + row]`. This is the
/// layout of glTF (and of Asset's `MatrixTransform`), of GLSL `mat4` and of Vulkan push constants
/// and uniform buffers, so a matrix passes between them without a transpose.
///
/// Vectors are COLUMN vectors and a matrix acts from the left: `p' = M * p`, and the clip
/// coordinates of a model-space point are `clip = P * V * M * p`. The translation of an affine
/// matrix is in elements 12, 13 and 14; elements 3, 7 and 11 are the bottom row's x, y and z
/// (zero for an affine matrix) and element 15 is `w`.
using Mat4 = std::array<float, 16>;

/// The identity matrix.
[[nodiscard]] constexpr auto identity() noexcept -> Mat4 {
  return {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
          0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};
}

/// True when all sixteen elements are finite.
[[nodiscard]] constexpr auto isFinite(const Mat4 &value) noexcept -> bool {
  for (const float element : value) {
    if (!isFinite(element)) {
      return false;
    }
  }
  return true;
}

/// The matrix product `lhs * rhs`: the transform `rhs` is applied first, then `lhs`
/// (`multiply(a, b)` applied to `p` equals `a` applied to (`b` applied to `p`)). Every element is
/// a sum of four products, accumulated as `((l0*r0 + l1*r1) + l2*r2) + l3*r3` in binary64 and
/// rounded once.
[[nodiscard]] constexpr auto multiply(const Mat4 &lhs, const Mat4 &rhs) noexcept -> Mat4 {
  Mat4 result{};
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      const double sum =
          ((static_cast<double>(lhs[row]) * static_cast<double>(rhs[column * 4]) +
            static_cast<double>(lhs[4 + row]) * static_cast<double>(rhs[column * 4 + 1])) +
           static_cast<double>(lhs[8 + row]) * static_cast<double>(rhs[column * 4 + 2])) +
          static_cast<double>(lhs[12 + row]) * static_cast<double>(rhs[column * 4 + 3]);
      result[column * 4 + row] = static_cast<float>(sum);
    }
  }
  return result;
}

/// Transforms a POINT by the AFFINE part of a matrix: `w` is taken as 1 and the bottom row
/// (elements 3, 7, 11 and 15) is IGNORED, and there is no perspective divide. For an affine
/// matrix (model, view, a glTF node matrix) this is exact; for a projection matrix it is NOT the
/// clip-space result (a projection is applied by the culling and unproject functions of the later
/// parts, which read the rows they need). Each component is `((m0*x + m4*y) + m8*z) + m12` (and
/// the corresponding elements for y and z) in binary64, rounded once.
[[nodiscard]] constexpr auto transformPoint(const Mat4 &matrix, const Vec3 &point) noexcept
    -> Vec3 {
  const auto x = static_cast<double>(point[0]);
  const auto y = static_cast<double>(point[1]);
  const auto z = static_cast<double>(point[2]);
  const double rx = ((static_cast<double>(matrix[0]) * x + static_cast<double>(matrix[4]) * y) +
                     static_cast<double>(matrix[8]) * z) +
                    static_cast<double>(matrix[12]);
  const double ry = ((static_cast<double>(matrix[1]) * x + static_cast<double>(matrix[5]) * y) +
                     static_cast<double>(matrix[9]) * z) +
                    static_cast<double>(matrix[13]);
  const double rz = ((static_cast<double>(matrix[2]) * x + static_cast<double>(matrix[6]) * y) +
                     static_cast<double>(matrix[10]) * z) +
                    static_cast<double>(matrix[14]);
  return {static_cast<float>(rx), static_cast<float>(ry), static_cast<float>(rz)};
}

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_MATRIX_HPP
