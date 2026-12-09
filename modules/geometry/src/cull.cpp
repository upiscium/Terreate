#include <terreate/geometry/cull.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>

#include "make_error.hpp"

namespace terreate::geometry {
namespace {

/// The checks every range shares: the range lies in the input and its indices fit in 32 bits.
auto checkRange(std::size_t size, std::size_t first, std::size_t count, const char *operation)
    -> Result<void> {
  if (first > size || count > size - first) {
    return std::unexpected(detail::makeError(GeometryError::index_out_of_range, operation,
                                             "the range lies outside the input span"));
  }
  constexpr std::size_t index_limit = std::numeric_limits<std::uint32_t>::max();
  if (count != 0 && first + count - 1 > index_limit) {
    return std::unexpected(detail::makeError(GeometryError::index_out_of_range, operation,
                                             "an index does not fit in 32 bits"));
  }
  return {};
}

auto tooSmall(const char *operation) -> Error {
  return detail::makeError(GeometryError::output_too_small, operation,
                           "the output span is smaller than the number of elements examined");
}

template <typename Volume>
auto cullRange(const Frustum &frustum, std::span<const Volume> volumes, std::size_t first,
               std::size_t count, std::span<std::uint32_t> out_visible, const char *operation)
    -> Result<std::size_t> {
  if (auto checked = checkRange(volumes.size(), first, count, operation); !checked) {
    return std::unexpected(checked.error());
  }
  if (out_visible.size() < count) {
    return std::unexpected(tooSmall(operation));
  }
  std::size_t written = 0;
  for (std::size_t index = first; index < first + count; ++index) {
    if (classify(frustum, volumes[index]) != Intersection::outside) {
      out_visible[written] = static_cast<std::uint32_t>(index);
      ++written;
    }
  }
  return written;
}

template <typename Volume>
auto classifyRange(const Frustum &frustum, std::span<const Volume> volumes, std::size_t first,
                   std::size_t count, std::span<Intersection> out_results, const char *operation)
    -> Result<void> {
  if (auto checked = checkRange(volumes.size(), first, count, operation); !checked) {
    return checked;
  }
  if (out_results.size() < count) {
    return std::unexpected(tooSmall(operation));
  }
  for (std::size_t offset = 0; offset < count; ++offset) {
    out_results[offset] = classify(frustum, volumes[first + offset]);
  }
  return {};
}

} // namespace

auto cullAabbs(const Frustum &frustum, std::span<const Aabb> aabbs,
               std::span<std::uint32_t> out_visible) -> Result<std::size_t> {
  return cullRange(frustum, aabbs, 0, aabbs.size(), out_visible, "geometry::cullAabbs");
}

auto cullAabbs(const Frustum &frustum, std::span<const Aabb> aabbs, std::size_t first,
               std::size_t count, std::span<std::uint32_t> out_visible) -> Result<std::size_t> {
  return cullRange(frustum, aabbs, first, count, out_visible, "geometry::cullAabbs");
}

auto classifyAabbs(const Frustum &frustum, std::span<const Aabb> aabbs,
                   std::span<Intersection> out_results) -> Result<void> {
  return classifyRange(frustum, aabbs, 0, aabbs.size(), out_results, "geometry::classifyAabbs");
}

auto classifyAabbs(const Frustum &frustum, std::span<const Aabb> aabbs, std::size_t first,
                   std::size_t count, std::span<Intersection> out_results) -> Result<void> {
  return classifyRange(frustum, aabbs, first, count, out_results, "geometry::classifyAabbs");
}

auto cullSpheres(const Frustum &frustum, std::span<const Sphere> spheres,
                 std::span<std::uint32_t> out_visible) -> Result<std::size_t> {
  return cullRange(frustum, spheres, 0, spheres.size(), out_visible, "geometry::cullSpheres");
}

auto cullSpheres(const Frustum &frustum, std::span<const Sphere> spheres, std::size_t first,
                 std::size_t count, std::span<std::uint32_t> out_visible) -> Result<std::size_t> {
  return cullRange(frustum, spheres, first, count, out_visible, "geometry::cullSpheres");
}

auto classifySpheres(const Frustum &frustum, std::span<const Sphere> spheres,
                     std::span<Intersection> out_results) -> Result<void> {
  return classifyRange(frustum, spheres, 0, spheres.size(), out_results,
                       "geometry::classifySpheres");
}

auto classifySpheres(const Frustum &frustum, std::span<const Sphere> spheres, std::size_t first,
                     std::size_t count, std::span<Intersection> out_results) -> Result<void> {
  return classifyRange(frustum, spheres, first, count, out_results, "geometry::classifySpheres");
}

} // namespace terreate::geometry
