#ifndef TERREATE_ASSET_TEXT_CARET_HPP
#define TERREATE_ASSET_TEXT_CARET_HPP

// #298 part 2: caret, hit test and selection over laid-out bidi text. Pure functions of a
// ShapeResult and the BidiTextLayout made from it (layoutBidiLines; the result of shapeText works
// too): no state, no third-party include, owning results. A text field keeps its own text, caret
// offset and selection and passes them in on every call. The rules are in
// docs/architecture/asset.md, "Caret and selection mapping".
//
// The unit is the shaper's CLUSTER: a caret stands only on a cluster boundary (the `text_begin` of
// a cluster from buildClusters, and the end of the text). A ligature ("fi") is one cluster, so no
// caret stands inside it; splitting it would need grapheme data (ICU), which Asset does not use.
//
// Coordinates are pixels, the origin is the top left corner of the layout box, y points DOWN.

#include <cstdint>
#include <vector>

#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// Which side of a direction change or of a line wrap a caret offset belongs to. At an offset
/// where the text before and the text after it lie in different places (a change of direction
/// inside a line, or a wrap), the two carets differ. 0 is invalid.
enum class CaretAffinity : std::uint8_t {
  /// The caret is attached to the text BEFORE the offset (logically): at the logical end of the
  /// previous cluster. At a line wrap this is the end of the earlier line.
  upstream = 1,
  /// The caret is attached to the text AFTER the offset: at the logical start of the next
  /// cluster. At a line wrap this is the start of the next line.
  downstream,
};

/// Where a caret is drawn: a vertical bar from `top_px` to `bottom_px` at `x_px`.
struct CaretRect {
  /// The index of the line in BidiTextLayout::lines.
  std::uint32_t line = 0;
  /// The x of the bar from the left edge of the layout box.
  float x_px = 0.0F;
  /// The top of the line: `baseline_y_px - ascent_px` (the line gap is NOT included).
  float top_px = 0.0F;
  /// The bottom of the line: `baseline_y_px + descent_px`.
  float bottom_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const CaretRect &,
                                                 const CaretRect &) noexcept = default;
};

/// The caret position nearest to a point.
struct CaretHit {
  /// The byte offset in the original text; a cluster boundary.
  std::uint32_t offset = 0;
  /// The affinity of the caret at that position.
  CaretAffinity affinity = CaretAffinity::downstream;
  /// The index of the line.
  std::uint32_t line = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const CaretHit &,
                                                 const CaretHit &) noexcept = default;
};

/// One rectangle of a selection: a visually continuous part of one line.
struct SelectionRect {
  /// The index of the line.
  std::uint32_t line = 0;
  /// The left edge from the left edge of the layout box.
  float x_px = 0.0F;
  /// The width, above 0 for a cluster with an advance (a cluster of zero advance gives 0).
  float width_px = 0.0F;
  /// The top of the line (as CaretRect::top_px).
  float top_px = 0.0F;
  /// The bottom of the line (as CaretRect::bottom_px).
  float bottom_px = 0.0F;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const SelectionRect &,
                                                 const SelectionRect &) noexcept = default;
};

/// The caret for the byte `offset` of the text. `offset` must be a cluster boundary or the end of
/// the text (the largest cluster end of `shaped`); otherwise it fails with
/// TextShapeError::invalid_caret_offset (it is never rounded to a nearby boundary). `affinity`
/// must be an enumerator (invalid_policy). Where only one side exists (offset 0, the end of the
/// text) that side is used whatever the affinity; where both exist and lie at the same place
/// (inside a run) both affinities give the same x.
///
/// `layout` must be made from `shaped`: every segment names a run of `shaped`, a non-empty glyph
/// range inside the run, and holds whole clusters; `em_pixels` is finite and above 0 and the
/// lines carry finite numbers (invalid_text_layout). A layout without lines has no caret position:
/// every offset fails with invalid_caret_offset. The result of buildClusters is checked
/// (invalid_run, invalid_shape_result).
///
/// Pure; cost linear in the glyphs of `shaped`; the arguments are only read.
[[nodiscard]] auto caretRect(const ShapeResult &shaped, const BidiTextLayout &layout,
                             std::uint32_t offset, CaretAffinity affinity)
    -> terreate::Result<CaretRect>;

/// The caret position nearest to the point (`x_px`, `y_px`) of the layout box. The line is the
/// one whose vertical extent (CaretRect::top_px to bottom_px) is nearest to `y_px` (an earlier
/// line wins a tie; a point above or below the layout is on the first or the last line); the
/// caret is the nearest to `x_px` among the boundaries of that line (the left one wins a tie; a
/// point beyond the ends gives the end caret). `x_px` and `y_px` must be finite
/// (invalid_layout_options). Other checks as caretRect. Passing the position of a caret returned
/// by caretRect gives the same offset, except where the carets of two OFFSETS lie at the same
/// point (at a direction change inside a line two offsets can share a position): then the one
/// that comes first in visual order is returned, and so for the two affinities of one offset
/// that lie at the same x.
[[nodiscard]] auto hitTestText(const ShapeResult &shaped, const BidiTextLayout &layout, float x_px,
                               float y_px) -> terreate::Result<CaretHit>;

/// The rectangles that paint the logical range `[begin, end)`, line by line and in visual order,
/// each a visually continuous part: a line of mixed direction gives several rectangles for one
/// range when the range is not continuous on the screen. Parts that touch (within 1/1024 px)
/// are merged. `begin` and `end` are caret offsets as in caretRect; `begin > end` and any
/// other offset fail with invalid_caret_offset. `begin == end` gives no rectangle. Other checks as
/// caretRect.
[[nodiscard]] auto selectionRects(const ShapeResult &shaped, const BidiTextLayout &layout,
                                  std::uint32_t begin, std::uint32_t end)
    -> terreate::Result<std::vector<SelectionRect>>;

/// The caret offset after `offset` in LOGICAL order: the next cluster boundary. At the end of the
/// text the offset is returned unchanged. A boundary that is not a cluster start is never
/// returned, so a ligature or a base with its marks is crossed in one step. `offset` must be a
/// cluster boundary or the end (invalid_caret_offset); the result of buildClusters is checked.
/// Moving to the visually next caret is NOT provided.
[[nodiscard]] auto nextCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t>;

/// The caret offset before `offset` in LOGICAL order; at the start of the text (the smallest
/// cluster start) the offset is returned unchanged. Otherwise as nextCaretOffset.
[[nodiscard]] auto previousCaretOffset(const ShapeResult &shaped, std::uint32_t offset)
    -> terreate::Result<std::uint32_t>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_TEXT_CARET_HPP
