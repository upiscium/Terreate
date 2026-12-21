#include <terreate/asset/text_caret.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <new>
#include <string>

namespace terreate::asset {
namespace {

using terreate::Error;

constexpr double kMergeEpsilonPx = 1.0 / 1024.0;

std::unexpected<Error> fail(TextShapeError error, const char *operation,
                            const std::string &detail) {
  try {
    return std::unexpected(Error{make_error_code(error), operation, detail});
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(error)});
  }
}

// One cluster as drawn: where its text and its pixels are.
struct Slot {
  std::uint32_t line = 0;
  std::uint32_t text_begin = 0;
  std::uint32_t text_end = 0;
  double left = 0.0;
  double right = 0.0;
  bool rtl = false;
  // The edge where the logical start of the cluster is, and where its logical end is.
  [[nodiscard]] double leading() const { return rtl ? right : left; }
  [[nodiscard]] double trailing() const { return rtl ? left : right; }
};

struct LineBox {
  double top = 0.0;
  double bottom = 0.0;
};

// The one internal table: the clusters of every line in visual order, the caret boundaries, the
// vertical extent of the lines.
struct Table {
  std::vector<Slot> slots{};
  std::vector<LineBox> lines{};
  std::vector<std::uint32_t> boundaries{}; // sorted, unique: every cluster start and the end
};

bool finite(double value) { return std::isfinite(value); }

terreate::Result<std::vector<std::uint32_t>> boundariesOf(const ShapeResult &shaped,
                                                          std::vector<ShapedCluster> &clusters) {
  auto built = buildClusters(shaped);
  if (!built)
    return std::unexpected(built.error());
  clusters = std::move(*built);
  std::vector<std::uint32_t> out;
  std::uint32_t end = 0;
  out.reserve(clusters.size() + 1);
  for (const ShapedCluster &cluster : clusters) {
    out.push_back(cluster.text_begin);
    end = std::max(end, cluster.text_end);
  }
  if (!clusters.empty())
    out.push_back(end);
  std::ranges::sort(out);
  out.erase(std::ranges::unique(out).begin(), out.end());
  return out;
}

bool isBoundary(const std::vector<std::uint32_t> &boundaries, std::uint32_t offset) {
  return std::ranges::binary_search(boundaries, offset);
}

terreate::Result<void> checkOffset(const std::vector<std::uint32_t> &boundaries,
                                   std::uint32_t offset, const char *operation) {
  if (!isBoundary(boundaries, offset))
    return fail(TextShapeError::invalid_caret_offset, operation,
                "offset " + std::to_string(offset) +
                    " is not a cluster boundary or the end of the text");
  return {};
}

terreate::Result<Table> makeTable(const ShapeResult &shaped, const BidiTextLayout &layout,
                                  const char *operation) {
  Table table;
  std::vector<ShapedCluster> clusters;
  auto boundaries = boundariesOf(shaped, clusters);
  if (!boundaries)
    return std::unexpected(boundaries.error());
  table.boundaries = std::move(*boundaries);
  if (!(std::isfinite(layout.em_pixels) && layout.em_pixels > 0.0F))
    return fail(TextShapeError::invalid_text_layout, operation, "em_pixels is not above 0");
  std::vector<std::uint32_t> cluster_of(shaped.glyphs.size(), 0);
  for (std::size_t c = 0; c < clusters.size(); ++c)
    for (std::uint32_t g = clusters[c].glyph_begin; g < clusters[c].glyph_end; ++g)
      cluster_of[g] = static_cast<std::uint32_t>(c);
  const double em = static_cast<double>(layout.em_pixels);
  for (std::size_t li = 0; li < layout.lines.size(); ++li) {
    const BidiLine &line = layout.lines[li];
    const std::string where = "line " + std::to_string(li);
    if (line.segments.empty() || !finite(line.x_offset_px) || !finite(line.baseline_y_px) ||
        !finite(line.ascent_px) || !finite(line.descent_px))
      return fail(TextShapeError::invalid_text_layout, operation,
                  where + " has no segment or a value that is not finite");
    table.lines.push_back({static_cast<double>(line.baseline_y_px) - line.ascent_px,
                           static_cast<double>(line.baseline_y_px) + line.descent_px});
    for (const LineSegment &segment : line.segments) {
      if (segment.run >= shaped.runs.size() || segment.glyph_begin >= segment.glyph_end ||
          segment.glyph_end > shaped.glyphs.size() || !finite(segment.x_px))
        return fail(TextShapeError::invalid_text_layout, operation,
                    where + " has a segment outside the shape result");
      const ShapedRun &run = shaped.runs[segment.run];
      if (segment.glyph_begin < run.glyph_begin || segment.glyph_end > run.glyph_end ||
          run.units.units_per_em == 0)
        return fail(TextShapeError::invalid_text_layout, operation,
                    where + " has a segment outside its run");
      const double scale = em / static_cast<double>(run.units.units_per_em);
      const double base = static_cast<double>(line.x_offset_px) + segment.x_px;
      std::int64_t units = 0;
      std::uint32_t g = segment.glyph_begin;
      while (g < segment.glyph_end) {
        const std::uint32_t c = cluster_of[g];
        const ShapedCluster &cluster = clusters[c];
        if (g != cluster.glyph_begin || cluster.glyph_end > segment.glyph_end)
          return fail(TextShapeError::invalid_text_layout, operation, where + " splits a cluster");
        std::int64_t width = 0;
        for (; g < cluster.glyph_end; ++g)
          width += shaped.glyphs[g].x_advance;
        Slot slot;
        slot.line = static_cast<std::uint32_t>(li);
        slot.text_begin = cluster.text_begin;
        slot.text_end = cluster.text_end;
        slot.left = base + static_cast<double>(units) * scale;
        units += width;
        slot.right = base + static_cast<double>(units) * scale;
        slot.rtl = (segment.level & 1U) != 0;
        table.slots.push_back(slot);
      }
    }
  }
  return table;
}

float toFloat(double value) { return static_cast<float>(value); }

CaretRect rectOf(const Table &table, const Slot &slot, double x) {
  const LineBox &box = table.lines[slot.line];
  return {slot.line, toFloat(x), toFloat(box.top), toFloat(box.bottom)};
}

} // namespace

auto caretRect(const ShapeResult &shaped, const BidiTextLayout &layout, std::uint32_t offset,
               CaretAffinity affinity) -> terreate::Result<CaretRect> {
  try {
    if (affinity != CaretAffinity::upstream && affinity != CaretAffinity::downstream)
      return fail(TextShapeError::invalid_policy, "caretRect", "affinity is not an enumerator");
    auto table = makeTable(shaped, layout, "caretRect");
    if (!table)
      return std::unexpected(table.error());
    if (auto ok = checkOffset(table->boundaries, offset, "caretRect"); !ok)
      return std::unexpected(ok.error());
    const Slot *after = nullptr;  // the cluster that starts at offset
    const Slot *before = nullptr; // the cluster that ends at offset
    for (const Slot &slot : table->slots) {
      if (after == nullptr && slot.text_begin == offset)
        after = &slot;
      if (before == nullptr && slot.text_end == offset)
        before = &slot;
    }
    if (after == nullptr && before == nullptr)
      return fail(TextShapeError::invalid_caret_offset, "caretRect",
                  "offset " + std::to_string(offset) + " is not drawn by the layout");
    const bool use_before =
        affinity == CaretAffinity::upstream ? before != nullptr : after == nullptr;
    return use_before ? rectOf(*table, *before, before->trailing())
                      : rectOf(*table, *after, after->leading());
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

auto hitTestText(const ShapeResult &shaped, const BidiTextLayout &layout, float x_px, float y_px)
    -> terreate::Result<CaretHit> {
  try {
    if (!std::isfinite(x_px) || !std::isfinite(y_px))
      return fail(TextShapeError::invalid_layout_options, "hitTestText", "the point is not finite");
    auto table = makeTable(shaped, layout, "hitTestText");
    if (!table)
      return std::unexpected(table.error());
    if (table->lines.empty())
      return fail(TextShapeError::invalid_caret_offset, "hitTestText", "the layout has no line");
    const double y = y_px;
    std::size_t best_line = 0;
    double best_distance = 0.0;
    for (std::size_t i = 0; i < table->lines.size(); ++i) {
      const LineBox &box = table->lines[i];
      const double distance = y < box.top ? box.top - y : (y > box.bottom ? y - box.bottom : 0.0);
      if (i == 0 || distance < best_distance) {
        best_line = i;
        best_distance = distance;
      }
    }
    const double x = x_px;
    bool found = false;
    CaretHit hit;
    double hit_distance = 0.0;
    double hit_x = 0.0;
    const auto consider = [&](double cx, std::uint32_t offset, CaretAffinity affinity) {
      const double distance = std::fabs(cx - x);
      if (!found || distance < hit_distance || (distance == hit_distance && cx < hit_x)) {
        found = true;
        hit = {offset, affinity, static_cast<std::uint32_t>(best_line)};
        hit_distance = distance;
        hit_x = cx;
      }
    };
    for (const Slot &slot : table->slots) {
      if (slot.line != best_line)
        continue;
      consider(slot.leading(), slot.text_begin, CaretAffinity::downstream);
      consider(slot.trailing(), slot.text_end, CaretAffinity::upstream);
    }
    if (!found)
      return fail(TextShapeError::invalid_text_layout, "hitTestText", "a line holds no cluster");
    return hit;
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

auto selectionRects(const ShapeResult &shaped, const BidiTextLayout &layout, std::uint32_t begin,
                    std::uint32_t end) -> terreate::Result<std::vector<SelectionRect>> {
  try {
    auto table = makeTable(shaped, layout, "selectionRects");
    if (!table)
      return std::unexpected(table.error());
    if (auto ok = checkOffset(table->boundaries, begin, "selectionRects"); !ok)
      return std::unexpected(ok.error());
    if (auto ok = checkOffset(table->boundaries, end, "selectionRects"); !ok)
      return std::unexpected(ok.error());
    if (begin > end)
      return fail(TextShapeError::invalid_caret_offset, "selectionRects",
                  "begin " + std::to_string(begin) + " is above end " + std::to_string(end));
    std::vector<SelectionRect> out;
    if (begin == end)
      return out;
    double left = 0.0;
    double right = 0.0;
    std::int64_t open_line = -1;
    const auto flush = [&] {
      if (open_line < 0)
        return;
      const LineBox &box = table->lines[static_cast<std::size_t>(open_line)];
      out.push_back({static_cast<std::uint32_t>(open_line), toFloat(left), toFloat(right - left),
                     toFloat(box.top), toFloat(box.bottom)});
      open_line = -1;
    };
    for (const Slot &slot : table->slots) {
      if (slot.text_begin < begin || slot.text_end > end)
        continue;
      if (open_line == static_cast<std::int64_t>(slot.line) &&
          std::fabs(slot.left - right) <= kMergeEpsilonPx) {
        right = std::max(right, slot.right);
        continue;
      }
      flush();
      open_line = slot.line;
      left = slot.left;
      right = slot.right;
    }
    flush();
    return out;
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

auto nextCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t> {
  try {
    std::vector<ShapedCluster> clusters;
    auto boundaries = boundariesOf(shaped, clusters);
    if (!boundaries)
      return std::unexpected(boundaries.error());
    if (auto ok = checkOffset(*boundaries, offset, "nextCaretOffset"); !ok)
      return std::unexpected(ok.error());
    const auto it = std::ranges::upper_bound(*boundaries, offset);
    return it == boundaries->end() ? offset : *it;
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

auto previousCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t> {
  try {
    std::vector<ShapedCluster> clusters;
    auto boundaries = boundariesOf(shaped, clusters);
    if (!boundaries)
      return std::unexpected(boundaries.error());
    if (auto ok = checkOffset(*boundaries, offset, "previousCaretOffset"); !ok)
      return std::unexpected(ok.error());
    const auto it = std::ranges::lower_bound(*boundaries, offset);
    return it == boundaries->begin() ? offset : *(it - 1);
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

} // namespace terreate::asset
