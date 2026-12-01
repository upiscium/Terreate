#ifndef TERREATE_ADAPTER_GRAPHICS_SPIRV_REFLECT_REFLECT_HPP
#define TERREATE_ADAPTER_GRAPHICS_SPIRV_REFLECT_REFLECT_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <system_error>

#include <terreate/core/result.hpp>
#include <terreate/graphics/shader_reflection.hpp>
#include <terreate/graphics/spirv_binary.hpp>

namespace terreate::adapter::graphics_spirv_reflect {

enum class SpirvReflectError : std::uint8_t {
  /// The SpirvBinary is invalid (moved-from) or the words are not a SPIR-V binary at all
  /// (the SpirvBinary header checks failed).
  invalid_binary = 1,
  /// A bound of ReflectionLimits was exceeded; nothing was truncated.
  limit_exceeded,
  /// The SPIRV-Tools validator rejected the module (truncated, structurally broken, bad id
  /// references, ...); the error's detail is its message. Reflection runs only on valid SPIR-V.
  invalid_spirv,
  /// The module is valid but the reflection backend cannot handle a construct of it. Constructs
  /// that merely are not described are findings of a successful result instead.
  unsupported_spirv,
  out_of_memory,
  /// The backend reported something that is neither input's nor memory's fault (internal error).
  backend_failure,
};

[[nodiscard]] auto spirv_reflect_error_category() noexcept -> const std::error_category &;
[[nodiscard]] auto make_error_code(SpirvReflectError error) noexcept -> std::error_code;

/// SPIR-V is hostile input: these bounds are checked before any backend runs (words, id bound)
/// or on what it returns (the rest). The defaults suit any real shader (a 1 MiB module is far
/// beyond ordinary ones) and keep the reflection time small.
struct ReflectionLimits {
  std::size_t max_words = std::size_t{1} << 18;
  std::uint32_t max_id_bound = std::uint32_t{1} << 17;
  std::uint32_t max_entry_points = 256;
  /// Per entry point.
  std::uint32_t max_descriptor_bindings = 4096;
  std::uint32_t max_specialization_constants = 4096;
  /// Per entry point, after expansion of matrix/array inputs.
  std::uint32_t max_vertex_inputs = 1024;
  std::uint32_t max_findings = 4096;
};

struct ReflectionRequest {
  ReflectionLimits limits{};
};

/// Reflects a SPIR-V module on the CPU, without a Device. Entry points are listed in module
/// order; descriptor bindings are the ones each entry point statically uses. Nothing is inferred
/// about pipelines: the result is a description of what the module declares, plus findings for
/// everything ambiguous or not described. The module is validated first (SPIRV-Tools, universal
/// SPIR-V 1.6 rules): invalid SPIR-V is invalid_spirv and is never reflected. Thread-safe, no
/// global state; the input is not retained.
[[nodiscard]] auto reflectSpirv(const graphics::SpirvBinary &binary,
                                const ReflectionRequest &request = {})
    -> terreate::Result<graphics::ShaderReflection>;

/// As above for raw words; the words get the SpirvBinary header checks first (an invalid header
/// is SpirvReflectError::invalid_binary).
[[nodiscard]] auto reflectSpirv(std::span<const std::uint32_t> words,
                                const ReflectionRequest &request = {})
    -> terreate::Result<graphics::ShaderReflection>;

} // namespace terreate::adapter::graphics_spirv_reflect

namespace std {
template <>
struct is_error_code_enum<terreate::adapter::graphics_spirv_reflect::SpirvReflectError>
    : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_GRAPHICS_SPIRV_REFLECT_REFLECT_HPP
