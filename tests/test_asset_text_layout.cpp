// #301 part 4: simpleBreakOpportunities and layoutLines. This test links Terreate::Asset alone and
// needs no font file: the ShapeResults and FontSets are built by hand (text_layout_fixture.hpp)
// with advances that are exact in binary floating point at 10 pixels per em, and every expected
// number below was computed by hand from the rules of text_layout.hpp:
//
//   font 1: letter 5 px, space 2.5 px, terminator 6 px; ascent 8, descent 2, gap 1 (line 11);
//   font 2: letter 5 px, space 2.5 px; ascent 5, descent 2.5, gap 0 (line 7.5).
#include <terreate/asset/text_layout.hpp>

#include "text_layout_fixture.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace terreate::asset;
namespace fx = text_layout_fixture;

const char *test_name = "asset.text_layout";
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

// ---- simpleBreakOpportunities ----------------------------------------------------------------

using Breaks = std::vector<BreakOpportunity>;

Breaks breaksOf(std::string_view text, Utf8Policy policy = Utf8Policy::replace_fffd) {
  Breaks out;
  out.push_back({99, BreakKind::optional, 99}); // must be cleared
  const auto made = simpleBreakOpportunities(text, policy, defaultShapeLimits(), out);
  if (!made)
    out.clear();
  return out;
}

BreakOpportunity opt(std::uint32_t offset, std::uint32_t hang) {
  return {offset, BreakKind::optional, hang};
}
BreakOpportunity mand(std::uint32_t offset, std::uint32_t hang) {
  return {offset, BreakKind::mandatory, hang};
}

void expectBreaks(std::string_view text, const Breaks &expected, const std::string &what) {
  const Breaks got = breaksOf(text);
  if (!check(got == expected, what)) {
    for (const auto &b : got)
      std::fprintf(stderr, "  got offset=%u kind=%d hang=%u\n", b.text_offset,
                   static_cast<int>(b.kind), b.hang_begin);
  }
}

void breaksAscii() {
  expectBreaks("ab cd  ef", {opt(3, 2), opt(7, 5)}, "words and a run of two spaces");
  expectBreaks("ab  ", {opt(4, 2)}, "trailing spaces give a break at the end so they hang");
  expectBreaks("a\tb", {opt(2, 1)}, "a tab is a breaking space");
  expectBreaks("abc", {}, "no break inside a run of letters");
  expectBreaks("", {}, "an empty text has no break");
  expectBreaks(" a", {opt(1, 0)}, "a leading space: the break after it hangs from 0");
  expectBreaks("a\xC2\xA0 b", {opt(4, 3)}, "U+00A0 is not a breaking space, the plain space is");
}

void breaksHyphen() {
  expectBreaks("well-known", {opt(5, 5)}, "after a hyphen between letters; nothing hangs");
  expectBreaks("x-1", {opt(2, 2)}, "between a letter and a digit");
  expectBreaks("-5", {}, "a leading hyphen");
  expectBreaks("a--b", {}, "two hyphens");
  expectBreaks("a- b", {opt(3, 2)}, "a hyphen before a space: only the space breaks");
  expectBreaks("5-", {}, "a trailing hyphen");
}

void breaksNewlines() {
  expectBreaks("a\nb", {mand(2, 1)}, "LF");
  expectBreaks("a\rb", {mand(2, 1)}, "CR");
  expectBreaks("a\r\nb", {mand(3, 1)}, "CR LF is one terminator");
  expectBreaks("a\xE2\x80\xA8"
               "b",
               {mand(4, 1)}, "U+2028 LINE SEPARATOR");
  expectBreaks("a\xE2\x80\xA9"
               "b",
               {mand(4, 1)}, "U+2029 PARAGRAPH SEPARATOR");
  expectBreaks("a\xC2\x85"
               "b",
               {mand(3, 1)}, "U+0085 NEXT LINE");
  expectBreaks("a\x0B"
               "b",
               {mand(2, 1)}, "VT");
  expectBreaks("a\x0C"
               "b",
               {mand(2, 1)}, "FF");
  expectBreaks("a \nb", {mand(3, 1)}, "spaces before a terminator hang with the mandatory break");
  expectBreaks("a\n", {mand(2, 1)}, "a terminator at the end of the text");
  expectBreaks("\n\n", {mand(1, 0), mand(2, 1)}, "two empty lines");
  expectBreaks("a\n\r\nb", {mand(2, 1), mand(4, 2)}, "LF then CR LF are two breaks");
  expectBreaks("a\r", {mand(2, 1)}, "a CR at the end");
}

void breaksZwsp() {
  expectBreaks("a\xE2\x80\x8B"
               "b",
               {opt(4, 1)}, "after ZERO WIDTH SPACE; the ZWSP hangs");
  expectBreaks("a \xE2\x80\x8B"
               "b",
               {opt(5, 1)}, "a space and a ZWSP are one run");
}

void breaksCjk() {
  // Each of these characters is 3 bytes.
  expectBreaks("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", {opt(3, 3), opt(6, 6)},
               "between ideographs");
  expectBreaks("\xE6\x97\xA5"
               "a",
               {}, "no break between an ideograph and a Latin letter");
  expectBreaks("ab\xE6\x97\xA5\xE6\x9C\xAC", {opt(5, 5)}, "only between the two ideographs");
  expectBreaks("\xE6\x97\xA5\xE3\x80\x81\xE6\x9C\xAC", {opt(6, 6)},
               "after U+3001 before an ideograph, not before the comma (no kinsoku otherwise)");
  expectBreaks("\xE3\x81\xB2\xE3\x82\x89", {opt(3, 3)}, "between kana");
  expectBreaks("\xED\x95\x9C\xEA\xB5\xAD", {}, "Hangul is not broken between syllables");
  expectBreaks("\xF0\xA0\x80\x80\xF0\xA0\x80\x81", {opt(4, 4)}, "Extension B ideographs");
  expectBreaks("\xE6\x97\xA5 \xE6\x9C\xAC", {opt(4, 3)}, "a space between ideographs");
}

void breaksMultibyteAndInvalid() {
  expectBreaks("\xC3\xA9 a", {opt(3, 2)}, "offsets are bytes: a two-byte letter then a space");
  expectBreaks("a\xFF b", {opt(3, 2)}, "an ill-formed byte is one replacement, offsets in bytes");
  expectBreaks("a\xE2\x82 b", {opt(4, 3)}, "a truncated sequence is ONE replacement (two bytes)");
  expectBreaks("\xE2\x82\xE6\x97\xA5\xE6\x9C\xAC", {opt(5, 5)},
               "replacement then two ideographs: offsets in the original bytes");
  Breaks out{opt(1, 1)};
  const auto strict =
      simpleBreakOpportunities("a\xFF b", Utf8Policy::error, defaultShapeLimits(), out);
  check(hasCode(strict, TextShapeError::invalid_utf8) && out.empty(),
        "Utf8Policy::error fails and `out` is empty");
  ShapeLimits tiny = defaultShapeLimits();
  tiny.max_text_bytes = 3;
  out = {opt(1, 1)};
  const auto too_long = simpleBreakOpportunities("ab cd", Utf8Policy::replace_fffd, tiny, out);
  check(hasCode(too_long, TextShapeError::text_too_long) && out.empty(), "the text limit");
  tiny = defaultShapeLimits();
  tiny.max_codepoints = 2;
  const auto many = simpleBreakOpportunities("ab cd", Utf8Policy::replace_fffd, tiny, out);
  check(hasCode(many, TextShapeError::limit_exceeded), "the code point limit");
  const auto bad_policy = simpleBreakOpportunities("a", std::bit_cast<Utf8Policy>(std::uint8_t{0}),
                                                   defaultShapeLimits(), out);
  check(hasCode(bad_policy, TextShapeError::invalid_policy), "a zero policy");
}

// ---- layoutLines: helpers --------------------------------------------------------------------

LayoutOptions options(float width, TextAlignment alignment = TextAlignment::left) {
  return {width, alignment, kEm, LineHeight::fromFonts(), OverflowPolicy::allow, 1000};
}

// Lays out ASCII `text` (one run of font 1) with the simple break opportunities.
terreate::Result<TextLayout> layoutText(std::string_view text, const LayoutOptions &opts) {
  const Breaks breaks = breaksOf(text);
  return layoutLines(fx::build(text), breaks, fonts(), opts, defaultShapeLimits());
}

struct Expect {
  std::uint32_t glyph_begin;
  std::uint32_t glyph_end;
  float width;
};

bool linesAre(const TextLayout &layout, const std::vector<Expect> &expected) {
  if (layout.lines.size() != expected.size())
    return false;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    const TextLine &line = layout.lines[i];
    if (line.glyph_begin != expected[i].glyph_begin || line.glyph_end != expected[i].glyph_end ||
        line.width_px != expected[i].width)
      return false;
  }
  return true;
}

void dump(const TextLayout &layout) {
  for (const TextLine &line : layout.lines)
    std::fprintf(stderr, "  line glyphs [%u,%u) width %g offset %g baseline %g\n", line.glyph_begin,
                 line.glyph_end, static_cast<double>(line.width_px),
                 static_cast<double>(line.x_offset_px), static_cast<double>(line.baseline_y_px));
}

void expectLines(const terreate::Result<TextLayout> &layout, const std::vector<Expect> &expected,
                 const std::string &what) {
  if (!check(layout.has_value(), what + ": layout succeeds"))
    return;
  if (!check(linesAre(*layout, expected), what))
    dump(*layout);
}

// ---- layoutLines: wrapping -------------------------------------------------------------------

// "ab cd": a, b = 5 px, space 2.5 px, c, d = 5 px; the whole text is 22.5 px.
void noWrapAndExactFit() {
  const auto single = layoutText("ab cd", options(kNoWrap));
  expectLines(single, {{0, 5, 22.5F}}, "infinite width: one line, no hanging space at the end");
  if (single) {
    check(single->width_px == 22.5F && single->height_px == 11.0F, "layout width 22.5, height 11");
    check(single->lines[0].text_begin == 0 && single->lines[0].text_end == 5, "text range");
    check(single->em_pixels == kEm, "the layout keeps the size");
  }
  expectLines(layoutText("ab cd", options(22.5F)), {{0, 5, 22.5F}},
              "a line whose width EQUALS the maximum fits");
  expectLines(layoutText("ab cd", options(std::nextafter(22.5F, 0.0F))),
              {{0, 3, 10.0F}, {3, 5, 10.0F}}, "one float step below the width wraps");
  expectLines(layoutText("ab cd", options(20.0F)), {{0, 3, 10.0F}, {3, 5, 10.0F}},
              "wrap at the space; the space hangs: it is in the range, not in the width");
  expectLines(layoutText("ab cd", options(10.0F)), {{0, 3, 10.0F}, {3, 5, 10.0F}},
              "a hanging space does not count: 'ab' is 10 and 'ab ' would be 12.5");
}

void greedyLastOpportunity() {
  // "aa bb cc dd": words of 10 px, spaces of 2.5: "aa bb" 22.5, "aa bb cc" 35.
  expectLines(layoutText("aa bb cc dd", options(23.0F)), {{0, 6, 22.5F}, {6, 11, 22.5F}},
              "two words per line, the last opportunity that fits");
  expectLines(layoutText("aa bb cc dd", options(35.0F)), {{0, 9, 35.0F}, {9, 11, 10.0F}},
              "three words fit exactly");
  expectLines(layoutText("aa bb cc dd", options(12.0F)),
              {{0, 3, 10.0F}, {3, 6, 10.0F}, {6, 9, 10.0F}, {9, 11, 10.0F}}, "one word per line");
  expectLines(layoutText("aa  bb", options(10.0F)), {{0, 4, 10.0F}, {4, 6, 10.0F}},
              "two spaces both hang");
  expectLines(layoutText("aa bb  ", options(10.0F)), {{0, 3, 10.0F}, {3, 7, 10.0F}},
              "spaces at the end of the text hang (a break at the end of the text)");
  expectLines(layoutText("ab-cd ef", options(15.0F)), {{0, 3, 15.0F}, {3, 6, 10.0F}, {6, 8, 10.0F}},
              "a hyphen break: the hyphen stays on the first line and counts");
}

// A cluster is never split; a unit wider than the maximum has its own line.
void emergencyAndOverflow() {
  expectLines(layoutText("abcdefgh", options(12.0F)),
              {{0, 2, 10.0F}, {2, 4, 10.0F}, {4, 6, 10.0F}, {6, 8, 10.0F}},
              "no opportunity: break between clusters where the width allows");
  expectLines(layoutText("abcdefgh", options(5.0F)),
              {{0, 1, 5.0F},
               {1, 2, 5.0F},
               {2, 3, 5.0F},
               {3, 4, 5.0F},
               {4, 5, 5.0F},
               {5, 6, 5.0F},
               {6, 7, 5.0F},
               {7, 8, 5.0F}},
              "exactly one letter per line");
  expectLines(layoutText("abcdefgh", options(4.0F)),
              {{0, 1, 5.0F},
               {1, 2, 5.0F},
               {2, 3, 5.0F},
               {3, 4, 5.0F},
               {4, 5, 5.0F},
               {5, 6, 5.0F},
               {6, 7, 5.0F},
               {7, 8, 5.0F}},
              "OverflowPolicy::allow: each letter alone, wider than the maximum");
  const LayoutOptions strict(4.0F, TextAlignment::left, kEm, LineHeight::fromFonts(),
                             OverflowPolicy::error, 100);
  check(hasCode(layoutText("abcdefgh", strict), TextShapeError::layout_overflow),
        "OverflowPolicy::error fails");
  check(layoutText("a", LayoutOptions(5.0F, TextAlignment::left, kEm, LineHeight::fromFonts(),
                                      OverflowPolicy::error, 100))
            .has_value(),
        "a unit exactly as wide as the maximum is not an overflow");

  // 'a', a ligature 'fi' (one glyph, one cluster of two bytes, 15 px), 'b'.
  ShapeResult lig = fx::build("afib");
  lig.glyphs = {fx::makeGlyph({1, 'a', 0}), fx::makeGlyph({1, 'f', 1}), fx::makeGlyph({1, 'b', 3})};
  lig.glyphs[1].x_advance = 1500;
  const Breaks inside_lig{opt(2, 2)}; // inside the ligature: ignored
  lig.runs[0].glyph_end = 3;
  const auto narrow = layoutLines(lig, inside_lig, fonts(), options(12.0F), defaultShapeLimits());
  expectLines(narrow, {{0, 1, 5.0F}, {1, 2, 15.0F}, {2, 3, 5.0F}},
              "a break inside a ligature cluster is ignored; the ligature (15 px) overflows alone");
  if (narrow)
    check(narrow->lines[1].x_offset_px == 0.0F, "no negative offset for an overflowing line");
  const Breaks at_lig{opt(1, 1), opt(3, 3)};
  expectLines(layoutLines(lig, at_lig, fonts(), options(20.0F), defaultShapeLimits()),
              {{0, 2, 20.0F}, {2, 3, 5.0F}}, "breaks at cluster boundaries apply");
  const LayoutOptions center(12.0F, TextAlignment::center, kEm, LineHeight::fromFonts(),
                             OverflowPolicy::allow, 10);
  const auto centered = layoutLines(lig, inside_lig, fonts(), center, defaultShapeLimits());
  if (check(centered.has_value() && centered->lines.size() == 3, "centred, three lines")) {
    check(centered->lines[0].x_offset_px == 3.5F && centered->lines[1].x_offset_px == 0.0F,
          "a narrow line is centred, an overflowing one starts at 0");
    check(centered->width_px == 15.0F, "the layout is as wide as its widest line");
  }
}

// A glyph with several glyphs in one cluster stays together.
void multiGlyphCluster() {
  ShapeResult result = fx::build("abc");
  // Cluster 1 ('b') has two glyphs (a base and a mark), 5 px each.
  result.glyphs.insert(result.glyphs.begin() + 2, fx::makeGlyph({1, 'm', 1}));
  result.runs[0].glyph_end = 4;
  const Breaks none{};
  const auto layout = layoutLines(result, none, fonts(), options(12.0F), defaultShapeLimits());
  expectLines(layout, {{0, 1, 5.0F}, {1, 3, 10.0F}, {3, 4, 5.0F}},
              "both glyphs of a cluster stay together");
}

// ---- layoutLines: mandatory breaks -----------------------------------------------------------

void mandatoryBreaks() {
  // The terminator glyph (6 px) is in the line's range and not in its width.
  expectLines(layoutText("ab\ncd", options(kNoWrap)), {{0, 3, 10.0F}, {3, 5, 10.0F}},
              "LF breaks a line of infinite width; the terminator hangs");
  expectLines(layoutText("a\n\nb", options(kNoWrap)), {{0, 2, 5.0F}, {2, 3, 0.0F}, {3, 4, 5.0F}},
              "two terminators in a row: an empty line of width 0");
  expectLines(layoutText("a\n", options(kNoWrap)), {{0, 2, 5.0F}},
              "text after the last terminator makes no line");
  expectLines(layoutText("a\r\nb", options(kNoWrap)), {{0, 3, 5.0F}, {3, 4, 5.0F}},
              "CR LF is one terminator, both glyphs hang");
  expectLines(layoutText("a \nb", options(kNoWrap)), {{0, 3, 5.0F}, {3, 4, 5.0F}},
              "a space before the terminator hangs too");
  expectLines(layoutText("ab cd\nef", options(22.0F)),
              {{0, 3, 10.0F}, {3, 6, 10.0F}, {6, 8, 10.0F}}, "a soft break and a mandatory one");
  expectLines(layoutText("\n", options(kNoWrap)), {{0, 1, 0.0F}},
              "only a terminator: one empty line");
  const auto lines = layoutText("a\n\nb", options(kNoWrap));
  if (lines && lines->lines.size() == 3) {
    // An empty line still takes the height of its font: ascent 8, descent 2, gap 1.
    check(lines->lines[1].baseline_y_px == 19.0F && lines->lines[1].ascent_px == 8.0F,
          "an empty line has the height of its font");
    check(lines->height_px == 33.0F, "three lines of 11");
  }
  // A mandatory break that is too wide for the line: the earlier opportunity is taken.
  expectLines(layoutText("aa bbbb\nc", options(12.0F)),
              {{0, 3, 10.0F}, {3, 5, 10.0F}, {5, 8, 10.0F}, {8, 9, 5.0F}},
              "a word wider than the line is cut between clusters; the terminator hangs");
}

// ---- layoutLines: runs -----------------------------------------------------------------------

void multipleRuns() {
  // Font 1 "ab " (12.5 px) then font 2 "cd" (10 px): 22.5 px in one line.
  const ShapeResult two = fx::build({fx::Part{1, "ab ", false}, fx::Part{2, "cd", false}});
  const Breaks breaks = breaksOf("ab cd");
  const auto one_line = layoutLines(two, breaks, fonts(), options(kNoWrap), defaultShapeLimits());
  expectLines(one_line, {{0, 5, 22.5F}}, "two runs in one line: the width sums the run segments");
  if (one_line) {
    const TextLine &line = one_line->lines[0];
    check(line.ascent_px == 8.0F && line.descent_px == 2.5F && line.baseline_y_px == 8.0F,
          "the tallest ascent (8) and the deepest descent (2.5) of the runs");
    check(one_line->height_px == 11.5F, "8 + 2.5 + the largest gap (1)");
  }
  const auto wrapped = layoutLines(two, breaks, fonts(), options(20.0F), defaultShapeLimits());
  expectLines(wrapped, {{0, 3, 10.0F}, {3, 5, 10.0F}},
              "the break is at the start of the second run");
  if (wrapped && wrapped->lines.size() == 2) {
    check(wrapped->lines[1].ascent_px == 5.0F && wrapped->lines[1].descent_px == 2.5F,
          "the second line has only font 2: ascent 5, descent 2.5");
    check(wrapped->lines[1].baseline_y_px == 16.0F, "first line 11 high, then ascent 5");
    check(wrapped->height_px == 18.5F, "11 + 7.5");
  }
  // A line that starts in the middle of a run and ends in another one.
  const ShapeResult mid = fx::build({fx::Part{1, "aa bb ", false}, fx::Part{2, "cc dd", false}});
  const Breaks mid_breaks = breaksOf("aa bb cc dd");
  expectLines(layoutLines(mid, mid_breaks, fonts(), options(22.5F), defaultShapeLimits()),
              {{0, 6, 22.5F}, {6, 11, 22.5F}},
              "the second line is 'cc dd' only; a run segment is converted with its own units");
  expectLines(layoutLines(mid, mid_breaks, fonts(), options(25.0F), defaultShapeLimits()),
              {{0, 6, 22.5F}, {6, 11, 22.5F}}, "aa bb cc would be 35: wraps");
  const ShapeResult three =
      fx::build({fx::Part{1, "aa ", false}, fx::Part{2, "bb ", false}, fx::Part{1, "cc", false}});
  const Breaks three_breaks = breaksOf("aa bb cc");
  expectLines(layoutLines(three, three_breaks, fonts(), options(kNoWrap), defaultShapeLimits()),
              {{0, 8, 35.0F}}, "three runs: 12.5 + 12.5 + 10 summed in run order");
}

void rtlRuns() {
  // "ab " (ltr, font 1) then "cdef" (rtl, font 2, 4 letters of 5 px = 20 px).
  const ShapeResult mixed = fx::build({fx::Part{1, "ab ", false}, fx::Part{2, "cdef", true}});
  const Breaks inside{opt(4, 4), opt(6, 6)}; // inside the rtl run: ignored
  const auto kept = layoutLines(mixed, inside, fonts(), options(kNoWrap), defaultShapeLimits());
  expectLines(kept, {{0, 7, 32.5F}},
              "no wrap: runs are not reordered, the rtl run keeps its order");
  const Breaks before{opt(3, 2)};
  expectLines(layoutLines(mixed, before, fonts(), options(15.0F), defaultShapeLimits()),
              {{0, 3, 10.0F}, {3, 7, 20.0F}},
              "a break before the rtl run applies; the rtl run is one unbreakable unit (overflow)");
  const Breaks none{};
  expectLines(
      layoutLines(mixed, none, fonts(), options(15.0F), defaultShapeLimits()),
      {{0, 3, 12.5F}, {3, 7, 20.0F}},
      "emergency break at the run boundary (12.5 fits, 17.5 does not); never inside the rtl run");
  const LayoutOptions strict(15.0F, TextAlignment::left, kEm, LineHeight::fromFonts(),
                             OverflowPolicy::error, 10);
  check(hasCode(layoutLines(mixed, before, fonts(), strict, defaultShapeLimits()),
                TextShapeError::layout_overflow),
        "an rtl run wider than the line and OverflowPolicy::error");
  const Breaks hard{mand(5, 5)};
  check(hasCode(layoutLines(mixed, hard, fonts(), options(kNoWrap), defaultShapeLimits()),
                TextShapeError::invalid_break_opportunity),
        "a mandatory break inside an rtl run is refused");
  const Breaks at_end{mand(7, 7)};
  expectLines(layoutLines(mixed, at_end, fonts(), options(kNoWrap), defaultShapeLimits()),
              {{0, 7, 32.5F}}, "a mandatory break at the end of the rtl run is fine");
}

// ---- layoutLines: alignment and baselines ----------------------------------------------------

void alignment() {
  const std::array<TextAlignment, 3> modes{TextAlignment::left, TextAlignment::center,
                                           TextAlignment::right};
  for (std::size_t m = 0; m < modes.size(); ++m) {
    const auto fits = layoutText("ab cd", options(30.0F, modes[m]));
    const auto unbounded = layoutText("ab cd", options(kNoWrap, modes[m]));
    const auto overflow = layoutText("abcd", options(4.0F, modes[m]));
    if (fits && unbounded && overflow && check(!overflow->lines.empty(), "overflow has lines")) {
      const std::array<float, 3> got{fits->lines[0].x_offset_px, unbounded->lines[0].x_offset_px,
                                     overflow->lines[0].x_offset_px};
      check(got[0] == (m == 0   ? 0.0F
                       : m == 1 ? 3.75F
                                : 7.5F),
            "offset of a line of 22.5 px in 30 px, mode " + std::to_string(m));
      check(got[1] == 0.0F, "no wrap: offset 0, mode " + std::to_string(m));
      check(got[2] == 0.0F, "an overflowing line: offset 0, mode " + std::to_string(m));
    } else {
      check(false, "alignment layouts succeed");
    }
  }
  // The width without the hanging space is what is aligned.
  const auto two_lines = layoutText("ab cd", options(12.0F, TextAlignment::right));
  if (check(two_lines.has_value() && two_lines->lines.size() == 2, "right aligned, two lines")) {
    check(two_lines->lines[0].x_offset_px == 2.0F && two_lines->lines[1].x_offset_px == 2.0F,
          "'ab' (10 px, the space hangs: 12.5 would not fit) in 12 px: offset 2");
  }
  const auto narrow = layoutText("ab", options(20.0F, TextAlignment::center));
  if (check(narrow.has_value() && narrow->lines.size() == 1, "one line"))
    check(narrow->lines[0].x_offset_px == 5.0F, "(20 - 10) / 2");
}

void baselines() {
  // "aa bb cc dd" at 12 px: four lines of font 1, 11 high each.
  const auto flow = layoutText("aa bb cc dd", options(12.0F));
  if (check(flow.has_value() && flow->lines.size() == 4, "four lines")) {
    const std::array<float, 4> baselines{8.0F, 19.0F, 30.0F, 41.0F};
    for (std::size_t i = 0; i < 4; ++i) {
      check(flow->lines[i].baseline_y_px == baselines[i],
            "baseline of line " + std::to_string(i) + ": top + ascent");
      check(flow->lines[i].ascent_px == 8.0F && flow->lines[i].descent_px == 2.0F,
            "ascent 8, descent 2");
    }
    check(flow->height_px == 44.0F && flow->width_px == 10.0F, "height 4 x 11, width 10");
  }
  const LayoutOptions fixed(12.0F, TextAlignment::left, kEm, LineHeight::fixedPx(20.0F),
                            OverflowPolicy::allow, 100);
  const auto fixed_layout = layoutText("aa bb cc dd", fixed);
  if (check(fixed_layout.has_value() && fixed_layout->lines.size() == 4, "four fixed lines")) {
    const std::array<float, 4> baselines{8.0F, 28.0F, 48.0F, 68.0F};
    for (std::size_t i = 0; i < 4; ++i)
      check(fixed_layout->lines[i].baseline_y_px == baselines[i],
            "fixed height: baseline " + std::to_string(i) + " is 20 i + ascent");
    check(fixed_layout->height_px == 80.0F, "four fixed lines of 20");
  }
  // Mixed lines: line 1 has font 1 (11), line 2 only font 2 (7.5), line 3 font 1 again (11).
  const ShapeResult mixed =
      fx::build({fx::Part{1, "aa ", false}, fx::Part{2, "bb ", false}, fx::Part{1, "cc", false}});
  const Breaks breaks = breaksOf("aa bb cc");
  const auto layout = layoutLines(mixed, breaks, fonts(), options(10.0F), defaultShapeLimits());
  if (check(layout.has_value() && layout->lines.size() == 3, "three lines of mixed fonts")) {
    check(layout->lines[0].baseline_y_px == 8.0F, "line 0: ascent 8");
    check(layout->lines[1].baseline_y_px == 16.0F, "line 1: top 11 + ascent 5");
    check(layout->lines[2].baseline_y_px == 26.5F, "line 2: top 18.5 + ascent 8");
    check(layout->height_px == 29.5F, "11 + 7.5 + 11");
  }
}

// ---- layoutLines: limits, errors -------------------------------------------------------------

void limitsAndErrors() {
  const LayoutOptions two_lines(12.0F, TextAlignment::left, kEm, LineHeight::fromFonts(),
                                OverflowPolicy::allow, 2);
  check(hasCode(layoutText("aa bb cc dd", two_lines), TextShapeError::limit_exceeded),
        "more lines than max_lines");
  const LayoutOptions four_lines(12.0F, TextAlignment::left, kEm, LineHeight::fromFonts(),
                                 OverflowPolicy::allow, 4);
  check(layoutText("aa bb cc dd", four_lines).has_value(), "exactly max_lines lines");
  ShapeLimits tiny = defaultShapeLimits();
  tiny.max_glyphs = 4;
  check(hasCode(layoutLines(fx::build("aa bb"), {}, fonts(), options(kNoWrap), tiny),
                TextShapeError::limit_exceeded),
        "max_glyphs");
  tiny = defaultShapeLimits();
  tiny.max_runs = 0;
  check(hasCode(layoutLines(fx::build("a"), {}, fonts(), options(kNoWrap), tiny),
                TextShapeError::limit_exceeded),
        "max_runs");

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  for (const float bad : {nan, 0.0F, -1.0F, -inf}) {
    check(hasCode(layoutText("a", options(bad)), TextShapeError::invalid_layout_options),
          "max_width_px " + std::to_string(bad));
  }
  for (const float bad : {nan, 0.0F, -2.0F, inf}) {
    const LayoutOptions o(10.0F, TextAlignment::left, bad, LineHeight::fromFonts(),
                          OverflowPolicy::allow, 10);
    check(hasCode(layoutText("a", o), TextShapeError::invalid_layout_options),
          "em_pixels " + std::to_string(bad));
  }
  for (const float bad : {nan, 0.0F, -2.0F, inf}) {
    const LayoutOptions o(10.0F, TextAlignment::left, kEm, LineHeight::fixedPx(bad),
                          OverflowPolicy::allow, 10);
    check(hasCode(layoutText("a", o), TextShapeError::invalid_layout_options),
          "fixed line height " + std::to_string(bad));
  }
  check(hasCode(layoutText("a", LayoutOptions(10.0F, TextAlignment::left, kEm,
                                              LineHeight::fromFonts(), OverflowPolicy::allow, 0)),
                TextShapeError::invalid_layout_options),
        "max_lines 0");
  check(hasCode(
            layoutText("a", LayoutOptions(10.0F, std::bit_cast<TextAlignment>(std::uint8_t{0}), kEm,
                                          LineHeight::fromFonts(), OverflowPolicy::allow, 5)),
            TextShapeError::invalid_layout_options),
        "alignment 0");
  check(hasCode(
            layoutText("a", LayoutOptions(10.0F, TextAlignment::left, kEm, LineHeight::fromFonts(),
                                          std::bit_cast<OverflowPolicy>(std::uint8_t{0}), 5)),
            TextShapeError::invalid_layout_options),
        "overflow 0");
  check(
      hasCode(layoutText("a", LayoutOptions(
                                  10.0F, TextAlignment::left, kEm,
                                  LineHeight{std::bit_cast<LineHeightMode>(std::uint8_t{0}), 5.0F},
                                  OverflowPolicy::allow, 5)),
              TextShapeError::invalid_layout_options),
      "line height mode 0");
}

void breakListErrors() {
  const ShapeResult text = fx::build("ab cd"); // 5 bytes
  const auto run = [&text](const Breaks &breaks) {
    return layoutLines(text, breaks, fonts(), options(kNoWrap), defaultShapeLimits());
  };
  check(run({opt(3, 2)}).has_value(), "a valid list");
  check(run({opt(5, 5)}).has_value(), "a break at the very end of the text is allowed");
  check(hasCode(run({opt(3, 3), opt(2, 2)}), TextShapeError::invalid_break_opportunity),
        "not sorted");
  check(hasCode(run({opt(3, 3), opt(3, 3)}), TextShapeError::invalid_break_opportunity),
        "the same offset twice");
  check(hasCode(run({opt(0, 0)}), TextShapeError::invalid_break_opportunity), "offset 0");
  check(hasCode(run({opt(6, 6)}), TextShapeError::invalid_break_opportunity),
        "above the end of the text");
  check(hasCode(run({opt(3, 4)}), TextShapeError::invalid_break_opportunity),
        "hang_begin above the offset");
  check(hasCode(run({opt(2, 2), opt(4, 1)}), TextShapeError::invalid_break_opportunity),
        "hang_begin below the previous offset: hang ranges would overlap");
  check(hasCode(run({{3, std::bit_cast<BreakKind>(std::uint8_t{0}), 3}}),
                TextShapeError::invalid_break_opportunity),
        "kind 0");
  ShapeLimits tiny = defaultShapeLimits();
  tiny.max_text_bytes = 1;
  check(hasCode(layoutLines(text, Breaks{opt(1, 1), opt(2, 2)}, fonts(), options(kNoWrap), tiny),
                TextShapeError::limit_exceeded),
        "more breaks than max_text_bytes");

  FontSet missing;
  missing.faces.push_back(fx::makeFace({2, 2048, 1024, -512, 0}));
  check(hasCode(layoutLines(text, {}, missing, options(kNoWrap), defaultShapeLimits()),
                TextShapeError::unknown_font),
        "a run's face is not in the set");
  ShapeResult wrong_units = text;
  wrong_units.runs[0].units = FontUnits{2000};
  check(hasCode(layoutLines(wrong_units, {}, fonts(), options(kNoWrap), defaultShapeLimits()),
                TextShapeError::invalid_run),
        "units differ from the face");
  ShapeResult broken = text;
  broken.runs[0].glyph_end = 4; // a glyph in no run
  check(!layoutLines(broken, {}, fonts(), options(kNoWrap), defaultShapeLimits()).has_value(),
        "a glyph outside every run");
  const auto empty = layoutLines(ShapeResult{}, {}, fonts(), options(10.0F), defaultShapeLimits());
  check(empty.has_value() && empty->lines.empty() && empty->width_px == 0.0F &&
            empty->height_px == 0.0F && empty->em_pixels == kEm,
        "an empty result has no lines");
  check(hasCode(layoutLines(ShapeResult{}, {}, fonts(), options(0.0F), defaultShapeLimits()),
                TextShapeError::invalid_layout_options),
        "options are checked also for an empty result");
}

LayoutOptions manyLines(float width) {
  return {width, TextAlignment::left, kEm, LineHeight::fromFonts(), OverflowPolicy::allow, 100000};
}

// A hang range that spans two runs, and inputs that would be quadratic if the sums were not cached.
void hangAndScale() {
  const ShapeResult across =
      fx::build({fx::Part{1, "ab ", false}, fx::Part{2, " cd", false}}); // "ab  cd"
  const Breaks across_breaks = breaksOf("ab  cd");
  expectLines(layoutLines(across, across_breaks, fonts(), options(10.0F), defaultShapeLimits()),
              {{0, 4, 10.0F}, {4, 6, 10.0F}}, "two spaces in two runs both hang");

  ShapeLimits wide = defaultShapeLimits();
  wide.max_runs = 8192;
  std::vector<fx::Part> many;
  many.reserve(4000);
  for (int i = 0; i < 4000; ++i)
    many.push_back(fx::Part{1, "a", false});
  const auto runs = layoutLines(fx::build(many), {}, fonts(), manyLines(7.0F), wide);
  check(runs.has_value() && runs->lines.size() == 4000 && runs->lines[3999].glyph_end == 4000,
        "4000 runs without opportunities in a narrow width: one cluster per line");

  const std::string word(2000, 'a');
  const std::string text = word + std::string(3000, ' ');
  const auto hang =
      layoutLines(fx::build(text), breaksOf(text), fonts(), manyLines(5.0F), defaultShapeLimits());
  check(hang.has_value() && hang->lines.size() == 2000 && hang->lines.back().glyph_end == 5000 &&
            hang->lines.back().width_px == 5.0F,
        "a long word then 3000 hanging spaces: one letter per line, the spaces hang on the last");
}

// ---- The property test -----------------------------------------------------------------------

// The reference: the same rules written the slow and plain way, to compare line ends with.
struct Reference {
  const ShapeResult &shaped;
  const Breaks &breaks;
  const std::vector<ShapedCluster> &clusters;
  double max_width;

  struct Cut {
    std::size_t first;
    std::size_t last;
  };
  double segmentWidth(const Cut &cut) const {
    const std::size_t last = cut.last;
    double total = 0.0;
    std::size_t k = cut.first;
    while (k < last) {
      const std::size_t run = clusters[k].run;
      std::int64_t units = 0;
      for (; k < last && clusters[k].run == run; ++k)
        units += clusters[k].advance_x;
      const double upem = shaped.runs[run].units.units_per_em;
      total += (static_cast<double>(units) * static_cast<double>(kEm)) / upem;
    }
    return total;
  }
  std::uint32_t offsetOf(std::size_t j) const {
    if (j == clusters.size())
      return shaped.runs.back().text_end;
    return clusters[j].run != clusters[j - 1].run ? shaped.runs[clusters[j].run].text_begin
                                                  : clusters[j].text_begin;
  }
  const BreakOpportunity *breakAt(std::size_t j) const {
    for (const BreakOpportunity &b : breaks) {
      if (b.text_offset == offsetOf(j))
        return &b;
    }
    return nullptr;
  }
  double ink(const Cut &cut) const {
    const std::size_t s = cut.first;
    const std::size_t j = cut.last;
    const BreakOpportunity *b = breakAt(j);
    std::size_t end = j;
    while (b != nullptr && end > s && clusters[end - 1].text_begin >= b->hang_begin &&
           clusters[end - 1].text_end <= b->text_offset)
      --end;
    return end == s ? 0.0 : segmentWidth({s, end});
  }
  // The end (exclusive cluster index) of the line that starts at cluster `s`.
  std::size_t lineEnd(std::size_t s) const {
    std::size_t best = 0;
    std::size_t first_candidate = 0;
    for (std::size_t j = s + 1; j <= clusters.size(); ++j) {
      const BreakOpportunity *b = breakAt(j);
      if (j != clusters.size() && b == nullptr)
        continue;
      if (first_candidate == 0)
        first_candidate = j;
      if (ink({s, j}) > max_width)
        break;
      best = j;
      if (j == clusters.size() || b->kind == BreakKind::mandatory)
        break;
    }
    if (best != 0)
      return best;
    std::size_t emergency = s + 1;
    for (std::size_t j = s + 1; j < first_candidate; ++j) {
      if (segmentWidth({s, j}) <= max_width)
        emergency = j;
    }
    return emergency;
  }
};

void propertyTest() {
  fx::Lcg rng(0x5EED2024ULL);
  const std::array<float, 8> widths{kNoWrap, 7.5F, 10.0F, 12.5F, 17.5F, 25.0F, 40.0F, 100.0F};
  std::size_t layouts = 0;
  for (int iteration = 0; iteration < 400; ++iteration) {
    const fx::Sample sample = fx::randomSample(rng);
    const Breaks breaks = breaksOf(sample.text);
    const float max_width = widths[rng.below(static_cast<std::uint32_t>(widths.size()))];
    const auto layout =
        layoutLines(sample.shaped, breaks, fonts(), options(max_width), defaultShapeLimits());
    const auto clusters = buildClusters(sample.shaped);
    if (!check(layout.has_value() && clusters.has_value(),
               "random layout succeeds: text '" + sample.text + "'"))
      continue;
    ++layouts;
    const std::string where = "text '" + sample.text + "' width " + std::to_string(max_width);
    // Lines partition the glyphs, never split a cluster, and fit unless they are one unit.
    std::uint32_t next_glyph = 0;
    std::size_t next_cluster = 0;
    const Reference reference{sample.shaped, breaks, *clusters, static_cast<double>(max_width)};
    for (const TextLine &line : layout->lines) {
      check(line.glyph_begin == next_glyph && line.glyph_end > line.glyph_begin,
            "lines are consecutive, without gaps or overlap: " + where);
      std::size_t end = next_cluster;
      while (end < clusters->size() && (*clusters)[end].glyph_end <= line.glyph_end)
        ++end;
      check(end > next_cluster && (*clusters)[end - 1].glyph_end == line.glyph_end,
            "no cluster is split: " + where);
      check(end == reference.lineEnd(next_cluster),
            "the line ends where the reference says: " + where);
      check(line.width_px <= max_width || end - next_cluster == 1,
            "a line fits unless it is one cluster: " + where);
      check(line.x_offset_px >= 0.0F, "no negative offset: " + where);
      next_glyph = line.glyph_end;
      next_cluster = end;
    }
    check(next_glyph == sample.shaped.glyphs.size(), "the lines cover every glyph: " + where);
  }
  check(layouts == 400, "all random layouts were made");
}

// ---- Determinism: a golden hash of layouts -----------------------------------------------------

std::uint64_t goldenHash() {
  fx::Lcg rng(0xC0FFEEULL);
  fx::Fnv1a hash;
  const std::array<float, 5> widths{kNoWrap, 13.7F, 22.2F, 31.9F, 64.3F};
  for (int i = 0; i < 60; ++i) {
    const fx::Sample sample = fx::randomSample(rng);
    const Breaks breaks = breaksOf(sample.text);
    const LayoutOptions opts(widths[rng.below(static_cast<std::uint32_t>(widths.size()))],
                             static_cast<TextAlignment>(1 + rng.below(3)), 17.3F,
                             LineHeight::fromFonts(), OverflowPolicy::allow, 1000);
    const auto layout = layoutLines(sample.shaped, breaks, fonts(), opts, defaultShapeLimits());
    if (!layout) {
      hash.addValue(0xFFU);
      continue;
    }
    hash.addValue(layout->width_px);
    hash.addValue(layout->height_px);
    for (const TextLine &line : layout->lines) {
      hash.addValue(line.glyph_begin);
      hash.addValue(line.glyph_end);
      hash.addValue(line.text_begin);
      hash.addValue(line.text_end);
      hash.addValue(line.width_px);
      hash.addValue(line.x_offset_px);
      hash.addValue(line.baseline_y_px);
      hash.addValue(line.ascent_px);
      hash.addValue(line.descent_px);
    }
  }
  return hash.value();
}

constexpr std::uint64_t kGoldenHash = 0xed0c614639c6831eULL;

void golden() {
  const std::uint64_t hash = goldenHash();
  std::printf("%s: golden-hash=0x%016llx\n", test_name, static_cast<unsigned long long>(hash));
  check(hash == kGoldenHash, "the golden hash of 60 layouts (width 17.3 px per em, not exact)");
}

} // namespace

int main() {
  breaksAscii();
  breaksHyphen();
  breaksNewlines();
  breaksZwsp();
  breaksCjk();
  breaksMultibyteAndInvalid();
  noWrapAndExactFit();
  greedyLastOpportunity();
  emergencyAndOverflow();
  multiGlyphCluster();
  mandatoryBreaks();
  multipleRuns();
  rtlRuns();
  alignment();
  baselines();
  limitsAndErrors();
  breakListErrors();
  hangAndScale();
  propertyTest();
  golden();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: text-layout=PASS\n", test_name);
  return EXIT_SUCCESS;
}
