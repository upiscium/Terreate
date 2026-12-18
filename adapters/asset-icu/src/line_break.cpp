#include <terreate/adapter/asset_icu/line_break.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include "icu_backend.hpp"

namespace terreate::adapter::asset_icu {
namespace {

namespace asset = terreate::asset;

constexpr char32_t kLineFeed = 0x0A;
constexpr char32_t kCarriageReturn = 0x0D;
// The most bytes ICU indexes: its boundaries are int32_t.
constexpr std::size_t kMaxIcuBytes =
    static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max());

// The same sets as asset::simpleBreakOpportunities: the line terminators and the breaking spaces
// that hang at the end of a line.
bool isTerminator(char32_t cp) noexcept {
  return (cp >= 0x0A && cp <= 0x0D) || cp == 0x85 || cp == 0x2028 || cp == 0x2029;
}
bool isBreakingSpace(char32_t cp) noexcept { return cp == 0x20 || cp == 0x09 || cp == 0x200B; }

// Never throws: a failure to build the detail text drops the detail, not the error.
template <typename Code>
auto makeError(Code code, const char *operation, const std::string &detail) -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

auto textError(asset::TextShapeError code, const char *operation, const char *detail)
    -> terreate::Error {
  return makeError(code, operation, detail);
}

constexpr const char *kOperation = "lineBreakOpportunities";

auto backendError(const char *what, UErrorCode status) -> terreate::Error {
  const IcuError code =
      status == U_MEMORY_ALLOCATION_ERROR ? IcuError::out_of_memory : IcuError::backend_failure;
  try {
    return terreate::Error{make_error_code(code), kOperation,
                           std::string(what) + ": " + u_errorName(status)};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

const char *strictnessKeyword(LineBreakStrictness strictness) noexcept {
  switch (strictness) {
  case LineBreakStrictness::strict:
    return "strict";
  case LineBreakStrictness::normal:
    return "normal";
  case LineBreakStrictness::loose:
    return "loose";
  }
  return nullptr;
}

// The ICU locale ID for a language tag and a strictness: the base name of the tag (language, script
// and region; extensions and keywords of the tag dropped) with the keyword lb set explicitly, so
// the result never depends on the default of a locale or of the process.
auto makeLocaleId(const asset::LanguageTag &language, const char *strictness)
    -> terreate::Result<std::string> {
  char base[ULOC_FULLNAME_CAPACITY] = {};
  if (!language.empty()) {
    std::string tag;
    try {
      tag.assign(language.view());
    } catch (const std::bad_alloc &) {
      return std::unexpected(Error{make_error_code(IcuError::out_of_memory)});
    }
    UErrorCode status = U_ZERO_ERROR;
    char parsed_id[ULOC_FULLNAME_CAPACITY] = {};
    std::int32_t parsed_length = 0;
    uloc_forLanguageTag(tag.c_str(), parsed_id, static_cast<std::int32_t>(sizeof parsed_id),
                        &parsed_length, &status);
    if (U_FAILURE(status) || parsed_length != static_cast<std::int32_t>(tag.size())) {
      return std::unexpected(textError(asset::TextShapeError::invalid_language, kOperation,
                                       "ICU does not accept the language tag"));
    }
    status = U_ZERO_ERROR;
    const std::int32_t length =
        uloc_getBaseName(parsed_id, base, static_cast<std::int32_t>(sizeof base), &status);
    if (U_FAILURE(status) || length < 0 || length >= static_cast<std::int32_t>(sizeof base)) {
      return std::unexpected(textError(asset::TextShapeError::invalid_language, kOperation,
                                       "the language tag is too long for an ICU locale"));
    }
  }
  char full[ULOC_FULLNAME_CAPACITY + 16] = {};
  std::strncpy(full, base, sizeof full - 1);
  UErrorCode status = U_ZERO_ERROR;
  const std::int32_t length =
      uloc_setKeywordValue("lb", strictness, full, static_cast<std::int32_t>(sizeof full), &status);
  if (U_FAILURE(status) || length <= 0 || length >= static_cast<std::int32_t>(sizeof full)) {
    return std::unexpected(backendError("uloc_setKeywordValue", status));
  }
  try {
    return std::string(full, static_cast<std::size_t>(length));
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(IcuError::out_of_memory)});
  }
}

// The text ICU breaks. Well-formed UTF-8 is used as it is (an ICU UTF-8 UText indexes bytes, so
// its boundaries are byte offsets of the original). Ill-formed UTF-8 that the policy replaces is
// rewritten with one U+FFFD (three bytes) per replacement, and `icu_offsets` maps the code point
// index to its offset in the rewritten text.
struct IcuText {
  std::string_view bytes;
  std::string rewritten{};
  std::vector<std::uint32_t> icu_offsets{};
  bool is_rewritten = false;
};

bool isWellFormedReplacement(std::string_view text, const asset::DecodedCodepoint &cp) noexcept {
  return cp.byte_length == 3 && text.substr(cp.byte_offset, 3) == "\xEF\xBF\xBD";
}

auto prepareText(std::string_view text, const std::vector<asset::DecodedCodepoint> &cps,
                 IcuText &out) -> terreate::Result<void> {
  out.bytes = text;
  bool replaced = false;
  for (const asset::DecodedCodepoint &cp : cps) {
    if (cp.cp == 0xFFFD && !isWellFormedReplacement(text, cp)) {
      replaced = true;
      break;
    }
  }
  if (!replaced)
    return {};
  try {
    out.is_rewritten = true;
    out.rewritten.reserve(text.size() + 2 * cps.size());
    out.icu_offsets.reserve(cps.size() + 1);
    for (const asset::DecodedCodepoint &cp : cps) {
      out.icu_offsets.push_back(static_cast<std::uint32_t>(out.rewritten.size()));
      if (auto encoded = asset::encodeUtf8(cp.cp, out.rewritten); !encoded)
        return std::unexpected(encoded.error());
    }
    out.icu_offsets.push_back(static_cast<std::uint32_t>(out.rewritten.size()));
    out.bytes = out.rewritten;
  } catch (const std::bad_alloc &) {
    return std::unexpected(Error{make_error_code(asset::TextShapeError::size_overflow)});
  }
  if (out.bytes.size() > kMaxIcuBytes) {
    return std::unexpected(textError(asset::TextShapeError::text_too_long, kOperation,
                                     "the text with its replacements is above 2 GiB"));
  }
  return {};
}

auto fillOpportunities(std::string_view text, const std::vector<asset::DecodedCodepoint> &cps,
                       const IcuText &icu_text, UBreakIterator *iterator,
                       std::vector<asset::BreakOpportunity> &out) -> terreate::Result<void> {
  const std::size_t count = cps.size();
  const auto icu_size = static_cast<std::int64_t>(icu_text.bytes.size());
  const auto text_end = static_cast<std::uint32_t>(text.size());
  const auto icuOffset = [&](std::size_t index) -> std::int64_t {
    if (index >= count)
      return icu_size;
    return icu_text.is_rewritten ? icu_text.icu_offsets[index]
                                 : static_cast<std::int64_t>(cps[index].byte_offset);
  };

  std::size_t j = 0;
  std::uint32_t previous = 0;
  ubrk_first(iterator);
  for (std::int32_t boundary = ubrk_next(iterator); boundary != UBRK_DONE;
       boundary = ubrk_next(iterator)) {
    if (boundary <= 0 || boundary > icu_size) {
      return std::unexpected(makeError(IcuError::backend_failure, kOperation,
                                       "ICU returned a boundary outside the text"));
    }
    // j: the first code point that starts at or after the boundary.
    while (j < count && icuOffset(j) < boundary)
      ++j;
    if (icuOffset(j) != boundary) {
      return std::unexpected(makeError(IcuError::backend_failure, kOperation,
                                       "ICU returned a boundary inside a character"));
    }
    const bool at_end = j == count;
    const char32_t before = cps[j - 1].cp;
    // The end of the text is an opportunity only for the text that hangs there.
    if (at_end && !isTerminator(before) && !isBreakingSpace(before))
      continue;
    const std::uint32_t offset = at_end ? text_end : cps[j].byte_offset;
    if (offset <= previous) {
      return std::unexpected(makeError(IcuError::backend_failure, kOperation,
                                       "ICU returned boundaries that do not increase"));
    }
    const bool hard = ubrk_getRuleStatus(iterator) >= UBRK_LINE_HARD;
    const asset::BreakKind kind = hard ? asset::BreakKind::mandatory : asset::BreakKind::optional;

    // The hanging text: the terminator (CR LF is one) and the breaking spaces before the break.
    std::size_t first = j;
    if (hard && isTerminator(cps[first - 1].cp)) {
      --first;
      if (cps[first].cp == kLineFeed && first > 0 && cps[first - 1].cp == kCarriageReturn)
        --first;
    }
    while (first > 0 && isBreakingSpace(cps[first - 1].cp))
      --first;
    std::uint32_t hang = first < count ? cps[first].byte_offset : text_end;
    if (hang < previous)
      hang = previous;
    out.push_back({offset, kind, hang});
    previous = offset;
  }
  return {};
}

} // namespace

auto backendVersion() noexcept -> std::string_view {
  static const std::string version = [] {
    UVersionInfo info;
    u_getVersion(info);
    char text[U_MAX_VERSION_STRING_LENGTH] = {};
    u_versionToString(info, text);
    return std::string(text);
  }();
  return version;
}

auto unicodeVersion() noexcept -> std::string_view {
  static const std::string version = [] {
    UVersionInfo info;
    u_getUnicodeVersion(info);
    char text[U_MAX_VERSION_STRING_LENGTH] = {};
    u_versionToString(info, text);
    return std::string(text);
  }();
  return version;
}

auto lineBreakOpportunities(std::string_view text, const LineBreakOptions &options,
                            const asset::ShapeLimits &limits,
                            std::vector<asset::BreakOpportunity> &out) -> terreate::Result<void> {
  out.clear();
  const char *strictness = strictnessKeyword(options.strictness);
  if (strictness == nullptr) {
    return std::unexpected(
        makeError(IcuError::invalid_option, kOperation, "the strictness is not an enumerator"));
  }
  if (options.utf8 != asset::Utf8Policy::error && options.utf8 != asset::Utf8Policy::replace_fffd) {
    return std::unexpected(textError(asset::TextShapeError::invalid_policy, kOperation,
                                     "the Utf8Policy is not an enumerator"));
  }
  if (auto checked = asset::validate(options.language, limits); !checked)
    return checked;
  auto locale = makeLocaleId(options.language, strictness);
  if (!locale)
    return std::unexpected(locale.error());

  // The loaded library must be at least the release of the headers (the symbols carry the major
  // version, so the major numbers agree; the minor release can differ).
  UVersionInfo loaded;
  u_getVersion(loaded);
  if (loaded[0] < U_ICU_VERSION_MAJOR_NUM ||
      (loaded[0] == U_ICU_VERSION_MAJOR_NUM && loaded[1] < U_ICU_VERSION_MINOR_NUM)) {
    try {
      return std::unexpected(makeError(IcuError::backend_version_mismatch, kOperation,
                                       std::string("the loaded ICU is ") +
                                           std::string(backendVersion()) + ", the headers are " +
                                           U_ICU_VERSION));
    } catch (const std::bad_alloc &) {
      return std::unexpected(Error{make_error_code(IcuError::backend_version_mismatch)});
    }
  }

  if (text.size() > kMaxIcuBytes) {
    return std::unexpected(
        textError(asset::TextShapeError::text_too_long, kOperation, "the text is above 2 GiB"));
  }
  std::vector<asset::DecodedCodepoint> cps;
  try {
    if (auto decoded = asset::decodeUtf8(text, options.utf8, cps, limits); !decoded)
      return decoded;
    if (cps.empty())
      return {};
    IcuText icu_text;
    if (auto prepared = prepareText(text, cps, icu_text); !prepared)
      return prepared;

    UErrorCode status = U_ZERO_ERROR;
    backend::Text utext(utext_openUTF8(nullptr, icu_text.bytes.data(),
                                       static_cast<std::int64_t>(icu_text.bytes.size()), &status));
    if (U_FAILURE(status) || !utext)
      return std::unexpected(backendError("utext_openUTF8", status));
    backend::BreakIterator iterator(ubrk_open(UBRK_LINE, locale->c_str(), nullptr, 0, &status));
    if (U_FAILURE(status) || !iterator)
      return std::unexpected(backendError("ubrk_open", status));
    status = U_ZERO_ERROR;
    ubrk_setUText(iterator.get(), utext.get(), &status);
    if (U_FAILURE(status))
      return std::unexpected(backendError("ubrk_setUText", status));

    if (auto filled = fillOpportunities(text, cps, icu_text, iterator.get(), out); !filled) {
      out.clear();
      return filled;
    }
  } catch (const std::bad_alloc &) {
    out.clear();
    return std::unexpected(Error{make_error_code(asset::TextShapeError::size_overflow)});
  }
  return {};
}

} // namespace terreate::adapter::asset_icu
