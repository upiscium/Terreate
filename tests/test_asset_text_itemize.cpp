// #301 (part 2): font itemization. This test links Terreate::Asset alone; it needs no Vulkan, no
// Graphics, no Platform and no font file: every FontSet is built by hand from coverage ranges and
// every number asserted below was computed by hand from the rule documented in text_itemize.hpp
// and docs/architecture/asset.md "Text shaping contract (#301)".
#include <terreate/asset/text_itemize.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.text_itemize";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename E> bool hasCode(const terreate::Result<T> &result, E error) {
  return !result && result.error().code() == make_error_code(error);
}

// ---------------------------------------------------------------------------------------------
// Fixtures

constexpr std::uint32_t kFontA = 1; // ASCII 0x20..0x7E and Latin-1 0xA0..0xFF
constexpr std::uint32_t kFontB = 2; // kana 0x3040..0x30FF and x, y, z (0x78..0x7A)
constexpr std::uint32_t kFontC = 3; // emoji 0x1F600..0x1F64F

FontFace makeFace(std::uint32_t id, std::vector<CodepointRange> ranges) {
  FontFace face;
  face.id = FontId{id};
  face.units = FontUnits{1000};
  face.metrics.ascender = 800;
  face.metrics.descender = -200;
  face.glyph_count = 16;
  face.coverage.ranges = std::move(ranges);
  return face;
}

FontSet makeSet() {
  FontSet set;
  set.faces.push_back(makeFace(kFontA, {{0x20, 0x7E}, {0xA0, 0xFF}}));
  set.faces.push_back(makeFace(kFontB, {{0x78, 0x7A}, {0x3040, 0x30FF}}));
  set.faces.push_back(makeFace(kFontC, {{0x1F600, 0x1F64F}}));
  set.fallback_chain = {FontId{kFontB}, FontId{kFontC}};
  return set;
}

// The reference policy, recording every code point it was asked about.
struct RecordingSelector {
  std::vector<char32_t> asked{};
  terreate::Result<FontId> operator()(char32_t codepoint, FontId requested, const FontSet &set) {
    asked.push_back(codepoint);
    return selectFallbackByCoverage(codepoint, requested, set);
  }
};

// A policy that always gives the same answer.
struct FixedSelector {
  FontId answer{};
  std::size_t calls = 0;
  terreate::Result<FontId> operator()(char32_t, FontId, const FontSet &) {
    ++calls;
    return answer;
  }
};

// A policy that fails with a given error.
struct FailingSelector {
  FontError error = FontError::invalid_font_id;
  terreate::Result<FontId> operator()(char32_t, FontId, const FontSet &) const {
    return std::unexpected(terreate::Error{make_error_code(error), "FailingSelector", "no"});
  }
};

std::vector<DecodedCodepoint> decode(std::string_view text, Utf8Policy policy = Utf8Policy::error) {
  std::vector<DecodedCodepoint> out;
  const auto result = decodeUtf8(text, policy, out, defaultShapeLimits());
  check(static_cast<bool>(result), "the fixture text decodes");
  return out;
}

terreate::Result<std::vector<TextRun>> itemize(const std::vector<DecodedCodepoint> &points,
                                               FallbackSelector selector,
                                               MissingCoverage missing = MissingCoverage::notdef) {
  static const FontSet set = makeSet();
  return itemizeFonts(points, set, FontId{kFontA}, selector, missing, defaultShapeLimits());
}

// A TextRun without the argument-order trap of five integers.
struct Expected {
  std::uint32_t font;
  std::uint32_t text_begin;
  std::uint32_t text_end;
  std::uint32_t cp_begin;
  std::uint32_t cp_end;
};

bool same(const std::vector<TextRun> &runs, const std::vector<Expected> &expected) {
  if (runs.size() != expected.size())
    return false;
  for (std::size_t i = 0; i < runs.size(); ++i) {
    const TextRun &run = runs[i];
    const Expected &want = expected[i];
    if (run.font.value != want.font || run.text_begin != want.text_begin ||
        run.text_end != want.text_end || run.cp_begin != want.cp_begin || run.cp_end != want.cp_end)
      return false;
  }
  return true;
}

std::string describe(const std::vector<TextRun> &runs) {
  std::string text;
  for (const TextRun &run : runs)
    text += "[font " + std::to_string(run.font.value) + " bytes " + std::to_string(run.text_begin) +
            ".." + std::to_string(run.text_end) + " cps " + std::to_string(run.cp_begin) + ".." +
            std::to_string(run.cp_end) + "] ";
  return text;
}

// Runs the reference policy and compares the runs.
bool itemizes(std::string_view text, const std::vector<Expected> &expected,
              const std::string &what) {
  RecordingSelector selector;
  const auto runs = itemize(decode(text), FallbackSelector::bind(selector));
  if (!check(static_cast<bool>(runs), what + ": succeeds"))
    return false;
  return check(same(*runs, expected), what + ": runs are " + describe(*runs));
}

// ---------------------------------------------------------------------------------------------
// Cases

void singleFont() {
  RecordingSelector selector;
  const auto points = decode("Hello, world");
  const auto runs = itemize(points, FallbackSelector::bind(selector));
  check(runs && same(*runs, {{kFontA, 0, 12, 0, 12}}),
        "a covered text is one run of the requested font");
  check(selector.asked.empty(), "the selector is never asked while the requested font covers");
}

void middleRun() {
  // "ab" (A), two kana of 3 bytes (B), "cd" (A).
  RecordingSelector selector;
  const auto runs = itemize(decode("ab\xE3\x81\x82\xE3\x81\x84"
                                   "cd"),
                            FallbackSelector::bind(selector));
  check(runs && same(*runs, {{kFontA, 0, 2, 0, 2}, {kFontB, 2, 8, 2, 4}, {kFontA, 8, 10, 4, 6}}),
        "a kana run in the middle: " + (runs ? describe(*runs) : std::string("error")));
  check(selector.asked == std::vector<char32_t>({0x3042, 0x63}),
        "the selector is asked at each switch point only (the first kana and then 'c')");
}

void threeWay() {
  // a, kana, emoji (4 bytes), b: three faces.
  itemizes("a\xE3\x81\x82\xF0\x9F\x98\x80"
           "b",
           {{kFontA, 0, 1, 0, 1}, {kFontB, 1, 4, 1, 2}, {kFontC, 4, 8, 2, 3}, {kFontA, 8, 9, 3, 4}},
           "three-way switch");
}

void stickiness() {
  // B covers 'x' too: the run of B continues over it without asking the selector, although the
  // requested face covers it as well; 'a' is not covered by B.
  RecordingSelector selector;
  const auto runs = itemize(decode("\xE3\x81\x82xa"), FallbackSelector::bind(selector));
  check(runs && same(*runs, {{kFontB, 0, 4, 0, 2}, {kFontA, 4, 5, 2, 3}}),
        "the current face continues while it covers: " + (runs ? describe(*runs) : "error"));
  check(selector.asked == std::vector<char32_t>({0x3042, 0x61}),
        "the selector is not asked for a code point the current face covers");
}

void inheritance() {
  // A base and a combining acute accent U+0301 (not covered by A) stay together.
  itemizes("e\xCC\x81", {{kFontA, 0, 3, 0, 2}}, "combining mark after a covered base");
  // After a kana (B) the mark inherits B without a selector call.
  RecordingSelector selector;
  const auto marks = itemize(decode("\xE3\x81\x82\xCC\x81"), FallbackSelector::bind(selector));
  check(marks && same(*marks, {{kFontB, 0, 5, 0, 2}}),
        "a mark after a fallback base inherits that face");
  check(selector.asked == std::vector<char32_t>({0x3042}), "the mark is not sent to the selector");
  // An emoji ZWJ sequence: emoji, ZWJ, emoji, VS16: all in C, one run.
  RecordingSelector emoji;
  const auto joined = itemize(decode("\xF0\x9F\x98\x80\xE2\x80\x8D\xF0\x9F\x98\x81\xEF\xB8\x8F"),
                              FallbackSelector::bind(emoji));
  check(joined && same(*joined, {{kFontC, 0, 14, 0, 4}}),
        "an emoji sequence with ZWJ and VS16 is one run");
  check(emoji.asked == std::vector<char32_t>({0x1F600}),
        "only the first emoji reaches the selector");
  // Variation selector 17 (4 bytes) after a kana.
  itemizes("\xE3\x81\x82\xF3\xA0\x84\x80", {{kFontB, 0, 7, 0, 2}},
           "variation selector 17 inherits");
  // At the start of the text the requested face is the previous face.
  RecordingSelector start;
  const auto first = itemize(decode("\xCC\x81"
                                    "a"),
                             FallbackSelector::bind(start));
  check(first && same(*first, {{kFontA, 0, 3, 0, 2}}),
        "a mark at the text start takes the requested face");
  check(start.asked.empty(), "a mark at the text start is not sent to the selector");
  // ZWJ first, then a kana: the ZWJ is in A, the kana starts the B run.
  itemizes("\xE2\x80\x8D\xE3\x81\x82", {{kFontA, 0, 3, 0, 1}, {kFontB, 3, 6, 1, 2}},
           "a ZWJ at the start belongs to the requested face");
  // MissingCoverage::error does not apply to an inheriting code point (U+0301 is in no face).
  RecordingSelector strict;
  const auto marks_error =
      itemize(decode("e\xCC\x81"), FallbackSelector::bind(strict), MissingCoverage::error);
  check(marks_error && same(*marks_error, {{kFontA, 0, 3, 0, 2}}),
        "an uncovered inheriting code point is not an error");
}

void tableRanges() {
  struct Range {
    char32_t first;
    char32_t last;
  };
  constexpr std::array<Range, 12> inherited{{{0x0300, 0x036F},
                                             {0x1AB0, 0x1AFF},
                                             {0x1DC0, 0x1DFF},
                                             {0x200B, 0x200F},
                                             {0x202A, 0x202E},
                                             {0x2060, 0x206F},
                                             {0x20D0, 0x20FF},
                                             {0xFE00, 0xFE0F},
                                             {0xFE20, 0xFE2F},
                                             {0xFEFF, 0xFEFF},
                                             {0xE0020, 0xE007F},
                                             {0xE0100, 0xE01EF}}};
  for (const Range &range : inherited) {
    const std::string name = "U+" + std::to_string(static_cast<std::uint32_t>(range.first));
    check(isFontInheritingCodepoint(range.first), name + " first is inherited");
    check(isFontInheritingCodepoint(range.last), name + " last is inherited");
    check(!isFontInheritingCodepoint(range.first - 1), name + " before the range is not");
    check(!isFontInheritingCodepoint(range.last + 1), name + " after the range is not");
  }
  check(!isFontInheritingCodepoint(0x41) && !isFontInheritingCodepoint(0x3042) &&
            !isFontInheritingCodepoint(0x1F3FB) && !isFontInheritingCodepoint(0x0E31) &&
            !isFontInheritingCodepoint(0x10FFFF),
        "letters, kana, emoji modifiers, Thai marks and the last code point are not inherited");
}

void missingCoverage() {
  // U+4E2D (E4 B8 AD) is covered by no face.
  RecordingSelector requested;
  const auto first = itemize(decode("a\xE4\xB8\xAD"
                                    "b"),
                             FallbackSelector::bind(requested));
  check(first && same(*first, {{kFontA, 0, 5, 0, 3}}),
        "notdef: the uncovered code point stays in the requested face's run");
  RecordingSelector fallback;
  const auto second = itemize(decode("\xE3\x81\x82\xE4\xB8\xAD"), FallbackSelector::bind(fallback));
  check(second && same(*second, {{kFontB, 0, 3, 0, 1}, {kFontA, 3, 6, 1, 2}}),
        "notdef inside a fallback run: the requested face takes the code point");
  RecordingSelector strict;
  const auto error =
      itemize(decode("a\xE4\xB8\xAD"), FallbackSelector::bind(strict), MissingCoverage::error);
  check(hasCode(error, FontError::no_font_covers_codepoint),
        "error policy: no_font_covers_codepoint");
  check(!hasCode(error, TextShapeError::unknown_font), "the error is the font error, unchanged");
  const auto bad_policy = itemize(decode("a"), FallbackSelector::bind(strict),
                                  std::bit_cast<MissingCoverage>(std::uint8_t{0}));
  check(hasCode(bad_policy, TextShapeError::invalid_policy),
        "a zero MissingCoverage is invalid_policy");
}

void selectorFailures() {
  const auto points = decode("a\xE3\x81\x82");
  FixedSelector unknown{FontId{99}};
  const auto missing = itemize(points, FallbackSelector::bind(unknown));
  check(hasCode(missing, TextShapeError::unknown_font),
        "a selector answer outside the set is unknown_font");
  FixedSelector zero{FontId{0}};
  check(hasCode(itemize(points, FallbackSelector::bind(zero)), TextShapeError::unknown_font),
        "a selector answer of 0 is unknown_font");
  FailingSelector failing;
  check(hasCode(itemize(points, FallbackSelector::bind(failing)), FontError::invalid_font_id),
        "another selector error is returned unchanged (also with the notdef policy)");
  check(hasCode(itemize(decode("a"), FallbackSelector{}), FontError::selector_not_bound),
        "an unbound selector fails at once, even when it would not be consulted");
}

void merging() {
  // The selector answers B for both uncovered code points: one run, and a second answer equal to
  // the current face extends it.
  FixedSelector always_b{FontId{kFontB}};
  const auto kana = itemize(decode("\xE3\x81\x82\xE3\x81\x84"), FallbackSelector::bind(always_b));
  check(kana && same(*kana, {{kFontB, 0, 6, 0, 2}}),
        "adjacent code points of one face are one run");
  check(always_b.calls == 1,
        "the selector is asked once: the second kana is covered by the current face");
  FixedSelector again{FontId{kFontB}};
  const auto latin = itemize(decode("\xE3\x81\x82"
                                    "a"),
                             FallbackSelector::bind(again));
  check(latin && same(*latin, {{kFontB, 0, 4, 0, 2}}),
        "a selector answer equal to the current face extends the run");
}

void offsets() {
  // é (2 bytes, A), kana (3, B), emoji (4, C), é (2, A).
  itemizes(
      "\xC3\xA9\xE3\x81\x82\xF0\x9F\x98\x80\xC3\xA9",
      {{kFontA, 0, 2, 0, 1}, {kFontB, 2, 5, 1, 2}, {kFontC, 5, 9, 2, 3}, {kFontA, 9, 11, 3, 4}},
      "byte offsets of multibyte text");
}

void replacedBytes() {
  // 61 FF E3 81 82: 'a', one U+FFFD for the stray FF (covered by no face, notdef), kana.
  RecordingSelector selector;
  const auto points = decode(std::string_view("a\xFF\xE3\x81\x82", 5), Utf8Policy::replace_fffd);
  const auto runs = itemize(points, FallbackSelector::bind(selector));
  check(runs && same(*runs, {{kFontA, 0, 2, 0, 2}, {kFontB, 2, 5, 2, 3}}),
        "offsets index the original bytes after a replacement: " +
            (runs ? describe(*runs) : "error"));
  // 'a', E2 82 (a truncated euro sign, one U+FFFD of 2 bytes), 'b'.
  const auto truncated = decode(std::string_view("a\xE2\x82"
                                                 "b",
                                                 4),
                                Utf8Policy::replace_fffd);
  RecordingSelector other;
  const auto merged = itemize(truncated, FallbackSelector::bind(other));
  check(merged && same(*merged, {{kFontA, 0, 4, 0, 3}}),
        "a two-byte replacement keeps the byte ranges");
}

void emptyAndRequested() {
  RecordingSelector selector;
  const auto empty = itemize({}, FallbackSelector::bind(selector));
  check(empty && empty->empty(), "an empty text is zero runs, not an error");
  const FontSet set = makeSet();
  const auto points = decode("a");
  check(hasCode(itemizeFonts(points, set, FontId{99}, FallbackSelector::bind(selector),
                             MissingCoverage::notdef, defaultShapeLimits()),
                TextShapeError::unknown_font),
        "an unknown requested face is unknown_font");
  check(hasCode(itemizeFonts(points, set, FontId{}, FallbackSelector::bind(selector),
                             MissingCoverage::notdef, defaultShapeLimits()),
                TextShapeError::unknown_font),
        "the requested face 0 is unknown_font");
}

void runLimit() {
  const FontSet set = makeSet();
  const auto points = decode("\xE3\x81\x82"
                             "a\xE3\x81\x82"
                             "a\xE3\x81\x82"
                             "a");
  RecordingSelector selector;
  ShapeLimits limits = defaultShapeLimits();
  limits.max_runs = 6;
  const auto fits = itemizeFonts(points, set, FontId{kFontA}, FallbackSelector::bind(selector),
                                 MissingCoverage::notdef, limits);
  check(fits && fits->size() == 6, "six alternating runs fit a limit of six");
  limits.max_runs = 5;
  const auto over = itemizeFonts(points, set, FontId{kFontA}, FallbackSelector::bind(selector),
                                 MissingCoverage::notdef, limits);
  check(hasCode(over, TextShapeError::limit_exceeded), "the sixth run is limit_exceeded");
  limits.max_runs = 0;
  check(hasCode(itemizeFonts(points, set, FontId{kFontA}, FallbackSelector::bind(selector),
                             MissingCoverage::notdef, limits),
                TextShapeError::limit_exceeded),
        "a limit of zero permits no run");
}

// A fixed-seed generator for the property test.
struct Lcg {
  std::uint64_t state = 0x2545F4914F6CDD1DULL;
  std::uint32_t next(std::uint32_t bound) {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>((state >> 33U) % bound);
  }
};

void properties() {
  const FontSet set = makeSet();
  // ASCII, Latin-1, kana, emoji, a combining mark, ZWJ, a CJK code point nobody covers, x.
  const std::array<std::string_view, 9> pieces{"a",
                                               "Q",
                                               "\xC3\xA9",
                                               "\xE3\x81\x82",
                                               "\xF0\x9F\x98\x80",
                                               "\xCC\x81",
                                               "\xE2\x80\x8D",
                                               "\xE4\xB8\xAD",
                                               "x"};
  Lcg random;
  for (int round = 0; round < 300; ++round) {
    std::string text;
    const std::uint32_t length = random.next(24);
    for (std::uint32_t i = 0; i < length; ++i)
      text += pieces[random.next(static_cast<std::uint32_t>(pieces.size()))];
    const auto points = decode(text);
    RecordingSelector selector;
    const auto runs = itemizeFonts(points, set, FontId{kFontA}, FallbackSelector::bind(selector),
                                   MissingCoverage::notdef, defaultShapeLimits());
    if (!check(static_cast<bool>(runs), "a random text itemizes"))
      continue;
    check(selector.asked.size() <= points.size(), "at most one selector call per code point");
    check(runs->empty() == text.empty(), "no runs exactly for an empty text");
    std::uint32_t next_byte = 0;
    std::uint32_t next_cp = 0;
    for (std::size_t i = 0; i < runs->size(); ++i) {
      const TextRun &run = (*runs)[i];
      check(run.text_begin == next_byte && run.cp_begin == next_cp, "runs are contiguous");
      check(run.text_end > run.text_begin && run.cp_end > run.cp_begin, "runs are not empty");
      check(run.cp_end <= points.size() && run.text_begin == points[run.cp_begin].byte_offset,
            "a run starts at a code point's byte offset");
      check(i == 0 || (*runs)[i - 1].font != run.font, "neighbouring runs differ in font");
      check(set.find(run.font) != nullptr, "every run's font is in the set");
      next_byte = run.text_end;
      next_cp = run.cp_end;
    }
    check(next_byte == text.size() && next_cp == points.size(), "the runs cover the whole text");
  }
}

} // namespace

static int run() {
  singleFont();
  middleRun();
  threeWay();
  stickiness();
  inheritance();
  tableRanges();
  missingCoverage();
  selectorFailures();
  merging();
  offsets();
  replacedBytes();
  emptyAndRequested();
  runLimit();
  properties();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: text-itemize=PASS\n", test_name);
  return EXIT_SUCCESS;
}

int main() {
  try {
    return run();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: exception: %s\n", test_name, error.what());
  } catch (...) {
    std::fprintf(stderr, "%s: assertion=FAIL: unknown exception\n", test_name);
  }
  return EXIT_FAILURE;
}
