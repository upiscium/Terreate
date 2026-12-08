#include <terreate/geometry/shapes.hpp>

#include <cmath>
#include <cstddef>
#include <expected>
#include <string>

#include "make_error.hpp"

namespace terreate::geometry {
namespace {

constexpr const char *axis_names[3] = {"x", "y", "z"};

double dotDouble(const Vec3 &lhs, const Vec3 &rhs) {
  return (static_cast<double>(lhs[0]) * static_cast<double>(rhs[0]) +
          static_cast<double>(lhs[1]) * static_cast<double>(rhs[1])) +
         static_cast<double>(lhs[2]) * static_cast<double>(rhs[2]);
}

auto nonFinite(const char *operation) -> Error {
  return detail::makeError(GeometryError::non_finite_input, operation,
                           "an input has a NaN or infinite component");
}

} // namespace

auto validate(const Aabb &box) -> Result<void> {
  constexpr const char *operation = "geometry::validate(Aabb)";
  if (!isFinite(box.min) || !isFinite(box.max)) {
    return std::unexpected(nonFinite(operation));
  }
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (box.min[axis] > box.max[axis]) {
      return std::unexpected(
          detail::makeError(GeometryError::invalid_extent, operation,
                            std::string("min exceeds max on the ") + axis_names[axis] + " axis"));
    }
  }
  return {};
}

auto validate(const Sphere &sphere) -> Result<void> {
  constexpr const char *operation = "geometry::validate(Sphere)";
  if (!isFinite(sphere.center) || !isFinite(sphere.radius)) {
    return std::unexpected(nonFinite(operation));
  }
  if (sphere.radius < 0.0F) {
    return std::unexpected(
        detail::makeError(GeometryError::invalid_radius, operation, "the radius is negative"));
  }
  return {};
}

auto validate(const Obb &box) -> Result<void> {
  constexpr const char *operation = "geometry::validate(Obb)";
  if (!isFinite(box.center) || !isFinite(box.half_extent) || !isFinite(box.axes[0]) ||
      !isFinite(box.axes[1]) || !isFinite(box.axes[2])) {
    return std::unexpected(nonFinite(operation));
  }
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (box.half_extent[axis] < 0.0F) {
      return std::unexpected(detail::makeError(GeometryError::invalid_extent, operation,
                                               std::string("the half extent is negative on axis ") +
                                                   std::to_string(axis)));
    }
  }
  const auto tolerance = static_cast<double>(orthonormal_tolerance);
  for (std::size_t axis = 0; axis < 3; ++axis) {
    const double axis_length = std::sqrt(dotDouble(box.axes[axis], box.axes[axis]));
    if (std::fabs(axis_length - 1.0) > tolerance) {
      return std::unexpected(
          detail::makeError(GeometryError::invalid_axes, operation,
                            "axis " + std::to_string(axis) + " is not of unit length"));
    }
  }
  for (std::size_t first = 0; first < 3; ++first) {
    for (std::size_t second = first + 1; second < 3; ++second) {
      if (std::fabs(dotDouble(box.axes[first], box.axes[second])) > tolerance) {
        return std::unexpected(detail::makeError(GeometryError::invalid_axes, operation,
                                                 "axes " + std::to_string(first) + " and " +
                                                     std::to_string(second) +
                                                     " are not perpendicular"));
      }
    }
  }
  return {};
}

auto validate(const Plane &plane) -> Result<void> {
  constexpr const char *operation = "geometry::validate(Plane)";
  if (!isFinite(plane.normal) || !isFinite(plane.d)) {
    return std::unexpected(nonFinite(operation));
  }
  const double squared = dotDouble(plane.normal, plane.normal);
  if (squared == 0.0) {
    return std::unexpected(
        detail::makeError(GeometryError::invalid_plane, operation, "the normal is zero"));
  }
  if (std::fabs(std::sqrt(squared) - 1.0) > static_cast<double>(unit_normal_tolerance)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_plane, operation,
                                             "the normal is not of unit length"));
  }
  return {};
}

auto makeAabb(const Aabb &candidate) -> Result<Aabb> {
  if (auto checked = validate(candidate); !checked) {
    return std::unexpected(checked.error());
  }
  return candidate;
}

auto makeSphere(const Sphere &candidate) -> Result<Sphere> {
  if (auto checked = validate(candidate); !checked) {
    return std::unexpected(checked.error());
  }
  return candidate;
}

auto makeObb(const Obb &candidate) -> Result<Obb> {
  if (auto checked = validate(candidate); !checked) {
    return std::unexpected(checked.error());
  }
  return candidate;
}

auto makePlane(const Plane &candidate) -> Result<Plane> {
  constexpr const char *operation = "geometry::makePlane";
  if (!isFinite(candidate.normal) || !isFinite(candidate.d)) {
    return std::unexpected(nonFinite(operation));
  }
  const double squared = dotDouble(candidate.normal, candidate.normal);
  if (squared == 0.0) {
    return std::unexpected(
        detail::makeError(GeometryError::invalid_plane, operation, "the normal is zero"));
  }
  const double norm = std::sqrt(squared);
  const Plane plane{{static_cast<float>(static_cast<double>(candidate.normal[0]) / norm),
                     static_cast<float>(static_cast<double>(candidate.normal[1]) / norm),
                     static_cast<float>(static_cast<double>(candidate.normal[2]) / norm)},
                    static_cast<float>(static_cast<double>(candidate.d) / norm)};
  if (!isFinite(plane.d)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_plane, operation,
                                             "the offset divided by the normal length overflows"));
  }
  return plane;
}

} // namespace terreate::geometry
