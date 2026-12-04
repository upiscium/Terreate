#include <terreate/graphics/shader_compiler.hpp>

#include <algorithm>
#include <bit>
#include <exception>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace terreate::graphics {
namespace {

constexpr std::string_view operation_validate_request = "validateShaderCompileRequest";
constexpr std::string_view operation_validate_result = "validateShaderCompileResult";
constexpr std::string_view operation_compile = "compileShader";
constexpr std::string_view operation_include = "ShaderIncludeSession::resolve";

class ShaderCompileErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.graphics.shader_compiler"; }
  std::string message(int value) const override {
    switch (static_cast<ShaderCompileError>(value)) {
    case ShaderCompileError::invalid_request:
      return "invalid shader compile request";
    case ShaderCompileError::unsupported_language:
      return "shader source language not supported by the backend";
    case ShaderCompileError::unsupported_stage:
      return "shader stage not supported by the backend";
    case ShaderCompileError::unsupported_target:
      return "shader target environment not supported by the backend";
    case ShaderCompileError::include_failed:
      return "shader include could not be resolved";
    case ShaderCompileError::limit_exceeded:
      return "shader compile limit exceeded";
    case ShaderCompileError::backend_failure:
      return "shader compiler backend failure";
    case ShaderCompileError::invalid_result:
      return "shader compiler backend returned an invalid result";
    case ShaderCompileError::no_backend:
      return "no shader compiler backend is bound";
    case ShaderCompileError::allocation_failed:
      return "shader compile allocation failed";
    case ShaderCompileError::compile_failed:
      return "shader source did not compile";
    }
    return "unknown shader compile error";
  }
};

auto fail(ShaderCompileError error, std::string_view operation, std::string detail) {
  return std::unexpected(
      terreate::Error{make_error_code(error), std::string{operation}, std::move(detail)});
}

bool hasNul(std::string_view text) noexcept { return text.find('\0') != std::string_view::npos; }

bool isIdentifierStart(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}
bool isIdentifierPart(char c) noexcept { return isIdentifierStart(c) || (c >= '0' && c <= '9'); }

bool hasControlCharacter(std::string_view text) noexcept {
  return std::ranges::any_of(text, [](char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte < 0x20U || byte == 0x7fU;
  });
}

bool validSpirvVersionWord(std::uint32_t word) noexcept {
  const std::uint32_t major = (word >> 16U) & 0xffU;
  const std::uint32_t minor = (word >> 8U) & 0xffU;
  return major == 1U && minor <= 6U && (word & 0xff0000ffU) == 0U;
}

/// A text field: no NUL, at most `limit` bytes, and not empty when `required`.
[[nodiscard]] terreate::Result<void> checkText(std::string_view text, const char *what,
                                               std::size_t limit, bool required) {
  if (required && text.empty())
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                std::string{what} + " must not be empty");
  if (hasNul(text) || hasControlCharacter(text))
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                std::string{what} + " must not contain a NUL byte or a control character");
  if (text.size() > limit)
    return fail(ShaderCompileError::limit_exceeded, operation_validate_request,
                std::string{what} + " is longer than limits.max_string_bytes");
  return {};
}

[[nodiscard]] terreate::Result<void> checkMacros(const ShaderCompileRequest &request) {
  const auto &limits = request.limits;
  if (request.macros.size() > limits.max_macros)
    return fail(ShaderCompileError::limit_exceeded, operation_validate_request,
                "more macros than limits.max_macros");
  std::vector<std::string_view> names;
  names.reserve(request.macros.size());
  for (const auto &macro : request.macros) {
    if (auto text = checkText(macro.name, "macro name", limits.max_string_bytes, true); !text)
      return text;
    if (!isIdentifierStart(macro.name.front()) ||
        !std::ranges::all_of(macro.name, isIdentifierPart))
      return fail(ShaderCompileError::invalid_request, operation_validate_request,
                  "macro name is not an identifier");
    if (auto text = checkText(macro.value.value_or(std::string_view{}), "macro value",
                              limits.max_string_bytes, false);
        !text)
      return text;
    names.push_back(macro.name);
  }
  std::ranges::sort(names);
  if (std::ranges::adjacent_find(names) != names.end())
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "a macro is defined twice");
  return {};
}

[[nodiscard]] terreate::Result<void> checkBackendOptions(const ShaderCompileRequest &request) {
  const auto &limits = request.limits;
  if (request.backend_options.size() > limits.max_backend_options)
    return fail(ShaderCompileError::limit_exceeded, operation_validate_request,
                "more backend options than limits.max_backend_options");
  for (const auto &option : request.backend_options) {
    if (auto text = checkText(option.name, "backend option name", limits.max_string_bytes, true);
        !text)
      return text;
    if (auto text = checkText(option.value, "backend option value", limits.max_string_bytes, false);
        !text)
      return text;
  }
  return {};
}

[[nodiscard]] terreate::Result<void> checkTarget(const ShaderTargetEnvironment &target) {
  if (target.vulkan_minor > 4U)
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "target.vulkan_minor must be 0 to 4");
  if (target.spirv_version_word != 0U && !validSpirvVersionWord(target.spirv_version_word))
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "target.spirv_version_word must be 0 or a SPIR-V 1.0 to 1.6 version word");
  return {};
}

[[nodiscard]] bool knownSeverity(ShaderDiagnosticSeverity severity) noexcept {
  return severity == ShaderDiagnosticSeverity::error ||
         severity == ShaderDiagnosticSeverity::warning ||
         severity == ShaderDiagnosticSeverity::note;
}

[[nodiscard]] bool reported(const ShaderCompileResult &result, std::string_view name) noexcept {
  return std::ranges::any_of(result.options,
                             [&](const ShaderOptionReport &report) { return report.name == name; });
}

[[nodiscard]] terreate::Result<void> checkDiagnostics(const ShaderCompileResult &result) {
  for (const auto &diagnostic : result.diagnostics) {
    if (!knownSeverity(diagnostic.severity))
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "a diagnostic has an unknown severity");
    if (diagnostic.message.empty())
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "a diagnostic has an empty message");
  }
  return {};
}

[[nodiscard]] terreate::Result<void> checkOptions(const ShaderCompileRequest &request,
                                                  const ShaderCompileResult &result) {
  for (const auto &report : result.options) {
    if (report.name.empty() || (report.status != ShaderOptionStatus::applied &&
                                report.status != ShaderOptionStatus::ignored))
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "an option report has an empty name or an unknown status");
  }
  if (!reported(result, shader_option_optimization))
    return fail(ShaderCompileError::invalid_result, operation_validate_result,
                "the result does not report the optimization hint as applied or ignored");
  for (const auto &option : request.backend_options) {
    if (!reported(result, option.name))
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "the result does not report backend option '" + std::string{option.name} +
                      "' as applied or ignored");
  }
  return {};
}

[[nodiscard]] terreate::Result<void> checkIncludes(const ShaderCompileRequest &request,
                                                   const ShaderCompileResult &result) {
  if (result.includes.size() > request.limits.max_include_count)
    return fail(ShaderCompileError::invalid_result, operation_validate_result,
                "the result records more includes than limits.max_include_count");
  for (const auto &record : result.includes) {
    if (record.depth == 0U || record.depth > request.limits.max_include_depth)
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "an include record has a depth outside 1..limits.max_include_depth");
  }
  return {};
}

/// Keeps at most `cap` diagnostics: every error first (in order), then the others (in order).
void capDiagnostics(ShaderCompileResult &result, std::size_t cap) {
  auto &all = result.diagnostics;
  if (all.size() <= cap)
    return;
  const auto errors =
      static_cast<std::size_t>(std::ranges::count_if(all, [](const ShaderCompileDiagnostic &d) {
        return d.severity == ShaderDiagnosticSeverity::error;
      }));
  const std::size_t keep_errors = std::min(errors, cap);
  const std::size_t keep_others = cap - keep_errors;
  std::vector<ShaderCompileDiagnostic> kept;
  kept.reserve(cap);
  std::size_t errors_kept = 0;
  std::size_t others_kept = 0;
  for (auto &diagnostic : all) {
    const bool is_error = diagnostic.severity == ShaderDiagnosticSeverity::error;
    if (is_error && errors_kept < keep_errors) {
      ++errors_kept;
      kept.push_back(std::move(diagnostic));
    } else if (!is_error && others_kept < keep_others) {
      ++others_kept;
      kept.push_back(std::move(diagnostic));
    }
  }
  result.diagnostics_dropped += all.size() - kept.size();
  result.diagnostics_truncated = true;
  all = std::move(kept);
}

[[nodiscard]] terreate::Result<ShaderCompileResult>
callBackend(ShaderCompilerView compiler, const ShaderCompileRequest &request) {
  try {
    return compiler.compile(request);
  } catch (const std::bad_alloc &) {
    return fail(ShaderCompileError::allocation_failed, operation_compile,
                "the backend ran out of memory");
  } catch (const std::exception &exception) {
    return fail(ShaderCompileError::backend_failure, operation_compile,
                std::string{"the backend threw: "} + exception.what());
  } catch (...) {
    return fail(ShaderCompileError::backend_failure, operation_compile,
                "the backend threw an unknown exception");
  }
}

/// Source "name:line:column", with the parts that are unknown left out.
std::string locationContext(const ShaderSourceLocation &location) {
  if (location.source.empty())
    return {};
  std::string context = location.source;
  if (location.line != 0U) {
    context += ':';
    context += std::to_string(location.line);
    if (location.column != 0U) {
      context += ':';
      context += std::to_string(location.column);
    }
  }
  return context;
}

terreate::DiagnosticSeverity eventSeverity(ShaderDiagnosticSeverity severity) noexcept {
  switch (severity) {
  case ShaderDiagnosticSeverity::error:
    return terreate::DiagnosticSeverity::error;
  case ShaderDiagnosticSeverity::warning:
    return terreate::DiagnosticSeverity::warning;
  case ShaderDiagnosticSeverity::note:
    break;
  }
  return terreate::DiagnosticSeverity::info;
}

} // namespace

const std::error_category &shader_compile_error_category() noexcept {
  static const ShaderCompileErrorCategory category;
  return category;
}
std::error_code make_error_code(ShaderCompileError error) noexcept {
  return {static_cast<int>(error), shader_compile_error_category()};
}

auto ShaderIncludeResolverView::resolve(const ShaderIncludeRequest &request) const
    -> terreate::Result<ShaderIncludeResolution> {
  if (callback_ == nullptr)
    return fail(ShaderCompileError::include_failed, operation_include,
                "no include resolver is bound");
  return callback_(request, state_);
}

auto ShaderCompileResult::spirv() const -> terreate::Result<SpirvBinary> {
  return SpirvBinary::fromWords(spirv_words);
}

std::size_t ShaderCompileResult::errorCount() const noexcept {
  return static_cast<std::size_t>(
      std::ranges::count_if(diagnostics, [](const ShaderCompileDiagnostic &d) {
        return d.severity == ShaderDiagnosticSeverity::error;
      }));
}

ShaderIncludeSession::ShaderIncludeSession(const ShaderCompileRequest &request) noexcept
    : resolver_(request.include_resolver), limits_(request.limits) {}

auto ShaderIncludeSession::resolve(const ShaderIncludeRequest &request)
    -> terreate::Result<ShaderIncludeResolution> {
  if (counted_ >= limits_.max_include_count)
    return fail(ShaderCompileError::limit_exceeded, operation_include,
                "more includes than limits.max_include_count");
  if (request.depth == 0U)
    return fail(ShaderCompileError::invalid_request, operation_include,
                "an include depth starts at 1");
  if (request.depth > limits_.max_include_depth)
    return fail(
        ShaderCompileError::limit_exceeded, operation_include,
        "include nesting deeper than limits.max_include_depth (an include cycle ends here)");
  ++counted_;

  ShaderIncludeRecord record;
  try {
    record.includer = std::string{request.includer};
    record.path = std::string{request.path};
    record.kind = request.kind;
    record.depth = request.depth;
  } catch (const std::bad_alloc &) {
    return fail(ShaderCompileError::allocation_failed, operation_include,
                "cannot record the include");
  }
  const auto finish = [&](ShaderCompileError error,
                          std::string detail) -> terreate::Result<ShaderIncludeResolution> {
    record.outcome = make_error_code(error);
    try {
      records_.push_back(std::move(record));
    } catch (const std::bad_alloc &) {
      return fail(ShaderCompileError::allocation_failed, operation_include,
                  "cannot record the include");
    }
    return fail(error, operation_include, std::move(detail));
  };

  if (request.path.empty() || request.path.size() > limits_.max_string_bytes ||
      hasControlCharacter(request.path))
    return finish(ShaderCompileError::include_failed,
                  "the include path is empty, too long or holds a control character");
  if (!resolver_)
    return finish(ShaderCompileError::include_failed, "no include resolver is bound");

  const std::uint64_t remaining = limits_.max_include_bytes - total_bytes_;
  ShaderIncludeRequest asked = request;
  asked.max_bytes = remaining;
  terreate::Result<ShaderIncludeResolution> resolved = fail(
      ShaderCompileError::include_failed, operation_include, "the include resolver did not run");
  try {
    resolved = resolver_.resolve(asked);
  } catch (const std::bad_alloc &) {
    return finish(ShaderCompileError::allocation_failed, "the include resolver ran out of memory");
  } catch (const std::exception &exception) {
    return finish(ShaderCompileError::include_failed,
                  std::string{"the include resolver threw: "} + exception.what());
  } catch (...) {
    return finish(ShaderCompileError::include_failed,
                  "the include resolver threw an unknown exception");
  }
  if (!resolved) {
    const auto &error = resolved.error();
    return finish(ShaderCompileError::include_failed,
                  std::string{"the include resolver failed: "} + error.code().category().name() +
                      ": " + error.code().message() +
                      (error.detail().empty() ? std::string{} : " (" + error.detail() + ")"));
  }
  if (resolved->identity.size() > limits_.max_string_bytes ||
      hasControlCharacter(resolved->identity))
    return finish(
        ShaderCompileError::include_failed,
        "the include resolver returned an identity that is too long or holds a control character");
  if (resolved->identity.empty())
    return finish(ShaderCompileError::include_failed,
                  "the include resolver returned an empty identity");
  if (resolved->bytes.size() > remaining)
    return finish(ShaderCompileError::limit_exceeded,
                  "the include is larger than the rest of limits.max_include_bytes");

  total_bytes_ += resolved->bytes.size();
  record.resolved = resolved->identity;
  record.size = resolved->bytes.size();
  try {
    records_.push_back(std::move(record));
  } catch (const std::bad_alloc &) {
    return fail(ShaderCompileError::allocation_failed, operation_include,
                "cannot record the include");
  }
  return resolved;
}

auto validateShaderCompileRequest(const ShaderCompileRequest &request) -> terreate::Result<void> {
  const auto &limits = request.limits;
  if (limits.max_diagnostics == 0U)
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "limits.max_diagnostics must be at least 1");
  if (request.source.empty())
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "the source is empty");
  if (request.source.size() > limits.max_source_bytes)
    return fail(ShaderCompileError::limit_exceeded, operation_validate_request,
                "the source is larger than limits.max_source_bytes");
  if (auto text = checkText(request.name, "name", limits.max_string_bytes, true); !text)
    return text;
  const auto language = static_cast<std::uint8_t>(request.language);
  if (language < static_cast<std::uint8_t>(ShaderSourceLanguage::glsl) ||
      language > static_cast<std::uint8_t>(ShaderSourceLanguage::other))
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "unknown source language");
  if (auto text = checkText(request.language_name, "language_name", limits.max_string_bytes,
                            request.language == ShaderSourceLanguage::other);
      !text)
    return text;
  if (request.language != ShaderSourceLanguage::other && !request.language_name.empty())
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "language_name is only for the language 'other'");
  if (!std::has_single_bit(static_cast<std::uint32_t>(request.stage)))
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "stage must be exactly one shader stage bit");
  if (auto text = checkText(request.entry_point, "entry_point", limits.max_string_bytes, true);
      !text)
    return text;
  if (auto target = checkTarget(request.target); !target)
    return target;
  if (static_cast<std::uint8_t>(request.optimization) >
      static_cast<std::uint8_t>(ShaderOptimization::performance))
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "unknown optimization level");
  if (static_cast<std::uint8_t>(request.source_error_policy) >
      static_cast<std::uint8_t>(ShaderSourceErrorPolicy::as_error))
    return fail(ShaderCompileError::invalid_request, operation_validate_request,
                "unknown source error policy");
  if (auto macros = checkMacros(request); !macros)
    return macros;
  return checkBackendOptions(request);
}

auto validateShaderCompileResult(const ShaderCompileRequest &request,
                                 const ShaderCompileResult &result) -> terreate::Result<void> {
  if (result.backend.name.empty())
    return fail(ShaderCompileError::invalid_result, operation_validate_result,
                "the result names no backend");
  if (auto diagnostics = checkDiagnostics(result); !diagnostics)
    return diagnostics;
  if (auto options = checkOptions(request, result); !options)
    return options;
  if (auto includes = checkIncludes(request, result); !includes)
    return includes;
  const auto errors = result.errorCount();
  if (result.succeeded) {
    if (result.spirv_words.empty())
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "a succeeded result holds no SPIR-V");
    if (result.spirv_words.size() > request.limits.max_output_words)
      return fail(ShaderCompileError::limit_exceeded, operation_validate_result,
                  "the SPIR-V is larger than limits.max_output_words");
    if (errors != 0U)
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "a succeeded result holds an error diagnostic");
    if (const auto header = SpirvBinary::fromWords(result.spirv_words); !header)
      return fail(ShaderCompileError::invalid_result, operation_validate_result,
                  "the SPIR-V fails the header check: " + header.error().code().message());
    return {};
  }
  if (!result.spirv_words.empty())
    return fail(ShaderCompileError::invalid_result, operation_validate_result,
                "a failed result holds SPIR-V");
  if (errors == 0U)
    return fail(ShaderCompileError::invalid_result, operation_validate_result,
                "a failed result holds no error diagnostic");
  return {};
}

std::size_t emitShaderCompileDiagnostics(terreate::DiagnosticSinkView sink,
                                         const ShaderCompileResult &result) noexcept {
  if (!sink)
    return 0;
  std::size_t emitted = 0;
  for (const auto &diagnostic : result.diagnostics) {
    try {
      terreate::DiagnosticEvent event;
      event.severity = eventSeverity(diagnostic.severity);
      event.categories = {"SHADER_COMPILER"};
      event.source = result.backend.name;
      event.operation = std::string{operation_compile};
      if (!diagnostic.code.empty())
        event.code = terreate::DiagnosticCode{diagnostic.code, 0};
      event.message = diagnostic.message;
      event.context = locationContext(diagnostic.location);
      if (!diagnostic.location.source.empty())
        event.objects.push_back(terreate::DiagnosticObject{
            diagnostic.location.source, "shader_source", diagnostic.location.source});
      sink.emit(event);
      ++emitted;
    } catch (const std::exception &) {
      continue;
    }
  }
  return emitted;
}

namespace {

/// The detail of a compile_failed error: the first error diagnostic (errors come first after the
/// cap) as "source:line:column: message" and the counts. The message is cut at 512 bytes: the
/// full text stays in the result.
std::string sourceErrorSummary(const ShaderCompileResult &result) {
  constexpr std::size_t max_message_bytes = 512;
  std::string summary;
  const auto first = std::ranges::find_if(result.diagnostics, [](const ShaderCompileDiagnostic &d) {
    return d.severity == ShaderDiagnosticSeverity::error;
  });
  if (first != result.diagnostics.end()) {
    const std::string where = locationContext(first->location);
    if (!where.empty()) {
      summary += where;
      summary += ": ";
    }
    summary += first->message.substr(0, max_message_bytes);
    if (first->message.size() > max_message_bytes)
      summary += "...";
  }
  const std::size_t warnings =
      static_cast<std::size_t>(std::ranges::count_if(result.diagnostics, [](const auto &d) {
        return d.severity == ShaderDiagnosticSeverity::warning;
      }));
  summary += " (";
  summary += std::to_string(result.errorCount());
  summary += " error(s), ";
  summary += std::to_string(warnings);
  summary += " warning(s)";
  if (result.diagnostics_truncated) {
    summary += ", ";
    summary += std::to_string(result.diagnostics_dropped);
    summary += " diagnostic(s) dropped";
  }
  summary += ")";
  return summary;
}

terreate::Result<ShaderCompileResult>
compileShaderChecked(ShaderCompilerView compiler, const ShaderCompileRequest &request,
                     terreate::DiagnosticSinkView sink, ShaderCompileResult *source_error_result) {
  if (!compiler)
    return fail(ShaderCompileError::no_backend, operation_compile,
                "bind a ShaderCompilerView, or use precompiled SPIR-V");
  if (auto valid = validateShaderCompileRequest(request); !valid)
    return std::unexpected(valid.error());

  auto produced = callBackend(compiler, request);
  if (!produced) {
    const auto &error = produced.error();
    // A backend may return only these named codes; the others (include_failed is a source error,
    // invalid_result and no_backend are compileShader's own words) are wrapped like a foreign
    // error.
    if (error.code().category() == shader_compile_error_category() &&
        (error.code() == make_error_code(ShaderCompileError::unsupported_language) ||
         error.code() == make_error_code(ShaderCompileError::unsupported_stage) ||
         error.code() == make_error_code(ShaderCompileError::unsupported_target) ||
         error.code() == make_error_code(ShaderCompileError::limit_exceeded) ||
         error.code() == make_error_code(ShaderCompileError::backend_failure) ||
         error.code() == make_error_code(ShaderCompileError::allocation_failed)))
      return produced;
    return fail(ShaderCompileError::backend_failure, operation_compile,
                std::string{"the backend failed: "} + error.code().category().name() + ": " +
                    error.code().message() +
                    (error.detail().empty() ? std::string{} : " (" + error.detail() + ")"));
  }
  if (auto valid = validateShaderCompileResult(request, *produced); !valid)
    return std::unexpected(valid.error());
  try {
    capDiagnostics(*produced, request.limits.max_diagnostics);
  } catch (const std::bad_alloc &) {
    return fail(ShaderCompileError::allocation_failed, operation_compile,
                "cannot cap the diagnostics");
  }
  emitShaderCompileDiagnostics(sink, *produced);
  if (!produced->succeeded && request.source_error_policy == ShaderSourceErrorPolicy::as_error) {
    auto detail = sourceErrorSummary(*produced);
    if (source_error_result != nullptr)
      *source_error_result = std::move(*produced);
    return fail(ShaderCompileError::compile_failed, operation_compile, std::move(detail));
  }
  return produced;
}

} // namespace

auto compileShader(ShaderCompilerView compiler, const ShaderCompileRequest &request,
                   terreate::DiagnosticSinkView sink, ShaderCompileResult *source_error_result)
    -> terreate::Result<ShaderCompileResult> {
  try {
    return compileShaderChecked(compiler, request, sink, source_error_result);
  } catch (const std::bad_alloc &) {
    return fail(ShaderCompileError::allocation_failed, operation_compile, "out of memory");
  } catch (const std::exception &exception) {
    return fail(ShaderCompileError::backend_failure, operation_compile,
                std::string{"unexpected exception: "} + exception.what());
  }
}

} // namespace terreate::graphics
