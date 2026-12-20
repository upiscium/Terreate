// Shared helpers of the Ui interaction tests (#300): a rig that owns the node array, the layout,
// the flags and the state, feeds events and reads the event log as text.
#ifndef TERREATE_TESTS_UI_INTERACTION_SUPPORT_HPP
#define TERREATE_TESTS_UI_INTERACTION_SUPPORT_HPP

#include "ui_test_support.hpp"

#include <bit>

#include <terreate/ui/input.hpp>
#include <terreate/ui/interaction.hpp>

namespace ui_test {

inline constexpr Modifiers no_mods{false, false, false, false};
inline constexpr Modifiers shift_mods{true, false, false, false};

inline constexpr InteractionOptions plain_options{CapturePolicy::none, FocusOnPress::never,
                                                  TabWrap::wrap, 40.0F, 4.0F};

inline InputEvent moveTo(float x, float y) { return PointerMoved{{x, y}}; }
inline InputEvent pressButton(Button b = primary_button, Modifiers m = no_mods) {
  return ButtonPressed{b, m};
}
inline InputEvent releaseButton(Button b = primary_button, Modifiers m = no_mods) {
  return ButtonReleased{b, m};
}
inline InputEvent tabKey(bool shift = false, KeyAction action = KeyAction::press) {
  return KeyEvent{UiKey::tab, action, shift ? shift_mods : no_mods, 258, 15, shift ? 1 : 0};
}
inline InputEvent otherKey(std::int32_t key, KeyAction action = KeyAction::press) {
  return KeyEvent{UiKey::other, action, no_mods, key, key + 100, 0};
}

/// An enumeration value that is not (or not necessarily) a named one.
template <typename E> inline E rawEnum(std::uint8_t value) { return std::bit_cast<E>(value); }

inline bool sameState(const InteractionState &a, const InteractionState &b) {
  return a.hovered == b.hovered && a.pressed == b.pressed && a.pressed_button == b.pressed_button &&
         a.captured == b.captured && a.focused == b.focused && a.pointer.x == b.pointer.x &&
         a.pointer.y == b.pointer.y && a.pointer_known == b.pointer_known;
}

/// The node array, its layout, the flags, the state and the event log of one test UI.
struct Rig {
  std::vector<Node> nodes;
  std::vector<NodeLayout> results;
  std::vector<NodeInteraction> flags;
  InteractionState state;
  InteractionOptions opts = plain_options;
  std::vector<InteractionEvent> events;

  /// Lays the nodes out (root `w` x `h` pixels, scale 1) and gives every node `inert_node`.
  void layoutNodes(float w, float h) {
    results = run(nodes, options(w, h));
    flags.assign(nodes.size(), inert_node);
  }
  [[nodiscard]] InteractionView view() const { return InteractionView{nodes, results, flags}; }

  /// Sends one event that must succeed.
  void send(const InputEvent &event) {
    const auto result = processEvent(state, view(), opts, event, events);
    if (!check(result.has_value(), "processEvent succeeds")) {
      std::fprintf(stderr, "  error: %s\n", result.error().detail().c_str());
    }
  }
  /// The events since the last `take`, as text; clears the log.
  std::string take() {
    std::string text = dump(events);
    events.clear();
    return text;
  }
  /// Sends the event and returns the text of what it produced.
  std::string run1(const InputEvent &event) {
    take();
    send(event);
    return take();
  }
};

/// An absolute child node with its own clip flag.
inline Node box(std::uint32_t parent, float x, float y, float w, float h, bool clip = false) {
  Node n = makeAbsolute(parent, HorizontalMode::physical, {x, y}, {w, h});
  n.clip_children = clip;
  return n;
}

} // namespace ui_test

#endif // TERREATE_TESTS_UI_INTERACTION_SUPPORT_HPP
