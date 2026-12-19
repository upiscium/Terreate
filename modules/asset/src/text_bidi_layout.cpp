#include <terreate/asset/text_bidi_layout.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include <terreate/asset/text_bidi.hpp>

#include "text_layout_core.hpp"

namespace terreate::asset {

namespace {

struct CodepointRange {
  char32_t first;
  char32_t last;
};

// The classes S and B (rule L1 always resets them), Unicode 17.0.
constexpr CodepointRange kSeparators[] = {
    {0x0009, 0x0009}, {0x000A, 0x000B}, {0x000D, 0x000D},
    {0x001C, 0x001F}, {0x0085, 0x0085}, {0x2029, 0x2029},
};

// The classes WS, BN, LRE, RLE, PDF, LRO, RLO, LRI, RLI, FSI and PDI, Unicode 17.0 (the BN list is
// that of DerivedBidiClass.txt, noncharacters and default ignorable unassigned code points
// included). Sorted.
constexpr CodepointRange kWhitespace[] = {
    {0x0000, 0x0008},   {0x000C, 0x000C},     {0x000E, 0x001B},   {0x0020, 0x0020},
    {0x007F, 0x0084},   {0x0086, 0x009F},     {0x00AD, 0x00AD},   {0x1680, 0x1680},
    {0x180E, 0x180E},   {0x2000, 0x200D},     {0x2028, 0x2028},   {0x202A, 0x202E},
    {0x205F, 0x2069},   {0x206A, 0x206F},     {0x3000, 0x3000},   {0xFDD0, 0xFDEF},
    {0xFEFF, 0xFEFF},   {0xFFF0, 0xFFF8},     {0xFFFE, 0xFFFF},   {0x1BCA0, 0x1BCA3},
    {0x1D173, 0x1D17A}, {0x1FFFE, 0x1FFFF},   {0x2FFFE, 0x2FFFF}, {0x3FFFE, 0x3FFFF},
    {0x4FFFE, 0x4FFFF}, {0x5FFFE, 0x5FFFF},   {0x6FFFE, 0x6FFFF}, {0x7FFFE, 0x7FFFF},
    {0x8FFFE, 0x8FFFF}, {0x9FFFE, 0x9FFFF},   {0xAFFFE, 0xAFFFF}, {0xBFFFE, 0xBFFFF},
    {0xCFFFE, 0xCFFFF}, {0xDFFFE, 0xE00FF},   {0xE01F0, 0xE0FFF}, {0xEFFFE, 0xEFFFF},
    {0xFFFFE, 0xFFFFF}, {0x10FFFE, 0x10FFFF},
};

template <std::size_t N>
bool inRanges(const CodepointRange (&ranges)[N], char32_t codepoint) noexcept {
  const auto found = std::upper_bound(
      std::begin(ranges), std::end(ranges), codepoint,
      [](char32_t value, const CodepointRange &range) { return value < range.first; });
  return found != std::begin(ranges) && codepoint <= (found - 1)->last;
}

using detail::str;

constexpr const char *kOperation = "layoutBidiLines";

std::unexpected<Error> fail(TextShapeError error, const std::string &detail) {
  return detail::layoutFail(error, kOperation, detail);
}

bool isEnumerator(BidiAlignment value) noexcept {
  return value == BidiAlignment::left || value == BidiAlignment::center ||
         value == BidiAlignment::right || value == BidiAlignment::start ||
         value == BidiAlignment::end;
}

terreate::Result<void> checkOptions(const BidiLayoutOptions &options) {
  if (auto checked =
          detail::checkCommonOptions({options.max_width_px, options.em_pixels, options.line_height,
                                      options.overflow, options.max_lines},
                                     kOperation);
      !checked)
    return checked;
  if (!isEnumerator(options.alignment))
    return fail(TextShapeError::invalid_layout_options, "the alignment is not an enumerator");
  return {};
}

// Partition of the text, levels 0 or 1.
terreate::Result<void> checkParagraphs(std::span<const BidiParagraph> paragraphs,
                                       std::size_t text_size) {
  std::uint32_t expected = 0;
  for (std::size_t i = 0; i < paragraphs.size(); ++i) {
    const BidiParagraph &p = paragraphs[i];
    const std::string at = "paragraph " + str(i) + ": ";
    if (p.text_begin != expected)
      return fail(TextShapeError::invalid_run,
                  at + "does not start where the previous paragraph ended (or at byte 0)");
    if (p.text_end <= p.text_begin)
      return fail(TextShapeError::invalid_run, at + "is empty");
    if (p.base_level > 1)
      return fail(TextShapeError::invalid_run, at + "the base level is not 0 or 1");
    expected = p.text_end;
  }
  if (expected != text_size)
    return fail(TextShapeError::invalid_run, "the paragraphs do not end at the end of the text (" +
                                                 str(expected) + " of " + str(text_size) +
                                                 " bytes)");
  return {};
}

// The index of the paragraph that holds byte `offset` (offset below the text size).
std::size_t paragraphOf(std::span<const BidiParagraph> paragraphs, std::uint32_t offset) {
  const auto found = std::upper_bound(
      paragraphs.begin(), paragraphs.end(), offset,
      [](std::uint32_t value, const BidiParagraph &p) { return value < p.text_begin; });
  return static_cast<std::size_t>(found - paragraphs.begin()) - 1;
}

terreate::Result<void> checkRuns(const ShapeResult &shaped, std::string_view text,
                                 std::span<const BidiParagraph> paragraphs) {
  for (std::size_t r = 0; r < shaped.runs.size(); ++r) {
    const ShapedRun &run = shaped.runs[r];
    const std::string at = "run " + str(r) + ": ";
    if (run.text_end > text.size() || paragraphs.empty())
      return fail(TextShapeError::invalid_run, at + "the text range is outside the text");
    if (run.bidi_level > kMaxBidiLevel ||
        ((run.bidi_level & 1U) != 0) != (run.direction == Direction::rtl))
      return fail(TextShapeError::invalid_run,
                  at + "bidi_level is above 125 or its parity does not match the direction");
    const BidiParagraph &p = paragraphs[paragraphOf(paragraphs, run.text_begin)];
    if (run.bidi_level < p.base_level)
      return fail(TextShapeError::invalid_run,
                  at + "bidi_level is below the base level of its paragraph");
  }
  return {};
}

// The break list with every paragraph end (but the last, the end of the text) made a mandatory
// break; the hang range of an opportunity is limited to its paragraph.
std::vector<BreakOpportunity> mergeParagraphBreaks(std::span<const BreakOpportunity> breaks,
                                                   std::span<const BidiParagraph> paragraphs) {
  std::vector<BreakOpportunity> merged;
  merged.reserve(breaks.size() + paragraphs.size());
  std::size_t next = 0; // the paragraph whose end is the next one to emit
  std::uint32_t last_end = 0;
  const std::size_t inner = paragraphs.empty() ? 0 : paragraphs.size() - 1;
  const auto clamp = [&last_end](BreakOpportunity b) {
    b.hang_begin = std::max(b.hang_begin, last_end);
    return b;
  };
  const auto emitBoundariesBefore = [&](std::uint32_t offset) {
    while (next < inner && paragraphs[next].text_end < offset) {
      const std::uint32_t end = paragraphs[next].text_end;
      merged.push_back(clamp({end, BreakKind::mandatory, end}));
      last_end = end;
      ++next;
    }
  };
  for (const BreakOpportunity &b : breaks) {
    emitBoundariesBefore(b.text_offset);
    BreakOpportunity out = clamp(b);
    if (next < inner && paragraphs[next].text_end == b.text_offset) {
      out.kind = BreakKind::mandatory;
      merged.push_back(out);
      last_end = b.text_offset;
      ++next;
    } else {
      merged.push_back(out);
    }
  }
  emitBoundariesBefore(std::numeric_limits<std::uint32_t>::max());
  return merged;
}

// The L1 class of each cluster, from the code points of its text.
std::vector<BidiResetClass> classifyClusters(const std::vector<ShapedCluster> &clusters,
                                             const std::vector<DecodedCodepoint> &codepoints) {
  std::vector<BidiResetClass> classes(clusters.size(), BidiResetClass::other);
  for (std::size_t k = 0; k < clusters.size(); ++k) {
    const ShapedCluster &cluster = clusters[k];
    auto it = std::lower_bound(
        codepoints.begin(), codepoints.end(), cluster.text_begin,
        [](const DecodedCodepoint &c, std::uint32_t offset) { return c.byte_offset < offset; });
    bool any = false;
    bool all_reset = true;
    bool any_separator = false;
    for (; it != codepoints.end() && it->byte_offset < cluster.text_end; ++it) {
      const BidiResetClass cls = bidiResetClass(it->cp);
      any = true;
      all_reset = all_reset && cls != BidiResetClass::other;
      any_separator = any_separator || cls == BidiResetClass::separator;
    }
    if (any && all_reset)
      classes[k] = any_separator ? BidiResetClass::separator : BidiResetClass::whitespace;
  }
  return classes;
}

// A segment while a line is built: a range of clusters of the logical sequence.
struct LogicalSegment {
  std::uint32_t first = 0; // first cluster (logical index)
  std::uint32_t last = 0;  // one past the last cluster
  std::uint32_t run = 0;
  std::uint8_t level = 0;
  bool single = false; // one cluster only: the level's parity differs from the run's direction
  std::int64_t units = 0;
};

class BidiLayouter {
public:
  BidiLayouter(const ShapeResult &shaped, std::span<const BidiParagraph> paragraphs,
               std::span<const BreakOpportunity> merged_breaks, const BidiLayoutOptions &options)
      : shaped_(shaped), paragraphs_(paragraphs), options_(options),
        em_(static_cast<double>(options.em_pixels)),
        max_width_(static_cast<double>(options.max_width_px)),
        breaker_(shaped, merged_breaks, {em_, max_width_}, true, kOperation) {}

  terreate::Result<BidiTextLayout> layout(std::vector<ShapedCluster> logical_clusters,
                                          std::vector<detail::RunInfo> runs,
                                          const std::vector<DecodedCodepoint> &codepoints);

private:
  const ShapeResult &shaped_;
  std::span<const BidiParagraph> paragraphs_;
  const BidiLayoutOptions &options_;
  double em_;
  double max_width_;
  detail::LineBreaker breaker_;
  std::vector<BidiResetClass> classes_{};

  [[nodiscard]] double inkOffset(double width, bool rtl_paragraph) const noexcept;
  terreate::Result<BidiLine> makeLine(std::uint32_t start, const detail::Decision &decision,
                                      double top, double &height);
  terreate::Result<std::vector<LogicalSegment>>
  logicalSegments(std::uint32_t start, std::uint32_t end, const BidiParagraph &paragraph);
};

// The clusters of a right to left run reversed: logical order.
std::vector<ShapedCluster> toLogicalOrder(std::vector<ShapedCluster> clusters,
                                          const ShapeResult &shaped) {
  std::size_t begin = 0;
  while (begin < clusters.size()) {
    std::size_t end = begin + 1;
    while (end < clusters.size() && clusters[end].run == clusters[begin].run)
      ++end;
    if (shaped.runs[clusters[begin].run].direction == Direction::rtl)
      std::reverse(clusters.begin() + static_cast<std::ptrdiff_t>(begin),
                   clusters.begin() + static_cast<std::ptrdiff_t>(end));
    begin = end;
  }
  return clusters;
}

// Rule L2 on the segments of one line: the order (indices into `levels`) left to right.
std::vector<std::uint32_t> visualOrder(const std::vector<std::uint8_t> &levels) {
  std::vector<std::uint32_t> order(levels.size());
  std::iota(order.begin(), order.end(), std::uint32_t{0});
  std::uint8_t highest = 0;
  std::uint8_t lowest_odd = std::numeric_limits<std::uint8_t>::max();
  for (const std::uint8_t level : levels) {
    highest = std::max(highest, level);
    if ((level & 1U) != 0)
      lowest_odd = std::min(lowest_odd, level);
  }
  if (lowest_odd == std::numeric_limits<std::uint8_t>::max())
    return order; // no odd level: nothing is reversed
  for (int k = highest; k >= lowest_odd; --k) {
    std::size_t i = 0;
    while (i < order.size()) {
      if (levels[order[i]] < k) {
        ++i;
        continue;
      }
      std::size_t j = i;
      while (j < order.size() && levels[order[j]] >= k)
        ++j;
      std::reverse(order.begin() + static_cast<std::ptrdiff_t>(i),
                   order.begin() + static_cast<std::ptrdiff_t>(j));
      i = j;
    }
  }
  return order;
}

// The segments of the line [start, end) in logical order, after rule L1.
terreate::Result<std::vector<LogicalSegment>>
BidiLayouter::logicalSegments(std::uint32_t start, std::uint32_t end,
                              const BidiParagraph &paragraph) {
  const std::vector<ShapedCluster> &clusters = breaker_.clusters();
  const std::uint32_t count = end - start;
  std::vector<std::uint8_t> levels(count);
  for (std::uint32_t k = start; k < end; ++k) {
    const ShapedCluster &cluster = clusters[k];
    if (cluster.text_begin < paragraph.text_begin || cluster.text_end > paragraph.text_end)
      return fail(TextShapeError::invalid_run, "a cluster at byte " + str(cluster.text_begin) +
                                                   " crosses the boundary of its paragraph");
    const std::uint8_t level = shaped_.runs[cluster.run].bidi_level;
    if (level < paragraph.base_level)
      return fail(TextShapeError::invalid_run,
                  "a cluster at byte " + str(cluster.text_begin) +
                      " has a level below the base level of its paragraph");
    levels[k - start] = level;
  }
  // L1: from the end of the line backwards.
  bool reset = true;
  for (std::uint32_t k = end; k > start; --k) {
    switch (classes_[k - 1]) {
    case BidiResetClass::separator:
      levels[k - 1 - start] = paragraph.base_level;
      reset = true;
      break;
    case BidiResetClass::whitespace:
      if (reset)
        levels[k - 1 - start] = paragraph.base_level;
      break;
    case BidiResetClass::other:
      reset = false;
      break;
    }
  }
  std::vector<LogicalSegment> segments;
  for (std::uint32_t k = start; k < end; ++k) {
    const ShapedCluster &cluster = clusters[k];
    const std::uint8_t level = levels[k - start];
    const bool run_rtl = shaped_.runs[cluster.run].direction == Direction::rtl;
    const bool single = ((level & 1U) != 0) != run_rtl;
    if (!segments.empty() && !single && !segments.back().single &&
        segments.back().run == cluster.run && segments.back().level == level) {
      segments.back().last = k + 1;
      segments.back().units += cluster.advance_x;
      continue;
    }
    LogicalSegment segment;
    segment.first = k;
    segment.last = k + 1;
    segment.run = cluster.run;
    segment.level = level;
    segment.single = single;
    segment.units = cluster.advance_x;
    segments.push_back(segment);
  }
  return segments;
}

// The x of the start of the ink inside the maximum width (for the alignment).
double BidiLayouter::inkOffset(double width, bool rtl_paragraph) const noexcept {
  if (!std::isfinite(max_width_) || width >= max_width_)
    return 0.0;
  bool to_right = false;
  bool centre = false;
  switch (options_.alignment) {
  case BidiAlignment::center:
    centre = true;
    break;
  case BidiAlignment::right:
    to_right = true;
    break;
  case BidiAlignment::start:
    to_right = rtl_paragraph;
    break;
  case BidiAlignment::end:
    to_right = !rtl_paragraph;
    break;
  case BidiAlignment::left:
    break;
  }
  if (centre)
    return (max_width_ - width) / 2.0;
  return to_right ? max_width_ - width : 0.0;
}

terreate::Result<BidiLine> BidiLayouter::makeLine(std::uint32_t start,
                                                  const detail::Decision &decision, double top,
                                                  double &height) {
  const std::uint32_t end = decision.end;
  const std::vector<ShapedCluster> &clusters = breaker_.clusters();
  const BidiParagraph &paragraph =
      paragraphs_[paragraphOf(paragraphs_, clusters[start].text_begin)];
  const bool rtl_paragraph = (paragraph.base_level & 1U) != 0;

  // The hanging clusters must be what rule L1 resets.
  const std::uint32_t hang_first = breaker_.hangFirst(end);
  for (std::uint32_t k = hang_first; k < end; ++k) {
    if (classes_[k] == BidiResetClass::other)
      return fail(TextShapeError::invalid_break_opportunity,
                  "a hanging character at byte " + str(clusters[k].text_begin) +
                      " is not white space, an isolate or explicit control, a boundary neutral "
                      "or a separator: rule L1 would not reset it to the paragraph level");
  }

  auto logical = logicalSegments(start, end, paragraph);
  if (!logical)
    return std::unexpected(logical.error());
  std::vector<std::uint8_t> levels;
  levels.reserve(logical->size());
  for (const LogicalSegment &segment : *logical)
    levels.push_back(segment.level);
  const std::vector<std::uint32_t> order = visualOrder(levels);

  BidiLine line;
  line.paragraph_level = paragraph.base_level;
  line.segments.reserve(order.size());
  double x = 0.0;
  for (const std::uint32_t index : order) {
    const LogicalSegment &segment = (*logical)[index];
    const bool run_rtl = shaped_.runs[segment.run].direction == Direction::rtl;
    LineSegment out;
    out.run = segment.run;
    out.glyph_begin =
        run_rtl ? clusters[segment.last - 1].glyph_begin : clusters[segment.first].glyph_begin;
    out.glyph_end =
        run_rtl ? clusters[segment.first].glyph_end : clusters[segment.last - 1].glyph_end;
    out.level = segment.level;
    const double width = breaker_.pixels(segment.units, segment.run);
    const auto x_float = detail::toFloat(x, "a segment position", kOperation);
    const auto w_float = detail::toFloat(width, "a segment width", kOperation);
    if (!x_float || !w_float)
      return std::unexpected(!x_float ? x_float.error() : w_float.error());
    out.x_px = *x_float;
    out.width_px = *w_float;
    line.segments.push_back(out);
    x += width;
  }

  // The width of the hanging glyphs: one binary64 value per run piece, as the width of the line.
  double hang = 0.0;
  for (std::uint32_t k = hang_first; k < end;) {
    std::int64_t units = 0;
    const std::uint32_t run = clusters[k].run;
    for (; k < end && clusters[k].run == run; ++k)
      units += clusters[k].advance_x;
    hang += breaker_.pixels(units, run);
  }

  line.text_begin = clusters[start].text_begin;
  line.text_end = clusters[start].text_end;
  for (std::uint32_t k = start; k < end; ++k) {
    line.text_begin = std::min(line.text_begin, clusters[k].text_begin);
    line.text_end = std::max(line.text_end, clusters[k].text_end);
  }
  const detail::LineMetrics metrics = breaker_.lineMetrics(end);
  height = options_.line_height.mode == LineHeightMode::fixed_px
               ? static_cast<double>(options_.line_height.px)
               : metrics.ascent + metrics.descent + metrics.gap;
  const double ink_x = inkOffset(decision.width, rtl_paragraph);
  const double left_edge = rtl_paragraph ? ink_x - hang : ink_x;
  const auto width = detail::toFloat(decision.width, "a line width", kOperation);
  const auto hang_width = detail::toFloat(hang, "a hanging width", kOperation);
  const auto offset = detail::toFloat(left_edge, "a line offset", kOperation);
  const auto baseline = detail::toFloat(top + metrics.ascent, "a baseline", kOperation);
  const auto ascent = detail::toFloat(metrics.ascent, "an ascent", kOperation);
  const auto descent = detail::toFloat(metrics.descent, "a descent", kOperation);
  if (!width || !hang_width || !offset || !baseline || !ascent || !descent)
    return std::unexpected(!width        ? width.error()
                           : !hang_width ? hang_width.error()
                           : !offset     ? offset.error()
                           : !baseline   ? baseline.error()
                           : !ascent     ? ascent.error()
                                         : descent.error());
  line.width_px = *width;
  line.hang_width_px = *hang_width;
  line.x_offset_px = *offset;
  line.baseline_y_px = *baseline;
  line.ascent_px = *ascent;
  line.descent_px = *descent;
  return line;
}

terreate::Result<BidiTextLayout>
BidiLayouter::layout(std::vector<ShapedCluster> logical_clusters, std::vector<detail::RunInfo> runs,
                     const std::vector<DecodedCodepoint> &codepoints) {
  BidiTextLayout layout;
  layout.em_pixels = options_.em_pixels;
  breaker_.prepare(std::move(logical_clusters), std::move(runs));
  if (breaker_.count() == 0)
    return layout;
  classes_ = classifyClusters(breaker_.clusters(), codepoints);
  if (auto matched = breaker_.matchBreaks(); !matched)
    return std::unexpected(matched.error());
  breaker_.buildCandidates();
  double top = 0.0;
  double widest = 0.0;
  for (std::uint32_t start = 0; start < breaker_.count();) {
    const detail::Decision decision = breaker_.decideLine(start);
    if (decision.overflow && options_.overflow == OverflowPolicy::error)
      return fail(TextShapeError::layout_overflow, "line " + str(layout.lines.size()) +
                                                       " cannot be broken and is wider than " +
                                                       "max_width_px");
    if (layout.lines.size() >= options_.max_lines)
      return fail(TextShapeError::limit_exceeded,
                  "more lines than max_lines " + str(options_.max_lines));
    double height = 0.0;
    auto line = makeLine(start, decision, top, height);
    if (!line)
      return std::unexpected(line.error());
    layout.lines.push_back(std::move(*line));
    top += height;
    widest = std::max(widest, decision.width);
    start = decision.end;
  }
  const auto width = detail::toFloat(widest, "the layout width", kOperation);
  const auto total = detail::toFloat(top, "the layout height", kOperation);
  if (!width)
    return std::unexpected(width.error());
  if (!total)
    return std::unexpected(total.error());
  layout.width_px = *width;
  layout.height_px = *total;
  return layout;
}

} // namespace

auto bidiResetClass(char32_t codepoint) noexcept -> BidiResetClass {
  if (inRanges(kSeparators, codepoint))
    return BidiResetClass::separator;
  if (inRanges(kWhitespace, codepoint))
    return BidiResetClass::whitespace;
  return BidiResetClass::other;
}

auto layoutBidiLines(const ShapeResult &shaped, std::string_view text, Utf8Policy utf8,
                     std::span<const BidiParagraph> paragraphs,
                     std::span<const BreakOpportunity> breaks, const FontSet &set,
                     const BidiLayoutOptions &options, const ShapeLimits &limits)
    -> terreate::Result<BidiTextLayout> {
  if (auto checked = checkOptions(options); !checked)
    return std::unexpected(checked.error());
  if (auto checked = detail::checkLimits(shaped, limits, kOperation); !checked)
    return std::unexpected(checked.error());
  if (text.size() > limits.max_text_bytes)
    return fail(TextShapeError::text_too_long,
                str(text.size()) + " bytes, above max_text_bytes " + str(limits.max_text_bytes));
  if (utf8 != Utf8Policy::error && utf8 != Utf8Policy::replace_fffd)
    return fail(TextShapeError::invalid_policy, "the Utf8Policy is not an enumerator");
  if (auto checked = checkParagraphs(paragraphs, text.size()); !checked)
    return std::unexpected(checked.error());
  if (auto checked = detail::checkBreaks(breaks, shaped, limits, kOperation); !checked)
    return std::unexpected(checked.error());
  try {
    std::vector<DecodedCodepoint> codepoints;
    if (auto decoded = decodeUtf8(text, utf8, codepoints, limits); !decoded)
      return std::unexpected(decoded.error());
    auto clusters = buildClusters(shaped);
    if (!clusters)
      return std::unexpected(clusters.error());
    auto runs =
        detail::makeRunInfos(shaped, set, static_cast<double>(options.em_pixels), kOperation);
    if (!runs)
      return std::unexpected(runs.error());
    if (auto checked = checkRuns(shaped, text, paragraphs); !checked)
      return std::unexpected(checked.error());
    const std::vector<BreakOpportunity> merged = mergeParagraphBreaks(breaks, paragraphs);
    BidiLayouter layouter(shaped, paragraphs, merged, options);
    return layouter.layout(toLogicalOrder(std::move(*clusters), shaped), std::move(*runs),
                           codepoints);
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

} // namespace terreate::asset
