// #298 part 2: caret and selection mapping (text_caret.hpp). Links Terreate::Asset alone; the
// shaped text is built by hand (see bidi_layout_fixture.hpp: a letter 5 px, a space 2.5 px at 10
// pixels per em; A..Z stand for Hebrew letters, two bytes each in UTF-8, a..z are Latin letters).
#include <terreate/asset/text_caret.hpp>

#include "bidi_layout_fixture.hpp"
#include "text_layout_fixture.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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

template <typename T, typename E> bool hasCode(const terreate::Result<T> &result, E error) {
  return !result && result.error().code() == make_error_code(error);
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-3F; }

const FontSet &fonts() {
  static const FontSet set = fx::makeSet();
  return set;
}

struct Laid {
  Built built;
  BidiTextLayout layout;
};

// Returns false (and records a failure) when the layout fails.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
bool lay(Laid &out, const std::vector<Piece> &pieces, std::uint8_t paragraph_level, float width) {
  out.built = build(pieces);
  const BidiLayoutOptions options(width, BidiAlignment::left, 10.0F, LineHeight::fromFonts(),
                                  OverflowPolicy::allow, 64);
  const auto paragraphs = oneParagraph(out.built, paragraph_level);
  const auto breaks = simpleBreaks(out.built.text);
  auto made = layoutBidiLines(out.built.shaped, out.built.text, Utf8Policy::error, paragraphs,
                              breaks, fonts(), options, defaultShapeLimits());
  if (!check(made.has_value(), "layoutBidiLines succeeds"))
    return false;
  out.layout = *made;
  return true;
}

// The caret offsets of a hand-built text: the start of every code point and the end.
std::vector<std::uint32_t> boundaries(const Built &built) {
  std::vector<std::uint32_t> out = built.begins;
  out.push_back(static_cast<std::uint32_t>(built.text.size()));
  return out;
}

// hitTestText on the caret of every offset and affinity returns the same offset, except where
// another offset has a caret at the same x of the same line (a mixed line can have that).
void roundTrip(const Laid &laid, const std::string &name) {
  const auto offsets = boundaries(laid.built);
  std::vector<CaretRect> carets;
  std::vector<std::uint32_t> owner;
  for (const std::uint32_t offset : offsets)
    for (const CaretAffinity affinity : {CaretAffinity::upstream, CaretAffinity::downstream}) {
      const auto caret = caretRect(laid.built.shaped, laid.layout, offset, affinity);
      if (!check(caret.has_value(), name + ": caretRect succeeds"))
        return;
      carets.push_back(*caret);
      owner.push_back(offset);
    }
  for (std::size_t i = 0; i < carets.size(); ++i) {
    bool shared = false;
    for (std::size_t j = 0; j < carets.size(); ++j)
      shared = shared || (owner[j] != owner[i] && carets[j].line == carets[i].line &&
                          near(carets[j].x_px, carets[i].x_px));
    if (shared)
      continue;
    const float y = (carets[i].top_px + carets[i].bottom_px) / 2.0F;
    const auto hit = hitTestText(laid.built.shaped, laid.layout, carets[i].x_px, y);
    if (check(hit.has_value(), name + ": hitTestText succeeds"))
      check(hit->offset == owner[i] && hit->line == carets[i].line,
            name + ": hitTestText returns the offset " + std::to_string(owner[i]));
  }
}

void leftToRight() {
  Laid laid;
  if (!lay(laid, {{"abcd", 0}}, 0, kNoWrap))
    return;
  const BidiLine &line = laid.layout.lines.front();
  float sum = line.x_offset_px;
  const auto offsets = boundaries(laid.built);
  for (std::size_t k = 0; k < offsets.size(); ++k) {
    for (const CaretAffinity affinity : {CaretAffinity::upstream, CaretAffinity::downstream}) {
      const auto caret = caretRect(laid.built.shaped, laid.layout, offsets[k], affinity);
      if (check(caret.has_value(), "ltr: caret")) {
        check(near(caret->x_px, sum), "ltr: x is the sum of the advances before the offset");
        check(caret->line == 0, "ltr: line 0");
        check(near(caret->top_px, line.baseline_y_px - line.ascent_px) &&
                  near(caret->bottom_px, line.baseline_y_px + line.descent_px),
              "ltr: top and bottom");
      }
    }
    sum += 5.0F;
  }
  roundTrip(laid, "ltr");
  const auto rects = selectionRects(laid.built.shaped, laid.layout, 1, 3);
  if (check(rects.has_value() && rects->size() == 1, "ltr: one rectangle")) {
    check(near((*rects)[0].left_px, 5.0F) && near((*rects)[0].right_px, 15.0F), "ltr: x range");
  }
  const auto empty = selectionRects(laid.built.shaped, laid.layout, 2, 2);
  check(empty.has_value() && empty->empty(), "an empty range paints nothing");
  const auto next = nextCaretOffset(laid.built.shaped, 1);
  const auto previous = previousCaretOffset(laid.built.shaped, 1);
  check(next.has_value() && *next == 2, "next of 1 is 2");
  check(previous.has_value() && *previous == 0, "previous of 1 is 0");
  const auto stay_end = nextCaretOffset(laid.built.shaped, 4);
  const auto stay_begin = previousCaretOffset(laid.built.shaped, 0);
  check(stay_end.has_value() && *stay_end == 4, "next at the end stays");
  check(stay_begin.has_value() && *stay_begin == 0, "previous at 0 stays");
}

void rightToLeft() {
  Laid laid;
  if (!lay(laid, {{"ABC", 1}}, 1, kNoWrap))
    return;
  const BidiLine &line = laid.layout.lines.front();
  const float right = line.x_offset_px + line.width_px;
  const auto first = caretRect(laid.built.shaped, laid.layout, 0, CaretAffinity::downstream);
  if (check(first.has_value(), "rtl: caret at 0"))
    check(near(first->x_px, right) && right > 0.0F, "rtl: the first offset is at the right edge");
  const auto last = caretRect(laid.built.shaped, laid.layout, 6, CaretAffinity::upstream);
  if (check(last.has_value(), "rtl: caret at the end"))
    check(near(last->x_px, line.x_offset_px), "rtl: the end is at the left edge");
  roundTrip(laid, "rtl");
  const auto rects = selectionRects(laid.built.shaped, laid.layout, 0, 2);
  if (check(rects.has_value() && rects->size() == 1, "rtl: one rectangle"))
    check(near((*rects)[0].right_px, right) && near((*rects)[0].left_px, right - 5.0F),
          "rtl: the first cluster is the rightmost");
}

// "ab" (level 0) then "CD" (level 1), visual: a b D C.
void mixed() {
  Laid laid;
  if (!lay(laid, {{"ab", 0}, {"CD", 1}}, 0, kNoWrap))
    return;
  const auto up = caretRect(laid.built.shaped, laid.layout, 2, CaretAffinity::upstream);
  const auto down = caretRect(laid.built.shaped, laid.layout, 2, CaretAffinity::downstream);
  if (check(up.has_value() && down.has_value(), "mixed: carets at the boundary")) {
    check(near(up->x_px, 10.0F), "mixed: upstream is the end of b");
    check(near(down->x_px, 20.0F), "mixed: downstream is the start (right edge) of C");
    check(!near(up->x_px, down->x_px), "mixed: the two affinities differ in x");
  }
  roundTrip(laid, "mixed");
  const auto rects = selectionRects(laid.built.shaped, laid.layout, 1, 4);
  if (check(rects.has_value() && rects->size() == 2, "mixed: a selection over a run boundary "
                                                     "gives two rectangles")) {
    check(near((*rects)[0].left_px, 5.0F) && near((*rects)[0].right_px, 10.0F), "mixed: b");
    check(near((*rects)[1].left_px, 15.0F) && near((*rects)[1].right_px, 20.0F), "mixed: C");
  }
  const auto whole = selectionRects(laid.built.shaped, laid.layout, 0, 6);
  check(whole.has_value() && whole->size() == 1, "mixed: the whole text is one rectangle");
}

void wrapped() {
  Laid laid;
  if (!lay(laid, {{"abc def", 0}}, 0, 20.0F))
    return;
  check(laid.layout.lines.size() == 2, "wrapped: two lines");
  const auto up = caretRect(laid.built.shaped, laid.layout, 4, CaretAffinity::upstream);
  const auto down = caretRect(laid.built.shaped, laid.layout, 4, CaretAffinity::downstream);
  if (check(up.has_value() && down.has_value(), "wrapped: carets at the wrap")) {
    check(up->line == 0, "wrapped: upstream is on the previous line");
    check(down->line == 1, "wrapped: downstream is on the next line");
    check(near(down->x_px, 0.0F) && down->top_px > up->top_px, "wrapped: next line starts below");
  }
  roundTrip(laid, "wrapped");
  const auto rects = selectionRects(laid.built.shaped, laid.layout, 2, 6);
  check(rects.has_value() && rects->size() == 2 && (*rects)[0].line == 0 && (*rects)[1].line == 1,
        "wrapped: one rectangle per line");
  const auto above = hitTestText(laid.built.shaped, laid.layout, -50.0F, -50.0F);
  check(above.has_value() && above->offset == 0 && above->line == 0, "hit above is the start");
  const auto below = hitTestText(laid.built.shaped, laid.layout, 500.0F, 500.0F);
  check(below.has_value() && below->offset == 7 && below->line == 1, "hit below is the end");
}

void errors() {
  Laid ltr;
  Laid rtl;
  if (!lay(ltr, {{"abc", 0}}, 0, kNoWrap) || !lay(rtl, {{"ABC", 1}}, 1, kNoWrap))
    return;
  // Inside a two byte Hebrew letter, and above the end.
  check(hasCode(caretRect(rtl.built.shaped, rtl.layout, 1, CaretAffinity::upstream),
                TextShapeError::invalid_caret_offset),
        "an offset inside a cluster is refused, not rounded");
  check(hasCode(caretRect(ltr.built.shaped, ltr.layout, 4, CaretAffinity::upstream),
                TextShapeError::invalid_caret_offset),
        "an offset above the end is refused");
  check(hasCode(selectionRects(rtl.built.shaped, rtl.layout, 0, 3),
                TextShapeError::invalid_caret_offset),
        "a selection end inside a cluster is refused");
  check(hasCode(selectionRects(ltr.built.shaped, ltr.layout, 2, 1),
                TextShapeError::invalid_selection_range),
        "begin above end is refused");
  check(hasCode(nextCaretOffset(rtl.built.shaped, 1), TextShapeError::invalid_caret_offset),
        "next of a non boundary is refused");
  check(hasCode(previousCaretOffset(ltr.built.shaped, 9), TextShapeError::invalid_caret_offset),
        "previous of an offset above the end is refused");
  check(hasCode(hitTestText(ltr.built.shaped, ltr.layout, std::nanf(""), 0.0F),
                TextShapeError::invalid_text_layout),
        "a NaN point is refused");
}

} // namespace

int main() {
  leftToRight();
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
