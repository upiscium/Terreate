# Asset-Ui Integration: Asset text as the Ui measure callback (#590)

`Terreate::IntegrationAssetUi` (`terreate::integration::asset_ui`) makes Asset's text layout (`asset::layoutLines`,
`asset::layoutBidiLines`) the measure callback of the [Ui](ui.md) layout, so that a wrapped text gets from Ui exactly the box
it is drawn in. Its headers are `<terreate/integration/asset_ui/text_measure.hpp>` and `asset_ui_error.hpp`. It is CPU only:
no Vulkan include, no Graphics, no Adapter, no third-party dependency, no GPU object.

## Responsibility and non-goals

Ui asks "node N, available width W (or unconstrained) -> (width, height)" in physical pixels and knows nothing about text.
Asset lays shaped text out in lines and knows nothing about Ui. Neither includes the other, and neither depends on this
Integration, which is the one place that knows both and uses only their public APIs.

It provides: a table of the application's shaped texts keyed by node index, a measurer (`TextMeasurer`) that Ui's
`MeasureView` binds to, and the helper that goes from a laid-out Ui rectangle back to the text layout that is drawn in it.

Non-goals:

- **No cache and no ownership.** The table, the `asset::ShapeResult`, the `asset::FontSet`, the break opportunities, the text and the
  paragraphs are BORROWED views (`std::span`, `const T *`, `std::string_view`). The application shapes the text, decides whether to keep
  the shaped result between layout passes (that is the cache) and keeps all of it alive while the measurer, a `TextBlock` or a
  placement made from it is used. The measurer keeps no state between calls: each call runs Asset's layout again.
- **No drawing and no Graphics.** The Integration returns the Asset layout (`asset::TextLayout` or `asset::BidiTextLayout`) in a
  `TextBlock` together with the rectangle's corner. Turning it into glyph placements is `asset_graphics::placeLayout` /
  `placeBidiLayout` ([Asset-Graphics Integration](asset_graphics.md)), which the application calls; linking Graphics here would make
  every Ui consumer depend on Vulkan. `examples/text --ui` shows the whole chain.
- **No shaping, no bidi resolution, no line breaking rules.** The application (with the Adapters of its choice, or the reference
  `SimpleShaper`) produces the shaped text, the paragraphs with their levels and the break opportunities, as it does for Asset.
- No layout of its own: nothing here moves a rectangle. Ui does that.

## Public dependencies

Exactly `Terreate::Asset` and `Terreate::Ui` (Core comes through them). Not Geometry, Rendering, Graphics, Platform, any
Adapter, Vulkan or GLFW. The include-boundary rules (`tests/cmake/include_boundary_rules.cmake`) allow this component to include
`asset`, `ui` and `core` and nothing else; Asset and Ui still may not include each other or this Integration. The component matrix
and the package smoke test check that the target links exactly Asset and Ui, that Asset-only and Ui-only builds have no
Integration, and that a consumer of the Integration gets no Vulkan, GLFW, Geometry or Adapter. The option is
`TERREATE_BUILD_INTEGRATION_ASSET_UI`: on by default only when Asset and Ui are, and a configure error when asked for without one of
them. Request it with `find_package(Terreate REQUIRED COMPONENTS IntegrationAssetUi)`, which imports Asset, Ui and Core.

## The table and the sources

```cpp
const std::vector<TextBinding> table{                     // sorted by node, strictly ascending
    {1, makeLinesSource(title.shaped, fonts, title.breaks)},
    {2, makeBidiSource(body.shaped, fonts, body.text, Utf8Policy::error, body.paragraphs, body.breaks)},
};
auto measurer = TextMeasurer::create(table, options);     // checks the table; borrows it
auto result = ui::layout(nodes, layout_options, ui::MeasureView::bind(*measurer));
```

A `TextSource` has a `TextKind`:

| Kind | Asset call | Needs |
| --- | --- | --- |
| `lines` | `asset::layoutLines` | the shaped result, the fonts, the break opportunities |
| `bidi` | `asset::layoutBidiLines` | the same, plus the original text, its `Utf8Policy` and the paragraphs (`asset::BidiParagraph`, from the ICU Adapter's `resolveBidi`, or `singleParagraph`) |

**Paragraph direction.** The paragraphs carry the base level (0 left to right, 1 right to left). When no bidi stage splits the text,
`singleParagraph(text, ui::Direction)` makes the one paragraph that covers it with the level of the Ui root's direction, so the same
`Direction` that goes into `ui::layout` decides the paragraph. A right to left root with Hebrew text is `singleParagraph(text,
Direction::rtl)` and runs with `bidi_level` 1 (from `shapeBidiText`).

`TextOptions` has no defaults; every member is required: `em_pixels` (the PHYSICAL size of an em: the logical size times Ui's
`content_scale`, chosen by the caller), `line_height`, `overflow`, `max_lines`, `limits`, `alignment` (for `lines`) and
`bidi_alignment` (for `bidi`). **Alignment affects drawing, not size:** it moves lines inside the width; the measured width is the widest
line (hanging glyphs excluded) and the height the sum of the line heights, whatever the alignment. The measurer is made per `em_pixels`
(a different scale needs a new one; it is a small value).

## The callback

`TextMeasurer::operator()(const ui::MeasureRequest &)` returns `Result<ui::Size2>`:

- unconstrained (`width_constrained == false`): `asset::kNoWrap`, the natural size (lines end only at mandatory breaks); the request's
  width is not read;
- constrained: the layout at `available_width_px`, which Ui gives in physical pixels (floored under `SnapPolicy::edges`);
- the answer is `(TextLayout::width_px, TextLayout::height_px)`, physical pixels, not scaled again.

**Height for width, deterministic.** Asset's layout is a pure function, so the same node and width give the same size, and the
width is mapped by one function, `fitWidth`, which also makes "measuring at the natural width gives the natural height" true. Without
it the contract can fail: `TextLayout::width_px` is the binary64 sum rounded to `float`, which is below the exact sum for some sizes
(in the test, 76 of 240 natural-width cases wrap in Asset alone at exactly their own width), so Ui would pass the natural width back and
the last word would wrap. `fitWidth(w)` is `kNoWrap` for `kNoWrap`, and otherwise `max(w + kFitSlackPx, nextafter(w, +inf))` with
`kFitSlackPx = 1/64` px: a line fits when its exact width is at most `w` plus that slack. The slack is invisible, never changes a size
(sizes are those of lines), is also the tolerance for the rectangle width recomputed as `max.x - min.x` (which rounds again), and is used
by the measure and by the final layout alike, so they cannot disagree. Alignment is computed by Asset from the widened width, so a centred line is drawn 1/128 px and a right-aligned line 1/64 px further right than against the exact rectangle (below any pixel; a layout drawn with `PenRounding::round_pen_to_pixel` is unaffected in practice). The rectangle width recomputed as `max.x - min.x` can differ from the width Ui passed by float rounding of the coordinates; the slack covers that for coordinates up to about 1e5 px, beyond which an exactly fitting line could wrap differently. The table passed to `TextMeasurer::create` is borrowed: it must not be a temporary, and the `Result` holding the measurer must stay in place while a `MeasureView` is bound to it. A width of 0 (a zero-width box) becomes the slack alone (Asset
refuses 0); every cluster then gets a line of its own and `OverflowPolicy` decides what happens to one wider than the width.

## From the Ui result to the drawn text

```cpp
std::vector<MeasureRecord> records(nodes.size());          // the application's table
RecordingMeasurer recorder(*measurer, records);              // records the last request per node
auto result = ui::layout(nodes, layout_options, ui::MeasureView::bind(recorder));
auto block = measurer->layoutMeasured(node, result->at(node), records[node]);
// block->lines (or ->bidi), block->origin = the rectangle's top left, block->shaped / ->fonts
asset_graphics::placeLayout(*block->shaped, block->lines, *block->fonts,
                            {{block->origin.x, block->origin.y}, color, PenRounding::none}, placements);
// bidi: asset_graphics::placeBidiLayout(*block->shaped, block->bidi, *block->fonts, ...)
```

**The guarantee, exact.** `layoutMeasured` runs `layoutText` at the width of the LAST request Ui made for the node (`kNoWrap` if that
request was unconstrained), the very function and width the callback answered with. The drawn layout is therefore the measured layout
bit for bit: the same lines (glyph ranges, widths, offsets, baselines, segments) and `block->height_px` / `width_px` equal the node's
`content_size` exactly, with and without `SnapPolicy::edges`, at any scale and in any root direction. The rectangle only supplies the
corner. The record table is application-owned (one `MeasureRecord` per node, value-initialised); `RecordingMeasurer` borrows it and the
measurer, owns nothing, and is the callable to bind instead of the `TextMeasurer`.

Why not the rectangle's width? With snapping Ui measures at `floor(w)` but the snapped rectangle is `floor(w)` or `ceil(w)` wide
(and a node measured unconstrained can get a rectangle a pixel NARROWER than its natural width), so re-wrapping at the rectangle width can
break different lines. The alternatives that stay inside the Ui contract were: recording the last request in a side table owned by the
measurer (hidden mutable state, not thread safe, against the "no hidden state" rule) or recovering the width from the rectangle and the
content size (ambiguous). The explicit, application-owned record is stateless on the measurer's side.

Where the ink goes under snapping: lines are aligned inside the MEASURED width, which is at most the rectangle's width (floor(w) <=
rect width), so for a constrained node the ink stays inside the rectangle exactly. A node measured unconstrained can have a snapped
rectangle up to one pixel narrower than its natural width, so its ink can exceed the rectangle by less than a pixel (the text is never
re-wrapped; tested: the overshoot is below 1 px). The rectangle's height is the difference of two rounded edges, so with snapping it
differs from the text's height by less than a pixel (without snapping, by float rounding only, 1e-3 px in the tests).

### `layoutInRect` (rectangle width, no record)

`layoutInRect(node, rect, RectWidth)` is the older, record-free helper: `wrap` lays out at `rect.max.x - rect.min.x`, `natural` at
`kNoWrap`; the application chooses by knowing how the node was measured. Without snapping it equals the measured layout (up to the
slack); WITH snapping it can differ (the test counts 490 of 3200 random cases that differ in lines or size, none unsnapped). Use
`layoutMeasured` when the exact guarantee matters; `layoutInRect` stays for code that has no record.

## Errors

The Integration has its own small enumeration, `AssetUiError` (category `terreate.integration.asset_ui`), appended to, never reordered,
and returns Asset's errors UNCHANGED (their own category), as Ui returns the measure callback's error unchanged:

| Code | Meaning |
| --- | --- |
| `missing_text` (1) | the table has no entry for the node (named in the detail) |
| `invalid_source` (2) | an entry has a kind that is not a named `TextKind` or lacks its shaped result or font set |
| `unsorted_table` (3) | the table is not strictly ascending by node (a node named twice is the same error) |
| `invalid_width` (4) | a constrained width is NaN or negative, or a rectangle is not finite or has `max.x < min.x` |
| `invalid_option` (5) | a `RectWidth` is not a named value |
| `missing_record` (6) | `layoutMeasured` of a node that was not measured, or a node index outside the record table of the `RecordingMeasurer` |

Wrong options (`em_pixels` not above 0, an unnamed alignment, `max_lines` 0), a break list or a shaped result that does not hold, a
bidi source without paragraphs, more lines than `max_lines`, and an overflow with `OverflowPolicy::error` are Asset's
(`TextShapeError::invalid_layout_options`, `invalid_run`, `invalid_break_opportunity`, `limit_exceeded`, `layout_overflow`, ...). Through
`ui::layout` the first error stops the layout and is returned as it is.

## Tests

`integration.asset_ui` (CPU, links `Terreate::IntegrationAssetUi` alone; the text is shaped by `shapeText` with the reference `SimpleShaper`
and `shapeBidiText` with the fixture shaper over a programmatic font, no font file, no Adapter): the callback against direct
`layoutLines` and `layoutBidiLines` at nine widths; unconstrained is the natural size and ignores the width; alignment changes the
drawn layout and never the size; a fixed line height; the natural-width contract over 240 sizes and texts, which also reports how many of
them wrap in Asset alone; a column (a label, a wrapping paragraph, a natural button, a button clamped by `min_size`) laid out at three
scales, with and without snapping, at six root widths, in the `lines` and the `bidi` path, with the property (the last answer is the
drawn size, the rectangle is as high as the drawn text, the drawn layout is the measured layout line for line, snapping fits within a
pixel and width is floored); an rtl root with a bidirectional paragraph that wraps; every error; the view binding; golden hashes of the
whole chain (Ui results, sizes, lines, segments). `example.text_ui` (CPU) and `example.text_scene` (GPU, SKIP without a device) cover
`examples/text --ui`; the include-boundary self-test has legal and illegal cases for this Integration; the component matrix and the
package smoke test cover the build and the installed package.

## Example

`examples/text --ui` lays out a column (a title, a paragraph that wraps, a button label of its natural size) with Ui, measures the text
through this bridge, turns each block into glyph placements with `placeLayout` at the rectangle's corner and draws them with the glyph
renderer; the rectangles are printed (`example.text: ui box=...`). The glyphs are the hand-built shapes of the example: no font file. See
the README of `examples/text`.

## What is not covered

Caching of shaped text or of layouts between passes (the application's); shaping, font fallback and bidi resolution (Asset and the
Adapters); drawing boxes, borders or backgrounds; per-node text sizes in one measurer (one `TextOptions` per measurer: make one per
size); a node whose text changes between layout passes (change the table's entry and lay out again); hit testing and carets (#300,
#298); `TextAlignment::justify` (Asset has none).
