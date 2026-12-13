// #344 part 3: the FreeType fixture glyph A through the whole glyph path on a GPU: rasterized
// coverage (FontRasterizer) and a generated signed distance field (generateGlyphField), packed by
// asset::packAtlas, uploaded (part 2), indexed, placed by buildGlyphInstances, drawn with the
// baseline shaders and recordGlyphDraw into a 64 x 64 target, read back and compared with the CPU
// reference of tests/glyph_render_kit.hpp. The coverage glyph is drawn 1:1 (exact), the field at
// k = 1 and k = 2 (the same provisional tolerances as integration.asset_graphics.glyph_render,
// #539 for real hardware). A is a pixel aligned rectangle of 8 x 12 pixels at 16 px per em: its
// interior is opaque with exactly the instance colour and the pixel (0, 0) stays clear.
#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/asset/glyph_field.hpp>
#include <terreate/asset/glyph_pack.hpp>

#include "font_fixture_builder.hpp"
#include "glyph_render_kit.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace gk = glyph_kit;
namespace asset = terreate::asset;
namespace ft = terreate::adapter::asset_freetype;
namespace ag = terreate::integration::asset_graphics;
namespace fx = terreate::tests::fontfixture;

const char *test_name = "integration.asset_graphics.glyph_render_freetype";
gk::Context context{test_name, 0};

constexpr float kEm = 16.0F;
constexpr std::uint32_t kPad = 2;
constexpr float kPenX = 20.0F;
constexpr float kPenY = 40.0F;
constexpr std::array<std::uint8_t, 4> kColor{255, 160, 32, 255};

// What the fixture gives: the packed atlases and the glyph's coverage box.
struct Fixture {
  asset::GlyphAtlas coverage;
  asset::GlyphAtlas field;
  asset::GlyphKey key;
  std::int32_t bearing_x = 0;
  std::int32_t bearing_y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

std::optional<asset::GlyphAtlas> pack(const asset::GlyphBitmap &bitmap,
                                      const asset::RasterKey &key) {
  const std::vector<asset::GlyphBitmap> bitmaps{bitmap};
  const std::vector<asset::RasterKey> keys{key};
  const asset::AtlasPackPolicy policy{
      .padding_px = 1, .allow_rotate = false, .page_extent = {64, 64}, .max_pages = 2};
  const asset::PackOptions options{policy,
                                   asset::defaultAtlasLimits(),
                                   asset::PackAlgorithm::shelf,
                                   asset::PadFill::replicate_edge,
                                   bitmap.kind,
                                   bitmap.df};
  auto atlas = asset::packAtlas(bitmaps, keys, options);
  if (!atlas.has_value())
    return std::nullopt;
  return std::move(*atlas);
}

std::optional<Fixture> makeFixture() {
  const fx::Bytes font = fx::build();
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity("fixture.ttf");
  source.bytes = fx::view(font);
  ft::FontOpenOptions open_options;
  open_options.id = asset::FontId{7};
  auto opened = ft::FontRasterizer::open(source, open_options);
  if (!opened.has_value())
    return std::nullopt;
  asset::FontScale scale;
  scale.em_pixels = kEm;
  const ft::RasterizeOptions raster_options{scale, ft::HintingMode::none,
                                            ft::defaultRasterLimits()};
  const asset::GlyphId glyph{fx::glyph_a};
  const auto raster = opened->rasterize(glyph, raster_options);
  if (!raster.has_value() || !raster->has_value())
    return std::nullopt;
  const asset::GlyphBitmap &coverage = **raster;
  const auto coverage_key = asset::makeRasterKey(coverage.key, coverage.kind, kEm);
  const auto outline = opened->outline(glyph, ft::OutlineOptions(asset::defaultOutlineLimits()));
  if (!coverage_key.has_value() || !outline.has_value())
    return std::nullopt;
  const asset::FieldRequest request{.outline = &*outline,
                                    .units = opened->face().units,
                                    .key = coverage.key,
                                    .kind = asset::GlyphRasterKind::sdf,
                                    .em_pixels = kEm,
                                    .range_px = 4.0F,
                                    .pad_px = kPad,
                                    .edge_value = 0.5F,
                                    .is_signed = true,
                                    .format = asset::PixelFormat::r8,
                                    .flatten_tolerance_px = 0.005F,
                                    .contour_direction =
                                        asset::ContourDirection::outer_area_positive,
                                    .overlap_policy = asset::OverlapPolicy::reject,
                                    .limits = asset::defaultFieldLimits(),
                                    .backend_options = {}};
  const auto field = asset::generateGlyphField(request);
  if (!field.has_value() || !field->bitmap.has_value())
    return std::nullopt;
  const auto field_key = asset::makeRasterKey(field->bitmap->key, field->bitmap->kind, kEm);
  if (!field_key.has_value())
    return std::nullopt;
  auto covered = pack(coverage, *coverage_key);
  auto fielded = pack(*field->bitmap, *field_key);
  if (!covered || !fielded)
    return std::nullopt;
  Fixture fixture;
  fixture.coverage = std::move(*covered);
  fixture.field = std::move(*fielded);
  fixture.key = coverage.key;
  fixture.bearing_x = coverage.bearing_x_px;
  fixture.bearing_y = coverage.bearing_y_px;
  fixture.width = coverage.image.extent.width;
  fixture.height = coverage.image.extent.height;
  return fixture;
}

bool near(const gk::Rgba8 &a, const gk::Rgba8 &b, int tolerance) {
  for (std::size_t c = 0; c < 4; ++c) {
    if (std::abs(static_cast<int>(a[c]) - static_cast<int>(b[c])) > tolerance)
      return false;
  }
  return true;
}

// Draws glyph A of `atlas` at the pen, scale `k` of the bake size, compares and checks the
// interior.
struct DrawCase {
  const char *name;
  float k;
  float max_tolerance;
};

std::optional<gk::Image8> drawGlyph(gk::Kit &kit, const std::string &device, const Fixture &fixture,
                                    const asset::GlyphAtlas &atlas, const DrawCase &draw) {
  auto resources = gk::makeResources(kit, atlas);
  if (!resources)
    return std::nullopt;
  ag::GlyphPlacement placement;
  placement.glyph = fixture.key;
  placement.x = kPenX;
  placement.y = kPenY;
  placement.em_pixels = kEm * draw.k;
  placement.color = kColor;
  const std::array<ag::GlyphPlacement, 1> placed{placement};
  auto instances = gk::buildInstances(context, *resources, placed, ag::CoverageScalePolicy::exact);
  if (!instances)
    return std::nullopt;
  gk::FrameDescription frame;
  frame.draws.push_back({resources.get(), *instances, nullptr, 0, {}});
  const auto result = gk::renderFrame(kit, frame);
  if (!result)
    return std::nullopt;
  gk::Image8 reference = gk::filled({0, 0, 0, 0});
  gk::drawReference(reference, resources->reference, *instances);
  const auto difference = gk::compare(result->pixels, reference);
  std::printf("%s: measure device=%s case=%s max=%.3f/255 mean=%.4f/255 worst=(%u,%u)\n", test_name,
              device.c_str(), draw.name, static_cast<double>(difference.max_abs),
              static_cast<double>(difference.mean_abs), difference.worst_x, difference.worst_y);
  context.check(difference.max_abs <= draw.max_tolerance && difference.mean_abs <= 0.25F,
                device + ": " + draw.name + ": the readback is the CPU reference (max " +
                    std::to_string(difference.max_abs) + ", mean " +
                    std::to_string(difference.mean_abs) + ")");
  // The interior of the rectangle: its centre, found from the glyph's box and the scale about the
  // pen origin.
  const float centre_x =
      kPenX +
      ((static_cast<float>(fixture.bearing_x) + (static_cast<float>(fixture.width) / 2.0F)) *
       draw.k);
  const float centre_y =
      kPenY +
      ((static_cast<float>(fixture.bearing_y) + (static_cast<float>(fixture.height) / 2.0F)) *
       draw.k);
  const auto inside = gk::pixelAt(result->pixels, static_cast<std::uint32_t>(std::floor(centre_x)),
                                  static_cast<std::uint32_t>(std::floor(centre_y)));
  context.check(near(inside, {kColor[0], kColor[1], kColor[2], 255}, 1),
                device + ": " + draw.name +
                    ": the interior of A is opaque with the instance colour");
  context.check(gk::pixelAt(result->pixels, 0, 0) == gk::Rgba8{0, 0, 0, 0},
                device + ": " + draw.name + ": the corner is untouched");
  return result->pixels;
}

std::unique_ptr<Fixture> fixture;

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  const auto *plan = run.device.plan();
  if (plan == nullptr || !plan->enabledFeatures13().dynamicRendering) {
    std::printf("%s: device=%s SKIP reason=dynamicRendering is not available\n", test_name,
                run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const int failures_before = context.failures;
  // The same three draws with the per-draw data in each placement; the pixels of the two must be
  // identical (the shaders do the same arithmetic on the same numbers, only the memory differs).
  struct Case {
    const asset::GlyphAtlas &atlas;
    DrawCase draw;
  };
  const std::array<Case, 3> cases{{{fixture->coverage, {"coverage-A-k1", 1.0F, 1.0F}},
                                   {fixture->field, {"sdf-A-k1", 1.0F, 12.0F}},
                                   {fixture->field, {"sdf-A-k2", 2.0F, 12.0F}}}};
  std::array<std::vector<std::optional<gk::Image8>>, 2> images;
  const std::array<ag::GlyphDataPlacement, 2> placements{ag::GlyphDataPlacement::push,
                                                         ag::GlyphDataPlacement::uniform};
  for (std::size_t p = 0; p < placements.size(); ++p) {
    gk::Kit kit;
    if (!gk::initKit(kit, run, context, placements[p]))
      return gpu_loop::DeviceOutcome::failed;
    for (const Case &c : cases)
      images[p].push_back(drawGlyph(kit, run.device_name, *fixture, c.atlas, c.draw));
  }
  for (std::size_t i = 0; i < cases.size(); ++i) {
    const auto &pushed = images[0][i];
    const auto &uniformed = images[1][i];
    if (!pushed || !uniformed) {
      context.check(false,
                    run.device_name + ": " + cases[i].draw.name + ": a placement drew nothing");
      continue;
    }
    const auto difference = gk::compare(*pushed, *uniformed);
    context.check(difference.max_abs == 0.0F, run.device_name + ": " + cases[i].draw.name +
                                                  ": push and uniform give identical pixels (max " +
                                                  std::to_string(difference.max_abs) + ")");
  }
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() {
  if (auto made = makeFixture())
    fixture = std::make_unique<Fixture>(std::move(*made));
  if (!fixture) {
    std::fprintf(stderr, "%s: assertion=FAIL: the FreeType fixture glyph could not be prepared\n",
                 test_name);
    return EXIT_FAILURE;
  }
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "glyph_render_freetype", "terreate-glyph-render-freetype"}, exercise);
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
