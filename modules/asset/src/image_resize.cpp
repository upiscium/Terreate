#include <terreate/asset/image_resize.hpp>

#include "image_math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

// Determinism: see image_math.hpp and docs/architecture/asset.md, "Determinism of the CPU
// baseline".

namespace terreate::asset {
namespace {

constexpr std::uint64_t kMaxDimension = 1ULL << 30; // keeps every index product below 2^63

using namespace detail;

// ---- Taps ----

struct Tap {
  std::uint32_t index;
  double weight;
};

// The taps of every destination pixel of one axis, flattened: destination i owns
// taps[begin[i], begin[i + 1]), in increasing source order, normalized to sum 1.
struct AxisTaps {
  std::vector<Tap> taps;
  std::vector<std::size_t> begin;
};

struct AxisSize {
  std::uint32_t source;
  std::uint32_t target;
};

// An upper bound of the number of taps of one axis, for the memory limit.
std::uint64_t tapBound(const AxisSize &axis) noexcept {
  const std::uint64_t n = axis.source;
  const std::uint64_t m = axis.target;
  const std::uint64_t fs = n > m ? (n + m - 1) / m : 1;
  return Sizes::mul(m, Sizes::add(Sizes::mul(6, fs), 1));
}

void normalize(AxisTaps &axis, std::size_t first, std::size_t nearest) {
  double sum = 0.0;
  for (std::size_t k = first; k < axis.taps.size(); ++k)
    sum += axis.taps[k].weight;
  if (!(sum > 0.0)) { // not expected for the defined kernels; fall back to one tap
    axis.taps.resize(first);
    axis.taps.push_back({static_cast<std::uint32_t>(nearest), 1.0});
    return;
  }
  for (std::size_t k = first; k < axis.taps.size(); ++k)
    axis.taps[k].weight /= sum;
}

AxisTaps axisTaps(ResizeFilter filter, const AxisSize &axis_size) {
  const std::uint64_t n = axis_size.source;
  const std::uint64_t m = axis_size.target;
  AxisTaps axis;
  axis.begin.reserve(static_cast<std::size_t>(m) + 1);
  const double scale = static_cast<double>(n) / static_cast<double>(m);
  const double fs = std::max(1.0, scale);
  const double reach = radius(filter) * fs;
  for (std::uint64_t i = 0; i < m; ++i) {
    axis.begin.push_back(axis.taps.size());
    const std::size_t first_tap = axis.taps.size();
    // The source pixel containing the destination centre: floor((i + 0.5) * n / m).
    const std::uint64_t nearest = ((2 * i + 1) * n) / (2 * m);
    if (filter == ResizeFilter::nearest) {
      axis.taps.push_back({static_cast<std::uint32_t>(nearest), 1.0});
    } else if (filter == ResizeFilter::box) {
      // Exact overlap of [i*n/m, (i+1)*n/m) with source pixel [j, j+1), in units of 1/m.
      const std::uint64_t low = i * n;
      const std::uint64_t high = low + n;
      const std::uint64_t first = low / m;
      const std::uint64_t last = std::min<std::uint64_t>((high + m - 1) / m, n);
      for (std::uint64_t j = first; j < last; ++j) {
        const std::uint64_t a = std::max(low, j * m);
        const std::uint64_t b = std::min(high, (j + 1) * m);
        if (b > a)
          axis.taps.push_back({static_cast<std::uint32_t>(j), static_cast<double>(b - a)});
      }
      normalize(axis, first_tap, static_cast<std::size_t>(nearest));
    } else {
      // Source position of the destination centre: (i + 0.5) * n / m - 0.5, rounded once.
      const auto numerator =
          static_cast<std::int64_t>((2 * i + 1) * n) - static_cast<std::int64_t>(m);
      const double centre = static_cast<double>(numerator) / static_cast<double>(2 * m);
      const auto lo = static_cast<std::int64_t>(std::ceil(centre - reach));
      const auto hi = static_cast<std::int64_t>(std::floor(centre + reach));
      const std::int64_t last_index = static_cast<std::int64_t>(n) - 1;
      for (std::int64_t j = lo; j <= hi; ++j) {
        const double w = kernel(filter, (static_cast<double>(j) - centre) / fs);
        if (w == 0.0)
          continue;
        const std::int64_t clamped = std::clamp<std::int64_t>(j, 0, last_index);
        axis.taps.push_back({static_cast<std::uint32_t>(clamped), w});
      }
      normalize(axis, first_tap, static_cast<std::size_t>(nearest));
    }
  }
  axis.begin.push_back(axis.taps.size());
  return axis;
}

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
void load(const Pixel &p, const std::byte *at, Channels &out) noexcept {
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
void store(const Pixel &p, const Channels &sums, std::byte *at) noexcept {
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

struct SourceLevel {
  const std::byte *data;
  std::size_t row_pitch;
  std::uint32_t width;
  std::uint32_t height;
};

// Horizontal pass: source (width x height) into the double buffer (target width x height),
// `channels` doubles per pixel.
void horizontal(const Pixel &p, const SourceLevel &src, const AxisTaps &tx, double *inter,
                std::uint32_t target_width) {
  const std::size_t channels = p.channels;
  Channels acc{};
  Channels v{};
  for (std::uint32_t y = 0; y < src.height; ++y) {
    const std::byte *row = src.data + static_cast<std::size_t>(y) * src.row_pitch;
    for (std::uint32_t x = 0; x < target_width; ++x) {
      acc.fill(0.0);
      for (std::size_t k = tx.begin[x]; k < tx.begin[x + 1]; ++k) {
        load(p, row + static_cast<std::size_t>(tx.taps[k].index) * p.texel, v);
        const double w = tx.taps[k].weight;
        for (std::size_t c = 0; c < channels; ++c)
          acc[c] += w * v[c];
      }
      double *out = inter + (static_cast<std::size_t>(y) * target_width + x) * channels;
      for (std::size_t c = 0; c < channels; ++c)
        out[c] = acc[c];
    }
  }
}

// Vertical pass: the double buffer into the tightly packed destination level.
void vertical(const Pixel &p, const double *inter, std::uint32_t target_width, const AxisTaps &ty,
              std::uint32_t target_height, std::byte *dst) {
  const std::size_t channels = p.channels;
  Channels acc{};
  for (std::uint32_t y = 0; y < target_height; ++y) {
    for (std::uint32_t x = 0; x < target_width; ++x) {
      acc.fill(0.0);
      for (std::size_t k = ty.begin[y]; k < ty.begin[y + 1]; ++k) {
        const double *at =
            inter + (static_cast<std::size_t>(ty.taps[k].index) * target_width + x) * channels;
        const double w = ty.taps[k].weight;
        for (std::size_t c = 0; c < channels; ++c)
          acc[c] += w * at[c];
      }
      store(p, acc, dst);
      dst += p.texel;
    }
  }
}

} // namespace

auto resizeImage(const ImageData &image, const ResizeOptions &options)
    -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::resizeImage";
  if (auto valid = validate(image); !valid)
    return std::unexpected(std::move(valid.error()));
  if (!options.filter.has_value())
    return std::unexpected(
        makeError(ImageProcessError::filter_not_selected, op, "ResizeOptions::filter is empty"));
  const ResizeFilter filter = *options.filter;
  if (!isKnown(filter))
    return std::unexpected(makeError(ImageProcessError::invalid_filter, op,
                                     std::to_string(static_cast<unsigned>(filter))));
  if (options.width == 0 || options.height == 0)
    return std::unexpected(
        makeError(ImageProcessError::invalid_extent, op,
                  std::to_string(options.width) + "x" + std::to_string(options.height)));
  if (image.extent.depth != 1)
    return std::unexpected(makeError(ImageProcessError::unsupported_volume, op,
                                     "depth " + std::to_string(image.extent.depth)));
  if (auto size = checkImageSize(options.width, options.height, 1, options.limits); !size)
    return std::unexpected(std::move(size.error()));
  if (std::max({static_cast<std::uint64_t>(options.width),
                static_cast<std::uint64_t>(options.height),
                static_cast<std::uint64_t>(image.extent.width),
                static_cast<std::uint64_t>(image.extent.height)}) > kMaxDimension)
    return std::unexpected(
        makeError(ImageProcessError::size_overflow, op, "a dimension above 2^30"));

  const ImageExtent target{options.width, options.height, 1};
  auto layout = packedLayout(image.format, target, 1, image.array_layers);
  if (!layout)
    return std::unexpected(std::move(layout.error()));

  const bool straight = image.alpha == AlphaMode::straight;
  const std::size_t components = componentCount(image.format);
  if (components == 0 || components > 4)
    return std::unexpected(
        makeError(ImageProcessError::unsupported_format, op,
                  "pixel format " + std::to_string(static_cast<unsigned>(image.format))));
  const std::size_t colors = hasAlpha(image.format) ? 3 : components;
  const std::size_t channels = straight ? 2 * colors + 1 : components;

  // The temporary memory: the double intermediate image of the horizontal pass and the
  // tap tables (worst-case bound), checked before either is allocated.
  const std::uint64_t pixels =
      Sizes::mul(options.width, image.extent.height); // intermediate pixels
  const std::uint64_t inter_bytes = Sizes::mul(Sizes::mul(pixels, channels), sizeof(double));
  const std::uint64_t tap_bytes =
      Sizes::mul(Sizes::add(tapBound({image.extent.width, options.width}),
                            tapBound({image.extent.height, options.height})),
                 2 * sizeof(Tap)); // twice: container growth
  const std::uint64_t temporary = Sizes::add(inter_bytes, tap_bytes);
  if (temporary == Sizes::kMax || temporary > options.max_intermediate_bytes ||
      inter_bytes > std::numeric_limits<std::size_t>::max())
    return std::unexpected(makeError(ImageProcessError::intermediate_too_large, op,
                                     std::to_string(temporary) + " bytes, at most " +
                                         std::to_string(options.max_intermediate_bytes)));

  ImageData result;
  result.format = image.format;
  result.interpretation = image.interpretation;
  result.alpha = image.alpha;
  result.extent = target;
  result.array_layers = image.array_layers;
  result.mip_levels = 1;
  result.custom = image.custom;
  result.unsupported = image.unsupported;
  result.data.resize(layout->byte_size);
  result.subresources = std::move(layout->subresources);

  const Decode &decode = srgbDecodeTable();
  Pixel pixel;
  pixel.components = components;
  pixel.component_size = componentSize(image.format);
  pixel.texel = byteSize(image.format);
  pixel.max = pixel.component_size == 1 ? 255.0 : 65535.0;
  pixel.decode_srgb =
      image.interpretation == ColorInterpretation::srgb && !options.filter_in_stored_space;
  pixel.colors = colors;
  pixel.straight = straight;
  pixel.renormalize = options.renormalize_normals &&
                      image.interpretation == ColorInterpretation::normal_map && components >= 3;
  pixel.channels = channels;
  pixel.lut = &decode;

  const AxisTaps tx = axisTaps(filter, {image.extent.width, options.width});
  const AxisTaps ty = axisTaps(filter, {image.extent.height, options.height});
  std::vector<double> inter(static_cast<std::size_t>(inter_bytes / sizeof(double)));

  for (std::uint32_t layer = 0; layer < image.array_layers; ++layer) {
    const ImageSubresource *base = image.find(0, layer);
    const ImageSubresource &to = *result.find(0, layer);
    const SourceLevel source{image.data.data() + base->offset, base->row_pitch, image.extent.width,
                             image.extent.height};
    horizontal(pixel, source, tx, inter.data(), options.width);
    vertical(pixel, inter.data(), options.width, ty, options.height,
             result.data.data() + to.offset);
  }
  if (auto valid = validate(result); !valid)
    return std::unexpected(std::move(valid.error()));
  return result;
}

} // namespace terreate::asset
