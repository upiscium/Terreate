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

// Accessibility (#359 part 1): the application hands Ui a SEMANTIC tree (its own array, not
// shaped like the visual tree), and Ui joins it with the layout and the interaction state into one
// plain-data snapshot. Ui infers no meaning from the looks and talks to no operating system. See
// docs/architecture/ui.md ("Accessibility (#359)").

/// What an element IS for an assistive technology. REQUIRED; 0 is invalid.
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

/// The checked state of an element. 0 is invalid.
enum class CheckedState : std::uint8_t {
  not_applicable = 1,
  unchecked,
  checked,
  mixed,
};

/// The expanded state of an element. 0 is invalid.
enum class ExpandedState : std::uint8_t {
  not_applicable = 1,
  collapsed,
  expanded,
};

/// The range of a slider-like element. Finite, `min <= current <= max`, `step` not negative
/// (0: no step).
struct SemanticRange {
  double min = 0.0;
  double max = 0.0;
  double current = 0.0;
  double step = 0.0;
  [[nodiscard]] constexpr auto operator==(const SemanticRange &) const noexcept -> bool = default;
};

/// A text selection as BYTE offsets into `SemanticNode::value`, each at most `value.size()`.
/// `anchor` is where the selection started and `focus` where it ends (the caret); they may be in
/// either order.
struct SemanticTextSelection {
  std::size_t anchor = 0;
  std::size_t focus = 0;
  [[nodiscard]] constexpr auto operator==(const SemanticTextSelection &) const noexcept
      -> bool = default;
};

/// One element of the application's semantic tree. The array is in parent-before-child order, as
/// the node array: `parent` is `no_parent` or the index of an EARLIER element. The tree need not
/// look like the Ui node tree.
struct SemanticNode {
  std::uint32_t parent = no_parent;
  /// The Ui node this element describes, or `no_node` for an element with no visual node.
  std::uint32_t ui_node = no_node;
  SemanticRole role{};
  /// UTF-8 texts; Ui does not read or check their encoding.
  std::string name;
  std::string description;
  std::string value;
  CheckedState checked = CheckedState::not_applicable;
  ExpandedState expanded = ExpandedState::not_applicable;
  bool selected = false;
  bool read_only = false;
  std::optional<SemanticRange> range;
  std::optional<SemanticTextSelection> text_selection;
  /// The rectangle (physical pixels, root space) of an element WITHOUT a `ui_node`; not read when
  /// there is one.
  std::optional<Rect> bounds;
};

/// One element of the snapshot: the application's facts, copied, plus what Ui adds.
struct AccessibilityNode {
  std::uint32_t parent = no_parent;
  std::uint32_t ui_node = no_node;
  SemanticRole role{};
  std::string name;
  std::string description;
  std::string value;
  CheckedState checked = CheckedState::not_applicable;
  ExpandedState expanded = ExpandedState::not_applicable;
  bool selected = false;
  bool read_only = false;
  std::optional<SemanticRange> range;
  std::optional<SemanticTextSelection> text_selection;
  /// With a `ui_node`: the node's rectangle in root space reduced by its clip (and moved by
  /// scrolling, which the layout already applied); empty (`std::nullopt`) when nothing of it is
  /// visible. Without one: the application's `bounds` unchanged.
  std::optional<Rect> bounds;
  /// `ui_node` is the focused node of the state.
  bool focused = false;
  /// From `NodeInteraction::focusable` (false without a `ui_node`).
  bool focusable = false;
  /// From `NodeInteraction::enabled` (true without a `ui_node`).
  bool enabled = true;
  [[nodiscard]] auto operator==(const AccessibilityNode &other) const noexcept -> bool;
};

/// The snapshot: plain owned data with value comparison. `nodes` has the shape of the semantic
/// tree (same length, order and parents).
struct AccessibilitySnapshot {
  std::vector<AccessibilityNode> nodes;
  /// `focusOrder(view)` with each Ui node replaced by the index of the semantic element that
  /// names it (the first one when several do); Ui nodes no element names are left out.
  std::vector<std::uint32_t> focus_order;
  [[nodiscard]] auto operator==(const AccessibilitySnapshot &other) const noexcept -> bool;
};

/// Checks the semantic tree against the number of Ui nodes: `parent` is `no_parent` or an earlier
/// index, `ui_node` is `no_node` or below `ui_node_count`, enumerations are named (not 0), a
/// `range` is finite with `min <= current <= max` and a `step` not negative, a `text_selection`
/// lies within `value`, a `bounds` is finite with `min <= max`. Error: `invalid_semantics`
/// (with the element index), `node_out_of_range` for an index of a Ui node.
[[nodiscard]] auto validate(std::span<const SemanticNode> semantics, std::size_t ui_node_count)
    -> terreate::Result<void>;

/// Joins the semantic tree with the layout and the interaction state. A pure function: it keeps
/// nothing, calls nothing and starts nothing. Errors: those of `validate(semantics, n)` (`n` is
/// the node count of `view`), `validate(view)` and `validate(state, n)`. The layout results are
/// not revalidated.
[[nodiscard]] auto buildAccessibilitySnapshot(std::span<const SemanticNode> semantics,
                                              const InteractionView &view,
                                              const InteractionState &state)
    -> terreate::Result<AccessibilitySnapshot>;

// Accessibility (#359 part 2): the boundary to a future operating system adapter, as DATA and
// pure functions only (no virtual interface, no callback). See docs/architecture/ui.md.

/// What changed in one element between two snapshots. 0 is invalid.
enum class AccessibilityChangeKind : std::uint8_t {
  /// The number of elements or a parent changed. When reported, it is the ONLY change.
  structure_changed = 1,
  focus_changed,
  name_changed,
  value_changed,
  /// `checked`, `expanded`, `selected`, `read_only` or `enabled` changed.
  state_changed,
  /// `bounds` changed (exact comparison, no tolerance).
  bounds_changed,
  text_selection_changed,
};

/// One change: its kind and the element index (in `after`). For `structure_changed` the index of
/// the first element that differs (the shorter length when only the count changed).
struct AccessibilityChange {
  AccessibilityChangeKind kind{};
  std::size_t index = 0;
  [[nodiscard]] constexpr auto operator==(const AccessibilityChange &) const noexcept
      -> bool = default;
};

/// The changes from `before` to `after`. Order: if the element count or any `parent` differs, a
/// single `structure_changed`. Otherwise by ascending element index and, within one element, in
/// the order focus, name, value, state, bounds, text selection. Equal snapshots give an empty list.
[[nodiscard]] auto diffAccessibilitySnapshots(const AccessibilitySnapshot &before,
                                              const AccessibilitySnapshot &after)
    -> std::vector<AccessibilityChange>;

/// What an assistive technology asks for. 0 is invalid.
enum class AccessibilityActionKind : std::uint8_t {
  focus = 1,
  activate,
  set_value,
  increment,
  decrement,
  scroll_into_view,
  set_text_selection,
};

/// A request for one element (an index of the semantic tree). `value` is read by `set_value` and
/// `selection` by `set_text_selection`.
struct AccessibilityAction {
  AccessibilityActionKind kind{};
  std::size_t element = 0;
  std::string value;
  SemanticTextSelection selection;
};

/// Who handles the request.
enum class AccessibilityActionOutcome : std::uint8_t {
  /// Ui did it (`focus`, `scroll_into_view`).
  handled_by_ui = 1,
  /// Ui did nothing: the application handles it.
  application_must_handle,
};

/// The result of `applyAccessibilityAction`. `scroll` is what `scrollIntoViewChain` returned (the
/// application stores the offsets and relayouts); empty for every other action.
struct AccessibilityActionResult {
  AccessibilityActionOutcome outcome = AccessibilityActionOutcome::application_must_handle;
  std::vector<ScrollChange> scroll;
};

/// Runs only what Ui can: `focus` calls `setFocus(state, view, ui_node, FocusReason::programmatic,
/// out_events)`; `scroll_into_view` returns `scrollIntoViewChain(view.nodes, view.layout,
/// view.scroll_offsets, ui_node, options)`. Everything else, and any element without a `ui_node`,
/// changes nothing and returns `application_must_handle`. Errors: `invalid_semantics` for an
/// element index out of range or an invalid kind, otherwise those of `setFocus` and
/// `scrollIntoViewChain`. Strong guarantee.
[[nodiscard]] auto applyAccessibilityAction(const AccessibilityAction &action,
                                            std::span<const SemanticNode> semantics,
                                            InteractionState &state, const InteractionView &view,
                                            const ScrollIntoViewOptions &options,
                                            std::vector<InteractionEvent> &out_events)
    -> terreate::Result<AccessibilityActionResult>;

} // namespace terreate::ui

#endif // TERREATE_UI_SEMANTICS_HPP
