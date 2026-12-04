#include <terreate/asset/image_convert.hpp>

#include "image_math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

// Determinism: see image_math.hpp and docs/architecture/asset.md, "Determinism of the CPU
// baseline".

namespace terreate::asset {
namespace {

using namespace detail;

bool isKnown(PixelFormat format) noexcept {
  switch (format) {
  case PixelFormat::r8:
  case PixelFormat::rg8:
  case PixelFormat::rgb8:
  case PixelFormat::rgba8:
  case PixelFormat::r16:
  case PixelFormat::rg16:
  case PixelFormat::rgba16:
  case PixelFormat::r32f:
  case PixelFormat::rg32f:
  case PixelFormat::rgba32f:
    return true;
  }
  return false;
}

bool isKnown(ColorInterpretation interpretation) noexcept {
  switch (interpretation) {
  case ColorInterpretation::srgb:
  case ColorInterpretation::linear:
  case ColorInterpretation::normal_map:
    return true;
  }
  return false;
}

bool isKnown(AlphaMode alpha) noexcept {
  switch (alpha) {
  case AlphaMode::none:
  case AlphaMode::straight:
  case AlphaMode::premultiplied:
    return true;
  }
  return false;
}

bool isKnown(AddedColor fill) noexcept {
  switch (fill) {
  case AddedColor::zero:
  case AddedColor::copy_red:
    return true;
  }
  return false;
}

enum class AlphaOp : std::uint8_t { none, premultiply, unpremultiply };

// What happens to a pixel, fixed before the loop.
struct Plan {
  std::size_t src_components = 0;
  std::size_t src_size = 0; // bytes per component: 1, 2 or 4
  std::size_t src_texel = 0;
  std::size_t src_colors = 0; // color components (alpha excluded for rgba)
  std::size_t dst_components = 0;
  std::size_t dst_size = 0;
  std::size_t dst_texel = 0;
  std::size_t dst_colors = 0;
  bool decode = false; // source colors are sRGB codes that are decoded to linear
  bool encode = false; // target colors are sRGB codes that are encoded from linear
  AlphaOp alpha_op = AlphaOp::none;
  AddedColor fill = AddedColor::zero;
  const Decode *lut = nullptr;
};

double loadComponent(const Plan &p, const std::byte *at, std::size_t c) noexcept {
  const std::byte *src = at + c * p.src_size;
  if (p.src_size == 1) {
    const auto raw = static_cast<std::uint8_t>(*src);
    return (p.decode && c < p.src_colors) ? p.lut->srgb[raw] : static_cast<double>(raw) / 255.0;
  }
  if (p.src_size == 2) {
    std::uint16_t raw = 0;
    std::memcpy(&raw, src, sizeof raw);
    return static_cast<double>(raw) / 65535.0;
  }
  float raw = 0;
  std::memcpy(&raw, src, sizeof raw);
  return static_cast<double>(raw);
}

// Clamps to [0, 1]; NaN becomes 0.
double clamp01(double x) noexcept {
  if (!(x > 0.0))
    return 0.0;
  return x > 1.0 ? 1.0 : x;
}

// Stores one 0..1 value as a component of the target format.
void storeComponent(const Plan &p, double value, std::byte *dst) noexcept {
  if (p.dst_size == 1) {
    *dst = static_cast<std::byte>(roundClamp<255>(value * 255.0));
  } else if (p.dst_size == 2) {
    const auto raw = static_cast<std::uint16_t>(roundClamp<65535>(value * 65535.0));
    std::memcpy(dst, &raw, sizeof raw);
  } else {
    const float raw = toFloat(value);
    std::memcpy(dst, &raw, sizeof raw);
  }
}

void convertPixel(const Plan &p, const std::byte *in, std::byte *out) noexcept {
  std::array<double, 4> v{};
  for (std::size_t c = 0; c < p.src_components; ++c)
    v[c] = loadComponent(p, in, c);
  if (p.alpha_op != AlphaOp::none) {
    const double a = v[3];
    for (std::size_t c = 0; c < 3; ++c) {
      if (a == 0.0)
        v[c] = 0.0;
      else
        v[c] = p.alpha_op == AlphaOp::premultiply ? v[c] * a : v[c] / a;
    }
  }
  for (std::size_t t = 0; t < p.dst_components; ++t) {
    std::byte *dst = out + t * p.dst_size;
    if (t < p.src_components) {
      double value = v[t];
      if (p.encode && t < p.dst_colors) {
        // sRGB codes are 8 bit: clamp the linear value, encode, store as a code.
        value = linearToSrgb(clamp01(value));
      }
      storeComponent(p, value, dst);
    } else if (t == 3) {
      storeComponent(p, 1.0, dst); // an added alpha component is the maximum
    } else if (p.fill == AddedColor::copy_red) {
      std::memcpy(dst, out, p.dst_size);
    } else {
      storeComponent(p, 0.0, dst);
    }
  }
}

} // namespace

auto convertImage(const ImageData &image, const ConvertOptions &options)
    -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::convertImage";
  if (auto valid = validate(image); !valid)
    return std::unexpected(std::move(valid.error()));
  if (!options.format.has_value())
    return std::unexpected(
        makeError(ImageProcessError::format_not_selected, op, "ConvertOptions::format is empty"));
  const PixelFormat format = *options.format;
  if (!isKnown(format))
    return std::unexpected(
        makeError(ImageProcessError::invalid_target, op,
                  "pixel format " + std::to_string(static_cast<unsigned>(format))));
  const ColorInterpretation interpretation = options.interpretation.value_or(image.interpretation);
  if (!isKnown(interpretation))
    return std::unexpected(
        makeError(ImageProcessError::invalid_target, op,
                  "interpretation " + std::to_string(static_cast<unsigned>(interpretation))));
  AlphaMode alpha = options.alpha.value_or(image.alpha);
  if (!options.alpha.has_value() && !hasAlpha(format))
    alpha = AlphaMode::none;
  if (!isKnown(alpha))
    return std::unexpected(makeError(ImageProcessError::invalid_target, op,
                                     "alpha mode " + std::to_string(static_cast<unsigned>(alpha))));

  if ((image.interpretation == ColorInterpretation::normal_map) !=
      (interpretation == ColorInterpretation::normal_map))
    return std::unexpected(
        makeError(ImageProcessError::unsupported_conversion, op,
                  "conversion between normal_map and another interpretation is not defined"));

  // A target that validate would refuse is never produced.
  {
    ImageData probe;
    probe.format = format;
    probe.interpretation = interpretation;
    probe.alpha = alpha;
    probe.extent = {1, 1, 1};
    auto layout = packedLayout(format, probe.extent, 1, 1);
    if (!layout)
      return std::unexpected(std::move(layout.error()));
    probe.data.resize(layout->byte_size);
    probe.subresources = std::move(layout->subresources);
    if (auto valid = validate(probe); !valid)
      return std::unexpected(
          makeError(ImageProcessError::unsupported_format, op,
                    "the target combination is not valid: " + valid.error().code().message()));
  }

  const std::size_t src_components = componentCount(image.format);
  const std::size_t dst_components = componentCount(format);
  const bool adds = dst_components > src_components;
  if (adds && !options.added_color.has_value())
    return std::unexpected(makeError(ImageProcessError::fill_not_selected, op,
                                     "the target has more components than the source"));
  if (options.added_color.has_value() && !isKnown(*options.added_color))
    return std::unexpected(
        makeError(ImageProcessError::invalid_fill, op,
                  "fill " + std::to_string(static_cast<unsigned>(*options.added_color))));

  auto layout = packedLayout(format, image.extent, image.mip_levels, image.array_layers);
  if (!layout)
    return std::unexpected(std::move(layout.error()));
  if (static_cast<std::uint64_t>(layout->byte_size) > options.max_output_bytes)
    return std::unexpected(makeError(ImageProcessError::output_too_large, op,
                                     std::to_string(layout->byte_size) + " bytes, at most " +
                                         std::to_string(options.max_output_bytes)));

  const bool src_srgb = image.interpretation == ColorInterpretation::srgb;
  const bool dst_srgb = interpretation == ColorInterpretation::srgb;
  Plan plan;
  if (image.alpha == AlphaMode::straight && alpha == AlphaMode::premultiplied)
    plan.alpha_op = AlphaOp::premultiply;
  else if (image.alpha == AlphaMode::premultiplied && alpha == AlphaMode::straight)
    plan.alpha_op = AlphaOp::unpremultiply;
  const bool arithmetic = plan.alpha_op != AlphaOp::none;
  plan.decode = src_srgb && (!dst_srgb || arithmetic);
  plan.encode = dst_srgb && (!src_srgb || arithmetic);
  plan.src_components = src_components;
  plan.src_size = componentSize(image.format);
  plan.src_texel = byteSize(image.format);
  plan.src_colors = hasAlpha(image.format) ? 3 : src_components;
  plan.dst_components = dst_components;
  plan.dst_size = componentSize(format);
  plan.dst_texel = byteSize(format);
  plan.dst_colors = hasAlpha(format) ? 3 : dst_components;
  plan.fill = options.added_color.value_or(AddedColor::zero);
  plan.lut = &srgbDecodeTable();
  // The same format and no change of values: rows are copied byte for byte.
  const bool copy_rows = format == image.format && !plan.decode && !plan.encode && !arithmetic;

  ImageData result;
  result.format = format;
  result.interpretation = interpretation;
  result.alpha = alpha;
  result.extent = image.extent;
  result.array_layers = image.array_layers;
  result.mip_levels = image.mip_levels;
  result.custom = image.custom;
  result.unsupported = image.unsupported;
  result.data.resize(layout->byte_size);
  result.subresources = std::move(layout->subresources);

  for (std::uint32_t layer = 0; layer < image.array_layers; ++layer) {
    for (std::uint32_t mip = 0; mip < image.mip_levels; ++mip) {
      const ImageSubresource *from = image.find(mip, layer);
      const ImageSubresource *to = result.find(mip, layer);
      const ImageExtent size = image.mipExtent(mip);
      for (std::uint32_t z = 0; z < size.depth; ++z) {
        for (std::uint32_t y = 0; y < size.height; ++y) {
          const std::byte *in = image.data.data() + from->offset +
                                static_cast<std::size_t>(z) * from->slice_pitch +
                                static_cast<std::size_t>(y) * from->row_pitch;
          std::byte *out = result.data.data() + to->offset +
                           static_cast<std::size_t>(z) * to->slice_pitch +
                           static_cast<std::size_t>(y) * to->row_pitch;
          if (copy_rows) {
            std::memcpy(out, in, static_cast<std::size_t>(size.width) * plan.dst_texel);
            continue;
          }
          for (std::uint32_t x = 0; x < size.width; ++x) {
            convertPixel(plan, in, out);
            in += plan.src_texel;
            out += plan.dst_texel;
          }
        }
      }
    }
  }
  if (auto valid = validate(result); !valid)
    return std::unexpected(std::move(valid.error()));
  return result;
}

} // namespace terreate::asset
