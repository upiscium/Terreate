#ifndef TERREATE_GRAPHICS_SHADER_REFLECTION_HPP
#define TERREATE_GRAPHICS_SHADER_REFLECTION_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

namespace terreate::graphics {

/// How the descriptor count of a reflected binding is known.
enum class ReflectedCountKind : std::uint8_t {
  /// `count` is the number of descriptors the shader declares (1 for a non-array).
  fixed = 0,
  /// The shader declares an unsized (runtime) array: the count is not part of the shader and
  /// `count` is 0. The application decides it (and the layout flags that go with it).
  runtime_array,
  /// The array length is a specialization constant: `count` is only its default value and the
  /// effective count depends on the specialization the application supplies.
  specialization_dependent,
};

/// Access the shader declares for a storage resource (NonWritable / NonReadable decorations).
enum class ReflectedAccess : std::uint8_t {
  /// Not a storage buffer, storage image or storage texel buffer.
  not_applicable = 0,
  read_write,
  read_only,
  write_only,
};

/// One descriptor binding used by one entry point.
struct ReflectedDescriptorBinding {
  std::uint32_t set = 0;
  std::uint32_t binding = 0;
  vk::DescriptorType descriptor_type = vk::DescriptorType::eSampler;
  ReflectedCountKind count_kind = ReflectedCountKind::fixed;
  std::uint32_t count = 1;
  /// The stage of the entry point that uses the binding (exactly one bit; reflection never
  /// merges stages across entry points: see reflection_conversion.hpp for explicit merging).
  vk::ShaderStageFlags stages{};
  ReflectedAccess access = ReflectedAccess::not_applicable;
  /// Variable name from the module's debug information; empty when it was stripped.
  std::string name{};

  bool operator==(const ReflectedDescriptorBinding &) const = default;
};

/// The push constant block of one entry point, as the byte range the shader uses
/// (offset of its first member to the end of its last member). A shader has at most one block.
struct ReflectedPushConstantRange {
  std::uint32_t offset = 0;
  std::uint32_t size = 0;
  vk::ShaderStageFlags stages{};
  std::string name{};

  bool operator==(const ReflectedPushConstantRange &) const = default;
};

/// One vertex shader input location. A matrix or array input occupies consecutive locations and
/// is listed as one entry per location (each with the format of one column/element). Built-in
/// inputs (gl_VertexIndex, ...) are not vertex attributes and are not listed. Binding and offset
/// belong to the application's vertex layout, never to the shader.
struct ReflectedVertexInput {
  std::uint32_t location = 0;
  vk::Format format = vk::Format::eUndefined;
  std::string name{};

  bool operator==(const ReflectedVertexInput &) const = default;
};

struct ReflectedEntryPoint {
  std::string name{};
  /// Exactly one stage bit.
  vk::ShaderStageFlagBits stage = vk::ShaderStageFlagBits::eVertex;
  /// Fixed compute/task/mesh workgroup size; 0 on an axis that is not fixed by the shader
  /// (specialization constant), and {0, 0, 0} for stages without a workgroup size.
  std::array<std::uint32_t, 3> local_size{};
  bool local_size_specialized = false;
  std::vector<ReflectedDescriptorBinding> descriptor_bindings{};
  std::vector<ReflectedPushConstantRange> push_constant_ranges{};
  /// Only for vertex entry points; empty otherwise.
  std::vector<ReflectedVertexInput> vertex_inputs{};

  bool operator==(const ReflectedEntryPoint &) const = default;
};

/// Scalar type of a specialization constant.
enum class ReflectedScalarKind : std::uint8_t {
  boolean = 0,
  signed_integer,
  unsigned_integer,
  floating
};

/// A specialization constant a shader declares (OpSpecConstant*, decorated with SpecId).
/// Specialization constants are module-wide, not per entry point.
struct ReflectedSpecializationConstant {
  std::uint32_t constant_id = 0;
  ReflectedScalarKind kind = ReflectedScalarKind::unsigned_integer;
  /// Bit width of the scalar (1 for a bool), 8/16/32/64 otherwise.
  std::uint32_t bit_width = 32;
  /// Size in bytes a SpecializationMapEntry for it has: 4 for a bool (VkBool32), width / 8
  /// otherwise.
  std::uint32_t size_bytes = 4;
  /// The default value, zero-extended to 64 bits (a bool is 0 or 1, a float is its bit pattern).
  std::uint64_t default_value_bits = 0;
  std::string name{};

  bool operator==(const ReflectedSpecializationConstant &) const = default;
};

enum class ReflectionFindingKind : std::uint8_t {
  /// The module is valid but a fact cannot be stated without a guess; the application decides.
  ambiguous = 1,
  /// A construct the reflection does not describe; whatever it concerns is absent from the result.
  unsupported,
  /// Something the application may want to know that is neither of the above.
  informational,
};

enum class ReflectionFindingCode : std::uint8_t {
  /// The entry point's execution model has no Vulkan shader stage (e.g. Kernel). unsupported.
  unsupported_execution_model = 1,
  /// A descriptor type with no Vulkan equivalent in this version. unsupported.
  unsupported_descriptor_type,
  /// A vertex input whose type has no vertex attribute format (struct, bool, ...). unsupported.
  unsupported_vertex_input_format,
  /// A vertex input array whose length is not a literal. unsupported.
  unsupported_vertex_input_array,
  /// The push constant block has no consistent byte range. unsupported.
  unsupported_push_constant_block,
  /// A specialization constant of a type that is not a scalar. unsupported.
  unsupported_specialization_constant,
  /// The same set/binding has different descriptor types or counts (in different entry points, or
  /// declared twice in one).
  /// ambiguous.
  conflicting_binding,
  /// A descriptor array is unsized (runtime array). informational.
  runtime_descriptor_array,
  /// A descriptor array length is a specialization constant. ambiguous.
  specialization_dependent_descriptor_count,
  /// The workgroup size is (partly) a specialization constant. ambiguous.
  specialization_dependent_local_size,
  /// The same specialization constant id is declared more than once with different content.
  /// ambiguous.
  duplicate_specialization_constant_id,
  /// A matrix or array vertex input was expanded to several locations. informational.
  vertex_input_expanded,
  /// Two entry points share a name and a stage. ambiguous.
  duplicate_entry_point,
};

/// Where in the module a finding applies. All fields are optional; a zero word offset and an
/// empty entry point name mean "not applicable".
struct ReflectionLocation {
  /// Empty for a finding about the whole module.
  std::string entry_point{};
  /// Index of the first SPIR-V word of the instruction concerned, 0 when unknown (word 0 is the
  /// magic number, never an instruction).
  std::uint32_t word_offset = 0;
  /// The SPIR-V result id of the variable or constant concerned, 0 when unknown.
  std::uint32_t id = 0;

  bool operator==(const ReflectionLocation &) const = default;
};

struct ReflectionFinding {
  ReflectionFindingKind kind = ReflectionFindingKind::informational;
  ReflectionFindingCode code = ReflectionFindingCode::runtime_descriptor_array;
  std::string message{};
  ReflectionLocation location{};

  bool operator==(const ReflectionFinding &) const = default;
};

[[nodiscard]] std::string_view toString(ReflectionFindingKind kind) noexcept;
[[nodiscard]] std::string_view toString(ReflectionFindingCode code) noexcept;

/// What a module declares, as plain copyable values. It is the result of an explicit reflection
/// call (a backend Adapter), never produced by creating a shader module, and nothing in Graphics
/// consumes it implicitly: pipelines and layouts are described by the application, which may use
/// the pure functions of reflection_conversion.hpp to fill those descriptions from it.
struct ShaderReflection {
  std::vector<ReflectedEntryPoint> entry_points{};
  std::vector<ReflectedSpecializationConstant> specialization_constants{};
  /// Every construct that is ambiguous or not described. Never silently incomplete: if something
  /// of the module is missing from the lists above, a finding says so.
  std::vector<ReflectionFinding> findings{};

  /// The first entry point with this name, or nullptr. A module may declare the same name for
  /// two stages; use the overload with a stage then.
  [[nodiscard]] const ReflectedEntryPoint *findEntryPoint(std::string_view name) const noexcept;
  [[nodiscard]] const ReflectedEntryPoint *
  findEntryPoint(std::string_view name, vk::ShaderStageFlagBits stage) const noexcept;
  /// True when there is any finding of the given kind.
  [[nodiscard]] bool hasFindings(ReflectionFindingKind kind) const noexcept;

  bool operator==(const ShaderReflection &) const = default;
};

} // namespace terreate::graphics

#endif // TERREATE_GRAPHICS_SHADER_REFLECTION_HPP
