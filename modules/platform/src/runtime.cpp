#include <terreate/platform/runtime.hpp>

#include "runtime_impl.hpp"

#include <GLFW/glfw3.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <new>
#include <string>
#include <utility>

namespace terreate::platform {
namespace {
class PlatformErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.platform"; }
  std::string message(int value) const override {
    switch (static_cast<PlatformError>(value)) {
    case PlatformError::invalid_runtime:
      return "invalid Runtime";
    case PlatformError::already_initialized:
      return "a Runtime is already alive in this process";
    case PlatformError::backend_unavailable:
      return "the requested window-system backend is not available";
    case PlatformError::init_failed:
      return "GLFW initialization failed";
    case PlatformError::wrong_thread:
      return "called on a thread other than the Runtime's thread";
    case PlatformError::vulkan_unavailable:
      return "GLFW cannot provide Vulkan window surfaces";
    case PlatformError::invalid_description:
      return "invalid window description";
    case PlatformError::invalid_window:
      return "invalid Window";
    case PlatformError::native_failure:
      return "GLFW call failed";
    case PlatformError::allocation_failed:
      return "allocation failed";
    case PlatformError::invalid_argument:
      return "invalid argument";
    }
    return "unknown platform error";
  }
};

const char *glfwErrorName(int code) noexcept {
  switch (code) {
  case GLFW_NOT_INITIALIZED:
    return "GLFW_NOT_INITIALIZED";
  case GLFW_NO_CURRENT_CONTEXT:
    return "GLFW_NO_CURRENT_CONTEXT";
  case GLFW_INVALID_ENUM:
    return "GLFW_INVALID_ENUM";
  case GLFW_INVALID_VALUE:
    return "GLFW_INVALID_VALUE";
  case GLFW_OUT_OF_MEMORY:
    return "GLFW_OUT_OF_MEMORY";
  case GLFW_API_UNAVAILABLE:
    return "GLFW_API_UNAVAILABLE";
  case GLFW_VERSION_UNAVAILABLE:
    return "GLFW_VERSION_UNAVAILABLE";
  case GLFW_PLATFORM_ERROR:
    return "GLFW_PLATFORM_ERROR";
  case GLFW_FORMAT_UNAVAILABLE:
    return "GLFW_FORMAT_UNAVAILABLE";
  case GLFW_NO_WINDOW_CONTEXT:
    return "GLFW_NO_WINDOW_CONTEXT";
  case GLFW_CURSOR_UNAVAILABLE:
    return "GLFW_CURSOR_UNAVAILABLE";
  case GLFW_FEATURE_UNAVAILABLE:
    return "GLFW_FEATURE_UNAVAILABLE";
  case GLFW_FEATURE_UNIMPLEMENTED:
    return "GLFW_FEATURE_UNIMPLEMENTED";
  case GLFW_PLATFORM_UNAVAILABLE:
    return "GLFW_PLATFORM_UNAVAILABLE";
  default:
    return "GLFW_UNKNOWN_ERROR";
  }
}

class GlfwErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "glfw"; }
  std::string message(int value) const override { return glfwErrorName(value); }
};

// GLFW's initialization and error callback are process-global. These mirror
// that: at most one live Runtime, and the error callback forwards to it.
std::atomic<bool> runtime_alive{false};

// The error callback's target, and the one lock that serializes everything
// that uses it (#519). `delivery_lock` is held while the sink and the earlier
// GLFW callback run, so (1) application code reached from the error callback
// is never called concurrently, whichever thread raised the error, and (2) the
// destructor, which takes the same lock to clear `error_target`, waits for an
// error that is being delivered and no later callback sees a dead Runtime.
std::mutex delivery_lock;
const Runtime::Impl *error_target = nullptr; // guarded by delivery_lock

// How deep this thread is inside error delivery (it then holds delivery_lock).
// The sink or the earlier callback may call GLFW and fail again; without a
// bound that would recurse.
thread_local int delivery_depth = 0;

// Takes delivery_lock unless this thread already holds it (it is inside the
// sink or the earlier callback), so Platform calls made from there cannot
// deadlock on themselves.
class StateLock {
public:
  StateLock() : owns_(delivery_depth == 0) {
    if (owns_)
      delivery_lock.lock();
  }
  ~StateLock() {
    if (owns_)
      delivery_lock.unlock();
  }
  StateLock(const StateLock &) = delete;
  StateLock &operator=(const StateLock &) = delete;

private:
  bool owns_;
};

void emitError(const terreate::DiagnosticSinkView &sink, int code,
               const char *description) noexcept {
  if (!sink)
    return;
  try {
    terreate::DiagnosticEvent event;
    event.severity = terreate::DiagnosticSeverity::error;
    event.categories = {"PLATFORM"};
    event.source = "glfw";
    event.code = terreate::DiagnosticCode{glfwErrorName(code), code};
    event.message = description == nullptr ? std::string{} : std::string{description};
    sink.emit(event);
  } catch (const std::bad_alloc &) {
    // An event that cannot be built is dropped; the failing call still
    // returns its own Error. A callback must never throw into GLFW.
    return;
  }
}

// A copy of GLFW's description in `owned`, or a fixed message when the copy cannot
// be allocated.
const char *copyDescription(std::string &owned, const char *description) noexcept {
  try {
    owned = description == nullptr ? std::string{} : std::string{description};
    return owned.c_str();
  } catch (const std::bad_alloc &) {
    return "GLFW error description unavailable (out of memory)";
  }
}

void forwardError(int code, const char *description) noexcept {
  // An error raised while delivering an error reaches the sink once more but
  // is not passed on again; anything nested deeper is dropped. A nested error
  // is on the thread that already holds delivery_lock.
  if (delivery_depth >= 2)
    return;
  const bool nested = delivery_depth == 1;
  StateLock lock;
  const auto *target = error_target;
  if (target == nullptr)
    return;
  // Copy what is needed after the sink returns: the sink may destroy the
  // Runtime (on this thread, which is allowed), which frees *target and runs
  // glfwTerminate, which frees the storage `description` points into. The
  // copy cannot fail the noexcept callback: when it cannot be allocated the
  // earlier callback and the sink get a fixed message instead.
  const auto sink = target->sink;
  const auto previous = target->previous_error_callback;
  std::string owned;
  const char *text = copyDescription(owned, description);
  ++delivery_depth;
  emitError(sink, code, text);
  // Keep a callback the application or another GLFW user installed working.
  if (!nested && previous != nullptr)
    previous(code, text);
  --delivery_depth;
}

int toGlfw(PlatformBackend backend) noexcept {
  switch (backend) {
  case PlatformBackend::automatic:
    return GLFW_ANY_PLATFORM;
  case PlatformBackend::x11:
    return GLFW_PLATFORM_X11;
  case PlatformBackend::wayland:
    return GLFW_PLATFORM_WAYLAND;
  case PlatformBackend::win32:
    return GLFW_PLATFORM_WIN32;
  case PlatformBackend::cocoa:
    return GLFW_PLATFORM_COCOA;
  case PlatformBackend::null:
    return GLFW_PLATFORM_NULL;
  }
  return -1;
}

PlatformBackend fromGlfw(int platform) noexcept {
  switch (platform) {
  case GLFW_PLATFORM_X11:
    return PlatformBackend::x11;
  case GLFW_PLATFORM_WAYLAND:
    return PlatformBackend::wayland;
  case GLFW_PLATFORM_WIN32:
    return PlatformBackend::win32;
  case GLFW_PLATFORM_COCOA:
    return PlatformBackend::cocoa;
  case GLFW_PLATFORM_NULL:
  default:
    return PlatformBackend::null;
  }
}

terreate::Result<Runtime> failure(terreate::Error error) {
  return std::unexpected(std::move(error));
}
} // namespace

const std::error_category &platform_error_category() noexcept {
  static const PlatformErrorCategory category;
  return category;
}
std::error_code make_error_code(PlatformError error) noexcept {
  return {static_cast<int>(error), platform_error_category()};
}
const std::error_category &glfw_error_category() noexcept {
  static const GlfwErrorCategory category;
  return category;
}

namespace detail {

// Test seam (#519), not part of the public API and not declared in any header:
// the Platform test declares it itself. Called by ~Runtime right before
// glfwTerminate, so a test can observe what has already happened by then.
// Null in every application.
void (*before_terminate_hook)() noexcept = nullptr;
terreate::Error platformError(PlatformError error, const char *operation, const char *detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail == nullptr ? "" : detail};
  } catch (const std::bad_alloc &) {
    // Code-only Error construction does not allocate while handling exhaustion.
    return terreate::Error{make_error_code(error)};
  }
}

terreate::Error takeGlfwError(PlatformError fallback, const char *operation) {
  const char *description = nullptr;
  const int code = glfwGetError(&description);
  if (code == GLFW_NO_ERROR)
    return platformError(fallback, operation, "GLFW reported no error");
  return glfwError(code, operation, description);
}

terreate::Error glfwError(int code, const char *operation, const char *description) {
  try {
    return terreate::Error{std::error_code{code, glfw_error_category()}, operation,
                           description == nullptr ? "" : description};
  } catch (const std::bad_alloc &) {
    return terreate::Error{std::error_code{code, glfw_error_category()}};
  }
}

terreate::Result<void> checkThread(const Runtime::Impl *runtime, const char *operation) {
  if (runtime == nullptr)
    return std::unexpected(platformError(PlatformError::invalid_runtime, operation, nullptr));
  if (std::this_thread::get_id() != runtime->thread)
    return std::unexpected(platformError(PlatformError::wrong_thread, operation,
                                         "GLFW requires the thread that created the Runtime"));
  return {};
}
} // namespace detail

auto createRuntime(const RuntimeDescription &description, terreate::DiagnosticSinkView sink)
    -> terreate::Result<Runtime> {
  constexpr auto operation = "createRuntime";
  const int platform = toGlfw(description.backend);
  if (platform < 0)
    return failure(detail::platformError(PlatformError::invalid_description, operation,
                                         "unknown PlatformBackend value"));
  if (runtime_alive.exchange(true, std::memory_order_acq_rel))
    return failure(detail::platformError(PlatformError::already_initialized, operation,
                                         "GLFW state is per process"));
  // Release the process slot on every failure below.
  struct Slot {
    bool keep = false;
    ~Slot() {
      if (!keep)
        runtime_alive.store(false, std::memory_order_release);
    }
  } slot;

  std::unique_ptr<Runtime::Impl> impl;
  try {
    impl = std::make_unique<Runtime::Impl>();
  } catch (const std::bad_alloc &) {
    return failure(terreate::Error{make_error_code(PlatformError::allocation_failed)});
  }
  if (description.backend != PlatformBackend::automatic &&
      glfwPlatformSupported(platform) != GLFW_TRUE)
    return failure(detail::platformError(PlatformError::backend_unavailable, operation,
                                         "GLFW was built without this backend"));

  impl->requested = description;
  impl->sink = sink;
  impl->thread = std::this_thread::get_id();
  {
    StateLock lock;
    error_target = impl.get();
    impl->previous_error_callback = glfwSetErrorCallback(&forwardError);
  }
  glfwInitHint(GLFW_PLATFORM, platform);
  const bool initialized = glfwInit() == GLFW_TRUE;
  // Init hints are process-global too. GLFW has no getter for them, so an
  // earlier value cannot be restored; reset to GLFW's default instead.
  glfwInitHint(GLFW_PLATFORM, GLFW_ANY_PLATFORM);
  if (!initialized) {
    auto error = detail::takeGlfwError(PlatformError::init_failed, operation);
    {
      StateLock lock;
      glfwSetErrorCallback(impl->previous_error_callback);
      error_target = nullptr;
    }
    return failure(std::move(error));
  }
  impl->backend = fromGlfw(glfwGetPlatform());
#ifdef TERREATE_PLATFORM_WAYLAND_TEXT_INPUT
  // Inactive without the compositor's zwp_text_input_manager_v3 (or libwayland-client);
  // input then works as without it, and no error is reported.
  if (impl->backend == PlatformBackend::wayland)
    impl->wayland_text_input = WaylandTextInput::create(impl.get());
#endif
  slot.keep = true;
  return Runtime{std::move(impl)};
}

Runtime::Runtime(std::unique_ptr<Impl> implementation) noexcept
    : implementation_(std::move(implementation)) {}

Runtime::Runtime(Runtime &&other) noexcept = default;

Runtime::~Runtime() {
  if (implementation_ == nullptr)
    return;
  {
    // First stop Terreate's error forwarding, and only then tear GLFW down.
    // Taking the lock waits for an error that another thread is delivering
    // right now (sink and earlier callback included), and a callback that
    // starts afterwards finds no target. When this thread is itself inside the
    // sink it already holds the lock and does not wait; the callback in
    // progress uses copies, not the Runtime. Errors raised by glfwTerminate
    // itself go to the restored earlier callback only, not to the sink.
    StateLock lock;
    error_target = nullptr;
    glfwSetErrorCallback(implementation_->previous_error_callback);
  }
  if (const auto hook = detail::before_terminate_hook; hook != nullptr)
    hook();
#ifdef TERREATE_PLATFORM_WAYLAND_TEXT_INPUT
  implementation_->wayland_text_input.reset();
#endif
  glfwTerminate();
  runtime_alive.store(false, std::memory_order_release);
}

const RuntimeDescription &Runtime::requested() const noexcept {
  static const RuntimeDescription none{};
  return implementation_ == nullptr ? none : implementation_->requested;
}

PlatformBackend Runtime::backend() const noexcept {
  return implementation_ == nullptr ? PlatformBackend::automatic : implementation_->backend;
}

auto textInputCapabilities(PlatformBackend backend) noexcept
    -> terreate::Result<TextInputCapabilities> {
  switch (backend) {
  case PlatformBackend::x11:
  case PlatformBackend::wayland:
  case PlatformBackend::win32:
  case PlatformBackend::cocoa:
    return TextInputCapabilities{true, false, false};
  case PlatformBackend::null:
    return TextInputCapabilities{false, false, false};
  case PlatformBackend::automatic:
    break;
  }
  return std::unexpected(
      detail::platformError(PlatformError::invalid_argument, "textInputCapabilities",
                            "automatic names no backend; use the backend of a Runtime"));
}

auto Runtime::textInputCapabilities() const -> terreate::Result<TextInputCapabilities> {
  return terreate::platform::textInputCapabilities(backend());
}

std::size_t Runtime::liveWindowCount() const noexcept {
  return implementation_ == nullptr ? 0 : implementation_->live_windows;
}

auto Runtime::vulkanSupported() const -> terreate::Result<bool> {
  if (auto checked = detail::checkThread(implementation_.get(), "vulkanSupported"); !checked)
    return std::unexpected(std::move(checked.error()));
  return glfwVulkanSupported() == GLFW_TRUE;
}

auto Runtime::requiredInstanceExtensions() const -> terreate::Result<std::vector<std::string>> {
  constexpr auto operation = "requiredInstanceExtensions";
  if (auto checked = detail::checkThread(implementation_.get(), operation); !checked)
    return std::unexpected(std::move(checked.error()));
  std::uint32_t count = 0;
  const char **names = glfwGetRequiredInstanceExtensions(&count);
  if (names == nullptr) {
    const char *description = nullptr;
    glfwGetError(&description);
    return std::unexpected(
        detail::platformError(PlatformError::vulkan_unavailable, operation, description));
  }
  try {
    std::vector<std::string> extensions;
    extensions.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index)
      extensions.emplace_back(names[index]);
    return extensions;
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(PlatformError::allocation_failed)});
  }
}

namespace {
// Run one GLFW event call and hand over everything stored since the previous
// one. On a GLFW error the stored events stay for the next call.
template <typename Call>
terreate::Result<EventBatch> processEvents(Runtime::Impl *runtime, const char *operation,
                                           Call call) {
  if (auto checked = detail::checkThread(runtime, operation); !checked)
    return std::unexpected(std::move(checked.error()));
  // Drop an error left by an earlier call; it already reached the sink.
  glfwGetError(nullptr);
  call();
  const char *description = nullptr;
  if (const int code = glfwGetError(&description); code != GLFW_NO_ERROR)
    return std::unexpected(detail::glfwError(code, operation, description));
  EventBatch batch;
  // Moving the vector hands over its storage without allocating.
  batch.events = std::move(runtime->pending_events);
  runtime->pending_events.clear();
  batch.dropped = std::exchange(runtime->dropped_events, 0);
  return batch;
}
} // namespace

auto Runtime::pollEvents() const -> terreate::Result<EventBatch> {
  return processEvents(implementation_.get(), "pollEvents", [] { glfwPollEvents(); });
}

auto Runtime::waitEvents() const -> terreate::Result<EventBatch> {
  return processEvents(implementation_.get(), "waitEvents", [] { glfwWaitEvents(); });
}

auto Runtime::waitEvents(std::chrono::duration<double> timeout) const
    -> terreate::Result<EventBatch> {
  constexpr auto operation = "waitEvents";
  const double seconds = timeout.count();
  if (!std::isfinite(seconds) || seconds <= 0.0)
    return std::unexpected(detail::platformError(PlatformError::invalid_argument, operation,
                                                 "timeout must be positive and finite"));
  return processEvents(implementation_.get(), operation,
                       [seconds] { glfwWaitEventsTimeout(seconds); });
}

auto Runtime::postEmptyEvent() const -> terreate::Result<void> {
  constexpr auto operation = "postEmptyEvent";
  if (implementation_ == nullptr)
    return std::unexpected(
        detail::platformError(PlatformError::invalid_runtime, operation, nullptr));
  // GLFW keeps errors per thread, so this check sees only this call's error.
  glfwGetError(nullptr);
  glfwPostEmptyEvent();
  const char *description = nullptr;
  if (const int code = glfwGetError(&description); code != GLFW_NO_ERROR)
    return std::unexpected(detail::glfwError(code, operation, description));
  return {};
}

} // namespace terreate::platform
