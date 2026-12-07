# FreeType Adapter: opening faces, glyph metrics, coverage rasterization and outlines (#527)

`Terreate::AdapterAssetFreetype` opens **one face** of an in-memory TrueType or OpenType font with
[FreeType](https://freetype.org) and describes it as an `asset::FontFace` (metrics, names, Unicode coverage, flags), checked by
`asset::validate` before it is returned. It implements the font contracts of Asset ([Font and glyph data contracts](asset.md));
Asset does not link it or need it. FreeType is a **private** backend: no public header includes a FreeType header, and the Adapter
depends on `Terreate::Asset` (and Core through it) only, so an Asset-only consumer never needs FreeType.

```cpp
#include <terreate/adapter/asset_freetype/rasterizer.hpp>

namespace ft = terreate::adapter::asset_freetype;

terreate::asset::FontSource source;
source.bytes = font_bytes;                       // borrowed, copied at open
ft::FontOpenOptions options;
options.id = terreate::asset::FontId{1};         // required, not 0
auto opened = ft::FontRasterizer::open(source, options);
if (opened) {
  const terreate::asset::FontFace &face = opened->face();   // owning value, already validated
}
```

This page covers the Adapter parts of the Issue: build foundation and opening (part 1), glyph lookup, glyph metrics and coverage
rasterization with the hinting policy (part 2, [below](#glyph-lookup-and-metrics)), and glyph outlines as the Asset `GlyphOutline`
(part 4, [below](#outlines)). Distance fields are not here: the CPU generator is part of Asset ([glyph distance fields, #343](asset.md#glyph-distance-fields-343)) and consumes the outline; this Adapter adds no distance-field type.

## Responsibility and non-goals

It reads bytes it is given. It never opens a file, creates no thread, keeps no global state and reads no environment variable.
Non-goals: parsing formats FreeType could read but this Adapter does not open (Type 1, CID, PFR, Type 42, Windows FNT, PCF, BDF),
decompressing WOFF, shaping (#301), loading bitmap strikes, color glyph tables, variation axes, and sandboxing FreeType.

## Formats

| Signature | Container | Behavior |
| --- | --- | --- |
| `0x00010000`, `true` | `ttf` | opened |
| `OTTO` | `otf` (CFF outlines) | opened; tested with a programmatic OpenType/CFF fixture (cubic outlines, [below](#opentypecff-fonts-534)): the face reports `freetype.format` `CFF`, `freetype.container` `otf` |
| `ttcf` | `ttc` | opened; `face_index` selects the face |
| `wOFF` | `woff` | **always refused**: `unsupported_container` naming `woff`; supply the decompressed sfnt |
| `wOF2` | `woff2` | **always refused**, naming `woff2` |
| anything else | `unknown` | `unsupported_container` |

`inspectFontContainer(bytes)` reads the signature (and, for a collection, the face count) without calling FreeType. If
`FontSource::container` is not `unknown` and contradicts the signature, `open` fails with `container_mismatch` (also when the bytes
are WOFF and the source says `ttf`). `face_index` must be below the face count, which FreeType reports by opening with index -1;
the count must be at most `FontLimits::max_faces`; a nonzero upper 16 bits (FreeType's named-instance selector) is
`invalid_face_index`. Only scalable faces are accepted (`unsupported_font_kind` otherwise); bitmap strikes are never loaded. A face
with color tables sets `flags.color` and an `unsupported` entry `color_glyphs`; a face with variation data sets `flags.variable` and
an `unsupported` entry `variable_axes` (the default instance is described, no axis is ever set); no Unicode character map gives
empty coverage and an `unsupported` entry `cmap.no_unicode`.

## The FontFace mapping

All numbers are font units, y up. `units` is `units_per_EM` (0 is rejected by `validate`); `ascender`/`descender` are the face's;
`line_gap = max(0, height - (ascender - descender))` with the custom entry `freetype.line_gap_clamped` (the raw value) when clamped;
`cap_height`/`x_height` come from the OS/2 table only when its version is at least 2 and the value is not negative; the underline
values are the face's, and **both are empty when both are 0** (a face without a `post` table states no underline; FreeType reports
the position as the `post` value minus half the thickness); `glyph_count` is the glyph count; family and style are cut at
`FreetypeLimits::max_name_bytes` (256) at a UTF-8 boundary, with `freetype.family_truncated` / `freetype.style_truncated`.
Coverage comes from the Unicode character map (`FT_Get_First_Char`/`FT_Get_Next_Char`), merged into ranges; more than
`FontLimits::max_coverage_ranges` ranges stops with `limit_exceeded`; the iteration is capped at 0x110000. Custom entries, in order:
`freetype.version`, `freetype.format`, `freetype.container`, `freetype.face_index`, `freetype.num_faces`,
`freetype.postscript_name` (when present), then the cut and clamp markers.

## How the library is created: memory budget and modules

`FT_Init_FreeType` reads the `FREETYPE_PROPERTIES` environment variable (a hidden input), so it is **not used**. The Adapter calls
`FT_New_Library` with its own `FT_Memory` and `FT_Add_Default_Modules`, never `FT_Set_Default_Properties`. The allocator counts the
bytes FreeType holds **at once** (not the sum over all allocations: a long-lived rasterizer that allocates and frees would otherwise
run dry) against `FreetypeLimits::max_memory_bytes` (default 64 MiB); an allocation that would exceed it, or that the system
refuses, returns null and the operation reports `out_of_memory` (any refused allocation does, whatever FreeType made of it). The
copy of the input is not part of the budget (it is bounded by `DecodeLimits::max_input_bytes`; inputs of 2 GiB and more are always
`input_too_large`). After the default modules are added, `type1`, `t1cid`, `pfr`, `t42`, `winfonts`, `pcf`, `bdf` and `autofitter`
are removed (a module that is missing is ignored): the formats are not opened and the auto-hinter is not available.
**Known effect:** a FreeType built with dynamically loaded HarfBuzz tries to load `libharfbuzz` when the auto-fitter module
is *added*, before it is removed; removing it stops its use, not that load attempt (observed with the nixpkgs build, with
`LD_DEBUG=libs`: one failed search per library creation when HarfBuzz is not on the loader path). Which HarfBuzz is loaded then
depends on the dynamic loader's search path.

Opening does not load glyphs. The hinting policy is [below](#hinting).

## Glyph lookup and metrics

```cpp
auto glyph = rasterizer.glyphIndex(U'A');                      // Result<GlyphId>; unmapped is GlyphId{0} (.notdef)
auto metrics = rasterizer.metrics(*glyph);                     // Result<GlyphMetrics>, font units, y DOWN
```

`glyphIndex` uses the Unicode character map only (selected at open); a value above U+10FFFF, a surrogate, a code point the map lacks and
every code point of a face without a Unicode map give `GlyphId{0}`. It is a `Result` only because a moved-from object reports
`invalid_rasterizer`.

`metrics` loads the glyph with `FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP`, so the numbers are font units and
independent of any size set before. `bearing_x` is `horiBearingX`, **`bearing_y = -horiBearingY`** (y down: a glyph above the baseline
is negative), `width` and `height` are FreeType's, `advance_x` is `horiAdvance`, `advance_y` is `vertAdvance` only when
`face().flags.vertical` and 0 otherwise, `has_outline` is true when FreeType loaded an outline, `is_color` is always false and `custom` is
empty. The space has width 0, height 0 and an (empty) outline. The result is checked with `validate(GlyphMetrics, FontFace)`; a glyph
at or above the glyph count is `asset::FontError::glyph_out_of_range`, a value outside int32 `size_overflow`.

## Rasterization

```cpp
asset::FontScale scale;
scale.em_pixels = 16.0F;                                       // required: no default is valid
auto bitmap = rasterizer.rasterize(*glyph, ft::RasterizeOptions{scale, ft::HintingMode::none, ft::defaultRasterLimits()});
// Result<std::optional<GlyphBitmap>>: nullopt for a glyph without ink
```

All three members of `RasterizeOptions` are required (its constructor takes all of them). The result is a `GlyphBitmap` of kind
`coverage`, `r8`, linear, alpha none, one 2D layer and one mip level with no row padding, key `{face id, glyph}`, accepted by
`validate(GlyphBitmap)` and by `validate(GlyphAtlas, ...)` once placed in a page (the tests do that). A glyph without ink (the space)
has **no bitmap**: the result is `std::nullopt`, because a `GlyphBitmap` cannot be empty.

**Conventions.** The pen origin is the integer pixel position: there is **no subpixel offset** (a caller that wants one needs a
later part). The bitmap is the outline's control box rounded outwards to whole pixels. `bearing_x_px` is FreeType's `bitmap_left`;
`bearing_y_px` is **`-bitmap_top`**, the y of the bitmap's top edge relative to the baseline, y DOWN, as the `GlyphBitmap` contract
says (so 'A' at 16 px/em is `-12`). Rendering is `FT_RENDER_MODE_NORMAL` only: no LCD (`FT_Library_SetLcdFilter` is never called), no
gamma, no stem darkening, no emboldening or slant, no variable instance, no color strike.

**Size.** `em_q6 = asset::quantizeEmPixels(em_pixels)` is the 26.6 value a `RasterKey` carries, and the face is sized with
`FT_Set_Char_Size(em_q6, em_q6, 72, 72)`, so the ppem is `em_q6 / 64` exactly and **one `RasterKey` is one bitmap** (16.0 and
16.0039 give the same bytes; the tests check it). `em_pixels` must pass `validate(FontScale)` and the quantization
(`invalid_scale`, `size_overflow` of Asset).

**Limits** (`RasterLimits`, per call; defaults from `defaultRasterLimits()`): `max_em_pixels` 1024 (compared after quantization, must be
in (0, 16384] or the call is `invalid_option`; above it is `FreetypeError::limit_exceeded`), `max_bitmap_dimension` 2048 and
`max_bitmap_pixels` 4194304 (`asset::DecodeError::dimension_exceeded` / `pixel_count_exceeded`, checked with `asset::checkImageSize`).
The outline's bounds are `FreetypeLimits::max_outline_points` (65535) and `max_contours` (4096), fixed at open and checked on the
loaded outline (composites included): above them is `limit_exceeded`. The size of the bitmap is computed from `FT_Outline_Get_CBox`
**before** `FT_Render_Glyph` is called, checked against the limits and against the memory budget that is still free
(`FreetypeError::out_of_memory`), so a hostile glyph does not make FreeType allocate a huge bitmap. A glyph that FreeType loads
as something other than an outline is `FreetypeError::unsupported_glyph` (no fixture: not tested). A failed call leaves the object
usable (a refused allocation is forgotten at the start of the next call).

**Order of the checks:** valid object, scale, limits, glyph range, FreeType load, glyph kind, outline points and contours, bitmap size
and budget, render.

### Hinting

`RasterizeOptions::hinting` is `HintingMode::none` or `HintingMode::font_native`; there is no default. `FontScale::hinting_hint` is
**ignored** by this API (it is a hint for backends; `HintingMode` is the explicit control).

| Mode | Load flags | Meaning |
| --- | --- | --- |
| `none` | `FT_LOAD_NO_HINTING \| FT_LOAD_NO_AUTOHINT \| FT_LOAD_NO_BITMAP` | the scaled outline is rendered as it is |
| `font_native` | `FT_LOAD_NO_AUTOHINT \| FT_LOAD_NO_BITMAP` | the font's own hinting runs |

The automatic hinter is **not** a mode: the Adapter removes the module. `font_native` executes the font's bytecode in FreeType's
interpreter: **a larger attack surface than `none`, and not the default.** Use it only for fonts you trust. A TrueType font with
`head.flags` bit 3 makes FreeType round the size to a whole ppem in this mode, as the TrueType specification asks (16.4 renders as 16):
two different `RasterKey`s can then give one bitmap. The effective mode is recorded in the bitmap's `custom` as `freetype.hinting`.

**What the tests show about hinting, honestly:** the fixture has no hinting instructions, so `none` and `font_native` give identical
pixels. That proves the `font_native` path loads, sizes and renders like `none`; it does **not** prove that real hinting works or
changes anything.

**R1, head.flags bit 3 (verified by running on FreeType 2.14.3 and 2.13.3):** with `FT_LOAD_NO_HINTING` FreeType uses the unrounded
scale even for a font with bit 3, so the unflagged and flagged fixtures render identically at 16.4, 16.5, 20.5 and 23.7 px/em. No
switch to an unscaled load with an own transform was needed, and `none` keeps the `FT_Set_Char_Size` path.

## Outlines

```cpp
auto outline = rasterizer.outline(terreate::asset::GlyphId{2},
                                  ft::OutlineOptions(terreate::asset::defaultOutlineLimits()));
// outline->contours, segments: line / quadratic / cubic, font units, y DOWN
```

`outline(GlyphId, const OutlineOptions &) -> Result<asset::GlyphOutline>` returns the vector outline of a glyph as the plain
Asset value (no FreeType type leaves the Adapter). `OutlineOptions` has one required member, the Asset `asset::OutlineLimits`
(constructor-required, no default, like `RasterizeOptions`). Like the other members it is not `const` and is for one thread.

**Loading.** The glyph is loaded with `FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP`, the same flags as `metrics`: the
numbers are the font file's integers (a composite is already resolved by FreeType), no size is involved and **no font program runs**.
A glyph whose format is not an outline is `unsupported_glyph`; this is the same test as `GlyphMetrics::has_outline`, so a glyph
without `has_outline` always fails, and one with it succeeds unless a limit or an error below applies.

**Conversion rules.** The contours are read with FreeType's own rules (`FT_Outline_Decompose` in the private backend, shift 0, so
nothing is scaled or rounded by it); the Adapter writes the callbacks' result into the contract.
- An on-curve point ends a `line`; a quadratic (TrueType) off-curve point is the control of a `quadratic` whose end is the next
  on-curve point; between **two consecutive quadratic off-curve points the implied on-curve point is their midpoint**, which ends
  the first quadratic and starts the next; two cubic off-curve points and the following on-curve point make a `cubic`.
- A contour that **starts with an off-curve point** starts at its last point when that is on-curve (the point is then not a segment
  end of its own except through the implicit closing); when both the first and the last point are off-curve it starts at the midpoint of the
  two and its last quadratic ends there.
- **Rounding.** A midpoint is `(a + b) / 2` in FreeType's integer arithmetic on the font file's y-up numbers: an odd sum is
  truncated **toward zero**, then y is negated. The half font unit that is lost is FreeType's behavior, not the Adapter's choice. The
  test pins it (the fixture's glyph H: `(0 + -767) / 2 = -383`, so the start is `y = +383` y down, not 384). A TrueType glyph with
  an odd sum is therefore up to half a unit away from the exact curve, in font units.
- **y is negated** for every point and the order of contours, points and segments is kept. `fill_rule` is `non_zero` (the TrueType and
  CFF drivers never set FreeType's even-odd outline flag, so the flag is not consulted; the CFF driver does set `FT_OUTLINE_REVERSE_FILL`, which changes no coordinate and not a non-zero fill, and is not consulted either). Unused points are `{0, 0}`; `custom` is empty.
- **Closing.** Every contour is `closed`. FreeType reports a final line back to the start for every contour that does not end in a
  curve; the contract closes implicitly, so that line is **not stored**, with one exception: a contour that would be left without a
  segment (a one-point contour) keeps one zero-length `line`. A contour that ends with a curve back to the start (the
  both-ends-off-curve case) has no closing line to drop. A glyph that repeats its first point as the last stays as the font wrote it
  (a zero-length line before the implicit one): `validate` accepts it.
- A glyph with an outline but no ink (a space) gives a valid outline with **zero contours**.

**Direction, measured.** TrueType outer contours are clockwise and holes counter-clockwise in the font file's y-up plane; negating y
reverses both. On the fixture the signed area `S` (as the `GlyphOutline` documentation defines it) is: rectangle A
`S = +786432 = 2 * 512 * 768`, the triangle C `+491520`, the `.notdef` outer contour `S > 0` and its hole `S < 0`
(`2 * 768 * 768` and `-2 * 640 * 640`). So **outer `S > 0`, holes `S < 0`** in the contract's coordinates for TrueType, as the
Asset contract states. For CFF the signs are the opposite and were **measured** on the OpenType/CFF fixture:
[OpenType/CFF fonts](#opentypecff-fonts-534).

**Limits and their order.** After the load: a non-outline glyph is `unsupported_glyph`; then FreeType's outline is checked against
`FreetypeLimits::max_outline_points` and `max_contours` (`FreetypeError::limit_exceeded`, set at open, the same check as
`rasterize`); then its contour count against `OutlineOptions::limits.max_contours` (`asset::FontError::outline_limit_exceeded`); then
the outline is converted and `asset::validate(outline, options.limits, face)` runs, which counts the points as the contract does
(a quadratic is 2 points, and an implied midpoint is an extra point that the font does not have: the fixture's F has 5 points in the
font and 6 as an outline) and reports `outline_limit_exceeded` for them. **When both limit sets are exceeded the `FreetypeLimits`
error wins**, because it is checked first and keeps `rasterize` and `outline` consistent. The work and memory of a conversion are
bounded by the `FreetypeLimits` check, which comes before it.

**Overflow.** A coordinate that does not fit int32 after the negation is `asset::FontError::size_overflow` (the same error as
`metrics`); a coordinate that fits int32 but is beyond `asset::outline_coordinate_limit` (2^29) is the `validate` error
`asset::FontError::invalid_outline`. TrueType coordinates are 16-bit, so the fixture cannot reach either: both paths are
**untested** (no fixture).

**What is not covered.** `unsupported_glyph` (no non-outline fixture), a contour that FreeType refuses (`malformed_font` from the
decomposition), a one-point contour, and out-of-memory while converting (the vectors use the system allocator, not the FreeType
budget). The CFF-specific gaps are listed with the CFF section below. The consistency of the conventions between
`metrics`, `rasterize` and `outline` IS tested end to end: a trivial exact fill (non-zero winding sampled at the pixel centers) of the
outline of A and of the `.notdef` (hole included) at 16 px/em gives exactly the pixels of FreeType's bitmap, and a mirrored A would not;
the same fill is run for the CFF fixture.

## OpenType/CFF fonts (#534)

The CFF path (`OTTO`, cubic outlines through `FT_Outline_Decompose`) is tested with a second programmatic font from
`tests/font_fixture_builder.hpp` (`buildCff`, no external font file): an `OTTO` sfnt with `head`, `hhea`, `maxp` (version 0.5), `hmtx`,
`cmap` (format 4), `name`, `post` (format 3), `OS/2` (version 4) and a `CFF ` table (Header, Name INDEX, Top DICT INDEX, String INDEX,
empty Global Subr INDEX, charset, CharStrings INDEX, Private DICT) with Type 2 charstrings. The units are 1024 per em, like the TrueType
fixture, so the rectangle A has the same geometry in both fonts. Its nine glyphs: `.notdef` (a box), the space (a width operand
and `endchar` only), A (a rectangle: `hmoveto`, `hlineto`), B (a triangle: `rmoveto`, `rlineto`), C (two cubic segments with exact
control points: `rrcurveto`, and lines), D (an outer box and a hole), E (an L shape with `hstem`/`vstem` and alternating
`hlineto`), F (a 1280-unit bar: `vmoveto` with a width operand, 16-bit numbers) and G (an oval of four cubics that ends at its start
point). Every number encoding is used. No `hintmask`, subroutine, flex, `hhcurveto` or `vvcurveto`.

**What FreeType's CFF driver requires** (probed one table or CFF piece at a time on 2.14.3 and 2.13.3; recorded at the top of the
builder). Mandatory to open: `hhea`, `hmtx` and `CFF ` (a missing table is `malformed_font`), and the Top DICT's `CharStrings`
offset. **Not** required: `head` (an OTF without it opens as a bare CFF with `units_per_em` 1000, the ascender and descender of the CFF
FontBBox and the CFF's own name; a valid face but not the font's own values), `maxp` (the CharStrings INDEX gives the glyph count),
`cmap`, `name`, `post`, `OS/2`, the Top DICT's `charset` (ISOAdobe is used) and `Private` (no widths: the advances come from `hmtx`),
and any `hstem`/`vstem`. TrueType tables under the `OTTO` signature, and a CFF table under the TrueType signature, are refused with
a named error.

**Differences from the TrueType face**, as measured. Without a `cmap` table FreeType builds a Unicode character map from the glyph
names of the charset, so the coverage is still the space and A..G (plus U+00A0, which FreeType maps to the glyph named `space`) and
`cmap.no_unicode` is not reported; a TrueType font without `cmap` has no coverage. The face flags have `glyph names` and no
`hinter`. FreeType's outlines of a CFF glyph carry `FT_OUTLINE_REVERSE_FILL` (flags `0x104`), which the Adapter ignores. The PostScript
name and the names come from the `name` table, not from the CFF Name INDEX.

**Verified** (`adapter.asset_freetype` and `adapter.asset_freetype_field`, with analytic expectations from the builder's geometry):
- `open`: every `FontFace` value (`freetype.format` `CFF`, container `otf`, names, metrics, coverage, flags); the declared-container
  rules for `OTTO` (`otf` accepted, every other declared container `container_mismatch`); `inspectFontContainer` reads `otf`; each
  optional and mandatory table as above; `head.flags` bit 3 changes nothing.
- `metrics` of every glyph (font units, y down), equal to the TrueType rectangle's for A.
- `outline`: **cubic segments with the exact control points** after the y flip (C: `(653,0) (768,-172) (768,-384)` and
  `(768,-596) (653,-768) (512,-768)`; G: four cubics), lines for the rectangles, the L shape and the box, the closing rule (the
  implicit closing line is not stored; a contour that ends with a curve to its start, G, has four segments and no extra line), contour
  order, the empty space, the control box equal to the metrics' box, `validate`, the limits (a cubic counts 3 points; G has 12 points
  in FreeType, whose decomposition drops the repeated closing point, and 13 as an outline: the last cubic ends at the start), determinism.
- **Direction, measured: outer `S < 0`, holes `S > 0` in the contract's y-down coordinates for CFF**, the opposite of TrueType and
  exactly what the Asset contract states (A `S = -786432`, B `-491520`, the box `-1179648`, D's outer contour `-1179648` and its
  hole `+819200`, E `-524288`, F `-655360`; the curved glyphs C and G have `S < 0`). **The contract documentation needed no
  correction**; its "expected" CFF row is now measured. A TrueType contour read backwards from its start is the CFF contour (the
  rectangle, the triangle and the box with a hole), with the negated signed area.
- `rasterize`: the pixel-aligned rectangle A, the L shape E, the bar F and the box with a hole D are exact bytes at 16 px/em, and A at 32;
  the triangle B and the curved glyphs C and G are checked by bounding box, corner pixels, symmetry and the area of the geometry (the
  cubics sampled finely) with a per-shape bound; the TrueType and CFF versions of the same shape give the same bitmap where the
  geometry is aligned and bitmaps within 2 levels elsewhere (1 measured) (FreeType's integer arithmetic depends on the edge order); hinting
  `font_native` gives valid bitmaps (and, at the sizes tried, mostly the same pixels as `none`: the Adobe engine only has the stems of E
  to work with).
- The end-to-end fill: the non-zero filler of the tests applied to the CFF outline gives FreeType's bitmap pixel for pixel for A, E, F, D
  (hole included) and `.notdef` at 16 and 32 px/em (a one-pixel shift and a mirrored y are detected), and agrees with FreeType's
  coverage outside the anti-aliased middle for the cubic glyphs C and G (cubics flattened by the test): the y flip and the scale agree
  for the CFF path.
- Hostile input: every byte flip of the OTF through `open`, `metrics`, `outline` and `rasterize`, and every truncation through `open`, is a named error or a valid value.
- The distance fields (`adapter.asset_freetype_field`): `sdf` and `msdf` (all three error corrections) of A, C, D and G with
  `ContourDirection::outer_area_negative` against FreeType's coverage under the same policy as the TrueType glyphs (the pixel-aligned
  glyphs binarize identically at every pixel; at most a tenth of the edge band, and 4% of all pixels for the oval at 16 px/em, differ for
  the curves, the asserted bound is 1 px from the boundary, 0.06 px measured), and `sdf`, `psdf`, `msdf` and `mtsdf` bytes identical whether `outer_area_negative`
  (right for CFF), `outer_area_positive` (wrong) or `from_largest_contour` is declared, with no contour falling back to the declaration.

**FreeType 2.14.3 (Nix) and 2.13.3 (Debian 13).** Every assertion of the CFF tests holds on both. The bitmaps are byte-identical: the
FNV-1a hashes and coverage sums of the CFF glyphs B, C, D and G at 16 and 23.7 px/em logged by `adapter.asset_freetype` are equal on the two
releases, as are the coverage deviations and the number of `font_native` bitmaps equal to `none` (14 of 32). The table requirements (which
tables are optional, the `head`, `cmap` and `charset` fallbacks) were asserted on both. No difference was found.

**What is not covered by the CFF fixture:** hinting operators (`hintmask`, `cntrmask`, `hstemhm`, `vstemhm`; the stems of E
are declared but the font is rasterized with `none` and nothing checks the Adobe engine's hinting), subroutines (local and global,
and their bias), `flex`, `hhcurveto`/`vvcurveto`/`hvcurveto`/`vhcurveto`/`rcurveline`/`rlinecurve`, the `seac` form of `endchar`,
CID-keyed CFF, CFF2 and variable fonts, a `FontMatrix`, a charstring whose width conflicts with `hmtx`, glyph names through the String INDEX,
OpenType layout tables, a CFF glyph with coordinates beyond the 16-bit range, and real-world fonts. The fixture is a minimal font
built to isolate the Adapter's conversion; it says nothing about how FreeType's CFF engine treats fonts it was not built for.

## Determinism

The same bytes, face index and options give the same `FontFace` (the tests open twice and compare every member), on one FreeType
release. Different FreeType releases may report different names, underline values or coverage for the same font.

Rasterization: FreeType's smooth rasterizer works in **integer** 26.6 / 24.8 arithmetic, so the same FreeType release and build gives the
same bytes for the same bytes of font, glyph and 26.6 size. The tests compare two rasterizers and two calls byte for byte. **Measured: the
fixture's B, C and D at 16 and 23.7 px/em gave byte-identical bitmaps (same sums and FNV hashes) on FreeType 2.13.3 (Debian) and 2.14.3
(Nix).** Different releases can still differ by one or two coverage levels (the version is in the face's `freetype.version`, and the
test log prints it with a sum and a hash of a few bitmaps). Golden policy used by the tests: **exact bytes** only where every edge lies on a
pixel boundary (the rectangle A at 16 and 32 px/em, the .notdef ring) or where the area is an exact fraction of 1/256 (the rectangle B's
edges, +-1 for the product corners); **bounds** for the triangle and the curve (bounding box, the total coverage within 0.6% and 1.5% of the analytic
area, which FreeType puts slightly below because a full pixel is 255 and a partial one is rounded down, top-bottom symmetry within 2 levels,
growth with the size); never a hash of a diagonal or curved glyph.

## Hostile input

**FreeType is not sandboxed and has no time bound. This Adapter is a baseline decoder, not a hardened one.** Untrusted fonts
should be processed in a separate, restricted process. The minimum FreeType 2.13.3 does not remove all vulnerabilities that are
known or unknown. What the Adapter does bound: the input size, the face count, the coverage range count, name lengths, and
FreeType's memory (above). The tests open every truncation and many byte flips of the fixtures with tight limits: each result is
a named error or a face that passes `validate`, with no crash (the OpenType/CFF fixture is included); this is a smoke test, not a proof.

## Threading and ownership

`FontRasterizer` is move-only and owns **one** `FT_Library`, **one** `FT_Face` and a private copy of the bytes. One object is for
one thread at a time: its methods are not safe for concurrent calls, even `const` ones (and `glyphIndex`, `metrics`, `rasterize` and `outline` are not
`const`, because they change FreeType's face state: size and glyph slot), and there is no internal mutex. Parallel use
is one `FontRasterizer` per thread (FreeType keeps no process-wide state here; the test runs two threads). A moved-from object
reports `valid() == false`, `check()` fails with `invalid_rasterizer`, and `face()` returns an empty description (id 0).

## Supply, version and minimum

FreeType is **not bundled**. It publishes `freetype2.pc` and an optional CMake package, but the pkg-config `Version` is a libtool number
(Debian 13's FreeType 2.13.3 says 26.2.20), so the Adapter finds it by files like shaderc and reads the release from the
`FREETYPE_MAJOR/MINOR/PATCH` macros of `include/freetype2/freetype/freetype.h`.

| Where | How |
| --- | --- |
| the Nix devShell | `FREETYPE_DIR` (set by `flake.nix`): a merged tree of the `dev` and `lib` outputs of `freetype` (2.14.3) |
| Debian 13 | `apt install libfreetype-dev` (2.13.3); the standard search finds `/usr/include/freetype2` and `libfreetype.so` |
| anywhere else | `-DTERREATE_FREETYPE_DIR=<root>` (or `export FREETYPE_DIR=<root>`) with `include/freetype2/freetype/freetype.h` and the library below `lib`, `lib64` or `lib/<multiarch>`; or `CMAKE_PREFIX_PATH` |

The order is the cache variable, the environment variable, then the standard search; the first that is set decides and a set but
unusable value is an error, never a fall-through. Only the **shared** `libfreetype` is accepted (a static `.a` alone is "not
found"). `TERREATE_BUILD_ADAPTER_ASSET_FREETYPE` is on by default only when Asset is on and a FreeType of at least **2.13.3** is
found; asking for it otherwise is a configure error. At open the loaded library's `FT_Library_Version` is compared with the headers'
release, and a difference is `backend_version_mismatch`. The installed package finds FreeType again for this component only
(by the same rules), defines the private imported target `terreate_freetype_backend`, records no build path and installs no
FreeType header or library. Tested releases: 2.13.3 and 2.14.3; older ones are refused, others are untested.

## License

FreeType is used under the **FreeType License (FTL)**, not the GPL option. The FTL requires that **binary distributions that
contain FreeType credit it** in their documentation, for example: "Portions of this software are copyright (c) The FreeType Project
(www.freetype.org). All rights reserved." Because FreeType is a shared library found on the system, the obligation falls on whoever
ships the library together with an application. The FTL text is part of the FreeType distribution (`docs/FTL.TXT`).

## Errors

`FreetypeError` (category `terreate.adapter.asset_freetype`, values from 1, append-only): `malformed_font`,
`unsupported_container`, `unsupported_font_kind`, `unsupported_glyph` (a glyph that is not an outline), `invalid_face_index`,
`container_mismatch`, `invalid_option` (also an unusable `RasterLimits::max_em_pixels`), `out_of_memory`, `limit_exceeded` (face count,
coverage ranges, outline points and contours for `rasterize` and `outline`, `max_em_pixels`), `backend_failure` (the
FreeType error code is in the message; the raw code is not API), `backend_version_mismatch`, `invalid_rasterizer`. Size failures
are the shared `asset::DecodeError::input_too_large` (input) and `dimension_exceeded` / `pixel_count_exceeded` (bitmap); description
failures are `asset::FontError` (for example `limit_exceeded` for the glyph count, `zero_units_per_em`, and for glyphs
`glyph_out_of_range`, `size_overflow`, `invalid_scale`, and for outlines `outline_limit_exceeded` and `invalid_outline`).

## Tests

`adapter.asset_freetype` (CPU-only) opens fixtures built at test time by `tests/font_fixture_builder.hpp` (a minimal TrueType
with the glyphs .notdef, space, a pixel-aligned rectangle, a non-aligned rectangle, a triangle, a quadratic curve and a composite,
plus a two-face collection and variants). The builder's tables were checked against FreeType 2.14.3: `head`, `hhea`, `hmtx` and
`loca` are needed to open, `maxp` and `glyf` for any glyph; `cmap`, `name`, `post` and `OS/2` are optional. The test checks: the
builder's own structure (sorted directory, checksums, shared collection tables); every `FontFace` value; optional tables missing; the
collection faces and the index rules; container detection, mismatch, WOFF, WOFF2, unknown and corrupt OTTO; every limit one at a
time including a bisected `out_of_memory` threshold; hostile truncations and byte flips; independence from `FREETYPE_PROPERTIES`;
two threads; the moved-from object; and determinism. Part 2 adds: `glyphIndex` (mapped, unmapped, .notdef, values beyond the range, no
cmap, moved-from); `metrics` of every fixture glyph against the builder's numbers (font units, y down), the composite, the space, glyphs out of
range; golden bitmaps (A and the .notdef ring exact, B's edge columns and rows analytic, C and D by bounding box, area bound,
symmetry and growth, E equal to A shifted, the space empty); two rasterizers and two calls byte-identical; the 26.6 equivalence of sizes; hinting
recorded and (for a font without instructions) equal; R1; every rejection (em 0, NaN, infinity, below 1/128, above `max_em_pixels`, unusable
`max_em_pixels`, bitmap dimension and pixel limits, outline points and contours, the memory budget, out-of-range glyph, moved-from) with
the object usable afterwards; a rasterized bitmap placed in a hand-built `GlyphAtlas` that `validate` accepts; and a flip-every-byte
smoke test through `metrics` and `rasterize`. The component matrix, the include-boundary check and the installed-package smoke
test cover the build rules (default, explicit, without Asset, without FreeType, too old, static-only, isolation).

Part 4 (outlines) adds a fixture option `extra_outline_glyphs` (off by default, so the standard font keeps its 7 glyphs) with three
glyphs F, G and H for the contour rules, and tests: the exact segments of A, B, C, D, the composite E (equal to A translated), the
`.notdef` (two contours, outer and hole, with the signs of the signed area) and the space (zero contours); the implied midpoint
between consecutive off-curve points (F), a contour starting off-curve with an on-curve last point (G) and with both ends off-curve
(H, with the rounding); the control box of every glyph equal to the metrics' box; `validate` for every glyph and consistency with
`has_outline`; determinism across calls, rasterizers and a size set in between; out-of-range glyph, moved-from; every limit one at a
time (FreetypeLimits points and contours, OutlineLimits contours and points at the boundary, the precedence, a value-initialized
`OutlineLimits`); and the end-to-end fill comparison against FreeType's bitmap described above.

The CFF fixture (#534, `buildCff`, [above](#opentypecff-fonts-534)) is a second font in the same builder with its own tests in
`adapter.asset_freetype` (the builder's structure including an independent reader of the INDEX, DICT and charstring bytes and every
number encoding; `open`, containers, optional and mandatory tables; `metrics`; `glyphIndex`; golden bitmaps and the area of the
cubic glyphs; determinism; hinting; the exact outline segments, the measured direction, limits; the end-to-end fill; hostile input) and
in `adapter.asset_freetype_field` (distance fields of cubic glyphs and a hole, and the direction-independence of PR #537).

**Not covered (part 2):** `unsupported_glyph` (no non-outline fixture); color, variable and bitmap-strike glyphs; vertical metrics (the fixture
has no `vhea`: only `advance_y == 0` is tested); `size_overflow` of a metric (no fixture reaches 2^31); a font whose hinting
instructions actually change the outline (so `font_native` is exercised only as a code path); subpixel origins, LCD, fake bold or italic
(not offered); FreeType's time.

**Not covered:** the CFF features listed with the [CFF section](#opentypecff-fonts-534) (hinting operators, subroutines, CID-keyed CFF,
CFF2, variable fonts, real fonts); WOFF decompression; the version-mismatch path (needs a different library at run time);
FreeType releases other than 2.13.3 and 2.14.3; Windows and macOS; FreeType's time and its memory outside the allocator.

**Known limits of the tests and rules (from review):** the `FREETYPE_PROPERTIES` test uses a synthetic font without bytecode, so a
property such as `interpreter-version` cannot change its result: the independence rests on the code never calling
`FT_Init_FreeType` or `FT_Set_Default_Properties`, and the test would not catch a regression to them. The `unsupported_font_kind`
path (bitmap-only fonts), the `color_glyphs` and `variable_axes` entries, the 2 GiB refusal and the UTF-8 name cut have no fixture.
The version check requires the loaded library's release to equal the headers' release exactly (major, minor and patch), so a
shared library updated in place to another patch release is refused with `backend_version_mismatch`. The memory budget counts the
payload bytes FreeType asks for, not the 16-byte header the allocator adds per block. A collection's index -1 probe also parses
face 0 once. Cmap entries above U+10FFFF are ignored without a record. A plain `find_package(Terreate)` (no `COMPONENTS`) of an
installation that built this Adapter searches for FreeType, like the other compiled backends; ask for `COMPONENTS Asset` to avoid it.
