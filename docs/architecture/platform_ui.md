# Platform-Ui Integration (#300)

`Terreate::IntegrationPlatformUi` (`terreate::integration::platform_ui`) converts the raw events that Platform collects
into the input events that Ui defines. It is the "raw input integration boundary" of #300: Ui knows nothing of GLFW or
Platform (it depends on Core only and has its own event types, see [Ui](ui.md), "Interaction"), Platform knows nothing of
Ui, and this optional Integration is the only place that knows both. It is pure CPU code: its functions take plain
values (Platform's events are plain structs), call no GLFW function, create no window and need no display, so its tests
run with hand-built events.

## Dependencies and build

It links exactly Platform and Ui (Core and GLFW reach the consumer through them); it includes no Asset, Geometry,
Graphics, Vulkan or GLFW header (`tests/cmake/include_boundary_rules.cmake` allows the component `integration/platform_ui`
to include `platform`, `ui` and `core` only, and the third-party rule keeps the GLFW header out). Neither Platform nor Ui
depends on it. Option `TERREATE_BUILD_INTEGRATION_PLATFORM_UI`: on by default only when both `TERREATE_BUILD_PLATFORM`
and `TERREATE_BUILD_UI` are; asking for it without one of them is a configure error that names the missing option.
`find_package(Terreate REQUIRED COMPONENTS IntegrationPlatformUi)` imports it with Platform, Ui and Core (and so needs
GLFW, as Platform does, and never Vulkan).

## What it converts

`toUiInput(metrics, event)` takes a `platform::WindowEventData` and returns at most one `ui::InputEvent`.

| Platform event | Ui input event |
| --- | --- |
| `CursorMoved{x, y}` | `PointerMoved` at the physical-pixel position (below) |
| `CursorEntered{true}` / `{false}` | `PointerEntered` / `PointerLeft` |
| `MouseButtonInput` | `ButtonPressed` / `ButtonReleased`. GLFW buttons 0, 1, 2 are primary, secondary, tertiary; 3 to 255 are `other` with that number as the index; a number outside 0..255 is `invalid_button`. A `repeat` action is `invalid_action`. |
| `KeyInput` | `KeyEvent`: key 258 (GLFW_KEY_TAB) is `UiKey::tab`; every other key, including GLFW_KEY_UNKNOWN (-1), is `UiKey::other`. `key`, `scancode` and `mods` are copied UNCHANGED as the raw integers the focused node's owner receives; `press`, `repeat` and `release` are kept. |
| `CharacterInput` | `TextInput` (Ui validates the code point when it processes it) |
| `FocusChanged` | `WindowFocusChanged` |
| everything else | nothing (`std::nullopt`): `CloseRequested`, `WindowResized`, `FramebufferResized`, `ContentScaleChanged`, `IconifiedChanged`, `MaximizedChanged`, `WindowMoved`, `RefreshRequested`, and `Scrolled` (scrolling is part 2 of #300; the Integration will map it then) |

Modifier bits `GLFW_MOD_SHIFT` (1), `CONTROL` (2), `ALT` (4) and `SUPER` (8) become the four `ui::Modifiers`; other bits
(caps lock, num lock) are ignored there and stay in a key event's raw value. A cursor move has no modifiers (Platform gives
none). The numbers are GLFW's stable 3.x values, written as constants in `convert.hpp` (`glfw_key_tab`, ...) because the
header does not include GLFW. The `WindowId` of an event is not used: the application routes each window's events to that
window's `SurfaceMetrics` and `InteractionState`.

## Coordinates: window coordinates to physical pixels

Platform reports a cursor position in SCREEN (window) coordinates, the unit of `Window::size()` and `WindowResized`.
Ui's results (and its hit tests) are physical pixels in the space of the layout root, which is normally the framebuffer
(`Window::framebufferSize()`, `FramebufferResized`, the unit of `LayoutOptions::root_size_px`). The conversion is the
ratio of the two sizes, per axis, in binary64 and rounded once to `float`:

    x_px = x_window * framebuffer_width  / window_width
    y_px = y_window * framebuffer_height / window_height

The four sizes are a `SurfaceMetrics` value the application owns: it seeds it from `Window::size()` and
`framebufferSize()` and passes every event through `updateMetrics` (`WindowResized` sets the window size,
`FramebufferResized` the framebuffer size) before `toUiInput`, so a resize earlier in the same batch applies to later
cursor events. `toPhysical` is the same conversion for one position. An integer window coordinate is a pixel corner, as
in Ui, and the ratio keeps corners corners (a 2x display maps window (400.5, 300.5) to (801, 601)).

This is deliberately NOT the content scale. `ContentScaleChanged` is the system's UI scale hint (what the layout's
`content_scale` should be, logical units to physical pixels), but it does not say how screen coordinates relate to pixels:

| Platform | Screen coordinates | Framebuffer / window | Content scale |
| --- | --- | --- | --- |
| macOS, Wayland | points | scale | scale |
| Windows, X11 | pixels | 1 | scale (for example 1.5) |

Multiplying a Windows cursor position by a content scale of 1.5 would be wrong; the size ratio is right in both rows. The
test exercises content scale 1.0, 1.5 and 2.0 (framebuffer 1x, 1.5x and 2x the window), fractional positions, negative
positions (a pointer outside the window during a button hold), non-uniform axes, and the Windows-like case of a 1.5
content scale with a framebuffer equal to the window. A window that is a different size than the layout root (the
application lays out into a sub-rectangle) is the application's to offset.

## Errors

`PlatformUiError : std::uint8_t`, category `terreate.integration.platform_ui`, values appended only: `invalid_metrics` (1: a
size is 0; checked when a cursor position is converted), `invalid_cursor` (2: NaN, infinite or too large for a `float`
after the conversion), `invalid_action` (3: an `InputAction` that is not release, press or repeat, or a button that
repeats), `invalid_button` (4: a number below 0 or above 255). A failed call returns the error and nothing else. An unknown
key is NOT an error; it is forwarded as `UiKey::other` with its raw values.

## Execution

The functions are pure and keep no state: the application owns the `SurfaceMetrics`, the Ui `InteractionState` and the
event vectors, decides on which thread to poll Platform and process, and decides what to do with the Ui events. No
callback, no thread, no global state.

```cpp
namespace pu = terreate::integration::platform_ui;
pu::SurfaceMetrics metrics{win.w, win.h, fb.w, fb.h};          // from Window::size() and framebufferSize()
for (const auto &raw : batch.events) {                         // runtime.pollEvents()
  (void)pu::updateMetrics(metrics, raw.data);
  auto converted = pu::toUiInput(metrics, raw.data);
  if (converted && *converted) {
    (void)terreate::ui::processEvent(state, view, options, **converted, interaction_events);
  }
}
```

## Tests

`integration.platform_ui` builds Platform events by hand and checks the conversion table, the coordinate conversion at the
scales above, resize tracking, the buttons (0 to 255), Tab and Shift+Tab, repeats, unknown and extreme raw keys, every
error, the ignored events, and an end-to-end run (Platform events, the Ui layout at content scale 2, `processEvent`, the
asserted event log). `cmake.component_matrix`, `cmake.package_smoke` (an installed consumer, the exact dependency set) and
`cmake.include_boundary` cover the build, the package and the include rules.
