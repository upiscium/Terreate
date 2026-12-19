#ifndef TERREATE_ASSET_TEXT_LAYOUT_HPP
#define TERREATE_ASSET_TEXT_LAYOUT_HPP

// #301 part 4: a MINIMAL, explicit line wrap and alignment helper over a ShapeResult. CPU-only,
// deterministic, no hidden state, no third-party include, owning results. It is NOT a text layout
// engine: no UAX #14 line breaking in Asset itself (the optional ICU Adapter,
// terreate/adapter/asset_icu/line_break.hpp, #561, makes the BreakOpportunity list with kinsoku),
// no hyphenation, no justification and no bidi reordering (see "Text layout" in
// docs/architecture/asset.md; text_bidi_layout.hpp is the bidi counterpart, #560 part 2). The UI
// layout of #299 may supersede it later.

#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// How binding a break opportunity is.
enum class BreakKind : std::uint8_t {
  /// A line MAY break here.
  optional = 1,
  /// A line MUST break here (a hard line break: the character before the offset ended a line).
  mandatory,
};

/// A place where a line may (or must) break, in UTF-8 byte offsets of the ORIGINAL text, the
/// same offsets as ShapedGlyph::cluster.
///
/// The break is BEFORE the character that starts at `text_offset`. A list of them is supplied by
/// the CALLER (simpleBreakOpportunities makes a small one; the ICU Adapter's lineBreakOpportunities
/// makes the full UAX #14 one, with kinsoku), sorted by `text_offset`, strictly increasing, every
/// offset at least 1 and at most the end of the text of the last run.
///
/// `hang_begin` names the HANGING characters of the line this break ends: the clusters whose text
/// lies inside `[hang_begin, text_offset)` do not count toward the width of that line (trailing
/// spaces and the line terminator) but stay in its glyph range. `hang_begin == text_offset` means
/// nothing hangs. Rule: `previous opportunity's text_offset <= hang_begin <= text_offset`, so the
/// hang ranges of different opportunities never overlap. There is NO default for it on purpose:
/// every opportunity states what hangs.
struct BreakOpportunity {
  /// The byte offset of the character the break is before.
  std::uint32_t text_offset;
  /// Whether the break is optional or mandatory; 0 is not an enumerator (invalid).
  BreakKind kind;
  /// The first byte of the hanging text before `text_offset` (see above).
  std::uint32_t hang_begin;
  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const BreakOpportunity &,
                                                 const BreakOpportunity &) noexcept = default;
};

/// Makes a SMALL, documented SUBSET of line break opportunities for a text. This is NOT UAX #14:
/// it needs no Unicode database and implements only the rules below. `out` is cleared first and
/// empty again on failure. Offsets index the ORIGINAL bytes, also where ill-formed UTF-8 was
/// replaced (the policy is the one of decodeUtf8: replace_fffd or error).
///
/// The rules, in terms of the character before the break (P) and after it (N), N at `offset`:
///  - Mandatory, after a line terminator: LF U+000A, VT U+000B, FF U+000C, CR U+000D (CR LF is
///    ONE terminator: no break between them), NEL U+0085, LS U+2028, PS U+2029. A terminator at
///    the very end of the text also gives a mandatory break at `text.size()`.
///  - Optional, after a run of SPACE U+0020, TAB U+0009 and ZERO WIDTH SPACE U+200B (the whole
///    run is the hanging text: `hang_begin` is its first byte) when N is none of those and not a
///    terminator (a space before a terminator hangs with the mandatory break instead). Spaces at
///    the very end of the text give an optional break at `text.size()` so they hang too.
///    Other space characters (U+00A0 no-break space, U+3000, ...) are NOT breaking spaces.
///  - Optional, after HYPHEN-MINUS U+002D only when P is preceded by an ASCII letter or digit
///    and N is an ASCII letter or digit ("well-known", "x-1"; not "-5", "a--b", "a- b").
///  - Optional, between two CJK characters. The CJK set is exactly: U+3040..U+30FF (Hiragana,
///    Katakana), U+3400..U+4DBF (Extension A), U+4E00..U+9FFF (Unified Ideographs),
///    U+F900..U+FAFF (Compatibility Ideographs) and U+20000..U+323AF (Extensions B to H). Hangul
///    is NOT included (Korean wraps at spaces). No break between a CJK character and any other
///    character, except after U+3001, U+3002, U+FF0C and U+FF0E when N is a CJK character.
///  - No other break exists: never inside a run of other characters. Kinsoku (the CJK
///    line-start and line-end prohibitions: small kana, the prolonged sound mark, brackets,
///    closing punctuation) is NOT implemented; neither is any other UAX #14 class.
/// At most one opportunity per offset; the result is sorted and valid for layoutLines.
///
/// Fails with invalid_utf8 (policy error), text_too_long, limit_exceeded (more than
/// `limits.max_codepoints` code points), invalid_policy, or size_overflow (memory).
[[nodiscard]] auto simpleBreakOpportunities(std::string_view text, Utf8Policy policy,
                                            const ShapeLimits &limits,
                                            std::vector<BreakOpportunity> &out)
    -> terreate::Result<void>;

/// The horizontal alignment of a line inside the maximum width. REQUIRED; 0 is invalid.
enum class TextAlignment : std::uint8_t {
  /// The line starts at the origin.
  left = 1,
  /// The line is centred in the maximum width.
  center,
  /// The line ends at the maximum width.
  right,
};

/// What layoutLines does when a line that cannot be broken is wider than the maximum width: a
/// single cluster (it is never split) or a right to left run (it is never split either).
/// REQUIRED; 0 is invalid.
enum class OverflowPolicy : std::uint8_t {
  /// The unit gets a line of its own and the line is wider than the maximum width.
  allow = 1,
  /// Fail with TextShapeError::layout_overflow.
  error,
};

/// How the distance between two baselines is chosen. REQUIRED; 0 is invalid.
enum class LineHeightMode : std::uint8_t {
  /// Each line is as high as its fonts say: the tallest ascent plus the deepest descent plus the
  /// largest line gap of the runs on that line (the measureShaped rule, per line).
  from_fonts = 1,
  /// Every line is `LineHeight::px` high.
  fixed_px,
};

/// The line height choice.
struct LineHeight {
  /// The mode.
  LineHeightMode mode;
  /// The height in pixels for LineHeightMode::fixed_px (finite, above 0); ignored for from_fonts.
  float px;
  /// Lines as high as their fonts.
  [[nodiscard]] static constexpr auto fromFonts() noexcept -> LineHeight {
    return {LineHeightMode::from_fonts, 0.0F};
  }
  /// Every line `height` pixels high.
  [[nodiscard]] static constexpr auto fixedPx(float height) noexcept -> LineHeight {
    return {LineHeightMode::fixed_px, height};
  }
};

/// The maximum width meaning "never wrap": lines end only at mandatory breaks, and every
/// alignment offset is 0.
inline constexpr float kNoWrap = std::numeric_limits<float>::infinity();

/// How layoutLines breaks and aligns. Constructor-required: no member has a default.
struct LayoutOptions {
  /// The width of a line in pixels: a finite value above 0, or kNoWrap (infinity). NaN and values
  /// not above 0 are invalid_layout_options. A line FITS when its width is at most this value
  /// (inclusive).
  float max_width_px;
  /// The alignment inside `max_width_px`.
  TextAlignment alignment;
  /// The size glyphs are drawn at, in pixels per em; finite and above 0. Font units are
  /// converted with the formula of measureShaped (binary64, run's own units_per_em).
  float em_pixels;
  /// How the baselines are spaced.
  LineHeight line_height;
  /// What to do with an unbreakable unit wider than `max_width_px`.
  OverflowPolicy overflow;
  /// The most lines a layout may have, at least 1; more is limit_exceeded.
  std::uint32_t max_lines;

  /// Builds the options; nothing is checked until layoutLines.
  constexpr LayoutOptions(float width_px, TextAlignment text_alignment, float size_em_pixels,
                          LineHeight height, OverflowPolicy overflow_policy,
                          std::uint32_t line_limit) noexcept
      : max_width_px(width_px), alignment(text_alignment), em_pixels(size_em_pixels),
        line_height(height), overflow(overflow_policy), max_lines(line_limit) {}
};

/// One line of a layout. Pixels, y DOWN; `x_offset_px` and `baseline_y_px` are relative to the
/// top left corner of the layout box.
struct TextLine {
  /// The glyphs of the line, `[glyph_begin, glyph_end)` in ShapeResult::glyphs; never empty.
  /// Lines are in text order and their glyph ranges are consecutive: they partition the glyphs.
  /// Hanging glyphs (trailing spaces, the line terminator) are INSIDE the range.
  std::uint32_t glyph_begin = 0;
  /// One past the last glyph of the line.
  std::uint32_t glyph_end = 0;
  /// The smallest `text_begin` of the clusters of the line (a byte offset of the original text).
  std::uint32_t text_begin = 0;
  /// The largest `text_end` of the clusters of the line.
  std::uint32_t text_end = 0;
  /// The width of the line WITHOUT its hanging glyphs, in pixels.
  float width_px = 0.0F;
  /// The shift of the line's start from the left edge of the layout box: left 0, center
  /// `(max_width - width) / 2`, right `max_width - width`; 0 for every alignment when the
  /// maximum width is kNoWrap and for a line wider than the maximum width.
  float x_offset_px = 0.0F;
  /// The baseline of the line from the TOP of the layout box, y down: the top of the line is
  /// `baseline_y_px - ascent_px`.
  float baseline_y_px = 0.0F;
  /// The distance from the baseline UP to the top of the line (TextMetrics::ascent of the line).
  float ascent_px = 0.0F;
  /// The distance from the baseline DOWN to the bottom of the line (TextMetrics::descent).
  float descent_px = 0.0F;
};

/// The result of layoutLines: owning, plain data.
struct TextLayout {
  /// The size the layout was made for, copied from LayoutOptions::em_pixels; placeLayout draws
  /// at it so the measure and the drawing cannot disagree.
  float em_pixels = 0.0F;
  /// The lines, top to bottom; empty for an empty ShapeResult.
  std::vector<TextLine> lines{};
  /// The widest `width_px` of the lines (0 without lines).
  float width_px = 0.0F;
  /// The sum of the line heights, the last line's line gap included (0 without lines).
  float height_px = 0.0F;
};

/// Breaks a shaped text into lines and aligns them.
///
/// THE RULES, exactly.
///  - Units. A cluster (buildClusters) is never split: all its glyphs stay on one line. The
///    width of a cluster is its summed `x_advance` in font units; a line's width is the binary64
///    sum, in run order, of one pixel value per RUN SEGMENT of the line, each the exact int64
///    advance sum of the segment converted ONCE with `units * em / units_per_em` (the formula of
///    measureShaped and placeShaped), so a line holding whole runs has the width measureShaped
///    gives. Every output is rounded once to float. Offsets do not count.
///  - Order. The runs are taken as they stand, in run order, the glyphs of a run in glyph order:
///    the logical order across runs is the run order. Nothing is reordered: a line with runs of
///    both directions is left as it is. A right to left run is ONE UNBREAKABLE UNIT: optional
///    breaks inside it, and emergency breaks, are not made; a mandatory break inside it is
///    invalid_break_opportunity. Trailing spaces and terminators of an rtl run do not hang (they
///    count toward the width). THIS IS DELIBERATE AND UNCHANGED: for mixed or right to left text
///    use layoutBidiLines (text_bidi_layout.hpp, #560 part 2), which breaks in logical order, also
///    inside right to left runs, and reorders each line (rules L1 and L2 of UAX #9).
///  - Candidates. A line may end after the last cluster or before a cluster where an
///    opportunity applies: opportunity offset == the `text_begin` of the cluster, or the
///    `text_begin` of the RUN for the first cluster of a run (the end of the text is
///    `text_end` of the last run). An opportunity that matches no such boundary (for example
///    one inside a ligature cluster, or in a gap between the text ranges of runs) is IGNORED, a
///    mandatory one too: keep a line terminator in a cluster of its own.
///  - Greedy. A line starts at a cluster and ends at the LAST candidate whose width fits (width
///    <= max_width_px, an exact binary64 comparison, so a line whose width equals the maximum
///    fits and one that is wider by a single float step does not), but not beyond the first
///    mandatory candidate, which ends the line if it fits. The width of a candidate is that of
///    the line WITHOUT the hanging clusters of its opportunity (trailing spaces and the line
///    terminator hang: they do not count, the line keeps them). The last line, ended by the end
///    of the text, hangs only if an opportunity is given at the end of the text.
///  - Emergency breaks. If no candidate fits, the line takes as many clusters as fit and breaks
///    between clusters (between two clusters of a left to right run), even where no opportunity
///    is given; the unsafe_to_break flag is not consulted. If not even one unit fits, the unit
///    (one cluster, or a whole right to left run) gets its own line, wider than the maximum
///    (OverflowPolicy::allow) or the call fails with layout_overflow (OverflowPolicy::error).
///  - Empty lines. Every line holds at least one glyph, so an empty line is a line terminator's
///    glyph alone. A shaper must therefore make a glyph for the terminator (a `.notdef` glyph
///    for U+000A is common: do not draw it, see MissingGlyphPolicy, or remove terminators
///    before shaping and break by other means). Text after the last mandatory break makes no
///    line when it has no glyph, so "a\n" is one line.
///  - Vertical. The top of the first line is 0; the top of the next line is the previous top plus
///    the previous line's height, `ascent + descent + line_gap` (from_fonts) or the fixed
///    height; the baseline is `top + ascent`, where ascent and descent are the tallest ascent and
///    deepest descent of the runs that have glyphs on the line (like measureShaped, per line,
///    `-descender` for the descent). Each is computed in binary64 and rounded once to float.
///  - Alignment. See TextLine::x_offset_px. The offset is computed from the width WITHOUT the
///    hanging glyphs.
///  - An empty ShapeResult makes a layout without lines (and `em_pixels` set).
///
/// Checks, in this order, reporting the first violation: the options (invalid_layout_options),
/// `limits.max_runs` and `limits.max_glyphs` (limit_exceeded), the break list
/// (invalid_break_opportunity; it may be empty and has at most `limits.max_text_bytes` entries:
/// limit_exceeded), then the result as buildClusters and measureShaped check it (invalid_run,
/// invalid_shape_result, unknown_font, FontError::zero_units_per_em). `unsafe_to_break` flags are
/// not consulted.
///
/// Cost: linear in the glyphs, runs and breaks, plus a logarithm for emergency breaks.
/// Threads: no hidden state; the arguments are only read.
[[nodiscard]] auto layoutLines(const ShapeResult &shaped, std::span<const BreakOpportunity> breaks,
                               const FontSet &set, const LayoutOptions &options,
                               const ShapeLimits &limits) -> terreate::Result<TextLayout>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_LAYOUT_HPP
