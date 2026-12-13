#ifndef TERREATE_GRAPHICS_MESH_DRAW_INFO_HPP
#define TERREATE_GRAPHICS_MESH_DRAW_INFO_HPP

#include <cstdint>
#include <vector>

#include <terreate/graphics/graphics_pipeline.hpp>

namespace terreate::graphics {

/// What a draw of ONE vertex buffer (and an optional index buffer) needs to know after the data
/// is on the GPU (#287): the counts, the index type, the topology and the vertex input the data
/// was laid out with. Plain data, no Vulkan object, no owner and no reference to where the values
/// came from: Graphics defines it so that the code that fills it (for example an Integration that
/// uploads a CPU mesh) and the code that draws with it (a render helper) need not know each other.
/// Nothing is validated by the type itself; the draw recorders that take it validate it.
struct MeshDrawInfo {
  /// The number of vertices in the vertex buffer.
  std::uint32_t vertex_count = 0;
  /// The number of indices in the index buffer; 0 when the data is not indexed.
  std::uint32_t index_count = 0;
  /// `eUint16` or `eUint32` when indexed; `vk::IndexType::eNoneKHR` when not.
  vk::IndexType index_type = vk::IndexType::eNoneKHR;
  /// The topology the data is meant to be drawn with.
  vk::PrimitiveTopology topology = vk::PrimitiveTopology::eTriangleList;
  /// The one vertex binding: number, stride and per-vertex rate.
  vk::VertexInputBindingDescription binding{};
  /// The attributes read from that binding: location, binding, format and offset.
  std::vector<vk::VertexInputAttributeDescription> attributes;

  /// Whether the data has an index buffer.
  [[nodiscard]] auto indexed() const noexcept -> bool { return index_count != 0; }

  /// Replaces `vertex_bindings` and `vertex_attributes` of `description` with this value's
  /// binding and attributes and sets its `topology`; every other member is left as it is.
  void applyTo(GraphicsPipelineDescription &description) const {
    description.vertex_bindings = {binding};
    description.vertex_attributes = attributes;
    description.topology = topology;
  }

  [[nodiscard]] friend bool operator==(const MeshDrawInfo &, const MeshDrawInfo &) = default;
};

} // namespace terreate::graphics

#endif // TERREATE_GRAPHICS_MESH_DRAW_INFO_HPP
