#ifndef TERREATE_PLATFORM_WAYLAND_TEXT_INPUT_HPP
#define TERREATE_PLATFORM_WAYLAND_TEXT_INPUT_HPP

#include <memory>

#include <terreate/platform/runtime.hpp>

struct GLFWwindow;

namespace terreate::platform {

// Committed text of an IME on Wayland (zwp_text_input_v3), which GLFW 3.4 does
// not implement. Compiled only when TERREATE_PLATFORM_WAYLAND_TEXT_INPUT is on
// (see "Text input" in docs/architecture/platform_runtime.md).
//
// Everything runs on the Runtime thread: the protocol events are dispatched by
// GLFW's own glfwPollEvents / glfwWaitEvents, and committed text is stored as
// `CharacterInput` events of the focused window in `Runtime::Impl`.
//
// libwayland-client is loaded with dlopen, like GLFW does, and never linked.
class WaylandTextInput {
public:
  // Only for a Runtime whose effective backend is wayland. Returns null when the
  // feature is inactive (no libwayland-client, no zwp_text_input_manager_v3
  // global, no wl_seat, allocation failure); input then works as without it. No
  // diagnostic is emitted: the Runtime's sink is for GLFW errors. Never throws.
  [[nodiscard]] static std::unique_ptr<WaylandTextInput> create(Runtime::Impl *runtime) noexcept;

  ~WaylandTextInput();
  // A window of this surface is being destroyed: drop focus and pending text for it.
  void forgetSurface(const void *surface) noexcept;
  WaylandTextInput(const WaylandTextInput &) = delete;
  WaylandTextInput &operator=(const WaylandTextInput &) = delete;

  struct State;

private:
  explicit WaylandTextInput(std::unique_ptr<State> state) noexcept;
  std::unique_ptr<State> state_;
};

namespace detail {
// The wl_surface of a window of the Wayland backend (null otherwise).
[[nodiscard]] void *waylandSurface(GLFWwindow *window) noexcept;
} // namespace detail

} // namespace terreate::platform

#endif // TERREATE_PLATFORM_WAYLAND_TEXT_INPUT_HPP
