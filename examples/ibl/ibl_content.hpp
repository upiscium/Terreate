// What examples/ibl lights with, as CPU data: no Vulkan, no window, no file. The environment is
// PROCEDURAL: a HDR sky (a blue gradient, an orange horizon band, a dark ground and a bright sun
// disc) written straight into the six faces of an rgba32f cube with `cubeDirection`, then turned
// into an `asset::IblData` by `buildIblData` (the SH9 irradiance, the specular prefilter and the
// BRDF LUT) with every option stated here.
#ifndef TERREATE_EXAMPLES_IBL_IBL_CONTENT_HPP
#define TERREATE_EXAMPLES_IBL_IBL_CONTENT_HPP

#include <terreate/asset/ibl_data.hpp>
#include <terreate/asset/image_cube.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ibl_example {
namespace asset = terreate::asset;

using Vec3 = std::array<double, 3>;

/// The direction of the sun in the environment's own frame (unit length).
inline constexpr Vec3 sun_direction{0.8164965809277261, 0.4082482904638631, 0.4082482904638631};
/// The angular radius of the sun disc (radians) and the radiance at its centre.
inline constexpr double sun_radius = 0.12;
inline constexpr double sun_radiance = 40.0;

/// `v` scaled to unit length (`cubeDirection` returns a point on the face plane, not a unit
/// vector: the radiance functions take unit directions).
[[nodiscard]] inline auto normalized(const Vec3 &v) noexcept -> Vec3 {
  const double length = std::sqrt((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
  return {v[0] / length, v[1] / length, v[2] / length};
}

[[nodiscard]] inline auto lerp3(const Vec3 &a, const Vec3 &b, double t) noexcept -> Vec3 {
  return {a[0] + ((b[0] - a[0]) * t), a[1] + ((b[1] - a[1]) * t), a[2] + ((b[2] - a[2]) * t)};
}

[[nodiscard]] inline auto smoothstep(double edge0, double edge1, double x) noexcept -> double {
  const double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
  return t * t * (3.0 - (2.0 * t));
}

/// The radiance (linear, HDR) of the sky towards the unit direction `d` (Vulkan cube space:
/// +Y is up).
[[nodiscard]] inline auto skyRadiance(const Vec3 &d) noexcept -> Vec3 {
  constexpr Vec3 zenith{0.10, 0.25, 0.65};
  constexpr Vec3 horizon{0.65, 0.75, 0.90};
  constexpr Vec3 ground{0.13, 0.11, 0.09};
  Vec3 colour = d[1] >= 0.0 ? lerp3(horizon, zenith, std::sqrt(std::min(d[1], 1.0)))
                            : lerp3(ground, {0.05, 0.045, 0.04}, std::min(-d[1], 1.0));
  // The coloured band on the horizon, on both sides of it: cool towards -X, warm towards +X (so
  // the environment is not the same all round, and a rotation can be told from its transpose).
  const double band = std::exp(-(d[1] / 0.12) * (d[1] / 0.12));
  const double horizontal = std::max(std::hypot(d[0], d[2]), 1e-6);
  const Vec3 glow = lerp3({0.15, 0.55, 1.10}, {1.40, 0.60, 0.20}, 0.5 + (0.5 * d[0] / horizontal));
  colour = {colour[0] + (glow[0] * band), colour[1] + (glow[1] * band),
            colour[2] + (glow[2] * band)};
  // The sun: a disc with a soft edge.
  const double cos_angle =
      (d[0] * sun_direction[0]) + (d[1] * sun_direction[1]) + (d[2] * sun_direction[2]);
  const double disc = smoothstep(std::cos(sun_radius * 1.2), std::cos(sun_radius * 0.8), cos_angle);
  return {colour[0] + (disc * sun_radiance * 1.00), colour[1] + (disc * sun_radiance * 0.88),
          colour[2] + (disc * sun_radiance * 0.65)};
}

/// A cube (`face_size` texels per side, rgba32f, linear, one level) whose texel centres hold
/// `radiance(direction)`: the faces are filled with `asset::cubeDirection`, face by face in the
/// layer order +X, -X, +Y, -Y, +Z, -Z.
template <typename Radiance>
[[nodiscard]] auto makeEnvironmentCube(std::uint32_t face_size, const Radiance &radiance)
    -> terreate::Result<asset::ImageData> {
  asset::ImageData cube;
  cube.format = asset::PixelFormat::rgba32f;
  cube.interpretation = asset::ColorInterpretation::linear;
  cube.alpha = asset::AlphaMode::none;
  cube.extent = {face_size, face_size, 1};
  cube.array_layers = 6;
  cube.mip_levels = 1;
  auto layout = asset::packedLayout(cube.format, cube.extent, 1, 6);
  if (!layout)
    return std::unexpected(layout.error());
  cube.data.assign(layout->byte_size, std::byte{0});
  cube.subresources = std::move(layout->subresources);
  const double size = static_cast<double>(face_size);
  constexpr std::array<asset::CubeFace, 6> faces{
      asset::CubeFace::positive_x, asset::CubeFace::negative_x, asset::CubeFace::positive_y,
      asset::CubeFace::negative_y, asset::CubeFace::positive_z, asset::CubeFace::negative_z};
  for (std::uint32_t layer = 0; layer < 6; ++layer) {
    auto bytes = cube.bytes(0, layer);
    if (!bytes)
      return std::unexpected(bytes.error());
    for (std::uint32_t y = 0; y < face_size; ++y) {
      for (std::uint32_t x = 0; x < face_size; ++x) {
        const Vec3 direction =
            asset::cubeDirection(faces[layer], (static_cast<double>(x) + 0.5) / size,
                                 (static_cast<double>(y) + 0.5) / size);
        const Vec3 value = radiance(normalized(direction));
        const std::array<float, 4> texel{static_cast<float>(value[0]), static_cast<float>(value[1]),
                                         static_cast<float>(value[2]), 1.0F};
        std::memcpy(bytes->data() + ((std::size_t{y} * face_size + x) * sizeof(texel)),
                    texel.data(), sizeof(texel));
      }
    }
  }
  return cube;
}

/// Everything `buildIblData` is told, in one place. Every number is a choice made HERE (the
/// library has no default for any of them).
struct IblSettings {
  /// The side of the environment cube and of level 0 of the specular cube.
  std::uint32_t face_size = 64;
  /// Levels of the specular cube: 64, 32, 16, 8, 4, 2 texels, roughness m / 5 for level m, so a
  /// band at roughness 0.25 falls between two levels (the trilinear lookup is exercised) and the
  /// last level (roughness 1) is still 2 x 2 texels a face. (A chain down to one texel a face
  /// would make the last level six flat colours: visibly blocky at roughness 1.)
  std::uint32_t mip_count = 6;
  /// GGX samples per texel for the levels 1 to 5 (entry 0 is unused: level 0 is the input).
  /// Why these: the sun is 40 times brighter than the sky and about 0.045 sr large, so it is
  /// the only source of noise in the prefiltered levels. At level 1 (alpha 0.04) the lobe is
  /// about the size of the sun and a few samples hitting or missing its edge make faint ghost
  /// spots next to it (seen with 256 samples), so every level gets 1024: the Hammersley set
  /// is then dense enough for the sun at every roughness. The levels are small (32 x 32 down to
  /// 2 x 2 texels a face), so this is about 8 million samples in total, well under a second
  /// (measured in the first output line); the result is deterministic, not random.
  std::array<std::uint32_t, 6> sample_counts{0, 1024, 1024, 1024, 1024, 1024};
  /// The BRDF LUT: 32 x 32 texels (the clamp extrapolates the half texel at each end) and 256
  /// samples per texel (a smooth function, so 256 is plenty for a 32 x 32 table).
  std::uint32_t lut_size = 32;
  std::uint32_t lut_sample_count = 256;
  /// Multiplied into both the diffuse and the specular term (and the bands).
  double intensity = 1.0;
  /// IblData::rotation; the example turns it over time, a test fixes it.
  std::array<double, 9> rotation = asset::kIdentityRotation;
};

/// The IblData, how long it took to build and the environment it came from.
struct IblContent {
  asset::IblData data;
  double build_ms = 0.0;
};

/// `buildIblData` of `environment` with the options of `settings`, timed.
[[nodiscard]] inline auto buildContent(const asset::ImageData &environment,
                                       const IblSettings &settings)
    -> terreate::Result<IblContent> {
  const auto started = std::chrono::steady_clock::now();
  const asset::IrradianceSh9Options sh(std::nullopt, asset::DecodeLimits{});
  asset::SpecularPrefilterOptions specular(std::nullopt, asset::DecodeLimits{});
  specular.mip_count = settings.mip_count;
  specular.base_face_size = settings.face_size;
  specular.sample_counts = std::span<const std::uint32_t>(settings.sample_counts);
  specular.roughness_mapping = asset::RoughnessMipMapping::linear_in_mip;
  specular.max_output_bytes = 1ULL << 24;
  specular.max_total_samples = 1ULL << 26;
  asset::BrdfLutOptions brdf;
  brdf.size = settings.lut_size;
  brdf.sample_count = settings.lut_sample_count;
  const asset::IblBuildOptions options(sh, specular, brdf, settings.intensity, settings.rotation);
  auto built = asset::buildIblData(environment, options);
  if (!built)
    return std::unexpected(built.error());
  const std::chrono::duration<double, std::milli> elapsed =
      std::chrono::steady_clock::now() - started;
  return IblContent{std::move(*built), elapsed.count()};
}

/// The environment of the example: the procedural sky.
[[nodiscard]] inline auto skyEnvironment(const IblSettings &settings)
    -> terreate::Result<asset::ImageData> {
  return makeEnvironmentCube(settings.face_size, [](const Vec3 &d) { return skyRadiance(d); });
}

} // namespace ibl_example

#endif // TERREATE_EXAMPLES_IBL_IBL_CONTENT_HPP
