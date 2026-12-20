#ifndef TERREATE_INTEGRATION_PLATFORM_UI_PLATFORM_UI_ERROR_HPP
#define TERREATE_INTEGRATION_PLATFORM_UI_PLATFORM_UI_ERROR_HPP

#include <cstdint>
#include <system_error>

namespace terreate::integration::platform_ui {

/// The failures the Platform-Ui Integration reports (#300). Values start at 1; new values are
/// appended at the END. A failed call returns the error and nothing else.
enum class PlatformUiError : std::uint8_t {
  /// A `SurfaceMetrics` size is 0.
  invalid_metrics = 1,
  /// A cursor position is NaN or infinite, or does not fit a `float` after the conversion.
  invalid_cursor,
  /// An `InputAction` is not release, press or repeat, or a mouse button action is `repeat`.
  invalid_action,
  /// A mouse button number is negative or above 255.
  invalid_button,
  /// A `Scrolled` offset is NaN or infinite, or does not fit a `float`.
  invalid_scroll,
};

/// The category of PlatformUiError codes (name "terreate.integration.platform_ui").
[[nodiscard]] auto platform_ui_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a PlatformUiError.
[[nodiscard]] auto make_error_code(PlatformUiError error) noexcept -> std::error_code;

} // namespace terreate::integration::platform_ui

namespace std {
/// Lets PlatformUiError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::platform_ui::PlatformUiError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_PLATFORM_UI_PLATFORM_UI_ERROR_HPP
