#include <terreate/asset/text_itemize.hpp>

#include <limits>
#include <new>
#include <string>
#include <utility>

namespace terreate::asset {
namespace {

std::unexpected<Error> fail(TextShapeError error, const std::string &detail) {
  try {
    return std::unexpected(Error{make_error_code(error), "itemizeFonts", detail});
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(error)});
  }
}

// Sorted by `first`, non-overlapping; documented at isFontInheritingCodepoint.
constexpr CodepointRange kInheriting[] = {
    {0x0300, 0x036F}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF},   {0x200B, 0x200F},
    {0x202A, 0x202E}, {0x2060, 0x206F}, {0x20D0, 0x20FF},   {0xFE00, 0xFE0F},
    {0xFE20, 0xFE2F}, {0xFEFF, 0xFEFF}, {0xE0020, 0xE007F}, {0xE0100, 0xE01EF},
};

bool isMissing(const Error &error) {
  return error.code() == make_error_code(FontError::no_font_covers_codepoint);
}

// The state of one itemization.
struct Itemizer {
  const FontSet &set;
  FontId requested;
  FallbackSelector selector;
  MissingCoverage missing;
  std::uint32_t max_runs;
  std::vector<TextRun> runs{};
  FontId current{};
  const FontFace *face = nullptr;

  // The face for a code point the current face does not cover.
  terreate::Result<FontId> choose(const DecodedCodepoint &point, std::size_t index) const {
    const auto answer = selector.select(point.cp, requested, set);
    if (!answer) {
      if (isMissing(answer.error()) && missing == MissingCoverage::notdef)
        return requested;
      return std::unexpected(answer.error());
    }
    if (set.find(*answer) == nullptr)
      return fail(TextShapeError::unknown_font,
                  "code point " + std::to_string(index) + ": the selector returned font " +
                      std::to_string(answer->value) + ", which is not in the font set");
    return *answer;
  }

  // Extends the last run or starts a new one for `chosen`.
  terreate::Result<void> add(FontId chosen, const DecodedCodepoint &point, std::size_t index) {
    const std::uint64_t end = static_cast<std::uint64_t>(point.byte_offset) + point.byte_length;
    if (end > std::numeric_limits<std::uint32_t>::max())
      return fail(TextShapeError::size_overflow, "a byte offset does not fit 32 bits");
    if (runs.empty() || runs.back().font != chosen) {
      if (runs.size() >= max_runs)
        return fail(TextShapeError::limit_exceeded, "more than " + std::to_string(max_runs) +
                                                        " runs (at code point " +
                                                        std::to_string(index) + ")");
      runs.push_back({chosen, point.byte_offset, 0, static_cast<std::uint32_t>(index),
                      static_cast<std::uint32_t>(index)});
    }
    runs.back().text_end = static_cast<std::uint32_t>(end);
    runs.back().cp_end = static_cast<std::uint32_t>(index + 1);
    return {};
  }

  terreate::Result<void> step(const DecodedCodepoint &point, std::size_t index) {
    FontId chosen = current;
    if (!isFontInheritingCodepoint(point.cp) && !face->coverage.covers(point.cp)) {
      const auto next = choose(point, index);
      if (!next)
        return std::unexpected(next.error());
      chosen = *next;
    }
    if (const auto added = add(chosen, point, index); !added)
      return added;
    if (chosen != current) {
      current = chosen;
      face = set.find(chosen);
    }
    return {};
  }
};

} // namespace

auto isFontInheritingCodepoint(char32_t codepoint) noexcept -> bool {
  for (const CodepointRange &range : kInheriting) {
    if (codepoint < range.first)
      return false;
    if (codepoint <= range.last)
      return true;
  }
  return false;
}

auto itemizeFonts(std::span<const DecodedCodepoint> codepoints, const FontSet &set,
                  FontId requested, FallbackSelector selector, MissingCoverage missing,
                  const ShapeLimits &limits) -> terreate::Result<std::vector<TextRun>> {
  if (!selector)
    return std::unexpected(Error{make_error_code(FontError::selector_not_bound), "itemizeFonts",
                                 "no fallback selector is bound"});
  if (missing != MissingCoverage::notdef && missing != MissingCoverage::error)
    return fail(TextShapeError::invalid_policy, "MissingCoverage is not an enumerator");
  const FontFace *requested_face = set.find(requested);
  if (!requested.valid() || requested_face == nullptr)
    return fail(TextShapeError::unknown_font, "the requested font " +
                                                  std::to_string(requested.value) +
                                                  " is not in the font set");
  try {
    Itemizer itemizer{set, requested, selector, missing, limits.max_runs};
    itemizer.current = requested;
    itemizer.face = requested_face;
    for (std::size_t i = 0; i < codepoints.size(); ++i) {
      if (const auto done = itemizer.step(codepoints[i], i); !done)
        return std::unexpected(done.error());
    }
    return std::move(itemizer.runs);
  } catch (const std::bad_alloc &) {
    return fail(TextShapeError::size_overflow, "memory for the runs could not be allocated");
  }
}

} // namespace terreate::asset
