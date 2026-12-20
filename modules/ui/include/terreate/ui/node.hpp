#ifndef TERREATE_UI_NODE_HPP
#define TERREATE_UI_NODE_HPP

#include <cstdint>
#include <limits>
#include <span>

#include <terreate/core/result.hpp>
#include <terreate/ui/types.hpp>
#include <terreate/ui/ui_error.hpp>

namespace terreate::ui {

/// The `parent` of the root (node 0), and of nothing else.
inline constexpr std::uint32_t no_parent = 0xFFFFFFFFU;

/// A `max_size` that does not limit the node.
inline constexpr Size2 unbounded_size{std::numeric_limits<float>::infinity(),
                                      std::numeric_limits<float>::infinity()};

/// How a node is placed in its parent. REQUIRED; 0 is invalid. Not read for the root.
enum class Placement : std::uint8_t {
  /// RELATIVE: the rectangle follows the parent's rectangle through `anchors` and `offsets`.
  anchored = 1,
  /// ABSOLUTE: `position` is the offset of the node's min corner from the parent's origin and
  /// `size` its size; anchors are ignored. It does not take part in a stack's flow.
  absolute,
  /// FLOW: the parent (which must be a stack) places the node: main-axis size from `size`,
  /// share of the free space from `weight`, cross axis from `cross_align`.
  flow,
};

/// Which side the horizontal values of a node refer to. REQUIRED; 0 is invalid. In `physical`
/// form the x-min side is the LEFT and the x-max side the RIGHT. In `logical` form the x-min side
/// is the START (left in `Direction::ltr`, right in `Direction::rtl`) and the x-max side the END.
/// It covers the node's anchors, offsets, absolute position and (for a stack) padding.
/// Vertical values are always top (min) and bottom (max).
enum class HorizontalMode : std::uint8_t {
  physical = 1,
  logical,
};

/// What a node does with its children. REQUIRED; 0 is invalid.
enum class Container : std::uint8_t {
  /// Children are anchored or absolute only.
  none = 1,
  /// Children with `Placement::flow` are laid out in a line (`StackOptions`).
  stack,
};

/// The direction of a stack's main axis, in physical (left/right) and logical (start/end)
/// spelling. REQUIRED; 0 is invalid. `start_to_end` runs left to right in `Direction::ltr` and
/// right to left in `Direction::rtl`. The first flow child (in array order) is at the first
/// named side.
enum class StackDirection : std::uint8_t {
  left_to_right = 1,
  right_to_left,
  start_to_end,
  end_to_start,
  top_to_bottom,
  bottom_to_top,
};

/// Where the flow children sit along the main axis when free space is left over (all weights 0,
/// or every weighted child reached its maximum). Relative to the flow direction: `start` is the
/// side of the first child. REQUIRED; 0 is invalid. When the children overflow, they start at
/// the start side whatever the alignment.
enum class MainAlign : std::uint8_t {
  start = 1,
  center,
  end,
};

/// The placement of a flow child across the main axis. REQUIRED; 0 is invalid. `stretch` fills
/// the cross extent of the stack (after `min_size`/`max_size`; a clamped node sits at the start
/// side). `center` is direction-neutral. `left`/`right`/`start`/`end` are for a VERTICAL stack
/// (the cross axis is horizontal); `top`/`bottom` are for a HORIZONTAL stack. Naming the wrong
/// axis is `UiError::invalid_option`.
enum class CrossAlign : std::uint8_t {
  stretch = 1,
  center,
  left,
  right,
  start,
  end,
  top,
  bottom,
};

/// Whether a node is a SCROLL CONTAINER and on which axes its children can be scrolled (#300 part
/// 2). REQUIRED; 0 is invalid. `none` is the neutral value that the `make*` helpers set. A scroll
/// container must have `clip_children` (`scroll_without_clip` otherwise); its children and all
/// their descendants are translated by the container's scroll offset (see docs/architecture/ui.md,
/// "Scrolling"). The horizontal axis starts at the START edge (left in `Direction::ltr`, right in
/// `Direction::rtl`).
enum class ScrollAxes : std::uint8_t {
  none = 1,
  horizontal,
  vertical,
  both,
};

/// The options of `Container::stack`. Every field is required.
struct StackOptions {
  StackDirection direction;
  MainAlign main_align;
  /// The gap between two flow children, in logical units; not negative.
  float spacing;
  /// The space inside the stack's rectangle that the flow children do not use, in logical units,
  /// in the node's `HorizontalMode`; no member is negative.
  Offsets padding;
};

/// One node of the layout tree. The application owns an array of nodes; the id of a node is its
/// index. The array is a TREE in parent-first order: node 0 is the root and has
/// `parent == no_parent`; every other node has `parent < own index`. That one rule makes a cycle
/// impossible and lets the layout run as a single forward pass. Children of a node are the nodes
/// that name it as parent, in array order.
///
/// All lengths are LOGICAL units; the results are physical pixels (`logical * content_scale`).
/// A member is read only for the placement or container that names it; the other members are not
/// read and not validated. Nothing has a default: use the `make*` helpers below (which set the
/// neutral values of the members they do not take) or name every member.
struct Node {
  /// The parent's index, or `no_parent` for the root.
  std::uint32_t parent;
  /// Not read for the root (which fills the root rectangle).
  Placement placement;
  HorizontalMode horizontal;
  Container container;
  /// The node's rectangle clips its children (the node itself is clipped only by its ancestors).
  bool clip_children;
  /// The size comes from the measure callback on the axes the placement does not fix (see
  /// docs/architecture/ui.md). Not read for the root.
  bool content_sized;
  /// `Placement::anchored`.
  Anchors anchors;
  /// `Placement::anchored`.
  Offsets offsets;
  /// `Placement::absolute`.
  Vec2 position;
  /// `Placement::absolute` and `Placement::flow` (unless `content_sized`); not negative.
  Size2 size;
  /// `Placement::flow`: the weight of the share of free space on the main axis; not negative.
  float weight;
  /// `Placement::flow`.
  CrossAlign cross_align;
  /// Applied after anchoring/sizing, every placement except the root; not negative.
  Size2 min_size;
  /// Applied after anchoring/sizing; `>= min_size`; `+infinity` is allowed (`unbounded_size`).
  Size2 max_size;
  /// `Container::stack`.
  StackOptions stack;
  /// (#300 part 2) Read for every node, the root included; appended last so that existing
  /// aggregate initializations keep their meaning, but a hand-built node must now set it (0 is
  /// invalid). The `make*` helpers set `ScrollAxes::none`.
  ScrollAxes scroll;
};

/// `node` as a scroll container on `axes`: sets `scroll` and `clip_children` (a scroll container
/// must clip). Everything else is the node's.
[[nodiscard]] constexpr auto makeScrollContainer(Node node, ScrollAxes axes) -> Node {
  node.scroll = axes;
  node.clip_children = true;
  return node;
}

/// Whether `node` is a scroll container (`scroll` is `horizontal`, `vertical` or `both`).
[[nodiscard]] constexpr auto isScrollContainer(const Node &node) noexcept -> bool {
  return node.scroll == ScrollAxes::horizontal || node.scroll == ScrollAxes::vertical ||
         node.scroll == ScrollAxes::both;
}

/// An anchored node with the neutral values for everything else: no container, no clipping, not
/// content-sized, `min_size` 0 and `max_size` unbounded.
[[nodiscard]] constexpr auto makeAnchored(std::uint32_t parent, HorizontalMode horizontal,
                                          const Anchors &anchors, const Offsets &offsets) -> Node {
  Node node{};
  node.parent = parent;
  node.placement = Placement::anchored;
  node.horizontal = horizontal;
  node.container = Container::none;
  node.anchors = anchors;
  node.offsets = offsets;
  node.cross_align = CrossAlign::stretch;
  node.scroll = ScrollAxes::none;
  node.max_size = unbounded_size;
  node.stack = {StackDirection::top_to_bottom, MainAlign::start, 0.0F, {0.0F, 0.0F, 0.0F, 0.0F}};
  return node;
}

/// An absolute node (offset `position` from the parent's origin, size `size`), neutral otherwise.
[[nodiscard]] constexpr auto makeAbsolute(std::uint32_t parent, HorizontalMode horizontal,
                                          const Vec2 &position, const Size2 &size) -> Node {
  Node node =
      makeAnchored(parent, horizontal, {{0.0F, 0.0F}, {1.0F, 1.0F}}, {0.0F, 0.0F, 0.0F, 0.0F});
  node.placement = Placement::absolute;
  node.position = position;
  node.size = size;
  return node;
}

/// A flow child of a stack (base size `size`, `weight`, `cross_align`), neutral otherwise.
[[nodiscard]] constexpr auto makeFlow(std::uint32_t parent, HorizontalMode horizontal,
                                      const Size2 &size, float weight, CrossAlign cross_align)
    -> Node {
  Node node =
      makeAnchored(parent, horizontal, {{0.0F, 0.0F}, {1.0F, 1.0F}}, {0.0F, 0.0F, 0.0F, 0.0F});
  node.placement = Placement::flow;
  node.size = size;
  node.weight = weight;
  node.cross_align = cross_align;
  return node;
}

/// Checks a whole node array: not empty, at most 2^32 - 2 nodes, node 0 is the root and no other
/// node is, every parent precedes its child (so there is no cycle), every read member is finite,
/// not negative where required, `min_size <= max_size`, every enumeration is a named value, a flow
/// child has a stack parent and a cross alignment that names the right axis. The first failure
/// is returned, with the node index in the detail text. Errors: `empty_tree`, `too_many_nodes`,
/// `invalid_parent`, `non_finite_input`, `invalid_size`, `invalid_range`, `invalid_option`, and
/// (#300 part 2) `invalid_scroll_axes` (`scroll` is 0 or not named) and `scroll_without_clip` (a
/// scroll container without `clip_children`).
/// O(n); no allocation beyond the error text.
[[nodiscard]] auto validate(std::span<const Node> nodes) -> terreate::Result<void>;

} // namespace terreate::ui

#endif // TERREATE_UI_NODE_HPP
