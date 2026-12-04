# Transient resource pools (#329)

`<terreate/graphics/transient_allocator.hpp>` offers `TransientBufferPool` and `TransientImagePool`: an
application-owned way to reuse Buffers and Images instead of creating and destroying one per frame or per
pass. It is a thin layer over `createBuffer`/`createImage` and the completion evidence of
[Submission](gpu_submission.md) and [Completion](gpu_completion.md).

## What it is not (the Issue's non-goals)

- No frame scheduler and no frame numbers. The pool never decides what a frame is. The only counter is the
  `generation` the application passes to `collect`, and only the application advances it.
- No global or hidden allocator: a pool is an explicit value you construct from an `Allocator` and destroy.
- No inference of semantic lifetime. The pool does not know what a resource is for, which passes use it or
  when it is "dead". The application says when it gives a resource back and what GPU work may still use it.
- No RenderGraph and no dependency on one. A pool is usable by itself.
- No thread, no background work, no implicit wait, no `waitIdle`. All calls on one pool and its leases are
  externally synchronized by the application (not thread-safe, not tested for concurrency).
- No layout tracking and no clearing.

## Lifecycle

```text
acquire(description)
   |  reuses a FREE compatible resource, else createBuffer/createImage     -> lease
   v
application uses the resource (records, submits; the library sees none of it)
   |
release(lease, receipts)       receipts = SubmissionReceipt of every submission that may still use it
   |                           (or releaseUnused(lease): the application's promise of "no GPU use")
   v
PARKED  -- collect(generation) polls every receipt (nonblocking) --> still pending: stays PARKED
   |                                                             --> all complete: FREE (stamped generation)
   v
FREE  -- acquire(compatible) --> lease again (reused = true)
   |
   +-- trim(policy) / reset() / pool destruction  --> the resource is destroyed
```

Counts and bytes of the three states (leased, parked, free) are in `statistics()`.

## What is guaranteed, and what is not

Guaranteed:

- A parked resource moves to the free list only when `collect` observed every receipt it was released with as
  natively complete (the same nonblocking `SubmissionReceipt::poll()` and the same two-phase rule as
  `RetirementQueue::collect`: a native poll error, `VK_ERROR_DEVICE_LOST` included, is returned unchanged and
  nothing moves). The pool never frees or reuses on a guess, and `acquire` never collects or trims by itself.
- `release` accepts the receipts under the same rule as `RetirementQueue::retire` (nonempty, one live Device
  per entry, queue correlated with its Device), and additionally requires that Device to be the resource's own
  (`device_mismatch` otherwise). On any error the lease is unchanged and still valid.
- A lease belongs to one pool: a foreign lease is `lease_not_from_pool`, a released/moved-from lease is
  `already_released`. Neither changes any state.
- A reused Buffer or Image is the same native object as before (`nativeHandle()` equal) and no new VMA
  allocation is made.

Not guaranteed (the application's responsibility):

- That the receipts you pass cover every use. The pool checks the Device/Queue correlation only, exactly like
  `RetirementQueue`: it cannot see which submissions touched a resource.
- `releaseUnused` is a promise that no submitted work ever touched the resource since `acquire`. Breaking it is
  a contract violation (the resource may be reused while the GPU still uses it).
- **Buffer contents** of a new or reused Buffer are undefined; nothing is cleared.
- **Image layout** of a reused Image is unknown to the library. `TransientImage::knownLayout()` is the requested
  `initial_layout` for a new Image and empty for a reused one. Transition it from your own knowledge, or from
  `eUndefined` (which discards the contents). Contents are undefined as well.
- Views, descriptor sets and other objects created from a leased resource are not tracked; destroy or retire
  them yourself (see [Retirement](gpu_retirement.md)) before the resource is destroyed by `trim`, `reset` or the
  pool's destruction. Reusing a resource keeps its native handle, so a view stays valid while you keep it, but
  the pool will not do that for you.
- **Buffer mapping** is not touched: a Buffer that is still mapped when released comes back mapped (`mapped()` true)
  on reuse, and `map()` would then be `already_mapped`. `unmap()` before `release`, or keep using the existing
  mapping. Do not move the Buffer/Image out of a lease or assign over it: the lease then reports `valid() == false`
  and release is `already_released`.
- The borrowed Device, Queue, Fence/Semaphore of every receipt must stay alive until the `collect` that observes
  them (the `RetirementQueue` contract). A parked resource is destroyed without waiting when the pool is destroyed
  or move-assigned over (the displaced pool's free AND parked resources go): collect first.
- A lease that is destroyed without `release` destroys its resource like any `Buffer`/`Image` (complete the GPU
  work first). The pool is not told and counts it as leased from then on, so `pendingCount()` stays nonzero.

## Reuse rules

Buffer: same `usage`, same `allocation` (every field of `BufferAllocationDescription`) and same size bucket.
Usage is compared exactly, a superset does not match. `TransientBufferPoolDescription::size_policy`:

| Policy | Rule |
| --- | --- |
| `exact` (default) | Reuse only the identical size. |
| `power_of_two` | The pool creates and matches `bit_ceil(size)` bytes. A request of 600 bytes reuses a free 1024-byte Buffer. The lease's `buffer()->configuration()->size` is the real size; `requested().size` is what was asked. Sizes above 2^63 are `invalid_description`. |

Image: identical format, extent, dimensions, mip levels, array layers, samples, tiling, usage, initial layout,
creation flags and allocation. Among compatible free resources the most recently freed one is reused first.

## Budget, statistics, trim, reset

- `byte_budget` (optional, in the pool description) limits the sum of VMA allocation bytes of every live resource of
  the pool (leased + parked + free). Creating a NEW resource that would exceed it is `budget_exceeded` and changes
  nothing. A Buffer is checked against its (bucket) size before creation and against the real allocation after it;
  an Image only after creation, so an over-budget Image is created and destroyed again (it never reached the GPU) and
  counted in `created_count` and `destroyed_count`. The pool never trims to make room: the application calls `collect`
  and `trim` and retries.
- `statistics()` is a plain value: leased/parked/free counts and bytes, created/reused/destroyed totals and the
  high-water bytes. Bytes are `VmaAllocationInfo::size`. For the allocator's own view use
  `queryMemoryStatistics` ([Queries](queries.md)).
- `trim({mode, value})` destroys free resources only (never leased or parked ones): `all`; `free_bytes_over` keeps at
  most `value` free bytes, destroying those freed earliest first; `freed_before_generation` destroys those whose
  generation stamp is below `value`. The stamp is the `generation` passed to the `collect` that freed the resource,
  or, for `releaseUnused`, the generation of the latest `collect` (0 before the first).
- `reset()` destroys all free resources and zeroes the totals. It is refused with `pending_resources` while any
  resource is leased or parked. There is deliberately no forced reset: after a lost Device, destroy the pool (its
  destructor destroys free and parked resources) as part of the same teardown as every other owner.
- `pendingCount()` (leased + parked) and `requireNoPending()` are the assertion-free checks before destroying a pool.
  Destroying a pool destroys its free AND parked resources: the application must have proven completion of the
  parked ones (collect them first). It never terminates and never waits.

Pool identities come from a process-wide atomic counter used only to recognize leases; it carries no allocator state. A
Buffer over budget after creation is rolled back like an Image (counted in `created_count` and `destroyed_count`, not in
the high-water mark).

The Allocator is borrowed and must outlive the pool and every lease. A pool is movable; a moved-from pool answers
`invalid_pool`.

## The same thing by hand

Without a pool, the lower-level equivalent is a `Buffer`, a `RetirementQueue` and your own free list:

```cpp
auto buffer = createBuffer(allocator, description);       // you create it
// ... record and submit; keep the SubmissionReceipt
retirement.retire(buffer, receipts);                    // destroyed by collect(): not reusable
```

`RetirementQueue::collect` destroys the owner it holds, so it cannot hand a resource back for reuse. That is why the
pools keep their own parked list but use the same evidence (`SubmissionReceipt`) and the same polling rule, instead of
a second completion concept. By hand you would store `{Buffer, receipts}` pairs, poll the receipts yourself and keep the
completed Buffers in a list; the pool is that list plus the compatibility rule and statistics, nothing more.

## Errors

`TransientAllocatorError` (category `terreate.graphics.transient_allocator`): `invalid_parent`, `invalid_pool`,
`invalid_description`, `lease_not_from_pool`, `already_released`, `missing_completion`, `invalid_completion`,
`device_mismatch`, `budget_exceeded`, `pending_resources`, `invalid_trim_policy`, `allocation_failed`. `acquire` returns
`BufferError`/`ImageError` from creation unchanged; `collect` returns native poll errors unchanged.

## Tests

`graphics.transient_allocator.cpu` (error category, lease states, defaults) and `graphics.transient_allocator`
(headless, validation layer required and silent): a real submission and fence, `collect` that keeps a parked resource
while the fence status is injected as `VK_NOT_READY` (a link-time wrap of `vkGetFenceStatus`, as the retirement tests
do), the same native handle and an unchanged VMA allocation count after reuse, the compatibility and bucket rules for
Buffers and Images, trim, budget, reset, misuse errors, and a loop that counts native `vmaCreateBuffer` calls for 32
frames with and without the pool (VMA has no cumulative counter, so the calls are counted by a link-time wrap). Receipts
can only come from real submissions, so the evidence paths have no CPU-only test.

## Threading

A pool has no thread affinity and is **externally synchronized**, together with its leases (stated above; not tested for
concurrency). The pool's `acquire`, `release`, `collect`, `trim` and the statistics read and write its free and parked lists with no
lock. The only state shared *between* pools is the process-wide pool identity counter (`nextPoolId`, a `std::atomic`
incremented with `fetch_add`): two pools created on different threads get different identities, which is what makes a lease
reject another pool's `release`. `collect` reads receipts with `SubmissionReceipt::poll` on the calling thread
([gpu_submission](gpu_submission.md#threading)); a Buffer or Image destroyed by `trim` or by the pool's destructor is destroyed on the
calling thread. The `Allocator` it borrows follows [buffer](buffer.md#threading).
