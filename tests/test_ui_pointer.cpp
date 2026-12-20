// #300: pointer interaction. Hover, press, click, drag off and release, capture on and off,
// buttons, cancel (pointer leaves, window focus lost), what is ignored, the errors and the
// strong guarantee, determinism (a golden hash of the event log of a scripted sequence).
// CPU-only: links Ui alone.
#include "ui_interaction_support.hpp"

#include <limits>

namespace {
using namespace ui_test;

// 0 root (inert) 200x100; 1 and 2 buttons [0,50) and [60,110) x [0,50); 3 a disabled button
// [120,170) x [0,50); 4 a scrim [0,200) x [60,100) that blocks and is not a target.
Rig makeRig(InteractionOptions opts = plain_options) {
  Rig rig;
  rig.nodes = {rootNode(), box(0, 0, 0, 50, 50), box(0, 60, 0, 50, 50), box(0, 120, 0, 50, 50),
               box(0, 0, 60, 200, 40)};
  rig.layoutNodes(200, 100);
  rig.flags = {inert_node, pointer_node, pointer_node, NodeInteraction{true, false, false, false},
               NodeInteraction{false, true, false, true}};
  rig.opts = opts;
  return rig;
}

void testHover() {
  Rig rig = makeRig();
  check(rig.run1(moveTo(10, 10)) == "hover_enter node=1\n", "enter a node");
  check(rig.run1(moveTo(20, 20)).empty(), "moving inside: nothing");
  check(rig.run1(moveTo(70, 10)) == "hover_leave node=1\nhover_enter node=2\n",
        "moving to another node: leave then enter");
  check(rig.run1(moveTo(150, 10)) == "hover_leave node=2\n",
        "a disabled node swallows the hit and gets no hover");
  check(rig.run1(moveTo(10, 70)).empty(), "a blocker is not a target");
  check(rig.run1(moveTo(10, 10)) == "hover_enter node=1\n", "back on node 1");
  check(rig.run1(PointerEntered{}).empty(), "PointerEntered changes nothing");
  check(rig.run1(PointerLeft{}) == "hover_leave node=1\n", "the pointer leaves the window");
  check(!rig.state.pointer_known && rig.state.hovered == no_node, "the pointer is unknown");
  check(rig.run1(PointerLeft{}).empty(), "leaving twice: nothing");
  check(rig.run1(pressButton()).empty(), "a press without a known pointer is ignored");
  check(rig.run1(releaseButton()).empty(), "and its release too");
}

void testClickNoCapture() {
  Rig rig = makeRig();
  rig.send(moveTo(10, 10));
  rig.take();
  check(rig.run1(pressButton()) == "pointer_down node=1 button=primary at=(10,10)\n", "press");
  check(rig.state.pressed == 1 && rig.state.captured == no_node, "pressed, not captured");
  check(rig.run1(moveTo(20, 20)) == "pointer_moved node=1 button=primary at=(20,20)\n",
        "a move while pressed is a drag event for the pressed node");
  check(rig.run1(releaseButton()) ==
            "pointer_up node=1 button=primary at=(20,20)\nclick node=1 button=primary at=(20,20)\n",
        "release on the same node: up, then click");
  check(rig.state.pressed == no_node, "no press is active any more");

  // Drag off the node and release over empty space: no click, the press is cancelled.
  rig.send(pressButton());
  rig.take();
  check(rig.run1(moveTo(150, 80)) ==
            "hover_leave node=1\npointer_moved node=1 button=primary at=(150,80)\n",
        "drag off");
  check(rig.run1(releaseButton()) == "cancelled node=1 button=primary reason=released_elsewhere\n",
        "release elsewhere: no click, no pointer_up for nobody");

  // Press on A, move to B, release on B: no click anywhere; B gets the release.
  rig.send(moveTo(10, 10));
  rig.send(pressButton());
  rig.take();
  rig.send(moveTo(70, 10));
  rig.take();
  check(rig.run1(releaseButton()) == "cancelled node=1 button=primary reason=released_elsewhere\n"
                                     "pointer_up node=2 button=primary at=(70,10)\n",
        "press on A, release on B: A is cancelled, B gets the up, no click");

  // Out and back in before the release: still a click on the pressed node.
  rig.send(moveTo(10, 10));
  rig.send(pressButton());
  rig.send(moveTo(150, 80));
  rig.send(moveTo(12, 12));
  rig.take();
  check(rig.run1(releaseButton()) ==
            "pointer_up node=1 button=primary at=(12,12)\nclick node=1 button=primary at=(12,12)\n",
        "back on the pressed node: a click");
}

void testCapture() {
  Rig rig = makeRig(InteractionOptions{CapturePolicy::automatic_while_pressed, FocusOnPress::never,
                                       TabWrap::wrap, 40.0F, 4.0F});
  rig.send(moveTo(10, 10));
  rig.take();
  check(rig.run1(pressButton()) ==
            "pointer_down node=1 button=primary at=(10,10)\ncapture_began node=1\n",
        "press captures");
  check(rig.state.captured == 1, "captured");
  check(rig.run1(moveTo(70, 10)) == "hover_leave node=1\nhover_enter node=2\n"
                                    "pointer_moved node=1 button=primary at=(70,10)\n",
        "hover follows the pointer, the drag goes to the captured node");
  check(rig.run1(releaseButton()) ==
            "pointer_up node=1 button=primary at=(70,10)\ncapture_ended node=1\n",
        "release over ANOTHER node with capture: the up ends on the captured node, no click");
  rig.send(moveTo(10, 10));
  rig.send(pressButton());
  rig.send(moveTo(100, 55));
  rig.take();
  check(rig.run1(releaseButton()) ==
            "pointer_up node=1 button=primary at=(100,55)\ncapture_ended node=1\n",
        "release over nothing with capture: the up still ends on the captured node, no click");
  // Release over another node (not outside everything) as well, then a click with capture.
  check(rig.state.captured == no_node && rig.state.pressed == no_node, "capture released");
  rig.send(moveTo(10, 10));
  rig.send(pressButton());
  rig.take();
  check(rig.run1(releaseButton()) ==
            "pointer_up node=1 button=primary at=(10,10)\n"
            "click node=1 button=primary at=(10,10)\ncapture_ended node=1\n",
        "a click with capture ends with capture_ended");
}

void testButtons() {
  Rig rig = makeRig();
  rig.send(moveTo(10, 10));
  rig.take();
  check(rig.run1(pressButton(secondary_button)) ==
            "pointer_down node=1 button=secondary at=(10,10)\n",
        "secondary press");
  check(rig.run1(pressButton(primary_button)).empty(),
        "a second button while one is down is ignored");
  check(rig.run1(releaseButton(primary_button)).empty(),
        "and its release is ignored: the active press is the secondary one");
  check(rig.state.pressed == 1, "the secondary press is still active");
  check(rig.run1(releaseButton(secondary_button)) ==
            "pointer_up node=1 button=secondary at=(10,10)\n"
            "click node=1 button=secondary at=(10,10)\n",
        "secondary release: a click of the secondary button");
  check(rig.run1(pressButton(otherButton(5))) == "pointer_down node=1 button=other5 at=(10,10)\n",
        "another button with an index");
  check(rig.run1(releaseButton(otherButton(6))).empty(), "another index is another button");
  check(rig.run1(releaseButton(otherButton(5))) ==
            "pointer_up node=1 button=other5 at=(10,10)\nclick node=1 button=other5 at=(10,10)\n",
        "the same index ends it");
  // The modifiers of the input reach the event.
  rig.send(pressButton(primary_button, shift_mods));
  rig.take();
  rig.send(releaseButton(primary_button, shift_mods));
  check(rig.events.size() == 2 && rig.events[0].modifiers.shift && rig.events[1].modifiers.shift,
        "the release carries its modifiers");
}

void testCancel() {
  for (const bool capture : {false, true}) {
    Rig rig = makeRig(
        InteractionOptions{capture ? CapturePolicy::automatic_while_pressed : CapturePolicy::none,
                           FocusOnPress::never, TabWrap::wrap, 40.0F, 4.0F});
    rig.send(moveTo(10, 10));
    rig.send(pressButton());
    rig.take();
    const std::string expected_leave =
        std::string("hover_leave node=1\ncancelled node=1 button=primary reason=pointer_left\n") +
        (capture ? "capture_ended node=1\n" : "");
    check(rig.run1(PointerLeft{}) == expected_leave,
          capture ? "leave cancels (with capture)" : "leave cancels");
    check(rig.state.pressed == no_node && rig.state.captured == no_node, "nothing pressed");
    check(rig.run1(releaseButton()).empty(), "the release after a cancel is ignored");

    rig.send(moveTo(10, 10));
    rig.send(pressButton());
    rig.take();
    const std::string expected_focus =
        std::string("cancelled node=1 button=primary reason=window_focus_lost\n") +
        (capture ? "capture_ended node=1\n" : "");
    check(rig.run1(WindowFocusChanged{false}) == expected_focus, "window focus lost cancels");
    check(rig.run1(WindowFocusChanged{true}).empty(), "gaining it again changes nothing");
    check(rig.state.hovered == 1, "the hover stays");
  }
}

void testIgnored() {
  Rig rig = makeRig();
  rig.send(moveTo(150, 10));
  rig.take();
  check(rig.run1(pressButton()).empty(), "a press on a disabled node: nothing");
  check(rig.state.pressed == no_node, "nothing pressed");
  rig.send(moveTo(10, 70));
  check(rig.run1(pressButton()).empty(), "a press on a blocker: nothing");
  rig.send(moveTo(100, 55));
  check(rig.run1(pressButton()).empty(), "a press on nothing: nothing");
  check(rig.run1(releaseButton()).empty(), "a release without a press: nothing");
}

void testRelayoutHover() {
  // A press syncs the hover to the CURRENT layout first: the node moved under a still pointer.
  Rig rig = makeRig();
  rig.send(moveTo(10, 10));
  rig.take();
  rig.nodes[1] = box(0, 100, 0, 50, 50);
  rig.nodes[2] = box(0, 0, 0, 50, 50);
  rig.layoutNodes(200, 100);
  rig.flags = {inert_node, pointer_node, pointer_node, inert_node, inert_node};
  check(rig.run1(pressButton()) == "hover_leave node=1\nhover_enter node=2\n"
                                   "pointer_down node=2 button=primary at=(10,10)\n",
        "the press goes to what is under the pointer now");
}

void testErrors() {
  Rig rig = makeRig();
  rig.send(moveTo(10, 10));
  rig.send(pressButton());
  rig.events.push_back(InteractionEvent{}); // something already in the log
  const InteractionState before = rig.state;
  const std::size_t log_before = rig.events.size();
  const auto fails = [&](const terreate::Result<void> &result, UiError code, const char *what) {
    check(hasError(result, code), std::string(what) + ": the expected error");
    check(sameState(rig.state, before), std::string(what) + ": the state is untouched");
    check(rig.events.size() == log_before, std::string(what) + ": nothing was appended");
  };
  const float nan = std::numeric_limits<float>::quiet_NaN();
  fails(processEvent(rig.state, rig.view(), rig.opts, moveTo(nan, 1), rig.events),
        UiError::non_finite_point, "NaN pointer");
  fails(processEvent(rig.state, rig.view(), rig.opts,
                     pressButton(Button{PointerButton::primary, 3}), rig.events),
        UiError::invalid_event, "an index on a primary button");
  fails(processEvent(rig.state, rig.view(), rig.opts,
                     releaseButton(Button{rawEnum<PointerButton>(0), 0}), rig.events),
        UiError::invalid_event, "button kind 0");
  fails(processEvent(rig.state, rig.view(), rig.opts,
                     KeyEvent{rawEnum<UiKey>(9), KeyAction::press, no_mods, 1, 1, 0}, rig.events),
        UiError::invalid_event, "an unnamed key");
  fails(processEvent(rig.state, rig.view(), rig.opts,
                     KeyEvent{UiKey::other, rawEnum<KeyAction>(0), no_mods, 1, 1, 0}, rig.events),
        UiError::invalid_event, "key action 0");
  fails(processEvent(rig.state, rig.view(), rig.opts, TextInput{U'\xD800'}, rig.events),
        UiError::invalid_event, "a surrogate");
  fails(processEvent(rig.state, rig.view(), rig.opts, TextInput{static_cast<char32_t>(0x110000)},
                     rig.events),
        UiError::invalid_event, "a code point above Unicode");
  InteractionOptions zero{};
  fails(processEvent(rig.state, rig.view(), zero, moveTo(1, 1), rig.events), UiError::invalid_event,
        "options all 0");
  InteractionOptions bad = plain_options;
  bad.tab_wrap = rawEnum<TabWrap>(7);
  fails(processEvent(rig.state, rig.view(), bad, moveTo(1, 1), rig.events), UiError::invalid_event,
        "an unnamed wrap policy");
  std::vector<NodeInteraction> shorter(rig.flags.begin(), rig.flags.end() - 1);
  fails(processEvent(rig.state, InteractionView{rig.nodes, rig.results, shorter}, rig.opts,
                     moveTo(1, 1), rig.events),
        UiError::interaction_size_mismatch, "short flags");
  std::vector<NodeLayout> fewer(rig.results.begin(), rig.results.end() - 1);
  fails(processEvent(rig.state, InteractionView{rig.nodes, fewer, rig.flags}, rig.opts,
                     moveTo(1, 1), rig.events),
        UiError::interaction_size_mismatch, "short layout");
  fails(processEvent(rig.state, InteractionView{{}, {}, {}}, rig.opts, moveTo(1, 1), rig.events),
        UiError::empty_tree, "no nodes");
  std::vector<Node> bad_tree = rig.nodes;
  bad_tree[2].parent = 4;
  fails(processEvent(rig.state, InteractionView{bad_tree, rig.results, rig.flags}, rig.opts,
                     moveTo(1, 1), rig.events),
        UiError::invalid_parent, "a parent after its child");
  // States that name nodes beyond the array, or are inconsistent.
  InteractionState stale = rig.state;
  stale.focused = 99;
  const InteractionState keep = rig.state;
  const auto stale_result = processEvent(stale, rig.view(), rig.opts, moveTo(1, 1), rig.events);
  check(hasError(stale_result, UiError::node_out_of_range), "a focused index beyond the array");
  check(rig.events.size() == log_before, "nothing appended for a stale state");
  InteractionState broken = keep;
  broken.captured = 2;
  check(hasError(processEvent(broken, rig.view(), rig.opts, moveTo(1, 1), rig.events),
                 UiError::invalid_state),
        "a captured node that is not the pressed one");
  broken = keep;
  broken.pressed_button = Button{rawEnum<PointerButton>(0), 0};
  check(hasError(processEvent(broken, rig.view(), rig.opts, moveTo(1, 1), rig.events),
                 UiError::invalid_state),
        "an invalid pressed button");
  broken = InteractionState{};
  broken.pressed = 1;
  check(hasError(processEvent(broken, rig.view(), rig.opts, moveTo(1, 1), rig.events),
                 UiError::invalid_state),
        "a press with an unknown pointer");
  check(rig.events.size() == log_before, "no event for any invalid state");
}

// The golden: a fixed script over the rig with capture and focus on, hashed field by field.
std::uint64_t hashEvents(const std::vector<InteractionEvent> &events) {
  std::uint64_t hash = fnv_offset;
  for (const InteractionEvent &e : events) {
    const std::uint32_t words[] = {static_cast<std::uint32_t>(e.kind),
                                   e.node,
                                   static_cast<std::uint32_t>(e.button.kind),
                                   e.button.index,
                                   static_cast<std::uint32_t>(e.focus_reason),
                                   static_cast<std::uint32_t>(e.cancel_reason),
                                   static_cast<std::uint32_t>(e.key_action),
                                   static_cast<std::uint32_t>(e.key_code),
                                   static_cast<std::uint32_t>(e.scancode),
                                   static_cast<std::uint32_t>(e.raw_modifiers),
                                   static_cast<std::uint32_t>(e.code_point),
                                   (e.modifiers.shift ? 1U : 0U) | (e.modifiers.control ? 2U : 0U)};
    for (const std::uint32_t word : words) {
      for (unsigned shift = 0; shift < 32; shift += 8) {
        const auto byte = static_cast<unsigned char>((word >> shift) & 0xFFU);
        hashBytes(hash, &byte, 1);
      }
    }
    hashFloat(hash, e.position.x);
    hashFloat(hash, e.position.y);
  }
  return hash;
}

std::uint64_t runScript() {
  Rig rig = makeRig(InteractionOptions{CapturePolicy::automatic_while_pressed,
                                       FocusOnPress::primary_press, TabWrap::wrap, 40.0F, 4.0F});
  rig.flags[1] = focusable_node;
  rig.flags[2] = focusable_node;
  const InputEvent script[] = {PointerEntered{},
                               moveTo(10, 10),
                               moveTo(12.5F, 14.25F),
                               pressButton(),
                               moveTo(70, 10),
                               releaseButton(),
                               tabKey(),
                               tabKey(),
                               tabKey(true),
                               otherKey(65),
                               TextInput{U'a'},
                               moveTo(150, 10),
                               pressButton(),
                               releaseButton(),
                               moveTo(10, 70),
                               pressButton(secondary_button),
                               PointerLeft{},
                               moveTo(70, 20),
                               pressButton(),
                               WindowFocusChanged{false},
                               releaseButton(),
                               tabKey(),
                               tabKey(),
                               tabKey(false, KeyAction::release),
                               moveTo(100, 55),
                               pressButton(),
                               releaseButton(),
                               otherKey(66, KeyAction::repeat)};
  for (const InputEvent &event : script) {
    rig.send(event);
  }
  return hashEvents(rig.events);
}

void testDeterminism() {
  const std::uint64_t first = runScript();
  check(first == runScript(), "the same script gives the same events");
  check(first == 0xc30a5edb2e2fb9dfULL,
        "golden hash of the scripted sequence (printed on mismatch)");
  if (first != 0xc30a5edb2e2fb9dfULL) {
    std::fprintf(stderr, "  golden: 0x%016llxULL\n", static_cast<unsigned long long>(first));
  }
}

} // namespace

int main() {
  test_name = "ui.pointer";
  testHover();
  testClickNoCapture();
  testCapture();
  testButtons();
  testCancel();
  testIgnored();
  testRelayoutHover();
  testErrors();
  testDeterminism();
  return finish("pointer");
}
