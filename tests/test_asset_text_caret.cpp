// #298 part 2: caretRect, hitTestText, selectionRects and the logical caret movement
// (text_caret.hpp). CPU only; the shaped text is built by hand (bidi_layout_fixture.hpp, at 10
// pixels per em: a letter 5 px, a space 2.5 px, ascent 8, descent 2). A..Z stand for Hebrew
// letters (2 bytes each), a..z for Latin letters (1 byte).
#include <terreate/asset/text_caret.hpp>

#include "bidi_layout_fixture.hpp"
#include "text_layout_fixture.hpp"

#include <cmath>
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

template <typename T> bool isCaretError(const terreate::Result<T> &r) {
  return !r && r.error().code() == make_error_code(TextShapeError::invalid_caret_offset);
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-4F; }

constexpr float kEm = 10.0F;
const FontSet &fonts() {
  static const FontSet set = fx::makeSet();
  return set;
}

struct Laid {
  Built built;
  BidiTextLayout layout;
};

Laid lay(const std::vector<Piece> &pieces, std::uint8_t paragraph_level, float width) {
  Laid laid;
  laid.built = build(pieces);
  const BidiLayoutOptions opts(width, BidiAlignment::left, kEm, LineHeight::fromFonts(),
                               OverflowPolicy::allow, 64);
  const auto paragraphs = oneParagraph(laid.built, paragraph_level);
  const auto breaks = simpleBreaks(laid.built.text);
  auto made = layoutBidiLines(laid.built.shaped, laid.built.text, Utf8Policy::error, paragraphs,
                              breaks, fonts(), opts, defaultShapeLimits());
  if (!check(made.has_value(), "layout built"))
    return laid;
  laid.layout = *made;
  return laid;
}

// Every boundary, both affinities: hitTest at the caret point returns that offset when the x is
// unique among the positions of the line, and always a position at the same x.
void checkRoundTrip(const Laid &laid, const std::string &name) {
  const std::uint32_t length = static_cast<std::uint32_t>(laid.built.text.size());
  std::vector<std::uint32_t> offsets;
  for (std::uint32_t at = 0; at <= length; at = *nextCaretOffset(laid.built.shaped, at)) {
    offsets.push_back(at);
    if (at == length)
      break;
  }
  struct P {
    std::uint32_t offset;
    CaretAffinity aff;
    CaretRect rect;
  };
  std::vector<P> all;
  for (const std::uint32_t o : offsets)
    for (const auto aff : {CaretAffinity::upstream, CaretAffinity::downstream}) {
      const auto r = caretRect(laid.built.shaped, laid.layout, o, aff);
      if (check(r.has_value(), name + ": caretRect " + std::to_string(o)))
        all.push_back({o, aff, *r});
    }
  for (const P &p : all) {
    const auto hit = hitTestText(laid.built.shaped, laid.layout, p.rect.x_px,
                                 (p.rect.top_px + p.rect.bottom_px) / 2);
    if (!check(hit.has_value(), name + ": hit"))
      continue;
    check(hit->line == p.rect.line, name + ": hit line at " + std::to_string(p.offset));
    const auto back = caretRect(laid.built.shaped, laid.layout, hit->offset, hit->affinity);
    check(back.has_value() && near(back->x_px, p.rect.x_px) && back->line == p.rect.line,
          name + ": hit lands on the same point");
    bool unique = true;
    for (const P &q : all)
      if (q.rect.line == p.rect.line && near(q.rect.x_px, p.rect.x_px) &&
          (q.offset != p.offset))
        unique = false;
    if (unique)
      check(hit->offset == p.offset, name + ": same offset back at " + std::to_string(p.offset));
  }
}

void ltrOnly() {
  const Laid laid = lay({{"abc", 0}}, 0, kNoWrap);
  const std::uint32_t offsets[] = {0, 1, 2, 3};
  for (const std::uint32_t o : offsets)
    for (const auto aff : {CaretAffinity::upstream, CaretAffinity::downstream}) {
      const auto r = caretRect(laid.built.shaped, laid.layout, o, aff);
      check(r.has_value() && near(r->x_px, 5.0F * static_cast<float>(o)) && r->line == 0,
            "ltr x is the advance sum at " + std::to_string(o));
      if (r) {
        check(near(r->top_px, 0.0F) && near(r->bottom_px, 10.0F), "ltr caret top and bottom");
      }
    }
  checkRoundTrip(laid, "ltr");
}

void rtlOnly() {
  const Laid laid = lay({{"ABC", 1}}, 1, kNoWrap);
  const auto first = caretRect(laid.built.shaped, laid.layout, 0, CaretAffinity::downstream);
  check(first.has_value() && near(first->x_px, 15.0F), "rtl: logical start is the right edge");
  const auto last = caretRect(laid.built.shaped, laid.layout, 6, CaretAffinity::upstream);
  check(last.has_value() && near(last->x_px, 0.0F), "rtl: logical end is the left edge");
  const auto mid = caretRect(laid.built.shaped, laid.layout, 2, CaretAffinity::downstream);
  check(mid.has_value() && near(mid->x_px, 10.0F), "rtl: second boundary");
  checkRoundTrip(laid, "rtl");
}

void mixedLine() {
  // "ab" (ltr) then "CD" (rtl): visual a b D C. Text offsets: a0 b1 C2 D4, length 6.
  const Laid laid = lay({{"ab", 0}, {"CD", 1}}, 0, kNoWrap);
  const auto up = caretRect(laid.built.shaped, laid.layout, 2, CaretAffinity::upstream);
  const auto down = caretRect(laid.built.shaped, laid.layout, 2, CaretAffinity::downstream);
  check(up && down && near(up->x_px, 10.0F) && near(down->x_px, 20.0F),
        "mixed: upstream and downstream differ at the direction boundary");
  const auto inside = caretRect(laid.built.shaped, laid.layout, 4, CaretAffinity::downstream);
  check(inside && near(inside->x_px, 15.0F), "mixed: inside the rtl run");

  // [1, 4) is b and C: two pieces on screen (D lies between them).
  const auto rects = selectionRects(laid.built.shaped, laid.layout, 1, 4);
  check(rects && rects->size() == 2, "mixed: a selection across runs is two rectangles");
  if (rects && rects->size() == 2) {
    check(near((*rects)[0].left_px, 5.0F) && near((*rects)[0].right_px, 10.0F), "mixed: rect 0");
    check(near((*rects)[1].left_px, 15.0F) && near((*rects)[1].right_px, 20.0F), "mixed: rect 1");
    check((*rects)[0].top_px == 0.0F && (*rects)[0].bottom_px == 10.0F, "mixed: rect height");
  }
  const auto all = selectionRects(laid.built.shaped, laid.layout, 0, 6);
  check(all && all->size() == 1 && near((*all)[0].left_px, 0.0F) && near((*all)[0].right_px, 20.0F),
        "mixed: the whole line is one rectangle");
  const auto none = selectionRects(laid.built.shaped, laid.layout, 3 - 1, 2);
  check(none && none->empty(), "empty range gives no rectangle");
  checkRoundTrip(laid, "mixed");
}

void wrapped() {
  // "ab cd ef": the first line "ab cd " (hanging space) is 22.5 px, so width 24 breaks at 6.
  const Laid laid = lay({{"ab cd ef", 0}}, 0, 24.0F);
  check(laid.layout.lines.size() == 2, "wrapped: two lines");
  const auto up = caretRect(laid.built.shaped, laid.layout, 6, CaretAffinity::upstream);
  const auto down = caretRect(laid.built.shaped, laid.layout, 6, CaretAffinity::downstream);
  check(up && up->line == 0, "wrapped: upstream is on the previous line");
  check(down && down->line == 1 && near(down->x_px, 0.0F), "wrapped: downstream starts the next");
  if (up && down)
    check(down->top_px > up->top_px, "wrapped: the next line is lower");
  const auto rects = selectionRects(laid.built.shaped, laid.layout, 3, 8);
  check(rects && rects->size() == 2 && (*rects)[0].line == 0 && (*rects)[1].line == 1,
        "wrapped: a selection over the wrap is one rectangle per line");
  const auto hit = hitTestText(laid.built.shaped, laid.layout, 100.0F, 1000.0F);
  check(hit && hit->line == 1 && hit->offset == 8, "wrapped: a point below and right is the end");
  const auto top = hitTestText(laid.built.shaped, laid.layout, -5.0F, -5.0F);
  check(top && top->line == 0 && top->offset == 0, "wrapped: a point above and left is the start");
  checkRoundTrip(laid, "wrapped");
}

void errorsAndClusters() {
  const Laid laid = lay({{"ABC", 1}}, 1, kNoWrap);
  // Offset 1 is inside the 2-byte letter; 7 is past the end (length 6).
  for (const std::uint32_t bad : {1U, 3U, 7U, 100U}) {
    check(isCaretError(caretRect(laid.built.shaped, laid.layout, bad, CaretAffinity::upstream)),
          "caretRect refuses " + std::to_string(bad));
    check(isCaretError(nextCaretOffset(laid.built.shaped, bad)), "next refuses");
    check(isCaretError(previousCaretOffset(laid.built.shaped, bad)), "previous refuses");
    check(isCaretError(selectionRects(laid.built.shaped, laid.layout, 0, bad)), "end refused");
    check(isCaretError(selectionRects(laid.built.shaped, laid.layout, bad, 6)), "begin refused");
  }
  check(isCaretError(selectionRects(laid.built.shaped, laid.layout, 4, 2)), "begin > end");
  check(isCaretError(hitTestText(laid.built.shaped, laid.layout, std::nanf(""), 0.0F)), "NaN");

  const auto n = nextCaretOffset(laid.built.shaped, 2);
  const auto p = previousCaretOffset(laid.built.shaped, 2);
  check(n && *n == 4 && p && *p == 0, "logical neighbours");
  const auto n_end = nextCaretOffset(laid.built.shaped, 6);
  const auto p_start = previousCaretOffset(laid.built.shaped, 0);
  check(n_end && *n_end == 6 && p_start && *p_start == 0, "movement stops at the ends");

  // A ligature: "fi" is one cluster of one glyph (bytes 0..2) followed by "c": no caret at 1.
  ShapeResult lig;
  ShapedRun run;
  run.font = FontId{1};
  run.units = FontUnits{1000};
  run.direction = Direction::ltr;
  run.script = kScriptLatn;
  run.text_begin = 0;
  run.text_end = 3;
  run.glyph_begin = 0;
  run.glyph_end = 2;
  lig.runs.push_back(run);
  ShapedGlyph g0;
  g0.glyph = {FontId{1}, GlyphId{1}};
  g0.x_advance = 800;
  g0.cluster = 0;
  ShapedGlyph g1 = g0;
  g1.glyph = {FontId{1}, GlyphId{2}};
  g1.x_advance = 500;
  g1.cluster = 2;
  lig.glyphs = {g0, g1};
  const auto step = nextCaretOffset(lig, 0);
  check(step && *step == 2, "a ligature cluster is one caret step");
  check(isCaretError(previousCaretOffset(lig, 1)), "no caret inside a ligature");
}

} // namespace

int main() {
  ltrOnly();
  rtlOnly();
  mixedLine();
  wrapped();
  errorsAndClusters();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d failure(s)\n", test_name, failures);
    return 1;
  }
  std::printf("%s: text-caret=PASS\n", test_name);
  return 0;
}
