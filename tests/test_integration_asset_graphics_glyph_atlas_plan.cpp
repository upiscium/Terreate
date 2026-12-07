// #344 part 2: planGlyphAtlasUpload and the checks around it are CPU only. The plan turns a
// GlyphAtlas into the description of ONE array image: the Vulkan format of every legal
// (kind, page format, interpretation, alpha) combination, the view swizzle, the layer-major pixels,
// the shader parameters and the named errors. No Vulkan Instance or device is created. Every
// expected value is written out here from the documented table, not computed with the code under
// test.
#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>

#include "glyph_atlas_fixture.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;
namespace gf = glyph_fixture;

using asset::AlphaMode;
using asset::ColorInterpretation;
using asset::GlyphRasterKind;
using asset::PixelFormat;

const char *test_name = "integration.asset_graphics.glyph_atlas_plan";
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

static_assert(std::is_error_code_enum_v<ag::GlyphAtlasUploadError>);
static_assert(!std::is_default_constructible_v<ag::GlyphAtlasUploadDescription>);
static_assert(!std::is_default_constructible_v<ag::GlyphAtlasUploadConvenienceDescription>);
static_assert(!std::is_copy_constructible_v<ag::GlyphAtlasGpu>);
static_assert(std::is_nothrow_move_constructible_v<ag::GlyphAtlasGpu>);
static_assert(std::is_trivially_copyable_v<ag::GlyphAtlasParams>);

constexpr float kInset = 0.5F;

ag::GlyphAtlasUploadDescription expand() {
  return ag::GlyphAtlasUploadDescription{ag::Rgb8Policy::expand_to_rgba8, kInset};
}

// ---------------------------------------------------------------------------------------------
// The format table

struct Row {
  GlyphRasterKind kind;
  PixelFormat format;
  ColorInterpretation interpretation;
  AlphaMode alpha;
  vk::Format expected;
  bool rgb8;
  bool bgra;
  bool premultiplied;
};

constexpr auto kRows = std::to_array<Row>({
    {GlyphRasterKind::coverage, PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR8Unorm, false, false, false},
    {GlyphRasterKind::sdf, PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR8Unorm, false, false, false},
    {GlyphRasterKind::sdf, PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR32Sfloat, false, false, false},
    {GlyphRasterKind::psdf, PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR8Unorm, false, false, false},
    {GlyphRasterKind::psdf, PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR32Sfloat, false, false, false},
    {GlyphRasterKind::msdf, PixelFormat::rgb8, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR8G8B8A8Unorm, true, false, false},
    {GlyphRasterKind::msdf, PixelFormat::rgba8, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR8G8B8A8Unorm, false, false, false},
    {GlyphRasterKind::msdf, PixelFormat::rgba32f, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR32G32B32A32Sfloat, false, false, false},
    {GlyphRasterKind::mtsdf, PixelFormat::rgba8, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR8G8B8A8Unorm, false, false, false},
    {GlyphRasterKind::mtsdf, PixelFormat::rgba32f, ColorInterpretation::linear, AlphaMode::none,
     vk::Format::eR32G32B32A32Sfloat, false, false, false},
    {GlyphRasterKind::color_bgra, PixelFormat::rgba8, ColorInterpretation::srgb,
     AlphaMode::straight, vk::Format::eR8G8B8A8Srgb, false, true, false},
    {GlyphRasterKind::color_bgra, PixelFormat::rgba8, ColorInterpretation::srgb,
     AlphaMode::premultiplied, vk::Format::eR8G8B8A8Srgb, false, true, true},
    {GlyphRasterKind::color_bgra, PixelFormat::rgba8, ColorInterpretation::linear,
     AlphaMode::straight, vk::Format::eR8G8B8A8Unorm, false, true, false},
    {GlyphRasterKind::color_bgra, PixelFormat::rgba8, ColorInterpretation::linear,
     AlphaMode::premultiplied, vk::Format::eR8G8B8A8Unorm, false, true, true},
});

constexpr std::array<GlyphRasterKind, 6> kKinds{
    GlyphRasterKind::coverage, GlyphRasterKind::sdf,   GlyphRasterKind::psdf,
    GlyphRasterKind::msdf,     GlyphRasterKind::mtsdf, GlyphRasterKind::color_bgra};
constexpr std::array<PixelFormat, 10> kFormats{
    PixelFormat::r8,    PixelFormat::rg8,    PixelFormat::rgb8,   PixelFormat::rgba8,
    PixelFormat::r16,   PixelFormat::rg16,   PixelFormat::rgba16, PixelFormat::r32f,
    PixelFormat::rg32f, PixelFormat::rgba32f};
constexpr std::array<ColorInterpretation, 3> kInterpretations{
    ColorInterpretation::srgb, ColorInterpretation::linear, ColorInterpretation::normal_map};
constexpr std::array<AlphaMode, 3> kAlphas{AlphaMode::none, AlphaMode::straight,
                                           AlphaMode::premultiplied};

std::string describe(const Row &row) {
  return "kind " + std::to_string(static_cast<int>(row.kind)) + " format " +
         std::to_string(static_cast<int>(row.format)) + " interpretation " +
         std::to_string(static_cast<int>(row.interpretation)) + " alpha " +
         std::to_string(static_cast<int>(row.alpha));
}

void formatTable() {
  // The table lists exactly the combinations rasterKindAllows accepts, no more and no fewer.
  std::size_t legal = 0;
  for (const auto kind : kKinds)
    for (const auto format : kFormats)
      for (const auto interpretation : kInterpretations)
        for (const auto alpha : kAlphas)
          if (asset::rasterKindAllows(kind, format, interpretation, alpha))
            ++legal;
  check(legal == kRows.size(), "the table has one row per legal combination of rasterKindAllows");

  for (const auto &row : kRows) {
    const std::string where = describe(row);
    check(asset::rasterKindAllows(row.kind, row.format, row.interpretation, row.alpha),
          where + ": the row is legal");
    const gf::AtlasSpec spec{.kind = row.kind,
                             .format = row.format,
                             .interpretation = row.interpretation,
                             .alpha = row.alpha,
                             .pages = 2,
                             .width = 6,
                             .height = 4};
    const auto atlas = gf::makeAtlas(spec);
    auto plan = ag::planGlyphAtlasUpload(atlas, expand());
    if (!check(bool(plan), where + ": plan"))
      continue;
    check(plan->format == row.expected && plan->upload.format == row.expected &&
              plan->upload.image.format == row.expected,
          where + ": the Vulkan format");
    check(plan->kind == row.kind, where + ": kind");
    check(plan->source_was_rgb8 == row.rgb8, where + ": source_was_rgb8");
    check(plan->params.premultiplied == row.premultiplied, where + ": premultiplied");
    const auto &swizzle = plan->view_swizzle;
    if (row.bgra) {
      check(swizzle.r == vk::ComponentSwizzle::eB && swizzle.g == vk::ComponentSwizzle::eG &&
                swizzle.b == vk::ComponentSwizzle::eR && swizzle.a == vk::ComponentSwizzle::eA,
            where + ": R and B swapped");
    } else {
      check(swizzle.r == vk::ComponentSwizzle::eIdentity &&
                swizzle.g == vk::ComponentSwizzle::eIdentity &&
                swizzle.b == vk::ComponentSwizzle::eIdentity &&
                swizzle.a == vk::ComponentSwizzle::eIdentity,
            where + ": identity swizzle");
    }
    // Distance fields are never sRGB views; only color_bgra can be.
    if (row.kind != GlyphRasterKind::color_bgra)
      check(plan->format != vk::Format::eR8G8B8A8Srgb && plan->format != vk::Format::eR8Srgb,
            where + ": a distance field or coverage is never an sRGB view");
    // One array image, no mips, whatever the kind.
    const auto &image = plan->upload.image;
    check(image.dimensions == vk::ImageType::e2D && image.array_layers == 2 &&
              image.mip_levels == 1 && image.extent.width == 6 && image.extent.height == 4 &&
              image.extent.depth == 1,
          where + ": 2D array image of 2 layers, 1 mip");
    check(plan->upload.mip_generation == ag::MipGeneration::none && !plan->upload.generated,
          where + ": no mip generation");
    check(plan->pixels.array_layers == 2 && plan->pixels.mip_levels == 1,
          where + ": the pixels are 2 layers, 1 mip");
    check(plan->params.page_count == 2 && plan->params.page_w == 6.0F &&
              plan->params.page_h == 4.0F,
          where + ": page size and count");
    check(plan->uv_inset_texels == kInset, where + ": the inset is carried");
    const auto view = ag::glyphAtlasViewDescription(*plan);
    check(view.view_type == vk::ImageViewType::e2DArray && view.format == row.expected &&
              view.subresource_range.baseArrayLayer == 0 &&
              view.subresource_range.layerCount == 2 && view.subresource_range.baseMipLevel == 0 &&
              view.subresource_range.levelCount == 1 &&
              view.subresource_range.aspectMask == vk::ImageAspectFlagBits::eColor,
          where + ": the view covers every layer");
    check(view.components.r == swizzle.r && view.components.b == swizzle.b,
          where + ": the view carries the swizzle");
  }
}

// ---------------------------------------------------------------------------------------------
// The pixels

// The bytes the layer-major image must hold for `pages` pages of `format`, tightly packed.
std::vector<std::byte> expectedPixels(const gf::AtlasSpec &spec, PixelFormat format) {
  std::vector<std::byte> out;
  for (std::uint32_t page = 0; page < spec.pages; ++page) {
    for (std::uint32_t y = 0; y < spec.height; ++y) {
      for (std::uint32_t x = 0; x < spec.width; ++x) {
        const auto source = gf::texelBytes(spec.format, {page, y, x, 0});
        if (format == spec.format) {
          out.insert(out.end(), source.begin(), source.end());
        } else {
          // rgb8 -> rgba8: R, G, B kept, A = 255
          out.insert(out.end(), source.begin(), source.end());
          out.push_back(std::byte{255});
        }
      }
    }
  }
  return out;
}

void layerMajorConcatenation() {
  // Padded pitch input: three pages of r8 with 3 bytes of padding per row.
  const gf::AtlasSpec spec{.kind = GlyphRasterKind::coverage,
                           .format = PixelFormat::r8,
                           .pages = 3,
                           .width = 5,
                           .height = 4,
                           .pad = 3};
  const auto atlas = gf::makeAtlas(spec);
  const auto plan = terreate::unwrap(ag::planGlyphAtlasUpload(atlas, expand()));
  check(plan.pixels.data == expectedPixels(spec, PixelFormat::r8),
        "r8: the pages are concatenated layer-major, tightly packed, byte exact");
  check(plan.pixels.data.size() == std::size_t{3} * 5 * 4, "r8: no padding is carried over");
  check(plan.upload.subresources.size() == 3, "r8: one copy region per page");
  for (std::uint32_t page = 0; page < 3 && page < plan.upload.subresources.size(); ++page) {
    const auto &entry = plan.upload.subresources[page];
    check(entry.layer == page && entry.mip == 0 && entry.data_offset == std::size_t{page} * 20 &&
              entry.row_pitch == 5 && entry.byte_count == 20 &&
              entry.region.imageSubresource.baseArrayLayer == page &&
              entry.region.imageSubresource.layerCount == 1 && entry.region.bufferRowLength == 5 &&
              entry.region.imageExtent.width == 5 && entry.region.imageExtent.height == 4,
          "r8: the copy region of page " + std::to_string(page));
  }
  check(asset::validate(plan.pixels).has_value(), "r8: the plan's pixels are a valid image");

  // Float pages, padded: the float bytes are copied untouched.
  const gf::AtlasSpec floats{.kind = GlyphRasterKind::sdf,
                             .format = PixelFormat::r32f,
                             .pages = 2,
                             .width = 4,
                             .height = 5,
                             .pad = 8};
  const auto float_plan =
      terreate::unwrap(ag::planGlyphAtlasUpload(gf::makeAtlas(floats), expand()));
  check(float_plan.pixels.data == expectedPixels(floats, PixelFormat::r32f),
        "r32f: layer-major and byte exact");

  // One page is still an array of one layer.
  const gf::AtlasSpec one{.pages = 1};
  const auto single = terreate::unwrap(ag::planGlyphAtlasUpload(gf::makeAtlas(one), expand()));
  check(single.upload.image.array_layers == 1 && single.params.page_count == 1 &&
            ag::glyphAtlasViewDescription(single).view_type == vk::ImageViewType::e2DArray &&
            ag::glyphAtlasViewDescription(single).subresource_range.layerCount == 1,
        "one page is an array image of one layer with an e2DArray view");
}

void rgb8Policy() {
  const gf::AtlasSpec spec{.kind = GlyphRasterKind::msdf,
                           .format = PixelFormat::rgb8,
                           .pages = 2,
                           .width = 6,
                           .height = 4,
                           .pad = 2};
  const auto atlas = gf::makeAtlas(spec);
  const auto plan = terreate::unwrap(ag::planGlyphAtlasUpload(atlas, expand()));
  check(plan.source_was_rgb8 && plan.format == vk::Format::eR8G8B8A8Unorm &&
            plan.pixels.format == PixelFormat::rgba8 &&
            plan.pixels.interpretation == ColorInterpretation::linear &&
            plan.pixels.alpha == AlphaMode::none,
        "rgb8 expands to linear rgba8 and is recorded");
  check(plan.pixels.data == expectedPixels(spec, PixelFormat::rgba8),
        "rgb8 expansion: R, G, B kept, A = 255, per page, layer-major, byte exact");
  check(plan.upload.subresources.size() == 2 && plan.upload.subresources[1].data_offset == 96 &&
            plan.upload.subresources[1].row_pitch == 24 && plan.upload.image.array_layers == 2,
        "rgb8 expansion: the copy regions describe the expanded pages");
  check(asset::validate(plan.pixels).has_value(), "rgb8 expansion: the pixels are a valid image");

  const ag::GlyphAtlasUploadDescription reject{ag::Rgb8Policy::reject, kInset};
  check(hasError(ag::planGlyphAtlasUpload(atlas, reject),
                 ag::GlyphAtlasUploadError::unsupported_format),
        "rgb8 with Rgb8Policy::reject is unsupported_format");
  // The policy is not used for other formats.
  const auto rgba = gf::makeAtlas({.kind = GlyphRasterKind::msdf, .format = PixelFormat::rgba8});
  const auto kept = ag::planGlyphAtlasUpload(rgba, reject);
  check(kept && !kept->source_was_rgb8, "reject does not matter for rgba8 pages");
}

void colorAtlas() {
  // The bytes stay as they are (B, G, R, A in memory order): the swizzle is in the view only.
  const gf::AtlasSpec spec{.kind = GlyphRasterKind::color_bgra,
                           .format = PixelFormat::rgba8,
                           .interpretation = ColorInterpretation::srgb,
                           .alpha = AlphaMode::premultiplied,
                           .pages = 2,
                           .width = 4,
                           .height = 4};
  const auto plan = terreate::unwrap(ag::planGlyphAtlasUpload(gf::makeAtlas(spec), expand()));
  check(plan.pixels.data == expectedPixels(spec, PixelFormat::rgba8),
        "color_bgra: the bytes are uploaded unchanged");
  check(plan.params.premultiplied && plan.params.px_range == 0.0F && !plan.params.signed_field,
        "color_bgra: premultiplied, no distance field");
}

// ---------------------------------------------------------------------------------------------
// The parameters

void parameters() {
  const auto sdf =
      terreate::unwrap(ag::planGlyphAtlasUpload(gf::makeAtlas({.kind = GlyphRasterKind::sdf,
                                                               .format = PixelFormat::r8,
                                                               .pages = 3,
                                                               .width = 10,
                                                               .height = 8}),
                                                expand()));
  check(sdf.params.px_range == 8.0F, "px_range is 2 * range_px (range_px 4)");
  check(sdf.params.edge_value == 0.5F && sdf.params.bake_em == 32.0F, "edge_value and bake_em");
  check(sdf.params.page_w == 10.0F && sdf.params.page_h == 8.0F && sdf.params.page_count == 3,
        "page size and count");
  check(sdf.params.signed_field && !sdf.params.premultiplied, "signed, not premultiplied");

  // Other field values are carried exactly.
  auto atlas = gf::makeAtlas({.kind = GlyphRasterKind::msdf, .format = PixelFormat::rgba8});
  atlas.df = asset::DistanceFieldInfo{
      .range_px = 2.5F, .em_pixels = 48.0F, .is_signed = true, .edge_value = 0.25F, .pad_px = 1};
  const auto field = terreate::unwrap(ag::planGlyphAtlasUpload(atlas, expand()));
  check(field.params.px_range == 5.0F && field.params.edge_value == 0.25F &&
            field.params.bake_em == 48.0F,
        "another field: px_range 5, edge 0.25, bake_em 48");

  // Coverage: the raster em of the entries (16 px), 0 when they differ or there are none.
  auto coverage = gf::makeAtlas({.pages = 2});
  const auto sized = terreate::unwrap(ag::planGlyphAtlasUpload(coverage, expand()));
  check(sized.params.bake_em == 16.0F && sized.params.px_range == 0.0F &&
            sized.params.edge_value == 0.0F && !sized.params.signed_field,
        "coverage: bake_em is the raster em, no field values");
  coverage.entries[1].raster.em_q6 = 1536;
  const auto mixed = terreate::unwrap(ag::planGlyphAtlasUpload(coverage, expand()));
  check(mixed.params.bake_em == 0.0F, "coverage with two sizes: bake_em is 0");
  coverage.entries.clear();
  const auto none = terreate::unwrap(ag::planGlyphAtlasUpload(coverage, expand()));
  check(none.params.bake_em == 0.0F, "coverage without entries: bake_em is 0");
}

// ---------------------------------------------------------------------------------------------
// Errors

void errors() {
  // No pixels: a pack plan.
  auto plan_only = gf::makeAtlas({.pages = 2});
  plan_only.pages.clear();
  check(
      hasError(ag::planGlyphAtlasUpload(plan_only, expand()), ag::GlyphAtlasUploadError::no_pixels),
      "an atlas without pages is no_pixels");

  // Unsigned distance fields (every distance-field kind).
  for (const auto kind : {GlyphRasterKind::sdf, GlyphRasterKind::psdf, GlyphRasterKind::msdf,
                          GlyphRasterKind::mtsdf}) {
    const auto format = kind == GlyphRasterKind::msdf || kind == GlyphRasterKind::mtsdf
                            ? PixelFormat::rgba8
                            : PixelFormat::r8;
    auto atlas = gf::makeAtlas({.kind = kind, .format = format});
    if (!check(atlas.df.has_value(), "a distance field atlas has df"))
      continue;
    atlas.df->is_signed = false;
    check(hasError(ag::planGlyphAtlasUpload(atlas, expand()),
                   ag::GlyphAtlasUploadError::unsupported_distance_field),
          "an unsigned field is unsupported_distance_field (kind " +
              std::to_string(static_cast<int>(kind)) + ")");
  }

  // An invalid atlas keeps its own error.
  auto broken = gf::makeAtlas({.pages = 1});
  broken.entries[0].page = 7;
  const auto invalid = ag::planGlyphAtlasUpload(broken, expand());
  check(!invalid && invalid.error().code() == make_error_code(asset::FontError::invalid_atlas_page),
        "an invalid atlas is returned as its asset::FontError");

  // The inset.
  const auto atlas = gf::makeAtlas({.pages = 1, .width = 6, .height = 6}); // content 4 x 4
  const auto with_inset = [&](float inset) {
    return ag::planGlyphAtlasUpload(
        atlas, ag::GlyphAtlasUploadDescription{ag::Rgb8Policy::expand_to_rgba8, inset});
  };
  check(bool(with_inset(0.0F)) && bool(with_inset(0.5F)) && bool(with_inset(1.5F)),
        "an inset of 0, 0.5 and 1.5 (below half the content) is accepted");
  for (const float bad :
       {-0.5F, 2.0F, 2.5F, std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()})
    check(hasError(with_inset(bad), ag::GlyphAtlasUploadError::invalid_description),
          "an inset of " + std::to_string(bad) + " is invalid_description");
  check(with_inset(0.0F)->uv_inset_texels == 0.0F && with_inset(1.5F)->uv_inset_texels == 1.5F,
        "the inset is carried to the plan");

  // The other choices.
  auto description = expand();
  // Forging an undefined value is the point (the same precedent as the image plan test).
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  description.rgb8 = static_cast<ag::Rgb8Policy>(7);
  check(hasError(ag::planGlyphAtlasUpload(atlas, description),
                 ag::GlyphAtlasUploadError::invalid_description),
        "an undefined Rgb8Policy is invalid_description");
  description = expand();
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  description.layout_transition = static_cast<ag::LayoutTransition>(9);
  check(hasError(ag::planGlyphAtlasUpload(atlas, description),
                 ag::GlyphAtlasUploadError::invalid_description),
        "an undefined LayoutTransition is invalid_description");
  description = expand();
  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = {};
  check(hasError(ag::planGlyphAtlasUpload(atlas, description),
                 ag::GlyphAtlasUploadError::invalid_description),
        "a transition without consumer stages is invalid_description");
  description.layout_transition = ag::LayoutTransition::none;
  check(bool(ag::planGlyphAtlasUpload(atlas, description)),
        "empty consumer stages are ignored without a transition");

  // Category and messages.
  check(std::string(ag::glyph_atlas_upload_error_category().name()) ==
            "terreate.integration.asset_graphics.glyph_atlas_upload",
        "the category name");
  for (int value = 1; value <= static_cast<int>(ag::GlyphAtlasUploadError::wait_timeout); ++value) {
    const auto message = ag::glyph_atlas_upload_error_category().message(value);
    check(!message.empty() && message.find("unknown") == std::string::npos,
          "every value has a message (" + std::to_string(value) + ")");
  }
  check(static_cast<int>(ag::GlyphAtlasUploadError::no_pixels) == 1, "values start at 1");
}

// ---------------------------------------------------------------------------------------------
// The plan's choices

void transitionAndUsage() {
  const auto atlas = gf::makeAtlas({.pages = 2});
  auto description = expand();
  const auto none = terreate::unwrap(ag::planGlyphAtlasUpload(atlas, description));
  check(none.upload.layout_transition == ag::LayoutTransition::none &&
            none.upload.transition_barriers.empty() &&
            none.finalLayout() == vk::ImageLayout::eTransferDstOptimal &&
            none.upload.copy_layout == vk::ImageLayout::eTransferDstOptimal,
        "the default states no transition");
  check((none.upload.image.usage &
         (vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled)) ==
            (vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled),
        "transfer destination and sampled usage are always set");

  description.layout_transition = ag::LayoutTransition::shader_read_only;
  description.consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;
  description.extra_usage = vk::ImageUsageFlagBits::eTransferSrc;
  const auto moved = terreate::unwrap(ag::planGlyphAtlasUpload(atlas, description));
  check(moved.upload.transition_barriers.size() == 1 &&
            moved.finalLayout() == vk::ImageLayout::eShaderReadOnlyOptimal &&
            moved.upload.transition_barriers.front().dst_stage ==
                vk::PipelineStageFlagBits2::eFragmentShader &&
            moved.upload.transition_barriers.front().subresource_range.layerCount == 2 &&
            moved.upload.transition_barriers.front().subresource_range.levelCount == 1,
        "shader_read_only states one barrier over every layer");
  check((moved.upload.image.usage & vk::ImageUsageFlagBits::eTransferSrc) ==
            vk::ImageUsageFlagBits::eTransferSrc,
        "the extra usage is added");

  // The convenience description is the same description with a transition by default.
  const ag::GlyphAtlasUploadConvenienceDescription convenience{ag::Rgb8Policy::expand_to_rgba8,
                                                               0.25F};
  check(convenience.layout_transition == ag::LayoutTransition::shader_read_only &&
            convenience.consumer_stages == vk::PipelineStageFlagBits2::eFragmentShader,
        "the convenience description leaves the image shader readable by default");
  const auto converted = ag::toGlyphAtlasUploadDescription(convenience);
  check(converted.rgb8 == ag::Rgb8Policy::expand_to_rgba8 && converted.uv_inset_texels == 0.25F &&
            converted.layout_transition == ag::LayoutTransition::shader_read_only &&
            converted.consumer_stages == vk::PipelineStageFlagBits2::eFragmentShader,
        "toGlyphAtlasUploadDescription copies every field");
  const auto explicit_none = ag::GlyphAtlasUploadDescription{ag::Rgb8Policy::reject, 0.0F};
  check(explicit_none.layout_transition == ag::LayoutTransition::none,
        "the explicit description states no transition by default");
}

void samplerDescription() {
  const auto plan = terreate::unwrap(ag::planGlyphAtlasUpload(gf::makeAtlas({}), expand()));
  const auto sampler = ag::glyphAtlasSamplerDescription(plan);
  check(sampler.mag_filter == vk::Filter::eLinear && sampler.min_filter == vk::Filter::eLinear &&
            sampler.mipmap_mode == vk::SamplerMipmapMode::eNearest &&
            sampler.address_mode_u == vk::SamplerAddressMode::eClampToEdge &&
            sampler.address_mode_v == vk::SamplerAddressMode::eClampToEdge &&
            sampler.address_mode_w == vk::SamplerAddressMode::eClampToEdge &&
            !sampler.anisotropy_enable && !sampler.compare_enable &&
            !sampler.unnormalized_coordinates && sampler.min_lod == 0.0F && sampler.max_lod == 0.0F,
        "the baseline sampler: linear, clamp to edge, one level, no anisotropy, no compare");
}

// ---------------------------------------------------------------------------------------------
// Device support (synthetic properties)

graphics::FormatProperties properties(vk::Format format, vk::FormatFeatureFlags2 optimal) {
  graphics::FormatProperties result;
  result.format = format;
  result.optimal_tiling = optimal;
  return result;
}

void supportChecks() {
  constexpr auto sampled = vk::FormatFeatureFlagBits2::eSampledImage;
  constexpr auto transfer = vk::FormatFeatureFlagBits2::eTransferDst;
  constexpr auto linear = vk::FormatFeatureFlagBits2::eSampledImageFilterLinear;
  for (const auto &row : kRows) {
    const auto plan = terreate::unwrap(
        ag::planGlyphAtlasUpload(gf::makeAtlas({.kind = row.kind,
                                                .format = row.format,
                                                .interpretation = row.interpretation,
                                                .alpha = row.alpha}),
                                 expand()));
    const bool is_float =
        row.expected == vk::Format::eR32Sfloat || row.expected == vk::Format::eR32G32B32A32Sfloat;
    for (unsigned mask = 0; mask < 8; ++mask) {
      vk::FormatFeatureFlags2 features{};
      if ((mask & 1U) != 0)
        features |= sampled;
      if ((mask & 2U) != 0)
        features |= transfer;
      if ((mask & 4U) != 0)
        features |= linear;
      const auto result = ag::checkGlyphAtlasSupport(plan, properties(row.expected, features));
      const std::string where = describe(row) + " features " + std::to_string(mask);
      if ((mask & 3U) != 3U) {
        check(hasError(result, ag::GlyphAtlasUploadError::device_format_unsupported),
              where + ": sampled and transfer destination are required");
      } else if (is_float && (mask & 4U) == 0) {
        check(hasError(result, ag::GlyphAtlasUploadError::linear_filter_unsupported),
              where + ": a float format needs the linear filter");
      } else {
        check(bool(result), where + ": supported");
      }
    }
    // Only linear tiling features do not help an optimally tiled image.
    graphics::FormatProperties linear_only;
    linear_only.format = row.expected;
    linear_only.linear_tiling = sampled | transfer | linear;
    check(hasError(ag::checkGlyphAtlasSupport(plan, linear_only),
                   ag::GlyphAtlasUploadError::device_format_unsupported),
          describe(row) + ": linear tiling features are not enough");
    // Properties of another format.
    const auto other =
        row.expected == vk::Format::eR8Unorm ? vk::Format::eR32Sfloat : vk::Format::eR8Unorm;
    check(hasError(ag::checkGlyphAtlasSupport(plan, properties(other, sampled | transfer | linear)),
                   ag::GlyphAtlasUploadError::plan_mismatch),
          describe(row) + ": properties of another format are plan_mismatch");
  }
}

void limitChecks() {
  const auto plan = terreate::unwrap(
      ag::planGlyphAtlasUpload(gf::makeAtlas({.pages = 4, .width = 16, .height = 12}), expand()));
  vk::PhysicalDeviceLimits limits;
  limits.maxImageDimension2D = 16;
  limits.maxImageArrayLayers = 4;
  check(bool(ag::checkGlyphAtlasLimits(plan, limits)), "exactly at the limits is accepted");
  limits.maxImageArrayLayers = 3;
  check(hasError(ag::checkGlyphAtlasLimits(plan, limits),
                 ag::GlyphAtlasUploadError::array_layers_exceeded),
        "four pages above maxImageArrayLayers 3");
  limits.maxImageArrayLayers = 4;
  limits.maxImageDimension2D = 15;
  check(hasError(ag::checkGlyphAtlasLimits(plan, limits),
                 ag::GlyphAtlasUploadError::image_dimension_exceeded),
        "a page of 16 above maxImageDimension2D 15");
  limits.maxImageDimension2D = 100;
  limits.maxImageArrayLayers = 1;
  check(hasError(ag::checkGlyphAtlasLimits(plan, limits),
                 ag::GlyphAtlasUploadError::array_layers_exceeded),
        "the layer limit is checked when the dimension fits");
  limits.maxImageDimension2D = 1;
  check(hasError(ag::checkGlyphAtlasLimits(plan, limits),
                 ag::GlyphAtlasUploadError::image_dimension_exceeded),
        "the dimension is checked before the layers");
}

} // namespace

int main() {
  formatTable();
  layerMajorConcatenation();
  rgb8Policy();
  colorAtlas();
  parameters();
  errors();
  transitionAndUsage();
  samplerDescription();
  supportChecks();
  limitChecks();
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("integration.asset_graphics.glyph_atlas_plan: glyph_atlas_plan=PASS");
  return EXIT_SUCCESS;
}
