// #359 part 1: the application's semantic tree and the accessibility snapshot. CPU-only: links Ui
// alone. validate, the shape of the snapshot, focus, visible bounds under scroll and clip, and the
// focus order.
#include "ui_scroll_support.hpp"

#include <terreate/ui/semantics.hpp>

namespace {
using namespace ui_test;

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
SemanticNode element(std::uint32_t parent, std::uint32_t ui_node, SemanticRole role,
                     const char *name) {
  SemanticNode node;
  node.parent = parent;
  node.ui_node = ui_node;
  node.role = role;
  node.name = name;
  return node;
}

/// 0 root 200 x 100; 1 a vertical scroll container 100 x 100 scrolled by 15; 2..6 five rows of
/// 100 x 30 inside it; 7 a plain box at (120, 0) that is not in the semantic tree. Rows 2..6 are
/// focusable; the box is not.
struct Scene {
  std::vector<Node> nodes;
  std::vector<NodeLayout> results;
  std::vector<NodeInteraction> flags;
  std::vector<ScrollOffset> offsets;
  InteractionState state;

  Scene() {
    nodes = listTree(5);
    nodes.push_back(box(0, 120, 0, 50, 50));
    offsets = zeros(nodes);
    offsets[1] = ScrollOffset{0.0F, 15.0F};
    results = runScroll(nodes, offsets, options(200, 100));
    flags.assign(nodes.size(), inert_node);
    for (std::size_t i = 2; i < 7; ++i) {
      flags[i] = focusable_node;
    }
  }
  [[nodiscard]] InteractionView view() const {
    return InteractionView{nodes, results, flags, offsets};
  }
};

SemanticNode validNode() { return element(no_parent, no_node, SemanticRole::group, "g"); }

void testRoles() {
  check(static_cast<int>(SemanticRole::group) == 1 && static_cast<int>(SemanticRole::link) == 14,
        "the roles are numbered 1 to 14");
  std::vector<SemanticNode> tree = {validNode()};
  check(validate(tree, 0).has_value(), "a valid element validates");
  tree[0].role = rawEnum<SemanticRole>(0);
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "role 0 is refused");
  tree[0].role = rawEnum<SemanticRole>(15);
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "role 15 is refused");
  tree[0] = validNode();
  tree[0].checked = rawEnum<CheckedState>(0);
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "checked 0 is refused");
  tree[0] = validNode();
  tree[0].expanded = rawEnum<ExpandedState>(0);
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "expanded 0 is refused");
  tree[0] = validNode();
  tree[0].role = SemanticRole{};
  check(!validate(tree, 0).has_value(), "an element that never set its role is refused");
  check(validate(std::span<const SemanticNode>{}, 0).has_value(), "an empty tree validates");
}

void testValidate() {
  std::vector<SemanticNode> tree = {validNode(), element(0, no_node, SemanticRole::button, "b")};
  check(validate(tree, 0).has_value(), "a parent before its child validates");

  tree[1].parent = 2;
  tree.push_back(element(0, no_node, SemanticRole::text, "t"));
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "a parent after its child");
  tree[1].parent = 1;
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "a self parent");
  tree[1].parent = 0;

  tree[2].ui_node = 3;
  check(hasError(validate(tree, 3), UiError::node_out_of_range), "ui_node past the node count");
  check(validate(tree, 4).has_value(), "ui_node below the node count");
  tree[2].ui_node = no_node;

  tree[1].role = SemanticRole::slider;
  tree[1].range = SemanticRange{0.0, 10.0, 11.0, 1.0};
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "current above max");
  tree[1].range = SemanticRange{0.0, 10.0, -1.0, 1.0};
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "current below min");
  tree[1].range = SemanticRange{0.0, 10.0, 10.0, 1.0};
  check(validate(tree, 0).has_value(), "current equal to max");

  tree[2].role = SemanticRole::text_field;
  tree[2].value = "h\xC3\xA9llo";
  tree[2].text_selection = SemanticTextSelection{0, 6};
  check(validate(tree, 0).has_value(), "a selection to the end of the value (6 bytes)");
  tree[2].text_selection = SemanticTextSelection{0, 7};
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "focus past the value");
  tree[2].text_selection = SemanticTextSelection{7, 0};
  check(hasError(validate(tree, 0), UiError::invalid_semantics), "anchor past the value");
}

void testShape() {
  Scene scene;
  // The semantic tree: a window group with no node, a list on node 1 whose items are nodes 2 and
  // 4 (3, 5, 6 and 7 have no element), and an element with no node and its own bounds.
  std::vector<SemanticNode> tree;
  tree.push_back(element(no_parent, no_node, SemanticRole::group, "window"));
  tree.push_back(element(0, 1, SemanticRole::list, "rows"));
  tree.push_back(element(1, 2, SemanticRole::list_item, "first"));
  tree.push_back(element(1, 4, SemanticRole::list_item, "third"));
  SemanticNode virtual_node = element(0, no_node, SemanticRole::image, "logo");
  virtual_node.bounds = rect(150, 60, 190, 90);
  virtual_node.description = "a logo";
  tree.push_back(virtual_node);
  tree[3].checked = CheckedState::mixed;
  tree[3].expanded = ExpandedState::collapsed;
  tree[3].selected = true;

  auto snapshot = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  if (!check(snapshot.has_value(), "the snapshot builds")) {
    return;
  }
  check(snapshot->nodes.size() == tree.size(), "one element per semantic node");
  for (std::size_t i = 0; i < tree.size() && i < snapshot->nodes.size(); ++i) {
    const AccessibilityNode &out = snapshot->nodes[i];
    check(out.parent == tree[i].parent && out.ui_node == tree[i].ui_node &&
              out.role == tree[i].role && out.name == tree[i].name,
          "element " + std::to_string(i) + " keeps parent, node, role and name");
  }
  const auto &nodes = snapshot->nodes;
  check(nodes[3].checked == CheckedState::mixed && nodes[3].expanded == ExpandedState::collapsed &&
            nodes[3].selected && !nodes[3].read_only,
        "states are copied");
  check(nodes[4].description == "a logo", "the description is copied");
  // No node: the application's bounds, focusable = false, enabled = true.
  check(nodes[0].bounds == std::nullopt && !nodes[0].focusable && nodes[0].enabled &&
            !nodes[0].focused,
        "a group without node or bounds has none and the defaults");
  if (const auto &bounds = nodes[4].bounds;
      check(bounds.has_value(), "bounds of a node-less element") && bounds.has_value()) {
    checkRect("application bounds", *bounds, rect(150, 60, 190, 90), 0.0F);
  }
  check(!nodes[4].focusable && nodes[4].enabled, "a node-less element is not focusable, enabled");
  // With a node: the flags come from NodeInteraction.
  check(nodes[2].focusable && nodes[2].enabled && !nodes[1].focusable,
        "focusable and enabled come from the node flags");
  scene.flags[4].enabled = false;
  auto disabled = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(disabled && !disabled->nodes[3].enabled, "a disabled node gives enabled = false");
  scene.flags[4].enabled = true;

  auto again = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(again && *again == *snapshot, "the snapshot is a value: the same input gives equal output");
  tree[2].name = "other";
  auto changed = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(changed && !(*changed == *snapshot), "a different name compares unequal");
}

void testFocused() {
  Scene scene;
  std::vector<SemanticNode> tree = {element(no_parent, 1, SemanticRole::list, "rows"),
                                    element(0, 2, SemanticRole::list_item, "a"),
                                    element(0, 3, SemanticRole::list_item, "b"),
                                    element(no_parent, no_node, SemanticRole::group, "none")};
  scene.state.focused = 3;
  auto snapshot = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  if (!check(snapshot.has_value(), "the snapshot builds")) {
    return;
  }
  check(!snapshot->nodes[0].focused && !snapshot->nodes[1].focused && snapshot->nodes[2].focused &&
            !snapshot->nodes[3].focused,
        "only the element on the focused node is focused");
  scene.state.focused = no_node;
  auto none = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(none && !none->nodes[0].focused && !none->nodes[1].focused && !none->nodes[2].focused &&
            !none->nodes[3].focused,
        "with no focus nothing is focused (a node-less element never is)");
  scene.state.focused = 7;
  auto unnamed = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(unnamed && !unnamed->nodes[0].focused && !unnamed->nodes[3].focused,
        "a focus on a node no element names focuses no element");
  scene.state.focused = 99;
  check(hasError(buildAccessibilitySnapshot(tree, scene.view(), scene.state),
                 UiError::node_out_of_range),
        "a state outside the node array is refused");
}

void testBounds() {
  Scene scene;
  // Rows (layout, offset 15): row 0 is -15..15 (clipped to 0..15), row 3 is 75..105 (clipped to
  // 75..100), row 4 is 105..135 (nothing visible).
  std::vector<SemanticNode> tree = {element(no_parent, 1, SemanticRole::scroll_area, "area"),
                                    element(0, 2, SemanticRole::list_item, "partly above"),
                                    element(0, 3, SemanticRole::list_item, "inside"),
                                    element(0, 5, SemanticRole::list_item, "partly below"),
                                    element(0, 6, SemanticRole::list_item, "hidden")};
  auto snapshot = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  if (!check(snapshot.has_value(), "the snapshot builds")) {
    return;
  }
  const auto &nodes = snapshot->nodes;
  if (const auto &bounds = nodes[0].bounds;
      check(bounds.has_value(), "the container is visible") && bounds.has_value()) {
    checkRect("container", *bounds, rect(0, 0, 100, 100), 0.0F);
  }
  if (const auto &bounds = nodes[1].bounds;
      check(bounds.has_value(), "a row scrolled partly out above is visible") &&
      bounds.has_value()) {
    checkRect("row above", *bounds, rect(0, 0, 100, 15), 0.0F);
  }
  if (const auto &bounds = nodes[2].bounds;
      check(bounds.has_value(), "a row inside is visible") && bounds.has_value()) {
    checkRect("row inside", *bounds, rect(0, 15, 100, 45), 0.0F);
  }
  if (const auto &bounds = nodes[3].bounds;
      check(bounds.has_value(), "a row cut by the clip below is visible") && bounds.has_value()) {
    checkRect("row below", *bounds, rect(0, 75, 100, 100), 0.0F);
  }
  check(!nodes[4].bounds.has_value(), "a row clipped away completely has no visible bounds");
  check(!scene.results[6].visible, "(the layout agrees that the row is not visible)");
}

void testFocusOrder() {
  Scene scene;
  // Ui nodes 2..6 are focusable; the elements name 6, 2 and 4 (in that semantic order), the
  // semantic tree is shaped unlike the Ui tree, and nodes 3 and 5 have no element.
  std::vector<SemanticNode> tree = {element(no_parent, no_node, SemanticRole::group, "g"),
                                    element(0, 6, SemanticRole::tab, "six"),
                                    element(0, 2, SemanticRole::tab, "two"),
                                    element(2, 4, SemanticRole::tab, "four")};
  auto expected = focusOrder(scene.view());
  if (!check(expected.has_value() && expected->size() == 5, "five focusable nodes")) {
    return;
  }
  auto snapshot = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  if (!check(snapshot.has_value(), "the snapshot builds")) {
    return;
  }
  // The pre-order of the Ui is 2, 3, 4, 5, 6; the elements of those are 2, (none), 3, (none), 1.
  check(snapshot->focus_order == std::vector<std::uint32_t>({2, 3, 1}),
        "the focus order is the Ui order written as semantic indices");
  // Two elements on one node: the first one is named.
  tree.push_back(element(0, 2, SemanticRole::button, "again"));
  auto twice = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(twice && twice->focus_order == snapshot->focus_order,
        "an element named twice is listed once, at the first element");
}

void testErrors() {
  Scene scene;
  std::vector<SemanticNode> tree = {element(no_parent, 99, SemanticRole::group, "bad")};
  check(hasError(buildAccessibilitySnapshot(tree, scene.view(), scene.state),
                 UiError::node_out_of_range),
        "a ui_node outside the node array fails the snapshot");
  tree[0] = element(3, no_node, SemanticRole::group, "bad");
  check(hasError(buildAccessibilitySnapshot(tree, scene.view(), scene.state),
                 UiError::invalid_semantics),
        "an invalid tree fails the snapshot");
  const InteractionView empty{};
  check(!buildAccessibilitySnapshot({}, empty, InteractionState{}).has_value(),
        "an empty view is refused");
  auto none = buildAccessibilitySnapshot({}, scene.view(), scene.state);
  check(none && none->nodes.empty() && none->focus_order.empty(),
        "an empty semantic tree gives an empty snapshot");
}

std::vector<SemanticNode> sampleTree() {
  return {element(no_parent, no_node, SemanticRole::group, "root"),
          element(0, 2, SemanticRole::button, "a"), element(0, 3, SemanticRole::button, "b"),
          element(0, no_node, SemanticRole::text_field, "t")};
}

AccessibilitySnapshot snapshotOf(const Scene &scene, const std::vector<SemanticNode> &tree) {
  auto built = buildAccessibilitySnapshot(tree, scene.view(), scene.state);
  check(built.has_value(), "the sample snapshot builds");
  return built.value_or(AccessibilitySnapshot{});
}

bool onlyChange(const std::vector<AccessibilityChange> &changes, AccessibilityChangeKind kind,
                std::size_t index) {
  return changes.size() == 1 && changes[0].kind == kind && changes[0].index == index;
}

void testDiff() {
  Scene scene;
  auto tree = sampleTree();
  const auto base = snapshotOf(scene, tree);
  check(diffAccessibilitySnapshots(base, base).empty(), "equal snapshots have no difference");

  auto changed = base;
  changed.nodes[2].name = "other";
  check(onlyChange(diffAccessibilitySnapshots(base, changed), AccessibilityChangeKind::name_changed, 2),
        "a name change is reported at its element");
  changed = base;
  changed.nodes[3].value = "x";
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::value_changed, 3),
        "a value change is reported");
  changed = base;
  changed.nodes[1].checked = CheckedState::checked;
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::state_changed, 1),
        "a checked change is a state change");
  changed = base;
  changed.nodes[1].enabled = false;
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::state_changed, 1),
        "an enabled change is a state change");
  changed = base;
  changed.nodes[3].bounds = Rect{{0.0F, 0.0F}, {1.0F, 1.0F}};
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::bounds_changed, 3),
        "a bounds change is reported");
  changed = base;
  changed.nodes[3].text_selection = SemanticTextSelection{0, 0};
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::text_selection_changed, 3),
        "a text selection change is reported");

  InteractionState moved = scene.state;
  std::vector<InteractionEvent> events;
  check(setFocus(moved, scene.view(), 3, FocusReason::programmatic, events).has_value(),
        "focus moves");
  const auto focused = buildAccessibilitySnapshot(tree, scene.view(), moved);
  check(focused.has_value(), "the focused snapshot builds");
  if (focused) {
    const auto diff = diffAccessibilitySnapshots(base, *focused);
    check(onlyChange(diff, AccessibilityChangeKind::focus_changed, 2),
          "a focus move is reported at the element of the focused node");
  }

  changed = base;
  changed.nodes[1].name = "z";
  changed.nodes[2].parent = 1;
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::structure_changed, 2),
        "a parent change is the only change reported");
  changed = base;
  changed.nodes.pop_back();
  changed.nodes[0].name = "z";
  check(onlyChange(diffAccessibilitySnapshots(base, changed),
                   AccessibilityChangeKind::structure_changed, 3),
        "a count change is the only change reported");
}

bool sameState(const InteractionState &a, const InteractionState &b) {
  return a.hovered == b.hovered && a.pressed == b.pressed && a.captured == b.captured &&
         a.focused == b.focused && a.dragged == b.dragged;
}

AccessibilityAction actionOf(AccessibilityActionKind kind, std::size_t element) {
  AccessibilityAction action;
  action.kind = kind;
  action.element = element;
  action.value = "v";
  return action;
}

void testActions() {
  Scene scene;
  const auto tree = sampleTree();
  const ScrollIntoViewOptions options{0.0F};
  std::vector<InteractionEvent> events;

  InteractionState state = scene.state;
  auto focus = applyAccessibilityAction(actionOf(AccessibilityActionKind::focus, 2), tree, state,
                                        scene.view(), options, events);
  check(focus && focus->outcome == AccessibilityActionOutcome::handled_by_ui, "focus is Ui's");
  check(state.focused == 3, "focus sets the focused node to the ui_node");
  check(!events.empty() && events.back().kind == InteractionEventKind::focus_gained &&
            events.back().focus_reason == FocusReason::programmatic,
        "focus appends a focus_gained event");

  state = scene.state;
  events.clear();
  auto scroll = applyAccessibilityAction(actionOf(AccessibilityActionKind::scroll_into_view, 1),
                                         tree, state, scene.view(), options, events);
  auto expected = scrollIntoViewChain(scene.nodes, scene.results, scene.offsets, 2, options);
  check(scroll.has_value() && expected.has_value(), "scroll_into_view succeeds");
  if (scroll && expected) {
    check(scroll->outcome == AccessibilityActionOutcome::handled_by_ui, "scroll is Ui's");
    check(scroll->scroll.size() == expected->size(), "scroll equals scrollIntoViewChain in size");
    for (std::size_t i = 0; i < expected->size() && i < scroll->scroll.size(); ++i) {
      check(scroll->scroll[i].node == (*expected)[i].node &&
                scroll->scroll[i].offset.x == (*expected)[i].offset.x &&
                scroll->scroll[i].offset.y == (*expected)[i].offset.y,
            "scroll equals scrollIntoViewChain");
    }
  }
  check(sameState(state, scene.state) && events.empty(), "scroll_into_view leaves state and events alone");

  const AccessibilityActionKind app_kinds[] = {
      AccessibilityActionKind::activate, AccessibilityActionKind::set_value,
      AccessibilityActionKind::increment, AccessibilityActionKind::decrement,
      AccessibilityActionKind::set_text_selection};
  for (const auto kind : app_kinds) {
    state = scene.state;
    auto result = applyAccessibilityAction(actionOf(kind, 1), tree, state, scene.view(), options,
                                           events);
    check(result && result->outcome == AccessibilityActionOutcome::application_must_handle &&
              result->scroll.empty(),
          "an application action is left to the application");
    check(sameState(state, scene.state) && events.empty(), "an application action changes nothing");
  }
  for (const auto kind : {AccessibilityActionKind::focus, AccessibilityActionKind::scroll_into_view,
                          AccessibilityActionKind::activate}) {
    state = scene.state;
    auto result = applyAccessibilityAction(actionOf(kind, 3), tree, state, scene.view(), options,
                                           events);
    check(result && result->outcome == AccessibilityActionOutcome::application_must_handle,
          "an element without a ui_node is left to the application");
    check(sameState(state, scene.state) && events.empty(), "an element without a ui_node changes nothing");
  }
  check(hasError(applyAccessibilityAction(actionOf(AccessibilityActionKind::focus, 9), tree, state,
                                          scene.view(), options, events),
                 UiError::invalid_semantics),
        "an element index out of range is refused");
}

} // namespace

int main() {
  test_name = "ui.semantics";
  testRoles();
  testValidate();
  testShape();
  testFocused();
  testBounds();
  testFocusOrder();
  testErrors();
  testDiff();
  testActions();
  return finish("semantics");
}
