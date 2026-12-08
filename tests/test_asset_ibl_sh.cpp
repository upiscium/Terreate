// #290: CPU diffuse irradiance of Asset (SH9 projection of an environment cube, cosine
// convolution, evaluation). This test links Terreate::Asset alone; it needs no Vulkan, no
// Graphics, no Platform and no display. The expected values are computed by hand or, where
// marked, independently with libm (the library itself uses no libm transcendental function)
// from the formulas of docs/architecture/asset.md "Diffuse irradiance: spherical harmonics (SH9)".
#include <terreate/asset/ibl_sh.hpp>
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
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.ibl_sh";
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

IrradianceSh9Options options(std::optional<double> clamp = std::nullopt) {
  return IrradianceSh9Options(clamp, DecodeLimits{});
}

Dir normalized(const Dir &d) {
  const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  return {d[0] / length, d[1] / length, d[2] / length};
}

// The six faces of a cube of `n x n` rgba32f texels; `texel(face, x, y)` gives the RGB of a texel.
ImageData makeCube(std::uint32_t n,
                   const std::function<Rgb(std::uint32_t, std::uint32_t, std::uint32_t)> &texel) {
  ImageData image;
  image.format = PixelFormat::rgba32f;
  image.interpretation = ColorInterpretation::linear;
  image.alpha = AlphaMode::none;
  image.extent = {n, n, 1};
  image.array_layers = 6;
  auto layout = terreate::unwrap(packedLayout(image.format, image.extent, 1, 6));
  image.data.resize(layout.byte_size);
  image.subresources = std::move(layout.subresources);
  for (std::uint32_t face = 0; face < 6; ++face) {
    const ImageSubresource *sub = image.find(0, face);
    for (std::uint32_t y = 0; y < n; ++y)
      for (std::uint32_t x = 0; x < n; ++x) {
        const Rgb rgb = texel(face, x, y);
        const std::array<float, 4> pixel{static_cast<float>(rgb[0]), static_cast<float>(rgb[1]),
                                         static_cast<float>(rgb[2]), 0.25F};
        std::memcpy(image.data.data() + sub->offset + static_cast<std::size_t>(y) * sub->row_pitch +
                        static_cast<std::size_t>(x) * sizeof pixel,
                    pixel.data(), sizeof pixel);
      }
  }
  return image;
}

// A cube that samples `fn(unit direction of the texel centre)`.
ImageData cubeOf(std::uint32_t n, const Function &fn) {
  return makeCube(n, [&](std::uint32_t face, std::uint32_t x, std::uint32_t y) {
    const double u = (static_cast<double>(x) + 0.5) / static_cast<double>(n);
    const double v = (static_cast<double>(y) + 0.5) / static_cast<double>(n);
    return fn(normalized(cubeDirection(kFaces[face], u, v)));
  });
}

void setTexel(ImageData &image, std::uint32_t face, std::uint32_t x, std::uint32_t y,
              const std::array<float, 4> &pixel) {
  const ImageSubresource *sub = image.find(0, face);
  std::memcpy(image.data.data() + sub->offset + static_cast<std::size_t>(y) * sub->row_pitch +
                  static_cast<std::size_t>(x) * sizeof pixel,
              pixel.data(), sizeof pixel);
}

double maxDifference(const Sh9Coefficients &a, const Sh9Coefficients &b) {
  double worst = 0.0;
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      worst = std::max(worst, std::fabs(a.rgb[k][c] - b.rgb[k][c]));
  return worst;
}

// The basis, independently with libm sqrt (not the constants of the library).
std::array<double, 9> referenceBasis(const Dir &d) {
  const double s = std::sqrt(kPi);
  const double x = d[0];
  const double y = d[1];
  const double z = d[2];
  return {1.0 / (2.0 * s),
          std::sqrt(3.0) / (2.0 * s) * y,
          std::sqrt(3.0) / (2.0 * s) * z,
          std::sqrt(3.0) / (2.0 * s) * x,
          std::sqrt(15.0) / (2.0 * s) * x * y,
          std::sqrt(15.0) / (2.0 * s) * y * z,
          std::sqrt(5.0) / (4.0 * s) * (3.0 * z * z - 1.0),
          std::sqrt(15.0) / (2.0 * s) * x * z,
          std::sqrt(15.0) / (4.0 * s) * (x * x - y * y)};
}

constexpr std::array<Dir, 26> kDirections = {{
    {1, 0, 0},  {-1, 0, 0},  {0, 1, 0},   {0, -1, 0},  {0, 0, 1},    {0, 0, -1}, {1, 1, 0},
    {1, -1, 0}, {-1, 1, 0},  {-1, -1, 0}, {1, 0, 1},   {1, 0, -1},   {-1, 0, 1}, {-1, 0, -1},
    {0, 1, 1},  {0, 1, -1},  {0, -1, 1},  {0, -1, -1}, {1, 1, 1},    {1, 1, -1}, {1, -1, 1},
    {-1, 1, 1}, {-1, -1, 1}, {-1, 1, -1}, {1, -1, -1}, {-1, -1, -1},
}};

// ---- Tests ----

void basisConstants() {
  // The constants against the expressions in sqrt and pi, at directions that select one function.
  const auto at = [](const Dir &d) { return sh9Basis(normalized(d)); };
  const std::array<std::pair<Dir, std::size_t>, 5> probes = {{
      {{0, 0, 1}, 0},
      {{1, 0, 0}, 3},
      {{0, 1, 0}, 1},
      {{0, 0, 1}, 2},
      {{1, 0, 0}, 8},
  }};
  for (const auto &[dir, index] : probes) {
    const auto got = at(dir);
    const auto want = referenceBasis(normalized(dir));
    check(std::fabs(got[index] - want[index]) <= 4e-16 * std::fabs(want[index]) + 1e-300,
          "basis constant " + std::to_string(index));
  }
  for (const Dir &d : kDirections) {
    const auto got = at(d);
    const auto want = referenceBasis(normalized(d));
    for (std::size_t k = 0; k < 9; ++k)
      check(std::fabs(got[k] - want[k]) <= 1e-15, "basis function " + std::to_string(k));
  }
  // The band-0 constant is 0.282095 and the others have the documented rounded values.
  check(std::fabs(at({0, 0, 1})[0] - 0.282095) < 1e-6, "Y00 rounded value");
  check(std::fabs(at({1, 0, 0})[3] - 0.488603) < 1e-6, "Y11 rounded value");
  check(std::fabs(at({1, 1, 0})[4] - 1.092548 * 0.5) < 1e-6, "Y2-2 rounded value");
  check(std::fabs(at({0, 0, 1})[6] - 0.315392 * 2.0) < 1e-6, "Y20 rounded value");
  check(std::fabs(at({1, 0, 0})[8] - 0.546274) < 1e-6, "Y22 rounded value");
  // The sign convention: no Condon-Shortley phase, Y(1,-1) = y, Y(1,0) = z, Y(1,1) = x.
  check(at({0, 1, 0})[1] > 0 && at({0, 0, 1})[2] > 0 && at({1, 0, 0})[3] > 0, "band 1 signs");
  check(at({1, 0, 0})[8] > 0 && at({0, 1, 0})[8] < 0, "Y22 signs");
}

void solidAngle() {
  double worst = 0.0;
  for (const std::uint32_t n : {1U, 2U, 3U, 16U, 64U}) {
    double sum = 0.0;
    for (std::uint32_t y = 0; y < n; ++y)
      for (std::uint32_t x = 0; x < n; ++x)
        sum += cubeTexelSolidAngle(n, {x, y});
    const double total = 6.0 * sum;
    worst = std::max(worst, std::fabs(total - 4.0 * kPi));
    check(std::fabs(total - 4.0 * kPi) < 1e-12,
          "the solid angles of " + std::to_string(n) + " sum to 4 pi: " + std::to_string(total));
  }
  std::printf("%s: measured |sum - 4 pi| over n = 1,2,3,16,64: %.3g\n", test_name, worst);
  // One texel of a 1 x 1 face: a sixth of the sphere.
  check(std::fabs(cubeTexelSolidAngle(1, {0, 0}) - 4.0 * kPi / 6.0) < 1e-15, "1 x 1 face");
  // Hand-computed: the centre texel of a 3 x 3 face spans [-1/3, 1/3]^2:
  // 4 atan2(1/9, sqrt(1 + 2/9)) = 4 atan(1 / (3 sqrt(11))).
  const double centre = 4.0 * std::atan((1.0 / 9.0) / std::sqrt(1.0 + 2.0 / 9.0));
  check(std::fabs(cubeTexelSolidAngle(3, {1, 1}) - centre) < 1e-15, "centre texel of 3 x 3");
  // Symmetry of the texel grid.
  check(std::fabs(cubeTexelSolidAngle(16, {3, 5}) - cubeTexelSolidAngle(16, {5, 3})) < 1e-17,
        "x/y symmetry");
  check(std::fabs(cubeTexelSolidAngle(16, {3, 5}) - cubeTexelSolidAngle(16, {12, 10})) < 1e-17,
        "mirror symmetry");
  // The centre approximation (2/N)^2 / (1 + u^2 + v^2)^(3/2) and its measured relative error.
  double approx_error = 0.0;
  const std::uint32_t n = 16;
  for (std::uint32_t y = 0; y < n; ++y)
    for (std::uint32_t x = 0; x < n; ++x) {
      const double u = (2.0 * x + 1.0 - n) / n;
      const double v = (2.0 * y + 1.0 - n) / n;
      const double approx = (2.0 / n) * (2.0 / n) / std::pow(1.0 + u * u + v * v, 1.5);
      const double exact = cubeTexelSolidAngle(n, {x, y});
      approx_error = std::max(approx_error, std::fabs(approx - exact) / exact);
    }
  std::printf("%s: measured max relative error of the centre approximation at n = 16: %.3g\n",
              test_name, approx_error);
  check(approx_error > 1e-4 && approx_error < 2e-2, "centre approximation is close but not exact");
  // Out of range.
  check(cubeTexelSolidAngle(0, {0, 0}) == 0.0 && cubeTexelSolidAngle(4, {4, 0}) == 0.0 &&
            cubeTexelSolidAngle(4, {0, 4}) == 0.0,
        "out of range texels have no solid angle");
}

void uniformEnvironment() {
  for (const std::uint32_t n : {1U, 2U, 5U, 16U}) {
    const std::array<float, 3> value = {0.5F, 2.0F, 7.0F};
    const auto cube = makeCube(n, [&](std::uint32_t, std::uint32_t, std::uint32_t) {
      return Rgb{value[0], value[1], value[2]};
    });
    const auto sh = must(projectRadianceSh9(cube, options()), "uniform");
    for (std::size_t c = 0; c < 3; ++c) {
      const double expected = static_cast<double>(value[c]) * 2.0 * std::sqrt(kPi);
      check(std::fabs(sh.rgb[0][c] - expected) <= 1e-13 * expected,
            "uniform L00 = L * 2 sqrt(pi), n = " + std::to_string(n));
      for (std::size_t k = 1; k < 9; ++k)
        check(std::fabs(sh.rgb[k][c]) < 1e-13,
              "uniform coefficient " + std::to_string(k) + " is zero, n = " + std::to_string(n));
    }
    const auto irradiance = convolveCosineSh9(sh);
    for (const Dir &d : kDirections) {
      const auto e = must(evaluateSh9(irradiance, d), "evaluate uniform");
      for (std::size_t c = 0; c < 3; ++c)
        check(std::fabs(e[c] - kPi * static_cast<double>(value[c])) < 1e-12 * 8.0,
              "uniform irradiance E = pi L, n = " + std::to_string(n));
    }
    // Before the convolution evaluate returns the radiance.
    const auto l = must(evaluateSh9(sh, {0.3, -0.4, 0.5}), "evaluate radiance");
    check(std::fabs(l[2] - 7.0) < 1e-12, "radiance of a uniform environment");
  }
}

void centreTexels() {
  // N = 3: the centre texel of a face looks along the axis, so its direction is exact and the
  // projection of ONE bright texel is weight * L * Y_k(axis): a hand check of the conventions.
  const double c0 = 1.0 / (2.0 * std::sqrt(kPi));
  const double c1 = std::sqrt(3.0) / (2.0 * std::sqrt(kPi));
  const double c3 = std::sqrt(5.0) / (4.0 * std::sqrt(kPi));
  const double c4 = std::sqrt(15.0) / (4.0 * std::sqrt(kPi));
  const double w = cubeTexelSolidAngle(3, {1, 1});
  struct Case {
    std::uint32_t face;
    std::array<double, 9> unit; // Y_k at the axis divided by the constants where they are +-1
  };
  const std::array<Case, 6> cases = {{
      {0, {c0, 0, 0, c1, 0, 0, -c3, 0, c4}},      // +X
      {1, {c0, 0, 0, -c1, 0, 0, -c3, 0, c4}},     // -X
      {2, {c0, c1, 0, 0, 0, 0, -c3, 0, -c4}},     // +Y
      {3, {c0, -c1, 0, 0, 0, 0, -c3, 0, -c4}},    // -Y
      {4, {c0, 0, c1, 0, 0, 0, 2.0 * c3, 0, 0}},  // +Z
      {5, {c0, 0, -c1, 0, 0, 0, 2.0 * c3, 0, 0}}, // -Z
  }};
  for (const Case &item : cases) {
    auto cube =
        makeCube(3, [](std::uint32_t, std::uint32_t, std::uint32_t) { return Rgb{0, 0, 0}; });
    setTexel(cube, item.face, 1, 1, {2.0F, 0.0F, 4.0F, 1.0F});
    const auto sh = must(projectRadianceSh9(cube, options()), "centre texel");
    for (std::size_t k = 0; k < 9; ++k) {
      check(std::fabs(sh.rgb[k][0] - 2.0 * w * item.unit[k]) < 1e-15,
            "centre texel red, face " + std::to_string(item.face) + " k " + std::to_string(k));
      check(sh.rgb[k][1] == 0.0, "centre texel green");
      check(std::fabs(sh.rgb[k][2] - 4.0 * w * item.unit[k]) < 1e-15, "centre texel blue");
    }
  }
  // A corner texel (0, 0) of +X: sc = 2u - 1 = -2/3, tc = -2/3, direction (1, -tc, -sc) = (1, 2/3,
  // 2/3).
  auto cube = makeCube(3, [](std::uint32_t, std::uint32_t, std::uint32_t) { return Rgb{0, 0, 0}; });
  setTexel(cube, 0, 0, 0, {1.0F, 1.0F, 1.0F, 1.0F});
  const auto sh = must(projectRadianceSh9(cube, options()), "corner texel");
  const auto basis = referenceBasis(normalized({1.0, 2.0 / 3.0, 2.0 / 3.0}));
  const double wc = cubeTexelSolidAngle(3, {0, 0});
  for (std::size_t k = 0; k < 9; ++k)
    check(std::fabs(sh.rgb[k][1] - wc * basis[k]) < 1e-15, "corner texel k " + std::to_string(k));
}

// radiance = a + b y + c x per channel: the projection onto bands 0 and 1 is exact:
// L00 = a 2 sqrt(pi), L1-1 = b c1 4 pi / 3, L11 = c c1 4 pi / 3, the rest 0.
void linearGradient() {
  const std::array<double, 3> a = {2.0, 3.0, 1.5};
  const std::array<double, 3> b = {0.5, -1.0, 0.25};
  const std::array<double, 3> c = {-0.75, 0.5, 1.0};
  const double c1 = std::sqrt(3.0) / (2.0 * std::sqrt(kPi));
  const auto fn = [&](const Dir &d) {
    return Rgb{a[0] + b[0] * d[1] + c[0] * d[0], a[1] + b[1] * d[1] + c[1] * d[0],
               a[2] + b[2] * d[1] + c[2] * d[0]};
  };
  std::vector<double> errors;
  for (const std::uint32_t n : {8U, 16U, 32U, 64U}) {
    const auto sh = must(projectRadianceSh9(cubeOf(n, fn), options()), "gradient");
    double worst = 0.0;
    for (std::size_t ch = 0; ch < 3; ++ch) {
      const std::array<double, 9> want = {a[ch] * 2.0 * std::sqrt(kPi),
                                          b[ch] * c1 * 4.0 * kPi / 3.0,
                                          0.0,
                                          c[ch] * c1 * 4.0 * kPi / 3.0,
                                          0.0,
                                          0.0,
                                          0.0,
                                          0.0,
                                          0.0};
      for (std::size_t k = 0; k < 9; ++k)
        worst = std::max(worst, std::fabs(sh.rgb[k][ch] - want[k]));
    }
    errors.push_back(worst);
    std::printf("%s: measured gradient projection error n = %u: %.3g\n", test_name, n, worst);
  }
  // Float rounding of the texels gives ~1e-7 relative; the sampling error is O(1/N^2) and smaller.
  check(errors.back() < 5e-6, "gradient projection error at n = 64");
  check(errors[0] < 1e-3, "gradient projection error at n = 8");
  check(errors[3] <= errors[0], "the gradient error does not grow with the resolution");
}

// The basis functions are orthonormal: projecting Y_j gives e_j (to the sampling error).
void orthonormality() {
  std::array<double, 2> errors{};
  const std::array<std::uint32_t, 2> sizes = {16, 64};
  for (std::size_t s = 0; s < sizes.size(); ++s) {
    for (std::size_t j = 0; j < 9; ++j) {
      const auto cube = cubeOf(sizes[s], [&](const Dir &d) {
        const double v = referenceBasis(d)[j];
        return Rgb{v, v, v};
      });
      const auto sh = must(projectRadianceSh9(cube, options()), "orthonormality");
      for (std::size_t k = 0; k < 9; ++k)
        errors[s] = std::max(errors[s], std::fabs(sh.rgb[k][0] - (j == k ? 1.0 : 0.0)));
    }
  }
  std::printf("%s: measured orthonormality error n = 16: %.3g, n = 64: %.3g\n", test_name,
              errors[0], errors[1]);
  check(errors[1] < 1e-3, "the SH basis is orthonormal on the cube sampling");
  // A midpoint rule: the error falls with the square of the texel size (4x the resolution
  // gives about 16x less error; at least 8x is required).
  check(errors[1] * 8.0 < errors[0], "the orthonormality error converges with the resolution");
}

// A smooth but unsymmetric function.
Rgb smooth(const Dir &d) {
  return {std::exp(0.4 * d[0]) + 0.3 * d[1] * d[2], 1.0 + std::sin(1.3 * d[2]) * d[0],
          2.0 + d[0] * d[1] + 0.5 * d[2] * d[2]};
}

void symmetry() {
  constexpr std::uint32_t n = 12;
  const auto base = must(projectRadianceSh9(cubeOf(n, smooth), options()), "base");
  // Mirror x -> -x: the coefficients with an odd power of x change sign: L11, L2-2, L21.
  const auto mirrored =
      must(projectRadianceSh9(cubeOf(n, [](const Dir &d) { return smooth({-d[0], d[1], d[2]}); }),
                              options()),
           "mirror");
  const std::array<double, 9> sign = {1, 1, 1, -1, -1, 1, 1, -1, 1};
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      check(std::fabs(mirrored.rgb[k][c] - sign[k] * base.rgb[k][c]) < 1e-12,
            "mirror x, coefficient " + std::to_string(k));

  // Rotation by 90 degrees: g(x, y, z) = f(z, y, -x), so d = (-e_z, e_y, e_x) in the frame of f.
  // Band 1: g1-1 = f1-1, g10 = f11, g11 = -f10. Band 2: g2-2 = -f2-1, g2-1 = f2-2, g21 = -f21,
  // g22 = (f20 c4/c3 + f22) / 2 and g20 = -f20 / 2 + 3 f22 c3 / (2 c4).
  const auto rotated =
      must(projectRadianceSh9(cubeOf(n, [](const Dir &d) { return smooth({d[2], d[1], -d[0]}); }),
                              options()),
           "rotation");
  const double ratio =
      std::sqrt(15.0) / (4.0 * std::sqrt(kPi)) / (std::sqrt(5.0) / (4.0 * std::sqrt(kPi)));
  for (std::size_t c = 0; c < 3; ++c) {
    const auto &f = base.rgb;
    const auto &g = rotated.rgb;
    check(std::fabs(g[0][c] - f[0][c]) < 1e-12, "rotation band 0");
    check(std::fabs(g[1][c] - f[1][c]) < 1e-12, "rotation L1-1");
    check(std::fabs(g[2][c] - f[3][c]) < 1e-12, "rotation L10");
    check(std::fabs(g[3][c] + f[2][c]) < 1e-12, "rotation L11");
    check(std::fabs(g[4][c] + f[5][c]) < 1e-12, "rotation L2-2");
    check(std::fabs(g[5][c] - f[4][c]) < 1e-12, "rotation L2-1");
    check(std::fabs(g[7][c] + f[7][c]) < 1e-12, "rotation L21");
    check(std::fabs(g[8][c] - 0.5 * (ratio * f[6][c] + f[8][c])) < 1e-12, "rotation L22");
    check(std::fabs(g[6][c] - (-0.5 * f[6][c] + 1.5 / ratio * f[8][c])) < 1e-12, "rotation L20");
  }
  // Negating the function negates every coefficient.
  const auto negated = must(projectRadianceSh9(cubeOf(n,
                                                      [](const Dir &d) {
                                                        const Rgb v = smooth(d);
                                                        return Rgb{-v[0], -v[1], -v[2]};
                                                      }),
                                               options()),
                            "negation");
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      check(std::fabs(negated.rgb[k][c] + base.rgb[k][c]) < 1e-6, "negation");
}

void convolution() {
  Sh9Coefficients sh;
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      sh.rgb[k][c] = static_cast<double>(k + 1) * (static_cast<double>(c) + 1.0);
  const auto e = convolveCosineSh9(sh);
  for (std::size_t k = 0; k < 9; ++k) {
    const double factor = k == 0 ? kPi : (k < 4 ? 2.0 * kPi / 3.0 : kPi / 4.0);
    for (std::size_t c = 0; c < 3; ++c)
      check(std::fabs(e.rgb[k][c] - factor * sh.rgb[k][c]) < 1e-14, "convolution factor");
  }
  // A hemisphere of radiance around +Y (L = 1 for y > 0, else 0): the irradiance of the up normal
  // is pi, of the down normal 0, of a horizontal normal pi / 2 (hand-computed); SH9 is an
  // approximation of it (a step function): tolerances measured.
  const auto cube = cubeOf(64, [](const Dir &d) {
    const double v = d[1] > 0.0 ? 1.0 : 0.0;
    return Rgb{v, v, v};
  });
  const auto sh9 = must(projectRadianceSh9(cube, options()), "hemisphere");
  const auto irradiance = convolveCosineSh9(sh9);
  const auto up = must(evaluateSh9(irradiance, {0, 1, 0}), "up");
  const auto down = must(evaluateSh9(irradiance, {0, -1, 0}), "down");
  const auto side = must(evaluateSh9(irradiance, {1, 0, 0}), "side");
  std::printf("%s: hemisphere irradiance up %.4f (pi %.4f) side %.4f (pi/2 %.4f) down %.4f (0)\n",
              test_name, up[0], kPi, side[0], kPi / 2.0, down[0]);
  check(std::fabs(up[0] - kPi) < 0.1, "hemisphere irradiance, up normal");
  check(std::fabs(side[0] - kPi / 2.0) < 0.02, "hemisphere irradiance, horizontal normal");
  check(std::fabs(down[0]) < 0.1, "hemisphere irradiance, down normal");
}

void evaluateNormalisation() {
  const auto cube = cubeOf(8, smooth);
  const auto sh = must(projectRadianceSh9(cube, options()), "evaluate");
  const auto base = must(evaluateSh9(sh, {1, 2, 3}), "base");
  const auto scaled = must(evaluateSh9(sh, {7, 14, 21}), "scaled");
  const auto tiny = must(evaluateSh9(sh, {1e-300, 2e-300, 3e-300}), "tiny");
  const auto huge = must(evaluateSh9(sh, {1e300, 2e300, 3e300}), "huge");
  for (std::size_t c = 0; c < 3; ++c) {
    check(std::fabs(base[c] - scaled[c]) < 1e-13, "evaluate is scale invariant");
    check(std::fabs(base[c] - tiny[c]) < 1e-13, "evaluate of a tiny direction");
    check(std::fabs(base[c] - huge[c]) < 1e-13, "evaluate of a huge direction");
  }
  // Against the sum of the independent basis.
  const auto basis = referenceBasis(normalized({1, 2, 3}));
  for (std::size_t c = 0; c < 3; ++c) {
    double want = 0.0;
    for (std::size_t k = 0; k < 9; ++k)
      want += sh.rgb[k][c] * basis[k];
    check(std::fabs(base[c] - want) < 1e-12, "evaluate sums the basis");
  }
  constexpr double inf = std::numeric_limits<double>::infinity();
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  check(hasError(evaluateSh9(sh, {0, 0, 0}), IblError::invalid_direction), "zero direction");
  check(hasError(evaluateSh9(sh, {nan, 0, 1}), IblError::invalid_direction), "NaN direction");
  check(hasError(evaluateSh9(sh, {0, inf, 1}), IblError::invalid_direction), "infinite direction");
  check(hasError(evaluateSh9(sh, {0, -0.0, 0}), IblError::invalid_direction), "negative zero");
}

void clampOption() {
  constexpr std::uint32_t n = 6;
  const auto uniform = [](std::uint32_t, std::uint32_t, std::uint32_t) {
    return Rgb{1.0, 2.0, 3.0};
  };
  auto bright = makeCube(n, uniform);
  setTexel(bright, 2, 3, 1, {1000.0F, 1.0F, -50.0F, 1.0F});
  auto capped = makeCube(n, uniform);
  setTexel(capped, 2, 3, 1, {10.0F, 1.0F, -50.0F, 1.0F});
  const auto unclamped = must(projectRadianceSh9(bright, options()), "unclamped");
  const auto clamped = must(projectRadianceSh9(bright, options(10.0)), "clamped");
  const auto reference = must(projectRadianceSh9(capped, options()), "reference");
  check(maxDifference(clamped, reference) == 0.0, "the clamp replaces a channel by min(c, max)");
  check(maxDifference(unclamped, clamped) > 1.0, "the clamp changes a bright texel");
  // Per channel: only the red channel (1000 > 10) is clamped, the negative blue is not changed.
  check(unclamped.rgb[0][1] == clamped.rgb[0][1], "green is not clamped (it is below the limit)");
  // A limit above every texel changes nothing; a limit below clamps the uniform colour.
  const auto high = must(projectRadianceSh9(makeCube(n, uniform), options(100.0)), "high");
  const auto none = must(projectRadianceSh9(makeCube(n, uniform), options()), "none");
  check(maxDifference(high, none) == 0.0, "a clamp above every texel is the identity");
  const auto low = must(projectRadianceSh9(makeCube(n, uniform), options(1.5)), "low");
  const auto flat =
      must(projectRadianceSh9(makeCube(n, [](std::uint32_t, std::uint32_t,
                                             std::uint32_t) { return Rgb{1.0, 1.5, 1.5}; }),
                              options()),
           "flat");
  check(maxDifference(low, flat) == 0.0, "the clamp applies per channel");
  check(hasError(projectRadianceSh9(bright, options(0.0)), IblError::invalid_option), "clamp 0");
  check(hasError(projectRadianceSh9(bright, options(-1.0)), IblError::invalid_option),
        "negative clamp");
  check(hasError(projectRadianceSh9(bright, options(std::numeric_limits<double>::quiet_NaN())),
                 IblError::invalid_option),
        "NaN clamp");
  check(hasError(projectRadianceSh9(bright, options(std::numeric_limits<double>::infinity())),
                 IblError::invalid_option),
        "infinite clamp");
}

void errors() {
  const auto uniform = [](std::uint32_t, std::uint32_t, std::uint32_t) { return Rgb{1, 1, 1}; };
  const auto good = makeCube(4, uniform);
  check(static_cast<bool>(projectRadianceSh9(good, options())), "the good cube projects");

  // A cube array and a single image are not one cube.
  ImageData twelve;
  {
    twelve = good;
    twelve.array_layers = 12;
    auto layout = terreate::unwrap(packedLayout(twelve.format, twelve.extent, 1, 12));
    twelve.data.assign(layout.byte_size, std::byte{0});
    twelve.subresources = std::move(layout.subresources);
  }
  check(hasError(projectRadianceSh9(twelve, options()), IblError::invalid_cube), "12 layers");
  ImageData one = good;
  {
    one.array_layers = 1;
    auto layout = terreate::unwrap(packedLayout(one.format, one.extent, 1, 1));
    one.data.assign(layout.byte_size, std::byte{0});
    one.subresources = std::move(layout.subresources);
  }
  check(hasError(projectRadianceSh9(one, options()), IblError::invalid_cube), "1 layer");
  // Not square.
  ImageData wide = good;
  {
    wide.extent = {8, 4, 1};
    auto layout = terreate::unwrap(packedLayout(wide.format, wide.extent, 1, 6));
    wide.data.assign(layout.byte_size, std::byte{0});
    wide.subresources = std::move(layout.subresources);
  }
  check(hasError(projectRadianceSh9(wide, options()), IblError::invalid_cube), "not square");
  // Depth.
  ImageData volume = good;
  volume.extent.depth = 2;
  check(hasError(projectRadianceSh9(volume, options()), ImageDataError::invalid_layer_count),
        "a volume is refused by validate");
  // Error order: validate, then options, then limits, then the cube shape.
  check(hasError(projectRadianceSh9(volume, options(-1.0)), ImageDataError::invalid_layer_count),
        "validate comes before the options");
  DecodeLimits tiny_limits;
  tiny_limits.max_dimension = 1;
  check(hasError(projectRadianceSh9(good, IrradianceSh9Options(-1.0, tiny_limits)),
                 IblError::invalid_option),
        "the options come before the limits");
  check(hasError(projectRadianceSh9(wide, IrradianceSh9Options(std::nullopt, tiny_limits)),
                 DecodeError::dimension_exceeded),
        "the limits come before the cube shape");
  ImageData wide_rgba8 = wide;
  wide_rgba8.format = PixelFormat::rgba8;
  wide_rgba8.interpretation = ColorInterpretation::srgb;
  {
    auto layout = terreate::unwrap(packedLayout(wide_rgba8.format, wide_rgba8.extent, 1, 6));
    wide_rgba8.data.assign(layout.byte_size, std::byte{0});
    wide_rgba8.subresources = std::move(layout.subresources);
  }
  check(hasError(projectRadianceSh9(wide_rgba8, options()), IblError::invalid_cube),
        "the shape comes before the interpretation and the format");
  ImageData srgb_rgba8 = wide_rgba8;
  srgb_rgba8.extent = {4, 4, 1};
  {
    auto layout = terreate::unwrap(packedLayout(srgb_rgba8.format, srgb_rgba8.extent, 1, 6));
    srgb_rgba8.data.assign(layout.byte_size, std::byte{0});
    srgb_rgba8.subresources = std::move(layout.subresources);
  }
  check(hasError(projectRadianceSh9(srgb_rgba8, options()), IblError::invalid_interpretation),
        "the interpretation comes before the format");
  // Wrong formats (all valid images).
  for (const PixelFormat format : {PixelFormat::r32f, PixelFormat::rg32f, PixelFormat::rgba8,
                                   PixelFormat::rgba16, PixelFormat::r8}) {
    ImageData other = good;
    other.format = format;
    other.interpretation = ColorInterpretation::linear;
    auto layout = terreate::unwrap(packedLayout(format, other.extent, 1, 6));
    other.data.assign(layout.byte_size, std::byte{0});
    other.subresources = std::move(layout.subresources);
    check(hasError(projectRadianceSh9(other, options()), IblError::unsupported_format),
          "format " + std::to_string(static_cast<int>(format)));
  }
  // sRGB and normal-map interpretations.
  for (const ColorInterpretation interpretation :
       {ColorInterpretation::srgb, ColorInterpretation::normal_map}) {
    ImageData other = good;
    other.format = PixelFormat::rgba8;
    other.interpretation = interpretation;
    auto layout = terreate::unwrap(packedLayout(other.format, other.extent, 1, 6));
    other.data.assign(layout.byte_size, std::byte{0});
    other.subresources = std::move(layout.subresources);
    check(hasError(projectRadianceSh9(other, options()), IblError::invalid_interpretation),
          "interpretation");
  }
  // An invalid image: the ImageDataError of validate, unchanged.
  ImageData broken = good;
  broken.data.pop_back();
  check(hasError(projectRadianceSh9(broken, options()), ImageDataError::data_out_of_bounds),
        "a truncated image");
  // Non-finite RGB texels; the alpha channel is not read.
  for (const float bad :
       {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()}) {
    for (std::size_t channel = 0; channel < 3; ++channel) {
      auto cube = makeCube(4, uniform);
      std::array<float, 4> pixel{1.0F, 1.0F, 1.0F, 1.0F};
      pixel[channel] = bad;
      setTexel(cube, 5, 3, 3, pixel);
      check(hasError(projectRadianceSh9(cube, options()), IblError::non_finite_input),
            "a non-finite texel");
      // Even with a clamp: infinity is an error, not a large value.
      check(hasError(projectRadianceSh9(cube, options(10.0)), IblError::non_finite_input),
            "a non-finite texel with a clamp");
    }
  }
  auto alpha = makeCube(4, uniform);
  setTexel(alpha, 0, 0, 0, {1.0F, 1.0F, 1.0F, std::numeric_limits<float>::quiet_NaN()});
  check(static_cast<bool>(projectRadianceSh9(alpha, options())), "alpha is ignored");
  // Limits before any texel is read.
  DecodeLimits tight;
  tight.max_dimension = 3;
  check(hasError(projectRadianceSh9(good, IrradianceSh9Options(std::nullopt, tight)),
                 DecodeError::dimension_exceeded),
        "dimension limit");
  DecodeLimits few;
  few.max_pixels = 15;
  check(hasError(projectRadianceSh9(good, IrradianceSh9Options(std::nullopt, few)),
                 DecodeError::pixel_count_exceeded),
        "pixel limit");
  // The limit is checked before the texels: a NaN cube over the limit reports the limit.
  auto nan_cube = makeCube(4, uniform);
  setTexel(nan_cube, 0, 0, 0, {std::numeric_limits<float>::quiet_NaN(), 0, 0, 0});
  check(hasError(projectRadianceSh9(nan_cube, IrradianceSh9Options(std::nullopt, tight)),
                 DecodeError::dimension_exceeded),
        "limits come before the texels");
  // The category.
  check(std::string(make_error_code(IblError::invalid_cube).category().name()) ==
            "terreate.asset.ibl",
        "category name");
  check(make_error_code(IblError::invalid_cube).value() == 1 &&
            make_error_code(IblError::invalid_direction).value() == 7,
        "error values start at 1 and are appended");
  for (int v = 1; v <= 7; ++v)
    check(!ibl_error_category().message(v).empty() &&
              ibl_error_category().message(v) != "unknown image-based lighting error",
          "message " + std::to_string(v));
}

// The projection must follow the subresource table, not assume a tight packing in layer order:
// rows with padding and faces stored in a different order give the same coefficients.
void paddedAndShuffledLayout() {
  constexpr std::uint32_t n = 5;
  const auto tight = cubeOf(n, smooth);
  const auto want = must(projectRadianceSh9(tight, options()), "tight");
  constexpr std::size_t texel_bytes = 16;
  constexpr std::size_t pitch = n * texel_bytes + 24;
  constexpr std::size_t face_bytes = pitch * n + 40;
  ImageData padded = tight;
  padded.data.assign(face_bytes * 6 + 8, std::byte{0x55});
  padded.subresources.clear();
  for (std::uint32_t slot = 0; slot < 6; ++slot) {
    const std::uint32_t face = 5 - slot; // face 5 first in memory
    const ImageSubresource *src = tight.find(0, face);
    ImageSubresource sub;
    sub.mip = 0;
    sub.layer = face;
    sub.offset = 8 + static_cast<std::size_t>(slot) * face_bytes;
    sub.row_pitch = pitch;
    sub.slice_pitch = pitch * n;
    for (std::uint32_t y = 0; y < n; ++y)
      std::memcpy(padded.data.data() + sub.offset + static_cast<std::size_t>(y) * pitch,
                  tight.data.data() + src->offset + static_cast<std::size_t>(y) * src->row_pitch,
                  n * texel_bytes);
    padded.subresources.push_back(sub);
  }
  const auto got = must(projectRadianceSh9(padded, options()), "padded");
  check(maxDifference(want, got) == 0.0, "padded rows and shuffled faces project identically");
}

void mipsAndAlphaIgnored() {
  // Only level 0 is read: an image with extra mips projects the same as without.
  const auto flat = cubeOf(4, smooth);
  const auto a = must(projectRadianceSh9(flat, options()), "no mips");
  ImageData with_mips;
  with_mips.format = flat.format;
  with_mips.interpretation = flat.interpretation;
  with_mips.extent = flat.extent;
  with_mips.array_layers = 6;
  with_mips.mip_levels = 3;
  auto layout = terreate::unwrap(packedLayout(with_mips.format, with_mips.extent, 3, 6));
  with_mips.data.assign(layout.byte_size, std::byte{0x7f});
  with_mips.subresources = std::move(layout.subresources);
  for (std::uint32_t face = 0; face < 6; ++face) {
    const auto *src = flat.find(0, face);
    const auto *dst = with_mips.find(0, face);
    std::memcpy(with_mips.data.data() + dst->offset, flat.data.data() + src->offset,
                static_cast<std::size_t>(4) * 4 * 16);
  }
  const auto b = must(projectRadianceSh9(with_mips, options()), "mips");
  check(maxDifference(a, b) == 0.0, "mips are ignored");
  // Alpha mode is ignored: the stored RGB is used.
  ImageData straight = flat;
  straight.alpha = AlphaMode::straight;
  check(maxDifference(a, must(projectRadianceSh9(straight, options()), "alpha mode")) == 0.0,
        "the alpha mode is ignored");
}

void equirectangularSanity() {
  // A smooth analytic panorama (radiance a + b y + c x + d z of the direction of each pixel
  // centre, from the library's convention: +Z at the centre, +X right, +Y up) resampled to a cube
  // and projected: close to the analytic projection. The error is the resampling of
  // equirectangularToCube (triangle filter, 32 x 32 faces) and float rounding.
  constexpr std::uint32_t width = 256;
  constexpr std::uint32_t height = 128;
  ImageData pano;
  pano.format = PixelFormat::rgba32f;
  pano.interpretation = ColorInterpretation::linear;
  pano.extent = {width, height, 1};
  auto layout = terreate::unwrap(packedLayout(pano.format, pano.extent, 1, 1));
  pano.data.resize(layout.byte_size);
  pano.subresources = std::move(layout.subresources);
  const double a = 1.0;
  const double b = 0.5;
  const double c = -0.3;
  const double d = 0.2;
  for (std::uint32_t y = 0; y < height; ++y)
    for (std::uint32_t x = 0; x < width; ++x) {
      const double lon = ((static_cast<double>(x) + 0.5) / width - 0.5) * 2.0 * kPi;
      const double lat = (0.5 - (static_cast<double>(y) + 0.5) / height) * kPi;
      const double dx = std::cos(lat) * std::sin(lon);
      const double dy = std::sin(lat);
      const double dz = std::cos(lat) * std::cos(lon);
      const float v = static_cast<float>(a + b * dy + c * dx + d * dz);
      const std::array<float, 4> pixel{v, v, v, 1.0F};
      std::memcpy(pano.data.data() + (static_cast<std::size_t>(y) * width + x) * sizeof pixel,
                  pixel.data(), sizeof pixel);
    }
  const auto cube =
      must(equirectangularToCube(pano, {.face_size = 32, .filter = ResizeFilter::triangle}),
           "equirectangularToCube");
  const auto sh = must(projectRadianceSh9(cube, options()), "panorama projection");
  const double c1 = std::sqrt(3.0) / (2.0 * std::sqrt(kPi));
  const double k = c1 * 4.0 * kPi / 3.0;
  const std::array<double, 9> want = {a * 2.0 * std::sqrt(kPi), b * k, d * k, c * k, 0, 0, 0, 0, 0};
  double worst = 0.0;
  for (std::size_t i = 0; i < 9; ++i)
    worst = std::max(worst, std::fabs(sh.rgb[i][0] - want[i]));
  std::printf("%s: measured panorama projection error (32 x 32 faces): %.3g\n", test_name, worst);
  check(worst < 2e-3, "the projection of a resampled panorama is close to the analytic one");
}

void performance() {
  const auto cube =
      cubeOf(128, [](const Dir &d) { return Rgb{1.0 + d[0], 1.0 + d[1], 1.0 + d[2]}; });
  const auto start = std::chrono::steady_clock::now();
  const auto sh = must(projectRadianceSh9(cube, options()), "performance");
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("%s: measured 6 x 128^2 texels projected in %.3f s\n", test_name, seconds);
  check(seconds < 20.0, "the projection of 128^2 x 6 texels is not absurdly slow");
  check(std::fabs(sh.rgb[0][0] - 2.0 * std::sqrt(kPi)) < 1e-6, "performance cube L00");
}

// ---- Determinism ----

std::uint64_t fnv(std::uint64_t hash, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    hash ^= (value >> (8 * i)) & 0xffU;
    hash *= 1099511628211ULL;
  }
  return hash;
}

std::uint64_t hashOf(const Sh9Coefficients &sh, std::uint64_t hash) {
  for (const auto &triple : sh.rgb)
    for (const double v : triple) {
      std::uint64_t bits = 0;
      std::memcpy(&bits, &v, sizeof bits);
      hash = fnv(hash, bits);
    }
  return hash;
}

// Deterministic, integer-only texel values (no libm): an LCG.
ImageData lcgCube(std::uint32_t n, std::uint64_t seed, double scale, double offset) {
  std::uint64_t state = seed;
  return makeCube(n, [&](std::uint32_t, std::uint32_t, std::uint32_t) {
    Rgb rgb{};
    for (double &channel : rgb) {
      state = state * 6364136223846793005ULL + 1442695040888963407ULL;
      channel = static_cast<double>(state >> 40) / 16777216.0 * scale + offset;
    }
    return rgb;
  });
}

void determinism() {
  struct Case {
    std::uint32_t size;
    std::uint64_t seed;
    double scale;
    double offset;
    std::optional<double> clamp;
    std::uint64_t golden;
  };
  // Whole results (projection, convolution and one evaluation) of four cubes. The hashes come
  // from the Nix GCC build and must hold on the Debian GCC build of the verification container.
  const std::array<Case, 4> cases = {{
      {5, 1, 4.0, 0.0, std::nullopt, 0x4592b8d4e2834f06ULL},
      {8, 2, 17.0, -1.0, 2.5, 0xce4a259b43f11b61ULL},
      {13, 3, 1.0e6, 0.0, std::nullopt, 0x993899db39d6598fULL},
      {1, 4, 3.0, 0.0, std::nullopt, 0x282c92dcfb1d7047ULL},
  }};
  for (const Case &item : cases) {
    std::uint64_t hash = 14695981039346656037ULL;
    const auto cube = lcgCube(item.size, item.seed, item.scale, item.offset);
    const auto sh = must(projectRadianceSh9(cube, options(item.clamp)), "golden");
    const auto again = must(projectRadianceSh9(cube, options(item.clamp)), "golden again");
    check(maxDifference(sh, again) == 0.0, "the projection is repeatable");
    hash = hashOf(sh, hash);
    const auto e = convolveCosineSh9(sh);
    hash = hashOf(e, hash);
    const auto value = must(evaluateSh9(e, {0.25, -0.5, 0.75}), "golden evaluate");
    for (const double v : value) {
      std::uint64_t bits = 0;
      std::memcpy(&bits, &v, sizeof bits);
      hash = fnv(hash, bits);
    }
    if (item.golden == 0)
      std::printf("%s: golden n=%u seed=%llu hash=0x%016llxULL\n", test_name, item.size,
                  static_cast<unsigned long long>(item.seed),
                  static_cast<unsigned long long>(hash));
    else
      check(hash == item.golden, "golden hash of the cube with seed " + std::to_string(item.seed) +
                                     ": got " + std::to_string(hash));
  }
}

void inputUnchanged() {
  const auto cube = cubeOf(5, smooth);
  const ImageData copy = cube;
  (void)must(projectRadianceSh9(cube, options(3.0)), "unchanged");
  check(cube.data == copy.data && cube.subresources == copy.subresources, "the input is unchanged");
}

} // namespace

int main() {
  basisConstants();
  solidAngle();
  uniformEnvironment();
  centreTexels();
  linearGradient();
  orthonormality();
  symmetry();
  convolution();
  evaluateNormalisation();
  clampOption();
  errors();
  paddedAndShuffledLayout();
  mipsAndAlphaIgnored();
  equirectangularSanity();
  performance();
  determinism();
  inputUnchanged();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ibl-sh=PASS\n", test_name);
  return EXIT_SUCCESS;
}
