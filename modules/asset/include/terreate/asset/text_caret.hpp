#ifndef TERREATE_ASSET_TEXT_CARET_HPP
#define TERREATE_ASSET_TEXT_CARET_HPP

// #298 part 2: caret and selection mapping over laid-out bidi text. Pure functions over a
// ShapeResult and the BidiTextLayout made from it (layoutBidiLines; a text of one direction
// works too): no state, no hidden input, no third-party include. The application keeps the text,
// the caret offset and the selection and passes them in each time. The rules are in
// docs/architecture/asset.md, "Caret and selection mapping".
//
// Caret positions are the cluster boundaries of the shaper (the `text_begin` of
// buildClusters, and the end of the text). Nothing is placed inside a cluster (a ligature, a
// base with its marks); an offset that is not a boundary is invalid_caret_offset, never rounded.
// The length of the text is the largest `text_end` of the runs of `shaped`.

#include <cstdint>
#include <vector>

#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// Which side of a direction boundary (or line wrap) a caret offset belongs to. At a place where
/// the text before the offset and the text after it are not next to each other on screen (a
/// change of direction, or a wrapped line) one offset has two positions.
enum class CaretAffinity : std::uint8_t {
  /// The caret sticks to the text BEFORE the offset: at the logical end of the earlier cluster
  /// (the end of the previous line at a wrap).
  upstream = 1,
  /// The caret sticks to the text AFTER the offset: at the logical start of the later cluster
  /// (the start of the next line at a wrap).
  downstream,
};

/// Where to draw a caret. Pixels, origin at the top left of the layout box, y down.
struct CaretRect {
  /// The index of the line in BidiTextLayout::lines.
  std::uint32_t line = 0;
  /// The x of the caret, from the left edge of the layout box.
  float x_px = 0.0F;
  /// The top of the caret: `baseline_y_px - ascent_px` of the line.
  float top_px = 0.0F;
  /// The bottom of the caret: `baseline_y_px + descent_px` of the line (the line gap is NOT
  /// included).
  float bottom_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const CaretRect &,
                                                 const CaretRect &) noexcept = default;
};

/// The caret position nearest to a point.
struct CaretHit {
  /// The byte offset in the original text (a cluster boundary).
  std::uint32_t offset = 0;
  /// The affinity of the position.
  CaretAffinity affinity = CaretAffinity::downstream;
  /// The line the caret is on.
  std::uint32_t line = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const CaretHit &,
                                                 const CaretHit &) noexcept = default;
};

/// One rectangle of a selection: a run of clusters of one line that are next to each other on
/// screen. Pixels, origin at the top left of the layout box, y down; `left_px <= right_px`.
struct SelectionRect {
  /// The index of the line in BidiTextLayout::lines.
  std::uint32_t line = 0;
  /// The left edge.
  float left_px = 0.0F;
  /// The right edge.
  float right_px = 0.0F;
  /// The top: `baseline_y_px - ascent_px` of the line.
  float top_px = 0.0F;
  /// The bottom: `baseline_y_px + descent_px` of the line (the line gap is NOT included).
  float bottom_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const SelectionRect &,
                                                 const SelectionRect &) noexcept = default;
};

/// The position of the caret at `offset`. Fails with invalid_caret_offset when `offset` is past
/// the end of the text or not a cluster boundary, and with invalid_text_layout (or the errors of
/// buildClusters) when `layout` does not fit `shaped` (a segment that is not made of whole
/// clusters, a bad run or glyph index, a value that is not finite). For an empty text (no
/// glyphs, no lines) `offset` 0 gives line 0 at x, top and bottom 0.
///
/// Between two clusters of the same direction both affinities give the same x. At the start or
/// the end of the text, and at a place with a cluster on one side only, they are the same too.
[[nodiscard]] auto caretRect(const ShapeResult &shaped, const BidiTextLayout &layout,
                             std::uint32_t offset, CaretAffinity affinity)
    -> terreate::Result<CaretRect>;

/// The caret position nearest to the point (`x_px`, `y_px`) of the layout box. The line is the
/// one whose band contains `y_px` (a band runs from the top of the line to the top of the next;
/// a point above the first line is in the first, below the last in the last); the position is
/// the one of that line nearest in x (a point left or right of the line gets the nearest end).
/// A tie in distance goes to the smaller offset, and at one offset to `downstream`. Two
/// different positions of a line can lie at the same x (at a direction boundary); the point
/// then gives only one of them. NaN coordinates are invalid_caret_offset.
[[nodiscard]] auto hitTestText(const ShapeResult &shaped, const BidiTextLayout &layout,
                               float x_px, float y_px) -> terreate::Result<CaretHit>;

/// The rectangles that paint the logical range `[begin, end)`: for each line (top to bottom) the
/// selected clusters are grouped into maximal runs that are next to each other on screen,
/// left to right. A line of mixed direction can give several rectangles for one range. An empty
/// range gives none. Fails with invalid_caret_offset when `begin > end`, or either is past the
/// end or not a cluster boundary, and as caretRect for a layout that does not fit.
[[nodiscard]] auto selectionRects(const ShapeResult &shaped, const BidiTextLayout &layout,
                                  std::uint32_t begin, std::uint32_t end)
    -> terreate::Result<std::vector<SelectionRect>>;

/// The next caret offset in LOGICAL order (the next cluster boundary above `offset`); at the end
/// of the text it is `offset` itself. Fails with invalid_caret_offset when `offset` is not a
/// boundary. Not a visual (arrow key) movement.
[[nodiscard]] auto nextCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t>;

/// The previous caret offset in LOGICAL order; at 0 it is 0. Same errors as nextCaretOffset.
[[nodiscard]] auto previousCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_CARET_HPP
