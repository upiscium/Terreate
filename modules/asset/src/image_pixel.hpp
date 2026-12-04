#ifndef TERREATE_ASSET_IMAGE_PIXEL_HPP
#define TERREATE_ASSET_IMAGE_PIXEL_HPP

// Private to the Asset library (not installed): how the filtering processing functions (resize,
// cubemap sampling; #324) read a pixel into working channels and write the filtered channels back.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <terreate/asset/image_data.hpp>

#include "image_math.hpp"

namespace terreate::asset::detail {

// ---- Pixels ----

constexpr std::size_t kMaxChannels = 7;
using Channels = std::array<double, kMaxChannels>;

// How one image is read and written during filtering.
struct Pixel {
  std::size_t components = 0;
  std::size_t component_size = 0;
  std::size_t texel = 0;
  double max = 0;           // integer maximum (255 or 65535); unused for floats
  bool decode_srgb = false; // color components are sRGB-encoded and filtered linearly
  std::size_t colors = 0;   // number of color components (alpha excluded for rgba)
  bool straight = false;    // alpha weights the colors
  bool renormalize = false;
  std::size_t channels = 0; // working channels per pixel
  const Decode *lut = nullptr;
};

// Reads one pixel into working channels. Without straight alpha the channels are the
// components. With it: [0, colors) color * alpha, [colors] alpha, then the plain colors.
inline void load(const Pixel &p, const std::byte *at, Channels &out) noexcept {
  std::array<double, 4> v{};
  for (std::size_t c = 0; c < p.components; ++c) {
    const std::byte *src = at + c * p.component_size;
    double value = 0;
    if (p.component_size == 1) {
      const auto raw = static_cast<std::uint8_t>(*src);
      value = (p.decode_srgb && c < p.colors) ? p.lut->srgb[raw] : static_cast<double>(raw);
    } else if (p.component_size == 2) {
      std::uint16_t raw = 0;
      std::memcpy(&raw, src, sizeof raw);
      value = static_cast<double>(raw);
    } else {
      float raw = 0;
      std::memcpy(&raw, src, sizeof raw);
      value = static_cast<double>(raw);
    }
    v[c] = value;
  }
  if (p.straight) {
    const double a = v[3];
    for (std::size_t c = 0; c < p.colors; ++c) {
      out[c] = v[c] * a;
      out[p.colors + 1 + c] = v[c];
    }
    out[p.colors] = a;
  } else {
    for (std::size_t c = 0; c < p.components; ++c)
      out[c] = v[c];
  }
}

// Writes the filtered working channels as one pixel.
inline void store(const Pixel &p, const Channels &sums, std::byte *at) noexcept {
  std::array<double, 4> v{};
  if (p.straight) {
    const double a = sums[p.colors];
    for (std::size_t c = 0; c < p.colors; ++c)
      v[c] = a > 0.0 ? sums[c] / a : sums[p.colors + 1 + c];
    v[3] = a;
  } else {
    for (std::size_t c = 0; c < p.components; ++c)
      v[c] = sums[c];
  }
  if (p.renormalize) {
    const double half = p.max / 2.0;
    const double x = v[0] - half;
    const double y = v[1] - half;
    const double z = v[2] - half;
    const double length = std::sqrt(x * x + y * y + z * z);
    if (length >= 1e-6) {
      const double scale = half / length;
      v[0] = x * scale + half;
      v[1] = y * scale + half;
      v[2] = z * scale + half;
    }
  }
  for (std::size_t c = 0; c < p.components; ++c) {
    std::byte *dst = at + c * p.component_size;
    if (p.component_size == 1) {
      const double value = (p.decode_srgb && c < p.colors) ? linearToSrgb(v[c]) * 255.0 : v[c];
      *dst = static_cast<std::byte>(roundClamp<255>(value));
    } else if (p.component_size == 2) {
      const auto raw = static_cast<std::uint16_t>(roundClamp<65535>(v[c]));
      std::memcpy(dst, &raw, sizeof raw);
    } else {
      const float raw = toFloat(v[c]);
      std::memcpy(dst, &raw, sizeof raw);
    }
  }
}

// The working description of an image for filtering: `filter_in_stored_space` keeps sRGB codes
// as plain numbers, `renormalize_normals` renormalizes normal maps with three components.
inline Pixel makePixel(const ImageData &image, bool filter_in_stored_space,
                       bool renormalize_normals) noexcept {
  Pixel pixel;
  pixel.components = componentCount(image.format);
  pixel.component_size = componentSize(image.format);
  pixel.texel = byteSize(image.format);
  pixel.max = pixel.component_size == 1 ? 255.0 : 65535.0;
  pixel.decode_srgb = image.interpretation == ColorInterpretation::srgb && !filter_in_stored_space;
  pixel.colors = hasAlpha(image.format) ? 3 : pixel.components;
  pixel.straight = image.alpha == AlphaMode::straight;
  pixel.renormalize = renormalize_normals &&
                      image.interpretation == ColorInterpretation::normal_map &&
                      pixel.components >= 3;
  pixel.channels = pixel.straight ? 2 * pixel.colors + 1 : pixel.components;
  pixel.lut = &srgbDecodeTable();
  return pixel;
}

} // namespace terreate::asset::detail

#endif // TERREATE_ASSET_IMAGE_PIXEL_HPP
