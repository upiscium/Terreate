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
(`createWindowSurface` returns `wrong_thread` from another thread, [surface](surface.md#threading)).
The one place Platform runs application code is the diagnostic sink, called from GLFW's error callback on the thread that raised the
error: normally the Runtime thread, but the posting thread for an error inside `postEmptyEvent`. Platform serializes these calls
and `~Runtime` waits for one in progress (#519)
([sink](platform_runtime.md#threading-of-the-diagnostic-sink)).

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
- Immutable function-local `static const` objects (for example every component's `std::error_category`, one sRGB lookup table in the mip chain
  generator and one shared by the image resize and format conversion, the empty `RuntimeDescription` returned by `Runtime::requested()`) are immutable after their initialization, which C++ makes thread-safe.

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
| `terreate::DiagnosticSinkView` | `emit` | Delivery "occurs immediately on the calling thread"; the target must be non-throwing and outlive the view and every emission; no serialization or reordering. Terreate has two emit sites: the Graphics Debug Utils messenger callback, which runs on whichever thread Vulkan calls it from (any thread that issues Vulkan calls on the `Instance`, concurrently with itself; whether a layer or driver uses a thread of its own is **not established**), and the Platform GLFW error callback, which runs on the thread that raised the GLFW error (normally the Runtime thread, but the posting thread for an error raised inside `postEmptyEvent`) and is serialized by Platform (#519: one lock, so Platform never calls the sink concurrently with itself; the Graphics messenger is not covered by it). A target reached by both emit sites must be safe for concurrent calls or be reachable from one thread only. The Instance copies the view, so the target must outlive the `Instance` and every callback it delivers ([diagnostics](diagnostics.md#threads)). |
| `asset::ResourceResolverView` | the glTF decoder | Header: "Synchronous only"; "a ResolveSession never calls it concurrently"; an exception becomes `ResolveError::resolver_failed`. [cgltf Adapter](asset_gltf_cgltf.md): called synchronously, one at a time, on the calling thread. |
| `ImageDecoderView` (cgltf Adapter) | `decodeGltf` | Header: "synchronous view"; an exception becomes `GltfDecodeError::image_decoder_failed`. Called synchronously, one call at a time per `decodeGltf` call, on the thread that called `decodeGltf` ([cgltf Adapter](asset_gltf_cgltf.md#execution-authority-and-threading)). |
| `DracoDecoderView` | `decodeGltf` | Header: an exception becomes `GltfDecodeError::draco_decoder_failed`; the target must outlive the view and every call. Called exactly like the image decoder: synchronously, one call at a time, on the thread that called `decodeGltf`, never after it returns. |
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

## Threading statements per component

Each component page below has a "Threading" statement (or an "Execution authority and threading" section), and the
main types have the same statement in their header comment. They use one vocabulary:

- **No thread affinity** or **Runtime thread only**: which thread may call. Platform is the only component with an
  affinity (above); everything else may be called from any thread.
- **Externally synchronized**: the application serializes every call on the same object, moves, assignment and
  destruction included. It is not a thread-safety guarantee, and Terreate takes no lock to provide one.
- **Reads only** / "only read": the call writes nothing in Terreate (checked by reading the source). Two such calls on one
  object may overlap, but not with a writer, a move or the destruction of that object. Where the Vulkan specification
  (`vk.xml` of Vulkan-Headers 1.4.350, `externsync`) lists no externally synchronized parameter for the native call behind
  it, the page says so.
- **Not established; treat as externally synchronized**: the code or the specification text does not settle it; the page
  says why.

Nothing in Graphics, Asset or the Integrations is tested under concurrent use except the cases named under "Tests" below, so
"may overlap" always means "checked in the source", never "tested".

| Component | Statement |
| --- | --- |
| Core: `DiagnosticSinkView`, `Error`, `Result` | [diagnostics](diagnostics.md#threads), [errors](error-result.md#threading) |
| Graphics: Debug Utils messenger callback | [diagnostics](diagnostics.md#threads) |
| Graphics: Instance, PhysicalDevice, Device, Queue | [logical device](logical-device.md#threading-and-lifetime-operations), [physical device](physical-device.md#threading) |
| Graphics: Surface, Swapchain, acquire/present, SwapchainRetirementQueue | [surface](surface.md#threading), [presentation](presentation.md#swapchain-threading) |
| Graphics: Allocator, Buffer, Image, ImageView, Sampler | [buffer](buffer.md#threading), [allocator](allocator.md#threading), [image](image.md#threading) |
| Graphics: CommandPool, CommandBuffer | [command lifecycle](command_lifecycle.md#thread-use-and-host-synchronization) |
| Graphics: ShaderModule | [shader module](shader_module.md#threading) |
| Graphics: PipelineLayout, ComputePipeline, specialization, PipelineCache | [pipeline](pipeline.md#threading), [pipeline cache](pipeline_cache.md#threading) |
| Graphics: GraphicsPipeline | [graphics pipeline](graphics_pipeline.md#threading) |
| Graphics: pipeline command recorders | [pipeline commands](pipeline_commands.md#threading) |
| Graphics: RenderingScope and rendering recorders | [rendering commands](rendering_commands.md#threading) |
| Graphics: transfer recorders, barriers, blits | [transfer commands](transfer_commands.md#threading) |
| Graphics: DescriptorSetLayout, DescriptorPool, DescriptorSet, writes | [descriptor API](descriptor_api.md#threading) |
| Graphics: submit, Fence, Semaphore host waits, SubmissionReceipt | [submission](gpu_submission.md#threading), [completion](gpu_completion.md#threading) |
| Graphics: RetirementQueue | [retirement](gpu_retirement.md#threading) |
| Graphics: transient pools | [transient allocator](transient_allocator.md#threading) |
| Graphics: upload and readback batches | [upload](upload_batch.md#threading), [readback](readback_batch.md#threading) |
| Graphics: QueryPool, timestamps, memory statistics | [queries](queries.md#threading) |
| Graphics: DebugUtils names and labels | [debug utils](debug_utils.md#threading) |
| Graphics: reflection values and conversions | [shader reflection](shader_reflection.md#threading) |
| Graphics: configuration resolution | [configuration resolution](configuration-resolution.md#threading) |
| Platform: Runtime, Window, sink | [platform runtime](platform_runtime.md#thread-contract), [sink](platform_runtime.md#threading-of-the-diagnostic-sink) |
| Platform-Graphics Integration | [surface](surface.md#threading) |
| Asset (values, resolver, session) | [asset](asset.md#execution-authority-and-threading) |
| Geometry (values, pure functions) | [geometry](geometry.md#execution-authority-and-threading) |
| Ui (layout, pure function) | [ui](ui.md#ownership-execution-and-configuration) |
| Adapters: stb_image, cgltf, Draco, meshoptimizer, Basis Universal, SPIR-V reflection, shaderc | [stb](asset_image_stb.md#execution-authority-and-threading), [cgltf](asset_gltf_cgltf.md#execution-authority-and-threading), [Draco](asset_draco.md#execution-authority-and-threading), [meshopt](asset_meshopt.md#execution-authority-and-threading), [Basis](asset_basisu.md#ownership-threading-escape-hatch), [SPIR-V](spirv_reflection.md#ownership-threading-escape-hatch), [shaderc](graphics_shaderc.md#threads-and-ownership) |
| Asset-Graphics Integration | [asset-graphics](asset_graphics.md#threading) |

## Where an expected concurrent use is not supported

The pages above say each of these; this list is the short form for a reader who wants to know what not to do.

- **A diagnostic sink is not called on a thread you chose.** The Graphics messenger callback can run on any thread that
  calls Vulkan, concurrently; the Platform error callback runs on the posting thread for an error inside `postEmptyEvent` (Platform serializes its own deliveries, #519).
- **A `Queue` is not synchronized**, aliases included: `submit`, `submitFenced`, `presentImage`, queue labels and every
  `...Blocking` upload helper use the `VkQueue`. The blocking upload helpers are for single-threaded queue use and take no lock of
  their own: on a shared queue use the non-blocking `submit...Upload`, or pass the optional submit hook
  (`UploadSubmitHookView`, [asset_graphics](asset_graphics.md#threading)), which makes the one submit under your lock and releases
  it before the helper waits. Without a hook, hold your lock for the whole call, wait included.
- **A command pool and its command buffers are one domain**: recording into two buffers of one pool from two threads is not
  allowed; use a pool per recording thread. The same holds for a `DescriptorPool` (`allocate`, `free`, `reset`).
- **`RetirementQueue`, `SwapchainRetirementQueue` and the transient pools are not thread-safe**, their const observers
  included; `collect` destroys owners on the calling thread.
- **A `const Swapchain &` still names an object that a recreation changes**: `createSwapchain` / `recreateSwapchain` set the
  `retired` flag of the old Swapchain through the `const` reference. The flag is a `std::atomic<bool>` (#520), so reading
  `retired()` while a recreation runs is not a data race; Vulkan still requires the old swapchain *handle* to be externally
  synchronized, so serialize a recreation with every other use of that Swapchain (acquire, present, destruction).
- **`tryCopyCompletedReadbackBatch` and `Buffer::map` are exclusive** on their object although they look like observations.
- **Moving a `Device`** while receipts, completions or a retirement queue hold its address leaves a stale pointer.

## Not stated / gaps

What is still not established (each is also said on the page named):

- **Whether a layer or driver calls the Debug Utils messenger callback from a thread of its own**, and what the Vulkan
  specification promises about its thread. Terreate treats the callback as reachable from any thread
  ([diagnostics](diagnostics.md#threads)). The text of the specification was not checked for this.
- **The Vulkan loader's and drivers' own thread safety** when several `Instance`s or `Device`s are used at once. Terreate keeps
  no shared state between them, and calls loader entry points that Vulkan does not mark as externally synchronized, but the loader
  is not verified.
- **VMA's internal locking** (Allocator without the externally synchronized flag) is VMA's documented behavior, not tested
  here, and Terreate states the Allocator as externally synchronized regardless ([buffer](buffer.md#threading)).
- **Concurrent use of any Graphics, Asset or Integration component is not tested.** Concurrency is tested only where a page
  says so: basisu first use on eight threads, SPIR-V reflection with eight concurrent calls, `postEmptyEvent`. A ThreadSanitizer
  run for the statements marked "checked in the source" would be a separate follow-up.
- **Dependencies' own threads** (VMA, GLFW, Basis Universal, Draco, meshoptimizer, stb_image, cgltf, SPIRV-Tools) are not verified
  (see above). The Swapchain has no architecture page of its own; its statement is in
  [presentation](presentation.md#swapchain-threading) and the headers.
