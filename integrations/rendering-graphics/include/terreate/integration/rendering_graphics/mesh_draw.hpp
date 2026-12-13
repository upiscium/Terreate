#ifndef TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_DRAW_HPP
#define TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_DRAW_HPP

#include <cstdint>
#include <system_error>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/descriptor_write.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/mesh_draw_info.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>

/// The drawing half of the explicit mesh renderer of #287: the descriptions the application builds
/// its pipeline from, the per-frame uniform buffer, and ONE validated draw recorder. Everything is
/// explicit data or a single recorder; there is no owner, no hidden state, no pipeline creation,
/// no submit, no wait, no barrier, no draw order and no scene. The application keeps the shaders,
/// the pipelines, the descriptor sets, the buffers, the order and the timing, and any of it can be
/// replaced by native Vulkan (the descriptions are plain editable values, the recorder is a
/// sequence of public Graphics recorders).
///
/// What the application does (the draw is the last step):
/// 1. The mesh as buffers and a `graphics::MeshDrawInfo` (for the CPU `asset::MeshData` that is
///    `asset_graphics::uploadMeshBlocking` or `submitMeshUpload`, then `meshDrawInfo(plan)`; any
///    other source of a vertex buffer works as well).
/// 2. `createMeshShaderModule` for `meshVertexShaderFor(...)` and `meshFragmentShaderFor(...)`.
/// 3. `meshFrameDescriptorSetLayoutDescription` -> `graphics::createDescriptorSetLayout`, and
///    `meshPipelineLayoutDescription` -> `graphics::createPipelineLayout` with that set layout.
/// 4. `meshPipelineDescription(info, request)` (edit it if needed) ->
///    `graphics::createGraphicsPipeline`. One pipeline per mesh vertex layout, shading, blend mode
///    and attachment format.
/// 5. One uniform buffer per frame in flight (`meshFrameBufferDescription`), a descriptor set for
///    it (`updateMeshFrameDescriptor`), written each frame with `writeMeshFrameUniforms`.
/// 6. Per frame, inside the application's own Dynamic Rendering scope with viewport and scissor
///    set: `recordMeshDraw` for every mesh, in the application's order (opaque first, then the
///    alpha-blended ones sorted far to near by the application).
///
/// Coordinate conventions are those of Geometry and Rendering: right-handed world, column-major
/// matrices, a Vulkan clip space (`y` down, depth 0 to 1), and triangles wound counter-clockwise
/// seen from the front (`front_face` is `eCounterClockwise`, the one `GraphicsPipelineDescription`
/// default).
namespace terreate::integration::rendering_graphics {

/// Errors of this header (category `terreate.integration.rendering_graphics.mesh_draw`). The
/// errors of the Graphics recorders that `recordMeshDraw` calls are returned unchanged.
enum class MeshDrawError : std::uint8_t {
  /// A request is not usable: an undefined colour format, a name that is not an enumerator.
  invalid_request = 1,
  /// The `MeshDrawInfo` is not self-consistent: no vertices, not exactly the one per-vertex
  /// binding of a stream, a zero stride, no attributes, an index count with a type that is not
  /// `eUint16` or `eUint32` (or an index type without indices), an attribute on another binding.
  invalid_mesh_info,
  /// The topology cannot be drawn by these shaders: a point list (the shader writes no point
  /// size), adjacency topologies and patch lists.
  unsupported_topology,
  /// The preset reads an attribute the mesh does not have, or has in another format: position
  /// (location 0) and, for lambert, the normal (1) must be float32 with three or four
  /// components; the colour (3), when `vertex_color` is set, float32 with three or four.
  missing_attribute,
  /// A pipeline, layout, descriptor set or buffer is null or moved-from, or the mesh info is
  /// missing.
  null_resource,
  /// The vertex buffer was not created with `eVertexBuffer` usage, or the index buffer with
  /// `eIndexBuffer`.
  buffer_usage,
  /// The vertex or index range is beyond its buffer (or does not fit 64 bits), or an offset is
  /// misaligned (a multiple of 4 for the vertex buffer, of the index size for the index buffer).
  buffer_range_out_of_bounds,
  /// The mesh is indexed and there is no index buffer, or it is not indexed and there is one.
  index_buffer_mismatch,
  /// The pipeline's vertex input or topology is not the mesh's.
  pipeline_vertex_input_mismatch,
  /// The pipeline layout is not the one of `meshPipelineLayoutDescription` with the set layout of
  /// `meshFrameDescriptorSetLayoutDescription` as set 0.
  layout_mismatch,
};

[[nodiscard]] auto mesh_draw_error_category() noexcept -> const std::error_category &;
[[nodiscard]] auto make_error_code(MeshDrawError error) noexcept -> std::error_code;

// ---- Shader modules ---------------------------------------------------------------------------

/// `graphics::SpirvBinary::fromWords(meshShaderSpirv(shader))` and `graphics::createShaderModule`:
/// the two calls every use repeats. Errors are those of the two calls, unchanged;
/// `invalid_request` for a value that is not a `MeshShader` enumerator.
[[nodiscard]] auto createMeshShaderModule(const graphics::Device &device, MeshShader shader)
    -> terreate::Result<graphics::ShaderModule>;

// ---- Descriptions of the pipeline's state -------------------------------------------------------

/// The binding of the frame uniforms in the descriptor set: set 0, binding 0.
inline constexpr std::uint32_t mesh_frame_descriptor_binding = 0;

/// The descriptor set layout of the mesh shaders: ONE binding (`mesh_frame_descriptor_binding`), a
/// uniform buffer, count 1, stages vertex and fragment. Plain data: edit it before
/// `graphics::createDescriptorSetLayout` if needed.
[[nodiscard]] auto meshFrameDescriptorSetLayoutDescription()
    -> graphics::DescriptorSetLayoutDescription;

/// The push-constant ranges of the mesh shaders: ONE range, stages vertex and fragment, offset 0,
/// `mesh_push_constant_bytes` (128) bytes: the `MeshPushConstants` struct.
[[nodiscard]] auto meshPushConstantRanges() -> std::vector<vk::PushConstantRange>;

/// `graphics::PipelineLayoutDescription` holding `meshPushConstantRanges()`. The set layout is
/// passed to `graphics::createPipelineLayout` separately, as for every pipeline layout.
[[nodiscard]] auto meshPipelineLayoutDescription() -> graphics::PipelineLayoutDescription;

/// How a pipeline writes colour and depth.
enum class MeshBlend : std::uint8_t {
  /// Blending off, colour written as is, depth test AND write on (when the request has a depth
  /// format). For everything that is not see-through.
  opaque,
  /// Straight-alpha blending (`SRC_ALPHA`, `ONE_MINUS_SRC_ALPHA`, `ADD` for colour; `ONE`,
  /// `ONE_MINUS_SRC_ALPHA` for alpha) with depth test on and depth WRITE off, so that a see-through
  /// surface is hidden by opaque ones but does not hide what lies behind it. The result depends on
  /// the draw order, which stays the application's: draw opaque meshes first, then these far to
  /// near. This preset sorts and batches nothing.
  alpha_blended,
};

/// The blend state of `MeshBlend::opaque`: blending off, write mask RGBA.
[[nodiscard]] auto meshOpaqueBlendAttachmentState() -> vk::PipelineColorBlendAttachmentState;
/// The blend state of `MeshBlend::alpha_blended`.
[[nodiscard]] auto meshAlphaBlendAttachmentState() -> vk::PipelineColorBlendAttachmentState;

/// What `meshPipelineDescription` needs from the application. The colour format has no default: a
/// request with an undefined one is refused.
struct MeshPipelineRequest {
  /// The preset. `lambert` needs the mesh's normal (location 1).
  MeshShading shading = MeshShading::unlit;
  /// Whether the shader reads the mesh's colour (location 3) and multiplies it into the base
  /// colour. `true` needs the attribute in the mesh; `false` ignores it even if the mesh has it.
  bool vertex_color = false;
  /// The format of colour attachment 0 of the Dynamic Rendering scope the pipeline is used in.
  vk::Format color_format = vk::Format::eUndefined;
  /// The depth attachment format of that scope, or `eUndefined` for none (then depth test and
  /// write are off whatever the blend mode says).
  vk::Format depth_format = vk::Format::eUndefined;
  /// The blend and depth-write preset.
  MeshBlend blend = MeshBlend::opaque;
  /// Which faces are not drawn. The default is back faces (counter-clockwise front faces, as the
  /// procedural shapes and glTF wind their triangles); `eNone` draws both sides (the lambert
  /// preset does not flip the normal of a back face).
  vk::CullModeFlags cull_mode = vk::CullModeFlagBits::eBack;
  /// The depth convention of the View the frame uniforms come from
  /// (`rendering::ProjectionOptions::reversed_z`): `true` compares with `eGreater`, `false` with
  /// `eLess`. The depth attachment's clear value is the application's (1 for `eLess`, 0 for
  /// `eGreater`).
  bool reversed_z = false;
};

/// Pure CPU check that the mesh gives what the preset reads, with the errors documented at
/// `MeshDrawError`: `invalid_mesh_info`, `unsupported_topology`, `missing_attribute`. Needs no
/// device; `meshPipelineDescription` runs it first.
[[nodiscard]] auto validateMeshForPreset(const graphics::MeshDrawInfo &mesh, MeshShading shading,
                                         bool vertex_color) -> terreate::Result<void>;

/// A partly filled `graphics::GraphicsPipelineDescription` for the mesh shaders of `request`: the
/// entry points (`mesh_shader_entry_point`), the vertex input and topology of `mesh`
/// (`MeshDrawInfo::applyTo`), no primitive restart, `request.cull_mode` with counter-clockwise
/// front faces, one colour attachment of `request.color_format` with the blend state of
/// `request.blend`, the depth attachment `request.depth_format` with test on, write on for
/// `opaque` and off for `alpha_blended`, and the compare op for `request.reversed_z`. The shader
/// modules, the pipeline layout and the pipeline cache are the application's: they are arguments
/// of `graphics::createGraphicsPipeline`, not part of the description. Viewport and scissor are
/// dynamic in every Graphics pipeline (set them before drawing).
/// Errors: `invalid_request` for an undefined colour format or a request member that is not an
/// enumerator, then those of `validateMeshForPreset`.
[[nodiscard]] auto meshPipelineDescription(const graphics::MeshDrawInfo &mesh,
                                           const MeshPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription>;

// ---- The frame uniforms -------------------------------------------------------------------------

/// The description of the buffer for one frame's `MeshFrameUniforms`: size
/// `mesh_frame_uniform_bytes`, usage `eUniformBuffer`, host-writable memory
/// (`BufferMemoryIntent::host_sequential_write`). Plain data: edit it before
/// `graphics::createBuffer`. Use one buffer per frame in flight: a buffer the GPU still reads must
/// not be rewritten.
[[nodiscard]] auto meshFrameBufferDescription() -> graphics::BufferDescription;

/// The descriptor write of the frame uniforms: a uniform buffer at binding
/// `mesh_frame_descriptor_binding`, the whole buffer. Only builds a value; the buffer is borrowed
/// and must outlive `graphics::updateDescriptorSet`.
[[nodiscard]] auto meshFrameDescriptorWrite(const graphics::Buffer &buffer)
    -> graphics::DescriptorWriteDescription;

/// Writes `set` (allocated from `layout`, which must be a layout made from
/// `meshFrameDescriptorSetLayoutDescription`) for `buffer`: exactly one
/// `graphics::updateDescriptorSet` with `meshFrameDescriptorWrite(buffer)`. Its preconditions are
/// those of that function (the set is not in use by the GPU). Errors are its
/// `graphics::DescriptorUpdateError` values.
[[nodiscard]] auto updateMeshFrameDescriptor(const graphics::Device &device,
                                             const graphics::DescriptorSetLayout &layout,
                                             const graphics::DescriptorSet &set,
                                             const graphics::Buffer &buffer)
    -> terreate::Result<void>;

/// Copies `uniforms` to the start of `buffer` through its host mapping and flushes it. If the
/// buffer is not mapped it is mapped for the call and unmapped again; a buffer the application
/// mapped (`graphics::Buffer::map`) is used as it is and stays mapped. The buffer must be
/// host-visible and at least `mesh_frame_uniform_bytes` large; the GPU must not be reading it.
/// Errors: `buffer_range_out_of_bounds` for a smaller buffer, `null_resource` for an invalid one,
/// and the `graphics::BufferError` values of `map` and `flush` unchanged (`not_host_visible`).
[[nodiscard]] auto writeMeshFrameUniforms(graphics::Buffer &buffer,
                                          const MeshFrameUniforms &uniforms)
    -> terreate::Result<void>;

// ---- The draw
// -------------------------------------------------------------------------------------

/// Everything `recordMeshDraw` needs. All pointers are borrowed for the call only (the resources
/// themselves must outlive the GPU work), and nothing has a default that hides a decision: a
/// default-constructed value is refused by `validateMeshDraw`.
struct MeshDrawParams {
  /// A pipeline made from `meshPipelineDescription(*mesh, ...)` (its vertex input and topology
  /// must be the mesh's).
  const graphics::GraphicsPipeline *pipeline = nullptr;
  /// The pipeline layout the pipeline was created with: set 0 = the frame set layout, the push
  /// constant range of `meshPushConstantRanges`.
  const graphics::PipelineLayout *layout = nullptr;
  /// The set written by `updateMeshFrameDescriptor` for this frame's uniform buffer.
  const graphics::DescriptorSet *frame_set = nullptr;
  /// The mesh's counts, index type and vertex layout (for example `asset_graphics::meshDrawInfo`).
  const graphics::MeshDrawInfo *mesh = nullptr;
  /// The vertex buffer (`eVertexBuffer` usage) holding `mesh->vertex_count` vertices of
  /// `mesh->binding.stride` bytes from `vertex_offset`.
  const graphics::Buffer *vertex_buffer = nullptr;
  /// Byte offset of the first vertex in `vertex_buffer`; a multiple of 4.
  vk::DeviceSize vertex_offset = 0;
  /// The index buffer (`eIndexBuffer` usage) when `mesh->indexed()`, else null.
  const graphics::Buffer *index_buffer = nullptr;
  /// Byte offset of the first index in `index_buffer`; a multiple of the index size.
  vk::DeviceSize index_offset = 0;
  /// The push constants of this draw (`meshPushConstants`).
  MeshPushConstants constants{};
};

/// Pure CPU validation of `params`, with no device: every pointer non-null and valid
/// (`null_resource`), the mesh info consistent (`invalid_mesh_info`, `unsupported_topology`), the
/// buffers (`buffer_usage`, `buffer_range_out_of_bounds`, `index_buffer_mismatch`), the pipeline's
/// effective vertex input and topology equal to the mesh's (`pipeline_vertex_input_mismatch`) and
/// the layout (`layout_mismatch`). The push constants are not inspected (any 128 bytes are
/// legal). `recordMeshDraw` runs it first.
[[nodiscard]] auto validateMeshDraw(const MeshDrawParams &params) -> terreate::Result<void>;

/// Records the draw of ONE instance of the mesh into `command`, inside `scope` (the application's
/// active Dynamic Rendering instance on `command`), through the stateful Graphics recorders so
/// that the bound pipeline's vertex input and the bound buffers are checked against the draw. In
/// order, and nothing else:
///
/// 1. `graphics::recordBindPipeline` (graphics bind point),
/// 2. `graphics::recordBindDescriptorSets` (set 0 = the frame set),
/// 3. `graphics::recordPushConstants` (`MeshPushConstants`, stages vertex and fragment, offset 0),
/// 4. `graphics::recordBindVertexBuffers` (the mesh's binding, `vertex_offset`),
/// 5. for an indexed mesh `graphics::recordBindIndexBuffer` (`index_offset`, `mesh->index_type`)
///    and `graphics::recordDrawIndexed` (`index_count`, 1 instance, first index 0, vertex offset 0,
///    first instance 0); for another `graphics::recordDraw` (`vertex_count`, 1 instance).
///
/// It OWNS NOTHING and keeps no state (the `GraphicsBindingState` it uses lives for the call). It
/// never begins or ends rendering, sets no viewport or scissor, records no barrier and never
/// submits or waits: call it inside the application's own rendering scope after setting the
/// viewport and the scissor, with the buffers' contents written and made visible to the vertex
/// input and the frame uniforms visible to the shaders. The state it leaves bound (pipeline, set,
/// push constants, vertex and index buffer) is the application's to account for. Several meshes in
/// a row are several calls, each binding what it needs again.
///
/// Errors: `validateMeshDraw` first, before any command is recorded; then the errors of the
/// recorders above, unchanged (a failure there leaves the earlier commands recorded: such an error
/// means the arguments were inconsistent with each other, and the command buffer should not be
/// submitted).
[[nodiscard]] auto recordMeshDraw(const graphics::Device &device,
                                  const graphics::CommandBuffer &command,
                                  const graphics::RenderingScope &scope,
                                  const MeshDrawParams &params) -> terreate::Result<void>;

} // namespace terreate::integration::rendering_graphics

namespace std {
/// Lets MeshDrawError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::rendering_graphics::MeshDrawError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_DRAW_HPP
