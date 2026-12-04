// #521: the shaderc shader compiler Adapter, the first real backend of the #261 contract. Real GLSL
// and HLSL sources are compiled through compileShader; the words are checked as SPIR-V (the
// SpirvBinary header check, and, when the reflection Adapter is built, the reflection of what the
// source declares), and the `gpu` mode creates a ShaderModule from compile results on every usable
// device. The default mode needs no Vulkan device, no file system and no display: includes come
// from an in-memory resolver.
#include <terreate/adapter/graphics_shaderc/compiler.hpp>
#include <terreate/adapter/graphics_shaderc/messages.hpp>
#include <terreate/core/diagnostics.hpp>
#include <terreate/graphics/shader_compiler.hpp>
#include <terreate/graphics/shader_module.hpp>

#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>
#endif

#include "gpu_device_loop.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::graphics;
namespace shaderc_adapter = terreate::adapter::graphics_shaderc;
using shaderc_adapter::ShadercCompiler;

const char *test_name = "adapter.graphics_shaderc";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

// --- The contract's shape ---------------------------------------------------------------------
static_assert(std::is_same_v<decltype(ShaderCompilerView::bind(std::declval<ShadercCompiler &>())),
                             ShaderCompilerView>);
static_assert(!std::is_copy_constructible_v<ShadercCompiler>);
static_assert(std::is_nothrow_move_constructible_v<ShadercCompiler>);

bool contains(std::string_view text, std::string_view needle) {
  return text.find(needle) != std::string_view::npos;
}

template <class Value>
bool failedWith(const terreate::Result<Value> &result, ShaderCompileError error,
                const char *message) {
  if (!check(!result.has_value(), message))
    return false;
  const bool same = result.error().code() == make_error_code(error);
  if (!same)
    std::fprintf(stderr, "%s: expected %s, got %s: %s (%s)\n", test_name,
                 make_error_code(error).message().c_str(), result.error().code().message().c_str(),
                 result.error().detail().c_str(), message);
  return check(same, message);
}

// --- Sources ------------------------------------------------------------------------------------
constexpr std::string_view compute_source = R"(#version 450
layout(local_size_x = 8, local_size_y = 4, local_size_z = 2) in;
layout(constant_id = 0) const uint kScale = 4u;
layout(push_constant) uniform Push { uint offset; float scale; } push;
layout(std430, set = 0, binding = 1) buffer Data { uint values[]; } data;
void main() {
  uint index = gl_GlobalInvocationID.x + push.offset;
  data.values[index] = uint(float(kScale) * push.scale);
}
)";

constexpr std::string_view vertex_source = R"(#version 450
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUv;
layout(set = 0, binding = 0) uniform Camera { mat4 viewProjection; } camera;
layout(location = 0) out vec2 outUv;
void main() {
  outUv = inUv;
  gl_Position = camera.viewProjection * vec4(inPosition, 1.0);
}
)";

constexpr std::string_view fragment_source = R"(#version 450
layout(location = 0) in vec2 inUv;
layout(set = 0, binding = 1) uniform sampler2D albedo;
layout(location = 0) out vec4 outColor;
void main() { outColor = texture(albedo, inUv); }
)";

constexpr std::string_view hlsl_fragment_source = R"([[vk::binding(1, 0)]] Texture2D albedo;
[[vk::binding(2, 0)]] SamplerState linearSampler;
float4 PSMain(float2 uv : TEXCOORD0) : SV_Target { return albedo.Sample(linearSampler, uv); }
)";

constexpr std::string_view hlsl_vertex_source =
    R"(float4 VSMain(float3 position : POSITION) : SV_Position {
  return float4(position, 1.0);
}
)";

constexpr std::string_view simple_vertex = R"(#version 450
void main() { gl_Position = vec4(0.0); }
)";

ShaderCompileRequest requestFor(std::string_view text, vk::ShaderStageFlagBits stage,
                                std::string_view name) {
  ShaderCompileRequest request;
  request.source = shaderSourceBytes(text);
  request.name = name;
  request.stage = stage;
  request.target = {.vulkan_minor = 3, .spirv_version_word = 0};
  return request;
}

ShaderCompileRequest vertexRequest(std::string_view text = simple_vertex) {
  return requestFor(text, vk::ShaderStageFlagBits::eVertex, "shader.vert");
}

// --- An application-owned include resolver over a map (no files) -----------------------------
struct MemoryIncludes {
  std::map<std::string, std::string, std::less<>> files{};
  std::size_t calls = 0;
  std::vector<ShaderIncludeRequest> requests{};
  std::vector<std::string> paths{};
  std::vector<std::string> includers{};

  terreate::Result<ShaderIncludeResolution> operator()(const ShaderIncludeRequest &request) {
    ++calls;
    requests.push_back(request);
    paths.emplace_back(request.path);
    includers.emplace_back(request.includer);
    const std::string key{request.path};
    if (key == "throws")
      throw std::runtime_error("resolver exploded");
    const auto found = files.find(key);
    if (found == files.end())
      return std::unexpected(
          terreate::Error{std::make_error_code(std::errc::no_such_file_or_directory),
                          "MemoryIncludes", "no such include: " + key});
    ShaderIncludeResolution resolution;
    resolution.identity = "mem:" + key;
    const auto &text = found->second;
    resolution.bytes.resize(text.size());
    std::memcpy(resolution.bytes.data(), text.data(), text.size());
    return resolution;
  }
};

struct RecordingSink {
  std::vector<terreate::DiagnosticEvent> events{};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    try {
      events.push_back(event);
    } catch (const std::exception &) {
      return;
    }
  }
};

// --- SPIR-V checks ------------------------------------------------------------------------------
/// The words are a SPIR-V binary (header check) of the version asked for, and, when the reflection
/// Adapter is built, a valid module (its validator gate runs first). Without it only the header and
/// the version are checked here; the ShaderModule of the gpu mode is the other check.
bool checkSpirv(const ShaderCompileResult &result, std::uint32_t expected_version_word,
                const char *what) {
  const auto binary = result.spirv();
  if (!check(binary.has_value(), what))
    return false;
  const bool version =
      expected_version_word == 0U || binary->versionWord() == expected_version_word;
  if (!version)
    std::fprintf(stderr, "%s: %s: version word 0x%08x\n", test_name, what, binary->versionWord());
  return check(version, what);
}

#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
namespace reflect = terreate::adapter::graphics_spirv_reflect;

std::optional<ShaderReflection> reflectionOf(const ShaderCompileResult &result, const char *what) {
  auto reflection = reflect::reflectSpirv(std::span<const std::uint32_t>{result.spirv_words});
  if (!reflection) {
    std::fprintf(stderr, "%s: %s: reflection: %s (%s)\n", test_name, what,
                 reflection.error().code().message().c_str(), reflection.error().detail().c_str());
    check(false, what);
    return std::nullopt;
  }
  return std::move(*reflection);
}
#endif

ShaderCompileResult compiled(ShadercCompiler &compiler, const ShaderCompileRequest &request,
                             const char *what) {
  auto result = compileShader(ShaderCompilerView::bind(compiler), request);
  if (!result) {
    std::fprintf(stderr, "%s: %s: compile error %s (%s)\n", test_name, what,
                 result.error().code().message().c_str(), result.error().detail().c_str());
    check(false, what);
    return {};
  }
  if (!result->succeeded) {
    for (const auto &diagnostic : result->diagnostics)
      std::fprintf(stderr, "%s: %s: %s\n", test_name, what, diagnostic.raw_text.c_str());
    check(false, what);
  }
  return std::move(*result);
}

const ShaderOptionReport *reportOf(const ShaderCompileResult &result, std::string_view name) {
  const auto found = std::ranges::find_if(
      result.options, [&](const ShaderOptionReport &report) { return report.name == name; });
  return found == result.options.end() ? nullptr : &*found;
}

// --- Cases --------------------------------------------------------------------------------------
void identity() {
  const auto info = ShadercCompiler::backendInfo();
  check(info.name == "shaderc" && contains(info.version, "spirv 1."), "backend name and version");
  ShadercCompiler compiler;
  check(compiler.valid(), "shaderc initializes");
  auto result = compiled(compiler, vertexRequest(), "identity compile");
  check(result.backend.name == "shaderc" && result.backend.version == info.version,
        "the result carries the backend");
  const auto options = ShadercCompiler::supportedBackendOptions();
  check(options.size() == 14 && std::ranges::find(options, "invert-y") != options.end(),
        "the supported option names are listed");
  const auto *optimization = reportOf(result, shader_option_optimization);
  check(optimization != nullptr && optimization->status == ShaderOptionStatus::applied,
        "the optimization hint is reported applied");
}

void computeShader() {
  ShadercCompiler compiler;
  const auto request = requestFor(compute_source, vk::ShaderStageFlagBits::eCompute, "data.comp");
  const auto result = compiled(compiler, request, "compute");
  check(result.succeeded && result.diagnostics.empty() && !result.spirv_words.empty(),
        "a compute shader compiles");
  checkSpirv(result, 0x00010600U, "compute: SPIR-V 1.6 by default for Vulkan 1.3");
#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
  const auto reflection = reflectionOf(result, "compute reflection");
  if (reflection && check(reflection->entry_points.size() == 1, "compute: one entry point")) {
    const auto &entry = reflection->entry_points[0];
    check(entry.name == "main" && entry.stage == vk::ShaderStageFlagBits::eCompute,
          "compute: entry point and stage");
    check(entry.local_size == std::array<std::uint32_t, 3>{8, 4, 2}, "compute: the local size");
    check(entry.descriptor_bindings.size() == 1 && entry.descriptor_bindings[0].set == 0 &&
              entry.descriptor_bindings[0].binding == 1 &&
              entry.descriptor_bindings[0].descriptor_type == vk::DescriptorType::eStorageBuffer,
          "compute: the storage buffer binding");
    check(entry.push_constant_ranges.size() == 1 && entry.push_constant_ranges[0].offset == 0 &&
              entry.push_constant_ranges[0].size == 8,
          "compute: the push constant range");
  }
  if (reflection && check(reflection->specialization_constants.size() == 1,
                          "compute: one specialization constant")) {
    const auto &constant = reflection->specialization_constants[0];
    check(constant.constant_id == 0 && constant.kind == ReflectedScalarKind::unsigned_integer &&
              constant.default_value_bits == 4,
          "compute: the specialization constant and its default");
  }
#endif
}

void vertexAndFragment() {
  ShadercCompiler compiler;
  const auto vertex = compiled(compiler, vertexRequest(vertex_source), "vertex");
  check(vertex.succeeded, "a vertex shader compiles");
  checkSpirv(vertex, 0, "vertex SPIR-V");
  const auto fragment = compiled(
      compiler, requestFor(fragment_source, vk::ShaderStageFlagBits::eFragment, "shader.frag"),
      "fragment");
  check(fragment.succeeded, "a fragment shader compiles");
  checkSpirv(fragment, 0, "fragment SPIR-V");
#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
  const auto vertex_reflection = reflectionOf(vertex, "vertex reflection");
  if (vertex_reflection &&
      check(vertex_reflection->entry_points.size() == 1, "vertex: one entry")) {
    const auto &entry = vertex_reflection->entry_points[0];
    check(entry.stage == vk::ShaderStageFlagBits::eVertex && entry.name == "main",
          "vertex: entry point and stage");
    check(entry.vertex_inputs.size() == 2 && entry.vertex_inputs[0].location == 0 &&
              entry.vertex_inputs[0].format == vk::Format::eR32G32B32Sfloat &&
              entry.vertex_inputs[1].location == 1 &&
              entry.vertex_inputs[1].format == vk::Format::eR32G32Sfloat,
          "vertex: the inputs");
    check(entry.descriptor_bindings.size() == 1 && entry.descriptor_bindings[0].binding == 0 &&
              entry.descriptor_bindings[0].descriptor_type == vk::DescriptorType::eUniformBuffer,
          "vertex: the uniform block");
  }
  const auto fragment_reflection = reflectionOf(fragment, "fragment reflection");
  if (fragment_reflection &&
      check(fragment_reflection->entry_points.size() == 1, "fragment: one entry")) {
    const auto &entry = fragment_reflection->entry_points[0];
    check(entry.stage == vk::ShaderStageFlagBits::eFragment, "fragment: stage");
    check(entry.descriptor_bindings.size() == 1 && entry.descriptor_bindings[0].set == 0 &&
              entry.descriptor_bindings[0].binding == 1 &&
              entry.descriptor_bindings[0].descriptor_type ==
                  vk::DescriptorType::eCombinedImageSampler,
          "fragment: the combined image sampler");
  }
#endif
}

void hlsl() {
  ShadercCompiler compiler;
  auto request =
      requestFor(hlsl_fragment_source, vk::ShaderStageFlagBits::eFragment, "shader.hlsl");
  request.language = ShaderSourceLanguage::hlsl;
  request.entry_point = "PSMain";
  const auto fragment = compiled(compiler, request, "hlsl fragment");
  check(fragment.succeeded, "an HLSL pixel shader compiles");
  checkSpirv(fragment, 0, "hlsl fragment SPIR-V");
  auto vertex_request =
      requestFor(hlsl_vertex_source, vk::ShaderStageFlagBits::eVertex, "shader.vs.hlsl");
  vertex_request.language = ShaderSourceLanguage::hlsl;
  vertex_request.entry_point = "VSMain";
  const auto vertex = compiled(compiler, vertex_request, "hlsl vertex");
  check(vertex.succeeded, "an HLSL vertex shader compiles");
#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
  const auto reflection = reflectionOf(fragment, "hlsl reflection");
  if (reflection && check(reflection->entry_points.size() == 1, "hlsl: one entry point")) {
    const auto &entry = reflection->entry_points[0];
    check(entry.name == "PSMain" && entry.stage == vk::ShaderStageFlagBits::eFragment,
          "hlsl: the entry point is named as requested");
    check(entry.descriptor_bindings.size() == 2, "hlsl: the texture and the sampler");
  }
#endif

  // The entry point must exist in the module: shaderc compiles HLSL with a wrong name into a module
  // without it (a warning), the Adapter turns that into the source error the contract names.
  request.entry_point = "NoSuchEntry";
  auto missing = compileShader(ShaderCompilerView::bind(compiler), request);
  if (check(missing.has_value(), "a missing HLSL entry point is a Result value") && missing) {
    check(!missing->succeeded && missing->spirv_words.empty() && missing->errorCount() == 1,
          "a missing HLSL entry point is a source error");
    check(std::ranges::any_of(missing->diagnostics,
                              [](const ShaderCompileDiagnostic &d) {
                                return d.code == "entry_point_not_found" &&
                                       contains(d.message, "NoSuchEntry");
                              }),
          "the diagnostic names the entry point");
  }
  // A GLSL shader's entry point is always main: shaderc ignores the name, so another name is a
  // missing entry point, said so.
  auto glsl_request = vertexRequest();
  glsl_request.entry_point = "customName";
  auto glsl = compileShader(ShaderCompilerView::bind(compiler), glsl_request);
  if (check(glsl.has_value(), "a GLSL entry point other than main is a Result value") && glsl) {
    check(!glsl->succeeded && glsl->errorCount() == 1, "it is a source error");
    check(!glsl->diagnostics.empty() && contains(glsl->diagnostics.back().message, "always 'main'"),
          "the message explains it");
  }
}

void otherStages() {
  ShadercCompiler compiler;
  struct Case {
    vk::ShaderStageFlagBits stage;
    std::string_view name;
    std::string_view source;
  };
  const std::array<Case, 11> cases{{
      {vk::ShaderStageFlagBits::eGeometry, "g.geom",
       "#version 450\nlayout(points) in;\nlayout(points, max_vertices=1) out;\n"
       "void main() { gl_Position = vec4(0.0); EmitVertex(); }\n"},
      {vk::ShaderStageFlagBits::eTessellationControl, "t.tesc",
       "#version 450\nlayout(vertices = 3) out;\nvoid main() {}\n"},
      {vk::ShaderStageFlagBits::eTessellationEvaluation, "t.tese",
       "#version 450\nlayout(triangles) in;\nvoid main() { gl_Position = vec4(0.0); }\n"},
      {vk::ShaderStageFlagBits::eMeshEXT, "m.mesh",
       "#version 450\n#extension GL_EXT_mesh_shader : require\nlayout(local_size_x = 1) in;\n"
       "layout(triangles, max_vertices = 3, max_primitives = 1) out;\n"
       "void main() { SetMeshOutputsEXT(0, 0); }\n"},
      {vk::ShaderStageFlagBits::eTaskEXT, "t.task",
       "#version 450\n#extension GL_EXT_mesh_shader : require\nlayout(local_size_x = 1) in;\n"
       "void main() { EmitMeshTasksEXT(1, 1, 1); }\n"},
      {vk::ShaderStageFlagBits::eRaygenKHR, "r.rgen",
       "#version 460\n#extension GL_EXT_ray_tracing : require\nvoid main() {}\n"},
      {vk::ShaderStageFlagBits::eAnyHitKHR, "r.rahit",
       "#version 460\n#extension GL_EXT_ray_tracing : require\nvoid main() {}\n"},
      {vk::ShaderStageFlagBits::eClosestHitKHR, "r.rchit",
       "#version 460\n#extension GL_EXT_ray_tracing : require\nvoid main() {}\n"},
      {vk::ShaderStageFlagBits::eMissKHR, "r.rmiss",
       "#version 460\n#extension GL_EXT_ray_tracing : require\nvoid main() {}\n"},
      {vk::ShaderStageFlagBits::eIntersectionKHR, "r.rint",
       "#version 460\n#extension GL_EXT_ray_tracing : require\nvoid main() {}\n"},
      {vk::ShaderStageFlagBits::eCallableKHR, "r.rcall",
       "#version 460\n#extension GL_EXT_ray_tracing : require\nvoid main() {}\n"},
  }};
  for (const auto &stage_case : cases) {
    auto request = requestFor(stage_case.source, stage_case.stage, stage_case.name);
    const auto result = compiled(compiler, request, "stage");
    if (!check(result.succeeded, "every supported stage compiles"))
      std::fprintf(stderr, "%s: stage %s\n", test_name, vk::to_string(stage_case.stage).c_str());
    checkSpirv(result, 0, "stage SPIR-V");
  }
}

void sourceErrors() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  const std::string_view broken = "#version 450\nvoid main() { int x = ; }\n";
  auto request = vertexRequest(broken);
  RecordingSink recorder;
  const auto sink = terreate::DiagnosticSinkView::bind(recorder);

  // The default: a source error is a result with a located error and no SPIR-V.
  auto result = compileShader(view, request, sink);
  if (!check(result.has_value(), "a source error is a Result value") || !result)
    return;
  check(!result->succeeded && result->spirv_words.empty() && !result->spirv().has_value(),
        "no SPIR-V for a source error");
  if (check(result->diagnostics.size() == 1, "one diagnostic")) {
    const auto &error = result->diagnostics[0];
    check(error.severity == ShaderDiagnosticSeverity::error &&
              error.location.source == "shader.vert" && error.location.line == 2 &&
              error.location.column == 0,
          "the error has the source and the line (shaderc prints no column)");
    check(contains(error.message, "syntax error") && !error.message_includes_location &&
              error.raw_text == "shader.vert:2: error: '' :  syntax error, unexpected SEMICOLON",
          "the message and the raw text");
  }
  check(recorder.events.size() == 1 && recorder.events[0].source == "shaderc" &&
            recorder.events[0].severity == terreate::DiagnosticSeverity::error &&
            recorder.events[0].context == "shader.vert:2",
        "the diagnostic is forwarded to the sink");

  // The caller's choice: the same error as a Result error, the diagnostics still forwarded and the
  // full result still reachable.
  recorder.events.clear();
  request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  ShaderCompileResult kept;
  auto as_error = compileShader(view, request, sink, &kept);
  if (failedWith(as_error, ShaderCompileError::compile_failed, "as_error: compile_failed")) {
    check(contains(as_error.error().detail(), "shader.vert:2: ") &&
              contains(as_error.error().detail(), "syntax error") &&
              contains(as_error.error().detail(), "1 error(s), 0 warning(s)"),
          "as_error: the detail names the file, the line, the message and the counts");
  }
  check(recorder.events.size() == 1, "as_error: the sink still got the diagnostic");
  check(!kept.succeeded && kept.diagnostics.size() == 1 && kept.backend.name == "shaderc" &&
            kept.diagnostics[0].location.line == 2,
        "as_error: the complete result is in the out argument");
  // A warning-only compile is unaffected by the policy.
  auto warning_request = vertexRequest("#version 450\n#extension GL_FOO_bar : enable\n"
                                       "void main() { gl_Position = vec4(0.0); }\n");
  warning_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  const auto warned = compileShader(view, warning_request);
  check(warned && warned->succeeded, "as_error: warnings do not fail a compile");

  // Undeclared identifier and several errors, in order, with their lines.
  result =
      compileShader(view, vertexRequest("#version 450\nvoid main() {\n  a = 1;\n  b = 2;\n}\n"));
  if (check(result.has_value() && result->errorCount() == 2, "two errors")) {
    check(result->diagnostics[0].location.line == 3 && result->diagnostics[1].location.line == 4 &&
              contains(result->diagnostics[0].message, "'a' : undeclared identifier"),
          "errors keep their order and lines");
  }
  // An error without a location (the module has no entry point at all).
  result = compileShader(view, vertexRequest("#version 450\n"));
  if (check(result.has_value() && !result->succeeded, "a source without main fails") && result) {
    check(result->errorCount() == 1 && result->diagnostics[0].location.line == 0 &&
              result->diagnostics[0].location.source == "shader.vert" &&
              contains(result->diagnostics[0].message, "Missing entry point"),
          "an error without a line keeps the source");
  }
  // #error is the author's error.
  result = compileShader(view, vertexRequest("#version 450\n#error stop here\nvoid main() {}\n"));
  check(result && !result->succeeded && result->diagnostics[0].location.line == 2 &&
            contains(result->diagnostics[0].message, "stop here"),
        "#error is a located source error");
}

void warnings() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  constexpr std::string_view source = "#version 450\n#extension GL_FOO_bar : enable\n"
                                      "void main() { gl_Position = vec4(0.0); }\n";
  auto request = vertexRequest(source);
  auto result = compileShader(view, request);
  if (check(result && result->succeeded, "a warning does not fail the compile") && result) {
    check(result->diagnostics.size() == 1 &&
              result->diagnostics[0].severity == ShaderDiagnosticSeverity::warning &&
              result->diagnostics[0].location.line == 2 &&
              contains(result->diagnostics[0].message, "extension not supported"),
          "the warning is structured");
    check(!result->spirv_words.empty(), "the SPIR-V is there");
  }
  const std::array<ShaderBackendOption, 1> as_errors{{{"warnings-as-errors", ""}}};
  request.backend_options = as_errors;
  result = compileShader(view, request);
  if (check(result.has_value(), "warnings-as-errors compiles to a result") && result) {
    check(!result->succeeded && result->errorCount() == 1 &&
              result->diagnostics[0].location.line == 2,
          "warnings-as-errors turns the warning into the error that fails the compile");
    const auto *report = reportOf(*result, "warnings-as-errors");
    check(report != nullptr && report->status == ShaderOptionStatus::applied,
          "warnings-as-errors is reported applied");
  }
  const std::array<ShaderBackendOption, 1> suppressed{{{"suppress-warnings", "true"}}};
  request.backend_options = suppressed;
  result = compileShader(view, request);
  check(result && result->succeeded && result->diagnostics.empty(),
        "suppress-warnings: no warning");
  const std::array<ShaderBackendOption, 2> both{
      {{"warnings-as-errors", ""}, {"suppress-warnings", ""}}};
  request.backend_options = both;
  result = compileShader(view, request);
  check(result && result->succeeded && result->diagnostics.empty(),
        "suppress-warnings overrides warnings-as-errors (shaderc's rule)");
}

void backendOptions() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);

  // Unknown names and bad values are reported ignored, by name, with a note; nothing else changes.
  auto request = vertexRequest();
  const std::array<ShaderBackendOption, 5> options{{{"invert-y", ""},
                                                    {"no-such-option", "7"},
                                                    {"nan-clamp", "maybe"},
                                                    {"invert-y", "off"},
                                                    {"-O", ""}}};
  request.backend_options = options;
  auto result = compileShader(view, request);
  if (!check(result && result->succeeded, "options compile") || !result)
    return;
  const auto *unknown = reportOf(*result, "no-such-option");
  check(unknown != nullptr && unknown->status == ShaderOptionStatus::ignored &&
            !unknown->note.empty(),
        "an unknown option is reported ignored with a note");
  const auto *dash = reportOf(*result, "-O");
  check(dash != nullptr && dash->status == ShaderOptionStatus::ignored,
        "a glslc flag is not an option: ignored");
  const auto *bad = reportOf(*result, "nan-clamp");
  check(bad != nullptr && bad->status == ShaderOptionStatus::ignored &&
            contains(bad->note, "'maybe'"),
        "a value that is not a boolean is reported ignored, quoting it");
  const auto *twice = reportOf(*result, "invert-y");
  check(twice != nullptr && twice->status == ShaderOptionStatus::applied,
        "a repeated option is reported once, applied");
  check(std::ranges::count_if(
            result->options, [](const ShaderOptionReport &r) { return r.name == "invert-y"; }) == 1,
        "one report per distinct name");
  check(result->options.size() == 5, "optimization plus four distinct names");

  // Every supported name compiles and is reported applied.
  std::vector<ShaderBackendOption> all;
  for (const auto name : ShadercCompiler::supportedBackendOptions())
    all.push_back({name, "true"});
  request.backend_options = all;
  result = compileShader(view, request);
  if (check(result && result->succeeded, "every supported option compiles") && result) {
    for (const auto name : ShadercCompiler::supportedBackendOptions()) {
      const auto *report = reportOf(*result, name);
      check(report != nullptr && report->status == ShaderOptionStatus::applied,
            "each supported option is reported applied");
    }
  }

  // auto-bind-uniforms is observable: a uniform without a binding fails without it and compiles
  // with it; generate-debug-info makes the module larger.
  constexpr std::string_view unbound =
      "#version 450\nlayout(location = 0) in vec2 uv;\n"
      "layout(location = 0) out vec4 color;\n"
      "uniform sampler2D tex;\nvoid main() { color = texture(tex, uv); }\n";
  auto frag = requestFor(unbound, vk::ShaderStageFlagBits::eFragment, "unbound.frag");
  auto failed = compileShader(view, frag);
  check(failed && !failed->succeeded && contains(failed->diagnostics[0].message, "binding"),
        "without auto-bind-uniforms the unbound uniform is an error");
  const std::array<ShaderBackendOption, 1> auto_bind{{{"auto-bind-uniforms", ""}}};
  frag.backend_options = auto_bind;
  const auto bound = compileShader(view, frag);
  check(bound && bound->succeeded, "auto-bind-uniforms binds it");
  const auto plain = compileShader(view, vertexRequest(vertex_source));
  auto with_debug = vertexRequest(vertex_source);
  const std::array<ShaderBackendOption, 1> debug{{{"generate-debug-info", ""}}};
  with_debug.backend_options = debug;
  const auto debugged = compileShader(view, with_debug);
  check(plain && debugged && debugged->succeeded &&
            debugged->spirv_words.size() > plain->spirv_words.size(),
        "generate-debug-info adds debug instructions");
}

void unsupported() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  auto request = vertexRequest();
  request.language = ShaderSourceLanguage::slang;
  auto error = compileShader(view, request);
  if (failedWith(error, ShaderCompileError::unsupported_language, "slang is unsupported"))
    check(contains(error.error().detail(), "Slang"), "the language is named");
  request.language = ShaderSourceLanguage::wgsl;
  failedWith(compileShader(view, request), ShaderCompileError::unsupported_language,
             "wgsl is unsupported");
  request.language = ShaderSourceLanguage::other;
  request.language_name = "cuda";
  error = compileShader(view, request);
  if (failedWith(error, ShaderCompileError::unsupported_language, "an unknown language"))
    check(contains(error.error().detail(), "'cuda'"), "the language name is in the detail");

  request = vertexRequest();
  request.stage = vk::ShaderStageFlagBits::eSubpassShadingHUAWEI;
  error = compileShader(view, request);
  if (failedWith(error, ShaderCompileError::unsupported_stage,
                 "a stage shaderc has no compile for"))
    check(contains(error.error().detail(), "SubpassShadingHUAWEI"), "the stage is named");

  request = vertexRequest();
  request.target = {.vulkan_minor = 1, .spirv_version_word = 0x00010500U};
  error = compileShader(view, request);
  if (failedWith(error, ShaderCompileError::unsupported_target, "SPIR-V 1.5 above Vulkan 1.1"))
    check(contains(error.error().detail(), "SPIR-V 1.5") &&
              contains(error.error().detail(), "Vulkan 1.1"),
          "the combination is named");
  request.target = {.vulkan_minor = 0, .spirv_version_word = 0x00010600U};
  failedWith(compileShader(view, request), ShaderCompileError::unsupported_target,
             "SPIR-V 1.6 above Vulkan 1.0");

  // Every accepted combination yields the version asked for.
  struct Target {
    std::uint32_t vulkan_minor;
    std::uint32_t asked;
    std::uint32_t expected;
  };
  const std::array<Target, 9> targets{{{0, 0, 0x00010000U},
                                       {1, 0, 0x00010300U},
                                       {2, 0, 0x00010500U},
                                       {3, 0, 0x00010600U},
                                       {4, 0, 0x00010600U},
                                       {2, 0x00010400U, 0x00010400U},
                                       {3, 0x00010000U, 0x00010000U},
                                       {4, 0x00010600U, 0x00010600U},
                                       {1, 0x00010100U, 0x00010100U}}};
  for (const auto &target : targets) {
    request = vertexRequest();
    request.target = {.vulkan_minor = target.vulkan_minor, .spirv_version_word = target.asked};
    const auto result = compileShader(view, request);
    if (check(result && result->succeeded, "a supported target compiles") && result)
      checkSpirv(*result, target.expected, "the SPIR-V version follows the target");
  }
}

void optimization() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  constexpr std::string_view wasteful = R"(#version 450
layout(location = 0) in vec4 inColor;
layout(location = 0) out vec4 outColor;
void main() {
  vec4 total = vec4(0.0);
  for (int i = 0; i < 16; ++i) { total += inColor * float(i) * 0.0; }
  float dead = dot(inColor, inColor) * 3.0;
  outColor = total + inColor;
}
)";
  std::array<std::size_t, 3> sizes{};
  const std::array<ShaderOptimization, 3> levels{ShaderOptimization::none, ShaderOptimization::size,
                                                 ShaderOptimization::performance};
  for (std::size_t i = 0; i < levels.size(); ++i) {
    auto request = requestFor(wasteful, vk::ShaderStageFlagBits::eFragment, "opt.frag");
    request.optimization = levels[i];
    const auto result = compileShader(view, request);
    if (check(result && result->succeeded, "every optimization level compiles") && result) {
      sizes[i] = result->spirv_words.size();
      const auto *report = reportOf(*result, shader_option_optimization);
      check(report != nullptr && report->status == ShaderOptionStatus::applied,
            "the optimization hint is applied");
    }
  }
  check(sizes[1] < sizes[0] && sizes[2] < sizes[0], "optimizing makes the module smaller");
}

void macros() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  constexpr std::string_view source = R"(#version 450
#ifndef ENABLE_FEATURE
#error ENABLE_FEATURE is not defined
#endif
layout(local_size_x = LOCAL_X, local_size_y = 1, local_size_z = 1) in;
void main() {}
)";
  auto request = requestFor(source, vk::ShaderStageFlagBits::eCompute, "macro.comp");
  auto failed = compileShader(view, request);
  check(failed && !failed->succeeded && contains(failed->diagnostics[0].message, "ENABLE_FEATURE"),
        "without the macros the shader fails");
  const std::array<ShaderMacro, 2> macros{{{"ENABLE_FEATURE", std::nullopt}, {"LOCAL_X", "16"}}};
  request.macros = macros;
  const auto result = compileShader(view, request);
  if (check(result && result->succeeded, "the macros are defined") && result) {
#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
    const auto reflection = reflectionOf(*result, "macro reflection");
    check(reflection && reflection->entry_points.size() == 1 &&
              reflection->entry_points[0].local_size[0] == 16,
          "the macro value reached the compiler");
#endif
  }
  // A valueless macro and a macro with an empty value are both defined (as empty text).
  const std::array<ShaderMacro, 2> empties{{{"ENABLE_FEATURE", ""}, {"LOCAL_X", "1"}}};
  request.macros = empties;
  const auto empty = compileShader(view, request);
  check(empty && empty->succeeded, "a macro with an empty value is defined");
  // The contract rejects what would inject a directive.
  const std::array<ShaderMacro, 1> hostile{{{"LOCAL_X", "1\n#define EVIL 1"}}};
  request.macros = hostile;
  failedWith(compileShader(view, request), ShaderCompileError::invalid_request,
             "a newline in a macro value is rejected before the backend");
}

void includes() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  MemoryIncludes files;
  files.files["common.glsl"] = "const float kScale = 2.0;\n#include \"nested.glsl\"\n";
  files.files["nested.glsl"] = "const vec3 kBias = vec3(0.5);\n";
  files.files["system/lib.glsl"] = "float helper() { return kScale; }\n";
  files.files["broken.glsl"] = "const float kA = 1.0;\nconst float kB = ;\n";
  constexpr std::string_view main_source = R"(#version 450
#include "common.glsl"
#include <system/lib.glsl>
layout(location = 0) in vec3 position;
void main() { gl_Position = vec4(position * helper() + kBias, 1.0); }
)";
  auto request = vertexRequest(main_source);
  request.name = "main.vert";
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  auto result = compileShader(view, request);
  if (!check(result && result->succeeded, "includes resolve through the hook") || !result) {
    if (result)
      for (const auto &d : result->diagnostics)
        std::fprintf(stderr, "%s: %s\n", test_name, d.raw_text.c_str());
    return;
  }
  check(files.calls == 3, "the hook was called once per directive");
  if (check(result->includes.size() == 3, "three include records")) {
    const auto &first = result->includes[0];
    check(first.includer == "main.vert" && first.path == "common.glsl" &&
              first.kind == ShaderIncludeKind::relative && first.depth == 1 &&
              first.resolved == "mem:common.glsl" &&
              first.size == files.files["common.glsl"].size() && !first.outcome,
          "a relative include of the primary source");
    const auto &nested = result->includes[1];
    check(nested.includer == "mem:common.glsl" && nested.path == "nested.glsl" &&
              nested.depth == 2 && nested.kind == ShaderIncludeKind::relative,
          "a nested include: the includer is the identity the hook returned, the depth is 2");
    const auto &system = result->includes[2];
    check(system.kind == ShaderIncludeKind::system && system.path == "system/lib.glsl" &&
              system.depth == 1,
          "a system include");
  }
  check(files.requests.size() == 3 && files.requests[0].max_bytes > 0, "the byte budget is passed");
  checkSpirv(*result, 0, "included shader SPIR-V");

  // An error inside an include is located in the include's identity.
  MemoryIncludes broken;
  broken.files = files.files;
  request = vertexRequest(
      "#version 450\n#include \"broken.glsl\"\nvoid main() { gl_Position = vec4(kA); }\n");
  request.name = "main.vert";
  request.include_resolver = ShaderIncludeResolverView::bind(broken);
  result = compileShader(view, request);
  if (check(result && !result->succeeded, "an error in an include fails the compile") && result) {
    check(result->diagnostics[0].location.source == "mem:broken.glsl" &&
              result->diagnostics[0].location.line == 2,
          "the error is located in the include, not in the includer");
  }

  // A missing include is a source error at the directive, never a Result error, with the code.
  MemoryIncludes empty;
  request = vertexRequest("#version 450\n\n#include \"missing.glsl\"\nvoid main() {}\n");
  request.name = "main.vert";
  request.include_resolver = ShaderIncludeResolverView::bind(empty);
  result = compileShader(view, request);
  if (check(result && !result->succeeded, "a missing include is a source error") && result) {
    check(result->diagnostics[0].code == "include_failed" &&
              result->diagnostics[0].location.source == "main.vert" &&
              result->diagnostics[0].location.line == 3 &&
              contains(result->diagnostics[0].message, "no such include: missing.glsl"),
          "the diagnostic is located at the directive and carries include_failed");
    // shaderc retries a quoted include as a system include, so the hook is asked twice.
    check(!result->includes.empty() &&
              std::ranges::all_of(result->includes,
                                  [](const ShaderIncludeRecord &r) {
                                    return r.outcome == make_error_code(
                                                            ShaderCompileError::include_failed) &&
                                           r.resolved.empty();
                                  }),
          "every failed attempt is recorded as include_failed");
  }
  // No hook bound: every include fails, with the same code.
  request.include_resolver = {};
  result = compileShader(view, request);
  check(result && !result->succeeded && result->diagnostics[0].code == "include_failed",
        "without a resolver an include fails as a source error");
  // The hook throwing is the same.
  MemoryIncludes thrower;
  request = vertexRequest("#version 450\n#include \"throws\"\nvoid main() {}\n");
  request.include_resolver = ShaderIncludeResolverView::bind(thrower);
  result = compileShader(view, request);
  check(result && !result->succeeded && result->diagnostics[0].code == "include_failed" &&
            contains(result->diagnostics[0].message, "resolver threw"),
        "a throwing hook is an include failure");

  // Only the hook resolves anything: a hostile path reaches it untouched.
  MemoryIncludes spy;
  request = vertexRequest("#version 450\n#include \"../../etc/passwd\"\nvoid main() {}\n");
  request.include_resolver = ShaderIncludeResolverView::bind(spy);
  result = compileShader(view, request);
  check(result && !result->succeeded && !spy.paths.empty() && spy.paths[0] == "../../etc/passwd",
        "the path reaches the hook exactly as written");
}

void includeLimits() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  MemoryIncludes files;
  files.files["self.glsl"] = "#include \"self.glsl\"\n";
  files.files["a.glsl"] = "#include \"b.glsl\"\n";
  files.files["b.glsl"] = "#include \"a.glsl\"\n";
  files.files["leaf.glsl"] = "const float kLeaf = 1.0;\n";
  files.files["big.glsl"] = "// " + std::string(200, 'x') + "\nconst float kBig = 1.0;\n";

  // A cycle ends at the depth limit: a Result error, the application's budget ended the compile.
  auto request = vertexRequest("#version 450\n#include \"self.glsl\"\nvoid main() {}\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  auto error = compileShader(view, request);
  if (failedWith(error, ShaderCompileError::limit_exceeded,
                 "a self-include ends at the depth limit"))
    check(contains(error.error().detail(), "max_include_depth"), "the limit is named");
  check(files.calls <= 17 + 2, "the cycle was cut near the limit, not followed on");
  request.source = shaderSourceBytes("#version 450\n#include \"a.glsl\"\nvoid main() {}\n");
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "a two-file cycle ends at the depth limit");
  request.limits.max_include_depth = 2;
  files.calls = 0;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "a smaller depth limit ends it sooner");
  check(files.calls <= 4, "and the hook is not called past it");

  // The count limit.
  std::string many = "#version 450\n";
  for (int i = 0; i < 5; ++i)
    many += "#include \"leaf.glsl\"\n";
  many += "void main() {}\n";
  request = vertexRequest(many);
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  request.limits.max_include_count = 3;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "more includes than max_include_count");
  // Redefinition errors are expected without guards; 5 includes within a high limit compile or
  // fail as source errors, but never as a limit.
  request.limits.max_include_count = 256;
  const auto within = compileShader(view, request);
  check(within.has_value(), "within the count limit the compile runs");

  // The byte limit.
  request = vertexRequest("#version 450\n#include \"big.glsl\"\nvoid main() {}\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  request.limits.max_include_bytes = 50;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "an include larger than max_include_bytes");
  // Includes disabled: depth 0 or count 0.
  request.limits.max_include_bytes = 1024;
  request.limits.max_include_depth = 0;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "a zero depth limit disables includes");
  request.limits.max_include_depth = 16;
  request.limits.max_include_count = 0;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "a zero count limit disables includes");
}

void limitsAndHostileInput() {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);

  auto request = vertexRequest();
  request.limits.max_source_bytes = 8;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "a source over max_source_bytes");
  request = vertexRequest(vertex_source);
  request.limits.max_output_words = 8;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "output over max_output_words");

  // The diagnostics cap: errors kept, the rest counted.
  std::string flood = "#version 450\nvoid main() {\n";
  for (int i = 0; i < 40; ++i)
    flood += "  v" + std::to_string(i) + " = 1;\n";
  flood += "}\n";
  request = vertexRequest(flood);
  request.limits.max_diagnostics = 5;
  auto result = compileShader(view, request);
  if (check(result && !result->succeeded, "many errors fail") && result) {
    check(result->diagnostics.size() == 5 && result->diagnostics_truncated &&
              result->diagnostics_dropped == 35,
          "the diagnostics are capped and the rest is counted");
    check(result->diagnostics[0].location.line == 3, "the first errors are kept");
  }

  // A very long line, NUL bytes, control characters and binary garbage never crash and never
  // succeed as shaders.
  const std::string long_line =
      "#version 450\nvoid main() { int " + std::string(400000, 'x') + " = ; }\n";
  request = vertexRequest(long_line);
  result = compileShader(view, request);
  check(result && !result->succeeded && !result->diagnostics.empty() &&
            result->diagnostics[0].message.size() <= 8192 + 3 &&
            result->diagnostics[0].raw_text.size() <= 8192 + 3,
        "a 400 KB line: a source error with bounded diagnostic text");
  std::string with_nul = "#version 450\nvoid main() {";
  with_nul.push_back('\0');
  with_nul += " gl_Position = vec4(0.0); }\n";
  result = compileShader(view, vertexRequest(with_nul));
  check(result.has_value() && !result->succeeded, "a NUL byte in the source is a source error");
  std::string control = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n\x01\x02\x7f\n";
  result = compileShader(view, vertexRequest(control));
  check(result.has_value(), "control characters in the source do not crash");
  std::string garbage;
  std::uint32_t state = 12345;
  for (int i = 0; i < 100000; ++i) {
    state = (state * 1664525U) + 1013904223U;
    garbage.push_back(static_cast<char>(state >> 24U));
  }
  result = compileShader(view, vertexRequest(garbage));
  check(result.has_value() && !result->succeeded && result->errorCount() >= 1,
        "binary garbage is a source error");
  // Deep nesting and a long expression.
  std::string nested = "#version 450\nvoid main() { float x = ";
  nested.append(500, '(');
  nested += "1.0";
  nested.append(500, ')');
  nested += "; gl_Position = vec4(x); }\n";
  result = compileShader(view, vertexRequest(nested));
  check(result.has_value(), "500 nested parentheses do not crash");
  // Control characters in an entry point or macro name are the contract's rejection.
  request = vertexRequest();
  request.entry_point = "ma\nin";
  failedWith(compileShader(view, request), ShaderCompileError::invalid_request,
             "a control character in the entry point is rejected");
}

void determinism() {
  ShadercCompiler first_compiler;
  ShadercCompiler second_compiler;
  const auto request = requestFor(compute_source, vk::ShaderStageFlagBits::eCompute, "data.comp");
  const auto a = compiled(first_compiler, request, "determinism a");
  const auto b = compiled(first_compiler, request, "determinism b");
  const auto c = compiled(second_compiler, request, "determinism c");
  check(!a.spirv_words.empty() && a.spirv_words == b.spirv_words && a.spirv_words == c.spirv_words,
        "the same request gives the same words, on one object and on two");
  const auto errors_a =
      compileShader(ShaderCompilerView::bind(first_compiler),
                    vertexRequest("#version 450\nvoid main() { a = 1; b = 2; }\n"));
  const auto errors_b =
      compileShader(ShaderCompilerView::bind(second_compiler),
                    vertexRequest("#version 450\nvoid main() { a = 1; b = 2; }\n"));
  check(errors_a && errors_b && errors_a->diagnostics.size() == errors_b->diagnostics.size() &&
            std::ranges::equal(
                errors_a->diagnostics, errors_b->diagnostics,
                [](const ShaderCompileDiagnostic &x, const ShaderCompileDiagnostic &y) {
                  return x.raw_text == y.raw_text && x.location.line == y.location.line;
                }),
        "the same diagnostics in the same order");
}

void objectLifetime() {
  auto original = std::make_unique<ShadercCompiler>();
  ShadercCompiler moved{std::move(*original)};
  check(moved.valid() && !original->valid(), "a moved-from compiler is invalid");
  failedWith(original->compile(vertexRequest()), ShaderCompileError::backend_failure,
             "a moved-from compiler fails with backend_failure");
  const auto direct = moved.compile(vertexRequest());
  check(direct && direct->succeeded, "a direct call works without compileShader");
  // A direct call applies the backend's own checks: an invalid request is a named failure and a
  // limit is limit_exceeded, never a crash.
  ShaderCompileRequest invalid;
  failedWith(moved.compile(invalid), ShaderCompileError::backend_failure,
             "a direct invalid request");
  auto too_big = vertexRequest();
  too_big.limits.max_source_bytes = 4;
  failedWith(moved.compile(too_big), ShaderCompileError::limit_exceeded,
             "a direct request over a limit");
  // The policy is compileShader's: a direct call never returns compile_failed.
  auto broken = vertexRequest("#version 450\nvoid main() { x = ; }\n");
  broken.source_error_policy = ShaderSourceErrorPolicy::as_error;
  const auto raw = moved.compile(broken);
  check(raw && !raw->succeeded, "a direct call returns the source error as a result");
}

void concurrency() {
  // shaderc documents that one compiler may compile from several threads without synchronization;
  // the Adapter keeps no state a compile changes. Four threads, each with its own resolver.
  ShadercCompiler compiler;
  const auto baseline =
      compiled(compiler, requestFor(compute_source, vk::ShaderStageFlagBits::eCompute, "data.comp"),
               "baseline");
  std::atomic<int> mismatches{0};
  std::vector<std::thread> threads;
  threads.reserve(4);
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&] {
      MemoryIncludes files;
      files.files["x.glsl"] = "const uint kX = 1u;\n";
      for (int i = 0; i < 15; ++i) {
        const auto request =
            requestFor(compute_source, vk::ShaderStageFlagBits::eCompute, "data.comp");
        const auto result = compiler.compile(request);
        if (!result || !result->succeeded || result->spirv_words != baseline.spirv_words)
          mismatches.fetch_add(1);
        auto with_include = vertexRequest(
            "#version 450\n#include \"x.glsl\"\nvoid main() { gl_Position = vec4(float(kX)); }\n");
        with_include.include_resolver = ShaderIncludeResolverView::bind(files);
        const auto included = compiler.compile(with_include);
        if (!included || !included->succeeded)
          mismatches.fetch_add(1);
      }
    });
  }
  for (auto &thread : threads)
    thread.join();
  check(mismatches.load() == 0, "concurrent compiles on one object give the same results");
}

// --- The message parser --------------------------------------------------------------------------
void messageParser() {
  using shaderc_adapter::parseShadercMessages;
  const std::array<std::string_view, 2> known{"mem:inc.glsl", "main.frag"};

  auto parsed =
      parseShadercMessages("main.frag:3: error: 'x' : undeclared identifier\n"
                           "main.frag:4:12: warning: '#extension' : not supported\n"
                           "main.frag: error: Linking fragment stage: Missing entry point\n"
                           "mem:inc.glsl:7: note: declared here\n"
                           "error: no location at all\n"
                           "2 errors generated.\n",
                           known);
  if (check(parsed.diagnostics.size() == 5 && !parsed.truncated,
            "five diagnostics, summary dropped")) {
    const auto &d = parsed.diagnostics;
    check(d[0].severity == ShaderDiagnosticSeverity::error && d[0].location.source == "main.frag" &&
              d[0].location.line == 3 && d[0].location.column == 0 &&
              d[0].message == "'x' : undeclared identifier" &&
              d[0].raw_text == "main.frag:3: error: 'x' : undeclared identifier" &&
              d[0].code.empty() && !d[0].message_includes_location,
          "line form");
    check(d[1].severity == ShaderDiagnosticSeverity::warning && d[1].location.line == 4 &&
              d[1].location.column == 12,
          "line and column form");
    check(d[2].location.source == "main.frag" && d[2].location.line == 0 &&
              d[2].message == "Linking fragment stage: Missing entry point",
          "no line");
    check(d[3].severity == ShaderDiagnosticSeverity::note &&
              d[3].location.source == "mem:inc.glsl" && d[3].location.line == 7,
          "a note in an include, whose name holds a colon");
    check(d[4].location.source.empty() && d[4].message == "no location at all", "no location");
  }

  // Continuation lines belong to the previous diagnostic; text before any header is a note.
  parsed =
      parseShadercMessages("preamble\nmain.frag:2: error: 'string literal' : required extension\n"
                           "main.frag: GL_EXT_debug_printf\nmain.frag: GL_EXT_abort\n"
                           "main.frag:3: error: second\n",
                           known);
  if (check(parsed.diagnostics.size() == 3, "preamble, error with continuation, error")) {
    check(parsed.diagnostics[0].severity == ShaderDiagnosticSeverity::note &&
              parsed.diagnostics[0].message == "preamble",
          "text before a header is a note");
    check(parsed.diagnostics[1].message == "'string literal' : required extension\nmain.frag: "
                                           "GL_EXT_debug_printf\nmain.frag: GL_EXT_abort" &&
              parsed.diagnostics[1].raw_text.find("GL_EXT_abort") != std::string::npos,
          "continuation lines are joined to the message and kept in the raw text");
    check(parsed.diagnostics[2].location.line == 3, "the next header starts a new diagnostic");
  }

  // Unknown source names: the leftmost header splits, numbers after it are line and column.
  parsed = parseShadercMessages(
      "C:\\a b\\shader.glsl:9: ERROR: oops\nweird:name.glsl:5:6: Warning: careful\n"
      "x: fatal error: stop\n",
      {});
  if (check(parsed.diagnostics.size() == 3, "unknown names")) {
    check(parsed.diagnostics[0].location.source == "C:\\a b\\shader.glsl" &&
              parsed.diagnostics[0].location.line == 9 &&
              parsed.diagnostics[0].severity == ShaderDiagnosticSeverity::error,
          "a name with a drive colon and a space, severity in any case");
    check(parsed.diagnostics[1].location.source == "weird:name.glsl" &&
              parsed.diagnostics[1].location.line == 5 &&
              parsed.diagnostics[1].location.column == 6 &&
              parsed.diagnostics[1].severity == ShaderDiagnosticSeverity::warning,
          "a name with a colon, line and column");
    check(parsed.diagnostics[2].message == "stop" &&
              parsed.diagnostics[2].severity == ShaderDiagnosticSeverity::error,
          "fatal error is an error");
  }

  // A number that does not fit is unknown, not an overflow.
  parsed = parseShadercMessages("main.frag:99999999999999999999: error: far away\n", known);
  check(parsed.diagnostics.size() == 1 && parsed.diagnostics[0].location.line == 0,
        "overflowing line is 0");

  // An empty message still yields a non-empty one.
  parsed = parseShadercMessages("main.frag:1: error:\n", known);
  check(parsed.diagnostics.size() == 1 && !parsed.diagnostics[0].message.empty(),
        "no empty message");
  check(parseShadercMessages("", known).diagnostics.empty(), "empty text, no diagnostics");

  // The cap keeps the errors first and counts the rest; order is kept among those kept.
  std::string many;
  for (int i = 0; i < 50; ++i)
    many += "main.frag:" + std::to_string(i + 1) + ": warning: w\n";
  many += "main.frag:99: error: late error\n";
  shaderc_adapter::ShadercMessageLimits limits;
  limits.max_diagnostics = 3;
  parsed = parseShadercMessages(many, known, limits);
  check(parsed.diagnostics.size() == 3 && parsed.truncated && parsed.dropped == 48 &&
            parsed.diagnostics[2].severity == ShaderDiagnosticSeverity::error &&
            parsed.diagnostics[0].location.line == 1,
        "the cap keeps the error that came last, and counts what was dropped");
  limits.max_diagnostics = 0;
  check(parseShadercMessages(many, known, limits).diagnostics.size() == 1, "the cap is at least 1");

  // The text of one diagnostic is cut.
  limits = {};
  limits.max_text_bytes = 16;
  parsed =
      parseShadercMessages("main.frag:1: error: " + std::string(1000, 'z') + "\n", known, limits);
  check(parsed.diagnostics.size() == 1 && parsed.diagnostics[0].message.size() == 19 &&
            parsed.diagnostics[0].message.ends_with("...") &&
            parsed.diagnostics[0].raw_text.size() == 19,
        "a long text is cut and marked");

  // Hostile text: 200 000 lines, a million colons, NUL bytes and binary garbage. Bounded and fast.
  std::string lines;
  for (int i = 0; i < 200000; ++i)
    lines += "main.frag:1: error: e\n";
  limits = {};
  parsed = parseShadercMessages(lines, known, limits);
  check(parsed.diagnostics.size() == 256 && parsed.dropped == 200000 - 256,
        "200000 errors: capped");
  parsed = parseShadercMessages(std::string(1000000, ':'), known);
  check(parsed.diagnostics.size() <= 1, "a million colons");
  std::string nul = "main.frag:1: error: a";
  nul.push_back('\0');
  nul += "b\nmain.frag:2: error: c\n";
  parsed = parseShadercMessages(nul, known);
  check(parsed.diagnostics.size() == 2, "NUL bytes do not end the text");
  std::string garbage;
  std::uint32_t state = 99;
  for (int i = 0; i < 300000; ++i) {
    state = (state * 1103515245U) + 12345U;
    garbage.push_back(static_cast<char>(state >> 16U));
  }
  parsed = parseShadercMessages(garbage, known);
  check(parsed.diagnostics.size() <= 256, "binary garbage is bounded");
  std::string numbers;
  for (int i = 0; i < 100000; ++i)
    numbers += "1:";
  parsed = parseShadercMessages(numbers, known);
  check(parsed.diagnostics.size() <= 1, "a line of numbers and colons");
}

int cpuTest() {
  identity();
  computeShader();
  vertexAndFragment();
  hlsl();
  otherStages();
  sourceErrors();
  warnings();
  backendOptions();
  unsupported();
  optimization();
  macros();
  includes();
  includeLimits();
  limitsAndHostileInput();
  determinism();
  objectLifetime();
  concurrency();
  messageParser();
  if (failures != 0)
    return EXIT_FAILURE;
#ifdef TERREATE_TEST_WITH_SPIRV_REFLECT
  std::printf("%s: reflection-cross-check=ON\n", test_name);
#else
  std::printf("%s: reflection-cross-check=OFF\n", test_name);
#endif
  std::printf("%s: cpu=PASS\n", test_name);
  return EXIT_SUCCESS;
}

// The words of a compile go through the existing explicit ShaderModule creation on every device.
gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  ShadercCompiler compiler;
  const auto view = ShaderCompilerView::bind(compiler);
  auto hlsl_request =
      requestFor(hlsl_fragment_source, vk::ShaderStageFlagBits::eFragment, "shader.hlsl");
  hlsl_request.language = ShaderSourceLanguage::hlsl;
  hlsl_request.entry_point = "PSMain";
  const std::array<ShaderCompileRequest, 4> requests{
      requestFor(compute_source, vk::ShaderStageFlagBits::eCompute, "data.comp"),
      vertexRequest(vertex_source),
      requestFor(fragment_source, vk::ShaderStageFlagBits::eFragment, "shader.frag"), hlsl_request};
  for (const auto &request : requests) {
    auto result = compileShader(view, request);
    if (!check(result.has_value() && result->succeeded, "gpu: compile"))
      return gpu_loop::DeviceOutcome::failed;
    auto binary = result->spirv();
    if (!check(binary.has_value(), "gpu: spirv()"))
      return gpu_loop::DeviceOutcome::failed;
    auto module = createShaderModule(run.device, *binary);
    if (!check(module.has_value(), "gpu: createShaderModule accepts the compiled words"))
      return gpu_loop::DeviceOutcome::failed;
    const auto *configuration = module->configuration();
    check(module->valid() && configuration != nullptr &&
              configuration->code_size_bytes == result->spirv_words.size() * sizeof(std::uint32_t),
          "gpu: the module holds exactly the compiled words");
  }
  return failures == 0 ? gpu_loop::DeviceOutcome::passed : gpu_loop::DeviceOutcome::failed;
}

int gpuTest() {
  const int status =
      gpu_loop::runOnEveryDevice({test_name, "shaderc-gpu", "terreate-shaderc"}, exercise);
  return failures == 0 ? status : EXIT_FAILURE;
}

} // namespace

int main(int argc, char **argv) {
  try {
    if (argc > 1 && std::strcmp(argv[1], "gpu") == 0)
      return gpuTest();
    return cpuTest();
  } catch (const std::exception &exception) {
    std::fprintf(stderr, "%s: assertion=FAIL: uncaught exception: %s\n", test_name,
                 exception.what());
    return EXIT_FAILURE;
  }
}
