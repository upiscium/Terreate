# Structured Diagnostics Contract

Terreate diagnostics are delivered as structured events to an
application-owned sink. Core owns the backend-neutral event shape and delivery
contract; category strings are supplied by each producer. Core does not own a
logger, worker, queue, or global sink.

## Core event and sink view

The public Core surface is `<terreate/core/diagnostics.hpp>`.
`terreate::DiagnosticEvent` is an ordinary owning value. It contains:

* a `DiagnosticSeverity`;
* `std::vector<std::string> categories`, containing producer-supplied,
  backend-neutral strings; Core does not prescribe their vocabulary or order;
* owned source, operation, message, and context strings;
* an optional owned `DiagnosticCode` containing a string name and `int64_t`
  value;
* owned `DiagnosticObject` values containing a backend-neutral string `id`, a
  backend-neutral type string, and a name.

No event field is a span, `string_view`, callback user-data pointer, or other
borrowed producer state. Events may therefore be copied, moved, and retained
after delivery:

```cpp
#include <terreate/core/diagnostics.hpp>

struct ApplicationDiagnostics {
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    retained = event; // The copy owns all text, objects, and categories.
  }

  terreate::DiagnosticEvent retained;
};

ApplicationDiagnostics application;
auto sink = terreate::DiagnosticSinkView::bind(application);
sink.emit(terreate::DiagnosticEvent{.message = "diagnostic"});
```

`DiagnosticSinkView` is a small, copyable, non-owning synchronous view made of
an opaque `void*` state and a non-throwing callback. Binding stores only the
address of the lvalue target; it performs no allocation and does not transfer
ownership. The target must outlive the view and every emission made through any
copy of it. Only a mutable, non-const object lvalue with a non-throwing event
call can be bound. A default-constructed view is a no-op and converts to
`false`; a bound view converts to `true`. Delivery runs immediately on the
calling thread through `emit`. Core does not catch exceptions, create a thread,
or serialize/reorder events. Reentrant emissions are immediate recursive calls;
the application target owns any depth or reentrancy limit it needs.

The sink callback must be non-throwing. Event construction and native
translation may allocate, but the sink view itself never allocates while being
bound, copied, or emitted.

## Threads

The code has exactly two places that call `emit` (checked with `grep -rn "emit(" modules adapters
integrations`): the Graphics Debug Utils messenger callback of an `Instance`, and the Platform GLFW error
callback of a `Runtime`. Terreate never calls `emit` for anything else, from no other thread, and starts no
thread to do it.

- **The view.** `DiagnosticSinkView` is two pointers with no shared state. `emit` takes no lock, queues
  nothing and orders nothing; two threads that emit through copies of one view run the target at the
  same time. Whether that is safe is a property of the target. The application either makes the target safe for
  concurrent calls or guarantees that one thread at a time can reach it (**externally synchronized**).
- **Graphics messenger callback.** Vulkan, not Terreate, chooses the thread. The callback is a `noexcept`
  function that builds an owning `DiagnosticEvent` on its own stack and calls `sink.emit` directly, on the thread
  that Vulkan calls it from, with no lock and no queue, and always returns `VK_FALSE`. In practice that is a thread
  that issues Vulkan calls on the `Instance` (including the `createInstance` call itself, which reports the
  messages of `vkCreateInstance` before the `Instance` exists), and when the application calls Vulkan from
  several threads, several callbacks can be inside the sink at once. **Not established:** whether a layer or a
  driver ever calls the callback from a thread of its own, and whether the Vulkan specification promises a
  particular thread (the text was not checked for this page). Treat the sink target as reachable from any thread.
- **What does not race.** The callback state (`CallbackState`, a copy of the view) is written once in
  `createInstance` and only read afterwards. In `Instance` the messenger is destroyed before that state, so
  destroying the `Instance` cannot leave a callback with a dangling state through Terreate's own order
  (a Vulkan implementation that delivers a message after `vkDestroyDebugUtilsMessengerEXT` returned would be a
  defect of that implementation, not something this code can observe). The sink target must still outlive
  the `Instance` ([Instance](logical-device.md#threading-and-lifetime-operations)).
- **Platform error callback.** GLFW calls its error callback on the thread that raised the error, and the
  Runtime forwards it, still on that thread, to the sink and then to the earlier callback. Every GLFW call
  Terreate checks is on the Runtime thread except `postEmptyEvent`, which any thread may call. So the sink
  normally runs on the Runtime thread, but an error raised by `postEmptyEvent` runs it on the posting thread
  (#519). The Runtime serializes these deliveries with one lock, so the Platform callback never runs the sink
  concurrently with itself; `~Runtime` waits for a delivery in progress
  ([Platform runtime](platform_runtime.md#threading-of-the-diagnostic-sink)). A re-entrant error on the same
  thread is bounded by a `thread_local` depth counter and does not retake the lock.
- **Exceptions.** The Graphics callback catches everything; the Platform callback catches `std::bad_alloc` from
  building the event (the only exception that code can raise), and the sink is `noexcept`. Neither lets an
  exception out to Vulkan or GLFW. An event that cannot be built is dropped.

## Relationship to fallible operations and diagnostics UI

`DiagnosticEvent` is an observational diagnostics value, not the failure
transport for a fallible operation. The `Error`/`Result` values defined by #349
remain the authoritative way to represent, inspect, return, and propagate
operation failure. An operation may produce a `DiagnosticEvent` for an
observation while also returning an `Error`, but the event does not replace,
encode, or implicitly accompany that `Error`/`Result` value.

The explicit `terreate::unwrap` semantics from #349 are unchanged. Successful
results are unwrapped as documented there; unwrapping a failure remains the
opt-in fail-fast operation that writes the Error to `stderr`, flushes `stderr`,
and terminates. Core does not automatically emit a `DiagnosticEvent` when an
`Error`/`Result` is constructed, returned, inspected, or unwrapped. Producers
must explicitly construct and emit any observational event they want to
deliver.

Issue #336's diagnostics UI may reuse `DiagnosticEvent` values that the
application retained from its sink. Core does not own event history, UI
presentation, or persistent storage: retention, replay, presentation, and
lifetime remain application responsibilities. The synchronous sink and its
ownership/lifetime contract above are unchanged.

## Graphics translation boundary

Graphics keeps its translation input private in `modules/graphics/src/`. The
#350 bridge is Vulkan-neutral: its input is a Vulkan-neutral representation of
the Debug Utils callback data after the #268 native adapter has translated ABI
values into private semantic values:
severity, a borrowed collection of semantic category values, message ID
name/number, message text, operation/context, and object
`object_handle`/type/name values. These input fields may borrow the native
callback's transient storage. The translator copies every field into an owning
Core event before synchronous sink delivery; no callback data view escapes the
translation call.

The private translator maps exactly the four semantic severity values to the
four Core severities. General, Validation, Performance, and Device Address
Binding category values are translated to `GENERAL`, `VALIDATION`,
`PERFORMANCE`, and `DEVICE_ADDRESS_BINDING` in that canonical order; input
order is ignored and duplicates are removed. Native object types
are supplied as stable backend-neutral strings. Each native `uint64_t`
`object_handle` becomes the owning Core `id` spelling `0x` followed by exactly
16 lowercase hexadecimal digits, including `0x0000000000000000` for zero.
Names, codes, messages, operation/context, and object identifiers are copied
without inventing missing context.
The native message-ID name/number tuple is always represented by `code`, even
when the name is empty and the number is zero.
Empty operation and context remain empty. Vulkan ABI values are converted by
the eventual #268 callback adapter; the semantic values, spellings, and
ordering here are Graphics implementation details, not Core API vocabulary.

Unknown semantic severity values return the explicit
`DiagnosticTranslationError::unknown_severity` result. Unknown category values
return `DiagnosticTranslationError::unknown_category`. Neither case is
downgraded to an error event or
silently discarded. The private severity and category representations reserve
semantic unknown sentinels for this rejection path; they are not Vulkan values.

The #268 native callback adapter recognizes the common General, Validation,
and Performance message-type bits and, when the selected Vulkan headers expose
it, the optional `VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT`
bit. It rejects a zero mask and any unknown bit before translation; it never
truncates unknown bits or fabricates a `GENERAL` category for an empty mask.
The public Graphics header and package compile probe do not require the
optional Device Address Binding declaration. A Vulkan-Hpp surface that lacks
that extension can still consume the public instance API; only that raw bit is
then treated as unknown by the native adapter.

No messenger or Instance is created or owned here. Actual Vulkan callback
wiring, `VkDebugUtils` types and constants, and `DebugMessenger`
creation/registration/lifetime belong to #268. Its callback adapter converts
Vulkan ABI values to private semantic values before connecting to this bridge;
Core remains free of Vulkan headers.

Vulkan object naming and queue/command-buffer debug labels are a separate
integration boundary, implemented by #340 in
[`debug_utils.md`](debug_utils.md). #350 only transports validation/debug
messages through its owning events and application sink contract; it does not
create or manage Vulkan object names or queue/command-buffer debug labels. Names
set through #340 reach events through the object names this translator already
copies; the labels in the callback data are not copied. The
#349 `Error`/`Result` failure transport remains independent and unchanged:
diagnostics are observational events, not implicit operation failures.

## Dependency and package boundary

Core's public diagnostics header depends only on the C++23 standard library. It
is installed with `Terreate::Core`, and the Core-only package smoke test uses
`DiagnosticEvent` and `DiagnosticSinkView` without Graphics or Vulkan.
Graphics' translation header is a private source implementation detail and is
not installed or exported as a public Graphics diagnostics API.

## Vulkan instance callback lifetime

The Graphics instance adapter accepts a `DiagnosticSinkView` at the explicit
native-apply boundary, `createInstance(plan, sink)`. The plan and its requested
configuration contain configuration only; they do not retain the borrowed
view. Plan observers are read-only borrowed references, so inspecting a plan
does not copy its snapshots, enabled collections, or decision lists.
`createInstance` consumes those views directly for native apply without
rerunning resolution or making temporary full-vector copies; it borrows the
plan only for that call and copies the effective configuration once into the
resulting `Instance` after native creation succeeds. Callers may release or
reuse their plan after the call returns. The `Instance` owns the native
instance, loader context, optional messenger, callback state, and retained
plan. Its `nativeHandle()` and `plan()` observers return borrowed values, so
callers must reacquire them after moving the `Instance` and must not use them
after its destruction.

The sink view is copied into callback state during apply, but the
application-owned sink target is not. That target must outlive the resulting
`Instance` and every Debug Utils callback delivered by it. Destroying an
`Instance` destroys its messenger before the callback state and loader context,
so no callback may observe a dead sink target through the adapter's own
teardown. The adapter copies Vulkan callback strings and object data into an
owning `DiagnosticEvent` before synchronous sink delivery, and its callback
always returns `VK_FALSE`; no Vulkan callback data or `pUserData` storage
escapes the callback.
