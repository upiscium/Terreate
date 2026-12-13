#ifndef TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_SHADERS_HPP
#define TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_SHADERS_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#include <terreate/core/result.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/vector.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

/// The baseline mesh shaders of #287 as offline-compiled SPIR-V, the two data blocks they read
/// (the push constants of one draw and the uniform block of one frame) and CPU functions that
/// fill and mirror them. The GLSL sources are `integrations/rendering-graphics/shaders/mesh.vert`,
/// `mesh_unlit.frag` and `mesh_lambert.frag`; no shader compiler runs at build or run time (see
/// docs/architecture/rendering_graphics.md for how the SPIR-V is made and how drift is detected).
/// Nothing here creates a Vulkan object: the application makes the `graphics::ShaderModule`s and
/// the pipeline (`mesh_draw.hpp` describes them).
///
/// There are two presets and nothing else: no material system, no textures, no PBR (#289).
///
/// - `MeshShading::unlit`: `base_color * vertex colour` (alpha too), no light. The mesh must have
///   the position (location 0).
/// - `MeshShading::lambert`: that colour lit by ONE directional light and a constant ambient term.
///   The mesh must have the position (0) and the normal (1).
///
/// The attribute locations are those of `asset_graphics::defaultMeshAttributeBindings`: position
/// 0, normal 1, texcoord set 0 2, colour set 0 3, tangent 4. Texcoords and tangents are not read
/// (a stream that carries them is fine). The VERTEX COLOUR is explicit, never guessed: the shader
/// blob that reads location 3 is chosen with `vertex_color == true`, and then the mesh MUST have
/// it (a vertex input the pipeline does not provide has no defined value, so
/// `meshPipelineDescription` refuses a pipeline for a mesh without it). With `vertex_color ==
/// false` location 3 is not declared in the shader and is ignored even if the mesh has it.
namespace terreate::integration::rendering_graphics {

/// Where the per-draw data (the model matrix, the normal matrix and the base colour) lives. The
/// application chooses: there is NO default and the value 0 is invalid. The choice selects the
/// vertex shader variant, the descriptor set layout and the push-constant range, and
/// `recordMeshDraw` checks that the layout matches. The fragment shaders do not depend on it.
/// `uniform` is the standard choice (the push constants stay free); the push placements are for an
/// application that prefers them.
///
/// | placement | per-draw data | push constants used | free for the application |
/// | --- | --- | --- | --- |
/// | `push_full` | model, normal matrix, base colour (128 bytes) | bytes 0 to 128 | none |
/// | `push_compact` | model, base colour (80 bytes); the vertex shader derives the normal matrix |
/// bytes 0 to 80 | bytes 80 to the device limit (48 of the guaranteed 128) | | `uniform` | the 128
/// bytes of `push_full` in a uniform buffer with a DYNAMIC offset | none | the whole range |
enum class MeshDataPlacement : std::uint8_t {
  /// All per-draw data in push constants: `MeshPushConstants`, 128 bytes, stages vertex and
  /// fragment. The cheapest per draw, and it leaves no push-constant space.
  push_full = 1,
  /// Model matrix and base colour in push constants (`MeshCompactPushConstants`, 80 bytes, vertex
  /// stage); the vertex shader computes the normal matrix as the inverse transpose of the model's
  /// upper 3x3 for EVERY VERTEX of a lambert draw (a 3x3 inverse per vertex: a measurable cost on
  /// meshes with many vertices; the unlit presets do not compute it). The result can differ from
  /// the CPU `rendering::normalMatrix` in the last bits, and a singular model gives a non-finite
  /// normal instead of an error.
  push_compact,
  /// All per-draw data in a uniform buffer (`MeshDrawUniforms`) bound with a dynamic offset, one
  /// aligned slot per draw (`meshDrawUniformSlotBytes`); no push constants are used.
  uniform,
};

/// The SPIR-V blobs: twelve vertex shaders (one source; the normal and the colour attribute and the
/// placement of the per-draw data each switched by a macro) and one fragment shader per preset.
/// A separate blob per variant (not specialization constants) keeps every shader free of branches
/// and every pipeline a plain `graphics::createGraphicsPipeline` of two modules. The names without
/// a suffix are the `push_full` placement.
enum class MeshShader : std::uint8_t {
  /// position only; outputs the base colour.
  vertex_unlit,
  /// position and colour (location 3); outputs base colour times vertex colour.
  vertex_unlit_color,
  /// position and normal (location 1); outputs the base colour and the world-space normal.
  vertex_lambert,
  /// position, normal and colour; outputs base times vertex colour and the world-space normal.
  vertex_lambert_color,
  /// writes the colour as it is.
  fragment_unlit,
  /// the colour lit by the directional light and the ambient term (reads the frame uniforms).
  fragment_lambert,
  /// The four vertex shaders above for `MeshDataPlacement::push_compact`.
  vertex_unlit_compact,
  vertex_unlit_color_compact,
  vertex_lambert_compact,
  vertex_lambert_color_compact,
  /// The four vertex shaders above for `MeshDataPlacement::uniform`.
  vertex_unlit_uniform,
  vertex_unlit_color_uniform,
  vertex_lambert_uniform,
  vertex_lambert_color_uniform,
};

/// The two presets.
enum class MeshShading : std::uint8_t {
  /// Base colour times vertex colour. No light, no normal.
  unlit,
  /// One directional light, single sided, no falloff or specular, plus a constant ambient term:
  /// `rgb = color.rgb * (ambient + light_color * intensity * max(dot(N, -direction), 0))`.
  lambert,
};

/// The shader locations the presets read (those of `defaultMeshAttributeBindings`).
inline constexpr std::uint32_t mesh_position_location = 0;
inline constexpr std::uint32_t mesh_normal_location = 1;
inline constexpr std::uint32_t mesh_color_location = 3;

/// The entry point name of every blob (`GraphicsPipelineDescription::vertex_entry_point` and
/// `fragment_entry_point`).
inline constexpr const char *mesh_shader_entry_point = "main";

/// The SPIR-V words of `shader`, owned by the library for the whole program (static storage). A
/// value that is not a `MeshShader` enumerator gives an empty span. Pass the span to
/// `graphics::SpirvBinary::fromWords` and `graphics::createShaderModule`.
[[nodiscard]] auto meshShaderSpirv(MeshShader shader) noexcept -> std::span<const std::uint32_t>;

/// The vertex shader of a preset: `unlit` reads position (and colour with `vertex_color`),
/// `lambert` reads position and normal (and colour with `vertex_color`).
/// `placement` selects the variant that reads the per-draw data from where the application put it;
/// a value that is not an enumerator gives the `push_full` shader (the pipeline and layout
/// descriptions refuse it, so a draw never gets that far).
[[nodiscard]] constexpr auto meshVertexShaderFor(MeshShading shading, bool vertex_color,
                                                 MeshDataPlacement placement) noexcept
    -> MeshShader {
  const bool lambert = shading == MeshShading::lambert;
  switch (placement) {
  case MeshDataPlacement::push_compact:
    if (lambert)
      return vertex_color ? MeshShader::vertex_lambert_color_compact
                          : MeshShader::vertex_lambert_compact;
    return vertex_color ? MeshShader::vertex_unlit_color_compact : MeshShader::vertex_unlit_compact;
  case MeshDataPlacement::uniform:
    if (lambert)
      return vertex_color ? MeshShader::vertex_lambert_color_uniform
                          : MeshShader::vertex_lambert_uniform;
    return vertex_color ? MeshShader::vertex_unlit_color_uniform : MeshShader::vertex_unlit_uniform;
  case MeshDataPlacement::push_full:
    break;
  }
  if (lambert)
    return vertex_color ? MeshShader::vertex_lambert_color : MeshShader::vertex_lambert;
  return vertex_color ? MeshShader::vertex_unlit_color : MeshShader::vertex_unlit;
}

/// The fragment shader of a preset.
[[nodiscard]] constexpr auto meshFragmentShaderFor(MeshShading shading) noexcept -> MeshShader {
  return shading == MeshShading::lambert ? MeshShader::fragment_lambert
                                         : MeshShader::fragment_unlit;
}

// ---- The push constants of one draw ---------------------------------------------------------

/// The push-constant block of every mesh shader (stages vertex and fragment, offset 0), the
/// layout of the GLSL block
///
/// ```
/// layout(push_constant) uniform Push {
///   mat4 model; vec4 normal_column0; vec4 normal_column1; vec4 normal_column2; vec4 base_color;
/// } pc;
/// ```
///
/// All members are 16-byte multiples at 16-byte offsets, so the std430-like push-constant layout
/// has no padding other than the explicit `w` of each normal column: 0, 64, 80, 96, 112, total
/// 128 bytes, which is EXACTLY the 128 bytes every device guarantees as `maxPushConstantsSize`
/// (model 64 + normal matrix 48 + base colour 16): in the `push_full` placement a pipeline layout
/// leaves no push-constant space for the application's own ranges; choose `push_compact` (48 bytes
/// free) or `uniform` (all free) when the application needs push constants of its own (see
/// `MeshDataPlacement`).
/// Build it with `meshPushConstants`.
struct MeshPushConstants {
  /// The model matrix, column-major (`geometry::Mat4`): world = model * local.
  std::array<float, 16> model{};
  /// The three columns of the normal matrix (`rendering::normalMatrix(model)`), each as xyz and a
  /// padding `w` of 0: the 3x4 packing of a std140 `mat3`.
  std::array<float, 12> normal{};
  /// The base colour: linear RGBA, multiplied into the vertex colour. Straight (not
  /// premultiplied) alpha.
  std::array<float, 4> base_color{1.0F, 1.0F, 1.0F, 1.0F};
};

static_assert(sizeof(MeshPushConstants) == 128, "MeshPushConstants is 128 bytes");
static_assert(alignof(MeshPushConstants) == 4);
static_assert(offsetof(MeshPushConstants, model) == 0);
static_assert(offsetof(MeshPushConstants, normal) == 64);
static_assert(offsetof(MeshPushConstants, base_color) == 112);
static_assert(std::is_trivially_copyable_v<MeshPushConstants>);
static_assert(std::is_standard_layout_v<MeshPushConstants>);
static_assert(sizeof(MeshPushConstants) <= 128, "within the guaranteed maxPushConstantsSize");

/// The size of `MeshPushConstants` in bytes (the range of `meshPushConstantRanges`).
inline constexpr std::uint32_t mesh_push_constant_bytes = sizeof(MeshPushConstants);

/// The push constants of one draw of a mesh placed by `model` (a world matrix, for example
/// `rendering::toMatrix(transform)`), tinted by `base_color` (linear RGBA, finite).
///
/// The normal matrix is the inverse transpose of the upper-left 3x3 of `model`
/// (`rendering::normalMatrix`), so it follows a non-uniform scale; the shader normalises the
/// result. Errors, all `rendering::RenderingError` unchanged: `non_finite_input` for a NaN or
/// infinite element of `model` or `base_color`; `singular_matrix` when the 3x3 of `model` is
/// singular (a flat or zero scale has no normal matrix, so such a draw cannot be built even for
/// the `unlit` preset).
[[nodiscard]] auto meshPushConstants(const geometry::Mat4 &model,
                                     const std::array<float, 4> &base_color)
    -> terreate::Result<MeshPushConstants>;

/// The same for a `rendering::Transform`: `rendering::validate(transform)` first (its error is
/// returned unchanged), then `rendering::toMatrix`.
[[nodiscard]] auto meshPushConstants(const rendering::Transform &model,
                                     const std::array<float, 4> &base_color)
    -> terreate::Result<MeshPushConstants>;

// ---- The other placements of the per-draw data ------------------------------------------------

/// The push-constant block of `MeshDataPlacement::push_compact` (stage vertex, offset 0), the
/// layout of the GLSL block `{ mat4 model; vec4 base_color; }`: the model matrix at 0 and the base
/// colour at 64, 80 bytes. The bytes from 80 to the device's `maxPushConstantsSize` (48 of the
/// guaranteed 128) are the application's. There is no normal matrix: the vertex shader computes it.
/// Build it with `meshCompactPushConstants`.
struct MeshCompactPushConstants {
  /// The model matrix, column-major: world = model * local.
  std::array<float, 16> model{};
  /// The base colour: linear RGBA, straight alpha.
  std::array<float, 4> base_color{1.0F, 1.0F, 1.0F, 1.0F};
};

static_assert(sizeof(MeshCompactPushConstants) == 80, "MeshCompactPushConstants is 80 bytes");
static_assert(offsetof(MeshCompactPushConstants, model) == 0);
static_assert(offsetof(MeshCompactPushConstants, base_color) == 64);
static_assert(std::is_trivially_copyable_v<MeshCompactPushConstants>);
static_assert(std::is_standard_layout_v<MeshCompactPushConstants>);

/// The size of `MeshCompactPushConstants` in bytes.
inline constexpr std::uint32_t mesh_compact_push_constant_bytes = sizeof(MeshCompactPushConstants);

/// The compact push constants of one draw. Only finiteness is checked (`non_finite_input` for a NaN
/// or infinity in `model` or `base_color`): the normal matrix is computed on the GPU, so a singular
/// model is not an error here.
[[nodiscard]] auto meshCompactPushConstants(const geometry::Mat4 &model,
                                            const std::array<float, 4> &base_color)
    -> terreate::Result<MeshCompactPushConstants>;

/// The same for a `rendering::Transform` (`rendering::validate` first, error unchanged).
[[nodiscard]] auto meshCompactPushConstants(const rendering::Transform &model,
                                            const std::array<float, 4> &base_color)
    -> terreate::Result<MeshCompactPushConstants>;

/// The per-draw uniform block of `MeshDataPlacement::uniform` (set 0, binding 1, std140, stage
/// vertex, bound with a dynamic offset), the layout of the GLSL block
/// `{ mat4 model; vec4 normal_column0; vec4 normal_column1; vec4 normal_column2; vec4 base_color;
/// }`. std140 gives the offsets 0, 64, 80, 96, 112 and the size 128, the same bytes as
/// `MeshPushConstants`, so one builder (`meshPushConstants`) fills both.
using MeshDrawUniforms = MeshPushConstants;

/// The size of `MeshDrawUniforms` in bytes (the range of the descriptor of binding 1).
inline constexpr std::uint32_t mesh_draw_uniform_bytes = sizeof(MeshDrawUniforms);

/// The distance in bytes between two slots of the per-draw uniform buffer:
/// `mesh_draw_uniform_bytes` rounded up to `min_uniform_buffer_offset_alignment`, the device limit
/// `VkPhysicalDeviceLimits::minUniformBufferOffsetAlignment` (the dynamic offset of every draw must
/// be a multiple of it, so a slot may not start anywhere else). `invalid_request`-like input is
/// refused with `MeshDrawError::invalid_request`: an alignment of 0 or one that is not a power of
/// two. The slot of draw `i` starts at the offset `i * slot_bytes`.
[[nodiscard]] auto meshDrawUniformSlotBytes(std::uint32_t min_uniform_buffer_offset_alignment)
    -> terreate::Result<std::uint32_t>;

/// The bytes of the per-draw uniform buffer for `slot_count` slots (`slot_count * slot_bytes`,
/// the last slot needs only `mesh_draw_uniform_bytes` but the whole slot is counted); an error for
/// a zero count, a zero slot size or an overflow (`MeshDrawError::invalid_request`).
[[nodiscard]] auto meshDrawUniformBufferBytes(std::uint32_t slot_count, std::uint32_t slot_bytes)
    -> terreate::Result<std::uint64_t>;

/// Copies `draw` into the slot `slot_index` of `storage` (the mapped memory of the per-draw buffer,
/// or any byte range of `slot_count * slot_bytes`): at the offset `slot_index * slot_bytes`, the
/// `mesh_draw_uniform_bytes` bytes of the block; the padding up to the next slot is not written.
/// `MeshDrawError::buffer_range_out_of_bounds` when the slot does not lie inside `storage`, or
/// `slot_bytes` is smaller than a block.
[[nodiscard]] auto packMeshDrawUniformSlot(std::span<std::byte> storage, std::uint32_t slot_index,
                                           std::uint32_t slot_bytes, const MeshDrawUniforms &draw)
    -> terreate::Result<void>;

// ---- The uniform block of one frame ---------------------------------------------------------

/// The per-frame uniform block (set 0, binding 0, std140, stages vertex and fragment), the layout
/// of the GLSL block
///
/// ```
/// layout(set = 0, binding = 0, std140) uniform Frame {
///   mat4 view_projection; vec4 light_direction; vec4 light_color; vec4 ambient;
/// } frame;
/// ```
///
/// std140 gives a `mat4` the offset 0 and 64 bytes and every `vec4` 16 bytes: offsets 0, 64, 80,
/// 96, total 112 bytes (a multiple of 16, so an array of blocks needs no extra padding other than
/// the device's `minUniformBufferOffsetAlignment`). The structure below is that layout exactly
/// (`static_assert`ed). Build it with `meshFrameUniforms`.
struct MeshFrameUniforms {
  /// `P * V`, column-major, for the clip space of the View it was made from.
  std::array<float, 16> view_projection{};
  /// xyz: the world-space direction the light TRAVELS (`DirectionalLight::direction`, unit
  /// length); w: 0.
  std::array<float, 4> light_direction{0.0F, 0.0F, -1.0F, 0.0F};
  /// rgb: the light's linear colour; w: its intensity (lux, a plain scale in the lambert shader).
  std::array<float, 4> light_color{};
  /// rgb: a constant ambient colour added to every lit surface; w: 0.
  std::array<float, 4> ambient{};
};

static_assert(sizeof(MeshFrameUniforms) == 112, "MeshFrameUniforms is 112 bytes");
static_assert(alignof(MeshFrameUniforms) == 4);
static_assert(offsetof(MeshFrameUniforms, view_projection) == 0);
static_assert(offsetof(MeshFrameUniforms, light_direction) == 64);
static_assert(offsetof(MeshFrameUniforms, light_color) == 80);
static_assert(offsetof(MeshFrameUniforms, ambient) == 96);
static_assert(std::is_trivially_copyable_v<MeshFrameUniforms>);
static_assert(std::is_standard_layout_v<MeshFrameUniforms>);

/// The size of `MeshFrameUniforms` in bytes (the size of the buffer of
/// `meshFrameBufferDescription`).
inline constexpr std::uint32_t mesh_frame_uniform_bytes = sizeof(MeshFrameUniforms);

/// The uniform block of one frame: `rendering::viewProjection(view)`, `light` and `ambient`.
/// The unlit preset reads only the view-projection; the light and the ambient colour are still
/// validated (pass `DirectionalLight{}` and a zero ambient when none is wanted).
///
/// Errors, all `rendering::RenderingError` unchanged: `non_finite_input` for a NaN or infinite
/// element of `view.view` or `view.projection` or of `ambient`; `invalid_light_value` or
/// `invalid_light_direction` from `rendering::validate(light)`; `invalid_light_value` for an
/// ambient component below 0.
[[nodiscard]] auto meshFrameUniforms(const rendering::View &view,
                                     const rendering::DirectionalLight &light,
                                     const geometry::Vec3 &ambient)
    -> terreate::Result<MeshFrameUniforms>;

// ---- The maths of the lambert shader on the CPU -----------------------------------------------

/// The lambert shader's `max(dot(N, -light_direction), 0)` for a UNIT world-space normal.
[[nodiscard]] constexpr auto meshNormalDotLight(const MeshFrameUniforms &frame,
                                                const geometry::Vec3 &unit_normal) noexcept
    -> float {
  const float dot =
      -((unit_normal[0] * frame.light_direction[0]) + (unit_normal[1] * frame.light_direction[1]) +
        (unit_normal[2] * frame.light_direction[2]));
  return std::max(dot, 0.0F);
}

/// The colour the lambert preset writes for a surface of `color` (base times vertex colour, linear
/// RGBA) whose unit world-space normal is `unit_normal`: the formula of mesh_lambert.frag in the
/// same order of float operations, so that a test or a custom shader can be compared with it.
[[nodiscard]] constexpr auto meshLambertColor(const MeshFrameUniforms &frame,
                                              const std::array<float, 4> &color,
                                              const geometry::Vec3 &unit_normal) noexcept
    -> std::array<float, 4> {
  const float n_dot_l = meshNormalDotLight(frame, unit_normal);
  std::array<float, 4> out{};
  for (std::size_t c = 0; c < 3; ++c) {
    const float light = frame.ambient[c] + (frame.light_color[c] * frame.light_color[3] * n_dot_l);
    out[c] = color[c] * light;
  }
  out[3] = color[3];
  return out;
}

} // namespace terreate::integration::rendering_graphics

#endif // TERREATE_INTEGRATION_RENDERING_GRAPHICS_MESH_SHADERS_HPP
