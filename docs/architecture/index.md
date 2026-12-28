# Architecture

This section states the stable contracts of the library. It is not a copy of the
Issues that produced them: the Issues track live work, these pages say what holds.

## Invariants

- The application owns `main()`, the application loop, frame scheduling and update
  timing. Terreate supplies mechanisms and explicit conveniences; it does not own
  application semantics.
- Automation only resolves a user-declared intent into backend objects. Defaults are
  documented, inspectable, overridable and predictable.
- Requested, supported and effective state are observable wherever a domain needs them.
- An owning resource is a move-only RAII value; a borrow is a non-owning view or handle.
- C++ object lifetime and GPU execution lifetime are different: destroying a C++ object
  never waits for the GPU, and the application proves completion before destruction.
- There is no hidden global singleton, service locator or application scheduler.
- The native/backend API stays reachable (native handles, escape hatches).
- A consumer that does not use an optional capability does not receive its dependency.
- Helpers pass per-draw and per-frame shader data through uniform buffers by default and leave the push
  constants to the application; a helper that uses push constants must offer a uniform-buffer alternative.

## Components and categories

One repository, one coordinated version, many independently selectable components.
The repository is a monorepo, not a monolith: there is no single large `Terreate`
target that gathers every optional dependency.

| Category | Meaning | Today |
| --- | --- | --- |
| Core | The minimum contract every component needs: `Result`/`Error`, diagnostics, configuration pattern. Depends on nothing above it. | `Terreate::Core` |
| Module | A domain capability. It need not be backend-neutral: Graphics states Vulkan as its backend. | `Terreate::Asset` (CPU-only), `Terreate::Geometry` (CPU-only), `Terreate::Rendering` (CPU-only, over Geometry), `Terreate::Ui` (CPU-only, Core only), `Terreate::Platform` (GLFW), `Terreate::Graphics` (Vulkan) |
| Adapter | Connects an external backend to an existing Module contract. A Module never depends on an Adapter. | `Terreate::AdapterAssetImageStb`, `Terreate::AdapterAssetGltfCgltf`, `Terreate::AdapterAssetDraco`, `Terreate::AdapterAssetMeshopt`, `Terreate::AdapterAssetBasisu` |
| Integration | Optional glue that connects the public APIs of several components. | `Terreate::IntegrationPlatformGraphics`, `Terreate::IntegrationAssetGraphics`, `Terreate::IntegrationAssetRendering`, `Terreate::IntegrationRenderingGraphics` |
| Extension | An optional abstraction or development utility on top of existing components. The lower Modules stay fully usable without it. | none yet |

Dependency direction:

```text
              Integration / Extension
                 ↓        ↓
Adapter -----------> Module
                       ↓
                      Core
```

- Core never depends on a higher category; a Module never depends on an Adapter,
  Integration or Extension; Modules have no hidden semantic dependency on each other.
- An Adapter depends on its contract and its backend; an Integration depends only on the
  public APIs it connects; an Extension depends only on the public APIs it needs.
- A direct Module-to-Module dependency is allowed only with a reason that makes one the
  domain's lower layer.
- No component reads another component's private or internal headers.

What the build enforces: the options (a contradictory request is a configure error, and
each Integration needs the components it connects), the `find_package` diagnostic for a disabled
component, and that documentation tooling is never exported. The installed surface is
checked by `cmake.package_smoke` and `cmake.component_matrix`.

The `#include` rules are checked by the CTest test `cmake.include_boundary` (a CMake script, no
compiler, part of `just project::check`). It reads every `#include` line of the sources and headers
of `core/`, `modules/`, `adapters/`, `integrations/`, `tests/`, `examples/` and `src/`, and fails,
naming the file, line and the components involved, when:

- a component includes `<terreate/<component>/...>` of a component it may not depend on (the table
  of allowed dependencies is `tests/cmake/include_boundary_rules.cmake` and mirrors this page and
  each component's `target_link_libraries`: for example Asset, Geometry and Ui include only Core (neither ever Asset; Ui never Geometry), Rendering only Geometry and Core, the Asset-Rendering Integration only Asset, Rendering, Geometry and Core, the Asset-Ui Integration only Asset, Ui and Core, the Rendering-Graphics Integration only Rendering, Graphics, Geometry and Core, Graphics neither
  Asset nor Platform, an Adapter only its Module and Core, never another Adapter), or of an unknown
  component;
- a file includes a `src/` path, a relative path that leaves its component directory, a bare
  header name that is another component's private header, or a public header includes a private
  header (the only exceptions are three Graphics tests, listed with their reason in the rules file;
  a new exception, or one that matches nothing any more, fails);
- a third-party backend header (Vulkan-Hpp, VMA, GLFW, Draco, meshoptimizer, Basis Universal,
  SPIRV-Reflect, SPIRV-Tools, shaderc, FreeType, HarfBuzz, ICU, cgltf, stb_image) is included by a component that does not own it, or
  by a public header of a component that keeps it private (only Graphics' public headers expose
  Vulkan-Hpp and VMA).

`cmake.include_boundary_selftest` runs the same scanner over synthetic trees that violate each
rule and over a clean tree, so the check is shown to be able to fail.

What it does not check: macro or computed includes (a line starting with `#include` counts even inside a
block comment or `#if 0`, and cannot be excluded), that the table matches the CMake link dependencies
(kept by hand),
generated headers, transitive link dependencies and compile definitions (the matrix and package
tests cover the build and the installed package), and which components a test or example uses
(they are consumers and may include any public header). Rules that need judgment, such as whether
a Module-to-Module dependency has a reason, stay a review matter.

## Public and internal boundary

```text
modules/<name>/
├── include/terreate/<name>/    public surface
└── src/                        private implementation
```

The API reference is generated from the `include/` trees only.

## Build, package and options

- Targets are per component: `Terreate::Core`, `Terreate::Asset`, `Terreate::Geometry`, `Terreate::Rendering`, `Terreate::Ui`, `Terreate::Platform`,
  `Terreate::Graphics`, `Terreate::IntegrationPlatformGraphics`,
  `Terreate::IntegrationAssetGraphics`, `Terreate::IntegrationAssetRendering`, `Terreate::IntegrationPlatformUi`, `Terreate::IntegrationRenderingGraphics`, `Terreate::AdapterAssetImageStb`,
  `Terreate::AdapterAssetGltfCgltf`, `Terreate::AdapterAssetDraco`, `Terreate::AdapterAssetMeshopt`, `Terreate::AdapterAssetBasisu`. A consumer writes
  `find_package(Terreate REQUIRED COMPONENTS Graphics)` and links the targets it needs.
- The source tree and the install tree expose the same public target names.
- Options select components (`TERREATE_BUILD_*`). Contradictory options are a configure
  error with an explanation, never a silent correction.
- Requesting a disabled component through `find_package` gives an explicit diagnostic.
- "Do not leak the backend" means: public headers do not expose unneeded backend types,
  and a consumer of an unused component is not asked for its backend. Link items that
  static or shared linkage really needs still propagate as correct CMake usage
  requirements.
- Documentation tooling (Doxygen, Sphinx) is never a dependency of the package.

`TERREATE_BUILD_*` also names the non-component switches `TERREATE_BUILD_TESTS`, `TERREATE_BUILD_EXAMPLES` and
`TERREATE_BUILD_DOCS`. The tests and the examples are built only when Terreate is the top-level project
(on by default there, off when it is added as a subdirectory); the examples need the tests.

## Component contracts

The pages below fix the contract of each part that exists. The CPU-only Ui Module (#299: the layout tree, anchors, absolute placement, the stack, direction, content scale and snapping, clip metadata and the measure callback; and its interaction contract, #300 part 1: input events, hit testing, hover, press, click, capture, focus and Tab navigation; depends on Core only) is in [Ui](ui.md). The CPU-only bridge from shaped Asset text to its measure callback (#590) is in [Asset-Ui Integration](asset_ui.md). The CPU-only conversion of raw Platform events into Ui input events (#300 part 1b: coordinates, keys, buttons) is in [Platform-Ui Integration](platform_ui.md). The CPU-only Rendering Module (#286: Transform, view and projection builders, the camera View; conventions refer to Geometry) is in [Rendering](rendering.md), and the CPU-only bridge from Asset node transforms and lights to it (#286 part 3) in [Asset-Rendering Integration](asset_rendering.md); drawing a mesh with Rendering values through Graphics, instanced draws and the CPU draw-order helpers (#287 parts 1 and 2) are in [Rendering-Graphics Integration](rendering_graphics.md) and [Rendering](rendering.md). The CPU-only Geometry Module (#326: bounds, culling and picking math; value types, conventions and numerics) is in [Geometry](geometry.md). The Asset-Graphics Integration's contract is in
[Asset-Graphics Integration](asset_graphics.md) and the stb_image Adapter's in
[stb_image Adapter](asset_image_stb.md), the cgltf Adapter's in
[cgltf Adapter](asset_gltf_cgltf.md), the Draco Adapter's in
[Draco Adapter](asset_draco.md), the meshoptimizer Adapter's in
[meshoptimizer Adapter](asset_meshopt.md) and the Basis Universal Adapter's in
[Basis Universal Adapter](asset_basisu.md) and the SPIR-V reflection Adapter's in
[SPIR-V reflection Adapter](spirv_reflection.md) (its value types and opt-in conversions to the pipeline builders' inputs are in
[Shader reflection values](shader_reflection.md)). The optional shader compiler adapter contract (#261: compile request and result,
structured diagnostics, the include hook, the offline versus runtime boundary; no backend ships with Graphics) is in
[Shader compiler adapter contract](shader_compiler.md); its first backend, the optional shaderc Adapter (#521: GLSL and HLSL to
SPIR-V, the include hook through the application's resolver, structured diagnostics), is in [shaderc Adapter](graphics_shaderc.md).
The optional FreeType Adapter (#527: opening TrueType/OpenType faces from memory into `asset::FontFace`, glyph lookup, metrics
and coverage rasterization) is in
[FreeType Adapter](asset_freetype.md).
The optional HarfBuzz Adapter (#301 part 5: a `ShaperView` over HarfBuzz for the text shaping contract, with kerning, ligatures, complex scripts and right-to-left runs) is in
[HarfBuzz Adapter](asset_harfbuzz.md).
The optional ICU Adapter (#561: UAX #14 line break opportunities with kinsoku, strictness and language tailoring, as the `BreakOpportunity` list of `asset::layoutLines`; #560 part 1: UAX #9 paragraphs and embedding levels, used by `asset::shapeBidiText`) is in
[ICU Adapter](asset_icu.md).
The glyph rendering of the Font Asset to Graphics path (#344: the CPU glyph index and instance data, the GPU atlas, the baseline shaders and draw helper, and the `examples/text` walk-through; no shaping) is in
[Glyph quads](asset_graphics_glyph.md).
The GPU half of image-based lighting (#290 part 4: uploading `asset::IblData` as a cube-compatible specular image with all mip levels, the optional irradiance cube, the BRDF LUT and the packed SH9, with the sampling contract; no shader) is in
[Image-based lighting on the GPU](asset_graphics_ibl.md).
The Platform-Graphics
Integration's contract is in [Surface ownership and the Window Integration](surface.md);
the other pages follow the topic they name and predate the
[component template](../development/component-template.md), which new components follow. Start with the cross-cutting
ones: [configuration](configuration-resolution.md), [errors](error-result.md),
[diagnostics](diagnostics.md). The GPU query, timestamp and memory-statistics primitives (#341) are described in
[Queries](queries.md). The application-owned transient Buffer/Image pools (#329) are described in
[Transient resource pools](transient_allocator.md).
[Queries](queries.md). The explicit pipeline cache owner, its header compatibility check and the persistence
responsibilities (#330) are described in [Pipeline cache](pipeline_cache.md).
The meaning of owning, borrowed and external, the VMA and `vk::raii` boundaries and the four API layers (#217) are in
[Ownership, borrowing and API layers](ownership.md).
The execution policy (synchronous, polling and background modes, thread affinity, callbacks, no hidden worker threads, no job system) (#237) is in
[Execution, threads and asynchronous work](execution.md).

```{toctree}
:maxdepth: 1
:glob:

configuration-resolution
error-result
diagnostics
platform_runtime
*
```
