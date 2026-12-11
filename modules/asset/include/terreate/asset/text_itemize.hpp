#ifndef TERREATE_ASSET_TEXT_ITEMIZE_HPP
#define TERREATE_ASSET_TEXT_ITEMIZE_HPP

// Font itemization of #301 (part 2): splitting decoded text into runs that are each shaped with ONE
// face, using a caller-supplied fallback selector. CPU-only, deterministic, no hidden state and no
// third-party include. The rule and its limits are in docs/architecture/asset.md, "Text shaping
// contract (#301)".

#include <cstdint>
#include <span>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// A maximal piece of text shaped with one face: the output of itemizeFonts and the input of a
/// shaper. The byte offsets index the ORIGINAL UTF-8 text (also when ill-formed bytes were replaced
/// by U+FFFD); the code point indices index the vector decodeUtf8 produced.
struct TextRun {
  /// The face of the run.
  FontId font{};
  /// The first byte of the run in the original text.
  std::uint32_t text_begin = 0;
  /// One past the last byte of the run; above `text_begin`.
  std::uint32_t text_end = 0;
  /// The first code point of the run (an index into the decoded code points).
  std::uint32_t cp_begin = 0;
  /// One past the last code point of the run; above `cp_begin`.
  std::uint32_t cp_end = 0;

  /// Runs are equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const TextRun &,
                                                 const TextRun &) noexcept = default;
};

/// Whether `codepoint` is one of the code points that never start a run of their own and are never
/// sent to the fallback selector: they stay with the face of the code point before them.
///
/// The table is deliberately SMALL and fixed; the library has no Unicode database (the general
/// categories Mn, Me and Cf, the Grapheme_Extend and Variation_Selector properties would need one,
/// and the data changes with every Unicode version). It holds exactly these ranges:
/// - U+0300..U+036F combining diacritical marks, U+1AB0..U+1AFF combining diacritical marks
///   extended, U+1DC0..U+1DFF combining diacritical marks supplement, U+20D0..U+20FF combining
///   marks for symbols, U+FE20..U+FE2F combining half marks;
/// - U+200B..U+200F zero width space, ZWNJ (U+200C), ZWJ (U+200D), LRM and RLM;
/// - U+202A..U+202E bidirectional embedding and override controls;
/// - U+2060..U+206F word joiner, invisible operators and the deprecated format controls;
/// - U+FEFF zero width no-break space;
/// - U+FE00..U+FE0F variation selectors 1 to 16 and U+E0100..U+E01EF variation selectors 17 to
///   256;
/// - U+E0020..U+E007F tag characters (emoji tag sequences).
/// Combining marks of other blocks (Indic, Hebrew, Arabic, Thai and so on), emoji modifiers
/// (U+1F3FB..U+1F3FF) and Hangul jamo are NOT in the table: they are treated as ordinary code
/// points, so a base and such a mark may end up in different faces when the current face covers
/// the base but not the mark, which is the selector's decision.
[[nodiscard]] auto isFontInheritingCodepoint(char32_t codepoint) noexcept -> bool;

/// Splits decoded text into runs by font.
///
/// `codepoints` is the output of decodeUtf8 for the text (contiguous byte ranges from offset 0).
/// `requested` is the face asked for by the request and must be in `set` (unknown_font). `selector`
/// is explicit: there is no default policy; pass selectFallbackByCoverage bound with
/// FallbackSelector::bind for the reference one. An unbound selector fails with
/// FontError::selector_not_bound at once, also when the text would never consult it.
///
/// The rule, in order, for each code point (the "current" face is the face of the previous code
/// point's run, the requested face before the first code point):
/// 1. A code point of isFontInheritingCodepoint uses the current face. It is not checked against
///    the face's coverage and the selector is not asked (so MissingCoverage::error does not
///    apply to it either; a shaper shows `.notdef` when the face has no glyph for it).
/// 2. Otherwise, if the current face covers it (FontCoverage::covers), the current face stays.
///    The selector is NOT asked while the current face covers the code point, even when another
///    face would be "better": runs are sticky, which keeps them long.
/// 3. Otherwise the selector is called with the code point, `requested` and `set`. Its answer is
///    used as it is, but a face that is not in `set` fails with TextShapeError::unknown_font
///    (the face is not required to cover the code point: the selector decides). A selector error
///    other than FontError::no_font_covers_codepoint is returned unchanged.
/// 4. If no face covers the code point (FontError::no_font_covers_codepoint): with
///    MissingCoverage::notdef the REQUESTED face is used (its `.notdef`, glyph 0, is what a shaper
///    produces for it, flagged ShapedGlyphFlags::notdef); with MissingCoverage::error the error
///    FontError::no_font_covers_codepoint is returned unchanged.
/// A MissingCoverage that is not an enumerator fails with invalid_policy.
///
/// Adjacent code points of the same face are one run, so runs are maximal and two neighbouring
/// runs never have the same face. The runs partition the code points: the first starts at code
/// point 0 and byte 0, and each starts where the previous one ended. An empty text gives an
/// empty list (not an error). The selector is called at most once per code point, so the cost is
/// O(n) code points plus the cost of the selector calls; a face lookup is O(faces).
///
/// `limits.max_runs` bounds the result (limit_exceeded, checked before a run is added). On any
/// failure no partial result is returned.
[[nodiscard]] auto itemizeFonts(std::span<const DecodedCodepoint> codepoints, const FontSet &set,
                                FontId requested, FallbackSelector selector,
                                MissingCoverage missing, const ShapeLimits &limits)
    -> terreate::Result<std::vector<TextRun>>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_ITEMIZE_HPP
