#include <terreate/geometry/ray.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <variant>

#include "make_error.hpp"
#include "ray_kernels.hpp"

namespace terreate::geometry {
namespace {

constexpr const char *mesh_operation = "geometry::rayMesh";
constexpr const char *mesh_all_operation = "geometry::rayMeshAll";

// The validated view of the positions of a mesh.
struct Layout {
  std::span<const float> positions;
  std::size_t stride;
  std::size_t vertex_count;
};

// The triangle list of a non-indexed mesh: vertex `i` is index `i`.
class IdentityIndices {
public:
  explicit IdentityIndices(std::size_t count) noexcept : count_(count) {}
  [[nodiscard]] auto size() const noexcept -> std::size_t { return count_; }
  [[nodiscard]] auto operator[](std::size_t position) const noexcept -> std::size_t {
    return position;
  }

private:
  std::size_t count_;
};

auto invalidOption(const char *operation, const char *what) -> Error {
  return detail::makeError(GeometryError::invalid_option, operation, what);
}

auto checkOptions(const MeshRayOptions &options, const char *operation) -> Result<void> {
  const CullMode cull = options.triangle.cull;
  if (cull != CullMode::none && cull != CullMode::back && cull != CullMode::front) {
    return std::unexpected(invalidOption(operation, "the cull mode is not an enumerator"));
  }
  if (!std::isfinite(options.triangle.epsilon) || options.triangle.epsilon < 0.0) {
    return std::unexpected(invalidOption(operation, "epsilon must be finite and not negative"));
  }
  return {};
}

// The checks that cost O(1): the ray, the options and the layout of the positions.
auto prepare(const Ray &ray, std::span<const float> positions, std::size_t stride_floats,
             const MeshRayOptions &options, const char *operation) -> Result<Layout> {
  if (auto checked = detail::checkRay(ray, operation); !checked) {
    return std::unexpected(checked.error());
  }
  if (auto checked = checkOptions(options, operation); !checked) {
    return std::unexpected(checked.error());
  }
  if (stride_floats < 3) {
    return std::unexpected(invalidOption(operation, "the stride is below 3 floats"));
  }
  if (positions.size() % stride_floats != 0) {
    return std::unexpected(
        invalidOption(operation, "the position span is not a multiple of the stride"));
  }
  return Layout{positions, stride_floats, positions.size() / stride_floats};
}

auto vertexAt(const Layout &layout, std::size_t vertex) noexcept -> Vec3 {
  const std::size_t base = vertex * layout.stride;
  return {layout.positions[base], layout.positions[base + 1], layout.positions[base + 2]};
}

// Reads the three corners of triangle `triangle`; an error for an index out of range or, when
// asked, a non-finite position.
template <typename Indices>
auto loadTriangle(const Layout &layout, const Indices &indices, std::size_t triangle,
                  bool validate_input, const char *operation) -> Result<Triangle> {
  std::array<Vec3, 3> corner{};
  for (std::size_t slot = 0; slot < 3; ++slot) {
    const auto vertex = static_cast<std::size_t>(indices[triangle * 3 + slot]);
    if (vertex >= layout.vertex_count) {
      return std::unexpected(detail::makeError(GeometryError::index_out_of_range, operation,
                                               "an index is not below the vertex count"));
    }
    corner[slot] = vertexAt(layout, vertex);
    if (validate_input && !isFinite(corner[slot])) {
      return std::unexpected(detail::makeError(GeometryError::non_finite_input, operation,
                                               "a referenced position is NaN or infinite"));
    }
  }
  return Triangle{corner[0], corner[1], corner[2]};
}

// Tests every triangle in index order and hands each hit to `sink(triangle_index, hit)`.
template <typename Indices, typename Sink>
auto scanTriangles(const Ray &ray, const Layout &layout, const Indices &indices,
                   const MeshRayOptions &options, const char *operation, Sink &sink)
    -> Result<void> {
  if (indices.size() % 3 != 0) {
    return std::unexpected(
        invalidOption(operation, "the vertex or index count is not a multiple of 3"));
  }
  const std::size_t triangle_count = indices.size() / 3;
  if (triangle_count > std::numeric_limits<std::uint32_t>::max()) {
    return std::unexpected(detail::makeError(GeometryError::index_out_of_range, operation,
                                             "the triangle count does not fit in 32 bits"));
  }
  for (std::size_t triangle = 0; triangle < triangle_count; ++triangle) {
    const auto corners = loadTriangle(layout, indices, triangle, options.validate_input, operation);
    if (!corners) {
      return std::unexpected(corners.error());
    }
    if (const auto hit = detail::intersectTriangle(ray, *corners, options.triangle)) {
      sink(static_cast<std::uint32_t>(triangle), *hit);
    }
  }
  return {};
}

auto meshHit(std::uint32_t triangle, const TriangleHit &hit) noexcept -> MeshHit {
  return {triangle, hit.t, hit.u, hit.v, hit.front_face};
}

// Keeps the nearest hit; iteration is in index order, so a strict comparison leaves the smaller
// index on a tie.
struct NearestSink {
  std::optional<MeshHit> best;
  void operator()(std::uint32_t triangle, const TriangleHit &hit) {
    if (!best.has_value() || hit.t < best->t) {
      best = meshHit(triangle, hit);
    }
  }
};

// Writes every hit; the caller has checked that there is room for one hit per triangle.
struct CollectSink {
  std::span<MeshHit> out;
  std::size_t written = 0;
  void operator()(std::uint32_t triangle, const TriangleHit &hit) {
    out[written] = meshHit(triangle, hit);
    ++written;
  }
};

auto nearest(const Ray &ray, const Layout &layout, const IndexSpan *indices,
             const MeshRayOptions &options) -> Result<std::optional<MeshHit>> {
  NearestSink sink;
  Result<void> scanned;
  if (indices == nullptr) {
    scanned = scanTriangles(ray, layout, IdentityIndices(layout.vertex_count), options,
                            mesh_operation, sink);
  } else {
    scanned = std::visit(
        [&](const auto &span) {
          return scanTriangles(ray, layout, span, options, mesh_operation, sink);
        },
        *indices);
  }
  if (!scanned) {
    return std::unexpected(scanned.error());
  }
  return sink.best;
}

auto indexCount(const Layout &layout, const IndexSpan *indices) -> std::size_t {
  if (indices == nullptr) {
    return layout.vertex_count;
  }
  return std::visit([](const auto &span) { return span.size(); }, *indices);
}

auto collect(const Ray &ray, const Layout &layout, const IndexSpan *indices,
             const MeshRayOptions &options, std::span<MeshHit> out_hits) -> Result<std::size_t> {
  if (indexCount(layout, indices) % 3 != 0) {
    return std::unexpected(detail::makeError(GeometryError::invalid_option, mesh_all_operation,
                                             "the vertex or index count is not a multiple of 3"));
  }
  if (out_hits.size() < indexCount(layout, indices) / 3) {
    return std::unexpected(
        detail::makeError(GeometryError::output_too_small, mesh_all_operation,
                          "the output span is smaller than the number of triangles"));
  }
  CollectSink sink{out_hits};
  Result<void> scanned;
  if (indices == nullptr) {
    scanned = scanTriangles(ray, layout, IdentityIndices(layout.vertex_count), options,
                            mesh_all_operation, sink);
  } else {
    scanned = std::visit(
        [&](const auto &span) {
          return scanTriangles(ray, layout, span, options, mesh_all_operation, sink);
        },
        *indices);
  }
  if (!scanned) {
    return std::unexpected(scanned.error());
  }
  std::sort(out_hits.begin(), out_hits.begin() + static_cast<std::ptrdiff_t>(sink.written),
            [](const MeshHit &lhs, const MeshHit &rhs) {
              return lhs.t != rhs.t ? lhs.t < rhs.t : lhs.triangle_index < rhs.triangle_index;
            });
  return sink.written;
}

} // namespace

auto rayMesh(const Ray &ray, std::span<const float> positions, std::size_t stride_floats,
             const MeshRayOptions &options) -> Result<std::optional<MeshHit>> {
  const auto layout = prepare(ray, positions, stride_floats, options, mesh_operation);
  if (!layout) {
    return std::unexpected(layout.error());
  }
  return nearest(ray, *layout, nullptr, options);
}

auto rayMesh(const Ray &ray, std::span<const float> positions, std::size_t stride_floats,
             const IndexSpan &indices, const MeshRayOptions &options)
    -> Result<std::optional<MeshHit>> {
  const auto layout = prepare(ray, positions, stride_floats, options, mesh_operation);
  if (!layout) {
    return std::unexpected(layout.error());
  }
  return nearest(ray, *layout, &indices, options);
}

auto rayMeshAll(const Ray &ray, std::span<const float> positions, std::size_t stride_floats,
                const MeshRayOptions &options, std::span<MeshHit> out_hits) -> Result<std::size_t> {
  const auto layout = prepare(ray, positions, stride_floats, options, mesh_all_operation);
  if (!layout) {
    return std::unexpected(layout.error());
  }
  return collect(ray, *layout, nullptr, options, out_hits);
}

auto rayMeshAll(const Ray &ray, std::span<const float> positions, std::size_t stride_floats,
                const IndexSpan &indices, const MeshRayOptions &options,
                std::span<MeshHit> out_hits) -> Result<std::size_t> {
  const auto layout = prepare(ray, positions, stride_floats, options, mesh_all_operation);
  if (!layout) {
    return std::unexpected(layout.error());
  }
  return collect(ray, *layout, &indices, options, out_hits);
}

} // namespace terreate::geometry
