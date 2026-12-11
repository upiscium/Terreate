// #301 part 3: the whole CPU chain shaping -> placement -> glyph instances with real font files,
// the fixture fonts of tests/font_fixture_builder.hpp (a TrueType font and an OpenType/CFF font):
//
//   shapeText (SimpleShaper over the FreeType GlyphSourceView of examples/text,
//   selectFallbackByCoverage)
//     -> asset::ShapeResult -> placeShaped -> GlyphPlacement -> buildGlyphInstances (an atlas baked
//     from the same fonts through the FreeType Adapter, MissingGlyphPolicy::error).
//
// The requested font is the TrueType font with its head.unitsPerEm patched to 2048 (the glyph
// outlines and the hmtx advances are those of the 1024 unit original, so every advance is half as
// wide in em), the fallback is the CFF font with 1024 units: two fonts of DIFFERENT units per em.
// The TrueType fixture covers U+0020 and A..E, the CFF fixture U+0020 and A..G, so F and G need the
// fallback and Z is covered by neither. CPU only: no Vulkan device, no file system.
//
// The section "#203 identity and metrics contract" is the check of that Issue's criterion: the
// GlyphKey of a shaped glyph is the one the atlas holds, and the advances are the font's metrics.
#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/asset/glyph_pack.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/integration/asset_graphics/glyph_index.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "font_fixture_builder.hpp"
#include "text_shaped.hpp"

namespace {
namespace asset = terreate::asset;
namespace ft = terreate::adapter::asset_freetype;
namespace ag = terreate::integration::asset_graphics;
namespace fx = terreate::tests::fontfixture;
namespace te = text_example;

const char *test_name = "integration.asset_graphics.shaped_freetype";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

constexpr float kEm = 32.0F;
constexpr std::string_view kText = "ABFG AZ";
constexpr std::array<std::uint8_t, 4> kColor{200, 100, 50, 255};

// Sets head.unitsPerEm (offset 18 of the head table) of an sfnt font to `units`. The glyph
// outlines and the hmtx advances are NOT changed: the font is the same drawing in a larger em.
fx::Bytes withUnitsPerEm(fx::Bytes bytes, std::uint16_t units) {
  const auto u16 = [&](std::size_t at) {
    return (static_cast<std::uint32_t>(bytes[at]) << 8U) |
           static_cast<std::uint32_t>(bytes[at + 1]);
  };
  const auto u32 = [&](std::size_t at) { return (u16(at) << 16U) | u16(at + 2); };
  const std::uint32_t tables = u16(4);
  for (std::uint32_t i = 0; i < tables; ++i) {
    const std::size_t record = 12U + (16U * i);
    if (std::string(bytes.begin() + static_cast<std::ptrdiff_t>(record),
                    bytes.begin() + static_cast<std::ptrdiff_t>(record) + 4) != "head")
      continue;
    const std::size_t at = u32(record + 8) + 18U;
    bytes[at] = static_cast<std::uint8_t>(units >> 8U);
    bytes[at + 1] = static_cast<std::uint8_t>(units & 0xFFU);
  }
  return bytes;
}

// What each glyph of "ABFG AZ" must be: the font that supplied it, by hand from the coverage of
// the fixtures (the space and the second A stay in the fallback font: a run is sticky).
struct Expected {
  std::uint32_t font;
  char32_t codepoint;
};
constexpr std::array<Expected, 7> kExpected{
    {{1, U'A'}, {1, U'B'}, {2, U'F'}, {2, U'G'}, {2, U' '}, {2, U'A'}, {1, U'Z'}}};

struct Position {
  float x;
  float y;
};

// The pen positions by hand, in pixels at 32 px per em from the origin (20.5, 100):
//   run 1 (TrueType, 2048 units): A 20.5, B 20.5 + 1024 * 32 / 2048 = 36.5; the run is 2048
//   units = 32 px, so run 2 starts at 52.5;
//   run 2 (CFF, 1024 units): F 52.5, G 52.5 + 1408 * 32 / 1024 = 96.5, space 96.5 + 32 = 128.5,
//   A 128.5 + 16 = 144.5; the run is 3968 units = 124 px, so run 3 starts at 176.5;
//   run 3 (TrueType): Z (the .notdef of the requested font) at 176.5.
constexpr std::array<Position, 7> kFree{{{20.5F, 100.0F},
                                         {36.5F, 100.0F},
                                         {52.5F, 100.0F},
                                         {96.5F, 100.0F},
                                         {128.5F, 100.0F},
                                         {144.5F, 100.0F},
                                         {176.5F, 100.0F}}};
// Half up: every .5 goes up.
constexpr std::array<Position, 7> kSnapped{{{21.0F, 100.0F},
                                            {37.0F, 100.0F},
                                            {53.0F, 100.0F},
                                            {97.0F, 100.0F},
                                            {129.0F, 100.0F},
                                            {145.0F, 100.0F},
                                            {177.0F, 100.0F}}};

struct Rig {
  fx::Bytes truetype = withUnitsPerEm(fx::build(), 2048);
  fx::Bytes cff = fx::buildCff();
  te::Shaping shaping{};
  std::vector<te::FontFile> files{};
  bool opened = false;

  Rig() {
    files.push_back({fx::view(truetype), "fixture.ttf"});
    files.push_back({fx::view(cff), "fixture.otf"});
    const auto done = te::openShaping(files, shaping);
    opened = check(done.has_value(), "both fixture fonts open");
  }
};

// ---- #203 identity and metrics contract -------------------------------------------------------
void identityAndMetrics(Rig &rig, const asset::ShapeResult &shaped) {
  const asset::ShapeLimits limits = asset::defaultShapeLimits();
  const auto valid = asset::validate(shaped, kText.size(), rig.shaping.set, limits);
  check(valid.has_value(), "the shaped result passes validate()");
  check(rig.shaping.set.faces[0].units.units_per_em == 2048 &&
            rig.shaping.set.faces[1].units.units_per_em == 1024,
        "the two fonts have different units per em: 2048 and 1024");
  if (!check(shaped.runs.size() == 3 && shaped.glyphs.size() == kText.size(),
             "three runs (TrueType, CFF fallback, TrueType notdef) of seven glyphs"))
    return;
  check(shaped.runs[0].font == asset::FontId{1} && shaped.runs[1].font == asset::FontId{2} &&
            shaped.runs[2].font == asset::FontId{1},
        "the runs follow the font that covers each code point");
  check(shaped.runs[0].units.units_per_em == 2048 && shaped.runs[1].units.units_per_em == 1024,
        "each run carries the units of its OWN font");
  for (std::size_t i = 0; i < shaped.glyphs.size(); ++i) {
    const asset::ShapedGlyph &glyph = shaped.glyphs[i];
    const std::string where = "glyph " + std::to_string(i);
    const Expected &expected = kExpected[i];
    // (b) the key names the font that supplied the glyph, and the id is that font's own.
    check(glyph.glyph.font == asset::FontId{expected.font}, where + ": the supplying font");
    ft::FontRasterizer &rasterizer = rig.shaping.rasterizers[glyph.glyph.font.value - 1U];
    const auto id = rasterizer.glyphIndex(expected.codepoint);
    check(id.has_value() && glyph.glyph.glyph == *id,
          where + ": the glyph id is FontRasterizer::glyphIndex of that font");
    // (c) the advance is the font's own metric, in its own units.
    const auto metrics = rasterizer.metrics(glyph.glyph.glyph);
    check(metrics.has_value() && glyph.x_advance == metrics->advance_x && glyph.y_advance == 0,
          where + ": the advance is FontRasterizer::metrics().advance_x");
    check(glyph.cluster == i, where + ": the cluster is the byte offset");
    check(hasFlag(glyph.flags, asset::ShapedGlyphFlags::notdef) == (glyph.glyph.glyph.value == 0),
          where + ": notdef flag exactly for glyph 0");
  }
  check(shaped.glyphs[6].glyph.glyph == asset::GlyphId{0},
        "Z is covered by no font: the REQUESTED font's .notdef");
  check(shaped.glyphs[2].x_advance == 1408 && shaped.glyphs[4].x_advance == 512 &&
            shaped.glyphs[0].x_advance == 1024,
        "advances known from the builder: F 1408, space 512, letter 1024");
}

// ---- (d) placeShaped against the hand-computed positions --------------------------------------
std::vector<ag::GlyphPlacement> place(Rig &rig, const asset::ShapeResult &shaped,
                                      ag::PenRounding rounding,
                                      const std::array<Position, 7> &expected,
                                      const std::string &name) {
  std::vector<ag::GlyphPlacement> out;
  const ag::PlaceOptions options(ag::PenOrigin{20.5F, 100.0F}, kEm, kColor, rounding);
  const auto done = ag::placeShaped(shaped, rig.shaping.set, options, out);
  if (!check(done.has_value() && out.size() == expected.size(), name + ": placeShaped succeeds"))
    return {};
  for (std::size_t i = 0; i < out.size(); ++i) {
    check(out[i].x == expected[i].x && out[i].y == expected[i].y,
          name + ": glyph " + std::to_string(i) + " at (" + std::to_string(out[i].x) + ", " +
              std::to_string(out[i].y) + ") instead of (" + std::to_string(expected[i].x) + ", " +
              std::to_string(expected[i].y) + ")");
    check(out[i].glyph == shaped.glyphs[i].glyph && out[i].em_pixels == kEm &&
              out[i].color == kColor,
          name + ": glyph " + std::to_string(i) + " keeps its key, size and colour");
  }
  return out;
}

// ---- (e) the atlas, the index and the instances -----------------------------------------------
struct Baked {
  asset::GlyphAtlas atlas{};
  std::map<asset::GlyphKey, asset::GlyphBitmap> bitmaps{};
  std::vector<asset::GlyphKey> blank{};
  bool ok = false;
};

Baked bake(Rig &rig, const asset::ShapeResult &shaped) {
  Baked baked;
  const ft::RasterizeOptions raster_options{asset::FontScale{kEm, false}, ft::HintingMode::none,
                                            ft::defaultRasterLimits()};
  std::vector<asset::GlyphBitmap> list;
  std::vector<asset::RasterKey> keys;
  for (const asset::ShapedGlyph &glyph : shaped.glyphs) {
    if (baked.bitmaps.contains(glyph.glyph))
      continue;
    ft::FontRasterizer &rasterizer = rig.shaping.rasterizers[glyph.glyph.font.value - 1U];
    auto raster = rasterizer.rasterize(glyph.glyph.glyph, raster_options);
    if (!check(raster.has_value(), "rasterize a glyph of the text"))
      return baked;
    if (!raster->has_value()) {
      baked.blank.push_back(glyph.glyph);
      continue;
    }
    auto key = asset::makeRasterKey((*raster)->key, asset::GlyphRasterKind::coverage, kEm);
    if (!check(key.has_value(), "a raster key"))
      return baked;
    baked.bitmaps.emplace(glyph.glyph, **raster);
    list.push_back(std::move(**raster));
    keys.push_back(*key);
  }
  const asset::AtlasPackPolicy policy{
      .padding_px = 1, .allow_rotate = false, .page_extent = {128, 128}, .max_pages = 2};
  const asset::PackOptions options{policy,
                                   asset::defaultAtlasLimits(),
                                   asset::PackAlgorithm::shelf,
                                   asset::PadFill::zero,
                                   asset::GlyphRasterKind::coverage,
                                   std::nullopt};
  auto atlas = asset::packAtlas(list, keys, options);
  if (!check(atlas.has_value(), "the glyphs of the text pack"))
    return baked;
  baked.atlas = std::move(*atlas);
  baked.ok = true;
  return baked;
}

void instancesOf(const Baked &baked, const std::vector<ag::GlyphPlacement> &placements,
                 const std::string &name) {
  const auto index = ag::GlyphIndex::build(baked.atlas, 0.0F);
  if (!check(index.has_value(), name + ": the atlas is indexed"))
    return;
  const ag::GlyphQuadOptions quad(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact,
                                  false, baked.blank);
  std::vector<ag::GlyphInstance> instances;
  const auto report = ag::buildGlyphInstances(*index, placements, quad, instances);
  if (!check(report.has_value(), name + ": shaping -> placement -> instances succeeds with " +
                                     "MissingGlyphPolicy::error"))
    return;
  check(report->emitted == 6 && report->skipped_blank == 1 && report->skipped_missing == 0 &&
            report->notdef_substituted == 0 && instances.size() == 6,
        name + ": six quads and one blank glyph (the space)");
  std::size_t next = 0;
  for (const ag::GlyphPlacement &placement : placements) {
    const auto found = baked.bitmaps.find(placement.glyph);
    if (found == baked.bitmaps.end() || next >= instances.size())
      continue; // the space
    const asset::GlyphBitmap &bitmap = found->second;
    const ag::GlyphInstance &instance = instances[next++];
    // At the baked size the quad is pen + bearing and the bitmap's extent: nothing is rescaled.
    check(instance.position[0] == placement.x + static_cast<float>(bitmap.bearing_x_px) &&
              instance.position[1] == placement.y + static_cast<float>(bitmap.bearing_y_px) &&
              instance.size[0] == static_cast<float>(bitmap.image.extent.width) &&
              instance.size[1] == static_cast<float>(bitmap.image.extent.height),
          name + ": the quad of glyph " + std::to_string(placement.glyph.glyph.value) +
              " of font " + std::to_string(placement.glyph.font.value) + " is pen + bearing");
  }
  // The first glyph is the TrueType 'A' (x 128..640 of 1024, y 0..768, here in a 2048 unit em):
  // 2..10 px at 32 px per em, so the box is 8 x 12 px and starts 2 px right of the pen and 12 up.
  if (!instances.empty()) {
    check(instances[0].position[0] == placements[0].x + 2.0F &&
              instances[0].position[1] == placements[0].y - 12.0F && instances[0].size[0] == 8.0F &&
              instances[0].size[1] == 12.0F,
          name + ": the first quad is pen + (2, -12), 8 x 12 px");
  }
}

} // namespace

int main() {
  Rig rig;
  if (!rig.opened)
    return EXIT_FAILURE;
  const auto shaped = te::shapeWith(rig.shaping, kText, asset::kScriptLatn);
  if (!shaped.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: shapeText failed: %s %s\n", test_name,
                 shaped.error().code().message().c_str(), shaped.error().detail().c_str());
    return EXIT_FAILURE;
  }
  identityAndMetrics(rig, *shaped);
  const auto free = place(rig, *shaped, ag::PenRounding::none, kFree, "free pen");
  const auto snapped =
      place(rig, *shaped, ag::PenRounding::round_pen_to_pixel, kSnapped, "snapped pen");
  const Baked baked = bake(rig, *shaped);
  if (baked.ok && !free.empty() && !snapped.empty()) {
    instancesOf(baked, free, "free pen");
    instancesOf(baked, snapped, "snapped pen");
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: shaped_freetype=PASS\n", test_name);
  return EXIT_SUCCESS;
}
