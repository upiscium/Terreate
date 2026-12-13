// #287 (CPU half): the baseline mesh shaders, the two data blocks they read and the description
// helpers of the Rendering-Graphics Integration. Nothing here creates a Vulkan instance or a
// device.
//   1. Every SPIR-V blob is a well-formed module: the magic number, an instruction stream that ends
//      exactly at the end, only the Shader capability, exactly one entry point named `main` of the
//      right stage, the vertex INPUT LOCATIONS the variant is documented to read (position 0,
//      normal 1, colour 3, and nothing else), and uniform and push-constant blocks whose member
//      offsets are those of MeshFrameUniforms and MeshPushConstants. Their words are pinned with
//      golden hashes (they change with the GLSL AND with the glslang version; regenerate with
//      integrations/rendering-graphics/shaders/make_mesh_spirv.sh and read the new values here).
//   2. The packing of the push constants and of the frame uniform block, byte by byte.
//   3. The CPU twin of the lambert shader.
//   4. The description helpers and the argument checks of the draw helper that need no device.
#include <terreate/geometry/matrix.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

#include <algorithm>
#include <array>
#include <bit>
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
namespace graphics = terreate::graphics;
namespace geometry = terreate::geometry;
namespace rendering = terreate::rendering;
namespace rg = terreate::integration::rendering_graphics;

const char *test_name = "integration.rendering_graphics.mesh_shaders";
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

static_assert(std::is_error_code_enum_v<rg::MeshDrawError>);
static_assert(sizeof(rg::MeshPushConstants) == 128);
static_assert(rg::mesh_push_constant_bytes == 128);
static_assert(sizeof(rg::MeshFrameUniforms) == 112);
static_assert(rg::mesh_frame_uniform_bytes == 112);

// ---- SPIR-V -----------------------------------------------------------------------------------

constexpr std::uint32_t spirv_magic = 0x07230203U;
constexpr std::uint32_t op_entry_point = 15;
constexpr std::uint32_t op_capability = 17;
constexpr std::uint32_t op_variable = 59;
constexpr std::uint32_t op_decorate = 71;
constexpr std::uint32_t op_member_decorate = 72;
constexpr std::uint32_t decoration_location = 30;
constexpr std::uint32_t decoration_offset = 35;
constexpr std::uint32_t capability_shader = 1;
constexpr std::uint32_t storage_input = 1;
constexpr std::uint32_t model_vertex = 0;
constexpr std::uint32_t model_fragment = 4;

using Offsets = std::map<std::uint32_t, std::uint32_t>; // member index -> Offset

struct Module {
  bool well_formed = false;
  std::set<std::uint32_t> capabilities;
  std::vector<std::pair<std::uint32_t, std::string>> entry_points; // execution model, name
  std::map<std::uint32_t, Offsets> struct_offsets;                 // struct id -> its offsets
  std::set<std::uint32_t> input_locations;                         // Location of Input variables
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
  std::map<std::uint32_t, std::uint32_t> location_of; // id -> Location
  std::set<std::uint32_t> input_ids;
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
      module.struct_offsets[operands[0]][operands[1]] = operands[3];
    if (opcode == op_decorate && operands.size() >= 3 && operands[1] == decoration_location)
      location_of[operands[0]] = operands[2];
    if (opcode == op_variable && operands.size() >= 3 && operands[2] == storage_input)
      input_ids.insert(operands[1]);
    at += count;
  }
  module.well_formed = at == words.size();
  for (const std::uint32_t id : input_ids) {
    if (const auto found = location_of.find(id); found != location_of.end())
      module.input_locations.insert(found->second);
  }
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
  rg::MeshShader shader;
  const char *name;
  std::uint32_t model;
  std::set<std::uint32_t> inputs; // the vertex input locations (vertex shaders)
  bool has_frame;                 // reads the frame uniform block
  bool has_push;                  // reads the push-constant block
  std::size_t words;
  std::uint64_t golden;
};

// The golden word counts and FNV-1a hashes of the blobs made by glslang 16.3.0 (see the header of
// src/mesh_spirv.cpp). The vertex shaders declare both blocks; the unlit fragment shader has none;
// the lambert fragment shader has the frame block only.
const std::array<Blob, 6> blobs{{
    {rg::MeshShader::vertex_unlit,
     "vertex_unlit",
     model_vertex,
     {0},
     true,
     true,
     351,
     0x6dcc7f950fefc4ffULL},
    {rg::MeshShader::vertex_unlit_color,
     "vertex_unlit_color",
     model_vertex,
     {0, 3},
     true,
     true,
     380,
     0x0f57d4808836f7e7ULL},
    {rg::MeshShader::vertex_lambert,
     "vertex_lambert",
     model_vertex,
     {0, 1},
     true,
     true,
     525,
     0x3ca96e28cd70fa25ULL},
    {rg::MeshShader::vertex_lambert_color,
     "vertex_lambert_color",
     model_vertex,
     {0, 1, 3},
     true,
     true,
     554,
     0xc0ddece2cf032d07ULL},
    {rg::MeshShader::fragment_unlit,
     "fragment_unlit",
     model_fragment,
     {},
     false,
     false,
     78,
     0x1e881d59256b9532ULL},
    {rg::MeshShader::fragment_lambert,
     "fragment_lambert",
     model_fragment,
     {},
     true,
     false,
     381,
     0xb179171eb6aa9b3fULL},
}};

const Offsets frame_offsets{{0, offsetof(rg::MeshFrameUniforms, view_projection)},
                            {1, offsetof(rg::MeshFrameUniforms, light_direction)},
                            {2, offsetof(rg::MeshFrameUniforms, light_color)},
                            {3, offsetof(rg::MeshFrameUniforms, ambient)}};
// The push block has the model matrix, three normal columns and the base colour.
const Offsets push_offsets{{0, offsetof(rg::MeshPushConstants, model)},
                           {1, offsetof(rg::MeshPushConstants, normal)},
                           {2, offsetof(rg::MeshPushConstants, normal) + 16},
                           {3, offsetof(rg::MeshPushConstants, normal) + 32},
                           {4, offsetof(rg::MeshPushConstants, base_color)}};

bool hasStruct(const Module &module, const Offsets &wanted) {
  return std::ranges::any_of(module.struct_offsets,
                             [&](const auto &entry) { return entry.second == wanted; });
}

void checkBlobs() {
  std::set<const std::uint32_t *> storage;
  for (const Blob &blob : blobs) {
    const std::string name = blob.name;
    const auto words = rg::meshShaderSpirv(blob.shader);
    if (!check(!words.empty(), name + ": has words"))
      continue;
    storage.insert(words.data());
    check(words[0] == spirv_magic, name + ": magic number");
    const auto binary = graphics::SpirvBinary::fromWords(words);
    check(bool(binary), name + ": accepted by SpirvBinary::fromWords");
    const Module module = parse(words);
    check(module.well_formed, name + ": the instruction stream ends exactly at the end");
    check(module.capabilities == std::set<std::uint32_t>{capability_shader},
          name + ": the only capability is Shader");
    check(module.entry_points.size() == 1 && module.entry_points[0].first == blob.model &&
              module.entry_points[0].second == rg::mesh_shader_entry_point,
          name + ": one entry point `main` of the right stage");
    if (blob.model == model_vertex) {
      check(module.input_locations == blob.inputs,
            name + ": reads exactly the documented vertex input locations");
    }
    check(hasStruct(module, frame_offsets) == blob.has_frame,
          name + ": the frame uniform block " + (blob.has_frame ? "is" : "is not") +
              " there with the offsets of MeshFrameUniforms");
    check(hasStruct(module, push_offsets) == blob.has_push,
          name + ": the push-constant block " + (blob.has_push ? "is" : "is not") +
              " there with the offsets of MeshPushConstants");
    const std::uint64_t hash = fnv1a(words);
    check(words.size() == blob.words, name + ": word count " + std::to_string(words.size()));
    if (!check(hash == blob.golden, name + ": golden hash")) {
      std::fprintf(stderr, "%s: %s hash is 0x%016llxULL\n", test_name, blob.name,
                   static_cast<unsigned long long>(hash));
    }
  }
  check(storage.size() == blobs.size(), "each blob has its own storage");
  check(rg::meshShaderSpirv(std::bit_cast<rg::MeshShader>(std::uint8_t{200})).empty(),
        "a value that is not an enumerator has no words");
}

void checkShaderSelection() {
  using rg::MeshShader;
  using rg::MeshShading;
  check(rg::meshVertexShaderFor(MeshShading::unlit, false) == MeshShader::vertex_unlit,
        "unlit selects the position-only vertex shader");
  check(rg::meshVertexShaderFor(MeshShading::unlit, true) == MeshShader::vertex_unlit_color,
        "unlit with vertex colour selects the colour variant");
  check(rg::meshVertexShaderFor(MeshShading::lambert, false) == MeshShader::vertex_lambert,
        "lambert selects the normal variant");
  check(rg::meshVertexShaderFor(MeshShading::lambert, true) == MeshShader::vertex_lambert_color,
        "lambert with vertex colour selects the colour variant");
  check(rg::meshFragmentShaderFor(MeshShading::unlit) == MeshShader::fragment_unlit,
        "unlit fragment");
  check(rg::meshFragmentShaderFor(MeshShading::lambert) == MeshShader::fragment_lambert,
        "lambert fragment");
  check(rg::mesh_position_location == 0 && rg::mesh_normal_location == 1 &&
            rg::mesh_color_location == 3,
        "the locations are those of defaultMeshAttributeBindings");
}

// ---- The data blocks --------------------------------------------------------------------------

std::vector<float> floatsOf(const void *data, std::size_t bytes) {
  std::vector<float> out(bytes / sizeof(float));
  std::memcpy(out.data(), data, bytes);
  return out;
}

void checkPushConstants() {
  // The identity: model is the identity, the normal columns are the identity with a 0 w, and the
  // base colour is as given.
  const auto identity = rg::meshPushConstants(geometry::identity(), {0.1F, 0.2F, 0.3F, 0.4F});
  if (check(bool(identity), "identity model")) {
    check(identity->model == geometry::identity(), "the model matrix is copied");
    const std::array<float, 12> expected_normal{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    check(identity->normal == expected_normal, "the normal columns are the identity, w = 0");
    check((identity->base_color == std::array<float, 4>{0.1F, 0.2F, 0.3F, 0.4F}),
          "the base colour is copied");
    // The bytes are the struct: model at 0, normal at 64, base colour at 112.
    const auto floats = floatsOf(&*identity, sizeof(rg::MeshPushConstants));
    check(floats.size() == 32 && floats[0] == 1.0F && floats[16] == 1.0F && floats[21] == 1.0F &&
              floats[26] == 1.0F && floats[28] == 0.1F && floats[31] == 0.4F,
          "the bytes of the block are model, three padded normal columns, base colour");
  }

  // A non-uniform scale (2, 1, 1) with a translation: the normal matrix is diag(1/2, 1, 1) (the
  // inverse transpose), and the translation does not enter it.
  rendering::Transform scaled;
  scaled.translation = {5.0F, 6.0F, 7.0F};
  scaled.scale = {2.0F, 1.0F, 1.0F};
  const auto from_transform = rg::meshPushConstants(scaled, {1.0F, 1.0F, 1.0F, 1.0F});
  if (check(bool(from_transform), "a Transform")) {
    check(from_transform->model == rendering::toMatrix(scaled), "the model is toMatrix(transform)");
    check(from_transform->normal[0] == 0.5F && from_transform->normal[5] == 1.0F &&
              from_transform->normal[10] == 1.0F && from_transform->normal[3] == 0.0F &&
              from_transform->normal[7] == 0.0F && from_transform->normal[11] == 0.0F,
          "the normal matrix of a non-uniform scale is the inverse transpose");
  }
  // A rotation: the columns of the normal matrix are the rotated axes (a rotation is its own
  // inverse transpose); here a quarter turn about +Z takes +X to +Y.
  rendering::Transform turned;
  const float half = std::sqrt(0.5F);
  turned.rotation = {0.0F, 0.0F, half, half};
  const auto rotated = rg::meshPushConstants(turned, {1.0F, 1.0F, 1.0F, 1.0F});
  if (check(bool(rotated), "a rotated Transform")) {
    check(std::fabs(rotated->normal[0]) < 1e-6F && std::fabs(rotated->normal[1] - 1.0F) < 1e-6F &&
              std::fabs(rotated->normal[4] + 1.0F) < 1e-6F && std::fabs(rotated->normal[5]) < 1e-6F,
          "the first normal column is +Y, the second is -X");
  }

  // Errors are Rendering's, unchanged.
  using rendering::RenderingError;
  geometry::Mat4 flat = geometry::identity();
  flat[5] = 0.0F; // a zero scale in y
  check(hasError(rg::meshPushConstants(flat, {1, 1, 1, 1}), RenderingError::singular_matrix),
        "a singular model has no normal matrix");
  geometry::Mat4 nan = geometry::identity();
  nan[12] = std::numeric_limits<float>::quiet_NaN();
  check(hasError(rg::meshPushConstants(nan, {1, 1, 1, 1}), RenderingError::non_finite_input),
        "a NaN in the model");
  check(hasError(rg::meshPushConstants(geometry::identity(),
                                       {1.0F, std::numeric_limits<float>::infinity(), 1.0F, 1.0F}),
                 RenderingError::non_finite_input),
        "an infinite base colour");
  rendering::Transform bad_rotation;
  bad_rotation.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
  check(
      hasError(rg::meshPushConstants(bad_rotation, {1, 1, 1, 1}), RenderingError::invalid_rotation),
      "the zero quaternion is an invalid rotation (from rendering::validate)");
}

rendering::View testView() {
  const auto view = rendering::lookAt({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
  const rendering::ProjectionOptions options{
      .depth = geometry::DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false};
  const auto projection = rendering::perspectiveFov({0.9F, 1.5F, 0.1F, 50.0F}, options);
  const auto made = rendering::makeView(*view, *projection, options);
  return *made;
}

void checkFrameUniforms() {
  const rendering::View view = testView();
  rendering::DirectionalLight light;
  light.color = {1.0F, 0.5F, 0.25F};
  light.intensity = 3.0F;
  light.direction = {0.0F, -1.0F, 0.0F};
  const auto frame = rg::meshFrameUniforms(view, light, {0.1F, 0.2F, 0.3F});
  if (check(bool(frame), "frame uniforms")) {
    check(frame->view_projection == rendering::viewProjection(view),
          "view_projection is rendering::viewProjection");
    check((frame->light_direction == std::array<float, 4>{0.0F, -1.0F, 0.0F, 0.0F}),
          "the light direction is the direction the light travels, w = 0");
    check((frame->light_color == std::array<float, 4>{1.0F, 0.5F, 0.25F, 3.0F}),
          "the light colour has the intensity in w");
    check((frame->ambient == std::array<float, 4>{0.1F, 0.2F, 0.3F, 0.0F}), "the ambient colour");
    const auto floats = floatsOf(&*frame, sizeof(rg::MeshFrameUniforms));
    check(floats.size() == 28 && floats[16 + 1] == -1.0F && floats[20 + 3] == 3.0F &&
              floats[24 + 2] == 0.3F,
          "the bytes are view_projection (0), light_direction (64), light_color (80), ambient "
          "(96)");
  }

  using rendering::RenderingError;
  rendering::View nan_view = view;
  nan_view.projection[0] = std::numeric_limits<float>::quiet_NaN();
  check(
      hasError(rg::meshFrameUniforms(nan_view, light, {0, 0, 0}), RenderingError::non_finite_input),
      "a NaN in the projection");
  check(hasError(rg::meshFrameUniforms(view, light, {0.0F, -0.1F, 0.0F}),
                 RenderingError::invalid_light_value),
        "a negative ambient component");
  check(hasError(rg::meshFrameUniforms(view, light,
                                       {std::numeric_limits<float>::infinity(), 0.0F, 0.0F}),
                 RenderingError::non_finite_input),
        "an infinite ambient component");
  rendering::DirectionalLight not_unit = light;
  not_unit.direction = {0.0F, -2.0F, 0.0F};
  check(hasError(rg::meshFrameUniforms(view, not_unit, {0, 0, 0}),
                 RenderingError::invalid_light_direction),
        "a light direction that is not unit length (rendering::validate)");
  rendering::DirectionalLight dark = light;
  dark.intensity = -1.0F;
  check(hasError(rg::meshFrameUniforms(view, dark, {0, 0, 0}), RenderingError::invalid_light_value),
        "a negative intensity");
}

void checkLambertMaths() {
  rg::MeshFrameUniforms frame;
  frame.light_direction = {0.0F, 0.0F, -1.0F, 0.0F}; // travelling along -Z: lights +Z faces
  frame.light_color = {1.0F, 0.5F, 0.0F, 2.0F};
  frame.ambient = {0.1F, 0.1F, 0.1F, 0.0F};
  check(rg::meshNormalDotLight(frame, {0.0F, 0.0F, 1.0F}) == 1.0F, "a face toward the light");
  check(rg::meshNormalDotLight(frame, {0.0F, 0.0F, -1.0F}) == 0.0F,
        "a face away from the light is clamped to 0");
  check(rg::meshNormalDotLight(frame, {1.0F, 0.0F, 0.0F}) == 0.0F, "a face edge-on");
  const auto lit = rg::meshLambertColor(frame, {0.5F, 1.0F, 0.8F, 0.7F}, {0.0F, 0.0F, 1.0F});
  // rgb = base * (ambient + colour * intensity * n_dot_l); alpha is the base alpha.
  check(std::fabs(lit[0] - (0.5F * (0.1F + (1.0F * 2.0F)))) < 1e-6F &&
            std::fabs(lit[1] - (1.0F * (0.1F + (0.5F * 2.0F)))) < 1e-6F &&
            std::fabs(lit[2] - (0.8F * 0.1F)) < 1e-6F && lit[3] == 0.7F,
        "the lambert colour");
  const auto shadowed = rg::meshLambertColor(frame, {1.0F, 1.0F, 1.0F, 1.0F}, {0.0F, 0.0F, -1.0F});
  check(shadowed[0] == 0.1F && shadowed[1] == 0.1F && shadowed[2] == 0.1F,
        "a surface turned away has the ambient colour only");
}

// ---- The descriptions -------------------------------------------------------------------------

// A mesh like the procedural shapes make with the default attribute bindings: one binding of 32
// bytes, position at 0, normal at 12, texcoord at 24, indexed.
graphics::MeshDrawInfo shapeInfo() {
  graphics::MeshDrawInfo info;
  info.vertex_count = 24;
  info.index_count = 36;
  info.index_type = vk::IndexType::eUint16;
  info.topology = vk::PrimitiveTopology::eTriangleList;
  info.binding = vk::VertexInputBindingDescription{0, 32, vk::VertexInputRate::eVertex};
  info.attributes = {{0, 0, vk::Format::eR32G32B32Sfloat, 0},
                     {1, 0, vk::Format::eR32G32B32Sfloat, 12},
                     {2, 0, vk::Format::eR32G32Sfloat, 24}};
  return info;
}

graphics::MeshDrawInfo coloredInfo() {
  graphics::MeshDrawInfo info = shapeInfo();
  info.binding.stride = 48;
  info.attributes.push_back({3, 0, vk::Format::eR32G32B32A32Sfloat, 32});
  return info;
}

void checkDescriptions() {
  const auto layout = rg::meshFrameDescriptorSetLayoutDescription();
  check(layout.bindings.size() == 1 && layout.bindings[0].binding == 0 &&
            layout.bindings[0].descriptor_type == vk::DescriptorType::eUniformBuffer &&
            layout.bindings[0].descriptor_count == 1 &&
            layout.bindings[0].stage_flags ==
                (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment),
        "the set layout is one uniform buffer at binding 0 for the vertex and fragment stages");
  const auto ranges = rg::meshPushConstantRanges();
  check(ranges.size() == 1 && ranges[0].offset == 0 && ranges[0].size == 128 &&
            ranges[0].stageFlags ==
                (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment),
        "one push-constant range of 128 bytes for the vertex and fragment stages");
  check(rg::meshPipelineLayoutDescription().push_constant_ranges == ranges,
        "the pipeline layout description holds the range");
  const auto buffer = rg::meshFrameBufferDescription();
  check(buffer.size == 112 && buffer.usage == vk::BufferUsageFlagBits::eUniformBuffer &&
            buffer.allocation.required_flags & vk::MemoryPropertyFlagBits::eHostVisible,
        "the frame buffer is 112 bytes of host-visible uniform buffer");

  const auto opaque = rg::meshOpaqueBlendAttachmentState();
  check(opaque.blendEnable == VK_FALSE &&
            opaque.colorWriteMask ==
                (vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                 vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA),
        "opaque: no blending, full write mask");
  const auto alpha = rg::meshAlphaBlendAttachmentState();
  check(alpha.blendEnable == VK_TRUE && alpha.srcColorBlendFactor == vk::BlendFactor::eSrcAlpha &&
            alpha.dstColorBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha &&
            alpha.colorBlendOp == vk::BlendOp::eAdd &&
            alpha.srcAlphaBlendFactor == vk::BlendFactor::eOne &&
            alpha.dstAlphaBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha &&
            alpha.alphaBlendOp == vk::BlendOp::eAdd,
        "alpha: straight alpha blending");
}

void checkPipelineDescription() {
  using rg::MeshBlend;
  using rg::MeshDrawError;
  using rg::MeshShading;
  rg::MeshPipelineRequest request;
  request.color_format = vk::Format::eB8G8R8A8Srgb;
  request.depth_format = vk::Format::eD32Sfloat;

  const auto shape = shapeInfo();
  const auto opaque = rg::meshPipelineDescription(shape, request);
  if (check(bool(opaque), "an opaque unlit description")) {
    check(opaque->vertex_entry_point == "main" && opaque->fragment_entry_point == "main",
          "entry points");
    check(opaque->vertex_bindings.size() == 1 && opaque->vertex_bindings[0] == shape.binding &&
              opaque->vertex_attributes == shape.attributes,
          "the vertex input is the mesh's");
    check(opaque->topology == vk::PrimitiveTopology::eTriangleList && !opaque->primitive_restart,
          "topology and no primitive restart");
    check(opaque->cull_mode == vk::CullModeFlagBits::eBack &&
              opaque->front_face == vk::FrontFace::eCounterClockwise,
          "back faces culled, counter-clockwise front");
    check(opaque->depth_test_enable && opaque->depth_write_enable &&
              opaque->depth_compare_op == vk::CompareOp::eLess &&
              opaque->depth_attachment_format == vk::Format::eD32Sfloat,
          "opaque: depth test and write, eLess");
    check(opaque->color_attachment_formats == std::vector<vk::Format>{vk::Format::eB8G8R8A8Srgb} &&
              opaque->color_blend_attachments.size() == 1 &&
              opaque->color_blend_attachments[0].blendEnable == VK_FALSE,
          "one colour attachment, no blending");
  }

  request.blend = MeshBlend::alpha_blended;
  request.reversed_z = true;
  request.cull_mode = vk::CullModeFlagBits::eNone;
  const auto blended = rg::meshPipelineDescription(shape, request);
  if (check(bool(blended), "an alpha-blended description")) {
    check(blended->depth_test_enable && !blended->depth_write_enable &&
              blended->depth_compare_op == vk::CompareOp::eGreater,
          "alpha: depth test on, write off, reversed z compares eGreater");
    check(blended->color_blend_attachments[0].blendEnable == VK_TRUE &&
              blended->cull_mode == vk::CullModeFlagBits::eNone,
          "alpha: blending on, the cull mode of the request");
  }

  request.depth_format = vk::Format::eUndefined;
  const auto no_depth = rg::meshPipelineDescription(shape, request);
  if (check(bool(no_depth), "a description without depth"))
    check(!no_depth->depth_test_enable && !no_depth->depth_write_enable &&
              no_depth->depth_attachment_format == vk::Format::eUndefined,
          "without a depth format depth test and write are off");

  // The presets and the vertex colour are explicit.
  request = {};
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  request.shading = MeshShading::lambert;
  check(bool(rg::meshPipelineDescription(shape, request)), "lambert with position and normal");
  graphics::MeshDrawInfo no_normal = shape;
  no_normal.attributes.erase(no_normal.attributes.begin() + 1);
  check(hasError(rg::meshPipelineDescription(no_normal, request), MeshDrawError::missing_attribute),
        "lambert needs the normal");
  request.shading = MeshShading::unlit;
  check(bool(rg::meshPipelineDescription(no_normal, request)), "unlit does not need the normal");
  request.vertex_color = true;
  check(hasError(rg::meshPipelineDescription(shape, request), MeshDrawError::missing_attribute),
        "vertex_color needs the colour attribute");
  check(bool(rg::meshPipelineDescription(coloredInfo(), request)),
        "vertex_color with the colour attribute");
  request.vertex_color = false;
  check(bool(rg::meshPipelineDescription(coloredInfo(), request)),
        "a mesh that has colour may be drawn without reading it");

  graphics::MeshDrawInfo wrong_format = shape;
  wrong_format.attributes[0].format = vk::Format::eR32G32Sfloat;
  check(hasError(rg::meshPipelineDescription(wrong_format, request),
                 MeshDrawError::missing_attribute),
        "a two-component position is not usable");
  wrong_format.attributes[0].format = vk::Format::eR16G16B16Sfloat;
  check(hasError(rg::meshPipelineDescription(wrong_format, request),
                 MeshDrawError::missing_attribute),
        "a half-float position is not usable");

  // Requests and mesh infos that are not usable.
  rg::MeshPipelineRequest undefined;
  check(hasError(rg::meshPipelineDescription(shape, undefined), MeshDrawError::invalid_request),
        "an undefined colour format");
  rg::MeshPipelineRequest bad_shading;
  bad_shading.color_format = vk::Format::eR8G8B8A8Unorm;
  bad_shading.shading = std::bit_cast<MeshShading>(std::uint8_t{9});
  check(hasError(rg::meshPipelineDescription(shape, bad_shading), MeshDrawError::invalid_request),
        "a shading that is not an enumerator");
  graphics::MeshDrawInfo points = shape;
  points.topology = vk::PrimitiveTopology::ePointList;
  check(hasError(rg::meshPipelineDescription(points, request), MeshDrawError::unsupported_topology),
        "a point list (the shader writes no point size)");
  graphics::MeshDrawInfo patches = shape;
  patches.topology = vk::PrimitiveTopology::ePatchList;
  check(hasError(rg::validateMeshForPreset(patches, MeshShading::unlit, false),
                 MeshDrawError::unsupported_topology),
        "a patch list");
  graphics::MeshDrawInfo strip = shape;
  strip.topology = vk::PrimitiveTopology::eTriangleStrip;
  check(bool(rg::meshPipelineDescription(strip, request)), "a triangle strip");
  graphics::MeshDrawInfo empty = shape;
  empty.vertex_count = 0;
  check(hasError(rg::meshPipelineDescription(empty, request), MeshDrawError::invalid_mesh_info),
        "no vertices");
  graphics::MeshDrawInfo no_stride = shape;
  no_stride.binding.stride = 0;
  check(hasError(rg::meshPipelineDescription(no_stride, request), MeshDrawError::invalid_mesh_info),
        "a zero stride");
  graphics::MeshDrawInfo per_instance = shape;
  per_instance.binding.inputRate = vk::VertexInputRate::eInstance;
  check(hasError(rg::meshPipelineDescription(per_instance, request),
                 MeshDrawError::invalid_mesh_info),
        "per-instance rate");
  graphics::MeshDrawInfo other_binding = shape;
  other_binding.attributes[2].binding = 1;
  check(hasError(rg::meshPipelineDescription(other_binding, request),
                 MeshDrawError::invalid_mesh_info),
        "an attribute on another binding");
  graphics::MeshDrawInfo past_stride = shape;
  past_stride.attributes[2].offset = 28; // 28 + 8 bytes is beyond the 32-byte stride
  check(
      hasError(rg::meshPipelineDescription(past_stride, request), MeshDrawError::invalid_mesh_info),
      "an attribute that runs past the stride");
  graphics::MeshDrawInfo bad_index = shape;
  bad_index.index_type = vk::IndexType::eNoneKHR;
  check(hasError(rg::meshPipelineDescription(bad_index, request), MeshDrawError::invalid_mesh_info),
        "indices without an index type");
  bad_index.index_count = 0;
  bad_index.index_type = vk::IndexType::eUint32;
  check(hasError(rg::meshPipelineDescription(bad_index, request), MeshDrawError::invalid_mesh_info),
        "an index type without indices");
  graphics::MeshDrawInfo not_indexed = shape;
  not_indexed.index_count = 0;
  not_indexed.index_type = vk::IndexType::eNoneKHR;
  check(bool(rg::meshPipelineDescription(not_indexed, request)), "a mesh that is not indexed");
  check(!not_indexed.indexed() && shape.indexed(), "MeshDrawInfo::indexed");
}

void checkDrawArguments() {
  check(hasError(rg::validateMeshDraw({}), rg::MeshDrawError::null_resource),
        "a default MeshDrawParams has a null pipeline");
  const auto code = rg::make_error_code(rg::MeshDrawError::layout_mismatch);
  check(std::string(code.category().name()) == "terreate.integration.rendering_graphics.mesh_draw",
        "the error category name");
  for (int value = 1; value <= static_cast<int>(rg::MeshDrawError::layout_mismatch); ++value) {
    const std::string message =
        rg::make_error_code(static_cast<rg::MeshDrawError>(value)).message();
    check(!message.empty() && message != "unknown mesh draw error",
          "every error has a message: " + std::to_string(value));
  }
}

} // namespace

int main() {
  checkBlobs();
  checkShaderSelection();
  checkPushConstants();
  checkFrameUniforms();
  checkLambertMaths();
  checkDescriptions();
  checkPipelineDescription();
  checkDrawArguments();
  if (failures != 0)
    return EXIT_FAILURE;
  std::printf("%s: mesh_shaders=PASS\n", test_name);
  return EXIT_SUCCESS;
}
