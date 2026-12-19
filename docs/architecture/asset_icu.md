# ICU Adapter: UAX #14 line break opportunities with kinsoku (#561)

`Terreate::AdapterAssetIcu` makes the list of `asset::BreakOpportunity` values that `asset::layoutLines` takes
([Line wrapping and alignment](asset.md#line-wrapping-and-alignment-part-4)) from the Unicode line breaking algorithm
([UAX #14](https://www.unicode.org/reports/tr14/)), computed by the line break iterator of [ICU](https://icu.unicode.org/)
(ICU4C, the C API). It is the "later UAX #14 adapter" that page names: the output has exactly the shape of
`asset::simpleBreakOpportunities`, which stays the dependency-free path. ICU is a **private** backend: no public header
includes an ICU header, and the Adapter depends on `Terreate::Asset` (and Core through it) only, so an Asset-only consumer never
needs ICU. The component is named for ICU, not for line breaking, because the bidirectional algorithm (UAX #9, #560) is in it too, over the same backend, in
another header (`<terreate/adapter/asset_icu/bidi.hpp>`, [Bidi levels](#bidi-levels-560-part-1)); the page title names the line breaking only because it came first.

```cpp
#include <terreate/adapter/asset_icu/line_break.hpp>

namespace icu = terreate::adapter::asset_icu;

auto language = asset::makeLanguageTag("ja", limits);                       // "" or "und" is ICU's root rules
const icu::LineBreakOptions options(*language, icu::LineBreakStrictness::strict, asset::Utf8Policy::replace_fffd);
std::vector<asset::BreakOpportunity> breaks;
auto made = icu::lineBreakOpportunities(text, options, limits, breaks);    // Result<void>
auto layout = asset::layoutLines(shaped, breaks, fontSet, layoutOptions, limits);
```

## Responsibility and non-goals

It reads the text it is given. It never opens a file, creates no thread, keeps no state between calls, reads no environment
variable itself (ICU may read `ICU_DATA` to find its data) and does not consult the process locale (ICU's default locale is never used: the locale of a call is built from the options
alone). Each call opens its own ICU break iterator (ICU shares the rule data), so concurrent calls need no synchronization. It is a
function and not an object that caches an iterator: opening one is small beside the work of shaping and wrapping a text, and a
function keeps the "no hidden state" rule of Asset's own text functions. Non-goals: hyphenation, justification, the visual reordering of bidi runs
(it is Asset's `layoutBidiLines`, part 2 of #560, [below](#bidi-levels-560-part-1) and "Bidirectional lines" in [Asset](asset.md#bidirectional-lines-560-part-2): the Adapter makes the levels, Asset reorders), word breaking for Chinese and Japanese phrases (ICU's `lw=phrase`, which is not selected),
and sandboxing ICU. **ICU is not sandboxed and has no time bound**; the text is bounded by `asset::ShapeLimits` (`max_text_bytes`,
`max_codepoints`), which the caller chooses. ICU's line iterator uses a dictionary for scripts that are written without spaces and
need one (Thai, Lao, Khmer, Burmese), whose data is in ICU's data library.

## Versions: the minimum is the release that was built and tested

The Adapter was developed and tested with **ICU 78.3**, which implements **Unicode 17.0** (`icu::backendVersion()` and
`icu::unicodeVersion()` report the release loaded at run time; the test logs both). 78.3 is the **minimum**: older releases were not
run, so none is claimed to work. Debian 13's `libicu-dev` is 76.1 (Unicode 16.0): it is below the minimum and was **not run**, so the
Adapter is not built there unless an ICU of 78.3 or newer is given with `TERREATE_ICU_DIR` (see
[Non-Nix build](../development/non-nix-build.md)). The version is read from the `U_ICU_VERSION_MAJOR_NUM` and
`U_ICU_VERSION_MINOR_NUM` macros of `unicode/uvernum.h`, at configure time and in the installed package. ICU renames its symbols
with the major version, so a program is built for one major release; at run time the Adapter also refuses a library whose minor
release is older than its headers (`IcuError::backend_version_mismatch`). The installed package and the configure step also require the **same major release** the Adapter was built with (the archive references `_78` symbols), so a newer major needs a rebuild.

**Update policy.** The Unicode version is the one of the ICU release: the Adapter has no Unicode tables of its own. A new ICU is
adopted by raising the minimum to the release it is tested with, running the tests and, where the Unicode data changed a line break
class, updating the expectations of `adapter.asset_icu` that pin ICU's behaviour (the tests name them). The conformance test below
is the check that the update kept the algorithm.

## Finding ICU

Like HarfBuzz and FreeType, ICU is a compiled **shared** library found **by files**, never by `find_package` or pkg-config (not every
installation has either). It needs the headers (`include/unicode/ubrk.h`, `unicode/uvernum.h`) and `libicuuc` (the common library,
which holds the break iterators and `ubidi`; its data library `libicudata` is loaded through it; `libicui18n` is not used). Where it comes from, in
order: the cache variable `TERREATE_ICU_DIR`, the environment variable `ICU_DIR` (the Nix devShell sets it to a tree that joins the
`dev` and `lib` outputs of `icu`): the ROOT of an installation; then the standard search of the compiler and `CMAKE_PREFIX_PATH`
(Debian's `/usr`). The first one that is set decides: a set but unusable value is an error when the Adapter is asked for, never a
fall-through. A static `libicuuc.a` alone is "not found". The option `TERREATE_BUILD_ADAPTER_ASSET_ICU` is on by default when Asset is
built and a sufficient ICU was found, and asking for it without either is a configure error naming what is missing.

The installed package finds ICU again, for a request of `AdapterAssetIcu` only, the same way (`TERREATE_ICU_DIR`, `ICU_DIR`, then the
standard search) and compares the version with the minimum it was built with; it never names a path of the build that made it.
A required request fails naming ICU, an optional one leaves the other components usable.

## Licence, size and distribution

ICU is licensed under the **Unicode License v3** (the "Unicode-3.0" SPDX identifier; ICU 72 and later). It is not bundled and not
installed by Terreate, so a package consumer needs ICU again, as for HarfBuzz and FreeType. **A binary that contains ICU, or ships it,
must keep ICU's copyright and permission notice**; the Adapter links the shared library, so the application that distributes ICU
with its program follows that licence. Size: in nixpkgs `libicuuc` is 2.7 MB and the data library `libicudata` is 32 MB (the full
locale and break data); a program that uses the Adapter needs both at run time. A smaller custom data build is possible with ICU's
own tools; the Adapter reads the locales `und`, `ja`, `zh`, `ko` and the rules of the line break iterator, and it has not been
tested with a reduced data library.

## The options

`LineBreakOptions` has no defaults: every member is given, and a zero or unknown value is invalid.

**`LineBreakStrictness`** (`strict`, `normal`, `loose`) is the CSS `line-break` property, selected by ICU's locale keyword
`lb=strict|normal|loose`, which the Adapter always sets itself (so the result never depends on a locale's default or on a `-u-lb-`
extension in the language tag). A **test checks that the keyword changes the result**; the evidence below is ICU 78.3's, for the text
`あ X あ` (a hiragana letter, the character, a hiragana letter) with the language `ja`: a break before X is `no` or `yes`.

| Character X | strict | normal | loose |
| --- | --- | --- | --- |
| small kana (ぁ U+3041, っ U+3063, ゠ U+30A0) | no | **yes** | yes |
| prolonged sound mark ー U+30FC | no | **yes** | yes |
| iteration marks 々 U+3005, ヽ U+30FD, ヾ U+30FE | no | no | **yes** |
| katakana middle dot ・ U+30FB | no | no | **yes** |
| hyphen ‐ U+2010, en dash – U+2013, wave dash 〜 U+301C | no | no (wave dash: **yes**) | **yes** |
| ！ ？ ‼ ⁇ ％ ° ′ ℃ (inseparable and postfix marks) | no | no | **yes** |
| closing bracket 」 ）, 、 。 ， …, quotation mark ” | no | no | no |

An opening bracket (「 （ “) never ends a line either: a break after it is never made at any level. Without a language (the root
rules, `""` or `und`) the small kana, ー, 々, ヽ and ヾ behave the same way, but the other characters of the loose rows stay unbroken even at
`loose`; the wave dash breaks at `normal` in `ja`, `zh` and `ko` and not in the root. The default of UAX #14 (and of
`LineBreakTest.txt`) is the `strict` row: small kana and ー are class CJ, which UAX #14 treats as NS unless tailored.

**The language** is a BCP 47 tag checked with Asset's own validator (`asset::makeLanguageTag`, and `asset::validate` again for the
limits of the call: `TextShapeError::invalid_language`), then parsed by ICU (`uloc_forLanguageTag`: a tag ICU does not accept in full
is `invalid_language` too). Only its language, script and region count (`ja-JP`, `zh-Hant-TW`): Unicode extensions, variants and
private use are dropped. The empty tag, `und` and a language ICU has no line break tailoring for (`xx`, `en`) use the root rules.

**The UTF-8 policy** is `asset::Utf8Policy` as in `decodeUtf8`: `error` fails with `invalid_utf8`, `replace_fffd` breaks the text as if
each maximal ill-formed subsequence were one U+FFFD. The Adapter calls Asset's `decodeUtf8` itself (so the replacement mapping is
Asset's, not ICU's) and, only when a replacement happened, gives ICU a copy of the text with the replacement characters written out
(and maps each boundary back to the original byte offset). Well-formed text is given to ICU as it is.

## The output

`lineBreakOpportunities(text, options, limits, out)` clears `out` first and leaves it empty on failure. The contract is that of
`asset::BreakOpportunity`: byte offsets of the ORIGINAL text, strictly increasing, in `[1, text.size()]`, the break before the character
at the offset. ICU's UTF-8 `UText` (`utext_openUTF8` with `ubrk_setUText`) indexes bytes, so the boundaries ICU returns are byte
offsets and no UTF-16 mapping is needed (a test with 2-, 3- and 4-byte characters checks it).

- **`kind`**: `mandatory` where ICU's rule status of the boundary is `UBRK_LINE_HARD` (after LF, VT, FF, NEL, LS, PS, and CR or CR LF as one
  terminator: LB4 and LB5), `optional` for the others.
- **`hang_begin`**: scanning back from the break over the terminator (a mandatory break only; CR LF is one) and then over the breaking
  spaces SPACE, TAB and ZERO WIDTH SPACE, the same characters `simpleBreakOpportunities` hangs (other spaces such as U+00A0 and U+3000 do not
  hang); never below the previous opportunity's offset (a TAB after a SPACE is a boundary of its own in UAX #14, and the first hangs to the
  second's start). Where nothing hangs it equals the offset.
- **The end of the text** gives an opportunity only for text that hangs there: spaces (optional) or a terminator (mandatory), at `text.size()`,
  like the simple function. UAX #14's break at the end of the text (LB3) is not an opportunity inside the text.
- Empty text gives an empty list.

## Differences from `simpleBreakOpportunities`

On the subset the simple function documents (spaces and tabs, terminators, a hyphen between ASCII letters, ideographs and kana
that are not kinsoku) the two give **the same list**: the test compares 300 + 300 random texts and a hand-written list. Outside it they
differ, and a test pins each difference:

| Text | simple | ICU (UAX #14) | Why |
| --- | --- | --- | --- |
| `あ」い` | no break | break after `」` | the simple function breaks only between CJK characters of its set (U+300D is not one); ICU breaks after a closing bracket and never before |
| `日a` | no break | break between | LB31: an ideograph may break from a letter |
| `あぁい` at `strict` | break before ぁ | none before ぁ | kinsoku (the simple function has none) |
| `a--b` | no break | break after `--` | the simple function wants a letter or digit before the hyphen |
| `x-1` | break after `x-` | no break | LB25: a hyphen before a digit stays with the number |
| `a/b` | no break | break after `/` | LB13/LB31: a break after a solidus before a letter |
| `한국` | no break | break between the syllables | UAX #14 treats a Hangul syllable like an ideograph; the simple function does not break Hangul |
| `a　b` | no break | break after U+3000 | an ideographic space is class BA (a break after) but is not a hanging space |
| `a—b` | no break | break before and after | an em dash is class B2 |

ICU also does not break inside an emoji sequence (a ZWJ sequence, a skin tone modifier, a flag pair, a keycap), nor before a combining mark
(LB9), nor inside a number such as `1,000.50` (LB25), none of which the simple function knows.

**Hangul.** UAX #14 allows a break between precomposed Hangul syllables (H2 and H3 behave like ideographs, LB31), and so does ICU: Korean
text breaks between any two syllables and at spaces, the way CSS `word-break: normal` wraps it. Keeping Korean words together
(CSS `word-break: keep-all`) is not a line break option here. A conjoining jamo sequence is one syllable block (LB26 and LB27) and is not split.

ICU 78 breaks after a solidus that follows a letter and precedes a digit (`a/1`), although UAX #14's LB25 lists `SY × NU`; the test
pins it as ICU's behaviour, and the conformance data below does not contradict it.

## Conformance: `LineBreakTest.txt`

The official test data (`auxiliary/LineBreakTest.txt` of the Unicode Character Database) is **not vendored**. The Nix devShell
provides it through the `unicode-character-database` package of nixpkgs (17.0.0, the Unicode version of ICU 78.3) and sets the
environment variable `TERREATE_LINE_BREAK_TEST` to `<store path>/share/unicode/auxiliary/LineBreakTest.txt`, so
`adapter.asset_icu.conformance` **runs in the gate** under Nix. With ICU 78.3 and that file all **19338 of 19338** test lines match (root
language, `strict`, the UAX #14 default; a line is compared at every boundary inside the text, and at the end of the text where the Adapter
gives an opportunity). The test also checks that the file's header names the Unicode version of the loaded ICU, and runs a control: at
`normal` (small kana and the prolonged sound mark may break) 142 lines differ, and the test fails if the control does not differ, so the
comparison cannot pass vacuously.

Outside Nix the variable is not set and the test reports **SKIP** (exit code 77, shown by CTest as skipped, never as passed). To run it,
point the variable at a copy of `LineBreakTest.txt` of the Unicode version of your ICU (for example from the UCD at unicode.org or the
`unicode-character-database` package). When the variable **is** set and the file cannot be read, or is for another Unicode version,
the test **fails**. The data file is under the Unicode License v3 (like ICU); it is only read at test time and is neither vendored nor
installed.

## Bidi levels (#560, part 1)

`<terreate/adapter/asset_icu/bidi.hpp>` resolves the paragraphs and the embedding levels of the Unicode bidirectional algorithm
([UAX #9](https://www.unicode.org/reports/tr9/): rules P, X, W, N and I, and L1 for a paragraph taken as one line) with ICU's `ubidi`, in the same
component and with the same rules as the line breaking above: a stateless function, ICU private, `asset::ShapeLimits` for the text, no thread,
no default option. The levels are **in logical order** and are the input of `asset::shapeBidiText` ([Bidi levels in Asset](asset.md#bidi-levels-560-part-1)),
which shapes each piece in the direction of its level and writes the level into `ShapedRun::bidi_level`.

```cpp
#include <terreate/adapter/asset_icu/bidi.hpp>

const icu::BidiOptions options(icu::ParagraphDirection::auto_first_strong, asset::Utf8Policy::replace_fffd);
icu::BidiResult levels;
auto resolved = icu::resolveBidi(text, options, limits, levels);        // Result<void>
// levels.paragraphs: {text_begin, text_end, base_level, run_begin, run_end}; levels.runs: {text_begin, text_end, level} (asset::BidiLevelRun)
auto shaped = asset::shapeBidiText(request, levels.runs, fontSet, selector, shaper, capabilities, limits);   // runs in LOGICAL order, real bidi_level
```

**The options** (no defaults, zero is invalid): `ParagraphDirection` is `ltr` (every paragraph level 0), `rtl` (level 1) or `auto_first_strong` (rules P2 and P3 for
each paragraph: the first strong character L, R or AL, not looking inside an isolate; **a paragraph without a strong character is ltr**: ICU's
`UBIDI_DEFAULT_LTR`). `Utf8Policy` is handled as for the line break function: Asset's `decodeUtf8` validates and maps the replacement (one U+FFFD, class ON,
per maximal ill-formed subsequence), and every offset of the output indexes the ORIGINAL bytes.

**The output.** `paragraphs` partition the text (rule P1: a paragraph ends after a Bidi_Class B character, CR LF counting as one, and the separator belongs to the
paragraph it ends; a final separator makes no empty paragraph); each has its base level (0 or 1) and the range of its runs. `runs` are the maximal ranges of one
level inside a paragraph (a run never spans two paragraphs, so two neighbours of one level can exist only across a paragraph boundary) and partition the text, so
the vector is a valid argument for `asset::shapeBidiText`. Empty text gives neither. Levels are 0 to 125; a text that resolves to 126 (a strong character of the
opposite direction inside 125 nested explicit levels, so more than 62 nested embeddings) fails with `limit_exceeded`, because `ShapedRun::bidi_level` is limited to
125.

**Explicit formatting characters** (LRE, RLE, LRO, RLO, PDF, LRI, RLI, FSI, PDI, LRM, RLM, ALM) are handled by ICU and **stay in the text**: nothing is removed and
no offset moves. The isolate initiators and PDI have the level of the rules (a neutral of the outer embedding). LRE, RLE, LRO, RLO and PDF (and a BN) are removed by
the algorithm (X9) and have no level in the Unicode test data: ICU gives each the level of the character that follows it in the paragraph, and the paragraph level
at the end of the paragraph (the tests pin it: `a RLE b PDF c` in an ltr paragraph is 0, 2, 2, 0, 0 for the five characters, the RLE having the level of `b` and the
PDF the level of `c`). A caller that shapes a piece sends these characters to the shaper like any other (they are font-inheriting characters, so they never start a
font run of their own).

**UTF-16.** ICU resolves UTF-16, so the Adapter builds the mapping explicitly: for each paragraph it writes the code points Asset decoded as UTF-16 (a code point above
U+FFFF is a surrogate pair), keeps for each code point the index of its first unit, reads the level of that unit (both units of a pair carry the same level) and
writes the byte offsets of the original text. A test with 1- to 4-byte characters and astral right-to-left letters (Phoenician U+10800) checks it.

**What the Adapter does that ICU does not do by itself**, each found by the conformance test:
- *One `ubidi_setPara` per paragraph, not one for the text.* With several paragraphs in one call ICU computes the start of a paragraph (sos) from the end of the previous
  paragraph's level, so a digit at the start of an ltr paragraph that follows an rtl one would stay a number at level 2 where rule W7 makes it L (level 0). The Adapter
  finds the paragraphs itself (P1, with ICU's Bidi_Class data) and resolves each alone.
- *A hidden paragraph that keeps ICU from its unidirectional shortcut.* For a text whose characters are all of one direction ICU does not resolve the levels: it returns
  the paragraph level for every character (`LRE a` in an ltr paragraph has level 2 by the rules and 0 by ICU; a lone AN has 2 and 0). The direction (parity) is the same,
  so ICU's own tests accept it, but the levels differ from the algorithm's and from the official data. The Adapter appends U+2029, `a` and U+05D0 to each paragraph it gives
  ICU and ignores them in the result: the separator ends the real paragraph exactly as the end of the text does, the next paragraph is resolved on its own, and the L and R
  make the text mixed, so ICU resolves in full. With it, **all 770241 cases of `BidiTest.txt` match** (without it 105785 do not).

**Conformance** (`adapter.asset_icu.bidi_conformance`, the official `BidiCharacterTest.txt` and `BidiTest.txt` of the Unicode Character Database, not vendored). The files are in the
package `unicode-character-database` that the devShell already provides for `LineBreakTest.txt`, at `share/unicode/`, one directory above
`auxiliary/LineBreakTest.txt`; the test starts from the path in `TERREATE_LINE_BREAK_TEST` (no variable of its own, so no change of `flake.nix`) and looks for the two files in
that directory and in its parents (up to four levels, also under `auxiliary/`). Outside Nix the variable is unset and the test is **SKIP** (77, shown by CTest as skipped,
never passed); when the variable is set and a file cannot be found or read, or its header names another Unicode version than the loaded ICU's (17.0), it **fails**. Results with ICU 78.3 and the
17.0 files:
- `BidiTest.txt` (class sequences, each class replaced by one representative character, paragraph directions auto-LTR, ltr and rtl as the bit set says): **490846 lines,
  770241 cases, 2226648 levels, 0 differences.**
- `BidiCharacterTest.txt` (code points, with paragraph directions 0, 1 and 2 and the resolved paragraph level): **91707 lines, 717178 levels; 91686 lines match and 21 lines differ**
  in the levels (the paragraph levels all match). The 21 are **known and pinned** (line numbers of the file in the test): the test fails if any other line differs and also if one of the 21 now
  matches (the list shrinks with a new ICU). They are limits of `ubidi`, not of the Adapter (the same inputs give the same levels from `ubidi_setPara` and `ubidi_getLevels`), in three groups:
  an isolate between two embeddings or overrides (4 lines, "isolates tightly flanked by embeddings"); a paired bracket under an embedding or override and PDF (16, "explicit directional
  overrides applied to paired brackets"): ICU pairs the brackets without the override rule N0 respects; and 64 nested bracket pairs (1), one more than the 63 of the algorithm's stack. A fourth group, a nonspacing mark after a bracket (or after a ZWJ or ZWSP after it) at the end of the line (9 lines), was ICU giving the mark the paragraph level; the Adapter corrects it (`fixMarksAfterBrackets`: only a mark at the paragraph level whose bracket has another level changes). Removing the X9 characters before calling ICU was tried and does not work (the explicit characters are what rules X1 to X8 need; BN removal changed nothing); the remaining 21 would need the explicit-level and bracket rules written again in the Adapter. For every case the test also resolves the same data
  with the other fixed paragraph direction as a control, and fails if the control matches (the comparison cannot pass vacuously).
- Not covered by the data files and so not by the conformance test: several paragraphs in one text (the files have one paragraph per line; the unit test has hand-written cases) and the reordering
  of the levels (rule L2, tested in Asset by `asset.text_bidi_conformance`) and L3, L4.

**Part 2 of #560 (implemented, in Asset, not in this Adapter).** The Adapter stays what part 1 made: it resolves paragraphs and levels (rules P, X, W, N, I, and L1 for the
paragraph as one line) and makes the line break opportunities. What part 2 added is in Asset ([Bidirectional lines](asset.md#bidirectional-lines-560-part-2)), over these two outputs:
- the lines are broken on the LOGICAL order, so a break can fall inside an rtl run (`asset::layoutBidiLines`; the old `layoutLines` is unchanged and keeps an rtl run as one unit),
  and each line is reordered visually (rules L1, redone per line, and L2) by Asset itself, without ICU's `ubidi_getVisualMap`. L1 needs the characters, so the caller gives Asset the
  text and the paragraphs (`BidiResult::paragraphs`) it got from `resolveBidi`; `hang_begin` of the `lineBreakOpportunities` list names only spaces, tabs, ZWSP and terminators,
  which L1 resets;
- the official `BidiTest.txt` `@Reorder` lines are checked against that reordering by `asset.text_bidi_conformance` (all 770241 cases);
- mirrored characters (rule L4: `(` shown as `)` in an rtl run) are the SHAPER's: HarfBuzz does it, `SimpleShaper` refuses rtl text, and neither this Adapter nor Asset mirrors.
Caret and selection mapping, justification and vertical text are not covered.

## Errors

`IcuError` (category `terreate.adapter.asset_icu`, values from 1, append-only; no value was added for the bidi levels): `invalid_option` (a strictness or a
`ParagraphDirection` that is not an enumerator), `out_of_memory`, `backend_failure` (ICU could not open a break iterator, for example because its data is missing, or broke an
invariant the Adapter relies on; the message names the ICU error), `backend_version_mismatch`. The failures of the text itself are
`asset::TextShapeError` values: `invalid_utf8`, `text_too_long` (above `limits.max_text_bytes`, or 2 GiB, the most ICU indexes),
`limit_exceeded` (code points; for `resolveBidi` also a level above 125), `invalid_policy`, `invalid_language` (line breaking only), `size_overflow`. The checks are made in this order: the
options (strictness or paragraph direction, policy), the language (line breaking only), the version of the loaded ICU, the text.
