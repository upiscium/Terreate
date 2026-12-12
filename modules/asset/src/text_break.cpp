#include <terreate/asset/text_layout.hpp>

#include <cstddef>
#include <limits>
#include <new>
#include <optional>
#include <vector>

namespace terreate::asset {
namespace {

constexpr char32_t kLineFeed = 0x0A;
constexpr char32_t kCarriageReturn = 0x0D;

bool isTerminator(char32_t cp) noexcept {
  return (cp >= 0x0A && cp <= 0x0D) || cp == 0x85 || cp == 0x2028 || cp == 0x2029;
}

// The characters whose run hangs at the end of a line.
bool isBreakingSpace(char32_t cp) noexcept { return cp == 0x20 || cp == 0x09 || cp == 0x200B; }

bool isAsciiAlnum(char32_t cp) noexcept {
  return (cp >= U'0' && cp <= U'9') || (cp >= U'A' && cp <= U'Z') || (cp >= U'a' && cp <= U'z');
}

bool isCjk(char32_t cp) noexcept {
  return (cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
         (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
         (cp >= 0x20000 && cp <= 0x323AF);
}

bool isCjkStop(char32_t cp) noexcept {
  return cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF0E;
}

using Codepoints = std::vector<DecodedCodepoint>;

// The first byte of the maximal run of breaking spaces that ends just before code point `end`;
// the offset of `end` itself (or the end of the text) when there is none.
std::uint32_t hangStart(const Codepoints &cps, std::size_t end, std::uint32_t text_end) noexcept {
  std::size_t first = end;
  while (first > 0 && isBreakingSpace(cps[first - 1].cp))
    --first;
  return first < cps.size() ? cps[first].byte_offset : text_end;
}

// The mandatory break after the terminator that ends just before code point `end`.
BreakOpportunity mandatoryAfter(const Codepoints &cps, std::size_t end, std::uint32_t offset,
                                std::uint32_t text_end) noexcept {
  std::size_t first = end - 1;
  if (cps[first].cp == kLineFeed && first > 0 && cps[first - 1].cp == kCarriageReturn)
    --first;
  return {offset, BreakKind::mandatory, hangStart(cps, first, text_end)};
}

// Whether an optional break without hanging text is allowed between code points `end - 1` and
// `end` (the hyphen and CJK rules).
bool isInnerBreak(const Codepoints &cps, std::size_t end) noexcept {
  const char32_t prev = cps[end - 1].cp;
  const char32_t next = cps[end].cp;
  if (prev == U'-')
    return end >= 2 && isAsciiAlnum(cps[end - 2].cp) && isAsciiAlnum(next);
  return (isCjk(prev) || isCjkStop(prev)) && isCjk(next);
}

// The opportunity at the boundary before code point `end` (`end == cps.size()` is the end of the
// text), if any.
std::optional<BreakOpportunity> opportunityAt(const Codepoints &cps, std::size_t end,
                                              std::uint32_t text_end) noexcept {
  const bool has_next = end < cps.size();
  const std::uint32_t offset = has_next ? cps[end].byte_offset : text_end;
  const char32_t prev = cps[end - 1].cp;
  if (isTerminator(prev)) {
    if (prev == kCarriageReturn && has_next && cps[end].cp == kLineFeed)
      return std::nullopt;
    return mandatoryAfter(cps, end, offset, text_end);
  }
  if (has_next && isTerminator(cps[end].cp))
    return std::nullopt;
  if (isBreakingSpace(prev)) {
    if (has_next && isBreakingSpace(cps[end].cp))
      return std::nullopt;
    return BreakOpportunity{offset, BreakKind::optional, hangStart(cps, end, text_end)};
  }
  if (has_next && isInnerBreak(cps, end))
    return BreakOpportunity{offset, BreakKind::optional, offset};
  return std::nullopt;
}

} // namespace

auto simpleBreakOpportunities(std::string_view text, Utf8Policy policy, const ShapeLimits &limits,
                              std::vector<BreakOpportunity> &out) -> terreate::Result<void> {
  out.clear();
  Codepoints cps;
  if (auto decoded = decodeUtf8(text, policy, cps, limits); !decoded)
    return decoded;
  if (text.size() > std::numeric_limits<std::uint32_t>::max())
    return std::unexpected(Error{make_error_code(TextShapeError::text_too_long)});
  try {
    const auto text_end = static_cast<std::uint32_t>(text.size());
    for (std::size_t i = 1; i <= cps.size(); ++i) {
      if (const auto found = opportunityAt(cps, i, text_end); found)
        out.push_back(*found);
    }
  } catch (const std::bad_alloc &) {
    out.clear();
    return std::unexpected(Error{make_error_code(TextShapeError::size_overflow)});
  }
  return {};
}

} // namespace terreate::asset
