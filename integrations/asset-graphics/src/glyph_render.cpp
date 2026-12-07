#include <terreate/integration/asset_graphics/glyph_render.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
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

auto glyphDescriptorSetLayoutDescription() -> graphics::DescriptorSetLayoutDescription {
  graphics::DescriptorSetLayoutDescription description;
  description.bindings = {{glyph_atlas_descriptor_binding,
                           vk::DescriptorType::eCombinedImageSampler, 1,
                           vk::ShaderStageFlagBits::eFragment}};
  return description;
}

auto glyphPushConstantRanges() -> std::vector<vk::PushConstantRange> {
  return {
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                            0, glyph_push_constant_bytes}};
}

auto glyphPipelineLayoutDescription() -> graphics::PipelineLayoutDescription {
  graphics::PipelineLayoutDescription description;
  description.push_constant_ranges = glyphPushConstantRanges();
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
  if (!positiveFinite(params.viewport_px[0]) || !positiveFinite(params.viewport_px[1]))
    return std::unexpected(fail(GlyphRenderError::invalid_viewport, operation,
                                "viewport_px must be finite and above 0 in both components"));
  const auto &atlas = params.atlas;
  if (!positiveFinite(atlas.page_w) || !positiveFinite(atlas.page_h) ||
      !std::isfinite(atlas.px_range) || !std::isfinite(atlas.edge_value))
    return std::unexpected(
        fail(GlyphRenderError::invalid_atlas_params, operation,
             "page_w and page_h must be finite and above 0, px_range and edge_value finite"));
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
  if (const auto bound = graphics::recordBindDescriptorSets(
          device, command, vk::PipelineBindPoint::eGraphics, *params.layout, 0, sets, {});
      !bound)
    return bound;

  const GlyphPushConstants constants = glyphPushConstants(params.atlas, params.viewport_px);
  if (const auto pushed = graphics::recordPushConstants(device, command, *params.layout,
                                                        vk::ShaderStageFlagBits::eVertex |
                                                            vk::ShaderStageFlagBits::eFragment,
                                                        0, std::as_bytes(std::span{&constants, 1}));
      !pushed)
    return pushed;

  const std::array<graphics::VertexBufferBinding, 1> vertex_buffers{
      graphics::VertexBufferBinding{params.instance_buffer, params.instance_offset}};
  if (const auto bound =
          graphics::recordBindVertexBuffers(device, command, 0, vertex_buffers, state);
      !bound)
    return bound;

  return graphics::recordDraw(device, command, scope, state, 4, params.instance_count, 0, 0);
}

} // namespace terreate::integration::asset_graphics
