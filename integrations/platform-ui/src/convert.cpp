#include <terreate/integration/platform_ui/convert.hpp>

#include <cmath>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include <terreate/core/error.hpp>

namespace terreate::integration::platform_ui {
namespace {

namespace ui = terreate::ui;
namespace plat = terreate::platform;

auto makeError(PlatformUiError code, const char *operation, std::string detail) -> terreate::Error {
  return terreate::Error{make_error_code(code), operation, std::move(detail)};
}

auto modifiersOf(std::int32_t mods) noexcept -> ui::Modifiers {
  return ui::Modifiers{(mods & glfw_mod_shift) != 0, (mods & glfw_mod_control) != 0,
                       (mods & glfw_mod_alt) != 0, (mods & glfw_mod_super) != 0};
}

auto actionOf(plat::InputAction action, bool allow_repeat, const char *operation)
    -> terreate::Result<ui::KeyAction> {
  switch (action) {
  case plat::InputAction::release:
    return ui::KeyAction::release;
  case plat::InputAction::press:
    return ui::KeyAction::press;
  case plat::InputAction::repeat:
    if (allow_repeat) {
      return ui::KeyAction::repeat;
    }
    break;
  }
  return std::unexpected(makeError(PlatformUiError::invalid_action, operation,
                                   "the action is not release, press or (for keys) repeat"));
}

auto buttonOf(std::int32_t button, const char *operation) -> terreate::Result<ui::Button> {
  switch (button) {
  case glfw_mouse_button_left:
    return ui::primary_button;
  case glfw_mouse_button_right:
    return ui::secondary_button;
  case glfw_mouse_button_middle:
    return ui::tertiary_button;
  default:
    break;
  }
  if (button < 0 || button > 255) {
    return std::unexpected(
        makeError(PlatformUiError::invalid_button, operation, "button " + std::to_string(button)));
  }
  return ui::otherButton(static_cast<std::uint8_t>(button));
}

} // namespace

auto validate(const SurfaceMetrics &metrics) -> terreate::Result<void> {
  if (metrics.window_width == 0 || metrics.window_height == 0 || metrics.framebuffer_width == 0 ||
      metrics.framebuffer_height == 0) {
    return std::unexpected(makeError(PlatformUiError::invalid_metrics, "platform_ui::validate",
                                     "a window or framebuffer size is 0"));
  }
  return {};
}

auto updateMetrics(SurfaceMetrics &metrics, const plat::WindowEventData &event) noexcept -> bool {
  if (const auto *resized = std::get_if<plat::WindowResized>(&event)) {
    const bool changed =
        metrics.window_width != resized->width || metrics.window_height != resized->height;
    metrics.window_width = resized->width;
    metrics.window_height = resized->height;
    return changed;
  }
  if (const auto *resized = std::get_if<plat::FramebufferResized>(&event)) {
    const bool changed = metrics.framebuffer_width != resized->width ||
                         metrics.framebuffer_height != resized->height;
    metrics.framebuffer_width = resized->width;
    metrics.framebuffer_height = resized->height;
    return changed;
  }
  return false;
}

auto toPhysical(const SurfaceMetrics &metrics, double x, double y) -> terreate::Result<ui::Vec2> {
  constexpr const char *op = "platform_ui::toPhysical";
  if (auto ok = validate(metrics); !ok) {
    return std::unexpected(ok.error());
  }
  if (!std::isfinite(x) || !std::isfinite(y)) {
    return std::unexpected(
        makeError(PlatformUiError::invalid_cursor, op, "the cursor position is not finite"));
  }
  const double px = x * static_cast<double>(metrics.framebuffer_width) /
                    static_cast<double>(metrics.window_width);
  const double py = y * static_cast<double>(metrics.framebuffer_height) /
                    static_cast<double>(metrics.window_height);
  const auto fx = static_cast<float>(px);
  const auto fy = static_cast<float>(py);
  if (!std::isfinite(fx) || !std::isfinite(fy)) {
    return std::unexpected(
        makeError(PlatformUiError::invalid_cursor, op, "the converted position overflows a float"));
  }
  return ui::Vec2{fx, fy};
}

auto toUiInput(const SurfaceMetrics &metrics, const plat::WindowEventData &event)
    -> terreate::Result<std::optional<ui::InputEvent>> {
  constexpr const char *op = "platform_ui::toUiInput";
  using Out = std::optional<ui::InputEvent>;
  return std::visit(
      [&](const auto &value) -> terreate::Result<Out> {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, plat::CursorMoved>) {
          auto position = toPhysical(metrics, value.x, value.y);
          if (!position) {
            return std::unexpected(position.error());
          }
          return Out{ui::PointerMoved{*position}};
        } else if constexpr (std::is_same_v<T, plat::CursorEntered>) {
          if (value.entered) {
            return Out{ui::PointerEntered{}};
          }
          return Out{ui::PointerLeft{}};
        } else if constexpr (std::is_same_v<T, plat::MouseButtonInput>) {
          const auto button = buttonOf(value.button, op);
          if (!button) {
            return std::unexpected(button.error());
          }
          const auto action = actionOf(value.action, false, op);
          if (!action) {
            return std::unexpected(action.error());
          }
          const ui::Modifiers mods = modifiersOf(value.mods);
          if (*action == ui::KeyAction::press) {
            return Out{ui::ButtonPressed{*button, mods}};
          }
          return Out{ui::ButtonReleased{*button, mods}};
        } else if constexpr (std::is_same_v<T, plat::KeyInput>) {
          const auto action = actionOf(value.action, true, op);
          if (!action) {
            return std::unexpected(action.error());
          }
          const ui::UiKey key = value.key == glfw_key_tab ? ui::UiKey::tab : ui::UiKey::other;
          return Out{ui::KeyEvent{key, *action, modifiersOf(value.mods), value.key, value.scancode,
                                  value.mods}};
        } else if constexpr (std::is_same_v<T, plat::CharacterInput>) {
          return Out{ui::TextInput{value.codepoint}};
        } else if constexpr (std::is_same_v<T, plat::Scrolled>) {
          // GLFW: positive y is the wheel turned away from the user (scroll UP, the content moves
          // down) and positive x is scroll RIGHT. Ui's delta is the movement of the VIEW in screen
          // directions (positive: right / down), so y changes sign and x does not. The unit is
          // lines: see `toUiInput`.
          if (!std::isfinite(value.x) || !std::isfinite(value.y)) {
            return std::unexpected(
                makeError(PlatformUiError::invalid_scroll, op, "the scroll offset is not finite"));
          }
          const auto fx = static_cast<float>(value.x);
          const auto fy = static_cast<float>(value.y);
          if (!std::isfinite(fx) || !std::isfinite(fy)) {
            return std::unexpected(makeError(PlatformUiError::invalid_scroll, op,
                                             "the scroll offset overflows a float"));
          }
          return Out{ui::Scrolled{ui::Vec2{fx == 0.0F ? 0.0F : fx, fy == 0.0F ? 0.0F : -fy},
                                  ui::ScrollUnit::lines}};
        } else if constexpr (std::is_same_v<T, plat::FocusChanged>) {
          return Out{ui::WindowFocusChanged{value.focused}};
        } else {
          return Out{};
        }
      },
      event);
}

} // namespace terreate::integration::platform_ui
