# HarfBuzz Adapter: a shaper for the text shaping contract (#301 part 5)

`Terreate::AdapterAssetHarfbuzz` is a `ShaperView` callable that shapes one run with [HarfBuzz](https://harfbuzz.github.io) and
hands the glyphs back in the form of the text shaping contract ([Text shaping contract (#301)](asset.md#text-shaping-contract-301)).
It is the shaper `asset::shapeText` was designed for: `asset::SimpleShaper` makes one glyph per code point, this one applies kerning,
ligatures, contextual forms, mark positioning and reordering through the font's OpenType layout tables, and it reports
`ShaperCapabilities` of `kerning`, `ligatures`, `complex_scripts` and `bidi` true (`script_itemize` stays false: reserved). Asset does
not link it or need it. HarfBuzz is a **private** backend: no public header includes a HarfBuzz header, and the Adapter depends on
`Terreate::Asset` (and Core through it) only, so an Asset-only consumer never needs HarfBuzz. It does **not** depend on the FreeType
Adapter either: both read the same font bytes ([glyph ids](#glyph-identity-and-the-freetype-adapter)).

```cpp
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

namespace hbz = terreate::adapter::asset_harfbuzz;

auto shaper = hbz::HarfbuzzShaper::create();                      // Result<HarfbuzzShaper>, move-only
hbz::FaceOptions face;
face.id = terreate::asset::FontId{1};                              // the FontId of the application's FontSet
shaper->addFace(font_source, face);                                // bytes are copied

auto shaped = terreate::asset::shapeText(request, set, selector,
                                         terreate::asset::ShaperView::bind(*shaper),
                                         hbz::HarfbuzzShaper::capabilities(), limits);
```

`shapeText` validates the result exactly as for the reference shaper: the two are interchangeable behind the same view.

## Responsibility and non-goals

It reads bytes it is given. It never opens a file, creates no thread, keeps no global state of its own (HarfBuzz interns each distinct language tag for the life of the process, so the number of distinct tags is the caller's bound), reads no environment variable and does
not consult the locale (HarfBuzz's "default language" is never used: a request without a language is shaped without one;
`hb_buffer_guess_segment_properties` is never called). Non-goals: the Unicode bidirectional algorithm (UAX #9), line breaking (UAX #14),
script itemization, font fallback (that is `itemizeFonts`: one run is one face), vertical text, colour or variable fonts (HarfBuzz
shapes the default instance), AAT (`morx`/`kerx`) and Graphite (only the `ot` shaper is requested), and sandboxing HarfBuzz.
**HarfBuzz is not sandboxed and has no time bound** (its own operation and buffer limits aside): this is a baseline, so process fonts
and texts from untrusted sources in a separate restricted process.

## Fonts: `addFace`

A `HarfbuzzShaper` holds the faces it can shape with, each under the `FontId` the application's `FontSet` uses (`FaceOptions::id`, not 0,
not added before: `invalid_option`). `addFace` copies the bytes (the caller may free them), then checks, in this order and each before
the next allocates: the shaper, the options, `HarfbuzzLimits::max_faces` (64), the input size (`asset::DecodeLimits::max_input_bytes`,
`asset::DecodeError::input_too_large`; inputs of 2 GiB and more are always refused), the signature, the face index and HarfBuzz. A failed
call changes nothing.

| Signature | Container | Behavior |
| --- | --- | --- |
| `0x00010000`, `true` | `ttf` | opened |
| `OTTO` | `otf` | opened (CFF or CFF2 outlines; the outlines are not read to shape) |
| `ttcf` | `ttc` | opened; `face_index` selects the face (below the face count of the header) |
| `wOFF`, `wOF2` | `woff`, `woff2` | **refused**: `unsupported_container` (supply the decompressed sfnt) |
| anything else | `unknown` | `unsupported_container` |

`FontSource::container`, when not `unknown`, must match the signature (`container_mismatch`); a nonzero upper 16 bits of `face_index`
(a named instance) or an index not below the face count is `invalid_face_index`; a header too short, a collection of 0 faces, or a face
HarfBuzz finds no glyph in is `malformed_font`. HarfBuzz is lenient about broken tables (it ignores what it cannot read), so a font that
opens may still shape without its layout tables; the Adapter does not validate the font beyond this. The faces are owned by the shaper:
a copy of the bytes, then the HarfBuzz blob, face and font made from it, destroyed in the reverse order. Advances and offsets are
requested in the face's own units per em (`hb_font_set_scale(upem, upem)`), so they are font units.

## Shaping a run: what HarfBuzz is given and what comes back

`operator()(run, codepoints, hints, out)` is the `ShaperView` signature; it appends the glyphs of `run` to `out.glyphs`.

**In.** The code points of the run, with up to 5 code points of the text before and after the run as context (what HarfBuzz may read for
joining and mark positioning; the context may belong to another face's run and is never shaped); beginning-of-text and end-of-text flags
when the run starts or ends the whole text; the direction, the script (`hb_script_from_iso15924_tag`: the contract's `ScriptTag` is the
packed tag HarfBuzz uses) and the language of the hints; the features of the hints; the cluster level `MONOTONE_CHARACTERS`; the
shaper list `ot` only; and `DO_NOT_INSERT_DOTTED_CIRCLE` (HarfBuzz would otherwise add a glyph for U+25CC that stands for no text).

**Features** are passed through as the request gave them, so `kern`, `liga`, `ss01`, `init` and the rest switch lookups on or off as in
any HarfBuzz client; a tag the font does not have is ignored. A `ShapeFeature` has UTF-8 byte offsets of the original text: it selects
the code points whose first byte is in `[start, end)`, intersected with the run (a feature that selects no code point of the run is
dropped; one that selects all of them is global). So a feature range given for the whole text reaches into the right runs.

**Out.** Per glyph, in the units of the contract:

| Field | From HarfBuzz |
| --- | --- |
| `glyph` | `GlyphKey{run.font, glyph id}`; the glyph id is the index in the font file |
| `x_advance` | the advance in font units; **a negative one is `unrepresentable_output`** (below) |
| `y_advance` | 0 (horizontal text); **nonzero is `unrepresentable_output`** |
| `x_offset` | the x offset, font units |
| `y_offset` | **negated**: HarfBuzz is y up, the contract y down |
| `cluster` | the UTF-8 byte offset (`DecodedCodepoint::byte_offset`) of the first code point of HarfBuzz's cluster |
| `flags` | `unsafe_to_break` when HarfBuzz sets `HB_GLYPH_FLAG_UNSAFE_TO_BREAK` on the glyph; `notdef` for glyph 0 |

**Order and clusters.** HarfBuzz returns the glyphs of an rtl run reversed, in visual order, which is the contract's order: the
`cluster` values then decrease along the run. The cluster level `MONOTONE_CHARACTERS` makes HarfBuzz itself merge clusters that
reordering or ligation would make non-monotone (the whole group takes the lowest value), which is the "regroup before it returns" the
contract asks for; the Adapter does not repair anything on top. It checks that the output has the cluster rules the contract
demands (inside the run's text range, monotone, the logically first cluster at the run's first byte) and fails with `backend_failure`
rather than return output `shapeText` would reject. A ligature of "BD" is one glyph of one cluster whose text is two characters;
a base and a mark are two glyphs of two clusters (each its own character) unless the font ligates them.

**Flags.** `unsafe_to_break` follows the contract's definition ("breaking at the start of this glyph's cluster could change the shaping
of its neighbours") with HarfBuzz's `UNSAFE_TO_BREAK`. HarfBuzz sets it where a cluster boundary is not a safe break: the glyph that
follows a kerned glyph, the joined forms of Arabic letters. A ligature has no break inside it, so its glyph is not flagged.
`HB_GLYPH_FLAG_UNSAFE_TO_CONCAT` is **not** mapped (it answers a different question, whether separately shaped segments may be
concatenated without reshaping, which the contract has no flag for).

**Default ignorables.** HarfBuzz hides default-ignorable code points (ZWJ, ZWNJ, variation selectors, ...) as an invisible glyph without
advance, or removes them when the face has no space glyph to show. A run that would be left without any glyph is shaped a second time
with `PRESERVE_DEFAULT_IGNORABLES`, so a run always has glyphs (the face's own glyph, or the flagged `.notdef`). A removed code point
is absorbed into the cluster of a neighbouring glyph. Unlike `SimpleShaper`, HarfBuzz also **mirrors** paired characters in an rtl run.

**Script, direction and the font.** What HarfBuzz does for a script, and which of a script's own direction and the requested one wins
(a Latin run requested right to left is kerned as its reversed text, for example), is HarfBuzz's decision and depends on the release; the
Adapter passes the request through. The tests therefore pin kerning in an rtl run only for `Arab`.

**Errors.** `invalid_run` (the code point range of the run is empty or outside `codepoints`), `unknown_font` (no face was added for
`run.font`), `unsupported_direction`, `unsupported_script` and `invalid_language` (above 255 bytes) are `asset::TextShapeError` values;
the Adapter's own are in the table below. A failed call restores `out.glyphs` to its size before the call. The memory of one run is bounded
by `HarfbuzzLimits::max_run_glyphs` (262144, the `defaultShapeLimits` glyph limit): HarfBuzz may make many glyphs per code point, and
`shapeText` applies its own limit only after the run, so this bounds the work of one call (`limit_exceeded`).

## Negative advances are an error, not repaired

The contract requires `x_advance >= 0` and `y_advance == 0` (`validate`), and never repairs. HarfBuzz can produce a negative advance (a
kerning pair larger than the glyph's own advance) and, with some fonts, a nonzero y advance. The Adapter does not clamp, fold into an
offset or drop it: the **whole run fails** with `HarfbuzzError::unrepresentable_output`, naming the glyph and the values, and
`out.glyphs` is restored. A real font that does this needs a decision about the contract (a signed advance, or a repair rule); until then
the error is the honest answer. The fixture tests use a kerning of -2000 on a 1024 advance.

## Errors

| `HarfbuzzError` | When |
| --- | --- |
| `malformed_font` | too few bytes, an empty or truncated collection header, no glyph in the face |
| `unsupported_container` | WOFF, WOFF2, an unknown signature |
| `invalid_face_index` | a named instance, or an index not below the face count |
| `container_mismatch` | `FontSource::container` contradicts the bytes |
| `invalid_option` | `FaceOptions::id` is 0 or added before; a `HarfbuzzLimits` member is 0 |
| `out_of_memory` | an allocation failed |
| `limit_exceeded` | more than `max_faces` faces; more than `max_run_glyphs` glyphs in one run |
| `backend_failure` | HarfBuzz refused the run, or its output broke an invariant the Adapter relies on |
| `unrepresentable_output` | a negative `x_advance` or a nonzero `y_advance` |
| `backend_version_mismatch` | the HarfBuzz loaded at run time is older than the release of the headers the Adapter was built with |
| `invalid_shaper` | the shaper was moved from |

Values start at 1 and are appended, never reordered. The category is `terreate.adapter.asset_harfbuzz`.

## Glyph identity and the FreeType Adapter

A glyph id of a TrueType or OpenType/CFF font is the glyph's index in the font file. HarfBuzz and FreeType agree on it, so the `GlyphKey`
of a shaped glyph is the key the glyph atlas, `FontRasterizer::rasterize` and `FontRasterizer::outline` of the FreeType Adapter use for
the same bytes. The two Adapters need no knowledge of each other; `integration.asset_harfbuzz_freetype` (the only place that links both)
checks it. The advances HarfBuzz returns without kerning are `FontRasterizer::metrics(glyph).advance_x`, and the run's units are the
face's `units_per_EM` (`head.unitsPerEm`; both read it from the same table). The application opens the font twice (the Adapters
copy the bytes separately) and keeps one `FontId` for both.

## Threading and lifetime

A `HarfbuzzShaper` is move-only and for one thread at a time: `operator()` is not const (it reuses a HarfBuzz buffer) and not safe for
concurrent calls; parallel use means one shaper per thread, which share nothing of the Adapter's. `ShaperView::bind(shaper)` points at the object, so it
must not be moved or destroyed while a view of it is used; bind again after a move. A shaper that was moved from has `valid() == false`
and fails with `invalid_shaper`.

## Build and dependency

HarfBuzz (MIT) is **not bundled**; it is a compiled shared library found by files, like FreeType (HarfBuzz's CMake package is not
always installed). The option is `TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ`, on by default only when `TERREATE_BUILD_ASSET` is on and a
sufficient HarfBuzz is found; asking for it without Asset, without HarfBuzz or with one that is too old is a configure error. Where it
comes from, in order: the cache variable `TERREATE_HARFBUZZ_DIR`, the environment variable `HARFBUZZ_DIR` (the project devShell sets it
to a tree joining the `dev` and `lib` outputs of nixpkgs' `harfbuzz`), the root of an installation holding `include/harfbuzz/hb.h` and
the shared `libharfbuzz` below `lib`; then the standard search (Debian 13 ships 10.2.0, which is too old). The first one that is set decides; a set
but unusable value is an error, never a fall-through. A static `libharfbuzz.a` alone is "not found". The release is read from
`HB_VERSION_MAJOR`/`MINOR`/`MICRO` of `hb-version.h`; **the minimum is 13.2.1**, the one release the Adapter was built and tested
with (nixpkgs); older ones were not run, and the golden hashes of the test were taken with it. On Debian 13 (10.2.0) the Adapter is therefore not built unless a newer HarfBuzz is given with `TERREATE_HARFBUZZ_DIR`. `HarfbuzzShaper::create` checks
at run time that the loaded library is at least the release of the headers (`backend_version_mismatch`), and `backendVersion()` returns
its release for logs. Request the component with `find_package(Terreate REQUIRED COMPONENTS AdapterAssetHarfbuzz)`, which imports Asset,
Core and HarfBuzz (an Asset-only consumer needs no HarfBuzz). A HarfBuzz build that links FreeType, GLib and Graphite2 (as nixpkgs' does) brings them in as its own
dependencies; the Adapter does not use them (the Graphite shaper is never requested).

## Tests

`adapter.asset_harfbuzz` (CPU only, the fixture fonts of `tests/font_fixture_builder.hpp` with the small GPOS, GSUB and cmap tables of
`tests/font_layout_fixture.hpp`, built at test time; no font file): `create`, move semantics and every `addFace` rejection (including a
collection, a truncated font and the face limit); equality with `SimpleShaper` over a character map and advance table for plain Latin
in the TrueType and CFF fixtures, including an unmapped code point and an empty text; a kerning pair (`kern`, on, off, over a byte range,
in a second run of a fallback face), a ligature (one glyph of one two-byte cluster, `liga` off), a raised glyph (`ss01`: the y offset has the
contract's sign, the pen does not move), in both the TrueType and the CFF font; the `unsafe_to_break` flags; an rtl run (visual order,
decreasing clusters, kerning in `Arab`); Arabic joining forms of one letter (initial, medial, final, isolated, a joining feature off) with the
reference shaper's `unsupported_script`; default ignorables and `.notdef`; a negative advance (`unrepresentable_output`, `out.glyphs`
restored); direct calls with every bad argument; a middle run of a longer text; `max_run_glyphs`; both faces of a collection;
determinism (a second shaper, a later request, a moved shaper); and golden FNV-1a hashes of five results. `integration.asset_harfbuzz_freetype`
(both Adapters): the glyph ids and advances equal FreeType's, the units are the FreeType face's, FreeType's `FontFace` is accepted by
`shapeText` for the HarfBuzz output, and HarfBuzz equals `SimpleShaper` over a FreeType-backed `GlyphSourceView` for plain Latin.

## Not covered

A complex script of a real font (Indic reordering, USE scripts, Hebrew or Thai mark positioning): the fixtures prove the path with one
Arabic letter and contextual substitution only, because a real font is too large to put in the repository. Mark attachment (GPOS
`MarkBasePos`), GDEF classes, `kern` table (the legacy table) kerning, vertical text, variable fonts (axes), colour fonts, AAT, Graphite,
other HarfBuzz releases than 13.2.1, the bidi algorithm and a cross-direction visual order of runs, UAX #14, the `examples/text` shaper
choice (the example still uses `SimpleShaper`), and any GPU work.
