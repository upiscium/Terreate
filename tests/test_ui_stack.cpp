// #299: the stack container: weights, minimum and maximum with the redistribution of the
// remainder, spacing, padding, alignment on both axes, directions (physical and logical) and
// flow against anchored/absolute children. Expected rectangles are computed by hand.
// CPU-only: this test links Terreate::Ui alone.
#include "ui_test_support.hpp"

namespace {
using namespace ui_test;

Node flow(float width, float height, float weight, CrossAlign align = CrossAlign::stretch,
          std::uint32_t parent = 0) {
  return makeFlow(parent, HorizontalMode::physical, {width, height}, weight, align);
}

/// The widths of the flow children 1..n of a horizontal stack as edge positions.
std::vector<float> edges(const std::vector<NodeLayout> &r) {
  std::vector<float> out;
  for (std::size_t i = 1; i < r.size(); ++i) {
    out.push_back(r[i].rect.min.x);
  }
  out.push_back(r.back().rect.max.x);
  return out;
}

bool nearEdges(const std::vector<float> &actual, const std::vector<float> &expected,
               float tol = 1e-3F) {
  if (actual.size() != expected.size()) {
    return false;
  }
  for (std::size_t i = 0; i < actual.size(); ++i) {
    if (std::fabs(actual[i] - expected[i]) > tol) {
      return false;
    }
  }
  return true;
}

std::string text(const std::vector<float> &v) {
  std::string s = "{";
  for (const float f : v) {
    s += std::to_string(f) + " ";
  }
  return s + "}";
}

void expectEdges(const char *what, const std::vector<NodeLayout> &r,
                 const std::vector<float> &expected, float tol = 1e-3F) {
  check(nearEdges(edges(r), expected, tol),
        std::string(what) + ": expected " + text(expected) + " got " + text(edges(r)));
}

std::vector<NodeLayout> row(const std::vector<Node> &children, const LayoutOptions &o,
                            StackDirection d = StackDirection::left_to_right,
                            MainAlign a = MainAlign::start, float spacing = 0,
                            Offsets padding = {0, 0, 0, 0}) {
  std::vector<Node> nodes{stackRoot(d, a, spacing, padding)};
  nodes.insert(nodes.end(), children.begin(), children.end());
  return run(nodes, o);
}

void testWeights() {
  const auto o = options(300, 100);
  // Equal weights, base 0: 300 / 3 each.
  auto r = row({flow(0, 0, 1), flow(0, 0, 1), flow(0, 0, 1)}, o);
  expectEdges("equal weights", r, {0, 100, 200, 300});
  checkRect("equal weights, cross stretch", r[2].rect, rect(100, 0, 200, 100));
  // 1 : 2.
  expectEdges("unequal weights", row({flow(0, 0, 1), flow(0, 0, 2)}, o), {0, 100, 300});
  // Fractional weights: 0.5 : 1.5.
  expectEdges("fractional weights", row({flow(0, 0, 0.5F), flow(0, 0, 1.5F)}, o), {0, 75, 300});
  // Base sizes plus a share of the FREE space: 50 + 100, 50 + 100.
  expectEdges("base plus share", row({flow(50, 0, 1), flow(50, 0, 1)}, o), {0, 150, 300});
  // A zero weight keeps the base size and does not grow.
  expectEdges("zero weight", row({flow(80, 0, 0), flow(0, 0, 1), flow(20, 0, 0)}, o),
              {0, 80, 280, 300});
  // Free space: 300 - 80 - 20 = 200 for the middle child.
  // Weights are not normalised to 1 and a lone weighted child takes all.
  expectEdges("lone weight", row({flow(0, 0, 0.001F)}, o), {0, 300});
  // No overflow shrink: bases above the content box overflow, nothing shrinks.
  r = row({flow(200, 0, 1), flow(200, 0, 1)}, o);
  expectEdges("overflow", r, {0, 200, 400});
}

void testMinMax() {
  const auto o = options(300, 100);
  auto capped = [](float max_w, float weight = 1) {
    Node n = flow(0, 0, weight);
    n.max_size = {max_w, unbounded_size.height};
    return n;
  };
  // The middle child stops at 50; the other two share the 250 left: 125 each.
  expectEdges("max with redistribution", row({flow(0, 0, 1), capped(50), flow(0, 0, 1)}, o),
              {0, 125, 175, 300});
  // Chain: 20 and 40 cap one after the other (ratios 20 and 40 against levels 100, 140), 240 is
  // left.
  expectEdges("chained caps", row({capped(20), capped(40), flow(0, 0, 1)}, o), {0, 20, 60, 300});
  // The order in the array does not matter for the amounts.
  expectEdges("chained caps, reversed", row({flow(0, 0, 1), capped(40), capped(20)}, o),
              {0, 240, 280, 300});
  // A cap above the level is no cap: 150 each, the max 200 is never reached.
  expectEdges("cap not reached", row({capped(200), flow(0, 0, 1)}, o), {0, 150, 300});
  // Weights and caps: weights 1 and 3, the heavy child capped at 100. Level 75 -> 3 * 75 = 225 >
  // 100, so it is capped and the light one takes 200.
  expectEdges("heavy child capped", row({flow(0, 0, 1), capped(100, 3)}, o), {0, 200, 300});
  // A max below the base clamps the base itself.
  Node small = flow(120, 0, 0);
  small.max_size = {50, unbounded_size.height};
  expectEdges("max below size", row({small, flow(0, 0, 1)}, o), {0, 50, 300});
  // The minimum acts on the base size; growth is added on top (flex-grow, no zero basis).
  Node floor = flow(0, 0, 1);
  floor.min_size = {120, 0};
  expectEdges("min is a base", row({floor, flow(0, 0, 1), flow(0, 0, 1)}, o), {0, 180, 240, 300});
  // Every weighted child at its maximum: the rest is left over and the alignment places the line.
  expectEdges("all capped, start",
              row({capped(50), capped(50)}, o, StackDirection::left_to_right, MainAlign::start),
              {0, 50, 100});
  expectEdges("all capped, center",
              row({capped(50), capped(50)}, o, StackDirection::left_to_right, MainAlign::center),
              {100, 150, 200});
  expectEdges("all capped, end",
              row({capped(50), capped(50)}, o, StackDirection::left_to_right, MainAlign::end),
              {200, 250, 300});
  // Unweighted children and alignment.
  expectEdges(
      "no weights, center",
      row({flow(40, 0, 0), flow(60, 0, 0)}, o, StackDirection::left_to_right, MainAlign::center),
      {100, 140, 200});
  expectEdges(
      "no weights, end",
      row({flow(40, 0, 0), flow(60, 0, 0)}, o, StackDirection::left_to_right, MainAlign::end),
      {200, 240, 300});
  // Overflow ignores the alignment: it starts at the start side.
  expectEdges(
      "overflow, center",
      row({flow(200, 0, 0), flow(200, 0, 0)}, o, StackDirection::left_to_right, MainAlign::center),
      {0, 200, 400});
  // Min above max is refused by the validation, not here.
}

void testSpacingAndPadding() {
  const auto o = options(300, 100);
  // 3 equal weights, spacing 10: 300 - 20 = 280 / 3 = 93.333...
  auto r = row({flow(0, 0, 1), flow(0, 0, 1), flow(0, 0, 1)}, o, StackDirection::left_to_right,
               MainAlign::start, 10);
  const float w = 280.0F / 3.0F;
  check(nearEdges({r[1].rect.min.x, r[1].rect.max.x, r[2].rect.min.x, r[2].rect.max.x,
                   r[3].rect.min.x, r[3].rect.max.x},
                  {0, w, w + 10, 2 * w + 10, 2 * w + 20, 300}),
        "spacing between the children");
  // Snapped (scale 1): 0, 93.33 -> 93, 103.33 -> 103, 196.67 -> 197, 206.67 -> 207, 300.
  r = row({flow(0, 0, 1), flow(0, 0, 1), flow(0, 0, 1)},
          options(300, 100, Direction::ltr, 1.0F, SnapPolicy::edges), StackDirection::left_to_right,
          MainAlign::start, 10);
  check(nearEdges({r[1].rect.min.x, r[1].rect.max.x, r[2].rect.min.x, r[2].rect.max.x,
                   r[3].rect.min.x, r[3].rect.max.x},
                  {0, 93, 103, 197, 207, 300}, 0),
        "spacing, snapped edges");
  // Spacing is logical: scale 2 doubles it (and the base sizes), the share is physical.
  r = row({flow(10, 0, 0), flow(10, 0, 0)}, options(300, 100, Direction::ltr, 2.0F),
          StackDirection::left_to_right, MainAlign::start, 5);
  expectEdges("scaled spacing", r, {0, 30, 50});
  check(r[2].rect.min.x == 30.0F, "second child starts after 20 + 10");
  // Padding (left 10, top 20, right 30, bottom 40): the content box is [10,20,270,60].
  r = row({flow(0, 0, 1)}, o, StackDirection::left_to_right, MainAlign::start, 0, {10, 20, 30, 40});
  checkRect("padding", r[1].rect, rect(10, 20, 270, 60));
  // The padding in the logical form of the container: start is the right side in rtl.
  std::vector<Node> nodes{
      stackRoot(StackDirection::left_to_right, MainAlign::start, 0, {10, 20, 30, 40}),
      flow(0, 0, 1)};
  nodes[0].horizontal = HorizontalMode::logical;
  checkRect("logical padding, ltr", run(nodes, o)[1].rect, rect(10, 20, 270, 60));
  checkRect("logical padding, rtl", run(nodes, options(300, 100, Direction::rtl))[1].rect,
            rect(30, 20, 290, 60));
  // Padding larger than the box: an empty content box, children with no room and no negative size.
  r = row({flow(0, 0, 1)}, options(40, 100), StackDirection::left_to_right, MainAlign::start, 0,
          {30, 0, 30, 0});
  check(r[1].rect.max.x - r[1].rect.min.x == 0.0F, "no room: an empty child");
  // A single child gets no spacing.
  expectEdges("one child, spacing",
              row({flow(0, 0, 1)}, o, StackDirection::left_to_right, MainAlign::start, 50),
              {0, 300});
}

void testDirections() {
  const auto o = options(300, 100);
  // Three fixed children 50, 100, 150 (sum 300, no free space).
  auto three = [] { return std::vector<Node>{flow(50, 0, 0), flow(100, 0, 0), flow(150, 0, 0)}; };
  auto r = row(three(), o, StackDirection::left_to_right);
  expectEdges("left to right", r, {0, 50, 150, 300});
  r = row(three(), o, StackDirection::right_to_left);
  checkRect("right to left, first", r[1].rect, rect(250, 0, 300, 100));
  checkRect("right to left, second", r[2].rect, rect(150, 0, 250, 100));
  checkRect("right to left, third", r[3].rect, rect(0, 0, 150, 100));
  // The logical spelling: start_to_end is left to right in ltr and right to left in rtl.
  r = row(three(), options(300, 100, Direction::ltr), StackDirection::start_to_end);
  checkRect("start to end, ltr", r[1].rect, rect(0, 0, 50, 100));
  r = row(three(), options(300, 100, Direction::rtl), StackDirection::start_to_end);
  checkRect("start to end, rtl", r[1].rect, rect(250, 0, 300, 100));
  r = row(three(), options(300, 100, Direction::rtl), StackDirection::end_to_start);
  checkRect("end to start, rtl", r[1].rect, rect(0, 0, 50, 100));
  r = row(three(), options(300, 100, Direction::ltr), StackDirection::end_to_start);
  checkRect("end to start, ltr", r[1].rect, rect(250, 0, 300, 100));
  r = row(three(), options(300, 100, Direction::rtl), StackDirection::left_to_right);
  checkRect("physical stays physical in rtl", r[1].rect, rect(0, 0, 50, 100));
  // The alignment is relative to the flow: end is the far side of the flow.
  r = row({flow(40, 0, 0)}, options(300, 100), StackDirection::right_to_left, MainAlign::end);
  checkRect("right to left, end", r[1].rect, rect(0, 0, 40, 100));
  r = row({flow(40, 0, 0)}, options(300, 100), StackDirection::right_to_left, MainAlign::center);
  checkRect("right to left, center", r[1].rect, rect(130, 0, 170, 100));
  // Weights in a reversed row keep the array order along the flow, and share exact edges.
  r = row({flow(0, 0, 1), flow(0, 0, 2)}, o, StackDirection::right_to_left);
  checkRect("reversed weights, first", r[1].rect, rect(200, 0, 300, 100));
  checkRect("reversed weights, second", r[2].rect, rect(0, 0, 200, 100));

  // Vertical stacks (the root is 100 wide, 300 high).
  const auto v = options(100, 300);
  auto col = [&](const std::vector<Node> &children, StackDirection d,
                 MainAlign a = MainAlign::start,
                 float sp = 0) { return row(children, v, d, a, sp); };
  auto vr = col({flow(0, 50, 0), flow(0, 100, 0), flow(0, 150, 0)}, StackDirection::top_to_bottom);
  checkRect("top to bottom", vr[2].rect, rect(0, 50, 100, 150));
  vr = col({flow(0, 50, 0), flow(0, 100, 0), flow(0, 150, 0)}, StackDirection::bottom_to_top);
  checkRect("bottom to top, first", vr[1].rect, rect(0, 250, 100, 300));
  checkRect("bottom to top, third", vr[3].rect, rect(0, 0, 100, 150));
  vr = col({flow(0, 0, 1), flow(0, 0, 3)}, StackDirection::top_to_bottom, MainAlign::start, 20);
  checkRect("vertical weights, first", vr[1].rect, rect(0, 0, 100, 70)); // (300 - 20) / 4 = 70
  checkRect("vertical weights, second", vr[2].rect, rect(0, 90, 100, 300));
}

void testCrossAlign() {
  // Horizontal stack, 300 x 100; children 50 x 30.
  const auto o = options(300, 100);
  auto child = [](CrossAlign a) { return flow(50, 30, 0, a); };
  auto r = row({child(CrossAlign::stretch), child(CrossAlign::top), child(CrossAlign::bottom),
                child(CrossAlign::center)},
               o);
  checkRect("stretch", r[1].rect, rect(0, 0, 50, 100));
  checkRect("top", r[2].rect, rect(50, 0, 100, 30));
  checkRect("bottom", r[3].rect, rect(100, 70, 150, 100));
  checkRect("center", r[4].rect, rect(150, 35, 200, 65));
  // A stretched child is clamped by max_size and sits at the top.
  Node clamped = child(CrossAlign::stretch);
  clamped.max_size = {unbounded_size.width, 60};
  checkRect("stretch with max", row({clamped}, o)[1].rect, rect(0, 0, 50, 60));
  Node tall = child(CrossAlign::top);
  tall.min_size = {0, 80};
  checkRect("min on the cross axis", row({tall}, o)[1].rect, rect(0, 0, 50, 80));

  // Vertical stack, 300 x 200; children 50 x 30.
  const auto v = options(300, 200);
  auto vchild = [](CrossAlign a) { return flow(50, 30, 0, a); };
  auto vert = [&](const LayoutOptions &opts, const std::vector<Node> &children) {
    return row(children, opts, StackDirection::top_to_bottom);
  };
  auto vr =
      vert(v, {vchild(CrossAlign::left), vchild(CrossAlign::right), vchild(CrossAlign::center),
               vchild(CrossAlign::start), vchild(CrossAlign::end), vchild(CrossAlign::stretch)});
  checkRect("left", vr[1].rect, rect(0, 0, 50, 30));
  checkRect("right", vr[2].rect, rect(250, 30, 300, 60));
  checkRect("center", vr[3].rect, rect(125, 60, 175, 90));
  checkRect("start, ltr", vr[4].rect, rect(0, 90, 50, 120));
  checkRect("end, ltr", vr[5].rect, rect(250, 120, 300, 150));
  checkRect("stretch", vr[6].rect, rect(0, 150, 300, 180));
  vr = vert(options(300, 200, Direction::rtl),
            {vchild(CrossAlign::left), vchild(CrossAlign::start), vchild(CrossAlign::end)});
  checkRect("left, rtl", vr[1].rect, rect(0, 0, 50, 30));
  checkRect("start, rtl", vr[2].rect, rect(250, 30, 300, 60));
  checkRect("end, rtl", vr[3].rect, rect(0, 60, 50, 90));
  Node narrow = vchild(CrossAlign::stretch);
  narrow.max_size = {200, unbounded_size.height};
  checkRect("stretch with max, ltr", vert(v, {narrow})[1].rect, rect(0, 0, 200, 30));
  checkRect("stretch with max, rtl", vert(options(300, 200, Direction::rtl), {narrow})[1].rect,
            rect(100, 0, 300, 30));
}

void testOtherChildren() {
  // Flow children interleaved with anchored and absolute ones: only the flow children flow.
  std::vector<Node> nodes{
      stackRoot(StackDirection::left_to_right, MainAlign::start, 0), flow(0, 0, 1),
      makeAnchored(0, HorizontalMode::physical, {{0.5F, 0.5F}, {0.5F, 0.5F}}, {-10, -10, 10, 10}),
      flow(0, 0, 1), makeAbsolute(0, HorizontalMode::physical, {5, 5}, {20, 20})};
  const auto r = run(nodes, options(300, 100));
  checkRect("first flow", r[1].rect, rect(0, 0, 150, 100));
  checkRect("anchored in a stack: against the stack's rectangle", r[2].rect,
            rect(140, 40, 160, 60));
  checkRect("second flow", r[3].rect, rect(150, 0, 300, 100));
  checkRect("absolute in a stack", r[4].rect, rect(5, 5, 25, 25));

  // Nested stacks: a vertical stack in a horizontal one, each child weighted.
  std::vector<Node> nested{stackRoot(StackDirection::left_to_right, MainAlign::start, 0),
                           flow(0, 0, 1),                          // 1 left column
                           flow(0, 0, 2),                          // 2 right column
                           flow(0, 0, 1, CrossAlign::stretch, 1),  // 3 in column 1
                           flow(0, 0, 3, CrossAlign::stretch, 1),  // 4 in column 1
                           flow(0, 0, 1, CrossAlign::stretch, 2)}; // 5 in column 2
  nested[1].container = Container::stack;
  nested[1].stack = {StackDirection::top_to_bottom, MainAlign::start, 0, {0, 0, 0, 0}};
  nested[2].container = Container::stack;
  nested[2].stack = {StackDirection::top_to_bottom, MainAlign::center, 0, {0, 0, 0, 0}};
  nested[5].max_size = {unbounded_size.width, 20};
  const auto n = run(nested, options(300, 100));
  checkRect("column 1", n[1].rect, rect(0, 0, 100, 100));
  checkRect("column 2", n[2].rect, rect(100, 0, 300, 100));
  checkRect("cell 1", n[3].rect, rect(0, 0, 100, 25));
  checkRect("cell 2", n[4].rect, rect(0, 25, 100, 100));
  checkRect("cell in column 2 (max 20, centred)", n[5].rect, rect(100, 40, 300, 60));
  checkRect("cell local", n[5].local_rect, rect(0, 40, 200, 60));

  // A stack that clips: the overflowing flow child is clipped.
  std::vector<Node> clip{stackRoot(StackDirection::left_to_right, MainAlign::start, 0),
                         flow(200, 0, 0), flow(200, 0, 0)};
  clip[0].clip_children = true;
  const auto c = run(clip, options(300, 100));
  check(c[2].clip_state == ClipState::clipped && c[2].visible, "partly visible overflow");
  checkRect("clip of the overflow", c[2].clip, rect(0, 0, 300, 100));
  // Nothing: a stack without children and a root alone.
  check(
      run({stackRoot(StackDirection::top_to_bottom, MainAlign::end, 3)}, options(10, 10)).size() ==
          1,
      "empty stack");
}

void testSnappedNeighbours() {
  // Scale 1.5, snapped: weights 1:1:1 over 100 logical = 150 px; no gap and no overlap.
  auto r = row({flow(0, 0, 1), flow(0, 0, 1), flow(0, 0, 1)},
               options(150, 40, Direction::ltr, 1.5F, SnapPolicy::edges));
  expectEdges("thirds of 150", r, {0, 50, 100, 150}, 0);
  r = row({flow(0, 0, 1), flow(0, 0, 1), flow(0, 0, 1)},
          options(100, 40, Direction::ltr, 1.5F, SnapPolicy::edges));
  expectEdges("thirds of 100 (33.33 -> edges 33, 67)", r, {0, 33, 67, 100}, 0);
  r = row({flow(0, 0, 1), flow(0, 0, 1)}, options(5, 40, Direction::ltr, 1.0F, SnapPolicy::edges));
  expectEdges("2.5 + 2.5: 3 and 2 (edge 2.5 rounds up)", r, {0, 3, 5}, 0);
  r = row({flow(0, 0, 1), flow(0, 0, 1)}, options(5, 40, Direction::rtl, 1.0F, SnapPolicy::edges),
          StackDirection::start_to_end);
  checkRect("rtl: the first child is on the right", r[1].rect,
            rect(3, 0, 5, 40)); // 5 - 2.5 = 2.5 -> 3
  checkRect("rtl: the second", r[2].rect, rect(0, 0, 3, 40));
}

} // namespace

int main() {
  test_name = "ui.stack";
  testWeights();
  testMinMax();
  testSpacingAndPadding();
  testDirections();
  testCrossAlign();
  testOtherChildren();
  testSnappedNeighbours();
  return finish("stack");
}
