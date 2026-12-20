// #300 part 2: scrolling input. The wheel (pixel and line units, the scale, per-axis routing to
// the innermost container that can move, chaining outwards, ends, diagonal splits, rtl, occlusion),
// drag scrolling (the threshold, a click below it, a drag cancelling the press, nested containers,
// clamping, the direction rule, release / leave / focus loss), `scrollIntoView` and its chain, and
// the errors. CPU-only: links Ui alone.
#include "ui_scroll_support.hpp"

#include <limits>

namespace {
using namespace ui_test;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

ScrollRig listRig(bool hit_rows, const LayoutOptions &lopts = options(400, 300)) {
  ScrollRig rig;
  rig.setup(listTree(10), lopts);
  if (hit_rows) {
    rig.hide_hover = true;
    for (std::size_t i = 2; i < rig.nodes.size(); ++i) {
      rig.flags[i] = pointer_node;
    }
  }
  return rig;
}

/// Outer vertical container (node 1, 200 x 100) holding a block (node 2, 200 x 150) and, below it,
/// an inner vertical list (node 3, 200 x 100 at y 150) of ten 200 x 30 rows (nodes 4..13).
ScrollRig nestedRig(bool hit_rows) {
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 0, 0, 200, 100, ScrollAxes::vertical),
                             box(1, 0, 0, 200, 150),
                             scrollBox(1, 0, 150, 200, 100, ScrollAxes::vertical)};
  for (int i = 0; i < 10; ++i) {
    nodes.push_back(box(3, 0, static_cast<float>(30 * i), 200, 30));
  }
  ScrollRig rig;
  rig.setup(nodes, options(400, 300));
  if (hit_rows) {
    rig.hide_hover = true;
    for (std::size_t i = 4; i < nodes.size(); ++i) {
      rig.flags[i] = pointer_node;
    }
  }
  return rig;
}

// --- the wheel ---------------------------------------------------------------------------------

void testWheelBasics() {
  ScrollRig rig = listRig(false);
  check(rig.send(wheel(0, 40)).empty(), "without a known pointer the wheel does nothing");
  rig.send(moveTo(50, 50));
  check(rig.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,40) delta=(0,40)\n",
        "a wheel of 40 pixels scrolls down by 40");
  check(rig.offsets[1].y == 40.0F, "the rig stored it");
  check(rig.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,80) delta=(0,40)\n",
        "and again: events carry the absolute new offset");
  check(rig.send(wheel(0, 1, ScrollUnit::lines)) ==
            "scroll_changed node=1 offset=(0,110) delta=(0,30)\n",
        "one line is lines_to_pixels (30) pixels");
  check(rig.send(wheel(0, -2.5F, ScrollUnit::lines)) ==
            "scroll_changed node=1 offset=(0,35) delta=(0,-75)\n",
        "2.5 lines up");
  check(rig.send(wheel(0, -1000)) == "scroll_changed node=1 offset=(0,0) delta=(0,-35)\n",
        "up beyond the start: clamped, the delta is what was applied");
  check(rig.send(wheel(0, -5)).empty(), "at the start, scrolling up does nothing");
  check(rig.send(wheel(0, 1000)) == "scroll_changed node=1 offset=(0,200) delta=(0,200)\n",
        "down beyond the end: clamped");
  check(rig.send(wheel(0, 1)).empty(), "at the end, scrolling down does nothing");
  check(rig.send(wheel(0, 0)).empty(), "a zero delta does nothing");
  check(rig.send(wheel(30, 0)).empty(), "a horizontal wheel on a vertical container does nothing");
  rig.send(moveTo(250, 50));
  rig.offsets[1] = {0.0F, 0.0F};
  rig.relayout();
  check(rig.send(wheel(0, 40)).empty(), "the pointer is outside the list");
  rig.send(moveTo(99.5F, 99.5F));
  check(rig.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,40) delta=(0,40)\n",
        "the last pixel of the list counts");
  rig.send(moveTo(100.0F, 50.0F));
  check(rig.send(wheel(0, 40)).empty(), "the half-open edge: x = 100 is outside");

  // The events themselves are values: the library wrote nothing.
  ScrollRig quiet = listRig(false);
  quiet.apply = false;
  quiet.send(moveTo(50, 50));
  quiet.send(wheel(0, 40));
  quiet.send(wheel(0, 40));
  check(quiet.offsets[1].y == 0.0F, "processEvent does not write the application's offsets");
  check(quiet.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,40) delta=(0,40)\n",
        "without applying, the same input gives the same event");
}

void testWheelScale() {
  // Scale 2: rows are 60 px, the list 200 px, max 400 px = 200 logical. A 40 px wheel is 20
  // logical units, and the events and the stored offsets are logical.
  ScrollRig rig = listRig(false, options(800, 600, Direction::ltr, 2.0F));
  rig.send(moveTo(100, 100));
  check(rig.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,20) delta=(0,20)\n",
        "40 physical pixels at scale 2 are 20 logical units");
  check(rig.send(wheel(0, 1, ScrollUnit::lines)) ==
            "scroll_changed node=1 offset=(0,35) delta=(0,15)\n",
        "a line is 30 PHYSICAL pixels: 15 logical");
  check(rig.results[1].scroll.offset_px.y == 70.0F, "the layout moved the content by 70 px");
  check(rig.send(wheel(0, 100000)) == "scroll_changed node=1 offset=(0,200) delta=(0,165)\n",
        "clamped at the logical maximum");
  // A fractional scale and a snapped layout.
  ScrollRig frac = listRig(false, options(600, 450, Direction::ltr, 1.5F, SnapPolicy::edges));
  frac.send(moveTo(60, 60));
  const std::string text = frac.send(wheel(0, 45));
  check(text == "scroll_changed node=1 offset=(0,30) delta=(0,30)\n",
        "45 px at scale 1.5 are 30 logical units: " + text);
}

void testWheelChaining() {
  ScrollRig rig = nestedRig(false);
  // The pointer is over the inner list once the outer is scrolled to the end; at first the inner
  // list is below the outer viewport (it starts at y 150, the viewport ends at 100).
  rig.send(moveTo(50, 50));
  check(rig.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,40) delta=(0,40)\n",
        "over the block only the outer container is under the pointer");
  check(rig.send(wheel(0, 1000)) == "scroll_changed node=1 offset=(0,150) delta=(0,110)\n",
        "the outer container ends at 150 (content 250, viewport 100)");
  // Now the inner list [0, 100) on screen. The innermost container takes the wheel first.
  check(rig.send(wheel(0, 50)) == "scroll_changed node=3 offset=(0,50) delta=(0,50)\n",
        "the innermost container that can scroll down takes it");
  check(rig.send(wheel(0, 1000)) == "scroll_changed node=3 offset=(0,200) delta=(0,150)\n",
        "to its end");
  check(rig.send(wheel(0, 10)).empty(),
        "the inner is at its end and the outer too: nothing happens");
  check(rig.send(wheel(0, -60)) == "scroll_changed node=3 offset=(0,140) delta=(0,-60)\n",
        "up: the inner can still scroll up, so it takes it");
  // Chain to the outer: put the inner at the end and the outer in the middle.
  rig.offsets[3] = {0.0F, 200.0F};
  rig.offsets[1] = {0.0F, 40.0F};
  rig.relayout();
  rig.send(moveTo(50, 50)); // over the inner list [110, 210) is partly visible: y 50 is the block
  check(rig.send(wheel(0, 10)) == "scroll_changed node=1 offset=(0,50) delta=(0,10)\n",
        "over the block only the outer can take it");
  rig.offsets[1] = {0.0F, 60.0F};
  rig.offsets[3] = {0.0F, 200.0F};
  rig.relayout();
  rig.send(moveTo(50, 95));
  const std::string chained = rig.send(wheel(0, 25));
  check(chained == "scroll_changed node=1 offset=(0,85) delta=(0,25)\n",
        "the inner is at its end, so the wheel chains to the outer: " + chained);
  // Both ends: outer at its end.
  rig.offsets[1] = {0.0F, 150.0F};
  rig.relayout();
  rig.send(moveTo(50, 50));
  check(rig.send(wheel(0, 10)).empty(), "both containers at their ends: no-op");
  check(rig.send(wheel(0, -10)) == "scroll_changed node=3 offset=(0,190) delta=(0,-10)\n",
        "the reverse direction goes to the innermost that can move up");
  rig.offsets[3] = {0.0F, 0.0F};
  rig.relayout();
  check(rig.send(wheel(0, -10)) == "scroll_changed node=1 offset=(0,140) delta=(0,-10)\n",
        "the inner at its start chains upwards to the outer");
}

void testWheelDiagonal() {
  // A both-axes container takes a diagonal wheel as ONE event.
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::both),
                             box(1, 0, 0, 300, 400)};
  ScrollRig both;
  both.setup(nodes, options(400, 300));
  both.send(moveTo(50, 50));
  check(both.send(wheel(30, 20)) == "scroll_changed node=1 offset=(30,20) delta=(30,20)\n",
        "one event for both axes");
  both.offsets[1] = {200.0F, 0.0F};
  both.relayout();
  check(both.send(wheel(30, 20)) == "scroll_changed node=1 offset=(200,20) delta=(0,20)\n",
        "x is at its end: only y moves, in the same event");
  both.offsets[1] = {200.0F, 300.0F};
  both.relayout();
  check(both.send(wheel(30, 20)).empty(), "both ends: nothing");
  check(both.send(wheel(-30, 20)) == "scroll_changed node=1 offset=(170,300) delta=(-30,0)\n",
        "x can go back, y cannot go on");

  // An inner VERTICAL list inside an outer HORIZONTAL container: the axes are routed on their own.
  nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal), box(1, 0, 0, 400, 100),
           scrollBox(1, 0, 0, 100, 100, ScrollAxes::vertical), box(3, 0, 0, 100, 400)};
  ScrollRig split;
  split.setup(nodes, options(400, 300));
  split.send(moveTo(50, 50));
  check(split.send(wheel(30, 20)) == "scroll_changed node=3 offset=(0,20) delta=(0,20)\n"
                                     "scroll_changed node=1 offset=(30,0) delta=(30,0)\n",
        "y goes to the inner, x chains to the outer: two events, innermost first");
  split.offsets[3] = {0.0F, 300.0F};
  split.relayout();
  check(split.send(wheel(30, 20)) == "scroll_changed node=1 offset=(60,0) delta=(30,0)\n",
        "the inner is at the end in y: that part is dropped, x still moves the outer");
  check(split.send(wheel(0, 20)).empty(), "and a pure y wheel does nothing");
}

void testWheelRtl() {
  // A both-axes container in an rtl root, children placed logically: offset 0 is the START
  // (right). A wheel to the RIGHT (positive x) moves the view right: the offset goes back to 0.
  Node container = scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal);
  container.horizontal = HorizontalMode::logical;
  std::vector<Node> nodes = {rootNode(), container,
                             makeAbsolute(1, HorizontalMode::logical, {0, 0}, {300, 100})};
  ScrollRig rig;
  rig.setup(nodes, options(400, 300, Direction::rtl));
  rig.send(moveTo(350, 50));
  check(rig.send(wheel(30, 0)).empty(),
        "rtl: at the start (right), moving the view right: nothing");
  check(rig.send(wheel(-30, 0)) == "scroll_changed node=1 offset=(30,0) delta=(30,0)\n",
        "rtl: the view moves left: the offset grows");
  check(rig.send(wheel(-1000, 0)) == "scroll_changed node=1 offset=(200,0) delta=(170,0)\n",
        "rtl: to the end");
  check(rig.send(wheel(50, 0)) == "scroll_changed node=1 offset=(150,0) delta=(-50,0)\n",
        "rtl: the view moves right");
  checkRect("the content sits 150 to the right of its start", rig.results[2].rect,
            rect(250, 0, 550, 100));
}

void testWheelOcclusion() {
  // A scrim above the list swallows the wheel; a scroll container above takes it.
  std::vector<Node> nodes = listTree(10);
  nodes.push_back(box(0, 0, 0, 400, 300)); // node 12, a scrim over everything
  ScrollRig rig;
  rig.setup(nodes, options(400, 300));
  rig.hide_hover = true;
  rig.flags[12] = NodeInteraction{false, true, false, true}; // blocks_input
  rig.send(moveTo(50, 50));
  check(rig.send(wheel(0, 40)).empty(), "a blocking node above the list: the list gets nothing");
  rig.flags[12] = inert_node;
  check(rig.send(wheel(0, 40)) == "scroll_changed node=1 offset=(0,40) delta=(0,40)\n",
        "an inert node above does not stop the wheel");
  rig.flags[12] = pointer_node;
  check(rig.send(wheel(0, 40)).empty(), "a hit-testable node above the list swallows it");

  // The scrim is BELOW a second list that lies over it.
  nodes = listTree(10);
  nodes.push_back(scrollBox(0, 0, 0, 100, 100, ScrollAxes::vertical)); // node 12 above the list
  nodes.push_back(box(12, 0, 0, 100, 500));                            // its content
  ScrollRig over;
  over.setup(nodes, options(400, 300));
  over.flags[5] = pointer_node; // a hit-testable row of the lower list
  over.send(moveTo(50, 50));
  check(over.send(wheel(0, 40)) == "scroll_changed node=12 offset=(0,40) delta=(0,40)\n",
        "the container that is on top (later in array order) takes the wheel");
}

void testWheelDuringDrag() {
  ScrollRig rig = listRig(true);
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  rig.send(moveTo(50, 30));
  check(rig.state.dragged == 1, "a drag is active");
  check(rig.send(wheel(0, 40)).empty(), "the wheel is ignored during a drag");
}

// --- drag --------------------------------------------------------------------------------------

void testDragBasics() {
  ScrollRig rig = listRig(true);
  rig.send(moveTo(50, 50)); // row 1 is [30, 60): node 3
  check(rig.send(pressButton()) == "pointer_down node=3 button=primary at=(50,50)\n",
        "press on a row");
  // Below the threshold (4 px: distance 3) it is still a press.
  check(rig.send(moveTo(50, 47)) == "pointer_moved node=3 button=primary at=(50,47)\n",
        "a move below the threshold is an ordinary press move");
  check(rig.send(releaseButton()) == "pointer_up node=3 button=primary at=(50,47)\n"
                                     "click node=3 button=primary at=(50,47)\n",
        "a click still works below the threshold");

  // Exactly the threshold is not past it; beyond it the press becomes a drag.
  rig.send(pressButton());
  check(rig.send(moveTo(50, 46)) == "pointer_moved node=3 button=primary at=(50,46)\n",
        "distance exactly 4 does not start a drag");
  check(rig.send(moveTo(50, 40)) == "cancelled node=3 button=primary reason=became_drag\n"
                                    "drag_started node=1 button=primary at=(50,40)\n",
        "past the threshold: the press is cancelled and the list is dragged");
  check(rig.state.pressed == no_node && rig.state.dragged == 1, "state: no press, a drag");
  check(
      rig.send(moveTo(50, 30)) == "scroll_changed node=1 offset=(0,10) delta=(0,10)\n",
      "the content follows the pointer: moving up 10 scrolls down 10 (from where the drag began)");
  check(rig.send(moveTo(50, 0)) == "scroll_changed node=1 offset=(0,40) delta=(0,30)\n", "more");
  check(rig.send(moveTo(50, 0)).empty() == true, "no movement, no event");
  check(rig.send(moveTo(50, 20)) == "scroll_changed node=1 offset=(0,20) delta=(0,-20)\n",
        "the offset follows the pointer back");
  check(rig.send(releaseButton()) == "drag_ended node=1 button=primary at=(50,20)\n",
        "the release ends the drag: no pointer_up and no click");
  check(rig.state.dragged == no_node, "the drag is over");
  // A new press after a drag works.
  rig.send(moveTo(50, 50));
  const std::string again = rig.send(pressButton());
  check(again.find("pointer_down") != std::string::npos, "a new press works: " + again);
  rig.send(releaseButton());
}

void testDragDirectionAndClamp() {
  ScrollRig rig = listRig(true);
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  // At offset 0 dragging DOWN (content moves down: offset would go negative) cannot scroll: still a
  // press, however far.
  check(rig.send(moveTo(50, 80)) == "pointer_moved node=3 button=primary at=(50,80)\n",
        "dragging down at the start: no drag");
  check(rig.send(moveTo(50, 90)).find("drag_started") == std::string::npos, "still no drag");
  // Back above the press position: the direction changes to one the list can follow.
  const std::string started = rig.send(moveTo(50, 40));
  check(started == "cancelled node=3 button=primary reason=became_drag\n"
                   "drag_started node=1 button=primary at=(50,40)\n",
        "dragging up works: " + started);
  rig.send(releaseButton());

  // Clamped at the end: an offset of 190, a drag of 30 up gives 200, not 220; coming back follows
  // the pointer from where the drag began.
  rig.offsets[1] = {0.0F, 190.0F};
  rig.relayout();
  rig.send(moveTo(50, 60));
  rig.send(pressButton());
  rig.send(moveTo(50, 50)); // drag starts here (origin y 50, offset 190)
  check(rig.state.dragged == 1, "drag active at 190");
  check(rig.send(moveTo(50, 45)) == "scroll_changed node=1 offset=(0,195) delta=(0,5)\n", "195");
  check(rig.send(moveTo(50, 20)) == "scroll_changed node=1 offset=(0,200) delta=(0,5)\n",
        "clamped at 200");
  check(rig.send(moveTo(50, 10)).empty(), "further up: nothing more");
  check(rig.send(moveTo(50, 45)) == "scroll_changed node=1 offset=(0,195) delta=(0,-5)\n",
        "back at 45 the absolute position gives 195 again");
  check(rig.send(moveTo(50, 80)) == "scroll_changed node=1 offset=(0,160) delta=(0,-35)\n",
        "and follows down");
  check(rig.send(moveTo(50, 400)) == "scroll_changed node=1 offset=(0,0) delta=(0,-160)\n",
        "clamped at the start");
  rig.send(releaseButton());
}

void testDragCaptureAndButtons() {
  ScrollRig rig = listRig(true);
  rig.opts.capture = CapturePolicy::automatic_while_pressed;
  rig.send(moveTo(50, 50));
  check(rig.send(pressButton()) == "pointer_down node=3 button=primary at=(50,50)\n"
                                   "capture_began node=3\n",
        "press with capture");
  check(rig.send(moveTo(50, 40)) == "cancelled node=3 button=primary reason=became_drag\n"
                                    "capture_ended node=3\n"
                                    "drag_started node=1 button=primary at=(50,40)\n",
        "the capture ends with the cancelled press, then the drag starts");
  check(rig.send(releaseButton()) == "drag_ended node=1 button=primary at=(50,40)\n",
        "the release ends the drag");
  rig.opts.capture = CapturePolicy::none;

  // A secondary button never drags.
  rig.send(moveTo(50, 50));
  rig.send(pressButton(secondary_button));
  const std::string moved = rig.send(moveTo(50, 10));
  check(moved == "pointer_moved node=3 button=secondary at=(50,10)\n",
        "a secondary press is never a drag: " + moved);
  rig.send(releaseButton(secondary_button));

  // A second button during a drag is ignored, and so is its release.
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  rig.send(moveTo(50, 30));
  check(rig.send(pressButton(secondary_button)).empty(), "a second press during a drag: nothing");
  check(rig.send(releaseButton(secondary_button)).empty(), "its release: nothing");
  check(rig.state.dragged == 1, "the drag goes on");
  check(rig.send(moveTo(50, 20)) == "scroll_changed node=1 offset=(0,10) delta=(0,10)\n",
        "and keeps scrolling");
  // The pointer leaving the window ends the drag.
  check(rig.send(PointerLeft{}) == "drag_ended node=1 button=primary at=(50,20)\n",
        "leaving the window ends the drag");
  check(rig.state.dragged == no_node && !rig.state.pointer_known, "no drag, pointer unknown");

  // Losing the window focus ends it too.
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  rig.send(moveTo(50, 20));
  check(rig.state.dragged == 1, "a drag again");
  check(rig.send(WindowFocusChanged{false}) == "drag_ended node=1 button=primary at=(50,20)\n",
        "window focus lost ends the drag");

  // A press on nothing (no target) never becomes a drag.
  ScrollRig bare = listRig(false);
  bare.send(moveTo(50, 50));
  check(bare.send(pressButton()).empty(), "a press on an inert area starts no press");
  check(bare.send(moveTo(50, 10)).empty(), "so it cannot become a drag");
}

void testDragOnContainerItself() {
  ScrollRig rig = listRig(false);
  rig.flags[1] = pointer_node; // the list itself is the target of the press
  rig.send(moveTo(50, 50));
  rig.hide_hover = true;
  check(rig.send(pressButton()) == "pointer_down node=1 button=primary at=(50,50)\n",
        "press on the container");
  const std::string text = rig.send(moveTo(50, 30));
  check(text == "cancelled node=1 button=primary reason=became_drag\n"
                "drag_started node=1 button=primary at=(50,30)\n",
        "a container that is its own press target is dragged: " + text);
}

void testDragNested() {
  ScrollRig rig = nestedRig(true);
  rig.offsets[1] = {0.0F, 150.0F}; // the inner list fills the outer viewport
  rig.relayout();
  rig.send(moveTo(50, 50)); // inner row 1 (offset 0): node 5
  rig.send(pressButton());
  const std::string text = rig.send(moveTo(50, 30));
  check(text == "cancelled node=5 button=primary reason=became_drag\n"
                "drag_started node=3 button=primary at=(50,30)\n",
        "the innermost container that can move takes the drag: " + text);
  rig.send(releaseButton());

  // With the inner list at its end, dragging up falls to the outer container, which is also at
  // its end here: nothing can move up, so there is no drag.
  rig.offsets[3] = {0.0F, 200.0F};
  rig.relayout();
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  check(rig.send(moveTo(50, 20)).find("drag_started") == std::string::npos,
        "nothing can move in that direction: no drag");
  rig.send(releaseButton());
  // The outer container in the middle: the inner (at its end) cannot follow, the outer can.
  rig.offsets[1] = {0.0F, 100.0F};
  rig.relayout();
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  const std::string outer = rig.send(moveTo(50, 40));
  check(outer.find("drag_started node=1 ") != std::string::npos,
        "the inner list cannot move up, so the outer is dragged: " + outer);
  rig.send(releaseButton());
  // Dragging down in the same situation: the inner list CAN move that way.
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  const std::string inner = rig.send(moveTo(50, 62));
  check(inner.find("drag_started node=3 ") != std::string::npos,
        "down: the innermost can move: " + inner);
}

void testDragRtl() {
  Node container = scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal);
  container.horizontal = HorizontalMode::logical;
  std::vector<Node> nodes = {rootNode(), container,
                             makeAbsolute(1, HorizontalMode::logical, {0, 0}, {300, 100})};
  ScrollRig rig;
  rig.setup(nodes, options(400, 300, Direction::rtl));
  rig.flags[2] = pointer_node;
  rig.hide_hover = true;
  rig.send(moveTo(350, 50));
  rig.send(pressButton());
  // At the start (offset 0, the content reaching out to the LEFT) dragging LEFT would move the
  // content further from its start: not possible.
  check(rig.send(moveTo(320, 50)).find("drag_started") == std::string::npos,
        "rtl: dragging left at the start is not a drag");
  // Dragging RIGHT: the content follows the pointer to the right, revealing the left part.
  check(rig.send(moveTo(380, 50)).find("drag_started node=1") != std::string::npos,
        "rtl: dragging right starts");
  check(rig.send(moveTo(410, 50)) == "scroll_changed node=1 offset=(30,0) delta=(30,0)\n",
        "rtl: 30 px right is offset 30");
}

void testDragStale() {
  // The application has not applied the events yet: the absolute drag position does not depend on
  // it, so two moves without applying give the right second event.
  ScrollRig rig = listRig(true);
  rig.apply = false;
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  rig.send(moveTo(50, 40));
  check(rig.send(moveTo(50, 30)) == "scroll_changed node=1 offset=(0,10) delta=(0,10)\n",
        "first update");
  check(rig.send(moveTo(50, 20)) == "scroll_changed node=1 offset=(0,20) delta=(0,20)\n",
        "second update relative to the STORED offset (0): absolute, not accumulated");
}

// --- scrollIntoView ----------------------------------------------------------------------------

ScrollIntoViewOptions margin(float m) { return ScrollIntoViewOptions{m}; }

terreate::Result<ScrollOffset> into(const ScrollRig &rig, std::uint32_t container,
                                    std::uint32_t target, float m = 0.0F) {
  return scrollIntoView(rig.nodes, rig.results, rig.offsets, container, target, margin(m));
}

void testScrollIntoView() {
  ScrollRig rig = listRig(false);
  // Row 5 (node 7) is at [150, 180): below the viewport [0, 100): minimal movement aligns its end.
  auto r = into(rig, 1, 7);
  check(r && r->x == 0.0F && r->y == 80.0F, "below: end aligned, offset 80");
  r = into(rig, 1, 3); // row 1, [30, 60): already visible
  check(r && r->y == 0.0F, "already visible: unchanged");
  r = into(rig, 1, 4); // row 2, [60, 90)
  check(r && r->y == 0.0F, "fully visible");
  r = into(rig, 1, 5); // row 3, [90, 120): partly below
  check(r && r->y == 20.0F, "partly below: 20 more");
  rig.offsets[1] = {0.0F, 100.0F};
  rig.relayout();
  r = into(rig, 1, 2); // row 0 at [-100, -70)
  check(r && r->y == 0.0F, "above: start aligned (offset 0)");
  r = into(rig, 1, 5); // row 3 at [-10, 20): partly above
  check(r && r->y == 90.0F, "partly above: start aligned, offset 90");
  r = into(rig, 1, 6); // row 4 at [20, 50): visible
  check(r && r->y == 100.0F, "visible: the offset stays");
  // The end is clamped: the last row.
  r = into(rig, 1, 11);
  check(r && r->y == 200.0F, "the last row: offset 200");
  // A margin keeps the target away from the edges.
  r = into(rig, 1, 7, 10.0F); // row 5 at [50, 80): inside [10, 90]
  check(r && r->y == 100.0F, "with a margin, still inside");
  r = into(rig, 1, 8, 10.0F); // row 6 at [80, 110): end 110 above 90: +20
  check(r && r->y == 120.0F, "with a margin of 10: aligned 10 above the end");
  r = into(rig, 1, 4, 10.0F); // row 2 at [-40, -10): start -40 below 10: -50
  check(r && r->y == 50.0F, "with a margin, from above");
  r = into(rig, 1, 7,
           60.0F); // twice the margin is above the viewport: ignored; row 5 at [50, 80) is inside
  check(r && r->y == 100.0F, "a margin with no room is ignored on that axis");
  r = into(rig, 1, 8, 50.0F); // exactly no room: ignored too; row 6 at [80, 110) is 10 below
  check(r && r->y == 110.0F, "a margin of half the viewport is ignored");

  // A target larger than the viewport aligns its nearest edge.
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::vertical),
                             box(1, 0, 0, 100, 250), box(1, 0, 250, 100, 250)};
  ScrollRig tall;
  tall.setup(nodes, options(400, 300));
  r = into(tall, 1, 2);
  check(r && r->y == 0.0F, "a tall target at the start: start edge");
  tall.offsets[1] = {0.0F, 100.0F};
  tall.relayout();
  r = into(tall, 1, 2); // [-100, 150) in a [0,100) view: |start| 100, |end| 50
  check(r && r->y == 150.0F, "a tall target whose end is nearer: end aligned");
  tall.offsets[1] = {0.0F, 40.0F};
  tall.relayout();
  r = into(tall, 1, 2); // [-40, 210): |start| 40, |end| 110
  check(r && r->y == 0.0F, "a tall target whose start is nearer: start aligned");

  // Horizontal and both axes.
  nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::both), box(1, 0, 0, 500, 500),
           box(1, 350, 420, 40, 40)};
  ScrollRig both;
  both.setup(nodes, options(400, 300));
  r = into(both, 1, 3);
  check(r && r->x == 290.0F && r->y == 360.0F, "both axes at once: (290, 360)");

  // Offsets applied since the layout (stale results) are accounted for.
  ScrollRig stale = listRig(false);
  stale.offsets[1] = {0.0F, 50.0F}; // no relayout: the results are for offset 0
  r = into(stale, 1, 2);
  check(r && r->y == 0.0F, "stale layout: row 0 is above at the stored offset 50");
  stale.relayout();
  auto fresh = into(stale, 1, 2);
  check(fresh && fresh->y == r->y, "the same answer after the relayout");
  // An offset beyond the maximum is clamped as the layout does.
  stale.offsets[1] = {0.0F, 9999.0F};
  r = into(stale, 1, 11);
  check(r && r->y == 200.0F, "the stored offset is clamped");
}

void testScrollIntoViewChain() {
  // Outer (node 1, viewport 100): a 150 block then the inner list (node 3, 100 high) at y 150.
  ScrollRig rig = nestedRig(false);
  // Target: inner row 8 (node 12): inner content [240, 270), the inner viewport [0, 100).
  auto chain = scrollIntoViewChain(rig.nodes, rig.results, rig.offsets, 12, margin(0.0F));
  check(chain.has_value() && chain->size() == 2, "two containers move");
  if (chain && chain->size() == 2) {
    check((*chain)[0].node == 1 && (*chain)[1].node == 3, "outer first, inner last");
    check((*chain)[1].offset.y == 170.0F, "the inner list scrolls the row to its end: 270 - 100");
    check((*chain)[0].offset.y == 150.0F,
          "the outer scrolls to its end: the list's bottom (250) minus the viewport");
    // Apply and lay out: the target is inside both viewports.
    rig.offsets[(*chain)[0].node] = (*chain)[0].offset;
    rig.offsets[(*chain)[1].node] = (*chain)[1].offset;
    rig.relayout();
    const Rect target = rig.results[12].rect;
    check(target.min.y >= rig.results[3].rect.min.y && target.max.y <= rig.results[3].rect.max.y,
          "inside the inner viewport");
    check(target.min.y >= 0 && target.max.y <= 100, "inside the outer viewport");
    check(rig.results[12].visible, "and visible");
    // Asking again changes nothing.
    auto again = scrollIntoViewChain(rig.nodes, rig.results, rig.offsets, 12, margin(0.0F));
    check(again && again->empty(), "nothing left to do");
  }
  // The single-container variant for each level.
  ScrollRig single = nestedRig(false);
  auto inner = scrollIntoView(single.nodes, single.results, single.offsets, 3, 12, margin(0.0F));
  check(inner && inner->y == 170.0F, "the inner level alone");
  auto outer = scrollIntoView(single.nodes, single.results, single.offsets, 1, 12, margin(0.0F));
  check(outer && outer->y == 150.0F,
        "the outer level alone: the target is far below, clamped at the outer maximum");
  // The block is larger than the viewport and aligned at its start already: no change. The inner
  // list starts below the viewport: the outer scrolls.
  auto none = scrollIntoViewChain(single.nodes, single.results, single.offsets, 2, margin(0.0F));
  check(none && none->empty(), "a block aligned at the start of the viewport does not move");
  auto list = scrollIntoViewChain(single.nodes, single.results, single.offsets, 3, margin(0.0F));
  check(list && list->size() == 1 && (*list)[0].node == 1 && (*list)[0].offset.y == 150.0F,
        "the inner list itself is only inside the outer container");
  auto root = scrollIntoViewChain(single.nodes, single.results, single.offsets, 0, margin(0.0F));
  check(root && root->empty(), "the root has no scroll ancestor");
}

void testScrollIntoViewRtl() {
  // Three 100 wide children placed from the START edge (the right) in an rtl root; the container is
  // 100 wide: offset 0 shows child 0; child 2 is at x [100, 200) to the left of the container
  // [300, 400).
  Node container = scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal);
  container.horizontal = HorizontalMode::logical;
  auto child = [](float x) { return makeAbsolute(1, HorizontalMode::logical, {x, 0}, {100, 100}); };
  const std::vector<Node> nodes = {rootNode(), container, child(0), child(100), child(200)};
  ScrollRig rig;
  rig.setup(nodes, options(400, 300, Direction::rtl));
  auto r = into(rig, 1, 4);
  check(r && r->x == 200.0F, "rtl: the last child needs offset 200");
  r = into(rig, 1, 3);
  check(r && r->x == 100.0F, "rtl: the middle child needs offset 100");
  rig.offsets[1] = {200.0F, 0.0F};
  rig.relayout();
  r = into(rig, 1, 2);
  check(r && r->x == 0.0F, "rtl: back to the first child");
  // Stale offsets (applied, not laid out): the answer matches the one after a relayout.
  rig.offsets[1] = {100.0F, 0.0F};
  auto stale = into(rig, 1, 4);
  rig.relayout();
  auto fresh = into(rig, 1, 4);
  check(stale && fresh && stale->x == fresh->x && stale->x == 200.0F, "rtl: stale equals fresh");
}

void testRevalidateDrop() {
  ScrollRig rig = listRig(true);
  rig.send(moveTo(50, 50));
  rig.send(pressButton());
  rig.send(moveTo(50, 30));
  check(rig.state.dragged == 1, "dragging");
  const std::vector<Node> tiny = {rootNode()};
  const auto tiny_results = run(tiny, options(400, 300));
  const std::vector<NodeInteraction> tiny_flags(1, inert_node);
  std::vector<InteractionEvent> events;
  InteractionState state = rig.state;
  state.hovered = no_node;
  check(revalidate(state, InteractionView{tiny, tiny_results, tiny_flags}, events).has_value(),
        "revalidate against a smaller tree");
  check(events.empty() && state.dragged == no_node, "a vanished container is dropped silently");

  // A layout result that cannot be used for scrolling is refused.
  std::vector<NodeLayout> bad = rig.results;
  bad[1].scroll.content_scale = 0.0F;
  std::vector<InteractionEvent> out;
  InteractionState fresh;
  check(hasError(processEvent(fresh, InteractionView{rig.nodes, bad, rig.flags, rig.offsets},
                              rig.opts, wheel(0, 1), out),
                 UiError::invalid_result),
        "a container result with scale 0");
  bad = rig.results;
  bad[1].scroll.max_offset.y = std::numeric_limits<float>::infinity();
  check(hasError(processEvent(fresh, InteractionView{rig.nodes, bad, rig.flags, rig.offsets},
                              rig.opts, wheel(0, 1), out),
                 UiError::invalid_result),
        "a container result with an infinite maximum");
}

void testScrollIntoViewErrors() {
  ScrollRig rig = listRig(false);
  auto bad = [&](terreate::Result<ScrollOffset> r, UiError e, const char *what) {
    check(hasError(r, e), what);
  };
  bad(into(rig, 2, 3), UiError::not_scroll_container, "a row is not a container");
  bad(into(rig, 1, 1), UiError::invalid_scroll_target, "the container is not its own target");
  bad(into(rig, 1, 0), UiError::invalid_scroll_target, "an ancestor is not a target");
  bad(into(rig, 1, 99), UiError::node_out_of_range, "target out of range");
  bad(into(rig, 99, 2), UiError::node_out_of_range, "container out of range");
  bad(into(rig, 1, 2, -1.0F), UiError::invalid_scroll_option, "negative margin");
  bad(into(rig, 1, 2, kNaN), UiError::non_finite_scroll, "NaN margin");
  bad(scrollIntoView(rig.nodes, rig.results, std::vector<ScrollOffset>(3), 1, 2, margin(0)),
      UiError::scroll_offsets_mismatch, "wrong offsets size");
  std::vector<ScrollOffset> nan_offsets = rig.offsets;
  nan_offsets[1].y = kNaN;
  bad(scrollIntoView(rig.nodes, rig.results, nan_offsets, 1, 2, margin(0)),
      UiError::non_finite_scroll, "NaN offset");
  std::vector<NodeLayout> fewer(rig.results.begin(), rig.results.end() - 1);
  bad(scrollIntoView(rig.nodes, fewer, rig.offsets, 1, 2, margin(0)),
      UiError::interaction_size_mismatch, "results of another length");
  bad(scrollIntoView({}, {}, {}, 0, 0, margin(0)), UiError::empty_tree, "empty arrays");
  std::vector<NodeLayout> unusable = rig.results;
  unusable[1].scroll.content_scale = 0.0F;
  bad(scrollIntoView(rig.nodes, unusable, rig.offsets, 1, 2, margin(0)), UiError::invalid_result,
      "a container result with scale 0");
  check(hasError(scrollIntoViewChain(rig.nodes, unusable, rig.offsets, 2, margin(0)),
                 UiError::invalid_result),
        "chain: a container result with scale 0");
  unusable = rig.results;
  unusable[1].scroll.max_offset.y = std::numeric_limits<float>::infinity();
  bad(scrollIntoView(rig.nodes, unusable, rig.offsets, 1, 2, margin(0)), UiError::invalid_result,
      "a container result with an infinite maximum");
  check(hasError(scrollIntoViewChain(rig.nodes, rig.results, rig.offsets, 99, margin(0)),
                 UiError::node_out_of_range),
        "chain: target out of range");
}

// --- errors ------------------------------------------------------------------------------------

void testInputErrors() {
  ScrollRig rig = listRig(false);
  rig.send(moveTo(50, 50));
  const InteractionState before = rig.state;
  rig.events.clear();
  auto fails = [&](const InputEvent &event, UiError error, const char *what) {
    std::vector<InteractionEvent> out = {InteractionEvent{}};
    InteractionState state = before;
    check(hasError(processEvent(state, rig.view(), rig.opts, event, out), error), what);
    check(out.size() == 1 && sameState(state, before), "nothing changed on failure");
  };
  fails(wheel(kNaN, 0), UiError::non_finite_scroll, "NaN delta x");
  fails(wheel(0, std::numeric_limits<float>::infinity()), UiError::non_finite_scroll,
        "infinite delta y");
  fails(Scrolled{{0, 1}, rawEnum<ScrollUnit>(0)}, UiError::invalid_event, "unit 0");
  fails(Scrolled{{0, 1}, rawEnum<ScrollUnit>(3)}, UiError::invalid_event, "unit 3");

  // Options.
  InteractionOptions o = rig.opts;
  auto optionFails = [&](InteractionOptions bad, UiError error, const char *what) {
    std::vector<InteractionEvent> out;
    InteractionState state = before;
    check(hasError(processEvent(state, rig.view(), bad, wheel(0, 1), out), error), what);
    check(out.empty(), "no output on failure");
  };
  o.lines_to_pixels = 0.0F;
  optionFails(o, UiError::invalid_scroll_option, "lines_to_pixels 0");
  o = rig.opts;
  o.lines_to_pixels = -1.0F;
  optionFails(o, UiError::invalid_scroll_option, "lines_to_pixels negative");
  o = rig.opts;
  o.lines_to_pixels = kNaN;
  optionFails(o, UiError::invalid_scroll_option, "lines_to_pixels NaN");
  o = rig.opts;
  o.drag_threshold = 0.0F;
  optionFails(o, UiError::invalid_scroll_option, "drag_threshold 0");
  o.drag_threshold = std::numeric_limits<float>::infinity();
  optionFails(o, UiError::invalid_scroll_option, "drag_threshold infinite");
  o = rig.opts;
  o.tab_wrap = rawEnum<TabWrap>(9);
  optionFails(o, UiError::invalid_event, "an unnamed enumeration is still invalid_event");
  check(validate(rig.opts).has_value(), "the good options validate");

  // The view: the offsets and the results must agree with the nodes.
  std::vector<InteractionEvent> out;
  InteractionState state = before;
  const std::vector<ScrollOffset> few(2);
  check(hasError(processEvent(state, InteractionView{rig.nodes, rig.results, rig.flags, few},
                              rig.opts, wheel(0, 1), out),
                 UiError::scroll_offsets_mismatch),
        "wrong offsets size");
  check(hasError(processEvent(state, InteractionView{rig.nodes, rig.results, rig.flags}, rig.opts,
                              wheel(0, 1), out),
                 UiError::scroll_offsets_mismatch),
        "a scroll container without offsets");
  std::vector<ScrollOffset> nan = rig.offsets;
  nan[1].x = kNaN;
  check(hasError(processEvent(state, InteractionView{rig.nodes, rig.results, rig.flags, nan},
                              rig.opts, wheel(0, 1), out),
                 UiError::non_finite_scroll),
        "NaN offset of a container");
  std::vector<NodeLayout> mismatch = rig.results;
  mismatch[1].scroll.container = false;
  check(hasError(processEvent(state, InteractionView{rig.nodes, mismatch, rig.flags, rig.offsets},
                              rig.opts, wheel(0, 1), out),
                 UiError::invalid_result),
        "results that disagree with the nodes about the container");
  // Without scroll containers, the offsets may be left out.
  const std::vector<Node> plain = {rootNode(), box(0, 0, 0, 10, 10)};
  const auto plain_results = run(plain, options(100, 100));
  const std::vector<NodeInteraction> plain_flags(2, inert_node);
  check(processEvent(state, InteractionView{plain, plain_results, plain_flags}, rig.opts,
                     wheel(0, 1), out)
            .has_value(),
        "no containers: no offsets needed");
  check(out.empty(), "and the wheel does nothing");

  // The state: a drag index out of range, an inconsistent drag.
  InteractionState bad = before;
  bad.dragged = 99;
  check(hasError(processEvent(bad, rig.view(), rig.opts, wheel(0, 1), out),
                 UiError::node_out_of_range),
        "a dragged node out of range");
  bad = before;
  bad.dragged = 1;
  bad.drag_button = Button{PointerButton::primary, 3};
  check(hasError(processEvent(bad, rig.view(), rig.opts, wheel(0, 1), out), UiError::invalid_state),
        "an invalid drag button");
  bad = before;
  bad.dragged = 1;
  bad.pressed = 2;
  bad.pressed_button = primary_button;
  check(hasError(processEvent(bad, rig.view(), rig.opts, wheel(0, 1), out), UiError::invalid_state),
        "a drag and a press at once");
  bad = before;
  bad.pointer_known = false;
  bad.hovered = no_node;
  bad.dragged = 1;
  check(hasError(processEvent(bad, rig.view(), rig.opts, wheel(0, 1), out), UiError::invalid_state),
        "a drag with an unknown pointer");

  // revalidate: a dragged node that stops being a container ends the drag; a removed one is
  // dropped.
  ScrollRig drag = listRig(true);
  drag.send(moveTo(50, 50));
  drag.send(pressButton());
  drag.send(moveTo(50, 30));
  check(drag.state.dragged == 1, "dragging");
  std::vector<Node> flat = drag.nodes;
  flat[1].scroll = ScrollAxes::none;
  const auto flat_results = run(flat, options(400, 300));
  std::vector<InteractionEvent> events;
  check(revalidate(drag.state, InteractionView{flat, flat_results, drag.flags}, events).has_value(),
        "revalidate");
  check(dump(events) == "drag_ended node=1 button=primary at=(50,30)\n",
        "the drag ends when the node is no longer a container: " + dump(events));
  check(drag.state.dragged == no_node, "state cleared");
  drag.send(pressButton());
}

} // namespace

int main() {
  test_name = "ui.scroll_input";
  testWheelBasics();
  testWheelScale();
  testWheelChaining();
  testWheelDiagonal();
  testWheelRtl();
  testWheelOcclusion();
  testWheelDuringDrag();
  testDragBasics();
  testDragDirectionAndClamp();
  testDragCaptureAndButtons();
  testDragOnContainerItself();
  testDragNested();
  testDragRtl();
  testDragStale();
  testScrollIntoView();
  testScrollIntoViewChain();
  testScrollIntoViewRtl();
  testRevalidateDrop();
  testScrollIntoViewErrors();
  testInputErrors();
  return finish("scroll_input");
}
