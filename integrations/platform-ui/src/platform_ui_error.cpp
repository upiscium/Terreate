#include <terreate/integration/platform_ui/platform_ui_error.hpp>

#include <string>

namespace terreate::integration::platform_ui {
namespace {

class PlatformUiErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.integration.platform_ui"; }
  std::string message(int value) const override {
    switch (static_cast<PlatformUiError>(value)) {
    case PlatformUiError::invalid_metrics:
      return "a window or framebuffer size is 0";
    case PlatformUiError::invalid_cursor:
      return "a cursor position is NaN, infinite or too large after the conversion";
    case PlatformUiError::invalid_action:
      return "an input action is not release, press or repeat (or a button repeats)";
    case PlatformUiError::invalid_button:
      return "a mouse button number is negative or above 255";
    case PlatformUiError::invalid_scroll:
      return "a scroll offset is NaN, infinite or too large for a float";
    }
    return "unknown platform-ui error";
  }
};

} // namespace

auto platform_ui_error_category() noexcept -> const std::error_category & {
  static const PlatformUiErrorCategory category;
  return category;
}

auto make_error_code(PlatformUiError error) noexcept -> std::error_code {
  return {static_cast<int>(error), platform_ui_error_category()};
}

} // namespace terreate::integration::platform_ui
