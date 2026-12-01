# SPIR-V reflection Adapter: entry points, bindings, push constants, specialization constants, vertex inputs (#262)

`Terreate::AdapterGraphicsSpirvReflect` reads a SPIR-V binary into the plain
[`ShaderReflection`](shader_reflection.md) values of Graphics, on the CPU, without a Device, an Instance or any Vulkan call.
It is an **optional, separate component**: Graphics does not link it, calls it, or needs it (a pipeline is built without
reflection exactly as before), and it creates no shader module, layout or pipeline. What the application does with the
result, including the opt-in conversions to the explicit builders' inputs, is described in
[Shader reflection values and opt-in conversions](shader_reflection.md).

```cpp
#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>

auto binary = terreate::graphics::SpirvBinary::fromWords(words);        // the existing #260 binary
auto reflection = terreate::adapter::graphics_spirv_reflect::reflectSpirv(*binary);
// or reflectSpirv(std::span<const std::uint32_t>{words}), which applies the same header checks
```

`reflectSpirv(binary_or_words, request)` returns `terreate::Result<graphics::ShaderReflection>`. The request is
`ReflectionRequest{ReflectionLimits limits}` and defaults to limits that suit any real shader.

## The two backends, and why

Two third-party libraries are involved, each for one job, both private to the Adapter (no public header includes either; the
test of the installed package and the component matrix check that nothing of them leaks):

| Job | Library | Why |
| --- | --- | --- |
| read the module | **SPIRV-Reflect** (KhronosGroup, Apache-2.0), one C file, `spirv_reflect.c` | exposes exactly what is needed: entry points with their *statically used* descriptor bindings, push constant blocks with sizes, specialization constants with default values, stage inputs with their vertex attribute formats, array lengths with the specialization-constant marker; about 6000 lines of C that compile into the Adapter, no CMake package, no runtime |
| validate the module first | **SPIRV-Tools** validator (Khronos, Apache-2.0), an installed library | SPIRV-Reflect is explicit that it *assumes valid SPIR-V* (its README: "is not a validator"), and it is not hardened against anything else (below) |

**SPIRV-Cross was the alternative** and was measured, not assumed: it is larger (four core C++ files, 9400 lines, and a
decompiler's worth of generality for what is only a reflection) and it did not survive the same mutation sweep either (a
mutated module aborts on a failed `assert`, and with `NDEBUG` dereferences a null object pool in the parser). So the choice was
not about robustness; it was SPIRV-Reflect for being the smaller and more direct source of the data, and a validator in front
because **neither** library can be handed hostile input.

### What was measured about hostile input (not claims of the libraries)

With the pinned SPIRV-Reflect compiled with `-fsanitize=address,undefined`, `NDEBUG` and no validator in front, a prefix of the
33 first words of the compute fixture crashed the process: SPIRV-Reflect's *own clean-up after its failure* dereferences an
interface-variable array that was never allocated. With the SPIRV-Tools validator (universal SPIR-V 1.6 environment) in front,
a one-off sweep over the eight fixtures (every prefix; every word set to 0, `~0`, top bit flipped, incremented, and each of its
four bytes set to 0x00 and 0xff) ran 37115 mutated modules: the validator accepted 10897 and SPIRV-Reflect then ran on those
**without a single sanitizer report or crash**. That harness was ad hoc and is not in the repository; the repository's test,
`adapter.graphics_spirv_reflect`, runs the same kinds of mutation (all prefixes, a one-word and a one-byte sweep per fixture,
1500 random multi-word mutations per fixture) through the whole Adapter and requires every outcome to be a value or one of
the Adapter's named errors; a run of that test under AddressSanitizer and UndefinedBehaviorSanitizer was done once by hand
(see the pull request) but the gate (`just project::check`) does not run sanitizers.

What this does **not** prove: that no valid-but-unusual module makes SPIRV-Reflect misbehave (the sweeps start from eight
real modules and only reach what mutation reaches), or that SPIRV-Tools is free of defects. Treat reflection of untrusted SPIR-V
as an attack surface: use the smallest `ReflectionLimits` that fit your shaders, in a process with a memory and time limit.
The pinned SPIRV-Reflect is compiled with `NDEBUG` and without its own assertions, so a bad module is an error, never an abort.

## Hostile input: what is bounded when

In order, before and after the backend:

1. `std::span` overload: the five header words get `SpirvBinary`'s checks (magic, version 1.0-1.6, nonzero bound, zero
   schema); a moved-from `SpirvBinary` is `invalid_binary`.
2. `ReflectionLimits`, checked **before** anything reads the module: `max_words` (default 262144, 1 MiB) and `max_id_bound`
   (131072). Then, on what the backend returns, before copying it: `max_entry_points` (256), `max_descriptor_bindings` per
   entry point (4096), `max_specialization_constants` (4096), `max_vertex_inputs` per entry point after expansion of
   matrices and arrays (1024) and `max_findings` (4096). An exceeded limit is `limit_exceeded` naming the numbers; nothing is
   truncated and no finding is dropped.
3. The module is validated by SPIRV-Tools in the universal SPIR-V 1.6 environment: the rules every target shares, none that only
   Vulkan adds, so a module valid for any environment is accepted (an OpenCL kernel module is, and is then reported as an
   unsupported execution model rather than refused). Scalar block layout is allowed; the other layout rules stay on. Rejection is
   `invalid_spirv` with the validator's message and instruction index.
3b. Array types nested deeper than 32 levels are `limit_exceeded` (SPIRV-Reflect writes one length per level into a 32-entry table without checking; this was found by review and is **not covered by a test**).
4. SPIRV-Reflect runs on the validated words (borrowing them, no copy). Whatever it still refuses is `unsupported_spirv`
   (valid module, a construct it cannot handle), `limit_exceeded` (its own recursion/range limits) or `out_of_memory`.
5. Values read from the backend's structures are checked before use: a literal default value is read only if it lies inside the
   module; counts and expanded locations are overflow-checked in 64 bits.

The time spent is linear in the module size for the validator and for the reflector within these limits; the limits, not a
timer, are the bound (the Adapter owns no thread and reads no clock).

## Errors

`SpirvReflectError` (category `terreate.adapter.graphics_spirv_reflect`): `invalid_binary`, `limit_exceeded`, `invalid_spirv`,
`unsupported_spirv`, `out_of_memory`, `backend_failure` (the backend reported its own internal error). Ambiguous or
undescribed constructs of a **valid** module are never errors: they are findings of a successful result (see the
[findings table](shader_reflection.md)).

## What is reflected, in terms of the backend

- Stage: the entry point's execution model, one Vulkan stage bit; a model with none (a kernel) is an `unsupported` finding
  and the entry point is not listed.
- Descriptor bindings: per entry point, the bindings in that entry point's static call graph, in set then binding order, with
  the Vulkan descriptor type numbers the backend uses (they are Vulkan's; a type this version does not know is an
  `unsupported` finding). Counts as in the value type; an array whose length constant is a specialization constant is found
  through the `SpecId` that SPIRV-Reflect stores for the dimension (a literal length has the sentinel `0xffffffff`; a `SpecId`
  of exactly that value could not be told apart).
- Push constants: the block's offset is its lowest member offset and its `size` is the end of its last member (verified
  with offset-16 blocks, arrays and matrices in the fixtures); a block that is inconsistent with its members is an
  `unsupported` finding.
- Specialization constants: from each `SpecId` decoration; the default is read from the literal.
- Vertex inputs: stage inputs of vertex entry points without built-ins.

## How the backends are built, and why

**SPIRV-Reflect** installs no CMake package for use as a library and its upstream guidance is to compile `spirv_reflect.c` into
the application, so, like Basis Universal, stb_image and cgltf, it is compiled into the Adapter's static library from a
**source tree** you give it:

- the one C file is compiled into an object library of its own with project warnings and clang-tidy off (third-party code; the
  include directory is a system include), `NDEBUG`, position independent code; its objects are added to the Adapter's archive,
  so the **installed package needs nothing from SPIRV-Reflect**: no link requirement, no header, no variable in the package files;
- the build needs a **C compiler** as well as C++: `enable_language(C)` is called when the Adapter is on;
- where the tree comes from, in order, the first one set deciding (no search of system prefixes): the cache variable
  `TERREATE_SPIRV_REFLECT_DIR`, then the environment variable `SPIRV_REFLECT_DIR` (the devShell sets it); a set but wrong value
  turns the default OFF, and an explicit `ON` fails naming the variable.

**SPIRV-Tools** is a large compiled library (and needs a C++ build of its own), so, like Draco and meshoptimizer, it is an
installed CMake package found with `find_package(SPIRV-Tools CONFIG)`: cache variable `TERREATE_SPIRV_TOOLS_DIR` (the directory
that contains `SPIRV-ToolsConfig.cmake`), else the environment variable `SPIRV_TOOLS_DIR`, else a normal search. The Adapter
links its static target (`SPIRV-Tools-static`; `SPIRV-Tools` in older packages) privately, which CMake exports as a link-only
requirement; the installed package finds SPIRV-Tools again, for this component only, and imports nothing else for it.

### The pinned versions and the minimum

- **SPIRV-Reflect**: release `vulkan-sdk-1.4.363.0` (commit `f3e261fda74ca81b44d1941931c6b7b5fe236d0e`, 2026-09-14) is the
  version tested and pinned. SPIRV-Reflect has no version number in its sources (the header's VERSION HISTORY stops at 1.0, 2018),
  so the **minimum is enforced as the API the Adapter uses**: CMake requires `spirv_reflect.h` to declare
  `SPV_REFLECT_MODULE_FLAG_NO_COPY`, `spvReflectCreateShaderModule2`, `spvReflectEnumerateEntryPointPushConstantBlocks`,
  `SPV_REFLECT_DECORATION_NON_READABLE`, `SPV_REFLECT_SHADER_STAGE_MESH_BIT_EXT`, `spec_constant_op_ids`,
  `SpvReflectSpecializationConstant`, `default_value_size` and `SPV_REFLECT_RESULT_ERROR_SPIRV_MAX_RECURSIVE_EXCEEDED`. The
  option is off by default with a tree that lacks one, and an explicit `ON` is a configure error naming the missing names.
  This is a proxy for "the version in use or newer", not a comparison: no older release was tested, and a newer one that renames
  something is refused rather than guessed at.
- **SPIRV-Tools**: no version number is available in its package or headers either, so CMake requires `libspirv.h` to declare
  `SPV_ENV_UNIVERSAL_1_6` (the newest SPIR-V version `SpirvBinary` accepts), `spvValidateWithOptions` and
  `spvValidatorOptionsSetScalarBlockLayout`; the installed package checks the same names again. The version in the devShell
  (locked by `flake.lock`) is 1.4.350.0.
- **Nix:** the devShell pins SPIRV-Reflect as a non-flake input like cgltf and Basis Universal (`flake.nix` input
  `spirvReflect`, tag `vulkan-sdk-1.4.363.0`, locked by `flake.lock`, exported as `SPIRV_REFLECT_DIR`) and exports nixpkgs'
  SPIRV-Tools as `SPIRV_TOOLS_DIR`. Both are build-time inputs; only SPIRV-Tools is found again by the installed package.
- **Without Nix:** `tools/fetch-deps.sh <dir> spirv-reflect` downloads the pinned commit's archive (SHA-256 verified before
  unpacking) and unpacks it; nothing is built there. SPIRV-Tools comes from the distribution (`libspirv-tools-dev` on Debian,
  which is **not verified** here, see [Building without Nix](../development/non-nix-build.md)).

## Public dependencies

`Terreate::Graphics` (and Core through it) only; the exported target also carries the link-only SPIRV-Tools requirement. No
other component links the Adapter. `find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsSpirvReflect)` imports Graphics,
Core and SPIRV-Tools and nothing else. The option `TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT` is on by default only when
Graphics is built and sufficient SPIRV-Reflect sources and SPIRV-Tools are found; asking for it without Graphics or without
either is a configure error that names what is missing.

## Ownership, threading, escape hatch

`reflectSpirv` borrows its arguments for the call and returns an owning value. It runs synchronously on the calling thread,
owns no thread, queue or cache, and keeps no global state (each call creates and destroys its own validator context and
backend module; SPIRV-Reflect's only statics are two constant values it reads). Concurrent calls are independent (tested with
eight threads). Neither backend is exposed: no type or handle of either is in any header. An application that needs more of
SPIRV-Reflect (HLSL semantics, resource heaps, block member layouts, interface variables between stages) uses it directly, or reads
the module itself.

## Tests

`adapter.graphics_spirv_reflect` is CPU-only: it links the Adapter alone (no Vulkan device, no file system, no display).
The fixtures are **tiny SPIR-V binaries made once** with `glslangValidator` 16.3.0 (GLSL, `--target-env vulkan1.3`) and
`spirv-as` (SPIRV-Tools v2026.2, SPIR-V assembly for the two-entry-point and the kernel modules), checked with `spirv-val`, and
embedded as `std::array<std::uint32_t, N>` in `tests/spirv_reflect_fixtures.hpp`, each preceded by its exact source text; the
tests need no shader compiler. `tests/tools/make_spirv_reflect_fixtures.py` regenerates the header (it holds the sources).
Fixtures: a compute shader (local size 8x4x2, uniform buffer, read-only and write-only storage buffers, a storage image in a
second set, a push constant block, three specialization constants of three types), a vertex shader (four inputs with
different formats and a gap, a push constant block at offset 16), a fragment shader (combined sampler, uniform buffer,
array of four, sampled image, sampler, texel buffer, input attachment, an unsized array), a compute shader whose workgroup
size and array length are specialization constants, a vertex shader with a `mat4`, a `dvec3` and an array input, a push constant
layout with arrays and matrices, a hand-written module of two entry points with one conflicting binding, and an OpenCL kernel
module. Three more modules are made in the test by changing one operand of a fixture (found by what the instruction is, not by its index; each is still valid SPIR-V): an image type whose Sampled operand is 0 (an unclassifiable descriptor type), a second default for an already declared SpecId (a duplicate constant id) and a vertex input whose Location became a Component (no location). Every extracted field is compared with what that source declares; findings, limits (each at the boundary and one
beyond), moved-from and malformed inputs, determinism, the words and `SpirvBinary` overloads agreeing, eight concurrent threads
and the mutation sweeps described above are covered.

**Not covered:** modules from compilers other than glslang and SPIRV-Tools' assembler (DXC, Slang, ...), ray tracing and mesh
shader stages (no fixture; they are mapped but untested), a feed of the result to a Device (CPU-only, see
[the conversions](shader_reflection.md)), and anything about SPIRV-Reflect's behavior on valid modules beyond the fixtures.
