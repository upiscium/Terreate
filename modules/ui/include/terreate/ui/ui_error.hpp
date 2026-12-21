#ifndef TERREATE_UI_UI_ERROR_HPP
#define TERREATE_UI_UI_ERROR_HPP

#include <cstdint>
#include <system_error>

namespace terreate::ui {

/// The failures that the validating and layout functions of Ui report (#299). Values start at 1;
/// new values are appended at the END (never reorder, never reuse a value), so that later parts
/// can extend the enumeration. A failed call returns the error and nothing else: no partial
/// result.
enum class UiError : std::uint8_t {
  /// A value that is read is NaN or infinite (a `max_size` of `+infinity` is the one allowed
  /// infinity: it means "unbounded").
  non_finite_input = 1,
  /// A size, minimum, maximum, spacing, padding, weight or the root size is negative.
  invalid_size,
  /// A `min_size` is above its `max_size` on an axis.
  invalid_range,
  /// `content_scale` is not above 0.
  invalid_scale,
  /// An enumeration value is 0 or not a named value, or a combination of options is not allowed
  /// (a flow child whose parent is not a stack, a cross alignment that names the wrong axis).
  invalid_option,
  /// A parent index is not valid: the root (node 0) has a parent, another node has none, or a
  /// parent index is not below the node's own index. Because every parent must come BEFORE its
  /// children in the array, a cycle (and a self parent) is always reported as this error.
  invalid_parent,
  /// The node array is empty (the root, node 0, must exist).
  empty_tree,
  /// A node is content-sized but the `MeasureView` is not bound.
  measure_not_bound,
  /// The measure callback returned a size that is negative, NaN or infinite.
  invalid_measure_result,
  /// A layout result is inconsistent (`validate` of the results).
  invalid_result,
  /// The array has more nodes than a 32-bit node index can name.
  too_many_nodes,
  /// A computed coordinate does not fit in a `float` (or, with snapping, is outside +-2^24 where
  /// whole pixels are no longer exact in a `float`).
  value_overflow,
  /// (#300) The node array, the layout results and the interaction flags do not have the same
  /// length.
  interaction_size_mismatch,
  /// (#300) A node index (in a state, or an argument) is neither `no_node` nor below the node
  /// count. After a relayout that removed nodes, `revalidate` brings the state back in range.
  node_out_of_range,
  /// (#300) An input event or an interaction option is not valid: an enumeration value is 0 or not
  /// a named value (also a focus reason or a wrap policy), a `Button` of a kind other than `other`
  /// has an index, a code point is not a
  /// Unicode scalar value.
  invalid_event,
  /// (#300) An `InteractionState` is inconsistent (a pressed node without a valid button, a
  /// captured node that is not the pressed one, a press or a hovered node while the pointer is
  /// unknown, a non-finite pointer).
  invalid_state,
  /// (#300) A point is NaN or infinite.
  non_finite_point,
  /// (#300) `setFocus` named a node that is not focusable and enabled.
  not_focusable,
  /// (#300 part 2) The scroll offsets passed with a layout or an interaction view are not one per
  /// node (the array is non-empty and not the node count, or it is empty / missing while a node is
  /// a scroll container).
  scroll_offsets_mismatch,
  /// (#300 part 2) A scroll offset of a scroll container, a scroll delta or a margin is NaN or
  /// infinite.
  non_finite_scroll,
  /// (#300 part 2) A scroll container does not set `clip_children` (a scroll container must clip
  /// its children: content scrolled out of the viewport must not be seen or hit).
  scroll_without_clip,
  /// (#300 part 2) `Node::scroll` is 0 or not a named value. (A scroll unit that is not named is
  /// `invalid_event`.)
  invalid_scroll_axes,
  /// (#300 part 2) `lines_to_pixels`, `drag_threshold` or a scroll-into-view margin is not finite
  /// and above 0 (a margin: not negative).
  invalid_scroll_option,
  /// (#300 part 2) The node named as scroll container is not one.
  not_scroll_container,
  /// (#300 part 2) The node to scroll into view is not a strict descendant of the container.
  invalid_scroll_target,
  /// (#359) A semantic range is not finite, has `min > max`, `current` outside `[min, max]` or a
  /// negative step.
  invalid_semantic_range,
  /// (#359) A semantic text selection is beyond the length of the value.
  invalid_text_selection,
  /// (#359) The bounds of a semantic node are not finite or have `min` above `max`.
  invalid_semantic_bounds,
};

/// The category of UiError codes (name "terreate.ui").
[[nodiscard]] auto ui_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a UiError.
[[nodiscard]] auto make_error_code(UiError error) noexcept -> std::error_code;

} // namespace terreate::ui

namespace std {
/// Lets UiError convert to std::error_code.
template <> struct is_error_code_enum<terreate::ui::UiError> : true_type {};
} // namespace std

#endif // TERREATE_UI_UI_ERROR_HPP
