#include <terreate/asset/ibl_sh.hpp>

#include "image_math.hpp"

#include <terreate/asset/image_cube.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

// Determinism: only + - * / and sqrt on binary64 in a fixed order, plus the series of
// image_math.hpp for atan2 (no libm transcendental function), and Asset is compiled with
// -ffp-contract=off. The conventions, formulas and error bounds are documented in
// docs/architecture/asset.md, "Diffuse irradiance: spherical harmonics (SH9)".

namespace terreate::asset {
namespace {

using detail::detAtan2;
using detail::kPi;

constexpr std::uint64_t kMaxDimension = 1ULL << 30; // keeps every index product below 2^63
constexpr std::uint32_t kFaceCount = 6;

// The constants of the real SH basis, to 17 significant digits (the test compares them with the
// expressions in sqrt and pi).
constexpr double kC0 = 0.28209479177387814; // 1 / (2 sqrt(pi))
constexpr double kC1 = 0.48860251190291992; // sqrt(3) / (2 sqrt(pi))
constexpr double kC2 = 1.0925484305920791;  // sqrt(15) / (2 sqrt(pi))
constexpr double kC3 = 0.31539156525252001; // sqrt(5) / (4 sqrt(pi))
constexpr double kC4 = 0.54627421529603954; // sqrt(15) / (4 sqrt(pi))

// Error construction allocates; on exhaustion a code-only Error is returned.
Error makeError(IblError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

// ---- Exact texel solid angle ----

// The coordinate of the edge `i` of `n` equal texels on [-1, 1]: exact in binary64 for
// n up to 2^30 (the numerator is an integer, the division is one rounding).
double edge(std::uint32_t i, double n) noexcept { return (2.0 * static_cast<double>(i) - n) / n; }

// F(a, b) = atan2(a b, sqrt(1 + a^2 + b^2)): the signed solid angle of the rectangle [0, a] x
// [0, b] of the face plane at distance 1.
double corner(double a, double b) noexcept {
  return detAtan2(a * b, std::sqrt((1.0 + a * a) + b * b));
}

// The solid angle of the rectangle with the corners f(x0|x1, y0|y1), named f<x><y>.
double quad(double f00, double f10, double f01, double f11) noexcept {
  return (f11 - f01) - (f10 - f00);
}

// ---- Input checks ----

terreate::Result<void> checkOptions(const IrradianceSh9Options &options, const char *op) {
  if (options.max_radiance.has_value()) {
    const double m = *options.max_radiance;
    if (!(std::isfinite(m) && m > 0.0))
      return std::unexpected(
          makeError(IblError::invalid_option, op, "max_radiance must be finite and above 0"));
  }
  return {};
}

terreate::Result<void> checkCube(const ImageData &cube, const char *op) {
  if (cube.extent.depth != 1)
    return std::unexpected(
        makeError(IblError::invalid_cube, op, "depth " + std::to_string(cube.extent.depth)));
  if (cube.array_layers != kFaceCount)
    return std::unexpected(makeError(IblError::invalid_cube, op,
                                     std::to_string(cube.array_layers) +
                                         " layers, exactly 6 (one cube) are required"));
  if (cube.extent.width != cube.extent.height)
    return std::unexpected(
        makeError(IblError::invalid_cube, op,
                  std::to_string(cube.extent.width) + "x" + std::to_string(cube.extent.height)));
  if (cube.interpretation != ColorInterpretation::linear)
    return std::unexpected(makeError(IblError::invalid_interpretation, op,
                                     "radiance must have the linear interpretation"));
  if (cube.format != PixelFormat::rgba32f)
    return std::unexpected(makeError(IblError::unsupported_format, op, "only rgba32f is read"));
  if (cube.extent.width > kMaxDimension)
    return std::unexpected(makeError(IblError::size_overflow, op, "a dimension above 2^30"));
  return {};
}

// ---- Projection ----

struct Projection {
  Sh9Coefficients sum;
  double n = 0.0;
  std::optional<double> max_radiance;
  std::vector<double> edges;
  std::vector<double> prev;
  std::vector<double> next;
};

// Reads the RGB of the texel at `at` (alpha is not read) into `rgb`, clamped as the options say.
// False for a NaN or infinite component.
bool readTexel(const std::byte *at, const std::optional<double> &max_radiance,
               std::array<double, 3> &rgb) noexcept {
  std::array<float, 3> raw{};
  std::memcpy(raw.data(), at, sizeof raw);
  for (std::size_t c = 0; c < 3; ++c) {
    if (!std::isfinite(raw[c]))
      return false;
    const auto value = static_cast<double>(raw[c]);
    rgb[c] = max_radiance.has_value() ? std::min(value, *max_radiance) : value;
  }
  return true;
}

// Adds one texel: weight * radiance * basis(direction of the centre), in the fixed order k, c.
struct Sample {
  double weight = 0.0;
  std::array<double, 3> rgb{};
  std::array<double, 3> direction{};
};

void accumulate(Sh9Coefficients &sum, const Sample &sample) noexcept {
  const auto &[weight, rgb, direction] = sample;
  const double length = std::sqrt((direction[0] * direction[0] + direction[1] * direction[1]) +
                                  direction[2] * direction[2]);
  const std::array<double, 3> unit{direction[0] / length, direction[1] / length,
                                   direction[2] / length};
  const std::array<double, 9> basis = sh9Basis(unit);
  const std::array<double, 3> weighted{weight * rgb[0], weight * rgb[1], weight * rgb[2]};
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      sum.rgb[k][c] += weighted[c] * basis[k];
}

// One face, rows top to bottom, columns left to right. `texels` is the first byte of the face.
// False when a texel is not finite.
struct FaceView {
  CubeFace face = CubeFace::positive_x;
  const std::byte *texels = nullptr;
  std::size_t row_pitch = 0;
  std::uint32_t size = 0;
};

bool projectFace(Projection &state, const FaceView &view) {
  const std::size_t last = static_cast<std::size_t>(view.size);
  for (std::size_t i = 0; i <= last; ++i)
    state.prev[i] = corner(state.edges[i], state.edges[0]);
  for (std::size_t y = 0; y < last; ++y) {
    for (std::size_t i = 0; i <= last; ++i)
      state.next[i] = corner(state.edges[i], state.edges[y + 1]);
    const std::byte *row = view.texels + y * view.row_pitch;
    const double v = (static_cast<double>(y) + 0.5) / state.n;
    for (std::size_t x = 0; x < last; ++x) {
      std::array<double, 3> rgb{};
      if (!readTexel(row + x * 16, state.max_radiance, rgb))
        return false;
      const double weight =
          quad(state.prev[x], state.prev[x + 1], state.next[x], state.next[x + 1]);
      const double u = (static_cast<double>(x) + 0.5) / state.n;
      accumulate(state.sum, {weight, rgb, cubeDirection(view.face, u, v)});
    }
    std::swap(state.prev, state.next);
  }
  return true;
}

constexpr std::array<CubeFace, 6> kFaces = {CubeFace::positive_x, CubeFace::negative_x,
                                            CubeFace::positive_y, CubeFace::negative_y,
                                            CubeFace::positive_z, CubeFace::negative_z};

} // namespace

auto cubeTexelSolidAngle(std::uint32_t face_size, CubeTexel texel) noexcept -> double {
  if (face_size == 0 || texel.x >= face_size || texel.y >= face_size)
    return 0.0;
  const double n = static_cast<double>(face_size);
  const double x0 = edge(texel.x, n);
  const double x1 = edge(texel.x + 1, n);
  const double y0 = edge(texel.y, n);
  const double y1 = edge(texel.y + 1, n);
  return quad(corner(x0, y0), corner(x1, y0), corner(x0, y1), corner(x1, y1));
}

auto sh9Basis(const std::array<double, 3> &direction) noexcept -> std::array<double, 9> {
  const double x = direction[0];
  const double y = direction[1];
  const double z = direction[2];
  return {kC0,
          kC1 * y,
          kC1 * z,
          kC1 * x,
          kC2 * (x * y),
          kC2 * (y * z),
          kC3 * ((3.0 * z) * z - 1.0),
          kC2 * (x * z),
          kC4 * (x * x - y * y)};
}

auto projectRadianceSh9(const ImageData &cube, const IrradianceSh9Options &options)
    -> terreate::Result<Sh9Coefficients> {
  constexpr const char *op = "asset::projectRadianceSh9";
  if (auto valid = validate(cube); !valid)
    return std::unexpected(std::move(valid.error()));
  if (auto opts = checkOptions(options, op); !opts)
    return std::unexpected(std::move(opts.error()));
  if (auto size = checkImageSize(cube.extent.width, cube.extent.height, 1, options.limits); !size)
    return std::unexpected(std::move(size.error()));
  if (auto shape = checkCube(cube, op); !shape)
    return std::unexpected(std::move(shape.error()));

  const std::uint32_t size = cube.extent.width;
  Projection state;
  state.n = static_cast<double>(size);
  state.max_radiance = options.max_radiance;
  state.edges.resize(static_cast<std::size_t>(size) + 1);
  state.prev.resize(state.edges.size());
  state.next.resize(state.edges.size());
  for (std::uint32_t i = 0; i <= size; ++i)
    state.edges[i] = edge(i, state.n);

  for (std::uint32_t layer = 0; layer < kFaceCount; ++layer) {
    const ImageSubresource *sub = cube.find(0, layer);
    if (sub == nullptr) // validate guarantees every (mip, layer) is present
      return std::unexpected(makeError(IblError::invalid_cube, op, "a face has no level 0"));
    if (!projectFace(state, {kFaces[layer], cube.data.data() + sub->offset, sub->row_pitch, size}))
      return std::unexpected(
          makeError(IblError::non_finite_input, op,
                    "a texel of face " + std::to_string(layer) + " is NaN or infinite"));
  }
  return state.sum;
}

auto convolveCosineSh9(const Sh9Coefficients &radiance) noexcept -> Sh9Coefficients {
  const double a0 = kPi;
  const double a1 = (2.0 * kPi) / 3.0;
  const double a2 = kPi / 4.0;
  Sh9Coefficients out;
  for (std::size_t k = 0; k < 9; ++k) {
    const double factor = k == 0 ? a0 : (k < 4 ? a1 : a2);
    for (std::size_t c = 0; c < 3; ++c)
      out.rgb[k][c] = factor * radiance.rgb[k][c];
  }
  return out;
}

auto evaluateSh9(const Sh9Coefficients &coefficients, const std::array<double, 3> &direction)
    -> terreate::Result<std::array<double, 3>> {
  constexpr const char *op = "asset::evaluateSh9";
  for (const double component : direction)
    if (!std::isfinite(component))
      return std::unexpected(
          makeError(IblError::invalid_direction, op, "a component is not finite"));
  const double largest =
      std::max({std::fabs(direction[0]), std::fabs(direction[1]), std::fabs(direction[2])});
  if (largest == 0.0)
    return std::unexpected(makeError(IblError::invalid_direction, op, "the zero vector"));
  const double sx = direction[0] / largest;
  const double sy = direction[1] / largest;
  const double sz = direction[2] / largest;
  const double length = std::sqrt((sx * sx + sy * sy) + sz * sz);
  const std::array<double, 9> basis = sh9Basis({sx / length, sy / length, sz / length});
  std::array<double, 3> out{};
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      out[c] += coefficients.rgb[k][c] * basis[k];
  return out;
}

} // namespace terreate::asset
