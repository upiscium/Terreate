#ifndef TERREATE_INTEGRATION_PLATFORM_UI_CONVERT_HPP
#define TERREATE_INTEGRATION_PLATFORM_UI_CONVERT_HPP

#include <cstdint>
#include <optional>

#include <terreate/core/result.hpp>
#include <terreate/integration/platform_ui/platform_ui_error.hpp>
#include <terreate/platform/events.hpp>
#include <terreate/ui/input.hpp>
#include <terreate/ui/types.hpp>

namespace terreate::integration::platform_ui {

// The conversion of raw Platform events into Ui input events (#300). Pure functions over plain
// values: no window, no GLFW call, no thread, no global state. Platform's events are plain
// structs, so a test builds them by hand.

/// GLFW's numbers as Platform passes them through (they are part of GLFW's stable 3.x API; this
/// header does not include GLFW). Only these are interpreted; every other value is forwarded to
/// the Ui as an opaque integer.
inline constexpr std::int32_t glfw_key_tab = 258;
inline constexpr std::int32_t glfw_mouse_button_left = 0;
inline constexpr std::int32_t glfw_mouse_button_right = 1;
inline constexpr std::int32_t glfw_mouse_button_middle = 2;
inline constexpr std::int32_t glfw_mod_shift = 0x0001;
inline constexpr std::int32_t glfw_mod_control = 0x0002;
inline constexpr std::int32_t glfw_mod_alt = 0x0004;
inline constexpr std::int32_t glfw_mod_super = 0x0008;

/// The sizes that relate the units of two kinds of Platform values, all required (not 0).
///
/// Platform reports a CURSOR POSITION in SCREEN (window) coordinates, the unit of
/// `Window::size()` and of `WindowResized`. Ui's layout results, and so its hit tests, are in
/// PHYSICAL pixels, the unit the layout root is given (normally the framebuffer, `Window::
/// framebufferSize()` / `FramebufferResized`). The conversion is therefore the ratio of the two
/// sizes, per axis:
///
///     x_px = x_window * framebuffer_width  / window_width
///     y_px = y_window * framebuffer_height / window_height
///
/// This is deliberately NOT the content scale (`ContentScaleChanged`): the content scale is the
/// system's UI scale hint, which is what the layout's `content_scale` (logical to physical) should
/// be, but it does not say how screen coordinates relate to pixels. On macOS and Wayland screen
/// coordinates are in points and the framebuffer is `scale` times larger (ratio == content scale);
/// on Windows and X11 screen coordinates are already pixels (ratio 1 at any content scale). The
/// size ratio is right on all of them.
struct SurfaceMetrics {
  /// `WindowResized`: the window's content area, in screen coordinates.
  std::uint32_t window_width;
  std::uint32_t window_height;
  /// `FramebufferResized`: the framebuffer, in pixels.
  std::uint32_t framebuffer_width;
  std::uint32_t framebuffer_height;
};

/// Checks that no size is 0. Error: `invalid_metrics`.
[[nodiscard]] auto validate(const SurfaceMetrics &metrics) -> terreate::Result<void>;

/// Updates `metrics` from `WindowResized` (the window size) and `FramebufferResized` (the
/// framebuffer size); every other event leaves it alone. Returns whether `metrics` changed. The
/// application seeds it from `Window::size()` and `framebufferSize()` and feeds every event
/// through this before `toUiInput`, so a resize in the same batch is applied in order.
[[nodiscard]] auto updateMetrics(SurfaceMetrics &metrics,
                                 const terreate::platform::WindowEventData &event) noexcept -> bool;

/// A cursor position in screen coordinates as physical pixels (the formula above, computed in
/// binary64 and rounded once to `float`). Errors: `invalid_metrics`, `invalid_cursor`.
[[nodiscard]] auto toPhysical(const SurfaceMetrics &metrics, double x, double y)
    -> terreate::Result<terreate::ui::Vec2>;

/// Converts one Platform event to at most one Ui input event.
///
/// | Platform | Ui |
/// | --- | --- |
/// | `CursorMoved` | `PointerMoved` at `toPhysical` of the position |
/// | `CursorEntered{true}` / `{false}` | `PointerEntered` / `PointerLeft` |
/// | `MouseButtonInput` | `ButtonPressed` / `ButtonReleased`; buttons 0, 1, 2 are primary,
/// secondary, tertiary; a number 3 to 255 is `other` with that number as the index | | `KeyInput` |
/// `KeyEvent`: key 258 (Tab) is `UiKey::tab`, any other key (also unknown, -1) is `UiKey::other`;
/// `key`, `scancode` and `mods` are also copied unchanged as the raw values; `repeat` stays
/// `repeat` | | `CharacterInput` | `TextInput` (the code point is validated by Ui when processed) |
/// | `FocusChanged` | `WindowFocusChanged` |
/// | `Scrolled{x, y}` | `Scrolled{{x, -y}, ScrollUnit::lines}`, see SCROLLING below |
/// | anything else | no event (`std::nullopt`): resizes, moves, content scale, iconify, maximize,
/// refresh, close |
///
/// SCROLLING. GLFW's scroll offsets (`Scrolled::x`, `Scrolled::y`) carry NO unit: a wheel notch
/// is about 1.0 and a trackpad or smooth-scrolling wheel sends fractions, so they are "lines
/// (ticks)" in the loose sense, never pixels. The Integration converts them as
/// `ScrollUnit::lines`, unscaled, and the application decides what a line is in pixels with
/// `InteractionOptions::lines_to_pixels`. No window / framebuffer ratio applies: nothing here is
/// a coordinate. The SIGN follows Ui's convention (the movement of the VIEW in screen directions,
/// right and down positive): GLFW's positive `y` (wheel away from the user: scroll UP) becomes a
/// NEGATIVE Ui `y`, GLFW's positive `x` (scroll right) stays positive. A zero stays +0. A
/// non-finite offset, or one that does not fit a `float`, is `invalid_scroll`.
///
/// The window id of a `WindowEvent` is not used: the application routes each window's events to
/// that window's metrics and `InteractionState`. Modifier bits `GLFW_MOD_SHIFT/CONTROL/ALT/SUPER`
/// become the Ui `Modifiers`; other bits (caps lock, num lock) are ignored there and kept in the
/// raw value of a key event. A cursor move carries no modifiers (Platform gives none).
/// Errors: `invalid_metrics` (checked for a cursor move), `invalid_cursor`, `invalid_action`,
/// `invalid_button`, `invalid_scroll`.
[[nodiscard]] auto toUiInput(const SurfaceMetrics &metrics,
                             const terreate::platform::WindowEventData &event)
    -> terreate::Result<std::optional<terreate::ui::InputEvent>>;

} // namespace terreate::integration::platform_ui

#endif // TERREATE_INTEGRATION_PLATFORM_UI_CONVERT_HPP
