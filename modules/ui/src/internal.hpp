#ifndef TERREATE_UI_SRC_INTERNAL_HPP
#define TERREATE_UI_SRC_INTERNAL_HPP

#include <terreate/ui/input.hpp>
#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>

namespace terreate::ui::detail {

[[nodiscard]] auto isNamed(StackDirection value) noexcept -> bool;
[[nodiscard]] auto isNamed(MainAlign value) noexcept -> bool;
[[nodiscard]] auto isNamed(CrossAlign value) noexcept -> bool;
[[nodiscard]] auto isNamed(Placement value) noexcept -> bool;
[[nodiscard]] auto isNamed(HorizontalMode value) noexcept -> bool;
[[nodiscard]] auto isNamed(Container value) noexcept -> bool;
[[nodiscard]] auto isNamed(ScrollAxes value) noexcept -> bool;
[[nodiscard]] auto isNamed(PointerButton value) noexcept -> bool;
[[nodiscard]] auto isNamed(KeyAction value) noexcept -> bool;
[[nodiscard]] auto isNamed(UiKey value) noexcept -> bool;
[[nodiscard]] auto isNamed(ScrollUnit value) noexcept -> bool;
/// `true` when the main axis of the stack runs along x.
[[nodiscard]] auto isHorizontalMain(StackDirection direction) noexcept -> bool;

} // namespace terreate::ui::detail

#endif // TERREATE_UI_SRC_INTERNAL_HPP
