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
terreate_example_gltf --zoom 6 --pick 300,300  # culling and picking, see below
```

Options: `--model PATH` loads a `.gltf` or `.glb`; `--strict` exits with an error when anything is unsupported, ignored
or refused (below); `--frames N`, `--resize-at K`, `--require-validation` and `--require-resize` are those of the other
examples (see `examples/pbr`). `--no-cull`, `--zoom F`, `--camera-yaw DEG`, `--camera-pitch DEG` and `--pick X,Y` and `--click X,Y[@K]` are the culling and picking options (below).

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

## Culling and picking (refs #326, #327, #328)

The viewer is a real consumer of Geometry's frustum culling and ray picking. Both work on a collection the **application**
owns (the plan's draws and their world boxes, `Draw::world_bounds`, which are `geometry::transformAabb` of each primitive's
mesh bounds) and run when the application says so; there is no scene index and Geometry keeps no state. The camera's
`rendering::View` carries the projection options, so the depth range, reversed Z and infinite far plane are stated once and
read by both (`rendering::frustumOptions`, `rendering::unprojectOptions`).

```sh
terreate_example_gltf --zoom 6                       # the camera comes 6 times closer: ball_a and the mask quad are culled
terreate_example_gltf --zoom 6 --no-cull             # the same picture, every draw recorded
terreate_example_gltf --camera-yaw 90 --zoom 6       # from the side: other draws are culled
terreate_example_gltf --pick 300,300 --frames 5      # pick once at the first frame, print it
```

- **Culling** (`Culler` in `gltf_plan.hpp`, called by `Scene::updateFrame`): `geometry::extractFrustum` of
  `viewProjection(view)`, then `geometry::cullAabbs` over the boxes. A draw whose box is outside gets no per-draw block, no
  place in `Scene::drawOrder()` and is **not recorded**; a box that straddles a plane (or is merely near a corner) is kept,
  which is the conservative rule of Geometry. The camera options only exist to look at part of the scene: the framing camera
  sees everything, so nothing is culled by default. `--no-cull` records every draw; the picture is bit for bit the same
  (tested), because a culled box is entirely outside. The viewer prints `cull=on draws=8 visible=6 culled=2` when the counts
  change (the first frame, a resize) and `cull-final ...` at the end.
- **Picking** (`Picker` in `gltf_plan.hpp`, `Scene::pick`): `geometry::screenToRay` through the pixel (origin top left,
  not clamped), `geometry::normalizedRay` (so `t` is a distance), the **coarse** phase `geometry::pickSortedAabbs` over the
  world boxes, then the **exact** phase for each candidate in order of entry: `geometry::transformRay` with the inverse of the
  draw's world matrix and `geometry::rayMesh` over the primitive's triangles (positions copied once; a triangle strip is
  converted to a list with `asset::convertTopology`). The nearest surface hit wins, and the loop stops once the next box is
  entered after the best hit. A ray that crosses a box and misses its triangles is **not** a hit. Both faces count
  (`CullMode::none`: the ground is double sided and a mirrored node has reversed winding), and the alpha mode is ignored: a
  blend pane or a mask quad is picked like an opaque draw (the discarded cells of a mask texture still count as surface). The
  answer names the node, glTF mesh and material, the distance from the eye, the world point and the triangle:
  `pick source=click x=300.0 y=300.0 hit node 6 'box' mesh 1 'box' material 2 'stone' distance=11.144 ... triangle=0 box-hits=2 refined=1`.
- **In the window**: a left click picks at the cursor (window coordinates, so the viewport is the window's size) with the view
  of the frame being drawn and **tints the picked draw** (the per-draw base colour tint of the existing draw block is
  multiplied into the material's base colour; a click on the background clears it). `--pick X,Y` picks once, at the first
  frame, at a pixel of the framebuffer, so a scripted or headless (Xvfb) run can exercise the path; it prints a hit or a miss.

### The click, tested

`--click X,Y[@K]` (repeatable) is the test's way to the mouse click: when K frames were presented (default 1) the viewer hands
a `CursorMoved` and a left `MouseButtonInput` press to **the same handler function that the window's events go through**
(`handle_event` in `main.cpp`; `pollEvents` calls it for every event), so the cursor state and the pending click are set exactly
as a real click sets them, and the pick then runs with the view of the frame being drawn. The coordinates are window
coordinates for the 640 x 480 window of a bare X server; with another window size the run prints `click=SKIP` and the CTest
`example.gltf_click` is reported as skipped, never passed. It asserts, in order: a click on the box hits `node 6 'box'` with its
mesh, material and distance and highlights draw 3; a click on the background is a miss and clears the highlight; a click on the
ground hits `node 7 'ground'` and moves the highlight to draw 4; a click on the box again moves it back. That the tint changes
the pixels of the picked draw only, moves with a second pick and clears again is checked by `example.gltf_scene`.

**A real click** (the window system's own event, through GLFW and Platform) is not a CTest: it needs an XTEST client
(libXtst), `xdotool` or `xte`, none of which is guaranteed in the dev shell (and the flake is not changed for it). To try it by
hand under Xvfb, with libXtst available:

```c
// click.c: gcc click.c -o click -lX11 -lXtst
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdlib.h>
#include <unistd.h>
int main(int c, char **v) {
  Display *d = XOpenDisplay(0);
  XTestFakeMotionEvent(d, -1, atoi(v[1]), atoi(v[2]), 0); XFlush(d); usleep(200000);
  XTestFakeButtonEvent(d, 1, True, 0); XFlush(d); usleep(50000);
  XTestFakeButtonEvent(d, 1, False, 0); XFlush(d); usleep(100000);
}
```

Start `Xvfb :87 -screen 0 1024x768x24`, run the viewer with `DISPLAY=:87` (no `--frames`), then `DISPLAY=:87 ./click 300 300` prints
the same `pick source=click ... hit node 6 'box'` line. This was done by hand for this change (box, background, ground).

What is not done: no scene index (the loop over the draws is linear), no multi-threaded culling (`cullAabbs` has a range
overload for it), no sphere culling, no GPU ID-buffer picking, no skinned or animated bounds (the world matrices are static),
and a primitive whose positions cannot be read as triangles would be picked by its box only (`box-only` in the report; none of
the primitives the viewer draws is such).

## Tests

| CTest | What it checks | Runs in the gate |
| --- | --- | --- |
| `example.gltf_plan` (`tests/test_example_gltf_plan.cpp`) | CPU only: the PNG encoder, the generated model decoded with nothing reported, the world place of every node computed by hand, the camera framing, the reporting on a crafted model (a camera node, a clearcoat material, a mesh without NORMAL refused, one without TEXCOORD_0 drawn with zero UVs), shared and duplicated texture uploads (ORM image; one image in two formats), mirrored nodes flagged (also with a normal map and a tangent: nothing reported), dropped texture slots, FRUSTUM CULLING (the visible set of a hand-made camera, a draw straddling the frustum and one behind the eye, every projection variant: reversed Z, finite and infinite far, both depth ranges; many `frameView` cameras against a clip-space oracle) and PICKING (known pixels give the expected nodes: instanced, matrix, mirrored, transparent and double sided draws; a ray through a box that misses its triangles is no hit; a strip), the file route (`.glb`; `.gltf` + `.bin` through the resolver; `..`, absolute, URL and missing references refused) | yes |
| `example.gltf_scene` (`tests/test_example_gltf_scene.cpp`) | offscreen 640 x 480 with depth on every device (the validation layer must stay silent): each sphere drawn where the hierarchy puts it (TRS chain, matrix node, instancing), textured against untextured, the alpha mask, the blend ordering against the blend equation, the draw order, the pipeline count, the crafted model (box and zero-UV mesh drawn, the mesh without NORMAL not), the ORM model (one upload; occlusion darkens one box against its twin without it; two uploads in the mixed-format case) and the mirrored models (mirrored boxes, single and double sided, look like their unmirrored twins: 4 pipelines; mirrored normal mapped quads, with and without a tangent, look like their plain twins); CULLING: with `--zoom 6` the culled draws (ball_a, mask) are not in the recorded draw list and the picture is identical, pixel for pixel, to the one with culling off; the highlight of a pick changes pixels inside the picked box only. SKIP, never PASS, without a device | yes (SKIP without a device) |
| `example.gltf`, `example.gltf_strict` | the window, resize and validation, as `example.pbr`; `--strict` on the generated model | SKIP without a window system |
| `example.gltf_click` | four scripted left clicks through the window's event handler: hit and highlight, miss clears, a second hit moves the highlight (SKIP when the window is not 640 x 480) | SKIP without a window system |
| `example.gltf_cull`, `example.gltf_nocull`, `example.gltf_pick` | the window with `--zoom 6` reports draws culled, with `--no-cull` none, and `--pick` prints a hit or a miss (the exact nodes are in the two tests above); validation required silent | SKIP without a window system |

`TERREATE_GLTF_DUMP=<prefix>` makes `example.gltf_scene` write the pictures as `<prefix>-<model>.png`.
