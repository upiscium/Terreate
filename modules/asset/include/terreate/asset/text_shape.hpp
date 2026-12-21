#ifndef TERREATE_ASSET_TEXT_SHAPE_HPP
#define TERREATE_ASSET_TEXT_SHAPE_HPP

// The text shaping CONTRACT of #301 (part 1): the data a shaper consumes and produces, the UTF-8
// helpers, the cluster and measurement helpers, and the validation of all of it. CPU-only,
// deterministic, no hidden state, no third-party include and no shaper. Itemization, the shaper
// view and the simple shaper are part 2 (text_itemize.hpp, text_shaper.hpp); the glue to glyph
// placement, wrapping and the HarfBuzz adapter are later parts (docs/architecture/asset.md, "Text
// shaping contract (#301)").

#include <array>
#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The failures of the text shaping contract. Values start at 1; new values are appended, never
/// reordered. FontError is not extended: it keeps its own values.
enum class TextShapeError : std::uint8_t {
  /// The text is not well-formed UTF-8 and the policy is Utf8Policy::error.
  invalid_utf8 = 1,
  /// The text is longer than ShapeLimits::max_text_bytes.
  text_too_long,
  /// A count is above its ShapeLimits value (code points, runs, glyphs or features).
  limit_exceeded,
  /// A ShapedRun breaks a documented rule (ranges, contiguity, overlap, units, bidi level), or a
  /// bidi
  /// level list or paragraph list does not fit (text_bidi.hpp, text_bidi_layout.hpp).
  invalid_run,
  /// A FontId is not in the FontSet.
  unknown_font,
  /// A Direction is not Direction::ltr or Direction::rtl (vertical text is not supported).
  unsupported_direction,
  /// A ScriptTag is not four ASCII letters in the ISO 15924 form (for example `Latn`).
  unsupported_script,
  /// A LanguageTag breaks the syntax or is longer than ShapeLimits::max_language_bytes.
  invalid_language,
  /// A ShapeFeature has an invalid tag or an invalid range.
  invalid_feature,
  /// A ShaperView (text_shaper.hpp) was used without a bound callable.
  shaper_not_bound,
  /// A glyph, a cluster value, an advance or a flag of a ShapeResult breaks a documented rule, or
  /// a glyph belongs to no run.
  invalid_shape_result,
  /// A Utf8Policy or MissingCoverage is not an enumerator (a zero-initialized policy is one).
  invalid_policy,
  /// A computed value does not fit its type or is not finite, or memory for a result could not
  /// be allocated (functions that allocate return this instead of throwing std::bad_alloc).
  size_overflow,
  /// A GlyphSourceView (text_shaper.hpp) was used without a bound object.
  glyph_source_not_bound,
  /// A LayoutOptions (text_layout.hpp) value is not valid: a width that is NaN or not above 0,
  /// a size, a line height or a line count out of range, or a policy that is not an enumerator.
  invalid_layout_options,
  /// A BreakOpportunity (text_layout.hpp) breaks a rule: not sorted, an offset out of range, a
  /// kind that is not an enumerator, a bad hang range, or a mandatory break inside a right to
  /// left run (which layoutLines cannot split).
  invalid_break_opportunity,
  /// A line is wider than the maximum width and cannot be broken (a single cluster or a right
  /// to left run), and OverflowPolicy::error was chosen.
  layout_overflow,
  /// A TextLayout (text_layout.hpp) does not fit the ShapeResult or holds a value that is not
  /// finite (placeLayout).
  invalid_text_layout,
  /// A caret offset (text_caret.hpp) is not a cluster boundary of the shape result or is above
  /// the end of the text.
  invalid_caret_offset,
  /// A selection range (text_caret.hpp) has `begin` above `end`.
  invalid_selection_range,
};

/// The category of TextShapeError codes (name "terreate.asset.text_shape").
[[nodiscard]] auto text_shape_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a TextShapeError.
[[nodiscard]] auto make_error_code(TextShapeError error) noexcept -> std::error_code;

/// The direction of a run. 0 is never valid, so a zero-initialized value is rejected instead of
/// silently meaning left to right. Vertical directions are not supported (unsupported_direction).
enum class Direction : std::uint8_t {
  /// Left to right: the visual order of the glyphs of a run is the logical order.
  ltr = 1,
  /// Right to left: the visual order (left to right on the screen) of the glyphs of a run is the
  /// reverse of the logical order.
  rtl,
};

/// What to do with ill-formed UTF-8. REQUIRED: there is no default, 0 is not an enumerator.
enum class Utf8Policy : std::uint8_t {
  /// Fail with TextShapeError::invalid_utf8 at the first ill-formed subsequence.
  error = 1,
  /// Replace every maximal ill-formed subsequence by one U+FFFD (see decodeUtf8).
  replace_fffd,
};

/// What a shaper does with a code point that no face of the fallback chain covers. REQUIRED: there
/// is no default, 0 is not an enumerator.
enum class MissingCoverage : std::uint8_t {
  /// Emit the `.notdef` glyph (glyph 0) of the requested face, flagged ShapedGlyphFlags::notdef.
  notdef = 1,
  /// Fail (FontError::no_font_covers_codepoint, as produced by the fallback selector).
  error,
};

/// The explicit bounds of the shaping contract, so hostile input cannot ask for unbounded work.
/// There are no default member values: a value-initialized ShapeLimits is all zero and permits
/// nothing. defaultShapeLimits() returns the conservative numbers, and no function of this header
/// ever picks limits by itself.
struct ShapeLimits {
  /// The longest text in bytes.
  std::uint32_t max_text_bytes = 0;
  /// The most code points one text may decode to.
  std::uint32_t max_codepoints = 0;
  /// The most runs one ShapeResult may hold.
  std::uint32_t max_runs = 0;
  /// The most glyphs one ShapeResult may hold.
  std::uint32_t max_glyphs = 0;
  /// The most features one request may hold.
  std::uint32_t max_features = 0;
  /// The longest LanguageTag in bytes.
  std::uint32_t max_language_bytes = 0;
};

/// The conservative limits: 65536 text bytes, 65536 code points, 1024 runs, 262144 glyphs, 32
/// features, 35 language bytes (the length BCP 47 recommends tags to fit in).
[[nodiscard]] auto defaultShapeLimits() noexcept -> ShapeLimits;

/// An ISO 15924 script code: four ASCII letters, the first upper case and the others lower case
/// (`Latn`, `Arab`), packed big-endian in 32 bits (`'L' << 24 | 'a' << 16 | 't' << 8 | 'n'`, the
/// packing of OpenType and HarfBuzz tags). 0 means "no script" and is invalid. The code is only
/// checked for its form, not against the registry. Make one with makeScriptTag.
struct ScriptTag {
  /// The packed code; 0 is invalid.
  std::uint32_t value = 0;

  /// Whether the four bytes are ASCII letters in the canonical case (first upper, rest lower).
  [[nodiscard]] auto valid() const noexcept -> bool;
  /// The four characters, first character first (not checked for validity).
  [[nodiscard]] auto chars() const noexcept -> std::array<char, 4>;

  /// Tags are equal when their values are equal.
  [[nodiscard]] friend constexpr bool operator==(const ScriptTag &,
                                                 const ScriptTag &) noexcept = default;
  /// Tags are ordered by value.
  [[nodiscard]] friend constexpr auto operator<=>(const ScriptTag &,
                                                  const ScriptTag &) noexcept = default;
};

/// `Latn`, the Latin script.
inline constexpr ScriptTag kScriptLatn{0x4C61746EU};
/// `Zyyy`, the common script: characters used with several scripts (digits, punctuation, spaces).
inline constexpr ScriptTag kScriptZyyy{0x5A797979U};
/// `Zinh`, the inherited script: combining marks that take the script of their base.
inline constexpr ScriptTag kScriptZinh{0x5A696E68U};

/// Makes a ScriptTag from exactly four ASCII letters in the canonical case; otherwise
/// TextShapeError::unsupported_script. The case is not normalized: "latn" is refused.
[[nodiscard]] auto makeScriptTag(std::string_view text) -> terreate::Result<ScriptTag>;

/// A language tag (a BCP 47 style string such as `en`, `ar-EG` or `zh-Hant-TW`) as owning
/// data. The empty tag means "language not specified". A non-empty tag is made only by
/// makeLanguageTag, which checks the syntax below; the case is kept as given (BCP 47 is case
/// insensitive, the library does not normalize it). The tag is not looked up in any registry.
///
/// Syntax: subtags of ASCII letters and digits separated by single hyphens; the first subtag is
/// 2 to 8 letters; every other subtag is 1 to 8 letters or digits; no leading, trailing or
/// doubled hyphen; at most ShapeLimits::max_language_bytes bytes.
class LanguageTag {
public:
  /// The unspecified language (an empty tag).
  LanguageTag() = default;

  /// The tag text; empty for an unspecified language.
  [[nodiscard]] auto view() const noexcept -> std::string_view { return text_; }
  /// Whether the tag is empty.
  [[nodiscard]] auto empty() const noexcept -> bool { return text_.empty(); }

  /// Tags are equal when their text is equal (case sensitive).
  [[nodiscard]] friend bool operator==(const LanguageTag &, const LanguageTag &) noexcept = default;

private:
  friend auto makeLanguageTag(std::string_view text, const ShapeLimits &limits)
      -> terreate::Result<LanguageTag>;

  std::string text_{};
};

/// Makes a LanguageTag: an empty `text` gives the unspecified language; anything else must
/// follow the syntax of LanguageTag and be at most `limits.max_language_bytes` long, otherwise
/// TextShapeError::invalid_language.
[[nodiscard]] auto makeLanguageTag(std::string_view text, const ShapeLimits &limits)
    -> terreate::Result<LanguageTag>;

/// Checks a LanguageTag again (a tag may have been made with other limits): syntax and
/// `limits.max_language_bytes` (TextShapeError::invalid_language).
[[nodiscard]] auto validate(const LanguageTag &tag, const ShapeLimits &limits)
    -> terreate::Result<void>;

/// An OpenType feature setting applied to a range of the text (for example `liga` off).
///
/// `tag` is four printable ASCII characters (0x20 to 0x7E) of which the first is not a space and
/// spaces occur only at the end (the OpenType rule; `"kern"`, `"ss01"`, `"cv1 "`). `value` is the
/// feature value (0 off, 1 on, larger for alternates). `start` and `end` are UTF-8 byte offsets
/// into the request text and select the half-open range `[start, end)`; a feature for the whole
/// text uses `start == 0` and `end == text.size()`. There is no "to the end" sentinel.
/// The range is not checked against UTF-8 character boundaries (the text is not decoded).
struct ShapeFeature {
  /// The feature tag.
  std::array<char, 4> tag{};
  /// The feature value.
  std::uint32_t value = 0;
  /// The first byte of the range.
  std::uint32_t start = 0;
  /// One past the last byte of the range; not below `start`, at most the text size.
  std::uint32_t end = 0;

  /// Features are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const ShapeFeature &,
                                                 const ShapeFeature &) noexcept = default;
};

/// What to shape: one piece of text with ONE font request, direction, script and language. Every
/// policy is a constructor argument, so none can be forgotten (there is no default constructor).
///
/// `text` and the span `features` are BORROWED for the duration of the call that receives the
/// request; nothing derived from a request (ShapeResult) points into them. The text is UTF-8;
/// ill-formed UTF-8 is handled by `utf8`.
struct ShapeRequest {
  /// Builds a request; nothing is checked until validate().
  ShapeRequest(std::string_view text_view, FontId font_id, Direction text_direction,
               ScriptTag text_script, LanguageTag text_language,
               std::span<const ShapeFeature> feature_list, Utf8Policy utf8_policy,
               MissingCoverage missing_policy)
      : text(text_view), font(font_id), direction(text_direction), script(text_script),
        language(std::move(text_language)), features(feature_list), utf8(utf8_policy),
        missing(missing_policy) {}

  /// The UTF-8 text (borrowed).
  std::string_view text;
  /// The requested face; code points it does not cover fall back along FontSet::fallback_chain.
  FontId font;
  /// The direction of the whole text; one request is one direction.
  Direction direction;
  /// The script of the whole text.
  ScriptTag script;
  /// The language of the whole text; may be unspecified.
  LanguageTag language;
  /// The feature settings (borrowed).
  std::span<const ShapeFeature> features;
  /// What to do with ill-formed UTF-8.
  Utf8Policy utf8;
  /// What to do with a code point no face covers.
  MissingCoverage missing;
};

/// Checks a request in this order, reporting the first violation (never repairing): the font is
/// not 0 and is in `set` (unknown_font); direction (unsupported_direction); script
/// (unsupported_script); `utf8` and `missing` are enumerators (invalid_policy); the language
/// (invalid_language); `text.size() <= limits.max_text_bytes` (text_too_long); `features.size()
/// <= limits.max_features` (limit_exceeded); every feature has a valid tag and a range
/// `start <= end <= text.size()` (invalid_feature). The text is NOT decoded: ill-formed UTF-8 is
/// found by decodeUtf8 (which the shaper calls) and `limits.max_codepoints` is checked there.
[[nodiscard]] auto validate(const ShapeRequest &request, const FontSet &set,
                            const ShapeLimits &limits) -> terreate::Result<void>;

/// Per-glyph flags of a shaper (a bit set; combine with `|`, test with hasFlag).
enum class ShapedGlyphFlags : std::uint8_t {
  /// No flag.
  none = 0,
  /// Breaking the line (or reshaping) at the start of this glyph's cluster could change the
  /// shaping of its neighbours (HarfBuzz `UNSAFE_TO_BREAK`).
  unsafe_to_break = 1,
  /// The glyph is the `.notdef` glyph standing in for a code point no face covers.
  notdef = 2,
};

/// The union of two flag sets.
[[nodiscard]] constexpr auto operator|(ShapedGlyphFlags left, ShapedGlyphFlags right) noexcept
    -> ShapedGlyphFlags {
  return std::bit_cast<ShapedGlyphFlags>(static_cast<std::uint8_t>(
      static_cast<std::uint8_t>(left) | static_cast<std::uint8_t>(right)));
}

/// The intersection of two flag sets.
[[nodiscard]] constexpr auto operator&(ShapedGlyphFlags left, ShapedGlyphFlags right) noexcept
    -> ShapedGlyphFlags {
  return std::bit_cast<ShapedGlyphFlags>(static_cast<std::uint8_t>(
      static_cast<std::uint8_t>(left) & static_cast<std::uint8_t>(right)));
}

/// Whether `flags` contains every bit of `flag`.
[[nodiscard]] constexpr auto hasFlag(ShapedGlyphFlags flags, ShapedGlyphFlags flag) noexcept
    -> bool {
  return (static_cast<std::uint8_t>(flags) & static_cast<std::uint8_t>(flag)) ==
         static_cast<std::uint8_t>(flag);
}

/// One positioned glyph. All lengths are FONT UNITS of the run's face (ShapedRun::units), with
/// y pointing DOWN and the pen on the baseline, the convention of GlyphMetrics.
///
/// Drawing: place the glyph's origin at `pen + (x_offset, y_offset)`, draw it, then advance the
/// pen by `(x_advance, y_advance)`. The offsets move only the drawing, never the pen.
struct ShapedGlyph {
  /// The face and the glyph inside it; `glyph.font` equals the font of the run.
  GlyphKey glyph{};
  /// The pen advance along x after drawing; not negative (horizontal text).
  std::int32_t x_advance = 0;
  /// The pen advance along y; 0 (horizontal text only).
  std::int32_t y_advance = 0;
  /// The drawing offset along x (any sign).
  std::int32_t x_offset = 0;
  /// The drawing offset along y, y down (any sign).
  std::int32_t y_offset = 0;
  /// The UTF-8 byte offset, into the ORIGINAL text of the request, of the first byte of the
  /// cluster the glyph belongs to (see ShapeResult).
  std::uint32_t cluster = 0;
  /// Flags of the shaper.
  ShapedGlyphFlags flags = ShapedGlyphFlags::none;

  /// Glyphs are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const ShapedGlyph &,
                                                 const ShapedGlyph &) noexcept = default;
};

/// A maximal piece of text shaped with one face, direction and script.
struct ShapedRun {
  /// The face of every glyph of the run.
  FontId font{};
  /// The font units of the face; equal to FontFace::units of `font` in a valid result.
  FontUnits units{};
  /// The direction the run was shaped in.
  Direction direction = Direction::ltr;
  /// The script the run was shaped in.
  ScriptTag script{};
  /// The Unicode bidirectional embedding level of the run (UAX #9). `shapeText` writes 0 for ltr
  /// and 1 for rtl (one request is one direction); `shapeBidiText` (text_bidi.hpp, #560 part 1)
  /// writes the real level of the level run a piece was shaped for, which comes from a bidi stage
  /// (the ICU Adapter) and is only carried and checked by Asset. A valid result has a level of at
  /// most 125 whose parity matches `direction` (even ltr, odd rtl).
  std::uint8_t bidi_level = 0;
  /// The first byte of the run's text range in the original text.
  std::uint32_t text_begin = 0;
  /// One past the last byte of the run's text range; above `text_begin` (a run is not empty).
  std::uint32_t text_end = 0;
  /// The first glyph of the run in ShapeResult::glyphs.
  std::uint32_t glyph_begin = 0;
  /// One past the last glyph of the run; above `glyph_begin` (a run has at least one glyph).
  std::uint32_t glyph_end = 0;

  /// Runs are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const ShapedRun &,
                                                 const ShapedRun &) noexcept = default;
};

/// The result of shaping, as owning, copyable plain data that refers to nothing outside itself
/// (it does not hold the text; byte offsets refer to the text of the request).
///
/// Rules (validate() checks them, nothing repairs them):
/// - Runs partition `glyphs`: the first run starts at glyph 0, each run starts where the previous
///   one ended and the last ends at `glyphs.size()`. Run order is the order the producer chose;
///   this contract never reorders runs: a cross-direction VISUAL reordering of runs is the job of
///   a bidi stage (layoutBidiLines in text_bidi_layout.hpp, #560 part 2, orders the segments of a
///   line visually). Text ranges of runs do not overlap but need not be sorted or cover the whole
///   text.
/// - Within a run the glyphs are in VISUAL order, left to right on the screen, whatever the
///   direction: drawing walks the glyphs in index order. For an ltr run the logical (reading)
///   order is the glyph order and `cluster` values never decrease along the run; for an rtl run
///   the visual order is the reverse of the logical order and `cluster` values never increase
///   along the run.
/// - A cluster is a maximal group of consecutive glyphs of a run with the same `cluster` value.
///   A cluster value is the byte offset of the first byte of the text the cluster stands for, and
///   the cluster's text ends where the next cluster in LOGICAL order starts (or at `text_end`
///   of the run). The logically first cluster starts at `text_begin` (the first glyph of an ltr
///   run, the last glyph of an rtl run), so the clusters of a run cover its text range. A ligature
///   ("fi" as one glyph) is one cluster of two characters; one character that makes two glyphs
///   (a base and a mark) is one cluster with two glyphs. Cluster values are byte offsets on
///   UTF-8 character boundaries of the original text (validate() cannot check that: it does not
///   see the text).
/// - Advances are non-negative along x and 0 along y: only horizontal text exists in this
///   version.
struct ShapeResult {
  /// All glyphs, run after run.
  std::vector<ShapedGlyph> glyphs{};
  /// The runs.
  std::vector<ShapedRun> runs{};

  /// Results are equal when glyphs and runs are equal.
  [[nodiscard]] friend bool operator==(const ShapeResult &, const ShapeResult &) noexcept = default;
};

/// Checks a ShapeResult (without a text length), in this order, reporting the first violation
/// with the index of the offending run or glyph in the message (never repairing):
/// `runs.size() <= limits.max_runs` and `glyphs.size() <= limits.max_glyphs` (limit_exceeded);
/// per run, in order: direction (unsupported_direction), script (unsupported_script), glyph range
/// non-empty and inside `glyphs`, text range non-empty, bidi level, glyph range contiguous with
/// the previous run (invalid_run);
/// every glyph in some run (invalid_shape_result); text ranges of runs not overlapping
/// (invalid_run); then per run: the font is in `set` (unknown_font), `units` equal the face's
/// (invalid_run; FontError::zero_units_per_em when 0), and per glyph: its font is in `set`
/// (unknown_font), equals the run's font,
/// `glyph < glyph_count` of the face, advances and flags, and the cluster rules (see ShapeResult)
/// (invalid_shape_result).
[[nodiscard]] auto validate(const ShapeResult &result, const FontSet &set,
                            const ShapeLimits &limits) -> terreate::Result<void>;

/// As validate(const ShapeResult &, const FontSet &, const ShapeLimits &), and also: `text_size`
/// (the byte length of the text the result was made from) is at most `limits.max_text_bytes`
/// (text_too_long) and no run's text range ends above it (invalid_run).
[[nodiscard]] auto validate(const ShapeResult &result, std::size_t text_size, const FontSet &set,
                            const ShapeLimits &limits) -> terreate::Result<void>;

/// One code point of a decoded text, with the bytes of the ORIGINAL text it came from.
struct DecodedCodepoint {
  /// The Unicode scalar value (U+FFFD for a replaced ill-formed subsequence).
  char32_t cp = 0;
  /// The offset in the original bytes of the first byte it came from.
  std::uint32_t byte_offset = 0;
  /// How many original bytes it came from: 1 to 4 for a well-formed character, 1 to 3 for a
  /// replaced ill-formed subsequence.
  std::uint8_t byte_length = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const DecodedCodepoint &,
                                                 const DecodedCodepoint &) noexcept = default;
};

/// Decodes UTF-8 into `out` (cleared first; empty again on failure).
///
/// Decoding is strict: the well-formed byte sequences are exactly those of the Unicode Standard
/// (Table 3-7); overlong forms, the surrogates U+D800 to U+DFFF, values above U+10FFFF,
/// truncated sequences and stray continuation bytes are ill-formed. With Utf8Policy::error the
/// first one fails with TextShapeError::invalid_utf8 (the message names the byte offset). With
/// Utf8Policy::replace_fffd every MAXIMAL SUBPART of an ill-formed subsequence is replaced by one
/// U+FFFD: the Unicode Standard's recommended practice (section 3.9, "U+FFFD Substitution of
/// Maximal Subparts", the practice of the WHATWG Encoding Standard too). In words: at an
/// ill-formed position, the longest prefix of what could have been a well-formed sequence
/// (a lead byte and the continuation bytes allowed after it) is one replacement; a byte that
/// cannot start any sequence (a stray continuation byte, C0, C1, F5 to FF) is one replacement by
/// itself. So `E2 82` (a truncated euro sign) is one U+FFFD, `E2 41` is one U+FFFD and `A`, and
/// `ED A0 80` (an encoded surrogate) is three U+FFFD. `byte_offset` and `byte_length` always
/// index the original bytes.
///
/// Fails with text_too_long when `text.size() > limits.max_text_bytes`, limit_exceeded when it
/// would produce more than `limits.max_codepoints` code points, and invalid_policy for a
/// `policy` that is not an enumerator.
[[nodiscard]] auto decodeUtf8(std::string_view text, Utf8Policy policy,
                              std::vector<DecodedCodepoint> &out, const ShapeLimits &limits)
    -> terreate::Result<void>;

/// Appends the UTF-8 encoding of `codepoint` to `out`. Fails with TextShapeError::invalid_utf8
/// (and appends nothing) for a surrogate or a value above U+10FFFF.
[[nodiscard]] auto encodeUtf8(char32_t codepoint, std::string &out) -> terreate::Result<void>;

/// A cluster of a ShapeResult: consecutive glyphs of one run with the same cluster value, and
/// the text they stand for.
struct ShapedCluster {
  /// The index of the run in ShapeResult::runs.
  std::uint32_t run = 0;
  /// The first byte of the cluster's text.
  std::uint32_t text_begin = 0;
  /// One past the last byte of the cluster's text.
  std::uint32_t text_end = 0;
  /// The first glyph of the cluster in ShapeResult::glyphs.
  std::uint32_t glyph_begin = 0;
  /// One past the last glyph of the cluster.
  std::uint32_t glyph_end = 0;
  /// The sum of `x_advance` of the cluster's glyphs, in font units of the run.
  std::int64_t advance_x = 0;

  /// Clusters are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const ShapedCluster &,
                                                 const ShapedCluster &) noexcept = default;
};

/// Groups the glyphs of every run into clusters, run after run, each run's clusters in glyph
/// (visual) order. The text ranges are derived from the cluster values (see ShapeResult): in an
/// ltr run a cluster's text ends where the next cluster begins and the last one ends at the run's
/// `text_end`; in an rtl run the cluster ranges descend along the run, a cluster's text ends where
/// the previous (visually left) cluster begins and the first one ends at `text_end`. The clusters
/// of one run therefore cover `[text_begin, text_end)` exactly once, without overlap, and
/// `text_begin` is monotone along the run (non-decreasing for ltr, non-increasing for rtl). The
/// glyph ranges of all clusters partition `glyphs`.
///
/// Only the structure is checked, not the fonts: run ranges (invalid_run) and the cluster rules
/// of ShapeResult (invalid_shape_result). No limit is applied.
[[nodiscard]] auto buildClusters(const ShapeResult &result)
    -> terreate::Result<std::vector<ShapedCluster>>;

/// The size of shaped text in pixels. y points DOWN and the origin is the pen on the baseline.
struct TextMetrics {
  /// The sum of the glyph advances (x_advance only; offsets do not count).
  float width = 0.0F;
  /// The distance from the baseline UP to the top of the line: the top edge of the line is at
  /// `y = -ascent` in y-down coordinates. Positive for the usual ascender.
  float ascent = 0.0F;
  /// The distance from the baseline DOWN to the bottom of the line: the bottom edge is at
  /// `y = +descent`. Positive for the usual (negative) descender of FontMetrics, so
  /// `descent = -descender` converted to pixels.
  float descent = 0.0F;
  /// The distance between two baselines of consecutive lines: `ascent + descent + line_gap`.
  float line_height = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const TextMetrics &,
                                                 const TextMetrics &) noexcept = default;
};

/// Measures a shaped result at `scale`.
///
/// Per run, in font units of the run: the advance is the sum of `x_advance` in std::int64_t; the
/// ascent is `FontMetrics::ascender`, the descent `-FontMetrics::descender` and the line gap
/// `FontMetrics::line_gap` of the run's face (FontMetrics is y up, TextMetrics is as described at
/// TextMetrics). Each is converted with the formula of fontUnitsToPixels,
/// `units * scale.em_pixels / units_per_em` in IEEE binary64 (one multiplication, one division,
/// no fused multiply-add), but kept in binary64: the width is the binary64 sum over the runs in
/// run order of those run widths; ascent, descent and line gap are the maxima over the runs of
/// the per-run values (a line takes its tallest ascent and deepest descent, the largest gap);
/// `line_height` is `max ascent + max descent + max gap` in binary64. Every output is rounded
/// ONCE to float; one that does not fit float is size_overflow. A result without runs measures
/// all zeros. Nothing is clamped: the descent of a face with a positive descender is negative.
///
/// For a single run whose advance sum fits std::int32_t the width equals
/// `fontUnitsToPixels(sum, units, scale)` exactly.
///
/// Fails with FontError::invalid_scale for a bad scale, FontError::zero_units_per_em, unknown_font
/// for a run's face missing from `set`, unsupported_direction, unsupported_script and invalid_run
/// for runs (and units) that break the run rules of validate() (not the glyph rules),
/// and invalid_shape_result for a glyph outside every run. Glyph ids and cluster
/// values are NOT checked (use validate()).
[[nodiscard]] auto measureShaped(const ShapeResult &result, const FontSet &set,
                                 const FontScale &scale) -> terreate::Result<TextMetrics>;

} // namespace terreate::asset

namespace std {
/// Lets TextShapeError convert to std::error_code.
template <> struct is_error_code_enum<terreate::asset::TextShapeError> : true_type {};
} // namespace std

#endif // TERREATE_ASSET_TEXT_SHAPE_HPP
