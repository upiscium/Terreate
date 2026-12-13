#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_RENDER_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_RENDER_HPP

#include <array>
#include <cstddef>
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
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/vertex_layout.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/glyph_index.hpp>
#include <terreate/integration/asset_graphics/glyph_shaders.hpp>

/// The drawing half of the glyph renderer of #344 (part 3): the descriptions the application
/// builds its pipeline from, the descriptor write of an atlas, and ONE validated draw recorder.
/// Everything is explicit data or a single recorder; there is no owner, no hidden state, no
/// pipeline creation, no submit, no wait and no barrier.
///
/// Where the per-draw data (the viewport size and the atlas numbers) lives is the application's
/// REQUIRED choice (`GlyphDataPlacement`, no default, 0 invalid): `uniform` (the standard: a
/// dynamic-offset uniform buffer, one aligned slot per draw, no push constants used) or `push` (the
/// 28-byte push-constant block). Every helper below that depends on it takes it.
///
/// What the application does (the draw helper is the last step):
/// 1. `glyphVertexShaderFor(placement)` and `glyphFragmentShaderFor(atlas kind, placement)` ->
///    `glyphShaderSpirv` -> `graphics::SpirvBinary` -> `graphics::createShaderModule`.
/// 2. `glyphDescriptorSetLayoutDescription(placement)` -> `graphics::createDescriptorSetLayout`,
///    and `glyphPipelineLayoutDescription(placement, ...)` -> `graphics::createPipelineLayout`
///    with that set layout.
/// 3. `glyphPipelineDescription` (edit it if needed) -> `graphics::createGraphicsPipeline`.
/// 4. A descriptor set from the application's pool, written with `updateGlyphAtlasDescriptor`
///    (and, for `uniform`, `updateGlyphDrawDescriptor` for the per-draw buffer).
/// 5. `uniform`: per frame in flight a per-draw buffer (`glyphDrawUniformBufferDescription`),
///    one slot per draw written with `writeGlyphDrawUniforms`.
/// 6. Per frame, inside the application's own Dynamic Rendering scope with viewport and scissor
///    set: `recordGlyphDraw`.
namespace terreate::integration::asset_graphics {

/// Errors of this header (category `terreate.integration.asset_graphics.glyph_render`). The errors
/// of the Graphics recorders that `recordGlyphDraw` calls are returned unchanged.
enum class GlyphRenderError : std::uint8_t {
  /// A request or an argument is not usable: an undefined colour format, a zero instance count
  /// for a buffer description.
  invalid_request = 1,
  /// A pipeline, layout, descriptor set or instance buffer is null or moved-from.
  null_resource,
  /// The viewport size is not finite and above 0 in both components.
  invalid_viewport,
  /// `page_w` or `page_h` is not finite and above 0, or `px_range` or `edge_value` is not finite.
  invalid_atlas_params,
  /// `instance_offset + instance_count * 40` is beyond the buffer, or does not fit 64 bits.
  instance_range_out_of_bounds,
  /// The instance buffer was not created with `eVertexBuffer` usage.
  instance_buffer_usage,
  /// The instance offset is not a multiple of 4 (the alignment of every attribute's component).
  misaligned_instance_offset,
  /// The pipeline's vertex input is not the one of `glyphVertexLayout`, or its topology is not a
  /// strip.
  pipeline_vertex_input_mismatch,
  /// A size does not fit its type.
  size_overflow,
  /// The pipeline layout is not the one of `glyphPipelineLayoutDescription(placement)` with the set
  /// layout of `glyphDescriptorSetLayoutDescription(placement)` as set 0.
  layout_mismatch,
  /// An application push-constant range is empty, misaligned, beyond the device limit, or overlaps
  /// the helper's range or another range of the same stages.
  invalid_push_range,
  /// `uniform`: the per-draw buffer was not created with `eUniformBuffer` usage.
  draw_uniform_buffer_usage,
  /// `uniform`: the slot at `draw_uniform_offset` is beyond the per-draw buffer or misaligned, or
  /// a slot index or size does not fit the buffer.
  draw_uniform_out_of_bounds,
};

[[nodiscard]] auto glyph_render_error_category() noexcept -> const std::error_category &;
[[nodiscard]] auto make_error_code(GlyphRenderError error) noexcept -> std::error_code;

// ---- Descriptions of the pipeline's state
// --------------------------------------------------------

/// The binding of the atlas in the descriptor set: set 0, binding 0.
inline constexpr std::uint32_t glyph_atlas_descriptor_binding = 0;

/// The binding of the per-draw uniform block (`GlyphDataPlacement::uniform` only): set 0,
/// binding 1, a DYNAMIC uniform buffer.
inline constexpr std::uint32_t glyph_draw_descriptor_binding = 1;

/// The descriptor set layout of the glyph shaders for `placement`: binding 0
/// (`glyph_atlas_descriptor_binding`), a combined image sampler (the shaders' `sampler2DArray`),
/// count 1, fragment stage; for `uniform` also binding 1 (`glyph_draw_descriptor_binding`), a
/// dynamic uniform buffer, count 1, stages vertex and fragment. The immutable-sampler option is NOT
/// used (the layout description cannot express it anyway): the sampler comes from the
/// `GlyphAtlasGpu` and is written into the set, so one layout serves every atlas. Plain data: edit
/// it before `graphics::createDescriptorSetLayout` if needed. `invalid_request` for a `placement`
/// that is not an enumerator (the value 0 is invalid).
[[nodiscard]] auto glyphDescriptorSetLayoutDescription(GlyphDataPlacement placement)
    -> terreate::Result<graphics::DescriptorSetLayoutDescription>;

/// The push-constant range the glyph shaders of `placement` read: `push` ONE range, stages vertex
/// and fragment, offset 0, `glyph_push_constant_bytes` (28) bytes (the `GlyphPushConstants`
/// struct); `uniform` none (an empty vector). `invalid_request` for a `placement` that is not an
/// enumerator.
[[nodiscard]] auto glyphPushConstantRanges(GlyphDataPlacement placement)
    -> terreate::Result<std::vector<vk::PushConstantRange>>;

/// The bytes of the push-constant range that the helper does not use and the application may:
/// `[offset, offset + size)`.
struct GlyphPushConstantSpace {
  std::uint32_t offset = 0;
  std::uint32_t size = 0;
};

/// What is left of the device's push-constant budget for `placement`: `uniform` all of it
/// (offset 0, size `max_push_constants_size`); `push` NOTHING USABLE (offset 28, size 0): bytes 28
/// and up are not read by the shaders, but the helper's range names both graphics stages and
/// Vulkan allows one push-constant range per stage, so no application range can sit next to it
/// (`glyphPipelineLayoutDescription` refuses one). An application that needs push constants of its
/// own uses `uniform`. `max_push_constants_size` is `VkPhysicalDeviceLimits::maxPushConstantsSize`
/// (at least 128 on every device; pass 128 when in doubt). `invalid_request` for a `placement` that
/// is not an enumerator.
[[nodiscard]] auto glyphFreePushConstantSpace(GlyphDataPlacement placement,
                                              std::uint32_t max_push_constants_size = 128)
    -> terreate::Result<GlyphPushConstantSpace>;

/// `graphics::PipelineLayoutDescription` holding `glyphPushConstantRanges(placement)` followed by
/// the application's own ranges `application_ranges`. The set layout is passed to
/// `graphics::createPipelineLayout` separately, as for every pipeline layout.
///
/// The application's ranges are checked: a non-empty stage mask, a size above 0 and a multiple of
/// 4, an offset that is a multiple of 4, `offset + size <= max_push_constants_size`, no byte shared
/// with the helper's range (whatever the stages), and no stage in common with the helper's range
/// or with another application range (Vulkan allows ONE push-constant range per stage). The `push`
/// range has the vertex and the fragment stage, so with `push` any range that names one of them is
/// refused; `uniform` has no helper range and takes any ranges that follow those rules.
/// `GlyphRenderError::invalid_push_range` otherwise; `invalid_request` for a `placement` that is
/// not an enumerator. `max_push_constants_size` is the device limit (128 when in doubt, which
/// every device guarantees).
[[nodiscard]] auto
glyphPipelineLayoutDescription(GlyphDataPlacement placement,
                               std::span<const vk::PushConstantRange> application_ranges = {},
                               std::uint32_t max_push_constants_size = 128)
    -> terreate::Result<graphics::PipelineLayoutDescription>;

/// The vertex input of the glyph shaders: binding 0, stride 40, per INSTANCE rate, with the
/// attributes of `GlyphInstance`: location 0 `position` (R32G32_SFLOAT, offset 0), 1 `size`
/// (R32G32_SFLOAT, 8), 2 `uv` (R32G32B32A32_SFLOAT, 16), 3 `color` (R8G8B8A8_UNORM, 32), 4 `page`
/// (R32_UINT, 36). Built with `graphics::vertexLayout` and `vertexAttribute` from the struct, so
/// the offsets cannot drift from it. The quad itself comes from `gl_VertexIndex`; there is no
/// per-vertex binding.
[[nodiscard]] auto glyphVertexLayout() -> terreate::Result<graphics::VertexLayout>;

/// What `glyphPipelineDescription` needs from the application. There is no default: a request with
/// an undefined colour format or without a placement is refused.
struct GlyphPipelineRequest {
  /// Where the per-draw data lives: the placement the shaders and the layouts of the pipeline are
  /// made for (the description itself is the same for both; it is checked here so that the choice
  /// is always made). REQUIRED: 0 is invalid (`invalid_request`).
  GlyphDataPlacement placement{};
  /// The format of colour attachment 0 of the Dynamic Rendering scope the pipeline is used in.
  vk::Format color_format = vk::Format::eUndefined;
  /// The depth attachment format of that scope, or `eUndefined` for none. A depth format only
  /// makes the pipeline compatible with a scope that has a depth attachment: depth test and write
  /// stay off (set `depth_test_enable` in the returned description to change that).
  vk::Format depth_format = vk::Format::eUndefined;
};

/// The blend state of the glyph pipeline: blending on, colour AND alpha `src = ONE`,
/// `dst = ONE_MINUS_SRC_ALPHA`, `ADD`, write mask RGBA. It matches the shaders, whose output is
/// ALWAYS premultiplied (`rgb * a, a`).
[[nodiscard]] auto glyphBlendAttachmentState() -> vk::PipelineColorBlendAttachmentState;

/// A partly filled `graphics::GraphicsPipelineDescription` for the glyph shaders: the entry points
/// (`glyph_shader_entry_point`), the vertex input of `glyphVertexLayout`, topology TRIANGLE_STRIP
/// without primitive restart, no culling, no depth test or write, one colour attachment of
/// `request.color_format` with `glyphBlendAttachmentState`, and `request.depth_format`. The shader
/// modules, the pipeline layout and the pipeline cache are the application's: they are arguments
/// of `graphics::createGraphicsPipeline`, not part of the description. Viewport and scissor are
/// dynamic in every Graphics pipeline (set them before drawing).
/// `GlyphRenderError::invalid_request` for an undefined colour format.
[[nodiscard]] auto glyphPipelineDescription(const GlyphPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription>;

// ---- The descriptor
// ------------------------------------------------------------------------------

/// The descriptor write of an atlas: a combined image sampler at binding
/// `glyph_atlas_descriptor_binding` with the layout `eShaderReadOnlyOptimal` (what the atlas upload
/// leaves the image in with `LayoutTransition::shader_read_only`). Only builds a value; the
/// resources are borrowed and must outlive `graphics::updateDescriptorSet`.
[[nodiscard]] auto glyphAtlasDescriptorWrite(const graphics::Image &image,
                                             const graphics::ImageView &view,
                                             const graphics::Sampler &sampler)
    -> graphics::DescriptorWriteDescription;
[[nodiscard]] auto glyphAtlasDescriptorWrite(const GlyphAtlasGpu &atlas)
    -> graphics::DescriptorWriteDescription;

/// Writes `set` (allocated from `layout`, which must be a layout made from
/// `glyphDescriptorSetLayoutDescription`) for `atlas`: exactly one `graphics::updateDescriptorSet`
/// with `glyphAtlasDescriptorWrite(atlas)`. Its preconditions are those of that function (the set
/// is not in use by the GPU). Errors are its `graphics::DescriptorUpdateError` values.
[[nodiscard]] auto updateGlyphAtlasDescriptor(const graphics::Device &device,
                                              const graphics::DescriptorSetLayout &layout,
                                              const graphics::DescriptorSet &set,
                                              const GlyphAtlasGpu &atlas) -> terreate::Result<void>;

// ---- The per-draw uniform buffer (GlyphDataPlacement::uniform)
// ------------------------------------------

/// The distance in bytes between two slots of the per-draw uniform buffer:
/// `glyph_draw_uniform_bytes` rounded up to `min_uniform_buffer_offset_alignment`, the device limit
/// `VkPhysicalDeviceLimits::minUniformBufferOffsetAlignment` (the dynamic offset of every draw must
/// be a multiple of it, so a slot may not start anywhere else). The slot of draw `i` starts at the
/// offset `i * slot_bytes`. `invalid_request` for an alignment of 0 or one that is not a power of
/// two.
[[nodiscard]] auto glyphDrawUniformSlotBytes(std::uint32_t min_uniform_buffer_offset_alignment)
    -> terreate::Result<std::uint32_t>;

/// The description of the buffer for `slot_count` per-draw slots of `slot_bytes` each
/// (`glyphDrawUniformSlotBytes`): size `slot_count * slot_bytes`, usage `eUniformBuffer`,
/// host-writable memory (`BufferMemoryIntent::host_sequential_write`). One buffer per frame in
/// flight: a buffer the GPU still reads must not be rewritten. Plain data: edit it before
/// `graphics::createBuffer`. `invalid_request` for a zero count or a slot smaller than a block,
/// `size_overflow` when the size does not fit.
[[nodiscard]] auto glyphDrawUniformBufferDescription(std::uint32_t slot_count,
                                                     std::uint32_t slot_bytes)
    -> terreate::Result<graphics::BufferDescription>;

/// The descriptor write of the per-draw uniform buffer: a DYNAMIC uniform buffer at binding
/// `glyph_draw_descriptor_binding`, offset 0, range `glyph_draw_uniform_bytes` (one block; the
/// dynamic offset of each draw moves it by whole slots). The buffer is borrowed and must outlive
/// `graphics::updateDescriptorSet`.
[[nodiscard]] auto glyphDrawDescriptorWrite(const graphics::Buffer &buffer)
    -> graphics::DescriptorWriteDescription;

/// Writes binding 1 of `set` (made from the `uniform` layout) for `buffer`: one
/// `graphics::updateDescriptorSet` with `glyphDrawDescriptorWrite(buffer)`. Like
/// `updateGlyphAtlasDescriptor`, which writes binding 0 of the same set.
[[nodiscard]] auto updateGlyphDrawDescriptor(const graphics::Device &device,
                                             const graphics::DescriptorSetLayout &layout,
                                             const graphics::DescriptorSet &set,
                                             const graphics::Buffer &buffer)
    -> terreate::Result<void>;

/// Pure CPU check of the numbers of a draw: the viewport finite and above 0 in both components
/// (`invalid_viewport`), `page_w` and `page_h` finite and above 0 and `px_range` and `edge_value`
/// finite (`invalid_atlas_params`). `validateGlyphDraw` runs it for `push`;
/// `writeGlyphDrawUniforms` runs it for `uniform`.
[[nodiscard]] auto validateGlyphDrawNumbers(const GlyphAtlasParams &atlas,
                                            std::array<float, 2> viewport_px)
    -> terreate::Result<void>;

/// Copies `uniforms` into the slot `slot_index` of `storage` (the mapped memory of the per-draw
/// buffer, or any byte range of `slot_count * slot_bytes`): at the offset `slot_index *
/// slot_bytes`, the `glyph_draw_uniform_bytes` bytes of the block; the padding up to the next slot
/// is not written. `draw_uniform_out_of_bounds` when the slot does not lie inside `storage`, or
/// `slot_bytes` is smaller than a block.
[[nodiscard]] auto packGlyphDrawUniformSlot(std::span<std::byte> storage, std::uint32_t slot_index,
                                            std::uint32_t slot_bytes,
                                            const GlyphDrawUniforms &uniforms)
    -> terreate::Result<void>;

/// Validates the numbers (`validateGlyphDrawNumbers`), builds `glyphDrawUniforms(atlas,
/// viewport_px)` and copies it into slot `slot_index` of `buffer` (offset `slot_index *
/// slot_bytes`) through its host mapping, then flushes that range. If the buffer is not mapped it
/// is mapped for the call and unmapped again; a buffer the application mapped
/// (`graphics::Buffer::map`) is used as it is and stays mapped. The buffer must be host-visible and
/// the GPU must not be reading it. Errors: the two of `validateGlyphDrawNumbers`,
/// `draw_uniform_out_of_bounds`, `null_resource` for an invalid buffer, and the
/// `graphics::BufferError` values of `map` and `flush` unchanged (`not_host_visible`).
[[nodiscard]] auto writeGlyphDrawUniforms(graphics::Buffer &buffer, std::uint32_t slot_index,
                                          std::uint32_t slot_bytes, const GlyphAtlasParams &atlas,
                                          std::array<float, 2> viewport_px)
    -> terreate::Result<void>;

// ---- The instance buffer
// -------------------------------------------------------------------------

/// The description of a buffer for `count` `GlyphInstance`s: size `count * 40`, usage
/// `eVertexBuffer | eTransferDst` (the second so that an upload batch can fill a device-local
/// one), the memory of `intent` (`device_local` for static text uploaded once,
/// `host_sequential_write` for text rewritten every frame). Plain data: edit it before
/// `graphics::createBuffer` or `TransientBufferPool::acquire`. `invalid_request` for a count of 0,
/// `size_overflow` when `count * 40` does not fit.
[[nodiscard]] auto glyphInstanceBufferDescription(std::size_t count,
                                                  graphics::BufferMemoryIntent intent)
    -> terreate::Result<graphics::BufferDescription>;

// ---- The draw
// ------------------------------------------------------------------------------------

/// Everything `recordGlyphDraw` needs. All pointers are borrowed for the call only (the resources
/// themselves must outlive the GPU work), and nothing has a default that hides a decision: a
/// default-constructed value is refused by `validateGlyphDraw`.
struct GlyphDrawParams {
  /// A pipeline made from `glyphPipelineDescription` (its vertex input must be the glyph one).
  const graphics::GraphicsPipeline *pipeline = nullptr;
  /// The pipeline layout the pipeline was created with (`glyphPipelineLayoutDescription(placement,
  /// ...)`): set 0 = the glyph set layout of the placement, and the helper's push-constant range
  /// (none for `uniform`); the application's own ranges may be added.
  const graphics::PipelineLayout *layout = nullptr;
  /// The set written by `updateGlyphAtlasDescriptor` for the atlas being drawn (and, for
  /// `uniform`, by `updateGlyphDrawDescriptor` for the per-draw buffer).
  const graphics::DescriptorSet *descriptor_set = nullptr;
  /// Where the per-draw data lives: the placement the shaders, the layouts and the request were
  /// made for. REQUIRED: 0 is invalid (`invalid_request`). `validateGlyphDraw` checks that the
  /// layout fits it (`layout_mismatch`); it cannot see which shaders a pipeline has.
  GlyphDataPlacement placement{};
  /// `uniform`: the per-draw uniform buffer the set's binding 1 was written for
  /// (`updateGlyphDrawDescriptor`), borrowed to check the range (`eUniformBuffer` usage). Its slot
  /// holds this draw's numbers (`writeGlyphDrawUniforms`); `atlas` and `viewport_px` below are NOT
  /// read for `uniform`.
  const graphics::Buffer *draw_uniform_buffer = nullptr;
  /// `uniform`: the dynamic offset of this draw's slot (`slot_index * slot_bytes`): a multiple of
  /// the device's `minUniformBufferOffsetAlignment` (Graphics checks that) and of 16, with
  /// `glyph_draw_uniform_bytes` bytes inside `draw_uniform_buffer`.
  std::uint32_t draw_uniform_offset = 0;
  /// A buffer of `GlyphInstance`s with `eVertexBuffer` usage.
  const graphics::Buffer *instance_buffer = nullptr;
  /// Byte offset of the first instance in `instance_buffer`; a multiple of 4.
  vk::DeviceSize instance_offset = 0;
  /// How many instances to draw, starting at `instance_offset`. 0 records nothing.
  std::uint32_t instance_count = 0;
  /// `push`: the numbers of the atlas being drawn (`GlyphAtlasGpu::params`), sent as push
  /// constants. Not read for `uniform` (the slot holds them).
  GlyphAtlasParams atlas{};
  /// `push`: the size of the render area in pixels (width, height): pixel (0, 0) is its top-left
  /// corner. Not read for `uniform`.
  std::array<float, 2> viewport_px{};
};

/// The instance range of a draw as plain numbers, for `validateGlyphInstanceRange`.
struct GlyphInstanceSlice {
  /// The size of the buffer in bytes.
  vk::DeviceSize buffer_size = 0;
  /// The usage the buffer was created with.
  vk::BufferUsageFlags buffer_usage{};
  /// The byte offset of the first instance.
  vk::DeviceSize offset = 0;
  /// The number of instances.
  std::uint32_t count = 0;
};

/// Pure CPU check of an instance range: `eVertexBuffer` usage (`instance_buffer_usage`), an
/// offset that is a multiple of 4 (`misaligned_instance_offset`), and
/// `offset + count * sizeof(GlyphInstance) <= buffer_size` computed without overflow
/// (`instance_range_out_of_bounds`). A count of 0 is valid when the offset is within the buffer.
[[nodiscard]] auto validateGlyphInstanceRange(const GlyphInstanceSlice &slice)
    -> terreate::Result<void>;

/// Pure CPU validation of `params`, with no device: every pointer non-null and valid
/// (`null_resource`), the placement an enumerator (`invalid_request`), for `push` the viewport
/// finite and above 0 (`invalid_viewport`) and the atlas numbers usable (`invalid_atlas_params`;
/// `validateGlyphDrawNumbers`), the instance range (`validateGlyphInstanceRange` on the buffer's
/// creation configuration), the pipeline's effective vertex input equal to `glyphVertexLayout()`
/// (`pipeline_vertex_input_mismatch`), the layout for the placement (`layout_mismatch`: the
/// helper's range among the push-constant ranges, binding 0 of set 0 a combined image sampler,
/// and for `uniform` binding 1 a dynamic uniform buffer, for `push` no binding 1), and for
/// `uniform` the per-draw buffer and offset (`draw_uniform_buffer_usage`,
/// `draw_uniform_out_of_bounds`). `recordGlyphDraw` runs it first.
[[nodiscard]] auto validateGlyphDraw(const GlyphDrawParams &params) -> terreate::Result<void>;

/// Records the draw of `params.instance_count` glyph quads into `command`, inside `scope` (the
/// application's active Dynamic Rendering instance on `command`), through the stateful Graphics
/// recorders so that the bound pipeline's vertex input and the bound buffer are checked against
/// the draw. In order, and nothing else:
///
/// 1. `graphics::recordBindPipeline` (graphics bind point),
/// 2. `graphics::recordBindDescriptorSets` (set 0; for `uniform` with the one dynamic offset
///    `draw_uniform_offset`),
/// 3. `push`: `graphics::recordPushConstants` (`GlyphPushConstants`, stages vertex and fragment,
///    offset 0); `uniform`: nothing,
/// 4. `graphics::recordBindVertexBuffers` (binding 0, `instance_offset`),
/// 5. `graphics::recordDraw` (4 vertices, `instance_count` instances, first vertex 0, first
///    instance 0).
///
/// It OWNS NOTHING and keeps no state (the `GraphicsBindingState` it uses lives for the call). It
/// never begins or ends rendering, sets no viewport or scissor, records no barrier and never
/// submits or waits: call it inside the application's own rendering scope after setting the
/// viewport and the scissor, with the atlas image in `shaderReadOnlyOptimal` and the instance data
/// written and made visible to the vertex input. A `instance_count` of 0 (after validation) records
/// nothing and succeeds. The state it leaves bound (pipeline, set, push constants, vertex
/// buffer 0) is the application's to account for.
///
/// Errors: `validateGlyphDraw` first, before any command is recorded; then the errors of the
/// recorders above, unchanged (a failure there leaves the earlier commands recorded: such an
/// error means the arguments were inconsistent with each other, and the command buffer should not
/// be submitted).
[[nodiscard]] auto recordGlyphDraw(const graphics::Device &device,
                                   const graphics::CommandBuffer &command,
                                   const graphics::RenderingScope &scope,
                                   const GlyphDrawParams &params) -> terreate::Result<void>;

} // namespace terreate::integration::asset_graphics

namespace std {
/// Lets GlyphRenderError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::GlyphRenderError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_RENDER_HPP
