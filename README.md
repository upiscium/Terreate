# Terreate

Terreate is a code-first C++23/Vulkan rendering-support library, not an application engine.
The application retains its own loop, scheduling, and resource lifetime decisions.
The project uses GCC/g++, CMake, Ninja, CTest, Nix, and Just. KAGARI (the Issue-driven worker of
KUMIKI, see `docs/development/kagari.md`) is an optional external developer tool rather than a
repository-owned agent runtime.

## Architecture documentation

- [Configuration and capability resolution contract](docs/architecture/configuration-resolution.md)
- [Core error and result contract](docs/architecture/error-result.md)
- [Structured diagnostics contract](docs/architecture/diagnostics.md)
- [Graphics allocator integration and ownership](docs/architecture/allocator.md)
- [Graphics validation and integration test matrix](docs/development/graphics-test-matrix.md)

The documentation (architecture, development guide, API reference) is built with
`just project::docs`; its entry point is `docs/index.md`.
The changelog is `CHANGELOG.md`; releases follow `docs/development/release.md`.

## License

Terreate is released under the BSD 3-Clause License: see `LICENSE`. The installed package carries it in the
documentation directory (`share/doc/Terreate`).

The optional FreeType Adapter (`AdapterAssetFreetype`) uses FreeType under the **FreeType License (FTL)**, not the GPL option. FreeType
is not bundled or installed by Terreate. **If you distribute a binary that contains FreeType, the FTL requires you to credit it in your
documentation**, for example: "Portions of this software are copyright (c) The FreeType Project (www.freetype.org). All rights
reserved." See [FreeType Adapter](docs/architecture/asset_freetype.md).

The optional HarfBuzz Adapter (`AdapterAssetHarfbuzz`) uses HarfBuzz, which is licensed under the **MIT (Old) license**. HarfBuzz is not bundled or
installed by Terreate; **if you distribute a binary that contains HarfBuzz, its license requires you to keep its copyright notice and permission
notice**. See [HarfBuzz Adapter](docs/architecture/asset_harfbuzz.md).

The optional ICU Adapter (`AdapterAssetIcu`) uses ICU4C, which is licensed under the **Unicode License v3**. ICU is not bundled or installed by
Terreate (its data library is large: 32 MB in nixpkgs); **if you distribute a binary that contains or ships ICU, its license requires you to keep its
copyright notice and permission notice**. See [ICU Adapter](docs/architecture/asset_icu.md).

## Development shell

Enter the pinned project environment before configuring:

```sh
nix develop
```

The shell selects GCC/g++ through `CC`/`CXX` and provides CMake/Ninja/Just,
`pkg-config`, Vulkan headers, the loader, validation layers, `vulkaninfo`, and
a Mesa software runtime.  It also provides GLFW, VMA, GLM, spdlog, Slang,
shaderc, glslang, SPIR-V Tools, SPIR-V Cross, and the Wayland/X11 development
surface used by GLFW and Vulkan.  The validation layer search path is exported
as `VK_LAYER_PATH`, with the pinned layer directory prepended to any existing
path.  `VULKAN_HEADERS_INCLUDE` is the canonical header interface; `nix
develop` supplies its pinned Vulkan Headers `include` directory value.  The
other `TERREATE_VULKAN_*` variables expose pinned Vulkan inputs for
diagnostics.  CMake requires this explicit variable (or, outside Nix, the cache variable
`TERREATE_VULKAN_HEADERS_INCLUDE_DIR`, which wins when both are set) when Graphics is enabled
for Vulkan-Hpp and does not silently search inherited SDK or host defaults.

**Without Nix**: Nix is the reference environment, not a requirement.  Every
dependency can be obtained without it, and configure, build and CTest are
verified on Debian 13 in a container with no Nix.  The dependency inventory
(with minimum versions, how CMake finds each one, Debian package names), the
commands, the helper scripts `tools/fetch-deps.sh` (pinned, hash-checked
downloads for cgltf and Vulkan-Headers) and `tools/verify-non-nix.sh`, and the
promise outside Nix are in
[docs/development/non-nix-build.md](docs/development/non-nix-build.md).  Outside
Nix, pass the Vulkan-Hpp directory as `-DTERREATE_VULKAN_HEADERS_INCLUDE_DIR=...`
instead of exporting `VULKAN_HEADERS_INCLUDE`.  The full gate stays the Nix
shell's.

Generic GCC/g++, `clangd`, `clang-tidy`, and `clang-format` are editor/build
tooling rather than project-owned dependencies and are expected from the
developer's Home Manager/Neovim toolchain.  The CMake compilation database explicitly
re-exports the GCC implicit include directories discovered at configure time,
so clang-tidy can parse libstdc++ in a Nix shell without a hard-coded store or
compiler-version path.

## Configure, build, and inspect

```sh
just project::configure
just project::build
just project::test
just project::lint
just project::check
vulkaninfo --summary
```

To inspect the canonical headless Graphics runtime check and its marker, run:

```sh
ctest --preset default --output-on-failure --verbose --tests-regex '^graphics\.instance$'
```

The test must emit the exact line `graphics.instance: headless-instance=PASS`.
That marker is also the CTest pass condition, so it proves that the real Vulkan
loader was queried and a native headless instance was created successfully;
synthetic resolver coverage alone cannot satisfy the project check. The
`validation-layer=PASS` line is expected only when
`VK_LAYER_KHRONOS_validation` is available; otherwise its explicit `SKIP` line
is valid. Likewise, `debug-utils-callback=PASS` is emitted when
`VK_EXT_debug_utils` is available, and its explicit `SKIP` line is valid when
that optional extension is unavailable.

The canonical build directory is `.build/default`.  CMake also creates the
ignored root `compile_commands.json` entrypoint as a symlink to that build
database; clangd can therefore use the repository root directly.  The preset
sets `gcc`/`g++`, C++23, Ninja, and `CMAKE_CXX_SCAN_FOR_MODULES=OFF`.

`just project::check` is the canonical verification entrypoint.  Every
invocation enters the pinned `nix develop` shell itself and dispatches the
private check there, so it receives the pinned `VULKAN_HEADERS_INCLUDE` value.
For a top-level Terreate configure, Graphics is fail-closed when
`VULKAN_HEADERS_INCLUDE` and `TERREATE_VULKAN_HEADERS_INCLUDE_DIR` are both absent; Core-only and Graphics-OFF source trees do
not discover Vulkan.  When Terreate is added with `add_subdirectory`, it does
not impose that top-level environment contract on the parent project: Graphics
uses the surrounding project's Vulkan package discovery, with
`VULKAN_HEADERS_INCLUDE` as an optional explicit include override.  In either
case, an explicitly supplied include path is used rather than silently
searching inherited SDK or host defaults.

The devShell dependencies are not, by themselves, consumer linkage. Core and
Platform remain Vulkan-free and VMA-free. Graphics publicly depends on Vulkan
and VMA through `Vulkan::Vulkan` and `GPUOpen::VulkanMemoryAllocator`, including
their transitive header and linkage requirements. Platform publicly depends on
GLFW 3.4 through `glfw` (#347); Core and Graphics do not. The project still
does not link optional shader backends.

## Components and package exports

The initial component graph exposes only the three architecture targets
`Terreate::Core`, `Terreate::Platform`, and `Terreate::Graphics`.  The
`TERREATE_BUILD_CORE`, `TERREATE_BUILD_PLATFORM`, and
`TERREATE_BUILD_GRAPHICS` options select them independently; Platform and
Graphics require Core but never enable it implicitly.  These `TERREATE_BUILD_*`
options are the sole component configuration API, including when reconfiguring
an existing build tree.

The first optional Integration (#227, #363), `Terreate::IntegrationPlatformGraphics`,
connects Platform and Graphics through their public APIs: it creates a Vulkan
Surface from a Platform Window (see
[Surface ownership and the Window Integration](docs/architecture/surface.md)).
Neither Platform nor Graphics depends on it. Its option,
`TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS`, is on by default only when both
of its dependencies are. Turning it on while Platform or Graphics is off is a
configure error that names the missing option; Terreate does not enable a
component implicitly. Request it with
`find_package(Terreate REQUIRED COMPONENTS IntegrationPlatformGraphics)`, which
also imports Platform and Graphics and their dependencies (GLFW and Vulkan).

The second Integration (#279), `Terreate::IntegrationAssetGraphics`, connects Asset and Graphics: it
plans an Asset `MeshData` as vertex and index buffers, creates them and returns the upload items for
`graphics::prepareUploadBatch`, in three explicit steps that record, submit and wait for nothing (see
[Asset-Graphics Integration](docs/architecture/asset_graphics.md)). Part 2 does the same for an `ImageData`: it plans the
Vulkan format and one copy region per mip and layer, creates the image (no view, no sampler) and returns the upload
items; mips are not generated and no layout transition is recorded by the explicit steps (#467 mip generation is reserved; #468 added an opt-in transition). Part 3 (#325) uploads a block-compressed `CompressedImageData` (for example the Basis Universal Adapter's result) the same way, with `checkCompressedFormatSupport` as the CPU device check and no mip generation (six-face data gives a cube-compatible image; `submitCompressedImageUpload` and `uploadCompressedImageBlocking` are the convenience, with the application passing the `FormatProperties` of its chosen format). A beginner layer (#463) adds `defaultMeshAttributeBindings`, a non-blocking `submitMeshUpload` (never waits; returns the buffers, the staging owner and the submission receipt for a `RetirementQueue`) and a blocking `uploadMeshBlocking` (own pool, command buffer and fence; the name says it waits). For images (#463) the convenience is `submitImageUpload` (non-blocking, never waits) and `uploadImageBlocking` (blocks, the name says it): they record the Undefined to copy-layout barrier, the upload and, by default in the convenience description, the opt-in transition to `ShaderReadOnlyOptimal` (`none` keeps the copy layout); the application still creates the `ImageView` and `Sampler`. Asset does not depend on Graphics
and Graphics does not depend on Asset. Its option, `TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS`, is on by
default only when both `TERREATE_BUILD_ASSET` and `TERREATE_BUILD_GRAPHICS` are, and turning it on without
one of them is a configure error. Request it with
`find_package(Terreate REQUIRED COMPONENTS IntegrationAssetGraphics)`, which imports Asset, Graphics and
Core (and Vulkan, not GLFW).

The stb_image Adapter (#277), `Terreate::AdapterAssetImageStb`, decodes the bytes of a PNG, JPEG, BMP, TGA or
Radiance HDR in memory into an Asset `ImageData` (`terreate::adapter::asset_image_stb::decodeImage`), with
decode limits, named errors and diagnostics (see [stb_image Adapter](docs/architecture/asset_image_stb.md)). It reads no
file and creates no GPU resource; stb_image is a private build input, so a consumer needs nothing but Asset. Its
option, `TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB`, is on by default only when `TERREATE_BUILD_ASSET` is on and
`stb_image.h` is found (`TERREATE_STB_INCLUDE_DIR`, the environment variable `STB_INCLUDE` set by the devShell, or a
standard search); turning it on without Asset or without the header is a configure error. Request it with
`find_package(Terreate REQUIRED COMPONENTS AdapterAssetImageStb)`, which imports Asset and Core only.

The cgltf Adapter (#278), `Terreate::AdapterAssetGltfCgltf`, decodes a glTF 2.0 or GLB in memory into an Asset
`ModelData` (`terreate::adapter::asset_gltf_cgltf::decodeGltf`): meshes and primitives, node transforms and
hierarchy, core metallic-roughness materials, textures, samplers and images, with decode limits, named
errors and diagnostics (see [cgltf Adapter](docs/architecture/asset_gltf_cgltf.md)). External buffers and
images go through the application's resolver, glTF images are decoded by a callable the application passes
(the stb_image Adapter's `decodeImage` can be wrapped as it), and animations, skins, morph targets, cameras,
lights and extensions are listed as unsupported, never dropped silently; a file that requires an extension
is refused (except the applied extensions, among them `KHR_texture_basisu`: the KTX2 sources of its textures are parsed, not transcoded, into `ModelData::compressed_images`, so it needs no decoder; the application transcodes them with the Basis Universal Adapter, see [the path from glTF to the GPU](docs/architecture/asset_gltf_cgltf.md#composing-with-the-basis-universal-adapter)). It reads no file and creates no GPU resource; cgltf is a private build input (a pinned flake
input, `CGLTF_INCLUDE` in the devShell), so a consumer needs nothing but Asset. Its option,
`TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF`, is on by default only when `TERREATE_BUILD_ASSET` is on and
`cgltf.h` is found (`TERREATE_CGLTF_INCLUDE_DIR`, the environment variable `CGLTF_INCLUDE`, or a standard
search); turning it on without Asset or without the header is a configure error. Request it with
`find_package(Terreate REQUIRED COMPONENTS AdapterAssetGltfCgltf)`, which imports Asset and Core only.

The Draco Adapter (#475), `Terreate::AdapterAssetDraco`, decodes a Draco-compressed triangle mesh in memory into an
Asset `MeshData` (`terreate::adapter::asset_draco::decodeDracoMesh`; see
[Draco Adapter](docs/architecture/asset_draco.md)) and is what an application wraps as the Draco decoder of the glTF
Adapter (`DracoDecoderView`), which then accepts `KHR_draco_mesh_compression`: without a bound decoder a Draco
primitive is skipped and reported as unsupported and a file that requires the extension is refused, as before. The
glTF Adapter does not depend on this Adapter. Draco has a history of hostile-input vulnerabilities, so the limits
(vertices, indices, attributes, estimated bytes) are checked before decoding and before the attribute data is
allocated, and the version of libdraco is part of your attack surface: **Draco 1.5.8 or newer is required** (1.5.7 and
older can be made to spend seconds and 256 MiB by a 190-byte stream, which no limit of the Adapter can bound), and
the build refuses an older one with a configure error, in the source tree and in the installed package. The devShell
provides 1.5.9; on Debian 13 (`libdraco-dev` 1.5.6) `tools/fetch-deps.sh draco` builds it. Decode untrusted Draco in
a process with a memory and a time limit as defense in depth. Unlike stb and cgltf, libdraco is a compiled
library: it is found with `find_package(draco CONFIG)` (`TERREATE_DRACO_DIR`, the environment variable `DRACO_DIR`
set by the devShell, or the standard search), the Adapter links it privately, and the installed package finds it
again for this component only. Its option, `TERREATE_BUILD_ADAPTER_ASSET_DRACO`, is on by default only when
`TERREATE_BUILD_ASSET` is on and a sufficient Draco is found; turning it on without Asset or without Draco is a configure error.
Request it with `find_package(Terreate REQUIRED COMPONENTS AdapterAssetDraco)`, which imports Asset and Core and
finds Draco.

The meshoptimizer Adapter (#476), `Terreate::AdapterAssetMeshopt`, decodes one meshopt-compressed buffer in memory
(`terreate::adapter::asset_meshopt::decodeMeshoptBuffer`; see
[meshoptimizer Adapter](docs/architecture/asset_meshopt.md)) and is what an application wraps as the meshopt decoder of
the glTF Adapter (`MeshoptDecoderView`, the last argument of `decodeGltf`), which then accepts
`EXT_meshopt_compression` (and `KHR_meshopt_compression`): every compressed buffer view is decoded once, the
accessors read the decoded bytes, and the decoded size counts against `max_decoded_bytes`. Without a bound decoder
the fallback data is read and reported as unsupported and a file that requires the extension is refused, as before.
The glTF Adapter does not depend on this Adapter. The input is treated as hostile: the mode, filter, stride and count
combination and `count * stride` (overflow-safe) are checked against the output limit before anything is allocated.
Like Draco, meshoptimizer is a compiled library: it is found with `find_package(meshoptimizer CONFIG)`
(`TERREATE_MESHOPT_DIR`, the environment variable `MESHOPT_DIR` set by the devShell, or the standard search), the
Adapter links it privately, and the installed package finds it again for this component only. **meshoptimizer 1.2 or newer is required** (the version tested and
pinned; older ones are not supported) and the build refuses an older one with a configure error, in the source tree and
in the installed package. Debian 13's 0.22 is below it, so `tools/fetch-deps.sh meshoptimizer` builds the pinned 1.2.
Its option, `TERREATE_BUILD_ADAPTER_ASSET_MESHOPT`, is on by default only when `TERREATE_BUILD_ASSET` is on and a
sufficient meshoptimizer is found; turning it on without Asset or without meshoptimizer is a configure error. Request it with
`find_package(Terreate REQUIRED COMPONENTS AdapterAssetMeshopt)`, which imports Asset and Core and finds meshoptimizer.

The Basis Universal Adapter (#325), `Terreate::AdapterAssetBasisu`, transcodes the Basis Universal data of a parsed KTX2
file (`asset::parseKtx2`, then `terreate::adapter::asset_basisu::transcodeKtx2`; see
[Basis Universal Adapter](docs/architecture/asset_basisu.md)) into the GPU block format the **application** chooses
(`asset::CompressedFormat`: BC1, BC3, BC4, BC5, BC7, ETC2 RGB and RGBA, ASTC 4x4, or an explicit uncompressed `rgba8`),
returning an `asset::CompressedImageData`. The library never picks or substitutes a format: a target that does not fit
the source (alpha dropped without `discard_alpha`, `bc5_rg` without a second channel, sRGB data in a one- or
two-channel format) is a named error. Nothing is transcoded while a file is parsed. The input is treated as hostile: the
limits, the counts against each other, every level's declared size and the result size (overflow-safe) are checked
before anything is allocated. Basis Universal installs no CMake package, so its transcoder is compiled into the Adapter from a
**source tree** (`TERREATE_BASISU_DIR`, or the environment variable `BASISU_DIR` set by the devShell; the root of the
tree) and the installed package needs nothing from it; the build needs a C compiler too (its Zstandard decoder is C).
**Basis Universal 2.50 or newer is required** (the version tested and pinned; older ones are not supported) and the build
refuses an older tree with a configure error; `tools/fetch-deps.sh basisu` unpacks the pinned tree on a distribution that
does not have it. Its option, `TERREATE_BUILD_ADAPTER_ASSET_BASISU`, is on by default only when `TERREATE_BUILD_ASSET` is on
and a sufficient source tree is given; turning it on without Asset or without the sources is a configure error. Request it
with `find_package(Terreate REQUIRED COMPONENTS AdapterAssetBasisu)`, which imports Asset and Core only.

The SPIR-V reflection Adapter (#262), `Terreate::AdapterGraphicsSpirvReflect`, reads a `graphics::SpirvBinary` on the CPU, without
a Device (`terreate::adapter::graphics_spirv_reflect::reflectSpirv`; see
[SPIR-V reflection Adapter](docs/architecture/spirv_reflection.md)), into the plain `graphics::ShaderReflection` values of
Graphics (see [Shader reflection values](docs/architecture/shader_reflection.md)): entry points with their stage and local size,
the descriptor bindings each entry point uses (set, binding, type, count with an explicit marker for unsized and
specialization-dependent arrays, access), push constant ranges, specialization constants with their defaults, and the vertex
inputs of a vertex shader. What is ambiguous (one binding with two types, a count that is a specialization constant) or not
described (an OpenCL kernel, a type with no vertex format) is a structured **finding** of the result, never silently
dropped. Reflection never creates or infers a pipeline: Graphics does not call it, a pipeline built without it is exactly as
valid, and the opt-in pure functions of `<terreate/graphics/reflection_conversion.hpp>` only turn the values into the
description types the explicit builders already take (`descriptorSetLayoutDescription`, `pushConstantRanges`,
`specializationMapEntries`, `compareVertexAttributes`), failing with a named error where the metadata does not decide.
SPIR-V is treated as hostile input: size and count limits are checked first, and every module is **validated by SPIRV-Tools**
before SPIRV-Reflect (which assumes valid input and was found to crash on mutated modules) reads it. SPIRV-Reflect (one C
file, pinned to the Vulkan SDK 1.4.363.0 release, minimum enforced as the API the Adapter uses) is compiled into the Adapter from a
**source tree** (`TERREATE_SPIRV_REFLECT_DIR`, or `SPIRV_REFLECT_DIR` set by the devShell; `tools/fetch-deps.sh spirv-reflect`
unpacks it) and the installed package needs nothing from it; SPIRV-Tools is an installed package
(`TERREATE_SPIRV_TOOLS_DIR`, `SPIRV_TOOLS_DIR`, or `find_package(SPIRV-Tools CONFIG)`) that the Adapter links privately and the
installed package finds again for this component. Its option, `TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT`, is on by
default only when `TERREATE_BUILD_GRAPHICS` is on and both are found; request it with
`find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsSpirvReflect)`, which imports Graphics, Core and SPIRV-Tools.

Graphics also defines, without bundling any compiler, the contract of an optional shader compiler (#261,
`<terreate/graphics/shader_compiler.hpp>`; see [Shader compiler adapter contract](docs/architecture/shader_compiler.md)): a CPU-only
compile request and result with structured diagnostics, an application-provided include hook, a backend-options escape hatch and
an optional forwarding of diagnostics to your `DiagnosticSinkView`. Precompiled SPIR-V stays the first-class path, Graphics
works with no compiler bound, and nothing compiles implicitly. A source error is a normal result with located diagnostics by
default; a request can choose (`ShaderCompileRequest::source_error_policy = ShaderSourceErrorPolicy::as_error`) to receive it as
a `ShaderCompileError::compile_failed` error instead, with the full diagnostics still forwarded to your sink and available through
an optional out argument of `compileShader`.

The shaderc Adapter (#521), `Terreate::AdapterGraphicsShaderc`, is the first real backend of that contract: it compiles GLSL
and HLSL source text to SPIR-V with [shaderc](https://github.com/google/shaderc) on the calling thread
(`terreate::adapter::graphics_shaderc::ShadercCompiler`, bound with `ShaderCompilerView::bind`; see
[shaderc Adapter](docs/architecture/graphics_shaderc.md)). All stages shaderc supports (including mesh, task and ray tracing),
Vulkan 1.0 to 1.4 and SPIR-V 1.0 to 1.6 targets, the three optimization levels, macros, a documented subset of shaderc options
(everything else is reported ignored by name), every `#include` through your resolver with the contract's depth, count and byte
limits, and diagnostics parsed from shaderc's messages (file and line; shaderc prints no column). shaderc is a private backend (no
public header includes it) and is found by files, since it publishes no CMake package: `libshaderc-dev` on Debian 13 (2025.2, the
minimum, found by itself) or `TERREATE_SHADERC_DIR` / `SHADERC_DIR` (the devShell sets it, shaderc 2026.1). One `ShadercCompiler`
may compile from several threads (shaderc documents it). Its option, `TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC`, is on by default
only when `TERREATE_BUILD_GRAPHICS` is on and a sufficient shaderc is found; request it with
`find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsShaderc)`, which imports Graphics, Core and shaderc.

The FreeType Adapter (#527, parts 1 and 2), `Terreate::AdapterAssetFreetype`, opens one face of an in-memory TrueType or OpenType font
(`terreate::adapter::asset_freetype::FontRasterizer::open`) and returns it as a validated `asset::FontFace` (metrics, names, Unicode
coverage, flags), looks up glyphs by code point, reads glyph metrics and rasterizes 8-bit coverage bitmaps
(`glyphIndex`, `metrics`, `rasterize`; see [FreeType Adapter](docs/architecture/asset_freetype.md)). WOFF and WOFF2 are refused (supply a decompressed
sfnt), only scalable faces are opened, and every limit is explicit. **FreeType is not sandboxed and has no time bound: this is a baseline
decoder, so process untrusted fonts in a separate restricted process.** FreeType is a private backend (no public header includes it), is
**not bundled**, and is found by files: `libfreetype-dev` on Debian 13 (2.13.3, the minimum, found by itself) or `TERREATE_FREETYPE_DIR` /
`FREETYPE_DIR` (the devShell sets it, FreeType 2.14.3); only the shared library is accepted. Its option,
`TERREATE_BUILD_ADAPTER_ASSET_FREETYPE`, is on by default only when `TERREATE_BUILD_ASSET` is on and a sufficient FreeType is found; request
it with `find_package(Terreate REQUIRED COMPONENTS AdapterAssetFreetype)`, which imports Asset, Core and FreeType (an Asset-only consumer needs
no FreeType). The glyph renderer of #344 (the glyph index and quads, the atlas upload, the baseline shaders and the draw helper, in
`Terreate::IntegrationAssetGraphics`) and the example that draws text with it, `examples/text`, are described in
[Glyph quads](docs/architecture/asset_graphics_glyph.md): it draws glyphs that the application has placed, it does not shape text.

The HarfBuzz Adapter (#301 part 5), `Terreate::AdapterAssetHarfbuzz`, is a shaper for the text shaping contract of Asset: a `terreate::adapter::asset_harfbuzz::HarfbuzzShaper` is bound as an `asset::ShaperView` and shapes one run with HarfBuzz (kerning, ligatures, contextual forms and mark positioning of complex scripts, right-to-left runs in visual order, OpenType features passed through), reporting its `ShaperCapabilities` for `asset::shapeText`; `asset::SimpleShaper` and this shaper are interchangeable behind the same view and `shapeText` validates both the same way (see [HarfBuzz Adapter](docs/architecture/asset_harfbuzz.md)). The glyph ids are those of the font file, so they match the FreeType Adapter's without the two Adapters depending on each other. A glyph the contract cannot express (a negative advance) fails the run instead of being repaired. It does not run the bidirectional algorithm or break lines. **HarfBuzz is not sandboxed and has no time bound: process fonts and texts from untrusted sources in a separate restricted process.** HarfBuzz is a private backend (no public header includes it), is **not bundled**, and is found by files like FreeType: `TERREATE_HARFBUZZ_DIR` / `HARFBUZZ_DIR` (the devShell sets it, HarfBuzz 13.2.1, the minimum; Debian 13's 10.2.0 is too old, so the Adapter is not built there unless a newer one is supplied); only the shared library is accepted. Its option, `TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ`, is on by default only when `TERREATE_BUILD_ASSET` is on and a sufficient HarfBuzz is found; request it with `find_package(Terreate REQUIRED COMPONENTS AdapterAssetHarfbuzz)`, which imports Asset, Core and HarfBuzz (an Asset-only consumer needs no HarfBuzz).

The ICU Adapter (#561), `Terreate::AdapterAssetIcu`, makes the `asset::BreakOpportunity` list that `asset::layoutLines` takes from UAX #14 (the Unicode line breaking algorithm) with ICU's line break iterator: `terreate::adapter::asset_icu::lineBreakOpportunities(text, options, limits, out)` gives the same list as `asset::simpleBreakOpportunities` (byte offsets of the original text, `mandatory` or `optional`, the hanging spaces and terminators) but with kinsoku (small kana, the prolonged sound mark, closing and opening brackets and punctuation), Hangul, numbers, quotations and emoji sequences, in the three strictness levels of CSS `line-break` (`strict`, `normal`, `loose`) and tailored by a language tag (`ja`, `zh`, `ko`, `und`). It targets ICU 78.3 (Unicode 17.0), is found by files (`TERREATE_ICU_DIR` or `ICU_DIR`), is private (no public header includes ICU) and not bundled, and is not built where only an older ICU exists (Debian 13's 76.1). The same component runs the first part of the bidirectional algorithm (#560, part 1): `terreate::adapter::asset_icu::resolveBidi(text, options, limits, out)` gives the paragraphs and the UAX #9 embedding levels as level runs in logical order (`asset::BidiLevelRun`, byte offsets of the original text; `ParagraphDirection` ltr, rtl or auto by the first strong character, with no strong character ltr), and `asset::shapeBidiText` (`<terreate/asset/text_bidi.hpp>`, Asset has no bidi algorithm of its own) shapes each level run in the direction of its level and writes the real level into `ShapedRun::bidi_level`, with the runs in LOGICAL order. Part 2 of #560 is in Asset: `asset::layoutBidiLines` (`<terreate/asset/text_bidi_layout.hpp>`) breaks the lines in logical order, also inside a right-to-left run, applies L1 and L2 per line and returns the segments in visual order, and `placeBidiLayout` (Asset-Graphics) places them; `layoutLines` is unchanged and still treats an rtl run as one unbreakable unit. Mirrored characters (L4) are the shaper's (HarfBuzz does it); caret and selection mapping and justification are not covered. The official `BidiTest.txt` matches in all 770241 cases and `BidiCharacterTest.txt` in all but 21 of 91707 lines (limits of ICU, pinned by the test). See [ICU Adapter](docs/architecture/asset_icu.md).

The image-based lighting data of #290 (`asset::IblData` on the CPU, its upload and the packed SH9 in `Terreate::IntegrationAssetGraphics`) and the example that samples it, `examples/ibl`, are described in [Image-based lighting on the GPU](docs/architecture/asset_graphics_ibl.md): the example is a demonstration of the sampling contract, not a renderer (#289). The examples are listed in [Examples](docs/examples.md); none of them is installed.

Graphics can also tell, before a Device exists, what a physical device can present
to a Surface: `<terreate/graphics/presentation.hpp>` (#364) observes it and
resolves the present queue, format, present mode and `VK_KHR_swapchain` into a
Device request (see
[Presentation support and requirements](docs/architecture/presentation.md)).

Install the selected targets and use the same namespace from a consumer:

```cmake
find_package(Terreate REQUIRED COMPONENTS Core Graphics)
target_link_libraries(app PRIVATE Terreate::Graphics)
```

The package reports disabled or unknown requested components through the
standard `<Package>_<Component>_FOUND` and `<Package>_NOT_FOUND_MESSAGE`
variables.  Optional component requests can therefore be inspected without
failing a quiet package lookup, while required requests fail through
`find_package`. Graphics discovers Vulkan and VMA when it is built; package
consumers discover them only when Graphics is requested and available. Core-only
and Graphics-OFF packages do not discover Vulkan or VMA. An optional Graphics
request with unavailable dependencies must leave Core usable rather than force
VMA on Core-only consumers. Only a Platform request discovers GLFW 3.4
(`glfw3` CONFIG); a required Platform request fails when it is missing, and an
optional one leaves Core usable.

Asset (#345) is CPU-only: `TERREATE_BUILD_ASSET` (default ON) builds `Terreate::Asset`, which
depends on Core alone. Like Platform and Graphics it requires Core and never enables it implicitly,
and an `Asset` request searches for no external package, so it never brings Vulkan or GLFW.

Geometry (#326) is the CPU-only math Module for bounds, culling and picking: `TERREATE_BUILD_GEOMETRY` (default ON) builds
`Terreate::Geometry`, which depends on Core alone (never on Asset or Graphics), needs neither Vulkan nor GLFW, and is requested
with `find_package(Terreate REQUIRED COMPONENTS Geometry)`. It requires Core and never enables it implicitly. The first part
adds the plain value types (`Aabb`, `Sphere`, `Obb`, `Plane`, a column-major `Mat4`), their validators, a few pure helpers, and
the conventions and numerics policy; the bounds, culling and picking algorithms follow (see
[Geometry](docs/architecture/geometry.md)).

Rendering (#286) is the CPU-only module for the data that rendering, culling and picking share: `TERREATE_BUILD_RENDERING` (default follows Geometry)
builds `Terreate::Rendering`, which depends on Core and Geometry only (never on Asset, Graphics or Platform), needs neither Vulkan nor GLFW,
and is requested with `find_package(Terreate REQUIRED COMPONENTS Rendering)` (Geometry and Core are imported with it). It requires Geometry
and Core and never enables them implicitly. The first part adds `Transform` (translation-rotation-scale, as in glTF and Asset), the view
matrix (`lookAt`), the perspective and orthographic projections with explicit depth range, reversed Z and infinite far options, and a `View`
that hands the same options to Geometry's frustum extraction and screen picking; part 2 adds the punctual lights (see
[Rendering](docs/architecture/rendering.md)).

Ui (#299) is the CPU-only module that computes the rectangles of a user interface: `TERREATE_BUILD_UI` (default follows Core) builds
`Terreate::Ui`, which depends on Core only (never on Asset, Geometry, Graphics or Platform), needs neither Vulkan nor GLFW, and is
requested with `find_package(Terreate REQUIRED COMPONENTS Ui)`. It requires Core and never enables it implicitly. The application owns a flat
array of nodes (the id of a node is its index, parents come before children, so a cycle is impossible); `layout` is a pure function from that
array, a root size, a direction, a content scale and an optional measure callback to one result per node: its rectangle in root space and in its
parent's space (physical pixels, optionally snapped edge by edge to whole pixels), its effective clip rectangle and a visible flag. Placement is
anchors plus offsets (relative), an absolute offset from the parent's origin, or a minimal stack (spacing, minimum and maximum, weights, alignment);
every horizontal value can be written as left/right or as start/end. It draws nothing and keeps nothing. Scrolling is part 2 of #300 (below), and
the bridge from shaped Asset text to its measure callback is the Asset-Ui Integration below (see [Ui](docs/architecture/ui.md)).

Ui also holds the interaction contract (#300 part 1), still Core only and testable with no window: Ui defines its own small input events (pointer move,
button press and release, a key, a code point, window focus), the application owns one plain `InteractionState` value and a `NodeInteraction` flag
per node (`hit_testable`, `blocks_input`, `focusable`, `enabled`), and a pure `processEvent(state, view, options, event, out_events)` updates the
state and appends hover, pointer-down/up, click, capture, focus and forwarded key/text events for node indices. `hitTest` takes physical-pixel
points and orders by array order (a later node is above an earlier one) over `rect` intersected with `clip`; Tab and Shift+Tab walk the focusable
nodes in depth-first pre-order; `revalidate` brings the state in line after a relayout. Calls have the strong guarantee, no callback and no thread.
The conversion from raw Platform events is the Platform-Ui Integration below.

Scrolling (#300 part 2) keeps the same shape: a node is a scroll container through a required `Node::scroll` (`none`, `horizontal`, `vertical`, `both`;
the `make*` helpers set `none`, and a container must clip), the APPLICATION owns the offsets in an array parallel to the nodes (logical units) and passes
it to `layout(nodes, options, scroll_offsets, measure)`, which clamps each to `[0, max]`, translates the container's children and descendants, and reports
the content size, the maximum and the effective offset to store back in `NodeLayout::scroll`. A `Scrolled` wheel event (pixels or lines, routed to the
innermost container that can move and chained outwards, each axis on its own) and drag scrolling (a press that moves past a threshold becomes a drag and
cancels the click) make `processEvent` append `scroll_changed` events; Ui writes no offset, the application stores it and lays out again. `scrollIntoView`
returns the offset that brings a node into a container's viewport. Hit testing and clipping read the scrolled results unchanged. Scrollbars, keyboard
scrolling, inertia and animation are the application's (see [Ui](docs/architecture/ui.md), "Scrolling").

The Asset-Ui Integration (#590), `Terreate::IntegrationAssetUi`, makes Asset's text layout (`layoutLines`, `layoutBidiLines`) the measure
callback of the Ui layout, so a wrapped text gets from Ui exactly the box it is drawn in (see
[Asset-Ui Integration](docs/architecture/asset_ui.md)). `TextMeasurer` reads an application-owned table of BORROWED shaped texts keyed by node
index (no cache, no ownership), measures in physical pixels and maps an unconstrained request to the natural size; `layoutMeasured` (with the `RecordingMeasurer`) gives the
layout of a text in the rectangle Ui assigned, which you draw with `placeLayout` / `placeBidiLayout` (the Integration itself needs no Graphics).
It links exactly Asset and Ui, needs no Adapter, Vulkan or GLFW, and its option, `TERREATE_BUILD_INTEGRATION_ASSET_UI`, is on by default only
when both `TERREATE_BUILD_ASSET` and `TERREATE_BUILD_UI` are (a configure error when asked for without one of them). Request it with
`find_package(Terreate REQUIRED COMPONENTS IntegrationAssetUi)`. `examples/text --ui` draws a small UI laid out this way.

The Platform-Ui Integration (#300 part 1b), `Terreate::IntegrationPlatformUi`, converts raw Platform events into Ui input events (see
[Platform-Ui Integration](docs/architecture/platform_ui.md)): `toUiInput(metrics, event)` maps cursor, buttons, keys (Tab is the one key Ui interprets; every
other key is forwarded with its raw GLFW values), characters, window focus and the wheel (GLFW's unit-less scroll offsets become `lines`, y sign flipped to Ui's convention), and converts a cursor position from window (screen) coordinates to Ui's
physical pixels by the ratio of the framebuffer size to the window size (not by the content scale, which does not relate screen coordinates to pixels on
Windows and X11). It links exactly Platform and Ui, needs no window to test, and its option, `TERREATE_BUILD_INTEGRATION_PLATFORM_UI`, is on by default only
when both are built; `find_package(Terreate REQUIRED COMPONENTS IntegrationPlatformUi)`.

The Asset-Rendering Integration (#286 part 3), `Terreate::IntegrationAssetRendering`, converts Asset node transforms (`TrsTransform`,
`MatrixTransform`, `NodeTransform`) into `Transform` and `Mat4` and an `asset::LightData` plus the world matrix of its node into a
`rendering::Light`, on the CPU only (see [Asset-Rendering Integration](docs/architecture/asset_rendering.md)). It links exactly Asset and
Rendering, so neither depends on the other, and needs neither Vulkan nor GLFW. `worldPlacements` walks one scene of a `ModelData` depth-first (an explicit stack) and returns the world `Mat4` of every mesh primitive and light; the application owns when it is called.
Its option, `TERREATE_BUILD_INTEGRATION_ASSET_RENDERING`, is on by default only when both
`TERREATE_BUILD_ASSET` and `TERREATE_BUILD_RENDERING` are, and turning it on without one of them is a configure error. Request it with
`find_package(Terreate REQUIRED COMPONENTS IntegrationAssetRendering)`, which imports Asset, Rendering, Geometry and Core.

The Rendering-Graphics Integration (#287 part 1), `Terreate::IntegrationRenderingGraphics`, draws meshes with Rendering's values through
Graphics: the unlit and Lambert mesh shader presets (offline SPIR-V with a drift check), the per-draw data in push constants (128 or, compact, 80 bytes) or a dynamic-offset uniform buffer, as the application chooses, and the
per-frame uniform (112 bytes), pipeline and descriptor descriptions that fit them, and one validated draw recorder (see
[Rendering-Graphics Integration](docs/architecture/rendering_graphics.md)). It links exactly Rendering and Graphics (Geometry, Core and
Vulkan come through them) and needs no Asset. Its option, `TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS`, is on by default only when both
`TERREATE_BUILD_RENDERING` and `TERREATE_BUILD_GRAPHICS` are, and turning it on without one of them is a configure error. Request it with
`find_package(Terreate REQUIRED COMPONENTS IntegrationRenderingGraphics)`, which imports Rendering, Graphics, Geometry and Core.

`cmake.package_smoke` checks this from outside the build tree (#285). It
installs four packages (all components, Core only, Platform only, Graphics
only), then configures separate consumer projects that use only
`CMAKE_PREFIX_PATH`. It verifies that:

- a required component that was not built fails with a message naming it and
  the `TERREATE_BUILD_*=ON` option, and an optional one leaves Core usable;
- installed package files and the include directories a consumer receives
  (including system include directories) do not refer to the source or build
  tree, and contain no unresolved generator expression;
- Core and Graphics consumers import no GLFW target or link dependency, while a
  Platform consumer receives `glfw` as `Terreate::Platform`'s link dependency
  and runs a Runtime and Window on GLFW's null backend.
- an Integration consumer receives GLFW and Vulkan, imports Platform and
  Graphics with it, and runs the installed Integration on the null backend,
  where it refuses explicitly; every other package either has no Integration or
  reports the disabled-component diagnostic.

Allocator integration is already merged into main. Its public-interface and
installed-consumer contracts retain the same `Terreate::Graphics` target and
transitive dependency visibility; allocator-test linker wrapping is private to
the test executable, not an installed usage requirement. Merged implementation
does not establish a verified package release or formal KAGARI qualification,
and this documentation update claims no newly performed validation.

### Graphics instance ownership

`terreate/graphics/instance.hpp` separates configuration from native
ownership. `resolveInstance` copies its `InstanceDescription` and
`InstanceCapabilities` inputs into a value-owned `InstancePlan`; the inputs
may be changed or destroyed after resolution. `InstancePlan` is copyable and
uses ordinary default move semantics. Its observer functions are zero-copy,
read-only borrowed references, and `createInstance` consumes those references
directly without normalizing or copying the plan before native apply. On
success, `createInstance` stores an independent copy in its move-only
`Instance` owner.

`Instance::nativeHandle()` and `Instance::plan()` are borrowed observers. Do
not retain either result after destroying or moving the owning `Instance`;
reacquire them from the current owner. Plan collection observers follow the
same lifetime rule across plan moves. A `DiagnosticSinkView` passed to
`createInstance` is copied as a view, not as ownership of its target, so the
application-owned sink target must outlive the resulting `Instance`.
