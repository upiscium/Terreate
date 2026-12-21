// #347: explicit GLFW Runtime and Window ownership.
//
// `null` mode runs on GLFW's null backend, which needs no display, so it runs
// everywhere. `native` mode uses the automatic backend and reports SKIP (never
// PASS) when no display is configured. The test uses only portable
// observations (results, liveWindowCount and the diagnostic sink); GLFW is
// called directly only to install a callback and to trigger errors through
// the native handle.
#include <terreate/platform/runtime.hpp>
#include <terreate/platform/window.hpp>

#if defined(TERREATE_TEST_WITH_GRAPHICS)
#include <terreate/graphics/instance.hpp>
#endif

#include <GLFW/glfw3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// Test seam of ~Runtime (#519), defined in modules/platform/src/runtime.cpp and
// declared in no header: called right before glfwTerminate.
namespace terreate::platform::detail {
extern void (*before_terminate_hook)() noexcept;
} // namespace terreate::platform::detail

namespace {
using namespace terreate::platform;
using Error = PlatformError;

const char *test_name = "platform.runtime";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

int blocked(const char *message) {
  std::fprintf(stderr, "%s: validation=BLOCKED: %s\n", test_name, message);
  std::fflush(stderr);
  return EXIT_FAILURE;
}

bool is(const terreate::Result<bool> &result, bool value) {
  return result.has_value() && *result == value;
}

template <typename T> bool hasError(const terreate::Result<T> &result, Error error) {
  return !result && result.error().code() == make_error_code(error);
}

std::size_t previous_callback_calls = 0;
std::string previous_description{};
// When set, the earlier callback causes another GLFW error each time it runs,
// which would recurse without the Runtime's nesting bound.
GLFWwindow *reentrant_window = nullptr;
void previousCallback(int /*code*/, const char *description) {
  ++previous_callback_calls;
  previous_description = description == nullptr ? std::string{} : std::string{description};
  if (reentrant_window != nullptr)
    (void)glfwGetInputMode(reentrant_window, 0);
}

struct EventRecorder {
  std::vector<terreate::DiagnosticEvent> events{};
  bool dropped = false;
  // When set, the sink itself causes another GLFW error for every event.
  GLFWwindow *reentrant_window = nullptr;
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    try {
      events.push_back(event);
    } catch (...) {
      dropped = true;
    }
    if (reentrant_window != nullptr)
      (void)glfwGetInputMode(reentrant_window, 0);
  }
};
// The application hands the Platform's extension list to the Graphics
// Instance request itself; Platform does not depend on Graphics. Prints
// "<test>: vulkan-instance=PASS" or "=SKIP reason=...".
void vulkanInstanceHandOff(const Runtime &runtime) {
  const auto supported = runtime.vulkanSupported();
  if (!check(supported.has_value(), "vulkanSupported on the Runtime thread"))
    return;
  const auto extensions = runtime.requiredInstanceExtensions();
  if (!extensions) {
    // GLFW names no surface extensions: no loader, or a backend without
    // surfaces (GLFW 3.4's null backend). The failure must be explicit.
    check(hasError(extensions, Error::vulkan_unavailable),
          "without surface extensions, the query fails with vulkan_unavailable");
    std::printf("%s: vulkan-instance=SKIP reason=GLFW names no surface extensions "
                "(loader found: %s)\n",
                test_name, *supported ? "yes" : "no");
    return;
  }
  if (!check(*supported && !extensions->empty() &&
                 std::ranges::find(*extensions, "VK_KHR_surface") != extensions->end(),
             "a surface extension list implies a loader and includes VK_KHR_surface"))
    return;
#if defined(TERREATE_TEST_WITH_GRAPHICS)
  const auto capabilities = terreate::graphics::queryInstanceCapabilities();
  if (!check(capabilities.has_value(), "Vulkan loader capability query"))
    return;
  terreate::graphics::InstanceDescription description;
  description.api_version = VK_API_VERSION_1_3;
  description.application_name = "terreate-platform-runtime";
  description.required_extensions = *extensions;
  const auto plan = terreate::graphics::resolveInstance(description, *capabilities);
  if (!check(plan.has_value(), "the Platform's extensions resolve as required extensions"))
    return;
  for (const auto &name : *extensions)
    check(std::ranges::find(plan->enabledExtensions(), name) != plan->enabledExtensions().end(),
          "every Platform extension is enabled in the effective plan");
  const auto instance = terreate::graphics::createInstance(*plan);
  if (!check(instance.has_value(), "Instance with the Platform's surface extensions"))
    return;
  std::printf("%s: vulkan-instance=PASS\n", test_name);
#else
  std::printf("%s: vulkan-instance=SKIP reason=Graphics not built\n", test_name);
#endif
}

int nullTest() {
  static_assert(!std::is_copy_constructible_v<Runtime> &&
                std::is_nothrow_move_constructible_v<Runtime>);
  // Assigning over a Runtime would terminate GLFW under its live Windows.
  static_assert(!std::is_move_assignable_v<Runtime>);
  static_assert(!std::is_copy_constructible_v<Window> &&
                std::is_nothrow_move_constructible_v<Window>);

  // A callback installed before the Runtime must keep working and come back.
  glfwSetErrorCallback(&previousCallback);
  EventRecorder recorder;
  auto runtime = createRuntime({.backend = PlatformBackend::null},
                               terreate::DiagnosticSinkView::bind(recorder));
  if (!runtime)
    return blocked("null-backend Runtime (GLFW 3.4)");
  check(runtime->valid() && runtime->backend() == PlatformBackend::null &&
            runtime->requested().backend == PlatformBackend::null &&
            runtime->liveWindowCount() == 0,
        "the Runtime reports the requested and effective null backend");
  {
    const auto caps = runtime->textInputCapabilities();
    check(caps && *caps == textInputCapabilities(PlatformBackend::null).value() &&
              !caps->committed_text && !caps->preedit && !caps->candidate_window_position,
          "Runtime::textInputCapabilities follows backend()");
  }
  check(hasError(createRuntime({.backend = PlatformBackend::null}), Error::already_initialized),
        "a second live Runtime is refused");

  vulkanInstanceHandOff(*runtime);

  // Invalid descriptions are rejected before GLFW is called: no window is
  // owned, and GLFW reports no error (it would for a zero size).
  const auto events_before_rejections = recorder.events.size();
  check(
      hasError(createWindow(*runtime, {.width = 0, .height = 10}), Error::invalid_description) &&
          hasError(createWindow(*runtime, {.width = 10, .height = 0}),
                   Error::invalid_description) &&
          hasError(createWindow(*runtime,
                                {.width = static_cast<std::uint32_t>(INT_MAX) + 1U, .height = 10}),
                   Error::invalid_description) &&
          hasError(createWindow(*runtime,
                                {.width = 10, .height = 10, .title = std::string{"bad\0title", 9}}),
                   Error::invalid_description),
      "zero, oversized and NUL-titled descriptions are rejected");
  check(runtime->liveWindowCount() == 0 && recorder.events.size() == events_before_rejections,
        "no window and no GLFW error for a rejected description");

  // Two windows on one Runtime.
  const WindowDescription first_description{.width = 640, .height = 480, .title = "first"};
  const WindowDescription second_description{
      .width = 320, .height = 200, .title = "second", .resizable = false};
  auto first = createWindow(*runtime, first_description);
  auto second = createWindow(*runtime, second_description);
  if (!first || !second)
    return blocked("two null-backend Windows");
  check(runtime->liveWindowCount() == 2, "two windows are created and counted");
  check(first->nativeHandle() != nullptr && second->nativeHandle() != nullptr &&
            first->nativeHandle() != second->nativeHandle() && first->correlatedWith(*runtime) &&
            second->correlatedWith(*runtime),
        "each Window has its own native handle and belongs to the Runtime");
  const auto first_size = first->size();
  const auto first_framebuffer = first->framebufferSize();
  const auto first_scale = first->contentScale();
  check(first_size && *first_size == WindowExtent{640, 480}, "window size is observed");
  check(first_framebuffer && first_framebuffer->width > 0 && first_framebuffer->height > 0,
        "framebuffer size is observed");
  check(first_scale && first_scale->x > 0.0F && first_scale->y > 0.0F, "content scale is observed");
  const auto *configuration = second->configuration();
  check(configuration != nullptr && configuration->requested == second_description &&
            configuration->effective.width == 320 && configuration->effective.height == 200 &&
            !configuration->effective.resizable && configuration->effective.title == "second",
        "requested and effective configuration are observable");

  // The close flag belongs to each window.
  check(is(first->shouldClose(), false) && first->setShouldClose(true).has_value() &&
            is(first->shouldClose(), true) && is(second->shouldClose(), false),
        "the close flag is set and read per window");

  // A GLFW error reaches the Runtime's sink as a PLATFORM event.
  const auto events_before = recorder.events.size();
  const auto previous_before = previous_callback_calls;
  (void)glfwGetInputMode(first->nativeHandle(), 0);
  if (check(!recorder.dropped && recorder.events.size() == events_before + 1,
            "one GLFW error event")) {
    const auto &event = recorder.events.back();
    check(event.severity == terreate::DiagnosticSeverity::error &&
              event.categories == std::vector<std::string>{"PLATFORM"} && event.source == "glfw" &&
              event.code && event.code->name == "GLFW_INVALID_ENUM" &&
              event.code->value == GLFW_INVALID_ENUM && !event.message.empty(),
          "the event carries severity, category, source, code and message");
  }
  check(previous_callback_calls == previous_before + 1,
        "the callback installed before the Runtime still receives the error");

  // Errors raised while delivering an error are bounded: the nested one
  // reaches the sink once and is not passed to the earlier callback again.
  const auto nested_events_before = recorder.events.size();
  const auto nested_previous_before = previous_callback_calls;
  reentrant_window = first->nativeHandle();
  (void)glfwGetInputMode(first->nativeHandle(), 0);
  reentrant_window = nullptr;
  check(recorder.events.size() == nested_events_before + 2 &&
            previous_callback_calls == nested_previous_before + 1,
        "a nested error reaches the sink once more and does not recurse");
  // The same bound holds when the sink is the one that fails again.
  const auto sink_events_before = recorder.events.size();
  const auto sink_previous_before = previous_callback_calls;
  recorder.reentrant_window = first->nativeHandle();
  (void)glfwGetInputMode(first->nativeHandle(), 0);
  recorder.reentrant_window = nullptr;
  check(recorder.events.size() == sink_events_before + 2 &&
            previous_callback_calls == sink_previous_before + 1,
        "an error raised by the sink is delivered once more and does not recurse");
  // The error the native call left behind does not leak into the next query.
  check(first->size().has_value(), "a later query is not failed by an earlier native error");

  // Every GLFW-calling operation from another thread fails before touching GLFW.
  bool other_thread_ok = false;
  std::thread other([&] {
    other_thread_ok = hasError(runtime->vulkanSupported(), Error::wrong_thread) &&
                      hasError(runtime->requiredInstanceExtensions(), Error::wrong_thread) &&
                      hasError(first->size(), Error::wrong_thread) &&
                      hasError(first->framebufferSize(), Error::wrong_thread) &&
                      hasError(first->contentScale(), Error::wrong_thread) &&
                      hasError(first->shouldClose(), Error::wrong_thread) &&
                      hasError(first->setShouldClose(false), Error::wrong_thread) &&
                      hasError(createWindow(*runtime, first_description), Error::wrong_thread);
  });
  other.join();
  check(other_thread_ok && runtime->liveWindowCount() == 2,
        "every GLFW-calling operation on another thread fails with wrong_thread");
  check(is(first->shouldClose(), true), "the rejected call from another thread changed nothing");

  // Moves keep ownership and the count.
  Window moved = std::move(*second);
  check(!second->valid() && second->nativeHandle() == nullptr &&
            hasError(second->size(), Error::invalid_window) && moved.valid() &&
            runtime->liveWindowCount() == 2,
        "a moved-from Window is invalid and the count is unchanged");
  Runtime moved_runtime = std::move(*runtime);
  check(!runtime->valid() && hasError(runtime->vulkanSupported(), Error::invalid_runtime) &&
            moved_runtime.valid() && first->correlatedWith(moved_runtime) &&
            moved_runtime.liveWindowCount() == 2 && first->size().has_value(),
        "a moved Runtime keeps its windows");
  {
    Window destroyed = std::move(moved);
  }
  check(moved_runtime.liveWindowCount() == 1, "destroying a Window updates the count");
  {
    Window destroyed = std::move(*first);
  }
  check(moved_runtime.liveWindowCount() == 0, "every Window is destroyed before the Runtime");
  {
    Runtime released = std::move(moved_runtime);
  }
  check(glfwSetErrorCallback(nullptr) == &previousCallback,
        "destroying the Runtime restores the earlier error callback");
  auto again = createRuntime({.backend = PlatformBackend::null});
  check(again.has_value(), "a new Runtime is allowed after the previous one is destroyed");

  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("platform.runtime: null-backend=PASS");
  return EXIT_SUCCESS;
}

// Sink serialization and destruction against an in-flight callback (#519).
// Errors are raised deterministically by a native call that GLFW rejects with
// GLFW_INVALID_ENUM and that needs no window (glfwGetKeyName with a key out of
// range). GLFW reports it through the error callback on the calling thread,
// whatever the thread: the path postEmptyEvent takes when GLFW fails inside
// it. A real postEmptyEvent failure cannot be forced on the null backend, so
// these threads call the native function instead. The test's main thread is
// the Runtime thread.
void raiseGlfwError() { (void)glfwGetKeyName(GLFW_KEY_LAST + 1, 0); }

struct BlockingSink {
  std::mutex mutex{};
  std::condition_variable changed{};
  int active = 0;
  int max_active = 0;
  int entered = 0;
  int finished = 0;
  bool release_first = false;
  std::string first_message{};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    std::unique_lock lock{mutex};
    ++entered;
    ++active;
    max_active = std::max(max_active, active);
    if (entered == 1)
      first_message = event.message;
    changed.notify_all();
    if (entered == 1)
      changed.wait(lock, [this] { return release_first; });
    --active;
    ++finished;
    changed.notify_all();
  }
  void release() {
    {
      std::lock_guard lock{mutex};
      release_first = true;
    }
    changed.notify_all();
  }
  void reset() {
    std::lock_guard lock{mutex};
    active = max_active = entered = finished = 0;
    release_first = false;
  }
};

bool waitFor(BlockingSink &sink, auto predicate) {
  std::unique_lock lock{sink.mutex};
  return sink.changed.wait_for(lock, std::chrono::seconds(10), [&] { return predicate(sink); });
}

namespace {
struct TerminateObservation {
  BlockingSink *sink = nullptr;
  bool called = false;
  int finished_deliveries = -1;
  std::size_t previous_calls = 0;
  bool earlier_callback_restored = false;
};
TerminateObservation terminate_observation;

void observeBeforeTerminate() noexcept {
  auto &o = terminate_observation;
  o.called = true;
  {
    std::lock_guard lock{o.sink->mutex};
    o.finished_deliveries = o.sink->finished;
  }
  o.previous_calls = previous_callback_calls;
  // Swapping in the earlier callback again returns what is installed now.
  o.earlier_callback_restored = glfwSetErrorCallback(&previousCallback) == &previousCallback;
}
} // namespace

int serializationTest() {
  test_name = "platform.runtime";
  previous_callback_calls = 0;
  previous_description.clear();
  glfwSetErrorCallback(&previousCallback);
  BlockingSink sink;
  auto runtime =
      createRuntime({.backend = PlatformBackend::null}, terreate::DiagnosticSinkView::bind(sink));
  if (!runtime)
    return blocked("null-backend Runtime for the serialization test");

  // 1. A worker thread is inside the sink; the Runtime thread (this one) raises
  // an error too and must wait for the worker instead of running the sink as
  // well. A helper releases the worker after a bounded wait and records what it
  // saw meanwhile; without the lock the second delivery is already inside.
  std::thread worker(raiseGlfwError);
  if (!check(waitFor(sink, [](auto &s) { return s.entered == 1; }), "the worker reached the sink"))
    return EXIT_FAILURE;
  std::atomic<bool> overlapped{false};
  std::atomic<bool> about_to_raise{false};
  std::thread helper([&] {
    // The wait is only a bound: the check is that the second delivery has not
    // entered the sink while the first is held.
    while (!about_to_raise)
      std::this_thread::yield();
    std::unique_lock lock{sink.mutex};
    overlapped = sink.changed.wait_for(lock, std::chrono::milliseconds(200),
                                       [&] { return sink.entered > 1; });
    lock.unlock();
    sink.release();
  });
  about_to_raise = true;
  raiseGlfwError();
  helper.join();
  worker.join();
  check(!overlapped && sink.entered == 2 && sink.finished == 2 && sink.max_active == 1,
        "a second error waits while the sink runs on another thread and never overlaps it");

  // 2. Destruction waits for a delivery in progress on another thread, and the
  // earlier callback that runs at the end of that delivery still gets a valid
  // description although the Runtime (and GLFW) is gone by then.
  sink.reset();
  previous_callback_calls = 0;
  previous_description.clear();
  std::thread blocked_thread(raiseGlfwError);
  if (!check(waitFor(sink, [](auto &s) { return s.entered == 1; }), "the callback is in flight"))
    return EXIT_FAILURE;
  std::atomic<bool> destroy_returned{false};
  std::atomic<bool> returned_early{false};
  std::thread releaser([&] {
    // Bounded: the destructor must still be blocked when this fires.
    for (int i = 0; i < 200; ++i) {
      if (destroy_returned) {
        returned_early = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    sink.release();
  });
  terminate_observation = {};
  terminate_observation.sink = &sink;
  terreate::platform::detail::before_terminate_hook = &observeBeforeTerminate;
  {
    Runtime destroyed = std::move(*runtime);
  }
  terreate::platform::detail::before_terminate_hook = nullptr;
  destroy_returned = true;
  // The order inside ~Runtime: by the time glfwTerminate is about to run, the
  // delivery on the other thread has finished (sink and earlier callback) and
  // the earlier callback is back. With the old order (terminate first) the
  // delivery is still blocked at that point.
  check(terminate_observation.called && terminate_observation.finished_deliveries == 1 &&
            terminate_observation.previous_calls == 1 &&
            terminate_observation.earlier_callback_restored,
        "before glfwTerminate the in-flight delivery has finished and the earlier callback is "
        "restored");
  {
    std::lock_guard lock{sink.mutex};
    check(!returned_early && sink.finished == 1,
          "the destructor waited for the callback in flight");
    check(previous_callback_calls == 1 && !sink.first_message.empty() &&
              previous_description == sink.first_message,
          "the earlier callback ran before the destructor returned, and the earlier callback ran "
          "before it returned");
  }
  releaser.join();
  blocked_thread.join();
  check(glfwSetErrorCallback(nullptr) == &previousCallback,
        "the earlier callback is restored after destruction");

  // 3. The sink destroys the Runtime on its own thread: no self-deadlock, and
  // the rest of that delivery uses no freed state: the earlier callback still
  // receives the description the sink saw although the Runtime and GLFW are gone (only weakly
  // checked: stale storage may still hold the text; a sanitizer build is what catches a missing
  // copy).
  {
    std::optional<Runtime> owner;
    struct Destroyer {
      std::optional<Runtime> *runtime;
      int calls = 0;
      std::string message{};
      void operator()(const terreate::DiagnosticEvent &event) noexcept {
        ++calls;
        message = event.message;
        runtime->reset();
      }
    } destroyer{&owner};
    previous_callback_calls = 0;
    previous_description.clear();
    glfwSetErrorCallback(&previousCallback);
    auto created = createRuntime({.backend = PlatformBackend::null},
                                 terreate::DiagnosticSinkView::bind(destroyer));
    if (!created)
      return blocked("Runtime for the in-sink destruction case");
    owner.emplace(std::move(*created));
    raiseGlfwError();
    check(destroyer.calls == 1 && !owner.has_value() && previous_callback_calls == 1 &&
              !destroyer.message.empty() && previous_description == destroyer.message,
          "a sink may destroy the Runtime on its thread; the earlier callback still runs with an "
          "intact description");
    check(glfwSetErrorCallback(nullptr) == &previousCallback,
          "the earlier callback is restored after in-sink destruction");
  }
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("platform.runtime: sink-serialization=PASS");
  return EXIT_SUCCESS;
}

int nativeTest() {
  const char *display = std::getenv("DISPLAY");
  const char *wayland = std::getenv("WAYLAND_DISPLAY");
  const bool has_display =
      (display != nullptr && *display != '\0') || (wayland != nullptr && *wayland != '\0');
#if defined(_WIN32) || defined(__APPLE__)
  const bool needs_display_variable = false;
#else
  const bool needs_display_variable = true;
#endif
  if (needs_display_variable && !has_display) {
    std::puts("platform.native_window: native-window=SKIP reason=no DISPLAY or WAYLAND_DISPLAY");
    return EXIT_SUCCESS;
  }
  // With a display configured, a failure here is a real failure.
  auto runtime = createRuntime();
  if (!runtime)
    return blocked("automatic-backend Runtime with a configured display");
  check(runtime->backend() != PlatformBackend::null &&
            runtime->backend() != PlatformBackend::automatic,
        "the automatic request resolves to a real backend");
  auto window =
      createWindow(*runtime, {.width = 320, .height = 240, .title = "terreate", .visible = false});
  if (!window)
    return blocked("native Window");
  vulkanInstanceHandOff(*runtime);
  const auto size = window->size();
  const auto framebuffer = window->framebufferSize();
  const auto scale = window->contentScale();
  check(size && size->width > 0 && size->height > 0 && framebuffer && framebuffer->width > 0 &&
            framebuffer->height > 0 && scale && scale->x > 0.0F,
        "native window size, framebuffer size and content scale are observed");
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("platform.native_window: native-window=PASS");
  return EXIT_SUCCESS;
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 2)
    return blocked("specify null or native mode");
  const std::string_view mode{argv[1]};
  if (mode == "null") {
    if (const int result = nullTest(); result != EXIT_SUCCESS)
      return result;
    return serializationTest();
  }
  if (mode == "native") {
    test_name = "platform.native_window";
    return nativeTest();
  }
  return blocked("unknown mode");
}
