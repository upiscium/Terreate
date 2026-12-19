#ifndef TERREATE_UI_INTERACTION_HPP
#define TERREATE_UI_INTERACTION_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/ui/input.hpp>
#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>
#include <terreate/ui/types.hpp>
#include <terreate/ui/ui_error.hpp>

namespace terreate::ui {

// Interaction (#300 part 1): hit testing, hover, press, click, pointer capture, keyboard focus and
// Tab navigation, as PURE functions over values the application owns. Ui owns no state, calls no
// callback, starts no thread and keeps nothing between calls. See docs/architecture/ui.md
// ("Interaction").

/// "No node": the value of an empty slot in `InteractionState`, `HitResult` and an event. It is
/// not a valid node index.
inline constexpr std::uint32_t no_node = 0xFFFFFFFFU;

/// What the application says about one node, in an array parallel to the node array (same length,
/// the node's index). The layout node array is not changed by interaction.
struct NodeInteraction {
  /// The node can be the TARGET of a pointer hit (hover, press, click).
  bool hit_testable;
  /// A hit inside the node's visible area is SWALLOWED even when the node is not `hit_testable`:
  /// nodes below it get nothing (a scrim, a modal backdrop). Redundant for a hit-testable node,
  /// which always swallows what is below it.
  bool blocks_input;
  /// The node can take the keyboard focus (click, Tab, `setFocus`).
  bool focusable;
  /// `false`: the node still swallows hits as `hit_testable`/`blocks_input` say, but it is never a
  /// target, never gets hover, press, click or focus events and is skipped by Tab. Not inherited:
  /// a disabled parent does not disable its children (the application sets each flag).
  bool enabled;
  [[nodiscard]] constexpr auto operator==(const NodeInteraction &) const noexcept -> bool = default;
};

/// A node that takes part in nothing: not a target, not blocking, not focusable.
inline constexpr NodeInteraction inert_node{false, false, false, true};
/// A node that is a pointer target (hover, press, click), not focusable.
inline constexpr NodeInteraction pointer_node{true, false, false, true};
/// A node that is a pointer target and takes the keyboard focus.
inline constexpr NodeInteraction focusable_node{true, false, true, true};

/// Everything interaction reads: the node array (only for `parent`), the layout results and the
/// flags, all of the SAME length. The caller keeps them alive and unchanged during the call.
struct InteractionView {
  std::span<const Node> nodes;
  std::span<const NodeLayout> layout;
  std::span<const NodeInteraction> interaction;
};

/// The result of a hit test.
struct HitResult {
  /// The topmost node (the LAST in array order) whose visible area contains the point and that is
  /// `hit_testable` or `blocks_input`; `no_node` when there is none. This is the node that
  /// swallows the hit.
  std::uint32_t node;
  /// `node` when it is `hit_testable` and `enabled`: the target of pointer events. `no_node` when
  /// nothing was hit, or the hit was swallowed by a disabled node or by a pure blocker.
  std::uint32_t target;
};

/// Whether a pointer press captures the pointer. REQUIRED; 0 is invalid.
enum class CapturePolicy : std::uint8_t {
  /// No capture: the release goes to whatever is under the pointer.
  none = 1,
  /// A press captures the pointer for the pressed node until the release or a cancel: the release
  /// always goes to the captured node.
  automatic_while_pressed,
};

/// Whether a press moves the keyboard focus. REQUIRED; 0 is invalid.
enum class FocusOnPress : std::uint8_t {
  never = 1,
  /// A PRIMARY press focuses the nearest focusable and enabled ancestor-or-self of the pressed
  /// node; a primary press on nothing, or on a node without such an ancestor, clears the focus
  /// (a press swallowed by a disabled node or a blocker leaves it as it is).
  primary_press,
};

/// What Tab does at the first or last focusable node. REQUIRED; 0 is invalid.
enum class TabWrap : std::uint8_t {
  /// Tab at the last goes to the first; Shift+Tab at the first goes to the last.
  wrap = 1,
  /// Focus does not move past the ends.
  stop,
};

/// The options of `processEvent`. Every member is required; there are no defaults.
struct InteractionOptions {
  CapturePolicy capture;
  FocusOnPress focus_on_press;
  TabWrap tab_wrap;
};

/// Why focus changed. REQUIRED; 0 is invalid.
enum class FocusReason : std::uint8_t {
  pointer = 1,
  navigation_next,
  navigation_previous,
  /// `setFocus` by the application.
  programmatic,
  /// The focused node was disabled, not focusable any more or removed (`revalidate`).
  invalidated,
};

/// Why a press ended without a release on its node.
enum class CancelReason : std::uint8_t {
  pointer_left = 1,
  window_focus_lost,
  /// No capture, and the button was released over another node or over nothing.
  released_elsewhere,
  /// The pressed node was disabled, not hit-testable or removed (`revalidate`).
  invalidated,
};

/// The value that Ui keeps for the application: the application owns exactly one per input
/// context (a window), passes it to every call and copies it as it likes. Indices refer to the
/// node array the arguments describe; `no_node` is "none". The default value is the valid initial
/// state (nothing hovered, pressed, captured or focused, no pointer known).
struct InteractionState {
  /// The node under the pointer (the hit TARGET), or none.
  std::uint32_t hovered = no_node;
  /// The node of the active press, or none. At most one press is active.
  std::uint32_t pressed = no_node;
  /// The button of the active press; meaningful only when `pressed != no_node`.
  Button pressed_button{PointerButton::primary, 0};
  /// The node that has the pointer captured: `pressed` while a press is active under
  /// `CapturePolicy::automatic_while_pressed`, else none.
  std::uint32_t captured = no_node;
  /// The node that has the keyboard focus, or none. The application owns this value and may set
  /// it with `setFocus`.
  std::uint32_t focused = no_node;
  /// The last pointer position (physical pixels, root space); meaningful when `pointer_known`.
  Vec2 pointer{0.0F, 0.0F};
  /// A `PointerMoved` was seen since the pointer last left the window.
  bool pointer_known = false;
};

/// What an interaction event is. Each is delivered to ONE node (no bubbling: a node that wants its
/// ancestors told walks `Node::parent`).
enum class InteractionEventKind : std::uint8_t {
  /// The pointer is now over `node` (a target).
  hover_enter = 1,
  /// The pointer is no longer over `node`.
  hover_leave,
  /// `button` went down on `node`.
  pointer_down,
  /// `button` went up: on the captured node, or without capture on the node under the pointer.
  pointer_up,
  /// `button` was pressed and released on `node`, and the pointer is over `node` at the release.
  click,
  /// The pointer moved while `button` is down on `node` (the pressed node): a drag.
  pointer_moved,
  /// `node` has the pointer captured.
  capture_began,
  /// The capture of `node` ended (after its `pointer_up` or `cancelled`).
  capture_ended,
  /// `node` has the keyboard focus (`focus_reason`).
  focus_gained,
  /// `node` lost the keyboard focus (`focus_reason` is that of the change).
  focus_lost,
  /// A key event for the focused node; `key_*`, `scancode` and `raw_modifiers` are the input's
  /// opaque values.
  key_forwarded,
  /// A code point for the focused node.
  text_forwarded,
  /// The press of `button` on `node` ended without `pointer_up` on it (`cancel_reason`).
  cancelled,
};

/// One interaction event: a plain value with a kind and the members that kind reads; the others
/// are zero.
struct InteractionEvent {
  InteractionEventKind kind{};
  /// The target node.
  std::uint32_t node = no_node;
  /// `pointer_down`, `pointer_up`, `click`, `pointer_moved`, `cancelled`.
  Button button{};
  /// `pointer_down`, `pointer_up`, `click`, `pointer_moved`, `cancelled`: the pointer, in physical
  /// pixels (`dump` prints it for the first four only, and never the modifiers).
  Vec2 position{};
  /// `pointer_down`, `pointer_up`, `click`: the modifiers of the input that caused it.
  Modifiers modifiers{};
  /// `focus_gained`, `focus_lost`.
  FocusReason focus_reason{};
  /// `cancelled`.
  CancelReason cancel_reason{};
  /// `key_forwarded`.
  KeyAction key_action{};
  std::int32_t key_code = 0;
  std::int32_t scancode = 0;
  std::int32_t raw_modifiers = 0;
  /// `text_forwarded`.
  char32_t code_point = 0;
};

/// Checks the options: named enumerations. Error: `invalid_event`.
[[nodiscard]] auto validate(const InteractionOptions &options) -> terreate::Result<void>;

/// Checks a view: the three arrays have the same length (`interaction_size_mismatch`), the array is
/// not empty (`empty_tree`) and the parent rule of `validate(nodes)` holds (`invalid_parent`,
/// checked here, in O(n), without the other checks of the node array). The layout results are
/// NOT revalidated (`validate(results)` is the application's to call after `layout`).
[[nodiscard]] auto validate(const InteractionView &view) -> terreate::Result<void>;

/// Checks a state against a node count: every index is `no_node` or below `node_count`
/// (`node_out_of_range`); a pressed node has a valid button, a captured node is the pressed one, a
/// known pointer is finite (`invalid_state`).
[[nodiscard]] auto validate(const InteractionState &state, std::size_t node_count)
    -> terreate::Result<void>;

/// The hit test. The topmost node (a LATER node is ABOVE an earlier one: a child above its parent,
/// a later sibling above an earlier one; this is array order, not tree order) whose visible area
/// contains `point`, among the nodes that are `hit_testable` or `blocks_input`, wins. The visible
/// area is `rect` intersected with `clip` (`rect` alone when `unclipped`; nothing when the clip
/// state is `empty`). Rectangles are HALF-OPEN: `[min, max)` on both axes, so a point on a shared
/// edge belongs to the node on the max side. `point` is in physical pixels in root space; integer
/// coordinates are pixel corners, so the pixel in column `i` and row `j` is hit by `(i + 0.5, j +
/// 0.5)`. Linear in the node count (a backward scan that stops at the first hit; no acceleration
/// structure), no allocation. Errors: `interaction_size_mismatch`, `non_finite_point`.
[[nodiscard]] auto hitTest(std::span<const NodeLayout> layout,
                           std::span<const NodeInteraction> interaction, Vec2 point)
    -> terreate::Result<HitResult>;

/// The nearest ancestor-or-self of `node` that is focusable and enabled, or `no_node`. O(depth).
/// Errors: those of `validate(view)`, `node_out_of_range`.
[[nodiscard]] auto nearestFocusable(const InteractionView &view, std::uint32_t node)
    -> terreate::Result<std::uint32_t>;

/// The focus order: the nodes that are focusable and enabled, in DEPTH-FIRST PRE-ORDER of the tree
/// (a node, then its subtree, the children of a node in array order; computed from the parent
/// array, so it differs from array order when the children of a node are not contiguous). O(n),
/// one allocation of three index arrays plus the result.
[[nodiscard]] auto focusOrder(const InteractionView &view)
    -> terreate::Result<std::vector<std::uint32_t>>;

/// Applies ONE input event: updates `state` and APPENDS the resulting interaction events to
/// `out_events` (it never reads, clears or reorders what is there). A pure function of its
/// arguments: no callback, no global state, no thread. STRONG GUARANTEE: on any failure (an error
/// or an allocation failure) `state` and `out_events` are as they were, and nothing partial is
/// written. Errors: those of `validate(view)`, `validate(options)`, `validate(state, n)` and
/// `validate(event)`. The exact rules are in docs/architecture/ui.md.
[[nodiscard]] auto processEvent(InteractionState &state, const InteractionView &view,
                                const InteractionOptions &options, const InputEvent &event,
                                std::vector<InteractionEvent> &out_events)
    -> terreate::Result<void>;

/// Gives the focus to `node` (`no_node` clears it): appends `focus_lost` for the old node and
/// `focus_gained` for the new one, nothing when it does not change. `node` must be focusable and
/// enabled (`not_focusable`) or `no_node`. Strong guarantee, as `processEvent`.
[[nodiscard]] auto setFocus(InteractionState &state, const InteractionView &view,
                            std::uint32_t node, FocusReason reason,
                            std::vector<InteractionEvent> &out_events) -> terreate::Result<void>;

/// Moves the focus to the next / previous node of `focusOrder` after the focused one (from none:
/// the first / the last). At an end, `TabWrap::wrap` goes round and `stop` leaves the focus.
/// Appends `focus_lost` and `focus_gained` when the focus changes (reasons `navigation_next`,
/// `navigation_previous`). Strong guarantee. This is what Tab and Shift+Tab call.
[[nodiscard]] auto focusNext(InteractionState &state, const InteractionView &view, TabWrap wrap,
                             std::vector<InteractionEvent> &out_events) -> terreate::Result<void>;
[[nodiscard]] auto focusPrevious(InteractionState &state, const InteractionView &view, TabWrap wrap,
                                 std::vector<InteractionEvent> &out_events)
    -> terreate::Result<void>;

/// Brings the state back in line with a changed tree, layout or flags. The application calls it
/// AFTER every relayout or flag change and BEFORE the next `processEvent` (a state with an index
/// at or beyond the node count is `node_out_of_range` for `processEvent`). It
///  - drops, silently, every index at or beyond the node count (a node that no longer exists gets
///    no event);
///  - cancels the press (`cancelled`, `invalidated`, then `capture_ended`) when the pressed node
///    is not `hit_testable` and `enabled` any more;
///  - re-evaluates hover at the last pointer position against the new layout
///    (`hover_leave` / `hover_enter`), so a node that moved under a still pointer is noticed;
///  - drops the focus (`focus_lost`, `invalidated`) when the focused node is not focusable and
///    enabled any more.
/// In that order. Node identity is the index: when the application inserts or removes nodes in
/// the middle it must remap or reset the state itself. Strong guarantee.
[[nodiscard]] auto revalidate(InteractionState &state, const InteractionView &view,
                              std::vector<InteractionEvent> &out_events) -> terreate::Result<void>;

/// A deterministic text of events, one line each (`hover_enter node=3`, ...), floats written
/// shortest round-trip, for debugging and golden comparison.
[[nodiscard]] auto dump(std::span<const InteractionEvent> events) -> std::string;

} // namespace terreate::ui

#endif // TERREATE_UI_INTERACTION_HPP
