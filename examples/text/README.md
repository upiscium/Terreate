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
```

`--text "<utf8>"` (needs `--font`; `--em <px>`, default 48, is its size; `--script <tag>` declares its script, default `Latn`)
shapes the string with `shapeText` (the `SimpleShaper` over a FreeType-backed `GlyphSourceView`, `selectFallbackByCoverage` over the loaded fonts:
the first `--font` is the requested font, the second is the fallback for the code points the first does not cover) and draws it through
`placeShaped` and the glyph renderer, in four lines (distance field at `--em` and at 32 px, coverage raster at 32 px and stretched to `--em`).
Without `--font`, `--text` is refused: the hand-built shapes have no character map. **This is the SimpleShaper**: one glyph per code
point, no kerning, no ligatures, no right-to-left text, no complex scripts (Arabic, Indic). A script it does not serve is refused by a named
error that is printed (`--script Arab`: `unsupported_script`); text of such a script declared as `Latn` is drawn glyph by glyph, wrongly.
HarfBuzz is a later part of #301. `--em` and `--script` without `--text` are refused. With `--em 32` the stretched coverage line is left out (it would equal the exact one).

The scripted form is the CTest `example.text` (SKIP, never PASS, without a window system or when
the window system does not resize the window; see `examples/triangle`). The same scene is drawn
offscreen, without a window, by the CTest `example.text_scene` (`tests/test_example_text_scene.cpp`),
which is what the gate runs.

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

The examples are not installed. Output lines follow the other examples: `example.text: device=...`,
`glyphs=<count> atlases=<n> kinds=<list>`, the `paths` line, and `example.text: frames=PASS presented=N`.

## Native calls

`vkQueueWaitIdle` where no present fence proves the presents are done (see
`examples/textured_quad/README.md`, G7), and `glfwSetWindowSize` for the scripted resize. The glyph
renderer itself needs neither: it records no barrier and waits for nothing.
