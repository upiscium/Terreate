#include <terreate/geometry/frustum.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <utility>

#include "make_error.hpp"

namespace terreate::geometry {
namespace {

/// A row of the matrix, or a plane equation `(a, b, c, d)` before it is rounded to `float`.
using Row = std::array<double, 4>;

constexpr double float_max = static_cast<double>(std::numeric_limits<float>::max());

auto matrixRow(const Mat4 &matrix, std::size_t row) -> Row {
  return {static_cast<double>(matrix[row]), static_cast<double>(matrix[4 + row]),
          static_cast<double>(matrix[8 + row]), static_cast<double>(matrix[12 + row])};
}

auto plus(const Row &lhs, const Row &rhs) -> Row {
  return {lhs[0] + rhs[0], lhs[1] + rhs[1], lhs[2] + rhs[2], lhs[3] + rhs[3]};
}

auto minus(const Row &lhs, const Row &rhs) -> Row {
  return {lhs[0] - rhs[0], lhs[1] - rhs[1], lhs[2] - rhs[2], lhs[3] - rhs[3]};
}

auto normalLengthSquared(const Row &row) -> double {
  return (row[0] * row[0] + row[1] * row[1]) + row[2] * row[2];
}

auto fitsFloat(double value) -> bool { return std::fabs(value) <= float_max; }

auto validOption(DepthRange depth) -> bool {
  return depth == DepthRange::zero_to_one || depth == DepthRange::minus_one_to_one;
}

auto invalidDepth(const char *operation) -> Error {
  return detail::makeError(GeometryError::invalid_option, operation,
                           "FrustumOptions::depth is not a named DepthRange (it is required)");
}

auto degenerate(const char *operation, const char *detail_text) -> Error {
  return detail::makeError(GeometryError::degenerate_frustum, operation, detail_text);
}

/// The rounded plane of a plane equation; the operation names the error.
auto toPlane(const Row &raw, bool normalize, const char *operation) -> Result<Plane> {
  const double squared = normalLengthSquared(raw);
  if (squared == 0.0) {
    return std::unexpected(degenerate(operation, "a plane of the matrix has a zero normal"));
  }
  const double norm = normalize ? std::sqrt(squared) : 1.0;
  const Row scaled{raw[0] / norm, raw[1] / norm, raw[2] / norm, raw[3] / norm};
  if (!fitsFloat(scaled[0]) || !fitsFloat(scaled[1]) || !fitsFloat(scaled[2]) ||
      !fitsFloat(scaled[3])) {
    return std::unexpected(degenerate(operation, "a plane does not fit in a float"));
  }
  return Plane{
      {static_cast<float>(scaled[0]), static_cast<float>(scaled[1]), static_cast<float>(scaled[2])},
      static_cast<float>(scaled[3])};
}

/// The near-side and far-side plane equations of the table in `extractFrustum`.
struct DepthPlanes {
  Row near_side;
  Row far_side;
};

auto depthPlanes(const std::array<Row, 4> &rows, const FrustumOptions &options) -> DepthPlanes {
  const Row &r2 = rows[2];
  const Row &r3 = rows[3];
  DepthPlanes planes{};
  if (options.depth == DepthRange::zero_to_one) {
    planes = {r2, minus(r3, r2)};
  } else {
    planes = {plus(r3, r2), minus(r3, r2)};
  }
  if (options.reversed_z) {
    std::swap(planes.near_side, planes.far_side);
  }
  return planes;
}

/// Whether the far-side plane equation is the plane at infinity: its normal is negligible.
auto isInfiniteFar(const std::array<Row, 4> &rows, const Row &far_side) -> bool {
  const double scale =
      std::max(std::sqrt(normalLengthSquared(rows[3])), std::sqrt(normalLengthSquared(rows[2])));
  return std::sqrt(normalLengthSquared(far_side)) <= infinite_far_tolerance * scale;
}

} // namespace

auto extractFrustum(const Mat4 &view_proj, const FrustumOptions &options) -> Result<Frustum> {
  constexpr const char *operation = "geometry::extractFrustum";
  if (!validOption(options.depth)) {
    return std::unexpected(invalidDepth(operation));
  }
  if (!isFinite(view_proj)) {
    return std::unexpected(detail::makeError(GeometryError::non_finite_input, operation,
                                             "the matrix has a NaN or infinite element"));
  }
  const std::array<Row, 4> rows{matrixRow(view_proj, 0), matrixRow(view_proj, 1),
                                matrixRow(view_proj, 2), matrixRow(view_proj, 3)};
  const DepthPlanes depth = depthPlanes(rows, options);
  const std::array<Row, 5> equations{plus(rows[3], rows[0]), minus(rows[3], rows[0]),
                                     plus(rows[3], rows[1]), minus(rows[3], rows[1]),
                                     depth.near_side};
  Frustum frustum{};
  frustum.plane_count = static_cast<std::uint32_t>(frustum_plane_capacity);
  frustum.normalized = options.normalize_planes;
  for (std::size_t index = 0; index < equations.size(); ++index) {
    auto plane = toPlane(equations[index], options.normalize_planes, operation);
    if (!plane) {
      return std::unexpected(plane.error());
    }
    frustum.planes[index] = *plane;
  }
  const bool far_is_infinite = isInfiniteFar(rows, depth.far_side);
  if (far_is_infinite && depth.far_side[3] >= 0.0) {
    frustum.plane_count = static_cast<std::uint32_t>(frustum_plane_capacity - 1);
    return frustum;
  }
  // A far side with a tiny but non-zero normal and a negative offset (a finite far plane of a huge
  // far/near ratio, seen from far away from the origin) is an ordinary plane; only an exactly
  // zero normal with a negative offset excludes every point.
  auto far_plane = toPlane(depth.far_side, options.normalize_planes, operation);
  if (!far_plane) {
    return std::unexpected(far_plane.error());
  }
  frustum.planes[static_cast<std::size_t>(FrustumPlane::far_plane)] = *far_plane;
  return frustum;
}

auto frustumCorners(const Mat4 &inverse_view_proj, const FrustumOptions &options)
    -> Result<std::array<Vec3, 8>> {
  constexpr const char *operation = "geometry::frustumCorners";
  if (!validOption(options.depth)) {
    return std::unexpected(invalidDepth(operation));
  }
  if (!isFinite(inverse_view_proj)) {
    return std::unexpected(detail::makeError(GeometryError::non_finite_input, operation,
                                             "the matrix has a NaN or infinite element"));
  }
  const double low = options.depth == DepthRange::zero_to_one ? 0.0 : -1.0;
  const double near_z = options.reversed_z ? 1.0 : low;
  const double far_z = options.reversed_z ? low : 1.0;
  constexpr std::array<std::array<double, 2>, 4> ring{
      {{-1.0, -1.0}, {1.0, -1.0}, {1.0, 1.0}, {-1.0, 1.0}}};
  std::array<Vec3, 8> corners{};
  const Mat4 &matrix = inverse_view_proj;
  for (std::size_t index = 0; index < corners.size(); ++index) {
    const double z = index < 4 ? near_z : far_z;
    const double x = ring[index % 4][0];
    const double y = ring[index % 4][1];
    const auto component = [&matrix, x, y, z](std::size_t row) {
      return ((static_cast<double>(matrix[row]) * x + static_cast<double>(matrix[4 + row]) * y) +
              static_cast<double>(matrix[8 + row]) * z) +
             static_cast<double>(matrix[12 + row]);
    };
    const double w = component(3);
    if (w == 0.0) {
      return std::unexpected(degenerate(operation, "a corner is at infinity (w = 0)"));
    }
    const Row point{component(0) / w, component(1) / w, component(2) / w, 0.0};
    if (!fitsFloat(point[0]) || !fitsFloat(point[1]) || !fitsFloat(point[2])) {
      return std::unexpected(detail::makeError(GeometryError::non_finite_input, operation,
                                               "a corner does not fit in a float"));
    }
    corners[index] = {static_cast<float>(point[0]), static_cast<float>(point[1]),
                      static_cast<float>(point[2])};
  }
  return corners;
}

} // namespace terreate::geometry
