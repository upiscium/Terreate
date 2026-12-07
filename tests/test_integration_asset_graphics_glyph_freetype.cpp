// #344 part 1: the end-to-end CPU consistency of the glyph quads with the FreeType Adapter. The
// fixture glyph A is rasterized by FontRasterizer (coverage) and generated as a field
// (generateGlyphField), both packed by asset::packAtlas, indexed by GlyphIndex and placed by
// buildGlyphInstances. At draw scale 1 the quad must cover exactly the pixel box of the bitmap:
// position == pen + bearings, size == the bitmap extent, and the uv rectangle of the page must hold
// exactly the bitmap's pixels. CPU only: no Vulkan device, no file system (the fixture font is
// built in memory).
#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/asset/glyph_field.hpp>
#include <terreate/asset/glyph_pack.hpp>
#include <terreate/integration/asset_graphics/glyph_index.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "font_fixture_builder.hpp"

namespace {
namespace asset = terreate::asset;
namespace ft = terreate::adapter::asset_freetype;
namespace ag = terreate::integration::asset_graphics;
namespace fx = terreate::tests::fontfixture;

const char *test_name = "integration.asset_graphics.glyph_freetype";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

constexpr float kEm = 16.0F;
constexpr float kPenX = 100.25F;
constexpr float kPenY = 50.0F;

// Packs one bitmap, indexes it and builds the quad of `glyph` at the pen position and `kEm`.
struct Built {
  asset::GlyphAtlas atlas;
  ag::GlyphInstance instance;
  bool ok = false;
};

Built build(const asset::GlyphBitmap &bitmap, const asset::RasterKey &raster,
            const std::string &name) {
  Built built;
  const std::vector<asset::GlyphBitmap> bitmaps{bitmap};
  const std::vector<asset::RasterKey> rasters{raster};
  const asset::AtlasPackPolicy policy{
      .padding_px = 1, .allow_rotate = false, .page_extent = {64, 64}, .max_pages = 2};
  const asset::PackOptions options{policy,
                                   asset::defaultAtlasLimits(),
                                   asset::PackAlgorithm::shelf,
                                   asset::PadFill::replicate_edge,
                                   bitmap.kind,
                                   bitmap.df};
  auto atlas = asset::packAtlas(bitmaps, rasters, options);
  if (!check(atlas.has_value(), name + ": the bitmap packs"))
    return built;
  built.atlas = std::move(*atlas);
  const auto index = ag::GlyphIndex::build(built.atlas, 0.0F);
  if (!check(index.has_value(), name + ": the atlas is indexed"))
    return built;
  const std::vector<ag::GlyphPlacement> placements{[&] {
    ag::GlyphPlacement placement;
    placement.glyph = bitmap.key;
    placement.x = kPenX;
    placement.y = kPenY;
    placement.em_pixels = kEm;
    return placement;
  }()};
  const std::array<asset::GlyphKey, 0> none{};
  const ag::GlyphQuadOptions quad_options{ag::MissingGlyphPolicy::error,
                                          ag::CoverageScalePolicy::exact, false, none};
  std::vector<ag::GlyphInstance> out;
  const auto report = ag::buildGlyphInstances(*index, placements, quad_options, out);
  if (!check(report.has_value() && out.size() == 1, name + ": one instance is built"))
    return built;
  built.instance = out.front();
  built.ok = true;
  return built;
}

// The quad covers exactly the bitmap's box: pen + bearings, and its extent.
void checkBox(const Built &built, const asset::GlyphBitmap &bitmap, const std::string &name) {
  check(built.instance.position[0] == kPenX + static_cast<float>(bitmap.bearing_x_px) &&
            built.instance.position[1] == kPenY + static_cast<float>(bitmap.bearing_y_px),
        name + ": the quad starts at pen + bearings");
  check(built.instance.size[0] == static_cast<float>(bitmap.image.extent.width) &&
            built.instance.size[1] == static_cast<float>(bitmap.image.extent.height),
        name + ": the quad is the bitmap extent");
}

// The page region named by the instance uv holds exactly the bitmap's pixels (row by row).
void checkPixels(const Built &built, const asset::GlyphBitmap &bitmap, const std::string &name) {
  if (built.atlas.pages.empty())
    return;
  const asset::ImageData &page = built.atlas.pages.front();
  const double width = static_cast<double>(built.atlas.page_extent.width);
  const double height = static_cast<double>(built.atlas.page_extent.height);
  const auto left = static_cast<std::size_t>(static_cast<double>(built.instance.uv[0]) * width);
  const auto top = static_cast<std::size_t>(static_cast<double>(built.instance.uv[1]) * height);
  const auto right = static_cast<std::size_t>(static_cast<double>(built.instance.uv[2]) * width);
  const auto bottom = static_cast<std::size_t>(static_cast<double>(built.instance.uv[3]) * height);
  check(right - left == bitmap.image.extent.width && bottom - top == bitmap.image.extent.height,
        name + ": the uv rectangle has the bitmap's size in texels");
  const std::size_t pixel = asset::byteSize(bitmap.image.format);
  bool same =
      right - left == bitmap.image.extent.width && bottom - top == bitmap.image.extent.height;
  for (std::size_t row = 0; same && row < bitmap.image.extent.height; ++row) {
    const std::byte *source = bitmap.image.data.data() + bitmap.image.subresources[0].offset +
                              row * bitmap.image.subresources[0].row_pitch;
    const std::byte *target = page.data.data() + page.subresources[0].offset +
                              (top + row) * page.subresources[0].row_pitch + left * pixel;
    same = std::memcmp(source, target, bitmap.image.extent.width * pixel) == 0;
  }
  check(same, name + ": the uv rectangle holds the bitmap's pixels");
}

} // namespace

int main() {
  const fx::Bytes font = fx::build();
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity("fixture.ttf");
  source.bytes = fx::view(font);
  ft::FontOpenOptions open_options;
  open_options.id = asset::FontId{7};
  auto opened = ft::FontRasterizer::open(source, open_options);
  if (!opened.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: the fixture does not open\n", test_name);
    return EXIT_FAILURE;
  }
  asset::FontScale scale;
  scale.em_pixels = kEm;
  const ft::RasterizeOptions raster_options{scale, ft::HintingMode::none,
                                            ft::defaultRasterLimits()};
  const asset::GlyphId glyph{fx::glyph_a};
  const auto raster = opened->rasterize(glyph, raster_options);
  if (!raster.has_value() || !raster->has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: A does not rasterize\n", test_name);
    return EXIT_FAILURE;
  }
  const asset::GlyphBitmap &coverage = **raster;
  const auto coverage_key = asset::makeRasterKey(coverage.key, coverage.kind, kEm);
  if (!coverage_key.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: no raster key\n", test_name);
    return EXIT_FAILURE;
  }

  // Coverage: the quad is the bitmap's box, placed by the bearings of the FreeType adapter.
  const Built covered = build(coverage, *coverage_key, "coverage A");
  if (covered.ok) {
    checkBox(covered, coverage, "coverage A");
    checkPixels(covered, coverage, "coverage A");
    // A is a pixel-aligned rectangle of 8 x 12 pixels: the box is exactly its ink.
    check(coverage.image.extent.width == 8 && coverage.image.extent.height == 12,
          "coverage A: the fixture glyph is 8 x 12 px at 16 px per em");
  }

  // Field: the bitmap is the coverage box grown by pad_px on every side; the quad covers the
  // padded bitmap, so it starts pad_px before and above the coverage box.
  const auto outline = opened->outline(glyph, ft::OutlineOptions(asset::defaultOutlineLimits()));
  if (!outline.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: A has no outline\n", test_name);
    return EXIT_FAILURE;
  }
  constexpr std::uint32_t pad = 2;
  const asset::FieldRequest request{.outline = &*outline,
                                    .units = opened->face().units,
                                    .key = coverage.key,
                                    .kind = asset::GlyphRasterKind::sdf,
                                    .em_pixels = kEm,
                                    .range_px = 4.0F,
                                    .pad_px = pad,
                                    .edge_value = 0.5F,
                                    .is_signed = true,
                                    .format = asset::PixelFormat::r32f,
                                    .flatten_tolerance_px = 0.005F,
                                    .contour_direction =
                                        asset::ContourDirection::outer_area_positive,
                                    .overlap_policy = asset::OverlapPolicy::reject,
                                    .limits = asset::defaultFieldLimits(),
                                    .backend_options = {}};
  const auto field = asset::generateGlyphField(request);
  if (!field.has_value() || !field->bitmap.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: A has no field\n", test_name);
    return EXIT_FAILURE;
  }
  const asset::GlyphBitmap &sdf = *field->bitmap;
  const auto field_key = asset::makeRasterKey(sdf.key, sdf.kind, kEm);
  if (!field_key.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: no field raster key\n", test_name);
    return EXIT_FAILURE;
  }
  const Built generated = build(sdf, *field_key, "field A");
  if (generated.ok) {
    checkBox(generated, sdf, "field A");
    checkPixels(generated, sdf, "field A");
    check(generated.instance.position[0] ==
                  kPenX + static_cast<float>(coverage.bearing_x_px) - static_cast<float>(pad) &&
              generated.instance.position[1] ==
                  kPenY + static_cast<float>(coverage.bearing_y_px) - static_cast<float>(pad) &&
              generated.instance.size[0] ==
                  static_cast<float>(coverage.image.extent.width + (2 * pad)) &&
              generated.instance.size[1] ==
                  static_cast<float>(coverage.image.extent.height + (2 * pad)),
          "field A: the quad is the coverage box grown by pad_px on every side");
  }

  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph_freetype=PASS\n", test_name);
  return EXIT_SUCCESS;
}
