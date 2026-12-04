#include <terreate/adapter/graphics_shaderc/compiler.hpp>

#include <terreate/adapter/graphics_shaderc/messages.hpp>

#include <shaderc/shaderc.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace terreate::adapter::graphics_shaderc {
namespace {

using graphics::ShaderCompileDiagnostic;
using graphics::ShaderCompileError;
using graphics::ShaderCompileRequest;
using graphics::ShaderCompileResult;
using graphics::ShaderDiagnosticSeverity;
using graphics::ShaderIncludeKind;
using graphics::ShaderIncludeRequest;
using graphics::ShaderIncludeResolution;
using graphics::ShaderIncludeSession;
using graphics::ShaderOptionReport;
using graphics::ShaderOptionStatus;
using graphics::ShaderSourceLanguage;

constexpr std::string_view operation_compile = "ShadercCompiler::compile";

auto fail(ShaderCompileError error, std::string detail) {
  return std::unexpected(
      terreate::Error{make_error_code(error), std::string{operation_compile}, std::move(detail)});
}

// The options a request can carry in `backend_options`, in shaderc's own vocabulary. Each takes
// a boolean.
constexpr std::array<std::string_view, 14> supported_option_names{
    "generate-debug-info", "warnings-as-errors",          "suppress-warnings", "auto-bind-uniforms",
    "auto-map-locations",  "auto-combined-image-sampler", "invert-y",          "nan-clamp",
    "preserve-bindings",   "vulkan-rules-relaxed",        "hlsl-io-mapping",   "hlsl-offsets",
    "hlsl-16bit-types",    "hlsl-functionality1"};

// The SPIR-V version word the core of each Vulkan minor version accepts at most (Vulkan 1.0: 1.0,
// 1.1: 1.3, 1.2: 1.5, 1.3 and 1.4: 1.6).
constexpr std::array<std::uint32_t, 5> core_spirv_word{0x00010000U, 0x00010300U, 0x00010500U,
                                                       0x00010600U, 0x00010600U};

std::string versionText() {
  unsigned int version = 0;
  unsigned int revision = 0;
  shaderc_get_spv_version(&version, &revision);
  return "spirv " + std::to_string((version >> 16U) & 0xffU) + "." +
         std::to_string((version >> 8U) & 0xffU) + " revision " + std::to_string(revision);
}

std::uint32_t maximumSpirvWord() {
  unsigned int version = 0;
  unsigned int revision = 0;
  shaderc_get_spv_version(&version, &revision);
  return version;
}

std::optional<shaderc_shader_kind> kindOf(vk::ShaderStageFlagBits stage) noexcept {
  switch (stage) {
  case vk::ShaderStageFlagBits::eVertex:
    return shaderc_vertex_shader;
  case vk::ShaderStageFlagBits::eTessellationControl:
    return shaderc_tess_control_shader;
  case vk::ShaderStageFlagBits::eTessellationEvaluation:
    return shaderc_tess_evaluation_shader;
  case vk::ShaderStageFlagBits::eGeometry:
    return shaderc_geometry_shader;
  case vk::ShaderStageFlagBits::eFragment:
    return shaderc_fragment_shader;
  case vk::ShaderStageFlagBits::eCompute:
    return shaderc_compute_shader;
  case vk::ShaderStageFlagBits::eTaskEXT:
    return shaderc_task_shader;
  case vk::ShaderStageFlagBits::eMeshEXT:
    return shaderc_mesh_shader;
  case vk::ShaderStageFlagBits::eRaygenKHR:
    return shaderc_raygen_shader;
  case vk::ShaderStageFlagBits::eAnyHitKHR:
    return shaderc_anyhit_shader;
  case vk::ShaderStageFlagBits::eClosestHitKHR:
    return shaderc_closesthit_shader;
  case vk::ShaderStageFlagBits::eMissKHR:
    return shaderc_miss_shader;
  case vk::ShaderStageFlagBits::eIntersectionKHR:
    return shaderc_intersection_shader;
  case vk::ShaderStageFlagBits::eCallableKHR:
    return shaderc_callable_shader;
  default:
    return std::nullopt;
  }
}

std::optional<std::uint32_t> vulkanEnvironment(std::uint32_t minor) noexcept {
  switch (minor) {
  case 0:
    return static_cast<std::uint32_t>(shaderc_env_version_vulkan_1_0);
  case 1:
    return static_cast<std::uint32_t>(shaderc_env_version_vulkan_1_1);
  case 2:
    return static_cast<std::uint32_t>(shaderc_env_version_vulkan_1_2);
  case 3:
    return static_cast<std::uint32_t>(shaderc_env_version_vulkan_1_3);
  case 4:
    return static_cast<std::uint32_t>(shaderc_env_version_vulkan_1_4);
  default:
    return std::nullopt;
  }
}

std::optional<shaderc_spirv_version> spirvVersion(std::uint32_t word) noexcept {
  switch (word) {
  case 0x00010000U:
    return shaderc_spirv_version_1_0;
  case 0x00010100U:
    return shaderc_spirv_version_1_1;
  case 0x00010200U:
    return shaderc_spirv_version_1_2;
  case 0x00010300U:
    return shaderc_spirv_version_1_3;
  case 0x00010400U:
    return shaderc_spirv_version_1_4;
  case 0x00010500U:
    return shaderc_spirv_version_1_5;
  case 0x00010600U:
    return shaderc_spirv_version_1_6;
  default:
    return std::nullopt;
  }
}

std::string spirvText(std::uint32_t word) {
  return std::to_string((word >> 16U) & 0xffU) + "." + std::to_string((word >> 8U) & 0xffU);
}

shaderc_optimization_level optimizationLevel(graphics::ShaderOptimization level) noexcept {
  switch (level) {
  case graphics::ShaderOptimization::none:
    return shaderc_optimization_level_zero;
  case graphics::ShaderOptimization::size:
    return shaderc_optimization_level_size;
  case graphics::ShaderOptimization::performance:
    break;
  }
  return shaderc_optimization_level_performance;
}

// --- Backend options ---------------------------------------------------------------------------

std::optional<bool> parseBoolean(std::string_view text) noexcept {
  if (text.empty() || text == "1" || text == "true" || text == "on" || text == "yes")
    return true;
  if (text == "0" || text == "false" || text == "off" || text == "no")
    return false;
  return std::nullopt;
}

bool known(std::string_view name) noexcept {
  return std::ranges::find(supported_option_names, name) != supported_option_names.end();
}

void applyOption(shaderc::CompileOptions &options, std::string_view name, bool enabled) {
  if (name == "generate-debug-info") {
    if (enabled)
      options.SetGenerateDebugInfo();
  } else if (name == "warnings-as-errors") {
    if (enabled)
      options.SetWarningsAsErrors();
  } else if (name == "suppress-warnings") {
    if (enabled)
      options.SetSuppressWarnings();
  } else if (name == "auto-bind-uniforms") {
    options.SetAutoBindUniforms(enabled);
  } else if (name == "auto-map-locations") {
    options.SetAutoMapLocations(enabled);
  } else if (name == "auto-combined-image-sampler") {
    options.SetAutoSampledTextures(enabled);
  } else if (name == "invert-y") {
    options.SetInvertY(enabled);
  } else if (name == "nan-clamp") {
    options.SetNanClamp(enabled);
  } else if (name == "preserve-bindings") {
    options.SetPreserveBindings(enabled);
  } else if (name == "vulkan-rules-relaxed") {
    options.SetVulkanRulesRelaxed(enabled);
  } else if (name == "hlsl-io-mapping") {
    options.SetHlslIoMapping(enabled);
  } else if (name == "hlsl-offsets") {
    options.SetHlslOffsets(enabled);
  } else if (name == "hlsl-16bit-types") {
    options.SetHlsl16BitTypes(enabled);
  } else if (name == "hlsl-functionality1") {
    options.SetHlslFunctionality1(enabled);
  }
}

/// Applies the backend options in order and reports every distinct name once (first appearance),
/// after the optimization hint. A known option with a value that is not a boolean is reported
/// ignored with the reason, an unknown one is reported ignored: nothing is dropped silently.
std::vector<ShaderOptionReport> applyBackendOptions(shaderc::CompileOptions &options,
                                                    const ShaderCompileRequest &request) {
  std::vector<ShaderOptionReport> reports;
  reports.push_back(
      {std::string{graphics::shader_option_optimization}, ShaderOptionStatus::applied, {}});
  for (const auto &option : request.backend_options) {
    auto found = std::ranges::find_if(
        reports, [&](const ShaderOptionReport &report) { return report.name == option.name; });
    if (found == reports.end()) {
      reports.push_back({std::string{option.name}, ShaderOptionStatus::applied, {}});
      found = reports.end() - 1;
    }
    if (!known(option.name)) {
      found->status = ShaderOptionStatus::ignored;
      found->note = "not a shaderc option this Adapter knows";
      continue;
    }
    const auto enabled = parseBoolean(option.value);
    if (!enabled) {
      found->status = ShaderOptionStatus::ignored;
      found->note = "the value '" + std::string{option.value} +
                    "' is not a boolean (empty, 1, true, on, yes, 0, false, off, no)";
      continue;
    }
    applyOption(options, option.name, *enabled);
  }
  return reports;
}

// --- The include hook --------------------------------------------------------------------------

/// What the includer of one compile keeps for the compile that owns it.
struct IncludeState {
  /// A limit_exceeded or allocation_failed answer of the session: the compile is aborted as far as
  /// shaderc allows, its output is discarded and this error is returned.
  std::optional<terreate::Error> aborted{};
  /// The texts handed to shaderc for failed includes (to recognize their diagnostics).
  std::vector<std::string> failure_texts{};
};

std::string sanitized(std::string_view text) {
  std::string result;
  result.reserve(std::min<std::size_t>(text.size(), 512));
  for (const char c : text.substr(0, 512)) {
    const auto byte = static_cast<unsigned char>(c);
    result.push_back((byte < 0x20U || byte == 0x7fU) ? ' ' : c);
  }
  return result;
}

/// Routes shaderc's include requests through the contract's ShaderIncludeSession: the limits and
/// the include record apply, no file is ever opened. It never throws into shaderc.
class SessionIncluder final : public shaderc::CompileOptions::IncluderInterface {
public:
  SessionIncluder(ShaderIncludeSession &session, IncludeState &state)
      : session_(session), state_(state) {}

  shaderc_include_result *GetInclude(const char *requested_source, shaderc_include_type type,
                                     const char *requesting_source,
                                     std::size_t include_depth) override {
    try {
      return include(requested_source, type, requesting_source, include_depth);
    } catch (...) {
      keep(terreate::Error{make_error_code(ShaderCompileError::allocation_failed),
                           std::string{operation_compile}, "an include ran out of memory"});
      return failure("the include could not be handled");
    }
  }

  void ReleaseInclude(shaderc_include_result *result) override {
    if (result == &fallback_ || result == nullptr)
      return;
    delete static_cast<Holder *>(result->user_data);
  }

private:
  struct Holder {
    std::string name{};
    std::string text{};
    std::vector<std::byte> bytes{};
    shaderc_include_result result{};
  };

  void keep(terreate::Error error) noexcept {
    if (!state_.aborted)
      state_.aborted.emplace(std::move(error));
  }

  shaderc_include_result *include(const char *requested_source, shaderc_include_type type,
                                  const char *requesting_source, std::size_t include_depth) {
    if (state_.aborted)
      return failure("the compile is aborted: an include limit was exceeded");
    ShaderIncludeRequest request;
    request.includer = requesting_source != nullptr ? requesting_source : "";
    request.path = requested_source != nullptr ? requested_source : "";
    request.kind = type == shaderc_include_type_relative ? ShaderIncludeKind::relative
                                                         : ShaderIncludeKind::system;
    request.depth = static_cast<std::uint32_t>(
        std::min<std::size_t>(include_depth, std::numeric_limits<std::uint32_t>::max()));
    auto resolved = session_.resolve(request);
    if (!resolved) {
      const auto &error = resolved.error();
      if (error.code() == make_error_code(ShaderCompileError::limit_exceeded) ||
          error.code() == make_error_code(ShaderCompileError::allocation_failed)) {
        keep(error);
        return failure(error.detail());
      }
      return failure(error.detail());
    }
    auto holder = std::make_unique<Holder>();
    holder->name = std::move(resolved->identity);
    holder->bytes = std::move(resolved->bytes);
    holder->result.source_name = holder->name.c_str();
    holder->result.source_name_length = holder->name.size();
    holder->result.content =
        holder->bytes.empty() ? "" : reinterpret_cast<const char *>(holder->bytes.data());
    holder->result.content_length = holder->bytes.size();
    Holder *raw = holder.release();
    raw->result.user_data = raw;
    return &raw->result;
  }

  /// A failed include: an empty source name and the message as the content (shaderc's convention).
  shaderc_include_result *failure(std::string_view detail) {
    try {
      auto holder = std::make_unique<Holder>();
      holder->text = sanitized(detail);
      state_.failure_texts.push_back(holder->text);
      holder->result.source_name = "";
      holder->result.source_name_length = 0;
      holder->result.content = holder->text.c_str();
      holder->result.content_length = holder->text.size();
      Holder *raw = holder.release();
      raw->result.user_data = raw;
      return &raw->result;
    } catch (const std::exception &) {
      keep(terreate::Error{make_error_code(ShaderCompileError::allocation_failed),
                           std::string{operation_compile}, "an include ran out of memory"});
      fallback_.source_name = "";
      fallback_.source_name_length = 0;
      fallback_.content = "out of memory";
      fallback_.content_length = 13;
      fallback_.user_data = nullptr;
      return &fallback_;
    }
  }

  ShaderIncludeSession &session_;
  IncludeState &state_;
  shaderc_include_result fallback_{};
};

// --- SPIR-V checks -----------------------------------------------------------------------------

/// Whether the module declares an OpEntryPoint of this name. Walks the instruction stream,
/// bounded by the word count; a malformed stream ends the walk. (shaderc compiles HLSL whose entry
/// point does not exist into a module that still declares one of the requested name, around an
/// empty function, and prints a warning: see isMissingEntryWarning.)
bool declaresEntryPoint(std::span<const std::uint32_t> words, std::string_view name) {
  constexpr std::size_t header_words = 5;
  constexpr std::uint32_t op_entry_point = 15;
  std::size_t index = header_words;
  while (index < words.size()) {
    const std::uint32_t instruction = words[index];
    const std::size_t count = instruction >> 16U;
    if (count == 0 || count > words.size() - index)
      return false;
    if ((instruction & 0xffffU) == op_entry_point && count >= 4) {
      // OpEntryPoint <execution model> <function id> <name literal> <interface ids...>
      std::string literal;
      bool terminated = false;
      for (std::size_t word = index + 3; word < index + count && !terminated; ++word) {
        std::array<char, 4> bytes{};
        std::memcpy(bytes.data(), &words[word], sizeof(bytes));
        for (const char c : bytes) {
          if (c == '\0') {
            terminated = true;
            break;
          }
          literal.push_back(c);
        }
      }
      if (terminated && literal == name)
        return true;
    }
    index += count;
  }
  return false;
}

/// glslang's warning for an HLSL entry point that the source does not define.
bool isMissingEntryWarning(const ShaderCompileDiagnostic &diagnostic) {
  return diagnostic.severity == ShaderDiagnosticSeverity::warning &&
         diagnostic.message.find("Entry point not found") != std::string::npos;
}

ShaderCompileDiagnostic entryPointDiagnostic(const ShaderCompileRequest &request) {
  ShaderCompileDiagnostic diagnostic;
  diagnostic.severity = ShaderDiagnosticSeverity::error;
  diagnostic.code = "entry_point_not_found";
  diagnostic.message = "the compiled module declares no entry point named '" +
                       std::string{request.entry_point} + "'";
  if (request.language == ShaderSourceLanguage::glsl && request.entry_point != "main")
    diagnostic.message +=
        " (a GLSL shader's entry point is always 'main': shaderc ignores the name)";
  diagnostic.location.source = std::string{request.name};
  diagnostic.raw_text = diagnostic.message;
  return diagnostic;
}

bool containsAny(const std::string &message, const std::vector<std::string> &texts) {
  return std::ranges::any_of(texts, [&](const std::string &text) {
    return !text.empty() && message.find(text) != std::string::npos;
  });
}

} // namespace

struct ShadercCompiler::Impl {
  explicit Impl(const ShadercCompilerOptions &given) : options(given) {}
  shaderc::Compiler compiler{};
  ShadercCompilerOptions options;
};

ShadercCompiler::ShadercCompiler(ShadercCompilerOptions options) {
  try {
    impl_ = std::make_unique<Impl>(options);
  } catch (const std::exception &) {
    impl_.reset();
  }
}
ShadercCompiler::~ShadercCompiler() = default;
ShadercCompiler::ShadercCompiler(ShadercCompiler &&other) noexcept = default;
ShadercCompiler &ShadercCompiler::operator=(ShadercCompiler &&other) noexcept = default;

bool ShadercCompiler::valid() const noexcept {
  return impl_ != nullptr && impl_->compiler.IsValid();
}

auto ShadercCompiler::backendInfo() -> graphics::ShaderBackendInfo {
  return {"shaderc", versionText()};
}

auto ShadercCompiler::supportedBackendOptions() noexcept -> std::span<const std::string_view> {
  return supported_option_names;
}

namespace {

terreate::Result<ShaderCompileResult> compileChecked(const shaderc::Compiler &compiler,
                                                     const ShadercCompilerOptions &settings,
                                                     const ShaderCompileRequest &request) {
  // The same checks compileShader makes: a direct call gets the same bounds. A failure that is not
  // a limit is wrapped, as compileShader would wrap a code a backend may not return.
  if (auto valid = graphics::validateShaderCompileRequest(request); !valid) {
    const auto &error = valid.error();
    if (error.code() == make_error_code(ShaderCompileError::limit_exceeded))
      return std::unexpected(error);
    return fail(ShaderCompileError::backend_failure,
                "the request is invalid: " + error.code().message() + " (" + error.detail() + ")");
  }

  shaderc::CompileOptions options;
  switch (request.language) {
  case ShaderSourceLanguage::glsl:
    options.SetSourceLanguage(shaderc_source_language_glsl);
    break;
  case ShaderSourceLanguage::hlsl:
    options.SetSourceLanguage(shaderc_source_language_hlsl);
    break;
  case ShaderSourceLanguage::slang:
    return fail(ShaderCompileError::unsupported_language,
                "shaderc compiles GLSL and HLSL, not Slang");
  case ShaderSourceLanguage::wgsl:
    return fail(ShaderCompileError::unsupported_language,
                "shaderc compiles GLSL and HLSL, not WGSL");
  case ShaderSourceLanguage::other:
    return fail(ShaderCompileError::unsupported_language,
                "shaderc compiles GLSL and HLSL, not '" + std::string{request.language_name} + "'");
  }

  const auto kind = kindOf(request.stage);
  if (!kind)
    return fail(ShaderCompileError::unsupported_stage,
                "shaderc has no compile for the stage " + vk::to_string(request.stage));

  const auto environment = vulkanEnvironment(request.target.vulkan_minor);
  if (!environment)
    return fail(ShaderCompileError::unsupported_target,
                "Vulkan 1." + std::to_string(request.target.vulkan_minor) +
                    " is not a target of this shaderc");
  options.SetTargetEnvironment(shaderc_target_env_vulkan, *environment);
  if (request.target.spirv_version_word != 0U) {
    const std::uint32_t word = request.target.spirv_version_word;
    const auto version = spirvVersion(word);
    if (!version || word > maximumSpirvWord())
      return fail(ShaderCompileError::unsupported_target,
                  "the linked shaderc cannot produce SPIR-V " + spirvText(word));
    const std::uint32_t core_maximum = core_spirv_word[request.target.vulkan_minor];
    if (word > core_maximum)
      return fail(ShaderCompileError::unsupported_target,
                  "SPIR-V " + spirvText(word) + " is newer than what Vulkan 1." +
                      std::to_string(request.target.vulkan_minor) + " accepts (up to SPIR-V " +
                      spirvText(core_maximum) +
                      "); a newer version needs an extension that the "
                      "target cannot express");
    options.SetTargetSpirv(*version);
  }

  options.SetOptimizationLevel(optimizationLevel(request.optimization));
  for (const auto &macro : request.macros) {
    const std::string_view value = macro.value.value_or(std::string_view{});
    options.AddMacroDefinition(macro.name.data(), macro.name.size(),
                               value.empty() ? "" : value.data(), value.size());
  }
  auto reports = applyBackendOptions(options, request);

  graphics::ShaderIncludeSession session(request);
  IncludeState include_state;
  options.SetIncluder(std::make_unique<SessionIncluder>(session, include_state));

  const std::string name{request.name};
  const std::string entry{request.entry_point};
  const auto compiled =
      compiler.CompileGlslToSpv(reinterpret_cast<const char *>(request.source.data()),
                                request.source.size(), *kind, name.c_str(), entry.c_str(), options);

  if (include_state.aborted)
    return std::unexpected(*include_state.aborted);

  const auto status = compiled.GetCompilationStatus();
  const std::string message = compiled.GetErrorMessage();

  ShaderCompileResult result;
  result.backend = ShadercCompiler::backendInfo();
  result.options = std::move(reports);
  result.includes = session.takeRecords();

  if (status != shaderc_compilation_status_success &&
      status != shaderc_compilation_status_compilation_error) {
    const std::string text = message.substr(0, 512);
    switch (status) {
    case shaderc_compilation_status_invalid_stage:
      return fail(ShaderCompileError::unsupported_stage, "shaderc rejected the stage: " + text);
    default:
      return fail(ShaderCompileError::backend_failure,
                  "shaderc failed (status " + std::to_string(static_cast<int>(status)) +
                      "): " + text);
    }
  }

  std::vector<std::string_view> sources;
  sources.push_back(request.name);
  for (const auto &record : result.includes) {
    if (!record.resolved.empty())
      sources.emplace_back(record.resolved);
  }
  ShadercMessageLimits limits;
  limits.max_diagnostics = request.limits.max_diagnostics;
  limits.max_text_bytes = settings.max_diagnostic_text_bytes;
  auto parsed = parseShadercMessages(message, sources, limits);
  result.diagnostics = std::move(parsed.diagnostics);
  result.diagnostics_truncated = parsed.truncated;
  result.diagnostics_dropped = parsed.dropped;
  for (auto &diagnostic : result.diagnostics) {
    if (diagnostic.severity == ShaderDiagnosticSeverity::error &&
        containsAny(diagnostic.message, include_state.failure_texts))
      diagnostic.code = "include_failed";
  }

  if (status == shaderc_compilation_status_success) {
    // shaderc's status decides: a line that merely looks like an error does not fail the compile.
    for (auto &diagnostic : result.diagnostics) {
      if (diagnostic.severity == ShaderDiagnosticSeverity::error)
        diagnostic.severity = ShaderDiagnosticSeverity::warning;
    }
    const std::size_t byte_count =
        compiled.GetNumErrors() == 0
            ? static_cast<std::size_t>((compiled.cend() - compiled.cbegin()) *
                                       static_cast<std::ptrdiff_t>(sizeof(std::uint32_t)))
            : 0U;
    const std::size_t word_count = byte_count / sizeof(std::uint32_t);
    if (word_count == 0)
      return fail(ShaderCompileError::backend_failure, "shaderc reported success without SPIR-V");
    if (word_count > request.limits.max_output_words)
      return fail(ShaderCompileError::limit_exceeded,
                  "the SPIR-V is larger than limits.max_output_words");
    const std::span<const std::uint32_t> words{compiled.cbegin(), word_count};
    // The entry point must exist: a missing one is the source's error, which shaderc reports only
    // as a warning for HLSL (see isMissingEntryWarning) and not at all for a GLSL name other than
    // main.
    bool missing_entry = false;
    for (auto &diagnostic : result.diagnostics) {
      if (isMissingEntryWarning(diagnostic)) {
        diagnostic.severity = ShaderDiagnosticSeverity::error;
        diagnostic.code = "entry_point_not_found";
        diagnostic.message = "entry point '" + std::string{request.entry_point} +
                             "' not found: " + diagnostic.message;
        missing_entry = true;
      }
    }
    if (!missing_entry && declaresEntryPoint(words, request.entry_point)) {
      result.succeeded = true;
      result.spirv_words.assign(words.begin(), words.end());
      return result;
    }
    if (!missing_entry)
      result.diagnostics.push_back(entryPointDiagnostic(request));
    result.succeeded = false;
    return result;
  }

  // A source error: at least one error diagnostic, even when the text had none to parse.
  result.succeeded = false;
  if (result.errorCount() == 0) {
    ShaderCompileDiagnostic diagnostic;
    diagnostic.severity = ShaderDiagnosticSeverity::error;
    diagnostic.message = message.empty()
                             ? std::string{"shaderc reported a compilation error without a message"}
                             : message.substr(0, settings.max_diagnostic_text_bytes);
    diagnostic.location.source = name;
    diagnostic.raw_text = message.substr(0, settings.max_diagnostic_text_bytes);
    result.diagnostics.push_back(std::move(diagnostic));
  }
  return result;
}

} // namespace

auto ShadercCompiler::compile(const ShaderCompileRequest &request) const
    -> terreate::Result<ShaderCompileResult> {
  if (!valid())
    return fail(ShaderCompileError::backend_failure, "shaderc could not be initialized");
  try {
    return compileChecked(impl_->compiler, impl_->options, request);
  } catch (const std::bad_alloc &) {
    return fail(ShaderCompileError::allocation_failed, "shaderc ran out of memory");
  } catch (const std::exception &exception) {
    return fail(ShaderCompileError::backend_failure,
                std::string{"shaderc threw: "} + exception.what());
  } catch (...) {
    return fail(ShaderCompileError::backend_failure, "shaderc threw an unknown exception");
  }
}

} // namespace terreate::adapter::graphics_shaderc
