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
    case MeshDrawError::invalid_push_range:
      return "an application push-constant range is not usable";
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

// The mesh's info and its vertex and index buffers: what every draw of a mesh checks, whatever
// the pipeline and the per-draw data.
terreate::Result<void> validateMeshGeometry(const graphics::MeshDrawInfo &mesh,
                                            const graphics::Buffer *vertex_buffer,
                                            vk::DeviceSize vertex_offset,
                                            const graphics::Buffer *index_buffer,
                                            vk::DeviceSize index_offset, const char *operation) {
  if (const auto info = validateInfo(mesh, operation); !info)
    return info;

  // The vertex buffer.
  const auto *vertex_configuration = vertex_buffer->configuration();
  if (vertex_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the vertex buffer has no configuration"));
  if (!(vertex_configuration->usage & vk::BufferUsageFlagBits::eVertexBuffer))
    return std::unexpected(fail(MeshDrawError::buffer_usage, operation,
                                "the vertex buffer was not created with eVertexBuffer"));
  if (vertex_offset % 4 != 0)
    return std::unexpected(
        fail(MeshDrawError::buffer_range_out_of_bounds, operation,
             "the vertex offset is " + std::to_string(vertex_offset) + ", not a multiple of 4"));
  if (!rangeFits(vertex_configuration->size, vertex_offset, mesh.vertex_count, mesh.binding.stride))
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                std::to_string(mesh.vertex_count) + " vertices of " +
                                    std::to_string(mesh.binding.stride) + " bytes at offset " +
                                    std::to_string(vertex_offset) + " do not fit a buffer of " +
                                    std::to_string(vertex_configuration->size) + " bytes"));

  // The index buffer, present exactly when the mesh is indexed.
  if (mesh.indexed() != (index_buffer != nullptr))
    return std::unexpected(fail(MeshDrawError::index_buffer_mismatch, operation,
                                mesh.indexed() ? "the mesh is indexed and there is no index buffer"
                                               : "the mesh is not indexed and there is an index "
                                                 "buffer"));
  if (mesh.indexed()) {
    if (!index_buffer->valid())
      return std::unexpected(
          fail(MeshDrawError::null_resource, operation, "the index buffer is moved-from"));
    const auto *index_configuration = index_buffer->configuration();
    if (index_configuration == nullptr)
      return std::unexpected(
          fail(MeshDrawError::null_resource, operation, "the index buffer has no configuration"));
    if (!(index_configuration->usage & vk::BufferUsageFlagBits::eIndexBuffer))
      return std::unexpected(fail(MeshDrawError::buffer_usage, operation,
                                  "the index buffer was not created with eIndexBuffer"));
    const std::uint32_t element = indexBytes(mesh.index_type);
    if (index_offset % element != 0)
      return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                  "the index offset is " + std::to_string(index_offset) +
                                      ", not a multiple of " + std::to_string(element)));
    if (!rangeFits(index_configuration->size, index_offset, mesh.index_count, element))
      return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                  std::to_string(mesh.index_count) + " indices of " +
                                      std::to_string(element) + " bytes at offset " +
                                      std::to_string(index_offset) + " do not fit a buffer of " +
                                      std::to_string(index_configuration->size) + " bytes"));
  }

  return {};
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

namespace {

bool validPlacement(MeshDataPlacement placement) noexcept {
  return placement == MeshDataPlacement::push_full ||
         placement == MeshDataPlacement::push_compact || placement == MeshDataPlacement::uniform;
}

terreate::Error badPlacement(const char *operation) {
  return fail(MeshDrawError::invalid_request, operation,
              "placement is not an enumerator: say where the per-draw data lives");
}

constexpr vk::ShaderStageFlags vertex_and_fragment =
    vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;

} // namespace

auto meshFrameDescriptorSetLayoutDescription(MeshDataPlacement placement)
    -> terreate::Result<graphics::DescriptorSetLayoutDescription> {
  if (!validPlacement(placement))
    return std::unexpected(badPlacement("meshFrameDescriptorSetLayoutDescription"));
  graphics::DescriptorSetLayoutDescription description;
  description.bindings = {
      {mesh_frame_descriptor_binding, vk::DescriptorType::eUniformBuffer, 1, vertex_and_fragment}};
  if (placement == MeshDataPlacement::uniform)
    description.bindings.push_back({mesh_draw_descriptor_binding,
                                    vk::DescriptorType::eUniformBufferDynamic, 1,
                                    vk::ShaderStageFlagBits::eVertex});
  return description;
}

auto meshPushConstantRanges(MeshDataPlacement placement)
    -> terreate::Result<std::vector<vk::PushConstantRange>> {
  switch (placement) {
  case MeshDataPlacement::push_full:
    return std::vector<vk::PushConstantRange>{
        vk::PushConstantRange{vertex_and_fragment, 0, mesh_push_constant_bytes}};
  case MeshDataPlacement::push_compact:
    return std::vector<vk::PushConstantRange>{vk::PushConstantRange{
        vk::ShaderStageFlagBits::eVertex, 0, mesh_compact_push_constant_bytes}};
  case MeshDataPlacement::uniform:
    return std::vector<vk::PushConstantRange>{};
  }
  return std::unexpected(badPlacement("meshPushConstantRanges"));
}

auto meshFreePushConstantSpace(MeshDataPlacement placement, std::uint32_t max_push_constants_size)
    -> terreate::Result<MeshPushConstantSpace> {
  std::uint32_t used = 0;
  switch (placement) {
  case MeshDataPlacement::push_full:
    used = mesh_push_constant_bytes;
    break;
  case MeshDataPlacement::push_compact:
    used = mesh_compact_push_constant_bytes;
    break;
  case MeshDataPlacement::uniform:
    break;
  default:
    return std::unexpected(badPlacement("meshFreePushConstantSpace"));
  }
  if (placement == MeshDataPlacement::push_full || used >= max_push_constants_size)
    return MeshPushConstantSpace{used, 0};
  return MeshPushConstantSpace{used, max_push_constants_size - used};
}

namespace {

// The helper's own range(s) followed by the application's, after checking the application's.
terreate::Result<graphics::PipelineLayoutDescription>
buildPipelineLayoutDescription(const char *operation, std::vector<vk::PushConstantRange> helper,
                               std::span<const vk::PushConstantRange> application_ranges,
                               std::uint32_t max_push_constants_size) {
  const auto bad = [&](const std::string &detail) {
    return std::unexpected(fail(MeshDrawError::invalid_push_range, operation, detail));
  };
  for (const auto &used : helper) {
    if (std::uint64_t{used.offset} + used.size > max_push_constants_size)
      return bad("the helper's own push-constant range does not fit the limit of " +
                 std::to_string(max_push_constants_size) + " bytes");
  }
  const auto overlaps = [](const vk::PushConstantRange &a, const vk::PushConstantRange &b) {
    return a.offset < b.offset + b.size && b.offset < a.offset + a.size;
  };
  for (std::size_t i = 0; i < application_ranges.size(); ++i) {
    const vk::PushConstantRange &range = application_ranges[i];
    const std::string name = "application range " + std::to_string(i);
    if (!range.stageFlags || range.size == 0 || range.size % 4 != 0 || range.offset % 4 != 0)
      return bad(name +
                 " needs stages, a size above 0 and a size and offset that are multiples of 4");
    if (std::uint64_t{range.offset} + range.size > max_push_constants_size)
      return bad(name + " is beyond the push-constant limit of " +
                 std::to_string(max_push_constants_size) + " bytes");
    for (const auto &used : helper) {
      if (overlaps(range, used))
        return bad(name + " shares bytes with the helper's push-constant range");
      if (range.stageFlags & used.stageFlags)
        return bad(name + " names a stage that the helper's range already has (Vulkan allows one "
                          "push-constant range per stage)");
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (range.stageFlags & application_ranges[j].stageFlags)
        return bad(name + " shares a stage with range " + std::to_string(j) +
                   " (Vulkan allows one push-constant range per stage)");
    }
  }
  graphics::PipelineLayoutDescription description;
  description.push_constant_ranges = std::move(helper);
  description.push_constant_ranges.insert(description.push_constant_ranges.end(),
                                          application_ranges.begin(), application_ranges.end());
  return description;
}

} // namespace

auto meshPipelineLayoutDescription(MeshDataPlacement placement,
                                   std::span<const vk::PushConstantRange> application_ranges,
                                   std::uint32_t max_push_constants_size)
    -> terreate::Result<graphics::PipelineLayoutDescription> {
  constexpr const char *operation = "meshPipelineLayoutDescription";
  auto helper = meshPushConstantRanges(placement);
  if (!helper)
    return std::unexpected(helper.error());
  if (placement == MeshDataPlacement::push_full && !application_ranges.empty())
    return std::unexpected(
        fail(MeshDrawError::invalid_push_range, operation,
             "push_full uses all 128 bytes and both shader stages of the push constants: no room "
             "for application ranges"));
  return buildPipelineLayoutDescription(operation, std::move(*helper), application_ranges,
                                        max_push_constants_size);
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

namespace {

bool validBlend(MeshBlend blend) noexcept {
  return blend == MeshBlend::opaque || blend == MeshBlend::alpha_blended;
}

// What every mesh pipeline description has, instanced or not (the vertex input of `mesh` only).
struct BaseRequest {
  vk::Format color_format;
  vk::Format depth_format;
  MeshBlend blend;
  vk::CullModeFlags cull_mode;
  bool reversed_z;
};

graphics::GraphicsPipelineDescription basePipelineDescription(const graphics::MeshDrawInfo &mesh,
                                                              const BaseRequest &request) {
  const auto [color_format, depth_format, blend, cull_mode, reversed_z] = request;
  graphics::GraphicsPipelineDescription description;
  description.vertex_entry_point = mesh_shader_entry_point;
  description.fragment_entry_point = mesh_shader_entry_point;
  mesh.applyTo(description);
  description.primitive_restart = false;
  description.cull_mode = cull_mode;
  description.front_face = vk::FrontFace::eCounterClockwise;
  const bool has_depth = depth_format != vk::Format::eUndefined;
  description.depth_test_enable = has_depth;
  description.depth_write_enable = has_depth && blend == MeshBlend::opaque;
  description.depth_compare_op = reversed_z ? vk::CompareOp::eGreater : vk::CompareOp::eLess;
  description.depth_attachment_format = depth_format;
  description.color_attachment_formats = {color_format};
  description.color_blend_attachments = {blend == MeshBlend::opaque
                                             ? meshOpaqueBlendAttachmentState()
                                             : meshAlphaBlendAttachmentState()};
  return description;
}

} // namespace

auto meshPipelineDescription(const graphics::MeshDrawInfo &mesh, const MeshPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription> {
  constexpr const char *operation = "meshPipelineDescription";
  if (request.color_format == vk::Format::eUndefined)
    return std::unexpected(fail(MeshDrawError::invalid_request, operation,
                                "color_format is undefined: say what the colour attachment is"));
  if (!validPlacement(request.placement))
    return std::unexpected(badPlacement(operation));
  if (request.shading != MeshShading::unlit && request.shading != MeshShading::lambert)
    return std::unexpected(
        fail(MeshDrawError::invalid_request, operation, "shading is not an enumerator"));
  if (!validBlend(request.blend))
    return std::unexpected(
        fail(MeshDrawError::invalid_request, operation, "blend is not an enumerator"));
  if (const auto valid = validateMeshForPreset(mesh, request.shading, request.vertex_color); !valid)
    return std::unexpected(valid.error());
  return basePipelineDescription(mesh, {request.color_format, request.depth_format, request.blend,
                                        request.cull_mode, request.reversed_z});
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

auto meshDrawUniformBufferDescription(std::uint32_t slot_count, std::uint32_t slot_bytes)
    -> terreate::Result<graphics::BufferDescription> {
  const auto bytes = meshDrawUniformBufferBytes(slot_count, slot_bytes);
  if (!bytes)
    return std::unexpected(bytes.error());
  graphics::BufferDescription description;
  description.size = *bytes;
  description.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  return description;
}

auto meshDrawDescriptorWrite(const graphics::Buffer &buffer)
    -> graphics::DescriptorWriteDescription {
  return graphics::bufferWrite(mesh_draw_descriptor_binding,
                               vk::DescriptorType::eUniformBufferDynamic, buffer, 0,
                               mesh_draw_uniform_bytes);
}

auto updateMeshDrawDescriptor(const graphics::Device &device,
                              const graphics::DescriptorSetLayout &layout,
                              const graphics::DescriptorSet &set, const graphics::Buffer &buffer)
    -> terreate::Result<void> {
  const std::array<graphics::DescriptorWriteDescription, 1> writes{meshDrawDescriptorWrite(buffer)};
  return graphics::updateDescriptorSet(device, layout, set, writes);
}

auto writeMeshDrawUniforms(graphics::Buffer &buffer, std::uint32_t slot_index,
                           std::uint32_t slot_bytes, const MeshDrawUniforms &draw)
    -> terreate::Result<void> {
  constexpr const char *operation = "writeMeshDrawUniforms";
  const auto *configuration = buffer.valid() ? buffer.configuration() : nullptr;
  if (configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the uniform buffer is null or moved-from"));
  const std::uint64_t offset = std::uint64_t{slot_index} * slot_bytes;
  if (slot_bytes < mesh_draw_uniform_bytes ||
      offset + mesh_draw_uniform_bytes > configuration->size)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                "the slot does not lie inside the buffer"));
  const bool was_mapped = buffer.mapped();
  void *target = buffer.mappedData();
  if (!was_mapped) {
    const auto mapped = buffer.map();
    if (!mapped)
      return std::unexpected(mapped.error());
    target = *mapped;
  }
  const auto packed =
      packMeshDrawUniformSlot(std::span<std::byte>{static_cast<std::byte *>(target),
                                                   static_cast<std::size_t>(configuration->size)},
                              slot_index, slot_bytes, draw);
  const auto flushed = packed ? buffer.flush(offset, mesh_draw_uniform_bytes) : packed;
  if (!was_mapped) {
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
  if (!validPlacement(params.placement))
    return std::unexpected(badPlacement(operation));
  const graphics::MeshDrawInfo &mesh = *params.mesh;
  if (const auto geometry =
          validateMeshGeometry(mesh, params.vertex_buffer, params.vertex_offset,
                               params.index_buffer, params.index_offset, operation);
      !geometry)
    return geometry;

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

  // The layout: the helper's push-constant range among the ranges (the application may add its
  // own), and set 0 with the frame uniform buffer at binding 0 (and, for `uniform`, the dynamic
  // per-draw buffer at binding 1).
  const auto *layout_configuration = params.layout->configuration();
  if (layout_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the pipeline layout has no configuration"));
  const auto &ranges = layout_configuration->effective.push_constant_ranges;
  const auto wanted_ranges = meshPushConstantRanges(params.placement);
  if (!wanted_ranges)
    return std::unexpected(wanted_ranges.error());
  const bool ranges_ok =
      std::ranges::all_of(*wanted_ranges, [&](const vk::PushConstantRange &want) {
        return std::ranges::find(ranges, want) != ranges.end();
      });
  bool frame_binding_ok = false;
  bool draw_binding_ok = false;
  bool draw_binding_present = false;
  if (!layout_configuration->set_layout_descriptions.empty()) {
    for (const auto &binding : layout_configuration->set_layout_descriptions[0].bindings) {
      if (binding.binding == mesh_frame_descriptor_binding &&
          binding.descriptor_type == vk::DescriptorType::eUniformBuffer &&
          binding.descriptor_count == 1 &&
          (binding.stage_flags & vertex_and_fragment) == vertex_and_fragment)
        frame_binding_ok = true;
      if (binding.binding == mesh_draw_descriptor_binding) {
        draw_binding_present = true;
        draw_binding_ok = binding.descriptor_type == vk::DescriptorType::eUniformBufferDynamic &&
                          binding.descriptor_count == 1 &&
                          (binding.stage_flags & vk::ShaderStageFlagBits::eVertex);
      }
    }
  }
  const bool uniform = params.placement == MeshDataPlacement::uniform;
  if (!ranges_ok || !frame_binding_ok || (uniform ? !draw_binding_ok : draw_binding_present))
    return std::unexpected(fail(
        MeshDrawError::layout_mismatch, operation,
        "the pipeline layout is not the one of meshPipelineLayoutDescription(placement): set 0 "
        "with the frame uniform buffer at binding 0 (and for `uniform` the dynamic buffer at "
        "binding 1, for the push placements no binding 1) and the push-constant range of "
        "meshPushConstantRanges(placement)"));

  // The per-draw uniform buffer of the `uniform` placement.
  if (uniform) {
    if (params.draw_uniform_buffer == nullptr || !params.draw_uniform_buffer->valid())
      return std::unexpected(fail(MeshDrawError::null_resource, operation,
                                  "the `uniform` placement needs draw_uniform_buffer"));
    const auto *draw_configuration = params.draw_uniform_buffer->configuration();
    if (draw_configuration == nullptr)
      return std::unexpected(fail(MeshDrawError::null_resource, operation,
                                  "the per-draw uniform buffer has no configuration"));
    if (!(draw_configuration->usage & vk::BufferUsageFlagBits::eUniformBuffer))
      return std::unexpected(fail(MeshDrawError::buffer_usage, operation,
                                  "the per-draw buffer was not created with eUniformBuffer"));
    if (params.draw_uniform_offset % 16 != 0 ||
        !rangeFits(draw_configuration->size, params.draw_uniform_offset, 1,
                   mesh_draw_uniform_bytes))
      return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                  "the draw slot at offset " +
                                      std::to_string(params.draw_uniform_offset) +
                                      " is misaligned or does not fit the per-draw buffer"));
  }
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
  const std::array<std::uint32_t, 1> dynamic_offsets{params.draw_uniform_offset};
  const bool uniform = params.placement == MeshDataPlacement::uniform;
  if (const auto bound = graphics::recordBindDescriptorSets(
          device, command, vk::PipelineBindPoint::eGraphics, *params.layout, 0, sets,
          uniform ? std::span<const std::uint32_t>{dynamic_offsets}
                  : std::span<const std::uint32_t>{});
      !bound)
    return bound;

  if (params.placement == MeshDataPlacement::push_full) {
    if (const auto pushed =
            graphics::recordPushConstants(device, command, *params.layout, vertex_and_fragment, 0,
                                          std::as_bytes(std::span{&params.constants, 1}));
        !pushed)
      return pushed;
  } else if (params.placement == MeshDataPlacement::push_compact) {
    if (const auto pushed = graphics::recordPushConstants(
            device, command, *params.layout, vk::ShaderStageFlagBits::eVertex, 0,
            std::as_bytes(std::span{&params.compact_constants, 1}));
        !pushed)
      return pushed;
  }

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

// ---- Instanced draws ------------------------------------------------------------------------

namespace {

bool validSource(MeshInstanceSource source) noexcept {
  return source == MeshInstanceSource::vertex_buffer;
}

terreate::Error badSource(const char *operation) {
  return fail(MeshDrawError::invalid_request, operation,
              "source is not an enumerator: say where the per-instance data lives");
}

// The mesh's vertex input followed by the instance stream.
struct InstancedInput {
  std::vector<vk::VertexInputBindingDescription> bindings;
  std::vector<vk::VertexInputAttributeDescription> attributes;
};

terreate::Result<InstancedInput> instancedVertexInput(const graphics::MeshDrawInfo &mesh,
                                                      MeshInstanceSource source,
                                                      std::uint32_t instance_binding,
                                                      const char *operation) {
  if (instance_binding == mesh.binding.binding)
    return std::unexpected(fail(MeshDrawError::invalid_request, operation,
                                "the instance binding " + std::to_string(instance_binding) +
                                    " is the mesh's own binding: choose another"));
  constexpr std::uint32_t last_location = mesh_instance_color_location;
  for (const auto &attribute : mesh.attributes) {
    if (attribute.location >= mesh_instance_model_location && attribute.location <= last_location)
      return std::unexpected(fail(MeshDrawError::invalid_mesh_info, operation,
                                  "the mesh has an attribute at location " +
                                      std::to_string(attribute.location) +
                                      ", which the instance attributes (locations " +
                                      std::to_string(mesh_instance_model_location) + " to " +
                                      std::to_string(last_location) + ") use"));
  }
  const auto layout = meshInstanceVertexLayout(source, instance_binding);
  if (!layout)
    return std::unexpected(layout.error());
  InstancedInput input;
  input.bindings.push_back(mesh.binding);
  input.bindings.insert(input.bindings.end(), layout->bindings().begin(), layout->bindings().end());
  input.attributes = mesh.attributes;
  input.attributes.insert(input.attributes.end(), layout->attributes().begin(),
                          layout->attributes().end());
  return input;
}

} // namespace

auto meshInstanceVertexLayout(MeshInstanceSource source, std::uint32_t binding)
    -> terreate::Result<graphics::VertexLayout> {
  if (!validSource(source))
    return std::unexpected(badSource("meshInstanceVertexLayout"));
  constexpr std::uint32_t column_bytes = 16;
  static_assert(offsetof(MeshInstance, model) + (std::size_t{4} * column_bytes) ==
                    offsetof(MeshInstance, base_color),
                "the colour follows the four columns of the model matrix");
  std::array<graphics::VertexAttributeData, 5> attributes{};
  for (std::uint32_t column = 0; column < 4; ++column)
    attributes[column] = {mesh_instance_model_location + column, vk::Format::eR32G32B32A32Sfloat,
                          static_cast<std::uint32_t>(offsetof(MeshInstance, model)) +
                              (column * column_bytes),
                          column_bytes};
  attributes[4] = {mesh_instance_color_location, vk::Format::eR32G32B32A32Sfloat,
                   static_cast<std::uint32_t>(offsetof(MeshInstance, base_color)), column_bytes};
  return graphics::makeVertexLayout(
      sizeof(MeshInstance), graphics::VertexBindingSpec{binding, vk::VertexInputRate::eInstance},
      attributes);
}

auto meshInstancedFrameDescriptorSetLayoutDescription(MeshInstanceSource source)
    -> terreate::Result<graphics::DescriptorSetLayoutDescription> {
  if (!validSource(source))
    return std::unexpected(badSource("meshInstancedFrameDescriptorSetLayoutDescription"));
  graphics::DescriptorSetLayoutDescription description;
  description.bindings = {
      {mesh_frame_descriptor_binding, vk::DescriptorType::eUniformBuffer, 1, vertex_and_fragment}};
  return description;
}

auto meshInstancedPipelineLayoutDescription(
    MeshInstanceSource source, std::span<const vk::PushConstantRange> application_ranges,
    std::uint32_t max_push_constants_size)
    -> terreate::Result<graphics::PipelineLayoutDescription> {
  constexpr const char *operation = "meshInstancedPipelineLayoutDescription";
  if (!validSource(source))
    return std::unexpected(badSource(operation));
  return buildPipelineLayoutDescription(operation, {}, application_ranges, max_push_constants_size);
}

auto meshInstancedPipelineDescription(const graphics::MeshDrawInfo &mesh,
                                      const MeshInstancedPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription> {
  constexpr const char *operation = "meshInstancedPipelineDescription";
  if (request.color_format == vk::Format::eUndefined)
    return std::unexpected(fail(MeshDrawError::invalid_request, operation,
                                "color_format is undefined: say what the colour attachment is"));
  if (!validSource(request.source))
    return std::unexpected(badSource(operation));
  if (request.shading != MeshShading::unlit && request.shading != MeshShading::lambert)
    return std::unexpected(
        fail(MeshDrawError::invalid_request, operation, "shading is not an enumerator"));
  if (!validBlend(request.blend))
    return std::unexpected(
        fail(MeshDrawError::invalid_request, operation, "blend is not an enumerator"));
  if (const auto valid = validateMeshForPreset(mesh, request.shading, request.vertex_color); !valid)
    return std::unexpected(valid.error());
  auto input = instancedVertexInput(mesh, request.source, request.instance_binding, operation);
  if (!input)
    return std::unexpected(input.error());
  auto description =
      basePipelineDescription(mesh, {request.color_format, request.depth_format, request.blend,
                                     request.cull_mode, request.reversed_z});
  description.vertex_bindings = std::move(input->bindings);
  description.vertex_attributes = std::move(input->attributes);
  return description;
}

auto meshInstanceBufferDescription(MeshInstanceSource source, std::uint64_t instance_capacity)
    -> terreate::Result<graphics::BufferDescription> {
  if (!validSource(source))
    return std::unexpected(badSource("meshInstanceBufferDescription"));
  const auto bytes = meshInstanceBufferBytes(instance_capacity);
  if (!bytes)
    return std::unexpected(bytes.error());
  graphics::BufferDescription description;
  description.size = *bytes;
  description.usage = vk::BufferUsageFlagBits::eVertexBuffer;
  description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  return description;
}

auto writeMeshInstances(graphics::Buffer &buffer, std::uint64_t first_instance,
                        std::span<const MeshInstance> instances) -> terreate::Result<void> {
  constexpr const char *operation = "writeMeshInstances";
  const auto *configuration = buffer.valid() ? buffer.configuration() : nullptr;
  if (configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the instance buffer is null or moved-from"));
  if (instances.empty())
    return {};
  const bool fits =
      first_instance <= std::numeric_limits<std::uint64_t>::max() / mesh_instance_bytes &&
      rangeFits(configuration->size, first_instance * mesh_instance_bytes, instances.size(),
                mesh_instance_bytes);
  if (!fits)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                std::to_string(instances.size()) + " instances from element " +
                                    std::to_string(first_instance) + " do not fit a buffer of " +
                                    std::to_string(configuration->size) + " bytes"));
  const std::uint64_t offset = first_instance * mesh_instance_bytes;
  const std::uint64_t bytes = std::uint64_t{instances.size()} * mesh_instance_bytes;
  const bool was_mapped = buffer.mapped();
  void *target = buffer.mappedData();
  if (!was_mapped) {
    const auto mapped = buffer.map();
    if (!mapped)
      return std::unexpected(mapped.error());
    target = *mapped;
  }
  const auto packed =
      packMeshInstances(std::span<std::byte>{static_cast<std::byte *>(target),
                                             static_cast<std::size_t>(configuration->size)},
                        first_instance, instances);
  const auto flushed = packed ? buffer.flush(offset, bytes) : packed;
  if (!was_mapped) {
    const auto unmapped = buffer.unmap();
    if (flushed && !unmapped)
      return unmapped;
  }
  return flushed;
}

auto validateMeshInstancedDraw(const MeshInstancedDrawParams &params) -> terreate::Result<void> {
  constexpr const char *operation = "validateMeshInstancedDraw";
  if (params.pipeline == nullptr || !params.pipeline->valid() || params.layout == nullptr ||
      !params.layout->valid() || params.frame_set == nullptr || !params.frame_set->valid() ||
      params.mesh == nullptr || params.vertex_buffer == nullptr || !params.vertex_buffer->valid() ||
      params.instance_buffer == nullptr || !params.instance_buffer->valid())
    return std::unexpected(fail(MeshDrawError::null_resource, operation,
                                "pipeline, layout, frame_set, mesh, vertex_buffer and "
                                "instance_buffer must all be non-null and valid"));
  if (!validSource(params.source))
    return std::unexpected(badSource(operation));
  if (params.instance_count == 0)
    return std::unexpected(fail(MeshDrawError::invalid_request, operation,
                                "instance_count is 0: do not record an empty draw"));
  const graphics::MeshDrawInfo &mesh = *params.mesh;
  if (const auto geometry =
          validateMeshGeometry(mesh, params.vertex_buffer, params.vertex_offset,
                               params.index_buffer, params.index_offset, operation);
      !geometry)
    return geometry;
  const auto input = instancedVertexInput(mesh, params.source, params.instance_binding, operation);
  if (!input)
    return std::unexpected(input.error());

  // The instance buffer: the elements first_instance .. first_instance + count - 1 counted from
  // instance_offset must lie inside it (the vertex fetch of element i reads
  // instance_offset + i * stride).
  const auto *instance_configuration = params.instance_buffer->configuration();
  if (instance_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the instance buffer has no configuration"));
  if (!(instance_configuration->usage & vk::BufferUsageFlagBits::eVertexBuffer))
    return std::unexpected(fail(MeshDrawError::buffer_usage, operation,
                                "the instance buffer was not created with eVertexBuffer"));
  if (params.instance_offset % 4 != 0)
    return std::unexpected(fail(MeshDrawError::buffer_range_out_of_bounds, operation,
                                "the instance offset is " + std::to_string(params.instance_offset) +
                                    ", not a multiple of 4"));
  const std::uint64_t elements = std::uint64_t{params.first_instance} + params.instance_count;
  if (!rangeFits(instance_configuration->size, params.instance_offset, elements,
                 mesh_instance_bytes))
    return std::unexpected(fail(
        MeshDrawError::buffer_range_out_of_bounds, operation,
        "instances " + std::to_string(params.first_instance) + " to " +
            std::to_string(elements - 1) + " of " + std::to_string(mesh_instance_bytes) +
            " bytes from offset " + std::to_string(params.instance_offset) +
            " do not fit a buffer of " + std::to_string(instance_configuration->size) + " bytes"));

  // The pipeline: the mesh's vertex input followed by the instance stream, and the mesh's topology.
  const auto *pipeline_configuration = params.pipeline->configuration();
  if (pipeline_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the pipeline has no configuration"));
  const auto &effective = pipeline_configuration->effective;
  if (!std::ranges::equal(effective.vertex_bindings, input->bindings) ||
      !std::ranges::equal(effective.vertex_attributes, input->attributes) ||
      effective.topology != mesh.topology)
    return std::unexpected(
        fail(MeshDrawError::pipeline_vertex_input_mismatch, operation,
             "the pipeline's vertex input or topology is not the mesh's with the instance stream: "
             "build the pipeline from meshInstancedPipelineDescription(mesh, ...) with the same "
             "instance binding"));

  // The layout: set 0 with the frame uniform buffer at binding 0 and nothing at binding 1; the
  // helper has no push-constant range here and the application's own are fine.
  const auto *layout_configuration = params.layout->configuration();
  if (layout_configuration == nullptr)
    return std::unexpected(
        fail(MeshDrawError::null_resource, operation, "the pipeline layout has no configuration"));
  bool frame_binding_ok = false;
  bool draw_binding_present = false;
  if (!layout_configuration->set_layout_descriptions.empty()) {
    for (const auto &binding : layout_configuration->set_layout_descriptions[0].bindings) {
      if (binding.binding == mesh_frame_descriptor_binding &&
          binding.descriptor_type == vk::DescriptorType::eUniformBuffer &&
          binding.descriptor_count == 1 &&
          (binding.stage_flags & vertex_and_fragment) == vertex_and_fragment)
        frame_binding_ok = true;
      if (binding.binding == mesh_draw_descriptor_binding)
        draw_binding_present = true;
    }
  }
  if (!frame_binding_ok || draw_binding_present)
    return std::unexpected(fail(
        MeshDrawError::layout_mismatch, operation,
        "the pipeline layout is not the one of meshInstancedPipelineLayoutDescription: set 0 with "
        "the frame uniform buffer at binding 0, no binding 1 (the layout of a `uniform` placement "
        "does not fit an instanced draw)"));
  return {};
}

auto recordMeshInstancedDraw(const graphics::Device &device, const graphics::CommandBuffer &command,
                             const graphics::RenderingScope &scope,
                             const MeshInstancedDrawParams &params) -> terreate::Result<void> {
  if (const auto valid = validateMeshInstancedDraw(params); !valid)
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

  const std::array<graphics::VertexBufferBinding, 1> vertex_buffers{
      graphics::VertexBufferBinding{params.vertex_buffer, params.vertex_offset}};
  if (const auto bound = graphics::recordBindVertexBuffers(device, command, mesh.binding.binding,
                                                           vertex_buffers, state);
      !bound)
    return bound;
  const std::array<graphics::VertexBufferBinding, 1> instance_buffers{
      graphics::VertexBufferBinding{params.instance_buffer, params.instance_offset}};
  if (const auto bound = graphics::recordBindVertexBuffers(device, command, params.instance_binding,
                                                           instance_buffers, state);
      !bound)
    return bound;

  if (!mesh.indexed())
    return graphics::recordDraw(device, command, scope, state, mesh.vertex_count,
                                params.instance_count, 0, params.first_instance);

  if (const auto bound = graphics::recordBindIndexBuffer(
          device, command, *params.index_buffer, params.index_offset, mesh.index_type, state);
      !bound)
    return bound;
  return graphics::recordDrawIndexed(device, command, scope, state, mesh.index_count,
                                     params.instance_count, 0, 0, params.first_instance);
}

} // namespace terreate::integration::rendering_graphics
