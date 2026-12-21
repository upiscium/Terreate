#ifndef TERREATE_ASSET_TEXT_CARET_HPP
#define TERREATE_ASSET_TEXT_CARET_HPP

// #298 part 2 / #301: caret and selection mapping over laid-out bidi text. Pure functions over the
// existing types (ShapeResult, BidiTextLayout); no state, no new dependency. A text field keeps
// its text, caret offset and selection itself and passes them in on every call. The rules are in
// docs/architecture/asset.md, "Caret and selection mapping".
#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

#include <cstdint>
#include <vector>

namespace terreate::asset {

/// Which side of a caret offset the caret belongs to where the two sides are not at one place:
/// at a change of direction, and at a line wrap.
enum class CaretAffinity : std::uint8_t {
  /// The caret sticks to the character BEFORE the offset (the end of the previous cluster; at a
  /// wrap, the end of the previous line).
  upstream = 1,
  /// The caret sticks to the character AFTER the offset (the start of the next cluster; at a wrap,
  /// the start of the next line).
  downstream,
};

/// Where a caret is drawn. Pixels, y DOWN, origin at the top left corner of the layout box.
struct CaretRect {
  /// The index of the line in BidiTextLayout::lines.
  std::uint32_t line = 0;
  /// The x of the caret line.
  float x_px = 0.0F;
  /// The top of the line (baseline minus `ascent_px`).
  float top_px = 0.0F;
  /// The bottom of the line (baseline plus `descent_px`; the line gap is not included).
  float bottom_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const CaretRect &,
                                                 const CaretRect &) noexcept = default;
};

/// The result of hitTestText.
struct TextHit {
  /// The byte offset of the caret position (a cluster boundary).
  std::uint32_t offset = 0;
  /// The affinity of the position that was hit.
  CaretAffinity affinity = CaretAffinity::downstream;
  /// The index of the line.
  std::uint32_t line = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const TextHit &,
                                                 const TextHit &) noexcept = default;
};

/// One rectangle of a selection: a visually contiguous part of one line.
struct SelectionRect {
  /// The index of the line.
  std::uint32_t line = 0;
  /// The left edge.
  float left_px = 0.0F;
  /// The right edge, not below `left_px`.
  float right_px = 0.0F;
  /// The top of the line.
  float top_px = 0.0F;
  /// The bottom of the line.
  float bottom_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const SelectionRect &,
                                                 const SelectionRect &) noexcept = default;
};

/// The caret for a byte offset. Valid offsets are the `text_begin` of the clusters of `shaped`
/// (buildClusters) and the end of the text (the largest `text_end`); any other offset fails with
/// TextShapeError::invalid_caret_offset (it is never rounded to a boundary). A cluster is never
/// split, so no caret lies inside a ligature or a base with its marks.
///
/// The caret of an offset sits at the end of the cluster before it (upstream) or at the start of
/// the cluster after it (downstream); "start" and "end" follow the direction of that cluster (the
/// level of its segment), so in a right to left cluster the start is its right edge. They differ
/// in x at a change of direction and in line at a wrap. At offset 0 `upstream` falls back to the
/// downstream place and at the end of the text `downstream` falls back to the upstream place.
///
/// Fails with invalid_text_layout when `layout` does not fit `shaped` (a segment outside the
/// glyphs, a value that is not finite, a glyph's cluster that is in no line) or when the offset
/// is a boundary that no line shows (an empty layout), and with the errors buildClusters gives.
[[nodiscard]] auto caretRect(const ShapeResult &shaped, const BidiTextLayout &layout,
                             std::uint32_t offset, CaretAffinity affinity)
    -> terreate::Result<CaretRect>;

/// The caret position nearest to the point (`x_px`, `y_px`) of the layout box. The line is the
/// last one whose top is not below `y_px` (the first line for a point above the layout, the last
/// for a point below it); a line owns the gap down to the next line. Within the line the nearest
/// caret position by |x| wins; on equal distance the smaller offset, then `downstream`. Two
/// different offsets can share one x on a line that mixes directions: then the caret of the other
/// offset cannot be recovered from the point alone. The point must be finite, else
/// invalid_text_layout. Errors as caretRect.
[[nodiscard]] auto hitTestText(const ShapeResult &shaped, const BidiTextLayout &layout, float x_px,
                               float y_px) -> terreate::Result<TextHit>;

/// The rectangles that paint the logical range `[begin, end)`, line by line (in line order) and,
/// within a line, from left to right, one per visually contiguous part: a line that mixes
/// directions can give several for one line. Adjacent clusters merge when they are neighbours in
/// the visual order. An empty range gives no rectangle. Both offsets must be valid as for
/// caretRect (invalid_caret_offset), and `begin <= end` (invalid_selection_range). Other errors as
/// caretRect.
[[nodiscard]] auto selectionRects(const ShapeResult &shaped, const BidiTextLayout &layout,
                                  std::uint32_t begin, std::uint32_t end)
    -> terreate::Result<std::vector<SelectionRect>>;

/// The next caret offset in LOGICAL order: the smallest valid offset above `offset`, or `offset`
/// itself at the end of the text. `offset` must be valid (invalid_caret_offset).
[[nodiscard]] auto nextCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t>;

/// The previous caret offset in LOGICAL order: the largest valid offset below `offset`, or
/// `offset` itself at 0. `offset` must be valid (invalid_caret_offset).
[[nodiscard]] auto previousCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_CARET_HPP
