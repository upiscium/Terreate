// #344 part 3 (CPU half): the baseline glyph shaders and the description helpers of the
// Asset-Graphics Integration. Nothing here creates a Vulkan instance or a device.
//   1. Every SPIR-V blob is a well-formed module: the magic number, a size that is a whole number
//      of words, an instruction stream that ends exactly at the end, only the Shader capability,
//      exactly one entry point named `main` of the right stage, and a push-constant block whose
//      member offsets are those of GlyphPushConstants (the `push` placement) or GlyphDrawUniforms
//      (the `uniform` placement: no push-constant variable, a uniform block at set 0, binding 1,
//      and the atlas at binding 0 of the fragment shaders). Their words are pinned with golden
//      hashes (they change with the GLSL AND with the glslang version; regenerate with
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
static_assert(sizeof(ag::GlyphDrawUniforms) == 32);
static_assert(ag::glyph_draw_uniform_bytes == 32);

// ---- SPIR-V
// ----------------------------------------------------------------------------------------

constexpr std::uint32_t spirv_magic = 0x07230203U;
constexpr std::uint32_t op_entry_point = 15;
constexpr std::uint32_t op_capability = 17;
constexpr std::uint32_t op_member_decorate = 72;
constexpr std::uint32_t op_decorate = 71;
constexpr std::uint32_t op_variable = 59;
constexpr std::uint32_t decoration_binding = 33;
constexpr std::uint32_t decoration_descriptor_set = 34;
constexpr std::uint32_t storage_class_push_constant = 9;
constexpr std::uint32_t decoration_offset = 35;
constexpr std::uint32_t capability_shader = 1;
constexpr std::uint32_t model_vertex = 0;
constexpr std::uint32_t model_fragment = 4;

struct Module {
  bool well_formed = false;
  std::set<std::uint32_t> capabilities;
  std::vector<std::pair<std::uint32_t, std::string>> entry_points; // execution model, name
  std::map<std::uint32_t, std::uint32_t> member_offsets;           // member index -> Offset
  std::set<std::pair<std::uint32_t, std::uint32_t>> bindings;      // (DescriptorSet, Binding)
  std::size_t push_constant_variables = 0;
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
  std::map<std::uint32_t, std::uint32_t> sets;  // target id -> DescriptorSet
  std::map<std::uint32_t, std::uint32_t> binds; // target id -> Binding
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
    if (opcode == op_decorate && operands.size() >= 3 && operands[1] == decoration_descriptor_set)
      sets[operands[0]] = operands[2];
    if (opcode == op_decorate && operands.size() >= 3 && operands[1] == decoration_binding)
      binds[operands[0]] = operands[2];
    if (opcode == op_variable && operands.size() >= 3 && operands[2] == storage_class_push_constant)
      ++module.push_constant_variables;
    at += count;
  }
  for (const auto &[id, binding] : binds) {
    if (const auto set = sets.find(id); set != sets.end())
      module.bindings.emplace(set->second, binding);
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
  ag::GlyphDataPlacement placement;
  std::size_t words;
  std::uint64_t golden;
};

// The golden word counts and FNV-1a hashes of the blobs made by glslang 16.3.0 (see the header of
// src/glyph_spirv.cpp). mtsdf is the same module as msdf (the baseline reads median(r, g, b)
// only), which is why the two hashes agree; the same holds for the `uniform` pair.
constexpr auto push = ag::GlyphDataPlacement::push;
constexpr auto uniform = ag::GlyphDataPlacement::uniform;
const std::array<Blob, 12> blobs{{
    {ag::GlyphShader::vertex, "vertex", model_vertex, push, 474, 0x2567cdb5f8e956faULL},
    {ag::GlyphShader::fragment_coverage, "fragment_coverage", model_fragment, push, 338,
     0xbb29f91fb2ca7380ULL},
    {ag::GlyphShader::fragment_sdf, "fragment_sdf", model_fragment, push, 559,
     0x05ee053bc111b575ULL},
    {ag::GlyphShader::fragment_msdf, "fragment_msdf", model_fragment, push, 686,
     0xeb3ab6b50b843f97ULL},
    {ag::GlyphShader::fragment_mtsdf, "fragment_mtsdf", model_fragment, push, 686,
     0xeb3ab6b50b843f97ULL},
    {ag::GlyphShader::fragment_color_bgra, "fragment_color_bgra", model_fragment, push, 449,
     0x2938033b87c260a3ULL},
    {ag::GlyphShader::vertex_uniform, "vertex_uniform", model_vertex, uniform, 488,
     0xcd3b58322f86ec6dULL},
    {ag::GlyphShader::fragment_coverage_uniform, "fragment_coverage_uniform", model_fragment,
     uniform, 352, 0x21dcbd44bc44e340ULL},
    {ag::GlyphShader::fragment_sdf_uniform, "fragment_sdf_uniform", model_fragment, uniform, 573,
     0x1a2757d5d78d3a68ULL},
    {ag::GlyphShader::fragment_msdf_uniform, "fragment_msdf_uniform", model_fragment, uniform, 700,
     0xc052fb600e86be0cULL},
    {ag::GlyphShader::fragment_mtsdf_uniform, "fragment_mtsdf_uniform", model_fragment, uniform,
     700, 0xc052fb600e86be0cULL},
    {ag::GlyphShader::fragment_color_bgra_uniform, "fragment_color_bgra_uniform", model_fragment,
     uniform, 463, 0x53951d90b6a2b0a3ULL},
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
    const bool is_vertex = blob.model == model_vertex;
    if (blob.placement == push) {
      const std::map<std::uint32_t, std::uint32_t> expected{
          {0, offsetof(ag::GlyphPushConstants, viewport_px)},
          {1, offsetof(ag::GlyphPushConstants, px_range)},
          {2, offsetof(ag::GlyphPushConstants, edge_value)},
          {3, offsetof(ag::GlyphPushConstants, page_w)},
          {4, offsetof(ag::GlyphPushConstants, page_h)},
          {5, offsetof(ag::GlyphPushConstants, premultiplied)}};
      check(module.member_offsets == expected,
            name + ": the push-constant block has the member offsets of GlyphPushConstants");
      check(module.push_constant_variables == 1, name + ": one push-constant variable");
      check(module.bindings == (is_vertex
                                    ? std::set<std::pair<std::uint32_t, std::uint32_t>>{}
                                    : std::set<std::pair<std::uint32_t, std::uint32_t>>{{0, 0}}),
            name + ": only the fragment shader binds the atlas (set 0, binding 0)");
    } else {
      const std::map<std::uint32_t, std::uint32_t> expected{
          {0, offsetof(ag::GlyphDrawUniforms, viewport_px)},
          {1, offsetof(ag::GlyphDrawUniforms, px_range)},
          {2, offsetof(ag::GlyphDrawUniforms, edge_value)},
          {3, offsetof(ag::GlyphDrawUniforms, page_w)},
          {4, offsetof(ag::GlyphDrawUniforms, page_h)},
          {5, offsetof(ag::GlyphDrawUniforms, premultiplied)},
          {6, offsetof(ag::GlyphDrawUniforms, reserved)}};
      check(module.member_offsets == expected,
            name + ": the uniform block has the member offsets of GlyphDrawUniforms");
      check(module.push_constant_variables == 0, name + ": no push-constant variable");
      check(module.bindings ==
                (is_vertex ? std::set<std::pair<std::uint32_t, std::uint32_t>>{{0, 1}}
                           : std::set<std::pair<std::uint32_t, std::uint32_t>>{{0, 0}, {0, 1}}),
            name + ": the uniform block is set 0, binding 1 (and the atlas set 0, binding 0)");
    }
    const std::uint64_t hash = fnv1a(words);
    if (!check(hash == blob.golden, name + ": golden hash")) {
      std::fprintf(stderr, "%s: %s words=%zu hash is 0x%016llxULL\n", test_name, blob.name,
                   words.size(), static_cast<unsigned long long>(hash));
    }
  }
  check(ag::glyphShaderSpirv(ag::GlyphShader::fragment_msdf).data() !=
            ag::glyphShaderSpirv(ag::GlyphShader::fragment_sdf).data(),
        "each blob has its own storage");
  check(ag::glyphShaderSpirv(ag::GlyphShader::none).empty(),
        "a value that is not a GlyphShader enumerator has no words");
}

void checkShaderSelection() {
  using asset::GlyphRasterKind;
  const auto fragment = [](GlyphRasterKind kind, ag::GlyphDataPlacement placement) {
    return ag::glyphFragmentShaderFor(kind, placement);
  };
  check(fragment(GlyphRasterKind::coverage, push) == ag::GlyphShader::fragment_coverage,
        "coverage selects the coverage shader");
  check(fragment(GlyphRasterKind::sdf, push) == ag::GlyphShader::fragment_sdf,
        "sdf selects the sdf shader");
  check(fragment(GlyphRasterKind::psdf, push) == ag::GlyphShader::fragment_sdf,
        "psdf shares the sdf shader");
  check(fragment(GlyphRasterKind::msdf, push) == ag::GlyphShader::fragment_msdf,
        "msdf selects the msdf shader");
  check(fragment(GlyphRasterKind::mtsdf, push) == ag::GlyphShader::fragment_mtsdf,
        "mtsdf selects the mtsdf shader");
  check(fragment(GlyphRasterKind::color_bgra, push) == ag::GlyphShader::fragment_color_bgra,
        "color_bgra selects the colour shader");
  check(fragment(GlyphRasterKind::coverage, uniform) == ag::GlyphShader::fragment_coverage_uniform,
        "uniform: coverage");
  check(fragment(GlyphRasterKind::sdf, uniform) == ag::GlyphShader::fragment_sdf_uniform &&
            fragment(GlyphRasterKind::psdf, uniform) == ag::GlyphShader::fragment_sdf_uniform,
        "uniform: sdf and psdf share a shader");
  check(fragment(GlyphRasterKind::msdf, uniform) == ag::GlyphShader::fragment_msdf_uniform,
        "uniform: msdf");
  check(fragment(GlyphRasterKind::mtsdf, uniform) == ag::GlyphShader::fragment_mtsdf_uniform,
        "uniform: mtsdf");
  check(fragment(GlyphRasterKind::color_bgra, uniform) ==
            ag::GlyphShader::fragment_color_bgra_uniform,
        "uniform: colour");
  check(ag::glyphVertexShaderFor(push) == ag::GlyphShader::vertex &&
            ag::glyphVertexShaderFor(uniform) == ag::GlyphShader::vertex_uniform,
        "the vertex shader of each placement");
  // A placement that is not an enumerator selects no shader at all (not a default one).
  const ag::GlyphDataPlacement none{};
  check(ag::glyphShaderSpirv(ag::glyphVertexShaderFor(none)).empty() &&
            ag::glyphShaderSpirv(fragment(GlyphRasterKind::sdf, none)).empty(),
        "placement 0 selects no shader");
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

// ---- The per-draw uniform block and its buffer
// ------------------------------------------------------------

void checkDrawUniforms() {
  ag::GlyphAtlasParams params;
  params.px_range = 8.0F;
  params.edge_value = 0.5F;
  params.page_w = 128.0F;
  params.page_h = 64.0F;
  params.premultiplied = true;
  const auto uniforms = ag::glyphDrawUniforms(params, {640.0F, 480.0F});
  const auto push_constants = ag::glyphPushConstants(params, {640.0F, 480.0F});
  check(uniforms.viewport_px == push_constants.viewport_px &&
            uniforms.px_range == push_constants.px_range &&
            uniforms.edge_value == push_constants.edge_value &&
            uniforms.page_w == push_constants.page_w && uniforms.page_h == push_constants.page_h &&
            uniforms.premultiplied == push_constants.premultiplied && uniforms.reserved == 0,
        "the uniform block holds the same 28 bytes as the push constants, then a zero");
  check(ag::glyph_draw_uniform_bytes == 32, "the block is 32 bytes");

  // The slot size: the block rounded up to minUniformBufferOffsetAlignment.
  check(ag::glyphDrawUniformSlotBytes(16) == std::uint32_t{32} &&
            ag::glyphDrawUniformSlotBytes(32) == std::uint32_t{32} &&
            ag::glyphDrawUniformSlotBytes(64) == std::uint32_t{64} &&
            ag::glyphDrawUniformSlotBytes(256) == std::uint32_t{256} &&
            ag::glyphDrawUniformSlotBytes(1) == std::uint32_t{32},
        "the slot is the block rounded up to the alignment");
  check(hasError(ag::glyphDrawUniformSlotBytes(0), ag::GlyphRenderError::invalid_request) &&
            hasError(ag::glyphDrawUniformSlotBytes(48), ag::GlyphRenderError::invalid_request),
        "an alignment of 0 or not a power of two is refused");

  const auto buffer = ag::glyphDrawUniformBufferDescription(3, 64);
  check(buffer && buffer->size == 192 && buffer->usage == vk::BufferUsageFlagBits::eUniformBuffer &&
            buffer->allocation.required_flags == vk::MemoryPropertyFlagBits::eHostVisible,
        "three slots of 64 bytes: 192 bytes, uniform usage, host-visible memory");
  check(
      hasError(ag::glyphDrawUniformBufferDescription(0, 64), ag::GlyphRenderError::invalid_request),
      "no slots are refused");
  check(
      hasError(ag::glyphDrawUniformBufferDescription(2, 16), ag::GlyphRenderError::invalid_request),
      "a slot smaller than the block is refused");

  // Packing: the block goes to slot * slot_bytes, the padding is not written.
  std::array<std::byte, 192> storage{};
  storage.fill(std::byte{0xAB});
  const auto packed = ag::packGlyphDrawUniformSlot(storage, 1, 64, uniforms);
  ag::GlyphDrawUniforms back;
  std::memcpy(&back, storage.data() + 64, sizeof(back));
  check(bool(packed) && back.viewport_px == uniforms.viewport_px &&
            back.px_range == uniforms.px_range && back.page_w == uniforms.page_w &&
            back.page_h == uniforms.page_h && back.premultiplied == uniforms.premultiplied &&
            storage[63] == std::byte{0xAB} && storage[96] == std::byte{0xAB},
        "the block lands at slot 1 and nothing else is written");
  check(hasError(ag::packGlyphDrawUniformSlot(storage, 3, 64, uniforms),
                 ag::GlyphRenderError::draw_uniform_out_of_bounds),
        "a slot beyond the storage is refused");
  check(hasError(ag::packGlyphDrawUniformSlot(storage, 0, 16, uniforms),
                 ag::GlyphRenderError::draw_uniform_out_of_bounds),
        "a slot size smaller than the block is refused");

  // The numbers.
  ag::GlyphAtlasParams ok;
  ok.page_w = 64.0F;
  ok.page_h = 64.0F;
  check(bool(ag::validateGlyphDrawNumbers(ok, {64.0F, 64.0F})), "usable numbers are accepted");
  check(hasError(ag::validateGlyphDrawNumbers(ok, {0.0F, 64.0F}),
                 ag::GlyphRenderError::invalid_viewport) &&
            hasError(ag::validateGlyphDrawNumbers(ok, {64.0F, std::nanf("")}),
                     ag::GlyphRenderError::invalid_viewport),
        "a viewport of 0 or NaN is refused");
  auto bad = ok;
  bad.page_w = 0.0F;
  check(hasError(ag::validateGlyphDrawNumbers(bad, {64.0F, 64.0F}),
                 ag::GlyphRenderError::invalid_atlas_params),
        "a page width of 0 is refused");
  bad = ok;
  bad.px_range = std::numeric_limits<float>::infinity();
  check(hasError(ag::validateGlyphDrawNumbers(bad, {64.0F, 64.0F}),
                 ag::GlyphRenderError::invalid_atlas_params),
        "an infinite px_range is refused");
}

// ---- Description helpers ------------------------------------------------------------------------

void checkDescriptions() {
  // The placement is required: 0 is refused by every helper that depends on it.
  const ag::GlyphDataPlacement none{};
  check(hasError(ag::glyphDescriptorSetLayoutDescription(none),
                 ag::GlyphRenderError::invalid_request),
        "the set layout of placement 0 is refused");
  check(hasError(ag::glyphPushConstantRanges(none), ag::GlyphRenderError::invalid_request),
        "the push ranges of placement 0 are refused");
  check(hasError(ag::glyphFreePushConstantSpace(none), ag::GlyphRenderError::invalid_request),
        "the free push space of placement 0 is refused");
  check(hasError(ag::glyphPipelineLayoutDescription(none), ag::GlyphRenderError::invalid_request),
        "the pipeline layout of placement 0 is refused");

  const auto layout = ag::glyphDescriptorSetLayoutDescription(push);
  if (!check(bool(layout), "glyphDescriptorSetLayoutDescription(push)"))
    return;
  check(layout->bindings.size() == 1 && layout->bindings[0].binding == 0 &&
            layout->bindings[0].descriptor_type == vk::DescriptorType::eCombinedImageSampler &&
            layout->bindings[0].descriptor_count == 1 &&
            layout->bindings[0].stage_flags == vk::ShaderStageFlagBits::eFragment,
        "push: the descriptor set layout is one combined image sampler in the fragment stage");
  vk::PhysicalDeviceLimits limits{};
  limits.maxPerStageDescriptorSamplers = 16;
  limits.maxDescriptorSetSamplers = 16;
  limits.maxPerStageDescriptorSampledImages = 16;
  limits.maxDescriptorSetSampledImages = 16;
  limits.maxPerStageDescriptorUniformBuffers = 16;
  limits.maxDescriptorSetUniformBuffersDynamic = 8;
  limits.maxDescriptorSetUniformBuffers = 16;
  limits.maxPerStageResources = 128;
  check(bool(graphics::validateDescriptorSetLayoutDescription(*layout, limits)),
        "the push descriptor set layout description is valid");
  const auto uniform_layout = ag::glyphDescriptorSetLayoutDescription(uniform);
  if (check(bool(uniform_layout), "glyphDescriptorSetLayoutDescription(uniform)")) {
    const auto &b = uniform_layout->bindings;
    check(b.size() == 2 && b[0] == layout->bindings[0] && b[1].binding == 1 &&
              b[1].descriptor_type == vk::DescriptorType::eUniformBufferDynamic &&
              b[1].descriptor_count == 1 &&
              b[1].stage_flags ==
                  (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment),
          "uniform: the atlas at binding 0 and a dynamic uniform buffer at binding 1 in the "
          "vertex and fragment stages");
    check(bool(graphics::validateDescriptorSetLayoutDescription(*uniform_layout, limits)),
          "the uniform descriptor set layout description is valid");
  }

  const auto ranges = ag::glyphPushConstantRanges(push);
  check(ranges && ranges->size() == 1 && (*ranges)[0].offset == 0 && (*ranges)[0].size == 28 &&
            (*ranges)[0].stageFlags ==
                (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment),
        "push: one push-constant range, vertex and fragment, offset 0, 28 bytes");
  const auto no_ranges = ag::glyphPushConstantRanges(uniform);
  check(no_ranges && no_ranges->empty(), "uniform: no push-constant range");
  const auto pipeline_layout = ag::glyphPipelineLayoutDescription(push);
  check(pipeline_layout && pipeline_layout->push_constant_ranges.size() == 1 &&
            bool(graphics::validatePipelineLayoutDescription(*pipeline_layout, 128)),
        "push: the pipeline layout description holds the range and is valid for 128 bytes");
  const auto uniform_pipeline_layout = ag::glyphPipelineLayoutDescription(uniform);
  check(uniform_pipeline_layout && uniform_pipeline_layout->push_constant_ranges.empty(),
        "uniform: the pipeline layout description has no push-constant range");

  // The application's push-constant space.
  const auto free_push = ag::glyphFreePushConstantSpace(push, 256);
  check(free_push && free_push->offset == 28 && free_push->size == 0,
        "push: no usable space is left (both graphics stages belong to the helper's range)");
  const auto free_uniform = ag::glyphFreePushConstantSpace(uniform, 256);
  check(free_uniform && free_uniform->offset == 0 && free_uniform->size == 256,
        "uniform: the whole push-constant budget is the application's");
  const std::array<vk::PushConstantRange, 2> app_ranges{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 0, 16},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 16, 16}};
  const auto with_app = ag::glyphPipelineLayoutDescription(uniform, app_ranges, 128);
  check(with_app && with_app->push_constant_ranges.size() == 2 &&
            with_app->push_constant_ranges[0] == app_ranges[0] &&
            with_app->push_constant_ranges[1] == app_ranges[1] &&
            bool(graphics::validatePipelineLayoutDescription(*with_app, 128)),
        "uniform: the application's ranges follow (one per stage) and the layout is valid");
  const auto refuse = [&](ag::GlyphDataPlacement placement,
                          std::span<const vk::PushConstantRange> app, std::uint32_t limit,
                          const char *what) {
    check(hasError(ag::glyphPipelineLayoutDescription(placement, app, limit),
                   ag::GlyphRenderError::invalid_push_range),
          what);
  };
  const std::array<vk::PushConstantRange, 1> vertex_range{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 32, 16}};
  const std::array<vk::PushConstantRange, 1> fragment_range{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 32, 16}};
  refuse(push, vertex_range, 128, "push: an application range on the vertex stage is refused");
  refuse(push, fragment_range, 128, "push: an application range on the fragment stage is refused");
  const std::array<vk::PushConstantRange, 2> same_stage{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 0, 16},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 16, 16}};
  refuse(uniform, same_stage, 128, "uniform: two application ranges with one stage are refused");
  const std::array<vk::PushConstantRange, 1> empty_stages{
      vk::PushConstantRange{vk::ShaderStageFlags{}, 0, 16}};
  refuse(uniform, empty_stages, 128, "an application range without stages is refused");
  const std::array<vk::PushConstantRange, 1> zero_size{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 0, 0}};
  refuse(uniform, zero_size, 128, "an application range of size 0 is refused");
  const std::array<vk::PushConstantRange, 1> misaligned{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 2, 4}};
  refuse(uniform, misaligned, 128, "a misaligned application range is refused");
  const std::array<vk::PushConstantRange, 1> beyond{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 120, 16}};
  refuse(uniform, beyond, 128, "an application range beyond the limit is refused");
  check(bool(ag::glyphPipelineLayoutDescription(uniform, beyond, 256)),
        "the same range is valid with a limit of 256");
  refuse(push, {}, 16, "the helper's own range must fit the limit");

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
  {
    ag::GlyphPipelineRequest no_placement;
    no_placement.color_format = vk::Format::eR8G8B8A8Unorm;
    check(
        hasError(ag::glyphPipelineDescription(no_placement), ag::GlyphRenderError::invalid_request),
        "a request without a placement is refused (no default)");
  }
  ag::GlyphPipelineRequest request;
  request.placement = push;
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
  checkDrawUniforms();
  checkDescriptions();
  checkFormulas();
  checkDrawArguments();
  if (failures != 0)
    return EXIT_FAILURE;
  std::printf("%s: glyph_shaders=PASS\n", test_name);
  return EXIT_SUCCESS;
}
