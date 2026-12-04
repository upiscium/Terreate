# shaderc Adapter: compiling GLSL and HLSL to SPIR-V behind the compiler contract (#521)

`Terreate::AdapterGraphicsShaderc` is the **first real backend** of the
[shader compiler adapter contract](shader_compiler.md) (#261). It compiles GLSL and HLSL source text to SPIR-V with
[shaderc](https://github.com/google/shaderc) on the calling thread, and it is bound by the application through the
contract's `ShaderCompilerView`. It is an **optional, separate component**: Graphics does not link it, call it or need it
(precompiled SPIR-V stays the first-class path), and nothing is compiled implicitly. shaderc is a **private** backend: no public
header includes a shaderc header, and the Adapter depends on `Terreate::Graphics` (and Core through it) only.

```cpp
#include <terreate/adapter/graphics_shaderc/compiler.hpp>
#include <terreate/graphics/shader_module.hpp>

namespace gfx = terreate::graphics;
terreate::adapter::graphics_shaderc::ShadercCompiler shaderc_compiler;   // initializes shaderc once, here
auto compiler = gfx::ShaderCompilerView::bind(shaderc_compiler);         // borrowed: keep the object alive

gfx::ShaderCompileRequest request;
request.source = gfx::shaderSourceBytes(glsl_text);
request.name = "lighting.frag";
request.stage = vk::ShaderStageFlagBits::eFragment;
request.target = {.vulkan_minor = 3};
request.include_resolver = gfx::ShaderIncludeResolverView::bind(my_resolver);   // the only way includes are read

auto compiled = gfx::compileShader(compiler, request, diagnostic_sink);          // CPU only, no Device
if (compiled && compiled->succeeded) {
  auto module = gfx::createShaderModule(device, *compiled->spirv());              // the only GPU step
}
```

`ShadercCompiler` is move-only; the constructor takes `ShadercCompilerOptions` (only the longest text one diagnostic keeps, 8 KiB
by default: everything about a compile comes from the request, never from the constructor). `valid()` is false when shaderc
could not be initialized (out of memory) or after a move; `compile` then fails with `backend_failure`.

## How the request is mapped

| Request | shaderc | What else holds |
| --- | --- | --- |
| `language` `glsl` / `hlsl` | `SetSourceLanguage` | `slang`, `wgsl` and `other` are `unsupported_language`, the language named in the detail |
| `stage` | `shaderc_shader_kind`: vertex, tessellation control and evaluation, geometry, fragment, compute, task and mesh (EXT), ray generation, any hit, closest hit, miss, intersection, callable | any other stage (for example `eSubpassShadingHUAWEI`) is `unsupported_stage`, the stage named |
| `entry_point` | the entry point name argument | HLSL honors any name. **GLSL's entry point is always `main`**: shaderc ignores the name and emits `main` (measured), so a GLSL request for another name is a source error, `entry_point_not_found`, saying so. A name that is not in the module is a source error for HLSL too: shaderc compiles it into a module with an empty function and prints only a warning ("Entry point not found"), which the Adapter promotes to the error the contract names |
| `target.vulkan_minor` 0 to 4 | `shaderc_env_version_vulkan_1_0` to `_1_4` | |
| `target.spirv_version_word` | `SetTargetSpirv` (1.0 to 1.6); 0 leaves shaderc's default for the Vulkan version (1.0 for Vulkan 1.0, 1.3, 1.5, 1.6, 1.6) | a version **above what the core of that Vulkan version accepts** (Vulkan 1.0: 1.0, 1.1: 1.3, 1.2: 1.5, 1.3 and 1.4: 1.6) is `unsupported_target`, naming both versions: shaderc itself accepts every combination (measured), and a newer module needs an extension (for example `VK_KHR_spirv_1_4`) that the contract's target cannot express. A version above what the linked library can produce (`shaderc_get_spv_version`) is `unsupported_target` too |
| `optimization` | `shaderc_optimization_level_zero`, `_size`, `_performance` | always reported `applied` |
| `macros` | `AddMacroDefinition` | a macro without a value and one with an empty value both define the name as empty text (shaderc's rule: `-DNAME` is not `-DNAME=1` here) |
| `include_resolver` | an `IncluderInterface` that calls the contract's `ShaderIncludeSession` | below |
| `backend_options` | the table below | |
| `limits` | `max_source_bytes`, macros, option and string limits: `compileShader` checks them before the backend runs (a direct `compile` call checks them too). `max_output_words` is checked on shaderc's output before it is copied. `max_diagnostics` caps the parsed diagnostics | |
| result `backend` | name `shaderc`, version text `spirv 1.6 revision 1` | shaderc has **no run-time version call** (and Debian's `shaderc.pc` says 2023.8.1 for the 2025.2 package), so the version is what `shaderc_get_spv_version` reports: the SPIR-V version and revision the linked library produces |

### The include hook

Every `#include` goes through `ShaderIncludeSession` (so the depth, count and byte limits and the include record apply, and the
library never opens a file). shaderc calls the includer with the requested path, the kind (relative for `"x"`, system for
`<x>`), the requesting source and the depth; the Adapter passes them on unchanged and answers with the identity and the bytes
the application's resolver returned (shaderc then uses the identity as the `source` of diagnostics inside that include and as the
`includer` of the includes in it).

* **A missing or failing include** (`include_failed`) is answered with shaderc's include-error convention (an empty name and the
  reason as the content): it surfaces as an `error` diagnostic located at the directive (`main.vert:3`), with the code
  `include_failed`, as the contract requires. The compile is a source error, not a `Result` error.
* **A quoted include is tried twice.** `#include "x"` makes shaderc ask for the relative include and, when that fails, for the
  system include of the same path (measured with shaderc 2026.1 and 2025.2). A missing quoted include therefore leaves two
  failed include records and counts twice against `max_include_count`; the application's resolver sees both requests.
* **A limit** (`limit_exceeded`: depth, count, bytes, or `allocation_failed`) cannot be returned through an includer callback.
  The Adapter keeps the first such error aside, answers it and every later include request with a failure (the resolver is not
  called again), lets shaderc finish, **discards its output and returns the kept error** as the `Result` error. A cycle
  (`a.glsl` includes itself) ends at `max_include_depth` this way, the hook having been called at most depth plus the fallback
  retries times.
* An exception in the application's resolver is turned into `include_failed` by the session; the includer itself catches
  every exception (nothing is thrown through shaderc's C interface).

### Backend options (the documented subset)

`backend_options` are forwarded in order. The recognized names are shaderc's own vocabulary; **each takes a boolean value**: empty
(a flag), `1`, `true`, `on`, `yes`, or `0`, `false`, `off`, `no`. Every distinct option name of the request is reported once in
`ShaderCompileResult::options`: `applied`, or `ignored` with a note. A later occurrence of a name overrides an earlier one.

| Name | shaderc call |
| --- | --- |
| `generate-debug-info` | `SetGenerateDebugInfo` |
| `warnings-as-errors` | `SetWarningsAsErrors` |
| `suppress-warnings` | `SetSuppressWarnings` (shaderc: it overrides `warnings-as-errors`) |
| `auto-bind-uniforms` | `SetAutoBindUniforms` |
| `auto-map-locations` | `SetAutoMapLocations` |
| `auto-combined-image-sampler` | `SetAutoSampledTextures` |
| `invert-y` | `SetInvertY` |
| `nan-clamp` | `SetNanClamp` |
| `preserve-bindings` | `SetPreserveBindings` |
| `vulkan-rules-relaxed` | `SetVulkanRulesRelaxed` |
| `hlsl-io-mapping`, `hlsl-offsets`, `hlsl-16bit-types`, `hlsl-functionality1` | `SetHlslIoMapping`, `SetHlslOffsets`, `SetHlsl16BitTypes`, `SetHlslFunctionality1` |

**Not silent:** a name that is not in the table (a glslc flag such as `-O`, or a typo) is reported `ignored` ("not a shaderc option
this Adapter knows"), and a known name whose value is not a boolean is reported `ignored` with the value quoted in the note; neither
changes the compile and neither fails it. (The contract page says that a value a backend cannot parse is `invalid_request`; a
backend may only return the codes of its checklist, so this Adapter reports it ignored instead. See "The escape hatch" in
[the compiler contract](shader_compiler.md).) `ShadercCompiler::supportedBackendOptions()` lists the names. shaderc's native
settings that the table does not offer (resource limits, binding bases, register mapping, forced version and profile) are not
reachable: that is the documented subset, not a promise of more.

## Diagnostics: parsing shaderc's messages

shaderc returns the diagnostics of a compile as one text, in glslang's messages in shaderc's form. `parseShadercMessages`
(public in `<terreate/adapter/graphics_shaderc/messages.hpp>`: pure text work, no shaderc needed) turns it into
`ShaderCompileDiagnostic`s. What the real compiler prints (measured) and what the parser reads:

| Form | Becomes |
| --- | --- |
| `main.vert:2: error: '' :  syntax error, unexpected SEMICOLON` | `error`, `source` `main.vert`, `line` 2, `column` 0 |
| `main.vert:3:7: warning: ...` (a column, which glslang itself does not print) | `warning`, `line` 3, `column` 7 |
| `main.vert: error: Linking vertex stage: Missing entry point` | `error`, `source` set, `line` 0 |
| `error: text`, `warning: text`, `NOTE: text` (no location), also `fatal error`, `internal error`, `info`, `remark` in any case | the severity, no source |
| `2 errors generated.` | dropped (shaderc's own count; the API gives the counts, not the message) |
| a line that is none of these (`main.vert: GL_EXT_debug_printf`, the list that follows "required extension not requested") | appended to the previous diagnostic's `message` after a newline; with none before it, a `note` |

`raw_text` is the diagnostic's own lines exactly as shaderc wrote them, `message` the text after the severity,
`message_includes_location` is false. **`column` is 0 (unknown) for every message of the real compiler**: shaderc and glslang
print a file and a line, not a column; the contract's column field is filled only when a message carries one. `code` is empty
except for `include_failed` (an error diagnostic whose message holds the text the includer answered) and `entry_point_not_found`
(the Adapter's own): glslang prints no stable code, and the `'token' :` that follows the severity is part of the message, not a
code. A source name may contain colons and spaces: the primary name and the identity of every resolved include are tried first
(longest first), and for any other name the leftmost `: <severity>:` splits the line.

shaderc's status decides success. When it says success, a line that parses as an `error` is demoted to a `warning` (a result may not
be both); when it says a compile error and no line parsed as an error, one error diagnostic is made from the message text (or from
a fixed sentence when there is none). Any other status (`internal_error`, `validation_error`, `transformation_error`,
`configuration_error`, ...) is `backend_failure` with the first 512 bytes of shaderc's message; `invalid_stage` is
`unsupported_stage`.

**Bounded:** one pass over the text, linear in its size. At most `limits.max_diagnostics` diagnostics are returned (every
error is kept first, the rest of the room goes to the others, in text order; the rest is counted in `diagnostics_dropped`), and
the `message` and `raw_text` of each are cut at 8 KiB with a trailing `...`. Memory is bounded by the cap (only `cap` errors and `cap`
others are ever stored; later ones are only counted). The tests parse 200 000 error lines, a megabyte of colons, 300 000 bytes of
binary garbage and NUL bytes.

## Supply, version and minimum

shaderc publishes **no CMake package** (checked on nixpkgs 2026.1 and on Debian 13 `libshaderc-dev` 2025.2-1: headers, `shaderc.pc`,
`libshaderc_shared.so` (nixpkgs) or `libshaderc.so` and the static `libshaderc_combined.a` (Debian)). It is therefore found by
files, as cgltf and stb are, and linked as an **imported shared-library target**:

| Where | How |
| --- | --- |
| the Nix devShell | `SHADERC_DIR` (set by `flake.nix`) names a merged tree of the `dev` and `lib` outputs of `shaderc` (nixpkgs splits them): `include/shaderc/shaderc.hpp` and `lib/libshaderc_shared.so` |
| Debian 13 | `apt install libshaderc-dev`; nothing to set: the standard search finds `/usr/include/shaderc/shaderc.hpp` and `/usr/lib/x86_64-linux-gnu/libshaderc.so` |
| anywhere else | `-DTERREATE_SHADERC_DIR=<root>` (or `export SHADERC_DIR=<root>`): the root of an installation with `include/shaderc/shaderc.hpp` and the library below `lib`, `lib64` or `lib/<multiarch>`; or `CMAKE_PREFIX_PATH` |

The order is the cache variable `TERREATE_SHADERC_DIR`, the environment variable `SHADERC_DIR`, then the standard search; the first
that is set decides, and a set but unusable value is an error when the Adapter is asked for, never a fall-through. Only the
**shared** library is accepted (a `libshaderc.a` needs `libshaderc_util.a`; a static archive of that name is treated as not found). The
option `TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC` is **on by default only when Graphics is on and a sufficient shaderc was found**;
asking for it without either is a configure error naming what is missing, never a silent change. The installed package finds
shaderc again for this component only (the library is linked privately, which a static Adapter exports as a link-only
requirement), by the same rules (`TERREATE_SHADERC_DIR`, `SHADERC_DIR`, the standard search); it records no path of the build.

**The minimum is shaderc 2025.2**, the oldest release the Adapter was built and tested with (Debian 13), and the newest tested is
2026.1 (nixpkgs); both pass the whole test. shaderc has no version macro in its headers and no run-time version, so the minimum
is enforced as an **API proxy** like SPIRV-Tools': the headers must declare `shaderc_env_version_vulkan_1_4`,
`shaderc_spirv_version_1_6`, `shaderc_mesh_shader`, `shaderc_callable_shader`, `shaderc_compile_options_set_nan_clamp`,
`shaderc_compile_options_set_vulkan_rules_relaxed`, `shaderc_compile_options_set_include_callbacks`, `shaderc_get_spv_version` and
`IncluderInterface`, otherwise CMake refuses with a message naming the missing names (and the installed package refuses the same
way). What the proxy does **not** establish: a release between the Vulkan 1.4 environment and 2025.2, or any release older than
that, was not tested; the proxy keeps out the releases without Vulkan 1.4 and nothing says more. The headers of the two tested
releases differ in one function (`shaderc_compile_options_set_max_id_bound`, 2026.1), which the Adapter does not use.

## Threads and ownership

A compile is synchronous on the calling thread and creates no thread. **One `ShadercCompiler` may compile from several threads
at once**: shaderc documents it in `shaderc.h` for `shaderc_compile_into_spv` ("May be safely called from multiple threads
without explicit synchronization") and for the compiler handle (concurrent calls on the same object need no synchronization unless
they take a non-const argument), the Adapter's `compile` is `const`, and each call has its own `shaderc::CompileOptions`,
includer, `ShaderIncludeSession` and result. The test compiles from four threads on one object. What is not synchronized: the
application's include resolver and diagnostic sink (one compile calls them from its own thread only), and moving or destroying the
object while a compile runs. shaderc's global initialization (glslang's process initialization) happens in the constructor,
not in `compile`, as the contract's checklist asks; shaderc reference-counts it. The object keeps no pointer into a request
after `compile` returns.

## Errors

A source error is a result (`succeeded == false`) unless the request chose `ShaderSourceErrorPolicy::as_error`, which
`compileShader` applies for every backend (see [the compiler contract](shader_compiler.md)). The Adapter's own `Result` errors
are exactly the contract's whitelist: `unsupported_language`, `unsupported_stage`, `unsupported_target`, `limit_exceeded`,
`backend_failure` and `allocation_failed`. An exception is caught inside `compile`.

## Hostile input: what is bounded when

| Input | Bounded by | When |
| --- | --- | --- |
| source size, names, macros, option count and text | the contract's request limits | before the backend runs (`compileShader`) or at the start of a direct `compile` |
| include depth, count, bytes | `ShaderIncludeSession` | on every include request |
| SPIR-V size | `limits.max_output_words`, on shaderc's output | before it is copied |
| diagnostic count and text | `limits.max_diagnostics`, `max_diagnostic_text_bytes` | while parsing |
| shaderc's own time and memory for a hostile source | **not bounded by the Adapter** | shaderc runs in the process; the tests compile a 400 KB line, NUL bytes, control characters, 100 KB of binary garbage and 500 nested parentheses without a crash, but a compiler can still be given a source that takes long |

## Tests

`adapter.graphics_shaderc` compiles real sources: a compute shader (storage buffer, push constant, specialization constant,
local size), a vertex shader (inputs, a uniform block), a fragment shader (a combined image sampler), HLSL pixel and vertex shaders
with custom entry points, geometry, tessellation, mesh, task and all six ray tracing stages. Every success result's words are
checked against the SPIR-V header and the requested version and, when the SPIR-V reflection Adapter is built, **reflected**:
the entry point, stage, local size, descriptor bindings and types, push constant range, specialization constant with its default,
vertex input formats and a macro's value are compared with what the source declares. Also covered: includes (relative, system, nested,
located errors in an include, missing, no resolver, a throwing resolver, a hostile path), include cycles and the depth, count and
byte limits, macros (and a newline in a value rejected by the contract), syntax errors and several errors with their lines (both
policies, the sink, the out result), warnings with `warnings-as-errors` and `suppress-warnings`, every option name and the ignored
reports, unsupported languages, stages and targets, every accepted target's SPIR-V version, the three optimization levels
(smaller output), the output and diagnostics limits, hostile sources, determinism (same words, same diagnostics), a moved-from
object, a direct call, four threads on one object, and the message parser alone (every form above, overflowing numbers, the cap,
the text cut, hostile text). `adapter.graphics_shaderc.gpu` creates a `ShaderModule` from four compile results on every usable
device with the validation layer on. The component matrix and the installed-package smoke test cover the component (default,
explicit, without Graphics, without shaderc, a fake too old shaderc, a static-only library, isolation from every other component) and
the installed header's use of the new policy.

**Not covered:** shaderc releases other than 2025.2 and 2026.1; Windows and macOS; the Vulkan 1.0 to 1.2 targets beyond
compiling (the produced modules are not run on a device of that version); the extension-enabled SPIR-V versions the target cannot
express; HLSL features beyond the pixel and vertex shaders above; the process-wide time and memory of a hostile compile.
