// #324: CPU image resize of Asset. This test links Terreate::Asset alone; it needs no Vulkan,
// no Graphics, no Platform, no display and no OS- or linker-specific mechanism. The expected
// values below were computed by hand (or, where marked, with an independent calculation) from
// the filters documented in image_resize.hpp and docs/architecture/asset.md.
#include <terreate/asset/image_resize.hpp>
#include <terreate/asset/mip_chain.hpp>

#include <algorithm>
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

const char *test_name = "asset.image_resize";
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

ImageData linear8(PixelFormat format, ImageExtent extent, const Bytes &values,
                  AlphaMode alpha = AlphaMode::none, std::uint32_t layers = 1) {
  return make(format, ColorInterpretation::linear, alpha, extent, values, layers);
}

ImageData gray(ImageExtent extent, const Bytes &values) {
  return linear8(PixelFormat::r8, extent, values);
}

ResizeOptions opts(const ImageExtent &size, ResizeFilter filter) {
  ResizeOptions options;
  options.width = size.width;
  options.height = size.height;
  options.filter = filter;
  return options;
}

// Resizes and validates; a failure is reported once and gives an empty image.
ImageData resize(const ImageData &image, const ResizeOptions &options, const char *what = "") {
  auto result = resizeImage(image, options);
  if (!check(result.has_value(), std::string("resize: ") + what))
    return {};
  check(validate(*result).has_value(), std::string("the result validates: ") + what);
  check(result->mip_levels == 1, std::string("the result has one level: ") + what);
  return std::move(*result);
}

ImageData resize(const ImageData &image, const ImageExtent &size, ResizeFilter filter,
                 const char *what = "") {
  return resize(image, opts(size, filter), what);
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

bool sameValues(const Bytes &a, std::initializer_list<int> b) {
  if (a.size() != b.size())
    return false;
  std::size_t i = 0;
  for (int value : b)
    if (a[i++] != value)
      return false;
  return true;
}

bool nearValues(const std::vector<float> &a, std::initializer_list<double> b, double tolerance) {
  if (a.size() != b.size())
    return false;
  std::size_t i = 0;
  for (double value : b)
    if (std::fabs(static_cast<double>(a[i++]) - value) > tolerance)
      return false;
  return true;
}

constexpr ResizeFilter kFilters[] = {ResizeFilter::nearest,  ResizeFilter::box,
                                     ResizeFilter::triangle, ResizeFilter::catmull_rom,
                                     ResizeFilter::mitchell, ResizeFilter::lanczos3};

const char *filterName(ResizeFilter filter) {
  switch (filter) {
  case ResizeFilter::nearest:
    return "nearest";
  case ResizeFilter::box:
    return "box";
  case ResizeFilter::triangle:
    return "triangle";
  case ResizeFilter::catmull_rom:
    return "catmull_rom";
  case ResizeFilter::mitchell:
    return "mitchell";
  case ResizeFilter::lanczos3:
    return "lanczos3";
  }
  return "?";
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

std::uint64_t fnv1a(const std::vector<std::byte> &data) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (std::byte b : data) {
    hash ^= static_cast<std::uint8_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

// ------------------------------------------------------------------------------------------

void nearestFilter() {
  const auto f = ResizeFilter::nearest;
  // 4 -> 2: the source pixel containing the destination centre: floor((i + 0.5) * 2) = 1, 3.
  auto out = resize(gray({4, 1, 1}, {10, 20, 30, 40}), {2, 1, 1}, f, "nearest 4x1");
  check(out.extent == ImageExtent{2, 1, 1} && sameValues(level<std::uint8_t>(out), {20, 40}),
        "nearest 4x1 -> 2x1");
  // 2x2 -> 4x4: floor((i + 0.5) / 2) = 0, 0, 1, 1: pixel replication.
  out = resize(gray({2, 2, 1}, {1, 2, 3, 4}), {4, 4, 1}, f, "nearest 2x2");
  check(sameValues(level<std::uint8_t>(out), {1, 1, 2, 2, 1, 1, 2, 2, 3, 3, 4, 4, 3, 3, 4, 4}),
        "nearest 2x2 -> 4x4 replicates");
  // 3x3 -> 2x2: floor((i + 0.5) * 1.5) = 0, 2.
  out = resize(gray({3, 3, 1}, {1, 2, 3, 4, 5, 6, 7, 8, 9}), {2, 2, 1}, f, "nearest 3x3");
  check(sameValues(level<std::uint8_t>(out), {1, 3, 7, 9}), "nearest 3x3 -> 2x2");
}

void boxFilter() {
  const auto f = ResizeFilter::box;
  auto out = resize(gray({4, 1, 1}, {10, 20, 30, 40}), {2, 1, 1}, f, "box 4x1");
  check(sameValues(level<std::uint8_t>(out), {15, 35}), "box 4x1 -> 2x1 is the mean of pairs");
  // Aligned upscale by 2: the footprint of a destination pixel lies inside one source pixel.
  out = resize(gray({2, 2, 1}, {1, 2, 3, 4}), {4, 4, 1}, f, "box 2x2");
  check(sameValues(level<std::uint8_t>(out), {1, 1, 2, 2, 1, 1, 2, 2, 3, 3, 4, 4, 3, 3, 4, 4}),
        "box 2x2 -> 4x4 replicates");
  // 3 -> 2: footprints [0, 1.5) and [1.5, 3): weights (2/3, 1/3) and (1/3, 2/3).
  // Rows: (4/3, 8/3), (13/3, 17/3), (22/3, 26/3); then (2/3, 1/3) and (1/3, 2/3) down:
  // 21/9 = 2.33, 33/9 = 3.67, 57/9 = 6.33, 69/9 = 7.67.
  out = resize(gray({3, 3, 1}, {1, 2, 3, 4, 5, 6, 7, 8, 9}), {2, 2, 1}, f, "box 3x3");
  check(sameValues(level<std::uint8_t>(out), {2, 4, 6, 8}), "box 3x3 -> 2x2");
  // 1 x N: only the height changes; 1x4 -> 1x3: footprints of 4/3 height.
  // dest0 [0, 4/3): (1, 1/3) of (10, 20); dest1 [4/3, 8/3): (2/3, 2/3) of (20, 30);
  // dest2 [8/3, 4): (1/3, 1) of (30, 50). Normalized by 4/3: 12.5, 25, 45.
  out = resize(gray({1, 4, 1}, {10, 20, 30, 50}), {1, 3, 1}, f, "box 1x4");
  check(out.extent == ImageExtent{1, 3, 1} && sameValues(level<std::uint8_t>(out), {13, 25, 45}),
        "box 1x4 -> 1x3 (12.5 rounds up)");
}

void triangleFilter() {
  const auto f = ResizeFilter::triangle;
  // 4 -> 2, scale 2, radius 2: centre 0.5 gives tap weights (1/4, 3/4, 3/4, 1/4) of 2 at
  // j = -1..2 (j = -1 is clamped to pixel 0): dest0 = 1/2 p0 + 3/8 p1 + 1/8 p2 = 50;
  // centre 2.5 mirrors: 1/8 p1 + 3/8 p2 + 1/2 p3 = 190.
  auto out = resize(gray({4, 1, 1}, {0, 80, 160, 240}), {2, 1, 1}, f, "triangle 4x1");
  check(sameValues(level<std::uint8_t>(out), {50, 190}), "triangle 4x1 -> 2x1");
  // 2 -> 4 (bilinear): centres -0.25, 0.25, 0.75, 1.25.
  out = resize(gray({2, 1, 1}, {0, 100}), {4, 1, 1}, f, "triangle 2x1");
  check(sameValues(level<std::uint8_t>(out), {0, 25, 75, 100}), "triangle 2x1 -> 4x1");
  // 2x2 -> 4x4 is separable: the rows of the vertical blend of the horizontal results.
  out = resize(gray({2, 2, 1}, {0, 100, 100, 200}), {4, 4, 1}, f, "triangle 2x2");
  check(sameValues(level<std::uint8_t>(out),
                   {0, 25, 75, 100, 25, 50, 100, 125, 75, 100, 150, 175, 100, 125, 175, 200}),
        "triangle 2x2 -> 4x4");
}

void cubicFilters() {
  // Catmull-Rom, 4 -> 2 (radius 4 in source units): weights of the pixels for centre 0.5 are
  // (1/2, 0.43359375, 0.11328125, -0.046875): 0.43359375 * 80 + 0.11328125 * 160 - 0.046875 *
  // 240 = 41.5625 (rounds to 42); the mirrored centre gives 198.4375.
  auto out = resize(gray({4, 1, 1}, {0, 80, 160, 240}), {2, 1, 1}, ResizeFilter::catmull_rom,
                    "catmull_rom 4x1");
  check(sameValues(level<std::uint8_t>(out), {42, 198}), "catmull_rom 4x1 -> 2x1");
  // Mitchell: weights (1/2, 0.391059028, 0.128038194, -0.019097222): 47.1875 and 192.8125.
  out =
      resize(gray({4, 1, 1}, {0, 80, 160, 240}), {2, 1, 1}, ResizeFilter::mitchell, "mitchell 4x1");
  check(sameValues(level<std::uint8_t>(out), {47, 193}), "mitchell 4x1 -> 2x1");
  // Catmull-Rom overshoot while enlarging 4 -> 8 (float: no clamp). Centre 0.75 sits before the
  // step 0, 0, 1, 1: taps -1..2 weigh (-0.0234375, 0.2265625, 0.8671875, -0.0703125), so the
  // value is exactly -0.0703125 (a negative lobe), and centre 1.25 gives 0.203125.
  const std::vector<float> step{0.0F, 0.0F, 1.0F, 1.0F};
  const auto fl = make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
                       ImageExtent{4, 1, 1}, step);
  const auto up = resize(fl, {8, 1, 1}, ResizeFilter::catmull_rom, "catmull_rom float");
  const auto values = level<float>(up);
  check(values.size() == 8 && values[2] == -0.0703125F && values[3] == 0.203125F &&
            values[4] == 0.796875F && values[5] == 1.0703125F && values[7] == 1.0F,
        "catmull_rom overshoots and is not clamped for floats");
  // The same data in 8 bits clamps to 0..255.
  const auto up8 = resize(gray({4, 1, 1}, {0, 0, 255, 255}), {8, 1, 1}, ResizeFilter::catmull_rom,
                          "catmull_rom clamp");
  const auto v8 = level<std::uint8_t>(up8);
  check(v8.size() == 8 && v8[2] == 0 && v8[5] == 255 && v8[0] == 0 && v8[7] == 255,
        "overshoot is clamped to the integer range");
}

void lanczosFilter() {
  // Independent calculation (sinc(x) * sinc(x / 3), edge clamp, normalized taps) for the
  // enlargement 2 -> 4 of (0, 1): -0.10316235, 0.210391576, 0.789608424, 1.10316235.
  const std::vector<float> two{0.0F, 1.0F};
  const auto fl = make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
                       ImageExtent{2, 1, 1}, two);
  const auto up = resize(fl, {4, 1, 1}, ResizeFilter::lanczos3, "lanczos float");
  check(nearValues(level<float>(up), {-0.10316235, 0.210391576, 0.789608424, 1.10316235}, 1e-6),
        "lanczos3 2x1 -> 4x1");
  const auto up8 =
      resize(gray({2, 1, 1}, {0, 255}), {4, 1, 1}, ResizeFilter::lanczos3, "lanczos 8 bit");
  check(sameValues(level<std::uint8_t>(up8), {0, 54, 201, 255}),
        "lanczos3 8-bit clamps and rounds");
  // 4 -> 2 (0, 80, 160, 240): 37.7379 and 202.2621.
  const auto down =
      resize(gray({4, 1, 1}, {0, 80, 160, 240}), {2, 1, 1}, ResizeFilter::lanczos3, "lanczos 4x1");
  check(sameValues(level<std::uint8_t>(down), {38, 202}), "lanczos3 4x1 -> 2x1");
}

void identitySize() {
  const Bytes pixels = noise(std::size_t{35}, Seed{11});
  const auto image = gray({7, 5, 1}, pixels);
  for (ResizeFilter filter : kFilters) {
    const auto out = resize(image, {7, 5, 1}, filter, filterName(filter));
    if (filter == ResizeFilter::mitchell) {
      // Mitchell is not interpolating: weights (1/18, 16/18, 1/18) blur a same-size resize.
      check(level<std::uint8_t>(out) != pixels, "mitchell changes the pixels at the identity size");
    } else {
      check(level<std::uint8_t>(out) == pixels,
            std::string(filterName(filter)) + " reproduces the pixels at the identity size");
    }
  }
  // Mitchell at the identity size, by hand: 3x1 (0, 90, 180) -> (17/18 * 0 + 1/18 * 90, 90, ...)
  const auto m =
      resize(gray({3, 1, 1}, {0, 90, 180}), {3, 1, 1}, ResizeFilter::mitchell, "mitchell identity");
  check(sameValues(level<std::uint8_t>(m), {5, 90, 175}),
        "mitchell identity weights 1/18, 16/18, 1/18");
  // The identity of every sRGB code and every filter that interpolates.
  Bytes all(256);
  for (std::size_t i = 0; i < all.size(); ++i)
    all[i] = static_cast<std::uint8_t>(i);
  const auto srgb = make(PixelFormat::r8, ColorInterpretation::srgb, AlphaMode::none,
                         ImageExtent{256, 1, 1}, all);
  for (ResizeFilter filter : kFilters) {
    if (filter == ResizeFilter::mitchell)
      continue;
    check(level<std::uint8_t>(resize(srgb, {256, 1, 1}, filter, "srgb identity")) == all,
          std::string("srgb identity for ") + filterName(filter));
  }
}

void srgbHandling() {
  const auto image = make(PixelFormat::r8, ColorInterpretation::srgb, AlphaMode::none,
                          ImageExtent{2, 1, 1}, Bytes{0, 255});
  auto out = resize(image, {1, 1, 1}, ResizeFilter::box, "srgb linear light");
  // Linear mean 0.5 encodes to 187.5... -> 188, as in the mip chain.
  check(sameValues(level<std::uint8_t>(out), {188}), "sRGB is filtered in linear light");
  auto options = opts({1, 1, 1}, ResizeFilter::box);
  options.filter_in_stored_space = true;
  out = resize(image, options, "srgb stored space");
  check(sameValues(level<std::uint8_t>(out), {128}), "stored-space filtering averages the codes");
  check(out.interpretation == ColorInterpretation::srgb, "the interpretation is kept");
  // The alpha component of an rgba image is linear: it is never decoded.
  const auto rgba = make(PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::none,
                         ImageExtent{2, 1, 1}, Bytes{0, 0, 0, 100, 255, 255, 255, 200});
  out = resize(rgba, {1, 1, 1}, ResizeFilter::box, "srgb rgba");
  check(sameValues(level<std::uint8_t>(out), {188, 188, 188, 150}), "sRGB alpha is linear");
  // Linear data is not touched by the transfer function.
  out = resize(gray({2, 1, 1}, {0, 255}), {1, 1, 1}, ResizeFilter::box, "linear");
  check(sameValues(level<std::uint8_t>(out), {128}), "linear data is averaged as stored");
  // The option is ignored for non-sRGB images.
  out = resize(gray({2, 1, 1}, {0, 255}), options, "linear with stored space");
  check(sameValues(level<std::uint8_t>(out), {128}),
        "filter_in_stored_space is ignored for linear");
}

void alphaModes() {
  const Bytes two{100, 0, 0, 50, 200, 0, 0, 150};
  auto out = resize(linear8(PixelFormat::rgba8, {2, 1, 1}, two, AlphaMode::straight), {1, 1, 1},
                    ResizeFilter::box, "straight");
  // r = (50 * 100 + 150 * 200) / 200 = 175, a = 100.
  check(sameValues(level<std::uint8_t>(out), {175, 0, 0, 100}), "straight alpha weights colors");
  out = resize(linear8(PixelFormat::rgba8, {2, 1, 1}, two, AlphaMode::premultiplied), {1, 1, 1},
               ResizeFilter::box, "premultiplied");
  check(sameValues(level<std::uint8_t>(out), {150, 0, 0, 100}), "premultiplied is a plain mean");
  out = resize(linear8(PixelFormat::rgba8, {2, 1, 1}, two, AlphaMode::none), {1, 1, 1},
               ResizeFilter::box, "none");
  check(sameValues(level<std::uint8_t>(out), {150, 0, 0, 100}), "no alpha is a plain mean");
  check(out.alpha == AlphaMode::none, "the alpha mode is kept");
  out = resize(linear8(PixelFormat::rgba8, {2, 1, 1}, {200, 10, 20, 255, 0, 100, 40, 0},
                       AlphaMode::straight),
               {1, 1, 1}, ResizeFilter::box, "transparent neighbour");
  check(sameValues(level<std::uint8_t>(out), {200, 10, 20, 128}),
        "a transparent texel does not bleed its color");
  out = resize(
      linear8(PixelFormat::rgba8, {2, 1, 1}, {10, 20, 30, 0, 20, 40, 60, 0}, AlphaMode::straight),
      {1, 1, 1}, ResizeFilter::box, "all transparent");
  check(sameValues(level<std::uint8_t>(out), {15, 30, 45, 0}),
        "zero alpha weight gives the plain filtered color");
  // sRGB and straight alpha: the opaque texel's color survives exactly.
  out = resize(make(PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::straight,
                    ImageExtent{2, 1, 1}, Bytes{200, 100, 50, 255, 0, 0, 0, 0}),
               {1, 1, 1}, ResizeFilter::box, "srgb straight");
  check(sameValues(level<std::uint8_t>(out), {200, 100, 50, 128}), "sRGB straight alpha");
  // Float straight alpha: r = 0.25 * 1 / 2 / 0.5 = 0.25, g = 0.75 * 1 / 2 / 0.5 = 0.75, a = 0.5.
  const std::vector<float> f{1.0F, 0.0F, 0.0F, 0.25F, 0.0F, 1.0F, 0.0F, 0.75F};
  const auto fl = resize(make(PixelFormat::rgba32f, ColorInterpretation::linear,
                              AlphaMode::straight, ImageExtent{2, 1, 1}, f),
                         {1, 1, 1}, ResizeFilter::box, "float straight");
  check(nearValues(level<float>(fl), {0.25, 0.75, 0.0, 0.5}, 1e-7), "float straight alpha");
  // Straight alpha with a negative lobe: the result stays valid and is clamped.
  const auto lobe = resize(linear8(PixelFormat::rgba8, {4, 1, 1},
                                   {255, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0},
                                   AlphaMode::straight),
                           {8, 1, 1}, ResizeFilter::lanczos3, "straight lobe");
  check(lobe.data.size() == 32, "straight alpha with ringing validates");
}

void normalMaps() {
  const Bytes normals{255, 128, 128, 255, 128, 255, 128, 255};
  const auto image = make(PixelFormat::rgba8, ColorInterpretation::normal_map, AlphaMode::none,
                          ImageExtent{2, 1, 1}, normals);
  // Mean (191.5, 191.5, 128): x = y = 64, z = 0.5 about 127.5; length 90.51; scaled to 127.5.
  auto out = resize(image, {1, 1, 1}, ResizeFilter::box, "normal map");
  check(sameValues(level<std::uint8_t>(out), {218, 218, 128, 255}), "normals are renormalized");
  auto options = opts({1, 1, 1}, ResizeFilter::box);
  options.renormalize_normals = false;
  out = resize(image, options, "normal map plain");
  check(sameValues(level<std::uint8_t>(out), {192, 192, 128, 255}),
        "without the option the mean is stored (191.5 rounds up)");
  check(out.interpretation == ColorInterpretation::normal_map, "the interpretation is kept");
  // rg8 normal map: no implied z is renormalized.
  const auto rg = resize(make(PixelFormat::rg8, ColorInterpretation::normal_map, AlphaMode::none,
                              ImageExtent{2, 1, 1}, Bytes{255, 128, 128, 255}),
                         {1, 1, 1}, ResizeFilter::box, "rg normal map");
  check(sameValues(level<std::uint8_t>(rg), {192, 192}),
        "two-component normals are not renormalized");
  // A vector that cancels out (length below 1e-6 of the half range) is left as it is.
  const auto zero =
      resize(make(PixelFormat::rgba8, ColorInterpretation::normal_map, AlphaMode::none,
                  ImageExtent{2, 1, 1}, Bytes{255, 255, 255, 255, 0, 0, 0, 255}),
             {1, 1, 1}, ResizeFilter::box, "zero normal");
  check(level<std::uint8_t>(zero).size() == 4, "a zero-length vector validates");
  // 16-bit normals.
  const std::vector<std::uint16_t> n16{65535, 32768, 32768, 65535, 32768, 65535, 32768, 65535};
  const auto out16 = resize(make(PixelFormat::rgba16, ColorInterpretation::normal_map,
                                 AlphaMode::none, ImageExtent{2, 1, 1}, n16),
                            {1, 1, 1}, ResizeFilter::box, "rgba16 normal map");
  const auto v16 = level<std::uint16_t>(out16);
  check(v16.size() == 4 && v16[0] == v16[1] && v16[0] > 55000 && v16[0] < 56000 && v16[3] == 65535,
        "16-bit normals are renormalized");
}

void pixelFormats() {
  // 8 bit: rg8, rgb8.
  auto out = resize(linear8(PixelFormat::rg8, {2, 1, 1}, {0, 100, 100, 200}), {1, 1, 1},
                    ResizeFilter::box, "rg8");
  check(sameValues(level<std::uint8_t>(out), {50, 150}), "rg8");
  out = resize(linear8(PixelFormat::rgb8, {2, 1, 1}, {0, 10, 20, 100, 110, 120}), {1, 1, 1},
               ResizeFilter::box, "rgb8");
  check(sameValues(level<std::uint8_t>(out), {50, 60, 70}), "rgb8");
  // 16 bit: r16 (33767.5 rounds up), rg16, rgba16.
  const auto r16 =
      resize(make(PixelFormat::r16, ColorInterpretation::linear, AlphaMode::none,
                  ImageExtent{4, 1, 1}, std::vector<std::uint16_t>{0, 1000, 2000, 65535}),
             {2, 1, 1}, ResizeFilter::box, "r16");
  check(level<std::uint16_t>(r16) == std::vector<std::uint16_t>{500, 33768}, "r16");
  const auto rg16 =
      resize(make(PixelFormat::rg16, ColorInterpretation::linear, AlphaMode::none,
                  ImageExtent{2, 1, 1}, std::vector<std::uint16_t>{0, 65535, 65535, 0}),
             {1, 1, 1}, ResizeFilter::box, "rg16");
  check(level<std::uint16_t>(rg16) == std::vector<std::uint16_t>{32768, 32768}, "rg16");
  const auto rgba16 = resize(make(PixelFormat::rgba16, ColorInterpretation::linear,
                                  AlphaMode::straight, ImageExtent{2, 1, 1},
                                  std::vector<std::uint16_t>{1000, 0, 0, 0, 3000, 0, 0, 65535}),
                             {1, 1, 1}, ResizeFilter::box, "rgba16");
  // Straight: the transparent texel does not count: r = 3000, a = 32767.5 -> 32768.
  check(level<std::uint16_t>(rgba16) == std::vector<std::uint16_t>{3000, 0, 0, 32768}, "rgba16");
  // 32-bit float: values are not clamped; r32f, rg32f.
  const auto r32 = resize(make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
                               ImageExtent{4, 1, 1}, std::vector<float>{0.0F, 1.0F, 2.0F, -3.0F}),
                          {2, 1, 1}, ResizeFilter::box, "r32f");
  check(level<float>(r32) == std::vector<float>{0.5F, -0.5F}, "r32f keeps negative values");
  const auto rg32 = resize(make(PixelFormat::rg32f, ColorInterpretation::linear, AlphaMode::none,
                                ImageExtent{2, 1, 1}, std::vector<float>{0.0F, 4.0F, 2.0F, 8.0F}),
                           {1, 1, 1}, ResizeFilter::box, "rg32f");
  check(level<float>(rg32) == std::vector<float>{1.0F, 6.0F}, "rg32f");
  // NaN and infinity follow IEEE: nearest does not see them where they are not sampled, a
  // kernel that reaches them spreads them.
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const auto special = make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
                            ImageExtent{4, 1, 1}, std::vector<float>{nan, 1.0F, inf, 2.0F});
  const auto sn = level<float>(resize(special, {2, 1, 1}, ResizeFilter::nearest, "nan nearest"));
  check(sn.size() == 2 && sn[0] == 1.0F && sn[1] == 2.0F, "nearest skips unsampled NaN");
  const auto sb = level<float>(resize(special, {2, 1, 1}, ResizeFilter::box, "nan box"));
  check(sb.size() == 2 && std::isnan(sb[0]) && std::isinf(sb[1]), "box spreads NaN and infinity");
  // A finite result above the float range becomes infinity (no undefined conversion).
  const float big = std::numeric_limits<float>::max();
  const auto huge = resize(make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
                                ImageExtent{4, 1, 1}, std::vector<float>{0.0F, big, big, 0.0F}),
                           {8, 1, 1}, ResizeFilter::catmull_rom, "overflow");
  const auto hv = level<float>(huge);
  check(hv.size() == 8 && !std::isnan(hv[3]) && !std::isnan(hv[4]) && hv[3] > big * 0.9F,
        "values near the float maximum stay finite or become infinity, never NaN");
}

void layersMipsAndPitch() {
  const Bytes both{0, 80, 160, 240, 240, 160, 80, 0};
  const auto layered = linear8(PixelFormat::r8, {4, 1, 1}, both, AlphaMode::none, 2);
  const auto out = resize(layered, {2, 1, 1}, ResizeFilter::triangle, "layers");
  check(out.array_layers == 2, "the layer count is kept");
  const auto single0 =
      resize(gray({4, 1, 1}, {0, 80, 160, 240}), {2, 1, 1}, ResizeFilter::triangle);
  const auto single1 =
      resize(gray({4, 1, 1}, {240, 160, 80, 0}), {2, 1, 1}, ResizeFilter::triangle);
  check(level<std::uint8_t>(out, 0, 0) == level<std::uint8_t>(single0) &&
            level<std::uint8_t>(out, 0, 1) == level<std::uint8_t>(single1) &&
            sameValues(level<std::uint8_t>(out, 0, 1), {190, 50}),
        "every layer equals the single-image result");

  // Mip levels are dropped: only level 0 is read and the result has one level.
  const auto base = gray({4, 4, 1}, noise(16, Seed{5}));
  const auto chain = terreate::unwrap(generateMipChain(base));
  check(chain.mip_levels == 3, "fixture has three mip levels");
  const auto from_chain = resize(chain, {2, 2, 1}, ResizeFilter::catmull_rom, "mips dropped");
  const auto from_base = resize(base, {2, 2, 1}, ResizeFilter::catmull_rom, "base only");
  check(from_chain.mip_levels == 1 && from_chain.data == from_base.data &&
            from_chain.subresources.size() == 1,
        "an input with mip levels resizes its base level and yields one level");

  // Padded rows: 3x2 with a row pitch of 5 (junk in the padding).
  ImageData padded;
  padded.format = PixelFormat::r8;
  padded.interpretation = ColorInterpretation::linear;
  padded.extent = {3, 2, 1};
  padded.data = {std::byte{10}, std::byte{20}, std::byte{30}, std::byte{0xEE}, std::byte{0xEE},
                 std::byte{40}, std::byte{50}, std::byte{60}, std::byte{0xEE}, std::byte{0xEE}};
  padded.subresources = {ImageSubresource{0, 0, 0, 5, 10}};
  check(validate(padded).has_value(), "the padded fixture validates");
  for (ResizeFilter filter : kFilters) {
    const auto a = resize(padded, {2, 3, 1}, filter, "padded");
    const auto b = resize(gray({3, 2, 1}, {10, 20, 30, 40, 50, 60}), {2, 3, 1}, filter, "tight");
    check(a.data == b.data && a.subresources == b.subresources,
          std::string("pitch padding does not change the result of ") + filterName(filter));
  }
  // The result is tightly packed.
  const auto packed = resize(padded, {3, 2, 1}, ResizeFilter::nearest, "packed");
  check(packed.subresources[0].row_pitch == 3 && packed.data.size() == 6, "the result is tight");
}

void metadata() {
  ImageData image = gray({2, 2, 1}, {1, 2, 3, 4});
  image.custom.push_back({"key", std::string("value")});
  image.unsupported.push_back({"color-profile", "ICC", "dropped"});
  const auto out = resize(image, {1, 1, 1}, ResizeFilter::box, "metadata");
  check(out.custom == image.custom && out.unsupported == image.unsupported &&
            out.format == image.format && out.interpretation == image.interpretation &&
            out.alpha == image.alpha,
        "format, interpretation, alpha mode, custom and unsupported are carried over");
}

void errors() {
  const auto image = gray({2, 2, 1}, {1, 2, 3, 4});
  // The filter is required.
  ResizeOptions unset;
  unset.width = 2;
  unset.height = 2;
  check(!unset.filter.has_value(), "ResizeOptions has no default filter");
  check(hasError(resizeImage(image, unset), ImageProcessError::filter_not_selected),
        "filter_not_selected");
  check(hasError(resizeImage(image, {}), ImageProcessError::filter_not_selected),
        "an all-default option set is refused");
  ResizeFilter bogus = ResizeFilter::box;
  const std::uint8_t bogus_raw = 200;
  static_assert(sizeof bogus == sizeof bogus_raw);
  std::memcpy(&bogus, &bogus_raw, sizeof bogus);
  auto options = opts({2, 2, 1}, bogus);
  check(hasError(resizeImage(image, options), ImageProcessError::invalid_filter), "invalid_filter");
  // Extent.
  check(hasError(resizeImage(image, opts({0, 2, 1}, ResizeFilter::box)),
                 ImageProcessError::invalid_extent),
        "zero width");
  check(hasError(resizeImage(image, opts({2, 0, 1}, ResizeFilter::box)),
                 ImageProcessError::invalid_extent),
        "zero height");
  // 3D is not supported.
  const auto volume = linear8(PixelFormat::r8, {2, 2, 2}, {1, 2, 3, 4, 5, 6, 7, 8});
  check(validate(volume).has_value(), "the volume fixture validates");
  check(hasError(resizeImage(volume, opts({1, 1, 1}, ResizeFilter::box)),
                 ImageProcessError::unsupported_volume),
        "a 3D input is unsupported_volume");
  // An invalid input returns its ImageDataError unchanged, even before option checks.
  ImageData broken = image;
  broken.data.pop_back();
  check(hasError(resizeImage(broken, opts({1, 1, 1}, ResizeFilter::box)),
                 ImageDataError::data_out_of_bounds),
        "invalid input image");
  check(hasError(resizeImage(broken, unset), ImageDataError::data_out_of_bounds),
        "the input is validated first");
  // Limits come before any allocation.
  check(hasError(resizeImage(image, opts({100000, 1, 1}, ResizeFilter::box)),
                 DecodeError::dimension_exceeded),
        "a dimension above max_dimension");
  check(hasError(resizeImage(image, opts({16384, 16384, 1}, ResizeFilter::lanczos3)),
                 DecodeError::pixel_count_exceeded),
        "a pixel count above max_pixels");
  options = opts({1U << 26, 1, 1}, ResizeFilter::box);
  options.limits.max_dimension = std::numeric_limits<std::uint32_t>::max();
  options.limits.max_pixels = std::numeric_limits<std::uint64_t>::max();
  check(hasError(resizeImage(image, options), ImageProcessError::intermediate_too_large),
        "limits raised: the temporary memory limit still refuses before allocating");
  // A result size beyond std::size_t is the packedLayout error.
  const auto rgba32 = make(PixelFormat::rgba32f, ColorInterpretation::linear, AlphaMode::none,
                           ImageExtent{1, 1, 1}, std::vector<float>{0, 0, 0, 0});
  options = opts({1U << 30, 1U << 30, 1}, ResizeFilter::nearest);
  options.limits.max_dimension = std::numeric_limits<std::uint32_t>::max();
  options.limits.max_pixels = std::numeric_limits<std::uint64_t>::max();
  check(hasError(resizeImage(rgba32, options), ImageDataError::size_overflow),
        "a result beyond std::size_t is size_overflow");
  options = opts({0xFFFFFFFFU, 1, 1}, ResizeFilter::nearest);
  options.limits.max_dimension = std::numeric_limits<std::uint32_t>::max();
  options.limits.max_pixels = std::numeric_limits<std::uint64_t>::max();
  check(hasError(resizeImage(image, options), ImageProcessError::size_overflow),
        "a dimension above 2^30 is ImageProcessError::size_overflow");
  // The named memory limit.
  options = opts({4, 4, 1}, ResizeFilter::box);
  options.max_intermediate_bytes = 16;
  check(hasError(resizeImage(image, options), ImageProcessError::intermediate_too_large),
        "intermediate_too_large");
  options.max_intermediate_bytes = 1 << 20;
  check(resizeImage(image, options).has_value(), "a sufficient limit succeeds");
  // Error codes belong to the documented category.
  const auto code = make_error_code(ImageProcessError::filter_not_selected);
  check(std::string(code.category().name()) == "terreate.asset.image_process" &&
            !code.message().empty(),
        "the category is named");
  for (auto e : {ImageProcessError::invalid_extent, ImageProcessError::invalid_filter,
                 ImageProcessError::filter_not_selected, ImageProcessError::unsupported_format,
                 ImageProcessError::unsupported_volume, ImageProcessError::intermediate_too_large,
                 ImageProcessError::size_overflow})
    check(make_error_code(e).message() != "unknown image processing error",
          "every code has a message");
}

// A straightforward double-precision reference (libm, 2D, no separation): independent of the
// library's tap tables.
struct RefAxis {
  std::vector<std::pair<int, double>> taps;
};

double refKernel(ResizeFilter filter, double x) {
  const double ax = std::fabs(x);
  const double pi = 3.14159265358979323846;
  switch (filter) {
  case ResizeFilter::triangle:
    return ax < 1 ? 1 - ax : 0;
  case ResizeFilter::catmull_rom: {
    const double a = -0.5;
    if (ax <= 1)
      return (a + 2) * ax * ax * ax - (a + 3) * ax * ax + 1;
    if (ax < 2)
      return a * ax * ax * ax - 5 * a * ax * ax + 8 * a * ax - 4 * a;
    return 0;
  }
  case ResizeFilter::mitchell: {
    const double b = 1.0 / 3.0;
    const double c = 1.0 / 3.0;
    if (ax < 1)
      return ((12 - 9 * b - 6 * c) * ax * ax * ax + (-18 + 12 * b + 6 * c) * ax * ax +
              (6 - 2 * b)) /
             6;
    if (ax < 2)
      return ((-b - 6 * c) * ax * ax * ax + (6 * b + 30 * c) * ax * ax + (-12 * b - 48 * c) * ax +
              (8 * b + 24 * c)) /
             6;
    return 0;
  }
  case ResizeFilter::lanczos3:
    if (ax == 0)
      return 1;
    if (ax >= 3)
      return 0;
    return std::sin(pi * ax) / (pi * ax) * std::sin(pi * ax / 3) / (pi * ax / 3);
  default:
    return 0;
  }
}

struct RefSize {
  int n;
  int m;
};

RefAxis refAxis(ResizeFilter filter, RefSize size, int i) {
  const int n = size.n;
  const int m = size.m;
  RefAxis axis;
  const double scale = static_cast<double>(n) / m;
  if (filter == ResizeFilter::nearest) {
    axis.taps.emplace_back(static_cast<int>(std::floor((i + 0.5) * scale)), 1.0);
    return axis;
  }
  if (filter == ResizeFilter::box) {
    const double lo = i * scale;
    const double hi = (i + 1) * scale;
    for (int j = 0; j < n; ++j) {
      const double overlap = std::min(hi, j + 1.0) - std::max(lo, static_cast<double>(j));
      if (overlap > 1e-12)
        axis.taps.emplace_back(j, overlap);
    }
  } else {
    const double centre = (i + 0.5) * scale - 0.5;
    const double fs = std::max(1.0, scale);
    for (int j = -8 * static_cast<int>(std::ceil(fs)) - 8;
         j < n + 8 * static_cast<int>(std::ceil(fs)) + 8; ++j) {
      const double w = refKernel(filter, (j - centre) / fs);
      if (w != 0)
        axis.taps.emplace_back(std::clamp(j, 0, n - 1), w);
    }
  }
  double sum = 0;
  for (const auto &t : axis.taps)
    sum += t.second;
  for (auto &t : axis.taps)
    t.second /= sum;
  return axis;
}

void referenceOracle() {
  struct Case {
    ImageExtent from;
    ImageExtent to;
  };
  const Case cases[] = {{{7, 5, 1}, {3, 4, 1}}, {{3, 3, 1}, {7, 6, 1}},  {{5, 5, 1}, {5, 5, 1}},
                        {{9, 1, 1}, {4, 1, 1}}, {{1, 9, 1}, {1, 13, 1}}, {{16, 12, 1}, {4, 3, 1}},
                        {{6, 4, 1}, {10, 9, 1}}};
  for (const Case &c : cases) {
    const auto count = static_cast<std::size_t>(c.from.width) * c.from.height;
    const Bytes pixels = noise(count, Seed{c.from.width * 31U + c.from.height});
    const auto image = gray(c.from, pixels);
    std::vector<float> floats(count);
    for (std::size_t i = 0; i < count; ++i)
      floats[i] = static_cast<float>(pixels[i]) / 255.0F;
    const auto fimage =
        make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none, c.from, floats);
    for (ResizeFilter filter : kFilters) {
      const auto out = resize(image, c.to, filter, "oracle 8-bit");
      const auto fout = resize(fimage, c.to, filter, "oracle float");
      const auto got = level<std::uint8_t>(out);
      const auto fgot = level<float>(fout);
      bool ok = got.size() == static_cast<std::size_t>(c.to.width) * c.to.height &&
                fgot.size() == got.size();
      double worst = 0;
      for (std::uint32_t y = 0; ok && y < c.to.height; ++y) {
        const RefAxis ay =
            refAxis(filter, {static_cast<int>(c.from.height), static_cast<int>(c.to.height)},
                    static_cast<int>(y));
        for (std::uint32_t x = 0; x < c.to.width; ++x) {
          const RefAxis ax =
              refAxis(filter, {static_cast<int>(c.from.width), static_cast<int>(c.to.width)},
                      static_cast<int>(x));
          double value = 0;
          for (const auto &ty : ay.taps)
            for (const auto &tx : ax.taps)
              value += ty.second * tx.second *
                       pixels[static_cast<std::size_t>(ty.first) * c.from.width +
                              static_cast<std::size_t>(tx.first)];
          const std::size_t at = static_cast<std::size_t>(y) * c.to.width + x;
          const double expected = std::clamp(std::floor(value + 0.5), 0.0, 255.0);
          worst = std::max(worst, std::fabs(expected - got[at]));
          const double fexpected = value / 255.0;
          if (std::fabs(fexpected - static_cast<double>(fgot[at])) > 2e-6)
            ok = false;
        }
      }
      check(ok && worst <= 1.0, std::string("reference oracle: ") + filterName(filter) + " " +
                                    std::to_string(c.from.width) + "x" +
                                    std::to_string(c.from.height) + " -> " +
                                    std::to_string(c.to.width) + "x" + std::to_string(c.to.height));
    }
  }
}

// Box with an exact factor of 2 (and the odd extents of the mip rule) is the mip chain filter.
void mipChainCrossCheck() {
  struct Fixture {
    PixelFormat format;
    ColorInterpretation interpretation;
    AlphaMode alpha;
    ImageExtent extent;
  };
  const Fixture fixtures[] = {
      {PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none, {4, 4, 1}},
      {PixelFormat::rgba8, ColorInterpretation::linear, AlphaMode::none, {8, 2, 1}},
      {PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::none, {6, 4, 1}},
      {PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::straight, {4, 4, 1}},
      {PixelFormat::rgba8, ColorInterpretation::linear, AlphaMode::premultiplied, {4, 2, 1}},
      {PixelFormat::rgba8, ColorInterpretation::normal_map, AlphaMode::none, {4, 4, 1}},
      {PixelFormat::rg8, ColorInterpretation::srgb, AlphaMode::none, {2, 2, 1}},
      {PixelFormat::rgb8, ColorInterpretation::linear, AlphaMode::none, {5, 3, 1}},
      {PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none, {7, 5, 1}},
  };
  std::uint32_t seed = 100;
  for (const Fixture &f : fixtures) {
    const std::size_t bytes =
        static_cast<std::size_t>(f.extent.width) * f.extent.height * byteSize(f.format);
    const auto image =
        make(f.format, f.interpretation, f.alpha, f.extent, noise(bytes, Seed{++seed}));
    const auto chain = terreate::unwrap(generateMipChain(image, {.levels = 2}));
    const ImageExtent half = chain.mipExtent(1);
    const auto resized = resize(image, half, ResizeFilter::box, "mip cross-check");
    check(level<std::uint8_t>(resized) == level<std::uint8_t>(chain, 1),
          "box resize equals mip level 1: " + std::to_string(f.extent.width) + "x" +
              std::to_string(f.extent.height) + " format " +
              std::to_string(static_cast<int>(f.format)));
  }
  // Without renormalization as well.
  const auto nm = make(PixelFormat::rgba8, ColorInterpretation::normal_map, AlphaMode::none,
                       ImageExtent{4, 4, 1}, noise(64, Seed{9}));
  const auto chain =
      terreate::unwrap(generateMipChain(nm, {.levels = 2, .renormalize_normals = false}));
  auto options = opts({2, 2, 1}, ResizeFilter::box);
  options.renormalize_normals = false;
  check(level<std::uint8_t>(resize(nm, options, "mip cross-check plain")) ==
            level<std::uint8_t>(chain, 1),
        "box resize equals mip level 1 without renormalization");
  // 16-bit and float.
  std::vector<std::uint16_t> v16(16);
  for (std::size_t i = 0; i < v16.size(); ++i)
    v16[i] = static_cast<std::uint16_t>(i * 4099 + 17);
  const auto i16 = make(PixelFormat::r16, ColorInterpretation::linear, AlphaMode::none,
                        ImageExtent{4, 4, 1}, v16);
  check(level<std::uint16_t>(resize(i16, {2, 2, 1}, ResizeFilter::box)) ==
            level<std::uint16_t>(terreate::unwrap(generateMipChain(i16, {.levels = 2})), 1),
        "box resize equals mip level 1 for 16 bit");
}

void determinism() {
  const auto image = make(PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::straight,
                          ImageExtent{37, 23, 1}, noise(std::size_t{37} * 23 * 4, Seed{77}));
  for (ResizeFilter filter : kFilters) {
    const auto a = resize(image, {19, 31, 1}, filter, "run 1");
    const auto b = resize(image, {19, 31, 1}, filter, "run 2");
    check(!a.data.empty() && a.data == b.data,
          std::string("two runs give identical bytes: ") + filterName(filter));
  }
  // Golden hashes: the bytes are the same on every platform and compiler (these values were
  // taken from the Nix GCC build and must hold on Debian GCC, Clang and other platforms).
  struct Golden {
    ResizeFilter filter;
    std::uint64_t hash;
  };
  const Golden golden[] = {
      {ResizeFilter::nearest, 0x83a091ef5cd81a65ULL},
      {ResizeFilter::box, 0x0337336a22933b7fULL},
      {ResizeFilter::triangle, 0x7eb31bf3ae0a9a43ULL},
      {ResizeFilter::catmull_rom, 0xe6084cfd468a9786ULL},
      {ResizeFilter::mitchell, 0xcde5314999a0afbdULL},
      {ResizeFilter::lanczos3, 0x9dbb600638c5471aULL},
  };
  for (const Golden &g : golden) {
    const auto out = resize(image, {19, 31, 1}, g.filter, "golden");
    if (!check(fnv1a(out.data) == g.hash, std::string("golden hash of ") + filterName(g.filter)))
      std::fprintf(stderr, "  actual 0x%016llxULL\n",
                   static_cast<unsigned long long>(fnv1a(out.data)));
  }
  // Float with an enlargement and a reduction, all filters.
  std::vector<float> floats(std::size_t{16} * 9);
  const Bytes raw = noise(floats.size(), Seed{5});
  for (std::size_t i = 0; i < floats.size(); ++i)
    floats[i] = static_cast<float>(raw[i]) * 0.0078125F - 0.5F;
  const auto fimage = make(PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
                           ImageExtent{16, 9, 1}, floats);
  const std::uint64_t float_golden[] = {0x31c33102eacb1117ULL, 0x319b53a0502b4a66ULL,
                                        0x0fb2045c6c08c89aULL, 0x535ac5002012f790ULL,
                                        0x306620b3bcfccc53ULL, 0x3c903035e3a6c0f7ULL};
  std::size_t index = 0;
  for (ResizeFilter filter : kFilters) {
    const auto big = resize(fimage, {23, 14, 1}, filter, "float golden");
    const auto small = resize(fimage, {5, 4, 1}, filter, "float golden");
    const std::uint64_t h = fnv1a(big.data) * 31U + fnv1a(small.data);
    if (!check(h == float_golden[index], std::string("float golden hash of ") + filterName(filter)))
      std::fprintf(stderr, "  actual 0x%016llxULL\n", static_cast<unsigned long long>(h));
    ++index;
  }
}

void inputUnchanged() {
  const auto image = gray({4, 4, 1}, noise(16, Seed{3}));
  const auto copy = gray({4, 4, 1}, noise(16, Seed{3}));
  const auto out = resize(image, {2, 2, 1}, ResizeFilter::lanczos3, "const input");
  check(image.data == copy.data && image.subresources == copy.subresources &&
            image.extent == copy.extent,
        "the input is only read");
  check(!out.data.empty(), "the result is a new image");
}

} // namespace

int main() {
  nearestFilter();
  boxFilter();
  triangleFilter();
  cubicFilters();
  lanczosFilter();
  identitySize();
  srgbHandling();
  alphaModes();
  normalMaps();
  pixelFormats();
  layersMipsAndPitch();
  metadata();
  errors();
  referenceOracle();
  mipChainCrossCheck();
  determinism();
  inputUnchanged();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: image-resize=PASS\n", test_name);
  return EXIT_SUCCESS;
}
