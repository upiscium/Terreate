# VMA-backed Buffer (Issue #271)

`createBuffer(const Allocator &, const BufferDescription &) -> Result<Buffer>`
explicitly borrows a live allocator. The caller owns the description; creation
copies it and never mutates or retains a reference to it. There is no default
allocator, upload, staging, memcpy, command recording, submission, feature enabling,
GPU-use tracking or implicit wait. This document does not claim executed validation.

## Configuration and observation

`BufferDescription` has logical `size`, Vulkan-Hpp `usage`, and a value
`BufferAllocationDescription`: VMA `usage`, `flags`, Vulkan-Hpp `required_flags`,
`preferred_flags`, and `memory_type_bits`. Defaults are zero size/usage (invalid
until supplied), `VMA_MEMORY_USAGE_AUTO`, zero allocation flags/property masks and
zero memory-type bits (VMA chooses among compatible types). Host access is never
added implicitly. Select a HOST_ACCESS flag explicitly when mapping AUTO memory.

`configuration()` exposes a copied `requested` description separately from effective
`size`, `usage`, and `allocation`. No rounding or flag augmentation is performed;
these effective fields describe the arguments successfully used for creation, not
the memory selected by VMA. `allocationInfo()` returns a fresh value containing
`VmaAllocationInfo native` and actual `memory_properties`. Its allocation size may
exceed logical size. Native information includes memory type, device memory,
allocation-relative mapped pointer, memory offset and allocation size. Preferred
properties are preferences, not guarantees. Native memory can be shared with other
allocations; it must not be freed, mapped directly, rebound or otherwise invalidated.

This initial API uses exclusive queue-family sharing with no buffer creation flags,
pNext, custom pools, user data or persistent mapping. Supported buffer usage is the
core Vulkan 1.0 set plus shader-device-address when the allocator has its explicit
device-address flag. No device address query is added. Unsupported usage bits fail
before calling VMA. The application remains responsible for device limits and
usage-specific Vulkan prerequisites and for queue-family ownership transfers.

Supported allocation flags are dedicated memory, never allocate, within budget,
one host-access mode (sequential write or random), and one allocation strategy.
Unknown flags, mutually exclusive host modes/strategies, dedicated plus never
allocate, and unsupported memory usages are rejected. Legacy non-lazy memory usages,
UNKNOWN and AUTO variants are supported. Memory property requests are limited to
device-local, host-visible, coherent and cached; lazy/protected/vendor memory needs
an explicitly reviewed extension. Zero memory-type bits means no extra restriction;
nonzero bits further restrict VMA's compatible types. Persistent mapping, unbound
allocations and aliasing ownership are deliberately not supported.

## Exclusive ownership and native escape hatches

`Buffer` has no default or copy construction. Move construction/assignment transfer
one coupled buffer/allocation owner. `vmaDestroyBuffer` is called exactly once for
each successfully owned pair, including the displaced value on move assignment.
Destruction balances a still-outstanding wrapper map first; it never flushes it.
Self-move follows `unique_ptr` ownership semantics and does not duplicate ownership.

`nativeHandle()` returns borrowed `vk::Buffer`; `nativeBuffer()` returns `VkBuffer`;
`nativeAllocation()` and `nativeAllocator()` expose the borrowed VMA handles.
`nativeDevice()` exposes the borrowed logical `vk::Device` from the actual
`VmaAllocatorInfo.device` used to construct the allocator. This identity is
cached in the move-only Buffer PImpl during construction, not inferred from an
opaque allocator handle or the address of a movable Device wrapper.
`correlatedWith(const Device&)` requires valid Buffer and Device wrappers
and equal native Device handles; it is not a parent-liveness check. Two
moved-from/null handles cannot correlate. Buffers from different VMA allocators
on one logical Device correlate; Buffers on different logical Devices do not,
even when the Devices use the same physical GPU.
`allocationInfo()` provides allocation/native-memory escape hatches, not ownership.
Do not destroy/free those handles, separately destroy the buffer, change its binding,
defragment the allocation, or use native map/unmap to alter wrapper map state.
Native access does not authorize concurrent operations or extend any lifetime.

Moved-from values are invalid: handles/pointers including `nativeDevice()` are null,
`mapped()`, `correlatedWith()` and `valid()` are false,
`configuration()` is null, and fallible operations return `invalid_buffer`
without entering VMA. Configuration borrows should be reacquired after moves.

The native allocator and its Device/Instance parents must outlive every Buffer and
all outstanding native or mapped access. Moving the allocator wrapper is allowed
only while preserving that native allocator; destroying or replacing it is not.
Destroy resources, then allocator, then device, then instance. Physical-device
views are borrowed from the instance. No shared ownership or stale-parent detection
is provided. Use after parent destruction is a caller lifetime violation, not a
recoverable invalid-buffer state.

## Mapping, ranges and coherency

`map() -> Result<void *>` explicitly calls `vmaMapMemory` and establishes one wrapper
mapping of host-visible memory. Duplicate maps fail. AUTO allocations also require
an explicit HOST_ACCESS allocation flag. `mappedData()` is a borrowed allocation-
start pointer; only `[0, configuration()->size)` is exposed for application access.
`unmap() -> Result<void>` balances the map; unmapping without a map fails. Mapping
ownership moves with the Buffer, so an existing pointer survives transfer but not
unmap, destruction or displacement. The application must stop pointer access first.

`flush(offset = 0, size = VK_WHOLE_SIZE)` and `invalidate` return `Result<void>` and
require an outstanding wrapper map. Offsets are buffer/allocation-relative, never
device-memory-relative. WHOLE_SIZE resolves to the remaining **logical** bytes.
Zero-length ranges, offsets at/past logical size, and oversized/overflowing ranges
fail before VMA; subtraction-based validation avoids overflow. VMA handles atom-size
alignment and allocation boundaries; callers must not add the native memory offset.
Both operations still call VMA for coherent memory, where VMA can perform a no-op.

Mapping does not synchronize GPU access. For noncoherent memory the application
flushes CPU writes before GPU consumption, and establishes GPU completion plus
required memory dependencies before invalidating and reading GPU writes. Coherent
memory removes cache-maintenance requirements, not ordering, visibility barriers,
data-race restrictions or GPU completion. Unmap is not flush. Sequential-write memory
must be used consistently with that access promise. No thread may access stale
mapping pointers, and simultaneous CPU/GPU access must obey Vulkan's rules.

All mutation, observation and borrowed-handle use must be externally synchronized
against conflicting access, moves and destruction. VMA's default internal allocator
locking does not make Buffer or mapped memory thread-safe. If the allocator uses
EXTERNALLY_SYNCHRONIZED, callers must additionally serialize the allocator-wide VMA
operations as required by VMA. Cache maintenance can cover atom-rounded bytes; obey
the associated synchronization constraints, not merely the requested byte interval.

## Failures and scope boundaries

This B1-P provenance addition does not update DescriptorSets, bind descriptors,
retain resource references, change Buffer ownership or infer application
semantics. The caller retains full responsibility for native parent and GPU-use
lifetimes even when native Device identities match.

Semantic failures use `BufferError` in `terreate.graphics.buffer`, with Core
`Error` operation/context. Failed VMA create/map/flush/invalidate calls preserve the
native `VkResult` through `vk::make_error_code`, not a message-only replacement.
Failed map leaves wrapper map state unchanged. VMA owns partial-creation cleanup;
the wrapper publishes ownership only on success. As with Allocator, C++ allocation
failure may throw; Result is not a blanket exception boundary. No independent
diagnostic sink or logging policy is introduced; existing Vulkan diagnostics remain
the parent's responsibility and callers can route returned Core errors themselves.

CPU ownership and GPU completion are distinct. The application must establish GPU
completion before destruction or move-assignment displacement. Future #259 can move
this owner into an application-chosen retirement container; this API implements no
retirement queue, fences, timeline tracking, hidden submission or waitIdle.

Integration review must resolve any requirement for concurrent sharing, persistent
mapping, broader allocation/usage flags, defragmentation, or custom pools explicitly;
none is silently added. Build/source registration, tests and installed-consumer
verification are host-owned and outside these three product files. Their absence
from this leaf's edits is not a claim of linkability or passing validation.

## Memory intents (#439)

`bufferAllocationFor(BufferMemoryIntent)` (`<terreate/graphics/buffer.hpp>`) turns what the application
means to do with a buffer's memory into an ordinary `BufferAllocationDescription`, so the caller does not
have to know the VMA flags that say it:

| Intent | Meaning | Fields |
| --- | --- | --- |
| `device_local` | The GPU reads and writes it; the host does not map it (vertex, index and storage buffers, filled by an upload batch or the GPU) | `VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE`, no host access flag |
| `host_sequential_write` | The host writes it in order and the GPU reads it (a staging buffer, a per-frame uniform) | `AUTO`, `HOST_ACCESS_SEQUENTIAL_WRITE_BIT`, required `HostVisible` |
| `host_random_access` | The host reads it back, or writes it at random (a readback buffer) | `AUTO`, `HOST_ACCESS_RANDOM_BIT`, required `HostVisible` |

```cpp
graphics::BufferDescription uniform;
uniform.size = 16;
uniform.usage = vk::BufferUsageFlagBits::eUniformBuffer;
uniform.allocation = graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
```

- The result is a plain value: every raw VMA field stays available, so take the preset and edit it when more
  is needed (a dedicated allocation, a preferred property, a memory type mask).
- An intent is a request, not a promise. The effective memory is observable through
  `Buffer::allocationInfo()`, and a device without a suitable memory type refuses the creation as before.
  `device_local` does not promise that the host cannot see the memory: an integrated GPU may make it host
  visible. `map()` still requires a host-visible allocation and a host-access flag with `AUTO` usages.
- `defaultUploadStagingAllocation()` and `defaultReadbackStagingAllocation()` are defined through it
  (`host_sequential_write` and `host_random_access`); their values are unchanged.

Not covered: memory pools, host-visible device-local memory (resizable BAR) as an intent, image
allocations, and any change to what `map()` accepts.

## What `graphics.buffer` tests, and what it cannot (#379)

`graphics.buffer` links with GNU ld `-Wl,--wrap` for `vmaCreateBuffer`, `vmaDestroyBuffer`, `vmaMapMemory`,
`vmaFlushAllocation` and `vmaInvalidateAllocation`. The wrappers count the calls, record the arguments of the cache
maintenance calls and, only where a test asks, return an explicit native error instead of calling VMA (never
success); everything else reaches the real VMA. A toolchain without GNU-compatible `--wrap` cannot build this test
(the project refuses non-GNU compilers; see [non-Nix build](../development/non-nix-build.md)); no other test
depends on it silently.

- **Failure paths.** An injected native result from `vmaMapMemory`, `vmaFlushAllocation` or
  `vmaInvalidateAllocation` comes back from `map`, `flush` or `invalidate` as the structured `VkResult` code,
  with the range unchanged; a failed `map` leaves the Buffer unmapped, a failed flush or invalidate leaves the mapping
  and its address as they were, and the next call works.
- **Ranges.** Empty, out-of-bounds and overflowing ranges are rejected before VMA is called (the call counters do not
  move). Accepted ranges reach VMA exactly as given, relative to the allocation (`VK_WHOLE_SIZE` becomes the rest
  of the logical Buffer): the Buffer neither aligns nor widens them; VMA rounds them to `nonCoherentAtomSize` and
  clamps them to the allocation itself.
- **Non-coherent memory.** The test selects a host-visible memory type without `HOST_COHERENT` explicitly
  (`memory_type_bits`) and exercises the ranges above on it, logging the type index and properties. A device with no
  such type that can hold a Buffer (many desktop GPUs expose only coherent host-visible types) logs
  `non-coherent=UNAVAILABLE` and claims nothing: that line, not a PASS, is the evidence that the topology was not
  tested. The log also names the device, the number of memory types, how many are host-visible and non-coherent,
  and `nonCoherentAtomSize`.
- **Not covered.** GPU-visible round trips are in `graphics.buffer_roundtrip`; this test submits no commands and
  makes no claim about GPU synchronization.

## Threading

This is the thread statement for `Allocator`, `Buffer`, `Image`, `ImageView` and `Sampler` (the Image page links here).
None of it has a thread affinity or is tested concurrently. **Externally synchronized** means the application serializes
every call on one object, moves and destruction included; it is not a thread-safety guarantee.

- **`Allocator`.** It owns one `VmaAllocator` and its own loader context; it is externally synchronized, including `budgets()`,
  `statistics()` and the `queryMemory*` functions. Without `VMA_ALLOCATOR_CREATE_EXTERNALLY_SYNCHRONIZED_BIT` VMA locks its own
  state internally (VMA's documentation; not tested here), so `createBuffer` / `createImage` on one Allocator from several
  threads is not a data race inside VMA. Terreate does **not** promise it, because the wrappers around it (mapping state,
  moves, destruction) have no lock. With the flag, every Allocator-wide VMA call is the application's to serialize, and
  Terreate does not add the lock. An Allocator is borrowed by every Buffer, Image and transient pool made from it; it must not
  move or be destroyed while any of them is in use on any thread.
- **`Buffer`.** `map()` and `unmap()` write the `Buffer`'s mapping state (`Buffer::Impl::mapping`) and are exclusive, and
  the accessor that returns the mapped pointer, `flush` and `invalidate` read it, so none of them may overlap `map` or
  `unmap`; `nativeHandle()` / `configuration()` read fixed state. A mapped pointer is raw memory:
  concurrent CPU/GPU access to it follows Vulkan's rules, not Terreate's. VMA's internal lock does not make a `Buffer` or its
  mapping thread-safe (stated above).
- **`Image`, `ImageView`, `Sampler`.** Move and destruction are externally synchronized. The observers read state fixed at
  creation. `createImage` and `queryFormatProperties` each construct a temporary `vk::raii::Context` for the call (their own loader
  handle) and keep nothing afterwards, so concurrent calls do not share that state.
- **Different objects.** Two Buffers or Images do not share Terreate state (checked: no static or global in `buffer.cpp`,
  `image.cpp`, `image_view.cpp`, `sampler.cpp`). Vulkan's rule for the shared parent applies: creating objects from one
  Device needs no external synchronization, destroying the Device does.
