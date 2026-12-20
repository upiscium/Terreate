// The layout pass of Ui (#299): anchored, absolute and stack placement, min/max, direction,
// content scale, edge snapping and clip metadata. Arithmetic is binary64 with a single rounding
// to float at the end (the target is built with -ffp-contract=off). No recursion: parents precede
// their children in the array, so one forward pass places every node.
#include <terreate/ui/layout.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "make_error.hpp"

namespace terreate::ui {
namespace {

using detail::makeError;
using Status = terreate::Result<void>;

constexpr double infinity = std::numeric_limits<double>::infinity();
/// Whole pixels are exact in a float up to 2^24.
constexpr double max_snapped = 16777216.0;

#define TERREATE_UI_CHECK(expr)                                                                    \
  do {                                                                                             \
    if (auto terreate_ui_status = (expr); !terreate_ui_status) {                                   \
      return std::unexpected(std::move(terreate_ui_status).error());                               \
    }                                                                                              \
  } while (false)

struct Box {
  double x0 = 0.0;
  double y0 = 0.0;
  double x1 = 0.0;
  double y1 = 0.0;
};

struct Dim {
  double w = 0.0;
  double h = 0.0;
};

double clampTo(double value, double low, double high) {
  return std::min(std::max(value, low), high);
}

/// One flow child while its stack is being solved.
struct FlowItem {
  std::uint32_t node = 0;
  double main = 0.0; // base main size clamped to min/max, then the final main size
  double max_main = 0.0;
  double weight = 0.0;
  double cross = 0.0; // the final cross extent
  Dim natural{};
  bool has_natural = false;
};

class Layouter {
public:
  Layouter(std::span<const Node> nodes, const LayoutOptions &options,
           std::span<const ScrollOffset> scroll_offsets, MeasureView measure)
      : nodes_(nodes), scroll_offsets_(scroll_offsets),
        scale_(static_cast<double>(options.content_scale)), scale_f_(options.content_scale),
        rtl_(options.direction == Direction::rtl), snap_(options.snap == SnapPolicy::edges),
        measure_(measure), root_size_(options.root_size_px) {}

  auto run() -> terreate::Result<std::vector<NodeLayout>>;

private:
  // Content measurement ---------------------------------------------------------------------
  auto measureNode(std::uint32_t node, bool constrained, double width) -> terreate::Result<Dim>;

  // Placement -------------------------------------------------------------------------------
  void setBoxX(std::uint32_t node, const Box &parent, bool mirror, double lo, double end);
  auto placeAnchored(std::uint32_t node, const Box &parent) -> Status;
  auto placeAbsolute(std::uint32_t node, const Box &parent) -> Status;
  auto placeStack(std::uint32_t node) -> Status;

  [[nodiscard]] bool mirrored(const Node &node) const {
    return rtl_ && node.horizontal == HorizontalMode::logical;
  }
  [[nodiscard]] double minW(const Node &n) const {
    return static_cast<double>(n.min_size.width) * scale_;
  }
  [[nodiscard]] double minH(const Node &n) const {
    return static_cast<double>(n.min_size.height) * scale_;
  }
  [[nodiscard]] double maxW(const Node &n) const {
    return static_cast<double>(n.max_size.width) * scale_;
  }
  [[nodiscard]] double maxH(const Node &n) const {
    return static_cast<double>(n.max_size.height) * scale_;
  }

  // Scrolling (#300 part 2) -----------------------------------------------------------------
  auto applyScroll(std::uint32_t node) -> Status;

  auto finalize() -> terreate::Result<std::vector<NodeLayout>>;

  std::span<const Node> nodes_;
  std::span<const ScrollOffset> scroll_offsets_;
  double scale_;
  float scale_f_;
  bool rtl_;
  bool snap_;
  MeasureView measure_;
  Size2 root_size_;

  std::vector<Box> box_;
  std::vector<ScrollInfo> scroll_;
  std::vector<Size2> content_;
  std::vector<std::uint8_t> measured_;
  std::vector<std::uint32_t> child_begin_;
  std::vector<std::uint32_t> child_list_;
  std::vector<FlowItem> flow_;
  std::vector<std::uint32_t> order_;
  std::vector<double> suffix_;
};

auto Layouter::measureNode(std::uint32_t node, bool constrained, double width)
    -> terreate::Result<Dim> {
  MeasureRequest request{node, constrained, 0.0F};
  if (constrained) {
    const double available = snap_ ? std::floor(width) : width;
    if (!std::isfinite(available) || std::fabs(available) > static_cast<double>(FLT_MAX)) {
      return std::unexpected(makeError(UiError::value_overflow, "ui::layout",
                                       "node " + std::to_string(node) +
                                           ": the available width does not fit in a float"));
    }
    request.available_width_px = static_cast<float>(available);
  }
  auto result = measure_.measure(request);
  if (!result) {
    return std::unexpected(std::move(result).error());
  }
  const Size2 size = *result;
  if (!std::isfinite(size.width) || !std::isfinite(size.height) || size.width < 0.0F ||
      size.height < 0.0F) {
    return std::unexpected(makeError(UiError::invalid_measure_result, "ui::layout",
                                     "node " + std::to_string(node) +
                                         ": the measure callback returned a negative or "
                                         "non-finite size"));
  }
  content_[node] = size;
  measured_[node] = 1;
  return Dim{static_cast<double>(size.width), static_cast<double>(size.height)};
}

/// Sets the x edges of `node` from its extent `[lo, end]` measured from the x-min side of
/// `parent` (the left edge, or in a mirrored node the right edge).
void Layouter::setBoxX(std::uint32_t node, const Box &parent, bool mirror, double lo, double end) {
  Box &box = box_[node];
  if (mirror) {
    box.x0 = parent.x1 - end;
    box.x1 = parent.x1 - lo;
  } else {
    box.x0 = parent.x0 + lo;
    box.x1 = parent.x0 + end;
  }
}

/// Resolves one anchored axis. The extent is `max(hi - lo, 0)` clamped to `[min_e, max_e]`; the
/// min-side edge `lo` stays; the max-side edge is `hi` exactly when nothing changed it, so two
/// nodes that name the same edge get the same bits.
struct Axis {
  double lo;
  double end;
};
struct Limits {
  double min;
  double max;
};
Axis resolveAxis(const Axis &edges, const Limits &limits) {
  const double extent = std::max(edges.end - edges.lo, 0.0);
  const double clamped = clampTo(extent, limits.min, limits.max);
  const double end = (clamped == extent && edges.end >= edges.lo) ? edges.end : edges.lo + clamped;
  return {edges.lo, end};
}

auto Layouter::placeAnchored(std::uint32_t index, const Box &parent) -> Status {
  const Node &node = nodes_[index];
  const double pw = parent.x1 - parent.x0;
  const double ph = parent.y1 - parent.y0;
  const double lo_x = pw * static_cast<double>(node.anchors.min.x) +
                      static_cast<double>(node.offsets.min_x) * scale_;
  const double hi_x = pw * static_cast<double>(node.anchors.max.x) +
                      static_cast<double>(node.offsets.max_x) * scale_;
  const double lo_y = ph * static_cast<double>(node.anchors.min.y) +
                      static_cast<double>(node.offsets.min_y) * scale_;
  const double hi_y = ph * static_cast<double>(node.anchors.max.y) +
                      static_cast<double>(node.offsets.max_y) * scale_;
  const bool stretch_x = node.anchors.min.x != node.anchors.max.x;
  const bool stretch_y = node.anchors.min.y != node.anchors.max.y;

  Axis ax{};
  Axis ay{};
  if (node.content_sized) {
    Dim content{};
    if (stretch_x) {
      ax = resolveAxis({lo_x, hi_x}, {minW(node), maxW(node)});
      auto measured = measureNode(index, true, ax.end - ax.lo);
      if (!measured) {
        return std::unexpected(std::move(measured).error());
      }
      content = *measured;
    } else {
      auto measured = measureNode(index, false, 0.0);
      if (!measured) {
        return std::unexpected(std::move(measured).error());
      }
      content = *measured;
      const double w = clampTo(content.w, minW(node), maxW(node));
      if (w != content.w) {
        auto again = measureNode(index, true, w);
        if (!again) {
          return std::unexpected(std::move(again).error());
        }
        content = *again;
      }
      ax = {lo_x, lo_x + w};
    }
    if (stretch_y) {
      ay = resolveAxis({lo_y, hi_y}, {minH(node), maxH(node)});
    } else {
      ay = {lo_y, lo_y + clampTo(content.h, minH(node), maxH(node))};
    }
  } else {
    ax = resolveAxis({lo_x, hi_x}, {minW(node), maxW(node)});
    ay = resolveAxis({lo_y, hi_y}, {minH(node), maxH(node)});
  }
  setBoxX(index, parent, mirrored(node), ax.lo, ax.end);
  box_[index].y0 = parent.y0 + ay.lo;
  box_[index].y1 = parent.y0 + ay.end;
  return {};
}

auto Layouter::placeAbsolute(std::uint32_t index, const Box &parent) -> Status {
  const Node &node = nodes_[index];
  const double lo_x = static_cast<double>(node.position.x) * scale_;
  const double lo_y = static_cast<double>(node.position.y) * scale_;
  double w = 0.0;
  double h = 0.0;
  if (node.content_sized) {
    auto measured = measureNode(index, false, 0.0);
    if (!measured) {
      return std::unexpected(std::move(measured).error());
    }
    Dim content = *measured;
    w = clampTo(content.w, minW(node), maxW(node));
    if (w != content.w) {
      auto again = measureNode(index, true, w);
      if (!again) {
        return std::unexpected(std::move(again).error());
      }
      content = *again;
    }
    h = clampTo(content.h, minH(node), maxH(node));
  } else {
    w = clampTo(static_cast<double>(node.size.width) * scale_, minW(node), maxW(node));
    h = clampTo(static_cast<double>(node.size.height) * scale_, minH(node), maxH(node));
  }
  setBoxX(index, parent, mirrored(node), lo_x, lo_x + w);
  box_[index].y0 = parent.y0 + lo_y;
  box_[index].y1 = parent.y0 + (lo_y + h);
  return {};
}

auto Layouter::placeStack(std::uint32_t index) -> Status {
  const Node &container = nodes_[index];
  const Box parent = box_[index];
  const StackOptions &options = container.stack;
  const bool horizontal_main = detail::isHorizontalMain(options.direction);
  bool forward = true;
  switch (options.direction) {
  case StackDirection::left_to_right:
  case StackDirection::top_to_bottom:
    forward = true;
    break;
  case StackDirection::right_to_left:
  case StackDirection::bottom_to_top:
    forward = false;
    break;
  case StackDirection::start_to_end:
    forward = !rtl_;
    break;
  case StackDirection::end_to_start:
    forward = rtl_;
    break;
  }

  // The content box: the stack's rectangle inside its padding.
  const bool pad_mirrored = mirrored(container);
  const double pad_left =
      static_cast<double>(pad_mirrored ? options.padding.max_x : options.padding.min_x) * scale_;
  const double pad_right =
      static_cast<double>(pad_mirrored ? options.padding.min_x : options.padding.max_x) * scale_;
  const double pad_top = static_cast<double>(options.padding.min_y) * scale_;
  const double pad_bottom = static_cast<double>(options.padding.max_y) * scale_;
  const double content_w = std::max((parent.x1 - parent.x0) - (pad_left + pad_right), 0.0);
  const double content_h = std::max((parent.y1 - parent.y0) - (pad_top + pad_bottom), 0.0);
  const double cx0 = std::min(parent.x0 + pad_left, parent.x1);
  const double cx1 = cx0 + content_w;
  const double cy0 = std::min(parent.y0 + pad_top, parent.y1);
  const double cy1 = cy0 + content_h;
  const double main_len = horizontal_main ? content_w : content_h;
  const double cross_len = horizontal_main ? content_h : content_w;
  const double c_main0 = horizontal_main ? cx0 : cy0;
  const double c_main1 = horizontal_main ? cx1 : cy1;
  const double c_cross0 = horizontal_main ? cy0 : cx0;
  const double c_cross1 = horizontal_main ? cy1 : cx1;
  const double spacing = static_cast<double>(options.spacing) * scale_;

  flow_.clear();
  for (std::uint32_t c = child_begin_[index]; c < child_begin_[index + 1]; ++c) {
    const std::uint32_t child = child_list_[c];
    const Node &node = nodes_[child];
    if (node.placement == Placement::anchored) {
      TERREATE_UI_CHECK(placeAnchored(child, parent));
      continue;
    }
    if (node.placement == Placement::absolute) {
      TERREATE_UI_CHECK(placeAbsolute(child, parent));
      continue;
    }
    FlowItem item;
    item.node = child;
    item.weight = static_cast<double>(node.weight);
    if (horizontal_main) {
      double base = static_cast<double>(node.size.width) * scale_;
      if (node.content_sized) {
        auto measured = measureNode(child, false, 0.0);
        if (!measured) {
          return std::unexpected(std::move(measured).error());
        }
        item.natural = *measured;
        item.has_natural = true;
        base = item.natural.w;
      }
      item.main = clampTo(base, minW(node), maxW(node));
      item.max_main = maxW(node);
    } else {
      double width = 0.0;
      if (node.cross_align == CrossAlign::stretch) {
        width = clampTo(content_w, minW(node), maxW(node));
      } else if (node.content_sized) {
        auto measured = measureNode(child, false, 0.0);
        if (!measured) {
          return std::unexpected(std::move(measured).error());
        }
        item.natural = *measured;
        item.has_natural = true;
        width = clampTo(item.natural.w, minW(node), maxW(node));
      } else {
        width = clampTo(static_cast<double>(node.size.width) * scale_, minW(node), maxW(node));
      }
      item.cross = width;
      double height = static_cast<double>(node.size.height) * scale_;
      if (node.content_sized) {
        if (!(item.has_natural && width == item.natural.w)) {
          auto measured = measureNode(child, true, width);
          if (!measured) {
            return std::unexpected(std::move(measured).error());
          }
          item.natural = *measured;
          item.has_natural = true;
        }
        height = item.natural.h;
      }
      item.main = clampTo(height, minH(node), maxH(node));
      item.max_main = maxH(node);
    }
    flow_.push_back(item);
  }

  // Distribute the free space of the main axis.
  const std::size_t count = flow_.size();
  double leftover = 0.0;
  bool consumed = false;
  std::size_t last_grower = 0;
  if (count > 0) {
    double used = 0.0;
    for (const FlowItem &item : flow_) {
      used += item.main;
    }
    const double gaps = spacing * static_cast<double>(count - 1);
    const double free_space = main_len - used - gaps;
    if (free_space > 0.0) {
      order_.clear();
      for (std::size_t k = 0; k < count; ++k) {
        if (flow_[k].weight > 0.0) {
          order_.push_back(static_cast<std::uint32_t>(k));
        }
      }
      if (order_.empty()) {
        leftover = free_space;
      } else {
        // Water filling: a weighted child stops growing at its maximum. Sorting by the growth
        // per unit weight at which that happens (ties by index) makes one pass enough.
        auto ratio = [&](std::uint32_t k) {
          return (flow_[k].max_main - flow_[k].main) / flow_[k].weight;
        };
        std::stable_sort(order_.begin(), order_.end(),
                         [&](std::uint32_t a, std::uint32_t b) { return ratio(a) < ratio(b); });
        suffix_.assign(order_.size() + 1, 0.0);
        for (std::size_t q = order_.size(); q > 0; --q) {
          suffix_[q - 1] = suffix_[q] + flow_[order_[q - 1]].weight;
        }
        double remaining = free_space;
        std::size_t q = 0;
        for (; q < order_.size(); ++q) {
          FlowItem &item = flow_[order_[q]];
          const double level = std::max(remaining, 0.0) / suffix_[q];
          if (ratio(order_[q]) <= level) {
            const double cap = item.max_main - item.main;
            item.main = item.max_main;
            remaining -= cap;
          } else {
            break;
          }
        }
        if (q < order_.size()) {
          const double level = std::max(remaining, 0.0) / suffix_[q];
          for (std::size_t r = q; r < order_.size(); ++r) {
            FlowItem &item = flow_[order_[r]];
            item.main += item.weight * level;
            last_grower = std::max<std::size_t>(last_grower, order_[r]);
          }
          consumed = true;
        } else {
          leftover = std::max(remaining, 0.0);
        }
      }
    }
    // Absorb the rounding error of the shares in the last growing child so that the line ends
    // exactly where the content box ends.
    if (consumed) {
      double end = 0.0;
      for (std::size_t k = 0; k < count; ++k) {
        end = (k == 0 ? 0.0 : end + spacing) + flow_[k].main;
      }
      const double error = main_len - end;
      if (error != 0.0) {
        FlowItem &item = flow_[last_grower];
        item.main = std::min(item.main + error, item.max_main);
      }
    }
  }

  double shift = 0.0;
  if (leftover > 0.0) {
    if (options.main_align == MainAlign::center) {
      shift = leftover / 2.0;
    } else if (options.main_align == MainAlign::end) {
      shift = leftover;
    }
  }

  double cursor = shift;
  for (std::size_t k = 0; k < count; ++k) {
    FlowItem &item = flow_[k];
    const Node &node = nodes_[item.node];
    const double pos = cursor;
    const double end = pos + item.main;
    cursor = end + spacing;

    // The cross extent.
    double cross = item.cross;
    if (horizontal_main) {
      double height = static_cast<double>(node.size.height) * scale_;
      if (node.content_sized) {
        if (!(item.has_natural && item.main == item.natural.w)) {
          auto measured = measureNode(item.node, true, item.main);
          if (!measured) {
            return std::unexpected(std::move(measured).error());
          }
          item.natural = *measured;
          item.has_natural = true;
        }
        height = item.natural.h;
      }
      if (node.cross_align == CrossAlign::stretch) {
        height = content_h;
      }
      cross = clampTo(height, minH(node), maxH(node));
    }

    // Main edges: shared bits between neighbours (end of one is the position of the next).
    double lo_main = 0.0;
    double hi_main = 0.0;
    if (forward) {
      lo_main = c_main0 + pos;
      hi_main = c_main0 + end;
      if (end == main_len || (consumed && k + 1 == count)) {
        hi_main = c_main1;
      }
    } else {
      hi_main = c_main1 - pos;
      lo_main = c_main1 - end;
      if (end == main_len || (consumed && k + 1 == count)) {
        lo_main = c_main0;
      }
    }

    // Cross edges.
    double lo_cross = c_cross0;
    double hi_cross = c_cross0 + cross;
    const bool cross_is_x = !horizontal_main;
    CrossAlign align = node.cross_align;
    if (align == CrossAlign::stretch) {
      align = cross_is_x ? CrossAlign::start : CrossAlign::top;
    }
    if (align == CrossAlign::start) {
      align = rtl_ ? CrossAlign::right : CrossAlign::left;
    } else if (align == CrossAlign::end) {
      align = rtl_ ? CrossAlign::left : CrossAlign::right;
    }
    switch (align) {
    case CrossAlign::left:
    case CrossAlign::top:
    case CrossAlign::stretch:
    case CrossAlign::start:
    case CrossAlign::end:
      break;
    case CrossAlign::right:
    case CrossAlign::bottom:
      hi_cross = c_cross1;
      lo_cross = c_cross1 - cross;
      break;
    case CrossAlign::center:
      lo_cross = c_cross0 + (cross_len - cross) / 2.0;
      hi_cross = lo_cross + cross;
      break;
    }

    Box &box = box_[item.node];
    if (horizontal_main) {
      box.x0 = lo_main;
      box.x1 = hi_main;
      box.y0 = lo_cross;
      box.y1 = hi_cross;
    } else {
      box.x0 = lo_cross;
      box.x1 = hi_cross;
      box.y0 = lo_main;
      box.y1 = hi_main;
    }
  }
  return {};
}

auto Layouter::run() -> terreate::Result<std::vector<NodeLayout>> {
  const std::size_t count = nodes_.size();
  box_.assign(count, Box{});
  content_.assign(count, Size2{0.0F, 0.0F});
  measured_.assign(count, 0);
  scroll_.assign(count, ScrollInfo{});
  for (std::size_t i = 0; i < count; ++i) {
    if (isScrollContainer(nodes_[i])) {
      scroll_[i].container = true;
      scroll_[i].reversed_x = rtl_;
      scroll_[i].content_scale = scale_f_;
    }
  }

  // Children lists by counting sort: the children of a node in array order.
  child_begin_.assign(count + 1, 0);
  bool needs_measure = false;
  for (std::size_t i = 0; i < count; ++i) {
    if (i > 0) {
      ++child_begin_[nodes_[i].parent + 1];
      needs_measure = needs_measure || nodes_[i].content_sized;
    }
  }
  if (needs_measure && !measure_) {
    return std::unexpected(makeError(UiError::measure_not_bound, "ui::layout",
                                     "a node is content_sized but the MeasureView is unbound"));
  }
  for (std::size_t i = 0; i < count; ++i) {
    child_begin_[i + 1] += child_begin_[i];
  }
  child_list_.assign(count > 0 ? count - 1 : 0, 0);
  {
    std::vector<std::uint32_t> fill(child_begin_.begin(), child_begin_.end() - 1);
    for (std::size_t i = 1; i < count; ++i) {
      child_list_[fill[nodes_[i].parent]++] = static_cast<std::uint32_t>(i);
    }
  }

  box_[0] =
      Box{0.0, 0.0, static_cast<double>(root_size_.width), static_cast<double>(root_size_.height)};
  for (std::size_t i = 0; i < count; ++i) {
    const Node &node = nodes_[i];
    if (child_begin_[i] == child_begin_[i + 1]) {
      continue;
    }
    const auto index = static_cast<std::uint32_t>(i);
    if (node.container == Container::stack) {
      TERREATE_UI_CHECK(placeStack(index));
    } else {
      const Box parent = box_[i];
      for (std::uint32_t c = child_begin_[i]; c < child_begin_[i + 1]; ++c) {
        const std::uint32_t child = child_list_[c];
        if (nodes_[child].placement == Placement::anchored) {
          TERREATE_UI_CHECK(placeAnchored(child, parent));
        } else {
          TERREATE_UI_CHECK(placeAbsolute(child, parent));
        }
      }
    }
    if (scroll_[i].container) {
      TERREATE_UI_CHECK(applyScroll(index));
    }
  }
  return finalize();
}

bool positiveArea(const Rect &r) { return r.max.x > r.min.x && r.max.y > r.min.y; }

auto toFloat(double value) -> std::optional<float> {
  if (!std::isfinite(value) || std::fabs(value) > static_cast<double>(FLT_MAX)) {
    return std::nullopt;
  }
  return static_cast<float>(value);
}

/// Scrolls the children of the scroll container `index`, which have just been placed (their
/// descendants are not placed yet, so shifting the children's boxes moves the whole subtrees).
/// Everything is binary64 until the reported values are rounded to float; the shift that is
/// applied is the REPORTED (float) physical offset, so the result and the report agree exactly.
auto Layouter::applyScroll(std::uint32_t index) -> Status {
  const Node &node = nodes_[index];
  const Box parent = box_[index];
  const double viewport_w = parent.x1 - parent.x0;
  const double viewport_h = parent.y1 - parent.y0;

  // The union of the children's rectangles, before scrolling (root space, binary64).
  double min_x = infinity;
  double max_x = -infinity;
  double min_y = infinity;
  double max_y = -infinity;
  for (std::uint32_t c = child_begin_[index]; c < child_begin_[index + 1]; ++c) {
    const Box &b = box_[child_list_[c]];
    min_x = std::min(min_x, b.x0);
    max_x = std::max(max_x, b.x1);
    min_y = std::min(min_y, b.y0);
    max_y = std::max(max_y, b.y1);
  }
  // A stack keeps its END padding after the last child (the start padding is already in the
  // children's positions).
  double pad_end_x = 0.0;
  double pad_end_y = 0.0;
  if (node.container == Container::stack) {
    const bool pad_mirrored = mirrored(node);
    const double pad_left =
        static_cast<double>(pad_mirrored ? node.stack.padding.max_x : node.stack.padding.min_x) *
        scale_;
    const double pad_right =
        static_cast<double>(pad_mirrored ? node.stack.padding.min_x : node.stack.padding.max_x) *
        scale_;
    pad_end_x = rtl_ ? pad_left : pad_right;
    pad_end_y = static_cast<double>(node.stack.padding.max_y) * scale_;
  }
  const double content_w = std::max(rtl_ ? parent.x1 - min_x : max_x - parent.x0, 0.0) + pad_end_x;
  const double content_h = std::max(max_y - parent.y0, 0.0) + pad_end_y;

  const bool scroll_x = node.scroll == ScrollAxes::horizontal || node.scroll == ScrollAxes::both;
  const bool scroll_y = node.scroll == ScrollAxes::vertical || node.scroll == ScrollAxes::both;
  const double max_x_off = scroll_x ? std::max(content_w - viewport_w, 0.0) : 0.0;
  const double max_y_off = scroll_y ? std::max(content_h - viewport_h, 0.0) : 0.0;

  const auto content_fw = toFloat(content_w);
  const auto content_fh = toFloat(content_h);
  const auto max_fx = toFloat(max_x_off);
  const auto max_fy = toFloat(max_y_off);
  if (!content_fw || !content_fh || !max_fx || !max_fy) {
    return std::unexpected(
        makeError(UiError::value_overflow, "ui::layout",
                  "node " + std::to_string(index) + ": the content size does not fit in a float"));
  }

  // The effective offset: the request (logical) in physical pixels, clamped to [0, max]; the
  // logical value is what the application stores back, and the physical value is derived from it
  // (and never above max), so applying the stored value again changes nothing.
  const ScrollOffset request =
      scroll_offsets_.empty() ? ScrollOffset{0.0F, 0.0F} : scroll_offsets_[index];
  struct Axis1 {
    float logical = 0.0F;
    float px = 0.0F;
  };
  const auto effective = [&](bool enabled, float requested, float max_f) -> std::optional<Axis1> {
    Axis1 out;
    if (!enabled || !(max_f > 0.0F)) {
      return out;
    }
    double px = clampTo(static_cast<double>(requested) * scale_, 0.0, static_cast<double>(max_f));
    if (!(px > 0.0)) {
      px = 0.0;
    }
    const double logical = px / scale_;
    const auto logical_f = toFloat(logical);
    if (!logical_f) {
      return std::nullopt;
    }
    out.logical = *logical_f;
    const auto px_f = toFloat(static_cast<double>(out.logical) * scale_);
    if (!px_f) {
      return std::nullopt;
    }
    out.px = std::min(*px_f, max_f);
    return out;
  };
  const auto ex = effective(scroll_x, request.x, *max_fx);
  const auto ey = effective(scroll_y, request.y, *max_fy);
  if (!ex || !ey) {
    return std::unexpected(
        makeError(UiError::value_overflow, "ui::layout",
                  "node " + std::to_string(index) + ": the scroll offset does not fit in a float"));
  }

  ScrollInfo &info = scroll_[index];
  info.content_size = Size2{*content_fw, *content_fh};
  info.max_offset = Vec2{*max_fx, *max_fy};
  info.offset_px = Vec2{ex->px, ey->px};
  info.offset = Vec2{ex->logical, ey->logical};

  const double shift_x = rtl_ ? static_cast<double>(ex->px) : -static_cast<double>(ex->px);
  const double shift_y = -static_cast<double>(ey->px);
  if (shift_x != 0.0 || shift_y != 0.0) {
    for (std::uint32_t c = child_begin_[index]; c < child_begin_[index + 1]; ++c) {
      Box &b = box_[child_list_[c]];
      b.x0 += shift_x;
      b.x1 += shift_x;
      b.y0 += shift_y;
      b.y1 += shift_y;
    }
  }
  return {};
}

auto Layouter::finalize() -> terreate::Result<std::vector<NodeLayout>> {
  const std::size_t count = nodes_.size();
  std::vector<NodeLayout> out(count);
  std::vector<Box> edges(count); // the values the results are made of (snapped or not)
  for (std::size_t i = 0; i < count; ++i) {
    Box b = box_[i];
    if (snap_) {
      b.x0 = std::floor(b.x0 + 0.5);
      b.y0 = std::floor(b.y0 + 0.5);
      b.x1 = std::floor(b.x1 + 0.5);
      b.y1 = std::floor(b.y1 + 0.5);
      for (const double v : {b.x0, b.y0, b.x1, b.y1}) {
        if (!std::isfinite(v) || std::fabs(v) > max_snapped) {
          return std::unexpected(
              makeError(UiError::value_overflow, "ui::layout",
                        "node " + std::to_string(i) + ": a snapped edge is outside +-2^24 pixels"));
        }
      }
    }
    edges[i] = b;
    NodeLayout &r = out[i];
    const Box origin = i == 0 ? Box{} : edges[nodes_[i].parent];
    const Box ideal_origin = i == 0 ? Box{} : box_[nodes_[i].parent];
    const double lx0 = snap_ ? b.x0 - origin.x0 : b.x0 - ideal_origin.x0;
    const double ly0 = snap_ ? b.y0 - origin.y0 : b.y0 - ideal_origin.y0;
    const double lx1 = snap_ ? b.x1 - origin.x0 : b.x1 - ideal_origin.x0;
    const double ly1 = snap_ ? b.y1 - origin.y0 : b.y1 - ideal_origin.y0;
    float v[8]{};
    const double values[8] = {b.x0, b.y0, b.x1, b.y1, lx0, ly0, lx1, ly1};
    for (int k = 0; k < 8; ++k) {
      const auto f = toFloat(values[k]);
      if (!f) {
        return std::unexpected(
            makeError(UiError::value_overflow, "ui::layout",
                      "node " + std::to_string(i) + ": a coordinate does not fit in a float"));
      }
      v[k] = *f;
    }
    r.rect = Rect{{v[0], v[1]}, {v[2], v[3]}};
    r.local_rect = Rect{{v[4], v[5]}, {v[6], v[7]}};
    r.clip = Rect{{0.0F, 0.0F}, {0.0F, 0.0F}};
    r.clip_state = ClipState::unclipped;
    r.measured = measured_[i] != 0;
    r.content_size = content_[i];
    r.scroll = scroll_[i];
  }

  for (std::size_t i = 0; i < count; ++i) {
    NodeLayout &r = out[i];
    if (i > 0) {
      const std::size_t p = nodes_[i].parent;
      const NodeLayout &parent = out[p];
      ClipState state = parent.clip_state;
      Rect clip = parent.clip;
      if (state != ClipState::empty && nodes_[p].clip_children) {
        Rect cut = parent.rect;
        if (state == ClipState::clipped) {
          cut = Rect{{std::max(cut.min.x, clip.min.x), std::max(cut.min.y, clip.min.y)},
                     {std::min(cut.max.x, clip.max.x), std::min(cut.max.y, clip.max.y)}};
        }
        if (positiveArea(cut)) {
          state = ClipState::clipped;
          clip = cut;
        } else {
          state = ClipState::empty;
          clip = Rect{{0.0F, 0.0F}, {0.0F, 0.0F}};
        }
      }
      r.clip_state = state;
      r.clip = clip;
    }
    bool visible = positiveArea(r.rect);
    if (visible && r.clip_state == ClipState::empty) {
      visible = false;
    }
    if (visible && r.clip_state == ClipState::clipped) {
      const Rect seen{{std::max(r.rect.min.x, r.clip.min.x), std::max(r.rect.min.y, r.clip.min.y)},
                      {std::min(r.rect.max.x, r.clip.max.x), std::min(r.rect.max.y, r.clip.max.y)}};
      visible = positiveArea(seen);
    }
    r.visible = visible;
  }
  return out;
}

} // namespace

auto validate(std::span<const Node> nodes, std::span<const ScrollOffset> scroll_offsets)
    -> terreate::Result<void> {
  constexpr const char *op = "ui::validate(scroll offsets)";
  bool any = false;
  for (const Node &node : nodes) {
    any = any || isScrollContainer(node);
  }
  if (scroll_offsets.empty() ? any : scroll_offsets.size() != nodes.size()) {
    return std::unexpected(makeError(
        UiError::scroll_offsets_mismatch, op,
        "scroll offsets " + std::to_string(scroll_offsets.size()) + ", nodes " +
            std::to_string(nodes.size()) +
            (scroll_offsets.empty() ? " (a scroll container needs an offset array)" : "")));
  }
  for (std::size_t i = 0; i < scroll_offsets.size() && i < nodes.size(); ++i) {
    if (isScrollContainer(nodes[i]) &&
        (!std::isfinite(scroll_offsets[i].x) || !std::isfinite(scroll_offsets[i].y))) {
      return std::unexpected(
          makeError(UiError::non_finite_scroll, op,
                    "node " + std::to_string(i) + ": the scroll offset is NaN or infinite"));
    }
  }
  return {};
}

auto layout(std::span<const Node> nodes, const LayoutOptions &options,
            std::span<const ScrollOffset> scroll_offsets, MeasureView measure)
    -> terreate::Result<std::vector<NodeLayout>> {
  if (auto status = validate(options); !status) {
    return std::unexpected(std::move(status).error());
  }
  if (auto status = validate(nodes); !status) {
    return std::unexpected(std::move(status).error());
  }
  if (auto status = validate(nodes, scroll_offsets); !status) {
    return std::unexpected(std::move(status).error());
  }
  Layouter layouter(nodes, options, scroll_offsets, measure);
  return layouter.run();
}

auto layout(std::span<const Node> nodes, const LayoutOptions &options, MeasureView measure)
    -> terreate::Result<std::vector<NodeLayout>> {
  return layout(nodes, options, std::span<const ScrollOffset>{}, measure);
}

} // namespace terreate::ui
