// The GPU side of examples/text, without a window: everything that does not depend on the size of
// the Swapchain. It is shared by the example (main.cpp, which owns the window, the Swapchain and
// the frame loop) and by an offscreen CTest that draws the same scene into an image on every
// device, so that the gate runs this code even where no window system exists.
//
// What a Scene does, in the order of docs/architecture/asset_graphics_glyph.md ("Drawing text
// with a baked atlas"):
//   1. uploads both atlases (uploadGlyphAtlasBlocking: the upload happens once, before the frame
//      loop, so waiting for it is the simple choice; textured_quad's retirement-queue upload is
//      the non-blocking alternative) and indexes them (GlyphIndex);
//   2. builds the instances of the STATIC lines once (buildGlyphInstances) into one buffer;
//   3. creates the shader modules, the descriptor set layout, the pipeline layout (for the
//   placement
//      of the per-draw data the application chose; main.cpp uses `uniform`), a descriptor
//      pool with one set per atlas (updateGlyphAtlasDescriptor, and for `uniform` also
//      updateGlyphDrawDescriptor) and the two pipelines;
//   4. per frame, builds the instances of the DYNAMIC line into a buffer leased from a
//      TransientBufferPool, and records the three draws (recordGlyphDraw) into the application's
//      own rendering scope. For `uniform`, `updateFrame` first writes the per-draw numbers of the
//      atlases (viewport size and atlas params) into one slot per atlas of a dynamic uniform buffer
//      (writeGlyphDrawUniforms); the third draw (the dynamic line) reuses the field atlas's slot.
// It never begins rendering, sets no viewport or scissor, records no barrier, submits nothing and
// waits for nothing except the one upload: those stay with the caller.
#ifndef TERREATE_EXAMPLES_TEXT_TEXT_SCENE_HPP
#define TERREATE_EXAMPLES_TEXT_TEXT_SCENE_HPP

#include "text_content.hpp"

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/transient_allocator.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/glyph_index.hpp>
#include <terreate/integration/asset_graphics/glyph_render.hpp>
#include <terreate/integration/asset_graphics/glyph_shaders.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace text_example {
namespace graphics = terreate::graphics;

/// The same error with the step that failed added as context.
template <typename T>
[[nodiscard]] std::unexpected<terreate::Error> failed(const terreate::Result<T> &result,
                                                      std::string_view step) {
  return std::unexpected(
      terreate::Error(result.error().code(), std::string(step), result.error().detail()));
}

/// An atlas on the GPU with its glyph lookup and its descriptor set.
struct AtlasOnGpu {
  std::optional<ag::GlyphAtlasUploadResult> upload{};
  ag::GlyphIndex index{};
  std::optional<graphics::DescriptorSet> set{};
};

/// What a frame's dynamic line is: the buffer it was written to and how many glyphs it holds.
struct DynamicLine {
  std::optional<graphics::TransientBuffer> lease{};
  std::uint32_t count = 0;
};

/// What the application decides when it makes a Scene (nothing here has a default that hides a
/// decision: the placement is required).
struct SceneOptions {
  /// Where the per-draw data (viewport size and atlas numbers) lives (`GlyphDataPlacement`):
  /// REQUIRED, 0 is invalid. `uniform` is the standard (a dynamic uniform buffer with one slot per
  /// atlas; no push constants are used); `push` sends the 28-byte block as push constants.
  ag::GlyphDataPlacement placement{};
  /// `VkPhysicalDeviceLimits::minUniformBufferOffsetAlignment` of the device: the size of a slot of
  /// the per-draw buffer is rounded up to it (read only for `uniform`).
  std::uint32_t uniform_offset_alignment = 0;
};

class Scene {
public:
  Scene(const Scene &) = delete;
  Scene &operator=(const Scene &) = delete;
  Scene(Scene &&) noexcept = default;
  Scene &operator=(Scene &&) noexcept = default;
  ~Scene() = default;

  /// Everything that depends on the device but not on the Swapchain, for a colour attachment of
  /// `color_format`, with the per-draw data in the placement of `options`. The allocator, the
  /// device and the queue must outlive the scene.
  [[nodiscard]] static auto create(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, SceneContent content,
                                   vk::Format color_format, const SceneOptions &options)
      -> terreate::Result<Scene>;

  /// The pipelines depend on the colour format only: rebuild them when the format of the
  /// Swapchain changes. No frame that uses the old ones may be in flight.
  [[nodiscard]] auto rebuildPipelines(const graphics::Device &device, vk::Format color_format)
      -> terreate::Result<void>;

  /// Builds the dynamic line of `frame` and writes it into a buffer leased from the pool.
  [[nodiscard]] auto prepareDynamic(std::uint64_t frame) -> terreate::Result<DynamicLine>;

  /// `uniform`: writes the per-draw numbers of the two atlases for a render area of `viewport_px`
  /// into the per-draw buffer (one slot per atlas); call it before `recordDraws` whenever the
  /// viewport changes. The GPU must not be reading the buffer: this example has one frame in
  /// flight, so call it after the previous frame's fence has signalled. A no-op for `push`.
  [[nodiscard]] auto updateFrame(std::array<float, 2> viewport_px) -> terreate::Result<void>;

  /// Records the draws of the three groups into `scope` (the caller's rendering scope, with its
  /// viewport and scissor set): the field lines, the coverage lines, the dynamic line.
  [[nodiscard]] auto recordDraws(const graphics::Device &device,
                                 const graphics::CommandBuffer &command,
                                 const graphics::RenderingScope &scope,
                                 std::array<float, 2> viewport_px, const DynamicLine &dynamic) const
      -> terreate::Result<void>;

  /// Hands the frame's buffer back with the receipt of the submission that used it. The fence of
  /// the receipt must stay alive and unreset until `collectDynamic` has seen it complete.
  [[nodiscard]] auto releaseDynamic(DynamicLine &dynamic,
                                    const graphics::SubmissionReceipt &receipt)
      -> terreate::Result<void>;

  /// Frees the buffers whose submissions have completed (a non-blocking poll).
  [[nodiscard]] auto collectDynamic(std::uint64_t generation)
      -> terreate::Result<graphics::TransientCollectReport>;

  [[nodiscard]] auto poolStatistics() const noexcept -> graphics::TransientPoolStatistics {
    return pool_->statistics();
  }
  /// The glyphs one frame draws: the static lines and the dynamic one.
  [[nodiscard]] auto glyphCount() const noexcept -> std::size_t {
    return field_instances_.size() + coverage_instances_.size() + content_.counter.bits;
  }
  [[nodiscard]] auto atlasCount() const noexcept -> std::size_t { return 2; }
  [[nodiscard]] auto kinds() const -> std::string;
  [[nodiscard]] auto content() const noexcept -> const SceneContent & { return content_; }
  /// The static instances as built, for inspection.
  [[nodiscard]] auto fieldInstances() const noexcept -> std::span<const ag::GlyphInstance> {
    return field_instances_;
  }
  [[nodiscard]] auto coverageInstances() const noexcept -> std::span<const ag::GlyphInstance> {
    return coverage_instances_;
  }

private:
  Scene() = default;

  [[nodiscard]] auto buildStaticInstances() -> terreate::Result<void>;
  [[nodiscard]] auto uploadAtlas(const graphics::Device &device,
                                 const graphics::Allocator &allocator, graphics::Queue queue,
                                 const asset::GlyphAtlas &atlas, AtlasOnGpu &gpu)
      -> terreate::Result<void>;
  [[nodiscard]] auto createStaticBuffer(const graphics::Allocator &allocator)
      -> terreate::Result<void>;
  [[nodiscard]] auto createPipelineState(graphics::Device &device,
                                         const graphics::Allocator &allocator,
                                         const SceneOptions &options) -> terreate::Result<void>;
  [[nodiscard]] auto drawParams(const AtlasOnGpu &atlas, const graphics::GraphicsPipeline &pipeline,
                                std::size_t atlas_slot, const graphics::Buffer &buffer,
                                vk::DeviceSize offset, std::uint32_t count,
                                std::array<float, 2> viewport_px) const -> ag::GlyphDrawParams;

  SceneContent content_{};
  std::vector<ag::GlyphInstance> field_instances_{};
  std::vector<ag::GlyphInstance> coverage_instances_{};
  // Declared so that destruction goes from the pipelines to the layouts and modules they were made
  // from, and from the sets to their pool.
  std::optional<graphics::ShaderModule> vertex_module_{};
  std::optional<graphics::ShaderModule> field_fragment_{};
  std::optional<graphics::ShaderModule> coverage_fragment_{};
  std::optional<graphics::DescriptorSetLayout> set_layout_{};
  std::optional<graphics::PipelineLayout> pipeline_layout_{};
  std::optional<graphics::DescriptorPool> descriptor_pool_{};
  ag::GlyphDataPlacement placement_{};
  std::uint32_t slot_bytes_ = 0;
  std::optional<graphics::Buffer> draw_buffer_{};
  AtlasOnGpu field_{};
  AtlasOnGpu coverage_{};
  std::optional<graphics::Buffer> static_buffer_{};
  std::optional<graphics::TransientBufferPool> pool_{};
  graphics::BufferDescription dynamic_description_{};
  std::optional<graphics::GraphicsPipeline> field_pipeline_{};
  std::optional<graphics::GraphicsPipeline> coverage_pipeline_{};
};

namespace detail {

[[nodiscard]] inline auto makeModule(const graphics::Device &device, ag::GlyphShader shader)
    -> terreate::Result<graphics::ShaderModule> {
  const auto binary = graphics::SpirvBinary::fromWords(ag::glyphShaderSpirv(shader));
  if (!binary)
    return failed(binary, "the embedded glyph SPIR-V");
  return graphics::createShaderModule(device, *binary);
}

/// The instances of the lines of one atlas, in order: each line built with its own policy (an
/// exact coverage line and a stretched one share an atlas), appended to `out`.
[[nodiscard]] inline auto appendRows(const ag::GlyphIndex &index, const SceneContent &content,
                                     AtlasSlot slot, std::vector<ag::GlyphInstance> &out)
    -> terreate::Result<void> {
  for (const TextRow &row : content.rows) {
    if (row.atlas != slot)
      continue;
    const auto placements = rowPlacements(row);
    // MissingGlyphPolicy::error: a glyph that is not in the atlas is never silently invisible.
    const ag::GlyphQuadOptions options(ag::MissingGlyphPolicy::error, row.scale, row.pixel_snap,
                                       content.blank);
    const auto report = ag::buildGlyphInstances(index, placements, options, out);
    if (!report)
      return failed(report, "buildGlyphInstances");
  }
  return {};
}

} // namespace detail

inline auto Scene::buildStaticInstances() -> terreate::Result<void> {
  if (auto built = detail::appendRows(field_.index, content_, AtlasSlot::field, field_instances_);
      !built)
    return built;
  return detail::appendRows(coverage_.index, content_, AtlasSlot::coverage, coverage_instances_);
}

inline auto Scene::uploadAtlas(const graphics::Device &device, const graphics::Allocator &allocator,
                               graphics::Queue queue, const asset::GlyphAtlas &atlas,
                               AtlasOnGpu &gpu) -> terreate::Result<void> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  auto uploaded = ag::uploadGlyphAtlasBlocking(
      device, allocator, queue, atlas, timeout_ns,
      ag::GlyphAtlasUploadConvenienceDescription(ag::Rgb8Policy::expand_to_rgba8, 0.0F));
  if (!uploaded)
    return failed(uploaded, "upload the glyph atlas");
  gpu.upload.emplace(std::move(*uploaded));
  auto index = ag::GlyphIndex::build(atlas, 0.0F);
  if (!index)
    return failed(index, "index the glyph atlas");
  gpu.index = std::move(*index);
  auto set = descriptor_pool_->allocate(*set_layout_);
  if (!set)
    return failed(set, "allocate the atlas descriptor set");
  gpu.set.emplace(std::move(*set));
  if (auto written =
          ag::updateGlyphAtlasDescriptor(device, *set_layout_, *gpu.set, gpu.upload->atlas);
      !written)
    return written;
  if (placement_ == ag::GlyphDataPlacement::uniform)
    return ag::updateGlyphDrawDescriptor(device, *set_layout_, *gpu.set, *draw_buffer_);
  return {};
}

inline auto Scene::createStaticBuffer(const graphics::Allocator &allocator)
    -> terreate::Result<void> {
  // The static text is written once and never touched again: a host-visible buffer filled through
  // its mapping and flushed. Larger static text would use BufferMemoryIntent::device_local and an
  // UploadBatch, as the vertex buffer of examples/textured_quad does.
  const std::size_t count = field_instances_.size() + coverage_instances_.size();
  const auto description = ag::glyphInstanceBufferDescription(
      count, graphics::BufferMemoryIntent::host_sequential_write);
  if (!description)
    return failed(description, "describe the static instance buffer");
  auto buffer = graphics::createBuffer(allocator, *description);
  if (!buffer)
    return failed(buffer, "create the static instance buffer");
  auto mapped = buffer->map();
  if (!mapped)
    return failed(mapped, "map the static instance buffer");
  auto *bytes = static_cast<std::byte *>(*mapped);
  std::memcpy(bytes, field_instances_.data(), field_instances_.size() * sizeof(ag::GlyphInstance));
  std::memcpy(bytes + (field_instances_.size() * sizeof(ag::GlyphInstance)),
              coverage_instances_.data(), coverage_instances_.size() * sizeof(ag::GlyphInstance));
  if (auto flushed = buffer->flush(); !flushed)
    return flushed;
  static_buffer_.emplace(std::move(*buffer));
  return {};
}

inline auto Scene::createPipelineState(graphics::Device &device,
                                       const graphics::Allocator &allocator,
                                       const SceneOptions &options) -> terreate::Result<void> {
  placement_ = options.placement;
  auto vertex = detail::makeModule(device, ag::glyphVertexShaderFor(placement_));
  if (!vertex)
    return failed(vertex, "the vertex shader module");
  vertex_module_.emplace(std::move(*vertex));
  auto field_fragment =
      detail::makeModule(device, ag::glyphFragmentShaderFor(content_.field.kind, placement_));
  if (!field_fragment)
    return failed(field_fragment, "the field fragment shader module");
  field_fragment_.emplace(std::move(*field_fragment));
  auto coverage_fragment =
      detail::makeModule(device, ag::glyphFragmentShaderFor(content_.coverage.kind, placement_));
  if (!coverage_fragment)
    return failed(coverage_fragment, "the coverage fragment shader module");
  coverage_fragment_.emplace(std::move(*coverage_fragment));

  const auto set_layout_description = ag::glyphDescriptorSetLayoutDescription(placement_);
  if (!set_layout_description)
    return failed(set_layout_description, "describe the descriptor set layout");
  auto set_layout = graphics::createDescriptorSetLayout(device, *set_layout_description);
  if (!set_layout)
    return failed(set_layout, "the descriptor set layout");
  set_layout_.emplace(std::move(*set_layout));
  const std::array<const graphics::DescriptorSetLayout *, 1> layouts{&*set_layout_};
  const auto layout_description = ag::glyphPipelineLayoutDescription(placement_);
  if (!layout_description)
    return failed(layout_description, "describe the pipeline layout");
  auto pipeline_layout = graphics::createPipelineLayout(device, layouts, *layout_description);
  if (!pipeline_layout)
    return failed(pipeline_layout, "the pipeline layout");
  pipeline_layout_.emplace(std::move(*pipeline_layout));
  // One set per atlas, from a pool sized from the layout it serves.
  const auto pool_description = graphics::descriptorPoolDescriptionFor(layouts, 2);
  if (!pool_description)
    return failed(pool_description, "describe the descriptor pool");
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!pool)
    return failed(pool, "the descriptor pool");
  descriptor_pool_.emplace(std::move(*pool));
  if (placement_ == ag::GlyphDataPlacement::uniform) {
    // The per-draw numbers: one slot per atlas, each a multiple of the device's
    // minUniformBufferOffsetAlignment so that its offset can be a dynamic offset.
    const auto slot_bytes = ag::glyphDrawUniformSlotBytes(options.uniform_offset_alignment);
    if (!slot_bytes)
      return failed(slot_bytes, "the per-draw slot size");
    slot_bytes_ = *slot_bytes;
    const auto description = ag::glyphDrawUniformBufferDescription(2, slot_bytes_);
    if (!description)
      return failed(description, "describe the per-draw uniform buffer");
    auto buffer = graphics::createBuffer(allocator, *description);
    if (!buffer)
      return failed(buffer, "create the per-draw uniform buffer");
    draw_buffer_.emplace(std::move(*buffer));
  }
  return {};
}

inline auto Scene::updateFrame(std::array<float, 2> viewport_px) -> terreate::Result<void> {
  if (placement_ != ag::GlyphDataPlacement::uniform)
    return {};
  const std::array<const AtlasOnGpu *, 2> atlases{&field_, &coverage_};
  for (std::size_t slot = 0; slot < atlases.size(); ++slot) {
    if (auto written =
            ag::writeGlyphDrawUniforms(*draw_buffer_, static_cast<std::uint32_t>(slot), slot_bytes_,
                                       atlases[slot]->upload->atlas.params, viewport_px);
        !written)
      return failed(written, "write the per-draw uniforms");
  }
  return {};
}

inline auto Scene::rebuildPipelines(const graphics::Device &device, vk::Format color_format)
    -> terreate::Result<void> {
  // The description is plain data; the shader modules and the layout are arguments of
  // createGraphicsPipeline. The blend state is the premultiplied one the shaders need.
  ag::GlyphPipelineRequest request;
  request.placement = placement_;
  request.color_format = color_format;
  const auto description = ag::glyphPipelineDescription(request);
  if (!description)
    return failed(description, "describe the glyph pipeline");
  auto field = graphics::createGraphicsPipeline(device, *pipeline_layout_, *vertex_module_,
                                                *field_fragment_, *description);
  if (!field)
    return failed(field, "the field pipeline");
  auto coverage = graphics::createGraphicsPipeline(device, *pipeline_layout_, *vertex_module_,
                                                   *coverage_fragment_, *description);
  if (!coverage)
    return failed(coverage, "the coverage pipeline");
  field_pipeline_.reset();
  coverage_pipeline_.reset();
  field_pipeline_.emplace(std::move(*field));
  coverage_pipeline_.emplace(std::move(*coverage));
  return {};
}

inline auto Scene::create(graphics::Device &device, const graphics::Allocator &allocator,
                          graphics::Queue queue, SceneContent content, vk::Format color_format,
                          const SceneOptions &options) -> terreate::Result<Scene> {
  Scene scene;
  scene.content_ = std::move(content);
  if (auto state = scene.createPipelineState(device, allocator, options); !state)
    return std::unexpected(state.error());
  if (auto field = scene.uploadAtlas(device, allocator, queue, scene.content_.field, scene.field_);
      !field)
    return std::unexpected(field.error());
  if (auto coverage =
          scene.uploadAtlas(device, allocator, queue, scene.content_.coverage, scene.coverage_);
      !coverage)
    return std::unexpected(coverage.error());
  if (auto built = scene.buildStaticInstances(); !built)
    return std::unexpected(built.error());
  if (auto buffer = scene.createStaticBuffer(allocator); !buffer)
    return std::unexpected(buffer.error());
  // The dynamic line: one description for the largest frame, a pool that serves the same buffer
  // again once the GPU is done with it.
  auto description = ag::glyphInstanceBufferDescription(
      scene.content_.counter.bits, graphics::BufferMemoryIntent::host_sequential_write);
  if (!description)
    return failed(description, "describe the dynamic instance buffer");
  scene.dynamic_description_ = *description;
  auto pool = graphics::createTransientBufferPool(allocator, {});
  if (!pool)
    return failed(pool, "the transient buffer pool");
  scene.pool_.emplace(std::move(*pool));
  if (auto pipelines = scene.rebuildPipelines(device, color_format); !pipelines)
    return std::unexpected(pipelines.error());
  return scene;
}

inline auto Scene::prepareDynamic(std::uint64_t frame) -> terreate::Result<DynamicLine> {
  std::vector<ag::GlyphInstance> instances;
  const auto placements = counterPlacements(content_.counter, frame);
  const ag::GlyphQuadOptions options(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact,
                                     false, content_.blank);
  const auto report = ag::buildGlyphInstances(field_.index, placements, options, instances);
  if (!report)
    return failed(report, "buildGlyphInstances (dynamic line)");
  auto lease = pool_->acquire(dynamic_description_);
  if (!lease)
    return failed(lease, "lease the dynamic instance buffer");
  graphics::Buffer &buffer = *lease->buffer();
  if (!buffer.mapped()) {
    if (auto mapped = buffer.map(); !mapped)
      return failed(mapped, "map the leased buffer");
  }
  std::memcpy(buffer.mappedData(), instances.data(), instances.size() * sizeof(ag::GlyphInstance));
  if (auto flushed = buffer.flush(); !flushed)
    return failed(flushed, "flush the leased buffer");
  DynamicLine line;
  line.count = static_cast<std::uint32_t>(instances.size());
  line.lease.emplace(std::move(*lease));
  return line;
}

inline auto Scene::drawParams(const AtlasOnGpu &atlas, const graphics::GraphicsPipeline &pipeline,
                              std::size_t atlas_slot, const graphics::Buffer &buffer,
                              vk::DeviceSize offset, std::uint32_t count,
                              std::array<float, 2> viewport_px) const -> ag::GlyphDrawParams {
  ag::GlyphDrawParams params;
  params.pipeline = &pipeline;
  params.layout = &*pipeline_layout_;
  params.descriptor_set = &*atlas.set;
  params.instance_buffer = &buffer;
  params.instance_offset = offset;
  params.instance_count = count;
  params.placement = placement_;
  if (placement_ == ag::GlyphDataPlacement::uniform) {
    // The numbers are in the atlas's slot (updateFrame); the dynamic offset selects it.
    params.draw_uniform_buffer = &*draw_buffer_;
    params.draw_uniform_offset = static_cast<std::uint32_t>(atlas_slot * slot_bytes_);
  } else {
    params.atlas = atlas.upload->atlas.params;
    params.viewport_px = viewport_px;
  }
  return params;
}

inline auto Scene::recordDraws(const graphics::Device &device,
                               const graphics::CommandBuffer &command,
                               const graphics::RenderingScope &scope,
                               std::array<float, 2> viewport_px, const DynamicLine &dynamic) const
    -> terreate::Result<void> {
  const auto field_count = static_cast<std::uint32_t>(field_instances_.size());
  const auto coverage_count = static_cast<std::uint32_t>(coverage_instances_.size());
  const vk::DeviceSize coverage_offset = field_instances_.size() * sizeof(ag::GlyphInstance);
  const std::array<ag::GlyphDrawParams, 3> draws{
      drawParams(field_, *field_pipeline_, 0, *static_buffer_, 0, field_count, viewport_px),
      drawParams(coverage_, *coverage_pipeline_, 1, *static_buffer_, coverage_offset,
                 coverage_count, viewport_px),
      // The dynamic line is drawn from the field atlas (its slot, slot 0).
      drawParams(field_, *field_pipeline_, 0, *dynamic.lease->buffer(), 0, dynamic.count,
                 viewport_px)};
  for (const ag::GlyphDrawParams &params : draws) {
    if (auto recorded = ag::recordGlyphDraw(device, command, scope, params); !recorded)
      return recorded;
  }
  return {};
}

inline auto Scene::releaseDynamic(DynamicLine &dynamic, const graphics::SubmissionReceipt &receipt)
    -> terreate::Result<void> {
  const std::array<graphics::SubmissionReceipt, 1> uses{receipt};
  return pool_->release(*dynamic.lease, uses);
}

inline auto Scene::collectDynamic(std::uint64_t generation)
    -> terreate::Result<graphics::TransientCollectReport> {
  return pool_->collect(generation);
}

inline auto Scene::kinds() const -> std::string {
  const auto name = [](asset::GlyphRasterKind kind) {
    switch (kind) {
    case asset::GlyphRasterKind::coverage:
      return "coverage";
    case asset::GlyphRasterKind::sdf:
      return "sdf";
    case asset::GlyphRasterKind::psdf:
      return "psdf";
    case asset::GlyphRasterKind::msdf:
      return "msdf";
    case asset::GlyphRasterKind::mtsdf:
      return "mtsdf";
    case asset::GlyphRasterKind::color_bgra:
      return "color_bgra";
    }
    return "unknown";
  };
  return std::string(name(content_.field.kind)) + "," + name(content_.coverage.kind);
}

} // namespace text_example

#endif // TERREATE_EXAMPLES_TEXT_TEXT_SCENE_HPP
