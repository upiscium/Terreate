#include <terreate/integration/asset_ui/asset_ui_error.hpp>

#include <string>

namespace terreate::integration::asset_ui {
namespace {

class AssetUiErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.integration.asset_ui"; }
  std::string message(int value) const override {
    switch (static_cast<AssetUiError>(value)) {
    case AssetUiError::missing_text:
      return "the text table has no entry for the node";
    case AssetUiError::invalid_source:
      return "a text source has an invalid kind or a missing required pointer";
    case AssetUiError::unsorted_table:
      return "the text table is not strictly ascending by node index";
    case AssetUiError::invalid_width:
      return "a width is NaN or negative, or a rectangle is not a finite rectangle";
    case AssetUiError::invalid_option:
      return "an enumeration value is not a named value";
    case AssetUiError::missing_record:
      return "the node has no measure record";
    }
    return "unknown asset-ui error";
  }
};

} // namespace

auto asset_ui_error_category() noexcept -> const std::error_category & {
  static const AssetUiErrorCategory category;
  return category;
}

auto make_error_code(AssetUiError error) noexcept -> std::error_code {
  return {static_cast<int>(error), asset_ui_error_category()};
}

} // namespace terreate::integration::asset_ui
