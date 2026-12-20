#ifndef TERREATE_UI_INPUT_HPP
#define TERREATE_UI_INPUT_HPP

#include <cstdint>
#include <variant>

#include <terreate/core/result.hpp>
#include <terreate/ui/types.hpp>
#include <terreate/ui/ui_error.hpp>

namespace terreate::ui {

// The input events of Ui (#300). They are Ui's OWN small vocabulary: Ui depends on Core only and
// knows nothing of GLFW, of Platform or of a device module. The conversion from raw Platform
// events is the Platform-Ui Integration. Every position is in PHYSICAL PIXELS in root space (the
// space of the layout results); integer coordinates are pixel corners (the centre of a pixel is
// at +0.5).

/// Which pointer button. REQUIRED; 0 is invalid.
enum class PointerButton : std::uint8_t {
  primary = 1,
  secondary,
  tertiary,
  /// Any other button; `Button::index` tells which (the application's or the Integration's
  /// numbering; Ui only compares it).
  other,
};

/// A pointer button. `index` is read only for `PointerButton::other` and must be 0 for the other
/// kinds (one spelling per button, so two buttons are the same exactly when `==`).
struct Button {
  PointerButton kind;
  std::uint8_t index;
  [[nodiscard]] constexpr auto operator==(const Button &) const noexcept -> bool = default;
};

inline constexpr Button primary_button{PointerButton::primary, 0};
inline constexpr Button secondary_button{PointerButton::secondary, 0};
inline constexpr Button tertiary_button{PointerButton::tertiary, 0};
/// A button of kind `other` with the given index.
[[nodiscard]] constexpr auto otherButton(std::uint8_t index) noexcept -> Button {
  return Button{PointerButton::other, index};
}

/// The modifier keys held when an event happened.
struct Modifiers {
  bool shift;
  bool control;
  bool alt;
  /// The Super / Windows / Command key.
  bool super_key;
  [[nodiscard]] constexpr auto operator==(const Modifiers &) const noexcept -> bool = default;
};

/// What a key did. REQUIRED; 0 is invalid.
enum class KeyAction : std::uint8_t {
  release = 1,
  press,
  /// The key is held and the system repeats it.
  repeat,
};

/// The keys Ui itself interprets. REQUIRED; 0 is invalid. Every other key is `other`, and goes to
/// the focused node untouched (see `KeyEvent::key_code`).
enum class UiKey : std::uint8_t {
  other = 1,
  /// Focus navigation: Tab moves to the next focusable node, Shift+Tab to the previous one.
  /// The event is consumed by the navigation and is not forwarded.
  tab,
};

/// The pointer moved to `position` (physical pixels, root space). Finite.
struct PointerMoved {
  Vec2 position;
};

/// The pointer entered the window. Carries no position: hover is established by the next
/// `PointerMoved`, so Ui ignores this event (it is part of the vocabulary so that an Integration
/// can map "cursor entered" without dropping it).
struct PointerEntered {};

/// The pointer left the window: the hover ends and a pressed button is cancelled.
struct PointerLeft {};

/// A button went down at the last known pointer position. `modifiers` are the ones held then.
struct ButtonPressed {
  Button button;
  Modifiers modifiers;
};

/// A button went up at the last known pointer position.
struct ButtonReleased {
  Button button;
  Modifiers modifiers;
};

/// A key event. `key` is what Ui interprets (`Tab`); the other members are OPAQUE to Ui and are
/// handed to the focused node's owner unchanged: `key_code`, `scancode` and `raw_modifiers` are
/// the values of the source (for GLFW: GLFW_KEY_*, the platform scancode, GLFW_MOD_* bits), not a
/// copy of any enumeration. `modifiers` is the same state in Ui's own form (Shift+Tab).
struct KeyEvent {
  UiKey key;
  KeyAction action;
  Modifiers modifiers;
  std::int32_t key_code;
  std::int32_t scancode;
  std::int32_t raw_modifiers;
};

/// One Unicode code point of text typed. Goes to the focused node. Must be a Unicode scalar value
/// (`<= 0x10FFFF`, not a surrogate).
struct TextInput {
  char32_t code_point;
};

/// The window gained or lost the keyboard focus. Losing it cancels a pressed button; the node
/// focus (`InteractionState::focused`) is kept (see docs/architecture/ui.md).
struct WindowFocusChanged {
  bool focused;
};

/// The unit of a `Scrolled` delta. REQUIRED; 0 is invalid.
enum class ScrollUnit : std::uint8_t {
  /// PHYSICAL pixels (a precise device such as a trackpad, or an application that scrolls by an
  /// exact amount).
  pixels = 1,
  /// Lines (wheel notches). Converted to pixels with `InteractionOptions::lines_to_pixels`.
  lines,
};

/// A wheel / scroll gesture (#300 part 2). `delta` is how far the VIEW moves, in the units of
/// `unit`, in SCREEN directions: `delta.x > 0` moves the view to the RIGHT (the content moves
/// left), `delta.y > 0` moves the view DOWN (the content moves up; "scroll down"). The signs are
/// those of the y-down screen of `docs/architecture/ui.md` and do not depend on `Direction`.
/// Both components are routed independently (see "Scrolling"). Finite (`non_finite_scroll`).
/// The scroll position at the pointer is the last known pointer position; without one the event
/// does nothing.
struct Scrolled {
  Vec2 delta;
  ScrollUnit unit;
};

/// An input event. (#300 part 2) `Scrolled` was APPENDED at the end: the existing alternatives
/// keep their meaning and their order.
using InputEvent = std::variant<PointerMoved, PointerEntered, PointerLeft, ButtonPressed,
                                ButtonReleased, KeyEvent, TextInput, WindowFocusChanged, Scrolled>;

/// Checks a `Button`: a named kind, and `index == 0` unless `other`. Error: `invalid_event`.
[[nodiscard]] auto validate(const Button &button) -> terreate::Result<void>;

/// Checks an event: named enumerations, a finite pointer position, a valid button, a Unicode
/// scalar value, a finite scroll delta and a named unit. Errors: `invalid_event`,
/// `non_finite_point`, `non_finite_scroll`.
[[nodiscard]] auto validate(const InputEvent &event) -> terreate::Result<void>;

} // namespace terreate::ui

#endif // TERREATE_UI_INPUT_HPP
