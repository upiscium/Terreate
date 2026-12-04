#ifndef TERREATE_GRAPHICS_SHADER_COMPILER_HPP
#define TERREATE_GRAPHICS_SHADER_COMPILER_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <terreate/core/diagnostics.hpp>
#include <terreate/core/result.hpp>
#include <terreate/graphics/spirv_binary.hpp>

#include <vulkan/vulkan_raii.hpp>

// The shader compiler adapter contract (#261). CPU-only: no Device, no Vulkan call (only the
// shader stage enum is a Vulkan type), no compiler library, no file system. Terreate::Graphics
// ships NO shader compiler: precompiled SPIR-V (spirv_binary.hpp, shader_module.hpp) is the
// first-class path and needs nothing here. See docs/architecture/shader_compiler.md.
namespace terreate::graphics {

/// The failures of the compile contract. Values start at 1; new values are appended.
///
/// The rule that separates them from compile diagnostics: an error in the SHADER SOURCE (syntax,
/// types, a missing `#include` target) is a normal ShaderCompileResult with `succeeded == false`,
/// error diagnostics and no SPIR-V. A failure of the request, the limits, the adapter or the
/// backend itself is a Result error with one of these codes. The one exception is chosen by the
/// caller: with ShaderSourceErrorPolicy::as_error a source error is returned as `compile_failed`.
enum class ShaderCompileError : std::uint8_t {
  /// The request is malformed (empty source or name, bad entry point, bad macro, ...).
  invalid_request = 1,
  /// The backend does not compile this source language.
  unsupported_language,
  /// The backend does not compile this shader stage.
  unsupported_stage,
  /// The backend cannot target this Vulkan / SPIR-V version.
  unsupported_target,
  /// The include resolver is unbound, failed, threw, or returned an unusable answer. Carried by
  /// ShaderIncludeSession errors and by `ShaderCompileDiagnostic::code` ("include_failed");
  /// a backend reports it as a source error with a location, not as a Result error.
  include_failed,
  /// A limit of ShaderCompileLimits was exceeded (source size, output size, include depth,
  /// include count or bytes, macro or option count).
  limit_exceeded,
  /// The backend failed, threw an exception, or returned an error that is not a
  /// ShaderCompileError (that error is wrapped, its text in the detail).
  backend_failure,
  /// The backend returned a result that breaks the contract (see validateShaderCompileResult).
  invalid_result,
  /// compileShader was given an unbound ShaderCompilerView.
  no_backend,
  /// Memory for the request, the result or a copy of it could not be allocated.
  allocation_failed,
  /// The shader source did not compile and the request chose ShaderSourceErrorPolicy::as_error.
  /// Only compileShader returns it (never a backend: a backend that returns it is wrapped as
  /// backend_failure). The detail names the first error diagnostic and the counts; the full
  /// result is reachable through compileShader's `source_error_result` argument.
  compile_failed,
};

/// The category of ShaderCompileError codes (name "terreate.graphics.shader_compiler").
[[nodiscard]] const std::error_category &shader_compile_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(ShaderCompileError error) noexcept;

/// The source language. An open set: `other` plus `ShaderCompileRequest::language_name` names a
/// language only one backend knows. Values start at 1; new values are appended.
enum class ShaderSourceLanguage : std::uint8_t { glsl = 1, hlsl, slang, wgsl, other };

/// A hint of how hard the backend should optimize. A backend may ignore it and MUST then say so
/// in `ShaderCompileResult::options` (name `shader_option_optimization`, status ignored).
enum class ShaderOptimization : std::uint8_t { none = 0, size, performance };

/// The target environment as plain values; the backend maps them to its own enums.
struct ShaderTargetEnvironment {
  /// Vulkan 1.`vulkan_minor`: 0 to 4.
  std::uint32_t vulkan_minor = 3;
  /// The SPIR-V version as the second word of a SPIR-V header holds it (0x00010500 is 1.5):
  /// 1.0 to 1.6. 0 asks for the backend's default for that Vulkan version.
  std::uint32_t spirv_version_word = 0;
};

/// A preprocessor definition: `-DNAME` (no value) or `-DNAME=value`.
struct ShaderMacro {
  std::string_view name{};
  std::optional<std::string_view> value{};
};

/// A backend-specific option, forwarded untouched in request order: the escape hatch for what
/// the contract does not model (a glslang `--client`, a Slang `-profile`). Names and values are
/// the backend's own vocabulary; Graphics never interprets them. Duplicate names are allowed.
struct ShaderBackendOption {
  std::string_view name{};
  std::string_view value{};
};

/// Which `#include` form asked.
enum class ShaderIncludeKind : std::uint8_t {
  /// `#include "path"`: relative to the including source.
  relative = 0,
  /// `#include <path>`: from the application's own search roots.
  system,
};

/// One `#include` the backend asks the application to resolve. All text is borrowed for the
/// call. `path` is untrusted: it comes from the shader source and is neither normalized nor
/// checked for `..`; the application's resolver decides what it may read.
struct ShaderIncludeRequest {
  /// The identity of the including source: `ShaderCompileRequest::name` for the primary
  /// source, else the `identity` the resolver returned for it.
  std::string_view includer{};
  /// The path exactly as written in the directive.
  std::string_view path{};
  ShaderIncludeKind kind = ShaderIncludeKind::relative;
  /// The nesting depth of the include: 1 for an include of the primary source.
  std::uint32_t depth = 1;
  /// The most bytes the resolver may return (the rest of
  /// `ShaderCompileLimits::max_include_bytes`), filled by ShaderIncludeSession.
  std::uint64_t max_bytes = 0;
};

/// What an include resolved to. Owns its bytes.
struct ShaderIncludeResolution {
  /// What the include was resolved to (a file path, a URL, a virtual name): never empty. It
  /// is the `includer` of includes inside it and the `source` of diagnostics located in it.
  std::string identity{};
  std::vector<std::byte> bytes{};
};

/// A small, non-owning, synchronous view of an application-provided include resolver, like
/// asset::ResourceResolverView (Graphics does not depend on Asset, so it has its own). The
/// library never opens a file: every include goes through this callable.
///
/// The bound target (an object with `operator()` or any callable object) is borrowed: it must
/// outlive this view and every call. Binding allocates nothing and takes an object lvalue (not
/// a temporary, not a const object). The target is called as
/// `Result<ShaderIncludeResolution>(const ShaderIncludeRequest &)` on the thread that calls the
/// compiler; it may throw (ShaderIncludeSession turns that into
/// ShaderCompileError::include_failed). It is never called concurrently by one compile.
class ShaderIncludeResolverView {
private:
  using Callback = terreate::Result<ShaderIncludeResolution> (*)(const ShaderIncludeRequest &,
                                                                 void *);

  constexpr ShaderIncludeResolverView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(const ShaderIncludeRequest &request, void *state)
      -> terreate::Result<ShaderIncludeResolution> {
    return std::invoke(*static_cast<Target *>(state), request);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: every include fails with ShaderCompileError::include_failed.
  constexpr ShaderIncludeResolverView() noexcept = default;

  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_invocable_r_v<terreate::Result<ShaderIncludeResolution>, Target &,
                                   const ShaderIncludeRequest &>
  [[nodiscard]] static constexpr ShaderIncludeResolverView bind(Target &target) noexcept {
    return ShaderIncludeResolverView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// Calls the bound resolver as it is (no limit checks: use ShaderIncludeSession). Unbound:
  /// ShaderCompileError::include_failed.
  [[nodiscard]] auto resolve(const ShaderIncludeRequest &request) const
      -> terreate::Result<ShaderIncludeResolution>;
};

/// The bounds of one compile, for hostile input. The defaults suit ordinary shader sources; a
/// zero include depth or count disables includes (every include fails with limit_exceeded).
struct ShaderCompileLimits {
  /// The longest source accepted, in bytes: 1 MiB.
  std::size_t max_source_bytes = std::size_t{1} << 20U;
  /// The most SPIR-V words a successful result may hold: 1 Mi words (4 MiB).
  std::size_t max_output_words = std::size_t{1} << 20U;
  /// The deepest include nesting: 16.
  std::uint32_t max_include_depth = 16;
  /// The most includes resolved in one compile, repeats counted: 256.
  std::uint32_t max_include_count = 256;
  /// The most bytes all resolved includes may total: 8 MiB.
  std::uint64_t max_include_bytes = std::uint64_t{8} << 20U;
  /// The most macros: 256.
  std::size_t max_macros = 256;
  /// The most backend options: 64.
  std::size_t max_backend_options = 64;
  /// The longest name, entry point, macro value, option name or value or include path, in
  /// bytes: 4096.
  std::size_t max_string_bytes = 4096;
  /// The most diagnostics in a result (at least 1): 256. compileShader keeps the errors first.
  std::size_t max_diagnostics = 256;
};

/// What compileShader does with an error in the SHADER SOURCE (a syntax or type error, a missing
/// `#include` target). The default keeps the contract's rule: a source error is plain data.
enum class ShaderSourceErrorPolicy : std::uint8_t {
  /// A source error is a ShaderCompileResult value with `succeeded == false`, error
  /// diagnostics and no SPIR-V (the default).
  in_result = 0,
  /// A source error is a Result error `ShaderCompileError::compile_failed` whose detail
  /// summarizes the first error diagnostic ("source:line:column: message") and the counts. The
  /// diagnostics are still forwarded to the sink, and the complete result is still reachable
  /// through the `source_error_result` argument of compileShader. A succeeded compile (warnings
  /// included) is unaffected.
  as_error,
};

/// A compile request. Everything it points to is borrowed for the duration of the call only: a
/// backend must not keep a pointer into it, and the result owns all its data.
struct ShaderCompileRequest {
  /// The shader source bytes (text; `shaderSourceBytes` views a string).
  std::span<const std::byte> source{};
  /// The identity of the source, used as the `includer` of its includes and in diagnostic
  /// locations (a file name or a virtual name). Not empty; Graphics does not open it.
  std::string_view name{};
  ShaderSourceLanguage language = ShaderSourceLanguage::glsl;
  /// The backend's own name of the language when `language` is `other`; empty otherwise.
  std::string_view language_name{};
  /// Exactly one stage bit.
  vk::ShaderStageFlagBits stage = vk::ShaderStageFlagBits::eVertex;
  std::string_view entry_point = "main";
  ShaderTargetEnvironment target{};
  ShaderOptimization optimization = ShaderOptimization::none;
  std::span<const ShaderMacro> macros{};
  /// How includes are resolved. Unbound: any include fails.
  ShaderIncludeResolverView include_resolver{};
  /// Forwarded untouched, in order.
  std::span<const ShaderBackendOption> backend_options{};
  ShaderCompileLimits limits{};
  /// How compileShader returns a source error (see ShaderSourceErrorPolicy). It applies to every
  /// backend and a backend never sees a different behavior; a direct call of
  /// ShaderCompilerView::compile is unaffected.
  ShaderSourceErrorPolicy source_error_policy = ShaderSourceErrorPolicy::in_result;
};

/// Views the bytes of a string (for example GLSL text) as a shader source.
[[nodiscard]] inline std::span<const std::byte> shaderSourceBytes(std::string_view text) noexcept {
  return std::as_bytes(std::span{text.data(), text.size()});
}

enum class ShaderDiagnosticSeverity : std::uint8_t { error = 1, warning, note };

/// Where in a source a diagnostic applies, like asset::DecodeLocation.
struct ShaderSourceLocation {
  /// The identity of the source the location is in (the request `name` or the identity an
  /// include resolved to). Empty when unknown.
  std::string source{};
  /// 1-based; 0 when unknown.
  std::uint32_t line = 0;
  /// 1-based; 0 when unknown.
  std::uint32_t column = 0;
};

/// One compile diagnostic. Owning, copyable.
struct ShaderCompileDiagnostic {
  ShaderDiagnosticSeverity severity = ShaderDiagnosticSeverity::error;
  /// A stable, machine-readable code of the backend when it has one (`include_failed` for a
  /// failed include); may be empty.
  std::string code{};
  /// The human-readable message. Not empty.
  std::string message{};
  ShaderSourceLocation location{};
  /// The backend's own text for this diagnostic, exactly as it produced it (may be empty).
  std::string raw_text{};
  /// True when `message` already is the backend's formatted line, location included: an
  /// application that prefixes the location itself must not do so again.
  bool message_includes_location = false;
};

/// The backend that produced a result.
struct ShaderBackendInfo {
  /// For example "shaderc". Not empty.
  std::string name{};
  /// The backend's own version text; may be empty.
  std::string version{};
};

/// The names of the settings of the request that every backend reports.
inline constexpr std::string_view shader_option_optimization = "optimization";

enum class ShaderOptionStatus : std::uint8_t { applied = 1, ignored };

/// Whether a setting of the request was honored. A result lists `shader_option_optimization`
/// and every distinct `ShaderBackendOption::name` of the request.
struct ShaderOptionReport {
  std::string name{};
  ShaderOptionStatus status = ShaderOptionStatus::applied;
  /// Why, for an ignored option (may be empty).
  std::string note{};
};

/// One include a compile asked for and what became of it (provenance: the application's hot
/// reload watches `resolved` files).
struct ShaderIncludeRecord {
  std::string includer{};
  std::string path{};
  ShaderIncludeKind kind = ShaderIncludeKind::relative;
  std::uint32_t depth = 1;
  /// The identity the include resolved to; empty when it failed.
  std::string resolved{};
  std::uint64_t size = 0;
  /// A default (empty) code on success, else include_failed, limit_exceeded or
  /// allocation_failed (a failure of the resolver itself is wrapped as include_failed).
  std::error_code outcome{};
};

/// The outcome of one compile that ran. Plain data: nothing is created on a GPU.
struct ShaderCompileResult {
  /// Stated by the backend, never inferred from the diagnostics: a succeeded result holds
  /// SPIR-V and no error diagnostic, a failed one holds no SPIR-V and at least one.
  bool succeeded = false;
  /// The SPIR-V module; empty unless `succeeded`. Header-checked by compileShader.
  std::vector<std::uint32_t> spirv_words{};
  std::vector<ShaderCompileDiagnostic> diagnostics{};
  /// True when diagnostics were dropped (by the backend or by compileShader's cap).
  bool diagnostics_truncated = false;
  std::size_t diagnostics_dropped = 0;
  ShaderBackendInfo backend{};
  std::vector<ShaderOptionReport> options{};
  std::vector<ShaderIncludeRecord> includes{};

  /// The words as a SpirvBinary (an independent copy), ready for createShaderModule. Fails
  /// with the SpirvBinaryError of the header check; always fails when not `succeeded`.
  [[nodiscard]] auto spirv() const -> terreate::Result<SpirvBinary>;
  /// The number of diagnostics with error severity.
  [[nodiscard]] std::size_t errorCount() const noexcept;
};

/// Resolves the includes of ONE compile through the application's resolver and enforces the
/// limits centrally, so no backend re-implements them. A backend builds one from the request
/// and resolves every directive through it.
///
/// Each resolve() call, in this order: fails with limit_exceeded when
/// `max_include_count` includes were already counted (nothing is recorded); fails with
/// invalid_request when `depth` is 0; with limit_exceeded when `depth` exceeds
/// `max_include_depth` (a cycle ends here: the backend passes the including depth plus one);
/// with include_failed when the path is empty, too long, or holds a control character, or no
/// resolver is bound; calls the resolver with `max_bytes` set to the rest of the budget;
/// fails with include_failed when it fails, throws, or returns an empty identity; with
/// limit_exceeded when it returns more than `max_bytes`. Every call that passes the count check
/// leaves a ShaderIncludeRecord. A backend turns include_failed into an error diagnostic located
/// at the directive and limit_exceeded into a Result error.
class ShaderIncludeSession {
public:
  explicit ShaderIncludeSession(const ShaderCompileRequest &request) noexcept;

  [[nodiscard]] auto resolve(const ShaderIncludeRequest &request)
      -> terreate::Result<ShaderIncludeResolution>;

  [[nodiscard]] const std::vector<ShaderIncludeRecord> &records() const noexcept {
    return records_;
  }
  /// Moves the records out (for ShaderCompileResult::includes).
  [[nodiscard]] std::vector<ShaderIncludeRecord> takeRecords() noexcept {
    return std::move(records_);
  }
  [[nodiscard]] std::uint64_t resolvedBytes() const noexcept { return total_bytes_; }

private:
  ShaderIncludeResolverView resolver_;
  ShaderCompileLimits limits_;
  std::vector<ShaderIncludeRecord> records_{};
  std::uint32_t counted_ = 0;
  std::uint64_t total_bytes_ = 0;
};

/// A small, non-owning, synchronous view of an application-provided shader compiler backend,
/// bound like the decoder views of the glTF Adapter. The target is borrowed: it must outlive
/// this view and every call; binding allocates nothing and takes a non-const object lvalue with
/// `compile(const ShaderCompileRequest &) -> Result<ShaderCompileResult>`. The call runs on the
/// calling thread; the view adds no locking, no thread and no queue.
class ShaderCompilerView {
private:
  using Callback = terreate::Result<ShaderCompileResult> (*)(const ShaderCompileRequest &, void *);

  constexpr ShaderCompilerView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(const ShaderCompileRequest &request, void *state)
      -> terreate::Result<ShaderCompileResult> {
    return static_cast<Target *>(state)->compile(request);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: compileShader fails with ShaderCompileError::no_backend. Graphics is
  /// fully usable with it.
  constexpr ShaderCompilerView() noexcept = default;

  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             requires(Target &target, const ShaderCompileRequest &request) {
               { target.compile(request) } -> std::same_as<terreate::Result<ShaderCompileResult>>;
             }
  [[nodiscard]] static constexpr ShaderCompilerView bind(Target &target) noexcept {
    return ShaderCompilerView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// Calls the bound backend as it is, without validation (use compileShader). Only when bound.
  [[nodiscard]] auto compile(const ShaderCompileRequest &request) const
      -> terreate::Result<ShaderCompileResult> {
    return callback_(request, state_);
  }
};

/// Checks a request against its own limits and the field rules (see the architecture page):
/// ShaderCompileError::invalid_request or limit_exceeded. A backend may call it again.
[[nodiscard]] auto validateShaderCompileRequest(const ShaderCompileRequest &request)
    -> terreate::Result<void>;

/// Checks a result against the request it answers: invalid_result (or limit_exceeded for an
/// output above `max_output_words`) when it breaks the contract. Public so that a backend's own
/// tests can use it; compileShader always applies it.
[[nodiscard]] auto validateShaderCompileResult(const ShaderCompileRequest &request,
                                               const ShaderCompileResult &result)
    -> terreate::Result<void>;

/// Forwards every diagnostic of a result to `sink` as a DiagnosticEvent (category
/// "SHADER_COMPILER"; severity error, warning, or info for a note; `source` the backend name;
/// `operation` "compileShader"; `code` the diagnostic code with value 0 when it has one;
/// `context` "source:line:column" when the location is known; one object of type
/// "shader_source" naming the source). Does nothing for an unbound sink. Returns the number
/// of events emitted; an event that cannot be built (out of memory) is dropped. The Result of
/// the compile stays the authority on failure: no event is emitted for a Result error.
std::size_t emitShaderCompileDiagnostics(terreate::DiagnosticSinkView sink,
                                         const ShaderCompileResult &result) noexcept;

/// Compiles on the calling thread through the application's backend: validates the request,
/// calls the backend (an exception becomes ShaderCompileError::backend_failure, or
/// allocation_failed for std::bad_alloc), validates the result, caps its diagnostics at
/// `limits.max_diagnostics` (errors first, order kept), and forwards them to `sink` when it is
/// bound. Creates nothing on a GPU and never reads a file.
///
/// A source error is a Result value with `succeeded == false`, unless
/// `request.source_error_policy` is `as_error`: then it is a `compile_failed` Result error (after
/// the diagnostics were forwarded to `sink`), and when `source_error_result` is not null the
/// complete result (diagnostics, includes, options, backend; no SPIR-V) is moved into it so that
/// no data is lost. `*source_error_result` is left untouched in every other case (a succeeded
/// compile, another error, the `in_result` policy).
[[nodiscard]] auto compileShader(ShaderCompilerView compiler, const ShaderCompileRequest &request,
                                 terreate::DiagnosticSinkView sink = {},
                                 ShaderCompileResult *source_error_result = nullptr)
    -> terreate::Result<ShaderCompileResult>;

} // namespace terreate::graphics

namespace std {
template <> struct is_error_code_enum<terreate::graphics::ShaderCompileError> : true_type {};
} // namespace std

#endif // TERREATE_GRAPHICS_SHADER_COMPILER_HPP
