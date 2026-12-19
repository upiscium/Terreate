// The validation of the interaction arguments and the hit test (#300).
#include <terreate/ui/interaction.hpp>

#include <cmath>
#include <string>

#include "interaction_internal.hpp"
#include "make_error.hpp"

namespace terreate::ui {

using detail::makeError;

namespace detail {

auto contains(const NodeLayout &node, Vec2 point) noexcept -> bool {
  if (node.clip_state == ClipState::empty) {
    return false;
  }
  const auto inside = [&](const Rect &r) {
    return point.x >= r.min.x && point.x < r.max.x && point.y >= r.min.y && point.y < r.max.y;
  };
  if (!inside(node.rect)) {
    return false;
  }
  return node.clip_state != ClipState::clipped || inside(node.clip);
}

auto hitUnchecked(std::span<const NodeLayout> layout, std::span<const NodeInteraction> interaction,
                  Vec2 point) noexcept -> HitResult {
  for (std::size_t i = layout.size(); i-- > 0;) {
    const NodeInteraction &flags = interaction[i];
    if (!flags.hit_testable && !flags.blocks_input) {
      continue;
    }
    if (!contains(layout[i], point)) {
      continue;
    }
    const auto index = static_cast<std::uint32_t>(i);
    return HitResult{index, flags.hit_testable && flags.enabled ? index : no_node};
  }
  return HitResult{no_node, no_node};
}

auto isNamed(CapturePolicy value) noexcept -> bool {
  return value >= CapturePolicy::none && value <= CapturePolicy::automatic_while_pressed;
}
auto isNamed(FocusOnPress value) noexcept -> bool {
  return value >= FocusOnPress::never && value <= FocusOnPress::primary_press;
}
auto isNamed(TabWrap value) noexcept -> bool {
  return value >= TabWrap::wrap && value <= TabWrap::stop;
}
auto isNamed(FocusReason value) noexcept -> bool {
  return value >= FocusReason::pointer && value <= FocusReason::invalidated;
}

} // namespace detail

auto validate(const InteractionOptions &options) -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(options)";
  if (!detail::isNamed(options.capture) || !detail::isNamed(options.focus_on_press) ||
      !detail::isNamed(options.tab_wrap)) {
    return std::unexpected(
        makeError(UiError::invalid_event, op, "an interaction option is not a named value"));
  }
  return {};
}

auto validate(const InteractionView &view) -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(view)";
  if (view.layout.size() != view.nodes.size() || view.interaction.size() != view.nodes.size()) {
    return std::unexpected(makeError(UiError::interaction_size_mismatch, op,
                                     "nodes " + std::to_string(view.nodes.size()) + ", layout " +
                                         std::to_string(view.layout.size()) + ", interaction " +
                                         std::to_string(view.interaction.size())));
  }
  if (view.nodes.empty()) {
    return std::unexpected(makeError(UiError::empty_tree, op, "the node array is empty"));
  }
  if (view.nodes.size() >= no_node) {
    return std::unexpected(makeError(UiError::too_many_nodes, op, "too many nodes"));
  }
  if (view.nodes[0].parent != no_parent) {
    return std::unexpected(makeError(UiError::invalid_parent, op, "node 0 has a parent"));
  }
  for (std::size_t i = 1; i < view.nodes.size(); ++i) {
    if (view.nodes[i].parent >= i) {
      return std::unexpected(
          makeError(UiError::invalid_parent, op,
                    "node " + std::to_string(i) + ": the parent does not precede the node"));
    }
  }
  return {};
}

auto validate(const InteractionState &state, std::size_t node_count) -> terreate::Result<void> {
  if (auto shape = detail::validateStateShape(state); !shape) {
    return shape;
  }
  constexpr const char *op = "ui::validate(state)";
  for (const std::uint32_t index : {state.hovered, state.pressed, state.captured, state.focused}) {
    if (index != no_node && index >= node_count) {
      return std::unexpected(
          makeError(UiError::node_out_of_range, op,
                    "node " + std::to_string(index) + " of " + std::to_string(node_count)));
    }
  }
  return {};
}

namespace detail {

auto validateStateShape(const InteractionState &state) -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(state)";
  if (state.pressed != no_node) {
    if (!validate(state.pressed_button)) {
      return std::unexpected(
          makeError(UiError::invalid_state, op, "the pressed button is not valid"));
    }
    if (!state.pointer_known) {
      return std::unexpected(
          makeError(UiError::invalid_state, op, "a press is active but the pointer is unknown"));
    }
  }
  if (state.captured != no_node && state.captured != state.pressed) {
    return std::unexpected(
        makeError(UiError::invalid_state, op, "the captured node is not the pressed node"));
  }
  if (state.hovered != no_node && !state.pointer_known) {
    return std::unexpected(
        makeError(UiError::invalid_state, op, "a node is hovered but the pointer is unknown"));
  }
  if (state.pointer_known && (!std::isfinite(state.pointer.x) || !std::isfinite(state.pointer.y))) {
    return std::unexpected(makeError(UiError::invalid_state, op, "the pointer is not finite"));
  }
  return {};
}

} // namespace detail

auto hitTest(std::span<const NodeLayout> layout, std::span<const NodeInteraction> interaction,
             Vec2 point) -> terreate::Result<HitResult> {
  constexpr const char *op = "ui::hitTest";
  if (layout.size() != interaction.size()) {
    return std::unexpected(makeError(UiError::interaction_size_mismatch, op,
                                     "layout " + std::to_string(layout.size()) + ", interaction " +
                                         std::to_string(interaction.size())));
  }
  if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
    return std::unexpected(
        makeError(UiError::non_finite_point, op, "the point is NaN or infinite"));
  }
  return detail::hitUnchecked(layout, interaction, point);
}

} // namespace terreate::ui
