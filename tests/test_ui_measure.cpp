// #299: content-sized nodes and the measure callback, with a fake measurer of wrapping text of
// equal-width characters (10 px per character, 20 px per line, see ui_test_support.hpp). Checks
// the sizes, the exact calls the layout makes (height for width), the physical width the callback
// receives at a content scale, and that the recorded content size is the last answer.
// CPU-only: this test links Terreate::Ui alone.
#include "ui_test_support.hpp"

namespace {
using namespace ui_test;

Node label(std::uint32_t parent, Anchors anchors, Offsets offsets) {
  Node node = makeAnchored(parent, HorizontalMode::physical, anchors, offsets);
  node.content_sized = true;
  return node;
}

void testAnchoredLabels() {
  Measurer m;
  m.chars = {0, 12, 25, 25, 2, 0};
  std::vector<Node> nodes{
      rootNode(),
      label(0, {{0, 0}, {0, 0}}, {10, 5, 0, 0}),     // 1: point anchored, natural size
      label(0, {{0, 0}, {0, 0}}, {0, 100, 0, 0}),    // 2: point anchored, wide text
      label(0, {{0, 0}, {1, 0}}, {0, 200, -200, 0}), // 3: stretched, width 600
      label(0, {{0, 0}, {0, 0}}, {0, 300, 0, 0}),    // 4: short text with a min width
      makeAnchored(0, HorizontalMode::physical, {{0, 0}, {0, 0}},
                   {0, 0, 5, 5}), // 5: not content-sized
  };
  nodes[2].max_size = {80, unbounded_size.height};
  nodes[3].max_size = unbounded_size;
  nodes[4].min_size = {50, 0};
  const auto r = run(nodes, options(800, 600), MeasureView::bind(m));
  // 12 characters: 120 x 20 on one line, one call without a width.
  checkRect("natural", r[1].rect, rect(10, 5, 130, 25));
  check(m.callsFor(1) == 1 && !m.calls[0].width_constrained, "one unconstrained call");
  check(r[1].measured && r[1].content_size.width == 120.0F && r[1].content_size.height == 20.0F,
        "content size recorded");
  // 25 characters, max width 80: natural 250 is clamped to 80, measured again at 80: 8 per line, 4
  // lines.
  checkRect("clamped by max width", r[2].rect, rect(0, 100, 80, 180));
  check(m.callsFor(2) == 2, "two calls");
  // 25 characters, stretched to 600: all on one line? 600 / 10 = 60 per line: one line 250 wide,
  // box 600 wide.
  checkRect("stretched", r[3].rect, rect(0, 200, 600, 220));
  check(m.callsFor(3) == 1, "one call, at the stretched width");
  // 2 characters (20 wide), min width 50: the box is 50 wide, measured at 50 -> one line.
  checkRect("min width", r[4].rect, rect(0, 300, 50, 320));
  check(r[4].content_size.width == 20.0F && r[4].content_size.height == 20.0F,
        "content_size is the last answer");
  check(!r[5].measured && r[5].content_size.width == 0.0F,
        "a node that is not content-sized is not measured");
  check(m.callsFor(5) == 0, "and never asked");

  // The request of a constrained call carries the width in physical pixels.
  bool saw_constrained = false;
  for (const auto &c : m.calls) {
    if (c.node == 3) {
      saw_constrained = c.width_constrained && c.available_width_px == 600.0F;
    }
  }
  check(saw_constrained, "node 3 was asked at 600 px");

  // Wrapping text in a narrow stretched label: 25 characters at 100 px: 10 per line, 3 lines of 20.
  nodes = {rootNode(), label(0, {{0, 0}, {0, 0}}, {0, 0, 100, 0})};
  // A point-anchored label with a fixed offsets width has the extent of the content, the offsets
  // are only the position: the width is 250 and the max is the limit.
  m.chars = {0, 25};
  m.calls.clear();
  nodes[1].anchors = {{0, 0}, {1, 0}};
  nodes[1].offsets = {0, 0, -700, 0}; // stretched: 800 - 700 = 100 wide
  const auto wrapped = run(nodes, options(800, 600), MeasureView::bind(m));
  checkRect("wrapped label", wrapped[1].rect, rect(0, 0, 100, 60));
  check(wrapped[1].content_size.width == 100.0F && wrapped[1].content_size.height == 60.0F,
        "wrapped content size");
}

void testAbsoluteLabels() {
  Measurer m;
  m.chars = {0, 25, 3};
  std::vector<Node> nodes{rootNode(),
                          makeAbsolute(0, HorizontalMode::physical, {10, 10}, {999, 999}),
                          makeAbsolute(0, HorizontalMode::logical, {10, 10}, {999, 999})};
  nodes[1].content_sized = true;
  nodes[1].max_size = {120, unbounded_size.height};
  nodes[2].content_sized = true;
  const auto r = run(nodes, options(400, 400, Direction::rtl), MeasureView::bind(m));
  // 250 clamped to 120, measured at 120: 12 per line, 3 lines.
  checkRect("absolute, size ignored", r[1].rect, rect(10, 10, 130, 70));
  // 3 characters: 30 x 20, at 10 from the start (the right side in rtl): 400 - 10 - 30 = 360.
  checkRect("absolute logical, rtl", r[2].rect, rect(360, 10, 390, 30));
}

void testStackedText() {
  Measurer m;
  // A vertical stack 100 wide, spacing 5: text 25 chars (wraps at 100: 3 lines), 5 chars (1 line).
  m.chars = {0, 25, 5, 5};
  std::vector<Node> nodes{stackRoot(StackDirection::top_to_bottom, MainAlign::start, 5),
                          makeFlow(0, HorizontalMode::physical, {0, 0}, 0, CrossAlign::stretch),
                          makeFlow(0, HorizontalMode::physical, {0, 0}, 0, CrossAlign::stretch),
                          makeFlow(0, HorizontalMode::physical, {0, 0}, 0, CrossAlign::left)};
  for (std::size_t i = 1; i < nodes.size(); ++i) {
    nodes[i].content_sized = true;
  }
  auto r = run(nodes, options(100, 300), MeasureView::bind(m));
  checkRect("wrapped text in a column", r[1].rect, rect(0, 0, 100, 60));
  checkRect("short text in a column", r[2].rect, rect(0, 65, 100, 85));
  checkRect("left aligned natural width", r[3].rect, rect(0, 90, 50, 110));
  check(m.callsFor(1) == 1 && m.calls[0].width_constrained &&
            m.calls[0].available_width_px == 100.0F,
        "a stretched child is measured once, at the column width");
  check(m.callsFor(3) == 1, "a natural-width child is measured once (natural width reused)");

  // A row: text of 3 characters (30 wide) and a weighted text of 4 characters that grows to 270.
  m.chars = {0, 3, 4};
  m.calls.clear();
  nodes = {stackRoot(StackDirection::left_to_right, MainAlign::start, 0),
           makeFlow(0, HorizontalMode::physical, {0, 0}, 0, CrossAlign::stretch),
           makeFlow(0, HorizontalMode::physical, {0, 0}, 1, CrossAlign::top)};
  nodes[1].content_sized = true;
  nodes[2].content_sized = true;
  r = run(nodes, options(300, 100), MeasureView::bind(m));
  checkRect("natural, stretched cross", r[1].rect, rect(0, 0, 30, 100));
  checkRect("grown", r[2].rect, rect(30, 0, 300, 20));
  check(m.callsFor(1) == 1, "the fixed child is asked once");
  check(m.callsFor(2) == 2 && m.calls.back().node == 2 && m.calls.back().width_constrained &&
            m.calls.back().available_width_px == 270.0F,
        "the grown child is asked again at its final width");
  check(r[2].content_size.width == 40.0F && r[2].content_size.height == 20.0F,
        "the last answer is kept");
  // The reversed row: the same sizes, mirrored.
  nodes[0].stack.direction = StackDirection::right_to_left;
  r = run(nodes, options(300, 100), MeasureView::bind(m));
  checkRect("reversed, natural", r[1].rect, rect(270, 0, 300, 100));
  checkRect("reversed, grown", r[2].rect, rect(0, 0, 270, 20));
}

void testScaleAndSnap() {
  Measurer m;
  m.chars = {0, 7};
  // A label stretched over 33 logical units: at scale 1.5 that is 49.5 px.
  std::vector<Node> nodes{rootNode(), label(0, {{0, 0}, {0, 0}}, {0, 0, 33, 0})};
  nodes[1].anchors = {{0, 0}, {0, 0}};
  // Stretch needs different anchors: use fractions of a 99 px root (66 logical) -> half = 33
  // logical.
  nodes[1].anchors = {{0, 0}, {0.5F, 0}};
  nodes[1].offsets = {0, 0, 0, 0};
  auto r = run(nodes, options(99, 100, Direction::ltr, 1.0F), MeasureView::bind(m));
  check(m.calls.back().width_constrained && m.calls.back().available_width_px == 49.5F,
        "no snapping: the exact width");
  // 49.5 px: 4 characters per line (49.5 / 10), 2 lines.
  checkRect("unsnapped", r[1].rect, rect(0, 0, 49.5F, 40));
  m.calls.clear();
  r = run(nodes, options(99, 100, Direction::ltr, 1.0F, SnapPolicy::edges), MeasureView::bind(m));
  check(m.calls.back().available_width_px == 49.0F,
        "snapping: rounded DOWN so the text fits the snapped box");
  checkRect("snapped", r[1].rect, rect(0, 0, 50, 40)); // floor(49.5 + 0.5) = 50
  // The callback receives physical pixels: scale 2 doubles a logical max width.
  nodes = {rootNode(), label(0, {{0, 0}, {0, 0}}, {0, 0, 0, 0})};
  nodes[1].max_size = {30, unbounded_size.height};
  m.chars = {0, 12};
  m.calls.clear();
  r = run(nodes, options(400, 100, Direction::ltr, 2.0F), MeasureView::bind(m));
  check(m.calls.size() == 2 && m.calls[1].available_width_px == 60.0F,
        "max width 30 logical = 60 px");
  checkRect("scaled max width", r[1].rect, rect(0, 0, 60, 40)); // 6 per line, 2 lines
  // The content size itself is physical: at scale 1.5 the callback answers in pixels as is.
  m.chars = {0, 4};
  m.calls.clear();
  nodes[1].max_size = unbounded_size;
  r = run(nodes, options(400, 100, Direction::ltr, 1.5F), MeasureView::bind(m));
  checkRect("natural size is not scaled again", r[1].rect, rect(0, 0, 40, 20));
}

void testDeterminismOfCalls() {
  // Same inputs, same calls in the same order.
  Measurer a;
  Measurer b;
  a.chars = b.chars = {0, 9, 14, 3};
  std::vector<Node> nodes{
      stackRoot(StackDirection::top_to_bottom, MainAlign::start, 2),
      makeFlow(0, HorizontalMode::physical, {0, 0}, 1, CrossAlign::stretch),
      makeFlow(0, HorizontalMode::physical, {0, 0}, 2, CrossAlign::stretch),
      makeAnchored(0, HorizontalMode::physical, {{0, 0}, {0, 0}}, {0, 0, 0, 0})};
  for (std::size_t i = 1; i < nodes.size(); ++i) {
    nodes[i].content_sized = true;
  }
  const auto ra = run(nodes, options(100, 200), MeasureView::bind(a));
  const auto rb = run(nodes, options(100, 200), MeasureView::bind(b));
  check(a.calls.size() == b.calls.size() && hashResults(ra) == hashResults(rb), "same results");
  bool same_calls = true;
  for (std::size_t i = 0; i < a.calls.size(); ++i) {
    same_calls = same_calls && a.calls[i].node == b.calls[i].node &&
                 a.calls[i].width_constrained == b.calls[i].width_constrained &&
                 a.calls[i].available_width_px == b.calls[i].available_width_px;
  }
  check(same_calls, "same calls in the same order");
  // A failed layout returns nothing: the callback's error stops it.
  struct Stop {
    int budget = 1;
    terreate::Result<Size2> operator()(const MeasureRequest &) {
      if (budget-- <= 0) {
        return std::unexpected(
            terreate::Error{std::make_error_code(std::errc::operation_canceled), "stop", ""});
      }
      return Size2{1, 1};
    }
  } stop;
  const auto failed = layout(nodes, options(100, 200), MeasureView::bind(stop));
  check(!failed && failed.error().context() == "stop",
        "the second call fails the layout, no partial result");
}

} // namespace

int main() {
  test_name = "ui.measure";
  testAnchoredLabels();
  testAbsoluteLabels();
  testStackedText();
  testScaleAndSnap();
  testDeterminismOfCalls();
  return finish("measure");
}
