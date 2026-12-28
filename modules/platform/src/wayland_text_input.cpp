// zwp_text_input_v3 glue (see wayland_text_input.hpp).
//
// libwayland-client is not linked: its functions are resolved with dlsym and
// reach the protocol headers through the macros below, the way GLFW's own
// src/wl_platform.h does it. Only the headers of wayland-client are used at
// build time. This file and the generated protocol code are compiled with
// zwp_text_input_v3_interface, zwp_text_input_manager_v3_interface,
// wl_seat_interface and wl_surface_interface renamed to terreate_-prefixed
// symbols (modules/platform/CMakeLists.txt), so nothing here can clash with a
// statically linked GLFW or any other definition of those names.
#include "wayland_text_input.hpp"

#include "runtime_impl.hpp"
#include "utf8_decode.hpp"

#include <dlfcn.h>
#include <wayland-client-core.h>

#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <utility>

#if !defined(zwp_text_input_v3_interface) || !defined(zwp_text_input_manager_v3_interface) ||      \
    !defined(wl_seat_interface) || !defined(wl_surface_interface)
#error "the Wayland protocol interface symbols must be renamed (modules/platform/CMakeLists.txt)"
#endif

// The functions of libwayland-client that the protocol headers call. One set
// per process: there is at most one Runtime.
// NOLINTBEGIN(readability-identifier-naming)
struct TerreateWaylandApi {
  decltype(&wl_proxy_marshal_flags) proxy_marshal_flags = nullptr;
  decltype(&wl_proxy_add_listener) proxy_add_listener = nullptr;
  decltype(&wl_proxy_destroy) proxy_destroy = nullptr;
  decltype(&wl_proxy_get_version) proxy_get_version = nullptr;
  decltype(&wl_proxy_set_user_data) proxy_set_user_data = nullptr;
  decltype(&wl_proxy_get_user_data) proxy_get_user_data = nullptr;
  decltype(&wl_proxy_set_queue) proxy_set_queue = nullptr;
  decltype(&wl_display_create_queue) display_create_queue = nullptr;
  decltype(&wl_display_roundtrip_queue) display_roundtrip_queue = nullptr;
  decltype(&wl_event_queue_destroy) event_queue_destroy = nullptr;
  decltype(&wl_proxy_create_wrapper) proxy_create_wrapper = nullptr;
  decltype(&wl_proxy_wrapper_destroy) proxy_wrapper_destroy = nullptr;
  const wl_interface *registry_interface = nullptr;
};
// NOLINTEND(readability-identifier-naming)
static TerreateWaylandApi terreate_wl;

#define wl_proxy_marshal_flags terreate_wl.proxy_marshal_flags
#define wl_proxy_add_listener terreate_wl.proxy_add_listener
#define wl_proxy_destroy terreate_wl.proxy_destroy
#define wl_proxy_get_version terreate_wl.proxy_get_version
#define wl_proxy_set_user_data terreate_wl.proxy_set_user_data
#define wl_proxy_get_user_data terreate_wl.proxy_get_user_data

// Includes wayland-client.h and so the protocol inlines of wayland.xml, which
// now call through the pointers above. wl_registry_interface is never used by
// them (this file marshals get_registry itself).
#include "text-input-unstable-v3-client-protocol.h"

#define GLFW_EXPOSE_NATIVE_WAYLAND
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

// The two core interfaces the generated code refers to. libwayland compares the
// interface of an object argument by name, so these only have to carry the
// right name; wl_seat is also the interface of the proxy bound below, so it
// lists the events a bound wl_seat receives (the default queue ignores them:
// no listener is set). The pre-rename names are defined here, the compile
// definitions give them their terreate_ symbols. C linkage: the generated C
// code refers to them.
extern "C" {
static const wl_interface *terreate_no_types[1] = {nullptr};
static const wl_message terreate_wl_seat_events[2] = {
    {"capabilities", "u", terreate_no_types},
    {"name", "2s", terreate_no_types},
};
const wl_interface wl_seat_interface = {"wl_seat", 9, 0, nullptr, 2, terreate_wl_seat_events};
const wl_interface wl_surface_interface = {"wl_surface", 6, 0, nullptr, 0, nullptr};
}

namespace terreate::platform {
namespace {

template <typename Function> bool resolve(void *library, const char *name, Function &out) {
  out = reinterpret_cast<Function>(dlsym(library, name));
  return out != nullptr;
}

bool loadApi(void *library) {
  auto &api = terreate_wl;
  const void *registry = dlsym(library, "wl_registry_interface");
  api.registry_interface = static_cast<const wl_interface *>(registry);
  return resolve(library, "wl_proxy_marshal_flags", api.proxy_marshal_flags) &&
         resolve(library, "wl_proxy_add_listener", api.proxy_add_listener) &&
         resolve(library, "wl_proxy_destroy", api.proxy_destroy) &&
         resolve(library, "wl_proxy_get_version", api.proxy_get_version) &&
         resolve(library, "wl_proxy_set_user_data", api.proxy_set_user_data) &&
         resolve(library, "wl_proxy_get_user_data", api.proxy_get_user_data) &&
         resolve(library, "wl_proxy_set_queue", api.proxy_set_queue) &&
         resolve(library, "wl_display_create_queue", api.display_create_queue) &&
         resolve(library, "wl_display_roundtrip_queue", api.display_roundtrip_queue) &&
         resolve(library, "wl_event_queue_destroy", api.event_queue_destroy) &&
         resolve(library, "wl_proxy_create_wrapper", api.proxy_create_wrapper) &&
         resolve(library, "wl_proxy_wrapper_destroy", api.proxy_wrapper_destroy) &&
         api.registry_interface != nullptr;
}

// What the registry listener collects on the private queue.
struct Globals {
  zwp_text_input_manager_v3 *manager = nullptr;
  wl_seat *seat = nullptr;
};

void onGlobal(void *data, wl_registry *registry, std::uint32_t name, const char *interface,
              std::uint32_t /*version*/) {
  auto *globals = static_cast<Globals *>(data);
  if (globals->manager == nullptr && std::strcmp(interface, "zwp_text_input_manager_v3") == 0) {
    globals->manager = static_cast<zwp_text_input_manager_v3 *>(
        wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, 1));
  } else if (globals->seat == nullptr && std::strcmp(interface, "wl_seat") == 0) {
    globals->seat = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
  }
}
void onGlobalRemove(void * /*data*/, wl_registry * /*registry*/, std::uint32_t /*name*/) {}
const wl_registry_listener registry_listener = {&onGlobal, &onGlobalRemove};

} // namespace

struct WaylandTextInput::State {
  Runtime::Impl *runtime = nullptr;
  void *library = nullptr;
  zwp_text_input_manager_v3 *manager = nullptr;
  wl_seat *seat = nullptr;
  zwp_text_input_v3 *input = nullptr;
  // The surface that entered, whether or not its window is registered yet (the
  // WindowId is resolved at delivery), or null.
  wl_surface *focus = nullptr;
  // enable was sent and not yet undone by disable.
  bool enabled = false;
  // commit_string text received since the last done.
  std::string pending{};

  State() = default;
  State(const State &) = delete;
  State &operator=(const State &) = delete;
  ~State() {
    if (input != nullptr)
      zwp_text_input_v3_destroy(input);
    if (manager != nullptr)
      zwp_text_input_manager_v3_destroy(manager);
    if (seat != nullptr)
      terreate_wl.proxy_destroy(reinterpret_cast<wl_proxy *>(seat));
    // GLFW holds its own reference to the library.
    if (library != nullptr)
      dlclose(library);
    terreate_wl = TerreateWaylandApi{};
  }

  // A window of this surface is going away: nothing may be delivered to it.
  void forget(const void *surface) noexcept {
    if (focus == surface) {
      focus = nullptr;
      pending.clear();
    }
  }

  void deliver() noexcept {
    if (pending.empty())
      return;
    if (focus != nullptr) {
      WindowId window{};
      for (const auto &entry : runtime->wayland_surfaces)
        if (entry.first == focus)
          window = entry.second;
      if (window.value != 0) {
        detail::decodeUtf8(pending, [this, window](char32_t codepoint) {
          if (!detail::isTextCodepoint(codepoint))
            return;
          // As window.cpp's store: an event that cannot be stored is counted.
          try {
            runtime->pending_events.push_back(WindowEvent{window, CharacterInput{codepoint}});
          } catch (const std::bad_alloc &) {
            ++runtime->dropped_events;
          }
        });
      }
    }
    pending.clear();
  }
};

namespace {

void onEnter(void *data, zwp_text_input_v3 *input, wl_surface *surface) {
  auto *state = static_cast<WaylandTextInput::State *>(data);
  state->pending.clear();
  state->focus = surface;
  state->enabled = true;
  zwp_text_input_v3_enable(input);
  zwp_text_input_v3_set_content_type(input, ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
                                     ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
  zwp_text_input_v3_commit(input);
}
void onLeave(void *data, zwp_text_input_v3 *input, wl_surface * /*surface*/) {
  auto *state = static_cast<WaylandTextInput::State *>(data);
  state->pending.clear();
  state->focus = nullptr;
  if (!state->enabled)
    return;
  state->enabled = false;
  zwp_text_input_v3_disable(input);
  zwp_text_input_v3_commit(input);
}
// Preedit (#600) and surrounding text are out of scope.
void onPreeditString(void * /*data*/, zwp_text_input_v3 * /*input*/, const char * /*text*/,
                     std::int32_t /*begin*/, std::int32_t /*end*/) {}
void onCommitString(void *data, zwp_text_input_v3 * /*input*/, const char *text) {
  auto *state = static_cast<WaylandTextInput::State *>(data);
  try {
    state->pending.assign(text == nullptr ? "" : text);
  } catch (const std::bad_alloc &) {
    // Never throw into libwayland; the text is lost, so count it.
    state->pending.clear();
    ++state->runtime->dropped_events;
  }
}
void onDeleteSurroundingText(void * /*data*/, zwp_text_input_v3 * /*input*/,
                             std::uint32_t /*before*/, std::uint32_t /*after*/) {}
void onDone(void *data, zwp_text_input_v3 * /*input*/, std::uint32_t /*serial*/) {
  static_cast<WaylandTextInput::State *>(data)->deliver();
}
const zwp_text_input_v3_listener input_listener = {
    &onEnter, &onLeave, &onPreeditString, &onCommitString, &onDeleteSurroundingText, &onDone};

// Closes the private queue and the registry on every exit of setup. It keeps
// copies of the two functions it needs, and is declared before the State so it
// runs after the State has destroyed the bound objects (a queue must not be
// destroyed while proxies are attached to it).
struct SetupGuard {
  decltype(terreate_wl.proxy_destroy) proxy_destroy = nullptr;
  decltype(terreate_wl.event_queue_destroy) event_queue_destroy = nullptr;
  wl_event_queue *queue = nullptr;
  wl_registry *registry = nullptr;
  void *wrapper = nullptr;
  decltype(terreate_wl.proxy_wrapper_destroy) proxy_wrapper_destroy = nullptr;
  SetupGuard() = default;
  SetupGuard(const SetupGuard &) = delete;
  SetupGuard &operator=(const SetupGuard &) = delete;
  ~SetupGuard() {
    if (registry != nullptr)
      proxy_destroy(reinterpret_cast<wl_proxy *>(registry));
    if (wrapper != nullptr)
      proxy_wrapper_destroy(wrapper);
    if (queue != nullptr)
      event_queue_destroy(queue);
  }
};

} // namespace

std::unique_ptr<WaylandTextInput> WaylandTextInput::create(Runtime::Impl *runtime) noexcept {
  auto *display = glfwGetWaylandDisplay();
  if (display == nullptr)
    return nullptr;
  SetupGuard guard;
  std::unique_ptr<State> state;
  try {
    state = std::make_unique<State>();
  } catch (const std::bad_alloc &) {
    return nullptr;
  }
  state->runtime = runtime;
  state->library = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (state->library == nullptr || !loadApi(state->library))
    return nullptr; // ~State resets the pointers
  guard.proxy_destroy = terreate_wl.proxy_destroy;
  guard.event_queue_destroy = terreate_wl.event_queue_destroy;
  guard.proxy_wrapper_destroy = terreate_wl.proxy_wrapper_destroy;
  guard.queue = terreate_wl.display_create_queue(display);
  if (guard.queue == nullptr)
    return nullptr;
  // wl_display.get_registry, the request wl_display_get_registry would send, through a
  // display wrapper that belongs to the private queue: the registry then never lives
  // on the default queue, even if another thread (e.g. Vulkan WSI) reads the connection.
  auto *display_proxy = reinterpret_cast<wl_proxy *>(display);
  guard.wrapper = terreate_wl.proxy_create_wrapper(display);
  if (guard.wrapper == nullptr)
    return nullptr;
  terreate_wl.proxy_set_queue(reinterpret_cast<wl_proxy *>(guard.wrapper), guard.queue);
  guard.registry = reinterpret_cast<wl_registry *>(terreate_wl.proxy_marshal_flags(
      reinterpret_cast<wl_proxy *>(guard.wrapper), WL_DISPLAY_GET_REGISTRY,
      terreate_wl.registry_interface, terreate_wl.proxy_get_version(display_proxy), 0, nullptr));
  if (guard.registry == nullptr)
    return nullptr;
  Globals globals;
  wl_registry_add_listener(guard.registry, &registry_listener, &globals);
  const int roundtrip = terreate_wl.display_roundtrip_queue(display, guard.queue);
  // From here the bound objects belong to the state, so a failure frees them.
  state->manager = globals.manager;
  state->seat = globals.seat;
  if (roundtrip < 0 || state->manager == nullptr || state->seat == nullptr)
    return nullptr;
  // Their events are dispatched by GLFW's own dispatch of the default queue.
  terreate_wl.proxy_set_queue(reinterpret_cast<wl_proxy *>(state->manager), nullptr);
  terreate_wl.proxy_set_queue(reinterpret_cast<wl_proxy *>(state->seat), nullptr);
  state->input = zwp_text_input_manager_v3_get_text_input(state->manager, state->seat);
  if (state->input == nullptr)
    return nullptr;
  zwp_text_input_v3_add_listener(state->input, &input_listener, state.get());
  try {
    return std::unique_ptr<WaylandTextInput>(new WaylandTextInput(std::move(state)));
  } catch (const std::bad_alloc &) {
    return nullptr;
  }
}

WaylandTextInput::WaylandTextInput(std::unique_ptr<State> state) noexcept
    : state_(std::move(state)) {}
WaylandTextInput::~WaylandTextInput() = default;
void WaylandTextInput::forgetSurface(const void *surface) noexcept { state_->forget(surface); }

namespace detail {
void *waylandSurface(GLFWwindow *window) noexcept { return glfwGetWaylandWindow(window); }
} // namespace detail

} // namespace terreate::platform
