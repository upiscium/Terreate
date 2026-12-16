# Asset-Rendering Integration: node transforms, lights and materials (#286 part 3, #289 part 1)

`Terreate::IntegrationAssetRendering` (`terreate::integration::asset_rendering`) converts Asset's node transforms and
punctual lights and materials into [Rendering](rendering.md)'s `Transform`, `Mat4`, `Light` and `Material`. Its headers are
`<terreate/integration/asset_rendering/transform.hpp>`, `light.hpp`, `material.hpp` and `world.hpp`. It is CPU
only: no Vulkan include, no GPU object, no third-party dependency.

## Responsibility and non-goals

Asset describes a loaded model and Rendering holds the values a renderer reads. Neither includes the other, and neither
depends on this Integration, which is the one place that knows both and uses only their public APIs. It converts values;
it keeps no state and makes no allocation of its own beyond the returned `Result`.

Non-goals: it keeps no node hierarchy of its own and has no update step. A node's transform is
relative to its parent, and the application owns the hierarchy and when it is updated (the library has no hidden update
step). It reads no mesh (#287), and it touches no GPU. A material is converted by value (`toMaterial`); it does not resolve a texture index to an image or upload anything.

## Public dependencies

Exactly `Terreate::Asset` and `Terreate::Rendering` (and, through them, Geometry and Core). Not Graphics, not Platform,
not Vulkan, not GLFW. The include-boundary rules (`tests/cmake/include_boundary_rules.cmake`) allow this component to
include `asset`, `rendering`, `geometry` and `core` and nothing else; Asset and Rendering still may not include each
other or this Integration. The component matrix and the package smoke test check that the target links exactly these two,
that Asset-only and Rendering-only builds have no Integration, and that a consumer of the Integration gets no Vulkan or
GLFW. The option is `TERREATE_BUILD_INTEGRATION_ASSET_RENDERING`: on by default only when Asset and Rendering are, and a
configure error when asked for without one of them. Request it with
`find_package(Terreate REQUIRED COMPONENTS IntegrationAssetRendering)`, which imports Asset, Rendering, Geometry and Core.

## Transforms

Asset and Rendering share glTF's conventions (a column-major matrix with the translation in elements 12 to 14, a
quaternion `(x, y, z, w)`, the matrix `T * R * S`), so each conversion is a copy or a call of a Rendering function. None
validates (they are for the per-frame path): check a model once with `asset::validate(ModelData)` and a converted
transform with `rendering::validate(Transform)`.

| Function | Result | Exactness |
| --- | --- | --- |
| `toTransform(TrsTransform)` | `rendering::Transform` | member by member, identical bits |
| `toMat4(TrsTransform)` | `geometry::Mat4` | `rendering::toMatrix(toTransform(trs))`: Rendering's documented, bit-reproducible formula |
| `toMat4(MatrixTransform)` | `geometry::Mat4` | the same 16 floats in the same order |
| `toMat4(NodeTransform)` | `geometry::Mat4` | the TRS case or the matrix case above |
| `exactTransform(NodeTransform)` | `std::optional<Transform>` | the value for a TRS node, none for a matrix node: the bridge does not decompose a matrix, which may hold a shear |

A non-unit or non-finite quaternion is copied as it is, not repaired.

## Lights

`toLight(const asset::LightData &, world)` returns a world-space `rendering::Light`, where `world` is the world matrix
(`geometry::Mat4`) or the world `rendering::Transform` of the node that carries the light. The application computes it
from its own hierarchy.

- `LightData::type` selects `DirectionalLight`, `PointLight` or `SpotLight`. `color`, `intensity` and `range` are copied
  (the units are already identical: lux for directional, candela for point and spot, linear RGB); a spot light copies
  `inner_cone_angle` and `outer_cone_angle` unchanged.
- The position and direction come from the placement through Rendering's builders, so glTF's rule applies: the light
  shines along the node's local -Z, the normalised negative third column of the matrix (a positive scale does not change
  it, a negative z scale flips it). A directional light ignores the translation and a point light the rotation.
- Members a kind does not have are not read: the cone angles of a directional or point light, and the `name` (a `Light` has none). Both placement forms validate only the parts the kind uses (Rendering's builders), so a NaN translation is accepted for a directional light and a NaN rotation for a point light, as a `Mat4` of the same transform does. The one difference is the quaternion length: only a `Transform` can show it, so a directional or spot light reports `invalid_rotation` for a non-unit quaternion where the `Mat4` form succeeds. The `range` of a directional
  light cannot be stored, so a valid one is dropped; see the table below for an invalid one.

### What the bridge returns on invalid input

Every error is a `rendering::RenderingError`; the first applicable row is returned.

| Condition | Code | Asset's own report |
| --- | --- | --- |
| `type` is not directional, point or spot | `invalid_option` | `invalid_enum` |
| A non-finite part of the placement that is read, a bad quaternion (`Transform` placement), a bottom row that is not affine (`Mat4` placement), a zero third column | `non_finite_input`, `invalid_rotation`, `invalid_matrix`, `invalid_light_direction` | not applicable: Asset has no placement |
| A NaN or infinite colour, intensity, range or cone angle | `non_finite_input` | `invalid_light_value` |
| A colour component outside 0..1, a negative intensity, a range not above 0, cone angles that violate `0 <= inner < outer <= pi / 2` | `invalid_light_value` | `invalid_light_value` |
| A directional light with a non-finite range, then with a range not above 0 | `non_finite_input`, then `invalid_light_value` | `invalid_light_value` for both |

The one deliberate difference is that Rendering separates a non-finite value from an out-of-range one, where Asset
reports both as `invalid_light_value`. The bridge returns Rendering's code unchanged rather than translating it. The
placement is checked before the light's own values, so a zero third column is reported before a bad colour. A light that
`asset::validate` accepts is accepted whenever its placement is valid.

## Materials (#289 part 1)

`toMaterial(const asset::MaterialData &)` returns `Result<MaterialConversion>`: a `rendering::Material` (see
[Rendering, "Materials"](rendering.md#materials-289-part-1)) and the set of extensions it left out. It reads one material
by value; there is no `ModelData` and no image.

- Copied unchanged: `base_color_factor`, `metallic_factor`, `roughness_factor`, `normal_scale`, `occlusion_strength`,
  `emissive_factor`, `emissive_strength` (`KHR_materials_emissive_strength`), `alpha_cutoff`, `double_sided` and `unlit`
  (`KHR_materials_unlit`). `MaterialAlphaMode` opaque, mask and blend map to `rendering::AlphaMode` of the same name. The
  `name` is not carried (a `Material` has none).
- Each `TextureRef` becomes a `TextureSlot`: `texture` is copied as the application's texture index (the position in
  `ModelData::textures`), `texcoord` is copied, `KHR_texture_transform` (`offset`, `rotation`, `scale`) is copied, and an
  absent reference stays an absent slot. Asset already folds the extension's own `texCoord` into `TextureRef::texcoord`, so
  the slot transform's `texcoord` override stays empty and `effectiveTexcoord` gives the same set.
- The colour-space role is FIXED BY glTF and set by the bridge: base colour and emissive `srgb_color`, metallic-roughness
  and occlusion `linear_data`, normal `normal_map`. The bridge does NOT read `ImageData::interpretation`: Asset says one
  image may serve several roles, so the role belongs to the slot and the GPU layer picks the image format from it.

### Ignored extensions

Supported now: `KHR_texture_transform`, `KHR_materials_emissive_strength`, `KHR_materials_unlit`. The others are never
silently dropped: `MaterialConversion::ignored` (`IgnoredExtensions`, a bitmask of `IgnoredExtension`) has one bit for
each of `ior`, `specular`, `transmission`, `volume`, `clearcoat`, `sheen`, `iridescence`, `dispersion`, `anisotropy` and
`diffuse_transmission` whose optional member is set in the `MaterialData`, so an application can see what the first PBR
shader will not render. `name(IgnoredExtension)` gives the glTF name, `list` the members in declaration order and
`ignoredExtensions(MaterialData)` the same set without a conversion. The report is by presence only: it is not changed by
`unlit` (Asset keeps the extensions on an unlit material "without effect", the bridge still reports them), and the payload
(factors and texture references) of an ignored extension is neither read nor validated here; `asset::validate` checks it.

### What the bridge returns on invalid input

The converted material is passed through `rendering::validate`; its error is returned unchanged.

| Condition | Code | Asset's own report |
| --- | --- | --- |
| A NaN or infinite factor, scale, strength, cutoff or `KHR_texture_transform` value | `non_finite_input` | `invalid_material_value` |
| An unnamed `MaterialAlphaMode` | `invalid_option` | `invalid_enum` |
| A colour component, metallic, roughness or occlusion strength outside 0..1; a negative emissive strength or alpha cutoff | `invalid_material_value` | `invalid_material_value` |
| A texture index not below `ModelData::textures.size()` | not checked (no `ModelData` here; the index is the application's) | `index_out_of_range` |
| A texcoord set a mesh does not have; a bad payload of an ignored extension | not checked | `asset::validate` |

`invalid_texture_slot` cannot occur because the bridge sets the roles. A material that `asset::validate` accepts is
accepted here; the one deliberate difference, as for lights, is that Rendering separates a non-finite value from an
out-of-range one and the bridge returns Rendering's code rather than translating it.

## Example

```cpp
namespace ar = terreate::integration::asset_rendering;

// world: the application's own world matrix of the node that carries model.lights[*node.light].
const terreate::geometry::Mat4 world = /* from your hierarchy */;
auto light = ar::toLight(model.lights[*node.light], world);
if (!light) { /* light.error().code() is a RenderingError */ }
```

## World matrices of a scene

`worldPlacements(const asset::ModelData &)` (`<terreate/integration/asset_rendering/world.hpp>`) walks ONE scene
depth-first and returns, for every node that carries a mesh, one `WorldPrimitive` per primitive: the node, the glTF mesh
(`ModelData::model_meshes`), the primitive (`ModelData::primitives`), the geometry (`ModelData::meshes`), the optional material
index and the world `geometry::Mat4`. A node that carries a light gives one `WorldLight` (node, light index, world matrix) to
pass to `toLight(light, world)`; the walk neither converts nor validates lights.

- **Scene.** `default_scene` when set, else `scenes[0]`, else (no scenes) every node that is nobody's child, in index order.
  `WorldPlacements::scene` says which one was walked. Another scene is another call.
- **Order.** Pre-order: a node, then its children in `ModelNode::children` order; roots in the scene's order. A mesh's
  primitives keep the order of `ModelMesh::primitives`.
- **Accumulation.** `world = geometry::multiply(parent_world, toMat4(node.transform))`, always as a `Mat4`: a matrix node may
  hold a shear, which a `Transform` composition cannot represent. The roots start from the identity. The result is the plain
  product (the same arithmetic as `multiply`, so it is reproducible); it is not checked for finiteness or for being affine.
- **Instancing.** Two nodes with the same mesh give two sets of entries with equal `model_mesh`, `primitive` and `mesh` and
  different matrices. Nothing is merged or deduplicated.
- **Explicit stack.** The walk does not recurse, so a deep hierarchy cannot overflow the call stack. It relies on a model that
  `asset::validate` accepts (single parent, no cycle) but never reads out of range on one that is not: an index that is out of
  range (`default_scene`, a root, a child, a node's mesh or light, a mesh's primitive, a primitive's mesh or material) gives
  `ModelDataError::index_out_of_range`, and a node that would be visited twice (a second parent, a cycle reached from a root, a
  repeated root) gives `ModelDataError::multiple_parents`. A cycle with no parentless node and no scene has no root, so nothing
  is walked.
- **Timing.** The application owns when it runs: once after a decode, or again after it changes a node transform. The function
  reads the model and keeps no state; there is no update schedule, cache or dirty flag.

```cpp
const auto placed = asset_rendering::worldPlacements(model);   // Result<WorldPlacements>
for (const auto &draw : placed->primitives) {
  // draw.world, model.meshes[draw.mesh], draw.material (index into model.materials, or none)
}
```

## Tests

`integration.asset_rendering` (the material conversion: every field, every slot and role, alpha modes, `KHR_texture_transform`, each ignored extension and all together, the errors; exact round trips of the TRS, matrix and node conversions, a hand-computed `T * R * S`,
every `LightType` with range none and some, the cone limits, every reported error and the order of placement errors, a
glTF-like node whose rotation gives the expected world direction; `worldPlacements`: hand-computed hierarchies with TRS, a sheared matrix node, nesting, an instanced mesh, no scenes, `default_scene`, a 200000-node chain, the order and every error); there is no golden hash because the conversions are
copies and calls of already pinned Rendering functions. The installed headers and the dependency set are checked in
`cmake.package_smoke`, and the include rules in the include-boundary self-test.
