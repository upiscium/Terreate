#include <terreate/asset/text_caret.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "text_layout_core.hpp"

namespace terreate::asset {

namespace {

using detail::layoutFail;
using detail::str;

// One cluster as the layout places it: its text range and its visual x range on the line.
struct Cell {
  std::uint32_t text_begin = 0;
  std::uint32_t text_end = 0;
  double left = 0.0;
  double right = 0.0;
  bool rtl = false;
};

struct Mapping {
  std::vector<std::uint32_t> boundaries; // sorted, unique; ends with the text length
  std::vector<std::vector<Cell>> lines;  // per line, in visual order
};

auto offsetError(const char *operation, std::uint32_t offset) -> std::unexpected<Error> {
  return layoutFail(TextShapeError::invalid_caret_offset, operation,
                    "offset " + str(offset) + " is not a cluster boundary of the text");
}

auto boundariesOf(const std::vector<ShapedCluster> &clusters) -> std::vector<std::uint32_t> {
  std::vector<std::uint32_t> out{0};
  for (const ShapedCluster &cluster : clusters) {
    out.push_back(cluster.text_begin);
    out.push_back(cluster.text_end);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

auto isBoundary(const std::vector<std::uint32_t> &boundaries, std::uint32_t offset) -> bool {
  return std::binary_search(boundaries.begin(), boundaries.end(), offset);
}

auto boundariesFor(const ShapeResult &shaped, const char *operation)
    -> terreate::Result<std::vector<std::uint32_t>> {
  (void)operation;
  auto clusters = buildClusters(shaped);
  if (!clusters)
    return std::unexpected(clusters.error());
  return boundariesOf(*clusters);
}

auto mapLayout(const ShapeResult &shaped, const BidiTextLayout &layout, const char *operation)
    -> terreate::Result<Mapping> {
  auto clusters = buildClusters(shaped);
  if (!clusters)
    return std::unexpected(clusters.error());
  Mapping mapping;
  mapping.boundaries = boundariesOf(*clusters);
  if (!(std::isfinite(layout.em_pixels) && layout.em_pixels > 0.0F) && !layout.lines.empty())
    return layoutFail(TextShapeError::invalid_text_layout, operation,
                      "em_pixels is not finite and above 0");
  std::vector<std::uint32_t> cluster_of(shaped.glyphs.size(), 0);
  for (std::size_t c = 0; c < clusters->size(); ++c)
    for (std::uint32_t g = (*clusters)[c].glyph_begin; g < (*clusters)[c].glyph_end; ++g)
      cluster_of[g] = static_cast<std::uint32_t>(c);
  std::size_t covered = 0;
  for (std::size_t li = 0; li < layout.lines.size(); ++li) {
    const BidiLine &line = layout.lines[li];
    if (!std::isfinite(line.x_offset_px) || !std::isfinite(line.baseline_y_px) ||
        !std::isfinite(line.ascent_px) || !std::isfinite(line.descent_px))
      return layoutFail(TextShapeError::invalid_text_layout, operation,
                        "line " + str(li) + " holds a value that is not finite");
    std::vector<Cell> cells;
    for (const LineSegment &segment : line.segments) {
      if (segment.run >= shaped.runs.size() || segment.glyph_begin >= segment.glyph_end ||
          segment.glyph_end > shaped.glyphs.size() || !std::isfinite(segment.x_px))
        return layoutFail(TextShapeError::invalid_text_layout, operation,
                          "a segment of line " + str(li) + " is not valid for the shape result");
      const ShapedRun &run = shaped.runs[segment.run];
      if (run.units.units_per_em == 0)
        return layoutFail(TextShapeError::invalid_run, operation, "a run has zero units per em");
      double x = static_cast<double>(line.x_offset_px) + static_cast<double>(segment.x_px);
      std::uint32_t g = segment.glyph_begin;
      while (g < segment.glyph_end) {
        const ShapedCluster &cluster = (*clusters)[cluster_of[g]];
        if (cluster.glyph_begin != g || cluster.glyph_end > segment.glyph_end ||
            cluster.run != segment.run)
          return layoutFail(TextShapeError::invalid_text_layout, operation,
                            "a segment of line " + str(li) + " does not hold whole clusters");
        std::int64_t units = 0;
        for (std::uint32_t k = cluster.glyph_begin; k < cluster.glyph_end; ++k)
          units += shaped.glyphs[k].x_advance;
        const double width = static_cast<double>(units) * static_cast<double>(layout.em_pixels) /
                             static_cast<double>(run.units.units_per_em);
        Cell cell;
        cell.text_begin = cluster.text_begin;
        cell.text_end = cluster.text_end;
        cell.left = x;
        cell.right = x + width;
        cell.rtl = (segment.level & 1U) != 0;
        cells.push_back(cell);
        x = cell.right;
        ++covered;
        g = cluster.glyph_end;
      }
    }
    mapping.lines.push_back(std::move(cells));
  }
  if (covered != clusters->size())
    return layoutFail(TextShapeError::invalid_text_layout, operation,
                      "the layout holds " + str(covered) + " of " + str(clusters->size()) +
                          " clusters");
  return mapping;
}

struct Position {
  std::uint32_t line = 0;
  double x = 0.0;
};

// x of the trailing (logical end) or leading (logical start) edge of a cell.
auto edgeX(const Cell &cell, bool trailing) -> double {
  return (trailing != cell.rtl) ? cell.right : cell.left;
}

auto lineTop(const BidiLine &line) -> float { return line.baseline_y_px - line.ascent_px; }
auto lineBottom(const BidiLine &line) -> float { return line.baseline_y_px + line.descent_px; }

} // namespace

auto caretRect(const ShapeResult &shaped, const BidiTextLayout &layout, std::uint32_t offset,
               CaretAffinity affinity) -> terreate::Result<CaretRect> {
  constexpr const char *op = "caretRect";
  if (affinity != CaretAffinity::upstream && affinity != CaretAffinity::downstream)
    return layoutFail(TextShapeError::invalid_policy, op, "affinity is not an enumerator");
  auto mapping = mapLayout(shaped, layout, op);
  if (!mapping)
    return std::unexpected(mapping.error());
  if (!isBoundary(mapping->boundaries, offset))
    return offsetError(op, offset);
  if (layout.lines.empty())
    return CaretRect{};
  const Cell *before = nullptr;
  const Cell *after = nullptr;
  std::uint32_t before_line = 0;
  std::uint32_t after_line = 0;
  for (std::size_t li = 0; li < mapping->lines.size(); ++li)
    for (const Cell &cell : mapping->lines[li]) {
      if (cell.text_end == offset && cell.text_begin < offset) {
        before = &cell;
        before_line = static_cast<std::uint32_t>(li);
      }
      if (cell.text_begin == offset && cell.text_end > offset) {
        after = &cell;
        after_line = static_cast<std::uint32_t>(li);
      }
    }
  const bool use_before = affinity == CaretAffinity::upstream ? before != nullptr : after == nullptr;
  const Cell *cell = use_before ? before : after;
  if (cell == nullptr)
    return layoutFail(TextShapeError::invalid_text_layout, op, "no cluster at the offset");
  const std::uint32_t line_index = use_before ? before_line : after_line;
  const BidiLine &line = layout.lines[line_index];
  CaretRect out;
  out.line = line_index;
  out.x_px = static_cast<float>(edgeX(*cell, use_before));
  out.top_px = lineTop(line);
  out.bottom_px = lineBottom(line);
  return out;
}

auto hitTestText(const ShapeResult &shaped, const BidiTextLayout &layout, float x_px, float y_px)
    -> terreate::Result<CaretHit> {
  constexpr const char *op = "hitTestText";
  if (!std::isfinite(x_px) || !std::isfinite(y_px))
    return layoutFail(TextShapeError::invalid_caret_offset, op, "the point is not finite");
  auto mapping = mapLayout(shaped, layout, op);
  if (!mapping)
    return std::unexpected(mapping.error());
  if (layout.lines.empty())
    return CaretHit{};
  std::size_t line_index = layout.lines.size() - 1;
  for (std::size_t li = 0; li + 1 < layout.lines.size(); ++li)
    if (y_px < lineTop(layout.lines[li + 1])) {
      line_index = li;
      break;
    }
  CaretHit best;
  best.line = static_cast<std::uint32_t>(line_index);
  double best_distance = -1.0;
  const auto consider = [&](double x, std::uint32_t offset, CaretAffinity affinity) {
    const double distance = std::fabs(x - static_cast<double>(x_px));
    const bool better =
        best_distance < 0.0 || distance < best_distance ||
        (distance == best_distance &&
         (offset < best.offset || (offset == best.offset && affinity == CaretAffinity::downstream)));
    if (better) {
      best_distance = distance;
      best.offset = offset;
      best.affinity = affinity;
    }
  };
  for (const Cell &cell : mapping->lines[line_index]) {
    consider(edgeX(cell, false), cell.text_begin, CaretAffinity::downstream);
    consider(edgeX(cell, true), cell.text_end, CaretAffinity::upstream);
  }
  return best;
}

auto selectionRects(const ShapeResult &shaped, const BidiTextLayout &layout, std::uint32_t begin,
                    std::uint32_t end) -> terreate::Result<std::vector<SelectionRect>> {
  constexpr const char *op = "selectionRects";
  auto mapping = mapLayout(shaped, layout, op);
  if (!mapping)
    return std::unexpected(mapping.error());
  if (begin > end)
    return layoutFail(TextShapeError::invalid_caret_offset, op,
                      "begin " + str(begin) + " is above end " + str(end));
  if (!isBoundary(mapping->boundaries, begin))
    return offsetError(op, begin);
  if (!isBoundary(mapping->boundaries, end))
    return offsetError(op, end);
  std::vector<SelectionRect> out;
  if (begin == end)
    return out;
  for (std::size_t li = 0; li < mapping->lines.size(); ++li) {
    const BidiLine &line = layout.lines[li];
    bool open = false;
    for (const Cell &cell : mapping->lines[li]) {
      const bool selected = cell.text_begin >= begin && cell.text_end <= end;
      if (!selected) {
        open = false;
        continue;
      }
      if (open) {
        out.back().right_px = static_cast<float>(cell.right);
      } else {
        SelectionRect rect;
        rect.line = static_cast<std::uint32_t>(li);
        rect.left_px = static_cast<float>(cell.left);
        rect.right_px = static_cast<float>(cell.right);
        rect.top_px = lineTop(line);
        rect.bottom_px = lineBottom(line);
        out.push_back(rect);
        open = true;
      }
    }
  }
  return out;
}

auto nextCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t> {
  auto boundaries = boundariesFor(shaped, "nextCaretOffset");
  if (!boundaries)
    return std::unexpected(boundaries.error());
  if (!isBoundary(*boundaries, offset))
    return offsetError("nextCaretOffset", offset);
  const auto it = std::upper_bound(boundaries->begin(), boundaries->end(), offset);
  return it == boundaries->end() ? offset : *it;
}

auto previousCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t> {
  auto boundaries = boundariesFor(shaped, "previousCaretOffset");
  if (!boundaries)
    return std::unexpected(boundaries.error());
  if (!isBoundary(*boundaries, offset))
    return offsetError("previousCaretOffset", offset);
  const auto it = std::lower_bound(boundaries->begin(), boundaries->end(), offset);
  return it == boundaries->begin() ? offset : *(it - 1);
}

} // namespace terreate::asset
