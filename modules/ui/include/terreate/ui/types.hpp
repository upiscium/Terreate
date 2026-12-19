#ifndef TERREATE_UI_TYPES_HPP
#define TERREATE_UI_TYPES_HPP

namespace terreate::ui {

/// A point or an offset in 2D. Units are given by the context (logical units in a `Node`,
/// physical pixels in a `NodeLayout`). Screen convention, as Geometry's `Viewport`: the origin is
/// the TOP-LEFT corner, `x` grows to the right and `y` grows DOWN; integer coordinates are pixel
/// CORNERS (the centre of the pixel in column `i` and row `j` is `(i + 0.5, j + 0.5)`).
struct Vec2 {
  float x;
  float y;
};

/// A size. Invariant where it is read: finite and not negative (a `max_size` may be `+infinity`).
struct Size2 {
  float width;
  float height;
};

/// An axis-aligned rectangle given by its top-left (`min`) and bottom-right (`max`) corners.
/// Invariant for results: `min <= max` on both axes; a rectangle with `min == max` on an axis is
/// empty. Edges are shared: two rectangles that touch have the same `max.x` and `min.x`.
struct Rect {
  Vec2 min;
  Vec2 max;
};

/// Anchors: the position of a node's edges as FRACTIONS of the parent's rectangle, measured from
/// the parent's x-min side and top (see `HorizontalMode` for which side is the x-min side). `0`
/// is that edge of the parent and `1` the opposite edge; values outside `[0, 1]` are allowed.
/// Equal anchors on an axis (`min == max`) are a point anchor, different anchors a stretch.
struct Anchors {
  Vec2 min;
  Vec2 max;
};

/// Offsets in LOGICAL units added to the anchor positions (Godot's `offset_*`, Unity's
/// `offsetMin`/`offsetMax`): the node's min edge is at `anchor_min * parent + min` and its max edge
/// at `anchor_max * parent + max`. They may be negative. `min_x`/`max_x` are the left/right
/// offsets in the physical form and the start/end offsets in the logical form
/// (`HorizontalMode`). Also used for the padding of a stack, where they must not be negative.
struct Offsets {
  float min_x;
  float min_y;
  float max_x;
  float max_y;
};

} // namespace terreate::ui

#endif // TERREATE_UI_TYPES_HPP
