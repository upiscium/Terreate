#ifndef TERREATE_ADAPTER_ASSET_ICU_BIDI_HPP
#define TERREATE_ADAPTER_ASSET_ICU_BIDI_HPP

#include <cstdint>
#include <string_view>
#include <vector>

#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/core/result.hpp>

/// The bidi levels of the ICU Adapter (#560, part 1 of the bidi stage): the paragraph direction and
/// the embedding levels of UAX #9 (rules P, X, W, N and I), computed with ICU's `ubidi`, as the
/// level runs `asset::shapeBidiText` shapes. ICU is a private implementation detail here as well:
/// no public header includes it. The same rules as `lineBreakOpportunities` hold: no state between
/// calls, no thread, no file, no environment variable, no process locale; ICU is NOT sandboxed
/// and has no time bound, the text is bounded by `asset::ShapeLimits`.
///
/// What this part does NOT do (part 2 of #560, a later change): the visual reordering of the
/// runs of a line (rules L1 and L2 per line, after `asset::layoutLines`), mirrored characters
/// (L4) and the treatment of right to left runs in `layoutLines` (an rtl run is still one
/// unbreakable unit there). See docs/architecture/asset_icu.md.
namespace terreate::adapter::asset_icu {

/// How the base direction of each paragraph is decided. REQUIRED: there is no default, 0 is not an
/// enumerator.
enum class ParagraphDirection : std::uint8_t {
  /// Every paragraph has base level 0 (left to right).
  ltr = 1,
  /// Every paragraph has base level 1 (right to left).
  rtl,
  /// Rules P2 and P3 decide for each paragraph: its first strong character (L, R or AL, skipping
  /// the text between an isolate initiator and its matching PDI) gives level 0 for L and 1 for R
  /// or AL. A paragraph with NO strong character is LEFT TO RIGHT (ICU's `UBIDI_DEFAULT_LTR`).
  auto_first_strong,
};

/// The options of one `resolveBidi` call. Constructor-required: no member has a default.
struct BidiOptions {
  /// How the base direction of each paragraph is decided.
  ParagraphDirection paragraph;
  /// What to do with ill-formed UTF-8 (the policy of `asset::decodeUtf8`): `error` fails, and
  /// `replace_fffd` resolves the text as if each ill-formed subsequence were one U+FFFD (class ON);
  /// offsets still index the ORIGINAL bytes.
  asset::Utf8Policy utf8;

  /// Builds the options; nothing is checked until `resolveBidi`.
  BidiOptions(ParagraphDirection paragraph_direction, asset::Utf8Policy utf8_policy) noexcept
      : paragraph(paragraph_direction), utf8(utf8_policy) {}
};

/// One paragraph of the text (UAX #9 rule P1: a paragraph ends after a paragraph separator, class
/// B: LF, CR, CR LF, NEL, U+001C to U+001E, U+2029; the separator belongs to the paragraph it
/// ends). The paragraphs partition the text in order.
struct BidiParagraph {
  /// The first byte of the paragraph in the original text.
  std::uint32_t text_begin = 0;
  /// One past the last byte of the paragraph (including its separator); above `text_begin`.
  std::uint32_t text_end = 0;
  /// The paragraph embedding level: 0 or 1.
  std::uint8_t base_level = 0;
  /// The paragraph's level runs are `BidiResult::runs[run_begin, run_end)`.
  std::uint32_t run_begin = 0;
  /// One past the paragraph's last level run.
  std::uint32_t run_end = 0;

  /// Equal when all members are equal.
  [[nodiscard]] friend constexpr bool operator==(const BidiParagraph &,
                                                 const BidiParagraph &) noexcept = default;
};

/// The output of `resolveBidi`, in LOGICAL (text) order.
struct BidiResult {
  /// The paragraphs; empty for an empty text.
  std::vector<BidiParagraph> paragraphs{};
  /// The level runs of all paragraphs in text order: maximal ranges of one level inside a
  /// paragraph. They partition the text (the first starts at byte 0, each starts where the
  /// previous ended, the last ends at `text.size()`), so the vector is a valid list for
  /// `asset::shapeBidiText` and `asset::itemizeBidiRuns`. Two neighbours of the same level are
  /// possible only across a paragraph boundary (a run never spans two paragraphs).
  std::vector<asset::BidiLevelRun> runs{};
};

/// Resolves the paragraphs and the embedding levels of `text` (UAX #9, with ICU's `ubidi_setPara`
/// and `ubidi_getLevels`). `out` is cleared first and empty again on failure.
///
/// **Paragraphs** are found by the Adapter (rule P1: after each Bidi_Class B character, CR LF as
/// one) and resolved one at a time, each with its own base direction under `auto_first_strong`.
/// A text that ends in a separator has no empty paragraph after it.
///
/// **The levels** are those the Unicode test data (`BidiCharacterTest.txt`, `BidiTest.txt`) lists:
/// the result of rules P, X, W, N and I and of L1 applied as if each paragraph were one line (a
/// paragraph separator, and the whitespace and isolate formatting characters before it or at the
/// end of the paragraph, get the paragraph level). Rule L1 must be applied again for each line when
/// the text is wrapped: that is part 2 of #560. ICU does not give the levels the algorithm defines
/// for a text whose characters are all of one direction (it returns the paragraph level for all;
/// for example `LRE a` in an ltr paragraph has level 2 by the rules and 0 by ICU's shortcut): the
/// Adapter avoids that shortcut, so the levels are the algorithm's. The conformance test
/// (docs/architecture/asset_icu.md) shows where ICU 78.3 still differs from the data (21 of 91707
/// lines of `BidiCharacterTest.txt`, none of 770241 cases of `BidiTest.txt`): an isolate between
/// embeddings, a bracket pair under an embedding or override, and 64 nested brackets. A nonspacing
/// mark after a bracket at the end of a paragraph, which ICU leaves at the paragraph level, is
/// corrected by the Adapter.
///
/// **Explicit formatting characters** (LRE, RLE, LRO, RLO, PDF, LRI, RLI, FSI, PDI, and the marks
/// LRM, RLM and ALM) STAY in the text: nothing is removed and no offset moves. The isolate
/// initiators and PDI are not removed by the algorithm either: they are neutrals at the level
/// the rules give them. LRE, RLE, LRO, RLO and PDF (and a BN such as ZERO WIDTH SPACE), which the
/// algorithm removes (X9) and the Unicode test data leaves without a level, get ICU's choice: the
/// level of the character that FOLLOWS them in the paragraph, and the paragraph level where
/// nothing follows (the end of the paragraph, L1). Pinned by the tests.
///
/// **Offsets** are byte offsets into the ORIGINAL `text` (also where ill-formed UTF-8 was
/// replaced). ICU works on UTF-16; the Adapter builds the mapping between code points and UTF-16
/// units itself (a code point above U+FFFF is two units with one level).
///
/// Empty text gives no paragraphs and no runs. A paragraph with no strong character under
/// `ParagraphDirection::auto_first_strong` is ltr.
///
/// **Levels above 125.** UAX #9 allows 125 nested explicit levels and one more for a strong
/// character of the opposite direction inside the deepest one (level 126). `asset::ShapedRun`
/// carries at most 125, so a text that resolves to 126 (more than 62 nested embeddings) fails with
/// `asset::TextShapeError::limit_exceeded`.
///
/// Fails with `asset::TextShapeError::invalid_utf8` (policy error), `text_too_long` (above
/// `limits.max_text_bytes`, or 2 GiB), `limit_exceeded` (more than `limits.max_codepoints` code
/// points, or a level above 125), `invalid_policy` (a policy that is not an enumerator),
/// `size_overflow` (memory for the result), and with `IcuError::invalid_option` (a paragraph
/// direction that is not an enumerator), `IcuError::out_of_memory`, `IcuError::backend_failure`
/// and `IcuError::backend_version_mismatch`. The checks are made in this order: the options, the
/// version of the loaded ICU, the text.
///
/// Cost: linear in the text apart from ICU's own work (one `ubidi_setPara` per paragraph, with
/// three more UTF-16 units appended per paragraph, see the docs). Threads: no hidden state, the
/// arguments are only read, concurrent calls are allowed.
[[nodiscard]] auto resolveBidi(std::string_view text, const BidiOptions &options,
                               const asset::ShapeLimits &limits, BidiResult &out)
    -> terreate::Result<void>;

} // namespace terreate::adapter::asset_icu

#endif // TERREATE_ADAPTER_ASSET_ICU_BIDI_HPP
