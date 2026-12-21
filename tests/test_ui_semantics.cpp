// #359 part 1: the semantic tree validation and the accessibility snapshot. CPU-only: links Ui.
#include "ui_scroll_support.hpp"

#include <limits>
#include <terreate/ui/semantics.hpp>

namespace {
using namespace ui_test;

SemanticNode sem(std::uint32_t parent, std::uint32_t ui_node, SemanticRole role,
                 const char *name = "") {
  SemanticNode n;
  n.parent = parent;
  n.ui_node = ui_node;
  n.role = role;
  n.name = name;
  return n;
}

void testValidate() {
  const std::vector<SemanticNode> ok = {sem(no_parent, 0, SemanticRole::group),
                                        sem(0, no_node, SemanticRole::text)};
  check(validate(ok, 2).has_value(), "a valid tree validates");
  check(validate(std::span<const SemanticNode>{}, 0).has_value(), "an empty tree validates");

  // Every named role is accepted, 0 and 15 are not.
  for (std::uint8_t r = 1; r <= 14; ++r) {
    auto v = ok;
    v[0].role = rawEnum<SemanticRole>(r);
    check(validate(v, 2).has_value(), "role " + std::to_string(r) + " is valid");
  }
  for (std::uint8_t r : {std::uint8_t{0}, std::uint8_t{15}}) {
    auto v = ok;
    v[1].role = rawEnum<SemanticRole>(r);
    check(hasError(validate(v, 2), UiError::invalid_option), "role 0 / 15 is refused");
  }
  auto v = ok;
  v[0].checked = rawEnum<CheckedState>(0);
  check(hasError(validate(v, 2), UiError::invalid_option), "checked 0 is refused");
  v = ok;
  v[0].expanded = rawEnum<ExpandedState>(9);
  check(hasError(validate(v, 2), UiError::invalid_option), "expanded 9 is refused");

  v = ok;
  v[0].parent = 1; // parent after the child
  check(hasError(validate(v, 2), UiError::invalid_parent), "a parent after its child");
  v = ok;
  v[1].parent = 1; // self
  check(hasError(validate(v, 2), UiError::invalid_parent), "a self parent");
  v = ok;
  v[1].ui_node = 2;
  check(hasError(validate(v, 2), UiError::node_out_of_range), "ui_node out of range");

  v = ok;
  v[1].role = SemanticRole::slider;
  v[1].range = SemanticRange{0, 10, 11, 1};
  check(hasError(validate(v, 2), UiError::invalid_semantic_range), "current above max");
  v[1].range = SemanticRange{0, 10, -1, 1};
  check(hasError(validate(v, 2), UiError::invalid_semantic_range), "current below min");
  v[1].range = SemanticRange{5, 1, 3, 1};
  check(hasError(validate(v, 2), UiError::invalid_semantic_range), "min above max");
  v[1].range = SemanticRange{0, 10, std::numeric_limits<double>::quiet_NaN(), 1};
  check(hasError(validate(v, 2), UiError::invalid_semantic_range), "NaN current");
  v[1].range = SemanticRange{0, 10, 10, 0};
  check(validate(v, 2).has_value(), "current == max is valid");

  v = ok;
  v[1].value = "abc";
  v[1].text_selection = SemanticTextSelection{0, 3};
  check(validate(v, 2).has_value(), "a selection up to the length is valid");
  v[1].text_selection = SemanticTextSelection{0, 4};
  check(hasError(validate(v, 2), UiError::invalid_text_selection), "focus beyond the value");
  v[1].text_selection = SemanticTextSelection{4, 0};
  check(hasError(validate(v, 2), UiError::invalid_text_selection), "anchor beyond the value");

  v = ok;
  v[1].bounds = rect(5, 0, 1, 1);
  check(hasError(validate(v, 2), UiError::invalid_semantic_bounds), "inverted bounds");
}

// 0 root 200x200; 1 button A (0,0,50,50); 2 button B (60,0,50,50, disabled); 3 label (0,60,50,20).
struct Scene {
  Rig rig;
  Scene() {
    rig.nodes = {rootNode(), box(0, 0, 0, 50, 50), box(0, 60, 0, 50, 50), box(0, 0, 60, 50, 20)};
    rig.layoutNodes(200, 200);
    rig.flags = {inert_node, focusable_node, NodeInteraction{true, false, true, false},
                 inert_node};
  }
};

void testShape() {
  Scene s;
  // The semantic tree is NOT the node tree: a group without a Ui node, the label below B,
  // button A at the top level; Ui node 0 (root) has no element.
  std::vector<SemanticNode> tree = {sem(no_parent, no_node, SemanticRole::group, "toolbar"),
                                    sem(0, 2, SemanticRole::button, "B"),
                                    sem(0, 1, SemanticRole::button, "A"),
                                    sem(1, 3, SemanticRole::text, "label"),
                                    sem(no_parent, no_node, SemanticRole::image, "logo")};
  tree[0].bounds = rect(1, 2, 3, 4);
  tree[4].bounds = rect(7, 8, 9, 10);
  tree[2].checked = CheckedState::mixed;
  const auto snap = buildAccessibilitySnapshot(tree, s.rig.view(), s.rig.state);
  if (!check(snap.has_value(), "the snapshot is built")) {
    return;
  }
  check(snap->nodes.size() == 5, "one element per semantic node");
  for (std::size_t i = 0; i < tree.size(); ++i) {
    check(snap->nodes[i].semantic == tree[i], "element " + std::to_string(i) + " copied as given");
  }
  check(snap->nodes[0].bounds && same(*snap->nodes[0].bounds, rect(1, 2, 3, 4)),
        "no ui_node: the application's bounds");
  check(!snap->nodes[0].focusable && snap->nodes[0].enabled && !snap->nodes[0].focused,
        "no ui_node: focusable false, enabled true");
  check(snap->nodes[1].bounds && same(*snap->nodes[1].bounds, rect(60, 0, 110, 50)),
        "ui_node bounds");
  check(snap->nodes[1].focusable && !snap->nodes[1].enabled, "flags from NodeInteraction (B)");
  check(snap->nodes[2].focusable && snap->nodes[2].enabled, "flags from NodeInteraction (A)");
  check(snap->nodes[3].bounds && !snap->nodes[3].focusable, "label");
  check(*snap == *buildAccessibilitySnapshot(tree, s.rig.view(), s.rig.state),
        "deterministic and comparable");
  // Focus order: Ui order is [1] (B is disabled); node 1 is semantic element 2.
  check(snap->focus_order == std::vector<std::uint32_t>{2}, "focus order in semantic indices");
  // Errors pass through.
  tree[1].ui_node = 9;
  check(hasError(buildAccessibilitySnapshot(tree, s.rig.view(), s.rig.state),
                 UiError::node_out_of_range),
        "an invalid tree is refused");
  InteractionState bad = s.rig.state;
  bad.focused = 99;
  check(hasError(buildAccessibilitySnapshot({}, s.rig.view(), bad), UiError::node_out_of_range),
        "an invalid state is refused");
}

void testFocused() {
  Scene s;
  s.rig.flags = {inert_node, focusable_node, focusable_node, inert_node};
  const std::vector<SemanticNode> tree = {
      sem(no_parent, 1, SemanticRole::button, "A"), sem(no_parent, 2, SemanticRole::button, "B"),
      sem(no_parent, no_node, SemanticRole::group, "g"), sem(no_parent, 3, SemanticRole::text)};
  const auto count = [&](const InteractionState &st) {
    auto snap = buildAccessibilitySnapshot(tree, s.rig.view(), st);
    std::string out;
    if (check(snap.has_value(), "snapshot")) {
      for (const auto &n : snap->nodes) {
        out += n.focused ? '1' : '0';
      }
    }
    return out;
  };
  check(count(s.rig.state) == "0000", "no focus: nobody is focused");
  s.rig.state.focused = 2;
  check(count(s.rig.state) == "0100", "only the element bound to the focused node");
  s.rig.state.focused = 0;
  check(count(s.rig.state) == "0000", "a Ui node without an element: nobody");
  s.rig.state.focused = 1;
  check(count(s.rig.state) == "1000", "focus moved");
}

void testScrollClip() {
  // listTree(5): list 100x100 at the origin, rows of 30 px. Offset 45: row k is at y = 30k - 45.
  Rig rig;
  rig.nodes = listTree(5);
  const std::vector<ScrollOffset> offsets = [&] {
    auto o = zeros(rig.nodes);
    o[1] = ScrollOffset{0.0F, 45.0F};
    return o;
  }();
  rig.results = runScroll(rig.nodes, offsets, options(200, 200));
  rig.flags.assign(rig.nodes.size(), inert_node);
  InteractionView view{rig.nodes, rig.results, rig.flags, offsets};
  std::vector<SemanticNode> tree;
  tree.push_back(sem(no_parent, 1, SemanticRole::scroll_area, "list"));
  for (std::uint32_t i = 2; i < 7; ++i) {
    tree.push_back(sem(0, i, SemanticRole::list_item));
  }
  const auto snap = buildAccessibilitySnapshot(tree, view, rig.state);
  if (!check(snap.has_value(), "scroll snapshot")) {
    return;
  }
  const auto &n = snap->nodes;
  check(n[0].bounds && same(*n[0].bounds, rect(0, 0, 100, 100)), "the container");
  check(!n[1].bounds, "row 0 (-45..-15) is scrolled out: not visible");
  check(n[2].bounds && same(*n[2].bounds, rect(0, 0, 100, 15)), "row 1 is partly visible (top)");
  check(n[3].bounds && same(*n[3].bounds, rect(0, 15, 100, 45)), "row 2 is fully visible");
  check(n[5].bounds && same(*n[5].bounds, rect(0, 75, 100, 100)),
        "row 4 is partly visible (bottom)");

  // Offset past the end for a clipped-away row and `empty` clip state.
  Rig clipped;
  clipped.nodes = {rootNode(), box(0, 0, 0, 50, 50, true), box(1, 60, 0, 20, 20),
                   box(1, 10, 10, 100, 100)};
  clipped.layoutNodes(200, 200);
  const std::vector<SemanticNode> t2 = {sem(no_parent, 2, SemanticRole::text),
                                        sem(no_parent, 3, SemanticRole::text)};
  const auto s2 = buildAccessibilitySnapshot(t2, clipped.view(), clipped.state);
  if (check(s2.has_value(), "clip snapshot")) {
    check(!s2->nodes[0].bounds, "a node entirely outside its clip is not visible");
    check(s2->nodes[1].bounds && same(*s2->nodes[1].bounds, rect(10, 10, 50, 50)),
          "a node partly outside its clip is cut to the clip");
  }
}

void testFocusOrder() {
  // Pre-order: 0 root, 1 panel (focusable) with 2, 3 (focusable); 4 root child (focusable);
  // the node array order differs from the order of the children.
  Rig rig;
  rig.nodes = {rootNode(), box(0, 0, 0, 100, 100), box(1, 0, 0, 10, 10), box(1, 20, 0, 10, 10),
               box(0, 120, 0, 10, 10)};
  rig.layoutNodes(200, 200);
  rig.flags = {inert_node, focusable_node, focusable_node, focusable_node, focusable_node};
  const auto order = focusOrder(rig.view());
  if (!check(order.has_value(), "focusOrder")) {
    return;
  }
  // Semantic array in the reverse order of the Ui nodes, one element without a Ui node and one
  // Ui node (3) without an element.
  const std::vector<SemanticNode> tree = {
      sem(no_parent, 4, SemanticRole::button), sem(no_parent, no_node, SemanticRole::group),
      sem(1, 2, SemanticRole::button), sem(1, 1, SemanticRole::group)};
  const auto snap = buildAccessibilitySnapshot(tree, rig.view(), rig.state);
  if (!check(snap.has_value(), "snapshot")) {
    return;
  }
  std::vector<std::uint32_t> expected;
  for (const std::uint32_t ui : *order) {
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
      if (tree[i].ui_node == ui) {
        expected.push_back(i);
      }
    }
  }
  check(!expected.empty() && snap->focus_order == expected,
        "focus_order is focusOrder(view) mapped to semantic indices");
  check(snap->focus_order == std::vector<std::uint32_t>({3, 2, 0}), "the expected order");
}

} // namespace

int main() {
  test_name = "ui.semantics";
  testValidate();
  testShape();
  testFocused();
  testScrollClip();
  testFocusOrder();
  return finish("semantics");
}
