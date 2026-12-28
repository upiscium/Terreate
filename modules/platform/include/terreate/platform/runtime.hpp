#ifndef TERREATE_PLATFORM_RUNTIME_HPP
#define TERREATE_PLATFORM_RUNTIME_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <terreate/core/diagnostics.hpp>
#include <terreate/core/result.hpp>
#include <terreate/platform/events.hpp>

namespace terreate::platform {

class Window;
struct WindowDescription;

enum class PlatformError : std::uint8_t {
  invalid_runtime = 1,
  already_initialized,
  backend_unavailable,
  init_failed,
  wrong_thread,
  vulkan_unavailable,
  invalid_description,
  invalid_window,
  native_failure,
  allocation_failed,
  // Appended in #348; existing values are unchanged.
  invalid_argument,
};

[[nodiscard]] const std::error_category &platform_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(PlatformError error) noexcept;

/// The category of native GLFW error codes (GLFW_PLATFORM_UNAVAILABLE, ...).
/// When a GLFW call fails and GLFW reported an error, the returned Error
/// carries that native code in this category and GLFW's description as its
/// detail. init_failed and native_failure are used only when GLFW reported
/// nothing.
[[nodiscard]] const std::error_category &glfw_error_category() noexcept;

/// The GLFW window-system backend. `automatic` lets GLFW choose; every other
/// value is a request that fails with backend_unavailable when GLFW cannot use
/// it, without falling back to another backend. `null` creates windows
/// without a display (GLFW 3.4), for headless tests and tools.
enum class PlatformBackend : std::uint8_t {
  automatic,
  x11,
  wayland,
  win32,
  cocoa,
  null,
};

/// What a backend delivers for text input (#601, #298 part 1). GLFW 3.4 has no
/// preedit API, so every real backend reports committed text only. On Wayland,
/// GLFW 3.4 alone has no text-input protocol, so Platform uses
/// zwp_text_input_v3 itself when the compositor offers it; without it only
/// directly typed characters arrive. See "Text input" in
/// docs/architecture/platform_runtime.md.
struct TextInputCapabilities {
  /// Committed characters arrive as `CharacterInput`.
  bool committed_text = false;
  /// In-progress (preedit) composition text arrives. Future work: #600.
  bool preedit = false;
  /// The application can position the IME candidate window.
  bool candidate_window_position = false;
  bool operator==(const TextInputCapabilities &) const = default;
};

/// The text input capabilities of `backend`; needs no Runtime, window or
/// display. `automatic` names no backend, so it is an `invalid_argument`
/// error and nothing is guessed.
[[nodiscard]] auto textInputCapabilities(PlatformBackend backend) noexcept
    -> terreate::Result<TextInputCapabilities>;

struct RuntimeDescription {
  PlatformBackend backend = PlatformBackend::automatic;
};

/// The process's GLFW library state, owned explicitly by the application.
///
/// GLFW keeps its initialization, error callback and window hints per
/// process, so at most one Runtime is alive at a time; createRuntime fails with
/// already_initialized otherwise. Nothing else is a singleton: a Runtime owns
/// any number of Windows. It does not poll events and owns no loop.
///
/// The Runtime records the thread that created it. GLFW requires its calls on
/// that thread, so every Runtime and Window operation that calls GLFW
/// (vulkanSupported, requiredInstanceExtensions, pollEvents, waitEvents,
/// createWindow and the Window queries) fails with wrong_thread on another
/// thread, before any GLFW call. The one exception is postEmptyEvent, which
/// GLFW allows from any thread. Accessors that only read Terreate's own state
/// (valid, requested, backend, liveWindowCount, configuration, nativeHandle,
/// id, correlatedWith) call no GLFW function and are not checked. The Runtime
/// and its Windows
/// must also be destroyed on that thread, and every Window must be destroyed
/// before its Runtime (glfwTerminate would destroy them underneath their
/// owners). liveWindowCount() makes the second rule observable; neither is
/// checked at destruction.
///
/// A Runtime can be moved into a new object but not assigned over another:
/// assignment would terminate GLFW underneath the target's live Windows.
class Runtime final {
public:
  Runtime() = delete;
  Runtime(const Runtime &) = delete;
  Runtime &operator=(const Runtime &) = delete;
  Runtime(Runtime &&other) noexcept;
  Runtime &operator=(Runtime &&other) = delete;
  ~Runtime();

  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] bool valid() const noexcept { return implementation_ != nullptr; }

  [[nodiscard]] const RuntimeDescription &requested() const noexcept;
  /// The backend GLFW initialized, never `automatic` for a valid Runtime.
  [[nodiscard]] PlatformBackend backend() const noexcept;
  [[nodiscard]] std::size_t liveWindowCount() const noexcept;
  /// textInputCapabilities(backend()); an invalid Runtime reports `automatic`
  /// and so the error.
  [[nodiscard]] auto textInputCapabilities() const -> terreate::Result<TextInputCapabilities>;

  /// glfwVulkanSupported: whether GLFW found a Vulkan loader. Surface
  /// extensions may still be unavailable: GLFW 3.4's null backend, for
  /// example, reports a loader but names no surface extensions.
  [[nodiscard]] auto vulkanSupported() const -> terreate::Result<bool>;
  /// An owned copy of glfwGetRequiredInstanceExtensions. The application
  /// passes it to the Vulkan Instance request itself; Platform has no
  /// dependency on Graphics. Fails with vulkan_unavailable when GLFW names no
  /// surface extensions for this backend.
  [[nodiscard]] auto requiredInstanceExtensions() const
      -> terreate::Result<std::vector<std::string>>;

  /// Event processing (#348). The application decides when events are
  /// processed; Terreate's per-window GLFW callbacks call no application code. The one exception
  /// is GLFW's process-wide error callback, which forwards to the diagnostic sink (see
  /// createRuntime) on the thread that raised the error,
  /// serialized by the Runtime (see createRuntime).
  /// Terreate's per-window GLFW callbacks store plain values. GLFW calls them
  /// during these calls and also synchronously inside some other GLFW calls
  /// (for example a native glfwSetWindowSize). Each of these calls returns
  /// everything stored since the previous one, in arrival order, and empties
  /// the store. If GLFW reports an error, the Error is returned and the stored
  /// events stay for the next call. All three are thread-checked.
  ///
  /// glfwPollEvents: process pending events and return.
  [[nodiscard]] auto pollEvents() const -> terreate::Result<EventBatch>;
  /// glfwWaitEvents: sleep until at least one event arrives.
  [[nodiscard]] auto waitEvents() const -> terreate::Result<EventBatch>;
  /// glfwWaitEventsTimeout: sleep until an event arrives or `timeout` passes.
  /// GLFW requires a positive, finite timeout; zero, a negative or a
  /// non-finite value fails with invalid_argument. Use pollEvents for zero.
  [[nodiscard]] auto waitEvents(std::chrono::duration<double> timeout) const
      -> terreate::Result<EventBatch>;
  /// glfwPostEmptyEvent: wake a thread blocked in waitEvents. Unlike every
  /// other operation, GLFW allows this call from any thread, so it is not
  /// thread-checked; the Runtime must stay alive during the call. An error it raises is
  /// delivered to the sink on the calling thread, serialized with all other deliveries.
  [[nodiscard]] auto postEmptyEvent() const -> terreate::Result<void>;

  struct Impl;

private:
  explicit Runtime(std::unique_ptr<Impl> implementation) noexcept;

  std::unique_ptr<Impl> implementation_{};

  friend auto createRuntime(const RuntimeDescription &description,
                            terreate::DiagnosticSinkView sink) -> terreate::Result<Runtime>;
  friend class Window;
  friend auto createWindow(const Runtime &runtime, const WindowDescription &description)
      -> terreate::Result<Window>;
};

/// Initialize GLFW with the requested backend. GLFW errors reported while the
/// Runtime is alive are also forwarded to `sink` as error events with the
/// category "PLATFORM"; the borrowed sink target must outlive the Runtime.
///
/// The Runtime installs GLFW's process-wide error callback. A callback
/// installed before it keeps receiving every error (it is called after the
/// sink) and is restored when the Runtime is destroyed or creation fails. An
/// error raised while an error is being delivered (by the sink or that
/// callback) reaches the sink once more but is not passed on again, and deeper
/// nesting is dropped, so delivery cannot recurse without bound. The
/// GLFW_PLATFORM init hint is reset to GLFW's default after initialization:
/// GLFW offers no way to read an earlier value back.
///
/// Threading of the sink (#519): GLFW calls its error callback on the thread that raised the
/// error, which is the Runtime thread for every call Terreate makes except postEmptyEvent (any
/// thread) and for errors raised by threads that call GLFW directly. The Runtime serializes the
/// delivery with one process-wide lock held while the sink and then the earlier callback run, so
/// neither is ever called concurrently and the sink target need not be thread-safe for Platform's
/// sake. The sink does not run on a thread you chose: it can run on a posting thread. Rules for the
/// sink and the earlier callback: they may call GLFW and Runtime functions on the Runtime thread
/// (a nested error is delivered once more, see above, without deadlock) and they may destroy the
/// Runtime on its thread; they must not block waiting for another thread that may itself be
/// delivering a GLFW error or destroying the Runtime, because that thread would wait for this
/// delivery to finish; likewise a thread must not hold a mutex the sink takes while it calls into
/// Platform or GLFW. The sink gets a copy of GLFW's description, valid after the Runtime is
/// destroyed. Destruction first waits for an error being delivered on another thread and stops the
/// forwarding, then calls glfwTerminate, so no callback uses the Runtime afterwards; errors raised
/// by glfwTerminate reach only the earlier callback. createRuntime and destruction change GLFW's
/// error callback, which is not thread-safe: do not run them while other threads call GLFW
/// directly.
[[nodiscard]] auto createRuntime(const RuntimeDescription &description = {},
                                 terreate::DiagnosticSinkView sink = {})
    -> terreate::Result<Runtime>;

} // namespace terreate::platform

namespace std {
template <> struct is_error_code_enum<terreate::platform::PlatformError> : true_type {};
} // namespace std

#endif // TERREATE_PLATFORM_RUNTIME_HPP
