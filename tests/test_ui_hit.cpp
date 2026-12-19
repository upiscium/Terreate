// #300: the hit test. Order (array order: a later node is above), half-open edges, clipping,
// the flags (hit_testable, blocks_input, enabled), the errors, and a randomized comparison with a
// slow reference that rebuilds the clip from the ancestors' rectangles. CPU-only: links Ui alone.
#include "ui_interaction_support.hpp"

#include <limits>

namespace {
using namespace ui_test;

class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  std::uint32_t next() {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>(state_ >> 33);
  }
  std::uint32_t below(std::uint32_t n) { return next() % n; }
  bool chance(std::uint32_t percent) { return below(100) < percent; }

private:
  std::uint64_t state_;
};

HitResult hit(const Rig &rig, float x, float y) {
  const auto result = hitTest(rig.results, rig.flags, {x, y});
  check(result.has_value(), "hitTest succeeds");
  return result ? *result : HitResult{no_node, no_node};
}

void testOrder() {
  // 0 root; 1 A [0,100); 2 B [50,150) (a later sibling); 3 a child of A at [60,90) x [10,40),
  // which is AFTER B in the array although B is a sibling of its parent.
  Rig rig;
  rig.nodes = {rootNode(), box(0, 0, 0, 100, 100), box(0, 50, 0, 100, 100), box(1, 60, 10, 30, 30)};
  rig.layoutNodes(200, 100);
  rig.flags = {inert_node, pointer_node, pointer_node, pointer_node};
  check(hit(rig, 25.5F, 50.5F).target == 1, "only A there");
  check(hit(rig, 120.5F, 50.5F).target == 2, "only B there");
  check(hit(rig, 75.5F, 60.5F).target == 2, "overlap of two siblings: the later one is above");
  check(hit(rig, 75.5F, 20.5F).target == 3,
        "a child is above its parent and, by array order, above the later sibling of its parent");
  check(hit(rig, 175.5F, 50.5F).node == no_node, "nothing there: the root is inert");
  rig.flags[0] = pointer_node;
  check(hit(rig, 175.5F, 50.5F).target == 0, "the root is hit when it is hit-testable");
  rig.flags[3] = inert_node;
  check(hit(rig, 75.5F, 20.5F).target == 2, "an inert child lets the hit through to what is below");
  // A later node that is inert does not hide an earlier one.
  rig.flags[2] = inert_node;
  check(hit(rig, 75.5F, 60.5F).target == 1, "inert B: A is hit");
}

void testHalfOpen() {
  Rig rig;
  rig.nodes = {rootNode(), box(0, 0, 0, 50, 50), box(0, 50, 0, 50, 50)};
  rig.layoutNodes(100, 50);
  rig.flags = {inert_node, pointer_node, pointer_node};
  check(hit(rig, 0.0F, 0.0F).target == 1, "the min corner is inside");
  check(hit(rig, 49.999F, 10.0F).target == 1, "just left of the shared edge");
  check(hit(rig, 50.0F, 10.0F).target == 2, "the shared edge belongs to the max side");
  check(hit(rig, 99.999F, 49.999F).target == 2, "just inside the max corner");
  check(hit(rig, 100.0F, 10.0F).node == no_node, "the max edge is outside");
  check(hit(rig, 10.0F, 50.0F).node == no_node, "the bottom edge is outside");
  check(hit(rig, -0.001F, 10.0F).node == no_node, "left of the min edge");
  // The pixel convention: the centre of pixel (49, 0) is (49.5, 0.5); pixel (50, 0) is (50.5, 0.5).
  check(hit(rig, 49.5F, 0.5F).target == 1 && hit(rig, 50.5F, 0.5F).target == 2,
        "pixel centres are at +0.5");
}

void testClip() {
  // 1 a clipping parent [0,50) x [0,50); 2 its child [40,80) x [0,30): visible part [40,50).
  // 3 a child of 2 with its own clip, 4 a node whose clip is empty.
  Rig rig;
  rig.nodes = {rootNode(),           box(0, 0, 0, 50, 50, true),  box(1, 40, 0, 40, 30, true),
               box(2, 0, 0, 10, 10), box(0, 100, 0, 0, 20, true), box(4, 100, 0, 10, 10)};
  rig.layoutNodes(200, 100);
  rig.flags = {inert_node, pointer_node, pointer_node, pointer_node, pointer_node, pointer_node};
  check(rig.results[2].clip_state == ClipState::clipped, "node 2 is clipped by node 1");
  check(rig.results[5].clip_state == ClipState::empty, "node 5 is under an empty clip");
  check(hit(rig, 45.5F, 5.5F).target == 3, "inside rectangle and clip: the child's child");
  check(hit(rig, 45.5F, 15.5F).target == 2, "inside the clip, outside the grandchild");
  check(hit(rig, 60.5F, 5.5F).node == no_node,
        "outside the clip: the child's rectangle contains the point but it is cut");
  check(hit(rig, 105.5F, 5.5F).node == no_node, "an empty clip hides the node");
  // A clipped-out node must not hit even when it is the only node there.
  rig.flags[1] = inert_node;
  check(hit(rig, 45.5F, 40.5F).node == no_node, "the clipping parent is inert");
  // The clip applies to blockers as well.
  rig.flags[2] = NodeInteraction{false, true, false, true};
  check(hit(rig, 70.5F, 10.5F).node == no_node, "a blocker is cut by the clip too");
  check(hit(rig, 45.5F, 15.5F).node == 2 && hit(rig, 45.5F, 15.5F).target == no_node,
        "a blocker inside the clip swallows the hit");
}

void testFlags() {
  // 1 a button; 2 a scrim above it that is inert but blocks; 3 a disabled button above both on
  // the right; 4 a button above the scrim.
  Rig rig;
  rig.nodes = {rootNode(), box(0, 0, 0, 100, 100), box(0, 0, 0, 100, 100), box(0, 120, 0, 40, 40),
               box(0, 10, 10, 20, 20)};
  rig.layoutNodes(200, 100);
  rig.flags = {inert_node, pointer_node, NodeInteraction{false, true, false, true},
               NodeInteraction{true, false, true, false}, pointer_node};
  HitResult h = hit(rig, 60.5F, 60.5F);
  check(h.node == 2 && h.target == no_node, "the scrim swallows the hit: nothing below gets it");
  h = hit(rig, 15.5F, 15.5F);
  check(h.node == 4 && h.target == 4, "a node above the scrim is hit");
  h = hit(rig, 130.5F, 10.5F);
  check(h.node == 3 && h.target == no_node,
        "a disabled hit-testable node swallows the hit and is not a target");
  rig.flags[3].enabled = true;
  h = hit(rig, 130.5F, 10.5F);
  check(h.node == 3 && h.target == 3, "enabled again: a target");
  rig.flags[3] = NodeInteraction{false, false, false, false};
  h = hit(rig, 130.5F, 10.5F);
  check(h.node == no_node,
        "a disabled node that neither is hit-testable nor blocks is transparent");
  // The disabled flag is not inherited: a disabled parent's child is still a target.
  rig.flags[2] = NodeInteraction{true, false, false, false};
  rig.nodes[4].parent = 2;
  h = hit(rig, 15.5F, 15.5F);
  check(h.target == 4, "enabled is per node, not inherited");
}

void testErrors() {
  Rig rig;
  rig.nodes = {rootNode(), box(0, 0, 0, 10, 10)};
  rig.layoutNodes(20, 20);
  rig.flags = {inert_node, pointer_node};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  check(hasError(hitTest(rig.results, rig.flags, {nan, 1.0F}), UiError::non_finite_point), "NaN x");
  check(hasError(hitTest(rig.results, rig.flags, {1.0F, inf}), UiError::non_finite_point),
        "infinite y");
  std::vector<NodeInteraction> shorter(1, inert_node);
  check(hasError(hitTest(rig.results, shorter, {1.0F, 1.0F}), UiError::interaction_size_mismatch),
        "flags shorter than the layout");
  check(hasError(hitTest({}, {}, {1.0F, 1.0F}), UiError::interaction_size_mismatch) == false,
        "two empty arrays hit nothing and are not an error");
  check(hit(rig, 1.0F, 1.0F).target == 1, "valid again");
}

// The reference: node i contains the point when its rectangle and every clipping strict
// ancestor's rectangle do (half-open), recomputed from `rect` and `clip_children` alone, never
// from the clip members of the results.
bool inside(const Rect &r, float x, float y) {
  return x >= r.min.x && x < r.max.x && y >= r.min.y && y < r.max.y;
}

HitResult reference(const std::vector<Node> &nodes, const std::vector<NodeLayout> &results,
                    const std::vector<NodeInteraction> &flags, float x, float y) {
  for (std::size_t i = nodes.size(); i-- > 0;) {
    if (!flags[i].hit_testable && !flags[i].blocks_input) {
      continue;
    }
    bool in = inside(results[i].rect, x, y);
    for (std::uint32_t a = nodes[i].parent; in && a != no_parent; a = nodes[a].parent) {
      if (nodes[a].clip_children && !inside(results[a].rect, x, y)) {
        in = false;
      }
    }
    if (in) {
      const auto index = static_cast<std::uint32_t>(i);
      return {index, flags[i].hit_testable && flags[i].enabled ? index : no_node};
    }
  }
  return {no_node, no_node};
}

void testRandom() {
  Lcg rng(0x300ULL);
  std::size_t comparisons = 0;
  std::size_t hits = 0;
  for (int tree = 0; tree < 1500; ++tree) {
    Rig rig;
    const std::uint32_t count = 2 + rng.below(40);
    rig.nodes.push_back(rootNode());
    for (std::uint32_t i = 1; i < count; ++i) {
      const std::uint32_t parent = rng.below(i);
      const float x = static_cast<float>(rng.below(160)) * 0.5F - 20.0F;
      const float y = static_cast<float>(rng.below(160)) * 0.5F - 20.0F;
      const float w = static_cast<float>(rng.below(120)) * 0.5F;
      const float h = static_cast<float>(rng.below(120)) * 0.5F;
      rig.nodes.push_back(box(parent, x, y, w, h, rng.chance(35)));
    }
    const float scale = rng.chance(50) ? 1.0F : 1.5F;
    const SnapPolicy snap = rng.chance(50) ? SnapPolicy::edges : SnapPolicy::none;
    rig.results = run(rig.nodes, options(100, 100, Direction::ltr, scale, snap));
    rig.flags.resize(count);
    for (auto &f : rig.flags) {
      f = NodeInteraction{rng.chance(50), rng.chance(20), rng.chance(30), rng.chance(80)};
    }
    for (int p = 0; p < 40; ++p) {
      const float x = static_cast<float>(rng.below(260)) * 0.5F - 10.0F;
      const float y = static_cast<float>(rng.below(260)) * 0.5F - 10.0F;
      const HitResult actual = hit(rig, x, y);
      const HitResult expected = reference(rig.nodes, rig.results, rig.flags, x, y);
      ++comparisons;
      hits += expected.node != no_node ? 1U : 0U;
      if (!check(actual.node == expected.node && actual.target == expected.target,
                 "tree " + std::to_string(tree) + " point " + std::to_string(x) + "," +
                     std::to_string(y) + ": hit test differs from the reference")) {
        return;
      }
    }
  }
  check(hits > comparisons / 4, "the random points hit often enough to mean something");
}

} // namespace

int main() {
  test_name = "ui.hit";
  testOrder();
  testHalfOpen();
  testClip();
  testFlags();
  testErrors();
  testRandom();
  return finish("hit");
}
