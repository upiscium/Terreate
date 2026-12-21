#ifndef TERREATE_UI_SEMANTICS_HPP
#define TERREATE_UI_SEMANTICS_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/ui/interaction.hpp>
#include <terreate/ui/node.hpp>
#include <terreate/ui/types.hpp>
#include <terreate/ui/ui_error.hpp>

namespace terreate::ui {

// Accessibility (#359 part 1): the APPLICATION says what each element means (role, name, value)
// in a semantic tree of its own; Ui joins it with the layout and the interaction state into one
// plain-data snapshot. Ui infers no meaning from the look of a node, ties the semantic tree to the
// node tree only through `SemanticNode::ui_node`, and calls no OS accessibility API. See
// docs/architecture/ui.md ("Accessibility").

/// What an element is. REQUIRED: 0 is not valid.
enum class SemanticRole : std::uint8_t {
  group = 1,
  text,
  button,
  check_box,
  radio_button,
  text_field,
  slider,
  scroll_area,
  list,
  list_item,
  tab_list,
  tab,
  image,
  link,
};

/// The checked state of a check box, radio button or similar element.
enum class CheckedState : std::uint8_t {
  not_applicable = 1,
  unchecked,
  checked,
  mixed,
};

/// The expanded state of an element that can be expanded.
enum class ExpandedState : std::uint8_t {
  not_applicable = 1,
  collapsed,
  expanded,
};

/// The range of a slider-like element. Valid: all finite, `min <= current <= max`, `step >= 0`
/// (0: no step).
struct SemanticRange {
  double min;
  double max;
  double current;
  double step;
  [[nodiscard]] constexpr auto operator==(const SemanticRange &) const noexcept -> bool = default;
};

/// A text selection as byte offsets into `SemanticNode::value`, each in `[0, value.size()]`.
/// `anchor` is where the selection began and `focus` the caret; equal offsets are a caret.
struct SemanticTextSelection {
  std::uint32_t anchor;
  std::uint32_t focus;
  [[nodiscard]] constexpr auto operator==(const SemanticTextSelection &) const noexcept -> bool =
                                                                                              default;
};

/// One element of the application's semantic tree. The semantic tree is a SEPARATE array: it need
/// not have the shape of the node tree.
struct SemanticNode {
  /// The index of the parent in the semantic array (`no_parent` for a root); a parent comes
  /// before its children.
  std::uint32_t parent = no_parent;
  /// The index of the Ui node that draws this element, or `no_node`.
  std::uint32_t ui_node = no_node;
  SemanticRole role{};
  /// UTF-8 texts; empty means none.
  std::string name;
  std::string description;
  std::string value;
  CheckedState checked = CheckedState::not_applicable;
  ExpandedState expanded = ExpandedState::not_applicable;
  bool selected = false;
  bool read_only = false;
  std::optional<SemanticRange> range;
  std::optional<SemanticTextSelection> text_selection;
  /// The rectangle (physical pixels, root space) of an element without a `ui_node`; ignored when
  /// `ui_node` is set. Valid: finite, `min <= max`.
  std::optional<Rect> bounds;
};

[[nodiscard]] inline auto operator==(const SemanticNode &a, const SemanticNode &b) noexcept
    -> bool {
  const auto same_rect = [](const std::optional<Rect> &x, const std::optional<Rect> &y) {
    if (x.has_value() != y.has_value()) {
      return false;
    }
    return !x || (x->min.x == y->min.x && x->min.y == y->min.y && x->max.x == y->max.x &&
                  x->max.y == y->max.y);
  };
  return a.parent == b.parent && a.ui_node == b.ui_node && a.role == b.role && a.name == b.name &&
         a.description == b.description && a.value == b.value && a.checked == b.checked &&
         a.expanded == b.expanded && a.selected == b.selected && a.read_only == b.read_only &&
         a.range == b.range && a.text_selection == b.text_selection &&
         same_rect(a.bounds, b.bounds);
}

/// One element of the snapshot: the semantic element as given, plus what Ui adds.
struct AccessibilityNode {
  SemanticNode semantic;
  /// The visible rectangle in root space (physical pixels): the node's rectangle intersected with
  /// its clip (scroll is already in the layout), or the application's `bounds` when there is no
  /// `ui_node`. `std::nullopt`: not visible (empty clip, no area, entirely clipped away), or no
  /// bounds were given.
  std::optional<Rect> bounds;
  /// `ui_node` is the focused node of the state.
  bool focused = false;
  bool focusable = false;
  bool enabled = true;
};

[[nodiscard]] inline auto operator==(const AccessibilityNode &a, const AccessibilityNode &b) noexcept
    -> bool {
  const bool same_bounds =
      a.bounds.has_value() == b.bounds.has_value() &&
      (!a.bounds || (a.bounds->min.x == b.bounds->min.x && a.bounds->min.y == b.bounds->min.y &&
                     a.bounds->max.x == b.bounds->max.x && a.bounds->max.y == b.bounds->max.y));
  return a.semantic == b.semantic && same_bounds && a.focused == b.focused &&
         a.focusable == b.focusable && a.enabled == b.enabled;
}

/// The result of `buildAccessibilitySnapshot`: owned plain data.
struct AccessibilitySnapshot {
  /// One element per semantic node, at its index, in the semantic tree's shape.
  std::vector<AccessibilityNode> nodes;
  /// The focusable, enabled elements in `focusOrder(view)` order, as SEMANTIC indices. A Ui node
  /// without a semantic element is skipped; a Ui node named by several elements gives each of
  /// them, in ascending index.
  std::vector<std::uint32_t> focus_order;
  [[nodiscard]] auto operator==(const AccessibilitySnapshot &) const noexcept -> bool = default;
};

/// Checks a semantic array against a Ui node array of `ui_node_count` nodes: a parent is
/// `no_parent` or below the element's index (`invalid_parent`); a `ui_node` is `no_node` or below
/// the count (`node_out_of_range`); an enumeration value is 0 or not named (`invalid_option`); a
/// range is not finite, has `min > max`, `current` outside `[min, max]` or a negative step
/// (`invalid_semantic_range`); a text selection is beyond `value.size()`
/// (`invalid_text_selection`); `bounds` is not finite or has `min > max`
/// (`invalid_semantic_bounds`). An empty array is valid.
[[nodiscard]] auto validate(std::span<const SemanticNode> semantics, std::size_t ui_node_count)
    -> terreate::Result<void>;

/// Joins the semantic tree with the layout and the interaction state. Validates all three
/// (errors of `validate(view)`, `validate(state, count)` and `validate(semantics, count)`).
/// Pure: the strong guarantee, nothing retained.
[[nodiscard]] auto buildAccessibilitySnapshot(std::span<const SemanticNode> semantics,
                                              const InteractionView &view,
                                              const InteractionState &state)
    -> terreate::Result<AccessibilitySnapshot>;

} // namespace terreate::ui

#endif // TERREATE_UI_SEMANTICS_HPP
