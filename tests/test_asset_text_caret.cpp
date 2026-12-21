// #298 part 2: caretRect, hitTestText, selectionRects, nextCaretOffset and previousCaretOffset
// (text_caret.hpp). Links Terreate::Asset alone; the ShapeResults are hand-built (see
// bidi_layout_fixture.hpp: a glyph per code point, a letter 5 px at 10 px per em, a space 2.5 px;
// the letters A..Z stand for Hebrew letters of two bytes in UTF-8, a..z are Latin letters of one
// byte, `_` is a space). Every expected number was worked out by hand.
#include <terreate/asset/text_caret.hpp>

#include "bidi_layout_fixture.hpp"
#include "text_layout_fixture.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace terreate::asset;
namespace fx = text_layout_fixture;
using namespace bidi_layout_fixture;

const char *test_name = "asset.text_caret";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasCode(const terreate::Result<T> &result, TextShapeError error) {
  return !result && result.error().code() == make_error_code(error);
}

constexpr float kEm = 10.0F;
const FontSet &fonts() {
  static const FontSet set = fx::makeSet();
  return set;
}

BidiTextLayout layoutOf(const Built &built, std::uint8_t paragraph_level, float width) {
  const std::vector<BidiParagraph> paragraphs = oneParagraph(built, paragraph_level);
  const std::vector<BreakOpportunity> breaks = simpleBreaks(built.text);
  const BidiLayoutOptions options(width, BidiAlignment::left, kEm, LineHeight::fromFonts(),
                                  OverflowPolicy::allow, 64);
  auto layout = layoutBidiLines(built.shaped, built.text, Utf8Policy::error, paragraphs, breaks,
                                fonts(), options, defaultShapeLimits());
  if (!layout) {
    check(false, "layoutBidiLines failed in the test setup");
    return {};
  }
  return *layout;
}

// Every caret offset: the cluster starts and the end.
std::vector<std::uint32_t> boundaries(const Built &built) {
  std::vector<std::uint32_t> out = built.begins;
  out.push_back(static_cast<std::uint32_t>(built.text.size()));
  return out;
}

float caretX(const Built &built, const BidiTextLayout &layout, std::uint32_t offset,
             CaretAffinity affinity) {
  const auto rect = caretRect(built.shaped, layout, offset, affinity);
  if (!check(rect.has_value(), "caretRect at " + std::to_string(offset)))
    return -1.0F;
  return rect->x_px;
}

// A hit test at the caret of every offset returns that offset, except where another offset has
// its caret at the very same point (two offsets can share a position at a direction change).
void roundTrip(const Built &built, const BidiTextLayout &layout, const std::string &name) {
  struct Caret {
    std::uint32_t offset;
    CaretRect rect;
  };
  std::vector<Caret> carets;
  for (const std::uint32_t offset : boundaries(built))
    for (const CaretAffinity affinity : {CaretAffinity::upstream, CaretAffinity::downstream}) {
      const auto rect = caretRect(built.shaped, layout, offset, affinity);
      if (check(rect.has_value(), name + ": caretRect " + std::to_string(offset)))
        carets.push_back({offset, *rect});
    }
  for (const Caret &caret : carets) {
    bool shared = false;
    for (const Caret &other : carets)
      shared = shared || (other.offset != caret.offset && other.rect.line == caret.rect.line &&
                          other.rect.x_px == caret.rect.x_px);
    if (shared)
      continue;
    const float y = (caret.rect.top_px + caret.rect.bottom_px) / 2.0F;
    const auto hit = hitTestText(built.shaped, layout, caret.rect.x_px, y);
    if (check(hit.has_value(), name + ": hitTestText " + std::to_string(caret.offset)))
      check(hit->offset == caret.offset && hit->line == caret.rect.line,
            name + ": hit test returns offset " + std::to_string(caret.offset) + ", got " +
                std::to_string(hit->offset));
  }
}

// AC2, AC6: left to right only; the x of each boundary is the sum of the advances before it.
void leftToRight() {
  const Built built = build({{"abcd", 0}});
  const BidiTextLayout layout = layoutOf(built, 0, kNoWrap);
  float sum = 0.0F;
  for (std::size_t i = 0; i <= built.begins.size(); ++i) {
    const std::uint32_t offset =
        i < built.begins.size() ? built.begins[i] : static_cast<std::uint32_t>(built.text.size());
    for (const CaretAffinity affinity : {CaretAffinity::upstream, CaretAffinity::downstream})
      check(caretX(built, layout, offset, affinity) == sum,
            "ltr: caret x of offset " + std::to_string(offset) + " is " + std::to_string(sum));
    if (i < built.shaped.glyphs.size())
      sum += static_cast<float>(built.shaped.glyphs[i].x_advance) * kEm / 1000.0F;
  }
  const auto rect = caretRect(built.shaped, layout, 2, CaretAffinity::downstream);
  check(rect && rect->line == 0 && rect->top_px == 0.0F && rect->bottom_px == 10.0F,
        "ltr: the bar spans ascent 8 + descent 2 from the top of the box");
  roundTrip(built, layout, "ltr");
  // A point beyond the ends gives the end carets; one below the box is on the last line.
  const auto left = hitTestText(built.shaped, layout, -50.0F, 5.0F);
  const auto right = hitTestText(built.shaped, layout, 500.0F, 500.0F);
  check(left && left->offset == 0 && right && right->offset == 4, "ltr: far points clamp");
  const auto middle = hitTestText(built.shaped, layout, 6.0F, 5.0F);
  check(middle && middle->offset == 1, "ltr: x 6 is nearest to the boundary 1 (x 5)");

  // Moving in logical order.
  const auto next = nextCaretOffset(built.shaped, 1);
  const auto previous = previousCaretOffset(built.shaped, 1);
  const auto at_end = nextCaretOffset(built.shaped, 4);
  const auto at_start = previousCaretOffset(built.shaped, 0);
  check(next && *next == 2 && previous && *previous == 0, "ltr: next and previous");
  check(at_end && *at_end == 4 && at_start && *at_start == 0, "ltr: the ends stay");
}

// A ligature: "abcd" with b and c one glyph (cluster 1): no caret inside it.
void ligature() {
  Built built = build({{"abcd", 0}});
  built.shaped.glyphs[1].x_advance = 1000;
  built.shaped.glyphs.erase(built.shaped.glyphs.begin() + 2);
  built.shaped.runs[0].glyph_end = 3;
  const BidiTextLayout layout = layoutOf(built, 0, kNoWrap);
  check(hasCode(caretRect(built.shaped, layout, 2, CaretAffinity::downstream),
                TextShapeError::invalid_caret_offset),
        "ligature: an offset inside the cluster is an error");
  check(caretX(built, layout, 3, CaretAffinity::downstream) == 15.0F, "ligature: d is at 15");
  const auto next = nextCaretOffset(built.shaped, 1);
  const auto previous = previousCaretOffset(built.shaped, 3);
  check(next && *next == 3 && previous && *previous == 1, "ligature: one step crosses it");
  check(hasCode(nextCaretOffset(built.shaped, 2), TextShapeError::invalid_caret_offset),
        "ligature: nextCaretOffset inside is an error");
}

// AC3, AC6: right to left only.
void rightToLeft() {
  const Built built = build({{"ABC", 1}});
  const BidiTextLayout layout = layoutOf(built, 1, kNoWrap);
  // The logical start is at the right edge (15), each step moves left by 5 px.
  check(caretX(built, layout, 0, CaretAffinity::downstream) == 15.0F,
        "rtl: the first caret is at the right edge");
  check(caretX(built, layout, 2, CaretAffinity::downstream) == 10.0F, "rtl: offset 2 at 10");
  check(caretX(built, layout, 4, CaretAffinity::downstream) == 5.0F, "rtl: offset 4 at 5");
  check(caretX(built, layout, 6, CaretAffinity::upstream) == 0.0F, "rtl: the end at 0");
  roundTrip(built, layout, "rtl");
  const auto rects = selectionRects(built.shaped, layout, 0, 2);
  check(rects && rects->size() == 1 && (*rects)[0].x_px == 10.0F && (*rects)[0].width_px == 5.0F,
        "rtl: the first letter is the rightmost cell [10, 15)");
  const auto next = nextCaretOffset(built.shaped, 0);
  check(next && *next == 2, "rtl: next is logical (two bytes)");
}

// AC4, AC5, AC6: "ab ABC cd", paragraph level 0: visual "ab_CBA_cd".
void mixed() {
  const Built built = build({{"ab ", 0}, {"ABC", 1}, {" cd", 0}});
  const BidiTextLayout layout = layoutOf(built, 0, kNoWrap);
  // Offset 3 is the start of A: after the space (12.5) or at A, the right end of CBA (27.5).
  check(caretX(built, layout, 3, CaretAffinity::upstream) == 12.5F,
        "mixed: upstream of 3 is the end of 'ab ' (12.5)");
  check(caretX(built, layout, 3, CaretAffinity::downstream) == 27.5F,
        "mixed: downstream of 3 is the logical start of ABC, its right edge (27.5)");
  // Offset 9 is after C (the left end of CBA, 12.5) or before the space (27.5).
  check(caretX(built, layout, 9, CaretAffinity::upstream) == 12.5F,
        "mixed: upstream of 9 is the logical end of ABC (12.5)");
  check(caretX(built, layout, 9, CaretAffinity::downstream) == 27.5F,
        "mixed: downstream of 9 is the start of ' cd' (27.5)");
  roundTrip(built, layout, "mixed");
  // Offset 3 (upstream, x 12.5) shares its point with offset 9 (upstream); x 27.5 is shared by
  // 3 (downstream) and 9 (downstream): the hit test names one of the two.
  const auto shared = hitTestText(built.shaped, layout, 12.5F, 5.0F);
  check(shared && (shared->offset == 3 || shared->offset == 9), "mixed: a shared point");
  const auto inside = hitTestText(built.shaped, layout, 17.5F, 5.0F);
  check(inside && inside->offset == 7, "mixed: x 17.5 is the boundary between C and B (offset 7)");
  // Selection "b", " ", A (logical [1, 5)): the first two are left, A is at the right of CBA.
  const auto rects = selectionRects(built.shaped, layout, 1, 5);
  if (check(rects && rects->size() == 2, "mixed: a selection across runs is two rectangles")) {
    check((*rects)[0].x_px == 5.0F && (*rects)[0].width_px == 7.5F, "mixed: 'b ' is [5, 12.5)");
    check((*rects)[1].x_px == 22.5F && (*rects)[1].width_px == 5.0F, "mixed: A is [22.5, 27.5)");
    check((*rects)[0].line == 0 && (*rects)[0].top_px == 0.0F && (*rects)[0].bottom_px == 10.0F,
          "mixed: line and extent");
  }
  // The whole rtl run and its neighbours are continuous: one rectangle.
  const auto whole =
      selectionRects(built.shaped, layout, 0, static_cast<std::uint32_t>(built.text.size()));
  check(whole && whole->size() == 1 && (*whole)[0].x_px == 0.0F && (*whole)[0].width_px == 40.0F,
        "mixed: everything is one rectangle [0, 40)");
  const auto empty = selectionRects(built.shaped, layout, 3, 3);
  check(empty && empty->empty(), "mixed: an empty range has no rectangle");
}

// AC5, AC6: a wrapped text: the offset at the wrap is on two lines.
void wrapped() {
  const Built built = build({{"ab cd", 0}});
  const BidiTextLayout layout = layoutOf(built, 0, 12.5F);
  if (!check(layout.lines.size() == 2, "wrap: two lines"))
    return;
  const auto up = caretRect(built.shaped, layout, 3, CaretAffinity::upstream);
  const auto down = caretRect(built.shaped, layout, 3, CaretAffinity::downstream);
  if (check(up && down, "wrap: both carets exist")) {
    check(up->line == 0 && up->x_px == 12.5F, "wrap: upstream is the end of line 0 (x 12.5)");
    check(down->line == 1 && down->x_px == 0.0F, "wrap: downstream is the start of line 1");
    check(down->top_px == 11.0F && down->bottom_px == 21.0F, "wrap: line 1 is below line 0");
  }
  roundTrip(built, layout, "wrap");
  const auto high = hitTestText(built.shaped, layout, 100.0F, -20.0F);
  const auto low = hitTestText(built.shaped, layout, 0.0F, 100.0F);
  check(high && high->line == 0 && high->offset == 3 && high->affinity == CaretAffinity::upstream,
        "wrap: above the box is line 0, the nearest caret to x 100 is its end");
  check(low && low->line == 1 && low->offset == 3, "wrap: below the box is line 1");
  const auto rects = selectionRects(built.shaped, layout, 1, 4);
  check(rects && rects->size() == 2 && (*rects)[0].line == 0 && (*rects)[1].line == 1,
        "wrap: a selection over the wrap is one rectangle per line");
}

// AC8: errors.
void errors() {
  const Built built = build({{"ABC", 1}, {"de", 2}});
  const BidiTextLayout layout = layoutOf(built, 1, kNoWrap);
  const auto bad = TextShapeError::invalid_caret_offset;
  check(hasCode(caretRect(built.shaped, layout, 1, CaretAffinity::downstream), bad),
        "error: offset inside a two-byte letter");
  check(hasCode(caretRect(built.shaped, layout, 9, CaretAffinity::downstream), bad),
        "error: offset above the end (8)");
  check(caretRect(built.shaped, layout, 8, CaretAffinity::downstream).has_value(),
        "the end of the text is a caret position");
  check(hasCode(hitTestText(built.shaped, layout, std::numeric_limits<float>::quiet_NaN(), 0.0F),
                TextShapeError::invalid_layout_options),
        "error: NaN point");
  check(hasCode(selectionRects(built.shaped, layout, 4, 2), bad), "error: begin above end");
  check(hasCode(selectionRects(built.shaped, layout, 1, 2), bad), "error: begin not a boundary");
  check(hasCode(selectionRects(built.shaped, layout, 2, 99), bad), "error: end above the text");
  check(hasCode(nextCaretOffset(built.shaped, 1), bad), "error: next from a non-boundary");
  check(hasCode(previousCaretOffset(built.shaped, 99), bad), "error: previous from above the end");
  check(hasCode(caretRect(built.shaped, layout, 0, invalidEnum<CaretAffinity>(0)),
                TextShapeError::invalid_policy),
        "error: affinity not an enumerator");
  BidiTextLayout no_lines;
  no_lines.em_pixels = kEm;
  check(hasCode(caretRect(built.shaped, no_lines, 0, CaretAffinity::downstream), bad),
        "error: a layout without lines has no caret");
  BidiTextLayout broken = layout;
  broken.lines[0].segments[0].glyph_end = 99;
  check(hasCode(caretRect(built.shaped, broken, 0, CaretAffinity::downstream),
                TextShapeError::invalid_text_layout),
        "error: a segment outside the glyphs");
}

} // namespace

int main() {
  leftToRight();
  ligature();
  rightToLeft();
  mixed();
  wrapped();
  errors();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d checks failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: text-caret=PASS\n", test_name);
  return 0;
}
