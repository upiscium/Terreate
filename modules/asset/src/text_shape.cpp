#include <terreate/asset/text_shape.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace terreate::asset {
namespace {

class TextShapeErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.text_shape"; }
  std::string message(int value) const override {
    switch (static_cast<TextShapeError>(value)) {
    case TextShapeError::invalid_utf8:
      return "the text is not well-formed UTF-8";
    case TextShapeError::text_too_long:
      return "the text is longer than the limit";
    case TextShapeError::limit_exceeded:
      return "a count is above its limit";
    case TextShapeError::invalid_run:
      return "a shaped run breaks a rule";
    case TextShapeError::unknown_font:
      return "a font is not in the font set";
    case TextShapeError::unsupported_direction:
      return "the direction is not left to right or right to left";
    case TextShapeError::unsupported_script:
      return "the script tag is not four ASCII letters in the ISO 15924 form";
    case TextShapeError::invalid_language:
      return "the language tag breaks the syntax or the length limit";
    case TextShapeError::invalid_feature:
      return "a feature has an invalid tag or range";
    case TextShapeError::shaper_not_bound:
      return "no shaper is bound";
    case TextShapeError::invalid_shape_result:
      return "a glyph or cluster of the shape result breaks a rule";
    case TextShapeError::invalid_policy:
      return "a policy is not an enumerator";
    case TextShapeError::size_overflow:
      return "a computed value does not fit its type";
    case TextShapeError::glyph_source_not_bound:
      return "no glyph source is bound";
    case TextShapeError::invalid_layout_options:
      return "the layout options are not valid";
    case TextShapeError::invalid_break_opportunity:
      return "a break opportunity breaks a rule";
    case TextShapeError::layout_overflow:
      return "a line cannot be broken and is wider than the maximum width";
    case TextShapeError::invalid_text_layout:
      return "the text layout does not fit the shape result";
    case TextShapeError::invalid_caret_offset:
      return "a caret offset is not a cluster boundary or is past the end of the text";
    case TextShapeError::invalid_selection_range:
      return "a selection range begins after it ends";
    }
    return "unknown text_shape error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
Error makeError(TextShapeError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(TextShapeError error, const char *operation,
                            const std::string &detail) {
  return std::unexpected(makeError(error, operation, detail));
}

std::string str(std::uint64_t value) { return std::to_string(value); }

std::string runName(std::size_t index) { return "run " + str(index); }

std::string glyphName(std::size_t index, std::size_t run) {
  return "glyph " + str(index) + " (run " + str(run) + ")";
}

constexpr std::uint8_t kMaxBidiLevel = 125;
constexpr char32_t kReplacement = 0xFFFD;
constexpr char32_t kMaxCodepoint = 0x10FFFF;

bool isDirection(Direction direction) noexcept {
  return direction == Direction::ltr || direction == Direction::rtl;
}

bool isUpper(char c) noexcept { return c >= 'A' && c <= 'Z'; }
bool isLower(char c) noexcept { return c >= 'a' && c <= 'z'; }
bool isDigit(char c) noexcept { return c >= '0' && c <= '9'; }
bool isLetter(char c) noexcept { return isUpper(c) || isLower(c); }

// ---------------------------------------------------------------------------------------------
// UTF-8

struct Utf8Step {
  char32_t cp = kReplacement;
  std::uint8_t length = 1;
  bool well_formed = false;
};

std::uint8_t byteAt(std::string_view text, std::size_t index) noexcept {
  return static_cast<std::uint8_t>(text[index]);
}

// The sequence shape of a lead byte: how many bytes, the payload bits of the lead, and the range
// of the SECOND byte (Unicode Standard Table 3-7). need == 0: the byte cannot start a sequence.
struct Utf8Lead {
  std::uint8_t need = 0;
  char32_t payload = 0;
  std::uint8_t second_low = 0x80;
  std::uint8_t second_high = 0xBF;
};

Utf8Lead leadOf(std::uint8_t lead) noexcept {
  if (lead >= 0xC2 && lead <= 0xDF)
    return {2, lead & 0x1FU, 0x80, 0xBF};
  if (lead >= 0xE0 && lead <= 0xEF) {
    const std::uint8_t low = lead == 0xE0 ? 0xA0 : 0x80;
    const std::uint8_t high = lead == 0xED ? 0x9F : 0xBF;
    return {3, lead & 0x0FU, low, high};
  }
  if (lead >= 0xF0 && lead <= 0xF4) {
    const std::uint8_t low = lead == 0xF0 ? 0x90 : 0x80;
    const std::uint8_t high = lead == 0xF4 ? 0x8F : 0xBF;
    return {4, lead & 0x07U, low, high};
  }
  return {};
}

Utf8Step decodeOne(std::string_view text, std::size_t index) noexcept {
  const std::uint8_t lead = byteAt(text, index);
  if (lead < 0x80)
    return {lead, 1, true};
  const Utf8Lead shape = leadOf(lead);
  if (shape.need == 0)
    return {};
  char32_t cp = shape.payload;
  std::uint8_t low = shape.second_low;
  std::uint8_t high = shape.second_high;
  std::uint8_t count = 1;
  while (count < shape.need && index + count < text.size()) {
    const std::uint8_t next = byteAt(text, index + count);
    if (next < low || next > high)
      break;
    cp = (cp << 6U) | (next & 0x3FU);
    low = 0x80;
    high = 0xBF;
    ++count;
  }
  if (count == shape.need)
    return {cp, count, true};
  return {kReplacement, count, false}; // the maximal subpart
}

// ---------------------------------------------------------------------------------------------
// Tags

bool validFeatureTag(const std::array<char, 4> &tag) noexcept {
  if (tag[0] == ' ')
    return false;
  bool in_padding = false;
  for (const char c : tag) {
    if (c < 0x20 || c > 0x7E)
      return false;
    if (c == ' ') {
      in_padding = true;
    } else if (in_padding) {
      return false;
    }
  }
  return true;
}

// Checks the syntax of a non-empty language tag; returns a description of the problem or nullptr.
const char *languageProblem(std::string_view text, const ShapeLimits &limits) noexcept {
  if (text.size() > limits.max_language_bytes)
    return "longer than max_language_bytes";
  std::size_t subtag_begin = 0;
  std::size_t subtag_index = 0;
  while (subtag_begin <= text.size()) {
    std::size_t subtag_end = text.find('-', subtag_begin);
    if (subtag_end == std::string_view::npos)
      subtag_end = text.size();
    const std::string_view subtag = text.substr(subtag_begin, subtag_end - subtag_begin);
    if (subtag.empty())
      return "empty subtag (leading, trailing or doubled hyphen)";
    if (subtag.size() > 8)
      return "a subtag is longer than 8 characters";
    if (subtag_index == 0) {
      if (subtag.size() < 2)
        return "the language subtag is shorter than 2 letters";
      if (!std::ranges::all_of(subtag, isLetter))
        return "the language subtag is not all letters";
    } else if (!std::ranges::all_of(subtag, [](char c) { return isLetter(c) || isDigit(c); })) {
      return "a subtag has a character that is not an ASCII letter or digit";
    }
    ++subtag_index;
    subtag_begin = subtag_end + 1;
  }
  return nullptr;
}

// ---------------------------------------------------------------------------------------------
// Structure of a ShapeResult

std::string describeRange(std::uint32_t begin, std::uint32_t end) {
  return "[" + str(begin) + ", " + str(end) + ")";
}

// Where a run is: its index in the result and the number of glyphs of the result.
struct RunSlot {
  std::size_t index;
  std::size_t glyph_count;
};

// The fields of one run that need no other run: direction, script, bidi level, and the ranges.
terreate::Result<void> checkRunFields(const ShapedRun &run, const RunSlot &slot,
                                      std::optional<std::uint64_t> text_size) {
  const std::size_t index = slot.index;
  const std::size_t glyph_count = slot.glyph_count;
  constexpr const char *op = "validate(ShapeResult)";
  const std::string name = runName(index);
  if (!isDirection(run.direction))
    return fail(TextShapeError::unsupported_direction, op, name + ": direction is not ltr or rtl");
  if (!run.script.valid())
    return fail(TextShapeError::unsupported_script, op, name + ": script is not a valid ScriptTag");
  if (run.glyph_end <= run.glyph_begin)
    return fail(TextShapeError::invalid_run, op,
                name + ": glyph range " + describeRange(run.glyph_begin, run.glyph_end) +
                    " is empty or reversed");
  if (run.glyph_end > glyph_count)
    return fail(TextShapeError::invalid_run, op,
                name + ": glyph range " + describeRange(run.glyph_begin, run.glyph_end) +
                    " reaches past the " + str(glyph_count) + " glyphs");
  if (run.text_end <= run.text_begin)
    return fail(TextShapeError::invalid_run, op,
                name + ": text range " + describeRange(run.text_begin, run.text_end) +
                    " is empty or reversed");
  if (text_size && run.text_end > *text_size)
    return fail(TextShapeError::invalid_run, op,
                name + ": text range " + describeRange(run.text_begin, run.text_end) +
                    " reaches past the text of " + str(*text_size) + " bytes");
  const std::uint32_t parity = run.direction == Direction::rtl ? 1U : 0U;
  if (run.bidi_level > kMaxBidiLevel || (run.bidi_level & 1U) != parity)
    return fail(TextShapeError::invalid_run, op,
                name + ": bidi_level " + str(run.bidi_level) +
                    " is above 125 or its parity does not match the direction");
  return {};
}

// Text ranges of runs must not overlap (they may come in any order).
terreate::Result<void> checkTextOverlap(const ShapeResult &result) {
  std::vector<std::tuple<std::uint32_t, std::uint32_t, std::size_t>> ranges;
  try {
    ranges.reserve(result.runs.size());
    for (std::size_t i = 0; i < result.runs.size(); ++i)
      ranges.emplace_back(result.runs[i].text_begin, result.runs[i].text_end, i);
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
  std::ranges::sort(ranges);
  for (std::size_t i = 1; i < ranges.size(); ++i) {
    if (std::get<1>(ranges[i - 1]) > std::get<0>(ranges[i]))
      return fail(TextShapeError::invalid_run, "validate(ShapeResult)",
                  runName(std::get<2>(ranges[i - 1])) + " and " + runName(std::get<2>(ranges[i])) +
                      " have overlapping text ranges");
  }
  return {};
}

// Run fields, contiguity of the glyph ranges, full coverage of the glyphs, text overlap.
terreate::Result<void> checkRuns(const ShapeResult &result,
                                 std::optional<std::uint64_t> text_size) {
  std::uint64_t expected_begin = 0;
  for (std::size_t i = 0; i < result.runs.size(); ++i) {
    const ShapedRun &run = result.runs[i];
    if (auto fields = checkRunFields(run, {i, result.glyphs.size()}, text_size); !fields)
      return fields;
    if (run.glyph_begin != expected_begin)
      return fail(TextShapeError::invalid_run, "validate(ShapeResult)",
                  runName(i) + ": glyph range starts at " + str(run.glyph_begin) +
                      " but the previous run ended at " + str(expected_begin));
    expected_begin = run.glyph_end;
  }
  if (expected_begin != result.glyphs.size())
    return fail(TextShapeError::invalid_shape_result, "validate(ShapeResult)",
                "glyph " + str(expected_begin) + " and the glyphs after it belong to no run");
  return checkTextOverlap(result);
}

// The cluster rules of one run (see ShapeResult): inside the text range, monotone along the run,
// and the logically first cluster starts at text_begin.
terreate::Result<void> checkRunClusters(const ShapeResult &result, const ShapedRun &run,
                                        std::size_t run_index) {
  constexpr const char *op = "validate(ShapeResult)";
  const bool rtl = run.direction == Direction::rtl;
  for (std::uint32_t g = run.glyph_begin; g < run.glyph_end; ++g) {
    const std::uint32_t cluster = result.glyphs[g].cluster;
    if (cluster < run.text_begin || cluster >= run.text_end)
      return fail(TextShapeError::invalid_shape_result, op,
                  glyphName(g, run_index) + ": cluster " + str(cluster) +
                      " is outside the text range " + describeRange(run.text_begin, run.text_end));
    if (g == run.glyph_begin)
      continue;
    const std::uint32_t previous = result.glyphs[g - 1].cluster;
    if (rtl ? cluster > previous : cluster < previous)
      return fail(TextShapeError::invalid_shape_result, op,
                  glyphName(g, run_index) + ": cluster " + str(cluster) + " after " +
                      str(previous) +
                      (rtl ? " increases in an rtl run" : " decreases in an ltr run"));
  }
  const std::uint32_t first_logical =
      result.glyphs[rtl ? run.glyph_end - 1 : run.glyph_begin].cluster;
  if (first_logical != run.text_begin)
    return fail(TextShapeError::invalid_shape_result, op,
                runName(run_index) + ": the first cluster starts at " + str(first_logical) +
                    ", not at text_begin " + str(run.text_begin));
  return {};
}

terreate::Result<void> checkGlyph(const ShapedGlyph &glyph, const ShapedRun &run,
                                  const FontFace &face, std::size_t glyph_index,
                                  std::size_t run_index, const FontSet &set) {
  constexpr const char *op = "validate(ShapeResult)";
  const std::string name = glyphName(glyph_index, run_index);
  if (glyph.glyph.font != run.font) {
    if (set.find(glyph.glyph.font) == nullptr)
      return fail(TextShapeError::unknown_font, op,
                  name + ": font " + str(glyph.glyph.font.value) + " is not in the font set");
    return fail(TextShapeError::invalid_shape_result, op,
                name + ": font " + str(glyph.glyph.font.value) + " differs from the run's font " +
                    str(run.font.value));
  }
  if (glyph.glyph.glyph.value >= face.glyph_count)
    return fail(TextShapeError::invalid_shape_result, op,
                name + ": glyph " + str(glyph.glyph.glyph.value) + " is not below the face's " +
                    str(face.glyph_count) + " glyphs");
  if (glyph.x_advance < 0)
    return fail(TextShapeError::invalid_shape_result, op, name + ": x_advance is negative");
  if (glyph.y_advance != 0)
    return fail(TextShapeError::invalid_shape_result, op, name + ": y_advance is not 0");
  constexpr auto known = static_cast<std::uint8_t>(ShapedGlyphFlags::unsafe_to_break) |
                         static_cast<std::uint8_t>(ShapedGlyphFlags::notdef);
  if ((static_cast<std::uint8_t>(glyph.flags) & ~known) != 0)
    return fail(TextShapeError::invalid_shape_result, op, name + ": flags has an unknown bit");
  return {};
}

terreate::Result<void> checkRunContent(const ShapeResult &result, const ShapedRun &run,
                                       std::size_t run_index, const FontSet &set) {
  constexpr const char *op = "validate(ShapeResult)";
  const FontFace *face = set.find(run.font);
  if (face == nullptr)
    return fail(TextShapeError::unknown_font, op,
                runName(run_index) + ": font " + str(run.font.value) + " is not in the font set");
  if (face->units.units_per_em == 0)
    return std::unexpected(Error{make_error_code(FontError::zero_units_per_em), op,
                                 runName(run_index) + ": the face has units_per_em 0"});
  if (!(run.units == face->units))
    return fail(TextShapeError::invalid_run, op,
                runName(run_index) + ": units_per_em " + str(run.units.units_per_em) +
                    " differs from the face's " + str(face->units.units_per_em));
  for (std::uint32_t g = run.glyph_begin; g < run.glyph_end; ++g) {
    if (auto glyph = checkGlyph(result.glyphs[g], run, *face, g, run_index, set); !glyph)
      return glyph;
  }
  return checkRunClusters(result, run, run_index);
}

terreate::Result<void> validateResult(const ShapeResult &result,
                                      std::optional<std::uint64_t> text_size, const FontSet &set,
                                      const ShapeLimits &limits) {
  constexpr const char *op = "validate(ShapeResult)";
  if (text_size && *text_size > limits.max_text_bytes)
    return fail(TextShapeError::text_too_long, op,
                "the text has " + str(*text_size) + " bytes, above max_text_bytes " +
                    str(limits.max_text_bytes));
  if (result.runs.size() > limits.max_runs)
    return fail(TextShapeError::limit_exceeded, op,
                str(result.runs.size()) + " runs, above max_runs " + str(limits.max_runs));
  if (result.glyphs.size() > limits.max_glyphs)
    return fail(TextShapeError::limit_exceeded, op,
                str(result.glyphs.size()) + " glyphs, above max_glyphs " + str(limits.max_glyphs));
  if (auto runs = checkRuns(result, text_size); !runs)
    return runs;
  for (std::size_t i = 0; i < result.runs.size(); ++i) {
    if (auto content = checkRunContent(result, result.runs[i], i, set); !content)
      return content;
  }
  return {};
}

// ---------------------------------------------------------------------------------------------
// Measurement

// units * em / units_per_em in binary64, as fontUnitsToPixels, for an int64 length.
double toPixels(std::int64_t units, FontUnits font_units, const FontScale &scale) noexcept {
  return (static_cast<double>(units) * static_cast<double>(scale.em_pixels)) /
         static_cast<double>(font_units.units_per_em);
}

terreate::Result<float> toFloat(double value, const char *what) {
  if (!std::isfinite(value) ||
      std::fabs(value) > static_cast<double>(std::numeric_limits<float>::max()))
    return fail(TextShapeError::size_overflow, "measureShaped",
                std::string(what) + " does not fit a float");
  return static_cast<float>(value);
}

// The per-run quantities of a measurement, in binary64 pixels.
struct RunMeasure {
  double width = 0.0;
  double ascent = 0.0;
  double descent = 0.0;
  double gap = 0.0;
};

terreate::Result<RunMeasure> measureRun(const ShapeResult &result, const ShapedRun &run,
                                        std::size_t run_index, const FontSet &set,
                                        const FontScale &scale) {
  const FontFace *face = set.find(run.font);
  if (face == nullptr)
    return fail(TextShapeError::unknown_font, "measureShaped",
                runName(run_index) + ": font " + str(run.font.value) + " is not in the font set");
  if (!(run.units == face->units))
    return fail(TextShapeError::invalid_run, "measureShaped",
                runName(run_index) + ": units_per_em differs from the face's");
  if (run.units.units_per_em == 0)
    return std::unexpected(Error{make_error_code(FontError::zero_units_per_em), "measureShaped",
                                 runName(run_index) + ": units_per_em is 0"});
  std::int64_t advance = 0;
  for (std::uint32_t g = run.glyph_begin; g < run.glyph_end; ++g)
    advance += result.glyphs[g].x_advance;
  RunMeasure measure;
  measure.width = toPixels(advance, run.units, scale);
  measure.ascent = toPixels(face->metrics.ascender, run.units, scale);
  measure.descent = toPixels(-static_cast<std::int64_t>(face->metrics.descender), run.units, scale);
  measure.gap = toPixels(face->metrics.line_gap, run.units, scale);
  return measure;
}

} // namespace

auto text_shape_error_category() noexcept -> const std::error_category & {
  static const TextShapeErrorCategory category;
  return category;
}

auto make_error_code(TextShapeError error) noexcept -> std::error_code {
  return {static_cast<int>(error), text_shape_error_category()};
}

auto defaultShapeLimits() noexcept -> ShapeLimits {
  return {.max_text_bytes = 65'536,
          .max_codepoints = 65'536,
          .max_runs = 1'024,
          .max_glyphs = 262'144,
          .max_features = 32,
          .max_language_bytes = 35};
}

auto ScriptTag::valid() const noexcept -> bool {
  const auto c = chars();
  return isUpper(c[0]) && isLower(c[1]) && isLower(c[2]) && isLower(c[3]);
}

auto ScriptTag::chars() const noexcept -> std::array<char, 4> {
  return {static_cast<char>((value >> 24U) & 0xFFU), static_cast<char>((value >> 16U) & 0xFFU),
          static_cast<char>((value >> 8U) & 0xFFU), static_cast<char>(value & 0xFFU)};
}

auto makeScriptTag(std::string_view text) -> terreate::Result<ScriptTag> {
  if (text.size() != 4)
    return fail(TextShapeError::unsupported_script, "makeScriptTag",
                "a script tag has exactly 4 characters, got " + str(text.size()));
  const auto byte = [&text](std::size_t i) {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(text[i]));
  };
  const ScriptTag tag{(byte(0) << 24U) | (byte(1) << 16U) | (byte(2) << 8U) | byte(3)};
  if (!tag.valid())
    return fail(TextShapeError::unsupported_script, "makeScriptTag",
                "a script tag is one upper case and three lower case ASCII letters");
  return tag;
}

auto makeLanguageTag(std::string_view text, const ShapeLimits &limits)
    -> terreate::Result<LanguageTag> {
  LanguageTag tag;
  if (text.empty())
    return tag;
  if (const char *problem = languageProblem(text, limits); problem != nullptr)
    return fail(TextShapeError::invalid_language, "makeLanguageTag", problem);
  try {
    tag.text_.assign(text);
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
  return tag;
}

auto validate(const LanguageTag &tag, const ShapeLimits &limits) -> terreate::Result<void> {
  if (tag.empty())
    return {};
  if (const char *problem = languageProblem(tag.view(), limits); problem != nullptr)
    return fail(TextShapeError::invalid_language, "validate(LanguageTag)", problem);
  return {};
}

namespace {

terreate::Result<void> checkFeatures(const ShapeRequest &request, const ShapeLimits &limits) {
  constexpr const char *op = "validate(ShapeRequest)";
  if (request.features.size() > limits.max_features)
    return fail(TextShapeError::limit_exceeded, op,
                str(request.features.size()) + " features, above max_features " +
                    str(limits.max_features));
  for (std::size_t i = 0; i < request.features.size(); ++i) {
    const ShapeFeature &feature = request.features[i];
    const std::string name = "feature " + str(i);
    if (!validFeatureTag(feature.tag))
      return fail(TextShapeError::invalid_feature, op,
                  name +
                      ": the tag is not four printable ASCII characters with padding spaces last");
    if (feature.start > feature.end || feature.end > request.text.size())
      return fail(TextShapeError::invalid_feature, op,
                  name + ": range " + describeRange(feature.start, feature.end) +
                      " is not inside the text of " + str(request.text.size()) + " bytes");
  }
  return {};
}

} // namespace

auto validate(const ShapeRequest &request, const FontSet &set, const ShapeLimits &limits)
    -> terreate::Result<void> {
  constexpr const char *op = "validate(ShapeRequest)";
  if (!request.font.valid() || set.find(request.font) == nullptr)
    return fail(TextShapeError::unknown_font, op,
                "font " + str(request.font.value) + " is not in the font set");
  if (!isDirection(request.direction))
    return fail(TextShapeError::unsupported_direction, op, "direction is not ltr or rtl");
  if (!request.script.valid())
    return fail(TextShapeError::unsupported_script, op, "script is not a valid ScriptTag");
  if (request.utf8 != Utf8Policy::error && request.utf8 != Utf8Policy::replace_fffd)
    return fail(TextShapeError::invalid_policy, op, "utf8 is not an enumerator");
  if (request.missing != MissingCoverage::notdef && request.missing != MissingCoverage::error)
    return fail(TextShapeError::invalid_policy, op, "missing is not an enumerator");
  if (auto language = validate(request.language, limits); !language)
    return language;
  if (request.text.size() > limits.max_text_bytes)
    return fail(TextShapeError::text_too_long, op,
                "the text has " + str(request.text.size()) + " bytes, above max_text_bytes " +
                    str(limits.max_text_bytes));
  return checkFeatures(request, limits);
}

auto validate(const ShapeResult &result, const FontSet &set, const ShapeLimits &limits)
    -> terreate::Result<void> {
  return validateResult(result, std::nullopt, set, limits);
}

auto validate(const ShapeResult &result, std::size_t text_size, const FontSet &set,
              const ShapeLimits &limits) -> terreate::Result<void> {
  return validateResult(result, static_cast<std::uint64_t>(text_size), set, limits);
}

auto decodeUtf8(std::string_view text, Utf8Policy policy, std::vector<DecodedCodepoint> &out,
                const ShapeLimits &limits) -> terreate::Result<void> {
  constexpr const char *op = "decodeUtf8";
  out.clear();
  if (policy != Utf8Policy::error && policy != Utf8Policy::replace_fffd)
    return fail(TextShapeError::invalid_policy, op, "policy is not an enumerator");
  if (text.size() > limits.max_text_bytes)
    return fail(TextShapeError::text_too_long, op,
                "the text has " + str(text.size()) + " bytes, above max_text_bytes " +
                    str(limits.max_text_bytes));
  try {
    std::size_t index = 0;
    while (index < text.size()) {
      if (out.size() >= limits.max_codepoints) {
        out.clear();
        return fail(TextShapeError::limit_exceeded, op,
                    "more than max_codepoints " + str(limits.max_codepoints) + " code points");
      }
      const Utf8Step step = decodeOne(text, index);
      if (!step.well_formed && policy == Utf8Policy::error) {
        out.clear();
        return fail(TextShapeError::invalid_utf8, op,
                    "ill-formed UTF-8 at byte offset " + str(index));
      }
      out.push_back({step.cp, static_cast<std::uint32_t>(index), step.length});
      index += step.length;
    }
  } catch (const std::bad_alloc &) {
    out.clear();
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
  return {};
}

auto encodeUtf8(char32_t codepoint, std::string &out) -> terreate::Result<void> {
  if (codepoint > kMaxCodepoint || (codepoint >= 0xD800 && codepoint <= 0xDFFF))
    return fail(TextShapeError::invalid_utf8, "encodeUtf8",
                "not a Unicode scalar value: " + str(static_cast<std::uint32_t>(codepoint)));
  const auto cp = static_cast<std::uint32_t>(codepoint);
  const auto cont = [](std::uint32_t bits) { return static_cast<char>(0x80U | (bits & 0x3FU)); };
  try {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
      out.push_back(cont(cp));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
      out.push_back(cont(cp >> 6U));
      out.push_back(cont(cp));
    } else {
      out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
      out.push_back(cont(cp >> 12U));
      out.push_back(cont(cp >> 6U));
      out.push_back(cont(cp));
    }
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
  return {};
}

namespace {

// The clusters of one run, appended to `out`.
void appendRunClusters(const ShapeResult &result, const ShapedRun &run, std::uint32_t run_index,
                       std::vector<ShapedCluster> &out) {
  const bool rtl = run.direction == Direction::rtl;
  const std::size_t first = out.size();
  std::uint32_t g = run.glyph_begin;
  while (g < run.glyph_end) {
    ShapedCluster cluster;
    cluster.run = run_index;
    cluster.text_begin = result.glyphs[g].cluster;
    cluster.glyph_begin = g;
    while (g < run.glyph_end && result.glyphs[g].cluster == cluster.text_begin) {
      cluster.advance_x += result.glyphs[g].x_advance;
      ++g;
    }
    cluster.glyph_end = g;
    out.push_back(cluster);
  }
  // Text ends: ltr, the next cluster's start (the run's end for the last); rtl, the previous
  // (visually left) cluster's start (the run's end for the first).
  for (std::size_t i = first; i < out.size(); ++i) {
    if (rtl) {
      out[i].text_end = i == first ? run.text_end : out[i - 1].text_begin;
    } else {
      out[i].text_end = i + 1 == out.size() ? run.text_end : out[i + 1].text_begin;
    }
  }
}

// What buildClusters and measureShaped rely on: runs partition the glyphs, ranges are sane.
terreate::Result<void> checkClusterable(const ShapeResult &result) {
  if (auto runs = checkRuns(result, std::nullopt); !runs)
    return runs;
  for (std::size_t i = 0; i < result.runs.size(); ++i) {
    if (auto clusters = checkRunClusters(result, result.runs[i], i); !clusters)
      return clusters;
  }
  return {};
}

} // namespace

auto buildClusters(const ShapeResult &result) -> terreate::Result<std::vector<ShapedCluster>> {
  if (auto structure = checkClusterable(result); !structure)
    return std::unexpected(structure.error());
  std::vector<ShapedCluster> clusters;
  try {
    clusters.reserve(result.glyphs.size());
    for (std::size_t i = 0; i < result.runs.size(); ++i)
      appendRunClusters(result, result.runs[i], static_cast<std::uint32_t>(i), clusters);
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
  return clusters;
}

auto measureShaped(const ShapeResult &result, const FontSet &set, const FontScale &scale)
    -> terreate::Result<TextMetrics> {
  if (auto checked = validate(scale); !checked)
    return std::unexpected(checked.error());
  if (auto runs = checkRuns(result, std::nullopt); !runs)
    return std::unexpected(runs.error());
  double width = 0.0;
  std::optional<RunMeasure> tallest;
  for (std::size_t i = 0; i < result.runs.size(); ++i) {
    const auto measure = measureRun(result, result.runs[i], i, set, scale);
    if (!measure)
      return std::unexpected(measure.error());
    width += measure->width;
    if (!tallest) {
      tallest = *measure;
    } else {
      tallest->ascent = std::max(tallest->ascent, measure->ascent);
      tallest->descent = std::max(tallest->descent, measure->descent);
      tallest->gap = std::max(tallest->gap, measure->gap);
    }
  }
  TextMetrics metrics;
  const auto width_px = toFloat(width, "the width");
  if (!width_px)
    return std::unexpected(width_px.error());
  metrics.width = *width_px;
  if (!tallest)
    return metrics;
  const auto ascent = toFloat(tallest->ascent, "the ascent");
  if (!ascent)
    return std::unexpected(ascent.error());
  const auto descent = toFloat(tallest->descent, "the descent");
  if (!descent)
    return std::unexpected(descent.error());
  const auto height = toFloat(tallest->ascent + tallest->descent + tallest->gap, "the line height");
  if (!height)
    return std::unexpected(height.error());
  metrics.ascent = *ascent;
  metrics.descent = *descent;
  metrics.line_height = *height;
  return metrics;
}

} // namespace terreate::asset
