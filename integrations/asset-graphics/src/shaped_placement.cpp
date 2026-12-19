#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <vector>

namespace terreate::integration::asset_graphics {
namespace {

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
template <typename ErrorEnum>
terreate::Error fail(ErrorEnum error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

constexpr const char *kOperation = "placeShaped";
constexpr const char *kLayoutOperation = "placeLayout";

std::string atRun(std::size_t run) { return "run " + std::to_string(run); }
std::string atGlyph(std::size_t glyph) { return "glyph " + std::to_string(glyph); }

bool isEnumerator(PenRounding rounding) noexcept {
  return rounding == PenRounding::none || rounding == PenRounding::round_pen_to_pixel;
}

terreate::Result<void> checkOptions(const PlaceOptions &options) {
  if (!std::isfinite(options.origin_x) || !std::isfinite(options.origin_y))
    return std::unexpected(
        fail(GlyphInstanceError::invalid_placement, kOperation, "the pen origin is not finite"));
  if (!std::isfinite(options.em_pixels) || !(options.em_pixels > 0.0F))
    return std::unexpected(fail(GlyphInstanceError::invalid_placement, kOperation,
                                "em_pixels is not finite and above 0"));
  if (!isEnumerator(options.rounding))
    return std::unexpected(fail(GlyphInstanceError::invalid_options, kOperation,
                                "the rounding is not a PenRounding enumerator"));
  return {};
}

// The conversion of one quantity of font units: units * em / units_per_em in binary64 (the
// multiplication feeds a division, never an addition, so no fused multiply-add can change it).
double toPixels(std::int64_t units, double em, double units_per_em) noexcept {
  return static_cast<double>(units) * em / units_per_em;
}

// Half up: floor(v + 0.5).
double roundHalfUp(double value) noexcept { return std::floor(value + 0.5); }

std::optional<float> narrow(double value) noexcept {
  if (!(std::fabs(value) <= static_cast<double>(FLT_MAX)))
    return std::nullopt;
  return static_cast<float>(value);
}

// What one run is converted with.
struct RunScale {
  double em = 0.0;
  double units_per_em = 1.0;
};

// The face of `run` and the checks the arithmetic relies on.
terreate::Result<RunScale> scaleOfRun(const asset::ShapedRun &run, std::size_t index,
                                      const asset::ShapeResult &shaped, const asset::FontSet &set,
                                      double em) {
  const asset::FontFace *face = set.find(run.font);
  if (face == nullptr)
    return std::unexpected(fail(asset::TextShapeError::unknown_font, kOperation,
                                atRun(index) + ": font " + std::to_string(run.font.value) +
                                    " is not a face of the set"));
  if (run.units.units_per_em == 0 || !(run.units == face->units))
    return std::unexpected(fail(asset::TextShapeError::invalid_run, kOperation,
                                atRun(index) + ": units_per_em is 0 or differs from the face"));
  if (run.glyph_begin > run.glyph_end || run.glyph_end > shaped.glyphs.size())
    return std::unexpected(fail(asset::TextShapeError::invalid_run, kOperation,
                                atRun(index) + ": the glyph range is outside the result"));
  return RunScale{em, static_cast<double>(run.units.units_per_em)};
}

terreate::Result<void> checkGlyph(const asset::ShapedGlyph &glyph, const asset::ShapedRun &run,
                                  std::size_t index) {
  if (glyph.glyph.font != run.font)
    return std::unexpected(fail(asset::TextShapeError::invalid_shape_result, kOperation,
                                atGlyph(index) + " is of another font than its run"));
  if (glyph.x_advance < 0 || glyph.y_advance != 0)
    return std::unexpected(
        fail(asset::TextShapeError::invalid_shape_result, kOperation,
             atGlyph(index) + " has a negative x_advance or a y_advance other than 0"));
  return {};
}

// What every glyph of one placement shares: the y of the baseline, the size, the colour and the
// rounding.
struct Target {
  double origin_y;
  float em_pixels;
  std::array<std::uint8_t, 4> color;
  PenRounding rounding;
};

// A range of glyph indices of a result.
struct GlyphRange {
  std::size_t begin;
  std::size_t end;
};

// The final position of one glyph of a run whose pen is at `pen` font units.
terreate::Result<GlyphPlacement> placeGlyph(const asset::ShapedGlyph &glyph, std::int64_t pen,
                                            double run_x, const RunScale &scale,
                                            const Target &target, std::size_t index) {
  double x = run_x + toPixels(pen, scale.em, scale.units_per_em) +
             toPixels(glyph.x_offset, scale.em, scale.units_per_em);
  double y = target.origin_y + toPixels(glyph.y_offset, scale.em, scale.units_per_em);
  if (target.rounding == PenRounding::round_pen_to_pixel) {
    x = roundHalfUp(x);
    y = roundHalfUp(y);
  }
  const std::optional<float> x_float = narrow(x);
  const std::optional<float> y_float = narrow(y);
  if (!x_float || !y_float)
    return std::unexpected(fail(GlyphInstanceError::size_overflow, kOperation,
                                atGlyph(index) + ": the position does not fit a float"));
  GlyphPlacement placement;
  placement.glyph = glyph.glyph;
  placement.x = *x_float;
  placement.y = *y_float;
  placement.em_pixels = target.em_pixels;
  placement.color = target.color;
  return placement;
}

// Places the glyphs `range` of one run (the pen restarts at 0 at the first of them), appending to
// `out`, and advances `run_x` by their advance.
terreate::Result<void> placeRun(const asset::ShapeResult &shaped, const asset::ShapedRun &run,
                                const GlyphRange &range, const RunScale &scale,
                                const Target &target, double &run_x,
                                std::vector<GlyphPlacement> &out) {
  std::int64_t pen = 0;
  for (std::size_t i = range.begin; i < range.end; ++i) {
    const asset::ShapedGlyph &glyph = shaped.glyphs[i];
    if (auto checked = checkGlyph(glyph, run, i); !checked)
      return checked;
    auto placement = placeGlyph(glyph, pen, run_x, scale, target, i);
    if (!placement)
      return std::unexpected(placement.error());
    out.push_back(*placement); // capacity was reserved: no allocation
    if (glyph.x_advance > std::numeric_limits<std::int64_t>::max() - pen)
      return std::unexpected(fail(GlyphInstanceError::size_overflow, kOperation,
                                  atGlyph(i) + ": the pen does not fit 64 bits"));
    pen += glyph.x_advance;
  }
  run_x += toPixels(pen, scale.em, scale.units_per_em);
  return {};
}

std::size_t placedCount(const asset::ShapeResult &shaped) noexcept {
  std::size_t count = 0;
  for (const asset::ShapedRun &run : shaped.runs) {
    if (run.glyph_begin < run.glyph_end)
      count += run.glyph_end - run.glyph_begin;
  }
  return count;
}

terreate::Result<std::vector<RunScale>> resolveScales(const asset::ShapeResult &shaped,
                                                      const asset::FontSet &set, double em) {
  std::vector<RunScale> scales;
  scales.reserve(shaped.runs.size());
  for (std::size_t r = 0; r < shaped.runs.size(); ++r) {
    auto scale = scaleOfRun(shaped.runs[r], r, shaped, set, em);
    if (!scale)
      return std::unexpected(scale.error());
    scales.push_back(*scale);
  }
  return scales;
}

terreate::Result<void> checkLayoutOptions(const PlaceLayoutOptions &options) {
  if (!std::isfinite(options.origin_x) || !std::isfinite(options.origin_y))
    return std::unexpected(fail(GlyphInstanceError::invalid_placement, kLayoutOperation,
                                "the layout origin is not finite"));
  if (!isEnumerator(options.rounding))
    return std::unexpected(fail(GlyphInstanceError::invalid_options, kLayoutOperation,
                                "the rounding is not a PenRounding enumerator"));
  return {};
}

// The layout must fit the result: a finite size and finite line positions, lines that are
// non-empty, ascending, consecutive-or-gapped (never overlapping) and inside the glyphs.
terreate::Result<void> checkLayout(const asset::ShapeResult &shaped,
                                   const asset::TextLayout &layout) {
  if (!std::isfinite(layout.em_pixels) || !(layout.em_pixels > 0.0F))
    return std::unexpected(fail(asset::TextShapeError::invalid_text_layout, kLayoutOperation,
                                "the layout's em_pixels is not finite and above 0"));
  std::size_t previous = 0;
  std::size_t run_end = 0;
  for (std::size_t r = 0; r < shaped.runs.size(); ++r) {
    if (shaped.runs[r].glyph_begin < run_end ||
        shaped.runs[r].glyph_begin > shaped.runs[r].glyph_end)
      return std::unexpected(fail(asset::TextShapeError::invalid_run, kLayoutOperation,
                                  "run " + std::to_string(r) + " overlaps the previous run"));
    run_end = shaped.runs[r].glyph_end;
  }
  for (std::size_t i = 0; i < layout.lines.size(); ++i) {
    const asset::TextLine &line = layout.lines[i];
    if (line.glyph_begin >= line.glyph_end || line.glyph_end > shaped.glyphs.size() ||
        line.glyph_begin < previous)
      return std::unexpected(fail(asset::TextShapeError::invalid_text_layout, kLayoutOperation,
                                  "line " + std::to_string(i) +
                                      " is empty, overlaps the previous line or is outside the "
                                      "glyphs of the result"));
    if (!std::isfinite(line.x_offset_px) || !std::isfinite(line.baseline_y_px))
      return std::unexpected(
          fail(asset::TextShapeError::invalid_text_layout, kLayoutOperation,
               "line " + std::to_string(i) + " has a position that is not finite"));
    previous = line.glyph_end;
  }
  return {};
}

std::size_t placedCount(const asset::TextLayout &layout) noexcept {
  std::size_t count = 0;
  for (const asset::TextLine &line : layout.lines)
    count += line.glyph_end - line.glyph_begin;
  return count;
}

// Places the glyphs of one line: every run that has glyphs in the line, the pen restarting at 0
// at the line's first glyph.
terreate::Result<void> placeLine(const asset::ShapeResult &shaped, const asset::TextLine &line,
                                 const std::vector<RunScale> &scales, const Target &target,
                                 double line_x, std::vector<GlyphPlacement> &out) {
  double run_x = line_x;
  // Runs are ascending in glyph order: the first run that ends after the line starts.
  const auto first = std::partition_point(
      shaped.runs.begin(), shaped.runs.end(),
      [&line](const asset::ShapedRun &run) { return run.glyph_end <= line.glyph_begin; });
  for (auto it = first; it != shaped.runs.end() && it->glyph_begin < line.glyph_end; ++it) {
    const asset::ShapedRun &run = *it;
    const auto r = static_cast<std::size_t>(it - shaped.runs.begin());
    const GlyphRange range{std::max<std::size_t>(run.glyph_begin, line.glyph_begin),
                           std::min<std::size_t>(run.glyph_end, line.glyph_end)};
    if (auto placed = placeRun(shaped, run, range, scales[r], target, run_x, out); !placed)
      return placed;
  }
  return {};
}

constexpr const char *kBidiOperation = "placeBidiLayout";

terreate::Result<void> checkBidiLayout(const asset::ShapeResult &shaped,
                                       const asset::BidiTextLayout &layout) {
  const auto bad = [](const std::string &detail) {
    return std::unexpected(
        fail(asset::TextShapeError::invalid_text_layout, kBidiOperation, detail));
  };
  if (!std::isfinite(layout.em_pixels) || !(layout.em_pixels > 0.0F))
    return bad("the layout's em_pixels is not finite and above 0");
  for (std::size_t i = 0; i < layout.lines.size(); ++i) {
    const asset::BidiLine &line = layout.lines[i];
    const std::string at = "line " + std::to_string(i) + ": ";
    if (!std::isfinite(line.x_offset_px) || !std::isfinite(line.baseline_y_px))
      return bad(at + "a position is not finite");
    if (line.segments.empty())
      return bad(at + "has no segment");
    for (std::size_t s = 0; s < line.segments.size(); ++s) {
      const asset::LineSegment &segment = line.segments[s];
      if (segment.run >= shaped.runs.size())
        return bad(at + "segment " + std::to_string(s) + " names a run that is not in the result");
      const asset::ShapedRun &run = shaped.runs[segment.run];
      if (segment.glyph_begin >= segment.glyph_end || segment.glyph_begin < run.glyph_begin ||
          segment.glyph_end > run.glyph_end || run.glyph_end > shaped.glyphs.size())
        return bad(at + "segment " + std::to_string(s) +
                   " is empty or outside the glyph range of its run");
    }
  }
  return {};
}

std::size_t placedCount(const asset::BidiTextLayout &layout) noexcept {
  std::size_t count = 0;
  for (const asset::BidiLine &line : layout.lines)
    for (const asset::LineSegment &segment : line.segments)
      count += segment.glyph_end - segment.glyph_begin;
  return count;
}

} // namespace

auto placeShaped(const asset::ShapeResult &shaped, const asset::FontSet &set,
                 const PlaceOptions &options, std::vector<GlyphPlacement> &out)
    -> terreate::Result<void> {
  if (auto checked = checkOptions(options); !checked)
    return checked;
  const double em = static_cast<double>(options.em_pixels);
  // Resolve every run first, so a bad run fails before anything is written.
  const auto scales = resolveScales(shaped, set, em);
  if (!scales)
    return std::unexpected(scales.error());
  const std::size_t original = out.size();
  out.reserve(original + placedCount(shaped));
  const Target target{static_cast<double>(options.origin_y), options.em_pixels, options.color,
                      options.rounding};
  double run_x = static_cast<double>(options.origin_x);
  for (std::size_t r = 0; r < shaped.runs.size(); ++r) {
    const asset::ShapedRun &run = shaped.runs[r];
    if (auto placed = placeRun(shaped, run, {run.glyph_begin, run.glyph_end}, (*scales)[r], target,
                               run_x, out);
        !placed) {
      // Erasing the tail allocates nothing and throws nothing for a trivially copyable element.
      out.erase(out.begin() + static_cast<std::ptrdiff_t>(original), out.end());
      return placed;
    }
  }
  return {};
}

auto placeLayout(const asset::ShapeResult &shaped, const asset::TextLayout &layout,
                 const asset::FontSet &set, const PlaceLayoutOptions &options,
                 std::vector<GlyphPlacement> &out) -> terreate::Result<void> {
  if (auto checked = checkLayoutOptions(options); !checked)
    return checked;
  if (auto checked = checkLayout(shaped, layout); !checked)
    return checked;
  // Resolve every run first, so a bad run fails before anything is written.
  const auto scales = resolveScales(shaped, set, static_cast<double>(layout.em_pixels));
  if (!scales)
    return std::unexpected(scales.error());
  const std::size_t original = out.size();
  out.reserve(original + placedCount(layout));
  for (const asset::TextLine &line : layout.lines) {
    const Target target{static_cast<double>(options.origin_y) +
                            static_cast<double>(line.baseline_y_px),
                        layout.em_pixels, options.color, options.rounding};
    const double line_x =
        static_cast<double>(options.origin_x) + static_cast<double>(line.x_offset_px);
    if (auto placed = placeLine(shaped, line, *scales, target, line_x, out); !placed) {
      out.erase(out.begin() + static_cast<std::ptrdiff_t>(original), out.end());
      return placed;
    }
  }
  return {};
}

auto placeBidiLayout(const asset::ShapeResult &shaped, const asset::BidiTextLayout &layout,
                     const asset::FontSet &set, const PlaceLayoutOptions &options,
                     std::vector<GlyphPlacement> &out) -> terreate::Result<void> {
  if (!std::isfinite(options.origin_x) || !std::isfinite(options.origin_y))
    return std::unexpected(fail(GlyphInstanceError::invalid_placement, kBidiOperation,
                                "the layout origin is not finite"));
  if (!isEnumerator(options.rounding))
    return std::unexpected(fail(GlyphInstanceError::invalid_options, kBidiOperation,
                                "the rounding is not a PenRounding enumerator"));
  if (auto checked = checkBidiLayout(shaped, layout); !checked)
    return checked;
  // Every glyph is placed at most once: a layout that names more glyphs than the result has is
  // refused before anything is allocated.
  if (placedCount(layout) > shaped.glyphs.size())
    return std::unexpected(fail(asset::TextShapeError::invalid_text_layout, kBidiOperation,
                                "the segments name more glyphs than the result has"));
  // Resolve every run first, so a bad run fails before anything is written.
  const auto scales = resolveScales(shaped, set, static_cast<double>(layout.em_pixels));
  if (!scales)
    return std::unexpected(scales.error());
  const std::size_t original = out.size();
  out.reserve(original + placedCount(layout));
  for (const asset::BidiLine &line : layout.lines) {
    const Target target{static_cast<double>(options.origin_y) +
                            static_cast<double>(line.baseline_y_px),
                        layout.em_pixels, options.color, options.rounding};
    double segment_x =
        static_cast<double>(options.origin_x) + static_cast<double>(line.x_offset_px);
    for (const asset::LineSegment &segment : line.segments) {
      const asset::ShapedRun &run = shaped.runs[segment.run];
      if (auto placed = placeRun(shaped, run, {segment.glyph_begin, segment.glyph_end},
                                 (*scales)[segment.run], target, segment_x, out);
          !placed) {
        out.erase(out.begin() + static_cast<std::ptrdiff_t>(original), out.end());
        return placed;
      }
    }
  }
  return {};
}

} // namespace terreate::integration::asset_graphics
