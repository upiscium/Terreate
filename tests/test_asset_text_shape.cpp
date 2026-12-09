// #301 (part 1): the text shaping contract. This test links Terreate::Asset alone; it needs no
// Vulkan, no Graphics, no Platform, no display and no font file: every FontSet, ShapeResult and
// UTF-8 byte string is built by hand and every number asserted below was computed by hand from the
// rules documented in text_shape.hpp and docs/architecture/asset.md "Text shaping contract (#301)".
#include <terreate/asset/text_shape.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.text_shape";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, TextShapeError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T> bool hasFontError(const terreate::Result<T> &result, FontError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T>
bool failsWith(const terreate::Result<T> &result, TextShapeError error, const std::string &text,
               const std::string &what) {
  const bool ok =
      hasError(result, error) && result.error().detail().find(text) != std::string::npos;
  return check(ok, what + " (expected '" + text + "', detail '" +
                       (result ? std::string("<success>") : result.error().detail()) + "')");
}

// ---------------------------------------------------------------------------------------------
// Fixtures

constexpr std::uint32_t kFontA = 1; // units_per_em 1000, ascender 750, descender -250, gap 125
constexpr std::uint32_t kFontB = 2; // units_per_em 2048, ascender 1792, descender -768, gap 0
constexpr std::uint32_t kFontC = 3; // units_per_em 1000, ascender 800, descender -200, gap 90

struct FaceSpec {
  std::uint32_t id = 0;
  std::uint16_t upm = 0;
  std::int32_t ascender = 0;
  std::int32_t descender = 0;
  std::int32_t gap = 0;
  std::uint32_t glyphs = 0;
};

FontFace makeFace(const FaceSpec &spec) {
  FontFace face;
  face.id = FontId{spec.id};
  face.units = FontUnits{spec.upm};
  face.metrics.ascender = spec.ascender;
  face.metrics.descender = spec.descender;
  face.metrics.line_gap = spec.gap;
  face.glyph_count = spec.glyphs;
  return face;
}

FontSet makeSet() {
  FontSet set;
  set.faces.push_back(makeFace({kFontA, 1000, 750, -250, 125, 100}));
  set.faces.push_back(makeFace({kFontB, 2048, 1792, -768, 0, 50}));
  set.faces.push_back(makeFace({kFontC, 1000, 800, -200, 90, 10}));
  set.fallback_chain = {FontId{kFontB}};
  return set;
}

struct GlyphSpec {
  GlyphKey key;
  std::int32_t advance;
  std::uint32_t cluster;
};

ShapedGlyph glyph(const GlyphSpec &spec) {
  ShapedGlyph shaped;
  shaped.glyph = spec.key;
  shaped.x_advance = spec.advance;
  shaped.cluster = spec.cluster;
  return shaped;
}

GlyphKey key(std::uint32_t font, std::uint32_t id) { return {FontId{font}, GlyphId{id}}; }

ScriptTag script(const char *text) {
  const auto tag = makeScriptTag(text);
  return tag ? *tag : ScriptTag{};
}

// Run 0: "abc" in font A, ltr, bytes 0..3, clusters 0, 1, 2. Run 1: three two-byte characters
// (bytes 3..9) of an rtl script in font B; the logical clusters 3, 5, 7 are in visual order
// 7, 5, 3. Text size 9.
constexpr std::size_t kBaseTextSize = 9;

ShapeResult baseResult() {
  ShapeResult result;
  result.glyphs = {glyph({key(kFontA, 10), 500, 0}),  glyph({key(kFontA, 11), 250, 1}),
                   glyph({key(kFontA, 12), 750, 2}),  glyph({key(kFontB, 20), 1024, 7}),
                   glyph({key(kFontB, 21), 2048, 5}), glyph({key(kFontB, 22), 512, 3})};
  ShapedRun first;
  first.font = FontId{kFontA};
  first.units = FontUnits{1000};
  first.direction = Direction::ltr;
  first.script = kScriptLatn;
  first.bidi_level = 0;
  first.text_begin = 0;
  first.text_end = 3;
  first.glyph_begin = 0;
  first.glyph_end = 3;
  ShapedRun second;
  second.font = FontId{kFontB};
  second.units = FontUnits{2048};
  second.direction = Direction::rtl;
  second.script = script("Arab");
  second.bidi_level = 1;
  second.text_begin = 3;
  second.text_end = 9;
  second.glyph_begin = 3;
  second.glyph_end = 6;
  result.runs = {first, second};
  return result;
}

ShapeLimits limits() { return defaultShapeLimits(); }

// ---------------------------------------------------------------------------------------------
// Errors, limits, flags

void errorValues() {
  check(static_cast<int>(TextShapeError::invalid_utf8) == 1, "invalid_utf8 is 1");
  check(static_cast<int>(TextShapeError::text_too_long) == 2, "text_too_long is 2");
  check(static_cast<int>(TextShapeError::limit_exceeded) == 3, "limit_exceeded is 3");
  check(static_cast<int>(TextShapeError::invalid_run) == 4, "invalid_run is 4");
  check(static_cast<int>(TextShapeError::unknown_font) == 5, "unknown_font is 5");
  check(static_cast<int>(TextShapeError::unsupported_direction) == 6, "unsupported_direction is 6");
  check(static_cast<int>(TextShapeError::unsupported_script) == 7, "unsupported_script is 7");
  check(static_cast<int>(TextShapeError::invalid_language) == 8, "invalid_language is 8");
  check(static_cast<int>(TextShapeError::invalid_feature) == 9, "invalid_feature is 9");
  check(static_cast<int>(TextShapeError::shaper_not_bound) == 10, "shaper_not_bound is 10");
  check(static_cast<int>(TextShapeError::invalid_shape_result) == 11, "invalid_shape_result is 11");
  check(static_cast<int>(TextShapeError::invalid_policy) == 12, "invalid_policy is 12");
  check(static_cast<int>(TextShapeError::size_overflow) == 13, "size_overflow is 13");
  check(std::string(text_shape_error_category().name()) == "terreate.asset.text_shape",
        "category name");
  check(static_cast<int>(TextShapeError::glyph_source_not_bound) == 14,
        "glyph_source_not_bound is 14");
  for (int value = 1; value <= 14; ++value) {
    const std::string message = text_shape_error_category().message(value);
    check(!message.empty() && message != "unknown text_shape error",
          "every error has a message: " + std::to_string(value));
  }
  const std::error_code code = TextShapeError::invalid_run;
  check(code == make_error_code(TextShapeError::invalid_run), "implicit std::error_code");
  check(Direction::ltr == std::bit_cast<Direction>(std::uint8_t{1}) &&
            Direction::rtl == std::bit_cast<Direction>(std::uint8_t{2}),
        "Direction values start at 1");
  check(static_cast<int>(Utf8Policy::error) == 1 && static_cast<int>(MissingCoverage::notdef) == 1,
        "policies start at 1, so a zero value is not an enumerator");
}

void limitDefaults() {
  const ShapeLimits defaults = defaultShapeLimits();
  check(defaults.max_text_bytes == 65'536 && defaults.max_codepoints == 65'536 &&
            defaults.max_runs == 1'024 && defaults.max_glyphs == 262'144 &&
            defaults.max_features == 32 && defaults.max_language_bytes == 35,
        "default limits");
  const ShapeLimits zero{};
  check(zero.max_text_bytes == 0 && zero.max_glyphs == 0 && zero.max_language_bytes == 0,
        "a value-initialized ShapeLimits permits nothing");
}

void flags() {
  const ShapedGlyphFlags both = ShapedGlyphFlags::unsafe_to_break | ShapedGlyphFlags::notdef;
  check(static_cast<int>(both) == 3, "flags union");
  check(hasFlag(both, ShapedGlyphFlags::notdef) && hasFlag(both, ShapedGlyphFlags::unsafe_to_break),
        "hasFlag finds both");
  check(!hasFlag(ShapedGlyphFlags::none, ShapedGlyphFlags::notdef), "none has no flag");
  check((both & ShapedGlyphFlags::notdef) == ShapedGlyphFlags::notdef, "flags intersection");
  check(hasFlag(ShapedGlyphFlags::none, ShapedGlyphFlags::none), "every set has the empty set");
}

// ---------------------------------------------------------------------------------------------
// Tags

void scriptTags() {
  const auto latn = makeScriptTag("Latn");
  check(latn && *latn == kScriptLatn && latn->value == 0x4C61746EU, "Latn packs big-endian");
  const auto zyyy = makeScriptTag("Zyyy");
  check(zyyy && *zyyy == kScriptZyyy && zyyy->value == 0x5A797979U, "Zyyy");
  const auto zinh = makeScriptTag("Zinh");
  check(zinh && *zinh == kScriptZinh && zinh->value == 0x5A696E68U, "Zinh");
  check(kScriptLatn.valid() && kScriptZyyy.valid() && kScriptZinh.valid(), "constants are valid");
  check(kScriptLatn.chars() == std::array<char, 4>{'L', 'a', 't', 'n'}, "chars");
  check(!ScriptTag{}.valid(), "the zero tag is invalid");
  check(kScriptLatn < kScriptZinh && kScriptZinh < kScriptZyyy, "tags are ordered by value");

  const std::string_view with_nul("Lat\0", 4);
  const std::string_view bad[] = {"latn", "LATN", "Lat",    "Latnn",      "La1n", "",
                                  "L n",  "Lat-", with_nul, "L\xC3\xA4n", "lAtn", "LAtn"};
  for (const std::string_view text : bad) {
    failsWith(makeScriptTag(text), TextShapeError::unsupported_script, "",
              "script tag '" + std::string(text) + "' is refused");
  }
  const ScriptTag lowercase{0x6C61746EU};
  check(!lowercase.valid(), "a lower case first letter is invalid");
}

void languageTags() {
  const ShapeLimits defaults = limits();
  const auto unspecified = makeLanguageTag("", defaults);
  check(unspecified && unspecified->empty() && unspecified->view().empty(),
        "the empty tag is the unspecified language");
  check(LanguageTag{}.empty(), "a default tag is empty");
  const std::string_view valid[] = {"en",      "EN",     "ar-EG", "zh-Hant-TW",       "de-CH-1996",
                                    "sr-Latn", "es-419", "en-a",  "abcdefgh-12345678"};
  for (const std::string_view text : valid) {
    const auto tag = makeLanguageTag(text, defaults);
    check(tag && tag->view() == text && !tag->empty(),
          "language tag '" + std::string(text) + "' is accepted as given (case kept)");
    if (tag)
      check(validate(*tag, defaults).has_value(), "validate accepts '" + std::string(text) + "'");
  }
  const std::string_view invalid[] = {
      "e",         "en-",  "-en",         "en--GB", "en_GB",  "en GB", "123", "en-toolongsub1",
      "x-private", "ençà", "en-\xC3\xA4", "a1",     "en-GB-", "-"};
  for (const std::string_view text : invalid) {
    failsWith(makeLanguageTag(text, defaults), TextShapeError::invalid_language, "",
              "language tag '" + std::string(text) + "' is refused");
  }
  ShapeLimits tight = defaults;
  tight.max_language_bytes = 5;
  check(makeLanguageTag("en-GB", tight).has_value(), "exactly max_language_bytes is accepted");
  failsWith(makeLanguageTag("en-GBR", tight), TextShapeError::invalid_language,
            "max_language_bytes", "one byte over max_language_bytes is refused");
  const auto made = makeLanguageTag("en-GB", defaults);
  check(made && validate(*made, tight).has_value(),
        "validate re-checks against the new limits (fits)");
  tight.max_language_bytes = 4;
  if (made)
    failsWith(validate(*made, tight), TextShapeError::invalid_language, "max_language_bytes",
              "validate re-checks against the new limits (too long)");
  const auto copy = made;
  check(copy && made && *copy == *made, "tags are copyable and compare by text");
  check(std::is_copy_constructible_v<LanguageTag> &&
            std::is_nothrow_move_constructible_v<LanguageTag>,
        "LanguageTag is copyable and movable");
}

// ---------------------------------------------------------------------------------------------
// UTF-8

struct Decoded {
  char32_t cp;
  std::uint32_t offset;
  std::uint8_t length;
};

std::string describe(const std::vector<DecodedCodepoint> &values) {
  std::string text;
  for (const DecodedCodepoint &value : values) {
    text += "(" + std::to_string(static_cast<std::uint32_t>(value.cp)) + "@" +
            std::to_string(value.byte_offset) + "+" + std::to_string(value.byte_length) + ")";
  }
  return text;
}

bool matches(const std::vector<DecodedCodepoint> &actual, const std::vector<Decoded> &expected) {
  if (actual.size() != expected.size())
    return false;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    if (actual[i].cp != expected[i].cp || actual[i].byte_offset != expected[i].offset ||
        actual[i].byte_length != expected[i].length)
      return false;
  }
  return true;
}

ShapeLimits bigLimits() {
  ShapeLimits big = limits();
  big.max_text_bytes = 8'000'000;
  big.max_codepoints = 2'000'000;
  return big;
}

void utf8Valid() {
  struct Case {
    std::string_view bytes;
    char32_t cp;
    std::uint8_t length;
  };
  const Case cases[] = {
      {"A", 0x41, 1},
      {"\x7F", 0x7F, 1},
      {"\xC2\x80", 0x80, 2},
      {"\xC3\xA9", 0xE9, 2},
      {"\xDF\xBF", 0x7FF, 2},
      {"\xE0\xA0\x80", 0x800, 3},
      {"\xE2\x82\xAC", 0x20AC, 3},
      {"\xED\x9F\xBF", 0xD7FF, 3},
      {"\xEE\x80\x80", 0xE000, 3},
      {"\xEF\xBF\xBD", 0xFFFD, 3},
      {"\xEF\xBF\xBF", 0xFFFF, 3},
      {"\xF0\x90\x80\x80", 0x10000, 4},
      {"\xF0\x9F\x98\x80", 0x1F600, 4},
      {"\xF4\x8F\xBF\xBF", 0x10FFFF, 4},
  };
  for (const Case &item : cases) {
    for (const Utf8Policy policy : {Utf8Policy::error, Utf8Policy::replace_fffd}) {
      std::vector<DecodedCodepoint> out;
      const auto result = decodeUtf8(item.bytes, policy, out, limits());
      check(result.has_value() && matches(out, {{item.cp, 0, item.length}}),
            "valid sequence of " + std::to_string(item.length) + " bytes, U+" +
                std::to_string(static_cast<std::uint32_t>(item.cp)) + ": " + describe(out));
    }
  }
  // Mixed text, with a NUL: offsets index the original bytes.
  std::vector<DecodedCodepoint> out;
  const std::string mixed("a\xC3\xA9\0\xE2\x82\xAC\xF0\x9F\x98\x80z", 12);
  check(decodeUtf8(mixed, Utf8Policy::error, out, limits()).has_value() &&
            matches(out, {{0x61, 0, 1},
                          {0xE9, 1, 2},
                          {0, 3, 1},
                          {0x20AC, 4, 3},
                          {0x1F600, 7, 4},
                          {0x7A, 11, 1}}),
        "mixed text offsets: " + describe(out));
  out.assign(3, DecodedCodepoint{});
  check(decodeUtf8("", Utf8Policy::error, out, limits()).has_value() && out.empty(),
        "empty text decodes to nothing and clears out");
}

void utf8RoundTrip() {
  std::string text;
  std::uint32_t count = 0;
  for (std::uint32_t cp = 0; cp <= 0x10FFFF; ++cp) {
    if (cp >= 0xD800 && cp <= 0xDFFF)
      continue;
    if (!check(encodeUtf8(static_cast<char32_t>(cp), text).has_value(), "encode a scalar value"))
      return;
    ++count;
  }
  std::vector<DecodedCodepoint> out;
  const auto result = decodeUtf8(text, Utf8Policy::error, out, bigLimits());
  check(result.has_value() && out.size() == count, "every scalar value round-trips (count)");
  if (!result || out.size() != count)
    return;
  std::uint32_t expected = 0;
  std::uint32_t offset = 0;
  bool ok = true;
  for (const DecodedCodepoint &value : out) {
    if (expected == 0xD800)
      expected = 0xE000;
    const std::uint8_t length = expected < 0x80      ? 1
                                : expected < 0x800   ? 2
                                : expected < 0x10000 ? 3
                                                     : 4;
    ok = ok && value.cp == expected && value.byte_offset == offset && value.byte_length == length;
    offset += length;
    ++expected;
  }
  check(ok, "every scalar value round-trips (values, offsets, lengths)");
  std::string untouched = "x";
  failsWith(encodeUtf8(0xD800, untouched), TextShapeError::invalid_utf8, "",
            "a surrogate is not encoded");
  failsWith(encodeUtf8(0xDFFF, untouched), TextShapeError::invalid_utf8, "",
            "a low surrogate is not encoded");
  failsWith(encodeUtf8(0x110000, untouched), TextShapeError::invalid_utf8, "",
            "above U+10FFFF is not encoded");
  check(untouched == "x", "a failed encode appends nothing");
}

void utf8Invalid() {
  struct Case {
    const char *name;
    std::string_view bytes;
    std::vector<Decoded> expected; // with replace_fffd
    std::uint32_t first_bad;       // with error
  };
  constexpr char32_t fffd = 0xFFFD;
  const std::string_view example("\x61\xF1\x80\x80\xE1\x80\xC2\x62\x80\x63\x80\xBF\x64", 13);
  const std::vector<Case> cases = {
      {"overlong C0 AF", "\xC0\xAF", {{fffd, 0, 1}, {fffd, 1, 1}}, 0},
      {"overlong C1 BF", "\xC1\xBF", {{fffd, 0, 1}, {fffd, 1, 1}}, 0},
      {"overlong E0 80 80", "\xE0\x80\x80", {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}}, 0},
      {"overlong E0 9F BF", "\xE0\x9F\xBF", {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}}, 0},
      {"overlong F0 80 80 80",
       "\xF0\x80\x80\x80",
       {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}, {fffd, 3, 1}},
       0},
      {"surrogate ED A0 80", "\xED\xA0\x80", {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}}, 0},
      {"surrogate ED BF BF", "\xED\xBF\xBF", {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}}, 0},
      {"too large F4 90 80 80",
       "\xF4\x90\x80\x80",
       {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}, {fffd, 3, 1}},
       0},
      {"lead F5", "\xF5\x80\x80\x80", {{fffd, 0, 1}, {fffd, 1, 1}, {fffd, 2, 1}, {fffd, 3, 1}}, 0},
      {"lead FF FE", "\xFF\xFE", {{fffd, 0, 1}, {fffd, 1, 1}}, 0},
      {"truncated 2 of 3 at the end", "\xE2\x82", {{fffd, 0, 2}}, 0},
      {"truncated 1 of 3 at the end", "\xE2", {{fffd, 0, 1}}, 0},
      {"truncated 3 of 4 at the end", "\xF0\x9F\x98", {{fffd, 0, 3}}, 0},
      {"truncated 2 of 3 then ASCII", "\xE2\x82\x41", {{fffd, 0, 2}, {0x41, 2, 1}}, 0},
      {"truncated 2 of 2 then ASCII", "\xC3(", {{fffd, 0, 1}, {0x28, 1, 1}}, 0},
      {"stray continuation 80", "\x80", {{fffd, 0, 1}}, 0},
      {"stray continuation BF after text", "ab\xBF", {{0x61, 0, 1}, {0x62, 1, 1}, {fffd, 2, 1}}, 2},
      {"two stray continuations", "\x80\x80", {{fffd, 0, 1}, {fffd, 1, 1}}, 0},
      {"valid then truncated", "a\xC3", {{0x61, 0, 1}, {fffd, 1, 1}}, 1},
      {"truncated then valid 4-byte",
       "\xE2\x82\xF0\x9F\x98\x80",
       {{fffd, 0, 2}, {0x1F600, 2, 4}},
       0},
      {"Unicode 3.9 example",
       example,
       {{0x61, 0, 1},
        {fffd, 1, 3},
        {fffd, 4, 2},
        {fffd, 6, 1},
        {0x62, 7, 1},
        {fffd, 8, 1},
        {0x63, 9, 1},
        {fffd, 10, 1},
        {fffd, 11, 1},
        {0x64, 12, 1}},
       1},
  };
  for (const Case &item : cases) {
    std::vector<DecodedCodepoint> out;
    const auto replaced = decodeUtf8(item.bytes, Utf8Policy::replace_fffd, out, limits());
    check(replaced.has_value() && matches(out, item.expected),
          std::string("replace_fffd: ") + item.name + " -> " + describe(out));
    out.assign(2, DecodedCodepoint{});
    const auto strict = decodeUtf8(item.bytes, Utf8Policy::error, out, limits());
    failsWith(strict, TextShapeError::invalid_utf8, "offset " + std::to_string(item.first_bad),
              std::string("error: ") + item.name);
    check(out.empty(), std::string("a failed decode leaves out empty: ") + item.name);
  }
}

void utf8Limits() {
  ShapeLimits tight = limits();
  tight.max_text_bytes = 4;
  tight.max_codepoints = 3;
  std::vector<DecodedCodepoint> out;
  check(decodeUtf8("abc", Utf8Policy::error, out, tight).has_value() && out.size() == 3,
        "exactly max_codepoints code points is accepted");
  failsWith(decodeUtf8("abcd", Utf8Policy::error, out, tight), TextShapeError::limit_exceeded,
            "max_codepoints", "one code point over max_codepoints");
  check(out.empty(), "out is empty after limit_exceeded");
  check(decodeUtf8("\xF0\x9F\x98\x80", Utf8Policy::error, out, tight).has_value() &&
            out.size() == 1,
        "exactly max_text_bytes bytes is accepted");
  failsWith(decodeUtf8("abcde", Utf8Policy::error, out, tight), TextShapeError::text_too_long,
            "max_text_bytes", "one byte over max_text_bytes");
  // Replacements count as code points.
  tight.max_text_bytes = 16;
  tight.max_codepoints = 2;
  failsWith(decodeUtf8("\x80\x80\x80", Utf8Policy::replace_fffd, out, tight),
            TextShapeError::limit_exceeded, "max_codepoints", "replacement characters count");
  failsWith(decodeUtf8("a", std::bit_cast<Utf8Policy>(std::uint8_t{0}), out, limits()),
            TextShapeError::invalid_policy, "policy", "a zero policy is refused");
  failsWith(decodeUtf8("a", std::bit_cast<Utf8Policy>(std::uint8_t{3}), out, limits()),
            TextShapeError::invalid_policy, "policy", "an out of range policy is refused");
  const ShapeLimits zero{};
  failsWith(decodeUtf8("a", Utf8Policy::error, out, zero), TextShapeError::text_too_long, "",
            "zero limits refuse any text");
  check(decodeUtf8("", Utf8Policy::error, out, zero).has_value(), "zero limits accept empty text");
}

// ---------------------------------------------------------------------------------------------
// ShapeRequest

ShapeRequest makeRequest(std::string_view text, std::span<const ShapeFeature> features) {
  return {text,          FontId{kFontA}, Direction::ltr,    kScriptLatn,
          LanguageTag{}, features,       Utf8Policy::error, MissingCoverage::notdef};
}

void requestRules() {
  static_assert(!std::is_default_constructible_v<ShapeRequest>,
                "a ShapeRequest needs every policy explicitly");
  static_assert(std::is_copy_constructible_v<ShapeRequest>, "a ShapeRequest is copyable");
  const FontSet set = makeSet();
  const ShapeLimits defaults = limits();
  const std::string text = "hello";
  const std::vector<ShapeFeature> no_features;
  ShapeRequest request = makeRequest(text, no_features);
  check(validate(request, set, defaults).has_value(), "a valid request");

  const auto en = makeLanguageTag("en-GB", defaults);
  const std::array<ShapeFeature, 2> features{ShapeFeature{{'l', 'i', 'g', 'a'}, 0, 0, 5},
                                             ShapeFeature{{'c', 'v', '1', ' '}, 2, 1, 3}};
  const ShapeRequest full{text,
                          FontId{kFontB},
                          Direction::rtl,
                          script("Arab"),
                          en ? *en : LanguageTag{},
                          features,
                          Utf8Policy::replace_fffd,
                          MissingCoverage::error};
  check(validate(full, set, defaults).has_value(), "a request with every optional part");
  check(full.language.view() == "en-GB" && full.features.size() == 2 && full.text == "hello",
        "the constructor stores its arguments");

  ShapeRequest changed = makeRequest(text, no_features);
  changed.font = FontId{0};
  failsWith(validate(changed, set, defaults), TextShapeError::unknown_font, "font 0", "font 0");
  changed = makeRequest(text, no_features);
  changed.font = FontId{9};
  failsWith(validate(changed, set, defaults), TextShapeError::unknown_font, "font 9",
            "unknown font");
  for (const std::uint8_t value : {0, 3, 255}) {
    changed = makeRequest(text, no_features);
    changed.direction = std::bit_cast<Direction>(value);
    failsWith(validate(changed, set, defaults), TextShapeError::unsupported_direction, "direction",
              "direction " + std::to_string(value));
  }
  changed = makeRequest(text, no_features);
  changed.script = ScriptTag{};
  failsWith(validate(changed, set, defaults), TextShapeError::unsupported_script, "script",
            "zero script");
  changed.script = ScriptTag{0x6C61746EU};
  failsWith(validate(changed, set, defaults), TextShapeError::unsupported_script, "script",
            "lower case script");
  changed = makeRequest(text, no_features);
  changed.utf8 = std::bit_cast<Utf8Policy>(std::uint8_t{0});
  failsWith(validate(changed, set, defaults), TextShapeError::invalid_policy, "utf8",
            "utf8 policy 0");
  changed = makeRequest(text, no_features);
  changed.missing = std::bit_cast<MissingCoverage>(std::uint8_t{0});
  failsWith(validate(changed, set, defaults), TextShapeError::invalid_policy, "missing",
            "missing policy 0");
  changed.missing = std::bit_cast<MissingCoverage>(std::uint8_t{7});
  failsWith(validate(changed, set, defaults), TextShapeError::invalid_policy, "missing",
            "missing policy 7");

  // Language: a tag made with roomy limits is re-checked against the limits of validate.
  ShapeLimits tight = defaults;
  tight.max_language_bytes = 4;
  changed = makeRequest(text, no_features);
  changed.language = en ? *en : LanguageTag{};
  failsWith(validate(changed, set, tight), TextShapeError::invalid_language, "max_language_bytes",
            "language longer than the limit");

  // Text limit.
  tight = defaults;
  tight.max_text_bytes = 5;
  check(validate(request, set, tight).has_value(), "text exactly at max_text_bytes");
  tight.max_text_bytes = 4;
  failsWith(validate(request, set, tight), TextShapeError::text_too_long, "max_text_bytes",
            "text over max_text_bytes");

  // Features.
  const auto withFeatures = [&](const std::vector<ShapeFeature> &list) {
    return makeRequest(text, list);
  };
  const std::vector<ShapeFeature> good{{{'k', 'e', 'r', 'n'}, 1, 0, 5},
                                       {{'s', 's', '0', '1'}, 1, 2, 2},
                                       {{'a', 'b', ' ', ' '}, 1, 5, 5}};
  check(validate(withFeatures(good), set, defaults).has_value(),
        "features: padded tags, empty ranges and the whole text are valid");
  struct BadFeature {
    const char *name;
    ShapeFeature feature;
  };
  const BadFeature bad[] = {
      {"leading space", {{' ', 'a', 'b', 'c'}, 1, 0, 1}},
      {"space inside", {{'a', ' ', 'b', 'c'}, 1, 0, 1}},
      {"control character", {{'a', 'b', '\n', 'c'}, 1, 0, 1}},
      {"non-ASCII", {{'a', 'b', 'c', static_cast<char>(0xC3)}, 1, 0, 1}},
      {"NUL", {{'a', 'b', 'c', '\0'}, 1, 0, 1}},
      {"start above end", {{'l', 'i', 'g', 'a'}, 1, 3, 2}},
      {"end above the text size", {{'l', 'i', 'g', 'a'}, 1, 0, 6}},
      {"start above the text size", {{'l', 'i', 'g', 'a'}, 1, 6, 6}},
  };
  for (const BadFeature &item : bad) {
    failsWith(validate(withFeatures({item.feature}), set, defaults),
              TextShapeError::invalid_feature, "feature 0", std::string("feature: ") + item.name);
  }
  failsWith(validate(withFeatures({good[0], bad[0].feature}), set, defaults),
            TextShapeError::invalid_feature, "feature 1", "the index of the bad feature");
  tight = defaults;
  tight.max_features = 2;
  check(validate(withFeatures({good[0], good[1]}), set, tight).has_value(),
        "exactly max_features features");
  failsWith(validate(withFeatures(good), set, tight), TextShapeError::limit_exceeded,
            "max_features", "one feature over max_features");
  // Ill-formed UTF-8 is not found by validate(ShapeRequest): the shaper's decodeUtf8 finds it.
  const std::string bad_utf8 = "a\xFF";
  check(validate(makeRequest(bad_utf8, no_features), set, defaults).has_value(),
        "validate(ShapeRequest) does not decode the text");
}

// ---------------------------------------------------------------------------------------------
// ShapeResult validation

void expectInvalid(const std::string &name, const std::function<void(ShapeResult &)> &mutate,
                   TextShapeError error, const std::string &detail,
                   std::size_t text_size = kBaseTextSize) {
  const FontSet set = makeSet();
  ShapeResult result = baseResult();
  mutate(result);
  failsWith(validate(result, text_size, set, limits()), error, detail, name);
}

void validateResultRules() {
  const FontSet set = makeSet();
  const ShapeLimits defaults = limits();
  const ShapeResult base = baseResult();
  check(validate(base, set, defaults).has_value(), "the base result is valid");
  check(validate(base, kBaseTextSize, set, defaults).has_value(),
        "the base result is valid for its text size");
  check(validate(ShapeResult{}, set, defaults).has_value(), "an empty result is valid");
  check(validate(ShapeResult{}, 0, set, defaults).has_value(),
        "an empty result is valid for an empty text");

  // Limits.
  ShapeLimits tight = defaults;
  tight.max_runs = 2;
  check(validate(base, set, tight).has_value(), "exactly max_runs");
  tight.max_runs = 1;
  failsWith(validate(base, set, tight), TextShapeError::limit_exceeded, "max_runs",
            "over max_runs");
  tight = defaults;
  tight.max_glyphs = 6;
  check(validate(base, set, tight).has_value(), "exactly max_glyphs");
  tight.max_glyphs = 5;
  failsWith(validate(base, set, tight), TextShapeError::limit_exceeded, "max_glyphs",
            "over max_glyphs");
  tight = defaults;
  tight.max_text_bytes = 8;
  failsWith(validate(base, kBaseTextSize, set, tight), TextShapeError::text_too_long,
            "max_text_bytes", "text size over max_text_bytes");
  check(validate(base, set, tight).has_value(),
        "without a text size max_text_bytes is not checked");

  // Runs.
  expectInvalid(
      "direction 0",
      [](ShapeResult &r) { r.runs[1].direction = std::bit_cast<Direction>(std::uint8_t{0}); },
      TextShapeError::unsupported_direction, "run 1");
  expectInvalid(
      "direction 3",
      [](ShapeResult &r) { r.runs[0].direction = std::bit_cast<Direction>(std::uint8_t{3}); },
      TextShapeError::unsupported_direction, "run 0");
  expectInvalid(
      "script 0", [](ShapeResult &r) { r.runs[1].script = ScriptTag{}; },
      TextShapeError::unsupported_script, "run 1");
  expectInvalid(
      "empty glyph range", [](ShapeResult &r) { r.runs[0].glyph_end = 0; },
      TextShapeError::invalid_run, "run 0: glyph range [0, 0)");
  expectInvalid(
      "reversed glyph range", [](ShapeResult &r) { r.runs[1].glyph_end = 2; },
      TextShapeError::invalid_run, "run 1: glyph range");
  expectInvalid(
      "glyph range past the glyphs", [](ShapeResult &r) { r.runs[1].glyph_end = 7; },
      TextShapeError::invalid_run, "reaches past the 6 glyphs");
  expectInvalid(
      "gap between runs", [](ShapeResult &r) { r.runs[0].glyph_end = 2; },
      TextShapeError::invalid_run, "run 1: glyph range starts at 3");
  expectInvalid(
      "overlapping glyph ranges", [](ShapeResult &r) { r.runs[1].glyph_begin = 2; },
      TextShapeError::invalid_run, "run 1: glyph range starts at 2");
  expectInvalid(
      "first run not at glyph 0", [](ShapeResult &r) { r.runs[0].glyph_begin = 1; },
      TextShapeError::invalid_run, "run 0: glyph range starts at 1");
  expectInvalid(
      "a glyph in no run",
      [](ShapeResult &r) { r.glyphs.push_back(glyph({key(kFontA, 1), 1, 0})); },
      TextShapeError::invalid_shape_result, "glyph 6 and the glyphs after it belong to no run");
  expectInvalid(
      "empty text range", [](ShapeResult &r) { r.runs[0].text_end = 0; },
      TextShapeError::invalid_run, "run 0: text range [0, 0)");
  expectInvalid(
      "reversed text range", [](ShapeResult &r) { r.runs[1].text_end = 2; },
      TextShapeError::invalid_run, "run 1: text range");
  expectInvalid(
      "text range past the text", [](ShapeResult &r) { r.runs[1].text_end = 10; },
      TextShapeError::invalid_run, "past the text of 9 bytes");
  expectInvalid(
      "text range past a smaller text", [](ShapeResult &) {}, TextShapeError::invalid_run,
      "past the text of 8 bytes", 8);
  expectInvalid(
      "a run containing another", [](ShapeResult &r) { r.runs[0].text_end = 9; },
      TextShapeError::invalid_run, "have overlapping text ranges");
  expectInvalid(
      "overlapping text ranges", [](ShapeResult &r) { r.runs[1].text_begin = 2; },
      TextShapeError::invalid_run, "run 0 and run 1 have overlapping text ranges");
  expectInvalid(
      "ltr with an odd bidi level", [](ShapeResult &r) { r.runs[0].bidi_level = 1; },
      TextShapeError::invalid_run, "bidi_level 1");
  expectInvalid(
      "rtl with an even bidi level", [](ShapeResult &r) { r.runs[1].bidi_level = 0; },
      TextShapeError::invalid_run, "bidi_level 0");
  expectInvalid(
      "bidi level above 125", [](ShapeResult &r) { r.runs[0].bidi_level = 126; },
      TextShapeError::invalid_run, "bidi_level 126");
  expectInvalid(
      "unknown run font", [](ShapeResult &r) { r.runs[1].font = FontId{9}; },
      TextShapeError::unknown_font, "run 1: font 9");
  expectInvalid(
      "run font 0", [](ShapeResult &r) { r.runs[0].font = FontId{0}; },
      TextShapeError::unknown_font, "run 0: font 0");
  expectInvalid(
      "units differ from the face", [](ShapeResult &r) { r.runs[1].units = FontUnits{1000}; },
      TextShapeError::invalid_run, "run 1: units_per_em 1000 differs from the face's 2048");

  // Glyphs.
  expectInvalid(
      "unknown glyph font", [](ShapeResult &r) { r.glyphs[4].glyph.font = FontId{9}; },
      TextShapeError::unknown_font, "glyph 4 (run 1)");
  expectInvalid(
      "glyph font differs from the run font",
      [](ShapeResult &r) { r.glyphs[1].glyph.font = FontId{kFontB}; },
      TextShapeError::invalid_shape_result,
      "glyph 1 (run 0): font 2 differs from the run's font 1");
  expectInvalid(
      "glyph id at glyph_count", [](ShapeResult &r) { r.glyphs[2].glyph.glyph = GlyphId{100}; },
      TextShapeError::invalid_shape_result, "glyph 2 (run 0): glyph 100 is not below");
  expectInvalid(
      "glyph id above glyph_count", [](ShapeResult &r) { r.glyphs[5].glyph.glyph = GlyphId{50}; },
      TextShapeError::invalid_shape_result, "glyph 5 (run 1): glyph 50 is not below");
  expectInvalid(
      "negative x_advance", [](ShapeResult &r) { r.glyphs[0].x_advance = -1; },
      TextShapeError::invalid_shape_result, "glyph 0 (run 0): x_advance is negative");
  expectInvalid(
      "y_advance", [](ShapeResult &r) { r.glyphs[3].y_advance = 1; },
      TextShapeError::invalid_shape_result, "glyph 3 (run 1): y_advance is not 0");
  expectInvalid(
      "unknown flag bit",
      [](ShapeResult &r) { r.glyphs[3].flags = std::bit_cast<ShapedGlyphFlags>(std::uint8_t{4}); },
      TextShapeError::invalid_shape_result, "glyph 3 (run 1): flags");
  // Offsets and flags that are allowed.
  ShapeResult allowed = baseResult();
  allowed.glyphs[0].x_offset = -300;
  allowed.glyphs[0].y_offset = 400;
  allowed.glyphs[1].flags = ShapedGlyphFlags::unsafe_to_break | ShapedGlyphFlags::notdef;
  allowed.glyphs[2].x_advance = 0;
  check(validate(allowed, kBaseTextSize, set, defaults).has_value(),
        "offsets of any sign, both flags and a zero advance are valid");

  // Clusters.
  expectInvalid(
      "cluster below text_begin", [](ShapeResult &r) { r.glyphs[5].cluster = 2; },
      TextShapeError::invalid_shape_result, "glyph 5 (run 1): cluster 2 is outside");
  expectInvalid(
      "cluster at text_end", [](ShapeResult &r) { r.glyphs[2].cluster = 3; },
      TextShapeError::invalid_shape_result, "glyph 2 (run 0): cluster 3 is outside");
  expectInvalid(
      "ltr cluster decreases", [](ShapeResult &r) { r.glyphs[2].cluster = 0; },
      TextShapeError::invalid_shape_result,
      "glyph 2 (run 0): cluster 0 after 1 decreases in an ltr run");
  expectInvalid(
      "rtl cluster increases", [](ShapeResult &r) { r.glyphs[4].cluster = 8; },
      TextShapeError::invalid_shape_result,
      "glyph 4 (run 1): cluster 8 after 7 increases in an rtl run");
  expectInvalid(
      "ltr first cluster not at text_begin", [](ShapeResult &r) { r.glyphs[0].cluster = 1; },
      TextShapeError::invalid_shape_result,
      "run 0: the first cluster starts at 1, not at text_begin 0");
  expectInvalid(
      "rtl logically first cluster not at text_begin",
      [](ShapeResult &r) { r.glyphs[5].cluster = 4; }, TextShapeError::invalid_shape_result,
      "run 1: the first cluster starts at 4, not at text_begin 3");
  // The rtl run in visual order of an ltr run (increasing) is rejected: 3, 5, 7.
  expectInvalid(
      "rtl run in logical order",
      [](ShapeResult &r) {
        r.glyphs[3].cluster = 3;
        r.glyphs[5].cluster = 7;
      },
      TextShapeError::invalid_shape_result, "increases in an rtl run");

  // The first violation is reported: a run problem comes before a glyph problem.
  ShapeResult both = baseResult();
  both.glyphs[0].x_advance = -1;
  both.runs[1].bidi_level = 0;
  failsWith(validate(both, set, defaults), TextShapeError::invalid_run, "run 1",
            "run rules are checked before glyph rules");
}

// ---------------------------------------------------------------------------------------------
// Clusters

struct ExpectedCluster {
  std::uint32_t run;
  std::uint32_t text_begin;
  std::uint32_t text_end;
  std::uint32_t glyph_begin;
  std::uint32_t glyph_end;
  std::int64_t advance;
};

bool sameClusters(const std::vector<ShapedCluster> &actual,
                  const std::vector<ExpectedCluster> &expected) {
  if (actual.size() != expected.size())
    return false;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    const ShapedCluster &a = actual[i];
    const ExpectedCluster &e = expected[i];
    if (a.run != e.run || a.text_begin != e.text_begin || a.text_end != e.text_end ||
        a.glyph_begin != e.glyph_begin || a.glyph_end != e.glyph_end || a.advance_x != e.advance)
      return false;
  }
  return true;
}

std::string describe(const std::vector<ShapedCluster> &clusters) {
  std::string text;
  for (const ShapedCluster &c : clusters) {
    text += "(run " + std::to_string(c.run) + " text " + std::to_string(c.text_begin) + ".." +
            std::to_string(c.text_end) + " glyphs " + std::to_string(c.glyph_begin) + ".." +
            std::to_string(c.glyph_end) + " adv " + std::to_string(c.advance_x) + ")";
  }
  return text;
}

struct Extent {
  std::uint32_t text_end;
  std::uint32_t glyph_end;
};

ShapedRun simpleRun(FontId font, Direction direction, const Extent &extent) {
  ShapedRun run;
  run.font = font;
  run.units = FontUnits{kFontA == font.value ? std::uint16_t{1000} : std::uint16_t{2048}};
  run.direction = direction;
  run.script = kScriptLatn;
  run.bidi_level = direction == Direction::rtl ? 1 : 0;
  run.text_begin = 0;
  run.text_end = extent.text_end;
  run.glyph_begin = 0;
  run.glyph_end = extent.glyph_end;
  return run;
}

void clusterCases() {
  const FontSet set = makeSet();
  // "abc", clusters 0, 1, 2 (the base result's first run, and the whole base result).
  const auto clusters = buildClusters(baseResult());
  check(clusters.has_value() && sameClusters(*clusters, {{0, 0, 1, 0, 1, 500},
                                                         {0, 1, 2, 1, 2, 250},
                                                         {0, 2, 3, 2, 3, 750},
                                                         {1, 7, 9, 3, 4, 1024},
                                                         {1, 5, 7, 4, 5, 2048},
                                                         {1, 3, 5, 5, 6, 512}}),
        "ltr 'abc' and an rtl run of three 2-byte characters: " +
            (clusters ? describe(*clusters) : "failed"));

  // A ligature: "fix", glyph 0 stands for "fi" (bytes 0..2) and glyph 1 for "x".
  ShapeResult ligature;
  ligature.glyphs = {glyph({key(kFontA, 30), 800, 0}), glyph({key(kFontA, 31), 400, 2})};
  ligature.runs = {simpleRun(FontId{kFontA}, Direction::ltr, {3, 2})};
  check(validate(ligature, 3, set, limits()).has_value(), "the ligature result is valid");
  const auto ligature_clusters = buildClusters(ligature);
  check(ligature_clusters.has_value() &&
            sameClusters(*ligature_clusters, {{0, 0, 2, 0, 1, 800}, {0, 2, 3, 1, 2, 400}}),
        "a ligature glyph is one cluster of two characters: " +
            (ligature_clusters ? describe(*ligature_clusters) : "failed"));

  // One character (2 bytes) that makes two glyphs, then 'a'.
  ShapeResult split;
  split.glyphs = {glyph({key(kFontA, 40), 300, 0}), glyph({key(kFontA, 41), 200, 0}),
                  glyph({key(kFontA, 42), 500, 2})};
  split.runs = {simpleRun(FontId{kFontA}, Direction::ltr, {3, 3})};
  check(validate(split, 3, set, limits()).has_value(), "the split-character result is valid");
  const auto split_clusters = buildClusters(split);
  check(split_clusters.has_value() &&
            sameClusters(*split_clusters, {{0, 0, 2, 0, 2, 500}, {0, 2, 3, 2, 3, 500}}),
        "one character with two glyphs is one cluster with two glyphs: " +
            (split_clusters ? describe(*split_clusters) : "failed"));

  // rtl ligature and rtl split: text "AB" (4 bytes, 2 each) shaped rtl as 'B' (2 glyphs) then
  // 'A' (1 glyph): visual order B1 B2 A.
  ShapeResult rtl;
  rtl.glyphs = {glyph({key(kFontB, 5), 100, 2}), glyph({key(kFontB, 6), 50, 2}),
                glyph({key(kFontB, 7), 70, 0})};
  rtl.runs = {simpleRun(FontId{kFontB}, Direction::rtl, {4, 3})};
  check(validate(rtl, 4, set, limits()).has_value(), "the rtl split result is valid");
  const auto rtl_clusters = buildClusters(rtl);
  check(rtl_clusters.has_value() &&
            sameClusters(*rtl_clusters, {{0, 2, 4, 0, 2, 150}, {0, 0, 2, 2, 3, 70}}),
        "an rtl cluster with two glyphs: " + (rtl_clusters ? describe(*rtl_clusters) : "failed"));

  // Edge cases: a single glyph; an empty result.
  ShapeResult single;
  single.glyphs = {glyph({key(kFontA, 1), 9, 0})};
  single.runs = {simpleRun(FontId{kFontA}, Direction::rtl, {5, 1})};
  const auto one = buildClusters(single);
  check(one.has_value() && sameClusters(*one, {{0, 0, 5, 0, 1, 9}}),
        "one glyph covers the run's text");
  const auto none = buildClusters(ShapeResult{});
  check(none.has_value() && none->empty(), "an empty result has no clusters");

  // buildClusters checks the structure it relies on.
  ShapeResult broken = baseResult();
  broken.glyphs[2].cluster = 0;
  failsWith(buildClusters(broken), TextShapeError::invalid_shape_result, "decreases",
            "decreasing cluster");
  broken = baseResult();
  broken.runs[1].glyph_begin = 4;
  failsWith(buildClusters(broken), TextShapeError::invalid_run, "run 1", "non-contiguous runs");
  broken = baseResult();
  broken.glyphs.push_back(glyph({key(kFontA, 1), 1, 0}));
  failsWith(buildClusters(broken), TextShapeError::invalid_shape_result, "belong to no run",
            "a glyph in no run");
}

// A fixed-seed linear congruential generator (Knuth's MMIX constants).
class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  std::uint32_t next(std::uint32_t bound) {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>((state_ >> 33U) % bound);
  }

private:
  std::uint64_t state_;
};

struct Synthetic {
  ShapeResult result;
  std::size_t text_size = 0;
  std::vector<ExpectedCluster> expected;
};

// Builds a valid result from random cluster partitions; the expected clusters are computed from
// the construction, not by buildClusters.
Synthetic randomResult(Lcg &rng) {
  Synthetic synthetic;
  const std::uint32_t run_count = 1 + rng.next(4);
  std::uint32_t text_pos = 0;
  for (std::uint32_t r = 0; r < run_count; ++r) {
    const bool rtl = rng.next(2) == 0;
    const std::uint32_t font = 1 + rng.next(2);
    const std::uint32_t text_len = 1 + rng.next(12);
    struct Unit {
      std::uint32_t begin;
      std::uint32_t end;
      std::uint32_t glyphs;
    };
    std::vector<Unit> units;
    for (std::uint32_t p = 0; p < text_len; ++p) {
      if (p == 0 || rng.next(2) == 0)
        units.push_back({text_pos + p, text_pos + text_len, 1 + rng.next(3)});
    }
    // A unit ends where the next one (in logical order) begins; the last ends with the run.
    for (std::size_t i = 0; i + 1 < units.size(); ++i)
      units[i].end = units[i + 1].begin;
    if (rtl)
      std::ranges::reverse(units);
    ShapedRun run;
    run.font = FontId{font};
    run.units = FontUnits{font == kFontA ? std::uint16_t{1000} : std::uint16_t{2048}};
    run.direction = rtl ? Direction::rtl : Direction::ltr;
    run.script = kScriptLatn;
    run.bidi_level = rtl ? 1 : 0;
    run.text_begin = text_pos;
    run.text_end = text_pos + text_len;
    run.glyph_begin = static_cast<std::uint32_t>(synthetic.result.glyphs.size());
    const std::uint32_t glyph_count = font == kFontA ? 100 : 50;
    for (const Unit &unit : units) {
      ExpectedCluster expected{r,        unit.begin,
                               unit.end, static_cast<std::uint32_t>(synthetic.result.glyphs.size()),
                               0,        0};
      for (std::uint32_t g = 0; g < unit.glyphs; ++g) {
        const auto advance = static_cast<std::int32_t>(rng.next(2000));
        synthetic.result.glyphs.push_back(
            glyph({key(font, rng.next(glyph_count)), advance, unit.begin}));
        expected.advance += advance;
      }
      expected.glyph_end = static_cast<std::uint32_t>(synthetic.result.glyphs.size());
      synthetic.expected.push_back(expected);
    }
    run.glyph_end = static_cast<std::uint32_t>(synthetic.result.glyphs.size());
    synthetic.result.runs.push_back(run);
    text_pos += text_len;
  }
  synthetic.text_size = text_pos;
  return synthetic;
}

void clusterProperties() {
  const FontSet set = makeSet();
  Lcg rng(0x5EED301ULL);
  int cases_run = 0;
  for (int iteration = 0; iteration < 400; ++iteration) {
    const Synthetic synthetic = randomResult(rng);
    const std::string name = "random result " + std::to_string(iteration);
    if (!check(validate(synthetic.result, synthetic.text_size, set, limits()).has_value(),
               name + " is valid"))
      continue;
    const auto clusters = buildClusters(synthetic.result);
    if (!check(clusters.has_value(), name + ": buildClusters succeeds"))
      continue;
    ++cases_run;
    check(sameClusters(*clusters, synthetic.expected),
          name + ": clusters equal the construction: " + describe(*clusters));
    // Properties, independent of the construction.
    std::uint32_t next_glyph = 0;
    bool glyphs_partition = true;
    for (const ShapedCluster &c : *clusters) {
      glyphs_partition = glyphs_partition && c.glyph_begin == next_glyph &&
                         c.glyph_end > c.glyph_begin && c.text_end > c.text_begin;
      next_glyph = c.glyph_end;
    }
    check(glyphs_partition && next_glyph == synthetic.result.glyphs.size(),
          name + ": cluster glyph ranges partition the glyphs");
    for (std::size_t r = 0; r < synthetic.result.runs.size(); ++r) {
      const ShapedRun &run = synthetic.result.runs[r];
      std::vector<ShapedCluster> mine;
      for (const ShapedCluster &c : *clusters)
        if (c.run == r)
          mine.push_back(c);
      // Monotone along the run, in visual order.
      bool monotone = !mine.empty();
      for (std::size_t i = 1; i < mine.size(); ++i) {
        monotone = monotone &&
                   (run.direction == Direction::ltr ? mine[i].text_begin >= mine[i - 1].text_end
                                                    : mine[i].text_end <= mine[i - 1].text_begin);
      }
      check(monotone, name + ": run " + std::to_string(r) + " is monotone without overlap");
      // Covering: sort by text_begin, ranges tile [text_begin, text_end).
      std::ranges::sort(mine, {}, &ShapedCluster::text_begin);
      std::uint32_t cursor = run.text_begin;
      bool covers = true;
      for (const ShapedCluster &c : mine) {
        covers = covers && c.text_begin == cursor;
        cursor = c.text_end;
      }
      check(covers && cursor == run.text_end,
            name + ": run " + std::to_string(r) + " is covered exactly once");
    }
  }
  check(cases_run == 400, "all random cases ran");
}

// ---------------------------------------------------------------------------------------------
// Measurement

void measureCases() {
  const FontSet set = makeSet();
  const FontScale scale{16.0F, false};
  // Run 0: font A (1000): advance 1500 -> 24 px; ascent 750 -> 12, descent 250 -> 4, gap 125 -> 2.
  // Run 1: font B (2048): advance 3584 -> 28 px; ascent 1792 -> 14, descent 768 -> 6, gap 0.
  const auto both = measureShaped(baseResult(), set, scale);
  check(both.has_value() && both->width == 52.0F && both->ascent == 14.0F &&
            both->descent == 6.0F && both->line_height == 22.0F,
        "two runs: width 52, ascent 14, descent 6, line height 22");

  ShapeResult first_only = baseResult();
  first_only.glyphs.resize(3);
  first_only.runs.resize(1);
  const auto one = measureShaped(first_only, set, scale);
  check(one.has_value() && one->width == 24.0F && one->ascent == 12.0F && one->descent == 4.0F &&
            one->line_height == 18.0F,
        "font A alone: width 24, ascent 12, descent 4, line height 18");
  const auto converted = fontUnitsToPixels(1500, FontUnits{1000}, scale);
  check(one && converted && one->width == *converted,
        "a single run's width equals fontUnitsToPixels");

  // Runs in another order: the taller face first and the unsorted text ranges are valid, and the
  // maxima do not depend on the order.
  ShapeResult swapped = baseResult();
  std::swap(swapped.runs[0], swapped.runs[1]);
  swapped.runs[0].glyph_begin = 0;
  swapped.runs[0].glyph_end = 3;
  swapped.runs[1].glyph_begin = 3;
  swapped.runs[1].glyph_end = 6;
  for (std::size_t i = 0; i < 3; ++i)
    std::swap(swapped.glyphs[i], swapped.glyphs[i + 3]);
  check(validate(swapped, kBaseTextSize, set, limits()).has_value(),
        "runs with unsorted text ranges are valid");
  const auto swapped_measure = measureShaped(swapped, set, scale);
  check(swapped_measure && both && *swapped_measure == *both,
        "maxima and width do not depend on the run order");

  // A face whose numbers are not exact in binary: 800 / -200 / 90 at 16 px = 12.8 / 3.2 / 1.44.
  ShapeResult inexact;
  inexact.glyphs = {glyph({key(kFontC, 1), 333, 0}), glyph({key(kFontC, 2), 334, 1})};
  ShapedRun run = simpleRun(FontId{kFontC}, Direction::ltr, {2, 2});
  run.units = FontUnits{1000};
  inexact.runs = {run};
  const auto rounded = measureShaped(inexact, set, scale);
  check(rounded.has_value() && rounded->width == 10.672F && rounded->ascent == 12.8F &&
            rounded->descent == 3.2F && rounded->line_height == 17.44F,
        "inexact face: width 10.672, ascent 12.8, descent 3.2, line height 17.44");

  // The same measurement of an rtl run gives the same numbers (only advances count).
  ShapeResult rtl_run;
  rtl_run.glyphs = {glyph({key(kFontA, 1), 500, 1}), glyph({key(kFontA, 2), 250, 0})};
  rtl_run.runs = {simpleRun(FontId{kFontA}, Direction::rtl, {2, 2})};
  const auto rtl_measure = measureShaped(rtl_run, set, scale);
  check(rtl_measure.has_value() && rtl_measure->width == 12.0F,
        "an rtl run: width (500 + 250) * 16 / 1000 = 12");

  // Offsets and y_offset do not change the width.
  ShapeResult offset = first_only;
  offset.glyphs[0].x_offset = 999;
  offset.glyphs[1].y_offset = -999;
  const auto with_offsets = measureShaped(offset, set, scale);
  check(with_offsets && one && *with_offsets == *one, "offsets do not count");

  // Another scale.
  const auto big = measureShaped(first_only, set, FontScale{32.0F, true});
  check(big.has_value() && big->width == 48.0F && big->ascent == 24.0F && big->descent == 8.0F &&
            big->line_height == 36.0F,
        "scale 32 doubles everything and ignores the hinting hint");

  // A positive descender is not clamped.
  FontSet odd = makeSet();
  odd.faces[0].metrics.descender = 100;
  odd.faces[0].metrics.ascender = 500;
  const auto flipped = measureShaped(first_only, odd, scale);
  check(flipped.has_value() && flipped->ascent == 8.0F && flipped->descent == -1.6F &&
            flipped->line_height == 8.4F,
        "a positive descender gives a negative descent");

  // No runs.
  const auto empty = measureShaped(ShapeResult{}, set, scale);
  check(empty.has_value() && *empty == TextMetrics{}, "an empty result measures all zeros");
}

void measureFailures() {
  const FontSet set = makeSet();
  const FontScale scale{16.0F, false};
  ShapeResult first_only = baseResult();
  first_only.glyphs.resize(3);
  first_only.runs.resize(1);
  check(hasFontError(measureShaped(first_only, set, FontScale{0.0F, false}),
                     FontError::invalid_scale),
        "scale 0 is invalid_scale");
  check(hasFontError(measureShaped(first_only, set, FontScale{-1.0F, false}),
                     FontError::invalid_scale),
        "a negative scale is invalid_scale");
  check(hasFontError(measureShaped(first_only, set,
                                   FontScale{std::numeric_limits<float>::infinity(), false}),
                     FontError::invalid_scale),
        "an infinite scale is invalid_scale");
  ShapeResult unknown = first_only;
  unknown.runs[0].font = FontId{9};
  failsWith(measureShaped(unknown, set, scale), TextShapeError::unknown_font, "run 0: font 9",
            "unknown font");
  ShapeResult units = first_only;
  units.runs[0].units = FontUnits{1024};
  failsWith(measureShaped(units, set, scale), TextShapeError::invalid_run, "units_per_em",
            "units mismatch");
  ShapeResult ranges = first_only;
  ranges.runs[0].glyph_end = 9;
  failsWith(measureShaped(ranges, set, scale), TextShapeError::invalid_run, "reaches past",
            "bad range");
  ShapeResult orphan = first_only;
  orphan.glyphs.push_back(glyph({key(kFontA, 1), 1, 0}));
  failsWith(measureShaped(orphan, set, scale), TextShapeError::invalid_shape_result,
            "belong to no run", "an orphan glyph");
  FontSet zero = makeSet();
  zero.faces[0].units = FontUnits{0};
  ShapeResult zero_units = first_only;
  zero_units.runs[0].units = FontUnits{0};
  check(hasFontError(measureShaped(zero_units, zero, scale), FontError::zero_units_per_em),
        "units_per_em 0 is zero_units_per_em");
  // Overflow of float.
  ShapeResult huge = first_only;
  huge.glyphs[0].x_advance = 2'000'000'000;
  failsWith(measureShaped(huge, set, FontScale{3.0e38F, false}), TextShapeError::size_overflow,
            "width", "a width beyond float");
  // A large advance sum keeps int64 precision: 3 glyphs of 2e9 units is above int32.
  ShapeResult wide = first_only;
  for (ShapedGlyph &g : wide.glyphs)
    g.x_advance = 2'000'000'000;
  const auto wide_measure = measureShaped(wide, set, FontScale{1000.0F, false});
  check(wide_measure.has_value() && wide_measure->width == 6.0e9F,
        "an advance sum above int32 is measured in int64 (3 * 2e9 units at 1 px per unit)");
}

// ---------------------------------------------------------------------------------------------
// Determinism

constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

void hashByte(std::uint64_t &hash, std::uint8_t byte) {
  hash ^= byte;
  hash *= kFnvPrime;
}

// Hashes the bytes of an unsigned integer, least significant byte first.
template <typename T> void hashValue(std::uint64_t &hash, T value) {
  static_assert(std::is_unsigned_v<T>);
  for (std::size_t i = 0; i < sizeof(T); ++i)
    hashByte(hash, static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU));
}

void hashFloat(std::uint64_t &hash, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof bits);
  hashValue(hash, bits);
}

std::uint64_t hashResult(const ShapeResult &result) {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, static_cast<std::uint64_t>(result.glyphs.size()));
  for (const ShapedGlyph &g : result.glyphs) {
    hashValue(hash, g.glyph.font.value);
    hashValue(hash, g.glyph.glyph.value);
    hashValue(hash, static_cast<std::uint32_t>(g.x_advance));
    hashValue(hash, static_cast<std::uint32_t>(g.y_advance));
    hashValue(hash, static_cast<std::uint32_t>(g.x_offset));
    hashValue(hash, static_cast<std::uint32_t>(g.y_offset));
    hashValue(hash, g.cluster);
    hashValue(hash, static_cast<std::uint8_t>(g.flags));
  }
  hashValue(hash, static_cast<std::uint64_t>(result.runs.size()));
  for (const ShapedRun &run : result.runs) {
    hashValue(hash, run.font.value);
    hashValue(hash, run.units.units_per_em);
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
  for (const ShapedCluster &c : clusters) {
    hashValue(hash, c.run);
    hashValue(hash, c.text_begin);
    hashValue(hash, c.text_end);
    hashValue(hash, c.glyph_begin);
    hashValue(hash, c.glyph_end);
    hashValue(hash, static_cast<std::uint64_t>(c.advance_x));
  }
  return hash;
}

std::uint64_t hashMetrics(const TextMetrics &metrics) {
  std::uint64_t hash = kFnvOffset;
  hashFloat(hash, metrics.width);
  hashFloat(hash, metrics.ascent);
  hashFloat(hash, metrics.descent);
  hashFloat(hash, metrics.line_height);
  return hash;
}

std::uint64_t hashDecoded(const std::vector<DecodedCodepoint> &values) {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, static_cast<std::uint64_t>(values.size()));
  for (const DecodedCodepoint &value : values) {
    hashValue(hash, static_cast<std::uint32_t>(value.cp));
    hashValue(hash, value.byte_offset);
    hashValue(hash, value.byte_length);
  }
  return hash;
}

std::string hex(std::uint64_t value) {
  std::array<char, 24> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "0x%016llX", static_cast<unsigned long long>(value));
  return buffer.data();
}

// The results are built from fixed data and the metrics from binary64 arithmetic, so the hashes
// are the same for every compiler and platform; they were captured with the Nix GCC build and
// are identical in the Debian GCC build.
void goldenHash() {
  const FontSet set = makeSet();
  const ShapeResult result = baseResult();
  const auto clusters = buildClusters(result);
  const auto metrics = measureShaped(result, set, FontScale{16.0F, false});
  const auto inexact = measureShaped(result, set, FontScale{13.37F, false});
  std::vector<DecodedCodepoint> decoded;
  const std::string_view text("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xE2\x82\x41\x80", 13);
  const auto decode = decodeUtf8(text, Utf8Policy::replace_fffd, decoded, limits());
  if (!check(clusters && metrics && inexact && decode, "golden inputs are computed"))
    return;
  check(hashResult(result) == 0xD776E40351F8F18BULL,
        "golden hash of the shape result: " + hex(hashResult(result)));
  check(hashClusters(*clusters) == 0xDA8199303FD452B2ULL,
        "golden hash of the clusters: " + hex(hashClusters(*clusters)));
  check(hashMetrics(*metrics) == 0x6C207FA8B66B5CBFULL,
        "golden hash of the metrics: " + hex(hashMetrics(*metrics)));
  check(hashMetrics(*inexact) == 0x56EDA8582C4542C9ULL,
        "golden hash of the inexact metrics: " + hex(hashMetrics(*inexact)));
  check(hashDecoded(decoded) == 0x4FE8D13BD38DADFEULL,
        "golden hash of the decoded text: " + hex(hashDecoded(decoded)));
}

} // namespace

static int run() {
  errorValues();
  limitDefaults();
  flags();
  scriptTags();
  languageTags();
  utf8Valid();
  utf8RoundTrip();
  utf8Invalid();
  utf8Limits();
  requestRules();
  validateResultRules();
  clusterCases();
  clusterProperties();
  measureCases();
  measureFailures();
  goldenHash();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: text-shape=PASS\n", test_name);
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
