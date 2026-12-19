#ifndef TERREATE_ASSET_TEXT_BIDI_LAYOUT_HPP
#define TERREATE_ASSET_TEXT_BIDI_LAYOUT_HPP

// #560 part 2: line breaking and VISUAL reordering of shaped text that has bidi levels. CPU-only,
// deterministic, no hidden state, no third-party include, owning results. It is the bidi
// counterpart of layoutLines (text_layout.hpp), which is unchanged: layoutLines keeps a right to
// left run as ONE unbreakable unit and never reorders; layoutBidiLines breaks the text in LOGICAL
// order (also inside a right to left run), applies rules L1 and L2 of UAX #9 per line and returns
// the segments of every line in VISUAL order. Asset does not run the bidirectional algorithm: the
// levels (ShapedRun::bidi_level, from shapeBidiText) and the paragraph levels come from the caller
// (the ICU Adapter's resolveBidi). The rules are in docs/architecture/asset.md, "Bidirectional
// lines".

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// How rule L1 of UAX #9 treats a code point, by its ORIGINAL bidi class (Unicode 17.0).
enum class BidiResetClass : std::uint8_t {
  /// Any other character: it keeps its level.
  other = 0,
  /// White space (WS), an isolate formatting character (LRI, RLI, FSI, PDI), an embedding or
  /// override control (LRE, RLE, LRO, RLO, PDF) or a boundary neutral (BN): reset to the paragraph
  /// level when in a sequence of such characters that ends a line or precedes a separator. The
  /// explicit controls and BN are counted with white space, the "retaining BNs and explicit
  /// formatting characters" practice of UAX #9 section 5.2, because Asset keeps them in the text.
  whitespace,
  /// A segment separator (S: U+0009, U+000B, U+001F) or a paragraph separator (B: U+000A, U+000D,
  /// U+001C to U+001E, U+0085, U+2029): always reset to the paragraph level.
  separator,
};

/// The L1 class of a code point: the table of rule L1 as described at BidiResetClass, the classes
/// WS, S, B, BN, LRE, RLE, LRO, RLO, PDF, LRI, RLI, FSI and PDI of Unicode 17.0 (verified against
/// DerivedBidiClass.txt by the test asset.text_bidi_conformance). Any value that is not a Unicode
/// scalar value is `other`.
[[nodiscard]] auto bidiResetClass(char32_t codepoint) noexcept -> BidiResetClass;

/// A paragraph of the text (UAX #9 rule P1), as the bidi stage made it. The paragraphs of a text
/// partition it: the first starts at byte 0, each where the previous ended, the last ends at the
/// text size; none is empty. A line never spans two paragraphs: layoutBidiLines ends a line at
/// every paragraph end.
struct BidiParagraph {
  /// The first byte of the paragraph in the original text.
  std::uint32_t text_begin = 0;
  /// One past the last byte of the paragraph (the paragraph separator belongs to it).
  std::uint32_t text_end = 0;
  /// The paragraph embedding level: 0 (left to right) or 1 (right to left).
  std::uint8_t base_level = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const BidiParagraph &,
                                                 const BidiParagraph &) noexcept = default;
};

/// The alignment of a line inside the maximum width. REQUIRED; 0 is invalid. `left`, `center` and
/// `right` are physical, as TextAlignment; `start` and `end` are LOGICAL: `start` is the side
/// where the paragraph begins (left in a paragraph of level 0, right in a paragraph of level 1)
/// and `end` the other side. There is no hidden default: to align a right to left paragraph to
/// the right the caller chooses `start` or `right`.
enum class BidiAlignment : std::uint8_t {
  /// The ink of the line starts at the left edge.
  left = 1,
  /// The ink of the line is centred.
  center,
  /// The ink of the line ends at the right edge.
  right,
  /// The side the paragraph begins at: left for level 0, right for level 1.
  start,
  /// The side the paragraph ends at: right for level 0, left for level 1.
  end,
};

/// How layoutBidiLines breaks and aligns. Constructor-required: no member has a default. The same
/// as LayoutOptions, with BidiAlignment.
struct BidiLayoutOptions {
  /// The width of a line in pixels: a finite value above 0, or kNoWrap (infinity); NaN and values
  /// not above 0 are invalid_layout_options. A line FITS when its width without the hanging
  /// characters is at most this value (inclusive).
  float max_width_px;
  /// The alignment inside `max_width_px`.
  BidiAlignment alignment;
  /// The size glyphs are drawn at, in pixels per em; finite and above 0.
  float em_pixels;
  /// How the baselines are spaced.
  LineHeight line_height;
  /// What to do with an unbreakable unit (one cluster) wider than `max_width_px`.
  OverflowPolicy overflow;
  /// The most lines a layout may have, at least 1; more is limit_exceeded.
  std::uint32_t max_lines;

  /// Builds the options; nothing is checked until layoutBidiLines.
  constexpr BidiLayoutOptions(float width_px, BidiAlignment text_alignment, float size_em_pixels,
                              LineHeight height, OverflowPolicy overflow_policy,
                              std::uint32_t line_limit) noexcept
      : max_width_px(width_px), alignment(text_alignment), em_pixels(size_em_pixels),
        line_height(height), overflow(overflow_policy), max_lines(line_limit) {}
};

/// A maximal piece of one line that belongs to one run and has one level (after rule L1): the unit
/// of the visual order. Its glyphs are a contiguous range of the run's glyphs, drawn in glyph
/// order from left to right (inside a run the glyphs are already in visual order).
struct LineSegment {
  /// The index of the run in ShapeResult::runs.
  std::uint32_t run = 0;
  /// The glyphs of the segment, `[glyph_begin, glyph_end)` in ShapeResult::glyphs, inside the
  /// glyph range of the run; never empty. For a right to left run the glyphs of an EARLIER part
  /// of the text have HIGHER indices (clusters decrease along the run), so the first line of a
  /// broken rtl run holds the tail of the run's glyph range.
  std::uint32_t glyph_begin = 0;
  /// One past the last glyph of the segment.
  std::uint32_t glyph_end = 0;
  /// The embedding level of the segment after rule L1: the run's `bidi_level`, or the paragraph
  /// level for trailing white space (see layoutBidiLines).
  std::uint8_t level = 0;
  /// The left edge of the segment from the left edge of the line (`BidiLine::x_offset_px`), in
  /// pixels; the sum, in visual order, of the widths of the segments before it.
  float x_px = 0.0F;
  /// The advance of the segment in pixels, hanging glyphs included.
  float width_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const LineSegment &,
                                                 const LineSegment &) noexcept = default;
};

/// One line of a BidiTextLayout. Pixels, y DOWN; `x_offset_px` and `baseline_y_px` are relative to
/// the top left corner of the layout box.
struct BidiLine {
  /// The segments in VISUAL order, left to right (rule L2). Never empty. Together they hold every
  /// glyph of the line's text exactly once (hanging glyphs included).
  std::vector<LineSegment> segments{};
  /// The width of the line WITHOUT its hanging glyphs, in pixels (the sum, in logical order, of
  /// one binary64 pixel value per run piece, exactly what layoutLines would give for the same
  /// clusters: the value the fit test used).
  float width_px = 0.0F;
  /// The width of the hanging glyphs (trailing spaces, the line terminator), in pixels. They are
  /// the logical END of the line and take the paragraph level (rule L1), so they lie at the
  /// visual END side: right of the ink in a paragraph of level 0, LEFT of it in a paragraph of
  /// level 1. They do not count in `width_px` or in the alignment.
  float hang_width_px = 0.0F;
  /// The left edge of the line, hanging glyphs included, from the left edge of the layout box. The
  /// ink starts at `x_offset_px + hang_width_px` in a paragraph of level 1 and at `x_offset_px` in
  /// a paragraph of level 0; the ink is aligned as BidiAlignment says (the ink of an unwrapped,
  /// kNoWrap, or overflowing line starts at 0). So in a paragraph of level 1 `x_offset_px` is
  /// `-hang_width_px` when the ink starts at 0: the hanging glyphs hang outside the box.
  float x_offset_px = 0.0F;
  /// The baseline of the line from the TOP of the layout box, y down.
  float baseline_y_px = 0.0F;
  /// The distance from the baseline UP to the top of the line.
  float ascent_px = 0.0F;
  /// The distance from the baseline DOWN to the bottom of the line.
  float descent_px = 0.0F;
  /// The smallest `text_begin` of the clusters of the line (a byte offset of the original text).
  std::uint32_t text_begin = 0;
  /// The largest `text_end` of the clusters of the line.
  std::uint32_t text_end = 0;
  /// The level of the paragraph of the line (0 or 1).
  std::uint8_t paragraph_level = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const BidiLine &, const BidiLine &) noexcept = default;
};

/// The result of layoutBidiLines: owning, plain data.
struct BidiTextLayout {
  /// The size the layout was made for, copied from BidiLayoutOptions::em_pixels;
  /// placeBidiLayout draws at it.
  float em_pixels = 0.0F;
  /// The lines, top to bottom, in logical order of the text; empty for an empty ShapeResult.
  std::vector<BidiLine> lines{};
  /// The widest `width_px` of the lines (0 without lines).
  float width_px = 0.0F;
  /// The sum of the line heights, the last line's line gap included (0 without lines).
  float height_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend bool operator==(const BidiTextLayout &,
                                       const BidiTextLayout &) noexcept = default;
};

/// Breaks shaped text that has bidi levels into lines, applies rules L1 and L2 of UAX #9 to each
/// line and aligns it. `shaped` is the result of shapeBidiText (or of shapeText: a text with one
/// level per run works too), `text` the original UTF-8 text it was made from, `paragraphs` the
/// paragraphs with their levels (the ICU Adapter's BidiResult::paragraphs) and `breaks` the break
/// opportunities (simpleBreakOpportunities or the ICU Adapter's lineBreakOpportunities, with the
/// same meaning as for layoutLines).
///
/// THE RULES, exactly. Everything not listed is as layoutLines (text_layout.hpp), which has the
/// same greedy algorithm over the same exact binary64 arithmetic.
///  - Logical order. Lines are decided on the text in LOGICAL order: the runs in run order and,
///    inside a right to left run, the clusters in reverse glyph order (clusters decrease along
///    such a run). A cluster is never split. THE DIFFERENCE TO layoutLines: a right to left run is
///    NOT one unbreakable unit here. Optional breaks, emergency breaks and mandatory breaks are
///    valid between any two clusters, also inside a right to left run (a mandatory break there is
///    not invalid_break_opportunity); a break that matches no cluster boundary is ignored as in
///    layoutLines. Hanging (trailing spaces, the terminator) applies in right to left runs too.
///    A line that holds a logical part of a right to left run holds a contiguous range of its
///    glyph array: the FIRST line of a broken rtl run holds the glyph TAIL, the next line the
///    glyphs before it.
///  - Widths. The same as layoutLines on the logical sequence: one exact int64 advance sum per run
///    piece, converted once with `units * em / units_per_em`, the pieces added in logical order.
///    This is the width fitted against `max_width_px` and reported as `BidiLine::width_px`. The
///    visual segment positions are sums in VISUAL order, so a position can differ from the
///    logical sum in the last bit of a binary64 number.
///  - Paragraphs. Every paragraph end is a mandatory break (an opportunity of the list at that
///    offset is made mandatory; it keeps its hang_begin, limited to the paragraph). A cluster that
///    crosses a paragraph boundary fails with invalid_run.
///  - L1. In each line, the characters of a run of whitespace-like characters (BidiResetClass)
///    that ends the line, or precedes a separator, and every separator, get the PARAGRAPH level.
///    The layout does not see characters, so the class is taken from `text`: a cluster is
///    `separator` when all its code points are separators or whitespace and at least one is a
///    separator, `whitespace` when all are whitespace-like, `other` otherwise (a cluster that
///    also holds a mark or a letter keeps its level). A hanging cluster that is not `whitespace`
///    or `separator` fails with invalid_break_opportunity (hang_begin must name characters that
///    rule L1 resets; simpleBreakOpportunities and the ICU Adapter hang only such characters).
///  - Segments. The clusters of a line that follow each other, belong to one run and have one
///    level after L1 form a segment. A segment whose level has another parity than its run's
///    direction (L1 made it level 0 in a run of level 1, or the reverse) is one segment per
///    cluster, because the glyph order of its run is the wrong way for it.
///  - L2. The segments are reversed in sequences, from the highest level of the line down to the
///    lowest ODD level of it. The glyphs inside a segment are not touched: the shaper already
///    wrote them in the visual order of the run's direction.
///  - L3 (combining marks) and L4 (mirroring) are NOT done here. Mirroring is the SHAPER's job:
///    the HarfBuzz Adapter mirrors the code points of a right to left run (the parenthesis of a
///    run of level 1 gets the glyph of its mirror image); SimpleShaper refuses right to left runs.
///    A shaper that does not mirror shows the unmirrored glyphs.
///  - Alignment. The ink (the line without hanging glyphs) is aligned in `max_width_px`: left 0,
///    center `(max - width) / 2`, right `max - width`, `start` and `end` as the paragraph level
///    says (BidiAlignment); 0 for every alignment when the maximum is kNoWrap and for an ink
///    wider than the maximum. The hanging glyphs lie outside the aligned ink (see
///    BidiLine::hang_width_px, BidiLine::x_offset_px).
///  - Vertical, line height, OverflowPolicy, max_lines: as layoutLines. An overflow is one cluster
///    wider than the maximum.
///
/// Checks, in this order, reporting the first violation: the options (invalid_layout_options),
/// `limits.max_runs` and `limits.max_glyphs` (limit_exceeded), `text.size() <=
/// limits.max_text_bytes` (text_too_long), `utf8` an enumerator (invalid_policy), the paragraphs
/// (invalid_run: they must partition the text, levels 0 or 1), the break list as layoutLines
/// checks it (invalid_break_opportunity, limit_exceeded), the text (decodeUtf8: invalid_utf8,
/// limit_exceeded), the result as buildClusters and measureShaped check it (invalid_run,
/// invalid_shape_result, unknown_font, FontError::zero_units_per_em), then every run: its text
/// range is inside the text, its `bidi_level` is at most 125, has the parity of its direction
/// and is not below the base level of its paragraph (invalid_run). An empty ShapeResult gives a
/// layout without lines (the text and the paragraphs are still checked).
///
/// The runs of `shaped` are taken in run order as the LOGICAL order of the text: their text ranges
/// must ascend and touch (each starts where the previous ended; shapeBidiText makes them so).
///
/// Cost: linear in the glyphs, runs, breaks and code points, plus the reordering, which is
/// proportional to the segments of a line times its number of levels (at most 125). Threads: no
/// hidden state; the arguments are only read.
[[nodiscard]] auto layoutBidiLines(const ShapeResult &shaped, std::string_view text,
                                   Utf8Policy utf8, std::span<const BidiParagraph> paragraphs,
                                   std::span<const BreakOpportunity> breaks, const FontSet &set,
                                   const BidiLayoutOptions &options, const ShapeLimits &limits)
    -> terreate::Result<BidiTextLayout>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_BIDI_LAYOUT_HPP
