// The validation of Ui's input events (#300).
#include <terreate/ui/input.hpp>

#include <cmath>
#include <string>
#include <type_traits>
#include <variant>

#include "internal.hpp"
#include "make_error.hpp"

namespace terreate::ui {
namespace {

using detail::makeError;

constexpr const char *op = "ui::validate(event)";

auto invalidEvent(const char *what) -> Error { return makeError(UiError::invalid_event, op, what); }

} // namespace

namespace detail {

auto isNamed(PointerButton value) noexcept -> bool {
  return value >= PointerButton::primary && value <= PointerButton::other;
}
auto isNamed(KeyAction value) noexcept -> bool {
  return value >= KeyAction::release && value <= KeyAction::repeat;
}
auto isNamed(UiKey value) noexcept -> bool { return value >= UiKey::other && value <= UiKey::tab; }
auto isNamed(ScrollUnit value) noexcept -> bool {
  return value >= ScrollUnit::pixels && value <= ScrollUnit::lines;
}

} // namespace detail

auto validate(const Button &button) -> terreate::Result<void> {
  if (!detail::isNamed(button.kind)) {
    return std::unexpected(invalidEvent("a button kind is not a named value"));
  }
  if (button.kind != PointerButton::other && button.index != 0) {
    return std::unexpected(invalidEvent("a button of a kind other than 'other' has an index"));
  }
  return {};
}

auto validate(const InputEvent &event) -> terreate::Result<void> {
  return std::visit(
      [](const auto &value) -> terreate::Result<void> {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, PointerMoved>) {
          if (!std::isfinite(value.position.x) || !std::isfinite(value.position.y)) {
            return std::unexpected(makeError(UiError::non_finite_point, op,
                                             "the pointer position is NaN or infinite"));
          }
        } else if constexpr (std::is_same_v<T, ButtonPressed> ||
                             std::is_same_v<T, ButtonReleased>) {
          return validate(value.button);
        } else if constexpr (std::is_same_v<T, KeyEvent>) {
          if (!detail::isNamed(value.key)) {
            return std::unexpected(invalidEvent("a key is not a named value"));
          }
          if (!detail::isNamed(value.action)) {
            return std::unexpected(invalidEvent("a key action is not a named value"));
          }
        } else if constexpr (std::is_same_v<T, Scrolled>) {
          if (!detail::isNamed(value.unit)) {
            return std::unexpected(invalidEvent("a scroll unit is not a named value"));
          }
          if (!std::isfinite(value.delta.x) || !std::isfinite(value.delta.y)) {
            return std::unexpected(
                makeError(UiError::non_finite_scroll, op, "the scroll delta is NaN or infinite"));
          }
        } else if constexpr (std::is_same_v<T, TextInput>) {
          const auto cp = static_cast<std::uint32_t>(value.code_point);
          if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return std::unexpected(invalidEvent("a code point is not a Unicode scalar value"));
          }
        }
        return {};
      },
      event);
}

} // namespace terreate::ui
