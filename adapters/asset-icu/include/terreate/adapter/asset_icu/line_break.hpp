#ifndef TERREATE_ADAPTER_ASSET_ICU_LINE_BREAK_HPP
#define TERREATE_ADAPTER_ASSET_ICU_LINE_BREAK_HPP

#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

/// The ICU Adapter (#561): UAX #14 line break opportunities, with kinsoku, for the
/// `asset::BreakOpportunity` list that `asset::layoutLines` takes
/// (docs/architecture/asset.md, "Line wrapping and alignment"). The output has exactly the shape of
/// `asset::simpleBreakOpportunities`, which stays the dependency-free path; this Adapter is the
/// full algorithm (the line break classes and rules LB1 to LB31 as ICU implements them, with ICU's
/// tailoring for the CSS `line-break` strictness and for a language). ICU is a private
/// implementation detail: no public header includes it, and a consumer of Asset alone needs no ICU.
///
/// The Adapter reads only the text it is given. It never opens a file, creates no thread, keeps no
/// state between calls, reads no environment variable and does not consult the process locale
/// (ICU's default locale is never used: the locale of a call is built from the options alone). Each
/// call opens its own ICU break iterator, so concurrent calls need no synchronization. The
/// component is named for ICU and not for line breaking because the bidirectional algorithm (UAX
/// #9, #560) is in it too, over the same backend: see bidi.hpp.
///
/// ICU is NOT sandboxed and has no time bound; the text is bounded by `asset::ShapeLimits`
/// (max_text_bytes, max_codepoints), which the caller chooses. See docs/architecture/asset_icu.md.
namespace terreate::adapter::asset_icu {

/// The failures of this Adapter. Values start at 1; new values are appended, never reordered. The
/// failures of the text itself are `asset::TextShapeError` values (named at
/// `lineBreakOpportunities`).
enum class IcuError : std::uint8_t {
  /// An option is not allowed: a `LineBreakStrictness` that is not an enumerator.
  invalid_option = 1,
  /// ICU reported that an allocation failed (a vector that cannot grow is
  /// `asset::TextShapeError::size_overflow`).
  out_of_memory,
  /// ICU reported a failure that has no more specific name (it could not open a break iterator,
  /// for example because its data is missing, or its output broke an invariant the Adapter relies
  /// on); the message names it.
  backend_failure,
  /// The ICU library loaded at run time is older than the release of the headers the Adapter was
  /// built with.
  backend_version_mismatch,
};

/// The category of IcuError codes (name "terreate.adapter.asset_icu").
[[nodiscard]] auto icu_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of an IcuError.
[[nodiscard]] auto make_error_code(IcuError error) noexcept -> std::error_code;

/// How strict the line start and line end prohibitions are: the three values of the CSS
/// `line-break` property (strict, normal, loose), selected through ICU's locale keyword
/// `lb=strict|normal|loose`. REQUIRED: there is no default, 0 is not an enumerator.
///
/// What they change, for Japanese and Chinese text (the evidence, character by character, is in
/// docs/architecture/asset_icu.md and in the test): `strict` does not break before a small kana
/// (for example U+3041, U+3063) nor before the prolonged sound mark U+30FC (the UAX #14 default:
/// those characters are class CJ, treated as NS), `normal` allows both, and `loose` also allows a
/// break before the iteration marks U+3005 and U+30FD, the katakana middle dot U+30FB, the wave
/// dash U+301C and the other characters CSS lists for it (hyphens U+2010, U+2013, the inseparable
/// punctuation `!` `?` `%` of the full width forms, units like U+2103). A break is never made
/// before a closing bracket, a full stop or a comma, nor after an opening bracket, in any of the
/// three.
enum class LineBreakStrictness : std::uint8_t {
  /// The most restrictive rules.
  strict = 1,
  /// The common rules.
  normal,
  /// The most permissive rules.
  loose,
};

/// The options of one `lineBreakOpportunities` call. Constructor-required: no member has a default.
struct LineBreakOptions {
  /// The language the text is tailored for: a BCP 47 tag (`ja`, `ja-JP`, `zh-Hant`, `ko`, `en`,
  /// `und`), validated with `asset::validate(const LanguageTag &, const ShapeLimits &)` and then by
  /// ICU (`asset::TextShapeError::invalid_language`). The empty tag, `und` and any language ICU has
  /// no tailoring for use ICU's root rules. Only the language, script and region subtags count:
  /// Unicode extensions (`-u-`), private use and the like in the tag are ignored (the strictness is
  /// the option below, never a `-u-lb-` extension) and ICU's default locale is never consulted.
  asset::LanguageTag language;
  /// The strictness of the line start and line end prohibitions.
  LineBreakStrictness strictness;
  /// What to do with ill-formed UTF-8 (the policy of `asset::decodeUtf8`): `error` fails, and
  /// `replace_fffd` breaks the text as if each ill-formed subsequence were one U+FFFD; offsets
  /// still index the ORIGINAL bytes.
  asset::Utf8Policy utf8;

  /// Builds the options; nothing is checked until `lineBreakOpportunities`.
  LineBreakOptions(asset::LanguageTag language_tag, LineBreakStrictness line_strictness,
                   asset::Utf8Policy utf8_policy) noexcept
      : language(std::move(language_tag)), strictness(line_strictness), utf8(utf8_policy) {}
};

/// The release of the ICU library loaded at run time (for example "78.3"). For logs and
/// diagnostics. The Unicode version the line break data was made for is `unicodeVersion()`.
[[nodiscard]] auto backendVersion() noexcept -> std::string_view;

/// The Unicode version of the ICU library loaded at run time (for example "17.0"): the version of
/// the UAX #14 data the opportunities follow.
[[nodiscard]] auto unicodeVersion() noexcept -> std::string_view;

/// Makes the line break opportunities of `text` for `asset::layoutLines`, as UAX #14 and ICU's
/// tailoring give them. `out` is cleared first and empty again on failure.
///
/// The output follows the contract of `asset::BreakOpportunity` and the convention of
/// `asset::simpleBreakOpportunities`: offsets are byte offsets into the ORIGINAL `text` (also where
/// ill-formed UTF-8 was replaced), sorted, strictly increasing, in `[1, text.size()]`. The break is
/// before the character that starts at the offset.
///  - `kind` is `mandatory` after a hard line break (LF, VT, FF, NEL, LS, PS, and CR or CR LF as
///    one terminator: ICU's rule status UBRK_LINE_HARD) and `optional` for every other break.
///  - `hang_begin` is the first byte of the hanging text before the offset, found by scanning back
///    from the break over the line terminator (a mandatory break only; CR LF is one) and then over
///    the breaking spaces SPACE U+0020, TAB U+0009 and ZERO WIDTH SPACE U+200B, the same characters
///    `simpleBreakOpportunities` hangs; it is never below the previous opportunity's offset. Other
///    space characters (U+00A0, U+3000, ...) do not hang. Where nothing hangs `hang_begin` equals
///    the offset (a break between ideographs, after a hyphen).
///  - Spaces or a terminator at the very end of the text give an opportunity at `text.size()` so
///    they hang, like `simpleBreakOpportunities`; the end of the text without them gives none (the
///    implicit break UAX #14's LB3 makes there is not an opportunity inside the text).
///  - Empty text gives an empty list.
///
/// The opportunities are those of ICU's line break iterator at `options.strictness` and
/// `options.language` and are NOT the same as `simpleBreakOpportunities`, which is a documented
/// small subset: the differences, and why, are in docs/architecture/asset_icu.md. In short, this
/// is the full UAX #14 (breaks before and after more characters, kinsoku, Hangul, numbers,
/// quotations, no break inside an emoji sequence or before a combining mark) where the simple
/// function breaks only at spaces, after a hyphen and between CJK characters.
///
/// Fails with `asset::TextShapeError::invalid_utf8` (policy error), `text_too_long` (above
/// `limits.max_text_bytes`, or 2 GiB, the most ICU indexes), `limit_exceeded` (more than
/// `limits.max_codepoints` code points), `invalid_policy` (a policy that is not an enumerator),
/// `invalid_language` and `size_overflow` (memory for the result), and with
/// `IcuError::invalid_option`, `IcuError::out_of_memory`, `IcuError::backend_failure` and
/// `IcuError::backend_version_mismatch`. The checks are made in this order: the options
/// (strictness, policy), the language, the version of the loaded ICU, the text.
///
/// Cost: ICU opens a break iterator for the locale on every call (its rule data is shared by ICU
/// and not copied) and the call is otherwise linear in the text. Threads: no hidden state; the
/// arguments are only read, so concurrent calls are allowed.
[[nodiscard]] auto lineBreakOpportunities(std::string_view text, const LineBreakOptions &options,
                                          const asset::ShapeLimits &limits,
                                          std::vector<asset::BreakOpportunity> &out)
    -> terreate::Result<void>;

} // namespace terreate::adapter::asset_icu

namespace std {
/// Lets IcuError convert to std::error_code.
template <> struct is_error_code_enum<terreate::adapter::asset_icu::IcuError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_ICU_LINE_BREAK_HPP
