#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

#include <string>
#include <system_error>

namespace terreate::adapter::asset_harfbuzz {
namespace {

class HarfbuzzErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.asset_harfbuzz"; }
  std::string message(int value) const override {
    switch (static_cast<HarfbuzzError>(value)) {
    case HarfbuzzError::malformed_font:
      return "the font bytes are too short, truncated or corrupt";
    case HarfbuzzError::unsupported_container:
      return "the font container is not opened by this adapter";
    case HarfbuzzError::invalid_face_index:
      return "the face index is not a face of the font";
    case HarfbuzzError::container_mismatch:
      return "the declared container contradicts the font bytes";
    case HarfbuzzError::invalid_option:
      return "an option is not allowed";
    case HarfbuzzError::out_of_memory:
      return "an allocation failed";
    case HarfbuzzError::limit_exceeded:
      return "a count is above a limit of the shaper";
    case HarfbuzzError::backend_failure:
      return "the shaping backend reported a failure";
    case HarfbuzzError::unrepresentable_output:
      return "the shaper produced a glyph the shaping contract cannot express";
    case HarfbuzzError::backend_version_mismatch:
      return "the loaded HarfBuzz is older than the release the adapter needs";
    case HarfbuzzError::invalid_shaper:
      return "the HarfBuzz shaper was moved from";
    }
    return "unknown HarfBuzz adapter error";
  }
};

} // namespace

auto harfbuzz_error_category() noexcept -> const std::error_category & {
  static const HarfbuzzErrorCategory category;
  return category;
}

auto make_error_code(HarfbuzzError error) noexcept -> std::error_code {
  return {static_cast<int>(error), harfbuzz_error_category()};
}

auto defaultHarfbuzzLimits() noexcept -> HarfbuzzLimits { return HarfbuzzLimits{}; }

} // namespace terreate::adapter::asset_harfbuzz
