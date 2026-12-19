#ifndef TERREATE_ASSET_TEXT_LAYOUT_CORE_HPP
#define TERREATE_ASSET_TEXT_LAYOUT_CORE_HPP

// Internal (not installed): the greedy line breaker that layoutLines (text_layout.hpp) and
// layoutBidiLines (text_bidi_layout.hpp) share, with the checks and the binary64 arithmetic they
// have in common. The breaker works on a list of clusters in the order the caller gives it: for
// layoutLines the glyph order (a right to left run is one unbreakable unit), for layoutBidiLines
// the LOGICAL order (the glyph clusters of a right to left run reversed, every boundary between
// two clusters is a candidate). Both go through the same code, so the fit test is the same exact
// binary64 maths.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset::detail {

inline constexpr std::uint32_t kNoBreak = std::numeric_limits<std::uint32_t>::max();

[[nodiscard]] auto makeLayoutError(TextShapeError error, const char *operation,
                                   const std::string &detail) -> Error;
[[nodiscard]] auto layoutFail(TextShapeError error, const char *operation,
                              const std::string &detail) -> std::unexpected<Error>;
[[nodiscard]] auto str(std::uint64_t value) -> std::string;

[[nodiscard]] auto isEnumerator(BreakKind value) noexcept -> bool;
[[nodiscard]] auto isEnumerator(OverflowPolicy value) noexcept -> bool;
[[nodiscard]] auto isEnumerator(LineHeightMode value) noexcept -> bool;

// The options both layouts have: the width, the size, the line height, the overflow policy and the
// line count (the alignment is checked by the caller).
// The options both layouts have, as the caller names them.
struct CommonOptions {
  float max_width_px;
  float em_pixels;
  LineHeight line_height;
  OverflowPolicy overflow;
  std::uint32_t max_lines;
};
[[nodiscard]] auto checkCommonOptions(const CommonOptions &options, const char *operation)
    -> terreate::Result<void>;
[[nodiscard]] auto checkLimits(const ShapeResult &shaped, const ShapeLimits &limits,
                               const char *operation) -> terreate::Result<void>;
[[nodiscard]] auto checkBreaks(std::span<const BreakOpportunity> breaks, const ShapeResult &shaped,
                               const ShapeLimits &limits, const char *operation)
    -> terreate::Result<void>;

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

[[nodiscard]] inline auto toPixels(std::int64_t units, const UnitScale &scale) noexcept -> double {
  return (static_cast<double>(units) * scale.em) / scale.units_per_em;
}

[[nodiscard]] auto toFloat(double value, const char *what, const char *operation)
    -> terreate::Result<float>;
[[nodiscard]] auto makeRunInfos(const ShapeResult &shaped, const FontSet &set, double em,
                                const char *operation) -> terreate::Result<std::vector<RunInfo>>;

// The outcome of the decision for one line.
struct Decision {
  std::uint32_t end = 0; // one past the last cluster of the line
  double width = 0.0;    // the width without the hanging clusters, in pixels
  bool overflow = false; // the line is an unbreakable unit wider than the maximum
};

// The tallest ascent, the deepest descent and the largest gap of the runs of a line.
struct LineMetrics {
  double ascent = 0.0;
  double descent = 0.0;
  double gap = 0.0;
};

// The size the clusters are measured at and the width a line may have, in pixels.
struct BreakerScale {
  double em;
  double max_width;
};

class LineBreaker {
public:
  // `logical`: the clusters are in logical order and a break may fall between any two of them
  // (also inside a right to left run, where hanging applies too); otherwise a right to left run
  // is one unbreakable unit.
  LineBreaker(const ShapeResult &shaped, std::span<const BreakOpportunity> breaks,
              const BreakerScale &scale, bool logical, const char *operation)
      : shaped_(shaped), breaks_(breaks), em_(scale.em), max_width_(scale.max_width),
        logical_(logical), operation_(operation) {}

  void prepare(std::vector<ShapedCluster> clusters, std::vector<RunInfo> runs);
  [[nodiscard]] auto matchBreaks() -> terreate::Result<void>;
  void buildCandidates();

  // Decides the line that starts at cluster `start`.
  [[nodiscard]] auto decideLine(std::uint32_t start) -> Decision;
  // The tallest ascent etc. of the runs of the line [start of the last decideLine, end).
  [[nodiscard]] auto lineMetrics(std::uint32_t end) const noexcept -> LineMetrics;
  // The first cluster of the hanging region of the line that ends before boundary `end` (the
  // region [first, end) hangs; `first == end` when nothing hangs). Valid after decideLine.
  [[nodiscard]] auto hangFirst(std::uint32_t end) -> std::uint32_t;

  [[nodiscard]] auto count() const noexcept -> std::uint32_t {
    return static_cast<std::uint32_t>(clusters_.size());
  }
  [[nodiscard]] auto clusters() const noexcept -> const std::vector<ShapedCluster> & {
    return clusters_;
  }
  [[nodiscard]] auto runs() const noexcept -> const std::vector<RunInfo> & { return runs_; }
  [[nodiscard]] auto lineStart() const noexcept -> std::uint32_t { return line_start_; }
  [[nodiscard]] auto pixels(std::int64_t units, std::size_t run) const noexcept -> double {
    return toPixels(units, UnitScale{em_, runs_[run].units_per_em});
  }

private:
  const ShapeResult &shaped_;
  std::span<const BreakOpportunity> breaks_;
  double em_;
  double max_width_;
  bool logical_;
  const char *operation_;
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

  [[nodiscard]] bool allowed(std::uint32_t boundary) const noexcept;
  [[nodiscard]] bool isCandidate(std::uint32_t boundary) const noexcept;
  [[nodiscard]] const BreakOpportunity *breakAt(std::uint32_t boundary) const noexcept;
  [[nodiscard]] std::uint32_t boundaryOffset(std::uint32_t boundary) const noexcept;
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
};

} // namespace terreate::asset::detail

#endif // TERREATE_ASSET_TEXT_LAYOUT_CORE_HPP
