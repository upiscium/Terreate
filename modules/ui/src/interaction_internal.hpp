#ifndef TERREATE_UI_SRC_INTERACTION_INTERNAL_HPP
#define TERREATE_UI_SRC_INTERACTION_INTERNAL_HPP

#include <terreate/ui/interaction.hpp>

namespace terreate::ui::detail {

/// Whether the visible area of the node (its rectangle intersected with its clip) contains the
/// point; both half-open.
[[nodiscard]] auto contains(const NodeLayout &node, Vec2 point) noexcept -> bool;
/// `hitTest` without the argument checks.
[[nodiscard]] auto hitUnchecked(std::span<const NodeLayout> layout,
                                std::span<const NodeInteraction> interaction, Vec2 point) noexcept
    -> HitResult;
/// The consistency checks of a state that do not depend on the node count.
[[nodiscard]] auto validateStateShape(const InteractionState &state) -> terreate::Result<void>;

[[nodiscard]] auto isNamed(CapturePolicy value) noexcept -> bool;
[[nodiscard]] auto isNamed(FocusOnPress value) noexcept -> bool;
[[nodiscard]] auto isNamed(TabWrap value) noexcept -> bool;
[[nodiscard]] auto isNamed(FocusReason value) noexcept -> bool;

// Scrolling (#300 part 2) ---------------------------------------------------------------------

/// Whether the scroll container `node` scrolls the horizontal / vertical axis.
[[nodiscard]] auto scrollsX(const Node &node) noexcept -> bool;
[[nodiscard]] auto scrollsY(const Node &node) noexcept -> bool;

/// One axis of a scroll movement. `current` is the offset in the application's array clamped to
/// `[0, max_px / scale]` (what the layout would report as the effective offset) and `next` what it
/// becomes after moving the offset by `delta_px` physical pixels (positive: towards the end of the
/// content), clamped likewise; both in logical units, computed the way the layout computes its
/// effective offset (so a stored `next` is a fixed point of both).
struct AxisMove {
  float current;
  float next;
};
struct AxisLimits {
  /// The offset in the application's array (logical units; clamped here).
  float stored_offset;
  /// The container's maximum on this axis in physical pixels, and the physical pixels per logical
  /// unit.
  float max_px;
  float scale;
};
[[nodiscard]] auto moveAxis(const AxisLimits &limits, double delta_px) -> AxisMove;
/// The same, with the new offset given in physical pixels as `target_px` (before clamping) instead
/// of a delta from the current one (a drag is absolute from where it started).
[[nodiscard]] auto moveAxisTo(const AxisLimits &limits, double target_px) -> AxisMove;

} // namespace terreate::ui::detail

#endif // TERREATE_UI_SRC_INTERACTION_INTERNAL_HPP
