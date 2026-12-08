#include <terreate/asset/ibl_brdf.hpp>

#include "ibl_sampling.hpp"
#include "image_math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <utility>

// The formulas, conventions and determinism rules are documented in docs/architecture/asset.md,
// "Split-sum BRDF integration LUT". Everything is binary64 with + - * / sqrt and the series of
// image_math.hpp; the result is rounded once to float. Asset is compiled with -ffp-contract=off.

namespace terreate::asset {
namespace {

using namespace detail;

class BrdfLutErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.ibl_brdf"; }
  std::string message(int value) const override {
    switch (static_cast<BrdfLutError>(value)) {
    case BrdfLutError::invalid_size:
      return "the BRDF LUT size is 0 (not selected)";
    case BrdfLutError::invalid_sample_count:
      return "the BRDF LUT sample count is 0 (not selected)";
    }
    return "unknown BRDF LUT error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
Error makeError(BrdfLutError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

// min(max(x, lo), hi) with NaN mapped to lo (the comparisons are false for NaN).
double clampInput(double x, double lo, double hi) noexcept {
  if (!(x > lo))
    return lo;
  return x < hi ? x : hi;
}

// The integrand terms of one sample that survives the NdotL > 0 test.
struct Terms {
  double scale = 0.0; // contribution to A
  double bias = 0.0;  // contribution to B
};

// The constants of one texel, hoisted out of the sample loop.
struct Texel {
  double ndotv = 1.0;
  double alpha = 1.0;
  double a2 = 1.0;      // alpha^2
  double smith_v = 1.0; // sqrt(alpha^2 + (1 - alpha^2) NdotV^2)
  Vec3 v{};
};

Texel makeTexel(const BrdfTexel &query) noexcept {
  Texel t;
  t.ndotv = clampInput(query.ndotv, kBrdfMinNdotV, 1.0);
  const double roughness = clampInput(query.roughness, kBrdfMinRoughness, 1.0);
  t.alpha = roughness * roughness;
  t.a2 = t.alpha * t.alpha;
  t.smith_v = std::sqrt(t.a2 + (1.0 - t.a2) * (t.ndotv * t.ndotv));
  t.v = {std::sqrt(std::fmax(0.0, 1.0 - t.ndotv * t.ndotv)), 0.0, t.ndotv};
  return t;
}

// The integrand F-split terms of the sample `xi`, or zeros when L is below the horizon.
//   H = importance sampled GGX half vector, L = 2 (V.H) H - V
//   G2 = 2 NdotV NdotL / (NdotL sqrt(a2 + (1 - a2) NdotV^2) + NdotV sqrt(a2 + (1 - a2) NdotL^2))
//   G_vis = G2 VdotH / (NdotH NdotV)
//   Fc = (1 - VdotH)^5, A += (1 - Fc) G_vis, B += Fc G_vis
Terms sampleTerms(const Texel &t, const Point2 &xi) noexcept {
  const Vec3 h = importanceSampleGgxTangent(xi, t.alpha);
  const double ndoth = h[2];
  const double vdoth = std::fmin(dot(t.v, h), 1.0);
  const double ndotl = 2.0 * vdoth * ndoth - t.ndotv;
  if (!(ndotl > 0.0) || !(ndoth > 0.0) || !(vdoth > 0.0))
    return {};
  const double smith_l = std::sqrt(t.a2 + (1.0 - t.a2) * (ndotl * ndotl));
  const double g2 = 2.0 * t.ndotv * ndotl / (ndotl * t.smith_v + t.ndotv * smith_l);
  const double g_vis = g2 * vdoth / (ndoth * t.ndotv);
  const double one_minus = 1.0 - vdoth;
  const double square = one_minus * one_minus;
  const double fc = square * square * one_minus; // (1 - VdotH)^5
  return {(1.0 - fc) * g_vis, fc * g_vis};
}

} // namespace

auto ibl_brdf_error_category() noexcept -> const std::error_category & {
  static const BrdfLutErrorCategory category;
  return category;
}

auto make_error_code(BrdfLutError error) noexcept -> std::error_code {
  return {static_cast<int>(error), ibl_brdf_error_category()};
}

auto integrateBrdfTexel(const BrdfTexel &texel, std::uint32_t sample_count) noexcept
    -> std::array<double, 2> {
  if (sample_count == 0)
    return {0.0, 0.0};
  const Texel t = makeTexel(texel);
  double a = 0.0;
  double b = 0.0;
  for (std::uint32_t i = 0; i < sample_count; ++i) {
    const Terms terms = sampleTerms(t, hammersley({i, sample_count}));
    a += terms.scale;
    b += terms.bias;
  }
  const double inverse = static_cast<double>(sample_count);
  return {a / inverse, b / inverse};
}

auto integrateBrdfLut(const BrdfLutOptions &options) -> terreate::Result<ImageData> {
  constexpr const char *op = "integrateBrdfLut";
  if (options.size == 0)
    return std::unexpected(makeError(BrdfLutError::invalid_size, op, "size is 0"));
  if (options.sample_count == 0)
    return std::unexpected(makeError(BrdfLutError::invalid_sample_count, op, "sample_count is 0"));
  if (auto size = checkImageSize(options.size, options.size, 1, options.limits); !size)
    return std::unexpected(std::move(size.error()));
  const ImageExtent extent{options.size, options.size, 1};
  auto layout = packedLayout(PixelFormat::rg32f, extent, 1, 1);
  if (!layout)
    return std::unexpected(std::move(layout.error()));

  ImageData image;
  image.format = PixelFormat::rg32f;
  image.interpretation = ColorInterpretation::linear;
  image.alpha = AlphaMode::none;
  image.extent = extent;
  image.array_layers = 1;
  image.mip_levels = 1;
  image.data.resize(layout->byte_size);
  image.subresources = std::move(layout->subresources);

  const double size = static_cast<double>(options.size);
  const std::size_t width = options.size;
  for (std::size_t y = 0; y < width; ++y) {
    const double roughness = (static_cast<double>(y) + 0.5) / size;
    for (std::size_t x = 0; x < width; ++x) {
      const double ndotv = (static_cast<double>(x) + 0.5) / size;
      const auto value = integrateBrdfTexel({ndotv, roughness}, options.sample_count);
      const std::array<float, 2> texel{toFloat(value[0]), toFloat(value[1])};
      std::memcpy(image.data.data() + (y * width + x) * sizeof(texel), texel.data(), sizeof(texel));
    }
  }
  return image;
}

} // namespace terreate::asset
