# Text with the baseline glyph renderer

A window that draws hand-placed glyphs from baked atlases with the glyph renderer of #344
(`Terreate::IntegrationAssetGraphics`), and shows that ONE distance-field bake is drawn sharply at
several sizes while a coverage raster of the same shapes blurs when it is stretched. The walk-through
of the code is "Drawing text with a baked atlas" in
[`docs/architecture/asset_graphics_glyph.md`](../../docs/architecture/asset_graphics_glyph.md).

```sh
terreate_example_text                      # run until the window is closed
terreate_example_text --frames 90 --resize-at 30 --require-validation --require-resize
terreate_example_text --font /path/to/Font.ttf   # only when built with the FreeType Adapter
terreate_example_text --font /path/to/Font.ttf --font /path/to/Fallback.ttf --text "Hello ✓" --em 40
terreate_example_text --font /path/to/FontWithHebrewAndArabic.ttf --bidi --width 500   # needs the HarfBuzz and ICU Adapters too; add --rtl to force right to left
```

`--text "<utf8>"` (needs `--font`; `--em <px>`, default 48, is its size; `--script <tag>` declares its script, default `Latn`)
shapes the string with `shapeText` (the `SimpleShaper` over a FreeType-backed `GlyphSourceView`, `selectFallbackByCoverage` over the loaded fonts:
the first `--font` is the requested font, the second is the fallback for the code points the first does not cover) and draws it through
`placeShaped` and the glyph renderer, in four lines (distance field at `--em` and at 32 px, coverage raster at 32 px and stretched to `--em`).
Without `--font`, `--text` is refused: the hand-built shapes have no character map. **This is the SimpleShaper**: one glyph per code
point, no kerning, no ligatures, no right-to-left text, no complex scripts (Arabic, Indic). A script it does not serve is refused by a named
error that is printed (`--script Arab`: `unsupported_script`); text of such a script declared as `Latn` is drawn glyph by glyph, wrongly.
The HarfBuzz path with bidirectional text is `--bidi`, below. `--em` and `--script` without `--text` are refused. With `--em 32` the stretched coverage line is left out (it would equal the exact one).

The scripted form is the CTest `example.text` (SKIP, never PASS, without a window system or when
the window system does not resize the window; see `examples/triangle`). The same scene is drawn
offscreen, without a window, by the CTest `example.text_scene` (`tests/test_example_text_scene.cpp`),
which is what the gate runs.

## `--ui`: a UI laid out by Ui, text measured by the Asset-Ui bridge

`terreate_example_text --ui` (no font file, no Adapter; needs the Asset-Ui Integration, `text_ui.hpp`) lays out a small UI with `Terreate::Ui`, a
column with a title and a paragraph that stretch across it and a button label of its natural size, measures every text through
`Terreate::IntegrationAssetUi` and draws it inside the rectangle Ui assigned. The glyphs are the hand-built shapes: a letter is one of the
five shapes, a space is blank, and every advance is written in the file, so the numbers are exact. The steps, in order:

1. the application owns the shaped texts and a table node -> text (`TextBinding`, borrowed views, no cache);
2. `ui::layout` asks `TextMeasurer` (bound with `MeasureView::bind`) for the size of each content-sized node at the width it will get, in
   physical pixels (the paragraph wraps to the column, the title is stretched, the button is measured unconstrained);
3. `TextMeasurer::layoutMeasured` returns the layout of the text at the width of the LAST request Ui made for the node (a `RecordingMeasurer`
   keeps it in a table the application owns), so it is exactly the layout the callback measured and the paragraph box is exactly as high as
   its lines, also with snapping and `placeLayout` turns it into the glyph placements at the rectangle's corner, which the glyph
   renderer draws as rows of the scene.

The rectangles are printed, one line per box: `example.text: ui box=paragraph node=2 rect=[x0,y0,x1,y1] lines=N glyphs=M`. `--ui` is used
alone (not with `--font`, `--text`, `--bidi`, `--em`, `--script`, `--width` or `--rtl`). The window is fixed at 640 x 480 and the UI is
laid out once for 640 x 440 pixels: the example does not lay out again on resize (an application would, and re-measure). The offscreen test
`example.text_scene` draws this scene and checks that all ink lies inside the boxes and every line of the paragraph has ink; `example.text_ui`
checks on the CPU, without a device, that every placement lies inside its rectangle and that the paragraph box is as high as the lines
`layoutLines` gives at the column width. Boxes (backgrounds, borders) are not drawn: the glyph renderer draws glyphs only, so the
rectangles are printed, not painted.

### Live input (#618)

Without `--frames`, `--ui` also takes input (it needs the Platform-Ui Integration as well; without it `--ui` is the static scene above). Every
frame the example collects the window's Platform events, converts them with `Terreate::IntegrationPlatformUi` (`toUiInput`, with the window and
framebuffer sizes as `SurfaceMetrics`, so a cursor position is in physical pixels) and passes them to `ui::processEvent` (`text_ui_input.hpp`).
The scene is three focusable buttons (Tab and Shift+Tab move the focus) and a scroll container with ten rows (the wheel scrolls it, one notch
is one row; a bar at its right shows the position). The focused button is drawn yellow, a hovered one blue, a pressed one red; only rows that lie
whole in the container are drawn. Standard output gets one line each:

- at start, `example.text: ui text_input committed=yes preedit=no candidate_window_position=no` (`Runtime::textInputCapabilities()`);
- per interaction event, `example.text: ui <kind> node=<index> ...` (`hover_enter`, `pointer_down`, `click`, `focus_gained reason=next`,
  `scroll_changed offset=[x,y] delta=[x,y]`, ...);
- per committed character (`CharacterInput`), `example.text: ui text "あ"` (UTF-8).

With `--frames` (the scripted run, `example.text_ui_window`) nothing of this is active and the output is unchanged. The conversion of events to
lines has no window: `example.text_ui_input` feeds hand-made events (a click, Tab, Shift+Tab, the wheel, characters) to `UiInput` and checks the lines.
The steps to check it by hand are in `docs/development/release-verification.md`, section 4.

## `--bidi`: a bidirectional paragraph

`--bidi --font <file> [--width <px>] [--rtl]` (only with the FreeType, HarfBuzz and ICU Adapters; `text_bidi.hpp`) draws a paragraph of
mixed-direction text through the whole chain of #560: the ICU Adapter resolves the paragraphs and the embedding levels (UAX #9), the
HarfBuzz Adapter shapes each level run in the direction of its level (`asset::shapeBidiText`), the ICU Adapter finds the line break
opportunities (UAX #14), `asset::layoutBidiLines` breaks the lines in logical order at `--width` (default 600 px, also the box the text
is aligned in) and puts the segments of each line in visual order (rules L1 and L2), and `placeBidiLayout` makes the placements the glyph
renderer draws. The alignment is `BidiAlignment::start`: a right to left paragraph ends up at the RIGHT edge of the box, a left to right
one at the left edge. `--text "<utf8>"` supplies the string; without it a built-in paragraph of Latin, Hebrew, Arabic, digits and a
bracket pair is drawn. Its direction is that of its first strong character; `--rtl` forces every paragraph to right to left. `--em <px>`
is the size of the first (distance field) line; below it the same paragraph is drawn again as the exact coverage raster at 32 px. A
second `--font` is the fallback for code points the first does not cover, as with `--text`. `--bidi` without `--font`, `--width` or
`--rtl` without `--bidi`, and `--script` with `--bidi` (the script is detected: Arabic, else Hebrew, else Latin) are refused with a named message.

What to know:

- **The font must contain the glyphs** of the text. The default paragraph needs Hebrew AND Arabic glyphs, so use a font that has both (or
  give `--text` a string the font covers, or a second `--font`); a code point no font covers is drawn as the first font's `.notdef`.
- **Mirroring is done by HarfBuzz**: the brackets of a right to left run get the glyph of their mirror image in the shaper. The layout
  (`layoutBidiLines`) does not mirror anything.
- **The result is not justified** (lines are only aligned to one edge) and **there is no caret, selection or hit testing**: nothing maps a
  pixel to a text offset or back. A paragraph is shaped with one script (Asset shapes a request with one), so text that mixes Arabic and
  Hebrew is shaped with the Arabic features.
- The offscreen test `example.text_scene` draws this path (`bidiCase`) with a fixture font that maps a few Hebrew letters to its glyphs,
  because no font file with Hebrew and Arabic glyphs is available to the tests.

## What you see

Top to bottom, on a mid-grey background:

| Line | What it is |
| --- | --- |
| three warm lines | a signed distance field baked at 32 px per em, drawn at 32, 64 and 96 px |
| three blue lines | a coverage raster baked at 32 px per em: 32 px (exact: one texel per pixel), then stretched to 64 and 96 px |
| one pink line | the frame number in binary (a bar is 1, a ring is 0; the digits `0` and `1` with `--font`), rebuilt every frame |

Resize the window, or make it large: the warm lines stay sharp, the blue ones blur. The default
"glyphs" are five analytic shapes (a bar, a ring, a disc, a square and a triangle) composed into
words, so the example needs no font file. With `--font` the string `Terreate` is drawn from a font
file instead: an msdf generated from the outlines, with the pen moving by the font's advances.
**This is not shaping** (no kerning, ligatures, clusters or fallback); a shaper (#301) would fill the
glyph placements.

## Files

| File | |
| --- | --- |
| `main.cpp` | the application: window, Swapchain, frame loop, per-frame fences, resize, retirement |
| `text_scene.hpp` | the GPU scene without a window: atlas upload, pipelines, static and dynamic draws; the per-draw data (viewport, atlas numbers) goes through a dynamic uniform buffer (`GlyphDataPlacement::uniform`, the standard placement; `SceneOptions::placement` can also be `push`) |
| `text_content.hpp` | the hand-built atlases, the lines and their placements (no Vulkan) |
| `text_font.hpp` | the optional `--font` path (FreeType Adapter only) |
| `text_shaped.hpp` | the optional `--text` path (FreeType Adapter only): `FreetypeGlyphSource` (the FreeType `GlyphSourceView`), `shapeWith`, `shapedContent` |
| `text_bidi.hpp` | the optional `--bidi` path (FreeType, HarfBuzz and ICU Adapters): `BidiShaping`, `shapeBidiParagraphs`, `bidiContent` |
| `text_ui.hpp` | the `--ui` path (Asset-Ui Integration only): `uiShape` (hand-shaped text), `uiContent` (the Ui layout, the bridge, `placeLayout`) |
| `text_ui_input.hpp` | the live input of `--ui` (also the Platform-Ui Integration): `UiInput` (Platform events to Ui interaction to output lines, and the scene of the current state) |

The examples are not installed. Output lines follow the other examples: `example.text: device=...`,
`glyphs=<count> atlases=<n> kinds=<list>`, the `paths` line, and `example.text: frames=PASS presented=N`.

## Native calls

`vkQueueWaitIdle` where no present fence proves the presents are done (see
`examples/textured_quad/README.md`, G7), and `glfwSetWindowSize` for the scripted resize. The glyph
renderer itself needs neither: it records no barrier and waits for nothing.
