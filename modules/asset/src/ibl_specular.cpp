#include <terreate/asset/ibl_specular.hpp>

#include "cube_addressing.hpp"
#include "ibl_sampling.hpp"

#include <terreate/asset/image_cube.hpp>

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

// Determinism: only + - * / sqrt floor on binary64 in a fixed order, plus the series of
// image_math.hpp through ibl_sampling.hpp (no libm transcendental function), and Asset is compiled
// with -ffp-contract=off. The conventions, formulas and the estimator are documented in
// docs/architecture/asset.md, "Specular prefilter".

namespace terreate::asset {
namespace {

using detail::dot;
using detail::Point2;
using detail::SampleIndex;
using detail::TangentFrame;
using detail::Vec3;

constexpr std::uint64_t kMaxDimension = 1ULL << 30; // keeps every index product below 2^63
constexpr std::uint32_t kFaceCount = 6;
constexpr std::size_t kTexelBytes = 16; // rgba32f

constexpr std::array<CubeFace, 6> kFaces = {CubeFace::positive_x, CubeFace::negative_x,
                                            CubeFace::positive_y, CubeFace::negative_y,
                                            CubeFace::positive_z, CubeFace::negative_z};

// Error construction allocates; on exhaustion a code-only Error is returned.
Error makeError(IblError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

// ---- Checked arithmetic on std::uint64_t ----

// False when a * b does not fit; otherwise `out` = a * b.
bool mulFits(std::uint64_t a, std::uint64_t b, std::uint64_t &out) noexcept {
  if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a)
    return false;
  out = a * b;
  return true;
}

// False when a + b does not fit; otherwise `out` = a + b.
bool addFits(std::uint64_t a, std::uint64_t b, std::uint64_t &out) noexcept {
  if (b > std::numeric_limits<std::uint64_t>::max() - a)
    return false;
  out = a + b;
  return true;
}

// ---- Input checks ----

bool isKnown(RoughnessMipMapping mapping) noexcept {
  return mapping == RoughnessMipMapping::linear_in_mip;
}

terreate::Result<void> checkOptions(const SpecularPrefilterOptions &options, const char *op) {
  if (options.base_face_size == 0)
    return std::unexpected(makeError(IblError::invalid_option, op, "base_face_size is 0"));
  if (!isKnown(options.roughness_mapping))
    return std::unexpected(
        makeError(IblError::invalid_option, op, "roughness_mapping is not an enumerator"));
  if (options.max_radiance.has_value()) {
    const double m = *options.max_radiance;
    if (!(std::isfinite(m) && m > 0.0))
      return std::unexpected(
          makeError(IblError::invalid_option, op, "max_radiance must be finite and above 0"));
  }
  if (options.mip_count == 0 ||
      options.mip_count > maxMipLevels({options.base_face_size, options.base_face_size, 1}))
    return std::unexpected(makeError(IblError::invalid_mip_count, op,
                                     "mip_count " + std::to_string(options.mip_count) +
                                         " for a base size of " +
                                         std::to_string(options.base_face_size)));
  if (options.sample_counts.size() != options.mip_count)
    return std::unexpected(makeError(IblError::invalid_sample_counts, op,
                                     std::to_string(options.sample_counts.size()) +
                                         " sample counts for " + std::to_string(options.mip_count) +
                                         " mip levels"));
  for (std::size_t m = 1; m < options.sample_counts.size(); ++m) {
    const std::uint64_t count = options.sample_counts[m];
    if (count == 0)
      return std::unexpected(
          makeError(IblError::invalid_sample_counts, op,
                    "the sample count of mip level " + std::to_string(m) + " is 0"));
    if (static_cast<std::uint64_t>(options.sequence_offset) + count - 1 >
        std::numeric_limits<std::uint32_t>::max())
      return std::unexpected(makeError(IblError::invalid_option, op,
                                       "sequence_offset + sample count of mip level " +
                                           std::to_string(m) + " does not fit 32 bits"));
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

// The side of mip level `m` of a cube of base side `base` (the mipExtent rule).
std::uint32_t levelSize(std::uint32_t base, std::uint32_t m) noexcept {
  return mipExtent({base, base, 1}, m).width;
}

// The number of GGX samples of the whole call, or an error. Level m >= 1 has
// 6 * size^2 * sample_counts[m] samples.
terreate::Result<std::uint64_t> totalSamples(const SpecularPrefilterOptions &options,
                                             const char *op) {
  std::uint64_t total = 0;
  for (std::uint32_t m = 1; m < options.mip_count; ++m) {
    const std::uint64_t size = levelSize(options.base_face_size, m);
    std::uint64_t level = 0;
    if (!mulFits(kFaceCount, size * size, level) ||
        !mulFits(level, options.sample_counts[m], level) || !addFits(total, level, total))
      return std::unexpected(
          makeError(IblError::size_overflow, op, "the total sample count does not fit 64 bits"));
  }
  if (total > options.max_total_samples)
    return std::unexpected(makeError(IblError::sample_limit_exceeded, op,
                                     std::to_string(total) + " samples, at most " +
                                         std::to_string(options.max_total_samples) + " allowed"));
  return total;
}

// ---- The input cube ----

// A read-only view of level 0 of the input with the clamp of the options.
struct InputCube {
  std::array<const std::byte *, 6> faces{};
  std::array<std::size_t, 6> pitch{};
  std::int64_t size = 0;
  std::optional<double> max_radiance;
};

using Rgb = std::array<double, 3>;

// The RGB of texel (x, y) of `face`, clamped as the options say. The texels were checked finite.
Rgb fetchTexel(const InputCube &input, const detail::Texel &texel) noexcept {
  std::array<float, 3> raw{};
  std::memcpy(raw.data(),
              input.faces[texel.face] +
                  static_cast<std::size_t>(texel.y) * input.pitch[texel.face] +
                  static_cast<std::size_t>(texel.x) * kTexelBytes,
              sizeof raw);
  Rgb rgb{};
  for (std::size_t c = 0; c < 3; ++c) {
    const auto value = static_cast<double>(raw[c]);
    rgb[c] = input.max_radiance.has_value() ? std::min(value, *input.max_radiance) : value;
  }
  return rgb;
}

// The weights of the two taps of one axis at the continuous position `p` (texel i has its
// centre at p = i): the lower tap index and the fraction.
struct Axis {
  std::int64_t low = 0;
  double fraction = 0.0;
};

Axis axisOf(double u, double n) noexcept {
  const double p = u * n - 0.5;
  const double low = std::floor(p);
  return {static_cast<std::int64_t>(low), p - low};
}

// Bilinear evaluation of the input at the direction `d` (not necessarily normalized): the face
// and position of `cubeFaceCoordinate`, the four taps around the position, a tap beyond the
// face edge read from the neighbouring face (cube_addressing.hpp, the table of the cube
// conversion), the two texels of a corner tap with weight 1/2 each. The weights are
// (1 - fx)(1 - fy), fx (1 - fy), (1 - fx) fy, fx fy for the taps (0,0), (1,0), (0,1), (1,1).
Rgb sampleCube(const InputCube &input, const Vec3 &d) noexcept {
  const auto at = cubeFaceCoordinate(d[0], d[1], d[2]);
  if (!at.has_value()) // not reachable for the unit directions of the caller
    return {0.0, 0.0, 0.0};
  const auto n = static_cast<double>(input.size);
  const Axis ax = axisOf(at->u, n);
  const Axis ay = axisOf(at->v, n);
  const auto face = static_cast<std::size_t>(at->face);
  const std::array<double, 2> wx{1.0 - ax.fraction, ax.fraction};
  const std::array<double, 2> wy{1.0 - ay.fraction, ay.fraction};
  Rgb sum{0.0, 0.0, 0.0};
  std::array<detail::Texel, 2> texels{};
  for (std::int64_t j = 0; j < 2; ++j) {
    for (std::int64_t i = 0; i < 2; ++i) {
      const double weight = wx[static_cast<std::size_t>(i)] * wy[static_cast<std::size_t>(j)];
      const std::size_t count =
          detail::resolveTap(face, {ax.low + i, ay.low + j}, input.size, texels);
      const double share = count == 1 ? weight : 0.5 * weight;
      for (std::size_t k = 0; k < count; ++k) {
        const Rgb rgb = fetchTexel(input, texels[k]);
        for (std::size_t c = 0; c < 3; ++c)
          sum[c] += share * rgb[c];
      }
    }
  }
  return sum;
}

// True when every R, G, B of level 0 of the input is finite (alpha is not read).
bool allFinite(const ImageData &cube) noexcept {
  const auto n = static_cast<std::size_t>(cube.extent.width);
  for (std::uint32_t layer = 0; layer < kFaceCount; ++layer) {
    const ImageSubresource *sub = cube.find(0, layer);
    if (sub == nullptr)
      return false;
    for (std::size_t y = 0; y < n; ++y) {
      const std::byte *row = cube.data.data() + sub->offset + y * sub->row_pitch;
      for (std::size_t x = 0; x < n; ++x) {
        std::array<float, 3> raw{};
        std::memcpy(raw.data(), row + x * kTexelBytes, sizeof raw);
        if (!std::isfinite(raw[0]) || !std::isfinite(raw[1]) || !std::isfinite(raw[2]))
          return false;
      }
    }
  }
  return true;
}

// ---- Output ----

// The unit direction of the centre of texel (x, y) of `face` of a face of `n` texels.
struct OutTexel {
  std::uint32_t face = 0;
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t size = 0;
};

Vec3 texelDirection(const OutTexel &texel) noexcept {
  const auto n = static_cast<double>(texel.size);
  const double u = (static_cast<double>(texel.x) + 0.5) / n;
  const double v = (static_cast<double>(texel.y) + 0.5) / n;
  return detail::normalize(cubeDirection(kFaces[texel.face], u, v));
}

void storeTexel(std::byte *at, const Rgb &rgb) noexcept {
  const std::array<float, 4> pixel{static_cast<float>(rgb[0]), static_cast<float>(rgb[1]),
                                   static_cast<float>(rgb[2]), 1.0F};
  std::memcpy(at, pixel.data(), sizeof pixel);
}

// The destination of one level of one face.
struct Plane {
  std::byte *data = nullptr;
  std::size_t pitch = 0;
  std::uint32_t size = 0;
};

// Level 0: the copy (equal sizes) or the bilinear resampling of the input.
void writeBase(const InputCube &input, std::uint32_t face, const Plane &plane) noexcept {
  const bool same = static_cast<std::int64_t>(plane.size) == input.size;
  for (std::uint32_t y = 0; y < plane.size; ++y) {
    for (std::uint32_t x = 0; x < plane.size; ++x) {
      const Rgb rgb = same ? fetchTexel(input, {face, x, y})
                           : sampleCube(input, texelDirection({face, x, y, plane.size}));
      storeTexel(plane.data + static_cast<std::size_t>(y) * plane.pitch +
                     static_cast<std::size_t>(x) * kTexelBytes,
                 rgb);
    }
  }
}

// The GGX parameters of one level.
struct Lobe {
  double alpha = 0.0;
  std::uint32_t sample_count = 0;
  std::uint32_t sequence_offset = 0;
};

// The prefiltered value of the texel whose centre direction is N (V = R = N): see the header.
Rgb prefilterTexel(const InputCube &input, const Vec3 &n, const Lobe &lobe) noexcept {
  const TangentFrame frame = detail::makeTangentFrame(n);
  Rgb sum{0.0, 0.0, 0.0};
  double weights = 0.0;
  for (std::uint32_t i = 0; i < lobe.sample_count; ++i) {
    const Point2 xi = detail::hammersley({lobe.sequence_offset + i, lobe.sample_count});
    const Vec3 h =
        detail::tangentToWorld(frame, detail::importanceSampleGgxTangent(xi, lobe.alpha));
    const double vdoth = dot(n, h);
    const Vec3 l{2.0 * vdoth * h[0] - n[0], 2.0 * vdoth * h[1] - n[1], 2.0 * vdoth * h[2] - n[2]};
    const double ndotl = dot(n, l);
    if (!(ndotl > 0.0))
      continue;
    const Rgb rgb = sampleCube(input, l);
    for (std::size_t c = 0; c < 3; ++c)
      sum[c] += rgb[c] * ndotl;
    weights += ndotl;
  }
  if (!(weights > 0.0))
    return sampleCube(input, n);
  return {sum[0] / weights, sum[1] / weights, sum[2] / weights};
}

void writeFiltered(const InputCube &input, std::uint32_t face,
                   const std::pair<Lobe, Plane> &level) {
  const auto &[lobe, plane] = level;
  for (std::uint32_t y = 0; y < plane.size; ++y) {
    for (std::uint32_t x = 0; x < plane.size; ++x) {
      const Vec3 n = texelDirection({face, x, y, plane.size});
      storeTexel(plane.data + static_cast<std::size_t>(y) * plane.pitch +
                     static_cast<std::size_t>(x) * kTexelBytes,
                 prefilterTexel(input, n, lobe));
    }
  }
}

} // namespace

auto prefilterSpecular(const ImageData &cube, const SpecularPrefilterOptions &options)
    -> terreate::Result<ImageData> {
  constexpr const char *op = "asset::prefilterSpecular";
  if (auto valid = validate(cube); !valid)
    return std::unexpected(std::move(valid.error()));
  if (auto opts = checkOptions(options, op); !opts)
    return std::unexpected(std::move(opts.error()));
  if (auto size = checkImageSize(options.base_face_size, options.base_face_size, 1, options.limits);
      !size)
    return std::unexpected(std::move(size.error()));
  if (auto size = checkImageSize(cube.extent.width, cube.extent.height, 1, options.limits); !size)
    return std::unexpected(std::move(size.error()));
  if (auto shape = checkCube(cube, op); !shape)
    return std::unexpected(std::move(shape.error()));
  if (options.base_face_size > kMaxDimension)
    return std::unexpected(makeError(IblError::size_overflow, op, "base_face_size above 2^30"));

  const ImageExtent extent{options.base_face_size, options.base_face_size, 1};
  auto layout = packedLayout(PixelFormat::rgba32f, extent, options.mip_count, kFaceCount);
  if (!layout)
    return std::unexpected(std::move(layout.error()));
  if (layout->byte_size > options.max_output_bytes)
    return std::unexpected(makeError(IblError::output_too_large, op,
                                     std::to_string(layout->byte_size) + " bytes, at most " +
                                         std::to_string(options.max_output_bytes) + " allowed"));
  if (auto total = totalSamples(options, op); !total)
    return std::unexpected(std::move(total.error()));
  if (!allFinite(cube))
    return std::unexpected(
        makeError(IblError::non_finite_input, op, "a texel of the input is NaN or infinite"));

  InputCube input;
  input.size = static_cast<std::int64_t>(cube.extent.width);
  input.max_radiance = options.max_radiance;
  for (std::uint32_t face = 0; face < kFaceCount; ++face) {
    const ImageSubresource *sub = cube.find(0, face); // validate: every (mip, layer) is present
    if (sub == nullptr)
      return std::unexpected(makeError(IblError::invalid_cube, op, "a face has no level 0"));
    input.faces[face] = cube.data.data() + sub->offset;
    input.pitch[face] = sub->row_pitch;
  }

  ImageData result;
  result.format = PixelFormat::rgba32f;
  result.interpretation = ColorInterpretation::linear;
  result.alpha = AlphaMode::none;
  result.extent = extent;
  result.array_layers = kFaceCount;
  result.mip_levels = options.mip_count;
  result.data.assign(layout->byte_size, std::byte{0});
  result.subresources = std::move(layout->subresources);

  for (std::uint32_t m = 0; m < options.mip_count; ++m) {
    const std::uint32_t size = levelSize(options.base_face_size, m);
    Lobe lobe;
    if (m > 0) {
      const double roughness =
          static_cast<double>(m) / static_cast<double>(options.mip_count - 1); // linear_in_mip
      lobe = {roughness * roughness, options.sample_counts[m], options.sequence_offset};
    }
    for (std::uint32_t face = 0; face < kFaceCount; ++face) {
      const ImageSubresource *sub = result.find(m, face);
      const Plane plane{result.data.data() + sub->offset, sub->row_pitch, size};
      if (m == 0)
        writeBase(input, face, plane);
      else
        writeFiltered(input, face, {lobe, plane});
    }
  }
  if (auto valid = validate(result); !valid)
    return std::unexpected(std::move(valid.error()));
  return result;
}

} // namespace terreate::asset
