# Shader reflection values and opt-in conversions (#262)

What a SPIR-V module declares (its entry points, descriptor bindings, push constants, specialization constants and
vertex inputs) as **plain values** in Graphics, and the pure functions that turn those values into the input of the
explicit pipeline builders (#243). Reading a module into these values is the job of the optional
[SPIR-V reflection Adapter](spirv_reflection.md); nothing in this page needs it, a Device or Vulkan at run time.
The compiler side, source to SPIR-V before any of this, is the separate [Shader compiler adapter contract](shader_compiler.md): its
result is the `SpirvBinary` that reflection and `createShaderModule` take, so a compiled shader and an offline `.spv` file are
indistinguishable from here on.

## Reflection never creates pipeline semantics

- Graphics itself never reflects. `createShaderModule` still takes a `SpirvBinary` and nothing else, creates no metadata, and
  stage and entry point stay what the application writes into `ComputePipelineDescription` and
  `GraphicsPipelineDescription`. A pipeline built without reflection is exactly as valid as one built with it: the Graphics
  path does not depend on this page, on the Adapter, or on any third-party library. The explicit builders still need
  everything they needed before.
- `ShaderReflection` is an observation, not a plan. No function here creates a descriptor set layout, a pipeline layout, a
  pipeline or a vertex layout, and none is called by Graphics. The converters return the **description** types that the
  explicit `createDescriptorSetLayout` / `createPipelineLayout` / `SpecializationDescription` already take; the application
  passes them (after looking, changing, or ignoring them) like any hand-written description.
- Where the metadata does not determine an answer, the result says so: a finding in the reflection, a named error in a
  conversion. Nothing is guessed (see below).

## Where the types live

`terreate/graphics/shader_reflection.hpp` (values) and `terreate/graphics/reflection_conversion.hpp` (conversions) are in
Graphics, next to `spirv_binary.hpp`, `descriptor_set_layout.hpp`, `pipeline_layout.hpp` and `vertex_layout.hpp`, because
they are expressed in the same vocabulary (`vk::DescriptorType`, `vk::ShaderStageFlags`, `vk::Format`,
`vk::PushConstantRange`, `vk::SpecializationMapEntry`) and have to produce those exact types: a separate component would
need Graphics' headers anyway. They are CPU-only and header-light (Vulkan-Hpp types only; no Device, no handle, no allocator).
A reading backend, which is where a third-party library enters, is a separate Adapter so that Graphics links none.

## The values

`ShaderReflection` is copyable and comparable (`operator==`), with `findEntryPoint(name[, stage])` and
`hasFindings(kind)`:

| Field | Content |
| --- | --- |
| `entry_points` | one `ReflectedEntryPoint` per entry point the module declares, in module order |
| `specialization_constants` | module-wide, ascending by constant id |
| `findings` | every ambiguity and every unsupported construct (below) |

`ReflectedEntryPoint`: `name`, `stage` (`vk::ShaderStageFlagBits`, exactly one bit), `local_size` (compute, task and mesh;
an axis that is a specialization constant is 0 and `local_size_specialized` is set), `descriptor_bindings`,
`push_constant_ranges` and, for vertex entry points only, `vertex_inputs`.

- **Descriptor bindings** are the ones the entry point **statically uses** (its call graph), per entry point, never merged:
  `set`, `binding`, `descriptor_type` (the Vulkan enum), `count_kind` and `count`, `stages` (the one stage of that entry point),
  `access` (`read_only`/`write_only`/`read_write` for storage buffers, images and texel buffers from the `NonWritable` /
  `NonReadable` decorations, `not_applicable` otherwise) and `name` (the variable name; empty if the module was stripped).
  `count_kind` is the explicit marker for what a count means: `fixed` (`count` is the declared count, 1 for a non-array),
  `runtime_array` (an unsized array; `count` is 0 and is the application's to choose) or `specialization_dependent` (the length is
  a specialization constant; `count` is only its default).
- **Push constants**: the one block an entry point uses, as the byte range from its first member to the end of its last
  (`offset`, `size`), with the stage and the block name. A shader with two blocks is reported, not listed.
- **Specialization constants** (`constant_id`, scalar `kind`, `bit_width`, `size_bytes` of the map entry it needs (a bool is
  4), `default_value_bits` zero-extended to 64 bits, `name`). Identical declarations of one id (a compiler decorates the
  local-size ids twice) are one entry; differing ones are all listed and reported.
- **Vertex inputs**: `location`, `format` (`vk::Format`) and `name`. A matrix or an array input is listed once per location it
  takes (the format is that of one column or element; `dvec3` and `dvec4` take two locations, so the next entry skips one),
  with an informational finding. Built-ins (`gl_VertexIndex`, ...) are not attributes and are not listed. **Binding and
  offset are never in the result**: they belong to the application's vertex layout.

## Findings: ambiguity and unsupported constructs are reported, never dropped

`ReflectionFinding` has a `kind`, a `code`, a `message` and a `location` (entry point name, the SPIR-V word index of the
instruction concerned and the variable's SPIR-V result id; each 0/empty when not applicable).

| Kind | Meaning | Codes |
| --- | --- | --- |
| `ambiguous` | valid module, but the fact cannot be stated without a guess; the application decides | `conflicting_binding` (one set/binding with different types or counts, across entry points or twice in one), `specialization_dependent_descriptor_count`, `specialization_dependent_local_size`, `duplicate_specialization_constant_id`, `duplicate_entry_point` |
| `unsupported` | a construct the reflection does not describe; **it is absent from the lists above and this says so** | `unsupported_execution_model` (an OpenCL kernel, no Vulkan stage), `unsupported_descriptor_type`, `unsupported_vertex_input_format`, `unsupported_vertex_input_array`, `unsupported_push_constant_block`, `unsupported_specialization_constant` |
| `informational` | nothing is wrong | `runtime_descriptor_array`, `vertex_input_expanded` |

`toString(kind)` and `toString(code)` give stable names. A result with no `ambiguous` and no `unsupported` finding is a
complete description of what the module declares, within the limits of what this version models (it does not describe
inputs/outputs between stages, image formats, block member layouts or the types behind the bindings: use the module itself
for those).

## Opt-in conversions

All in `reflection_conversion.hpp`, all pure, none creates a Vulkan object. Errors are `ReflectionConversionError`
(category `terreate.graphics.reflection_conversion`), never a silent choice.

| Function | Produces | Rules |
| --- | --- | --- |
| `usedDescriptorSets(entry_points)` | the set indices in use, ascending | |
| `descriptorSetLayoutDescription(entry_points, set, options)` | the `DescriptorSetLayoutDescription` for that set: bindings ascending by number | a set nobody uses is an empty description; the same binding with two types is `conflicting_descriptor_type`, with two counts `conflicting_descriptor_count`; a runtime array or a specialization-dependent length is `unresolved_descriptor_count` unless `options.unresolved_count` (the application's own count, never taken from the shader) is non-zero; a fixed count of 0 or an empty stage mask is `invalid_reflection` |
| `pushConstantRanges(entry_points)` | `std::vector<vk::PushConstantRange>` for `PipelineLayoutDescription` | identical `(offset, size)` ranges of several entry points become one range with the OR of their stages; a stage that would be in two ranges is `conflicting_push_constant_range` (Vulkan allows a stage in one range only); a range of size 0 is skipped |
| `specializationConstantIds(reflection)` | the constant ids, ascending | |
| `specializationMapEntries(reflection)` | `std::vector<vk::SpecializationMapEntry>` for `SpecializationDescription::map_entries`, ascending by id, packed from offset 0 with each constant's size | the application fills `data` for those offsets (defaults are in the reflection, but are never copied in); one id with two types is `conflicting_specialization_constant` |
| `compareVertexAttributes(entry_point, attributes)` | `std::vector<VertexAttributeMismatch>` | compares the shader's input locations and formats with the application's `vk::VertexInputAttributeDescription`s (a `VertexLayout`'s `attributes()`); reports a missing location, a format difference and an unused attribute; ignores binding and offset; it generates nothing |

**Merging happens only when you pass several entry points to one call**, for example the vertex and the fragment entry
point of a graphics pipeline (also from two modules: collect the `ReflectedEntryPoint` values into one vector). Each
function also has an overload for one entry point. The stages of identical bindings are ORed; any disagreement is an error.

### The same thing by hand, without reflection

Nothing above is needed to build a pipeline. The lower-level equivalent of
`descriptorSetLayoutDescription(fragment_entry, 0)` for a shader with a combined image sampler at binding 0 and a uniform
buffer at binding 1 is

```cpp
terreate::graphics::DescriptorSetLayoutDescription description;
description.bindings = {
    {0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment},
    {1, vk::DescriptorType::eUniformBuffer, 1, vk::ShaderStageFlagBits::eFragment},
};
auto layout = terreate::graphics::createDescriptorSetLayout(device, description);
```

and `pushConstantRanges` is `PipelineLayoutDescription::push_constant_ranges = {{stages, offset, size}}`. The conversions
exist so that, when you do have a reflection, you do not retype what the shader already says; they add no behavior.

## Explicit example

```cpp
#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/reflection_conversion.hpp>

namespace gfx = terreate::graphics;
namespace sr = terreate::adapter::graphics_spirv_reflect;

auto binary = gfx::SpirvBinary::fromWords(words);
auto reflection = sr::reflectSpirv(*binary);            // CPU only, no Device
if (!reflection) { /* SpirvReflectError: invalid, over a limit, ... */ }
for (const auto &finding : reflection->findings) { /* look at ambiguous / unsupported first */ }

const auto *compute = reflection->findEntryPoint("main", vk::ShaderStageFlagBits::eCompute);
auto set0 = gfx::descriptorSetLayoutDescription(*compute, 0);   // plain values; nothing created yet
if (!set0) { /* ReflectionConversionError, for example an unsized array: say how many you want */ }
auto layout0 = gfx::createDescriptorSetLayout(device, *set0);   // the explicit builder, as always
```

## Tests

`graphics.reflection_conversion` is CPU-only and builds its reflections by hand: every conversion rule above (agreeing and
conflicting types and counts, unresolved counts with and without an explicit one, stage merging, push constant range
rules, packed specialization entries, vertex attribute comparison), that the converted values pass the existing
`validateDescriptorSetLayoutDescription`, `validatePipelineLayoutDescription` and `validateSpecializationDescription`, and the
error category. The Adapter's test (`adapter.graphics_spirv_reflect`, see [the Adapter](spirv_reflection.md)) checks the values
that real shaders give. **Not covered:** feeding a converted description to `createDescriptorSetLayout` on a Device; the
conversions create no Vulkan object, and the existing descriptor-layout GPU tests already cover `createDescriptorSetLayout`,
so this was left CPU-only.

## Threading

The reflection values (`ShaderReflection`, `ReflectedEntryPoint`, `ReflectionFinding` and the other types) are plain owning
values, and the conversion functions (`descriptorSetLayoutDescription`, `pushConstantRanges`, `specializationMapEntries`,
`compareVertexAttributes` and the others of `reflection_conversion.hpp`) are pure functions of their arguments that create no native
object. No thread affinity, no lock, no global (checked in `reflection_conversion.cpp`, the only source file of that header, and the header-only values; not tested
concurrently). Independent values may be used on different threads; one value must not be modified while another thread reads it.
The producer, `reflectSpirv`, is in the SPIR-V reflection Adapter ([spirv reflection](spirv_reflection.md)), which states
its own rule (calls are independent; tested with eight threads).
