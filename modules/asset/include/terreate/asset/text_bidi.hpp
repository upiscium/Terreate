#ifndef TERREATE_ASSET_TEXT_BIDI_HPP
#define TERREATE_ASSET_TEXT_BIDI_HPP

// The carrier of bidirectional embedding levels (#560, part 1): the level runs a bidi stage made,
// and the functions that shape a text piece by piece with them. CPU-only, deterministic, no hidden
// state and no third-party include. Asset does NOT run the bidirectional algorithm (UAX #9): the
// levels come from an Adapter (terreate/adapter/asset_icu/bidi.hpp) or from the caller, and Asset
// only checks and carries them. The rules are in docs/architecture/asset.md, "Bidi levels".

#include <cstdint>
#include <span>
#include <vector>

#include <terreate/asset/font.hpp>
#include <terreate/asset/text_itemize.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/asset/text_shaper.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The highest embedding level of UAX #9 (the same limit `validate(ShapedRun)` applies).
inline constexpr std::uint8_t kMaxBidiLevel = 125;

/// A range of the text with one embedding level, in LOGICAL order: the input of
/// `itemizeBidiRuns` and `shapeBidiText`. The byte offsets index the ORIGINAL UTF-8 text.
struct BidiLevelRun {
  /// The first byte of the run.
  std::uint32_t text_begin = 0;
  /// One past the last byte of the run; above `text_begin`.
  std::uint32_t text_end = 0;
  /// The embedding level, 0 to `kMaxBidiLevel`: even is left to right, odd is right to left.
  std::uint8_t level = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const BidiLevelRun &,
                                                 const BidiLevelRun &) noexcept = default;
};

/// The direction a level is shaped in: even is `Direction::ltr`, odd is `Direction::rtl`.
[[nodiscard]] constexpr auto directionOfLevel(std::uint8_t level) noexcept -> Direction {
  return (level & 1U) != 0 ? Direction::rtl : Direction::ltr;
}

/// One piece to shape: a font run (`TextRun`) cut at the level run boundaries, with the level and
/// the direction of its level run. The output of `itemizeBidiRuns`.
struct BidiTextRun {
  /// The face and the ranges of the piece (`TextRun`, as `itemizeFonts` makes them).
  TextRun run{};
  /// The embedding level of the piece, 0 to `kMaxBidiLevel`.
  std::uint8_t level = 0;
  /// `directionOfLevel(level)`.
  Direction direction = Direction::ltr;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const BidiTextRun &,
                                                 const BidiTextRun &) noexcept = default;
};

/// Checks that `levels` is a valid list for a text of `text_size` bytes: the runs are non-empty,
/// in order, adjacent (each starts where the previous one ended), the first starts at byte 0 and
/// the last ends at `text_size`, and each level is at most `kMaxBidiLevel`. An empty list is valid
/// only for an empty text. Whether the boundaries are on code point boundaries is checked where
/// the text is decoded (`itemizeBidiRuns`). Fails with `TextShapeError::invalid_run` (the message
/// names the run); a byte count above 32 bits is `size_overflow`.
[[nodiscard]] auto validate(std::span<const BidiLevelRun> levels, std::size_t text_size)
    -> terreate::Result<void>;

/// Splits decoded text into the pieces to shape, in LOGICAL order: the font runs of
/// `itemizeFonts` (the same rules, with `requested`, `selector` and `missing`) cut at every
/// boundary of `levels`, each piece carrying the level of the level run it lies in and its
/// direction. The pieces partition the code points like `itemizeFonts` runs do (the first starts
/// at code point 0 and byte 0, each where the previous ended); two neighbours may have the same
/// face (when the level changed) or the same level (when the face changed or two level runs of
/// the same level were given). A boundary of `levels` that is not at the start of a code point
/// (inside a character, or inside a replaced ill-formed subsequence) fails with
/// `TextShapeError::invalid_run`; `levels` must otherwise pass `validate(levels, ...)` for the
/// text (the last code point ends at the last `text_end`). `limits.max_runs` bounds the pieces
/// (`limit_exceeded`). On failure no partial result is returned. The selector is called as in
/// `itemizeFonts` (once per code point at most).
[[nodiscard]] auto itemizeBidiRuns(std::span<const DecodedCodepoint> codepoints,
                                   std::span<const BidiLevelRun> levels, const FontSet &set,
                                   FontId requested, FallbackSelector selector,
                                   MissingCoverage missing, const ShapeLimits &limits)
    -> terreate::Result<std::vector<BidiTextRun>>;

/// Shapes a text that has levels: `shapeText` for a text of several levels. The pieces of
/// `itemizeBidiRuns` are shaped one by one, in logical order, each in its own direction (the
/// parity of its level) and the `ShapedRun::bidi_level` of its run is the piece's level.
///
/// The steps are those of `shapeText` (documented at it) with these changes: `request.direction`
/// is NOT used (every piece takes its direction from its level; the request must still pass
/// `validate(request, ...)`, so give a valid value, for example the paragraph's); `levels` is
/// checked with `validate(levels, request.text.size())` after the request; the capability gate
/// asks `capabilities.bidi` only if some level is odd; step 5 is `itemizeBidiRuns`; the shaper is
/// called per piece with `RunShapeHints::direction` of the piece (script, language and features
/// are those of the request: a request has ONE script, Asset does not itemize by script).
///
/// The result has one `ShapedRun` per piece in LOGICAL order, exactly as `shapeText` keeps runs;
/// glyphs inside a run are in visual order of the run's direction. Runs are NOT reordered
/// visually here: the visual order of the segments of a line (UAX #9 rules L1 and L2) is
/// layoutBidiLines of text_bidi_layout.hpp (#560 part 2). An empty text with an empty `levels`
/// gives an empty result and does not call the shaper. Fails like `shapeText`, and with
/// `TextShapeError::invalid_run` for invalid `levels`.
[[nodiscard]] auto shapeBidiText(const ShapeRequest &request, std::span<const BidiLevelRun> levels,
                                 const FontSet &set, FallbackSelector selector, ShaperView shaper,
                                 const ShaperCapabilities &capabilities, const ShapeLimits &limits)
    -> terreate::Result<ShapeResult>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_BIDI_HPP
