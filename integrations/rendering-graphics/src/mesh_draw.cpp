#include <terreate/integration/rendering_graphics/mesh_draw.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <utility>

#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <vulkan/vulkan_format_traits.hpp>

namespace terreate::integration::rendering_graphics {
namespace {

class MeshDrawErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.rendering_graphics.mesh_draw";
  }
  std::string message(int value) const override {
    switch (static_cast<MeshDrawError>(value)) {
    case MeshDrawError::invalid_request:
      return "the request or an argument is not usable";
    case MeshDrawError::invalid_mesh_info:
      return "the mesh draw info is not self-consistent";
    case MeshDrawError::unsupported_topology:
      return "the topology cannot be drawn by the mesh shaders";
    case MeshDrawError::missing_attribute:
      return "the mesh lacks an attribute the preset reads, or has it in another format";
    case MeshDrawError::null_resource:
      return "a pipeline, layout, descriptor set, buffer or the mesh info is null";
    case MeshDrawError::buffer_usage:
      return "a mesh buffer lacks its vertex or index buffer usage";
    case MeshDrawError::buffer_range_out_of_bounds:
      return "a vertex or index range is beyond its buffer, or an offset is misaligned";
    case MeshDrawError::index_buffer_mismatch:
      return "the index buffer does not match the mesh being indexed or not";
    case MeshDrawError::pipeline_vertex_input_mismatch:
      return "the pipeline's vertex input or topology is not the mesh's";
    case MeshDrawError::layout_mismatch:
      return "the pipeline layout is not the one of the mesh descriptions";
    }
    return "unknown mesh draw error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(MeshDrawError error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

bool isFloat3Or4(vk::Format format) noexcept {
  return format == vk::Format::eR32G32B32Sfloat || format == vk::Format::eR32G32B32A32Sfloat;
}

const vk::VertexInputAttributeDescription *findAttribute(const graphics::MeshDrawInfo &mesh,
                                                         std::uint32_t location) noexcept {
  const auto found = std::ranges::find_if(
      mesh.attributes, [&](const auto &attribute) { return attribute.location == location; });
  return found == mesh.attributes.end() ? nullptr : &*found;
}

// The shape of a draw info that every use needs, with no preset in mind.
terreate::Result<void> validateInfo(const graphics::MeshDrawInfo &mesh, const char *operation) {
  if (mesh.vertex_count == 0)
    return std::unexpected(
        fail(MeshDrawError::invalid_mesh_info, operation, "the mesh has no vertices"));
  if (mesh.binding.stride == 0)
    return std::unexpected(
        fail(MeshDrawError::invalid_mesh_info, operation, "the vertex stride is 0"));
  if (mesh.binding.inputRate != vk::VertexInputRate::eVertex)
    return std::unexpected(fail(MeshDrawError::invalid_mesh_info, operation,
                                "the mesh's binding must have per-vertex rate"));
  if (mesh.attributes.empty())
    return std::unexpected(
        fail(MeshDrawError::invalid_mesh_info, operation, "the mesh has no attributes"));
  for (const auto &attribute : mesh.attributes) {
    if (attribute.binding != mesh.binding.binding)
      return std::unexpected(fail(MeshDrawError::invalid_mesh_info, operation,
                                  "attribute at location " + std::to_string(attribute.location) +
                                      " is on binding " + std::to_string(attribute.binding) +
                                      ", the mesh's binding is " +
                                      std::to_string(mesh.binding.binding)));
  }
  for (const auto &attribute : mesh.attributes) {
    const std::uint64_t end = std::uint64_t{attribute.offset} +
                              static_cast<std::uint64_t>(vk::blockSize(attribute.format));
    if (end > mesh.binding.stride || attribute.offset % 4 != 0 || mesh.binding.stride % 4 != 0)
      return std::unexpected(fail(MeshDrawError::invalid_mesh_info, operation,
                                  "attribute at location " + std::to_string(attribute.location) +
                                      " does not lie inside the stride, or an offset or the "
                                      "stride is not a multiple of 4"));
  }
  const bool has_indices = mesh.index_count != 0;
  const bool index_type_ok =
      mesh.index_type == vk::IndexType::eUint16 || mesh.index_type == vk::IndexType::eUint32;
  if (has_indices != index_type_ok)
    return std::unexpected(fail(MeshDrawError::invalid_mesh_info, operation,
                                "an index count needs an index type of eUint16 or eUint32, and "
                                "no indices need eNoneKHR"));
  switch (mesh.topology) {
  case vk::PrimitiveTopology::eTriangleList:
  case vk::PrimitiveTopology::eTriangleStrip:
  case vk::PrimitiveTopology::eTriangleFan:
  case vk::PrimitiveTopology::eLineList:
  case vk::PrimitiveTopology::eLineStrip:
    break;
  default:
    return std::unexpected(fail(MeshDrawError::unsupported_topology, operation,
                                "the mesh shaders draw triangles and lines only: they write no "
                                "point size and read no adjacency or patches"));
  }
  return {};
}

std::uint32_t indexBytes(vk::IndexType type) noexcept {
  return type == vk::IndexType::eUint32 ? 4U : 2U;
}

// `offset + count * element <= size` computed without overflow.
bool rangeFits(vk::DeviceSize size, vk::DeviceSize offset, std::uint64_t count,
               std::uint64_t element) noexcept {
  const vk::DeviceSize max = std::numeric_limits<vk::DeviceSize>::max();
  if (offset > size || element == 0 || count > (max - offset) / element)
    return false;
  return offset + (count * element) <= size;
}

} // namespace

auto mesh_draw_error_category() noexcept -> const std::error_category & {
  static const MeshDrawErrorCategory category;
  return category;
}
auto make_error_code(MeshDrawError error) noexcept -> std::error_code {
  return {static_cast<int>(error), mesh_draw_error_category()};
}

auto createMeshShaderModule(const graphics::Device &device, MeshShader shader)
    -> terreate::Result<graphics::ShaderModule> {
  const auto words = meshShaderSpirv(shader);
  if (words.empty())
    return std::unexpected(fail(MeshDrawError::invalid_request, "createMeshShaderModule",
                                "the value is not a MeshShader enumerator"));
  const auto binary = graphics::SpirvBinary::fromWords(words);
  if (!binary)
    return std::unexpected(binary.error());
  return graphics::createShaderModule(device, *binary);
}

auto meshFrameDescriptorSetLayoutDescription() -> graphics::DescriptorSetLayoutDescription {
  graphics::DescriptorSetLayoutDescription description;
  description.bindings = {{mesh_frame_descriptor_binding, vk::DescriptorType::eUniformBuffer, 1,
                           vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment}};
  return description;
}

auto meshPushConstantRanges() -> std::vector<vk::PushConstantRange> {
  return {
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                            0, mesh_push_constant_bytes}};
}

auto meshPipelineLayoutDescription() -> graphics::PipelineLayoutDescription {
  graphics::PipelineLayoutDescription description;
  description.push_constant_ranges = meshPushConstantRanges();
  return description;
}

auto meshOpaqueBlendAttachmentState() -> vk::PipelineColorBlendAttachmentState {
  vk::PipelineColorBlendAttachmentState state{};
  state.blendEnable = VK_FALSE;
  state.srcColorBlendFactor = vk::BlendFactor::eOne;
  state.dstColorBlendFactor = vk::BlendFactor::eZero;
  state.colorBlendOp = vk::BlendOp::eAdd;
  state.srcAlphaBlendFactor = vk::BlendFactor::eOne;
  state.dstAlphaBlendFactor = vk::BlendFactor::eZero;
  state.alphaBlendOp = vk::BlendOp::eAdd;
  state.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                         vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
  return state;
}

auto meshAlphaBlendAttachmentState() -> vk::PipelineColorBlendAttachmentState {
  vk::PipelineColorBlendAttachmentState state{};
  state.blendEnable = VK_TRUE;
  state.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
  state.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
  state.colorBlendOp = vk::BlendOp::eAdd;
  state.srcAlphaBlendFactor = vk::BlendFactor::eOne;
  state.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
  state.alphaBlendOp = vk::BlendOp::eAdd;
  state.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                         vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
  return state;
}

auto validateMeshForPreset(const graphics::MeshDrawInfo &mesh, MeshShading shading,
                           bool vertex_color) -> terreate::Result<void> {
  constexpr const char *operation = "validateMeshForPreset";
  if (const auto valid = validateInfo(mesh, operation); !valid)
    return valid;
  const auto require = [&](std::uint32_t location, const char *name) -> terreate::Result<void> {
    const auto *attribute = findAttribute(mesh, location);
    if (attribute == nullptr)
      return std::unexpected(fail(MeshDrawError::missing_attribute, operation,
                                  std::string("the mesh has no ") + name + " at location " +
                                      std::to_string(location)));
    if (!isFloat3Or4(attribute->format))
      return std::unexpected(fail(
          MeshDrawError::missing_attribute, operation,
          std::string("the ") + name + " at location " + std::to_string(location) + " is " +
              vk::to_string(attribute->format) + ", not a float32 with three or four components"));
    return {};
  };
  if (const auto position = require(mesh_position_location, "position"); !position)
    return position;
  if (shading == MeshShading::lambert) {
    if (const auto normal = require(mesh_normal_location, "normal"); !normal)
      return normal;
  }
  if (vertex_color) {
    if (const auto color = require(mesh_color_location, "colour"); !color)
      return color;
  }
  return {};
}

auto meshPipelineDescription(const graphics::MeshDrawInfo &mesh, const MeshPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription> {
  constexpr const char *operation = "meshPipelineDescription";
  if (request.color_format == vk::Format::eUndefined)
    return std::unexpected(fail(MeshDrawError::invalid_request, operation,
                                "color_format is undefined: say what the colour attachment is"));
  if (request.shading != MeshShading::unlit && request.shading != MeshShading::lambert)
    return std::unexpected(
        fail(MeshDrawError::invalid_request, operation, "shading is not an enumerator"));
  if (request.blend != MeshBlend::opaque && request.blend != MeshBlend::alpha_blended)
    return std::unexpected(
        fail(MeshDrawError::invalid_request, operation, "blend is not an enumerator"));
  if (const auto valid = validateMeshForPreset(mesh, request.shading, request.vertex_color); !valid)
    return std::unexpected(valid.error());
  graphics::GraphicsPipelineDescription description;
  description.vertex_entry_point = mesh_shader_entry_point;
  description.fragment_entry_point = mesh_shader_entry_point;
  mesh.applyTo(description);
  description.primitive_restart = false;
  description.cull_mode = request.cull_mode;
  description.front_face = vk::FrontFace::eCounterClockwise;
  const bool has_depth = request.depth_format != vk::Format::eUndefined;
  description.depth_test_enable = has_depth;
  description.depth_write_enable = has_depth && request.blend == MeshBlend::opaque;
  description.depth_compare_op =
      request.reversed_z ? vk::CompareOp::eGreater : vk::CompareOp::eLess;
  description.depth_attachment_format = request.depth_format;
  description.color_attachment_formats = {request.color_format};
  description.color_blend_attachments = {request.blend == MeshBlend::opaque
                                             ? meshOpaqueBlendAttachmentState()
                                             : meshAlphaBlendAttachmentState()};
  return description;
}

auto meshFrameBufferDescription() -> graphics::BufferDescription {
  graphics::BufferDescription description;
  description.size = mesh_frame_uniform_bytes;
  description.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  return description;
}

auto meshFrameDescriptorWrite(const graphics::Buffer &buffer)
    -> graphics::DescriptorWriteDescription {
  return graphics::uniformBufferWrite(mesh_frame_descriptor_binding, buffer);
}

auto updateMeshFrameDescriptor(const graphics::Device &device,
                               const graphics::DescriptorSetLayout &layout,
                               const graphics::DescriptorSet &set, const graphics::Buffer &buffer)
    -> terreate::Result<void> {
  const std::array<graphics::DescriptorWriteDescription, 1> writes{
      meshFrameDescriptorWrite(buffer)};
  return graphics::updateDescriptorSet(device, layout, set, writes);
}

auto writeMeshFrameUniforms(graphics::Buffer &buffer, const MeshFrameUniforms &uniforms)
    -> terreate::Result<void> {
  constexpr const char *operation = "writeMeshFrameUniforms";
  const auto *configuration = buffer.valid() ? buffer.configuration() : nullptr;
  if (configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the uniform buffer is null or moved-from"));
  if (configuration->size < mesh_frame_uniform_bytes)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                "the buffer is " + std::to_string(configuration->size) +
                                    " bytes, the frame uniforms need " +
                                    std::to_string(mesh_frame_uniform_bytes)));
  const bool was_mapped = buffer.mapped();
  void *target = buffer.mappedData();
  if (!was_mapped) {
    const auto mapped = buffer.map();
    if (!mapped)
      return std::unexpected(mapped.error());
    target = *mapped;
  }
  std::memcpy(target, &uniforms, sizeof(MeshFrameUniforms));
  const auto flushed = buffer.flush(0, mesh_frame_uniform_bytes);
  if (!was_mapped) {
    // Unmapping is not conditional on the flush: a flush error must not leave the mapping behind.
    const auto unmapped = buffer.unmap();
    if (flushed && !unmapped)
      return unmapped;
  }
  return flushed;
}

auto validateMeshDraw(const MeshDrawParams &params) -> terreate::Result<void> {
  constexpr const char *operation = "validateMeshDraw";
  if (params.pipeline == nullptr || !params.pipeline->valid() || params.layout == nullptr ||
      !params.layout->valid() || params.frame_set == nullptr || !params.frame_set->valid() ||
      params.mesh == nullptr || params.vertex_buffer == nullptr || !params.vertex_buffer->valid())
    return std::unexpected(fail(MeshDrawError::null_resource, operation,
                                "pipeline, layout, frame_set, mesh and vertex_buffer must all be "
                                "non-null and valid"));
  const graphics::MeshDrawInfo &mesh = *params.mesh;
  if (const auto info = validateInfo(mesh, operation); !info)
    return info;

  // The vertex buffer.
  const auto *vertex_configuration = params.vertex_buffer->configuration();
  if (vertex_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the vertex buffer has no configuration"));
  if (!(vertex_configuration->usage & vk::BufferUsageFlagBits::eVertexBuffer))
    return std::unexpected(fail(MeshDrawError::buffer_usage, operation,
                                "the vertex buffer was not created with eVertexBuffer"));
  if (params.vertex_offset % 4 != 0)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                "the vertex offset is " + std::to_string(params.vertex_offset) +
                                    ", not a multiple of 4"));
  if (!rangeFits(vertex_configuration->size, params.vertex_offset, mesh.vertex_count,
                 mesh.binding.stride))
    return std::unexpected(fail(
        MeshDrawError::buffer_range_out_of_bounds, operation,
        std::to_string(mesh.vertex_count) + " vertices of " + std::to_string(mesh.binding.stride) +
            " bytes at offset " + std::to_string(params.vertex_offset) +
            " do not fit a buffer of " + std::to_string(vertex_configuration->size) + " bytes"));

  // The index buffer, present exactly when the mesh is indexed.
  if (mesh.indexed() != (params.index_buffer != nullptr))
    return std::unexpected(fail(MeshDrawError::index_buffer_mismatch, operation,
                                mesh.indexed() ? "the mesh is indexed and there is no index buffer"
                                               : "the mesh is not indexed and there is an index "
                                                 "buffer"));
  if (mesh.indexed()) {
    if (!params.index_buffer->valid())
      return std::unexpected(
          fail(MeshDrawError::null_resource, operation, "the index buffer is moved-from"));
    const auto *index_configuration = params.index_buffer->configuration();
    if (index_configuration == nullptr)
      return std::unexpected(
          fail(MeshDrawError::null_resource, operation, "the index buffer has no configuration"));
    if (!(index_configuration->usage & vk::BufferUsageFlagBits::eIndexBuffer))
      return std::unexpected(fail(MeshDrawError::buffer_usage, operation,
                                  "the index buffer was not created with eIndexBuffer"));
    const std::uint32_t element = indexBytes(mesh.index_type);
    if (params.index_offset % element != 0)
      return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                  "the index offset is " + std::to_string(params.index_offset) +
                                      ", not a multiple of " + std::to_string(element)));
    if (!rangeFits(index_configuration->size, params.index_offset, mesh.index_count, element))
      return std::unexpected(fail(
          MeshDrawError::buffer_range_out_of_bounds, operation,
          std::to_string(mesh.index_count) + " indices of " + std::to_string(element) +
              " bytes at offset " + std::to_string(params.index_offset) +
              " do not fit a buffer of " + std::to_string(index_configuration->size) + " bytes"));
  }

  // The pipeline: its effective vertex input and topology are the mesh's.
  const auto *pipeline_configuration = params.pipeline->configuration();
  if (pipeline_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the pipeline has no configuration"));
  const auto &effective = pipeline_configuration->effective;
  const std::array<vk::VertexInputBindingDescription, 1> bindings{mesh.binding};
  if (!std::ranges::equal(effective.vertex_bindings, bindings) ||
      !std::ranges::equal(effective.vertex_attributes, mesh.attributes) ||
      effective.topology != mesh.topology)
    return std::unexpected(fail(MeshDrawError::pipeline_vertex_input_mismatch, operation,
                                "the pipeline's vertex input or topology is not the mesh's: build "
                                "the pipeline from meshPipelineDescription(mesh, ...)"));

  // The layout: the push-constant range of the mesh shaders and a uniform buffer at set 0 binding
  // 0.
  const auto *layout_configuration = params.layout->configuration();
  if (layout_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the pipeline layout has no configuration"));
  const auto &ranges = layout_configuration->effective.push_constant_ranges;
  const auto wanted_ranges = meshPushConstantRanges();
  bool frame_binding_ok = false;
  if (layout_configuration->set_layout_descriptions.size() >= 1) {
    for (const auto &binding : layout_configuration->set_layout_descriptions[0].bindings) {
      if (binding.binding == mesh_frame_descriptor_binding &&
          binding.descriptor_type == vk::DescriptorType::eUniformBuffer &&
          binding.descriptor_count == 1 &&
          (binding.stage_flags &
           (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment)) ==
              (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment))
        frame_binding_ok = true;
    }
  }
  if (!std::ranges::equal(ranges, wanted_ranges) || !frame_binding_ok)
    return std::unexpected(fail(MeshDrawError::layout_mismatch, operation,
                                "the pipeline layout needs set 0 with the frame uniform buffer at "
                                "binding 0 and the 128-byte push-constant range of "
                                "meshPushConstantRanges"));
  return {};
}

auto recordMeshDraw(const graphics::Device &device, const graphics::CommandBuffer &command,
                    const graphics::RenderingScope &scope, const MeshDrawParams &params)
    -> terreate::Result<void> {
  if (const auto valid = validateMeshDraw(params); !valid)
    return valid;
  const graphics::MeshDrawInfo &mesh = *params.mesh;

  graphics::GraphicsBindingState state;
  if (const auto bound = graphics::recordBindPipeline(device, command, *params.pipeline, state);
      !bound)
    return bound;

  const std::array<const graphics::DescriptorSet *, 1> sets{params.frame_set};
  if (const auto bound = graphics::recordBindDescriptorSets(
          device, command, vk::PipelineBindPoint::eGraphics, *params.layout, 0, sets, {});
      !bound)
    return bound;

  if (const auto pushed = graphics::recordPushConstants(
          device, command, *params.layout,
          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0,
          std::as_bytes(std::span{&params.constants, 1}));
      !pushed)
    return pushed;

  const std::array<graphics::VertexBufferBinding, 1> vertex_buffers{
      graphics::VertexBufferBinding{params.vertex_buffer, params.vertex_offset}};
  if (const auto bound = graphics::recordBindVertexBuffers(device, command, mesh.binding.binding,
                                                           vertex_buffers, state);
      !bound)
    return bound;

  if (!mesh.indexed())
    return graphics::recordDraw(device, command, scope, state, mesh.vertex_count, 1, 0, 0);

  if (const auto bound = graphics::recordBindIndexBuffer(
          device, command, *params.index_buffer, params.index_offset, mesh.index_type, state);
      !bound)
    return bound;
  return graphics::recordDrawIndexed(device, command, scope, state, mesh.index_count, 1, 0, 0, 0);
}

} // namespace terreate::integration::rendering_graphics
