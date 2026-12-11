#include <terreate/geometry/pick.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <optional>
#include <span>

#include <terreate/geometry/matrix_ops.hpp>

#include "make_error.hpp"
#include "ray_kernels.hpp"

namespace terreate::geometry {
namespace {

using detail::Vec3d;

constexpr double float_max = static_cast<double>(std::numeric_limits<float>::max());

struct DepthPair {
  double near_z;
  double far_z;
};

auto fitsFloat(double value) noexcept -> bool { return std::fabs(value) <= float_max; }

auto validViewport(const Viewport &viewport) noexcept -> bool {
  return std::isfinite(viewport.x) && std::isfinite(viewport.y) && std::isfinite(viewport.width) &&
         std::isfinite(viewport.height) && viewport.width > 0.0F && viewport.height > 0.0F;
}

// The NDC depth of the near and the far plane for the options. An infinite far plane has no far
// depth: the second point is at half of the range.
auto depthPair(const UnprojectOptions &options) noexcept -> std::optional<DepthPair> {
  double low = 0.0;
  double high = 1.0;
  if (options.depth == DepthRange::minus_one_to_one) {
    low = -1.0;
  } else if (options.depth != DepthRange::zero_to_one) {
    return std::nullopt;
  }
  DepthPair pair = options.reversed_z ? DepthPair{high, low} : DepthPair{low, high};
  if (options.infinite_far) {
    pair.far_z = (low + high) * 0.5;
  }
  return pair;
}

// `inverse * (x, y, z, 1)` divided by `w`, in binary64; nothing when `w` is zero or the point
// does not fit in a float.
auto unproject(const Mat4 &inverse, double x, double y, double z) noexcept -> std::optional<Vec3d> {
  std::array<double, 4> clip{};
  for (std::size_t row = 0; row < 4; ++row) {
    clip[row] =
        ((static_cast<double>(inverse[row]) * x + static_cast<double>(inverse[4 + row]) * y) +
         static_cast<double>(inverse[8 + row]) * z) +
        static_cast<double>(inverse[12 + row]);
  }
  if (!(std::fabs(clip[3]) > 0.0) || !std::isfinite(clip[3])) {
    return std::nullopt;
  }
  const Vec3d point{clip[0] / clip[3], clip[1] / clip[3], clip[2] / clip[3]};
  for (const double component : point) {
    if (!fitsFloat(component)) {
      return std::nullopt;
    }
  }
  return point;
}

auto degenerate(const char *what) -> Error {
  return detail::makeError(GeometryError::degenerate_ray, "geometry::screenToRay", what);
}

auto checkInputs(const Viewport &viewport, const ScreenPoint &point, const Mat4 &matrix,
                 const UnprojectOptions &options) -> Result<void> {
  constexpr const char *operation = "geometry::screenToRay";
  if (!validViewport(viewport)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_viewport, operation,
                                             "the viewport is not finite or has a size <= 0"));
  }
  if (!depthPair(options)) {
    return std::unexpected(detail::makeError(GeometryError::invalid_option, operation,
                                             "the depth range is not an enumerator"));
  }
  if (!std::isfinite(point.x) || !std::isfinite(point.y) || !isFinite(matrix)) {
    return std::unexpected(detail::makeError(GeometryError::non_finite_input, operation,
                                             "the point or a matrix element is NaN or infinite"));
  }
  return {};
}

} // namespace

auto screenToRay(const Viewport &viewport, const ScreenPoint &point, const Mat4 &inverse_view_proj,
                 const UnprojectOptions &options) -> Result<Ray> {
  if (auto checked = checkInputs(viewport, point, inverse_view_proj, options); !checked) {
    return std::unexpected(checked.error());
  }
  const std::optional<DepthPair> depth = depthPair(options);
  if (!depth.has_value()) {
    return std::unexpected(degenerate("the depth range is not an enumerator"));
  }
  const double ndc_x = 2.0 * (static_cast<double>(point.x) - static_cast<double>(viewport.x)) /
                           static_cast<double>(viewport.width) -
                       1.0;
  const double ndc_y = 2.0 * (static_cast<double>(point.y) - static_cast<double>(viewport.y)) /
                           static_cast<double>(viewport.height) -
                       1.0;
  const auto near_point = unproject(inverse_view_proj, ndc_x, ndc_y, depth->near_z);
  const auto far_point = unproject(inverse_view_proj, ndc_x, ndc_y, depth->far_z);
  if (!near_point.has_value() || !far_point.has_value()) {
    return std::unexpected(degenerate("an unprojected point has w = 0 or does not fit in a float"));
  }
  const Vec3d span = detail::subtract(*far_point, *near_point);
  if (!fitsFloat(span[0]) || !fitsFloat(span[1]) || !fitsFloat(span[2])) {
    return std::unexpected(degenerate("the direction does not fit in a float"));
  }
  const Vec3 direction{static_cast<float>(span[0]), static_cast<float>(span[1]),
                       static_cast<float>(span[2])};
  if (direction[0] == 0.0F && direction[1] == 0.0F && direction[2] == 0.0F) {
    return std::unexpected(degenerate("the near and far points coincide"));
  }
  return Ray{{static_cast<float>((*near_point)[0]), static_cast<float>((*near_point)[1]),
              static_cast<float>((*near_point)[2])},
             direction,
             0.0F,
             options.infinite_far ? std::numeric_limits<float>::infinity() : 1.0F};
}

auto screenToRayFromViewProj(const Viewport &viewport, const ScreenPoint &point,
                             const Mat4 &view_proj, const UnprojectOptions &options)
    -> Result<Ray> {
  const auto inverse = invert(view_proj);
  if (!inverse) {
    return std::unexpected(inverse.error());
  }
  return screenToRay(viewport, point, *inverse, options);
}

auto pickNearestAabb(const Ray &ray, std::span<const PickTarget> targets) noexcept
    -> std::optional<PickHit> {
  std::optional<PickHit> best;
  for (std::size_t index = 0; index < targets.size(); ++index) {
    const auto interval = rayAabb(ray, targets[index].world_aabb);
    if (interval.has_value() && (!best.has_value() || interval->t_near < best->t_near)) {
      best = PickHit{targets[index].id, index, interval->t_near};
    }
  }
  return best;
}

auto pickSortedAabbs(const Ray &ray, std::span<const PickTarget> targets,
                     std::span<PickHit> out_hits) -> Result<std::size_t> {
  if (out_hits.size() < targets.size()) {
    return std::unexpected(
        detail::makeError(GeometryError::output_too_small, "geometry::pickSortedAabbs",
                          "the output span is smaller than the number of targets"));
  }
  std::size_t written = 0;
  for (std::size_t index = 0; index < targets.size(); ++index) {
    if (const auto interval = rayAabb(ray, targets[index].world_aabb)) {
      out_hits[written] = PickHit{targets[index].id, index, interval->t_near};
      ++written;
    }
  }
  std::sort(out_hits.begin(), out_hits.begin() + static_cast<std::ptrdiff_t>(written),
            [](const PickHit &lhs, const PickHit &rhs) {
              return lhs.t_near != rhs.t_near ? lhs.t_near < rhs.t_near : lhs.index < rhs.index;
            });
  return written;
}

} // namespace terreate::geometry
