#include <terreate/adapter/asset_icu/bidi.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <vector>

#include "icu_backend.hpp"
#include "icu_support.hpp"

namespace terreate::adapter::asset_icu {
namespace {

namespace asset = terreate::asset;
using support::backendError;
using support::kMaxIcuBytes;
using support::makeError;

constexpr const char *kOperation = "resolveBidi";

// Appended to the text of each paragraph given to ICU and ignored in the result: a paragraph
// separator, then a paragraph of one L and one R character. ICU takes a shortcut for a text whose
// characters are all of one direction (no R, AL, RLE, RLO or RLI: all levels are the paragraph
// level 0; no L: all are 1), and then it does not resolve the levels the algorithm gives (an
// `LRE a` in an ltr paragraph has level 2, a lone AN has level 2; the shortcut says 0). The
// separator ends the paragraph exactly as the end of the text does (X8, L1, the end of the
// sequences), the next paragraph is resolved on its own, and the L and the R make the whole text
// mixed, so ICU resolves in full. BidiTest.txt (all its cases) shows that the levels are then the
// ones of the algorithm.
constexpr UChar kSentinel[] = {0x2029, 0x0061, 0x05D0};

// The text of ONE paragraph as ICU gets it (UTF-16), and the mapping between it and the code
// points, and so the ORIGINAL bytes. Built from the code points Asset's decodeUtf8 made, so an
// ill-formed subsequence the policy replaced is the one U+FFFD it stands for. `unit_begin[i]` is
// the index of the first UTF-16 unit of the i-th code point of the paragraph (two units for a code
// point above U+FFFF), strictly increasing.
struct Utf16Paragraph {
  std::vector<UChar> units;
  std::vector<std::int32_t> unit_begin;
};

// Fills `out` (cleared first) with the code points [first, last) and the sentinel.
void toUtf16(const std::vector<asset::DecodedCodepoint> &cps, std::size_t first, std::size_t last,
             Utf16Paragraph &out) {
  out.units.clear();
  out.unit_begin.clear();
  for (std::size_t i = first; i < last; ++i) {
    out.unit_begin.push_back(static_cast<std::int32_t>(out.units.size()));
    const auto value = static_cast<std::uint32_t>(cps[i].cp);
    if (value >= 0x10000) {
      const std::uint32_t offset = value - 0x10000;
      out.units.push_back(static_cast<UChar>(0xD800 + (offset >> 10)));
      out.units.push_back(static_cast<UChar>(0xDC00 + (offset & 0x3FF)));
    } else {
      out.units.push_back(static_cast<UChar>(value));
    }
  }
  out.units.insert(out.units.end(), std::begin(kSentinel), std::end(kSentinel));
}

// Rule P1: a paragraph ends after a paragraph separator (Bidi_Class B), and CR LF is one separator.
bool endsParagraph(const std::vector<asset::DecodedCodepoint> &cps, std::size_t index) {
  if (u_charDirection(static_cast<UChar32>(cps[index].cp)) != U_BLOCK_SEPARATOR)
    return false;
  return !(cps[index].cp == U'\r' && index + 1 < cps.size() && cps[index + 1].cp == U'\n');
}

// ICU gives a nonspacing mark that follows a paired bracket (directly, or after boundary neutrals
// such as ZWJ) the paragraph level when the mark ends the paragraph, as if it were whitespace for
// rule L1; it is not (L1 lists whitespace and isolate formatting characters), and by W1 and N0 the
// mark has the resolved level of the bracket. BidiCharacterTest.txt has nine such lines. Only a
// mark at the paragraph level whose bracket has another level is changed, so a case ICU resolves
// rightly is never touched; the boundary neutrals between the bracket and the mark take the same
// level.
void fixMarksAfterBrackets(const std::vector<asset::DecodedCodepoint> &cps, std::size_t first,
                           std::size_t last, UBiDiLevel base, std::vector<UBiDiLevel> &levels) {
  for (std::size_t i = first; i < last; ++i) {
    const auto direction = u_charDirection(static_cast<UChar32>(cps[i].cp));
    if (direction != U_DIR_NON_SPACING_MARK || levels[i - first] != base)
      continue;
    std::size_t j = i;
    while (j > first) {
      const auto before = u_charDirection(static_cast<UChar32>(cps[j - 1].cp));
      if (before != U_BOUNDARY_NEUTRAL && before != U_DIR_NON_SPACING_MARK)
        break;
      --j;
    }
    if (j == first || u_getIntPropertyValue(static_cast<UChar32>(cps[j - 1].cp),
                                            UCHAR_BIDI_PAIRED_BRACKET_TYPE) == U_BPT_NONE)
      continue;
    const UBiDiLevel bracket_level = levels[j - 1 - first];
    if (bracket_level == base)
      continue;
    for (std::size_t k = j; k <= i; ++k)
      levels[k - first] = bracket_level;
  }
}

auto fail(const char *detail) -> std::unexpected<terreate::Error> {
  return std::unexpected(makeError(IcuError::backend_failure, kOperation, detail));
}

// Resolves the paragraph of the code points [first, last) with `bidi` and appends it to `out`.
auto resolveParagraph(const std::vector<asset::DecodedCodepoint> &cps, std::size_t first,
                      std::size_t last, UBiDiLevel paragraph_level, UBiDi *bidi,
                      Utf16Paragraph &text, BidiResult &out) -> terreate::Result<void> {
  toUtf16(cps, first, last, text);
  if (text.units.size() > kMaxIcuBytes) {
    return std::unexpected(
        makeError(asset::TextShapeError::text_too_long, kOperation, "the text is above 2 GiB"));
  }
  UErrorCode status = U_ZERO_ERROR;
  ubidi_setPara(bidi, text.units.data(), static_cast<std::int32_t>(text.units.size()),
                paragraph_level, nullptr, &status);
  if (U_FAILURE(status))
    return std::unexpected(backendError(kOperation, "ubidi_setPara", status));
  const UBiDiLevel base = ubidi_getParaLevel(bidi);
  const UBiDiLevel *levels = ubidi_getLevels(bidi, &status);
  if (U_FAILURE(status) || levels == nullptr)
    return std::unexpected(backendError(kOperation, "ubidi_getLevels", status));
  if (base > 1)
    return fail("ICU returned a paragraph level above 1");

  BidiParagraph paragraph;
  paragraph.text_begin = cps[first].byte_offset;
  paragraph.text_end = cps[last - 1].byte_offset + cps[last - 1].byte_length;
  paragraph.base_level = base;
  paragraph.run_begin = static_cast<std::uint32_t>(out.runs.size());
  // The level of each code point (both units of a surrogate pair carry the level of the character).
  std::vector<UBiDiLevel> cp_levels(last - first);
  for (std::size_t i = first; i < last; ++i)
    cp_levels[i - first] = levels[text.unit_begin[i - first]];
  fixMarksAfterBrackets(cps, first, last, base, cp_levels);
  for (std::size_t i = first; i < last; ++i) {
    const UBiDiLevel level = cp_levels[i - first];
    if (level > asset::kMaxBidiLevel) {
      // UAX #9 allows one level above the 125 explicit ones (a strong character of the opposite
      // direction inside the deepest embedding); asset::ShapedRun::bidi_level does not.
      return std::unexpected(
          makeError(asset::TextShapeError::limit_exceeded, kOperation,
                    "the text resolves to a level above 125 (more than 62 nested "
                    "embeddings), which asset::ShapedRun cannot carry"));
    }
    const std::uint32_t begin = cps[i].byte_offset;
    const std::uint32_t end = begin + cps[i].byte_length;
    if (paragraph.run_begin < out.runs.size() && out.runs.back().level == level) {
      out.runs.back().text_end = end;
    } else {
      out.runs.push_back({begin, end, level});
    }
  }
  paragraph.run_end = static_cast<std::uint32_t>(out.runs.size());
  out.paragraphs.push_back(paragraph);
  return {};
}

} // namespace

auto resolveBidi(std::string_view text, const BidiOptions &options,
                 const asset::ShapeLimits &limits, BidiResult &out) -> terreate::Result<void> {
  out.paragraphs.clear();
  out.runs.clear();
  UBiDiLevel paragraph_level = 0;
  switch (options.paragraph) {
  case ParagraphDirection::ltr:
    paragraph_level = 0;
    break;
  case ParagraphDirection::rtl:
    paragraph_level = 1;
    break;
  case ParagraphDirection::auto_first_strong:
    paragraph_level = UBIDI_DEFAULT_LTR;
    break;
  default:
    return std::unexpected(makeError(IcuError::invalid_option, kOperation,
                                     "the paragraph direction is not an enumerator"));
  }
  if (options.utf8 != asset::Utf8Policy::error && options.utf8 != asset::Utf8Policy::replace_fffd) {
    return std::unexpected(makeError(asset::TextShapeError::invalid_policy, kOperation,
                                     "the Utf8Policy is not an enumerator"));
  }
  if (auto loaded = support::checkLoadedVersion(kOperation); !loaded)
    return loaded;
  if (text.size() > kMaxIcuBytes) {
    return std::unexpected(
        makeError(asset::TextShapeError::text_too_long, kOperation, "the text is above 2 GiB"));
  }
  try {
    std::vector<asset::DecodedCodepoint> cps;
    if (auto decoded = asset::decodeUtf8(text, options.utf8, cps, limits); !decoded)
      return decoded;
    if (cps.empty())
      return {};
    backend::Bidi bidi(ubidi_open());
    if (!bidi)
      return std::unexpected(makeError(IcuError::out_of_memory, kOperation, "ubidi_open"));
    // The paragraphs are found here (rule P1) and resolved one at a time: with one call for the
    // whole text ICU computes the start of a paragraph (sos) from the end of the previous one, so a
    // digit at the start of an ltr paragraph after an rtl one would not become L (rule W7).
    Utf16Paragraph paragraph_text;
    std::size_t first = 0;
    for (std::size_t i = 0; i < cps.size(); ++i) {
      if (!endsParagraph(cps, i) && i + 1 != cps.size())
        continue;
      if (auto done =
              resolveParagraph(cps, first, i + 1, paragraph_level, bidi.get(), paragraph_text, out);
          !done) {
        out.paragraphs.clear();
        out.runs.clear();
        return done;
      }
      first = i + 1;
    }
  } catch (const std::bad_alloc &) {
    out.paragraphs.clear();
    out.runs.clear();
    return std::unexpected(Error{make_error_code(asset::TextShapeError::size_overflow)});
  }
  return {};
}

} // namespace terreate::adapter::asset_icu
