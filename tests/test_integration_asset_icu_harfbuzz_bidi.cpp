// #560 part 1: the levels of the ICU Adapter shaped with the HarfBuzz Adapter. resolveBidi gives
// the level runs and asset::shapeBidiText shapes each piece with HarfBuzz in the direction of its
// level; the runs are in logical order, carry the real bidi_level and pass validate. The font is
// the Arabic fixture of tests/font_layout_fixture.hpp (U+0628 with its joining forms, a space and
// the letters A to E), built at test time; every expectation compares with what HarfBuzz makes for
// the same piece shaped alone, so no glyph number is repeated here. CPU-only.
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/asset/text_bidi.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include "font_fixture_builder.hpp"
#include "font_layout_fixture.hpp"

namespace {
namespace asset = terreate::asset;
namespace hbz = terreate::adapter::asset_harfbuzz;
namespace icu = terreate::adapter::asset_icu;
namespace fx = terreate::tests::fontfixture;
namespace lay = terreate::tests::fontfixture::layout;

const char *test_name = "integration.asset_icu_harfbuzz.bidi_shaping";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

constexpr std::uint32_t kArabic = 1;

struct Selector {
  terreate::Result<asset::FontId> operator()(char32_t codepoint, asset::FontId requested,
                                             const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  }
};

struct Env {
  fx::Bytes font = lay::withTables(fx::build({.extra_outline_glyphs = true}), lay::arabicTables());
  hbz::HarfbuzzShaper shaper;
  asset::FontSet set;
  Selector selector{};
  asset::ShapeLimits limits = asset::defaultShapeLimits();

  Env() : shaper(makeShaper()) {
    asset::FontSource source;
    source.identity = asset::makeSourceIdentity("fixture.ttf");
    source.bytes = fx::view(font);
    hbz::FaceOptions options;
    options.id = asset::FontId{kArabic};
    if (!shaper.addFace(source, options)) {
      std::fprintf(stderr, "%s: assertion=FAIL: addFace failed\n", test_name);
      std::exit(1);
    }
    asset::FontFace face;
    face.id = asset::FontId{kArabic};
    face.units = asset::FontUnits{fx::units_per_em};
    face.metrics.ascender = fx::ascender;
    face.metrics.descender = fx::descender;
    face.metrics.line_gap = fx::line_gap;
    face.glyph_count = 10;
    face.coverage.ranges = {{0x20, 0x20}, {0x41, 0x45}, {0x628, 0x628}};
    set.faces.push_back(face);
  }

  static hbz::HarfbuzzShaper makeShaper() {
    auto shaper = hbz::HarfbuzzShaper::create();
    if (!shaper) {
      std::fprintf(stderr, "%s: assertion=FAIL: create failed\n", test_name);
      std::exit(1);
    }
    return std::move(*shaper);
  }

  asset::ShapeRequest request(std::string_view text, asset::Direction direction) const {
    const auto arab = asset::makeScriptTag("Arab");
    return {text,
            asset::FontId{kArabic},
            direction,
            *arab,
            asset::LanguageTag{},
            {},
            asset::Utf8Policy::error,
            asset::MissingCoverage::notdef};
  }

  terreate::Result<asset::ShapeResult> shapeLevels(std::string_view text,
                                                   const std::vector<asset::BidiLevelRun> &levels) {
    return asset::shapeBidiText(
        request(text, asset::Direction::ltr), levels, set, asset::FallbackSelector::bind(selector),
        asset::ShaperView::bind(shaper), hbz::HarfbuzzShaper::capabilities(), limits);
  }

  // One piece shaped alone, the way shapeText does it.
  terreate::Result<asset::ShapeResult> shapeAlone(std::string_view text,
                                                  asset::Direction direction) {
    return asset::shapeText(request(text, direction), set, asset::FallbackSelector::bind(selector),
                            asset::ShaperView::bind(shaper), hbz::HarfbuzzShaper::capabilities(),
                            limits);
  }
};

std::vector<std::uint32_t> glyphIds(const asset::ShapeResult &result, const asset::ShapedRun &run) {
  std::vector<std::uint32_t> ids;
  for (std::uint32_t i = run.glyph_begin; i < run.glyph_end; ++i)
    ids.push_back(result.glyphs[i].glyph.glyph.value);
  return ids;
}
std::vector<std::uint32_t> clusters(const asset::ShapeResult &result, const asset::ShapedRun &run,
                                    std::uint32_t shift) {
  std::vector<std::uint32_t> out;
  for (std::uint32_t i = run.glyph_begin; i < run.glyph_end; ++i)
    out.push_back(result.glyphs[i].cluster - shift);
  return out;
}

// The text "AB " + two Beh + " CD": an ltr paragraph, the Arabic letters are level 1.
void testMixedLine(Env &env) {
  const std::string beh = "\xD8\xA8"; // U+0628, 2 bytes
  const std::string text = "AB " + beh + beh + " CD";
  icu::BidiResult levels;
  const icu::BidiOptions options(icu::ParagraphDirection::auto_first_strong,
                                 asset::Utf8Policy::error);
  if (!check(icu::resolveBidi(text, options, env.limits, levels).has_value(), "levels resolve"))
    return;
  check(levels.runs.size() == 3 && levels.runs[0].level == 0 && levels.runs[1].level == 1 &&
            levels.runs[2].level == 0,
        "ICU: levels 0, 1, 0");
  const auto shaped = env.shapeLevels(text, levels.runs);
  if (!check(shaped.has_value(),
             "HarfBuzz shapes the levels: " + (shaped ? std::string() : shaped.error().detail())))
    return;
  check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(),
        "validate(ShapeResult) passes");
  if (!check(shaped->runs.size() == 3, "three runs"))
    return;
  const auto &runs = shaped->runs;
  check(runs[0].bidi_level == 0 && runs[0].direction == asset::Direction::ltr &&
            runs[1].bidi_level == 1 && runs[1].direction == asset::Direction::rtl &&
            runs[2].bidi_level == 0 && runs[2].direction == asset::Direction::ltr,
        "bidi_level 0, 1, 0 and the directions of their parity");
  check(runs[0].text_end == runs[1].text_begin && runs[1].text_end == runs[2].text_begin,
        "logical order, not reordered");
  // The rtl piece is what HarfBuzz makes for the Arabic letters shaped alone as an rtl run: the
  // joined forms, in visual order, with decreasing clusters (clusters are original byte offsets).
  const auto alone = env.shapeAlone(beh + beh, asset::Direction::rtl);
  if (check(alone.has_value(), "the rtl piece shapes alone")) {
    check(glyphIds(*shaped, runs[1]) == glyphIds(*alone, alone->runs[0]),
          "the rtl piece has the glyphs of the piece shaped alone as rtl");
    check(clusters(*shaped, runs[1], 3) == clusters(*alone, alone->runs[0], 0),
          "and its clusters (shifted by the piece's offset)");
    const auto ids = glyphIds(*shaped, runs[1]);
    check(ids.size() == 2 && ids[0] != ids[1], "two different joining forms");
  }
  const auto left = env.shapeAlone("AB ", asset::Direction::ltr);
  if (check(left.has_value(), "the ltr piece shapes alone"))
    check(glyphIds(*shaped, runs[0]) == glyphIds(*left, left->runs[0]),
          "the first ltr piece equals the piece shaped alone");
}

// An rtl paragraph with Latin letters inside: level 2, shaped ltr, bidi_level 2.
void testLevelTwo(Env &env) {
  const std::string text = "\xD8\xA8 AB";
  icu::BidiResult levels;
  const icu::BidiOptions options(icu::ParagraphDirection::rtl, asset::Utf8Policy::error);
  if (!check(icu::resolveBidi(text, options, env.limits, levels).has_value(), "levels resolve"))
    return;
  const auto shaped = env.shapeLevels(text, levels.runs);
  if (!check(shaped.has_value(), "levels 1 and 2 shape"))
    return;
  check(shaped->runs.size() == 2 && shaped->runs[0].bidi_level == 1 &&
            shaped->runs[0].direction == asset::Direction::rtl && shaped->runs[1].bidi_level == 2 &&
            shaped->runs[1].direction == asset::Direction::ltr,
        "Arabic level 1 rtl, Latin level 2 ltr");
  check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(),
        "validate passes with bidi_level 2");
}

} // namespace

int main() {
  try {
    Env env;
    testMixedLine(env);
    testLevelTwo(env);
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: exception %s\n", test_name, error.what());
    return 1;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d checks failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: bidi_shaping=PASS\n", test_name);
  return 0;
}
