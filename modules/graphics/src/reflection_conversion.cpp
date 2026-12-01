#include <terreate/graphics/reflection_conversion.hpp>

#include <algorithm>
#include <map>
#include <new>
#include <string>
#include <utility>

namespace terreate::graphics {
namespace {

class ReflectionConversionErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.graphics.reflection_conversion"; }
  std::string message(int value) const override {
    switch (static_cast<ReflectionConversionError>(value)) {
    case ReflectionConversionError::conflicting_descriptor_type:
      return "the same descriptor set/binding has different descriptor types";
    case ReflectionConversionError::conflicting_descriptor_count:
      return "the same descriptor set/binding has different descriptor counts";
    case ReflectionConversionError::unresolved_descriptor_count:
      return "a descriptor binding has no fixed count and none was given";
    case ReflectionConversionError::conflicting_push_constant_range:
      return "push constant ranges of the entry points cannot be combined";
    case ReflectionConversionError::conflicting_specialization_constant:
      return "the same specialization constant id is declared with different types";
    case ReflectionConversionError::invalid_reflection:
      return "a reflected value cannot be represented in the explicit description";
    }
    return "unknown reflection conversion error";
  }
};

template <class Value>
auto fail(ReflectionConversionError code, const char *operation, const std::string &detail)
    -> terreate::Result<Value> {
  try {
    return std::unexpected(terreate::Error{make_error_code(code), operation, detail});
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(code)});
  }
}

std::string describeBinding(std::uint32_t set, std::uint32_t binding) {
  return "set " + std::to_string(set) + " binding " + std::to_string(binding);
}

} // namespace

const std::error_category &reflection_conversion_error_category() noexcept {
  static const ReflectionConversionErrorCategory category;
  return category;
}

std::error_code make_error_code(ReflectionConversionError error) noexcept {
  return {static_cast<int>(error), reflection_conversion_error_category()};
}

auto usedDescriptorSets(std::span<const ReflectedEntryPoint> entry_points)
    -> std::vector<std::uint32_t> {
  std::vector<std::uint32_t> sets;
  for (const auto &entry : entry_points)
    for (const auto &binding : entry.descriptor_bindings)
      sets.push_back(binding.set);
  std::ranges::sort(sets);
  const auto repeated = std::ranges::unique(sets);
  sets.erase(repeated.begin(), repeated.end());
  return sets;
}

auto descriptorSetLayoutDescription(std::span<const ReflectedEntryPoint> entry_points,
                                    std::uint32_t set, const DescriptorConversionOptions &options)
    -> terreate::Result<DescriptorSetLayoutDescription> {
  constexpr const char *operation = "descriptorSetLayoutDescription";
  using Value = DescriptorSetLayoutDescription;
  std::map<std::uint32_t, DescriptorSetLayoutBindingDescription> merged;
  for (const auto &entry : entry_points) {
    for (const auto &binding : entry.descriptor_bindings) {
      if (binding.set != set)
        continue;
      if (!binding.stages)
        return fail<Value>(ReflectionConversionError::invalid_reflection, operation,
                           describeBinding(set, binding.binding) + " has an empty stage mask");
      std::uint32_t count = binding.count;
      if (binding.count_kind != ReflectedCountKind::fixed) {
        if (options.unresolved_count == 0)
          return fail<Value>(ReflectionConversionError::unresolved_descriptor_count, operation,
                             describeBinding(set, binding.binding) +
                                 (binding.count_kind == ReflectedCountKind::runtime_array
                                      ? " is an unsized descriptor array"
                                      : " has a specialization-dependent array length"));
        count = options.unresolved_count;
      } else if (count == 0) {
        return fail<Value>(ReflectionConversionError::invalid_reflection, operation,
                           describeBinding(set, binding.binding) + " has a fixed count of 0");
      }
      const auto [position, inserted] = merged.try_emplace(
          binding.binding, DescriptorSetLayoutBindingDescription{
                               binding.binding, binding.descriptor_type, count, binding.stages});
      if (inserted)
        continue;
      auto &existing = position->second;
      if (existing.descriptor_type != binding.descriptor_type)
        return fail<Value>(ReflectionConversionError::conflicting_descriptor_type, operation,
                           describeBinding(set, binding.binding) + " is " +
                               vk::to_string(existing.descriptor_type) +
                               " in one entry point and " + vk::to_string(binding.descriptor_type) +
                               " in another");
      if (existing.descriptor_count != count)
        return fail<Value>(ReflectionConversionError::conflicting_descriptor_count, operation,
                           describeBinding(set, binding.binding) + " has count " +
                               std::to_string(existing.descriptor_count) +
                               " in one entry point and " + std::to_string(count) + " in another");
      existing.stage_flags |= binding.stages;
    }
  }
  Value description;
  try {
    description.bindings.reserve(merged.size());
    for (const auto &[number, binding] : merged)
      description.bindings.push_back(binding);
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{std::make_error_code(std::errc::not_enough_memory),
                                           operation, "allocation failed"});
  }
  return description;
}

auto descriptorSetLayoutDescription(const ReflectedEntryPoint &entry_point, std::uint32_t set,
                                    const DescriptorConversionOptions &options)
    -> terreate::Result<DescriptorSetLayoutDescription> {
  return descriptorSetLayoutDescription(std::span<const ReflectedEntryPoint>(&entry_point, 1), set,
                                        options);
}

auto pushConstantRanges(std::span<const ReflectedEntryPoint> entry_points)
    -> terreate::Result<std::vector<vk::PushConstantRange>> {
  constexpr const char *operation = "pushConstantRanges";
  using Value = std::vector<vk::PushConstantRange>;
  std::map<std::pair<std::uint32_t, std::uint32_t>, vk::ShaderStageFlags> ranges;
  for (const auto &entry : entry_points) {
    for (const auto &range : entry.push_constant_ranges) {
      if (range.size == 0)
        continue;
      if (!range.stages)
        return fail<Value>(ReflectionConversionError::invalid_reflection, operation,
                           "a push constant range has an empty stage mask");
      if (range.offset > UINT32_MAX - range.size)
        return fail<Value>(ReflectionConversionError::invalid_reflection, operation,
                           "a push constant range ends beyond 32 bits");
      ranges[{range.offset, range.size}] |= range.stages;
    }
  }
  // Vulkan: each stage appears in at most one push constant range.
  vk::ShaderStageFlags seen{};
  for (const auto &[key, stages] : ranges) {
    if (seen & stages)
      return fail<Value>(ReflectionConversionError::conflicting_push_constant_range, operation,
                         "a stage has push constant ranges that differ in offset or size; a stage "
                         "may appear in one range only (range at offset " +
                             std::to_string(key.first) + ", size " + std::to_string(key.second) +
                             ")");
    seen |= stages;
  }
  Value result;
  try {
    result.reserve(ranges.size());
    for (const auto &[key, stages] : ranges)
      result.push_back(vk::PushConstantRange{stages, key.first, key.second});
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{std::make_error_code(std::errc::not_enough_memory),
                                           operation, "allocation failed"});
  }
  return result;
}

auto pushConstantRanges(const ReflectedEntryPoint &entry_point)
    -> terreate::Result<std::vector<vk::PushConstantRange>> {
  return pushConstantRanges(std::span<const ReflectedEntryPoint>(&entry_point, 1));
}

auto specializationConstantIds(const ShaderReflection &reflection) -> std::vector<std::uint32_t> {
  std::vector<std::uint32_t> ids;
  ids.reserve(reflection.specialization_constants.size());
  for (const auto &constant : reflection.specialization_constants)
    ids.push_back(constant.constant_id);
  std::ranges::sort(ids);
  const auto repeated = std::ranges::unique(ids);
  ids.erase(repeated.begin(), repeated.end());
  return ids;
}

auto specializationMapEntries(const ShaderReflection &reflection)
    -> terreate::Result<std::vector<vk::SpecializationMapEntry>> {
  constexpr const char *operation = "specializationMapEntries";
  using Value = std::vector<vk::SpecializationMapEntry>;
  std::map<std::uint32_t, const ReflectedSpecializationConstant *> by_id;
  for (const auto &constant : reflection.specialization_constants) {
    const auto [position, inserted] = by_id.try_emplace(constant.constant_id, &constant);
    if (!inserted && (position->second->kind != constant.kind ||
                      position->second->size_bytes != constant.size_bytes))
      return fail<Value>(ReflectionConversionError::conflicting_specialization_constant, operation,
                         "specialization constant id " + std::to_string(constant.constant_id) +
                             " is declared with different types");
    if (constant.size_bytes == 0)
      return fail<Value>(ReflectionConversionError::invalid_reflection, operation,
                         "specialization constant id " + std::to_string(constant.constant_id) +
                             " has size 0");
  }
  Value entries;
  std::uint32_t offset = 0;
  try {
    entries.reserve(by_id.size());
    for (const auto &[id, constant] : by_id) {
      if (constant->size_bytes > UINT32_MAX - offset)
        return fail<Value>(ReflectionConversionError::invalid_reflection, operation,
                           "the packed specialization data exceeds 32 bits");
      entries.push_back(vk::SpecializationMapEntry{id, offset, constant->size_bytes});
      offset += constant->size_bytes;
    }
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{std::make_error_code(std::errc::not_enough_memory),
                                           operation, "allocation failed"});
  }
  return entries;
}

auto compareVertexAttributes(const ReflectedEntryPoint &entry_point,
                             std::span<const vk::VertexInputAttributeDescription> attributes)
    -> std::vector<VertexAttributeMismatch> {
  std::map<std::uint32_t, vk::Format> shader;
  for (const auto &input : entry_point.vertex_inputs)
    shader.try_emplace(input.location, input.format);
  std::map<std::uint32_t, vk::Format> provided;
  for (const auto &attribute : attributes)
    provided.try_emplace(attribute.location, attribute.format);

  std::vector<VertexAttributeMismatch> result;
  for (const auto &[location, format] : shader) {
    const auto match = provided.find(location);
    if (match == provided.end())
      result.push_back({VertexAttributeMismatchKind::missing_in_layout, location, format,
                        vk::Format::eUndefined});
    else if (match->second != format)
      result.push_back(
          {VertexAttributeMismatchKind::format_differs, location, format, match->second});
  }
  for (const auto &[location, format] : provided)
    if (!shader.contains(location))
      result.push_back({VertexAttributeMismatchKind::unused_by_shader, location,
                        vk::Format::eUndefined, format});
  std::ranges::sort(result, {}, &VertexAttributeMismatch::location);
  return result;
}

} // namespace terreate::graphics
