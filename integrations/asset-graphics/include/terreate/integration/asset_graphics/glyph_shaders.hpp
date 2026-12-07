#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_SHADERS_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_SHADERS_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>

/// The baseline glyph shaders of #344 (part 3) as offline-compiled SPIR-V, the push-constant block
/// they read, and CPU reference functions of their maths. The GLSL sources are
/// `integrations/asset-graphics/shaders/glyph.vert` and `glyph.frag`; no shader compiler runs at
/// build or run time (see docs/architecture/asset_graphics_glyph.md for how the SPIR-V is made and
/// how drift is detected). Nothing here creates a Vulkan object: the application makes the
/// `graphics::ShaderModule`s and the pipeline.
namespace terreate::integration::asset_graphics {

/// The six SPIR-V blobs: one vertex shader and one fragment shader per way of reading the atlas.
/// A separate blob per kind (not specialization constants) keeps each shader free of branches and
/// each pipeline a plain `createGraphicsPipeline` of two modules.
enum class GlyphShader : std::uint8_t {
  /// The vertex shader, for every atlas kind (it reads the instance buffer only).
  vertex,
  /// `asset::GlyphRasterKind::coverage`: opacity is the texel's `.r`.
  fragment_coverage,
  /// `sdf` and `psdf`: opacity from the signed distance in `.r`.
  fragment_sdf,
  /// `msdf`: opacity from `median(r, g, b)`.
  fragment_msdf,
  /// `mtsdf`: the same as `msdf` (the true distance in `.a` is not read by the baseline shader).
  fragment_mtsdf,
  /// `color_bgra`: the texel's colour (the view's swizzle has made it RGBA) tinted by the instance
  /// colour.
  fragment_color_bgra,
};

/// The entry point name of every blob (`GraphicsPipelineDescription::vertex_entry_point` and
/// `fragment_entry_point`).
inline constexpr const char *glyph_shader_entry_point = "main";

/// The SPIR-V words of `shader`, owned by the library for the whole program (static storage). A
/// value that is not a `GlyphShader` enumerator gives an empty span. Pass the span to
/// `graphics::SpirvBinary::fromWords` and `graphics::createShaderModule`.
[[nodiscard]] auto glyphShaderSpirv(GlyphShader shader) noexcept -> std::span<const std::uint32_t>;

/// The fragment shader that reads an atlas of `kind`: `sdf` and `psdf` share one (a pseudo
/// distance field is read like a distance field), the other kinds have their own. An atlas of any
/// kind uses `GlyphShader::vertex` as its vertex shader.
[[nodiscard]] constexpr auto glyphFragmentShaderFor(asset::GlyphRasterKind kind) noexcept
    -> GlyphShader {
  switch (kind) {
  case asset::GlyphRasterKind::coverage:
    return GlyphShader::fragment_coverage;
  case asset::GlyphRasterKind::sdf:
  case asset::GlyphRasterKind::psdf:
    return GlyphShader::fragment_sdf;
  case asset::GlyphRasterKind::msdf:
    return GlyphShader::fragment_msdf;
  case asset::GlyphRasterKind::mtsdf:
    return GlyphShader::fragment_mtsdf;
  case asset::GlyphRasterKind::color_bgra:
    return GlyphShader::fragment_color_bgra;
  }
  return GlyphShader::fragment_coverage;
}

/// The push-constant block of both shaders (stages vertex and fragment, offset 0), the layout of
/// the GLSL block
///
/// ```
/// layout(push_constant) uniform Push {
///   vec2 viewport_px; float px_range; float edge_value; float page_w; float page_h;
///   uint premultiplied;
/// } pc;
/// ```
///
/// which has the same offsets under the std430-like push-constant rules (scalars at their size,
/// the vec2 at a multiple of 8): 0, 8, 12, 16, 20, 24, total 28 bytes, far below the 128 bytes
/// every device guarantees. `premultiplied` is 0 or 1 and only `color_bgra` reads it. Build it with
/// `glyphPushConstants`.
struct GlyphPushConstants {
  /// The render area in pixels (width, height): the divisor of the pixel to NDC mapping.
  std::array<float, 2> viewport_px{};
  /// `GlyphAtlasParams::px_range`: the width of the distance ramp in bake pixels (`2 * range_px`).
  float px_range = 0.0F;
  /// `GlyphAtlasParams::edge_value`.
  float edge_value = 0.0F;
  /// `GlyphAtlasParams::page_w`: the page width in texels.
  float page_w = 0.0F;
  /// `GlyphAtlasParams::page_h`: the page height in texels.
  float page_h = 0.0F;
  /// `GlyphAtlasParams::premultiplied` as 0 or 1.
  std::uint32_t premultiplied = 0;
};

static_assert(sizeof(GlyphPushConstants) == 28, "GlyphPushConstants is 28 bytes");
static_assert(alignof(GlyphPushConstants) == 4);
static_assert(offsetof(GlyphPushConstants, viewport_px) == 0);
static_assert(offsetof(GlyphPushConstants, px_range) == 8);
static_assert(offsetof(GlyphPushConstants, edge_value) == 12);
static_assert(offsetof(GlyphPushConstants, page_w) == 16);
static_assert(offsetof(GlyphPushConstants, page_h) == 20);
static_assert(offsetof(GlyphPushConstants, premultiplied) == 24);
static_assert(std::is_trivially_copyable_v<GlyphPushConstants>);
static_assert(std::is_standard_layout_v<GlyphPushConstants>);
static_assert(sizeof(GlyphPushConstants) <= 128, "within the guaranteed maxPushConstantsSize");

/// The size of `GlyphPushConstants` in bytes (the range of `glyphPushConstantRanges`).
inline constexpr std::uint32_t glyph_push_constant_bytes = sizeof(GlyphPushConstants);

/// The push constants of a draw of an atlas with `params` into a render area of `viewport_px`.
/// Pure data: nothing is validated here (`validateGlyphDraw` does).
[[nodiscard]] constexpr auto glyphPushConstants(const GlyphAtlasParams &params,
                                                std::array<float, 2> viewport_px) noexcept
    -> GlyphPushConstants {
  GlyphPushConstants constants;
  constants.viewport_px = viewport_px;
  constants.px_range = params.px_range;
  constants.edge_value = params.edge_value;
  constants.page_w = params.page_w;
  constants.page_h = params.page_h;
  constants.premultiplied = params.premultiplied ? 1U : 0U;
  return constants;
}

// ---- The maths of the shaders on the CPU
// ---------------------------------------------------------
//
// These are the formulas of glyph.frag in the same order of float operations, so that a custom
// shader or a test can be compared with the baseline, and so that the tests can check that the
// shader's screen pixel range agrees with the CPU function `screenPxRange` of glyph_index.hpp.

/// `median(a, b, c)` as in the shader: `max(min(a, b), min(max(a, b), c))`.
[[nodiscard]] constexpr auto glyphMedian(std::array<float, 3> rgb) noexcept -> float {
  return std::max(std::min(rgb[0], rgb[1]), std::min(std::max(rgb[0], rgb[1]), rgb[2]));
}

/// The shader's `screenPxRange()`: `max(0.5 * dot(unitRange, screenTexSize), 1.0)` with
/// `unitRange = px_range / (page_w, page_h)` and `screenTexSize = 1 / fwidth(uv)`.
/// `uv_fwidth` is `fwidth(uv)` of the fragment: for an axis aligned quad drawn at scale `k` of the
/// bake size it is `(1 / (page_w * k), 1 / (page_h * k))`, and the result is `px_range * k`
/// (`= screenPxRange(df, k * df.em_pixels)` of the CPU function, which is not clamped). The
/// factor 2 of the CPU function sits in `px_range = 2 * range_px`; the `0.5` here cancels the two
/// components of the dot product.
[[nodiscard]] constexpr auto glyphScreenPxRange(const GlyphAtlasParams &params,
                                                std::array<float, 2> uv_fwidth) noexcept -> float {
  const float unit_x = params.px_range / params.page_w;
  const float unit_y = params.px_range / params.page_h;
  const float size_x = 1.0F / uv_fwidth[0];
  const float size_y = 1.0F / uv_fwidth[1];
  return std::max(0.5F * ((unit_x * size_x) + (unit_y * size_y)), 1.0F);
}

/// The shader's `fieldOpacity(sd)`: `clamp((sd - edge_value) * screen_px_range + 0.5, 0, 1)`, with
/// `edge_value` of `params`.
[[nodiscard]] constexpr auto glyphFieldOpacity(float sd, const GlyphAtlasParams &params,
                                               float screen_px_range) noexcept -> float {
  return std::clamp(((sd - params.edge_value) * screen_px_range) + 0.5F, 0.0F, 1.0F);
}

} // namespace terreate::integration::asset_graphics

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_SHADERS_HPP
