// #301 part 3: placeShaped, the glue from an asset::ShapeResult (font units) to GlyphPlacement
// values (pixels). CPU only: no Vulkan, no font file, no FreeType. The ShapeResults and FontSets
// are built by hand with values that are exact in binary floating point, so every expected number
// below was computed by hand from the rules of shaped_placement.hpp:
//
//   px(v) = v * em / units_per_em (binary64), the pen of a run an exact int64 count of font units,
//   x = run_x + px(pen) + px(x_offset), y = origin_y + px(y_offset), run_x of the next run =
//   run_x + px(the run's advance), one rounding to float; round_pen_to_pixel is floor(v + 0.5).
#include <terreate/asset/font.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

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
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;

const char *test_name = "integration.asset_graphics.shaped_placement";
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

asset::FontFace face(asset::FontId id, asset::FontUnits units) {
  asset::FontFace font;
  font.id = id;
  font.units = units;
  font.metrics.ascender = 800;
  font.metrics.descender = -200;
  font.glyph_count = 100;
  return font;
}

// Font 1 has 1000 units per em, font 2 has 2048.
asset::FontSet makeSet() {
  asset::FontSet set;
  set.faces.push_back(face(asset::FontId{1}, asset::FontUnits{1000}));
  set.faces.push_back(face(asset::FontId{2}, asset::FontUnits{2048}));
  set.fallback_chain = {asset::FontId{2}};
  return set;
}

struct GlyphSpec {
  std::uint32_t font;
  std::uint32_t id;
  std::int32_t advance;
  std::int32_t x_offset = 0;
  std::int32_t y_offset = 0;
};

asset::ShapedGlyph glyph(const GlyphSpec &spec) {
  asset::ShapedGlyph shaped;
  shaped.glyph = {asset::FontId{spec.font}, asset::GlyphId{spec.id}};
  shaped.x_advance = spec.advance;
  shaped.x_offset = spec.x_offset;
  shaped.y_offset = spec.y_offset;
  return shaped;
}

struct RunSpec {
  std::uint32_t font;
  std::uint16_t units;
  std::uint32_t begin;
  std::uint32_t end;
};

asset::ShapedRun run(const RunSpec &spec) {
  asset::ShapedRun shaped;
  shaped.font = asset::FontId{spec.font};
  shaped.units = asset::FontUnits{spec.units};
  shaped.glyph_begin = spec.begin;
  shaped.glyph_end = spec.end;
  shaped.text_begin = spec.begin;
  shaped.text_end = spec.end;
  return shaped;
}

// Two runs of different units per em: A B C in font 1 (1000), D E in font 2 (2048).
asset::ShapeResult twoRuns() {
  asset::ShapeResult result;
  result.glyphs = {glyph({1, 11, 500}), glyph({1, 12, 250, 50, 100}), glyph({1, 13, 1000}),
                   glyph({2, 21, 1024, 128, -512}), glyph({2, 22, 2048})};
  result.runs = {run({1, 1000, 0, 3}), run({2, 2048, 3, 5})};
  return result;
}

const ag::PlaceOptions &sample(ag::PenRounding rounding) {
  static const ag::PlaceOptions none(ag::PenOrigin{10.5F, 100.0F}, 20.0F, kColor,
                                     ag::PenRounding::none);
  static const ag::PlaceOptions rounded(ag::PenOrigin{10.5F, 100.0F}, 20.0F, kColor,
                                        ag::PenRounding::round_pen_to_pixel);
  return rounding == ag::PenRounding::none ? none : rounded;
}

struct Expected {
  std::uint32_t font;
  std::uint32_t id;
  float x;
  float y;
};

bool at(const ag::GlyphPlacement &p, const Expected &e) {
  return p.glyph == asset::GlyphKey{asset::FontId{e.font}, asset::GlyphId{e.id}} && p.x == e.x &&
         p.y == e.y && p.em_pixels == 20.0F && p.color == kColor;
}

// ---- The maths: two runs with different units per em -----------------------------------------
//
// em 20, origin (10.5, 100). Run 1 (1000 units): px(500) = 10, px(50) = 1, px(100) = 2, so
//   A (10.5, 100), B (10.5 + 10 + 1, 100 + 2) = (21.5, 102), C (10.5 + 15, 100) = (25.5, 100);
//   the run advance is 1750 units = 35 px, so run 2 starts at 10.5 + 35 = 45.5.
// Run 2 (2048 units): px(128) = 1.25, px(-512) = -5, px(1024) = 10, so
//   D (45.5 + 1.25, 100 - 5) = (46.75, 95), E (45.5 + 10, 100) = (55.5, 100).
void twoRunMaths() {
  std::vector<ag::GlyphPlacement> out;
  const auto done = ag::placeShaped(twoRuns(), makeSet(), sample(ag::PenRounding::none), out);
  if (!check(done.has_value() && out.size() == 5, "two runs place five glyphs"))
    return;
  check(at(out[0], {1, 11, 10.5F, 100.0F}), "A at the origin");
  check(at(out[1], {1, 12, 21.5F, 102.0F}), "B: pen 500 units plus the offset (50, 100)");
  check(at(out[2], {1, 13, 25.5F, 100.0F}), "C: pen 750 units");
  check(at(out[3], {2, 21, 46.75F, 95.0F}),
        "D: the second run starts at 45.5 and uses ITS 2048 units for the offset (128, -512)");
  check(at(out[4], {2, 22, 55.5F, 100.0F}), "E: 1024 units of 2048 are half an em, 10 px");
}

void roundingMode() {
  std::vector<ag::GlyphPlacement> out;
  const auto done =
      ag::placeShaped(twoRuns(), makeSet(), sample(ag::PenRounding::round_pen_to_pixel), out);
  if (!check(done.has_value() && out.size() == 5, "rounded: five glyphs"))
    return;
  // Half up: 10.5 -> 11, 21.5 -> 22, 25.5 -> 26, 46.75 -> 47, 55.5 -> 56; y 102 stays.
  check(at(out[0], {1, 11, 11.0F, 100.0F}), "rounded A: 10.5 -> 11");
  check(at(out[1], {1, 12, 22.0F, 102.0F}), "rounded B: 21.5 -> 22");
  check(at(out[2], {1, 13, 26.0F, 100.0F}), "rounded C: 25.5 -> 26");
  check(at(out[3], {2, 21, 47.0F, 95.0F}), "rounded D: 46.75 -> 47");
  check(at(out[4], {2, 22, 56.0F, 100.0F}), "rounded E: 55.5 -> 56");
  // The pen is not rounded: E is at 45.5 + 10 of the EXACT pen, not at a rounded run start.
  // Half up on both sides of zero and on y.
  asset::ShapeResult one;
  one.glyphs = {glyph({1, 5, 0})};
  one.runs = {run({1, 1000, 0, 1})};
  const std::array<std::array<float, 4>, 6> cases{{{-0.5F, 0.0F, 0.0F, 0.0F},
                                                   {-1.5F, -1.5F, -1.0F, -1.0F},
                                                   {2.5F, 2.5F, 3.0F, 3.0F},
                                                   {2.4999F, 2.4999F, 2.0F, 2.0F},
                                                   {-0.4999F, 7.5F, -0.0F, 8.0F},
                                                   {0.0F, 0.5F, 0.0F, 1.0F}}};
  for (const auto &c : cases) {
    std::vector<ag::GlyphPlacement> single;
    const ag::PlaceOptions options(ag::PenOrigin{c[0], c[1]}, 16.0F, kColor,
                                   ag::PenRounding::round_pen_to_pixel);
    const auto placed = ag::placeShaped(one, makeSet(), options, single);
    if (check(placed.has_value() && single.size() == 1, "one glyph rounds"))
      check(single[0].x == c[2] && single[0].y == c[3],
            "half up: (" + std::to_string(c[0]) + ", " + std::to_string(c[1]) + ") -> (" +
                std::to_string(single[0].x) + ", " + std::to_string(single[0].y) + ")");
  }
}

// ---- Identity, flags, empty results, empty runs, appending ------------------------------------
void identityAndAppend() {
  asset::ShapeResult shaped = twoRuns();
  shaped.glyphs[0].flags = asset::ShapedGlyphFlags::notdef;
  shaped.glyphs[0].glyph.glyph = asset::GlyphId{0};
  std::vector<ag::GlyphPlacement> out;
  ag::GlyphPlacement sentinel;
  sentinel.glyph = {asset::FontId{9}, asset::GlyphId{9}};
  sentinel.x = 1.0F;
  out.push_back(sentinel);
  const auto done = ag::placeShaped(shaped, makeSet(), sample(ag::PenRounding::none), out);
  if (!check(done.has_value() && out.size() == 6, "placements are APPENDED to the vector"))
    return;
  check(out[0].glyph == sentinel.glyph && out[0].x == 1.0F, "the existing content is kept");
  check(at(out[1], {1, 0, 10.5F, 100.0F}), "a notdef glyph is placed like any other (glyph 0)");
  check(out[4].glyph.font == asset::FontId{2},
        "the fallback face's FontId is the placement's: the identity contract");
  check(out[1].em_pixels == 20.0F && out[1].color == kColor, "size and colour come from options");
  std::vector<ag::GlyphPlacement> again;
  const auto repeat = ag::placeShaped(shaped, makeSet(), sample(ag::PenRounding::none), again);
  check(repeat.has_value() && again.size() == 5 &&
            std::memcmp(again.data(), out.data() + 1, again.size() * sizeof(ag::GlyphPlacement)) ==
                0,
        "the same input gives the same bytes");

  asset::ShapeResult empty;
  std::vector<ag::GlyphPlacement> nothing;
  const auto none = ag::placeShaped(empty, makeSet(), sample(ag::PenRounding::none), nothing);
  check(none.has_value() && nothing.empty(), "an empty result appends nothing");
  asset::ShapeResult gap;
  gap.glyphs = {glyph({1, 1, 1000})};
  gap.runs = {run({1, 1000, 0, 0}), run({1, 1000, 0, 1})};
  const auto skipped = ag::placeShaped(gap, makeSet(), sample(ag::PenRounding::none), nothing);
  check(skipped.has_value() && nothing.size() == 1 && nothing[0].x == 10.5F,
        "a run without glyphs places nothing and does not move the pen");
}

// ---- Failures leave the vector as it was ------------------------------------------------------
template <typename E>
void failsWith(const asset::ShapeResult &shaped, const ag::PlaceOptions &options, E code,
               const std::string &what) {
  std::vector<ag::GlyphPlacement> out;
  ag::GlyphPlacement sentinel;
  sentinel.x = 3.0F;
  out.push_back(sentinel);
  out.push_back(sentinel);
  const auto result = ag::placeShaped(shaped, makeSet(), options, out);
  check(hasCode(result, code), what + ": the named error");
  check(out.size() == 2 && out[0].x == 3.0F && out[1].x == 3.0F,
        what + ": the vector is unchanged");
}

void failures_() {
  const ag::PlaceOptions &ok = sample(ag::PenRounding::none);
  asset::ShapeResult unknown = twoRuns();
  unknown.runs[1].font = asset::FontId{9};
  failsWith(unknown, ok, asset::TextShapeError::unknown_font, "a run of a font outside the set");

  // The failure is found AFTER the first run was written: the first run is rolled back.
  asset::ShapeResult late = twoRuns();
  late.glyphs[4].x_advance = -1;
  failsWith(late, ok, asset::TextShapeError::invalid_shape_result, "a negative advance, late");
  asset::ShapeResult vertical = twoRuns();
  vertical.glyphs[1].y_advance = 1;
  failsWith(vertical, ok, asset::TextShapeError::invalid_shape_result, "a y_advance");
  asset::ShapeResult other = twoRuns();
  other.glyphs[2].glyph.font = asset::FontId{2};
  failsWith(other, ok, asset::TextShapeError::invalid_shape_result,
            "a glyph of another font than its run");
  asset::ShapeResult units = twoRuns();
  units.runs[0].units = asset::FontUnits{1024};
  failsWith(units, ok, asset::TextShapeError::invalid_run, "run units different from the face");
  asset::ShapeResult zero = twoRuns();
  zero.runs[0].units = asset::FontUnits{0};
  failsWith(zero, ok, asset::TextShapeError::invalid_run, "zero units per em");
  asset::ShapeResult range = twoRuns();
  range.runs[1].glyph_end = 6;
  failsWith(range, ok, asset::TextShapeError::invalid_run, "a glyph range past the glyphs");

  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const auto bad = [&](const ag::PenOrigin &origin, float em, const std::string &what) {
    const ag::PlaceOptions options(origin, em, kColor, ag::PenRounding::none);
    failsWith(twoRuns(), options, ag::GlyphInstanceError::invalid_placement, what);
  };
  bad({nan, 0.0F}, 16.0F, "a NaN origin x");
  bad({0.0F, inf}, 16.0F, "an infinite origin y");
  bad({0.0F, 0.0F}, 0.0F, "em_pixels 0");
  bad({0.0F, 0.0F}, -4.0F, "a negative em_pixels");
  bad({0.0F, 0.0F}, nan, "a NaN em_pixels");
  const ag::PlaceOptions no_rounding(ag::PenOrigin{0.0F, 0.0F}, 16.0F, kColor,
                                     std::bit_cast<ag::PenRounding>(std::uint8_t{0}));
  failsWith(twoRuns(), no_rounding, ag::GlyphInstanceError::invalid_options,
            "a zero rounding value");

  // 2 units of 1 per em at 3e38 px per em is 6e38 px: not a float.
  asset::FontSet huge_set;
  huge_set.faces.push_back(face(asset::FontId{1}, asset::FontUnits{1}));
  asset::ShapeResult huge;
  huge.glyphs = {glyph({1, 1, 1}), glyph({1, 2, 1}), glyph({1, 3, 1})};
  huge.runs = {run({1, 1, 0, 3})};
  std::vector<ag::GlyphPlacement> out(1);
  const ag::PlaceOptions big(ag::PenOrigin{0.0F, 0.0F}, 3.0e38F, kColor, ag::PenRounding::none);
  const auto overflow = ag::placeShaped(huge, huge_set, big, out);
  check(hasCode(overflow, ag::GlyphInstanceError::size_overflow) && out.size() == 1,
        "a position beyond the float range: size_overflow, vector unchanged");
}

// ---- Exactness: no accumulated float error ----------------------------------------------------
void largePen() {
  constexpr std::uint32_t count = 100000;
  asset::FontSet set;
  set.faces.push_back(face(asset::FontId{1}, asset::FontUnits{1000}));
  asset::ShapeResult shaped;
  shaped.glyphs.reserve(count);
  for (std::uint32_t i = 0; i < count; ++i)
    shaped.glyphs.push_back(glyph({1, 1, 1}));
  shaped.runs = {run({1, 1000, 0, count})};
  std::vector<ag::GlyphPlacement> out;
  const ag::PlaceOptions options(ag::PenOrigin{0.0F, 0.0F}, 16.0F, kColor, ag::PenRounding::none);
  const auto done = ag::placeShaped(shaped, set, options, out);
  if (!check(done.has_value() && out.size() == count, "100000 glyphs place"))
    return;
  bool exact = true;
  for (std::uint32_t i = 0; i < count; ++i) {
    // Each pen is the exact integer i converted ONCE: i * 16 / 1000 in binary64, then one float.
    const double units = static_cast<double>(i);
    exact = exact && out[i].x == static_cast<float>(units * 16.0 / 1000.0);
  }
  check(exact, "every glyph x is the correctly rounded value of its exact pen");
  check(out.back().x == static_cast<float>(99999.0 * 16.0 / 1000.0), "the last glyph x");
  // The naive float accumulation drifts visibly: the point of keeping the pen in integer units.
  float naive = 0.0F;
  for (std::uint32_t i = 0; i + 1 < count; ++i)
    naive += 1.0F * 16.0F / 1000.0F;
  check(std::fabs(naive - out.back().x) > 0.01F, "a float running sum would be off (sanity)");
}

// ---- Determinism: a golden hash of the bytes of a placement vector ----------------------------
std::uint64_t fnv1a(const std::vector<ag::GlyphPlacement> &placements) {
  std::uint64_t hash = 14695981039346656037ULL;
  const auto add = [&](const void *data, std::size_t size) {
    const auto *bytes = static_cast<const unsigned char *>(data);
    for (std::size_t i = 0; i < size; ++i) {
      hash ^= bytes[i];
      hash *= 1099511628211ULL;
    }
  };
  for (const ag::GlyphPlacement &p : placements) {
    add(&p.glyph.font.value, sizeof p.glyph.font.value);
    add(&p.glyph.glyph.value, sizeof p.glyph.glyph.value);
    add(&p.x, sizeof p.x);
    add(&p.y, sizeof p.y);
    add(&p.em_pixels, sizeof p.em_pixels);
    add(p.color.data(), p.color.size());
  }
  return hash;
}

// A text-like mix that is NOT exact in binary: 1000 and 2048 units per em, em 17.3, offsets,
// both rounding modes. The value was captured under the Nix GCC build and must be the same under
// the Debian GCC build (and under any IEEE-754 binary64 build without fused multiply-add or
// reassociation).
std::vector<ag::GlyphPlacement> goldenPlacements() {
  asset::ShapeResult shaped;
  for (std::uint32_t i = 0; i < 64; ++i) {
    const std::uint32_t font = (i / 8) % 2 == 0 ? 1U : 2U;
    shaped.glyphs.push_back(glyph({font, i + 1U, 300 + static_cast<std::int32_t>(i * 37U),
                                   static_cast<std::int32_t>(i % 5U) * 11 - 20,
                                   static_cast<std::int32_t>(i % 7U) * 13 - 30}));
  }
  for (std::uint32_t r = 0; r < 8; ++r)
    shaped.runs.push_back(r % 2 == 0 ? run({1, 1000, r * 8, (r * 8) + 8})
                                     : run({2, 2048, r * 8, (r * 8) + 8}));
  std::vector<ag::GlyphPlacement> out;
  const ag::PlaceOptions free_pen(ag::PenOrigin{3.3F, 41.7F}, 17.3F, kColor, ag::PenRounding::none);
  const ag::PlaceOptions snapped(ag::PenOrigin{3.3F, 41.7F}, 17.3F, kColor,
                                 ag::PenRounding::round_pen_to_pixel);
  const asset::FontSet set = makeSet();
  if (!ag::placeShaped(shaped, set, free_pen, out) || !ag::placeShaped(shaped, set, snapped, out))
    out.clear();
  return out;
}

constexpr std::uint64_t kGoldenHash = 0xb6c71a63276ab04eULL;

void golden() {
  const auto placements = goldenPlacements();
  const std::uint64_t hash = fnv1a(placements);
  std::printf("%s: golden-hash=0x%016llx glyphs=%zu\n", test_name,
              static_cast<unsigned long long>(hash), placements.size());
  check(placements.size() == 128, "the golden input places 128 glyphs");
  check(hash == kGoldenHash, "the golden hash of the placement bytes");
}

} // namespace

int main() {
  twoRunMaths();
  roundingMode();
  identityAndAppend();
  failures_();
  largePen();
  golden();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: shaped_placement=PASS\n", test_name);
  return EXIT_SUCCESS;
}
