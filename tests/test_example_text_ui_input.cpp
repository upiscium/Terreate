// #618: the CPU half of the live input of `examples/text --ui` (text_ui_input.hpp). Hand-made
// Platform events go through the Platform-Ui Integration and Ui's interaction, and the output
// lines are checked. No window, no device, no font file. The window here is 640 x 480 screen
// coordinates with a 1280 x 960 framebuffer (a scale of 2, as on Wayland), so a cursor position is
// doubled on its way to physical pixels.
#include "text_ui_input.hpp"

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace {
namespace te = text_example;
namespace plat = terreate::platform;

const char *test_name = "example.text_ui_input";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

using Lines = std::vector<std::string>;

bool has(const Lines &lines, const std::string &line) {
  for (const std::string &candidate : lines)
    if (candidate == line)
      return true;
  return false;
}

/// The index of `line` in `lines`, or `lines.size()` when it is missing.
std::size_t where(const Lines &lines, const std::string &line) {
  for (std::size_t i = 0; i < lines.size(); ++i)
    if (lines[i] == line)
      return i;
  return lines.size();
}

void dumpLines(const char *title, const Lines &lines) {
  for (const std::string &line : lines)
    std::printf("%s: info: %s: %s\n", test_name, title, line.c_str());
}

plat::WindowEvent event(plat::WindowEventData data) { return plat::WindowEvent{{}, data}; }
plat::WindowEvent cursor(double x, double y) { return event(plat::CursorMoved{x, y}); }
plat::WindowEvent mouse(plat::InputAction action) {
  return event(plat::MouseButtonInput{0, action, 0});
}
plat::WindowEvent key(std::int32_t code, plat::InputAction action, std::int32_t mods) {
  return event(plat::KeyInput{code, 0, action, mods});
}
plat::WindowEvent character(char32_t code_point) { return event(plat::CharacterInput{code_point}); }

constexpr std::int32_t tab = 258;
constexpr std::int32_t shift = 1;

std::string hoverEnter(std::uint32_t node) {
  return "example.text: ui hover_enter node=" + std::to_string(node);
}

bool rowColor(const te::SceneContent &content, std::size_t row, std::array<std::uint8_t, 4> color) {
  return row < content.rows.size() && content.rows[row].color == color;
}

std::size_t placements(const te::SceneContent &content, std::size_t row) {
  if (row >= content.rows.size())
    return 0;
  const auto &placed = content.rows[row].placed;
  return placed.has_value() ? placed->size() : 0;
}

void testInput() {
  auto made = te::UiInput::create({640, 480, 1280, 960});
  if (!check(made.has_value(), "UiInput::create succeeds"))
    return;
  te::UiInput &input = *made;

  // The startup line is a plain function of the capabilities.
  check(te::textInputLine({true, false, false}) ==
            "example.text: ui text_input committed=yes preedit=no candidate_window_position=no",
        "the text_input line");

  // Button a is node 1: [20, 160] x [20, 60] pixels. The window position (30, 20) is the pixel
  // (60, 40) after the scale of 2: inside it, and (30, 20) read as pixels would also be inside, so
  // the click position shows the scale in its `at=`.
  const std::vector<plat::WindowEvent> click{cursor(30, 20), mouse(plat::InputAction::press),
                                             mouse(plat::InputAction::release)};
  const Lines clicked = input.handle(click);
  dumpLines("click", clicked);
  check(has(clicked, hoverEnter(1)), "the cursor enters button a");
  check(has(clicked, "example.text: ui pointer_down node=1 button=primary at=[60,40]"),
        "press: pointer_down at the doubled position");
  check(has(clicked, "example.text: ui click node=1 button=primary at=[60,40]"), "release: click");
  check(has(clicked, "example.text: ui focus_gained node=1 reason=pointer"),
        "a primary press focuses button a");
  check(where(clicked, hoverEnter(1)) <
            where(clicked, "example.text: ui pointer_down node=1 button=primary at=[60,40]"),
        "hover comes before press");
  check(input.state().focused == 1, "the state says button a has the focus");
  check(input.takeChanged(), "the picture changed");
  check(!input.takeChanged(), "takeChanged clears the flag");
  const auto after_click = input.content();
  if (check(after_click.has_value(), "content succeeds")) {
    check(rowColor(*after_click, 0, {255, 235, 80, 255}), "the focused button is drawn yellow");
    check(rowColor(*after_click, 1, {225, 225, 225, 255}), "the other button is drawn plain");
  }

  // Tab goes to the next button, Shift+Tab back.
  const std::vector<plat::WindowEvent> forward{key(tab, plat::InputAction::press, 0),
                                               key(tab, plat::InputAction::release, 0)};
  const Lines tabbed = input.handle(forward);
  dumpLines("tab", tabbed);
  check(has(tabbed, "example.text: ui focus_lost node=1 reason=next") &&
            has(tabbed, "example.text: ui focus_gained node=2 reason=next"),
        "Tab moves the focus from button a to button b");
  check(input.state().focused == 2, "the state says button b has the focus");
  const std::vector<plat::WindowEvent> backward{key(tab, plat::InputAction::press, shift)};
  const Lines back = input.handle(backward);
  dumpLines("shift_tab", back);
  check(has(back, "example.text: ui focus_lost node=2 reason=previous") &&
            has(back, "example.text: ui focus_gained node=1 reason=previous"),
        "Shift+Tab moves the focus back to button a");
  const auto focus_on_a = input.content();
  if (check(focus_on_a.has_value(), "content succeeds"))
    check(rowColor(*focus_on_a, 0, {255, 235, 80, 255}), "the focus colour follows the focus");

  // The wheel over the container (window (100, 100) = pixel (200, 200)). GLFW's y of -1 (towards
  // the user) scrolls the content up: the view moves down by one line = one item = 40 px.
  const auto before = input.content();
  const std::vector<plat::WindowEvent> down{cursor(100, 100), event(plat::Scrolled{0.0, -1.0})};
  const Lines scrolled = input.handle(down);
  dumpLines("wheel", scrolled);
  check(has(scrolled, "example.text: ui scroll_changed node=4 offset=[0,40] delta=[0,40]"),
        "a wheel notch towards the user scrolls by one item");
  check(has(scrolled, hoverEnter(4)), "the container is hovered");
  check(input.scrollOffset().y == 40.0F, "the offset is stored");
  const auto after = input.content();
  if (check(before.has_value() && after.has_value(), "content succeeds")) {
    // Row 3 is the first visible item: item 0 (one shape) before, item 1 (two shapes) after.
    check(placements(*before, 3) == 1 && placements(*after, 3) == 2,
          "the items move up on the screen");
  }
  const std::vector<plat::WindowEvent> up{event(plat::Scrolled{0.0, 1.0})};
  const Lines unscrolled = input.handle(up);
  dumpLines("wheel_up", unscrolled);
  check(has(unscrolled, "example.text: ui scroll_changed node=4 offset=[0,0] delta=[0,-40]"),
        "the opposite notch scrolls back");
  // Past the end: the content is 396 px (the last item ends there), the viewport 200, so 196 px
  // of travel can be used.
  const std::vector<plat::WindowEvent> far{event(plat::Scrolled{0.0, -30.0})};
  const Lines clamped = input.handle(far);
  check(has(clamped, "example.text: ui scroll_changed node=4 offset=[0,196] delta=[0,196]"),
        "the offset stops at the end of the content");

  // Committed characters: the line of the text first, then what Ui forwards to the focused node.
  const std::vector<plat::WindowEvent> typed{character(0x3042), character(U'a')};
  const Lines text = input.handle(typed);
  dumpLines("text", text);
  check(has(text, "example.text: ui text \"\xE3\x81\x82\""), "a Japanese character as UTF-8");
  check(has(text, "example.text: ui text \"a\""), "a Latin character");
  check(has(text, "example.text: ui text_forwarded node=1 code_point=U+3042"),
        "the focused node is handed the code point");
  check(where(text, "example.text: ui text \"\xE3\x81\x82\"") <
            where(text, "example.text: ui text_forwarded node=1 code_point=U+3042"),
        "the text line comes first");
  const Lines bad = input.handle(std::vector<plat::WindowEvent>{character(0xD800)});
  check(has(bad, "example.text: ui text invalid U+D800"), "a surrogate is reported, not written");

  // Events that are not input give no line.
  const std::vector<plat::WindowEvent> quiet{event(plat::WindowResized{800, 600}),
                                             event(plat::CloseRequested{})};
  check(input.handle(quiet).empty(), "a resize and a close request give no line");
}

void testEmptyAndInvalid() {
  check(!te::UiInput::create({0, 480, 1280, 960}).has_value(), "a zero window width is refused");
  check(te::utf8(U'\U0001F600') == "\xF0\x9F\x98\x80", "a four byte sequence");
  check(te::utf8(0x110000U).empty(), "a value above U+10FFFF has no UTF-8");
}

} // namespace

int main() {
  testInput();
  testEmptyAndInvalid();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: text_ui_input=PASS\n", test_name);
  return 0;
}
