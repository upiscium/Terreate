// #300: a scripted session over a realistic small UI: the Ui layout (#299: a stack with padding
// and spacing, a clipping list) feeding the interaction state machine with a script of input
// events, and the whole event log asserted. CPU-only: links Ui alone.
#include "ui_interaction_support.hpp"

namespace {
using namespace ui_test;

// A 400 x 300 window. A vertical stack with padding 10 and spacing 10:
//   1 the OK button      [10,110) x [10,40)
//   2 a text field       [10,390) x [50,80)
//   3 a list, clipping   [10,390) x [90,190), with three rows (absolute, 30 high, 40 apart):
//   4 row 0 [10,390) x [90,120)   5 row 1 [130,160)   6 row 2 [170,200), cut to 190 by the list
//   7 a disabled button  [10,110) x [200,230)
struct Ui {
  Rig rig;
  Ui() {
    Node root = stackRoot(StackDirection::top_to_bottom, MainAlign::start, 10.0F,
                          {10.0F, 10.0F, 10.0F, 10.0F});
    Node ok = makeFlow(0, HorizontalMode::physical, {100, 30}, 0.0F, CrossAlign::left);
    Node field = makeFlow(0, HorizontalMode::physical, {0, 30}, 0.0F, CrossAlign::stretch);
    Node list = makeFlow(0, HorizontalMode::physical, {0, 100}, 0.0F, CrossAlign::stretch);
    list.clip_children = true;
    Node off = makeFlow(0, HorizontalMode::physical, {100, 30}, 0.0F, CrossAlign::left);
    rig.nodes = {root,
                 ok,
                 field,
                 list,
                 box(3, 0, 0, 380, 30),
                 box(3, 0, 40, 380, 30),
                 box(3, 0, 80, 380, 30),
                 off};
    rig.layoutNodes(400, 300);
    rig.flags = {
        inert_node,   focusable_node, focusable_node, pointer_node,
        pointer_node, pointer_node,   pointer_node,   NodeInteraction{true, false, true, false}};
    rig.opts = InteractionOptions{CapturePolicy::automatic_while_pressed,
                                  FocusOnPress::primary_press, TabWrap::wrap, 40.0F, 4.0F};
  }
};

void testLayoutIsAsDescribed(const Ui &ui) {
  checkRect("ok", ui.rig.results[1].rect, rect(10, 10, 110, 40));
  checkRect("field", ui.rig.results[2].rect, rect(10, 50, 390, 80));
  checkRect("list", ui.rig.results[3].rect, rect(10, 90, 390, 190));
  checkRect("row 2", ui.rig.results[6].rect, rect(10, 170, 390, 200));
  check(ui.rig.results[6].clip_state == ClipState::clipped, "row 2 is clipped by the list");
  checkRect("disabled", ui.rig.results[7].rect, rect(10, 200, 110, 230));
}

void testSession() {
  Ui ui;
  testLayoutIsAsDescribed(ui);
  Rig &rig = ui.rig;
  const std::vector<InputEvent> script = {
      PointerEntered{},
      moveTo(50, 20),  // onto OK
      pressButton(),   // press OK: focus follows
      releaseButton(), // a click
      tabKey(),        // OK -> field
      TextInput{U'h'},
      TextInput{U'i'},
      otherKey(259),    // backspace, as the platform names it
      moveTo(100, 100), // onto row 0
      pressButton(),    // focus leaves the field (a row is not focusable)
      moveTo(100, 140), // drag onto row 1, captured by row 0
      releaseButton(),  // up on row 0, no click
      moveTo(100, 195), // below the list's clip: row 2 is cut there
      moveTo(100, 180), // inside row 2's visible part
      pressButton(secondary_button),
      releaseButton(secondary_button), // a secondary click on row 2
      moveTo(50, 215),                 // the disabled button
      pressButton(),                   // swallowed
      releaseButton(),
      tabKey(true), // Shift+Tab from none: the last focusable (field)
      tabKey(true), // the OK button
      tabKey(true), // wraps to the field
      PointerLeft{},
  };
  for (const InputEvent &event : script) {
    rig.send(event);
  }
  const std::string expected = "hover_enter node=1\n"
                               "pointer_down node=1 button=primary at=(50,20)\n"
                               "capture_began node=1\n"
                               "focus_gained node=1 reason=pointer\n"
                               "pointer_up node=1 button=primary at=(50,20)\n"
                               "click node=1 button=primary at=(50,20)\n"
                               "capture_ended node=1\n"
                               "focus_lost node=1 reason=next\n"
                               "focus_gained node=2 reason=next\n"
                               "text_forwarded node=2 cp=104\n"
                               "text_forwarded node=2 cp=105\n"
                               "key_forwarded node=2 action=press key=259 scancode=359 mods=0\n"
                               "hover_leave node=1\n"
                               "hover_enter node=4\n"
                               "pointer_down node=4 button=primary at=(100,100)\n"
                               "capture_began node=4\n"
                               "focus_lost node=2 reason=pointer\n"
                               "hover_leave node=4\n"
                               "hover_enter node=5\n"
                               "pointer_moved node=4 button=primary at=(100,140)\n"
                               "pointer_up node=4 button=primary at=(100,140)\n"
                               "capture_ended node=4\n"
                               "hover_leave node=5\n"
                               "hover_enter node=6\n"
                               "pointer_down node=6 button=secondary at=(100,180)\n"
                               "capture_began node=6\n"
                               "pointer_up node=6 button=secondary at=(100,180)\n"
                               "click node=6 button=secondary at=(100,180)\n"
                               "capture_ended node=6\n"
                               "hover_leave node=6\n"
                               "focus_gained node=2 reason=previous\n"
                               "focus_lost node=2 reason=previous\n"
                               "focus_gained node=1 reason=previous\n"
                               "focus_lost node=1 reason=previous\n"
                               "focus_gained node=2 reason=previous\n";
  check(dump(rig.events) == expected, "the event log of the session");
  if (dump(rig.events) != expected) {
    std::fprintf(stderr, "--- got ---\n%s", dump(rig.events).c_str());
  }
}

} // namespace

int main() {
  test_name = "ui.session";
  testSession();
  return finish("session");
}
