// #561: Japanese text with kinsoku, from the line break opportunities of the ICU Adapter through
// asset::layoutLines to placeLayout (the glue to glyph placements, in pixels). CPU only: no Vulkan,
// no font file. The shaped text is built by hand (icu_text_fixture.hpp: font 1 at 10 px per em, a
// full-width character 10 px, ascent 8, descent 2, line gap 1, so a line is 11 px high and the
// baselines are 8, 19, 30 below the top), so every number below was worked out by hand.
#include <terreate/adapter/asset_icu/line_break.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include "icu_text_fixture.hpp"
#include "text_layout_fixture.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;
namespace icu = terreate::adapter::asset_icu;

const char *test_name = "integration.asset_icu.placed_layout";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

struct Expected {
  float x;
  float y;
};

std::string S(std::u8string_view text) { return {text.begin(), text.end()}; }

// Breaks the text with the Adapter, lays it out in `width` pixels and places the glyphs at the
// origin (100, 50); returns the positions of the glyphs, and the byte ranges of the lines.
struct Placed {
  std::vector<Expected> positions;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> lines;
};

Placed place(const std::string &text, const char *language, icu::LineBreakStrictness strictness,
             float width) {
  Placed placed;
  const auto tag = asset::makeLanguageTag(language, asset::defaultShapeLimits());
  if (!check(tag.has_value(), "the language tag"))
    return placed;
  const icu::LineBreakOptions options(*tag, strictness, asset::Utf8Policy::error);
  std::vector<asset::BreakOpportunity> breaks;
  if (!check(icu::lineBreakOpportunities(text, options, asset::defaultShapeLimits(), breaks)
                 .has_value(),
             "line break opportunities"))
    return placed;
  bool ok = false;
  const asset::ShapeResult shaped = icu_text_fixture::shapeByCodepoint(text, ok);
  if (!check(ok, "shape the text"))
    return placed;
  const asset::FontSet set = text_layout_fixture::makeSet();
  const asset::LayoutOptions layout_options{width,
                                            asset::TextAlignment::left,
                                            10.0F,
                                            asset::LineHeight::fromFonts(),
                                            asset::OverflowPolicy::allow,
                                            100};
  const auto layout =
      asset::layoutLines(shaped, breaks, set, layout_options, asset::defaultShapeLimits());
  if (!check(layout.has_value(), "layoutLines"))
    return placed;
  for (const auto &line : layout->lines)
    placed.lines.emplace_back(line.text_begin, line.text_end);
  std::vector<ag::GlyphPlacement> glyphs;
  const ag::PlaceLayoutOptions place_options(ag::LayoutOrigin{100.0F, 50.0F}, {10, 20, 30, 255},
                                             ag::PenRounding::none);
  if (!check(ag::placeLayout(shaped, *layout, set, place_options, glyphs).has_value(),
             "placeLayout"))
    return placed;
  for (const auto &glyph : glyphs)
    placed.positions.push_back({glyph.x, glyph.y});
  return placed;
}

bool samePositions(const std::vector<Expected> &a, const std::vector<Expected> &b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].x != b[i].x || a[i].y != b[i].y)
      return false;
  }
  return true;
}

void testKinsokuToPlacement() {
  // "あいうーえお": six full-width characters of 10 px in 30 px. The prolonged sound mark is the
  // fourth (bytes 9..12). Strict forbids a line start with it, so the lines are "あい", "うーえ"
  // and "お"; normal allows it, so they are "あいう" and "ーえお".
  const std::string text = S(u8"あいうーえお");
  using Strict = icu::LineBreakStrictness;
  const Placed strict = place(text, "ja", Strict::strict, 30.0F);
  using Lines = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
  check(strict.lines == Lines{{0, 6}, {6, 15}, {15, 18}}, "strict: three lines");
  check(samePositions(strict.positions, {{100.0F, 58.0F},
                                         {110.0F, 58.0F},
                                         {100.0F, 69.0F},
                                         {110.0F, 69.0F},
                                         {120.0F, 69.0F},
                                         {100.0F, 80.0F}}),
        "strict: the glyphs of each line start at the origin, one baseline 11 px lower per line");
  const Placed normal = place(text, "ja", Strict::normal, 30.0F);
  check(normal.lines == Lines{{0, 9}, {9, 18}}, "normal: two lines");
  check(samePositions(normal.positions, {{100.0F, 58.0F},
                                         {110.0F, 58.0F},
                                         {120.0F, 58.0F},
                                         {100.0F, 69.0F},
                                         {110.0F, 69.0F},
                                         {120.0F, 69.0F}}),
        "normal: two lines of three glyphs");
  // Closing punctuation never starts a line, at any strictness: "あい。うえ" in 20 px: the full
  // stop (a closing mark) cannot start the second line, so "い。" overflows the first and the
  // rest follows: "あ" | "い。" | "うえ" is not allowed ("い" must stay with "。").
  const std::string closing = S(u8"あい。うえ");
  for (const Strict level : {Strict::strict, Strict::normal, Strict::loose}) {
    const Placed placed = place(closing, "ja", level, 20.0F);
    bool starts_with_stop = false;
    for (const auto &line : placed.lines)
      starts_with_stop = starts_with_stop || line.first == 6;
    check(!placed.lines.empty() && !starts_with_stop,
          "a full stop does not start a line at any strictness");
  }
}

} // namespace

int main() {
  testKinsokuToPlacement();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return 1;
  }
  std::printf("%s: placed_layout=PASS\n", test_name);
  return 0;
}
