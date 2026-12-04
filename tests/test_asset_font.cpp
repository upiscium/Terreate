// #342: CPU-side font and glyph data contracts of Asset. This test links Terreate::Asset alone;
// it needs no Vulkan, no Graphics, no Platform, no display and no font file: every fixture is
// built by hand and every expected number was computed by hand from the rules documented in
// font.hpp and docs/architecture/asset.md "Font and glyph data contracts".
#include <terreate/asset/font.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.font";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, FontError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T>
bool failsWith(const terreate::Result<T> &result, FontError error, const std::string &field,
               const std::string &what) {
  const bool ok =
      hasError(result, error) && result.error().detail().find(field) != std::string::npos;
  return check(ok, what + " (field '" + field + "', detail '" +
                       (result ? std::string("<success>") : result.error().detail()) + "')");
}

FontFace makeFace(std::uint32_t id, std::vector<CodepointRange> ranges) {
  FontFace face;
  face.id = {id};
  face.family = "Test";
  face.style = "Regular";
  face.units = {1000};
  face.metrics.ascender = 800;
  face.metrics.descender = -200;
  face.metrics.line_gap = 90;
  face.glyph_count = 10;
  face.flags.scalable = true;
  face.coverage.ranges = std::move(ranges);
  return face;
}

const FontLimits kLimits = defaultFontLimits();

void identities() {
  check(!FontId{}.valid() && FontId{1}.valid(), "FontId 0 is invalid, others valid");
  check(FontId{3} == FontId{3} && FontId{3} != FontId{4} && FontId{3} < FontId{4}, "FontId order");
  check(GlyphId{0} == GlyphId{}, "GlyphId 0 is the default and valid");
  const GlyphKey a{{1}, {2}};
  check(a == GlyphKey{{1}, {2}} && a != GlyphKey{{2}, {1}} && a != GlyphKey{{1}, {3}},
        "GlyphKey equality");
  check(a < GlyphKey{{1}, {3}} && a < GlyphKey{{2}, {0}}, "GlyphKey orders by font then glyph");
  std::unordered_set<GlyphKey> keys;
  keys.insert(a);
  keys.insert(GlyphKey{{1}, {2}});
  keys.insert(GlyphKey{{2}, {1}});
  check(keys.size() == 2 && keys.contains(GlyphKey{{2}, {1}}),
        "GlyphKey hashes into unordered_set");
  check(std::hash<GlyphKey>{}({{1}, {2}}) != std::hash<GlyphKey>{}({{2}, {1}}),
        "GlyphKey hash is not symmetric");
  std::unordered_set<FontId> ids{{1}, {2}, {1}};
  std::unordered_set<GlyphId> glyphs{{0}, {0}};
  check(ids.size() == 2 && glyphs.size() == 1, "FontId and GlyphId hash");
  static_assert(std::is_copy_constructible_v<FontFace> && std::is_copy_constructible_v<FontSet>);
  static_assert(std::is_trivially_copyable_v<GlyphKey>);
}

void errorCategory() {
  check(std::string(font_error_category().name()) == "terreate.asset.font", "category name");
  check(static_cast<int>(FontError::invalid_font_id) == 1, "values start at 1");
  check(make_error_code(FontError::size_overflow).category() == font_error_category(), "category");
  std::error_code code = FontError::selector_not_bound;
  check(code == make_error_code(FontError::selector_not_bound), "implicit std::error_code");
  for (int v = 1; v <= static_cast<int>(FontError::no_font_covers_codepoint); ++v)
    check(font_error_category().message(v) != "unknown font error",
          "message for value " + std::to_string(v));
  check(font_error_category().message(0) == "unknown font error", "unknown value");
}

void coverage() {
  FontCoverage empty;
  check(!empty.covers(0) && !empty.covers(0x41) && !empty.covers(0x10FFFF),
        "empty coverage covers nothing");
  check(validate(empty, kLimits).has_value(), "empty coverage is valid");

  FontCoverage c;
  c.ranges = {{0x20, 0x7E}, {0xA0, 0xA0}, {0x3040, 0x309F}, {0x10FFFF, 0x10FFFF}};
  check(validate(c, kLimits).has_value(), "sorted disjoint coverage is valid");
  check(c.covers(0x20) && c.covers(0x7E) && c.covers(0x41),
        "covers: first, last and inside of a range");
  check(!c.covers(0x1F) && !c.covers(0x7F), "covers: just outside a range");
  check(c.covers(0xA0) && !c.covers(0x9F) && !c.covers(0xA1), "covers: a single-point range");
  check(c.covers(0x3040) && c.covers(0x309F) && !c.covers(0x303F) && !c.covers(0x30A0),
        "covers: later range edges");
  check(c.covers(0x10FFFF) && !c.covers(0x10FFFE), "covers: the last scalar value");
  check(!c.covers(0) && !c.covers(0x1000), "covers: gaps");
  check(!c.covers(0x110000), "covers: beyond Unicode is not covered");

  FontCoverage adjacent;
  adjacent.ranges = {{0, 9}, {10, 20}};
  check(validate(adjacent, kLimits).has_value() && adjacent.covers(9) && adjacent.covers(10) &&
            adjacent.covers(20),
        "adjacent ranges are valid and cover across the join");
  FontCoverage whole;
  whole.ranges = {{0, 0x10FFFF}};
  check(validate(whole, kLimits).has_value() && whole.covers(0) && whole.covers(0x10FFFF),
        "whole Unicode range");

  FontCoverage reversed;
  reversed.ranges = {{5, 4}};
  failsWith(validate(reversed, kLimits), FontError::invalid_coverage, "coverage.ranges[0].first",
            "first above last");
  FontCoverage beyond;
  beyond.ranges = {{0x41, 0x110000}};
  failsWith(validate(beyond, kLimits), FontError::invalid_coverage, "coverage.ranges[0].last",
            "last above U+10FFFF");
  FontCoverage overlap;
  overlap.ranges = {{0, 10}, {10, 20}};
  failsWith(validate(overlap, kLimits), FontError::invalid_coverage, "coverage.ranges[1].first",
            "overlap by one");
  FontCoverage unsorted;
  unsorted.ranges = {{30, 40}, {0, 10}};
  failsWith(validate(unsorted, kLimits), FontError::invalid_coverage, "coverage.ranges[1].first",
            "unsorted");
  FontCoverage nested;
  nested.ranges = {{0, 100}, {10, 20}};
  failsWith(validate(nested, kLimits), FontError::invalid_coverage, "coverage.ranges[1].first",
            "nested range");

  FontLimits two = kLimits;
  two.max_coverage_ranges = 2;
  FontCoverage three;
  three.ranges = {{0, 1}, {3, 4}, {6, 7}};
  failsWith(validate(three, two), FontError::limit_exceeded, "coverage.ranges",
            "range count above limit");
  three.ranges.pop_back();
  check(validate(three, two).has_value(), "range count at limit is valid");

  // covers() on an invalid list must not misbehave (the answer is unspecified, not UB).
  // An invalid list gives an unspecified answer but must not fail; these are the two shapes.
  check(unsorted.covers(5) || !unsorted.covers(5), "covers on an unsorted list returns");
  check(nested.covers(15) || !nested.covers(15), "covers on a nested list returns");
}

void metricsAndUnits() {
  FontFace face = makeFace(1, {});
  check(validate(face, kLimits).has_value(), "the base face is valid");

  FontFace f = face;
  f.id = {};
  failsWith(validate(f, kLimits), FontError::invalid_font_id, "face.id", "id 0");
  f = face;
  f.units.units_per_em = 0;
  failsWith(validate(f, kLimits), FontError::zero_units_per_em, "units.units_per_em",
            "zero units per em");
  f.units.units_per_em = 1;
  check(validate(f, kLimits).has_value(), "units per em 1 is valid");
  f.units.units_per_em = std::numeric_limits<std::uint16_t>::max();
  check(validate(f, kLimits).has_value(), "units per em 65535 is valid");

  f = face;
  f.metrics.descender = 801;
  failsWith(validate(f, kLimits), FontError::invalid_font_metrics, "metrics.descender",
            "descender above ascender");
  f.metrics.descender = 800;
  check(validate(f, kLimits).has_value(),
        "descender equal to ascender is valid (a positive descender is accepted)");
  f.metrics.ascender = std::numeric_limits<std::int32_t>::max();
  f.metrics.descender = -1;
  failsWith(validate(f, kLimits), FontError::size_overflow, "metrics.ascender - metrics.descender",
            "line height overflows");
  f.metrics.descender = 0;
  check(validate(f, kLimits).has_value(), "ascender - descender at INT32_MAX is valid");
  f = face;
  f.metrics.line_gap = -1;
  failsWith(validate(f, kLimits), FontError::invalid_font_metrics, "metrics.line_gap",
            "negative line gap");
  f = face;
  f.metrics.cap_height = -1;
  failsWith(validate(f, kLimits), FontError::invalid_font_metrics, "metrics.cap_height",
            "negative cap height");
  f.metrics.cap_height = 0;
  check(validate(f, kLimits).has_value(), "cap height 0 is valid");
  f = face;
  f.metrics.x_height = -1;
  failsWith(validate(f, kLimits), FontError::invalid_font_metrics, "metrics.x_height",
            "negative x height");
  f = face;
  f.metrics.underline_thickness = -1;
  failsWith(validate(f, kLimits), FontError::invalid_font_metrics, "metrics.underline_thickness",
            "negative underline thickness");
  f = face;
  f.metrics.underline_position = -100;
  f.metrics.underline_thickness = 50;
  f.metrics.cap_height = 700;
  f.metrics.x_height = 500;
  check(validate(f, kLimits).has_value(),
        "all optional metrics set, a negative underline position is valid");

  f = face;
  f.glyph_count = 0;
  failsWith(validate(f, kLimits), FontError::invalid_glyph_count, "glyph_count", "no glyphs");
  f.glyph_count = kLimits.max_glyphs_per_face;
  check(validate(f, kLimits).has_value(), "glyph count at the limit is valid");
  f.glyph_count = kLimits.max_glyphs_per_face + 1;
  failsWith(validate(f, kLimits), FontError::limit_exceeded, "glyph_count",
            "glyph count above the limit");
  FontLimits small = kLimits;
  small.max_glyphs_per_face = 5;
  f.glyph_count = 6;
  failsWith(validate(f, small), FontError::limit_exceeded, "glyph_count",
            "explicit smaller glyph limit");

  f = face;
  f.coverage.ranges = {{5, 4}};
  failsWith(validate(f, kLimits), FontError::invalid_coverage, "font 1: coverage.ranges[0]",
            "a face reports its coverage violation with the face id");

  f = face;
  f.custom = {{"a", std::string("x")}, {"", std::string("y")}};
  failsWith(validate(f, kLimits), FontError::invalid_custom_entry, "custom[1].key",
            "empty custom key");
  f.custom = {{"a", std::string("x")}, {"a", std::vector<std::byte>{std::byte{1}}}};
  failsWith(validate(f, kLimits), FontError::invalid_custom_entry, "custom key 'a'",
            "repeated custom key");
  f.custom = {{"a", std::string("x")}, {"b", std::string("x")}};
  check(validate(f, kLimits).has_value(), "distinct custom keys are valid");
  f.unsupported = {{"variations", "gvar", "ignored"}, {"", "x", ""}};
  failsWith(validate(f, kLimits), FontError::invalid_custom_entry, "unsupported[1].kind",
            "empty unsupported kind");
  f.unsupported.pop_back();
  check(validate(f, kLimits).has_value(), "unsupported feature with a kind is valid");

  // Order: the id is checked before everything else.
  f = face;
  f.id = {};
  f.units.units_per_em = 0;
  check(hasError(validate(f, kLimits), FontError::invalid_font_id),
        "the first violation is reported");
}

void glyphMetrics() {
  FontFace face = makeFace(1, {});
  GlyphMetrics g;
  g.glyph = {3};
  g.advance_x = 500;
  g.bearing_x = 20;
  g.bearing_y = -700;
  g.width = 460;
  g.height = 700;
  g.has_outline = true;
  check(validate(g, face).has_value(), "ordinary glyph metrics are valid");

  GlyphMetrics notdef;
  check(validate(notdef, face).has_value(), "glyph 0 (.notdef) with an empty box is valid");

  GlyphMetrics m = g;
  m.glyph = {9};
  check(validate(m, face).has_value(), "the last glyph id is valid");
  m.glyph = {10};
  failsWith(validate(m, face), FontError::glyph_out_of_range, "glyph 10",
            "glyph id equal to the glyph count");
  m.glyph = {std::numeric_limits<std::uint32_t>::max()};
  check(hasError(validate(m, face), FontError::glyph_out_of_range), "glyph id at the type maximum");

  m = g;
  m.width = -1;
  failsWith(validate(m, face), FontError::invalid_glyph_metrics, "width", "negative width");
  m = g;
  m.height = -1;
  failsWith(validate(m, face), FontError::invalid_glyph_metrics, "height", "negative height");
  m = g;
  m.width = 0;
  m.height = 0;
  check(validate(m, face).has_value(), "an empty box (a space) is valid");
  m = g;
  m.advance_x = -300;
  m.advance_y = -300;
  m.bearing_x = -1000;
  check(validate(m, face).has_value(), "negative advances and bearings are valid");

  m = g;
  m.is_color = true;
  failsWith(validate(m, face), FontError::invalid_glyph_metrics, "is_color",
            "color glyph in a non-color face");
  face.flags.color = true;
  check(validate(m, face).has_value(), "color glyph in a color face is valid");
  face.flags.color = false;

  constexpr std::int32_t kMax = std::numeric_limits<std::int32_t>::max();
  m = g;
  m.bearing_x = kMax;
  m.width = 1;
  failsWith(validate(m, face), FontError::size_overflow, "bearing_x + width",
            "right edge overflows");
  m.width = 0;
  check(validate(m, face).has_value(), "right edge at the maximum is valid");
  m = g;
  m.bearing_y = kMax - 9;
  m.height = 10;
  failsWith(validate(m, face), FontError::size_overflow, "bearing_y + height",
            "bottom edge overflows");
  m.height = 9;
  check(validate(m, face).has_value(), "bottom edge at the maximum is valid");
  m = g;
  m.bearing_x = std::numeric_limits<std::int32_t>::min();
  m.bearing_y = std::numeric_limits<std::int32_t>::min();
  check(validate(m, face).has_value(), "most negative bearings do not overflow");

  m = g;
  m.custom = {{"", std::string("x")}};
  failsWith(validate(m, face), FontError::invalid_custom_entry, "custom[0].key",
            "empty glyph custom key");
  m.custom = {{"k", std::string("x")}, {"k", std::string("y")}};
  failsWith(validate(m, face), FontError::invalid_custom_entry, "custom key 'k'",
            "repeated glyph custom key");
  m.custom = {{"k", std::string("x")}};
  check(validate(m, face).has_value(), "a glyph custom entry is valid");
}

void scaleAndConversion() {
  check(validate(FontScale{16.0F, false}).has_value() &&
            validate(FontScale{0.5F, true}).has_value(),
        "positive finite scales are valid");
  failsWith(validate(FontScale{0.0F}), FontError::invalid_scale, "em_pixels", "zero scale");
  failsWith(validate(FontScale{-1.0F}), FontError::invalid_scale, "em_pixels", "negative scale");
  check(hasError(validate(FontScale{std::numeric_limits<float>::infinity()}),
                 FontError::invalid_scale),
        "infinite scale");
  check(hasError(validate(FontScale{std::numeric_limits<float>::quiet_NaN()}),
                 FontError::invalid_scale),
        "NaN scale");
  check(validate(FontScale{std::numeric_limits<float>::min()}).has_value(),
        "smallest normal scale is valid");

  const FontUnits u2048{2048};
  const FontScale px16{16.0F, false};
  // 1024 * 16 / 2048 = 8; 1 * 16 / 2048 = 2^-7 exactly; -1536 * 16 / 2048 = -12.
  auto r = fontUnitsToPixels(1024, u2048, px16);
  check(r && *r == 8.0F, "1024 units at 16 px / 2048 upem = 8 px");
  r = fontUnitsToPixels(1, u2048, px16);
  check(r && *r == 0.0078125F, "1 unit = 2^-7 px (exact)");
  r = fontUnitsToPixels(-1536, u2048, px16);
  check(r && *r == -12.0F, "negative units");
  r = fontUnitsToPixels(0, u2048, px16);
  check(r && *r == 0.0F, "zero units");
  r = fontUnitsToPixels(2048, u2048, FontScale{16.0F, true});
  check(r && *r == 16.0F, "one em is em_pixels (hinting hint ignored)");
  r = fontUnitsToPixels(1000, FontUnits{1000}, FontScale{12.5F});
  check(r && *r == 12.5F, "an em of 1000-unit font at 12.5 px");
  // 700 * 24 / 1000 = 16.8 -> nearest float of 16.8
  r = fontUnitsToPixels(700, FontUnits{1000}, FontScale{24.0F});
  check(r && *r == 16.8F, "inexact quotient rounds once to the nearest float");
  r = fontUnitsToPixels(std::numeric_limits<std::int32_t>::max(), FontUnits{1}, FontScale{1.0F});
  check(r && *r == 2147483648.0F, "a large exact value rounds to the nearest float");
  check(hasError(fontUnitsToPixels(1, FontUnits{0}, px16), FontError::zero_units_per_em),
        "zero units per em");
  check(hasError(fontUnitsToPixels(1, u2048, FontScale{0.0F}), FontError::invalid_scale),
        "invalid scale");
  check(hasError(fontUnitsToPixels(std::numeric_limits<std::int32_t>::max(), FontUnits{1},
                                   FontScale{std::numeric_limits<float>::max()}),
                 FontError::size_overflow),
        "a result beyond float range");

  // Rounded: half up (toward +infinity).
  const FontUnits u2{2};
  const FontScale px1{1.0F};
  struct Case {
    std::int32_t units;
    std::int32_t expected;
  };
  // units * 1 / 2: 1 -> 0.5 -> 1, -1 -> -0.5 -> 0, 3 -> 1.5 -> 2, -3 -> -1.5 -> -1, 2 -> 1, -2 ->
  // -1, 0 -> 0, 5 -> 2.5 -> 3, -5 -> -2.5 -> -2.
  for (const Case c : {Case{1, 1}, Case{-1, 0}, Case{3, 2}, Case{-3, -1}, Case{2, 1}, Case{-2, -1},
                       Case{0, 0}, Case{5, 3}, Case{-5, -2}}) {
    const auto rounded = fontUnitsToPixelsRounded(c.units, u2, px1);
    check(rounded && *rounded == c.expected, "rounded half up: " + std::to_string(c.units) + "/2");
  }
  // 1 unit at 16 / 2048 = 0.0078125 -> 0; 64 units -> 0.5 -> 1; 63 -> 0.4921875 -> 0.
  auto q = fontUnitsToPixelsRounded(1, u2048, px16);
  check(q && *q == 0, "below one half rounds down");
  q = fontUnitsToPixelsRounded(64, u2048, px16);
  check(q && *q == 1, "exactly one half rounds up");
  q = fontUnitsToPixelsRounded(63, u2048, px16);
  check(q && *q == 0, "just below one half rounds down");
  q = fontUnitsToPixelsRounded(-64, u2048, px16);
  check(q && *q == 0, "minus one half rounds up to 0");
  q = fontUnitsToPixelsRounded(-65, u2048, px16);
  check(q && *q == -1, "just below minus one half rounds to -1");
  q = fontUnitsToPixelsRounded(800, FontUnits{1000}, FontScale{20.0F});
  check(q && *q == 16, "ascender 800/1000 at 20 px = 16");
  q = fontUnitsToPixelsRounded(std::numeric_limits<std::int32_t>::max(), FontUnits{1}, px1);
  check(q && *q == std::numeric_limits<std::int32_t>::max(),
        "int32 maximum round-trips at scale 1");
  q = fontUnitsToPixelsRounded(std::numeric_limits<std::int32_t>::min(), FontUnits{1}, px1);
  check(q && *q == std::numeric_limits<std::int32_t>::min(),
        "int32 minimum round-trips at scale 1");
  check(hasError(fontUnitsToPixelsRounded(std::numeric_limits<std::int32_t>::max(), FontUnits{1},
                                          FontScale{2.0F}),
                 FontError::size_overflow),
        "rounded result above int32");
  check(hasError(fontUnitsToPixelsRounded(std::numeric_limits<std::int32_t>::min(), FontUnits{1},
                                          FontScale{2.0F}),
                 FontError::size_overflow),
        "rounded result below int32");
  check(hasError(fontUnitsToPixelsRounded(std::numeric_limits<std::int32_t>::max(), FontUnits{1},
                                          FontScale{std::numeric_limits<float>::max()}),
                 FontError::size_overflow),
        "result beyond 2^32 is refused before the cast");
  check(hasError(fontUnitsToPixelsRounded(1, FontUnits{0}, px1), FontError::zero_units_per_em),
        "rounded: zero units per em");
  check(hasError(fontUnitsToPixelsRounded(1, u2, FontScale{-1.0F}), FontError::invalid_scale),
        "rounded: invalid scale");
}

FontSet makeSet() {
  FontSet set;
  set.faces = {makeFace(1, {{0x20, 0x7E}}), makeFace(2, {{0x3040, 0x309F}}),
               makeFace(3, {{0x20, 0x7E}, {0x4E00, 0x9FFF}})};
  set.fallback_chain = {{2}, {3}};
  return set;
}

void fontSet() {
  FontSet set = makeSet();
  check(validate(set, kLimits).has_value(), "the base set is valid");
  check(validate(FontSet{}, kLimits).has_value(), "an empty set is valid");
  check(set.find({2}) != nullptr && set.find({2})->id == FontId{2}, "find an existing face");
  check(set.find({4}) == nullptr && set.find({}) == nullptr, "find an unknown id and id 0");

  FontSet s = set;
  s.faces[1].id = {1};
  failsWith(validate(s, kLimits), FontError::invalid_font_id, "faces[1].id 1 repeats faces[0]",
            "duplicate face id");
  s = set;
  s.faces[2].id = {};
  failsWith(validate(s, kLimits), FontError::invalid_font_id, "face.id", "face id 0 in a set");
  s = set;
  s.faces[2].units.units_per_em = 0;
  failsWith(validate(s, kLimits), FontError::zero_units_per_em, "font 3",
            "an invalid face fails the set");

  FontLimits two = kLimits;
  two.max_faces = 2;
  failsWith(validate(set, two), FontError::limit_exceeded, "faces", "more faces than the limit");
  two.max_faces = 3;
  check(validate(set, two).has_value(), "faces at the limit are valid");

  s = set;
  s.fallback_chain = {{2}, {2}};
  failsWith(validate(s, kLimits), FontError::invalid_fallback_chain,
            "fallback_chain[1] (2) repeats fallback_chain[0]", "duplicate chain entry");
  s.fallback_chain = {{2}, {3}, {2}};
  failsWith(validate(s, kLimits), FontError::invalid_fallback_chain, "fallback_chain[2]",
            "a chain that returns to an earlier entry (a cycle) is a duplicate");
  s.fallback_chain = {{1}, {2}, {3}, {1}};
  failsWith(validate(s, kLimits), FontError::invalid_fallback_chain, "fallback_chain[3]",
            "a chain that names the first face again (self-reference)");
  s.fallback_chain = {{9}};
  failsWith(validate(s, kLimits), FontError::invalid_fallback_chain, "fallback_chain[0] (9)",
            "unknown chain entry");
  s.fallback_chain = {{2}, {}};
  failsWith(validate(s, kLimits), FontError::invalid_fallback_chain,
            "fallback_chain[1] is the invalid id 0", "chain entry 0");
  s.fallback_chain = {{3}, {1}, {2}};
  check(validate(s, kLimits).has_value(), "a chain may list every face once, in any order");
  s.fallback_chain = {{1}};
  check(validate(s, kLimits).has_value(), "a chain may name a face that is also requested");

  // Copies are independent plain data.
  FontSet copy = set;
  copy.faces[0].family = "Other";
  check(set.faces[0].family == "Test" && copy.faces[0].family == "Other",
        "FontSet copies are deep");
}

void fontSourceAndFace() {
  const std::vector<std::byte> bytes(8, std::byte{0});
  FontSource source{makeSourceIdentity("fonts/a.ttc"), bytes, 2, FontContainer::ttc};
  check(source.bytes.size() == 8 && source.bytes.data() == bytes.data(),
        "FontSource borrows the bytes");
  check(source.identity.name == "fonts/a.ttc" && source.identity.base == "fonts/",
        "FontSource identity");
  check(FontSource{}.container == FontContainer::unknown && FontSource{}.face_index == 0 &&
            FontSource{}.bytes.empty(),
        "default FontSource");
  FontFace face = makeFace(1, {});
  FontFace copy = face;
  copy.family = "Changed";
  check(copy.id == face.id && copy.units == face.units && copy.metrics == face.metrics &&
            copy.coverage == face.coverage,
        "FontFace is copyable data");
  check(face.family == "Test" && copy.family == "Changed", "FontFace copies are independent");
  static_assert(!std::is_pointer_v<decltype(FontFace::family)>);
  static_assert(FontFlags{} == FontFlags{});
  check(!FontFlags{}.scalable && !FontFlags{}.color && !FontFlags{}.variable &&
            !FontFlags{}.vertical,
        "flags default to false");
}

void selection() {
  const FontSet set = makeSet();

  // Requested covers: it wins even though the chain also covers.
  auto r = selectFallbackByCoverage(0x41, {1}, set);
  check(r && *r == FontId{1}, "the requested face is used when it covers");
  r = selectFallbackByCoverage(0x41, {3}, set);
  check(r && *r == FontId{3}, "the requested face is used when it covers (id 3)");
  // Requested lacks it: the chain is walked in order.
  r = selectFallbackByCoverage(0x3042, {1}, set);
  check(r && *r == FontId{2}, "the first chain face that covers is chosen");
  r = selectFallbackByCoverage(0x4E2D, {1}, set);
  check(r && *r == FontId{3}, "chain order: the second chain face covers");
  // Both chain faces cover 0x41; chain order decides when the requested face does not.
  FontSet reordered = set;
  reordered.faces[0].coverage.ranges = {};
  reordered.fallback_chain = {{3}, {2}};
  r = selectFallbackByCoverage(0x41, {1}, reordered);
  check(r && *r == FontId{3}, "the chain order is the policy");
  // Nothing covers it.
  auto none = selectFallbackByCoverage(0x1F600, {1}, set);
  check(hasError(none, FontError::no_font_covers_codepoint), "no face covers an emoji");
  check(none.error().detail().find("U+1F600") != std::string::npos,
        "the message names the code point");
  none = selectFallbackByCoverage(0x41, {1}, FontSet{{makeFace(1, {})}, {}});
  check(hasError(none, FontError::no_font_covers_codepoint) &&
            none.error().detail().find("U+0041") != std::string::npos,
        "no chain and no coverage");
  // Unknown requested id.
  check(hasError(selectFallbackByCoverage(0x41, {7}, set), FontError::invalid_font_id),
        "unknown requested id");
  check(hasError(selectFallbackByCoverage(0x41, {}, set), FontError::invalid_font_id),
        "requested id 0");
  // An unknown chain entry is skipped (the set is not validated here).
  FontSet dangling = set;
  dangling.faces[0].coverage.ranges = {};
  dangling.fallback_chain = {{9}, {2}};
  r = selectFallbackByCoverage(0x3042, {1}, dangling);
  check(r && *r == FontId{2}, "an unknown chain entry is skipped");
}

struct CountingSelector {
  mutable int calls = 0;
  FontId answer{};
  char32_t last_codepoint = 0;
  FontId last_requested{};
  std::size_t last_faces = 0;
  terreate::Result<FontId> operator()(char32_t codepoint, FontId requested, const FontSet &set) {
    ++calls;
    last_codepoint = codepoint;
    last_requested = requested;
    last_faces = set.faces.size();
    return answer;
  }
};

template <typename T>
concept Bindable = requires(T &&t) { FallbackSelector::bind(std::forward<T>(t)); };

struct ConstSelector {
  terreate::Result<FontId> operator()(char32_t, FontId, const FontSet &) const {
    return FontId{42};
  }
};

void selector() {
  const FontSet set = makeSet();
  const FallbackSelector unbound;
  check(!unbound, "a default selector is unbound");
  check(hasError(unbound.select(0x41, {1}, set), FontError::selector_not_bound),
        "unbound selector -> named error");
  check(unbound.select(0x41, {1}, set).error().detail().find("no callable") != std::string::npos,
        "the unbound error says what is missing");

  CountingSelector counting;
  counting.answer = {3};
  const auto bound = FallbackSelector::bind(counting);
  check(static_cast<bool>(bound), "a bound selector is true");
  const auto answer = bound.select(0x3042, {1}, set);
  check(answer && *answer == FontId{3}, "the bound callable's answer is returned");
  check(counting.calls == 1 && counting.last_codepoint == 0x3042 &&
            counting.last_requested == FontId{1} && counting.last_faces == 3,
        "the callable receives the code point, requested id and the set");

  // The selector is a copyable, non-owning value over the same callable.
  const FallbackSelector copy = bound;
  const auto viaCopy = copy.select(0x41, {2}, set);
  check(viaCopy.has_value() && counting.calls == 2 && counting.last_requested == FontId{2},
        "a copy calls the same callable");

  // The answer is returned as produced, even an id outside the set.
  counting.answer = {99};
  const auto outside = bound.select(0x41, {1}, set);
  check(outside && *outside == FontId{99},
        "the selector does not check the answer against the set");

  // A callable's error is returned unchanged.
  auto failing = [](char32_t, FontId, const FontSet &) -> terreate::Result<FontId> {
    return std::unexpected(
        terreate::Error{make_error_code(FontError::no_font_covers_codepoint), "app", "none"});
  };
  const auto failed = FallbackSelector::bind(failing).select(0x41, {1}, set);
  check(hasError(failed, FontError::no_font_covers_codepoint) && failed.error().detail() == "none",
        "an application error passes through unchanged");

  // An object with a const call operator binds as a non-const lvalue (a const object or a
  // temporary is refused at compile time, see the Bindable checks below).
  ConstSelector constant;
  const auto fixed = FallbackSelector::bind(constant).select(0x41, {1}, set);
  check(fixed && *fixed == FontId{42}, "an object with a const call operator binds");

  // The reference policy can be wrapped as an application selector.
  auto byCoverage = [](char32_t cp, FontId requested, const FontSet &s) {
    return selectFallbackByCoverage(cp, requested, s);
  };
  const auto reference = FallbackSelector::bind(byCoverage).select(0x3042, {1}, set);
  check(reference && *reference == FontId{2}, "selectFallbackByCoverage binds as a selector");

  static_assert(std::is_trivially_copyable_v<FallbackSelector>, "selector is a cheap view");
  static_assert(Bindable<ConstSelector &>, "a non-const lvalue binds");
  static_assert(!Bindable<ConstSelector>, "a temporary cannot be bound");
  static_assert(!Bindable<const ConstSelector &>, "a const object cannot be bound");
}

void limitsAreExplicit() {
  const FontLimits value{};
  const FontLimits defaults = defaultFontLimits();
  check(value.max_faces == defaults.max_faces &&
            value.max_glyphs_per_face == defaults.max_glyphs_per_face &&
            value.max_coverage_ranges == defaults.max_coverage_ranges,
        "defaultFontLimits is the value-initialized struct");
  check(defaults.max_faces == 256 && defaults.max_glyphs_per_face == 65536 &&
            defaults.max_coverage_ranges == 65536,
        "documented default numbers");
  // A limit of 0 allows none of the thing.
  FontLimits none = defaults;
  none.max_faces = 0;
  FontSet one;
  one.faces = {makeFace(1, {})};
  check(hasError(validate(one, none), FontError::limit_exceeded), "limit 0 allows no face");
}

} // namespace

int main() {
  identities();
  errorCategory();
  coverage();
  metricsAndUnits();
  glyphMetrics();
  scaleAndConversion();
  fontSet();
  fontSourceAndFace();
  selection();
  selector();
  limitsAreExplicit();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: font=PASS\n", test_name);
  return EXIT_SUCCESS;
}
