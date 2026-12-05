#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <cstddef>
#include <cstdint>
#include <new>
#include <string>

namespace terreate::adapter::asset_freetype {
namespace {

auto readBe32(asset::ByteView bytes, std::size_t offset) -> std::uint32_t {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    value =
        (value << 8U) | static_cast<std::uint32_t>(std::to_integer<unsigned>(bytes[offset + i]));
  }
  return value;
}

constexpr std::uint32_t magic_truetype = 0x00010000U;
constexpr std::uint32_t magic_true = 0x74727565U;  // 'true'
constexpr std::uint32_t magic_otto = 0x4F54544FU;  // 'OTTO'
constexpr std::uint32_t magic_ttcf = 0x74746366U;  // 'ttcf'
constexpr std::uint32_t magic_woff = 0x774F4646U;  // 'wOFF'
constexpr std::uint32_t magic_woff2 = 0x774F4632U; // 'wOF2'

} // namespace

auto inspectFontContainer(asset::ByteView bytes) -> terreate::Result<FontContainerInfo> {
  const auto fail = [](const char *detail) {
    try {
      return terreate::Error{make_error_code(FreetypeError::malformed_font), "inspectFontContainer",
                             detail};
    } catch (const std::bad_alloc &) {
      return terreate::Error{make_error_code(FreetypeError::malformed_font)};
    }
  };
  if (bytes.size() < 4) {
    return std::unexpected(fail("fewer than 4 bytes: no font signature"));
  }
  const std::uint32_t magic = readBe32(bytes, 0);
  FontContainerInfo info;
  switch (magic) {
  case magic_truetype:
  case magic_true:
    info.container = asset::FontContainer::ttf;
    info.face_count = 1;
    break;
  case magic_otto:
    info.container = asset::FontContainer::otf;
    info.face_count = 1;
    break;
  case magic_woff:
    info.container = asset::FontContainer::woff;
    info.face_count = 1;
    break;
  case magic_woff2:
    info.container = asset::FontContainer::woff2;
    info.face_count = 1;
    break;
  case magic_ttcf: {
    // tag, version (u32), numFonts (u32)
    if (bytes.size() < 12) {
      return std::unexpected(fail("a font collection header needs 12 bytes"));
    }
    info.container = asset::FontContainer::ttc;
    info.face_count = readBe32(bytes, 8);
    if (info.face_count == 0) {
      return std::unexpected(fail("a font collection announces 0 faces"));
    }
    break;
  }
  default:
    break;
  }
  return info;
}

} // namespace terreate::adapter::asset_freetype
