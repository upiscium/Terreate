// #290: the CPU specular prefilter of Asset (prefilterSpecular: the roughness mip chain of an
// environment cube). This test links Terreate::Asset alone; it needs no Vulkan, no Graphics, no
// Platform and no display, and includes public headers only. The oracles are independent of the
// library: closed forms, and a plain libm re-implementation of the sampling formulas of
// docs/architecture/asset.md "Specular prefilter" (the library itself uses no libm
// transcendental function).
#include <terreate/asset/ibl_sh.hpp>
#include <terreate/asset/ibl_specular.hpp>
#include <terreate/asset/image_cube.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.ibl_specular";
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

using Dir = std::array<double, 3>;
using Rgb = std::array<double, 3>;
using Function = std::function<Rgb(const Dir &)>;

constexpr double kPi = 3.14159265358979323846;
constexpr std::array<CubeFace, 6> kFaces = {CubeFace::positive_x, CubeFace::negative_x,
                                            CubeFace::positive_y, CubeFace::negative_y,
                                            CubeFace::positive_z, CubeFace::negative_z};

template <typename Result> auto must(Result &&result, const char *what) {
  if (!result) {
    check(false, std::string("unexpected error: ") + what + ": " + result.error().code().message() +
                     " " + result.error().detail());
    return std::remove_cvref_t<decltype(*result)>{};
  }
  return std::move(*result);
}

Dir normalized(const Dir &d) {
  const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  return {d[0] / length, d[1] / length, d[2] / length};
}

double dotOf(const Dir &a, const Dir &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// ---- Building and reading cubes ----

struct TexelPos {
  std::uint32_t face = 0;
  std::uint32_t x = 0;
  std::uint32_t y = 0;
};

// An image of `format` / `interpretation` / `extent` / `layers` with zero bytes, one mip level.
ImageData blank(PixelFormat format, ColorInterpretation interpretation, const ImageExtent &extent,
                std::uint32_t layers) {
  ImageData image;
  image.format = format;
  image.interpretation = interpretation;
  image.alpha = AlphaMode::none;
  image.extent = extent;
  image.array_layers = layers;
  auto layout = terreate::unwrap(packedLayout(format, extent, 1, layers));
  image.data.assign(layout.byte_size, std::byte{0});
  image.subresources = std::move(layout.subresources);
  return image;
}

void setTexel(ImageData &image, const TexelPos &pos, const std::array<float, 4> &pixel) {
  const ImageSubresource *sub = image.find(0, pos.face);
  std::memcpy(image.data.data() + sub->offset + static_cast<std::size_t>(pos.y) * sub->row_pitch +
                  static_cast<std::size_t>(pos.x) * sizeof pixel,
              pixel.data(), sizeof pixel);
}

// The six faces of a cube of `n x n` rgba32f texels; alpha is 0.25 (the input alpha must not
// matter).
ImageData makeCube(std::uint32_t n, const std::function<Rgb(const TexelPos &)> &texel) {
  ImageData image = blank(PixelFormat::rgba32f, ColorInterpretation::linear, {n, n, 1}, 6);
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < n; ++y)
      for (std::uint32_t x = 0; x < n; ++x) {
        const Rgb rgb = texel({face, x, y});
        setTexel(image, {face, x, y},
                 {static_cast<float>(rgb[0]), static_cast<float>(rgb[1]),
                  static_cast<float>(rgb[2]), 0.25F});
      }
  return image;
}

Dir texelDirection(std::uint32_t n, const TexelPos &pos) {
  const double u = (static_cast<double>(pos.x) + 0.5) / static_cast<double>(n);
  const double v = (static_cast<double>(pos.y) + 0.5) / static_cast<double>(n);
  return normalized(cubeDirection(kFaces[pos.face], u, v));
}

// A cube that holds `fn(unit direction of the texel centre)`.
ImageData cubeOf(std::uint32_t n, const Function &fn) {
  return makeCube(n, [&](const TexelPos &pos) { return fn(texelDirection(n, pos)); });
}

std::array<float, 4> readTexel(const ImageData &image, std::uint32_t mip, const TexelPos &pos) {
  const ImageSubresource *sub = image.find(mip, pos.face);
  std::array<float, 4> pixel{};
  std::memcpy(pixel.data(),
              image.data.data() + sub->offset + static_cast<std::size_t>(pos.y) * sub->row_pitch +
                  static_cast<std::size_t>(pos.x) * sizeof pixel,
              sizeof pixel);
  return pixel;
}

Rgb rgbOf(const ImageData &image, std::uint32_t mip, const TexelPos &pos) {
  const auto p = readTexel(image, mip, pos);
  return {p[0], p[1], p[2]};
}

// The smooth positive test environment.
Rgb smooth(const Dir &d) {
  return {2.0 + 0.5 * d[0], 1.5 + 0.3 * d[1] + 0.2 * d[2] * d[0], 1.0 + 0.4 * d[2] * d[2]};
}

// ---- Options ----

// The requests of the tests; the sample counts live in the request so the span stays valid.
struct Request {
  std::uint32_t base = 0;
  std::uint32_t mips = 0;
  std::vector<std::uint32_t> counts;
  std::optional<double> clamp;
  std::uint32_t offset = 0;
};

SpecularPrefilterOptions optionsOf(const Request &request) {
  SpecularPrefilterOptions options(request.clamp, DecodeLimits{});
  options.mip_count = request.mips;
  options.base_face_size = request.base;
  options.sample_counts = std::span<const std::uint32_t>(request.counts);
  options.roughness_mapping = RoughnessMipMapping::linear_in_mip;
  options.sequence_offset = request.offset;
  options.max_output_bytes = 1ULL << 30;
  options.max_total_samples = 1ULL << 32;
  return options;
}

terreate::Result<ImageData> run(const ImageData &cube, const Request &request) {
  return prefilterSpecular(cube, optionsOf(request));
}

std::uint32_t sizeOf(std::uint32_t base, std::uint32_t mip) { return std::max(1U, base >> mip); }

// ---- The independent oracle (libm) ----

double radicalInverse(std::uint32_t bits) {
  std::uint32_t reversed = 0;
  for (int i = 0; i < 32; ++i)
    reversed |= ((bits >> i) & 1U) << (31 - i);
  return static_cast<double>(reversed) / 4294967296.0;
}

// The prefiltered value of `fn` at the unit direction `n` for GGX roughness `roughness`, with the
// same Hammersley indices as the library but libm trigonometry and the exact function instead of a
// bilinear cube fetch.
Rgb oracle(const Function &fn, const Dir &n, double roughness, const Request &request) {
  const double alpha = roughness * roughness;
  const double a2 = alpha * alpha;
  const std::uint32_t count = request.counts.back();
  const Dir helper = std::fabs(n[2]) < 0.999 ? Dir{0, 0, 1} : Dir{1, 0, 0};
  const Dir t =
      normalized({helper[1] * n[2] - helper[2] * n[1], helper[2] * n[0] - helper[0] * n[2],
                  helper[0] * n[1] - helper[1] * n[0]});
  const Dir b{n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0]};
  Rgb sum{0, 0, 0};
  double weights = 0.0;
  for (std::uint32_t i = 0; i < count; ++i) {
    const std::uint32_t k = request.offset + i;
    const double u1 = static_cast<double>(k) / static_cast<double>(count);
    const double u2 = radicalInverse(k);
    const double cos_theta = std::sqrt((1.0 - u2) / (1.0 + (a2 - 1.0) * u2));
    const double sin_theta = std::sqrt(1.0 - cos_theta * cos_theta);
    const double phi = 2.0 * kPi * u1;
    Dir h{};
    for (std::size_t c = 0; c < 3; ++c)
      h[c] = sin_theta * std::cos(phi) * t[c] + sin_theta * std::sin(phi) * b[c] + cos_theta * n[c];
    const double vh = dotOf(n, h);
    const Dir l{2 * vh * h[0] - n[0], 2 * vh * h[1] - n[1], 2 * vh * h[2] - n[2]};
    const double ndotl = dotOf(n, l);
    if (ndotl <= 0.0)
      continue;
    const Rgb value = fn(normalized(l));
    for (std::size_t c = 0; c < 3; ++c)
      sum[c] += value[c] * ndotl;
    weights += ndotl;
  }
  return {sum[0] / weights, sum[1] / weights, sum[2] / weights};
}

// ---- 1. Uniform environment ----

void uniformEnvironment() {
  const Rgb radiance{0.3F, 2.0F, 7.25F};
  const auto cube = cubeOf(16, [&](const Dir &) { return radiance; });
  double worst = 0.0;
  const std::array<Request, 4> requests = {{
      {16, 5, {0, 1, 7, 64, 3}, std::nullopt, 0},
      {16, 5, {5, 16, 16, 16, 16}, std::nullopt, 9},
      {8, 4, {0, 1, 1, 1}, std::nullopt, 0},
      {16, 3, {0, 33, 128}, 1000.0, 77},
  }};
  for (const Request &request : requests) {
    const auto result = must(run(cube, request), "uniform");
    for (std::uint32_t mip = 0; mip < request.mips; ++mip) {
      const std::uint32_t n = sizeOf(request.base, mip);
      for (std::uint32_t face = 0; face < 6; ++face)
        for (std::uint32_t y = 0; y < n; ++y)
          for (std::uint32_t x = 0; x < n; ++x) {
            const Rgb got = rgbOf(result, mip, {face, x, y});
            for (std::size_t c = 0; c < 3; ++c)
              worst = std::max(worst, std::fabs(got[c] - radiance[c]));
            check(readTexel(result, mip, {face, x, y})[3] == 1.0F, "alpha is 1");
          }
    }
  }
  std::printf("%s: info: uniform environment, max deviation from L over every texel of every mip "
              "= %g\n",
              test_name, worst);
  // The weights normalise: sum(c w) / sum(w) with c = L rounds to the float L exactly.
  check(worst == 0.0,
        "a uniform environment is reproduced exactly: deviation " + std::to_string(worst));
}

// ---- 2. Level 0 ----

void levelZero() {
  // Equal sizes: the byte-exact copy of RGB, alpha 1.
  std::uint64_t state = 99;
  const auto lcg = makeCube(8, [&](const TexelPos &) {
    Rgb rgb{};
    for (double &channel : rgb) {
      state = state * 6364136223846793005ULL + 1442695040888963407ULL;
      channel = static_cast<double>(state >> 40) / 16777216.0 * 50.0 - 5.0;
    }
    return rgb;
  });
  const Request same{8, 1, {0}, std::nullopt, 0};
  const auto copy = must(run(lcg, same), "copy");
  bool exact = copy.mip_levels == 1;
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < 8; ++y)
      for (std::uint32_t x = 0; x < 8; ++x) {
        const auto in = readTexel(lcg, 0, {face, x, y});
        const auto out = readTexel(copy, 0, {face, x, y});
        exact = exact && in[0] == out[0] && in[1] == out[1] && in[2] == out[2] && out[3] == 1.0F;
      }
  check(exact, "level 0 of an equal size is a byte-exact copy of the RGB (negative values too)");

  // The clamp applies to level 0 too: a clamped copy.
  const Request clamped{8, 1, {0}, 3.0, 0};
  const auto copy_clamped = must(run(lcg, clamped), "clamped copy");
  bool clamp_ok = true;
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < 8; ++y)
      for (std::uint32_t x = 0; x < 8; ++x) {
        const auto in = readTexel(lcg, 0, {face, x, y});
        const auto out = readTexel(copy_clamped, 0, {face, x, y});
        for (std::size_t c = 0; c < 3; ++c)
          clamp_ok =
              clamp_ok && out[c] == static_cast<float>(std::min(static_cast<double>(in[c]), 3.0));
      }
  check(clamp_ok, "level 0 is the copy with min(channel, max_radiance)");

  // A different size: one bilinear evaluation at every texel centre direction. For a smooth
  // function the error is the O(h^2) bilinear error, also across the seams (all texels).
  const auto fine = cubeOf(32, smooth);
  for (const std::uint32_t base : {8U, 16U, 32U, 48U}) {
    const Request request{base, 1, {0}, std::nullopt, 0};
    const auto result = must(run(fine, request), "resample");
    double worst = 0.0;
    for (std::uint32_t face = 0; face < 6; ++face)
      for (std::uint32_t y = 0; y < base; ++y)
        for (std::uint32_t x = 0; x < base; ++x) {
          const Rgb want = smooth(texelDirection(base, {face, x, y}));
          const Rgb got = rgbOf(result, 0, {face, x, y});
          for (std::size_t c = 0; c < 3; ++c)
            worst = std::max(worst, std::fabs(got[c] - want[c]));
        }
    std::printf("%s: info: level 0 resampled 32 -> %u: max deviation from the function = %g\n",
                test_name, base, worst);
    check(worst < 2.5e-3, "resampling 32 -> " + std::to_string(base) +
                              " follows the function: " + std::to_string(worst));
  }
  // The input is a coarse cube: an upsampling of a uniform cube is exactly uniform.
  const auto flat = cubeOf(4, [](const Dir &) { return Rgb{1.5, 2.5, 3.5}; });
  const auto up = must(run(flat, {16, 1, {0}, std::nullopt, 0}), "upsample");
  bool flat_ok = true;
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < 16; ++y)
      for (std::uint32_t x = 0; x < 16; ++x) {
        const Rgb got = rgbOf(up, 0, {face, x, y});
        flat_ok = flat_ok && got[0] == 1.5 && got[1] == 2.5 && got[2] == 3.5;
      }
  check(flat_ok, "a uniform cube resamples to the same uniform cube");
}

// ---- Result structure ----

void structure() {
  const auto cube = cubeOf(16, smooth);
  const Request request{16, 5, {0, 8, 8, 8, 8}, std::nullopt, 0};
  const auto result = must(run(cube, request), "structure");
  check(validate(result).has_value(), "the result passes validate");
  check(result.format == PixelFormat::rgba32f &&
            result.interpretation == ColorInterpretation::linear && result.alpha == AlphaMode::none,
        "format rgba32f, linear, no alpha mode");
  check(result.extent == ImageExtent{16, 16, 1} && result.array_layers == 6 &&
            result.mip_levels == 5,
        "extent, layers and levels");
  check(result.custom.empty() && result.unsupported.empty(), "no custom or unsupported entries");
  const auto layout = terreate::unwrap(packedLayout(PixelFormat::rgba32f, {16, 16, 1}, 5, 6));
  check(result.subresources == layout.subresources && result.data.size() == layout.byte_size,
        "tightly packed with the packedLayout table");
  for (std::uint32_t mip = 0; mip < 5; ++mip)
    check(result.mipExtent(mip) == ImageExtent{sizeOf(16, mip), sizeOf(16, mip), 1},
          "mip extent " + std::to_string(mip));
  // Odd base sizes follow the floor rule: 13 -> 6 -> 3 -> 1.
  const auto odd = must(run(cube, {13, 4, {0, 4, 4, 4}, std::nullopt, 0}), "odd");
  check(odd.mipExtent(1).width == 6 && odd.mipExtent(2).width == 3 && odd.mipExtent(3).width == 1,
        "13 -> 6 -> 3 -> 1");
  check(validate(odd).has_value(), "the odd result is valid");
  // A cube with mips as input (the output of a first call) reads level 0 only.
  const auto with_mips = must(run(cube, {16, 2, {0, 4}, std::nullopt, 0}), "mip source");
  const auto level_zero_only =
      makeCube(16, [&](const TexelPos &pos) { return rgbOf(with_mips, 0, pos); });
  const Request again_request{8, 2, {0, 4}, std::nullopt, 0};
  check(must(run(with_mips, again_request), "from mips").data ==
            must(run(level_zero_only, again_request), "from level 0").data,
        "only level 0 of the input is read");
  // The input is not changed.
  const auto copy = cubeOf(16, smooth);
  check(cube.data == copy.data && cube.subresources == copy.subresources, "the input is unchanged");
  // Repeatable.
  const auto again = must(run(cube, request), "again");
  check(again.data == result.data, "the same call gives the same bytes");
}

// ---- 3. Validation ----

ImageData withLayers(const ImageData &good, std::uint32_t layers, const ImageExtent &extent) {
  ImageData out = good;
  out.array_layers = layers;
  out.extent = extent;
  auto layout = terreate::unwrap(packedLayout(out.format, out.extent, 1, layers));
  out.data.assign(layout.byte_size, std::byte{0});
  out.subresources = std::move(layout.subresources);
  return out;
}

void errors() {
  const auto good = cubeOf(4, [](const Dir &) { return Rgb{1, 1, 1}; });
  const Request base{4, 3, {0, 4, 4}, std::nullopt, 0};
  check(static_cast<bool>(run(good, base)), "the good request works");

  // mip count.
  Request r = base;
  r.mips = 0;
  r.counts = {};
  check(hasError(run(good, r), IblError::invalid_mip_count), "mip_count 0");
  r = base;
  r.mips = 4;
  r.counts = {0, 1, 1, 1};
  check(hasError(run(good, r), IblError::invalid_mip_count), "mip_count above the full chain");
  r = base;
  r.mips = 3;
  check(static_cast<bool>(run(good, r)), "mip_count equal to the full chain");
  // sample counts.
  r = base;
  r.counts = {0, 4};
  check(hasError(run(good, r), IblError::invalid_sample_counts), "too few sample counts");
  r.counts = {0, 4, 4, 4};
  check(hasError(run(good, r), IblError::invalid_sample_counts), "too many sample counts");
  r.counts = {};
  check(hasError(run(good, r), IblError::invalid_sample_counts), "no sample counts");
  r.counts = {0, 0, 4};
  check(hasError(run(good, r), IblError::invalid_sample_counts), "zero samples at level 1");
  r.counts = {0, 4, 0};
  check(hasError(run(good, r), IblError::invalid_sample_counts), "zero samples at level 2");
  r.counts = {0, 4, 4};
  check(static_cast<bool>(run(good, r)), "sample count 0 at level 0 is allowed");
  r.counts = {99, 4, 4};
  check(static_cast<bool>(run(good, r)), "sample count at level 0 is ignored");
  // base size.
  r = base;
  r.base = 0;
  check(hasError(run(good, r), IblError::invalid_option), "base_face_size 0");
  // roughness mapping.
  {
    SpecularPrefilterOptions options = optionsOf(base);
    options.roughness_mapping = RoughnessMipMapping{};
    check(hasError(prefilterSpecular(good, options), IblError::invalid_option),
          "roughness mapping not selected");
    options = optionsOf(base);
    options.max_output_bytes = 0;
    check(hasError(prefilterSpecular(good, options), IblError::output_too_large),
          "max_output_bytes 0 allows nothing");
    options = optionsOf(base);
    options.max_total_samples = 0;
    check(hasError(prefilterSpecular(good, options), IblError::sample_limit_exceeded),
          "max_total_samples 0 allows no filtered level");
    SpecularPrefilterOptions only_base(std::nullopt, DecodeLimits{});
    const std::array<std::uint32_t, 1> one{0};
    only_base.mip_count = 1;
    only_base.base_face_size = 4;
    only_base.sample_counts = one;
    only_base.roughness_mapping = RoughnessMipMapping::linear_in_mip;
    only_base.max_output_bytes = 6ULL * 16 * 16;
    check(static_cast<bool>(prefilterSpecular(good, only_base)),
          "a copy of level 0 needs no samples (max_total_samples 0) and exactly 6 * 16 * 16 bytes");
    only_base.max_output_bytes = 6ULL * 16 * 16 - 1;
    check(hasError(prefilterSpecular(good, only_base), IblError::output_too_large),
          "one byte less than the result");
  }
  // clamp values.
  for (const double bad : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity()}) {
    r = base;
    r.clamp = bad;
    check(hasError(run(good, r), IblError::invalid_option), "max_radiance " + std::to_string(bad));
  }
  // sequence offset.
  r = base;
  r.offset = std::numeric_limits<std::uint32_t>::max();
  check(hasError(run(good, r), IblError::invalid_option), "offset + count overflows 32 bits");
  r.counts = {0, 1, 1};
  check(static_cast<bool>(run(good, r)), "offset + count - 1 = 2^32 - 1 fits");
  // total samples: level 1 is 2 x 2, level 2 is 1 x 1: 6 * (4 + 1) * 4 = 120 samples.
  {
    SpecularPrefilterOptions options = optionsOf(base);
    options.max_total_samples = 120;
    check(static_cast<bool>(prefilterSpecular(good, options)), "exactly max_total_samples");
    options.max_total_samples = 119;
    check(hasError(prefilterSpecular(good, options), IblError::sample_limit_exceeded),
          "one sample above max_total_samples");
  }
  // limits: the base size and the input size.
  {
    DecodeLimits tiny;
    tiny.max_dimension = 3;
    SpecularPrefilterOptions options = optionsOf(base);
    options.limits = tiny;
    check(hasError(prefilterSpecular(good, options), DecodeError::dimension_exceeded),
          "base_face_size above max_dimension");
    DecodeLimits pixels;
    pixels.max_pixels = 8;
    options.limits = pixels;
    check(hasError(prefilterSpecular(good, options), DecodeError::pixel_count_exceeded),
          "base_face_size squared above max_pixels");
    Request small = base;
    small.base = 2;
    small.mips = 2;
    small.counts = {0, 1};
    options = optionsOf(small);
    options.limits = tiny;
    check(hasError(prefilterSpecular(good, options), DecodeError::dimension_exceeded),
          "the input face size above max_dimension");
  }
  // Sizes that do not fit: a huge base needs a huge result; the sample count of a level overflows.
  {
    DecodeLimits huge;
    huge.max_dimension = 1U << 31;
    huge.max_pixels = std::numeric_limits<std::uint64_t>::max();
    const std::array<std::uint32_t, 1> one{0};
    SpecularPrefilterOptions options(std::nullopt, huge);
    options.mip_count = 1;
    options.base_face_size = 1U << 30;
    options.sample_counts = one;
    options.roughness_mapping = RoughnessMipMapping::linear_in_mip;
    options.max_output_bytes = std::numeric_limits<std::uint64_t>::max();
    options.max_total_samples = std::numeric_limits<std::uint64_t>::max();
    check(hasError(prefilterSpecular(good, options), ImageDataError::size_overflow),
          "a result that does not fit std::size_t");
    options.base_face_size = (1U << 30) + 1;
    check(hasError(prefilterSpecular(good, options), IblError::size_overflow),
          "base_face_size above 2^30");
    const std::array<std::uint32_t, 2> many{0, std::numeric_limits<std::uint32_t>::max()};
    options.mip_count = 2;
    options.base_face_size = 1U << 28;
    options.sample_counts = many;
    check(hasError(prefilterSpecular(good, options), IblError::size_overflow),
          "the total sample count does not fit 64 bits (reported before any work)");
  }
  // The input shape.
  check(hasError(run(withLayers(good, 12, {4, 4, 1}), base), IblError::invalid_cube),
        "a cube array is refused");
  check(hasError(run(withLayers(good, 1, {4, 4, 1}), base), IblError::invalid_cube),
        "one layer is refused");
  check(hasError(run(withLayers(good, 6, {8, 4, 1}), base), IblError::invalid_cube),
        "faces that are not square");
  {
    ImageData volume = good;
    volume.extent.depth = 2;
    check(hasError(run(volume, base), ImageDataError::invalid_layer_count), "a volume is invalid");
  }
  for (const PixelFormat format : {PixelFormat::r32f, PixelFormat::rg32f, PixelFormat::rgba8,
                                   PixelFormat::rgba16, PixelFormat::r8}) {
    const auto other = blank(format, ColorInterpretation::linear, {4, 4, 1}, 6);
    check(hasError(run(other, base), IblError::unsupported_format),
          "format " + std::to_string(static_cast<int>(format)));
  }
  for (const ColorInterpretation interpretation :
       {ColorInterpretation::srgb, ColorInterpretation::normal_map}) {
    const auto other = blank(PixelFormat::rgba8, interpretation, {4, 4, 1}, 6);
    check(hasError(run(other, base), IblError::invalid_interpretation),
          "interpretation " + std::to_string(static_cast<int>(interpretation)));
  }
  // NaN and infinite texels (any of R, G, B; alpha is ignored).
  for (const float bad :
       {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()}) {
    for (std::size_t channel = 0; channel < 4; ++channel) {
      ImageData cube = good;
      std::array<float, 4> pixel{1, 1, 1, 1};
      pixel[channel] = bad;
      setTexel(cube, {5, 3, 2}, pixel);
      if (channel == 3)
        check(static_cast<bool>(run(cube, base)), "a NaN or infinite alpha is ignored");
      else
        check(hasError(run(cube, base), IblError::non_finite_input),
              "non-finite channel " + std::to_string(channel));
    }
  }
  // Error order: validate, options, mip count, sample counts, limits, shape, size, output, samples.
  {
    ImageData volume = good;
    volume.extent.depth = 2;
    r = base;
    r.base = 0;
    check(hasError(run(volume, r), ImageDataError::invalid_layer_count), "validate first");
    check(hasError(run(withLayers(good, 12, {4, 4, 1}), r), IblError::invalid_option),
          "options before the shape");
    DecodeLimits tiny;
    tiny.max_dimension = 1;
    SpecularPrefilterOptions options = optionsOf(base);
    options.limits = tiny;
    options.max_output_bytes = 0;
    check(hasError(prefilterSpecular(withLayers(good, 12, {4, 4, 1}), options),
                   DecodeError::dimension_exceeded),
          "limits before the shape and the output size");
    options = optionsOf(base);
    options.max_output_bytes = 0;
    options.max_total_samples = 0;
    check(hasError(prefilterSpecular(good, options), IblError::output_too_large),
          "output size before samples");
    ImageData nan_cube = good;
    setTexel(nan_cube, {0, 0, 0}, {std::numeric_limits<float>::quiet_NaN(), 0, 0, 0});
    options.max_output_bytes = 1ULL << 20;
    check(hasError(prefilterSpecular(nan_cube, options), IblError::sample_limit_exceeded),
          "samples before the texel scan");
  }
}

// Level 0 is read from a padded and shuffled layout by its table.
void paddedLayout() {
  const auto plain = cubeOf(5, smooth);
  ImageData padded = plain;
  padded.subresources.clear();
  const std::size_t pitch = 5 * 16 + 24;
  const std::size_t face_bytes = pitch * 5 + 8;
  padded.data.assign(6 * face_bytes, std::byte{0});
  // Faces in reverse order in memory.
  for (std::uint32_t face = 0; face < 6; ++face) {
    ImageSubresource sub;
    sub.mip = 0;
    sub.layer = face;
    sub.offset = (5 - face) * face_bytes;
    sub.row_pitch = pitch;
    sub.slice_pitch = pitch * 5;
    padded.subresources.push_back(sub);
    const ImageSubresource *from = plain.find(0, face);
    for (std::uint32_t y = 0; y < 5; ++y)
      std::memcpy(padded.data.data() + sub.offset + y * pitch,
                  plain.data.data() + from->offset + y * from->row_pitch, std::size_t{5} * 16);
  }
  check(validate(padded).has_value(), "the padded input is valid");
  const Request request{5, 3, {0, 9, 9}, std::nullopt, 0};
  const auto a = must(run(plain, request), "plain");
  const auto b = must(run(padded, request), "padded");
  check(a.data == b.data, "a padded, reordered layout gives the same result");
}

// ---- 4. Roughness mapping ----

void roughnessMapping() {
  // Same size (1), same roughness 1: mip 2 of a 3-level chain of 4 equals mip 1 of a 2-level chain
  // of 2, byte for byte.
  const auto cube = cubeOf(32, smooth);
  const auto three = must(run(cube, {4, 3, {0, 5, 32}, std::nullopt, 3}), "three");
  const auto two = must(run(cube, {2, 2, {0, 32}, std::nullopt, 3}), "two");
  bool equal = true;
  for (std::uint32_t face = 0; face < 6; ++face)
    equal = equal && readTexel(three, 2, {face, 0, 0}) == readTexel(two, 1, {face, 0, 0});
  check(equal, "mip_count 2: mip 1 has roughness 1 (equal to mip 2 of 3, the same roughness)");

  // Against the libm oracle, which also has to tell the roughnesses apart.
  const Request request{16, 5, {0, 256, 256, 256, 256}, std::nullopt, 0};
  const auto result = must(run(cube, request), "oracle");
  double worst_right = 0.0;
  double wrong = std::numeric_limits<double>::max();
  for (std::uint32_t mip = 1; mip < 5; ++mip) {
    const double roughness = static_cast<double>(mip) / 4.0;
    const std::uint32_t n = sizeOf(16, mip);
    double right = 0.0;
    double gap = 0.0;
    for (std::uint32_t face = 0; face < 6; ++face)
      for (std::uint32_t y = 0; y < n; ++y)
        for (std::uint32_t x = 0; x < n; ++x) {
          const Dir d = texelDirection(n, {face, x, y});
          const Rgb got = rgbOf(result, mip, {face, x, y});
          const Rgb want = oracle(smooth, d, roughness, request);
          const Rgb other = oracle(smooth, d, roughness * 0.7, request);
          for (std::size_t c = 0; c < 3; ++c) {
            right = std::max(right, std::fabs(got[c] - want[c]));
            gap = std::max(gap, std::fabs(other[c] - want[c]));
          }
        }
    std::printf("%s: info: mip %u (roughness %.2f, size %u): max deviation from the libm oracle "
                "= %g; a 30%% smaller roughness would differ by %g\n",
                test_name, mip, roughness, n, right, gap);
    worst_right = std::max(worst_right, right);
    wrong = std::min(wrong, gap);
  }
  check(worst_right < 3e-3,
        "every filtered level follows the oracle: " + std::to_string(worst_right));
  check(wrong > 3.0 * worst_right,
        "the oracle tells the roughnesses apart: " + std::to_string(wrong));
}

// ---- The bright directional light ----

// A smooth spot of radiance `peak` around the unit direction `axis`: peak * max(0, d . axis)^power.
ImageData spotCube(std::uint32_t n, const Dir &axis, double peak, double power) {
  return cubeOf(n, [&](const Dir &d) {
    const double c = std::max(0.0, dotOf(d, axis));
    const double v = peak * std::pow(c, power);
    return Rgb{v, v * 0.5, v * 0.25};
  });
}

double energy(const ImageData &image, std::uint32_t mip, std::size_t channel) {
  const std::uint32_t n = image.mipExtent(mip).width;
  double sum = 0.0;
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < n; ++y)
      for (std::uint32_t x = 0; x < n; ++x)
        sum += rgbOf(image, mip, {face, x, y})[channel] * cubeTexelSolidAngle(n, {x, y});
  return sum;
}

double maxValue(const ImageData &image, std::uint32_t mip) {
  const std::uint32_t n = image.mipExtent(mip).width;
  double best = 0.0;
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < n; ++y)
      for (std::uint32_t x = 0; x < n; ++x)
        best = std::max(best, rgbOf(image, mip, {face, x, y})[0]);
  return best;
}

void energySanity() {
  const Dir axis = normalized({0.3, 0.5, 0.8});
  const auto cube = spotCube(32, axis, 50.0, 400.0);
  const Request request{32, 5, {0, 512, 512, 512, 512}, std::nullopt, 0};
  const auto result = must(run(cube, request), "energy");
  const double input_energy = energy(cube, 0, 0);
  double previous_max = maxValue(result, 0);
  check(std::fabs(energy(result, 0, 0) - input_energy) < 1e-9 * input_energy,
        "level 0 is the input");
  for (std::uint32_t mip = 1; mip < 5; ++mip) {
    const double max = maxValue(result, mip);
    const double ratio = energy(result, mip, 0) / input_energy;
    std::printf("%s: info: spot, mip %u (roughness %.2f): max texel %.4f, energy / input energy = "
                "%.4f\n",
                test_name, mip, static_cast<double>(mip) / 4.0, max, ratio);
    check(max < previous_max, "the maximum decreases with the mip level " + std::to_string(mip));
    previous_max = max;
    if (mip <= 3)
      check(std::fabs(ratio - 1.0) < 0.03,
            "energy within 3% of the input for roughness up to 0.75, mip " + std::to_string(mip) +
                ": " + std::to_string(ratio));
    else
      check(std::fabs(ratio - 1.0) < 0.12,
            "energy within 12% at roughness 1 (a 2 x 2 texel level), mip " + std::to_string(mip) +
                ": " + std::to_string(ratio));
    // The other channels are 1/2 and 1/4 of the first (the filter is linear in the radiance).
    check(std::fabs(energy(result, mip, 1) - 0.5 * energy(result, mip, 0)) <
              1e-6 * energy(result, mip, 0),
          "the filter is linear in the radiance");
  }
}

// ---- 6. Symmetry ----

// The texel that contains the unit direction `d` on a face of `n` texels.
TexelPos texelOfDirection(std::uint32_t n, const Dir &d) {
  const auto at = cubeFaceCoordinate(d[0], d[1], d[2]);
  TexelPos pos;
  if (!at)
    return pos;
  const auto clampIndex = [n](double u) {
    return static_cast<std::uint32_t>(
        std::clamp(std::floor(u * static_cast<double>(n)), 0.0, static_cast<double>(n) - 1.0));
  };
  pos.face = static_cast<std::uint32_t>(at->face);
  pos.x = clampIndex(at->u);
  pos.y = clampIndex(at->v);
  return pos;
}

// The largest |out(d) - out(map(d))| over every texel of every filtered level.
double symmetryError(const ImageData &image, const std::function<Dir(const Dir &)> &map) {
  double worst = 0.0;
  for (std::uint32_t mip = 0; mip < image.mip_levels; ++mip) {
    const std::uint32_t n = image.mipExtent(mip).width;
    for (std::uint32_t face = 0; face < 6; ++face)
      for (std::uint32_t y = 0; y < n; ++y)
        for (std::uint32_t x = 0; x < n; ++x) {
          const Dir d = texelDirection(n, {face, x, y});
          const TexelPos other = texelOfDirection(n, map(d));
          const Rgb a = rgbOf(image, mip, {face, x, y});
          const Rgb b = rgbOf(image, mip, other);
          for (std::size_t c = 0; c < 3; ++c)
            worst = std::max(worst, std::fabs(a[c] - b[c]));
        }
  }
  return worst;
}

void symmetry() {
  const auto mirrorX = [](const Dir &d) { return Dir{-d[0], d[1], d[2]}; };
  const auto swapXZ = [](const Dir &d) { return Dir{d[2], d[1], d[0]}; };
  // An environment symmetric under x -> -x, and one under the permutation x <-> z.
  const auto even = cubeOf(16, [](const Dir &d) {
    const double v =
        1.0 + 3.0 * d[0] * d[0] + 0.5 * d[1] + 2.0 * std::pow(std::max(0.0, d[2]), 8.0);
    return Rgb{v, 0.5 * v, 2.0 * v};
  });
  const auto permuted = cubeOf(16, [](const Dir &d) {
    const double v = 1.0 + 2.0 * (d[0] * d[0] + d[2] * d[2]) + 0.5 * d[1] +
                     std::pow(std::max(0.0, d[0] + d[2]), 6.0);
    return Rgb{v, 0.5 * v, 2.0 * v};
  });
  // One sample per texel is exactly the symmetric fetch at N (L = N).
  const Request one{16, 3, {0, 1, 1}, std::nullopt, 0};
  const auto even_one = must(run(even, one), "even one");
  const auto perm_one = must(run(permuted, one), "permuted one");
  const double exact_mirror = symmetryError(even_one, mirrorX);
  const double exact_swap = symmetryError(perm_one, swapXZ);
  std::printf("%s: info: symmetry with 1 sample: mirror %g, permutation %g (values up to ~6)\n",
              test_name, exact_mirror, exact_swap);
  check(exact_mirror < 1e-5,
        "one sample: the output is mirror symmetric: " + std::to_string(exact_mirror));
  check(exact_swap < 1e-5,
        "one sample: the output is symmetric under x <-> z: " + std::to_string(exact_swap));
  // With many samples the frame of each texel is its own (the sample set is not mirrored), so the
  // symmetry holds up to the estimator's noise.
  const Request many{16, 3, {0, 256, 256}, std::nullopt, 0};
  const auto even_many = must(run(even, many), "even many");
  const auto perm_many = must(run(permuted, many), "permuted many");
  const double mirror = symmetryError(even_many, mirrorX);
  const double swap = symmetryError(perm_many, swapXZ);
  std::printf("%s: info: symmetry with 256 samples: mirror %g, permutation %g (values up to ~6)\n",
              test_name, mirror, swap);
  check(mirror < 0.1,
        "256 samples: mirror symmetric within the estimator noise: " + std::to_string(mirror));
  check(swap < 0.1,
        "256 samples: symmetric under x <-> z within the estimator noise: " + std::to_string(swap));
  // A mirrored INPUT gives the mirrored output (one sample: exactly, many: up to noise).
  const auto lopsided = cubeOf(16, [](const Dir &d) {
    const double v = 1.0 + 4.0 * std::pow(std::max(0.0, d[0] * 0.8 + d[1] * 0.2), 5.0);
    return Rgb{v, 0.5 * v, 2.0 * v};
  });
  const auto mirrored = cubeOf(16, [](const Dir &d) {
    const double v = 1.0 + 4.0 * std::pow(std::max(0.0, -d[0] * 0.8 + d[1] * 0.2), 5.0);
    return Rgb{v, 0.5 * v, 2.0 * v};
  });
  for (const Request &request : {one, many}) {
    const auto a = must(run(lopsided, request), "lopsided");
    const auto b = must(run(mirrored, request), "mirrored");
    double worst = 0.0;
    for (std::uint32_t mip = 0; mip < a.mip_levels; ++mip) {
      const std::uint32_t n = a.mipExtent(mip).width;
      for (std::uint32_t face = 0; face < 6; ++face)
        for (std::uint32_t y = 0; y < n; ++y)
          for (std::uint32_t x = 0; x < n; ++x) {
            const TexelPos other = texelOfDirection(n, mirrorX(texelDirection(n, {face, x, y})));
            const Rgb va = rgbOf(a, mip, {face, x, y});
            const Rgb vb = rgbOf(b, mip, other);
            for (std::size_t c = 0; c < 3; ++c)
              worst = std::max(worst, std::fabs(va[c] - vb[c]));
          }
    }
    std::printf("%s: info: mirrored input, %u samples: max deviation %g (values up to ~5)\n",
                test_name, request.counts[1], worst);
    check(worst < (request.counts[1] == 1 ? 1e-5 : 0.1),
          "the mirrored input gives the mirrored output, " + std::to_string(request.counts[1]) +
              " samples: " + std::to_string(worst));
  }
}

// ---- 7. Convergence ----

double rmsDifference(const ImageData &a, const ImageData &b, double &max_out) {
  double sum = 0.0;
  double count = 0.0;
  max_out = 0.0;
  for (std::uint32_t mip = 1; mip < a.mip_levels; ++mip) {
    const std::uint32_t n = a.mipExtent(mip).width;
    for (std::uint32_t face = 0; face < 6; ++face)
      for (std::uint32_t y = 0; y < n; ++y)
        for (std::uint32_t x = 0; x < n; ++x) {
          const Rgb va = rgbOf(a, mip, {face, x, y});
          const Rgb vb = rgbOf(b, mip, {face, x, y});
          for (std::size_t c = 0; c < 3; ++c) {
            const double d = va[c] - vb[c];
            sum += d * d;
            count += 1.0;
            max_out = std::max(max_out, std::fabs(d));
          }
        }
  }
  return std::sqrt(sum / count);
}

void convergence() {
  // A high-contrast environment (a spot of 30 on a floor of 1) so that the noise is visible.
  const auto cube = cubeOf(16, [](const Dir &d) {
    const double c = std::max(0.0, dotOf(d, normalized({0.2, 0.7, 0.4})));
    const double v = 1.0 + 30.0 * std::pow(c, 40.0);
    return Rgb{v, v, v};
  });
  const std::uint32_t reference_count = 8192;
  const auto reference =
      must(run(cube, {16, 3, {0, reference_count, reference_count}, std::nullopt, 0}), "reference");
  double previous = std::numeric_limits<double>::max();
  std::array<double, 4> errors{};
  std::size_t index = 0;
  for (const std::uint32_t count : {16U, 64U, 256U, 1024U}) {
    const auto result = must(run(cube, {16, 3, {0, count, count}, std::nullopt, 0}), "converge");
    double max_error = 0.0;
    const double rms = rmsDifference(result, reference, max_error);
    std::printf("%s: info: %u samples vs %u: rms error %g, max error %g (values 1 to 31)\n",
                test_name, count, reference_count, rms, max_error);
    check(rms < previous, "the error decreases with the sample count " + std::to_string(count));
    previous = rms;
    errors[index++] = rms;
  }
  check(errors[3] < errors[0] / 8.0, "1024 samples are at least 8 times closer than 16");
  check(errors[3] < 0.01,
        "1024 samples: rms error below 0.01 on values up to 31: " + std::to_string(errors[3]));
}

// ---- Fallback when no sample has a positive weight ----

void zeroWeightFallback() {
  // Roughness 1 (mip 1 of 2): the Hammersley index 3 of a set of 1 has u2 = 0.75, so the half
  // vector is at 60 degrees from N, L is at 120 degrees (N.L < 0) and the sample is skipped.
  const auto cube = cubeOf(8, smooth);
  const Request skipped{8, 2, {0, 1}, std::nullopt, 3};
  const auto result = must(run(cube, skipped), "fallback");
  double worst = 0.0;
  for (std::uint32_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < 4; ++y)
      for (std::uint32_t x = 0; x < 4; ++x) {
        const Rgb want = smooth(texelDirection(4, {face, x, y}));
        const Rgb got = rgbOf(result, 1, {face, x, y});
        for (std::size_t c = 0; c < 3; ++c)
          worst = std::max(worst, std::fabs(got[c] - want[c]));
      }
  std::printf("%s: info: zero-weight fallback: max deviation from f(N) = %g\n", test_name, worst);
  check(worst < 1.5e-2,
        "no positive weight: the result is the radiance at N, not 0: " + std::to_string(worst));
}

// ---- 8. Clamp ----

void clampOption() {
  const auto cube = makeCube(16, [](const TexelPos &pos) {
    if (pos.face == 4 && pos.x == 7 && pos.y == 7)
      return Rgb{5000.0, 5000.0, 20.0}; // a firefly
    return Rgb{1.0, 0.5, -3.0};
  });
  const Request plain{16, 4, {0, 128, 128, 128}, std::nullopt, 0};
  Request limited = plain;
  limited.clamp = 10.0;
  const auto without = must(run(cube, plain), "no clamp");
  const auto with = must(run(cube, limited), "clamp");
  double max_without = 0.0;
  double max_with = 0.0;
  bool negative_kept = true;
  for (std::uint32_t mip = 0; mip < 4; ++mip) {
    const std::uint32_t n = sizeOf(16, mip);
    for (std::uint32_t face = 0; face < 6; ++face)
      for (std::uint32_t y = 0; y < n; ++y)
        for (std::uint32_t x = 0; x < n; ++x) {
          max_without = std::max(max_without, rgbOf(without, mip, {face, x, y})[0]);
          max_with = std::max(max_with, rgbOf(with, mip, {face, x, y})[0]);
          const Rgb v = rgbOf(with, mip, {face, x, y});
          negative_kept = negative_kept && v[2] <= 20.0 && v[1] <= 10.0;
        }
  }
  std::printf("%s: info: firefly 5000: max without clamp %g, with clamp 10: %g\n", test_name,
              max_without, max_with);
  check(max_without > 100.0,
        "without a clamp the firefly dominates a level: " + std::to_string(max_without));
  check(max_with <= 10.0, "with the clamp no value exceeds it: " + std::to_string(max_with));
  check(negative_kept, "channels below the clamp are used as stored");
  // Level 0: per channel (the hue changes), negative values are not changed.
  const auto level0 = readTexel(with, 0, {4, 7, 7});
  check(level0[0] == 10.0F && level0[1] == 10.0F && level0[2] == 10.0F,
        "level 0: the firefly is clamped per channel");
  const auto level0_other = readTexel(with, 0, {0, 3, 3});
  check(level0_other[0] == 1.0F && level0_other[1] == 0.5F && level0_other[2] == -3.0F,
        "level 0: values below the clamp, including a negative one, are unchanged");
  // A uniform environment with a negative channel is reproduced exactly at every level.
  const auto negative = cubeOf(8, [](const Dir &) { return Rgb{-3.0, 0.25, 40.0}; });
  Request negative_request{8, 4, {0, 9, 9, 9}, 10.0, 0};
  const auto neg = must(run(negative, negative_request), "negative");
  bool exact = true;
  for (std::uint32_t mip = 0; mip < 4; ++mip) {
    const Rgb v = rgbOf(neg, mip, {2, 0, 0});
    exact = exact && v[0] == -3.0 && v[1] == 0.25 && v[2] == 10.0;
  }
  check(exact, "the clamp is per channel and leaves negative values alone at every level");
}

// ---- 9. Determinism ----

std::uint64_t fnv1a(const std::vector<std::byte> &data) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const std::byte b : data) {
    hash ^= static_cast<std::uint64_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

struct LcgSpec {
  std::uint32_t size = 0;
  std::uint64_t seed = 0;
  double scale = 1.0;
  double offset = 0.0;
};

ImageData lcgCube(const LcgSpec &spec) {
  std::uint64_t state = spec.seed;
  return makeCube(spec.size, [&](const TexelPos &) {
    Rgb rgb{};
    for (double &channel : rgb) {
      state = state * 6364136223846793005ULL + 1442695040888963407ULL;
      channel = static_cast<double>(state >> 40) / 16777216.0 * spec.scale + spec.offset;
    }
    return rgb;
  });
}

void determinism() {
  struct Case {
    LcgSpec source;
    Request request;
    std::uint64_t golden;
  };
  // Whole results (every byte of every level). The hashes come from the Nix GCC build and must
  // hold on the Debian GCC build of the verification container.
  const std::array<Case, 3> cases = {{
      {{8, 1, 4.0, 0.0}, {8, 4, {0, 16, 32, 64}, std::nullopt, 0}, 0xa47682f33bf349f8ULL},
      {{13, 2, 17.0, -1.0}, {6, 3, {0, 24, 40}, 2.5, 5}, 0x91decddf56a85cefULL},
      {{5, 3, 1.0e6, 0.0}, {10, 4, {7, 3, 1, 9}, std::nullopt, 1000}, 0x50b6d13cf8565412ULL},
  }};
  for (const Case &item : cases) {
    const auto cube = lcgCube(item.source);
    const auto a = must(run(cube, item.request), "golden");
    const auto b = must(run(cube, item.request), "golden again");
    check(a.data == b.data, "the result is repeatable");
    const std::uint64_t hash = fnv1a(a.data);
    if (item.golden == 0)
      std::printf("%s: golden source=%u seed=%llu base=%u hash=0x%016llxULL\n", test_name,
                  item.source.size, static_cast<unsigned long long>(item.source.seed),
                  item.request.base, static_cast<unsigned long long>(hash));
    else
      check(hash == item.golden, "golden hash of the case with seed " +
                                     std::to_string(item.source.seed) + ": got " +
                                     std::to_string(hash));
  }
}

// ---- 10. Performance ----

void performance() {
  const auto cube = cubeOf(32, smooth);
  const auto start = std::chrono::steady_clock::now();
  const auto result = must(run(cube, {32, 3, {0, 64, 64}, std::nullopt, 0}), "performance");
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  const double samples = 6.0 * (16.0 * 16.0 + 8.0 * 8.0) * 64.0;
  std::printf("%s: measured 6 x 32^2 x 3 mips x 64 samples (%.0f samples) in %.3f s (%.0f ns per "
              "sample)\n",
              test_name, samples, seconds, seconds / samples * 1e9);
  check(seconds < 30.0, "the prefilter is not absurdly slow");
  check(result.mip_levels == 3, "performance result");
}

} // namespace

int main() {
  uniformEnvironment();
  levelZero();
  structure();
  errors();
  paddedLayout();
  roughnessMapping();
  energySanity();
  symmetry();
  convergence();
  zeroWeightFallback();
  clampOption();
  determinism();
  performance();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ibl-specular=PASS\n", test_name);
  return EXIT_SUCCESS;
}
