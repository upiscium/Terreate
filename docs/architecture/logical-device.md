# Logical Device and Queue Ownership

Graphics logical-device creation has three explicit stages:

```text
PhysicalDeviceCandidate + DeviceDescription
                  |
                  v
             resolveDevice
                  |
                  v
              DevicePlan
                  |
                  v
             createDevice
                  |
                  v
                Device
                  |
                  v
             borrowed Queue views
```

`resolveDevice` evaluates only the copied capability snapshot.  It does not
query Vulkan, mutate the request or snapshot, create a native object, or use
process-global selection state.  A successful `DevicePlan` owns the request,
support evidence, effective extension/feature values, queue allocations, and
all decisions.  A native failure therefore cannot rewrite or invalidate the
successful plan.

## Ownership boundaries

- `Instance` owns the Vulkan instance and its implementation identity.
- `PhysicalDevice` and `PhysicalDeviceCandidate` are borrowed views plus owned
  capability evidence; they never own or destroy a physical device.
- `Device` is an exclusive RAII owner of one `VkDevice`.  It is move-only and
  never performs an implicit `waitIdle`.  The `Instance` passed to
  `createDevice`, and the parent `Instance` of the selected `PhysicalDevice`,
  are borrowed parents and must outlive `Device`; application destruction
  order is therefore `Device` before `Instance`.
- That lifetime rule is a precondition, not hidden ownership: `Device` and its
  plan retain no `shared_ptr`, owning parent handle, or tombstone for either
  parent.  A selected physical-device view remains a borrowed Vulkan handle
  whose validity is tied to its live parent `Instance`.
- `Queue` is a plain, copyable, non-owning view containing its native handle,
  family/index coordinates, and a private Device-correlation pointer.  It has
  no `shared_ptr`, tombstone, or liveness state.  A view used after its Device
  lifetime is simply invalid by contract; the library does not try to detect
  that misuse.  Queue views follow the Device implementation through a Device
  move and must not be used after the old implementation is destroyed.

The parent identity is checked when applying a plan, so a plan resolved from
one instance cannot be applied to another.  Synthetic capability snapshots
are useful for deterministic resolution tests but intentionally do not
fabricate a native physical-device handle.

Resolution rejects a description when it would produce zero unique queue
allocations: `VkDeviceCreateInfo::queueCreateInfoCount` must be greater than
zero, and there is no successful zero-allocation `DevicePlan`.  Unsupported
optional queue requests may still be declined when another request supplies an
effective allocation.

## Queue requests and global resolution

`DeviceDescription::queue_requests` contains one
`DeviceQueueRequest` for each logical queue demand.  Each request has:

- a unique caller ID and explicit `RequirementStrength`;
- required queue flags;
- a strict `allowed_family_indices` whitelist when the list is non-empty;
- an ordered `preferred_family_indices` prefix, followed by remaining
  compatible families when the whitelist is empty; and
- one finite Vulkan queue priority.

There is no request count, role/name compatibility alias, or hidden allow flag.
An empty whitelist means all queue families, while a non-empty whitelist is
never expanded.  An optional request with no compatible family is declined and
its reason remains observable when the overall plan has another allocation.  A
request with multiple equally valid unpreferred families is ambiguous rather
than an enumeration-index winner.

Alias relations are explicit.  A request that aliases names a target caller
ID and selects one of:

- `require_alias`;
- `prefer_alias_with_distinct_fallback`; or
- `prefer_distinct_with_alias_fallback`.

`forbid_alias` is the explicit distinct-only policy.  Aliasing requires the
target allocation to satisfy the request's flags and whitelist and requires
the same native priority.  Priority is only the Vulkan queue priority; it is
not a resolver score.  The resolver searches complete allocations in canonical
caller-ID order, then compares them by the partial order formed by each
request's explicit family and alias preferences.  A crossed or otherwise
incomparable tradeoff is a resolution ambiguity; no numeric or global score
selects a winner.  Optional acceptance that would consume a resource used by
the reject alternative is likewise ambiguous without an explicit policy.
The resulting allocation and alias relations are canonicalized by
`(family_index, queue_index)`, so shuffling input requests cannot change the
global solution.  Required distinct requests fail on a one-queue family; the
#228 case of required graphics plus optional compute accepts an explicit
compute-to-graphics alias at family 0, queue 0, while an alias fallback with
incompatible priorities fails distinctly when no distinct queue is available.

Requests for `vk::QueueFlagBits::eProtected` are rejected explicitly.  This
API does not silently create protected queues or set protected queue-create
flags.

The native plan contains only unique allocations.  It also retains a
request-to-allocation assignment and an alias group for every allocation, so
the provenance of a shared queue is observable before native creation.

Queue resolution is deliberately bounded at the public `resolveDevice`
boundary.  The complete deterministic policy permits at most 32
queue-request levels, at most 256 entries in each request's
`allowed_family_indices` list, at most 256 entries in each request's
`preferred_family_indices` list, and at most 256 queue-family entries in the
capability inventory.  It retains at most 4,096 complete allocations while
comparing alternatives and spends at most 100,000 search-work units across
candidate inspection, branch and leaf visits, and pairwise global-solution
comparison.  These limits are fixed policy values, not timeouts or
process-global state.  Input bounds are checked before queue-request
normalization or capability-driven resolution work; if any input bound, the
retained-solution bound, or the search-work bound is reached, enumeration
stops without selecting a partial result and resolution returns the stable
semantic `DeviceError::queue_resolution_limit` failure.  The caller receives
no partially resolved `DevicePlan`.

## Extension and feature decisions

Only explicit requests become effective.  Every extension and feature
decision exposes `requested`, `supported`, `effective`, `outcome`, `reason`,
and `strength`.  Feature decisions additionally identify their Vulkan
`structure` and `member`.  Unsupported required items fail resolution;
unsupported optional items are declined and retained in the plan.

Vulkan 1.0 through 1.3 request and effective structures are copied into the
plan as owned, pNext-free values.  The input description is never normalized in
place.  Aggregate Vulkan 1.1, 1.2, and 1.3 feature requests are gated by the
corresponding actual interface-availability observations from #269; a required
feature fails and an optional feature is declined when that interface is not
available.  `createDevice` constructs its temporary native pNext chain from the
effective snapshot and applies the already-selected extensions, features,
queues, and priorities mechanically; it never re-resolves.

## Scope exclusions

Logical-device creation does not add surface capability queries, swapchains,
submission, resources/VMA ownership, or synchronization policy.  Those remain
outside this component and later work units.

## Threading and lifetime operations

This section is the thread statement for `Instance`, `PhysicalDevice` / `PhysicalDeviceCandidate`, `Device` and
`Queue` (there is no separate Instance page). It states what the code does; where a use is not established it says so.
The vocabulary is that of [execution](execution.md#callbacks-and-thread-affinity): **externally
synchronized** means the application serializes the calls on one object, moves and destruction included; it is not a
thread-safety guarantee. Nothing here has a thread affinity: any thread may call any function. None of it is tested
under concurrent use, so every "may overlap" below is a reading of the source plus the Vulkan rules
(`vk.xml` of Vulkan-Headers 1.4.350 for the externally synchronized parameters), not a test result.

**No shared Terreate state between objects.** Graphics keeps no process-wide Vulkan state: each `Instance` owns its
own `vk::raii::Context` (loader and dispatch table), the Allocator and a few queries create their own, and the rest call the
loader's entry points, whose dispatch goes through the handle. The only mutable state shared by objects of
different owners is two atomic counters (the Swapchain generation and the transient pool identity); the
function-local `static const` error categories are immutable after their thread-safe initialization. So two
`Instance`s, or two `Device`s, are independent as far as Terreate is concerned. Whether the loader and drivers are
safe for that is the Vulkan loader's matter and is not verified here.

| Object | Operations | Rule |
| --- | --- | --- |
| `queryInstanceCapabilities`, `resolveInstance`, `resolveDevice`, `resolvePresentation` | create no native object or are pure | any thread, any number at once; each call builds its own loader context or touches only its arguments |
| `createInstance` | creates the Instance | any thread; several calls may run at once, each with its own context. The Debug Utils callback of the new Instance can run on the calling thread before the call returns ([diagnostics](diagnostics.md#threads)) |
| `Instance` | move, move assignment, destruction | externally synchronized; must not overlap any call that uses the Instance or an object made from it (Vulkan: `vkDestroyInstance` instance is externally synchronized). Destroy it last |
| `Instance` | `valid`, `nativeHandle`, `plan`, and every function that takes `const Instance &` (`queryPhysicalDevices`, `createDevice`, `createSurface`, `createDebugUtils`, `querySurfaceSupport`, `queryFormatProperties`, `createSwapchain`) | read the Instance without writing to it (checked in the source); calls may overlap each other and the Vulkan commands behind them have no externally synchronized parameter. Not tested |
| `PhysicalDevice`, `PhysicalDeviceCandidate`, `PhysicalDeviceInventory` | all observers | plain values (handle, identity pointer, owned snapshot); reads never write; copies are independent. Assigning to one object while another thread reads it is the caller's race |
| `createDevice` | creates the Device | reads the Instance and plan; may overlap other creations. Several Devices from one Instance are independent |
| `Device` | move, move assignment, destruction | externally synchronized; must not overlap any call that uses this Device or an object created from it (Vulkan: `vkDestroyDevice` device is externally synchronized). A move also changes the address that `SubmissionReceipt`, `Completion` and `RetirementQueue` hold |
| `Device` | `valid`, `nativeHandle`, `plan`, `correlatedWith`, `queue`, `queues` | read state fixed when `createDevice` returned (the queue list is built there and never changes); may overlap each other |
| creating objects on one Device | `createBuffer`, `createFence`, `createShaderModule`, ... | Vulkan marks no `VkDevice` parameter of a `vkCreate*` as externally synchronized (the exceptions are members of the create info: the `surface` and `oldSwapchain` of a Swapchain, and the cache of a pipeline created with an externally synchronized cache), and Terreate adds no lock and no shared state to these calls, so creating different objects from several threads is not a Terreate race (not tested). Each created object is then externally synchronized as its own page says |
| `Queue` (a copyable value) | copy, read | safe; shares nothing |
| the `VkQueue` behind a `Queue` | `submit`, `submitFenced`, `presentImage`, the queue debug labels, `uploadMeshBlocking` and the other blocking uploads | externally synchronized by the application, **including every alias** of the same queue (two `Queue` values of one family and index; two requests that resolved to one allocation). Terreate takes no lock. `vkQueueSubmit2` and `vkQueuePresentKHR` mark `queue` as externally synchronized in `vk.xml` (written there as "maybe": the exception is a queue created with the internally-synchronized flag of `VK_KHR_internally_synchronized_queues`, and Terreate sets no queue-create flag) |

Which calls may run concurrently with each other, in one sentence: anything that only reads an object may overlap
other reads of it; anything that moves, assigns, destroys, or (for a queue, command pool, descriptor pool,
Swapchain or Surface) uses the Vulkan object in a way Vulkan marks externally synchronized, must not overlap any other use
of that object.

**A stale use is not detected.** A `Queue`, `PhysicalDevice` or borrowed handle used after its parent was destroyed is invalid by
contract, from any thread; the same is true when another thread destroys the parent during the use.
