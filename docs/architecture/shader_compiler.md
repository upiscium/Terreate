# Shader compiler adapter contract and compile diagnostics (#261)

This page fixes the **contract** between Terreate and an application-bound shader compiler: the plain values of a
compile request and result, the structured diagnostics, the include hook and the escape hatch for what the contract
does not model. It is a contract, not a compiler: **`Terreate::Graphics` links no compiler, has no default backend and
needs none.** Precompiled SPIR-V ([SpirvBinary and ShaderModule](shader_module.md)) stays the first-class path, and a
program that never touches `<terreate/graphics/shader_compiler.hpp>` is unaffected by it.

The contract is in `<terreate/graphics/shader_compiler.hpp>` (CPU-only: no Device, no Vulkan call, no file system;
only the shader stage is a Vulkan type, `vk::ShaderStageFlagBits`). It follows the pattern of the SPIR-V reflection work:
a CPU-side result type in Graphics and an optional backend that the application supplies. The first real backend is the
[shaderc Adapter](graphics_shaderc.md) (#521); Graphics itself still ships none, and the
tests carry a fake reference backend that proves the contract can be implemented without any compiler library (see "Tests").

## What the contract covers, and what it does not

| Covered | Not covered (non-goals) |
| --- | --- |
| a request: source bytes, identity, language, stage, entry point, target environment, optimization hint, macros, include hook, backend options, limits, the source-error policy | a compiler in Graphics: backends are optional Adapters ([shaderc](graphics_shaderc.md) is the first; glslang and Slang are not planned here) |
| a result: SPIR-V words, structured diagnostics, backend name and version, applied/ignored options, include provenance | a convenience such as `createShaderModule(device, source)` that hides a compile: **it will not exist** |
| `compileShader`: request validation, the backend call, result validation, diagnostics cap, exception mapping | caching of compiled shaders, hot reload, file watching, a shader library: the application's (#332) |
| forwarding diagnostics to the application's `DiagnosticSinkView` | reading files: includes go through the application's hook only |
| the include hook and its centrally enforced limits | pipeline creation (#243) and reflection: see [Shader module](shader_module.md), [Graphics pipeline](graphics_pipeline.md), [Shader reflection](shader_reflection.md) |

## The values

All text in a request is borrowed for the duration of the call (`std::string_view`, `std::span`); a backend must not
keep a pointer into it. A result and a diagnostic own all their data and may be copied, moved and kept.

* `ShaderCompileRequest`: `source` (bytes; `shaderSourceBytes(std::string_view)` views a string), `name` (the identity of
  the source, never empty), `language` (`ShaderSourceLanguage`: `glsl`, `hlsl`, `slang`, `wgsl`, and `other` with the
  backend's own `language_name`), `stage` (exactly one `vk::ShaderStageFlagBits` bit), `entry_point` (default `main`),
  `target` (`ShaderTargetEnvironment`: `vulkan_minor` 0 to 4 and `spirv_version_word`, the SPIR-V header version word such
  as `0x00010500`, 0 for the backend's default), `optimization` (`none`, `size`, `performance`: a hint), `macros`,
  `include_resolver`, `backend_options`, `limits` and `source_error_policy` (`in_result`, the default, or `as_error`: see
  "Choosing how a source error is returned").
* `ShaderCompileResult`: `succeeded`, `spirv_words`, `diagnostics`, `diagnostics_truncated` and `diagnostics_dropped`,
  `backend` (`ShaderBackendInfo`: name and version text), `options` (what was applied or ignored), `includes`
  (provenance). `spirv()` gives the words as a `SpirvBinary`; `errorCount()` counts error diagnostics.
* `ShaderCompileDiagnostic`: `severity` (`error`, `warning`, `note`), `code` (the backend's stable code, may be empty),
  `message`, `location` (`ShaderSourceLocation`: `source` identity, 1-based `line` and `column`, 0 for unknown, like
  `asset::DecodeLocation`), `raw_text` (the backend's own text, untouched) and `message_includes_location` (true when
  `message` is already the backend's formatted line with the location in it, so a UI that prefixes the location itself does
  not do it twice).
* `ShaderCompilerView`: a small non-owning view of the application's backend, bound with `ShaderCompilerView::bind(backend)`
  where the backend has `Result<ShaderCompileResult> compile(const ShaderCompileRequest &)`. It is the same shape as the
  glTF Adapter's `DracoDecoderView` and `MeshoptDecoderView`: the target is borrowed, must outlive the view and every call,
  binding allocates nothing, and only a non-const object lvalue can be bound. An unbound view is the "no compiler" state.

## Source error versus failure: the rule

This is the decision the contract turns on.

| What went wrong | How it is reported | Why |
| --- | --- | --- |
| the **shader source** is wrong: a syntax or type error, an unknown identifier, a `#include` that cannot be resolved, a missing entry point | a normal `ShaderCompileResult`: `succeeded == false`, one or more `error` diagnostics with locations, no SPIR-V | the application must show the author the message and the line; it is data, not a fault of the program |
| the **request** is malformed (empty source or name, two stage bits, a bad macro name) or over a limit (source size, macro count, include depth or count or bytes, output size) | a `Result` error: `invalid_request` or `limit_exceeded` | a programming or input-size problem; the backend is not even called for the request checks |
| the **backend** does not support the language, stage or target | a `Result` error: `unsupported_language`, `unsupported_stage`, `unsupported_target` | the application chose the wrong backend or settings |
| the **backend or adapter** broke: an exception, an internal failure, an error that is not a `ShaderCompileError` | a `Result` error: `backend_failure` (a foreign error is wrapped, its text kept in the detail); `allocation_failed` for out of memory | not a property of the source |
| the backend returned a result that **breaks the contract** | a `Result` error: `invalid_result` (or `limit_exceeded` for output over `max_output_words`) | the application never sees an inconsistent result |
| no backend is bound | a `Result` error: `no_backend` | |
| the **shader source** is wrong **and the caller chose `as_error`** | a `Result` error: `compile_failed` (detail: the first error with its location and the counts); the full result stays reachable | see below: the choice is the caller's, per request |

`ShaderCompileError` is a named error category (`terreate.graphics.shader_compiler`) like the other adapters'. `succeeded`
is **stated by the backend and never inferred**: `compileShader` rejects a succeeded result that holds an error diagnostic
or no SPIR-V, and a failed result that holds SPIR-V or no error diagnostic, so the two cannot disagree silently. A warning
never fails a compile.

### Choosing how a source error is returned

The rule above is the default, and `ShaderCompileRequest::source_error_policy` lets the **caller** choose the other form per
request (#521), for call sites that want one `if (!result)` for everything that went wrong:

| `source_error_policy` | A source error is | Diagnostics |
| --- | --- | --- |
| `in_result` (default; every earlier behavior) | a `ShaderCompileResult` value, `succeeded == false` | in the result, and forwarded to the sink |
| `as_error` | a `Result` error `ShaderCompileError::compile_failed`, context `compileShader`, **detail** `source:line:column: first error message (N error(s), M warning(s))` (the location parts that are unknown are left out, the message is cut at 512 bytes, dropped diagnostics are counted) | forwarded to the sink **exactly as in the other mode**; the complete result (all diagnostics, include records, option reports, backend, no SPIR-V) is moved into the `ShaderCompileResult *source_error_result` argument of `compileShader` when it is not null |

`terreate::Error` carries a code, a context, a detail and a source location, not a payload, so the structured diagnostics cannot
travel in the error itself; the optional out argument (`compileShader(view, request, sink, &full_result)`) is how the caller
still gets everything, and it is left untouched in every other case (a succeeded compile, any other error, the `in_result`
policy). The policy applies to **every backend** and is implemented in `compileShader`, not in an Adapter: a backend never sees it
and never returns `compile_failed` (one that does is wrapped as `backend_failure`, like any code outside its list), and a direct
`ShaderCompilerView::compile` call is not affected. A succeeded compile, warnings included, is a value in both modes. An unknown
policy value is `invalid_request`.

## The include hook

`ShaderIncludeResolverView` is a view of an application-provided callable, modelled on `asset::ResourceResolverView`
(Graphics does not depend on Asset, so it has its own). It is called as
`Result<ShaderIncludeResolution>(const ShaderIncludeRequest &)`:

* the request carries the `includer` identity (the request `name` for the primary source, else the `identity` the hook
  returned for the including file), the `path` exactly as written, the `kind` (`relative` for `"x"`, `system` for `<x>`),
  the nesting `depth` (1 for an include of the primary source) and `max_bytes`, the rest of the byte budget;
* the answer is the resolved `identity` (a path, a URL or a virtual name; never empty, at most `max_string_bytes`, no control character) and the `bytes`.

**The library never opens a file.** Every include goes through the hook, so the application owns the file system, the
search roots, the virtual file system, an archive or a network fetch. The `path` is untrusted text from the shader source
and is passed on untouched (not normalized, `..` included): the hook decides what it may read.

A backend resolves each directive through a `ShaderIncludeSession` built from the request, so **no backend re-implements the
limits**. Each call: fails with `limit_exceeded` when `max_include_count` includes were already made; `invalid_request`
for depth 0; `limit_exceeded` when the depth exceeds `max_include_depth` (an include cycle ends here, because the backend
passes the including depth plus one); `include_failed` for an empty, over-long or control-character path or an unbound hook;
calls the hook with `max_bytes` set; `include_failed` when the hook fails, throws (any exception) or returns an empty, over-long or control-character
identity; `limit_exceeded` when it returns more than the budget. Every counted call leaves a `ShaderIncludeRecord` (includer,
path, kind, depth, resolved identity, size, outcome) that the backend copies into `ShaderCompileResult::includes` with
`takeRecords()`; that list is the dependency list a hot reload watches.

How a backend reports what the session returned: **`include_failed` is a source error**, an `error` diagnostic with code
`include_failed` located at the directive (a missing include is the shader author's input); **`limit_exceeded` is a `Result`
error** (the application's own budget ended the compile).

## The escape hatch: backend options

Everything the contract does not model goes through `backend_options`, an ordered list of name/value strings forwarded
**untouched** to the backend (duplicates allowed: a repeated `-I`). Graphics never interprets them; their vocabulary is the
backend's own (a glslang client setting, a Slang profile or capability, a shaderc extension flag). The backend's native
objects stay reachable the way Vulkan handles are: through the backend object the application constructed and bound, which it
can keep a reference to and configure natively before binding.

The same rule makes ignoring visible: a backend may ignore the `optimization` hint or any option it does not know, but it
**must say so**. `ShaderCompileResult::options` has an entry named `optimization` (constant `shader_option_optimization`)
and one for every distinct backend option name, each `applied` or `ignored` with an optional note. `compileShader` rejects a
result that omits one (`invalid_result`). A backend does not fail on an unknown option name; it reports it ignored. A value
it cannot parse for an option it knows is likewise **reported `ignored` with a note** (the shaderc Adapter does this): a
backend may return only the codes of the checklist below, and `invalid_request` is not among them (`compileShader` would wrap
it as `backend_failure`). This sentence used to say `invalid_request`; the two statements contradicted each other.

## Limits and their defaults

`ShaderCompileLimits` bounds a hostile input; `compileShader` checks the request limits before the backend runs and the
output limits after.

| Limit | Default | Checked |
| --- | --- | --- |
| `max_source_bytes` | 1 MiB | request: `limit_exceeded` |
| `max_output_words` | 1 Mi words (4 MiB) | result: `limit_exceeded` |
| `max_include_depth` | 16 | session (0 disables includes) |
| `max_include_count` | 256 | session (0 disables includes), repeats counted |
| `max_include_bytes` | 8 MiB | session: the total of all resolved includes |
| `max_macros` | 256 | request: `limit_exceeded`; macro names must be identifiers and unique; names, values, entry point and option text hold no NUL or other control character (a newline in a macro value would inject a directive) |
| `max_backend_options` | 64 | request: `limit_exceeded` |
| `max_string_bytes` | 4096 | request: name, entry point, macro value, option name and value, language name; include path in the session |
| `max_diagnostics` | 256 (at least 1) | result: capped, not rejected |

The diagnostics cap keeps the **errors first** (in order), then fills the rest with the others (in order), and sets
`diagnostics_truncated` and adds to `diagnostics_dropped`, so an error is never lost to a flood of warnings. Other request
rules: `source` is not empty; `name` is not empty and holds no NUL; `language_name` is given exactly for `other`; `stage` is
exactly one bit; `entry_point` is not empty; `vulkan_minor` is 0 to 4 and `spirv_version_word` is 0 or a 1.0 to 1.6
version word. The contract checks ranges only; whether Vulkan 1.1 may use SPIR-V 1.5 is the backend's to decline
(`unsupported_target`). A successful result's words must pass the `SpirvBinary` header check (magic, version, id bound,
whole words); instruction-level validation remains, as in [Shader module](shader_module.md), a separate step (spirv-val,
the driver).

## Diagnostics and #229

`emitShaderCompileDiagnostics(sink, result)` forwards each diagnostic to the application's
[`DiagnosticSinkView`](diagnostics.md) as an owning `DiagnosticEvent`, and `compileShader(view, request, sink)` does it
after validation. **Only when the application passes a bound sink**; the compile result is complete without it.

| `DiagnosticEvent` field | Value |
| --- | --- |
| `severity` | `error` for an error, `warning` for a warning, `info` for a note |
| `categories` | `{"SHADER_COMPILER"}` (producer-supplied, like `PLATFORM` and `VALIDATION`) |
| `source` | the backend name |
| `operation` | `compileShader` |
| `code` | the diagnostic's code with value 0, when it has a code |
| `message` | the diagnostic message |
| `context` | `source:line:column`, leaving out the parts that are unknown (empty without a source) |
| `objects` | one object of type `shader_source` (id and name: the source identity) when the location has a source |

A `Result` error emits **no** event and an event never replaces a `Result`: this is the observational/authoritative split of
[Structured diagnostics](diagnostics.md). `emitShaderCompileDiagnostics` returns the number emitted; an event that cannot be
built (out of memory) is dropped. The sink callback is the application's and runs synchronously on the calling thread.

## Offline versus runtime: the responsibility boundary

| Question | Offline (first-class) | Runtime (optional) |
| --- | --- | --- |
| who compiles | the application's **build pipeline** (`glslc`, `glslangValidator`, `slangc`, ...) producing `.spv` files | the **application**, through a backend it binds |
| what Terreate provides | `SpirvBinary::fromWords/fromBytes`, `createShaderModule`: nothing in this contract is required | `compileShader`, the diagnostics, the include hook |
| what the application needs | the `.spv` bytes (a file it reads, an embedded array, an archive) | a backend object and an include resolver (if the sources include files) |
| Graphics without it | complete and fully usable | unbound `ShaderCompilerView`: `compileShader` fails with `no_backend`; nothing else changes |
| includes | resolved by the offline tool | resolved only through the application's hook |
| diagnostics | the offline tool's own output | structured `ShaderCompileDiagnostic`s, optionally to the `DiagnosticSink` |
| caching | the build system | the application (it keeps the words; Terreate has no shader cache) |
| hot reload | the application re-reads files | the application recompiles, using `includes` as the watch list (#332) |
| GPU work | none until the application creates the module | **none from a compile**: the result is plain data |

Stated as rules: the library **never compiles implicitly**; there is no `createShaderModule(source)` and none will be added;
a compile is a CPU call that needs **no Device** (it can run on a worker thread the application owns, or in a tool, before any
Instance exists); nothing is created on the GPU until the application passes the words to the existing explicit creation.

The lower-level equivalent, step by step (each step is the application's call):

```cpp
#include <terreate/graphics/shader_compiler.hpp>
#include <terreate/graphics/shader_module.hpp>

namespace gfx = terreate::graphics;

MyShaderBackend backend;                          // the application's: shaderc, glslang, Slang, ...
auto compiler = gfx::ShaderCompilerView::bind(backend);

gfx::ShaderCompileRequest request;
request.source = gfx::shaderSourceBytes(glsl_text);
request.name = "lighting.frag";                   // identity for diagnostics; Terreate does not open it
request.stage = vk::ShaderStageFlagBits::eFragment;
request.target = {.vulkan_minor = 3};

auto compiled = gfx::compileShader(compiler, request, diagnostic_sink);   // CPU only; sink is optional
if (!compiled) { /* a Result error: the request, the limits or the backend itself */ }
else if (!compiled->succeeded) { /* a source error: compiled->diagnostics say where */ }
else {
  auto binary = compiled->spirv();                         // header check, independent copy
  auto module = gfx::createShaderModule(device, *binary);  // the only GPU step; explicit, as with .spv files
}
```

Offline, the same last two lines read `SpirvBinary::fromBytes(file_bytes)` instead.

## Threads and ownership

A compile is **synchronous on the calling thread**: the view, `compileShader`, the include hook and the diagnostic sink all
run inside the call, and the library creates no thread, queue or global state (see [Execution model](execution.md) and
[Ownership](ownership.md)). The view adds no locking. Whether one backend object may compile from several threads at once is
the backend's own property and its documentation must say so (a backend with process-global initialization is the
application's to initialize and serialize); the contract only forbids a backend from running work after `compile` returns.
Everything the backend needs from the request is copied or consumed before it returns.

## Writing a backend adapter: the checklist

A backend is a small class (in an Adapter component or in the application) with
`Result<ShaderCompileResult> compile(const ShaderCompileRequest &)`. It must:

1. map `language`, `stage`, `target` (Vulkan minor, SPIR-V version word) and `optimization` to the compiler's own values and
   return `unsupported_language`, `unsupported_stage` or `unsupported_target` for what it cannot do;
2. map `macros` and forward `backend_options` in order, untouched;
3. build a `ShaderIncludeSession` from the request and resolve **every** include through it (never read a file itself, never
   follow a path on its own), pass the including depth plus one, report `include_failed` as an error diagnostic at the directive
   and return `limit_exceeded` as a `Result` error, and copy `takeRecords()` into `includes`;
4. turn the compiler's messages into `ShaderCompileDiagnostic`s: severity, code if any, message, location (parse the
   compiler's `file:line: error: text` form; leave `line` 0 when it cannot), `raw_text`, and set `message_includes_location`
   truthfully; respect `max_diagnostics` or let `compileShader` cap;
5. state `succeeded` itself: SPIR-V words and no error diagnostic, or no words and at least one error diagnostic; a compiler that
   fails without a message gets a synthesized error diagnostic;
6. fill `backend` (name, version) and report `optimization` and every option name as `applied` or `ignored`;
7. check `limits.max_output_words` (or let `compileShader` do it); keep all allocation bounded by the limits;
8. return only `unsupported_language`, `unsupported_stage`, `unsupported_target`, `limit_exceeded`, `backend_failure` or `allocation_failed` (any other error, including `include_failed`, `compile_failed` and foreign codes, is wrapped as `backend_failure`); an includer callback cannot return an error, so the adapter keeps the session's `limit_exceeded` aside, aborts the compile as far as the compiler allows, discards its output and returns the kept error, and not leak an exception it can
   catch (an exception that escapes is mapped to `backend_failure`, and `std::bad_alloc` to `allocation_failed`);
9. be deterministic for equal requests: the same diagnostics in the same order, the same words for the same compiler version;
10. do its own global initialization in its own constructor, **not** inside `compile` behind the application's back, and document
    its thread-safety.

It must not: compile implicitly or on a thread of its own, keep a pointer into the request after returning, open files,
create Vulkan objects or need a Device, add a public header that includes the compiler's headers (the Adapter keeps the
backend private, like the SPIR-V reflection Adapter), or add a dependency to `Terreate::Graphics`.

`validateShaderCompileRequest` and `validateShaderCompileResult` are public so a backend's own tests can use the same checks.

### Backends

The first real backend is **shaderc**, as the optional [shaderc Adapter](graphics_shaderc.md) (#521): its include callback,
optimization levels and target environment map almost one to one onto the contract, it is in nixpkgs with headers and in Debian 13
(`libshaderc-dev`). The other two are the compilers a further Adapter would most plausibly bind; neither is planned.

| Backend | Maps to the contract |
| --- | --- |
| **shaderc** (`libshaderc`): the [shaderc Adapter](graphics_shaderc.md) | `CompileOptions::SetIncluder` takes `GetInclude(requested, type relative/standard, requesting, depth)`: a direct fit for `ShaderIncludeRequest`; `SetOptimizationLevel` zero/size/performance equals `ShaderOptimization`; `SetTargetEnvironment`/`SetTargetSpirv`; macros; GLSL and HLSL; messages as text per compile |
| **glslang** | `TShader` with a `TShader::Includer` (`includeLocal`/`includeSystem`); GLSL and HLSL; one `InitializeProcess()` per process; messages as an info log text |
| **Slang** | an `ISlangFileSystem` for includes (and modules, which `#include` is not); Slang source rather than GLSL, SPIR-V among several targets; diagnostics as a blob; a global session that is not thread-safe |

## Tests

`graphics.shader_compiler` is CPU-only. Its **fake reference backend** exists only in the test (it is not installed and is
not a component): it reads a trivial line format, emits a fixed offline-compiled SPIR-V module for `emit`, emits error,
warning and note diagnostics with locations, resolves `#include` through a `ShaderIncludeSession`, reports applied and
ignored options, and can throw, fail or return deliberately broken results. The test covers request validation and every
limit, the source error versus backend failure distinction, include resolution through the hook (relative and system,
nesting, failures, a throwing hook, an empty identity, cycles and self-include ended by the depth limit, the count and byte
limits, provenance records), options forwarding in order and the ignored-option reports, diagnostics forwarding to a sink
(severity mapping, code, context, owning events, no events without a sink or for a `Result` error), the diagnostics cap
with errors kept, exception mapping, each kind of contract-breaking result, hostile inputs (binary garbage, NUL bytes, a very
long line, 1000 includes, a deep chain, a `../` path reaching the hook untouched), determinism, and that the produced words
pass the `SpirvBinary` check. `graphics.shader_compiler.gpu` passes the words of a compile to the existing
`createShaderModule` on every usable device. The installed-package smoke test includes the header and calls the contract with
no compiler bound, and the source-error policy (the `as_error` form, the out argument, an unknown policy value, a backend that returns `compile_failed`) is covered here with the fake backend and, with a real compiler, by `adapter.graphics_shaderc`.

**Known gaps:** `compileShader` maps `bad_alloc` and other exceptions raised while validating to `allocation_failed` or `backend_failure`, but no test injects an allocation failure; a diagnostic's own text size is not bounded by `max_string_bytes` (only the count is capped); the SPIR-V version of a result is not compared with the requested one; `ShaderIncludeSession` is not thread-safe.

**Not covered here:** any real compiler (none is linked into Graphics; the shaderc Adapter's page lists what it covers); concurrent use of a backend; the interaction with a real file system
(the tests use an in-memory resolver).
