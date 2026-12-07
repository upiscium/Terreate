# Glyph quads: from placed glyphs to instance data (#344, part 1)

This page describes the CPU-only first part of the Font Asset to Graphics glyph rendering of #344
(parent #203), in `Terreate::IntegrationAssetGraphics`. It turns an `asset::GlyphAtlas` and a list of
already shaped glyph placements into a vector of fixed-layout instance records. It is the data a later
part uploads and draws; it creates no Vulkan object, records no command and needs no device.

Headers (no Vulkan include in either):

- `<terreate/integration/asset_graphics/glyph_placement.hpp>`: `GlyphPlacement`, the policies,
  `GlyphQuadOptions`, `GlyphBuildReport` and the errors (`GlyphInstanceError`).
- `<terreate/integration/asset_graphics/glyph_index.hpp>`: `GlyphIndex`, `GlyphInstance`,
  `buildGlyphInstances`, `screenPxRange`.

## Scope and layering

**Owned here**: looking up glyphs of an atlas by `asset::RasterKey`, the quad of a glyph at a pen
position and a draw size, the 40-byte `GlyphInstance` layout, and the width of a distance field's
ramp on screen.

**Not owned (by design)**:

- *Shaping.* There is no text, no code point, no cluster, no line break and no font fallback. The
  input is a list of `GlyphPlacement`: which glyph (an `asset::GlyphKey`), where its pen origin is, and
  how large it is drawn. A shaping integration (#301) reads its own shaper's output and fills
  `GlyphPlacement` values; the shaper's glyph ids are `asset::GlyphId` values, which is all this part
  needs. `GlyphPlacement` lives in the Integration (not in Asset) because a placement is a *drawing*
  decision (pixels, colour) and not a property of a font; Asset stays free of drawing, and the shaper
  stays free of atlases.
- *UI.* No widget tree, focus, input, clipping or sorting.
- *Upload and drawing.* No GPU atlas (part 2), no descriptor, pipeline, shader or draw helper (part 3),
  no example (part 4). Nothing is uploaded implicitly: building instances never touches the GPU.

## Conventions

- Units are **pixels**; x grows right and **y grows DOWN**; `(x, y)` of a placement is the **pen origin
  on the baseline**. `em_pixels` is the size the glyph is DRAWN at, independent of the size the atlas
  was baked at.
- The colour is four straight 8-bit components, passed through to the instance **unconverted**.
- Bearings are those of `asset::GlyphAtlasEntry`: `bearing_x` is the X of the content's left edge from the
  pen, `bearing_y` is the Y of the content's TOP edge from the pen, y down, so a glyph above the baseline
  has a **negative** `bearing_y` (it is `-top` of the FreeType convention; the FreeType Adapter's
  `rasterize` and `generateGlyphField` store exactly this).

## What the quad covers

An atlas entry has a `rect` (everything the entry reserves, padding included) and a `content` (the
glyph's own pixels). The entry's **content** rectangle is the glyph's **whole bitmap**, and the
bearings are those of that bitmap. For a distance field the bitmap already includes its `pad_px`
border, and the bearing is that of the padded bitmap, so the field's quad is larger than the coverage
box by `pad_px` on every side and starts `pad_px` before and above it. The pack padding
(`rect` minus `content`) is never drawn. In short: the quad covers exactly the content rectangle
placed at `pen + bearing`; there is no offset between content and quad to add. The end-to-end test
`integration.asset_graphics.glyph_freetype` checks this with the FreeType Adapter at scale 1: the quad
is the bitmap's pixel box and the page rectangle named by the uv holds exactly the bitmap's pixels.

## The lookup and the draw scale

`GlyphIndex::build(atlas, uv_inset_texels)` validates the atlas
(`asset::validate(atlas, {defaultAtlasLimits(), check_overlap = false})`; the overload with
`AtlasLimits` takes larger limits; the overlap check is left to the packer, it cannot make a quad
wrong), refuses an atlas without entries (`empty_atlas`), and computes every entry's UV once with
`asset::uvFromRect(content, page_extent, inset)`. It owns copies and does **not** borrow the atlas.
An atlas without pixel pages (a pack plan) is accepted.

For each placement the key is `{glyph, atlas kind, em_q6}` and the draw scale `k` is:

| atlas kind | `em_q6` of the lookup | `k` |
| --- | --- | --- |
| `sdf`, `psdf`, `msdf`, `mtsdf` | the bake size, `quantizeEmPixels(df.em_pixels)` | `em_pixels / df.em_pixels` |
| `coverage`, `color_bgra`, `CoverageScalePolicy::exact` | `quantizeEmPixels(em_pixels)`; no match is a missing glyph | `1` |
| `coverage`, `color_bgra`, `CoverageScalePolicy::scale` | the atlas's single raster size (otherwise `invalid_options`) | `em_pixels / (em_q6 / 64)`; blurry, opt-in |

## Formulas

With the entry's bearings `bx`, `by`, its content size `w`, `h`, the pen `(x, y)` and `k`, evaluated in
IEEE binary64 in this fixed order and each result rounded once to float (ties to even):

```
position.x = fma(bx, k, x)        position.y = fma(by, k, y)        (one rounding each)
size       = (w * k, h * k)
```

With `pixel_snap`, the position is `floor(p + 0.5)` (half up) before the float rounding; the size is
never rounded. `uv` is `(u0, v0, u1, v1)` of the entry, `page` its page, `color` the placement's. A
value beyond the float range is `size_overflow`. The explicit `fma` keeps the result identical when a
compiler contracts floating-point operations. The same inputs give the same bytes on every platform; the
test `integration.asset_graphics.glyph_instances` pins a FNV-1a hash of a generated batch.

A non-zero `uv_inset_texels` shrinks the UV only (to keep bilinear filtering off the neighbour); the quad
still covers the whole content.

## The instance layout

`GlyphInstance` is 40 bytes, with no padding, trivially copyable and standard layout, with static
assertions on the size and offsets:

| member | type | offset |
| --- | --- | --- |
| `position` (top-left, y down) | 2 x float | 0 |
| `size` | 2 x float | 8 |
| `uv` (`u0, v0, u1, v1`) | 4 x float | 16 |
| `color` | 4 x uint8 | 32 |
| `page` | uint32 | 36 |

These offsets are the ones the vertex input of the draw part is built from.

## Missing and blank glyphs

`GlyphQuadOptions` has no default: `missing`, `coverage_scale`, `pixel_snap` and `blank_glyphs` are all
constructor arguments.

- `MissingGlyphPolicy::error` (recommended: a missing glyph is never invisible): the build fails with
  `GlyphInstanceError::missing_glyph`; the detail names the first missing glyph and the placement index.
- `skip`: the placement is skipped and counted (`skipped_missing`).
- `use_notdef`: the glyph id 0 of the *same font*, with the same kind and size key, is drawn
  (`notdef_substituted`); if it is absent too, the build fails with `missing_glyph`.
- `blank_glyphs`: keys with no ink (a space has no bitmap, so it has no entry). A placement of one of
  them that is not in the index is counted in `skipped_blank`, whatever the policy. A key that does have
  an entry is drawn.

## Failure behaviour

`buildGlyphInstances` APPENDS to `out`. On any failure `out` is left exactly as it was (size and
contents) and no report is returned; a `std::bad_alloc` propagates with `out` unchanged. Placements
are checked in order: non-finite `x`, `y` or `em_pixels`, or `em_pixels <= 0`, is `invalid_placement`
(with `CoverageScalePolicy::exact` an `em_pixels` below 1/128 is `invalid_placement` too, and above about 67 million `size_overflow`: it must be a raster size; the other modes do not quantize). Failures of the delegated Asset validators
are returned as the `asset::FontError` they raise.

## screenPxRange and the factor 2

`screenPxRange(df, draw_em_pixels)` is `2 * df.range_px * (draw_em_pixels / df.em_pixels)`, computed in
binary64 and rounded once. `DistanceFieldInfo` stores `v = clamp(edge_value + d / (2 * range_px), 0, 1)`
for a signed distance `d` in bake pixels, so the field saturates at `d = +-range_px` and the whole 0..1
ramp is `2 * range_px` bake pixels wide (the msdfgen convention); multiplying by the draw scale gives
the ramp's width on screen. The function is pure and **not** clamped; the baseline shader of the draw
part clamps it to at least 1 so that the anti-aliasing never gets sharper than one pixel. A
`draw_em_pixels` that is not finite or not above 0 is rejected.

## Ownership and threads

`GlyphIndex` is a value type that owns copies of what it needs; it may outlive the atlas. All const
reads (`find`, the accessors, `buildGlyphInstances`) are thread-safe; the output vector needs external
synchronization. `blank_glyphs` is borrowed only for the duration of the call.

## What is not covered

- The GPU atlas upload (part 2), the descriptor/pipeline/shader and the draw helper (part 3) and the
  example (part 4) are later parts of #344.
- Shaping, bidirectional text, line layout and font fallback (#301 and the application).
- Colour handling: the instance colour is not converted; `color_bgra` glyphs are indexed and placed like
  coverage glyphs, their pixel interpretation belongs to the upload and shader parts.
- `GlyphInstanceError` has no `kind_mismatch`: the kind of every glyph is that of the atlas, and
  `asset::validate(GlyphAtlas)` already refuses an entry of another kind.
