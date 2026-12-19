# Glyph quads, the glyph atlas and the glyph renderer: from placed glyphs to pixels (#344)

This page describes the Font Asset to Graphics glyph rendering of #344 (parent #203), in
`Terreate::IntegrationAssetGraphics`. Part 1 (everything up to "The GPU atlas") is CPU-only: it turns an
`asset::GlyphAtlas` and a list of already shaped glyph placements into a vector of fixed-layout
instance records, creates no Vulkan object, records no command and needs no device. Part 2 ("The GPU
atlas") uploads the atlas as an image. Part 3 ("Shaders, descriptions and the draw helper") adds the baseline shaders, the pipeline
descriptions and one validated draw recorder. Part 4 ("Drawing text with a baked atlas") walks the whole path from an
atlas to pixels with the example `examples/text` as the reference, and records how the example is verified.

If you want to see the path as code, start with "Drawing text with a baked atlas" at the end of this page.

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

- *Shaping.* There is no text, no code point, no cluster, no line break and no font fallback (the glue that turns a shaper's output into placements is "Placing shaped text" below). The
  input is a list of `GlyphPlacement`: which glyph (an `asset::GlyphKey`), where its pen origin is, and
  how large it is drawn. A shaping integration (#301) reads its own shaper's output and fills
  `GlyphPlacement` values; the shaper's glyph ids are `asset::GlyphId` values, which is all this part
  needs. `GlyphPlacement` lives in the Integration (not in Asset) because a placement is a *drawing*
  decision (pixels, colour) and not a property of a font; Asset stays free of drawing, and the shaper
  stays free of atlases.
- *UI.* No widget tree, focus, input, clipping or sorting.
- *Upload and drawing.* The GPU atlas is part 2 (see "The GPU atlas" below) and the shaders, pipeline descriptions and draw helper are part 3 (see "Shaders, descriptions and the draw helper"); the example is part 4 (see "Drawing text with a baked atlas"). Nothing is uploaded implicitly: building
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
reason. The gate is a lavapipe run; the float filtering and the formats were also run on an NVIDIA and an Intel GPU
(see "Real-hardware verification (#539)" below).

### Not covered by part 2

- The shader, descriptor set layout, pipeline and draw helper (part 3, described below), the example (part 4, "Drawing text with a baked atlas").
- Dynamic atlas growth, eviction or page reuse: the image is created once from a finished atlas.
- The blend state for `premultiplied` colour glyphs (part 3: the shaders always output premultiplied colour, see "Blend state").
- Real-hardware verification of the formats and filters beyond the three devices of #539 (AMD, Apple and mobile GPUs).


## Shaders, descriptions and the draw helper (#344, part 3)

Part 3 turns an uploaded atlas and a buffer of `GlyphInstance` records into pixels. It adds two headers (Vulkan
allowed, the library still creates no pipeline and submits nothing):

- `<terreate/integration/asset_graphics/glyph_shaders.hpp>`: `GlyphShader`, `glyphShaderSpirv`,
  `glyphVertexShaderFor`, `glyphFragmentShaderFor`, `GlyphDataPlacement`, the `GlyphPushConstants` and
  `GlyphDrawUniforms` blocks and the CPU reference of the shader maths.
- `<terreate/integration/asset_graphics/glyph_render.hpp>`: the description helpers, the descriptor write,
  `glyphInstanceBufferDescription` and the draw recorder `recordGlyphDraw`.

What the application does, in order (the library does only the last step for you, and only as one
recorder). Where the per-draw data lives is the application's REQUIRED choice, `GlyphDataPlacement` (no default,
0 invalid): **`uniform`** (the standard: a dynamic-offset uniform buffer, one aligned slot per draw, no push
constants used) or **`push`** (the 28-byte push-constant block). Steps 1, 2 and 3 take it:

1. `glyphVertexShaderFor(placement)` and `glyphFragmentShaderFor(atlas kind, placement)` ->
   `glyphShaderSpirv(shader)` -> `graphics::SpirvBinary::fromWords` -> `graphics::createShaderModule`: the vertex
   module and the fragment module.
2. `glyphDescriptorSetLayoutDescription(placement)` -> `graphics::createDescriptorSetLayout`;
   `glyphPipelineLayoutDescription(placement, application_ranges)` -> `graphics::createPipelineLayout` with that set
   layout.
3. `glyphPipelineDescription({placement, color_format, depth_format})` (edit it if needed) ->
   `graphics::createGraphicsPipeline(device, layout, vertex, fragment, description)`.
4. A descriptor set from the application's pool, written once per atlas by `updateGlyphAtlasDescriptor` (and, for
   `uniform`, `updateGlyphDrawDescriptor` for the per-draw buffer).
5. `uniform`: one per-draw buffer per frame in flight (`glyphDrawUniformBufferDescription`), one slot per draw
   written with `writeGlyphDrawUniforms`.
6. Per frame, inside the application's own Dynamic Rendering scope with viewport and scissor set:
   `recordGlyphDraw`.

### The shaders and their kinds

The GLSL is `integrations/asset-graphics/shaders/glyph.vert` and `glyph.frag`. There is one SPIR-V blob per
variant and placement (not specialization constants: each shader stays free of branches and each pipeline is a plain
two-module `createGraphicsPipeline`): per placement one vertex blob and five fragment blobs, selected by
`glyphShaderSpirv(GlyphShader)`. The `_uniform` blobs are the same GLSL built with `-DGLYPH_UNIFORM`, which reads the
per-draw block from a uniform buffer instead of push constants; the `push` blobs are unchanged. The table is the
`push` set (`glyphFragmentShaderFor(kind, placement)` and `glyphVertexShaderFor(placement)` pick the right one):

| `GlyphShader` (`push`; `uniform` adds `_uniform`) | atlas kind | what the fragment shader reads |
| --- | --- | --- |
| `fragment_coverage` | `coverage` | opacity = `texture().r` |
| `fragment_sdf` | `sdf`, `psdf` (a pseudo distance field is read like a distance field) | distance = `.r` |
| `fragment_msdf` | `msdf` | distance = `median(r, g, b)` |
| `fragment_mtsdf` | `mtsdf` | the same as `msdf`: the baseline uses `median(r, g, b)` only; the true distance in `.a` (for outline and shadow effects) is a later change |
| `fragment_color_bgra` | `color_bgra` | the texel's colour; the BGRA order is undone by the view's swizzle |

`glyphFragmentShaderFor(kind, placement)` gives the right one. The vertex shader is the same for every kind
(`glyphVertexShaderFor(placement)`). Entry point
`main` (`glyph_shader_entry_point`).

**Vertex shader.** The instance attributes are `position`, `size`, `uv` (`u0, v0, u1, v1`), `color` (R8G8B8A8_UNORM)
and `page`. The quad is a 4-vertex triangle strip made from `gl_VertexIndex`: `corner = (i & 1, i >> 1)`, so
`pixel = position + corner * size` and `uv = mix(uv.xy, uv.zw, corner)`. A pixel becomes NDC by
`ndc = px * (2 / viewport) - 1`: pixel `(0, 0)` is the top-left corner of the render area, y grows down, which is
Vulkan's own NDC orientation, so there is no flip. `uv` is interpolated, `page` and `color` are `flat`.

**Fragment shaders.** The atlas is a `sampler2DArray` (set 0, binding 0) read at `(uv, page)`. The OUTPUT IS ALWAYS
PREMULTIPLIED: `vec4(rgb * a, a)` with `rgb` the instance colour (passed through, no conversion) and
`a = opacity * colour.a`. For `color_bgra` the texel is premultiplied in the shader when
`GlyphAtlasParams::premultiplied` is false, then multiplied by the premultiplied instance colour
(`rgb = texel.rgb * colour.rgb * colour.a`, `a = texel.a * colour.a`): a white opaque instance colour leaves the
texel unchanged and any other colour tints it. If the atlas image is an sRGB view the sampler decodes to linear and
the shader does not convert again: choose the render target format accordingly.

### The screen pixel range and the factor 2

A distance field stores `v = clamp(edge_value + d / (2 * range_px), 0, 1)` for a signed distance `d` in bake
pixels (positive inside), so the 0..1 ramp is `px_range = 2 * range_px` bake pixels wide (`GlyphAtlasParams::px_range`).
The fragment shader computes, for distance kinds,

```
unitRange     = px_range / vec2(page_w, page_h)                  (ramp width in uv units)
screenTexSize = 1.0 / fwidth(uv)                                  (pixels per uv unit)
screenPxRange = max(0.5 * dot(unitRange, screenTexSize), 1.0)
opacity       = clamp((sd - edge_value) * screenPxRange + 0.5, 0.0, 1.0)
```

with `sd = r` (sdf, psdf) or `median(r, g, b)`. For a quad drawn at scale `k` of the bake size, one uv unit spans
`(page_w * k, page_h * k)` pixels, so `dot(unitRange, screenTexSize) = 2 * px_range * k` (two components) and
`screenPxRange = px_range * k`: the `0.5` cancels the two components of the dot product, and the factor 2 of
`px_range = 2 * range_px` is the one of the CPU function `screenPxRange(df, draw_em)` of part 1 (which is not
clamped; the shader clamps to at least one pixel so the anti-aliasing never gets sharper than that). The test
`integration.asset_graphics.glyph_shaders` evaluates the shader's formula on the CPU (`glyphScreenPxRange`,
`glyphFieldOpacity`, `glyphMedian` are public reference functions in the same order of float operations) for
non-square pages and six scales and compares it with `screenPxRange`.

### Blend state

The shaders output premultiplied colour, so the pipeline blends `src = ONE`, `dst = ONE_MINUS_SRC_ALPHA` for colour
AND alpha, operation `ADD`, write mask RGBA (`glyphBlendAttachmentState()`, used by `glyphPipelineDescription`). Over
a cleared transparent target the result is premultiplied; over an opaque background it is the usual "over" blend.

### Where the per-draw data lives (`GlyphDataPlacement`)

The shaders need, per draw, the viewport size and the numbers of the atlas being drawn (`GlyphAtlasParams`): 28
bytes. The data changes per draw (the viewport per target, the atlas numbers per atlas, and one frame draws several
atlases), so a single per-frame uniform buffer would not do; the standard placement uses a DYNAMIC uniform buffer with
one aligned slot per draw. The application chooses (REQUIRED field of `GlyphPipelineRequest` and `GlyphDrawParams`,
no default, 0 invalid); the project rule (docs/architecture/index.md) makes `uniform` the standard and the push-constant
placement the alternative.

| member | type | offset | meaning |
| --- | --- | --- | --- |
| `viewport_px` | 2 x float | 0 | the render area in pixels, the divisor of the NDC mapping |
| `px_range` | float | 8 | `GlyphAtlasParams::px_range` (`2 * range_px`) |
| `edge_value` | float | 12 | `GlyphAtlasParams::edge_value` |
| `page_w` | float | 16 | page width in texels |
| `page_h` | float | 20 | page height in texels |
| `premultiplied` | uint32 | 24 | 0 or 1; only `color_bgra` reads it |
| `reserved` | uint32 | 28 | `uniform` only: 0, unread; pads the block to 32 bytes |

**`uniform`** (the standard). The members above, in a std140 uniform block (`GlyphDrawUniforms`, 32 bytes, static
assertions on every offset) at set 0, binding 1 (`glyph_draw_descriptor_binding`), a `UNIFORM_BUFFER_DYNAMIC`
descriptor in the vertex and fragment stages (set layout: `glyphDescriptorSetLayoutDescription(uniform)`). No push
constants are used, so `glyphPushConstantRanges(uniform)` is empty and ALL of the device's push-constant budget is the
application's (`glyphFreePushConstantSpace(uniform, max_push_constants_size)`). One buffer per frame in flight holds
one slot per draw: `glyphDrawUniformSlotBytes(minUniformBufferOffsetAlignment)` (the block rounded up to the device
limit), `glyphDrawUniformBufferDescription(slot_count, slot_bytes)` (uniform usage, host-visible),
`writeGlyphDrawUniforms(buffer, slot, slot_bytes, atlas params, viewport)` (validates the numbers, copies through the
mapping and flushes that range; `packGlyphDrawUniformSlot` is the same copy into any byte range) and
`updateGlyphDrawDescriptor` (binding 1, range 32 bytes, so the dynamic offset of each draw moves the window by whole
slots). A draw names its slot with `GlyphDrawParams::draw_uniform_buffer` and `draw_uniform_offset`
(`slot * slot_bytes`); `atlas` and `viewport_px` of the params are not read. The GPU must not read a buffer while it
is rewritten, as for any host-written buffer: one buffer per frame in flight.

**`push`**. One range, stages vertex and fragment, offset 0, 28 bytes (`glyphPushConstantRanges(push)`), the C++ struct
`GlyphPushConstants` (static assertions on every offset and the size), which the vertex and fragment GLSL blocks
match under the std430-like push-constant rules. `recordGlyphDraw` pushes it from `atlas` and `viewport_px`. The
descriptor set layout has binding 0 only. 28 bytes is far below the 128 bytes every device guarantees, but the range
names BOTH graphics stages and Vulkan allows one push-constant range per stage, so no application range fits next to it:
`glyphFreePushConstantSpace(push, ...)` is offset 28, size 0, and `glyphPipelineLayoutDescription(push, ranges)` refuses
a range with the vertex or fragment stage (`invalid_push_range`). An application that needs push constants of its own
uses `uniform`.

The task description listed the first five members; `premultiplied` is added because the colour shader needs to
know whether the pages are premultiplied (`GlyphAtlasParams::premultiplied`) and a second colour blob per alpha mode
would double the blobs for one bit. The test checks that the member offsets decorated in every blob equal
`offsetof` of the struct of its placement, that the `uniform` blobs have no push-constant variable and bind the block at
set 0, binding 1, and that the `push` blobs have no binding 1. The draws of both placements give identical pixels (the
GPU tests compare the readbacks byte for byte).

An application's own push-constant range with `uniform`: `glyphPipelineLayoutDescription(uniform, ranges,
max_push_constants_size)` appends the ranges after checking them (a stage mask, a size and offset that are multiples
of 4, inside the limit, one range per stage). No glyph shader reads such a range (they read the uniform block); it is for
the application's own shaders or for pipelines that mix the helper's draws with its own, and the tests check the layout,
the pipeline and the draw with one, not a read.

### The descriptor and the vertex layout

- Descriptor set layout (`glyphDescriptorSetLayoutDescription(placement)`): set 0, binding 0 (`glyph_atlas_descriptor_binding`),
  `COMBINED_IMAGE_SAMPLER`, count 1, fragment stage. The immutable-sampler option is not used: the layout description
  has none, and the sampler comes from `GlyphAtlasGpu` (made by `glyphAtlasSamplerDescription`), so one set layout
  serves every atlas. `glyphAtlasDescriptorWrite(image, view, sampler)` and `updateGlyphAtlasDescriptor(device, layout,
  set, GlyphAtlasGpu)` write image view, sampler and layout `SHADER_READ_ONLY_OPTIMAL` through
  `graphics::combinedImageSamplerWrite` and `graphics::updateDescriptorSet`. For `uniform` the layout also has binding 1,
  the dynamic uniform buffer (see "Where the per-draw data lives").
- Vertex layout (`glyphVertexLayout()`, built with `graphics::vertexLayout` and `vertexAttribute<&GlyphInstance::member>`,
  so the offsets cannot drift from the struct): binding 0, stride 40, `eInstance` rate; location 0 `position`
  `R32G32_SFLOAT` at 0, 1 `size` `R32G32_SFLOAT` at 8, 2 `uv` `R32G32B32A32_SFLOAT` at 16, 3 `color` `R8G8B8A8_UNORM` at
  32, 4 `page` `R32_UINT` at 36.
- `glyphPipelineDescription({placement, color_format, depth_format})` returns a partly filled
  `graphics::GraphicsPipelineDescription`: entry points `main`, the vertex layout applied, `TRIANGLE_STRIP` without
  primitive restart, no culling, no depth test or write (`depth_format` only declares the attachment so the pipeline
  is compatible with a scope that has one), one colour attachment of `color_format` with the blend state above. An
  undefined `color_format` or a `placement` that is not an enumerator (the value 0) is `GlyphRenderError::invalid_request`
  (the description is the same for both placements; the field makes the choice explicit). The shader modules, the pipeline layout and the
  pipeline cache are not part of `GraphicsPipelineDescription` in this API: they are arguments of
  `createGraphicsPipeline`. Viewport and scissor are dynamic in every Graphics pipeline.

### The draw helper contract

`recordGlyphDraw(device, command, scope, GlyphDrawParams)` takes a `GlyphDrawParams` (borrowed pointers to the
pipeline, pipeline layout, descriptor set and instance buffer; `instance_offset`, `instance_count`, the REQUIRED
`placement`, and for `uniform` the per-draw buffer and the dynamic offset of the draw's slot, for `push` the atlas's
`GlyphAtlasParams` and `viewport_px`) and the application's active `graphics::RenderingScope` (the Graphics draw
recorder needs one; it is a separate argument rather than a member because it is move-only). It records, in order, and
nothing else: `recordBindPipeline` (stateful), `recordBindDescriptorSets` (set 0; for `uniform` with the one dynamic
offset), `recordPushConstants` (`push` only: `GlyphPushConstants`, vertex and fragment), `recordBindVertexBuffers`
(binding 0 at `instance_offset`) and `recordDraw(4, instance_count, 0, 0)` through the stateful `GraphicsBindingState`
(a local value that lives for the call), so the bound pipeline's vertex input and the bound buffer are checked against
the draw. Before any command it runs `validateGlyphDraw`: non-null and valid resources (`null_resource`), a placement
that is an enumerator (`invalid_request`), for `push` a finite positive viewport (`invalid_viewport`) and usable atlas
numbers (`invalid_atlas_params`; `uniform` validated them when the slot was written, by `writeGlyphDrawUniforms`),
`eVertexBuffer` usage (`instance_buffer_usage`), an offset multiple of 4 (`misaligned_instance_offset`),
`offset + instance_count * 40 <= buffer size` without overflow (`instance_range_out_of_bounds`), the pipeline's
effective vertex input equal to `glyphVertexLayout()` and its topology `TRIANGLE_STRIP` (`pipeline_vertex_input_mismatch`;
blend state and the rest are not checked), the layout for the placement (`layout_mismatch`: the helper's push range
among the ranges of the layout for `push` and none for `uniform`, binding 0 of set 0 a combined image sampler, and
binding 1 a dynamic uniform buffer for `uniform` and absent for `push`; the application's own ranges are allowed) and,
for `uniform`, the per-draw buffer (`draw_uniform_buffer_usage`) and the slot (`draw_uniform_out_of_bounds`: offset a
multiple of 16 and 32 bytes inside the buffer; Graphics also checks the device's offset alignment). It cannot see which
SPIR-V a pipeline has, so a `push` pipeline used with `uniform` params is caught only through the layout. An
`instance_count` of 0 records nothing and succeeds. `validateGlyphInstanceRange` is the pure part (usable without a
device).

It owns nothing and keeps no state. It never begins or ends rendering, sets no viewport or scissor, records no
barrier, and never submits or waits: the application calls it inside its own scope after setting the viewport and
scissor, with the atlas image in `SHADER_READ_ONLY_OPTIMAL` and the instance data visible to the vertex input. The
state it leaves bound is the application's to account for. A failure of a recorder after validation (inconsistent
arguments, for example a layout that does not match the pipeline) leaves the earlier commands recorded and the
command buffer should not be submitted.

### Instance buffers and the dynamic text recipe

`glyphInstanceBufferDescription(count, intent)` gives a `graphics::BufferDescription` of `count * 40` bytes with
`eVertexBuffer | eTransferDst` usage and the memory of a `graphics::BufferMemoryIntent` (`device_local` for text uploaded
once, `host_sequential_write` for text rewritten every frame). There is no growth or owner type: for dynamic text use a
`graphics::TransientBufferPool`, whose lifecycle the application already drives:

1. Once: `createTransientBufferPool(allocator, {})` and the description for the largest frame
   (`glyphInstanceBufferDescription(max_glyphs, host_sequential_write)`).
2. Per frame: `lease = pool.acquire(description)`; `buildGlyphInstances(...)` into a vector; map the lease's buffer
   once (`buffer->map()` when `!buffer->mapped()`), `memcpy` the instances, `flush()`.
3. Draw: `recordGlyphDraw` with `instance_buffer = lease.buffer()`, `instance_count = instances.size()`.
4. Submit with a fence (`graphics::submitFenced`), keep the fence alive as long as its receipt is polled, then
   `pool.release(lease, {receipt})` and, a frame or more later, `pool.collect(generation)`: the buffer becomes free
   when the receipt has completed and the next `acquire` serves it again.

The test `integration.asset_graphics.glyph_render` runs exactly this for three frames (one buffer created, reused
for the other two).

### SPIR-V, regeneration and the drift check

The SPIR-V is made offline and embedded in the private source `integrations/asset-graphics/src/glyph_spirv.cpp`
(the large arrays are not in a public header). Regenerate with

```
nix develop --command integrations/asset-graphics/shaders/make_glyph_spirv.sh
```

The blobs are SPIR-V 1.6 (target `vulkan1.3`, like every other shader of this repository), so a device must accept SPIR-V 1.6 (Vulkan 1.3). The script runs `glslangValidator -V -g0 --target-env vulkan1.3` once per variant (`-S vert`, and `-S frag -DGLYPH_COVERAGE` /
`GLYPH_SDF` / `GLYPH_MSDF` / `GLYPH_MTSDF` / `GLYPH_COLOR_BGRA`), validates every blob with
`spirv-val --target-env vulkan1.3` and writes the file with the tool versions and the SHA-256 of `glyph.vert` and
`glyph.frag` in its header comment (this repository's blobs: glslang 16.3.0, SPIRV-Tools v2026.2). A different glslang
version may give different words for the same GLSL; the golden hashes of `glyph_shaders` then change with it. The CTest
`integration.asset_graphics.glyph_shader_drift` (a CMake script, no shader compiler needed) compares the recorded
SHA-256 with the two GLSL files and fails when a GLSL file changed without regeneration. The CPU test
`integration.asset_graphics.glyph_shaders` validates every blob (magic number, instruction stream, only the `Shader`
capability, exactly one entry point `main` of the right stage, the member offsets of the block of its placement, no push-constant variable for `uniform`, binding 1 only for `uniform`) and pins the words
with a golden FNV-1a hash.

The GLSL files are NOT installed: the installed library carries the SPIR-V, and a consumer that wants its own shader
takes the GLSL from the source tree as a starting point (the vertex layout, descriptor set, per-draw block and
blend state above are the contract), compiles it with its own tools and builds the pipeline from
`glyphPipelineDescription` (edit the entry points or the description as needed), or replaces only the fragment shader.
`GlyphPushConstants`, `GlyphDrawUniforms`, `glyphScreenPxRange`, `glyphFieldOpacity` and `glyphMedian` are public so that a custom shader can
be checked against the baseline.

### Errors

`GlyphRenderError` (category `terreate.integration.asset_graphics.glyph_render`): `invalid_request` (an undefined placement, an undefined
colour format, a zero count for a buffer description), `null_resource`, `invalid_viewport`, `invalid_atlas_params`,
`instance_range_out_of_bounds`, `instance_buffer_usage`, `misaligned_instance_offset`, `pipeline_vertex_input_mismatch`,
`size_overflow`, `layout_mismatch` (the layout is not the one of the placement), `invalid_push_range` (an application range that does
not fit), `draw_uniform_buffer_usage` and `draw_uniform_out_of_bounds` (the per-draw buffer and slot of `uniform`). The errors of the
Graphics recorders are returned unchanged.

### Verification of part 3

- `integration.asset_graphics.glyph_shaders` (CPU): the blobs of both placements (the member offsets of the block, push-constant
  variable and binding 1 per placement), the description helpers (bindings, ranges, attributes and
  offsets against `offsetof`, the blend state, the Graphics validation of the pipeline description), the formula agreement
  and the argument checks that need no device.
- `integration.asset_graphics.glyph_shader_drift` (CMake script): the GLSL against the recorded SHA-256.
- `integration.asset_graphics.glyph_render` (GPU, every usable device, validation layer silent, SKIP with the reason
  without dynamic rendering): hand-built atlases (an analytic disc on page 0 and rounded square on page 1, packed by hand,
  uploaded with part 2's path) for coverage (1:1), sdf, msdf (three different channel fields, so the median is the
  middle one), mtsdf (a different alpha field the shader must not read), `color_bgra` straight and premultiplied (R and B
  differ, so the swizzle is visible) at draw scales 0.5, 1 and 2, each compared with a CPU reference of the same maths
  (bilinear fetch, `screenPxRange`, the ramp, premultiplied output, the blend equation, 8-bit quantization) into a 64 x 64
  `R8G8B8A8_UNORM` target, with structural checks (an interior pixel has exactly the instance colour, an exterior pixel is
  untouched), a negative control (the reference with the quads moved one pixel must differ far above the tolerance), a blend
  over an opaque background, `recordGlyphDraw` with refused arguments and an accepted zero count, and the dynamic text
  recipe over three frames. EVERY case runs in both placements (`push` and `uniform`): each against the CPU reference, and
  the readbacks of the two placements must be IDENTICAL (the same arithmetic on the same numbers; the max difference is 0,
  not within a tolerance). The refused-argument case also covers placement 0, the placement that does not fit the layout
  (`layout_mismatch`, both ways), a missing or wrongly used per-draw buffer and a misplaced slot; a draw with an application
  push-constant range next to `uniform` is accepted and gives the same pixels.
- `integration.asset_graphics.glyph_render_freetype` (GPU, with the FreeType Adapter): the fixture glyph A as coverage (1:1)
  and as a generated r8 field (k = 1 and 2), in both placements with identical readbacks.
- `example.text_scene` (GPU): the scene of examples/text in both placements, each against its expectations, and the frames of the
  two identical pixel for pixel.

**Measured differences from the CPU reference, in 1/255 (measured on lavapipe, NVIDIA and Intel; thresholds unchanged, all
measured values are within them; see "Real-hardware verification (#539)").** Per case the test prints `measure device=... case=... max=... mean=...`:

| device | coverage 1:1 | sdf, msdf, mtsdf k=0.5 / 1 / 2 | colour k=0.5 / 1 / 2 | blend | dynamic text | FreeType A (cov / sdf k=1 / sdf k=2) |
| --- | --- | --- | --- | --- | --- | --- |
| NVIDIA GeForce RTX 4080 (max) | 0 | 1 / 1 / 1 | 1 / 1 / 1 | 1 | 1 | 0 / 1 / 1 |
| lavapipe (LLVM 21.1.8, max) | 0 | 3 / 1 / 8 | 1 / 0 / 1 | 1 | 3 | 0 / 0 / 4 |

The means are at most 0.11 in every case (NVIDIA at most 0.04; the table above is from the first run, re-measured values are in the test output). Thresholds: 1:1 coverage max 1, colour glyphs max 3,
everything drawn through the distance ramp max 12, mean 0.25. The distance ramp multiplies a one-LSB texture
filtering difference by `screenPxRange` (4, 8 and 16 at k = 0.5, 1 and 2), which is why the difference of lavapipe, which
appears to filter 8-bit texels at low precision, grows with the draw scale and the threshold for fields is wider
than for colour. The table above is the first run on two devices (lavapipe and one NVIDIA GPU); the run on three devices
of #539 follows.

### Real-hardware verification (#539)

Run on 2026-12-08, commit `d003f1c`, Hyprland 0.57.0 on Wayland (`WAYLAND_DISPLAY=wayland-1`), Vulkan instance 1.4.350.
Devices: NVIDIA GeForce RTX 4070 Laptop GPU (driver 595.112.07), Intel RPL-S (Mesa 26.2.0 / 26.3.0) and llvmpipe. The examples ran on the RTX 4070
(`device=` was not llvmpipe).

Measured with `integration.asset_graphics.glyph_render` and `example.text_scene` (max in 1/255; thresholds: coverage 1, colour 3,
distance field 12, mean 0.25; **all values are within the thresholds, which are unchanged**):

| device | distance field max | colour / blend / dynamic max | coverage max | mean (worst case) | edge spread sdf96 / coverage96 |
| --- | --- | --- | --- | --- | --- |
| RTX 4070 Laptop | 1.0 | 1.0 | 0 | 0.034 | 0.18 / 1.91 |
| Intel RPL-S | 1.0 | 1.0 | 0 | 0.034 | 0.37 / 2.05 |
| llvmpipe | 8.0 | 3.0 | 0 | 0.042 | 0.48 / 2.05 |

- **Float filtering** (`R32_SFLOAT` and `RGBA32F` sampled with a linear filter): PASS on all three devices
  (`glyph_atlas_upload` exercised=14 skipped=0, no SKIP).
- **Scripted runs** (`--frames 90 --resize-at 30 --require-validation --require-resize`): `triangle`, `textured_quad` and `text` PASS
  (presented=90, resize observed; `text`: glyphs=38 atlases=2 kinds=sdf,coverage, dynamic-line buffers created=1 reused=89), no validation lines.
- **Interactive checks** (RTX 4070 Laptop): the picture of `triangle` and `textured_quad` was as expected; in `text` the warm distance-field lines stay sharp at
  every size, during resizing and when maximized, and the blue coverage lines (64 and 96 px) blur as they grow, clearly more than the warm ones; the pink
  frame-counter line changes every frame; no flicker, missing line, crash or validation line. A close request ends each example with exit status 0. In
  `text`, at exit: `frames=PASS presented=105975`, `recreations=11 retired_via_queue=11`, dynamic-line buffers `created=1 reused=105974`, all
  acquire and present out-of-date and suboptimal counters 0. Idle for about 2 minutes: the RSS stayed constant (263,512 kB), CPU did not grow, no output.
- `xwayland: false` was confirmed for the `text` window. For the first (scripted) run the window was not caught by `hyprctl clients`, so
  `xwayland: 0` was not confirmed for it.

**Not verified:** AMD, Apple and mobile GPUs, and other driver versions than those named; the optional `--font` (FreeType) path of `examples/text` was
not run on a window; the interactive checks ran on one device (the RTX 4070 Laptop), not on the Intel GPU.

### Not covered by part 3

- The example and the release-verification additions (part 4, "Drawing text with a baked atlas").
- Outline, shadow and glow effects from the true distance in the alpha of an `mtsdf` atlas (a later change; the baseline
  reads `median(r, g, b)` only).
- 3D or world-space transforms, text on curves, rotation of the quads (the quads are axis-aligned pixel rectangles, y down).
- Subpixel (LCD) rendering, gamma-correct blending of coverage glyphs and sRGB target handling beyond what the format
  of the target does.
- Sorting, batching, clipping, atlases that grow or evict, and any frame loop: the application owns them.
- Hardware verification on real devices other than the three of #539 (NVIDIA RTX 4070 Laptop, Intel RPL-S, llvmpipe), and
  conformance of `fwidth` derivatives across vendors (AMD, Apple, mobile GPUs).

## Drawing text with a baked atlas (#344, part 4)

This is the whole path from a baked atlas to pixels, with `examples/text` as the reference. The example is
three small headers and one `main.cpp`, so that each step below is one function you can read:

| File | What it is |
| --- | --- |
| `examples/text/text_content.hpp` | CPU only. The default atlases (five analytic shapes, no font file), the lines of text and their placements |
| `examples/text/text_font.hpp` | CPU only, built only with the FreeType Adapter. The optional `--font <file>` path |
| `examples/text/text_scene.hpp` | The GPU side that does not depend on the window: upload, pipelines, draws |
| `examples/text/main.cpp` | The application: window, Swapchain, frame loop, synchronization |
| `tests/test_example_text_scene.cpp` | `example.text_scene`: the same scene drawn offscreen and read back (the gate runs this one) |

### The path, in order

```
 font file or hand-built shapes
        |  (CPU)    generateGlyphField / rasterize         one GlyphBitmap per glyph, baked at ONE size
        v
   asset::packAtlas (PadFill::replicate_edge for a field)  one asset::GlyphAtlas: pages + entries
        |  (GPU)    uploadGlyphAtlasBlocking               one 2D array image, view, sampler (GlyphAtlasGpu)
        |           GlyphIndex::build                      RasterKey -> quad, uv, page
        |           updateGlyphAtlasDescriptor             one descriptor set per atlas
        v
   placements (YOUR layout; a shaper fills them one day)   GlyphPlacement: glyph, pen x/y, em size, colour
        |           buildGlyphInstances                    40-byte GlyphInstance records, once for static text
        |           host-visible buffer / TransientBufferPool   the instances, in a buffer with vertex usage
        v
   per frame, in YOUR rendering scope:
        recordSetViewport / recordSetScissor               yours: the glyph draws set neither
        recordGlyphDraw (once per atlas and instance range)   bind (dynamic offset of the slot), draw 4 vertices x N instances
        v
   pixels: shaders output premultiplied colour; the pipeline blends ONE, ONE_MINUS_SRC_ALPHA
```

1. **Bake once.** Both atlases of the example are baked at 32 pixels per em: a signed distance field (range 4 pixels,
   padding 4) and a coverage raster. The hand-built shapes are packed with `asset::packAtlas` like a font's glyphs would
   be (`text_content.hpp`: `packShapes`); with `--font` the field comes from `generateGlyphField` (msdf, from
   `FontRasterizer::outline`) and the coverage from `FontRasterizer::rasterize` (`text_font.hpp`). The five shapes
   need two pages on purpose (three 34 x 34 entries fit a 104 x 40 page): the example then uses the `page` of a
   `GlyphInstance` and the array layers of the atlas image.
2. **Upload and index.** `uploadGlyphAtlasBlocking` is used because the atlas is uploaded once before the frame loop,
   where waiting is the simple and honest choice (its name says it waits). An application that streams atlases uses the
   plan / create / items path with `graphics::prepareUploadBatch` and hands the staging memory to a `RetirementQueue`, as
   `examples/textured_quad` does for its texture. The atlas image is left in `SHADER_READ_ONLY_OPTIMAL`, which is what the
   descriptor write declares. `GlyphIndex::build` is the lookup that `buildGlyphInstances` uses.
3. **Place.** A line is a list of glyphs with an advance each (`TextRow`), placed left to right from a pen position. This is
   plain arithmetic in `rowPlacements`; **it is not shaping.** There is no kerning, no ligature, no cluster, no
   bidirectional text and no fallback face. With `--font` the advance of each glyph comes from the font's metrics
   and nothing else. A shaper (#301) would produce the same `GlyphPlacement` values from real text.
4. **Build the instances.** The static lines (six lines, three sizes of each atlas) are built once with
   `buildGlyphInstances` and written to one host-visible buffer through its mapping (`BufferMemoryIntent::host_sequential_write`,
   one `flush`): a large static text would use `device_local` and an `UploadBatch` instead. The glyph policy is
   `MissingGlyphPolicy::error`: a glyph that is not in the atlas is an error, never an invisible glyph. A distance-field line
   is drawn at any `em_pixels` from the bake (`k = em_pixels / 32`); a coverage line is exact at its bake size (with
   `pixel_snap`, so that texels meet pixels) and uses `CoverageScalePolicy::scale` for the other two, which is blurry by
   design and is the point of the contrast.
5. **Pipeline state.** The example uses the `uniform` placement (`SceneOptions::placement`; the test draws the scene in both). `glyphShaderSpirv` with `glyphVertexShaderFor(placement)` and `glyphFragmentShaderFor(kind, placement)` give the modules (the vertex module is shared),
   `glyphDescriptorSetLayoutDescription(placement)` and `glyphPipelineLayoutDescription(placement)` the layouts, and `glyphPipelineDescription`
   the pipeline, whose blend state is the premultiplied one the shaders need (`glyphBlendAttachmentState`). The pipelines
   depend on the colour format only, so a Swapchain recreation rebuilds them only when the format changes; the extent
   appears nowhere in the scene (the viewport is set from the acquired image every frame, and `Scene::updateFrame` writes it, with the atlas numbers, into the per-draw slots: one slot per atlas, and the dynamic line reuses the field atlas's slot).
6. **The dynamic line.** The frame number in binary (a bar is 1, a ring is 0; digits with `--font`) is rebuilt every frame.
   It follows the recipe of "Instance buffers and the dynamic text recipe": a `graphics::TransientBufferPool`, one buffer
   description for the largest frame, `acquire`, write, `flush`, draw, `submitFenced`, `release` with the receipt, `collect`.
   One thing the example does for you to see: the receipt's fence must stay alive and **must not be reset**, so every frame
   gets a new fence (kept until the pool has seen the frame complete) instead of the one reused fence of the other
   examples. The output line `dynamic-line buffers created=1 reused=N` is the pool's own account of it.
7. **Draw.** In the application's rendering scope, with the viewport and the scissor set by the application,
   `recordGlyphDraw` is called three times (the field lines, the coverage lines, the dynamic line). The clear colour is a
   mid-grey: a blend state that is not premultiplied shows as dark or light fringes against it.

### What the picture shows

From top to bottom, in a mid-grey window: warm lines are the distance field at 32, 64 and 96 pixels per em from the one 32 pixel bake;
blue lines are the coverage raster at 32 (exact), then stretched to 64 and 96; a pink line is the frame number in binary. The
distance-field text stays sharp when it is magnified and when the window is resized; the stretched coverage text blurs.
The offscreen test measures this as the "edge spread" along one scan line over the disc (the sum of 4 t (1 - t) over its pixels, so a pixel half way between the grey and the colour counts 1): at 96 pixels the distance-field disc scores 0.18 on the RTX 4070 Laptop, 0.37 on the Intel RPL-S and 0.48 on lavapipe, the stretched coverage disc 1.91, 2.05 and 2.05.

### Known visual properties

- **Corners of the single-channel `sdf` shapes look rounder the larger they are scaled. This is expected, not a defect.** A
  single-channel distance field stores only the distance to the nearest edge, so a sharp corner is reconstructed as a rounded
  one and the rounding grows with the magnification (the triangle apex at 96 pixels is slightly soft). `psdf` improves corners
  slightly; `msdf` and `mtsdf` preserve them (see "Glyph distance fields (#343)" in [asset.md](asset.md)), which is what the msdf of `--font` is for.
  `examples/text` uses a single-channel `sdf` baseline, so rounded corners at large sizes are the expected result. The owner observed this
  on real hardware (#539).

### How it is verified

- `example.text` (CTest, `--frames 90 --resize-at 30 --require-validation --require-resize`) runs the window: SKIP, never PASS,
  without a window system or when the window system refuses the resize. The gate has no window system, so **the gate
  cannot verify the window path** (Swapchain, resize, presentation, the per-frame fences): that is the hardware
  verification of `docs/development/release-verification.md` (step 3 and the interactive item), and measurements are
  recorded on #539 (2026-12-08, see "Real-hardware verification (#539)").
- `example.text_scene` (CTest, GPU, every usable device, validation layer silent) is what the gate runs: it includes the
  example's own headers and draws the same scene into a 640 x 480 image, which it reads back. It checks the content, the
  clear colour in the corner, the exact colour at the centre of every solid glyph of every static line, the hole of every ring, the sharpness
  contrast above, the bits of the dynamic line for three frame numbers (a bar blended with the alpha of its colour, a ring
  that shows the grey), and that the pool serves ONE buffer for all frames. With the FreeType Adapter it also builds the
  `--font` content from the test font (glyphs A to E) and checks that every line has ink. It does not check the
  window, and it does not compare the picture with a CPU reference (the comparison of `integration.asset_graphics.glyph_render`
  does that for the shaders).
- `--font <file>` is not part of any CTest (there is no font file to depend on); the test font covers the same code.

### Not covered by part 4

- Rotation, 3D or world-space transforms, outline and shadow effects, shaping, bidirectional text, line layout, UI (the example
  draws axis-aligned pixel quads, and its strings and glyph lists are written by hand).
- Atlas growth and eviction, text from a file with a fallback face, colour glyphs in the example (`color_bgra` is covered by
  `integration.asset_graphics.glyph_render`).
- Real-hardware and Wayland verification: manual, recorded in "Real-hardware verification (#539)"; not done for AMD, Apple, mobile GPUs and the `--font` window path.

## Placing shaped text (#301, part 3)

`<terreate/integration/asset_graphics/shaped_placement.hpp>` is the glue between the output of a text shaper (`asset::ShapeResult`: glyphs
in FONT UNITS, see "Text shaping contract (#301)" in [Asset](asset.md)) and the input of this page (`GlyphPlacement`: pixels). It is CPU only
(no Vulkan, no Graphics include), has no hidden state and is the one place that turns font units into pixels for drawing:

```cpp
std::vector<ag::GlyphPlacement> placements;
const ag::PlaceOptions options(ag::PenOrigin{20.0F, 100.0F}, /*em_pixels*/ 32.0F, color,
                               ag::PenRounding::round_pen_to_pixel);
auto placed = ag::placeShaped(shaped, fontSet, options, placements);   // appends
// then, as for any placements: ag::buildGlyphInstances(index, placements, quad_options, instances)
```

`PlaceOptions` has no default for any member: the pen start (on the baseline, pixels, y down), the draw size `em_pixels` (the same for every
font of the result in this version), the colour (copied unconverted) and the rounding.

### The maths, exactly

For a run whose face has `units_per_em` U, and an integer `v` of font units: `px(v) = double(v) * double(em_pixels) / double(U)` in binary64 (the
formula of `asset::fontUnitsToPixels`, with the multiplication feeding a division so no fused multiply-add can change the value).

- **Inside a run the pen is an exact `std::int64_t` count of font units**: 0 at the start of the run, plus each glyph's `x_advance` after it. Nothing
  is ever accumulated in floating point, so a long line has no drift: 100000 advances of 1 unit at 1000 units per em and 16 px per em put the last
  glyph at exactly the float nearest `99999 * 16 / 1000` (a running float sum of 0.016 drifts visibly there; the test asserts the difference).
- **A glyph is drawn at** `x = run_x + px(pen) + px(x_offset)` and `y = origin_y + px(y_offset)`, each quantity converted ONCE from its font units
  and the three added left to right in binary64, then rounded ONCE to float. Offsets are y DOWN, like every length of the contract (a
  positive `y_offset` moves the glyph down) and do not move the pen.
- **Across runs** the one number carried over is the pen as a PIXEL value: the first run has `run_x = origin_x`, and the next run's `run_x` is the
  previous `run_x + px(total advance of the previous run)`, converted with the previous run's OWN `units_per_em`, in binary64. The next run then
  counts its own pen from 0 in its own units. So two runs of 1000 and 2048 units per em each use their own em, and the rounding between runs is
  one binary64 operation per run boundary, not one per glyph. The `y` of a run does not move (`y_advance` is 0 by contract).
- The order of the output is the order of the runs and, inside a run, of the glyphs (visual order, left to right on the screen for both
  directions). This function never reorders runs; a bidi stage would.

### Rounding

`PenRounding::none` keeps the exact position (use it for distance fields, which are drawn at any subpixel position).
`PenRounding::round_pen_to_pixel` rounds the FINAL x and y of every glyph to the nearest integer pixel, HALF UP (`floor(v + 0.5)` in binary64: 2.5 is
3, -0.5 is 0, -1.5 is -1), after the sum above. It is for a coverage atlas drawn at its baked size, whose texels must meet the pixels. Only the
drawn position is rounded, never the pen: no error accumulates along a line, and the gap between two glyphs varies by at most one pixel as the
rounding of their positions differs. The enumerators start at 1, so a zero value is `GlyphInstanceError::invalid_options`.

### Identity and `.notdef`

`GlyphPlacement::glyph` is `ShapedGlyph::glyph` UNCHANGED: the key of the face that supplied the glyph. A glyph shaped with a fallback face has the
fallback's `FontId`, which is the key its bitmap has in the atlas, so the atlas and the renderer need no knowledge of fallback (this is the
identity contract of #203, exercised by `integration.asset_graphics.shaped_freetype`). A glyph flagged `notdef` is placed like any other (its id is
glyph 0 of the face the shaper used, normally the requested face): whether it is drawn is the `MissingGlyphPolicy` of `buildGlyphInstances` and
whether the atlas holds glyph 0.

### Errors and failure behaviour

`placeShaped` APPENDS to `out`; on any failure `out` is exactly as it was (size and contents), and a `std::bad_alloc` propagates with `out`
unchanged. It does not run `asset::validate(ShapeResult, ...)` (that needs the text and limits; `shapeText` already ran it) but checks what its
arithmetic needs:

| Error | When |
| --- | --- |
| `asset::TextShapeError::unknown_font` | a run's font is not a face of the set |
| `asset::TextShapeError::invalid_run` | a run's units are 0 or differ from the face's, or its glyph range is outside the result |
| `asset::TextShapeError::invalid_shape_result` | a glyph's font is not its run's font, `x_advance < 0`, or `y_advance != 0` |
| `GlyphInstanceError::invalid_placement` | a non-finite origin or `em_pixels`, or `em_pixels <= 0` |
| `GlyphInstanceError::invalid_options` | the rounding is not an enumerator |
| `GlyphInstanceError::size_overflow` | a position that is not a finite float, or a pen that does not fit 64 bits |

Glyphs that lie in no run are not placed. A run with no glyphs places nothing.

### The FreeType binding, the consistency test and the example

The glue knows nothing about FreeType. To shape with `SimpleShaper` over real fonts a `GlyphSourceView` is needed, and `FreetypeGlyphSource`
(in `examples/text/text_shaped.hpp`) is the thin binding: one non-owning `FontRasterizer` per `FontId`, `glyphIndex` through
`FontRasterizer::glyphIndex` and `glyphAdvance` through `FontRasterizer::metrics(...).advance_x` (font units, y down). It lives there and not in a
library component because the dependency rules (`tests/cmake/include_boundary_rules.cmake`) forbid an Adapter to include another Adapter and
Asset to include any, and an Integration may only use the public APIs of the components it connects (Asset and Graphics): an application (or an
example) composes the Adapter with the shaper. The same class is reused by `integration.asset_graphics.shaped_freetype`, which with the TrueType and
CFF fixture fonts (one with its `head.unitsPerEm` patched to 2048, so the two fonts have different units per em) shapes a string that needs the
fallback, validates it, checks every glyph's key, glyph id and advance against `FontRasterizer`, compares `placeShaped` with hand-computed
positions in both rounding modes, bakes an atlas through the adapter, and runs `buildGlyphInstances` with `MissingGlyphPolicy::error` (the whole
chain succeeds and each quad is pen plus bearing). A FreeType rasterizer is for one thread at a time, so shaping with this source is
single-threaded. `integration.asset_graphics.shaped_placement` tests the glue without FreeType (hand-built results with units per em 1000 and 2048,
both rounding modes, the failures, 100000 glyphs, and a golden FNV-1a hash of the placement bytes, `0xb6c71a63276ab04e`, the same under the Nix and
the Debian GCC).

The example (`--font <file> [--font <fallback>] --text "<utf8>" [--em <px>]`, see [Examples](../examples.md)) draws a shaped string through this
path with the same glyph renderer. **It is the SimpleShaper**: one glyph per code point, no kerning, no ligatures, no mark positioning, no
bidirectional text and no complex scripts. A direction or script the shaper does not serve is rejected with a named error that the example
prints (`--script Arab` gives `unsupported_script`; the CLI cannot ask for rtl); text of such a script that is declared as Latin is not detected and
is drawn glyph by glyph. HarfBuzz is a later part of #301.

### Not covered by part 3 of #301

- Kerning, ligatures, bidi, line breaking, wrapping and alignment (the plan table in "Text shaping contract (#301)" in [Asset](asset.md) lists
  the parts that remain), a different draw size per font, subpixel positioning of the atlas (the atlas is baked at whole pixels), vertical text.
- A GPU draw of the shaped example on real hardware and on Wayland (manual; see the release verification).

## Placing laid-out text (#301, part 4)

`placeLayout(shaped, layout, fontSet, options, out)` (in `shaped_placement.hpp`, CPU only) places the glyphs of an `asset::TextLayout` (lines made by `asset::layoutLines`, see "Line wrapping and alignment" in [Asset](asset.md)) like `placeShaped` places a whole result, line after line:

```cpp
auto laid = asset::layoutLines(shaped, breaks, fontSet, layoutOptions, limits);
const ag::PlaceLayoutOptions options(ag::LayoutOrigin{20.0F, 40.0F}, color, ag::PenRounding::round_pen_to_pixel);
auto placed = ag::placeLayout(shaped, *laid, fontSet, options, placements);   // appends
```

- The origin is the TOP LEFT corner of the layout box (y down), not a pen: a line's pen starts at `origin_x + line.x_offset_px` and its baseline is `origin_y + line.baseline_y_px`, both added in binary64. The size is `layout.em_pixels` (the one the lines were measured at), so measuring and drawing cannot disagree; the colour and the `PenRounding` are as in `PlaceOptions` (rounding is half up on the final position, the pen is not rounded).
- The pen RESTARTS at 0 at the first glyph of each line, also inside a run (a line may start in the middle of a run). Inside a run segment of a line the pen is an exact `int64` count of font units, each quantity is converted once with the run's own `units_per_em`, and the pen carried from one run segment to the next is a pixel value: exactly the maths of `placeShaped` (the implementation shares it, and the placements of `placeShaped` are byte-identical to before). For a single line `placeLayout` equals `placeShaped` with the pen on that line's baseline, which a test checks byte for byte.
- Hanging glyphs (trailing spaces, the line terminator) are placed like any other glyph of the line. A terminator's `.notdef` glyph would be drawn as a box: let `buildGlyphInstances` skip it (`MissingGlyphPolicy::skip`) or keep it out of the atlas.
- Checks: the origin is finite (`GlyphInstanceError::invalid_placement`), the rounding is an enumerator (`invalid_options`), the layout is finite, with a size above 0 and non-empty, ascending, non-overlapping lines inside the glyphs of `shaped` (`asset::TextShapeError::invalid_text_layout`), and the runs and glyphs `placeShaped` checks. That the layout was made from THIS result cannot be checked beyond the ranges. Strong guarantee: on failure `out` is as it was. A layout without lines appends nothing.

## Placing bidirectional lines (#560, part 2)

`placeBidiLayout(shaped, layout, fontSet, options, out)` (in `shaped_placement.hpp`, CPU only) places the glyphs of an `asset::BidiTextLayout` (lines made by `asset::layoutBidiLines`, see "Bidirectional lines" in [Asset](asset.md#bidirectional-lines-560-part-2)) with the maths and the options of `placeLayout`. `placeLayout` itself is unchanged (it is for `layoutLines`, where a line is a range of glyphs); use this one for mixed or right-to-left text.

```cpp
auto laid = asset::layoutBidiLines(shaped, text, utf8, paragraphs, breaks, fontSet, bidiOptions, limits);
const ag::PlaceLayoutOptions options(ag::LayoutOrigin{20.0F, 40.0F}, color, ag::PenRounding::none);
auto placed = ag::placeBidiLayout(shaped, *laid, fontSet, options, placements);   // appends
```

- A line is placed SEGMENT by segment in the visual order of `BidiLine::segments`, left to right, each segment glyph by glyph in glyph order. The pen of a line starts at `origin_x + line.x_offset_px` (the left edge of the line, a hanging space at the left of a right-to-left line included, so it can lie outside the box) and its baseline is `origin_y + line.baseline_y_px`. Inside a segment the pen is an exact `int64` count of font units, every quantity is converted once with the run's own `units_per_em` at `layout.em_pixels`, and the pen carried from one segment to the next is a pixel value: the `placeLayout` rule with "segment" for "run segment". The stored `LineSegment::x_px` and `width_px` are not read (they are the same sums rounded to float, for the caller's own use).
- For a pure left-to-right text the placements are exactly those of `placeLayout` (tested on random texts, both roundings).
- A segment is a contiguous glyph range of one run. A right-to-left run broken over two lines is placed as two segments, the first line's being the glyph tail of the run.
- Checks: the origin is finite (`invalid_placement`), the rounding is an enumerator (`invalid_options`), `layout.em_pixels` is finite and above 0, every line has a finite offset and baseline and at least one segment, and every segment is non-empty, names a run of `shaped` and lies inside that run's glyph range (`asset::TextShapeError::invalid_text_layout`), and the runs and glyphs `placeShaped` checks. Strong guarantee as `placeLayout`: on any failure `out` is as it was.
- Mirroring is not done here: a mirrored glyph is the shaper's choice and is already in the glyph key.

## What is not covered

- What parts 2, 3 and 4 leave out is listed in "Not covered by part 2", "Not covered by part 3" and "Not covered by part 4".
- Complex-script shaping beyond what the shaper does (the rest of #301 and the application); bidirectional lines are "Placing bidirectional lines" (no caret or selection mapping, no justification); the SimpleShaper glue is "Placing shaped text".
- Colour handling: the instance colour is not converted; `color_bgra` glyphs are indexed and placed like
  coverage glyphs, their pixel interpretation is the upload (part 2) and the shaders (part 3).
- `GlyphInstanceError` has no `kind_mismatch`: the kind of every glyph is that of the atlas, and
  `asset::validate(GlyphAtlas)` already refuses an entry of another kind.
