// #261: the shader compiler adapter contract. The reference backend below is a tiny FAKE compiler
// for tests only (it understands a trivial line format, see FakeCompiler); it proves that the
// contract is implementable without any compiler library. The CPU mode needs no Vulkan device, no
// file system and no display. The `gpu` mode passes the words a compile produced to the existing
// createShaderModule on every usable device, the way the lower-level path in the architecture page
// does.
#include <terreate/core/diagnostics.hpp>
#include <terreate/graphics/shader_compiler.hpp>
#include <terreate/graphics/shader_module.hpp>

#include "gpu_device_loop.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::graphics;

const char *test_name = "graphics.shader_compiler";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

// A compute shader compiled offline with glslangValidator -V -S comp (the fixture of
// graphics.shader_module): the FAKE compiler emits it for `emit`; nothing here compiles at runtime.
// GLSL: #version 450
//       layout(local_size_x=1, local_size_y=1, local_size_z=1) in;
//       void main() {}
constexpr std::array<std::uint32_t, 70> compute_words{
    0x07230203, 0x00010000, 0x0008000b, 0x0000000a, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0005000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x00060010, 0x00000004, 0x00000011,
    0x00000001, 0x00000001, 0x00000001, 0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004,
    0x6e69616d, 0x00000000, 0x00040047, 0x00000009, 0x0000000b, 0x00000019, 0x00020013, 0x00000002,
    0x00030021, 0x00000003, 0x00000002, 0x00040015, 0x00000006, 0x00000020, 0x00000000, 0x00040017,
    0x00000007, 0x00000006, 0x00000003, 0x0004002b, 0x00000006, 0x00000008, 0x00000001, 0x0006002c,
    0x00000007, 0x00000009, 0x00000008, 0x00000008, 0x00000008, 0x00050036, 0x00000002, 0x00000004,
    0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x000100fd, 0x00010038,
};

// --- The contract's shape ---------------------------------------------------------------------
static_assert(std::is_nothrow_default_constructible_v<ShaderCompilerView>);
static_assert(std::is_trivially_copyable_v<ShaderCompilerView>);
static_assert(std::is_trivially_copyable_v<ShaderIncludeResolverView>);
static_assert(std::is_copy_constructible_v<ShaderCompileResult>);
static_assert(std::is_nothrow_move_constructible_v<ShaderCompileResult>);
static_assert(std::is_error_code_enum_v<ShaderCompileError>);
// The produced words reach the existing, explicit ShaderModule creation as a SpirvBinary.
static_assert(std::is_same_v<decltype(createShaderModule(std::declval<const Device &>(),
                                                         std::declval<const SpirvBinary &>())),
                             terreate::Result<ShaderModule>>);
static_assert(std::is_same_v<decltype(std::declval<const ShaderCompileResult &>().spirv()),
                             terreate::Result<SpirvBinary>>);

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

// An enum value outside its declared range, for the validation cases (memcpy keeps the static
// analyzer from rejecting the deliberate out-of-range cast).
template <class Enum> Enum rawEnum(std::uint32_t value) {
  std::underlying_type_t<Enum> raw = static_cast<std::underlying_type_t<Enum>>(value);
  Enum result{};
  std::memcpy(&result, &raw, sizeof result);
  return result;
}

bool contains(const std::string &text, std::string_view needle) {
  return text.find(needle) != std::string::npos;
}

// --- The reference backend (fake) --------------------------------------------------------------
// Source format, one directive per line (anything else is ignored):
//   emit                 the module compiles: emits `compute_words`
//   error|warning|note M a diagnostic at the line
//   eformat M            an error whose message is already formatted (location included)
//   require NAME         an error diagnostic unless the macro NAME is defined
//   #include "p" / <p>   resolve through the include session and process the text
//   throw | throw_unknown | throw_bad_alloc | fail | fail_named   the backend itself breaks
//   fault K              a result that breaks the contract (see below); flood N: N warnings, 1
//   error many N               N warnings (the cap test)
std::string toText(std::span<const std::byte> bytes) {
  std::string text;
  text.reserve(bytes.size());
  for (const std::byte byte : bytes)
    text.push_back(static_cast<char>(byte));
  return text;
}

struct FakeCompiler {
  std::size_t calls = 0;
  std::vector<std::pair<std::string, std::string>> seen_options{};
  std::vector<std::string> seen_macros{};
  std::string seen_entry{};
  ShaderTargetEnvironment seen_target{};

  struct State {
    ShaderCompileResult result{};
    ShaderIncludeSession *session = nullptr;
    const ShaderCompileRequest *request = nullptr;
    bool emitted = false;
    bool stop = false;
    std::optional<terreate::Error> hard_error{};
    std::string fault{};
    std::size_t flood = 0;
  };

  static void diagnose(State &state, ShaderDiagnosticSeverity severity, std::string_view identity,
                       std::uint32_t line, std::string message) {
    ShaderCompileDiagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.message = std::move(message);
    diagnostic.location = {std::string{identity}, line, 1};
    diagnostic.raw_text =
        std::string{identity} + ":" + std::to_string(line) + ": " + diagnostic.message;
    state.result.diagnostics.push_back(std::move(diagnostic));
  }

  struct Where {
    std::string_view identity{};
    std::uint32_t line = 0;
    std::uint32_t depth = 0;
  };

  void process(State &state, std::string_view text, Where where) {
    where.line = 0;
    while (!text.empty() && !state.stop) {
      const auto newline = text.find('\n');
      const std::string_view line = text.substr(0, newline);
      text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
      ++where.line;
      directive(state, line, where);
    }
  }

  void directive(State &state, std::string_view line, const Where &where) {
    const std::string_view identity = where.identity;
    const std::uint32_t line_number = where.line;
    if (line == "emit") {
      state.emitted = true;
    } else if (line.starts_with("error ")) {
      diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number,
               std::string{line.substr(6)});
    } else if (line.starts_with("warning ")) {
      diagnose(state, ShaderDiagnosticSeverity::warning, identity, line_number,
               std::string{line.substr(8)});
    } else if (line.starts_with("note ")) {
      diagnose(state, ShaderDiagnosticSeverity::note, identity, line_number,
               std::string{line.substr(5)});
    } else if (line.starts_with("eformat ")) {
      diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number,
               std::string{identity} + ":" + std::to_string(line_number) +
                   ": error: " + std::string{line.substr(8)});
      state.result.diagnostics.back().message_includes_location = true;
    } else if (line.starts_with("require ")) {
      const std::string_view name = line.substr(8);
      const bool defined = std::ranges::any_of(
          state.request->macros, [&](const ShaderMacro &macro) { return macro.name == name; });
      if (!defined) {
        diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number,
                 "macro " + std::string{name} + " is not defined");
        state.result.diagnostics.back().code = "undefined_macro";
      }
    } else if (line.starts_with("#include ")) {
      include(state, line.substr(9), where);
    } else if (line == "throw") {
      throw std::runtime_error("fake backend exploded");
    } else if (line == "throw_unknown") {
      throw 42; // NOLINT(hicpp-exception-baseclass)
    } else if (line == "throw_bad_alloc") {
      throw std::bad_alloc();
    } else if (line == "fail") {
      state.hard_error.emplace(std::make_error_code(std::errc::io_error), "fake", "disk on fire");
      state.stop = true;
    } else if (line == "fail_include") {
      state.hard_error.emplace(make_error_code(ShaderCompileError::include_failed), "fake",
                               "wrong code");
      state.stop = true;
    } else if (line == "fail_compile_failed") {
      state.hard_error.emplace(make_error_code(ShaderCompileError::compile_failed), "fake",
                               "a backend may not return this");
      state.stop = true;
    } else if (line == "fail_named") {
      state.hard_error.emplace(make_error_code(ShaderCompileError::unsupported_target), "fake",
                               "no such target");
      state.stop = true;
    } else if (line.starts_with("fault ")) {
      state.fault = std::string{line.substr(6)};
    } else if (line.starts_with("flood ")) {
      state.flood = std::stoul(std::string{line.substr(6)});
      for (std::size_t index = 0; index < state.flood; ++index)
        diagnose(state, ShaderDiagnosticSeverity::warning, identity, line_number,
                 "warning " + std::to_string(index));
      diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number, "the last error");
    } else if (line.starts_with("many ")) {
      const auto count = std::stoul(std::string{line.substr(5)});
      for (std::size_t index = 0; index < count; ++index)
        diagnose(state, ShaderDiagnosticSeverity::warning, identity, line_number,
                 "warning " + std::to_string(index));
    }
  }

  void include(State &state, std::string_view rest, const Where &where) {
    const std::string_view identity = where.identity;
    const std::uint32_t line_number = where.line;
    const std::uint32_t depth = where.depth;
    ShaderIncludeKind kind = ShaderIncludeKind::relative;
    char closing = '"';
    if (rest.size() >= 2 && rest.front() == '<') {
      kind = ShaderIncludeKind::system;
      closing = '>';
    } else if (rest.size() < 2 || rest.front() != '"') {
      diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number, "malformed #include");
      return;
    }
    const auto end = rest.find(closing, 1);
    if (end == std::string_view::npos) {
      diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number,
               "unterminated #include");
      return;
    }
    ShaderIncludeRequest asked;
    asked.includer = identity;
    asked.path = rest.substr(1, end - 1);
    asked.kind = kind;
    asked.depth = depth + 1;
    auto resolved = state.session->resolve(asked);
    if (!resolved) {
      if (resolved.error().code() == make_error_code(ShaderCompileError::include_failed)) {
        // The contract: include_failed is a SOURCE error located at the directive...
        diagnose(state, ShaderDiagnosticSeverity::error, identity, line_number,
                 resolved.error().detail());
        state.result.diagnostics.back().code = "include_failed";
        return;
      }
      // ...and anything else (a limit) is a Result error.
      state.hard_error = resolved.error();
      state.stop = true;
      return;
    }
    const std::string text = toText(resolved->bytes);
    process(state, text, {resolved->identity, 0, depth + 1});
  }

  [[nodiscard]] terreate::Result<ShaderCompileResult> compile(const ShaderCompileRequest &request) {
    ++calls;
    seen_options.clear();
    for (const auto &option : request.backend_options)
      seen_options.emplace_back(std::string{option.name}, std::string{option.value});
    seen_macros.clear();
    for (const auto &macro : request.macros)
      seen_macros.emplace_back(std::string{macro.name});
    seen_entry = std::string{request.entry_point};
    seen_target = request.target;

    if (request.language != ShaderSourceLanguage::glsl)
      return std::unexpected(terreate::Error{
          make_error_code(ShaderCompileError::unsupported_language), "fake", "only GLSL"});
    if (request.stage != vk::ShaderStageFlagBits::eVertex &&
        request.stage != vk::ShaderStageFlagBits::eFragment &&
        request.stage != vk::ShaderStageFlagBits::eCompute)
      return std::unexpected(terreate::Error{make_error_code(ShaderCompileError::unsupported_stage),
                                             "fake", "vertex, fragment, compute only"});
    if (request.target.vulkan_minor == 0U)
      return std::unexpected(
          terreate::Error{make_error_code(ShaderCompileError::unsupported_target), "fake",
                          "Vulkan 1.0 is not supported"});

    ShaderIncludeSession session{request};
    State state;
    state.session = &session;
    state.request = &request;
    const std::string text = toText(request.source);
    process(state, text, {request.name, 0, 0});
    if (state.hard_error)
      return std::unexpected(*state.hard_error);

    auto &result = state.result;
    result.backend = {"fake-compiler", "1.0"};
    result.includes = session.takeRecords();
    // Options: only fake.debug is honored; the optimization hint only when it is `none`.
    result.options.push_back(
        {std::string{shader_option_optimization},
         request.optimization == ShaderOptimization::none ? ShaderOptionStatus::applied
                                                          : ShaderOptionStatus::ignored,
         request.optimization == ShaderOptimization::none ? std::string{}
                                                          : "the fake backend never optimizes"});
    if (state.fault != "unreported") {
      for (const auto &option : request.backend_options) {
        const bool known = option.name == "fake.debug";
        result.options.push_back({std::string{option.name},
                                  known ? ShaderOptionStatus::applied : ShaderOptionStatus::ignored,
                                  known ? std::string{} : "unknown to the fake backend"});
      }
    } else {
      result.options.erase(result.options.begin() + 1, result.options.end());
    }
    if (!state.emitted && result.errorCount() == 0U)
      diagnose(state, ShaderDiagnosticSeverity::error, request.name, 0,
               "the source never says emit");
    result.succeeded = state.emitted && result.errorCount() == 0U;
    if (result.succeeded)
      result.spirv_words.assign(compute_words.begin(), compute_words.end());
    applyFault(state);
    return std::move(result);
  }

  static void applyFault(State &state) {
    auto &result = state.result;
    const std::string &fault = state.fault;
    if (fault == "corrupt") {
      result.succeeded = true;
      result.diagnostics.clear();
      result.spirv_words.assign(compute_words.begin(), compute_words.end());
      result.spirv_words[0] = 0xdeadbeefU;
    } else if (fault == "lie") {
      result.succeeded = true;
      result.spirv_words.assign(compute_words.begin(), compute_words.end());
      diagnose(state, ShaderDiagnosticSeverity::error, "x", 1, "an error in a succeeded result");
    } else if (fault == "silent") {
      result.succeeded = false;
      result.spirv_words.clear();
      result.diagnostics.clear();
    } else if (fault == "unnamed") {
      result.backend.name.clear();
    } else if (fault == "spurious_words") {
      result.succeeded = false;
      result.spirv_words.assign(compute_words.begin(), compute_words.end());
      diagnose(state, ShaderDiagnosticSeverity::error, "x", 1, "failed but holds words");
    } else if (fault == "empty_words") {
      result.succeeded = true;
      result.spirv_words.clear();
      result.diagnostics.clear();
    } else if (fault == "no_message") {
      diagnose(state, ShaderDiagnosticSeverity::warning, "x", 1, "");
    } else if (fault == "bad_severity") {
      diagnose(state, ShaderDiagnosticSeverity::warning, "x", 1, "m");
      result.diagnostics.back().severity = rawEnum<ShaderDiagnosticSeverity>(9U);
    } else if (fault == "bad_include_depth") {
      ShaderIncludeRecord record;
      record.depth = 0;
      result.includes.push_back(record);
    }
  }
};

static_assert(std::is_same_v<decltype(ShaderCompilerView::bind(std::declval<FakeCompiler &>())),
                             ShaderCompilerView>);
// A temporary or a const object cannot be bound (the view would dangle or lose constness).
template <class T>
concept BindsCompiler = requires(T &&value) { ShaderCompilerView::bind(value); };
static_assert(BindsCompiler<FakeCompiler>);
static_assert(!BindsCompiler<const FakeCompiler>);
static_assert(!BindsCompiler<int>);

// --- An application-owned include resolver over a map (no files) -----------------------------
struct MemoryIncludes {
  std::map<std::string, std::string, std::less<>> files{};
  std::size_t calls = 0;
  std::uint64_t last_max_bytes = 0;
  std::vector<std::string> includers{};
  bool lie_about_identity = false;

  terreate::Result<ShaderIncludeResolution> operator()(const ShaderIncludeRequest &request) {
    ++calls;
    last_max_bytes = request.max_bytes;
    includers.emplace_back(request.includer);
    const std::string key{request.path};
    if (key == "throws")
      throw std::runtime_error("resolver exploded");
    if (key == "throws_unknown")
      throw 7; // NOLINT(hicpp-exception-baseclass)
    const auto found = files.find(key);
    if (found == files.end())
      return std::unexpected(
          terreate::Error{std::make_error_code(std::errc::no_such_file_or_directory),
                          "MemoryIncludes", "no such include: " + key});
    ShaderIncludeResolution resolution;
    resolution.identity = lie_about_identity ? std::string{} : "mem:" + key;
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
    } catch (const std::bad_alloc &) {
      return;
    }
  }
};

ShaderCompileRequest requestFor(std::string_view text) {
  ShaderCompileRequest request;
  request.source = shaderSourceBytes(text);
  request.name = "shader.glsl";
  request.stage = vk::ShaderStageFlagBits::eCompute;
  return request;
}

// --- Cases -----------------------------------------------------------------------------------
void unboundAndSuccess() {
  // Graphics works without any adapter: an unbound view is a named error, nothing else.
  const ShaderCompilerView none;
  check(!none, "a default view is unbound");
  const auto request = requestFor("emit\n");
  failedWith(compileShader(none, request), ShaderCompileError::no_backend, "unbound view");

  FakeCompiler fake;
  auto view = ShaderCompilerView::bind(fake);
  check(static_cast<bool>(view), "a bound view is bound");
  auto result = compileShader(view, request);
  if (!check(result.has_value(), "a trivial shader compiles"))
    return;
  check(result->succeeded && result->errorCount() == 0 && result->diagnostics.empty(),
        "succeeded without diagnostics");
  check(result->backend.name == "fake-compiler" && result->backend.version == "1.0",
        "backend name and version");
  check(result->spirv_words.size() == compute_words.size() &&
            std::equal(compute_words.begin(), compute_words.end(), result->spirv_words.begin()),
        "the words are the fixture");
  auto binary = result->spirv();
  check(binary.has_value() && binary->wordCount() == compute_words.size() &&
            binary->versionWord() == 0x00010000U,
        "the words pass the SpirvBinary check");
  if (binary) {
    auto bytes = binary->toBytes();
    check(bytes.has_value() && bytes->size() == compute_words.size() * 4U, "serializes");
  }
  check(fake.calls == 1 && fake.seen_entry == "main", "one backend call, default entry point");
  check(result->options.size() == 1 && result->options[0].name == shader_option_optimization &&
            result->options[0].status == ShaderOptionStatus::applied,
        "the optimization hint is reported");
}

void requestValidation() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  const std::string good = "emit\n";
  using E = ShaderCompileError;
  const auto rejects = [&](const ShaderCompileRequest &request, E error, const char *what) {
    const auto before = fake.calls;
    failedWith(compileShader(view, request), error, what);
    check(fake.calls == before, "an invalid request never reaches the backend");
  };

  auto request = requestFor("");
  rejects(request, E::invalid_request, "empty source");
  request = requestFor(good);
  request.limits.max_source_bytes = 3;
  rejects(request, E::limit_exceeded, "source above the limit");
  request = requestFor(good);
  request.name = {};
  rejects(request, E::invalid_request, "empty name");
  const std::string nul_name("a\0b", 3);
  request.name = nul_name;
  rejects(request, E::invalid_request, "NUL in the name");
  request = requestFor(good);
  const std::string long_name(5000, 'n');
  request.name = long_name;
  rejects(request, E::limit_exceeded, "name above max_string_bytes");
  request = requestFor(good);
  request.language = rawEnum<ShaderSourceLanguage>(0);
  rejects(request, E::invalid_request, "unknown language 0");
  request.language = rawEnum<ShaderSourceLanguage>(99);
  rejects(request, E::invalid_request, "unknown language 99");
  request.language = ShaderSourceLanguage::other;
  rejects(request, E::invalid_request, "'other' without a language_name");
  request.language_name = "wgsl-ish";
  failedWith(compileShader(view, request), E::unsupported_language,
             "'other' reaches the backend, which declines it");
  request.language = ShaderSourceLanguage::glsl;
  rejects(request, E::invalid_request, "a language_name for a named language");
  request = requestFor(good);
  request.stage = rawEnum<vk::ShaderStageFlagBits>(0x11U);
  rejects(request, E::invalid_request, "two stage bits");
  request.stage = rawEnum<vk::ShaderStageFlagBits>(0U);
  rejects(request, E::invalid_request, "no stage bit");
  request = requestFor(good);
  request.entry_point = {};
  rejects(request, E::invalid_request, "empty entry point");
  const std::string nul_entry("m\0n", 3);
  request.entry_point = nul_entry;
  rejects(request, E::invalid_request, "NUL in the entry point");
  request = requestFor(good);
  request.target.vulkan_minor = 5;
  rejects(request, E::invalid_request, "Vulkan 1.5");
  request = requestFor(good);
  request.target.spirv_version_word = 0x00010700U;
  rejects(request, E::invalid_request, "SPIR-V 1.7");
  request.target.spirv_version_word = 0x00020000U;
  rejects(request, E::invalid_request, "SPIR-V 2.0");
  request.target.spirv_version_word = 0x00010601U;
  rejects(request, E::invalid_request, "SPIR-V version word with a low byte");
  request.target.spirv_version_word = 0x00010500U;
  check(compileShader(view, request).has_value(), "SPIR-V 1.5 is accepted");
  request = requestFor(good);
  request.optimization = rawEnum<ShaderOptimization>(7U);
  rejects(request, E::invalid_request, "unknown optimization");
  request = requestFor(good);
  request.limits.max_diagnostics = 0;
  rejects(request, E::invalid_request, "zero max_diagnostics");

  // Macros.
  request = requestFor(good);
  const std::array<ShaderMacro, 1> bad_name{{{"1BAD", std::nullopt}}};
  request.macros = bad_name;
  rejects(request, E::invalid_request, "macro name starting with a digit");
  const std::array<ShaderMacro, 1> dashed{{{"A-B", std::nullopt}}};
  request.macros = dashed;
  rejects(request, E::invalid_request, "macro name with a dash");
  const std::array<ShaderMacro, 1> empty_name{{{"", std::nullopt}}};
  request.macros = empty_name;
  rejects(request, E::invalid_request, "empty macro name");
  const std::array<ShaderMacro, 2> twice{
      {{"A", std::nullopt}, {"A", std::optional<std::string_view>{"1"}}}};
  request.macros = twice;
  rejects(request, E::invalid_request, "a macro defined twice");
  const std::string nul_value("1\0"
                              "2",
                              3);
  const std::array<ShaderMacro, 1> newline_macro{
      {{"A", std::optional<std::string_view>{"1\n#define X"}}}};
  request.macros = newline_macro;
  rejects(request, E::invalid_request, "a newline in a macro value (directive injection)");
  const std::array<ShaderMacro, 1> nul_macro{{{"A", std::optional<std::string_view>{nul_value}}}};
  request.macros = nul_macro;
  rejects(request, E::invalid_request, "NUL in a macro value");
  std::vector<std::string> names;
  names.reserve(5);
  for (int index = 0; index < 5; ++index)
    names.push_back("M" + std::to_string(index));
  std::vector<ShaderMacro> many;
  many.reserve(5);
  for (const auto &name : names)
    many.push_back({name, std::nullopt});
  request.macros = many;
  request.limits.max_macros = 4;
  rejects(request, E::limit_exceeded, "more macros than the limit");
  request.limits.max_macros = 5;
  check(compileShader(view, request).has_value(), "macros at the limit are accepted");
  check(fake.seen_macros.size() == 5, "the backend saw the macros");

  // Backend options.
  request = requestFor(good);
  const std::array<ShaderBackendOption, 1> nameless{{{"", "v"}}};
  request.backend_options = nameless;
  rejects(request, E::invalid_request, "an option without a name");
  const std::array<ShaderBackendOption, 1> nul_option{{{"a", nul_value}}};
  request.backend_options = nul_option;
  rejects(request, E::invalid_request, "NUL in an option value");
  const std::array<ShaderBackendOption, 3> options{{{"x", "1"}, {"y", "2"}, {"x", "3"}}};
  request.backend_options = options;
  request.limits.max_backend_options = 2;
  rejects(request, E::limit_exceeded, "more options than the limit");
  request.limits.max_backend_options = 3;
  check(compileShader(view, request).has_value(), "options at the limit, duplicates allowed");
}

void sourceErrorVersusBackendFailure() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);

  // A syntax error in the source is a normal result: succeeded false, error diagnostics with a
  // location, no SPIR-V. It is a Result VALUE, not a Result error.
  auto request = requestFor("note first\nerror undeclared identifier\nwarning unused\nemit\n");
  auto result = compileShader(view, request);
  if (check(result.has_value(), "a source error is a Result value") && result) {
    check(!result->succeeded, "the compile did not succeed");
    check(result->spirv_words.empty(), "no SPIR-V");
    check(!result->spirv().has_value(), "spirv() of a failed result fails");
    check(result->diagnostics.size() == 3 && result->errorCount() == 1, "three diagnostics");
    const auto &error = result->diagnostics[1];
    check(error.severity == ShaderDiagnosticSeverity::error &&
              error.message == "undeclared identifier" && error.location.source == "shader.glsl" &&
              error.location.line == 2 && error.location.column == 1 &&
              error.raw_text == "shader.glsl:2: undeclared identifier" &&
              !error.message_includes_location,
          "the error diagnostic is structured");
    check(result->diagnostics[0].severity == ShaderDiagnosticSeverity::note &&
              result->diagnostics[2].severity == ShaderDiagnosticSeverity::warning,
          "note and warning severities");
  }

  // A warning alone does not fail a compile, and `succeeded` is the backend's statement.
  result = compileShader(view, requestFor("warning careful\nemit\n"));
  check(result && result->succeeded && result->diagnostics.size() == 1 && result->errorCount() == 0,
        "warnings do not fail a compile");
  result = compileShader(view, requestFor("note nothing to emit\n"));
  check(result && !result->succeeded && result->errorCount() == 1 &&
            result->diagnostics.back().code.empty(),
        "no error from the source, but the backend states the failure with its own error");
  result = compileShader(view, requestFor("eformat bad token\n"));
  check(result && result->diagnostics.size() == 1 &&
            result->diagnostics[0].message_includes_location &&
            contains(result->diagnostics[0].message, "shader.glsl:1: error: bad token"),
        "a pre-formatted message is flagged");

  // A failure of the backend is a Result error with a named code.
  const auto before = fake.calls;
  failedWith(compileShader(view, requestFor("fail_named\n")),
             ShaderCompileError::unsupported_target,
             "a named backend error passes through unchanged");
  auto foreign = compileShader(view, requestFor("fail\n"));
  if (failedWith(foreign, ShaderCompileError::backend_failure, "a foreign error is wrapped"))
    check(contains(foreign.error().detail(), "disk on fire"), "the original text is kept");
  check(fake.calls == before + 2, "both reached the backend");

  failedWith(compileShader(view, requestFor("fail_include\n")), ShaderCompileError::backend_failure,
             "a code a backend may not return is wrapped");
  request = requestFor("emit\n");
  request.target.vulkan_minor = 0;
  failedWith(compileShader(view, request), ShaderCompileError::unsupported_target,
             "the backend declines the target");
  request = requestFor("emit\n");
  request.stage = vk::ShaderStageFlagBits::eMeshEXT;
  failedWith(compileShader(view, request), ShaderCompileError::unsupported_stage,
             "the backend declines the stage");
  request = requestFor("emit\n");
  request.language = ShaderSourceLanguage::hlsl;
  failedWith(compileShader(view, request), ShaderCompileError::unsupported_language,
             "the backend declines the language");
}

void sourceErrorPolicy() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  RecordingSink recorder;
  const auto sink = terreate::DiagnosticSinkView::bind(recorder);
  auto request = requestFor("warning careful\nerror undeclared identifier\nnote hint\n");

  // The default policy is in_result: unchanged behavior, a failed result value.
  check(request.source_error_policy == ShaderSourceErrorPolicy::in_result,
        "the default policy is in_result");
  auto in_result = compileShader(view, request);
  check(in_result && !in_result->succeeded && in_result->errorCount() == 1,
        "in_result: a source error is a failed result value");

  // as_error: a compile_failed Result error whose detail summarizes the first error.
  request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  auto as_error = compileShader(view, request, sink);
  if (failedWith(as_error, ShaderCompileError::compile_failed, "as_error: compile_failed")) {
    check(contains(as_error.error().detail(), "shader.glsl:2:1: undeclared identifier") &&
              contains(as_error.error().detail(), "1 error(s), 1 warning(s)"),
          "as_error: the detail names the first error with its location and the counts");
    check(as_error.error().context() == "compileShader", "as_error: the operation is named");
  }
  check(recorder.events.size() == 3, "as_error: the diagnostics are still forwarded to the sink");

  // The full result is reachable through the out argument, and nothing else touches it.
  ShaderCompileResult kept;
  recorder.events.clear();
  as_error = compileShader(view, request, sink, &kept);
  failedWith(as_error, ShaderCompileError::compile_failed, "as_error with an out result");
  check(!kept.succeeded && kept.spirv_words.empty() && kept.diagnostics.size() == 3 &&
            kept.errorCount() == 1 && kept.backend.name == "fake-compiler" &&
            !kept.options.empty() && recorder.events.size() == 3,
        "as_error: the complete result is moved into the out argument");
  ShaderCompileResult untouched;
  untouched.backend.name = "marker";
  auto ok = compileShader(view, requestFor("warning w\nemit\n"), sink, &untouched);
  check(ok && ok->succeeded && untouched.backend.name == "marker",
        "a succeeded compile leaves the out argument alone");
  request.source_error_policy = ShaderSourceErrorPolicy::in_result;
  in_result = compileShader(view, request, sink, &untouched);
  check(in_result && !in_result->succeeded && untouched.backend.name == "marker",
        "the in_result policy leaves the out argument alone");

  // A succeeded compile with the as_error policy, warnings included, is still a value.
  auto success_request = requestFor("warning w\nemit\n");
  success_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  ok = compileShader(view, success_request);
  check(ok && ok->succeeded && ok->diagnostics.size() == 1, "as_error: a warning is not an error");

  // The other failures keep their codes; the summary of a located include error.
  success_request = requestFor("fail_named\n");
  success_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  failedWith(compileShader(view, success_request, sink, &untouched),
             ShaderCompileError::unsupported_target, "as_error: a backend error keeps its code");
  check(untouched.backend.name == "marker", "another error leaves the out argument alone");
  success_request = requestFor("note only\n");
  success_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  auto synthesized = compileShader(view, success_request);
  if (failedWith(synthesized, ShaderCompileError::compile_failed, "a synthesized error"))
    check(contains(synthesized.error().detail(), "1 error(s)"), "the synthesized error is counted");

  auto wrapped_request = requestFor("fail_compile_failed\n");
  wrapped_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  failedWith(compileShader(view, wrapped_request), ShaderCompileError::backend_failure,
             "a backend cannot return compile_failed: it is wrapped");
  // An invalid policy value is an invalid request, and a backend cannot return compile_failed.
  auto bad = requestFor("emit\n");
  bad.source_error_policy = rawEnum<ShaderSourceErrorPolicy>(7);
  failedWith(compileShader(view, bad), ShaderCompileError::invalid_request,
             "an unknown source error policy");

  // A very long message is cut in the summary and kept whole in the result.
  const std::string long_text = "error " + std::string(2000, 'x') + "\n";
  auto long_request = requestFor(long_text);
  long_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
  ShaderCompileResult full;
  auto long_error = compileShader(view, long_request, {}, &full);
  if (failedWith(long_error, ShaderCompileError::compile_failed, "long message")) {
    check(long_error.error().detail().size() < 700, "the summary is bounded");
    check(full.diagnostics.size() == 1 && full.diagnostics[0].message.size() == 2000,
          "the full message stays in the result");
  }
}

void exceptionMapping() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  auto standard = compileShader(view, requestFor("throw\n"));
  if (failedWith(standard, ShaderCompileError::backend_failure, "std::exception"))
    check(contains(standard.error().detail(), "fake backend exploded"), "what() is in the detail");
  failedWith(compileShader(view, requestFor("throw_unknown\n")),
             ShaderCompileError::backend_failure, "a non-std exception");
  failedWith(compileShader(view, requestFor("throw_bad_alloc\n")),
             ShaderCompileError::allocation_failed, "bad_alloc");
}

void includes() {
  FakeCompiler fake;
  MemoryIncludes files;
  files.files["common.glsl"] = "warning from common\n";
  files.files["nested/deep.glsl"] = "#include \"common.glsl\"\nemit\n";
  files.files["a.glsl"] = "#include \"b.glsl\"\n";
  files.files["b.glsl"] = "#include \"a.glsl\"\n";
  files.files["self.glsl"] = "#include \"self.glsl\"\n";
  files.files["big.glsl"] = std::string(1000, '\n');
  const auto view = ShaderCompilerView::bind(fake);
  auto request = requestFor("#include \"nested/deep.glsl\"\n#include <common.glsl>\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);

  auto result = compileShader(view, request);
  if (check(result.has_value(), "includes resolve through the hook") && result) {
    check(result->succeeded, "the shader with includes compiled");
    check(result->includes.size() == 3, "three includes recorded (nested counted)");
    if (result->includes.size() == 3) {
      const auto &first = result->includes[0];
      check(first.includer == "shader.glsl" && first.path == "nested/deep.glsl" &&
                first.resolved == "mem:nested/deep.glsl" && first.depth == 1 &&
                first.kind == ShaderIncludeKind::relative && !first.outcome &&
                first.size == files.files["nested/deep.glsl"].size(),
            "first include record");
      const auto &second = result->includes[1];
      check(second.includer == "mem:nested/deep.glsl" && second.path == "common.glsl" &&
                second.depth == 2,
            "the nested include's includer is the resolved identity");
      check(result->includes[2].kind == ShaderIncludeKind::system, "<> is the system kind");
    }
    check(result->diagnostics.size() == 2 &&
              result->diagnostics[0].location.source == "mem:common.glsl" &&
              result->diagnostics[0].location.line == 1,
          "a diagnostic is located in the resolved include");
  }
  check(files.calls == 3, "the hook ran three times");
  check(files.last_max_bytes == request.limits.max_include_bytes -
                                    files.files["common.glsl"].size() -
                                    files.files["nested/deep.glsl"].size(),
        "max_bytes is the rest of the budget");

  // A cycle ends at the depth limit with a limit_exceeded Result error.
  files.calls = 0;
  request = requestFor("#include \"a.glsl\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  request.limits.max_include_depth = 5;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded, "include cycle");
  check(files.calls == 5, "the cycle stopped at the depth limit");
  request = requestFor("#include \"self.glsl\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded, "self include");

  // The count limit, repeats counted.
  files.calls = 0;
  request =
      requestFor("#include \"common.glsl\"\n#include \"common.glsl\"\n#include \"common.glsl\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  request.limits.max_include_count = 2;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded, "include count");
  check(files.calls == 2, "the hook is not called past the count limit");
  request.limits.max_include_count = 0;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "zero includes disables them");
  request.limits.max_include_count = 8;
  request.limits.max_include_depth = 0;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "zero depth disables includes");

  // The byte budget: refused after the hook returned too much.
  request = requestFor("#include \"big.glsl\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  request.limits.max_include_bytes = 999;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded, "include bytes");
  check(files.last_max_bytes == 999, "the hook is told the budget");

  // include_failed is a SOURCE error with a location, never a Result error.
  const auto failing = [&](std::string_view text, const char *what, bool bind_resolver = true) {
    auto failing_request = requestFor(text);
    if (bind_resolver)
      failing_request.include_resolver = ShaderIncludeResolverView::bind(files);
    auto outcome = compileShader(view, failing_request);
    if (!check(outcome.has_value(), what) || !outcome)
      return;
    check(!outcome->succeeded && outcome->diagnostics.size() >= 1 &&
              outcome->diagnostics[0].code == "include_failed" &&
              outcome->diagnostics[0].location.line == 1,
          what);
  };
  failing("#include \"missing.glsl\"\n", "a missing include");
  failing("#include \"throws\"\n", "a resolver that throws");
  failing("#include \"throws_unknown\"\n", "a resolver that throws a non-std exception");
  failing("#include \"common.glsl\"\n", "no resolver bound", false);
  files.lie_about_identity = true;
  failing("#include \"common.glsl\"\n", "an empty resolved identity");
  files.lie_about_identity = false;
  failing("#include \"\"\n", "an empty include path");
  failing(std::string("#include \"a\x01"
                      "b\"\n"),
          "a control character in the path");
  const std::string long_path = "#include \"" + std::string(5000, 'p') + "\"\n";
  failing(long_path, "a path above max_string_bytes");
  result = compileShader(view, requestFor("#include nonsense\n"));
  check(result && !result->succeeded && result->diagnostics[0].code.empty() &&
            result->includes.empty(),
        "a malformed directive is the backend's own error, not an include failure");

  // The failed include's record carries the outcome.
  request = requestFor("#include \"missing.glsl\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  result = compileShader(view, request);
  check(result && result->includes.size() == 1 &&
            result->includes[0].outcome == make_error_code(ShaderCompileError::include_failed) &&
            result->includes[0].resolved.empty() &&
            result->diagnostics[0].message.find("no such include") != std::string::npos,
        "a failed include is recorded with its outcome and the resolver's text");

  // The session on its own: depth 0 is invalid.
  ShaderIncludeSession session{request};
  ShaderIncludeRequest zero;
  zero.path = "common.glsl";
  zero.depth = 0;
  failedWith(session.resolve(zero), ShaderCompileError::invalid_request, "depth 0");
  check(session.records().empty(), "an invalid call leaves no record");
  check(!ShaderIncludeResolverView{}.resolve(zero).has_value(), "an unbound resolver view fails");
}

void optionsForwarding() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  auto request = requestFor("emit\n");
  const std::array<ShaderBackendOption, 4> options{
      {{"fake.debug", "on"}, {"vendor.flag", ""}, {"-O", "s"}, {"vendor.flag", "again"}}};
  request.backend_options = options;
  request.optimization = ShaderOptimization::performance;
  request.entry_point = "entry_main";
  request.target = {4, 0x00010600U};
  const std::array<ShaderMacro, 2> macros{
      {{"A", std::nullopt}, {"B", std::optional<std::string_view>{"2"}}}};
  request.macros = macros;
  auto result = compileShader(view, request);
  if (!check(result.has_value(), "options compile") || !result)
    return;
  check(fake.seen_options.size() == 4 && fake.seen_options[0].first == "fake.debug" &&
            fake.seen_options[1].first == "vendor.flag" && fake.seen_options[2].first == "-O" &&
            fake.seen_options[3] == std::pair<std::string, std::string>{"vendor.flag", "again"},
        "backend options are forwarded in order, duplicates included");
  check(fake.seen_entry == "entry_main" && fake.seen_target.vulkan_minor == 4 &&
            fake.seen_target.spirv_version_word == 0x00010600U,
        "entry point and target are forwarded");
  const auto status = [&](std::string_view name) {
    for (const auto &report : result->options)
      if (report.name == name)
        return report.status;
    return rawEnum<ShaderOptionStatus>(0U);
  };
  check(status(shader_option_optimization) == ShaderOptionStatus::ignored,
        "the ignored optimization hint is reported");
  check(status("fake.debug") == ShaderOptionStatus::applied, "an applied option is reported");
  check(status("vendor.flag") == ShaderOptionStatus::ignored &&
            status("-O") == ShaderOptionStatus::ignored,
        "ignored options are reported");
  check(result->options[0].note == "the fake backend never optimizes", "the ignore reason");

  // A backend that does not report an option breaks the contract.
  request = requestFor("fault unreported\nemit\n");
  request.backend_options = options;
  failedWith(compileShader(view, request), ShaderCompileError::invalid_result,
             "unreported backend options");
}

void resultValidation() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  const auto invalid = [&](const char *fault, const char *what) {
    const std::string source = std::string("emit\nfault ") + fault + "\n";
    failedWith(compileShader(view, requestFor(source)), ShaderCompileError::invalid_result, what);
  };
  invalid("corrupt", "SPIR-V with a bad magic");
  invalid("lie", "succeeded with an error diagnostic");
  invalid("silent", "failed with no diagnostics");
  invalid("unnamed", "no backend name");
  invalid("spurious_words", "failed with SPIR-V");
  invalid("empty_words", "succeeded with no SPIR-V");
  invalid("no_message", "a diagnostic without a message");
  invalid("bad_severity", "a diagnostic with an unknown severity");
  invalid("bad_include_depth", "an include record with depth 0");

  auto request = requestFor("emit\n");
  request.limits.max_output_words = compute_words.size() - 1;
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "output above the limit");
  request.limits.max_output_words = compute_words.size();
  check(compileShader(view, request).has_value(), "output at the limit");

  // validateShaderCompileResult is usable on its own by a backend's tests.
  ShaderCompileResult result;
  result.backend.name = "x";
  result.options.push_back(
      {std::string{shader_option_optimization}, ShaderOptionStatus::applied, {}});
  check(!validateShaderCompileResult(request, result).has_value(),
        "a failed result without an error diagnostic is invalid");
  result.diagnostics.push_back({ShaderDiagnosticSeverity::error, "", "boom", {}, "", false});
  check(validateShaderCompileResult(request, result).has_value(),
        "a failed result with an error is valid");
}

void diagnosticsCap() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  auto request = requestFor("flood 10\n");
  request.limits.max_diagnostics = 4;
  auto result = compileShader(view, request);
  if (!check(result.has_value(), "a flood compiles") || !result)
    return;
  check(result->diagnostics.size() == 4 && result->diagnostics_truncated &&
            result->diagnostics_dropped == 7,
        "diagnostics are capped and the drop is counted");
  check(result->errorCount() == 1 && result->diagnostics[3].message == "the last error",
        "the error survives the cap even when it came last; order is kept");
  check(result->diagnostics[0].message == "warning 0" &&
            result->diagnostics[2].message == "warning 2",
        "the first warnings fill the rest");

  request = requestFor("many 300\nemit\n");
  result = compileShader(view, request);
  check(result && result->diagnostics.size() == 256 && result->diagnostics_dropped == 44 &&
            result->succeeded,
        "the default cap is 256 and does not fail a compile");
  request.limits.max_diagnostics = 1000;
  result = compileShader(view, request);
  check(result && result->diagnostics.size() == 300 && !result->diagnostics_truncated,
        "a higher cap keeps all");
}

void diagnosticsForwarding() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  RecordingSink recorder;
  const auto sink = terreate::DiagnosticSinkView::bind(recorder);
  auto request = requestFor("note n\nwarning w\nerror e\nrequire X\n");

  // No sink: nothing is emitted (and nothing crashes).
  auto quiet = compileShader(view, request);
  check(quiet.has_value() && recorder.events.empty(), "no sink, no events");
  check(emitShaderCompileDiagnostics({}, *quiet) == 0, "an unbound sink emits nothing");

  auto result = compileShader(view, request, sink);
  if (!check(result.has_value(), "compile with a sink") || !result)
    return;
  check(recorder.events.size() == 4 && result->diagnostics.size() == 4, "one event per diagnostic");
  if (recorder.events.size() != 4)
    return;
  const auto &note = recorder.events[0];
  check(note.severity == terreate::DiagnosticSeverity::info && note.categories.size() == 1 &&
            note.categories[0] == "SHADER_COMPILER" && note.source == "fake-compiler" &&
            note.operation == "compileShader" && !note.code && note.message == "n" &&
            note.context == "shader.glsl:1:1",
        "a note is an info event");
  check(recorder.events[1].severity == terreate::DiagnosticSeverity::warning &&
            recorder.events[2].severity == terreate::DiagnosticSeverity::error,
        "warning and error severities");
  const auto &coded = recorder.events[3];
  check(coded.code && coded.code->name == "undefined_macro" && coded.code->value == 0 &&
            coded.objects.size() == 1 && coded.objects[0].type == "shader_source" &&
            coded.objects[0].name == "shader.glsl" && coded.objects[0].id == "shader.glsl",
        "the code and the source object");

  // Events own their data: they outlive the result.
  result = std::unexpected(terreate::Error{make_error_code(ShaderCompileError::no_backend)});
  check(recorder.events[3].message == "macro X is not defined", "events are owning values");

  // A Result error emits no event; an invalid request does not either.
  recorder.events.clear();
  failedWith(compileShader(view, requestFor("fail_named\n"), sink),
             ShaderCompileError::unsupported_target, "error with a sink");
  failedWith(compileShader(view, requestFor(""), sink), ShaderCompileError::invalid_request,
             "invalid request with a sink");
  check(recorder.events.empty(), "no events for a Result error");

  // Location parts that are unknown are left out of the context.
  ShaderCompileResult handmade;
  handmade.backend.name = "hand";
  handmade.diagnostics.push_back({ShaderDiagnosticSeverity::error, "", "no place", {}, "", false});
  handmade.diagnostics.push_back(
      {ShaderDiagnosticSeverity::warning, "c", "file only", {"inc.glsl", 0, 0}, "", false});
  handmade.diagnostics.push_back(
      {ShaderDiagnosticSeverity::warning, "c", "line only", {"inc.glsl", 7, 0}, "", false});
  check(emitShaderCompileDiagnostics(sink, handmade) == 3 && recorder.events.size() == 3 &&
            recorder.events[0].context.empty() && recorder.events[0].objects.empty() &&
            recorder.events[1].context == "inc.glsl" && recorder.events[2].context == "inc.glsl:7",
        "partial locations");
}

void hostileInputs() {
  FakeCompiler fake;
  const auto view = ShaderCompilerView::bind(fake);
  // Binary garbage, NUL bytes, invalid UTF-8 and very long lines are the backend's input, not
  // the contract's trouble: the compile returns a value and does not crash.
  std::string garbage;
  for (int index = 0; index < 4096; ++index)
    garbage.push_back(static_cast<char>((index * 131 + 7) & 0xff));
  garbage.append("\nemit\n");
  auto result = compileShader(view, requestFor(garbage));
  check(result.has_value(), "binary garbage does not break the contract");
  const std::string with_nul = std::string("emit\n") + std::string(1, '\0') + "\nerror after nul\n";
  result = compileShader(view, requestFor(with_nul));
  check(result && !result->succeeded, "NUL bytes in the source reach the backend");
  const std::string long_line = "error " + std::string(std::size_t{1} << 18U, 'x') + "\n";
  result = compileShader(view, requestFor(long_line));
  check(result && result->diagnostics.size() == 1 &&
            result->diagnostics[0].message.size() == (1U << 18U),
        "a very long line");

  // Many includes of the same file, each within limits, end at the count limit.
  MemoryIncludes files;
  files.files["x.glsl"] = "\n";
  std::string many_includes;
  for (int index = 0; index < 1000; ++index)
    many_includes += "#include \"x.glsl\"\n";
  auto request = requestFor(many_includes);
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded, "1000 includes");
  check(files.calls == 256, "the default include count is 256");

  // A deep chain of distinct files ends at the default depth (16).
  for (int index = 0; index < 40; ++index)
    files.files["c" + std::to_string(index)] = "#include \"c" + std::to_string(index + 1) + "\"\n";
  files.calls = 0;
  request = requestFor("#include \"c0\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  failedWith(compileShader(view, request), ShaderCompileError::limit_exceeded,
             "a deep include chain");
  check(files.calls == 16, "the default include depth is 16");

  // Hostile include paths reach the hook as written: the library neither opens nor normalizes.
  files.files["../../etc/passwd"] = "emit\n";
  request = requestFor("#include \"../../etc/passwd\"\n");
  request.include_resolver = ShaderIncludeResolverView::bind(files);
  result = compileShader(view, request);
  check(result && result->succeeded && result->includes.size() == 1 &&
            result->includes[0].path == "../../etc/passwd",
        "the path is passed untouched to the application's hook");

  // Defaults of the limits.
  const ShaderCompileLimits defaults;
  check(defaults.max_source_bytes == (1U << 20U) && defaults.max_output_words == (1U << 20U) &&
            defaults.max_include_depth == 16 && defaults.max_include_count == 256 &&
            defaults.max_include_bytes == (8ULL << 20U) && defaults.max_macros == 256 &&
            defaults.max_backend_options == 64 && defaults.max_string_bytes == 4096 &&
            defaults.max_diagnostics == 256,
        "documented default limits");
}

void determinism() {
  const std::string text = "warning a\nwarning b\nerror c\nnote d\n";
  FakeCompiler first;
  FakeCompiler second;
  const auto request = requestFor(text);
  const auto a = compileShader(ShaderCompilerView::bind(first), request);
  const auto b = compileShader(ShaderCompilerView::bind(second), request);
  const auto c = compileShader(ShaderCompilerView::bind(first), request);
  const auto same = [](const terreate::Result<ShaderCompileResult> &x,
                       const terreate::Result<ShaderCompileResult> &y) {
    if (!x || !y || x->diagnostics.size() != y->diagnostics.size() ||
        x->succeeded != y->succeeded || x->spirv_words != y->spirv_words)
      return false;
    for (std::size_t index = 0; index < x->diagnostics.size(); ++index) {
      const auto &p = x->diagnostics[index];
      const auto &q = y->diagnostics[index];
      if (p.message != q.message || p.severity != q.severity ||
          p.location.line != q.location.line || p.raw_text != q.raw_text)
        return false;
    }
    return true;
  };
  check(same(a, b) && same(a, c), "the same request gives the same diagnostics in the same order");
}

void errorCategory() {
  const auto code = make_error_code(ShaderCompileError::include_failed);
  check(std::string_view{code.category().name()} == "terreate.graphics.shader_compiler",
        "category name");
  for (int value = 1; value <= static_cast<int>(ShaderCompileError::compile_failed); ++value)
    check(!code.category().message(value).empty() &&
              code.category().message(value) != "unknown shader compile error",
          "every error has a message");
  check(code.category().message(0) == "unknown shader compile error", "an unknown value");
  const std::error_code implicit = ShaderCompileError::no_backend;
  check(implicit == make_error_code(ShaderCompileError::no_backend), "implicit std::error_code");
}

int cpuTest() {
  unboundAndSuccess();
  requestValidation();
  sourceErrorVersusBackendFailure();
  sourceErrorPolicy();
  exceptionMapping();
  includes();
  optionsForwarding();
  resultValidation();
  diagnosticsCap();
  diagnosticsForwarding();
  hostileInputs();
  determinism();
  errorCategory();
  if (failures != 0)
    return EXIT_FAILURE;
  std::printf("%s: cpu=PASS\n", test_name);
  return EXIT_SUCCESS;
}

// The words of a compile go through the existing explicit ShaderModule creation:
//   auto result = compileShader(view, request);          // CPU, plain data
//   auto binary = result->spirv();                       // header check, independent copy
//   auto module = createShaderModule(device, *binary);   // the only GPU step, the app's call
gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  FakeCompiler fake;
  const auto request = requestFor("emit\n");
  auto result = compileShader(ShaderCompilerView::bind(fake), request);
  if (!check(result.has_value() && result->succeeded, "gpu: compile"))
    return gpu_loop::DeviceOutcome::failed;
  check(fake.calls == 1, "gpu: the compile did not need the device");
  auto binary = result->spirv();
  if (!check(binary.has_value(), "gpu: spirv()"))
    return gpu_loop::DeviceOutcome::failed;
  auto module = createShaderModule(run.device, *binary);
  if (!check(module.has_value(), "gpu: createShaderModule accepts the compiled words"))
    return gpu_loop::DeviceOutcome::failed;
  const auto *configuration = module->configuration();
  check(module->valid() && configuration != nullptr &&
            configuration->code_size_bytes == compute_words.size() * sizeof(std::uint32_t) &&
            configuration->spirv_version_word == 0x00010000U,
        "gpu: the module holds exactly the compiled words");
  return failures == 0 ? gpu_loop::DeviceOutcome::passed : gpu_loop::DeviceOutcome::failed;
}

int gpuTest() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "shader-compiler-gpu", "terreate-shader-compiler"}, exercise);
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
