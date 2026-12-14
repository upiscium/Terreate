#include <terreate/rendering/depth_sort.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include "make_error.hpp"

namespace terreate::rendering {
namespace {

// -(row 2 of the view matrix) * (x, y, z, 1), column-major: elements 2, 6, 10 and 14. Every
// operation is binary64 and the result is rounded once.
auto depthOf(const Mat4 &view, double x, double y, double z) noexcept -> float {
  const double z_view = (static_cast<double>(view[2]) * x) + (static_cast<double>(view[6]) * y) +
                        (static_cast<double>(view[10]) * z) + static_cast<double>(view[14]);
  const double depth = -z_view;
  // A double beyond the range of float would be undefined to convert: clamp to infinity first.
  constexpr double largest = static_cast<double>(std::numeric_limits<float>::max());
  if (depth > largest)
    return std::numeric_limits<float>::infinity();
  if (depth < -largest)
    return -std::numeric_limits<float>::infinity();
  return static_cast<float>(depth);
}

auto center(float low, float high) noexcept -> double {
  return (static_cast<double>(low) + static_cast<double>(high)) * 0.5;
}

} // namespace

auto viewDepth(const View &view, const geometry::Vec3 &point) noexcept -> float {
  return depthOf(view.view, static_cast<double>(point[0]), static_cast<double>(point[1]),
                 static_cast<double>(point[2]));
}

auto viewDepth(const View &view, const geometry::Aabb &box) noexcept -> float {
  return depthOf(view.view, center(box.min[0], box.max[0]), center(box.min[1], box.max[1]),
                 center(box.min[2], box.max[2]));
}

auto viewDepth(const View &view, const geometry::Sphere &sphere) noexcept -> float {
  return viewDepth(view, sphere.center);
}

auto sortByDepth(std::span<std::uint32_t> indices, std::span<const float> depth,
                 DepthSortOrder order) -> Result<std::size_t> {
  constexpr const char *operation = "sortByDepth";
  if (order != DepthSortOrder::back_to_front && order != DepthSortOrder::front_to_back)
    return std::unexpected(detail::makeError(RenderingError::invalid_option, operation,
                                             "order is not an enumerator: say which way to sort"));
  for (std::size_t i = 0; i < indices.size(); ++i) {
    if (indices[i] >= depth.size())
      return std::unexpected(detail::makeError(
          RenderingError::index_out_of_range, operation,
          "indices[" + std::to_string(i) + "] = " + std::to_string(indices[i]) +
              " is not below the " + std::to_string(depth.size()) + " depth values"));
  }
  // NaN keys have no place in an order: move them behind the others (stably) first, so that the
  // comparison below is a strict weak ordering on the rest.
  const auto key_of = [&](std::uint32_t index) { return depth[index]; };
  const auto sortable_end =
      std::stable_partition(indices.begin(), indices.end(),
                            [&](std::uint32_t index) { return !std::isnan(key_of(index)); });
  if (order == DepthSortOrder::back_to_front) {
    std::stable_sort(indices.begin(), sortable_end,
                     [&](std::uint32_t a, std::uint32_t b) { return key_of(a) > key_of(b); });
  } else {
    std::stable_sort(indices.begin(), sortable_end,
                     [&](std::uint32_t a, std::uint32_t b) { return key_of(a) < key_of(b); });
  }
  return static_cast<std::size_t>(indices.end() - sortable_end);
}

} // namespace terreate::rendering
