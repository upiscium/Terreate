// Hand-made glyph atlases with a known pixel pattern for the glyph atlas upload tests (#344,
// part 2): the CPU plan test and the GPU upload test build the same atlases and compute the same
// expected bytes, so a page, a row or a channel that goes to the wrong place is seen.
//
// The pattern of a texel depends on (page, row, column, component) so that no two pages, rows,
// columns or channels of a test atlas agree. 8-bit values are in 1..251 (never 0 and never 255, so
// an expanded alpha of 255 and a cleared background of 0 cannot be mistaken for data); float values
// are exactly representable and finite.
#ifndef TERREATE_TESTS_GLYPH_ATLAS_FIXTURE_HPP
#define TERREATE_TESTS_GLYPH_ATLAS_FIXTURE_HPP

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/image_data.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace glyph_fixture {
namespace asset = terreate::asset;

/// One atlas to build. Every member is named at the use site.
struct AtlasSpec {
  asset::GlyphRasterKind kind = asset::GlyphRasterKind::coverage;
  asset::PixelFormat format = asset::PixelFormat::r8;
  asset::ColorInterpretation interpretation = asset::ColorInterpretation::linear;
  asset::AlphaMode alpha = asset::AlphaMode::none;
  std::uint32_t pages = 1;
  std::uint32_t width = 8;
  std::uint32_t height = 6;
  /// Bytes added to every row of every page (a padded pitch the plan must remove).
  std::size_t pad = 0;
};

/// The value of component `c` of the texel (`x`, `y`) of page `page`, as a float in 0..1 for 8-bit
/// data: byte / 255 is what a UNORM sampler returns for it.
struct TexelId {
  std::uint32_t page = 0;
  std::uint32_t y = 0;
  std::uint32_t x = 0;
  std::uint32_t c = 0;
};

inline std::uint8_t patternByte(const TexelId &id) {
  const std::uint64_t v = 1ULL + id.page * 53ULL + id.y * 17ULL + id.x * 7ULL + id.c * 29ULL;
  return static_cast<std::uint8_t>(1U + v % 251U);
}

inline float patternFloat(const TexelId &id) {
  return static_cast<float>(id.page) * 100.0F + static_cast<float>(id.y) * 10.0F +
         static_cast<float>(id.x) + static_cast<float>(id.c) * 0.25F + 0.125F;
}

/// The bytes of one texel of `format`.
inline std::vector<std::byte> texelBytes(asset::PixelFormat format, TexelId id) {
  const std::size_t components = asset::componentCount(format);
  std::vector<std::byte> bytes(asset::byteSize(format));
  for (std::size_t c = 0; c < components; ++c) {
    id.c = static_cast<std::uint32_t>(c);
    if (asset::isFloat(format)) {
      const float value = patternFloat(id);
      std::memcpy(bytes.data() + c * sizeof(float), &value, sizeof(float));
    } else {
      bytes[c] = static_cast<std::byte>(patternByte(id));
    }
  }
  return bytes;
}

/// One page of the pattern: `pad` bytes after every row, filled with 0xEE (never data).
inline asset::ImageData makePage(const AtlasSpec &spec, std::uint32_t page) {
  asset::ImageData image;
  image.format = spec.format;
  image.interpretation = spec.interpretation;
  image.alpha = spec.alpha;
  image.extent = {spec.width, spec.height, 1};
  const std::size_t texel = asset::byteSize(spec.format);
  const std::size_t pitch = static_cast<std::size_t>(spec.width) * texel + spec.pad;
  image.data.assign(pitch * spec.height, std::byte{0xEE});
  for (std::uint32_t y = 0; y < spec.height; ++y) {
    for (std::uint32_t x = 0; x < spec.width; ++x) {
      const auto bytes = texelBytes(spec.format, {page, y, x, 0});
      std::memcpy(image.data.data() + y * pitch + static_cast<std::size_t>(x) * texel, bytes.data(),
                  texel);
    }
  }
  image.subresources.push_back({0, 0, 0, pitch, pitch * spec.height});
  return image;
}

inline bool isDistanceField(asset::GlyphRasterKind kind) {
  return asset::isDistanceFieldKind(kind);
}

/// The distance field info of the test atlases: signed, range 4, baked at 32 px per em.
inline asset::DistanceFieldInfo defaultField() {
  return {.range_px = 4.0F, .em_pixels = 32.0F, .is_signed = true, .edge_value = 0.5F, .pad_px = 1};
}

/// A valid atlas of `spec`: every page has one entry that covers it with a one pixel border of
/// padding, so the content is `width - 2` by `height - 2`.
inline asset::GlyphAtlas makeAtlas(const AtlasSpec &spec) {
  asset::GlyphAtlas atlas;
  atlas.kind = spec.kind;
  atlas.page_extent = {spec.width, spec.height};
  if (isDistanceField(spec.kind))
    atlas.df = defaultField();
  const std::uint32_t em_q6 = isDistanceField(spec.kind) ? 2048U : 1024U;
  for (std::uint32_t page = 0; page < spec.pages; ++page) {
    atlas.pages.push_back(makePage(spec, page));
    asset::GlyphAtlasEntry entry;
    entry.raster = {{asset::FontId{1}, asset::GlyphId{page + 1}}, spec.kind, em_q6};
    entry.rect = {0, 0, spec.width, spec.height};
    entry.content = {1, 1, spec.width - 2, spec.height - 2};
    entry.page = page;
    atlas.entries.push_back(entry);
  }
  return atlas;
}

} // namespace glyph_fixture

#endif // TERREATE_TESTS_GLYPH_ATLAS_FIXTURE_HPP
