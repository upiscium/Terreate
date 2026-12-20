// #300 part 2: scroll containers in the layout. The offset array, clamping, the content size and
// max offset per container, translation of children and descendants, both axes, nested
// containers, content scale with snapping (still gap-free), a right-to-left root (offset 0 is the
// START edge), absolute children and stack padding in the content size, hit testing on a
// scrolled layout (a scrolled-out child cannot be hit, a scrolled-in one can), the errors, and a
// golden hash. CPU-only: links Ui alone.
#include "ui_scroll_support.hpp"

#include <limits>

namespace {
using namespace ui_test;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

void testOffsets() {
  const std::vector<Node> nodes = listTree(10); // content 300 high, viewport 100: max 200
  const LayoutOptions opts = options(400, 300);
  std::vector<ScrollOffset> offsets = zeros(nodes);

  auto at = runScroll(nodes, offsets, opts);
  check(at[1].scroll.container && !at[0].scroll.container, "only the list is a container");
  check(at[1].scroll.content_size.width == 100.0F && at[1].scroll.content_size.height == 300.0F,
        "content size is the union of the rows: 100 x 300");
  check(at[1].scroll.max_offset.x == 0.0F && at[1].scroll.max_offset.y == 200.0F,
        "max offset is content minus viewport: (0, 200)");
  check(at[1].scroll.offset.y == 0.0F && at[1].scroll.offset_px.y == 0.0F, "offset 0");
  checkRect("row 0 at offset 0", at[2].rect, rect(0, 0, 100, 30));
  checkRect("row 9 at offset 0 (clipped away)", at[11].rect, rect(0, 270, 100, 300));
  check(at[2].clip_state == ClipState::clipped && at[11].visible == false,
        "row 9 is clipped by the list and not visible");
  check(at[1].clip_state == ClipState::unclipped, "the container itself is not clipped by itself");

  offsets[1] = {0.0F, 50.0F};
  at = runScroll(nodes, offsets, opts);
  checkRect("row 0 at offset 50", at[2].rect, rect(0, -50, 100, -20));
  checkRect("row 1 at offset 50", at[3].rect, rect(0, -20, 100, 10));
  checkRect("row 3 at offset 50", at[5].rect, rect(0, 40, 100, 70));
  checkRect("row 3 local rect is relative to the list", at[5].local_rect, rect(0, 40, 100, 70));
  check(at[1].scroll.offset.y == 50.0F && at[1].scroll.offset_px.y == 50.0F,
        "the effective offset is 50");
  check(!at[2].visible && at[3].visible && at[5].visible, "row 0 is scrolled out, rows 1 and 3 in");
  checkRect("the list itself does not move", at[1].rect, rect(0, 0, 100, 100));

  // The request beyond the maximum is clamped, and the effective value is reported.
  offsets[1] = {0.0F, 1000.0F};
  at = runScroll(nodes, offsets, opts);
  check(at[1].scroll.offset.y == 200.0F && at[1].scroll.offset_px.y == 200.0F,
        "1000 is clamped to the maximum 200");
  checkRect("row 9 at the end", at[11].rect, rect(0, 70, 100, 100));
  check(at[11].visible, "the last row ends exactly at the viewport end");
  offsets[1] = {0.0F, -5.0F};
  at = runScroll(nodes, offsets, opts);
  check(at[1].scroll.offset.y == 0.0F && !std::signbit(at[1].scroll.offset.y),
        "a negative request is clamped to +0");
  checkRect("row 0 back at the start", at[2].rect, rect(0, 0, 100, 30));

  // An axis the container does not scroll ignores its entry.
  offsets[1] = {77.0F, 50.0F};
  at = runScroll(nodes, offsets, opts);
  check(at[1].scroll.offset.x == 0.0F, "the horizontal entry of a vertical container is ignored");
  checkRect("row 3 not moved sideways", at[5].rect, rect(0, 40, 100, 70));

  // Storing the effective offset back and laying out again changes nothing.
  offsets[1] = {0.0F, 123.0F};
  const auto first = runScroll(nodes, offsets, opts);
  offsets[1] = {first[1].scroll.offset.x, first[1].scroll.offset.y};
  const auto second = runScroll(nodes, offsets, opts);
  check(hashScrolled(first) == hashScrolled(second),
        "the stored effective offset is a fixed point");

  // Other nodes' entries are not read (not even NaN).
  offsets[0] = {kNaN, kNaN};
  offsets[2] = {kInf, kInf};
  check(layout(nodes, opts, offsets, {}).has_value(), "entries of non-containers are ignored");
}

void testSmallContent() {
  const std::vector<Node> nodes = listTree(2); // 60 high in a 100 high viewport
  std::vector<ScrollOffset> offsets = zeros(nodes);
  offsets[1] = {0.0F, 30.0F};
  const auto at = runScroll(nodes, offsets, options(400, 300));
  check(at[1].scroll.content_size.height == 60.0F,
        "content size is reported as is (60), not floored");
  check(at[1].scroll.max_offset.y == 0.0F && at[1].scroll.offset.y == 0.0F,
        "content smaller than the viewport: max 0, offset 0");
  checkRect("row 1 stays", at[3].rect, rect(0, 30, 100, 60));
  // No children at all.
  const std::vector<Node> empty = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::both)};
  const auto none = runScroll(empty, zeros(empty), options(400, 300));
  check(none[1].scroll.container && none[1].scroll.content_size.width == 0.0F &&
            none[1].scroll.max_offset.y == 0.0F,
        "a container without children has no content");
}

void testBothAxesAndNesting() {
  // One 300 x 400 child in a 100 x 100 viewport, both axes: max (200, 300).
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 10, 20, 100, 100, ScrollAxes::both),
                             box(1, 0, 0, 300, 400)};
  std::vector<ScrollOffset> offsets = zeros(nodes);
  offsets[1] = {50.0F, 60.0F};
  auto at = runScroll(nodes, offsets, options(400, 300));
  check(at[1].scroll.max_offset.x == 200.0F && at[1].scroll.max_offset.y == 300.0F,
        "max (200, 300)");
  checkRect("child scrolled on both axes", at[2].rect, rect(10 - 50, 20 - 60, 310 - 50, 420 - 60));
  offsets[1] = {500.0F, 500.0F};
  at = runScroll(nodes, offsets, options(400, 300));
  check(at[1].scroll.offset.x == 200.0F && at[1].scroll.offset.y == 300.0F, "both clamped");
  checkRect("child at the far corner", at[2].rect, rect(-190, -280, 110, 120));

  // Nested: the outer scrolls vertically (200 x 100 viewport); its content is an inner container
  // (200 x 60, horizontal, at the top) and a second block 200 x 150 below it: content 60 + 150 =
  // 210 at y 60..210, max 110. The inner holds a 600 x 60 child: max 400.
  nodes = {rootNode(), scrollBox(0, 0, 0, 200, 100, ScrollAxes::vertical),
           scrollBox(1, 0, 0, 200, 60, ScrollAxes::horizontal), box(2, 0, 0, 600, 60),
           box(1, 0, 60, 200, 150)};
  offsets = zeros(nodes);
  offsets[1] = {0.0F, 10.0F};
  offsets[2] = {100.0F, 0.0F};
  at = runScroll(nodes, offsets, options(400, 300));
  checkRect("the inner container moves with the outer", at[2].rect, rect(0, -10, 200, 50));
  checkRect("the inner child moves with both", at[3].rect, rect(-100, -10, 500, 50));
  checkRect("the block below", at[4].rect, rect(0, 50, 200, 200));
  check(at[1].scroll.content_size.height == 210.0F && at[1].scroll.max_offset.y == 110.0F,
        "outer content 210, max 110");
  check(at[2].scroll.content_size.width == 600.0F && at[2].scroll.max_offset.x == 400.0F,
        "inner content measured in its own space: 600, max 400");
  check(at[3].clip_state == ClipState::clipped, "the inner child is clipped");
  checkRect("clip of the inner child is the inner viewport cut by the outer one", at[3].clip,
            rect(0, 0, 200, 50));
  // The outer container's offset does not change the inner's content or max.
  offsets[1] = {0.0F, 110.0F};
  at = runScroll(nodes, offsets, options(400, 300));
  check(at[2].scroll.max_offset.x == 400.0F && at[2].scroll.content_size.width == 600.0F,
        "inner values do not depend on the outer offset");
  checkRect("the block at the outer end", at[4].rect, rect(0, -50, 200, 100));
}

void testContentRules() {
  // Absolute children count, wherever they are: one 50 wide at x 400 in a 100 wide viewport.
  std::vector<Node> nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal),
                             box(1, 0, 0, 100, 100), box(1, 400, 0, 50, 10)};
  auto at = runScroll(nodes, zeros(nodes), options(400, 300));
  check(at[1].scroll.content_size.width == 450.0F && at[1].scroll.max_offset.x == 350.0F,
        "an absolute child at x 400 of width 50 makes the content 450 wide");
  // A child before the start edge (negative position) is not reachable and does not count.
  nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal),
           box(1, -50, 0, 100, 10), box(1, 0, 0, 120, 10)};
  at = runScroll(nodes, zeros(nodes), options(400, 300));
  check(at[1].scroll.content_size.width == 120.0F,
        "the content starts at the container's start edge; a child before it does not extend it");
  // A grandchild beyond its parent does not count (only direct children).
  nodes = {rootNode(), scrollBox(0, 0, 0, 100, 100, ScrollAxes::vertical), box(1, 0, 0, 100, 50),
           box(2, 0, 0, 100, 500)};
  at = runScroll(nodes, zeros(nodes), options(400, 300));
  check(at[1].scroll.content_size.height == 50.0F, "only direct children define the content");

  // A stack keeps its END padding: padding 10 all round, spacing 5, three 100 high children in a
  // 150 high viewport: children at 10..110, 115..215, 220..320, content 320 + 10 = 330, max 180.
  Node stack = scrollBox(0, 0, 0, 100, 150, ScrollAxes::vertical);
  stack.container = Container::stack;
  stack.stack = {StackDirection::top_to_bottom, MainAlign::start, 5.0F, {10, 10, 10, 10}};
  nodes = {rootNode(), stack};
  for (int i = 0; i < 3; ++i) {
    nodes.push_back(makeFlow(1, HorizontalMode::physical, {0, 100}, 0.0F, CrossAlign::stretch));
  }
  std::vector<ScrollOffset> offsets = zeros(nodes);
  at = runScroll(nodes, offsets, options(400, 300));
  checkRect("stack child 2 unscrolled", at[4].rect, rect(10, 220, 90, 320));
  check(at[1].scroll.content_size.height == 330.0F && at[1].scroll.max_offset.y == 180.0F,
        "stack content includes the end padding: 330, max 180");
  offsets[1] = {0.0F, 999.0F};
  at = runScroll(nodes, offsets, options(400, 300));
  checkRect("stack child 2 at the end shows the bottom padding", at[4].rect,
            rect(10, 220 - 180, 90, 320 - 180));
  check(at[4].rect.max.y + 10.0F == 150.0F, "10 units of padding remain below the last child");
}

void testScale() {
  // Rows of 30 logical units at scale 1.5 (45 px) in a 100 unit (150 px) list, snapped: every
  // pair of neighbouring rows keeps sharing an edge at every offset, and the offset is logical.
  const std::vector<Node> nodes = listTree(10);
  const LayoutOptions opts = options(600, 450, Direction::ltr, 1.5F, SnapPolicy::edges);
  std::vector<ScrollOffset> offsets = zeros(nodes);
  Lcg rng(17);
  for (int trial = 0; trial < 60; ++trial) {
    offsets[1] = {0.0F, static_cast<float>(rng.below(2400)) * 0.1F - 5.0F};
    const auto at = runScroll(nodes, offsets, opts);
    check(at[1].scroll.max_offset.y == 300.0F, "content 450 px, viewport 150 px: max 300 px");
    for (std::size_t i = 2; i + 1 < nodes.size(); ++i) {
      check(at[i].rect.max.y == at[i + 1].rect.min.y,
            "neighbouring rows share an edge at offset " + std::to_string(offsets[1].y));
      check(at[i].rect.min.y == std::floor(at[i].rect.min.y), "snapped to whole pixels");
    }
    const float expected_logical = std::min(std::max(offsets[1].y, 0.0F), 200.0F);
    check(std::fabs(at[1].scroll.offset.y - expected_logical) <= 1e-4F,
          "the effective logical offset is the clamped request");
    check(std::fabs(at[1].scroll.offset_px.y - expected_logical * 1.5F) <= 1e-3F,
          "the physical offset is the logical one times the scale");
  }
  // 10 logical units at scale 2 move a row by exactly 20 pixels.
  offsets[1] = {0.0F, 10.0F};
  const auto at2 = runScroll(nodes, offsets, options(800, 600, Direction::ltr, 2.0F));
  checkRect("row 0 at scale 2, offset 10 logical", at2[2].rect, rect(0, -20, 200, 40));
  check(at2[1].scroll.max_offset.y == 400.0F && at2[1].scroll.offset_px.y == 20.0F &&
            at2[1].scroll.offset.y == 10.0F && at2[1].scroll.content_scale == 2.0F,
        "max 400 px, offset 20 px = 10 logical, scale 2 recorded");

  // The stored effective offset is a fixed point at awkward scales and offsets.
  for (const float scale : {1.0F, 1.25F, 1.5F, 2.0F, 3.0F, 0.75F}) {
    const LayoutOptions o = options(1000, 1000, Direction::ltr, scale, SnapPolicy::edges);
    for (int trial = 0; trial < 40; ++trial) {
      offsets[1] = {0.0F, static_cast<float>(rng.below(100000)) * 0.01F};
      const auto a = runScroll(nodes, offsets, o);
      offsets[1] = {a[1].scroll.offset.x, a[1].scroll.offset.y};
      const auto b = runScroll(nodes, offsets, o);
      check(hashScrolled(a) == hashScrolled(b), "fixed point at scale " + std::to_string(scale) +
                                                    " offset " + std::to_string(offsets[1].y));
      check(b[1].scroll.offset.y == a[1].scroll.offset.y, "the effective offset does not drift");
    }
  }
}

void testRtl() {
  // Three children 100 wide placed with LOGICAL (start-based) positions 0, 100, 200 in a 100 wide
  // container, root direction rtl: start is the right edge. Offset 0 shows the first child at the
  // right; scrolling moves the content to the right, towards the left (end) side.
  Node container = scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal);
  container.horizontal = HorizontalMode::logical;
  auto child = [](float x) { return makeAbsolute(1, HorizontalMode::logical, {x, 0}, {100, 100}); };
  std::vector<Node> nodes = {rootNode(), container, child(0), child(100), child(200)};
  std::vector<ScrollOffset> offsets = zeros(nodes);
  auto at = runScroll(nodes, offsets, options(400, 300, Direction::rtl));
  // The container sits at logical x 0 = the right edge of the 400 wide root: [300, 400].
  checkRect("container at the start (right) of the root", at[1].rect, rect(300, 0, 400, 100));
  checkRect("first child at the start edge", at[2].rect, rect(300, 0, 400, 100));
  checkRect("second child beyond", at[3].rect, rect(200, 0, 300, 100));
  check(at[1].scroll.reversed_x, "the horizontal axis is reported reversed");
  check(at[1].scroll.content_size.width == 300.0F && at[1].scroll.max_offset.x == 200.0F,
        "content 300, max 200");
  offsets[1] = {100.0F, 0.0F};
  at = runScroll(nodes, offsets, options(400, 300, Direction::rtl));
  checkRect("first child moved to the right", at[2].rect, rect(400, 0, 500, 100));
  checkRect("second child now in view", at[3].rect, rect(300, 0, 400, 100));
  checkRect("third child entering from the left", at[4].rect, rect(200, 0, 300, 100));
  check(!at[2].visible && at[3].visible, "the first child is scrolled out to the right");
  offsets[1] = {999.0F, 0.0F};
  at = runScroll(nodes, offsets, options(400, 300, Direction::rtl));
  checkRect("third child at the end", at[4].rect, rect(300, 0, 400, 100));
  // The same tree left to right with physical positions: offset 100 moves the content left.
  Node ltr_container = scrollBox(0, 0, 0, 100, 100, ScrollAxes::horizontal);
  nodes = {rootNode(), ltr_container, box(1, 0, 0, 100, 100), box(1, 100, 0, 100, 100),
           box(1, 200, 0, 100, 100)};
  offsets = zeros(nodes);
  offsets[1] = {100.0F, 0.0F};
  at = runScroll(nodes, offsets, options(400, 300, Direction::ltr));
  checkRect("ltr: first child moved left", at[2].rect, rect(-100, 0, 0, 100));
  checkRect("ltr: second child in view", at[3].rect, rect(0, 0, 100, 100));
  check(!at[1].scroll.reversed_x, "not reversed in ltr");
}

void testHitAfterScroll() {
  // The list is [0,100) x [0,100) with rows of 30; a footer sits below it at [0,100) x [100,160).
  std::vector<Node> nodes = listTree(10);
  nodes.push_back(box(0, 0, 100, 100, 60)); // node 12, the footer
  ScrollRig rig;
  rig.setup(nodes, options(400, 300));
  rig.flags.assign(nodes.size(), inert_node);
  for (std::size_t i = 2; i < nodes.size(); ++i) {
    rig.flags[i] = pointer_node;
  }
  auto hitAt = [&](float x, float y) {
    const auto result = hitTest(rig.results, rig.flags, {x, y});
    check(result.has_value(), "hitTest succeeds");
    return result ? result->target : no_node;
  };
  check(hitAt(50.5F, 5.5F) == 2 && hitAt(50.5F, 95.5F) == 5, "unscrolled: rows 0 and 3");
  check(hitAt(50.5F, 105.5F) == 12, "the footer below the list");

  rig.offsets[1] = {0.0F, 100.0F};
  rig.relayout();
  // Row 0..2 are at [-100,-70), [-70,-40), [-40,-10): scrolled out; row 3 is [-10, 20) partly in;
  // row 4 [20, 50), row 5 [50, 80), row 6 [80, 110) is cut at 100 by the clip.
  check(hitAt(50.5F, 5.5F) == 5, "row 3 is under (50, 5) now");
  check(hitAt(50.5F, 60.5F) == 7, "row 5 is under (50, 60) now");
  check(hitAt(50.5F, 95.5F) == 8, "row 6 under (50, 95)");
  check(hitAt(50.5F, 105.5F) == 12,
        "row 6 reaches y 110 but its clipped part cannot take the hit: the footer does");
  check(!rig.results[2].visible && !rig.results[4].visible, "rows 0 and 2 are scrolled out");
  // A scrolled-out row cannot be hit anywhere, not even where its rectangle is.
  for (int step = 0; step < 13; ++step) {
    const float y = -99.5F + 7.0F * static_cast<float>(step);
    check(hitAt(50.5F, y) == no_node, "no hit above the list at y " + std::to_string(y));
  }
  // The top row that is partly in view is hit only in its visible part.
  check(hitAt(50.5F, 0.5F) == 5 && hitAt(50.5F, -0.5F) == no_node,
        "row 3 is hit inside the list and not above it");

  rig.offsets[1] = {0.0F, 999.0F};
  rig.relayout();
  check(hitAt(50.5F, 95.5F) == 11, "at the end the last row is under the bottom of the list");
  check(hitAt(50.5F, 105.5F) == 12, "the footer again");
}

void testErrors() {
  const std::vector<Node> nodes = listTree(3);
  const LayoutOptions opts = options(400, 300);
  std::vector<ScrollOffset> offsets = zeros(nodes);
  // The three-argument layout has no offsets: a scroll container needs the four-argument one.
  check(hasError(layout(nodes, opts, {}), UiError::scroll_offsets_mismatch),
        "no offset array with a scroll container");
  check(hasError(layout(nodes, opts, std::span<const ScrollOffset>{}, {}),
                 UiError::scroll_offsets_mismatch),
        "an empty offset array with a scroll container");
  const std::vector<ScrollOffset> short_offsets(nodes.size() - 1);
  check(hasError(layout(nodes, opts, short_offsets, {}), UiError::scroll_offsets_mismatch),
        "too few offsets");
  const std::vector<ScrollOffset> long_offsets(nodes.size() + 1);
  check(hasError(layout(nodes, opts, long_offsets, {}), UiError::scroll_offsets_mismatch),
        "too many offsets");
  offsets[1] = {0.0F, kNaN};
  check(hasError(layout(nodes, opts, offsets, {}), UiError::non_finite_scroll), "NaN offset");
  offsets[1] = {kInf, 0.0F};
  check(hasError(layout(nodes, opts, offsets, {}), UiError::non_finite_scroll), "infinite offset");
  offsets[1] = {0.0F, 0.0F};
  check(layout(nodes, opts, offsets, {}).has_value(), "a good array");
  // A tree without containers: empty is fine, a full-size array is fine, a wrong size is not.
  const std::vector<Node> plain = {rootNode(), box(0, 0, 0, 10, 10)};
  check(layout(plain, opts, {}).has_value(), "no containers, three-argument layout");
  check(layout(plain, opts, std::span<const ScrollOffset>{}, {}).has_value(),
        "no containers, empty offsets");
  check(layout(plain, opts, std::vector<ScrollOffset>(2), {}).has_value(),
        "no containers, parallel offsets");
  check(hasError(layout(plain, opts, std::vector<ScrollOffset>(3), {}),
                 UiError::scroll_offsets_mismatch),
        "no containers, wrong size");

  // Node validation.
  std::vector<Node> bad = nodes;
  bad[1].clip_children = false;
  check(hasError(validate(bad), UiError::scroll_without_clip), "a scroll container without clip");
  check(hasError(layout(bad, opts, offsets, {}), UiError::scroll_without_clip),
        "layout refuses it too");
  bad = nodes;
  bad[1].scroll = rawEnum<ScrollAxes>(0);
  check(hasError(validate(bad), UiError::invalid_scroll_axes), "scroll 0");
  bad[1].scroll = rawEnum<ScrollAxes>(5);
  check(hasError(validate(bad), UiError::invalid_scroll_axes), "scroll 5");
  bad = nodes;
  bad[0].scroll = rawEnum<ScrollAxes>(0);
  check(hasError(validate(bad), UiError::invalid_scroll_axes), "the root's scroll 0");
  bad = nodes;
  bad[0] = makeScrollContainer(bad[0], ScrollAxes::both);
  check(validate(bad).has_value(), "the root may be a scroll container");
  check(isScrollContainer(bad[0]) && !isScrollContainer(nodes[0]), "isScrollContainer");
  // A hand-built node must name the member (the helpers do).
  Node hand = nodes[1];
  hand.scroll = rawEnum<ScrollAxes>(0);
  check(!isScrollContainer(hand), "scroll 0 is not a container");

  // The results validator knows the scroll state.
  auto results = runScroll(nodes, zeros(nodes), opts);
  results[0].scroll.content_size = {1.0F, 1.0F};
  check(hasError(validate(results), UiError::invalid_result), "scroll state on a non-container");
  results = runScroll(nodes, zeros(nodes), opts);
  results[1].scroll.offset_px.y = results[1].scroll.max_offset.y + 1.0F;
  check(hasError(validate(results), UiError::invalid_result), "offset above max");
  results = runScroll(nodes, zeros(nodes), opts);
  results[1].scroll.content_scale = 0.0F;
  check(hasError(validate(results), UiError::invalid_result), "scale 0");
  results = runScroll(nodes, zeros(nodes), opts);
  results[1].scroll.max_offset.x = kNaN;
  check(hasError(validate(results), UiError::non_finite_input), "NaN max");
  check(std::string(ui_error_category().message(static_cast<int>(UiError::invalid_scroll_target)))
                .find("descendant") != std::string::npos,
        "the new errors have messages");
}

void testDumpAndGolden() {
  const std::vector<Node> nodes = listTree(10);
  std::vector<ScrollOffset> offsets = zeros(nodes);
  offsets[1] = {0.0F, 50.0F};
  const auto at = runScroll(nodes, offsets, options(400, 300));
  const std::string text = dump(at);
  check(text.find("#1 rect=[0,0,100,100] local=[0,0,100,100] clip=none visible "
                  "scroll[content=100x300 max=(0,200) offset=(0,50)]\n") != std::string::npos,
        "the dump shows the scroll state of a container: " + text);
  check(text.find("#0 rect=[0,0,400,300] local=[0,0,400,300] clip=none visible\n") !=
            std::string::npos,
        "the dump of a non-container is unchanged");

  // A golden hash of a scrolled tree: a nested list under rtl, scale 1.5, snapped, both axes.
  Node outer = scrollBox(0, 5, 7, 120, 90, ScrollAxes::both);
  outer.horizontal = HorizontalMode::logical;
  std::vector<Node> tree = {rootNode(), outer};
  for (int i = 0; i < 6; ++i) {
    Node row = makeAbsolute(1, HorizontalMode::logical,
                            {static_cast<float>(10 * i), static_cast<float>(25 * i)}, {70, 40});
    tree.push_back(row);
  }
  tree.push_back(scrollBox(1, 3, 120, 100, 40, ScrollAxes::horizontal));
  tree[1].clip_children = true;
  for (int i = 0; i < 5; ++i) {
    tree.push_back(
        makeAbsolute(8, HorizontalMode::logical, {static_cast<float>(45 * i), 0.0F}, {40, 40}));
  }
  std::vector<ScrollOffset> tree_offsets = zeros(tree);
  tree_offsets[1] = {17.3F, 64.9F};
  tree_offsets[8] = {50.5F, 0.0F};
  const auto laid =
      runScroll(tree, tree_offsets, options(300, 260, Direction::rtl, 1.5F, SnapPolicy::edges));
  const std::uint64_t hash = hashScrolled(laid);
  constexpr std::uint64_t golden_scrolled = 0xb20c4be6d7a28710ULL;
  check(hash == golden_scrolled, "golden hash of the scrolled tree");
  // Determinism: again, and with the effective offsets stored back.
  check(hashScrolled(runScroll(tree, tree_offsets,
                               options(300, 260, Direction::rtl, 1.5F, SnapPolicy::edges))) == hash,
        "deterministic");
}

} // namespace

int main() {
  test_name = "ui.scroll";
  testOffsets();
  testSmallContent();
  testBothAxesAndNesting();
  testContentRules();
  testScale();
  testRtl();
  testHitAfterScroll();
  testErrors();
  testDumpAndGolden();
  return finish("scroll");
}
