# glTF viewer (refs #286, #287, #289, #290)

A window that shows the whole chain **glTF -> `asset::ModelData` -> `rendering::Material` and `Transform` -> mesh and
PBR draw**, with a real consumer of the decoder (cgltf Adapter), the image decoder (stb Adapter), the Asset-Rendering
Integration (`toMaterial`, `worldPlacements`), the Asset-Graphics Integration (mesh, texture and IBL uploads) and the
Rendering-Graphics Integration (the PBR preset). It is built when the Platform-Graphics, Asset-Graphics,
Asset-Rendering and Rendering-Graphics Integrations and both Adapters are (`TERREATE_BUILD_EXAMPLES`).

```sh
terreate_example_gltf                          # the generated model, until the window is closed
terreate_example_gltf --model path/to/x.glb    # or a .gltf / .glb of your own
terreate_example_gltf --strict --frames 90 --resize-at 30 --require-validation --require-resize
```

Options: `--model PATH` loads a `.gltf` or `.glb`; `--strict` exits with an error when anything is unsupported, ignored
or refused (below); `--frames N`, `--resize-at K`, `--require-validation` and `--require-resize` are those of the other
examples (see `examples/pbr`).

## The model

No model file is in the repository. Without `--model` the example generates a small GLB **in code**
(`gltf_builder.hpp`: header-only, built from `asset::uvSphere/box/plane/quad`, a tiny stored-deflate PNG encoder and
hand-written JSON; the `makeGlb` pattern of `tests/test_adapter_asset_gltf_cgltf_stb.cpp`):

| Content | What it exercises |
| --- | --- |
| `rig` (a quarter turn) with `arm` and `hub`; `ball_a` under `arm` (TRS), `ball_b` under `hub` as a MATRIX node (scale 0.8) | world matrices through TRS and matrix nodes (`worldPlacements`) |
| `ball_a` and `ball_b` reference one glTF mesh | instancing: one mesh, two matrices |
| checker material (PNG, `KHR_texture_transform` scale 2); an alpha mask texture with transparent cells | textured PBR, role-based upload (`withTextureRole`), mip chain, samplers |
| metal ball, rough box (no texture); ground plane `doubleSided` | untextured materials; the double sided variant (no culling) |
| `mask` (unlit, `MASK`), `glass_near` and `glass_far` (unlit, `BLEND`, alpha 0.5) | alpha: opaque, then mask, then blend sorted back to front; the near pane is listed first on purpose |
| a `KHR_lights_punctual` directional light | the first directional light is the viewer's light (else a default one) |

## What it does, in order

1. `decodeGltf` with the stb image decoder. For `--model` the example reads the file itself and gives the decoder a
   **file-reading resolver** (`FileResolver` in `gltf_plan.hpp`) for external buffers and images: it reads
   `directory-of-the-model / reference`, after the decoder has checked the reference (relative paths only, no `..`
   out of the directory, no scheme: no network). The alternative, a `MemoryResolver` preloaded with the files, would need
   the references in advance. KTX2 (`KHR_texture_basisu`) and compressed images are **not handled**: a KTX2-only texture
   is reported and its slots use the default texture.
2. Reports (printed to stdout, then the example **continues**): the decoder's `unsupported` list and its diagnostics, the
   material extensions `toMaterial` recognised but the PBR preset does not shade (`ignored`: clearcoat, sheen, ...), and
   what this example refuses (below). `--strict` turns any of them (diagnostic warnings and errors included, `info`
   ones not) into exit code 1, before the window opens.
3. `toMaterial` per material, one GPU material per `MaterialData` with the texture table indexed like
   `ModelData::textures` (what `toMaterial` expects); a slot without a usable texture gets the library's default texture.
4. `worldPlacements` for the default scene: one world `Mat4` per primitive (`geometry::multiply(parent, local)`, so a
   shear in a matrix node is kept). The bounds of the primitives (`MeshData::bounds`, else `asset::computeBounds`,
   moved with `geometry::transformAabb`) give the camera: it looks at the centre from in front and a little above, far
   enough for the bounding sphere.
5. Draws with the PBR preset: one pipeline per `PbrVariant` and vertex layout (double sided is a pipeline with no
   culling, blend the blend state), lit by the directional light and the procedural sky of `examples/ibl` (built on the
   CPU with `buildIblData`, uploaded like `examples/pbr`). Order: opaque and mask front to back, blend back to front
   (`rendering::viewDepth` and `sortByDepth` on the centre of each draw's world bounds).

### What it refuses, changes (and says so)

A primitive is **not drawn**, with the reason printed, when its mesh has no `NORMAL` (flat normals are not generated) or a
topology that is not a triangle list or strip (lines, points, fans). A mesh with no `TEXCOORD_0` IS drawn, because the
PBR preset reads it: the example gives its own copy of the mesh a **zero UV stream**, so every texture of that
material samples its first texel (a textured material shows one colour); the printed report names each such mesh (at its first node, and `--strict` counts it). Also reported: a texture slot whose texture is KTX2-only or uses texcoord set 1 or higher (the
PBR preset reads set 0), a light that is not the first directional one, a world matrix that is singular. Not shaded at all:
animations, skins, morph targets, cameras (the decoder lists them), and the material extensions above.

### Texture uploads and mirrored nodes

- **One image, two roles.** Uploads are shared by (image, sampler, format class): an ORM image used as occlusion AND as
  metallic-roughness (both linear, UNORM) is ONE GPU texture and both slots are bound to it. The key is the role (sRGB, linear, normal map), not only the Vulkan format, because the mip chain of a normal map is renormalised and that of data is not: a normal map and an ORM slot on one image are two uploads. The same image as sRGB base colour and as linear data needs two uploads (two formats): the second is a table
  entry after `ModelData::textures`, the slots are rewritten to name it, and the report lists what was shared or made twice
  (information; `--strict` does not count it, but the decoder itself warns about such an image, and that warning counts).
- **Mirrored nodes.** A world matrix with a negative determinant (a negative scale) reverses the winding, as glTF says: such
  draws use a pipeline with the opposite front face (the front face is part of the pipeline, not dynamic), one more pipeline
  per variant that has a mirrored draw. `rendering::normalMatrix` is the inverse transpose, which handles the mirroring, and the shader's double sided flip follows `gl_FrontFacing`, so lighting is right for normals and for the geometric frame (tested on boxes). The normal map is right on a mirrored node too: `pbr.vert` multiplies the sign of a mesh TANGENT by the sign of the determinant of the model matrix, so the bitangent follows the mirror (the derivative frame, without a tangent, was right already). Nothing is reported for such a draw and `--strict` does not count it (tested: quads with a Y-tilted normal map, with and without a tangent, in a plain node and in a node with scale -1 on X, shade alike).

## Tests

| CTest | What it checks | Runs in the gate |
| --- | --- | --- |
| `example.gltf_plan` (`tests/test_example_gltf_plan.cpp`) | CPU only: the PNG encoder, the generated model decoded with nothing reported, the world place of every node computed by hand, the camera framing, the reporting on a crafted model (a camera node, a clearcoat material, a mesh without NORMAL refused, one without TEXCOORD_0 drawn with zero UVs), shared and duplicated texture uploads (ORM image; one image in two formats), mirrored nodes flagged (also with a normal map and a tangent: nothing reported), dropped texture slots, the file route (`.glb`; `.gltf` + `.bin` through the resolver; `..`, absolute, URL and missing references refused) | yes |
| `example.gltf_scene` (`tests/test_example_gltf_scene.cpp`) | offscreen 640 x 480 with depth on every device (the validation layer must stay silent): each sphere drawn where the hierarchy puts it (TRS chain, matrix node, instancing), textured against untextured, the alpha mask, the blend ordering against the blend equation, the draw order, the pipeline count, the crafted model (box and zero-UV mesh drawn, the mesh without NORMAL not), the ORM model (one upload; occlusion darkens one box against its twin without it; two uploads in the mixed-format case) and the mirrored models (mirrored boxes, single and double sided, look like their unmirrored twins: 4 pipelines; mirrored normal mapped quads, with and without a tangent, look like their plain twins). SKIP, never PASS, without a device | yes (SKIP without a device) |
| `example.gltf`, `example.gltf_strict` | the window, resize and validation, as `example.pbr`; `--strict` on the generated model | SKIP without a window system |

`TERREATE_GLTF_DUMP=<prefix>` makes `example.gltf_scene` write the pictures as `<prefix>-<model>.png`.
