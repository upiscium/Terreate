#include <terreate/geometry/matrix_ops.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <string>
#include <utility>

#include "make_error.hpp"

namespace terreate::geometry {
namespace {

using Row8 = std::array<double, 8>;

// Column-major element (row, column) of a matrix.
double element(const Mat4 &matrix, std::size_t row, std::size_t column) {
  return static_cast<double>(matrix[column * 4 + row]);
}

double largestAbsolute(const Mat4 &matrix, std::size_t rows, std::size_t columns) {
  double largest = 0.0;
  for (std::size_t column = 0; column < columns; ++column) {
    for (std::size_t row = 0; row < rows; ++row) {
      largest = std::fmax(largest, std::fabs(element(matrix, row, column)));
    }
  }
  return largest;
}

auto nonFinite(const char *operation) -> Error {
  return detail::makeError(GeometryError::non_finite_input, operation,
                           "a matrix element is NaN or infinite");
}

auto singular(const char *operation, const std::string &detail_text) -> Error {
  return detail::makeError(GeometryError::singular_matrix, operation, detail_text);
}

// One rounding to float; false when an element does not fit.
bool storeRounded(double value, float &out) {
  if (!(std::fabs(value) <= static_cast<double>(std::numeric_limits<float>::max()))) {
    return false; // NaN, or outside the float range (the conversion would be undefined)
  }
  out = static_cast<float>(value);
  return true;
}

} // namespace

auto invert(const Mat4 &matrix) -> Result<Mat4> {
  constexpr const char *operation = "geometry::invert";
  if (!isFinite(matrix)) {
    return std::unexpected(nonFinite(operation));
  }
  const double scale = largestAbsolute(matrix, 4, 4);
  if (scale == 0.0) {
    return std::unexpected(singular(operation, "the matrix is zero"));
  }
  const double threshold = singular_pivot_tolerance * scale;

  std::array<Row8, 4> rows{};
  for (std::size_t row = 0; row < 4; ++row) {
    for (std::size_t column = 0; column < 4; ++column) {
      rows[row][column] = element(matrix, row, column);
      rows[row][4 + column] = row == column ? 1.0 : 0.0;
    }
  }

  for (std::size_t column = 0; column < 4; ++column) {
    std::size_t pivot_row = column;
    for (std::size_t row = column + 1; row < 4; ++row) {
      if (std::fabs(rows[row][column]) > std::fabs(rows[pivot_row][column])) {
        pivot_row = row;
      }
    }
    const double pivot = rows[pivot_row][column];
    if (std::fabs(pivot) <= threshold) {
      return std::unexpected(singular(operation, "a pivot is below the relative threshold"));
    }
    std::swap(rows[pivot_row], rows[column]);
    for (std::size_t k = 0; k < 8; ++k) {
      rows[column][k] /= pivot;
    }
    for (std::size_t row = 0; row < 4; ++row) {
      if (row == column) {
        continue;
      }
      const double factor = rows[row][column];
      for (std::size_t k = 0; k < 8; ++k) {
        rows[row][k] -= factor * rows[column][k];
      }
    }
  }

  Mat4 result{};
  for (std::size_t column = 0; column < 4; ++column) {
    for (std::size_t row = 0; row < 4; ++row) {
      if (!storeRounded(rows[row][4 + column], result[column * 4 + row])) {
        return std::unexpected(singular(operation, "an element of the inverse does not fit"));
      }
    }
  }
  return result;
}

auto invertAffine(const Mat4 &matrix) -> Result<Mat4> {
  constexpr const char *operation = "geometry::invertAffine";
  if (!isFinite(matrix)) {
    return std::unexpected(nonFinite(operation));
  }
  if (!isAffine(matrix)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_matrix, operation,
                                             "the bottom row is not (0, 0, 0, 1)"));
  }
  const double l00 = element(matrix, 0, 0);
  const double l01 = element(matrix, 0, 1);
  const double l02 = element(matrix, 0, 2);
  const double l10 = element(matrix, 1, 0);
  const double l11 = element(matrix, 1, 1);
  const double l12 = element(matrix, 1, 2);
  const double l20 = element(matrix, 2, 0);
  const double l21 = element(matrix, 2, 1);
  const double l22 = element(matrix, 2, 2);

  const double c00 = l11 * l22 - l12 * l21;
  const double c01 = l12 * l20 - l10 * l22;
  const double c02 = l10 * l21 - l11 * l20;
  const double determinant = (l00 * c00 + l01 * c01) + l02 * c02;
  const double scale = largestAbsolute(matrix, 3, 3);
  if (std::fabs(determinant) <= singular_pivot_tolerance * ((scale * scale) * scale) ||
      scale == 0.0) {
    return std::unexpected(singular(operation, "the determinant is below the relative threshold"));
  }

  // The inverse of the linear part: the transposed cofactor matrix over the determinant.
  const std::array<std::array<double, 3>, 3> inverse{{
      {c00 / determinant, (l02 * l21 - l01 * l22) / determinant,
       (l01 * l12 - l02 * l11) / determinant},
      {c01 / determinant, (l00 * l22 - l02 * l20) / determinant,
       (l02 * l10 - l00 * l12) / determinant},
      {c02 / determinant, (l01 * l20 - l00 * l21) / determinant,
       (l00 * l11 - l01 * l10) / determinant},
  }};
  const double tx = element(matrix, 0, 3);
  const double ty = element(matrix, 1, 3);
  const double tz = element(matrix, 2, 3);

  Mat4 result = identity();
  for (std::size_t row = 0; row < 3; ++row) {
    for (std::size_t column = 0; column < 3; ++column) {
      if (!storeRounded(inverse[row][column], result[column * 4 + row])) {
        return std::unexpected(singular(operation, "an element of the inverse does not fit"));
      }
    }
    const double moved = (inverse[row][0] * tx + inverse[row][1] * ty) + inverse[row][2] * tz;
    if (!storeRounded(0.0 - moved, result[12 + row])) {
      return std::unexpected(singular(operation, "the translation of the inverse does not fit"));
    }
  }
  return result;
}

} // namespace terreate::geometry
