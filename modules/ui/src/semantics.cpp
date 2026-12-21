#include <terreate/ui/semantics.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include "make_error.hpp"

namespace terreate::ui {
namespace {

using detail::makeError;

bool named(SemanticRole r) noexcept {
  const auto v = static_cast<std::uint8_t>(r);
  return v >= static_cast<std::uint8_t>(SemanticRole::group) &&
         v <= static_cast<std::uint8_t>(SemanticRole::link);
}
bool named(CheckedState s) noexcept {
  const auto v = static_cast<std::uint8_t>(s);
  return v >= static_cast<std::uint8_t>(CheckedState::not_applicable) &&
         v <= static_cast<std::uint8_t>(CheckedState::mixed);
}
bool named(ExpandedState s) noexcept {
  const auto v = static_cast<std::uint8_t>(s);
  return v >= static_cast<std::uint8_t>(ExpandedState::not_applicable) &&
         v <= static_cast<std::uint8_t>(ExpandedState::expanded);
}

std::optional<Rect> visibleRect(const NodeLayout &l) noexcept {
  if (!l.visible || l.clip_state == ClipState::empty) {
    return std::nullopt;
  }
  Rect r = l.rect;
  if (l.clip_state == ClipState::clipped) {
    r.min.x = std::max(r.min.x, l.clip.min.x);
    r.min.y = std::max(r.min.y, l.clip.min.y);
    r.max.x = std::min(r.max.x, l.clip.max.x);
    r.max.y = std::min(r.max.y, l.clip.max.y);
  }
  if (!(r.min.x < r.max.x && r.min.y < r.max.y)) {
    return std::nullopt;
  }
  return r;
}

} // namespace

auto validate(std::span<const SemanticNode> semantics, std::size_t ui_node_count)
    -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(semantics)";
  if (semantics.size() >= no_node) {
    return std::unexpected(makeError(UiError::too_many_nodes, op, "too many semantic nodes"));
  }
  for (std::size_t i = 0; i < semantics.size(); ++i) {
    const SemanticNode &n = semantics[i];
    const std::string at = "semantic node " + std::to_string(i) + ": ";
    if (n.parent != no_parent && n.parent >= i) {
      return std::unexpected(makeError(UiError::invalid_parent, op,
                                       at + "parent is not before the node"));
    }
    if (n.ui_node != no_node && n.ui_node >= ui_node_count) {
      return std::unexpected(makeError(UiError::node_out_of_range, op,
                                       at + "ui_node is outside the node array"));
    }
    if (!named(n.role) || !named(n.checked) || !named(n.expanded)) {
      return std::unexpected(makeError(UiError::invalid_option, op,
                                       at + "an enumeration value is 0 or not named"));
    }
    if (n.range) {
      const SemanticRange &r = *n.range;
      if (!std::isfinite(r.min) || !std::isfinite(r.max) || !std::isfinite(r.current) ||
          !std::isfinite(r.step) || r.step < 0.0 || r.min > r.max || r.current < r.min ||
          r.current > r.max) {
        return std::unexpected(makeError(UiError::invalid_semantic_range, op,
                                         at + "range needs finite min <= current <= max, step >= 0"));
      }
    }
    if (n.text_selection &&
        (n.text_selection->anchor > n.value.size() || n.text_selection->focus > n.value.size())) {
      return std::unexpected(makeError(UiError::invalid_text_selection, op,
                                       at + "text selection is beyond the value"));
    }
    if (n.bounds) {
      const Rect &b = *n.bounds;
      if (!std::isfinite(b.min.x) || !std::isfinite(b.min.y) || !std::isfinite(b.max.x) ||
          !std::isfinite(b.max.y) || b.min.x > b.max.x || b.min.y > b.max.y) {
        return std::unexpected(makeError(UiError::invalid_semantic_bounds, op,
                                         at + "bounds are not finite or min is above max"));
      }
    }
  }
  return {};
}

auto buildAccessibilitySnapshot(std::span<const SemanticNode> semantics,
                                const InteractionView &view, const InteractionState &state)
    -> terreate::Result<AccessibilitySnapshot> {
  if (auto ok = validate(view); !ok) {
    return std::unexpected(ok.error());
  }
  const std::size_t count = view.nodes.size();
  if (auto ok = validate(state, count); !ok) {
    return std::unexpected(ok.error());
  }
  if (auto ok = validate(semantics, count); !ok) {
    return std::unexpected(ok.error());
  }
  auto order = focusOrder(view);
  if (!order) {
    return std::unexpected(order.error());
  }

  AccessibilitySnapshot snapshot;
  snapshot.nodes.reserve(semantics.size());
  // (ui node, semantic index), ascending, for the focus order.
  std::vector<std::pair<std::uint32_t, std::uint32_t>> by_ui;
  for (std::size_t i = 0; i < semantics.size(); ++i) {
    const SemanticNode &s = semantics[i];
    AccessibilityNode out;
    out.semantic = s;
    if (s.ui_node != no_node) {
      out.bounds = visibleRect(view.layout[s.ui_node]);
      const NodeInteraction &flags = view.interaction[s.ui_node];
      out.focusable = flags.focusable;
      out.enabled = flags.enabled;
      out.focused = s.ui_node == state.focused;
      by_ui.emplace_back(s.ui_node, static_cast<std::uint32_t>(i));
    } else {
      out.bounds = s.bounds;
      out.focusable = false;
      out.enabled = true;
    }
    snapshot.nodes.push_back(std::move(out));
  }
  std::sort(by_ui.begin(), by_ui.end());
  for (const std::uint32_t ui_node : *order) {
    const auto range = std::equal_range(
        by_ui.begin(), by_ui.end(), std::pair<std::uint32_t, std::uint32_t>{ui_node, 0U},
        [](const auto &a, const auto &b) { return a.first < b.first; });
    for (auto it = range.first; it != range.second; ++it) {
      snapshot.focus_order.push_back(it->second);
    }
  }
  return snapshot;
}

} // namespace terreate::ui
