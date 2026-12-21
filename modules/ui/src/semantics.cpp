// The application-provided semantic tree and the accessibility snapshot of Ui (#359 part 1).
#include <terreate/ui/semantics.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "make_error.hpp"

namespace terreate::ui {
namespace {

using detail::makeError;

constexpr const char *validate_op = "ui::validate(semantics)";

auto fail(UiError code, std::size_t index, const char *what) -> std::unexpected<Error> {
  return std::unexpected(
      makeError(code, validate_op, "element " + std::to_string(index) + ": " + what));
}

auto named(SemanticRole role) noexcept -> bool {
  const auto value = static_cast<std::uint8_t>(role);
  return value >= static_cast<std::uint8_t>(SemanticRole::group) &&
         value <= static_cast<std::uint8_t>(SemanticRole::link);
}
auto named(CheckedState state) noexcept -> bool {
  const auto value = static_cast<std::uint8_t>(state);
  return value >= static_cast<std::uint8_t>(CheckedState::not_applicable) &&
         value <= static_cast<std::uint8_t>(CheckedState::mixed);
}
auto named(ExpandedState state) noexcept -> bool {
  const auto value = static_cast<std::uint8_t>(state);
  return value >= static_cast<std::uint8_t>(ExpandedState::not_applicable) &&
         value <= static_cast<std::uint8_t>(ExpandedState::expanded);
}

auto sameVec(const Vec2 &a, const Vec2 &b) noexcept -> bool { return a.x == b.x && a.y == b.y; }
auto sameRect(const std::optional<Rect> &a, const std::optional<Rect> &b) noexcept -> bool {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a.has_value() || (sameVec(a->min, b->min) && sameVec(a->max, b->max));
}

auto finiteRect(const Rect &r) noexcept -> bool {
  return std::isfinite(r.min.x) && std::isfinite(r.min.y) && std::isfinite(r.max.x) &&
         std::isfinite(r.max.y);
}

/// The visible part of a laid out node, or nothing.
auto visibleRect(const NodeLayout &node) noexcept -> std::optional<Rect> {
  if (!node.visible || node.clip_state == ClipState::empty) {
    return std::nullopt;
  }
  Rect r = node.rect;
  if (node.clip_state == ClipState::clipped) {
    r.min.x = std::max(r.min.x, node.clip.min.x);
    r.min.y = std::max(r.min.y, node.clip.min.y);
    r.max.x = std::min(r.max.x, node.clip.max.x);
    r.max.y = std::min(r.max.y, node.clip.max.y);
  }
  if (!(r.min.x < r.max.x) || !(r.min.y < r.max.y)) {
    return std::nullopt;
  }
  return r;
}

} // namespace

auto AccessibilityNode::operator==(const AccessibilityNode &other) const noexcept -> bool {
  return parent == other.parent && ui_node == other.ui_node && role == other.role &&
         name == other.name && description == other.description && value == other.value &&
         checked == other.checked && expanded == other.expanded && selected == other.selected &&
         read_only == other.read_only && range == other.range &&
         text_selection == other.text_selection && sameRect(bounds, other.bounds) &&
         focused == other.focused && focusable == other.focusable && enabled == other.enabled;
}

auto AccessibilitySnapshot::operator==(const AccessibilitySnapshot &other) const noexcept -> bool {
  return nodes == other.nodes && focus_order == other.focus_order;
}

auto validate(std::span<const SemanticNode> semantics, std::size_t ui_node_count)
    -> terreate::Result<void> {
  for (std::size_t i = 0; i < semantics.size(); ++i) {
    const SemanticNode &node = semantics[i];
    if (node.parent != no_parent && node.parent >= i) {
      return fail(UiError::invalid_semantics, i, "the parent does not precede the element");
    }
    if (node.ui_node != no_node && node.ui_node >= ui_node_count) {
      return fail(UiError::node_out_of_range, i, "ui_node is outside the node array");
    }
    if (!named(node.role) || !named(node.checked) || !named(node.expanded)) {
      return fail(UiError::invalid_semantics, i, "an enumeration value is 0 or not named");
    }
    if (node.range) {
      const SemanticRange &r = *node.range;
      if (!std::isfinite(r.min) || !std::isfinite(r.max) || !std::isfinite(r.current) ||
          !std::isfinite(r.step) || r.step < 0.0) {
        return fail(UiError::invalid_semantics, i, "the range has a non-finite or negative value");
      }
      if (!(r.min <= r.current && r.current <= r.max)) {
        return fail(UiError::invalid_semantics, i, "the range is not min <= current <= max");
      }
    }
    if (node.text_selection && (node.text_selection->anchor > node.value.size() ||
                                node.text_selection->focus > node.value.size())) {
      return fail(UiError::invalid_semantics, i, "the text selection is outside the value");
    }
    if (node.bounds && (!finiteRect(*node.bounds) || node.bounds->min.x > node.bounds->max.x ||
                        node.bounds->min.y > node.bounds->max.y)) {
      return fail(UiError::invalid_semantics, i, "the bounds are not finite with min <= max");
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
  const std::size_t ui_count = view.nodes.size();
  if (auto ok = validate(semantics, ui_count); !ok) {
    return std::unexpected(ok.error());
  }
  if (auto ok = validate(state, ui_count); !ok) {
    return std::unexpected(ok.error());
  }
  auto order = focusOrder(view);
  if (!order) {
    return std::unexpected(order.error());
  }

  AccessibilitySnapshot snapshot;
  snapshot.nodes.reserve(semantics.size());
  std::vector<std::uint32_t> element_of(ui_count, no_node);
  for (std::size_t i = 0; i < semantics.size(); ++i) {
    const SemanticNode &src = semantics[i];
    AccessibilityNode dst;
    dst.parent = src.parent;
    dst.ui_node = src.ui_node;
    dst.role = src.role;
    dst.name = src.name;
    dst.description = src.description;
    dst.value = src.value;
    dst.checked = src.checked;
    dst.expanded = src.expanded;
    dst.selected = src.selected;
    dst.read_only = src.read_only;
    dst.range = src.range;
    dst.text_selection = src.text_selection;
    if (src.ui_node == no_node) {
      dst.bounds = src.bounds;
    } else {
      dst.bounds = visibleRect(view.layout[src.ui_node]);
      dst.focused = src.ui_node == state.focused;
      dst.focusable = view.interaction[src.ui_node].focusable;
      dst.enabled = view.interaction[src.ui_node].enabled;
      if (element_of[src.ui_node] == no_node) {
        element_of[src.ui_node] = static_cast<std::uint32_t>(i);
      }
    }
    snapshot.nodes.push_back(std::move(dst));
  }
  for (const std::uint32_t ui : *order) {
    if (element_of[ui] != no_node) {
      snapshot.focus_order.push_back(element_of[ui]);
    }
  }
  return snapshot;
}

} // namespace terreate::ui
