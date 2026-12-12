// #301 part 4: placeLayout, the glue from an asset::TextLayout (lines of a ShapeResult) to
// GlyphPlacement values. CPU only: no Vulkan, no font file. The ShapeResults, layouts and FontSets
// are built by hand (text_layout_fixture.hpp: at 10 px per em a letter is 5 px, a space 2.5 px,
// font 1 has ascent 8, descent 2, gap 1 and font 2 has ascent 5, descent 2.5, gap 0), so every
// expected number was computed by hand from the rules of shaped_placement.hpp and text_layout.hpp.
#include <terreate/asset/text_layout.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include "text_layout_fixture.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;
namespace fx = text_layout_fixture;

const char *test_name = "integration.asset_graphics.placed_layout";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename E> bool hasCode(const terreate::Result<T> &result, E code) {
  return !result.has_value() && result.error().code() == make_error_code(code);
}

constexpr std::array<std::uint8_t, 4> kColor{10, 20, 30, 255};
constexpr float kEm = 10.0F;

const asset::FontSet &fonts() {
  static const asset::FontSet set = fx::makeSet();
  return set;
}

std::vector<asset::BreakOpportunity> breaksOf(std::string_view text) {
  std::vector<asset::BreakOpportunity> out;
  if (!asset::simpleBreakOpportunities(text, asset::Utf8Policy::replace_fffd,
                                       asset::defaultShapeLimits(), out))
    out.clear();
  return out;
}

asset::LayoutOptions layoutOptions(float width, asset::TextAlignment alignment) {
  return {width, alignment, kEm, asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, 100};
}

asset::TextLayout layoutOf(const asset::ShapeResult &shaped, std::string_view text, float width,
                           asset::TextAlignment alignment) {
  const auto layout =
      asset::layoutLines(shaped, breaksOf(text), fonts(), layoutOptions(width, alignment),
                         asset::defaultShapeLimits());
  if (!layout) {
    check(false, "the layout of '" + std::string(text) + "' succeeds");
    return {};
  }
  return *layout;
}

ag::PlaceLayoutOptions placeOptions(float x, float y, ag::PenRounding rounding) {
  return {ag::LayoutOrigin{x, y}, kColor, rounding};
}

std::vector<ag::GlyphPlacement> place(const asset::ShapeResult &shaped,
                                      const asset::TextLayout &layout,
                                      const ag::PlaceLayoutOptions &options) {
  std::vector<ag::GlyphPlacement> out;
  const auto done = ag::placeLayout(shaped, layout, fonts(), options, out);
  if (!check(done.has_value(), "placeLayout succeeds"))
    out.clear();
  return out;
}

struct Expected {
  float x;
  float y;
};

bool atXY(const ag::GlyphPlacement &p, const Expected &e) {
  return p.x == e.x && p.y == e.y && p.em_pixels == kEm && p.color == kColor;
}

void expectPositions(const std::vector<ag::GlyphPlacement> &got, const std::vector<Expected> &want,
                     const std::string &what) {
  if (!check(got.size() == want.size(), what + ": the number of placements"))
    return;
  for (std::size_t i = 0; i < want.size(); ++i) {
    if (!check(atXY(got[i], want[i]), what + ": glyph " + std::to_string(i))) {
      std::fprintf(stderr, "  glyph %zu got (%g, %g) want (%g, %g)\n", i,
                   static_cast<double>(got[i].x), static_cast<double>(got[i].y),
                   static_cast<double>(want[i].x), static_cast<double>(want[i].y));
    }
  }
}

// ---- Hand-computed positions -----------------------------------------------------------------

// "ab cd ef" centred in 30 px, origin (100, 50). Line 1 "ab cd " (22.5 px without its hanging
// space; "ab cd ef" is 35) is offset (30 - 22.5) / 2 = 3.75 and has its baseline at 8; line 2 "ef"
// (10 px) is offset 10 and has its baseline at 11 + 8 = 19. The pen restarts at 0 on each line.
void centredLines() {
  const asset::ShapeResult shaped = fx::build("ab cd ef");
  const asset::TextLayout layout =
      layoutOf(shaped, "ab cd ef", 30.0F, asset::TextAlignment::center);
  if (!check(layout.lines.size() == 2, "two lines"))
    return;
  const auto out = place(shaped, layout, placeOptions(100.0F, 50.0F, ag::PenRounding::none));
  expectPositions(out,
                  {{103.75F, 58.0F},
                   {108.75F, 58.0F},
                   {113.75F, 58.0F},
                   {116.25F, 58.0F},
                   {121.25F, 58.0F},
                   {126.25F, 58.0F},
                   {110.0F, 69.0F},
                   {115.0F, 69.0F}},
                  "centred lines (the hanging space is placed too)");
  check(out.size() == 8 && out[0].glyph == shaped.glyphs[0].glyph &&
            out[5].glyph == shaped.glyphs[5].glyph,
        "the glyph keys are the shaped glyphs'");
  const auto right = place(shaped, layoutOf(shaped, "ab cd ef", 30.0F, asset::TextAlignment::right),
                           placeOptions(0.0F, 0.0F, ag::PenRounding::none));
  // Right: offsets 30 - 22.5 = 7.5 and 30 - 10 = 20.
  if (check(right.size() == 8, "right: eight placements")) {
    check(right[0].x == 7.5F && right[6].x == 20.0F && right[6].y == 19.0F,
          "right aligned line starts");
  }
  const auto left = place(shaped, layoutOf(shaped, "ab cd ef", 30.0F, asset::TextAlignment::left),
                          placeOptions(-4.5F, 0.0F, ag::PenRounding::none));
  if (check(left.size() == 8, "left: eight placements"))
    check(left[0].x == -4.5F && left[6].x == -4.5F, "left: both lines start at the origin x");
}

void roundedLines() {
  const asset::ShapeResult shaped = fx::build("ab cd ef");
  const asset::TextLayout layout =
      layoutOf(shaped, "ab cd ef", 30.0F, asset::TextAlignment::center);
  const auto out =
      place(shaped, layout, placeOptions(100.0F, 50.0F, ag::PenRounding::round_pen_to_pixel));
  // Half up: 103.75 -> 104, 108.75 -> 109, 113.75 -> 114, 116.25 -> 116, 121.25 -> 121,
  // 126.25 -> 126; the second line 110 and 115 stay.
  expectPositions(out,
                  {{104.0F, 58.0F},
                   {109.0F, 58.0F},
                   {114.0F, 58.0F},
                   {116.0F, 58.0F},
                   {121.0F, 58.0F},
                   {126.0F, 58.0F},
                   {110.0F, 69.0F},
                   {115.0F, 69.0F}},
                  "rounded lines");
}

// Font 1 "ab " then font 2 "cd ef gh" (2048 units), 22.5 px wide. Line 1 is "ab cd " (the second
// run entered at its start, the pen carried over as 12.5 px), line 2 is "ef gh": it starts in the
// MIDDLE of the second run, so its pen restarts at 0 there. Line 1 has both fonts: ascent 8,
// descent 2.5, gap 1 (11.5 high); line 2 has font 2 only: ascent 5, so its baseline is 11.5 + 5.
void runsAcrossLines() {
  const asset::ShapeResult shaped =
      fx::build({fx::Part{1, "ab ", false}, fx::Part{2, "cd ef gh", false}});
  const asset::TextLayout layout =
      layoutOf(shaped, "ab cd ef gh", 22.5F, asset::TextAlignment::left);
  if (!check(layout.lines.size() == 2 && layout.lines[0].glyph_end == 6 &&
                 layout.lines[1].glyph_begin == 6,
             "two lines, the break inside the second run"))
    return;
  check(layout.lines[0].baseline_y_px == 8.0F && layout.lines[1].baseline_y_px == 16.5F,
        "baselines 8 and 11.5 + 5");
  const auto out = place(shaped, layout, placeOptions(0.0F, 0.0F, ag::PenRounding::none));
  expectPositions(out,
                  {{0.0F, 8.0F},
                   {5.0F, 8.0F},
                   {10.0F, 8.0F},
                   {12.5F, 8.0F},
                   {17.5F, 8.0F},
                   {22.5F, 8.0F},
                   {0.0F, 16.5F},
                   {5.0F, 16.5F},
                   {10.0F, 16.5F},
                   {12.5F, 16.5F},
                   {17.5F, 16.5F}},
                  "two fonts over two lines");
}

// A single line equals placeShaped with the pen on the line's baseline.
void sameAsPlaceShaped() {
  const asset::ShapeResult shaped =
      fx::build({fx::Part{1, "ab ", false}, fx::Part{2, "cd", false}});
  const asset::TextLayout layout =
      layoutOf(shaped, "ab cd", asset::kNoWrap, asset::TextAlignment::right);
  if (!check(layout.lines.size() == 1, "one line"))
    return;
  std::vector<ag::GlyphPlacement> expected;
  const ag::PlaceOptions pen(ag::PenOrigin{12.25F, 40.0F + layout.lines[0].baseline_y_px}, kEm,
                             kColor, ag::PenRounding::none);
  if (!check(ag::placeShaped(shaped, fonts(), pen, expected).has_value(), "placeShaped"))
    return;
  const auto out = place(shaped, layout, placeOptions(12.25F, 40.0F, ag::PenRounding::none));
  check(out.size() == expected.size() &&
            std::memcmp(out.data(), expected.data(), out.size() * sizeof(ag::GlyphPlacement)) == 0,
        "placeLayout of one line is placeShaped at the baseline, byte for byte");
}

// ---- Appending, empty layouts, failures ------------------------------------------------------

void appendAndEmpty() {
  const asset::ShapeResult shaped = fx::build("ab");
  const asset::TextLayout layout = layoutOf(shaped, "ab", 20.0F, asset::TextAlignment::left);
  std::vector<ag::GlyphPlacement> out(1);
  out[0].x = 77.0F;
  const auto done = ag::placeLayout(shaped, layout, fonts(),
                                    placeOptions(1.0F, 2.0F, ag::PenRounding::none), out);
  check(done.has_value() && out.size() == 3 && out[0].x == 77.0F && out[1].x == 1.0F &&
            out[1].y == 10.0F && out[2].x == 6.0F,
        "placements are appended after the existing ones");
  const asset::TextLayout none =
      layoutOf(asset::ShapeResult{}, "", 20.0F, asset::TextAlignment::left);
  const auto nothing = ag::placeLayout(asset::ShapeResult{}, none, fonts(),
                                       placeOptions(1.0F, 2.0F, ag::PenRounding::none), out);
  check(nothing.has_value() && out.size() == 3, "an empty layout appends nothing");
}

template <typename E>
void failsWith(const asset::ShapeResult &shaped, const asset::TextLayout &layout,
               const asset::FontSet &set, const ag::PlaceLayoutOptions &options, E code,
               const std::string &what) {
  std::vector<ag::GlyphPlacement> out(2);
  out[0].x = 3.0F;
  out[1].x = 3.0F;
  const auto result = ag::placeLayout(shaped, layout, set, options, out);
  check(hasCode(result, code), what + ": the named error");
  check(out.size() == 2 && out[0].x == 3.0F && out[1].x == 3.0F,
        what + ": the vector is unchanged");
}

void failures_() {
  const asset::ShapeResult shaped = fx::build("ab cd");
  const asset::TextLayout layout = layoutOf(shaped, "ab cd", 12.0F, asset::TextAlignment::left);
  const ag::PlaceLayoutOptions ok = placeOptions(0.0F, 0.0F, ag::PenRounding::none);
  if (!check(layout.lines.size() == 2, "two lines to break"))
    return;
  const float nan = std::numeric_limits<float>::quiet_NaN();
  failsWith(shaped, layout, fonts(), placeOptions(nan, 0.0F, ag::PenRounding::none),
            ag::GlyphInstanceError::invalid_placement, "a NaN origin x");
  failsWith(shaped, layout, fonts(), placeOptions(0.0F, nan, ag::PenRounding::none),
            ag::GlyphInstanceError::invalid_placement, "a NaN origin y");
  failsWith(shaped, layout, fonts(),
            placeOptions(0.0F, 0.0F, std::bit_cast<ag::PenRounding>(std::uint8_t{0})),
            ag::GlyphInstanceError::invalid_options, "a zero rounding");
  asset::FontSet missing;
  missing.faces.push_back(fx::makeFace({2, 2048, 1024, -512, 0}));
  failsWith(shaped, layout, missing, ok, asset::TextShapeError::unknown_font,
            "a face outside the set");

  asset::TextLayout bad = layout;
  bad.em_pixels = 0.0F;
  failsWith(shaped, bad, fonts(), ok, asset::TextShapeError::invalid_text_layout, "em_pixels 0");
  bad = layout;
  bad.lines[1].glyph_end = 99;
  failsWith(shaped, bad, fonts(), ok, asset::TextShapeError::invalid_text_layout,
            "a line outside the glyphs");
  bad = layout;
  bad.lines[1].glyph_begin = 1;
  failsWith(shaped, bad, fonts(), ok, asset::TextShapeError::invalid_text_layout,
            "overlapping lines");
  bad = layout;
  bad.lines[0].glyph_end = bad.lines[0].glyph_begin;
  failsWith(shaped, bad, fonts(), ok, asset::TextShapeError::invalid_text_layout, "an empty line");
  bad = layout;
  bad.lines[1].x_offset_px = nan;
  failsWith(shaped, bad, fonts(), ok, asset::TextShapeError::invalid_text_layout,
            "a NaN line offset");
  bad = layout;
  bad.lines[1].baseline_y_px = std::numeric_limits<float>::infinity();
  failsWith(shaped, bad, fonts(), ok, asset::TextShapeError::invalid_text_layout,
            "an infinite baseline");

  asset::ShapeResult overlapping = shaped;
  overlapping.runs.push_back(shaped.runs[0]); // a second run over the same glyphs
  failsWith(overlapping, layout, fonts(), ok, asset::TextShapeError::invalid_run,
            "runs that overlap");
  // A failure in the second line, after the first line was placed: nothing stays.
  asset::ShapeResult negative = shaped;
  negative.glyphs[4].x_advance = -1;
  failsWith(negative, layout, fonts(), ok, asset::TextShapeError::invalid_shape_result,
            "a negative advance in the second line");
  bad = layout;
  bad.lines[1].x_offset_px = std::numeric_limits<float>::max();
  failsWith(shaped, bad, fonts(),
            placeOptions(std::numeric_limits<float>::max(), 0.0F, ag::PenRounding::none),
            ag::GlyphInstanceError::size_overflow, "a position that does not fit a float");
}

// ---- Determinism: a golden hash of layouts and placements -------------------------------------

std::uint64_t goldenHash() {
  fx::Lcg rng(0xFACADEULL);
  fx::Fnv1a hash;
  const std::array<float, 4> widths{asset::kNoWrap, 21.3F, 37.9F, 88.1F};
  std::size_t placed = 0;
  for (int i = 0; i < 40; ++i) {
    const fx::Sample sample = fx::randomSample(rng);
    const asset::LayoutOptions options(widths[rng.below(static_cast<std::uint32_t>(widths.size()))],
                                       static_cast<asset::TextAlignment>(1 + rng.below(3)), 17.3F,
                                       asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow,
                                       1000);
    const auto layout = asset::layoutLines(sample.shaped, breaksOf(sample.text), fonts(), options,
                                           asset::defaultShapeLimits());
    if (!layout) {
      hash.addValue(0xFFU);
      continue;
    }
    for (const asset::TextLine &line : layout->lines) {
      hash.addValue(line.glyph_begin);
      hash.addValue(line.glyph_end);
      hash.addValue(line.width_px);
      hash.addValue(line.x_offset_px);
      hash.addValue(line.baseline_y_px);
    }
    for (const ag::PenRounding rounding :
         {ag::PenRounding::none, ag::PenRounding::round_pen_to_pixel}) {
      std::vector<ag::GlyphPlacement> out;
      if (!ag::placeLayout(sample.shaped, *layout, fonts(), placeOptions(3.3F, 41.7F, rounding),
                           out)) {
        hash.addValue(0xFEU);
        continue;
      }
      placed += out.size();
      for (const ag::GlyphPlacement &p : out) {
        hash.addValue(p.glyph.font.value);
        hash.addValue(p.glyph.glyph.value);
        hash.addValue(p.x);
        hash.addValue(p.y);
        hash.addValue(p.em_pixels);
      }
    }
  }
  hash.addValue(placed);
  return hash.value();
}

constexpr std::uint64_t kGoldenHash = 0x8e2415a28e89243aULL;

void golden() {
  const std::uint64_t hash = goldenHash();
  std::printf("%s: golden-hash=0x%016llx\n", test_name, static_cast<unsigned long long>(hash));
  check(hash == kGoldenHash, "the golden hash of the layouts and placements");
}

} // namespace

int main() {
  centredLines();
  roundedLines();
  runsAcrossLines();
  sameAsPlaceShaped();
  appendAndEmpty();
  failures_();
  golden();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: placed_layout=PASS\n", test_name);
  return EXIT_SUCCESS;
}
