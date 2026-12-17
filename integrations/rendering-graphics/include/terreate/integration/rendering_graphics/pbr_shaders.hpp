#ifndef TERREATE_INTEGRATION_RENDERING_GRAPHICS_PBR_SHADERS_HPP
#define TERREATE_INTEGRATION_RENDERING_GRAPHICS_PBR_SHADERS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <system_error>
#include <type_traits>

#include <terreate/core/result.hpp>
#include <terreate/graphics/specialization.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/view.hpp>

/// The PBR preset of #289 (part 2) as offline-compiled SPIR-V, the three data blocks its shaders
/// read (the material of set 1, the environment of set 2, the frame of set 0) and CPU functions
/// that fill and mirror them. The GLSL sources are `integrations/rendering-graphics/shaders/
/// pbr.vert` and `pbr.frag`; no shader compiler runs at build or run time (see
/// docs/architecture/rendering_graphics.md, "The PBR preset", for the model, the binding tables and
/// how the SPIR-V is made and checked for drift). Nothing here creates a Vulkan object: the
/// application makes the `graphics::ShaderModule`s and the pipeline (`pbr_draw.hpp` describes
/// them), the buffers and the descriptor sets.
///
/// Nothing in this header has a hidden default that uploads, loads or decides: a material is a
/// `rendering::Material` the application owns, and `packPbrMaterial` only converts it to the bytes
/// of a uniform block.
namespace terreate::integration::rendering_graphics {

/// Errors of the PBR preset (category `terreate.integration.rendering_graphics.pbr`). The errors of
/// Rendering (`rendering::validate(Material)`, a non-finite input) and Graphics that these
/// functions call are returned unchanged, and the shared parts of a draw report the
/// `MeshDrawError` values of `mesh_draw.hpp`.
enum class PbrError : std::uint8_t {
  /// A request or an argument is not usable: an undefined colour format, a value that is not an
  /// enumerator, a mip count of 0.
  invalid_request = 1,
  /// The PBR preset supports `MeshDataPlacement::uniform` only: `push_full` and `push_compact`
  /// (and the value 0, "not chosen") are refused with this error.
  unsupported_placement,
  /// A material texture slot reads a texture coordinate set that the preset does not provide (the
  /// preset reads set 0, location 2); see `PbrPackOptions::texcoord_set_count`.
  unsupported_texcoord_set,
  /// The preset reads an attribute the mesh does not have, or has in another format: position
  /// first texcoord set (2) float32 with two to four, the tangent (4, when the variant has it)
  /// float32 with four. (Position, normal and colour report `MeshDrawError::missing_attribute`.)
  missing_attribute,
  /// A resource (a buffer, an image, a view, a sampler, a descriptor set, a layout, a pipeline) is
  /// null or moved-from.
  null_resource,
  /// A texture slot of a material names an index that is outside the application's table.
  invalid_texture_index,
  /// A pipeline layout is not the one of the PBR descriptions: set 1 is not the material set layout
  /// or set 2 is not the environment set layout (set 0 and the push constants report
  /// `MeshDrawError::layout_mismatch`).
  layout_mismatch,
  /// A buffer is too small for the block, or a range is beyond it.
  buffer_range_out_of_bounds,
  /// The pipeline is not one of `pbrPipelineDescription`: its fragment stage lacks the
  /// specialization
  /// constants of `PbrVariant`.
  pipeline_mismatch,
  /// The lighting mode (`PbrLighting`) does not agree with what is given with it: the environment
  /// set is given in the `directional_ambient` mode or missing in the `directional_ibl` mode, or
  /// the pipeline was made for the other mode.
  lighting_mismatch,
};

[[nodiscard]] auto pbr_error_category() noexcept -> const std::error_category &;
[[nodiscard]] auto make_error_code(PbrError error) noexcept -> std::error_code;

// ---- The SPIR-V blobs
// -----------------------------------------------------------------------------

/// The SPIR-V blobs of the PBR preset: four vertex shaders (one source, the colour and the tangent
/// input each switched by a macro; a vertex input that the pipeline does not provide has no defined
/// value, and a specialization constant cannot remove a declaration, so these two stay separate
/// blobs) and TWO fragment shaders of one source, one per lighting mode (`PbrLighting`; the mode
/// decides which resources the shader declares, which a constant cannot change), whose other
/// variants are specialization constants (`PbrVariant`). The vertex shaders read the per-draw data
/// from the `uniform` placement only.
enum class PbrShader : std::uint8_t {
  /// position (0), normal (1), texcoord set 0 (2).
  vertex_pbr,
  /// and the colour (3).
  vertex_pbr_color,
  /// and the tangent (4).
  vertex_pbr_tangent,
  /// and both.
  vertex_pbr_tangent_color,
  /// the metallic-roughness model, one directional light and image-based lighting
  /// (`PbrLighting::directional_ibl`; sets 0, 1 and 2).
  fragment_pbr,
  /// the same model, one directional light and a constant ambient colour, no image-based lighting
  /// (`PbrLighting::directional_ambient`; sets 0 and 1, the shader has no set 2).
  fragment_pbr_ambient,
};

/// How the surface is lit besides the one directional light. REQUIRED: 0 is invalid, there is no
/// default (`PbrError::invalid_request` from the functions that take it). The mode decides the
/// fragment shader (`pbrFragmentShader`), the descriptor sets of the pipeline layout (two or three:
/// `pbrDescriptorSetCount`) and what `recordPbrDraw` binds.
enum class PbrLighting : std::uint8_t {
  /// The directional light plus image-based lighting: the diffuse term from the SH9 irradiance and
  /// the specular term from the prefiltered cube and the BRDF table (set 2), plus the constant
  /// ambient colour of the frame block.
  directional_ibl = 1,
  /// The directional light plus the constant ambient colour of the frame block (`ambient` of
  /// `MeshFrameUniforms`) and nothing else: no environment, no set 2, no IBL resource at all. A
  /// metal (no diffuse colour) is then lit by the light's specular lobe only and is black where
  /// that lobe is absent.
  directional_ambient,
};

/// True for the two enumerators.
[[nodiscard]] constexpr auto validPbrLighting(PbrLighting lighting) noexcept -> bool {
  return lighting == PbrLighting::directional_ibl || lighting == PbrLighting::directional_ambient;
}

/// The number of descriptor sets of a pipeline layout of the mode: 3 for `directional_ibl` (frame,
/// material, environment), 2 for `directional_ambient` (frame, material); 0 for a value that is
/// not an enumerator.
[[nodiscard]] constexpr auto pbrDescriptorSetCount(PbrLighting lighting) noexcept -> std::uint32_t {
  switch (lighting) {
  case PbrLighting::directional_ibl:
    return 3;
  case PbrLighting::directional_ambient:
    return 2;
  }
  return 0;
}

/// The shader locations the preset reads (those of `defaultMeshAttributeBindings`).
inline constexpr std::uint32_t pbr_texcoord_location = 2;
inline constexpr std::uint32_t pbr_tangent_location = 4;
// The position (0), normal (1) and colour (3) locations are `mesh_position_location`,
// `mesh_normal_location` and `mesh_color_location` of mesh_shaders.hpp.

/// The SPIR-V words of `shader`, owned by the library for the whole program (static storage). A
/// value that is not a `PbrShader` enumerator gives an empty span.
[[nodiscard]] auto pbrShaderSpirv(PbrShader shader) noexcept -> std::span<const std::uint32_t>;

/// The vertex shader that reads the colour (location 3) when `vertex_color` and the tangent
/// (location 4) when `tangent`; position, normal and the first texcoord set are always read.
[[nodiscard]] constexpr auto pbrVertexShaderFor(bool vertex_color, bool tangent) noexcept
    -> PbrShader {
  if (tangent)
    return vertex_color ? PbrShader::vertex_pbr_tangent_color : PbrShader::vertex_pbr_tangent;
  return vertex_color ? PbrShader::vertex_pbr_color : PbrShader::vertex_pbr;
}

/// The fragment shader of `lighting`. A value that is not an enumerator gives a value that is not
/// a `PbrShader` enumerator either (`createPbrShaderModule` then reports
/// `PbrError::invalid_request`): there is no default mode.
[[nodiscard]] constexpr auto pbrFragmentShader(PbrLighting lighting) noexcept -> PbrShader {
  switch (lighting) {
  case PbrLighting::directional_ibl:
    return PbrShader::fragment_pbr;
  case PbrLighting::directional_ambient:
    return PbrShader::fragment_pbr_ambient;
  }
  return static_cast<PbrShader>(255);
}

// ---- The variant: specialization constants of the fragment shader
// --------------------------------

/// The constant ids of the fragment shader's specialization constants. Each value is 4 bytes
/// (`uint` or `bool`, a `VkBool32`).
inline constexpr std::uint32_t pbr_spec_alpha_mode = 0;
inline constexpr std::uint32_t pbr_spec_double_sided = 1;
inline constexpr std::uint32_t pbr_spec_unlit = 2;
inline constexpr std::uint32_t pbr_spec_has_tangent = 3;
/// The lighting mode (`PbrLighting` as its integer value). NO shader declares this constant (the
/// mode is the choice of the fragment blob, `pbrFragmentShader`); the entry is in the description
/// so that `validatePbrDraw` can read the mode a pipeline was made for. A map entry for an id the
/// shader does not declare has no effect on the pipeline (Vulkan ignores it).
inline constexpr std::uint32_t pbr_spec_lighting = 4;

/// What a pipeline of the preset is specialized for: the choices that change the pipeline state or
/// the code and not just the data of a material. The per-slot "has a texture" flags are NOT here:
/// they are in the material block (`PbrMaterialUniforms`), so a material that has or lacks a
/// texture needs no other pipeline (the default texture a slot without one is bound to is correct
/// to sample anyway, and the flag lets the shader skip the fetch). A pipeline is needed per
/// distinct `PbrVariant`, vertex layout, attachment format and `MeshBlend`.
struct PbrVariant {
  /// `opaque` (alpha written as 1), `mask` (discard below `Material::alpha_cutoff`, alpha 1) or
  /// `blend` (alpha written as it is: the pipeline description picks the straight-alpha blend
  /// preset). Required: 0 is invalid.
  rendering::AlphaMode alpha_mode{};
  /// `Material::double_sided`: no culling in the pipeline and the shader flips the normal (and the
  /// tangent frame) of a back face.
  bool double_sided = false;
  /// `Material::unlit` (`KHR_materials_unlit`): the shader writes base colour times vertex colour,
  /// no lighting and no emission, in the SAME shader blob (a branch on a constant, not another
  /// shader).
  bool unlit = false;
  /// The mesh has a tangent (location 4): the vertex blob that reads it is used and the normal map
  /// takes its tangent frame from it; without it the frame is derived from screen-space
  /// derivatives. Selects the vertex blob (`pbrVertexShaderFor`) and the constant.
  bool tangent = false;
  /// The mesh's colour (location 3) is multiplied into the base colour: selects the vertex blob
  /// (`pbrVertexShaderFor`); not a specialization constant.
  bool vertex_color = false;
  /// How the surface is lit besides the directional light (`PbrLighting`): selects the fragment
  /// blob (`pbrFragmentShader`) and the number of descriptor sets of the layout. Required: 0 is
  /// invalid.
  PbrLighting lighting{};
  [[nodiscard]] friend bool operator==(const PbrVariant &, const PbrVariant &) = default;
};

/// The variant of `material`: its alpha mode, `double_sided` and `unlit`; `tangent` and
/// `vertex_color` are about the MESH and `lighting` about the application's lighting, so the
/// application states them (there is no default lighting).
[[nodiscard]] constexpr auto pbrVariantOf(const rendering::Material &material, bool tangent,
                                          bool vertex_color, PbrLighting lighting) noexcept
    -> PbrVariant {
  return PbrVariant{
      material.alpha_mode, material.double_sided, material.unlit, tangent, vertex_color, lighting};
}

/// The specialization constants of the fragment shader for `variant`: five entries (ids
/// `pbr_spec_*`, 4 bytes each; `bool` as 0 or 1; the fifth is the lighting mode, which no shader
/// declares) in a plain editable `graphics::SpecializationDescription`.
/// `PbrError::invalid_request` for an `alpha_mode` or a `lighting` that is not an enumerator.
[[nodiscard]] auto pbrSpecialization(const PbrVariant &variant)
    -> terreate::Result<graphics::SpecializationDescription>;

// ---- The uniform block of one frame -------------------------------------------------------------

/// The per-frame block of the PBR shaders (set 0, binding 0, std140, stages vertex and fragment):
/// `MeshFrameUniforms` (the view-projection, the directional light, the ambient colour: offsets 0,
/// 64, 80, 96) followed by the camera position the specular term needs (offset 112), 128 bytes, a
/// multiple of 16 so an array of blocks needs only the device's alignment.
///
/// The set layout and the binding are those of `meshFrameDescriptorSetLayoutDescription(uniform)`,
/// unchanged; only the buffer is larger (`pbrFrameBufferDescription`): a buffer of the 112 bytes of
/// `MeshFrameUniforms` is too small for this block.
struct PbrFrameUniforms {
  MeshFrameUniforms mesh{};
  /// xyz: the eye position in world space; w: 1.
  std::array<float, 4> camera_position{0.0F, 0.0F, 0.0F, 1.0F};
};

static_assert(sizeof(PbrFrameUniforms) == 128, "PbrFrameUniforms is 128 bytes");
static_assert(alignof(PbrFrameUniforms) == 4);
static_assert(offsetof(PbrFrameUniforms, mesh) == 0);
static_assert(offsetof(PbrFrameUniforms, camera_position) == 112);
static_assert(std::is_trivially_copyable_v<PbrFrameUniforms>);
static_assert(std::is_standard_layout_v<PbrFrameUniforms>);

/// The size of `PbrFrameUniforms` in bytes.
inline constexpr std::uint32_t pbr_frame_uniform_bytes = sizeof(PbrFrameUniforms);

/// The frame block of `view`, `light` and `ambient` (`meshFrameUniforms`, whose errors are returned
/// unchanged) and the camera position, the translation of the inverse of `view.view`
/// (`geometry::invertAffine`, whose errors are returned unchanged).
[[nodiscard]] auto pbrFrameUniforms(const rendering::View &view,
                                    const rendering::DirectionalLight &light,
                                    const geometry::Vec3 &ambient)
    -> terreate::Result<PbrFrameUniforms>;

// ---- The material block
// ---------------------------------------------------------------------------

/// The texture slots of a material, in the order of the array `PbrMaterialUniforms::slots` and of
/// the bindings 1 to 5 of the material set (slot `i` is binding `i + 1`).
enum class PbrSlot : std::uint8_t {
  base_color = 0,
  metallic_roughness,
  normal,
  occlusion,
  emissive,
};
inline constexpr std::size_t pbr_slot_count = 5;

/// The binding of the material block in set 1; the textures follow at `1 + PbrSlot`.
inline constexpr std::uint32_t pbr_material_uniform_binding = 0;
/// The binding of texture slot `slot` in set 1.
[[nodiscard]] constexpr auto pbrTextureBinding(PbrSlot slot) noexcept -> std::uint32_t {
  return 1U + static_cast<std::uint32_t>(slot);
}

/// One texture slot of the material block, the layout of the GLSL struct
/// `{ uvec4 info; vec4 row0; vec4 row1; }`, 48 bytes (std140: three 16-byte members).
struct PbrSlotUniforms {
  /// x: 1 when the slot has a texture, 0 otherwise (then the factor alone applies); y: the
  /// texture coordinate set (`rendering::effectiveTexcoord`); zw: 0.
  std::array<std::uint32_t, 4> info{};
  /// The first row of the 2x3 KHR_texture_transform matrix (translation times rotation times
  /// scale): (m00, m01, tx, 0); the sampled u is the dot product of the row with (u, v, 1). The
  /// identity is (1, 0, 0, 0).
  std::array<float, 4> row0{1.0F, 0.0F, 0.0F, 0.0F};
  /// The second row: (m10, m11, ty, 0). The identity is (0, 1, 0, 0).
  std::array<float, 4> row1{0.0F, 1.0F, 0.0F, 0.0F};
};

static_assert(sizeof(PbrSlotUniforms) == 48, "PbrSlotUniforms is 48 bytes");
static_assert(offsetof(PbrSlotUniforms, info) == 0);
static_assert(offsetof(PbrSlotUniforms, row0) == 16);
static_assert(offsetof(PbrSlotUniforms, row1) == 32);
static_assert(std::is_trivially_copyable_v<PbrSlotUniforms>);
static_assert(std::is_standard_layout_v<PbrSlotUniforms>);

/// The material block (set 1, binding 0, std140, stage fragment), the layout of the GLSL block
///
/// ```
/// layout(set = 1, binding = 0, std140) uniform Material {
///   vec4 base_color_factor; vec4 emissive; vec4 factors; vec4 alpha; uvec4 modes;
///   Slot slots[5];
/// } material;
/// ```
///
/// Offsets 0, 16, 32, 48, 64 and the slots at 80 (stride 48), total 320 bytes. Build it with
/// `packPbrMaterial`.
struct PbrMaterialUniforms {
  /// `Material::base_color_factor` (linear RGBA).
  std::array<float, 4> base_color_factor{1.0F, 1.0F, 1.0F, 1.0F};
  /// rgb: `emissive_factor * emissive_strength` (KHR_materials_emissive_strength folded in, so it
  /// can exceed 1); w: 0.
  std::array<float, 4> emissive{};
  /// x: `metallic_factor`, y: `roughness_factor`, z: `normal_scale`, w: `occlusion_strength`.
  std::array<float, 4> factors{1.0F, 1.0F, 1.0F, 1.0F};
  /// x: `alpha_cutoff` (read for `mask` only); yzw: 0.
  std::array<float, 4> alpha{0.5F, 0.0F, 0.0F, 0.0F};
  /// x: the alpha mode (1 opaque, 2 mask, 3 blend: the values of `rendering::AlphaMode`), y:
  /// `double_sided`, z: `unlit`, w: 0. INFORMATION for a custom shader: the preset's pipeline
  /// decides these through its specialization constants (`PbrVariant`), not through this block.
  std::array<std::uint32_t, 4> modes{};
  /// The five texture slots in the order of `PbrSlot`.
  std::array<PbrSlotUniforms, pbr_slot_count> slots{};
};

static_assert(sizeof(PbrMaterialUniforms) == 320, "PbrMaterialUniforms is 320 bytes");
static_assert(alignof(PbrMaterialUniforms) == 4);
static_assert(offsetof(PbrMaterialUniforms, base_color_factor) == 0);
static_assert(offsetof(PbrMaterialUniforms, emissive) == 16);
static_assert(offsetof(PbrMaterialUniforms, factors) == 32);
static_assert(offsetof(PbrMaterialUniforms, alpha) == 48);
static_assert(offsetof(PbrMaterialUniforms, modes) == 64);
static_assert(offsetof(PbrMaterialUniforms, slots) == 80);
static_assert(std::is_trivially_copyable_v<PbrMaterialUniforms>);
static_assert(std::is_standard_layout_v<PbrMaterialUniforms>);

/// The size of `PbrMaterialUniforms` in bytes (the size of the buffer of
/// `pbrMaterialBufferDescription`).
inline constexpr std::uint32_t pbr_material_uniform_bytes = sizeof(PbrMaterialUniforms);

/// What `packPbrMaterial` accepts beyond the preset's own limits.
struct PbrPackOptions {
  /// How many texture coordinate sets the SHADER reads. The preset shader reads set 0 only (the
  /// location 2 of the default mesh bindings), so the default is 1 and a slot that reads set 1 or
  /// above is refused with `PbrError::unsupported_texcoord_set` instead of being sampled with the
  /// wrong coordinates. A custom shader that has more sets raises it: the set index is in the block
  /// (`PbrSlotUniforms::info`).
  std::uint32_t texcoord_set_count = 1;
};

/// The material block of `material`: `rendering::validate(material)` first (its error is returned
/// unchanged), then the texture sets (`PbrError::unsupported_texcoord_set`), then the numbers as
/// documented on `PbrMaterialUniforms`. A slot without a texture has `info.x == 0` and the identity
/// transform. A slot's transform becomes the rows of `M = T(offset) * R(rotation) * S(scale)`
/// (counter-clockwise rotation about the origin, as `rendering::TextureTransform` defines it):
///
/// ```
/// row0 = (cos(r) * sx, -sin(r) * sy, tx, 0)
/// row1 = (sin(r) * sx,  cos(r) * sy, ty, 0)
/// ```
///
/// `base_color_factor` is not multiplied by anything: the per-draw tint of `MeshDrawUniforms` and
/// the vertex colour multiply in the shader. Pure.
[[nodiscard]] auto packPbrMaterial(const rendering::Material &material,
                                   const PbrPackOptions &options = {})
    -> terreate::Result<PbrMaterialUniforms>;

// ---- The environment block
// ------------------------------------------------------------------------

/// The environment block (set 2, binding 0, std140, stage fragment), the layout of the GLSL block
/// `{ vec4 sh[9]; vec4 rotation0; vec4 rotation1; vec4 rotation2; vec4 params; }`: the SH9
/// irradiance at 0 (nine `vec4`, stride 16), the three rows of the rotation at 144, 160, 176, and
/// the parameters at 192, 208 bytes. Build it with `pbrIblUniforms`.
struct PbrIblUniforms {
  /// Element `k` is `(red_k, green_k, blue_k, 0)`: the cosine-convolved IRRADIANCE `E(n)` (not `E /
  /// pi`), the layout of `asset_graphics::GpuSh9` (copy its `coefficients`).
  std::array<std::array<float, 4>, 9> sh{};
  /// The rows of `IblData::rotation` (row-major, `d_env = R * d_world`): xyz used, w 0.
  std::array<float, 4> rotation0{1.0F, 0.0F, 0.0F, 0.0F};
  std::array<float, 4> rotation1{0.0F, 1.0F, 0.0F, 0.0F};
  std::array<float, 4> rotation2{0.0F, 0.0F, 1.0F, 0.0F};
  /// x: `IblData::intensity` (multiplied into both the diffuse and the specular environment term);
  /// y: the number of mips of the specular cube (the lookup uses `roughness * (mip_count - 1)`);
  /// zw: 0.
  std::array<float, 4> params{1.0F, 1.0F, 0.0F, 0.0F};
};

static_assert(sizeof(PbrIblUniforms) == 208, "PbrIblUniforms is 208 bytes");
static_assert(alignof(PbrIblUniforms) == 4);
static_assert(offsetof(PbrIblUniforms, sh) == 0);
static_assert(offsetof(PbrIblUniforms, rotation0) == 144);
static_assert(offsetof(PbrIblUniforms, rotation1) == 160);
static_assert(offsetof(PbrIblUniforms, rotation2) == 176);
static_assert(offsetof(PbrIblUniforms, params) == 192);
static_assert(std::is_trivially_copyable_v<PbrIblUniforms>);
static_assert(std::is_standard_layout_v<PbrIblUniforms>);

/// The size of `PbrIblUniforms` in bytes.
inline constexpr std::uint32_t pbr_ibl_uniform_bytes = sizeof(PbrIblUniforms);

/// The environment block from the packed SH9 coefficients (`GpuSh9::coefficients`; Asset is not
/// included here, so the application passes the array), the rotation (`IblData::rotation`,
/// row-major, narrowed to float), the intensity and the number of specular mips. Errors:
/// `rendering::RenderingError::non_finite_input` for a NaN or infinity anywhere,
/// `PbrError::invalid_request` for a negative intensity or a mip count of 0. The rotation is not
/// checked to be a rotation (Asset's `validate(IblData)` does that).
[[nodiscard]] auto pbrIblUniforms(const std::array<std::array<float, 4>, 9> &sh,
                                  const std::array<double, 9> &rotation, double intensity,
                                  std::uint32_t specular_mip_count)
    -> terreate::Result<PbrIblUniforms>;

} // namespace terreate::integration::rendering_graphics

namespace std {
/// Lets PbrError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::rendering_graphics::PbrError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_RENDERING_GRAPHICS_PBR_SHADERS_HPP
