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

} // namespace terreate::ui::detail

#endif // TERREATE_UI_SRC_INTERACTION_INTERNAL_HPP
