#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_RENDER_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_RENDER_HPP

#include <array>
#include <cstddef>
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
/// What the application does (the draw helper is the last step):
/// 1. `glyphShaderSpirv` -> `graphics::SpirvBinary` -> `graphics::createShaderModule`, one vertex
///    and one fragment module (`glyphFragmentShaderFor(atlas kind)`).
/// 2. `glyphDescriptorSetLayoutDescription` -> `graphics::createDescriptorSetLayout`, and
///    `glyphPipelineLayoutDescription` -> `graphics::createPipelineLayout` with that set layout.
/// 3. `glyphPipelineDescription` (edit it if needed) -> `graphics::createGraphicsPipeline`.
/// 4. A descriptor set from the application's pool, written with `updateGlyphAtlasDescriptor`.
/// 5. Per frame, inside the application's own Dynamic Rendering scope with viewport and scissor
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
};

[[nodiscard]] auto glyph_render_error_category() noexcept -> const std::error_category &;
[[nodiscard]] auto make_error_code(GlyphRenderError error) noexcept -> std::error_code;

// ---- Descriptions of the pipeline's state
// --------------------------------------------------------

/// The binding of the atlas in the descriptor set: set 0, binding 0.
inline constexpr std::uint32_t glyph_atlas_descriptor_binding = 0;

/// The descriptor set layout of the glyph shaders: ONE binding (`glyph_atlas_descriptor_binding`),
/// a combined image sampler (the shaders' `sampler2DArray`), count 1, fragment stage. The
/// immutable-sampler option is NOT used (the layout description cannot express it anyway): the
/// sampler comes from the `GlyphAtlasGpu` and is written into the set, so one layout serves every
/// atlas. Plain data: edit it before `graphics::createDescriptorSetLayout` if needed.
[[nodiscard]] auto glyphDescriptorSetLayoutDescription()
    -> graphics::DescriptorSetLayoutDescription;

/// The push-constant ranges of the glyph shaders: ONE range, stages vertex and fragment, offset 0,
/// `glyph_push_constant_bytes` (28) bytes: the `GlyphPushConstants` struct.
[[nodiscard]] auto glyphPushConstantRanges() -> std::vector<vk::PushConstantRange>;

/// `graphics::PipelineLayoutDescription` holding `glyphPushConstantRanges()`. The set layout is
/// passed to `graphics::createPipelineLayout` separately, as for every pipeline layout.
[[nodiscard]] auto glyphPipelineLayoutDescription() -> graphics::PipelineLayoutDescription;

/// The vertex input of the glyph shaders: binding 0, stride 40, per INSTANCE rate, with the
/// attributes of `GlyphInstance`: location 0 `position` (R32G32_SFLOAT, offset 0), 1 `size`
/// (R32G32_SFLOAT, 8), 2 `uv` (R32G32B32A32_SFLOAT, 16), 3 `color` (R8G8B8A8_UNORM, 32), 4 `page`
/// (R32_UINT, 36). Built with `graphics::vertexLayout` and `vertexAttribute` from the struct, so
/// the offsets cannot drift from it. The quad itself comes from `gl_VertexIndex`; there is no
/// per-vertex binding.
[[nodiscard]] auto glyphVertexLayout() -> terreate::Result<graphics::VertexLayout>;

/// What `glyphPipelineDescription` needs from the application. There is no default: a request with
/// an undefined colour format is refused.
struct GlyphPipelineRequest {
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
  /// The pipeline layout the pipeline was created with: set 0 = the glyph set layout, one push
  /// constant range of `glyphPushConstantRanges`.
  const graphics::PipelineLayout *layout = nullptr;
  /// The set written by `updateGlyphAtlasDescriptor` for the atlas being drawn.
  const graphics::DescriptorSet *descriptor_set = nullptr;
  /// A buffer of `GlyphInstance`s with `eVertexBuffer` usage.
  const graphics::Buffer *instance_buffer = nullptr;
  /// Byte offset of the first instance in `instance_buffer`; a multiple of 4.
  vk::DeviceSize instance_offset = 0;
  /// How many instances to draw, starting at `instance_offset`. 0 records nothing.
  std::uint32_t instance_count = 0;
  /// The numbers of the atlas being drawn (`GlyphAtlasGpu::params`).
  GlyphAtlasParams atlas{};
  /// The size of the render area in pixels (width, height): pixel (0, 0) is its top-left corner.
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
/// (`null_resource`), the viewport finite and above 0 (`invalid_viewport`), the atlas numbers
/// usable (`invalid_atlas_params`), the instance range (`validateGlyphInstanceRange` on the
/// buffer's creation configuration) and the pipeline's effective vertex input equal to
/// `glyphVertexLayout()` (`pipeline_vertex_input_mismatch`). `recordGlyphDraw` runs it first.
[[nodiscard]] auto validateGlyphDraw(const GlyphDrawParams &params) -> terreate::Result<void>;

/// Records the draw of `params.instance_count` glyph quads into `command`, inside `scope` (the
/// application's active Dynamic Rendering instance on `command`), through the stateful Graphics
/// recorders so that the bound pipeline's vertex input and the bound buffer are checked against
/// the draw. In order, and nothing else:
///
/// 1. `graphics::recordBindPipeline` (graphics bind point),
/// 2. `graphics::recordBindDescriptorSets` (set 0),
/// 3. `graphics::recordPushConstants` (`GlyphPushConstants`, stages vertex and fragment, offset 0),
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
