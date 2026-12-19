#ifndef TERREATE_UI_LAYOUT_HPP
#define TERREATE_UI_LAYOUT_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/ui/node.hpp>
#include <terreate/ui/types.hpp>
#include <terreate/ui/ui_error.hpp>

namespace terreate::ui {

/// The direction of the root, which resolves every logical (start/end) value of the tree.
/// REQUIRED; 0 is invalid.
enum class Direction : std::uint8_t {
  ltr = 1,
  rtl,
};

/// What happens to the edges of the results. REQUIRED; 0 is invalid.
enum class SnapPolicy : std::uint8_t {
  /// Results are the exact values, rounded once to `float`.
  none = 1,
  /// Every EDGE of every rectangle (in root space) is rounded to a whole pixel with
  /// `floor(edge + 0.5)` (half up, also for negative values); sizes are the difference of the
  /// rounded edges. Two rectangles that share an edge before snapping share it after, so
  /// neighbours never gap or overlap.
  edges,
};

/// How `layout` reads the tree. Every member is required.
struct LayoutOptions {
  /// The size of the root rectangle in PHYSICAL pixels (usually the framebuffer); not negative.
  Size2 root_size_px;
  Direction direction;
  /// Physical pixels per logical unit; finite and above 0.
  float content_scale;
  SnapPolicy snap;
};

/// What the layout asks the measure callback. The callback returns the size, in PHYSICAL pixels,
/// of the content of node `node` (text, for example) when it is given `available_width_px`.
struct MeasureRequest {
  /// The node index.
  std::uint32_t node;
  /// `false`: the width is not limited and the callback returns the natural size (a text on one
  /// line, or up to its own line breaks); `available_width_px` is 0 and must be ignored.
  bool width_constrained;
  /// The width the content may use, in physical pixels. With `SnapPolicy::edges` it is rounded
  /// DOWN to a whole pixel, so a content that fits it also fits the snapped rectangle.
  float available_width_px;
};

/// A non-owning view of the application's measure callable, in the style of asset::ShaperView.
/// The callable has the signature `terreate::Result<Size2>(const MeasureRequest &)`. It must be
/// deterministic: the same node and width give the same size, and measuring at the natural width
/// gives the natural height ("height for width"). The view never owns the callable: the caller
/// keeps it alive for as long as the view is used, and the view is cheap to copy. `bind` takes a
/// non-const lvalue (a temporary or a const object is refused at compile time). An error returned
/// by the callable is returned by `layout` unchanged; an exception propagates unchanged.
class MeasureView {
private:
  using Callback = terreate::Result<Size2> (*)(const MeasureRequest &, void *);

  constexpr MeasureView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(const MeasureRequest &request, void *state) -> terreate::Result<Size2> {
    return std::invoke(*static_cast<Target *>(state), request);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: a tree with a content-sized node fails with `measure_not_bound`.
  constexpr MeasureView() noexcept = default;

  /// Binds a borrowed callable object without allocating or taking ownership.
  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_invocable_r_v<terreate::Result<Size2>, Target &, const MeasureRequest &>
  [[nodiscard]] static constexpr MeasureView bind(Target &target) noexcept {
    return MeasureView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  /// Whether a callable is bound.
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// Calls the bound callable (`measure_not_bound` when unbound).
  [[nodiscard]] auto measure(const MeasureRequest &request) const -> terreate::Result<Size2>;
};

/// The clip of a node: the intersection of the rectangles of all its clipping ancestors.
enum class ClipState : std::uint8_t {
  /// No ancestor clips: `NodeLayout::clip` is `{0, 0, 0, 0}` and means nothing.
  unclipped = 1,
  /// `NodeLayout::clip` is the effective clip rectangle (root space, positive area).
  clipped,
  /// The intersection is empty: nothing of the node or its descendants can be seen or hit.
  /// `NodeLayout::clip` is `{0, 0, 0, 0}`.
  empty,
};

/// The result for one node, in physical pixels. `layout` returns one per node, at the node's index.
struct NodeLayout {
  /// The rectangle in ROOT space: origin at the root's top-left, snapped as the options say.
  Rect rect;
  /// The same rectangle in the parent's local space (origin at the parent's top-left corner;
  /// translation only, so `rect = local_rect + parent.rect.min`). For the root it equals `rect`.
  Rect local_rect;
  /// The effective clip rectangle in root space, meaningful when `clip_state == clipped`.
  Rect clip;
  ClipState clip_state;
  /// The rectangle has a positive area and is not entirely outside the clip.
  bool visible;
  /// The measure callback was called for this node.
  bool measured;
  /// The result of the LAST measure call for this node, in physical pixels; `{0, 0}` when not
  /// `measured`.
  Size2 content_size;
};

/// Checks the options: finite values, `root_size_px` not negative, `content_scale` above 0, named
/// enumerations. Errors: `non_finite_input`, `invalid_size`, `invalid_scale`, `invalid_option`.
[[nodiscard]] auto validate(const LayoutOptions &options) -> terreate::Result<void>;

/// Checks a result array: finite coordinates, `min <= max`, a `clipped` node has a clip with a
/// positive area, an `unclipped` or `empty` node has the zero clip, `visible` is false when the
/// rectangle is empty or `clip_state` is `empty`, `content_size` is zero unless `measured`.
/// Error: `invalid_result` (with the node index), `non_finite_input`.
[[nodiscard]] auto validate(std::span<const NodeLayout> results) -> terreate::Result<void>;

/// The layout: a pure function of the node array, the options and the measure callback.
///
/// Returns one `NodeLayout` per node, at the node's index, or an error and nothing else. It
/// validates `nodes` and `options` first (`validate`), fails with `measure_not_bound` when a
/// node is content-sized and `measure` is unbound, and with `invalid_measure_result` when the
/// callback returns a negative or non-finite size. Linear in the number of nodes (plus
/// `n log n` for the weighted stacks), explicit work stack instead of recursion, no global state,
/// no thread. The library only reads `nodes`; the application decides when to call it.
[[nodiscard]] auto layout(std::span<const Node> nodes, const LayoutOptions &options,
                          MeasureView measure) -> terreate::Result<std::vector<NodeLayout>>;

/// A human-readable, deterministic text of a result array, one line per node, for debugging and
/// golden comparison (floats are written shortest round-trip, independent of the locale).
[[nodiscard]] auto dump(std::span<const NodeLayout> results) -> std::string;

} // namespace terreate::ui

#endif // TERREATE_UI_LAYOUT_HPP
