// #561: the ICU Adapter, UAX #14 line break opportunities (with kinsoku) for Asset's
// BreakOpportunity list. CPU-only: it links the Adapter (and so Asset) alone, with no Vulkan, no
// Graphics, no font and no file system. The public header of the Adapter does not include ICU, so
// this test does not either. Every expectation is a hand-written list of (offset, kind,
// hang_begin) that was worked out from UAX #14 (the rules named in the comments) and checked
// against the ICU release logged by the test; the cases that pin ICU's own tailoring (the
// strictness and the language) say so. The expected values depend on the Unicode data of the ICU
// release (78.3, Unicode 17.0 is the one tested).
#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "icu_text_fixture.hpp"
#include "text_layout_fixture.hpp"

namespace {
namespace asset = terreate::asset;
namespace icu = terreate::adapter::asset_icu;
namespace fx = text_layout_fixture;

const char *test_name = "adapter.asset_icu";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

using Strict = icu::LineBreakStrictness;
using Breaks = std::vector<asset::BreakOpportunity>;

// The compact form of one expected opportunity: M or O, the offset, the first hanging byte.
struct Want {
  char kind;
  std::uint32_t offset;
  std::uint32_t hang;
};

asset::BreakOpportunity toOpportunity(const Want &want) {
  return {want.offset, want.kind == 'M' ? asset::BreakKind::mandatory : asset::BreakKind::optional,
          want.hang};
}

std::string describe(const Breaks &list) {
  std::string text;
  for (const auto &item : list) {
    text += std::string(item.kind == asset::BreakKind::mandatory ? "M" : "O") + ":" +
            std::to_string(item.text_offset) + "/" + std::to_string(item.hang_begin) + " ";
  }
  return list.empty() ? "(none)" : text;
}

std::string describeWant(const std::vector<Want> &list) {
  std::string text;
  for (const auto &item : list)
    text += std::string(1, item.kind) + ":" + std::to_string(item.offset) + "/" +
            std::to_string(item.hang) + " ";
  return list.empty() ? "(none)" : text;
}

// A UTF-8 text from a char8_t literal (the escapes of u8"..." are exact, whatever the compiler's
// execution character set).
std::string S(std::u8string_view text) { return {text.begin(), text.end()}; }

icu::LineBreakOptions options(std::string_view language = "", Strict strictness = Strict::normal,
                              asset::Utf8Policy policy = asset::Utf8Policy::error) {
  const auto tag = asset::makeLanguageTag(language, asset::defaultShapeLimits());
  return {tag ? *tag : asset::LanguageTag{}, strictness, policy};
}

terreate::Result<Breaks> run(const std::string &text, const icu::LineBreakOptions &opts,
                             const asset::ShapeLimits &limits = asset::defaultShapeLimits()) {
  Breaks out;
  if (auto done = icu::lineBreakOpportunities(text, opts, limits, out); !done)
    return std::unexpected(done.error());
  return out;
}

Breaks breaksOf(const std::string &text, const icu::LineBreakOptions &opts) {
  auto result = run(text, opts);
  if (!result) {
    check(false,
          "the call succeeds: " + result.error().code().message() + " " + result.error().detail());
    return {};
  }
  return *result;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void expect(const std::string &name, const std::string &text, const icu::LineBreakOptions &opts,
            const std::vector<Want> &want) {
  const Breaks got = breaksOf(text, opts);
  Breaks expected;
  for (const Want &item : want)
    expected.push_back(toOpportunity(item));
  if (!check(got == expected, name + ": got " + describe(got) + "want " + describeWant(want)))
    return;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void expectOffsets(const std::string &name, const std::string &text,
                   const icu::LineBreakOptions &opts, std::initializer_list<std::uint32_t> want) {
  const Breaks got = breaksOf(text, opts);
  std::vector<std::uint32_t> offsets;
  for (const auto &item : got)
    offsets.push_back(item.text_offset);
  const std::vector<std::uint32_t> expected(want);
  if (!check(offsets == expected, name + ": got " + describe(got))) {
    std::fprintf(stderr, "  want offsets:");
    for (const auto offset : expected)
      std::fprintf(stderr, " %u", offset);
    std::fprintf(stderr, "\n");
  }
}

template <typename T, typename E>
bool expectError(const terreate::Result<T> &result, E code, const std::string &what) {
  if (!check(!result.has_value(), what + ": unexpectedly succeeded"))
    return false;
  if (result.error().code() != make_error_code(code)) {
    check(false, what + ": got " + std::string(result.error().code().category().name()) + " " +
                     result.error().code().message() + " (" + result.error().detail() + ")");
    return false;
  }
  return true;
}

// ---- The contract ---------------------------------------------------------------------------

void testAscii() {
  const auto o = options();
  expect("words", "Hello world", o, {{'O', 6, 5}});
  expect("many spaces hang together", "a  b", o, {{'O', 3, 1}});
  expect("hyphen", "well-known", o, {{'O', 5, 5}}); // LB21: HY ÷ AL, but × before the hyphen
  expect("a space before a hyphenated word", "a well-known b", o,
         {{'O', 2, 1}, {'O', 7, 7}, {'O', 13, 12}});
  expect("no break in a word", "abcdef", o, {});
  expect("no break in an empty text", "", o, {});
  expect("a single space", " ", o, {{'O', 1, 0}});
  expect("tab breaks after itself and hangs", "a\tb", o, {{'O', 2, 1}});
  expect("a space then a tab: the hang never reaches back past the previous opportunity", "a \tb",
         o, {{'O', 2, 1}, {'O', 3, 2}});
  expect("zero width space hangs and breaks", S(u8"a​b"), o, {{'O', 4, 1}});
}

void testMandatoryBreaks() {
  const auto o = options();
  expect("LF", "a\nb", o, {{'M', 2, 1}});
  expect("CR", "a\rb", o, {{'M', 2, 1}});
  expect("CR LF is one terminator", "a\r\nb", o, {{'M', 3, 1}});
  expect("VT", "a\vb", o, {{'M', 2, 1}});
  expect("FF", "a\fb", o, {{'M', 2, 1}});
  expect("NEL (2 bytes)", S(u8"a\u0085b"), o, {{'M', 3, 1}});
  expect("LS (3 bytes)", S(u8"a b"), o, {{'M', 4, 1}});
  expect("PS (3 bytes)", S(u8"a b"), o, {{'M', 4, 1}});
  expect("LF CR is two terminators", "a\n\rb", o, {{'M', 2, 1}, {'M', 3, 2}});
  expect("an empty line", "a\n\nb", o, {{'M', 2, 1}, {'M', 3, 2}});
  expect("spaces before a terminator hang with it", "a  \nb", o, {{'M', 4, 1}});
  expect("spaces before CR LF hang with it", "a \r\nb c", o, {{'M', 4, 1}, {'O', 6, 5}});
  expect("spaces after a terminator", "a\n  b", o, {{'M', 2, 1}, {'O', 4, 2}});
}

void testTrailingText() {
  const auto o = options();
  expect("trailing space", "a b ", o, {{'O', 2, 1}, {'O', 4, 3}});
  expect("trailing spaces", "ab  ", o, {{'O', 4, 2}});
  expect("trailing LF", "a\n", o, {{'M', 2, 1}});
  expect("trailing spaces and LF", "a \n", o, {{'M', 3, 1}});
  expect("trailing CR LF", "a\r\n", o, {{'M', 3, 1}});
  expect("a text of one LF", "\n", o, {{'M', 1, 0}});
  expect("no opportunity at the end without hanging text", "a b", o, {{'O', 2, 1}});
  expect("no opportunity at the end after a hyphen", "a-", o, {});
  expect("no hang for a no-break space", S(u8"a "), o, {});
  expect("an ideographic space is a break after it but not a hanging space", S(u8"a　b"), o,
         {{'O', 4, 4}});
}

void testCjkBetweenIdeographs() {
  const auto o = options("ja");
  expect("ideographs", S(u8"日本語"), o, {{'O', 3, 3}, {'O', 6, 6}});
  expect("hiragana", S(u8"あいう"), o, {{'O', 3, 3}, {'O', 6, 6}});
  expect("ideographs and a space", S(u8"日 本"), o, {{'O', 4, 3}});
  // UAX #14 LB31: an ideograph and a letter may break (the simple function does not break here).
  expect("ideograph and latin", S(u8"日a"), o, {{'O', 3, 3}});
}

// The three strictness levels. Each row: a text, and the offsets of the opportunities that
// strict, normal and loose give. They are the facts that the keyword `lb` changes: ICU's root and
// ja tailoring treat these characters differently, as CSS `line-break` describes.
struct Kinsoku {
  const char *name;
  std::string text;
  std::vector<std::uint32_t> strict;
  std::vector<std::uint32_t> normal;
  std::vector<std::uint32_t> loose;
};

void testKinsokuStrictness() {
  const std::vector<Kinsoku> rows = {
      // Before a small kana (class CJ): strict treats it as NS (no break before), normal and
      // loose as ID (break).
      {"small kana", S(u8"あぁい"), {6}, {3, 6}, {3, 6}},
      {"small tsu", S(u8"あっい"), {6}, {3, 6}, {3, 6}},
      // Before the prolonged sound mark: the same.
      {"prolonged sound mark", S(u8"あーい"), {6}, {3, 6}, {3, 6}},
      // Before the iteration mark: only loose breaks.
      {"iteration mark", S(u8"あ々い"), {6}, {6}, {3, 6}},
      // Before the katakana middle dot: only loose breaks in ja.
      {"middle dot", S(u8"ア・ア"), {6}, {6}, {3, 6}},
      // Never before a closing bracket, comma or full stop, at any strictness.
      {"closing corner bracket", S(u8"あ」い"), {6}, {6}, {6}},
      {"ideographic full stop", S(u8"あ。い"), {6}, {6}, {6}},
      {"ideographic comma", S(u8"あ、い"), {6}, {6}, {6}},
      {"fullwidth closing parenthesis", S(u8"あ）い"), {6}, {6}, {6}},
      // Never after an opening bracket, at any strictness.
      {"opening corner bracket", S(u8"あ「い"), {3}, {3}, {3}},
      {"fullwidth opening parenthesis", S(u8"あ（い"), {3}, {3}, {3}},
      // A fullwidth exclamation mark and the like: only loose allows a break before.
      {"fullwidth exclamation", S(u8"あ！い"), {6}, {6}, {3, 6}},
      {"hyphen after kana", S(u8"あ‐い"), {6}, {6}, {3, 6}},
  };
  const std::array<Strict, 3> levels{Strict::strict, Strict::normal, Strict::loose};
  for (const Kinsoku &row : rows) {
    const std::array<const std::vector<std::uint32_t> *, 3> wants{&row.strict, &row.normal,
                                                                  &row.loose};
    for (std::size_t i = 0; i < levels.size(); ++i) {
      const Breaks got = breaksOf(row.text, options("ja", levels[i]));
      std::vector<std::uint32_t> offsets;
      for (const auto &item : got)
        offsets.push_back(item.text_offset);
      static const char *names[] = {"strict", "normal", "loose"};
      check(offsets == *wants[i],
            std::string("kinsoku ") + row.name + " at " + names[i] + ": got " + describe(got));
    }
  }
  // The strictness really changes the result: at least one row differs between every pair.
  const Breaks strict = breaksOf(S(u8"あぁい"), options("ja", Strict::strict));
  const Breaks normal = breaksOf(S(u8"あぁい"), options("ja", Strict::normal));
  const Breaks loose = breaksOf(S(u8"あ々い"), options("ja", Strict::loose));
  const Breaks loose_vs = breaksOf(S(u8"あ々い"), options("ja", Strict::normal));
  check(strict != normal, "strict and normal differ for a small kana");
  check(loose != loose_vs, "normal and loose differ for the iteration mark");
}

void testStrictnessWithoutLanguage() {
  // The root rules (no language) honour the keyword too, with the same direction.
  expectOffsets("root strict, small kana", S(u8"あぁい"), options("", Strict::strict), {6});
  expectOffsets("root normal, small kana", S(u8"あぁい"), options("", Strict::normal), {3, 6});
  expectOffsets("root loose, iteration mark", S(u8"あ々い"), options("", Strict::loose), {3, 6});
  expectOffsets("und is the root", S(u8"あぁい"), options("und", Strict::strict), {6});
  // The wave dash: ICU's ja, zh and ko rules break before it at `normal`, the root rules do not.
  expectOffsets("root normal, wave dash", S(u8"あ〜い"), options("", Strict::normal), {6});
  expectOffsets("ja normal, wave dash", S(u8"あ〜い"), options("ja", Strict::normal), {3, 6});
  expectOffsets("zh normal, wave dash", S(u8"あ〜い"), options("zh", Strict::normal), {3, 6});
  expectOffsets("ko normal, wave dash", S(u8"あ〜い"), options("ko", Strict::normal), {3, 6});
  expectOffsets("ja-JP is ja", S(u8"あ〜い"), options("ja-JP", Strict::normal), {3, 6});
  expectOffsets("zh-Hant-TW", S(u8"あ〜い"), options("zh-Hant-TW", Strict::normal), {3, 6});
  expectOffsets("a language ICU has no rules for uses the root", S(u8"あ〜い"),
                options("xx", Strict::normal), {6});
  // `loose` allows more in ja (and zh) than in the root rules: the middle dot and the hyphen
  // break at ja/loose and never in the root.
  expectOffsets("root loose, middle dot", S(u8"ア・ア"), options("", Strict::loose), {6});
  expectOffsets("ja loose, middle dot", S(u8"ア・ア"), options("ja", Strict::loose), {3, 6});
  expectOffsets("root loose, hyphen", S(u8"あ‐い"), options("", Strict::loose), {6});
  expectOffsets("zh loose, hyphen", S(u8"あ‐い"), options("zh", Strict::loose), {3, 6});
  // A -u-lb- extension of the tag is ignored: the option decides.
  expectOffsets("the tag's lb extension does not win", S(u8"あぁい"),
                options("ja-u-lb-loose", Strict::strict), {6});
}

void testHangul() {
  // UAX #14 treats a precomposed Hangul syllable like an ideograph (class H2 or H3, LB31): a
  // break is allowed between two syllables, the way Korean text is wrapped without word-break:
  // keep-all, and at spaces.
  const auto o = options("ko");
  expect("syllables", S(u8"한국어"), o, {{'O', 3, 3}, {'O', 6, 6}});
  expect("words", S(u8"한국어 문장"), o, {{'O', 3, 3}, {'O', 6, 6}, {'O', 10, 9}, {'O', 13, 13}});
  // Conjoining jamo L V T form one syllable block (LB26, LB27): no break inside it.
  expect("conjoining jamo", S(u8"한기"), o, {{'O', 9, 9}});
}

void testDictionaryScript() {
  // Thai has no spaces between words: UAX #14 class SA needs a dictionary, which ICU has in its
  // data. "สวัสดีครับ" (hello, polite) breaks between the two words (after 6 characters, 18 bytes).
  expect("thai words", S(u8"\u0E2A\u0E27\u0E31\u0E2A\u0E14\u0E35\u0E04\u0E23\u0E31\u0E1A"),
         options("th"), {{'O', 18, 18}});
}

void testCombiningAndEmoji() {
  const auto o = options("ja");
  // LB9: a combining mark attaches to the character before it.
  expect("combining mark", S(u8"日́本"), o, {{'O', 5, 5}});
  expect("combining mark in latin text", S(u8"é x"), o, {{'O', 4, 3}});
  // LB8a: no break after a ZWJ; LB30b/LB30a: an emoji modifier and a flag pair are not split.
  const std::string family = S(u8"\U0001F468‍\U0001F469‍\U0001F467");
  expect("ZWJ sequence", S(u8"日") + family + S(u8"本"), o, {{'O', 3, 3}, {'O', 21, 21}});
  expect("emoji with a skin tone modifier", S(u8"日\U0001F44D\U0001F3FD本"), o,
         {{'O', 3, 3}, {'O', 11, 11}});
  expect("emoji with a variation selector", S(u8"日❤️本"), o, {{'O', 3, 3}, {'O', 9, 9}});
  expect("two flags: a break between the pairs, never inside one",
         S(u8"日\U0001F1EF\U0001F1F5\U0001F1FA\U0001F1F8本"), o,
         {{'O', 3, 3}, {'O', 11, 11}, {'O', 19, 19}});
  expect("keycap sequence", S(u8"日1️⃣本"), o, {{'O', 3, 3}, {'O', 10, 10}});
}

void testNumbersAndPunctuation() {
  const auto o = options();
  // LB25: no break inside a number, around its separators and its prefix and postfix.
  expect("number with separators", "1,000.50", o, {});
  expect("number in a sentence", "Pay 1,000.50 now", o, {{'O', 4, 3}, {'O', 13, 12}});
  expect("currency prefix", "cost $5 or 5% more", o,
         {{'O', 5, 4}, {'O', 8, 7}, {'O', 11, 10}, {'O', 14, 13}});
  expect("a comma and a full stop between letters and digits", "a,b.c 1.5", o, {{'O', 6, 5}});
  // LB13, LB16: no break before closing punctuation or an exclamation mark.
  expect("closing punctuation", "yes (no) ok!", o, {{'O', 4, 3}, {'O', 9, 8}});
  // LB19: a quotation mark keeps its text on both sides; a space lets a break through.
  expect("quotation", "say \"hi\" now", o, {{'O', 4, 3}, {'O', 9, 8}});
  // UAX #14 allows a break after a slash before a letter (SY ÷ AL), but a slash inside a number
  // ("1/2", "10/12/2026") does not break (LB25).
  expect("url path", "a.com/b/c", o, {{'O', 6, 6}, {'O', 8, 8}});
  expect("a fraction and a date", "1/2 10/12/2026", o, {{'O', 4, 3}});
  // ICU 78 does break after a slash that follows a letter and precedes a digit, although the pair
  // table of LB25 lists SY × NU: pinned here as ICU's behaviour, not as a claim about UAX #14.
  expect("slash before a digit after a letter", "a/1", o, {{'O', 2, 2}});
}

// ---- Offsets are bytes of the original text
// ------------------------------------------------------

void testByteOffsets() {
  const auto o = options();
  // é is 2 bytes, 日 and 本 are 3, an emoji is 4: every offset is a byte offset.
  expect("two-byte letters", S(u8"é é"), o, {{'O', 3, 2}});
  expect("two, three and four byte characters", S(u8"é日\U0001F600本 x"), o,
         {{'O', 2, 2}, {'O', 5, 5}, {'O', 9, 9}, {'O', 13, 12}});
  const std::string text = S(u8"日本語のテキスト、でも、これは長い。");
  const Breaks got = breaksOf(text, options("ja", Strict::strict));
  bool boundaries = !got.empty();
  for (const auto &item : got) {
    // Every offset is the first byte of a character (not a UTF-8 continuation byte).
    boundaries = boundaries && item.text_offset < text.size() &&
                 (static_cast<unsigned char>(text[item.text_offset]) & 0xC0U) != 0x80U &&
                 item.hang_begin == item.text_offset;
  }
  check(boundaries, "every offset of a CJK text starts a character");
}

// ---- Ill-formed UTF-8 ------------------------------------------------------------------------

void testInvalidUtf8() {
  const std::string bad = std::string("a") + "\xFF" + " b";
  expectError(run(bad, options("", Strict::normal, asset::Utf8Policy::error)),
              asset::TextShapeError::invalid_utf8, "policy error fails");
  expect("one replaced byte, offsets of the original", bad,
         options("", Strict::normal, asset::Utf8Policy::replace_fffd), {{'O', 3, 2}});
  const std::string truncated = std::string("x\xE2\x82") + " y";
  expect("a truncated sequence is one replacement", truncated,
         options("", Strict::normal, asset::Utf8Policy::replace_fffd), {{'O', 4, 3}});
  const std::string surrogate = std::string("a\xED\xA0\x80") + " b";
  expect("an encoded surrogate is three replacements", surrogate,
         options("", Strict::normal, asset::Utf8Policy::replace_fffd), {{'O', 5, 4}});
  // The replacement is a character of its own for ICU: the offsets map back to the original bytes.
  const std::string cjk = std::string(S(u8"日")) + "\xFF" + S(u8"本") + "\x80\x80" + S(u8"語");
  const auto replaced = options("ja", Strict::normal, asset::Utf8Policy::replace_fffd);
  const Breaks got = breaksOf(cjk, replaced);
  check(!got.empty(), "a text with replacements has opportunities");
  std::uint32_t previous = 0;
  for (const auto &item : got) {
    check(item.text_offset > previous && item.text_offset < cjk.size() &&
              item.hang_begin == item.text_offset,
          "offsets increase and stay inside the original: " + describe(got));
    previous = item.text_offset;
    // Never inside a well-formed character of the original.
    const bool at_character_start = item.text_offset == 3 || item.text_offset == 4 ||
                                    item.text_offset == 7 || item.text_offset == 8 ||
                                    item.text_offset == 9;
    check(at_character_start, "an offset is a boundary of the replaced text: " + describe(got));
  }
  // The rewritten text keeps kind and hang_begin in original bytes.
  const auto replace = options("", Strict::normal, asset::Utf8Policy::replace_fffd);
  expect("a trailing space after a replaced byte hangs", std::string("a\xFF "), replace,
         {{'O', 3, 2}});
  expect("CR LF after a replaced byte", std::string("\xFF\r\nb"), replace, {{'M', 3, 1}});
  expect("spaces before a replaced byte", std::string("a  \xFF") + "b", replace, {{'O', 3, 1}});
  expect("a real U+FFFD beside a replaced byte", S(u8"a\uFFFD") + "\xFF b", replace, {{'O', 6, 5}});
  // A well-formed U+FFFD is not a replacement and keeps its 3 bytes.
  expect("a real U+FFFD", S(u8"a� b"), options(), {{'O', 5, 4}});
  expect("the same text, a replaced byte", std::string("a\xFF b"),
         options("", Strict::normal, asset::Utf8Policy::replace_fffd), {{'O', 3, 2}});
}

// ---- Errors and limits ----------------------------------------------------------------------

void testErrorsAndLimits() {
  const auto limits = asset::defaultShapeLimits();
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  auto bad_strictness = options("", static_cast<Strict>(0));
  expectError(run("a b", bad_strictness), icu::IcuError::invalid_option, "strictness 0");
  expectError(run("a b", options("", static_cast<Strict>(4))), icu::IcuError::invalid_option,
              "strictness 4");
  expectError(run("a b", options("", Strict::normal, static_cast<asset::Utf8Policy>(0))),
              asset::TextShapeError::invalid_policy, "policy 0");
  // An invalid option is reported before the text is looked at.
  expectError(run("a\xFF", options("", static_cast<Strict>(0))), icu::IcuError::invalid_option,
              "options first");

  // A language that is not a tag: the Asset validator and then ICU.
  asset::LanguageTag good = *asset::makeLanguageTag("ja", limits);
  asset::ShapeLimits short_language = limits;
  short_language.max_language_bytes = 1;
  expectError(run("a b", icu::LineBreakOptions(good, Strict::normal, asset::Utf8Policy::error),
                  short_language),
              asset::TextShapeError::invalid_language, "a tag longer than max_language_bytes");
  check(!asset::makeLanguageTag("1", limits) && !asset::makeLanguageTag("ja--JP", limits),
        "the Asset validator refuses malformed tags (so no LineBreakOptions holds one)");
  // A tag that is well-formed for Asset but that ICU does not parse completely is invalid_language
  // too (here a language subtag of 4 letters followed by a script-like subtag).
  const auto odd = asset::makeLanguageTag("abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh", limits);
  check(
      !odd.has_value() ||
          [&] {
            const auto result =
                run("a b", icu::LineBreakOptions(*odd, Strict::normal, asset::Utf8Policy::error));
            return result.has_value() ||
                   result.error().code() ==
                       make_error_code(asset::TextShapeError::invalid_language);
          }(),
      "an odd tag is accepted or invalid_language, never another error");
  expect("an unknown language is the root", "a b", options("zz"), {{'O', 2, 1}});

  // Limits.
  asset::ShapeLimits small = limits;
  small.max_text_bytes = 4;
  expectError(run("abcde", options(), small), asset::TextShapeError::text_too_long, "text bytes");
  check(run("a b ", options(), small).has_value(), "exactly max_text_bytes is allowed");
  small = limits;
  small.max_codepoints = 3;
  expectError(run(S(u8"日本語の"), options(), small), asset::TextShapeError::limit_exceeded,
              "code points");
  check(run(S(u8"日本語"), options(), small).has_value(), "exactly max_codepoints is allowed");

  // `out` is cleared first and empty again on failure.
  Breaks out{{1, asset::BreakKind::optional, 1}};
  const auto failed = icu::lineBreakOpportunities("a\xFF", options(), limits, out);
  check(!failed && out.empty(), "out is empty after a failure");
  out.push_back({1, asset::BreakKind::optional, 1});
  check(icu::lineBreakOpportunities("", options(), limits, out) && out.empty(),
        "out is cleared for an empty text");
}

void testLongText() {
  std::string text;
  const std::uint32_t words = 12000;
  for (std::uint32_t i = 0; i < words; ++i)
    text += "word ";
  const Breaks got = breaksOf(text, options());
  bool exact = got.size() == words;
  for (std::uint32_t i = 0; exact && i < words; ++i)
    exact = got[i] == asset::BreakOpportunity{5 * i + 5, asset::BreakKind::optional, 5 * i + 4};
  check(exact, "12000 words: one opportunity after each, the last for the trailing space");
  // The largest text the default limits allow (65536 bytes).
  std::string big(65535, 'a');
  big.push_back(' ');
  expect("the longest default text", big, options(), {{'O', 65536, 65535}});
  // One byte more is above the default limit.
  expectError(run(big + "b", options()), asset::TextShapeError::text_too_long, "above the limit");
}

// ---- Comparison with the simple function -----------------------------------------------------

Breaks simpleOf(const std::string &text) {
  Breaks out;
  const auto done = asset::simpleBreakOpportunities(text, asset::Utf8Policy::error,
                                                    asset::defaultShapeLimits(), out);
  check(done.has_value(), "simpleBreakOpportunities succeeds");
  return out;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void expectAgree(const std::string &name, const std::string &text) {
  const Breaks full = breaksOf(text, options("ja", Strict::normal));
  const Breaks simple = simpleOf(text);
  check(full == simple, name + ": ICU " + describe(full) + "simple " + describe(simple));
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void expectDiffer(const std::string &name, const std::string &text, const Breaks &icu_wants,
                  const Breaks &simple_wants) {
  const Breaks full = breaksOf(text, options("ja", Strict::normal));
  const Breaks simple = simpleOf(text);
  check(full == icu_wants, name + ": ICU got " + describe(full));
  check(simple == simple_wants, name + ": simple got " + describe(simple));
}

void testSimpleSubsetAgrees() {
  // On the documented subset of simpleBreakOpportunities (spaces, terminators, a hyphen between
  // ASCII letters or digits, ideographs and kana that are not kinsoku) the two agree exactly.
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"empty", ""},
      {"one word", "word"},
      {"words", "the quick brown fox"},
      {"leading and trailing spaces", "  a  b  "},
      {"tab", "a\tb"},
      {"terminators", "a\nb\r\nc\rd\ve\ff"},
      {"hyphenated", "well-known x-y"},
      {"ideographs", S(u8"日本語")},
      {"kana", S(u8"あいうえお")},
      {"ideographs, spaces, terminators", S(u8"日本 語\n日本語\r\n")},
      {"stop before a CJK character", S(u8"日本、語。日")},
      {"NEL, LS, PS", S(u8"a\u0085b c d")},
  };
  for (const auto &[name, text] : cases)
    expectAgree(name, text);

  // A fixed-seed random texts over a letters-spaces-terminators alphabet, and over an ideograph
  // alphabet: still the same lists.
  fx::Lcg rng(0x561);
  const std::array<std::string, 9> latin{"a", "b", "c", " ", " ", "\n", "d", "ef", "\r\n"};
  const std::array<std::string, 8> cjk{S(u8"日"), S(u8"本"), S(u8"語"), S(u8"あ"),
                                       " ",       "\n",      S(u8"字"), S(u8"い")};
  for (std::uint32_t round = 0; round < 300; ++round) {
    std::string a;
    std::string b;
    const std::uint32_t length = 1 + rng.below(30);
    for (std::uint32_t i = 0; i < length; ++i) {
      a += latin[rng.below(static_cast<std::uint32_t>(latin.size()))];
      b += cjk[rng.below(static_cast<std::uint32_t>(cjk.size()))];
    }
    expectAgree("random latin " + std::to_string(round), a);
    expectAgree("random cjk " + std::to_string(round), b);
  }
}

void testSimpleDifferences() {
  // Each difference, with the reason (docs/architecture/asset_icu.md lists them too).
  using O = asset::BreakKind;
  // 1. Punctuation of CJK text: U+300D is not in the CJK set of the simple function, so it has no
  //    break around a bracket at all; ICU breaks after the closing bracket (never before it).
  expectDiffer("closing bracket", S(u8"あ」い"), {{6, O::optional, 6}}, {});
  // 2. A CJK character next to a Latin letter: ICU breaks (LB31), simple does not.
  expectDiffer("ideograph, latin", S(u8"日a"), {{3, O::optional, 3}}, {});
  // 3. A hyphen between more than letters and digits: ICU breaks after "--", simple does not.
  expectDiffer("double hyphen", "a--b", {{3, O::optional, 3}}, {});
  // 4. A hyphen before a digit: simple breaks after "x-" before the 1, ICU does not (LB25: HY × NU,
  //    so a hyphen that may be a minus sign stays with its number). "-5" alone has no break in
  //    either.
  expectDiffer("hyphen before a digit", "x-1", {}, {{2, O::optional, 2}});
  expectDiffer("leading hyphen", "x -5", {{2, O::optional, 1}}, {{2, O::optional, 1}});
  // 5. A slash: ICU breaks after it before a letter, simple does not.
  expectDiffer("slash", "a/b", {{2, O::optional, 2}}, {});
  // 6. Hangul: ICU breaks between syllables, simple does not (Hangul is not in its CJK set).
  expectDiffer("hangul", S(u8"한국"), {{3, O::optional, 3}}, {});
  // 7. A space-like character that is not a breaking space: ICU breaks after an ideographic space.
  expectDiffer("ideographic space", S(u8"a　b"), {{4, O::optional, 4}}, {});
  // 8. An em dash: UAX #14 class B2 allows a break before and after it; simple does not.
  expectDiffer("em dash", S(u8"a\u2014b"), {{1, O::optional, 1}, {4, O::optional, 4}}, {});
}

// ---- Integration with layoutLines ------------------------------------------------------------

asset::ShapeResult shapeByCodepoint(const std::string &text) {
  bool ok = false;
  asset::ShapeResult result = icu_text_fixture::shapeByCodepoint(text, ok);
  check(ok, "decode the layout text");
  return result;
}

struct LineText {
  std::uint32_t begin;
  std::uint32_t end;
};

std::vector<LineText> layoutOf(const std::string &text, const Breaks &breaks, float width) {
  const asset::FontSet set = fx::makeSet();
  const asset::LayoutOptions layout_options{width,
                                            asset::TextAlignment::left,
                                            10.0F,
                                            asset::LineHeight::fromFonts(),
                                            asset::OverflowPolicy::allow,
                                            100};
  const auto laid = asset::layoutLines(shapeByCodepoint(text), breaks, set, layout_options,
                                       asset::defaultShapeLimits());
  if (!check(laid.has_value(), "layoutLines succeeds"))
    return {};
  std::vector<LineText> lines;
  for (const auto &line : laid->lines)
    lines.push_back({line.text_begin, line.text_end});
  return lines;
}

bool sameLines(const std::vector<LineText> &a, const std::vector<LineText> &b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](const LineText &x, const LineText &y) {
           return x.begin == y.begin && x.end == y.end;
         });
}

void testLayoutLines() {
  // "あいうーえお": 6 fullwidth characters of 10 px; the width of 30 px holds three. The prolonged
  // sound mark is the 4th character (bytes 9..12): a line may not end before it at strict.
  const std::string text = S(u8"あいうーえお");
  const auto strict = breaksOf(text, options("ja", Strict::strict));
  const auto normal = breaksOf(text, options("ja", Strict::normal));
  const auto simple = simpleOf(text);
  const std::vector<LineText> strict_lines = layoutOf(text, strict, 30.0F);
  const std::vector<LineText> normal_lines = layoutOf(text, normal, 30.0F);
  const std::vector<LineText> simple_lines = layoutOf(text, simple, 30.0F);
  // strict: no line starts with the mark, so "あい" | "うーえ" | "お".
  check(sameLines(strict_lines, {{0, 6}, {6, 15}, {15, 18}}),
        "strict: kinsoku keeps ー off a line start");
  // normal: the mark may start a line: "あいう" | "ーえお".
  check(sameLines(normal_lines, {{0, 9}, {9, 18}}), "normal: ー may start a line");
  // The simple function has no kinsoku: the same lines as normal.
  check(sameLines(simple_lines, normal_lines), "simpleBreakOpportunities has no kinsoku");
  // A closing bracket and a full stop never start a line (any strictness), and an opening bracket
  // never ends one: "あい。うえ" at 20 px: い。 stay together (the line is 30 px, wider than 20:
  // the closing mark may hang on no rule here, so the unit is an overflow of one character).
  const std::string mixed = S(u8"あい。うえ「おか」");
  for (const Strict level : {Strict::strict, Strict::normal, Strict::loose}) {
    const auto list = breaksOf(mixed, options("ja", level));
    const auto lines = layoutOf(mixed, list, 25.0F);
    bool ok = !lines.empty();
    for (const auto &line : lines) {
      const std::string_view part(mixed.data() + line.begin, line.end - line.begin);
      ok = ok && !part.starts_with(S(u8"。")) && !part.starts_with(S(u8"」")) &&
           !part.ends_with(S(u8"「"));
    }
    check(ok, "no line starts with a closing mark or ends with an opening one");
  }
  // A text with a mandatory break and hanging spaces: the terminator and the spaces hang, so the
  // line of "ab " plus "cd" fits when "ab" does.
  const std::string latin = "ab cd\nef";
  const auto latin_breaks = breaksOf(latin, options());
  const auto lines = layoutOf(latin, latin_breaks, 12.0F);
  check(sameLines(lines, {{0, 3}, {3, 6}, {6, 8}}), "latin lines through layoutLines");
}

void testThreads() {
  // One call per thread, no shared state: the same text gives the same list.
  const std::string text = S(u8"日本語のテキスト、でも、これは長い。\nab cd");
  const Breaks reference = breaksOf(text, options("ja", Strict::strict));
  std::vector<Breaks> results(4);
  std::vector<std::thread> threads;
  threads.reserve(results.size());
  for (std::size_t i = 0; i < results.size(); ++i) {
    threads.emplace_back([&, i] {
      Breaks local;
      for (int round = 0; round < 50; ++round) {
        const auto done = icu::lineBreakOpportunities(text, options("ja", Strict::strict),
                                                      asset::defaultShapeLimits(), local);
        if (!done)
          local.clear();
      }
      results[i] = local;
    });
  }
  for (auto &thread : threads)
    thread.join();
  for (const auto &list : results)
    check(list == reference, "concurrent calls give the same list");
}

void testVersions() {
  // The versions are logged by main; here: they are well-formed and constant.
  const std::string_view icu_version = icu::backendVersion();
  const std::string_view unicode_version = icu::unicodeVersion();
  check(!icu_version.empty() && icu_version.find('.') != std::string_view::npos,
        "the ICU version looks like MAJOR.MINOR");
  check(!unicode_version.empty() && unicode_version.find('.') != std::string_view::npos,
        "the Unicode version looks like MAJOR.MINOR");
  check(icu::backendVersion().data() == icu_version.data(), "the version is a constant");
  check(icu::icu_error_category().name() == std::string_view("terreate.adapter.asset_icu"),
        "category name");
  check(make_error_code(icu::IcuError::invalid_option).value() == 1, "error values start at 1");
}

} // namespace

int main() {
  try {
    std::printf("%s: icu=%s unicode=%s\n", test_name, std::string(icu::backendVersion()).c_str(),
                std::string(icu::unicodeVersion()).c_str());
    testAscii();
    testMandatoryBreaks();
    testTrailingText();
    testCjkBetweenIdeographs();
    testKinsokuStrictness();
    testStrictnessWithoutLanguage();
    testHangul();
    testDictionaryScript();
    testCombiningAndEmoji();
    testNumbersAndPunctuation();
    testByteOffsets();
    testInvalidUtf8();
    testErrorsAndLimits();
    testLongText();
    testSimpleSubsetAgrees();
    testSimpleDifferences();
    testLayoutLines();
    testThreads();
    testVersions();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: unexpected exception: %s\n", test_name, error.what());
    return 1;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: cpu=PASS\n", test_name);
  return 0;
}
