#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <string>
#include <system_error>

namespace terreate::adapter::asset_freetype {
namespace {

class FreetypeErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.adapter.asset_freetype"; }
  std::string message(int value) const override {
    switch (static_cast<FreetypeError>(value)) {
    case FreetypeError::malformed_font:
      return "the font bytes are too short, truncated or corrupt";
    case FreetypeError::unsupported_container:
      return "the font container is not opened by this adapter";
    case FreetypeError::unsupported_font_kind:
      return "the face is not a scalable outline face";
    case FreetypeError::unsupported_glyph:
      return "the glyph cannot be represented";
    case FreetypeError::invalid_face_index:
      return "the face index is not a face of the font";
    case FreetypeError::container_mismatch:
      return "the declared container contradicts the font bytes";
    case FreetypeError::invalid_option:
      return "an option is not allowed";
    case FreetypeError::out_of_memory:
      return "an allocation failed or the backend memory budget was exceeded";
    case FreetypeError::limit_exceeded:
      return "a count of the font is above its limit";
    case FreetypeError::backend_failure:
      return "the font backend reported an error";
    case FreetypeError::backend_version_mismatch:
      return "the loaded FreeType is not the release the adapter was built with";
    case FreetypeError::invalid_rasterizer:
      return "the font rasterizer was moved from";
    }
    return "unknown FreeType adapter error";
  }
};

} // namespace

auto freetype_error_category() noexcept -> const std::error_category & {
  static const FreetypeErrorCategory category;
  return category;
}

auto make_error_code(FreetypeError error) noexcept -> std::error_code {
  return {static_cast<int>(error), freetype_error_category()};
}

auto defaultFreetypeLimits() noexcept -> FreetypeLimits { return FreetypeLimits{}; }

auto defaultRasterLimits() noexcept -> RasterLimits { return RasterLimits{}; }

} // namespace terreate::adapter::asset_freetype
