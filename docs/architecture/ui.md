# Ui: layout tree, positioning and interaction contract (#299, #300)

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
| Scroll STATE, scrollbars, keyboard scrolling, kinetic inertia, overscroll bounce, scroll animation | The application. Ui translates the content by offsets it is given and turns wheel and drag input into offset events ("Scrolling", #300 part 2); it keeps no offset. |
| Reading raw Platform events | The [Platform-Ui Integration](platform_ui.md). Ui defines its own input events and includes no Platform header. |
| What a focused node or a clicked node DOES | The application. Ui delivers events to node indices and infers no widget meaning. |
| Accessibility | #359: the semantic tree and snapshot are in "Accessibility (#359)"; the OS connection is part 2. |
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
  `HorizontalMode`, `Container`, `StackDirection`, `MainAlign`, `CrossAlign`, `Direction`, `SnapPolicy`, `ScrollAxes`).
  The `makeAnchored`, `makeAbsolute` and `makeFlow` helpers set the members they do not take to neutral values (no
  container, no clip, not content-sized, minimum 0, maximum unbounded, not a scroll container) and take the rest as arguments.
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
| `scroll` | all (#300 part 2) | `ScrollAxes`: `none`, or the axes on which the node's content scrolls (see "Scrolling"). A scroll container needs `clip_children`. |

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
children (which inherit the same clip) are hidden too. Hit testing (see "Interaction") uses `rect` intersected with `clip`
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
  ScrollInfo scroll;    // (#300 part 2) a scroll container's content size, max offset, effective offset; else zero
};
```

- `layout(nodes, options, measure)` (and, with scroll containers, `layout(nodes, options, scroll_offsets, measure)`, see
  "Scrolling") returns `Result<std::vector<NodeLayout>>`: one result per node at the node's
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

## Interaction (#300 part 1)

Interaction is hit testing, pointer hover, press, click and capture, keyboard focus, Tab navigation and the forwarding of
keys and text, all as PURE functions over values the application owns. It is in the same module (`Terreate::Ui`, headers
`input.hpp` and `interaction.hpp`), still depends on Core only, and is testable with no window, no GPU and no rendering.
Scrolling (wheel, drag, `scrollIntoView`) is the second part of #300 and has its own section, "Scrolling". Ui does not infer what a node MEANS: a node is a rectangle with
flags, an event goes to a node index, and what a button or a text field does with it is the application's.

```cpp
InteractionState state;                    // the application owns it: one per input context (a window)
std::vector<InteractionEvent> out;         // the application owns it and clears it when it wants
InteractionView view{nodes, results, flags}; // the node array, layout(...) results, one NodeInteraction per node
auto ok = processEvent(state, view, options, PointerMoved{{x_px, y_px}}, out);
// ... then read `out` and `state`
```

### Input events

Ui defines its OWN small input vocabulary (`InputEvent`, a `std::variant`); it knows nothing of GLFW, Platform or a
device module. Positions are PHYSICAL PIXELS in root space, the space of the layout results (see "Units and DPI"). The
conversion from raw Platform events is the [Platform-Ui Integration](platform_ui.md).

| Event | Meaning |
| --- | --- |
| `PointerMoved{position}` | The pointer is at `position`. |
| `PointerEntered` | The pointer entered the window. It carries no position, so Ui ignores it (hover begins with the next `PointerMoved`); it exists so that an Integration does not have to drop it. |
| `PointerLeft` | The pointer left the window: the hover ends, a pressed button is cancelled, the pointer becomes unknown. |
| `ButtonPressed{button, modifiers}`, `ButtonReleased{...}` | A button changed at the LAST KNOWN pointer position. `Button` is `{primary, secondary, tertiary, other + index}`; the index is 0 unless `other`, so two buttons are equal exactly when `==`. |
| `KeyEvent{key, action, modifiers, key_code, scancode, raw_modifiers}` | `key` is the one thing Ui interprets: `UiKey::tab` (navigation). Everything else is `UiKey::other`; `key_code`, `scancode` and `raw_modifiers` are opaque plain integers that go to the focused node's owner unchanged (they are NOT a copy of GLFW's key enumeration). |
| `TextInput{code_point}` | One Unicode scalar value, to the focused node. Committed text only; no preedit (see "Text input" in [Platform Runtime](platform_runtime.md#text-input-601-298)). |
| `WindowFocusChanged{focused}` | Losing the window focus cancels a pressed button and ends a drag. |
| `Scrolled{delta, unit}` | (part 2, appended to the variant) A wheel or scroll gesture at the last known pointer position: `delta` is the movement of the view in screen directions in `pixels` or `lines`. See "Scrolling". |

### Units and DPI

All Ui coordinates are physical pixels. Hit testing takes physical pixel points; Ui never multiplies by a content scale.
`point` and rectangles use the convention of `ui.md` ("Conventions") and Geometry's `ScreenPoint`: integer coordinates are
pixel CORNERS and the centre of the pixel in column `i`, row `j` is `(i + 0.5, j + 0.5)`. A source that reports window
(screen) coordinates, as GLFW does, must convert them first; the Platform-Ui Integration does and documents how.

### Node flags

The application keeps one `NodeInteraction` per node in a SEPARATE array of the node count (the layout node array is not
changed) and passes the node array (read only for `parent`), the layout results and the flags together as an
`InteractionView`; the three must have the same length (`interaction_size_mismatch`).

| Flag | Meaning |
| --- | --- |
| `hit_testable` | The node can be the target of a pointer hit: hover, press, click. |
| `blocks_input` | A hit inside the node's visible area is swallowed even if the node is not `hit_testable`: nodes below get none (a scrim, a modal backdrop). Redundant on a hit-testable node. |
| `focusable` | The node can take the keyboard focus. |
| `enabled` | `false`: the node still SWALLOWS hits as the two flags above say, but it is never a target, gets no hover/press/click/focus event, is skipped by Tab and receives no forwarded key or text. Not inherited: a disabled parent does not disable its children; the application sets each flag. |

The smallest honest meaning of "disabled": it takes part in the geometry of blocking (a disabled button on top does not let a
click fall through to what is under it) and in nothing else. A node that is disabled and neither `hit_testable` nor
`blocks_input` is simply transparent. `inert_node`, `pointer_node` and `focusable_node` are ready-made values.

### Hit order and the visible area

`hitTest(layout, flags, point)` returns `HitResult{node, target}`:

- ORDER IS ARRAY ORDER: a LATER node is ABOVE an earlier one. So a child is above its parent and a later sibling above an
  earlier sibling. This is the array, not the tree: a child that comes late in the array is above a sibling of its
  parent that comes earlier. An application that draws in pre-order and wants hit order to match keeps the children of a
  node contiguous.
- The visible area of a node is `rect` intersected with `clip` (`rect` alone when `unclipped`; nothing when `empty`).
  Rectangles are HALF-OPEN, `[min, max)` on both axes: a point on the shared edge of two neighbours belongs to the one
  on the max side, and the max edge itself is outside.
- The winner is the topmost node among those that are `hit_testable` or `blocks_input` and whose visible area contains the
  point. `node` is the winner (or `no_node`); `target` is the winner when it is `hit_testable` and `enabled`, else `no_node`
  (swallowed by a disabled node or a pure blocker).
- Events go to `target` only. There is no bubbling; `focus on press` is the one place where an ancestor is looked at.
- Complexity: a linear backward scan that stops at the first hit, O(n) per call, no allocation, no acceleration
  structure. `processEvent` additionally validates the view in O(n) and, for Tab, builds the pre-order in O(n).

### The state

`InteractionState` is a plain value the application owns and passes to every call; the default value is the valid initial
state. Indices are positions in the node array; `no_node` is "none".

| Member | Meaning |
| --- | --- |
| `hovered` | The node under the pointer (the hit TARGET). |
| `pressed`, `pressed_button` | The node and button of the ACTIVE press. At most ONE press is active: a second button pressed meanwhile, and its release, are ignored (no chords in this part). |
| `captured` | `pressed` while the press is active under `CapturePolicy::automatic_while_pressed`, else none. |
| `focused` | The node with the keyboard focus. The application owns it and may set it with `setFocus`. |
| `pointer`, `pointer_known` | The last pointer position; unknown until the first `PointerMoved` and after `PointerLeft`. |
| `press_position`, `dragged`, `drag_button`, `drag_pointer`, `drag_offset` | (part 2) Where the active press began, and the scroll container being dragged (`no_node` when none) with its button, the pointer and the offset (logical) at the drag start. A drag and a press are never active together. See "Scrolling". |

The state is validated before every call: indices are `no_node` or below the node count (`node_out_of_range`), a pressed
node has a valid button and a known pointer, a captured node is the pressed one (`invalid_state`).

### Options

`InteractionOptions` has five REQUIRED members; 0 is invalid (`invalid_event` for the three enumerations, `invalid_scroll_option`
for the two numbers added by part 2), there are no defaults. A value of `InteractionOptions` written with only the first three
members (part 1) now has `lines_to_pixels` and `drag_threshold` 0 and is refused.

| Member | Values |
| --- | --- |
| `capture` | `none`: the release goes to what is under the pointer. `automatic_while_pressed`: a press captures the pointer for the pressed node; the release always ends on it. |
| `focus_on_press` | `never`, or `primary_press`: a primary press focuses the nearest focusable and enabled ancestor-or-self of the target (nested focusable nodes: the innermost wins); a primary press on nothing, or on a node without such an ancestor, CLEARS the focus. A press swallowed by a disabled node or a blocker leaves the focus alone. Other buttons never change the focus. |
| `tab_wrap` | `wrap`: Tab at the last focusable node goes to the first (Shift+Tab the reverse). `stop`: the focus stays at the ends. |
| `lines_to_pixels` | (part 2) Physical pixels in one line of a `Scrolled` event with `ScrollUnit::lines`; finite and above 0. |
| `drag_threshold` | (part 2) Physical pixels the pointer must move from the press position, strictly more than which, before the press becomes a scroll drag; finite and above 0. |

### Output events

`processEvent` APPENDS to a caller-provided `std::vector<InteractionEvent>`; it never reads, clears or reorders it. An event
is a flat value with a `kind`, the target `node` and the members that kind reads.

| Kind | Delivered to | When |
| --- | --- | --- |
| `hover_enter`, `hover_leave` | the target | The node under the pointer changed (leave before enter). Also after a relayout (see `revalidate`). |
| `pointer_down` | the target | A press on a target. |
| `pointer_moved` | the pressed node | The pointer moved while a button is down (a drag). Plain hover moves produce only hover events. |
| `capture_began` | the pressed node | After `pointer_down`, when the policy captures. |
| `pointer_up` | with capture: the captured node; without: the node under the pointer, if any | The active button was released. |
| `click` | the pressed node | The active button was released while the pointer is over the pressed node (the node under the pointer at the release is the one pressed; with capture, outside means no click though `pointer_up` still arrives). |
| `cancelled` | the pressed node | The press ended without a `pointer_up` on it: the pointer left the window (`pointer_left`), the window lost focus (`window_focus_lost`), the button was released elsewhere without capture (`released_elsewhere`), the node was disabled or removed (`invalidated`), or the press became a scroll drag (`became_drag`, part 2). |
| `capture_ended` | the captured node | After `pointer_up`/`click` or `cancelled`. |
| `focus_lost`, `focus_gained` | the nodes | Focus changed, with a `FocusReason`: `pointer`, `navigation_next`, `navigation_previous`, `programmatic`, `invalidated`. `focus_lost` comes first. |
| `key_forwarded` | the focused node | Any key other than Tab, with its opaque values; also release and repeat. Only when a node is focused and enabled. |
| `text_forwarded` | the focused node | A code point, under the same rule. |
| `scroll_changed` | the scroll container | (part 2) The effective offset changed by a wheel or a drag: `scroll_offset` (logical, both axes), `scroll_delta`. |
| `drag_started`, `drag_ended` | the scroll container | (part 2) A press became a drag; the drag ended. |

Every `pointer_down` of a node is later followed by exactly one `pointer_up` or `cancelled` of the same node (the one exception: `revalidate` drops a press whose node no longer exists, with no event, as for any vanished node; the press is
paired), and every `capture_began` by one `capture_ended`. Sequences of one input, in order:

- press: (hover change), `pointer_down`, `capture_began`, (`focus_lost`, `focus_gained` with `pointer`);
- release: (hover change), then with capture `pointer_up`, (`click`), `capture_ended`; without capture (`cancelled
  released_elsewhere` when the pointer is not over the pressed node), (`pointer_up` on the node under the pointer), (`click`);
- leave: `hover_leave`, `cancelled`, (`capture_ended`), (`drag_ended`);
- a move that turns a press into a scroll drag (part 2): (hover change), `cancelled` (`became_drag`), (`capture_ended`),
  `drag_started`; later moves give `scroll_changed`, the release `drag_ended` (see "Scrolling").

A press and a release first bring the hover to what is under the LAST KNOWN pointer position in the CURRENT layout, so a node
that moved under a still pointer is the one pressed. A press or release while the pointer is unknown is ignored. A press
that hits nothing, a disabled node or a blocker emits nothing and starts no press (apart from the focus rule above).

### Focus

The owner of the keyboard focus is `InteractionState::focused`, a value the application owns. Focus changes by a press
(`FocusOnPress`), by Tab and Shift+Tab (`processEvent` with `UiKey::tab`, a press or a repeat; the release is consumed
and Tab is never forwarded), by `setFocus` (the application) and is dropped by `revalidate`.

- `setFocus(state, view, node, reason, out)`: node must be focusable and enabled (`not_focusable`) or `no_node` (clear). The
  same node emits nothing.
- `focusNext` / `focusPrevious` (`view`, `TabWrap`): the same step Tab takes.
- FOCUS ORDER: depth-first PRE-ORDER of the tree, children of a node in array order, computed from the parent array in O(n).
  That is NOT array order when the children of a node are not contiguous: with the array `[0 root, 1 A, 2 B, 3 child of
  A, 4 child of B, 5 child of A]` the order is `0 1 3 5 2 4`, and Tab visits `1 3 5 2 4`. `focusOrder(view)` returns the
  focusable and enabled nodes in that order. Geometry, visibility and clipping are NOT consulted: a node the application
  does not want reachable is not marked `focusable`.
- From no focus, Tab goes to the first and Shift+Tab to the last. From a node that is no longer focusable (the application
  has not called `revalidate` yet), Tab continues from that node's position in the order.
- A node that is focused but disabled receives no forwarded key or text until the application calls `revalidate`.
- Losing the window focus (`WindowFocusChanged{false}`) cancels a press but KEEPS `focused`: which node has the keyboard
  focus is the application's state, the window focus only decides whether keys arrive.

### Capture

With `CapturePolicy::automatic_while_pressed` the press captures the pointer for the pressed node, from `capture_began` to
`capture_ended`. Its lifetime is exactly the press: it ends at the release (`pointer_up` still goes to the captured node,
wherever the pointer is; `click` only if the pointer is over it), at a cancel, or at a `revalidate` that invalidates the
node. Capture routes the RELEASE; hover keeps following the real hit target, and `pointer_moved` goes to the pressed node
with or without capture. A pointer that LEAVES THE WINDOW cancels the press even with capture (a decision to be reviewed:
platforms that keep delivering events during a grab could instead keep the capture alive).

### `revalidate`

After the application relayouts or changes flags it calls `revalidate(state, view, out)` BEFORE the next `processEvent` (a
state with an index at or beyond the node count is `node_out_of_range` there). In this order: indices at or beyond the node
count are dropped silently (a vanished node gets no event); a press whose node is no longer `hit_testable` and `enabled` is
cancelled (`invalidated`, then `capture_ended`); a drag whose container no longer exists is dropped silently and one whose node is no longer a scroll container ends (`drag_ended`); hover is recomputed at the last pointer position; focus is dropped
(`focus_lost`, `invalidated`) when the focused node is no longer focusable and enabled. Node identity is the index: when
nodes are inserted or removed in the middle the application remaps or resets the state itself (`InteractionState{}`).

### Errors, strong guarantee, execution

New `UiError` values 13 to 18 are appended (see "Errors and diagnostics"). A view or state that is not valid is refused before anything is
written; the errors of the node array that apply to a view (`empty_tree`, `invalid_parent`, `too_many_nodes`) are reported as they are.

`processEvent`, `setFocus`, `focusNext`, `focusPrevious` and `revalidate` have the STRONG GUARANTEE: they work on a copy of the
state and a local event list and commit both at the end (the output storage is reserved before anything is appended), so
a failure (an error or an allocation failure) leaves the state and the output as they were; nothing partial is ever
written. There is no callback, no global state and no thread: the application decides when and on which thread to call, and
what to do with the events. Two states never interact; calls on different states and the same read-only arrays may run on
different threads, and the arrays must not be modified by another thread meanwhile.

## Scrolling (#300 part 2)

Scrolling is a layout feature and an interaction feature, and Ui owns no scroll state in either. A node becomes a SCROLL
CONTAINER through a new required member, `Node::scroll` (`ScrollAxes`: `none`, `horizontal`, `vertical`, `both`). The
APPLICATION owns the scroll offsets, an array of `ScrollOffset { float x, y; }` PARALLEL to the node array, and passes it
to the layout, which translates the container's content by it and reports what it did. Wheel and drag input do not
change anything: `processEvent` appends `scroll_changed` events with the new offsets, the application stores them and lays
out again (`layout` with the new array, then `revalidate`). Hit testing and clipping need no change: they read the results
of the scrolled layout, in which a child scrolled out of the viewport is outside the container's clip.

```cpp
std::vector<ScrollOffset> offsets(nodes.size(), ScrollOffset{0, 0});   // the application's state, parallel to nodes
auto results = layout(nodes, layout_options, offsets, measure);         // translates the content, clamps, reports
InteractionView view{nodes, *results, flags, offsets};                  // the same offsets for the interaction
processEvent(state, view, options, Scrolled{{0, 1}, ScrollUnit::lines}, events);
for (const auto &e : events)                                            // apply: store the new offset ...
  if (e.kind == InteractionEventKind::scroll_changed)
    offsets[e.node] = {e.scroll_offset.x, e.scroll_offset.y};
results = layout(nodes, layout_options, offsets, measure);              // ... and lay out again
revalidate(state, InteractionView{nodes, *results, flags, offsets}, events);
```

### The node property

`Node::scroll` is read for every node (the root included) and is REQUIRED: 0 is `UiError::invalid_scroll_axes`. The
`makeAnchored`, `makeAbsolute` and `makeFlow` helpers set `ScrollAxes::none` (the neutral value, like `Container::none`),
so every existing tree is unchanged. `makeScrollContainer(node, axes)` sets `scroll` and `clip_children` on a node you
built. A node that is written by hand, member by member, must now name `scroll` (the member is appended last, so the
aggregate order of the other members is the same).

A scroll container MUST clip its children: `clip_children == false` on a container is `UiError::scroll_without_clip`.
The rule is explicit (the library does not set the flag for you) because "no hidden defaults" is the convention of this
module, and because content that is scrolled out of the viewport and still drawn or hit would be a bug in every case. An
axis that the container does not scroll is not scrolled at all: its offset entry is ignored, its max offset is 0.

### The offsets input

`layout(nodes, options, scroll_offsets, measure)` takes `std::span<const ScrollOffset>` as a REQUIRED input.

- It has one entry per node, at the node's index, or it is EMPTY and no node is a scroll container. A scroll container with
  an empty array, or an array of another length, is `UiError::scroll_offsets_mismatch`. Only the entries of scroll
  containers are read (and validated finite, `non_finite_scroll`); the entries of every other node may hold anything.
- The three-argument `layout(nodes, options, measure)` is exactly the four-argument form with an empty array: it keeps
  working for every tree without scroll containers and refuses one with a container.
- Offsets are in LOGICAL units, like every length the application gives Ui; the layout multiplies by `content_scale`.
  `x` is measured from the START edge (see "rtl" below), `y` from the top; both grow towards the end of the content. `(0, 0)`
  shows the start of the content.

### Content size, clamping and the results

For each scroll container, in the container's own unscrolled frame and in physical pixels:

- The CONTENT SIZE is the extent that the container's DIRECT children reach from the container's own start edge: on the
  vertical axis `max(child.max.y) - container.min.y` (at least 0), on the horizontal axis `max(child.max.x) -
  container.min.x` (in rtl `container.max.x - min(child.min.x)`). EVERY child counts, whatever its placement (anchored,
  absolute or flow), also a child with no area and a child that is itself hidden or clipped. Descendants of a child do not
  count (a child that overflows into its own children is the application's to size); a child that starts before the start
  edge does not extend the content at the start (that part cannot be reached, offsets are never negative). A STACK
  container adds its END padding on each axis (bottom, and the end side horizontally: the start padding is already in the
  children's positions), so the last child can be scrolled clear of the edge. A container without children has content size
  0. The content size is NOT floored to the viewport: it may be smaller.
- `max_offset` is `max(content_size - viewport, 0)` per scrolled axis, in physical pixels; 0 on an axis that is not scrolled.
- The REQUESTED offset (logical, from the array) times `content_scale` is CLAMPED to `[0, max_offset]` per axis. The
  EFFECTIVE offset is reported in `NodeLayout::scroll` in both forms: `offset_px` (physical, what was applied) and `offset`
  (logical: `offset_px / content_scale` rounded to `float`, the value the application stores back). Storing it back and
  laying out again gives bit-identical results (the test checks this at scales 0.75 to 3).
- All of the container's children and all their descendants are translated by `-offset_px` (vertically, and horizontally in
  ltr; in rtl by `+offset_px` horizontally: see below). The container itself does not move and keeps its own clip state; the
  children are clipped by the container's rectangle (a scroll container is a clipping node, as
  required), so `visible`, `clip_state` and hit testing work on the scrolled rectangles unchanged. Nested containers: the
  inner container is a child of the outer one, so it moves with it; its content size and max offset are measured in its own
  frame and do not depend on the outer offset.
- Snapping: the translation is applied BEFORE the edges are snapped, so two edges that were shared before scrolling are still
  shared after (neighbouring rows never gap or overlap at any offset), and a scrolled edge is `floor(edge - offset + 0.5)`. The
  content size and max offset are of the UNSNAPPED geometry (the rounding of a snapped edge is within 1 pixel of it).
- The results: `NodeLayout::scroll` is a `ScrollInfo { container, reversed_x, content_scale, content_size, max_offset,
  offset_px, offset }`, all zero for a node that is not a container. `reversed_x` is `true` in `Direction::rtl`.
  `validate(results)` checks it (zero for a non-container; finite, not negative and not above the maximum for a container).
  `dump` appends ` scroll[content=WxH max=(x,y) offset=(x,y)]` to a container's line and leaves every other line as it was.
  The existing golden hashes of trees without scroll containers are unchanged (the test suite still pins them).

### Direction (rtl)

The horizontal scroll origin is the START edge of the root's direction: the left edge in `ltr`, the RIGHT edge in `rtl`. The
choice is by the root's `Direction` alone, not by the container's `HorizontalMode`. Offset 0 shows the start of the content
(for text and lists in rtl, the right side); a positive x offset reveals content towards the end (the left in rtl), by moving
the content to the right in rtl and to the left in ltr. The content size and `max_offset` are measured from the start edge,
so content that sticks out beyond the container's left edge in rtl is reachable, and content beyond the right edge is not.

### Wheel input

`Scrolled { Vec2 delta; ScrollUnit unit; }` is an input event (appended to the `InputEvent` variant). `delta` is the
movement of the VIEW in SCREEN directions: `delta.y > 0` moves the view down (the content up; "scroll down"), `delta.x > 0`
moves it right; the signs do not depend on `Direction` (in rtl the library flips the x offset itself). A GLFW wheel `y > 0`
(away from the user, "scroll up") is therefore `delta.y < 0`; the Platform-Ui Integration does this conversion.

Units: `ScrollUnit::pixels` is PHYSICAL pixels (a trackpad, or an application that scrolls by an exact amount);
`ScrollUnit::lines` is wheel notches, converted with `InteractionOptions::lines_to_pixels` (physical pixels per line, finite
and above 0, REQUIRED; the application picks it, for instance three text lines). Both are converted to physical pixels and
then to logical offset units with the container's `content_scale`, which the layout results carry.

Routing, per `Scrolled` event:

1. The wheel needs a known pointer position (`pointer_known`), and is ignored during a drag. The container under the pointer is the
   scroll container with the highest array index whose visible area (rectangle intersected with clip, half-open) contains the
   pointer and that is not hidden by a node above it: a `hit_testable` or `blocks_input` node that swallows the hit (the topmost
   one at the pointer, as `hitTest` finds it) hides every node below it except its own ancestors. Containers themselves need no
   flag: a container that is `inert_node` still scrolls.
2. The ancestors that are scroll containers form the CHAIN, innermost first. The two axes are routed INDEPENDENTLY: a
   diagonal delta is split, each non-zero component goes to the first container of the chain that scrolls that axis AND can
   move in that direction (its clamped offset plus the delta changes the clamped value). A container already at its end in
   the direction of the wheel is skipped, so the wheel CHAINS to the next outer container; if none can move, that component
   does nothing. A component that is larger than the remaining range is clamped and the rest is dropped (it does not spill
   over to the outer container in the same event).
3. One `scroll_changed` is appended per container that moves, in the order of the chain (the same container taking both axes
   gets one event). It never has a zero delta.

### Drag input

A press of the PRIMARY button (other buttons never drag) on a node inside a scroll container (the node itself may be the
container; the container or its content must be `hit_testable`, because a drag needs a press) becomes a DRAG when the pointer
has moved strictly more than `InteractionOptions::drag_threshold` (physical pixels, finite and above 0, REQUIRED) from the
press position, in a direction a container can follow. At that moment, in this order:

1. the container is chosen: the innermost ancestor-or-self scroll container of the pressed node whose offset can move in the
   dragged direction (content follows the pointer: moving the pointer up scrolls down). A container at its end in that
   direction is skipped and the next outer one is tried. If none can move, nothing happens: the press goes on as a press
   (`pointer_moved` events, a click on release), and the test is repeated at every further move, so reversing the direction can
   start the drag later;
2. the press is cancelled: `cancelled` with `CancelReason::became_drag` for the pressed node (then `capture_ended` when the
   press captured the pointer): the press is paired as `pointer_down` followed by `cancelled`, never by `pointer_up` or `click`;
3. `drag_started` for the container is appended (button and position as for a press).

The drag then follows the pointer: every `PointerMoved` appends a `scroll_changed` for the container when its effective offset
changes. The position is ABSOLUTE from the drag start (the pointer and offset of the moment the threshold was passed; the
content does not jump by the threshold): `offset = origin_offset - (pointer - origin_pointer)` per scrolled axis (mirrored in x
in rtl), clamped to `[0, max_offset]`, so pulling past an end and back follows the pointer, and the result does not depend on
whether the application has applied the earlier events yet. Below the threshold nothing changes: a press and a small move
and a release is still a `click`. The drag ends with the release of its button (`drag_ended`, no `pointer_up`, no `click`),
when the pointer leaves the window, when the window loses the focus, or when `revalidate` finds that the node is not a scroll
container any more; every `drag_started` is paired with exactly one `drag_ended` (a container that no longer exists is
dropped silently, as any vanished node). During a drag a further press or release of another button is ignored, hover
continues to follow the pointer, and the wheel does nothing. Inertia, overscroll and any animation are NOT included: the
application owns time.

### Events

`processEvent` reads the container's maximum, scale and axes from the layout results and the CURRENT offsets from
`InteractionView::scroll_offsets`, and appends events; it never writes the offsets (the application stores them and lays out
again). Each is a value of `InteractionEvent`:

| Kind | Delivered to | Members |
| --- | --- | --- |
| `scroll_changed` | the scroll container | `scroll_offset`: the new EFFECTIVE offset, logical units, both axes; `scroll_delta`: new minus old, per axis (the old offset is the stored one clamped to the container's range). Never zero. |
| `drag_started`, `drag_ended` | the scroll container | `button`, `position` (the pointer). |
| `cancelled` | the pressed node | `cancel_reason == became_drag` when the press became a drag. |

`InteractionState` gains `press_position` (where the press began), `dragged`, `drag_button`, `drag_pointer` and `drag_offset`
(all with defaults, so a default state is still the valid initial state). The dump of the new events is `scroll_changed
node=1 offset=(0,40) delta=(0,40)`, `drag_started node=1 button=primary at=(50,40)`, `drag_ended ...`, and `cancelled ... reason=became_drag`.

### scrollIntoView

`scrollIntoView(nodes, results, offsets, container, target, options) -> Result<ScrollOffset>` returns the offset of `container`
that brings `target` (a strict descendant) into the container's viewport. It is a pure function of the layout results and the
current offsets and is NOT called by Ui, in particular not when the focus moves: an application that wants the focused node to
be visible calls it after a `focus_gained` event and then stores the offset and lays out again. Per axis it moves as little as
possible: a target already inside the viewport (less `ScrollIntoViewOptions::margin`, logical units, 0 or more, REQUIRED; a margin that leaves no room, twice it at or above the viewport size, is ignored on that axis) keeps
the offset; a target before the viewport is aligned to the start edge, one after it to the end edge; a target LARGER than the
viewport aligns its nearest edge (the start edge on a tie). The result is clamped to the container's range. The target is
positioned with the CURRENT offsets, so offsets that have been applied since the last layout are accounted for. The target's
`rect` is used, not its clip. `scrollIntoViewChain(nodes, results, offsets, target, options)` does the same for every scroll
container that is an ancestor of the target and returns the offsets that change, from the OUTERMOST to the INNERMOST (the
containers are solved innermost first, each seeing the target where the inner ones have moved it).

### Errors

Appended `UiError` values 19 to 25 (see "Errors and diagnostics"): `scroll_offsets_mismatch`, `non_finite_scroll`,
`scroll_without_clip`, `invalid_scroll_axes`, `invalid_scroll_option`, `not_scroll_container` and `invalid_scroll_target`. A
`Scrolled` event with a unit that is not named is `invalid_event`. All validation happens before anything is written, and
`processEvent` keeps its STRONG GUARANTEE (no partial output, the state unchanged on failure). The view check also requires
the layout results to agree with the nodes about which nodes are scroll containers, and the scroll state of each container
result to be usable (finite `content_scale` above 0, finite `max_offset` not negative) (`invalid_result`); `scrollIntoView`
and `scrollIntoViewChain` make the same checks.

### Not included

Scrollbars (drawing or dragging a bar), keyboard scrolling (PageUp, PageDown, arrows, Home, End), kinetic inertia, overscroll
bounce, smooth-scroll animation, and a modifier that swaps the wheel axes: none of them needs library state, and the
application owns time and input policy. A wheel event of the application's own (pixels from a precise device) is the same
`Scrolled` event with `ScrollUnit::pixels`.

## Accessibility (#359)

Part 1 of #359 lets the application tell an assistive technology (a screen reader) what its interface means, and joins that
with the layout and the focus into one plain-data snapshot. It does not connect to any operating system API: that is part 2.
The header is `<terreate/ui/semantics.hpp>`; it adds to Ui, depends on Core only and changes no existing declaration.

### The semantic tree

The application builds its OWN array of `SemanticNode`, in parent-before-child order like the node array (`parent` is
`no_parent` or an earlier index). It is not the visual tree and need not have its shape: an element names the Ui node it
describes with `ui_node`, or `no_node` for an element without a visual node (a group, a virtual item). Several elements may
name one node; a node may have no element (decoration, a plain box). An element has a required `SemanticRole` (`group`, `text`,
`button`, `check_box`, `radio_button`, `text_field`, `slider`, `scroll_area`, `list`, `list_item`, `tab_list`, `tab`, `image`,
`link`; 0 is invalid), a `name`, `description` and `value` (UTF-8, not read by Ui), `checked` (`not_applicable`, `unchecked`,
`checked`, `mixed`), `expanded` (`not_applicable`, `collapsed`, `expanded`), `selected`, `read_only`, an optional `range`
(`min`, `max`, `current`, `step`), an optional `text_selection` (byte offsets `anchor` and `focus` into `value`) and, for an
element without `ui_node`, optional `bounds`.

`validate(semantics, ui_node_count)` checks the parent order (`invalid_semantics`), `ui_node` below the node count
(`node_out_of_range`), named enumerations, `min <= current <= max` (finite, `step` not negative), selections inside `value`
and finite `bounds`. `UiError::invalid_semantics` was appended at the end of the enumeration.

### The snapshot

`buildAccessibilitySnapshot(semantics, view, state)` is a pure function that validates its inputs and returns an owned
`AccessibilitySnapshot` (`std::vector`, `std::string`, `operator==`): one `AccessibilityNode` per element, in the same order
with the same parents, with the application's facts copied and these added:

- `bounds`: with a `ui_node`, the node's `rect` (root space, physical pixels; the layout has already applied scrolling)
  intersected with its `clip`; `std::nullopt` when nothing is visible (not `visible`, an empty clip, or an empty intersection).
  Without a `ui_node`, the application's `bounds`.
- `focused`: true for the elements whose `ui_node` is `state.focused`.
- `focusable` and `enabled`: from `NodeInteraction` for an element with a node; `false` and `true` for one without.
- `focus_order` (for the whole snapshot): `focusOrder(view)` with each Ui node replaced by the index of the first element that
  names it; nodes no element names are left out.

The snapshot is built when the application asks for it: Ui keeps nothing and owns no event loop for assistive technology.

### What Ui does not guess

Ui never derives a role, a name or a state from the looks of a node (a button is not recognised by its shape or by being
focusable), never forces the semantic tree onto the visual tree, never reads text out of a node, and links no Platform or
operating system code: an application that does not use accessibility gets no dependency from it.

### The adapter boundary (#359 part 2)

Part 2 fixes, as types and pure functions in `semantics.hpp`, where a future operating system adapter (AT-SPI, UI Automation,
NSAccessibility) connects. It adds no OS API, no virtual adapter interface and no callback registration; Ui has no event loop.

- Changes, Terreate to OS: `diffAccessibilitySnapshots(before, after)` returns `AccessibilityChange{kind, index}` values
  (`structure_changed`, `focus_changed`, `name_changed`, `value_changed`, `state_changed` for checked, expanded, selected,
  read_only or enabled, `bounds_changed`, `text_selection_changed`). Order: if the element count or any `parent` differs, ONE
  `structure_changed` (index of the first differing element, or the shorter length) and nothing else, as indices no longer
  correspond. Otherwise ascending element index and, within an element, focus, name, value, state, bounds, text selection.
  `bounds` is compared exactly (no tolerance). Equal snapshots give an empty list.
- Requests, OS to application: `AccessibilityAction{kind, element, value, selection}` with kinds `focus`, `activate`,
  `set_value`, `increment`, `decrement`, `scroll_into_view`, `set_text_selection`; `element` is an index of the semantic tree.
- `applyAccessibilityAction(action, semantics, state, view, options, out_events)` runs only what Ui can: `focus` calls
  `setFocus` on the element's `ui_node` with `FocusReason::programmatic` (the existing reason for a `setFocus` by the
  application; no enumerator was added), `scroll_into_view` returns `scrollIntoViewChain` of the `ui_node` in
  `AccessibilityActionResult::scroll` (the application stores the offsets and relayouts). Everything else, and any element
  without a `ui_node`, changes nothing and returns `application_must_handle`: Ui never silently runs or drops a request.

The application creates the adapter, gives it each snapshot and the diff, receives its requests, and handles them with
`applyAccessibilityAction` or its own code. An OS adapter is a future separate component (Adapter); its dependencies are
decided then. Ui stays free of Platform and OS code.

### Future work

The operating systems' adapters themselves and the text caret and selection mapping of #298 are not part of #359.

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
| `interaction_size_mismatch` | 13 | (#300) The node array, the layout results and the interaction flags differ in length. |
| `node_out_of_range` | 14 | (#300) A node index in a state or an argument is neither `no_node` nor below the node count. |
| `invalid_event` | 15 | (#300) An enumeration of an input event, an interaction option or a focus reason is 0 or not named, a `Button` of a kind other than `other` has an index, or a code point is not a Unicode scalar value. |
| `invalid_state` | 16 | (#300) An `InteractionState` is inconsistent (a press without a valid button or a known pointer, a captured node that is not the pressed one, a hovered node without a known pointer, a non-finite pointer; part 2: a drag without a valid button or a known pointer, a drag together with a press, a non-finite drag origin). |
| `non_finite_point` | 17 | (#300) A pointer position or a hit-test point is NaN or infinite. |
| `not_focusable` | 18 | (#300) `setFocus` named a node that is not focusable and enabled. |
| `scroll_offsets_mismatch` | 19 | (#300 part 2) The scroll offsets are not one per node (non-empty and not the node count), or empty / missing while a node is a scroll container. |
| `non_finite_scroll` | 20 | (#300 part 2) The offset of a scroll container, a `Scrolled` delta or a scroll-into-view margin is NaN or infinite. |
| `scroll_without_clip` | 21 | (#300 part 2) A scroll container without `clip_children`. |
| `invalid_scroll_axes` | 22 | (#300 part 2) `Node::scroll` is 0 or not a named value. |
| `invalid_scroll_option` | 23 | (#300 part 2) `lines_to_pixels` or `drag_threshold` is not finite and above 0, or a scroll-into-view margin is negative. |
| `not_scroll_container` | 24 | (#300 part 2) `scrollIntoView` named a container that is not a scroll container. |
| `invalid_scroll_target` | 25 | (#300 part 2) The node to scroll into view is not a strict descendant of the container. |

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
- #300: part 1 (hit testing, hover, press, click, capture, focus, Tab, key and text forwarding; see "Interaction") reads `rect`,
  `clip` and `clip_state` and nothing else from the layout. Part 2 (see "Scrolling") adds the scroll container property, the
  offset array, the wheel and drag input and `scrollIntoView`; hit testing is unchanged and reads the scrolled results.
- #359: accessibility reads the same rectangles, clip and focus (see "Accessibility (#359)"); it adds no layout input. It will also need the scroll container
  facts that part 2 puts in the results (`NodeLayout::scroll`: content size, maximum offset, effective offset) and
  `scrollIntoView` for moving the focus into view; neither needs a change for it.
- #301 and #560: Asset's text shaping and bidi layout are the measure callback, through the [Asset-Ui Integration](asset_ui.md) (#590).
- Geometry: Ui does not depend on it. `Viewport` and `ScreenPoint` share the screen conventions above.

## Plan of #299

| Part | Content | Status |
| --- | --- | --- |
| 1 | The Ui module: node array, anchors, absolute and stack placement, minimum and maximum, direction, content scale and edge snapping, clip metadata, measure callback, result snapshot, validation, dump, tests, docs (this page) | merged (#589) |
| 2 | The Asset-Ui Integration: `layoutLines` and `layoutBidiLines` as the measure callable ([Asset-Ui Integration](asset_ui.md), #590) | merged (#591) |
| Later | Accessibility (#359; part 1, the semantic tree and snapshot, see "Accessibility (#359)"), per-node direction, per-node transform | #359 part 1 in progress; the rest not planned here |

## Plan of #300

| Part | Content | Status |
| --- | --- | --- |
| 1 | Interaction in Ui: input events, hit testing, hover, press, click, capture, keyboard focus, Tab navigation, key and text forwarding, `revalidate` (see "Interaction") | merged (#592) |
| 1b | The [Platform-Ui Integration](platform_ui.md): raw Platform events to Ui input events, with the window-to-physical coordinate conversion | merged (#593) |
| 2 | Scrolling: `Node::scroll`, the application's offset array as a layout input, content size, clamping and translation in the layout with the results in `NodeLayout::scroll`, `Scrolled` wheel input with chaining, drag scrolling, `scrollIntoView`; the `Scrolled` mapping in the Platform-Ui Integration (see "Scrolling") | merged (#594) |

Part 2 changed the types additively where it could: `InputEvent` and `UiError` gained values at the end, `InteractionView` a
trailing member with an empty default, `InteractionState` members with defaults, `InteractionEventKind` and `CancelReason`
values at the end, `NodeLayout` a trailing member, `Node` a trailing member (the helpers set it; a node built by hand must
name it). Two changes are NOT source compatible with a part 1 caller that spells every member: `InteractionOptions` gained the
required `lines_to_pixels` and `drag_threshold` (so a three-member initializer is refused at run time with
`invalid_scroll_option`), and a `Node` written without the helpers has `scroll == 0` (`invalid_scroll_axes`).

## What is not covered

Wrapping, shrinking and a flex basis; a grid; anchored/absolute children inside a stack's padding; per-child margins in a
stack (use the stack's padding and spacing, or nest a node); more than one root; a per-node direction; a transform other
than a translation; scrollbars, keyboard scrolling, inertia, overscroll and scroll animation (see "Scrolling", "Not included"); chords of several pointer buttons; multi-touch; any drawing; the Asset bridge (it is the Asset-Ui Integration, not Ui); a node that is "hidden" by the application (the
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
hashes, a chain 100000 deep and a stack of 100000 children, the thread statement). The interaction tests (#300): `ui.hit` (array
order, child above parent, half-open edges, pixel centres, clipped-out and empty-clip nodes, `blocks_input`, disabled nodes, the
errors, and 1500 random clipped trees at scales 1 and 1.5 with snapping against a slow reference that rebuilds the clip from the
ancestors), `ui.pointer` (hover, click, drag off and release, press on A release on B, capture on and off, secondary and other
buttons, cancel by leaving and by window focus loss, ignored input, every error with state and output left untouched, a golden
hash of a scripted event sequence), `ui.focus` (click to focus with a nested focusable node, Tab and Shift+Tab over a
non-contiguous tree with wrap and stop, disabled nodes, `setFocus`, key and text forwarding, `revalidate`) and `ui.session`
(the layout of a small UI with a stack and a clipping list driven by a scripted session, the whole event log asserted). The
scrolling tests (#300 part 2): `ui.scroll` (offset 0, in the middle, beyond the maximum, negative, content smaller than the
viewport, both axes, nested containers, absolute children, stack end padding, content scale 1.5 and 2 with snapping staying
gap-free, the stored effective offset as a fixed point at six scales, an rtl root, hit testing after a scroll with a
scrolled-out row that cannot be hit and a scrolled-in one that can, every error, the dump and a golden hash of a scrolled
tree), `ui.scroll_input` (the wheel in pixels and lines, at scale 2 and 1.5, innermost-first routing, chaining to the outer
container, no-op at both ends, diagonal split between containers, rtl, a blocking node above the list, a drag: the threshold,
a click below it, a drag cancelling the click with the exact event sequence, the direction rule, clamping at the edges,
capture, secondary button, nested containers, release / leave / focus loss, stale offsets; `scrollIntoView` above, below,
larger than the viewport, with a margin, on both axes and as a nested chain; every error) and `ui.scroll_property` (a scripted
session over a 1000-row list, 600 random trees against a reference layout that places everything unscrolled and then adds the
translation of every scroll ancestor, 120 random sessions of wheel, drag, press, release, leave, focus loss and
scrollIntoView with the invariants (offsets inside `[0, max]`, the stored offsets a layout fixed point, every press paired
with a `pointer_up` or `cancelled`, every drag paired, no hit outside the effective clip), and 300 random trees whose wheel
routing is compared with a brute-force reference). All link
`Terreate::Ui` alone, with no window and no rendering.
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
