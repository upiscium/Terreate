// #262: the ShaderReflection value type and the pure functions that turn reflected metadata into
// the plain values the explicit builders take (descriptor set layout descriptions, push constant
// ranges, specialization map entries, a vertex attribute comparison). CPU-only: no Vulkan device,
// no SPIR-V, no Adapter; the reflections are built by hand. The functions create no Vulkan object,
// so there is nothing to destroy and no validation layer to run.
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/reflection_conversion.hpp>
#include <terreate/graphics/shader_reflection.hpp>
#include <terreate/graphics/specialization.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::graphics;

const char *test_name = "graphics.reflection_conversion";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

// Plain values the application can copy and compare, and nothing that needs a Device.
static_assert(std::is_copy_constructible_v<ShaderReflection>);
static_assert(std::is_copy_assignable_v<ShaderReflection>);
static_assert(std::is_nothrow_move_constructible_v<ShaderReflection>);
static_assert(std::is_copy_constructible_v<ReflectedEntryPoint>);
static_assert(std::is_copy_constructible_v<ReflectionFinding>);

using Error = ReflectionConversionError;

template <class Value>
bool failedWith(const terreate::Result<Value> &result, Error error, const char *message) {
  if (!check(!result.has_value(), message))
    return false;
  const bool same = result.error().code() == make_error_code(error);
  if (!same)
    std::fprintf(stderr, "%s: expected %s, got %s: %s (%s)\n", test_name,
                 make_error_code(error).message().c_str(), result.error().code().message().c_str(),
                 result.error().detail().c_str(), message);
  return check(same, message);
}

struct Slot {
  std::uint32_t set;
  std::uint32_t binding;
};

ReflectedDescriptorBinding binding(Slot slot, vk::DescriptorType type,
                                   vk::ShaderStageFlagBits stage, std::uint32_t count = 1,
                                   ReflectedCountKind kind = ReflectedCountKind::fixed) {
  ReflectedDescriptorBinding value;
  value.set = slot.set;
  value.binding = slot.binding;
  value.descriptor_type = type;
  value.count_kind = kind;
  value.count = count;
  value.stages = stage;
  return value;
}

ReflectedEntryPoint entry(vk::ShaderStageFlagBits stage,
                          std::vector<ReflectedDescriptorBinding> bindings = {},
                          std::vector<ReflectedPushConstantRange> ranges = {}) {
  ReflectedEntryPoint value;
  value.name = "main";
  value.stage = stage;
  value.descriptor_bindings = std::move(bindings);
  value.push_constant_ranges = std::move(ranges);
  return value;
}

constexpr auto vertex = vk::ShaderStageFlagBits::eVertex;
constexpr auto fragment = vk::ShaderStageFlagBits::eFragment;
constexpr auto compute = vk::ShaderStageFlagBits::eCompute;

vk::PhysicalDeviceLimits generousLimits() {
  vk::PhysicalDeviceLimits limits{};
  const auto big = std::numeric_limits<std::uint32_t>::max();
  limits.maxPerStageDescriptorSamplers = big;
  limits.maxPerStageDescriptorUniformBuffers = big;
  limits.maxPerStageDescriptorStorageBuffers = big;
  limits.maxPerStageDescriptorSampledImages = big;
  limits.maxPerStageDescriptorStorageImages = big;
  limits.maxPerStageDescriptorInputAttachments = big;
  limits.maxPerStageResources = big;
  limits.maxDescriptorSetSamplers = big;
  limits.maxDescriptorSetUniformBuffers = big;
  limits.maxDescriptorSetUniformBuffersDynamic = big;
  limits.maxDescriptorSetStorageBuffers = big;
  limits.maxDescriptorSetStorageBuffersDynamic = big;
  limits.maxDescriptorSetSampledImages = big;
  limits.maxDescriptorSetStorageImages = big;
  limits.maxDescriptorSetInputAttachments = big;
  return limits;
}

// ---------------------------------------------------------------------------------------

void descriptorSets() {
  using enum vk::DescriptorType;
  const ReflectedEntryPoint v =
      entry(vertex, {binding({0, 0}, eUniformBuffer, vertex), binding({2, 5}, eSampler, vertex)});
  const ReflectedEntryPoint f =
      entry(fragment, {binding({0, 0}, eUniformBuffer, fragment),
                       binding({0, 1}, eCombinedImageSampler, fragment, 4),
                       binding({1, 3}, eStorageBuffer, fragment)});

  const std::vector<ReflectedEntryPoint> both{v, f};
  check(usedDescriptorSets(both) == std::vector<std::uint32_t>{0, 1, 2},
        "the sets in use, ascending, without repeats");
  check(usedDescriptorSets(std::vector<ReflectedEntryPoint>{}).empty(), "no entry points, no sets");

  // One entry point: exactly what the shader says, in the type createDescriptorSetLayout takes.
  const auto single = descriptorSetLayoutDescription(f, 0);
  if (check(single.has_value(), "one entry point converts")) {
    const std::vector<DescriptorSetLayoutBindingDescription> expected{
        {0, eUniformBuffer, 1, fragment},
        {1, eCombinedImageSampler, 4, fragment},
    };
    check(single->bindings == expected, "binding number, type, count and stage of each binding");
    check(validateDescriptorSetLayoutDescription(*single, generousLimits()).has_value(),
          "the converted description passes the existing description validator");
  }

  // Two entry points: the same binding gets both stages, others keep their own.
  const auto merged = descriptorSetLayoutDescription(both, 0);
  if (check(merged.has_value(), "two entry points merge when they agree")) {
    const std::vector<DescriptorSetLayoutBindingDescription> expected{
        {0, eUniformBuffer, 1, vertex | fragment},
        {1, eCombinedImageSampler, 4, fragment},
    };
    check(merged->bindings == expected,
          "stages of identical bindings are ORed when entry points are passed together");
  }
  const auto other_set = descriptorSetLayoutDescription(both, 2);
  check(other_set.has_value() && other_set->bindings.size() == 1 &&
            other_set->bindings[0] == DescriptorSetLayoutBindingDescription{5, eSampler, 1, vertex},
        "the set index selects the bindings");
  const auto unused = descriptorSetLayoutDescription(both, 7);
  check(unused.has_value() && unused->bindings.empty(),
        "a set nobody uses is an empty description");

  // Bindings come out ascending by binding number whatever the order of the reflection.
  const ReflectedEntryPoint shuffled =
      entry(compute, {binding({0, 9}, eSampler, compute), binding({0, 2}, eStorageImage, compute),
                      binding({0, 4}, eUniformBuffer, compute)});
  const auto ordered = descriptorSetLayoutDescription(shuffled, 0);
  check(ordered.has_value() && ordered->bindings.size() == 3 && ordered->bindings[0].binding == 2 &&
            ordered->bindings[1].binding == 4 && ordered->bindings[2].binding == 9,
        "ascending by binding number");
}

void descriptorConflicts() {
  using enum vk::DescriptorType;
  const ReflectedEntryPoint v = entry(vertex, {binding({0, 0}, eUniformBuffer, vertex)});
  const ReflectedEntryPoint f_type = entry(fragment, {binding({0, 0}, eStorageBuffer, fragment)});
  const ReflectedEntryPoint f_count =
      entry(fragment, {binding({0, 0}, eUniformBuffer, fragment, 2)});
  failedWith(descriptorSetLayoutDescription(std::vector{v, f_type}, 0),
             Error::conflicting_descriptor_type,
             "the same binding as two different types is never guessed");
  failedWith(descriptorSetLayoutDescription(std::vector{v, f_count}, 0),
             Error::conflicting_descriptor_count, "nor the same binding with two counts");
  // The conflict is about one set only.
  check(descriptorSetLayoutDescription(std::vector{v, f_type}, 1).has_value(),
        "a conflict in set 0 does not matter for set 1");
  // The same entry point alone cannot conflict with itself unless it declares the binding twice.
  const ReflectedEntryPoint twice = entry(
      compute, {binding({0, 0}, eUniformBuffer, compute), binding({0, 0}, eSampler, compute)});
  failedWith(descriptorSetLayoutDescription(twice, 0), Error::conflicting_descriptor_type,
             "a binding declared twice with two types in one entry point");

  const std::string detail = [&] {
    const auto result = descriptorSetLayoutDescription(std::vector{v, f_type}, 0);
    return result ? std::string{} : result.error().detail();
  }();
  check(detail.find("set 0 binding 0") != std::string::npos, "the error names the binding");

  // Unresolved counts.
  const ReflectedEntryPoint runtime = entry(
      fragment, {binding({0, 0}, eSampledImage, fragment, 0, ReflectedCountKind::runtime_array)});
  const ReflectedEntryPoint specialized = entry(
      fragment,
      {binding({0, 0}, eSampledImage, fragment, 8, ReflectedCountKind::specialization_dependent)});
  failedWith(descriptorSetLayoutDescription(runtime, 0), Error::unresolved_descriptor_count,
             "an unsized array has no count to convert");
  failedWith(descriptorSetLayoutDescription(specialized, 0), Error::unresolved_descriptor_count,
             "a specialization-dependent length is not guessed from its default either");
  DescriptorConversionOptions options;
  options.unresolved_count = 64;
  const auto explicit_runtime = descriptorSetLayoutDescription(runtime, 0, options);
  check(explicit_runtime.has_value() && explicit_runtime->bindings.size() == 1 &&
            explicit_runtime->bindings[0].descriptor_count == 64,
        "the application's explicit count is used for an unsized array");
  const auto explicit_spec = descriptorSetLayoutDescription(specialized, 0, options);
  check(explicit_spec.has_value() && explicit_spec->bindings[0].descriptor_count == 64,
        "and for a specialization-dependent length");
  // An unresolved binding of a different set does not matter.
  check(descriptorSetLayoutDescription(runtime, 1).has_value(), "set 1 has no unresolved binding");
  // The explicit count does not replace a fixed one.
  const ReflectedEntryPoint fixed = entry(fragment, {binding({0, 0}, eSampler, fragment, 3)});
  const auto fixed_result = descriptorSetLayoutDescription(fixed, 0, options);
  check(fixed_result.has_value() && fixed_result->bindings[0].descriptor_count == 3,
        "a fixed count stays as the shader declares it");

  failedWith(
      descriptorSetLayoutDescription(entry(compute, {binding({0, 0}, eSampler, compute, 0)}), 0),
      Error::invalid_reflection, "a fixed count of 0 cannot be a layout binding");
  ReflectedDescriptorBinding no_stage = binding({0, 0}, eSampler, compute);
  no_stage.stages = {};
  failedWith(descriptorSetLayoutDescription(entry(compute, {no_stage}), 0),
             Error::invalid_reflection, "an empty stage mask is refused");
}

void pushConstants() {
  const auto range = [](std::uint32_t offset, std::uint32_t size, vk::ShaderStageFlagBits stage) {
    return ReflectedPushConstantRange{offset, size, stage, "pc"};
  };
  const auto v = entry(vertex, {}, {range(16, 16, vertex)});
  const auto f = entry(fragment, {}, {range(16, 16, fragment)});
  const auto c = entry(compute, {}, {range(0, 12, compute)});

  const auto single = pushConstantRanges(c);
  check(single.has_value() &&
            *single == std::vector<vk::PushConstantRange>{vk::PushConstantRange{compute, 0, 12}},
        "a range is its stage, offset and size");
  const auto merged = pushConstantRanges(std::vector{v, f});
  check(merged.has_value() && *merged == std::vector<vk::PushConstantRange>{vk::PushConstantRange{
                                             vertex | fragment, 16, 16}},
        "identical ranges of two entry points are one range with both stages");
  const auto separate = pushConstantRanges(std::vector{v, c});
  check(separate.has_value() &&
            *separate == std::vector<vk::PushConstantRange>{vk::PushConstantRange{compute, 0, 12},
                                                            vk::PushConstantRange{vertex, 16, 16}},
        "different ranges of different stages stay separate, ascending by offset");
  const auto different = entry(fragment, {}, {range(16, 32, fragment)});
  const auto disjoint = pushConstantRanges(std::vector{v, different});
  check(disjoint.has_value() && disjoint->size() == 2,
        "overlapping ranges of different stages are allowed");
  failedWith(
      pushConstantRanges(std::vector{f, different}), Error::conflicting_push_constant_range,
      "one stage with two different ranges is a conflict (Vulkan: a stage is in one range only)");
  check(pushConstantRanges(std::vector{f, f}).has_value(),
        "the same entry point passed twice agrees with itself");

  const auto none = pushConstantRanges(entry(compute));
  check(none.has_value() && none->empty(), "no push constants, no ranges");
  const auto zero = pushConstantRanges(entry(compute, {}, {range(0, 0, compute)}));
  check(zero.has_value() && zero->empty(), "a range of size 0 is not a range");
  failedWith(pushConstantRanges(entry(
                 compute, {}, {range(std::numeric_limits<std::uint32_t>::max(), 8, compute)})),
             Error::invalid_reflection, "a range that ends beyond 32 bits");
  ReflectedPushConstantRange no_stage{0, 4, {}, ""};
  failedWith(pushConstantRanges(entry(compute, {}, {no_stage})), Error::invalid_reflection,
             "an empty stage mask is refused");

  // The converted ranges pass the existing description validator.
  if (merged) {
    PipelineLayoutDescription description;
    description.push_constant_ranges = *merged;
    check(validatePipelineLayoutDescription(description, 128).has_value(),
          "converted ranges pass the pipeline layout description validator");
  }
}

struct ConstantArgs {
  std::uint32_t id;
  ReflectedScalarKind kind;
  std::uint32_t width;
  std::uint64_t bits;
};

ReflectedSpecializationConstant constant(ConstantArgs args) {
  ReflectedSpecializationConstant value;
  value.constant_id = args.id;
  value.kind = args.kind;
  value.bit_width = args.width;
  value.size_bytes = args.kind == ReflectedScalarKind::boolean ? 4U : args.width / 8U;
  value.default_value_bits = args.bits;
  return value;
}

void specializationConstants() {
  ShaderReflection reflection;
  reflection.specialization_constants = {
      constant({9, ReflectedScalarKind::floating, 32, 0x3fc00000U}),
      constant({3, ReflectedScalarKind::unsigned_integer, 32, 7}),
      constant({5, ReflectedScalarKind::boolean, 1, 1}),
      constant({12, ReflectedScalarKind::floating, 64, 0}),
      constant({3, ReflectedScalarKind::unsigned_integer, 32, 7}),
  };
  check(specializationConstantIds(reflection) == std::vector<std::uint32_t>{3, 5, 9, 12},
        "ids ascending, once each");
  const auto entries = specializationMapEntries(reflection);
  if (check(entries.has_value(), "the entries convert")) {
    const std::vector<vk::SpecializationMapEntry> expected{
        {3, 0, 4}, {5, 4, 4}, {9, 8, 4}, {12, 12, 8}};
    check(
        *entries == expected,
        "one entry per id, ascending, packed from 0 with the constant's size (a bool is 4 bytes)");
    // The application fills the data for those offsets; the result passes the validator.
    SpecializationDescription description;
    description.map_entries = *entries;
    description.data.assign(20, std::byte{0});
    check(validateSpecializationDescription(description).has_value(),
          "the entries pass the specialization description validator");
  }
  check(specializationMapEntries(ShaderReflection{}).has_value() &&
            specializationMapEntries(ShaderReflection{})->empty(),
        "no constants, no entries");

  reflection.specialization_constants.push_back(
      constant({5, ReflectedScalarKind::signed_integer, 32, 1}));
  failedWith(specializationMapEntries(reflection), Error::conflicting_specialization_constant,
             "the same id as two different types");
  ShaderReflection broken;
  auto zero_size = constant({1, ReflectedScalarKind::unsigned_integer, 32, 0});
  zero_size.size_bytes = 0;
  broken.specialization_constants = {zero_size};
  failedWith(specializationMapEntries(broken), Error::invalid_reflection, "a size of 0");
}

void vertexAttributes() {
  ReflectedEntryPoint shader = entry(vertex);
  shader.vertex_inputs = {
      {0, vk::Format::eR32G32B32Sfloat, "position"},
      {1, vk::Format::eR32G32Sfloat, "uv"},
      {3, vk::Format::eR32G32B32A32Sfloat, "color"},
  };
  const std::array<vk::VertexInputAttributeDescription, 3> same{
      vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, 0},
      vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32Sfloat, 12},
      vk::VertexInputAttributeDescription{3, 1, vk::Format::eR32G32B32A32Sfloat, 0},
  };
  check(compareVertexAttributes(shader, same).empty(),
        "agreeing attributes give no differences (binding and offset are not compared)");

  const std::array<vk::VertexInputAttributeDescription, 3> different{
      vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32A32Sfloat, 0},
      vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32Sfloat, 12},
      vk::VertexInputAttributeDescription{3, 0, vk::Format::eR32G32B32A32Sfloat, 16},
  };
  const auto mismatches = compareVertexAttributes(shader, different);
  const std::vector<VertexAttributeMismatch> expected{
      {VertexAttributeMismatchKind::format_differs, 0, vk::Format::eR32G32B32Sfloat,
       vk::Format::eR32G32B32A32Sfloat},
      {VertexAttributeMismatchKind::missing_in_layout, 1, vk::Format::eR32G32Sfloat,
       vk::Format::eUndefined},
      {VertexAttributeMismatchKind::unused_by_shader, 2, vk::Format::eUndefined,
       vk::Format::eR32Sfloat},
  };
  check(mismatches == expected, "a different format, a location the layout lacks and one the "
                                "shader does not read, by location");
  check(compareVertexAttributes(entry(compute), {}).empty(),
        "no inputs, no attributes, no differences");
}

void findingsAndLookup() {
  ShaderReflection reflection;
  reflection.entry_points = {entry(vertex), entry(fragment)};
  reflection.entry_points[0].name = "shared";
  reflection.entry_points[1].name = "shared";
  check(reflection.findEntryPoint("shared") == &reflection.entry_points[0],
        "the first entry point of that name");
  check(reflection.findEntryPoint("shared", fragment) == &reflection.entry_points[1],
        "the one with that stage");
  check(reflection.findEntryPoint("shared", compute) == nullptr, "none with another stage");
  check(!reflection.hasFindings(ReflectionFindingKind::ambiguous), "no findings yet");
  reflection.findings.push_back(
      {ReflectionFindingKind::ambiguous, ReflectionFindingCode::conflicting_binding, "text", {}});
  check(reflection.hasFindings(ReflectionFindingKind::ambiguous) &&
            !reflection.hasFindings(ReflectionFindingKind::unsupported),
        "findings by kind");
  // Every finding code and kind has a name.
  for (std::uint8_t code = 1; code <= 13; ++code)
    check(toString(static_cast<ReflectionFindingCode>(code)) != "unknown", "every code has a name");
  check(toString(static_cast<ReflectionFindingCode>(0)) == "unknown", "an unknown code says so");
  check(toString(ReflectionFindingKind::informational) == "informational", "kind names");
}

void errorCategory() {
  const auto value = make_error_code(Error::conflicting_descriptor_type);
  check(std::string{value.category().name()} == "terreate.graphics.reflection_conversion",
        "the category has its documented name");
  for (int number = 1; number <= 6; ++number) {
    const std::error_code each(number, reflection_conversion_error_category());
    check(!each.message().empty() && each.message() != "unknown reflection conversion error",
          "every enumerator has its own message");
  }
  check(std::error_code(7, reflection_conversion_error_category()).message() ==
            "unknown reflection conversion error",
        "an unknown value says so");
}

} // namespace

int main() {
  try {
    descriptorSets();
    descriptorConflicts();
    pushConstants();
    specializationConstants();
    vertexAttributes();
    findingsAndLookup();
    errorCategory();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: reflection-conversion=PASS\n", test_name);
  return EXIT_SUCCESS;
}
