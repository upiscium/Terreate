// The scroll helpers of Ui (#300 part 2): the arithmetic that wheel and drag scrolling share with
// the layout, and `scrollIntoView`. Pure functions of values the application owns.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <terreate/ui/interaction.hpp>

#include "interaction_internal.hpp"
#include "make_error.hpp"

namespace terreate::ui {
namespace detail {

auto scrollsX(const Node &node) noexcept -> bool {
  return node.scroll == ScrollAxes::horizontal || node.scroll == ScrollAxes::both;
}
auto scrollsY(const Node &node) noexcept -> bool {
  return node.scroll == ScrollAxes::vertical || node.scroll == ScrollAxes::both;
}

auto moveAxisTo(const AxisLimits &limits, double target_px) -> AxisMove {
  if (!(limits.max_px > 0.0F)) {
    return {0.0F, 0.0F};
  }
  const double scale_d = static_cast<double>(limits.scale);
  const double max_d = static_cast<double>(limits.max_px);
  double current_px =
      std::min(std::max(static_cast<double>(limits.stored_offset) * scale_d, 0.0), max_d);
  if (!(current_px > 0.0)) {
    current_px = 0.0;
  }
  double next_px = std::min(std::max(target_px, 0.0), max_d);
  if (!(next_px > 0.0)) {
    next_px = 0.0;
  }
  return {static_cast<float>(current_px / scale_d), static_cast<float>(next_px / scale_d)};
}

auto moveAxis(const AxisLimits &limits, double delta_px) -> AxisMove {
  if (!(limits.max_px > 0.0F)) {
    return {0.0F, 0.0F};
  }
  const double scale_d = static_cast<double>(limits.scale);
  const double current_px =
      std::min(std::max(static_cast<double>(limits.stored_offset) * scale_d, 0.0),
               static_cast<double>(limits.max_px));
  return moveAxisTo(limits, current_px + delta_px);
}

} // namespace detail

namespace {

using detail::makeError;

constexpr const char *op_one = "ui::scrollIntoView";
constexpr const char *op_chain = "ui::scrollIntoViewChain";

/// The checks both entry points share.
auto checkInputs(std::span<const Node> nodes, std::span<const NodeLayout> results,
                 std::span<const ScrollOffset> offsets, const ScrollIntoViewOptions &options,
                 const char *op) -> terreate::Result<void> {
  if (results.size() != nodes.size()) {
    return std::unexpected(makeError(UiError::interaction_size_mismatch, op,
                                     "nodes " + std::to_string(nodes.size()) + ", layout " +
                                         std::to_string(results.size())));
  }
  if (nodes.empty()) {
    return std::unexpected(makeError(UiError::empty_tree, op, "the node array is empty"));
  }
  if (nodes[0].parent != no_parent) {
    return std::unexpected(makeError(UiError::invalid_parent, op, "node 0 has a parent"));
  }
  for (std::size_t i = 1; i < nodes.size(); ++i) {
    if (nodes[i].parent >= i) {
      return std::unexpected(
          makeError(UiError::invalid_parent, op,
                    "node " + std::to_string(i) + ": the parent does not precede the node"));
    }
  }
  if (auto ok = validate(nodes, offsets); !ok) {
    return ok;
  }
  if (!std::isfinite(options.margin)) {
    return std::unexpected(
        makeError(UiError::non_finite_scroll, op, "the margin is NaN or infinite"));
  }
  if (options.margin < 0.0F) {
    return std::unexpected(makeError(UiError::invalid_scroll_option, op, "the margin is negative"));
  }
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    if (results[i].scroll.container != isScrollContainer(nodes[i])) {
      return std::unexpected(
          makeError(UiError::invalid_result, op,
                    "node " + std::to_string(i) + ": the layout result disagrees with the node"));
    }
    // The same scroll-state check as the interaction view: a scale of 0 or a non-finite maximum
    // would otherwise give NaN offsets without an error.
    const ScrollInfo &info = results[i].scroll;
    if (info.container && (!std::isfinite(info.content_scale) || !(info.content_scale > 0.0F) ||
                           !std::isfinite(info.max_offset.x) || !std::isfinite(info.max_offset.y) ||
                           info.max_offset.x < 0.0F || info.max_offset.y < 0.0F)) {
      return std::unexpected(makeError(
          UiError::invalid_result, op,
          "node " + std::to_string(i) + ": the scroll state of the layout result is not usable"));
    }
  }
  return {};
}

struct Pair {
  double x;
  double y;
};

struct Span {
  double lo;
  double hi;
};
struct MoveRequest {
  Span view;
  Span target;
  double margin;
};

/// The movement of the VIEW (screen direction, positive: right / down) that brings the target
/// span into the view span shrunk by the margin.
auto needMove(const MoveRequest &request) -> double {
  double lo = request.view.lo + request.margin;
  double hi = request.view.hi - request.margin;
  if (hi <= lo) {
    // No room for the margin: ignore it on this axis.
    lo = request.view.lo;
    hi = request.view.hi;
  }
  const Span t = request.target;
  if (t.hi - t.lo > hi - lo) {
    const double to_start = t.lo - lo;
    const double to_end = t.hi - hi;
    return std::fabs(to_start) <= std::fabs(to_end) ? to_start : to_end;
  }
  if (t.lo < lo) {
    return t.lo - lo;
  }
  if (t.hi > hi) {
    return t.hi - hi;
  }
  return 0.0;
}

struct Solver {
  std::span<const Node> nodes;
  std::span<const NodeLayout> results;
  std::span<const ScrollOffset> offsets;
  double margin_logical;
  std::vector<std::uint32_t> chain; // the scroll-container ancestors of the target, outer first
  std::vector<Pair> off_px;         // the offsets the solver currently holds (clamped, physical)

  std::uint32_t target_node = no_node; // the node to bring into view

  void init(std::uint32_t target) {
    target_node = target;
    chain.clear();
    for (std::uint32_t v = nodes[target].parent; v != no_node; v = nodes[v].parent) {
      if (isScrollContainer(nodes[v])) {
        chain.push_back(v);
      }
    }
    std::reverse(chain.begin(), chain.end());
    off_px.clear();
    for (const std::uint32_t c : chain) {
      const ScrollInfo &info = results[c].scroll;
      const double scale = static_cast<double>(info.content_scale);
      const ScrollOffset stored = offsets[c];
      const auto clampPx = [&](float value, float max_px) {
        const double px = std::min(std::max(static_cast<double>(value) * scale, 0.0),
                                   static_cast<double>(max_px));
        return px > 0.0 ? px : 0.0;
      };
      off_px.push_back(
          {clampPx(stored.x, info.max_offset.x), clampPx(stored.y, info.max_offset.y)});
    }
  }

  /// How far container `chain[k]`'s children are displaced on screen from where the layout put
  /// them, because the held offset differs from the one the layout applied.
  [[nodiscard]] auto shiftOf(std::size_t k) const -> Pair {
    const ScrollInfo &info = results[chain[k]].scroll;
    const double dx = off_px[k].x - static_cast<double>(info.offset_px.x);
    const double dy = off_px[k].y - static_cast<double>(info.offset_px.y);
    return {info.reversed_x ? dx : -dx, -dy};
  }

  /// Moves container `chain[k]` so that `target` is in its viewport. Returns whether it moved.
  void solve(std::size_t k) {
    Pair target_shift{0.0, 0.0};
    for (std::size_t j = 0; j < chain.size(); ++j) {
      const Pair s = shiftOf(j);
      target_shift.x += s.x;
      target_shift.y += s.y;
    }
    Pair view_shift{0.0, 0.0};
    for (std::size_t j = 0; j < k; ++j) {
      const Pair s = shiftOf(j);
      view_shift.x += s.x;
      view_shift.y += s.y;
    }
    const std::uint32_t c = chain[k];
    const Rect &view = results[c].rect;
    const Rect &tgt = results[target_node].rect;
    const ScrollInfo &info = results[c].scroll;
    const double margin =
        static_cast<double>(margin_logical) * static_cast<double>(info.content_scale);
    const double move_x = detail::scrollsX(nodes[c])
                              ? needMove({{static_cast<double>(view.min.x) + view_shift.x,
                                           static_cast<double>(view.max.x) + view_shift.x},
                                          {static_cast<double>(tgt.min.x) + target_shift.x,
                                           static_cast<double>(tgt.max.x) + target_shift.x},
                                          margin})
                              : 0.0;
    const double move_y = detail::scrollsY(nodes[c])
                              ? needMove({{static_cast<double>(view.min.y) + view_shift.y,
                                           static_cast<double>(view.max.y) + view_shift.y},
                                          {static_cast<double>(tgt.min.y) + target_shift.y,
                                           static_cast<double>(tgt.max.y) + target_shift.y},
                                          margin})
                              : 0.0;
    // The view moving right is an offset moving up in rtl (offset 0 is the right edge).
    const double change_x = info.reversed_x ? -move_x : move_x;
    off_px[k].x =
        std::min(std::max(off_px[k].x + change_x, 0.0), static_cast<double>(info.max_offset.x));
    off_px[k].y =
        std::min(std::max(off_px[k].y + move_y, 0.0), static_cast<double>(info.max_offset.y));
  }

  /// The held offset of `chain[k]` in logical units, and whether it differs from the stored one.
  [[nodiscard]] auto result(std::size_t k, bool &changed) const -> ScrollOffset {
    const std::uint32_t c = chain[k];
    const ScrollInfo &info = results[c].scroll;
    const auto x =
        detail::moveAxisTo({offsets[c].x, info.max_offset.x, info.content_scale}, off_px[k].x);
    const auto y =
        detail::moveAxisTo({offsets[c].y, info.max_offset.y, info.content_scale}, off_px[k].y);
    changed = x.next != x.current || y.next != y.current;
    return ScrollOffset{x.next, y.next};
  }
};

} // namespace

auto scrollIntoView(std::span<const Node> nodes, std::span<const NodeLayout> results,
                    std::span<const ScrollOffset> offsets, std::uint32_t container,
                    std::uint32_t target, const ScrollIntoViewOptions &options)
    -> terreate::Result<ScrollOffset> {
  if (auto ok = checkInputs(nodes, results, offsets, options, op_one); !ok) {
    return std::unexpected(ok.error());
  }
  if (container >= nodes.size() || target >= nodes.size()) {
    return std::unexpected(makeError(UiError::node_out_of_range, op_one,
                                     "container " + std::to_string(container) + ", target " +
                                         std::to_string(target) + " of " +
                                         std::to_string(nodes.size())));
  }
  if (!isScrollContainer(nodes[container])) {
    return std::unexpected(
        makeError(UiError::not_scroll_container, op_one,
                  "node " + std::to_string(container) + " is not a scroll container"));
  }
  Solver solver{nodes, results, offsets, static_cast<double>(options.margin), {}, {}};
  solver.init(target);
  const auto found = std::find(solver.chain.begin(), solver.chain.end(), container);
  if (found == solver.chain.end()) {
    return std::unexpected(makeError(UiError::invalid_scroll_target, op_one,
                                     "node " + std::to_string(target) +
                                         " is not a descendant of node " +
                                         std::to_string(container)));
  }
  const auto k = static_cast<std::size_t>(found - solver.chain.begin());
  solver.solve(k);
  bool changed = false;
  return solver.result(k, changed);
}

auto scrollIntoViewChain(std::span<const Node> nodes, std::span<const NodeLayout> results,
                         std::span<const ScrollOffset> offsets, std::uint32_t target,
                         const ScrollIntoViewOptions &options)
    -> terreate::Result<std::vector<ScrollChange>> {
  if (auto ok = checkInputs(nodes, results, offsets, options, op_chain); !ok) {
    return std::unexpected(ok.error());
  }
  if (target >= nodes.size()) {
    return std::unexpected(
        makeError(UiError::node_out_of_range, op_chain,
                  "target " + std::to_string(target) + " of " + std::to_string(nodes.size())));
  }
  Solver solver{nodes, results, offsets, static_cast<double>(options.margin), {}, {}};
  solver.init(target);
  for (std::size_t k = solver.chain.size(); k-- > 0;) {
    solver.solve(k);
  }
  std::vector<ScrollChange> out;
  for (std::size_t k = 0; k < solver.chain.size(); ++k) {
    bool changed = false;
    const ScrollOffset offset = solver.result(k, changed);
    if (changed) {
      out.push_back(ScrollChange{solver.chain[k], offset});
    }
  }
  return out;
}

} // namespace terreate::ui
