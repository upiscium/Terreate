#include <terreate/asset/text_layout.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <string>
#include <vector>

namespace terreate::asset {
namespace {

constexpr const char *kOperation = "layoutLines";
constexpr std::uint32_t kNoBreak = std::numeric_limits<std::uint32_t>::max();

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
Error makeError(TextShapeError error, const std::string &detail) {
  try {
    return Error{make_error_code(error), kOperation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(TextShapeError error, const std::string &detail) {
  return std::unexpected(makeError(error, detail));
}

std::string str(std::uint64_t value) { return std::to_string(value); }

bool isEnumerator(TextAlignment value) noexcept {
  return value == TextAlignment::left || value == TextAlignment::center ||
         value == TextAlignment::right;
}
bool isEnumerator(OverflowPolicy value) noexcept {
  return value == OverflowPolicy::allow || value == OverflowPolicy::error;
}
bool isEnumerator(LineHeightMode value) noexcept {
  return value == LineHeightMode::from_fonts || value == LineHeightMode::fixed_px;
}
bool isEnumerator(BreakKind value) noexcept {
  return value == BreakKind::optional || value == BreakKind::mandatory;
}

terreate::Result<void> checkOptions(const LayoutOptions &options) {
  if (std::isnan(options.max_width_px) || !(options.max_width_px > 0.0F))
    return fail(TextShapeError::invalid_layout_options,
                "max_width_px is NaN or not above 0 (use kNoWrap for no wrapping)");
  if (!std::isfinite(options.em_pixels) || !(options.em_pixels > 0.0F))
    return fail(TextShapeError::invalid_layout_options, "em_pixels is not finite and above 0");
  if (!isEnumerator(options.alignment) || !isEnumerator(options.overflow) ||
      !isEnumerator(options.line_height.mode))
    return fail(TextShapeError::invalid_layout_options,
                "the alignment, the overflow policy or the line height mode is not an enumerator");
  if (options.line_height.mode == LineHeightMode::fixed_px &&
      (!std::isfinite(options.line_height.px) || !(options.line_height.px > 0.0F)))
    return fail(TextShapeError::invalid_layout_options,
                "a fixed line height is not finite and above 0");
  if (options.max_lines == 0)
    return fail(TextShapeError::invalid_layout_options, "max_lines is 0");
  return {};
}

terreate::Result<void> checkLimits(const ShapeResult &shaped, const ShapeLimits &limits) {
  if (shaped.runs.size() > limits.max_runs)
    return fail(TextShapeError::limit_exceeded,
                str(shaped.runs.size()) + " runs, above max_runs " + str(limits.max_runs));
  if (shaped.glyphs.size() > limits.max_glyphs)
    return fail(TextShapeError::limit_exceeded,
                str(shaped.glyphs.size()) + " glyphs, above max_glyphs " + str(limits.max_glyphs));
  return {};
}

// Sorted, strictly increasing, in range, hang ranges inside the gap to the previous break.
terreate::Result<void> checkBreaks(std::span<const BreakOpportunity> breaks,
                                   const ShapeResult &shaped, const ShapeLimits &limits) {
  if (breaks.size() > limits.max_text_bytes)
    return fail(TextShapeError::limit_exceeded,
                str(breaks.size()) + " breaks, above max_text_bytes " + str(limits.max_text_bytes));
  const std::uint32_t text_end = shaped.runs.empty() ? 0 : shaped.runs.back().text_end;
  std::uint32_t previous = 0;
  for (std::size_t i = 0; i < breaks.size(); ++i) {
    const BreakOpportunity &b = breaks[i];
    const std::string at = "break " + str(i) + ": ";
    if (!isEnumerator(b.kind))
      return fail(TextShapeError::invalid_break_opportunity, at + "the kind is not an enumerator");
    if (b.text_offset <= previous)
      return fail(TextShapeError::invalid_break_opportunity,
                  at + "the offset is 0 or not above the previous offset");
    if (!shaped.runs.empty() && b.text_offset > text_end)
      return fail(TextShapeError::invalid_break_opportunity,
                  at + "the offset is above the end of the text of the runs");
    if (b.hang_begin < previous || b.hang_begin > b.text_offset)
      return fail(TextShapeError::invalid_break_opportunity,
                  at + "hang_begin is not between the previous offset and the offset");
    previous = b.text_offset;
  }
  return {};
}

// The per-run constants, converted once.
struct RunInfo {
  double units_per_em = 1.0;
  double ascent = 0.0;
  double descent = 0.0;
  double gap = 0.0;
  bool rtl = false;
  std::int64_t total_units = 0;
};

// units * em / units_per_em in binary64: the formula of fontUnitsToPixels and measureShaped
// (the multiplication feeds a division, so no fused multiply-add can change it).
struct UnitScale {
  double em;
  double units_per_em;
};

double toPixels(std::int64_t units, const UnitScale &scale) noexcept {
  return (static_cast<double>(units) * scale.em) / scale.units_per_em;
}

terreate::Result<float> toFloat(double value, const char *what) {
  if (!std::isfinite(value) ||
      std::fabs(value) > static_cast<double>(std::numeric_limits<float>::max()))
    return fail(TextShapeError::size_overflow, std::string(what) + " does not fit a float");
  return static_cast<float>(value);
}

terreate::Result<std::vector<RunInfo>> makeRunInfos(const ShapeResult &shaped, const FontSet &set,
                                                    double em) {
  std::vector<RunInfo> infos;
  infos.reserve(shaped.runs.size());
  for (std::size_t i = 0; i < shaped.runs.size(); ++i) {
    const ShapedRun &run = shaped.runs[i];
    const FontFace *face = set.find(run.font);
    if (face == nullptr)
      return fail(TextShapeError::unknown_font,
                  "run " + str(i) + ": font " + str(run.font.value) + " is not in the font set");
    if (!(run.units == face->units))
      return fail(TextShapeError::invalid_run,
                  "run " + str(i) + ": units_per_em differs from the face's");
    if (run.units.units_per_em == 0)
      return std::unexpected(Error{make_error_code(FontError::zero_units_per_em), kOperation,
                                   "run " + str(i) + ": units_per_em is 0"});
    RunInfo info;
    info.units_per_em = static_cast<double>(run.units.units_per_em);
    const UnitScale scale{em, info.units_per_em};
    info.ascent = toPixels(face->metrics.ascender, scale);
    info.descent = toPixels(-static_cast<std::int64_t>(face->metrics.descender), scale);
    info.gap = toPixels(face->metrics.line_gap, scale);
    info.rtl = run.direction == Direction::rtl;
    infos.push_back(info);
  }
  return infos;
}

// The outcome of the decision for one line.
struct Decision {
  std::uint32_t end = 0; // one past the last cluster of the line
  double width = 0.0;    // the width without the hanging clusters, in pixels
  bool overflow = false; // the line is an unbreakable unit wider than the maximum
};

class Layouter {
public:
  Layouter(const ShapeResult &shaped, std::span<const BreakOpportunity> breaks,
           const LayoutOptions &options)
      : shaped_(shaped), breaks_(breaks), options_(options),
        em_(static_cast<double>(options.em_pixels)),
        max_width_(static_cast<double>(options.max_width_px)) {}

  terreate::Result<TextLayout> layout(std::vector<ShapedCluster> clusters,
                                      std::vector<RunInfo> runs);

private:
  const ShapeResult &shaped_;
  std::span<const BreakOpportunity> breaks_;
  const LayoutOptions &options_;
  double em_;
  double max_width_;
  std::vector<ShapedCluster> clusters_{};
  std::vector<RunInfo> runs_{};
  // The advance sum of the cluster and those before it in the same run, in font units.
  std::vector<std::int64_t> cumulative_{};
  // The break at the boundary before cluster j (j in 1..n; n is the end), or kNoBreak.
  std::vector<std::uint32_t> break_at_{};
  // The smallest candidate boundary at or after j.
  std::vector<std::uint32_t> next_candidate_{};
  // The state of the line being decided: its first cluster, the units before it in its run, and
  // the binary64 sums of the completed run segments (closed_[r] is valid for r <= closed_valid_).
  std::uint32_t line_start_ = 0;
  std::size_t line_run_ = 0;
  std::int64_t line_before_ = 0;
  std::vector<double> closed_{};
  // A prefix sum of the cluster widths (each converted alone): only to REJECT or ACCEPT a width
  // that is clearly far from the maximum without summing run segments; never a result.
  std::vector<double> approx_{};
  // The first cluster of the hang region before a boundary (cached; kNoBreak: not computed).
  std::vector<std::uint32_t> hang_start_{};
  std::size_t closed_valid_ = 0;

  [[nodiscard]] std::uint32_t count() const noexcept {
    return static_cast<std::uint32_t>(clusters_.size());
  }
  [[nodiscard]] double pixels(std::int64_t units, std::size_t run) const noexcept {
    return toPixels(units, UnitScale{em_, runs_[run].units_per_em});
  }
  [[nodiscard]] bool allowed(std::uint32_t boundary) const noexcept;
  [[nodiscard]] bool isCandidate(std::uint32_t boundary) const noexcept;
  [[nodiscard]] const BreakOpportunity *breakAt(std::uint32_t boundary) const noexcept;
  [[nodiscard]] std::uint32_t boundaryOffset(std::uint32_t boundary) const noexcept;

  void prepare(std::vector<ShapedCluster> clusters, std::vector<RunInfo> runs);
  terreate::Result<void> matchBreaks();
  void buildCandidates();

  void beginLine(std::uint32_t start);
  void ensureClosed(std::size_t run);
  [[nodiscard]] double widthTo(std::uint32_t end);
  [[nodiscard]] std::uint32_t inkEnd(std::uint32_t end, const BreakOpportunity *opportunity);
  [[nodiscard]] double approxWidth(std::uint32_t end) const noexcept;
  [[nodiscard]] static double tolerance(double approx) noexcept;
  [[nodiscard]] bool fitsAt(std::uint32_t end);
  [[nodiscard]] double inkWidth(std::uint32_t end, const BreakOpportunity *opportunity);
  [[nodiscard]] double inkWidthBounded(std::uint32_t end, const BreakOpportunity *opportunity);
  [[nodiscard]] Decision decide();
  [[nodiscard]] Decision decideEmergency(std::uint32_t first_candidate);
  [[nodiscard]] std::uint32_t firstAllowedAfterStart() const noexcept;
  [[nodiscard]] bool hangs(const ShapedCluster &cluster,
                           const BreakOpportunity &opportunity) const noexcept;

  struct LineMetrics {
    double ascent = 0.0;
    double descent = 0.0;
    double gap = 0.0;
  };
  [[nodiscard]] LineMetrics lineMetrics(std::uint32_t end) const noexcept;
  [[nodiscard]] double xOffset(double width) const noexcept;
  terreate::Result<TextLine> makeLine(const Decision &decision, double top, double &height);
};

bool Layouter::allowed(std::uint32_t boundary) const noexcept {
  if (boundary >= count())
    return true;
  const ShapedCluster &after = clusters_[boundary];
  return after.run != clusters_[boundary - 1].run || !runs_[after.run].rtl;
}

const BreakOpportunity *Layouter::breakAt(std::uint32_t boundary) const noexcept {
  const std::uint32_t index = break_at_[boundary];
  return index == kNoBreak ? nullptr : &breaks_[index];
}

bool Layouter::isCandidate(std::uint32_t boundary) const noexcept {
  return allowed(boundary) && (boundary == count() || break_at_[boundary] != kNoBreak);
}

// The text offset a break must have to apply before cluster `boundary` (the end of the text at
// `count()`): the start of the run for the first cluster of a run, the start of the cluster inside
// a left to right run, and (to find mandatory breaks inside a right to left run) the start of the
// cluster before it there.
std::uint32_t Layouter::boundaryOffset(std::uint32_t boundary) const noexcept {
  if (boundary >= count())
    return shaped_.runs.back().text_end;
  const ShapedCluster &after = clusters_[boundary];
  if (after.run != clusters_[boundary - 1].run)
    return shaped_.runs[after.run].text_begin;
  return runs_[after.run].rtl ? clusters_[boundary - 1].text_begin : after.text_begin;
}

void Layouter::prepare(std::vector<ShapedCluster> clusters, std::vector<RunInfo> runs) {
  clusters_ = std::move(clusters);
  runs_ = std::move(runs);
  cumulative_.assign(clusters_.size(), 0);
  for (std::size_t k = 0; k < clusters_.size(); ++k) {
    const bool same_run = k > 0 && clusters_[k].run == clusters_[k - 1].run;
    cumulative_[k] = (same_run ? cumulative_[k - 1] : 0) + clusters_[k].advance_x;
    runs_[clusters_[k].run].total_units = cumulative_[k];
  }
  closed_.assign(runs_.size() + 1, 0.0);
  approx_.assign(clusters_.size() + 1, 0.0);
  for (std::size_t k = 0; k < clusters_.size(); ++k)
    approx_[k + 1] = approx_[k] + pixels(clusters_[k].advance_x, clusters_[k].run);
  hang_start_.assign(clusters_.size() + 1, kNoBreak);
}

terreate::Result<void> Layouter::matchBreaks() {
  break_at_.assign(clusters_.size() + 1, kNoBreak);
  std::vector<std::pair<std::uint32_t, std::uint32_t>> table;
  table.reserve(clusters_.size());
  for (std::uint32_t j = 1; j <= count(); ++j)
    table.emplace_back(boundaryOffset(j), j);
  std::sort(table.begin(), table.end());
  for (std::size_t i = 0; i < breaks_.size(); ++i) {
    const auto found = std::lower_bound(
        table.begin(), table.end(), breaks_[i].text_offset,
        [](const auto &entry, std::uint32_t offset) { return entry.first < offset; });
    if (found == table.end() || found->first != breaks_[i].text_offset)
      continue; // inside a cluster or in a gap: ignored
    if (allowed(found->second))
      break_at_[found->second] = static_cast<std::uint32_t>(i);
    else if (breaks_[i].kind == BreakKind::mandatory)
      return fail(TextShapeError::invalid_break_opportunity,
                  "break " + str(i) + ": a mandatory break inside a right to left run");
  }
  return {};
}

void Layouter::buildCandidates() {
  next_candidate_.assign(clusters_.size() + 2, kNoBreak);
  for (std::uint32_t j = count(); j >= 1; --j)
    next_candidate_[j] = isCandidate(j) ? j : next_candidate_[j + 1];
}

void Layouter::beginLine(std::uint32_t start) {
  line_start_ = start;
  line_run_ = clusters_[start].run;
  line_before_ = cumulative_[start] - clusters_[start].advance_x;
  closed_[line_run_] = 0.0;
  closed_valid_ = line_run_;
}

// Completes the run segments of the line up to (not including) `run`.
void Layouter::ensureClosed(std::size_t run) {
  while (closed_valid_ < run) {
    const std::int64_t segment =
        runs_[closed_valid_].total_units - (closed_valid_ == line_run_ ? line_before_ : 0);
    closed_[closed_valid_ + 1] = closed_[closed_valid_] + pixels(segment, closed_valid_);
    ++closed_valid_;
  }
}

// The width of the clusters [line_start_, end), end above line_start_.
double Layouter::widthTo(std::uint32_t end) {
  const std::size_t run = clusters_[end - 1].run;
  ensureClosed(run);
  const std::int64_t units = cumulative_[end - 1] - (run == line_run_ ? line_before_ : 0);
  return closed_[run] + pixels(units, run);
}

bool Layouter::hangs(const ShapedCluster &cluster,
                     const BreakOpportunity &opportunity) const noexcept {
  return !runs_[cluster.run].rtl && cluster.text_begin >= opportunity.hang_begin &&
         cluster.text_end <= opportunity.text_offset;
}

// The end of the clusters that count for the line [line_start_, end) when it ends at
// `opportunity`: the start of the hang region (computed once per boundary: hang ranges of
// different opportunities do not overlap, so all walks together are linear), not before the line.
std::uint32_t Layouter::inkEnd(std::uint32_t end, const BreakOpportunity *opportunity) {
  if (opportunity == nullptr)
    return end;
  std::uint32_t &cached = hang_start_[end];
  if (cached == kNoBreak) {
    std::uint32_t first = end;
    while (first > 0 && hangs(clusters_[first - 1], *opportunity))
      --first;
    cached = first;
  }
  return std::max(cached, line_start_);
}

// The width of clusters [line_start_, end) from the prefix sums: within rounding error of the sum.
double Layouter::approxWidth(std::uint32_t end) const noexcept {
  return approx_[end] - approx_[line_start_];
}

// A bound on the rounding error of approxWidth (at most n additions of relative error 2^-53).
double Layouter::tolerance(double approx) noexcept { return (approx * 1e-9) + 1e-9; }

// Whether the width of [line_start_, end) is at most the maximum: exact, but the sum of run
// segments is only made when the prefix sums cannot tell.
bool Layouter::fitsAt(std::uint32_t end) {
  const double tol = tolerance(approx_[end]);
  const double approx = approxWidth(end);
  if (approx > max_width_ + tol)
    return false;
  if (approx < max_width_ - tol)
    return true;
  return widthTo(end) <= max_width_;
}

// The exact width of the line [line_start_, end) without its hanging clusters.
double Layouter::inkWidth(std::uint32_t end, const BreakOpportunity *opportunity) {
  const std::uint32_t ink_end = inkEnd(end, opportunity);
  return ink_end == line_start_ ? 0.0 : widthTo(ink_end);
}

// As inkWidth, but infinity when the width is clearly above the maximum (no run segments summed).
double Layouter::inkWidthBounded(std::uint32_t end, const BreakOpportunity *opportunity) {
  const std::uint32_t ink_end = inkEnd(end, opportunity);
  if (ink_end == line_start_)
    return 0.0;
  if (approxWidth(ink_end) > max_width_ + tolerance(approx_[ink_end]))
    return std::numeric_limits<double>::infinity();
  return widthTo(ink_end);
}

std::uint32_t Layouter::firstAllowedAfterStart() const noexcept {
  std::uint32_t boundary = line_start_ + 1;
  while (!allowed(boundary))
    ++boundary;
  return boundary;
}

// No candidate fits: break between clusters where the width allows, or take one unit.
Decision Layouter::decideEmergency(std::uint32_t first_candidate) {
  const std::uint32_t unit = firstAllowedAfterStart();
  Decision decision;
  decision.end = unit;
  if (unit >= first_candidate || !fitsAt(unit)) {
    decision.width = inkWidth(unit, breakAt(unit));
    decision.overflow = true;
    return decision;
  }
  // The largest boundary below the first candidate whose width fits (the width never decreases).
  std::uint32_t low = unit;
  std::uint32_t high = first_candidate - 1;
  while (low < high) {
    const std::uint32_t middle = low + ((high - low + 1) / 2);
    if (fitsAt(middle))
      low = middle;
    else
      high = middle - 1;
  }
  while (!allowed(low))
    --low;
  decision.end = low;
  decision.width = widthTo(low);
  return decision;
}

Decision Layouter::decide() {
  const std::uint32_t first_candidate = next_candidate_[line_start_ + 1];
  Decision best;
  std::uint32_t boundary = first_candidate;
  while (true) {
    const BreakOpportunity *opportunity = breakAt(boundary);
    const double ink = inkWidthBounded(boundary, opportunity);
    if (ink > max_width_)
      break;
    best.end = boundary;
    best.width = ink;
    if (boundary == count() ||
        (opportunity != nullptr && opportunity->kind == BreakKind::mandatory))
      break;
    boundary = next_candidate_[boundary + 1];
  }
  return best.end != 0 ? best : decideEmergency(first_candidate);
}

Layouter::LineMetrics Layouter::lineMetrics(std::uint32_t end) const noexcept {
  LineMetrics metrics;
  for (std::size_t r = line_run_; r <= clusters_[end - 1].run; ++r) {
    metrics.ascent = std::max(metrics.ascent, runs_[r].ascent);
    metrics.descent = std::max(metrics.descent, runs_[r].descent);
    metrics.gap = std::max(metrics.gap, runs_[r].gap);
  }
  return metrics;
}

double Layouter::xOffset(double width) const noexcept {
  if (!std::isfinite(max_width_) || width >= max_width_)
    return 0.0;
  switch (options_.alignment) {
  case TextAlignment::center:
    return (max_width_ - width) / 2.0;
  case TextAlignment::right:
    return max_width_ - width;
  case TextAlignment::left:
    break;
  }
  return 0.0;
}

terreate::Result<TextLine> Layouter::makeLine(const Decision &decision, double top,
                                              double &height) {
  const std::uint32_t end = decision.end;
  TextLine line;
  line.glyph_begin = clusters_[line_start_].glyph_begin;
  line.glyph_end = clusters_[end - 1].glyph_end;
  line.text_begin = clusters_[line_start_].text_begin;
  line.text_end = clusters_[line_start_].text_end;
  for (std::uint32_t k = line_start_; k < end; ++k) {
    line.text_begin = std::min(line.text_begin, clusters_[k].text_begin);
    line.text_end = std::max(line.text_end, clusters_[k].text_end);
  }
  const LineMetrics metrics = lineMetrics(end);
  height = options_.line_height.mode == LineHeightMode::fixed_px
               ? static_cast<double>(options_.line_height.px)
               : metrics.ascent + metrics.descent + metrics.gap;
  const auto width = toFloat(decision.width, "a line width");
  const auto offset = toFloat(xOffset(decision.width), "a line offset");
  const auto baseline = toFloat(top + metrics.ascent, "a baseline");
  const auto ascent = toFloat(metrics.ascent, "an ascent");
  const auto descent = toFloat(metrics.descent, "a descent");
  if (!width || !offset || !baseline || !ascent || !descent)
    return std::unexpected(!width      ? width.error()
                           : !offset   ? offset.error()
                           : !baseline ? baseline.error()
                           : !ascent   ? ascent.error()
                                       : descent.error());
  line.width_px = *width;
  line.x_offset_px = *offset;
  line.baseline_y_px = *baseline;
  line.ascent_px = *ascent;
  line.descent_px = *descent;
  return line;
}

terreate::Result<TextLayout> Layouter::layout(std::vector<ShapedCluster> clusters,
                                              std::vector<RunInfo> runs) {
  TextLayout layout;
  layout.em_pixels = options_.em_pixels;
  prepare(std::move(clusters), std::move(runs));
  if (clusters_.empty())
    return layout;
  if (auto matched = matchBreaks(); !matched)
    return std::unexpected(matched.error());
  buildCandidates();
  double top = 0.0;
  double widest = 0.0;
  for (std::uint32_t start = 0; start < count();) {
    beginLine(start);
    const Decision decision = decide();
    if (decision.overflow && options_.overflow == OverflowPolicy::error)
      return fail(TextShapeError::layout_overflow, "line " + str(layout.lines.size()) +
                                                       " cannot be broken and is wider than " +
                                                       "max_width_px");
    if (layout.lines.size() >= options_.max_lines)
      return fail(TextShapeError::limit_exceeded,
                  "more lines than max_lines " + str(options_.max_lines));
    double height = 0.0;
    auto line = makeLine(decision, top, height);
    if (!line)
      return std::unexpected(line.error());
    layout.lines.push_back(*line);
    top += height;
    widest = std::max(widest, decision.width);
    start = decision.end;
  }
  const auto width = toFloat(widest, "the layout width");
  const auto total = toFloat(top, "the layout height");
  if (!width)
    return std::unexpected(width.error());
  if (!total)
    return std::unexpected(total.error());
  layout.width_px = *width;
  layout.height_px = *total;
  return layout;
}

} // namespace

auto layoutLines(const ShapeResult &shaped, std::span<const BreakOpportunity> breaks,
                 const FontSet &set, const LayoutOptions &options, const ShapeLimits &limits)
    -> terreate::Result<TextLayout> {
  if (auto checked = checkOptions(options); !checked)
    return std::unexpected(checked.error());
  if (auto checked = checkLimits(shaped, limits); !checked)
    return std::unexpected(checked.error());
  if (auto checked = checkBreaks(breaks, shaped, limits); !checked)
    return std::unexpected(checked.error());
  try {
    auto clusters = buildClusters(shaped);
    if (!clusters)
      return std::unexpected(clusters.error());
    auto runs = makeRunInfos(shaped, set, static_cast<double>(options.em_pixels));
    if (!runs)
      return std::unexpected(runs.error());
    Layouter layouter(shaped, breaks, options);
    return layouter.layout(std::move(*clusters), std::move(*runs));
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

} // namespace terreate::asset
