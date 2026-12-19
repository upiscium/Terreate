# Ui: layout tree and positioning contract (#299)

`Terreate::Ui` (`terreate::ui`) is a CPU-only Module that computes where the rectangles of a user interface go. The
application owns an array of `Node` values; `layout` is a pure function from that array, a few required options and
an optional measure callback to an array of results of the same length: the rectangle of every node in the root's
space and in its parent's space, the effective clip rectangle, a visible flag and the measured content size. It draws
nothing, owns no tree, keeps no state between calls and has no thread of its own.

Part 1 of #299, described here, is the module: the value types, the validation, anchored, absolute and stack
placement, minimum and maximum sizes, direction (start/end next to left/right), a content scale with pixel snapping,
clip metadata, the measure callback, the result snapshot and a text dump. The bridge that lets Asset's text layout be
the measure callback is the separate Asset-Ui Integration (#590, see "The Asset bridge").

## Responsibility and non-goals

| Non-goal | Where it belongs instead |
| --- | --- |
| Drawing: rectangles, text, images, any GPU object | Graphics and an Integration. Ui produces numbers; a renderer reads them. |
| Hit testing, focus, pointer routing, scrolling | #300. The results already carry what hit testing needs (the rectangle and the effective clip), see "Clip metadata". |
| Accessibility | #359. |
| A widget set, themes, events, an application state machine, navigation | The application. A node is a rectangle with placement rules, not a widget. |
| Flexbox (wrap, shrink, basis), grid, a constraint solver | Not provided. The model is anchors plus offsets and a minimal stack with growth by weight. |
| Rotation, per-node scale, rounded or arbitrary clip shapes | Not in this part. Clip is axis-aligned rectangles; a node transform is a translation. |
| Animation and update scheduling | The application. It calls `layout` when it wants and decides what to do with the result. |
| Reading Asset text data | The [Asset-Ui Integration](asset_ui.md) (#590). Ui includes no Asset header. |
| Ownership of the tree | The application. Ui reads the array during the call and keeps nothing. |

## Public dependencies

Public dependency: `Terreate::Core` (`Result`, `Error`), nothing else. Ui never links or includes Asset, Geometry,
Graphics, Platform or an Integration, and includes no third-party header, so a consumer that requests `Ui` receives
Core and is never asked for Vulkan or GLFW. It defines its own 2D value types (`Vec2`, `Size2`, `Rect`) instead of
borrowing Geometry's 3D ones. `tests/cmake/include_boundary_rules.cmake` allows the component `ui` to include `core`
only; `cmake.component_matrix` and `cmake.package_smoke` check the build and the installed package.

Build: `TERREATE_BUILD_UI` (default ON when `TERREATE_BUILD_CORE` is ON, OFF otherwise, so a configuration that turns
Core off keeps configuring). It requires `TERREATE_BUILD_CORE=ON` and never enables it implicitly (asking for Ui
without Core is a configure error naming Core). Target `Terreate::Ui`, `find_package(Terreate REQUIRED COMPONENTS Ui)`;
the request imports Ui and Core.

## Conventions

- **Units.** Everything the application writes into a `Node` is in LOGICAL units: offsets, sizes, positions, minimum
  and maximum, spacing, padding. Everything `layout` returns is in PHYSICAL PIXELS, `logical * content_scale`. The root
  size in `LayoutOptions` is in physical pixels (the framebuffer). Anchors are fractions and have no unit.
- **Coordinate system.** As Geometry's `Viewport` and `ScreenPoint`: the origin is the TOP-LEFT corner, `x` grows to
  the right, `y` grows DOWN, and integer coordinates are pixel CORNERS (the centre of the pixel in column `i`, row `j`
  is `(i + 0.5, j + 0.5)`).
- **Rectangles.** `Rect { Vec2 min; Vec2 max; }`: `min` is the top-left and `max` the bottom-right corner, `min <=
  max`, `min == max` on an axis is an empty rectangle. Edges are shared: a rectangle that touches another has the same
  coordinate, which is how "no gap, no overlap" is expressed and tested.
- **Horizontal side names.** There are two spellings of the horizontal axis and every horizontal input says which one it
  uses (`HorizontalMode`): `physical` is left (x-min) and right (x-max); `logical` is start and end, where start is the
  left in a left-to-right tree and the right in a right-to-left one. Vertical values are always top (min) and bottom
  (max). The same precedent as Asset's `TextAlignment` / `BidiAlignment` (`left`, `right` physical; `start`, `end`
  logical; no hidden default). Results are always physical.
- **Direction.** The ROOT has a required `Direction` (`ltr` or `rtl`) in `LayoutOptions`; it resolves every logical
  value in the tree. There is no per-node direction in this part.
- **No hidden defaults.** Every option and every enumeration is required; 0 is invalid for each (`Placement`,
  `HorizontalMode`, `Container`, `StackDirection`, `MainAlign`, `CrossAlign`, `Direction`, `SnapPolicy`). The
  `makeAnchored`, `makeAbsolute` and `makeFlow` helpers set the members they do not take to neutral values (no
  container, no clip, not content-sized, minimum 0, maximum unbounded) and take the rest as arguments.
- **Types are plain values.** `Node` and the results are copyable aggregates with no pointer. The measure callback is the
  one borrowed thing (a non-owning view).

## The node array

A tree is an array of `Node`. The id of a node is its index, and the result array has the same indices.

- Node 0 is the ROOT. It has `parent == no_parent` and nothing else has. It always fills the root rectangle,
  `[0, 0, root_size_px]`; its `placement`, `min_size`, `max_size` and `content_sized` are not read. Its `container`,
  `clip_children` and `horizontal` (for its stack padding) are.
- Every other node has `parent < own index`: PARENTS COME FIRST. That one rule makes a cycle impossible, because every
  edge points to a smaller index, and it makes a validation O(n) and a layout a single forward pass over the array
  with no recursion. A parent that is not smaller than the child index (a self parent, a cycle, a parent that comes
  later) is `UiError::invalid_parent`; the detail text names the node. A parent index outside the array is the same
  error.
- The children of a node are the nodes that name it as parent, in ARRAY ORDER. That order is the order of the flow of a
  stack.
- The application builds the array in parent-first order (a depth-first or breadth-first walk of its own tree does
  that) and may rebuild or edit it whenever it likes; Ui only reads it during `layout`. The array must stay alive and
  unchanged during the call and nothing is retained after it.

### The members of a node

A member is read only by the placement or container that names it; the other members are not read and not validated. (`size` of an absolute or flow node is validated even when `content_sized` or stretch makes the layout ignore it.)

| Member | Read by | Meaning |
| --- | --- | --- |
| `parent` | all | Parent index, `no_parent` for node 0 only. |
| `placement` | all but the root | `anchored`, `absolute` or `flow`. |
| `horizontal` | all | `HorizontalMode` of this node's horizontal values (anchors, offsets, position, padding). |
| `container` | all | `none` or `stack` (what the node does with its flow children). |
| `clip_children` | all | The node's rectangle clips its descendants. |
| `content_sized` | all but the root | The size comes from the measure callback (see below). |
| `anchors`, `offsets` | `anchored` | Fractions of the parent and logical offsets. |
| `position`, `size` | `absolute` | Offset of the min corner from the parent's origin, and the size. |
| `size`, `weight`, `cross_align` | `flow` | Base size, share of the free main-axis space, cross-axis placement. |
| `min_size`, `max_size` | all but the root | Limits applied after anchoring or flowing. `max_size` may be `+infinity` (`unbounded_size`). |
| `stack` | `container == stack` | Direction, main-axis alignment, spacing, padding. |

## Positioning semantics

There are three placements. All of them produce a rectangle from the parent's rectangle, the options and the node's own
members; none of them reads a sibling except a flow child, which reads the other flow children of its stack.

### Relative: `Placement::anchored`

An anchored node follows its parent. Per axis, with `P` the parent's extent along the axis (physical), `s` the content
scale, `a_min` and `a_max` the anchors, `o_min` and `o_max` the offsets (logical):

```text
lo      = P * a_min + o_min * s            the min edge, from the parent's min side
hi      = P * a_max + o_max * s            the max edge
extent  = clamp(max(hi - lo, 0), min_size * s, max_size * s)
rect    = [lo, lo + extent]                (the max edge is exactly `hi` when nothing changed it)
```

- The anchors are FRACTIONS of the parent's rectangle measured from its top and from its x-min side (left in the
  physical form, start in the logical form). `0` is that edge of the parent, `1` the opposite edge, and values outside
  `[0, 1]` are allowed. Equal anchors on an axis are a point anchor (the node keeps its size when the parent changes
  size); different anchors stretch the node with the parent.
- The offsets are added to the anchored edges, like Godot's `offset_*` and Unity's `offsetMin`/`offsetMax`. A point
  anchor with `o_min = 10, o_max = 110` is 100 units wide at 10 units from the anchor; a stretch with `o_min = 10,
  o_max = -10` has a 10-unit margin on both sides.
- The extent is never negative: offsets that cross give an empty rectangle at the min edge.
- A horizontal value in the `logical` form is measured from the start side: with `Direction::rtl` the rectangle is
  mirrored inside the parent, `x0 = parent.max.x - end`, `x1 = parent.max.x - lo`. The physical form is never mirrored.
- Examples (parent `[0, 0, 800, 600]`, scale 1): anchors `(0,0)-(1,1)` with offsets `(10, 20, -30, -40)` gives
  `[10, 20, 770, 560]`; a top-right corner `(1,0)-(1,0)` with offsets `(-110, 10, -10, 60)` gives `[690, 10, 790, 60]`;
  the centre `(.5,.5)-(.5,.5)` with offsets `(-50, -25, 50, 25)` gives `[350, 275, 450, 325]`.

An anchored child of a stack is NOT part of the flow: it is placed against the stack's whole rectangle (padding does not
apply to it).

### Absolute: `Placement::absolute`

An absolute node ignores anchors and the parent's flow. `position` is the offset of the node's min corner from the
parent's ORIGIN (its top-left corner; for a `logical` node the start edge) and `size` its size; both are logical, so

```text
lo     = position * s
extent = clamp(size * s, min_size * s, max_size * s)
```

on each axis. A `logical` absolute node in a right-to-left tree is measured from the parent's right edge. An absolute
node may lie partly or entirely outside its parent (that is what clipping is for). It takes no part in a stack's flow
and does not move when the parent resizes.

### Flow: `Placement::flow`

A flow child is placed by the stack that is its parent, see "The stack". It requires its parent to be a stack
(`invalid_option` otherwise).

### Minimum and maximum

`min_size` and `max_size` are applied AFTER the placement has produced an extent, per axis, in logical units scaled by
`s`. When the clamp changes an extent, the min-side edge stays: the left edge of a physical node, the start edge of a
logical one (the right edge in `Direction::rtl`), the top edge vertically. `min_size <= max_size` is validated
(`invalid_range`). A node whose minimum is larger than its parent overflows the parent; nothing shrinks it.

### Nested coordinate spaces

Every result carries two rectangles of the same node:

- `rect`: in ROOT space, the origin at the root's top-left corner.
- `local_rect`: in the PARENT's local space, the origin at the parent's top-left corner (for the root it equals
  `rect`).

The transform between spaces is a TRANSLATION only: `rect = local_rect + parent.rect.min`, exactly (with snapping both
are whole pixels and the equation is exact in `float`; without it `local_rect` is computed from the exact values and
rounded once, so it can differ from the difference of the rounded corners by the last bit). There is no rotation and no
scale per node in this part; the content scale is global and applied once, to the inputs. A grandchild's `rect` is its
parent's `rect.min` plus its own `local_rect`, recursively.

## The stack

`Container::stack` lays out the flow children of a node in a line, with the smallest model that does what an interface
needs: spacing, per-child minimum and maximum, a weight (flex-grow style share of the free space) and alignment on both
axes. It is not flexbox: nothing wraps, nothing shrinks and there is no flex basis.

Options (`StackOptions`, all required): `direction`, `main_align`, `spacing` (logical, not negative) and `padding`
(logical, not negative, in the node's `HorizontalMode`).

`StackDirection` names the main axis and the side the first child goes to, in both spellings: `left_to_right`,
`right_to_left` (physical), `start_to_end`, `end_to_start` (logical: `start_to_end` runs left to right in `ltr` and right
to left in `rtl`), `top_to_bottom`, `bottom_to_top` (vertical, independent of the direction). The flow children are
visited in array order along the flow.

### The algorithm (exactly)

All arithmetic is binary64 on physical values, `s = content_scale`. Let the CONTENT BOX be the stack's rectangle inside its
padding (padding larger than the rectangle gives an empty box at the parent's far edge, never a negative size and never outside the parent), `L` its length along the main
axis and `X` along the cross axis, and `n` the number of flow children.

1. **Base size.** For each flow child, the base main size is `size` along the main axis (times `s`), or the natural
   content size when the child is `content_sized`; then it is clamped to the child's minimum and maximum on that axis:
   `b_k = clamp(base_k, min_k, max_k)`. The minimum therefore acts on the BASE: growth is added on top of it (flex-grow
   without a zero basis).
2. **Free space.** `free = L - sum(b_k) - spacing * s * (n - 1)`. If `free <= 0` the children overflow: nothing shrinks,
   every child keeps `b_k`, they start at the start side, and `main_align` has no effect.
3. **Growth by weight (water filling).** Only children with `weight > 0` grow. Order them by `r_k = (max_k - b_k) /
   weight_k` ascending (ties by array order; `+infinity` for an unbounded maximum). Let `remaining = free`. Walk the
   ordered children: let `level = remaining / (sum of the weights of the children not yet visited, this one included)`;
   if `r_k <= level` the child is FROZEN at its maximum (`size_k = max_k`, `remaining -= max_k - b_k`) and the walk
   continues; otherwise this child and every later one gets `size = b + weight * level` and the walk ends. If every
   weighted child was frozen, the `remaining` space is LEFT OVER. The result is the one the textbook loop gives ("grow
   all active children by the common level, freeze every child above its maximum, repeat") and is tested against it,
   in `O(n log n)`.
4. **Rounding of the shares.** The shares are real numbers; there is no integer leftover to hand out. To keep the line
   exactly as long as the content box when the whole free space was consumed, the difference between the sum and the
   content box (a few units of the last place) is added to the last weighted child that was not frozen (never above its
   maximum), and the last flow child's outer edge is then set to the content box edge itself. Pixels are decided at the end by snapping the EDGES (see "Content scale and pixel snapping"), which is why
   equal shares can differ by one pixel and why neighbours never gap or overlap.
5. **Alignment of the leftover.** `main_align`: `start` places the line at the start side, `center` shifts it by
   `leftover / 2`, `end` by `leftover` (relative to the flow direction, so `end` with `right_to_left` is the left side).
   The leftover exists only when no weighted child can take it (all weights 0, or all weighted children at their
   maximum).
6. **Positions.** Along the flow, the first child starts at the shift; a child ends at `start + size`; the next child
   starts at that end plus `spacing * s`. The end of one child and the start of the next are the SAME number, so
   neighbours with no spacing share their edge bit for bit. A forward flow maps a position `u` to `box.min + u`, a
   backward flow to `box.max - u`.
7. **Cross axis.** The cross extent is, for `CrossAlign::stretch`, `X`, otherwise the child's `size` along the cross
   axis (or its content size), then clamped to the child's minimum and maximum. `stretch` with a clamp smaller than `X`
   sits at the start side (top; left in `ltr`, right in `rtl`). The other values: `center`; `left`, `right`, `start`,
   `end` for a VERTICAL stack (the cross axis is horizontal; `start`/`end` follow the direction); `top`, `bottom` for a
   HORIZONTAL stack. A value that names the other axis is `UiError::invalid_option` at validation.

Worked examples (horizontal stack, content box 300 x 100, scale 1; they are cases of `ui.stack`):

| Children (base, weight, maximum) | Result edges |
| --- | --- |
| `(0,1) (0,1) (0,1)` | `0, 100, 200, 300` |
| `(0,1) (0,2)` | `0, 100, 300` |
| `(50,1) (50,1)` | `0, 150, 300` (50 + 100 each) |
| `(0,1) (0,1, max 50) (0,1)` | `0, 125, 175, 300` (the capped child freezes at 50, 125 each for the others) |
| `(0,1,max 20) (0,1,max 40) (0,1)` | `0, 20, 60, 300` (caps taken one after the other, 240 for the last) |
| `(0,1) (0,3, max 100)` | `0, 200, 300` (level 75 would give 225 > 100: frozen) |
| `(0,1, min 120) (0,1) (0,1)` | `0, 180, 240, 300` (120 base + 60 each) |
| two weighted children, max 50 each, `center` | `100, 150, 200` (the 200 left over centred) |
| `(200,0) (200,0)` | `0, 200, 400` (overflow, no shrink) |
| three equal weights, spacing 10 | `0, 93.33, 103.33, 196.67, 206.67, 300`; snapped `0, 93, 103, 197, 207, 300` |

A stack may be a flow child of another stack and may be nested to any depth; each stack lays out its own flow children
in its own content box.

## Direction: start and end against left and right

The precedent is Asset's `BidiAlignment` (`left`, `center`, `right` physical; `start`, `end` logical, no hidden default).
In Ui:

- The root's `Direction` resolves `logical` forms; `HorizontalMode::physical` values never change with it.
- Anchors, offsets, an absolute position and a stack's padding are written in one of the two forms, per node
  (`horizontal`). A `logical` form in a right-to-left tree is mirrored inside the parent.
- A stack's main axis is written as `left_to_right` or `right_to_left` (physical) or `start_to_end` or `end_to_start`
  (logical). Its cross alignment of a vertical stack is `left`/`right` (physical) or `start`/`end` (logical).
- The outputs are always physical rectangles, so a renderer needs no knowledge of the direction.

Mirroring is relative to the PARENT's rectangle, not to the root (a logical child of a node at `[100, 500]` with start
offset 0 touches `500` in `rtl`). The text direction of a paragraph inside a node (Asset's bidi layout) is separate: the
node only reserves a rectangle.

## Content scale and pixel snapping

`LayoutOptions` has the required `content_scale` (finite, above 0) and `snap` (`SnapPolicy`).

- All logical inputs are multiplied by `content_scale` once, when they are used. Anchors are not scaled.
- `SnapPolicy::none`: the result is the exact value, rounded once to `float`.
- `SnapPolicy::edges`: every EDGE of every rectangle, in ROOT space, is rounded to a whole pixel with
  `floor(edge + 0.5)` (half up; `-0.5 -> 0`, `-1.5 -> -1`, `2.5 -> 3`), in binary64, and a size is the difference of two
  rounded edges, never a rounded size. Snapping is applied to the exact (unsnapped) layout, so rounding errors never
  accumulate down the tree. Because rounding is monotonic and two rectangles that share an edge share the number, siblings
  never gap or overlap, and a child's snapped rectangle is inside its parent's whenever the unsnapped one was. A sibling
  pair that shares the edge 4.5 gets `0..5` and `5..9`; five pixels split in halves give 3 and 2 (the physical
  left one gets the extra pixel in a tie, whatever the direction). `local_rect` is the difference of snapped corners.
  Snapped values must be inside +-2^24 (whole pixels are exact in `float` up to there); beyond it `value_overflow`.
- Property tested: over random trees, at scales 1, 1.25, 1.5 and 2, the neighbours of a stack share the edge exactly and
  every result agrees with the textbook reference.

## Clip metadata

A node's `clip_children` flag makes its rectangle a clip for all its descendants (axis-aligned rectangles only). The node
itself is clipped only by its ancestors, not by its own flag. Every result carries the EFFECTIVE clip:

| `clip_state` | Meaning |
| --- | --- |
| `unclipped` | No ancestor clips; `clip` is `{0,0,0,0}` and means nothing. |
| `clipped` | `clip` is the intersection, in root space, of the (snapped) rectangles of all strict ancestors with `clip_children`; it has a positive area. |
| `empty` | That intersection has no area (it is empty or only touches): nothing of the node or its descendants can be seen or hit. `clip` is `{0,0,0,0}`. |

`visible` is true when the node's rectangle has a positive area and is not `empty`-clipped and, when `clipped`, its
intersection with the clip has a positive area. A node outside its parent's clip is therefore hidden while its own
children (which inherit the same clip) are hidden too. Hit testing (#300) can use `rect` intersected with `clip`
directly; the rectangle itself is never cut.

## Content-sized nodes: the measure callback

A node with `content_sized` takes its size from the application (text, an image of known size, anything with an
intrinsic size). Ui does not know what it measures: the application passes a `MeasureView`, a NON-OWNING view of a
callable in the style of `asset::ShaperView` (`MeasureView::bind(callable)` binds a non-const lvalue, never owns it, is
cheap to copy, an unbound view is `measure_not_bound`):

```cpp
terreate::Result<Size2> operator()(const MeasureRequest &request);
// MeasureRequest { std::uint32_t node; bool width_constrained; float available_width_px; }
```

- It is asked "node N, available width W (or unconstrained) -> content size (width, height)", in PHYSICAL PIXELS. The
  width is physical because text is shaped and wrapped at a pixel size; the answer is physical too, so the size of a
  string at 1.5x is what the font gives at 1.5x, and is not scaled again.
- With `SnapPolicy::edges` the width is rounded DOWN to a whole pixel (`floor`), so a text that fits it also fits the
  snapped rectangle (a snapped width is `floor(w)` or `ceil(w)`).
- The contract is HEIGHT FOR WIDTH and must be deterministic: the same node and width give the same size, and
  measuring at the natural width (the width the unconstrained call reported) gives the natural height. Under that
  contract Ui may skip the second call when the final width equals the natural one.
- Which calls are made, per placement and axis:
  - Anchored, point-anchored on x: one unconstrained call for the natural size; the width is that, clamped to the
    node's minimum and maximum; when the clamp changed it, a second call at the clamped width gives the height. The
    height is the content height clamped, unless y is stretched (then it is the anchored extent).
  - Anchored, stretched on x: one call at the stretched (clamped) width; the height as above.
  - Absolute: as a point-anchored node (the `size` member is not read).
  - Flow in a horizontal stack: an unconstrained call for the base width; after the free space is distributed, a second
    call at the final width when it differs from the natural one, for the height.
  - Flow in a vertical stack: with `stretch`, one call at the stack's content width; otherwise an unconstrained call
    for the width and one at the final width when the clamp changed it. The height is the main size.
  - On a point axis the node's `offsets.max_*` are not read (the extent comes from the content).
- A node that is not content-sized is never measured. `NodeLayout::measured` and `content_size` hold the result of the
  LAST call for the node.
- An error returned by the callable is returned by `layout` unchanged (nothing partial). A negative, NaN or infinite
  size is `invalid_measure_result`. The callable must be thread-safe if the view is shared between threads; an exception
  propagates.

### The Asset bridge

The Asset-to-Ui bridge is NOT in Ui. It is the separate [Asset-Ui Integration](asset_ui.md) (#590, `Terreate::IntegrationAssetUi`,
Asset and Ui only) so that neither module depends on the other. Its `TextMeasurer` reads an application-owned table of borrowed shaped
texts keyed by node index, runs `asset::layoutLines` or `asset::layoutBidiLines` at the width the request carries (`kNoWrap` when
unconstrained, the paragraph direction from the Ui root direction through `singleParagraph`) and returns the widest line and the sum of the
line heights, so the contract above (physical pixels, floored width under snapping, height for width, measuring at the natural width gives
the natural height) holds by construction; `layoutMeasured` then gives the layout of the text at the width of the last request, the very layout the
callback measured (exactly, also under snapping). That is why the request is height-for-width, physical and floor-rounded under snapping. The bridge, not Ui, decides
whether it keeps calling `layoutLines`. Tests of Ui itself use a fake measurer (fixed character width, wrapping at the available width).

## Results, validation and the snapshot

```cpp
struct NodeLayout {
  Rect rect;            // root space, physical pixels, snapped as the options say
  Rect local_rect;      // parent-local space
  Rect clip;            // effective clip rectangle, valid when clip_state == clipped
  ClipState clip_state; // unclipped, clipped, empty
  bool visible;
  bool measured;
  Size2 content_size;   // the last measure answer, {0,0} when not measured
};
```

- `layout(nodes, options, measure)` returns `Result<std::vector<NodeLayout>>`: one result per node at the node's
  index, or an error and nothing else. It validates first, so no result is ever computed from an invalid tree.
- `validate(span<const Node>)`, `validate(const LayoutOptions &)` and `validate(span<const NodeLayout>)` are
  separate and public: the first two are what `layout` calls; the third checks a result array (finite, ordered, a
  consistent clip and visible flag, content size only when measured) for an application that stores or transmits
  results.
- `dump(span<const NodeLayout>)` is a human-readable deterministic text, one line per node, floats written shortest
  round-trip (`std::to_chars`, independent of the locale):

```text
ui layout: 3 nodes
#0 rect=[0,0,200,100] local=[0,0,200,100] clip=none visible
#1 rect=[10,20,40,60] local=[10,20,40,60] clip=none visible
#2 rect=[110,20,115,25] local=[100,0,105,5] clip=[10,20,40,60] hidden
```

- Determinism: for the same nodes, options and measure answers the results are bit-identical, run to run and thread to
  thread; the test pins a golden hash of the bits of a fixed 13-node tree in three configurations
  (`ui.scale`: left-to-right at 1.5 snapped, right-to-left at 1.5 snapped, right-to-left at 2 unsnapped).

## Errors and diagnostics

`UiError : std::uint8_t`, category name `terreate.ui` (`ui_error_category()`, `make_error_code(UiError)`; `UiError`
converts to `std::error_code`). Values start at 1 and are APPENDED only: never reordered, never reused. A `Result`
error carries the operation as context and a detail text that names the node (`node 5: ...`). There is no exception thrown by Ui itself
(an allocation failure and an exception of the measure callable still propagate) and no assertion in the validating functions, and a failed call returns nothing partial.

| Value | Number | Reported when |
| --- | --- | --- |
| `non_finite_input` | 1 | A read value is NaN or infinite (a `max_size` of `+infinity` is allowed). |
| `invalid_size` | 2 | A size, minimum, maximum, spacing, padding, weight or the root size is negative. |
| `invalid_range` | 3 | `min_size` is above `max_size` on an axis. |
| `invalid_scale` | 4 | `content_scale` is not above 0. |
| `invalid_option` | 5 | An enumeration is 0 or not a named value, a flow child has no stack parent, or a cross alignment names the main axis. |
| `invalid_parent` | 6 | The root has a parent, another node has none, or a parent index is not below the node's own (self parent, cycle, parent after child, outside the array). |
| `empty_tree` | 7 | The node array is empty. |
| `measure_not_bound` | 8 | A node is content-sized and the `MeasureView` is unbound. |
| `invalid_measure_result` | 9 | The measure callback returned a negative, NaN or infinite size. |
| `invalid_result` | 10 | `validate` of a result array found an inconsistency. |
| `too_many_nodes` | 11 | More nodes than a 32-bit index can name. |
| `value_overflow` | 12 | A computed coordinate does not fit in a `float`, or a snapped edge is outside +-2^24. |

The error of a measure callback keeps its own code and category.

## Numerics

Inputs are `float`; every computation is in binary64 (a `float` is exact in a `double`) and the result is rounded to
`float` ONCE, at the end (with snapping the roundings are to whole pixels first, which are exact). The only library
functions are `floor`, `fabs`, `isfinite` and comparisons, all exact. The target is built with `-ffp-contract=off`
(and its tests with the same option) so that `a * b + c` is never fused and the golden hashes do not depend on the
contraction default of the compiler; `-ffast-math` is never used. A weight of `0.001` next to a weight of `1000` is
fine (suffix sums, not subtraction, divide the free space); a comparison at an exact tie of the shares (`r_k` equal to
the level) freezes the child, which gives the same sizes as not freezing.

## Ownership, execution and configuration

Every value is a plain, copyable value; the only borrowed thing is the callable behind `MeasureView`, which the caller
keeps alive for the duration of `layout`. `layout` allocates its own scratch memory and the result vector, uses an
explicit forward pass instead of recursion (a tree 100000 deep is tested), and has no global state. It is linear in the
number of nodes plus `n log n` for the weighted stacks (a stack of 100000 flow children is tested).

Execution authority: the application decides when to call `layout`, on which thread, and what to do with the result. Ui
never starts, joins or waits for a thread, never caches between calls and never schedules an update. Independent calls
may run concurrently on application threads (the test runs the same tree on four threads and compares the results; it
is not a race-detector run); a node array that one thread modifies must not be read by another at the same time. There
is no requested/supported/effective configuration to negotiate: the options are explicit parameters, validated, and the
result is exactly what they say.

## Relations to other work

- #248 (parent): the UI area. #249: rendering of what Ui lays out is a Graphics concern.
- #300: hit testing and focus will read `rect`, `clip` and `clip_state` and need nothing else from Ui; scrolling will be an
  offset on a clipping node, added there.
- #359: accessibility will need the same tree and rectangles; it adds no layout input.
- #301 and #560: Asset's text shaping and bidi layout are the measure callback, through the [Asset-Ui Integration](asset_ui.md) (#590).
- Geometry: Ui does not depend on it. `Viewport` and `ScreenPoint` share the screen conventions above.

## Plan of #299

| Part | Content | Status |
| --- | --- | --- |
| 1 | The Ui module: node array, anchors, absolute and stack placement, minimum and maximum, direction, content scale and edge snapping, clip metadata, measure callback, result snapshot, validation, dump, tests, docs (this page) | this PR |
| 2 | The Asset-Ui Integration: `layoutLines` and `layoutBidiLines` as the measure callable ([Asset-Ui Integration](asset_ui.md), #590) | the PR of #590 |
| Later | Scroll offsets and hit testing (#300), accessibility (#359), per-node direction, per-node transform | not planned here |

## What is not covered

Wrapping, shrinking and a flex basis; a grid; anchored/absolute children inside a stack's padding; per-child margins in a
stack (use the stack's padding and spacing, or nest a node); more than one root; a per-node direction; a transform other
than a translation; scrolling; hit testing; any drawing; the Asset bridge (it is the Asset-Ui Integration, not Ui); a node that is "hidden" by the application (the
application leaves it out of the array or gives it size 0).

## Tests

`ui.nodes` (every error, validation, the options, the result validation, the dump, the callable view), `ui.anchors`
(hand-computed rectangles: fill, corner, centre, stretch with margins, nesting four levels, start/end against
left/right in both directions, minimum and maximum, absolute, clipping, scale 1, 1.25, 1.5 and 2 with snapping),
`ui.stack` (equal and unequal weights, minimum and maximum with redistribution, leftover alignment, spacing, padding,
the six directions, cross alignments, anchored/absolute children of a stack, nested stacks), `ui.measure` (a wrapping
fake measurer: natural, clamped, stretched, in rows and columns, the exact calls, physical widths at a scale, the error
paths) and `ui.scale` (3000 random flat trees against a slow quadratic reference of anchors, absolute and stacks, 1500
random nested trees with content-sized nodes for the properties (no gap or overlap between neighbours, snapped edges are
whole, minimum and maximum hold, the clip and visible flag recomputed by walking the ancestors, determinism), the golden
hashes, a chain 100000 deep and a stack of 100000 children, the thread statement). All link `Terreate::Ui` alone.
`cmake.component_matrix`, `cmake.package_smoke` and `cmake.include_boundary` cover the build, the installed package and
the include rules.

## Minimal explicit example

```cpp
#include <terreate/ui/layout.hpp>

using namespace terreate::ui;

// A column with a title, a body that takes the rest, and a footer; 8 units of padding.
Node root = makeAnchored(no_parent, HorizontalMode::logical, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
root.container = Container::stack;
root.stack = {StackDirection::top_to_bottom, MainAlign::start, 4.0F, {8, 8, 8, 8}};
const Node nodes[] = {
    root,
    makeFlow(0, HorizontalMode::logical, {0, 32}, 0.0F, CrossAlign::stretch), // title: 32 high
    makeFlow(0, HorizontalMode::logical, {0, 0}, 1.0F, CrossAlign::stretch),  // body: the rest
    makeFlow(0, HorizontalMode::logical, {0, 40}, 0.0F, CrossAlign::stretch), // footer: 40 high
};
// A 300 x 480 pixel framebuffer, left to right, 1.5 pixels per logical unit, whole-pixel edges.
const auto result = layout(nodes, {{300.0F, 480.0F}, Direction::ltr, 1.5F, SnapPolicy::edges}, {});
// result->at(2).rect is the body in root space: [12, 66, 288, 402].
```
