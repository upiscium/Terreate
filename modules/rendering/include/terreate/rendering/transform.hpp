#ifndef TERREATE_RENDERING_TRANSFORM_HPP
#define TERREATE_RENDERING_TRANSFORM_HPP

#include <array>

#include <terreate/core/result.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/rendering_error.hpp>

namespace terreate::rendering {

// The vector and matrix types are Geometry's; Rendering does not redefine them.
using geometry::Mat4;
using geometry::Vec3;

/// A rotation quaternion `(x, y, z, w)`, the identity being `(0, 0, 0, 1)`: the layout of glTF
/// and of Asset's `TrsTransform::rotation`.
using Quat = std::array<float, 4>;

/// A 3x3 matrix of `float` in COLUMN-MAJOR order: element `m[column * 3 + row]`. Used for the
/// normal matrix. It is NOT padded: a std140 `mat3` has a 16-byte stride per column, so copy the
/// three columns into a `vec4` each (or use `Mat4`) when uploading it.
using Mat3 = std::array<float, 9>;

/// The largest allowed deviation of the length of a rotation quaternion from 1 (`validate`):
/// `| |q| - 1 | <= quaternion_length_tolerance`. It is the tolerance of Asset's model validation,
/// so every transform that Asset accepts is accepted here. It is also the largest error that
/// `toMatrix` removes for you: `toMatrix` divides by `|q|^2`, so a quaternion inside the
/// tolerance still gives an orthonormal rotation matrix (up to `float` rounding).
inline constexpr double quaternion_length_tolerance = 1.0e-3;

/// A translation-rotation-scale transform. The matrix is `T * R * S` (scale first, then rotate,
/// then translate): the semantics of glTF and of Asset's `TrsTransform`, so a value converts
/// member by member. Plain data; the default member values are the identity. Its invariants are
/// checked by `validate`, never by a constructor.
struct Transform {
  /// The translation (x, y, z).
  Vec3 translation{0.0F, 0.0F, 0.0F};
  /// The rotation as a quaternion (x, y, z, w); in a valid transform its length is within
  /// `quaternion_length_tolerance` of 1.
  Quat rotation{0.0F, 0.0F, 0.0F, 1.0F};
  /// The scale (x, y, z). Zero and negative values are valid values (a negative scale mirrors:
  /// the winding of front faces flips); a zero scale gives a singular matrix.
  Vec3 scale{1.0F, 1.0F, 1.0F};

  /// Transforms are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const Transform &, const Transform &) = default;
};

/// Checks the invariants of a `Transform`, returning the first violation: `non_finite_input` for
/// a NaN or infinite component of the translation, rotation or scale; `invalid_rotation` when
/// `| |rotation| - 1 | > quaternion_length_tolerance` (the length is a binary64 `sqrt` of the sum
/// of squares; the zero quaternion is invalid). Call it once, when a transform is built or read
/// from outside; `toMatrix` does not validate.
[[nodiscard]] auto validate(const Transform &transform) -> Result<void>;

/// The model matrix `T * R * S` of a transform, as a column-major `Mat4` (the translation in
/// elements 12, 13 and 14, the bottom row exactly `(0, 0, 0, 1)`). HOT PATH: no validation.
///
/// The rotation part is built from the quaternion `q = (x, y, z, w)` with `s = x^2 + y^2 + z^2 +
/// w^2` as the matrix with the elements (row, column)
/// `R00 = 1 - 2(y^2 + z^2)/s`, `R01 = 2(xy - zw)/s`, `R02 = 2(xz + yw)/s`,
/// `R10 = 2(xy + zw)/s`, `R11 = 1 - 2(x^2 + z^2)/s`, `R12 = 2(yz - xw)/s`,
/// `R20 = 2(xz - yw)/s`, `R21 = 2(yz + xw)/s`, `R22 = 1 - 2(x^2 + y^2)/s`;
/// column `j` of the result is column `j` of `R` times `scale[j]`. Only `+ - * /` are used (no
/// `sqrt`, no libm function), in binary64 with the only rounding to `float` at the end, in the
/// order written, so the result is bit-reproducible. A zero or non-finite quaternion gives NaN
/// elements, as IEEE 754 says; validate first.
[[nodiscard]] auto toMatrix(const Transform &transform) noexcept -> Mat4;

/// The matrix `toMatrix(parent) * toMatrix(child)`: `child` is applied first, then `parent`.
/// The result is a `Mat4` and not a `Transform` on purpose: the product of two TRS transforms is
/// not a TRS in general (a non-uniform scale followed by a rotation shears). Rendering holds no
/// hierarchy; an application that has one multiplies the matrices of its own nodes. HOT PATH.
[[nodiscard]] auto compose(const Transform &parent, const Transform &child) noexcept -> Mat4;

/// The normal matrix of a model matrix: the INVERSE TRANSPOSE of its upper-left 3x3 (the matrix
/// that keeps a normal perpendicular to the surface under a non-uniform scale). The translation
/// and the bottom row are ignored. The result is NOT normalised for scale (a transformed normal
/// must be normalised afterwards, as in the usual shader `normalize(N * n)`), and a mirroring
/// matrix gives a mirroring normal matrix (it is not corrected for handedness).
///
/// Computed as the cofactor matrix divided by the determinant in binary64, rounded once.
/// Singularity rule (exact, the rule of `geometry::invertAffine`): with `scale` the largest
/// absolute element of the 3x3, the matrix is singular when `|determinant| <=
/// geometry::singular_pivot_tolerance * scale^3` (also when `scale == 0`).
///
/// Errors: `non_finite_input` for a NaN or infinite element of the 3x3; `singular_matrix` for the
/// rule above and when an element of the result does not fit in a `float`.
[[nodiscard]] auto normalMatrix(const Mat4 &model) -> Result<Mat3>;

/// Transforms a vector (a direction or a normal) by a 3x3 matrix: `v' = M * v`. Each component is
/// `((m0*x + m3*y) + m6*z)` and so on in binary64, rounded once. No translation, no
/// normalisation.
[[nodiscard]] constexpr auto transformVector(const Mat3 &matrix, const Vec3 &vector) noexcept
    -> Vec3 {
  const auto x = static_cast<double>(vector[0]);
  const auto y = static_cast<double>(vector[1]);
  const auto z = static_cast<double>(vector[2]);
  const double rx = (static_cast<double>(matrix[0]) * x + static_cast<double>(matrix[3]) * y) +
                    static_cast<double>(matrix[6]) * z;
  const double ry = (static_cast<double>(matrix[1]) * x + static_cast<double>(matrix[4]) * y) +
                    static_cast<double>(matrix[7]) * z;
  const double rz = (static_cast<double>(matrix[2]) * x + static_cast<double>(matrix[5]) * y) +
                    static_cast<double>(matrix[8]) * z;
  return {static_cast<float>(rx), static_cast<float>(ry), static_cast<float>(rz)};
}

} // namespace terreate::rendering

#endif // TERREATE_RENDERING_TRANSFORM_HPP
