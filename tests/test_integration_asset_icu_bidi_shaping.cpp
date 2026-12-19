// #560 part 1: the levels of the ICU Adapter used for shaping: resolveBidi gives level runs and
// asset::shapeBidiText shapes each piece in the direction of its level, so the runs of the
// ShapeResult are in LOGICAL order with the real `bidi_level` and pass `validate`. CPU-only: the
// fonts are the hand-built ones of tests/bidi_shaping_fixture.hpp. The visual reordering of the
// runs of a line is NOT done here (part 2 of #560); the test checks that it is not done.
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_shaper.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include "bidi_shaping_fixture.hpp"

namespace {
namespace asset = terreate::asset;
namespace icu = terreate::adapter::asset_icu;
namespace fx = bidi_shaping_fixture;

const char *test_name = "integration.asset_icu.bidi_shaping";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

std::string S(std::u8string_view text) { return {text.begin(), text.end()}; }

struct Env {
  asset::FontSet set = fx::makeSet();
  fx::Source source{};
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(source)};
  fx::LevelShaper shaper{asset::GlyphSourceView::bind(source)};
  asset::ShapeLimits limits = asset::defaultShapeLimits();

  struct Selector {
    terreate::Result<asset::FontId> operator()(char32_t codepoint, asset::FontId requested,
                                               const asset::FontSet &s) {
      return asset::selectFallbackByCoverage(codepoint, requested, s);
    }
  } selector{};

  // Resolves the levels with ICU and shapes with them.
  terreate::Result<asset::ShapeResult> run(const std::string &text,
                                           icu::ParagraphDirection direction,
                                           icu::BidiResult &levels,
                                           asset::Utf8Policy policy = asset::Utf8Policy::error) {
    const icu::BidiOptions options(direction, policy);
    if (auto done = icu::resolveBidi(text, options, limits, levels); !done)
      return std::unexpected(done.error());
    const asset::ShapeRequest request(text, asset::FontId{1}, asset::Direction::ltr,
                                      asset::kScriptZyyy, asset::LanguageTag{}, {}, policy,
                                      asset::MissingCoverage::notdef);
    return asset::shapeBidiText(request, levels.runs, set, asset::FallbackSelector::bind(selector),
                                asset::ShaperView::bind(shaper), fx::LevelShaper::capabilities(),
                                limits);
  }
};

std::vector<std::uint32_t> clusters(const asset::ShapeResult &result, const asset::ShapedRun &run) {
  std::vector<std::uint32_t> out;
  for (std::uint32_t i = run.glyph_begin; i < run.glyph_end; ++i)
    out.push_back(result.glyphs[i].cluster);
  return out;
}

using Dir = icu::ParagraphDirection;

void testMixedLine() {
  Env env;
  // "ab " + Hebrew + " cd": the first strong is L, so the paragraph is ltr; the Hebrew is level 1.
  const std::string text = "ab " + S(u8"אב") + " cd"; // 3 + 4 + 3 bytes
  icu::BidiResult levels;
  const auto shaped = env.run(text, Dir::auto_first_strong, levels);
  if (!check(shaped.has_value(),
             "mixed line shapes: " + (shaped ? std::string() : shaped.error().detail())))
    return;
  // Levels: "ab " 0, Hebrew 1, the space after it takes the paragraph direction (N2) 0.
  check(shaped->runs.size() == 3, "three runs");
  if (shaped->runs.size() != 3)
    return;
  const auto &r = shaped->runs;
  check(r[0].bidi_level == 0 && r[0].direction == asset::Direction::ltr && r[0].text_end == 3,
        "ab: level 0, ltr");
  check(r[1].bidi_level == 1 && r[1].direction == asset::Direction::rtl && r[1].text_begin == 3 &&
            r[1].text_end == 7,
        "the Hebrew: level 1, rtl");
  check(r[2].bidi_level == 0 && r[2].direction == asset::Direction::ltr && r[2].text_begin == 7,
        "cd: level 0, ltr");
  check(clusters(*shaped, r[1]) == std::vector<std::uint32_t>{5, 3},
        "the rtl run's glyphs are in visual order");
  check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(),
        "validate(ShapeResult) passes");
  // Logical order: the runs are not reordered (part 2), they follow the text.
  check(r[0].text_end == r[1].text_begin && r[1].text_end == r[2].text_begin,
        "the runs are in logical order");
}

void testNumbersInRtl() {
  Env env;
  // An rtl paragraph with Latin letters and Western digits inside: they are level 2.
  const std::string text = S(u8"שלום") + " abc 123 " + S(u8"עולם");
  icu::BidiResult levels;
  const auto shaped = env.run(text, Dir::auto_first_strong, levels);
  if (!check(shaped.has_value(),
             "numbers in rtl shape: " + (shaped ? std::string() : shaped.error().detail())))
    return;
  check(levels.paragraphs.size() == 1 && levels.paragraphs[0].base_level == 1, "rtl paragraph");
  std::vector<int> got;
  for (const auto &run : shaped->runs)
    got.push_back(run.bidi_level);
  // The two spaces around "abc 123" belong to the L run (W7 turns the digits into L): levels 1,
  // 2, 1.
  check(got == std::vector<int>{1, 2, 1}, "levels 1, 2, 1");
  if (shaped->runs.size() == 3) {
    check(shaped->runs[1].direction == asset::Direction::ltr, "level 2 is shaped ltr");
    check(clusters(*shaped, shaped->runs[1]).size() == 7, "the 7 characters of ' abc 123' ...");
  }
  check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(),
        "validate passes with level 2");
}

void testParagraphs() {
  Env env;
  const std::string text = "ab\n" + S(u8"אב") + "\ncd";
  icu::BidiResult levels;
  const auto shaped = env.run(text, Dir::auto_first_strong, levels);
  if (!check(shaped.has_value(),
             "paragraphs shape: " + (shaped ? std::string() : shaped.error().detail())))
    return;
  check(levels.paragraphs.size() == 3, "three paragraphs");
  std::vector<int> got;
  for (const auto &run : shaped->runs)
    got.push_back(run.bidi_level);
  check(got == std::vector<int>{0, 1, 0}, "levels 0, 1, 0 (the separators have the paragraph's)");
  check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(), "validates");
}

void testSimpleShaper() {
  Env env;
  // The reference shaper handles every even level: a Latin text in an rtl paragraph is level 2.
  const std::string text = "ab cd";
  icu::BidiResult levels;
  const icu::BidiOptions options(Dir::rtl, asset::Utf8Policy::error);
  check(icu::resolveBidi(text, options, env.limits, levels).has_value(), "levels resolve");
  const asset::ShapeRequest request(text, asset::FontId{1}, asset::Direction::ltr,
                                    asset::kScriptZyyy, asset::LanguageTag{}, {},
                                    asset::Utf8Policy::error, asset::MissingCoverage::notdef);
  asset::SimpleShaper &simple = env.simple;
  const auto shaped = asset::shapeBidiText(
      request, levels.runs, env.set, asset::FallbackSelector::bind(env.selector),
      asset::ShaperView::bind(simple), asset::SimpleShaper::capabilities(), env.limits);
  if (check(shaped.has_value(),
            "SimpleShaper shapes level 2: " + (shaped ? std::string() : shaped.error().detail()))) {
    check(shaped->runs.size() == 1 && shaped->runs[0].bidi_level == 2 &&
              shaped->runs[0].direction == asset::Direction::ltr,
          "one run, level 2, ltr");
    check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(), "validates");
  }
  // With Hebrew in the text the reference shaper refuses (an odd level), before shaping.
  const std::string hebrew = "ab " + S(u8"אב");
  check(icu::resolveBidi(hebrew, options, env.limits, levels).has_value(), "levels resolve");
  const asset::ShapeRequest hebrew_request(
      hebrew, asset::FontId{1}, asset::Direction::ltr, asset::kScriptZyyy, asset::LanguageTag{}, {},
      asset::Utf8Policy::error, asset::MissingCoverage::notdef);
  const auto refused = asset::shapeBidiText(
      hebrew_request, levels.runs, env.set, asset::FallbackSelector::bind(env.selector),
      asset::ShaperView::bind(simple), asset::SimpleShaper::capabilities(), env.limits);
  check(!refused.has_value() &&
            refused.error().code() == make_error_code(asset::TextShapeError::unsupported_direction),
        "SimpleShaper refuses an rtl piece with unsupported_direction");
}

void testInvalidUtf8() {
  Env env;
  // One stray byte between Hebrew letters and a Latin letter, replaced by U+FFFD; the byte
  // offsets of the runs index the original text.
  const std::string text = S(u8"אב") + "\xFF" + "c";
  icu::BidiResult levels;
  const auto shaped =
      env.run(text, Dir::auto_first_strong, levels, asset::Utf8Policy::replace_fffd);
  if (!check(shaped.has_value(),
             "replace_fffd shapes: " + (shaped ? std::string() : shaped.error().detail())))
    return;
  check(shaped->runs.size() == 2 && shaped->runs[0].text_end == 5 &&
            shaped->runs[0].bidi_level == 1 && shaped->runs[1].text_begin == 5 &&
            shaped->runs[1].bidi_level == 2,
        "runs: Hebrew and the replacement at level 1 (bytes 0..5), c at level 2");
  icu::BidiResult none;
  check(!env.run(text, Dir::auto_first_strong, none, asset::Utf8Policy::error).has_value(),
        "policy error fails");
}

// A deterministic generator of mixed texts: every text of every paragraph direction must resolve
// and shape, the runs must carry the levels of the runs the Adapter returned, and validate passes.
void testRandomTexts() {
  const std::vector<std::string> alphabet = {"a",
                                             "b",
                                             " ",
                                             "1",
                                             "2",
                                             ",",
                                             ".",
                                             "-",
                                             "\n",
                                             S(u8"א"),
                                             S(u8"ב"),
                                             S(u8"ج"),
                                             S(u8"د"),
                                             S(u8"١"),
                                             S(u8"٢"),
                                             "\xE2\x80\xAA",
                                             "\xE2\x80\xAB",
                                             "\xE2\x80\xAC",
                                             "\xE2\x80\xAD",
                                             "\xE2\x80\xAE",
                                             "\xE2\x81\xA6",
                                             "\xE2\x81\xA7",
                                             "\xE2\x81\xA8",
                                             "\xE2\x81\xA9",
                                             "\xE2\x80\x8E",
                                             "\xE2\x80\x8F"};
  std::uint32_t state = 12345;
  const auto next = [&state] {
    state = state * 1664525U + 1013904223U;
    return state >> 8;
  };
  std::size_t shaped_count = 0;
  for (int round = 0; round < 400; ++round) {
    std::string text;
    const std::size_t length = 1 + next() % 24;
    for (std::size_t i = 0; i < length; ++i)
      text += alphabet[next() % alphabet.size()];
    for (const Dir direction : {Dir::ltr, Dir::rtl, Dir::auto_first_strong}) {
      Env env;
      icu::BidiResult levels;
      const auto shaped = env.run(text, direction, levels);
      if (!check(shaped.has_value(), "random text " + std::to_string(round) + " shapes: " +
                                         (shaped ? std::string() : shaped.error().detail())))
        continue;
      ++shaped_count;
      check(shaped->runs.size() >= levels.runs.size(), "at least one run per level run");
      check(asset::validate(*shaped, text.size(), env.set, env.limits).has_value(),
            "random text " + std::to_string(round) + " validates");
      // Every shaped run lies inside one level run and carries its level.
      std::size_t level_run = 0;
      for (const auto &run : shaped->runs) {
        while (level_run < levels.runs.size() && levels.runs[level_run].text_end <= run.text_begin)
          ++level_run;
        check(level_run < levels.runs.size() && run.text_end <= levels.runs[level_run].text_end &&
                  run.bidi_level == levels.runs[level_run].level,
              "a run carries the level of its level run");
      }
    }
  }
  check(shaped_count == 1200, "all 1200 combinations were shaped");
}

} // namespace

int main() {
  try {
    testMixedLine();
    testNumbersInRtl();
    testParagraphs();
    testSimpleShaper();
    testInvalidUtf8();
    testRandomTexts();
  } catch (const std::exception &error) {
    std::fprintf(stderr, "%s: assertion=FAIL: exception %s\n", test_name, error.what());
    return 1;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d checks failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: bidi_shaping=PASS\n", test_name);
  return 0;
}
