#include <terreate/ui/node.hpp>

#include <cmath>
#include <string>

#include "internal.hpp"
#include "make_error.hpp"

namespace terreate::ui {
namespace {

using detail::makeError;

constexpr const char *op = "ui::validate(nodes)";

auto nodeText(std::size_t index, const char *what) -> std::string {
  return "node " + std::to_string(index) + ": " + what;
}

/// Not NaN/inf (`allow_inf` lets +infinity through) and not negative.
auto checkLength(float value, bool allow_inf, std::size_t index, const char *name)
    -> terreate::Result<void> {
  if (std::isnan(value) || (!allow_inf && std::isinf(value)) || value == -INFINITY) {
    return std::unexpected(
        makeError(UiError::non_finite_input, op, nodeText(index, name) + " is NaN or infinite"));
  }
  if (value < 0.0F) {
    return std::unexpected(
        makeError(UiError::invalid_size, op, nodeText(index, name) + " is negative"));
  }
  return {};
}

auto checkFinite(std::size_t index, const char *name, float value) -> terreate::Result<void> {
  if (!std::isfinite(value)) {
    return std::unexpected(
        makeError(UiError::non_finite_input, op, nodeText(index, name) + " is NaN or infinite"));
  }
  return {};
}

#define TERREATE_UI_TRY(expr)                                                                      \
  do {                                                                                             \
    if (auto terreate_ui_try_result = (expr); !terreate_ui_try_result) {                           \
      return terreate_ui_try_result;                                                               \
    }                                                                                              \
  } while (false)

auto namedOption(bool named, std::size_t index, const char *name) -> terreate::Result<void> {
  if (!named) {
    return std::unexpected(makeError(UiError::invalid_option, op,
                                     nodeText(index, name) + " is 0 or not a named value"));
  }
  return {};
}

} // namespace

namespace detail {

auto isNamed(StackDirection value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 6;
}
auto isNamed(MainAlign value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 3;
}
auto isNamed(CrossAlign value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 8;
}
auto isNamed(Placement value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 3;
}
auto isNamed(HorizontalMode value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 2;
}
auto isNamed(Container value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 2;
}

auto isNamed(ScrollAxes value) noexcept -> bool {
  const auto raw = static_cast<unsigned>(value);
  return raw >= 1 && raw <= 4;
}

auto isHorizontalMain(StackDirection direction) noexcept -> bool {
  return direction != StackDirection::top_to_bottom && direction != StackDirection::bottom_to_top;
}

} // namespace detail

auto validate(std::span<const Node> nodes) -> terreate::Result<void> {
  if (nodes.empty()) {
    return std::unexpected(makeError(UiError::empty_tree, op, "the node array is empty"));
  }
  if (nodes.size() >= static_cast<std::size_t>(no_parent)) {
    return std::unexpected(
        makeError(UiError::too_many_nodes, op, "more nodes than a 32-bit index can name"));
  }
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    const Node &node = nodes[i];
    if (i == 0) {
      if (node.parent != no_parent) {
        return std::unexpected(
            makeError(UiError::invalid_parent, op, "node 0 is the root and must have no_parent"));
      }
    } else if (node.parent == no_parent || node.parent >= i) {
      return std::unexpected(makeError(
          UiError::invalid_parent, op,
          nodeText(i, "parent ") + std::to_string(node.parent) +
              " does not precede the node (parents come first; a cycle is always this error)"));
    }
    TERREATE_UI_TRY(namedOption(detail::isNamed(node.horizontal), i, "horizontal"));
    TERREATE_UI_TRY(namedOption(detail::isNamed(node.container), i, "container"));
    if (!detail::isNamed(node.scroll)) {
      return std::unexpected(makeError(UiError::invalid_scroll_axes, op,
                                       nodeText(i, "scroll is 0 or not a named value")));
    }
    if (isScrollContainer(node) && !node.clip_children) {
      return std::unexpected(makeError(UiError::scroll_without_clip, op,
                                       nodeText(i, "a scroll container must set clip_children")));
    }
    if (node.container == Container::stack) {
      const StackOptions &stack = node.stack;
      TERREATE_UI_TRY(namedOption(detail::isNamed(stack.direction), i, "stack.direction"));
      TERREATE_UI_TRY(namedOption(detail::isNamed(stack.main_align), i, "stack.main_align"));
      TERREATE_UI_TRY(checkLength(stack.spacing, false, i, "stack.spacing"));
      TERREATE_UI_TRY(checkLength(stack.padding.min_x, false, i, "stack.padding.min_x"));
      TERREATE_UI_TRY(checkLength(stack.padding.min_y, false, i, "stack.padding.min_y"));
      TERREATE_UI_TRY(checkLength(stack.padding.max_x, false, i, "stack.padding.max_x"));
      TERREATE_UI_TRY(checkLength(stack.padding.max_y, false, i, "stack.padding.max_y"));
    }
    if (i == 0) {
      continue; // The root fills the root rectangle: no placement, min or max is read.
    }
    TERREATE_UI_TRY(namedOption(detail::isNamed(node.placement), i, "placement"));
    TERREATE_UI_TRY(checkLength(node.min_size.width, false, i, "min_size.width"));
    TERREATE_UI_TRY(checkLength(node.min_size.height, false, i, "min_size.height"));
    TERREATE_UI_TRY(checkLength(node.max_size.width, true, i, "max_size.width"));
    TERREATE_UI_TRY(checkLength(node.max_size.height, true, i, "max_size.height"));
    if (node.min_size.width > node.max_size.width || node.min_size.height > node.max_size.height) {
      return std::unexpected(
          makeError(UiError::invalid_range, op, nodeText(i, "min_size is above max_size")));
    }
    switch (node.placement) {
    case Placement::anchored:
      TERREATE_UI_TRY(checkFinite(i, "anchors.min.x", node.anchors.min.x));
      TERREATE_UI_TRY(checkFinite(i, "anchors.min.y", node.anchors.min.y));
      TERREATE_UI_TRY(checkFinite(i, "anchors.max.x", node.anchors.max.x));
      TERREATE_UI_TRY(checkFinite(i, "anchors.max.y", node.anchors.max.y));
      TERREATE_UI_TRY(checkFinite(i, "offsets.min_x", node.offsets.min_x));
      TERREATE_UI_TRY(checkFinite(i, "offsets.min_y", node.offsets.min_y));
      TERREATE_UI_TRY(checkFinite(i, "offsets.max_x", node.offsets.max_x));
      TERREATE_UI_TRY(checkFinite(i, "offsets.max_y", node.offsets.max_y));
      break;
    case Placement::absolute:
      TERREATE_UI_TRY(checkFinite(i, "position.x", node.position.x));
      TERREATE_UI_TRY(checkFinite(i, "position.y", node.position.y));
      TERREATE_UI_TRY(checkLength(node.size.width, false, i, "size.width"));
      TERREATE_UI_TRY(checkLength(node.size.height, false, i, "size.height"));
      break;
    case Placement::flow: {
      TERREATE_UI_TRY(checkLength(node.size.width, false, i, "size.width"));
      TERREATE_UI_TRY(checkLength(node.size.height, false, i, "size.height"));
      TERREATE_UI_TRY(checkLength(node.weight, false, i, "weight"));
      TERREATE_UI_TRY(namedOption(detail::isNamed(node.cross_align), i, "cross_align"));
      const Node &parent = nodes[node.parent];
      if (parent.container != Container::stack) {
        return std::unexpected(makeError(UiError::invalid_option, op,
                                         nodeText(i, "a flow node needs a stack parent")));
      }
      const bool horizontal_main = detail::isHorizontalMain(parent.stack.direction);
      bool fits = true;
      switch (node.cross_align) {
      case CrossAlign::stretch:
      case CrossAlign::center:
        break;
      case CrossAlign::left:
      case CrossAlign::right:
      case CrossAlign::start:
      case CrossAlign::end:
        fits = !horizontal_main;
        break;
      case CrossAlign::top:
      case CrossAlign::bottom:
        fits = horizontal_main;
        break;
      }
      if (!fits) {
        return std::unexpected(
            makeError(UiError::invalid_option, op,
                      nodeText(i, "cross_align names the main axis of the parent stack")));
      }
      break;
    }
    }
  }
  return {};
}

} // namespace terreate::ui
