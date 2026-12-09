// #301 (part 2): the shaper contract, the reference SimpleShaper and shapeText. This test links
// Terreate::Asset alone; it needs no Vulkan, no Graphics, no Platform and no font file: the fonts
// are coverage ranges and a fake character map and advance table built by hand, and every number
// asserted below was computed by hand from the rules documented in text_shaper.hpp and
// docs/architecture/asset.md "Text shaping contract (#301)".
#include <terreate/asset/text_shaper.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.text_shaper";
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

template <typename T>
bool failsWith(const terreate::Result<T> &result, TextShapeError error, const std::string &text,
               const std::string &what) {
  const bool ok = hasCode(result, error) && result.error().detail().find(text) != std::string::npos;
  return check(ok, what + " (expected '" + text + "', detail '" +
                       (result ? std::string("<success>") : result.error().detail()) + "')");
}

// ---------------------------------------------------------------------------------------------
// Fixtures: three faces, a fake character map and a fake advance table

constexpr std::uint32_t kFontA = 1; // 1000 units, ASCII 0x20..0x7E and Latin-1 0xA0..0xFF
constexpr std::uint32_t kFontB = 2; // 2048 units, kana 0x3040..0x30FF
constexpr std::uint32_t kFontC = 3; // 1000 units, emoji 0x1F600..0x1F64F
constexpr std::uint32_t kGlyphCount = 256;

struct FaceSpec {
  std::uint32_t id;
  std::uint16_t units;
  std::vector<CodepointRange> ranges;
};

FontFace makeFace(const FaceSpec &spec) {
  FontFace face;
  face.id = FontId{spec.id};
  face.units = FontUnits{spec.units};
  face.metrics.ascender = 800;
  face.metrics.descender = -200;
  face.glyph_count = kGlyphCount;
  face.coverage.ranges = spec.ranges;
  return face;
}

FontSet makeSet() {
  FontSet set;
  set.faces.push_back(makeFace({kFontA, 1000, {{0x20, 0x7E}, {0xA0, 0xFF}}}));
  set.faces.push_back(makeFace({kFontB, 2048, {{0x3040, 0x30FF}}}));
  set.faces.push_back(makeFace({kFontC, 1000, {{0x1F600, 0x1F64F}}}));
  set.fallback_chain = {FontId{kFontB}, FontId{kFontC}};
  return set;
}

// The fake character map: ASCII -> cp - 0x1F (1..95), Latin-1 -> cp - 0xA0 + 100 (100..195) in A;
// kana -> cp - 0x3040 + 1 (1..192) in B; emoji -> cp - 0x1F600 + 1 (1..80) in C; 0 otherwise.
std::uint32_t fakeGlyph(FontId face, char32_t cp) {
  const std::uint32_t font = face.value;
  const auto value = static_cast<std::uint32_t>(cp);
  if (font == kFontA && value >= 0x20 && value <= 0x7E)
    return value - 0x1F;
  if (font == kFontA && value >= 0xA0 && value <= 0xFF)
    return value - 0xA0 + 100;
  if (font == kFontB && value >= 0x3040 && value <= 0x30FF)
    return value - 0x3040 + 1;
  if (font == kFontC && value >= 0x1F600 && value <= 0x1F64F)
    return value - 0x1F600 + 1;
  return 0;
}

// The fake advances in font units: a base per face plus the glyph id.
std::int32_t fakeAdvance(FontId face, GlyphId id) {
  const std::uint32_t font = face.value;
  const std::uint32_t glyph = id.value;
  const std::int32_t base = font == kFontA ? 500 : (font == kFontB ? 1000 : 1500);
  return base + static_cast<std::int32_t>(glyph);
}

struct FakeSource {
  std::size_t index_calls = 0;
  std::size_t advance_calls = 0;
  // glyphIndex fails from the call with this number on (0 is never failing).
  std::size_t fail_index_from = 0;
  bool negative_advance = false;

  terreate::Result<GlyphId> glyphIndex(FontId font, char32_t codepoint) {
    ++index_calls;
    if (fail_index_from != 0 && index_calls >= fail_index_from)
      return std::unexpected(
          terreate::Error{make_error_code(FontError::glyph_out_of_range), "FakeSource", "boom"});
    return GlyphId{fakeGlyph(font, codepoint)};
  }

  terreate::Result<std::int32_t> glyphAdvance(FontId font, GlyphId glyph) {
    ++advance_calls;
    const std::int32_t advance = fakeAdvance(font, glyph);
    return negative_advance ? -advance : advance;
  }
};

struct RecordingSelector {
  std::size_t calls = 0;
  terreate::Result<FontId> operator()(char32_t codepoint, FontId requested, const FontSet &set) {
    ++calls;
    return selectFallbackByCoverage(codepoint, requested, set);
  }
};

// A shaper that counts calls and shapes like SimpleShaper.
struct CountingShaper {
  const SimpleShaper *inner;
  std::size_t calls = 0;
  terreate::Result<void> operator()(const TextRun &run, std::span<const DecodedCodepoint> points,
                                    const RunShapeHints &hints, ShapedRunOut &out) {
    ++calls;
    return (*inner)(run, points, hints, out);
  }
};

struct Opts {
  Direction direction = Direction::ltr;
  ScriptTag script = kScriptLatn;
  Utf8Policy utf8 = Utf8Policy::error;
  MissingCoverage missing = MissingCoverage::notdef;
  FontId font = FontId{kFontA};
};

ShapeRequest makeRequest(std::string_view text, const Opts &opts = {}) {
  return ShapeRequest(text, opts.font, opts.direction, opts.script, LanguageTag{}, {}, opts.utf8,
                      opts.missing);
}

// Everything one shaping call needs, with the reference parts bound.
struct Env {
  FontSet set = makeSet();
  RecordingSelector selector{};
  FakeSource source{};
  SimpleShaper simple{GlyphSourceView::bind(source)};
  ShapeLimits limits = defaultShapeLimits();

  terreate::Result<ShapeResult> run(std::string_view text, const Opts &opts = {}) {
    SimpleShaper &shaper = simple;
    return shapeText(makeRequest(text, opts), set, FallbackSelector::bind(selector),
                     ShaperView::bind(shaper), SimpleShaper::capabilities(), limits);
  }

  template <typename Shaper>
  terreate::Result<ShapeResult> runWith(Shaper &shaper, std::string_view text,
                                        const ShaperCapabilities &capabilities,
                                        const Opts &opts = {}) {
    return shapeText(makeRequest(text, opts), set, FallbackSelector::bind(selector),
                     ShaperView::bind(shaper), capabilities, limits);
  }
};

GlyphKey key(std::uint32_t font, std::uint32_t glyph) { return {FontId{font}, GlyphId{glyph}}; }

// ---------------------------------------------------------------------------------------------
// Views

struct ConstSource {
  terreate::Result<GlyphId> glyphIndex(FontId, char32_t) const { return GlyphId{7}; }
  terreate::Result<std::int32_t> glyphAdvance(FontId, GlyphId) const { return 9; }
};

struct WrongSource {
  int glyphIndex(FontId, char32_t) { return 0; }
};

template <typename T>
concept SourceBindable = requires(T &&t) { GlyphSourceView::bind(std::forward<T>(t)); };

template <typename T>
concept ShaperBindable = requires(T &&t) { ShaperView::bind(std::forward<T>(t)); };

struct WrongShaper {
  terreate::Result<void> operator()(const TextRun &) { return {}; }
};

void views() {
  const GlyphSourceView unbound_source;
  check(!unbound_source, "a default GlyphSourceView is unbound");
  check(hasCode(unbound_source.glyphIndex(FontId{1}, 0x41), TextShapeError::glyph_source_not_bound),
        "unbound glyphIndex -> glyph_source_not_bound");
  check(hasCode(unbound_source.glyphAdvance(FontId{1}, GlyphId{1}),
                TextShapeError::glyph_source_not_bound),
        "unbound glyphAdvance -> glyph_source_not_bound");

  FakeSource source;
  const GlyphSourceView bound = GlyphSourceView::bind(source);
  check(static_cast<bool>(bound), "a bound source is true");
  const auto glyph = bound.glyphIndex(FontId{kFontA}, 0x41);
  check(glyph && glyph->value == 0x22, "glyphIndex goes to the bound object ('A' is 0x41 - 0x1F)");
  const auto advance = bound.glyphAdvance(FontId{kFontB}, GlyphId{3});
  check(advance && *advance == 1003, "glyphAdvance goes to the bound object");
  check(source.index_calls == 1 && source.advance_calls == 1, "each call reaches the object once");
  const auto unmapped = bound.glyphIndex(FontId{kFontA}, 0x3042);
  check(unmapped && unmapped->value == 0, "an unmapped code point is glyph 0");

  ConstSource constant;
  const auto fixed = GlyphSourceView::bind(constant).glyphIndex(FontId{1}, 0x41);
  check(fixed && fixed->value == 7, "an object with const members binds as a non-const lvalue");

  static_assert(std::is_trivially_copyable_v<GlyphSourceView> &&
                    std::is_trivially_copyable_v<ShaperView>,
                "the views are cheap to copy");
  static_assert(SourceBindable<FakeSource &>, "a non-const lvalue binds");
  static_assert(!SourceBindable<FakeSource>, "a temporary cannot be bound");
  static_assert(!SourceBindable<const FakeSource &>, "a const object cannot be bound");
  static_assert(!SourceBindable<WrongSource &>, "an object with the wrong signature cannot bind");

  const ShaperView unbound_shaper;
  check(!unbound_shaper, "a default ShaperView is unbound");
  ShapedRunOut out;
  const TextRun run{FontId{kFontA}, 0, 1, 0, 1};
  check(hasCode(unbound_shaper.shape(run, {}, RunShapeHints{}, out),
                TextShapeError::shaper_not_bound),
        "an unbound shaper view -> shaper_not_bound");

  SimpleShaper simple{GlyphSourceView::bind(source)};
  const ShaperView view = ShaperView::bind(simple);
  check(static_cast<bool>(view), "a bound shaper view is true");
  static_assert(ShaperBindable<SimpleShaper &>, "the SimpleShaper binds");
  static_assert(!ShaperBindable<SimpleShaper>, "a temporary shaper cannot be bound");
  static_assert(!ShaperBindable<const SimpleShaper &>, "a const shaper cannot be bound");
  static_assert(!ShaperBindable<WrongShaper &>, "a wrong signature cannot bind");
}

void capabilityValues() {
  const ShaperCapabilities none = SimpleShaper::capabilities();
  check(!none.kerning && !none.ligatures && !none.complex_scripts && !none.bidi &&
            !none.script_itemize,
        "the reference shaper reports everything false");
  check(ShaperCapabilities{} == none, "a default ShaperCapabilities is all false");
  check(isSimpleScript(kScriptLatn) && isSimpleScript(kScriptCyrl) && isSimpleScript(kScriptGrek) &&
            isSimpleScript(kScriptZyyy) && isSimpleScript(kScriptZinh),
        "the simple scripts");
  check(!isSimpleScript(ScriptTag{}) && !isSimpleScript(*makeScriptTag("Arab")) &&
            !isSimpleScript(*makeScriptTag("Hani")),
        "other scripts are not simple");
  check(kScriptCyrl == *makeScriptTag("Cyrl") && kScriptGrek == *makeScriptTag("Grek"),
        "the script constants are the packed codes");
}

// ---------------------------------------------------------------------------------------------
// SimpleShaper on a hand-made run

void simpleDirect() {
  FakeSource source;
  const SimpleShaper simple{GlyphSourceView::bind(source)};
  // "a" + e acute (2 bytes) + a kana that font A lacks (3 bytes).
  const std::string_view text("a\xC3\xA9\xE3\x81\x82", 6);
  std::vector<DecodedCodepoint> points;
  check(static_cast<bool>(decodeUtf8(text, Utf8Policy::error, points, defaultShapeLimits())),
        "the text decodes");
  const TextRun run{FontId{kFontA}, 0, 6, 0, 3};
  const RunShapeHints hints{Direction::ltr, kScriptLatn, {}, {}};
  ShapedRunOut out;
  const auto done = simple(run, points, hints, out);
  if (!check(done && out.glyphs.size() == 3, "three code points make three glyphs"))
    return;
  check(out.glyphs[0].glyph == key(kFontA, 0x61 - 0x1F) && out.glyphs[0].x_advance == 500 + 0x42 &&
            out.glyphs[0].cluster == 0 && out.glyphs[0].flags == ShapedGlyphFlags::none,
        "'a' is glyph 66 with advance 566 at cluster 0");
  check(out.glyphs[1].glyph == key(kFontA, 0xE9 - 0xA0 + 100) &&
            out.glyphs[1].x_advance == 500 + 173 && out.glyphs[1].cluster == 1,
        "e acute is glyph 173 with advance 673 at byte 1");
  check(out.glyphs[2].glyph == key(kFontA, 0) && out.glyphs[2].x_advance == 500 &&
            out.glyphs[2].cluster == 3 && hasFlag(out.glyphs[2].flags, ShapedGlyphFlags::notdef),
        "an unmapped code point is glyph 0 with the notdef flag at byte 3");
  check(out.glyphs[0].y_advance == 0 && out.glyphs[0].x_offset == 0 && out.glyphs[0].y_offset == 0,
        "no offsets and no y advance");
  check(source.index_calls == 3 && source.advance_calls == 3, "one lookup per code point");

  // The shaper appends: a second call adds three more glyphs.
  check(static_cast<bool>(simple(run, points, hints, out)) && out.glyphs.size() == 6,
        "the shaper appends to the output");

  // A sub-range of the code points (the run is [1, 2): e acute only).
  ShapedRunOut part;
  const TextRun middle{FontId{kFontA}, 1, 3, 1, 2};
  check(static_cast<bool>(simple(middle, points, hints, part)) && part.glyphs.size() == 1 &&
            part.glyphs[0].cluster == 1,
        "only the run's code points are shaped");

  // Refusals.
  ShapedRunOut refused;
  RunShapeHints rtl = hints;
  rtl.direction = Direction::rtl;
  check(hasCode(simple(run, points, rtl, refused), TextShapeError::unsupported_direction) &&
            refused.glyphs.empty(),
        "rtl -> unsupported_direction, nothing shaped");
  RunShapeHints arabic = hints;
  arabic.script = *makeScriptTag("Arab");
  check(hasCode(simple(run, points, arabic, refused), TextShapeError::unsupported_script),
        "an Arabic run -> unsupported_script");
  RunShapeHints cyrillic = hints;
  cyrillic.script = kScriptCyrl;
  check(static_cast<bool>(simple(middle, points, cyrillic, refused)), "Cyrl is allowed");
  const TextRun outside{FontId{kFontA}, 0, 6, 0, 4};
  check(hasCode(simple(outside, points, hints, refused), TextShapeError::invalid_run),
        "a code point range beyond the text -> invalid_run");
  const TextRun reversed{FontId{kFontA}, 0, 6, 2, 1};
  check(hasCode(simple(reversed, points, hints, refused), TextShapeError::invalid_run),
        "a reversed code point range -> invalid_run");

  // A failing source: the output is restored to its size before the call.
  FakeSource failing;
  failing.fail_index_from = 3;
  const SimpleShaper failing_shaper{GlyphSourceView::bind(failing)};
  ShapedRunOut partial;
  partial.glyphs.push_back(ShapedGlyph{});
  check(hasCode(failing_shaper(run, points, hints, partial), FontError::glyph_out_of_range) &&
            partial.glyphs.size() == 1,
        "a source error is returned unchanged and the appended glyphs are removed");

  const SimpleShaper unbound{GlyphSourceView{}};
  check(hasCode(unbound(run, points, hints, refused), TextShapeError::glyph_source_not_bound),
        "a SimpleShaper without a source -> glyph_source_not_bound");
}

// ---------------------------------------------------------------------------------------------
// shapeText end to end

void helloWorld() {
  Env env;
  const auto result = env.run("Hello");
  if (!check(static_cast<bool>(result), "Hello shapes"))
    return;
  check(result->runs.size() == 1 && result->glyphs.size() == 5, "one run of five glyphs");
  const ShapedRun &run = result->runs[0];
  check(run.font == FontId{kFontA} && run.units == FontUnits{1000} &&
            run.direction == Direction::ltr && run.script == kScriptLatn && run.bidi_level == 0 &&
            run.text_begin == 0 && run.text_end == 5 && run.glyph_begin == 0 && run.glyph_end == 5,
        "the framework fills the run metadata");
  // H e l l o -> glyph = code point - 0x1F: 41, 70, 77, 77, 80; advance = 500 + glyph.
  const std::array<std::uint32_t, 5> glyphs{41, 70, 77, 77, 80};
  std::int64_t sum = 0;
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    check(result->glyphs[i].glyph == key(kFontA, glyphs[i]) &&
              result->glyphs[i].x_advance == 500 + static_cast<std::int32_t>(glyphs[i]) &&
              result->glyphs[i].cluster == i,
          "glyph " + std::to_string(i));
    sum += result->glyphs[i].x_advance;
  }
  check(sum == 2845, "the advances add up to 541 + 570 + 577 + 577 + 580 = 2845");
  const FontScale scale{16.0F, false};
  const auto metrics = measureShaped(*result, env.set, scale);
  const auto expected = fontUnitsToPixels(2845, FontUnits{1000}, scale);
  check(metrics && expected && metrics->width == *expected,
        "measureShaped's width is the sum of the fake advances converted by the documented rule");
  check(env.selector.calls == 0, "no fallback was needed");
}

void fallbackRuns() {
  Env env;
  // 'a' (A), a kana (B, 3 bytes), an emoji (C, 4 bytes), 'b' (A).
  const std::string_view text("a\xE3\x81\x82\xF0\x9F\x98\x80"
                              "b",
                              9);
  const auto result = env.run(text);
  if (!check(static_cast<bool>(result), "a fallback text shapes") ||
      !check(result->runs.size() == 4, "four runs"))
    return;
  const std::array<std::uint32_t, 4> fonts{kFontA, kFontB, kFontC, kFontA};
  const std::array<std::uint32_t, 4> ids{66, 3, 1, 67};
  const std::array<std::int32_t, 4> advances{566, 1003, 1501, 567};
  const std::array<std::uint32_t, 4> units{1000, 2048, 1000, 1000};
  for (std::size_t i = 0; i < 4; ++i) {
    const ShapedRun &run = result->runs[i];
    check(run.font.value == fonts[i] && run.units.units_per_em == units[i] &&
              run.glyph_begin == i && run.glyph_end == i + 1,
          "run " + std::to_string(i) + " has its face and units");
    check(result->glyphs[i].glyph == key(fonts[i], ids[i]) &&
              result->glyphs[i].x_advance == advances[i],
          "glyph " + std::to_string(i) + " is the fallback face's cmap entry");
  }
  check(result->glyphs[1].glyph != key(kFontA, 3) &&
            result->glyphs[1].glyph.font != result->glyphs[0].glyph.font,
        "a fallback glyph's key differs from a requested-face key with the same glyph id (#203 "
        "identity)");
  const auto clusters = buildClusters(*result);
  if (!check(static_cast<bool>(clusters) && clusters->size() == 4, "four clusters"))
    return;
  std::uint32_t next = 0;
  for (const ShapedCluster &cluster : *clusters) {
    check(cluster.text_begin == next && cluster.text_end > cluster.text_begin,
          "clusters tile the text");
    next = cluster.text_end;
  }
  check(next == text.size(), "the clusters cover the text exactly");
  check(validate(*result, text.size(), env.set, env.limits).has_value(), "the result validates");
}

void policies() {
  {
    Env env; // notdef: U+4E2D is in no face
    const auto result = env.run("a\xE4\xB8\xAD");
    check(result && result->glyphs.size() == 2 && result->glyphs[1].glyph == key(kFontA, 0) &&
              hasFlag(result->glyphs[1].flags, ShapedGlyphFlags::notdef) &&
              result->glyphs[1].cluster == 1,
          "notdef policy: .notdef of the requested face with the flag");
  }
  {
    Env env;
    const auto result = env.run("a\xE4\xB8\xAD", {.missing = MissingCoverage::error});
    check(hasCode(result, FontError::no_font_covers_codepoint),
          "error policy: no_font_covers_codepoint");
  }
  {
    Env env; // invalid UTF-8 with the error policy and with replacement
    check(hasCode(env.run(std::string_view("a\xFF", 2)), TextShapeError::invalid_utf8),
          "ill-formed text with the error policy -> invalid_utf8");
    const auto replaced = env.run(std::string_view("a\xFF"
                                                   "b",
                                                   3),
                                  {.utf8 = Utf8Policy::replace_fffd});
    check(replaced && replaced->glyphs.size() == 3 && replaced->glyphs[1].glyph == key(kFontA, 0) &&
              replaced->glyphs[1].cluster == 1 && replaced->glyphs[2].cluster == 2,
          "a replaced byte is one notdef glyph and clusters index the original bytes");
  }
  {
    Env env;
    check(hasCode(env.run("a", {.font = FontId{9}}), TextShapeError::unknown_font),
          "an unknown requested font -> unknown_font");
    check(hasCode(env.run("a", {.script = ScriptTag{}}), TextShapeError::unsupported_script),
          "a request with an invalid script is refused by the request validation");
  }
}

void emptyText() {
  Env env;
  CountingShaper counting{&env.simple};
  const auto result = env.runWith(counting, "", SimpleShaper::capabilities());
  check(result && result->glyphs.empty() && result->runs.empty(),
        "an empty text is an empty result");
  check(counting.calls == 0, "the shaper is not called for an empty text");
  SimpleShaper &simple = env.simple;
  const auto unbound = shapeText(makeRequest(""), env.set, FallbackSelector::bind(env.selector),
                                 ShaperView{}, SimpleShaper::capabilities(), env.limits);
  check(hasCode(unbound, TextShapeError::shaper_not_bound),
        "an unbound shaper fails even for an empty text");
  const auto no_selector =
      shapeText(makeRequest("a"), env.set, FallbackSelector{}, ShaperView::bind(simple),
                SimpleShaper::capabilities(), env.limits);
  check(hasCode(no_selector, FontError::selector_not_bound),
        "an unbound selector -> selector_not_bound");
}

void capabilityGate() {
  Env env;
  CountingShaper counting{&env.simple};
  check(hasCode(env.runWith(counting, "abc", SimpleShaper::capabilities(),
                            {.direction = Direction::rtl}),
                TextShapeError::unsupported_direction),
        "rtl for a shaper without bidi -> unsupported_direction");
  check(hasCode(env.runWith(counting, "abc", SimpleShaper::capabilities(),
                            {.script = *makeScriptTag("Arab")}),
                TextShapeError::unsupported_script),
        "Arabic for a shaper without complex_scripts -> unsupported_script");
  check(counting.calls == 0 && env.source.index_calls == 0, "the gate rejects before any shaping");
  // The reference shaper itself refuses what the gate would let through.
  const ShaperCapabilities generous{.kerning = true,
                                    .ligatures = true,
                                    .complex_scripts = true,
                                    .bidi = true,
                                    .script_itemize = true};
  check(hasCode(env.runWith(counting, "abc", generous, {.direction = Direction::rtl}),
                TextShapeError::unsupported_direction),
        "the SimpleShaper refuses rtl itself (its error is returned unchanged)");
  check(hasCode(env.runWith(counting, "abc", generous, {.script = *makeScriptTag("Arab")}),
                TextShapeError::unsupported_script),
        "the SimpleShaper refuses Arabic itself");
  check(env.runWith(counting, "abc", SimpleShaper::capabilities(), {.script = kScriptCyrl})
                .has_value() &&
            env.runWith(counting, "abc", SimpleShaper::capabilities(), {.script = kScriptGrek})
                .has_value() &&
            env.runWith(counting, "abc", SimpleShaper::capabilities(), {.script = kScriptZyyy})
                .has_value() &&
            env.runWith(counting, "abc", SimpleShaper::capabilities(), {.script = kScriptZinh})
                .has_value(),
        "Cyrl, Grek, Zyyy and Zinh are served");
}

// A right-to-left capable shaper built on the SimpleShaper: it shapes in logical order and reverses
// the glyphs into visual order.
struct RtlShaper {
  const SimpleShaper *inner;
  terreate::Result<void> operator()(const TextRun &run, std::span<const DecodedCodepoint> points,
                                    const RunShapeHints &hints, ShapedRunOut &out) const {
    RunShapeHints plain = hints;
    plain.direction = Direction::ltr;
    plain.script = kScriptLatn;
    const std::size_t before = out.glyphs.size();
    if (const auto shaped = (*inner)(run, points, plain, out); !shaped)
      return shaped;
    std::reverse(out.glyphs.begin() + static_cast<std::ptrdiff_t>(before), out.glyphs.end());
    return {};
  }
};

void rtlShaper() {
  Env env;
  RtlShaper rtl{&env.simple};
  const ShaperCapabilities caps{.complex_scripts = true, .bidi = true};
  const auto result = env.runWith(rtl, "abc", caps,
                                  {.direction = Direction::rtl, .script = *makeScriptTag("Arab")});
  if (!check(static_cast<bool>(result) && result->glyphs.size() == 3,
             "an rtl-capable shaper is served"))
    return;
  check(result->runs[0].direction == Direction::rtl && result->runs[0].bidi_level == 1,
        "an rtl run has direction rtl and level 1");
  check(result->glyphs[0].cluster == 2 && result->glyphs[1].cluster == 1 &&
            result->glyphs[2].cluster == 0,
        "visual order: clusters decrease along an rtl run");
  const auto clusters = buildClusters(*result);
  check(clusters && clusters->size() == 3 && (*clusters)[0].text_begin == 2 &&
            (*clusters)[2].text_begin == 0,
        "buildClusters walks the rtl run in visual order");
}

// A shaper that shapes like the SimpleShaper and then breaks one rule of the contract.
enum class Fault : std::uint8_t {
  no_glyphs,
  reversed_clusters,
  glyph_out_of_range,
  negative_advance,
  wrong_font,
  shifted_start,
  cluster_beyond_text,
  flags,
};

struct FaultyShaper {
  const SimpleShaper *inner;
  Fault fault;
  terreate::Result<void> operator()(const TextRun &run, std::span<const DecodedCodepoint> points,
                                    const RunShapeHints &hints, ShapedRunOut &out) const {
    if (fault == Fault::no_glyphs)
      return {};
    if (const auto shaped = (*inner)(run, points, hints, out); !shaped)
      return shaped;
    switch (fault) {
    case Fault::reversed_clusters:
      std::reverse(out.glyphs.begin(), out.glyphs.end());
      break;
    case Fault::glyph_out_of_range:
      out.glyphs.back().glyph.glyph = GlyphId{kGlyphCount};
      break;
    case Fault::negative_advance:
      out.glyphs.front().x_advance = -1;
      break;
    case Fault::wrong_font:
      out.glyphs.front().glyph.font = FontId{kFontC};
      break;
    case Fault::shifted_start:
      out.glyphs.front().cluster += 1;
      break;
    case Fault::cluster_beyond_text:
      out.glyphs.back().cluster = 1000;
      break;
    case Fault::flags:
      out.glyphs.front().flags = std::bit_cast<ShapedGlyphFlags>(std::uint8_t{0x80});
      break;
    case Fault::no_glyphs:
      break;
    }
    return {};
  }
};

void misbehavingShapers() {
  struct Case {
    Fault fault;
    const char *name;
  };
  const std::array<Case, 8> cases{
      {{Fault::no_glyphs, "a run without glyphs"},
       {Fault::reversed_clusters, "clusters that decrease in an ltr run"},
       {Fault::glyph_out_of_range, "a glyph id outside the face"},
       {Fault::negative_advance, "a negative advance"},
       {Fault::wrong_font, "a glyph of another font"},
       {Fault::shifted_start, "a first cluster not at the run start"},
       {Fault::cluster_beyond_text, "a cluster beyond the text"},
       {Fault::flags, "an unknown flag bit"}}};
  for (const Case &item : cases) {
    Env env;
    FaultyShaper faulty{&env.simple, item.fault};
    const auto result = env.runWith(faulty, "abc", SimpleShaper::capabilities());
    failsWith(result, TextShapeError::invalid_shape_result, "breaks the contract",
              std::string(item.name) + " -> invalid_shape_result");
  }
  // The shaper's own error is returned unchanged.
  Env env;
  FakeSource failing;
  failing.fail_index_from = 2;
  const SimpleShaper failing_shaper{GlyphSourceView::bind(failing)};
  FaultyShaper passing{&failing_shaper, Fault::reversed_clusters};
  check(hasCode(env.runWith(passing, "abc", SimpleShaper::capabilities()),
                FontError::glyph_out_of_range),
        "an error of the shaper is returned unchanged");
  // A negative advance from the glyph source is rejected by the validation.
  env.source.negative_advance = true;
  failsWith(env.run("ab"), TextShapeError::invalid_shape_result, "advance",
            "a source with a negative advance -> invalid_shape_result");
}

void limitCases() {
  {
    Env env;
    env.limits.max_glyphs = 4;
    check(hasCode(env.run("abcde"), TextShapeError::limit_exceeded),
          "five glyphs above max_glyphs 4");
    check(env.run("abcd").has_value(), "four glyphs fit a limit of four");
  }
  {
    Env env; // three runs: a kana, a letter, a kana
    env.limits.max_runs = 2;
    check(hasCode(env.run("\xE3\x81\x82"
                          "a\xE3\x81\x82"),
                  TextShapeError::limit_exceeded),
          "three runs above max_runs 2");
  }
  {
    Env env;
    env.limits.max_text_bytes = 3;
    check(hasCode(env.run("abcd"), TextShapeError::text_too_long), "a text above max_text_bytes");
    env.limits.max_text_bytes = 100;
    env.limits.max_codepoints = 2;
    check(hasCode(env.run("abc"), TextShapeError::limit_exceeded),
          "code points above max_codepoints");
  }
  {
    // The glyph limit is enforced before the next run is shaped.
    Env env;
    env.limits.max_glyphs = 1;
    const auto result = env.run("\xE3\x81\x82"
                                "ab\xE3\x81\x82");
    check(hasCode(result, TextShapeError::limit_exceeded), "the limit applies across runs");
    check(env.source.index_calls == 3,
          "shaping stops at the run that exceeds the limit (the last run is not shaped)");
  }
}

// ---------------------------------------------------------------------------------------------
// Property test

struct Lcg {
  std::uint64_t state = 0x9E3779B97F4A7C15ULL;
  std::uint32_t next(std::uint32_t bound) {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>((state >> 33U) % bound);
  }
};

void properties() {
  const std::array<std::string_view, 9> pieces{"a",
                                               "Q",
                                               " ",
                                               "\xC3\xA9",
                                               "\xE3\x81\x82",
                                               "\xF0\x9F\x98\x80",
                                               "\xE4\xB8\xAD",
                                               "\xCC\x81",
                                               "\xE2\x80\x8D"};
  Lcg random;
  for (int round = 0; round < 300; ++round) {
    std::string text;
    const std::uint32_t length = random.next(30);
    for (std::uint32_t i = 0; i < length; ++i)
      text += pieces[random.next(static_cast<std::uint32_t>(pieces.size()))];
    Env env;
    const auto result = env.run(text);
    if (!check(static_cast<bool>(result), "a random text shapes"))
      continue;
    check(validate(*result, text.size(), env.set, env.limits).has_value(), "the result validates");
    const auto clusters = buildClusters(*result);
    if (!check(static_cast<bool>(clusters), "the clusters build"))
      continue;
    std::vector<DecodedCodepoint> points;
    check(static_cast<bool>(decodeUtf8(text, Utf8Policy::error, points, env.limits)), "decodes");
    check(result->glyphs.size() == points.size(), "one glyph per code point");
    // Clusters of the whole result tile the text without overlap (runs are in text order).
    std::uint32_t next = 0;
    std::int64_t cluster_sum = 0;
    for (const ShapedCluster &cluster : *clusters) {
      check(cluster.text_begin == next && cluster.text_end > cluster.text_begin,
            "clusters tile the text without overlap");
      next = cluster.text_end;
      cluster_sum += cluster.advance_x;
    }
    check(next == text.size(), "the clusters cover the text");
    std::int64_t glyph_sum = 0;
    for (const ShapedGlyph &glyph : result->glyphs)
      glyph_sum += glyph.x_advance;
    check(glyph_sum == cluster_sum, "the total advance is the sum of the glyph advances");
  }
}

// ---------------------------------------------------------------------------------------------
// Determinism

constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

template <typename T> void hashValue(std::uint64_t &hash, T value) {
  static_assert(std::is_unsigned_v<T>);
  for (std::size_t i = 0; i < sizeof(T); ++i) {
    hash ^= static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
    hash *= kFnvPrime;
  }
}

std::uint64_t hashResult(const ShapeResult &result) {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, static_cast<std::uint64_t>(result.glyphs.size()));
  for (const ShapedGlyph &glyph : result.glyphs) {
    hashValue(hash, glyph.glyph.font.value);
    hashValue(hash, glyph.glyph.glyph.value);
    hashValue(hash, std::bit_cast<std::uint32_t>(glyph.x_advance));
    hashValue(hash, std::bit_cast<std::uint32_t>(glyph.y_advance));
    hashValue(hash, std::bit_cast<std::uint32_t>(glyph.x_offset));
    hashValue(hash, std::bit_cast<std::uint32_t>(glyph.y_offset));
    hashValue(hash, glyph.cluster);
    hashValue(hash, static_cast<std::uint8_t>(glyph.flags));
  }
  hashValue(hash, static_cast<std::uint64_t>(result.runs.size()));
  for (const ShapedRun &run : result.runs) {
    hashValue(hash, run.font.value);
    hashValue(hash, static_cast<std::uint32_t>(run.units.units_per_em));
    hashValue(hash, static_cast<std::uint8_t>(run.direction));
    hashValue(hash, run.script.value);
    hashValue(hash, run.bidi_level);
    hashValue(hash, run.text_begin);
    hashValue(hash, run.text_end);
    hashValue(hash, run.glyph_begin);
    hashValue(hash, run.glyph_end);
  }
  return hash;
}

std::uint64_t hashClusters(const std::vector<ShapedCluster> &clusters) {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, static_cast<std::uint64_t>(clusters.size()));
  for (const ShapedCluster &cluster : clusters) {
    hashValue(hash, cluster.run);
    hashValue(hash, cluster.text_begin);
    hashValue(hash, cluster.text_end);
    hashValue(hash, cluster.glyph_begin);
    hashValue(hash, cluster.glyph_end);
    hashValue(hash, std::bit_cast<std::uint64_t>(cluster.advance_x));
  }
  return hash;
}

std::string hex(std::uint64_t value) {
  std::array<char, 24> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "0x%016llX", static_cast<unsigned long long>(value));
  return buffer.data();
}

// The input is fixed data and the pipeline is integer-only, so the hashes are the same for every
// compiler and platform; they were captured with the Nix GCC build and are identical in the
// Debian GCC build.
void goldenHash() {
  Env env;
  // Latin, a space, two kana, a space, an emoji, a space, e acute, an uncovered CJK ideograph, "!"
  // and a replaced stray byte.
  std::string text("Hello \xE3\x81\x82\xE3\x81\x84 \xF0\x9F\x98\x80 \xC3\xA9\xE4\xB8\xAD!");
  text.push_back(static_cast<char>(0xFF));
  const auto result = env.run(text, {.utf8 = Utf8Policy::replace_fffd});
  if (!check(static_cast<bool>(result), "the golden text shapes"))
    return;
  const auto clusters = buildClusters(*result);
  if (!check(static_cast<bool>(clusters), "the golden clusters build"))
    return;
  check(hashResult(*result) == 0x7BBA91587433220CULL,
        "golden hash of the shape result: " + hex(hashResult(*result)));
  check(hashClusters(*clusters) == 0x10F4F5FF495FC00CULL,
        "golden hash of the clusters: " + hex(hashClusters(*clusters)));
}

} // namespace

static int run() {
  views();
  capabilityValues();
  simpleDirect();
  helloWorld();
  fallbackRuns();
  policies();
  emptyText();
  capabilityGate();
  rtlShaper();
  misbehavingShapers();
  limitCases();
  properties();
  goldenHash();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: text-shaper=PASS\n", test_name);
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
