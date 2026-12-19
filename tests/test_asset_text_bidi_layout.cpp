// #560 part 2: layoutBidiLines (text_bidi_layout.hpp). This test links Terreate::Asset alone and
// needs no font file and no bidi stage: the ShapeResults are built by hand (a glyph per code point,
// a right to left run in reverse, visual order with decreasing clusters, as a shaper writes it),
// the levels and paragraphs are written in the test, and every expected number was worked out by
// hand from the rules of text_bidi_layout.hpp. The fonts are those of text_layout_fixture.hpp (at
// 10 pixels per em: a letter 5 px, a space 2.5 px, a line terminator or tab 6 px, ascent 8,
// descent 2, gap 1).
//
// In the hand-written cases the letters A..Z stand for Hebrew letters (U+05D0 + the letter's
// index, two bytes each in UTF-8), a..z are Latin letters, `_` is printed for a space and `$` for
// a line terminator; "visual" strings list the glyphs of a line left to right.
#include <terreate/asset/text_bidi_layout.hpp>

#include "bidi_layout_fixture.hpp"
#include "text_layout_fixture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;
namespace fx = text_layout_fixture;
using namespace bidi_layout_fixture;

const char *test_name = "asset.text_bidi_layout";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename E> bool hasCode(const terreate::Result<T> &result, E error) {
  return !result && result.error().code() == make_error_code(error);
}

constexpr float kEm = 10.0F;
const FontSet &fonts() {
  static const FontSet set = fx::makeSet();
  return set;
}

BidiLayoutOptions options(float width, BidiAlignment alignment = BidiAlignment::left) {
  return BidiLayoutOptions(width, alignment, kEm, LineHeight::fromFonts(), OverflowPolicy::allow,
                           64);
}

terreate::Result<BidiTextLayout> layoutOf(const Built &built,
                                          const std::vector<BidiParagraph> &paragraphs,
                                          const std::vector<BreakOpportunity> &breaks,
                                          const BidiLayoutOptions &opts) {
  return layoutBidiLines(built.shaped, built.text, Utf8Policy::error, paragraphs, breaks, fonts(),
                         opts, defaultShapeLimits());
}

std::string visual(const BidiLine &line, const Built &built) {
  std::string out;
  for (const LineSegment &segment : line.segments)
    for (std::uint32_t g = segment.glyph_begin; g < segment.glyph_end; ++g)
      out.push_back(toProxy(static_cast<char32_t>(built.shaped.glyphs[g].glyph.glyph.value)));
  return out;
}

std::string levelsOf(const BidiLine &line) {
  std::string out;
  for (const LineSegment &segment : line.segments)
    out += std::to_string(segment.level) + " ";
  return out;
}

// ---- Hand-written cases -------------------------------------------------------------------------

void mixedParagraphs() {
  {
    // ltr paragraph: "ab ABC cd", the Hebrew letters level 1: the rtl run alone reverses itself.
    const Built built = build({{"ab ", 0}, {"ABC", 1}, {" cd", 0}});
    const auto layout = layoutOf(built, oneParagraph(built, 0), {}, options(kNoWrap));
    if (check(layout.has_value() && layout->lines.size() == 1, "ltr paragraph: one line")) {
      const BidiLine &line = layout->lines[0];
      check(visual(line, built) == "ab_CBA_cd",
            "ltr paragraph: visual ab_CBA_cd, got " + visual(line, built));
      check(line.segments.size() == 3 && line.paragraph_level == 0, "three segments, level 0");
      check(line.width_px == 40.0F && line.hang_width_px == 0.0F && line.x_offset_px == 0.0F,
            "width 40 (8 letters, 2 spaces: 35+5), no hang, offset 0");
      check(line.segments[0].x_px == 0.0F && line.segments[0].width_px == 12.5F &&
                line.segments[1].x_px == 12.5F && line.segments[1].width_px == 15.0F &&
                line.segments[2].x_px == 27.5F && line.segments[2].width_px == 12.5F,
            "segment positions 0, 12.5, 27.5");
    }
  }
  {
    // rtl paragraph: "ABC ab DEF": the Latin run is level 2.
    const Built built = build({{"ABC ", 1}, {"ab", 2}, {" DEF", 1}});
    const auto layout = layoutOf(built, oneParagraph(built, 1), {}, options(kNoWrap));
    if (check(layout.has_value() && layout->lines.size() == 1, "rtl paragraph: one line")) {
      const BidiLine &line = layout->lines[0];
      check(visual(line, built) == "FED_ab_CBA",
            "rtl paragraph: visual FED_ab_CBA, got " + visual(line, built));
      check(levelsOf(line) == "1 2 1 ", "levels 1 2 1, got " + levelsOf(line));
      check(line.segments[0].run == 2 && line.segments[1].run == 1 && line.segments[2].run == 0,
            "the runs are in reverse order");
    }
  }
  {
    // rtl paragraph with numbers: level 2 digits between Hebrew words.
    const Built built = build({{"AB ", 1}, {"123", 2}, {" CD", 1}});
    const auto layout = layoutOf(built, oneParagraph(built, 1), {}, options(kNoWrap));
    if (check(layout.has_value() && layout->lines.size() == 1, "numbers: one line"))
      check(visual(layout->lines[0], built) == "DC_123_BA",
            "numbers stay left to right inside the rtl line: " + visual(layout->lines[0], built));
  }
  {
    // Three levels: level 3 inside level 2 inside level 1.
    const Built built = build({{"A", 1}, {"b", 2}, {"CD", 3}, {"e", 2}, {"F", 1}});
    const auto layout = layoutOf(built, oneParagraph(built, 1), {}, options(kNoWrap));
    if (check(layout.has_value(), "levels 1 2 3 2 1")) {
      // Logical A b CD e F: k=3 reverses (CD) alone, k=2 reverses (b CD e), k=1 reverses all.
      // After k=3 and k=2: A e CD b F; after k=1: F b CD e A; the glyphs of the level 3 run are DC.
      check(visual(layout->lines[0], built) == "FbDCeA",
            "three levels: " + visual(layout->lines[0], built));
    }
  }
}

// Breaking INSIDE a right to left run: the first line holds the first words, which are the glyph
// TAIL of the run.
void breakInsideRtlRun() {
  {
    const Built built = build({{"ABC DEF GHI JKL", 1}});
    const auto breaks = simpleBreaks(built.text);
    const auto layout =
        layoutOf(built, oneParagraph(built, 1), breaks, options(35.0F, BidiAlignment::start));
    if (check(layout.has_value() && layout->lines.size() == 2, "rtl run: two lines")) {
      const BidiLine &first = layout->lines[0];
      const BidiLine &second = layout->lines[1];
      check(visual(first, built) == "_FED_CBA", "line 1: _FED_CBA, got " + visual(first, built));
      check(visual(second, built) == "LKJ_IHG", "line 2: LKJ_IHG, got " + visual(second, built));
      check(first.segments.size() == 1 && first.segments[0].glyph_begin == 7 &&
                first.segments[0].glyph_end == 15,
            "line 1 is the glyph tail [7, 15)");
      check(second.segments.size() == 1 && second.segments[0].glyph_begin == 0 &&
                second.segments[0].glyph_end == 7,
            "line 2 is the glyph head [0, 7)");
      // Ink "ABC DEF" is 32.5 wide; its trailing space (2.5) hangs at the LEFT (level 1).
      check(first.width_px == 32.5F && first.hang_width_px == 2.5F,
            "line 1: width 32.5 without the hanging space, hang 2.5");
      check(first.x_offset_px == 0.0F,
            "line 1: ink aligned to the right (start) at 2.5, the hang at 0: offset 0");
      check(second.width_px == 32.5F && second.hang_width_px == 0.0F && second.x_offset_px == 2.5F,
            "line 2: width 32.5, no hang, offset 2.5");
      check(first.baseline_y_px == 8.0F && second.baseline_y_px == 19.0F, "baselines 8 and 19");
      check(first.text_begin == 0 && first.text_end == 14 && second.text_begin == 14 &&
                second.text_end == 27,
            "text ranges");
    }
  }
  {
    // An ltr paragraph with an rtl run broken inside: "ab ABC DEF cd".
    const Built built = build({{"ab ", 0}, {"ABC DEF", 1}, {" cd", 0}});
    const auto breaks = simpleBreaks(built.text);
    const auto layout = layoutOf(built, oneParagraph(built, 0), breaks, options(40.0F));
    if (check(layout.has_value() && layout->lines.size() == 2, "ltr paragraph: two lines")) {
      const BidiLine &first = layout->lines[0];
      const BidiLine &second = layout->lines[1];
      check(visual(first, built) == "ab_CBA_", "line 1: ab_CBA_, got " + visual(first, built));
      check(visual(second, built) == "FED_cd", "line 2: FED_cd, got " + visual(second, built));
      // The space after ABC is level 1 inside the rtl run and ends the line: rule L1 makes it
      // level 0, a segment of its own (the parity differs from the run's).
      check(levelsOf(first) == "0 1 0 ", "line 1 levels 0 1 0, got " + levelsOf(first));
      check(first.segments.size() == 3 && first.segments[1].run == 1 &&
                first.segments[1].glyph_begin == 7 && first.segments[1].glyph_end == 10 &&
                first.segments[2].run == 1 && first.segments[2].glyph_begin == 6 &&
                first.segments[2].glyph_end == 7,
            "the rtl run (glyphs 3..9) tail [7, 10) then the space [6, 7)");
      check(first.width_px == 27.5F && first.hang_width_px == 2.5F && first.x_offset_px == 0.0F,
            "line 1: ink 27.5, the space hangs on the right");
      check(levelsOf(second) == "1 0 ", "line 2 levels 1 0, got " + levelsOf(second));
    }
  }
  {
    // An ill-formed break list entry inside a cluster (a ligature) is ignored: B and C are one
    // glyph (cluster at B). Offsets: A 0, B 2, C 4.
    Built built = build({{"ABC", 1}});
    // glyphs (visual): C B A -> merge C and B into one glyph with the cluster of B.
    ShapedGlyph ligature = built.shaped.glyphs[0];
    ligature.glyph.glyph = GlyphId{0x1000};
    ligature.x_advance = 1000;
    ligature.cluster = 2;
    built.shaped.glyphs = {ligature, built.shaped.glyphs[2]};
    built.shaped.runs[0].glyph_end = 2;
    const std::vector<BreakOpportunity> breaks{{2, BreakKind::optional, 2},
                                               {4, BreakKind::optional, 4}};
    const auto layout = layoutOf(built, oneParagraph(built, 1), breaks, options(6.0F));
    if (check(layout.has_value() && layout->lines.size() == 2,
              "a break inside a ligature is ignored: A | ligature, two lines")) {
      check(layout->lines[0].segments[0].glyph_begin == 1 &&
                layout->lines[0].segments[0].glyph_end == 2,
            "line 1 is A (glyph 1)");
      check(layout->lines[1].segments[0].glyph_begin == 0 &&
                layout->lines[1].segments[0].glyph_end == 1 && layout->lines[1].width_px == 10.0F,
            "line 2 is the ligature (overflow, wider than 6)");
    }
  }
}

void mandatoryBreakInsideRtlRun() {
  const Built built = build({{"AB\nCD", 1}});
  const auto breaks = simpleBreaks(built.text);
  // The old function refuses: a mandatory break inside an rtl run.
  const auto old = layoutLines(built.shaped, breaks, fonts(),
                               LayoutOptions(kNoWrap, TextAlignment::left, kEm,
                                             LineHeight::fromFonts(), OverflowPolicy::allow, 8),
                               defaultShapeLimits());
  check(hasCode(old, TextShapeError::invalid_break_opportunity),
        "layoutLines: a mandatory break inside an rtl run is invalid_break_opportunity");
  const auto layout =
      layoutOf(built, oneParagraph(built, 1), breaks, options(30.0F, BidiAlignment::start));
  if (check(layout.has_value() && layout->lines.size() == 2, "layoutBidiLines: two lines")) {
    check(visual(layout->lines[0], built) == "$BA",
          "line 1: the terminator hangs at the left: $BA, got " + visual(layout->lines[0], built));
    check(visual(layout->lines[1], built) == "DC", "line 2: DC");
    // ink "AB" = 10, terminator hang 6: start (right) alignment in 30: ink at 20, offset 14.
    check(layout->lines[0].width_px == 10.0F && layout->lines[0].hang_width_px == 6.0F &&
              layout->lines[0].x_offset_px == 14.0F,
          "line 1: ink 10, hang 6, offset 14");
  }
}

void emergencyBreakInsideRtlRun() {
  const Built built = build({{"ABCDEFGHI", 1}});
  const auto layout = layoutOf(built, oneParagraph(built, 1), {}, options(20.0F));
  if (check(layout.has_value() && layout->lines.size() == 3, "emergency: three lines")) {
    check(visual(layout->lines[0], built) == "DCBA", "line 1: DCBA");
    check(visual(layout->lines[1], built) == "HGFE", "line 2: HGFE");
    check(visual(layout->lines[2], built) == "I", "line 3: I");
    check(layout->lines[0].segments[0].glyph_begin == 5 &&
              layout->lines[1].segments[0].glyph_begin == 1,
          "glyph ranges [5, 9) and [1, 5)");
  }
}

void ruleL1() {
  {
    // rtl paragraph: "AB " then "ab" and a space at level 2. The final space (level 2) is
    // trailing white space: L1 makes it level 1, so it moves to the far left.
    const Built built = build({{"AB ", 1}, {"ab ", 2}});
    const auto layout = layoutOf(built, oneParagraph(built, 1), {}, options(kNoWrap));
    if (check(layout.has_value(), "L1 trailing space")) {
      const BidiLine &line = layout->lines[0];
      check(visual(line, built) == "_ab_BA", "L1: _ab_BA, got " + visual(line, built));
      check(levelsOf(line) == "1 2 1 ", "levels 1 2 1, got " + levelsOf(line));
    }
  }
  {
    // A tab in the middle: the white space before it and the tab take the paragraph level.
    // ltr paragraph (level 0): "A" 1, " " 1, tab 1, "B" 1: the space and the tab are reset.
    const Built built = build({{"A \tB", 1}});
    const auto layout = layoutOf(built, oneParagraph(built, 0), {}, options(kNoWrap));
    if (check(layout.has_value(), "L1 before a tab")) {
      const BidiLine &line = layout->lines[0];
      check(levelsOf(line) == "1 0 0 1 ",
            "levels: A 1, space 0, tab 0, B 1; got " + levelsOf(line));
      check(visual(line, built) == "A"
                                   "_$"
                                   "B",
            "visual A_$B, got " + visual(line, built));
    }
  }
  {
    // White space in the middle of the line (not before a separator) keeps its level.
    const Built built = build({{"A B", 1}});
    const auto layout = layoutOf(built, oneParagraph(built, 0), {}, options(kNoWrap));
    if (check(layout.has_value(), "L1 inner space"))
      check(levelsOf(layout->lines[0]) == "1 ", "an inner space keeps level 1");
  }
}

void alignment() {
  const Built rtl = build({{"AB", 1}});
  const Built ltr = build({{"ab", 0}});
  const auto check_offset = [](const Built &built, std::uint8_t paragraph, BidiAlignment value,
                               float expected, const std::string &what) {
    const auto layout = layoutOf(built, oneParagraph(built, paragraph), {}, options(50.0F, value));
    if (check(layout.has_value() && layout->lines.size() == 1, what))
      check(layout->lines[0].x_offset_px == expected,
            what + ": offset " + std::to_string(layout->lines[0].x_offset_px));
  };
  check_offset(rtl, 1, BidiAlignment::start, 40.0F, "rtl paragraph, start aligns right");
  check_offset(rtl, 1, BidiAlignment::end, 0.0F, "rtl paragraph, end aligns left");
  check_offset(rtl, 1, BidiAlignment::left, 0.0F, "rtl paragraph, left");
  check_offset(rtl, 1, BidiAlignment::right, 40.0F, "rtl paragraph, right");
  check_offset(rtl, 1, BidiAlignment::center, 20.0F, "rtl paragraph, center");
  check_offset(ltr, 0, BidiAlignment::start, 0.0F, "ltr paragraph, start aligns left");
  check_offset(ltr, 0, BidiAlignment::end, 40.0F, "ltr paragraph, end aligns right");
  check_offset(ltr, 0, BidiAlignment::center, 20.0F, "ltr paragraph, center");
  // No wrap: every alignment is 0.
  const auto no_wrap =
      layoutOf(rtl, oneParagraph(rtl, 1), {}, options(kNoWrap, BidiAlignment::start));
  check(no_wrap.has_value() && no_wrap->lines[0].x_offset_px == 0.0F, "kNoWrap: offset 0");
}

void hangSides() {
  {
    // ltr paragraph: the trailing space hangs at the right of the ink.
    const Built built = build({{"ab cd", 0}});
    const auto breaks = simpleBreaks(built.text);
    const auto layout = layoutOf(built, oneParagraph(built, 0), breaks, options(12.0F));
    if (check(layout.has_value() && layout->lines.size() == 2, "ltr hang: two lines")) {
      const BidiLine &line = layout->lines[0];
      check(visual(line, built) == "ab_" && line.width_px == 10.0F && line.hang_width_px == 2.5F &&
                line.x_offset_px == 0.0F,
            "ltr: ink 10, the space hangs at the right of it, offset 0");
      check(line.segments.size() == 1 && line.segments[0].width_px == 12.5F,
            "the segment holds the hanging glyph (12.5 px)");
    }
  }
  {
    // rtl paragraph, `end` alignment (left): the hang protrudes left of the box.
    const Built built = build({{"AB CD", 1}});
    const auto breaks = simpleBreaks(built.text);
    const auto layout =
        layoutOf(built, oneParagraph(built, 1), breaks, options(12.0F, BidiAlignment::end));
    if (check(layout.has_value() && layout->lines.size() == 2, "rtl end: two lines"))
      check(layout->lines[0].x_offset_px == -2.5F && layout->lines[0].hang_width_px == 2.5F,
            "rtl, end: the ink starts at 0, the hanging space lies at -2.5");
  }
}

void paragraphs() {
  const Built built = build({{"AB", 1}, {"ab", 0}});
  const std::vector<BidiParagraph> paras{{0, 4, 1}, {4, 6, 0}};
  const auto layout = layoutOf(built, paras, {}, options(kNoWrap));
  if (check(layout.has_value() && layout->lines.size() == 2, "two paragraphs make two lines")) {
    check(layout->lines[0].paragraph_level == 1 && layout->lines[1].paragraph_level == 0,
          "paragraph levels 1 and 0");
    check(visual(layout->lines[0], built) == "BA" && visual(layout->lines[1], built) == "ab",
          "lines BA and ab");
  }
  // An optional break at the paragraph end becomes mandatory; a hang range does not cross it.
  const std::vector<BreakOpportunity> breaks{{4, BreakKind::optional, 4}};
  const auto with_break = layoutOf(built, paras, breaks, options(kNoWrap));
  check(with_break.has_value() && with_break->lines.size() == 2 &&
            with_break->lines[0].hang_width_px == 0.0F,
        "an optional break at a paragraph end is a line end");
  // A paragraph boundary inside a cluster.
  Built crossing = build({{"ABC", 1}});
  crossing.shaped.glyphs = {crossing.shaped.glyphs[0], crossing.shaped.glyphs[2]};
  crossing.shaped.glyphs[0].cluster = 2; // one cluster of B and C: bytes 2..6
  crossing.shaped.runs[0].glyph_end = 2;
  const auto cross =
      layoutOf(crossing, std::vector<BidiParagraph>{{0, 4, 1}, {4, 6, 1}}, {}, options(kNoWrap));
  check(hasCode(cross, TextShapeError::invalid_run),
        "a cluster that crosses a paragraph boundary is invalid_run");
}

void emptyAndPositions() {
  const ShapeResult empty;
  const auto layout = layoutBidiLines(empty, "", Utf8Policy::error, {}, {}, fonts(),
                                      options(kNoWrap), defaultShapeLimits());
  check(layout.has_value() && layout->lines.empty() && layout->em_pixels == kEm &&
            layout->width_px == 0.0F && layout->height_px == 0.0F,
        "an empty result makes a layout without lines");
  check(hasCode(layoutBidiLines(empty, "a", Utf8Policy::error, {}, {}, fonts(), options(kNoWrap),
                                defaultShapeLimits()),
                TextShapeError::invalid_run),
        "an empty result with text but no paragraph is invalid_run");
  // Segment positions are the visual sums: the positions end at the width of the line.
  const Built built = build({{"ABC ", 1}, {"ab", 2}, {" DEF", 1}});
  const auto lines = layoutOf(built, oneParagraph(built, 1), {}, options(kNoWrap));
  if (check(lines.has_value(), "positions")) {
    const BidiLine &line = lines->lines[0];
    float end = 0.0F;
    for (const LineSegment &segment : line.segments) {
      check(segment.x_px == end, "each segment starts where the previous one ended");
      end = segment.x_px + segment.width_px;
    }
    check(end == line.width_px + line.hang_width_px, "the segments cover width + hang");
    check(lines->width_px == line.width_px && lines->height_px == 11.0F,
          "layout width and height (8 + 2 + 1)");
  }
}

void classTable() {
  check(bidiResetClass(U' ') == BidiResetClass::whitespace &&
            bidiResetClass(U'\t') == BidiResetClass::separator &&
            bidiResetClass(U'\n') == BidiResetClass::separator &&
            bidiResetClass(0x2029) == BidiResetClass::separator &&
            bidiResetClass(0x2066) == BidiResetClass::whitespace &&
            bidiResetClass(0x202A) == BidiResetClass::whitespace &&
            bidiResetClass(0x00AD) == BidiResetClass::whitespace &&
            bidiResetClass(0x200B) == BidiResetClass::whitespace &&
            bidiResetClass(0x00A0) == BidiResetClass::other &&
            bidiResetClass(U'a') == BidiResetClass::other &&
            bidiResetClass(0x05D0) == BidiResetClass::other &&
            bidiResetClass(0xE0100) == BidiResetClass::other &&
            bidiResetClass(0xE0001) == BidiResetClass::whitespace &&
            bidiResetClass(0x110000) == BidiResetClass::other,
        "bidiResetClass: spot values");
}

// ---- Error paths
// ---------------------------------------------------------------------------------

void errors() {
  const Built built = build({{"AB ", 1}, {"cd", 2}});
  const std::vector<BidiParagraph> paras = oneParagraph(built, 1);
  const auto ok = [&](const BidiLayoutOptions &opts) { return layoutOf(built, paras, {}, opts); };
  check(ok(options(20.0F)).has_value(), "the baseline of the error cases is valid");
  check(hasCode(ok(options(std::nanf(""))), TextShapeError::invalid_layout_options), "NaN width");
  check(hasCode(ok(options(0.0F)), TextShapeError::invalid_layout_options), "width 0");
  check(hasCode(ok(BidiLayoutOptions(20.0F, invalidEnum<BidiAlignment>(0), kEm,
                                     LineHeight::fromFonts(), OverflowPolicy::allow, 4)),
                TextShapeError::invalid_layout_options),
        "alignment 0");
  check(hasCode(ok(BidiLayoutOptions(20.0F, invalidEnum<BidiAlignment>(6), kEm,
                                     LineHeight::fromFonts(), OverflowPolicy::allow, 4)),
                TextShapeError::invalid_layout_options),
        "alignment 6");
  check(hasCode(ok(BidiLayoutOptions(20.0F, BidiAlignment::left, 0.0F, LineHeight::fromFonts(),
                                     OverflowPolicy::allow, 4)),
                TextShapeError::invalid_layout_options),
        "em 0");
  check(hasCode(ok(BidiLayoutOptions(20.0F, BidiAlignment::left, kEm, LineHeight::fromFonts(),
                                     OverflowPolicy::allow, 0)),
                TextShapeError::invalid_layout_options),
        "max_lines 0");
  check(hasCode(ok(BidiLayoutOptions(20.0F, BidiAlignment::left, kEm, LineHeight::fixedPx(-1.0F),
                                     OverflowPolicy::allow, 4)),
                TextShapeError::invalid_layout_options),
        "a negative fixed height");
  check(hasCode(ok(BidiLayoutOptions(20.0F, BidiAlignment::left, kEm, LineHeight::fromFonts(),
                                     invalidEnum<OverflowPolicy>(0), 4)),
                TextShapeError::invalid_layout_options),
        "overflow policy 0");
  // max_lines and overflow.
  check(hasCode(ok(BidiLayoutOptions(5.0F, BidiAlignment::left, kEm, LineHeight::fromFonts(),
                                     OverflowPolicy::allow, 2)),
                TextShapeError::limit_exceeded),
        "more lines than max_lines");
  check(hasCode(ok(BidiLayoutOptions(4.0F, BidiAlignment::left, kEm, LineHeight::fromFonts(),
                                     OverflowPolicy::error, 8)),
                TextShapeError::layout_overflow),
        "a cluster wider than the maximum with OverflowPolicy::error");
  // Paragraphs.
  const auto with_paragraphs = [&](const std::vector<BidiParagraph> &p) {
    return layoutOf(built, p, {}, options(kNoWrap));
  };
  const std::uint32_t size = static_cast<std::uint32_t>(built.text.size());
  check(hasCode(with_paragraphs({}), TextShapeError::invalid_run), "no paragraphs for a text");
  check(hasCode(with_paragraphs({{1, size, 1}}), TextShapeError::invalid_run),
        "the first paragraph does not start at 0");
  check(hasCode(with_paragraphs({{0, size - 1, 1}}), TextShapeError::invalid_run),
        "the paragraphs do not reach the end");
  check(hasCode(with_paragraphs({{0, 0, 1}, {0, size, 1}}), TextShapeError::invalid_run),
        "an empty paragraph");
  check(hasCode(with_paragraphs({{0, size, 2}}), TextShapeError::invalid_run),
        "a base level above 1");
  // Levels against the shaped text.
  const Built under = build({{"ab", 0}});
  check(hasCode(layoutOf(under, oneParagraph(under, 1), {}, options(kNoWrap)),
                TextShapeError::invalid_run),
        "a run of level 0 in a paragraph of level 1");
  Built parity = build({{"AB", 1}});
  parity.shaped.runs[0].bidi_level = 2;
  check(hasCode(layoutOf(parity, oneParagraph(parity, 0), {}, options(kNoWrap)),
                TextShapeError::invalid_run),
        "an rtl run with an even level");
  Built beyond = build({{"AB", 1}});
  beyond.shaped.runs[0].bidi_level = 127;
  check(hasCode(layoutOf(beyond, oneParagraph(beyond, 0), {}, options(kNoWrap)),
                TextShapeError::invalid_run),
        "a level above 125");
  // The run's text is outside the text.
  check(hasCode(layoutBidiLines(built.shaped, std::string_view(built.text).substr(0, 4),
                                Utf8Policy::error, std::vector<BidiParagraph>{{0, 4, 1}}, {},
                                fonts(), options(kNoWrap), defaultShapeLimits()),
                TextShapeError::invalid_run),
        "a run beyond the text");
  // Breaks.
  check(hasCode(layoutOf(built, paras, {{4, BreakKind::optional, 4}, {2, BreakKind::optional, 2}},
                         options(kNoWrap)),
                TextShapeError::invalid_break_opportunity),
        "unsorted breaks");
  check(hasCode(layoutOf(built, paras, {{4, invalidEnum<BreakKind>(0), 4}}, options(kNoWrap)),
                TextShapeError::invalid_break_opportunity),
        "a break kind that is not an enumerator");
  // A hanging cluster that rule L1 would not reset: hang_begin names the letters "cd".
  check(hasCode(layoutOf(built, paras, {{size, BreakKind::optional, 6}}, options(kNoWrap)),
                TextShapeError::invalid_break_opportunity),
        "hanging letters (not reset by L1) is invalid_break_opportunity");
  // The text.
  check(hasCode(layoutBidiLines(built.shaped, built.text, invalidEnum<Utf8Policy>(0), paras, {},
                                fonts(), options(kNoWrap), defaultShapeLimits()),
                TextShapeError::invalid_policy),
        "a Utf8Policy that is not an enumerator");
  std::string broken = built.text;
  broken[0] = '\xFF';
  check(hasCode(layoutBidiLines(built.shaped, broken, Utf8Policy::error, paras, {}, fonts(),
                                options(kNoWrap), defaultShapeLimits()),
                TextShapeError::invalid_utf8),
        "ill-formed UTF-8 with Utf8Policy::error");
  ShapeLimits tiny = defaultShapeLimits();
  tiny.max_text_bytes = 3;
  check(hasCode(layoutBidiLines(built.shaped, built.text, Utf8Policy::error, paras, {}, fonts(),
                                options(kNoWrap), tiny),
                TextShapeError::text_too_long),
        "a text above max_text_bytes");
  ShapeLimits few = defaultShapeLimits();
  few.max_runs = 1;
  check(hasCode(layoutBidiLines(built.shaped, built.text, Utf8Policy::error, paras, {}, fonts(),
                                options(kNoWrap), few),
                TextShapeError::limit_exceeded),
        "more runs than max_runs");
  // The font.
  check(hasCode(layoutBidiLines(built.shaped, built.text, Utf8Policy::error, paras, {}, FontSet{},
                                options(kNoWrap), defaultShapeLimits()),
                TextShapeError::unknown_font),
        "a font that is not in the set");
  // A glyph array that is not a valid result (a cluster that increases in an rtl run).
  Built bad = build({{"ABC", 1}});
  std::swap(bad.shaped.glyphs[0], bad.shaped.glyphs[2]);
  check(hasCode(layoutOf(bad, oneParagraph(bad, 1), {}, options(kNoWrap)),
                TextShapeError::invalid_shape_result),
        "clusters that increase along an rtl run are invalid_shape_result");
}

// ---- A property test against a slow reference
// ----------------------------------------------------
//
// The reference works on CHARACTERS (one glyph per code point): the greedy breaking by plain loops
// over the characters, rule L1 as the text of the rule says (a character is reset when every
// character from it to the next separator or the end of the line is white space), and rule L2
// literally, character by character (reverse every maximal sequence at level k or higher, k from
// the highest level down to the lowest odd one). The result is compared with the visual glyph order
// and the levels of layoutBidiLines, its widths and its offsets.

struct RefChar {
  char32_t cp;
  std::uint32_t run;
  std::uint8_t level;
  std::uint32_t font;
  std::int32_t advance;
  std::uint32_t begin;
  std::uint32_t end;
  int cls; // 0 other, 1 white space, 2 separator
  std::size_t paragraph;
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
double px(std::int64_t units, std::uint32_t font) {
  const double upem = font == 1 ? 1000.0 : 2048.0;
  return (static_cast<double>(units) * 10.0) / upem;
}

// The width of the characters [s, e): one value per run piece, added in order.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
double refWidth(const std::vector<RefChar> &chars, std::size_t s, std::size_t e) {
  double total = 0.0;
  std::size_t i = s;
  while (i < e) {
    std::int64_t units = 0;
    const std::uint32_t run = chars[i].run;
    const std::uint32_t font = chars[i].font;
    while (i < e && chars[i].run == run)
      units += chars[i++].advance;
    total += px(units, font);
  }
  return total;
}

struct RefOpportunity {
  BreakKind kind;
  std::uint32_t hang_begin;
};

struct RefLine {
  std::size_t begin;
  std::size_t end;
  double width;
  double hang;
  std::size_t hang_first;
};

std::vector<RefLine> refBreak(const std::vector<RefChar> &chars, std::uint32_t text_size,
                              const std::vector<BreakOpportunity> &user,
                              const std::vector<BidiParagraph> &paragraphs, double max_width) {
  const std::size_t n = chars.size();
  // The opportunity at the boundary before char b (b == n: the end of the text).
  std::vector<std::vector<RefOpportunity>> at(n + 1);
  const auto boundary_of = [&](std::uint32_t offset) -> std::size_t {
    for (std::size_t b = 0; b < n; ++b)
      if (chars[b].begin == offset)
        return b;
    return offset == text_size ? n : n + 1;
  };
  struct Merged {
    BreakKind kind;
    std::uint32_t hang_begin;
    bool present = false;
  };
  std::vector<Merged> merged(n + 1);
  for (const BreakOpportunity &b : user) {
    const std::size_t index = boundary_of(b.text_offset);
    if (index <= n)
      merged[index] = {b.kind, b.hang_begin, true};
  }
  for (std::size_t p = 0; p + 1 < paragraphs.size(); ++p) {
    const std::size_t index = boundary_of(paragraphs[p].text_end);
    if (index <= n) {
      if (merged[index].present)
        merged[index].kind = BreakKind::mandatory;
      else
        merged[index] = {BreakKind::mandatory, paragraphs[p].text_end, true};
    }
  }
  const auto offset_of = [&](std::size_t b) { return b == n ? text_size : chars[b].begin; };
  const auto hang_first = [&](std::size_t s, std::size_t b) {
    if (!merged[b].present)
      return b;
    // The paragraph ends before the offset limit the hang range.
    std::uint32_t floor = 0;
    for (std::size_t p = 0; p + 1 < paragraphs.size(); ++p)
      if (paragraphs[p].text_end < offset_of(b))
        floor = paragraphs[p].text_end;
    const std::uint32_t begin = std::max(merged[b].hang_begin, floor);
    std::size_t first = b;
    while (first > s && chars[first - 1].begin >= begin)
      --first;
    return first;
  };
  std::vector<RefLine> lines;
  for (std::size_t s = 0; s < n;) {
    // Candidates in ascending order.
    std::size_t best = 0;
    double best_width = 0.0;
    std::size_t first_candidate = 0;
    for (std::size_t b = s + 1; b <= n; ++b) {
      if (b != n && !merged[b].present)
        continue;
      if (first_candidate == 0)
        first_candidate = b;
      const std::size_t hf = hang_first(s, b);
      const double ink = hf == s ? 0.0 : refWidth(chars, s, hf);
      if (ink > max_width)
        break;
      best = b;
      best_width = ink;
      if (b == n || merged[b].kind == BreakKind::mandatory)
        break;
    }
    if (best == 0) {
      // Emergency.
      std::size_t unit = s + 1;
      if (unit >= first_candidate || refWidth(chars, s, unit) > max_width) {
        best = unit;
        const std::size_t hf = hang_first(s, unit);
        best_width = hf == s ? 0.0 : refWidth(chars, s, hf);
      } else {
        best = unit;
        for (std::size_t b = unit; b < first_candidate; ++b)
          if (refWidth(chars, s, b) <= max_width)
            best = b;
        best_width = refWidth(chars, s, best);
      }
    }
    const std::size_t hf = hang_first(s, best);
    double hang = 0.0;
    for (std::size_t i = hf; i < best;) {
      std::int64_t units = 0;
      const std::uint32_t run = chars[i].run;
      const std::uint32_t font = chars[i].font;
      while (i < best && chars[i].run == run)
        units += chars[i++].advance;
      hang += px(units, font);
    }
    lines.push_back({s, best, best_width, hang, hf});
    s = best;
  }
  return lines;
}

// The visual order of the characters [s, e) of a line and their levels (rules L1 and L2).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::vector<std::size_t> refVisual(const std::vector<RefChar> &chars, std::size_t s, std::size_t e,
                                   std::uint8_t paragraph_level, std::vector<int> &levels) {
  levels.assign(e - s, 0);
  for (std::size_t i = s; i < e; ++i) {
    int level = chars[i].level;
    if (chars[i].cls == 2) {
      level = paragraph_level;
    } else if (chars[i].cls == 1) {
      // Every character from i to the next separator, or to the end of the line, is white space?
      bool all = true;
      for (std::size_t j = i; j < e && all; ++j) {
        if (chars[j].cls == 2)
          break;
        all = chars[j].cls == 1;
      }
      if (all)
        level = paragraph_level;
    }
    levels[i - s] = level;
  }
  std::vector<std::size_t> order(e - s);
  std::iota(order.begin(), order.end(), s);
  int highest = 0;
  int lowest_odd = 1000;
  for (const int level : levels) {
    highest = std::max(highest, level);
    if ((level % 2) != 0)
      lowest_odd = std::min(lowest_odd, level);
  }
  for (int k = highest; k >= lowest_odd; --k) {
    for (std::size_t i = 0; i < order.size();) {
      if (levels[order[i] - s] < k) {
        ++i;
        continue;
      }
      std::size_t j = i;
      while (j < order.size() && levels[order[j] - s] >= k)
        ++j;
      std::reverse(order.begin() + static_cast<std::ptrdiff_t>(i),
                   order.begin() + static_cast<std::ptrdiff_t>(j));
      i = j;
    }
  }
  return order;
}

struct BidiSample {
  Built built;
  std::vector<BidiParagraph> paragraphs;
  std::vector<BreakOpportunity> breaks;
  std::vector<RefChar> chars;
};

BidiSample randomBidiSample(fx::Lcg &rng) {
  static const std::string alphabet = "abcdeAB CDE FGH -\t12";
  BidiSample sample;
  std::vector<Piece> pieces;
  const std::uint32_t paragraph_count = 1 + rng.below(3);
  std::vector<std::uint8_t> paragraph_levels;
  std::vector<std::size_t> paragraph_first_piece;
  for (std::uint32_t p = 0; p < paragraph_count; ++p) {
    const std::uint8_t base = static_cast<std::uint8_t>(rng.below(2));
    paragraph_levels.push_back(base);
    const std::uint32_t run_count = 1 + rng.below(4);
    for (std::uint32_t r = 0; r < run_count; ++r) {
      std::string proxy;
      const std::uint32_t length = 1 + rng.below(14);
      for (std::uint32_t i = 0; i < length; ++i)
        proxy.push_back(alphabet[rng.below(static_cast<std::uint32_t>(alphabet.size()))]);
      // The last run of a paragraph (but not of the text) ends with a line terminator.
      if (r + 1 == run_count && p + 1 < paragraph_count)
        proxy.push_back('\n');
      pieces.push_back({proxy, static_cast<std::uint8_t>(base + rng.below(4)), 1 + rng.below(2)});
      if (r == 0)
        paragraph_first_piece.push_back(pieces.size() - 1);
    }
  }
  sample.built = build(pieces, true);
  // Paragraphs by the pieces: from the first piece of a paragraph to the next one's.
  std::size_t piece_index = 0;
  std::uint32_t begin = 0;
  for (std::uint32_t p = 0; p < paragraph_count; ++p) {
    const std::size_t next_first =
        p + 1 < paragraph_count ? paragraph_first_piece[p + 1] : pieces.size();
    const std::uint32_t end = next_first < sample.built.shaped.runs.size()
                                  ? sample.built.shaped.runs[next_first].text_begin
                                  : static_cast<std::uint32_t>(sample.built.text.size());
    sample.paragraphs.push_back({begin, end, paragraph_levels[p]});
    begin = end;
    piece_index = next_first;
  }
  (void)piece_index;
  sample.breaks = simpleBreaks(sample.built.text);
  for (std::size_t i = 0; i < sample.built.chars.size(); ++i) {
    const char32_t cp = sample.built.chars[i];
    RefChar ch;
    ch.cp = cp;
    ch.run = sample.built.run_of[i];
    ch.level = sample.built.shaped.runs[ch.run].bidi_level;
    ch.font = sample.built.shaped.runs[ch.run].font.value;
    ch.advance = advanceOf(ch.font, cp);
    ch.begin = sample.built.begins[i];
    ch.end = i + 1 < sample.built.begins.size()
                 ? sample.built.begins[i + 1]
                 : static_cast<std::uint32_t>(sample.built.text.size());
    ch.cls = cp == U' ' ? 1 : (cp == U'\t' || cp == U'\n') ? 2 : 0;
    ch.paragraph = 0;
    for (std::size_t p = 0; p < sample.paragraphs.size(); ++p)
      if (ch.begin >= sample.paragraphs[p].text_begin && ch.begin < sample.paragraphs[p].text_end)
        ch.paragraph = p;
    sample.chars.push_back(ch);
  }
  return sample;
}

constexpr std::uint64_t kGoldenHash = 0xe4ad6ff418074cfdULL;

std::uint64_t propertyTest(std::size_t cases, bool &passed) {
  fx::Lcg rng(0x5eed560ULL);
  fx::Fnv1a hash;
  static const std::array<float, 7> widths{kNoWrap, 6.0F, 12.0F, 20.0F, 33.0F, 47.5F, 90.0F};
  static const std::array<BidiAlignment, 5> alignments{BidiAlignment::left, BidiAlignment::center,
                                                       BidiAlignment::right, BidiAlignment::start,
                                                       BidiAlignment::end};
  std::size_t compared_lines = 0;
  std::size_t reordered_lines = 0;
  std::size_t rtl_splits = 0;
  for (std::size_t c = 0; c < cases; ++c) {
    const BidiSample sample = randomBidiSample(rng);
    const float width = widths[rng.below(static_cast<std::uint32_t>(widths.size()))];
    const BidiAlignment alignment =
        alignments[rng.below(static_cast<std::uint32_t>(alignments.size()))];
    const auto layout = layoutOf(sample.built, sample.paragraphs, sample.breaks,
                                 BidiLayoutOptions(width, alignment, kEm, LineHeight::fromFonts(),
                                                   OverflowPolicy::allow, 1000));
    if (!check(layout.has_value(), "case " + std::to_string(c) + ": layout succeeds")) {
      passed = false;
      continue;
    }
    const double max_width = static_cast<double>(width);
    const auto text_size = static_cast<std::uint32_t>(sample.built.text.size());
    const std::vector<RefLine> expected =
        refBreak(sample.chars, text_size, sample.breaks, sample.paragraphs, max_width);
    bool same = layout->lines.size() == expected.size();
    for (std::size_t l = 0; l < expected.size() && same; ++l) {
      const RefLine &ref = expected[l];
      const BidiLine &line = layout->lines[l];
      const std::uint8_t paragraph_level =
          sample.paragraphs[sample.chars[ref.begin].paragraph].base_level;
      std::vector<int> levels;
      const std::vector<std::size_t> order =
          refVisual(sample.chars, ref.begin, ref.end, paragraph_level, levels);
      std::vector<std::size_t> got;
      std::vector<int> got_levels(ref.end - ref.begin, -1);
      for (const LineSegment &segment : line.segments) {
        for (std::uint32_t g = segment.glyph_begin; g < segment.glyph_end; ++g) {
          const std::size_t index = sample.built.shaped.glyphs[g].glyph.glyph.value - 1U;
          got.push_back(index);
          if (index >= ref.begin && index < ref.end)
            got_levels[index - ref.begin] = segment.level;
        }
      }
      ++compared_lines;
      std::vector<std::size_t> logical(ref.end - ref.begin);
      std::iota(logical.begin(), logical.end(), ref.begin);
      reordered_lines += order != logical ? 1U : 0U;
      if (line.segments.size() > 1 &&
          sample.built.shaped.runs[sample.chars[ref.begin].run].direction == Direction::rtl)
        ++rtl_splits;
      double ink_x = 0.0;
      if (std::isfinite(max_width) && ref.width < max_width) {
        const bool rtl = (paragraph_level & 1U) != 0;
        bool to_right = alignment == BidiAlignment::right ||
                        (alignment == BidiAlignment::start && rtl) ||
                        (alignment == BidiAlignment::end && !rtl);
        if (alignment == BidiAlignment::center)
          ink_x = (max_width - ref.width) / 2.0;
        else if (to_right)
          ink_x = max_width - ref.width;
      }
      const double left = (paragraph_level & 1U) != 0 ? ink_x - ref.hang : ink_x;
      std::vector<int> expected_levels(levels);
      same = same && got == order && got_levels == expected_levels &&
             line.width_px == static_cast<float>(ref.width) &&
             line.hang_width_px == static_cast<float>(ref.hang) &&
             line.x_offset_px == static_cast<float>(left) &&
             line.text_begin == sample.chars[ref.begin].begin &&
             line.text_end == sample.chars[ref.end - 1].end &&
             line.paragraph_level == paragraph_level;
      if (!same)
        std::fprintf(stderr,
                     "%s: case %zu line %zu: got %zu glyphs, order match %d levels match %d\n",
                     test_name, c, l, got.size(), got == order ? 1 : 0,
                     got_levels == expected_levels ? 1 : 0);
    }
    if (!check(same, "case " + std::to_string(c) + " matches the reference")) {
      passed = false;
      continue;
    }
    // The hash of the numbers of the layout (arithmetic only).
    hash.addValue(layout->em_pixels);
    hash.addValue(layout->width_px);
    hash.addValue(layout->height_px);
    for (const BidiLine &line : layout->lines) {
      hash.addValue(line.width_px);
      hash.addValue(line.hang_width_px);
      hash.addValue(line.x_offset_px);
      hash.addValue(line.baseline_y_px);
      hash.addValue(line.ascent_px);
      hash.addValue(line.descent_px);
      hash.addValue(line.text_begin);
      hash.addValue(line.text_end);
      hash.addValue(line.paragraph_level);
      for (const LineSegment &segment : line.segments) {
        hash.addValue(segment.run);
        hash.addValue(segment.glyph_begin);
        hash.addValue(segment.glyph_end);
        hash.addValue(segment.level);
        hash.addValue(segment.x_px);
        hash.addValue(segment.width_px);
      }
    }
  }
  std::printf("%s: property: %zu cases, %zu lines compared with the reference, %zu lines in a "
              "non-logical order, %zu lines holding a part of an rtl run with several segments\n",
              test_name, cases, compared_lines, reordered_lines, rtl_splits);
  check(rtl_splits > 0, "the property test broke an rtl run over several segments");
  check(reordered_lines > cases / 4 && compared_lines > cases,
        "the property test saw reordered lines (it cannot pass vacuously)");
  return hash.value();
}

void property() {
  bool passed = true;
  const std::uint64_t hash = propertyTest(3000, passed);
  std::printf("%s: golden-hash=0x%016llx\n", test_name, static_cast<unsigned long long>(hash));
  check(hash == kGoldenHash, "the golden hash of 3000 layouts (arithmetic only)");
}

} // namespace

int main() {
  mixedParagraphs();
  breakInsideRtlRun();
  mandatoryBreakInsideRtlRun();
  emergencyBreakInsideRtlRun();
  ruleL1();
  alignment();
  hangSides();
  paragraphs();
  emptyAndPositions();
  classTable();
  errors();
  property();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d checks failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: text-bidi-layout=PASS\n", test_name);
  return 0;
}
