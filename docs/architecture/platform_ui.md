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
| `Scrolled{x, y}` | `Scrolled{{x, -y}, ScrollUnit::lines}` (see "Scrolling" below) |
| everything else | nothing (`std::nullopt`): `CloseRequested`, `WindowResized`, `FramebufferResized`, `ContentScaleChanged`, `IconifiedChanged`, `MaximizedChanged`, `WindowMoved`, `RefreshRequested` |

Modifier bits `GLFW_MOD_SHIFT` (1), `CONTROL` (2), `ALT` (4) and `SUPER` (8) become the four `ui::Modifiers`; other bits
(caps lock, num lock) are ignored there and stay in a key event's raw value. A cursor move has no modifiers (Platform gives
none). The numbers are GLFW's stable 3.x values, written as constants in `convert.hpp` (`glfw_key_tab`, ...) because the
header does not include GLFW. The `WindowId` of an event is not used: the application routes each window's events to that
window's `SurfaceMetrics` and `InteractionState`.

Text input path and its limits (no preedit): see [Text input](platform_runtime.md#text-input) in Platform Runtime.

## Scrolling (#300 part 2)

`Scrolled{x, y}` is GLFW's scroll callback: two `double` offsets with NO unit. A wheel notch is about 1.0 (a high-resolution
or smooth wheel sends fractions), a trackpad sends fractions of that, and GLFW does not say which device it was. The
Integration therefore treats them as LINES (ticks) and never as pixels: the result is a Ui `Scrolled{{x, -y}, ScrollUnit::lines}`,
and the application decides what a line is, in physical pixels, with `InteractionOptions::lines_to_pixels` (see [Ui](ui.md),
"Scrolling"). An application that has a precise pixel delta from some other source builds `ui::Scrolled{delta, ScrollUnit::pixels}` itself.

- Sign. GLFW's positive `y` is the wheel turned away from the user (scroll UP: the content moves down) and positive `x` is
  scroll RIGHT. Ui's `delta` is the movement of the VIEW in screen directions (right and down are positive): so `y` is negated
  and `x` kept. A zero stays `+0` (no negative zero). In a right-to-left tree Ui flips the horizontal axis itself; the Integration does not
  know the direction.
- No coordinate conversion. The offsets are not positions, so the window / framebuffer ratio of the next section does not apply
  and `SurfaceMetrics` is not read (a scroll converts even with invalid metrics). The test converts the same offsets at the
  ratios 1, 1.5 and 2 (and a non-uniform one) and asserts the same result.
- Errors. A non-finite offset, or one that does not fit a `float`, is `PlatformUiError::invalid_scroll` (value 5, appended).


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
repeats), `invalid_button` (4: a number below 0 or above 255), `invalid_scroll` (5: a scroll offset that is NaN, infinite or too large for a `float`). A failed call returns the error and nothing else. An unknown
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

## Checked against a real window (manual procedure)

The CTest only uses hand-built events. The conversion was also run against REAL GLFW events: a real X11 window through the
Platform Runtime on an Xvfb display, real pointer and key events from an XTEST client, the converted events fed to a Ui
layout and `processEvent`. It is a manual check, not a CTest: the XTEST client needs libXtst, which the dev shell does not
provide (and the flake is not changed for it), so it cannot be a test that is allowed to pass without the tool.

1. Start a server that survives its clients: `Xvfb :88 -noreset -screen 0 2048x1536x24` (without `-noreset` the server resets,
   and forgets root properties, when the last client exits).
2. Optional, to see a content scale above 1 on X11: set the root property `RESOURCE_MANAGER` to `Xft.dpi:	192` (GLFW reads
   `Xft.dpi`; 192 dpi is a content scale of 2).
3. An injector built against libX11 and libXtst, run as `inj move X Y`, `inj click X Y`, `inj key Tab`, `inj key a`,
   `inj resize W H` (the last resizes the viewable top-level windows with `XResizeWindow`, as a window manager would):

```c
// inj.c: gcc inj.c -o inj -lX11 -lXtst
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(int c, char **v) {
  Display *d = XOpenDisplay(0);
  if (!strcmp(v[1], "move") || !strcmp(v[1], "click")) {
    XTestFakeMotionEvent(d, -1, atoi(v[2]), atoi(v[3]), 0); XFlush(d); usleep(150000);
    if (!strcmp(v[1], "click")) {
      XTestFakeButtonEvent(d, 1, True, 0); XFlush(d); usleep(60000);
      XTestFakeButtonEvent(d, 1, False, 0); XFlush(d); usleep(120000);
    }
  } else if (!strcmp(v[1], "key")) {
    unsigned kc = XKeysymToKeycode(d, XStringToKeysym(v[2]));
    XTestFakeKeyEvent(d, kc, True, 0); XFlush(d); usleep(60000);
    XTestFakeKeyEvent(d, kc, False, 0); XFlush(d); usleep(120000);
  }
  XCloseDisplay(d);
}
```

4. A small program (about 150 lines, linked against Platform, Ui and this Integration) that creates a 400 x 300 window,
   seeds `SurfaceMetrics` from `Window::size()` and `framebufferSize()`, lays out a root with two buttons, a text field and a
   corner button anchored to the bottom right (`layout` with the real framebuffer size and `contentScale()`), then for each
   step runs the injector, polls `waitEvents(50 ms)` for about 250 ms and passes every event through `updateMetrics`,
   `toUiInput` and `processEvent` (re-running `layout` and `revalidate` after a resize event), and compares `dump(events)`
   with the expected log.

What was observed on Xvfb (X11 backend, GLFW 3.4): the window is 400 x 300 in screen coordinates and the framebuffer is
400 x 300 pixels (ratio 1), the window sits at (0, 0), and Platform reports content scale (1, 1), or (2, 2) with
`Xft.dpi` 192. In both runs the expected log held: a move onto button A gives `hover_enter` of A, a move to button B gives
`hover_leave` and `hover_enter`, a click on B gives `pointer_down`, `capture_began`, `focus_gained` (pointer), `pointer_up`,
`click`, `capture_ended` for B, Tab moves the focus from B to the text field (`focus_lost`, `focus_gained`, reason `next`),
the key `a` gives `key_forwarded` (press, key 65), `text_forwarded` (97) and `key_forwarded` (release), all for the focused
field only, a click on empty space gives `focus_lost`, and the key `a` afterwards gives nothing. After an external resize to
twice the size the metrics follow (`WindowResized` and `FramebufferResized`), the corner button exists only at the new size,
and a click on it, then on button B, lands on the right nodes. With content scale 2 the layout is twice the logical size and
the clicks land at twice the coordinates, with the cursor converted by the ratio 1 and NOT by the content scale; multiplying
by the content scale would have missed every node. This is the reason the Integration uses the size ratio.

Not covered by this check, because the environment has only X11: macOS and Wayland, where screen coordinates are points
and the framebuffer is larger than the window (ratio above 1), and a real HiDPI display.

## Tests

`integration.platform_ui` builds Platform events by hand and checks the conversion table, the coordinate conversion at the
scales above, resize tracking, the buttons (0 to 255), Tab and Shift+Tab, repeats, unknown and extreme raw keys, the
`Scrolled` conversion table (sign, unit, zeros, four metric ratios, errors), every error, the ignored events, and two
end-to-end runs (Platform events, the Ui layout at content scale 2, `processEvent`, the asserted event log; and a wheel over
a scrollable list through the layout with offsets). `cmake.component_matrix`, `cmake.package_smoke` (an installed consumer, the exact dependency set) and
`cmake.include_boundary` cover the build, the package and the include rules.
