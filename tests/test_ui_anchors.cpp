// #299: anchored and absolute placement, min/max, direction (start/end against left/right),
// nesting, parent-local space, clip metadata and content scale. Every expected rectangle is
// computed by hand in the comments. CPU-only: this test links Terreate::Ui alone.
#include "ui_test_support.hpp"

namespace {
using namespace ui_test;

Node anchored(std::uint32_t parent, Anchors a, Offsets o,
              HorizontalMode h = HorizontalMode::physical) {
  return makeAnchored(parent, h, a, o);
}

void testAnchors() {
  // Root 800 x 600 at scale 1.
  std::vector<Node> nodes{
      rootNode(),
      anchored(0, {{0, 0}, {1, 1}}, {0, 0, 0, 0}),                   // 1 fill
      anchored(0, {{0, 0}, {1, 1}}, {10, 20, -30, -40}),             // 2 fill with margins
      anchored(0, {{1, 0}, {1, 0}}, {-110, 10, -10, 60}),            // 3 top-right corner
      anchored(0, {{0.5F, 0.5F}, {0.5F, 0.5F}}, {-50, -25, 50, 25}), // 4 centre
      anchored(0, {{0, 0.5F}, {1, 0.5F}}, {5, -10, -5, 10}),         // 5 stretch horizontally
      anchored(0, {{0.25F, 0.25F}, {0.75F, 0.75F}}, {0, 0, 0, 0}),   // 6 fractions
      anchored(0, {{0, 1}, {0, 1}}, {0, -30, 100, 0}),               // 7 bottom-left corner
  };
  const auto r = run(nodes, options(800, 600));
  checkRect("fill", r[1].rect, rect(0, 0, 800, 600));
  checkRect("fill margins", r[2].rect, rect(10, 20, 770, 560)); // 800-30, 600-40
  checkRect("top-right", r[3].rect, rect(690, 10, 790, 60));    // 800-110 .. 800-10
  checkRect("centre", r[4].rect, rect(350, 275, 450, 325));     // 400 -+ 50, 300 -+ 25
  checkRect("stretch x", r[5].rect, rect(5, 290, 795, 310));    // y: 300 -+ 10
  checkRect("fractions", r[6].rect, rect(200, 150, 600, 450));
  checkRect("bottom-left", r[7].rect, rect(0, 570, 100, 600));
  for (std::size_t i = 1; i < nodes.size(); ++i) {
    check(r[i].visible && r[i].clip_state == ClipState::unclipped, "visible, unclipped");
    check(same(r[i].rect, r[i].local_rect), "a child of the root: local equals root space");
  }
  // Anchors outside [0, 1] are allowed: a node left of its parent.
  nodes = {rootNode(), anchored(0, {{-0.5F, 0}, {0, 1}}, {0, 0, 0, 0})};
  checkRect("anchors outside 0..1", run(nodes, options(800, 600))[1].rect, rect(-400, 0, 0, 600));
}

void testNesting() {
  // Three levels and a fourth, each in the previous one.
  std::vector<Node> nodes{
      rootNode(),
      anchored(0, {{0, 0}, {1, 1}}, {10, 10, -10, -10}),             // A: [10,10,790,590]
      anchored(1, {{0.5F, 0}, {1, 1}}, {0, 0, 0, 0}),                // B: x 10+390=400..790
      anchored(2, {{0.5F, 0.5F}, {0.5F, 0.5F}}, {-50, -25, 50, 25}), // C: centre of B
      anchored(3, {{0, 0}, {1, 1}}, {5, 5, -5, -5}),                 // D: C inset by 5
  };
  const auto r = run(nodes, options(800, 600));
  checkRect("A", r[1].rect, rect(10, 10, 790, 590));
  checkRect("A local", r[1].local_rect, rect(10, 10, 790, 590));
  checkRect("B", r[2].rect, rect(400, 10, 790, 590));
  checkRect("B local", r[2].local_rect, rect(390, 0, 780, 580));   // minus A's origin (10, 10)
  checkRect("C", r[3].rect, rect(545, 275, 645, 325));             // centre (595, 300)
  checkRect("C local", r[3].local_rect, rect(145, 265, 245, 315)); // minus B's origin (400, 10)
  checkRect("D", r[4].rect, rect(550, 280, 640, 320));
  checkRect("D local", r[4].local_rect, rect(5, 5, 95, 45)); // translation only
  for (std::size_t i = 1; i < nodes.size(); ++i) {
    const Rect &parent = r[nodes[i].parent].rect;
    const Rect expected =
        rect(r[i].local_rect.min.x + parent.min.x, r[i].local_rect.min.y + parent.min.y,
             r[i].local_rect.max.x + parent.min.x, r[i].local_rect.max.y + parent.min.y);
    check(same(expected, r[i].rect), "root space = local + parent origin");
  }
}

void testDirection() {
  // A node 100 wide whose start edge is 10 from the start of the parent.
  auto make = [](HorizontalMode h) {
    return std::vector<Node>{rootNode(), anchored(0, {{0, 0}, {0, 1}}, {10, 0, 110, 0}, h)};
  };
  checkRect("logical, ltr",
            run(make(HorizontalMode::logical), options(800, 600, Direction::ltr))[1].rect,
            rect(10, 0, 110, 600));
  checkRect("logical, rtl",
            run(make(HorizontalMode::logical), options(800, 600, Direction::rtl))[1].rect,
            rect(690, 0, 790, 600)); // 800-110 .. 800-10
  checkRect("physical, ltr",
            run(make(HorizontalMode::physical), options(800, 600, Direction::ltr))[1].rect,
            rect(10, 0, 110, 600));
  checkRect("physical, rtl",
            run(make(HorizontalMode::physical), options(800, 600, Direction::rtl))[1].rect,
            rect(10, 0, 110, 600)); // left stays left
  // Anchor fractions follow the form too: start-relative 0.25..0.5 is the right half of the left
  // part in ltr and mirrored in rtl.
  std::vector<Node> fractions{
      rootNode(), anchored(0, {{0.25F, 0}, {0.5F, 1}}, {0, 0, 0, 0}, HorizontalMode::logical)};
  checkRect("fraction, ltr", run(fractions, options(800, 600, Direction::ltr))[1].rect,
            rect(200, 0, 400, 600));
  checkRect("fraction, rtl", run(fractions, options(800, 600, Direction::rtl))[1].rect,
            rect(400, 0, 600, 600));
  // Mirroring is relative to the parent, not the root.
  std::vector<Node> nested{rootNode(), anchored(0, {{0, 0}, {0, 0}}, {100, 0, 500, 100}),
                           anchored(1, {{0, 0}, {0, 1}}, {0, 0, 50, 0}, HorizontalMode::logical)};
  checkRect("nested logical, rtl", run(nested, options(800, 600, Direction::rtl))[2].rect,
            rect(450, 0, 500, 100)); // parent [100,500]: right 50
  checkRect("nested logical, ltr", run(nested, options(800, 600, Direction::ltr))[2].rect,
            rect(100, 0, 150, 100));
  // A mirrored sibling pair shares its edge exactly.
  std::vector<Node> pair{rootNode(),
                         anchored(0, {{0, 0}, {0.3F, 1}}, {0, 0, 0, 0}, HorizontalMode::logical),
                         anchored(0, {{0.3F, 0}, {1, 1}}, {0, 0, 0, 0}, HorizontalMode::logical)};
  const auto rtl = run(pair, options(777, 10, Direction::rtl));
  check(rtl[1].rect.min.x == rtl[2].rect.max.x, "neighbours share the edge in rtl");
  check(rtl[1].rect.max.x == 777.0F && rtl[2].rect.min.x == 0.0F, "outer edges are the parent's");
}

void testMinMax() {
  // Size 50 x 30 at (10, 10), min width 100: the min edge stays, the max edge moves.
  auto node = anchored(0, {{0, 0}, {0, 0}}, {10, 10, 60, 40});
  node.min_size = {100, 0};
  checkRect("min width", run({rootNode(), node}, options(800, 600))[1].rect, rect(10, 10, 110, 40));
  node = anchored(0, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
  node.max_size = {500, 200};
  checkRect("max, ltr", run({rootNode(), node}, options(800, 600))[1].rect, rect(0, 0, 500, 200));
  // In the logical form the start side stays: right in rtl.
  node.horizontal = HorizontalMode::logical;
  checkRect("max, logical, rtl", run({rootNode(), node}, options(800, 600, Direction::rtl))[1].rect,
            rect(300, 0, 800, 200));
  node.horizontal = HorizontalMode::physical;
  node.min_size = {900, 700};
  node.max_size = unbounded_size;
  checkRect("min larger than the parent", run({rootNode(), node}, options(800, 600))[1].rect,
            rect(0, 0, 900, 700));
  // min and max are logical units: scaled.
  node = anchored(0, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
  node.max_size = {100, 50};
  checkRect("max at scale 2",
            run({rootNode(), node}, options(800, 600, Direction::ltr, 2.0F))[1].rect,
            rect(0, 0, 200, 100));
  // Offsets that cross: an empty rectangle, never a negative size.
  node = anchored(0, {{0, 0}, {1, 1}}, {500, 0, -500, 0});
  const auto crossed = run({rootNode(), node}, options(800, 600));
  checkRect("crossed offsets", crossed[1].rect, rect(500, 0, 500, 600));
  check(!crossed[1].visible, "an empty rectangle is not visible");
}

void testAbsolute() {
  // The parent is [100,100,500,400].
  std::vector<Node> nodes{rootNode(), anchored(0, {{0, 0}, {0, 0}}, {100, 100, 500, 400}),
                          makeAbsolute(1, HorizontalMode::physical, {20, 30}, {50, 60}),
                          makeAbsolute(1, HorizontalMode::logical, {20, 30}, {50, 60})};
  const auto ltr = run(nodes, options(800, 600, Direction::ltr));
  checkRect("absolute, ltr", ltr[2].rect, rect(120, 130, 170, 190));
  checkRect("absolute local", ltr[2].local_rect, rect(20, 30, 70, 90));
  checkRect("absolute logical, ltr", ltr[3].rect, rect(120, 130, 170, 190));
  const auto rtl = run(nodes, options(800, 600, Direction::rtl));
  checkRect("absolute physical, rtl", rtl[2].rect, rect(120, 130, 170, 190));
  checkRect("absolute logical, rtl", rtl[3].rect, rect(430, 130, 480, 190)); // 500-20-50 .. 500-20
  // Anchors are ignored for an absolute node; it may leave the parent; min/max apply.
  nodes[2].anchors = {{0.5F, 0.5F}, {1, 1}};
  nodes[2].position = {-10, 350};
  nodes[2].max_size = {40, unbounded_size.height};
  checkRect("absolute outside and clamped", run(nodes, options(800, 600))[2].rect,
            rect(90, 450, 130, 510));
  // An absolute node sits in the parent's local space of the parent's origin, not of the root.
  std::vector<Node> deep{rootNode(), anchored(0, {{0, 0}, {0, 0}}, {50, 50, 250, 250}),
                         makeAbsolute(1, HorizontalMode::physical, {10, 10}, {100, 100}),
                         makeAbsolute(2, HorizontalMode::physical, {10, 10}, {20, 20})};
  const auto d = run(deep, options(800, 600));
  checkRect("level 3 absolute", d[3].rect, rect(70, 70, 90, 90));
  checkRect("level 3 local", d[3].local_rect, rect(10, 10, 30, 30));
}

void testClip() {
  // P = [100,100,300,300] clips its children.
  std::vector<Node> nodes{
      rootNode(),
      anchored(0, {{0, 0}, {0, 0}}, {100, 100, 300, 300}),
      makeAbsolute(1, HorizontalMode::physical, {-50, 50}, {200, 100}),  // 2
      makeAbsolute(1, HorizontalMode::physical, {250, 0}, {100, 50}),    // 3 outside
      makeAbsolute(1, HorizontalMode::physical, {50, 50}, {100, 100}),   // 4 Q clips too
      makeAbsolute(4, HorizontalMode::physical, {-20, -20}, {200, 200}), // 5 inside Q
      makeAbsolute(0, HorizontalMode::physical, {0, 0}, {10, 10})};      // 6 not under P
  nodes[1].clip_children = true;
  nodes[4].clip_children = true;
  const auto r = run(nodes, options(800, 600));
  check(r[1].clip_state == ClipState::unclipped, "P itself is not clipped by its own flag");
  checkRect("child rect is not cut", r[2].rect, rect(50, 150, 250, 250));
  check(r[2].clip_state == ClipState::clipped, "child of P is clipped");
  checkRect("child clip", r[2].clip, rect(100, 100, 300, 300));
  check(r[2].visible, "partly inside is visible");
  checkRect("outside rect", r[3].rect, rect(350, 100, 450, 150));
  checkRect("outside clip", r[3].clip, rect(100, 100, 300, 300));
  check(!r[3].visible && r[3].clip_state == ClipState::clipped, "outside the clip is not visible");
  checkRect("Q rect", r[4].rect, rect(150, 150, 250, 250));
  checkRect("Q clip is P", r[4].clip, rect(100, 100, 300, 300));
  checkRect("grandchild clip = P and Q", r[5].clip, rect(150, 150, 250, 250));
  checkRect("grandchild rect", r[5].rect, rect(130, 130, 330, 330));
  check(r[5].visible, "grandchild visible");
  check(r[6].clip_state == ClipState::unclipped && r[6].visible, "a node outside P is unclipped");

  // A clipping parent without area clips everything below it, explicitly.
  nodes = {rootNode(), anchored(0, {{0, 0}, {0, 0}}, {10, 10, 10, 90}), // zero width
           makeAbsolute(1, HorizontalMode::physical, {0, 0}, {50, 50}),
           makeAbsolute(2, HorizontalMode::physical, {0, 0}, {5, 5})};
  nodes[1].clip_children = true;
  nodes[2].clip_children = true;
  const auto empty = run(nodes, options(200, 200));
  check(!empty[1].visible, "zero width parent");
  check(empty[2].clip_state == ClipState::empty && !empty[2].visible, "the child is clipped away");
  check(empty[3].clip_state == ClipState::empty && !empty[3].visible, "and so is the grandchild");
  checkRect("empty clip rect is zero", empty[2].clip, rect(0, 0, 0, 0));

  // Two clips that do not meet: the second node lies outside the first, its child sees nothing.
  nodes = {rootNode(), anchored(0, {{0, 0}, {0, 0}}, {0, 0, 100, 100}),
           makeAbsolute(1, HorizontalMode::physical, {150, 0}, {100, 100}),
           makeAbsolute(2, HorizontalMode::physical, {0, 0}, {10, 10})};
  nodes[1].clip_children = true;
  nodes[2].clip_children = true;
  const auto disjoint = run(nodes, options(400, 400));
  check(disjoint[2].clip_state == ClipState::clipped && !disjoint[2].visible,
        "node 2 is outside P");
  check(disjoint[3].clip_state == ClipState::empty && !disjoint[3].visible,
        "P and node 2 are disjoint");
  // A clip that only touches an edge is empty (no area).
  nodes[2].position = {100, 0};
  check(run(nodes, options(400, 400))[3].clip_state == ClipState::empty,
        "touching rectangles have no area");

  // A child exactly on the clip edge is not visible; one pixel in is.
  nodes = {rootNode(), anchored(0, {{0, 0}, {0, 0}}, {0, 0, 100, 100}),
           makeAbsolute(1, HorizontalMode::physical, {100, 0}, {10, 10}),
           makeAbsolute(1, HorizontalMode::physical, {99, 0}, {10, 10})};
  nodes[1].clip_children = true;
  const auto edge = run(nodes, options(400, 400));
  check(!edge[2].visible && edge[3].visible, "visibility needs an area inside the clip");
}

void testScaleAndSnap() {
  // Scale 2: offsets double, anchors do not, results are physical pixels; the root is physical.
  std::vector<Node> nodes{rootNode(), anchored(0, {{0, 0}, {1, 1}}, {10, 20, -10, -20}),
                          anchored(0, {{0.5F, 0.5F}, {0.5F, 0.5F}}, {-5, -5, 5, 5})};
  auto r = run(nodes, options(800, 600, Direction::ltr, 2.0F));
  checkRect("scale 2 margins", r[1].rect, rect(20, 40, 780, 560));
  checkRect("scale 2 centre", r[2].rect, rect(390, 290, 410, 310));
  r = run(nodes, options(800, 600, Direction::ltr, 1.5F));
  checkRect("scale 1.5 margins", r[1].rect, rect(15, 30, 785, 570));
  checkRect("scale 1.5 centre", r[2].rect, rect(392.5F, 292.5F, 407.5F, 307.5F));
  r = run(nodes, options(800, 600, Direction::ltr, 1.5F, SnapPolicy::edges));
  // Half up: 392.5 -> 393, 407.5 -> 408 (the width stays 15), 292.5 -> 293, 307.5 -> 308.
  checkRect("scale 1.5 centre snapped", r[2].rect, rect(393, 293, 408, 308));
  check(r[2].local_rect.min.x == 393.0F, "local space of a snapped child of the root");

  // Edges, not sizes: two neighbours at 4.5 pixels share the edge, which snaps once.
  std::vector<Node> pair{rootNode(), anchored(0, {{0, 0}, {0, 0}}, {0, 0, 3, 3}),
                         anchored(0, {{0, 0}, {0, 0}}, {3, 0, 6, 3})};
  const auto snapped = run(pair, options(100, 100, Direction::ltr, 1.5F, SnapPolicy::edges));
  checkRect("first", snapped[1].rect, rect(0, 0, 5, 5));  // 4.5 -> 5
  checkRect("second", snapped[2].rect, rect(5, 0, 9, 5)); // 9 -> 9
  const auto exact = run(pair, options(100, 100, Direction::ltr, 1.5F, SnapPolicy::none));
  checkRect("first, none", exact[1].rect, rect(0, 0, 4.5F, 4.5F));
  checkRect("second, none", exact[2].rect, rect(4.5F, 0, 9, 4.5F));
  // The rounding rule is half up, also below zero: -0.5 -> 0, -1.5 -> -1, -2.5 -> -2.
  std::vector<Node> negative{rootNode(), anchored(0, {{0, 0}, {0, 0}}, {-0.5F, -1.5F, 10, 10}),
                             anchored(0, {{0, 0}, {0, 0}}, {-2.5F, 0, 10, 0.4F})};
  const auto neg = run(negative, options(100, 100, Direction::ltr, 1.0F, SnapPolicy::edges));
  checkRect("negative edges", neg[1].rect, rect(0, -1, 10, 10));
  checkRect("negative edges 2", neg[2].rect, rect(-2, 0, 10, 0));
  // The root is snapped too, and children are inside their parent's snapped rectangle.
  const auto fractional = run({rootNode(), anchored(0, {{0, 0}, {1, 1}}, {0, 0, 0, 0})},
                              options(800.4F, 600.5F, Direction::ltr, 1.0F, SnapPolicy::edges));
  checkRect("snapped root", fractional[0].rect, rect(0, 0, 800, 601));
  checkRect("snapped fill", fractional[1].rect, rect(0, 0, 800, 601));
  // Local space after snapping is the difference of snapped edges: integers.
  std::vector<Node> inner{rootNode(), anchored(0, {{0, 0}, {0, 0}}, {10.4F, 10.4F, 110.6F, 60.5F}),
                          anchored(1, {{0, 0}, {1, 1}}, {1.2F, 1.2F, -1.2F, -1.2F})};
  const auto in = run(inner, options(300, 300, Direction::ltr, 1.0F, SnapPolicy::edges));
  checkRect("outer snapped", in[1].rect, rect(10, 10, 111, 61));
  checkRect("inner snapped", in[2].rect, rect(12, 12, 109, 59)); // 11.6, 109.4, 59.3
  checkRect("inner local", in[2].local_rect, rect(2, 2, 99, 49));
}

} // namespace

int main() {
  test_name = "ui.anchors";
  testAnchors();
  testNesting();
  testDirection();
  testMinMax();
  testAbsolute();
  testClip();
  testScaleAndSnap();
  return finish("anchors");
}
