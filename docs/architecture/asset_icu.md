# ICU Adapter: UAX #14 line break opportunities with kinsoku (#561)

`Terreate::AdapterAssetIcu` makes the list of `asset::BreakOpportunity` values that `asset::layoutLines` takes
([Line wrapping and alignment](asset.md#line-wrapping-and-alignment-part-4)) from the Unicode line breaking algorithm
([UAX #14](https://www.unicode.org/reports/tr14/)), computed by the line break iterator of [ICU](https://icu.unicode.org/)
(ICU4C, the C API). It is the "later UAX #14 adapter" that page names: the output has exactly the shape of
`asset::simpleBreakOpportunities`, which stays the dependency-free path. ICU is a **private** backend: no public header
includes an ICU header, and the Adapter depends on `Terreate::Asset` (and Core through it) only, so an Asset-only consumer never
needs ICU. The component is named for ICU, not for line breaking, because the bidirectional algorithm (UAX #9, #560) is meant to join it
later over the same backend, in another header of the same component.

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
function keeps the "no hidden state" rule of Asset's own text functions. Non-goals: hyphenation, justification, the bidirectional
algorithm (a later part of this component), word breaking for Chinese and Japanese phrases (ICU's `lw=phrase`, which is not selected),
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
which holds the break iterators; its data library `libicudata` is loaded through it; `libicui18n` is not used). Where it comes from, in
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

## Errors

`IcuError` (category `terreate.adapter.asset_icu`, values from 1, append-only): `invalid_option` (a strictness that is not an
enumerator), `out_of_memory`, `backend_failure` (ICU could not open a break iterator, for example because its data is missing, or broke an
invariant the Adapter relies on; the message names the ICU error), `backend_version_mismatch`. The failures of the text itself are
`asset::TextShapeError` values: `invalid_utf8`, `text_too_long` (above `limits.max_text_bytes`, or 2 GiB, the most ICU indexes),
`limit_exceeded` (code points), `invalid_policy`, `invalid_language`, `size_overflow`. The checks are made in this order: the
options (strictness, policy), the language, the version of the loaded ICU, the text.
