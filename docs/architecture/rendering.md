# Rendering: common data and coordinate contracts (#286)

`Terreate::Rendering` (`terreate::rendering`) is a CPU-only Module for the data that rendering, culling and picking
share: how an object is placed (`Transform`) and how a camera sees (the view matrix, the projection matrix and the
options that describe the projection) and what shines (punctual lights). It also holds the CPU material (#289 part 1, `Material`); the mesh drawing of #287 is the separate [Rendering-Graphics Integration](rendering_graphics.md), which reads its values. Its first
parts, described here, are the module skeleton, `Transform` and the camera `View` (part 1) and the lights (part 2); the Asset bridge (part 3) is the separate [Asset-Rendering Integration](asset_rendering.md). The plan table at the end lists the
plan of #286, which is now complete.

Rendering does not restate the conventions of Geometry. Handedness, winding, the matrix layout, the clip space and the
numerics policy are those of [Geometry](geometry.md) and are binding here: right-handed with +Y up, counter-clockwise
front faces, column-major `m[column * 4 + row]`, column vectors, `clip = P * V * M * p`, Vulkan clip space (`y` down,
depth in `[0, w]`), binary64 internal accumulation rounded once, `-ffp-contract=off`, validation never on the hot path.
Rendering reuses Geometry's `Vec3`, `Mat4`, `DepthRange`, `multiply`, `transformPoint`, `invert` and `invertAffine`
instead of defining its own.

## Responsibility and non-goals

| Non-goal | Where it belongs instead |
| --- | --- |
| GPU light layouts (std140, light arrays), attenuation and shading functions, shadows | Graphics, an Integration and the renderer (#289). Rendering holds the light values only. |
| Reading Asset data (`asset::TrsTransform`, `ModelData`) | Part 3 of #286, implemented: the separate [Asset-Rendering Integration](asset_rendering.md). Rendering never includes an Asset header; `Transform` has the same members and `T * R * S` semantics as `asset::TrsTransform` so that the bridge is a member-by-member copy. |
| Anything on the GPU: uploads, uniform buffers, pipelines | Graphics and an Integration. Rendering produces the `float` matrices a shader reads; it owns no Vulkan object. |
| A scene graph, a transform hierarchy, an ECS | The application. `compose` multiplies two transforms; it keeps no parent link. |
| Camera controllers (orbit, fly, input handling) | The application. A `View` is a value the application rebuilds when its camera moves. |
| A general math library (quaternion algebra, operators) | Not provided. Only what the data contracts need exists, as free functions on `std::array` types. |
| Culling and picking | [Geometry](geometry.md). Rendering produces the matrices and options; Geometry reads them. |

## Public dependencies

Public dependencies: `Terreate::Geometry` and `Terreate::Core` (`Result`, `Error`), nothing else. Rendering never links
or includes Asset, Graphics, Platform or an Integration, and includes no third-party header, so a consumer that requests
`Rendering` receives Geometry and Core and is never asked for Vulkan or GLFW.
`tests/cmake/include_boundary_rules.cmake` allows the component `rendering` to include `geometry` and `core` only;
`cmake.component_matrix` and `cmake.package_smoke` check the build and the installed package.

Build: `TERREATE_BUILD_RENDERING` (default ON when `TERREATE_BUILD_GEOMETRY` is ON, OFF otherwise, so a configuration that turns Geometry off keeps configuring). It requires `TERREATE_BUILD_CORE=ON` and `TERREATE_BUILD_GEOMETRY=ON`
and never enables either implicitly (a configure error names the missing one). Target `Terreate::Rendering`,
`find_package(Terreate REQUIRED COMPONENTS Rendering)`; the request imports Rendering, Geometry and Core.

## Conventions added by Rendering

Everything not listed here is Geometry's.

- A rotation is a quaternion `(x, y, z, w)` (`Quat = std::array<float, 4>`), the identity `(0, 0, 0, 1)`, as in glTF and
  Asset.
- The model matrix of a `Transform` is `T * R * S`: scale first, then rotate, then translate.
- View space is right-handed, the camera looks down -Z with +Y up and +X to the right.
- A projection is described by `ProjectionOptions { DepthRange depth; bool reversed_z; bool infinite_far; }`. Every
  field is required and nothing has a default. A zero `depth` (the value of `ProjectionOptions{}`) is
  `RenderingError::invalid_option`, exactly as a zero `DepthRange` is invalid for Geometry. The two `bool`s of an
  initialiser that omits them are `false` (the C++ rule; a library cannot see it).
- `frustumOptions(options, normalize_planes)` and `unprojectOptions(options)` turn the same value into the option structs
  of `geometry::extractFrustum` and `geometry::screenToRay`. The caller states the projection once.
- Distances (`near_distance`, `far_distance`) are positive distances in front of the camera, not view-space `z` values.
- The `y` flip of Vulkan is inside the projection matrix (`P[5] < 0`), so the view matrix and world space are y-up and
  the image is not upside down.

## Types

| Type | Members | Invariant |
| --- | --- | --- |
| `Transform` | `Vec3 translation{0,0,0}; Quat rotation{0,0,0,1}; Vec3 scale{1,1,1}` | all finite; `abs(length(rotation) - 1) <= quaternion_length_tolerance` (1e-3, the tolerance of Asset's model validation). Zero or negative scale is a valid value (a negative scale mirrors); a zero scale makes the matrix singular. The default member values are the identity. |
| `Mat3` | `std::array<float, 9>`, `m[column * 3 + row]` | The normal matrix. Not padded: copy columns into `vec4`s for std140. |
| `ProjectionOptions` | `depth`, `reversed_z`, `infinite_far` | `depth` is a named `DepthRange`; `infinite_far` is invalid for an orthographic projection. |
| `PerspectiveFov` | `fov_y` (radians), `aspect`, `near_distance`, `far_distance` | `0 < fov_y < pi`, `aspect > 0`, `near_distance > 0`, finite `far_distance > near_distance` (unread when `infinite_far`). |
| `PerspectiveTan` | `tan_half_fov_y`, `aspect`, `near_distance`, `far_distance` | As above with `tan_half_fov_y` finite and positive. |
| `Orthographic` | `left, right, bottom, top, near_distance, far_distance` | all finite; `right > left`, `top > bottom`, `far_distance > near_distance` (near may be zero or negative). |
| `View` | `Mat4 view; Mat4 projection; ProjectionOptions options` | `makeView` checks both matrices finite, `view` affine (`geometry::isAffine`) and `options.depth` named. It cannot check that `options` matches `projection`: pass the options the projection was built with. |

`View` is plain, inspectable data and holds no state beyond its three members. `viewProjection(view)` is
`projection * view`; `inverseViewProjection(view)` is its inverse (`geometry::invert`), the matrix `screenToRay` takes.

## Functions

- `validate(Transform)`: the first violation (`non_finite_input`, then `invalid_rotation`).
- `toMatrix(Transform) -> Mat4` and `compose(parent, child) -> Mat4`: hot path, no validation, arithmetic only. The
  rotation part divides by `|q|^2` instead of requiring a unit quaternion, so a quaternion inside the 1e-3 tolerance
  still gives an orthonormal matrix. `compose` returns a `Mat4`, not a `Transform`, because the product of two TRS
  transforms is not a TRS in general (a non-uniform scale after a rotation shears).
- `normalMatrix(Mat4) -> Result<Mat3>`: the inverse transpose of the upper 3x3 (cofactors over the determinant, binary64),
  with Geometry's `invertAffine` singularity rule (`|det| <= 1e-12 * scale^3`). The translation and bottom row are
  ignored; the result is not normalised and a mirror is not corrected. `transformVector(Mat3, Vec3)` applies it (compiled in the library like the rest).
- `lookAt(eye, target, up)` and `lookTo(eye, forward, up)`: rows `r`, `u`, `-f` with `f = normalize(forward)`,
  `r = normalize(f x up)`, `u = r x f`; `up` need not be unit or orthogonal.
- `perspectiveFov`, `perspectiveTan`, `orthographic`: the matrices are tabulated in the header comments (the depth
  coefficients `a` and `b` of `z_clip = a * z_view + b` for every combination of depth range, reversed Z and infinite far;
  `w = -z_view`).
- `makeView`, `viewProjection`, `inverseViewProjection`, `frustumOptions`, `unprojectOptions`.

### Reading the matrices with Geometry

```cpp
namespace rendering = terreate::rendering;
namespace geometry = terreate::geometry;

const rendering::ProjectionOptions options{.depth = geometry::DepthRange::zero_to_one,
                                           .reversed_z = true,
                                           .infinite_far = true};
auto look = terreate::unwrap(rendering::lookAt({0, 2, 8}, {0, 0, 0}, {0, 1, 0}));
auto proj = terreate::unwrap(rendering::perspectiveTan({0.5F, 16.0F / 9.0F, 0.1F, 0.0F}, options));
auto view = terreate::unwrap(rendering::makeView(look, proj, options));

auto frustum = terreate::unwrap(geometry::extractFrustum(rendering::viewProjection(view),
                                                        rendering::frustumOptions(options, true)));
auto inverse = terreate::unwrap(rendering::inverseViewProjection(view));
auto ray = geometry::screenToRay({0, 0, 1280, 720}, {640, 360}, inverse,
                                 rendering::unprojectOptions(options));
```

The far distance is not read when `infinite_far` is true.

## Lights (part 2)

`<terreate/rendering/light.hpp>`: the three punctual lights of glTF `KHR_lights_punctual` as CPU-side values. They use
the units, colour space and limits of glTF and of Asset's `LightData` (`modules/asset/.../model_data.hpp`, validated in
`model_data.cpp`), so the bridge of part 3 ([Asset-Rendering Integration](asset_rendering.md)) is a member-by-member copy plus the placement.

| Type | Members | Invariant |
| --- | --- | --- |
| `DirectionalLight` | `Vec3 color{1,1,1}; float intensity = 1; Vec3 direction{0,0,-1}` | `color` each in 0..1 (linear RGB); `intensity` in lux, finite and >= 0; `direction` is the way the light travels, unit length within `light_direction_tolerance` (1e-3). No position, no range. |
| `PointLight` | `color; intensity; std::optional<float> range; Vec3 position` | `intensity` in candela; `range` none (no limit) or finite and > 0; `position` finite. No direction, no cone. |
| `SpotLight` | `color; intensity; range; position; direction; float inner_cone_angle = 0; float outer_cone_angle = pi/4` | As the point light, plus a unit `direction` (the cone axis, the way the light travels) and `0 <= inner < outer <= pi/2` (radians; the limit is the `float` `light_max_cone_angle`, as in Asset). |
| `Light` | `std::variant<DirectionalLight, PointLight, SpotLight>` | `validate(Light)` dispatches. |

Decision: three types and a variant, not one struct with a kind. Each kind then carries exactly the properties glTF gives
it, so a directional light with a range or a point light with a cone cannot be written (Asset's single `LightData` has to
ignore those members by kind). The cost, a `std::visit` for a consumer that treats all kinds alike, is small; the types
are plain aggregates and the variant order (directional, point, spot) is the order of `asset::LightType`.

Position and direction are in WORLD space and held explicitly: a light does not refer to a node and no matrix is stored.
`direction` is the direction the light travels (from the light into the scene), not the direction to the light; a shader
that wants the "to the light" vector negates it.

Placement, glTF's rule: a light shines along the node's local -Z.

- `lightPosition(Mat4)`: the translation, elements 12 to 14. Hot path, no failure.
- `lightDirection(Mat4) -> Result<Vec3>`: the normalised negated third column (elements 8 to 10), i.e. the image of -Z.
  Only those elements are read. A rotation turns it; a positive scale (uniform or not) does not change it; a mirror in x
  or y alone does not change it; a negative z scale flips it (the column then points the other way, exactly as the
  transformed -Z axis does). A zero column (a zero z scale) gives `invalid_light_direction`; a NaN or infinity gives
  `non_finite_input`. Arithmetic is Geometry's `normalize` (binary64, rounded once; tiny and huge columns do not
  overflow).
- `makeDirectionalLight`, `makePointLight`, `makeSpotLight`, each from a `Mat4` or a `Transform`: they read only what the
  kind has (a directional light ignores the translation, a point light the rotation), reject a matrix whose bottom row is
  not `(0, 0, 0, 1)` (`invalid_matrix`), and return a light that passed `validate`. The `Transform` form validates exactly the
  parts the kind uses, like the `Mat4` form: a directional light the rotation (finite, unit length) and the z scale, a point
  light the translation, a spot light all three; a NaN in an unused part (a translation for a directional light, a rotation
  for a point light, the x and y scale for any kind) is not seen, and for equivalent inputs both forms give the same result or
  error. (Before this change the `Transform` form validated the whole transform; see the CHANGELOG.)

`validate` reports the first violation in this order: every component finite (`non_finite_input`, including an
infinite `range`), then values (`invalid_light_value`), then the direction (`invalid_light_direction`).

Not included on purpose: precomputed spot cone cosines (`cos(outer)`, `1 / (cos(inner) - cos(outer))`): there is no
consumer yet, and they are two calls to `std::cos` that the consumer of the renderer (#289) can add where it needs them;
a GPU or std140 layout; the glTF attenuation `clamp(1 - (d / range)^4, 0, 1) / d^2` and the spot angular falloff (the
renderer evaluates them); shadows.

## Materials (#289 part 1)

`<terreate/rendering/material.hpp>`: the glTF metallic-roughness material as a THIN CPU value. It holds resolved factors
and a DESCRIPTION of every texture slot, not images. It includes no Asset header (the Asset bridge is
`toMaterial` in the [Asset-Rendering Integration](asset_rendering.md)), knows no image, sampler, Vulkan object, descriptor
or shader, and uploads nothing: binding a material to the GPU is part 2 of #289, in the [Rendering-Graphics Integration](rendering_graphics.md#the-pbr-preset-289-part-2), and a custom material or shader
path never needs this type. All factors are LINEAR values.

| Type | Content |
| --- | --- |
| `Material` | `base_color_factor` (`Color4`, each 0..1), `metallic_factor`, `roughness_factor` (0..1), `normal_scale` (finite), `occlusion_strength` (0..1), `emissive_factor` (`Vec3`, each 0..1), `emissive_strength` (finite, >= 0), `alpha_mode` (REQUIRED), `alpha_cutoff` (finite, >= 0), `double_sided`, `unlit` and five `std::optional<TextureSlot>` (`base_color_texture`, `metallic_roughness_texture`, `normal_texture`, `occlusion_texture`, `emissive_texture`); empty means no texture. |
| `TextureSlot` | `texture` (an index into the APPLICATION's texture table; this module never dereferences it and accepts any value), `texcoord` (the `TEXCOORD_n` set), `transform` (optional), `role` (REQUIRED). |
| `TextureTransform` | glTF `KHR_texture_transform`: `offset`, `rotation` (radians, counter-clockwise), `scale`, and an optional `texcoord` that replaces the slot's set. `uv' = T(offset) * R(rotation) * S(scale) * uv`. All values finite; a zero scale is valid. `effectiveTexcoord(slot)` returns the set to read. |
| `TextureRole` | `srgb_color`, `linear_data`, `normal_map` (values 1 to 3; 0 is invalid). |
| `AlphaMode` | `opaque`, `mask`, `blend` (values 1 to 3; 0 is invalid). |

The colour-space role says how the TEXTURE of a slot is read, so a GPU layer can pick the image format (an sRGB format for
`srgb_color`, UNORM for `linear_data` and `normal_map`) from the slot, not from the image. glTF fixes the role of every
place, and `validate` enforces it:

| Slot | Role | Texture channels |
| --- | --- | --- |
| `base_color_texture` | `srgb_color` | RGB colour (sRGB), alpha (linear) |
| `emissive_texture` | `srgb_color` | RGB colour (sRGB) |
| `metallic_roughness_texture` | `linear_data` | roughness in G, metalness in B |
| `occlusion_texture` | `linear_data` | occlusion in R |
| `normal_texture` | `normal_map` | tangent-space normal, `2 * x - 1` |

**No hidden defaults.** `alpha_mode` and every slot's `role` are required: a zero value is rejected by `validate`
(`invalid_option`), so a default-constructed `Material` is not valid until a policy is chosen. The numeric members carry
glTF's defaults so a partly filled material is the glTF material, and `defaultMaterial()` writes the whole table out,
inspectable and pinned by `rendering.material`:

| Member | `defaultMaterial()` |
| --- | --- |
| `base_color_factor` | `(1, 1, 1, 1)` |
| `metallic_factor`, `roughness_factor` | 1, 1 |
| `normal_scale`, `occlusion_strength` | 1, 1 |
| `emissive_factor`, `emissive_strength` | `(0, 0, 0)`, 1 |
| `alpha_mode`, `alpha_cutoff` | `opaque`, 0.5 |
| `double_sided`, `unlit` | false, false |
| every texture slot | none |

`validate(Material)` returns the first violation in this order: `non_finite_input` (a NaN or infinite factor, scale,
strength, cutoff or transform value), `invalid_option` (an unnamed `alpha_mode` or slot `role`), `invalid_material_value`
(a colour component, metallic, roughness or occlusion strength outside 0..1; a negative emissive strength or alpha
cutoff), `invalid_texture_slot` (a role that is not the role of its place). These are the limits of Asset's
`MaterialData` validation; the differences (non-finite versus out of range, the unnamed enum) are listed in
[Asset-Rendering Integration](asset_rendering.md#materials-289-part-1).

### Plan of #289

| Part | Content | State |
| --- | --- | --- |
| 1 | The CPU `Material`, `validate`, `defaultMaterial`, and `toMaterial` in the Asset-Rendering Integration with the ignored-extension report | implemented |
| 2 | GPU binding (a per-material descriptor set 1: a uniform block and five textures) and the `pbr` shader preset with a directional light and IBL, in the [Rendering-Graphics Integration](rendering_graphics.md#the-pbr-preset-289-part-2); the texture and sampler helpers are in the Asset-Graphics Integration | implemented |
| Later | Punctual lights in the PBR shader, further extensions (clearcoat, sheen, transmission and the others `toMaterial` reports as ignored) | not planned in detail |

## Draw order: view-space depth and a stable sort (#287 part 2)

`<terreate/rendering/depth_sort.hpp>` gives the numbers and the one sort that a draw order needs, and nothing else. The
application owns the objects, their bounds, the culling and the draw order; Rendering owns no list and sorts only an
index array the application hands in. CPU only, no state, no allocation of its own except the temporary buffer of a
stable sort.

```cpp
std::vector<float> depth(objects.size());
for (std::size_t i = 0; i < objects.size(); ++i)
  depth[i] = rendering::viewDepth(view, objects[i].world_bounds);   // Aabb, Sphere or a point
std::vector<std::uint32_t> order = /* the indices of the visible see-through objects */;
const auto nan_keys = rendering::sortByDepth(order, depth, rendering::DepthSortOrder::back_to_front);
for (const std::uint32_t i : order) draw(objects[i]);
```

**The key.** `viewDepth(view, point)` is the VIEW-SPACE depth: the distance in front of the camera measured along the
viewing direction, `-z_view` of the point (the view space is right-handed and looks down -z). Positive in front of the
camera, 0 on its plane, negative behind it, larger is farther. It is the third row of `view.view` applied to the point, in
binary64 and rounded once. Consequences that are pinned by `rendering.depth_sort`:

- It is the distance along the forward axis, not the Euclidean distance to the eye. A point at the side of the picture is
  nearer in depth than its distance suggests, which is what the depth test compares.
- It does not read `view.projection` or `view.options`. A perspective, an orthographic, a reversed-Z, an infinite-far and
  an OpenGL-range `View` of the same `view` matrix give the same key, and sorting by it gives the same order that the
  clip-space depth gives for every `ProjectionOptions` (the clip depth grows with the key for standard Z and shrinks for
  reversed Z; the key is the convention-free one). The bottom row of the view matrix is not read (a view matrix is affine).
- The `Aabb` and `Sphere` overloads use the CENTRE only (`(min + max) / 2` in binary64, so a box from -3e38 to 3e38 has
  the centre 0): the extent and the radius play no part. Choose the bounds (or the reference point) the application wants
  to order by; two objects that interpenetrate or surround each other have no correct order by any single key.

**The sort.** `sortByDepth(indices, depth, order)` reorders `indices` so that `depth[indices[k]]` runs from the largest
to the smallest (`DepthSortOrder::back_to_front`, for see-through objects: each is blended over what lies behind it) or
from the smallest to the largest (`front_to_back`, for opaque ones: early depth rejection). `DepthSortOrder` is
required: there is no default and 0 is `invalid_option`. It is STABLE: equal keys (`-0` equals `+0`) keep the order they
had in `indices`, so the result is deterministic and the application breaks ties by ordering the array first. `indices`
may be a subset and may repeat an index; `depth` is never changed.

**Degenerate input is explicit.** `viewDepth` never fails: NaN in the point, the bounds or the view matrix gives NaN, an
infinite coordinate gives an infinite key (NaN when infinities cancel), a result beyond `float` becomes infinity.
`sortByDepth` treats infinities as ordinary values and moves every NaN key to the END, in both orders, keeping their
relative order, and returns how many there were (the application may drop them or report a broken transform). An index
not below `depth.size()` is `index_out_of_range` and an `order` that is not an enumerator is `invalid_option`; both are
checked before anything moves, so `indices` is untouched on error.

This is not batching: grouping the draws of one mesh and one pipeline into one instanced draw is the application's job
(see [Rendering-Graphics Integration](rendering_graphics.md)), and indirect-draw batching is #357.

## Numerics

- Public values are `float`; internal sums, products, determinants and the depth coefficients are binary64, rounded to
  `float` once at the end.
- `toMatrix`, `compose`, `normalMatrix`, `lookAt`, `lookTo`, `perspectiveTan`, `orthographic` use only `+ - * /` and
  `sqrt` (a correctly rounded IEEE operation): bit-reproducible on every conforming implementation. Their golden hashes
  are pinned by `rendering.transform` and `rendering.view`.
- `perspectiveFov` calls `std::tan` in binary64. A libm may differ in the last bit of that value, so the matrix can differ
  in its last bit across libm implementations; its tests compare with a tolerance and say so. The result of
  `perspectiveFov` is not equal to `perspectiveTan(tan(fov/2) rounded to float)`: the tangent is not rounded to `float`
  in between. Use `perspectiveTan` for reproducible results.
- The library is compiled with `-ffp-contract=off` and never `-ffast-math`. Unlike Geometry's header-only helpers, the Rendering functions live in the library, whose build flags fix the contraction. Checked by hand once (not by a CTest variant): the golden hashes are unchanged when the library and tests are built with `-ffp-contract=on` and `=fast` without FMA hardware flags, but a library built with `-mfma -ffp-contract=fast` gives different last bits (observed for `rendering.view`), which is why the target sets the flag.
- No offset is a negative zero by accident: the orthographic offsets are computed as `0 - x`.

## Errors and diagnostics

`RenderingError : std::uint8_t`, category name `terreate.rendering` (`rendering_error_category()`,
`make_error_code(RenderingError)`). Values start at 1 and are APPENDED only.

| Value | Number | Reported when |
| --- | --- | --- |
| `non_finite_input` | 1 | A component of an input is NaN or infinite (`validate`, `normalMatrix`, `lookAt`, `lookTo`, `makeView`). |
| `invalid_rotation` | 2 | `validate(Transform)`: the quaternion length is not within 1e-3 of 1 (including the zero quaternion). |
| `singular_matrix` | 3 | `normalMatrix`: the 3x3 is singular under the rule, or an element does not fit in a `float`. |
| `degenerate_view` | 4 | `lookAt`, `lookTo`: zero forward direction (`eye == target`), zero up, up parallel to forward within `view_parallel_tolerance` (1e-6 sine), or an element beyond the `float` range. |
| `invalid_projection` | 5 | A projection parameter is out of its range, or an element does not fit in a `float`. |
| `invalid_option` | 6 | An unnamed `DepthRange` (including a zero-initialised `ProjectionOptions`), or an infinite far plane requested for an orthographic projection. |
| `invalid_matrix` | 7 | `makeView`: the view matrix is not affine. |
| `invalid_light_value` | 8 | A light value is out of range: a colour component outside 0..1, a negative intensity, a range not above 0, cone angles that break `0 <= inner < outer <= pi / 2` (`validate`, the light builders). |
| `invalid_light_direction` | 9 | A light direction is not unit length within `light_direction_tolerance` (1e-3), or a placement matrix has a zero third column so no direction exists. |
| `index_out_of_range` | 10 | `sortByDepth`: an index is not below the size of the depth array. |
| `invalid_material_value` | 11 | `validate(Material)`: a factor outside 0..1 where glTF says so, a negative `emissive_strength` or `alpha_cutoff`. |
| `invalid_texture_slot` | 12 | `validate(Material)`: a texture slot whose `role` is not the role of its place. |

`inverseViewProjection` returns Geometry's errors unchanged (`GeometryError::non_finite_input`,
`GeometryError::singular_matrix`): Rendering does not translate another module's error. A `Result` error carries the
operation name and a short detail text. Failures are values; there is no exception and no assertion.

## Ownership, execution and configuration

Every type is an owning, copyable plain value with no pointer; nothing borrows. Every function is pure, with no global
state and no thread of its own, so independent calls may run concurrently (not tested concurrently: there is no shared
state to race on). There is no device or backend: nothing is requested or negotiated. Required dependencies: Geometry and
Core; optional: none. There is no native escape hatch: the types are plain data and every member is readable.

## Relations to other work

| Work | Relation |
| --- | --- |
| #286 (common data) | This module. Geometry already holds the Bounds and View/unproject conventions; Rendering holds `Transform`, the camera `View` and `Light`. |
| #287 (mesh rendering) | Implemented as the separate [Rendering-Graphics Integration](rendering_graphics.md), a consumer of `Transform`, `View` and `DirectionalLight`. Part 2 adds the CPU draw-order helpers of this module (`viewDepth`, `sortByDepth`, see "Draw order"). |
| #289 (PBR) | Part 1 is the CPU `Material` of this module (see "Materials"); part 2, the GPU binding and the PBR shader, is in the Rendering-Graphics Integration (see its "The PBR preset"). |
| Geometry (#326, #327, #328) | The conventions and the reader of `ProjectionOptions` (frustum extraction, screen picking). |
| Asset | Not a dependency. `Transform` mirrors `asset::TrsTransform`; the bridge is part 3, the separate [Asset-Rendering Integration](asset_rendering.md). |

## Plan of #286

| Part | Content | State |
| --- | --- | --- |
| 1 | Module skeleton, `Transform`, `View`, view and projection builders, the integration with Geometry's frustum and picking | implemented (#562) |
| 2 | Lights: `DirectionalLight`, `PointLight`, `SpotLight`, `Light`, `validate`, the -Z placement helpers and builders | implemented (#564) |
| 3 | The Asset bridge: the separate Integration `Terreate::IntegrationAssetRendering` (`asset::TrsTransform`, `MatrixTransform`, `NodeTransform` to `Transform` and `Mat4`; `asset::LightData` plus a world placement to `Light`) | implemented; the plan of #286 is complete |

## What is not covered

Lights beyond the three glTF kinds (area lights, IES profiles), precomputed spot cone cosines (add them when a consumer exists), shadows; walking a `ModelData` hierarchy to world matrices (not Rendering: `worldPlacements` of the [Asset-Rendering Integration](asset_rendering.md), called by the application when it wants it); GPU uniform layouts (a `Mat3` is unpadded); asymmetric perspective frusta (an off-centre
frustum); a camera or controller type; a scene or a draw list (the draw-order helpers sort an index array the application owns); transform hierarchies; the inverse or interpolation of a `Transform`
(use `geometry::invertAffine` on `toMatrix`); concurrency tests.

## Tests

`rendering.transform` (hand-computed matrices, the textbook rotation formula, orthonormality, `compose`, validation,
`normalMatrix` perpendicularity, error paths, golden hash), `rendering.view` (hand-computed look and projection matrices
for all eight depth combinations, depth mapping of near and far, error paths, `View`, golden hash), `rendering.integration`
(for every depth range x reversed Z x finite / infinite far: Geometry's `extractFrustum` classifies known points, and
`screenToRay` gives rays through known pixels, with the y flip and handedness checked end to end; an orthographic case; a
model-space `P * V * M` frustum), `rendering.material` (the defaults table pinned member by member, every range and non-finite value, every slot role and unnamed enum, the order of the errors, the error values), `rendering.light` (hand-computed directions for rotated, scaled, mirrored and flipped placements, an independent quaternion formula, every validation error and its order, the builders, degenerate inputs, a golden hash of the arithmetic-only `lightPosition` and `lightDirection`). `rendering.depth_sort` (hand-computed depths for axis-aligned cameras, the planar-not-Euclidean rule, the Aabb and Sphere centres, NaN and infinite input, the same key and the clip-depth direction for eight projection options, both orders, stable ties, subsets, NaN keys last and counted, the two errors leaving the array untouched, a 500-key reference). Each test links Rendering only.
