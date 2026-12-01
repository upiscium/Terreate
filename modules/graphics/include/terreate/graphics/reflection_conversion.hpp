#ifndef TERREATE_GRAPHICS_REFLECTION_CONVERSION_HPP
#define TERREATE_GRAPHICS_REFLECTION_CONVERSION_HPP

#include <cstdint>
#include <span>
#include <system_error>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/shader_reflection.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace terreate::graphics {

/// Opt-in convenience for the explicit pipeline builders (#243): pure CPU functions that turn
/// reflected metadata into the plain values the builders already take. They create no Vulkan
/// object, need no Device and are never called by Graphics itself; a pipeline built without
/// reflection is exactly as valid. Whenever the metadata does not determine the answer they
/// fail with a named error instead of guessing.
///
/// Merging across entry points happens only when the caller passes several entry points to one
/// call (for example the vertex and the fragment entry point of a graphics pipeline, possibly
/// from two modules): the call then ORs stage flags of identical bindings and ranges, and
/// reports a conflict when they disagree.
enum class ReflectionConversionError : std::uint8_t {
  /// The same set/binding has different descriptor types in the given entry points.
  conflicting_descriptor_type = 1,
  /// The same set/binding has different descriptor counts in the given entry points.
  conflicting_descriptor_count,
  /// A binding's count is not a fixed number (runtime array, specialization-dependent length)
  /// and the caller gave no explicit count.
  unresolved_descriptor_count,
  /// Two entry points of the same stage have different push constant ranges, or the ranges of
  /// different stages that Vulkan requires to be disjoint per stage cannot be expressed.
  conflicting_push_constant_range,
  /// The same specialization constant id is declared with different types or sizes.
  conflicting_specialization_constant,
  /// A reflected value is outside what the target type can hold (descriptor count 0 for a fixed
  /// binding, an empty stage mask, a size that overflows 32 bits).
  invalid_reflection,
};

[[nodiscard]] const std::error_category &reflection_conversion_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(ReflectionConversionError error) noexcept;

struct DescriptorConversionOptions {
  /// The descriptor count to use for a binding that is a runtime array or whose length is a
  /// specialization constant. 0 (default) means "none given": such a binding is an error. The
  /// application chooses it; the descriptor-indexing layout flags that usually go with an unsized
  /// array are not part of DescriptorSetLayoutDescription and stay the application's business.
  std::uint32_t unresolved_count = 0;
};

/// The set indices (ascending, without repeats) that the entry points use.
[[nodiscard]] auto usedDescriptorSets(std::span<const ReflectedEntryPoint> entry_points)
    -> std::vector<std::uint32_t>;

/// The bindings of one descriptor set as the description createDescriptorSetLayout takes: bindings
/// ascending by binding number, stage flags merged over the given entry points. A set no entry
/// point uses gives an empty description (a valid, empty layout), never an error.
[[nodiscard]] auto descriptorSetLayoutDescription(std::span<const ReflectedEntryPoint> entry_points,
                                                  std::uint32_t set,
                                                  const DescriptorConversionOptions &options = {})
    -> terreate::Result<DescriptorSetLayoutDescription>;
[[nodiscard]] auto descriptorSetLayoutDescription(const ReflectedEntryPoint &entry_point,
                                                  std::uint32_t set,
                                                  const DescriptorConversionOptions &options = {})
    -> terreate::Result<DescriptorSetLayoutDescription>;

/// The push constant ranges for PipelineLayoutDescription: one range per distinct (offset, size)
/// with the stages of the entry points that declare it, ascending by offset then size. A stage
/// that would appear in two ranges is a conflict (Vulkan allows a stage in one range only).
[[nodiscard]] auto pushConstantRanges(std::span<const ReflectedEntryPoint> entry_points)
    -> terreate::Result<std::vector<vk::PushConstantRange>>;
[[nodiscard]] auto pushConstantRanges(const ReflectedEntryPoint &entry_point)
    -> terreate::Result<std::vector<vk::PushConstantRange>>;

/// The constant ids of the module's specialization constants, ascending, without repeats.
[[nodiscard]] auto specializationConstantIds(const ShaderReflection &reflection)
    -> std::vector<std::uint32_t>;

/// Map entries for SpecializationDescription: one per constant id (ascending), tightly packed
/// from offset 0 in that order, with the constant's size. The application fills `data` for those
/// offsets; the default values are available in the reflection but are never copied in.
[[nodiscard]] auto specializationMapEntries(const ShaderReflection &reflection)
    -> terreate::Result<std::vector<vk::SpecializationMapEntry>>;

enum class VertexAttributeMismatchKind : std::uint8_t {
  /// The shader reads a location the application's attributes do not provide.
  missing_in_layout = 1,
  /// The location is provided with a different format.
  format_differs,
  /// The application provides a location the shader does not read (not an error in Vulkan).
  unused_by_shader,
};

struct VertexAttributeMismatch {
  VertexAttributeMismatchKind kind = VertexAttributeMismatchKind::missing_in_layout;
  std::uint32_t location = 0;
  /// Format the shader's input type implies; eUndefined for unused_by_shader.
  vk::Format shader_format = vk::Format::eUndefined;
  /// Format of the application's attribute; eUndefined for missing_in_layout.
  vk::Format layout_format = vk::Format::eUndefined;

  bool operator==(const VertexAttributeMismatch &) const = default;
};

/// Compares the vertex inputs of one entry point with the attributes the application describes
/// (VertexLayout::attributes() or GraphicsPipelineDescription::vertex_attributes). Reflection
/// cannot tell binding or offset, so nothing is generated: this only reports differences, ordered
/// by location. An empty result means they agree. Exact format equality is required; a shader
/// that reads a vec4 from an attribute stored as R8G8B8A8_UNORM is a legitimate mismatch to
/// review, reported as format_differs.
[[nodiscard]] auto
compareVertexAttributes(const ReflectedEntryPoint &entry_point,
                        std::span<const vk::VertexInputAttributeDescription> attributes)
    -> std::vector<VertexAttributeMismatch>;

} // namespace terreate::graphics

namespace std {
template <> struct is_error_code_enum<terreate::graphics::ReflectionConversionError> : true_type {};
} // namespace std

#endif // TERREATE_GRAPHICS_REFLECTION_CONVERSION_HPP
