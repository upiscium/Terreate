#include <terreate/rendering/transform.hpp>

#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>

#include <terreate/geometry/matrix_ops.hpp>

#include "make_error.hpp"

namespace terreate::rendering {
namespace {

// One rounding to float; false when the value does not fit (NaN or beyond the float range).
bool storeRounded(double value, float &out) {
  if (!(std::fabs(value) <= static_cast<double>(std::numeric_limits<float>::max()))) {
    return false;
  }
  out = static_cast<float>(value);
  return true;
}

} // namespace

auto validate(const Transform &transform) -> Result<void> {
  constexpr const char *operation = "rendering::validate(Transform)";
  if (!geometry::isFinite(transform.translation)) {
    return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                             "the translation is NaN or infinite"));
  }
  for (const float component : transform.rotation) {
    if (!geometry::isFinite(component)) {
      return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                               "the rotation is NaN or infinite"));
    }
  }
  if (!geometry::isFinite(transform.scale)) {
    return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                             "the scale is NaN or infinite"));
  }
  // Finite floats: the binary64 sum of four squares cannot overflow.
  double sum = 0.0;
  for (const float component : transform.rotation) {
    sum += static_cast<double>(component) * static_cast<double>(component);
  }
  if (!(std::fabs(std::sqrt(sum) - 1.0) <= quaternion_length_tolerance)) {
    return std::unexpected(detail::makeError(RenderingError::invalid_rotation, operation,
                                             "the rotation quaternion is not within 1e-3 of unit "
                                             "length"));
  }
  return {};
}

auto toMatrix(const Transform &transform) noexcept -> Mat4 {
  const auto x = static_cast<double>(transform.rotation[0]);
  const auto y = static_cast<double>(transform.rotation[1]);
  const auto z = static_cast<double>(transform.rotation[2]);
  const auto w = static_cast<double>(transform.rotation[3]);
  const double s = ((x * x + y * y) + z * z) + w * w;

  const double xx = x * x;
  const double yy = y * y;
  const double zz = z * z;
  const double xy = x * y;
  const double xz = x * z;
  const double yz = y * z;
  const double xw = x * w;
  const double yw = y * w;
  const double zw = z * w;

  // R(row, column).
  const double r00 = 1.0 - 2.0 * (yy + zz) / s;
  const double r01 = 2.0 * (xy - zw) / s;
  const double r02 = 2.0 * (xz + yw) / s;
  const double r10 = 2.0 * (xy + zw) / s;
  const double r11 = 1.0 - 2.0 * (xx + zz) / s;
  const double r12 = 2.0 * (yz - xw) / s;
  const double r20 = 2.0 * (xz - yw) / s;
  const double r21 = 2.0 * (yz + xw) / s;
  const double r22 = 1.0 - 2.0 * (xx + yy) / s;

  const auto sx = static_cast<double>(transform.scale[0]);
  const auto sy = static_cast<double>(transform.scale[1]);
  const auto sz = static_cast<double>(transform.scale[2]);

  Mat4 result{};
  result[0] = static_cast<float>(r00 * sx);
  result[1] = static_cast<float>(r10 * sx);
  result[2] = static_cast<float>(r20 * sx);
  result[3] = 0.0F;
  result[4] = static_cast<float>(r01 * sy);
  result[5] = static_cast<float>(r11 * sy);
  result[6] = static_cast<float>(r21 * sy);
  result[7] = 0.0F;
  result[8] = static_cast<float>(r02 * sz);
  result[9] = static_cast<float>(r12 * sz);
  result[10] = static_cast<float>(r22 * sz);
  result[11] = 0.0F;
  result[12] = transform.translation[0];
  result[13] = transform.translation[1];
  result[14] = transform.translation[2];
  result[15] = 1.0F;
  return result;
}

auto compose(const Transform &parent, const Transform &child) noexcept -> Mat4 {
  return geometry::multiply(toMatrix(parent), toMatrix(child));
}

auto normalMatrix(const Mat4 &model) -> Result<Mat3> {
  constexpr const char *operation = "rendering::normalMatrix";
  // a(row, column) of the upper-left 3x3.
  const auto a = [&model](std::size_t row, std::size_t column) {
    return static_cast<double>(model[column * 4 + row]);
  };
  double scale = 0.0;
  for (std::size_t column = 0; column < 3; ++column) {
    for (std::size_t row = 0; row < 3; ++row) {
      const double value = a(row, column);
      if (!std::isfinite(value)) {
        return std::unexpected(detail::makeError(RenderingError::non_finite_input, operation,
                                                 "a matrix element is NaN or infinite"));
      }
      scale = std::fmax(scale, std::fabs(value));
    }
  }

  // Cofactors C(row, column) = (-1)^(row + column) * minor(row, column).
  const double c00 = a(1, 1) * a(2, 2) - a(1, 2) * a(2, 1);
  const double c01 = a(1, 2) * a(2, 0) - a(1, 0) * a(2, 2);
  const double c02 = a(1, 0) * a(2, 1) - a(1, 1) * a(2, 0);
  const double c10 = a(0, 2) * a(2, 1) - a(0, 1) * a(2, 2);
  const double c11 = a(0, 0) * a(2, 2) - a(0, 2) * a(2, 0);
  const double c12 = a(0, 1) * a(2, 0) - a(0, 0) * a(2, 1);
  const double c20 = a(0, 1) * a(1, 2) - a(0, 2) * a(1, 1);
  const double c21 = a(0, 2) * a(1, 0) - a(0, 0) * a(1, 2);
  const double c22 = a(0, 0) * a(1, 1) - a(0, 1) * a(1, 0);
  const double determinant = (a(0, 0) * c00 + a(0, 1) * c01) + a(0, 2) * c02;

  if (scale == 0.0 ||
      !(std::fabs(determinant) > geometry::singular_pivot_tolerance * scale * scale * scale)) {
    return std::unexpected(detail::makeError(RenderingError::singular_matrix, operation,
                                             "the upper-left 3x3 is singular"));
  }

  // The inverse transpose is the cofactor matrix over the determinant: N(row, column) = C / det.
  const double cofactors[9] = {c00, c10, c20, c01, c11, c21, c02, c12, c22}; // column-major
  Mat3 result{};
  for (std::size_t index = 0; index < 9; ++index) {
    if (!storeRounded(cofactors[index] / determinant, result[index])) {
      return std::unexpected(detail::makeError(RenderingError::singular_matrix, operation,
                                               "an element of the normal matrix does not fit in "
                                               "a float"));
    }
  }
  return result;
}

} // namespace terreate::rendering

namespace terreate::rendering {

auto transformVector(const Mat3 &matrix, const Vec3 &vector) noexcept -> Vec3 {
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
