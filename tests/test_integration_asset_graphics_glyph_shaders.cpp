// #344 part 3 (CPU half): the baseline glyph shaders and the description helpers of the
// Asset-Graphics Integration. Nothing here creates a Vulkan instance or a device.
//   1. Every SPIR-V blob is a well-formed module: the magic number, a size that is a whole number
//      of words, an instruction stream that ends exactly at the end, only the Shader capability,
//      exactly one entry point named `main` of the right stage, and a push-constant block whose
//      member offsets are those of GlyphPushConstants. Their words are pinned with golden hashes
//      (they change with the GLSL AND with the glslang version; regenerate with
//      integrations/asset-graphics/shaders/make_glyph_spirv.sh and read the new values here).
//   2. The description helpers give exactly the documented bindings, ranges, attributes and
//   offsets.
//   3. The formulas of the fragment shader, evaluated on the CPU, agree with the CPU function
//      screenPxRange (the factor 2 of px_range = 2 * range_px).
//   4. The argument checks of the draw helper that need no device.
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/integration/asset_graphics/glyph_render.hpp>
#include <terreate/integration/asset_graphics/glyph_shaders.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

const char *test_name = "integration.asset_graphics.glyph_shaders";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

static_assert(std::is_error_code_enum_v<ag::GlyphRenderError>);
static_assert(sizeof(ag::GlyphPushConstants) == 28);
static_assert(ag::glyph_push_constant_bytes == 28);

// ---- SPIR-V
// ----------------------------------------------------------------------------------------

constexpr std::uint32_t spirv_magic = 0x07230203U;
constexpr std::uint32_t op_entry_point = 15;
constexpr std::uint32_t op_capability = 17;
constexpr std::uint32_t op_member_decorate = 72;
constexpr std::uint32_t decoration_offset = 35;
constexpr std::uint32_t capability_shader = 1;
constexpr std::uint32_t model_vertex = 0;
constexpr std::uint32_t model_fragment = 4;

struct Module {
  bool well_formed = false;
  std::set<std::uint32_t> capabilities;
  std::vector<std::pair<std::uint32_t, std::string>> entry_points; // execution model, name
  std::map<std::uint32_t, std::uint32_t> member_offsets;           // member index -> Offset
};

std::string literalString(std::span<const std::uint32_t> words) {
  std::string text;
  for (const std::uint32_t word : words) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      const auto byte = static_cast<char>((word >> shift) & 0xFFU);
      if (byte == '\0')
        return text;
      text.push_back(byte);
    }
  }
  return text;
}

Module parse(std::span<const std::uint32_t> words) {
  Module module;
  if (words.size() < 5 || words[0] != spirv_magic)
    return module;
  std::size_t at = 5;
  while (at < words.size()) {
    const std::uint32_t head = words[at];
    const std::size_t count = head >> 16;
    const std::uint32_t opcode = head & 0xFFFFU;
    if (count == 0 || count > words.size() - at)
      return module;
    const auto operands = words.subspan(at + 1, count - 1);
    if (opcode == op_capability && !operands.empty())
      module.capabilities.insert(operands[0]);
    if (opcode == op_entry_point && operands.size() >= 3)
      module.entry_points.emplace_back(operands[0], literalString(operands.subspan(2)));
    if (opcode == op_member_decorate && operands.size() >= 4 && operands[2] == decoration_offset)
      module.member_offsets[operands[1]] = operands[3];
    at += count;
  }
  module.well_formed = at == words.size();
  return module;
}

std::uint64_t fnv1a(std::span<const std::uint32_t> words) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const std::uint32_t word : words) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      hash ^= (word >> shift) & 0xFFU;
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

struct Blob {
  ag::GlyphShader shader;
  const char *name;
  std::uint32_t model;
  std::size_t words;
  std::uint64_t golden;
};

// The golden word counts and FNV-1a hashes of the blobs made by glslang 16.3.0 (see the header of
// src/glyph_spirv.cpp). mtsdf is the same module as msdf (the baseline reads median(r, g, b)
// only), which is why the two hashes agree.
const std::array<Blob, 6> blobs{{
    {ag::GlyphShader::vertex, "vertex", model_vertex, 474, 0x2567cdb5f8e956faULL},
    {ag::GlyphShader::fragment_coverage, "fragment_coverage", model_fragment, 338,
     0xbb29f91fb2ca7380ULL},
    {ag::GlyphShader::fragment_sdf, "fragment_sdf", model_fragment, 559, 0x05ee053bc111b575ULL},
    {ag::GlyphShader::fragment_msdf, "fragment_msdf", model_fragment, 686, 0xeb3ab6b50b843f97ULL},
    {ag::GlyphShader::fragment_mtsdf, "fragment_mtsdf", model_fragment, 686, 0xeb3ab6b50b843f97ULL},
    {ag::GlyphShader::fragment_color_bgra, "fragment_color_bgra", model_fragment, 449,
     0x2938033b87c260a3ULL},
}};

void checkBlobs() {
  for (const Blob &blob : blobs) {
    const std::string name = blob.name;
    const auto words = ag::glyphShaderSpirv(blob.shader);
    if (!check(!words.empty(), name + ": has words"))
      continue;
    check(words.size() == blob.words, name + ": word count " + std::to_string(words.size()));
    check(words[0] == spirv_magic, name + ": magic number");
    check((words.size() * sizeof(std::uint32_t)) % 4 == 0, name + ": size is a multiple of 4");
    const auto binary = graphics::SpirvBinary::fromWords(words);
    check(bool(binary), name + ": accepted by SpirvBinary::fromWords");
    const Module module = parse(words);
    check(module.well_formed, name + ": the instruction stream ends exactly at the end");
    check(module.capabilities == std::set<std::uint32_t>{capability_shader},
          name + ": the only capability is Shader");
    check(module.entry_points.size() == 1 && module.entry_points[0].first == blob.model &&
              module.entry_points[0].second == ag::glyph_shader_entry_point,
          name + ": one entry point `main` of the right stage");
    const std::map<std::uint32_t, std::uint32_t> expected{
        {0, offsetof(ag::GlyphPushConstants, viewport_px)},
        {1, offsetof(ag::GlyphPushConstants, px_range)},
        {2, offsetof(ag::GlyphPushConstants, edge_value)},
        {3, offsetof(ag::GlyphPushConstants, page_w)},
        {4, offsetof(ag::GlyphPushConstants, page_h)},
        {5, offsetof(ag::GlyphPushConstants, premultiplied)}};
    check(module.member_offsets == expected,
          name + ": the push-constant block has the member offsets of GlyphPushConstants");
    const std::uint64_t hash = fnv1a(words);
    if (!check(hash == blob.golden, name + ": golden hash")) {
      std::fprintf(stderr, "%s: %s hash is 0x%016llxULL\n", test_name, blob.name,
                   static_cast<unsigned long long>(hash));
    }
  }
  check(ag::glyphShaderSpirv(static_cast<ag::GlyphShader>(200)).empty(),
        "an undefined GlyphShader value gives no words");
  check(ag::glyphShaderSpirv(ag::GlyphShader::fragment_msdf).data() !=
            ag::glyphShaderSpirv(ag::GlyphShader::fragment_sdf).data(),
        "each blob has its own storage");
}

void checkShaderSelection() {
  using asset::GlyphRasterKind;
  check(ag::glyphFragmentShaderFor(GlyphRasterKind::coverage) == ag::GlyphShader::fragment_coverage,
        "coverage selects the coverage shader");
  check(ag::glyphFragmentShaderFor(GlyphRasterKind::sdf) == ag::GlyphShader::fragment_sdf,
        "sdf selects the sdf shader");
  check(ag::glyphFragmentShaderFor(GlyphRasterKind::psdf) == ag::GlyphShader::fragment_sdf,
        "psdf shares the sdf shader");
  check(ag::glyphFragmentShaderFor(GlyphRasterKind::msdf) == ag::GlyphShader::fragment_msdf,
        "msdf selects the msdf shader");
  check(ag::glyphFragmentShaderFor(GlyphRasterKind::mtsdf) == ag::GlyphShader::fragment_mtsdf,
        "mtsdf selects the mtsdf shader");
  check(ag::glyphFragmentShaderFor(GlyphRasterKind::color_bgra) ==
            ag::GlyphShader::fragment_color_bgra,
        "color_bgra selects the colour shader");
}

// ---- Push constants
// -------------------------------------------------------------------------------

void checkPushConstants() {
  ag::GlyphAtlasParams params;
  params.px_range = 8.0F;
  params.edge_value = 0.5F;
  params.page_w = 128.0F;
  params.page_h = 64.0F;
  params.premultiplied = true;
  const auto constants = ag::glyphPushConstants(params, {640.0F, 480.0F});
  check(constants.viewport_px[0] == 640.0F && constants.viewport_px[1] == 480.0F &&
            constants.px_range == 8.0F && constants.edge_value == 0.5F &&
            constants.page_w == 128.0F && constants.page_h == 64.0F &&
            constants.premultiplied == 1U,
        "glyphPushConstants copies the numbers");
  check(ag::glyphPushConstants(ag::GlyphAtlasParams{}, {1.0F, 1.0F}).premultiplied == 0U,
        "premultiplied false is 0");
  std::array<float, 6> floats{};
  std::memcpy(floats.data(), &constants, sizeof(floats));
  check(floats[0] == 640.0F && floats[1] == 480.0F && floats[2] == 8.0F && floats[3] == 0.5F &&
            floats[4] == 128.0F && floats[5] == 64.0F,
        "the bytes of the block are the six floats in the documented order");
}

// ---- Description helpers ------------------------------------------------------------------------

void checkDescriptions() {
  const auto layout = ag::glyphDescriptorSetLayoutDescription();
  check(layout.bindings.size() == 1 && layout.bindings[0].binding == 0 &&
            layout.bindings[0].descriptor_type == vk::DescriptorType::eCombinedImageSampler &&
            layout.bindings[0].descriptor_count == 1 &&
            layout.bindings[0].stage_flags == vk::ShaderStageFlagBits::eFragment,
        "the descriptor set layout is one combined image sampler in the fragment stage");
  vk::PhysicalDeviceLimits limits{};
  limits.maxPerStageDescriptorSamplers = 16;
  limits.maxDescriptorSetSamplers = 16;
  limits.maxPerStageDescriptorSampledImages = 16;
  limits.maxDescriptorSetSampledImages = 16;
  limits.maxPerStageResources = 128;
  check(bool(graphics::validateDescriptorSetLayoutDescription(layout, limits)),
        "the descriptor set layout description is valid");

  const auto ranges = ag::glyphPushConstantRanges();
  check(ranges.size() == 1 && ranges[0].offset == 0 && ranges[0].size == 28 &&
            ranges[0].stageFlags ==
                (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment),
        "one push-constant range, vertex and fragment, offset 0, 28 bytes");
  const auto pipeline_layout = ag::glyphPipelineLayoutDescription();
  check(pipeline_layout.push_constant_ranges.size() == 1 &&
            bool(graphics::validatePipelineLayoutDescription(pipeline_layout, 128)),
        "the pipeline layout description holds the range and is valid for 128 bytes");

  const auto vertex = ag::glyphVertexLayout();
  if (!check(bool(vertex), "glyphVertexLayout"))
    return;
  const auto bindings = vertex->bindings();
  check(bindings.size() == 1 && bindings[0].binding == 0 && bindings[0].stride == 40 &&
            bindings[0].inputRate == vk::VertexInputRate::eInstance,
        "one binding: 0, stride 40, per instance");
  struct Expected {
    std::uint32_t location;
    vk::Format format;
    std::uint32_t offset;
  };
  const std::array<Expected, 5> expected{{
      {0, vk::Format::eR32G32Sfloat, offsetof(ag::GlyphInstance, position)},
      {1, vk::Format::eR32G32Sfloat, offsetof(ag::GlyphInstance, size)},
      {2, vk::Format::eR32G32B32A32Sfloat, offsetof(ag::GlyphInstance, uv)},
      {3, vk::Format::eR8G8B8A8Unorm, offsetof(ag::GlyphInstance, color)},
      {4, vk::Format::eR32Uint, offsetof(ag::GlyphInstance, page)},
  }};
  const auto attributes = vertex->attributes();
  if (check(attributes.size() == expected.size(), "five attributes")) {
    for (std::size_t i = 0; i < expected.size(); ++i) {
      check(attributes[i].location == expected[i].location && attributes[i].binding == 0 &&
                attributes[i].format == expected[i].format &&
                attributes[i].offset == expected[i].offset,
            "attribute " + std::to_string(i) +
                " has the location, format and offset of "
                "GlyphInstance");
    }
  }

  // The pipeline description.
  check(hasError(ag::glyphPipelineDescription({}), ag::GlyphRenderError::invalid_request),
        "an undefined colour format is refused");
  ag::GlyphPipelineRequest request;
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  request.depth_format = vk::Format::eD32Sfloat;
  const auto description = ag::glyphPipelineDescription(request);
  if (!check(bool(description), "glyphPipelineDescription"))
    return;
  check(description->vertex_entry_point == "main" && description->fragment_entry_point == "main",
        "entry points");
  check(description->topology == vk::PrimitiveTopology::eTriangleStrip &&
            !description->primitive_restart && description->cull_mode == vk::CullModeFlags{},
        "triangle strip, no restart, no culling");
  check(!description->depth_test_enable && !description->depth_write_enable &&
            description->depth_attachment_format == vk::Format::eD32Sfloat &&
            description->stencil_attachment_format == vk::Format::eUndefined,
        "no depth test or write, the depth format of the request");
  check(description->color_attachment_formats ==
            std::vector<vk::Format>{vk::Format::eR8G8B8A8Unorm},
        "one colour attachment of the requested format");
  check(description->vertex_bindings.size() == 1 && description->vertex_attributes.size() == 5 &&
            std::ranges::equal(description->vertex_bindings, vertex->bindings()) &&
            std::ranges::equal(description->vertex_attributes, vertex->attributes()),
        "the vertex input is glyphVertexLayout");
  if (check(description->color_blend_attachments.size() == 1, "one blend attachment")) {
    const auto &blend = description->color_blend_attachments[0];
    check(blend.blendEnable == VK_TRUE && blend.srcColorBlendFactor == vk::BlendFactor::eOne &&
              blend.dstColorBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha &&
              blend.colorBlendOp == vk::BlendOp::eAdd &&
              blend.srcAlphaBlendFactor == vk::BlendFactor::eOne &&
              blend.dstAlphaBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha &&
              blend.alphaBlendOp == vk::BlendOp::eAdd &&
              blend.colorWriteMask ==
                  (vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                   vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA),
          "premultiplied blending: ONE, ONE_MINUS_SRC_ALPHA for colour and alpha");
  }
  vk::PhysicalDeviceLimits pipeline_limits{};
  pipeline_limits.maxVertexInputBindings = 16;
  pipeline_limits.maxVertexInputAttributes = 16;
  pipeline_limits.maxVertexInputBindingStride = 2048;
  pipeline_limits.maxVertexInputAttributeOffset = 2047;
  pipeline_limits.maxColorAttachments = 8;
  const auto valid = graphics::validateGraphicsPipelineDescription(*description, pipeline_limits);
  check(bool(valid), "the pipeline description passes the Graphics validation: " +
                         (valid ? std::string{}
                                : valid.error().code().message() + ": " + valid.error().detail()));
  request.depth_format = vk::Format::eUndefined;
  const auto without_depth = ag::glyphPipelineDescription(request);
  check(without_depth && without_depth->depth_attachment_format == vk::Format::eUndefined,
        "no depth format when none is requested");

  // The instance buffer description.
  const auto device_local =
      ag::glyphInstanceBufferDescription(100, graphics::BufferMemoryIntent::device_local);
  check(device_local && device_local->size == 4000 &&
            device_local->usage ==
                (vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst),
        "100 instances are 4000 bytes with vertex buffer and transfer destination usage");
  const auto host =
      ag::glyphInstanceBufferDescription(3, graphics::BufferMemoryIntent::host_sequential_write);
  check(host && host->size == 120 &&
            host->allocation.required_flags == vk::MemoryPropertyFlagBits::eHostVisible,
        "the memory intent is applied");
  check(hasError(ag::glyphInstanceBufferDescription(0, graphics::BufferMemoryIntent::device_local),
                 ag::GlyphRenderError::invalid_request),
        "a buffer of 0 instances is refused");
  check(hasError(ag::glyphInstanceBufferDescription(std::numeric_limits<std::size_t>::max(),
                                                    graphics::BufferMemoryIntent::device_local),
                 ag::GlyphRenderError::size_overflow),
        "a count whose byte size overflows is refused");
}

// ---- The shader maths on the CPU
// ----------------------------------------------------------------------

void checkFormulas() {
  // The distance field of the test atlases: range 4 bake pixels each side, baked at 32 px per em,
  // so the ramp is px_range = 2 * 4 = 8 bake pixels wide.
  const asset::DistanceFieldInfo df{
      .range_px = 4.0F, .em_pixels = 32.0F, .is_signed = true, .edge_value = 0.5F, .pad_px = 1};
  ag::GlyphAtlasParams params;
  params.px_range = 2.0F * df.range_px;
  params.edge_value = df.edge_value;
  params.page_w = 128.0F;
  params.page_h = 64.0F; // a non-square page: the two components of the dot product differ
  for (const float k : {0.25F, 0.5F, 1.0F, 1.5F, 2.0F, 4.5F}) {
    // An axis aligned quad drawn at k times the bake size: one uv unit spans page * k pixels.
    const std::array<float, 2> fwidth{1.0F / (params.page_w * k), 1.0F / (params.page_h * k)};
    const float shader = ag::glyphScreenPxRange(params, fwidth);
    const auto cpu = ag::screenPxRange(df, k * df.em_pixels);
    if (!check(bool(cpu), "screenPxRange of the CPU function"))
      continue;
    const float expected = std::max(*cpu, 1.0F);
    check(std::fabs(shader - expected) <= 1e-4F * expected,
          "the shader's screenPxRange agrees with the CPU function at k = " + std::to_string(k) +
              ": " + std::to_string(shader) + " vs " + std::to_string(expected));
    check(std::fabs(*cpu - (2.0F * df.range_px * k)) <= 1e-4F * *cpu,
          "the CPU function is 2 * range_px * k at k = " + std::to_string(k));
  }
  // Very small: the clamp to one pixel.
  check(ag::glyphScreenPxRange(
            params, {1.0F / (params.page_w * 0.01F), 1.0F / (params.page_h * 0.01F)}) == 1.0F,
        "screenPxRange never goes below 1");

  // The opacity ramp: 0.5 at the edge, one screen pixel of distance moves it by 1 / screenPxRange
  // of the stored value, and it saturates.
  const float range = 8.0F;
  check(ag::glyphFieldOpacity(0.5F, params, range) == 0.5F, "opacity is 0.5 at the edge");
  check(ag::glyphFieldOpacity(0.5F + (0.5F / range), params, range) == 1.0F,
        "half a pixel inside is fully opaque");
  check(ag::glyphFieldOpacity(0.5F - (0.5F / range), params, range) == 0.0F,
        "half a pixel outside is clear");
  check(std::fabs(ag::glyphFieldOpacity(0.5F + (0.25F / range), params, range) - 0.75F) < 1e-6F,
        "a quarter pixel inside is 0.75");
  check(ag::glyphFieldOpacity(5.0F, params, range) == 1.0F &&
            ag::glyphFieldOpacity(-5.0F, params, range) == 0.0F,
        "opacity saturates");
  check(ag::glyphMedian({0.1F, 0.9F, 0.5F}) == 0.5F &&
            ag::glyphMedian({0.9F, 0.1F, 0.5F}) == 0.5F &&
            ag::glyphMedian({0.5F, 0.1F, 0.9F}) == 0.5F &&
            ag::glyphMedian({0.2F, 0.2F, 0.9F}) == 0.2F,
        "the median of three");
}

// ---- Draw arguments that need no device
// ------------------------------------------------------------

void checkDrawArguments() {
  constexpr auto vertex_usage = vk::BufferUsageFlagBits::eVertexBuffer;
  const auto range = [](vk::DeviceSize size, vk::BufferUsageFlags usage, vk::DeviceSize offset,
                        std::uint32_t count) {
    return ag::validateGlyphInstanceRange(
        {.buffer_size = size, .buffer_usage = usage, .offset = offset, .count = count});
  };
  check(bool(range(400, vertex_usage, 0, 10)), "ten instances exactly fill 400 bytes");
  check(bool(range(440, vertex_usage, 40, 10)), "an offset of one instance fits the rest");
  check(bool(range(400, vertex_usage, 0, 0)), "zero instances are valid");
  check(bool(range(400, vertex_usage, 400, 0)), "zero instances at the end are valid");
  check(
      hasError(range(400, vertex_usage, 0, 11), ag::GlyphRenderError::instance_range_out_of_bounds),
      "one instance too many");
  check(
      hasError(range(400, vertex_usage, 4, 10), ag::GlyphRenderError::instance_range_out_of_bounds),
      "an offset that pushes the last instance out");
  check(hasError(range(400, vertex_usage, 404, 0),
                 ag::GlyphRenderError::instance_range_out_of_bounds),
        "an offset beyond the buffer");
  check(hasError(range(std::numeric_limits<vk::DeviceSize>::max(), vertex_usage,
                       std::numeric_limits<vk::DeviceSize>::max() - 3, 1U),
                 ag::GlyphRenderError::instance_range_out_of_bounds),
        "a range near 2^64 is refused without wrapping");
  check(hasError(range(std::numeric_limits<vk::DeviceSize>::max() - 3, vertex_usage,
                       std::numeric_limits<vk::DeviceSize>::max() - 7,
                       std::numeric_limits<std::uint32_t>::max()),
                 ag::GlyphRenderError::instance_range_out_of_bounds),
        "count * 40 near 2^64 does not wrap");
  check(hasError(range(400, vertex_usage, 2, 1), ag::GlyphRenderError::misaligned_instance_offset),
        "an offset that is not a multiple of 4");
  check(hasError(range(400, vk::BufferUsageFlagBits::eTransferDst, 0, 1),
                 ag::GlyphRenderError::instance_buffer_usage),
        "a buffer without vertex buffer usage");
  check(hasError(
            range(400,
                  vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eIndexBuffer,
                  0, 1),
            ag::GlyphRenderError::instance_buffer_usage),
        "uniform and index usage are not vertex usage");

  check(hasError(ag::validateGlyphDraw({}), ag::GlyphRenderError::null_resource),
        "a default GlyphDrawParams has a null pipeline");
}

} // namespace

int main() {
  checkBlobs();
  checkShaderSelection();
  checkPushConstants();
  checkDescriptions();
  checkFormulas();
  checkDrawArguments();
  if (failures != 0)
    return EXIT_FAILURE;
  std::printf("%s: glyph_shaders=PASS\n", test_name);
  return EXIT_SUCCESS;
}
