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

enum class Draw : std::uint8_t { none, block128, block80 };

struct Blob {
  rg::MeshShader shader;
  std::string name;
  std::uint32_t model;
  std::set<std::uint32_t> inputs; // the vertex input locations (vertex shaders)
  bool has_frame;                 // reads the frame uniform block
  Draw draw;                      // the per-draw block it reads (push constants or uniform buffer)
};

// The expected structure of the 18 blobs: the vertex shaders (four attribute sets times the three
// placements, chosen with meshVertexShaderFor) declare the frame block and a per-draw block (128
// bytes for push_full and uniform, 80 for push_compact), the four instanced ones the frame block
// and the per-instance inputs at 5 to 9 and no block; the unlit fragment shader has none; the
// lambert fragment shader has the frame block only.
std::vector<Blob> expectedBlobs() {
  std::vector<Blob> out;
  using rg::MeshDataPlacement;
  using rg::MeshShading;
  const std::array<std::pair<MeshDataPlacement, const char *>, 3> placements{
      {{MeshDataPlacement::push_full, ""},
       {MeshDataPlacement::push_compact, "_compact"},
       {MeshDataPlacement::uniform, "_uniform"}}};
  for (const auto &[placement, suffix] : placements) {
    for (const MeshShading shading : {MeshShading::unlit, MeshShading::lambert}) {
      for (const bool color : {false, true}) {
        std::set<std::uint32_t> inputs{0};
        if (shading == MeshShading::lambert)
          inputs.insert(1);
        if (color)
          inputs.insert(3);
        out.push_back(
            {rg::meshVertexShaderFor(shading, color, placement),
             std::string("vertex_") + (shading == MeshShading::lambert ? "lambert" : "unlit") +
                 (color ? "_color" : "") + suffix,
             model_vertex, inputs, true,
             placement == MeshDataPlacement::push_compact ? Draw::block80 : Draw::block128});
      }
    }
  }
  // The instanced vertex shaders: the per-instance attributes at 5 to 9, no per-draw block.
  for (const MeshShading shading : {MeshShading::unlit, MeshShading::lambert}) {
    for (const bool color : {false, true}) {
      std::set<std::uint32_t> inputs{0, 5, 6, 7, 8, 9};
      if (shading == MeshShading::lambert)
        inputs.insert(1);
      if (color)
        inputs.insert(3);
      out.push_back(
          {rg::meshInstancedVertexShaderFor(shading, color, rg::MeshInstanceSource::vertex_buffer),
           std::string("vertex_") + (shading == MeshShading::lambert ? "lambert" : "unlit") +
               (color ? "_color" : "") + "_instanced",
           model_vertex, inputs, true, Draw::none});
    }
  }
  out.push_back(
      {rg::MeshShader::fragment_unlit, "fragment_unlit", model_fragment, {}, false, Draw::none});
  out.push_back(
      {rg::MeshShader::fragment_lambert, "fragment_lambert", model_fragment, {}, true, Draw::none});
  return out;
}

// The golden word counts and FNV-1a hashes of the blobs made by glslang 16.3.0 (see the header of
// src/mesh_spirv.cpp), by blob name.
struct Golden {
  const char *name;
  std::size_t words;
  std::uint64_t hash;
};
const std::array<Golden, 18> goldens{{
    {"vertex_unlit", 351, 0x6dcc7f950fefc4ffULL},
    {"vertex_unlit_color", 380, 0x0f57d4808836f7e7ULL},
    {"vertex_lambert", 525, 0x3ca96e28cd70fa25ULL},
    {"vertex_lambert_color", 554, 0xc0ddece2cf032d07ULL},
    {"vertex_unlit_compact", 333, 0xec0b3d1d37a9a542ULL},
    {"vertex_unlit_color_compact", 362, 0xdaa84cc075e4c9daULL},
    {"vertex_lambert_compact", 435, 0x11b6eee4be52c4d3ULL},
    {"vertex_lambert_color_compact", 464, 0x7ccefa4638c9a98eULL},
    {"vertex_unlit_uniform", 355, 0x5ac4b81bfa4fae6fULL},
    {"vertex_unlit_color_uniform", 384, 0xcaff7eb977578801ULL},
    {"vertex_lambert_uniform", 529, 0x6f487f3c4807701dULL},
    {"vertex_lambert_color_uniform", 558, 0x0e25ed010dce8aa9ULL},
    {"vertex_unlit_instanced", 456, 0x232ddfb73ad727b2ULL},
    {"vertex_unlit_color_instanced", 481, 0x1686e61ac9ac7d46ULL},
    {"vertex_lambert_instanced", 680, 0x01350222f80b9db2ULL},
    {"vertex_lambert_color_instanced", 705, 0x7e41842df3c151c2ULL},
    {"fragment_unlit", 78, 0x1e881d59256b9532ULL},
    {"fragment_lambert", 381, 0xb179171eb6aa9b3fULL},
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

const Offsets compact_offsets{{0, offsetof(rg::MeshCompactPushConstants, model)},
                              {1, offsetof(rg::MeshCompactPushConstants, base_color)}};

void checkBlobs() {
  std::set<const std::uint32_t *> storage;
  const std::vector<Blob> blobs = expectedBlobs();
  for (const Blob &blob : blobs) {
    const std::string &name = blob.name;
    const auto words = rg::meshShaderSpirv(blob.shader);
    if (!check(!words.empty(), name + ": has words"))
      continue;
    storage.insert(words.data());
    check(words[0] == spirv_magic, name + ": magic number");
    check(bool(graphics::SpirvBinary::fromWords(words)),
          name + ": accepted by SpirvBinary::fromWords");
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
          name + ": the frame uniform block is there exactly when documented");
    check(hasStruct(module, push_offsets) == (blob.draw == Draw::block128),
          name + ": the 128-byte per-draw block (MeshPushConstants / MeshDrawUniforms) is there "
                 "exactly when documented");
    check(hasStruct(module, compact_offsets) == (blob.draw == Draw::block80),
          name +
              ": the 80-byte block of MeshCompactPushConstants is there exactly when documented");
    const std::uint64_t hash = fnv1a(words);
    const auto golden =
        std::ranges::find_if(goldens, [&](const Golden &g) { return name == g.name; });
    if (!check(golden != goldens.end(), name + ": has a golden entry"))
      continue;
    if (!check(hash == golden->hash, name + ": golden hash")) {
      std::fprintf(stderr, "%s: %s hash is 0x%016llxULL words=%zu\n", test_name, name.c_str(),
                   static_cast<unsigned long long>(hash), words.size());
    }
  }
  check(storage.size() == blobs.size(), "each blob has its own storage");
  check(rg::meshShaderSpirv(std::bit_cast<rg::MeshShader>(std::uint8_t{200})).empty(),
        "a value that is not an enumerator has no words");
}

void checkShaderSelection() {
  using rg::MeshDataPlacement;
  using rg::MeshShader;
  using rg::MeshShading;
  const auto full = MeshDataPlacement::push_full;
  check(rg::meshVertexShaderFor(MeshShading::unlit, false, full) == MeshShader::vertex_unlit,
        "unlit selects the position-only vertex shader");
  check(rg::meshVertexShaderFor(MeshShading::unlit, true, full) == MeshShader::vertex_unlit_color,
        "unlit with vertex colour selects the colour variant");
  check(rg::meshVertexShaderFor(MeshShading::lambert, false, full) == MeshShader::vertex_lambert,
        "lambert selects the normal variant");
  check(rg::meshVertexShaderFor(MeshShading::lambert, true, full) ==
            MeshShader::vertex_lambert_color,
        "lambert with vertex colour selects the colour variant");
  const auto compact = MeshDataPlacement::push_compact;
  check(rg::meshVertexShaderFor(MeshShading::unlit, false, compact) ==
                MeshShader::vertex_unlit_compact &&
            rg::meshVertexShaderFor(MeshShading::lambert, true, compact) ==
                MeshShader::vertex_lambert_color_compact,
        "push_compact selects the compact variants");
  const auto uniform = MeshDataPlacement::uniform;
  check(rg::meshVertexShaderFor(MeshShading::unlit, true, uniform) ==
                MeshShader::vertex_unlit_color_uniform &&
            rg::meshVertexShaderFor(MeshShading::lambert, false, uniform) ==
                MeshShader::vertex_lambert_uniform,
        "uniform selects the uniform variants");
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
  using rg::MeshDataPlacement;
  using rg::MeshDrawError;
  const std::array<MeshDataPlacement, 3> all{
      MeshDataPlacement::push_full, MeshDataPlacement::push_compact, MeshDataPlacement::uniform};
  constexpr auto vf = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
  for (const MeshDataPlacement placement : all) {
    const auto layout = rg::meshFrameDescriptorSetLayoutDescription(placement);
    if (!check(bool(layout), "a set layout description"))
      continue;
    const bool uniform = placement == MeshDataPlacement::uniform;
    check(layout->bindings.size() == (uniform ? 2U : 1U) && layout->bindings[0].binding == 0 &&
              layout->bindings[0].descriptor_type == vk::DescriptorType::eUniformBuffer &&
              layout->bindings[0].descriptor_count == 1 && layout->bindings[0].stage_flags == vf,
          "binding 0 is the frame uniform buffer for the vertex and fragment stages");
    if (uniform) {
      check(layout->bindings[1].binding == 1 &&
                layout->bindings[1].descriptor_type == vk::DescriptorType::eUniformBufferDynamic &&
                layout->bindings[1].descriptor_count == 1 &&
                layout->bindings[1].stage_flags == vk::ShaderStageFlagBits::eVertex,
            "uniform: binding 1 is a dynamic uniform buffer for the vertex stage");
    }
  }
  const auto full_ranges = rg::meshPushConstantRanges(MeshDataPlacement::push_full);
  check(full_ranges && full_ranges->size() == 1 && (*full_ranges)[0].offset == 0 &&
            (*full_ranges)[0].size == 128 && (*full_ranges)[0].stageFlags == vf,
        "push_full: one range of 128 bytes for the vertex and fragment stages");
  const auto compact_ranges = rg::meshPushConstantRanges(MeshDataPlacement::push_compact);
  check(compact_ranges && compact_ranges->size() == 1 && (*compact_ranges)[0].offset == 0 &&
            (*compact_ranges)[0].size == 80 &&
            (*compact_ranges)[0].stageFlags == vk::ShaderStageFlagBits::eVertex,
        "push_compact: one range of 80 bytes for the vertex stage");
  const auto uniform_ranges = rg::meshPushConstantRanges(MeshDataPlacement::uniform);
  check(uniform_ranges && uniform_ranges->empty(), "uniform: no push-constant range");
  const MeshDataPlacement none{};
  check(hasError(rg::meshPushConstantRanges(none), MeshDrawError::invalid_request) &&
            hasError(rg::meshFrameDescriptorSetLayoutDescription(none),
                     MeshDrawError::invalid_request) &&
            hasError(rg::meshPipelineLayoutDescription(none), MeshDrawError::invalid_request) &&
            hasError(rg::meshFreePushConstantSpace(none), MeshDrawError::invalid_request),
        "the placement 0 is invalid everywhere");

  // The space left for the application.
  const auto space_full = rg::meshFreePushConstantSpace(MeshDataPlacement::push_full);
  const auto space_compact = rg::meshFreePushConstantSpace(MeshDataPlacement::push_compact);
  const auto space_uniform = rg::meshFreePushConstantSpace(MeshDataPlacement::uniform);
  const auto space_big = rg::meshFreePushConstantSpace(MeshDataPlacement::push_compact, 256);
  check(space_full && space_full->offset == 128 && space_full->size == 0 && space_compact &&
            space_compact->offset == 80 && space_compact->size == 48 && space_uniform &&
            space_uniform->offset == 0 && space_uniform->size == 128 && space_big &&
            space_big->size == 176 &&
            rg::meshFreePushConstantSpace(MeshDataPlacement::push_full, 256)->size == 0,
        "the free push-constant space of each placement");

  // The pipeline layout takes the application's ranges, validated.
  const vk::PushConstantRange app_ok{vk::ShaderStageFlagBits::eFragment, 80, 16};
  const std::array<vk::PushConstantRange, 1> app_ranges{app_ok};
  const auto with_app =
      rg::meshPipelineLayoutDescription(MeshDataPlacement::push_compact, app_ranges);
  check(with_app && with_app->push_constant_ranges.size() == 2 &&
            with_app->push_constant_ranges[0] == (*compact_ranges)[0] &&
            with_app->push_constant_ranges[1] == app_ok,
        "push_compact: the helper's range, then the application's, in the layout description");
  check(rg::meshPipelineLayoutDescription(MeshDataPlacement::push_compact) &&
            rg::meshPipelineLayoutDescription(MeshDataPlacement::push_compact)
                    ->push_constant_ranges == *compact_ranges,
        "without application ranges the layout holds the helper's range only");
  const std::array<vk::PushConstantRange, 1> app_low{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 0, 128}};
  check(rg::meshPipelineLayoutDescription(MeshDataPlacement::uniform, app_low) &&
            rg::meshPipelineLayoutDescription(MeshDataPlacement::uniform, app_low)
                    ->push_constant_ranges.size() == 1,
        "uniform: the whole 128 bytes are the application's");
  const auto bad = [&](MeshDataPlacement placement, const vk::PushConstantRange &range,
                       std::uint32_t limit, const std::string &what) {
    const std::array<vk::PushConstantRange, 1> one{range};
    check(hasError(rg::meshPipelineLayoutDescription(placement, one, limit),
                   MeshDrawError::invalid_push_range),
          what);
  };
  bad(MeshDataPlacement::push_full, {vk::ShaderStageFlagBits::eFragment, 128, 4}, 128,
      "push_full has no free space (beyond the 128-byte limit)");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlagBits::eFragment, 76, 8}, 128,
      "a range that overlaps the helper's bytes (whatever the stages)");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlagBits::eFragment, 80, 52}, 128,
      "a range beyond the limit");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlags{}, 80, 4}, 128,
      "a range without stages");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlagBits::eFragment, 80, 0}, 128,
      "an empty range");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlagBits::eFragment, 82, 4}, 128,
      "a misaligned offset");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlagBits::eFragment, 80, 6}, 128,
      "a size that is not a multiple of 4");
  check(bool(rg::meshPipelineLayoutDescription(
            MeshDataPlacement::push_compact,
            std::array<vk::PushConstantRange, 1>{
                vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 80, 52}},
            256)),
        "the same range fits when the caller passes a larger device limit");
  const std::array<vk::PushConstantRange, 2> same_stage{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 80, 16},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 88, 16}};
  check(hasError(rg::meshPipelineLayoutDescription(MeshDataPlacement::push_compact, same_stage),
                 MeshDrawError::invalid_push_range),
        "two application ranges that share bytes and a stage");
  const std::array<vk::PushConstantRange, 2> other_stage{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 80, 16},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eCompute, 88, 16}};
  check(bool(rg::meshPipelineLayoutDescription(MeshDataPlacement::push_compact, other_stage)),
        "overlapping application ranges of disjoint stages are legal");
  const std::array<vk::PushConstantRange, 2> disjoint_bytes_same_stage{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 80, 16},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 96, 16}};
  check(hasError(rg::meshPipelineLayoutDescription(MeshDataPlacement::push_compact,
                                                   disjoint_bytes_same_stage),
                 MeshDrawError::invalid_push_range),
        "two application ranges of the same stage are refused even when their bytes differ");
  bad(MeshDataPlacement::push_compact, {vk::ShaderStageFlagBits::eVertex, 80, 16}, 128,
      "an application range with the vertex stage next to the vertex range of push_compact");
  bad(MeshDataPlacement::push_full, {vk::ShaderStageFlagBits::eCompute, 128, 16}, 256,
      "push_full takes no application range");
  check(hasError(rg::meshPipelineLayoutDescription(MeshDataPlacement::push_full, {}, 64),
                 MeshDrawError::invalid_push_range),
        "the helper's own range must fit the limit");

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
  request.placement = rg::MeshDataPlacement::push_full;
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
  request.placement = rg::MeshDataPlacement::push_full;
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
  rg::MeshPipelineRequest no_placement;
  no_placement.color_format = vk::Format::eR8G8B8A8Unorm;
  check(hasError(rg::meshPipelineDescription(shape, no_placement), MeshDrawError::invalid_request),
        "the placement is required: 0 is invalid");
  check(hasError(rg::meshPipelineDescription(shape, undefined), MeshDrawError::invalid_request),
        "an undefined colour format");
  rg::MeshPipelineRequest bad_shading;
  bad_shading.placement = rg::MeshDataPlacement::push_full;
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

void checkPlacementData() {
  using rendering::RenderingError;
  using rg::MeshDrawError;
  // push_compact: the model and the colour, no normal matrix, so a singular model is accepted.
  static_assert(sizeof(rg::MeshCompactPushConstants) == 80 &&
                rg::mesh_compact_push_constant_bytes == 80);
  geometry::Mat4 flat = geometry::identity();
  flat[5] = 0.0F;
  const auto compact = rg::meshCompactPushConstants(flat, {0.1F, 0.2F, 0.3F, 0.4F});
  if (check(bool(compact), "a singular model has compact push constants")) {
    check(compact->model == flat &&
              (compact->base_color == std::array<float, 4>{0.1F, 0.2F, 0.3F, 0.4F}),
          "the compact block is the model and the base colour");
    const auto floats = floatsOf(&*compact, sizeof(*compact));
    check(floats.size() == 20 && floats[16] == 0.1F && floats[19] == 0.4F,
          "the base colour is at byte 64");
  }
  geometry::Mat4 nan = geometry::identity();
  nan[3] = std::numeric_limits<float>::quiet_NaN();
  check(hasError(rg::meshCompactPushConstants(nan, {1, 1, 1, 1}), RenderingError::non_finite_input),
        "a NaN in the model (compact)");
  rendering::Transform bad_rotation;
  bad_rotation.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
  check(hasError(rg::meshCompactPushConstants(bad_rotation, {1, 1, 1, 1}),
                 RenderingError::invalid_rotation),
        "an invalid Transform (compact)");

  // The slots of the per-draw uniform buffer.
  static_assert(rg::mesh_draw_uniform_bytes == 128 && sizeof(rg::MeshDrawUniforms) == 128);
  check(rg::meshDrawUniformSlotBytes(16) && *rg::meshDrawUniformSlotBytes(16) == 128 &&
            *rg::meshDrawUniformSlotBytes(64) == 128 && *rg::meshDrawUniformSlotBytes(256) == 256 &&
            *rg::meshDrawUniformSlotBytes(1) == 128 && *rg::meshDrawUniformSlotBytes(1024) == 1024,
        "a slot is 128 bytes rounded up to the device's alignment");
  check(hasError(rg::meshDrawUniformSlotBytes(0), MeshDrawError::invalid_request) &&
            hasError(rg::meshDrawUniformSlotBytes(96), MeshDrawError::invalid_request),
        "an alignment of 0 or one that is not a power of two");
  check(rg::meshDrawUniformBufferBytes(5, 256) && *rg::meshDrawUniformBufferBytes(5, 256) == 1280 &&
            hasError(rg::meshDrawUniformBufferBytes(0, 256), MeshDrawError::invalid_request) &&
            hasError(rg::meshDrawUniformBufferBytes(2, 64), MeshDrawError::invalid_request),
        "the bytes of a per-draw buffer");
  const auto description = rg::meshDrawUniformBufferDescription(3, 256);
  check(description && description->size == 768 &&
            description->usage == vk::BufferUsageFlagBits::eUniformBuffer &&
            (description->allocation.required_flags & vk::MemoryPropertyFlagBits::eHostVisible),
        "the per-draw buffer is host-visible uniform storage of slot_count * slot_bytes");

  std::vector<std::byte> storage(std::size_t{768}, std::byte{0xAB});
  rg::MeshDrawUniforms draw;
  draw.model[0] = 2.0F;
  draw.base_color = {0.25F, 0.5F, 0.75F, 1.0F};
  if (check(bool(rg::packMeshDrawUniformSlot(storage, 2, 256, draw)), "pack slot 2")) {
    rg::MeshDrawUniforms read;
    std::memcpy(&read, storage.data() + 512, sizeof(read));
    check(read.model == draw.model && read.base_color == draw.base_color,
          "the block is at 2 * 256");
    check(storage[511] == std::byte{0xAB} && storage[512 + 128] == std::byte{0xAB},
          "nothing outside the block is written, the padding of a slot included");
  }
  check(hasError(rg::packMeshDrawUniformSlot(storage, 3, 256, draw),
                 MeshDrawError::buffer_range_out_of_bounds) &&
            hasError(rg::packMeshDrawUniformSlot(storage, 0, 64, draw),
                     MeshDrawError::buffer_range_out_of_bounds),
        "a slot outside the storage, or a slot smaller than a block");
  // The uniform block is the layout the shaders read: the same bytes as the push-constant block.
  const auto block = rg::meshPushConstants(geometry::identity(), {1, 1, 1, 1});
  check(block && std::is_same_v<rg::MeshDrawUniforms, rg::MeshPushConstants>,
        "MeshDrawUniforms is MeshPushConstants");
}

// ---- Instancing -----------------------------------------------------------------------------

void checkInstancing() {
  using rendering::RenderingError;
  using rg::MeshDrawError;
  using rg::MeshInstanceSource;
  const auto source = MeshInstanceSource::vertex_buffer;
  static_assert(static_cast<int>(MeshInstanceSource::vertex_buffer) == 1,
                "the value 2 is reserved for storage_buffer, 0 is invalid");
  static_assert(sizeof(rg::MeshInstance) == 80 && rg::mesh_instance_bytes == 80);
  static_assert(rg::mesh_instance_model_location == 5 && rg::mesh_instance_color_location == 9);

  // The selection of the instanced shaders.
  using rg::MeshShader;
  using rg::MeshShading;
  check(rg::meshInstancedVertexShaderFor(MeshShading::unlit, false, source) ==
                MeshShader::vertex_unlit_instanced &&
            rg::meshInstancedVertexShaderFor(MeshShading::unlit, true, source) ==
                MeshShader::vertex_unlit_color_instanced &&
            rg::meshInstancedVertexShaderFor(MeshShading::lambert, false, source) ==
                MeshShader::vertex_lambert_instanced &&
            rg::meshInstancedVertexShaderFor(MeshShading::lambert, true, source) ==
                MeshShader::vertex_lambert_color_instanced,
        "the instanced vertex shader of each preset");

  // meshInstance: the model and the base colour, finiteness only.
  geometry::Mat4 model = geometry::identity();
  model[12] = 3.0F;
  const auto instance = rg::meshInstance(model, {0.1F, 0.2F, 0.3F, 0.4F});
  if (check(bool(instance), "an instance")) {
    check(instance->model == model &&
              (instance->base_color == std::array<float, 4>{0.1F, 0.2F, 0.3F, 0.4F}),
          "the instance is the model and the base colour");
    const auto floats = floatsOf(&*instance, sizeof(*instance));
    check(floats.size() == 20 && floats[12] == 3.0F && floats[16] == 0.1F && floats[19] == 0.4F,
          "the base colour is at byte 64");
  }
  geometry::Mat4 flat = geometry::identity();
  flat[5] = 0.0F;
  check(bool(rg::meshInstance(flat, {1, 1, 1, 1})),
        "a singular model is accepted (the normal matrix is computed on the GPU)");
  geometry::Mat4 nan = geometry::identity();
  nan[3] = std::numeric_limits<float>::quiet_NaN();
  check(hasError(rg::meshInstance(nan, {1, 1, 1, 1}), RenderingError::non_finite_input),
        "a NaN in the model");
  check(hasError(rg::meshInstance(geometry::identity(),
                                  {1.0F, std::numeric_limits<float>::infinity(), 1.0F, 1.0F}),
                 RenderingError::non_finite_input),
        "an infinite base colour");
  rendering::Transform placed;
  placed.translation = {1.0F, 2.0F, 3.0F};
  const auto from_transform = rg::meshInstance(placed, {1, 1, 1, 1});
  check(from_transform && from_transform->model == rendering::toMatrix(placed),
        "a Transform gives toMatrix(transform)");
  rendering::Transform bad_rotation;
  bad_rotation.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
  check(hasError(rg::meshInstance(bad_rotation, {1, 1, 1, 1}), RenderingError::invalid_rotation),
        "an invalid Transform");

  // The sizes and the packing.
  check(rg::meshInstanceBufferBytes(1) && *rg::meshInstanceBufferBytes(1) == 80 &&
            *rg::meshInstanceBufferBytes(1000) == 80000,
        "the bytes of an instance buffer");
  check(hasError(rg::meshInstanceBufferBytes(0), MeshDrawError::invalid_request) &&
            hasError(rg::meshInstanceBufferBytes(std::numeric_limits<std::uint64_t>::max()),
                     MeshDrawError::invalid_request),
        "a zero count or an overflowing size");
  std::vector<std::byte> storage(std::size_t{4} * 80, std::byte{0xAB});
  std::array<rg::MeshInstance, 2> two{};
  two[0].model[0] = 2.0F;
  two[0].base_color = {0.25F, 0.5F, 0.75F, 1.0F};
  two[1].model[5] = 4.0F;
  two[1].base_color = {1.0F, 0.0F, 0.0F, 0.5F};
  if (check(bool(rg::packMeshInstances(storage, 1, two)), "pack two instances from element 1")) {
    std::array<rg::MeshInstance, 2> read{};
    std::memcpy(read.data(), storage.data() + 80, sizeof(read));
    check(read[0].model == two[0].model && read[0].base_color == two[0].base_color &&
              read[1].model == two[1].model && read[1].base_color == two[1].base_color,
          "the instances are at 1 * 80 and 2 * 80, back to back, no padding");
    check(storage[79] == std::byte{0xAB} && storage[240] == std::byte{0xAB},
          "nothing outside the written elements is touched");
  }
  check(hasError(rg::packMeshInstances(storage, 3, two), MeshDrawError::buffer_range_out_of_bounds),
        "two instances from element 3 do not fit four");
  check(hasError(rg::packMeshInstances(storage, std::numeric_limits<std::uint64_t>::max(), two),
                 MeshDrawError::buffer_range_out_of_bounds),
        "a first instance whose byte offset overflows");
  check(bool(rg::packMeshInstances(storage, 4, {})) &&
            hasError(rg::packMeshInstances(storage, 5, {}),
                     MeshDrawError::buffer_range_out_of_bounds),
        "an empty write at the end is fine, beyond it is not");

  // The vertex layout of the instance stream.
  const auto layout = rg::meshInstanceVertexLayout(source);
  if (check(bool(layout), "the instance vertex layout")) {
    check(layout->bindings().size() == 1 &&
              layout->bindings()[0] ==
                  vk::VertexInputBindingDescription{1, 80, vk::VertexInputRate::eInstance},
          "binding 1, stride 80, per-instance rate");
    bool attributes_ok = layout->attributes().size() == 5;
    for (std::uint32_t i = 0; attributes_ok && i < 5; ++i)
      attributes_ok =
          layout->attributes()[i] ==
          vk::VertexInputAttributeDescription{5 + i, 1, vk::Format::eR32G32B32A32Sfloat, 16 * i};
    check(attributes_ok, "five vec4 attributes at locations 5 to 9, offsets 0, 16, 32, 48, 64");
  }
  const auto other_binding = rg::meshInstanceVertexLayout(source, 3);
  check(other_binding && other_binding->bindings()[0].binding == 3 &&
            other_binding->attributes()[0].binding == 3,
        "the binding number is the caller's");
  check(
      hasError(rg::meshInstanceVertexLayout(std::bit_cast<MeshInstanceSource>(std::uint8_t{0})),
               MeshDrawError::invalid_request) &&
          hasError(rg::meshInstanceVertexLayout(std::bit_cast<MeshInstanceSource>(std::uint8_t{2})),
                   MeshDrawError::invalid_request),
      "source 0 and the reserved 2 are refused");

  // The descriptor set layout and the pipeline layout.
  const auto set_layout = rg::meshInstancedFrameDescriptorSetLayoutDescription(source);
  check(set_layout && set_layout->bindings.size() == 1 && set_layout->bindings[0].binding == 0 &&
            set_layout->bindings[0].descriptor_type == vk::DescriptorType::eUniformBuffer &&
            set_layout->bindings[0].stage_flags ==
                (vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment),
        "the instanced set layout has the frame uniform buffer only");
  check(hasError(rg::meshInstancedFrameDescriptorSetLayoutDescription(
                     std::bit_cast<MeshInstanceSource>(std::uint8_t{0})),
                 MeshDrawError::invalid_request),
        "the set layout needs a source");
  const auto no_ranges = rg::meshInstancedPipelineLayoutDescription(source);
  check(no_ranges && no_ranges->push_constant_ranges.empty(),
        "the instanced pipeline layout has no push-constant range of the helper's");
  const std::array<vk::PushConstantRange, 2> own{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 0, 64},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 64, 64}};
  const auto with_own = rg::meshInstancedPipelineLayoutDescription(source, own);
  check(with_own && with_own->push_constant_ranges.size() == 2 &&
            with_own->push_constant_ranges[0] == own[0] &&
            with_own->push_constant_ranges[1] == own[1],
        "the application's ranges are all free, in order");
  const std::array<vk::PushConstantRange, 2> clash{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 0, 16},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                            16, 16}};
  check(hasError(rg::meshInstancedPipelineLayoutDescription(source, clash),
                 MeshDrawError::invalid_push_range),
        "two ranges that share a stage are refused");
  const std::array<vk::PushConstantRange, 1> beyond{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 64, 80}};
  check(hasError(rg::meshInstancedPipelineLayoutDescription(source, beyond),
                 MeshDrawError::invalid_push_range) &&
            bool(rg::meshInstancedPipelineLayoutDescription(source, beyond, 256)),
        "a range beyond the limit is refused, within a larger limit it is fine");
  check(hasError(rg::meshInstancedPipelineLayoutDescription(
                     std::bit_cast<MeshInstanceSource>(std::uint8_t{0})),
                 MeshDrawError::invalid_request),
        "the pipeline layout needs a source");

  // The pipeline description.
  const auto shape = shapeInfo();
  rg::MeshInstancedPipelineRequest request;
  request.source = source;
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  request.depth_format = vk::Format::eD32Sfloat;
  const auto description = rg::meshInstancedPipelineDescription(shape, request);
  if (check(bool(description), "an instanced description")) {
    check(description->vertex_bindings.size() == 2 &&
              description->vertex_bindings[0] == shape.binding &&
              description->vertex_bindings[1] ==
                  vk::VertexInputBindingDescription{1, 80, vk::VertexInputRate::eInstance},
          "the mesh's binding, then the instance binding with per-instance rate");
    bool attributes_ok = description->vertex_attributes.size() == shape.attributes.size() + 5;
    for (std::size_t i = 0; attributes_ok && i < shape.attributes.size(); ++i)
      attributes_ok = description->vertex_attributes[i] == shape.attributes[i];
    for (std::uint32_t i = 0; attributes_ok && i < 5; ++i)
      attributes_ok =
          description->vertex_attributes[shape.attributes.size() + i].location == 5 + i &&
          description->vertex_attributes[shape.attributes.size() + i].binding == 1;
    check(attributes_ok, "the mesh's attributes, then the instance attributes at 5 to 9");
    check(description->topology == vk::PrimitiveTopology::eTriangleList &&
              description->depth_test_enable && description->depth_write_enable &&
              description->cull_mode == vk::CullModeFlagBits::eBack,
          "topology, depth and cull are those of meshPipelineDescription");
  }
  request.blend = rg::MeshBlend::alpha_blended;
  request.reversed_z = true;
  const auto blended = rg::meshInstancedPipelineDescription(shape, request);
  check(blended && !blended->depth_write_enable &&
            blended->depth_compare_op == vk::CompareOp::eGreater &&
            blended->color_blend_attachments[0].blendEnable == VK_TRUE,
        "the blend and the depth convention are the request's");
  request.blend = rg::MeshBlend::opaque;
  request.reversed_z = false;

  auto bad = request;
  bad.color_format = vk::Format::eUndefined;
  check(hasError(rg::meshInstancedPipelineDescription(shape, bad), MeshDrawError::invalid_request),
        "an undefined colour format");
  bad = request;
  bad.source = std::bit_cast<MeshInstanceSource>(std::uint8_t{0});
  check(hasError(rg::meshInstancedPipelineDescription(shape, bad), MeshDrawError::invalid_request),
        "no source");
  bad = request;
  bad.instance_binding = shape.binding.binding;
  check(hasError(rg::meshInstancedPipelineDescription(shape, bad), MeshDrawError::invalid_request),
        "the instance binding is the mesh's binding");
  bad = request;
  bad.shading = MeshShading::lambert;
  graphics::MeshDrawInfo no_normal = shape;
  no_normal.attributes.erase(no_normal.attributes.begin() + 1);
  check(hasError(rg::meshInstancedPipelineDescription(no_normal, bad),
                 MeshDrawError::missing_attribute),
        "lambert needs the normal, as for a non-instanced draw");
  graphics::MeshDrawInfo clash_info = shape;
  clash_info.attributes.push_back({6, 0, vk::Format::eR32G32Sfloat, 24});
  check(hasError(rg::meshInstancedPipelineDescription(clash_info, request),
                 MeshDrawError::invalid_mesh_info),
        "a mesh attribute at a location the instance attributes use");

  // The instance buffer description.
  const auto buffer = rg::meshInstanceBufferDescription(source, 10);
  check(buffer && buffer->size == 800 && buffer->usage == vk::BufferUsageFlagBits::eVertexBuffer &&
            (buffer->allocation.required_flags & vk::MemoryPropertyFlagBits::eHostVisible),
        "the instance buffer is host-visible vertex storage of capacity * 80");
  check(hasError(rg::meshInstanceBufferDescription(source, 0), MeshDrawError::invalid_request) &&
            hasError(rg::meshInstanceBufferDescription(
                         std::bit_cast<MeshInstanceSource>(std::uint8_t{0}), 1),
                     MeshDrawError::invalid_request),
        "a zero capacity or no source");

  check(hasError(rg::validateMeshInstancedDraw({}), MeshDrawError::null_resource),
        "a default MeshInstancedDrawParams has a null pipeline");
}

void checkDrawArguments() {
  check(hasError(rg::validateMeshDraw({}), rg::MeshDrawError::null_resource),
        "a default MeshDrawParams has a null pipeline");
  const auto code = rg::make_error_code(rg::MeshDrawError::layout_mismatch);
  check(std::string(code.category().name()) == "terreate.integration.rendering_graphics.mesh_draw",
        "the error category name");
  for (int value = 1; value <= static_cast<int>(rg::MeshDrawError::invalid_push_range); ++value) {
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
  checkPlacementData();
  checkInstancing();
  checkDrawArguments();
  if (failures != 0)
    return EXIT_FAILURE;
  std::printf("%s: mesh_shaders=PASS\n", test_name);
  return EXIT_SUCCESS;
}
