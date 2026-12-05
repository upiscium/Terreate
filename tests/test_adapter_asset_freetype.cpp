// #527: the FreeType Adapter opens in-memory TrueType fonts. CPU-only: it links the Adapter (and so
// Asset) alone, with no Vulkan, no Graphics and no file system. The fixtures are built at test time
// by tests/font_fixture_builder.hpp (no FreeType in the builder); the Adapter's public header does
// not include FreeType either, so this test does not.
#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <regex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "font_fixture_builder.hpp"

namespace {
namespace asset = terreate::asset;
namespace ft = terreate::adapter::asset_freetype;
namespace fx = terreate::tests::fontfixture;

const char *test_name = "adapter.asset_freetype";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

using Opened = terreate::Result<ft::FontRasterizer>;

asset::FontSource sourceOf(const fx::Bytes &bytes, std::uint32_t face_index = 0,
                           asset::FontContainer container = asset::FontContainer::unknown) {
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity("fixture.ttf");
  source.bytes = fx::view(bytes);
  source.face_index = face_index;
  source.container = container;
  return source;
}

ft::FontOpenOptions optionsFor(std::uint32_t id = 7) {
  ft::FontOpenOptions options;
  options.id = asset::FontId{id};
  return options;
}

Opened openBytes(const fx::Bytes &bytes, const ft::FontOpenOptions &options = optionsFor(),
                 std::uint32_t face_index = 0,
                 asset::FontContainer container = asset::FontContainer::unknown) {
  return ft::FontRasterizer::open(sourceOf(bytes, face_index, container), options);
}

bool failedWith(const Opened &result, std::error_code code, const char *message) {
  if (!check(!result.has_value(), message)) {
    return false;
  }
  if (result.error().code() != code) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s (got %s: %s)\n", test_name, message,
                 result.error().code().category().name(), result.error().code().message().c_str());
    return false;
  }
  return true;
}

bool hasCustom(const asset::FontFace &face, std::string_view key, std::string_view value) {
  return std::ranges::any_of(face.custom, [&](const asset::CustomEntry &entry) {
    const auto *text = std::get_if<std::string>(&entry.value);
    return entry.key == key && text != nullptr && *text == value;
  });
}

const std::string *customText(const asset::FontFace &face, std::string_view key) {
  for (const auto &entry : face.custom) {
    if (entry.key == key) {
      return std::get_if<std::string>(&entry.value);
    }
  }
  return nullptr;
}

bool hasUnsupported(const asset::FontFace &face, std::string_view kind) {
  return std::ranges::any_of(
      face.unsupported, [&](const asset::UnsupportedFeature &item) { return item.kind == kind; });
}

bool sameFace(const asset::FontFace &a, const asset::FontFace &b) {
  return a.id == b.id && a.family == b.family && a.style == b.style && a.units == b.units &&
         a.metrics == b.metrics && a.glyph_count == b.glyph_count && a.flags == b.flags &&
         a.coverage == b.coverage && a.custom == b.custom && a.unsupported == b.unsupported;
}

// ---------------------------------------------------------------------------------------
// The fixture builder itself
// ---------------------------------------------------------------------------------------

void testBuilderStructure() {
  const fx::Bytes font = fx::build();
  const auto tables = fx::parseDirectory(font);
  check(tables.size() == 10, "the fixture has 10 tables");
  check(std::ranges::is_sorted(tables, {}, &fx::TableRecord::tag),
        "the directory is sorted by tag");
  for (const char *tag :
       {"head", "hhea", "maxp", "hmtx", "cmap", "loca", "glyf", "name", "post", "OS/2"}) {
    check(fx::findTable(tables, tag) != nullptr, "a required table is present");
  }
  bool aligned = true;
  bool inside = true;
  for (const auto &table : tables) {
    aligned = aligned && table.offset % 4 == 0;
    inside = inside && static_cast<std::uint64_t>(table.offset) + table.length <= font.size();
  }
  check(aligned, "table offsets are 4-byte aligned");
  check(inside, "tables lie inside the file");
  check(fx::checksum(font) == fx::checksum_adjustment_magic,
        "the whole-file checksum rule gives 0xB1B0AFBA");
  check(fx::build() == font, "the builder is deterministic");

  const fx::Bytes flagged = fx::build({.head_flags = fx::head_flags_integer_ppem});
  check(flagged != font, "the head.flags variant differs");
  check(fx::build({.long_loca = true}) != font, "the long loca variant differs");
  const auto fewer = fx::parseDirectory(fx::build({.omit_tables = {"name", "post"}}));
  check(fewer.size() == 8 && fx::findTable(fewer, "name") == nullptr,
        "omit_tables leaves the tables out");

  const fx::Bytes collection = fx::buildCollection();
  const auto offsets = fx::collectionFaceOffsets(collection);
  check(offsets.size() == 2, "the collection has 2 faces");
  if (offsets.size() == 2) {
    const auto first = fx::parseDirectory(collection, offsets[0]);
    const auto second = fx::parseDirectory(collection, offsets[1]);
    const auto *glyf_a = fx::findTable(first, "glyf");
    const auto *glyf_b = fx::findTable(second, "glyf");
    const auto *name_a = fx::findTable(first, "name");
    const auto *name_b = fx::findTable(second, "name");
    check(glyf_a != nullptr && glyf_b != nullptr && glyf_a->offset == glyf_b->offset,
          "the faces share glyf");
    check(name_a != nullptr && name_b != nullptr && name_a->offset != name_b->offset,
          "the faces have their own name table");
  }
}

// ---------------------------------------------------------------------------------------
// Open and the description
// ---------------------------------------------------------------------------------------

void testOpenValues() {
  const fx::Bytes font = fx::build();
  auto opened = openBytes(font);
  if (!check(opened.has_value(), "the fixture opens")) {
    return;
  }
  check(opened->valid() && opened->check().has_value(), "an open rasterizer is valid");
  const asset::FontFace &face = opened->face();
  check(face.id == asset::FontId{7}, "the id is the option's");
  check(face.family == fx::family_name, "family");
  check(face.style == fx::style_name, "style");
  check(face.units.units_per_em == fx::units_per_em, "units per em");
  check(face.metrics.ascender == fx::ascender, "ascender");
  check(face.metrics.descender == fx::descender, "descender");
  check(face.metrics.line_gap == fx::line_gap, "line gap");
  check(face.metrics.cap_height == std::optional<std::int32_t>{fx::cap_height}, "cap height");
  check(face.metrics.x_height == std::optional<std::int32_t>{fx::x_height}, "x height");
  check(face.metrics.underline_position == std::optional<std::int32_t>{-125},
        "underline position (post -100 minus half the thickness, as FreeType reports it)");
  check(face.metrics.underline_thickness == std::optional<std::int32_t>{fx::underline_thickness},
        "underline thickness");
  check(face.glyph_count == fx::glyph_count, "glyph count");
  check(face.flags.scalable && !face.flags.color && !face.flags.variable && !face.flags.vertical,
        "flags");
  const std::vector<asset::CodepointRange> expected = {{fx::codepoint_space, fx::codepoint_space},
                                                       {fx::codepoint_a, fx::codepoint_e}};
  check(face.coverage.ranges == expected, "coverage is the space and A..E merged");
  check(face.coverage.covers(U'C') && !face.coverage.covers(U'F'), "covers");
  check(face.unsupported.empty(), "nothing unsupported");
  check(hasCustom(face, "freetype.format", "TrueType"), "format");
  check(hasCustom(face, "freetype.container", "ttf"), "container");
  check(hasCustom(face, "freetype.face_index", "0"), "face index");
  check(hasCustom(face, "freetype.num_faces", "1"), "num faces");
  check(hasCustom(face, "freetype.postscript_name", fx::postscript_name), "postscript name");
  const std::string *version = customText(face, "freetype.version");
  check(version != nullptr && std::regex_match(*version, std::regex(R"(\d+\.\d+\.\d+)")),
        "the library version is a release number");
  check(!hasCustom(face, "freetype.line_gap_clamped", "") && !face.custom.empty(),
        "no clamp entry for a normal gap");
  check(asset::validate(face, asset::defaultFontLimits()).has_value(), "the face validates");

  // The bytes are copied: destroying the input does not change anything.
  fx::Bytes scratch = font;
  auto copy = openBytes(scratch);
  std::ranges::fill(scratch, std::uint8_t{0});
  check(copy.has_value() && sameFace(copy->face(), face), "the input is copied at open");

  // Variants.
  auto integer_ppem = openBytes(fx::build({.head_flags = fx::head_flags_integer_ppem}));
  check(integer_ppem.has_value() && sameFace(integer_ppem->face(), face),
        "head.flags bit 3 does not change the description");
  auto long_loca = openBytes(fx::build({.long_loca = true}));
  check(long_loca.has_value() && sameFace(long_loca->face(), face), "long loca: same description");

  // 'true' is the Apple TrueType signature.
  fx::Bytes apple = font;
  apple[0] = 't';
  apple[1] = 'r';
  apple[2] = 'u';
  apple[3] = 'e';
  auto apple_open = openBytes(apple);
  check(apple_open.has_value() && hasCustom(apple_open->face(), "freetype.container", "ttf"),
        "'true' opens as ttf");

  // Optional tables.
  auto no_name = openBytes(fx::build({.omit_tables = {"name"}}));
  check(no_name.has_value() && no_name->face().family.empty() && no_name->face().style.empty() &&
            customText(no_name->face(), "freetype.postscript_name") == nullptr,
        "without name: empty names, no postscript name");
  auto no_os2 = openBytes(fx::build({.omit_tables = {"OS/2"}}));
  check(no_os2.has_value() && !no_os2->face().metrics.cap_height &&
            !no_os2->face().metrics.x_height,
        "without OS/2: no cap or x height");
  auto no_post = openBytes(fx::build({.omit_tables = {"post"}}));
  check(no_post.has_value() && !no_post->face().metrics.underline_position &&
            !no_post->face().metrics.underline_thickness,
        "without post: no underline");
  auto no_cmap = openBytes(fx::build({.omit_tables = {"cmap"}}));
  check(no_cmap.has_value() && no_cmap->face().coverage.ranges.empty() &&
            hasUnsupported(no_cmap->face(), "cmap.no_unicode"),
        "without cmap: empty coverage and an unsupported entry");
  for (const char *tag : {"head", "hhea", "hmtx", "loca"}) {
    auto missing = openBytes(fx::build({.omit_tables = {tag}}));
    failedWith(missing, ft::FreetypeError::malformed_font, "a mandatory table is missing");
  }
  auto no_maxp = openBytes(fx::build({.omit_tables = {"maxp"}}));
  check(!no_maxp.has_value(), "without maxp there is no glyph: rejected");
  if (!no_maxp.has_value()) {
    check(no_maxp.error().code().category() == asset::font_error_category() ||
              no_maxp.error().code().category() == ft::freetype_error_category(),
          "without maxp: a named error");
  }
}

void testDeterminismAndMove() {
  const fx::Bytes font = fx::build();
  auto first = openBytes(font);
  auto second = openBytes(font);
  check(first.has_value() && second.has_value() && sameFace(first->face(), second->face()),
        "two opens give the same description");
  if (!first.has_value()) {
    return;
  }
  auto moved_to = openBytes(font);
  if (!check(moved_to.has_value(), "a third open")) {
    return;
  }
  ft::FontRasterizer moved = std::move(*first);
  check(!first->valid(), "a moved-from rasterizer is not valid");
  failedWith(Opened(std::unexpected(first->check().error())), ft::FreetypeError::invalid_rasterizer,
             "a moved-from rasterizer fails check()");
  check(!first->face().id.valid(), "a moved-from face() is empty");
  check(moved.valid() && moved.face().family == fx::family_name, "the new owner works");
  if (second.has_value()) {
    ft::FontRasterizer assigned = std::move(*moved_to);
    assigned = std::move(*second);
    check(assigned.valid() && !second->valid(), "move assignment transfers ownership");
  }
}

// ---------------------------------------------------------------------------------------
// Collections and the face index
// ---------------------------------------------------------------------------------------

void testCollection() {
  const fx::Bytes collection = fx::buildCollection();
  const auto info = ft::inspectFontContainer(fx::view(collection));
  check(info.has_value() && info->container == asset::FontContainer::ttc && info->face_count == 2,
        "the collection header says ttc with 2 faces");
  for (std::uint32_t index = 0; index < 2; ++index) {
    auto opened = openBytes(collection, optionsFor(), index, asset::FontContainer::ttc);
    if (!check(opened.has_value(), "a collection face opens")) {
      continue;
    }
    const auto &face = opened->face();
    check(face.family == (index == 0 ? fx::family_name : fx::family_name_two),
          "the face has its own family");
    check(hasCustom(face, "freetype.container", "ttc"), "container ttc");
    check(hasCustom(face, "freetype.face_index", std::to_string(index)), "face index entry");
    check(hasCustom(face, "freetype.num_faces", "2"), "num faces entry");
    check(face.glyph_count == fx::glyph_count, "shared glyphs");
  }
  failedWith(openBytes(collection, optionsFor(), 2), ft::FreetypeError::invalid_face_index,
             "index past the face count");
  failedWith(openBytes(collection, optionsFor(), 0x10000), ft::FreetypeError::invalid_face_index,
             "a named-instance selector (upper 16 bits)");
  failedWith(openBytes(collection, optionsFor(), 0xFFFF0001U),
             ft::FreetypeError::invalid_face_index,
             "a named-instance selector with a valid low index");
  auto limited = optionsFor();
  limited.font_limits.max_faces = 1;
  failedWith(openBytes(collection, limited), ft::FreetypeError::limit_exceeded,
             "a collection of more faces than max_faces");
  failedWith(openBytes(fx::build(), optionsFor(), 1), ft::FreetypeError::invalid_face_index,
             "face 1 of a single-face font");
}

// ---------------------------------------------------------------------------------------
// Container policy
// ---------------------------------------------------------------------------------------

fx::Bytes withMagic(std::string_view magic, std::size_t size = 64) {
  fx::Bytes bytes(size, 0);
  for (std::size_t i = 0; i < magic.size() && i < size; ++i) {
    bytes[i] = static_cast<std::uint8_t>(magic[i]);
  }
  return bytes;
}

void testContainers() {
  const fx::Bytes font = fx::build();
  auto info = ft::inspectFontContainer(fx::view(font));
  check(info.has_value() && info->container == asset::FontContainer::ttf && info->face_count == 1,
        "ttf");
  const fx::Bytes otto = withMagic("OTTO");
  info = ft::inspectFontContainer(fx::view(otto));
  check(info.has_value() && info->container == asset::FontContainer::otf, "otf");
  const fx::Bytes woff = withMagic("wOFF");
  info = ft::inspectFontContainer(fx::view(woff));
  check(info.has_value() && info->container == asset::FontContainer::woff, "woff");
  const fx::Bytes woff2 = withMagic("wOF2");
  info = ft::inspectFontContainer(fx::view(woff2));
  check(info.has_value() && info->container == asset::FontContainer::woff2, "woff2");
  const fx::Bytes png = withMagic("\x89PNG");
  info = ft::inspectFontContainer(fx::view(png));
  check(info.has_value() && info->container == asset::FontContainer::unknown &&
            info->face_count == 0,
        "unknown");
  const fx::Bytes tiny = withMagic("ttc", 3);
  const auto short_info = ft::inspectFontContainer(fx::view(tiny));
  check(!short_info.has_value() &&
            short_info.error().code() == ft::make_error_code(ft::FreetypeError::malformed_font),
        "fewer than 4 bytes");
  const fx::Bytes short_ttc = withMagic("ttcf", 8);
  check(!ft::inspectFontContainer(fx::view(short_ttc)).has_value(), "a short ttc header");
  const fx::Bytes empty_ttc = withMagic("ttcf", 12);
  check(!ft::inspectFontContainer(fx::view(empty_ttc)).has_value(), "a ttc with 0 faces");

  auto woff_open = openBytes(woff);
  if (failedWith(woff_open, ft::FreetypeError::unsupported_container, "woff is refused")) {
    check(woff_open.error().detail().find("woff") != std::string::npos, "the message names woff");
  }
  auto woff2_open = openBytes(woff2);
  if (failedWith(woff2_open, ft::FreetypeError::unsupported_container, "woff2 is refused")) {
    check(woff2_open.error().detail().find("woff2") != std::string::npos,
          "the message names woff2");
  }
  failedWith(openBytes(woff, optionsFor(), 0, asset::FontContainer::woff),
             ft::FreetypeError::unsupported_container, "declared woff: still refused");
  failedWith(openBytes(png), ft::FreetypeError::unsupported_container, "an unknown signature");
  failedWith(openBytes(font, optionsFor(), 0, asset::FontContainer::otf),
             ft::FreetypeError::container_mismatch, "declared otf for a ttf");
  failedWith(openBytes(font, optionsFor(), 0, asset::FontContainer::ttc),
             ft::FreetypeError::container_mismatch, "declared ttc for a ttf");
  failedWith(openBytes(woff, optionsFor(), 0, asset::FontContainer::ttf),
             ft::FreetypeError::container_mismatch, "declared ttf for woff bytes");
  failedWith(openBytes(font, optionsFor(), 0, asset::FontContainer::custom),
             ft::FreetypeError::container_mismatch, "declared custom");
  check(openBytes(font, optionsFor(), 0, asset::FontContainer::ttf).has_value(),
        "declared ttf for a ttf");
  failedWith(openBytes(withMagic("OTTO", 200)), ft::FreetypeError::malformed_font,
             "OTTO with no CFF data is corrupt");
  failedWith(openBytes(fx::Bytes{}), ft::FreetypeError::malformed_font, "empty input");
}

// ---------------------------------------------------------------------------------------
// Limits, one at a time
// ---------------------------------------------------------------------------------------

void testLimits() {
  const fx::Bytes font = fx::build();
  {
    auto options = optionsFor(0);
    failedWith(openBytes(font, options), ft::FreetypeError::invalid_option, "id 0");
  }
  {
    auto options = optionsFor();
    options.limits.max_input_bytes = font.size() - 1;
    auto result = openBytes(font, options);
    check(!result.has_value() &&
              result.error().code() == asset::make_error_code(asset::DecodeError::input_too_large),
          "the input is above max_input_bytes");
    options.limits.max_input_bytes = font.size();
    check(openBytes(font, options).has_value(), "the input is exactly max_input_bytes");
  }
  {
    auto options = optionsFor();
    options.font_limits.max_coverage_ranges = 1;
    failedWith(openBytes(font, options), ft::FreetypeError::limit_exceeded,
               "two coverage ranges with max_coverage_ranges 1");
    options.font_limits.max_coverage_ranges = 2;
    check(openBytes(font, options).has_value(), "exactly max_coverage_ranges");
  }
  {
    auto options = optionsFor();
    options.font_limits.max_glyphs_per_face = fx::glyph_count - 1;
    auto result = openBytes(font, options);
    check(!result.has_value() &&
              result.error().code() == asset::make_error_code(asset::FontError::limit_exceeded),
          "more glyphs than max_glyphs_per_face is the Asset FontError");
  }
  {
    auto options = optionsFor();
    options.ft_limits.max_name_bytes = 4;
    auto result = openBytes(font, options);
    if (check(result.has_value(), "short names still open")) {
      const auto &face = result->face();
      check(face.family == "Terr" && face.style == "Regu", "names are cut");
      check(hasCustom(face, "freetype.family_truncated", "true") &&
                hasCustom(face, "freetype.style_truncated", "true") &&
                hasCustom(face, "freetype.postscript_name_truncated", "true"),
            "the cuts are recorded");
    }
  }
  {
    // The memory budget: below some number every open fails with out_of_memory, from there on it
    // opens; the number is far below the default.
    std::uint64_t low = 0;
    std::uint64_t high = ft::defaultFreetypeLimits().max_memory_bytes;
    auto attempt = [&](std::uint64_t budget) {
      auto options = optionsFor();
      options.ft_limits.max_memory_bytes = budget;
      return openBytes(font, options);
    };
    check(attempt(high).has_value(), "the default budget opens the fixture");
    failedWith(attempt(0), ft::FreetypeError::out_of_memory, "a budget of 0");
    failedWith(attempt(1), ft::FreetypeError::out_of_memory, "a budget of 1");
    while (high - low > 1) {
      const std::uint64_t middle = low + (high - low) / 2;
      if (attempt(middle).has_value()) {
        high = middle;
      } else {
        low = middle;
      }
    }
    check(high < 1024ULL * 1024, "the fixture needs less than 1 MiB of FreeType memory");
    failedWith(attempt(high - 1), ft::FreetypeError::out_of_memory, "one byte below the need");
    check(attempt(high).has_value(), "exactly the need");
    // Every budget below the need is a named out_of_memory (steps in the library, the face and
    // the character map).
    bool all_named = true;
    for (std::uint64_t budget = 0; budget < high; budget += 97) {
      const auto result = attempt(budget);
      all_named = all_named && !result.has_value() &&
                  result.error().code() == ft::make_error_code(ft::FreetypeError::out_of_memory);
    }
    check(all_named, "every smaller budget is out_of_memory");
  }
}

// ---------------------------------------------------------------------------------------
// Hostile input
// ---------------------------------------------------------------------------------------

bool namedOrValid(const Opened &result, const asset::FontLimits &limits) {
  if (result.has_value()) {
    return asset::validate(result->face(), limits).has_value();
  }
  const std::error_category &category = result.error().code().category();
  return category == ft::freetype_error_category() || category == asset::font_error_category() ||
         category == asset::decode_error_category();
}

void testHostile() {
  ft::FontOpenOptions options = optionsFor();
  options.limits.max_input_bytes = 1U << 20;
  options.font_limits.max_faces = 4;
  options.font_limits.max_glyphs_per_face = 1024;
  options.font_limits.max_coverage_ranges = 64;
  options.ft_limits.max_memory_bytes = 1U << 20;

  for (const fx::Bytes &original : {fx::build(), fx::buildCollection()}) {
    bool truncations_ok = true;
    for (std::size_t length = 0; length < original.size(); ++length) {
      const fx::Bytes cut(original.begin(), original.begin() + static_cast<std::ptrdiff_t>(length));
      for (std::uint32_t face_index = 0; face_index < 2; ++face_index) {
        truncations_ok = truncations_ok &&
                         namedOrValid(openBytes(cut, options, face_index), options.font_limits);
      }
    }
    check(truncations_ok, "every truncation is a named error or a valid face");

    bool flips_ok = true;
    for (std::size_t position = 0; position < original.size(); ++position) {
      for (const std::uint8_t mask : {std::uint8_t{0xFF}, std::uint8_t{0x80}, std::uint8_t{0x01}}) {
        fx::Bytes flipped = original;
        flipped[position] = static_cast<std::uint8_t>(flipped[position] ^ mask);
        flips_ok = flips_ok && namedOrValid(openBytes(flipped, options), options.font_limits);
      }
    }
    check(flips_ok, "every byte flip is a named error or a valid face");
  }
}

// ---------------------------------------------------------------------------------------
// The environment, threads
// ---------------------------------------------------------------------------------------

void testEnvironment() {
  const fx::Bytes font = fx::build();
  auto before = openBytes(font);
  if (!check(before.has_value(), "baseline open")) {
    return;
  }
#if defined(__unix__) || defined(__APPLE__)
  // FreeType's own initialization would read this variable; the Adapter must not.
  const char *saved = std::getenv("FREETYPE_PROPERTIES");
  const std::string saved_copy = saved != nullptr ? saved : "";
  ::setenv("FREETYPE_PROPERTIES",
           "truetype:interpreter-version=35 cff:no-stem-darkening=0 autofitter:warping=1 "
           "nonsense-module:nonsense=1",
           1);
  auto during = openBytes(font);
  if (saved != nullptr) {
    ::setenv("FREETYPE_PROPERTIES", saved_copy.c_str(), 1);
  } else {
    ::unsetenv("FREETYPE_PROPERTIES");
  }
  check(during.has_value() && sameFace(during->face(), before->face()),
        "FREETYPE_PROPERTIES does not change the result");
#endif
}

void testThreads() {
  const fx::Bytes font = fx::build();
  const fx::Bytes collection = fx::buildCollection();
  Opened expected = openBytes(font);
  bool one_ok = false;
  bool two_ok = false;
  std::thread first([&] {
    bool ok = true;
    for (int i = 0; i < 50; ++i) {
      auto opened = openBytes(font);
      ok = ok && opened.has_value() && expected.has_value() &&
           sameFace(opened->face(), expected->face());
    }
    one_ok = ok;
  });
  std::thread second([&] {
    bool ok = true;
    for (int i = 0; i < 50; ++i) {
      auto opened = openBytes(collection, optionsFor(), 1);
      ok = ok && opened.has_value() && opened->face().family == fx::family_name_two;
    }
    two_ok = ok;
  });
  first.join();
  second.join();
  check(one_ok && two_ok, "two threads with their own rasterizers");
}

// ---------------------------------------------------------------------------------------
// Glyph lookup, metrics and rasterization (part 2)
// ---------------------------------------------------------------------------------------

using Raster = terreate::Result<std::optional<asset::GlyphBitmap>>;

constexpr float em16 = 16.0F;

ft::RasterizeOptions rasterOptions(float em, ft::HintingMode hinting = ft::HintingMode::none,
                                   const ft::RasterLimits &limits = ft::defaultRasterLimits()) {
  asset::FontScale scale;
  scale.em_pixels = em;
  return ft::RasterizeOptions{scale, hinting, limits};
}

Raster rasterizeGlyph(ft::FontRasterizer &rasterizer, std::uint16_t glyph, float em,
                      ft::HintingMode hinting = ft::HintingMode::none) {
  return rasterizer.rasterize(asset::GlyphId{glyph}, rasterOptions(em, hinting));
}

// The bitmap of a successful, non-empty result, or nullptr (a failed check is already counted).
const asset::GlyphBitmap *bitmapOf(const Raster &result, const char *message) {
  if (!result.has_value()) {
    check(false, message);
    return nullptr;
  }
  const std::optional<asset::GlyphBitmap> &bitmap = *result;
  if (!bitmap.has_value()) {
    check(false, message);
    return nullptr;
  }
  return &*bitmap;
}

bool failedRaster(const Raster &result, std::error_code code, const char *message) {
  if (!check(!result.has_value(), message)) {
    return false;
  }
  if (result.error().code() != code) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s (got %s: %s)\n", test_name, message,
                 result.error().code().category().name(), result.error().code().message().c_str());
    return false;
  }
  return true;
}

template <typename T>
bool failedWithCode(const terreate::Result<T> &result, std::error_code code, const char *message) {
  if (!check(!result.has_value(), message)) {
    return false;
  }
  if (result.error().code() != code) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s (got %s: %s)\n", test_name, message,
                 result.error().code().category().name(), result.error().code().message().c_str());
    return false;
  }
  return true;
}

std::uint32_t widthOf(const asset::GlyphBitmap &bitmap) { return bitmap.image.extent.width; }
std::uint32_t heightOf(const asset::GlyphBitmap &bitmap) { return bitmap.image.extent.height; }

int pixelAt(const asset::GlyphBitmap &bitmap, std::uint32_t x, std::uint32_t y) {
  const std::size_t index = static_cast<std::size_t>(y) * widthOf(bitmap) + x;
  return std::to_integer<int>(bitmap.image.data[index]);
}

std::uint64_t coverageSum(const asset::GlyphBitmap &bitmap) {
  std::uint64_t sum = 0;
  for (const std::byte value : bitmap.image.data) {
    sum += std::to_integer<std::uint64_t>(value);
  }
  return sum;
}

// FNV-1a of the pixels, to compare runs on different FreeType releases in the log.
std::uint64_t pixelHash(const asset::GlyphBitmap &bitmap) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const std::byte value : bitmap.image.data) {
    hash = (hash ^ std::to_integer<std::uint64_t>(value)) * 1099511628211ULL;
  }
  return hash;
}

bool sameBitmap(const asset::GlyphBitmap &a, const asset::GlyphBitmap &b) {
  return a.key == b.key && a.kind == b.kind && a.bearing_x_px == b.bearing_x_px &&
         a.bearing_y_px == b.bearing_y_px && a.image.extent == b.image.extent &&
         a.image.format == b.image.format && a.image.data == b.image.data && a.custom == b.custom;
}

// Whether every pixel of the box [x0, x1) x [y0, y1) of the bitmap has `value`.
struct PixelRect {
  std::uint32_t x0;
  std::uint32_t y0;
  std::uint32_t x1;
  std::uint32_t y1;
};

bool boxIs(const asset::GlyphBitmap &bitmap, const PixelRect &rect, int value) {
  for (std::uint32_t y = rect.y0; y < rect.y1; ++y) {
    for (std::uint32_t x = rect.x0; x < rect.x1; ++x) {
      if (pixelAt(bitmap, x, y) != value) {
        return false;
      }
    }
  }
  return true;
}

int absDiff(int a, int b) { return a > b ? a - b : b - a; }

ft::FontRasterizer openFixture(const fx::Bytes &bytes, const ft::FontOpenOptions &options) {
  auto opened = openBytes(bytes, options);
  if (!opened.has_value()) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: the fixture does not open\n", test_name);
    throw std::runtime_error("the fixture does not open");
  }
  return std::move(*opened);
}

ft::FontRasterizer openFixture(const fx::Bytes &bytes) { return openFixture(bytes, optionsFor()); }

void testGlyphIndex() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  struct Mapping {
    char32_t codepoint;
    std::uint16_t glyph;
  };
  for (const Mapping &mapping :
       {Mapping{fx::codepoint_space, fx::glyph_space}, Mapping{fx::codepoint_a, fx::glyph_a},
        Mapping{fx::codepoint_b, fx::glyph_b}, Mapping{fx::codepoint_c, fx::glyph_c},
        Mapping{fx::codepoint_d, fx::glyph_d}, Mapping{fx::codepoint_e, fx::glyph_e}}) {
    const auto index = rasterizer.glyphIndex(mapping.codepoint);
    check(index.has_value() && index->value == mapping.glyph, "a mapped code point");
  }
  // Unmapped code points, and values that are not code points, are .notdef.
  for (const char32_t codepoint : {U'F', U'a', U'\0', U'\U0010FFFF', char32_t{0x110000},
                                   char32_t{0xD800}, char32_t{0xFFFFFFFFU}}) {
    const auto index = rasterizer.glyphIndex(codepoint);
    check(index.has_value() && index->value == 0, "an unmapped code point is glyph 0");
  }
  // Every glyph the face reports covered is below the glyph count.
  bool below = true;
  for (const auto &range : rasterizer.face().coverage.ranges) {
    for (char32_t c = range.first; c <= range.last; ++c) {
      const auto index = rasterizer.glyphIndex(c);
      below = below && index.has_value() && index->value < rasterizer.face().glyph_count &&
              index->value != 0;
    }
  }
  check(below, "covered code points map to a real glyph");

  ft::FontRasterizer no_cmap = openFixture(fx::build({.omit_tables = {"cmap"}}));
  const auto none = no_cmap.glyphIndex(U'A');
  check(none.has_value() && none->value == 0, "a face without a character map maps nothing");

  auto holder = std::make_unique<ft::FontRasterizer>(openFixture(font));
  ft::FontRasterizer moved = std::move(*holder);
  failedWithCode(holder->glyphIndex(U'A'),
                 ft::make_error_code(ft::FreetypeError::invalid_rasterizer),
                 "glyphIndex on a moved-from rasterizer");
  const auto after = moved.glyphIndex(U'A');
  check(after.has_value() && after->value == fx::glyph_a, "the new owner looks up");
}

struct ExpectedMetrics {
  std::uint16_t glyph;
  std::int32_t advance_x;
  std::int32_t bearing_x;
  std::int32_t bearing_y; // y down
  std::int32_t width;
  std::int32_t height;
};

void testMetrics() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  const std::array<ExpectedMetrics, fx::glyph_count> expected{{
      {fx::glyph_notdef, fx::advance_notdef, fx::notdef_outer_x_min, -fx::notdef_outer_y_max,
       fx::notdef_outer_x_max - fx::notdef_outer_x_min,
       fx::notdef_outer_y_max - fx::notdef_outer_y_min},
      {fx::glyph_space, fx::advance_space, 0, 0, 0, 0},
      {fx::glyph_a, fx::advance_letter, fx::a_x_min, -fx::a_y_max, fx::a_x_max - fx::a_x_min,
       fx::a_y_max - fx::a_y_min},
      {fx::glyph_b, fx::advance_letter, fx::b_x_min, -fx::b_y_max, fx::b_x_max - fx::b_x_min,
       fx::b_y_max - fx::b_y_min},
      {fx::glyph_c, fx::advance_letter, fx::c_x_min, -fx::c_y_max, fx::c_x_max - fx::c_x_min,
       fx::c_y_max - fx::c_y_min},
      {fx::glyph_d, fx::advance_letter, fx::d_x_min, -fx::d_y_max, fx::d_x_max - fx::d_x_min,
       fx::d_y_max - fx::d_y_min},
      {fx::glyph_e, fx::advance_letter, fx::e_x_min, -fx::e_y_max, fx::e_x_max - fx::e_x_min,
       fx::e_y_max - fx::e_y_min},
  }};
  check(!rasterizer.face().flags.vertical, "the fixture has no vertical metrics");
  for (const ExpectedMetrics &want : expected) {
    const auto result = rasterizer.metrics(asset::GlyphId{want.glyph});
    if (!check(result.has_value(), "metrics of a fixture glyph")) {
      continue;
    }
    const asset::GlyphMetrics &got = *result;
    check(got.glyph.value == want.glyph, "metrics: the glyph");
    check(got.advance_x == want.advance_x, "metrics: advance_x");
    check(got.advance_y == 0, "metrics: advance_y is 0 without vertical metrics");
    check(got.bearing_x == want.bearing_x, "metrics: bearing_x (font units)");
    check(got.bearing_y == want.bearing_y, "metrics: bearing_y (font units, y down)");
    check(got.width == want.width, "metrics: width");
    check(got.height == want.height, "metrics: height");
    check(got.has_outline && !got.is_color && got.custom.empty(), "metrics: flags and custom");
    check(asset::validate(got, rasterizer.face()).has_value(), "metrics validate against the face");
  }
  // The same values again: loading does not depend on earlier calls (or on any size).
  const auto first = rasterizer.metrics(asset::GlyphId{fx::glyph_d});
  const auto sized = rasterizer.rasterize(asset::GlyphId{fx::glyph_a}, rasterOptions(37.5F));
  check(sized.has_value(), "rasterize sets a size");
  const auto second = rasterizer.metrics(asset::GlyphId{fx::glyph_d});
  check(first.has_value() && second.has_value() && first->bearing_x == second->bearing_x &&
            first->width == second->width && first->advance_x == second->advance_x,
        "metrics do not depend on a size set by an earlier rasterize");

  for (const std::uint32_t glyph : {std::uint32_t{fx::glyph_count}, std::uint32_t{0xFFFFFFFFU}}) {
    failedWithCode(rasterizer.metrics(asset::GlyphId{glyph}),
                   asset::make_error_code(asset::FontError::glyph_out_of_range),
                   "a glyph at or above the glyph count");
  }
  // Variants load the same way.
  ft::FontRasterizer long_loca = openFixture(fx::build({.long_loca = true}));
  const auto from_long = long_loca.metrics(asset::GlyphId{fx::glyph_e});
  check(from_long.has_value() && from_long->bearing_y == -fx::e_y_max, "metrics, long loca");
  auto holder = std::make_unique<ft::FontRasterizer>(openFixture(font));
  ft::FontRasterizer moved = std::move(*holder);
  failedWithCode(holder->metrics(asset::GlyphId{fx::glyph_a}),
                 ft::make_error_code(ft::FreetypeError::invalid_rasterizer),
                 "metrics on a moved-from rasterizer");
}

void testRasterizeGolden() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  const asset::FontId id = rasterizer.face().id;

  // 'A': at 16 px/em one pixel is 64 font units, so x 128..640, y 0..768 is exactly 8 x 12 pixels.
  const auto a_result = rasterizeGlyph(rasterizer, fx::glyph_a, em16);
  const asset::GlyphBitmap *a = bitmapOf(a_result, "A rasterizes");
  if (a != nullptr) {
    check(widthOf(*a) == 8 && heightOf(*a) == 12, "A is 8 x 12");
    check(a->bearing_x_px == 2 && a->bearing_y_px == -12, "A: bearings (y down)");
    check(boxIs(*a, {0, 0, 8, 12}, 255), "A is exactly 255 everywhere (pixel-aligned edges)");
    check(a->key == asset::GlyphKey{id, asset::GlyphId{fx::glyph_a}}, "A: the key");
    check(a->kind == asset::GlyphRasterKind::coverage &&
              a->image.format == asset::PixelFormat::r8 &&
              a->image.interpretation == asset::ColorInterpretation::linear &&
              a->image.alpha == asset::AlphaMode::none && a->image.array_layers == 1 &&
              a->image.mip_levels == 1 && !a->df.has_value(),
          "A: kind and pixel format");
    check(asset::validate(*a).has_value(), "A validates");
    const auto key = asset::makeRasterKey(a->key, a->kind, em16);
    check(key.has_value() && key->em_q6 == 1024 && key->glyph == a->key, "A: the RasterKey");
    // The bearings agree with the metrics: font units to pixels, the box's top-left corner.
    const auto m = rasterizer.metrics(asset::GlyphId{fx::glyph_a});
    asset::FontScale scale;
    scale.em_pixels = em16;
    if (m.has_value()) {
      const auto bx = asset::fontUnitsToPixelsRounded(m->bearing_x, rasterizer.face().units, scale);
      const auto by = asset::fontUnitsToPixelsRounded(m->bearing_y, rasterizer.face().units, scale);
      check(bx.has_value() && by.has_value() && *bx == a->bearing_x_px && *by == a->bearing_y_px,
            "A: the bitmap bearings are the metrics' converted to pixels");
    }
  }

  // The .notdef box: an outer rectangle x 128..896 y 0..768 and an inner counter x 192..832
  // y 64..704 (the other direction), at 16 px/em: x 2..14, y 0..12, hole x 3..13, y 1..11.
  const auto notdef_result = rasterizeGlyph(rasterizer, fx::glyph_notdef, em16);
  const asset::GlyphBitmap *notdef = bitmapOf(notdef_result, ".notdef rasterizes");
  if (notdef != nullptr) {
    check(widthOf(*notdef) == 12 && heightOf(*notdef) == 12, ".notdef is 12 x 12");
    check(notdef->bearing_x_px == 2 && notdef->bearing_y_px == -12, ".notdef: bearings");
    check(boxIs(*notdef, {0, 0, 12, 1}, 255) && boxIs(*notdef, {0, 11, 12, 12}, 255) &&
              boxIs(*notdef, {0, 1, 1, 11}, 255) && boxIs(*notdef, {11, 1, 12, 11}, 255),
          ".notdef: the ring is 255");
    check(boxIs(*notdef, {1, 1, 11, 11}, 0), ".notdef: the counter is 0 (the hole is not filled)");
  }

  // 'B': x 100..613 (1.5625 .. 9.578125 px), y 0..700 (0 .. 10.9375 px): a 9 x 11 box whose edges
  // are partly covered. At this size a font unit is 1/64 px, so FreeType's 26.6 coordinates are
  // the font units and the areas are exact fractions of 1/256.
  const auto b_result = rasterizeGlyph(rasterizer, fx::glyph_b, em16);
  const asset::GlyphBitmap *b = bitmapOf(b_result, "B rasterizes");
  if (b != nullptr && check(widthOf(*b) == 9 && heightOf(*b) == 11, "B is 9 x 11")) {
    check(b->bearing_x_px == 1 && b->bearing_y_px == -11, "B: bearings");
    // Columns: 0 covers 0.4375, 1..7 are full, 8 covers 0.578125. Rows: row 0 covers 0.9375, the
    // others are full. A coverage is round-down(256 * area), at most 255; one level of slack for
    // the products that are not whole numbers of levels.
    const int left_full = 112;  // 0.4375 * 256
    const int right_full = 148; // 0.578125 * 256
    const int top_full = 240;   // 0.9375 * 256
    check(boxIs(*b, {1, 1, 8, 11}, 255), "B: the interior is 255");
    check(boxIs(*b, {0, 1, 1, 11}, left_full), "B: the left edge column");
    check(boxIs(*b, {8, 1, 9, 11}, right_full), "B: the right edge column");
    check(boxIs(*b, {1, 0, 8, 1}, top_full), "B: the top edge row");
    check(absDiff(pixelAt(*b, 0, 0), 105) <= 1, "B: top-left corner (0.4375 * 0.9375 * 256 = 105)");
    check(absDiff(pixelAt(*b, 8, 0), 139) <= 1,
          "B: top-right corner (0.578125 * 0.9375 * 256 = 138.75)");
  }

  // 'C': the triangle (128,0) (128,768) (768,0): 2..12 px by 0..12 px, area 60 px^2.
  const auto c_result = rasterizeGlyph(rasterizer, fx::glyph_c, em16);
  const asset::GlyphBitmap *c = bitmapOf(c_result, "C rasterizes");
  if (c != nullptr && check(widthOf(*c) == 10 && heightOf(*c) == 12, "C is 10 x 12")) {
    check(c->bearing_x_px == 2 && c->bearing_y_px == -12, "C: bearings");
    check(absDiff(static_cast<int>(coverageSum(*c)), 60 * 256) <= 100,
          "C: the total coverage is the area of the triangle (60 px^2) within 100 levels");
    // The right angle is at the bottom left: the corner pixel is full and the opposite corner
    // (top right) is empty.
    check(pixelAt(*c, 0, 11) == 255 && pixelAt(*c, 9, 0) == 0, "C: the corner pixels");
    // Each row is not longer than the row below it (the hypotenuse slopes down to the right).
    bool monotonic = true;
    for (std::uint32_t y = 0; y + 1 < heightOf(*c); ++y) {
      int upper = 0;
      int lower = 0;
      for (std::uint32_t x = 0; x < widthOf(*c); ++x) {
        upper += pixelAt(*c, x, y);
        lower += pixelAt(*c, x, y + 1);
      }
      monotonic = monotonic && upper <= lower;
    }
    check(monotonic, "C: the row sums grow downwards");
  }

  // 'D': the area is 112 px^2 (458752 square font units) and the shape is symmetric about y = 384.
  const auto d_result = rasterizeGlyph(rasterizer, fx::glyph_d, em16);
  const asset::GlyphBitmap *d = bitmapOf(d_result, "D rasterizes");
  if (d != nullptr && check(widthOf(*d) == 10 && heightOf(*d) == 12, "D is 10 x 12")) {
    check(d->bearing_x_px == 2 && d->bearing_y_px == -12, "D: bearings");
    check(absDiff(static_cast<int>(coverageSum(*d)), 112 * 256) <= 256,
          "D: the total coverage is the area (112 px^2) within 256 levels");
    int worst = 0;
    for (std::uint32_t y = 0; y < heightOf(*d); ++y) {
      for (std::uint32_t x = 0; x < widthOf(*d); ++x) {
        worst = std::max(worst, absDiff(pixelAt(*d, x, y), pixelAt(*d, x, heightOf(*d) - 1 - y)));
      }
    }
    check(worst <= 2, "D: top-bottom symmetry within 2 levels");
    check(boxIs(*d, {0, 0, 6, 12}, 255), "D: the straight part (x 128..512) is full");
    check(pixelAt(*d, 9, 0) == 0 && pixelAt(*d, 9, 11) == 0, "D: the round corners are empty");
  }

  // Monotonic scaling: the area grows with the square of the size.
  std::uint64_t previous = 0;
  bool grows = true;
  bool near_square = true;
  for (const float em : {8.0F, 16.0F, 32.0F, 64.0F}) {
    for (const std::uint16_t glyph : {fx::glyph_c, fx::glyph_d}) {
      const auto result = rasterizeGlyph(rasterizer, glyph, em);
      const asset::GlyphBitmap *bitmap = bitmapOf(result, "a scaled glyph");
      if (bitmap == nullptr) {
        continue;
      }
      const double area = glyph == fx::glyph_c ? 60.0 : 112.0;
      const double expected_sum =
          area * 256.0 * (static_cast<double>(em) / 16.0) * (static_cast<double>(em) / 16.0);
      // FreeType caps a full pixel at 255 (not 256), floors every partial pixel and flattens the
      // curve, so the sum is a little BELOW the exact area: measured on 2.14.3, 0.38% to 0.47%
      // below for the triangle and 0.40% to 1.27% below for the curve (the most at 8 px/em). The
      // bound is 0.6% (triangle) and 1.5% (curve) of the area.
      const double relative = glyph == fx::glyph_c ? 0.006 : 0.015;
      near_square = near_square && std::abs(static_cast<double>(coverageSum(*bitmap)) -
                                            expected_sum) <= relative * expected_sum;
      if (glyph == fx::glyph_d) {
        grows = grows && coverageSum(*bitmap) > previous;
        previous = coverageSum(*bitmap);
      }
    }
  }
  check(grows, "the coverage grows with the size");
  check(near_square, "the coverage is the area (scaled by the square of the em) within a bound");

  // 'E' is 'A' moved by (128, 64) font units: 2 px right and 1 px up.
  const auto e_result = rasterizeGlyph(rasterizer, fx::glyph_e, em16);
  const asset::GlyphBitmap *e = bitmapOf(e_result, "E rasterizes");
  if (e != nullptr && a != nullptr) {
    check(e->image.extent == a->image.extent && e->image.data == a->image.data,
          "the composite E has the pixels of A");
    check(e->bearing_x_px == a->bearing_x_px + 2 && e->bearing_y_px == a->bearing_y_px - 1,
          "the composite E is A shifted by (2, -1) px");
  }

  // The space has no ink: no bitmap.
  const auto space = rasterizeGlyph(rasterizer, fx::glyph_space, em16);
  check(space.has_value() && !space->has_value(), "the space has no bitmap");
  // A different pixel grid alignment of the same glyph: A at 32 px/em is 16 x 24, still exact.
  const auto a32_result = rasterizeGlyph(rasterizer, fx::glyph_a, 32.0F);
  const asset::GlyphBitmap *a32 = bitmapOf(a32_result, "A at 32");
  if (a32 != nullptr) {
    check(widthOf(*a32) == 16 && heightOf(*a32) == 24 && a32->bearing_x_px == 4 &&
              a32->bearing_y_px == -24 && boxIs(*a32, {0, 0, 16, 24}, 255),
          "A at 32 px/em is the exact 16 x 24 rectangle");
  }
  // Bigger than the glyph: the default limits accept 1024 px/em.
  const auto a1024 = rasterizeGlyph(rasterizer, fx::glyph_a, 1024.0F);
  const asset::GlyphBitmap *huge = bitmapOf(a1024, "A at the maximum size");
  check(huge == nullptr || (widthOf(*huge) == 512 && heightOf(*huge) == 768 &&
                            huge->bearing_x_px == 128 && huge->bearing_y_px == -768),
        "A at 1024 px/em is the 512 x 768 rectangle");
}

void testRasterizeDeterminism() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer first = openFixture(font);
  ft::FontRasterizer second = openFixture(font);
  bool same = true;
  bool again = true;
  for (std::uint16_t glyph = 0; glyph < fx::glyph_count; ++glyph) {
    for (const float em : {9.0F, 16.0F, 23.7F, 100.0F}) {
      const auto one = rasterizeGlyph(first, glyph, em);
      const auto two = rasterizeGlyph(second, glyph, em);
      const auto three = rasterizeGlyph(first, glyph, em);
      if (!one.has_value() || !two.has_value() || !three.has_value() ||
          one->has_value() != two->has_value() || one->has_value() != three->has_value()) {
        same = false;
        continue;
      }
      if (one->has_value()) {
        same = same && sameBitmap(**one, **two);
        again = again && sameBitmap(**one, **three);
      }
    }
  }
  check(same, "two rasterizers give identical bitmaps");
  check(again, "two calls give identical bitmaps (the size set before does not leak)");

  // The same quantized em gives the same bitmap: 16.00390625 and 16.0049 are 16.0 in 26.6.
  const auto base = rasterizeGlyph(first, fx::glyph_d, 16.0F);
  const auto near_one = rasterizeGlyph(first, fx::glyph_d, 16.00390625F);
  const auto near_two = rasterizeGlyph(first, fx::glyph_d, 16.0049F);
  const asset::GlyphBitmap *base_bitmap = bitmapOf(base, "D at 16");
  const asset::GlyphBitmap *one_bitmap = bitmapOf(near_one, "D at 16.0039");
  const asset::GlyphBitmap *two_bitmap = bitmapOf(near_two, "D at 16.0049");
  check(base_bitmap != nullptr && one_bitmap != nullptr && two_bitmap != nullptr &&
            sameBitmap(*base_bitmap, *one_bitmap) && sameBitmap(*base_bitmap, *two_bitmap),
        "sizes with the same 26.6 em give the same bitmap");
  const auto key_a = asset::makeRasterKey(asset::GlyphKey{asset::FontId{7}, asset::GlyphId{5}},
                                          asset::GlyphRasterKind::coverage, 16.0F);
  const auto key_b = asset::makeRasterKey(asset::GlyphKey{asset::FontId{7}, asset::GlyphId{5}},
                                          asset::GlyphRasterKind::coverage, 16.0049F);
  check(key_a.has_value() && key_b.has_value() && *key_a == *key_b, "...and the same RasterKey");
  // A different 26.6 em changes the area: 16 + 1/16 is 1025 * 4 / 64 and the glyph grows.
  const auto bigger = rasterizeGlyph(first, fx::glyph_d, 17.0F);
  const asset::GlyphBitmap *bigger_bitmap = bitmapOf(bigger, "D at 17");
  check(bigger_bitmap != nullptr && base_bitmap != nullptr &&
            coverageSum(*bigger_bitmap) > coverageSum(*base_bitmap),
        "a larger em gives more coverage");
}

void testHinting() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  bool recorded = true;
  bool equal = true;
  for (std::uint16_t glyph = 0; glyph < fx::glyph_count; ++glyph) {
    for (const float em : {9.0F, 16.0F, 16.4F, 23.7F}) {
      const auto none = rasterizeGlyph(rasterizer, glyph, em, ft::HintingMode::none);
      const auto native = rasterizeGlyph(rasterizer, glyph, em, ft::HintingMode::font_native);
      if (!none.has_value() || !native.has_value() || none->has_value() != native->has_value()) {
        equal = false;
        continue;
      }
      if (!none->has_value()) {
        continue;
      }
      const auto text = [](const asset::GlyphBitmap &bitmap) {
        const auto *value = bitmap.custom.empty()
                                ? nullptr
                                : std::get_if<std::string>(&bitmap.custom.front().value);
        return value != nullptr && bitmap.custom.front().key == "freetype.hinting" ? *value
                                                                                   : std::string();
      };
      recorded = recorded && text(**none) == "none" && text(**native) == "font_native";
      // The fixture has no hinting instructions: both modes give the same pixels. This proves that
      // the font_native path loads, scales and renders like `none`; it does NOT prove that
      // hinting changes anything (the fixture cannot show it).
      equal = equal && (*none)->image.data == (*native)->image.data &&
              (*none)->bearing_x_px == (*native)->bearing_x_px &&
              (*none)->bearing_y_px == (*native)->bearing_y_px;
    }
  }
  check(recorded, "the effective hinting is recorded as freetype.hinting");
  check(equal, "a font without instructions renders the same in both modes");

  // R1: head.flags bit 3 (integer ppem). Unhinted rendering must not round the size.
  ft::FontRasterizer plain = openFixture(fx::build());
  ft::FontRasterizer flagged = openFixture(fx::build({.head_flags = fx::head_flags_integer_ppem}));
  bool unhinted_same = true;
  for (std::uint16_t glyph = 0; glyph < fx::glyph_count; ++glyph) {
    for (const float em : {16.4F, 16.5F, 20.5F, 23.7F}) {
      const auto one = rasterizeGlyph(plain, glyph, em);
      const auto two = rasterizeGlyph(flagged, glyph, em);
      unhinted_same = unhinted_same && one.has_value() && two.has_value() &&
                      one->has_value() == two->has_value() &&
                      (!one->has_value() || sameBitmap(**one, **two));
    }
  }
  check(unhinted_same, "R1: head.flags bit 3 does not change unhinted output at a fractional em");
  // With the font's own hinting FreeType does round to a whole ppem, as the TrueType specification
  // asks: 16.4 renders as 16.
  const auto rounded = rasterizeGlyph(flagged, fx::glyph_a, 16.4F, ft::HintingMode::font_native);
  const auto sixteen = rasterizeGlyph(flagged, fx::glyph_a, 16.0F, ft::HintingMode::font_native);
  const asset::GlyphBitmap *rounded_bitmap = bitmapOf(rounded, "flagged, native, 16.4");
  const asset::GlyphBitmap *sixteen_bitmap = bitmapOf(sixteen, "flagged, native, 16");
  check(rounded_bitmap != nullptr && sixteen_bitmap != nullptr &&
            rounded_bitmap->image.data == sixteen_bitmap->image.data &&
            rounded_bitmap->image.extent == sixteen_bitmap->image.extent,
        "bit 3 with font_native: the size is rounded to a whole ppem");
}

void testRasterizeRejections() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  const auto invalid_scale = asset::make_error_code(asset::FontError::invalid_scale);
  for (const float em : {0.0F, -1.0F, std::numeric_limits<float>::quiet_NaN(),
                         std::numeric_limits<float>::infinity(), 0.001F}) {
    failedRaster(rasterizeGlyph(rasterizer, fx::glyph_a, em), invalid_scale,
                 "an em that is not a finite size of at least 1/128");
  }
  // Above the limit: after quantization (a size that shares the limit's key is accepted).
  const auto limit_exceeded = ft::make_error_code(ft::FreetypeError::limit_exceeded);
  failedRaster(rasterizeGlyph(rasterizer, fx::glyph_a, 1024.5F), limit_exceeded,
               "an em above the default max_em_pixels");
  ft::RasterLimits small = ft::defaultRasterLimits();
  small.max_em_pixels = 8.0F;
  failedRaster(rasterizer.rasterize(asset::GlyphId{fx::glyph_a},
                                    rasterOptions(8.5F, ft::HintingMode::none, small)),
               limit_exceeded, "an em above a lowered max_em_pixels");
  check(rasterizer
            .rasterize(asset::GlyphId{fx::glyph_a},
                       rasterOptions(8.004F, ft::HintingMode::none, small))
            .has_value(),
        "an em with the limit's own 26.6 value is accepted");
  const auto invalid_option = ft::make_error_code(ft::FreetypeError::invalid_option);
  for (const float bad : {0.0F, -1.0F, std::numeric_limits<float>::quiet_NaN(), 16385.0F,
                          std::numeric_limits<float>::infinity(), 0.001F}) {
    ft::RasterLimits limits = ft::defaultRasterLimits();
    limits.max_em_pixels = bad;
    failedRaster(rasterizer.rasterize(asset::GlyphId{fx::glyph_a},
                                      rasterOptions(16.0F, ft::HintingMode::none, limits)),
                 invalid_option, "an unusable max_em_pixels");
  }
  failedRaster(rasterizer.rasterize(asset::GlyphId{fx::glyph_count}, rasterOptions(16.0F)),
               asset::make_error_code(asset::FontError::glyph_out_of_range),
               "a glyph above the glyph count");

  // The bitmap limits, from the outline's box before anything is rendered: A at 16 is 8 x 12.
  {
    ft::RasterLimits limits = ft::defaultRasterLimits();
    limits.max_bitmap_dimension = 11;
    failedRaster(rasterizer.rasterize(asset::GlyphId{fx::glyph_a},
                                      rasterOptions(16.0F, ft::HintingMode::none, limits)),
                 asset::make_error_code(asset::DecodeError::dimension_exceeded),
                 "a height of 12 with max_bitmap_dimension 11");
    limits.max_bitmap_dimension = 12;
    check(rasterizer
              .rasterize(asset::GlyphId{fx::glyph_a},
                         rasterOptions(16.0F, ft::HintingMode::none, limits))
              .has_value(),
          "exactly max_bitmap_dimension");
    limits = ft::defaultRasterLimits();
    limits.max_bitmap_pixels = 95;
    failedRaster(rasterizer.rasterize(asset::GlyphId{fx::glyph_a},
                                      rasterOptions(16.0F, ft::HintingMode::none, limits)),
                 asset::make_error_code(asset::DecodeError::pixel_count_exceeded),
                 "96 pixels with max_bitmap_pixels 95");
    limits.max_bitmap_pixels = 96;
    check(rasterizer
              .rasterize(asset::GlyphId{fx::glyph_a},
                         rasterOptions(16.0F, ft::HintingMode::none, limits))
              .has_value(),
          "exactly max_bitmap_pixels");
    // The space has no bitmap, so no limit applies to it.
    limits.max_bitmap_pixels = 0;
    limits.max_bitmap_dimension = 0;
    const auto space = rasterizer.rasterize(asset::GlyphId{fx::glyph_space},
                                            rasterOptions(16.0F, ft::HintingMode::none, limits));
    check(space.has_value() && !space->has_value(),
          "the space is empty whatever the bitmap limits");
  }
  // A hostile size: the glyph would be 512 x 768 at 1024 px/em; the limit refuses it up front.
  {
    ft::RasterLimits limits = ft::defaultRasterLimits();
    limits.max_bitmap_dimension = 100;
    failedRaster(rasterizer.rasterize(asset::GlyphId{fx::glyph_a},
                                      rasterOptions(1024.0F, ft::HintingMode::none, limits)),
                 asset::make_error_code(asset::DecodeError::dimension_exceeded),
                 "a glyph larger than max_bitmap_dimension");
  }
  // Every failure left the rasterizer usable.
  const auto after = rasterizeGlyph(rasterizer, fx::glyph_a, 16.0F);
  const asset::GlyphBitmap *after_bitmap = bitmapOf(after, "A after the failures");
  check(after_bitmap != nullptr && widthOf(*after_bitmap) == 8 &&
            boxIs(*after_bitmap, {0, 0, 8, 12}, 255),
        "the rasterizer is usable after failed calls");

  auto holder = std::make_unique<ft::FontRasterizer>(openFixture(font));
  ft::FontRasterizer moved = std::move(*holder);
  failedRaster(rasterizeGlyph(*holder, fx::glyph_a, 16.0F),
               ft::make_error_code(ft::FreetypeError::invalid_rasterizer),
               "rasterize on a moved-from rasterizer");
}

void testRasterizeOutlineLimits() {
  const fx::Bytes font = fx::build();
  // A has 4 points and 1 contour; .notdef has 8 points and 2 contours.
  {
    auto options = optionsFor();
    options.ft_limits.max_outline_points = 3;
    ft::FontRasterizer rasterizer = openFixture(font, options);
    failedRaster(rasterizeGlyph(rasterizer, fx::glyph_a, 16.0F),
                 ft::make_error_code(ft::FreetypeError::limit_exceeded),
                 "4 points with max_outline_points 3");
    const auto space = rasterizeGlyph(rasterizer, fx::glyph_space, 16.0F);
    check(space.has_value() && !space->has_value(), "the space has no points to refuse");
    options.ft_limits.max_outline_points = 4;
    ft::FontRasterizer exact = openFixture(font, options);
    check(rasterizeGlyph(exact, fx::glyph_a, 16.0F).has_value(), "exactly max_outline_points");
    failedRaster(rasterizeGlyph(exact, fx::glyph_notdef, 16.0F),
                 ft::make_error_code(ft::FreetypeError::limit_exceeded), "8 points with 4 allowed");
    // The composite E is checked on the loaded outline (its component's 4 points).
    check(rasterizeGlyph(exact, fx::glyph_e, 16.0F).has_value(),
          "the composite counts the points of its loaded outline");
  }
  {
    auto options = optionsFor();
    options.ft_limits.max_contours = 1;
    ft::FontRasterizer rasterizer = openFixture(font, options);
    failedRaster(rasterizeGlyph(rasterizer, fx::glyph_notdef, 16.0F),
                 ft::make_error_code(ft::FreetypeError::limit_exceeded),
                 "2 contours with max_contours 1");
    check(rasterizeGlyph(rasterizer, fx::glyph_a, 16.0F).has_value(), "exactly max_contours");
    options.ft_limits.max_contours = 2;
    ft::FontRasterizer two = openFixture(font, options);
    check(rasterizeGlyph(two, fx::glyph_notdef, 16.0F).has_value(),
          "2 contours with max_contours 2");
  }
}

void testRasterizeMemoryBudget() {
  const fx::Bytes font = fx::build();
  auto attempt = [&](std::uint64_t budget) {
    auto options = optionsFor();
    options.ft_limits.max_memory_bytes = budget;
    return openBytes(font, options);
  };
  // The smallest budget that opens the face.
  std::uint64_t low = 0;
  std::uint64_t high = ft::defaultFreetypeLimits().max_memory_bytes;
  while (high - low > 1) {
    const std::uint64_t middle = low + (high - low) / 2;
    if (attempt(middle).has_value()) {
      high = middle;
    } else {
      low = middle;
    }
  }
  // Room for the face and the small glyphs, but not for a 256 x 384 bitmap (96 KiB).
  const std::uint64_t tight = high + 48ULL * 1024;
  auto opened = attempt(tight);
  if (!check(opened.has_value(), "the tight budget opens")) {
    return;
  }
  failedRaster(rasterizeGlyph(*opened, fx::glyph_a, 512.0F),
               ft::make_error_code(ft::FreetypeError::out_of_memory),
               "a bitmap larger than the remaining budget");
  {
    // Only the check before rendering words its detail like this: FreeType was not asked to
    // allocate the bitmap.
    const auto refused = rasterizeGlyph(*opened, fx::glyph_a, 512.0F);
    check(!refused.has_value() &&
              refused.error().detail().find("does not fit the FreeType memory budget") !=
                  std::string::npos,
          "the refusal comes from the size check before the render");
  }
  // The refusal is not sticky: a small glyph works afterwards, and the failure repeats.
  const auto small = rasterizeGlyph(*opened, fx::glyph_a, 16.0F);
  const asset::GlyphBitmap *small_bitmap = bitmapOf(small, "a small glyph after the refusal");
  check(small_bitmap != nullptr && boxIs(*small_bitmap, {0, 0, 8, 12}, 255),
        "a refused bitmap does not poison later calls");
  failedRaster(rasterizeGlyph(*opened, fx::glyph_a, 512.0F),
               ft::make_error_code(ft::FreetypeError::out_of_memory), "the refusal repeats");
  // Metrics after a refusal.
  check(opened->metrics(asset::GlyphId{fx::glyph_a}).has_value(), "metrics after the refusal");
  // The default budget renders the same glyph.
  ft::FontRasterizer roomy = openFixture(font);
  const auto big = rasterizeGlyph(roomy, fx::glyph_a, 512.0F);
  const asset::GlyphBitmap *big_bitmap = bitmapOf(big, "A at 512 px/em");
  check(big_bitmap != nullptr && widthOf(*big_bitmap) == 256 && heightOf(*big_bitmap) == 384,
        "the same glyph fits the default budget");
}

void testRasterizeAtlasContract() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  const auto result = rasterizeGlyph(rasterizer, fx::glyph_d, 16.0F);
  const asset::GlyphBitmap *bitmap = bitmapOf(result, "D for the atlas");
  if (bitmap == nullptr) {
    return;
  }
  const auto key = asset::makeRasterKey(bitmap->key, bitmap->kind, 16.0F);
  if (!check(key.has_value(), "a raster key")) {
    return;
  }
  // One 32 x 32 page; the glyph is placed with one pixel of padding on every side.
  constexpr std::uint32_t page_size = 32;
  asset::GlyphAtlas atlas;
  atlas.kind = asset::GlyphRasterKind::coverage;
  atlas.page_extent = asset::AtlasExtent{page_size, page_size};
  asset::ImageData page;
  page.format = asset::PixelFormat::r8;
  page.interpretation = asset::ColorInterpretation::linear;
  page.alpha = asset::AlphaMode::none;
  page.extent = asset::ImageExtent{page_size, page_size, 1};
  page.data.assign(static_cast<std::size_t>(page_size) * page_size, std::byte{0});
  page.subresources.push_back(asset::ImageSubresource{
      .mip = 0, .layer = 0, .offset = 0, .row_pitch = page_size, .slice_pitch = page.data.size()});
  const std::uint32_t pad = 1;
  const std::uint32_t w = widthOf(*bitmap);
  const std::uint32_t h = heightOf(*bitmap);
  for (std::uint32_t y = 0; y < h; ++y) {
    for (std::uint32_t x = 0; x < w; ++x) {
      page.data[static_cast<std::size_t>(y + pad) * page_size + (x + pad)] =
          bitmap->image.data[static_cast<std::size_t>(y) * w + x];
    }
  }
  atlas.pages.push_back(std::move(page));
  asset::GlyphAtlasEntry entry;
  entry.raster = *key;
  entry.rect = asset::AtlasRect{0, 0, w + 2 * pad, h + 2 * pad};
  entry.content = asset::AtlasRect{pad, pad, w, h};
  entry.page = 0;
  entry.bearing_x_px = bitmap->bearing_x_px;
  entry.bearing_y_px = bitmap->bearing_y_px;
  atlas.entries.push_back(std::move(entry));
  const asset::AtlasValidateOptions options(asset::defaultAtlasLimits(), true);
  const auto valid = asset::validate(atlas, options);
  check(valid.has_value(), "an atlas holding the rasterized bitmap validates");
  check(atlas.find(*key) != nullptr, "the entry is found by the RasterKey of the bitmap");
  const auto uv = asset::uvFromRect(atlas.entries.front().content, atlas.page_extent, 0.0F);
  check(uv.has_value(), "the content rectangle has texture coordinates");
}

// The hostile-input smoke test again, now through the glyph functions.
void testRasterizeHostile() {
  ft::FontOpenOptions options = optionsFor();
  options.limits.max_input_bytes = 1U << 20;
  options.font_limits.max_glyphs_per_face = 1024;
  options.ft_limits.max_memory_bytes = 1U << 20;
  const fx::Bytes original = fx::build();
  ft::RasterLimits limits = ft::defaultRasterLimits();
  limits.max_bitmap_dimension = 512;
  limits.max_bitmap_pixels = std::uint64_t{512} * 512;
  const auto acceptable = [](const terreate::Error &error) {
    const std::error_category &category = error.code().category();
    return category == ft::freetype_error_category() || category == asset::font_error_category() ||
           category == asset::decode_error_category();
  };
  bool ok = true;
  const auto probe = [&](const fx::Bytes &bytes) {
    auto opened = openBytes(bytes, options);
    if (!opened.has_value()) {
      return;
    }
    for (std::uint32_t glyph = 0; glyph < opened->face().glyph_count && glyph < 16; ++glyph) {
      const auto metrics = opened->metrics(asset::GlyphId{glyph});
      ok = ok && (metrics.has_value() ? asset::validate(*metrics, opened->face()).has_value()
                                      : acceptable(metrics.error()));
      for (const ft::HintingMode hinting : {ft::HintingMode::none, ft::HintingMode::font_native}) {
        const auto raster =
            opened->rasterize(asset::GlyphId{glyph}, rasterOptions(48.0F, hinting, limits));
        if (!raster.has_value()) {
          ok = ok && acceptable(raster.error());
        } else if (raster->has_value()) {
          ok = ok && asset::validate(**raster).has_value();
        }
      }
    }
  };
  for (std::size_t position = 0; position < original.size(); ++position) {
    for (const std::uint8_t mask : {std::uint8_t{0xFF}, std::uint8_t{0x80}, std::uint8_t{0x01}}) {
      fx::Bytes flipped = original;
      flipped[position] = static_cast<std::uint8_t>(flipped[position] ^ mask);
      probe(flipped);
    }
  }
  check(ok, "every flipped font gives named errors or valid metrics and bitmaps");
}

// The release and a few pixel checksums, so a log of this test says which FreeType produced which
// bytes (the golden values above are tolerances, not hashes, because releases differ slightly).
void logRasterEvidence() {
  ft::FontRasterizer rasterizer = openFixture(fx::build());
  const std::string *version = customText(rasterizer.face(), "freetype.version");
  std::printf("%s: freetype.version=%s\n", test_name, version != nullptr ? version->c_str() : "?");
  for (const std::uint16_t glyph : {fx::glyph_b, fx::glyph_c, fx::glyph_d}) {
    for (const float em : {16.0F, 23.7F}) {
      const auto result = rasterizeGlyph(rasterizer, glyph, em);
      if (result.has_value() && result->has_value()) {
        std::printf("%s: glyph=%u em=%.1f size=%ux%u sum=%llu fnv=%016llx\n", test_name,
                    static_cast<unsigned>(glyph), static_cast<double>(em), widthOf(**result),
                    heightOf(**result), static_cast<unsigned long long>(coverageSum(**result)),
                    static_cast<unsigned long long>(pixelHash(**result)));
      }
    }
  }
}

} // namespace

int main(int argc, char **) {
  (void)argc;
  try {
    testBuilderStructure();
    testOpenValues();
    testDeterminismAndMove();
    testCollection();
    testContainers();
    testLimits();
    testHostile();
    testEnvironment();
    testThreads();
    testGlyphIndex();
    testMetrics();
    testRasterizeGolden();
    testRasterizeDeterminism();
    testHinting();
    testRasterizeRejections();
    testRasterizeOutlineLimits();
    testRasterizeMemoryBudget();
    testRasterizeAtlasContract();
    testRasterizeHostile();
    logRasterEvidence();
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
