#include <terreate/asset/image_resize.hpp>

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

// Determinism notes (the full rules are in docs/architecture/asset.md, "Image resize"):
// every value is computed with IEEE binary64 operations (+, -, *, /, comparison, floor,
// ldexp, frexp, which are exactly specified), in a fixed order. No libm function whose
// result may differ between libraries (sin, cos, pow, exp, log) is called: the few
// transcendental functions needed are the fixed series below. The build must not
// contract a * b + c into an FMA (Asset is compiled with -ffp-contract=off on GCC and
// Clang) and must not use -ffast-math.

namespace terreate::asset {
namespace {

constexpr std::uint64_t kMaxDimension = 1ULL << 30; // keeps every index product below 2^63

class Sizes {
public:
  static constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
  static std::uint64_t mul(std::uint64_t a, std::uint64_t b) noexcept {
    if (a != 0 && b > kMax / a)
      return kMax;
    return a * b;
  }
  static std::uint64_t add(std::uint64_t a, std::uint64_t b) noexcept {
    return a > kMax - b ? kMax : a + b;
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned,
// which does not allocate.
Error makeError(ImageProcessError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

// ---- Deterministic elementary functions (basic IEEE operations only) ----

constexpr double kPi = 3.14159265358979323846;
constexpr double kLn2Hi = 6.93147180369123816490e-01;
constexpr double kLn2Lo = 1.90821492927058770002e-10;
constexpr double kLn2 = kLn2Hi + kLn2Lo;
constexpr double kInvLn2 = 1.44269504088896338700e+00;

// sin(pi * r) for |r| <= 0.5: the Maclaurin series of sin(t), t = pi * r, nested so
// that every step is one multiplication, one division by an integer and one subtraction.
double sinPiReduced(double r) noexcept {
  const double t = kPi * r;
  const double t2 = t * t;
  double s = 1.0;
  for (int k = 11; k >= 1; --k)
    s = 1.0 - (t2 / static_cast<double>((2 * k) * (2 * k + 1))) * s;
  return t * s;
}

// sin(pi * x) for x >= 0: exactly 0 at every integer.
double sinPi(double x) noexcept {
  const double n = std::floor(x + 0.5);
  const double r = x - n; // exact
  const double s = sinPiReduced(r);
  return (n - 2.0 * std::floor(n * 0.5)) != 0.0 ? -s : s;
}

// Natural logarithm of x > 0 (not subnormal): x = m * 2^e, m in [sqrt(.5), sqrt(2)),
// log m = 2 atanh((m - 1) / (m + 1)) as a series.
double detLog(double x) noexcept {
  int e = 0;
  double m = std::frexp(x, &e); // [0.5, 1)
  if (m < 0.70710678118654752440) {
    m *= 2.0;
    --e;
  }
  const double s = (m - 1.0) / (m + 1.0);
  const double s2 = s * s;
  double p = 0.0;
  for (int k = 12; k >= 0; --k)
    p = 1.0 / static_cast<double>(2 * k + 1) + s2 * p;
  return static_cast<double>(e) * kLn2 + 2.0 * s * p;
}

// e^y for |y| < 700: y = k ln2 + r, |r| <= 0.35, a Taylor series for e^r, then the exact
// scaling 2^k.
double detExp(double y) noexcept {
  const double k = std::floor(y * kInvLn2 + 0.5);
  const double r = (y - k * kLn2Hi) - k * kLn2Lo;
  double p = 1.0;
  for (int n = 18; n >= 1; --n)
    p = 1.0 + (r / static_cast<double>(n)) * p;
  return std::ldexp(p, static_cast<int>(k));
}

// x^y for x > 0 (0 for x == 0 and y > 0).
double detPow(double x, double y) noexcept {
  if (x <= 0.0)
    return 0.0;
  return detExp(y * detLog(x));
}

double srgbToLinear(double c) noexcept {
  return c <= 0.04045 ? c / 12.92 : detPow((c + 0.055) / 1.055, 2.4);
}

double linearToSrgb(double l) noexcept {
  return l <= 0.0031308 ? 12.92 * l : 1.055 * detPow(l, 1.0 / 2.4) - 0.055;
}

struct Decode {
  std::array<double, 256> srgb{};
  Decode() {
    for (std::size_t i = 0; i < srgb.size(); ++i)
      srgb[i] = srgbToLinear(static_cast<double>(i) / 255.0);
  }
};

// ---- Kernels ----

double triangle(double ax) noexcept { return ax < 1.0 ? 1.0 - ax : 0.0; }

double catmullRom(double ax) noexcept {
  if (ax < 1.0)
    return (((3.0 * ax - 5.0) * ax) * ax + 2.0) / 2.0;
  if (ax < 2.0)
    return ((((-ax + 5.0) * ax) - 8.0) * ax + 4.0) / 2.0;
  return 0.0;
}

double mitchell(double ax) noexcept {
  if (ax < 1.0)
    return (((21.0 * ax - 36.0) * ax) * ax + 16.0) / 18.0;
  if (ax < 2.0)
    return ((((-7.0 * ax + 36.0) * ax) - 60.0) * ax + 32.0) / 18.0;
  return 0.0;
}

double lanczos3(double ax) noexcept {
  if (ax == 0.0)
    return 1.0;
  if (ax >= 3.0)
    return 0.0;
  return 3.0 * sinPi(ax) * sinPi(ax / 3.0) / (kPi * kPi * ax * ax);
}

double radius(ResizeFilter filter) noexcept {
  switch (filter) {
  case ResizeFilter::triangle:
    return 1.0;
  case ResizeFilter::catmull_rom:
  case ResizeFilter::mitchell:
    return 2.0;
  case ResizeFilter::lanczos3:
    return 3.0;
  case ResizeFilter::nearest:
  case ResizeFilter::box:
    return 0.5;
  }
  return 0.5;
}

double kernel(ResizeFilter filter, double x) noexcept {
  const double ax = std::fabs(x);
  switch (filter) {
  case ResizeFilter::triangle:
    return triangle(ax);
  case ResizeFilter::catmull_rom:
    return catmullRom(ax);
  case ResizeFilter::mitchell:
    return mitchell(ax);
  case ResizeFilter::lanczos3:
    return lanczos3(ax);
  case ResizeFilter::nearest:
  case ResizeFilter::box:
    break;
  }
  return 0.0;
}

bool isKnown(ResizeFilter filter) noexcept {
  switch (filter) {
  case ResizeFilter::nearest:
  case ResizeFilter::box:
  case ResizeFilter::triangle:
  case ResizeFilter::catmull_rom:
  case ResizeFilter::mitchell:
  case ResizeFilter::lanczos3:
    return true;
  }
  return false;
}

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

template <std::uint32_t Max> std::uint32_t roundClamp(double x) noexcept {
  if (!(x > 0.0)) // also NaN
    return 0;
  const double rounded = std::floor(x + 0.5);
  return rounded >= static_cast<double>(Max) ? Max : static_cast<std::uint32_t>(rounded);
}

float toFloat(double x) noexcept {
  constexpr double limit = static_cast<double>(std::numeric_limits<float>::max());
  if (std::isnan(x))
    return std::numeric_limits<float>::quiet_NaN();
  if (x > limit)
    return std::numeric_limits<float>::infinity();
  if (x < -limit)
    return -std::numeric_limits<float>::infinity();
  return static_cast<float>(x);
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

  static const Decode decode;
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
