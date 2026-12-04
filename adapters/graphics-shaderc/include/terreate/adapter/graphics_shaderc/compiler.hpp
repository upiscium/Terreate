#ifndef TERREATE_ADAPTER_GRAPHICS_SHADERC_COMPILER_HPP
#define TERREATE_ADAPTER_GRAPHICS_SHADERC_COMPILER_HPP

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

#include <terreate/core/result.hpp>
#include <terreate/graphics/shader_compiler.hpp>

// The shaderc backend (#521) of Graphics' shader compiler contract (#261): compiles GLSL and HLSL
// to SPIR-V on the calling thread. shaderc is a PRIVATE backend: no shaderc header is included
// here and a consumer links nothing but this component. See
// docs/architecture/graphics_shaderc.md for the mapping of the request, the supported backend
// options and the parsing of shaderc's messages.
namespace terreate::adapter::graphics_shaderc {

/// How the backend object is built. Everything about one compile (stage, entry point, target,
/// optimization, macros, includes, limits, backend options) comes from the ShaderCompileRequest,
/// not from here.
struct ShadercCompilerOptions {
  /// The longest `message` or `raw_text` of one diagnostic, in bytes: 8 KiB. A longer text is cut
  /// and ends with "...". Bounds the memory spent on a hostile shader that makes the compiler
  /// print a very long line (the number of diagnostics is bounded by the request's
  /// `limits.max_diagnostics`).
  std::size_t max_diagnostic_text_bytes = std::size_t{8} << 10U;
};

/// The shaderc compiler backend. Bind it with `ShaderCompilerView::bind(compiler)`.
///
/// Move-only; the constructor initializes shaderc (`shaderc_compiler_initialize`), `compile`
/// never does. `valid()` is false when that failed (out of memory); `compile` then fails with
/// `ShaderCompileError::backend_failure`.
///
/// Thread safety: `compile` is const and the object keeps no state that a compile changes. shaderc
/// documents (shaderc.h, `shaderc_compile_into_spv`) that a compile "may be safely called from
/// multiple threads without explicit synchronization" on one compiler object, so concurrent
/// `compile` calls on ONE object are allowed. Each call has its own options, includer, include
/// session and result. What is NOT synchronized: the include resolver and the diagnostic sink of a
/// request (the application's callables; one compile calls the resolver from its own thread only),
/// and moving or destroying the object while a compile runs.
class ShadercCompiler {
public:
  explicit ShadercCompiler(ShadercCompilerOptions options = {});
  ~ShadercCompiler();
  ShadercCompiler(ShadercCompiler &&other) noexcept;
  ShadercCompiler &operator=(ShadercCompiler &&other) noexcept;
  ShadercCompiler(const ShadercCompiler &) = delete;
  ShadercCompiler &operator=(const ShadercCompiler &) = delete;

  /// False when shaderc could not be initialized or the object was moved from.
  [[nodiscard]] bool valid() const noexcept;

  /// Compiles one request (see the architecture page for the mapping). A source error is a
  /// ShaderCompileResult with `succeeded == false`; the only Result errors are
  /// `unsupported_language`, `unsupported_stage`, `unsupported_target`, `limit_exceeded`,
  /// `backend_failure` and `allocation_failed`. Call it through `compileShader` (which validates
  /// the request and the result, caps the diagnostics and forwards them to a sink); a direct call
  /// is valid and applies the same limits that the backend checks itself.
  [[nodiscard]] auto compile(const graphics::ShaderCompileRequest &request) const
      -> terreate::Result<graphics::ShaderCompileResult>;

  /// The backend name ("shaderc") and the text `compile` reports as the version: shaderc has no
  /// run-time version call, so it is the SPIR-V version and revision the linked library produces
  /// ("spirv 1.6 revision 1").
  [[nodiscard]] static auto backendInfo() -> graphics::ShaderBackendInfo;

  /// The option names `backend_options` understands (each takes a boolean value: empty, 1, true,
  /// on, yes or 0, false, off, no). Any other name is reported ignored.
  [[nodiscard]] static auto supportedBackendOptions() noexcept -> std::span<const std::string_view>;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace terreate::adapter::graphics_shaderc

#endif // TERREATE_ADAPTER_GRAPHICS_SHADERC_COMPILER_HPP
