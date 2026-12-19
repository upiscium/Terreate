#include <terreate/asset/text_layout.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <string>
#include <vector>

#include "text_layout_core.hpp"

namespace terreate::asset {
namespace {

using detail::checkBreaks;
using detail::checkCommonOptions;
using detail::checkLimits;
using detail::Decision;
using detail::LineBreaker;
using detail::LineMetrics;
using detail::str;
using detail::toFloat;

constexpr const char *kOperation = "layoutLines";

std::unexpected<Error> fail(TextShapeError error, const std::string &detail) {
  return detail::layoutFail(error, kOperation, detail);
}

bool isEnumerator(TextAlignment value) noexcept {
  return value == TextAlignment::left || value == TextAlignment::center ||
         value == TextAlignment::right;
}

terreate::Result<void> checkOptions(const LayoutOptions &options) {
  if (auto checked = checkCommonOptions({options.max_width_px, options.em_pixels,
                                         options.line_height, options.overflow, options.max_lines},
                                        kOperation);
      !checked)
    return checked;
  if (!isEnumerator(options.alignment))
    return fail(TextShapeError::invalid_layout_options,
                "the alignment, the overflow policy or the line height mode is not an enumerator");
  return {};
}

class Layouter {
public:
  Layouter(const ShapeResult &shaped, std::span<const BreakOpportunity> breaks,
           const LayoutOptions &options)
      : options_(options), em_(static_cast<double>(options.em_pixels)),
        max_width_(static_cast<double>(options.max_width_px)),
        breaker_(shaped, breaks, {em_, max_width_}, false, kOperation) {}

  terreate::Result<TextLayout> layout(std::vector<ShapedCluster> clusters,
                                      std::vector<detail::RunInfo> runs);

private:
  const LayoutOptions &options_;
  double em_;
  double max_width_;
  LineBreaker breaker_;

  [[nodiscard]] double xOffset(double width) const noexcept;
  terreate::Result<TextLine> makeLine(std::uint32_t start, const Decision &decision, double top,
                                      double &height);
};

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

terreate::Result<TextLine> Layouter::makeLine(std::uint32_t start, const Decision &decision,
                                              double top, double &height) {
  const std::uint32_t end = decision.end;
  const std::vector<ShapedCluster> &clusters = breaker_.clusters();
  TextLine line;
  line.glyph_begin = clusters[start].glyph_begin;
  line.glyph_end = clusters[end - 1].glyph_end;
  line.text_begin = clusters[start].text_begin;
  line.text_end = clusters[start].text_end;
  for (std::uint32_t k = start; k < end; ++k) {
    line.text_begin = std::min(line.text_begin, clusters[k].text_begin);
    line.text_end = std::max(line.text_end, clusters[k].text_end);
  }
  const LineMetrics metrics = breaker_.lineMetrics(end);
  height = options_.line_height.mode == LineHeightMode::fixed_px
               ? static_cast<double>(options_.line_height.px)
               : metrics.ascent + metrics.descent + metrics.gap;
  const auto width = toFloat(decision.width, "a line width", kOperation);
  const auto offset = toFloat(xOffset(decision.width), "a line offset", kOperation);
  const auto baseline = toFloat(top + metrics.ascent, "a baseline", kOperation);
  const auto ascent = toFloat(metrics.ascent, "an ascent", kOperation);
  const auto descent = toFloat(metrics.descent, "a descent", kOperation);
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
                                              std::vector<detail::RunInfo> runs) {
  TextLayout layout;
  layout.em_pixels = options_.em_pixels;
  breaker_.prepare(std::move(clusters), std::move(runs));
  if (breaker_.count() == 0)
    return layout;
  if (auto matched = breaker_.matchBreaks(); !matched)
    return std::unexpected(matched.error());
  breaker_.buildCandidates();
  double top = 0.0;
  double widest = 0.0;
  for (std::uint32_t start = 0; start < breaker_.count();) {
    const Decision decision = breaker_.decideLine(start);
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
    layout.lines.push_back(*line);
    top += height;
    widest = std::max(widest, decision.width);
    start = decision.end;
  }
  const auto width = toFloat(widest, "the layout width", kOperation);
  const auto total = toFloat(top, "the layout height", kOperation);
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
  if (auto checked = checkLimits(shaped, limits, kOperation); !checked)
    return std::unexpected(checked.error());
  if (auto checked = checkBreaks(breaks, shaped, limits, kOperation); !checked)
    return std::unexpected(checked.error());
  try {
    auto clusters = buildClusters(shaped);
    if (!clusters)
      return std::unexpected(clusters.error());
    auto runs =
        detail::makeRunInfos(shaped, set, static_cast<double>(options.em_pixels), kOperation);
    if (!runs)
      return std::unexpected(runs.error());
    Layouter layouter(shaped, breaks, options);
    return layouter.layout(std::move(*clusters), std::move(*runs));
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
}

} // namespace terreate::asset
