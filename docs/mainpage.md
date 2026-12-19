# Terreate API reference {#mainpage}

Terreate is a C++23/Vulkan library. The application owns its loop, frame
scheduling, resource lifetimes and synchronization; the library never starts a
loop or hides a wait.

This reference is generated from the public headers only. Components, one
namespace each:

| Component | Namespace | Responsibility |
| --- | --- | --- |
| Core | `terreate` | `Result`/`Error`, diagnostics: no Vulkan, no window system |
| Asset | `terreate::asset` | CPU-side `MeshData`: no Vulkan, no window system |
| Geometry | `terreate::geometry` | CPU-only bounds, culling and picking math (value types `Aabb`, `Sphere`, `Obb`, `Plane`, column-major `Mat4`, conventions and numerics): depends on Core only |
| Rendering | `terreate::rendering` | CPU-only common rendering data (`Transform`, view and projection matrices with explicit depth options, `View`): depends on Core and Geometry only |
| Ui | `terreate::ui` | CPU-only UI layout (a node array, anchors and margins, absolute placement, a minimal stack, min/max, start/end and left/right, content scale with pixel snapping, clip metadata, a measure callback; interaction (#300): hit testing, hover, press, click, pointer capture, keyboard focus and Tab navigation as pure functions over application-owned state): depends on Core only |
| Platform | `terreate::platform` | Runtime, Window and events |
| Graphics | `terreate::graphics` | Vulkan Instance to Swapchain, resources, commands, submission |
| Platform-Graphics Integration | `terreate::integration::platform_graphics` | A Window's Surface |
| Asset-Graphics Integration | `terreate::integration::asset_graphics` | A MeshData to Graphics buffers and upload items |
| Asset-Rendering Integration | `terreate::integration::asset_rendering` | An Asset node transform, light and material to Rendering `Transform`, `Mat4`, `Light` and `Material`, and the world matrices of a scene (CPU only) |
| Asset-Ui Integration | `terreate::integration::asset_ui` | Shaped Asset text (`layoutLines`, `layoutBidiLines`) as the Ui measure callback: a measurer over an application-owned table of borrowed shaped texts keyed by node, and the layout of a text in the rectangle Ui assigned (CPU only; Asset and Ui only) |
| Platform-Ui Integration | `terreate::integration::platform_ui` | Raw Platform events (window coordinates, GLFW keys and buttons) as Ui input events: a pure conversion with a documented window-to-physical-pixel ratio; links Platform and Ui only |
| Rendering-Graphics Integration | `terreate::integration::rendering_graphics` | Drawing a mesh that is on the GPU with Rendering values: two shader presets (unlit, Lambert), pipeline and uniform descriptions, push-constant and frame-uniform packing, one validated draw recorder |
| stb_image Adapter | `terreate::adapter::asset_image_stb` | Image bytes in memory to a CPU-side `ImageData` |
| cgltf Adapter | `terreate::adapter::asset_gltf_cgltf` | glTF and GLB bytes in memory to a CPU-side `ModelData` |
| Draco Adapter | `terreate::adapter::asset_draco` | Draco-compressed mesh bytes in memory to a CPU-side `MeshData` (the decoder of `KHR_draco_mesh_compression`) |
| meshoptimizer Adapter | `terreate::adapter::asset_meshopt` | meshopt-compressed buffer bytes in memory to the decoded bytes (the decoder of `EXT_meshopt_compression`) |
| Basis Universal Adapter | `terreate::adapter::asset_basisu` | the Basis Universal data of a parsed KTX2 file (`asset::CompressedImageSource`) to the GPU block format the application chooses (`asset::CompressedImageData`) |
| SPIR-V reflection Adapter | `terreate::adapter::graphics_spirv_reflect` | a SPIR-V binary (`graphics::SpirvBinary`) to plain `graphics::ShaderReflection` values: entry points, descriptor bindings, push constants, specialization constants, vertex inputs, and findings for what is ambiguous or not described |
| shaderc Adapter | `terreate::adapter::graphics_shaderc` | GLSL and HLSL source text to SPIR-V behind Graphics' shader compiler contract (`graphics::ShaderCompilerView`), with structured diagnostics, an include hook and a choice of how a source error is returned |
| FreeType Adapter | `terreate::adapter::asset_freetype` | Opens one TrueType/OpenType face from memory into an `asset::FontFace` (metrics, coverage, names), looks up glyphs, reads glyph metrics and rasterizes coverage bitmaps; FreeType is private and not bundled |
| ICU Adapter | `terreate::adapter::asset_icu` | UAX #14 line break opportunities with kinsoku for `asset::layoutLines` (`asset::BreakOpportunity` list): strict, normal or loose, tailored by language; UAX #9 paragraphs and embedding levels (`resolveBidi`, part 1 of #560; the visual reordering is part 2); ICU is private and not bundled |
| HarfBuzz Adapter | `terreate::adapter::asset_harfbuzz` | A `ShaperView` over HarfBuzz for `asset::shapeText`: kerning, ligatures, complex scripts and right-to-left runs; glyph ids match the FreeType Adapter's; HarfBuzz is private and not bundled |

Use the *Namespaces* and *Files* tabs to navigate by component. Contracts and
design notes are in the architecture documentation (see the repository's
`docs/architecture`).
