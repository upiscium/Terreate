// The interaction state machine of Ui (#300): pointer hover, press, click, capture, keyboard
// focus, Tab navigation, key and text forwarding, revalidation and the event dump.
//
// Every public function works on a COPY of the state and a local event list and commits both
// only when it has finished: a failure (an error or an allocation failure) leaves the state and
// the caller's event list as they were.
#include <terreate/ui/interaction.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <string>
#include <type_traits>
#include <variant>

#include "interaction_internal.hpp"
#include "make_error.hpp"

static_assert(terreate::ui::no_node == terreate::ui::no_parent,
              "the pre-order walk climbs past the root through no_parent");

namespace terreate::ui {
namespace {

using detail::makeError;
using Events = std::vector<InteractionEvent>;
using Kind = InteractionEventKind;

/// The working state of one call.
struct Work {
  const InteractionView &view;
  InteractionState state;
  Events events;
};

auto makeEvent(Kind kind, std::uint32_t node) -> InteractionEvent {
  InteractionEvent event;
  event.kind = kind;
  event.node = node;
  return event;
}

void emitPointer(Work &w, Kind kind, std::uint32_t node, Button button, const Modifiers &mods) {
  InteractionEvent event = makeEvent(kind, node);
  event.button = button;
  event.position = w.state.pointer;
  event.modifiers = mods;
  w.events.push_back(event);
}

void emitCancelled(Work &w, CancelReason reason) {
  InteractionEvent event = makeEvent(Kind::cancelled, w.state.pressed);
  event.button = w.state.pressed_button;
  event.position = w.state.pointer;
  event.cancel_reason = reason;
  w.events.push_back(event);
  if (w.state.captured != no_node) {
    w.events.push_back(makeEvent(Kind::capture_ended, w.state.captured));
  }
  w.state.pressed = no_node;
  w.state.captured = no_node;
  w.state.pressed_button = primary_button;
}

void setHover(Work &w, std::uint32_t target) {
  if (target == w.state.hovered) {
    return;
  }
  if (w.state.hovered != no_node) {
    w.events.push_back(makeEvent(Kind::hover_leave, w.state.hovered));
  }
  if (target != no_node) {
    w.events.push_back(makeEvent(Kind::hover_enter, target));
  }
  w.state.hovered = target;
}

/// Brings the hover to what is under the last known pointer position in the current layout.
void syncHover(Work &w) {
  if (!w.state.pointer_known) {
    return;
  }
  setHover(w, detail::hitUnchecked(w.view.layout, w.view.interaction, w.state.pointer).target);
}

void changeFocus(Work &w, std::uint32_t node, FocusReason reason) {
  if (node == w.state.focused) {
    return;
  }
  if (w.state.focused != no_node) {
    InteractionEvent lost = makeEvent(Kind::focus_lost, w.state.focused);
    lost.focus_reason = reason;
    w.events.push_back(lost);
  }
  w.state.focused = node;
  if (node != no_node) {
    InteractionEvent gained = makeEvent(Kind::focus_gained, node);
    gained.focus_reason = reason;
    w.events.push_back(gained);
  }
}

auto canFocus(const NodeInteraction &flags) noexcept -> bool {
  return flags.focusable && flags.enabled;
}

auto nearestFocusableUnchecked(const InteractionView &view, std::uint32_t node) -> std::uint32_t {
  for (std::uint32_t v = node; v != no_node; v = view.nodes[v].parent) {
    if (canFocus(view.interaction[v])) {
      return v;
    }
  }
  return no_node;
}

/// All node indices in depth-first pre-order; children of a node in array order.
auto preorder(std::span<const Node> nodes) -> std::vector<std::uint32_t> {
  const std::size_t count = nodes.size();
  std::vector<std::uint32_t> first_child(count, no_node);
  std::vector<std::uint32_t> next_sibling(count, no_node);
  for (std::size_t i = count; i-- > 1;) {
    const std::uint32_t parent = nodes[i].parent;
    next_sibling[i] = first_child[parent];
    first_child[parent] = static_cast<std::uint32_t>(i);
  }
  std::vector<std::uint32_t> order;
  order.reserve(count);
  std::uint32_t v = 0;
  for (;;) {
    order.push_back(v);
    if (first_child[v] != no_node) {
      v = first_child[v];
      continue;
    }
    // no_parent == no_node, so climbing past the root ends the walk.
    while (v != no_node && next_sibling[v] == no_node) {
      v = nodes[v].parent;
    }
    if (v == no_node) {
      return order;
    }
    v = next_sibling[v];
  }
}

void moveFocus(Work &w, bool forward, TabWrap wrap) {
  const std::vector<std::uint32_t> order = preorder(w.view.nodes);
  const auto size = static_cast<std::int64_t>(order.size());
  const std::uint32_t current = w.state.focused;
  std::int64_t position = forward ? -1 : size;
  if (current != no_node) {
    for (std::int64_t p = 0; p < size; ++p) {
      if (order[static_cast<std::size_t>(p)] == current) {
        position = p;
        break;
      }
    }
  }
  const auto candidate = [&](std::int64_t p) {
    return canFocus(w.view.interaction[order[static_cast<std::size_t>(p)]]);
  };
  std::int64_t found = -1;
  const std::int64_t step = forward ? 1 : -1;
  for (std::int64_t p = position + step; p >= 0 && p < size; p += step) {
    if (candidate(p)) {
      found = p;
      break;
    }
  }
  if (found < 0 && wrap == TabWrap::wrap) {
    for (std::int64_t p = forward ? 0 : size - 1; p >= 0 && p < size; p += step) {
      if (candidate(p)) {
        found = p;
        break;
      }
      if (p == position) {
        break;
      }
    }
  }
  if (found < 0) {
    return;
  }
  changeFocus(w, order[static_cast<std::size_t>(found)],
              forward ? FocusReason::navigation_next : FocusReason::navigation_previous);
}

void onMoved(Work &w, const PointerMoved &event, const InteractionOptions &) {
  w.state.pointer = event.position;
  w.state.pointer_known = true;
  syncHover(w);
  if (w.state.pressed != no_node) {
    InteractionEvent moved = makeEvent(Kind::pointer_moved, w.state.pressed);
    moved.button = w.state.pressed_button;
    moved.position = event.position;
    w.events.push_back(moved);
  }
}

void onLeft(Work &w) {
  if (w.state.hovered != no_node) {
    w.events.push_back(makeEvent(Kind::hover_leave, w.state.hovered));
    w.state.hovered = no_node;
  }
  if (w.state.pressed != no_node) {
    emitCancelled(w, CancelReason::pointer_left);
  }
  w.state.pointer_known = false;
}

void onPressed(Work &w, const ButtonPressed &event, const InteractionOptions &options) {
  if (!w.state.pointer_known || w.state.pressed != no_node) {
    return;
  }
  syncHover(w);
  const HitResult hit = detail::hitUnchecked(w.view.layout, w.view.interaction, w.state.pointer);
  const std::uint32_t target = hit.target;
  if (target != no_node) {
    emitPointer(w, Kind::pointer_down, target, event.button, event.modifiers);
    w.state.pressed = target;
    w.state.pressed_button = event.button;
    if (options.capture == CapturePolicy::automatic_while_pressed) {
      w.state.captured = target;
      w.events.push_back(makeEvent(Kind::capture_began, target));
    }
  }
  if (options.focus_on_press == FocusOnPress::primary_press &&
      event.button.kind == PointerButton::primary && (hit.node == no_node || target != no_node)) {
    const std::uint32_t focus =
        target == no_node ? no_node : nearestFocusableUnchecked(w.view, target);
    changeFocus(w, focus, FocusReason::pointer);
  }
}

void onReleased(Work &w, const ButtonReleased &event) {
  if (w.state.pressed == no_node || !(event.button == w.state.pressed_button)) {
    return;
  }
  syncHover(w);
  const std::uint32_t pressed = w.state.pressed;
  const std::uint32_t under = w.state.hovered;
  const bool captured = w.state.captured != no_node;
  if (captured) {
    emitPointer(w, Kind::pointer_up, w.state.captured, event.button, event.modifiers);
  } else {
    if (under != pressed) {
      InteractionEvent cancelled = makeEvent(Kind::cancelled, pressed);
      cancelled.button = event.button;
      cancelled.position = w.state.pointer;
      cancelled.cancel_reason = CancelReason::released_elsewhere;
      w.events.push_back(cancelled);
    }
    if (under != no_node) {
      emitPointer(w, Kind::pointer_up, under, event.button, event.modifiers);
    }
  }
  if (under == pressed) {
    emitPointer(w, Kind::click, pressed, event.button, event.modifiers);
  }
  if (captured) {
    w.events.push_back(makeEvent(Kind::capture_ended, w.state.captured));
  }
  w.state.pressed = no_node;
  w.state.captured = no_node;
  w.state.pressed_button = primary_button;
}

void onKey(Work &w, const KeyEvent &event, const InteractionOptions &options) {
  if (event.key == UiKey::tab) {
    if (event.action != KeyAction::release) {
      moveFocus(w, !event.modifiers.shift, options.tab_wrap);
    }
    return;
  }
  const std::uint32_t focused = w.state.focused;
  if (focused == no_node || !w.view.interaction[focused].enabled) {
    return;
  }
  InteractionEvent forwarded = makeEvent(Kind::key_forwarded, focused);
  forwarded.key_action = event.action;
  forwarded.key_code = event.key_code;
  forwarded.scancode = event.scancode;
  forwarded.raw_modifiers = event.raw_modifiers;
  forwarded.modifiers = event.modifiers;
  w.events.push_back(forwarded);
}

void onText(Work &w, const TextInput &event) {
  const std::uint32_t focused = w.state.focused;
  if (focused == no_node || !w.view.interaction[focused].enabled) {
    return;
  }
  InteractionEvent forwarded = makeEvent(Kind::text_forwarded, focused);
  forwarded.code_point = event.code_point;
  w.events.push_back(forwarded);
}

void apply(Work &w, const InteractionOptions &options, const InputEvent &event) {
  std::visit(
      [&](const auto &value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, PointerMoved>) {
          onMoved(w, value, options);
        } else if constexpr (std::is_same_v<T, PointerLeft>) {
          onLeft(w);
        } else if constexpr (std::is_same_v<T, ButtonPressed>) {
          onPressed(w, value, options);
        } else if constexpr (std::is_same_v<T, ButtonReleased>) {
          onReleased(w, value);
        } else if constexpr (std::is_same_v<T, KeyEvent>) {
          onKey(w, value, options);
        } else if constexpr (std::is_same_v<T, TextInput>) {
          onText(w, value);
        } else if constexpr (std::is_same_v<T, WindowFocusChanged>) {
          if (!value.focused && w.state.pressed != no_node) {
            emitCancelled(w, CancelReason::window_focus_lost);
          }
        }
        // PointerEntered: nothing to do (hover starts with the next PointerMoved).
      },
      event);
}

/// Commits a finished call: the events are appended (storage is reserved first, so the append
/// cannot fail halfway), then the state is replaced.
void commit(InteractionState &state, std::vector<InteractionEvent> &out, Work &w) {
  if (const std::size_t need = out.size() + w.events.size(); need > out.capacity()) {
    out.reserve(std::max(need, 2 * out.capacity()));
  }
  out.insert(out.end(), w.events.begin(), w.events.end());
  state = w.state;
}

} // namespace

auto processEvent(InteractionState &state, const InteractionView &view,
                  const InteractionOptions &options, const InputEvent &event,
                  std::vector<InteractionEvent> &out_events) -> terreate::Result<void> {
  if (auto ok = validate(view); !ok) {
    return ok;
  }
  if (auto ok = validate(options); !ok) {
    return ok;
  }
  if (auto ok = validate(state, view.nodes.size()); !ok) {
    return ok;
  }
  if (auto ok = validate(event); !ok) {
    return ok;
  }
  Work work{view, state, {}};
  apply(work, options, event);
  commit(state, out_events, work);
  return {};
}

auto setFocus(InteractionState &state, const InteractionView &view, std::uint32_t node,
              FocusReason reason, std::vector<InteractionEvent> &out_events)
    -> terreate::Result<void> {
  constexpr const char *op = "ui::setFocus";
  if (auto ok = validate(view); !ok) {
    return ok;
  }
  if (auto ok = validate(state, view.nodes.size()); !ok) {
    return ok;
  }
  if (!detail::isNamed(reason)) {
    return std::unexpected(
        makeError(UiError::invalid_event, op, "the focus reason is not a named value"));
  }
  if (node != no_node) {
    if (node >= view.nodes.size()) {
      return std::unexpected(
          makeError(UiError::node_out_of_range, op,
                    "node " + std::to_string(node) + " of " + std::to_string(view.nodes.size())));
    }
    if (!canFocus(view.interaction[node])) {
      return std::unexpected(
          makeError(UiError::not_focusable, op,
                    "node " + std::to_string(node) + " is not focusable and enabled"));
    }
  }
  Work work{view, state, {}};
  changeFocus(work, node, reason);
  commit(state, out_events, work);
  return {};
}

namespace {

auto navigate(InteractionState &state, const InteractionView &view, bool forward, TabWrap wrap,
              std::vector<InteractionEvent> &out_events) -> terreate::Result<void> {
  if (auto ok = validate(view); !ok) {
    return ok;
  }
  if (auto ok = validate(state, view.nodes.size()); !ok) {
    return ok;
  }
  if (wrap != TabWrap::wrap && wrap != TabWrap::stop) {
    return std::unexpected(makeError(UiError::invalid_event, "ui::focusNext/focusPrevious",
                                     "the wrap policy is not a named value"));
  }
  Work work{view, state, {}};
  moveFocus(work, forward, wrap);
  commit(state, out_events, work);
  return {};
}

} // namespace

auto focusNext(InteractionState &state, const InteractionView &view, TabWrap wrap,
               std::vector<InteractionEvent> &out_events) -> terreate::Result<void> {
  return navigate(state, view, true, wrap, out_events);
}

auto focusPrevious(InteractionState &state, const InteractionView &view, TabWrap wrap,
                   std::vector<InteractionEvent> &out_events) -> terreate::Result<void> {
  return navigate(state, view, false, wrap, out_events);
}

auto nearestFocusable(const InteractionView &view, std::uint32_t node)
    -> terreate::Result<std::uint32_t> {
  if (auto ok = validate(view); !ok) {
    return std::unexpected(ok.error());
  }
  if (node == no_node) {
    return no_node;
  }
  if (node >= view.nodes.size()) {
    return std::unexpected(makeError(UiError::node_out_of_range, "ui::nearestFocusable",
                                     "node " + std::to_string(node)));
  }
  return nearestFocusableUnchecked(view, node);
}

auto focusOrder(const InteractionView &view) -> terreate::Result<std::vector<std::uint32_t>> {
  if (auto ok = validate(view); !ok) {
    return std::unexpected(ok.error());
  }
  std::vector<std::uint32_t> order = preorder(view.nodes);
  std::erase_if(order, [&](std::uint32_t node) { return !canFocus(view.interaction[node]); });
  return order;
}

auto revalidate(InteractionState &state, const InteractionView &view,
                std::vector<InteractionEvent> &out_events) -> terreate::Result<void> {
  if (auto ok = validate(view); !ok) {
    return ok;
  }
  if (auto ok = detail::validateStateShape(state); !ok) {
    return ok;
  }
  const std::size_t count = view.nodes.size();
  Work work{view, state, {}};
  InteractionState &s = work.state;
  // 1. The press. A pressed node that no longer exists is dropped without an event.
  if (s.pressed != no_node) {
    if (s.pressed >= count) {
      s.pressed = no_node;
      s.captured = no_node;
      s.pressed_button = primary_button;
    } else if (const NodeInteraction &flags = view.interaction[s.pressed];
               !flags.hit_testable || !flags.enabled) {
      emitCancelled(work, CancelReason::invalidated);
    }
  }
  // 2. The hover, against the new layout at the last pointer position.
  if (s.hovered != no_node && s.hovered >= count) {
    s.hovered = no_node;
  }
  syncHover(work);
  // 3. The focus.
  if (s.focused != no_node && s.focused >= count) {
    s.focused = no_node;
  } else if (s.focused != no_node && !canFocus(view.interaction[s.focused])) {
    changeFocus(work, no_node, FocusReason::invalidated);
  }
  commit(state, out_events, work);
  return {};
}

namespace {

constexpr auto kindName(InteractionEventKind kind) noexcept -> const char * {
  switch (kind) {
  case Kind::hover_enter:
    return "hover_enter";
  case Kind::hover_leave:
    return "hover_leave";
  case Kind::pointer_down:
    return "pointer_down";
  case Kind::pointer_up:
    return "pointer_up";
  case Kind::click:
    return "click";
  case Kind::pointer_moved:
    return "pointer_moved";
  case Kind::capture_began:
    return "capture_began";
  case Kind::capture_ended:
    return "capture_ended";
  case Kind::focus_gained:
    return "focus_gained";
  case Kind::focus_lost:
    return "focus_lost";
  case Kind::key_forwarded:
    return "key_forwarded";
  case Kind::text_forwarded:
    return "text_forwarded";
  case Kind::cancelled:
    return "cancelled";
  }
  return "unknown";
}

void appendFloat(std::string &out, float value) {
  std::array<char, 32> buffer{};
  const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  out.append(buffer.data(), result.ptr);
}

void appendInt(std::string &out, std::int64_t value) {
  std::array<char, 32> buffer{};
  const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  out.append(buffer.data(), result.ptr);
}

void appendButton(std::string &out, Button button) {
  switch (button.kind) {
  case PointerButton::primary:
    out += "primary";
    return;
  case PointerButton::secondary:
    out += "secondary";
    return;
  case PointerButton::tertiary:
    out += "tertiary";
    return;
  case PointerButton::other:
    out += "other";
    appendInt(out, button.index);
    return;
  }
  out += "?";
}

void appendPosition(std::string &out, Vec2 position) {
  out += " at=(";
  appendFloat(out, position.x);
  out += ',';
  appendFloat(out, position.y);
  out += ')';
}

constexpr auto focusReasonName(FocusReason reason) noexcept -> const char * {
  switch (reason) {
  case FocusReason::pointer:
    return "pointer";
  case FocusReason::navigation_next:
    return "next";
  case FocusReason::navigation_previous:
    return "previous";
  case FocusReason::programmatic:
    return "programmatic";
  case FocusReason::invalidated:
    return "invalidated";
  }
  return "?";
}

constexpr auto cancelReasonName(CancelReason reason) noexcept -> const char * {
  switch (reason) {
  case CancelReason::pointer_left:
    return "pointer_left";
  case CancelReason::window_focus_lost:
    return "window_focus_lost";
  case CancelReason::released_elsewhere:
    return "released_elsewhere";
  case CancelReason::invalidated:
    return "invalidated";
  }
  return "?";
}

constexpr auto actionName(KeyAction action) noexcept -> const char * {
  switch (action) {
  case KeyAction::release:
    return "release";
  case KeyAction::press:
    return "press";
  case KeyAction::repeat:
    return "repeat";
  }
  return "?";
}

} // namespace

auto dump(std::span<const InteractionEvent> events) -> std::string {
  std::string out;
  for (const InteractionEvent &event : events) {
    out += kindName(event.kind);
    out += " node=";
    appendInt(out, event.node == no_node ? -1 : static_cast<std::int64_t>(event.node));
    switch (event.kind) {
    case Kind::pointer_down:
    case Kind::pointer_up:
    case Kind::click:
    case Kind::pointer_moved:
      out += " button=";
      appendButton(out, event.button);
      appendPosition(out, event.position);
      break;
    case Kind::focus_gained:
    case Kind::focus_lost:
      out += " reason=";
      out += focusReasonName(event.focus_reason);
      break;
    case Kind::cancelled:
      out += " button=";
      appendButton(out, event.button);
      out += " reason=";
      out += cancelReasonName(event.cancel_reason);
      break;
    case Kind::key_forwarded:
      out += " action=";
      out += actionName(event.key_action);
      out += " key=";
      appendInt(out, event.key_code);
      out += " scancode=";
      appendInt(out, event.scancode);
      out += " mods=";
      appendInt(out, event.raw_modifiers);
      break;
    case Kind::text_forwarded:
      out += " cp=";
      appendInt(out, static_cast<std::int64_t>(event.code_point));
      break;
    case Kind::hover_enter:
    case Kind::hover_leave:
    case Kind::capture_began:
    case Kind::capture_ended:
      break;
    }
    out += '\n';
  }
  return out;
}

} // namespace terreate::ui
