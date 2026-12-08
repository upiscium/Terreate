// #290: the split-sum BRDF integration LUT of Asset (ibl_brdf.hpp). This test links
// Terreate::Asset alone; it needs no Vulkan, no Graphics, no Platform and no display. The
// reference values are computed in the test, independently of the library: by closed forms, and
// by a midpoint quadrature of the same integral over the half-vector domain (libm, a large grid,
// no Hammersley set, no shared code). The conventions are those of docs/architecture/asset.md,
// "Split-sum BRDF integration LUT".
#include <terreate/asset/ibl_brdf.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.ibl_brdf";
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

constexpr double kPi = 3.14159265358979323846;

bool near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

std::uint64_t fnv1a(const std::vector<std::byte> &data) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (std::byte b : data) {
    hash ^= static_cast<std::uint8_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

// The LUT as pairs of floats; `size` x `size`, row 0 first.
struct Lut {
  std::uint32_t size = 0;
  std::vector<float> values; // 2 floats per texel
  [[nodiscard]] float a(std::uint32_t x, std::uint32_t y) const {
    return values[(static_cast<std::size_t>(y) * size + x) * 2];
  }
  [[nodiscard]] float b(std::uint32_t x, std::uint32_t y) const {
    return values[(static_cast<std::size_t>(y) * size + x) * 2 + 1];
  }
};

ImageData integrate(std::uint32_t size, std::uint32_t samples) {
  auto lut = integrateBrdfLut({.size = size, .sample_count = samples});
  if (!lut) {
    check(false, "integrateBrdfLut failed: " + lut.error().code().message());
    return {};
  }
  return std::move(*lut);
}

Lut toLut(const ImageData &image) {
  Lut lut;
  lut.size = image.extent.width;
  lut.values.resize(image.data.size() / sizeof(float));
  std::memcpy(lut.values.data(), image.data.data(), image.data.size());
  return lut;
}

// ---- Independent reference: midpoint quadrature over the half vector ----
//
// A = integral over L with NdotL > 0 of f_r (1 - Fc) NdotL, B likewise with Fc, for
// f_r = D G2 / (4 NdotL NdotV) (F excluded). With dL = 4 VdotH dH and the GGX distribution
// D(h) = alpha^2 / (pi ((alpha^2 - 1) NdotH^2 + 1)^2), the integrand per unit solid angle of H is
// D G2 VdotH / NdotV (1 - Fc, Fc). In the coordinates (u, phi / 2 pi) with
// u = (1 - cos^2) / (1 + (alpha^2 - 1) cos^2), the measure D NdotH dH is exactly du dphi, so the
// integral is the mean over the unit square of G2 VdotH / (NdotH NdotV) (1 - Fc, Fc) on the
// samples with NdotL > 0. The grid below is a plain product grid, not a Hammersley set.
struct Grid {
  int nu;
  int nphi;
};

std::array<double, 2> quadrature(const BrdfTexel &texel, const Grid &grid) {
  const double ndotv = texel.ndotv;
  const double roughness = texel.roughness;
  const int nu = grid.nu;
  const int nphi = grid.nphi;
  const double alpha = roughness * roughness;
  const double a2 = alpha * alpha;
  const double sin_v = std::sqrt(1.0 - ndotv * ndotv);
  double a = 0.0;
  double b = 0.0;
  for (int i = 0; i < nu; ++i) {
    const double u = (i + 0.5) / nu;
    const double cos_h = std::sqrt((1.0 - u) / (1.0 + (a2 - 1.0) * u));
    const double sin_h = std::sqrt(1.0 - cos_h * cos_h);
    for (int j = 0; j < nphi; ++j) {
      const double phi = 2.0 * kPi * (j + 0.5) / nphi;
      const double vdoth = sin_v * sin_h * std::cos(phi) + ndotv * cos_h;
      const double ndotl = 2.0 * vdoth * cos_h - ndotv;
      if (ndotl <= 0.0 || vdoth <= 0.0)
        continue;
      // The Lambda form of the height-correlated Smith G2 = 1 / (1 + Lambda(V) + Lambda(L)),
      // Lambda(x) = (sqrt(1 + alpha^2 (1 - x^2) / x^2) - 1) / 2 (not the form of the library).
      const auto lambda = [a2](double x) {
        return (std::sqrt(1.0 + a2 * (1.0 - x * x) / (x * x)) - 1.0) / 2.0;
      };
      const double g2 = 1.0 / (1.0 + lambda(ndotv) + lambda(ndotl));
      const double g_vis = g2 * vdoth / (cos_h * ndotv);
      const double fc = std::pow(1.0 - vdoth, 5.0);
      a += (1.0 - fc) * g_vis;
      b += fc * g_vis;
    }
  }
  return {a / (nu * nphi), b / (nu * nphi)};
}

// ---- Tests ----

void errors() {
  check(hasError(integrateBrdfLut({.size = 0, .sample_count = 8}), BrdfLutError::invalid_size),
        "size 0 is invalid_size");
  check(hasError(integrateBrdfLut({.size = 8, .sample_count = 0}),
                 BrdfLutError::invalid_sample_count),
        "sample_count 0 is invalid_sample_count");
  check(hasError(integrateBrdfLut({}), BrdfLutError::invalid_size),
        "nothing selected is invalid_size (no defaults)");
  const auto over =
      integrateBrdfLut({.size = 17, .sample_count = 1, .limits = {.max_dimension = 16}});
  check(!over && over.error().code() == make_error_code(DecodeError::dimension_exceeded),
        "a size above max_dimension is dimension_exceeded");
  check(integrateBrdfLut({.size = 16, .sample_count = 1, .limits = {.max_dimension = 16}})
            .has_value(),
        "a size at max_dimension is accepted");
  const auto pixels =
      integrateBrdfLut({.size = 16, .sample_count = 1, .limits = {.max_pixels = 255}});
  check(!pixels && pixels.error().code() == make_error_code(DecodeError::pixel_count_exceeded),
        "a pixel count above max_pixels is pixel_count_exceeded");
  // The default limits refuse 16385 before anything is allocated (the result would be 2 GiB).
  const auto huge = integrateBrdfLut({.size = 16385, .sample_count = 1});
  check(!huge && huge.error().code() == make_error_code(DecodeError::dimension_exceeded),
        "16385 exceeds the default max_dimension");
  // size^2 * 8 bytes overflows std::size_t when the application raises every limit: reported by
  // packedLayout before any allocation (a 64-bit size_t; on a 32-bit one the same code is
  // reported for a smaller size, so this only asserts the code where it must hold).
  if constexpr (sizeof(std::size_t) == 8) {
    DecodeLimits unlimited;
    unlimited.max_dimension = std::numeric_limits<std::uint32_t>::max();
    unlimited.max_pixels = std::numeric_limits<std::uint64_t>::max();
    const auto overflow = integrateBrdfLut({.size = std::numeric_limits<std::uint32_t>::max(),
                                            .sample_count = 1,
                                            .limits = unlimited});
    check(!overflow && overflow.error().code() == make_error_code(ImageDataError::size_overflow),
          "size 2^32 - 1 with every limit raised is ImageDataError::size_overflow");
  }
  check(std::string(ibl_brdf_error_category().name()) == "terreate.asset.ibl_brdf",
        "the category name");
  check(make_error_code(BrdfLutError::invalid_size).value() == 1 &&
            make_error_code(BrdfLutError::invalid_sample_count).value() == 2,
        "values start at 1 and are append-only");
  check(!make_error_code(BrdfLutError::invalid_size).message().empty() &&
            !make_error_code(BrdfLutError::invalid_sample_count).message().empty(),
        "every value has a message");
}

void layout() {
  const ImageData image = integrate(8, 4);
  check(image.format == PixelFormat::rg32f, "format rg32f");
  check(image.interpretation == ColorInterpretation::linear, "interpretation linear");
  check(image.alpha == AlphaMode::none, "alpha none");
  check(image.extent.width == 8 && image.extent.height == 8 && image.extent.depth == 1,
        "extent 8 x 8 x 1");
  check(image.array_layers == 1 && image.mip_levels == 1, "one layer, one mip");
  check(image.data.size() == std::size_t{8} * 8 * 8, "size * size * 8 bytes");
  check(image.subresources.size() == 1, "one subresource");
  check(static_cast<bool>(validate(image)), "the image validates");
  check(image.custom.empty() && image.unsupported.empty(), "no custom or unsupported entries");
  const ImageData one = integrate(1, 1);
  check(one.data.size() == 8 && static_cast<bool>(validate(one)), "a 1 x 1 LUT is valid");
}

// The texel centre and axis conventions: texel (x, y) is integrateBrdfTexel at
// ((x + 0.5) / size, (y + 0.5) / size), converted to float once.
void conventions() {
  constexpr std::uint32_t size = 16;
  constexpr std::uint32_t samples = 32;
  const Lut lut = toLut(integrate(size, samples));
  bool match = true;
  for (std::uint32_t y = 0; y < size; ++y) {
    for (std::uint32_t x = 0; x < size; ++x) {
      const auto v = integrateBrdfTexel({(x + 0.5) / size, (y + 0.5) / size}, samples);
      match = match && lut.a(x, y) == static_cast<float>(v[0]) &&
              lut.b(x, y) == static_cast<float>(v[1]);
    }
  }
  check(match, "texel (x, y) is the integral at ((x + .5) / size, (y + .5) / size) as float");
  // Axes and channels, from the closed-form limit alpha -> 0: A = 1 - (1 - NdotV)^5, B =
  // (1 - NdotV)^5. Row 0 is the lowest roughness (0.5 / 64) and column x is NdotV (x + .5) / 64.
  const Lut big = toLut(integrate(64, 64));
  check(big.a(63, 0) > 0.99F && big.b(63, 0) < 0.01F,
        "column 63, row 0: NdotV ~ 1, rough ~ 0: A ~ 1, B ~ 0");
  check(big.b(0, 0) > 0.9F && big.a(0, 0) < 0.1F,
        "column 0, row 0: NdotV ~ 0, rough ~ 0: B ~ 1 (Fresnel), A ~ 0");
  check(big.a(63, 63) < 0.4F && big.a(63, 63) > 0.25F,
        "column 63, last row: NdotV ~ 1, roughness ~ 1: A near 1 - ln 2 = 0.307");
  check(big.a(63, 0) > big.a(63, 63),
        "A falls with roughness at NdotV ~ 1: row 0 is the lowest roughness");
}

// Value ranges for many sizes and sample counts: finite, A and B in [0, 1], A + B <= 1 + epsilon.
// A, B >= 0 hold exactly (every term is a product of non-negative values). The estimator averages
// G_vis = G2 VdotH / (NdotH NdotV) over samples; the exact integral of G_vis is the directional
// albedo, at most 1, but single samples can exceed 1 (G2 <= G1 only bounds it), so the sum can
// exceed 1 by the Monte Carlo error. Measured on 1..1024 samples: at most 1.0010 (16 samples);
// the bound below leaves a factor 5.
void ranges() {
  constexpr double epsilon = 5e-3;
  double worst_sum = 0.0;
  bool finite = true;
  bool in_range = true;
  for (const std::uint32_t size : {1U, 2U, 3U, 8U, 17U, 32U}) {
    for (const std::uint32_t samples : {1U, 2U, 16U, 128U, 1024U}) {
      const Lut lut = toLut(integrate(size, samples));
      for (const float v : lut.values)
        finite = finite && std::isfinite(v);
      for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
          const double a = lut.a(x, y);
          const double b = lut.b(x, y);
          in_range = in_range && a >= 0.0 && b >= 0.0 && a <= 1.0 + epsilon && b <= 1.0 + epsilon &&
                     a + b <= 1.0 + epsilon;
          if (samples >= 16)
            worst_sum = std::max(worst_sum, a + b);
        }
      }
    }
  }
  check(finite, "no NaN or Inf in any texel");
  check(in_range, "A, B >= 0 and A + B <= 1 + 5e-3 for every texel, size and sample count");
  std::printf("%s: info: worst A + B for >= 16 samples = %.5f\n", test_name, worst_sum);
}

// Closed forms. (1) alpha -> 0: H = N, L = mirror of V, G2 -> 1, so (A, B) -> (1 - Fc, Fc) with
// Fc = (1 - NdotV)^5. (2) NdotV = 1, roughness = 1 (alpha = 1, D = 1/pi): H at angle t gives
// NdotL = cos 2t > 0 for t < pi/4 and G2 = 2 cos 2t / (cos 2t + 1), so A + B = 2 integral over
// t of sin t cos t G2 dt = 2 (1/2 + ln cos(pi/4)) = 1 - ln 2 = 0.306853, and B ~ 0 there.
void closedForms() {
  double worst = 0.0;
  for (const double ndotv : {0.1, 0.25, 0.5, 0.75, 0.9, 1.0}) {
    const auto v = integrateBrdfTexel({ndotv, 1.0 / 1024.0}, 1024);
    const double fc = std::pow(1.0 - ndotv, 5.0);
    worst = std::max({worst, std::fabs(v[0] - (1.0 - fc)), std::fabs(v[1] - fc)});
  }
  std::printf("%s: info: roughness 1/1024 vs the alpha -> 0 closed form: worst error %.2e\n",
              test_name, worst);
  check(worst < 1e-6, "roughness 1/1024 matches (1 - Fc, Fc) within 1e-6");
  const auto one = integrateBrdfTexel({1.0, 1.0}, 16384);
  const double ln2 = std::log(2.0);
  std::printf("%s: info: NdotV 1, roughness 1: A + B = %.6f (exact 1 - ln 2 = %.6f)\n", test_name,
              one[0] + one[1], 1.0 - ln2);
  check(near(one[0] + one[1], 1.0 - ln2, 2e-4),
        "NdotV 1, roughness 1: A + B = 1 - ln 2 within 2e-4");
  check(one[1] < 1e-4 && one[1] >= 0.0, "NdotV 1, roughness 1: B < 1e-4");
  // NdotV = 1: Fc is 0 for every sample with VdotH = NdotH = 1 and tiny elsewhere; B is small.
  const auto smooth = integrateBrdfTexel({1.0, 1.0 / 65536.0}, 8);
  check(near(smooth[0], 1.0, 1e-12) && near(smooth[1], 0.0, 1e-12),
        "NdotV 1, minimal roughness: (1, 0) to 1e-12");
}

// The library at N samples against the quadrature reference (nu x nphi = 4096 x 1024, whose own
// error is measured below by comparing it with a 4x coarser grid). The error of the Hammersley
// estimator is not monotone point by point (the integrand has a discontinuity where NdotL
// reaches 0); the maximum over a grid of 16 points is asserted against bounds that are about
// twice the measured value, and the sequence of those maxima must decrease overall.
void convergence() {
  std::vector<std::array<double, 2>> points;
  for (const double r : {0.25, 0.5, 0.75, 1.0})
    for (const double v : {0.25, 0.5, 0.75, 1.0})
      points.push_back({v, r});
  std::vector<std::array<double, 2>> reference;
  double grid_error = 0.0;
  for (const auto &p : points) {
    const auto fine = quadrature({p[0], p[1]}, {4096, 1024});
    const auto coarse = quadrature({p[0], p[1]}, {1024, 256});
    grid_error =
        std::max({grid_error, std::fabs(fine[0] - coarse[0]), std::fabs(fine[1] - coarse[1])});
    reference.push_back(fine);
  }
  std::printf("%s: info: quadrature reference vs 4x coarser grid: max difference %.2e\n", test_name,
              grid_error);
  check(grid_error < 5e-4, "the quadrature reference is converged to 5e-4");

  struct Case {
    std::uint32_t samples;
    double bound;
  };
  // Bounds on max |library - reference| over the 16 points (measured values in the docs).
  constexpr std::array<Case, 5> cases{Case{16, 0.15}, Case{64, 0.06}, Case{256, 0.03},
                                      Case{1024, 0.012}, Case{4096, 0.004}};
  double previous = 1e9;
  for (const Case &c : cases) {
    double worst = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i) {
      const auto v = integrateBrdfTexel({points[i][0], points[i][1]}, c.samples);
      worst =
          std::max({worst, std::fabs(v[0] - reference[i][0]), std::fabs(v[1] - reference[i][1])});
    }
    std::printf("%s: info: samples %u: max error vs quadrature %.5f (bound %.3f)\n", test_name,
                c.samples, worst, c.bound);
    check(worst <= c.bound, "error at " + std::to_string(c.samples) + " samples is at most " +
                                std::to_string(c.bound));
    check(worst < previous * 1.5, "the error at " + std::to_string(c.samples) +
                                      " samples is not much larger than at the previous count");
    previous = worst;
  }
  // Low NdotV is the hardest region (the horizon cuts the lobe); a looser bound at 1024 samples
  // for the published-style 0.01 target is only met away from it.
  const auto low = integrateBrdfTexel({0.05, 0.5}, 262144);
  const auto low_ref = quadrature({0.05, 0.5}, {8192, 2048});
  check(near(low[0], low_ref[0], 2e-3) && near(low[1], low_ref[1], 2e-3),
        "NdotV 0.05, roughness 0.5 at 2^18 samples is within 2e-3 of the quadrature");
}

// A LUT texel keeps the properties of its integral: at NdotV -> 1 and a low roughness the
// reflectance is the full Fresnel-free albedo; B is the Fresnel part and grows as NdotV falls.
void properties() {
  // B at fixed small roughness is non-increasing in NdotV (closed form (1 - NdotV)^5 as alpha ->
  // 0).
  double previous = 2.0;
  bool monotone = true;
  for (int i = 1; i <= 32; ++i) {
    const double ndotv = i / 32.0;
    const auto v = integrateBrdfTexel({ndotv, 1.0 / 1024.0}, 256);
    monotone = monotone && v[1] <= previous + 1e-9;
    previous = v[1];
  }
  check(monotone, "B is non-increasing in NdotV at roughness 1/1024");
  // The inputs are clamped, not extrapolated.
  const auto nan_input = integrateBrdfTexel({std::numeric_limits<double>::quiet_NaN(), 0.5}, 8);
  const auto min_input = integrateBrdfTexel({kBrdfMinNdotV, 0.5}, 8);
  check(nan_input == min_input, "a NaN NdotV is the minimum NdotV");
  check(integrateBrdfTexel({2.0, 3.0}, 8) == integrateBrdfTexel({1.0, 1.0}, 8),
        "values above 1 are clamped to 1");
  check(integrateBrdfTexel({-1.0, -1.0}, 8) ==
            integrateBrdfTexel({kBrdfMinNdotV, kBrdfMinRoughness}, 8),
        "values below the minimum are clamped to the minimum");
  const auto none = integrateBrdfTexel({0.5, 0.5}, 0);
  check(none[0] == 0.0 && none[1] == 0.0, "sample_count 0 gives {0, 0}");
  bool finite = true;
  for (const double x : {0.0, kBrdfMinNdotV, 1e-3, 1.0})
    for (const double r : {0.0, kBrdfMinRoughness, 1e-3, 1.0}) {
      const auto v = integrateBrdfTexel({x, r}, 64);
      finite = finite && std::isfinite(v[0]) && std::isfinite(v[1]) && v[0] >= 0.0 && v[1] >= 0.0;
    }
  check(finite, "the extreme inputs give finite non-negative values");
}

// Golden hashes of whole LUTs. They must hold on the Nix GCC and on the Debian GCC of the
// verification container, and on the three -ffp-contract builds of the docs.
void determinism() {
  struct Golden {
    std::uint32_t size;
    std::uint32_t samples;
    std::uint64_t hash;
  };
  constexpr std::array<Golden, 3> goldens{Golden{16, 64, 0xcf16cd1349d1fed4ULL},
                                          Golden{32, 128, 0xa0a4cf783dd4ba0bULL},
                                          Golden{8, 1024, 0x8aa803cccc147510ULL}};
  for (const Golden &g : goldens) {
    const ImageData a = integrate(g.size, g.samples);
    const ImageData b = integrate(g.size, g.samples);
    check(a.data == b.data, "two runs give the same bytes");
    const std::uint64_t hash = fnv1a(a.data);
    std::printf("%s: info: LUT %u x %u, %u samples: fnv1a 0x%016llxULL\n", test_name, g.size,
                g.size, g.samples, static_cast<unsigned long long>(hash));
    check(hash == g.hash, "golden hash of the " + std::to_string(g.size) + " x " +
                              std::to_string(g.size) + " LUT with " + std::to_string(g.samples) +
                              " samples");
  }
}

void performance() {
  const auto start = std::chrono::steady_clock::now();
  const ImageData image = integrate(64, 128);
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("%s: info: 64 x 64 x 128 samples took %.3f s\n", test_name, seconds);
  check(!image.data.empty() && seconds < 30.0, "64 x 64 x 128 completes within 30 s");
}

} // namespace

int main() {
  errors();
  layout();
  conventions();
  ranges();
  closedForms();
  convergence();
  properties();
  determinism();
  performance();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ibl-brdf=PASS\n", test_name);
  return EXIT_SUCCESS;
}
