#include <terreate/asset/text_bidi.hpp>

#include <limits>
#include <new>
#include <string>

#include "text_shape_pieces.hpp"

namespace terreate::asset {
namespace {

constexpr const char *kValidate = "validate(BidiLevelRun)";

std::unexpected<Error> fail(TextShapeError error, const char *operation,
                            const std::string &detail) {
  try {
    return std::unexpected(Error{make_error_code(error), operation, detail});
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(error)});
  }
}

} // namespace

auto validate(std::span<const BidiLevelRun> levels, std::size_t text_size)
    -> terreate::Result<void> {
  if (text_size > std::numeric_limits<std::uint32_t>::max())
    return fail(TextShapeError::size_overflow, kValidate, "the text is above 4 GiB");
  std::uint32_t expected = 0;
  for (std::size_t i = 0; i < levels.size(); ++i) {
    const BidiLevelRun &run = levels[i];
    const std::string name = "level run " + std::to_string(i);
    if (run.text_begin != expected)
      return fail(TextShapeError::invalid_run, kValidate,
                  name + ": starts at byte " + std::to_string(run.text_begin) + ", expected " +
                      std::to_string(expected) + " (the runs must be adjacent from byte 0)");
    if (run.text_end <= run.text_begin)
      return fail(TextShapeError::invalid_run, kValidate, name + ": is empty");
    if (run.text_end > text_size)
      return fail(TextShapeError::invalid_run, kValidate,
                  name + ": ends at byte " + std::to_string(run.text_end) + ", past the text of " +
                      std::to_string(text_size) + " bytes");
    if (run.level > kMaxBidiLevel)
      return fail(TextShapeError::invalid_run, kValidate,
                  name + ": level " + std::to_string(run.level) + " is above 125");
    expected = run.text_end;
  }
  if (expected != text_size)
    return fail(TextShapeError::invalid_run, kValidate,
                "the level runs end at byte " + std::to_string(expected) + ", the text has " +
                    std::to_string(text_size) + " bytes");
  return {};
}

auto itemizeBidiRuns(std::span<const DecodedCodepoint> codepoints,
                     std::span<const BidiLevelRun> levels, const FontSet &set, FontId requested,
                     FallbackSelector selector, MissingCoverage missing, const ShapeLimits &limits)
    -> terreate::Result<std::vector<BidiTextRun>> {
  constexpr const char *op = "itemizeBidiRuns";
  const std::size_t text_size =
      codepoints.empty()
          ? 0
          : static_cast<std::size_t>(codepoints.back().byte_offset) + codepoints.back().byte_length;
  if (const auto valid = validate(levels, text_size); !valid)
    return std::unexpected(valid.error());
  const auto fonts = itemizeFonts(codepoints, set, requested, selector, missing, limits);
  if (!fonts)
    return std::unexpected(fonts.error());
  try {
    std::vector<BidiTextRun> pieces;
    std::size_t level_index = 0;
    for (const TextRun &font_run : *fonts) {
      std::size_t piece_level_index = levels.size(); // the level run of the open piece
      for (std::uint32_t i = font_run.cp_begin; i < font_run.cp_end; ++i) {
        const DecodedCodepoint &point = codepoints[i];
        const std::uint32_t end = point.byte_offset + point.byte_length;
        while (level_index < levels.size() && point.byte_offset >= levels[level_index].text_end)
          ++level_index;
        if (level_index == levels.size())
          return fail(TextShapeError::invalid_run, op,
                      "the code points are not in increasing byte order inside the text");
        if (end > levels[level_index].text_end)
          return fail(TextShapeError::invalid_run, op,
                      "level run " + std::to_string(level_index) + " ends at byte " +
                          std::to_string(levels[level_index].text_end) +
                          ", inside the character that starts at byte " +
                          std::to_string(point.byte_offset));
        if (piece_level_index != level_index) {
          if (pieces.size() >= limits.max_runs)
            return fail(TextShapeError::limit_exceeded, op,
                        "more than " + std::to_string(limits.max_runs) + " runs (at code point " +
                            std::to_string(i) + ")");
          const std::uint8_t level = levels[level_index].level;
          pieces.push_back({TextRun{font_run.font, point.byte_offset, point.byte_offset, i, i},
                            level, directionOfLevel(level)});
          piece_level_index = level_index;
        }
        pieces.back().run.text_end = end;
        pieces.back().run.cp_end = i + 1;
      }
    }
    return pieces;
  } catch (const std::bad_alloc &) {
    return fail(TextShapeError::size_overflow, op, "memory for the runs could not be allocated");
  }
}

auto shapeBidiText(const ShapeRequest &request, std::span<const BidiLevelRun> levels,
                   const FontSet &set, FallbackSelector selector, ShaperView shaper,
                   const ShaperCapabilities &capabilities, const ShapeLimits &limits)
    -> terreate::Result<ShapeResult> {
  constexpr const char *op = "shapeBidiText";
  if (const auto valid = validate(request, set, limits); !valid)
    return std::unexpected(valid.error());
  if (const auto valid = validate(levels, request.text.size()); !valid)
    return std::unexpected(valid.error());
  if (!shaper)
    return fail(TextShapeError::shaper_not_bound, op, "no shaper is bound");
  bool any_rtl = false;
  for (const BidiLevelRun &run : levels)
    any_rtl = any_rtl || directionOfLevel(run.level) == Direction::rtl;
  if (any_rtl && !capabilities.bidi)
    return fail(TextShapeError::unsupported_direction, op,
                "the shaper cannot shape right-to-left text (ShaperCapabilities::bidi)");
  if (!capabilities.complex_scripts && !isSimpleScript(request.script))
    return fail(TextShapeError::unsupported_script, op,
                "the shaper cannot shape this script (ShaperCapabilities::complex_scripts)");
  try {
    std::vector<DecodedCodepoint> codepoints;
    if (const auto decoded = decodeUtf8(request.text, request.utf8, codepoints, limits); !decoded)
      return std::unexpected(decoded.error());
    const auto items =
        itemizeBidiRuns(codepoints, levels, set, request.font, selector, request.missing, limits);
    if (!items)
      return std::unexpected(items.error());
    std::vector<detail::ShapePiece> pieces;
    pieces.reserve(items->size());
    for (const BidiTextRun &item : *items)
      pieces.push_back({item.run, item.direction, item.level});
    return detail::shapePieces(request, set, shaper, limits, codepoints, pieces);
  } catch (const std::bad_alloc &) {
    return fail(TextShapeError::size_overflow, op, "memory for the result could not be allocated");
  }
}

} // namespace terreate::asset
