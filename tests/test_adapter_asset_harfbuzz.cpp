// #301 part 5: the HarfBuzz Adapter, a ShaperView over HarfBuzz. CPU-only: it links the Adapter
// (and so Asset) alone, with no Vulkan, no Graphics and no file system. The fonts are the fixtures
// of tests/font_fixture_builder.hpp (a TrueType font, an OpenType/CFF font and a collection) plus
// the small GPOS/GSUB/cmap tables of tests/font_layout_fixture.hpp (a kerning pair, a ligature, a
// raised glyph and the Arabic joining forms of one letter), built at test time. The Adapter's
// public header does not include HarfBuzz, so this test does not either. Every number below was
// computed by hand from the fixture tables and the contract of docs/architecture/asset.md; the
// golden hashes at the end pin the full output of the HarfBuzz release logged by the test.
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "font_fixture_builder.hpp"
#include "font_layout_fixture.hpp"

namespace {
namespace asset = terreate::asset;
namespace hbz = terreate::adapter::asset_harfbuzz;
namespace fx = terreate::tests::fontfixture;
namespace lay = terreate::tests::fontfixture::layout;

const char *test_name = "adapter.asset_harfbuzz";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename E> bool failedWith(const terreate::Result<T> &result, E code) {
  return !result.has_value() && result.error().code() == make_error_code(code);
}

template <typename T, typename E>
bool expectError(const terreate::Result<T> &result, E code, const std::string &what) {
  if (!check(!result.has_value(), what + ": unexpectedly succeeded")) {
    return false;
  }
  if (result.error().code() != make_error_code(code)) {
    check(false, what + ": got " + std::string(result.error().code().category().name()) + " " +
                     result.error().code().message() + " (" + result.error().detail() + ")");
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------
// Fonts

constexpr std::uint32_t kTtf = 1;      // TrueType, kern + liga + ss01, 10 glyphs
constexpr std::uint32_t kCff = 2;      // OpenType/CFF, the same tables, 9 glyphs
constexpr std::uint32_t kArabic = 3;   // TrueType, the Arabic joining forms of U+0628
constexpr std::uint32_t kPlainTtf = 4; // TrueType without layout tables, 7 glyphs
constexpr std::uint32_t kPlainCff = 5; // OpenType/CFF without layout tables, 9 glyphs
constexpr std::uint32_t kNoSpace = 6;  // TrueType whose cmap has no space and no ZWJ

constexpr std::int32_t kAdvanceLetter = fx::advance_letter; // 1024
constexpr std::int32_t kAdvanceSpace = fx::advance_space;   // 512
constexpr std::int32_t kAdvanceCffF = fx::cff::advance_f;   // 1408

fx::Bytes ttfLayout() {
  return lay::withTables(fx::build({.extra_outline_glyphs = true}), lay::kernAndLigatureTables());
}
fx::Bytes cffLayout() { return lay::withTables(fx::buildCff(), lay::kernAndLigatureTables()); }
fx::Bytes arabicFont() {
  return lay::withTables(fx::build({.extra_outline_glyphs = true}), lay::arabicTables());
}
fx::Bytes noSpaceFont() {
  return lay::withTables(fx::build(),
                         {{"cmap", lay::buildCmap4({{fx::codepoint_a, fx::glyph_a}})}});
}

asset::FontSource sourceOf(const fx::Bytes &bytes, std::uint32_t face_index = 0,
                           asset::FontContainer container = asset::FontContainer::unknown) {
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity("fixture.ttf");
  source.bytes = fx::view(bytes);
  source.face_index = face_index;
  source.container = container;
  return source;
}

hbz::FaceOptions faceOptions(std::uint32_t id) {
  hbz::FaceOptions options;
  options.id = asset::FontId{id};
  return options;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
asset::FontFace faceOf(std::uint32_t id, std::uint32_t glyph_count,
                       std::vector<asset::CodepointRange> ranges) {
  asset::FontFace face;
  face.id = asset::FontId{id};
  face.units = asset::FontUnits{fx::units_per_em};
  face.metrics.ascender = fx::ascender;
  face.metrics.descender = fx::descender;
  face.metrics.line_gap = fx::line_gap;
  face.glyph_count = glyph_count;
  face.coverage.ranges = std::move(ranges);
  return face;
}

const std::vector<asset::CodepointRange> kAtoE{{0x20, 0x20}, {0x41, 0x45}};
const std::vector<asset::CodepointRange> kAtoG{{0x20, 0x20}, {0x41, 0x47}};

// All the fixture fonts in one shaper and one FontSet.
struct Env {
  fx::Bytes ttf = ttfLayout();
  fx::Bytes cff = cffLayout();
  fx::Bytes arabic = arabicFont();
  fx::Bytes plain_ttf = fx::build();
  fx::Bytes plain_cff = fx::buildCff();
  fx::Bytes no_space = noSpaceFont();
  hbz::HarfbuzzShaper shaper;
  asset::FontSet set;

  Env() : shaper(makeShaper()) {
    add(kTtf, ttf);
    add(kCff, cff);
    add(kArabic, arabic);
    add(kPlainTtf, plain_ttf);
    add(kPlainCff, plain_cff);
    add(kNoSpace, no_space);
    set.faces.push_back(faceOf(kTtf, 10, kAtoE));
    set.faces.push_back(faceOf(kCff, 9, kAtoG));
    auto arabic_ranges = kAtoE;
    arabic_ranges.push_back({0x628, 0x628});
    set.faces.push_back(faceOf(kArabic, 10, arabic_ranges));
    set.faces.push_back(faceOf(kPlainTtf, 7, kAtoE));
    set.faces.push_back(faceOf(kPlainCff, 9, kAtoG));
    set.faces.push_back(faceOf(kNoSpace, 7, {{0x41, 0x41}}));
  }

  static hbz::HarfbuzzShaper makeShaper() {
    auto shaper = hbz::HarfbuzzShaper::create();
    if (!shaper) {
      std::fprintf(stderr, "%s: assertion=FAIL: create failed\n", test_name);
      std::exit(1);
    }
    return std::move(*shaper);
  }

  void add(std::uint32_t id, const fx::Bytes &bytes) {
    const auto added = shaper.addFace(sourceOf(bytes), faceOptions(id));
    if (!added) {
      std::fprintf(stderr, "%s: assertion=FAIL: addFace %u failed: %s\n", test_name, id,
                   added.error().code().message().c_str());
      std::exit(1);
    }
  }
};

struct CoverageSelector {
  terreate::Result<asset::FontId> operator()(char32_t codepoint, asset::FontId requested,
                                             const asset::FontSet &fonts) {
    return asset::selectFallbackByCoverage(codepoint, requested, fonts);
  }
};

asset::ScriptTag script(std::string_view tag) {
  const auto made = asset::makeScriptTag(tag);
  return made ? *made : asset::ScriptTag{};
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
asset::ShapeFeature feature(const char (&tag)[5], std::uint32_t value, std::uint32_t start,
                            std::uint32_t end) {
  asset::ShapeFeature out;
  std::copy_n(tag, 4, out.tag.begin());
  out.value = value;
  out.start = start;
  out.end = end;
  return out;
}

struct Options {
  asset::Direction direction = asset::Direction::ltr;
  asset::ScriptTag script_tag = asset::kScriptLatn;
  std::string_view language{};
  std::vector<asset::ShapeFeature> features{};
  asset::MissingCoverage missing = asset::MissingCoverage::notdef;
};

terreate::Result<asset::ShapeResult> shapeWith(Env &env, std::string_view text, std::uint32_t font,
                                               const Options &options = {}) {
  const auto language = asset::makeLanguageTag(options.language, asset::defaultShapeLimits());
  if (!language) {
    return std::unexpected(language.error());
  }
  const asset::ShapeRequest request(text, asset::FontId{font}, options.direction,
                                    options.script_tag, *language, options.features,
                                    asset::Utf8Policy::error, options.missing);
  CoverageSelector selector;
  return asset::shapeText(request, env.set, asset::FallbackSelector::bind(selector),
                          asset::ShaperView::bind(env.shaper), hbz::HarfbuzzShaper::capabilities(),
                          asset::defaultShapeLimits());
}

// The glyph ids of a result, run after run.
std::vector<std::uint32_t> glyphIds(const asset::ShapeResult &result) {
  std::vector<std::uint32_t> ids;
  ids.reserve(result.glyphs.size());
  for (const asset::ShapedGlyph &glyph : result.glyphs) {
    ids.push_back(glyph.glyph.glyph.value);
  }
  return ids;
}
std::vector<std::int32_t> advances(const asset::ShapeResult &result) {
  std::vector<std::int32_t> out;
  out.reserve(result.glyphs.size());
  for (const asset::ShapedGlyph &glyph : result.glyphs) {
    out.push_back(glyph.x_advance);
  }
  return out;
}
std::vector<std::uint32_t> clusters(const asset::ShapeResult &result) {
  std::vector<std::uint32_t> out;
  out.reserve(result.glyphs.size());
  for (const asset::ShapedGlyph &glyph : result.glyphs) {
    out.push_back(glyph.cluster);
  }
  return out;
}

using Ids = std::vector<std::uint32_t>;
using Advances = std::vector<std::int32_t>;

// ---------------------------------------------------------------------------------------------
// The reference shaper over the same fonts, for the equivalence tests

struct FixtureSource {
  terreate::Result<asset::GlyphId> glyphIndex(asset::FontId font, char32_t codepoint) {
    const bool cff = font.value == kPlainCff;
    const std::uint32_t last = cff ? fx::cff::codepoint_g : fx::codepoint_e;
    if (codepoint == fx::codepoint_space) {
      return asset::GlyphId{fx::glyph_space};
    }
    if (codepoint >= fx::codepoint_a && codepoint <= last) {
      return asset::GlyphId{static_cast<std::uint32_t>(codepoint - fx::codepoint_a + fx::glyph_a)};
    }
    return asset::GlyphId{0};
  }
  terreate::Result<std::int32_t> glyphAdvance(asset::FontId font, asset::GlyphId glyph) {
    if (font.value == kPlainCff) {
      return static_cast<std::int32_t>(fx::cff::glyph_advance_widths[glyph.value]);
    }
    return static_cast<std::int32_t>(fx::glyph_advance_widths[glyph.value]);
  }
};

// ---------------------------------------------------------------------------------------------

void testCapabilitiesAndBinding() {
  constexpr auto caps = hbz::HarfbuzzShaper::capabilities();
  static_assert(caps.kerning && caps.ligatures && caps.complex_scripts && caps.bidi &&
                !caps.script_itemize);
  static_assert(!std::is_copy_constructible_v<hbz::HarfbuzzShaper>);
  static_assert(std::is_nothrow_move_constructible_v<hbz::HarfbuzzShaper>);
  static_assert(std::is_nothrow_move_assignable_v<hbz::HarfbuzzShaper>);
  check(!asset::SimpleShaper::capabilities().complex_scripts, "the reference shaper differs");

  Env env;
  const asset::ShaperView view = asset::ShaperView::bind(env.shaper);
  check(static_cast<bool>(view), "a bound view");
  check(env.shaper.valid() && env.shaper.faceCount() == 6, "six faces were added");
}

// A text shaped without shapeText: the decoded code points and the run that covers all of them.
struct Direct {
  std::vector<asset::DecodedCodepoint> codepoints;
  asset::TextRun run;
};

Direct directOf(std::string_view text, std::uint32_t font) {
  Direct direct;
  const auto decoded = asset::decodeUtf8(text, asset::Utf8Policy::error, direct.codepoints,
                                         asset::defaultShapeLimits());
  check(decoded.has_value(), "decode the direct text");
  direct.run = asset::TextRun{asset::FontId{font}, 0, static_cast<std::uint32_t>(text.size()), 0,
                              static_cast<std::uint32_t>(direct.codepoints.size())};
  return direct;
}

asset::RunShapeHints latinHints() {
  return asset::RunShapeHints{asset::Direction::ltr, asset::kScriptLatn, {}, {}};
}

void testCreateAndMove() {
  hbz::HarfbuzzLimits zero_faces;
  zero_faces.max_faces = 0;
  expectError(hbz::HarfbuzzShaper::create(zero_faces), hbz::HarfbuzzError::invalid_option,
              "max_faces 0");
  hbz::HarfbuzzLimits zero_glyphs;
  zero_glyphs.max_run_glyphs = 0;
  expectError(hbz::HarfbuzzShaper::create(zero_glyphs), hbz::HarfbuzzError::invalid_option,
              "max_run_glyphs 0");
  check(hbz::defaultHarfbuzzLimits().max_faces == 64 &&
            hbz::defaultHarfbuzzLimits().max_run_glyphs == 262'144,
        "default limits");

  auto created = hbz::HarfbuzzShaper::create();
  if (!check(created.has_value(), "create")) {
    return;
  }
  hbz::HarfbuzzShaper first = std::move(*created);
  const fx::Bytes font = fx::build();
  check(first.addFace(sourceOf(font), faceOptions(1)).has_value(), "addFace");

  hbz::HarfbuzzShaper second = std::move(first);
  check(!first.valid() && second.valid(), // NOLINT(bugprone-use-after-move)
        "a shaper that was moved from is invalid");
  check(first.faceCount() == 0 && second.faceCount() == 1, "the faces moved");
  expectError(first.addFace(sourceOf(font), faceOptions(2)), hbz::HarfbuzzError::invalid_shaper,
              "addFace on a moved-from shaper");

  const Direct direct = directOf("A", 1);
  asset::ShapedRunOut out;
  out.glyphs.resize(1);
  expectError(first(direct.run, direct.codepoints, latinHints(), out),
              hbz::HarfbuzzError::invalid_shaper, "shaping with a moved-from shaper");
  check(out.glyphs.size() == 1, "a failed call leaves out.glyphs as it was");
  check(second(direct.run, direct.codepoints, latinHints(), out).has_value(),
        "the shaper that took over works");
  check(out.glyphs.size() == 2 && out.glyphs[1].glyph.glyph.value == fx::glyph_a &&
            out.glyphs[1].glyph.font.value == 1,
        "it appends to out.glyphs and names the run's font");

  first = std::move(second);                                        // move assignment
  check(first.valid() && !second.valid() && first.faceCount() == 1, // NOLINT
        "move assignment takes over");
}

void testAddFaceErrors() {
  auto created = hbz::HarfbuzzShaper::create();
  if (!check(created.has_value(), "create")) {
    return;
  }
  hbz::HarfbuzzShaper shaper = std::move(*created);
  const fx::Bytes ttf = fx::build();
  const fx::Bytes cff = fx::buildCff();
  const std::string where = "addFace: ";

  expectError(shaper.addFace(sourceOf(ttf), faceOptions(0)), hbz::HarfbuzzError::invalid_option,
              where + "id 0");
  check(shaper.addFace(sourceOf(ttf), faceOptions(1)).has_value(), where + "a good face");
  expectError(shaper.addFace(sourceOf(ttf), faceOptions(1)), hbz::HarfbuzzError::invalid_option,
              where + "the same id twice");

  hbz::FaceOptions small = faceOptions(2);
  small.limits.max_input_bytes = 10;
  expectError(shaper.addFace(sourceOf(ttf), small), asset::DecodeError::input_too_large,
              where + "input above max_input_bytes");

  const fx::Bytes tiny{0, 1};
  expectError(shaper.addFace(sourceOf(tiny), faceOptions(2)), hbz::HarfbuzzError::malformed_font,
              where + "fewer than 4 bytes");
  const auto signature = [](std::string_view tag) {
    fx::Bytes bytes(tag.begin(), tag.end());
    bytes.resize(64, 0);
    return bytes;
  };
  expectError(shaper.addFace(sourceOf(signature("wOFF")), faceOptions(2)),
              hbz::HarfbuzzError::unsupported_container, where + "WOFF");
  expectError(shaper.addFace(sourceOf(signature("wOF2")), faceOptions(2)),
              hbz::HarfbuzzError::unsupported_container, where + "WOFF2");
  expectError(shaper.addFace(sourceOf(signature("ABCD")), faceOptions(2)),
              hbz::HarfbuzzError::unsupported_container, where + "an unknown signature");
  expectError(shaper.addFace(sourceOf(ttf, 0, asset::FontContainer::otf), faceOptions(2)),
              hbz::HarfbuzzError::container_mismatch, where + "a declared container that is wrong");
  check(shaper.addFace(sourceOf(cff, 0, asset::FontContainer::otf), faceOptions(2)).has_value(),
        where + "a declared container that is right (OpenType/CFF)");
  expectError(shaper.addFace(sourceOf(ttf, 1), faceOptions(3)),
              hbz::HarfbuzzError::invalid_face_index, where + "face 1 of a single face");
  expectError(shaper.addFace(sourceOf(ttf, 0x10000U), faceOptions(3)),
              hbz::HarfbuzzError::invalid_face_index, where + "a named instance");

  const fx::Bytes collection = fx::buildCollection();
  expectError(shaper.addFace(sourceOf(collection, 2), faceOptions(3)),
              hbz::HarfbuzzError::invalid_face_index, where + "face 2 of a collection of 2");
  check(shaper.addFace(sourceOf(collection, 0), faceOptions(3)).has_value(), where + "ttc face 0");
  check(shaper.addFace(sourceOf(collection, 1), faceOptions(4)).has_value(), where + "ttc face 1");
  fx::Bytes short_collection{'t', 't', 'c', 'f', 0, 1, 0, 0};
  expectError(shaper.addFace(sourceOf(short_collection), faceOptions(5)),
              hbz::HarfbuzzError::malformed_font, where + "a collection header of 8 bytes");
  fx::Bytes empty_collection{'t', 't', 'c', 'f', 0, 1, 0, 0, 0, 0, 0, 0};
  expectError(shaper.addFace(sourceOf(empty_collection), faceOptions(5)),
              hbz::HarfbuzzError::malformed_font, where + "a collection of 0 faces");

  const fx::Bytes no_tables{0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  expectError(shaper.addFace(sourceOf(no_tables), faceOptions(5)),
              hbz::HarfbuzzError::malformed_font, where + "an sfnt without tables");
  const fx::Bytes truncated(ttf.begin(), ttf.begin() + 100);
  expectError(shaper.addFace(sourceOf(truncated), faceOptions(5)),
              hbz::HarfbuzzError::malformed_font, where + "a font cut inside its tables");

  check(shaper.faceCount() == 4, where + "a failed call changes nothing (4 faces)");
  const Direct direct = directOf("A", 5);
  asset::ShapedRunOut out;
  expectError(shaper(direct.run, direct.codepoints, latinHints(), out),
              asset::TextShapeError::unknown_font, where + "no face under a failed id");

  hbz::HarfbuzzLimits one;
  one.max_faces = 1;
  auto limited = hbz::HarfbuzzShaper::create(one);
  if (check(limited.has_value(), "create with one face")) {
    check(limited->addFace(sourceOf(ttf), faceOptions(1)).has_value(), where + "the first face");
    expectError(limited->addFace(sourceOf(cff), faceOptions(2)), hbz::HarfbuzzError::limit_exceeded,
                where + "a second face with max_faces 1");
  }
}

// The reference shaper and HarfBuzz agree where HarfBuzz has nothing to add: plain Latin in a font
// without layout tables, left to right.
void testEquivalenceWithSimpleShaper() {
  Env env;
  FixtureSource source;
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(source)};
  CoverageSelector selector;
  const std::vector<std::string> texts{"",          "A",   "ABCDE",      "A B  C",
                                       "EDCBA ABC", "ZAZ", "AAAAAAAAAA", "ABC\xC3\xA9 DE"};
  for (const std::uint32_t font : {kPlainTtf, kPlainCff}) {
    for (const std::string &text : texts) {
      const auto language = asset::makeLanguageTag("", asset::defaultShapeLimits());
      const asset::ShapeRequest request(text, asset::FontId{font}, asset::Direction::ltr,
                                        asset::kScriptLatn, *language, {}, asset::Utf8Policy::error,
                                        asset::MissingCoverage::notdef);
      const auto expected =
          asset::shapeText(request, env.set, asset::FallbackSelector::bind(selector),
                           asset::ShaperView::bind(simple), asset::SimpleShaper::capabilities(),
                           asset::defaultShapeLimits());
      const auto actual = shapeWith(env, text, font);
      const std::string what = "font " + std::to_string(font) + " text '" + text + "'";
      if (check(expected.has_value() && actual.has_value(), what + ": both shape")) {
        check(*expected == *actual, what + ": HarfBuzz equals the reference shaper");
      }
    }
  }
  // The same text through HarfBuzz and the reference shaper, with a feature that neither font has.
  Options options;
  options.features = {feature("ss05", 1, 0, 5)};
  const auto with_feature = shapeWith(env, "ABCDE", kPlainTtf, options);
  const auto without = shapeWith(env, "ABCDE", kPlainTtf);
  check(with_feature.has_value() && without.has_value() && *with_feature == *without,
        "a feature the font does not have changes nothing");
}

struct LayoutFont {
  std::uint32_t id;
  std::uint32_t liga_glyph;
  std::int32_t liga_advance;
  const char *name;
};

void testKerningLigatureAndOffsets(Env &env, const LayoutFont &font) {
  const std::string name = std::string(font.name) + ": ";
  const std::int32_t kerned = kAdvanceLetter - 100;

  // Kerning: the pair A C moves the pen back by 100, in logical order; C A and C C are unchanged.
  auto result = shapeWith(env, "AC", font.id);
  if (check(result.has_value(), name + "AC shapes")) {
    check(glyphIds(*result) == Ids{2, 4}, name + "AC glyph ids");
    check(advances(*result) == Advances{kerned, kAdvanceLetter}, name + "AC is kerned");
    check(clusters(*result) == Ids{0, 1}, name + "AC clusters");
    check(result->runs.size() == 1 && result->runs[0].units.units_per_em == fx::units_per_em &&
              result->runs[0].bidi_level == 0,
          name + "AC run units and level");
    for (const asset::ShapedGlyph &glyph : result->glyphs) {
      check(glyph.y_advance == 0 && glyph.x_offset == 0 && glyph.y_offset == 0 &&
                glyph.glyph.font.value == font.id,
            name + "AC offsets and keys");
    }
    const auto measured = asset::measureShaped(*result, env.set, asset::FontScale{16.0F});
    check(measured.has_value() && measured->width == 2 * 16.0F - 100.0F / 64.0F,
          name + "the measured width includes the kerning (32 px - 100/64 px)");
  }
  result = shapeWith(env, "CA", font.id);
  check(result.has_value() && advances(*result) == Advances{kAdvanceLetter, kAdvanceLetter},
        name + "CA is not kerned");

  // Features are passed through: kern off for the whole text, on explicitly, off for the first
  // pair only (a range that covers both glyphs of the pair).
  Options off;
  off.features = {feature("kern", 0, 0, 2)};
  result = shapeWith(env, "AC", font.id, off);
  check(result.has_value() && advances(*result) == Advances{kAdvanceLetter, kAdvanceLetter},
        name + "kern=0 removes the kerning");
  Options on;
  on.features = {feature("kern", 1, 0, 2)};
  result = shapeWith(env, "AC", font.id, on);
  check(result.has_value() && advances(*result) == Advances{kerned, kAdvanceLetter},
        name + "kern=1 keeps it");
  Options first_pair;
  first_pair.features = {feature("kern", 0, 0, 2)};
  result = shapeWith(env, "ACAC", font.id, first_pair);
  check(result.has_value() &&
            advances(*result) == Advances{kAdvanceLetter, kAdvanceLetter, kerned, kAdvanceLetter},
        name + "kern=0 over the first pair only");
  check(result.has_value() && clusters(*result) == Ids{0, 1, 2, 3}, name + "ACAC clusters");

  // A kerning that would make an advance negative is not repaired (see the contract).
  result = shapeWith(env, "AE", font.id);
  if (check(!result.has_value(), name + "AE (a kern of -2000) fails")) {
    check(result.error().code() == make_error_code(hbz::HarfbuzzError::unrepresentable_output),
          name + "AE is unrepresentable_output, got " + result.error().code().message());
  }
  result = shapeWith(env, "AE", font.id, off);
  Options off_ae;
  off_ae.features = {feature("kern", 0, 0, 2)};
  result = shapeWith(env, "AE", font.id, off_ae);
  check(result.has_value() && advances(*result) == Advances{kAdvanceLetter, kAdvanceLetter},
        name + "AE with kern off shapes");

  // Ligature: B D is one glyph of one cluster that stands for two characters.
  result = shapeWith(env, "BD", font.id);
  if (check(result.has_value(), name + "BD shapes")) {
    check(glyphIds(*result) == Ids{font.liga_glyph}, name + "BD is one ligature glyph");
    check(advances(*result) == Advances{font.liga_advance}, name + "BD ligature advance");
    check(clusters(*result) == Ids{0}, name + "BD cluster 0");
    const auto built = asset::buildClusters(*result);
    check(built.has_value() && built->size() == 1 && (*built)[0].text_begin == 0 &&
              (*built)[0].text_end == 2 && (*built)[0].glyph_end == 1,
          name + "the ligature cluster covers both bytes");
  }
  result = shapeWith(env, "ABDE", font.id);
  if (check(result.has_value(), name + "ABDE shapes")) {
    check(glyphIds(*result) == Ids{2, font.liga_glyph, 6}, name + "ABDE glyph ids");
    check(clusters(*result) == Ids{0, 1, 3},
          name + "ABDE clusters skip the ligature's second byte");
    const auto built = asset::buildClusters(*result);
    check(built.has_value() && built->size() == 3 && (*built)[1].text_begin == 1 &&
              (*built)[1].text_end == 3,
          name + "ABDE: the middle cluster is 2 bytes wide");
  }
  Options no_liga;
  no_liga.features = {feature("liga", 0, 0, 2)};
  result = shapeWith(env, "BD", font.id, no_liga);
  check(result.has_value() && glyphIds(*result) == Ids{3, 5} && clusters(*result) == Ids{0, 1},
        name + "liga=0 gives two glyphs");

  // The y axis points down in the contract: ss01 raises B by 100 (HarfBuzz y up).
  Options raise;
  raise.features = {feature("ss01", 1, 0, 3)};
  result = shapeWith(env, "ABA", font.id, raise);
  if (check(result.has_value(), name + "ABA with ss01 shapes")) {
    check(result->glyphs.size() == 3 && result->glyphs[0].y_offset == 0 &&
              result->glyphs[1].y_offset == -lay::glyph_b_raise && result->glyphs[2].y_offset == 0,
          name + "B is raised: y_offset is -100 in the y-down contract");
    check(result->glyphs[1].x_offset == 0 && advances(*result) == Advances(3, kAdvanceLetter),
          name + "the offset does not move the pen");
  }
  result = shapeWith(env, "ABA", font.id);
  check(result.has_value() && result->glyphs[1].y_offset == 0, name + "no ss01, no offset");
  Options raise_a_only;
  raise_a_only.features = {feature("ss01", 1, 0, 1)};
  result = shapeWith(env, "ABA", font.id, raise_a_only);
  check(result.has_value() && result->glyphs[1].y_offset == 0,
        name + "ss01 over the first byte only does not reach B");

  // Kerning, a ligature and plain letters together, with the contract checked by shapeText.
  result = shapeWith(env, "ACBD ABD", font.id);
  if (check(result.has_value(), name + "ACBD ABD shapes")) {
    check(glyphIds(*result) == Ids{2, 4, font.liga_glyph, 1, 2, font.liga_glyph},
          name + "ACBD ABD glyph ids");
    check(clusters(*result) == Ids{0, 1, 2, 4, 5, 6}, name + "ACBD ABD clusters");
  }
}

void testUnsafeToBreak(Env &env) {
  // HarfBuzz reports where breaking before a glyph's cluster would change the shaping of its
  // neighbours. HarfBuzz sets it on the glyph that follows a kerned glyph (the break before it is
  // unsafe), not on the ligature (it has no break point inside) and not on a plain glyph.
  const auto result = shapeWith(env, "EEBDEACE", kTtf);
  if (!check(result.has_value(), "unsafe: shapes")) {
    return;
  }
  const auto flagged = [&](std::size_t index) {
    return asset::hasFlag(result->glyphs[index].flags, asset::ShapedGlyphFlags::unsafe_to_break);
  };
  // E E [BD] E [A C] E: glyphs 0 1 2 3 4 5 6
  check(glyphIds(*result) == Ids{6, 6, lay::glyph_liga, 6, 2, 4, 6}, "unsafe: glyph ids");
  check(!flagged(0) && !flagged(1) && !flagged(2) && !flagged(3) && !flagged(4) && !flagged(6),
        "unsafe: plain glyphs, the ligature and the first glyph of the pair are safe to break");
  check(flagged(5), "unsafe: the glyph after a kerned glyph is unsafe to break");
  for (const asset::ShapedGlyph &glyph : result->glyphs) {
    check(!asset::hasFlag(glyph.flags, asset::ShapedGlyphFlags::notdef), "unsafe: no notdef");
  }
}

void testRightToLeft(Env &env) {
  Options rtl;
  rtl.direction = asset::Direction::rtl;
  rtl.script_tag = script("Hebr");
  auto result = shapeWith(env, "ABC", kTtf, rtl);
  if (check(result.has_value(), "rtl: ABC shapes")) {
    check(glyphIds(*result) == Ids{4, 3, 2}, "rtl: the glyphs are in visual order (C B A)");
    check(clusters(*result) == Ids{2, 1, 0}, "rtl: the clusters decrease along the run");
    check(result->runs.size() == 1 && result->runs[0].direction == asset::Direction::rtl &&
              result->runs[0].bidi_level == 1 && result->runs[0].script == script("Hebr"),
          "rtl: the run is rtl, level 1");
    const auto built = asset::buildClusters(*result);
    check(built.has_value() && built->size() == 3 && (*built)[0].text_begin == 2 &&
              (*built)[2].text_begin == 0,
          "rtl: clusters descend and cover the text");
  }
  // Kerning in an rtl run of a script that is itself written right to left: the pair is read in
  // logical order (A, then C), A is kerned, and the glyphs are then in visual order (C, A).
  // Which scripts HarfBuzz kerns, and in which order, is HarfBuzz's decision (a Latin rtl run, for
  // example, is kerned as the reversed text), so this uses `Arab`.
  Options arabic_rtl;
  arabic_rtl.direction = asset::Direction::rtl;
  arabic_rtl.script_tag = script("Arab");
  result = shapeWith(env, "AC", kTtf, arabic_rtl);
  if (check(result.has_value(), "rtl: AC shapes")) {
    check(glyphIds(*result) == Ids{4, 2}, "rtl: AC glyph ids");
    check(advances(*result) == Advances{kAdvanceLetter, kAdvanceLetter - 100},
          "rtl: the kerned A comes second in visual order");
    check(clusters(*result) == Ids{1, 0}, "rtl: AC clusters");
    check(asset::hasFlag(result->glyphs[0].flags, asset::ShapedGlyphFlags::unsafe_to_break) &&
              !asset::hasFlag(result->glyphs[1].flags, asset::ShapedGlyphFlags::unsafe_to_break),
          "rtl: the break before C (the cluster at byte 1) is unsafe");
  }
  result = shapeWith(env, "ABDE", kTtf, rtl);
  if (check(result.has_value(), "rtl: ABDE shapes")) {
    check(glyphIds(*result) == Ids{6, lay::glyph_liga, 2}, "rtl: the ligature forms");
    check(clusters(*result) == Ids{3, 1, 0}, "rtl: ABDE clusters decrease");
  }
  result = shapeWith(env, "A C", kCff, rtl);
  check(result.has_value() && clusters(*result) == Ids{2, 1, 0} &&
            glyphIds(*result) == Ids{4, 1, 2},
        "rtl: a space inside the run (CFF)");

  // The reference shaper refuses rtl; the capability gate says so before any shaping.
  FixtureSource source;
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(source)};
  CoverageSelector selector;
  const auto language = asset::makeLanguageTag("", asset::defaultShapeLimits());
  const asset::ShapeRequest request("ABC", asset::FontId{kPlainTtf}, asset::Direction::rtl,
                                    script("Hebr"), *language, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  const auto refused = asset::shapeText(
      request, env.set, asset::FallbackSelector::bind(selector), asset::ShaperView::bind(simple),
      asset::SimpleShaper::capabilities(), asset::defaultShapeLimits());
  check(failedWith(refused, asset::TextShapeError::unsupported_direction),
        "rtl: the reference shaper refuses it");
}

void testComplexScript(Env &env) {
  const std::string beh = "\xD8\xA8"; // U+0628 ARABIC LETTER BEH, 2 bytes
  Options arabic;
  arabic.direction = asset::Direction::rtl;
  arabic.script_tag = script("Arab");
  arabic.language = "ar";

  auto result = shapeWith(env, beh + beh + beh, kArabic, arabic);
  if (check(result.has_value(), "arabic: three BEH shape")) {
    check(glyphIds(*result) == Ids{lay::glyph_beh_fina, lay::glyph_beh_medi, lay::glyph_beh_init},
          "arabic: final, medial and initial forms in visual order");
    check(clusters(*result) == Ids{4, 2, 0}, "arabic: clusters decrease by 2 bytes");
    check(asset::hasFlag(result->glyphs[0].flags, asset::ShapedGlyphFlags::unsafe_to_break) &&
              asset::hasFlag(result->glyphs[1].flags, asset::ShapedGlyphFlags::unsafe_to_break) &&
              !asset::hasFlag(result->glyphs[2].flags, asset::ShapedGlyphFlags::unsafe_to_break),
          "arabic: breaking before the joined letters is unsafe, before the first is safe");
  }
  result = shapeWith(env, beh, kArabic, arabic);
  check(result.has_value() && glyphIds(*result) == Ids{lay::glyph_beh},
        "arabic: one BEH is isolated");
  result = shapeWith(env, beh + beh, kArabic, arabic);
  check(result.has_value() && glyphIds(*result) == Ids{lay::glyph_beh_fina, lay::glyph_beh_init},
        "arabic: two BEH are initial and final");

  // A feature switches a joining form off, as in any HarfBuzz client.
  Options no_init = arabic;
  no_init.features = {feature("init", 0, 0, 4)};
  result = shapeWith(env, beh + beh, kArabic, no_init);
  check(result.has_value() && glyphIds(*result) == Ids{lay::glyph_beh_fina, lay::glyph_beh},
        "arabic: init=0 leaves the first letter unjoined");

  // The same code points in the Latin script do not join: the script decides.
  result = shapeWith(env, beh + beh + beh, kArabic);
  check(result.has_value() && glyphIds(*result) == Ids{2, 2, 2} &&
            clusters(*result) == Ids{0, 2, 4},
        "arabic: Latn ltr has no joining forms");

  // The reference shaper does not serve this script (the gate runs before shaping).
  FixtureSource source;
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(source)};
  CoverageSelector selector;
  const auto language = asset::makeLanguageTag("ar", asset::defaultShapeLimits());
  const asset::ShapeRequest request(beh, asset::FontId{kArabic}, asset::Direction::ltr,
                                    script("Arab"), *language, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  const auto refused = asset::shapeText(
      request, env.set, asset::FallbackSelector::bind(selector), asset::ShaperView::bind(simple),
      asset::SimpleShaper::capabilities(), asset::defaultShapeLimits());
  check(failedWith(refused, asset::TextShapeError::unsupported_script),
        "arabic: the reference shaper refuses the script");
}

void testMultipleRunsAndFeatureRanges(Env &env) {
  // Text "ABGAC": G is not in the TrueType face, so the fallback (the CFF face) takes it and,
  // sticky, the rest: two runs, "AB" (bytes 0..2) and "GAC" (bytes 2..5).
  env.set.fallback_chain = {asset::FontId{kCff}};
  auto result = shapeWith(env, "ABGAC", kTtf);
  if (check(result.has_value(), "runs: ABGAC shapes") && result->runs.size() == 2) {
    check(result->runs[0].font.value == kTtf && result->runs[0].text_begin == 0 &&
              result->runs[0].text_end == 2 && result->runs[1].font.value == kCff &&
              result->runs[1].text_begin == 2 && result->runs[1].text_end == 5,
          "runs: two runs, two faces");
    check(glyphIds(*result) == Ids{2, 3, 8, 2, 4}, "runs: glyph ids");
    check(clusters(*result) == Ids{0, 1, 2, 3, 4}, "runs: clusters are offsets of the whole text");
    check(advances(*result) == Advances{kAdvanceLetter, kAdvanceLetter, kAdvanceLetter,
                                        kAdvanceLetter - 100, kAdvanceLetter},
          "runs: the pair A C in the second run is kerned");
    check(result->glyphs[2].glyph.font.value == kCff, "runs: the key of G carries the CFF face");
  } else {
    check(false, "runs: two runs expected");
  }
  // A feature range given in bytes of the whole text reaches into the second run: [3, 5) holds
  // the pair, [0, 3) holds only G of that run.
  Options off_pair;
  off_pair.features = {feature("kern", 0, 3, 5)};
  result = shapeWith(env, "ABGAC", kTtf, off_pair);
  check(result.has_value() && advances(*result) == Advances(5, kAdvanceLetter),
        "runs: kern=0 over bytes 3..5 removes the kerning of the second run");
  Options elsewhere;
  elsewhere.features = {feature("kern", 0, 0, 3)};
  result = shapeWith(env, "ABGAC", kTtf, elsewhere);
  check(result.has_value() && advances(*result)[3] == kAdvanceLetter - 100,
        "runs: kern=0 over bytes 0..3 does not reach the pair");
  Options whole;
  whole.features = {feature("kern", 0, 0, 5)};
  result = shapeWith(env, "ABGAC", kTtf, whole);
  check(result.has_value() && advances(*result) == Advances(5, kAdvanceLetter),
        "runs: kern=0 over the whole text covers both runs");
  env.set.fallback_chain.clear();
}

void testDefaultIgnorablesAndNotdef(Env &env) {
  // U+200D (ZWJ) inherits the face of the code point before it. The face has no glyph for it, so
  // HarfBuzz hides it as the space glyph without advance.
  auto result = shapeWith(env,
                          "A\xE2\x80\x8D"
                          "B",
                          kPlainTtf);
  if (check(result.has_value(), "ignorable: A ZWJ B shapes")) {
    check(glyphIds(*result) == Ids{2, fx::glyph_space, 3},
          "ignorable: ZWJ becomes an invisible glyph");
    check(clusters(*result) == Ids{0, 1, 4}, "ignorable: ZWJ has its own cluster");
    check(result->glyphs[1].x_advance == 0, "ignorable: and no advance");
  }
  // A face without a space glyph: HarfBuzz would delete it; a run left empty is shaped again with
  // the default ignorables preserved, so the run has a glyph (.notdef, flagged).
  result = shapeWith(env, "\xE2\x80\x8D", kNoSpace);
  if (check(result.has_value(), "ignorable: a lone ZWJ shapes")) {
    check(glyphIds(*result) == Ids{0} && clusters(*result) == Ids{0} &&
              asset::hasFlag(result->glyphs[0].flags, asset::ShapedGlyphFlags::notdef),
          "ignorable: a lone ZWJ is the flagged .notdef");
  }
  result = shapeWith(env,
                     "A\xE2\x80\x8D"
                     "A",
                     kNoSpace);
  if (check(result.has_value(), "ignorable: A ZWJ A without a space glyph shapes")) {
    check(!result->glyphs.empty() && result->glyphs.front().cluster == 0,
          "ignorable: the first cluster starts at the run's first byte");
  }

  // A code point no face covers is the requested face's flagged .notdef.
  result = shapeWith(env, "AZA", kTtf);
  if (check(result.has_value(), "notdef: AZA shapes")) {
    check(glyphIds(*result) == Ids{2, 0, 2} && clusters(*result) == Ids{0, 1, 2}, "notdef: ids");
    check(asset::hasFlag(result->glyphs[1].flags, asset::ShapedGlyphFlags::notdef) &&
              !asset::hasFlag(result->glyphs[0].flags, asset::ShapedGlyphFlags::notdef),
          "notdef: only Z is flagged");
    check(result->glyphs[1].x_advance == kAdvanceLetter, "notdef: its advance is the font's");
  }
  // Ill-formed UTF-8 replaced by U+FFFD: the cluster is the offset of the original byte.
  const asset::ShapeRequest request(std::string_view("A\xFF"
                                                     "B",
                                                     3),
                                    asset::FontId{kTtf}, asset::Direction::ltr, asset::kScriptLatn,
                                    asset::LanguageTag{}, {}, asset::Utf8Policy::replace_fffd,
                                    asset::MissingCoverage::notdef);
  CoverageSelector selector;
  const auto replaced =
      asset::shapeText(request, env.set, asset::FallbackSelector::bind(selector),
                       asset::ShaperView::bind(env.shaper), hbz::HarfbuzzShaper::capabilities(),
                       asset::defaultShapeLimits());
  check(replaced.has_value() && glyphIds(*replaced) == Ids{2, 0, 3} &&
            clusters(*replaced) == Ids{0, 1, 2},
        "notdef: U+FFFD from a bad byte keeps the offsets of the original bytes");
}

void testDirectCalls(Env &env) {
  const std::string where = "direct: ";
  Direct direct = directOf("ABC", kTtf);
  asset::ShapedRunOut out;
  out.glyphs.resize(2);
  const asset::RunShapeHints hints = latinHints();

  asset::TextRun empty = direct.run;
  empty.cp_end = empty.cp_begin;
  expectError(env.shaper(empty, direct.codepoints, hints, out), asset::TextShapeError::invalid_run,
              where + "an empty code point range");
  asset::TextRun beyond = direct.run;
  beyond.cp_end = 4;
  expectError(env.shaper(beyond, direct.codepoints, hints, out), asset::TextShapeError::invalid_run,
              where + "a range beyond the text");
  asset::TextRun unknown = direct.run;
  unknown.font = asset::FontId{99};
  expectError(env.shaper(unknown, direct.codepoints, hints, out),
              asset::TextShapeError::unknown_font, where + "a face that was not added");
  asset::RunShapeHints bad_direction = hints;
  bad_direction.direction = static_cast<asset::Direction>(0);
  expectError(env.shaper(direct.run, direct.codepoints, bad_direction, out),
              asset::TextShapeError::unsupported_direction, where + "direction 0");
  asset::RunShapeHints bad_script = hints;
  bad_script.script = asset::ScriptTag{};
  expectError(env.shaper(direct.run, direct.codepoints, bad_script, out),
              asset::TextShapeError::unsupported_script, where + "no script");
  const std::string long_language(300, 'a');
  asset::RunShapeHints bad_language = hints;
  bad_language.language = long_language;
  expectError(env.shaper(direct.run, direct.codepoints, bad_language, out),
              asset::TextShapeError::invalid_language, where + "a 300 byte language");
  check(out.glyphs.size() == 2, where + "every failure left out.glyphs as it was");

  // A good call appends to what is there and names the run's face.
  check(env.shaper(direct.run, direct.codepoints, hints, out).has_value(), where + "a good call");
  check(out.glyphs.size() == 5 && out.glyphs[2].glyph.glyph.value == 2 &&
            out.glyphs[4].glyph.glyph.value == 4,
        where + "three glyphs were appended");

  // A kerning that is not representable restores out.glyphs.
  Direct negative = directOf("AE", kTtf);
  asset::ShapedRunOut keep;
  keep.glyphs.resize(1);
  expectError(env.shaper(negative.run, negative.codepoints, hints, keep),
              hbz::HarfbuzzError::unrepresentable_output, where + "AE");
  check(keep.glyphs.size() == 1, where + "AE left out.glyphs as it was");

  // A sub-range of a longer text: the context code points are given to HarfBuzz, the run is the
  // middle one and the clusters are offsets of the whole text.
  Direct whole = directOf("ABCDE", kTtf);
  asset::TextRun middle{asset::FontId{kTtf}, 1, 4, 1, 4};
  asset::ShapedRunOut part;
  check(env.shaper(middle, whole.codepoints, hints, part).has_value(), where + "a middle run");
  check(part.glyphs.size() == 3 && part.glyphs[0].cluster == 1 && part.glyphs[2].cluster == 3,
        where + "the clusters of a middle run are offsets of the whole text");

  // A run that starts well inside the text (more context than the window holds) with a feature
  // over part of the run: the first pair A C (bytes 6..8) is unkerned, the second kerned.
  Direct late = directOf("EEEEEEACAC", kTtf);
  late.run = asset::TextRun{asset::FontId{kTtf}, 6, 10, 6, 10};
  const std::array<asset::ShapeFeature, 1> late_features{feature("kern", 0, 6, 8)};
  asset::RunShapeHints late_hints = latinHints();
  late_hints.features = late_features;
  asset::ShapedRunOut late_out;
  check(env.shaper(late.run, late.codepoints, late_hints, late_out).has_value() &&
            advances(asset::ShapeResult{late_out.glyphs, {}}) ==
                Advances{kAdvanceLetter, kAdvanceLetter, kAdvanceLetter - 100, kAdvanceLetter} &&
            late_out.glyphs[0].cluster == 6 && late_out.glyphs[3].cluster == 9,
        where + "a partial feature range in a run that starts at code point 6");

  // max_run_glyphs bounds the memory of one run.
  hbz::HarfbuzzLimits small;
  small.max_run_glyphs = 2;
  auto limited = hbz::HarfbuzzShaper::create(small);
  if (check(limited.has_value(), where + "create with small limits")) {
    const fx::Bytes font = fx::build();
    check(limited->addFace(sourceOf(font), faceOptions(kTtf)).has_value(), where + "add");
    asset::ShapedRunOut limited_out;
    expectError((*limited)(direct.run, direct.codepoints, hints, limited_out),
                hbz::HarfbuzzError::limit_exceeded, where + "3 glyphs with max_run_glyphs 2");
    check(limited_out.glyphs.empty(), where + "nothing was appended");
    Direct two = directOf("AB", kTtf);
    check((*limited)(two.run, two.codepoints, hints, limited_out).has_value() &&
              limited_out.glyphs.size() == 2,
          where + "2 glyphs are within max_run_glyphs 2");
  }
}

void testCollection() {
  auto created = hbz::HarfbuzzShaper::create();
  if (!check(created.has_value(), "ttc: create")) {
    return;
  }
  hbz::HarfbuzzShaper shaper = std::move(*created);
  const fx::Bytes collection = fx::buildCollection();
  check(shaper.addFace(sourceOf(collection, 0, asset::FontContainer::ttc), faceOptions(1))
                .has_value() &&
            shaper.addFace(sourceOf(collection, 1), faceOptions(2)).has_value(),
        "ttc: both faces open");
  const Direct first = directOf("ABC", 1);
  const Direct second = directOf("ABC", 2);
  asset::ShapedRunOut out_first;
  asset::ShapedRunOut out_second;
  check(shaper(first.run, first.codepoints, latinHints(), out_first).has_value() &&
            shaper(second.run, second.codepoints, latinHints(), out_second).has_value(),
        "ttc: both faces shape");
  check(out_first.glyphs.size() == 3 && out_second.glyphs.size() == 3 &&
            out_first.glyphs[2].glyph.glyph.value == 4 &&
            out_second.glyphs[2].glyph.glyph.value == 4 &&
            out_first.glyphs[0].glyph.font.value == 1 && out_second.glyphs[0].glyph.font.value == 2,
        "ttc: the key carries the face the run named");
}

// The same request twice, in a second shaper, gives the same bytes:
// no hidden state, nothing shared between shapers.
void testDeterminismAndIndependence(Env &env) {
  const std::string text = "ACBD ABDE CA";
  const auto first = shapeWith(env, text, kTtf);
  const auto again = shapeWith(env, text, kTtf);
  Env other;
  const auto elsewhere = shapeWith(other, text, kTtf);
  check(first.has_value() && again.has_value() && elsewhere.has_value() && *first == *again &&
            *first == *elsewhere,
        "determinism: the same request gives the same result, also in a second shaper");

  // An unrelated run between two identical ones does not change the second (the buffer is reset).
  check(shapeWith(env, "\xD8\xA8\xD8\xA8", kArabic,
                  [] {
                    Options options;
                    options.direction = asset::Direction::rtl;
                    options.script_tag = script("Arab");
                    return options;
                  }())
            .has_value(),
        "determinism: an unrelated rtl request");
  const auto third = shapeWith(env, text, kTtf);
  check(third.has_value() && *first == *third, "determinism: a later identical request is equal");

  // The shaper is moved; a new view of it works (a view of the old object would dangle).
  Env moved_env;
  hbz::HarfbuzzShaper moved = std::move(moved_env.shaper);
  CoverageSelector selector;
  const auto language = asset::makeLanguageTag("", asset::defaultShapeLimits());
  const asset::ShapeRequest request(text, asset::FontId{kTtf}, asset::Direction::ltr,
                                    asset::kScriptLatn, *language, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  const auto after_move =
      asset::shapeText(request, moved_env.set, asset::FallbackSelector::bind(selector),
                       asset::ShaperView::bind(moved), hbz::HarfbuzzShaper::capabilities(),
                       asset::defaultShapeLimits());
  check(after_move.has_value() && first.has_value() && *after_move == *first,
        "determinism: a moved shaper gives the same result");
}

// FNV-1a over everything but the flags of a result, to pin the output of one HarfBuzz release.
std::uint64_t fnv(const asset::ShapeResult &result) {
  std::uint64_t hash = 14695981039346656037ULL;
  const auto mix = [&](std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
      hash ^= (value >> (8 * i)) & 0xFFU;
      hash *= 1099511628211ULL;
    }
  };
  for (const asset::ShapedGlyph &glyph : result.glyphs) {
    mix(glyph.glyph.font.value);
    mix(glyph.glyph.glyph.value);
    mix(static_cast<std::uint32_t>(glyph.x_advance));
    mix(static_cast<std::uint32_t>(glyph.y_advance));
    mix(static_cast<std::uint32_t>(glyph.x_offset));
    mix(static_cast<std::uint32_t>(glyph.y_offset));
    mix(glyph.cluster);
  }
  for (const asset::ShapedRun &run : result.runs) {
    mix(run.font.value);
    mix(static_cast<std::uint8_t>(run.direction));
    mix(run.bidi_level);
    mix(run.text_begin);
    mix(run.text_end);
    mix(run.glyph_begin);
    mix(run.glyph_end);
  }
  return hash;
}

void testGolden(Env &env) {
  struct Case {
    const char *name;
    std::string text;
    std::uint32_t font;
    Options options;
    std::uint64_t expected;
  };
  Options rtl;
  rtl.direction = asset::Direction::rtl;
  rtl.script_tag = script("Arab");
  Options arabic;
  arabic.direction = asset::Direction::rtl;
  arabic.script_tag = script("Arab");
  arabic.language = "ar";
  Options features;
  features.features = {feature("ss01", 1, 0, 12), feature("kern", 0, 0, 2)};
  const std::vector<Case> cases{
      {"ttf latin", "ACBD ABDE CA", kTtf, {}, 0xC9BC98349D9AAE8AULL},
      {"cff latin", "ACBD ABDE CA", kCff, {}, 0x17E18C845B2455B9ULL},
      {"ttf rtl", "ACBD ABDE CA", kTtf, rtl, 0x17A0DAC29197CB68ULL},
      {"arabic", "\xD8\xA8\xD8\xA8 \xD8\xA8", kArabic, arabic, 0x34A08568AB1B1C56ULL},
      {"features", "ACBD ABDE CA", kTtf, features, 0x5EA21CC8063A5E07ULL},
  };
  for (const Case &item : cases) {
    const auto result = shapeWith(env, item.text, item.font, item.options);
    if (!check(result.has_value(), std::string("golden: ") + item.name + " shapes")) {
      continue;
    }
    const std::uint64_t hash = fnv(*result);
    std::printf("%s: golden %s=%016llx\n", test_name, item.name,
                static_cast<unsigned long long>(hash));
    check(hash == item.expected, std::string("golden: ") + item.name + " hash");
  }
}

} // namespace

int main() {
  try {
    testCreateAndMove();
    testAddFaceErrors();
    Env env;
    testEquivalenceWithSimpleShaper();
    testKerningLigatureAndOffsets(env, {kTtf, lay::glyph_liga, kAdvanceLetter, "truetype"});
    testKerningLigatureAndOffsets(env, {kCff, lay::glyph_liga, kAdvanceCffF, "cff"});
    testUnsafeToBreak(env);
    testRightToLeft(env);
    testComplexScript(env);
    testMultipleRunsAndFeatureRanges(env);
    testDefaultIgnorablesAndNotdef(env);
    testDirectCalls(env);
    testCollection();
    testDeterminismAndIndependence(env);
    std::printf("%s: harfbuzz=%s\n", test_name,
                std::string(hbz::HarfbuzzShaper::backendVersion()).c_str());
    testGolden(env);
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
