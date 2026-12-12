// #301 part 5: the glyph ids of the HarfBuzz Adapter are those of the FreeType Adapter. The two
// Adapters do not depend on each other; this test (the only place that links both) opens the same
// font bytes with each and checks that
//   - a glyph HarfBuzz returns names the glyph FreeType's Unicode character map gives for the code
//     point (plain text) and the glyph the layout tables substitute (a ligature), so the
//     GlyphKey of a shaped glyph is the key a FreeType-rasterized atlas holds;
//   - the advances HarfBuzz returns (without kerning) are FreeType's horizontal advances of the
//     same glyphs, and the units are the face's;
//   - the FreeType FontFace (units, glyph count, coverage) is accepted by shapeText for the
//     HarfBuzz output, and SimpleShaper over a FreeType-backed GlyphSourceView gives the same
//     ShapeResult as HarfBuzz for plain Latin.
// CPU-only; the fixtures are the TrueType, CFF and collection fonts of font_fixture_builder.hpp
// with the layout tables of font_layout_fixture.hpp.
#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "font_fixture_builder.hpp"
#include "font_layout_fixture.hpp"

namespace {
namespace asset = terreate::asset;
namespace ft = terreate::adapter::asset_freetype;
namespace hbz = terreate::adapter::asset_harfbuzz;
namespace fx = terreate::tests::fontfixture;
namespace lay = terreate::tests::fontfixture::layout;

const char *test_name = "integration.asset_harfbuzz_freetype";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

asset::FontSource sourceOf(const fx::Bytes &bytes, std::uint32_t face_index = 0) {
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity("fixture.ttf");
  source.bytes = fx::view(bytes);
  source.face_index = face_index;
  return source;
}

// The reference shaper's GlyphSourceView over FreeType.
class FreetypeSource {
public:
  void add(asset::FontId id, ft::FontRasterizer *rasterizer) { faces_[id.value] = rasterizer; }

  terreate::Result<asset::GlyphId> glyphIndex(asset::FontId font, char32_t codepoint) {
    return faces_.at(font.value)->glyphIndex(codepoint);
  }
  terreate::Result<std::int32_t> glyphAdvance(asset::FontId font, asset::GlyphId glyph) {
    const auto metrics = faces_.at(font.value)->metrics(glyph);
    if (!metrics) {
      return std::unexpected(metrics.error());
    }
    return metrics->advance_x;
  }

private:
  std::map<std::uint32_t, ft::FontRasterizer *> faces_;
};

struct CoverageSelector {
  terreate::Result<asset::FontId> operator()(char32_t codepoint, asset::FontId requested,
                                             const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  }
};

struct Fixture {
  std::uint32_t id;
  const char *name;
  fx::Bytes bytes;
  std::uint32_t face_index;
};

} // namespace

int main() {
  try {
    const std::vector<Fixture> fixtures{
        {1, "ttf", fx::build(), 0},
        {2, "cff", fx::buildCff(), 0},
        {3, "ttc 1", fx::buildCollection(), 1},
        {4, "ttf with layout",
         lay::withTables(fx::build({.extra_outline_glyphs = true}), lay::kernAndLigatureTables()),
         0},
        {5, "cff with layout", lay::withTables(fx::buildCff(), lay::kernAndLigatureTables()), 0},
    };

    auto created = hbz::HarfbuzzShaper::create();
    if (!created) {
      std::fprintf(stderr, "%s: assertion=FAIL: create\n", test_name);
      return 1;
    }
    hbz::HarfbuzzShaper shaper = std::move(*created);
    std::vector<std::unique_ptr<ft::FontRasterizer>> rasterizers;
    FreetypeSource source;
    asset::FontSet set;
    for (const Fixture &fixture : fixtures) {
      ft::FontOpenOptions options;
      options.id = asset::FontId{fixture.id};
      auto opened = ft::FontRasterizer::open(sourceOf(fixture.bytes, fixture.face_index), options);
      hbz::FaceOptions face_options;
      face_options.id = asset::FontId{fixture.id};
      const auto added = shaper.addFace(sourceOf(fixture.bytes, fixture.face_index), face_options);
      if (!check(opened.has_value() && added.has_value(),
                 std::string(fixture.name) + ": both Adapters open the font")) {
        return 1;
      }
      rasterizers.push_back(std::make_unique<ft::FontRasterizer>(std::move(*opened)));
      source.add(asset::FontId{fixture.id}, rasterizers.back().get());
      set.faces.push_back(rasterizers.back()->face());
    }

    CoverageSelector selector;
    asset::SimpleShaper simple{asset::GlyphSourceView::bind(source)};
    const auto shapeHarfbuzz = [&](std::string_view text, std::uint32_t font) {
      const asset::ShapeRequest request(text, asset::FontId{font}, asset::Direction::ltr,
                                        asset::kScriptLatn, asset::LanguageTag{}, {},
                                        asset::Utf8Policy::error, asset::MissingCoverage::notdef);
      return asset::shapeText(request, set, asset::FallbackSelector::bind(selector),
                              asset::ShaperView::bind(shaper), hbz::HarfbuzzShaper::capabilities(),
                              asset::defaultShapeLimits());
    };
    const auto shapeSimple = [&](std::string_view text, std::uint32_t font) {
      const asset::ShapeRequest request(text, asset::FontId{font}, asset::Direction::ltr,
                                        asset::kScriptLatn, asset::LanguageTag{}, {},
                                        asset::Utf8Policy::error, asset::MissingCoverage::notdef);
      return asset::shapeText(request, set, asset::FallbackSelector::bind(selector),
                              asset::ShaperView::bind(simple), asset::SimpleShaper::capabilities(),
                              asset::defaultShapeLimits());
    };

    // Plain Latin: HarfBuzz equals the reference shaper over FreeType, glyph for glyph, in all of
    // the fixtures (the layout fonts with kerning and ligatures switched off by the text: no pair
    // and no B D in it).
    const std::vector<std::string> plain{"ABCDE", "A B  C", "EDCBA ABC", "ZAZ"};
    for (const Fixture &fixture : fixtures) {
      for (const std::string &text : plain) {
        const std::string what = std::string(fixture.name) + " '" + text + "'";
        const auto expected = shapeSimple(text, fixture.id);
        const auto actual = shapeHarfbuzz(text, fixture.id);
        if (!check(expected.has_value() && actual.has_value(), what + ": both shape")) {
          continue;
        }
        check(*expected == *actual, what + ": HarfBuzz equals the reference shaper over FreeType");
      }
    }

    // Every glyph HarfBuzz returns names a glyph of the FreeType face, with the advance FreeType
    // reads, including the ligature glyph a layout table substitutes.
    for (const Fixture &fixture : fixtures) {
      const std::string name = fixture.name;
      const auto result = shapeHarfbuzz(name.starts_with("ttf with") || name.starts_with("cff with")
                                            ? std::string_view("BD AB")
                                            : std::string_view("ABCDE"),
                                        fixture.id);
      if (!check(result.has_value(), name + ": shapes")) {
        continue;
      }
      ft::FontRasterizer &face = *rasterizers[fixture.id - 1];
      for (const asset::ShapedGlyph &glyph : result->glyphs) {
        const auto metrics = face.metrics(glyph.glyph.glyph);
        if (check(metrics.has_value(), name + ": FreeType loads HarfBuzz's glyph " +
                                           std::to_string(glyph.glyph.glyph.value))) {
          check(glyph.x_advance == metrics->advance_x, name + ": the advance of glyph " +
                                                           std::to_string(glyph.glyph.glyph.value) +
                                                           " is FreeType's");
        }
        check(glyph.glyph.glyph.value < face.face().glyph_count,
              name + ": the glyph is below the face's glyph count");
      }
      check(result->runs.size() == 1 &&
                result->runs[0].units.units_per_em == face.face().units.units_per_em,
            name + ": the run's units are the FreeType face's");
    }
    // A mapped code point is the glyph of FreeType's character map.
    const auto abcde = shapeHarfbuzz("ABCDE", 1);
    if (check(abcde.has_value(), "ttf: ABCDE")) {
      const std::string text = "ABCDE";
      for (std::size_t i = 0; i < text.size(); ++i) {
        const auto mapped = rasterizers[0]->glyphIndex(static_cast<char32_t>(text[i]));
        check(mapped.has_value() && mapped->value == abcde->glyphs[i].glyph.glyph.value,
              "ttf: the glyph of '" + std::string(1, text[i]) + "' is FreeType's");
      }
    }
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return 1;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: identity=PASS\n", test_name);
  return 0;
}
