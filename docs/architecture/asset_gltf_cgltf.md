# cgltf Adapter: decoding glTF and GLB to ModelData (#278)

`Terreate::AdapterAssetGltfCgltf` (`terreate::adapter::asset_gltf_cgltf`) decodes a glTF 2.0
document, as `.gltf` JSON or `.glb` binary, into an Asset `ModelData`. Its header is
`<terreate/adapter/asset_gltf_cgltf/decoder.hpp>`. It implements the decode contracts of Asset
(`asset::DecodeInput`, `asset::DecodeLimits`, `asset::ResolveSession`, `asset::DecodeDiagnostic`,
`asset::DecodeProvenance`; see [Asset](asset.md)) with one backend,
[cgltf](https://github.com/jkuhlmann/cgltf), which is a private implementation detail.

## Responsibility and non-goals

One function does the job: `decodeGltf(input, resolver, image_decoder, options, draco_decoder, meshopt_decoder)` returns a
`GltfDecodeResult`: a valid `ModelData`, the diagnostics, the provenance (the source and every external
resource that was requested) and what the file header said.

Non-goals:

- **No file system, no network, no path.** The input is a borrowed span of bytes plus a source identity
  (`asset::DecodeInput`). An external buffer or image is asked for through the application's
  `asset::ResourceResolverView`; the Adapter never opens anything itself and cgltf's own file and URI
  loading is never called. A path-based convenience is composed outside, see
  [Composing a file-reading layer](#composing-a-file-reading-layer).
- **No image codec.** glTF images are decoded to `ImageData` by an application-provided callable
  (`ImageDecoderView`); the Adapter has no dependency on the stb_image Adapter or any other codec.
- **No GPU resource.** The result is CPU data; uploading it is the job of the
  [Asset-Graphics Integration](asset_graphics.md). The Adapter is built and tested without Graphics.
- **No Draco codec.** A primitive compressed with `KHR_draco_mesh_compression` is decoded by an
  application-provided callable (`DracoDecoderView`); the Adapter depends neither on the
  [Draco Adapter](asset_draco.md) nor on libdraco (see
  [Composing with the Draco Adapter](#composing-with-the-draco-adapter)).
- **No Basis Universal transcoder.** A `KHR_texture_basisu` source is only parsed (`asset::parseKtx2`) and kept; the application transcodes it with the [Basis Universal Adapter](asset_basisu.md). This Adapter depends neither on that Adapter nor on Basis Universal (see
  [Composing with the Basis Universal Adapter](#composing-with-the-basis-universal-adapter)).
- **No meshopt codec.** A buffer view compressed with `EXT_meshopt_compression` is decoded by an
  application-provided callable (`MeshoptDecoderView`); the Adapter depends neither on the
  [meshoptimizer Adapter](asset_meshopt.md) nor on meshoptimizer (see
  [Composing with the meshoptimizer Adapter](#composing-with-the-meshoptimizer-adapter)).
- No animation, skinning, morph targets, cameras, extensions other than Draco and meshopt (each only with a decoder bound) and the applied ones,
  tangent or normal generation, unit or handedness conversion, or material variants. All of these are *reported*, never silently dropped (see
  [What is supported](#what-is-supported)).
- No hidden loader, cache, thread or global state. The call decodes on the calling thread and returns.

## Public dependencies

Exactly `Terreate::Asset` (and Core through it). cgltf is **not** a dependency of anything a consumer
sees: it is compiled into the Adapter's static library, no public header includes it, no usage
requirement names it, and the installed package needs no `find_dependency` for it. The stb_image Adapter
is not a dependency either, and the two Adapters do not link each other. The component matrix and the
package smoke test check that the target links exactly Asset, that no cgltf header or reference is
installed, that a consumer built with the Vulkan and GLFW searches disabled links, and that no other
component links the Adapter. Asset never depends on the Adapter.

## What is supported

| glTF | Result in `ModelData` |
| --- | --- |
| scenes, `scene` | `ModelScene` per scene (name, roots), `default_scene` |
| nodes: `children`, `mesh`, `name`, TRS or `matrix` | one `ModelNode` per node, in file order; `TrsTransform` or `MatrixTransform` |
| meshes, primitives | one `ModelMesh` per mesh and one `ModelPrimitive` plus one `MeshData` per primitive |
| attributes `POSITION`, `NORMAL`, `TANGENT`, `TEXCOORD_n`, `COLOR_n` | float32 streams of `MeshData` (`float32x3`, `x3`, `x4`, `x2`, `x3` or `x4`) |
| `indices` (unsigned byte, short, int) | `uint16` (byte and short) or `uint32`; none stays non-indexed |
| modes points, lines, line strip, line loop, triangles, triangle strip, triangle fan | `point_list`, `line_list`, `line_strip`, `line_strip` (loop, closed, see below), `triangle_list`, `triangle_strip`, `triangle_fan` |
| sparse accessors, normalized 8/16-bit integer attributes, accessors without a buffer view | read by the Adapter (see below) |
| `KHR_draco_mesh_compression` on a primitive in mode TRIANGLES, **only when a Draco decoder is bound** | the compressed buffer view goes to the decoder; the decoded streams of the attributes the extension lists and the decoded indices replace the accessor reading for that primitive (other attributes are read as usual); the accessor counts must equal the decoded vertex and index counts (`draco_mismatch`) |
| `EXT_meshopt_compression` / `KHR_meshopt_compression` on a buffer view, **only when a meshopt decoder is bound** (#476) | the extension's compressed range goes to the decoder (modes ATTRIBUTES, TRIANGLES, INDICES; filters NONE, OCTAHEDRAL, QUATERNION, EXPONENTIAL, COLOR); every accessor, sparse accessor and image that reads the view reads the decoded bytes instead of the view's fallback data; see [Composing with the meshoptimizer Adapter](#composing-with-the-meshoptimizer-adapter) |
| materials: `pbrMetallicRoughness` factors and textures, normal, occlusion and emissive textures and factors, `alphaMode`, `alphaCutoff`, `doubleSided` | `MaterialData` with `TextureRef` (texture index, `texCoord` and an optional `TextureTransform`) |
| `KHR_lights_punctual` (#476) | `ModelData::lights` (`LightData`: type, color, intensity, optional range, spot cone angles) and `ModelNode::light`; see [Asset](asset.md#lights). Applied: the light is not reported, and the extension may be required. A negative intensity, a color component above 1, a range that is not above 0 or spot cone angles outside 0 <= inner < outer <= pi/2 are errors (`ModelDataError::invalid_light_value`), never clamped. cgltf stores an absent `range` as 0, so a `range` of 0 in the file is read as no limit |
| `KHR_texture_transform` on a texture view the Adapter reads (base color, metallic-roughness, normal, occlusion, emissive), `KHR_materials_emissive_strength`, `KHR_materials_unlit` (#476) | `TextureRef::transform` (an own `texCoord` of the extension replaces `TextureRef::texcoord`), `MaterialData::emissive_strength`, `MaterialData::unlit`; see [Asset](asset.md#materials). They are applied: not reported as unsupported, and accepted when listed in `extensionsRequired`. A negative emissive strength, a non-finite transform value or a negative transform `texCoord` is an error, never clamped |
| `KHR_materials_ior`, `KHR_materials_specular` (#476, step 1 of the material extensions) | `MaterialData::ior` (`std::optional<float>`) and `MaterialData::specular` (`std::optional<SpecularData>`: `factor`, `texture`, `color_factor`, `color_texture`); see [Asset](asset.md#materials). Applied and data only: not reported as unsupported, and accepted when listed in `extensionsRequired` without any decoder. An extension that is in the file is present in the data (`ior` stored as 1.5 when the extension names no value, as cgltf does); one that is absent leaves the member empty. The specular strength texture is read as `linear` and the specular color texture as `srgb`, so the image interpretation machinery covers them; a `KHR_texture_transform` on them is kept. An `ior` below 1, a specular factor outside 0..1 or a negative specular color is `invalid_material_value`, never clamped |
| `KHR_materials_transmission`, `KHR_materials_volume` (#476, step 2 of the material extensions) | `MaterialData::transmission` (`std::optional<TransmissionData>`: `factor`, `texture`) and `MaterialData::volume` (`std::optional<VolumeData>`: `thickness_factor`, `thickness_texture`, `attenuation_distance`, `attenuation_color`); see [Asset](asset.md#materials). Applied and data only, like IOR and specular: not reported as unsupported, accepted in `extensionsRequired` without any decoder, present in the data when in the file (the extension without values stores its defaults). The transmission and thickness textures are read as `linear`; a `KHR_texture_transform` on them is kept. cgltf stores an absent `attenuationDistance` as `FLT_MAX` (the extension default is infinity): that value is read as an **empty** `attenuation_distance` (infinite), anything else must be finite and above 0. A transmission factor outside 0..1, a negative thickness, an attenuation color outside 0..1 or a distance of 0 or below is `invalid_material_value`, never clamped. `volume` is only meaningful with `transmission` (or diffuse transmission), but each is read independently and the pair is not cross-validated (the consumer's concern); `unlit` keeps the data without effect |
| `KHR_materials_clearcoat`, `KHR_materials_sheen` (#476, step 3 of the material extensions) | `MaterialData::clearcoat` (`std::optional<ClearcoatData>`: `factor`, `texture`, `roughness_factor`, `roughness_texture`, `normal_texture`, `normal_scale`) and `MaterialData::sheen` (`std::optional<SheenData>`: `color_factor`, `color_texture`, `roughness_factor`, `roughness_texture`); see [Asset](asset.md#materials). Applied and data only, like the earlier material extensions: not reported as unsupported, accepted in `extensionsRequired` without any decoder, present in the data when in the file (the extension without values stores its defaults: clearcoat 0/0, sheen black and 0). The clearcoat intensity and roughness textures are read as `linear`, the coat normal texture as `normal_map`, the sheen color texture as `srgb` and the sheen roughness texture as `linear`; a `KHR_texture_transform` on them is kept. cgltf sets the coat normal view's scale to 1 only when the view is in the file, so `normal_scale` is read only then (default 1), like the base `normal_scale`. A factor, roughness or sheen color component outside 0..1 or a non-finite coat normal scale is `invalid_material_value`, never clamped; `unlit` keeps the data without effect |
| `KHR_materials_iridescence`, `KHR_materials_dispersion` (#506, step 1 of the second set of material extensions) | `MaterialData::iridescence` (`std::optional<IridescenceData>`: `factor`, `texture`, `ior`, `thickness_min`, `thickness_max`, `thickness_texture`) and `MaterialData::dispersion` (`std::optional<float>`); see [Asset](asset.md#materials). Applied and data only, like the earlier material extensions: not reported as unsupported, accepted in `extensionsRequired` without any decoder, present in the data when in the file. cgltf fills the extension defaults when a value is absent, so the extension without values stores iridescence factor 0, ior 1.3, thickness 100 and 400 nm, and dispersion 0. Both iridescence textures (intensity, thickness) are read as `linear`; a `KHR_texture_transform` on them is kept. A factor outside 0..1, an iridescence ior below 1, a negative or non-finite thickness or a negative or non-finite dispersion is `invalid_material_value`, never clamped; a thickness maximum below the minimum is not refused (the extension states no order); `unlit` keeps the data without effect |
| `KHR_materials_anisotropy`, `KHR_materials_diffuse_transmission` (#506, step 2 of the second set of material extensions, which completes the series) | `MaterialData::anisotropy` (`std::optional<AnisotropyData>`: `strength`, `rotation`, `texture`) and `MaterialData::diffuse_transmission` (`std::optional<DiffuseTransmissionData>`: `factor`, `texture`, `color_factor`, `color_texture`); see [Asset](asset.md#materials). Applied and data only, like the earlier material extensions: not reported as unsupported, accepted in `extensionsRequired` without any decoder, present in the data when in the file. cgltf leaves anisotropy strength and rotation at 0 and fills diffuse transmission factor 0 and color white when a value is absent, so the extension without values stores exactly those defaults. The anisotropy texture holds a direction (red, green) and a strength (blue) and is read as `linear` data, **not** as a normal map; the diffuse transmission factor texture (alpha) is `linear` and its color texture is `srgb`; a `KHR_texture_transform` on them is kept. An anisotropy strength, diffuse transmission factor or color component outside 0..1, or a non-finite value (also a non-finite rotation), is `invalid_material_value`, never clamped; any finite rotation is kept; `unlit` keeps the data without effect. After this step the only material extension cgltf recognizes that is still reported (and refused when required) is `KHR_materials_pbrSpecularGlossiness`, deliberately: it is deprecated and converting it would fix a quality policy |
| `KHR_texture_basisu` on a texture (#325, #476) | the KTX2 file of the extension's `source` is loaded like any image resource (a `uri` through the resolver or a data URI, or a `bufferView`), charged against `max_decoded_bytes`, and **parsed, not transcoded** (`asset::parseKtx2`) into `ModelData::compressed_images`; `TextureData::compressed_image` names it. Applied: not reported as unsupported, and accepted when listed in `extensionsRequired` **without any decoder** (the Adapter only parses). See [KHR_texture_basisu](#khr_texture_basisu) and [Composing with the Basis Universal Adapter](#composing-with-the-basis-universal-adapter) |
| textures, samplers, images | `TextureData`, `SamplerData`, `ImageData` (through the image decoder), all in file order; the `ImageData` index of a texture is its position among the decoded images (the glTF image index unless a KTX2 source or a skipped fallback comes before it) |
| asset header | `GltfSourceInfo` and `ModelData::custom` (`gltf.container`, `gltf.version`, `gltf.min_version`, `gltf.generator`, `gltf.copyright`) |

Everything else the file contains goes to `ModelData::unsupported` **and** to a `warning` diagnostic with
the code `gltf.unsupported.<kind>` (never silently dropped):

| Kind | What it names | What happens to the rest |
| --- | --- | --- |
| `animation`, `skin`, `camera` | each animation, skin and camera (name, or the index in the detail) | the nodes and meshes are kept |
| `morph-target` | each primitive with targets, each mesh or node with morph weights | the primitive's base geometry is kept |
| `attribute` | `JOINTS_n`, `WEIGHTS_n` and custom (`_NAME`) attributes of a primitive | the other streams are kept. (`MeshData` could hold them as `custom` float streams, but integer joints would be converted without a defined rule, so they are reported instead.) |
| `primitive-mode` | a primitive whose mode is not one of the seven glTF modes (`unknown mode`) | **the primitive is skipped** |
| `primitive` (`no-position`) | a primitive without `POSITION` | the primitive is skipped |
| `mesh` | a mesh none of whose primitives could be kept | no `ModelMesh` is made; the nodes that placed it have no mesh |
| `compression` | `KHR_draco_mesh_compression` **without a bound Draco decoder**, or in a mode other than TRIANGLES (the primitive is skipped; the extension gives no rule for how decoded faces form a strip and does not allow a fan); `EXT_meshopt_compression` on a buffer view **without a bound meshopt decoder** (the view's fallback data is read) | |
| `material-extension` | each material extension that cgltf recognizes and the Adapter does not apply (exactly one: the legacy `KHR_materials_pbrSpecularGlossiness`, deliberately not converted because converting it would fix a quality policy; every other material extension cgltf recognizes is applied: `ior`, `specular`, `transmission`, `volume`, `clearcoat`, `sheen`, `iridescence`, `dispersion`, `anisotropy` and `diffuse_transmission`); a `KHR_texture_transform` inside one of them is not applied either | the core fields are kept |
| `image-fallback` | a PNG/JPEG image that is only the fallback of `KHR_texture_basisu` textures, **when no image decoder is bound** | the image is not decoded; the textures keep their compressed image only |
| `mesh-gpu-instancing`, `material-variants` | `EXT_mesh_gpu_instancing`, `KHR_materials_variants` | the mesh is placed once, the variants are not kept |
| `extension` | every name in `extensionsUsed` and every extension name found on an object, except `KHR_draco_mesh_compression` while a Draco decoder is bound, `EXT_meshopt_compression` and `KHR_meshopt_compression` while a meshopt decoder is bound, and the applied extensions (`KHR_texture_transform`, `KHR_materials_emissive_strength`, `KHR_materials_unlit`, `KHR_materials_ior`, `KHR_materials_specular`, `KHR_materials_transmission`, `KHR_materials_volume`, `KHR_materials_clearcoat`, `KHR_materials_sheen`, `KHR_materials_iridescence`, `KHR_materials_dispersion`, `KHR_materials_anisotropy`, `KHR_materials_diffuse_transmission`, `KHR_mesh_quantization`, `KHR_lights_punctual`, `KHR_texture_basisu`); `EXT_texture_webp` and other texture-source extensions stay reported | |
| `extras` | the objects that carry `extras`, counted per kind of object | the extras themselves are not kept |

A file that lists an extension in `extensionsRequired` is **refused** with
`GltfDecodeError::unsupported_required_extension` (decoding would produce something other than the author
meant); the exceptions are `KHR_draco_mesh_compression`, which is accepted as required **only while a Draco
decoder is bound** (without one it is refused, naming the extension), `EXT_meshopt_compression` and `KHR_meshopt_compression`, accepted as required **only while a meshopt decoder is bound** (the same rule), and the applied extensions (the material extensions texture transform, emissive strength, unlit, IOR, specular, transmission, volume, clearcoat, sheen, iridescence, dispersion, anisotropy and diffuse transmission, `KHR_mesh_quantization`, `KHR_lights_punctual` and `KHR_texture_basisu`), which may be required without a decoder. Other texture-source extensions (such as `EXT_texture_webp`) are refused when required. A document whose `asset.version` is not
2.x, or whose `minVersion` is above 2.0, is `unsupported_version`.

At most 64 items of one diagnostic code and 64 unsupported entries of one kind are listed individually;
one more item with the same code or kind (`name` `(further)`) counts the rest, so the totals are exact
and a hostile file cannot make the report unbounded.

## Mapping rules

   `primitives`. The indices of nodes, scenes, materials, textures and samplers are the glTF
   indices (the indices of images are those of `ModelData::images`, see rule 8). No node is invented per primitive; two nodes that name one mesh share one `ModelMesh`
   indices. No node is invented per primitive; two nodes that name one mesh share one `ModelMesh`
   (instancing). Only `model_meshes` and `primitives` can have fewer entries than the file (skipped
   primitives and meshes, see above), so their indices are the order of the kept ones.
2. **Each glTF primitive becomes one `MeshData`** (plus a `ModelPrimitive` that names it and the material
   index). Vertex data is copied per primitive: accessors that several primitives share are read more than
   once. `MeshData::bounds` is computed from the positions (known, not copied from the file's `min`/`max`,
   which are untrusted); when a position is not finite the bounds stay absent and a warning says so.
3. **Attributes.** `POSITION` and `NORMAL` are `VEC3`, `TANGENT` is `VEC4`, `TEXCOORD_n` is `VEC2`,
   `COLOR_n` is `VEC3` or `VEC4`. Components are `FLOAT`, or a *normalized* 8 or 16-bit integer (signed:
   `max(v / max, -1)`, unsigned: `v / max`), which is converted to float32 with the info diagnostic
   `gltf.attribute.normalized_converted`. A non-normalized integer attribute is refused as `invalid_accessor`, except
   `POSITION` and `TEXCOORD_n` as 8 or 16-bit integers **when the file lists `KHR_mesh_quantization` in
   `extensionsUsed`** (#476): they are converted to float32 as the raw integer values (info diagnostic
   `gltf.attribute.quantized_converted`). The Adapter does **not** dequantize: the scale and offset the file
   expects usually come from a node transform, which `ModelData` keeps as it is. `NORMAL` and `TANGENT` stay
   normalized 8/16-bit integers, as the extension itself requires. Missing normals and tangents are
   **not** generated. The texture coordinate space is not converted: v grows downward in glTF and in
   `MeshData`.
4. **Indices.** Unsigned byte indices are widened to `uint16` (info `gltf.index.widened`); every index must
   be below the vertex count (checked by the Adapter, not left to the later validation). Whether the index
   or vertex count suits the topology is checked by `asset::validate` (an invalid count is reported as the
   `MeshDataError`).
   **Line loops and fans.** Modes 3 (line strip) and 6 (triangle fan) map 1:1 to `line_strip` and
   `triangle_fan`. A line loop (mode 2) has no Vulkan topology, so it becomes a `line_strip` whose last index
   repeats the first; a primitive without indices gets an index buffer `0..n-1, 0` (`uint16`, or `uint32`
   above 65535 vertices). The info diagnostic `gltf.line_loop.closed` states the conversion. The added index
   is counted against `max_decoded_bytes`. A loop of fewer than two elements is not closed and, like a strip
   with one element or a fan with fewer than three, fails the final `asset::validate` of the model: the error is
   `asset::ModelDataError::invalid_mesh`, whose detail names the `invalid_index_count` of the mesh. Nothing else is converted: use `asset::convertTopology` for a
   platform without fans.
5. **Node transforms.** `matrix` becomes a `MatrixTransform` (column-major, as in glTF), translation,
   rotation and scale a `TrsTransform`; a node with neither is the identity TRS. A node with both a matrix and
   TRS values is `malformed_gltf`.
6. **Materials.** The metallic-roughness factors and textures, `normalTexture.scale`,
   `occlusionTexture.strength`, the emissive factor and texture, `alphaMode`, `alphaCutoff` and
   `doubleSided` are copied; the glTF defaults apply to what the file leaves out. A material that
   uses `KHR_materials_pbrSpecularGlossiness` keeps the metallic-roughness defaults (and says so as
   unsupported). A material that samples a `texCoord` set that a primitive using it does not have makes the
   model invalid (`asset::ModelDataError::missing_texcoord_set`): the Adapter does not repair it.
7. **Samplers.** `magFilter` 9728 and 9729 map to nearest and linear; `minFilter` 9728 and 9729 to nearest and
   linear without mip levels, and the four mipmap values to the filter and `SamplerMipmapMode`
   (`nearest_mipmap_linear` is nearest filter, linear mip mode). An undefined filter is the `SamplerData`
   default (linear; linear mip mode for minification). `wrapS` and `wrapT` 10497, 33648 and 33071 map to
   repeat, mirrored repeat and clamp to edge. Any other value is `invalid_resource`.
8. **Images and their color interpretation.** Every glTF image is decoded, in file order (except a `KHR_texture_basisu` source, which is parsed instead, and a fallback-only image while no image decoder is bound, see [KHR_texture_basisu](#khr_texture_basisu); the remaining images are numbered consecutively), through the
   image decoder, with an `ImageDecodeRequest` that carries the bytes, the identity, the declared media
   type, the limits and the **color interpretation chosen from how materials use the image**: `srgb` for
   a base color or emissive texture, `normal_map` for a normal texture, `linear` for a metallic-roughness
   or occlusion texture and for a `KHR_materials_specular` strength texture and for the `KHR_materials_transmission` and `KHR_materials_volume` thickness textures and for the clearcoat intensity, clearcoat roughness, sheen roughness, iridescence, iridescence thickness, anisotropy (a direction and strength texture, not a normal map) and diffuse transmission factor textures, `normal_map` for a clearcoat normal texture, `srgb` for a specular color texture, a sheen color texture and a diffuse transmission color texture. An image that no supported material slot uses is decoded as `srgb` (info
   `gltf.image.interpretation_defaulted`). An image used in two ways is decoded **once**, with the
   interpretation of its first use (materials in file order; base color, metallic-roughness, normal,
   occlusion, emissive, then the specular strength, specular color, transmission, thickness, clearcoat intensity, clearcoat roughness, clearcoat normal, sheen color, sheen roughness, iridescence, iridescence thickness, anisotropy, diffuse transmission and diffuse transmission color textures), and the warning `gltf.image.interpretation_conflict` says so. If the callable
   returns another interpretation than it was asked for, the result is kept as it is and the warning
   `gltf.image.interpretation_mismatch` says so. A texture without an image source is `invalid_resource` (a texture whose only source is an extension the Adapter does not apply, such as `EXT_texture_webp`, is the same error; `KHR_texture_basisu` is applied, see below).
9. **External resources.** A buffer or image URI that is not a `data:` URI is requested through the resolver
   with `ResourceKind::buffer` or `image` (the declared `byteLength` is the `declared_size`): the
   `asset::ResolveSession` normalizes it against the source's base directory (`..` may not escape the
   root, no scheme, no absolute path unless the application allows it in `GltfDecodeOptions::references`),
   enforces the count and size limits and records the request in the provenance. A buffer is loaded the
   first time a kept primitive or image needs it (an animation's or a skin's buffer is never loaded), and
   only once.
10. **`data:` URIs.** Only `data:[<media type>];base64,<payload>` is understood, with padded canonical
    base64. It is decoded by the Adapter, never passed to the resolver (so `allowed_schemes` need not list
    `data`), after its decoded size is checked against `max_resource_bytes` and the total against
    `max_total_resource_bytes`. It is not an external request: it is noted as info `gltf.data_uri`, and
    shows in `ImageDecodeRequest::input.source` as `<source name>#images[i]`.
    `GltfDecodeOptions::embedded_data_uris = false` makes a data URI an ordinary reference.
11. **GLB.** The first chunk is the JSON, the optional second is the BIN chunk (it is the data of `buffers[0]`
    when that buffer has no `uri`); any other chunk layout is `malformed_gltf`. Bytes after the length that
    the header declares are ignored and noted (info `gltf.glb.trailing_bytes`).

## Limits and security notes

The input may be hostile. The order is fixed and every step rejects before the next allocates:

1. the input size (`asset::checkInputSize`, `DecodeError::input_too_large`);
2. the container: a GLB header and chunks against the input length, so no chunk reads past the input;
3. the JSON nesting against 128 levels (`malformed_gltf`), before the parser sees the text, because
   cgltf skips unknown values recursively and a text nested a million levels would overflow the stack;
4. the parse: cgltf allocates through a budget of 16 MiB plus 64 bytes per byte of JSON, so a short text
   that describes millions of objects fails as `out_of_memory` instead of exhausting memory;
5. the version and `extensionsRequired` (Draco and meshopt only with the decoder bound; the applied extensions always);
6. the counts of nodes, meshes and primitives (`DecodeError::count_exceeded`) and the hierarchy (depth
   against `max_hierarchy_depth`, `DecodeError::hierarchy_too_deep`; a cycle is `malformed_gltf`),
   both iterative, so a chain of any depth is safe;
7. the data: every accessor, buffer view and sparse accessor is checked for fit (with overflow-safe
   arithmetic: offset, stride and count come from the file and may be near 2^64) before it is read,
   every sparse index and every vertex index is checked, and a buffer must hold at least its declared
   `byteLength`. The Adapter reads the accessors itself (with `memcpy`, so alignment is not assumed)
   instead of using cgltf's readers, which dereference unaligned pointers, trust sparse indices and are
   not used for that reason; `cgltf_validate` is not used either, as it does not check every bound;
8. `GltfDecodeOptions::max_decoded_bytes` (default 1 GiB) limits the decoded vertex streams, indices and
   images together, checked *before* each allocation: an accessor without a buffer view reads as zeros and can
   describe far more elements than the file holds, so the file size alone does not bound the memory;
9. the extent of every image the callable returns is checked against `max_dimension` and `max_pixels`
   again, and `asset::validate(ImageData)` runs on it; resolver limits (count, per resource, total,
   depth) are enforced by the session;
10. for a Draco primitive, the compressed buffer view is checked for fit like any buffer data, the request
    carries `GltfDecodeOptions::compressed_mesh_limits` (with `max_decoded_bytes` capped by what is left of
    the decoded-size budget), and the callable's result is untrusted: its topology, vertex and index counts
    (against the same limits), the shape of every stream, every index and the equality of all accessor
    counts with the decoded mesh are checked before anything is kept, and the decoded size is charged to the
    budget.
    For a meshopt buffer view, the extension data is checked like a buffer view (the compressed range fits
    its buffer, `count * byteStride` is the `byteLength`, the strides agree), the decoded size is charged to the
    decoded-size budget *before* the callable is called, and the callable must return exactly that many bytes.

Known gaps: cgltf is not a hardened decoder. Its parse of a hostile JSON text allocates up to the budget
above, which scales with the input size limit (the default 256 MiB limit allows a large budget; lower
`max_input_bytes` for untrusted input). A glTF index of -1 is read by cgltf as an absent reference. A
JSON string with an embedded NUL is cut at it. The Adapter's test decodes every truncation and many byte
flips of its fixtures under tight limits, and the same test and a mutation run of several hundred thousand
inputs were run under address and undefined-behavior sanitizers during development; neither is part of the
gate, and neither is a fuzzing campaign.

## Ownership, borrowing and lifetime

- `decodeGltf` borrows `input.bytes`, the resolver and the image decoder for the duration of the call only.
  The result owns everything: the model, the diagnostics, the provenance (with copies of the identities) and
  the header information.
- A resolved resource is kept alive by the Adapter while a primitive or an image uses it and released when the
  call returns. The image decoder's `ImageDecodeRequest` and its bytes are valid during the callable only.
- cgltf's parse result is freed before the call returns, on every path.

## Execution authority and threading

The Adapter owns no thread, queue, cache or wait. `decodeGltf` is a pure function of its arguments (and of
what the resolver and the image decoder do): it uses no global state, so any number of calls may run
concurrently on different inputs. The resolver, the image decoder (`ImageDecoderView`), the Draco decoder
(`DracoDecoderView`) and the meshopt decoder (`MeshoptDecoderView`) are each called synchronously, one call at a time, on
the thread that called `decodeGltf` (the repository starts no thread, and one `decodeGltf` call decodes sequentially:
`Decoder::run` in `decoder.cpp`), and none is called after `decodeGltf` returns. An exception from any of them is caught and
reported as the matching `GltfDecodeError` (`std::bad_alloc` becomes `out_of_memory`). "Concurrent calls on different inputs"
holds for the Adapter's own state; if two concurrent `decodeGltf` calls are given the **same** bound target (one resolver
object, one image decoder, one Draco or meshopt wrapper), that target is called concurrently, and it must be safe for
that, which Terreate cannot check. The views are plain values of two pointers. An application that gets bytes asynchronously
resolves ahead of time and passes a `MemoryResolver`.

## Requested, supported and effective configuration

`GltfDecodeOptions` is the request; the result is the effective state, observable in the model, the
diagnostics, the provenance and `GltfSourceInfo`:

| Option | Default | Effect |
| --- | --- | --- |
| `limits` | `asset::defaultDecodeLimits()` | input size, node, mesh and primitive counts, hierarchy depth, external resource count and sizes, image dimensions and pixels |
| `references` | no scheme allowed | how URIs are validated before the resolver sees them; adding `https` is the application's explicit act |
| `max_decoded_bytes` | 1 GiB | decoded vertex streams, indices, images and the bytes of KTX2 sources, checked before each allocation |
| `embedded_data_uris` | `true` | `data:` URIs of buffers and images are decoded by the Adapter |
| `compressed_mesh_limits` | `asset::CompressedMeshLimits{}` | vertices, indices, attributes and estimated bytes of one Draco primitive, handed to the Draco decoder in the request |

The glTF features the Adapter implements are the ones in the table above; the rest is in `unsupported`.

## Errors and diagnostics

Failures are `terreate::Result` errors. The Adapter's category `GltfDecodeError` (name
`terreate.adapter.asset_gltf_cgltf`) has `malformed_gltf`, `unsupported_version`,
`unsupported_required_extension`, `missing_resolver`, `missing_image_decoder`, `image_decoder_failed`,
`invalid_buffer`, `invalid_accessor`, `invalid_resource`, `decoded_size_exceeded`, `out_of_memory`,
`draco_decoder_failed` (the callable threw; its own errors are returned unchanged), `draco_mismatch` (see
below), `meshopt_decoder_failed` and `meshopt_mismatch` (a meshopt buffer view that does not agree with its
decoded bytes, see [Composing with the meshoptimizer Adapter](#composing-with-the-meshoptimizer-adapter)); the
error detail names the offending object (for example `accessors[3]`) and the reason. Everything that
already has a name is returned **unchanged**: `asset::DecodeError` (limits), `asset::ResolveError` (the
resolver: not found, rejected reference, limits, failure, and the data URI limits), the image decoder's own
errors, `asset::ImageDataError` (an image the callable returned that is not valid) and the
`asset::MeshDataError` or `asset::ModelDataError` of the final `asset::validate`. `missing_resolver` is
reported before the resolver is looked at (an unbound view), `missing_image_decoder` only when an image has to
be decoded.

Diagnostics (`asset::DecodeDiagnostic`) are stable codes with the source name and a path inside the file.
Decisions are `info` (`gltf.container`, `gltf.data_uri`, `gltf.attribute.normalized_converted`,
`gltf.index.widened`, `gltf.image.interpretation_defaulted`, `gltf.compressed_image`, `gltf.glb.trailing_bytes`); `warning` marks a
feature that was not applied (`gltf.unsupported.<kind>`), an interpretation conflict or mismatch and bounds
that could not be computed.

## Optional and required dependencies

- Required: Asset (and Core). Nothing else at build or consume time.
- Build input: `cgltf.h`. cgltf is **not** in nixpkgs, so the project pins it as a *flake input*
  (`github:jkuhlmann/cgltf`, a non-flake source tree locked in `flake.lock`), and the devShell exports the
  directory that contains `cgltf.h` as `CGLTF_INCLUDE`. Nothing is vendored in the repository and CMake
  never downloads anything. The option `TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF` is **on by default only
  when Asset is built and `cgltf.h` is found**; asking for it without Asset, or without the header, is a
  configure error that names what is missing, never a silent correction. The header is looked up in this
  order, and the first source that is set decides: the cache variable `TERREATE_CGLTF_INCLUDE_DIR`, the
  environment variable `CGLTF_INCLUDE`, then a standard search for `cgltf.h` (also below a `cgltf`
  directory of a prefix). A set but wrong directory turns the default OFF; an explicit `ON` then fails with
  an error that names the variable. CMake holds no Nix-specific logic, so a build without Nix only has to
  provide a `cgltf.h` through one of these (building without Nix is tracked in #473).
- A consumer writes `find_package(Terreate REQUIRED COMPONENTS AdapterAssetGltfCgltf)` and links
  `Terreate::AdapterAssetGltfCgltf`; that imports Asset and Core and searches for nothing.
- The header is third-party code from the build environment, so it is a system include of the Adapter's one
  implementation file: project warnings and clang-tidy do not apply to it (the Adapter's own `.cpp` files are
  linted and formatted like all other code). The pinned revision is the one in `flake.lock`; raising it is a
  deliberate `nix flake update cgltf` and a review of the decode tests.

## Native or backend escape hatch

`GltfDecodeResult::native` (`GltfSourceInfo`) and `ModelData::custom` keep what the file header said: the
container, `asset.version`, `minVersion`, `generator`, `copyright` and the list of `extensionsUsed`. cgltf
itself is not exposed: there is no cgltf type or handle in any header, and the raw JSON is not kept.

## Minimal explicit example

```cpp
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace asset = terreate::asset;

// `bytes` was read by the application; `files` holds the sidecar files it loaded ahead of time.
asset::MemoryResolver files;                                   // keys are normalized references
files.add("models/ship.bin", ship_bin_bytes);
auto resolver = asset::ResourceResolverView::bind(files);

auto image_decoder = [](const gltf::ImageDecodeRequest &request) -> terreate::Result<asset::ImageData> {
  return decodeSomehow(request);                               // see the next section
};
auto images = gltf::ImageDecoderView::bind(image_decoder);

asset::DecodeInput input{bytes, asset::makeSourceIdentity("models/ship.gltf")};
auto decoded = gltf::decodeGltf(input, resolver, images);     // default limits
if (!decoded) { /* decoded.error(): GltfDecodeError, asset::DecodeError, asset::ResolveError, ... */ }
const asset::ModelData &model = decoded->model;                // validated
for (const auto &feature : model.unsupported) { /* what the file had and the model does not */ }
for (const auto &resource : decoded->provenance.resources) { /* every external request */ }
```

## Composing with the stb_image Adapter

The glTF Adapter does not depend on the image Adapter: the application passes the callable. The stb_image
Adapter's `decodeImage` is wrapped like this (the same wrapping is built and run by the test that links both
Adapters):

```cpp
#include <terreate/adapter/asset_image_stb/decoder.hpp>

namespace stb = terreate::adapter::asset_image_stb;

struct StbImageDecoder {
  auto operator()(const gltf::ImageDecodeRequest &request) const
      -> terreate::Result<asset::ImageData> {
    stb::ImageDecodeOptions options;
    options.limits = request.limits;                       // the limits of the glTF decode
    options.interpretation = request.interpretation;       // srgb, linear or normal map, from the materials
    options.channels = stb::ChannelRequest::four;          // the Integration uploads four-component images
    auto decoded = stb::decodeImage(request.input, options);
    if (!decoded)
      return std::unexpected(std::move(decoded.error()));  // returned unchanged by decodeGltf
    return std::move(decoded->image);
  }
};

StbImageDecoder stb_decoder;
auto images = gltf::ImageDecoderView::bind(stb_decoder);
auto decoded = gltf::decodeGltf(input, resolver, images);
```

Any other codec (a KTX or a basis decoder, a GPU-format container reader) is wrapped the same way. The
callable must honor `request.interpretation` and `request.limits`; the Adapter checks the result.

## Composing with the Draco Adapter

`KHR_draco_mesh_compression` works the same way. The glTF Adapter does not depend on the
[Draco Adapter](asset_draco.md): the request and the result of the callable are Asset types
(`asset::CompressedMeshRequest`, `asset::CompressedMeshResult`), so the Draco Adapter's function is wrapped by
forwarding (the same wrapping is built and run by the test that links both Adapters):

```cpp
#include <terreate/adapter/asset_draco/decoder.hpp>

namespace draco_adapter = terreate::adapter::asset_draco;

struct DracoDecoder {
  auto operator()(const asset::CompressedMeshRequest &request) const
      -> terreate::Result<asset::CompressedMeshResult> {
    return draco_adapter::decodeDracoMesh(request);        // errors are returned unchanged by decodeGltf
  }
};

DracoDecoder draco_decoder;
auto draco = gltf::DracoDecoderView::bind(draco_decoder);
gltf::GltfDecodeOptions options;
options.compressed_mesh_limits.max_vertices = 100'000;    // the smallest limits that fit your assets
auto decoded = gltf::decodeGltf(input, resolver, images, options, draco);
```

How a Draco primitive is read: the extension's buffer view holds the compressed bytes and its `attributes`
object maps glTF attribute names to Draco attribute ids. The decoder is asked for exactly those attributes
that the Adapter keeps (`POSITION`, `NORMAL`, `TANGENT`, `TEXCOORD_n`, `COLOR_n`); the decoded mesh replaces
the accessor reading for them and for the indices, and any other attribute of the primitive that the extension
does not list is read from its accessor as usual (its count must equal the decoded vertex count). As the
extension requires, the accessors of the primitive must match the decompressed data: a different count, a
primitive without an `indices` accessor, a name in the extension that is not an attribute of the primitive, no
`POSITION` in the extension, or a decoded mesh that lacks a requested stream or has an index that is not a vertex
is `GltfDecodeError::draco_mismatch`. cgltf resolves each Draco attribute id as an accessor index, so an id
must be below the number of accessors, which every file written by the usual encoders satisfies.
Only mode TRIANGLES is decoded: the extension also allows TRIANGLE_STRIP but does not define how the decoded
faces form a strip, so such a primitive is skipped and reported (nothing is guessed). With no decoder bound a
Draco primitive is skipped and reported, the extension is listed as unsupported, and a file that *requires*
the extension is refused.

## KHR_texture_basisu

A glTF texture may name a KTX2 file as its source: `"extensions": {"KHR_texture_basisu": {"source": n}}`, next to
(or instead of) the core `source`, which is then the PNG/JPEG fallback. The Adapter reads it like this (#325, #476):

- **Parse only.** The image `n` is loaded like any image resource (its `uri` through the resolver or as a data URI, or its
  `bufferView`), its size is charged against `max_decoded_bytes`, and `asset::parseKtx2(input, options.limits)` reads
  the container into `ModelData::compressed_images`. Nothing is transcoded and the image decoder is never called for it.
  `TextureData::compressed_image` names the entry; one entry exists per glTF image, in the order of first use by a
  texture, so textures that share a KTX2 file share the entry. An error from `parseKtx2` (`malformed_input`, the limit
  errors `dimension_exceeded`, `pixel_count_exceeded`, `input_too_large`, ...) is returned unchanged, like an
  image decoder's error.
- **No decoder is needed**, so the extension is accepted in `extensionsRequired` always, and is not reported as unsupported.
  Using the texture needs the application's explicit transcode and upload (see the next section). Other texture-source
  extensions (`EXT_texture_webp`, `MSFT_texture_dds`) are still reported, refused when required, and a texture whose only
  source is one of them is `invalid_resource`. A texture without any source is `invalid_resource`; so is an image that
  is the KTX2 source of one texture and the plain source of another.
- **Fallback and compressed source together.** When a texture has both, `TextureData` keeps both indices and the application
  decides. *With an image decoder bound*, the fallback is decoded as usual. *Without one*: an image that is **only** the
  fallback of textures that have a KTX2 source (no texture uses it as its only source) is not decoded; the texture's
  `image` is empty, and the finding `image-fallback` (and the warning `gltf.unsupported.image-fallback`) names the image. The
  file then decodes with its compressed sources. Every other image still needs the decoder as before
  (`missing_image_decoder`), including an image no texture uses and a plain image shared with a texture that has no
  KTX2 source.
- **mimeType.** The KTX2 image should say `image/ktx2`; another value, or none with a `bufferView` source (where it is
  required), is the warning `gltf.compressed_image.mime_type` and the file is still read as KTX2. (A missing `mimeType`
  with a `uri` is fine.)
- **Color interpretation.** A KTX2 file says whether it is sRGB or linear in its descriptor (`transfer_function`). The Adapter compares
  it with how the materials use the texture (`srgb` for base color and emissive; normal, metallic-roughness and occlusion
  are linear data). When they disagree (for example a normal map whose KTX2 says sRGB) the warning
  `gltf.compressed_image.interpretation_mismatch` names the image and the slot. Nothing is converted: the source is kept as
  it is and the application's `TranscodeRequest::interpretation` decides. An unspecified transfer function is not compared.
- **Info.** Each compressed image has an info note `gltf.compressed_image` (format class, extent, levels, supercompression).

## Composing with the Basis Universal Adapter

`KHR_texture_basisu` is a two-step path, and the glTF Adapter does only the first. It depends neither on the
[Basis Universal Adapter](asset_basisu.md) nor on Basis Universal; the application transcodes what it kept (the test
`adapter.asset_gltf_cgltf_basisu` builds this, with no image decoder bound and the extension required). The path to the GPU:

```cpp
#include <terreate/adapter/asset_basisu/transcoder.hpp>
#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>

namespace basisu = terreate::adapter::asset_basisu;
namespace ag = terreate::integration::asset_graphics;

// 1. Decode: the KTX2 files are parsed and kept; no image decoder is needed for them.
auto decoded = terreate::unwrap(gltf::decodeGltf(input, resolver, images));
const asset::ModelData &model = decoded.model;
const asset::TextureData &texture = model.textures[0];

if (texture.compressed_image) {
  const asset::CompressedImageSource &source = model.compressed_images[*texture.compressed_image];

  // 2. Choose a GPU format the device supports (the application's decision; the library never substitutes one).
  //    For example the first of bc7_rgba, astc_4x4_rgba, etc2_rgba that graphics::firstSupportedFormat accepts.
  asset::TranscodeRequest request;
  request.target = chosen_format;

  // 3. Transcode, explicitly (CPU).
  auto blocks = terreate::unwrap(basisu::transcodeKtx2(source, request));

  // 4. Plan, create and upload (the application records, submits and waits).
  auto plan = terreate::unwrap(ag::planCompressedImageUpload(blocks, {}));
  auto gpu_image = terreate::unwrap(ag::createImage(allocator, plan));
  auto items = terreate::unwrap(ag::compressedImageUploadItems(plan, blocks, gpu_image));
  // graphics::prepareUploadBatch / recordUploadBatch / submit: see the Asset-Graphics Integration.
} else if (texture.image) {
  // Only an image: the uncompressed path (ImageData -> planImageUpload).
}
```

A texture that has both sources lets the application take the fallback when the device supports no compressed format:
`texture.image` is set when the fallback was decoded (an image decoder was bound). Transcoding to the uncompressed
`CompressedFormat::rgba8` is an explicit choice of the application as well.

## Composing with the meshoptimizer Adapter

`EXT_meshopt_compression` (and its `KHR_meshopt_compression` spelling) works the same way. The glTF Adapter does
not depend on the [meshoptimizer Adapter](asset_meshopt.md): the request and the result of the callable are Asset
types (`asset::MeshoptBufferRequest`, `asset::MeshoptBufferResult`), so the meshoptimizer Adapter's function is
wrapped by forwarding (the same wrapping is built and run by the test that links both Adapters):

```cpp
#include <terreate/adapter/asset_meshopt/decoder.hpp>

namespace meshopt_adapter = terreate::adapter::asset_meshopt;

struct MeshoptDecoder {
  auto operator()(const asset::MeshoptBufferRequest &request) const
      -> terreate::Result<asset::MeshoptBufferResult> {
    return meshopt_adapter::decodeMeshoptBuffer(request);   // errors are returned unchanged by decodeGltf
  }
};

MeshoptDecoder meshopt_decoder;
auto meshopt = gltf::MeshoptDecoderView::bind(meshopt_decoder);
auto decoded = gltf::decodeGltf(input, resolver, images, options, {}, meshopt);   // {} = no Draco decoder
```

How a meshopt buffer view is read: a buffer view whose extension object is present stands for the
`count * byteStride` bytes that its compressed range decodes to; its own `buffer`, `byteOffset` and `byteLength`
describe only the fallback copy, which is **not read** while a decoder is bound (so a fallback buffer that has no
data is fine). The Adapter checks, before the decoder is called, that the extension's `byteStride` is the view's
`byteStride` when it has one, that `count * byteStride` is the view's `byteLength` (overflow-safe), that the
compressed range fits its buffer, and that the decoded size fits what is left of `max_decoded_bytes`
(`meshopt_mismatch` or `decoded_size_exceeded`; the decoder is not called when the budget cannot hold the
output). The request carries the mode, the filter, the count, the stride, `GltfDecodeOptions::limits`, and a
`max_output_bytes` of what is left of the decoded-size budget. A view is decoded the first time an accessor, a
sparse accessor or an image reads it, **once**, and cached for the rest of the call. The decoder's result is
untrusted: it must hold exactly `count * byteStride` bytes (`meshopt_mismatch` otherwise); every index is checked
against the vertex range by the accessor reading, as for any index buffer. A decoder that throws is
`meshopt_decoder_failed`; its own errors are returned unchanged. With no decoder bound, a file that *requires*
either spelling is refused (the detail names the extension), a file that merely *uses* it is read from the fallback
data as before, the compressed views are listed as `compression` and the extension as `extension` in
`unsupported`; a fallback buffer without data is then an `invalid_buffer`.

## Composing a file-reading layer

The Adapter reads nothing, so a path-based convenience is a thin layer of the application (or of a separate
I/O component) that reads the `.gltf` or `.glb`, gives its identity (`makeSourceIdentity("models/ship.gltf")`
makes the base `models/`), and binds a resolver that reads the sidecar files below a root it chooses:

```cpp
auto loadModel(const std::filesystem::path &path, const gltf::GltfDecodeOptions &options = {})
    -> terreate::Result<gltf::GltfDecodeResult> {
  std::vector<std::byte> bytes = readWholeFile(path);               // the application's reading layer
  FileResolver resolver{path.parent_path().parent_path()};          // maps normalized references to files
  auto resolve = asset::ResourceResolverView::bind(resolver);
  return gltf::decodeGltf({bytes, asset::makeSourceIdentity(path.generic_string())}, resolve,
                          images, options);
}
```

The reading layer owns every file-system decision (where, how much, symbolic links, sandboxing, errors); the
`DecodeLimits` bound the decode and `ReferenceOptions` bound what the file may ask for.

## Convenience API and its lower-level equivalent

There is no convenience layer; `decodeGltf` is the lowest level and the only one. A caller that wants fewer
arguments passes a default `GltfDecodeOptions` and, for a self-contained GLB, unbound views.
