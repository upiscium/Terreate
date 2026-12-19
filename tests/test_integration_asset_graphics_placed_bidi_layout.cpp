// #560 part 2: placeBidiLayout, the glue from an asset::BidiTextLayout (lines of visually ordered
// segments of a ShapeResult) to GlyphPlacement values. CPU only: no Vulkan, no font file. The
// ShapeResults and layouts are built by hand (bidi_layout_fixture.hpp, text_layout_fixture.hpp: at
// 10 px per em a letter is 5 px, a space 2.5 px, font 1 has ascent 8, descent 2, gap 1), so every
// expected number was computed by hand from the rules of shaped_placement.hpp and
// text_bidi_layout.hpp. A glyph id is the code point; the letters A..Z of the proxies are Hebrew.
#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include "bidi_layout_fixture.hpp"
#include "text_layout_fixture.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;
namespace fx = text_layout_fixture;
namespace bl = bidi_layout_fixture;

const char *test_name = "integration.asset_graphics.placed_bidi_layout";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename E> bool hasCode(const terreate::Result<T> &result, E code) {
  return !result.has_value() && result.error().code() == make_error_code(code);
}

constexpr std::array<std::uint8_t, 4> kColor{10, 20, 30, 255};
constexpr float kEm = 10.0F;

const asset::FontSet &fonts() {
  static const asset::FontSet set = fx::makeSet();
  return set;
}

asset::BidiLayoutOptions bidiOptions(float width, asset::BidiAlignment alignment) {
  return {width, alignment, kEm, asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, 100};
}

asset::BidiTextLayout bidiLayoutOf(const bl::Built &built, std::uint8_t paragraph_level,
                                   float width, asset::BidiAlignment alignment) {
  const auto layout =
      asset::layoutBidiLines(built.shaped, built.text, asset::Utf8Policy::error,
                             bl::oneParagraph(built, paragraph_level), bl::simpleBreaks(built.text),
                             fonts(), bidiOptions(width, alignment), asset::defaultShapeLimits());
  if (!layout) {
    check(false, "the layout of '" + built.text + "' succeeds");
    return {};
  }
  return *layout;
}

ag::PlaceLayoutOptions placeOptions(float x, float y,
                                    ag::PenRounding rounding = ag::PenRounding::none) {
  return {ag::LayoutOrigin{x, y}, kColor, rounding};
}

struct Expected {
  std::uint32_t glyph;
  float x;
  float y;
};

bool matches(const std::vector<ag::GlyphPlacement> &placed, const std::vector<Expected> &expected,
             const std::string &what) {
  if (!check(placed.size() == expected.size(), what + ": " + std::to_string(placed.size()) +
                                                   " placements, expected " +
                                                   std::to_string(expected.size())))
    return false;
  bool same = true;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    const ag::GlyphPlacement &p = placed[i];
    if (p.glyph.glyph.value != expected[i].glyph || p.x != expected[i].x || p.y != expected[i].y ||
        p.em_pixels != kEm || p.color != kColor) {
      same = false;
      std::fprintf(stderr,
                   "%s: %s: placement %zu is glyph %u at (%g, %g), expected glyph %u at (%g, %g)\n",
                   test_name, what.c_str(), i, p.glyph.glyph.value, static_cast<double>(p.x),
                   static_cast<double>(p.y), expected[i].glyph, static_cast<double>(expected[i].x),
                   static_cast<double>(expected[i].y));
    }
  }
  return check(same, what);
}

std::uint32_t id(char proxy) { return static_cast<std::uint32_t>(bl::fromProxy(proxy)); }

// ---- Hand-computed placements ------------------------------------------------------------------

// An ltr paragraph "ab ABC cd": the rtl run's glyphs are visual (C B A), the segments in order.
void mixedLine() {
  const bl::Built built = bl::build({{"ab ", 0}, {"ABC", 1}, {" cd", 0}});
  const asset::BidiTextLayout layout =
      bidiLayoutOf(built, 0, asset::kNoWrap, asset::BidiAlignment::left);
  std::vector<ag::GlyphPlacement> out;
  const auto placed =
      ag::placeBidiLayout(built.shaped, layout, fonts(), placeOptions(100.0F, 50.0F), out);
  if (!check(placed.has_value(), "placeBidiLayout succeeds"))
    return;
  matches(out,
          {{id('a'), 100.0F, 58.0F},
           {id('b'), 105.0F, 58.0F},
           {id(' '), 110.0F, 58.0F},
           {id('C'), 112.5F, 58.0F},
           {id('B'), 117.5F, 58.0F},
           {id('A'), 122.5F, 58.0F},
           {id(' '), 127.5F, 58.0F},
           {id('c'), 130.0F, 58.0F},
           {id('d'), 135.0F, 58.0F}},
          "an ltr paragraph with an rtl run");
}

// An rtl paragraph, one rtl run broken into two lines. Line 1 holds the glyph TAIL of the run
// (the logically first words), its hanging space is drawn at the left edge of the line.
void brokenRtlRun() {
  const bl::Built built = bl::build({{"ABC DEF GHI JKL", 1}});
  const asset::BidiTextLayout layout = bidiLayoutOf(built, 1, 35.0F, asset::BidiAlignment::start);
  std::vector<ag::GlyphPlacement> out;
  const auto placed =
      ag::placeBidiLayout(built.shaped, layout, fonts(), placeOptions(0.0F, 0.0F), out);
  if (!check(placed.has_value(), "placeBidiLayout succeeds (rtl)"))
    return;
  // Line 1 (baseline 8): the space at 0 (hanging), then F E D at 2.5, 7.5, 12.5, the space at 17.5
  // and C B A at 20, 25, 30. Line 2 (baseline 19, offset 2.5): L K J, space, I H G.
  matches(out,
          {{id(' '), 0.0F, 8.0F},
           {id('F'), 2.5F, 8.0F},
           {id('E'), 7.5F, 8.0F},
           {id('D'), 12.5F, 8.0F},
           {id(' '), 17.5F, 8.0F},
           {id('C'), 20.0F, 8.0F},
           {id('B'), 25.0F, 8.0F},
           {id('A'), 30.0F, 8.0F},
           {id('L'), 2.5F, 19.0F},
           {id('K'), 7.5F, 19.0F},
           {id('J'), 12.5F, 19.0F},
           {id(' '), 17.5F, 19.0F},
           {id('I'), 20.0F, 19.0F},
           {id('H'), 25.0F, 19.0F},
           {id('G'), 30.0F, 19.0F}},
          "an rtl run broken into two lines");
  // The same with rounding: x and y to whole pixels, half up (2.5 -> 3, 7.5 -> 8, 12.5 -> 13).
  std::vector<ag::GlyphPlacement> rounded;
  const auto done =
      ag::placeBidiLayout(built.shaped, layout, fonts(),
                          placeOptions(0.25F, 0.0F, ag::PenRounding::round_pen_to_pixel), rounded);
  if (check(done.has_value() && rounded.size() == 15, "rounded placement succeeds")) {
    check(rounded[1].x == 3.0F && rounded[2].x == 8.0F && rounded[3].x == 13.0F &&
              rounded[0].x == 0.0F && rounded[0].y == 8.0F,
          "round_pen_to_pixel rounds the final position half up");
  }
}

// A pure ltr text gives the placements of placeLayout, exactly: the maths is the same.
void sameAsPlaceLayout() {
  fx::Lcg rng(0xb1d1ULL);
  std::size_t compared = 0;
  for (int c = 0; c < 400; ++c) {
    const fx::Sample sample = fx::randomSample(rng);
    const float width =
        (rng.below(4) == 0) ? asset::kNoWrap : 10.0F + static_cast<float>(rng.below(60));
    const std::uint32_t pick = rng.below(3);
    const asset::TextAlignment alignment = pick == 0   ? asset::TextAlignment::left
                                           : pick == 1 ? asset::TextAlignment::center
                                                       : asset::TextAlignment::right;
    const asset::BidiAlignment bidi_alignment = pick == 0   ? asset::BidiAlignment::left
                                                : pick == 1 ? asset::BidiAlignment::center
                                                            : asset::BidiAlignment::right;
    const auto breaks = bl::simpleBreaks(sample.text);
    const auto plain = asset::layoutLines(sample.shaped, breaks, fonts(),
                                          asset::LayoutOptions(width, alignment, kEm,
                                                               asset::LineHeight::fromFonts(),
                                                               asset::OverflowPolicy::allow, 1000),
                                          asset::defaultShapeLimits());
    const std::vector<asset::BidiParagraph> paragraphs{
        {0, static_cast<std::uint32_t>(sample.text.size()), 0}};
    const auto bidi = asset::layoutBidiLines(
        sample.shaped, sample.text, asset::Utf8Policy::error, paragraphs, breaks, fonts(),
        asset::BidiLayoutOptions(width, bidi_alignment, kEm, asset::LineHeight::fromFonts(),
                                 asset::OverflowPolicy::allow, 1000),
        asset::defaultShapeLimits());
    if (!check(plain.has_value() && bidi.has_value(), "both layouts succeed")) {
      continue;
    }
    for (const ag::PenRounding rounding :
         {ag::PenRounding::none, ag::PenRounding::round_pen_to_pixel}) {
      std::vector<ag::GlyphPlacement> a;
      std::vector<ag::GlyphPlacement> b;
      const auto first =
          ag::placeLayout(sample.shaped, *plain, fonts(), placeOptions(3.5F, 7.25F, rounding), a);
      const auto second = ag::placeBidiLayout(sample.shaped, *bidi, fonts(),
                                              placeOptions(3.5F, 7.25F, rounding), b);
      if (!check(first.has_value() && second.has_value(), "both placements succeed"))
        continue;
      bool same = a.size() == b.size();
      for (std::size_t i = 0; i < a.size() && same; ++i)
        same = a[i].glyph == b[i].glyph && a[i].x == b[i].x && a[i].y == b[i].y &&
               a[i].em_pixels == b[i].em_pixels && a[i].color == b[i].color;
      check(same,
            "sample " + std::to_string(c) + ": placeBidiLayout equals placeLayout for ltr text");
      compared += a.size();
    }
  }
  check(compared > 1000, "the equivalence test placed glyphs");
}

void appendAndEmpty() {
  const bl::Built built = bl::build({{"AB", 1}});
  const asset::BidiTextLayout layout = bidiLayoutOf(built, 1, 50.0F, asset::BidiAlignment::start);
  std::vector<ag::GlyphPlacement> out(1);
  out[0].x = 99.0F;
  check(ag::placeBidiLayout(built.shaped, layout, fonts(), placeOptions(0.0F, 0.0F), out)
                .has_value() &&
            out.size() == 3 && out[0].x == 99.0F,
        "placements are appended after the existing ones");
  std::vector<ag::GlyphPlacement> none;
  const auto empty = asset::layoutBidiLines(
      asset::ShapeResult{}, "", asset::Utf8Policy::error, {}, {}, fonts(),
      bidiOptions(50.0F, asset::BidiAlignment::start), asset::defaultShapeLimits());
  check(
      empty.has_value() &&
          ag::placeBidiLayout(asset::ShapeResult{}, *empty, fonts(), placeOptions(0.0F, 0.0F), none)
              .has_value() &&
          none.empty(),
      "an empty layout appends nothing");
}

// ---- Errors: nothing is appended, whatever fails
// -------------------------------------------------

void failures_() {
  const bl::Built built = bl::build({{"AB", 1}, {"cd", 2}});
  const asset::BidiTextLayout good = bidiLayoutOf(built, 1, 50.0F, asset::BidiAlignment::start);
  std::vector<ag::GlyphPlacement> out(2);
  const auto fails = [&](const asset::BidiTextLayout &layout, const ag::PlaceLayoutOptions &options,
                         auto code, const std::string &what) {
    const std::size_t before = out.size();
    const auto result = ag::placeBidiLayout(built.shaped, layout, fonts(), options, out);
    check(hasCode(result, code) && out.size() == before, what);
  };
  fails(good, placeOptions(std::nanf(""), 0.0F), ag::GlyphInstanceError::invalid_placement,
        "a NaN origin");
  fails(good,
        ag::PlaceLayoutOptions(ag::LayoutOrigin{0.0F, 0.0F}, kColor,
                               bl::invalidEnum<ag::PenRounding>(0)),
        ag::GlyphInstanceError::invalid_options, "a rounding that is not an enumerator");
  asset::BidiTextLayout bad = good;
  bad.em_pixels = 0.0F;
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout, "em 0");
  bad = good;
  bad.lines[0].segments.clear();
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout,
        "a line without a segment");
  bad = good;
  bad.lines[0].segments[0].run = 7;
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout,
        "a segment of a run that does not exist");
  bad = good;
  bad.lines[0].segments[0].glyph_end = bad.lines[0].segments[0].glyph_begin;
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout,
        "an empty segment");
  bad = good;
  bad.lines[0].segments[0].glyph_end += 100;
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout,
        "a segment beyond the glyph range of its run");
  bad = good;
  bad.lines[0].x_offset_px = std::numeric_limits<float>::infinity();
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout,
        "an offset that is not finite");
  // A run whose font is not in the set: nothing is written.
  std::vector<ag::GlyphPlacement> kept;
  const auto unknown =
      ag::placeBidiLayout(built.shaped, good, asset::FontSet{}, placeOptions(0.0F, 0.0F), kept);
  bad = good;
  bad.lines.push_back(good.lines[0]);
  bad.lines.push_back(good.lines[0]);
  fails(bad, placeOptions(0.0F, 0.0F), asset::TextShapeError::invalid_text_layout,
        "segments that name more glyphs than the result has");
  check(hasCode(unknown, asset::TextShapeError::unknown_font) && kept.empty(),
        "a font that is not in the set");
  // A failure after some glyphs were placed (a glyph with a negative advance in the second
  // segment): the output is as it was.
  bl::Built broken = bl::build({{"AB", 1}, {"cd", 2}});
  broken.shaped.glyphs[3].x_advance = -1;
  const asset::BidiTextLayout broken_layout =
      bidiLayoutOf(bl::build({{"AB", 1}, {"cd", 2}}), 1, 50.0F, asset::BidiAlignment::start);
  std::vector<ag::GlyphPlacement> partial(1);
  const auto result =
      ag::placeBidiLayout(broken.shaped, broken_layout, fonts(), placeOptions(0.0F, 0.0F), partial);
  check(hasCode(result, asset::TextShapeError::invalid_shape_result) && partial.size() == 1,
        "a failure midway leaves the output unchanged (strong guarantee)");
}

// ---- Determinism: a golden hash of placements
// ------------------------------------------------------

std::uint64_t goldenHash() {
  fx::Fnv1a hash;
  struct Case {
    std::vector<bl::Piece> pieces;
    std::uint8_t paragraph;
    float width;
    asset::BidiAlignment alignment;
  };
  const std::vector<Case> cases{
      {{{"ab ", 0}, {"ABC DEF", 1}, {" cd", 0}}, 0, 40.0F, asset::BidiAlignment::left},
      {{{"ABC ", 1}, {"ab", 2}, {" DEF", 1}}, 1, 17.3F, asset::BidiAlignment::start},
      {{{"AB ", 1}, {"123", 2}, {" CD EF GH", 1}}, 1, 23.7F, asset::BidiAlignment::center},
      {{{"ABCDEFGHI", 1}}, 1, 21.1F, asset::BidiAlignment::end},
  };
  std::size_t placed = 0;
  for (const Case &item : cases) {
    const bl::Built built = bl::build(item.pieces);
    const asset::BidiTextLayout layout =
        bidiLayoutOf(built, item.paragraph, item.width, item.alignment);
    for (const ag::PenRounding rounding :
         {ag::PenRounding::none, ag::PenRounding::round_pen_to_pixel}) {
      std::vector<ag::GlyphPlacement> out;
      if (!check(ag::placeBidiLayout(built.shaped, layout, fonts(),
                                     placeOptions(1.1F, 2.2F, rounding), out)
                     .has_value(),
                 "the golden placement succeeds"))
        continue;
      placed += out.size();
      for (const ag::GlyphPlacement &p : out) {
        hash.addValue(p.glyph.font.value);
        hash.addValue(p.glyph.glyph.value);
        hash.addValue(p.x);
        hash.addValue(p.y);
        hash.addValue(p.em_pixels);
      }
    }
  }
  hash.addValue(placed);
  return hash.value();
}

constexpr std::uint64_t kGoldenHash = 0xc6545e2b55754782ULL;

void golden() {
  const std::uint64_t hash = goldenHash();
  std::printf("%s: golden-hash=0x%016llx\n", test_name, static_cast<unsigned long long>(hash));
  check(hash == kGoldenHash, "the golden hash of the bidi layouts and placements");
}

} // namespace

int main() {
  mixedLine();
  brokenRtlRun();
  sameAsPlaceLayout();
  appendAndEmpty();
  failures_();
  golden();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: placed_bidi_layout=PASS\n", test_name);
  return EXIT_SUCCESS;
}
