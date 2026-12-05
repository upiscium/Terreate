#include <terreate/asset/font.hpp>

#include <cmath>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace terreate::asset {
namespace {

constexpr char32_t kMaxCodepoint = 0x10FFFF;

class FontErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.font"; }
  std::string message(int value) const override {
    switch (static_cast<FontError>(value)) {
    case FontError::invalid_font_id:
      return "a font id is 0, repeated or unknown";
    case FontError::zero_units_per_em:
      return "units per em is 0";
    case FontError::invalid_font_metrics:
      return "a font metric breaks a rule";
    case FontError::invalid_coverage:
      return "the coverage is not sorted, non-overlapping and valid";
    case FontError::invalid_fallback_chain:
      return "the fallback chain has an invalid, unknown or repeated entry";
    case FontError::glyph_out_of_range:
      return "the glyph id is not below the glyph count";
    case FontError::invalid_glyph_metrics:
      return "a glyph metric breaks a rule";
    case FontError::invalid_scale:
      return "the scale is not a finite positive pixel size";
    case FontError::invalid_custom_entry:
      return "a custom entry has an empty or repeated key, or an unsupported entry has an empty "
             "kind";
    case FontError::size_overflow:
      return "a computed value does not fit its type";
    case FontError::invalid_glyph_count:
      return "the glyph count is 0";
    case FontError::limit_exceeded:
      return "a count is above its limit";
    case FontError::selector_not_bound:
      return "no fallback selector is bound";
    case FontError::no_font_covers_codepoint:
      return "no font covers the code point";
    case FontError::invalid_raster_kind:
      return "the glyph raster kind is unknown or does not match the pixel format";
    case FontError::missing_distance_field_info:
      return "a distance-field kind has no distance-field info";
    case FontError::invalid_distance_field_info:
      return "the distance-field info breaks a rule or is not allowed for the kind";
    case FontError::invalid_bitmap:
      return "the glyph bitmap image is invalid";
    case FontError::atlas_rect_out_of_bounds:
      return "an atlas rectangle is empty or outside its page or its reserved area";
    case FontError::atlas_rect_overlap:
      return "two atlas rectangles overlap";
    case FontError::invalid_atlas_page:
      return "an atlas page or pack policy is invalid";
    case FontError::duplicate_atlas_entry:
      return "two atlas entries have the same raster key";
    case FontError::rotation_not_supported:
      return "atlas rotation is not supported";
    case FontError::invalid_outline:
      return "the glyph outline breaks a rule";
    case FontError::outline_limit_exceeded:
      return "the glyph outline has more contours or points than the limits allow";
    }
    return "unknown font error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned,
// which does not allocate.
Error makeError(FontError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(FontError error, const char *operation, const std::string &detail) {
  return std::unexpected(makeError(error, operation, detail));
}

std::string str(std::uint64_t value) { return std::to_string(value); }
std::string str(std::int64_t value) { return std::to_string(value); }

std::string facePrefix(const FontFace &face) {
  return "font " + str(std::uint64_t{face.id.value}) + ": ";
}

terreate::Result<void> validateCustom(const std::vector<CustomEntry> &custom,
                                      const std::vector<UnsupportedFeature> *unsupported,
                                      const char *operation, const std::string &prefix) {
  std::unordered_set<std::string_view> seen;
  seen.reserve(custom.size());
  for (std::size_t i = 0; i < custom.size(); ++i) {
    if (custom[i].key.empty())
      return fail(FontError::invalid_custom_entry, operation,
                  prefix + "custom[" + str(std::uint64_t{i}) + "].key is empty");
    if (!seen.insert(custom[i].key).second)
      return fail(FontError::invalid_custom_entry, operation,
                  prefix + "custom key '" + custom[i].key + "' is repeated");
  }
  if (unsupported != nullptr)
    for (std::size_t i = 0; i < unsupported->size(); ++i)
      if ((*unsupported)[i].kind.empty())
        return fail(FontError::invalid_custom_entry, operation,
                    prefix + "unsupported[" + str(std::uint64_t{i}) + "].kind is empty");
  return {};
}

terreate::Result<void> validateMetrics(const FontMetrics &m, const std::string &prefix) {
  constexpr const char *op = "validate(FontFace)";
  if (m.descender > m.ascender)
    return fail(FontError::invalid_font_metrics, op,
                prefix + "metrics.descender (" + str(std::int64_t{m.descender}) +
                    ") is above metrics.ascender (" + str(std::int64_t{m.ascender}) + ")");
  if (std::int64_t{m.ascender} - m.descender > std::numeric_limits<std::int32_t>::max())
    return fail(FontError::size_overflow, op,
                prefix + "metrics.ascender - metrics.descender does not fit 32 bits");
  if (m.line_gap < 0)
    return fail(FontError::invalid_font_metrics, op,
                prefix + "metrics.line_gap (" + str(std::int64_t{m.line_gap}) + ") is negative");
  if (m.cap_height && *m.cap_height < 0)
    return fail(FontError::invalid_font_metrics, op,
                prefix + "metrics.cap_height (" + str(std::int64_t{*m.cap_height}) +
                    ") is negative");
  if (m.x_height && *m.x_height < 0)
    return fail(FontError::invalid_font_metrics, op,
                prefix + "metrics.x_height (" + str(std::int64_t{*m.x_height}) + ") is negative");
  if (m.underline_thickness && *m.underline_thickness < 0)
    return fail(FontError::invalid_font_metrics, op,
                prefix + "metrics.underline_thickness (" +
                    str(std::int64_t{*m.underline_thickness}) + ") is negative");
  return {};
}

// The exact binary64 quotient used by both conversions.
double exactPixels(std::int32_t units, FontUnits font_units, const FontScale &scale) {
  return static_cast<double>(units) * static_cast<double>(scale.em_pixels) /
         static_cast<double>(font_units.units_per_em);
}

terreate::Result<void> checkConversion(FontUnits font_units, const FontScale &scale,
                                       const char *operation) {
  if (font_units.units_per_em == 0)
    return fail(FontError::zero_units_per_em, operation, "units_per_em is 0");
  if (auto scaled = validate(scale); !scaled)
    return std::unexpected(scaled.error());
  return {};
}

terreate::Result<void> validateCoverage(const FontCoverage &coverage, const FontLimits &limits,
                                        const std::string &prefix) {
  constexpr const char *op = "validate(FontCoverage)";
  if (coverage.ranges.size() > limits.max_coverage_ranges)
    return fail(FontError::limit_exceeded, op,
                prefix + "coverage.ranges has " + str(std::uint64_t{coverage.ranges.size()}) +
                    " ranges, at most " + str(std::uint64_t{limits.max_coverage_ranges}));
  for (std::size_t i = 0; i < coverage.ranges.size(); ++i) {
    const CodepointRange &range = coverage.ranges[i];
    const std::string where = prefix + "coverage.ranges[" + str(std::uint64_t{i}) + "]";
    if (range.first > range.last)
      return fail(FontError::invalid_coverage, op,
                  where + ".first (" + str(std::uint64_t{range.first}) + ") is above .last (" +
                      str(std::uint64_t{range.last}) + ")");
    if (range.last > kMaxCodepoint)
      return fail(FontError::invalid_coverage, op,
                  where + ".last (" + str(std::uint64_t{range.last}) + ") is above U+10FFFF");
    if (i > 0 && range.first <= coverage.ranges[i - 1].last)
      return fail(FontError::invalid_coverage, op,
                  where + ".first (" + str(std::uint64_t{range.first}) +
                      ") is not above the end of the previous range (" +
                      str(std::uint64_t{coverage.ranges[i - 1].last}) + ")");
  }
  return {};
}

std::string hexCodepoint(char32_t codepoint) {
  static constexpr const char *digits = "0123456789ABCDEF";
  std::string hex;
  auto value = static_cast<std::uint32_t>(codepoint);
  do {
    hex.insert(hex.begin(), digits[value & 0xFU]);
    value >>= 4U;
  } while (value != 0);
  while (hex.size() < 4)
    hex.insert(hex.begin(), '0');
  return hex;
}

} // namespace

auto defaultFontLimits() noexcept -> FontLimits { return FontLimits{}; }

auto font_error_category() noexcept -> const std::error_category & {
  static const FontErrorCategory category;
  return category;
}

auto make_error_code(FontError error) noexcept -> std::error_code {
  return {static_cast<int>(error), font_error_category()};
}

auto FontCoverage::covers(char32_t codepoint) const noexcept -> bool {
  // Binary search for the first range whose `last` is not below the code point; it covers it
  // when it starts at or below it. Written out (not std::lower_bound) so that an unsorted
  // list gives a wrong answer but never a precondition violation.
  std::size_t low = 0;
  std::size_t high = ranges.size();
  while (low < high) {
    const std::size_t mid = low + (high - low) / 2;
    if (ranges[mid].last < codepoint)
      low = mid + 1;
    else
      high = mid;
  }
  return low < ranges.size() && ranges[low].first <= codepoint;
}

auto FontSet::find(FontId id) const noexcept -> const FontFace * {
  for (const FontFace &face : faces)
    if (face.id == id)
      return &face;
  return nullptr;
}

auto validate(const FontCoverage &coverage, const FontLimits &limits) -> terreate::Result<void> {
  return validateCoverage(coverage, limits, {});
}

auto validate(const FontFace &face, const FontLimits &limits) -> terreate::Result<void> {
  constexpr const char *op = "validate(FontFace)";
  const std::string prefix = facePrefix(face);
  if (!face.id.valid())
    return fail(FontError::invalid_font_id, op, "face.id is 0");
  if (face.units.units_per_em == 0)
    return fail(FontError::zero_units_per_em, op, prefix + "units.units_per_em is 0");
  if (auto metrics = validateMetrics(face.metrics, prefix); !metrics)
    return metrics;
  if (face.glyph_count == 0)
    return fail(FontError::invalid_glyph_count, op, prefix + "glyph_count is 0");
  if (face.glyph_count > limits.max_glyphs_per_face)
    return fail(FontError::limit_exceeded, op,
                prefix + "glyph_count " + str(std::uint64_t{face.glyph_count}) + ", at most " +
                    str(std::uint64_t{limits.max_glyphs_per_face}));
  if (auto coverage = validateCoverage(face.coverage, limits, prefix); !coverage)
    return coverage;
  return validateCustom(face.custom, &face.unsupported, op, prefix);
}

auto validate(const FontSet &set, const FontLimits &limits) -> terreate::Result<void> {
  constexpr const char *op = "validate(FontSet)";
  if (set.faces.size() > limits.max_faces)
    return fail(FontError::limit_exceeded, op,
                "faces has " + str(std::uint64_t{set.faces.size()}) + " faces, at most " +
                    str(std::uint64_t{limits.max_faces}));
  for (std::size_t i = 0; i < set.faces.size(); ++i) {
    if (auto face = validate(set.faces[i], limits); !face)
      return face;
    for (std::size_t j = 0; j < i; ++j)
      if (set.faces[j].id == set.faces[i].id)
        return fail(FontError::invalid_font_id, op,
                    "faces[" + str(std::uint64_t{i}) + "].id " +
                        str(std::uint64_t{set.faces[i].id.value}) + " repeats faces[" +
                        str(std::uint64_t{j}) + "]");
  }
  for (std::size_t i = 0; i < set.fallback_chain.size(); ++i) {
    const FontId id = set.fallback_chain[i];
    const std::string where = "fallback_chain[" + str(std::uint64_t{i}) + "]";
    if (!id.valid())
      return fail(FontError::invalid_fallback_chain, op, where + " is the invalid id 0");
    if (set.find(id) == nullptr)
      return fail(FontError::invalid_fallback_chain, op,
                  where + " (" + str(std::uint64_t{id.value}) + ") is not a face of the set");
    for (std::size_t j = 0; j < i; ++j)
      if (set.fallback_chain[j] == id)
        return fail(FontError::invalid_fallback_chain, op,
                    where + " (" + str(std::uint64_t{id.value}) + ") repeats fallback_chain[" +
                        str(std::uint64_t{j}) + "]");
  }
  return {};
}

auto validate(const GlyphMetrics &metrics, const FontFace &face) -> terreate::Result<void> {
  constexpr const char *op = "validate(GlyphMetrics)";
  const std::string prefix = facePrefix(face);
  if (metrics.glyph.value >= face.glyph_count)
    return fail(FontError::glyph_out_of_range, op,
                prefix + "glyph " + str(std::uint64_t{metrics.glyph.value}) +
                    " is not below glyph_count " + str(std::uint64_t{face.glyph_count}));
  if (metrics.width < 0)
    return fail(FontError::invalid_glyph_metrics, op,
                prefix + "width (" + str(std::int64_t{metrics.width}) + ") is negative");
  if (metrics.height < 0)
    return fail(FontError::invalid_glyph_metrics, op,
                prefix + "height (" + str(std::int64_t{metrics.height}) + ") is negative");
  if (metrics.is_color && !face.flags.color)
    return fail(FontError::invalid_glyph_metrics, op,
                prefix + "is_color is set but the face has no color flag");
  constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
  if (std::int64_t{metrics.bearing_x} + metrics.width > kMax)
    return fail(FontError::size_overflow, op, prefix + "bearing_x + width does not fit 32 bits");
  if (std::int64_t{metrics.bearing_y} + metrics.height > kMax)
    return fail(FontError::size_overflow, op, prefix + "bearing_y + height does not fit 32 bits");
  return validateCustom(metrics.custom, nullptr, op, prefix);
}

auto validate(const FontScale &scale) -> terreate::Result<void> {
  if (!std::isfinite(scale.em_pixels) || scale.em_pixels <= 0.0F)
    return fail(FontError::invalid_scale, "validate(FontScale)",
                "em_pixels (" + std::to_string(scale.em_pixels) + ") is not finite and above 0");
  return {};
}

auto fontUnitsToPixels(std::int32_t units, FontUnits font_units, const FontScale &scale)
    -> terreate::Result<float> {
  constexpr const char *op = "fontUnitsToPixels";
  if (auto checked = checkConversion(font_units, scale, op); !checked)
    return std::unexpected(checked.error());
  const double exact = exactPixels(units, font_units, scale);
  // Checked before the cast: a double beyond the float range must not be converted.
  if (!(std::fabs(exact) <= static_cast<double>(std::numeric_limits<float>::max())))
    return fail(FontError::size_overflow, op, "the result does not fit a float");
  return static_cast<float>(exact);
}

auto fontUnitsToPixelsRounded(std::int32_t units, FontUnits font_units, const FontScale &scale)
    -> terreate::Result<std::int32_t> {
  constexpr const char *op = "fontUnitsToPixelsRounded";
  if (auto checked = checkConversion(font_units, scale, op); !checked)
    return std::unexpected(checked.error());
  const double exact = exactPixels(units, font_units, scale);
  // Beyond 2^32 the value cannot round into std::int32_t; this also keeps the cast below defined.
  constexpr double kBound = 4294967296.0;
  if (!(exact > -kBound && exact < kBound))
    return fail(FontError::size_overflow, op, "the result does not fit 32 bits");
  auto floored = static_cast<std::int64_t>(exact); // truncates toward zero
  if (static_cast<double>(floored) > exact)
    --floored; // floor
  if (exact - static_cast<double>(floored) >= 0.5)
    ++floored; // half up
  if (floored < std::numeric_limits<std::int32_t>::min() ||
      floored > std::numeric_limits<std::int32_t>::max())
    return fail(FontError::size_overflow, op, "the result does not fit 32 bits");
  return static_cast<std::int32_t>(floored);
}

auto FallbackSelector::select(char32_t codepoint, FontId requested, const FontSet &set) const
    -> terreate::Result<FontId> {
  if (callback_ == nullptr)
    return fail(FontError::selector_not_bound, "FallbackSelector::select", "no callable is bound");
  return callback_(codepoint, requested, set, state_);
}

auto selectFallbackByCoverage(char32_t codepoint, FontId requested, const FontSet &set)
    -> terreate::Result<FontId> {
  constexpr const char *op = "selectFallbackByCoverage";
  const FontFace *first = set.find(requested);
  if (first == nullptr)
    return fail(FontError::invalid_font_id, op,
                "requested font " + str(std::uint64_t{requested.value}) +
                    " is not a face of the set");
  if (first->coverage.covers(codepoint))
    return requested;
  for (const FontId id : set.fallback_chain) {
    const FontFace *face = set.find(id);
    if (face != nullptr && face->coverage.covers(codepoint))
      return id;
  }
  return fail(FontError::no_font_covers_codepoint, op,
              "no font covers U+" + hexCodepoint(codepoint));
}

} // namespace terreate::asset
