// Where examples/ibl draws what, in C++ (no Vulkan): the same layout as shaders/ibl.frag, which
// duplicates these constants (a GLSL file cannot include this header). The CTest
// example.ibl_scene finds the pixels it checks with these functions, so a layout that differs
// between the two is a failing test, not a silent drift. Also the push constants of the shader.
#ifndef TERREATE_EXAMPLES_IBL_IBL_LAYOUT_HPP
#define TERREATE_EXAMPLES_IBL_IBL_LAYOUT_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ibl_example {

/// Five columns: the roughness 0, 0.25, 0.5, 0.75 and 1 of the bands and of the spheres.
inline constexpr std::uint32_t column_count = 5;
/// The sky bands cover the top 30 percent of the target, two sphere rows 28 percent each, the LUT
/// strip the last 14 percent.
inline constexpr double sky_end = 0.30;
inline constexpr double row_height = 0.28;
inline constexpr double lut_begin = 0.86;

/// The perceptual roughness of column `column` (0 to 4).
[[nodiscard]] constexpr auto columnRoughness(std::uint32_t column) noexcept -> double {
  return static_cast<double>(column) / static_cast<double>(column_count - 1);
}

/// A position in pixels, y down.
struct Point {
  double x = 0.0;
  double y = 0.0;
};

/// The size of the target in pixels.
struct TargetSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

/// One sphere impostor: the centre and the radius in pixels. `row` 0 is the metal, 1 the
/// dielectric.
struct SphereCell {
  Point centre{};
  double radius = 0.0;
};

[[nodiscard]] inline auto sphereCell(const TargetSize &size, std::uint32_t column,
                                     std::uint32_t row) noexcept -> SphereCell {
  const double width = static_cast<double>(size.width);
  const double height = static_cast<double>(size.height);
  const double cell_w = width / static_cast<double>(column_count);
  const double row_h = row_height * height;
  SphereCell cell;
  cell.centre = {(static_cast<double>(column) + 0.5) * cell_w,
                 (sky_end * height) + ((static_cast<double>(row) + 0.5) * row_h)};
  cell.radius = 0.45 * std::min(cell_w, row_h);
  return cell;
}

/// The x range [first, last) and the y range [first, last) in pixels of the sky band of a column.
struct PixelRect {
  std::uint32_t x_first = 0;
  std::uint32_t x_last = 0;
  std::uint32_t y_first = 0;
  std::uint32_t y_last = 0;
};

[[nodiscard]] inline auto skyBand(const TargetSize &size, std::uint32_t column) noexcept
    -> PixelRect {
  const auto edge = [&](std::uint32_t c) {
    return static_cast<std::uint32_t>(
        std::ceil(static_cast<double>(size.width) * c / column_count - 0.5));
  };
  return {
      edge(column), edge(column + 1), 0,
      static_cast<std::uint32_t>(std::ceil((sky_end * static_cast<double>(size.height)) - 0.5))};
}

/// The first pixel row of the LUT strip (the first whose centre is at or below `lut_begin`).
[[nodiscard]] inline auto lutStripTop(const TargetSize &size) noexcept -> std::uint32_t {
  return static_cast<std::uint32_t>(
      std::ceil((lut_begin * static_cast<double>(size.height)) - 0.5));
}

/// The direction in world space that the sky band shows at pixel centre `frag` (pixels, y down):
/// the front hemisphere as a plate carree, yaw -90 to +90 degrees across the band, pitch +90 to
/// -90 degrees down it.
[[nodiscard]] inline auto skyBandDirection(const TargetSize &size, Point frag) noexcept
    -> std::array<double, 3> {
  constexpr double pi = 3.14159265358979323846;
  const double cell_w = static_cast<double>(size.width) / static_cast<double>(column_count);
  const double column =
      std::min(std::floor(frag.x / cell_w), static_cast<double>(column_count - 1));
  const double u = (frag.x / cell_w) - column;
  const double v = frag.y / (sky_end * static_cast<double>(size.height));
  const double yaw = (u - 0.5) * pi;
  const double pitch = (0.5 - v) * pi;
  return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
}

/// The normal of the orthographic sphere at pixel centre `frag`, in world space (the camera looks
/// along +Z, so the visible hemisphere faces -Z), and whether the pixel is inside the disc.
struct SphereNormal {
  bool inside = false;
  std::array<double, 3> n{};
};

[[nodiscard]] inline auto sphereNormal(const SphereCell &cell, Point frag) noexcept
    -> SphereNormal {
  const double px = (frag.x - cell.centre.x) / cell.radius;
  const double py = (frag.y - cell.centre.y) / cell.radius;
  const double r2 = (px * px) + (py * py);
  if (r2 > 1.0)
    return {};
  return {true, {px, -py, -std::sqrt(1.0 - r2)}};
}

/// What the shader reads from the push constants: 112 bytes, seven vec4. The three rotation rows
/// are `IblData::rotation` row-major (xyz of each).
struct PushConstants {
  std::array<float, 4> rotation_row0{};
  std::array<float, 4> rotation_row1{};
  std::array<float, 4> rotation_row2{};
  /// intensity, the mip count of the specular cube, the output mode, 0.
  std::array<float, 4> environment{};
  /// The size of the target in pixels, 0, 0.
  std::array<float, 4> viewport{};
  /// The F0 of the metal (rgb), 0.
  std::array<float, 4> metal{};
  /// The albedo of the dielectric (rgb) and its F0 (a grey value).
  std::array<float, 4> dielectric{};
};
static_assert(sizeof(PushConstants) == 112 && alignof(PushConstants) == 4);
static_assert(std::is_standard_layout_v<PushConstants> &&
              std::is_trivially_copyable_v<PushConstants>);

/// How the shader writes the colour it computed.
enum class OutputMode : std::uint8_t {
  /// The linear radiance as it is (a floating point target; what the CTest compares).
  linear = 0,
  /// `c / (1 + c)` per channel: a simple tone map for a target that clamps to 0..1.
  reinhard = 1,
  /// Reinhard, then `pow(., 1 / 2.2)`: for a UNORM (not sRGB) colour attachment.
  reinhard_gamma = 2,
};

} // namespace ibl_example

#endif // TERREATE_EXAMPLES_IBL_IBL_LAYOUT_HPP
