# Asset-Graphics Integration: uploading a MeshData and an ImageData (#279)

`Terreate::IntegrationAssetGraphics` (`terreate::integration::asset_graphics`) turns an Asset
`MeshData` into Graphics buffers and the upload items of `prepareUploadBatch`. Its header is
`<terreate/integration/asset_graphics/mesh_upload.hpp>`.

This page describes part 1 of #279 (meshes) first; part 2, uploading an `ImageData` as an `Image`
(`<terreate/integration/asset_graphics/image_upload.hpp>`), is described in its own section after the mesh
sections, in the same three explicit steps; part 3, uploading a block-compressed `CompressedImageData`
(`<terreate/integration/asset_graphics/compressed_image_upload.hpp>`, #325), follows the images.

## Responsibility and non-goals

Asset describes geometry without a GPU and Graphics owns Vulkan without knowing what a mesh is.
Neither depends on the other, and neither depends on this Integration, which is
the one place that knows both and uses only their public APIs.

It does three things, as three explicit steps:

1. `planMeshUpload(mesh, description)` describes the conversion on the CPU and creates nothing.
2. `createMeshBuffers(allocator, plan)` creates the vertex buffer and, for an indexed mesh, the
   index buffer.
3. `meshUploadItems(plan, buffers)` returns the `graphics::BufferUploadItem` values the
   application passes to `graphics::prepareUploadBatch`.

Non-goals: it records no command, selects no queue, submits nothing and waits for nothing. It
creates no pipeline and has no draw helper. It does not guess shader locations, deduplicate
vertices or narrow or widen indices. It handles no `ModelData` (#276); images are part 2 below. The one-call mesh convenience of #463 is a separate layer on top, described in the convenience section below.

## Public dependencies

Exactly `Terreate::Asset` and `Terreate::Graphics` (and, through them, Core, Vulkan and VMA). Not
Platform, not GLFW. The component matrix and the package smoke test check that the target links
exactly these two, that an Asset-only build has no Graphics target and no Vulkan, that a
Graphics-only build has no Asset target, and that no module links the Integration.

## Ownership, borrowing and lifetime

- `MeshUploadPlan` owns the bytes: `vertex_bytes` and `index_bytes`. It is a plain value you can
  inspect, copy and edit before the next step.
- `MeshBuffers` owns the Vulkan buffers: move-only `graphics::Buffer` values.
- `meshUploadItems` returns items that **borrow**: `bytes` points into the plan and `destination`
  points at the buffers. **The plan must outlive `prepareUploadBatch`** (which copies the bytes
  into staging and keeps no span) and must not change in between. The buffers must stay alive and
  in place through every GPU use.
- C++ lifetime is not GPU lifetime. Destroying `MeshBuffers` never waits; retire them through a
  `graphics::RetirementQueue` after the submission that uses them completes.

## Execution authority and threading

The Integration owns no thread, queue or wait. `planMeshUpload` is a pure function of its
arguments. `createMeshBuffers` calls `graphics::createBuffer` and inherits its host
synchronization rules. The application keeps the timing: when to prepare, which command buffer,
the barriers, the queue and the fence or timeline that proves completion
(`recordUploadBatch`, `submitFenced`, `RetirementQueue`).

### Threading

No thread affinity, no lock and no thread started. **Externally synchronized** means the application serializes the calls on one
object, moves and destruction included. The planning functions (`planMeshUpload`, `planImageUpload`,
`planCompressedImageUpload` and the `...WithDefaults` forms) are pure functions of their arguments. `createMeshBuffers` and the
other functions that create resources follow `createBuffer` / `createImage` ([buffer](buffer.md#threading)); `submitMeshUpload`,
`submitImageUpload` and `submitCompressedImageUpload` record into the application's `CommandBuffer` (externally synchronized with
that buffer and its pool, [command lifecycle](command_lifecycle.md#thread-use-and-host-synchronization)) and make one
`vkQueueSubmit2` on the application's `Queue` (externally synchronized, aliases included,
[gpu_submission](gpu_submission.md#threading)).

The three `...Blocking` helpers (`uploadMeshBlocking`, `uploadImageBlocking`, `uploadCompressedImageBlocking`) run everything
on the calling thread, take **no lock**, and create their own fence, command pool and command buffer per call (so concurrent
calls do not share those). The one shared thing is the `Queue`: their submit is a use of the application's `VkQueue`.
**They are for single-threaded use of the queue** (start-up code, or a queue only the calling thread submits to). Where the
application shares the queue between threads there are two ways (#520):

- Use the non-blocking `submitMeshUpload` / `submitImageUpload` / `submitCompressedImageUpload`: the application owns the
  command buffer, the fence, the submit (so its own lock) and the wait.
- Pass the optional **submit hook** (`UploadSubmitHookView`, `<terreate/integration/asset_graphics/upload_submit_hook.hpp>`, the
  last argument of each blocking helper). It is a non-owning view of an application callable bound with
  `UploadSubmitHookView::bind(callable)`, in the style of `graphics::ShaderCompilerView`. The helper records and ends its command
  buffer and then calls the hook once with an `UploadSubmitRequest` (device, queue, the helper's private fence, the identity and the
  one command buffer); the hook takes the application's queue lock, performs the submit (`submitUploadRequest(request)` is the
  `graphics::submitFenced` call with those arguments) and **releases the lock before it returns** the `SubmissionReceipt`. The
  helper then waits on its fence **after** the hook returned, so no lock is held on its behalf for the wait, which can last up to
  `timeout_ns`. The default is an unbound view, meaning "no hook": the helper calls `submitFenced` itself, exactly as before, and
  the application must then hold its lock for the whole call, wait included, or not call the helper while another thread submits
  to that queue.

A hook that returns an error (or throws, which becomes `UploadSubmitHookError::hook_threw`) must not have submitted anything. The
helper then destroys everything it created (fence, pool, command buffer and the image or buffers and staging), returns the hook's
error unchanged, and the caller owns nothing of the upload; the queue is as the hook left it. A hook that submits and then reports an
error leaves the GPU using destroyed resources, which the library cannot detect (a contract violation like any early destruction). The same applies to a hook that submits and then throws: an exception is taken to mean nothing was submitted.
The hook must not wait on the fence or reuse it, and must not call a helper of this component.

After a timed-out or failed wait the helper pushes its fence, pool and submission onto a lock-free
stack (`std::atomic<Helpers *> abandoned`, one per helper, `compare_exchange_weak` on push, never read or freed): concurrent
calls may push safely, and the leak is by design ([ownership](ownership.md#not-covered-exceptions)). A leaked fence and
pool keep their `VkDevice` handle, so destroying the Device afterwards is a lifetime violation of the application, on any thread.

## Requested, supported and effective configuration

`MeshUploadDescription` is the request; `MeshUploadPlan` is the effective result, observable
before anything exists:

| Request (`MeshUploadDescription`) | Effective (`MeshUploadPlan`) |
| --- | --- |
| `attributes`: `{AttributeKey, location}` in order | `attributes` (`vk::VertexInputAttributeDescription`: location, binding, format, offset) |
| `binding` (default 0) | `binding` (`vk::VertexInputBindingDescription`: number, stride, per-vertex rate) |
| the mesh's topology | `topology` (`vk::PrimitiveTopology`): `triangle_list` to `eTriangleList`, `triangle_strip` to `eTriangleStrip`, `triangle_fan` to `eTriangleFan`, `line_list` to `eLineList`, `line_strip` to `eLineStrip`, `point_list` to `ePointList` |
| the mesh's indices | `index_type` (`eUint16`, `eUint32`, or `eNoneKHR` when not indexed), `index_count`, `index_bytes` |
| the mesh's vertices | `vertex_count`, `vertex_bytes` (interleaved and packed, equal to `asset::interleave`) |
| `extra_vertex_usage`, `vertex_allocation` | `vertex_buffer` (`graphics::BufferDescription`: size, usage, allocation) |
| `extra_index_usage`, `index_allocation` | `index_buffer` (an optional `BufferDescription`; empty when not indexed) |
| attributes of the mesh without a binding | `unmapped` |

The rules, none of them hidden:

- **Shader locations are the application's.** Each binding names the mesh attribute and its
  location. Nothing is guessed from the semantic: the three explicit steps have no default mapping and an empty list is an error. The optional convenience layer (below) offers a documented default mapping only when you ask for it with an empty list.
- **Unbound attributes are reported.** A mesh attribute with no binding is not in the vertex
  stream and is listed in `plan.unmapped`: never dropped silently.
- **Formats**: float32 with 1 to 4 components map to `eR32Sfloat`, `eR32G32Sfloat`,
  `eR32G32B32Sfloat` and `eR32G32B32A32Sfloat`, the only unambiguous mapping. A wider Asset
  format set adds entries later.
- **Topologies** map one to one: triangle list, triangle strip, line list, point list.
- **Buffer usage** always includes `eTransferDst` (the upload target) plus `eVertexBuffer` or
  `eIndexBuffer`, plus the application's extra usage (for example `eTransferSrc` to read it back).
  The default memory is the `device_local` intent (`graphics::bufferAllocationFor`); any
  `BufferAllocationDescription` can replace it.
- **Indices are used as stored**: `uint16` stays `uint16`, `uint32` stays `uint32`.
- **Index bytes are padded to a multiple of 4.** Graphics' Buffer upload accepts only 4-byte sizes ([the upload batch](upload_batch.md)), so an odd number of `uint16` indices (`asset::triangle` has 3) is followed by 2 zero bytes in `index_bytes`, and `index_buffer->size` includes them: the buffer may be up to 2 bytes larger than `index_count * sizeof(index)`. `index_count` is the true count (draw with it; the pad is never indexed). `uint32` and even `uint16` counts are not padded. Vertex bytes need no pad: every supported format is float32, so the stride is a multiple of 4.
- **Applying the plan to a pipeline**: `plan.applyTo(pipeline_description)` replaces
  `vertex_bindings` and `vertex_attributes` and sets `topology` on a
  `graphics::GraphicsPipelineDescription`; every other member is left alone. The plan holds the
  native structs, so you may also copy them yourself.
- **What a draw needs after the upload** (#287): `meshDrawInfo(plan)` returns a
  `graphics::MeshDrawInfo` with the vertex and index counts, the index type, the topology, the
  vertex binding and the attribute descriptions, copied one to one. It does not refer to the plan, so
  the plan (and its CPU bytes) can be dropped after the upload while this small value stays next to
  the `MeshBuffers`. The [Rendering-Graphics Integration](rendering_graphics.md) draws from it
  without depending on Asset.

## Errors and diagnostics

Fallible functions return `terreate::Result`. Errors of this Integration are `MeshUploadError` in
the category `terreate.integration.asset_graphics`; the Error's context is the function and its
detail names the offending attribute or location. Two kinds of error pass through unchanged: an
invalid mesh returns its `asset::MeshDataError` (from `asset::validate`), and a buffer creation
failure returns the `graphics::BufferError` or native error of `graphics::createBuffer`.

| `MeshUploadError` | Meaning |
| --- | --- |
| `no_attributes` | `MeshUploadDescription::attributes` is empty (it never means "everything") |
| `attribute_not_found` | a binding names an attribute the mesh does not have |
| `duplicate_attribute` | two bindings name the same mesh attribute |
| `duplicate_location` | two bindings use the same shader location |
| `unsupported_format` | a bound attribute's format has no Vulkan mapping here |
| `unsupported_topology` | the mesh topology has no Vulkan mapping here |
| `empty_mesh` | no vertices, or an indexed mesh with no indices: a zero-sized buffer cannot be created |
| `size_overflow` | a count, stride or size does not fit its 32-bit Vulkan field |
| `plan_mismatch` | the plan is not self-consistent (sizes, required usage, index buffer), or the buffers do not match the plan |

**Triangle fans are not available everywhere.** Vulkan portability subsets (for example MoltenVK) do not
expose `eTriangleFan`; the plan only reports the topology and never converts. An application that targets such
an implementation calls `asset::convertTopology(mesh, PrimitiveTopology::triangle_list)` before planning. The
plan does not check device support, as it knows no device.

`planMeshUpload` checks in this order: the mesh (`asset::validate`), `no_attributes`,
`unsupported_topology`, then each binding in order (`attribute_not_found`, `duplicate_attribute`,
`duplicate_location`, `unsupported_format`), `empty_mesh`, `size_overflow`. Since `validate` refuses
an enumerator Asset does not define, `unsupported_format` and `unsupported_topology` become
reachable when Asset adds formats or topologies this Integration does not map yet. Allocation
failure throws `std::bad_alloc`.

## Optional and required dependencies

Asset and Graphics are both required; Vulkan and VMA come with Graphics. The CMake option
`TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS` is on by default only when `TERREATE_BUILD_ASSET` and
`TERREATE_BUILD_GRAPHICS` are; turning it on without one of them is a configure error that names
the missing option, and Terreate never enables anything implicitly. `find_package(Terreate
REQUIRED COMPONENTS IntegrationAssetGraphics)` imports Asset, Graphics and Core, with the same
required-or-optional Vulkan semantics as `IntegrationPlatformGraphics`: a required request fails
when Vulkan is missing, an optional one leaves other requested components usable.

## Native or backend escape hatch

The plan is made of native Vulkan-Hpp values (`vk::VertexInputBindingDescription`,
`vk::VertexInputAttributeDescription`, `vk::PrimitiveTopology`, `vk::IndexType`) and ordinary
`graphics::BufferDescription` values, and `graphics::Buffer` exposes `nativeHandle()`. Nothing
requires the Integration after the buffers exist: bind the buffers with the Graphics recording
functions or with raw Vulkan. Skipping the Integration is also fine: `asset::interleave` and
`graphics::createBuffer` are the lower-level API it is written on.

## Minimal explicit example

```cpp
#include <terreate/integration/asset_graphics/mesh_upload.hpp>

#include <terreate/asset/primitives.hpp>
#include <terreate/graphics/upload_batch.hpp>

namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;
namespace graphics = terreate::graphics;

// 1. CPU only: describe it. The shader reads position at location 0 and uv at location 2.
auto box = terreate::unwrap(asset::box({}));
ag::MeshUploadDescription description;
description.attributes = {{{asset::AttributeSemantic::position, 0, {}}, 0},
                          {{asset::AttributeSemantic::texcoord, 0, {}}, 2}};
auto plan = terreate::unwrap(ag::planMeshUpload(box, description));
// plan.unmapped lists the normal: no binding, so not in the stream.

// The same plan feeds the pipeline description.
graphics::GraphicsPipelineDescription pipeline;
plan.applyTo(pipeline);

// 2. Create the buffers (no data yet).
auto buffers = terreate::unwrap(ag::createMeshBuffers(allocator, plan));

// 3. The items borrow plan and buffers; keep the plan alive until prepareUploadBatch returns.
auto items = terreate::unwrap(ag::meshUploadItems(plan, buffers));
auto batch = terreate::unwrap(
    graphics::prepareUploadBatch(allocator, graphics::UploadBatchDescription{.buffers = items}));

// The application records the batch, submits with its own fence, waits, and retires the staging:
//   graphics::recordUploadBatch(device, command_buffer, batch);
//   graphics::submitFenced(device, queue, fence, identity, {.command_buffers = commands});
//   graphics::RetirementQueue::retire(batch, receipts) ... collect()
```

`integration.asset_graphics` runs this headless against a real device: it creates the buffers from
a plan, uploads with `prepareUploadBatch` and `recordUploadBatch`, submits with a fence, waits for
it, reads both buffers back through a `ReadbackBatch` and compares them with `vertex_bytes` and
`index_bytes`, with the validation layer required and silent. `integration.asset_graphics.plan`
checks the plan fields and the errors reachable without a device on the CPU (`plan_mismatch` is checked in the GPU test, which needs an Allocator), and the installed-package consumer in
`cmake.package_smoke` plans a mesh against an installed package.

## Convenience API and its lower-level equivalent (#463, meshes)

Header: `<terreate/integration/asset_graphics/mesh_upload_convenience.hpp>`. The explicit three steps above
remain the base layer and do not change (`planMeshUpload` still rejects an empty `attributes` list). The
convenience is written only with them and the Graphics upload batch, for someone who wants a mesh on
the GPU without wiring the steps. **Meshes only here;** the image convenience is its own section at the end of this page. It
builds on the layout-transition opt-in (#468), without which an uploaded image stays in the copy layout.
Out of scope: pipelines, materials, a draw helper and uploading a whole `ModelData`.

| Function | What it does | Waits? |
| --- | --- | --- |
| `defaultMeshAttributeBindings(mesh)` | the default shader locations as an editable `std::vector<MeshAttributeBinding>` | no, CPU |
| `planMeshUploadWithDefaults(mesh, description)` | `planMeshUpload`, but an empty `attributes` list means the default mapping | no, CPU |
| `submitMeshUpload(device, allocator, queue, command, fence, identity, mesh, description)` | plan, create buffers, prepare staging, record, end the command buffer, `submitFenced` | **never** |
| `uploadMeshBlocking(device, allocator, queue, mesh, timeout_ns, description)` | does the same on its own command pool, command buffer and fence, then waits on the fence | **yes, the name says so** |

### The default mapping

position 0, normal 1, texcoord set 0 at 2, color set 0 at 3, tangent 4. Only attributes the mesh has are
listed, in this order. Other texcoord and color sets and every `custom` attribute are never in the default:
they are reported in `plan.unmapped`, never guessed. A valid mesh always has a position
(`asset::validate`), so the list is never empty for a valid mesh; a mesh without one is refused by the plan
with its `asset::MeshDataError` unchanged (the helper itself does not fail and lists what exists).
`description.attributes` empty means this mapping; a non-empty list is used exactly as given. The plan
says which: `MeshUploadPlan::used_default_attributes` is true when the default was used, and the resolved
list is always `plan.attributes` (locations) so the shader can be written against it. The helper's result
is an ordinary value: edit it (change a location, drop an attribute) and pass it as `attributes`.

### `submitMeshUpload`: non-blocking

The application passes a `graphics::CommandBuffer` in the **recording** state, the queue, an unsignaled
fence and a `CompletionIdentity`. The function plans, creates the buffers, prepares the staging batch,
records the copies, **ends** the command buffer and calls `graphics::submitFenced` once. It never waits,
resets or reuses anything. It returns `MeshUploadSubmission`:

| Member | Contract |
| --- | --- |
| `plan` | the effective state (bytes, native vertex input structs, `used_default_attributes`, `unmapped`) |
| `buffers` | `MeshBuffers`; contents valid once the fence has signaled |
| `staging` | the `graphics::PreparedUploadBatch`, move-only, ready for `RetirementQueue::retire` with `receipt` |
| `receipt` | the `SubmissionReceipt` of the one submission (evidence of submit, not of completion) |

What must outlive what: `mesh` and `description` only have to live during the call. `device`, `allocator`, the
command pool of `command` and `fence` outlive every GPU use. The command buffer and fence stay alive and
unreset until the fence signals and the staging is retired; `staging` goes into a `RetirementQueue` with
`receipt` and is collected after completion; the buffers are retired like any buffer. No barrier is recorded:
the transfer write must be made available to the later use (vertex input) by the application's own barrier,
semaphore, or a host wait on the fence before a later submission. Errors are those of the explicit steps,
unchanged. On an error everything the call created is destroyed before it returns, which is right for
every failure before the native submit and for a rejected submit; a submit that fails with a lost device is
handled as any lost device. After an error `command` is left as it was reached and the application resets
or discards its pool.

### `uploadMeshBlocking`: blocking

Creates its own command pool (on the family of `queue`), command buffer and fence, performs
`submitMeshUpload`, then waits on the fence for at most `timeout_ns` (`UINT64_MAX` is no limit; there is no
default). It destroys the helper objects and the staging once complete and returns only the buffers and the
plan (`MeshUploadResult`), so it suits start-up code where a stall is acceptable. The application still
synchronizes `queue` externally as for any submission. If the wait times out (`MeshUploadError::wait_timeout`)
or fails natively (returned unchanged), the GPU may still use the staging memory, the buffers and the
helper objects, so none of them is destroyed: they are deliberately leaked and the application should treat
the device as hung or lost. `integration.asset_graphics.convenience` checks the success paths only.

### The lower-level equivalent, step by step

`submitMeshUpload` is this, after you have begun the command buffer yourself (the same code the `integration.asset_graphics.convenience` test uses
for its comparison):

```cpp
// default mapping: position 0, normal 1, texcoord 2, color 3, tangent 4 (what the mesh has)
ag::MeshUploadDescription description;
description.attributes = ag::defaultMeshAttributeBindings(mesh);   // or your own list
auto plan    = terreate::unwrap(ag::planMeshUpload(mesh, description));
auto buffers = terreate::unwrap(ag::createMeshBuffers(allocator, plan));
auto items   = terreate::unwrap(ag::meshUploadItems(plan, buffers));
auto staging = terreate::unwrap(graphics::prepareUploadBatch(
    allocator, graphics::UploadBatchDescription{.buffers = items}));
command.begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit);      // your command buffer
graphics::recordUploadBatch(device, command, staging);
command.end();
const std::array<const graphics::CommandBuffer *, 1> commands{&command};
auto receipt = terreate::unwrap(graphics::submitFenced(
    device, queue, fence, identity, {.command_buffers = commands}));
// later, after fence.wait(...) or a polled signal:
//   retirement.retire(staging, std::array{receipt}); retirement.collect();
```

`uploadMeshBlocking` adds to that a command pool, `allocatePrimary`, a `createFence`, and
`fence.wait(timeout_ns)` before returning. And the beginner path in four lines:

```cpp
auto mesh = terreate::unwrap(asset::box({}));
auto uploaded = terreate::unwrap(ag::uploadMeshBlocking(device, allocator, queue, mesh, 10'000'000'000));
// uploaded.buffers.vertex / .index are ready; uploaded.plan.applyTo(pipeline_description);
```

## What the consistency checks cover

`createMeshBuffers` and `meshUploadItems` check that the plan agrees with its own bytes and with the
buffers: the byte counts equal the buffer sizes, `eTransferDst` and the vertex or index usage are set, and
the index buffer exists exactly when there are index bytes. They do not re-derive `stride`, `index_count`
or the attribute offsets from the bytes, so a plan edited in those fields is the application's
responsibility. Device limits (`maxVertexInputBindingStride`, attribute counts) are checked when the
pipeline is created, not here.

## Part 2: uploading an ImageData (#279)

Header: `<terreate/integration/asset_graphics/image_upload.hpp>`. It follows the mesh shape exactly: three
explicit steps, nothing records, submits or waits, and the application keeps the timing (one optional recording function, `recordImageUploadTransition`, is an opt-in; see below).

1. `planImageUpload(image, description)` describes the conversion on the CPU and creates nothing.
2. `createImage(allocator, plan)` creates the `graphics::Image` the plan describes (no data, no layout
   transition, **no `ImageView` and no `Sampler`**).
3. `imageUploadItems(plan, image, destination)` returns the `graphics::ImageUploadItem` values for
   `graphics::prepareUploadBatch`: one per (mip, layer).

### What the plan says (`ImageUploadPlan`)

| Field | Meaning |
| --- | --- |
| `format` | the Vulkan format (mapping below) |
| `image` | the `graphics::ImageDescription`: extent, `mip_levels`, `array_layers`, 2D, one sample, optimal tiling, usage, `eUndefined` initial layout, allocation |
| `copy_layout` | `eTransferDstOptimal`: the layout each subresource must be in when `recordUploadBatch` runs |
| `subresources` | one entry per (mip, layer), layer-major: mip, layer, byte offset and count inside `ImageData::data`, the row pitch in bytes, and the `VkBufferImageCopy2` region (color aspect, that mip and layer, the mip extent, `bufferRowLength` = the pitch in texels, `bufferImageHeight` 0, `bufferOffset` 0) |
| `layout_transition`, `final_layout`, `transition_barriers` | the opt-in transition after the upload (`none` by default), the layout the image ends in and the barrier descriptions it implies; see "The layout transition" |
| `mip_generation`, `generated` | the opt-in mip choice (#467, `none` by default) and, with `cpu_box`, the generated `ImageData` the plan owns; see "Mip generation" |

- **Mapping** (pixel format and `ColorInterpretation`): `srgb` maps to the sRGB format where one exists
  (`r8`, `rg8`, `rgba8` give `R8_SRGB`, `R8G8_SRGB`, `R8G8B8A8_SRGB`); `linear` and `normal_map` map to
  the unorm or float one (`R8`/`R8G8`/`R8G8B8A8_UNORM`, `R16`/`R16G16`/`R16G16B16A16_UNORM`,
  `R32`/`R32G32`/`R32G32B32A32_SFLOAT`). `rgb8` has no portable Vulkan format (three-component 8-bit formats
  need not support sampling or transfer) and is refused with `unsupported_format`; repack it as `rgba8`.
  The alpha mode is not part of the plan: Vulkan has no such property, so shaders and blend state interpret it.
- **Usage** always includes `eTransferDst` and `eSampled`, plus `ImageUploadDescription::extra_usage`.
  Whether the device supports the format for them is not checked by the plan: ask
  `graphics::queryFormatProperties`; `createImage` returns the device's refusal unchanged.
- **Every subresource present is uploaded as it is.** Unless `cpu_box` is named there is no mip generation, no conversion and no
  re-packing: a padded row pitch becomes an explicit `bufferRowLength`, and the item's bytes are the
  subresource's bytes from its first pixel to the end of its last row (`ImageData::bytes(mip, layer)`),
  which is exactly the footprint `prepareUploadBatch` requires. A row pitch that is not a multiple of the
  texel size cannot be expressed in texels: `unaligned_row_pitch` (repack with `asset::packedLayout`).
  A 3D image (depth above 1) is `unsupported_image`.
- **Opt-in mip choice.** `ImageUploadDescription::mip_generation` is an `enum class` with the values `none` (the default) and `cpu_box` (#467, below). Nothing is generated unless `cpu_box` is named; any other value is `unsupported_option`.
- **Layouts are the application's unless it opts in.** The plan states `copy_layout`; before `recordUploadBatch` the
  application moves every subresource from `eUndefined` to it with `graphics::imageBarrier` (through
  `recordBarriers` or `recordImageBarrier`), and after the upload to whatever it needs next, or it names
  `LayoutTransition::shader_read_only` (below).

### Mip generation (opt-in, #467)

`MipGeneration::cpu_box` makes `planImageUpload` call `asset::generateMipChain(image, description.mip_options)`
(a 2x2 box filter on the CPU; the exact filter, the sRGB and alpha handling, the rounding and the options are
defined in [Asset](asset.md#mip-chain-generation-467)) and describe the **generated** levels. It is never the
default, and neither `createImage` nor the upload does it behind your back; the work happens in the plan step,
on the CPU, where you can see it.

- **Which images work.** The `ImageData` must have the base level only (`mip_levels == 1`); an image that already
  has mips is `asset::MipChainError::already_has_mips`, never overwritten. The formats are those the upload supports
  (everything except `rgb8`, which is `unsupported_format` as without generation) and the image must be 2D (a 3D
  image is `unsupported_image`, checked before anything is generated). The Asset filter itself also handles 3D data
  and `rgb8` if you call it yourself.
- **The plan shows the result.** `plan.image.mip_levels` and `plan.subresources` list every generated (mip, layer)
  (the default is the full chain; `mip_options.levels` asks for fewer, `renormalize_normals` is passed through) and
  `plan.generated` holds the generated, validated, tightly packed `ImageData` the entries refer to. Inspect it, or
  copy the plan, before creating anything.
- **Lifetime.** The plan **owns** the generated image. `imageUploadItems(plan, image, destination)` takes the bytes
  from `plan.generated` and `image` must be the source image the plan was made from (it is only compared: same
  format mapping, extent and layers, one level; its bytes are not read). So **the plan must outlive
  `prepareUploadBatch`** (instead of the `ImageData`); the source image may be destroyed right after
  `planImageUpload`. The staging copy is made once, from the generated bytes. `ImageUploadSubmission` keeps the plan,
  so the chain stays in memory until the submission is destroyed.
- **Errors.** `MipChainError` and `ImageDataError` are returned unchanged. A plan whose `generated` is missing, or
  present with `none`, or does not match `image.mip_levels`, is `plan_mismatch`.
- **GPU generation.** `MipGeneration::gpu_blit` (#481, below) is the GPU alternative.

The lower-level equivalent, which is what `cpu_box` does:

```cpp
// base has one level. You see the chain, and may change it, before the plan.
auto chain = terreate::unwrap(asset::generateMipChain(base, options));
auto plan = terreate::unwrap(ag::planImageUpload(chain));   // MipGeneration::none: levels as they are
auto image = terreate::unwrap(ag::createImage(allocator, plan));
auto items = terreate::unwrap(ag::imageUploadItems(plan, chain, image));   // borrows chain.data
```

`integration.asset_graphics.mip_plan` checks the plan on the CPU (default `none` unchanged, levels, options, errors),
and `integration.asset_graphics.mip` uploads a generated 5x3 rgba8 sRGB chain (three levels, two layers, one with
padded rows) with the explicit steps, `submitImageUpload` and `uploadImageBlocking`, reads every level back and
compares it byte for byte with `generateMipChain` and the hand-made plan, with the validation layer required and
silent.

### GPU mip generation (opt-in, #481)

`MipGeneration::gpu_blit` makes the GPU produce the chain: the plan uploads **only the base level** and lists
the blits that write the others; `recordImageMipBlit` records them after the upload batch. It is never the
default and nothing is generated unless it is named.

- **Which images work.** The `ImageData` must have the base level only (`asset::MipChainError::already_has_mips`
  otherwise), be 2D, and have a size that allows at least two levels (a 1x1 image is `unsupported_option`).
  `mip_options.levels` is the number of levels as for `cpu_box` (0 is the full chain; more than the image has is
  `asset::MipChainError::invalid_level_count`); `renormalize_normals` is not used.
- **The plan shows the chain.** `plan.image.mip_levels` is the full count and the image gets `eTransferSrc`
  usage (a blit source); `plan.subresources` lists the base level only (one entry per layer);
  `plan.blit_steps` has one `ImageBlitStep` per generated level: the barrier that moves the previous level
  (all layers) from `eTransferDstOptimal` to `eTransferSrcOptimal`, and the `VkImageBlit2` from that level to
  the next, whole level to whole level. `plan.blit_settle` moves the last level to `eTransferSrcOptimal`, so
  every level ends in one layout: `plan.final_layout` is `eTransferSrcOptimal` with `LayoutTransition::none`,
  and with `shader_read_only` the one transition barrier starts from `eTransferSrcOptimal`. Editing any of this
  so that it disagrees with the extent and levels is `plan_mismatch`.
- **Recording.** After the application moves every level to `copy_layout` and records the upload batch,
  `recordImageMipBlit(device, command, plan, image)` records, per step, its barrier and one
  `graphics::recordBlitImage`, then the settle barrier; `recordImageUploadTransition` follows if requested. It
  submits and waits for nothing. `ImageUploadError::no_mip_blit` for a plan without `gpu_blit`.
- **Device support is checked by the application.** `checkMipBlitSupport(plan, properties)` (CPU only; the
  properties come from `graphics::queryFormatProperties` for `plan.format`) gives
  `ImageUploadError::blit_unsupported` when the format lacks blit source and destination or linear filtering with
  optimal tiling. The queue that records the chain needs graphics capability; that is not checked.
- **The filter is a linear blit, not the CPU box filter.** A level that halves exactly is the 2x2 average (up
  to rounding). With an odd size the blit samples at positions between texels and the weights differ from the
  box filter; an sRGB format is decoded, filtered and encoded in linear space by the hardware, which is not a
  filter on the stored values. `cpu_box` stays the choice when the exact filter, the alpha handling or the
  normal renormalization matter.
- **The convenience layer refuses it** (`unsupported_option` from `submitImageUpload` and
  `uploadImageBlocking`): it has no physical device to ask about format support and records no chain. Use
  the explicit steps.

The lower-level equivalent, which is what `recordImageMipBlit` does:

```cpp
// every level is in eTransferDstOptimal and level 0 holds the upload (recorded before).
for (const auto &step : plan.blit_steps) {
  graphics::recordImageBarrier(device, cmd, image, step.barrier);
  graphics::recordBlitImage(device, cmd, image, vk::ImageLayout::eTransferSrcOptimal, image,
                            vk::ImageLayout::eTransferDstOptimal, std::span{&step.region, 1},
                            vk::Filter::eLinear);
}
graphics::recordImageBarrier(device, cmd, image, plan.blit_settle);
```

`integration.asset_graphics.mip_blit` uploads an 8x8 rgba8 image with two layers through the explicit steps (full
chain with and without the shader-read transition, and two levels), reads every level and layer back and compares:
the base level must be bit-exact, the generated levels must equal the rounded 2x2 average of the level before
with a tolerance of 3 per channel (the rounding of up to three chained levels adds up), with the validation layer
required and silent. It reports SKIP when the device cannot blit the format linearly.

### The layout transition (opt-in, #468)

By default the uploaded image stays in `copy_layout` (`eTransferDstOptimal`) and the plan states no
transition (`layout_transition == none`, `final_layout == copy_layout`, `transition_barriers` empty). The
application opts in by **naming the target layout** in the description:

```cpp
ag::ImageUploadDescription description;
description.layout_transition = ag::LayoutTransition::shader_read_only;
description.consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;  // the default
auto plan = terreate::unwrap(ag::planImageUpload(image, description));
// plan.final_layout == eShaderReadOnlyOptimal; plan.transition_barriers has one entry.
// ... recordImageBarrier(undefined -> copy_layout); recordUploadBatch(device, cmd, batch);
ag::recordImageUploadTransition(device, cmd, plan, texture);   // records the barrier, nothing else
```

- **The barriers are observable before anything is recorded.** `plan.transition_barriers` holds one
  `graphics::ImageBarrierDescription` (the value you would give `imageBarrier`) covering every uploaded
  mip and layer (color aspect, mips `0..mip_levels-1`, layers `0..array_layers-1`): `old_layout`
  `eTransferDstOptimal`, `new_layout` `eShaderReadOnlyOptimal`, `src_stage` `eTransfer`, `src_access`
  `eTransferWrite`, `dst_stage` = `consumer_stages`, `dst_access` `eShaderSampledRead`, both queue
  families `VK_QUEUE_FAMILY_IGNORED`.
- **Synchronization scope.** One queue, one submission order: the copies recorded before the barrier
  (the upload batch) are made available and visible to sampled reads in the consumer stages recorded after
  it. The source scope is the transfer stage because the upload batch copies; the destination scope is what
  the application names in `consumer_stages` (default `eFragmentShader`) because only the application knows
  which stages sample the image (add `eVertexShader`, `eComputeShader`, ...). A read in a stage not named is
  not synchronized with the upload. The barrier is **not** an ownership transfer and gives no cross-queue
  visibility: using the image on another queue needs the application's own semaphore (and queue family
  release and acquire).
- **`recordImageUploadTransition(device, command, plan, image)`** records exactly one
  `vkCmdPipelineBarrier2` with `graphics::recordBarriers` for the plan's barriers. It must run after
  `recordUploadBatch` in the same command buffer (the image is in `copy_layout` then). It never submits,
  waits, retires or remembers anything, and queue selection, fences and `ImageView`/`Sampler` stay the
  application's. Errors: `no_transition` (the plan was made with `none`; nothing is recorded),
  `plan_mismatch` (the plan's transition fields are not what `shader_read_only` implies, other than the
  destination stage, or `image` is not the image created from the plan), and the `graphics::recordBarriers`
  errors unchanged (for example a command buffer that is not recording). `planImageUpload` returns
  `unsupported_option` for empty `consumer_stages` with a transition (the field is ignored with `none`).
- **The lower-level equivalent** is exactly what the plan lists, recorded yourself:

```cpp
graphics::ImageBarrierDescription barrier;
barrier.src_stage = vk::PipelineStageFlagBits2::eTransfer;
barrier.src_access = vk::AccessFlagBits2::eTransferWrite;
barrier.dst_stage = vk::PipelineStageFlagBits2::eFragmentShader;
barrier.dst_access = vk::AccessFlagBits2::eShaderSampledRead;
barrier.old_layout = vk::ImageLayout::eTransferDstOptimal;
barrier.new_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
barrier.subresource_range = {vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, array_layers};
graphics::recordImageBarrier(device, cmd, texture, barrier);
```

`integration.asset_graphics.image_transition` is the GPU proof: it records the copy-layout barrier, the upload
batch and `recordImageUploadTransition` into one command buffer, submits with a fence and waits for it, then
(in the same submission) leaves `eShaderReadOnlyOptimal` for `eTransferSrcOptimal` (the validation layer
reports an old layout that is not the image's), copies every (mip, layer) out and compares with the
`ImageData`, with the validation layer required and silent. It proves the layout and that the data stays intact through the transition; the sampled-read access and the consumer stage are checked on the plan by the CPU test, not by sampling in a shader.

### Lifetime rule

With `MipGeneration::none` the plan holds **no pixels**. `imageUploadItems` returns items that borrow: `bytes` points into
`ImageData::data` of the `image` argument and `destination` points at the created image. **The `ImageData`
must outlive `prepareUploadBatch`** (which copies the bytes into staging and keeps no span) and must not
change in between; it may be destroyed afterwards. With `cpu_box` the bytes are `plan.generated->data` and
**the plan must outlive `prepareUploadBatch`** instead (see "Mip generation"). The image must stay alive and in place through every GPU
use. As with meshes, C++ lifetime is not GPU lifetime: retire the image and the staging batch through a
`graphics::RetirementQueue`. `imageUploadItems` checks that `image` and `destination` are the ones the plan
was made for and returns `plan_mismatch` if the format mapping, extent, mips, layers or any subresource
range differs.

### Errors

The category is `terreate.integration.asset_graphics.image_upload` (`ImageUploadError`). An image that
fails `asset::validate` returns its `asset::ImageDataError` unchanged, and `graphics::createImage` failures
are returned unchanged.

| `ImageUploadError` | Meaning |
| --- | --- |
| `unsupported_format` | the pixel format has no portable Vulkan format (`rgb8`) |
| `unsupported_image` | a 3D image |
| `unaligned_row_pitch` | a row pitch is not a multiple of the texel size |
| `size_overflow` | a row exceeds 2^31 - 1 bytes |
| `unsupported_option` | an undefined `mip_generation` or `layout_transition`, or empty `consumer_stages` with a transition, or `gpu_blit` with fewer than two levels or through the convenience layer |
| `plan_mismatch` | the plan is not self-consistent, or the `ImageData` or `Image` is not the plan's |
| `no_transition` | `recordImageUploadTransition` was given a plan made with `LayoutTransition::none` |
| `no_mip_blit` | `recordImageMipBlit` or `checkMipBlitSupport` was given a plan made without `MipGeneration::gpu_blit` |
| `blit_unsupported` | `checkMipBlitSupport`: the device cannot blit the plan's format linearly with optimal tiling |

`planImageUpload` checks in this order: `asset::validate`, the choices, the format, the
dimensionality, with `cpu_box` the generation (`asset::MipChainError`, `asset::ImageDataError`), then each
subresource of the image to upload.

### Example

```cpp
#include <terreate/integration/asset_graphics/image_upload.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/upload_batch.hpp>

namespace ag = terreate::integration::asset_graphics;
namespace graphics = terreate::graphics;

// 1. CPU only: describe it (an `ImageData` decoded or generated elsewhere).
auto plan = terreate::unwrap(ag::planImageUpload(image));  // srgb rgba8 -> R8G8B8A8_SRGB

// 2. Create the image (undefined layout, no view, no sampler).
auto texture = terreate::unwrap(ag::createImage(allocator, plan));

// 3. The items borrow `image` and `texture`; keep `image` alive until prepareUploadBatch returns.
auto items = terreate::unwrap(ag::imageUploadItems(plan, image, texture));
auto batch = terreate::unwrap(
    graphics::prepareUploadBatch(allocator, graphics::UploadBatchDescription{.images = items}));

// The application records the whole sequence, submits with its own fence and waits:
//   recordImageBarrier(device, cmd, texture, {undefined -> plan.copy_layout, ...});
//   recordUploadBatch(device, cmd, batch);
//   recordImageBarrier(device, cmd, texture, {plan.copy_layout -> eShaderReadOnlyOptimal, ...});
//   submitFenced(...); fence.wait(...); RetirementQueue::retire(batch, receipts) ... collect()
// then creates its own ImageView and Sampler.
```

`integration.asset_graphics.image` runs this headless against a real device, for each of the twelve Vulkan
formats the mapping produces: it creates the image from a plan (two mips, two layers, one layer with padded
rows), transitions with `recordImageBarrier`, uploads, submits with a fence, waits for it, copies every
(mip, layer) into a buffer, reads that buffer back through a `ReadbackBatch` and compares with the
`ImageData`, with the validation layer required and silent. A format the device cannot create or use for
transfer and sampling is reported as `format=... SKIP reason=...` and only an all-formats miss makes the test
`image=SKIP`; a skipped format is never counted as a pass. `integration.asset_graphics.image_plan` checks
the plan for every format family, the mip and layer table, padding and every error on the CPU, and the installed
package consumer plans an image against an installed package.

### The lower-level equivalent

Without this Integration: `asset::packedLayout` or your own table gives the rows, `graphics::createImage`
creates the image with the format you pick, and you build one `graphics::ImageUploadItem` per (mip, layer)
with a `VkBufferImageCopy2` (zero `bufferOffset`, the row length in texels) and `image.bytes(mip, layer)`.
The plan is that code made observable. Beyond the Integration, `graphics::prepareUploadBatch` accepts the
twelve formats listed in [the upload batch](upload_batch.md); the one-call convenience for meshes (#463) is described above; the one-call convenience for images is the last section of this page.

## Part 3: uploading a CompressedImageData (#325, step 3)

Header: `<terreate/integration/asset_graphics/compressed_image_upload.hpp>`. A block-compressed
`asset::CompressedImageData` (for example the result of the [Basis Universal Adapter](asset_basisu.md)) goes to the GPU in the
same explicit steps as an `ImageData`, and nothing in them records, submits or waits:

1. `planCompressedImageUpload(data, description)` describes the conversion on the CPU and creates nothing.
2. `createImage(allocator, plan)` creates the `graphics::Image` the plan describes (an overload for `CompressedImageUploadPlan`;
   no data, no layout transition, **no `ImageView` and no `Sampler`**).
3. `compressedImageUploadItems(plan, data, destination)` returns the `graphics::ImageUploadItem` values for
   `graphics::prepareUploadBatch`: one per (mip, layer, face).

Optional: `checkCompressedFormatSupport(plan, properties)` and `recordCompressedImageUploadTransition(...)`. The
convenience layer for compressed data (`submitCompressedImageUpload`, `uploadCompressedImageBlocking`, with the support decision
taken from the caller) is described at the end of this part; `submitImageUpload` and `uploadImageBlocking` do not handle it.

### What the plan says (`CompressedImageUploadPlan`)

| Field | Meaning |
| --- | --- |
| `format` | the Vulkan format (mapping below) |
| `source_format`, `interpretation`, `layers`, `faces` | what the data was: kept so that the plan can be checked against the data and against edits |
| `image` | the `graphics::ImageDescription`: extent, `mip_levels`, `array_layers` = `layers * faces`, 2D, one sample, optimal tiling, usage, `eUndefined` initial layout, allocation, `flags` (`eCubeCompatible` when `faces == 6`, else empty) |
| `copy_layout` | `eTransferDstOptimal`, as for `ImageData` |
| `subresources` | one entry per (mip, layer, face), array-layer-major: the byte offset and count inside `CompressedImageData::data` (the image's whole blocks, tightly packed) and the `VkBufferImageCopy2` region |
| `layout_transition`, `final_layout`, `transition_barriers` | the opt-in transition, exactly as for the `ImageData` upload |

- **Mapping** (`asset::CompressedFormat` and `ColorInterpretation`): `srgb` gives the SRGB format, `linear` and
  `normal_map` the UNORM one. `rgba8` gives `R8G8B8A8_SRGB` / `R8G8B8A8_UNORM` like the uncompressed upload; `bc1_rgb`
  `BC1_RGB_{SRGB,UNORM}_BLOCK`; `bc3_rgba` `BC3_*`; `bc7_rgba` `BC7_*`; `etc2_rgb` `ETC2_R8G8B8_*`; `etc2_rgba`
  `ETC2_R8G8B8A8_*`; `astc_4x4_rgba` `ASTC_4x4_*`; `bc4_r` and `bc5_rg` only `BC4_UNORM_BLOCK` / `BC5_UNORM_BLOCK`. An
  interpretation a format cannot express (`srgb` for `bc4_r` and `bc5_rg`, which have no sRGB variant on any GPU API;
  `normal_map` for a one-channel format) is **never changed silently**: `asset::validate` refuses it by name
  (`CompressedImageError::interpretation_not_allowed`, returned unchanged), and `CompressedImageUploadError::no_vulkan_format`
  is the second line of defense for a format value that is not defined. The alpha mode is not part of the plan.
- **No mip generation.** Block data cannot be box-filtered on the CPU or blitted on the GPU, so all levels in the data are
  uploaded as they are (generate the levels before transcoding, or store them in the file). The description has no option
  for it.
- **Regions.** Each region covers one image: color aspect, that mip and array layer, the extent of the level **in texels**
  (a 5x3 level has extent 5x3, not 8x4: it reaches the edge of the level, where Vulkan allows an extent that is not a
  multiple of the block), `bufferRowLength` = blocks per row times the block width (always a multiple of the block extent, in
  texels, and at least the extent), `bufferImageHeight` 0, `bufferOffset` 0 (`prepareUploadBatch` picks a staging offset that
  is a multiple of the block size and of 4). The item's bytes are exactly `ceil(w / 4) * ceil(h / 4) * block size` bytes: a level
  smaller than a block (2x1, 1x1) is one block.
- **Faces and layers.** The image is a plain 2D image with `layers * faces` array layers; array layer `layer * faces + face`
  holds face `face` of layer `layer`. For a cube map the faces are in the order of the data (+X, -X, +Y, -Y, +Z, -Z, the
  KTX2 and the Vulkan order); a cube map array of `n` cubes has `6n` array layers, cube `i` at layers `6i..6i+5`.
  **When the data has six faces the plan sets `image.flags` to `vk::ImageCreateFlagBits::eCubeCompatible`
  automatically** (`graphics::ImageDescription::flags`, see [image.md](image.md)); with one face the flags stay empty, and
  the application cannot choose, because six faces are a cube and one face never is. `layers * 6` array layers and a square
  extent (checked by `asset::validate`) satisfy the Vulkan requirements. So `graphics::createImageView` accepts an `eCube`
  view of exactly six layers (`baseArrayLayer` = 6 times the cube index) and, with the `imageCubeArray` device feature enabled, an
  `eCubeArray` view of a multiple of six layers; `e2DArray` and `e2D` views keep working. A plan whose flags were edited
  away from this rule is `plan_mismatch`. Creating views is the application's choice.
- **Device support** is not checked by the plan. `checkCompressedFormatSupport(plan, properties)`, with `properties` from
  `graphics::queryFormatProperties(instance, candidate, plan.format)`, is the equivalent of `checkMipBlitSupport`: CPU only,
  `CompressedImageUploadError::format_unsupported` unless `eSampledImage` and `eTransferDst` are supported with optimal
  tiling (add `eTransferSrc` yourself if you read the image back). Many GPUs support only some families (typically BC on
  desktop GPUs, ETC2 and ASTC on mobile GPUs): choose the transcode target with `graphics::firstSupportedFormat` before the
  transcode.
- **Hostile data.** `asset::validate` runs first (its error is returned unchanged); sizes are overflow-safe and a row above
  2^31 - 1 bytes is `size_overflow`. The Graphics side checks every region again (see [the upload batch](upload_batch.md)).

### Errors

The category is `terreate.integration.asset_graphics.compressed_image_upload` (`CompressedImageUploadError`).

| `CompressedImageUploadError` | Meaning |
| --- | --- |
| `no_vulkan_format` | the format and interpretation have no Vulkan format (an undefined format value; `asset::validate` refuses the known bad combinations first) |
| `size_overflow` | a row exceeds 2^31 - 1 bytes, or `layers * faces` does not fit 32 bits |
| `unsupported_option` | an undefined `layout_transition`, or empty `consumer_stages` with a transition |
| `plan_mismatch` | the plan is not self-consistent (format, extent, layers, faces, usage, layout, transition, every region and byte count are recomputed), or the data or the `Image` is not the plan's |
| `no_transition` | `recordCompressedImageUploadTransition` was given a plan made without a transition |
| `format_unsupported` | `checkCompressedFormatSupport`: the device cannot sample and copy into the format with optimal tiling |
| `wait_timeout` | `uploadCompressedImageBlocking`: the fence did not signal in time (the resources are deliberately leaked) |

From a glTF: the glTF Adapter keeps the KTX2 files of `KHR_texture_basisu` textures in `ModelData::compressed_images`; the whole path from `decodeGltf` through `transcodeKtx2` to this upload is written out in [Composing with the Basis Universal Adapter](asset_gltf_cgltf.md#composing-with-the-basis-universal-adapter).

### Example

```cpp
#include <terreate/adapter/asset_basisu/transcoder.hpp>
#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>

namespace ag = terreate::integration::asset_graphics;
namespace graphics = terreate::graphics;

// `data` is an asset::CompressedImageData, e.g. from transcodeKtx2 with a target the device supports.
ag::CompressedImageUploadDescription description;
description.layout_transition = ag::LayoutTransition::shader_read_only;
auto plan = terreate::unwrap(ag::planCompressedImageUpload(data, description));

// Optional: ask the device (the plan never does).
auto properties = terreate::unwrap(graphics::queryFormatProperties(instance, candidate, plan.format));
if (!ag::checkCompressedFormatSupport(plan, properties)) { /* choose another target */ }

auto texture = terreate::unwrap(ag::createImage(allocator, plan));
auto items = terreate::unwrap(ag::compressedImageUploadItems(plan, data, texture));  // borrows `data`
auto batch = terreate::unwrap(
    graphics::prepareUploadBatch(allocator, graphics::UploadBatchDescription{.images = items}));

// The application records, submits and waits:
//   recordImageBarrier(device, cmd, texture, {undefined -> plan.copy_layout, all mips and array layers});
//   recordUploadBatch(device, cmd, batch);
//   recordCompressedImageUploadTransition(device, cmd, plan, texture);   // the opt-in barrier
//   submitFenced(...); fence.wait(...); RetirementQueue::retire(batch, receipts) ... collect()
```

The lifetime rule is the one of the `ImageData` upload: the items borrow `data.data` and `destination`; keep the data alive
and unchanged until `prepareUploadBatch` has returned, and the image alive and in place through every GPU use.

### The lower-level equivalent

Without this Integration: pick the Vulkan format for the block format, create the image with `graphics::createImage`
(`mip_levels`, `array_layers` = `layers * faces`, usage `eTransferDst | eSampled`), and build one `graphics::ImageUploadItem`
per (mip, layer, face) with a `VkBufferImageCopy2`: zero `bufferOffset`, `bufferRowLength` = blocks per row times 4,
`bufferImageHeight` 0, the level extent in texels, array layer `layer * faces + face`, and the image's bytes
(`data.imageBytes(mip, layer, face)`). The transition is the barrier of
`recordCompressedImageUploadTransition` written with `graphics::imageBarrier`; the support check is
`properties.supports(vk::ImageTiling::eOptimal, eSampledImage | eTransferDst)`.

`integration.asset_graphics.compressed_plan` checks the mapping table (sRGB and linear), the offsets, regions and edge cases
(5x3, levels smaller than a block, cube arrays), every error and the support check on the CPU.
`integration.asset_graphics.compressed` runs against a real device with the validation layer required and silent: for every
format and interpretation the device supports it uploads hand-made blocks (and, where the Basis Universal Adapter is built,
real transcoder output of the test fixtures), reads every (mip, layer, face) back and compares byte for byte, and checks
that every edited plan is refused as `plan_mismatch`. A format the device cannot use is reported as
`format=... SKIP reason=...`; if no block-compressed format at all could be exercised the test is `compressed=SKIP`.

`integration.asset_graphics.compressed_pixels` (#325, with the Basis Universal Adapter) goes one step further than the byte-exact
readback: it checks what the blocks **decode to**. The twelve fixtures are transcoded to each block format the device can sample
and to `rgba8` (the reference), both are uploaded with the explicit steps above (transition `shader_read_only`,
`consumer_stages` = the compute shader), an `e2DArray` `ImageView` (one layer per face) and a nearest `Sampler` are created for
each, a compute shader `texelFetch`es every texel of every (level, layer), and the result is compared per channel with bounds
chosen after measuring, with negative controls (a wrong channel, a shifted level, a swapped layer or cube face must break a bound). Verified on the
NVIDIA GeForce RTX 4080 and on Mesa llvmpipe: BC1 RGB, BC3, BC4, BC5 and BC7. ETC2 RGB, ETC2 RGBA and ASTC 4x4 RGBA were verified on one
device, the Intel RPL-S (Mesa 26.2.0 / 26.3.0, Vulkan instance 1.4.350, 2026-12-08, commit `d003f1c`, #505): `graphics.image_upload_formats`
(`tested=11 of 12`), `integration.asset_graphics.compressed` and `compressed_pixels` PASS, with the bounds of the test unchanged. The NVIDIA
GPUs and llvmpipe do not support ETC2 and ASTC (`SKIP`, never a pass). `image_upload_formats` also logs
`SKIP reason=no optimal-tiling transfer support` lines that are not attributed to a specific device (open observation). **Not verified: ETC2 and
ASTC on any other device** (AMD, Apple, mobile GPUs, other Mesa versions), other drivers, HDR and XUASTC (not supported). The measurements, bounds and the reasoning
are in [Basis Universal Adapter: pixel-level verification](asset_basisu.md).

Both GPU tests of this part (`integration.asset_graphics.compressed` and `...compressed_pixels`), and `graphics.image_upload_formats`,
run on **every** usable device instead of returning after the first one, so a format one device lacks can be exercised on
another; their summary lines name the device (`device=<name> exercised=...`, `skipped=...`). A test is PASS when every device
that was used passed (the validation layer must stay silent on each) and SKIP only when no device could exercise anything.
To run on one device, restrict the Vulkan loader: `VK_LOADER_DRIVERS_SELECT='lvp*' ctest -R integration.asset_graphics.compressed`
selects llvmpipe (`VK_ICD_FILENAMES` makes instance creation fail in the devShell). The Debian container check has llvmpipe
only. The loader may list the same driver twice; each listing is run.

### Compressed convenience: `submitCompressedImageUpload` and `uploadCompressedImageBlocking`

Header: `<terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp>` (a separate header, like
`image_upload_convenience.hpp`). It mirrors the image convenience below for a `CompressedImageData`, with the same
preconditions, lifetime rules, error handling and one default that differs from the explicit steps:
`CompressedImageUploadConvenienceDescription::layout_transition` is `shader_read_only` (the explicit description keeps `none`).

| Function | What it does | Waits? |
| --- | --- | --- |
| `toCompressedImageUploadDescription(description)` | the `CompressedImageUploadDescription` the convenience description means | no, CPU |
| `planCompressedImageUploadWithDefaults(data, description)` | `planCompressedImageUpload(data, toCompressedImageUploadDescription(description))` | no, CPU |
| `submitCompressedImageUpload(device, allocator, queue, command, fence, identity, data, format_properties, description)` | plan, support check, create the image, prepare staging, record the barriers and the upload, end the command buffer, `submitFenced` | **never** |
| `uploadCompressedImageBlocking(device, allocator, queue, data, format_properties, timeout_ns, description)` | does the same on its own command pool, command buffer and fence, then waits on the fence | **yes, the name says so** |

**The format choice is not hidden, and the support decision comes from the caller.** The data is already in the block
format the application chose when it transcoded (the convenience never converts, falls back or picks another format).
The convenience has no physical device, so it cannot ask whether the device supports that format; instead
`format_properties`, the `graphics::FormatProperties` of the data's Vulkan format from
`graphics::queryFormatProperties(instance, candidate, format)`, is a **required parameter** (no default, so it cannot be
forgotten). Right after the plan the convenience calls `checkCompressedFormatSupport(plan, format_properties)` and refuses with
`CompressedImageUploadError::format_unsupported` **before it creates anything** (no image, no staging, the command buffer is
untouched); properties of another format are refused the same way. The Vulkan format to query is the one the CPU plan states:
`planCompressedImageUploadWithDefaults(data, {})->format`. A timed-out `uploadCompressedImageBlocking` is
`CompressedImageUploadError::wait_timeout` (appended to the enum; the leak rule of the image convenience applies). No `ImageView`
or `Sampler` is created; six-face data gives a cube-compatible image, so `createImageView` with `eCube` works on the result.

The lower-level equivalent of `submitCompressedImageUpload` with the default description, after you have begun the command
buffer yourself (the code the `integration.asset_graphics.compressed` test uses as its reference):

```cpp
ag::CompressedImageUploadDescription description;
description.layout_transition = ag::LayoutTransition::shader_read_only;   // the convenience default
auto plan = terreate::unwrap(ag::planCompressedImageUpload(data, description));
auto properties = terreate::unwrap(graphics::queryFormatProperties(instance, candidate, plan.format));
if (!ag::checkCompressedFormatSupport(plan, properties)) { /* choose another target; nothing created yet */ }
auto image   = terreate::unwrap(ag::createImage(allocator, plan));
auto items   = terreate::unwrap(ag::compressedImageUploadItems(plan, data, image));
auto staging = terreate::unwrap(graphics::prepareUploadBatch(
    allocator, graphics::UploadBatchDescription{.images = items}));
command.begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit);            // your command buffer
graphics::ImageBarrierDescription to_copy;                                // 1. Undefined -> copy layout
to_copy.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
to_copy.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
to_copy.dst_access = vk::AccessFlagBits2::eTransferWrite;
to_copy.old_layout = vk::ImageLayout::eUndefined;
to_copy.new_layout = plan.copy_layout;
to_copy.subresource_range = {vk::ImageAspectFlagBits::eColor, 0, plan.image.mip_levels,
                             0, plan.image.array_layers};
graphics::recordImageBarrier(device, command, image, to_copy);
graphics::recordUploadBatch(device, command, staging);                    // 2. the copies
ag::recordCompressedImageUploadTransition(device, command, plan, image);  // 3. -> ShaderReadOnlyOptimal
command.end();
const std::array<const graphics::CommandBuffer *, 1> commands{&command};
auto receipt = terreate::unwrap(graphics::submitFenced(
    device, queue, fence, identity, {.command_buffers = commands}));
// later, after fence.wait(...) or a polled signal:
//   retirement.retire(staging, std::array{receipt}); retirement.collect();
```

`uploadCompressedImageBlocking` adds a command pool, `allocatePrimary`, a `createFence` and `fence.wait(timeout_ns)`:

```cpp
auto properties = terreate::unwrap(graphics::queryFormatProperties(instance, candidate, format_of(data)));
auto uploaded = terreate::unwrap(ag::uploadCompressedImageBlocking(
    device, allocator, queue, data, properties, 10'000'000'000));
// uploaded.image is in ShaderReadOnlyOptimal; create an ImageView (eCube for six faces) and a Sampler.
```

`integration.asset_graphics.compressed_plan` checks the defaults, the plan and the error pass-through on the CPU.
`integration.asset_graphics.compressed` also runs both entry points on a real device (validation layer required and silent) for
BC7 and BC3 data (10x6 with four levels and a cube array with three levels), each with and without the transition, reads the
image back and compares it with the data byte for byte; it checks that empty properties and the properties of another format
are `format_unsupported` with nothing allocated and the command buffer still recording, and that a six-face upload gets
an `eCube` view. A format the device cannot use is `convenience format=... SKIP reason=...` (ETC2 and ASTC on a
desktop GPU), never a pass. The timeout path is not exercised (it needs a hung GPU).

## Image convenience and its lower-level equivalent (#463, images)

Header: `<terreate/integration/asset_graphics/image_upload_convenience.hpp>` (a separate header, so that code that
only wants the explicit image steps does not see it). The explicit steps of Part 2 above, including the opt-in
transition (#468), stay the base layer and do not change (their `layout_transition` still defaults to `none`).
The convenience is written only with them, `graphics::recordImageBarrier`, the upload batch and
`graphics::submitFenced`. It does **not** create an `ImageView` or a `Sampler`: that stays with the application
(two calls, shown in [getting started](../getting-started.md)).

| Function | What it does | Waits? |
| --- | --- | --- |
| `toImageUploadDescription(description)` | the `ImageUploadDescription` the convenience description means | no, CPU |
| `planImageUploadWithDefaults(image, description)` | `planImageUpload(image, toImageUploadDescription(description))` | no, CPU |
| `submitImageUpload(device, allocator, queue, command, fence, identity, image, description)` | plan, create the image, prepare staging, record the barriers and the upload, end the command buffer, `submitFenced` | **never** |
| `uploadImageBlocking(device, allocator, queue, image, timeout_ns, description)` | does the same on its own command pool, command buffer and fence, then waits on the fence | **yes, the name says so** |

### The one default that differs: the layout transition

`ImageUploadConvenienceDescription` has the fields of `ImageUploadDescription` (`extra_usage`, `allocation`,
`layout_transition`, `consumer_stages`) with one different default: `layout_transition` is
`LayoutTransition::shader_read_only`, because the convenience exists so that a first program can sample the
image. After the upload the image is in `ShaderReadOnlyOptimal`, visible to sampled reads in
`consumer_stages` (default: the fragment shader). The choice is visible: it is `plan.layout_transition`,
`plan.final_layout` and `plan.transition_barriers`. Set `layout_transition = LayoutTransition::none` to
leave the image in `TransferDstOptimal` (the plan then states no barrier). Mips are not generated unless you name them:
`ImageUploadConvenienceDescription` also has `mip_generation` (default `none`) and `mip_options`, passed unchanged to
the explicit description, so `mip_generation = MipGeneration::cpu_box` makes `submitImageUpload` and
`uploadImageBlocking` upload the CPU-generated chain (the plan, which the result keeps, owns it).

### What `submitImageUpload` records

The application passes a `graphics::CommandBuffer` in the **recording** state (from a pool of `queue`'s family;
the family must support transfer, and the stages of `consumer_stages`, graphics by default, unless the transition is `none`), the queue, an unsignaled fence and a `CompletionIdentity`. In this order:

1. a barrier from `eUndefined` to `plan.copy_layout` for every mip and layer (top of pipe to transfer write;
   `createImage` leaves the image in `eUndefined` and the upload batch records no transition),
2. `graphics::recordUploadBatch`,
3. unless `none`, `recordImageUploadTransition` (transfer write to sampled reads in `consumer_stages`),

then it **ends** the command buffer and calls `graphics::submitFenced` once. It never waits, resets or reuses
anything. It returns `ImageUploadSubmission`:

| Member | Contract |
| --- | --- |
| `plan` | the effective state (format, subresources, transition, `final_layout`) |
| `image` | the `graphics::Image`; contents valid and in `plan.final_layout` once the fence has signaled |
| `staging` | the `graphics::PreparedUploadBatch`, move-only, ready for `RetirementQueue::retire` with `receipt` |
| `receipt` | the `SubmissionReceipt` of the one submission (evidence of submit, not of completion) |

Lifetimes, errors and the error path are those of `submitMeshUpload` above: `image` and `description` only live
during the call (the pixels are copied into staging), the command buffer and fence stay untouched until the
fence signals and the staging is retired, errors of the explicit steps are returned unchanged, and on an error
everything the call created is destroyed before it returns. Visibility for another queue (semaphore, family
ownership transfer) is the application's, as stated for `ImageUploadPlan::transition_barriers`.

### `uploadImageBlocking`: blocking

Creates its own command pool (on the family of `queue`), command buffer and fence, performs `submitImageUpload`,
then waits on the fence for at most `timeout_ns` (`UINT64_MAX` is no limit; there is no default), destroys the
helper objects and the staging and returns `ImageUploadResult` (`plan`, `image`). The image is complete and in
`plan.final_layout`. On a timeout (`ImageUploadError::wait_timeout`) or a native wait error (returned
unchanged) the GPU may still use the staging, the image and the helpers, so none of them is destroyed: they are
deliberately leaked and the application should treat the device as hung or lost.

### The lower-level equivalent, step by step

`submitImageUpload` with the default description is this, after you have begun the command buffer yourself
(the same code the `integration.asset_graphics.image_convenience` test uses as its reference):

```cpp
ag::ImageUploadDescription description;
description.layout_transition = ag::LayoutTransition::shader_read_only;   // the convenience default
auto plan    = terreate::unwrap(ag::planImageUpload(image_data, description));
auto image   = terreate::unwrap(ag::createImage(allocator, plan));
auto items   = terreate::unwrap(ag::imageUploadItems(plan, image_data, image));
auto staging = terreate::unwrap(graphics::prepareUploadBatch(
    allocator, graphics::UploadBatchDescription{.images = items}));
command.begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit);            // your command buffer
graphics::ImageBarrierDescription to_copy;                                // 1. Undefined -> copy layout
to_copy.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
to_copy.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
to_copy.dst_access = vk::AccessFlagBits2::eTransferWrite;
to_copy.old_layout = vk::ImageLayout::eUndefined;
to_copy.new_layout = plan.copy_layout;
to_copy.subresource_range = {vk::ImageAspectFlagBits::eColor, 0, plan.image.mip_levels,
                             0, plan.image.array_layers};
graphics::recordImageBarrier(device, command, image, to_copy);
graphics::recordUploadBatch(device, command, staging);                    // 2. the copies
ag::recordImageUploadTransition(device, command, plan, image);            // 3. -> ShaderReadOnlyOptimal
command.end();
const std::array<const graphics::CommandBuffer *, 1> commands{&command};
auto receipt = terreate::unwrap(graphics::submitFenced(
    device, queue, fence, identity, {.command_buffers = commands}));
// later, after fence.wait(...) or a polled signal:
//   retirement.retire(staging, std::array{receipt}); retirement.collect();
```

`uploadImageBlocking` adds a command pool, `allocatePrimary`, a `createFence` and `fence.wait(timeout_ns)`.
The beginner path:

```cpp
auto uploaded = terreate::unwrap(ag::uploadImageBlocking(device, allocator, queue, image_data, 10'000'000'000));
// uploaded.image is in ShaderReadOnlyOptimal; create an ImageView and a Sampler with graphics::createImageView
// and graphics::createSampler (see getting started).
```

`integration.asset_graphics.image_convenience_plan` checks the defaults and the plan flag on the CPU.
`integration.asset_graphics.image_convenience` runs on a real device with the validation layer required and
silent, for `R8G8B8A8_SRGB` and `R32G32B32A32_SFLOAT` (a format the device cannot use is reported as
`format=... SKIP`, never as a pass): an image with two mips and two layers (one with padded rows) uploaded by
the explicit steps, by `submitImageUpload` (own wait, retirement through a `RetirementQueue`, staging collected
only after the fence signaled) and by `uploadImageBlocking`, each with and without the transition, is read back
from the layout the plan states and must equal the `ImageData` and the explicit result byte for byte. The
timeout path is not exercised (it needs a hung GPU).

## Textures by role: formats and samplers for a material (#289 part 2)

`<terreate/integration/asset_graphics/texture_upload.hpp>` adds the few CPU-only helpers that put an Asset texture on the
GPU the way a material slot needs it. They change none of the steps above (`planImageUpload`, `createImage`,
`imageUploadItems`, the convenience layer): mips are still generated only when the application names `MipGeneration::cpu_box`
or `gpu_blit` (the default is `none`), nothing is uploaded implicitly, and walking a `ModelData`'s materials, textures,
images and samplers is NOT a library function (`examples/pbr` assembles them; the consumer of the result is the
[PBR preset](rendering_graphics.md#the-pbr-preset-289-part-2)).

- `TextureRole` (`srgb_color`, `linear_data`, `normal_map`; 0 is invalid) is an Asset-Graphics-level enum with the meaning of
  `rendering::TextureRole`. This Integration cannot include Rendering, so the role is a plain value the application converts
  from the slot's role (the numbers and names are the same).
- `textureFormat(pixel_format, role)` is the Vulkan format `planImageUpload` would choose for an image of that pixel
  format whose interpretation is the role's: `*_SRGB` for 8-bit `srgb_color`, `*_UNORM` for every 8-bit linear role and for
  16-bit formats, `*_SFLOAT` for the float formats. `TextureUploadError::role_not_allowed` for a role `asset::validate`
  would refuse for that format (an sRGB role is for the 8-bit formats only, a normal map for integer formats with at least
  two components), `invalid_role` for a value that is not a role, `ImageUploadError::unsupported_format` for `rgb8`.
- `withTextureRole(image, role)` sets `ImageData::interpretation` from the role and validates the result. **The role wins
  over the interpretation the decoder set**: a decoder marks an 8-bit PNG sRGB, and the same bytes used as a
  metallic-roughness texture must be read through a UNORM format, so `withTextureRole(std::move(image),
  linear_data)` flips the interpretation and the usual plan then picks the UNORM format. No pixel is converted: only the
  way the bytes are read changes. The image is taken by value (move it to avoid copying the pixels; after an error it is
  gone, pass a copy if you still need it) and `asset::validate`'s error (for example `interpretation_not_allowed`) is
  returned unchanged. The role is not checked against the alpha mode or the usage.
- `samplerDescription(asset::SamplerData, mip_levels = 0)` is the `graphics::SamplerDescription` of a glTF sampler: the
  filters, the wraps (`repeat`, `mirrored_repeat`, `clamp_to_edge`), `SamplerMipmapMode::none` as the nearest mip mode with
  `maxLod` 0 (base level only), `nearest` and `linear` as the matching mip modes with `maxLod` the last level
  (`mip_levels - 1`, or `VK_LOD_CLAMP_NONE` when `mip_levels` is 0), no anisotropy, no LOD bias, normalised coordinates.
  `asset::SamplerData{}` is the "no sampler" default (linear, linear, linear, repeat). The result is plain data: edit it
  (anisotropy, border colour) before `graphics::createSampler`.

Errors are `TextureUploadError` (category `terreate.integration.asset_graphics.texture_upload`) plus the errors named
above, unchanged. Test: `integration.asset_graphics.texture` (every mapping, the table cross-checked against
`planImageUpload`, the role-wins behaviour, the refusals).
