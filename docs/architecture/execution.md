# Execution, threads and asynchronous work (#237)

This page states the module-wide execution policy: who runs code, who waits, and on which thread. It
describes what the code already does. Parts that are requirements for features that do not exist
yet are marked **Future requirement**. Where the repository does not state a thread rule, this page says
"not stated" instead of guessing; those gaps are listed at the end.

## The policy

- The application owns `main()`, the loop, scheduling, queue submission, synchronization and every
  decision about threads ([index](index.md), Invariants). Terreate is a library: it supplies
  mechanisms, and it has no application scheduler.
- Every call runs on the caller's thread and returns when its work is done, or reports "not yet" for an
  operation the caller asked to poll. Nothing continues after a call returns.
- Terreate starts no thread, timer, poller or queue of its own, and no call waits unless its name or an
  explicit timeout argument says so (there is no default wait).
- A component page states its execution authority and threading
  ([component template](../development/component-template.md), item 5).

## Modes

| Mode | Meaning | Real examples |
| --- | --- | --- |
| Synchronous | The call does all its work on the calling thread and returns the result. It may block, and then the name or a mandatory timeout says so. | `uploadImageBlocking`, `uploadMeshBlocking`, `uploadCompressedImageBlocking` (wait on a fence, `timeout_ns` has no default); `Fence::wait(timeout_ns)`; `SubmissionReceipt::wait(timeout_ns)`; `getQueryResults` with `wait == true`; `decodeGltf`, `decodeImage`, `decodeDracoMesh`, `decodeMeshoptBuffer`, `transcodeKtx2`, `reflectSpirv` (CPU, return when done); `Runtime::waitEvents()` |
| Polling | The application asks whether something finished. One call is one nonblocking observation, and "not yet" is a value, not an error. | `SubmissionReceipt::poll()` (`SubmissionCompletionState::pending`), `RetirementQueue::collect()` (a `CollectReport` with `pending`), the transient pools' `collect`, `Fence::wait(0)`, `AcquireDescription::timeout_ns = 0` (`not_ready`), `getQueryResults` with `wait == false` (`QueryAvailability::not_ready`), `Runtime::pollEvents()` |
| Non-blocking submit | The call starts GPU work and returns evidence, not a result. The GPU is the only concurrent actor. | `submit` / `submitFenced` return a `SubmissionReceipt`; `submitImageUpload` and `submitMeshUpload` "never wait" |
| Background | Work that runs on a thread Terreate or a dependency owns, independently of the caller's calls. | None exists today (below). |

The names carry the mode: a `...Blocking` suffix waits, a `submit...` never waits, `record...`
only records into the application's command buffer, `collect`/`poll` observe once.

### Platform

The Platform module is synchronous and thread-affine. GLFW requires its calls on the thread that
initialized it. `Runtime` remembers that thread, and `pollEvents`, `waitEvents`, `createWindow` and the
Window queries fail with `wrong_thread` on any other thread before calling GLFW; `postEmptyEvent`
is the one call allowed from any thread, and it wakes a `waitEvents`. The Runtime and its Windows are destroyed
on that thread ([platform runtime](platform_runtime.md)). The Platform-Graphics Integration inherits this rule
(`createWindowSurface` returns `wrong_thread` from another thread, [surface](surface.md)).

## No hidden worker threads

Checked with `grep -rn "std::thread\|std::async\|std::jthread" modules core adapters integrations`:
the code never creates a thread. The matches are not worker threads:

- `modules/platform/src/runtime_impl.hpp` and `runtime.cpp` hold a `std::thread::id` and compare
  `std::this_thread::get_id()` to enforce the Platform thread rule above.
- `std::atomic` is used for process-wide counters and flags: the Platform `runtime_alive` and
  `error_target` (GLFW's error callback is process-global), `next_window_id`, the Swapchain and
  transient pool identity counters, and the `abandoned` list of the blocking upload helpers (the
  deliberate leak after a timed-out wait, [ownership](ownership.md#not-covered-exceptions)).
- `thread_local` is used for the Platform error-delivery depth (`delivery_depth`) and the stb_image
  allocation budget (`live_bytes`, `budget`).
- `std::call_once` guards the one-time Basis Universal transcoder initialization.

These are synchronization and state, not execution. Honest limits of this check: it covers code in this
repository. Dependencies (the Vulkan loader and drivers, VMA, GLFW, Basis Universal, Draco, meshoptimizer,
stb_image, cgltf, SPIRV-Tools) may use threads of their own, and Terreate does not verify that they do not; the
Vulkan validation layer or a driver may call the debug messenger callback on a thread of theirs (see
[callbacks](#callbacks-and-thread-affinity)).

## Background execution: lifetime and shutdown

There is **no background execution** today. Therefore there is no stop, join or shutdown contract to
document for an existing component.

**Future requirement.** A feature that wants background execution (a loader thread, a streaming
pool, a network worker) is a new Issue, and its component page must define before it is merged:

1. **Owner.** An explicit, application-created, move-only object owns every thread and queue; no
   global pool and no thread started by a constructor the application did not call for it.
2. **Start and stop.** How it starts, how it is asked to stop, and how the application joins. Destruction
   must either join (and say that it blocks) or be a documented contract violation while work is running;
   it must never detach.
3. **Pending work.** What happens to queued and in-flight work at stop: completed, cancelled, or returned
   to the caller, and how the application observes which.
4. **Results.** How a result is handed back: polling in the application's thread is the default;
   anything else needs a reason.
5. **Callbacks.** On which thread each callback runs, and the rule that no callback runs after stop returns.
6. **Resources.** Who keeps the borrowed inputs alive until the work ends, in the vocabulary of
   [ownership](ownership.md), and how a GPU resource is retired ([retirement](gpu_retirement.md)).
7. **Errors.** Failure is a `Result`/`Error` value ([errors](error-result.md)); a worker never terminates the process.

## Callbacks and thread affinity

Every component page states, in its execution section:

- which thread may call each operation (any thread, or one named thread as in Platform);
- whether concurrent calls are allowed, or "externally synchronized by the application" (which means
  the application serializes calls on the same object; it is not a thread-safety guarantee);
- which callbacks exist, on which thread they run, whether they may throw, and how long the bound
  target must live.

The callable-taking APIs that exist are non-owning views of an application object, bound with
`bind(target)` (no allocation, no ownership):

| Type | Called | What the docs say |
| --- | --- | --- |
| `terreate::DiagnosticSinkView` | `emit` | Delivery "occurs immediately on the calling thread"; the target must be non-throwing and outlive the view and every emission; no serialization or reordering ([diagnostics](diagnostics.md)). The Instance copies the view into its Debug Utils callback state, so the target must outlive the `Instance` and every callback delivered by it; the thread of those callbacks is not stated (see gaps). |
| `asset::ResourceResolverView` | the glTF decoder | Header: "Synchronous only"; "a ResolveSession never calls it concurrently"; an exception becomes `ResolveError::resolver_failed`. [cgltf Adapter](asset_gltf_cgltf.md): called synchronously, one at a time, on the calling thread. |
| `ImageDecoderView` (cgltf Adapter) | `decodeGltf` | Header: "synchronous view"; an exception becomes `GltfDecodeError::image_decoder_failed`. The page's thread statement covers it together with the resolver (calling thread, one at a time). |
| `DracoDecoderView` | `decodeGltf` | Header: an exception becomes `GltfDecodeError::draco_decoder_failed`; the target must outlive the view and every call. The thread of the call is not stated for this view specifically: the page's "synchronously, on the calling thread" sentence names only the resolver and the image decoder. |
| `MeshoptDecoderView` | `decodeGltf` | As `DracoDecoderView` (`GltfDecodeError::meshopt_decoder_failed`). |
| `SurfaceCreator::create` / `SurfaceDestroyer` | `createSurface` / `Surface` destruction | `create` is called "once, synchronously"; the destroyer is called when the Surface is destroyed, so on the destroying thread; `user` must stay valid until then ([surface](surface.md)). |

## Application examples

**Graphics.** The application records into a `CommandBuffer`, calls `submitFenced`, keeps the
`SubmissionReceipt`, and later calls `poll()` or `collect()` from its own loop; it chooses when (if ever) to call
`Fence::wait`. No Graphics call spawns work. Pools and command buffers are used from one recording thread at a
time or serialized by the caller ([command lifecycle](command_lifecycle.md)). See
[retirement](gpu_retirement.md) and [transient pools](transient_allocator.md).

**Asset.** Decoding and mesh/image functions are pure functions of their arguments with no global state,
so independent inputs may be decoded concurrently on application threads; one mesh must not be modified while
another thread reads it ([asset](asset.md)). An application that fetches bytes asynchronously
resolves them ahead of time and hands the decoder a `MemoryResolver` holding the finished bytes.

**Platform.** The application calls `pollEvents` or `waitEvents` on the Runtime's thread in its own loop,
and may call `postEmptyEvent` from a worker thread to wake it.

**Audio and Network (future rules only).** These modules do not exist, so there is no example. Rules they
would have to follow: no callback thread owned by the library unless it follows the background requirements
above; real-time audio callbacks, if ever offered, are application-provided and documented as such; network
completion is polled or delivered into an application-owned queue, never a hidden thread.

## No custom job system until demonstrated need

Terreate does not provide a job system, thread pool or task graph. This is a decision, not an omission. It
follows from the Invariants (no application scheduler, no hidden execution control) and from the owner's
statement on #237 that a custom job system stays deferred until a demonstrated requirement appears.

What counts as demonstrated need: a concrete, reproducible case (an Issue with a benchmark or a program) in which
application-owned threading cannot meet a stated requirement without the library offering it, for example
a component whose work cannot be split by the caller, or one where the caller cannot supply the
synchronization. "It would be convenient" and "an engine would want it" do not count. A feature that meets the test
is designed through the background requirements above and an architecture review, not added to an existing component.

## Not stated / gaps

- **Debug messenger thread.** The Vulkan Debug Utils callback that feeds `DiagnosticSinkView` is invoked by the
  Vulkan implementation; which thread, and whether calls may be concurrent, is not stated in
  [diagnostics](diagnostics.md). Core's "calling thread" statement is about `emit` itself.
- **Synchronization not stated in any page** (the header may say more for some of them): Device and
  Instance and PhysicalDevice (what may be called concurrently), `Surface`, `Swapchain` lifecycle calls,
  `ShaderModule`, `PipelineLayout`, `RenderingScope`, pipeline-command recorders, `RetirementQueue` (its header
  says "caller-owned" but not "externally synchronized"), `Semaphore` host waits from several threads. Treat each as "not stated", not as "thread-safe" or "unsafe".
- **"Externally synchronized" is stated** for `CommandPool`/`CommandBuffer` ([command lifecycle](command_lifecycle.md)),
  `Buffer`/`Image` and mapped memory ([buffer](buffer.md), [image](image.md)), `Allocator` observations, `TransientBufferPool`
  and its leases (not tested for concurrency), `Fence`, the Swapchain/Queue in acquire and present, `Queue` for `submit`, and pipeline
  caches with the externally synchronized flag. Whether concurrent calls on distinct objects of one Device
  are safe is Vulkan's rule and is not restated per component.
- **Tests.** Concurrency is tested only where a page says so (basisu first use on eight threads, SPIR-V
  reflection with eight concurrent calls, `postEmptyEvent`); no Graphics component is tested under concurrent use.
- **Dependencies' own threads** are not verified (see above).
