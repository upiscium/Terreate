#ifndef TERREATE_GEOMETRY_MATRIX_OPS_HPP
#define TERREATE_GEOMETRY_MATRIX_OPS_HPP

#include <terreate/core/result.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/matrix.hpp>

namespace terreate::geometry {

/// The largest allowed deviation of the bottom row of a matrix from `(0, 0, 0, 1)` for the
/// functions that require an AFFINE matrix (`transformAabb`, `transformSphere`, `transformObb`,
/// `invertAffine`): each of elements 3, 7 and 11 must satisfy `|m| <= affine_row_tolerance` and
/// element 15 must satisfy `|m - 1| <= affine_row_tolerance`. A matrix built by `multiply` of
/// affine matrices has exactly `(0, 0, 0, 1)`; the tolerance only absorbs a matrix that went
/// through other arithmetic. A deviation inside the tolerance is IGNORED (the bottom row is taken
/// as `(0, 0, 0, 1)`); a projection matrix is far outside it.
inline constexpr float affine_row_tolerance = 1.0e-6F;

/// The relative pivot threshold of `invert` (and, cubed, of the determinant test of
/// `invertAffine`): a matrix whose pivot magnitude is at most `singular_pivot_tolerance` times the
/// largest absolute element of the input is reported singular. See `invert` for the exact rule.
inline constexpr double singular_pivot_tolerance = 1.0e-12;

/// True when the bottom row of `matrix` is `(0, 0, 0, 1)` within `affine_row_tolerance`.
/// A NaN element gives false.
[[nodiscard]] constexpr auto isAffine(const Mat4 &matrix) noexcept -> bool {
  const auto tolerance = static_cast<double>(affine_row_tolerance);
  const auto within = [tolerance](float value, double target) {
    const double difference = static_cast<double>(value) - target;
    return difference <= tolerance && -difference <= tolerance;
  };
  return within(matrix[3], 0.0) && within(matrix[7], 0.0) && within(matrix[11], 0.0) &&
         within(matrix[15], 1.0);
}

/// The transpose: `result[column * 4 + row] == matrix[row * 4 + column]`. Exact.
[[nodiscard]] constexpr auto transpose(const Mat4 &matrix) noexcept -> Mat4 {
  Mat4 result{};
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      result[column * 4 + row] = matrix[row * 4 + column];
    }
  }
  return result;
}

/// The inverse of a general 4x4 matrix, `result * matrix == identity` up to rounding.
///
/// Method: Gauss-Jordan elimination of `[matrix | identity]` in binary64 with partial pivoting,
/// in a FIXED order. For column `c = 0, 1, 2, 3`: the pivot row is the first row `r >= c` whose
/// `|a[r][c]|` is largest (the first of equal magnitudes); the rows are swapped; the pivot row is
/// divided by the pivot; then, for every other row in increasing order, the pivot row multiplied
/// by that row's entry in column `c` is subtracted. Only `+ - * /` are used and the matrix is
/// rounded to `float` once at the end.
///
/// Singularity rule (exact): let `scale` be the largest absolute element of the input. The matrix
/// is singular when `scale == 0` or, for some column, the pivot magnitude is at most
/// `singular_pivot_tolerance * scale` (1e-12). The threshold is relative to the whole matrix, so
/// a translation of any size does not make a small uniform scale look singular until the scale is
/// 1e-12 of the translation. A matrix that is only near singular in `float` (a condition number up
/// to about 1e12) is INVERTED, and its result carries the error of that condition number:
/// accuracy is roughly `1e-7 + cond * 1e-16` relative to the inverse's largest element, so for a
/// well-conditioned matrix (a model, view or projection matrix; condition below 1e3) the result
/// satisfies `|matrix * inverse - identity| < 1e-5` per element.
///
/// Errors (`GeometryError`): `non_finite_input` for a NaN or infinite element; `singular_matrix`
/// for the rule above, and when an element of the inverse does not fit in a `float`.
[[nodiscard]] auto invert(const Mat4 &matrix) -> Result<Mat4>;

/// The inverse of an AFFINE matrix: the 3x3 linear part by the adjugate divided by the
/// determinant, and the translation `-inverse(linear) * translation`, in binary64 with one
/// rounding to `float`. The result has the exact bottom row `(0, 0, 0, 1)`. Faster than `invert`
/// and agrees with it within `float` rounding on affine matrices.
///
/// Singularity rule (exact): let `scale` be the largest absolute element of the linear part. The
/// matrix is singular when `|determinant| <= singular_pivot_tolerance * scale^3` (also when
/// `scale == 0`).
///
/// Errors: `non_finite_input`; `invalid_matrix` when the bottom row is not `(0, 0, 0, 1)` within
/// `affine_row_tolerance` (a projection matrix needs `invert`); `singular_matrix` for the rule
/// above and when an element does not fit in a `float`.
[[nodiscard]] auto invertAffine(const Mat4 &matrix) -> Result<Mat4>;

} // namespace terreate::geometry

#endif // TERREATE_GEOMETRY_MATRIX_OPS_HPP
