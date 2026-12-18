#include <terreate/adapter/asset_icu/line_break.hpp>

#include <string>
#include <system_error>

namespace terreate::adapter::asset_icu {
namespace {

class IcuErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.asset_icu"; }
  std::string message(int value) const override {
    switch (static_cast<IcuError>(value)) {
    case IcuError::invalid_option:
      return "an option is not allowed";
    case IcuError::out_of_memory:
      return "an allocation failed";
    case IcuError::backend_failure:
      return "ICU reported a failure";
    case IcuError::backend_version_mismatch:
      return "the loaded ICU is older than the release the adapter was built with";
    }
    return "unknown ICU adapter error";
  }
};

} // namespace

auto icu_error_category() noexcept -> const std::error_category & {
  static const IcuErrorCategory category;
  return category;
}

auto make_error_code(IcuError error) noexcept -> std::error_code {
  return {static_cast<int>(error), icu_error_category()};
}

} // namespace terreate::adapter::asset_icu
