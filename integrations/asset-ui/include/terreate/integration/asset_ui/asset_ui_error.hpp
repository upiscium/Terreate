#ifndef TERREATE_INTEGRATION_ASSET_UI_ASSET_UI_ERROR_HPP
#define TERREATE_INTEGRATION_ASSET_UI_ASSET_UI_ERROR_HPP

#include <cstdint>
#include <system_error>

namespace terreate::integration::asset_ui {

/// The failures the Asset-Ui Integration itself reports (#590). Values start at 1; new values are
/// appended at the END. Errors of Asset (`TextShapeError`, `FontError`: an invalid option, a
/// break list or a shaped result that does not hold) are returned UNCHANGED, with their own
/// category, so the cause stays visible; Ui's own errors are never produced here.
enum class AssetUiError : std::uint8_t {
  /// The table has no entry for the node that was measured or laid out.
  missing_text = 1,
  /// An entry is unusable: its kind is not a named `TextKind`, or it lacks a required pointer
  /// (the shaped result, the font set).
  invalid_source,
  /// The table is not sorted by node index or names a node twice.
  unsorted_table,
  /// An available width is NaN or negative, or a rectangle is not finite or has `max < min`.
  invalid_width,
  /// A `RectWidth` is not a named value.
  invalid_option,
  /// There is no measure record for the node (never measured through the `RecordingMeasurer`, or
  /// its
  /// index is outside the record table).
  missing_record,
};

/// The category of AssetUiError codes (name "terreate.integration.asset_ui").
[[nodiscard]] auto asset_ui_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of an AssetUiError.
[[nodiscard]] auto make_error_code(AssetUiError error) noexcept -> std::error_code;

} // namespace terreate::integration::asset_ui

namespace std {
/// Lets AssetUiError convert to std::error_code.
template <> struct is_error_code_enum<terreate::integration::asset_ui::AssetUiError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_UI_ASSET_UI_ERROR_HPP
