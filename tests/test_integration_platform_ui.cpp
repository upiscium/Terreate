// #300 part 1b: the Platform-Ui Integration. Hand-built Platform events (plain structs: no window,
// no GLFW call, no display) are converted to Ui input events: the conversion table, the
// window-to-physical coordinate conversion at content scale 1.0, 1.5 and 2.0 and on non-uniform
// and Windows-like metrics, resize tracking, keys (Tab, others, unknown), buttons, every error,
// and an end-to-end run through the Ui layout and interaction.
#include <terreate/integration/platform_ui/convert.hpp>
#include <terreate/integration/platform_ui/platform_ui_error.hpp>
#include <terreate/platform/events.hpp>
#include <terreate/ui/interaction.hpp>
#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>

#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Platform-Ui Integration headers must not pull in Vulkan or GLFW"
#endif

namespace {
namespace pu = terreate::integration::platform_ui;
namespace plat = terreate::platform;
namespace ui = terreate::ui;

int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "integration.platform_ui: assertion=FAIL: %s\n", message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, pu::PlatformUiError code) {
  return !result && result.error().code() == pu::make_error_code(code);
}

/// The one Ui event the Platform event converts to, or nullopt (also when it fails).
std::optional<ui::InputEvent> convert(const pu::SurfaceMetrics &metrics,
                                      const plat::WindowEventData &event) {
  const auto result = pu::toUiInput(metrics, event);
  if (!check(result.has_value(), "the conversion succeeds")) {
    return std::nullopt;
  }
  return *result;
}

template <typename T> const T *as(const std::optional<ui::InputEvent> &event) {
  return event ? std::get_if<T>(&*event) : nullptr;
}

constexpr pu::SurfaceMetrics unit{800, 600, 800, 600};

void testCoordinates() {
  // Content scale 1.0, 1.5 and 2.0 with the window in screen coordinates and the framebuffer in
  // pixels: the macOS / Wayland case, where the framebuffer is `scale` times the window.
  struct Case {
    const char *name;
    pu::SurfaceMetrics metrics;
    double x, y;
    float want_x, want_y;
  };
  const Case cases[] = {
      {"scale 1.0", {800, 600, 800, 600}, 100.0, 50.0, 100.0F, 50.0F},
      {"scale 1.5", {800, 600, 1200, 900}, 100.0, 50.0, 150.0F, 75.0F},
      {"scale 2.0", {800, 600, 1600, 1200}, 100.0, 50.0, 200.0F, 100.0F},
      {"scale 2.0, fractional", {800, 600, 1600, 1200}, 100.25, 50.5, 200.5F, 101.0F},
      {"scale 1.5, origin", {800, 600, 1200, 900}, 0.0, 0.0, 0.0F, 0.0F},
      {"scale 1.5, far corner", {800, 600, 1200, 900}, 800.0, 600.0, 1200.0F, 900.0F},
      // The pointer can be outside the window while a button is held.
      {"scale 2.0, negative", {800, 600, 1600, 1200}, -3.5, -1.0, -7.0F, -2.0F},
      // Non-uniform axes: the ratio is per axis.
      {"non-uniform", {400, 300, 1200, 600}, 40.0, 30.0, 120.0F, 60.0F},
      // Windows / X11 at a 1.5 content scale: screen coordinates are already pixels, so the
      // framebuffer equals the window and the content scale must NOT be applied to the cursor.
      {"windows-like 1.5 (framebuffer == window)",
       {1200, 900, 1200, 900},
       150.0,
       75.0,
       150.0F,
       75.0F},
  };
  for (const Case &c : cases) {
    const auto point = pu::toPhysical(c.metrics, c.x, c.y);
    if (check(point.has_value(), std::string(c.name) + ": converts")) {
      check(point->x == c.want_x && point->y == c.want_y, std::string(c.name) + ": got (" +
                                                              std::to_string(point->x) + "," +
                                                              std::to_string(point->y) + ")");
    }
    const auto event = convert(c.metrics, plat::CursorMoved{c.x, c.y});
    const auto *moved = as<ui::PointerMoved>(event);
    check(moved != nullptr && moved->position.x == c.want_x && moved->position.y == c.want_y,
          std::string(c.name) + ": the event carries the converted position");
  }
  // The same pixel is reached from the window coordinate and from the framebuffer pixel.
  const pu::SurfaceMetrics retina{800, 600, 1600, 1200};
  const auto centre = pu::toPhysical(retina, 400.5, 300.5);
  check(centre && centre->x == 801.0F && centre->y == 601.0F, "pixel corners map to corners");
}

void testMetrics() {
  pu::SurfaceMetrics metrics = unit;
  check(!pu::updateMetrics(metrics, plat::CursorMoved{1.0, 1.0}), "a cursor move changes nothing");
  check(!pu::updateMetrics(metrics, plat::ContentScaleChanged{2.0F, 2.0F}),
        "the content scale is not a coordinate factor and changes nothing");
  check(pu::updateMetrics(metrics, plat::FramebufferResized{1600, 1200}), "framebuffer resized");
  check(metrics.framebuffer_width == 1600 && metrics.framebuffer_height == 1200 &&
            metrics.window_width == 800,
        "only the framebuffer changed");
  check(!pu::updateMetrics(metrics, plat::FramebufferResized{1600, 1200}), "the same size again");
  check(pu::updateMetrics(metrics, plat::WindowResized{400, 300}), "window resized");
  const auto point = pu::toPhysical(metrics, 100.0, 100.0);
  check(point && point->x == 400.0F && point->y == 400.0F, "the new ratio applies at once");
  check(pu::validate(metrics).has_value(), "valid metrics");
  check(
      hasError(pu::validate(pu::SurfaceMetrics{0, 1, 1, 1}), pu::PlatformUiError::invalid_metrics),
      "zero window width");
  check(
      hasError(pu::validate(pu::SurfaceMetrics{1, 0, 1, 1}), pu::PlatformUiError::invalid_metrics),
      "zero window height");
  check(
      hasError(pu::validate(pu::SurfaceMetrics{1, 1, 0, 1}), pu::PlatformUiError::invalid_metrics),
      "zero framebuffer width");
  check(
      hasError(pu::validate(pu::SurfaceMetrics{1, 1, 1, 0}), pu::PlatformUiError::invalid_metrics),
      "zero framebuffer height");
  check(hasError(pu::toUiInput(pu::SurfaceMetrics{0, 0, 0, 0}, plat::CursorMoved{1.0, 1.0}),
                 pu::PlatformUiError::invalid_metrics),
        "a cursor move with zero metrics");
  // Events that need no metrics do not fail on them.
  check(pu::toUiInput(pu::SurfaceMetrics{0, 0, 0, 0}, plat::FocusChanged{true}).has_value(),
        "a focus change needs no metrics");
}

void testPointerAndFocus() {
  const auto entered = convert(unit, plat::CursorEntered{true});
  check(as<ui::PointerEntered>(entered) != nullptr, "cursor entered");
  const auto left = convert(unit, plat::CursorEntered{false});
  check(as<ui::PointerLeft>(left) != nullptr, "cursor left");
  const auto gained = convert(unit, plat::FocusChanged{true});
  check(as<ui::WindowFocusChanged>(gained) && as<ui::WindowFocusChanged>(gained)->focused,
        "focus gained");
  const auto lost = convert(unit, plat::FocusChanged{false});
  check(as<ui::WindowFocusChanged>(lost) && !as<ui::WindowFocusChanged>(lost)->focused,
        "focus lost");
  const auto text = convert(unit, plat::CharacterInput{U'\x1F600'});
  check(as<ui::TextInput>(text) && as<ui::TextInput>(text)->code_point == U'\x1F600',
        "a code point is carried unchanged");
}

void testButtons() {
  struct Case {
    std::int32_t raw;
    ui::Button want;
  };
  const Case cases[] = {{0, ui::primary_button},    {1, ui::secondary_button},
                        {2, ui::tertiary_button},   {3, ui::otherButton(3)},
                        {4, ui::otherButton(4)},    {7, ui::otherButton(7)},
                        {255, ui::otherButton(255)}};
  for (const Case &c : cases) {
    const auto press = convert(unit, plat::MouseButtonInput{c.raw, plat::InputAction::press, 0});
    const auto *down = as<ui::ButtonPressed>(press);
    check(down != nullptr && down->button == c.want, "button " + std::to_string(c.raw) + " press");
    const auto release =
        convert(unit, plat::MouseButtonInput{c.raw, plat::InputAction::release, 0});
    const auto *up = as<ui::ButtonReleased>(release);
    check(up != nullptr && up->button == c.want, "button " + std::to_string(c.raw) + " release");
  }
  // Modifier bits become Ui modifiers.
  const auto mods = convert(unit, plat::MouseButtonInput{0, plat::InputAction::press,
                                                         pu::glfw_mod_shift | pu::glfw_mod_alt});
  const auto *down = as<ui::ButtonPressed>(mods);
  check(down && down->modifiers == ui::Modifiers{true, false, true, false}, "shift and alt");
  const auto all = convert(unit, plat::MouseButtonInput{0, plat::InputAction::press, 0xFF});
  check(as<ui::ButtonPressed>(all) &&
            as<ui::ButtonPressed>(all)->modifiers == ui::Modifiers{true, true, true, true},
        "all four named modifier bits, the others ignored");
  // Errors.
  const auto bad_action = [](std::uint8_t value) {
    return std::bit_cast<plat::InputAction>(value);
  };
  check(hasError(pu::toUiInput(unit, plat::MouseButtonInput{-1, plat::InputAction::press, 0}),
                 pu::PlatformUiError::invalid_button),
        "button -1");
  check(hasError(pu::toUiInput(unit, plat::MouseButtonInput{256, plat::InputAction::press, 0}),
                 pu::PlatformUiError::invalid_button),
        "button 256");
  check(hasError(pu::toUiInput(unit, plat::MouseButtonInput{0, plat::InputAction::repeat, 0}),
                 pu::PlatformUiError::invalid_action),
        "a button does not repeat");
  check(hasError(pu::toUiInput(unit, plat::MouseButtonInput{0, bad_action(9), 0}),
                 pu::PlatformUiError::invalid_action),
        "an unknown button action");
}

void testKeys() {
  const auto tab = convert(unit, plat::KeyInput{pu::glfw_key_tab, 15, plat::InputAction::press, 0});
  const auto *key = as<ui::KeyEvent>(tab);
  check(key && key->key == ui::UiKey::tab && key->action == ui::KeyAction::press &&
            key->modifiers == ui::Modifiers{false, false, false, false} && key->key_code == 258 &&
            key->scancode == 15 && key->raw_modifiers == 0,
        "Tab");
  const auto shift_tab = convert(
      unit, plat::KeyInput{pu::glfw_key_tab, 15, plat::InputAction::repeat, pu::glfw_mod_shift});
  key = as<ui::KeyEvent>(shift_tab);
  check(key && key->key == ui::UiKey::tab && key->action == ui::KeyAction::repeat &&
            key->modifiers.shift,
        "Shift+Tab, repeated");
  const auto release =
      convert(unit, plat::KeyInput{pu::glfw_key_tab, 15, plat::InputAction::release, 0});
  check(as<ui::KeyEvent>(release) && as<ui::KeyEvent>(release)->action == ui::KeyAction::release,
        "Tab release");
  // Any other key is `other`, and its raw values (also caps lock and num lock bits) are kept.
  const auto letter = convert(unit, plat::KeyInput{65, 30, plat::InputAction::press, 0x32});
  key = as<ui::KeyEvent>(letter);
  check(key && key->key == ui::UiKey::other && key->key_code == 65 && key->scancode == 30 &&
            key->raw_modifiers == 0x32 &&
            key->modifiers == ui::Modifiers{false, true, false, false},
        "a letter key: opaque raw values, control bit mapped");
  // An unknown key (GLFW_KEY_UNKNOWN is -1) and an unnamed large value are forwarded, not errors.
  const auto unknown = convert(unit, plat::KeyInput{-1, 99, plat::InputAction::press, 0});
  key = as<ui::KeyEvent>(unknown);
  check(key && key->key == ui::UiKey::other && key->key_code == -1 && key->scancode == 99,
        "an unknown key is forwarded as `other`");
  const auto odd = convert(unit, plat::KeyInput{0x7FFFFFFF, -5, plat::InputAction::press, -1});
  key = as<ui::KeyEvent>(odd);
  check(key && key->key == ui::UiKey::other && key->key_code == 0x7FFFFFFF && key->scancode == -5 &&
            key->raw_modifiers == -1,
        "extreme raw values pass through unchanged");
  const auto bad_action = std::bit_cast<plat::InputAction>(static_cast<std::uint8_t>(3));
  check(hasError(pu::toUiInput(unit, plat::KeyInput{65, 30, bad_action, 0}),
                 pu::PlatformUiError::invalid_action),
        "an unknown key action");
}

void testCursorErrorsAndIgnored() {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  check(hasError(pu::toUiInput(unit, plat::CursorMoved{nan, 1.0}),
                 pu::PlatformUiError::invalid_cursor),
        "NaN x");
  check(hasError(pu::toUiInput(unit, plat::CursorMoved{1.0, -inf}),
                 pu::PlatformUiError::invalid_cursor),
        "infinite y");
  check(hasError(pu::toUiInput(unit, plat::CursorMoved{1e300, 1.0}),
                 pu::PlatformUiError::invalid_cursor),
        "a position that overflows a float");
  const plat::WindowEventData ignored[] = {
      plat::CloseRequested{},          plat::WindowResized{1, 1},    plat::FramebufferResized{1, 1},
      plat::ContentScaleChanged{2, 2}, plat::IconifiedChanged{true}, plat::MaximizedChanged{true},
      plat::WindowMoved{1, 2},         plat::RefreshRequested{}};
  for (const plat::WindowEventData &event : ignored) {
    const auto result = pu::toUiInput(unit, event);
    check(result.has_value() && !result->has_value(), "an event with no Ui meaning gives nothing");
  }
}

/// The conversion table of `Scrolled` (#300 part 2): lines, unscaled, y negated (GLFW positive y
/// is scroll UP, Ui positive y moves the view DOWN), x kept, zero stays +0; the window /
/// framebuffer ratio does not matter (no coordinate); non-finite offsets are `invalid_scroll`.
void testScrolled() {
  struct Row {
    double x;
    double y;
    float expect_x;
    float expect_y;
  };
  constexpr Row rows[] = {{0.0, 1.0, 0.0F, -1.0F},   {0.0, -1.0, 0.0F, 1.0F},
                          {1.0, 0.0, 1.0F, 0.0F},    {-2.0, 3.0, -2.0F, -3.0F},
                          {0.5, -0.25, 0.5F, 0.25F}, {0.0, 0.0, 0.0F, 0.0F},
                          {-0.0, -0.0, 0.0F, 0.0F},  {1e-3, 120.0, 1e-3F, -120.0F}};
  const pu::SurfaceMetrics ratios[] = {
      {800, 600, 800, 600}, {400, 300, 600, 450}, {400, 300, 800, 600}, {800, 600, 1200, 600}};
  for (const pu::SurfaceMetrics &metrics : ratios) {
    for (const Row &row : rows) {
      const auto event = convert(metrics, plat::Scrolled{row.x, row.y});
      const auto *scrolled = as<ui::Scrolled>(event);
      if (!check(scrolled != nullptr, "a Scrolled converts")) {
        continue;
      }
      check(scrolled->unit == ui::ScrollUnit::lines, "the unit is lines");
      check(scrolled->delta.x == row.expect_x && scrolled->delta.y == row.expect_y,
            "delta (" + std::to_string(row.expect_x) + ", " + std::to_string(row.expect_y) +
                ") for platform (" + std::to_string(row.x) + ", " + std::to_string(row.y) + ")");
      check((row.expect_x != 0.0F || !std::signbit(scrolled->delta.x)) &&
                (row.expect_y != 0.0F || !std::signbit(scrolled->delta.y)),
            "a zero stays +0");
      check(ui::validate(ui::InputEvent{*scrolled}).has_value(),
            "the converted event validates in Ui");
    }
  }
  // Metrics are not even needed (a zero metrics value does not matter for a scroll).
  check(convert(pu::SurfaceMetrics{0, 0, 0, 0}, plat::Scrolled{0.0, 1.0}).has_value(),
        "a scroll converts without valid metrics");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  check(
      hasError(pu::toUiInput(unit, plat::Scrolled{nan, 1.0}), pu::PlatformUiError::invalid_scroll),
      "NaN x");
  check(
      hasError(pu::toUiInput(unit, plat::Scrolled{1.0, inf}), pu::PlatformUiError::invalid_scroll),
      "infinite y");
  check(hasError(pu::toUiInput(unit, plat::Scrolled{1e300, 1.0}),
                 pu::PlatformUiError::invalid_scroll),
        "an offset that overflows a float");
}

void testEndToEnd() {
  // A 2x display: 400 x 300 screen coordinates, 800 x 600 pixels. One button, 50 x 20 logical
  // units, at logical (100, 50) = pixel (200, 100), 100 x 40 pixels (content scale 2), hit from
  // window coordinates (110, 60), where the pixel centre is (220, 120).
  pu::SurfaceMetrics metrics{400, 300, 800, 600};
  std::vector<ui::Node> nodes = {
      ui::makeAnchored(ui::no_parent, ui::HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0}),
      ui::makeAbsolute(0, ui::HorizontalMode::physical, {100, 50}, {50, 20})};
  const auto laid = ui::layout(
      nodes, ui::LayoutOptions{{800.0F, 600.0F}, ui::Direction::ltr, 2.0F, ui::SnapPolicy::none},
      {});
  if (!check(laid.has_value(), "the layout succeeds")) {
    return;
  }
  const std::vector<ui::NodeInteraction> flags = {ui::inert_node, ui::focusable_node};
  const ui::InteractionView view{nodes, *laid, flags};
  const ui::InteractionOptions options{ui::CapturePolicy::automatic_while_pressed,
                                       ui::FocusOnPress::primary_press, ui::TabWrap::wrap, 40.0F,
                                       4.0F};
  ui::InteractionState state;
  std::vector<ui::InteractionEvent> events;
  const plat::WindowEventData script[] = {
      plat::CursorEntered{true},
      plat::CursorMoved{50.0, 50.0},  // pixel (100, 100): outside the button
      plat::CursorMoved{110.0, 60.0}, // pixel (220, 120): inside
      plat::MouseButtonInput{0, plat::InputAction::press, 0},
      plat::MouseButtonInput{0, plat::InputAction::release, 0},
      plat::CharacterInput{U'x'},
      plat::KeyInput{66, 48, plat::InputAction::press, 0},
      plat::CursorEntered{false},
  };
  for (const plat::WindowEventData &raw : script) {
    const auto converted = pu::toUiInput(metrics, raw);
    if (!check(converted.has_value(), "convert")) {
      return;
    }
    if (!converted->has_value()) {
      continue;
    }
    const auto processed = ui::processEvent(state, view, options, **converted, events);
    check(processed.has_value(), "process");
  }
  check(ui::dump(events) == "hover_enter node=1\n"
                            "pointer_down node=1 button=primary at=(220,120)\n"
                            "capture_began node=1\n"
                            "focus_gained node=1 reason=pointer\n"
                            "pointer_up node=1 button=primary at=(220,120)\n"
                            "click node=1 button=primary at=(220,120)\n"
                            "capture_ended node=1\n"
                            "text_forwarded node=1 cp=120\n"
                            "key_forwarded node=1 action=press key=66 scancode=48 mods=0\n"
                            "hover_leave node=1\n",
        "the converted script produces the expected interaction log");
  if (failures != 0) {
    std::fprintf(stderr, "--- got ---\n%s", ui::dump(events).c_str());
  }
}

/// A scrollable list fed with Platform wheel events: GLFW y -1 (the wheel toward the user) scrolls
/// down by `lines_to_pixels`, y +2 (away) scrolls up, clamped at the start; the pointer is
/// converted through the 2x window metrics, the wheel is not.
void testScrolledEndToEnd() {
  pu::SurfaceMetrics metrics{400, 300, 800, 600};
  std::vector<ui::Node> nodes;
  nodes.push_back(ui::makeAnchored(ui::no_parent, ui::HorizontalMode::physical, {{0, 0}, {1, 1}},
                                   {0, 0, 0, 0}));
  nodes.push_back(
      ui::makeScrollContainer(ui::makeAbsolute(0, ui::HorizontalMode::physical, {0, 0}, {200, 100}),
                              ui::ScrollAxes::vertical));
  for (int row = 0; row < 10; ++row) {
    nodes.push_back(ui::makeAbsolute(1, ui::HorizontalMode::physical,
                                     {0, static_cast<float>(30 * row)}, {200, 30}));
  }
  std::vector<ui::ScrollOffset> offsets(nodes.size(), ui::ScrollOffset{0, 0});
  const ui::LayoutOptions layout_options{
      {800.0F, 600.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::edges};
  std::vector<ui::NodeInteraction> flags(nodes.size(), ui::inert_node);
  const ui::InteractionOptions options{ui::CapturePolicy::none, ui::FocusOnPress::never,
                                       ui::TabWrap::wrap, 40.0F, 4.0F};
  ui::InteractionState state;
  std::vector<ui::InteractionEvent> events;
  const plat::WindowEventData script[] = {
      plat::CursorMoved{50.0, 25.0}, // pixel (100, 50): inside the list
      plat::Scrolled{0.0, -1.0},     // one line down: +40
      plat::Scrolled{0.0, -1.0},     // +40
      plat::Scrolled{0.0, 5.0},      // up five lines: clamped at 0 (delta -80)
      plat::Scrolled{0.0, 1.0},      // up at the start: nothing
  };
  for (const plat::WindowEventData &raw : script) {
    const auto converted = pu::toUiInput(metrics, raw);
    if (!converted.has_value() || !converted->has_value()) {
      check(false, "convert");
      return;
    }
    const auto laid = ui::layout(nodes, layout_options, offsets, {});
    if (!check(laid.has_value(), "the layout succeeds")) {
      return;
    }
    const ui::InteractionView view{nodes, *laid, flags, offsets};
    const std::size_t before = events.size();
    check(ui::processEvent(state, view, options, **converted, events).has_value(), "process");
    for (std::size_t i = before; i < events.size(); ++i) {
      if (events[i].kind == ui::InteractionEventKind::scroll_changed) {
        offsets[events[i].node] =
            ui::ScrollOffset{events[i].scroll_offset.x, events[i].scroll_offset.y};
      }
    }
  }
  check(ui::dump(events) == "scroll_changed node=1 offset=(0,40) delta=(0,40)\n"
                            "scroll_changed node=1 offset=(0,80) delta=(0,40)\n"
                            "scroll_changed node=1 offset=(0,0) delta=(0,-80)\n",
        "the wheel scrolls down twice, then up to the start, then nothing");
}

} // namespace

int main() {
  testCoordinates();
  testMetrics();
  testPointerAndFocus();
  testButtons();
  testKeys();
  testCursorErrorsAndIgnored();
  testScrolled();
  testEndToEnd();
  testScrolledEndToEnd();
  const std::error_code code = pu::make_error_code(pu::PlatformUiError::invalid_button);
  check(std::string(code.category().name()) == "terreate.integration.platform_ui",
        "the error category name");
  if (failures != 0) {
    std::fprintf(stderr, "integration.platform_ui: assertion=FAIL: %d check(s) failed\n", failures);
    return 1;
  }
  std::puts("integration.platform_ui: platform_ui=PASS");
  return 0;
}
