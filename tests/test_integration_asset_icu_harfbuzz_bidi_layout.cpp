// #560 part 2: the whole bidi pipeline with the real Adapters, on a fixture font with Hebrew
// letters: ICU resolves the paragraphs and levels (resolveBidi) and the line break opportunities
// (lineBreakOpportunities), asset::shapeBidiText shapes the pieces with HarfBuzz, layoutBidiLines
// breaks the lines (also inside right to left runs) and orders them visually (rules L1 and L2),
// and placeBidiLayout places the glyphs. CPU only.
//
// The font is built at test time (tests/font_fixture_builder.hpp) with a replacement cmap, because
// no font file with Hebrew glyphs is available to the tests: U+0028 and U+0029 (the parentheses)
// are glyphs 2 and 3, the Latin letters C, D and E glyphs 4, 5 and 6, the Hebrew letters alef and
// bet U+05D0 and U+05D1 glyphs 7 and 8, the space glyph 1. Every letter is 1024 units (10 px at 10
// px per em, the units per em being 1024), the space 512 (5 px). The glyph shapes are those of the
// base fixture; only the glyph NUMBERS matter here. Characters are told apart by their cluster
// (the byte offset in the original text).
//
// Mirroring (rule L4) is the shaper's job: HarfBuzz gives a parenthesis in a right to left run the
// glyph of its mirror image, and the test checks that this happens (and does not in a left to right
// run), so the contract "layoutBidiLines does not mirror" is shown to hold with a shaper that does.
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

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
namespace ag = terreate::integration::asset_graphics;
namespace fx = terreate::tests::fontfixture;
namespace lay = terreate::tests::fontfixture::layout;

const char *test_name = "integration.asset_icu_harfbuzz.bidi_layout";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

constexpr std::uint32_t kFont = 1;
constexpr float kEm = 10.0F;

// The Hebrew letters of the fixture, UTF-8.
const std::string kAlef = "\xD7\x90"; // U+05D0, glyph 7
const std::string kBet = "\xD7\x91";  // U+05D1, glyph 8

struct Selector {
  terreate::Result<asset::FontId> operator()(char32_t codepoint, asset::FontId requested,
                                             const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  }
};

std::vector<fx::detail::Table> hebrewTables() {
  std::vector<fx::detail::Table> tables;
  tables.push_back({"cmap", lay::buildCmap4({{0x20, fx::glyph_space},
                                             {0x28, fx::glyph_a},
                                             {0x29, fx::glyph_b},
                                             {0x43, fx::glyph_c},
                                             {0x44, fx::glyph_d},
                                             {0x45, fx::glyph_e},
                                             {0x5D0, fx::glyph_f},
                                             {0x5D1, fx::glyph_g}})});
  return tables;
}

struct Env {
  fx::Bytes font = lay::withTables(fx::build({.extra_outline_glyphs = true}), hebrewTables());
  hbz::HarfbuzzShaper shaper;
  asset::FontSet set;
  Selector selector{};
  asset::ShapeLimits limits = asset::defaultShapeLimits();

  Env() : shaper(makeShaper()) {
    asset::FontSource source;
    source.identity = asset::makeSourceIdentity("fixture.ttf");
    source.bytes = fx::view(font);
    hbz::FaceOptions options;
    options.id = asset::FontId{kFont};
    if (!shaper.addFace(source, options)) {
      std::fprintf(stderr, "%s: assertion=FAIL: addFace failed\n", test_name);
      std::exit(1);
    }
    asset::FontFace face;
    face.id = asset::FontId{kFont};
    face.units = asset::FontUnits{fx::units_per_em};
    face.metrics.ascender = fx::ascender;
    face.metrics.descender = fx::descender;
    face.metrics.line_gap = fx::line_gap;
    face.glyph_count = fx::glyph_count_extended;
    face.coverage.ranges = {{0x20, 0x20}, {0x28, 0x29}, {0x43, 0x45}, {0x5D0, 0x5D1}};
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
};

// Everything the pipeline makes for one text.
struct Pipeline {
  icu::BidiResult levels;
  std::vector<asset::BidiParagraph> paragraphs;
  std::vector<asset::BreakOpportunity> breaks;
  asset::ShapeResult shaped;
  asset::BidiTextLayout layout;
  std::vector<ag::GlyphPlacement> placed;
  bool ok = false;
};

Pipeline run(Env &env, const std::string &text, icu::ParagraphDirection direction, float width,
             asset::BidiAlignment alignment) {
  Pipeline out;
  const icu::BidiOptions bidi_options(direction, asset::Utf8Policy::error);
  if (!check(icu::resolveBidi(text, bidi_options, env.limits, out.levels).has_value(),
             "resolveBidi"))
    return out;
  for (const auto &paragraph : out.levels.paragraphs)
    out.paragraphs.push_back({paragraph.text_begin, paragraph.text_end, paragraph.base_level});
  const icu::LineBreakOptions break_options(asset::LanguageTag{}, icu::LineBreakStrictness::normal,
                                            asset::Utf8Policy::error);
  if (!check(icu::lineBreakOpportunities(text, break_options, env.limits, out.breaks).has_value(),
             "lineBreakOpportunities"))
    return out;
  const auto hebrew = asset::makeScriptTag("Hebr");
  const asset::ShapeRequest request(text, asset::FontId{kFont}, asset::Direction::ltr, *hebrew,
                                    asset::LanguageTag{}, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  auto shaped = asset::shapeBidiText(
      request, out.levels.runs, env.set, asset::FallbackSelector::bind(env.selector),
      asset::ShaperView::bind(env.shaper), hbz::HarfbuzzShaper::capabilities(), env.limits);
  if (!check(shaped.has_value(),
             "shapeBidiText: " + (shaped ? std::string() : shaped.error().detail())))
    return out;
  out.shaped = std::move(*shaped);
  const asset::BidiLayoutOptions layout_options(
      width, alignment, kEm, asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, 100);
  auto layout = asset::layoutBidiLines(out.shaped, text, asset::Utf8Policy::error, out.paragraphs,
                                       out.breaks, env.set, layout_options, env.limits);
  if (!check(layout.has_value(),
             "layoutBidiLines: " + (layout ? std::string() : layout.error().detail())))
    return out;
  out.layout = std::move(*layout);
  const ag::PlaceLayoutOptions place_options(ag::LayoutOrigin{0.0F, 0.0F}, {255, 255, 255, 255},
                                             ag::PenRounding::none);
  if (!check(ag::placeBidiLayout(out.shaped, out.layout, env.set, place_options, out.placed)
                 .has_value(),
             "placeBidiLayout"))
    return out;
  out.ok = true;
  return out;
}

// The clusters of a line left to right.
std::vector<std::uint32_t> clustersOf(const Pipeline &p, const asset::BidiLine &line) {
  std::vector<std::uint32_t> clusters;
  for (const asset::LineSegment &segment : line.segments)
    for (std::uint32_t g = segment.glyph_begin; g < segment.glyph_end; ++g)
      clusters.push_back(p.shaped.glyphs[g].cluster);
  return clusters;
}

std::string show(const std::vector<std::uint32_t> &values) {
  std::string out;
  for (const std::uint32_t value : values)
    out += std::to_string(value) + " ";
  return out;
}

// The glyph id of the glyph with `cluster` in a result.
std::uint32_t glyphAt(const asset::ShapeResult &shaped, std::uint32_t cluster) {
  for (const asset::ShapedGlyph &glyph : shaped.glyphs)
    if (glyph.cluster == cluster)
      return glyph.glyph.glyph.value;
  return 0xFFFFFFFFU;
}

// Rule L4 is the shaper's: a parenthesis in a right to left run is shown mirrored.
void mirroring(Env &env) {
  // "alef bet ( alef bet )" with every character at level 1: one rtl run.
  const std::string text = kAlef + kBet + "(" + kAlef + kBet + ")";
  const Pipeline rtl =
      run(env, text, icu::ParagraphDirection::rtl, asset::kNoWrap, asset::BidiAlignment::start);
  if (check(rtl.ok && rtl.shaped.runs.size() == 1 && rtl.shaped.runs[0].bidi_level == 1,
            "one rtl run")) {
    // '(' is at byte 4 and ')' at byte 9.
    check(glyphAt(rtl.shaped, 4) == fx::glyph_b && glyphAt(rtl.shaped, 9) == fx::glyph_a,
          "in the rtl run HarfBuzz mirrors: '(' has the glyph of ')' (3) and ')' that of '(' (2)");
  }
  const Pipeline ltr =
      run(env, "C(D)", icu::ParagraphDirection::ltr, asset::kNoWrap, asset::BidiAlignment::start);
  if (check(ltr.ok && ltr.shaped.runs.size() == 1 && ltr.shaped.runs[0].bidi_level == 0,
            "one ltr run"))
    check(glyphAt(ltr.shaped, 1) == fx::glyph_a && glyphAt(ltr.shaped, 3) == fx::glyph_b,
          "in an ltr run the parentheses are not mirrored (2 and 3)");
}

// A right to left paragraph of five words, broken inside the run: three lines, right aligned.
void rtlParagraph(Env &env) {
  std::string text;
  for (int word = 0; word < 5; ++word) {
    if (word != 0)
      text += ' ';
    text += kAlef;
    text += kBet;
  }
  const Pipeline p =
      run(env, text, icu::ParagraphDirection::rtl, 50.0F, asset::BidiAlignment::start);
  if (!check(p.ok && p.shaped.runs.size() == 1 && p.layout.lines.size() == 3,
             "one rtl run, three lines"))
    return;
  check(asset::validate(p.shaped, text.size(), env.set, env.limits).has_value(),
        "the shaped result validates");
  const asset::BidiLine &first = p.layout.lines[0];
  const asset::BidiLine &last = p.layout.lines[2];
  // Words start at bytes 0, 5, 10, 15, 20. Line 1 = words 1 and 2 and the space after them.
  check(first.text_begin == 0 && first.text_end == 10 && p.layout.lines[1].text_begin == 10 &&
            p.layout.lines[1].text_end == 20 && last.text_begin == 20 && last.text_end == 24,
        "the lines hold the words in logical order");
  check(first.segments.size() == 1 && first.segments[0].glyph_begin == 8 &&
            first.segments[0].glyph_end == 14,
        "line 1 is the glyph TAIL [8, 14) of the 14 glyphs of the run");
  check(clustersOf(p, first) == std::vector<std::uint32_t>({9, 7, 5, 4, 2, 0}),
        "line 1 left to right: the hanging space, then the words from the right: " +
            show(clustersOf(p, first)));
  check(first.width_px == 45.0F && first.hang_width_px == 5.0F && first.x_offset_px == 0.0F,
        "line 1: ink 45, the hanging space (5) at the left, ink right aligned at 50: offset 0");
  check(last.width_px == 20.0F && last.hang_width_px == 0.0F && last.x_offset_px == 30.0F,
        "line 3: one word, right aligned at 30");
  // Positions: the first word's alef (cluster 0) ends at the right edge of the box, 50.
  if (check(p.placed.size() == 14, "14 placements")) {
    check(p.placed[0].x == 0.0F && p.placed[1].x == 5.0F && p.placed[5].x == 40.0F,
          "line 1: the hanging space at 0, the second word from 5, the first word's alef at 40");
    check(p.placed[5].glyph.glyph.value == fx::glyph_f, "that glyph is the alef (7)");
    check(p.placed[12].x == 30.0F && p.placed[13].x == 40.0F, "line 3: bet at 30, alef at 40");
  }
}

// A left to right paragraph with a right to left piece that wraps: "CD alef-bet alef-bet alef-bet
// ED". The space after the third word lies between right to left and left to right text: level 0.
void ltrParagraph(Env &env) {
  const std::string word = kAlef + kBet;
  const std::string text = "CD " + word + " " + word + " " + word + " ED";
  const Pipeline p = run(env, text, icu::ParagraphDirection::auto_first_strong, 60.0F,
                         asset::BidiAlignment::start);
  if (!check(p.ok && p.layout.lines.size() == 3, "three lines"))
    return;
  check(p.paragraphs.size() == 1 && p.paragraphs[0].base_level == 0,
        "the paragraph is left to right (first strong character C)");
  // Bytes: C0 D1 sp2, alef3 bet5 sp7, alef8 bet10 sp12, alef13 bet15 sp17, E18 D19.
  const auto line_clusters = [&](std::size_t line) { return clustersOf(p, p.layout.lines[line]); };
  check(line_clusters(0) == std::vector<std::uint32_t>({0, 1, 2, 5, 3, 7}),
        "line 1: CD, space, the first word reversed (bet alef), then its hanging space (level 0 by "
        "rule L1): " +
            show(line_clusters(0)));
  check(line_clusters(1) == std::vector<std::uint32_t>({15, 13, 12, 10, 8, 17}),
        "line 2: the second and third word as one right to left sequence, then the space: " +
            show(line_clusters(1)));
  check(line_clusters(2) == std::vector<std::uint32_t>({18, 19}), "line 3: ED");
  const asset::BidiLine &first = p.layout.lines[0];
  // The space after the first word (byte 7) is level 1 inside the run, level 0 after L1: a
  // segment of its own at the right of the line, hanging.
  check(first.segments.size() == 3 && first.segments[0].level == 0 &&
            first.segments[1].level == 1 && first.segments[2].level == 0 &&
            first.hang_width_px == 5.0F && first.width_px == 45.0F,
        "line 1: segments of levels 0 1 0, ink 45, a hanging space of 5");
  // The line is left aligned (start, level 0): the ink starts at the box edge.
  check(first.x_offset_px == 0.0F && p.layout.lines[1].x_offset_px == 0.0F, "left aligned");
  // The placements are in visual order, line after line: line 1 has six glyphs.
  if (check(p.placed.size() == p.shaped.glyphs.size(), "every glyph is placed once")) {
    check(p.placed[0].x == 0.0F && p.placed[1].x == 10.0F && p.placed[2].x == 20.0F &&
              p.placed[3].x == 25.0F && p.placed[4].x == 35.0F && p.placed[5].x == 45.0F,
          "line 1 glyphs at 0, 10, 20 (space), 25 (bet), 35 (alef), 45 (the hanging space)");
    check(p.placed[3].glyph.glyph.value == fx::glyph_g &&
              p.placed[4].glyph.glyph.value == fx::glyph_f,
          "bet (8) then alef (7): the word is shown reversed");
  }
}

// The text is not changed by a paragraph separator: two paragraphs of different directions.
void twoParagraphs(Env &env) {
  const std::string text = "CD\n" + kAlef + kBet;
  const Pipeline p = run(env, text, icu::ParagraphDirection::auto_first_strong, 100.0F,
                         asset::BidiAlignment::start);
  if (!check(p.ok && p.paragraphs.size() == 2 && p.layout.lines.size() == 2, "two lines"))
    return;
  // auto_first_strong decides per paragraph: the second starts with alef, level 1; with `start`
  // alignment its line is at the right edge, the first at the left.
  check(p.paragraphs[0].base_level == 0 && p.paragraphs[1].base_level == 1,
        "paragraph levels 0 and 1");
  check(p.layout.lines[0].x_offset_px == 0.0F && p.layout.lines[1].x_offset_px == 80.0F &&
            p.layout.lines[1].paragraph_level == 1,
        "start alignment: the Hebrew paragraph is at the right edge (100 - 20)");
}

} // namespace

int main() {
  try {
    Env env;
    mirroring(env);
    rtlParagraph(env);
    ltrParagraph(env);
    twoParagraphs(env);
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: exception %s\n", test_name, error.what());
    return 1;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d checks failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: bidi_layout=PASS\n", test_name);
  return 0;
}
