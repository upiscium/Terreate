# Examples

The examples are built with `TERREATE_BUILD_EXAMPLES` and run by CTest, so they need `TERREATE_BUILD_TESTS` and the
Platform-Graphics Integration as well (both on by default when Terreate is the top-level project; a subproject builds no
examples). `examples/mesh` and `examples/pbr` need the Asset-Graphics and Rendering-Graphics Integrations (`examples/gltf` also the Asset-Rendering Integration and the cgltf and stb_image Adapters); `examples/text` and `examples/ibl`
also need the Asset-Graphics Integration (`TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS`: the glyph renderer and
the IBL upload); `examples/text` takes `--font`, `--text`, `--em` and `--script` only when the FreeType Adapter is built, and `--ui` only when the Asset-Ui Integration is built. No example is
installed: they are not part of the package, so the installed component set and `cmake.package_smoke` are
unchanged.

| Example | What it shows | CTest |
| --- | --- | --- |
| `examples/getting_started` | Instance, physical device and Device, headless ([source](getting-started.md)) | `example.getting_started` |
| `examples/draw` | A triangle in a window, then the same program changed into an indexed quad: the shortest complete drawing programs, walked through in [Draw something](getting-started.md#3-draw-something). Their SPIR-V is generated offline by `examples/draw/shaders/make_draw_spirv.sh` | `example.draw_triangle`, `example.draw_quad` (window), `example.draw_shader_drift` |
| `examples/textured_quad` | Vertex, index and uniform buffers, an uploaded texture with a sampler, a descriptor set, depth, and the gap report of what the API could not do | `example.textured_quad` |
| `examples/text` | Hand-placed glyphs from baked atlases drawn with the glyph renderer: one distance-field bake at several sizes against a stretched coverage raster, and a line rebuilt every frame through a `TransientBufferPool` (`--font` with the FreeType Adapter draws a font file by hand; `--font <file> [--font <fallback>] --text "<utf8>" [--em <px>]` shapes the string with the SimpleShaper (no kerning, ligatures, bidi or complex scripts; HarfBuzz is later) and draws it through `placeShaped`, #301). The walk-through is "Drawing text with a baked atlas" in [Glyph quads](architecture/asset_graphics_glyph.md). Its distance-field lines are a single-channel `sdf` baseline, so sharp corners look rounder the larger they are drawn: expected, see "Known visual properties" there. `--ui` (#590, needs the Asset-Ui Integration and no font) lays a small UI out with Ui, measures its text through the bridge and draws it inside the rectangles Ui assigned | `example.text` (window), `example.text_ui_window` (window, `--ui`), `example.text_scene` (offscreen, runs in the gate; includes the `--ui` scene), `example.text_ui` (CPU: placements inside the rectangles) |
| `examples/ibl` | Image-based lighting, first sampled (#290): a procedural HDR sky becomes an `IblData` (SH9, prefiltered specular cube, BRDF LUT) with `buildIblData`, is uploaded with `uploadIblBlocking` and is read by one fragment shader: five bands of the environment at roughness 0 to 1 (`textureLod` of the `eCube` view), metal and dielectric sphere impostors shaded with the documented contract, and the BRDF LUT as a strip; the environment turns, `--rotate <degrees>` fixes it. The walk-through is "Using the IBL data in a shader" in [Image-based lighting on the GPU](architecture/asset_graphics_ibl.md). The shader is a demonstration of the contract, **not a renderer** (#289); its SPIR-V is generated offline by `examples/ibl/shaders/make_ibl_spirv.sh` | `example.ibl` (window), `example.ibl_scene` (offscreen, runs in the gate), `example.ibl_shader_drift` |
| `examples/pbr` | The PBR preset (#289 part 2): a 5 x 5 grid of spheres (metallic x roughness) and one sphere with a `rendering::Material` built from values (procedural checker base colour, bump normal map, emissive, texture transform, double sided), lit by one directional light and the procedural sky of `examples/ibl` through the IBL upload, drawn with the Rendering-Graphics Integration. Walk-through: "The PBR preset" in [Rendering-Graphics Integration](architecture/rendering_graphics.md#the-pbr-preset-289-part-2). No external file | `example.pbr` (window), `example.pbr_scene` (offscreen, runs in the gate) |
| `examples/gltf` | A glTF viewer (refs #286 #287 #289 #290): glTF -> `ModelData` -> `rendering::Material`/world matrices (`worldPlacements`) -> PBR draw. The default model is generated IN CODE (no model file in the repository): a node hierarchy with TRS and matrix nodes, an instanced mesh, textured materials with `KHR_texture_transform`, a double sided ground, an alpha mask, two blend panes sorted back to front, a directional light. `--model <file>` loads a `.gltf`/`.glb` (a file resolver next to it, no network); every frame culls the draws outside the camera frustum (Geometry `extractFrustum`/`cullAabbs`, `--no-cull` to compare, `--zoom`/`--camera-yaw`/`--camera-pitch` to look at part of the scene) and a left click or `--pick X,Y` picks the draw under a pixel (`screenToRay`, `pickSortedAabbs`, `transformRay`, `rayMesh`; refs #326 #327 #328); unsupported features, ignored material extensions and refused primitives (no NORMAL, KTX2-only textures; no TEXCOORD_0 is drawn with zero UVs) are printed and the viewer carries on, `--strict` makes them an error. Needs the cgltf and stb_image Adapters and the Asset-Rendering Integration. See `examples/gltf/README.md` | `example.gltf_plan` (CPU), `example.gltf_scene` (offscreen, runs in the gate), `example.gltf`, `example.gltf_strict`, `example.gltf_cull`, `example.gltf_nocull`, `example.gltf_pick`, `example.gltf_click` (window) |
| `examples/mesh` | Meshes drawn with the baseline mesh shaders (#287): procedural shapes uploaded with the Asset-Graphics Integration and drawn with the Rendering-Graphics Integration: a box lit by one directional light and turning in front of a lit ground plane, an unlit sphere, a vertex-coloured quad and an alpha-blended quad drawn last. The walk-through is "Drawing meshes" in [Rendering-Graphics Integration](architecture/rendering_graphics.md). The shaders are the two presets of the library (offline SPIR-V), not a renderer | `example.mesh` (window), `example.mesh_scene` (offscreen, runs in the gate) |
| `examples/triangle` | A window, a Swapchain and an application-owned frame loop that draws a triangle, recreates the Swapchain on resize and reports which paths ran | `example.triangle` |

## The windowed triangle

The header comment of `examples/triangle/main.cpp` states what the file does and which
native Vulkan calls it still makes because Terreate leaves them to the application:

```{literalinclude} ../examples/triangle/main.cpp
:language: cpp
:lines: 1-24
```

The scripted run (`--frames N --resize-at K --require-validation --require-resize`) is
what the CTest executes; without a window system it reports SKIP, never PASS. The
`examples/triangle/README.md` file in the repository explains how the SPIR-V is
regenerated.
