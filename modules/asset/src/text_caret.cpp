// #298 part 2 / #301: caret and selection mapping (text_caret.hpp). One internal table of cluster
// boxes (the visual x range of every cluster on every line) serves all the functions.
#include <terreate/asset/text_caret.hpp>

#include "text_layout_core.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <expected>
#include <vector>

namespace terreate::asset {
namespace {

constexpr const char *kOperation = "text_caret";

auto fail(TextShapeError error, const std::string &detail) -> std::unexpected<Error> {
  return detail::layoutFail(error, kOperation, detail);
}

auto badLayout(const std::string &detail) -> std::unexpected<Error> {
  return fail(TextShapeError::invalid_text_layout, detail);
}

// The visual x range of one cluster on one line, in pixels.
struct Box {
  std::uint32_t begin = 0; // text_begin of the cluster
  std::uint32_t end = 0;   // text_end of the cluster
  double left = 0.0;
  double right = 0.0;
  std::uint8_t level = 0;

  // The edge where the cluster starts in logical order.
  [[nodiscard]] auto leading() const noexcept -> double { return (level & 1U) != 0 ? right : left; }
  // The edge where the cluster ends in logical order.
  [[nodiscard]] auto trailing() const noexcept -> double {
    return (level & 1U) != 0 ? left : right;
  }
};

struct LineMap {
  std::vector<Box> boxes{}; // visual order
  double top = 0.0;
  double bottom = 0.0;
};

struct Mapping {
  std::vector<std::uint32_t> boundaries{}; // ascending, unique; the last is the end of the text
  std::vector<LineMap> lines{};
};

auto boundariesOf(const std::vector<ShapedCluster> &clusters) -> std::vector<std::uint32_t> {
  std::vector<std::uint32_t> out;
  out.reserve(clusters.size() + 1);
  std::uint32_t end = 0;
  for (const ShapedCluster &cluster : clusters) {
    out.push_back(cluster.text_begin);
    end = std::max(end, cluster.text_end);
  }
  out.push_back(end);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

auto isBoundary(const std::vector<std::uint32_t> &boundaries, std::uint32_t offset) -> bool {
  return std::binary_search(boundaries.begin(), boundaries.end(), offset);
}

auto checkOffset(const std::vector<std::uint32_t> &boundaries, std::uint32_t offset,
                 const char *name) -> terreate::Result<void> {
  if (isBoundary(boundaries, offset))
    return {};
  const std::string what = std::string(name) + " " + detail::str(offset);
  if (offset > boundaries.back())
    return fail(TextShapeError::invalid_caret_offset,
                what + " is above the end of the text (" + detail::str(boundaries.back()) + ")");
  return fail(TextShapeError::invalid_caret_offset, what + " is not a cluster boundary");
}

auto toFloat(double value) -> terreate::Result<float> {
  const auto narrowed = static_cast<float>(value);
  if (!std::isfinite(narrowed))
    return fail(TextShapeError::size_overflow, "a position does not fit float");
  return narrowed;
}

auto buildMapping(const ShapeResult &shaped, const BidiTextLayout &layout)
    -> terreate::Result<Mapping> {
  const auto clusters = buildClusters(shaped);
  if (!clusters)
    return std::unexpected(clusters.error());
  Mapping mapping;
  mapping.boundaries = boundariesOf(*clusters);

  std::vector<std::uint32_t> cluster_of(shaped.glyphs.size(), 0);
  for (std::size_t c = 0; c < clusters->size(); ++c)
    for (std::uint32_t g = (*clusters)[c].glyph_begin; g < (*clusters)[c].glyph_end; ++g)
      cluster_of[g] = static_cast<std::uint32_t>(c);

  if (!std::isfinite(layout.em_pixels) || !(layout.em_pixels > 0.0F))
    return badLayout("layout.em_pixels is not finite and above 0");
  const double em = static_cast<double>(layout.em_pixels);

  mapping.lines.reserve(layout.lines.size());
  for (std::size_t l = 0; l < layout.lines.size(); ++l) {
    const BidiLine &line = layout.lines[l];
    const std::string at = "line " + detail::str(l) + ": ";
    if (!std::isfinite(line.x_offset_px) || !std::isfinite(line.baseline_y_px) ||
        !std::isfinite(line.ascent_px) || !std::isfinite(line.descent_px))
      return badLayout(at + "a value is not finite");
    LineMap map;
    map.top = static_cast<double>(line.baseline_y_px) - static_cast<double>(line.ascent_px);
    map.bottom = static_cast<double>(line.baseline_y_px) + static_cast<double>(line.descent_px);
    std::optional<std::uint32_t> current;
    for (const LineSegment &segment : line.segments) {
      if (segment.run >= shaped.runs.size() || segment.glyph_begin >= segment.glyph_end ||
          segment.glyph_end > shaped.glyphs.size() || !std::isfinite(segment.x_px))
        return badLayout(at + "a segment does not fit the shape result");
      const double per_unit = em / static_cast<double>(shaped.runs[segment.run].units.units_per_em);
      if (!std::isfinite(per_unit))
        return badLayout(at + "a run has no font units");
      double x = static_cast<double>(line.x_offset_px) + static_cast<double>(segment.x_px);
      current.reset();
      for (std::uint32_t g = segment.glyph_begin; g < segment.glyph_end; ++g) {
        const std::uint32_t cluster = cluster_of[g];
        if (!current || *current != cluster) {
          current = cluster;
          Box box;
          box.begin = (*clusters)[cluster].text_begin;
          box.end = (*clusters)[cluster].text_end;
          box.left = x;
          box.right = x;
          box.level = segment.level;
          map.boxes.push_back(box);
        }
        x += static_cast<double>(shaped.glyphs[g].x_advance) * per_unit;
        map.boxes.back().right = x;
      }
    }
    mapping.lines.push_back(std::move(map));
  }
  return mapping;
}

} // namespace

auto caretRect(const ShapeResult &shaped, const BidiTextLayout &layout, std::uint32_t offset,
               CaretAffinity affinity) -> terreate::Result<CaretRect> {
  const auto mapping = buildMapping(shaped, layout);
  if (!mapping)
    return std::unexpected(mapping.error());
  if (const auto checked = checkOffset(mapping->boundaries, offset, "offset"); !checked)
    return std::unexpected(checked.error());
  if (affinity != CaretAffinity::upstream && affinity != CaretAffinity::downstream)
    return fail(TextShapeError::invalid_policy, "the affinity is not an enumerator");

  struct Found {
    std::size_t line;
    const Box *box;
  };
  std::optional<Found> before; // the cluster that ends at the offset
  std::optional<Found> after;  // the cluster that begins at the offset
  for (std::size_t l = 0; l < mapping->lines.size(); ++l)
    for (const Box &box : mapping->lines[l].boxes) {
      if (box.end == offset && !before)
        before = Found{l, &box};
      if (box.begin == offset && !after)
        after = Found{l, &box};
    }
  const bool use_before = affinity == CaretAffinity::upstream ? before.has_value()
                                                              : !after.has_value();
  const std::optional<Found> &chosen = use_before ? before : after;
  if (!chosen.has_value())
    return badLayout("no line shows offset " + detail::str(offset));
  const LineMap &line = mapping->lines[chosen->line];
  const double x = use_before ? chosen->box->trailing() : chosen->box->leading();
  const auto fx = toFloat(x);
  const auto ftop = toFloat(line.top);
  const auto fbottom = toFloat(line.bottom);
  if (!fx || !ftop || !fbottom)
    return std::unexpected(!fx ? fx.error() : !ftop ? ftop.error() : fbottom.error());
  return CaretRect{static_cast<std::uint32_t>(chosen->line), *fx, *ftop, *fbottom};
}

auto hitTestText(const ShapeResult &shaped, const BidiTextLayout &layout, float x_px, float y_px)
    -> terreate::Result<TextHit> {
  if (!std::isfinite(x_px) || !std::isfinite(y_px))
    return badLayout("the point is not finite");
  const auto mapping = buildMapping(shaped, layout);
  if (!mapping)
    return std::unexpected(mapping.error());
  if (mapping->lines.empty() || mapping->lines.front().boxes.empty())
    return badLayout("the layout has no line");

  std::size_t line_index = 0;
  for (std::size_t l = 0; l < mapping->lines.size(); ++l)
    if (mapping->lines[l].top <= static_cast<double>(y_px))
      line_index = l;
  const LineMap &line = mapping->lines[line_index];
  if (line.boxes.empty())
    return badLayout("line " + detail::str(line_index) + " has no cluster");

  const double x = static_cast<double>(x_px);
  bool have = false;
  double best_distance = 0.0;
  TextHit best;
  best.line = static_cast<std::uint32_t>(line_index);
  const auto consider = [&](std::uint32_t offset, CaretAffinity affinity, double at) {
    const double distance = std::abs(at - x);
    const bool better =
        !have || distance < best_distance ||
        (distance == best_distance &&
         (offset < best.offset || (offset == best.offset && affinity == CaretAffinity::downstream &&
                                   best.affinity == CaretAffinity::upstream)));
    if (better) {
      have = true;
      best_distance = distance;
      best.offset = offset;
      best.affinity = affinity;
    }
  };
  for (const Box &box : line.boxes) {
    consider(box.begin, CaretAffinity::downstream, box.leading());
    consider(box.end, CaretAffinity::upstream, box.trailing());
  }
  return best;
}

auto selectionRects(const ShapeResult &shaped, const BidiTextLayout &layout, std::uint32_t begin,
                    std::uint32_t end) -> terreate::Result<std::vector<SelectionRect>> {
  const auto mapping = buildMapping(shaped, layout);
  if (!mapping)
    return std::unexpected(mapping.error());
  if (const auto checked = checkOffset(mapping->boundaries, begin, "begin"); !checked)
    return std::unexpected(checked.error());
  if (const auto checked = checkOffset(mapping->boundaries, end, "end"); !checked)
    return std::unexpected(checked.error());
  if (begin > end)
    return fail(TextShapeError::invalid_selection_range,
                "begin " + detail::str(begin) + " is above end " + detail::str(end));

  std::vector<SelectionRect> out;
  for (std::size_t l = 0; l < mapping->lines.size(); ++l) {
    const LineMap &line = mapping->lines[l];
    const auto ftop = toFloat(line.top);
    const auto fbottom = toFloat(line.bottom);
    if (!ftop || !fbottom)
      return std::unexpected(!ftop ? ftop.error() : fbottom.error());
    bool open = false; // the last box was selected and its rectangle is the last of `out`
    double left = 0.0;
    double right = 0.0;
    const auto flush = [&]() -> terreate::Result<void> {
      if (!open)
        return {};
      const auto fleft = toFloat(left);
      const auto fright = toFloat(right);
      if (!fleft || !fright)
        return std::unexpected(!fleft ? fleft.error() : fright.error());
      out.push_back(SelectionRect{static_cast<std::uint32_t>(l), *fleft, *fright, *ftop, *fbottom});
      open = false;
      return {};
    };
    for (const Box &box : line.boxes) {
      const bool selected = box.begin >= begin && box.end <= end && begin != end;
      if (!selected) {
        if (const auto flushed = flush(); !flushed)
          return std::unexpected(flushed.error());
        continue;
      }
      if (open) {
        left = std::min(left, box.left);
        right = std::max(right, box.right);
      } else {
        open = true;
        left = box.left;
        right = box.right;
      }
    }
    if (const auto flushed = flush(); !flushed)
      return std::unexpected(flushed.error());
  }
  return out;
}

namespace {
auto boundariesFor(const ShapeResult &shaped) -> terreate::Result<std::vector<std::uint32_t>> {
  const auto clusters = buildClusters(shaped);
  if (!clusters)
    return std::unexpected(clusters.error());
  return boundariesOf(*clusters);
}
} // namespace

auto nextCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t> {
  const auto boundaries = boundariesFor(shaped);
  if (!boundaries)
    return std::unexpected(boundaries.error());
  if (const auto checked = checkOffset(*boundaries, offset, "offset"); !checked)
    return std::unexpected(checked.error());
  const auto it = std::upper_bound(boundaries->begin(), boundaries->end(), offset);
  return it == boundaries->end() ? offset : *it;
}

auto previousCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t> {
  const auto boundaries = boundariesFor(shaped);
  if (!boundaries)
    return std::unexpected(boundaries.error());
  if (const auto checked = checkOffset(*boundaries, offset, "offset"); !checked)
    return std::unexpected(checked.error());
  const auto it = std::lower_bound(boundaries->begin(), boundaries->end(), offset);
  return it == boundaries->begin() ? offset : *(it - 1);
}

} // namespace terreate::asset
