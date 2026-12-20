// #300: keyboard focus. Click to focus (nearest focusable ancestor), Tab and Shift+Tab over the
// pre-order of the tree (with a non-contiguous child order), wrap and stop, disabled nodes,
// setFocus, key and text forwarding, revalidate. CPU-only: links Ui alone.
#include "ui_interaction_support.hpp"

namespace {
using namespace ui_test;

InteractionOptions policy(CapturePolicy c, FocusOnPress f, TabWrap w) {
  return InteractionOptions{c, f, w, 40.0F, 4.0F};
}

// 0 root; 1 panel (focusable); 2 label in the panel (not focusable); 3 field in the panel
// (focusable); 4 a plain box (not focusable); 5 a disabled focusable box.
Rig clickRig(FocusOnPress focus) {
  Rig rig;
  rig.nodes = {rootNode(),
               box(0, 0, 0, 100, 100),
               box(1, 10, 10, 30, 20),
               box(1, 10, 50, 30, 20),
               box(0, 120, 0, 50, 50),
               box(0, 120, 60, 50, 40)};
  rig.layoutNodes(200, 100);
  rig.flags = {inert_node,     focusable_node, pointer_node,
               focusable_node, pointer_node,   NodeInteraction{true, false, true, false}};
  rig.opts = policy(CapturePolicy::none, focus, TabWrap::wrap);
  return rig;
}

std::string click(Rig &rig, float x, float y, Button b = primary_button) {
  rig.send(moveTo(x, y));
  rig.take();
  rig.send(pressButton(b));
  rig.send(releaseButton(b));
  return rig.take();
}

void testClickToFocus() {
  Rig rig = clickRig(FocusOnPress::primary_press);
  check(click(rig, 20, 20) == "pointer_down node=2 button=primary at=(20,20)\n"
                              "focus_gained node=1 reason=pointer\n"
                              "pointer_up node=2 button=primary at=(20,20)\n"
                              "click node=2 button=primary at=(20,20)\n"
                              "",
        "a press on a label focuses the nearest focusable ancestor");
  check(rig.state.focused == 1, "the panel has the focus");
  std::string log = click(rig, 20, 60);
  check(log.find("focus_lost node=1 reason=pointer\nfocus_gained node=3 reason=pointer\n") !=
            std::string::npos,
        "a focusable node inside a focusable panel wins (nested)");
  log = click(rig, 150, 20);
  check(log.find("focus_lost node=3 reason=pointer\n") != std::string::npos &&
            log.find("focus_gained") == std::string::npos,
        "a press on a node without a focusable ancestor clears the focus");
  check(rig.state.focused == no_node, "cleared");
  rig.send(tabKey());
  rig.take();
  check(rig.state.focused == 1, "Tab from none goes to the first (the panel)");
  log = click(rig, 150, 80);
  check(log.empty() || log.find("focus_") == std::string::npos,
        "a press swallowed by a disabled node does not change the focus");
  check(rig.state.focused == 1, "still the panel");
  log = click(rig, 110, 50);
  check(log.find("focus_lost node=1 reason=pointer\n") != std::string::npos,
        "a press on nothing clears the focus");
  rig.send(tabKey());
  rig.take();
  log = click(rig, 20, 60, secondary_button);
  check(log.find("focus_") == std::string::npos, "a secondary press does not change the focus");
  check(rig.state.focused == 1, "the focus stays after a secondary press");

  Rig never = clickRig(FocusOnPress::never);
  log = click(never, 20, 20);
  check(log.find("focus_") == std::string::npos && never.state.focused == no_node,
        "FocusOnPress::never: no focus event");
}

// 0 root; 1 A; 2 B; 3 child of A; 4 child of B; 5 another child of A. Array order is
// 1 2 3 4 5, pre-order is 1 3 5 2 4.
Rig tabRig(TabWrap wrap) {
  Rig rig;
  rig.nodes = {rootNode(),
               box(0, 0, 0, 10, 10),
               box(0, 20, 0, 10, 10),
               box(1, 0, 20, 10, 10),
               box(2, 20, 20, 10, 10),
               box(1, 0, 40, 10, 10)};
  rig.layoutNodes(100, 100);
  rig.flags = {inert_node,     focusable_node, focusable_node,
               focusable_node, focusable_node, focusable_node};
  rig.opts = policy(CapturePolicy::none, FocusOnPress::never, wrap);
  return rig;
}

std::string focusLog(Rig &rig, const std::vector<InputEvent> &keys) {
  std::string text;
  for (const InputEvent &key : keys) {
    rig.send(key);
    text += std::to_string(rig.state.focused == no_node ? -1 : static_cast<int>(rig.state.focused));
    text += ' ';
  }
  rig.take();
  return text;
}

void testOrder() {
  Rig rig = tabRig(TabWrap::wrap);
  const auto order = focusOrder(rig.view());
  check(order.has_value() && *order == std::vector<std::uint32_t>({1, 3, 5, 2, 4}),
        "the focus order is the pre-order of the tree, not the array order");
  rig.flags[5].enabled = false;
  const auto skipped = focusOrder(rig.view());
  check(skipped.has_value() && *skipped == std::vector<std::uint32_t>({1, 3, 2, 4}),
        "a disabled node is not in the order");
  rig.flags[5] = focusable_node;
  rig.flags[3].focusable = false;
  const auto plain = focusOrder(rig.view());
  check(plain.has_value() && *plain == std::vector<std::uint32_t>({1, 5, 2, 4}),
        "a node that is not focusable is not in the order");
}

void testTab() {
  const std::vector<InputEvent> forward(7, tabKey());
  Rig wrap = tabRig(TabWrap::wrap);
  check(focusLog(wrap, forward) == "1 3 5 2 4 1 3 ", "Tab in pre-order, wrapping at the end");
  Rig stop = tabRig(TabWrap::stop);
  check(focusLog(stop, forward) == "1 3 5 2 4 4 4 ", "Tab stops at the last node");
  const std::vector<InputEvent> backward(7, tabKey(true));
  Rig wrap_back = tabRig(TabWrap::wrap);
  check(focusLog(wrap_back, backward) == "4 2 5 3 1 4 2 ",
        "Shift+Tab from none goes to the last, in reverse pre-order, wrapping");
  Rig stop_back = tabRig(TabWrap::stop);
  check(focusLog(stop_back, backward) == "4 2 5 3 1 1 1 ", "Shift+Tab stops at the first node");

  Rig rig = tabRig(TabWrap::wrap);
  rig.flags[5].enabled = false;
  check(focusLog(rig, std::vector<InputEvent>(5, tabKey())) == "1 3 2 4 1 ",
        "a disabled node is skipped");
  // The events of one step, the reasons, release and repeat.
  rig = tabRig(TabWrap::wrap);
  rig.send(tabKey());
  check(rig.take() == "focus_gained node=1 reason=next\n", "from none: only a gain");
  rig.send(tabKey());
  check(rig.take() == "focus_lost node=1 reason=next\nfocus_gained node=3 reason=next\n",
        "a step: lost, then gained");
  rig.send(tabKey(true));
  check(rig.take() == "focus_lost node=3 reason=previous\nfocus_gained node=1 reason=previous\n",
        "Shift+Tab");
  rig.send(tabKey(false, KeyAction::release));
  check(rig.take().empty() && rig.state.focused == 1, "the release of Tab does nothing");
  rig.send(tabKey(false, KeyAction::repeat));
  check(rig.state.focused == 3, "a repeat of Tab moves on");
  // A tab with nothing focusable, and a single focusable node.
  Rig none = tabRig(TabWrap::wrap);
  for (auto &f : none.flags) {
    f = inert_node;
  }
  none.send(tabKey());
  check(none.take().empty() && none.state.focused == no_node, "nothing is focusable: no change");
  Rig one = tabRig(TabWrap::wrap);
  for (auto &f : one.flags) {
    f = inert_node;
  }
  one.flags[2] = focusable_node;
  one.send(tabKey());
  one.take();
  one.send(tabKey());
  check(one.take().empty() && one.state.focused == 2, "a single focusable node: Tab keeps it");
  // The focus node itself was disabled but the application did not revalidate: Tab moves on from
  // its position.
  Rig stale = tabRig(TabWrap::wrap);
  stale.send(tabKey());
  stale.send(tabKey());
  stale.flags[3].enabled = false;
  stale.take();
  stale.send(tabKey());
  check(stale.take() == "focus_lost node=3 reason=next\nfocus_gained node=5 reason=next\n",
        "Tab from a node that is no longer focusable continues after it");
}

void testSetFocus() {
  Rig rig = tabRig(TabWrap::wrap);
  auto result = setFocus(rig.state, rig.view(), 3, FocusReason::programmatic, rig.events);
  check(result.has_value() && rig.take() == "focus_gained node=3 reason=programmatic\n",
        "setFocus gains");
  result = setFocus(rig.state, rig.view(), 3, FocusReason::programmatic, rig.events);
  check(result.has_value() && rig.take().empty(), "the same node: no event");
  result = setFocus(rig.state, rig.view(), 4, FocusReason::programmatic, rig.events);
  check(result.has_value() && rig.take() == "focus_lost node=3 reason=programmatic\n"
                                            "focus_gained node=4 reason=programmatic\n",
        "setFocus moves");
  rig.flags[1] = pointer_node;
  const InteractionState before = rig.state;
  check(hasError(setFocus(rig.state, rig.view(), 1, FocusReason::programmatic, rig.events),
                 UiError::not_focusable),
        "a node that is not focusable");
  rig.flags[2].enabled = false;
  check(hasError(setFocus(rig.state, rig.view(), 2, FocusReason::programmatic, rig.events),
                 UiError::not_focusable),
        "a disabled node");
  check(hasError(setFocus(rig.state, rig.view(), 99, FocusReason::programmatic, rig.events),
                 UiError::node_out_of_range),
        "out of range");
  check(hasError(setFocus(rig.state, rig.view(), 3, rawEnum<FocusReason>(0), rig.events),
                 UiError::invalid_event),
        "reason 0");
  check(sameState(rig.state, before) && rig.events.empty(), "failures change nothing");
  result = setFocus(rig.state, rig.view(), no_node, FocusReason::programmatic, rig.events);
  check(result.has_value() && rig.take() == "focus_lost node=4 reason=programmatic\n",
        "setFocus(no_node) clears");
  // nearestFocusable
  const auto nearest = nearestFocusable(rig.view(), 3);
  check(nearest.has_value() && *nearest == 3, "the node itself, when focusable");
  rig.flags[3].focusable = false;
  const auto up = nearestFocusable(rig.view(), 3);
  check(up.has_value() && *up == no_node, "no ancestor is focusable (node 1 is not any more)");
  rig.flags[1] = focusable_node;
  const auto parent = nearestFocusable(rig.view(), 3);
  check(parent.has_value() && *parent == 1, "the parent");
  check(hasError(nearestFocusable(rig.view(), 99), UiError::node_out_of_range), "out of range");
}

void testForwarding() {
  Rig rig = tabRig(TabWrap::wrap);
  rig.send(otherKey(65));
  rig.send(TextInput{U'x'});
  check(rig.take().empty(), "with nothing focused, keys and text go nowhere");
  check(setFocus(rig.state, rig.view(), 3, FocusReason::programmatic, rig.events).has_value(),
        "focus 3");
  rig.take();
  rig.send(otherKey(65));
  check(rig.take() == "key_forwarded node=3 action=press key=65 scancode=165 mods=0\n",
        "a key goes to the focused node, raw values unchanged");
  rig.send(otherKey(65, KeyAction::repeat));
  rig.send(otherKey(65, KeyAction::release));
  check(rig.take() == "key_forwarded node=3 action=repeat key=65 scancode=165 mods=0\n"
                      "key_forwarded node=3 action=release key=65 scancode=165 mods=0\n",
        "repeat and release too");
  rig.send(TextInput{U'\x1F600'});
  check(rig.take() == "text_forwarded node=3 cp=128512\n", "text goes to the focused node");
  rig.send(tabKey());
  const std::string log = rig.take();
  check(log.find("key_forwarded") == std::string::npos, "Tab is consumed by navigation");
  // A disabled focused node gets nothing, even before revalidate.
  rig.flags[rig.state.focused].enabled = false;
  rig.send(otherKey(65));
  rig.send(TextInput{U'y'});
  check(rig.take().empty(), "a disabled focused node receives nothing");
  // Keys do not touch hover or press.
  Rig pointer = tabRig(TabWrap::wrap);
  pointer.send(moveTo(5, 5));
  pointer.take();
  pointer.send(otherKey(65));
  check(pointer.take().empty() && pointer.state.hovered == 1, "keys leave the pointer alone");
}

void testRevalidate() {
  // A disabled focused node.
  Rig rig = tabRig(TabWrap::wrap);
  check(setFocus(rig.state, rig.view(), 3, FocusReason::programmatic, rig.events).has_value(),
        "focus 3");
  rig.take();
  rig.flags[3].enabled = false;
  check(revalidate(rig.state, rig.view(), rig.events).has_value(), "revalidate");
  check(rig.take() == "focus_lost node=3 reason=invalidated\n" && rig.state.focused == no_node,
        "the focus is dropped, with the reason");
  check(revalidate(rig.state, rig.view(), rig.events).has_value() && rig.take().empty(),
        "revalidating a valid state does nothing");

  // A node no longer focusable.
  rig = tabRig(TabWrap::wrap);
  check(setFocus(rig.state, rig.view(), 4, FocusReason::programmatic, rig.events).has_value(),
        "focus 4");
  rig.take();
  rig.flags[4].focusable = false;
  check(revalidate(rig.state, rig.view(), rig.events).has_value() &&
            rig.take() == "focus_lost node=4 reason=invalidated\n",
        "not focusable any more");

  // The tree shrank: nodes at the end vanish silently.
  rig = tabRig(TabWrap::wrap);
  rig.send(moveTo(5, 45)); // node 5 is [0,10) x [40,50)
  check(setFocus(rig.state, rig.view(), 5, FocusReason::programmatic, rig.events).has_value(),
        "focus 5");
  rig.take();
  check(rig.state.hovered == 5, "node 5 hovered");
  rig.nodes.resize(4);
  rig.results.resize(4);
  rig.flags.resize(4);
  check(hasError(processEvent(rig.state, rig.view(), rig.opts, moveTo(1, 1), rig.events),
                 UiError::node_out_of_range),
        "a stale state is refused by processEvent");
  check(rig.events.empty(), "and writes nothing");
  check(revalidate(rig.state, rig.view(), rig.events).has_value(), "revalidate");
  check(rig.take().empty() && rig.state.focused == no_node && rig.state.hovered == no_node,
        "vanished nodes get no event and are dropped from the state");
  rig.send(moveTo(1, 1));
  check(rig.take() == "hover_enter node=1\n", "the state works again");

  // A pressed node that is disabled mid-press: the press is cancelled (and the capture ends).
  for (const bool capture : {false, true}) {
    Rig press = tabRig(TabWrap::wrap);
    press.opts = policy(capture ? CapturePolicy::automatic_while_pressed : CapturePolicy::none,
                        FocusOnPress::never, TabWrap::wrap);
    press.send(moveTo(5, 5));
    press.send(pressButton());
    press.take();
    press.flags[1].enabled = false;
    check(revalidate(press.state, press.view(), press.events).has_value(), "revalidate");
    const std::string expected =
        std::string("cancelled node=1 button=primary reason=invalidated\n") +
        (capture ? "capture_ended node=1\n" : "") + "hover_leave node=1\n";
    check(press.take() == expected, capture ? "press cancelled, capture ended" : "press cancelled");
    check(press.state.pressed == no_node && press.state.captured == no_node, "state cleared");
  }

  // Hover is re-evaluated at the last pointer position against the new layout.
  Rig moved = tabRig(TabWrap::wrap);
  moved.send(moveTo(5, 5));
  moved.take();
  moved.nodes[1] = box(0, 50, 50, 10, 10);
  moved.nodes[2] = box(0, 0, 0, 10, 10);
  moved.layoutNodes(100, 100);
  moved.flags = {inert_node, focusable_node, focusable_node, inert_node, inert_node, inert_node};
  check(revalidate(moved.state, moved.view(), moved.events).has_value(), "revalidate");
  check(moved.take() == "hover_leave node=1\nhover_enter node=2\n",
        "a node moved under a still pointer is noticed");

  // Errors: revalidate validates the view and the shape of the state.
  rig = tabRig(TabWrap::wrap);
  std::vector<NodeInteraction> shorter(2, inert_node);
  check(
      hasError(revalidate(rig.state, InteractionView{rig.nodes, rig.results, shorter}, rig.events),
               UiError::interaction_size_mismatch),
      "short flags");
  InteractionState broken;
  broken.captured = 1;
  check(hasError(revalidate(broken, rig.view(), rig.events), UiError::invalid_state),
        "captured without pressed");
}

void testExtras() {
  // focusNext / focusPrevious called directly, and their policy check.
  Rig rig = tabRig(TabWrap::wrap);
  check(focusNext(rig.state, rig.view(), TabWrap::stop, rig.events).has_value() &&
            rig.state.focused == 1,
        "focusNext from none");
  check(focusPrevious(rig.state, rig.view(), TabWrap::wrap, rig.events).has_value() &&
            rig.state.focused == 4,
        "focusPrevious wraps to the last");
  const InteractionState before = rig.state;
  const std::size_t size = rig.events.size();
  check(hasError(focusNext(rig.state, rig.view(), rawEnum<TabWrap>(0), rig.events),
                 UiError::invalid_event) &&
            sameState(rig.state, before) && rig.events.size() == size,
        "an unnamed wrap policy changes nothing");

  // Losing the window focus keeps the focused node; a vanished pressed node is dropped silently.
  Rig press = tabRig(TabWrap::wrap);
  press.opts = policy(CapturePolicy::automatic_while_pressed, FocusOnPress::never, TabWrap::wrap);
  check(setFocus(press.state, press.view(), 3, FocusReason::programmatic, press.events).has_value(),
        "focus 3");
  press.send(moveTo(5, 45));
  press.send(pressButton());
  press.take();
  press.send(WindowFocusChanged{false});
  press.take();
  check(press.state.focused == 3, "the window focus loss keeps the focused node");
  press.send(moveTo(5, 45));
  press.send(pressButton());
  press.take();
  press.nodes.resize(3);
  press.results.resize(3);
  press.flags.resize(3);
  check(revalidate(press.state, press.view(), press.events).has_value() && press.take().empty() &&
            press.state.pressed == no_node && press.state.captured == no_node,
        "a pressed node beyond the array is dropped without an event");
}

} // namespace

int main() {
  test_name = "ui.focus";
  testClickToFocus();
  testOrder();
  testTab();
  testSetFocus();
  testForwarding();
  testRevalidate();
  testExtras();
  return finish("focus");
}
