#include <terreate/geometry/bounds.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <string>
#include <variant>

#include "directed_rounding.hpp"
#include "make_error.hpp"

namespace terreate::geometry {
namespace {

using Vec3d = std::array<double, 3>;

constexpr const char *axis_names[3] = {"x", "y", "z"};

Vec3d widen(const Vec3 &value) {
  return {static_cast<double>(value[0]), static_cast<double>(value[1]),
          static_cast<double>(value[2])};
}

double length3(const Vec3d &value) {
  return std::sqrt((value[0] * value[0] + value[1] * value[1]) + value[2] * value[2]);
}

double distance(const Vec3d &lhs, const Vec3d &rhs) {
  return length3({lhs[0] - rhs[0], lhs[1] - rhs[1], lhs[2] - rhs[2]});
}

// Element (row, column) of a column-major matrix.
double element(const Mat4 &matrix, std::size_t row, std::size_t column) {
  return static_cast<double>(matrix[column * 4 + row]);
}

// The point transformed by the affine part, in binary64, in the order of `transformPoint`.
Vec3d transformPointDouble(const Mat4 &matrix, const Vec3d &point) {
  Vec3d result{};
  for (std::size_t row = 0; row < 3; ++row) {
    result[row] = ((element(matrix, row, 0) * point[0] + element(matrix, row, 1) * point[1]) +
                   element(matrix, row, 2) * point[2]) +
                  element(matrix, row, 3);
  }
  return result;
}

auto nonFinite(const char *operation, const char *what) -> Error {
  return detail::makeError(GeometryError::non_finite_input, operation, what);
}

// The checks every affine-matrix function shares.
auto checkAffine(const Mat4 &matrix, const char *operation) -> Result<void> {
  if (!isFinite(matrix)) {
    return std::unexpected(nonFinite(operation, "a matrix element is NaN or infinite"));
  }
  if (!isAffine(matrix)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_matrix, operation,
                                             "the bottom row is not (0, 0, 0, 1)"));
  }
  return {};
}

// A running minimum and maximum of finite positions.
class BoundsAccumulator {
public:
  // False when the position has a NaN or infinite component.
  bool add(std::span<const float> position) {
    for (std::size_t axis = 0; axis < 3; ++axis) {
      if (!std::isfinite(position[axis])) {
        return false;
      }
    }
    for (std::size_t axis = 0; axis < 3; ++axis) {
      min_[axis] = std::min(min_[axis], position[axis]);
      max_[axis] = std::max(max_[axis], position[axis]);
    }
    return true;
  }

  [[nodiscard]] Aabb result() const { return {min_, max_}; }

private:
  Vec3 min_{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::infinity()};
  Vec3 max_{-std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity()};
};

auto checkLayout(std::span<const float> positions, std::size_t stride_floats, const char *operation)
    -> Result<void> {
  if (stride_floats < 3) {
    return std::unexpected(detail::makeError(GeometryError::invalid_option, operation,
                                             "the stride is below 3 floats"));
  }
  if (positions.size() % stride_floats != 0) {
    return std::unexpected(detail::makeError(GeometryError::invalid_option, operation,
                                             "the position count is not a multiple of the stride"));
  }
  return {};
}

template <typename Index>
auto indexedBounds(std::span<const float> positions, std::size_t stride_floats,
                   std::span<const Index> indices, std::size_t first, std::size_t count)
    -> Result<Aabb> {
  constexpr const char *operation = "geometry::computeAabb";
  if (first > indices.size() || count > indices.size() - first) {
    return std::unexpected(detail::makeError(GeometryError::index_out_of_range, operation,
                                             "the index range is outside the index span"));
  }
  const std::size_t vertex_count = positions.size() / stride_floats;
  BoundsAccumulator bounds;
  for (const Index index : indices.subspan(first, count)) {
    const auto vertex = static_cast<std::size_t>(index);
    if (vertex >= vertex_count) {
      return std::unexpected(detail::makeError(GeometryError::index_out_of_range, operation,
                                               "index " + std::to_string(index) +
                                                   " is not below the vertex count " +
                                                   std::to_string(vertex_count)));
    }
    if (!bounds.add(positions.subspan(vertex * stride_floats, 3))) {
      return std::unexpected(nonFinite(operation, "a referenced position is NaN or infinite"));
    }
  }
  return bounds.result();
}

} // namespace

auto computeAabb(std::span<const float> positions, std::size_t stride_floats) -> Result<Aabb> {
  constexpr const char *operation = "geometry::computeAabb";
  if (auto layout = checkLayout(positions, stride_floats, operation); !layout) {
    return std::unexpected(layout.error());
  }
  if (positions.empty()) {
    return std::unexpected(
        detail::makeError(GeometryError::invalid_extent, operation, "there is no vertex"));
  }
  BoundsAccumulator bounds;
  for (std::size_t offset = 0; offset < positions.size(); offset += stride_floats) {
    if (!bounds.add(positions.subspan(offset, 3))) {
      return std::unexpected(nonFinite(operation, "a position is NaN or infinite"));
    }
  }
  return bounds.result();
}

auto computeAabb(std::span<const float> positions, std::size_t stride_floats,
                 const IndexSpan &indices, std::size_t first, std::size_t count) -> Result<Aabb> {
  constexpr const char *operation = "geometry::computeAabb";
  if (auto layout = checkLayout(positions, stride_floats, operation); !layout) {
    return std::unexpected(layout.error());
  }
  if (count == 0) {
    return std::unexpected(
        detail::makeError(GeometryError::invalid_extent, operation, "the index count is zero"));
  }
  return std::visit(
      [&](const auto &span) { return indexedBounds(positions, stride_floats, span, first, count); },
      indices);
}

auto merge(const Sphere &lhs, const Sphere &rhs) noexcept -> Sphere {
  const Vec3d first = widen(lhs.center);
  const Vec3d second = widen(rhs.center);
  const double first_radius = static_cast<double>(lhs.radius);
  const double second_radius = static_cast<double>(rhs.radius);
  const Vec3d delta{second[0] - first[0], second[1] - first[1], second[2] - first[2]};
  const double separation = length3(delta);
  if (separation + second_radius <= first_radius) {
    return lhs;
  }
  if (separation + first_radius <= second_radius) {
    return rhs;
  }
  // Neither contains the other, so separation > 0: the smallest sphere has the diameter
  // separation + r1 + r2 and its centre lies on the segment between the centres.
  const double radius = (separation + first_radius + second_radius) * 0.5;
  const double along = (radius - first_radius) / separation;
  const Vec3 center{static_cast<float>(first[0] + delta[0] * along),
                    static_cast<float>(first[1] + delta[1] * along),
                    static_cast<float>(first[2] + delta[2] * along)};
  // The radius is taken from the ROUNDED centre so that both inputs stay inside.
  const Vec3d rounded = widen(center);
  const double enclosing =
      std::fmax(distance(rounded, first) + first_radius, distance(rounded, second) + second_radius);
  return {center, detail::roundUp(enclosing)};
}

auto aabbToSphere(const Aabb &box) noexcept -> Sphere {
  const Vec3 center = aabbCenter(box);
  const Vec3d middle = widen(center);
  Vec3d reach{};
  for (std::size_t axis = 0; axis < 3; ++axis) {
    reach[axis] = std::fmax(static_cast<double>(box.max[axis]) - middle[axis],
                            middle[axis] - static_cast<double>(box.min[axis]));
  }
  return {center, detail::roundUp(length3(reach))};
}

auto sphereToAabb(const Sphere &sphere) noexcept -> Aabb {
  const auto radius = static_cast<double>(sphere.radius);
  Aabb box{};
  for (std::size_t axis = 0; axis < 3; ++axis) {
    const auto center = static_cast<double>(sphere.center[axis]);
    box.min[axis] = detail::roundDown(center - radius);
    box.max[axis] = detail::roundUp(center + radius);
  }
  return box;
}

auto obbToAabb(const Obb &box) noexcept -> Aabb {
  Aabb result{};
  for (std::size_t axis = 0; axis < 3; ++axis) {
    const double reach =
        (std::fabs(static_cast<double>(box.axes[0][axis]) *
                   static_cast<double>(box.half_extent[0])) +
         std::fabs(static_cast<double>(box.axes[1][axis]) *
                   static_cast<double>(box.half_extent[1]))) +
        std::fabs(static_cast<double>(box.axes[2][axis]) * static_cast<double>(box.half_extent[2]));
    const auto center = static_cast<double>(box.center[axis]);
    result.min[axis] = detail::roundDown(center - reach);
    result.max[axis] = detail::roundUp(center + reach);
  }
  return result;
}

auto transformAabb(const Mat4 &matrix, const Aabb &box) -> Result<Aabb> {
  constexpr const char *operation = "geometry::transformAabb";
  if (auto checked = validate(box); !checked) {
    return std::unexpected(checked.error());
  }
  if (auto checked = checkAffine(matrix, operation); !checked) {
    return std::unexpected(checked.error());
  }
  Aabb result{};
  for (std::size_t row = 0; row < 3; ++row) {
    std::array<double, 3> low{};
    std::array<double, 3> high{};
    for (std::size_t column = 0; column < 3; ++column) {
      const double at_min = element(matrix, row, column) * static_cast<double>(box.min[column]);
      const double at_max = element(matrix, row, column) * static_cast<double>(box.max[column]);
      low[column] = std::fmin(at_min, at_max);
      high[column] = std::fmax(at_min, at_max);
    }
    const double translation = element(matrix, row, 3);
    result.min[row] = detail::roundDown(((low[0] + low[1]) + low[2]) + translation);
    result.max[row] = detail::roundUp(((high[0] + high[1]) + high[2]) + translation);
  }
  if (!isFinite(result.min) || !isFinite(result.max)) {
    return std::unexpected(nonFinite(operation, "the transformed box does not fit in a float"));
  }
  return result;
}

auto transformSphere(const Mat4 &matrix, const Sphere &sphere) -> Result<Sphere> {
  constexpr const char *operation = "geometry::transformSphere";
  if (auto checked = validate(sphere); !checked) {
    return std::unexpected(checked.error());
  }
  if (auto checked = checkAffine(matrix, operation); !checked) {
    return std::unexpected(checked.error());
  }
  // Gershgorin bound of the largest eigenvalue of G = L^T L: max over rows of sum |G[i][j]|.
  double largest_row_sum = 0.0;
  for (std::size_t first = 0; first < 3; ++first) {
    double row_sum = 0.0;
    for (std::size_t second = 0; second < 3; ++second) {
      const double gram = (element(matrix, 0, first) * element(matrix, 0, second) +
                           element(matrix, 1, first) * element(matrix, 1, second)) +
                          element(matrix, 2, first) * element(matrix, 2, second);
      row_sum += std::fabs(gram);
    }
    largest_row_sum = std::fmax(largest_row_sum, row_sum);
  }
  const Vec3d exact_center = transformPointDouble(matrix, widen(sphere.center));
  const Vec3 center{static_cast<float>(exact_center[0]), static_cast<float>(exact_center[1]),
                    static_cast<float>(exact_center[2])};
  // The rounding of the centre is paid for by the radius.
  const double rounding = distance(widen(center), exact_center);
  const double radius = static_cast<double>(sphere.radius) * std::sqrt(largest_row_sum) + rounding;
  const Sphere result{center, detail::roundUp(radius)};
  if (!isFinite(result.center) || !isFinite(result.radius)) {
    return std::unexpected(nonFinite(operation, "the transformed sphere does not fit in a float"));
  }
  return result;
}

auto transformObb(const Mat4 &matrix, const Obb &box) -> Result<Obb> {
  constexpr const char *operation = "geometry::transformObb";
  if (!isFinite(box.center) || !isFinite(box.half_extent) || !isFinite(box.axes[0]) ||
      !isFinite(box.axes[1]) || !isFinite(box.axes[2])) {
    return std::unexpected(nonFinite(operation, "an input component is NaN or infinite"));
  }
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (box.half_extent[axis] < 0.0F) {
      return std::unexpected(detail::makeError(GeometryError::invalid_extent, operation,
                                               std::string("the half extent is negative on the ") +
                                                   axis_names[axis] + " axis"));
    }
  }
  if (auto checked = checkAffine(matrix, operation); !checked) {
    return std::unexpected(checked.error());
  }

  std::array<Vec3d, 3> columns{};
  std::array<double, 3> lengths{};
  for (std::size_t column = 0; column < 3; ++column) {
    columns[column] = {element(matrix, 0, column), element(matrix, 1, column),
                       element(matrix, 2, column)};
    lengths[column] = length3(columns[column]);
  }
  const double longest = std::fmax(std::fmax(lengths[0], lengths[1]), lengths[2]);
  if (longest == 0.0) {
    return std::unexpected(
        detail::makeError(GeometryError::invalid_matrix, operation, "the linear part is zero"));
  }
  for (std::size_t first = 0; first < 3; ++first) {
    if (longest - lengths[first] > similarity_tolerance * longest) {
      return std::unexpected(
          detail::makeError(GeometryError::invalid_matrix, operation, "the scale is not uniform"));
    }
    for (std::size_t second = first + 1; second < 3; ++second) {
      const double dot_product =
          (columns[first][0] * columns[second][0] + columns[first][1] * columns[second][1]) +
          columns[first][2] * columns[second][2];
      if (std::fabs(dot_product) > similarity_tolerance * lengths[first] * lengths[second]) {
        return std::unexpected(detail::makeError(GeometryError::invalid_matrix, operation,
                                                 "the columns are not perpendicular"));
      }
    }
  }

  Obb result{};
  const Vec3d exact_center = transformPointDouble(matrix, widen(box.center));
  for (std::size_t axis = 0; axis < 3; ++axis) {
    result.center[axis] = static_cast<float>(exact_center[axis]);
    result.half_extent[axis] =
        detail::roundUp(static_cast<double>(box.half_extent[axis]) * longest);
    // The image of the axis under the linear part, normalised in binary64.
    Vec3d image{};
    for (std::size_t row = 0; row < 3; ++row) {
      image[row] = (element(matrix, row, 0) * static_cast<double>(box.axes[axis][0]) +
                    element(matrix, row, 1) * static_cast<double>(box.axes[axis][1])) +
                   element(matrix, row, 2) * static_cast<double>(box.axes[axis][2]);
    }
    const double image_length = length3(image);
    if (image_length == 0.0) {
      return std::unexpected(detail::makeError(GeometryError::invalid_axes, operation,
                                               "an axis maps to the zero vector"));
    }
    for (std::size_t row = 0; row < 3; ++row) {
      result.axes[axis][row] = static_cast<float>(image[row] / image_length);
    }
  }
  if (!isFinite(result.center) || !isFinite(result.half_extent)) {
    return std::unexpected(nonFinite(operation, "the transformed box does not fit in a float"));
  }
  return result;
}

} // namespace terreate::geometry
