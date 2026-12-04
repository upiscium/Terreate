# Explicit GPU submission

`terreate/graphics/submission.hpp` is the application-controlled Vulkan 1.3
submission boundary. `submit(device, queue, description)` validates a nonempty
batch of executable primary CommandBuffer borrows, then makes exactly one
`vkQueueSubmit2(queue, 1, ...)` call. It never enables features, submits secondary
buffers, or supports protected work/device groups. synchronization2 must actually
be enabled in the DevicePlan; timelineSemaphore must actually be enabled for any
timeline declaration. Capability support alone is insufficient.

The caller supplies waits/signals as `SubmissionSemaphore` arrays, declaring
binary or timeline type and setting the native `SemaphoreSubmitInfo` semaphore,
stageMask and value. Binary values are zero. pNext and deviceIndex must be zero;
duplicate entries and contradictory wait/signal declarations are rejected.
Stage masks and values are not inferred or widened. Native semaphore type,
Device ownership, valid stage support for the queue, signal history, fence
unsignaled state, and all other Vulkan execution validity remain caller
preconditions: raw handles cannot prove those facts. No barriers or dependencies
are inferred. Native handles remain available for direct Vulkan use.

## Submission is not completion

Supply a `CompletionDescription` whose Device/Queue match the selected
submission Device/Queue, whose caller-issued `requested` and `effective`
identities are each valid (they may differ), and whose condition is non-null.
For fence completion, `description.fence` must be the identical fence in the
condition. For timeline completion, an explicit timeline signal must name the
identical semaphore and value and include `ALL_COMMANDS`. This full-work scope
is required even when a narrower signal would satisfy another application need.
Identity serials are never generated or reused by the library.

Only native SUCCESS returns a `SubmissionReceipt`. Native failure returns
`Result`/`Error` with the exact Vulkan error code, including device loss; no
failure receipt or completion assertion is manufactured.

The receipt's `initialCompletion()` creates the #257 borrowed `Completion`
token with outcome `unavailable`, preserving caller-supplied requested and
effective identities (which may differ). This performs **no native query**:
a successfully submitted batch is not evidence that GPU execution is pending
or completed. A copied #257 `Completion` is caller-reported observation,
not independent proof of submission; only the receipt's successful native
submission establishes that association.

`receipt.poll()` performs one `vkGetFenceStatus` or
`vkGetSemaphoreCounterValue`. `receipt.wait(timeout_ns)` performs one
`vkWaitForFences` or `vkWaitSemaphores`, with the explicit nanosecond timeout
(`UINT64_MAX` means infinite). Results distinguish pending, completed and timeout;
device loss and other native failures retain their native error codes in Error.
A successful counter query below the target is pending **with native SUCCESS**
and the actual counter value, not fabricated NOT_READY. No automatic conversion
to #257 Completion is attempted: that value's pending/native-result constraints
do not represent this successful below-target query.

## Borrows, CPU state and synchronization

The batch arrays and CommandBuffer view objects survive the submit call. The
Device, its Instance parents, command pools/allocations, synchronization objects,
and every referenced resource must survive all GPU use. Receipts borrow the
Device at the same address, the Queue, native completion object, and identity
domains; those parents must survive every query/copy. Do not move/destroy their
Device or reset/reuse their fence/semaphore for different work while querying a
receipt. A dangling borrow cannot be detected by this API. Copies retain no
ownership and destruction performs no native work.

CommandBuffer provenance exposes the borrowed native Device origin, pool family,
protected allocation, primary level and CPU-observed executable state. A submit
does **not** mutate this state or mark buffers pending. An executable observation
does not authorize resubmission, reset, or resource destruction. In particular,
ONE_TIME_SUBMIT work needs caller-controlled reset/re-recording after completion;
the CPU observation does not track Vulkan's post-execution invalidation. Pending
use and simultaneous-use restrictions, duplicate buffers in a batch, reuse and
every queue's outstanding uses remain the caller's responsibility.

Externally synchronize Queue submissions (including aliases), pools/buffers,
fences, semaphore operations and receipt queries as Vulkan requires. There are
no implicit waits, resets, retries, background work, global owners, resource
retirement or in-flight tracking. Completion of this batch alone does not prove
that every use of a resource on other queues has finished.

The registered source tests intercept native calls for exact argument/result
checks and exercise real headless fence completion. The separate timeline test
requires genuinely enabled timeline support; capability-unavailable is SKIP,
never PASS. Project verification and package smoke are host-owned.

## Fenced submission helpers (#441)

`<terreate/graphics/synchronization.hpp>` shortens the common case of a submission that signals
one `Fence` without adding any behaviour:

- `fenceCompletion(device, queue, fence, identity)` and `timelineCompletion(device, queue,
  timeline, signal_value, identity)` only build a `CompletionDescription`. `requested` and
  `effective` are the same identity (the common case); fill the struct yourself to say anything
  else. A moved-from `Fence` gives a null native fence, which `submit` refuses.
- `submitFenced(device, queue, fence, identity, {command_buffers, waits, signals})` makes exactly
  one `submit()` with the fence as the native fence and as the completion condition. It never
  waits, returns `submit()`'s errors unchanged and hands back the same `SubmissionReceipt`. The
  fence must be unsignaled and not used by another submission, as with `submit`.
- The identity's domain and a nonzero serial are still the caller's: the library does not number
  submissions.

What the tests show: the builders put every argument in the right member, `submitFenced` returns
a receipt whose condition is the given fence, a moved-from fence is refused, and a resource
retired with the receipt is collected once the fence is signaled. That `submitFenced` makes one
native submission holds by construction (it calls `submit` once); no test counts native calls.

## The one-shot upload pattern

Record the upload, call `submitFenced`, then hand the `PreparedUploadBatch` to a
`RetirementQueue` with the receipt instead of waiting for the fence on the spot:

```cpp
const auto receipt = graphics::submitFenced(device, queue, fence, identity, {.command_buffers = buffers});
const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
upload_retirement.retire(*upload, uses);   // the staging memory dies only after the fence signals
```

The queue lives longer than anything it covers, is polled with `collect()` (a non-blocking
observation per receipt), and is drained when the application shuts down. Because the staging
memory is owned by the queue from the moment of submission, no early return can destroy memory
the GPU still reads, provided the fence that proves completion is the upload's own: a fence
that the application later resets (the frame loop's) cannot serve as the evidence, and
neither can a command buffer it reuses; if `retire` itself fails the owner is still the caller's, so the caller must
wait for the GPU (one `vkQueueWaitIdle`) before it lets go. `examples/textured_quad` uses this
pattern.

## Threading

No call here has a thread affinity, starts a thread or holds a lock. **Externally synchronized** means the
application serializes the calls on one object, moves and destruction included.

- **`submit` / `submitFenced`.** One `vkQueueSubmit2` on the calling thread. The `Queue` is externally
  synchronized by the application, **including aliases** (two `Queue` values naming one `VkQueue`), and so are the
  fence passed to it (`vkQueueSubmit2` marks it so) and the command buffers and their pools. The call never waits.
  The command buffers are read, not changed (`submit` does not touch their wrapper state).
- **`Fence`.** `status()` and `wait()` read only the handle fixed at creation and make one native call; `vkGetFenceStatus` and
  `vkWaitForFences` have no externally synchronized parameter in `vk.xml` (Vulkan-Headers 1.4.350), and Terreate keeps no
  state they could race on, so a wait on one thread does not race with `status()` on another (not tested). `reset()`, move and
  destruction must not overlap any other use, **including a wait that is still blocked**. The header's wording ("host
  access to one Fence is externally synchronized") is the conservative form of this.
- **`Semaphore` host operations.** `counterValue()`, `wait()` and `signal()` are `const`, read only the handle and make
  one native call (`vkGetSemaphoreCounterValue`, `vkWaitSemaphores`, `vkSignalSemaphore`; none has an externally
  synchronized parameter in `vk.xml`). A host wait for a timeline value on one thread may therefore run while another thread
  signals the same Semaphore, which is the usual use of a timeline wait; Terreate does not serialize or order them (not
  tested). Move, move assignment and destruction (`vkDestroySemaphore`) must not overlap any call, including a blocked wait.
  A *binary* Semaphore is only ever used through its handle by `submit`, acquire and present, whose own rules apply.
- **`SubmissionReceipt`.** A copyable value that borrows the Device by address and the fence or semaphore by handle.
  `poll()` and `wait(timeout_ns)` are one native call each on the calling thread and write nothing in the receipt.
  Copies may be read on different threads; the fence or semaphore must not be reset, reused or destroyed while any of them is
  observed, and the Device must not move.
- **Blocking helpers.** `uploadMeshBlocking`, `uploadImageBlocking` and `uploadCompressedImageBlocking` take no lock of
  their own. Their `vkQueueSubmit2` is the queue call above, so an application that shares the queue with other
  threads must hold its queue lock for the whole call, including the wait ([asset-graphics](asset_graphics.md#threading)).
