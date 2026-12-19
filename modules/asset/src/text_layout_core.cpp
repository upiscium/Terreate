#include "text_layout_core.hpp"

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>

namespace terreate::asset::detail {

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
auto makeLayoutError(TextShapeError error, const char *operation, const std::string &detail)
    -> Error {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

auto layoutFail(TextShapeError error, const char *operation, const std::string &detail)
    -> std::unexpected<Error> {
  return std::unexpected(makeLayoutError(error, operation, detail));
}

auto str(std::uint64_t value) -> std::string { return std::to_string(value); }

auto isEnumerator(BreakKind value) noexcept -> bool {
  return value == BreakKind::optional || value == BreakKind::mandatory;
}
auto isEnumerator(OverflowPolicy value) noexcept -> bool {
  return value == OverflowPolicy::allow || value == OverflowPolicy::error;
}
auto isEnumerator(LineHeightMode value) noexcept -> bool {
  return value == LineHeightMode::from_fonts || value == LineHeightMode::fixed_px;
}

auto checkCommonOptions(const CommonOptions &options, const char *operation)
    -> terreate::Result<void> {
  if (std::isnan(options.max_width_px) || !(options.max_width_px > 0.0F))
    return layoutFail(TextShapeError::invalid_layout_options, operation,
                      "max_width_px is NaN or not above 0 (use kNoWrap for no wrapping)");
  if (!std::isfinite(options.em_pixels) || !(options.em_pixels > 0.0F))
    return layoutFail(TextShapeError::invalid_layout_options, operation,
                      "em_pixels is not finite and above 0");
  if (!isEnumerator(options.overflow) || !isEnumerator(options.line_height.mode))
    return layoutFail(TextShapeError::invalid_layout_options, operation,
                      "the overflow policy or the line height mode is not an enumerator");
  if (options.line_height.mode == LineHeightMode::fixed_px &&
      (!std::isfinite(options.line_height.px) || !(options.line_height.px > 0.0F)))
    return layoutFail(TextShapeError::invalid_layout_options, operation,
                      "a fixed line height is not finite and above 0");
  if (options.max_lines == 0)
    return layoutFail(TextShapeError::invalid_layout_options, operation, "max_lines is 0");
  return {};
}

auto checkLimits(const ShapeResult &shaped, const ShapeLimits &limits, const char *operation)
    -> terreate::Result<void> {
  if (shaped.runs.size() > limits.max_runs)
    return layoutFail(TextShapeError::limit_exceeded, operation,
                      str(shaped.runs.size()) + " runs, above max_runs " + str(limits.max_runs));
  if (shaped.glyphs.size() > limits.max_glyphs)
    return layoutFail(TextShapeError::limit_exceeded, operation,
                      str(shaped.glyphs.size()) + " glyphs, above max_glyphs " +
                          str(limits.max_glyphs));
  return {};
}

// Sorted, strictly increasing, in range, hang ranges inside the gap to the previous break.
auto checkBreaks(std::span<const BreakOpportunity> breaks, const ShapeResult &shaped,
                 const ShapeLimits &limits, const char *operation) -> terreate::Result<void> {
  if (breaks.size() > limits.max_text_bytes)
    return layoutFail(TextShapeError::limit_exceeded, operation,
                      str(breaks.size()) + " breaks, above max_text_bytes " +
                          str(limits.max_text_bytes));
  const std::uint32_t text_end = shaped.runs.empty() ? 0 : shaped.runs.back().text_end;
  std::uint32_t previous = 0;
  for (std::size_t i = 0; i < breaks.size(); ++i) {
    const BreakOpportunity &b = breaks[i];
    const std::string at = "break " + str(i) + ": ";
    if (!isEnumerator(b.kind))
      return layoutFail(TextShapeError::invalid_break_opportunity, operation,
                        at + "the kind is not an enumerator");
    if (b.text_offset <= previous)
      return layoutFail(TextShapeError::invalid_break_opportunity, operation,
                        at + "the offset is 0 or not above the previous offset");
    if (!shaped.runs.empty() && b.text_offset > text_end)
      return layoutFail(TextShapeError::invalid_break_opportunity, operation,
                        at + "the offset is above the end of the text of the runs");
    if (b.hang_begin < previous || b.hang_begin > b.text_offset)
      return layoutFail(TextShapeError::invalid_break_opportunity, operation,
                        at + "hang_begin is not between the previous offset and the offset");
    previous = b.text_offset;
  }
  return {};
}

auto toFloat(double value, const char *what, const char *operation) -> terreate::Result<float> {
  if (!std::isfinite(value) ||
      std::fabs(value) > static_cast<double>(std::numeric_limits<float>::max()))
    return layoutFail(TextShapeError::size_overflow, operation,
                      std::string(what) + " does not fit a float");
  return static_cast<float>(value);
}

auto makeRunInfos(const ShapeResult &shaped, const FontSet &set, double em, const char *operation)
    -> terreate::Result<std::vector<RunInfo>> {
  std::vector<RunInfo> infos;
  infos.reserve(shaped.runs.size());
  for (std::size_t i = 0; i < shaped.runs.size(); ++i) {
    const ShapedRun &run = shaped.runs[i];
    const FontFace *face = set.find(run.font);
    if (face == nullptr)
      return layoutFail(TextShapeError::unknown_font, operation,
                        "run " + str(i) + ": font " + str(run.font.value) +
                            " is not in the font set");
    if (!(run.units == face->units))
      return layoutFail(TextShapeError::invalid_run, operation,
                        "run " + str(i) + ": units_per_em differs from the face's");
    if (run.units.units_per_em == 0)
      return std::unexpected(Error{make_error_code(FontError::zero_units_per_em), operation,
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

bool LineBreaker::allowed(std::uint32_t boundary) const noexcept {
  if (logical_ || boundary >= count())
    return true;
  const ShapedCluster &after = clusters_[boundary];
  return after.run != clusters_[boundary - 1].run || !runs_[after.run].rtl;
}

const BreakOpportunity *LineBreaker::breakAt(std::uint32_t boundary) const noexcept {
  const std::uint32_t index = break_at_[boundary];
  return index == kNoBreak ? nullptr : &breaks_[index];
}

bool LineBreaker::isCandidate(std::uint32_t boundary) const noexcept {
  return allowed(boundary) && (boundary == count() || break_at_[boundary] != kNoBreak);
}

// The text offset a break must have to apply before cluster `boundary` (the end of the text at
// `count()`): the start of the run for the first cluster of a run, the start of the cluster inside
// a left to right run (or anywhere in logical order), and (to find mandatory breaks inside a right
// to left run of the glyph order) the start of the cluster before it there.
std::uint32_t LineBreaker::boundaryOffset(std::uint32_t boundary) const noexcept {
  if (boundary >= count())
    return shaped_.runs.back().text_end;
  const ShapedCluster &after = clusters_[boundary];
  if (after.run != clusters_[boundary - 1].run)
    return shaped_.runs[after.run].text_begin;
  return !logical_ && runs_[after.run].rtl ? clusters_[boundary - 1].text_begin : after.text_begin;
}

void LineBreaker::prepare(std::vector<ShapedCluster> clusters, std::vector<RunInfo> runs) {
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

terreate::Result<void> LineBreaker::matchBreaks() {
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
      return layoutFail(TextShapeError::invalid_break_opportunity, operation_,
                        "break " + str(i) + ": a mandatory break inside a right to left run");
  }
  return {};
}

void LineBreaker::buildCandidates() {
  next_candidate_.assign(clusters_.size() + 2, kNoBreak);
  for (std::uint32_t j = count(); j >= 1; --j)
    next_candidate_[j] = isCandidate(j) ? j : next_candidate_[j + 1];
}

void LineBreaker::beginLine(std::uint32_t start) {
  line_start_ = start;
  line_run_ = clusters_[start].run;
  line_before_ = cumulative_[start] - clusters_[start].advance_x;
  closed_[line_run_] = 0.0;
  closed_valid_ = line_run_;
}

// Completes the run segments of the line up to (not including) `run`.
void LineBreaker::ensureClosed(std::size_t run) {
  while (closed_valid_ < run) {
    const std::int64_t segment =
        runs_[closed_valid_].total_units - (closed_valid_ == line_run_ ? line_before_ : 0);
    closed_[closed_valid_ + 1] = closed_[closed_valid_] + pixels(segment, closed_valid_);
    ++closed_valid_;
  }
}

// The width of the clusters [line_start_, end), end above line_start_.
double LineBreaker::widthTo(std::uint32_t end) {
  const std::size_t run = clusters_[end - 1].run;
  ensureClosed(run);
  const std::int64_t units = cumulative_[end - 1] - (run == line_run_ ? line_before_ : 0);
  return closed_[run] + pixels(units, run);
}

bool LineBreaker::hangs(const ShapedCluster &cluster,
                        const BreakOpportunity &opportunity) const noexcept {
  return (logical_ || !runs_[cluster.run].rtl) && cluster.text_begin >= opportunity.hang_begin &&
         cluster.text_end <= opportunity.text_offset;
}

// The end of the clusters that count for the line [line_start_, end) when it ends at
// `opportunity`: the start of the hang region (computed once per boundary: hang ranges of
// different opportunities do not overlap, so all walks together are linear), not before the line.
std::uint32_t LineBreaker::inkEnd(std::uint32_t end, const BreakOpportunity *opportunity) {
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

std::uint32_t LineBreaker::hangFirst(std::uint32_t end) { return inkEnd(end, breakAt(end)); }

// The width of clusters [line_start_, end) from the prefix sums: within rounding error of the sum.
double LineBreaker::approxWidth(std::uint32_t end) const noexcept {
  return approx_[end] - approx_[line_start_];
}

// A bound on the rounding error of approxWidth (at most n additions of relative error 2^-53).
double LineBreaker::tolerance(double approx) noexcept { return (approx * 1e-9) + 1e-9; }

// Whether the width of [line_start_, end) is at most the maximum: exact, but the sum of run
// segments is only made when the prefix sums cannot tell.
bool LineBreaker::fitsAt(std::uint32_t end) {
  const double tol = tolerance(approx_[end]);
  const double approx = approxWidth(end);
  if (approx > max_width_ + tol)
    return false;
  if (approx < max_width_ - tol)
    return true;
  return widthTo(end) <= max_width_;
}

// The exact width of the line [line_start_, end) without its hanging clusters.
double LineBreaker::inkWidth(std::uint32_t end, const BreakOpportunity *opportunity) {
  const std::uint32_t ink_end = inkEnd(end, opportunity);
  return ink_end == line_start_ ? 0.0 : widthTo(ink_end);
}

// As inkWidth, but infinity when the width is clearly above the maximum (no run segments summed).
double LineBreaker::inkWidthBounded(std::uint32_t end, const BreakOpportunity *opportunity) {
  const std::uint32_t ink_end = inkEnd(end, opportunity);
  if (ink_end == line_start_)
    return 0.0;
  if (approxWidth(ink_end) > max_width_ + tolerance(approx_[ink_end]))
    return std::numeric_limits<double>::infinity();
  return widthTo(ink_end);
}

std::uint32_t LineBreaker::firstAllowedAfterStart() const noexcept {
  std::uint32_t boundary = line_start_ + 1;
  while (!allowed(boundary))
    ++boundary;
  return boundary;
}

// No candidate fits: break between clusters where the width allows, or take one unit.
Decision LineBreaker::decideEmergency(std::uint32_t first_candidate) {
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

Decision LineBreaker::decide() {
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

Decision LineBreaker::decideLine(std::uint32_t start) {
  beginLine(start);
  return decide();
}

LineMetrics LineBreaker::lineMetrics(std::uint32_t end) const noexcept {
  LineMetrics metrics;
  for (std::size_t r = line_run_; r <= clusters_[end - 1].run; ++r) {
    metrics.ascent = std::max(metrics.ascent, runs_[r].ascent);
    metrics.descent = std::max(metrics.descent, runs_[r].descent);
    metrics.gap = std::max(metrics.gap, runs_[r].gap);
  }
  return metrics;
}

} // namespace terreate::asset::detail
