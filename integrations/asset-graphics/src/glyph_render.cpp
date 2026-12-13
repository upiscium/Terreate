#include <terreate/integration/asset_graphics/glyph_render.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <utility>

#include <terreate/graphics/pipeline_commands.hpp>

namespace terreate::integration::asset_graphics {
namespace {

class GlyphRenderErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.glyph_render";
  }
  std::string message(int value) const override {
    switch (static_cast<GlyphRenderError>(value)) {
    case GlyphRenderError::invalid_request:
      return "the request or an argument is not usable";
    case GlyphRenderError::null_resource:
      return "a pipeline, layout, descriptor set or instance buffer is null";
    case GlyphRenderError::invalid_viewport:
      return "the viewport size is not finite and above 0";
    case GlyphRenderError::invalid_atlas_params:
      return "the atlas numbers (page size, px_range or edge_value) are not usable";
    case GlyphRenderError::instance_range_out_of_bounds:
      return "the instance range is beyond the instance buffer";
    case GlyphRenderError::instance_buffer_usage:
      return "the instance buffer has no vertex buffer usage";
    case GlyphRenderError::misaligned_instance_offset:
      return "the instance offset is not a multiple of 4";
    case GlyphRenderError::pipeline_vertex_input_mismatch:
      return "the pipeline's vertex input is not the glyph vertex layout";
    case GlyphRenderError::size_overflow:
      return "a size does not fit its type";
    case GlyphRenderError::layout_mismatch:
      return "the pipeline layout is not the one of glyphPipelineLayoutDescription for the "
             "placement";
    case GlyphRenderError::invalid_push_range:
      return "an application push-constant range is not usable next to the helper's range";
    case GlyphRenderError::draw_uniform_buffer_usage:
      return "the per-draw buffer has no uniform buffer usage";
    case GlyphRenderError::draw_uniform_out_of_bounds:
      return "the per-draw slot is beyond the per-draw buffer or misaligned";
    }
    return "unknown glyph render error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(GlyphRenderError error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

bool positiveFinite(float value) noexcept { return std::isfinite(value) && value > 0.0F; }

} // namespace

auto glyph_render_error_category() noexcept -> const std::error_category & {
  static const GlyphRenderErrorCategory category;
  return category;
}
auto make_error_code(GlyphRenderError error) noexcept -> std::error_code {
  return {static_cast<int>(error), glyph_render_error_category()};
}

namespace {

bool validPlacement(GlyphDataPlacement placement) noexcept {
  return placement == GlyphDataPlacement::push || placement == GlyphDataPlacement::uniform;
}

terreate::Error badPlacement(const char *operation) {
  return fail(GlyphRenderError::invalid_request, operation,
              "placement is not an enumerator: say where the per-draw data lives");
}

constexpr vk::ShaderStageFlags vertex_and_fragment =
    vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;

// `offset + count * element <= size` computed without overflow.
bool rangeFits(vk::DeviceSize size, vk::DeviceSize offset, std::uint64_t count,
               std::uint64_t element) noexcept {
  const vk::DeviceSize max = std::numeric_limits<vk::DeviceSize>::max();
  if (offset > size || element == 0 || count > (max - offset) / element)
    return false;
  return offset + (count * element) <= size;
}

} // namespace

auto glyphDescriptorSetLayoutDescription(GlyphDataPlacement placement)
    -> terreate::Result<graphics::DescriptorSetLayoutDescription> {
  if (!validPlacement(placement))
    return std::unexpected(badPlacement("glyphDescriptorSetLayoutDescription"));
  graphics::DescriptorSetLayoutDescription description;
  description.bindings = {{glyph_atlas_descriptor_binding,
                           vk::DescriptorType::eCombinedImageSampler, 1,
                           vk::ShaderStageFlagBits::eFragment}};
  if (placement == GlyphDataPlacement::uniform)
    description.bindings.push_back({glyph_draw_descriptor_binding,
                                    vk::DescriptorType::eUniformBufferDynamic, 1,
                                    vertex_and_fragment});
  return description;
}

auto glyphPushConstantRanges(GlyphDataPlacement placement)
    -> terreate::Result<std::vector<vk::PushConstantRange>> {
  switch (placement) {
  case GlyphDataPlacement::push:
    return std::vector<vk::PushConstantRange>{
        vk::PushConstantRange{vertex_and_fragment, 0, glyph_push_constant_bytes}};
  case GlyphDataPlacement::uniform:
    return std::vector<vk::PushConstantRange>{};
  }
  return std::unexpected(badPlacement("glyphPushConstantRanges"));
}

auto glyphFreePushConstantSpace(GlyphDataPlacement placement, std::uint32_t max_push_constants_size)
    -> terreate::Result<GlyphPushConstantSpace> {
  switch (placement) {
  case GlyphDataPlacement::push:
    // Bytes 28 and up are unread, but both graphics stages belong to the helper's range.
    return GlyphPushConstantSpace{glyph_push_constant_bytes, 0};
  case GlyphDataPlacement::uniform:
    return GlyphPushConstantSpace{0, max_push_constants_size};
  }
  return std::unexpected(badPlacement("glyphFreePushConstantSpace"));
}

auto glyphPipelineLayoutDescription(GlyphDataPlacement placement,
                                    std::span<const vk::PushConstantRange> application_ranges,
                                    std::uint32_t max_push_constants_size)
    -> terreate::Result<graphics::PipelineLayoutDescription> {
  auto helper = glyphPushConstantRanges(placement);
  if (!helper)
    return std::unexpected(helper.error());
  const auto bad = [&](const std::string &detail) {
    return std::unexpected(
        fail(GlyphRenderError::invalid_push_range, "glyphPipelineLayoutDescription", detail));
  };
  for (const auto &used : *helper) {
    if (std::uint64_t{used.offset} + used.size > max_push_constants_size)
      return bad("the helper's own push-constant range does not fit the limit of " +
                 std::to_string(max_push_constants_size) + " bytes");
  }
  const auto overlaps = [](const vk::PushConstantRange &a, const vk::PushConstantRange &b) {
    return std::uint64_t{a.offset} < std::uint64_t{b.offset} + b.size &&
           std::uint64_t{b.offset} < std::uint64_t{a.offset} + a.size;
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
    for (const auto &used : *helper) {
      if (overlaps(range, used))
        return bad(name + " shares bytes with the helper's push-constant range");
      if (range.stageFlags & used.stageFlags)
        return bad(name + " names a stage that the helper's range already has (Vulkan allows one "
                          "push-constant range per stage; `push` has vertex and fragment: use "
                          "`uniform` to keep push constants for the application)");
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (range.stageFlags & application_ranges[j].stageFlags)
        return bad(name + " shares a stage with range " + std::to_string(j) +
                   " (Vulkan allows one push-constant range per stage)");
    }
  }
  graphics::PipelineLayoutDescription description;
  description.push_constant_ranges = std::move(*helper);
  description.push_constant_ranges.insert(description.push_constant_ranges.end(),
                                          application_ranges.begin(), application_ranges.end());
  return description;
}

auto glyphVertexLayout() -> terreate::Result<graphics::VertexLayout> {
  return graphics::vertexLayout(
      graphics::VertexBindingSpec{0, vk::VertexInputRate::eInstance},
      graphics::vertexAttribute<&GlyphInstance::position>(0, vk::Format::eR32G32Sfloat),
      graphics::vertexAttribute<&GlyphInstance::size>(1, vk::Format::eR32G32Sfloat),
      graphics::vertexAttribute<&GlyphInstance::uv>(2, vk::Format::eR32G32B32A32Sfloat),
      graphics::vertexAttribute<&GlyphInstance::color>(3, vk::Format::eR8G8B8A8Unorm),
      graphics::vertexAttribute<&GlyphInstance::page>(4, vk::Format::eR32Uint));
}

auto glyphBlendAttachmentState() -> vk::PipelineColorBlendAttachmentState {
  vk::PipelineColorBlendAttachmentState state{};
  state.blendEnable = VK_TRUE;
  state.srcColorBlendFactor = vk::BlendFactor::eOne;
  state.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
  state.colorBlendOp = vk::BlendOp::eAdd;
  state.srcAlphaBlendFactor = vk::BlendFactor::eOne;
  state.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
  state.alphaBlendOp = vk::BlendOp::eAdd;
  state.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                         vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
  return state;
}

auto glyphPipelineDescription(const GlyphPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription> {
  constexpr const char *operation = "glyphPipelineDescription";
  if (request.color_format == vk::Format::eUndefined)
    return std::unexpected(fail(GlyphRenderError::invalid_request, operation,
                                "color_format is undefined: say what the colour attachment is"));
  if (!validPlacement(request.placement))
    return std::unexpected(badPlacement(operation));
  const auto layout = glyphVertexLayout();
  if (!layout)
    return std::unexpected(layout.error());
  graphics::GraphicsPipelineDescription description;
  description.vertex_entry_point = glyph_shader_entry_point;
  description.fragment_entry_point = glyph_shader_entry_point;
  layout->applyTo(description);
  description.topology = vk::PrimitiveTopology::eTriangleStrip;
  description.primitive_restart = false;
  description.cull_mode = vk::CullModeFlagBits::eNone;
  description.depth_test_enable = false;
  description.depth_write_enable = false;
  description.color_attachment_formats = {request.color_format};
  description.color_blend_attachments = {glyphBlendAttachmentState()};
  description.depth_attachment_format = request.depth_format;
  return description;
}

auto glyphAtlasDescriptorWrite(const graphics::Image &image, const graphics::ImageView &view,
                               const graphics::Sampler &sampler)
    -> graphics::DescriptorWriteDescription {
  return graphics::combinedImageSamplerWrite(glyph_atlas_descriptor_binding, image, view, sampler,
                                             vk::ImageLayout::eShaderReadOnlyOptimal);
}

auto glyphAtlasDescriptorWrite(const GlyphAtlasGpu &atlas) -> graphics::DescriptorWriteDescription {
  return glyphAtlasDescriptorWrite(atlas.image, atlas.view, atlas.sampler);
}

auto updateGlyphAtlasDescriptor(const graphics::Device &device,
                                const graphics::DescriptorSetLayout &layout,
                                const graphics::DescriptorSet &set, const GlyphAtlasGpu &atlas)
    -> terreate::Result<void> {
  const std::array<graphics::DescriptorWriteDescription, 1> writes{
      glyphAtlasDescriptorWrite(atlas)};
  return graphics::updateDescriptorSet(device, layout, set, writes);
}

auto glyphDrawUniformSlotBytes(std::uint32_t min_uniform_buffer_offset_alignment)
    -> terreate::Result<std::uint32_t> {
  const std::uint32_t alignment = min_uniform_buffer_offset_alignment;
  if (alignment == 0 || (alignment & (alignment - 1U)) != 0)
    return std::unexpected(fail(GlyphRenderError::invalid_request, "glyphDrawUniformSlotBytes",
                                "the alignment must be a power of two above 0"));
  const std::uint64_t rounded =
      (std::uint64_t{glyph_draw_uniform_bytes} + alignment - 1U) / alignment * alignment;
  if (rounded > std::numeric_limits<std::uint32_t>::max())
    return std::unexpected(fail(GlyphRenderError::size_overflow, "glyphDrawUniformSlotBytes",
                                "the slot size does not fit 32 bits"));
  return static_cast<std::uint32_t>(rounded);
}

auto glyphDrawUniformBufferDescription(std::uint32_t slot_count, std::uint32_t slot_bytes)
    -> terreate::Result<graphics::BufferDescription> {
  constexpr const char *operation = "glyphDrawUniformBufferDescription";
  if (slot_count == 0 || slot_bytes < glyph_draw_uniform_bytes)
    return std::unexpected(fail(GlyphRenderError::invalid_request, operation,
                                "needs at least one slot of at least one block"));
  graphics::BufferDescription description;
  description.size = std::uint64_t{slot_count} * slot_bytes;
  description.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  return description;
}

auto glyphDrawDescriptorWrite(const graphics::Buffer &buffer)
    -> graphics::DescriptorWriteDescription {
  return graphics::bufferWrite(glyph_draw_descriptor_binding,
                               vk::DescriptorType::eUniformBufferDynamic, buffer, 0,
                               glyph_draw_uniform_bytes);
}

auto updateGlyphDrawDescriptor(const graphics::Device &device,
                               const graphics::DescriptorSetLayout &layout,
                               const graphics::DescriptorSet &set, const graphics::Buffer &buffer)
    -> terreate::Result<void> {
  const std::array<graphics::DescriptorWriteDescription, 1> writes{
      glyphDrawDescriptorWrite(buffer)};
  return graphics::updateDescriptorSet(device, layout, set, writes);
}

auto validateGlyphDrawNumbers(const GlyphAtlasParams &atlas, std::array<float, 2> viewport_px)
    -> terreate::Result<void> {
  constexpr const char *operation = "validateGlyphDrawNumbers";
  if (!positiveFinite(viewport_px[0]) || !positiveFinite(viewport_px[1]))
    return std::unexpected(fail(GlyphRenderError::invalid_viewport, operation,
                                "viewport_px must be finite and above 0 in both components"));
  if (!positiveFinite(atlas.page_w) || !positiveFinite(atlas.page_h) ||
      !std::isfinite(atlas.px_range) || !std::isfinite(atlas.edge_value))
    return std::unexpected(
        fail(GlyphRenderError::invalid_atlas_params, operation,
             "page_w and page_h must be finite and above 0, px_range and edge_value finite"));
  return {};
}

auto packGlyphDrawUniformSlot(std::span<std::byte> storage, std::uint32_t slot_index,
                              std::uint32_t slot_bytes, const GlyphDrawUniforms &uniforms)
    -> terreate::Result<void> {
  const std::uint64_t offset = std::uint64_t{slot_index} * slot_bytes;
  if (slot_bytes < glyph_draw_uniform_bytes || offset + glyph_draw_uniform_bytes > storage.size())
    return std::unexpected(fail(GlyphRenderError::draw_uniform_out_of_bounds,
                                "packGlyphDrawUniformSlot",
                                "the slot does not lie inside the storage"));
  std::memcpy(storage.data() + offset, &uniforms, sizeof(GlyphDrawUniforms));
  return {};
}

auto writeGlyphDrawUniforms(graphics::Buffer &buffer, std::uint32_t slot_index,
                            std::uint32_t slot_bytes, const GlyphAtlasParams &atlas,
                            std::array<float, 2> viewport_px) -> terreate::Result<void> {
  constexpr const char *operation = "writeGlyphDrawUniforms";
  if (const auto numbers = validateGlyphDrawNumbers(atlas, viewport_px); !numbers)
    return numbers;
  const auto *configuration = buffer.valid() ? buffer.configuration() : nullptr;
  if (configuration == nullptr)
    return std::unexpected(fail(GlyphRenderError::null_resource, operation,
                                "the uniform buffer is null or moved-from"));
  const std::uint64_t offset = std::uint64_t{slot_index} * slot_bytes;
  if (slot_bytes < glyph_draw_uniform_bytes ||
      offset + glyph_draw_uniform_bytes > configuration->size)
    return std::unexpected(fail(GlyphRenderError::draw_uniform_out_of_bounds, operation,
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
      packGlyphDrawUniformSlot(std::span<std::byte>{static_cast<std::byte *>(target),
                                                    static_cast<std::size_t>(configuration->size)},
                               slot_index, slot_bytes, glyphDrawUniforms(atlas, viewport_px));
  const auto flushed = packed ? buffer.flush(offset, glyph_draw_uniform_bytes) : packed;
  if (!was_mapped) {
    // Unmapping is not conditional on the flush: a flush error must not leave the mapping behind.
    const auto unmapped = buffer.unmap();
    if (flushed && !unmapped)
      return unmapped;
  }
  return flushed;
}

auto glyphInstanceBufferDescription(std::size_t count, graphics::BufferMemoryIntent intent)
    -> terreate::Result<graphics::BufferDescription> {
  constexpr const char *operation = "glyphInstanceBufferDescription";
  if (count == 0)
    return std::unexpected(
        fail(GlyphRenderError::invalid_request, operation, "a buffer of 0 instances"));
  constexpr std::size_t instance_bytes = sizeof(GlyphInstance);
  if (count > std::numeric_limits<std::size_t>::max() / instance_bytes)
    return std::unexpected(fail(GlyphRenderError::size_overflow, operation,
                                "count * sizeof(GlyphInstance) does not fit std::size_t"));
  graphics::BufferDescription description;
  description.size = static_cast<vk::DeviceSize>(count * instance_bytes);
  description.usage =
      vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst;
  description.allocation = graphics::bufferAllocationFor(intent);
  return description;
}

auto validateGlyphInstanceRange(const GlyphInstanceSlice &slice) -> terreate::Result<void> {
  constexpr const char *operation = "validateGlyphInstanceRange";
  if (!(slice.buffer_usage & vk::BufferUsageFlagBits::eVertexBuffer))
    return std::unexpected(fail(GlyphRenderError::instance_buffer_usage, operation,
                                "the instance buffer was not created with eVertexBuffer"));
  if (slice.offset % 4 != 0)
    return std::unexpected(fail(GlyphRenderError::misaligned_instance_offset, operation,
                                "the instance offset is " + std::to_string(slice.offset)));
  const auto bytes = static_cast<vk::DeviceSize>(sizeof(GlyphInstance));
  const vk::DeviceSize max = std::numeric_limits<vk::DeviceSize>::max();
  if (slice.offset > slice.buffer_size || slice.count > (max - slice.offset) / bytes ||
      slice.offset + (static_cast<vk::DeviceSize>(slice.count) * bytes) > slice.buffer_size)
    return std::unexpected(fail(GlyphRenderError::instance_range_out_of_bounds, operation,
                                std::to_string(slice.count) + " instances at offset " +
                                    std::to_string(slice.offset) + " do not fit a buffer of " +
                                    std::to_string(slice.buffer_size) + " bytes"));
  return {};
}

auto validateGlyphDraw(const GlyphDrawParams &params) -> terreate::Result<void> {
  constexpr const char *operation = "validateGlyphDraw";
  if (params.pipeline == nullptr || !params.pipeline->valid() || params.layout == nullptr ||
      !params.layout->valid() || params.descriptor_set == nullptr ||
      !params.descriptor_set->valid() || params.instance_buffer == nullptr ||
      !params.instance_buffer->valid())
    return std::unexpected(fail(GlyphRenderError::null_resource, operation,
                                "pipeline, layout, descriptor_set and instance_buffer must all be "
                                "non-null and valid"));
  if (!validPlacement(params.placement))
    return std::unexpected(badPlacement(operation));
  const bool uniform = params.placement == GlyphDataPlacement::uniform;
  // The numbers are in the push constants only for `push`; for `uniform` they are in the slot,
  // which writeGlyphDrawUniforms validated when it was written.
  if (!uniform) {
    if (const auto numbers = validateGlyphDrawNumbers(params.atlas, params.viewport_px); !numbers)
      return numbers;
  }
  const auto *buffer_configuration = params.instance_buffer->configuration();
  if (buffer_configuration == nullptr)
    return std::unexpected(fail(GlyphRenderError::null_resource, operation,
                                "the instance buffer has no configuration"));
  if (const auto range =
          validateGlyphInstanceRange({buffer_configuration->size, buffer_configuration->usage,
                                      params.instance_offset, params.instance_count});
      !range)
    return std::unexpected(range.error());
  const auto *pipeline_configuration = params.pipeline->configuration();
  if (pipeline_configuration == nullptr)
    return std::unexpected(
        fail(GlyphRenderError::null_resource, operation, "the pipeline has no configuration"));
  const auto layout = glyphVertexLayout();
  if (!layout)
    return std::unexpected(layout.error());
  const auto &effective = pipeline_configuration->effective;
  if (!std::ranges::equal(effective.vertex_bindings, layout->bindings()) ||
      !std::ranges::equal(effective.vertex_attributes, layout->attributes()) ||
      effective.topology != vk::PrimitiveTopology::eTriangleStrip)
    return std::unexpected(
        fail(GlyphRenderError::pipeline_vertex_input_mismatch, operation,
             "the vertex input or topology is not the glyph one: build the pipeline from "
             "glyphPipelineDescription"));

  // The layout: the helper's push-constant range among the ranges (the application may add its
  // own), and set 0 with the atlas sampler at binding 0 (and, for `uniform`, the dynamic per-draw
  // buffer at binding 1; for `push` nothing at binding 1).
  const auto *layout_configuration = params.layout->configuration();
  if (layout_configuration == nullptr)
    return std::unexpected(fail(GlyphRenderError::null_resource, operation,
                                "the pipeline layout has no configuration"));
  const auto &ranges = layout_configuration->effective.push_constant_ranges;
  const auto wanted_ranges = glyphPushConstantRanges(params.placement);
  if (!wanted_ranges)
    return std::unexpected(wanted_ranges.error());
  const bool ranges_ok =
      std::ranges::all_of(*wanted_ranges, [&](const vk::PushConstantRange &want) {
        return std::ranges::find(ranges, want) != ranges.end();
      });
  bool atlas_binding_ok = false;
  bool draw_binding_ok = false;
  bool draw_binding_present = false;
  if (!layout_configuration->set_layout_descriptions.empty()) {
    for (const auto &binding : layout_configuration->set_layout_descriptions[0].bindings) {
      if (binding.binding == glyph_atlas_descriptor_binding &&
          binding.descriptor_type == vk::DescriptorType::eCombinedImageSampler &&
          binding.descriptor_count == 1 &&
          (binding.stage_flags & vk::ShaderStageFlagBits::eFragment))
        atlas_binding_ok = true;
      if (binding.binding == glyph_draw_descriptor_binding) {
        draw_binding_present = true;
        draw_binding_ok = binding.descriptor_type == vk::DescriptorType::eUniformBufferDynamic &&
                          binding.descriptor_count == 1 &&
                          (binding.stage_flags & vertex_and_fragment) == vertex_and_fragment;
      }
    }
  }
  if (!ranges_ok || !atlas_binding_ok || (uniform ? !draw_binding_ok : draw_binding_present))
    return std::unexpected(fail(
        GlyphRenderError::layout_mismatch, operation,
        "the pipeline layout is not the one of glyphPipelineLayoutDescription(placement): set 0 "
        "with the atlas sampler at binding 0 (and for `uniform` the dynamic buffer at binding 1, "
        "for `push` no binding 1) and the push-constant range of "
        "glyphPushConstantRanges(placement)"));

  // The per-draw uniform buffer of the `uniform` placement.
  if (uniform) {
    if (params.draw_uniform_buffer == nullptr || !params.draw_uniform_buffer->valid())
      return std::unexpected(fail(GlyphRenderError::null_resource, operation,
                                  "the `uniform` placement needs draw_uniform_buffer"));
    const auto *draw_configuration = params.draw_uniform_buffer->configuration();
    if (draw_configuration == nullptr)
      return std::unexpected(fail(GlyphRenderError::null_resource, operation,
                                  "the per-draw uniform buffer has no configuration"));
    if (!(draw_configuration->usage & vk::BufferUsageFlagBits::eUniformBuffer))
      return std::unexpected(fail(GlyphRenderError::draw_uniform_buffer_usage, operation,
                                  "the per-draw buffer was not created with eUniformBuffer"));
    if (params.draw_uniform_offset % 16 != 0 ||
        !rangeFits(draw_configuration->size, params.draw_uniform_offset, 1,
                   glyph_draw_uniform_bytes))
      return std::unexpected(fail(GlyphRenderError::draw_uniform_out_of_bounds, operation,
                                  "the draw slot at offset " +
                                      std::to_string(params.draw_uniform_offset) +
                                      " is misaligned or does not fit the per-draw buffer"));
  }
  return {};
}

auto recordGlyphDraw(const graphics::Device &device, const graphics::CommandBuffer &command,
                     const graphics::RenderingScope &scope, const GlyphDrawParams &params)
    -> terreate::Result<void> {
  if (const auto valid = validateGlyphDraw(params); !valid)
    return valid;
  if (params.instance_count == 0)
    return {};

  graphics::GraphicsBindingState state;
  if (const auto bound = graphics::recordBindPipeline(device, command, *params.pipeline, state);
      !bound)
    return bound;

  const std::array<const graphics::DescriptorSet *, 1> sets{params.descriptor_set};
  const std::array<std::uint32_t, 1> dynamic_offsets{params.draw_uniform_offset};
  const bool uniform = params.placement == GlyphDataPlacement::uniform;
  if (const auto bound = graphics::recordBindDescriptorSets(
          device, command, vk::PipelineBindPoint::eGraphics, *params.layout, 0, sets,
          uniform ? std::span<const std::uint32_t>{dynamic_offsets}
                  : std::span<const std::uint32_t>{});
      !bound)
    return bound;

  if (!uniform) {
    const GlyphPushConstants constants = glyphPushConstants(params.atlas, params.viewport_px);
    if (const auto pushed =
            graphics::recordPushConstants(device, command, *params.layout, vertex_and_fragment, 0,
                                          std::as_bytes(std::span{&constants, 1}));
        !pushed)
      return pushed;
  }

  const std::array<graphics::VertexBufferBinding, 1> vertex_buffers{
      graphics::VertexBufferBinding{params.instance_buffer, params.instance_offset}};
  if (const auto bound =
          graphics::recordBindVertexBuffers(device, command, 0, vertex_buffers, state);
      !bound)
    return bound;

  return graphics::recordDraw(device, command, scope, state, 4, params.instance_count, 0, 0);
}

} // namespace terreate::integration::asset_graphics
