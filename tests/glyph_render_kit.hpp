// The offscreen glyph rendering kit of the GPU tests of #344 (part 3): hand-built glyph atlases of
// every kind, the upload path of part 2, the pipelines made from the description helpers, one
// frame (clear, draw with recordGlyphDraw, read back through the image readback batch) and a CPU
// REFERENCE of the shaders' maths (bilinear texel fetch, screenPxRange, the opacity ramp,
// premultiplied output, the blend equation) the readback is compared with.
//
// The reference deliberately re-implements the sampling and blending instead of calling the
// library: the only library functions it shares with the shaders are the documented CPU formulas
// (glyphScreenPxRange, glyphFieldOpacity, glyphMedian), whose agreement with the CPU function
// screenPxRange is its own test (test_integration_asset_graphics_glyph_shaders.cpp).
#ifndef TERREATE_TESTS_GLYPH_RENDER_KIT_HPP
#define TERREATE_TESTS_GLYPH_RENDER_KIT_HPP

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/glyph_index.hpp>
#include <terreate/integration/asset_graphics/glyph_render.hpp>
#include <terreate/integration/asset_graphics/glyph_shaders.hpp>

#include "gpu_device_loop.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace glyph_kit {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

constexpr std::uint32_t target_size = 64;
constexpr vk::Format target_format = vk::Format::eR8G8B8A8Unorm;
constexpr std::uint64_t wait_ns = 10'000'000'000;

using Rgba8 = std::array<std::uint8_t, 4>;
using Rgba = std::array<float, 4>;
using Image8 = std::vector<Rgba8>; // target_size * target_size pixels, row-major, y down

/// Reports into the test that owns the kit.
struct Context {
  const char *test_name = "";
  int failures = 0;

  bool check(bool condition, const std::string &message) {
    if (!condition) {
      ++failures;
      std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
    }
    return condition;
  }
  template <typename T> bool succeeded(const terreate::Result<T> &result, const std::string &what) {
    if (result)
      return true;
    return check(false,
                 what + ": " + result.error().code().message() + " " + result.error().detail());
  }
};

// ---- The glyph shapes and the hand-built atlases
// ---------------------------------------------------

/// The bake of every test atlas: 16 px per em, range 4 bake pixels each side (px_range 8), edge
/// 0.5, a 28 x 28 bitmap per glyph with a 4 px border, two 32 x 32 pages (glyph 1 on page 0 is a
/// disc, glyph 2 on page 1 is a rounded square).
constexpr float bake_em = 16.0F;
constexpr float range_px = 4.0F;
constexpr std::uint32_t page_extent = 32;
constexpr std::uint32_t content_origin = 2;
constexpr std::uint32_t content_extent = 28;
constexpr std::int32_t bearing_y = -28; // the bitmap sits on the baseline
constexpr std::uint32_t em_q6 = 1024;   // 16 px per em in 26.6

inline asset::GlyphKey glyphKey(std::uint32_t glyph) {
  return asset::GlyphKey{asset::FontId{1}, asset::GlyphId{glyph}};
}

enum class Shape : std::uint8_t { disc, rounded_square };

/// The signed distance in bitmap pixels, positive inside, of `shape` of the given size (the disc's
/// radius or the rounded square's half width) at the centre of texel (x, y) of a 28 x 28 bitmap.
struct Texel {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
};

inline float signedDistance(Shape shape, float size, Texel texel) {
  const std::uint32_t x = texel.x;
  const std::uint32_t y = texel.y;
  const float cx = static_cast<float>(x) + 0.5F - 14.0F;
  const float cy = static_cast<float>(y) + 0.5F - 14.0F;
  if (shape == Shape::disc)
    return size - std::hypot(cx, cy);
  const float corner = 3.0F;
  const float qx = std::fabs(cx) - (size - corner);
  const float qy = std::fabs(cy) - (size - corner);
  const float outside = std::hypot(std::max(qx, 0.0F), std::max(qy, 0.0F));
  const float inside = std::min(std::max(qx, qy), 0.0F);
  return -(outside + inside - corner);
}

inline std::uint8_t toByte(float value) {
  return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

/// A stored distance of a signed field: `0.5 + d / (2 * range_px)`.
inline std::uint8_t fieldByte(float distance) {
  return toByte(0.5F + (distance / (2.0F * range_px)));
}

inline std::uint8_t coverageByte(float distance) { return toByte(0.5F + distance); }

/// What an atlas holds.
struct AtlasSpec {
  asset::GlyphRasterKind kind = asset::GlyphRasterKind::sdf;
  asset::AlphaMode alpha = asset::AlphaMode::none; // color_bgra only
  std::uint32_t page_height = page_extent;         // a taller page makes the page non-square
};

/// The semantic colour (R, G, B) of texel (x, y) of the colour glyphs: every channel differs, so
/// a swapped red and blue is visible.
inline std::array<std::uint8_t, 3> glyphColor(Texel texel) {
  const std::uint32_t x = texel.x;
  const std::uint32_t y = texel.y;
  return {static_cast<std::uint8_t>(30U + (7U * x)), static_cast<std::uint8_t>(30U + (7U * y)),
          static_cast<std::uint8_t>(210U - (3U * x))};
}

inline std::size_t bytesPerTexel(asset::GlyphRasterKind kind) {
  return (kind == asset::GlyphRasterKind::coverage || kind == asset::GlyphRasterKind::sdf ||
          kind == asset::GlyphRasterKind::psdf)
             ? 1
             : 4;
}

inline void putTexel(std::vector<std::byte> &bytes, std::size_t at,
                     std::span<const std::uint8_t> v) {
  for (std::size_t i = 0; i < v.size(); ++i)
    bytes[at + i] = static_cast<std::byte>(v[i]);
}

/// The bytes of the content texel (x, y) of a glyph of `shape` in an atlas of `spec`.
inline std::vector<std::uint8_t> texelOf(const AtlasSpec &spec, Shape shape, Texel texel) {
  using asset::GlyphRasterKind;
  const float size = 8.0F;
  switch (spec.kind) {
  case GlyphRasterKind::coverage:
    return {coverageByte(signedDistance(shape, size, texel))};
  case GlyphRasterKind::sdf:
  case GlyphRasterKind::psdf:
    return {fieldByte(signedDistance(shape, size, texel))};
  case GlyphRasterKind::msdf:
  case GlyphRasterKind::mtsdf: {
    // Three different fields: the median is the middle one (B), which is neither the first nor
    // the largest, so a wrong channel or a wrong median is seen. The alpha of an mtsdf is a
    // different field again (the baseline shader must not read it).
    const std::uint8_t r = fieldByte(signedDistance(shape, size + 2.0F, texel));
    const std::uint8_t g = fieldByte(signedDistance(shape, size - 2.0F, texel));
    const std::uint8_t b = fieldByte(signedDistance(shape, size, texel));
    const std::uint8_t a = spec.kind == GlyphRasterKind::mtsdf
                               ? fieldByte(signedDistance(shape, size + 4.0F, texel))
                               : std::uint8_t{255};
    return {r, g, b, a};
  }
  case GlyphRasterKind::color_bgra: {
    const auto rgb = glyphColor(texel);
    const std::uint8_t alpha = coverageByte(signedDistance(shape, size, texel));
    std::array<std::uint8_t, 3> stored = rgb;
    if (spec.alpha == asset::AlphaMode::premultiplied) {
      for (auto &channel : stored)
        channel = static_cast<std::uint8_t>((channel * static_cast<unsigned>(alpha) + 127U) / 255U);
    }
    return {stored[2], stored[1], stored[0], alpha}; // the bytes are B, G, R, A
  }
  }
  return {};
}

inline asset::ImageData makePage(const AtlasSpec &spec, Shape shape) {
  const std::size_t texel = bytesPerTexel(spec.kind);
  asset::ImageData page;
  page.format = texel == 1 ? asset::PixelFormat::r8 : asset::PixelFormat::rgba8;
  page.interpretation = asset::ColorInterpretation::linear;
  page.alpha =
      spec.kind == asset::GlyphRasterKind::color_bgra ? spec.alpha : asset::AlphaMode::none;
  page.extent = {page_extent, spec.page_height, 1};
  const std::size_t pitch = page_extent * texel;
  page.data.assign(pitch * spec.page_height, std::byte{0});
  for (std::uint32_t y = 0; y < content_extent; ++y) {
    for (std::uint32_t x = 0; x < content_extent; ++x) {
      const auto value = texelOf(spec, shape, {x, y});
      putTexel(page.data, ((content_origin + y) * pitch) + ((content_origin + x) * texel), value);
    }
  }
  // Outside the content the page holds "far outside" (0) for fields and transparent texels.
  page.subresources.push_back({0, 0, 0, pitch, pitch * spec.page_height});
  return page;
}

inline asset::GlyphAtlas makeAtlas(const AtlasSpec &spec) {
  asset::GlyphAtlas atlas;
  atlas.kind = spec.kind;
  atlas.page_extent = {page_extent, spec.page_height};
  if (asset::isDistanceFieldKind(spec.kind)) {
    atlas.df = asset::DistanceFieldInfo{.range_px = range_px,
                                        .em_pixels = bake_em,
                                        .is_signed = true,
                                        .edge_value = 0.5F,
                                        .pad_px = 4};
  }
  const std::array<Shape, 2> shapes{Shape::disc, Shape::rounded_square};
  for (std::uint32_t page = 0; page < shapes.size(); ++page) {
    atlas.pages.push_back(makePage(spec, shapes[page]));
    asset::GlyphAtlasEntry entry;
    entry.raster = {glyphKey(page + 1), spec.kind, em_q6};
    entry.rect = {0, 0, page_extent, spec.page_height};
    entry.content = {content_origin, content_origin, content_extent, content_extent};
    entry.page = page;
    entry.bearing_x_px = 0;
    entry.bearing_y_px = bearing_y;
    atlas.entries.push_back(entry);
  }
  return atlas;
}

// ---- The CPU reference
// ------------------------------------------------------------------------------

/// The texels as the shader sees them (after the view swizzle), 0..1, per page, row-major and
/// tightly packed.
struct ReferenceAtlas {
  asset::GlyphRasterKind kind = asset::GlyphRasterKind::sdf;
  ag::GlyphAtlasParams params;
  std::size_t width = 0;
  std::size_t height = 0;
  std::vector<std::vector<Rgba>> pages;
};

/// The reference of an atlas of 8-bit pages (r8 or rgba8; the format of every kind the kit uses).
inline ReferenceAtlas makeReference(const asset::GlyphAtlas &atlas,
                                    const ag::GlyphAtlasParams &params) {
  ReferenceAtlas reference;
  reference.kind = atlas.kind;
  reference.params = params;
  reference.width = atlas.page_extent.width;
  reference.height = atlas.page_extent.height;
  const std::size_t texel = bytesPerTexel(atlas.kind);
  for (const auto &page : atlas.pages) {
    const std::size_t pitch = page.subresources[0].row_pitch;
    const std::size_t offset = page.subresources[0].offset;
    std::vector<Rgba> texels;
    for (std::size_t y = 0; y < reference.height; ++y) {
      for (std::size_t x = 0; x < reference.width; ++x) {
        const std::size_t i = offset + (y * pitch) + (x * texel);
        const auto byte = [&](std::size_t c) {
          return static_cast<float>(std::to_integer<unsigned>(page.data[i + c])) / 255.0F;
        };
        if (texel == 1)
          texels.push_back({byte(0), 0.0F, 0.0F, 1.0F});
        else if (atlas.kind == asset::GlyphRasterKind::color_bgra)
          texels.push_back({byte(2), byte(1), byte(0), byte(3)}); // the view swaps R and B
        else
          texels.push_back({byte(0), byte(1), byte(2), byte(3)});
      }
    }
    reference.pages.push_back(std::move(texels));
  }
  return reference;
}

/// Bilinear fetch with clamp to edge, texel centres at +0.5, as a linear sampler without mips.
inline Rgba sampleBilinear(const ReferenceAtlas &atlas, std::uint32_t page,
                           std::array<float, 2> uv) {
  const float u = uv[0];
  const float v = uv[1];
  const float tx = (u * static_cast<float>(atlas.width)) - 0.5F;
  const float ty = (v * static_cast<float>(atlas.height)) - 0.5F;
  const float fx0 = std::floor(tx);
  const float fy0 = std::floor(ty);
  const float wx = tx - fx0;
  const float wy = ty - fy0;
  const auto clampIndex = [](float f, std::size_t extent) {
    return static_cast<std::size_t>(
        std::clamp(static_cast<long>(f), 0L, static_cast<long>(extent) - 1L));
  };
  const std::size_t x0 = clampIndex(fx0, atlas.width);
  const std::size_t x1 = clampIndex(fx0 + 1.0F, atlas.width);
  const std::size_t y0 = clampIndex(fy0, atlas.height);
  const std::size_t y1 = clampIndex(fy0 + 1.0F, atlas.height);
  const auto &texels = atlas.pages[page];
  const auto at = [&](std::size_t x, std::size_t y) { return texels[(y * atlas.width) + x]; };
  Rgba out{};
  for (std::size_t c = 0; c < 4; ++c) {
    const float top = (at(x0, y0)[c] * (1.0F - wx)) + (at(x1, y0)[c] * wx);
    const float bottom = (at(x0, y1)[c] * (1.0F - wx)) + (at(x1, y1)[c] * wx);
    out[c] = (top * (1.0F - wy)) + (bottom * wy);
  }
  return out;
}

/// The premultiplied output of the fragment shader of `atlas.kind` for the texel colour `t` at a
/// fragment with `uv_fwidth` of an instance of `color`.
inline Rgba shade(const ReferenceAtlas &atlas, const Rgba &t, std::array<float, 2> uv_fwidth,
                  const Rgba &color) {
  const auto &params = atlas.params;
  const auto distance = [&](float sd) {
    return ag::glyphFieldOpacity(sd, params, ag::glyphScreenPxRange(params, uv_fwidth));
  };
  float alpha = 1.0F;
  switch (atlas.kind) {
  case asset::GlyphRasterKind::coverage:
    alpha = t[0] * color[3];
    break;
  case asset::GlyphRasterKind::sdf:
  case asset::GlyphRasterKind::psdf:
    alpha = distance(t[0]) * color[3];
    break;
  case asset::GlyphRasterKind::msdf:
  case asset::GlyphRasterKind::mtsdf:
    alpha = distance(ag::glyphMedian({t[0], t[1], t[2]})) * color[3];
    break;
  case asset::GlyphRasterKind::color_bgra: {
    const float premultiplied = params.premultiplied ? 1.0F : t[3];
    return {t[0] * premultiplied * color[0] * color[3], t[1] * premultiplied * color[1] * color[3],
            t[2] * premultiplied * color[2] * color[3], t[3] * color[3]};
  }
  }
  return {color[0] * alpha, color[1] * alpha, color[2] * alpha, alpha};
}

inline float quantize(float value) {
  return std::round(std::clamp(value, 0.0F, 1.0F) * 255.0F) / 255.0F;
}

/// Draws `instances` of `atlas` onto `image` (premultiplied ONE, ONE_MINUS_SRC_ALPHA blending,
/// each draw quantized to 8 bits as the target is).
inline void drawReference(Image8 &image, const ReferenceAtlas &atlas,
                          std::span<const ag::GlyphInstance> instances) {
  for (const auto &instance : instances) {
    const Rgba color{static_cast<float>(instance.color[0]) / 255.0F,
                     static_cast<float>(instance.color[1]) / 255.0F,
                     static_cast<float>(instance.color[2]) / 255.0F,
                     static_cast<float>(instance.color[3]) / 255.0F};
    const std::array<float, 2> uv_fwidth{
        std::fabs((instance.uv[2] - instance.uv[0]) / instance.size[0]),
        std::fabs((instance.uv[3] - instance.uv[1]) / instance.size[1])};
    for (std::uint32_t y = 0; y < target_size; ++y) {
      for (std::uint32_t x = 0; x < target_size; ++x) {
        const float px = static_cast<float>(x) + 0.5F;
        const float py = static_cast<float>(y) + 0.5F;
        const float tx = (px - instance.position[0]) / instance.size[0];
        const float ty = (py - instance.position[1]) / instance.size[1];
        if (tx < 0.0F || tx >= 1.0F || ty < 0.0F || ty >= 1.0F)
          continue;
        const float u = instance.uv[0] + (tx * (instance.uv[2] - instance.uv[0]));
        const float v = instance.uv[1] + (ty * (instance.uv[3] - instance.uv[1]));
        const Rgba out =
            shade(atlas, sampleBilinear(atlas, instance.page, {u, v}), uv_fwidth, color);
        Rgba8 &dst = image[(static_cast<std::size_t>(y) * target_size) + x];
        for (std::size_t c = 0; c < 4; ++c) {
          const float d = static_cast<float>(dst[c]) / 255.0F;
          dst[c] = toByte(quantize(out[c] + (d * (1.0F - out[3]))));
        }
      }
    }
  }
}

inline Image8 filled(const Rgba8 &color) {
  return Image8(static_cast<std::size_t>(target_size) * target_size, color);
}

struct Difference {
  float max_abs = 0.0F;  // in 1/255 units
  float mean_abs = 0.0F; // in 1/255 units, over all channels of all pixels
  std::uint32_t worst_x = 0;
  std::uint32_t worst_y = 0;
};

inline Difference compare(const Image8 &actual, const Image8 &expected) {
  Difference difference;
  double sum = 0.0;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    for (std::size_t c = 0; c < 4; ++c) {
      const float d =
          std::fabs(static_cast<float>(actual[i][c]) - static_cast<float>(expected[i][c]));
      sum += static_cast<double>(d);
      if (d > difference.max_abs) {
        difference.max_abs = d;
        difference.worst_x = static_cast<std::uint32_t>(i % target_size);
        difference.worst_y = static_cast<std::uint32_t>(i / target_size);
      }
    }
  }
  difference.mean_abs = static_cast<float>(sum / static_cast<double>(actual.size() * 4));
  return difference;
}

// ---- The atlas on the GPU
// ---------------------------------------------------------------------------

/// An atlas uploaded with the part 2 path, its index, its descriptor set and its CPU reference.
struct AtlasResources {
  asset::GlyphAtlas cpu;
  std::unique_ptr<ag::GlyphAtlasUploadResult> gpu;
  ag::GlyphIndex index;
  graphics::DescriptorSet set;
  ReferenceAtlas reference;
  asset::GlyphRasterKind kind = asset::GlyphRasterKind::sdf;
};

/// Everything per device FOR ONE PLACEMENT of the per-draw data (`push` or `uniform`): shader
/// modules, set and pipeline layout, descriptor pool, the per-draw uniform buffer (`uniform`), the
/// offscreen target and the pipelines per fragment shader.
struct Kit {
  /// The placement every helper of this kit is used with (REQUIRED, set by initKit).
  ag::GlyphDataPlacement placement{};
  /// `uniform`: the per-draw slots (one per draw of a frame; a frame is waited before the next).
  std::unique_ptr<graphics::Buffer> draw_buffer;
  std::uint32_t slot_bytes = 0;
  gpu_loop::DeviceRun *gpu = nullptr;
  Context *context = nullptr;
  std::unique_ptr<graphics::DescriptorSetLayout> set_layout;
  std::unique_ptr<graphics::PipelineLayout> pipeline_layout;
  std::unique_ptr<graphics::DescriptorPool> pool;
  std::unique_ptr<graphics::ShaderModule> vertex;
  std::map<ag::GlyphShader, graphics::ShaderModule> fragments;
  std::map<ag::GlyphShader, graphics::GraphicsPipeline> pipelines;
  std::unique_ptr<graphics::Image> target;
  std::unique_ptr<graphics::ImageView> target_view;
  std::unique_ptr<graphics::CommandPool> command_pool;
  graphics::CompletionIdentity identity{};
  std::uint64_t serial = 0;
};

inline std::optional<graphics::ShaderModule> makeModule(Kit &kit, ag::GlyphShader shader) {
  const auto binary = graphics::SpirvBinary::fromWords(ag::glyphShaderSpirv(shader));
  if (!kit.context->succeeded(binary, "SpirvBinary"))
    return std::nullopt;
  auto module = graphics::createShaderModule(kit.gpu->device, *binary);
  if (!kit.context->succeeded(module, "ShaderModule"))
    return std::nullopt;
  return std::move(*module);
}

/// The pipeline for `shader` (a fragment shader), made from `glyphPipelineDescription` and
/// cached. `customize` may edit the description first (for the negative tests).
inline graphics::GraphicsPipeline *pipelineFor(Kit &kit, ag::GlyphShader shader) {
  if (const auto found = kit.pipelines.find(shader); found != kit.pipelines.end())
    return &found->second;
  if (kit.fragments.find(shader) == kit.fragments.end()) {
    auto module = makeModule(kit, shader);
    if (!module)
      return nullptr;
    kit.fragments.emplace(shader, std::move(*module));
  }
  ag::GlyphPipelineRequest request;
  request.placement = kit.placement;
  request.color_format = target_format;
  const auto description = ag::glyphPipelineDescription(request);
  if (!kit.context->succeeded(description, "glyphPipelineDescription"))
    return nullptr;
  auto pipeline = graphics::createGraphicsPipeline(
      kit.gpu->device, *kit.pipeline_layout, *kit.vertex, kit.fragments.at(shader), *description);
  if (!kit.context->succeeded(pipeline, "createGraphicsPipeline"))
    return nullptr;
  return &kit.pipelines.emplace(shader, std::move(*pipeline)).first->second;
}

/// False (and a recorded failure) when anything could not be made.
/// The most draws one frame of a kit may record (the slots of the per-draw buffer).
constexpr std::uint32_t max_draws_per_frame = 16;

inline bool initKit(Kit &kit, gpu_loop::DeviceRun &gpu, Context &context,
                    ag::GlyphDataPlacement placement) {
  kit.gpu = &gpu;
  kit.context = &context;
  kit.placement = placement;
  const auto &limits = gpu.candidate.capabilities().properties.limits;
  const auto set_description = ag::glyphDescriptorSetLayoutDescription(placement);
  if (!context.succeeded(set_description, "glyphDescriptorSetLayoutDescription"))
    return false;
  auto set_layout = graphics::createDescriptorSetLayout(gpu.device, *set_description);
  if (!context.succeeded(set_layout, "DescriptorSetLayout"))
    return false;
  kit.set_layout = std::make_unique<graphics::DescriptorSetLayout>(std::move(*set_layout));
  const std::array<const graphics::DescriptorSetLayout *, 1> layouts{&*kit.set_layout};
  const auto layout_description =
      ag::glyphPipelineLayoutDescription(placement, {}, limits.maxPushConstantsSize);
  if (!context.succeeded(layout_description, "glyphPipelineLayoutDescription"))
    return false;
  auto pipeline_layout = graphics::createPipelineLayout(gpu.device, layouts, *layout_description);
  if (!context.succeeded(pipeline_layout, "PipelineLayout"))
    return false;
  kit.pipeline_layout = std::make_unique<graphics::PipelineLayout>(std::move(*pipeline_layout));
  graphics::DescriptorPoolDescription pool_description;
  pool_description.max_sets = 16;
  pool_description.sizes = {{vk::DescriptorType::eCombinedImageSampler, 16}};
  if (placement == ag::GlyphDataPlacement::uniform)
    pool_description.sizes.push_back({vk::DescriptorType::eUniformBufferDynamic, 16});
  auto pool = graphics::createDescriptorPool(gpu.device, pool_description);
  if (!context.succeeded(pool, "DescriptorPool"))
    return false;
  kit.pool = std::make_unique<graphics::DescriptorPool>(std::move(*pool));
  if (placement == ag::GlyphDataPlacement::uniform) {
    const auto slot_bytes = ag::glyphDrawUniformSlotBytes(
        static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment));
    if (!context.succeeded(slot_bytes, "glyphDrawUniformSlotBytes"))
      return false;
    kit.slot_bytes = *slot_bytes;
    const auto description =
        ag::glyphDrawUniformBufferDescription(max_draws_per_frame, kit.slot_bytes);
    if (!context.succeeded(description, "glyphDrawUniformBufferDescription"))
      return false;
    auto draw_buffer = graphics::createBuffer(gpu.allocator, *description);
    if (!context.succeeded(draw_buffer, "per-draw uniform Buffer"))
      return false;
    kit.draw_buffer = std::make_unique<graphics::Buffer>(std::move(*draw_buffer));
  }
  auto vertex = makeModule(kit, ag::glyphVertexShaderFor(placement));
  if (!vertex)
    return false;
  kit.vertex = std::make_unique<graphics::ShaderModule>(std::move(*vertex));

  graphics::ImageDescription image_description;
  image_description.format = target_format;
  image_description.extent = vk::Extent3D{target_size, target_size, 1};
  image_description.usage =
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
  auto target = graphics::createImage(gpu.allocator, image_description);
  if (!context.succeeded(target, "target Image"))
    return false;
  kit.target = std::make_unique<graphics::Image>(std::move(*target));
  graphics::ImageViewDescription view_description;
  view_description.format = target_format;
  view_description.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  auto view = graphics::createImageView(gpu.device, *kit.target, view_description);
  if (!context.succeeded(view, "target ImageView"))
    return false;
  kit.target_view = std::make_unique<graphics::ImageView>(std::move(*view));
  graphics::CommandPoolDescription pool_command;
  pool_command.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto command_pool = graphics::createCommandPool(gpu.device, pool_command);
  if (!context.succeeded(command_pool, "CommandPool"))
    return false;
  kit.command_pool = std::make_unique<graphics::CommandPool>(std::move(*command_pool));
  kit.identity = {&kit, 0};
  return true;
}

/// Uploads `atlas` (blocking: part 2's convenience), indexes it and writes its descriptor set.
inline std::unique_ptr<AtlasResources> makeResources(Kit &kit, asset::GlyphAtlas atlas) {
  auto resources = std::make_unique<AtlasResources>();
  resources->cpu = std::move(atlas);
  resources->kind = resources->cpu.kind;
  auto uploaded = ag::uploadGlyphAtlasBlocking(
      kit.gpu->device, kit.gpu->allocator, kit.gpu->queue, resources->cpu, wait_ns,
      ag::GlyphAtlasUploadConvenienceDescription(ag::Rgb8Policy::expand_to_rgba8, 0.0F));
  if (!kit.context->succeeded(uploaded, "uploadGlyphAtlasBlocking"))
    return nullptr;
  resources->gpu = std::make_unique<ag::GlyphAtlasUploadResult>(std::move(*uploaded));
  auto index = ag::GlyphIndex::build(resources->cpu, 0.0F);
  if (!kit.context->succeeded(index, "GlyphIndex::build"))
    return nullptr;
  resources->index = std::move(*index);
  auto set = kit.pool->allocate(*kit.set_layout);
  if (!kit.context->succeeded(set, "allocate the glyph descriptor set"))
    return nullptr;
  resources->set = std::move(*set);
  if (!kit.context->succeeded(ag::updateGlyphAtlasDescriptor(kit.gpu->device, *kit.set_layout,
                                                             resources->set, resources->gpu->atlas),
                              "updateGlyphAtlasDescriptor"))
    return nullptr;
  if (kit.placement == ag::GlyphDataPlacement::uniform &&
      !kit.context->succeeded(ag::updateGlyphDrawDescriptor(kit.gpu->device, *kit.set_layout,
                                                            resources->set, *kit.draw_buffer),
                              "updateGlyphDrawDescriptor"))
    return nullptr;
  resources->reference = makeReference(resources->cpu, resources->gpu->atlas.params);
  return resources;
}

// ---- One frame
// ------------------------------------------------------------------------------------

struct Rejected {
  std::function<void(ag::GlyphDrawParams &)> edit;
  ag::GlyphRenderError expected = ag::GlyphRenderError::null_resource;
  /// True when the edited draw is valid and must succeed (a count of 0 records nothing).
  bool expect_ok = false;
};

struct DrawItem {
  const AtlasResources *atlas = nullptr;
  std::span<const ag::GlyphInstance> instances;
  /// An application-owned instance buffer, or null for a temporary host-visible one the frame
  /// makes.
  const graphics::Buffer *buffer = nullptr;
  vk::DeviceSize offset = 0;
  /// Draws that must be REFUSED before anything is recorded (negative tests): each edits a copy of
  /// the valid parameters of this draw and names the error `recordGlyphDraw` must return.
  std::vector<Rejected> rejected;
  /// A pipeline and a layout other than the kit's (a layout with an application push-constant
  /// range, for example), or null for the kit's own.
  const graphics::GraphicsPipeline *pipeline = nullptr;
  const graphics::PipelineLayout *layout = nullptr;
};

struct FrameDescription {
  Rgba8 clear{0, 0, 0, 0};
  std::vector<DrawItem> draws;
};

/// What a frame returns: the pixels, the receipt of the submission and the fence of that receipt,
/// which must stay alive for as long as the receipt is polled (a transient pool's `collect`).
struct FrameResult {
  Image8 pixels;
  graphics::SubmissionReceipt receipt;
  std::optional<graphics::Fence> fence;
};

inline std::optional<graphics::Buffer> hostInstanceBuffer(Kit &kit,
                                                          std::span<const ag::GlyphInstance> data) {
  const auto description = ag::glyphInstanceBufferDescription(
      data.size(), graphics::BufferMemoryIntent::host_sequential_write);
  if (!kit.context->succeeded(description, "glyphInstanceBufferDescription"))
    return std::nullopt;
  auto buffer = graphics::createBuffer(kit.gpu->allocator, *description);
  if (!kit.context->succeeded(buffer, "instance Buffer"))
    return std::nullopt;
  auto mapped = buffer->map();
  if (!kit.context->succeeded(mapped, "map the instance Buffer"))
    return std::nullopt;
  std::memcpy(*mapped, data.data(), data.size_bytes());
  if (!kit.context->succeeded(buffer->flush(), "flush the instance Buffer"))
    return std::nullopt;
  return std::move(*buffer);
}

inline graphics::ImageBarrierDescription targetBarrier(vk::PipelineStageFlags2 src_stage,
                                                       vk::AccessFlags2 src_access,
                                                       vk::PipelineStageFlags2 dst_stage,
                                                       vk::AccessFlags2 dst_access) {
  graphics::ImageBarrierDescription barrier;
  barrier.src_stage = src_stage;
  barrier.src_access = src_access;
  barrier.dst_stage = dst_stage;
  barrier.dst_access = dst_access;
  barrier.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  return barrier;
}

/// Records the draws of `frame` inside `scope`. False on any failure.
inline bool recordDraws(Kit &kit, const graphics::CommandBuffer &command,
                        const graphics::RenderingScope &scope, const FrameDescription &frame,
                        std::vector<graphics::Buffer> &temporaries) {
  auto &context = *kit.context;
  if (frame.draws.size() > max_draws_per_frame) {
    context.check(false, "a frame has more draws than the per-draw buffer has slots");
    return false;
  }
  const std::array<float, 2> viewport{static_cast<float>(target_size),
                                      static_cast<float>(target_size)};
  std::uint32_t slot = 0;
  for (const DrawItem &draw : frame.draws) {
    const graphics::GraphicsPipeline *pipeline = draw.pipeline;
    if (pipeline == nullptr)
      pipeline = pipelineFor(kit, ag::glyphFragmentShaderFor(draw.atlas->kind, kit.placement));
    if (pipeline == nullptr)
      return false;
    const graphics::Buffer *buffer = draw.buffer;
    if (buffer == nullptr) {
      auto made = hostInstanceBuffer(kit, draw.instances);
      if (!made)
        return false;
      buffer = &temporaries.emplace_back(std::move(*made));
    }
    ag::GlyphDrawParams params;
    params.pipeline = pipeline;
    params.layout = draw.layout != nullptr ? draw.layout : &*kit.pipeline_layout;
    params.descriptor_set = &draw.atlas->set;
    params.instance_buffer = buffer;
    params.instance_offset = draw.offset;
    params.instance_count = static_cast<std::uint32_t>(draw.instances.size());
    params.placement = kit.placement;
    if (kit.placement == ag::GlyphDataPlacement::uniform) {
      // The numbers of this draw in its own slot (the previous frame was waited for).
      if (!context.succeeded(ag::writeGlyphDrawUniforms(*kit.draw_buffer, slot, kit.slot_bytes,
                                                        draw.atlas->gpu->atlas.params, viewport),
                             "writeGlyphDrawUniforms"))
        return false;
      params.draw_uniform_buffer = &*kit.draw_buffer;
      params.draw_uniform_offset = slot * kit.slot_bytes;
      ++slot;
    } else {
      params.atlas = draw.atlas->gpu->atlas.params;
      params.viewport_px = viewport;
    }
    for (const Rejected &rejected : draw.rejected) {
      auto bad = params;
      rejected.edit(bad);
      const auto refused = ag::recordGlyphDraw(kit.gpu->device, command, scope, bad);
      if (rejected.expect_ok) {
        context.succeeded(refused, "a draw of 0 instances");
        continue;
      }
      context.check(!refused && refused.error().code() == make_error_code(rejected.expected),
                    "a rejected draw is refused with its error before anything is recorded");
    }
    if (!context.succeeded(ag::recordGlyphDraw(kit.gpu->device, command, scope, params),
                           "recordGlyphDraw"))
      return false;
  }
  return true;
}

inline bool recordFrame(Kit &kit, const graphics::CommandBuffer &command,
                        const FrameDescription &frame, std::vector<graphics::Buffer> &temporaries,
                        const graphics::PreparedReadbackBatch &readback) {
  auto &context = *kit.context;
  auto &device = kit.gpu->device;
  auto to_attachment = targetBarrier(vk::PipelineStageFlagBits2::eTopOfPipe, {},
                                     vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     vk::AccessFlagBits2::eColorAttachmentWrite);
  to_attachment.new_layout = vk::ImageLayout::eColorAttachmentOptimal;
  if (!context.succeeded(graphics::recordImageBarrier(device, command, *kit.target, to_attachment),
                         "barrier to colour attachment"))
    return false;
  const auto channel = [](std::uint8_t v) { return static_cast<float>(v) / 255.0F; };
  const vk::ClearValue clear{
      vk::ClearColorValue{std::array<float, 4>{channel(frame.clear[0]), channel(frame.clear[1]),
                                               channel(frame.clear[2]), channel(frame.clear[3])}}};
  graphics::RenderingDescription rendering;
  rendering.render_area = vk::Rect2D{{0, 0}, {target_size, target_size}};
  rendering.color_attachments = {
      {&*kit.target, &*kit.target_view, vk::ImageLayout::eColorAttachmentOptimal,
       vk::AttachmentLoadOp::eClear, vk::AttachmentStoreOp::eStore, clear}};
  auto scope = graphics::recordBeginRendering(device, command, rendering);
  if (!context.succeeded(scope, "recordBeginRendering"))
    return false;
  const bool viewport = context.succeeded(
      graphics::recordSetViewport(device, command,
                                  vk::Viewport{0.0F, 0.0F, static_cast<float>(target_size),
                                               static_cast<float>(target_size), 0.0F, 1.0F}),
      "set viewport");
  const bool scissor = context.succeeded(
      graphics::recordSetScissor(device, command, vk::Rect2D{{0, 0}, {target_size, target_size}}),
      "set scissor");
  const bool drawn = viewport && scissor && recordDraws(kit, command, *scope, frame, temporaries);
  if (!context.succeeded(graphics::recordEndRendering(device, command, std::move(*scope)),
                         "recordEndRendering") ||
      !drawn)
    return false;
  auto to_transfer =
      targetBarrier(vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    vk::AccessFlagBits2::eColorAttachmentWrite,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
  to_transfer.old_layout = vk::ImageLayout::eColorAttachmentOptimal;
  to_transfer.new_layout = vk::ImageLayout::eTransferSrcOptimal;
  if (!context.succeeded(graphics::recordImageBarrier(device, command, *kit.target, to_transfer),
                         "barrier to transfer source"))
    return false;
  return context.succeeded(graphics::recordReadbackBatch(device, command, readback),
                           "recordReadbackBatch");
}

/// Renders `frame` into the 64 x 64 target and reads it back. One submission, one fence wait.
inline std::optional<FrameResult> renderFrame(Kit &kit, const FrameDescription &frame) {
  auto &context = *kit.context;
  auto &device = kit.gpu->device;
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = VkExtent3D{target_size, target_size, 1};
  const std::array<graphics::ImageReadbackItem, 1> reads{
      {{&*kit.target, vk::ImageLayout::eTransferSrcOptimal, region}}};
  auto readback = graphics::prepareReadbackBatch(
      kit.gpu->allocator, graphics::ReadbackBatchDescription{.images = reads});
  if (!context.succeeded(readback, "prepareReadbackBatch"))
    return std::nullopt;
  auto command = kit.command_pool->allocatePrimary();
  if (!context.succeeded(command, "allocate a command buffer"))
    return std::nullopt;
  if (!context.succeeded(command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
                         "begin the command buffer"))
    return std::nullopt;
  std::vector<graphics::Buffer> temporaries;
  temporaries.reserve(frame.draws.size());
  if (!recordFrame(kit, *command, frame, temporaries, *readback))
    return std::nullopt;
  if (!context.succeeded(command->end(), "end the command buffer"))
    return std::nullopt;
  auto fence = graphics::createFence(device, {});
  if (!context.succeeded(fence, "Fence"))
    return std::nullopt;
  kit.identity.serial = ++kit.serial;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(device, kit.gpu->queue, *fence, kit.identity,
                                        {.command_buffers = commands});
  if (!context.succeeded(receipt, "submitFenced"))
    return std::nullopt;
  const auto waited = fence->wait(wait_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    // The GPU may still use the resources: do not destroy them.
    std::fprintf(stderr, "%s: validation=BLOCKED: the frame fence did not signal\n",
                 context.test_name);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
  }
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  auto copied = graphics::tryCopyCompletedReadbackBatch(device, *readback, uses);
  if (!context.succeeded(copied, "tryCopyCompletedReadbackBatch") || copied->images().size() != 1)
    return std::nullopt;
  const auto pitch = copied->images()[0].row_pitch_bytes;
  FrameResult result{Image8(static_cast<std::size_t>(target_size) * target_size), *receipt,
                     std::move(*fence)};
  for (std::uint32_t y = 0; y < target_size; ++y) {
    for (std::uint32_t x = 0; x < target_size; ++x) {
      std::memcpy(result.pixels[(static_cast<std::size_t>(y) * target_size) + x].data(),
                  copied->imageDataFor(0).data() + (static_cast<std::size_t>(y) * pitch) +
                      (static_cast<std::size_t>(x) * 4),
                  4);
    }
  }
  return result;
}

inline Rgba8 pixelAt(const Image8 &image, std::uint32_t x, std::uint32_t y) {
  return image[(static_cast<std::size_t>(y) * target_size) + x];
}

// ---- Placing glyphs
// ----------------------------------------------------------------------------------

/// The two glyphs of the test atlases at draw scale `k` (the baseline of both at y = 2 + 28 k, so
/// that the quads start at y = 2): glyph 1 (page 0) at x = 2, glyph 2 (page 1) next to it when it
/// fits (k <= 1). Every quad corner is an integer for k in {0.5, 1, 2}.
inline std::vector<ag::GlyphPlacement> placements(float k,
                                                  const std::array<std::uint8_t, 4> &color) {
  std::vector<ag::GlyphPlacement> result;
  const float baseline = 2.0F + (28.0F * k);
  result.push_back({glyphKey(1), 2.0F, baseline, bake_em * k, color});
  if (k <= 1.0F)
    result.push_back({glyphKey(2), 2.0F + (28.0F * k) + 4.0F, baseline, bake_em * k, color});
  return result;
}

inline std::optional<std::vector<ag::GlyphInstance>>
buildInstances(Context &context, const AtlasResources &atlas, std::span<const ag::GlyphPlacement> p,
               ag::CoverageScalePolicy scale) {
  std::vector<ag::GlyphInstance> out;
  const ag::GlyphQuadOptions options(ag::MissingGlyphPolicy::error, scale, false, {});
  const auto report = ag::buildGlyphInstances(atlas.index, p, options, out);
  if (!context.succeeded(report, "buildGlyphInstances"))
    return std::nullopt;
  return out;
}

} // namespace glyph_kit

#endif // TERREATE_TESTS_GLYPH_RENDER_KIT_HPP
