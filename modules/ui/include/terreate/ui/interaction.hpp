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
  /// (#300 part 2) The application's CURRENT scroll offsets (logical units), parallel to the node
  /// array, as in `layout(nodes, options, scroll_offsets, measure)`. `processEvent` adds a wheel
  /// or drag movement to the entry of the container it scrolls, so the array must hold the offsets
  /// the application has applied so far (events applied, relayout not necessarily done). It is
  /// required (one entry per node) when a node is a scroll container, and may be empty otherwise.
  /// Last member with an empty default, so existing initializations of the first three keep
  /// compiling.
  std::span<const ScrollOffset> scroll_offsets{};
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
  /// (#300 part 2) PHYSICAL pixels that one line of a `Scrolled` event with `ScrollUnit::lines`
  /// is worth. Finite and above 0 (`invalid_scroll_option`). The application decides (for example
  /// three text lines, `3 * line_height_px`); Ui has no notion of a line.
  float lines_to_pixels;
  /// (#300 part 2) The distance in PHYSICAL pixels that the pointer must move from the press
  /// position, strictly more than which, before a press on content inside a scroll container
  /// becomes a drag. Finite and above 0 (`invalid_scroll_option`).
  float drag_threshold;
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
  /// (#300 part 2) The pointer moved past `drag_threshold` and the press became a scroll drag of
  /// an ancestor scroll container: no `pointer_up` and no `click` will follow.
  became_drag,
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
  /// (#300 part 2) The pointer position of the active press; meaningful when `pressed != no_node`.
  Vec2 press_position{0.0F, 0.0F};
  /// (#300 part 2) The scroll container that a drag is scrolling, or none. A drag follows a press
  /// that became a drag (the press itself is then over: `pressed` is none).
  std::uint32_t dragged = no_node;
  /// The button of the drag; meaningful when `dragged != no_node`.
  Button drag_button{PointerButton::primary, 0};
  /// The pointer position and the container's offset (logical) when the drag started: the offset
  /// follows `origin - (pointer - drag_pointer)` (clamped), see "Scrolling".
  Vec2 drag_pointer{0.0F, 0.0F};
  Vec2 drag_offset{0.0F, 0.0F};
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
  /// (#300 part 2) The scroll container `node` has a new offset: `scroll_offset` is the EFFECTIVE
  /// (clamped) offset in logical units, `scroll_delta` what changed (new minus old, per axis). It
  /// is never emitted with a zero delta. Ui does not write the application's offsets: the
  /// application stores `scroll_offset` and lays out again.
  scroll_changed,
  /// (#300 part 2) A press became a drag of the scroll container `node`.
  drag_started,
  /// (#300 part 2) The drag of `node` ended (release, pointer left the window, window focus lost,
  /// or the container stopped being one in `revalidate`). Every `drag_started` is paired with one
  /// (the one exception: `revalidate` drops, silently, a drag whose container no longer exists).
  drag_ended,
};

/// One interaction event: a plain value with a kind and the members that kind reads; the others
/// are zero.
struct InteractionEvent {
  InteractionEventKind kind{};
  /// The target node.
  std::uint32_t node = no_node;
  /// `pointer_down`, `pointer_up`, `click`, `pointer_moved`, `cancelled`, `drag_started`,
  /// `drag_ended`.
  Button button{};
  /// `pointer_down`, `pointer_up`, `click`, `pointer_moved`, `cancelled`, `drag_started`,
  /// `drag_ended`: the pointer, in physical pixels (`dump` prints it for the first four only, and
  /// never the modifiers).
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
  /// `scroll_changed`: the new effective offset and the applied delta, logical units.
  Vec2 scroll_offset{};
  Vec2 scroll_delta{};
};

/// Checks the options: named enumerations (`invalid_event`), and `lines_to_pixels` and
/// `drag_threshold` finite and above 0 (`invalid_scroll_option`).
[[nodiscard]] auto validate(const InteractionOptions &options) -> terreate::Result<void>;

/// Checks a view: the three arrays have the same length (`interaction_size_mismatch`), the array is
/// not empty (`empty_tree`) and the parent rule of `validate(nodes)` holds (`invalid_parent`,
/// checked here, in O(n), without the other checks of the node array). The layout results are
/// NOT revalidated (`validate(results)` is the application's to call after `layout`), except for
/// scrolling (#300 part 2): the scroll offsets are one per node when a node is a scroll container
/// (`scroll_offsets_mismatch`, `non_finite_scroll`), and a layout result agrees with its node
/// about being a scroll container and has a usable `content_scale` and `max_offset`
/// (`invalid_result`).
[[nodiscard]] auto validate(const InteractionView &view) -> terreate::Result<void>;

/// Checks a state against a node count: every index is `no_node` or below `node_count`
/// (`node_out_of_range`); a pressed node has a valid button, a captured node is the pressed one, a
/// known pointer is finite (`invalid_state`); (#300 part 2) a dragged node is `no_node` or below
/// `node_count`, and a drag has a valid button, a known pointer, finite origins and no press at the
/// same time (`invalid_state`).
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
///  - (#300 part 2) drops a drag whose container no longer exists without an event, and ends it
///    (`drag_ended`) when the node is no longer a scroll container;
///  - re-evaluates hover at the last pointer position against the new layout
///    (`hover_leave` / `hover_enter`), so a node that moved under a still pointer is noticed;
///  - drops the focus (`focus_lost`, `invalidated`) when the focused node is not focusable and
///    enabled any more.
/// In that order. Node identity is the index: when the application inserts or removes nodes in
/// the middle it must remap or reset the state itself. Strong guarantee.
[[nodiscard]] auto revalidate(InteractionState &state, const InteractionView &view,
                              std::vector<InteractionEvent> &out_events) -> terreate::Result<void>;

/// The options of `scrollIntoView`. Every member is required.
struct ScrollIntoViewOptions {
  /// A margin in LOGICAL units kept between the target and the viewport edge when the target has
  /// to move into view (not negative, finite: `invalid_scroll_option`; 0 is valid). A margin that
  /// leaves no room (twice the margin at or above the viewport size) is treated as 0 on that axis.
  float margin;
};

/// One container's new offset, as returned by `scrollIntoViewChain`.
struct ScrollChange {
  std::uint32_t node;
  ScrollOffset offset;
};

/// The offset of the scroll container `container` that brings `target`, a strict descendant of
/// it, into the container's viewport (#300 part 2). A pure function of the layout results and the
/// application's current offsets; Ui never calls it by itself, and does not call it when focus
/// moves: an application that wants the focused node visible calls it after `focus_gained` (and
/// then relays out).
///
/// Per axis, minimal movement: a target already inside the viewport (less `margin`) leaves the
/// offset alone; one that is above / left of (before) it moves to the viewport's start edge, one
/// after it to the end edge; a target LARGER than the viewport aligns whichever of its edges is
/// nearest to the matching viewport edge (the start edge on a tie). The result is clamped to
/// `[0, max_offset]`, in logical units, and is the new value for `offsets[container]` (the
/// other axis, and an axis the container does not scroll, are returned as the clamped current
/// value). `target` is positioned with the CURRENT offsets, not necessarily those of the last
/// layout, so offsets applied since then are accounted for. It uses the target's `rect` (not
/// its clip). Errors: `interaction_size_mismatch` (nodes and results differ in length),
/// `invalid_parent`, `empty_tree`, `node_out_of_range`, `not_scroll_container`,
/// `invalid_scroll_target`, `scroll_offsets_mismatch`, `non_finite_scroll`,
/// `invalid_scroll_option`.
[[nodiscard]] auto scrollIntoView(std::span<const Node> nodes, std::span<const NodeLayout> results,
                                  std::span<const ScrollOffset> offsets, std::uint32_t container,
                                  std::uint32_t target, const ScrollIntoViewOptions &options)
    -> terreate::Result<ScrollOffset>;

/// `scrollIntoView` for every scroll container that is an ancestor of `target`, returned from the
/// OUTERMOST to the INNERMOST, only those whose offset changes. The containers are handled from
/// the innermost out, each seeing the target at the position the inner ones have already moved it
/// to, so after the application stores all returned offsets and lays out, the target is inside
/// every viewport it can be (a larger-than-viewport target aligns as above). Errors as
/// `scrollIntoView` (no `not_scroll_container`; a target without scroll ancestors returns an
/// empty list).
[[nodiscard]] auto scrollIntoViewChain(std::span<const Node> nodes,
                                       std::span<const NodeLayout> results,
                                       std::span<const ScrollOffset> offsets, std::uint32_t target,
                                       const ScrollIntoViewOptions &options)
    -> terreate::Result<std::vector<ScrollChange>>;

/// A deterministic text of events, one line each (`hover_enter node=3`, ...), floats written
/// shortest round-trip, for debugging and golden comparison.
[[nodiscard]] auto dump(std::span<const InteractionEvent> events) -> std::string;

} // namespace terreate::ui

#endif // TERREATE_UI_INTERACTION_HPP
