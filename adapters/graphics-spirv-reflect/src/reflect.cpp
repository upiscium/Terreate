#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "spirv_reflect_backend.hpp"

namespace terreate::adapter::graphics_spirv_reflect {
namespace {

namespace gfx = terreate::graphics;

constexpr const char *operation = "reflectSpirv";
constexpr std::uint32_t header_words = 5;
constexpr std::uint32_t no_location = std::numeric_limits<std::uint32_t>::max();
// The backend stores the SpecId of a specialization-constant array length in spec_constant_op_ids
// and this value for a literal length (a SpecId of exactly this value cannot be told apart).
constexpr std::uint32_t no_spec_id = std::numeric_limits<std::uint32_t>::max();

// ---------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------

class SpirvReflectErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.graphics_spirv_reflect"; }
  std::string message(int value) const override {
    switch (static_cast<SpirvReflectError>(value)) {
    case SpirvReflectError::invalid_binary:
      return "the SPIR-V binary is invalid";
    case SpirvReflectError::limit_exceeded:
      return "a reflection limit was exceeded";
    case SpirvReflectError::invalid_spirv:
      return "the SPIR-V module is not valid SPIR-V";
    case SpirvReflectError::unsupported_spirv:
      return "the SPIR-V module is valid but uses a construct that cannot be reflected";
    case SpirvReflectError::out_of_memory:
      return "an allocation failed while reflecting the SPIR-V module";
    case SpirvReflectError::backend_failure:
      return "the reflection backend failed";
    }
    return "unknown SPIR-V reflection error";
  }
};

auto makeError(SpirvReflectError code, const std::string &detail) -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

auto fail(SpirvReflectError code, const std::string &detail) -> std::unexpected<terreate::Error> {
  return std::unexpected(makeError(code, detail));
}

const char *backendResultName(SpvReflectResult result) {
  switch (result) {
  case SPV_REFLECT_RESULT_SUCCESS:
    return "SUCCESS";
  case SPV_REFLECT_RESULT_NOT_READY:
    return "NOT_READY";
  case SPV_REFLECT_RESULT_ERROR_PARSE_FAILED:
    return "PARSE_FAILED";
  case SPV_REFLECT_RESULT_ERROR_ALLOC_FAILED:
    return "ALLOC_FAILED";
  case SPV_REFLECT_RESULT_ERROR_RANGE_EXCEEDED:
    return "RANGE_EXCEEDED";
  case SPV_REFLECT_RESULT_ERROR_NULL_POINTER:
    return "NULL_POINTER";
  case SPV_REFLECT_RESULT_ERROR_INTERNAL_ERROR:
    return "INTERNAL_ERROR";
  case SPV_REFLECT_RESULT_ERROR_COUNT_MISMATCH:
    return "COUNT_MISMATCH";
  case SPV_REFLECT_RESULT_ERROR_ELEMENT_NOT_FOUND:
    return "ELEMENT_NOT_FOUND";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_CODE_SIZE:
    return "SPIRV_INVALID_CODE_SIZE";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_MAGIC_NUMBER:
    return "SPIRV_INVALID_MAGIC_NUMBER";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_UNEXPECTED_EOF:
    return "SPIRV_UNEXPECTED_EOF";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_ID_REFERENCE:
    return "SPIRV_INVALID_ID_REFERENCE";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_SET_NUMBER_OVERFLOW:
    return "SPIRV_SET_NUMBER_OVERFLOW";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_STORAGE_CLASS:
    return "SPIRV_INVALID_STORAGE_CLASS";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_RECURSION:
    return "SPIRV_RECURSION";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_INSTRUCTION:
    return "SPIRV_INVALID_INSTRUCTION";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_UNEXPECTED_BLOCK_DATA:
    return "SPIRV_UNEXPECTED_BLOCK_DATA";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_BLOCK_MEMBER_REFERENCE:
    return "SPIRV_INVALID_BLOCK_MEMBER_REFERENCE";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_ENTRY_POINT:
    return "SPIRV_INVALID_ENTRY_POINT";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_EXECUTION_MODE:
    return "SPIRV_INVALID_EXECUTION_MODE";
  case SPV_REFLECT_RESULT_ERROR_SPIRV_MAX_RECURSIVE_EXCEEDED:
    return "SPIRV_MAX_RECURSIVE_EXCEEDED";
  }
  return "unknown";
}

// The module has passed the validator, so a failure of the reflector is not the input's
// structure but a construct the reflector does not handle.
auto mapBackendFailure(SpvReflectResult result) -> terreate::Error {
  SpirvReflectError code = SpirvReflectError::unsupported_spirv;
  switch (result) {
  case SPV_REFLECT_RESULT_ERROR_ALLOC_FAILED:
    code = SpirvReflectError::out_of_memory;
    break;
  case SPV_REFLECT_RESULT_ERROR_RANGE_EXCEEDED:
  case SPV_REFLECT_RESULT_ERROR_SPIRV_SET_NUMBER_OVERFLOW:
  case SPV_REFLECT_RESULT_ERROR_SPIRV_RECURSION:
  case SPV_REFLECT_RESULT_ERROR_SPIRV_MAX_RECURSIVE_EXCEEDED:
    code = SpirvReflectError::limit_exceeded;
    break;
  case SPV_REFLECT_RESULT_NOT_READY:
  case SPV_REFLECT_RESULT_ERROR_NULL_POINTER:
  case SPV_REFLECT_RESULT_ERROR_INTERNAL_ERROR:
  case SPV_REFLECT_RESULT_ERROR_COUNT_MISMATCH:
  case SPV_REFLECT_RESULT_ERROR_ELEMENT_NOT_FOUND:
    code = SpirvReflectError::backend_failure;
    break;
  default:
    break;
  }
  return makeError(code, std::string("SPIRV-Reflect result ") + backendResultName(result));
}

// ---------------------------------------------------------------------------------------
// Input checks (before the backend sees anything)
// ---------------------------------------------------------------------------------------

// SPIRV-Reflect "assumes valid SPIR-V is being passed in" (its README): given a truncated or
// mutated module it can crash, also while cleaning up after its own failure. So nothing reaches it
// that the SPIRV-Tools validator has not accepted. The validator is the most heavily fuzzed SPIR-V
// reader there is, and runs in the universal environment for SPIR-V 1.6 (the newest version
// SpirvBinary accepts): the rules every environment shares, none that only Vulkan adds, so a
// module that is valid for any target is accepted. Scalar block layout is allowed (a shader may be
// compiled with it); the layout rules otherwise stay on.
class Validator {
public:
  Validator()
      : context_(spvContextCreate(SPV_ENV_UNIVERSAL_1_6)), options_(spvValidatorOptionsCreate()) {
    if (options_ != nullptr)
      spvValidatorOptionsSetScalarBlockLayout(options_, true);
  }
  Validator(const Validator &) = delete;
  Validator &operator=(const Validator &) = delete;
  ~Validator() {
    if (options_ != nullptr)
      spvValidatorOptionsDestroy(options_);
    if (context_ != nullptr)
      spvContextDestroy(context_);
  }

  auto validate(std::span<const std::uint32_t> words) const -> terreate::Result<void> {
    if (context_ == nullptr || options_ == nullptr)
      return fail(SpirvReflectError::out_of_memory, "the SPIR-V validator could not be created");
    spv_const_binary_t binary{words.data(), words.size()};
    spv_diagnostic diagnostic = nullptr;
    const spv_result_t result = spvValidateWithOptions(context_, options_, &binary, &diagnostic);
    std::string detail;
    if (diagnostic != nullptr) {
      try {
        detail = std::string("instruction ") + std::to_string(diagnostic->position.index) + ": " +
                 (diagnostic->error != nullptr ? diagnostic->error : "");
      } catch (const std::bad_alloc &) {
        detail.clear();
      }
      spvDiagnosticDestroy(diagnostic);
    }
    if (result == SPV_SUCCESS)
      return {};
    if (result == SPV_ERROR_OUT_OF_MEMORY)
      return fail(SpirvReflectError::out_of_memory, "the SPIR-V validator ran out of memory");
    return fail(SpirvReflectError::invalid_spirv, detail);
  }

private:
  spv_context context_;
  spv_validator_options options_;
};

// SPIRV-Reflect writes one array length per nesting level into a table of 32 entries without
// checking; a valid module may nest arrays deeper. The nesting is measured here, on the validated
// words, before the backend sees them.
auto checkArrayNesting(std::span<const std::uint32_t> words) -> terreate::Result<void> {
  constexpr std::uint32_t op_type_array = 28;
  constexpr std::uint32_t op_type_runtime_array = 29;
  std::vector<std::uint8_t> depth(words[3], 0);
  std::size_t position = header_words;
  while (position < words.size()) {
    const std::uint32_t length = words[position] >> 16U;
    const std::uint32_t opcode = words[position] & 0xffffU;
    if (length == 0 || length > words.size() - position)
      break; // cannot happen after validation
    if ((opcode == op_type_array || opcode == op_type_runtime_array) && length >= 3) {
      const std::uint32_t result = words[position + 1];
      const std::uint32_t element = words[position + 2];
      if (result < depth.size() && element < depth.size()) {
        const unsigned level = static_cast<unsigned>(depth[element]) + 1U;
        if (level > SPV_REFLECT_MAX_ARRAY_DIMS)
          return fail(SpirvReflectError::limit_exceeded,
                      "arrays are nested more than " + std::to_string(SPV_REFLECT_MAX_ARRAY_DIMS) +
                          " levels deep");
        depth[result] = static_cast<std::uint8_t>(level);
      }
    }
    position += length;
  }
  return {};
}

auto checkLimits(std::span<const std::uint32_t> words, const ReflectionLimits &limits)
    -> terreate::Result<void> {
  if (words.size() > limits.max_words)
    return fail(SpirvReflectError::limit_exceeded,
                "the module has " + std::to_string(words.size()) + " words, the limit is " +
                    std::to_string(limits.max_words));
  if (words[3] > limits.max_id_bound)
    return fail(SpirvReflectError::limit_exceeded,
                "the module's id bound is " + std::to_string(words[3]) + ", the limit is " +
                    std::to_string(limits.max_id_bound));
  return {};
}

// ---------------------------------------------------------------------------------------
// Backend module ownership
// ---------------------------------------------------------------------------------------

class BackendModule {
public:
  BackendModule() = default;
  BackendModule(const BackendModule &) = delete;
  BackendModule &operator=(const BackendModule &) = delete;
  ~BackendModule() {
    if (created_)
      spvReflectDestroyShaderModule(&module_);
  }

  // The module borrows the words (NO_COPY): they outlive this object, which never leaves the
  // reflectSpirv call.
  auto create(std::span<const std::uint32_t> words) -> SpvReflectResult {
    const auto result =
        spvReflectCreateShaderModule2(SPV_REFLECT_MODULE_FLAG_NO_COPY,
                                      words.size() * sizeof(std::uint32_t), words.data(), &module_);
    // On failure the backend has already freed what it allocated.
    created_ = result == SPV_REFLECT_RESULT_SUCCESS;
    return result;
  }
  [[nodiscard]] const SpvReflectShaderModule &get() const noexcept { return module_; }
  [[nodiscard]] SpvReflectShaderModule &get() noexcept { return module_; }

private:
  SpvReflectShaderModule module_{};
  bool created_ = false;
};

// ---------------------------------------------------------------------------------------
// Conversion
// ---------------------------------------------------------------------------------------

std::string text(const char *value) {
  return value == nullptr ? std::string{} : std::string{value};
}

class Builder {
public:
  Builder(std::span<const std::uint32_t> words, const ReflectionLimits &limits)
      : words_(words), limits_(limits) {}

  auto build(SpvReflectShaderModule &module) -> terreate::Result<gfx::ShaderReflection>;

private:
  auto addFinding(gfx::ReflectionFindingKind kind, gfx::ReflectionFindingCode code,
                  std::string message, gfx::ReflectionLocation location) -> terreate::Result<void>;
  auto addEntryPoint(SpvReflectShaderModule &module, const SpvReflectEntryPoint &entry)
      -> terreate::Result<void>;
  auto addDescriptors(const SpvReflectEntryPoint &entry, gfx::ReflectedEntryPoint &out)
      -> terreate::Result<void>;
  auto addPushConstants(SpvReflectShaderModule &module, const SpvReflectEntryPoint &entry,
                        gfx::ReflectedEntryPoint &out) -> terreate::Result<void>;
  auto addVertexInputs(const SpvReflectEntryPoint &entry, gfx::ReflectedEntryPoint &out)
      -> terreate::Result<void>;
  auto addSpecializationConstants(const SpvReflectShaderModule &module) -> terreate::Result<void>;
  auto checkBindingsAcrossEntryPoints() -> terreate::Result<void>;

  std::span<const std::uint32_t> words_;
  const ReflectionLimits &limits_;
  gfx::ShaderReflection result_{};
};

auto Builder::addFinding(gfx::ReflectionFindingKind kind, gfx::ReflectionFindingCode code,
                         std::string message, gfx::ReflectionLocation location)
    -> terreate::Result<void> {
  if (result_.findings.size() >= limits_.max_findings)
    return fail(SpirvReflectError::limit_exceeded,
                "more than " + std::to_string(limits_.max_findings) + " findings");
  result_.findings.push_back({kind, code, std::move(message), std::move(location)});
  return {};
}

// The backend is C: its enum fields can hold values that no enumerator names (it stores
// (SpvReflectDescriptorType)0xFFFFFFFF for a resource it does not classify). Reading such a value
// as the enum type is undefined behavior in C++, so these fields are read as the integer they are
// and only compared with the enumerators' values.
template <class Enum> std::uint32_t rawValue(const Enum &value) noexcept {
  static_assert(sizeof(Enum) == sizeof(std::uint32_t));
  std::uint32_t raw = 0;
  std::memcpy(&raw, &value, sizeof raw);
  return raw;
}

template <class Enum> constexpr std::uint32_t valueOf(Enum value) noexcept {
  return static_cast<std::uint32_t>(value);
}

// The stage values are Vulkan's VkShaderStageFlagBits; only a single bit this version knows is
// accepted.
bool singleKnownStage(std::uint32_t stage) {
  constexpr std::uint32_t known[] = {
      valueOf(SPV_REFLECT_SHADER_STAGE_VERTEX_BIT),
      valueOf(SPV_REFLECT_SHADER_STAGE_TESSELLATION_CONTROL_BIT),
      valueOf(SPV_REFLECT_SHADER_STAGE_TESSELLATION_EVALUATION_BIT),
      valueOf(SPV_REFLECT_SHADER_STAGE_GEOMETRY_BIT),
      valueOf(SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT),
      valueOf(SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT),
      valueOf(SPV_REFLECT_SHADER_STAGE_TASK_BIT_EXT),
      valueOf(SPV_REFLECT_SHADER_STAGE_MESH_BIT_EXT),
      valueOf(SPV_REFLECT_SHADER_STAGE_RAYGEN_BIT_KHR),
      valueOf(SPV_REFLECT_SHADER_STAGE_ANY_HIT_BIT_KHR),
      valueOf(SPV_REFLECT_SHADER_STAGE_CLOSEST_HIT_BIT_KHR),
      valueOf(SPV_REFLECT_SHADER_STAGE_MISS_BIT_KHR),
      valueOf(SPV_REFLECT_SHADER_STAGE_INTERSECTION_BIT_KHR),
      valueOf(SPV_REFLECT_SHADER_STAGE_CALLABLE_BIT_KHR),
  };
  return std::ranges::find(known, stage) != std::end(known);
}

// The backend's descriptor type numbers are the Vulkan ones; only the ones this version knows
// are accepted.
bool knownDescriptorType(std::uint32_t type) {
  constexpr std::uint32_t known[] = {
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLER),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_INPUT_ATTACHMENT),
      valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
  };
  return std::ranges::find(known, type) != std::end(known);
}

bool isStorageType(std::uint32_t type) {
  return type == valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_IMAGE) ||
         type == valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) ||
         type == valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER) ||
         type == valueOf(SPV_REFLECT_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
}

auto Builder::addDescriptors(const SpvReflectEntryPoint &entry, gfx::ReflectedEntryPoint &out)
    -> terreate::Result<void> {
  std::uint64_t total = 0;
  for (std::uint32_t s = 0; s < entry.descriptor_set_count; ++s)
    total += entry.descriptor_sets[s].binding_count;
  if (total > limits_.max_descriptor_bindings)
    return fail(SpirvReflectError::limit_exceeded,
                "entry point " + out.name + " uses " + std::to_string(total) +
                    " descriptor bindings, the limit is " +
                    std::to_string(limits_.max_descriptor_bindings));
  for (std::uint32_t s = 0; s < entry.descriptor_set_count; ++s) {
    const SpvReflectDescriptorSet &set = entry.descriptor_sets[s];
    for (std::uint32_t b = 0; b < set.binding_count; ++b) {
      const SpvReflectDescriptorBinding *binding = set.bindings[b];
      if (binding == nullptr)
        return fail(SpirvReflectError::backend_failure, "the backend returned a null binding");
      gfx::ReflectionLocation location{out.name, binding->word_offset.binding, binding->spirv_id};
      const std::uint32_t descriptor_type = rawValue(binding->descriptor_type);
      if (!knownDescriptorType(descriptor_type)) {
        auto finding = addFinding(
            gfx::ReflectionFindingKind::unsupported,
            gfx::ReflectionFindingCode::unsupported_descriptor_type,
            "set " + std::to_string(binding->set) + " binding " + std::to_string(binding->binding) +
                " has descriptor type " + std::to_string(descriptor_type) +
                ", which has no Vulkan descriptor type known to this version; it is not listed",
            std::move(location));
        if (!finding)
          return finding;
        continue;
      }
      gfx::ReflectedDescriptorBinding value;
      value.set = binding->set;
      value.binding = binding->binding;
      value.descriptor_type = static_cast<vk::DescriptorType>(descriptor_type);
      value.stages = static_cast<vk::ShaderStageFlagBits>(rawValue(entry.shader_stage));
      value.name = text(binding->name);

      bool specialized_length = false;
      bool runtime_length = false;
      std::uint64_t total_count = 1;
      if (binding->type_description != nullptr) {
        const auto &array = binding->type_description->traits.array;
        const std::uint32_t dims =
            std::min(array.dims_count, std::uint32_t{SPV_REFLECT_MAX_ARRAY_DIMS});
        for (std::uint32_t d = 0; d < dims; ++d)
          if (array.spec_constant_op_ids[d] != no_spec_id)
            specialized_length = true;
      }
      for (std::uint32_t d = 0;
           d < std::min(binding->array.dims_count, std::uint32_t{SPV_REFLECT_MAX_ARRAY_DIMS});
           ++d) {
        if (binding->array.dims[d] == SPV_REFLECT_ARRAY_DIM_RUNTIME)
          runtime_length = true;
        else
          total_count *= binding->array.dims[d];
        if (total_count > std::numeric_limits<std::uint32_t>::max())
          return fail(SpirvReflectError::limit_exceeded,
                      "set " + std::to_string(binding->set) + " binding " +
                          std::to_string(binding->binding) + " has more than 2^32 descriptors");
      }
      if (specialized_length) {
        value.count_kind = gfx::ReflectedCountKind::specialization_dependent;
        value.count = binding->count;
        auto finding = addFinding(
            gfx::ReflectionFindingKind::ambiguous,
            gfx::ReflectionFindingCode::specialization_dependent_descriptor_count,
            "set " + std::to_string(binding->set) + " binding " + std::to_string(binding->binding) +
                " is an array whose length is a specialization constant; count " +
                std::to_string(binding->count) + " is only its default",
            location);
        if (!finding)
          return finding;
      } else if (runtime_length) {
        value.count_kind = gfx::ReflectedCountKind::runtime_array;
        value.count = 0;
        auto finding = addFinding(
            gfx::ReflectionFindingKind::informational,
            gfx::ReflectionFindingCode::runtime_descriptor_array,
            "set " + std::to_string(binding->set) + " binding " + std::to_string(binding->binding) +
                " is an unsized descriptor array; its count is the application's to choose",
            location);
        if (!finding)
          return finding;
      } else {
        value.count = static_cast<std::uint32_t>(total_count);
      }
      if (isStorageType(descriptor_type)) {
        const bool non_writable =
            (binding->decoration_flags & SPV_REFLECT_DECORATION_NON_WRITABLE) != 0;
        const bool non_readable =
            (binding->decoration_flags & SPV_REFLECT_DECORATION_NON_READABLE) != 0;
        value.access = non_writable && !non_readable   ? gfx::ReflectedAccess::read_only
                       : non_readable && !non_writable ? gfx::ReflectedAccess::write_only
                                                       : gfx::ReflectedAccess::read_write;
      }
      out.descriptor_bindings.push_back(std::move(value));
    }
  }
  return {};
}

auto Builder::addPushConstants(SpvReflectShaderModule &module, const SpvReflectEntryPoint &entry,
                               gfx::ReflectedEntryPoint &out) -> terreate::Result<void> {
  // The blocks this entry point uses are found through its own list of used ids, never through its
  // name (two entry points of different stages may share one).
  std::vector<const SpvReflectBlockVariable *> blocks;
  for (std::uint32_t i = 0; i < module.push_constant_block_count; ++i) {
    const SpvReflectBlockVariable *candidate = &module.push_constant_blocks[i];
    const std::uint32_t *used = entry.used_push_constants;
    if (used != nullptr && std::find(used, used + entry.used_push_constant_count,
                                     candidate->spirv_id) != used + entry.used_push_constant_count)
      blocks.push_back(candidate);
  }
  const auto count = static_cast<std::uint32_t>(blocks.size());
  if (count == 0)
    return {};
  if (count > 1) {
    auto finding =
        addFinding(gfx::ReflectionFindingKind::unsupported,
                   gfx::ReflectionFindingCode::unsupported_push_constant_block,
                   "entry point " + out.name + " uses " + std::to_string(count) +
                       " push constant blocks (Vulkan allows one per entry point); none is listed",
                   {out.name, 0, 0});
    return finding;
  }
  const SpvReflectBlockVariable *block = blocks.front();
  // The block's offset is the lowest member offset and its size the end of the last member.
  std::uint64_t members_end = 0;
  for (std::uint32_t m = 0; m < block->member_count; ++m)
    members_end = std::max<std::uint64_t>(
        members_end, static_cast<std::uint64_t>(block->members[m].offset) + block->members[m].size);
  if (block->member_count == 0 || block->offset == std::numeric_limits<std::uint32_t>::max() ||
      block->size <= block->offset || block->size < members_end) {
    return addFinding(gfx::ReflectionFindingKind::unsupported,
                      gfx::ReflectionFindingCode::unsupported_push_constant_block,
                      "the push constant block of entry point " + out.name +
                          " has no consistent byte range (offset " + std::to_string(block->offset) +
                          ", size " + std::to_string(block->size) + "); it is not listed",
                      {out.name, block->word_offset.offset, block->spirv_id});
  }
  gfx::ReflectedPushConstantRange range;
  range.offset = block->offset;
  range.size = block->size - block->offset;
  range.stages = static_cast<vk::ShaderStageFlagBits>(rawValue(entry.shader_stage));
  range.name = text(block->name);
  out.push_constant_ranges.push_back(std::move(range));
  return {};
}

// Vertex input locations a type of this width and component count takes (64-bit three- and
// four-component vectors take two).
std::uint32_t locationsPerElement(const SpvReflectInterfaceVariable &variable) {
  const auto &numeric = variable.numeric;
  const std::uint32_t components =
      numeric.matrix.column_count > 0 ? numeric.matrix.row_count : numeric.vector.component_count;
  return numeric.scalar.width == 64 && components > 2 ? 2U : 1U;
}

auto Builder::addVertexInputs(const SpvReflectEntryPoint &entry, gfx::ReflectedEntryPoint &out)
    -> terreate::Result<void> {
  if (rawValue(entry.shader_stage) != valueOf(SPV_REFLECT_SHADER_STAGE_VERTEX_BIT))
    return {};
  for (std::uint32_t i = 0; i < entry.input_variable_count; ++i) {
    const SpvReflectInterfaceVariable *variable = entry.input_variables[i];
    if (variable == nullptr)
      return fail(SpirvReflectError::backend_failure, "the backend returned a null input variable");
    // Built-ins (gl_VertexIndex, ...) are not vertex attributes.
    if (variable->built_in != -1 ||
        (variable->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0)
      continue;
    gfx::ReflectionLocation location{out.name, variable->word_offset.location, variable->spirv_id};
    const std::string label = variable->name != nullptr && variable->name[0] != '\0'
                                  ? std::string("vertex input ") + variable->name
                                  : "a vertex input";
    if (variable->location == no_location ||
        rawValue(variable->format) == valueOf(SPV_REFLECT_FORMAT_UNDEFINED)) {
      auto finding = addFinding(
          gfx::ReflectionFindingKind::unsupported,
          gfx::ReflectionFindingCode::unsupported_vertex_input_format,
          label + " of entry point " + out.name +
              " has a type with no vertex attribute format (or no location); it is not listed",
          std::move(location));
      if (!finding)
        return finding;
      continue;
    }
    // Elements: array dimensions multiplied, times the matrix columns.
    std::uint64_t elements =
        variable->numeric.matrix.column_count > 0 ? variable->numeric.matrix.column_count : 1U;
    bool literal_length = true;
    const std::uint32_t dims =
        std::min(variable->array.dims_count, std::uint32_t{SPV_REFLECT_MAX_ARRAY_DIMS});
    for (std::uint32_t d = 0; d < dims; ++d) {
      if (variable->array.dims[d] == 0 || variable->array.spec_constant_op_ids[d] != no_spec_id) {
        literal_length = false;
        break;
      }
      elements *= variable->array.dims[d];
      if (elements > limits_.max_vertex_inputs)
        break;
    }
    if (!literal_length) {
      auto finding = addFinding(gfx::ReflectionFindingKind::unsupported,
                                gfx::ReflectionFindingCode::unsupported_vertex_input_array,
                                label + " of entry point " + out.name +
                                    " is an array whose length is not a literal; it is not listed",
                                std::move(location));
      if (!finding)
        return finding;
      continue;
    }
    if (out.vertex_inputs.size() + elements > limits_.max_vertex_inputs)
      return fail(SpirvReflectError::limit_exceeded, "entry point " + out.name + " has more than " +
                                                         std::to_string(limits_.max_vertex_inputs) +
                                                         " vertex input locations");
    const std::uint32_t step = locationsPerElement(*variable);
    const std::uint64_t last_location =
        static_cast<std::uint64_t>(variable->location) + (elements - 1U) * step;
    if (last_location >= no_location)
      return fail(SpirvReflectError::unsupported_spirv,
                  label + " of entry point " + out.name + " has a location that overflows");
    if (elements > 1) {
      auto finding =
          addFinding(gfx::ReflectionFindingKind::informational,
                     gfx::ReflectionFindingCode::vertex_input_expanded,
                     label + " of entry point " + out.name +
                         " is a matrix or array; it is listed as " + std::to_string(elements) +
                         " locations starting at " + std::to_string(variable->location),
                     location);
      if (!finding)
        return finding;
    }
    for (std::uint64_t element = 0; element < elements; ++element) {
      gfx::ReflectedVertexInput input;
      input.location = static_cast<std::uint32_t>(variable->location + element * step);
      input.format = static_cast<vk::Format>(rawValue(variable->format));
      input.name = text(variable->name);
      out.vertex_inputs.push_back(std::move(input));
    }
  }
  std::ranges::stable_sort(out.vertex_inputs, {}, &gfx::ReflectedVertexInput::location);
  return {};
}

auto Builder::addEntryPoint(SpvReflectShaderModule &module, const SpvReflectEntryPoint &entry)
    -> terreate::Result<void> {
  const std::string name = text(entry.name);
  if (!singleKnownStage(rawValue(entry.shader_stage))) {
    return addFinding(gfx::ReflectionFindingKind::unsupported,
                      gfx::ReflectionFindingCode::unsupported_execution_model,
                      "entry point " + name + " has execution model " +
                          std::to_string(rawValue(entry.spirv_execution_model)) +
                          ", which has no Vulkan shader stage; the entry point is not listed",
                      {name, 0, entry.id});
  }
  gfx::ReflectedEntryPoint out;
  out.name = name;
  out.stage = static_cast<vk::ShaderStageFlagBits>(rawValue(entry.shader_stage));
  if (std::ranges::any_of(result_.entry_points, [&out](const gfx::ReflectedEntryPoint &other) {
        return other.name == out.name && other.stage == out.stage;
      })) {
    if (auto finding =
            addFinding(gfx::ReflectionFindingKind::ambiguous,
                       gfx::ReflectionFindingCode::duplicate_entry_point,
                       "the module declares entry point " + name + " twice for the same stage",
                       {name, 0, entry.id});
        !finding)
      return finding;
  }
  if (out.stage == vk::ShaderStageFlagBits::eCompute ||
      out.stage == vk::ShaderStageFlagBits::eTaskEXT ||
      out.stage == vk::ShaderStageFlagBits::eMeshEXT) {
    const std::uint32_t spec_marker = std::numeric_limits<std::uint32_t>::max();
    const std::uint32_t sizes[3] = {entry.local_size.x, entry.local_size.y, entry.local_size.z};
    for (std::size_t axis = 0; axis < 3; ++axis) {
      if (sizes[axis] == spec_marker)
        out.local_size_specialized = true;
      else
        out.local_size[axis] = sizes[axis];
    }
    if (out.local_size_specialized) {
      if (auto finding = addFinding(gfx::ReflectionFindingKind::ambiguous,
                                    gfx::ReflectionFindingCode::specialization_dependent_local_size,
                                    "the workgroup size of entry point " + name +
                                        " is (partly) a specialization constant; an axis that is "
                                        "not fixed is listed as 0",
                                    {name, 0, entry.id});
          !finding)
        return finding;
    }
  }
  if (auto done = addDescriptors(entry, out); !done)
    return done;
  if (auto done = addPushConstants(module, entry, out); !done)
    return done;
  if (auto done = addVertexInputs(entry, out); !done)
    return done;
  result_.entry_points.push_back(std::move(out));
  return {};
}

std::uint64_t scalarBits(const SpvReflectSpecializationConstant &constant,
                         std::span<const std::uint32_t> words, std::uint32_t width) {
  const auto *data = static_cast<const std::uint8_t *>(constant.default_value);
  const std::uint32_t size = std::min<std::uint32_t>(constant.default_value_size, 8U);
  std::uint64_t bits = 0;
  if (data != nullptr && size > 0) {
    // A literal that points into the module must lie inside it (the backend derives the size from
    // the instruction length); the two fixed bool values it points at are inside no module.
    const auto *begin = reinterpret_cast<const std::uint8_t *>(words.data());
    const auto *end = begin + words.size() * sizeof(std::uint32_t);
    const bool inside = std::less_equal<const std::uint8_t *>{}(begin, data) &&
                        std::less_equal<const std::uint8_t *>{}(data + size, end);
    const bool bool_value =
        constant.type_description != nullptr &&
        (constant.type_description->type_flags & SPV_REFLECT_TYPE_FLAG_BOOL) != 0;
    if (inside || bool_value) {
      for (std::uint32_t i = 0; i < size; ++i)
        bits |= static_cast<std::uint64_t>(data[i])
                << (8U * i); // SPIR-V words are little-endian values
    }
  }
  if (width < 64)
    bits &= (std::uint64_t{1} << width) - 1U;
  return bits;
}

auto Builder::addSpecializationConstants(const SpvReflectShaderModule &module)
    -> terreate::Result<void> {
  if (module.spec_constant_count > limits_.max_specialization_constants)
    return fail(SpirvReflectError::limit_exceeded,
                "the module has " + std::to_string(module.spec_constant_count) +
                    " specialization constants, the limit is " +
                    std::to_string(limits_.max_specialization_constants));
  // The backend lists one entry per SpecId decoration. A constant id may be decorated on several
  // result ids (a compiler does that for workgroup size ids); identical declarations collapse,
  // different ones are reported.
  std::map<std::uint32_t, std::vector<gfx::ReflectedSpecializationConstant>> by_id;
  for (std::uint32_t i = 0; i < module.spec_constant_count; ++i) {
    const SpvReflectSpecializationConstant &constant = module.spec_constants[i];
    const SpvReflectTypeDescription *type = constant.type_description;
    const std::uint32_t flags = type == nullptr ? 0U : type->type_flags;
    gfx::ReflectedSpecializationConstant value;
    value.constant_id = constant.constant_id;
    value.name = text(constant.name);
    std::uint32_t width = 0;
    if ((flags & SPV_REFLECT_TYPE_FLAG_BOOL) != 0 && (flags & SPV_REFLECT_TYPE_FLAG_VECTOR) == 0) {
      value.kind = gfx::ReflectedScalarKind::boolean;
      value.bit_width = 1;
      value.size_bytes = 4;
      width = 32;
    } else if (type != nullptr &&
               (flags & (SPV_REFLECT_TYPE_FLAG_INT | SPV_REFLECT_TYPE_FLAG_FLOAT)) != 0 &&
               (flags & (SPV_REFLECT_TYPE_FLAG_VECTOR | SPV_REFLECT_TYPE_FLAG_MATRIX |
                         SPV_REFLECT_TYPE_FLAG_ARRAY | SPV_REFLECT_TYPE_FLAG_STRUCT)) == 0 &&
               (type->traits.numeric.scalar.width == 8 || type->traits.numeric.scalar.width == 16 ||
                type->traits.numeric.scalar.width == 32 ||
                type->traits.numeric.scalar.width == 64)) {
      width = type->traits.numeric.scalar.width;
      value.bit_width = width;
      value.size_bytes = width / 8U;
      value.kind = (flags & SPV_REFLECT_TYPE_FLAG_FLOAT) != 0
                       ? gfx::ReflectedScalarKind::floating
                       : (type->traits.numeric.scalar.signedness != 0
                              ? gfx::ReflectedScalarKind::signed_integer
                              : gfx::ReflectedScalarKind::unsigned_integer);
    } else {
      if (auto finding =
              addFinding(gfx::ReflectionFindingKind::unsupported,
                         gfx::ReflectionFindingCode::unsupported_specialization_constant,
                         "specialization constant id " + std::to_string(constant.constant_id) +
                             " is not a bool, integer or float scalar; it is not listed",
                         {{}, 0, constant.spirv_id});
          !finding)
        return finding;
      continue;
    }
    value.default_value_bits = scalarBits(constant, words_, width);
    auto &same_id = by_id[value.constant_id];
    const auto same_declaration = [&value](const gfx::ReflectedSpecializationConstant &other) {
      return other.kind == value.kind && other.bit_width == value.bit_width &&
             other.default_value_bits == value.default_value_bits;
    };
    if (std::ranges::none_of(same_id, same_declaration))
      same_id.push_back(std::move(value));
  }
  for (auto &[id, declarations] : by_id) {
    if (declarations.size() > 1) {
      if (auto finding =
              addFinding(gfx::ReflectionFindingKind::ambiguous,
                         gfx::ReflectionFindingCode::duplicate_specialization_constant_id,
                         "specialization constant id " + std::to_string(id) + " is declared " +
                             std::to_string(declarations.size()) +
                             " times with different types or defaults; "
                             "all are listed",
                         {{}, 0, 0});
          !finding)
        return finding;
    }
    for (auto &declaration : declarations)
      result_.specialization_constants.push_back(std::move(declaration));
  }
  return {};
}

auto Builder::checkBindingsAcrossEntryPoints() -> terreate::Result<void> {
  struct First {
    const gfx::ReflectedDescriptorBinding *binding;
  };
  std::map<std::pair<std::uint32_t, std::uint32_t>, First> first;
  std::map<std::pair<std::uint32_t, std::uint32_t>, bool> reported;
  for (const auto &entry : result_.entry_points) {
    for (const auto &binding : entry.descriptor_bindings) {
      const auto key = std::pair{binding.set, binding.binding};
      const auto [position, inserted] = first.try_emplace(key, First{&binding});
      if (inserted)
        continue;
      const auto &other = *position->second.binding;
      const auto same_count =
          other.count_kind == binding.count_kind && other.count == binding.count;
      if (other.descriptor_type == binding.descriptor_type && same_count)
        continue;
      if (reported[key])
        continue;
      reported[key] = true;
      if (auto finding = addFinding(
              gfx::ReflectionFindingKind::ambiguous,
              gfx::ReflectionFindingCode::conflicting_binding,
              "set " + std::to_string(binding.set) + " binding " + std::to_string(binding.binding) +
                  " is declared with different descriptor types or counts; it cannot be merged "
                  "into one layout binding without a decision",
              {entry.name, 0, 0});
          !finding)
        return finding;
    }
  }
  return {};
}

auto Builder::build(SpvReflectShaderModule &module) -> terreate::Result<gfx::ShaderReflection> {
  if (module.entry_point_count > limits_.max_entry_points)
    return fail(SpirvReflectError::limit_exceeded,
                "the module has " + std::to_string(module.entry_point_count) +
                    " entry points, the limit is " + std::to_string(limits_.max_entry_points));
  for (std::uint32_t e = 0; e < module.entry_point_count; ++e) {
    if (auto done = addEntryPoint(module, module.entry_points[e]); !done)
      return std::unexpected(done.error());
  }
  if (auto done = addSpecializationConstants(module); !done)
    return std::unexpected(done.error());
  if (auto done = checkBindingsAcrossEntryPoints(); !done)
    return std::unexpected(done.error());
  return std::move(result_);
}

auto reflectChecked(std::span<const std::uint32_t> words, const ReflectionRequest &request)
    -> terreate::Result<gfx::ShaderReflection> {
  try {
    if (auto done = checkLimits(words, request.limits); !done)
      return std::unexpected(done.error());
    if (auto done = Validator{}.validate(words); !done)
      return std::unexpected(done.error());
    if (auto done = checkArrayNesting(words); !done)
      return std::unexpected(done.error());
    BackendModule backend;
    if (const auto result = backend.create(words); result != SPV_REFLECT_RESULT_SUCCESS)
      return std::unexpected(mapBackendFailure(result));
    return Builder(words, request.limits).build(backend.get());
  } catch (const std::bad_alloc &) {
    return fail(SpirvReflectError::out_of_memory, "an allocation failed");
  } catch (const std::length_error &) {
    return fail(SpirvReflectError::out_of_memory, "a result exceeds the maximum size");
  }
}

} // namespace

auto spirv_reflect_error_category() noexcept -> const std::error_category & {
  static const SpirvReflectErrorCategory category;
  return category;
}

auto make_error_code(SpirvReflectError error) noexcept -> std::error_code {
  return {static_cast<int>(error), spirv_reflect_error_category()};
}

auto reflectSpirv(const graphics::SpirvBinary &binary, const ReflectionRequest &request)
    -> terreate::Result<graphics::ShaderReflection> {
  if (!binary.valid())
    return fail(SpirvReflectError::invalid_binary, "the SpirvBinary is invalid (moved-from)");
  return reflectChecked(binary.words(), request);
}

auto reflectSpirv(std::span<const std::uint32_t> words, const ReflectionRequest &request)
    -> terreate::Result<graphics::ShaderReflection> {
  // The words are checked by their header only; a copy is avoided: the header checks are
  // SpirvBinary's, and reflectChecked adds the structural ones.
  constexpr std::size_t min_words = header_words;
  if (words.size() < min_words || words[0] != 0x07230203U)
    return fail(SpirvReflectError::invalid_binary, "the words are not a SPIR-V binary");
  auto binary = graphics::SpirvBinary::fromWords(words.first(min_words));
  if (!binary)
    return fail(SpirvReflectError::invalid_binary, binary.error().detail());
  return reflectChecked(words, request);
}

} // namespace terreate::adapter::graphics_spirv_reflect
