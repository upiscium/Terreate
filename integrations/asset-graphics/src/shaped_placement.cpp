#include <terreate/integration/asset_graphics/shaped_placement.hpp>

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

// The final position of one glyph of a run whose pen is at `pen` font units.
terreate::Result<GlyphPlacement> placeGlyph(const asset::ShapedGlyph &glyph, std::int64_t pen,
                                            double run_x, const RunScale &scale,
                                            const PlaceOptions &options, std::size_t index) {
  double x = run_x + toPixels(pen, scale.em, scale.units_per_em) +
             toPixels(glyph.x_offset, scale.em, scale.units_per_em);
  double y = static_cast<double>(options.origin_y) +
             toPixels(glyph.y_offset, scale.em, scale.units_per_em);
  if (options.rounding == PenRounding::round_pen_to_pixel) {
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
  placement.em_pixels = options.em_pixels;
  placement.color = options.color;
  return placement;
}

// Places the glyphs of one run, appending to `out`, and advances `run_x` by the run's advance.
terreate::Result<void> placeRun(const asset::ShapeResult &shaped, const asset::ShapedRun &run,
                                const RunScale &scale, const PlaceOptions &options, double &run_x,
                                std::vector<GlyphPlacement> &out) {
  std::int64_t pen = 0;
  for (std::size_t i = run.glyph_begin; i < run.glyph_end; ++i) {
    const asset::ShapedGlyph &glyph = shaped.glyphs[i];
    if (auto checked = checkGlyph(glyph, run, i); !checked)
      return checked;
    auto placement = placeGlyph(glyph, pen, run_x, scale, options, i);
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

} // namespace

auto placeShaped(const asset::ShapeResult &shaped, const asset::FontSet &set,
                 const PlaceOptions &options, std::vector<GlyphPlacement> &out)
    -> terreate::Result<void> {
  if (auto checked = checkOptions(options); !checked)
    return checked;
  const double em = static_cast<double>(options.em_pixels);
  // Resolve every run first, so a bad run fails before anything is written.
  std::vector<RunScale> scales;
  scales.reserve(shaped.runs.size());
  for (std::size_t r = 0; r < shaped.runs.size(); ++r) {
    auto scale = scaleOfRun(shaped.runs[r], r, shaped, set, em);
    if (!scale)
      return std::unexpected(scale.error());
    scales.push_back(*scale);
  }
  const std::size_t original = out.size();
  out.reserve(original + placedCount(shaped));
  double run_x = static_cast<double>(options.origin_x);
  for (std::size_t r = 0; r < shaped.runs.size(); ++r) {
    if (auto placed = placeRun(shaped, shaped.runs[r], scales[r], options, run_x, out); !placed) {
      // Erasing the tail allocates nothing and throws nothing for a trivially copyable element.
      out.erase(out.begin() + static_cast<std::ptrdiff_t>(original), out.end());
      return placed;
    }
  }
  return {};
}

} // namespace terreate::integration::asset_graphics
