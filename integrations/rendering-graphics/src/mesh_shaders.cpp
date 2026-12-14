#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>

#include <terreate/integration/rendering_graphics/mesh_draw.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace terreate::integration::rendering_graphics {
namespace {

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(rendering::RenderingError error, const char *operation,
                     const std::string &detail) {
  try {
    return terreate::Error{rendering::make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{rendering::make_error_code(error)};
  }
}

terreate::Error fail(MeshDrawError error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

} // namespace

auto meshPushConstants(const geometry::Mat4 &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshPushConstants> {
  constexpr const char *operation = "meshPushConstants";
  if (!geometry::isFinite(model))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "model has a NaN or infinity"));
  for (const float component : base_color) {
    if (!std::isfinite(component))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "base_color has a NaN or infinity"));
  }
  const auto normal = rendering::normalMatrix(model);
  if (!normal)
    return std::unexpected(normal.error());
  MeshPushConstants constants;
  constants.model = model;
  for (std::size_t column = 0; column < 3; ++column) {
    for (std::size_t row = 0; row < 3; ++row)
      constants.normal[(column * 4) + row] = (*normal)[(column * 3) + row];
    constants.normal[(column * 4) + 3] = 0.0F;
  }
  constants.base_color = base_color;
  return constants;
}

auto meshPushConstants(const rendering::Transform &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshPushConstants> {
  if (const auto valid = rendering::validate(model); !valid)
    return std::unexpected(valid.error());
  return meshPushConstants(rendering::toMatrix(model), base_color);
}

auto meshCompactPushConstants(const geometry::Mat4 &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshCompactPushConstants> {
  constexpr const char *operation = "meshCompactPushConstants";
  if (!geometry::isFinite(model))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "model has a NaN or infinity"));
  for (const float component : base_color) {
    if (!std::isfinite(component))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "base_color has a NaN or infinity"));
  }
  MeshCompactPushConstants constants;
  constants.model = model;
  constants.base_color = base_color;
  return constants;
}

auto meshCompactPushConstants(const rendering::Transform &model,
                              const std::array<float, 4> &base_color)
    -> terreate::Result<MeshCompactPushConstants> {
  if (const auto valid = rendering::validate(model); !valid)
    return std::unexpected(valid.error());
  return meshCompactPushConstants(rendering::toMatrix(model), base_color);
}

auto meshInstance(const geometry::Mat4 &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshInstance> {
  constexpr const char *operation = "meshInstance";
  if (!geometry::isFinite(model))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "model has a NaN or infinity"));
  for (const float component : base_color) {
    if (!std::isfinite(component))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "base_color has a NaN or infinity"));
  }
  MeshInstance instance;
  instance.model = model;
  instance.base_color = base_color;
  return instance;
}

auto meshInstance(const rendering::Transform &model, const std::array<float, 4> &base_color)
    -> terreate::Result<MeshInstance> {
  if (const auto valid = rendering::validate(model); !valid)
    return std::unexpected(valid.error());
  return meshInstance(rendering::toMatrix(model), base_color);
}

auto meshInstanceBufferBytes(std::uint64_t count) -> terreate::Result<std::uint64_t> {
  if (count == 0 || count > std::numeric_limits<std::uint64_t>::max() / mesh_instance_bytes)
    return std::unexpected(fail(MeshDrawError::invalid_request, "meshInstanceBufferBytes",
                                "needs at least one instance, and a size that fits 64 bits"));
  return count * mesh_instance_bytes;
}

auto packMeshInstances(std::span<std::byte> storage, std::uint64_t first_instance,
                       std::span<const MeshInstance> instances) -> terreate::Result<void> {
  constexpr const char *operation = "packMeshInstances";
  constexpr std::uint64_t max = std::numeric_limits<std::uint64_t>::max();
  if (first_instance > max / mesh_instance_bytes)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                "the byte offset of the first instance does not fit 64 bits"));
  const std::uint64_t offset = first_instance * mesh_instance_bytes;
  if (offset > storage.size() || instances.size() > (storage.size() - offset) / mesh_instance_bytes)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                "the instances do not lie inside the storage"));
  if (!instances.empty())
    std::memcpy(storage.data() + offset, instances.data(), instances.size_bytes());
  return {};
}

auto meshDrawUniformSlotBytes(std::uint32_t min_uniform_buffer_offset_alignment)
    -> terreate::Result<std::uint32_t> {
  const std::uint32_t alignment = min_uniform_buffer_offset_alignment;
  if (alignment == 0 || (alignment & (alignment - 1U)) != 0)
    return std::unexpected(fail(MeshDrawError::invalid_request, "meshDrawUniformSlotBytes",
                                "the alignment must be a power of two above 0"));
  const std::uint64_t rounded =
      (std::uint64_t{mesh_draw_uniform_bytes} + alignment - 1U) / alignment * alignment;
  return static_cast<std::uint32_t>(rounded);
}

auto meshDrawUniformBufferBytes(std::uint32_t slot_count, std::uint32_t slot_bytes)
    -> terreate::Result<std::uint64_t> {
  if (slot_count == 0 || slot_bytes < mesh_draw_uniform_bytes)
    return std::unexpected(fail(MeshDrawError::invalid_request, "meshDrawUniformBufferBytes",
                                "needs at least one slot of at least one block"));
  return std::uint64_t{slot_count} * slot_bytes;
}

auto packMeshDrawUniformSlot(std::span<std::byte> storage, std::uint32_t slot_index,
                             std::uint32_t slot_bytes, const MeshDrawUniforms &draw)
    -> terreate::Result<void> {
  const std::uint64_t offset = std::uint64_t{slot_index} * slot_bytes;
  if (slot_bytes < mesh_draw_uniform_bytes || offset + mesh_draw_uniform_bytes > storage.size())
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds,
                                "packMeshDrawUniformSlot",
                                "the slot does not lie inside the storage"));
  std::memcpy(storage.data() + offset, &draw, sizeof(MeshDrawUniforms));
  return {};
}

auto meshFrameUniforms(const rendering::View &view, const rendering::DirectionalLight &light,
                       const geometry::Vec3 &ambient) -> terreate::Result<MeshFrameUniforms> {
  constexpr const char *operation = "meshFrameUniforms";
  if (!geometry::isFinite(view.view) || !geometry::isFinite(view.projection))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "the view or projection matrix has a NaN or infinity"));
  for (const float component : ambient) {
    if (!std::isfinite(component))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "ambient has a NaN or infinity"));
    if (component < 0.0F)
      return std::unexpected(fail(rendering::RenderingError::invalid_light_value, operation,
                                  "ambient has a negative component"));
  }
  if (const auto valid = rendering::validate(light); !valid)
    return std::unexpected(valid.error());
  MeshFrameUniforms uniforms;
  uniforms.view_projection = rendering::viewProjection(view);
  uniforms.light_direction = {light.direction[0], light.direction[1], light.direction[2], 0.0F};
  uniforms.light_color = {light.color[0], light.color[1], light.color[2], light.intensity};
  uniforms.ambient = {ambient[0], ambient[1], ambient[2], 0.0F};
  return uniforms;
}

} // namespace terreate::integration::rendering_graphics
