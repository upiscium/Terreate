// #560 part 1: the ICU Adapter's bidi levels (UAX #9 paragraphs and embedding levels). CPU-only: it
// links the Adapter (and so Asset) alone. Every expectation is a hand-written list of level runs
// that was worked out from UAX #9 (the rules named in the comments) and checked against the ICU
// release logged by the test. The official data (BidiTest.txt, BidiCharacterTest.txt) is the job
// of adapter.asset_icu.bidi_conformance.
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_shape.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace icu = terreate::adapter::asset_icu;

const char *test_name = "adapter.asset_icu.bidi";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

using Dir = icu::ParagraphDirection;

// A UTF-8 text from a char8_t literal (the escapes of u8"..." are exact).
std::string S(std::u8string_view text) { return {text.begin(), text.end()}; }

// The compact form of a result: "P0-4/0" is a paragraph (bytes, base level), "0-4:0" a level run.
std::string describe(const icu::BidiResult &result) {
  std::string text;
  for (const auto &paragraph : result.paragraphs)
    text += "P" + std::to_string(paragraph.text_begin) + "-" + std::to_string(paragraph.text_end) +
            "/" + std::to_string(paragraph.base_level) + "[" + std::to_string(paragraph.run_begin) +
            "," + std::to_string(paragraph.run_end) + ") ";
  for (const auto &run : result.runs)
    text += std::to_string(run.text_begin) + "-" + std::to_string(run.text_end) + ":" +
            std::to_string(run.level) + " ";
  return text.empty() ? "(empty)" : text;
}

terreate::Result<icu::BidiResult>
resolve(const std::string &text, Dir direction, asset::Utf8Policy policy = asset::Utf8Policy::error,
        const asset::ShapeLimits &limits = asset::defaultShapeLimits()) {
  icu::BidiResult out;
  const icu::BidiOptions options(direction, policy);
  if (auto done = icu::resolveBidi(text, options, limits, out); !done)
    return std::unexpected(done.error());
  return out;
}

struct Level {
  std::uint32_t begin;
  std::uint32_t end;
  std::uint8_t level;
};
struct Para {
  std::uint32_t begin;
  std::uint32_t end;
  std::uint8_t base;
  std::uint32_t run_begin;
  std::uint32_t run_end;
};

// Checks the runs and the paragraphs of a call, and the invariants every result has.
void expect(const std::string &name, const std::string &text, Dir direction,
            std::initializer_list<Para> paragraphs, std::initializer_list<Level> runs,
            asset::Utf8Policy policy = asset::Utf8Policy::error) {
  const auto result = resolve(text, direction, policy);
  if (!check(result.has_value(),
             name + ": the call succeeds: " + (result ? "" : result.error().detail())))
    return;
  icu::BidiResult expected;
  for (const Para &p : paragraphs)
    expected.paragraphs.push_back({p.begin, p.end, p.base, p.run_begin, p.run_end});
  for (const Level &r : runs)
    expected.runs.push_back({r.begin, r.end, r.level});
  check(result->paragraphs == expected.paragraphs && result->runs == expected.runs,
        name + ": got " + describe(*result) + "want " + describe(expected));
  // The runs partition the text and are a valid list for the shaping functions.
  check(asset::validate(result->runs, text.size()).has_value(),
        name + ": the runs are a valid level run list");
}

// One paragraph of the whole text, the runs given.
void expect1(const std::string &name, const std::string &text, Dir direction, std::uint8_t base,
             std::initializer_list<Level> runs,
             asset::Utf8Policy policy = asset::Utf8Policy::error) {
  expect(name, text, direction,
         {{0, static_cast<std::uint32_t>(text.size()), base, 0,
           static_cast<std::uint32_t>(runs.size())}},
         runs, policy);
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

void testLtrOnly() {
  const std::string text = "abc def, ghi.";
  for (const Dir direction : {Dir::ltr, Dir::auto_first_strong})
    expect1("ltr text", text, direction, 0, {{0, 13, 0}});
  // An ltr text in an rtl paragraph: letters are level 2 (I2), the spaces between them too (N1:
  // between two L), the final full stop is a neutral at the end: the embedding direction, level 1.
  expect1("ltr text, rtl paragraph", text, Dir::rtl, 1, {{0, 12, 2}, {12, 13, 1}});
}

void testRtlOnly() {
  const std::string hebrew = S(u8"שלום עולם"); // 4 + space + 4 letters, 2 bytes each: 17 bytes
  check(hebrew.size() == 17, "the Hebrew text has 17 bytes");
  expect1("hebrew auto", hebrew, Dir::auto_first_strong, 1, {{0, 17, 1}});
  expect1("hebrew rtl", hebrew, Dir::rtl, 1, {{0, 17, 1}});
  // Strong R in an ltr paragraph is level 1; the space between two R is R (N1), not the paragraph.
  expect1("hebrew ltr", hebrew, Dir::ltr, 0, {{0, 17, 1}});
  const std::string arabic = S(u8"مرحبا بالعالم");
  expect1("arabic auto", arabic, Dir::auto_first_strong, 1,
          {{0, static_cast<std::uint32_t>(arabic.size()), 1}});
}

void testMixed() {
  // Hebrew, space, Latin, space, digits in the first-strong (rtl) paragraph. The space between R
  // and L takes the embedding direction (N2: R, level 1); the Latin letters are L at level 1: 2;
  // the digits are EN after an L: W7 makes them L, so the space before them is between two L: 2.
  expect1("R then L then digits", S(u8"אבג abc 123"), Dir::auto_first_strong, 1,
          {{0, 7, 1}, {7, 14, 2}});
  // Digits after an R stay EN (no W7): at an odd level I2 raises them to 2; the space between R
  // and EN is R (N1: EN counts as R): 1.
  expect1("R then digits", S(u8"אבג 123"), Dir::auto_first_strong, 1, {{0, 7, 1}, {7, 10, 2}});
  // An ltr paragraph (first strong L) with Hebrew and numbers: abc|space(N2: L)|Hebrew R=1|
  // space(R,EN: R)|digits EN after R: level 0 + 2 = 2 (I1).
  expect1("L then R then digits", S(u8"abc אבג 123"), Dir::auto_first_strong, 0,
          {{0, 4, 0}, {4, 11, 1}, {11, 14, 2}});
  // Arabic-Indic digits are AN: level 2 in an ltr paragraph (I1), and 2 in rtl (I2).
  expect1("arabic digits ltr", S(u8"a ١٢٣"), Dir::ltr, 0, {{0, 2, 0}, {2, 8, 2}});
  // The same Hebrew + Latin text with the three explicit directions.
  const std::string text = S(u8"אבג abc");
  expect1("mixed ltr", text, Dir::ltr, 0, {{0, 6, 1}, {6, 10, 0}});
  expect1("mixed rtl", text, Dir::rtl, 1, {{0, 7, 1}, {7, 10, 2}});
}

void testExplicit() {
  // The formatting characters stay in the text: nothing is removed, every byte is in a run (the
  // runs partition the text, which `expect` checks). ICU gives each of LRE, RLE, LRO, RLO, PDF
  // (and a BN such as U+200B) the level of the character that FOLLOWS it in the paragraph, and the
  // paragraph level at the end of the paragraph (L1); the UBA removes them (X9) and the Unicode
  // test data does not specify their level. The embedded characters get the level the rules give.
  const std::string lre = "\xE2\x80\xAA";
  const std::string rle = "\xE2\x80\xAB";
  const std::string pdf = "\xE2\x80\xAC";
  const std::string lro = "\xE2\x80\xAD";
  const std::string rlo = "\xE2\x80\xAE";
  const std::string alef = S(u8"א");
  // a RLE b PDF c in an ltr paragraph: RLE opens level 1, b is L at an odd level: 2; the RLE has
  // the level of b (2), the PDF the level of c (0).
  expect1("rle", "a" + rle + "b" + pdf + "c", Dir::ltr, 0, {{0, 1, 0}, {1, 5, 2}, {5, 9, 0}});
  // LRE opens level 2 from 0; b is L at level 2.
  expect1("lre", "a" + lre + "b" + pdf + "c", Dir::ltr, 0, {{0, 1, 0}, {1, 5, 2}, {5, 9, 0}});
  // RLO overrides the characters to R at level 1: b and c are level 1 (no I2 step: they are R).
  expect1("rlo", "a" + rlo + "bc" + pdf + "d", Dir::ltr, 0, {{0, 1, 0}, {1, 6, 1}, {6, 10, 0}});
  // LRO in an ltr paragraph forces L at level 2: the Hebrew letters are level 2, not 1.
  expect1("lro", "x" + lro + alef + alef + pdf, Dir::ltr, 0, {{0, 1, 0}, {1, 8, 2}, {8, 11, 0}});
  // An unmatched PDF and an RLE with nothing after it change nothing: the paragraph level.
  expect1("unmatched pdf", pdf + "a", Dir::ltr, 0, {{0, 4, 0}});
  expect1("trailing rle", "a" + rle, Dir::ltr, 0, {{0, 4, 0}});
  // Hebrew, RLE b PDF, Hebrew: the Hebrew is level 1, b inside the embedding is 2.
  expect1("rle between R", alef + rle + "b" + pdf + alef, Dir::ltr, 0,
          {{0, 2, 1}, {2, 6, 2}, {6, 11, 1}});
  // In an rtl paragraph an LRE reaches level 2 and a trailing PDF gets the paragraph level.
  expect1("lre in rtl", "a" + lre + "b" + pdf + "c", Dir::rtl, 1, {{0, 9, 2}});
  expect1("rle in rtl", rle + "b" + pdf, Dir::rtl, 1, {{0, 4, 4}, {4, 7, 1}});
  // Isolates: a RLI b PDI c in an ltr paragraph. The isolate initiator and PDI are neutrals at the
  // outer level (0), the content b is L inside an odd level: 2.
  const std::string isolate = S(u8"a"
                                "\xE2\x81\xA7"
                                "b"
                                "\xE2\x81\xA9"
                                "c");
  expect1("rli", isolate, Dir::ltr, 0, {{0, 4, 0}, {4, 5, 2}, {5, 9, 0}});
  // FSI picks its own direction from its first strong character: Hebrew gives level 1, and the
  // paragraph's first strong (the Latin a) is not affected by it (P2 skips the isolate).
  const std::string fsi = S(u8"a"
                            "\xE2\x81\xA8"
                            "אב"
                            "\xE2\x81\xA9"
                            "c");
  expect1("fsi hebrew", fsi, Dir::auto_first_strong, 0, {{0, 4, 0}, {4, 8, 1}, {8, 12, 0}});
  // An isolate hides its content from P2: the first strong outside it is the Latin letter.
  const std::string hidden = S(u8"\xE2\x81\xA7"
                               "אב"
                               "\xE2\x81\xA9"
                               "c");
  expect1("p2 skips isolate", hidden, Dir::auto_first_strong, 0,
          {{0, 3, 0}, {3, 7, 1}, {7, 11, 0}});
  // The marks LRM and RLM are strong: RLM makes the paragraph rtl under auto.
  expect1("rlm auto",
          S(u8"\xE2\x80\x8F"
            "abc"),
          Dir::auto_first_strong, 1, {{0, 3, 1}, {3, 6, 2}});
}

void testParagraphs() {
  // Three paragraphs, each with its own base direction under auto; the separator belongs to the
  // paragraph it ends and has that paragraph's level (L1).
  const std::string text = S(u8"abc\nאבג\nxyz");
  expect("auto per paragraph", text, Dir::auto_first_strong,
         {{0, 4, 0, 0, 1}, {4, 11, 1, 1, 2}, {11, 14, 0, 2, 3}},
         {{0, 4, 0}, {4, 11, 1}, {11, 14, 0}});
  // With ltr for every paragraph the Hebrew is level 1 and its separator 0: runs split inside it.
  expect("ltr per paragraph", text, Dir::ltr,
         {{0, 4, 0, 0, 1}, {4, 11, 0, 1, 3}, {11, 14, 0, 3, 4}},
         {{0, 4, 0}, {4, 10, 1}, {10, 11, 0}, {11, 14, 0}});
  // Neighbouring paragraphs of the same level are never merged: a run belongs to one paragraph.
  expect("same level not merged", "ab\ncd", Dir::ltr, {{0, 3, 0, 0, 1}, {3, 5, 0, 1, 2}},
         {{0, 3, 0}, {3, 5, 0}});
  // CR LF is one separator, U+2029 is one (3 bytes), a final separator ends the text without an
  // empty paragraph after it.
  expect("crlf", "a\r\nb", Dir::ltr, {{0, 3, 0, 0, 1}, {3, 4, 0, 1, 2}}, {{0, 3, 0}, {3, 4, 0}});
  expect("ps",
         S(u8"אב"
           "\xE2\x80\xA9"
           "c"),
         Dir::auto_first_strong, {{0, 7, 1, 0, 1}, {7, 8, 0, 1, 2}}, {{0, 7, 1}, {7, 8, 0}});
  expect("final separator", "ab\n", Dir::rtl, {{0, 3, 1, 0, 2}}, {{0, 2, 2}, {2, 3, 1}});
  // A separator alone and an empty line between paragraphs.
  expect("empty paragraph", "a\n\nb", Dir::ltr, {{0, 2, 0, 0, 1}, {2, 3, 0, 1, 2}, {3, 4, 0, 2, 3}},
         {{0, 2, 0}, {2, 3, 0}, {3, 4, 0}});
}

void testMarkAfterBracket() {
  // A nonspacing mark (U+0331, 2 bytes) after a bracket at the end of the paragraph has the level
  // of the bracket, not the paragraph level (ICU alone says the paragraph level;
  // BidiCharacterTest.txt).
  expect1("mark after bracket, ltr", S(u8"אב(ג)\u0331"), Dir::ltr, 0, {{0, 10, 1}});
  expect1("mark after bracket, rtl", "a(b)" + S(u8"\u0331"), Dir::rtl, 1, {{0, 6, 2}});
  // After a ZWJ that follows the bracket the mark and the ZWJ take the same level.
  expect1("mark after bracket and ZWJ", S(u8"א(ב)\u200D\u0331"), Dir::ltr, 0, {{0, 11, 1}});
  // A mark after a letter is untouched (it already has the level of the letter).
  expect1("mark after letter", S(u8"אב\u0331"), Dir::ltr, 0, {{0, 6, 1}});
}

void testAutoWithoutStrong() {
  // No strong character: left to right (documented); an rtl paragraph direction is kept.
  expect1("no strong auto", "123 !", Dir::auto_first_strong, 0, {{0, 5, 0}});
  expect1("no strong rtl", "123 !", Dir::rtl, 1, {{0, 3, 2}, {3, 5, 1}});
  // Each paragraph decides on its own: the second has no strong character, the first is rtl.
  expect("auto, second paragraph neutral", S(u8"אב\n12"), Dir::auto_first_strong,
         {{0, 5, 1, 0, 1}, {5, 7, 0, 1, 2}}, {{0, 5, 1}, {5, 7, 0}});
}

void testEmpty() {
  for (const Dir direction : {Dir::ltr, Dir::rtl, Dir::auto_first_strong}) {
    icu::BidiResult out;
    out.paragraphs.push_back({});
    out.runs.push_back({1, 2, 3});
    const icu::BidiOptions options(direction, asset::Utf8Policy::error);
    check(icu::resolveBidi("", options, asset::defaultShapeLimits(), out).has_value() &&
              out.paragraphs.empty() && out.runs.empty(),
          "empty text gives no paragraph and no run (and clears out)");
  }
}

void testInvalidUtf8() {
  const asset::ShapeLimits limits = asset::defaultShapeLimits();
  const std::string bad = std::string(S(u8"אב")) + "\xFF" + "c";
  expectError(resolve(bad, Dir::auto_first_strong, asset::Utf8Policy::error),
              asset::TextShapeError::invalid_utf8, "policy error");
  // replace_fffd: the stray byte is one U+FFFD, a neutral between R and L: in the rtl paragraph it
  // is level 1 (N2); offsets index the original 6 bytes: the replacement is the byte 4..5.
  expect1("replace stray byte", bad, Dir::auto_first_strong, 1, {{0, 5, 1}, {5, 6, 2}},
          asset::Utf8Policy::replace_fffd);
  // A truncated three-byte sequence (E2 82) is one replacement of two original bytes.
  const std::string truncated = std::string("a") + "\xE2\x82" + S(u8"א");
  expect1("replace truncated sequence", truncated, Dir::ltr, 0, {{0, 3, 0}, {3, 5, 1}},
          asset::Utf8Policy::replace_fffd);
  expectError(resolve("a", Dir::ltr, static_cast<asset::Utf8Policy>(0)),
              asset::TextShapeError::invalid_policy, "policy 0");
  expectError(resolve("a", Dir::ltr, static_cast<asset::Utf8Policy>(9)),
              asset::TextShapeError::invalid_policy, "policy 9");
  (void)limits;
}

void testMultibyteOffsets() {
  // 1-, 2-, 3- and 4-byte characters, and UTF-16 surrogate pairs. U+10800 and U+10802 are
  // Phoenician letters (class R, 4 bytes, two UTF-16 units), U+1D400 a mathematical bold capital A
  // (class L, 4 bytes), U+00E9 and U+20AC (2 and 3 bytes). In an ltr paragraph the R are level 1.
  const std::string text = S(u8"aé€\U00010800\U00010801b\U0001D400\U00010802c");
  // a(1) e-acute(2) euro(3) = 6 bytes level 0 (the euro sign is ET, a neutral between L and R: N2:
  // 0... but it follows L and precedes R: embedding direction 0); R R = 8 bytes level 1; b(1)
  // math A(4) = 5 level 0; R = 4 level 1; c = 1.
  expect1("multibyte ltr", text, Dir::ltr, 0,
          {{0, 6, 0}, {6, 14, 1}, {14, 19, 0}, {19, 23, 1}, {23, 24, 0}});
  // Every run boundary is the start of a code point (not inside a multibyte sequence).
  const auto result = resolve(text, Dir::ltr);
  if (result) {
    for (const auto &run : result->runs) {
      const auto at = [&](std::uint32_t offset) {
        return offset == text.size() || (static_cast<unsigned char>(text[offset]) & 0xC0) != 0x80;
      };
      check(at(run.text_begin) && at(run.text_end), "run boundaries are on character boundaries");
    }
  }
  // Auto: the first strong is the Latin a: the same paragraph as ltr.
  expect1("multibyte auto", text, Dir::auto_first_strong, 0,
          {{0, 6, 0}, {6, 14, 1}, {14, 19, 0}, {19, 23, 1}, {23, 24, 0}});
  // Starting with an astral R: auto gives rtl, the Latin letters inside are 2.
  const std::string rtl = S(u8"\U00010800 \U0001D400\U00010801");
  expect1("astral first", rtl, Dir::auto_first_strong, 1, {{0, 5, 1}, {5, 9, 2}, {9, 13, 1}});
}

void testOptionsAndLimits() {
  const asset::ShapeLimits defaults = asset::defaultShapeLimits();
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  expectError(resolve("a", static_cast<Dir>(0)), icu::IcuError::invalid_option,
              "paragraph direction 0");
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  expectError(resolve("a", static_cast<Dir>(4)), icu::IcuError::invalid_option,
              "paragraph direction 4");
  asset::ShapeLimits few = defaults;
  few.max_text_bytes = 4;
  expectError(resolve("abcde", Dir::ltr, asset::Utf8Policy::error, few),
              asset::TextShapeError::text_too_long, "max_text_bytes");
  check(resolve("abcd", Dir::ltr, asset::Utf8Policy::error, few).has_value(),
        "a text at max_text_bytes is accepted");
  few = defaults;
  few.max_codepoints = 3;
  expectError(resolve("abcd", Dir::ltr, asset::Utf8Policy::error, few),
              asset::TextShapeError::limit_exceeded, "max_codepoints");
  // A failure leaves out empty.
  icu::BidiResult out;
  out.runs.push_back({0, 1, 0});
  out.paragraphs.push_back({});
  const icu::BidiOptions options(Dir::ltr, asset::Utf8Policy::error);
  check(!icu::resolveBidi("a\xFF", options, defaults, out).has_value() && out.runs.empty() &&
            out.paragraphs.empty(),
        "a failure leaves the output empty");
  check(std::string(icu::icu_error_category().name()) == "terreate.adapter.asset_icu",
        "the error category");
}

void testLevelRange() {
  // Alternating RLE and LRE opens the levels 1, 2, 3, ...: 62 pairs reach level 124 and one more
  // RLE reaches 125, the deepest explicit level (UAX #9 max_depth).
  const std::string rle = "\xE2\x80\xAB";
  const std::string lre = "\xE2\x80\xAA";
  std::string text;
  for (int i = 0; i < 62; ++i)
    text += rle + lre;
  text += rle;
  // A Hebrew letter (R) at the odd level 125 stays 125: valid for asset::ShapedRun.
  const auto deepest = resolve(text + S(u8"א"), Dir::ltr);
  if (check(deepest.has_value(), "the deepest explicit level resolves")) {
    check(!deepest->runs.empty() && deepest->runs.back().level == 125,
          "the last character is at level 125: " + describe(*deepest));
    check(asset::validate(deepest->runs, text.size() + 2).has_value(), "level 125 is a valid run");
  }
  // A Latin letter (L) at level 125 is level 126 by rule I2: more than asset::ShapedRun can carry,
  // so the call fails with limit_exceeded (and says why) instead of returning an invalid list.
  expectError(resolve(text + "a", Dir::ltr), asset::TextShapeError::limit_exceeded, "level 126");
  // The nesting limit of UAX #9: deeper embeddings are ignored (overflow), no failure.
  std::string over;
  for (int i = 0; i < 70; ++i)
    over += rle + lre;
  over += S(u8"א");
  check(resolve(over, Dir::ltr).has_value(), "an over-deep text resolves");
}

void testLongText() {
  // Long mixed text: the result is valid and the runs alternate.
  std::string text;
  for (int i = 0; i < 2000; ++i)
    text += S(u8"abc אבג ٣٤٥ ");
  const auto result = resolve(text, Dir::auto_first_strong);
  if (check(result.has_value(), "long text resolves")) {
    check(asset::validate(result->runs, text.size()).has_value(),
          "the runs of a long text are valid");
    check(result->paragraphs.size() == 1 && result->paragraphs[0].run_end == result->runs.size(),
          "one paragraph holds all runs");
    for (std::size_t i = 1; i < result->runs.size(); ++i)
      check(result->runs[i].level != result->runs[i - 1].level, "neighbouring runs differ");
  }
}

void testThreads() {
  // The function is stateless: concurrent calls on shared and own inputs give the same answers.
  const std::string text = S(u8"abc אבג 123\nxyz ١٢٣ שלום");
  const auto expected = resolve(text, Dir::auto_first_strong);
  if (!check(expected.has_value(), "the reference call succeeds"))
    return;
  std::vector<std::thread> threads;
  std::vector<int> bad(8, 0);
  threads.reserve(bad.size());
  for (std::size_t t = 0; t < bad.size(); ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < 200; ++i) {
        const auto again = resolve(text, Dir::auto_first_strong);
        if (!again || again->runs != expected->runs || again->paragraphs != expected->paragraphs)
          ++bad[t];
      }
    });
  }
  for (auto &thread : threads)
    thread.join();
  for (std::size_t t = 0; t < bad.size(); ++t)
    check(bad[t] == 0, "thread " + std::to_string(t) + " got the reference result");
}

void testVersions() {
  std::printf("%s: icu=%s unicode=%s\n", test_name, std::string(icu::backendVersion()).c_str(),
              std::string(icu::unicodeVersion()).c_str());
  check(!icu::backendVersion().empty() && !icu::unicodeVersion().empty(), "versions are known");
}

} // namespace

int main() {
  try {
    testVersions();
    testLtrOnly();
    testRtlOnly();
    testMixed();
    testExplicit();
    testParagraphs();
    testAutoWithoutStrong();
    testMarkAfterBracket();
    testEmpty();
    testInvalidUtf8();
    testMultibyteOffsets();
    testOptionsAndLimits();
    testLevelRange();
    testLongText();
    testThreads();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: exception %s\n", test_name, error.what());
    return 1;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d checks failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: bidi=PASS\n", test_name);
  return 0;
}
