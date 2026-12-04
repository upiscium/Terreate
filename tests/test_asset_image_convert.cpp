// #324: CPU pixel/texture format conversion of Asset. This test links Terreate::Asset alone; it
// needs no Vulkan, no Graphics, no Platform, no display and no OS- or linker-specific mechanism.
// The expected values below were computed by hand (or, where marked, with an independent
// calculation using libm) from the rules documented in image_convert.hpp and
// docs/architecture/asset.md "Format conversion".
#include <terreate/asset/image_convert.hpp>
#include <terreate/asset/mip_chain.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.image_convert";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Asset public headers must not pull in Vulkan or GLFW"
#endif
static_assert(std::is_error_code_enum_v<ImageProcessError>);

using Bytes = std::vector<std::uint8_t>;
using U16 = std::vector<std::uint16_t>;
using F32 = std::vector<float>;

constexpr auto kSrgb = ColorInterpretation::srgb;
constexpr auto kLinear = ColorInterpretation::linear;
constexpr auto kNormal = ColorInterpretation::normal_map;

// A valid, tightly packed single-level image whose pixels are `values`.
template <typename T>
ImageData make(PixelFormat format, ColorInterpretation interpretation, AlphaMode alpha,
               ImageExtent extent, const std::vector<T> &values, std::uint32_t layers = 1) {
  ImageData image;
  image.format = format;
  image.interpretation = interpretation;
  image.alpha = alpha;
  image.extent = extent;
  image.array_layers = layers;
  auto layout = terreate::unwrap(packedLayout(format, extent, 1, layers));
  image.data.resize(layout.byte_size);
  if (values.size() * sizeof(T) != layout.byte_size)
    std::fprintf(stderr, "%s: bad fixture: %zu bytes for %zu\n", test_name,
                 values.size() * sizeof(T), layout.byte_size);
  std::memcpy(image.data.data(), values.data(),
              std::min(image.data.size(), values.size() * sizeof(T)));
  image.subresources = std::move(layout.subresources);
  return image;
}

ConvertOptions to(PixelFormat format) {
  ConvertOptions options;
  options.format = format;
  return options;
}

ConvertOptions to(PixelFormat format, ColorInterpretation interpretation) {
  ConvertOptions options = to(format);
  options.interpretation = interpretation;
  return options;
}

ConvertOptions toFilled(PixelFormat format, AddedColor fill) {
  ConvertOptions options = to(format);
  options.added_color = fill;
  return options;
}

// Converts and validates; a failure is reported once and gives an empty image.
ImageData convert(const ImageData &image, const ConvertOptions &options, const char *what = "") {
  auto result = convertImage(image, options);
  if (!check(result.has_value(), std::string("convert: ") + what))
    return {};
  check(validate(*result).has_value(), std::string("the result validates: ") + what);
  check(result->mip_levels == image.mip_levels && result->array_layers == image.array_layers &&
            result->extent == image.extent,
        std::string("extent, layers and mips are kept: ") + what);
  return std::move(*result);
}

template <typename T>
std::vector<T> level(const ImageData &image, std::uint32_t mip = 0, std::uint32_t layer = 0) {
  auto bytes = image.bytes(mip, layer);
  std::vector<T> out;
  if (!bytes)
    return out;
  out.resize(bytes->size() / sizeof(T));
  std::memcpy(out.data(), bytes->data(), out.size() * sizeof(T));
  return out;
}

std::uint64_t fnv1a(const std::vector<std::byte> &data) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (std::byte b : data) {
    hash ^= static_cast<std::uint8_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

// A deterministic pseudo-random byte sequence (a 32-bit LCG).
struct Seed {
  std::uint32_t value;
};

Bytes noise(std::size_t count, Seed seed) {
  Bytes out(count);
  std::uint32_t state = seed.value;
  for (auto &b : out) {
    state = state * 1664525U + 1013904223U;
    b = static_cast<std::uint8_t>(state >> 24);
  }
  return out;
}

Bytes allCodes() {
  Bytes all(256);
  for (std::size_t i = 0; i < all.size(); ++i)
    all[i] = static_cast<std::uint8_t>(i);
  return all;
}

// The independent oracle: the exact sRGB transfer functions with libm.
double refDecode(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double refEncode(double l) {
  return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
}

bool nearTie(double x) { return std::fabs(x - std::floor(x) - 0.5) < 1e-6; }

// ------------------------------------------------------------------------------------------

void identityCopies() {
  // Every format, interpretation kept: a byte-exact copy, including NaN payloads.
  const struct {
    PixelFormat format;
    ColorInterpretation interpretation;
    AlphaMode alpha;
  } cases[] = {
      {PixelFormat::r8, kSrgb, AlphaMode::none},
      {PixelFormat::rg8, kLinear, AlphaMode::none},
      {PixelFormat::rgb8, kSrgb, AlphaMode::none},
      {PixelFormat::rgba8, kSrgb, AlphaMode::straight},
      {PixelFormat::rgba8, kNormal, AlphaMode::none},
      {PixelFormat::r16, kLinear, AlphaMode::none},
      {PixelFormat::rg16, kNormal, AlphaMode::none},
      {PixelFormat::rgba16, kLinear, AlphaMode::premultiplied},
      {PixelFormat::r32f, kLinear, AlphaMode::none},
      {PixelFormat::rg32f, kLinear, AlphaMode::none},
      {PixelFormat::rgba32f, kLinear, AlphaMode::straight},
  };
  for (const auto &c : cases) {
    const ImageExtent extent{3, 2, 1};
    const std::size_t bytes = byteSize(c.format) * 6;
    ImageData image;
    image.format = c.format;
    image.interpretation = c.interpretation;
    image.alpha = c.alpha;
    image.extent = extent;
    const Bytes raw = noise(bytes, Seed{42});
    image.data.resize(bytes);
    std::memcpy(image.data.data(), raw.data(), bytes);
    image.subresources = {ImageSubresource{0, 0, 0, byteSize(c.format) * 3, bytes}};
    const auto out = convert(image, to(c.format), "identity");
    check(out.data == image.data && out.format == c.format &&
              out.interpretation == c.interpretation && out.alpha == c.alpha,
          "identity conversion is an equal copy");
  }
  // A NaN with a payload survives the copy bit for bit.
  std::uint32_t nan_bits = 0x7FC01234U;
  float nan_value = 0;
  std::memcpy(&nan_value, &nan_bits, sizeof nan_bits);
  const auto image = make(PixelFormat::r32f, kLinear, AlphaMode::none, {2, 1, 1},
                          F32{nan_value, -std::numeric_limits<float>::infinity()});
  const auto out = convert(image, to(PixelFormat::r32f), "nan identity");
  check(out.data == image.data, "NaN payloads and infinities are copied exactly");
  // Not an identity: the same format but another interpretation or alpha label is still byte
  // exact (relabel), the input is only read.
  const auto relabeled =
      make(PixelFormat::rgba8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{10, 20, 30, 40});
  ConvertOptions label = to(PixelFormat::rgba8);
  label.alpha = AlphaMode::straight;
  const auto straight = convert(relabeled, label, "relabel");
  check(straight.alpha == AlphaMode::straight && straight.data == relabeled.data,
        "none -> straight relabels without changing values");
}

void widthChanges() {
  // 8 -> 16: x * 65535 / 255 = x * 257 exactly.
  const auto g8 = make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 1, 1}, Bytes{0, 1, 128, 255});
  const auto g16 = convert(g8, to(PixelFormat::r16), "8 -> 16");
  check(level<std::uint16_t>(g16) == U16{0, 257, 32896, 65535}, "8 -> 16 multiplies by 257");
  // 16 -> 8: x * 255 / 65535 = x / 257 rounded half up; 128 -> 0.498 -> 0, 129 -> 0.502 -> 1.
  const auto h16 =
      make(PixelFormat::r16, kLinear, AlphaMode::none, {5, 1, 1}, U16{0, 128, 129, 257, 65535});
  const auto h8 = convert(h16, to(PixelFormat::r8), "16 -> 8");
  check(level<std::uint8_t>(h8) == Bytes{0, 0, 1, 1, 255}, "16 -> 8 rounds to nearest");
  // 8 -> float: x / 255; 16 -> float: x / 65535.
  const auto f8 = convert(g8, to(PixelFormat::r32f), "8 -> float");
  const F32 f8_values = level<float>(f8);
  check(f8_values.size() == 4 && f8_values[0] == 0.0F && f8_values[3] == 1.0F &&
            f8_values[2] == static_cast<float>(128.0 / 255.0),
        "8 -> float divides by 255");
  const auto f16 = convert(h16, to(PixelFormat::r32f), "16 -> float");
  check(level<float>(f16)[4] == 1.0F && level<float>(f16)[3] == static_cast<float>(257.0 / 65535.0),
        "16 -> float divides by 65535");
  // float -> 8: clamp to [0, 1], round half up, NaN -> 0; floats are not changed otherwise.
  const float inf = std::numeric_limits<float>::infinity();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const auto fl = make(PixelFormat::r32f, kLinear, AlphaMode::none, {9, 1, 1},
                       F32{0.0F, 0.5F, 1.0F, -1.0F, 2.0F, nan, inf, -inf, 0.2F});
  check(level<std::uint8_t>(convert(fl, to(PixelFormat::r8), "float -> 8")) ==
            Bytes{0, 128, 255, 0, 255, 0, 255, 0, 51},
        "float -> 8 clamps, rounds half up (127.5 -> 128) and maps NaN to 0");
  check(level<std::uint16_t>(convert(fl, to(PixelFormat::r16), "float -> 16")) ==
            U16{0, 32768, 65535, 0, 65535, 0, 65535, 0, 13107},
        "float -> 16 clamps, rounds half up (32767.5 -> 32768) and maps NaN to 0");
  // float -> float keeps every value, no clamping.
  const auto wide = make(PixelFormat::rg32f, kLinear, AlphaMode::none, {1, 1, 1}, F32{-3.5F, 7.0F});
  check(level<float>(convert(wide, to(PixelFormat::r32f), "unclamped")) == F32{-3.5F},
        "floats are never clamped");

  // Exact round trips.
  const auto all8 = make(PixelFormat::r8, kLinear, AlphaMode::none, {256, 1, 1}, allCodes());
  const auto via16 = convert(all8, to(PixelFormat::r16), "all 8 -> 16");
  check(level<std::uint8_t>(convert(via16, to(PixelFormat::r8), "16 -> 8")) == allCodes(),
        "8 -> 16 -> 8 is the identity for all 256 values");
  const auto viaf = convert(all8, to(PixelFormat::r32f), "all 8 -> float");
  check(level<std::uint8_t>(convert(viaf, to(PixelFormat::r8), "float -> 8")) == allCodes(),
        "8 -> float -> 8 is the identity for all 256 values");
  U16 every16(65536);
  for (std::size_t i = 0; i < every16.size(); ++i)
    every16[i] = static_cast<std::uint16_t>(i);
  const auto all16 = make(PixelFormat::r16, kLinear, AlphaMode::none, {256, 256, 1}, every16);
  const auto via32 = convert(all16, to(PixelFormat::r32f), "all 16 -> float");
  check(level<std::uint16_t>(convert(via32, to(PixelFormat::r16), "float -> 16")) == every16,
        "16 -> float -> 16 is the identity for all 65536 values");
  // 16 -> 8 -> 16 loses precision: the error is at most 128 (half of 257).
  const auto back =
      level<std::uint16_t>(convert(convert(all16, to(PixelFormat::r8)), to(PixelFormat::r16)));
  int worst = 0;
  for (std::size_t i = 0; i < back.size(); ++i)
    worst = std::max(worst, std::abs(static_cast<int>(back[i]) - static_cast<int>(every16[i])));
  check(worst == 128,
        "16 -> 8 -> 16 has the exact error bound 128 (" + std::to_string(worst) + ")");
}

void componentRemoval() {
  const auto rgba = make(PixelFormat::rgba8, kLinear, AlphaMode::straight, {2, 1, 1},
                         Bytes{1, 2, 3, 4, 5, 6, 7, 8});
  auto out = convert(rgba, to(PixelFormat::rgb8), "rgba -> rgb");
  check(level<std::uint8_t>(out) == Bytes{1, 2, 3, 5, 6, 7} && out.alpha == AlphaMode::none,
        "rgba -> rgb drops alpha and the alpha mode becomes none");
  out = convert(rgba, to(PixelFormat::rg8), "rgba -> rg");
  check(level<std::uint8_t>(out) == Bytes{1, 2, 5, 6}, "rgba -> rg keeps the first two");
  out = convert(rgba, to(PixelFormat::r8), "rgba -> r");
  check(level<std::uint8_t>(out) == Bytes{1, 5}, "rgba -> r keeps the first");
  const auto rgb = make(PixelFormat::rgb8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{9, 8, 7});
  check(level<std::uint8_t>(convert(rgb, to(PixelFormat::rg8))) == Bytes{9, 8}, "rgb -> rg");
  const auto rgba16 =
      make(PixelFormat::rgba16, kLinear, AlphaMode::none, {1, 1, 1}, U16{100, 200, 300, 400});
  check(level<std::uint16_t>(convert(rgba16, to(PixelFormat::rg16))) == U16{100, 200},
        "rgba16 -> rg16");
  const auto rgba32 =
      make(PixelFormat::rgba32f, kLinear, AlphaMode::none, {1, 1, 1}, F32{-1.5F, 2.5F, 3.5F, 4.5F});
  check(level<float>(convert(rgba32, to(PixelFormat::r32f))) == F32{-1.5F}, "rgba32f -> r32f");
  // Removal across widths in one step: rgba8 -> rg16.
  check(level<std::uint16_t>(convert(rgba, to(PixelFormat::rg16))) == U16{257, 514, 1285, 1542},
        "rgba8 -> rg16 changes the width and drops two components");
  // Dropping alpha does not composite: a premultiplied image keeps its premultiplied colors.
  const auto premultiplied = make(PixelFormat::rgba8, kLinear, AlphaMode::premultiplied, {1, 1, 1},
                                  Bytes{50, 60, 70, 128});
  out = convert(premultiplied, to(PixelFormat::rgb8), "premultiplied -> rgb");
  check(level<std::uint8_t>(out) == Bytes{50, 60, 70} && out.alpha == AlphaMode::none,
        "dropping alpha keeps the stored colors (over black for premultiplied)");
  // No fill option is needed when nothing is added.
  check(convertImage(rgba, to(PixelFormat::rg8)).has_value(), "no fill needed for removal");
}

void componentAddition() {
  // Required: no default.
  const auto g8 = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 1, 1}, Bytes{10, 200});
  check(hasError(convertImage(g8, to(PixelFormat::rgb8)), ImageProcessError::fill_not_selected),
        "adding components without a fill rule is refused");
  check(convertImage(g8, to(PixelFormat::r16, kLinear)).has_value(),
        "no fill rule is needed when no component is added");
  auto out = convert(g8, toFilled(PixelFormat::rg8, AddedColor::zero), "r -> rg zero");
  check(level<std::uint8_t>(out) == Bytes{10, 0, 200, 0}, "r -> rg adds a zero green");
  out = convert(g8, toFilled(PixelFormat::rg8, AddedColor::copy_red), "r -> rg copy");
  check(level<std::uint8_t>(out) == Bytes{10, 10, 200, 200}, "r -> rg copies red into green");
  out = convert(g8, toFilled(PixelFormat::rgb8, AddedColor::zero), "r -> rgb zero");
  check(level<std::uint8_t>(out) == Bytes{10, 0, 0, 200, 0, 0}, "r -> rgb zero");
  out = convert(g8, toFilled(PixelFormat::rgb8, AddedColor::copy_red), "r -> rgb copy");
  check(level<std::uint8_t>(out) == Bytes{10, 10, 10, 200, 200, 200}, "r -> rgb copy");
  out = convert(g8, toFilled(PixelFormat::rgba8, AddedColor::zero), "r -> rgba zero");
  check(level<std::uint8_t>(out) == Bytes{10, 0, 0, 255, 200, 0, 0, 255},
        "r -> rgba: zero green and blue, opaque alpha");
  out = convert(g8, toFilled(PixelFormat::rgba8, AddedColor::copy_red), "r -> rgba copy");
  check(level<std::uint8_t>(out) == Bytes{10, 10, 10, 255, 200, 200, 200, 255},
        "r -> rgba: copied green and blue, opaque alpha");
  const auto rg = make(PixelFormat::rg8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{1, 2});
  check(level<std::uint8_t>(convert(rg, toFilled(PixelFormat::rgb8, AddedColor::copy_red))) ==
            Bytes{1, 2, 1},
        "rg -> rgb: the added blue copies red, not green");
  check(level<std::uint8_t>(convert(rg, toFilled(PixelFormat::rgba8, AddedColor::zero))) ==
            Bytes{1, 2, 0, 255},
        "rg -> rgba");
  const auto rgb = make(PixelFormat::rgb8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{1, 2, 3});
  out = convert(rgb, toFilled(PixelFormat::rgba8, AddedColor::zero), "rgb -> rgba");
  check(level<std::uint8_t>(out) == Bytes{1, 2, 3, 255} && out.alpha == AlphaMode::none,
        "rgb -> rgba adds an opaque alpha, the alpha mode stays none");
  // An explicit alpha mode labels the added alpha.
  ConvertOptions labelled = toFilled(PixelFormat::rgba8, AddedColor::zero);
  labelled.alpha = AlphaMode::straight;
  check(convert(rgb, labelled).alpha == AlphaMode::straight, "an added alpha can be labelled");
  // 16-bit and float: the maximum is 65535 and 1.0.
  const auto g16 = make(PixelFormat::r16, kLinear, AlphaMode::none, {1, 1, 1}, U16{1000});
  check(level<std::uint16_t>(convert(g16, toFilled(PixelFormat::rgba16, AddedColor::copy_red))) ==
            U16{1000, 1000, 1000, 65535},
        "r16 -> rgba16");
  const auto gf = make(PixelFormat::r32f, kLinear, AlphaMode::none, {1, 1, 1}, F32{-2.5F});
  check(level<float>(convert(gf, toFilled(PixelFormat::rgba32f, AddedColor::copy_red))) ==
            F32{-2.5F, -2.5F, -2.5F, 1.0F},
        "r32f -> rgba32f: copies the float, alpha 1.0");
  check(level<float>(convert(gf, toFilled(PixelFormat::rg32f, AddedColor::zero))) ==
            F32{-2.5F, 0.0F},
        "r32f -> rg32f");
  // The copy is of the stored result: gray stays gray when the target is sRGB.
  const auto lin = make(PixelFormat::r8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{128});
  ConvertOptions srgb_fill = toFilled(PixelFormat::rgb8, AddedColor::copy_red);
  srgb_fill.interpretation = kSrgb;
  check(level<std::uint8_t>(convert(lin, srgb_fill)) == Bytes{188, 188, 188},
        "copy_red copies the stored (encoded) value");
  // Widening and adding in one step.
  check(level<std::uint16_t>(convert(g8, toFilled(PixelFormat::rg16, AddedColor::copy_red))) ==
            U16{2570, 2570, 51400, 51400},
        "r8 -> rg16");
}

void srgbTransfer() {
  const Bytes all = allCodes();
  const auto srgb8 = make(PixelFormat::r8, kSrgb, AlphaMode::none, {256, 1, 1}, all);
  // sRGB 8 -> linear float: every code against the libm oracle (float rounding 6e-8).
  const auto lin = convert(srgb8, to(PixelFormat::r32f, kLinear), "srgb -> float");
  const auto linear_values = level<float>(lin);
  double worst = 0;
  for (std::size_t i = 0; i < 256; ++i)
    worst = std::max(worst, std::fabs(static_cast<double>(linear_values[i]) -
                                      refDecode(static_cast<double>(i) / 255.0)));
  check(worst < 1.2e-7, "sRGB decode matches the libm oracle: " + std::to_string(worst));
  check(linear_values[0] == 0.0F && linear_values[255] == 1.0F, "codes 0 and 255 decode exactly");
  // Hand values: code 10 is in the linear segment (10 / 255 / 12.92 = 0.0030353); code 128 is
  // 0.2158605.
  check(std::fabs(static_cast<double>(linear_values[10]) - 0.0030352698) < 1e-8 &&
            std::fabs(static_cast<double>(linear_values[128]) - 0.2158605) < 1e-7,
        "hand-computed sRGB decode values");
  check(lin.interpretation == kLinear && lin.alpha == AlphaMode::none, "interpretation is linear");

  // The exact round trip sRGB 8 -> linear float -> sRGB 8 for all 256 codes.
  ConvertOptions back = to(PixelFormat::r8, kSrgb);
  check(level<std::uint8_t>(convert(lin, back, "float -> srgb")) == all,
        "sRGB 8 -> linear float -> sRGB 8 is the identity for all 256 codes");
  // ... and through 16-bit linear.
  const auto lin16 = convert(srgb8, to(PixelFormat::r16, kLinear), "srgb -> 16");
  check(level<std::uint8_t>(convert(lin16, back, "16 -> srgb")) == all,
        "sRGB 8 -> linear 16 -> sRGB 8 is the identity for all 256 codes");

  // sRGB 8 -> linear 8: round(255 * decode); dark codes collapse (documented).
  const auto lin8 = convert(srgb8, to(PixelFormat::r8, kLinear), "srgb -> linear 8");
  const auto lin8_values = level<std::uint8_t>(lin8);
  bool oracle_ok = true;
  for (std::size_t i = 0; i < 256; ++i) {
    const double exact = refDecode(static_cast<double>(i) / 255.0) * 255.0;
    if (!nearTie(exact) && lin8_values[i] != static_cast<int>(std::floor(exact + 0.5)))
      oracle_ok = false;
  }
  check(oracle_ok, "sRGB 8 -> linear 8 matches round(255 * decode)");
  check(lin8_values[0] == 0 && lin8_values[255] == 255 && lin8_values[188] == 128 &&
            lin8_values[5] == 0 && lin8_values[12] == 1,
        "hand-computed sRGB 8 -> linear 8 values (188 -> 128: the mip chain value)");
  // The loss: linear 8 -> sRGB 8 -> linear 8 is not the identity (measured below), and
  // sRGB 8 -> linear 8 -> sRGB 8 is not either: codes 0 to 12 reach only values 0 to 1.
  const auto back8 = level<std::uint8_t>(convert(lin8, to(PixelFormat::r8, kSrgb)));
  std::size_t kept = 0;
  int largest = 0;
  for (std::size_t i = 0; i < 256; ++i) {
    kept += back8[i] == i ? 1 : 0;
    largest = std::max(largest, std::abs(static_cast<int>(back8[i]) - static_cast<int>(i)));
  }
  // Measured: 183 of 256 codes come back, the largest error is 6 codes (codes 0 to 6 give
  // linear 0, code 7 the first non-zero).
  check(kept == 183 && largest == 6 && lin8_values[6] == 0 && lin8_values[7] == 1,
        "sRGB 8 -> linear 8 -> sRGB 8 loses information (" + std::to_string(kept) +
            " of 256 kept, largest error " + std::to_string(largest) + ")");

  // linear 8 -> sRGB 8 against the oracle; hand values 0 -> 0, 128 -> 188, 255 -> 255.
  const auto linear_codes = make(PixelFormat::r8, kLinear, AlphaMode::none, {256, 1, 1}, all);
  const auto enc = level<std::uint8_t>(convert(linear_codes, to(PixelFormat::r8, kSrgb), "enc"));
  bool enc_ok = true;
  for (std::size_t i = 0; i < 256; ++i) {
    const double exact = refEncode(static_cast<double>(i) / 255.0) * 255.0;
    if (!nearTie(exact) && enc[i] != static_cast<int>(std::floor(exact + 0.5)))
      enc_ok = false;
  }
  check(enc_ok, "linear 8 -> sRGB 8 matches round(255 * encode)");
  check(enc[0] == 0 && enc[1] == 13 && enc[128] == 188 && enc[255] == 255,
        "hand-computed linear 8 -> sRGB 8 values");

  // Float -> sRGB 8 clamps the linear value first, NaN -> 0.
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const auto fl =
      make(PixelFormat::r32f, kLinear, AlphaMode::none, {7, 1, 1},
           F32{0.0F, 0.5F, 1.0F, -1.0F, 4.0F, nan, std::numeric_limits<float>::infinity()});
  check(level<std::uint8_t>(convert(fl, to(PixelFormat::r8, kSrgb), "float -> srgb")) ==
            Bytes{0, 188, 255, 0, 255, 0, 255},
        "float -> sRGB 8 clamps and encodes");

  // The alpha component is linear: only the colors are converted.
  const auto rgba =
      make(PixelFormat::rgba8, kSrgb, AlphaMode::none, {1, 1, 1}, Bytes{255, 128, 0, 128});
  const auto rgba_lin = convert(rgba, to(PixelFormat::rgba8, kLinear), "rgba srgb -> linear");
  check(level<std::uint8_t>(rgba_lin) == Bytes{255, 55, 0, 128},
        "alpha is not decoded (128 -> 0.2158605 * 255 = 55.04 -> 55 for the color)");

  // No change of interpretation, no transfer function: codes are copied exactly, also when
  // components are dropped or the width changes is impossible (srgb is 8 bit).
  const auto rgba_all = make(PixelFormat::rgba8, kSrgb, AlphaMode::none, {256, 1, 1}, [] {
    Bytes b(1024);
    for (std::size_t i = 0; i < 256; ++i)
      b[i * 4] = b[i * 4 + 1] = b[i * 4 + 2] = b[i * 4 + 3] = static_cast<std::uint8_t>(i);
    return b;
  }());
  const auto rgb_codes = level<std::uint8_t>(convert(rgba_all, to(PixelFormat::rgb8), "srgb drop"));
  bool codes_ok = rgb_codes.size() == 768;
  for (std::size_t i = 0; codes_ok && i < 256; ++i)
    codes_ok = rgb_codes[i * 3] == i && rgb_codes[i * 3 + 2] == i;
  check(codes_ok, "sRGB -> sRGB keeps the codes exactly");

  // The interpretation is kept when none is given; 16 bit cannot be sRGB.
  const auto kept8 = convert(srgb8, to(PixelFormat::r8), "kept");
  check(kept8.interpretation == kSrgb, "the interpretation is kept");
  check(hasError(convertImage(srgb8, to(PixelFormat::r16)), ImageProcessError::unsupported_format),
        "a kept sRGB interpretation is refused for a 16-bit target");
  check(hasError(convertImage(linear_codes, to(PixelFormat::r16, kSrgb)),
                 ImageProcessError::unsupported_format),
        "sRGB for a 16-bit target is unsupported_format");
  check(hasError(convertImage(linear_codes, to(PixelFormat::r32f, kSrgb)),
                 ImageProcessError::unsupported_format),
        "sRGB for a float target is unsupported_format");
}

void alphaConversion() {
  // Linear 8-bit straight -> premultiplied: round(c * a / 255) with a = 128: 200 -> 100.39 ->
  // 100, 100 -> 50.2 -> 50, 50 -> 25.1 -> 25.
  ConvertOptions premultiply = to(PixelFormat::rgba8);
  premultiply.alpha = AlphaMode::premultiplied;
  ConvertOptions straighten = to(PixelFormat::rgba8);
  straighten.alpha = AlphaMode::straight;
  const auto straight = make(PixelFormat::rgba8, kLinear, AlphaMode::straight, {3, 1, 1},
                             Bytes{200, 100, 50, 128, 255, 255, 255, 0, 10, 20, 30, 255});
  auto out = convert(straight, premultiply, "premultiply");
  check(out.alpha == AlphaMode::premultiplied &&
            level<std::uint8_t>(out) == Bytes{100, 50, 25, 128, 0, 0, 0, 0, 10, 20, 30, 255},
        "straight -> premultiplied (alpha 0 gives color 0, alpha 255 changes nothing)");
  // Premultiplied -> straight: 100 / 0.50196 = 199.2 -> 199, 50 -> 99.6 -> 100, 25 -> 49.8 -> 50;
  // alpha 0 gives color 0 whatever the stored color was.
  const auto pre = make(PixelFormat::rgba8, kLinear, AlphaMode::premultiplied, {3, 1, 1},
                        Bytes{100, 50, 25, 128, 7, 7, 7, 0, 10, 20, 30, 255});
  out = convert(pre, straighten, "unpremultiply");
  check(out.alpha == AlphaMode::straight &&
            level<std::uint8_t>(out) == Bytes{199, 100, 50, 128, 0, 0, 0, 0, 10, 20, 30, 255},
        "premultiplied -> straight (alpha 0 gives color 0)");
  // Clamping: a premultiplied color above alpha cannot be represented straight.
  const auto invalid =
      make(PixelFormat::rgba8, kLinear, AlphaMode::premultiplied, {1, 1, 1}, Bytes{200, 0, 0, 100});
  check(level<std::uint8_t>(convert(invalid, straighten))[0] == 255, "straight result is clamped");
  // Float: exact arithmetic, no clamping; alpha 0 gives 0 even for infinity or NaN.
  const float inf = std::numeric_limits<float>::infinity();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const auto fl = make(PixelFormat::rgba32f, kLinear, AlphaMode::straight, {3, 1, 1},
                       F32{2.0F, 0.5F, -1.0F, 0.25F, inf, nan, 3.0F, 0.0F, 1.0F, 1.0F, 1.0F, 2.0F});
  ConvertOptions fpre = to(PixelFormat::rgba32f);
  fpre.alpha = AlphaMode::premultiplied;
  const auto fout = level<float>(convert(fl, fpre, "float premultiply"));
  check(fout == F32{0.5F, 0.125F, -0.25F, 0.25F, 0.0F, 0.0F, 0.0F, 0.0F, 2.0F, 2.0F, 2.0F, 2.0F},
        "float straight -> premultiplied is exact and unclamped");
  ConvertOptions fstr = to(PixelFormat::rgba32f);
  fstr.alpha = AlphaMode::straight;
  const auto fpremult = make(PixelFormat::rgba32f, kLinear, AlphaMode::premultiplied, {1, 1, 1},
                             F32{0.5F, 0.125F, -0.25F, 0.25F});
  check(level<float>(convert(fpremult, fstr)) == F32{2.0F, 0.5F, -1.0F, 0.25F},
        "float premultiplied -> straight is exact");
  // 16-bit: 40000 * 32768 / 65535 = 20000.3 -> 20000.
  const auto s16 = make(PixelFormat::rgba16, kLinear, AlphaMode::straight, {1, 1, 1},
                        U16{40000, 65535, 0, 32768});
  ConvertOptions p16 = to(PixelFormat::rgba16);
  p16.alpha = AlphaMode::premultiplied;
  check(level<std::uint16_t>(convert(s16, p16)) == U16{20000, 32768, 0, 32768},
        "16-bit premultiply");

  // sRGB: premultiplication is in linear light. (255, 255, 255, 128): linear 1.0 * 0.50196 is
  // the linear value 128, which encodes to code 188; stored codes stay codes.
  const auto srgb = make(PixelFormat::rgba8, kSrgb, AlphaMode::straight, {2, 1, 1},
                         Bytes{255, 255, 255, 128, 0, 0, 0, 128});
  out = convert(srgb, premultiply, "srgb premultiply");
  check(out.interpretation == kSrgb &&
            level<std::uint8_t>(out) == Bytes{188, 188, 188, 128, 0, 0, 0, 128},
        "sRGB straight -> premultiplied happens in linear light");
  // The same, to linear storage in one step: 128.
  ConvertOptions both = premultiply;
  both.interpretation = kLinear;
  check(level<std::uint8_t>(convert(srgb, both, "both")) == Bytes{128, 128, 128, 128, 0, 0, 0, 128},
        "alpha conversion and sRGB decode in one step");
  // Alpha 255 is the identity for every code (decode and encode round trip).
  Bytes opaque(1024);
  for (std::size_t i = 0; i < 256; ++i) {
    opaque[i * 4] = static_cast<std::uint8_t>(i);
    opaque[i * 4 + 1] = static_cast<std::uint8_t>(255 - i);
    opaque[i * 4 + 2] = static_cast<std::uint8_t>(i ^ 0x55);
    opaque[i * 4 + 3] = 255;
  }
  const auto opaque_image =
      make(PixelFormat::rgba8, kSrgb, AlphaMode::straight, {256, 1, 1}, opaque);
  check(level<std::uint8_t>(convert(opaque_image, premultiply)) == opaque,
        "sRGB straight -> premultiplied with alpha 255 keeps every code");
  // Alpha-bearing relabels: values are not changed.
  ConvertOptions none = to(PixelFormat::rgba8);
  none.alpha = AlphaMode::none;
  out = convert(straight, none, "straight -> none");
  check(out.alpha == AlphaMode::none && out.data == straight.data, "straight -> none relabels");
  ConvertOptions pre_label = to(PixelFormat::rgba8);
  pre_label.alpha = AlphaMode::premultiplied;
  const auto nolabel =
      make(PixelFormat::rgba8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{9, 8, 7, 6});
  check(convert(nolabel, pre_label).data == nolabel.data, "none -> premultiplied relabels");
  // The mode is kept when none is given.
  check(convert(straight, to(PixelFormat::rgba16)).alpha == AlphaMode::straight,
        "the alpha mode is kept");
  // A mode that needs an alpha component.
  ConvertOptions bad = to(PixelFormat::rgb8);
  bad.alpha = AlphaMode::straight;
  check(hasError(convertImage(straight, bad), ImageProcessError::unsupported_format),
        "straight alpha for an rgb target is unsupported_format");
  // Width change with alpha conversion: 8-bit straight -> 16-bit premultiplied.
  ConvertOptions wide = to(PixelFormat::rgba16);
  wide.alpha = AlphaMode::premultiplied;
  check(level<std::uint16_t>(convert(straight, wide)) ==
            U16{25801, 12900, 6450, 32896, 0, 0, 0, 0, 2570, 5140, 7710, 65535},
        "straight rgba8 -> premultiplied rgba16 (200 * 128 * 257 / 255 = 25800.8 -> 25801)");
}

void normalMaps() {
  const auto nm =
      make(PixelFormat::rgba8, kNormal, AlphaMode::none, {1, 1, 1}, Bytes{128, 255, 0, 7});
  // A normal map keeps being a normal map.
  auto out = convert(nm, to(PixelFormat::rg16), "normal -> rg16");
  check(out.interpretation == kNormal && level<std::uint16_t>(out) == U16{32896, 65535},
        "normal_map -> normal_map changes the width and drops components");
  out = convert(nm, to(PixelFormat::rgb8), "normal -> rgb8");
  check(out.interpretation == kNormal && level<std::uint8_t>(out) == Bytes{128, 255, 0},
        "normal_map rgba -> rgb");
  // Not allowed with other interpretations, either way.
  check(hasError(convertImage(nm, to(PixelFormat::rgba8, kLinear)),
                 ImageProcessError::unsupported_conversion),
        "normal_map -> linear is unsupported_conversion");
  check(hasError(convertImage(nm, to(PixelFormat::rgba8, kSrgb)),
                 ImageProcessError::unsupported_conversion),
        "normal_map -> srgb is unsupported_conversion");
  check(hasError(convertImage(nm, to(PixelFormat::rgba32f, kLinear)),
                 ImageProcessError::unsupported_conversion),
        "normal_map -> linear float is unsupported_conversion");
  const auto lin = make(PixelFormat::rgba8, kLinear, AlphaMode::none, {1, 1, 1}, Bytes{1, 2, 3, 4});
  check(hasError(convertImage(lin, to(PixelFormat::rgba8, kNormal)),
                 ImageProcessError::unsupported_conversion),
        "linear -> normal_map is unsupported_conversion");
  // A kept normal_map interpretation that the target format cannot hold.
  check(hasError(convertImage(nm, to(PixelFormat::rgba32f)), ImageProcessError::unsupported_format),
        "normal_map kept for a float target is unsupported_format");
  check(hasError(convertImage(nm, to(PixelFormat::r8)), ImageProcessError::unsupported_format),
        "normal_map kept for a one-component target is unsupported_format");
}

void layersMipsAndPitch() {
  // Three layers with three mip levels each (4x4, 2x2, 1x1), all different values.
  const auto base =
      make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 4, 1}, noise(48, Seed{5}), 3);
  const ImageData chain = terreate::unwrap(generateMipChain(base));
  check(chain.mip_levels == 3 && chain.array_layers == 3, "fixture has three layers, three mips");
  const auto out = convert(chain, to(PixelFormat::r16), "layers and mips");
  check(out.mip_levels == 3 && out.array_layers == 3 && out.subresources.size() == 9,
        "layers and mip levels are preserved");
  bool each = true;
  for (std::uint32_t layer = 0; layer < 3; ++layer) {
    for (std::uint32_t mip = 0; mip < 3; ++mip) {
      const auto in8 = level<std::uint8_t>(chain, mip, layer);
      const auto out16 = level<std::uint16_t>(out, mip, layer);
      each = each && in8.size() == out16.size() && !in8.empty();
      for (std::size_t i = 0; i < in8.size() && i < out16.size(); ++i)
        each = each && out16[i] == in8[i] * 257U;
    }
  }
  check(each, "every subresource is converted on its own");
  const auto packed = packedLayout(PixelFormat::r16, chain.extent, 3, 3);
  check(packed && out.subresources == packed->subresources && out.data.size() == packed->byte_size,
        "the result uses the tight table from packedLayout");

  // Padded rows and slices: 3x2x2 with a row pitch of 5 and a slice pitch of 12.
  ImageData padded;
  padded.format = PixelFormat::r8;
  padded.interpretation = kLinear;
  padded.extent = {3, 2, 2};
  padded.data.assign(24, std::byte{0xEE});
  const Bytes pixels{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  for (std::size_t z = 0; z < 2; ++z)
    for (std::size_t y = 0; y < 2; ++y)
      for (std::size_t x = 0; x < 3; ++x)
        padded.data[z * 12 + y * 5 + x] = static_cast<std::byte>(pixels[z * 6 + y * 3 + x]);
  padded.subresources = {ImageSubresource{0, 0, 0, 5, 12}};
  check(validate(padded).has_value(), "the padded fixture validates");
  const auto p = convert(padded, to(PixelFormat::r16), "padded");
  check(level<std::uint16_t>(p) ==
                U16{257, 514, 771, 1028, 1285, 1542, 1799, 2056, 2313, 2570, 2827, 3084} &&
            p.subresources[0].row_pitch == 6 && p.subresources[0].slice_pitch == 12,
        "padding is skipped on input and the result is tight (3D too)");
  const auto copied = convert(padded, to(PixelFormat::r8), "padded identity");
  check(level<std::uint8_t>(copied) == pixels && copied.data.size() == 12,
        "an identity conversion of padded data is tight");

  // Metadata.
  ImageData image = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 2, 1}, Bytes{1, 2, 3, 4});
  image.custom.push_back({"key", std::string("value")});
  image.unsupported.push_back({"color-profile", "ICC", "dropped"});
  const auto meta = convert(image, to(PixelFormat::r16), "metadata");
  check(meta.custom == image.custom && meta.unsupported == image.unsupported,
        "custom and unsupported are carried over");
  const Bytes before = noise(16, Seed{3});
  const auto untouched = make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 4, 1}, before);
  const auto result = convert(untouched, to(PixelFormat::r32f));
  check(level<std::uint8_t>(untouched) == before && !result.data.empty(), "the input is only read");
}

void errors() {
  const auto image = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 1, 1}, Bytes{1, 2});
  check(hasError(convertImage(image, ConvertOptions{}), ImageProcessError::format_not_selected),
        "no target format is format_not_selected");
  // Enumerator values that do not exist.
  PixelFormat bad_format = PixelFormat::r8;
  const std::uint8_t bogus = 200;
  std::memcpy(&bad_format, &bogus, sizeof bad_format);
  check(hasError(convertImage(image, to(bad_format)), ImageProcessError::invalid_target),
        "an unknown format is invalid_target");
  ColorInterpretation bad_interpretation = kLinear;
  std::memcpy(&bad_interpretation, &bogus, sizeof bad_interpretation);
  check(hasError(convertImage(image, to(PixelFormat::r8, bad_interpretation)),
                 ImageProcessError::invalid_target),
        "an unknown interpretation is invalid_target");
  ConvertOptions options = to(PixelFormat::r8);
  AlphaMode bad_alpha = AlphaMode::none;
  std::memcpy(&bad_alpha, &bogus, sizeof bad_alpha);
  options.alpha = bad_alpha;
  check(hasError(convertImage(image, options), ImageProcessError::invalid_target),
        "an unknown alpha mode is invalid_target");
  AddedColor bad_fill = AddedColor::zero;
  std::memcpy(&bad_fill, &bogus, sizeof bad_fill);
  check(hasError(convertImage(image, toFilled(PixelFormat::rg8, bad_fill)),
                 ImageProcessError::invalid_fill),
        "an unknown fill is invalid_fill");
  // An invalid input is its own error, unchanged.
  ImageData broken = image;
  broken.data.clear();
  check(hasError(convertImage(broken, to(PixelFormat::r8)), ImageDataError::data_out_of_bounds),
        "an invalid input is the ImageDataError of validate");
  // The output limit, before allocation.
  ConvertOptions limited = to(PixelFormat::r32f);
  limited.max_output_bytes = 7;
  check(hasError(convertImage(image, limited), ImageProcessError::output_too_large),
        "a result above max_output_bytes is output_too_large");
  limited.max_output_bytes = 8;
  check(convertImage(image, limited).has_value(), "a result at the limit succeeds");
  limited.max_output_bytes = 0;
  check(hasError(convertImage(image, limited), ImageProcessError::output_too_large),
        "a limit of 0 allows nothing");
  // Documented order: validate, format, normal_map, combination, fill.
  const auto nm = make(PixelFormat::rgba8, kNormal, AlphaMode::none, {1, 1, 1}, Bytes{1, 2, 3, 4});
  check(hasError(convertImage(nm, to(PixelFormat::r8, kLinear)),
                 ImageProcessError::unsupported_conversion),
        "unsupported_conversion precedes the fill check");
  // The category.
  const auto code = make_error_code(ImageProcessError::unsupported_conversion);
  check(std::string(code.category().name()) == "terreate.asset.image_process" &&
            !code.message().empty(),
        "the category is named");
  for (auto e : {ImageProcessError::format_not_selected, ImageProcessError::invalid_target,
                 ImageProcessError::fill_not_selected, ImageProcessError::invalid_fill,
                 ImageProcessError::unsupported_conversion, ImageProcessError::output_too_large})
    check(make_error_code(e).message() != "unknown image processing error",
          "every conversion error has a message");
}

void determinism() {
  const auto image = make(PixelFormat::rgba8, kSrgb, AlphaMode::straight, {37, 23, 1},
                          noise(std::size_t{37} * 23 * 4, Seed{77}));
  std::vector<float> floats(std::size_t{16} * 9 * 4);
  const Bytes raw = noise(floats.size(), Seed{5});
  for (std::size_t i = 0; i < floats.size(); ++i)
    floats[i] = static_cast<float>(raw[i]) * 0.0078125F - 0.5F; // -0.5 .. 1.49
  const auto fimage = make(PixelFormat::rgba32f, kLinear, AlphaMode::straight, {16, 9, 1}, floats);
  struct Case {
    const char *name;
    const ImageData *source;
    ConvertOptions options;
    std::uint64_t hash;
  };
  const auto with = [](ConvertOptions options, AlphaMode alpha) {
    options.alpha = alpha;
    return options;
  };
  const Case cases[] = {
      {"srgb straight -> linear 8", &image, to(PixelFormat::rgba8, kLinear), 0xc2bd9b3cca1dbcabULL},
      {"srgb straight -> premultiplied linear 8", &image,
       with(to(PixelFormat::rgba8, kLinear), AlphaMode::premultiplied), 0xebb8d232ab41d199ULL},
      {"srgb straight -> premultiplied srgb 8", &image,
       with(to(PixelFormat::rgba8), AlphaMode::premultiplied), 0x858fec01723eddcbULL},
      {"srgb straight -> linear 16", &image, to(PixelFormat::rgba16, kLinear),
       0xfe46be007e283b04ULL},
      {"srgb straight -> premultiplied float", &image,
       with(to(PixelFormat::rgba32f, kLinear), AlphaMode::premultiplied), 0x3f87793b89ea61d8ULL},
      {"srgb straight -> rgb 8 linear", &image, to(PixelFormat::rgb8, kLinear),
       0x009250d07ac5857dULL},
      {"float straight -> srgb 8", &fimage, to(PixelFormat::rgba8, kSrgb), 0x34de4e75d8197c69ULL},
      {"float straight -> premultiplied srgb 8", &fimage,
       with(to(PixelFormat::rgba8, kSrgb), AlphaMode::premultiplied), 0x3f1b63248145fa17ULL},
      {"float straight -> linear 16", &fimage, to(PixelFormat::rgba16, kLinear),
       0x0a09650d91c4bf6fULL},
      {"float straight -> premultiplied float", &fimage,
       with(to(PixelFormat::rgba32f), AlphaMode::premultiplied), 0xef814ac57bc0d344ULL},
  };
  // Golden hashes: the bytes are the same on every platform and compiler (taken from the Nix
  // GCC build, they must hold on Debian GCC, Clang and other platforms).
  for (const Case &c : cases) {
    const auto a = convert(*c.source, c.options, c.name);
    const auto b = convert(*c.source, c.options, c.name);
    check(!a.data.empty() && a.data == b.data, std::string("two runs are identical: ") + c.name);
    if (!check(fnv1a(a.data) == c.hash, std::string("golden hash of ") + c.name))
      std::fprintf(stderr, "  actual 0x%016llxULL\n",
                   static_cast<unsigned long long>(fnv1a(a.data)));
  }
}

} // namespace

int main() {
  identityCopies();
  widthChanges();
  componentRemoval();
  componentAddition();
  srgbTransfer();
  alphaConversion();
  normalMaps();
  layersMipsAndPitch();
  errors();
  determinism();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: image-convert=PASS\n", test_name);
  return EXIT_SUCCESS;
}
