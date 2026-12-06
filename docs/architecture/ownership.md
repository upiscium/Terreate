# Ownership, borrowing and API layers (#217)

This page is the one place that fixes what *owning*, *borrowed* and *external* mean in
Terreate, and how the API is layered. It describes the practice the headers and the other
architecture pages already follow; it adds no policy. Where the repository is not uniform, the
last section says so. The per-component details stay in the component pages
([allocator](allocator.md), [buffer](buffer.md), [image](image.md), [completion](gpu_completion.md),
[retirement](gpu_retirement.md), [transient pools](transient_allocator.md)); this page does not copy them.

## The three kinds

| Kind | Meaning | Who keeps what alive |
| --- | --- | --- |
| Owning | A value that created, or adopted, a native object and destroys it exactly once. It is move-only: copying is deleted, a move transfers the right to destroy, and a move assignment first destroys what the target owned. | The owner's parents are borrowed (below), so the application keeps them alive. |
| Borrowed | A non-owning view, handle, pointer or span. Destroying, moving or copying it never frees the native object. | The application keeps the owner (and the owner's parents) alive for as long as any borrow, or any native use of it, exists. Nothing is reference-counted and stale use is not detected. |
| External | A native object that Terreate did not create and does not own, unless the application explicitly hands it over. | The application, or the system that made it (the driver for swapchain images). |

### Owning

`Instance`, `Device`, `Allocator`, `Buffer`, `Image`, `ImageView`, `Sampler`, `Surface`,
`Swapchain`, `Fence`, `Semaphore`, `CommandPool`, `DescriptorPool`, `QueryPool`, `PipelineCache`,
`Runtime` and `Window` are move-only owners (`X(const X &) = delete`). Destruction is exactly one
native destroy call, never a wait: a destructor never calls `waitIdle` and never polls a fence.
A moved-from owner is invalid (`valid()` is false, its native accessors return null, fallible
operations return a named `*Error`, not a crash).

Ownership can also be handed over explicitly: `adoptSurface(instance, vk::SurfaceKHR, destroyer)`
takes a surface created elsewhere and from then on destroys it (the caller vouches that the handle is
live and of that instance; only a null handle is checked). `createSurface` with a `SurfaceCreator`
takes ownership of the result at once.

### Borrowed

Three families of borrow exist.

- **Parents.** A created object borrows the objects it was made from and never retains them:
  `createBuffer(const Allocator &, ...)` and `createImage(const Allocator &, ...)` borrow the
  Allocator; an `ImageView` borrows its `Image` and `Device`; a `Swapchain` borrows its `Device`
  and `Surface`; the `Allocator` borrows `Instance`, physical device and `Device`. The required
  destruction order is the reverse of creation, for example
  `ImageView -> Image -> Allocator -> Device -> Instance` ([image](image.md)). The order is a
  caller contract; it is not checked.
- **Non-owning Terreate views.** `Queue`, `SwapchainImage`, `DebugUtils`, `PhysicalDevice` and
  `SubmissionReceipt`/`Completion` are plain values that name something owned elsewhere
  (a `Queue` is owned by its `Device`; a `SwapchainImage` by its `Swapchain`; a receipt borrows the
  `Device`, queue and fence or timeline semaphore of its submission). `CommandBuffer` and
  `DescriptorSet` are move-only but still views: the `CommandPool`/`DescriptorPool` owns the native
  objects, and destroying the view does not free them. Copying a receipt "extends no lifetime".
- **Native handles from accessors.** `nativeHandle()`, `nativeBuffer()`, `nativeImage()`,
  `nativeAllocator()`, `nativeAllocation()`, `nativeDevice()` and the like return a handle that
  belongs to the owner. See [native handle access](#native-handle-access-is-a-borrow).

Descriptions are borrows too, when they hold a pointer or span: `UploadBatchDescription` takes
`std::span<const BufferUploadItem>`/`std::span<const ImageUploadItem>` whose destinations are
borrowed, and `BarrierDescription` takes `std::span<const VkImageMemoryBarrier2>` (and the buffer and
memory variants) "caller-owned, borrowed only during this call". Spans and pointers are valid only
for the call unless the header says otherwise (`SwapchainDescription::old_swapchain` is a borrowed
pointer used during creation; the configuration copy clears it).

### External

- **Swapchain images.** The `VkImage` behind a `SwapchainImage` is created by the driver and
  owned by the `Swapchain`; it "is never a VMA allocation and must not be passed to a destroy
  path". The image views Terreate creates for them are owned by the `Swapchain` and die with it.
  Barrier helpers accept a `SwapchainImage` (`imageBarrier(const SwapchainImage &, ...)`), so the
  application can transition it without owning it. Terreate does not track its layout.
- **Native structures and handles in descriptions.** A `VkImageMemoryBarrier2` the application
  builds by hand, a `vk::SurfaceKHR` given to `adoptSurface`, the `SurfaceCreator::create` callback,
  or the `VkDevice`-level handles a `DebugUtils` call is given through the generic
  `setObjectName(debug, vk::ObjectType, handle, name)` overload. The library checks only what it
  states (for example a null handle) and "the caller vouches" for the rest: it does not check that
  the handle is live, belongs to the Device, or is in the right state.
- **Command buffers recorded through native handles.** `CommandBuffer::nativeHandle()` and
  `RenderingScope::nativeCommandBuffer()` let the application record any native command
  between the wrapper's `begin` and `end`. This is permitted, but wrapper state tracking does
  not see it, and a native `begin`/`end`/`reset` "bypasses tracking": do not mix the two for state
  changes ([command lifecycle](command_lifecycle.md)).

What the library does for an external object: nothing beyond the stated checks. It does not
destroy it (unless adopted), extend its lifetime, track its state or its GPU use.

## CPU-only Asset data

Asset values hold no native object, so the table below is about memory, not destruction
([Asset](asset.md#font-and-glyph-data-contracts-342), [glyph atlas](asset.md#glyph-bitmaps-and-atlas-contracts-342), [glyph outline](asset.md#glyph-outline-contract-527)).

| Type | Kind | Who keeps what alive |
| --- | --- | --- |
| Font: `FontFace`, `FontSet`, `GlyphMetrics`, `FontCoverage`, `FontMetrics`, `FontId`, `GlyphId`, `GlyphKey` | Owning, copyable plain data | Nothing outside the value: no pointer into font bytes, no backend object. Const reads are thread-safe. |
| Font: `FontSource` | Borrowed bytes (`std::span<const std::byte>`) plus a copyable `SourceIdentity` (strings) | The caller keeps the bytes alive for the parse call; nothing derived from it retains them. |
| Font: `FallbackSelector` | Borrowed, non-owning type-erased view of an application callable | The caller keeps the callable alive for as long as the selector is used. |
| Glyph: `GlyphBitmap`, `GlyphAtlas`, `GlyphAtlasEntry`, `AtlasRect`, `RasterKey`, `DistanceFieldInfo`, `AtlasPackPolicy` | Owning, copyable plain data (`ImageData` pixels are owned; `GlyphAtlas::pages` may be empty) | Nothing outside the value: no pointer, no GPU type. `find` returns a pointer into the atlas, valid until it is changed. Const reads are thread-safe. |
| Glyph: `GlyphOutline`, `OutlineContour`, `OutlineSegment`, `OutlinePoint`, `OutlineLimits`, `OutlineBox` | Owning, copyable plain data (`std::vector` of contours and segments, `custom` entries) | Nothing outside the value: no pointer, no backend object, no reference to the font bytes. Const reads (`validate`, `outlineControlBox`, copy) are thread-safe. |
| Glyph: `FieldRequest`, `FieldLimits`, `FieldBackendOption`, `FieldResult`, `FieldEffective` (`generateGlyphField`) | `FieldRequest` is a borrowed view: a `const GlyphOutline *` and a `span` of `FieldBackendOption` (string views); `FieldResult` and `FieldEffective` are owning plain data | The caller keeps the outline and the option strings alive for the call; nothing is retained after it returns and the generator keeps no state, so concurrent calls are safe. The returned `GlyphBitmap` is an owning value. |

| Glyph: `PackItem`, `PackOptions`, `PackAlgorithm`, `PadFill`, the plans and atlases `planAtlas` / `packAtlas` return | Owning, copyable plain data | Nothing outside the value ([packing](asset.md#glyph-atlas-packing-343)). Functions keep no state; const inputs may be shared between threads. |
| Glyph: `AtlasPackerView` | Borrowed, non-owning type-erased view of an application packer (like `ResourceResolverView`) | The caller keeps the bound callable alive for as long as the view is used; it is called synchronously, one call at a time. |

## Move-only RAII is the default

A new owning type is a move-only RAII value whose destructor releases exactly once. The reasons
are in the Invariants of the [index](index.md): no hidden shared ownership and no global registry
that could outlive the application's decisions. The exceptions that exist today are listed under
[Not covered / exceptions](#not-covered-exceptions); every one of them is documented in its own
header.

## VMA-backed Buffer and Image

- `Allocator` exclusively owns one `VmaAllocator` (`vmaCreateAllocator`/`vmaDestroyAllocator`) and
  is move-only. There is no default or shared allocator ([allocator](allocator.md)).
- `Buffer` owns "a coupled `VkBuffer`/`VmaAllocation`" and `Image` owns "one coupled
  `VkImage`/`VmaAllocation`", created by `createBuffer(const Allocator &, ...)` and
  `createImage(const Allocator &, ...)`. The destructor and the displaced value of a move
  assignment call `vmaDestroyBuffer` / `vmaDestroyImage` exactly once. The resource borrows the native
  `VmaAllocator` (`nativeAllocator()`); it does not keep the `Allocator` wrapper alive, so
  "moving the allocator wrapper is allowed only while preserving that native allocator".
- Order: resources (and views), then Allocator, then Device, then Instance. Samplers and every
  other allocator child go before the Allocator and Device.
- `allocationInfo()` and `nativeAllocation()` are observations. The memory they describe may be shared
  with other allocations: never free, map directly, rebind or defragment it
  ([buffer](buffer.md#exclusive-ownership-and-native-escape-hatches)).
- Host access, moves and destruction are externally synchronized; VMA's internal lock does not make a
  `Buffer` thread-safe ([buffer](buffer.md#threading), [execution](execution.md)).

## The `vk::raii` boundary

The rule the code follows (`grep -rn "vk::raii\|vk::Unique" modules core adapters integrations`):

- `vk::raii` appears **only in `modules/graphics/src/`** and, in public headers, only as the
  `#include <vulkan/vulkan_raii.hpp>` line (`instance.hpp`, `device.hpp`, `physical_device.hpp`,
  `specialization.hpp`, `shader_reflection.hpp`, `reflection_conversion.hpp`). No public signature
  names a `vk::raii` type, and no `vk::Unique*` is used anywhere.
- It is used for the three objects that the loader and dispatch tables make awkward by hand:
  `vk::raii::Context` and `vk::raii::Instance` (+ `DebugUtilsMessengerEXT`) inside `Instance::Impl`
  (`instance_impl.hpp`), `vk::raii::Device` inside `Device::Impl` (`device.cpp`), and
  `vk::raii::PhysicalDevice` for capability queries (`physical_device.cpp`). Short-lived
  `vk::raii::Context` locals provide a loader for a query in `allocator.cpp`, `image.cpp` and
  `format_properties.cpp`.
- Everything created from a Device (buffers, images, views, samplers, pipelines, pools, fences,
  query pools) is **not** `vk::raii`: it is a Terreate owner class with its own explicit destroy,
  and VMA objects are owned only through VMA.
- The boundary is therefore: `vk::raii` implements the three roots of the parent chain privately;
  the public ownership vocabulary is Terreate's move-only classes plus `vk::` handles as borrows.
  Public accessors return `vk::Instance`/`vk::Device`/`vk::PhysicalDevice`-style handles, never a
  `vk::raii` object, so an application is never asked to share a `vk::raii` owner with the library.

## Four API layers

Every beginner-facing convenience is written with the layers below it and says so. A convenience
documents its lower-level equivalent (for example the `The lower-level equivalent, step by step`
sections of [Asset-Graphics](asset_graphics.md)); the component template asks for it
(`Convenience API and its lower-level equivalent`, [component template](../development/component-template.md)).

| Layer | What it is | Example for an image upload |
| --- | --- | --- |
| Convenience | One call, defaults named in the docs and visible in the result; the name says whether it waits. | `submitImageUpload` (never waits), `uploadImageBlocking` (waits, the name says so) |
| Configurable | A description value (request) and a plan or configuration value (effective state) around the same steps; defaults are overridable. | `ImageUploadDescription` and `planImageUpload`, then `createImage(allocator, plan)` and `imageUploadItems` |
| Low-level | Explicit builders and `record*` functions: one native call each, no inference. | `prepareUploadBatch`, `recordUploadBatch`, `recordImageBarrier`, `recordBarriers`, `submitFenced`/`submit` |
| Native | The native object or handle, for anything the layers above do not offer. | `nativeHandle()`, `nativeCommandBuffer()`, `DebugUtils::nativeFunctions()` |

The same mapping holds for Graphics buffers (`bufferAllocationFor(BufferMemoryIntent)` is a plain
`BufferAllocationDescription` you may edit, then `createBuffer`), for meshes
(`uploadMeshBlocking` / `submitMeshUpload`) and for presentation. A lower layer never depends on a
higher one, and using a higher layer never prevents using a lower one on the same objects.

## Native handle access is a borrow

An accessor such as `nativeHandle()`, `nativeBuffer()`, `nativeImage()`, `nativeAllocator()`,
`nativeAllocation()`, `nativeSwapchain()` or `nativeSurface()` returns a borrow:

- never destroy, free, reset, rebind or defragment what it returns (the headers repeat this, for
  example `Swapchain::nativeHandle()`: "The borrowed native handle; never destroy it");
- it does not extend any lifetime and does not authorize concurrent use;
- it is null for a moved-from owner and becomes stale when the owner is destroyed or moved-over:
  reacquire it after a move;
- native use bypasses Terreate's checks and state tracking.

## No central Context, Controller or Engine

There is no `Context`/`Engine` object that owns the parts, no singleton and no service locator
([index](index.md), Invariants). The caller creates `Instance`, `Device`, `Allocator` and the rest
independently, and independent construction gives independent objects. The one process-wide
object is a documented consequence of GLFW: at most one live `Runtime` ([platform runtime](platform_runtime.md)).

## C++ lifetime is not GPU execution lifetime

Destroying a C++ object never proves that the GPU has finished with the native object, and the
destructor never waits. The application proves completion and only then lets the owner go:

- a successful `submit` returns a `SubmissionReceipt`; `poll()` is one nonblocking observation and
  `wait(timeout_ns)` one native wait ([completion](gpu_completion.md), [submission](gpu_submission.md));
- `RetirementQueue` and the transient pools hold the owner until every receipt is observed complete
  ([retirement](gpu_retirement.md), [transient pools](transient_allocator.md));
- a resource that is destroyed without that proof is a caller contract violation, not a detected
  state ([buffer](buffer.md), [image](image.md)).

## The safe path into retirement

`RetirementQueue::retire(Resource &owner, std::span<const SubmissionReceipt> uses)` is the
supported way to give a move-only owner up before the GPU is known to be done:

- only a non-copyable, nothrow-movable, nothrow-destructible type with `valid()` is accepted;
- the receipts must be nonempty and cover every in-flight use of that owner (the library checks the
  Device/Queue correlation and that receipts exist, not full coverage);
- on any error (`invalid_resource`, `missing_completion`, `invalid_completion`, `device_mismatch`,
  `device_lost`, `allocation_failed`) the caller still owns the resource;
- `collect()` releases an entry only when all its receipts completed;
- a non-empty queue's destructor is a fail-fast contract violation and neither waits nor frees;
- an `Image` and its `ImageView` go in one aggregate (declare `Image` before `ImageView`), because a
  separate entry per object would not infer destruction order.

## Not covered / exceptions

The repository is not perfectly uniform; these are the facts as of this page.

- **"Every owner is a move-only RAII value" has non-owning exceptions.** `Queue`, `SwapchainImage`,
  `DebugUtils`, `SubmissionReceipt` and `Completion` are copyable non-owning values;
  `CommandBuffer` and `DescriptorSet` are move-only but non-owning views whose destruction frees
  nothing (the pool does, and for command buffers "all allocations ... are retained until pool
  destruction").
- **Plan, description and configuration structs are copyable values** (for example `DevicePlan`
  is copyable and movable); they own no native object.
- **Shared ownership exists in one place.** `asset::ResolvedResource` holds
  `std::shared_ptr<const std::vector<std::byte>>`: copying shares immutable bytes. It is CPU data
  only; no GPU or native object is shared.
- **Immovable owners.** `RetirementQueue` is neither copyable nor movable, and `Runtime` is
  move-constructible but not move-assignable.
- **A deliberate leak.** When `uploadMeshBlocking`, `uploadImageBlocking` or
  `uploadCompressedImageBlocking` times out, the helper objects, staging and resources are not
  destroyed, because the GPU may still use them; they are kept on an atomic list that nothing frees
  (`abandoned` in `integrations/asset-graphics/src/*_upload_convenience.cpp`). This is the only
  place where an owner is intentionally never released.
- **Order and liveness are not checked.** Destruction order, parent liveness, stale native handles
  and receipt coverage are caller contracts everywhere; the library checks null handles, device
  correlation by native handle, and wrapper state, not whether a parent was destroyed.
- **`vk::raii` as an include.** Several public headers include `<vulkan/vulkan_raii.hpp>` although no
  public signature uses a `vk::raii` type, so the include is a build-time dependency of consumers
  that the signatures do not need.
- **Adapters and Integrations** follow the same vocabulary but each page states its own rule
  ([Asset-Graphics](asset_graphics.md), [Surface](surface.md)); this page does not re-verify them.
