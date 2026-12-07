# Glyph quads and the glyph atlas: from placed glyphs to the GPU (#344, parts 1 and 2)

This page describes the Font Asset to Graphics glyph rendering of #344 (parent #203), in
`Terreate::IntegrationAssetGraphics`. Part 1 (everything up to "The GPU atlas") is CPU-only: it turns an
`asset::GlyphAtlas` and a list of already shaped glyph placements into a vector of fixed-layout
instance records, creates no Vulkan object, records no command and needs no device. Part 2 ("The GPU
atlas") uploads the atlas as an image.

Part 1 headers (no Vulkan include in either):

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
- *Upload and drawing.* The GPU atlas is part 2 (see "The GPU atlas" below); no descriptor, pipeline,
  shader or draw helper (part 3), no example (part 4). Nothing is uploaded implicitly: building
  instances never touches the GPU.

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

## The GPU atlas (#344, part 2)

Part 2 gets an atlas onto the GPU. It adds two headers, which DO include Vulkan (Graphics is a
dependency of the Integration, Asset stays Vulkan-free):

- `<terreate/integration/asset_graphics/glyph_atlas_upload.hpp>`: the explicit steps, in the plan /
  create / items shape of `image_upload.hpp`, which they are built on (the merged image upload is not
  changed): `planGlyphAtlasUpload` (CPU only) gives a `GlyphAtlasUploadPlan`, `createGlyphAtlasImage`
  creates the image, `glyphAtlasUploadItems` gives the items for `graphics::prepareUploadBatch`,
  `recordGlyphAtlasUploadTransition` records the optional layout transition,
  `glyphAtlasViewDescription` and `glyphAtlasSamplerDescription` say what to create with
  `graphics::createImageView` and `graphics::createSampler`, and `checkGlyphAtlasSupport` and
  `checkGlyphAtlasLimits` ask the device. Nothing in this layer records, submits, waits, creates a view
  or a sampler, or hides a submit.
- `<terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>`: `submitGlyphAtlasUpload`
  (no wait; the application owns the command buffer, queue, fence and retirement) and
  `uploadGlyphAtlasBlocking` (waits, owns its own pool, command buffer and fence), mirroring
  `submitImageUpload` and `uploadImageBlocking` in shape and ownership (see
  [Asset-Graphics](asset_graphics.md)). Unlike the image convenience they also create the view and the
  sampler, bundled with the image in `GlyphAtlasGpu`.

### D3: one 2D array image, always

All pages are concatenated layer-major into ONE `ImageData` with `array_layers` = the page count, and
uploaded as one image (page `i` is layer `i`, the `page` of a `GlyphInstance`). It is an array also for
one page. Why: the baseline shader is then always a `sampler2DArray` with one descriptor, there is no
descriptor-count or bindless feature to need, a page switch never changes the pipeline or the bound
descriptor (one draw per atlas, not per page), and a one-page atlas that later grows to two does not
change the shader. The cost is the device limits `maxImageArrayLayers` (at least 256 on a conforming
device) and `maxImageDimension2D`, which `checkGlyphAtlasLimits` checks (`array_layers_exceeded`,
`image_dimension_exceeded`; they are not part of `graphics::FormatProperties`, so the function takes
`vk::PhysicalDeviceLimits` as the pipeline checks do), and that every page has one format and one size
(already a rule of `asset::validate(GlyphAtlas)`).

The pages are copied once into the plan (`plan.pixels`, tightly packed: the pitch padding of the pages
is dropped); the upload items borrow from there, as `imageUploadItems` borrows from its `ImageData`.
There are no mip levels, whatever the kind: a mip of a distance field is not a distance field and a
mip of coverage blurs the glyph the atlas was packed to keep sharp. `color_bgra` is also unmipped in
v1. The plan states the image as `ImageUploadPlan` (`plan.upload`) with `MipGeneration::none`.

### The format table

| atlas kind | page format | Vulkan format | view swizzle | notes |
| --- | --- | --- | --- | --- |
| coverage | r8 | `R8_UNORM` | identity | |
| sdf, psdf | r8 | `R8_UNORM` | identity | |
| sdf, psdf | r32f | `R32_SFLOAT` | identity | linear filter is an optional device feature |
| msdf | rgb8 | `R8G8B8A8_UNORM` | identity | expanded on the CPU, alpha 255, `source_was_rgb8` |
| msdf, mtsdf | rgba8 | `R8G8B8A8_UNORM` | identity | |
| msdf, mtsdf | rgba32f | `R32G32B32A32_SFLOAT` | identity | linear filter is an optional device feature |
| color_bgra | rgba8, linear | `R8G8B8A8_UNORM` | R and B swapped | `params.premultiplied` from the alpha mode |
| color_bgra | rgba8, srgb | `R8G8B8A8_SRGB` | R and B swapped | the only sRGB view |

These are exactly the combinations `asset::rasterKindAllows` accepts (the CPU test enumerates every
combination of kind, format, interpretation and alpha and counts them). A distance field is NEVER an
sRGB view: its values are distances, not colours.

### D4: the rgb8 expansion policy

Three-component 8-bit formats have no portable Vulkan format. An `msdf` atlas with `rgb8` pages is
expanded to `rgba8` with `asset::convertImage` (explicit options: target `rgba8`, linear, alpha `none`,
the added component is the maximum value, so alpha is 255) and the plan records `source_was_rgb8`.
`Rgb8Policy` has no default (`GlyphAtlasUploadDescription` is constructed with it); `expand_to_rgba8` is
recommended, `reject` gives `GlyphAtlasUploadError::unsupported_format`, the same decision as
`planImageUpload` for `rgb8`. The expansion costs 4/3 of the memory.

### D5: the BGRA swizzle

`color_bgra` stores the bytes B, G, R, A. The image stays RGBA (so it needs no BGRA format, which is
less widely supported for sampling than RGBA8) and the VIEW carries `view_swizzle` (`r = B`, `g = G`,
`b = R`, `a = A`). The sRGB decode happens when a texel is read, per stored channel and BEFORE the view
swizzle, so swapping the channels of an sRGB image is exact. `params.premultiplied` is true when the
pages have `AlphaMode::premultiplied`: the blend state and the shader must then agree (the draw part
documents the blend state).

### The sampler

`glyphAtlasSamplerDescription`: minification and magnification linear, mipmap mode nearest with the LOD
range 0, address modes clamp to edge, no anisotropy, no compare, normalized coordinates. A linear
filter on a float format is an optional device feature; `checkGlyphAtlasSupport` requires it for
`R32_SFLOAT` and `R32G32B32A32_SFLOAT` (`linear_filter_unsupported`) because the sampler is linear, and
requires sampled image and transfer destination for every format (`device_format_unsupported`). The
8-bit formats are required by Vulkan to support the linear filter. A device without it leaves the
application a choice the library does not make (use an 8-bit atlas, or a nearest sampler of its own).

### The parameters

`GlyphAtlasParams` is plain data the shader reads: `px_range` (`2 * df.range_px`, the width of the
distance ramp in bake pixels; see `screenPxRange` for the factor 2), `edge_value`, `bake_em`
(`df.em_pixels`; for coverage and colour the raster size when every entry has the same one, else 0),
`page_w`, `page_h`, `page_count`, `signed_field` (always true: an unsigned field is refused with
`unsupported_distance_field`; the baseline shader decodes a signed field, a custom shader can read an
unsigned one from an image the application makes with `planImageUpload`) and `premultiplied`. The layout
in a uniform or push block is the draw part's concern.

### Ownership and lifetime

The explicit steps own nothing but the plan. `GlyphAtlasGpu` (the convenience) owns the Image, the
ImageView and the Sampler, declared in that order so that they are destroyed Sampler, View, Image (a
view must go before its image). The APPLICATION owns its lifetime and retirement: destroying it does
not wait for the GPU, so hand the members to a `graphics::RetirementQueue` with the receipts of the
submissions that used them, as the other examples do. `uploadGlyphAtlasBlocking` returns only after its
fence has signaled; on a timeout the helpers are deliberately leaked, as `uploadImageBlocking` does.

### Errors

`GlyphAtlasUploadError` (category `terreate.integration.asset_graphics.glyph_atlas_upload`): `no_pixels`
(an atlas without pages), `unsupported_distance_field`, `unsupported_format` (rgb8 with `reject`),
`linear_filter_unsupported`, `device_format_unsupported`, `array_layers_exceeded`,
`image_dimension_exceeded`, `plan_mismatch`, `size_overflow` (defensive: not reachable through a
validated atlas on a 64-bit platform), `invalid_description` (an undefined enumerator, empty consumer
stages with a transition, or a `uv_inset_texels` that is not finite, is negative, or leaves nothing of an
entry), `wait_timeout`. The errors of the delegated steps (`asset::FontError`, `ImageUploadError`,
`graphics::ImageError`, ...) are returned unchanged.

### Verification

`integration.asset_graphics.glyph_atlas_plan` is CPU only. `integration.asset_graphics.glyph_atlas_upload`
uploads a two page atlas (with padded input pitch) in every format the device supports, reads every
texel back with the `texelFetch` compute shader of `tests/texel_fetch_shader.hpp` through the plan's view
and sampler, and compares byte for byte (8-bit), bit for bit (float) or after the sRGB decode, with the
R/B swap of the colour view proven by a negative control; a format the device lacks is SKIP with the
reason. The gate is a lavapipe run; real-hardware coverage is tracked in #539.

### Not covered by part 2

- The shader, descriptor set layout, pipeline and draw helper (part 3), the example (part 4).
- Dynamic atlas growth, eviction or page reuse: the image is created once from a finished atlas.
- The blend state for `premultiplied` colour glyphs (part 3).
- Real-hardware verification of the formats and filters (#539).

## What is not covered

- The descriptor, pipeline, shader and draw helper (part 3) and the
  example (part 4) are later parts of #344; see "The GPU atlas" for what part 2 leaves out.
- Shaping, bidirectional text, line layout and font fallback (#301 and the application).
- Colour handling: the instance colour is not converted; `color_bgra` glyphs are indexed and placed like
  coverage glyphs, their pixel interpretation belongs to the upload and shader parts.
- `GlyphInstanceError` has no `kind_mismatch`: the kind of every glyph is that of the atlas, and
  `asset::validate(GlyphAtlas)` already refuses an entry of another kind.
