# FreeType Adapter: opening TrueType and OpenType faces from memory (#527, part 1)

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

This is **part 1 of 4** of the Issue: build foundation and opening. Glyph metrics, rasterization (and the hinting policy, planned
for part 2), outline access and distance fields are not here; `FontRasterizer` has no member for them yet.

## Responsibility and non-goals

It reads bytes it is given. It never opens a file, creates no thread, keeps no global state and reads no environment variable.
Non-goals: parsing formats FreeType could read but this Adapter does not open (Type 1, CID, PFR, Type 42, Windows FNT, PCF, BDF),
decompressing WOFF, shaping (#301), loading bitmap strikes, color glyph tables, variation axes, and sandboxing FreeType.

## Formats

| Signature | Container | Behavior |
| --- | --- | --- |
| `0x00010000`, `true` | `ttf` | opened |
| `OTTO` | `otf` (CFF outlines) | passed to FreeType; **OTF is not covered by the tests** (no fixture) |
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

The hinting policy (hinted or unhinted outlines, the load flags) is **planned** for part 2 and decided there; opening does
not load glyphs.

## Determinism

The same bytes, face index and options give the same `FontFace` (the tests open twice and compare every member), on one FreeType
release. Different FreeType releases may report different names, underline values or coverage for the same font.

## Hostile input

**FreeType is not sandboxed and has no time bound. This Adapter is a baseline decoder, not a hardened one.** Untrusted fonts
should be processed in a separate, restricted process. The minimum FreeType 2.13.3 does not remove all vulnerabilities that are
known or unknown. What the Adapter does bound: the input size, the face count, the coverage range count, name lengths, and
FreeType's memory (above). The tests open every truncation and many byte flips of the fixtures with tight limits: each result is
a named error or a face that passes `validate`, with no crash; this is a smoke test, not a proof.

## Threading and ownership

`FontRasterizer` is move-only and owns **one** `FT_Library`, **one** `FT_Face` and a private copy of the bytes. One object is for
one thread at a time: its methods are not safe for concurrent calls, even `const` ones, and there is no internal mutex. Parallel use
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
`unsupported_container`, `unsupported_font_kind`, `unsupported_glyph` (reserved for glyph access), `invalid_face_index`,
`container_mismatch`, `invalid_option`, `out_of_memory`, `limit_exceeded` (face count, coverage ranges), `backend_failure` (the
FreeType error code is in the message; the raw code is not API), `backend_version_mismatch`, `invalid_rasterizer`. Size failures
are the shared `asset::DecodeError::input_too_large`; description failures are `asset::FontError` (for example `limit_exceeded`
for the glyph count, `zero_units_per_em`).

## Tests

`adapter.asset_freetype` (CPU-only) opens fixtures built at test time by `tests/font_fixture_builder.hpp` (a minimal TrueType
with the glyphs .notdef, space, a pixel-aligned rectangle, a non-aligned rectangle, a triangle, a quadratic curve and a composite,
plus a two-face collection and variants). The builder's tables were checked against FreeType 2.14.3: `head`, `hhea`, `hmtx` and
`loca` are needed to open, `maxp` and `glyf` for any glyph; `cmap`, `name`, `post` and `OS/2` are optional. The test checks: the
builder's own structure (sorted directory, checksums, shared collection tables); every `FontFace` value; optional tables missing; the
collection faces and the index rules; container detection, mismatch, WOFF, WOFF2, unknown and corrupt OTTO; every limit one at a
time including a bisected `out_of_memory` threshold; hostile truncations and byte flips; independence from `FREETYPE_PROPERTIES`;
two threads; the moved-from object; and determinism. The component matrix, the include-boundary check and the installed-package smoke
test cover the build rules (default, explicit, without Asset, without FreeType, too old, static-only, isolation).

**Not covered:** OTF/CFF fonts; WOFF decompression; the version-mismatch path (needs a different library at run time);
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
