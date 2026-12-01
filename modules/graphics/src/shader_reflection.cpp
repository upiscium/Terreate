#include <terreate/graphics/shader_reflection.hpp>

#include <algorithm>

namespace terreate::graphics {

std::string_view toString(ReflectionFindingKind kind) noexcept {
  switch (kind) {
  case ReflectionFindingKind::ambiguous:
    return "ambiguous";
  case ReflectionFindingKind::unsupported:
    return "unsupported";
  case ReflectionFindingKind::informational:
    return "informational";
  }
  return "unknown";
}

std::string_view toString(ReflectionFindingCode code) noexcept {
  switch (code) {
  case ReflectionFindingCode::unsupported_execution_model:
    return "unsupported_execution_model";
  case ReflectionFindingCode::unsupported_descriptor_type:
    return "unsupported_descriptor_type";
  case ReflectionFindingCode::unsupported_vertex_input_format:
    return "unsupported_vertex_input_format";
  case ReflectionFindingCode::unsupported_vertex_input_array:
    return "unsupported_vertex_input_array";
  case ReflectionFindingCode::unsupported_push_constant_block:
    return "unsupported_push_constant_block";
  case ReflectionFindingCode::unsupported_specialization_constant:
    return "unsupported_specialization_constant";
  case ReflectionFindingCode::conflicting_binding:
    return "conflicting_binding";
  case ReflectionFindingCode::runtime_descriptor_array:
    return "runtime_descriptor_array";
  case ReflectionFindingCode::specialization_dependent_descriptor_count:
    return "specialization_dependent_descriptor_count";
  case ReflectionFindingCode::specialization_dependent_local_size:
    return "specialization_dependent_local_size";
  case ReflectionFindingCode::duplicate_specialization_constant_id:
    return "duplicate_specialization_constant_id";
  case ReflectionFindingCode::vertex_input_expanded:
    return "vertex_input_expanded";
  case ReflectionFindingCode::duplicate_entry_point:
    return "duplicate_entry_point";
  }
  return "unknown";
}

const ReflectedEntryPoint *ShaderReflection::findEntryPoint(std::string_view name) const noexcept {
  const auto found = std::ranges::find_if(
      entry_points, [name](const ReflectedEntryPoint &entry) { return entry.name == name; });
  return found == entry_points.end() ? nullptr : &*found;
}

const ReflectedEntryPoint *
ShaderReflection::findEntryPoint(std::string_view name,
                                 vk::ShaderStageFlagBits stage) const noexcept {
  const auto found =
      std::ranges::find_if(entry_points, [name, stage](const ReflectedEntryPoint &entry) {
        return entry.name == name && entry.stage == stage;
      });
  return found == entry_points.end() ? nullptr : &*found;
}

bool ShaderReflection::hasFindings(ReflectionFindingKind kind) const noexcept {
  return std::ranges::any_of(
      findings, [kind](const ReflectionFinding &finding) { return finding.kind == kind; });
}

} // namespace terreate::graphics
