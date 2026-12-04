# Queries, timestamps and memory statistics (#341)

`<terreate/graphics/query_pool.hpp>`, `<terreate/graphics/memory_statistics.hpp>` and
`<terreate/graphics/measurement.hpp>` are explicit measurement primitives: GPU timestamps, pipeline
statistics and the VMA memory budget and statistics. They are mechanisms for the application; there
is no profiler, no frame instrumentation, no background thread and no UI. Nothing runs unless the
application calls it, and an application that never includes these headers pays nothing. A future
inspector (#337) can be built on them as a consumer.

The application controls when a query is reset, written and read, and when the host waits. No
function here submits work, adds a barrier, waits (except the `wait` read the application asks for)
or infers state.

## QueryPool

`QueryPool` is a move-only RAII owner of one `VkQueryPool`, created by
`createQueryPool(device, QueryPoolDescription)`.

| Field | Meaning |
| --- | --- |
| `type` | `timestamp` or `pipeline_statistics`. Occlusion queries are not offered. |
| `count` | 1 to `max_query_pool_query_count` (65536). Zero is `invalid_description`, more is `query_count_limit`. |
| `pipeline_statistics` | The statistic bits of a statistics pool (the 11 core Vulkan 1.0 bits, non-empty); empty for a timestamp pool. |
| `identity` | Optional `MeasurementIdentity{name, caller_id}` copied into every result. |

`validateQueryPoolDescription` is the pure CPU part of this check (no Device, no native call).

The Device is borrowed and must outlive the pool. Destroying a pool, or move-assigning over it, while
a submitted command buffer still uses it is the application's contract, as for every Graphics owner:
nothing is tracked and destruction never waits. Host access is externally synchronized.

## Unsupported capability is named

Nothing is skipped silently. Each missing capability is a `QueryPoolError`:

| Error | When |
| --- | --- |
| `pipeline_statistics_not_enabled` | A statistics pool, but `pipelineStatisticsQuery` is not **enabled** on the Device (support alone is not enough; request it in `DeviceDescription`). |
| `timestamp_not_supported` | At creation: no planned queue family has `timestampValidBits > 0`. When writing: the command's queue family has none. |
| `synchronization2_not_enabled` | `recordWriteTimestamp` without `synchronization2` (it records `vkCmdWriteTimestamp2`, as submission requires it too). |
| `host_query_reset_not_enabled` | `resetQueryPoolHost` without the Vulkan 1.2 `hostQueryReset` feature. |
| `unsupported_queue_family` | A reset or begin/end on a queue family with neither graphics nor compute capability. |

Other named errors: `invalid_device`, `invalid_command_buffer`, `invalid_query_pool` (moved-from),
`not_recording`, `parent_mismatch` (CommandBuffer or pool of another Device), `wrong_query_type`,
`invalid_query_range`, `invalid_stage`, `invalid_timestamp_bits`, `invalid_timestamp_period`,
`invalid_result_values` and `invalid_queue_family`. Native failures keep their `VkResult` as a
Vulkan error code. The checks listed here happen before the native call; the stage of a timestamp is checked to be exactly one bit, and whether it suits the queue family (and enabled features) stays the application's, as does the reset state, begin/end pairing and render pass scope. A tick count is converted through a `double`, so an absolute 64-bit value above 2^53 loses precision (deltas do not).

`queryTimestampCapabilities(device or PhysicalDeviceCapabilities, queue_family)` observes what a
queue family offers: `valid_bits` (0 means no timestamps, an observation and not an error),
`period_ns` (`limits.timestampPeriod`) and `compute_and_graphics`
(`limits.timestampComputeAndGraphics`).

## Recording

Each recorder needs a recording `CommandBuffer` of the Device and a pool of the same Device, and
issues exactly one native command:

| Function | Native call | Extra requirements |
| --- | --- | --- |
| `recordResetQueryPool(device, command, pool, range)` | `vkCmdResetQueryPool` | graphics or compute queue family |
| `resetQueryPoolHost(device, pool, range)` | `vkResetQueryPool` | `hostQueryReset` enabled; the application guarantees no pending GPU use of those queries |
| `recordWriteTimestamp(device, command, pool, query, stage)` | `vkCmdWriteTimestamp2` | timestamp pool, `synchronization2`, queue family `timestampValidBits > 0`, `stage` exactly one stage bit |
| `recordBeginQuery` / `recordEndQuery(device, command, pool, query)` | `vkCmdBeginQuery` (flags 0) / `vkCmdEndQuery` | pipeline statistics pool, graphics or compute queue family |

Both reset paths exist because the application chooses where the reset happens (in the command
stream or from the host). Queries must be reset before they are written; begin/end pairing, render
pass scope and the reset state are the application's, as with any native command.

## Reading

`getQueryResults(device, pool, {range, wait})` is one `vkGetQueryPoolResults` with 64-bit values and
the availability flag, so availability is always explicit. `VK_NOT_READY` is not an error: it shows
as `QueryAvailability::not_ready` for the queries that have no result yet. With `wait == false` the
call never blocks. With `wait == true` the host blocks until every query is available; waiting on a
query that was reset and never submitted for writing never returns, which is the application's
contract. Partial results are not offered. Other native failures (for example device loss) are errors.

`QueryResults` is a value copy: `availability[i]`, and `values_per_query` values per query (zero for
a `not_ready` query; `valuesOf(i)` returns an empty span for it). It also carries the pool's
`identity`, `type`, `first_query` and statistic flags.

### Timestamp conversion

`timestampToNanoseconds(ticks, capabilities)` returns `(ticks & mask(valid_bits)) * period_ns` and
`timestampDeltaNanoseconds({begin, end}, capabilities)` takes the difference modulo
`2^valid_bits`, so one wrap of a counter with fewer than 64 valid bits gives the right delta (an
interval longer than one wrap cannot be told apart). Both return a `double` and refuse valid bits
outside 1..64 or a non-finite or non-positive period by name. Timestamps from different queues or
devices are not comparable.

### Pipeline statistics

`toPipelineStatistics(flags, values)` maps one query's values to named counters. Vulkan stores the
counters of the enabled bits in ascending bit order, which is the member order of
`PipelineStatistics`: `input_assembly_vertices`, `input_assembly_primitives`,
`vertex_shader_invocations`, `geometry_shader_invocations`, `geometry_shader_primitives`,
`clipping_invocations`, `clipping_primitives`, `fragment_shader_invocations`,
`tessellation_control_shader_patches`, `tessellation_evaluation_shader_invocations`,
`compute_shader_invocations`. A counter is present (`std::optional`) only when its flag was queried.
A value count that does not match the flags is `invalid_result_values`.

## Memory budget and statistics

`queryMemoryBudgets(allocator, identity = {})` is one `vmaGetHeapBudgets` copied into a plain
`MemoryBudgets` (cheap). `queryMemoryStatistics(allocator, identity = {})` is one
`vmaCalculateStatistics` copied into `MemoryStatistics` (total, per heap, per memory type), which
walks all VMA blocks under VMA's lock, so call it when you choose to measure and not per frame by
default. Both are value snapshots taken at call time: nothing is retained, cached or polled. A
moved-from Allocator is `AllocatorError::invalid_allocator`. `Allocator::budgets()` and
`statistics()` still return the raw VMA structures.

Budget versus estimate is explicit in `MemoryBudgets::source`:

- `memory_budget_extension`: the Allocator was created with
  `VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT` (which requires `VK_EXT_memory_budget` enabled on the
  Device). `usage` and `budget` come from the driver through VMA, which refreshes them after a number
  of allocation operations and extrapolates between refreshes, so they estimate the current process.
- `vma_estimate`: no flag. `usage` is the bytes of the memory blocks VMA allocated and `budget` is 80%
  of the heap size. These are not driver or operating system figures.

Allocation size minimum and maximum are 0 when there is no allocation (VMA's own sentinel is
normalized away).

## Measurement identity

`MeasurementIdentity{name, caller_id}` is two free-text strings the application may attach (to a
`QueryPoolDescription`, or as the optional argument of the memory queries). They are copied into the
results and nowhere else: no registry, no driver call (use [Debug utils](debug_utils.md) for native
object names).

## Observing the effective capability state

Every error above names a capability that was missing. The state those checks read is observable
before any call, so an application can decide itself instead of waiting for an error (nothing is cached
or polled; each line is a value read at the call):

| Question | Where to read it |
| --- | --- |
| Does a queue family write timestamps, how many bits, at what period? | `queryTimestampCapabilities(device, queue_family)` (or from a `PhysicalDeviceCapabilities` snapshot): `valid_bits` (`supported()`), `period_ns`, `compute_and_graphics`. Zero bits is an observation, not an error. |
| Is `pipelineStatisticsQuery` enabled? Is `hostQueryReset` enabled? Is `synchronization2` enabled? | The Device's plan: `device.plan()->enabledFeatures10().pipelineStatisticsQuery`, `enabledFeatures12().hostQueryReset`, `enabledFeatures13().synchronization2` (`plan()` is null for a moved-from Device). These are the **enabled** features, which the errors above check, not the supported ones. |
| Is the memory budget a driver figure or a VMA estimate? | `MemoryBudgets::source` of `queryMemoryBudgets` (`memory_budget_extension` or `vma_estimate`); the request side is `Allocator::effectiveFlags()` and `Allocator::configuration()`. |
| Is `VK_EXT_debug_utils` enabled (for names that profilers read)? | `instance.plan()->debugUtilsEnabled()`, see [Debug utils](debug_utils.md#enabling). |

Requested state stays separate from effective state as in
[configuration](configuration-resolution.md): `DeviceDescription` is the request, the plan is what the Device
was created with.

## Coexistence with external GPU debuggers and profilers

Terreate adds no API layer and no function hooks between the application and the driver, keeps no
global state in the query, Debug Utils or Allocator budget code, and adds no implicit names or labels. The Debug
Utils entry points are loaded through `vkGetInstanceProcAddr` into a value the application holds. Timestamps,
pipeline statistics and the memory budget are ordinary `vkCmdWriteTimestamp2`, `vkCmdBeginQuery`,
`vkGetQueryPoolResults` and `vmaGetHeapBudgets` calls, made only when the application calls the function.
Names and labels are plain `VK_EXT_debug_utils` calls the application chooses to make ([Debug utils](debug_utils.md)).

The one thing Terreate installs is a Debug Utils messenger: `createInstance` creates it whenever
`InstancePlan::debugUtilsEnabled()` is true, and its callback forwards to the application's `DiagnosticSinkView`
([diagnostics](diagnostics.md)). A messenger of an external tool is a separate Vulkan object; this page does not
claim how a given tool treats two messengers.

**Not verified:** no run with RenderDoc, Nsight, or any other capture or profiling tool has been done for
these primitives or for the messenger. The statements above follow from what the code does and does not call, not
from a test against a tool.

## Not offered

No automatic frame profiler, no per-frame scheduling, no UI, no occlusion queries, no partial
results, no `VK_KHR_performance_query`, no calibrated timestamps and no result smoothing. Those can be
built on top by the application.

## Minimal explicit example

```cpp
// The Device enabled synchronization2; the application owns the command buffer, queue and fence.
auto pool = unwrap(graphics::createQueryPool(device, {graphics::QueryType::timestamp, 2, {}, {"fill", "frame-12"}}));
auto caps = unwrap(graphics::queryTimestampCapabilities(device, queue.familyIndex()));

unwrap(command.begin());
unwrap(graphics::recordResetQueryPool(device, command, pool, {0, 2}));
unwrap(graphics::recordWriteTimestamp(device, command, pool, 0, vk::PipelineStageFlagBits2::eAllCommands));
// ... the work to measure ...
unwrap(graphics::recordWriteTimestamp(device, command, pool, 1, vk::PipelineStageFlagBits2::eAllCommands));
unwrap(command.end());
// The application submits and waits (fence), then reads whenever it chooses:
auto results = unwrap(graphics::getQueryResults(device, pool, {{0, 2}, false}));
if (results.allAvailable()) {
  auto ns = graphics::timestampDeltaNanoseconds({results.valuesOf(0)[0], results.valuesOf(1)[0]}, caps);
}
```

## Threading

No thread affinity, no lock and no shared state; none of it is tested concurrently. **Externally synchronized** means the
application serializes the calls on one object, moves and destruction included.

- `QueryPool`: move and destruction are externally synchronized (`vkDestroyQueryPool` marks the pool) and must not overlap
  any use. `recordResetQueryPool`, `recordWriteTimestamp`, `recordBeginQuery`, `recordEndQuery` follow the `CommandBuffer` rule: externally
  synchronized with that buffer and its pool ([command lifecycle](command_lifecycle.md#thread-use-and-host-synchronization)).
- `getQueryResults` makes one `vkGetQueryPoolResults` on the calling thread. `vkGetQueryPoolResults` has no externally
  synchronized parameter in `vk.xml` (Vulkan-Headers 1.4.350), and the call writes nothing in Terreate, so reading a pool on one
  thread while another reads it is not a Terreate race; the page above states host access as externally synchronized, which is the
  conservative form. With `wait == true` it blocks the calling thread; `wait == false` never does.
- `queryMemoryBudgets` and `queryMemoryStatistics` are Allocator observations: externally synchronized, as the Allocator is
  ([buffer](buffer.md#threading)).
- `timestampToNanoseconds`, `timestampDeltaNanoseconds`, `toPipelineStatistics` and `queryTimestampCapabilities(capabilities, ...)` are pure
  functions of their arguments. The Debug Utils messenger that `createInstance` installs is stated in
  [diagnostics](diagnostics.md#threads).
