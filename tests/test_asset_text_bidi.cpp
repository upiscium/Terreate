// #560 part 1: the Asset side of the bidi stage, text_bidi.hpp: the level run list, its validation,
// the pieces itemizeBidiRuns makes and shapeBidiText. This test links Terreate::Asset alone: it
// needs no ICU (the levels are written by hand), no Vulkan and no font file. The numbers were
// worked out from the rules documented in text_bidi.hpp and docs/architecture/asset.md ("Bidi
// levels").
#include <terreate/asset/text_bidi.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

#include "bidi_shaping_fixture.hpp"

namespace {
using namespace terreate::asset;
namespace fx = bidi_shaping_fixture;

const char *test_name = "asset.text_bidi";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename E>
bool failsWith(const terreate::Result<T> &result, E code, const std::string &what) {
  if (!check(!result.has_value(), what + ": unexpectedly succeeded"))
    return false;
  return check(result.error().code() == make_error_code(code),
               what + ": got " + result.error().code().message() + " (" + result.error().detail() +
                   ")");
}

std::string S(std::u8string_view text) { return {text.begin(), text.end()}; }

using Levels = std::vector<BidiLevelRun>;

struct Env {
  FontSet set = fx::makeSet();
  fx::Source source{};
  SimpleShaper simple{GlyphSourceView::bind(source)};
  fx::LevelShaper level_shaper{GlyphSourceView::bind(source)};
  ShapeLimits limits = defaultShapeLimits();

  struct Selector {
    terreate::Result<FontId> operator()(char32_t codepoint, FontId requested, const FontSet &s) {
      return selectFallbackByCoverage(codepoint, requested, s);
    }
  } selector{};

  [[nodiscard]] auto request(std::string_view text) const {
    return ShapeRequest(text, FontId{1}, Direction::ltr, kScriptZyyy, LanguageTag{}, {},
                        Utf8Policy::error, MissingCoverage::notdef);
  }
  terreate::Result<ShapeResult> shape(std::string_view text, const Levels &levels) {
    return shapeBidiText(request(text), levels, set, FallbackSelector::bind(selector),
                         ShaperView::bind(level_shaper), fx::LevelShaper::capabilities(), limits);
  }
  terreate::Result<std::vector<BidiTextRun>> pieces(std::string_view text, const Levels &levels,
                                                    Utf8Policy policy = Utf8Policy::error) {
    std::vector<DecodedCodepoint> cps;
    if (auto done = decodeUtf8(text, policy, cps, limits); !done)
      return std::unexpected(done.error());
    return itemizeBidiRuns(cps, levels, set, FontId{1}, FallbackSelector::bind(selector),
                           MissingCoverage::notdef, limits);
  }
};

void testDirectionAndValidate() {
  check(directionOfLevel(0) == Direction::ltr && directionOfLevel(1) == Direction::rtl &&
            directionOfLevel(2) == Direction::ltr && directionOfLevel(125) == Direction::rtl,
        "the direction of a level is its parity");
  check(validate(Levels{}, 0).has_value(), "no runs for an empty text is valid");
  failsWith(validate(Levels{}, 3), TextShapeError::invalid_run, "no runs for a text");
  check(validate(Levels{{0, 3, 0}}, 3).has_value(), "one run");
  check(validate(Levels{{0, 1, 0}, {1, 3, 1}, {3, 4, 125}}, 4).has_value(), "three runs, 125");
  failsWith(validate(Levels{{1, 3, 0}}, 3), TextShapeError::invalid_run, "does not start at 0");
  failsWith(validate(Levels{{0, 1, 0}, {2, 3, 0}}, 3), TextShapeError::invalid_run, "a gap");
  failsWith(validate(Levels{{0, 2, 0}, {1, 3, 0}}, 3), TextShapeError::invalid_run, "an overlap");
  failsWith(validate(Levels{{0, 0, 0}, {0, 3, 0}}, 3), TextShapeError::invalid_run, "an empty run");
  failsWith(validate(Levels{{0, 2, 0}}, 3), TextShapeError::invalid_run, "ends early");
  failsWith(validate(Levels{{0, 4, 0}}, 3), TextShapeError::invalid_run, "ends late");
  failsWith(validate(Levels{{0, 3, 126}}, 3), TextShapeError::invalid_run, "level 126");
  failsWith(validate(Levels{{0, 3, 255}}, 3), TextShapeError::invalid_run, "level 255");
}

void testItemize() {
  Env env;
  // "ab " Latin (font 1), "אב" Hebrew (font 1), " c" : one font; the levels cut it.
  const std::string text = "ab " + S(u8"אב") + " c"; // 3 + 4 + 2 = 9 bytes
  auto pieces = env.pieces(text, {{0, 3, 0}, {3, 7, 1}, {7, 9, 0}});
  if (check(pieces.has_value(), "itemize resolves")) {
    check(pieces->size() == 3, "three pieces, one per level run");
    const auto &p = *pieces;
    check(p[0].run == TextRun{FontId{1}, 0, 3, 0, 3} && p[0].level == 0 &&
              p[0].direction == Direction::ltr,
          "piece 0");
    check(p[1].run == TextRun{FontId{1}, 3, 7, 3, 5} && p[1].level == 1 &&
              p[1].direction == Direction::rtl,
          "piece 1 (code points 3..5, bytes 3..7)");
    check(p[2].run == TextRun{FontId{1}, 7, 9, 5, 7} && p[2].level == 0, "piece 2");
  }
  // The same text in one level run is one piece (the font run).
  pieces = env.pieces(text, {{0, 9, 2}});
  check(pieces && pieces->size() == 1 && (*pieces)[0].level == 2 &&
            (*pieces)[0].direction == Direction::ltr,
        "one level run: one piece, level 2, ltr");
  // The font changes inside one level run, and a level changes inside one font run: 4 pieces. The
  // Arabic-Indic digits (U+0661, 2 bytes each) are in font 2, the fallback.
  const std::string mixed = "a" + S(u8"١٢") + "b"; // 1 + 4 + 1
  pieces = env.pieces(mixed, {{0, 1, 0}, {1, 3, 2}, {3, 6, 1}});
  if (check(pieces.has_value(), "font and level boundaries")) {
    check(pieces->size() == 4, "a, the first digit, the second digit and b: 4 pieces");
    if (pieces->size() == 4) {
      const auto &p = *pieces;
      check(p[0].run.font == FontId{1} && p[0].level == 0, "a: font 1, level 0");
      check(p[1].run.font == FontId{2} && p[1].level == 2 && p[1].run.text_end == 3,
            "first digit: font 2, level 2, bytes 1..3");
      check(p[2].run.font == FontId{2} && p[2].level == 1 && p[2].run.text_begin == 3 &&
                p[2].run.text_end == 5,
            "second digit: font 2, level 1: the same font run, cut by the level");
      check(p[3].run.font == FontId{1} && p[3].level == 1 && p[3].direction == Direction::rtl,
            "b: font 1, level 1");
    }
  }
  // Two neighbouring level runs of the same level stay two pieces (two paragraphs).
  pieces = env.pieces("ab\ncd", {{0, 3, 0}, {3, 5, 0}});
  check(pieces && pieces->size() == 2, "same-level neighbours are not merged");
  // A boundary inside a multibyte character is invalid_run.
  failsWith(env.pieces(text, {{0, 4, 0}, {4, 9, 1}}), TextShapeError::invalid_run,
            "a boundary inside a character");
  // A boundary inside a replaced ill-formed subsequence (E2 82 is one U+FFFD of two bytes).
  const std::string bad = std::string("a") + "\xE2\x82" + "b";
  failsWith(env.pieces(bad, {{0, 2, 0}, {2, 4, 0}}, Utf8Policy::replace_fffd),
            TextShapeError::invalid_run, "a boundary inside a replaced subsequence");
  check(env.pieces(bad, {{0, 1, 0}, {1, 3, 1}, {3, 4, 0}}, Utf8Policy::replace_fffd).has_value(),
        "a boundary around a replaced subsequence is fine");
  // Level runs that do not fit the text.
  failsWith(env.pieces(text, {{0, 3, 0}}), TextShapeError::invalid_run, "runs end early");
  failsWith(env.pieces(text, {{0, 9, 126}}), TextShapeError::invalid_run, "level 126");
  // The limit on the pieces.
  env.limits.max_runs = 2;
  failsWith(env.pieces(text, {{0, 3, 0}, {3, 7, 1}, {7, 9, 0}}), TextShapeError::limit_exceeded,
            "max_runs");
  env.limits = defaultShapeLimits();
  // An empty text: no pieces.
  pieces = env.pieces("", {});
  check(pieces && pieces->empty(), "an empty text has no pieces");
  // An unbound selector fails, as itemizeFonts does.
  std::vector<DecodedCodepoint> cps;
  check(decodeUtf8("a", Utf8Policy::error, cps, env.limits).has_value(), "decode");
  failsWith(itemizeBidiRuns(cps, Levels{{0, 1, 0}}, env.set, FontId{1}, FallbackSelector{},
                            MissingCoverage::notdef, env.limits),
            FontError::selector_not_bound, "unbound selector");
}

std::vector<std::uint32_t> clustersOf(const ShapeResult &result, const ShapedRun &run) {
  std::vector<std::uint32_t> clusters;
  for (std::uint32_t i = run.glyph_begin; i < run.glyph_end; ++i)
    clusters.push_back(result.glyphs[i].cluster);
  return clusters;
}

void testShape() {
  Env env;
  const std::string text = "ab " + S(u8"אב") + " c"; // bytes 3 + 4 + 2
  const Levels levels{{0, 3, 0}, {3, 7, 1}, {7, 9, 0}};
  const auto result = env.shape(text, levels);
  if (!check(result.has_value(),
             "shapeBidiText resolves: " + (result ? std::string() : result.error().detail())))
    return;
  check(result->runs.size() == 3, "three runs in logical order");
  const ShapedRun &first = result->runs[0];
  const ShapedRun &second = result->runs[1];
  const ShapedRun &third = result->runs[2];
  check(first.text_begin == 0 && first.text_end == 3 && first.direction == Direction::ltr &&
            first.bidi_level == 0,
        "run 0: ltr, level 0");
  check(second.text_begin == 3 && second.text_end == 7 && second.direction == Direction::rtl &&
            second.bidi_level == 1,
        "run 1: rtl, level 1");
  check(third.text_begin == 7 && third.text_end == 9 && third.direction == Direction::ltr &&
            third.bidi_level == 0,
        "run 2: ltr, level 0");
  check(clustersOf(*result, second) == std::vector<std::uint32_t>{5, 3},
        "the rtl run's glyphs are in visual order: clusters decrease");
  check(clustersOf(*result, first) == std::vector<std::uint32_t>{0, 1, 2},
        "the ltr run's clusters increase");
  // The result passes the contract's own validation (parity of level and direction, ranges).
  check(validate(*result, text.size(), env.set, env.limits).has_value(),
        "the result passes validate(ShapeResult)");
  check(env.level_shaper.calls == 3 &&
            env.level_shaper.directions ==
                std::vector<Direction>{Direction::ltr, Direction::rtl, Direction::ltr},
        "the shaper was called once per piece with the direction of its level");

  // The request's own direction is not used: an rtl request gives the same result.
  const auto rtl_request = ShapeRequest(text, FontId{1}, Direction::rtl, kScriptZyyy, LanguageTag{},
                                        {}, Utf8Policy::error, MissingCoverage::notdef);
  const auto again = shapeBidiText(
      rtl_request, levels, env.set, FallbackSelector::bind(env.selector),
      ShaperView::bind(env.level_shaper), fx::LevelShaper::capabilities(), env.limits);
  check(again.has_value() && again->runs == result->runs && again->glyphs == result->glyphs,
        "request.direction does not matter");

  // Level 2 (ltr inside rtl) and level 3 (rtl inside that): the level is carried, the direction is
  // the parity. One text, "אב" "cd" "אב" at 1, 2, 3.
  const std::string nested = S(u8"אב") + "cd" + S(u8"אב");
  const auto deep = env.shape(nested, {{0, 4, 1}, {4, 6, 2}, {6, 10, 3}});
  if (check(deep.has_value(), "levels 1, 2, 3 shape")) {
    check(deep->runs.size() == 3 && deep->runs[0].bidi_level == 1 &&
              deep->runs[1].bidi_level == 2 && deep->runs[1].direction == Direction::ltr &&
              deep->runs[2].bidi_level == 3 && deep->runs[2].direction == Direction::rtl,
          "level 2 is ltr, level 3 is rtl");
    check(validate(*deep, nested.size(), env.set, env.limits).has_value(), "and validates");
  }
  // The highest level the contract allows.
  const auto top = env.shape("ab", {{0, 2, 125}});
  check(top.has_value() && top->runs[0].bidi_level == 125 &&
            top->runs[0].direction == Direction::rtl,
        "level 125 is rtl");

  // The reference shaper serves only ltr: even levels shape, an odd level is refused up front.
  SimpleShaper &simple = env.simple;
  const auto even = shapeBidiText(env.request("ab cd"), Levels{{0, 2, 0}, {2, 5, 2}}, env.set,
                                  FallbackSelector::bind(env.selector), ShaperView::bind(simple),
                                  SimpleShaper::capabilities(), env.limits);
  check(even.has_value() && even->runs.size() == 2 && even->runs[0].bidi_level == 0 &&
            even->runs[1].bidi_level == 2,
        "SimpleShaper shapes even levels, and the level 2 is carried");
  const auto odd = shapeBidiText(env.request("ab cd"), Levels{{0, 2, 0}, {2, 5, 1}}, env.set,
                                 FallbackSelector::bind(env.selector), ShaperView::bind(simple),
                                 SimpleShaper::capabilities(), env.limits);
  failsWith(odd, TextShapeError::unsupported_direction, "SimpleShaper and an odd level");

  // Errors: levels that do not fit, an unbound shaper, an empty text, limits.
  failsWith(env.shape("ab", {{0, 1, 0}}), TextShapeError::invalid_run, "levels end early");
  failsWith(env.shape("ab", {{0, 2, 126}}), TextShapeError::invalid_run, "level 126");
  failsWith(shapeBidiText(env.request("ab"), Levels{{0, 2, 0}}, env.set,
                          FallbackSelector::bind(env.selector), ShaperView{},
                          fx::LevelShaper::capabilities(), env.limits),
            TextShapeError::shaper_not_bound, "unbound shaper");
  const std::size_t calls = env.level_shaper.calls;
  const auto empty = env.shape("", {});
  check(empty && empty->runs.empty() && empty->glyphs.empty(), "empty text: empty result");
  check(calls == env.level_shaper.calls, "the shaper is not called for an empty text");
  env.limits.max_glyphs = 2;
  failsWith(env.shape("abc", {{0, 3, 0}}), TextShapeError::limit_exceeded, "max_glyphs");
  env.limits = defaultShapeLimits();
  // The shaper's own error is returned unchanged; a shaper that breaks the contract is
  // invalid_shape_result (here: it returns no glyphs).
  struct Mute {
    terreate::Result<void> operator()(const TextRun &, std::span<const DecodedCodepoint>,
                                      const RunShapeHints &, ShapedRunOut &) const {
      return {};
    }
  } mute;
  failsWith(shapeBidiText(env.request("ab"), Levels{{0, 2, 0}}, env.set,
                          FallbackSelector::bind(env.selector), ShaperView::bind(mute),
                          fx::LevelShaper::capabilities(), env.limits),
            TextShapeError::invalid_shape_result, "a shaper without glyphs");
  // A single level 0 or 1 run is exactly what shapeText makes for the request's direction.
  for (const Direction direction : {Direction::ltr, Direction::rtl}) {
    const auto request = ShapeRequest("abc", FontId{1}, direction, kScriptZyyy, LanguageTag{}, {},
                                      Utf8Policy::error, MissingCoverage::notdef);
    const auto plain =
        shapeText(request, env.set, FallbackSelector::bind(env.selector),
                  ShaperView::bind(env.level_shaper), fx::LevelShaper::capabilities(), env.limits);
    const auto level =
        env.shape("abc", {{0, 3, direction == Direction::rtl ? std::uint8_t{1} : std::uint8_t{0}}});
    check(plain.has_value() && level.has_value() && plain->runs == level->runs &&
              plain->glyphs == level->glyphs,
          "one level run equals shapeText for the same direction");
  }
}

} // namespace

int main() {
  try {
    testDirectionAndValidate();
    testItemize();
    testShape();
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
