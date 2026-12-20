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
  w.state.press_position = Vec2{0.0F, 0.0F};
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

void endDrag(Work &w) {
  InteractionEvent event = makeEvent(Kind::drag_ended, w.state.dragged);
  event.button = w.state.drag_button;
  event.position = w.state.pointer;
  w.events.push_back(event);
  w.state.dragged = no_node;
  w.state.drag_button = primary_button;
  w.state.drag_pointer = Vec2{0.0F, 0.0F};
  w.state.drag_offset = Vec2{0.0F, 0.0F};
}

/// A pair of doubles (physical pixels in offset space: positive towards the end of the content).
struct Delta {
  double x;
  double y;
};

/// The two axes of a scroll movement.
struct Move2 {
  detail::AxisMove x;
  detail::AxisMove y;
};

/// The movement of container `c` for a change of `delta` physical pixels in offset space, from
/// the offsets the application holds.
auto moveContainer(const Work &w, std::uint32_t c, const Delta &delta) -> Move2 {
  const Node &node = w.view.nodes[c];
  const ScrollInfo &info = w.view.layout[c].scroll;
  const ScrollOffset stored = w.view.scroll_offsets[c];
  Move2 move{{0.0F, 0.0F}, {0.0F, 0.0F}};
  if (detail::scrollsX(node)) {
    move.x = detail::moveAxis({stored.x, info.max_offset.x, info.content_scale}, delta.x);
  }
  if (detail::scrollsY(node)) {
    move.y = detail::moveAxis({stored.y, info.max_offset.y, info.content_scale}, delta.y);
  }
  return move;
}

void emitScroll(Work &w, std::uint32_t container, const Move2 &move) {
  if (move.x.next == move.x.current && move.y.next == move.y.current) {
    return;
  }
  InteractionEvent event = makeEvent(Kind::scroll_changed, container);
  event.scroll_offset = Vec2{move.x.next, move.y.next};
  event.scroll_delta = Vec2{move.x.next - move.x.current, move.y.next - move.y.current};
  w.events.push_back(event);
}

/// The pointer is held on `pressed` and moved past the threshold: the press becomes a drag of the
/// innermost ancestor-or-self scroll container that can move in the dragged direction.
auto tryStartDrag(Work &w, const InteractionOptions &options) -> bool {
  const double dx =
      static_cast<double>(w.state.pointer.x) - static_cast<double>(w.state.press_position.x);
  const double dy =
      static_cast<double>(w.state.pointer.y) - static_cast<double>(w.state.press_position.y);
  const double threshold = static_cast<double>(options.drag_threshold);
  if (!(dx * dx + dy * dy > threshold * threshold)) {
    return false;
  }
  for (std::uint32_t v = w.state.pressed; v != no_node; v = w.view.nodes[v].parent) {
    if (!isScrollContainer(w.view.nodes[v])) {
      continue;
    }
    // The content follows the pointer, so the offset moves against it.
    const bool reversed = w.view.layout[v].scroll.reversed_x;
    const Move2 move = moveContainer(w, v, {reversed ? dx : -dx, -dy});
    if (move.x.next == move.x.current && move.y.next == move.y.current) {
      continue;
    }
    const Button button = w.state.pressed_button;
    emitCancelled(w, CancelReason::became_drag);
    InteractionEvent started = makeEvent(Kind::drag_started, v);
    started.button = button;
    started.position = w.state.pointer;
    w.events.push_back(started);
    w.state.dragged = v;
    w.state.drag_button = button;
    w.state.drag_pointer = w.state.pointer;
    // The drag starts here, so the content does not jump by the threshold.
    const Move2 origin = moveContainer(w, v, {0.0, 0.0});
    w.state.drag_offset = Vec2{origin.x.current, origin.y.current};
    return true;
  }
  return false;
}

/// The pointer moved during a drag: the offset follows the pointer from where the drag started.
void dragMove(Work &w) {
  const std::uint32_t c = w.state.dragged;
  const ScrollInfo &info = w.view.layout[c].scroll;
  const Node &node = w.view.nodes[c];
  const double dx =
      static_cast<double>(w.state.pointer.x) - static_cast<double>(w.state.drag_pointer.x);
  const double dy =
      static_cast<double>(w.state.pointer.y) - static_cast<double>(w.state.drag_pointer.y);
  const double scale = static_cast<double>(info.content_scale);
  const ScrollOffset stored = w.view.scroll_offsets[c];
  const double target_x =
      static_cast<double>(w.state.drag_offset.x) * scale + (info.reversed_x ? dx : -dx);
  const double target_y = static_cast<double>(w.state.drag_offset.y) * scale - dy;
  Move2 move{{0.0F, 0.0F}, {0.0F, 0.0F}};
  if (detail::scrollsX(node)) {
    move.x = detail::moveAxisTo({stored.x, info.max_offset.x, info.content_scale}, target_x);
  }
  if (detail::scrollsY(node)) {
    move.y = detail::moveAxisTo({stored.y, info.max_offset.y, info.content_scale}, target_y);
  }
  emitScroll(w, c, move);
}

void onMoved(Work &w, const PointerMoved &event, const InteractionOptions &options) {
  w.state.pointer = event.position;
  w.state.pointer_known = true;
  syncHover(w);
  if (w.state.dragged != no_node) {
    if (!isScrollContainer(w.view.nodes[w.state.dragged])) {
      endDrag(w);
    } else {
      dragMove(w);
    }
    return;
  }
  if (w.state.pressed != no_node) {
    if (w.state.pressed_button == primary_button && tryStartDrag(w, options)) {
      return;
    }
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
  if (w.state.dragged != no_node) {
    endDrag(w);
  }
  w.state.pointer_known = false;
}

void onPressed(Work &w, const ButtonPressed &event, const InteractionOptions &options) {
  if (!w.state.pointer_known || w.state.pressed != no_node || w.state.dragged != no_node) {
    return;
  }
  syncHover(w);
  const HitResult hit = detail::hitUnchecked(w.view.layout, w.view.interaction, w.state.pointer);
  const std::uint32_t target = hit.target;
  if (target != no_node) {
    emitPointer(w, Kind::pointer_down, target, event.button, event.modifiers);
    w.state.pressed = target;
    w.state.pressed_button = event.button;
    w.state.press_position = w.state.pointer;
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
  if (w.state.dragged != no_node) {
    if (event.button == w.state.drag_button) {
      syncHover(w);
      endDrag(w);
    }
    return;
  }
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

struct Ancestry {
  std::uint32_t ancestor;
  std::uint32_t node;
};

/// Whether `pair.ancestor` is `pair.node` or one of its ancestors.
auto isAncestorOrSelf(const InteractionView &view, const Ancestry &pair) -> bool {
  for (std::uint32_t v = pair.node; v != no_node && v >= pair.ancestor; v = view.nodes[v].parent) {
    if (v == pair.ancestor) {
      return true;
    }
  }
  return false;
}

/// A wheel gesture goes to the INNERMOST scroll container under the pointer that can scroll in
/// the direction of each axis, else to the next outer one; the axes are routed independently.
void onScrolled(Work &w, const Scrolled &event, const InteractionOptions &options) {
  if (!w.state.pointer_known || w.state.dragged != no_node) {
    return;
  }
  const double factor =
      event.unit == ScrollUnit::lines ? static_cast<double>(options.lines_to_pixels) : 1.0;
  const double dx = static_cast<double>(event.delta.x) * factor;
  const double dy = static_cast<double>(event.delta.y) * factor;
  if (dx == 0.0 && dy == 0.0) {
    return;
  }
  const InteractionView &view = w.view;
  // The nodes the pointer cannot reach lie below a node that swallows the hit.
  const std::uint32_t swallower =
      detail::hitUnchecked(view.layout, view.interaction, w.state.pointer).node;
  std::uint32_t innermost = no_node;
  for (std::size_t i = view.nodes.size(); i-- > 0;) {
    const auto index = static_cast<std::uint32_t>(i);
    if (!isScrollContainer(view.nodes[i]) || !detail::contains(view.layout[i], w.state.pointer)) {
      continue;
    }
    if (swallower == no_node || index > swallower || isAncestorOrSelf(view, {index, swallower})) {
      innermost = index;
      break;
    }
  }
  if (innermost == no_node) {
    return;
  }
  const double ox = view.layout[innermost].scroll.reversed_x ? -dx : dx;
  const double oy = dy;
  // The container of the chain (innermost first) that takes each axis.
  std::uint32_t take_x = no_node;
  std::uint32_t take_y = no_node;
  for (std::uint32_t c = innermost; c != no_node; c = view.nodes[c].parent) {
    if (!isScrollContainer(view.nodes[c])) {
      continue;
    }
    const Move2 move = moveContainer(w, c, {ox, oy});
    if (take_x == no_node && ox != 0.0 && move.x.next != move.x.current) {
      take_x = c;
    }
    if (take_y == no_node && oy != 0.0 && move.y.next != move.y.current) {
      take_y = c;
    }
  }
  // One event per container, in the order of the chain.
  for (std::uint32_t c = innermost; c != no_node; c = view.nodes[c].parent) {
    if (c != take_x && c != take_y) {
      continue;
    }
    const Move2 move = moveContainer(w, c, {c == take_x ? ox : 0.0, c == take_y ? oy : 0.0});
    emitScroll(w, c, move);
  }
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
          if (!value.focused && w.state.dragged != no_node) {
            endDrag(w);
          }
        } else if constexpr (std::is_same_v<T, Scrolled>) {
          onScrolled(w, value, options);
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
  // 1b. A drag whose container no longer exists is dropped without an event; one that is no
  // longer a scroll container ends.
  if (s.dragged != no_node) {
    if (s.dragged >= count) {
      s.dragged = no_node;
      s.drag_button = primary_button;
    } else if (!isScrollContainer(view.nodes[s.dragged])) {
      endDrag(work);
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
  case Kind::scroll_changed:
    return "scroll_changed";
  case Kind::drag_started:
    return "drag_started";
  case Kind::drag_ended:
    return "drag_ended";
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
  case CancelReason::became_drag:
    return "became_drag";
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
    case Kind::drag_started:
    case Kind::drag_ended:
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
    case Kind::scroll_changed:
      out += " offset=(";
      appendFloat(out, event.scroll_offset.x);
      out += ',';
      appendFloat(out, event.scroll_offset.y);
      out += ") delta=(";
      appendFloat(out, event.scroll_delta.x);
      out += ',';
      appendFloat(out, event.scroll_delta.y);
      out += ')';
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
