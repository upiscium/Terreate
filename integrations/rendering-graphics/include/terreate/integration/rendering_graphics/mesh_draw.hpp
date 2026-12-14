#ifndef TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_DRAW_HPP
#define TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_DRAW_HPP

#include <cstdint>
#include <span>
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
#include <terreate/graphics/vertex_layout.hpp>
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
/// 2. Choose where the per-draw data lives (`MeshDataPlacement`, no default), then
///    `createMeshShaderModule` for `meshVertexShaderFor(...)` and `meshFragmentShaderFor(...)`.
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
/// Instancing (#287 part 2) is a second path with its own pipeline: `MeshInstanceSource`
/// (required), `MeshInstance`, `meshInstanced*Description`, `writeMeshInstances`,
/// `recordMeshInstancedDraw` (see "Instanced draws" below). Grouping draws into instanced draws is
/// the application's job; the draw-order helpers for see-through draws are `rendering::viewDepth`
/// and `rendering::sortByDepth`.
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
  /// An application push-constant range is empty, misaligned, beyond the device limit, or overlaps
  /// the helper's range or another range of the same stages.
  invalid_push_range,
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
/// The binding of the per-draw uniform block (`MeshDataPlacement::uniform` only): set 0, binding 1,
/// a DYNAMIC uniform buffer.
inline constexpr std::uint32_t mesh_draw_descriptor_binding = 1;

/// The descriptor set layout of the mesh shaders for `placement`: binding 0
/// (`mesh_frame_descriptor_binding`), a uniform buffer, count 1, stages vertex and fragment; for
/// `uniform` also binding 1 (`mesh_draw_descriptor_binding`), a dynamic uniform buffer, count 1,
/// vertex stage. Plain data: edit it before `graphics::createDescriptorSetLayout` if needed.
/// `invalid_request` for a `placement` that is not an enumerator (the value 0 is invalid).
[[nodiscard]] auto meshFrameDescriptorSetLayoutDescription(MeshDataPlacement placement)
    -> terreate::Result<graphics::DescriptorSetLayoutDescription>;

/// The push-constant range the mesh shaders of `placement` read: `push_full` ONE range, stages
/// vertex and fragment, offset 0, `mesh_push_constant_bytes` (128) bytes; `push_compact` ONE range,
/// stage vertex, offset 0, `mesh_compact_push_constant_bytes` (80) bytes; `uniform` none (an empty
/// vector). `invalid_request` for a `placement` that is not an enumerator.
[[nodiscard]] auto meshPushConstantRanges(MeshDataPlacement placement)
    -> terreate::Result<std::vector<vk::PushConstantRange>>;

/// The bytes of the push-constant range that the helper does not use and the application may:
/// `[offset, offset + size)`.
struct MeshPushConstantSpace {
  std::uint32_t offset = 0;
  std::uint32_t size = 0;
};

/// What is left of the device's push-constant budget for `placement`: `push_full` nothing (offset
/// 128, size 0), `push_compact` the bytes from 80 to `max_push_constants_size`, `uniform` all of
/// it. `max_push_constants_size` is `VkPhysicalDeviceLimits::maxPushConstantsSize` (at least 128 on
/// every device; pass 128 when in doubt). `invalid_request` for a `placement` that is not an
/// enumerator.
[[nodiscard]] auto meshFreePushConstantSpace(MeshDataPlacement placement,
                                             std::uint32_t max_push_constants_size = 128)
    -> terreate::Result<MeshPushConstantSpace>;

/// `graphics::PipelineLayoutDescription` holding `meshPushConstantRanges(placement)` followed by
/// the application's own ranges `application_ranges`. The set layout is passed to
/// `graphics::createPipelineLayout` separately, as for every pipeline layout.
///
/// The application's ranges are checked: a non-empty stage mask, a size above 0 and a multiple of
/// 4, an offset that is a multiple of 4, `offset + size <= max_push_constants_size`, no byte shared
/// with the helper's range (whatever the stages), and no stage in common with the helper's range
/// or with another application range (Vulkan allows ONE push-constant range per stage, so for
/// `push_compact`, whose range has the vertex stage, an application range may name the fragment
/// stage but not the vertex stage). `push_full` takes no application range at all (it uses both
/// stages and all 128 bytes), and the helper's own range must fit the limit.
/// `MeshDrawError::invalid_push_range` otherwise; `invalid_request` for a `placement` that is not
/// an enumerator. `max_push_constants_size` is the device limit (128 when in doubt, which every
/// device guarantees).
[[nodiscard]] auto
meshPipelineLayoutDescription(MeshDataPlacement placement,
                              std::span<const vk::PushConstantRange> application_ranges = {},
                              std::uint32_t max_push_constants_size = 128)
    -> terreate::Result<graphics::PipelineLayoutDescription>;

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
  /// Where the per-draw data lives: selects nothing in the description itself, but is required and
  /// checked so that the application states it once for the shaders, the layouts and the recorder
  /// (`meshVertexShaderFor(shading, vertex_color, placement)`). No default: 0 is invalid.
  MeshDataPlacement placement{};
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

// ---- The per-draw uniform buffer (MeshDataPlacement::uniform) -------------------------------

/// The description of the buffer for `slot_count` per-draw slots of `slot_bytes` each
/// (`meshDrawUniformSlotBytes`): size `slot_count * slot_bytes`, usage `eUniformBuffer`,
/// host-writable memory. One buffer per frame in flight, like the frame buffer. Errors:
/// `invalid_request` (see `meshDrawUniformBufferBytes`).
[[nodiscard]] auto meshDrawUniformBufferDescription(std::uint32_t slot_count,
                                                    std::uint32_t slot_bytes)
    -> terreate::Result<graphics::BufferDescription>;

/// The descriptor write of the per-draw uniform buffer: a DYNAMIC uniform buffer at binding
/// `mesh_draw_descriptor_binding`, offset 0, range `mesh_draw_uniform_bytes` (one block; the
/// dynamic offset of each draw moves it by whole slots). The buffer is borrowed and must outlive
/// `graphics::updateDescriptorSet`.
[[nodiscard]] auto meshDrawDescriptorWrite(const graphics::Buffer &buffer)
    -> graphics::DescriptorWriteDescription;

/// Writes binding 1 of `set` (made from the `uniform` layout) for `buffer`: one
/// `graphics::updateDescriptorSet` with `meshDrawDescriptorWrite(buffer)`. Like
/// `updateMeshFrameDescriptor`, which writes binding 0 of the same set.
[[nodiscard]] auto updateMeshDrawDescriptor(const graphics::Device &device,
                                            const graphics::DescriptorSetLayout &layout,
                                            const graphics::DescriptorSet &set,
                                            const graphics::Buffer &buffer)
    -> terreate::Result<void>;

/// Copies `draw` into slot `slot_index` of `buffer` (offset `slot_index * slot_bytes`) through its
/// host mapping and flushes that range, with the mapping rules of `writeMeshFrameUniforms`. The GPU
/// must not be reading the buffer. Errors: `buffer_range_out_of_bounds`, `null_resource` and the
/// `graphics::BufferError` values of `map` and `flush` unchanged.
[[nodiscard]] auto writeMeshDrawUniforms(graphics::Buffer &buffer, std::uint32_t slot_index,
                                         std::uint32_t slot_bytes, const MeshDrawUniforms &draw)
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
  /// The pipeline layout the pipeline was created with (`meshPipelineLayoutDescription(placement,
  /// ...)`): set 0 = the set layout of the placement, and the helper's push-constant range (none
  /// for `uniform`); the application's own ranges may be added.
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
  /// Where the per-draw data lives: the placement the shaders, the layouts and the request were
  /// made for. REQUIRED: 0 is invalid (`invalid_request`). `validateMeshDraw` checks that the
  /// layout fits it (`layout_mismatch`); it cannot see which shaders a pipeline has.
  MeshDataPlacement placement{};
  /// `push_full`: the push constants of this draw (`meshPushConstants`).
  MeshPushConstants constants{};
  /// `push_compact`: the push constants of this draw (`meshCompactPushConstants`).
  MeshCompactPushConstants compact_constants{};
  /// `uniform`: the per-draw uniform buffer the set's binding 1 was written for
  /// (`updateMeshDrawDescriptor`), borrowed to check the range (`eUniformBuffer` usage).
  const graphics::Buffer *draw_uniform_buffer = nullptr;
  /// `uniform`: the dynamic offset of this draw's slot (`slot_index * slot_bytes`): a multiple of
  /// the device's `minUniformBufferOffsetAlignment` (Graphics checks that) and of 16, with
  /// `mesh_draw_uniform_bytes` bytes inside `draw_uniform_buffer`.
  std::uint32_t draw_uniform_offset = 0;
};

/// Pure CPU validation of `params`, with no device: every pointer non-null and valid
/// (`null_resource`), the mesh info consistent (`invalid_mesh_info`, `unsupported_topology`), the
/// buffers (`buffer_usage`, `buffer_range_out_of_bounds`, `index_buffer_mismatch`), the pipeline's
/// effective vertex input and topology equal to the mesh's (`pipeline_vertex_input_mismatch`) and
/// the layout for the placement (`layout_mismatch`: the helper's range among the push-constant
/// ranges, and for `uniform` binding 1 a dynamic uniform buffer), and for `uniform` the per-draw
/// buffer and offset (`buffer_usage`, `buffer_range_out_of_bounds`). The push-constant values are
/// not inspected (any bytes are legal). `recordMeshDraw` runs it first.
[[nodiscard]] auto validateMeshDraw(const MeshDrawParams &params) -> terreate::Result<void>;

/// Records the draw of ONE instance of the mesh into `command`, inside `scope` (the application's
/// active Dynamic Rendering instance on `command`), through the stateful Graphics recorders so
/// that the bound pipeline's vertex input and the bound buffers are checked against the draw. In
/// order, and nothing else:
///
/// 1. `graphics::recordBindPipeline` (graphics bind point),
/// 2. `graphics::recordBindDescriptorSets` (set 0 = the frame set; for `uniform` with the one
/// dynamic
///    offset `draw_uniform_offset`),
/// 3. `graphics::recordPushConstants` (`push_full`: `MeshPushConstants`, stages vertex and
/// fragment,
///    offset 0; `push_compact`: `MeshCompactPushConstants`, stage vertex, offset 0; `uniform`:
///    none),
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

// ---- Instanced draws (MeshInstanceSource) -----------------------------------------------------
//
// ONE draw of many copies of a mesh, each with its own model matrix and base colour. The per-draw
// data of `MeshDataPlacement` does not exist here: everything that varies per draw varies per
// INSTANCE and travels in a second vertex binding (`MeshInstance`, 80 bytes, input rate per
// instance, locations 5 to 9); the per-frame uniform block (view-projection, light) is the same
// as before, so `meshFrameUniforms`, `meshFrameBufferDescription`, `updateMeshFrameDescriptor`
// and `meshFrameDescriptorWrite` are used unchanged. An instanced pipeline is a SEPARATE pipeline
// (its own vertex shader blob, its own vertex input and layout) made from the descriptions below;
// the pipeline of a non-instanced draw cannot draw instances and vice versa.
//
// What stays the application's: which meshes share an instanced draw (grouping the draws of one
// mesh and one pipeline into one instance buffer is the application's job, there is no batching
// API), the instance buffer's lifetime and its synchronisation, and the draw order. Indirect-draw
// batching is #357.

/// The vertex binding number of the instance buffer unless the request names another. The mesh's
/// own binding is 0 for the default asset plan, so 1 is free; it must differ from the mesh's.
inline constexpr std::uint32_t mesh_instance_default_binding = 1;

/// The vertex input of the instance stream of `source`: binding `binding`, stride
/// `mesh_instance_bytes`, per-INSTANCE rate, and five `R32G32B32A32_SFLOAT` attributes: the four
/// columns of `MeshInstance::model` at locations 5, 6, 7 and 8 (offsets 0, 16, 32, 48) and
/// `MeshInstance::base_color` at location 9 (offset 64). For an application that builds its own
/// pipeline: `graphics::combine` it with the mesh's layout. `invalid_request` for a `source` that
/// is not an enumerator.
[[nodiscard]] auto meshInstanceVertexLayout(MeshInstanceSource source,
                                            std::uint32_t binding = mesh_instance_default_binding)
    -> terreate::Result<graphics::VertexLayout>;

/// The descriptor set layout of the instanced shaders for `source`: binding 0
/// (`mesh_frame_descriptor_binding`), a uniform buffer, count 1, stages vertex and fragment, and
/// nothing else (no per-draw binding). Plain data: edit it before
/// `graphics::createDescriptorSetLayout` if needed. `invalid_request` for a `source` that is not
/// an enumerator.
[[nodiscard]] auto meshInstancedFrameDescriptorSetLayoutDescription(MeshInstanceSource source)
    -> terreate::Result<graphics::DescriptorSetLayoutDescription>;

/// `graphics::PipelineLayoutDescription` for the instanced shaders: NO push-constant range of the
/// helper's (the whole `max_push_constants_size` is free) followed by the application's own
/// ranges, checked as `meshPipelineLayoutDescription` checks them (a non-empty stage mask, a size
/// above 0, offset and size multiples of 4, within the limit, no stage shared between two ranges:
/// `MeshDrawError::invalid_push_range`). `invalid_request` for a `source` that is not an
/// enumerator.
[[nodiscard]] auto meshInstancedPipelineLayoutDescription(
    MeshInstanceSource source, std::span<const vk::PushConstantRange> application_ranges = {},
    std::uint32_t max_push_constants_size = 128)
    -> terreate::Result<graphics::PipelineLayoutDescription>;

/// What `meshInstancedPipelineDescription` needs from the application: `MeshPipelineRequest`
/// without a `placement` (an instanced draw has none) and with the instance source and binding.
struct MeshInstancedPipelineRequest {
  /// Where the per-instance data comes from: required, 0 is invalid. Selects the vertex input of
  /// the description and, for `meshInstancedVertexShaderFor`, the shader blob.
  MeshInstanceSource source{};
  /// The preset, as in `MeshPipelineRequest`.
  MeshShading shading = MeshShading::unlit;
  /// Whether the shader reads the mesh's colour (location 3), as in `MeshPipelineRequest`.
  bool vertex_color = false;
  /// The format of colour attachment 0; undefined is refused.
  vk::Format color_format = vk::Format::eUndefined;
  /// The depth attachment format, or `eUndefined` for none.
  vk::Format depth_format = vk::Format::eUndefined;
  /// The blend and depth-write preset.
  MeshBlend blend = MeshBlend::opaque;
  /// Which faces are not drawn (see `MeshPipelineRequest`).
  vk::CullModeFlags cull_mode = vk::CullModeFlagBits::eBack;
  /// The depth convention of the View (see `MeshPipelineRequest`).
  bool reversed_z = false;
  /// The vertex binding number of the instance buffer; must differ from the mesh's binding.
  std::uint32_t instance_binding = mesh_instance_default_binding;
};

/// A partly filled `graphics::GraphicsPipelineDescription` for an instanced draw: everything
/// `meshPipelineDescription` sets, with the vertex input being the mesh's binding and attributes
/// followed by the instance binding (per-INSTANCE rate, stride `mesh_instance_bytes`) and the
/// attributes at locations 5 to 9 (`meshInstanceVertexLayout`). The shader modules are
/// `meshInstancedVertexShaderFor(shading, vertex_color, source)` and
/// `meshFragmentShaderFor(shading)`; the pipeline layout from
/// `meshInstancedPipelineLayoutDescription`. Errors: `invalid_request` (undefined colour format,
/// a request member that is not an enumerator, an `instance_binding` equal to the mesh's binding),
/// `invalid_mesh_info` (also for a mesh attribute at a location from 5 to 9, which the instance
/// attributes use), then those of `validateMeshForPreset`.
[[nodiscard]] auto meshInstancedPipelineDescription(const graphics::MeshDrawInfo &mesh,
                                                    const MeshInstancedPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription>;

/// The description of the buffer for `instance_capacity` instances of `source`: size
/// `instance_capacity * mesh_instance_bytes`, usage `eVertexBuffer` (the usage a future
/// `storage_buffer` source adds `eStorageBuffer` to), host-writable memory. One buffer per frame in
/// flight when the instances change every frame: a buffer the GPU still reads must not be
/// rewritten. `invalid_request` for a zero capacity, an overflow or a `source` that is not an
/// enumerator.
[[nodiscard]] auto meshInstanceBufferDescription(MeshInstanceSource source,
                                                 std::uint64_t instance_capacity)
    -> terreate::Result<graphics::BufferDescription>;

/// Copies `instances` into `buffer` as the elements `first_instance`, ... through its host
/// mapping (`packMeshInstances`) and flushes that range, with the mapping rules of
/// `writeMeshFrameUniforms`. The GPU must not be reading the buffer. Errors:
/// `buffer_range_out_of_bounds`, `null_resource` and the `graphics::BufferError` values of `map`
/// and `flush` unchanged. An empty `instances` writes nothing.
[[nodiscard]] auto writeMeshInstances(graphics::Buffer &buffer, std::uint64_t first_instance,
                                      std::span<const MeshInstance> instances)
    -> terreate::Result<void>;

/// Everything `recordMeshInstancedDraw` needs; borrowed for the call only, no hidden defaults (a
/// default-constructed value is refused by `validateMeshInstancedDraw`).
struct MeshInstancedDrawParams {
  /// A pipeline made from `meshInstancedPipelineDescription(*mesh, ...)`.
  const graphics::GraphicsPipeline *pipeline = nullptr;
  /// The layout the pipeline was created with (`meshInstancedPipelineLayoutDescription`): set 0 =
  /// the set layout of `meshInstancedFrameDescriptorSetLayoutDescription`.
  const graphics::PipelineLayout *layout = nullptr;
  /// The set written by `updateMeshFrameDescriptor` for this frame's uniform buffer.
  const graphics::DescriptorSet *frame_set = nullptr;
  /// The mesh's counts, index type and vertex layout.
  const graphics::MeshDrawInfo *mesh = nullptr;
  /// The mesh's vertex buffer, offset and optional index buffer, as in `MeshDrawParams`.
  const graphics::Buffer *vertex_buffer = nullptr;
  vk::DeviceSize vertex_offset = 0;
  const graphics::Buffer *index_buffer = nullptr;
  vk::DeviceSize index_offset = 0;
  /// Where the per-instance data comes from: the source the pipeline's shaders were made for.
  /// REQUIRED: 0 is invalid (`invalid_request`).
  MeshInstanceSource source{};
  /// The instance buffer (`eVertexBuffer` usage) holding `MeshInstance` elements.
  const graphics::Buffer *instance_buffer = nullptr;
  /// Byte offset of ELEMENT 0 of the instances in `instance_buffer`; a multiple of 4. The draw
  /// reads the elements `first_instance` to `first_instance + instance_count - 1` counted from
  /// there.
  vk::DeviceSize instance_offset = 0;
  /// The binding number the pipeline's instance stream uses (`instance_binding` of the request).
  std::uint32_t instance_binding = mesh_instance_default_binding;
  /// The index of the first instance drawn (Vulkan's `firstInstance`): an element index, not a
  /// byte offset. A storage-buffer source would see it as the start of `gl_InstanceIndex`, so a
  /// draw that uses it today keeps its meaning.
  std::uint32_t first_instance = 0;
  /// How many instances to draw: at least 1 (`invalid_request` for 0: do not record an empty
  /// draw).
  std::uint32_t instance_count = 0;
};

/// Pure CPU validation, no device: every pointer non-null and valid (`null_resource`), `source`
/// an enumerator and `instance_count` at least 1 (`invalid_request`), the mesh info and buffers
/// (as `validateMeshDraw`: `invalid_mesh_info`, `unsupported_topology`, `buffer_usage`,
/// `buffer_range_out_of_bounds`, `index_buffer_mismatch`), the instance buffer (`eVertexBuffer`
/// usage: `buffer_usage`; `instance_offset` a multiple of 4 and
/// `instance_offset + (first_instance + instance_count) * mesh_instance_bytes <= size`, computed
/// without overflow: `buffer_range_out_of_bounds`), an `instance_binding` that differs from the
/// mesh's, the pipeline's effective vertex input equal to the mesh's binding and attributes plus
/// the instance stream of `meshInstanceVertexLayout(source, instance_binding)`, and its topology
/// (`pipeline_vertex_input_mismatch`), and the layout (`layout_mismatch`: binding 0 of set 0 the
/// frame uniform buffer and no binding 1; no push-constant range is required, the application's
/// own are fine).
[[nodiscard]] auto validateMeshInstancedDraw(const MeshInstancedDrawParams &params)
    -> terreate::Result<void>;

/// Records the draw of `instance_count` instances of the mesh into `command`, inside `scope`,
/// through the stateful Graphics recorders, in order and nothing else:
/// `graphics::recordBindPipeline`, `graphics::recordBindDescriptorSets` (set 0 = the frame set, no
/// dynamic offset), `graphics::recordBindVertexBuffers` for the mesh's binding (`vertex_offset`)
/// and for the instance binding (`instance_offset`), then for an indexed mesh
/// `graphics::recordBindIndexBuffer` and `graphics::recordDrawIndexed` (`index_count`,
/// `instance_count`, first index 0, vertex offset 0, `first_instance`), otherwise
/// `graphics::recordDraw` (`vertex_count`, `instance_count`, first vertex 0, `first_instance`). No
/// push constants are recorded. Same ownership, state and error rules as `recordMeshDraw`:
/// `validateMeshInstancedDraw` first, the recorders' errors unchanged.
[[nodiscard]] auto recordMeshInstancedDraw(const graphics::Device &device,
                                           const graphics::CommandBuffer &command,
                                           const graphics::RenderingScope &scope,
                                           const MeshInstancedDrawParams &params)
    -> terreate::Result<void>;

} // namespace terreate::integration::rendering_graphics

namespace std {
/// Lets MeshDrawError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::rendering_graphics::MeshDrawError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_DRAW_HPP
