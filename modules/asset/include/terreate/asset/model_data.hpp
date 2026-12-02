#ifndef TERREATE_ASSET_MODEL_DATA_HPP
#define TERREATE_ASSET_MODEL_DATA_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

#include <terreate/asset/image_data.hpp>
#include <terreate/asset/ktx2.hpp>
#include <terreate/asset/mesh_data.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// How a sampler filters a texture when magnifying or minifying.
enum class SamplerFilter : std::uint8_t {
  /// The nearest texel.
  nearest,
  /// Linear interpolation of neighboring texels.
  linear,
};

/// How a sampler selects between mip levels.
enum class SamplerMipmapMode : std::uint8_t {
  /// Mip levels are not used (the base level is sampled).
  none,
  /// The nearest mip level.
  nearest,
  /// Linear interpolation between two mip levels.
  linear,
};

/// How a sampler treats texture coordinates outside 0..1.
enum class SamplerWrap : std::uint8_t {
  /// The coordinate wraps around.
  repeat,
  /// The coordinate wraps around, mirrored on every other repetition.
  mirrored_repeat,
  /// The coordinate is clamped to the edge texel.
  clamp_to_edge,
};

/// A CPU-side description of how a texture is sampled. It holds no GPU
/// object; the consumer maps the enumerators to its backend.
struct SamplerData {
  /// The filter used when the texture is minified.
  SamplerFilter min_filter = SamplerFilter::linear;
  /// The filter used when the texture is magnified.
  SamplerFilter mag_filter = SamplerFilter::linear;
  /// How mip levels are selected.
  SamplerMipmapMode mipmap_mode = SamplerMipmapMode::linear;
  /// Wrapping along u (the horizontal texture axis).
  SamplerWrap wrap_u = SamplerWrap::repeat;
  /// Wrapping along v (the vertical texture axis).
  SamplerWrap wrap_v = SamplerWrap::repeat;

  /// Samplers are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const SamplerData &, const SamplerData &) = default;
};

/// A texture: up to two image sources and an optional sampler. Indices are into
/// ModelData::images, ModelData::compressed_images and ModelData::samplers.
///
/// A valid texture has at least one source: `image`, `compressed_image`, or both. With both (a glTF
/// texture that has a PNG/JPEG source and a `KHR_texture_basisu` KTX2 source), the file offers the
/// image as the fallback and the compressed source as the preferred one; which to use is the
/// application's choice (a GPU that supports a block-compressed format takes the compressed source,
/// any other takes the image). A texture whose only source is a compressed image has no
/// `ImageData`: using it needs an explicit transcode step (#325).
struct TextureData {
  /// Index into ModelData::images, or none when the texture has only a compressed source (or when
  /// the decoder did not decode the fallback image, which it reports in `unsupported`).
  std::optional<std::size_t> image;
  /// Index into ModelData::samplers, or none for the consumer's default
  /// sampling.
  std::optional<std::size_t> sampler;
  /// Index into ModelData::compressed_images, or none. The KTX2 file is parsed, not transcoded.
  std::optional<std::size_t> compressed_image;

  /// Textures are equal when image, sampler and compressed_image are equal.
  [[nodiscard]] friend bool operator==(const TextureData &, const TextureData &) = default;
};

/// A 2D transform of texture coordinates (glTF `KHR_texture_transform`, #476). A consumer
/// applies it to the coordinates of the texture reference's set before sampling: the
/// coordinate is scaled, then rotated, then translated, i.e. `uv' = T(offset) * R(rotation) *
/// S(scale) * uv`, with the rotation counter-clockwise in radians about the origin (as the glTF
/// extension defines). The identity is the default. All values must be finite.
struct TextureTransform {
  /// The translation, in texture coordinate units.
  std::array<float, 2> offset{0.0F, 0.0F};
  /// The rotation about the origin, in radians, counter-clockwise.
  float rotation = 0.0F;
  /// The scale along u and v.
  std::array<float, 2> scale{1.0F, 1.0F};

  /// Transforms are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const TextureTransform &,
                                       const TextureTransform &) = default;
};

/// A reference from a material to a texture.
struct TextureRef {
  /// Index into ModelData::textures.
  std::size_t texture = 0;
  /// The texture coordinate set (AttributeKey::set of a `texcoord` attribute)
  /// of the mesh that is used to sample the texture. With a transform that names
  /// its own `texCoord` (`KHR_texture_transform`), this is that set.
  std::uint32_t texcoord = 0;
  /// The texture coordinate transform, or none for the identity (#476). It is
  /// applied to the coordinates of `texcoord` before sampling.
  std::optional<TextureTransform> transform;

  /// References are equal when texture, texcoord and transform are equal.
  [[nodiscard]] friend bool operator==(const TextureRef &, const TextureRef &) = default;
};

/// How a material's alpha is used. These are the glTF alpha modes.
enum class MaterialAlphaMode : std::uint8_t {
  /// The alpha is ignored; the surface is opaque.
  opaque,
  /// The surface is fully opaque or fully transparent, decided by comparing
  /// the alpha to MaterialData::alpha_cutoff.
  mask,
  /// The alpha blends the surface with what is behind it.
  blend,
};

/// The data of glTF `KHR_materials_specular` (#476): the strength and color of the dielectric
/// specular reflection. A material has it when `MaterialData::specular` is set; the defaults
/// below are the extension's defaults for a value the extension leaves out. Data only: how the
/// reflection is shaded is the consumer's.
struct SpecularData {
  /// The strength of the specular reflection, in 0..1 (finite).
  float factor = 1.0F;
  /// The specular strength texture (linear; the strength is in the alpha channel), multiplied
  /// with `factor`.
  std::optional<TextureRef> texture;
  /// The linear RGB color of the specular reflection at normal incidence. Each component is
  /// finite and at least 0; it may exceed 1 (the extension allows it).
  std::array<float, 3> color_factor{1.0F, 1.0F, 1.0F};
  /// The specular color texture (sRGB color), multiplied with `color_factor`.
  std::optional<TextureRef> color_texture;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const SpecularData &, const SpecularData &) = default;
};

/// The data of glTF `KHR_materials_transmission` (#476): the fraction of light that passes through
/// the surface instead of being reflected or absorbed. A material has it when
/// `MaterialData::transmission` is set. Data only: how it is shaded (a refraction pass, blending)
/// is the consumer's.
struct TransmissionData {
  /// The fraction of transmitted light, in 0..1 (finite).
  float factor = 0.0F;
  /// The transmission texture (linear; the fraction is in the red channel), multiplied with
  /// `factor`.
  std::optional<TextureRef> texture;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const TransmissionData &,
                                       const TransmissionData &) = default;
};

/// The data of glTF `KHR_materials_volume` (#476): the thickness of the medium under the surface
/// and how it absorbs light. A material has it when `MaterialData::volume` is set. It is only
/// meaningful together with `transmission` (or glTF diffuse transmission): each extension is read
/// on its own and the pair is not cross-validated, which is the consumer's concern. Data only.
struct VolumeData {
  /// The thickness of the volume in the mesh's local space, finite and at least 0 (0 is a
  /// thin-walled surface without a volume).
  float thickness_factor = 0.0F;
  /// The thickness texture (linear; the thickness is in the green channel), multiplied with
  /// `thickness_factor`.
  std::optional<TextureRef> thickness_texture;
  /// The distance light travels in the medium before it is attenuated to `attenuation_color`,
  /// finite and above 0. **Empty means infinite**, which is the extension's default (no
  /// attenuation); a decoder never stores infinity or a huge sentinel.
  std::optional<float> attenuation_distance;
  /// The linear RGB color that white light turns into after `attenuation_distance`, each
  /// component in 0..1 (default white).
  std::array<float, 3> attenuation_color{1.0F, 1.0F, 1.0F};

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const VolumeData &, const VolumeData &) = default;
};

/// The data of glTF `KHR_materials_clearcoat` (#476): a thin glossy layer on top of the base
/// material. A material has it when `MaterialData::clearcoat` is set. Data only: how the layer is
/// shaded is the consumer's.
struct ClearcoatData {
  /// The clearcoat intensity, in 0..1 (finite); 0 is no coat.
  float factor = 0.0F;
  /// The clearcoat intensity texture (linear; the red channel), multiplied with `factor`.
  std::optional<TextureRef> texture;
  /// The roughness of the coat, in 0..1 (finite).
  float roughness_factor = 0.0F;
  /// The coat roughness texture (linear; the green channel), multiplied with `roughness_factor`.
  std::optional<TextureRef> roughness_texture;
  /// The tangent-space normal map of the coat (`ColorInterpretation::normal_map`).
  std::optional<TextureRef> normal_texture;
  /// The scale applied to the x and y of `normal_texture`'s normal, finite (default 1). Like the
  /// base material's `normal_scale`, it is 1 when the file has no coat normal texture.
  float normal_scale = 1.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const ClearcoatData &, const ClearcoatData &) = default;
};

/// The data of glTF `KHR_materials_sheen` (#476): a soft fuzzy layer such as cloth. A material has
/// it when `MaterialData::sheen` is set. Data only.
struct SheenData {
  /// The sheen color (linear RGB), each component in 0..1 (default black, no sheen).
  std::array<float, 3> color_factor{0.0F, 0.0F, 0.0F};
  /// The sheen color texture (sRGB), multiplied with `color_factor`.
  std::optional<TextureRef> color_texture;
  /// The sheen roughness, in 0..1 (finite).
  float roughness_factor = 0.0F;
  /// The sheen roughness texture (linear; the alpha channel), multiplied with `roughness_factor`.
  std::optional<TextureRef> roughness_texture;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const SheenData &, const SheenData &) = default;
};

/// The data of glTF `KHR_materials_iridescence` (#506): a thin-film layer that shifts the color
/// with the view angle. A material has it when `MaterialData::iridescence` is set. Data only.
struct IridescenceData {
  /// The iridescence intensity, in 0..1 (finite); 0 is no iridescence.
  float factor = 0.0F;
  /// The iridescence intensity texture (linear; the red channel), multiplied with `factor`.
  std::optional<TextureRef> texture;
  /// The index of refraction of the thin-film layer, finite and at least 1 (default 1.3).
  float ior = 1.3F;
  /// The thickness of the thin film in nanometers, finite and at least 0 (default 100). It is the
  /// thickness where `thickness_texture` is 0 (or the only thickness without the texture).
  float thickness_min = 100.0F;
  /// The thickness of the thin film in nanometers, finite and at least 0 (default 400). It is the
  /// thickness where `thickness_texture` is 1. The extension states no order between the two, so
  /// `thickness_max` below `thickness_min` is not refused.
  float thickness_max = 400.0F;
  /// The thickness texture (linear; the green channel): it interpolates the thickness between
  /// `thickness_min` and `thickness_max`.
  std::optional<TextureRef> thickness_texture;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const IridescenceData &, const IridescenceData &) = default;
};

/// The data of glTF `KHR_materials_anisotropy` (#506): a highlight stretched along a direction on
/// the surface, as on brushed metal. A material has it when `MaterialData::anisotropy` is set. Data
/// only; the direction is in the tangent space of the primitive (the consumer needs `TANGENT`).
struct AnisotropyData {
  /// The anisotropy strength, in 0..1 (finite); 0 is an isotropic highlight.
  float strength = 0.0F;
  /// The rotation of the anisotropy direction in radians (finite, default 0), counter-clockwise
  /// relative to the tangent direction in the tangent plane, as the extension defines it. It is not
  /// normalized: any finite angle is kept as it is.
  float rotation = 0.0F;
  /// The anisotropy texture (linear data, **not** a normal map and not `normal_map`): the red and
  /// green channels are a 2D direction in tangent space (each mapped from [0,1] to [-1,1]) that is
  /// rotated by `rotation`, and the blue channel multiplies `strength`.
  std::optional<TextureRef> texture;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const AnisotropyData &, const AnisotropyData &) = default;
};

/// The data of glTF `KHR_materials_diffuse_transmission` (#506): light that passes diffusely
/// through a thin surface such as a leaf or paper. A material has it when
/// `MaterialData::diffuse_transmission` is set. Data only.
struct DiffuseTransmissionData {
  /// The fraction of the diffuse light that is transmitted, in 0..1 (finite); 0 is none.
  float factor = 0.0F;
  /// The factor texture (linear; the alpha channel), multiplied with `factor`.
  std::optional<TextureRef> texture;
  /// The color of the transmitted light (linear RGB), each component in 0..1 (default white).
  std::array<float, 3> color_factor{1.0F, 1.0F, 1.0F};
  /// The color texture (sRGB), multiplied with `color_factor`.
  std::optional<TextureRef> color_texture;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const DiffuseTransmissionData &,
                                       const DiffuseTransmissionData &) = default;
};

/// A minimal glTF metallic-roughness material. Defaults are the glTF defaults.
/// All factors are linear. Texture images carry their own color
/// interpretation (ImageData::interpretation); a model does not repeat it.
struct MaterialData {
  /// A name for humans; may be empty.
  std::string name;
  /// Linear RGBA base color factor, each component in 0..1.
  std::array<float, 4> base_color_factor{1.0F, 1.0F, 1.0F, 1.0F};
  /// The base color texture (sRGB color, alpha), multiplied with the factor.
  std::optional<TextureRef> base_color_texture;
  /// The metalness factor, in 0..1.
  float metallic_factor = 1.0F;
  /// The roughness factor, in 0..1.
  float roughness_factor = 1.0F;
  /// The metallic-roughness texture (roughness in green, metalness in blue),
  /// multiplied with the factors.
  std::optional<TextureRef> metallic_roughness_texture;
  /// The tangent-space normal texture.
  std::optional<TextureRef> normal_texture;
  /// The scale of the normal texture's x and y; any finite value.
  float normal_scale = 1.0F;
  /// Linear RGB emissive factor, each component in 0..1.
  std::array<float, 3> emissive_factor{0.0F, 0.0F, 0.0F};
  /// The emissive texture (sRGB color), multiplied with the factor.
  std::optional<TextureRef> emissive_texture;
  /// A scale of the emissive color (glTF `KHR_materials_emissive_strength`, #476): the
  /// emitted radiance is `emissive_factor * emissive_texture * emissive_strength`, which lets
  /// emission exceed 1. Finite and at least 0; the default 1 is the glTF default (no extension).
  float emissive_strength = 1.0F;
  /// Whether the material is unlit (glTF `KHR_materials_unlit`, #476): the surface shows its base
  /// color (factor, texture and vertex color) without lighting, ignoring the other lighting
  /// fields. The glTF extension does not define the rest; consumers decide how alpha applies.
  bool unlit = false;
  /// The occlusion texture (occlusion in red).
  std::optional<TextureRef> occlusion_texture;
  /// How strongly the occlusion texture applies, in 0..1.
  float occlusion_strength = 1.0F;
  /// How alpha is used.
  MaterialAlphaMode alpha_mode = MaterialAlphaMode::opaque;
  /// The alpha threshold of MaterialAlphaMode::mask; finite and at least 0.
  float alpha_cutoff = 0.5F;
  /// Whether back faces are rendered too.
  bool double_sided = false;

  /// The index of refraction (glTF `KHR_materials_ior`, #476). Empty means the extension is not
  /// used, which glTF defines as 1.5; a consumer reads `ior.value_or(1.5F)`. When the extension is
  /// present without a value the decoder stores 1.5 explicitly, so presence is kept. Finite and at
  /// least 1 (`invalid_material_value`).
  std::optional<float> ior;
  /// `KHR_materials_specular` (#476); empty means the extension is not used (the glTF defaults
  /// are those of `SpecularData`). Kept, but without effect, on an `unlit` material.
  std::optional<SpecularData> specular;
  /// `KHR_materials_transmission` (#476); empty means the extension is not used. Kept, but
  /// without effect, on an `unlit` material.
  std::optional<TransmissionData> transmission;
  /// `KHR_materials_volume` (#476); empty means the extension is not used. Only meaningful with
  /// `transmission`, but not cross-validated with it. Kept, but without effect, on an `unlit`
  /// material.
  std::optional<VolumeData> volume;
  /// `KHR_materials_clearcoat` (#476); empty means the extension is not used. Kept, but without
  /// effect, on an `unlit` material.
  std::optional<ClearcoatData> clearcoat;
  /// `KHR_materials_sheen` (#476); empty means the extension is not used. Kept, but without
  /// effect, on an `unlit` material.
  std::optional<SheenData> sheen;
  /// `KHR_materials_iridescence` (#506); empty means the extension is not used. Interacts with
  /// `ior` and `specular` in the shading model, but is not cross-validated with them. Kept, but
  /// without effect, on an `unlit` material.
  std::optional<IridescenceData> iridescence;
  /// `KHR_materials_dispersion` (#506): the extension's dispersion value, finite and at least 0
  /// (0 when the extension has no value); empty means the extension is not used. It matters only
  /// with `volume` or `transmission`, but is not cross-validated with them. Kept, but without
  /// effect, on an `unlit` material.
  std::optional<float> dispersion;
  /// `KHR_materials_anisotropy` (#506); empty means the extension is not used. Kept, but without
  /// effect, on an `unlit` material.
  std::optional<AnisotropyData> anisotropy;
  /// `KHR_materials_diffuse_transmission` (#506); empty means the extension is not used. It is
  /// related to `transmission` and `volume` but not cross-validated with them. Kept, but without
  /// effect, on an `unlit` material.
  std::optional<DiffuseTransmissionData> diffuse_transmission;

  /// Materials are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const MaterialData &, const MaterialData &) = default;
};

/// One drawable piece: a MeshData (the geometry of one primitive) with an
/// optional material. Indices are into ModelData::meshes and
/// ModelData::materials. A glTF primitive maps to one ModelPrimitive. Several
/// ModelMesh entries may refer to the same ModelPrimitive.
struct ModelPrimitive {
  /// Index into ModelData::meshes (a MeshData, not a ModelMesh).
  std::size_t mesh = 0;
  /// Index into ModelData::materials, or none for the consumer's default
  /// material.
  std::optional<std::size_t> material;

  /// Primitives are equal when mesh and material are equal.
  [[nodiscard]] friend bool operator==(const ModelPrimitive &, const ModelPrimitive &) = default;
};

/// A glTF mesh: a named group of primitives that a node places together. Not
/// to be confused with MeshData, which is the geometry of one primitive. Two
/// nodes may refer to the same ModelMesh (instancing).
struct ModelMesh {
  /// A name for humans; may be empty.
  std::string name;
  /// Indices into ModelData::primitives; at least one in a valid model. A
  /// primitive may be listed by several ModelMesh entries.
  std::vector<std::size_t> primitives;

  /// Meshes are equal when name and primitives are equal.
  [[nodiscard]] friend bool operator==(const ModelMesh &, const ModelMesh &) = default;
};

/// A node transform as translation, rotation and scale. The matrix is
/// `T * R * S`: scale first, then rotate, then translate.
struct TrsTransform {
  /// The translation (x, y, z).
  std::array<float, 3> translation{0.0F, 0.0F, 0.0F};
  /// The rotation as a quaternion (x, y, z, w); the identity is (0, 0, 0, 1).
  /// In a valid transform its length is within 1e-3 of 1.
  std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};
  /// The scale (x, y, z).
  std::array<float, 3> scale{1.0F, 1.0F, 1.0F};

  /// Transforms are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const TrsTransform &, const TrsTransform &) = default;
};

/// A node transform as a 4x4 matrix in column-major order: element `4 * c + r`
/// is row `r` of column `c`, and the translation is elements 12, 13 and 14.
struct MatrixTransform {
  /// The matrix elements, column-major; the default is the identity.
  std::array<float, 16> matrix{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
                               0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F};

  /// Transforms are equal when the matrices are equal.
  [[nodiscard]] friend bool operator==(const MatrixTransform &, const MatrixTransform &) = default;
};

/// A node transform: translation-rotation-scale or a matrix, like glTF. The
/// default is the identity TRS.
using NodeTransform = std::variant<TrsTransform, MatrixTransform>;

/// A node of a model's hierarchy. Its transform is relative to its parent.
struct ModelNode {
  /// A name for humans; may be empty.
  std::string name;
  /// Indices into ModelData::nodes of the children. A node has at most one
  /// parent in a valid model.
  std::vector<std::size_t> children;
  /// The transform relative to the parent.
  NodeTransform transform;
  /// Index into ModelData::model_meshes of the mesh this node places, or none.
  /// Several nodes may name the same mesh (instancing). This is the glTF
  /// node.mesh; no node is invented per primitive.
  std::optional<std::size_t> mesh;
  /// Index into ModelData::lights of the light this node carries, or none (#476). The light shines
  /// along the negative Z axis of the node.
  std::optional<std::size_t> light;

  /// Nodes are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const ModelNode &, const ModelNode &) = default;
};

/// The kind of a punctual light (glTF `KHR_lights_punctual`, #476).
enum class LightType : std::uint8_t {
  /// Infinitely far, parallel rays; `intensity` is in lux.
  directional,
  /// Emits in all directions from the node origin; `intensity` is in candela.
  point,
  /// Emits in a cone from the node origin; `intensity` is in candela.
  spot,
};

/// A punctual light (glTF `KHR_lights_punctual`, #476): a CPU-side description with no GPU object.
/// A node places it (ModelNode::light); it shines along the **negative Z axis of the node**, which
/// the node's world transform orients. All values are in glTF units and linear color.
struct LightData {
  /// A name for humans; may be empty.
  std::string name;
  /// The kind of light. glTF has no default, so a decoder always sets it.
  LightType type = LightType::point;
  /// Linear RGB color, each component in 0..1.
  std::array<float, 3> color{1.0F, 1.0F, 1.0F};
  /// The brightness: lux for a directional light, candela for point and spot lights. Finite and at
  /// least 0.
  float intensity = 1.0F;
  /// The distance at which a point or spot light stops contributing, or none for no limit. Finite
  /// and above 0. A directional light has none.
  std::optional<float> range;
  /// Spot only: the angle from the axis where the falloff begins, in radians; at least 0 and below
  /// `outer_cone_angle`.
  float inner_cone_angle = 0.0F;
  /// Spot only: the angle from the axis where the light ends, in radians; above 0 and at most pi/2.
  float outer_cone_angle = 0.78539816339744830962F;

  /// Lights are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const LightData &, const LightData &) = default;
};

/// A scene: the root nodes to place.
struct ModelScene {
  /// A name for humans; may be empty.
  std::string name;
  /// Indices into ModelData::nodes. Each is a node without a parent; a node
  /// appears at most once.
  std::vector<std::size_t> roots;

  /// Scenes are equal when all members are equal.
  [[nodiscard]] friend bool operator==(const ModelScene &, const ModelScene &) = default;
};

/// A reusable, backend-independent, CPU-side model: meshes, images, samplers,
/// textures, materials and a node hierarchy, the data a glTF or similar
/// decoder produces. The structure mirrors glTF:
/// `scene -> node -> ModelMesh -> ModelPrimitive -> MeshData + material`.
///
/// ModelData is an owning, copyable value (copying CPU data is explicit and
/// legitimate). It holds no GPU handle. Members are plain data; nothing is
/// guaranteed until validate() succeeds, and nothing is repaired. All
/// references are indices into the sibling lists of the same ModelData.
///
/// The space is right-handed with +Y up, like MeshData, and matrices are
/// column-major as in glTF. Animation, skins, cameras and lights are not
/// represented, except punctual lights (`lights`, #476): a decoder that meets the others lists them
/// in `unsupported`.
struct ModelData {
  /// The geometry; each entry is one glTF primitive's worth of vertex data.
  std::vector<MeshData> meshes;
  /// The primitives: a MeshData with an optional material.
  std::vector<ModelPrimitive> primitives;
  /// The glTF meshes: groups of primitives that nodes place. Named
  /// `model_meshes` because `meshes` holds MeshData (one primitive's geometry).
  std::vector<ModelMesh> model_meshes;
  /// The decoded images.
  std::vector<ImageData> images;
  /// The compressed images (#325): KTX2 files that were parsed, not transcoded, for example the
  /// `KHR_texture_basisu` sources of a glTF. A texture refers to one through
  /// TextureData::compressed_image; the application picks a GPU format and transcodes.
  std::vector<CompressedImageSource> compressed_images;
  /// The sampler descriptions.
  std::vector<SamplerData> samplers;
  /// The textures: an image and/or a compressed image, with an optional sampler.
  std::vector<TextureData> textures;
  /// The materials.
  std::vector<MaterialData> materials;
  /// The punctual lights (#476); nodes refer to them through ModelNode::light.
  std::vector<LightData> lights;
  /// The node hierarchy, in no required order.
  std::vector<ModelNode> nodes;
  /// The scenes.
  std::vector<ModelScene> scenes;
  /// Index into `scenes` of the scene to show by default, or none.
  std::optional<std::size_t> default_scene;
  /// Format-specific information the decoder chose to keep (the same entry
  /// type as ImageData::custom; keys are not empty and unique).
  std::vector<CustomEntry> custom;
  /// Source features the decoder could not represent, for example
  /// {"animation", "Walk", ""}, {"skin", ...}, {"camera", ...}, {"light", ...}
  /// (the same entry type as ImageData::unsupported; `kind` is not empty).
  std::vector<UnsupportedFeature> unsupported;
};

/// The failures of ModelData validation. Values start at 1; new values are
/// appended.
enum class ModelDataError : std::uint8_t {
  /// An index refers past the end of the list it indexes (including a default
  /// scene without scenes).
  index_out_of_range = 1,
  /// A MeshData in `meshes` is not valid; the Error's detail names the mesh
  /// and the MeshData error.
  invalid_mesh,
  /// An ImageData in `images` is not valid; the Error's detail names the image
  /// and the ImageData error.
  invalid_image,
  /// An enumerator is not one of the declared values.
  invalid_enum,
  /// A material factor is not finite or outside its range, or the cutoff or
  /// normal scale is not finite.
  invalid_material_value,
  /// A transform has a non-finite value, or a quaternion is not close to unit
  /// length.
  invalid_transform,
  /// A node is its own ancestor (the child lists contain a cycle).
  node_cycle,
  /// A node is listed as a child more than once (by two nodes, or twice by
  /// one).
  multiple_parents,
  /// A scene root has a parent, or is listed twice in one scene.
  invalid_scene_root,
  /// A material used by a primitive that a node's mesh reaches samples a
  /// texcoord set the primitive's MeshData does not have.
  missing_texcoord_set,
  /// A custom entry has an empty or repeated key.
  invalid_custom_entry,
  /// An unsupported-feature entry has an empty kind.
  invalid_unsupported_entry,
  /// A ModelMesh lists no primitive.
  empty_model_mesh,
  /// A light value is not finite or is out of range: color outside 0..1, a negative intensity, a
  /// range that is not above 0, or spot cone angles that are not 0 <= inner < outer <= pi/2 (#476).
  invalid_light_value,
  /// A texture has neither an image nor a compressed image (#325).
  texture_without_source,
};

/// The category of ModelDataError codes (name "terreate.asset.model_data").
[[nodiscard]] auto model_data_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a ModelDataError.
[[nodiscard]] auto make_error_code(ModelDataError error) noexcept -> std::error_code;

/// Checks the invariants of a model and reports the first violation, with the
/// offending list and index in the Error's detail. Nothing is repaired.
///
/// The invariants, checked in this order: every mesh and image is valid
/// (reported as invalid_mesh or invalid_image, the inner error in the detail);
/// sampler enumerators are declared values; every texture's image, compressed image and sampler
/// index (when set) is in range and the texture has an image or a compressed image
/// (texture_without_source); every material has in-range finite factors, declared
/// enumerators and in-range texture references; every primitive's mesh and
/// material index is in range; every ModelMesh lists at least one primitive
/// (empty_model_mesh) and every listed primitive index is in range; every
/// node's children and mesh index are in range and its transform is finite (a quaternion within
/// 1e-3 of unit length); no node is listed as a child twice (multiple_parents); the child lists
/// contain no cycle (node_cycle); every scene root is in range, has no parent and is listed once;
/// the default scene is in range; every texcoord set that a material samples exists on the MeshData
/// of each primitive that a node's mesh reaches and that uses the material (anything no node
/// reaches is not checked for this); custom keys are non-empty and unique; unsupported kinds are
/// non-empty.
///
/// A matrix transform is only checked for finiteness; whether it can be
/// decomposed into translation, rotation and scale is not checked. Unused
/// meshes, images, samplers, textures, materials, primitives, model meshes and
/// nodes are valid. The check is iterative (no recursion), so a very long node chain
/// cannot overflow the stack, and its memory is linear in the node count.
/// Allocation failure throws std::bad_alloc.
[[nodiscard]] auto validate(const ModelData &model) -> terreate::Result<void>;

} // namespace terreate::asset

namespace std {
/// Lets ModelDataError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::ModelDataError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_MODEL_DATA_HPP
