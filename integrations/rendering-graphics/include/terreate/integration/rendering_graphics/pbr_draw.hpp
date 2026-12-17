#ifndef TERREATE_INTEGRATION_RENDERING_GRAPHICS_PBR_DRAW_HPP
#define TERREATE_INTEGRATION_RENDERING_GRAPHICS_PBR_DRAW_HPP

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/descriptor_write.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/upload_batch.hpp>
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/pbr_shaders.hpp>

/// The PBR preset of #289 (part 2), the drawing half: the descriptions of the three descriptor sets
/// and the pipeline, the buffers of the three uniform blocks, the descriptor writes of a material
/// and of an environment, the three 1x1 default textures, and ONE validated draw recorder.
/// Everything is explicit data or a single recorder, as in `mesh_draw.hpp`, which this header
/// builds on: there is no owner of the application's objects, no hidden state, no pipeline
/// creation, no implicit upload (the default textures are created and uploaded by explicit calls
/// the application makes), no submit, no wait and no scene. The application keeps the shaders, the
/// pipelines, the descriptor sets, the buffers, the order and the timing, and every description is
/// plain data it can edit; a custom shader or pipeline can use the same descriptions, blocks and
/// sets.
///
/// The sets of the preset (the full tables are in docs/architecture/rendering_graphics.md):
///
/// | set | binding | type | stages | content |
/// | --- | --- | --- | --- | --- |
/// | 0 | 0 | uniform buffer | vertex, fragment | `PbrFrameUniforms` (one per frame in flight) |
/// | 0 | 1 | dynamic uniform buffer | vertex | `MeshDrawUniforms`, one slot per draw |
/// | 1 | 0 | uniform buffer | fragment | `PbrMaterialUniforms` (one per material) |
/// | 1 | 1 to 5 | combined image sampler | fragment | base colour, metallic-roughness, normal,
/// occlusion, emissive | | 2 | 0 | uniform buffer | fragment | `PbrIblUniforms` (SH9, rotation,
/// intensity, mip count) | | 2 | 1 | combined image sampler | fragment | the prefiltered specular
/// cube | | 2 | 2 | combined image sampler | fragment | the BRDF lookup table |
///
/// Set 2 exists in the `PbrLighting::directional_ibl` mode only. In `directional_ambient` (no
/// image-based lighting) the shader, the pipeline layout and the draw have sets 0 and 1, and the
/// application never creates the environment's buffer, textures or set.
///
/// What the application does (the draw is the last step), after the mesh is on the GPU as for
/// `mesh_draw.hpp`:
/// 1. `createPbrShaderModule` for `pbrVertexShaderFor(vertex_color, tangent)` and
///    `pbrFragmentShader(lighting)`.
/// 2. `graphics::createDescriptorSetLayout` for each of `pbrDescriptorSetLayoutDescriptions(
///    lighting)` (the frame, material and, for `directional_ibl` only, the environment layout),
///    and `pbrPipelineLayoutDescription` -> `graphics::createPipelineLayout` with those set
///    layouts in that order.
/// 3. `pbrPipelineDescription(info, request)` (edit it if needed) ->
///    `graphics::createGraphicsPipeline`. One pipeline per `PbrVariant`, vertex layout and
///    attachment format.
/// 4. Buffers and sets: the frame buffer (`pbrFrameBufferDescription`) and its set
///    (`updateMeshFrameDescriptor`, `updateMeshDrawDescriptor` with the per-draw buffer of
///    `mesh_draw.hpp`); per material the buffer (`pbrMaterialBufferDescription`,
///    `writePbrMaterialUniforms(packPbrMaterial(material))`) and its set
///    (`updatePbrMaterialDescriptor`); with `directional_ibl` once the environment's buffer
///    (`pbrIblBufferDescription`, `writePbrIblUniforms`) and its set (`updatePbrIblDescriptor`).
/// 5. Per frame, inside the application's own Dynamic Rendering scope: `writePbrFrameUniforms`,
/// then
///    `recordPbrDraw` for every mesh.
namespace terreate::integration::rendering_graphics {

// ---- Shader modules
// --------------------------------------------------------------------------------

/// `graphics::SpirvBinary::fromWords(pbrShaderSpirv(shader))` and `graphics::createShaderModule`.
/// Errors are those of the two calls, unchanged; `PbrError::invalid_request` for a value that is
/// not a `PbrShader` enumerator.
[[nodiscard]] auto createPbrShaderModule(const graphics::Device &device, PbrShader shader)
    -> terreate::Result<graphics::ShaderModule>;

// ---- The descriptor set layouts and the pipeline layout
// ------------------------------------------

/// The numbers of the sets.
inline constexpr std::uint32_t pbr_frame_set = 0;
inline constexpr std::uint32_t pbr_material_set = 1;
inline constexpr std::uint32_t pbr_ibl_set = 2;

/// The bindings of set 2: the uniform block, the specular cube and the BRDF table.
inline constexpr std::uint32_t pbr_ibl_uniform_binding = 0;
inline constexpr std::uint32_t pbr_ibl_specular_binding = 1;
inline constexpr std::uint32_t pbr_ibl_brdf_binding = 2;

/// Set 0: `meshFrameDescriptorSetLayoutDescription(MeshDataPlacement::uniform)`, unchanged (binding
/// 0 the frame uniforms, vertex and fragment; binding 1 the dynamic per-draw uniforms, vertex).
[[nodiscard]] auto pbrFrameDescriptorSetLayoutDescription()
    -> terreate::Result<graphics::DescriptorSetLayoutDescription>;

/// Set 1: binding 0 a uniform buffer and bindings 1 to 5 a combined image sampler, count 1, all
/// fragment stage. Plain data: edit it before `graphics::createDescriptorSetLayout` if needed (a
/// custom shader that adds bindings starts from it).
[[nodiscard]] auto pbrMaterialDescriptorSetLayoutDescription()
    -> graphics::DescriptorSetLayoutDescription;

/// Set 2: binding 0 a uniform buffer, bindings 1 and 2 a combined image sampler, count 1, all
/// fragment stage.
[[nodiscard]] auto pbrIblDescriptorSetLayoutDescription()
    -> graphics::DescriptorSetLayoutDescription;

/// The descriptions of the set layouts of a pipeline layout of `lighting`, in the order of the
/// sets: the frame set (`pbrFrameDescriptorSetLayoutDescription`, set 0), the material set (set 1)
/// and, for `PbrLighting::directional_ibl` ONLY, the environment set (set 2); `directional_ambient`
/// gives two descriptions, there is no set 2. `PbrError::invalid_request` for a `lighting` that is
/// not an enumerator.
[[nodiscard]] auto pbrDescriptorSetLayoutDescriptions(PbrLighting lighting)
    -> terreate::Result<std::vector<graphics::DescriptorSetLayoutDescription>>;

/// `graphics::PipelineLayoutDescription` of the preset: NO push-constant range (the per-draw data
/// is in a uniform buffer and the whole push-constant budget is the application's), followed by the
/// application's own ranges, checked as `meshPipelineLayoutDescription` checks them
/// (`MeshDrawError::invalid_push_range`). The set layouts are passed to
/// `graphics::createPipelineLayout` separately, in the order of `pbr_frame_set`, `pbr_material_set`
/// and, with `directional_ibl` only, `pbr_ibl_set` (`pbrDescriptorSetLayoutDescriptions`); the
/// push-constant ranges do not depend on the lighting mode.
[[nodiscard]] auto
pbrPipelineLayoutDescription(std::span<const vk::PushConstantRange> application_ranges = {},
                             std::uint32_t max_push_constants_size = 128)
    -> terreate::Result<graphics::PipelineLayoutDescription>;

// ---- The pipeline
// -------------------------------------------------------------------------------------

/// What `pbrPipelineDescription` needs from the application. The colour format and the placement
/// have no default.
struct PbrPipelineRequest {
  /// Where the per-draw data lives. REQUIRED, and the preset supports `MeshDataPlacement::uniform`
  /// only: any other value, `push_full` and `push_compact` included, is refused with
  /// `PbrError::unsupported_placement` (the vertex shaders read the per-draw block from set 0,
  /// binding 1). Stated so that the application says it once for the shaders, the layouts and the
  /// recorder.
  MeshDataPlacement placement{};
  /// The variant: alpha mode, double sided, unlit, tangent, vertex colour and the lighting mode
  /// (`pbrVariantOf`). `variant.lighting` is required: 0 gives `PbrError::invalid_request`.
  PbrVariant variant{};
  /// The format of colour attachment 0 of the Dynamic Rendering scope the pipeline is used in.
  vk::Format color_format = vk::Format::eUndefined;
  /// The depth attachment format, or `eUndefined` for none (then depth test and write are off).
  vk::Format depth_format = vk::Format::eUndefined;
  /// The depth convention of the View (`rendering::ProjectionOptions::reversed_z`).
  bool reversed_z = false;
};

/// Pure CPU check that the mesh gives what the preset reads, with the errors documented at
/// `MeshDrawError` (`invalid_mesh_info`, `unsupported_topology`) and `PbrError::missing_attribute`:
/// position (0) and normal (1) float32 with three or four components, the first texcoord set (2)
/// float32 with two to four, the tangent (4) float32 with four components when `variant.tangent`,
/// the colour (3) float32 with three or four when `variant.vertex_color`. Needs no device.
[[nodiscard]] auto validateMeshForPbr(const graphics::MeshDrawInfo &mesh, const PbrVariant &variant)
    -> terreate::Result<void>;

/// A partly filled `graphics::GraphicsPipelineDescription` for the PBR shaders of `request`: what
/// `meshPipelineDescription` sets (the entry points, the mesh's vertex input and topology, one
/// colour attachment, the depth state, counter-clockwise front faces) with
///   - `cull_mode`: none when `variant.double_sided`, back faces otherwise;
///   - the blend state: `MeshBlend::alpha_blended` (and no depth write) for `AlphaMode::blend`,
///     `opaque` for `opaque` and `mask`;
///   - `fragment_specialization`: `pbrSpecialization(request.variant)`. No vertex specialization.
/// The shader modules, the pipeline layout and the pipeline cache are the application's. Editable
/// before `graphics::createGraphicsPipeline`. Errors: `PbrError::unsupported_placement`,
/// `PbrError::invalid_request` (an undefined colour format, an `alpha_mode` that is not an
/// enumerator), then those of `validateMeshForPbr`.
[[nodiscard]] auto pbrPipelineDescription(const graphics::MeshDrawInfo &mesh,
                                          const PbrPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription>;

// ---- The uniform buffers
// -----------------------------------------------------------------------------

/// The description of the buffer of one frame's `PbrFrameUniforms`: `pbr_frame_uniform_bytes`,
/// usage `eUniformBuffer`, host-writable memory. One per frame in flight (a buffer the GPU still
/// reads must not be rewritten). The set is written with `updateMeshFrameDescriptor`.
[[nodiscard]] auto pbrFrameBufferDescription() -> graphics::BufferDescription;

/// The description of the buffer of one material's block: `pbr_material_uniform_bytes`, usage
/// `eUniformBuffer`, host-writable memory.
[[nodiscard]] auto pbrMaterialBufferDescription() -> graphics::BufferDescription;

/// The description of the buffer of the environment's block: `pbr_ibl_uniform_bytes`, usage
/// `eUniformBuffer`, host-writable memory.
[[nodiscard]] auto pbrIblBufferDescription() -> graphics::BufferDescription;

/// Copy a block to the start of `buffer` through its host mapping and flush it, with the mapping
/// rules of `writeMeshFrameUniforms` (a buffer mapped by the application stays mapped; an unmapped
/// one is mapped for the call). The buffer must be host-visible and at least as large as the block;
/// the GPU must not be reading it. Errors: `PbrError::buffer_range_out_of_bounds` for a smaller
/// buffer, `PbrError::null_resource` for an invalid one, and the `graphics::BufferError` values of
/// `map` and `flush` unchanged.
[[nodiscard]] auto writePbrFrameUniforms(graphics::Buffer &buffer, const PbrFrameUniforms &uniforms)
    -> terreate::Result<void>;
[[nodiscard]] auto writePbrMaterialUniforms(graphics::Buffer &buffer,
                                            const PbrMaterialUniforms &uniforms)
    -> terreate::Result<void>;
[[nodiscard]] auto writePbrIblUniforms(graphics::Buffer &buffer, const PbrIblUniforms &uniforms)
    -> terreate::Result<void>;

// ---- The textures of a material
// ------------------------------------------------------------------

/// One texture the shader samples: borrowed Graphics objects (the application made them, for
/// example from an `asset::ImageData` through the Asset-Graphics Integration), the image in
/// `eShaderReadOnlyOptimal` when the descriptor is accessed. Nothing here is owned or created.
struct PbrTextureBinding {
  const graphics::Image *image = nullptr;
  const graphics::ImageView *view = nullptr;
  const graphics::Sampler *sampler = nullptr;
};

/// The five textures of a material in the order of `PbrSlot`. EVERY slot must be filled: a slot the
/// material has no texture for is bound to a default texture (`PbrDefaultTextures`), which keeps
/// the set complete and valid; the material block's present flag tells the shader to skip it.
struct PbrMaterialTextures {
  std::array<PbrTextureBinding, pbr_slot_count> slots{};
};

/// Which default texture.
enum class PbrDefaultTexture : std::uint8_t {
  /// (1, 1, 1, 1): the neutral value of the base colour, metallic-roughness and occlusion slots.
  white = 1,
  /// (0.5, 0.5, 1): the flat tangent-space normal, `2 * x - 1 = (0, 0, 1)` up to the rounding of 8
  /// bits (128/255 is 0.50196).
  flat_normal,
  /// (0, 0, 0, 1): the neutral value of the emissive slot.
  black,
};

/// The default texture a slot is bound to when the material has no texture there: white for the
/// base colour, metallic-roughness and occlusion, the flat normal for the normal, black for the
/// emissive.
[[nodiscard]] auto pbrDefaultTextureFor(PbrSlot slot) -> PbrDefaultTexture;

/// The texel of a default texture, RGBA8: white `(255, 255, 255, 255)`, flat normal `(128, 128,
/// 255, 255)`, black `(0, 0, 0, 255)`. `PbrError::invalid_request` for a value that is not an
/// enumerator.
[[nodiscard]] auto pbrDefaultTexel(PbrDefaultTexture texture)
    -> terreate::Result<std::array<std::uint8_t, 4>>;

/// The image of a default texture: 1x1, 2D, `R8G8B8A8_UNORM` (the three values decode the same
/// through sRGB or UNORM except the normal, which must be linear), one mip, usage `eSampled |
/// eTransferDst`. Plain data: edit it before `graphics::createImage` (add usage, change memory).
[[nodiscard]] auto pbrDefaultTextureImageDescription() -> graphics::ImageDescription;

/// The sampler of the default textures: nearest filtering, one level, clamp to edge (a 1x1 texture
/// is the same texel everywhere, so only the descriptor needs one). Plain data.
[[nodiscard]] auto pbrDefaultSamplerDescription() -> graphics::SamplerDescription;

/// The three 1x1 default textures, their views and their sampler. Move-only; destroy it only
/// after the GPU is done with every set that binds it. The images start in `eUndefined`: nothing is
/// uploaded until the application records `recordPbrDefaultTextureUpload` and submits it. Their
/// contents are inspectable (`pbrDefaultTexel`) and the application may skip this type altogether
/// and bind its own textures (any `PbrTextureBinding` will do).
struct PbrDefaultTextures {
  graphics::Image white;
  graphics::Image flat_normal;
  graphics::Image black;
  graphics::ImageView white_view;
  graphics::ImageView flat_normal_view;
  graphics::ImageView black_view;
  graphics::Sampler sampler;

  /// The binding of `texture` (borrowing the members above).
  [[nodiscard]] auto binding(PbrDefaultTexture texture) const noexcept -> PbrTextureBinding;
};

/// Creates the three images (`pbrDefaultTextureImageDescription`), their views and the sampler
/// (`pbrDefaultSamplerDescription`). No data is copied and no GPU work is recorded. Errors are
/// those of `graphics::createImage`, `createImageView` and `createSampler`, unchanged.
[[nodiscard]] auto createPbrDefaultTextures(const graphics::Device &device,
                                            const graphics::Allocator &allocator)
    -> terreate::Result<PbrDefaultTextures>;

/// Step two of the upload of the default textures, CPU and host memory only: the staging buffer
/// with the three texels (`graphics::prepareUploadBatch`). The application keeps the result alive
/// until the GPU has finished the copy (retire it with its `graphics::SubmissionReceipt`).
[[nodiscard]] auto preparePbrDefaultTextureUpload(const graphics::Allocator &allocator,
                                                  const PbrDefaultTextures &textures)
    -> terreate::Result<graphics::PreparedUploadBatch>;

/// Records, into `command` (recording, on a queue family with graphics capability: the last barrier
/// names the fragment shader stage), in this order and nothing
/// else: one `graphics::recordBarriers` that moves the three images from `eUndefined` to
/// `eTransferDstOptimal`, `graphics::recordUploadBatch` of `batch`, and one barrier that moves them
/// to `eShaderReadOnlyOptimal` for sampled reads in the fragment shader (transfer write to shader
/// sampled read, no queue ownership change). It does not submit, wait or retire. `batch` must be
/// the one `preparePbrDefaultTextureUpload` made for `textures`. The errors of the recorders are
/// returned unchanged; `PbrError::null_resource` for a moved-from value.
[[nodiscard]] auto recordPbrDefaultTextureUpload(const graphics::Device &device,
                                                 const graphics::CommandBuffer &command,
                                                 const PbrDefaultTextures &textures,
                                                 const graphics::PreparedUploadBatch &batch)
    -> terreate::Result<void>;

/// The textures of `material` resolved against the application's texture table: for every slot
/// the material has, `table[slot.texture]` (`PbrError::invalid_texture_index` when the index is
/// outside `table`); for every slot it has not, the binding of `defaults` for
/// `pbrDefaultTextureFor(slot)`. The result borrows from `table` and `defaults` (copying the
/// bindings, not the objects). Nothing is created. The slot roles are not checked against the
/// formats of the images: choose the image format from the role when the image is made.
[[nodiscard]] auto resolvePbrTextures(const rendering::Material &material,
                                      std::span<const PbrTextureBinding> table,
                                      const PbrDefaultTextures &defaults)
    -> terreate::Result<PbrMaterialTextures>;

// ---- The descriptor writes
// ---------------------------------------------------------------------------

/// The writes of set 1: the uniform buffer (whole buffer) at binding 0 and a combined image sampler
/// at bindings 1 to 5 for `textures` (layout `eShaderReadOnlyOptimal`). Only builds values; the
/// objects are borrowed and must outlive `graphics::updateDescriptorSet`.
/// `PbrError::null_resource` for a null or moved-from buffer, image, view or sampler.
[[nodiscard]] auto pbrMaterialDescriptorWrites(const graphics::Buffer &uniforms,
                                               const PbrMaterialTextures &textures)
    -> terreate::Result<std::vector<graphics::DescriptorWriteDescription>>;

/// Writes `set` (allocated from a layout made from `pbrMaterialDescriptorSetLayoutDescription`) for
/// `uniforms` and `textures`: one `graphics::updateDescriptorSet` with
/// `pbrMaterialDescriptorWrites`. Its preconditions are those of that function (the set is not in
/// use by the GPU); errors are `pbrMaterialDescriptorWrites`' and its.
[[nodiscard]] auto updatePbrMaterialDescriptor(const graphics::Device &device,
                                               const graphics::DescriptorSetLayout &layout,
                                               const graphics::DescriptorSet &set,
                                               const graphics::Buffer &uniforms,
                                               const PbrMaterialTextures &textures)
    -> terreate::Result<void>;

/// The environment of set 2: the block's buffer and the two textures (the prefiltered specular cube
/// with its `eCube` view and a trilinear sampler, the BRDF lookup table with its view and a linear
/// clamp sampler: `asset_graphics::IblGpu` has exactly these, with the samplers of the sampling
/// contract). Borrowed.
struct PbrIblBindings {
  const graphics::Buffer *uniforms = nullptr;
  PbrTextureBinding specular_cube{};
  PbrTextureBinding brdf_lut{};
};

/// The writes of set 2 (binding 0 the uniform buffer, 1 and 2 the combined image samplers).
/// `PbrError::null_resource` for anything null or moved-from.
[[nodiscard]] auto pbrIblDescriptorWrites(const PbrIblBindings &bindings)
    -> terreate::Result<std::vector<graphics::DescriptorWriteDescription>>;

/// Writes `set` (made from `pbrIblDescriptorSetLayoutDescription`): one
/// `graphics::updateDescriptorSet` with `pbrIblDescriptorWrites`.
[[nodiscard]] auto updatePbrIblDescriptor(const graphics::Device &device,
                                          const graphics::DescriptorSetLayout &layout,
                                          const graphics::DescriptorSet &set,
                                          const PbrIblBindings &bindings) -> terreate::Result<void>;

// ---- The draw
// ---------------------------------------------------------------------------------------

/// Everything `recordPbrDraw` needs: the arguments of `recordMeshDraw` (`draw`, whose
/// `placement` MUST be `uniform`; `constants` and `compact_constants` are not used) and the two
/// sets of the PBR preset. All pointers are borrowed for the call only; a default-constructed value
/// is refused by `validatePbrDraw`.
struct PbrDrawParams {
  /// The pipeline (from `pbrPipelineDescription`), the three-set layout, the frame set, the mesh
  /// and its buffers, `placement = uniform`, the per-draw buffer and the dynamic offset of this
  /// draw's slot. See `MeshDrawParams`.
  MeshDrawParams draw{};
  /// The material's set (`updatePbrMaterialDescriptor`), set 1.
  const graphics::DescriptorSet *material_set = nullptr;
  /// How the surface is lit (`PbrVariant::lighting` of the pipeline). REQUIRED: 0 is invalid. It
  /// decides whether `ibl_set` is given.
  PbrLighting lighting{};
  /// The environment's set (`updatePbrIblDescriptor`), set 2: REQUIRED for `directional_ibl`, and
  /// MUST be null for `directional_ambient` (there is no environment).
  const graphics::DescriptorSet *ibl_set = nullptr;
};

/// Pure CPU validation of `params`, with no device: `PbrError::unsupported_placement` first
/// (anything but `uniform`), `PbrError::invalid_request` for a `lighting` that is not an
/// enumerator, `PbrError::null_resource` for a null or invalid `material_set`,
/// `PbrError::lighting_mismatch` for an `ibl_set` that is given with `directional_ambient` or
/// missing with `directional_ibl` (an invalid one is `null_resource`), then
/// `validateMeshDraw(params.draw)` for the shared parts (its errors unchanged: the mesh and its
/// buffers, the pipeline's vertex input and topology, set 0 of the layout, the per-draw buffer),
/// then `PbrError::layout_mismatch` when set 1 (and, for `directional_ibl`, set 2) of the layout is
/// not the description of `pbrMaterialDescriptorSetLayoutDescription` (or
/// `pbrIblDescriptorSetLayoutDescription`), or when a `directional_ambient` layout does not have
/// exactly two sets (the push constants are not constrained), `PbrError::pipeline_mismatch` when
/// the pipeline's fragment stage has no PBR specialization constants, and
/// `PbrError::lighting_mismatch` when the mode recorded in them (`pbr_spec_lighting`) is not
/// `params.lighting`. What it cannot see: that the sets were written with matching resources, that
/// a material fits the pipeline's `PbrVariant`, and which shaders the pipeline has (a pipeline
/// whose specialization says one mode but whose module is the other blob is not detected).
[[nodiscard]] auto validatePbrDraw(const PbrDrawParams &params) -> terreate::Result<void>;

/// Records the draw of ONE instance of the mesh into `command`, inside `scope`, through the
/// stateful Graphics recorders, in order and nothing else: `graphics::recordBindPipeline`,
/// `graphics::recordBindDescriptorSets` (sets 0, 1 and 2 in one call, with the one dynamic offset
/// of the per-draw slot), `graphics::recordBindVertexBuffers`, and for an indexed mesh
/// `graphics::recordBindIndexBuffer` and `graphics::recordDrawIndexed`, otherwise
/// `graphics::recordDraw`. No push constants are recorded. It owns nothing, begins and ends no
/// rendering, sets no viewport or scissor, records no barrier and never submits or waits: the
/// ownership, state and error rules are those of `recordMeshDraw`.
[[nodiscard]] auto recordPbrDraw(const graphics::Device &device,
                                 const graphics::CommandBuffer &command,
                                 const graphics::RenderingScope &scope, const PbrDrawParams &params)
    -> terreate::Result<void>;

} // namespace terreate::integration::rendering_graphics

#endif // TERREATE_INTEGRATION_RENDERING_GRAPHICS_PBR_DRAW_HPP
