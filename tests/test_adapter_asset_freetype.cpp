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

  for (const fx::Bytes &original : {fx::build(), fx::buildCollection(), fx::buildCff()}) {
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
void rasterizeHostile(const fx::Bytes &original, const char *message) {
  ft::FontOpenOptions options = optionsFor();
  options.limits.max_input_bytes = 1U << 20;
  options.font_limits.max_glyphs_per_face = 1024;
  options.ft_limits.max_memory_bytes = 1U << 20;
  ft::RasterLimits limits = ft::defaultRasterLimits();
  limits.max_bitmap_dimension = 512;
  limits.max_bitmap_pixels = std::uint64_t{512} * 512;
  check(openBytes(original, options).has_value(),
        "the unflipped font opens under the hostile test's limits (the flips are not vacuous)");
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
      const auto outline =
          opened->outline(asset::GlyphId{glyph}, ft::OutlineOptions(asset::defaultOutlineLimits()));
      ok = ok && (outline.has_value()
                      ? asset::validate(*outline, asset::defaultOutlineLimits(), opened->face())
                            .has_value()
                      : acceptable(outline.error()));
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
  check(ok, message);
}

void testRasterizeHostile() {
  rasterizeHostile(fx::build(),
                   "every flipped font gives named errors or valid metrics and bitmaps");
}

// ---- Outlines (#527) ---------------------------------------------------------------------------

using Outline = terreate::Result<asset::GlyphOutline>;
using Point = asset::OutlinePoint;
using Kind = asset::OutlineSegmentKind;

Outline outlineOf(ft::FontRasterizer &rasterizer, std::uint32_t glyph,
                  const asset::OutlineLimits &limits) {
  return rasterizer.outline(asset::GlyphId{glyph}, ft::OutlineOptions(limits));
}

Outline outlineOf(ft::FontRasterizer &rasterizer, std::uint32_t glyph) {
  return outlineOf(rasterizer, glyph, asset::defaultOutlineLimits());
}

const asset::GlyphOutline *outlineValue(const Outline &result, const char *message) {
  if (!result.has_value()) {
    check(false, message);
    return nullptr;
  }
  return &*result;
}

asset::OutlineSegment lineSegment(const Point &end) {
  return asset::OutlineSegment{Kind::line, Point{}, Point{}, end};
}

asset::OutlineSegment quadSegment(const Point &control, const Point &end) {
  return asset::OutlineSegment{Kind::quadratic, control, Point{}, end};
}

struct ExpectedContour {
  Point start;
  std::vector<asset::OutlineSegment> segments;
};

// The signed area of the contract: the sum of x[i] * y[i + 1] - x[i + 1] * y[i] over the polygon
// through the start and every control and end point, the implicit closing line included.
std::int64_t signedArea(const asset::OutlineContour &contour) {
  std::vector<Point> points{contour.start};
  for (const asset::OutlineSegment &segment : contour.segments) {
    if (segment.kind != Kind::line) {
      points.push_back(segment.c1);
    }
    if (segment.kind == Kind::cubic) {
      points.push_back(segment.c2);
    }
    points.push_back(segment.end);
  }
  std::int64_t sum = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const Point &a = points[i];
    const Point &b = points[(i + 1) % points.size()];
    sum += static_cast<std::int64_t>(a.x) * b.y - static_cast<std::int64_t>(b.x) * a.y;
  }
  return sum;
}

// Whether the outline has exactly these contours, in order, closed, with a non-zero fill rule, the
// glyph, and no custom entries.
bool outlineIs(const asset::GlyphOutline &outline, std::uint32_t glyph,
               const std::vector<ExpectedContour> &expected) {
  if (outline.glyph.value != glyph || outline.fill_rule != asset::OutlineFillRule::non_zero ||
      !outline.custom.empty() || outline.contours.size() != expected.size()) {
    return false;
  }
  for (std::size_t i = 0; i < expected.size(); ++i) {
    const asset::OutlineContour &got = outline.contours[i];
    if (!got.closed || got.start != expected[i].start || got.segments != expected[i].segments) {
      return false;
    }
  }
  return true;
}

// y up font-file numbers to the contract's y down.
Point down(const Point &up) { return Point{up.x, -up.y}; }

void testOutlineGolden() {
  const fx::Bytes font = fx::build({.extra_outline_glyphs = true});
  ft::FontRasterizer rasterizer = openFixture(font);
  check(rasterizer.face().glyph_count == fx::glyph_count_extended, "the extended fixture");

  // A: the rectangle x 128..640, y 0..768 (y up) is four points: a start and three lines. The
  // closing line is implicit, not stored. y is negated: the top edge is y = -768.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_a);
    const asset::GlyphOutline *a = outlineValue(result, "A has an outline");
    if (a != nullptr) {
      check(outlineIs(*a, fx::glyph_a,
                      {{down({128, 0}),
                        {lineSegment(down({128, 768})), lineSegment(down({640, 768})),
                         lineSegment(down({640, 0}))}}}),
            "A: the rectangle, y flipped, no stored closing line");
      check(a->contours.size() == 1 && signedArea(a->contours.front()) == std::int64_t{786'432},
            "A: an outer TrueType contour has S > 0 in the contract's y down coordinates");
      check(asset::validate(*a, asset::defaultOutlineLimits(), rasterizer.face()).has_value(),
            "A validates");
    }
  }
  // B, C.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_b);
    const asset::GlyphOutline *b = outlineValue(result, "B has an outline");
    if (b != nullptr) {
      check(outlineIs(*b, fx::glyph_b,
                      {{down({100, 0}),
                        {lineSegment(down({100, 700})), lineSegment(down({613, 700})),
                         lineSegment(down({613, 0}))}}}),
            "B: the rectangle");
    }
  }
  {
    const auto result = outlineOf(rasterizer, fx::glyph_c);
    const asset::GlyphOutline *c = outlineValue(result, "C has an outline");
    if (c != nullptr) {
      check(outlineIs(
                *c, fx::glyph_c,
                {{down({128, 0}), {lineSegment(down({128, 768})), lineSegment(down({768, 0}))}}}),
            "C: the triangle is a start and two lines (the third edge is the implicit closing)");
      check(c->contours.size() == 1 && signedArea(c->contours.front()) == std::int64_t{491'520},
            "C: S > 0");
    }
  }
  // D: quadratic segments with the exact control points; the closing line is implicit.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_d);
    const asset::GlyphOutline *d = outlineValue(result, "D has an outline");
    if (d != nullptr) {
      check(outlineIs(*d, fx::glyph_d,
                      {{down({128, 0}),
                        {lineSegment(down({128, 768})), lineSegment(down({512, 768})),
                         quadSegment(down({768, 768}), down({768, 384})),
                         quadSegment(down({768, 0}), down({512, 0}))}}}),
            "D: lines and quadratic segments with their control points");
      check(d->contours.size() == 1 && signedArea(d->contours.front()) > 0, "D: S > 0");
    }
  }
  // E: the composite is A translated by (128, 64) y up, that is (128, -64) y down.
  {
    const auto a_result = outlineOf(rasterizer, fx::glyph_a);
    const auto e_result = outlineOf(rasterizer, fx::glyph_e);
    const asset::GlyphOutline *e = outlineValue(e_result, "E has an outline");
    if (e != nullptr) {
      check(outlineIs(*e, fx::glyph_e,
                      {{down({256, 64}),
                        {lineSegment(down({256, 832})), lineSegment(down({768, 832})),
                         lineSegment(down({768, 64}))}}}),
            "E: the composite resolved");
      if (a_result.has_value()) {
        asset::GlyphOutline moved = *a_result;
        moved.glyph = asset::GlyphId{fx::glyph_e};
        for (asset::OutlineContour &contour : moved.contours) {
          contour.start = Point{contour.start.x + fx::e_dx, contour.start.y - fx::e_dy};
          for (asset::OutlineSegment &segment : contour.segments) {
            segment.end = Point{segment.end.x + fx::e_dx, segment.end.y - fx::e_dy};
          }
        }
        check(moved == *e, "E equals A translated by (e_dx, -e_dy)");
      }
    }
  }
  // .notdef: two contours in the file's order. The outer one is S > 0 and the hole S < 0 (in
  // TrueType the outer contour is clockwise in the file's y up plane, the hole counter-clockwise;
  // negating y reverses both).
  {
    const auto result = outlineOf(rasterizer, fx::glyph_notdef);
    const asset::GlyphOutline *n = outlineValue(result, ".notdef has an outline");
    if (n != nullptr) {
      check(outlineIs(*n, fx::glyph_notdef,
                      {{down({128, 0}),
                        {lineSegment(down({128, 768})), lineSegment(down({896, 768})),
                         lineSegment(down({896, 0}))}},
                       {down({192, 64}),
                        {lineSegment(down({832, 64})), lineSegment(down({832, 704})),
                         lineSegment(down({192, 704}))}}}),
            ".notdef: the outer contour and the hole, in order");
      check(n->contours.size() == 2 && signedArea(n->contours[0]) == std::int64_t{1'179'648} &&
                signedArea(n->contours[1]) == std::int64_t{-819'200},
            ".notdef: outer S > 0, hole S < 0");
    }
  }
  // The space has an outline without contours.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_space);
    const asset::GlyphOutline *space = outlineValue(result, "the space has an outline");
    if (space != nullptr) {
      check(outlineIs(*space, fx::glyph_space, {}), "the space: zero contours");
      check(!asset::outlineControlBox(*space).has_value(), "no points, no control box");
    }
  }
}

void testOutlineContourRules() {
  const fx::Bytes font = fx::build({.extra_outline_glyphs = true});
  ft::FontRasterizer rasterizer = openFixture(font);
  // F: the consecutive off-curve points (384,768) and (640,768) imply the on-curve point (512,768)
  // between them: two quadratic segments, the first ending at the midpoint.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_f);
    const asset::GlyphOutline *f = outlineValue(result, "F has an outline");
    if (f != nullptr) {
      check(outlineIs(
                *f, fx::glyph_f,
                {{down({128, 0}),
                  {lineSegment(down({128, 768})), quadSegment(down({384, 768}), down({512, 768})),
                   quadSegment(down({640, 768}), down({640, 0}))}}}),
            "F: the implied midpoint between two off-curve points");
    }
  }
  // G: the contour starts with an off-curve point and ends on-curve: it starts at the last point
  // (128, 384); that point is not repeated as a segment end except through the implicit closing.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_g);
    const asset::GlyphOutline *g = outlineValue(result, "G has an outline");
    if (g != nullptr) {
      check(outlineIs(*g, fx::glyph_g,
                      {{down({128, 384}),
                        {quadSegment(down({128, 768}), down({640, 768})),
                         lineSegment(down({640, 0})), lineSegment(down({128, 0}))}}}),
            "G: a contour starting off-curve starts at its last (on-curve) point");
    }
  }
  // H: the first and the last point are off-curve: the contour starts at their midpoint, (128, y)
  // with y = (0 + -767) / 2 truncated toward zero = -383 in the file's numbers, +383 y down. The
  // last segment is the quadratic back to that start.
  {
    const auto result = outlineOf(rasterizer, fx::glyph_h);
    const asset::GlyphOutline *h = outlineValue(result, "H has an outline");
    if (h != nullptr) {
      check(
          outlineIs(*h, fx::glyph_h,
                    {{down({128, -383}),
                      {quadSegment(down({128, 0}), down({640, 0})), lineSegment(down({640, -768})),
                       quadSegment(down({128, -767}), down({128, -383}))}}}),
          "H: both ends off-curve start at the midpoint (rounded toward zero, y up)");
    }
  }
  // The conservative control box of each non-empty glyph equals the metrics' box for the glyphs
  // whose curve extrema are on-curve (all fixture glyphs but the extras, whose control points lie
  // outside the curve).
  for (std::uint16_t glyph = 0; glyph < fx::glyph_count; ++glyph) {
    if (glyph == fx::glyph_space) {
      continue;
    }
    const auto result = outlineOf(rasterizer, glyph);
    const auto metrics = rasterizer.metrics(asset::GlyphId{glyph});
    if (!check(result.has_value() && metrics.has_value(), "outline and metrics of a glyph")) {
      continue;
    }
    const auto box = asset::outlineControlBox(*result);
    check(box.has_value() && box->x == metrics->bearing_x && box->y == metrics->bearing_y &&
              box->width == metrics->width && box->height == metrics->height,
          "the control box of the outline is the metrics' box (same y down convention)");
  }
}

void testOutlineConsistency() {
  const fx::Bytes font = fx::build({.extra_outline_glyphs = true});
  ft::FontRasterizer rasterizer = openFixture(font);
  const asset::OutlineLimits limits = asset::defaultOutlineLimits();
  for (std::uint16_t glyph = 0; glyph < fx::glyph_count_extended; ++glyph) {
    const auto result = outlineOf(rasterizer, glyph);
    const auto metrics = rasterizer.metrics(asset::GlyphId{glyph});
    if (!check(result.has_value() && metrics.has_value(), "every fixture glyph has an outline")) {
      continue;
    }
    check(metrics->has_outline, "metrics say has_outline");
    check(asset::validate(*result, limits, rasterizer.face()).has_value(),
          "the outline of every fixture glyph passes validate");
    check(std::ranges::all_of(result->contours,
                              [](const asset::OutlineContour &contour) {
                                return contour.closed && !contour.segments.empty();
                              }),
          "every contour is closed and has segments");
  }

  // Determinism: a second rasterizer on the same bytes, and repeated calls, give equal values; a
  // size set by rasterize in between changes nothing.
  ft::FontRasterizer other = openFixture(font);
  for (std::uint16_t glyph = 0; glyph < fx::glyph_count_extended; ++glyph) {
    const auto first = outlineOf(rasterizer, glyph);
    const auto sized = rasterizer.rasterize(asset::GlyphId{fx::glyph_a}, rasterOptions(37.5F));
    check(sized.has_value(), "rasterize between outline calls");
    const auto again = outlineOf(rasterizer, glyph);
    const auto from_other = outlineOf(other, glyph);
    check(first.has_value() && again.has_value() && from_other.has_value() && *first == *again &&
              *first == *from_other,
          "outline is deterministic across calls and rasterizers");
  }
  // And outline does not disturb rasterize.
  const auto before = rasterizeGlyph(other, fx::glyph_a, 16.0F);
  const auto between = outlineOf(other, fx::glyph_d);
  const auto after = rasterizeGlyph(other, fx::glyph_a, 16.0F);
  check(between.has_value() && before.has_value() && after.has_value() && before->has_value() &&
            after->has_value() && sameBitmap(**before, **after),
        "outline does not change what rasterize returns");

  // Variant: long loca.
  ft::FontRasterizer long_loca = openFixture(fx::build({.long_loca = true}));
  const auto a_long = outlineOf(long_loca, fx::glyph_a);
  const auto a_short = outlineOf(other, fx::glyph_a);
  check(a_long.has_value() && a_short.has_value() && *a_long == *a_short,
        "long loca, same outline");
}

void testOutlineRejections() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  for (const std::uint32_t glyph : {std::uint32_t{fx::glyph_count}, std::uint32_t{0xFFFFFFFFU}}) {
    failedWithCode(outlineOf(rasterizer, glyph),
                   asset::make_error_code(asset::FontError::glyph_out_of_range),
                   "a glyph that is not below the glyph count");
  }
  check(outlineOf(rasterizer, fx::glyph_a).has_value(), "usable after the failed calls");

  auto holder = std::make_unique<ft::FontRasterizer>(openFixture(font));
  ft::FontRasterizer moved = std::move(*holder);
  failedWithCode(outlineOf(*holder, fx::glyph_a),
                 ft::make_error_code(ft::FreetypeError::invalid_rasterizer),
                 "outline on a moved-from rasterizer");
  check(outlineOf(moved, fx::glyph_a).has_value(), "the moved-to rasterizer works");
}

void testOutlineLimitChecks() {
  const fx::Bytes font = fx::build({.extra_outline_glyphs = true});
  const auto freetype_limit = ft::make_error_code(ft::FreetypeError::limit_exceeded);
  const auto outline_limit = asset::make_error_code(asset::FontError::outline_limit_exceeded);
  // FreetypeLimits, checked on the loaded FreeType outline (A: 4 points, .notdef: 8 points and 2
  // contours).
  {
    auto options = optionsFor();
    options.ft_limits.max_outline_points = 3;
    ft::FontRasterizer rasterizer = openFixture(font, options);
    failedWithCode(outlineOf(rasterizer, fx::glyph_a), freetype_limit,
                   "4 points with FreetypeLimits::max_outline_points 3");
    check(outlineOf(rasterizer, fx::glyph_space).has_value(), "the space has no points to refuse");
    // FreetypeLimits is checked first: it wins over an OutlineLimits that also fails.
    failedWithCode(outlineOf(rasterizer, fx::glyph_a, asset::OutlineLimits{0, 0}), freetype_limit,
                   "FreetypeLimits wins when both limits are exceeded");
    options.ft_limits.max_outline_points = 4;
    ft::FontRasterizer exact = openFixture(font, options);
    check(outlineOf(exact, fx::glyph_a).has_value(), "exactly max_outline_points");
    {
      auto both = optionsFor();
      both.ft_limits.max_contours = 1;
      ft::FontRasterizer contours = openFixture(font, both);
      failedWithCode(outlineOf(contours, fx::glyph_notdef, asset::OutlineLimits{0, 1024}),
                     freetype_limit, "FreetypeLimits contours win over OutlineLimits contours");
    }
    failedWithCode(outlineOf(exact, fx::glyph_notdef), freetype_limit, "8 points with 4 allowed");
    check(outlineOf(exact, fx::glyph_e).has_value(), "the composite counts its loaded points");
  }
  {
    auto options = optionsFor();
    options.ft_limits.max_contours = 1;
    ft::FontRasterizer rasterizer = openFixture(font, options);
    failedWithCode(outlineOf(rasterizer, fx::glyph_notdef), freetype_limit,
                   "2 contours with FreetypeLimits::max_contours 1");
    check(outlineOf(rasterizer, fx::glyph_a).has_value(), "exactly max_contours");
  }
  // OutlineLimits, one member at a time. The default FreetypeLimits are far above these.
  ft::FontRasterizer rasterizer = openFixture(font);
  failedWithCode(outlineOf(rasterizer, fx::glyph_notdef, asset::OutlineLimits{1, 1024}),
                 outline_limit, ".notdef: 2 contours with OutlineLimits::max_contours 1");
  check(outlineOf(rasterizer, fx::glyph_notdef, asset::OutlineLimits{2, 1024}).has_value(),
        ".notdef: exactly max_contours 2");
  failedWithCode(outlineOf(rasterizer, fx::glyph_a, asset::OutlineLimits{1024, 3}), outline_limit,
                 "A: 4 points with OutlineLimits::max_points 3");
  check(outlineOf(rasterizer, fx::glyph_a, asset::OutlineLimits{1024, 4}).has_value(),
        "A: exactly max_points 4");
  failedWithCode(outlineOf(rasterizer, fx::glyph_notdef, asset::OutlineLimits{1024, 7}),
                 outline_limit, ".notdef: 8 points with max_points 7");
  check(outlineOf(rasterizer, fx::glyph_notdef, asset::OutlineLimits{1024, 8}).has_value(),
        ".notdef: exactly max_points 8");
  // The points are counted as the contract counts them (a quadratic is 2): D is 1 + 1 + 1 + 2 + 2
  // = 7 and F, with its implied midpoint, is 1 + 1 + 2 + 2 = 6 although the font has 5.
  failedWithCode(outlineOf(rasterizer, fx::glyph_d, asset::OutlineLimits{1024, 6}), outline_limit,
                 "D: 7 points with max_points 6");
  check(outlineOf(rasterizer, fx::glyph_d, asset::OutlineLimits{1024, 7}).has_value(),
        "D: exactly max_points 7");
  failedWithCode(outlineOf(rasterizer, fx::glyph_f, asset::OutlineLimits{1024, 5}), outline_limit,
                 "F: the implied midpoint counts (6 points)");
  check(outlineOf(rasterizer, fx::glyph_f, asset::OutlineLimits{1024, 6}).has_value(),
        "F: exactly max_points 6");
  // A value-initialized OutlineLimits accepts only outlines without contours.
  check(outlineOf(rasterizer, fx::glyph_space, asset::OutlineLimits{}).has_value(),
        "zero limits accept the space");
  failedWithCode(outlineOf(rasterizer, fx::glyph_a, asset::OutlineLimits{}), outline_limit,
                 "zero limits refuse a glyph with a contour");
  check(outlineOf(rasterizer, fx::glyph_a).has_value(), "usable after limit failures");
}

// An exact non-zero fill by point sampling at the pixel centers, for outlines made of lines only:
// the winding number of the contours around the center of every pixel of the box. For geometry
// whose edges lie on pixel boundaries a pixel is covered entirely or not at all, so the sample is
// exact. Coordinates are font units (y down); a pixel is `units_per_pixel` units wide. Returns the
// coverage of the box [origin_x, origin_x + width) x [origin_y, origin_y + height) in pixels
// (origin = the pixel of the top-left corner relative to the pen origin), 255 or 0 per pixel.
struct PixelBoxSpec {
  std::int32_t origin_x;
  std::int32_t origin_y;
  std::uint32_t width;
  std::uint32_t height;
};

int windingAt(const asset::GlyphOutline &outline, std::int64_t sample_x, std::int64_t sample_y) {
  int winding = 0;
  for (const asset::OutlineContour &contour : outline.contours) {
    Point from = contour.start;
    std::vector<Point> ends;
    ends.reserve(contour.segments.size() + 1);
    for (const asset::OutlineSegment &segment : contour.segments) {
      ends.push_back(segment.end);
    }
    ends.push_back(contour.start); // the implicit closing line
    for (const Point &to : ends) {
      const bool from_below = from.y <= sample_y;
      const bool to_below = to.y <= sample_y;
      if (from_below != to_below) {
        const std::int64_t dy = static_cast<std::int64_t>(to.y) - from.y;
        // The edge's x at the sample row minus the sample x, times dy (to keep it integer).
        const std::int64_t offset = (static_cast<std::int64_t>(from.x) - sample_x) * dy +
                                    (sample_y - static_cast<std::int64_t>(from.y)) *
                                        (static_cast<std::int64_t>(to.x) - from.x);
        if ((offset > 0) == (dy > 0) && offset != 0) {
          winding += dy > 0 ? 1 : -1;
        }
      }
      from = to;
    }
  }
  return winding;
}

void expectOutlineMatchesBitmap(const asset::GlyphOutline &outline,
                                const asset::GlyphBitmap &bitmap, std::int64_t units_per_pixel,
                                const char *message) {
  bool all_equal = true;
  std::size_t covered = 0;
  for (std::uint32_t y = 0; y < heightOf(bitmap); ++y) {
    for (std::uint32_t x = 0; x < widthOf(bitmap); ++x) {
      const std::int64_t sample_x =
          (static_cast<std::int64_t>(bitmap.bearing_x_px) + x) * units_per_pixel +
          units_per_pixel / 2;
      const std::int64_t sample_y =
          (static_cast<std::int64_t>(bitmap.bearing_y_px) + y) * units_per_pixel +
          units_per_pixel / 2;
      const int mine = windingAt(outline, sample_x, sample_y) != 0 ? 255 : 0;
      covered += mine != 0 ? 1U : 0U;
      all_equal = all_equal && mine == pixelAt(bitmap, x, y);
    }
  }
  check(all_equal && covered > 0, message);
}

// The end-to-end check of the conventions: the pixels a trivial exact filler draws from the
// OUTLINE (font units scaled by em / units, y down) are the pixels FreeType rendered for the same
// glyph. A wrong y flip, scale or direction would change them.
void testOutlineMatchesRasterization() {
  const fx::Bytes font = fx::build();
  ft::FontRasterizer rasterizer = openFixture(font);
  const std::int64_t units_per_pixel = rasterizer.face().units.units_per_em / 16;
  check(units_per_pixel * 16 == rasterizer.face().units.units_per_em && units_per_pixel == 64,
        "the fixture is pixel aligned at 16 px/em: 64 units per pixel");
  for (const std::uint16_t glyph : {fx::glyph_a, fx::glyph_notdef}) {
    const auto outline = outlineOf(rasterizer, glyph);
    const auto bitmap = rasterizeGlyph(rasterizer, glyph, em16);
    const asset::GlyphBitmap *raster = bitmapOf(bitmap, "the glyph rasterizes");
    if (!check(outline.has_value(), "the glyph has an outline") || raster == nullptr) {
      continue;
    }
    expectOutlineMatchesBitmap(*outline, *raster, units_per_pixel,
                               glyph == fx::glyph_a
                                   ? "A: the outline filled by the test equals FreeType's bitmap"
                                   : ".notdef: the outline (hole included) filled by the test "
                                     "equals FreeType's bitmap");
    // The box in pixels: the outline's control box scaled is the bitmap's box.
    const auto box = asset::outlineControlBox(*outline);
    if (box.has_value()) {
      check(box->x == raster->bearing_x_px * units_per_pixel &&
                box->y == raster->bearing_y_px * units_per_pixel &&
                box->width == static_cast<std::int64_t>(widthOf(*raster)) * units_per_pixel &&
                box->height == static_cast<std::int64_t>(heightOf(*raster)) * units_per_pixel,
            "the outline's control box scaled to pixels is the bitmap's box");
    }
  }
  // The filler is a real test: with y NOT flipped, A would fall outside the bitmap's rows.
  const auto a = outlineOf(rasterizer, fx::glyph_a);
  const auto a_bitmap = rasterizeGlyph(rasterizer, fx::glyph_a, em16);
  const asset::GlyphBitmap *raster = bitmapOf(a_bitmap, "A rasterizes again");
  if (a.has_value() && raster != nullptr) {
    asset::GlyphOutline mirrored = *a;
    for (asset::OutlineContour &contour : mirrored.contours) {
      contour.start.y = -contour.start.y;
      for (asset::OutlineSegment &segment : contour.segments) {
        segment.end.y = -segment.end.y;
      }
    }
    std::size_t covered = 0;
    for (std::uint32_t y = 0; y < heightOf(*raster); ++y) {
      for (std::uint32_t x = 0; x < widthOf(*raster); ++x) {
        covered +=
            windingAt(mirrored,
                      (static_cast<std::int64_t>(raster->bearing_x_px) + x) * units_per_pixel + 32,
                      (static_cast<std::int64_t>(raster->bearing_y_px) + y) * units_per_pixel +
                          32) != 0
                ? 1U
                : 0U;
      }
    }
    check(covered == 0, "a mirrored A would not cover the bitmap (the check can fail)");
  }
}

// ---------------------------------------------------------------------------------------
// CFF / OpenType ('OTTO') fonts (#534)
// ---------------------------------------------------------------------------------------

namespace cff = fx::cff;

// A reader for the pieces of the CFF table the tests check (an independent decoder of what the
// builder encodes: INDEX, DICT and Type 2 charstring numbers).
struct CffIndex {
  std::size_t end = 0;
  std::vector<fx::Bytes> items;
};

struct Slice {
  std::size_t at;
  std::size_t size;
};

std::size_t beAt(const fx::Bytes &bytes, Slice slice) {
  std::size_t value = 0;
  for (std::size_t i = 0; i < slice.size; ++i) {
    value = (value << 8U) | bytes.at(slice.at + i);
  }
  return value;
}

CffIndex parseIndex(const fx::Bytes &table, std::size_t at) {
  CffIndex index;
  const std::size_t count = beAt(table, {at, 2});
  if (count == 0) {
    index.end = at + 2;
    return index;
  }
  const std::size_t off_size = table.at(at + 2);
  const std::size_t offsets = at + 3;
  const std::size_t data = offsets + (count + 1) * off_size - 1; // offsets are 1-based
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t from = beAt(table, {offsets + i * off_size, off_size});
    const std::size_t to = beAt(table, {offsets + (i + 1) * off_size, off_size});
    index.items.emplace_back(table.begin() + static_cast<std::ptrdiff_t>(data + from),
                             table.begin() + static_cast<std::ptrdiff_t>(data + to));
  }
  index.end = data + beAt(table, {offsets + count * off_size, off_size});
  return index;
}

// One number of a DICT or a charstring at `at` (advanced past it); false for an operator byte.
bool readCffNumber(const fx::Bytes &bytes, std::size_t &at, long &value) {
  const long b0 = bytes.at(at);
  if (b0 >= 32 && b0 <= 246) {
    value = b0 - 139;
    at += 1;
  } else if (b0 >= 247 && b0 <= 250) {
    value = (b0 - 247) * 256 + bytes.at(at + 1) + 108;
    at += 2;
  } else if (b0 >= 251 && b0 <= 254) {
    value = -(b0 - 251) * 256 - bytes.at(at + 1) - 108;
    at += 2;
  } else if (b0 == 28) {
    value = static_cast<std::int16_t>((bytes.at(at + 1) << 8U) | bytes.at(at + 2));
    at += 3;
  } else if (b0 == 29) {
    value = static_cast<std::int32_t>(beAt(bytes, {at + 1, 4}));
    at += 5;
  } else {
    return false;
  }
  return true;
}

struct CffOperation {
  int op = 0;
  std::vector<long> operands;
  bool operator==(const CffOperation &) const = default;
};

// The operations of a DICT or a charstring (an operator ends each operation).
std::vector<CffOperation> decodeCff(const fx::Bytes &bytes) {
  std::vector<CffOperation> out;
  CffOperation current;
  std::size_t at = 0;
  while (at < bytes.size()) {
    long value = 0;
    if (readCffNumber(bytes, at, value)) {
      current.operands.push_back(value);
      continue;
    }
    current.op = bytes[at] == 12 ? 1200 + bytes.at(at + 1) : bytes[at];
    at += bytes[at] == 12 ? 2 : 1;
    out.push_back(std::move(current));
    current = CffOperation{};
  }
  return out;
}

const CffOperation *findOperation(const std::vector<CffOperation> &operations, int op) {
  for (const CffOperation &operation : operations) {
    if (operation.op == op) {
      return &operation;
    }
  }
  return nullptr;
}

// The charstrings of a CFF font built by the builder (empty if the structure is not as built).
std::vector<fx::Bytes> charStringsOf(const fx::Bytes &font) {
  const auto tables = fx::parseDirectory(font);
  const auto *record = fx::findTable(tables, "CFF ");
  if (record == nullptr) {
    return {};
  }
  const fx::Bytes table(font.begin() + record->offset,
                        font.begin() + record->offset + record->length);
  const CffIndex names = parseIndex(table, 4);
  const CffIndex tops = parseIndex(table, names.end);
  if (tops.items.empty()) {
    return {};
  }
  const std::vector<CffOperation> top = decodeCff(tops.items[0]);
  const CffOperation *char_strings = findOperation(top, 17);
  if (char_strings == nullptr || char_strings->operands.size() != 1) {
    return {};
  }
  return parseIndex(table, static_cast<std::size_t>(char_strings->operands[0])).items;
}

fx::Bytes encodedNumber(int value) {
  fx::Bytes out;
  fx::detail::putCffNumber(out, value);
  return out;
}

void testCffNumberEncoding() {
  struct Case {
    int value;
    fx::Bytes bytes;
  };
  const std::vector<Case> cases{{0, {139}},
                                {1, {140}},
                                {-1, {138}},
                                {107, {246}},
                                {-107, {32}},
                                {108, {247, 0}},
                                {-108, {251, 0}},
                                {653, {249, 33}},
                                {1131, {250, 255}},
                                {-1131, {254, 255}},
                                {1132, {28, 0x04, 0x6C}},
                                {-1132, {28, 0xFB, 0x94}},
                                {1280, {28, 0x05, 0x00}},
                                {32767, {28, 0x7F, 0xFF}},
                                {-32768, {28, 0x80, 0x00}}};
  bool all = true;
  for (const Case &item : cases) {
    all = all && encodedNumber(item.value) == item.bytes;
    // The reader of this test inverts the encoding.
    const fx::Bytes bytes = encodedNumber(item.value);
    std::size_t at = 0;
    long back = 0;
    all = all && readCffNumber(bytes, at, back) && back == item.value && at == bytes.size();
  }
  check(all, "CFF number encodings (1, 2 and 3 bytes, both signs, the boundaries) are exact");
}

void testCffBuilderStructure() {
  const fx::Bytes font = fx::buildCff();
  check(font.size() > 4 && font[0] == 'O' && font[1] == 'T' && font[2] == 'T' && font[3] == 'O',
        "the CFF font starts with OTTO");
  const auto tables = fx::parseDirectory(font);
  check(tables.size() == 9, "the CFF fixture has 9 tables");
  check(std::ranges::is_sorted(tables, {}, &fx::TableRecord::tag), "the directory is sorted");
  for (const char *tag : {"CFF ", "OS/2", "cmap", "head", "hhea", "hmtx", "maxp", "name", "post"}) {
    check(fx::findTable(tables, tag) != nullptr, "a CFF font table is present");
  }
  check(fx::findTable(tables, "glyf") == nullptr && fx::findTable(tables, "loca") == nullptr,
        "no TrueType outline tables");
  bool aligned = true;
  bool inside = true;
  for (const auto &table : tables) {
    aligned = aligned && table.offset % 4 == 0;
    inside = inside && static_cast<std::uint64_t>(table.offset) + table.length <= font.size();
  }
  check(aligned && inside, "tables are aligned and inside the file");
  check(fx::checksum(font) == fx::checksum_adjustment_magic,
        "the whole-file checksum rule gives 0xB1B0AFBA");
  check(fx::buildCff() == font, "the CFF builder is deterministic");
  const auto fewer = fx::parseDirectory(fx::buildCff({.omit_tables = {"name", "post"}}));
  check(fewer.size() == 7 && fx::findTable(fewer, "name") == nullptr, "omit_tables");
  check(fx::buildCff({.omit_charset = true}) != font &&
            fx::buildCff({.omit_private = true}) != font &&
            fx::buildCff({.omit_stems = true}) != font,
        "the CFF option variants differ");

  // maxp is version 0.5: 6 bytes.
  const auto *maxp = fx::findTable(tables, "maxp");
  check(maxp != nullptr && maxp->length == 6 && font.at(maxp->offset + 1) == 0 &&
            font.at(maxp->offset + 2) == 0x50 && font.at(maxp->offset + 5) == cff::glyph_count,
        "maxp version 0.5 and the glyph count");

  // The CFF table, from the header to the Private DICT.
  const auto *record = fx::findTable(tables, "CFF ");
  if (record == nullptr) {
    return;
  }
  const fx::Bytes table(font.begin() + record->offset,
                        font.begin() + record->offset + record->length);
  check(table.size() > 4 && table[0] == 1 && table[1] == 0 && table[2] == 4 && table[3] == 4,
        "CFF header: major 1, minor 0, hdrSize 4, offSize 4");
  const CffIndex names = parseIndex(table, 4);
  check(names.items.size() == 1 &&
            std::string(names.items[0].begin(), names.items[0].end()) == cff::postscript_name,
        "Name INDEX: the font name");
  const CffIndex tops = parseIndex(table, names.end);
  check(tops.items.size() == 1, "Top DICT INDEX: one font");
  const CffIndex strings = parseIndex(table, tops.end);
  check(strings.items.size() == 1 &&
            std::string(strings.items[0].begin(), strings.items[0].end()) == cff::notice,
        "String INDEX: the notice");
  const CffIndex subrs = parseIndex(table, strings.end);
  check(subrs.items.empty() && subrs.end == strings.end + 2, "Global Subr INDEX: empty (2 bytes)");
  if (tops.items.empty()) {
    return;
  }
  const std::vector<CffOperation> top = decodeCff(tops.items[0]);
  const CffOperation *notice = findOperation(top, 1);
  const CffOperation *bbox = findOperation(top, 5);
  const CffOperation *charset = findOperation(top, 15);
  const CffOperation *char_strings = findOperation(top, 17);
  const CffOperation *private_dict = findOperation(top, 18);
  check(notice != nullptr && notice->operands == std::vector<long>{391},
        "Top DICT: Notice is the first custom string (SID 391)");
  check(bbox != nullptr && bbox->operands == std::vector<long>{0, 0, 1280, 768},
        "Top DICT: FontBBox");
  if (charset == nullptr || char_strings == nullptr || private_dict == nullptr ||
      charset->operands.size() != 1 || char_strings->operands.size() != 1 ||
      private_dict->operands.size() != 2) {
    check(false, "Top DICT: charset, CharStrings and Private are present");
    return;
  }
  const auto charset_at = static_cast<std::size_t>(charset->operands[0]);
  const auto strings_at = static_cast<std::size_t>(char_strings->operands[0]);
  const auto private_at = static_cast<std::size_t>(private_dict->operands[1]);
  check(charset_at == subrs.end && table.at(charset_at) == 0 &&
            beAt(table, {charset_at + 1, 2}) == 1 && beAt(table, {charset_at + 3, 2}) == 34 &&
            strings_at == charset_at + 1 + std::size_t{2} * (std::size_t{cff::glyph_count} - 1U),
        "charset: format 0 after the INDEXes, one SID per glyph after .notdef (space 1, A 34)");
  const CffIndex glyphs = parseIndex(table, strings_at);
  check(glyphs.items.size() == cff::glyph_count && glyphs.end == private_at &&
            private_dict->operands[0] == static_cast<long>(table.size() - private_at),
        "CharStrings INDEX: one charstring per glyph; the Private DICT follows to the table end");
  bool ends = true;
  for (const fx::Bytes &glyph : glyphs.items) {
    ends = ends && !glyph.empty() && glyph.back() == 14;
  }
  check(ends, "every charstring ends with endchar");
  const std::vector<CffOperation> privates =
      decodeCff(fx::Bytes(table.begin() + static_cast<std::ptrdiff_t>(private_at), table.end()));
  check(privates ==
            std::vector<CffOperation>{{20, {cff::default_width_x}}, {21, {cff::nominal_width_x}}},
        "Private DICT: defaultWidthX 1024, nominalWidthX 1000");
  if (glyphs.items.size() != cff::glyph_count) {
    return;
  }

  // Exact charstring bytes of the glyphs that use the plain operators.
  const auto &cs = glyphs.items;
  // A: 128 hmoveto, 512 768 -512 hlineto, endchar.
  check(cs[cff::glyph_a] ==
            fx::Bytes({0xF7, 0x14, 0x16, 0xF8, 0x94, 0xF9, 0x94, 0xFC, 0x94, 0x06, 0x0E}),
        "A: hmoveto, hlineto (h v h), endchar");
  // The space: a width operand (512 - 1000 = -488) and endchar.
  check(cs[cff::glyph_space] == fx::Bytes({0xFC, 0x7C, 0x0E}), "space: width operand, endchar");
  // F: 408 128 vmoveto (width 1408 - 1000), 1280 256 -1280 hlineto with 16-bit numbers.
  check(cs[cff::glyph_f] == fx::Bytes({0xF8, 0x2C, 0xF7, 0x14, 0x04, 0x1C, 0x05, 0x00, 0xF7, 0x94,
                                       0x1C, 0xFB, 0x00, 0x06, 0x0E}),
        "F: vmoveto with the width, hlineto with 16-bit numbers");
  // E: hstem, vstem, hmoveto, hlineto of five alternating lines.
  const std::vector<CffOperation> e_ops = decodeCff(cs[cff::glyph_e]);
  check(e_ops == std::vector<CffOperation>{{1, {0, 256}},
                                           {3, {128, 256}},
                                           {22, {128}},
                                           {6, {512, 256, -256, 512, -256}},
                                           {14, {}}},
        "E: hstem 0 256, vstem 128 256, hmoveto, one hlineto, endchar");
  const std::vector<fx::Bytes> bare = charStringsOf(fx::buildCff({.omit_stems = true}));
  check(bare.size() == cff::glyph_count &&
            decodeCff(bare[cff::glyph_e]) ==
                std::vector<CffOperation>{{22, {128}}, {6, {512, 256, -256, 512, -256}}, {14, {}}},
        "omit_stems: the same E without hstem and vstem");
  // C: rmoveto, rlineto, one rrcurveto with two curves, rlineto, endchar.
  check(decodeCff(cs[cff::glyph_c]) ==
            std::vector<CffOperation>{{21, {128, 0}},
                                      {5, {384, 0}},
                                      {8, {141, 0, 115, 172, 0, 212, 0, 212, -115, 172, -141, 0}},
                                      {5, {-384, 0}},
                                      {14, {}}},
        "C: rmoveto, rlineto, rrcurveto (two curves), rlineto, endchar");
  // D: two contours, the second starts with an rmoveto from the last point of the first.
  check(decodeCff(cs[cff::glyph_d]) == std::vector<CffOperation>{{21, {128, 0}},
                                                                 {5, {768, 0, 0, 768, -768, 0}},
                                                                 {21, {64, -704}},
                                                                 {5, {0, 640, 640, 0, 0, -640}},
                                                                 {14, {}}},
        "D: two contours with relative rmovetos");
  // G: four cubics, the last one ends at the start point.
  const std::vector<CffOperation> g_ops = decodeCff(cs[cff::glyph_g]);
  long sum_x = 0;
  long sum_y = 0;
  if (g_ops.size() == 3 && g_ops[1].operands.size() == 24) {
    for (std::size_t i = 0; i < 24; i += 2) {
      sum_x += g_ops[1].operands[i];
      sum_y += g_ops[1].operands[i + 1];
    }
  }
  check(g_ops.size() == 3 && g_ops[0].op == 21 && g_ops[1].op == 8 &&
            g_ops[1].operands.size() == 24 && sum_x == 0 && sum_y == 0,
        "G: one rrcurveto of four curves that returns to the start point");
}

void testCffOpenValues() {
  const fx::Bytes font = fx::buildCff();
  auto opened = openBytes(font);
  if (!check(opened.has_value(), "the CFF fixture opens")) {
    return;
  }
  check(opened->valid() && opened->check().has_value(), "an open CFF rasterizer is valid");
  const asset::FontFace &face = opened->face();
  check(face.id == asset::FontId{7}, "CFF: the id is the option's");
  check(face.family == cff::family_name, "CFF: family (from the name table)");
  check(face.style == fx::style_name, "CFF: style");
  check(face.units.units_per_em == fx::units_per_em,
        "CFF: units per em is head.unitsPerEm (the CFF has no FontMatrix)");
  check(face.metrics.ascender == fx::ascender && face.metrics.descender == fx::descender &&
            face.metrics.line_gap == fx::line_gap,
        "CFF: ascender, descender and line gap from hhea");
  check(face.metrics.cap_height == std::optional<std::int32_t>{fx::cap_height} &&
            face.metrics.x_height == std::optional<std::int32_t>{fx::x_height},
        "CFF: cap height and x height from OS/2");
  check(face.metrics.underline_position == std::optional<std::int32_t>{-125} &&
            face.metrics.underline_thickness ==
                std::optional<std::int32_t>{fx::underline_thickness},
        "CFF: underline from post (position minus half the thickness, as for TrueType)");
  check(face.glyph_count == cff::glyph_count, "CFF: glyph count");
  check(face.flags.scalable && !face.flags.color && !face.flags.variable && !face.flags.vertical,
        "CFF: flags");
  const std::vector<asset::CodepointRange> expected = {{fx::codepoint_space, fx::codepoint_space},
                                                       {fx::codepoint_a, cff::codepoint_g}};
  check(face.coverage.ranges == expected, "CFF: coverage is the space and A..G");
  check(face.coverage.covers(U'G') && !face.coverage.covers(U'H'), "CFF: covers");
  check(face.unsupported.empty(), "CFF: nothing unsupported");
  check(hasCustom(face, "freetype.format", "CFF"), "CFF: freetype.format is CFF");
  check(hasCustom(face, "freetype.container", "otf"), "CFF: freetype.container is otf");
  check(hasCustom(face, "freetype.face_index", "0"), "CFF: face index");
  check(hasCustom(face, "freetype.num_faces", "1"), "CFF: num faces");
  check(hasCustom(face, "freetype.postscript_name", cff::postscript_name),
        "CFF: the PostScript name (from the name table)");
  check(asset::validate(face, asset::defaultFontLimits()).has_value(), "CFF: the face validates");

  const auto info = ft::inspectFontContainer(fx::view(font));
  check(info.has_value() && info->container == asset::FontContainer::otf && info->face_count == 1,
        "inspectFontContainer: OTTO is otf, one face");
  // Deterministic, and the input is copied.
  auto again = openBytes(font);
  check(again.has_value() && sameFace(again->face(), face),
        "CFF: the same bytes give the same face");
  fx::Bytes scratch = font;
  auto copy = openBytes(scratch);
  std::ranges::fill(scratch, std::uint8_t{0});
  check(copy.has_value() && sameFace(copy->face(), face), "CFF: the input is copied at open");
  auto integer_ppem = openBytes(fx::buildCff({.head_flags = fx::head_flags_integer_ppem}));
  check(integer_ppem.has_value() && sameFace(integer_ppem->face(), face),
        "CFF: head.flags bit 3 does not change the description");

  // The container rules for OTTO.
  check(openBytes(font, optionsFor(), 0, asset::FontContainer::otf).has_value(),
        "declared otf for an otf");
  for (const asset::FontContainer declared :
       {asset::FontContainer::ttf, asset::FontContainer::ttc, asset::FontContainer::woff,
        asset::FontContainer::woff2, asset::FontContainer::custom}) {
    failedWith(openBytes(font, optionsFor(), 0, declared), ft::FreetypeError::container_mismatch,
               "a container declared other than otf for OTTO bytes");
  }
  // Wrong magic for the tables: FreeType refuses a named error, never a face.
  const auto refused = [&](const fx::Bytes &bytes, const char *message) {
    const auto result = openBytes(bytes);
    check(!result.has_value() && result.error().code().category() == ft::freetype_error_category(),
          message);
  };
  fx::Bytes glyf_as_otto = fx::build();
  glyf_as_otto[0] = 'O';
  glyf_as_otto[1] = 'T';
  glyf_as_otto[2] = 'T';
  glyf_as_otto[3] = 'O';
  refused(glyf_as_otto, "OTTO magic with glyf tables and no CFF table is refused");
  fx::Bytes cff_as_truetype = font;
  cff_as_truetype[0] = 0;
  cff_as_truetype[1] = 1;
  cff_as_truetype[2] = 0;
  cff_as_truetype[3] = 0;
  refused(cff_as_truetype, "a CFF table under the TrueType signature is refused");
  failedWith(openBytes(cff_as_truetype, optionsFor(), 0, asset::FontContainer::otf),
             ft::FreetypeError::container_mismatch, "declared otf for the TrueType signature");

  // Optional pieces (what FreeType's CFF driver does without them, measured).
  auto no_name = openBytes(fx::buildCff({.omit_tables = {"name"}}));
  check(no_name.has_value() && no_name->face().family.empty() && no_name->face().style.empty() &&
            customText(no_name->face(), "freetype.postscript_name") == nullptr,
        "CFF without name: empty names, no PostScript name (the Name INDEX is not used)");
  auto no_os2 = openBytes(fx::buildCff({.omit_tables = {"OS/2"}}));
  check(no_os2.has_value() && !no_os2->face().metrics.cap_height &&
            !no_os2->face().metrics.x_height,
        "CFF without OS/2: no cap or x height");
  auto no_post = openBytes(fx::buildCff({.omit_tables = {"post"}}));
  check(no_post.has_value() && !no_post->face().metrics.underline_position &&
            !no_post->face().metrics.underline_thickness,
        "CFF without post: no underline");
  // Without cmap FreeType builds a Unicode character map from the glyph names of the charset (the
  // TrueType font has no such fallback: no cmap, no coverage, `cmap.no_unicode`). The names give
  // the space, A..G, and FreeType also maps U+00A0 to the glyph named `space`.
  auto no_cmap = openBytes(fx::buildCff({.omit_tables = {"cmap"}}));
  const std::vector<asset::CodepointRange> from_names = {{fx::codepoint_space, fx::codepoint_space},
                                                         {fx::codepoint_a, cff::codepoint_g},
                                                         {0xA0, 0xA0}};
  check(no_cmap.has_value() && no_cmap->face().coverage.ranges == from_names &&
            no_cmap->face().unsupported.empty(),
        "CFF without cmap: the coverage comes from the charset's glyph names (and U+00A0)");
  auto no_cmap_no_charset =
      openBytes(fx::buildCff({.omit_tables = {"cmap"}, .omit_charset = true}));
  check(no_cmap_no_charset.has_value() && !no_cmap_no_charset->face().coverage.covers(U'A'),
        "CFF without cmap and charset: the ISOAdobe names do not give A to glyph 2");
  auto no_maxp = openBytes(fx::buildCff({.omit_tables = {"maxp"}}));
  check(no_maxp.has_value() && no_maxp->face().glyph_count == cff::glyph_count,
        "CFF without maxp: the glyph count is the CharStrings INDEX count");
  auto no_charset = openBytes(fx::buildCff({.omit_charset = true}));
  check(no_charset.has_value() && sameFace(no_charset->face(), face),
        "CFF without a charset operator opens (ISOAdobe); cmap still gives the same face");
  auto no_private = openBytes(fx::buildCff({.omit_private = true}));
  check(no_private.has_value() && sameFace(no_private->face(), face),
        "CFF without a Private DICT opens with the same face");
  auto no_stems = openBytes(fx::buildCff({.omit_stems = true}));
  check(no_stems.has_value() && sameFace(no_stems->face(), face),
        "CFF without stem hints opens with the same face");
  // head is not required to open an OTTO font: FreeType's CFF driver falls back to the CFF's own
  // values (units_per_em 1000 from the missing FontMatrix, names from the CFF). The adapter gives
  // whatever FreeType reports, valid or a named error; the values are FreeType's, not a contract.
  auto no_head = openBytes(fx::buildCff({.omit_tables = {"head"}}));
  check(no_head.has_value()
            ? asset::validate(no_head->face(), asset::defaultFontLimits()).has_value()
            : no_head.error().code().category() == ft::freetype_error_category(),
        "CFF without head: a valid face or a named error");
  for (const char *tag : {"hhea", "hmtx", "CFF "}) {
    failedWith(openBytes(fx::buildCff({.omit_tables = {tag}})), ft::FreetypeError::malformed_font,
               "a mandatory table of an OTTO font is missing");
  }
}

void testCffMetrics() {
  ft::FontRasterizer rasterizer = openFixture(fx::buildCff());
  const std::array<ExpectedMetrics, cff::glyph_count> expected{{
      {cff::glyph_notdef, fx::advance_notdef, 128, -768, 768, 768},
      {cff::glyph_space, fx::advance_space, 0, 0, 0, 0},
      {cff::glyph_a, fx::advance_letter, 128, -768, 512, 768},
      {cff::glyph_b, fx::advance_letter, 128, -768, 640, 768},
      {cff::glyph_c, fx::advance_letter, 128, -768, 640, 768},
      {cff::glyph_d, fx::advance_letter, 128, -768, 768, 768},
      {cff::glyph_e, fx::advance_letter, 128, -768, 512, 768},
      {cff::glyph_f, cff::advance_f, 0, -384, 1280, 256},
      {cff::glyph_g, fx::advance_letter, 256, -768, 512, 768},
  }};
  for (const ExpectedMetrics &want : expected) {
    const auto result = rasterizer.metrics(asset::GlyphId{want.glyph});
    if (!check(result.has_value(), "CFF metrics of a fixture glyph")) {
      continue;
    }
    const asset::GlyphMetrics &got = *result;
    check(got.glyph.value == want.glyph, "CFF metrics: the glyph");
    check(got.advance_x == want.advance_x, "CFF metrics: advance_x (from hmtx)");
    check(got.advance_y == 0, "CFF metrics: advance_y is 0");
    check(got.bearing_x == want.bearing_x, "CFF metrics: bearing_x (font units)");
    check(got.bearing_y == want.bearing_y, "CFF metrics: bearing_y (font units, y down)");
    check(got.width == want.width, "CFF metrics: width");
    check(got.height == want.height, "CFF metrics: height");
    check(got.has_outline && !got.is_color && got.custom.empty(), "CFF metrics: flags and custom");
    check(asset::validate(got, rasterizer.face()).has_value(),
          "CFF metrics validate against the face");
  }
  // The charstring width operand and the hmtx advance agree (F: 1408 - nominal 1000 = 408), so
  // they cannot be told apart through a face with hmtx; without the Private DICT (no nominal
  // width) the advance still comes from hmtx.
  ft::FontRasterizer no_private = openFixture(fx::buildCff({.omit_private = true}));
  const auto f = no_private.metrics(asset::GlyphId{cff::glyph_f});
  check(f.has_value() && f->advance_x == cff::advance_f && f->width == 1280,
        "CFF without Private: F's advance is still hmtx's");
  failedWithCode(rasterizer.metrics(asset::GlyphId{cff::glyph_count}),
                 asset::make_error_code(asset::FontError::glyph_out_of_range),
                 "CFF: a glyph at the glyph count");
  // The same glyph, the same numbers as the TrueType fixture's rectangle.
  ft::FontRasterizer truetype = openFixture(fx::build());
  const auto tt_a = truetype.metrics(asset::GlyphId{fx::glyph_a});
  const auto cff_a = rasterizer.metrics(asset::GlyphId{cff::glyph_a});
  check(tt_a.has_value() && cff_a.has_value() && tt_a->advance_x == cff_a->advance_x &&
            tt_a->bearing_x == cff_a->bearing_x && tt_a->bearing_y == cff_a->bearing_y &&
            tt_a->width == cff_a->width && tt_a->height == cff_a->height,
        "the rectangle A has the same metrics in the TrueType and the CFF font");
}

void testCffGlyphIndex() {
  ft::FontRasterizer rasterizer = openFixture(fx::buildCff());
  struct Mapping {
    char32_t codepoint;
    std::uint16_t glyph;
  };
  for (const Mapping &mapping :
       {Mapping{U' ', cff::glyph_space}, Mapping{U'A', cff::glyph_a}, Mapping{U'B', cff::glyph_b},
        Mapping{U'C', cff::glyph_c}, Mapping{U'D', cff::glyph_d}, Mapping{U'E', cff::glyph_e},
        Mapping{U'F', cff::glyph_f}, Mapping{U'G', cff::glyph_g}}) {
    const auto index = rasterizer.glyphIndex(mapping.codepoint);
    check(index.has_value() && index->value == mapping.glyph, "CFF: a mapped code point");
  }
  for (const char32_t codepoint : {U'H', U'a', U'\0', char32_t{0x110000}}) {
    const auto index = rasterizer.glyphIndex(codepoint);
    check(index.has_value() && index->value == 0, "CFF: an unmapped code point is glyph 0");
  }
}

// ---- CFF: rasterization ------------------------------------------------------------------------

struct Pt {
  double x;
  double y;
};

// The contour of the builder's geometry (font units, y up) as a polyline: lines as they are, every
// cubic sampled at 4096 steps. The closing line is implicit.
std::vector<Pt> sampledPolygon(std::span<const fx::Point> points) {
  std::vector<Pt> out{{static_cast<double>(points[0].x), static_cast<double>(points[0].y)}};
  constexpr int steps = 4096;
  std::size_t i = 1;
  while (i < points.size()) {
    if (points[i].on_curve) {
      out.push_back({static_cast<double>(points[i].x), static_cast<double>(points[i].y)});
      ++i;
      continue;
    }
    const Pt p0 = out.back();
    const Pt p1{static_cast<double>(points[i].x), static_cast<double>(points[i].y)};
    const Pt p2{static_cast<double>(points[i + 1].x), static_cast<double>(points[i + 1].y)};
    const Pt p3{static_cast<double>(points[i + 2].x), static_cast<double>(points[i + 2].y)};
    for (int k = 1; k <= steps; ++k) {
      const double t = static_cast<double>(k) / steps;
      const double m = 1.0 - t;
      const double w0 = m * m * m;
      const double w1 = 3.0 * m * m * t;
      const double w2 = 3.0 * m * t * t;
      const double w3 = t * t * t;
      out.push_back({w0 * p0.x + w1 * p1.x + w2 * p2.x + w3 * p3.x,
                     w0 * p0.y + w1 * p1.y + w2 * p2.y + w3 * p3.y});
    }
    i += 3;
  }
  return out;
}

// The area of the contour in square font units.
double areaUnits(std::span<const fx::Point> points) {
  const std::vector<Pt> polygon = sampledPolygon(points);
  double twice = 0.0;
  for (std::size_t i = 0; i < polygon.size(); ++i) {
    const Pt &a = polygon[i];
    const Pt &b = polygon[(i + 1) % polygon.size()];
    twice += a.x * b.y - b.x * a.y;
  }
  return std::abs(twice) / 2.0;
}

// (coverage sum - area at `em`) / area at `em`, the area in 256 levels per pixel. FreeType caps a
// full pixel at 255 and floors partial ones, so this is a little below 0.
struct AreaAtSize {
  double area_units;
  float em;
};

double coverageDeviation(const asset::GlyphBitmap &bitmap, const AreaAtSize &shape) {
  const double scale = static_cast<double>(shape.em) / fx::units_per_em;
  const double expected = shape.area_units * scale * scale * 256.0;
  return (static_cast<double>(coverageSum(bitmap)) - expected) / expected;
}

// The largest difference of a bitmap to its mirror image about the horizontal / vertical axis.
int mirrorDifference(const asset::GlyphBitmap &bitmap, bool top_bottom) {
  int worst = 0;
  for (std::uint32_t y = 0; y < heightOf(bitmap); ++y) {
    for (std::uint32_t x = 0; x < widthOf(bitmap); ++x) {
      const std::uint32_t mx = top_bottom ? x : widthOf(bitmap) - 1 - x;
      const std::uint32_t my = top_bottom ? heightOf(bitmap) - 1 - y : y;
      worst = std::max(worst, absDiff(pixelAt(bitmap, x, y), pixelAt(bitmap, mx, my)));
    }
  }
  return worst;
}

// The coverage of a CFF glyph is a little below the exact area (FreeType caps a full pixel at 255,
// floors the partial ones and flattens a cubic with chords inside the curve). The bound is the
// measured worst case (8 and 16 px/em, FreeType 2.14.3: triangle 0.49%, C 1.30%, oval G 2.98%, the
// logged "coverage deviation" lines) plus a margin, per shape.
double coverageDeviationBound(std::uint16_t glyph) {
  if (glyph == cff::glyph_b) {
    return 0.008;
  }
  return glyph == cff::glyph_c ? 0.02 : 0.04;
}

void testCffRasterizeGolden() {
  ft::FontRasterizer rasterizer = openFixture(fx::buildCff());
  const asset::FontId id = rasterizer.face().id;

  // A: x 128..640, y 0..768 at 16 px/em (64 units per pixel) is exactly 8 x 12 pixels.
  const auto a_result = rasterizeGlyph(rasterizer, cff::glyph_a, em16);
  const asset::GlyphBitmap *a = bitmapOf(a_result, "CFF A rasterizes");
  if (a != nullptr) {
    check(widthOf(*a) == 8 && heightOf(*a) == 12, "CFF A is 8 x 12");
    check(a->bearing_x_px == 2 && a->bearing_y_px == -12, "CFF A: bearings (y down)");
    check(boxIs(*a, {0, 0, 8, 12}, 255), "CFF A is exactly 255 everywhere");
    check(a->key == asset::GlyphKey{id, asset::GlyphId{cff::glyph_a}}, "CFF A: the key");
    check(a->kind == asset::GlyphRasterKind::coverage &&
              a->image.format == asset::PixelFormat::r8 &&
              a->image.alpha == asset::AlphaMode::none && !a->df.has_value(),
          "CFF A: kind and pixel format");
    check(asset::validate(*a).has_value(), "CFF A validates");
  }
  // E: the L shape. The stem x 128..384 (columns 0..3) is full over y 0..768; the bar x 128..640,
  // y 0..256 (the bottom 4 rows) spans all 8 columns.
  const auto e_result = rasterizeGlyph(rasterizer, cff::glyph_e, em16);
  const asset::GlyphBitmap *e = bitmapOf(e_result, "CFF E rasterizes");
  if (e != nullptr && check(widthOf(*e) == 8 && heightOf(*e) == 12, "CFF E is 8 x 12")) {
    check(e->bearing_x_px == 2 && e->bearing_y_px == -12, "CFF E: bearings");
    check(boxIs(*e, {0, 0, 4, 8}, 255) && boxIs(*e, {4, 0, 8, 8}, 0) &&
              boxIs(*e, {0, 8, 8, 12}, 255),
          "CFF E: the L is exact (the hstem / vstem hints do not move anything)");
  }
  // F: x 0..1280, y 128..384 is 20 x 4 pixels at (0, -6).
  const auto f_result = rasterizeGlyph(rasterizer, cff::glyph_f, em16);
  const asset::GlyphBitmap *f = bitmapOf(f_result, "CFF F rasterizes");
  if (f != nullptr && check(widthOf(*f) == 20 && heightOf(*f) == 4, "CFF F is 20 x 4")) {
    check(f->bearing_x_px == 0 && f->bearing_y_px == -6 && boxIs(*f, {0, 0, 20, 4}, 255),
          "CFF F: the bar is exact, at (0, -6)");
  }
  // D: the outer box x 128..896 and the hole x 192..832 (clockwise in a counter-clockwise outer):
  // a ring one pixel wide, the hole empty.
  const auto d_result = rasterizeGlyph(rasterizer, cff::glyph_d, em16);
  const asset::GlyphBitmap *d = bitmapOf(d_result, "CFF D rasterizes");
  if (d != nullptr && check(widthOf(*d) == 12 && heightOf(*d) == 12, "CFF D is 12 x 12")) {
    check(d->bearing_x_px == 2 && d->bearing_y_px == -12, "CFF D: bearings");
    check(boxIs(*d, {0, 0, 12, 1}, 255) && boxIs(*d, {0, 11, 12, 12}, 255) &&
              boxIs(*d, {0, 1, 1, 11}, 255) && boxIs(*d, {11, 1, 12, 11}, 255),
          "CFF D: the ring is 255");
    check(boxIs(*d, {1, 1, 11, 11}, 0), "CFF D: the hole is 0 (the clockwise hole is not filled)");
    check(coverageSum(*d) == std::uint64_t{44} * 255U, "CFF D: 44 ring pixels");
  }
  // .notdef: the box without a counter.
  const auto notdef_result = rasterizeGlyph(rasterizer, cff::glyph_notdef, em16);
  const asset::GlyphBitmap *notdef = bitmapOf(notdef_result, "CFF .notdef rasterizes");
  if (notdef != nullptr) {
    check(widthOf(*notdef) == 12 && heightOf(*notdef) == 12 && notdef->bearing_x_px == 2 &&
              notdef->bearing_y_px == -12 && boxIs(*notdef, {0, 0, 12, 12}, 255),
          "CFF .notdef: a full 12 x 12 box");
  }
  // B: the triangle (128,0) (768,0) (128,768): 2..12 px by 0..12 px, area 60 px^2, the right angle
  // at the bottom left.
  const auto b_result = rasterizeGlyph(rasterizer, cff::glyph_b, em16);
  const asset::GlyphBitmap *b = bitmapOf(b_result, "CFF B rasterizes");
  if (b != nullptr && check(widthOf(*b) == 10 && heightOf(*b) == 12, "CFF B is 10 x 12")) {
    check(b->bearing_x_px == 2 && b->bearing_y_px == -12, "CFF B: bearings");
    check(absDiff(static_cast<int>(coverageSum(*b)), 60 * 256) <= 100,
          "CFF B: the total coverage is the area of the triangle (60 px^2) within 100 levels");
    check(pixelAt(*b, 0, 11) == 255 && pixelAt(*b, 9, 0) == 0, "CFF B: the corner pixels");
    bool monotonic = true;
    for (std::uint32_t y = 0; y + 1 < heightOf(*b); ++y) {
      int upper = 0;
      int lower = 0;
      for (std::uint32_t x = 0; x < widthOf(*b); ++x) {
        upper += pixelAt(*b, x, y);
        lower += pixelAt(*b, x, y + 1);
      }
      monotonic = monotonic && upper <= lower;
    }
    check(monotonic, "CFF B: the row sums grow downwards");
  }
  // C: lines and two cubics, x 128..768. The straight part x 128..512 (columns 0..5) is full, the
  // round corners at the right are empty, the shape is symmetric about y = 384 (the bitmap rows).
  const auto c_result = rasterizeGlyph(rasterizer, cff::glyph_c, em16);
  const asset::GlyphBitmap *c = bitmapOf(c_result, "CFF C rasterizes");
  if (c != nullptr && check(widthOf(*c) == 10 && heightOf(*c) == 12, "CFF C is 10 x 12")) {
    check(c->bearing_x_px == 2 && c->bearing_y_px == -12, "CFF C: bearings");
    check(boxIs(*c, {0, 0, 6, 12}, 255), "CFF C: the straight part is full");
    check(pixelAt(*c, 9, 0) == 0 && pixelAt(*c, 9, 11) == 0, "CFF C: the round corners are empty");
    check(mirrorDifference(*c, true) <= 2, "CFF C: top-bottom symmetry within 2 levels");
  }
  // G: the oval x 256..768 (columns 0..7 at 4..12 px), symmetric about both axes.
  const auto g_result = rasterizeGlyph(rasterizer, cff::glyph_g, em16);
  const asset::GlyphBitmap *g = bitmapOf(g_result, "CFF G rasterizes");
  if (g != nullptr && check(widthOf(*g) == 8 && heightOf(*g) == 12, "CFF G is 8 x 12")) {
    check(g->bearing_x_px == 4 && g->bearing_y_px == -12, "CFF G: bearings");
    check(mirrorDifference(*g, true) <= 2 && mirrorDifference(*g, false) <= 2,
          "CFF G: symmetric about both axes within 2 levels");
    check(pixelAt(*g, 0, 0) == 0 && pixelAt(*g, 7, 0) == 0 && pixelAt(*g, 0, 11) == 0 &&
              pixelAt(*g, 7, 11) == 0,
          "CFF G: the four corners are empty");
    check(pixelAt(*g, 3, 5) == 255 && pixelAt(*g, 4, 6) == 255, "CFF G: the centre is full");
  }
  // The coverage is the area of the builder's geometry (cubics sampled finely), scaled by the
  // square of the size, a little below it (FreeType floors the partial pixels and flattens).
  const double area_b = areaUnits(cff::b_contour);
  const double area_c = areaUnits(cff::c_contour);
  const double area_g = areaUnits(cff::g_contour);
  bool within = true;
  for (const float em : {8.0F, 16.0F, 32.0F, 64.0F}) {
    for (const std::uint16_t glyph : {cff::glyph_b, cff::glyph_c, cff::glyph_g}) {
      const auto result = rasterizeGlyph(rasterizer, glyph, em);
      const asset::GlyphBitmap *bitmap = bitmapOf(result, "a scaled CFF glyph");
      if (bitmap == nullptr) {
        continue;
      }
      const double area =
          glyph == cff::glyph_b ? area_b : (glyph == cff::glyph_c ? area_c : area_g);
      const double deviation = coverageDeviation(*bitmap, {area, em});
      std::printf("%s: CFF glyph=%u em=%.0f coverage deviation %+.4f\n", test_name,
                  static_cast<unsigned>(glyph), static_cast<double>(em), deviation);
      within = within && deviation <= 0.0 && deviation >= -coverageDeviationBound(glyph);
    }
  }
  check(within, "the coverage of B, C and G is the area of the geometry within the bound");

  // The space has no ink.
  const auto space = rasterizeGlyph(rasterizer, cff::glyph_space, em16);
  check(space.has_value() && !space->has_value(), "the CFF space has no bitmap");
  const auto a32_result = rasterizeGlyph(rasterizer, cff::glyph_a, 32.0F);
  const asset::GlyphBitmap *a32 = bitmapOf(a32_result, "CFF A at 32");
  check(a32 != nullptr && widthOf(*a32) == 16 && heightOf(*a32) == 24 && a32->bearing_x_px == 4 &&
            a32->bearing_y_px == -24 && boxIs(*a32, {0, 0, 16, 24}, 255),
        "CFF A at 32 px/em is the exact 16 x 24 rectangle");

  // The TrueType rectangle and the CFF rectangle, drawn in opposite directions, are the same
  // pixels where the geometry is pixel aligned (and so are the TrueType .notdef and the CFF D, a
  // box with a hole). Elsewhere FreeType's integer arithmetic depends on the order of the edges and
  // the bitmaps may differ by a level: reported and bounded, not exact.
  ft::FontRasterizer truetype = openFixture(fx::build());
  const auto difference = [&](std::uint16_t tt_glyph, std::uint16_t cff_glyph, float em) {
    const auto one = rasterizeGlyph(truetype, tt_glyph, em);
    const auto two = rasterizeGlyph(rasterizer, cff_glyph, em);
    if (!one.has_value() || !two.has_value() || !one->has_value() || !two->has_value() ||
        (*one)->bearing_x_px != (*two)->bearing_x_px ||
        (*one)->bearing_y_px != (*two)->bearing_y_px ||
        (*one)->image.extent != (*two)->image.extent) {
      return -1;
    }
    int worst = 0;
    for (std::size_t i = 0; i < (*one)->image.data.size(); ++i) {
      worst = std::max(worst, absDiff(std::to_integer<int>((*one)->image.data[i]),
                                      std::to_integer<int>((*two)->image.data[i])));
    }
    return worst;
  };
  for (const float em : {16.0F, 32.0F}) {
    check(difference(fx::glyph_a, cff::glyph_a, em) == 0,
          "the aligned rectangle A: TrueType and CFF, same pixels");
    check(difference(fx::glyph_notdef, cff::glyph_d, em) == 0,
          "the aligned box with a hole: TrueType .notdef and CFF D, same pixels");
  }
  for (const float em : {16.0F, 32.0F, 23.7F}) {
    const int triangle = difference(fx::glyph_c, cff::glyph_b, em);
    const int rectangle = difference(fx::glyph_a, cff::glyph_a, em);
    std::printf("%s: TrueType vs CFF at %.1f px/em: rectangle max difference %d, triangle %d\n",
                test_name, static_cast<double>(em), rectangle, triangle);
    check(triangle >= 0 && triangle <= 2 && rectangle >= 0 && rectangle <= 2,
          "the same shape, the other direction: same box, bitmaps within 2 levels");
  }
}

void testCffRasterizeDeterminism() {
  const fx::Bytes font = fx::buildCff();
  ft::FontRasterizer first = openFixture(font);
  ft::FontRasterizer second = openFixture(font);
  bool same = true;
  bool again = true;
  for (std::uint16_t glyph = 0; glyph < cff::glyph_count; ++glyph) {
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
  check(same, "CFF: two rasterizers give identical bitmaps");
  check(again, "CFF: two calls give identical bitmaps");
}

void testCffHinting() {
  ft::FontRasterizer rasterizer = openFixture(fx::buildCff());
  bool valid = true;
  std::size_t equal = 0;
  std::size_t total = 0;
  for (std::uint16_t glyph = 0; glyph < cff::glyph_count; ++glyph) {
    for (const float em : {9.0F, 16.0F, 16.4F, 23.7F}) {
      const auto none = rasterizeGlyph(rasterizer, glyph, em, ft::HintingMode::none);
      const auto native = rasterizeGlyph(rasterizer, glyph, em, ft::HintingMode::font_native);
      if (!none.has_value() || !native.has_value() || none->has_value() != native->has_value()) {
        valid = false;
        continue;
      }
      if (none->has_value()) {
        valid = valid && asset::validate(**native).has_value();
        ++total;
        equal += (*none)->image.data == (*native)->image.data ? 1U : 0U;
      }
    }
  }
  check(valid, "CFF font_native: every glyph is a valid bitmap or none, like `none`");
  // FreeType's Adobe CFF engine hints with the stems; this fixture has stems only in E and the
  // outlines are aligned, so the two modes mostly agree. How many do is reported, not asserted:
  // it depends on the engine, and the fixture cannot show what hinting does to real fonts.
  std::printf("%s: CFF font_native equals none for %zu of %zu bitmaps\n", test_name, equal, total);
}

// ---- CFF: outlines
// -------------------------------------------------------------------------------

Point downOf(const fx::Point &point) { return Point{point.x, -point.y}; }

// A cubic from three consecutive points of the builder's geometry (two controls and the end).
asset::OutlineSegment cubicAt(std::span<const fx::Point> points, std::size_t first) {
  return asset::OutlineSegment{Kind::cubic, downOf(points[first]), downOf(points[first + 1]),
                               downOf(points[first + 2])};
}

// A contour of lines only: the start, then a line to every further point.
ExpectedContour polygonContour(std::span<const fx::Point> points) {
  ExpectedContour out{downOf(points[0]), {}};
  for (std::size_t i = 1; i < points.size(); ++i) {
    out.segments.push_back(lineSegment(downOf(points[i])));
  }
  return out;
}

// The same contour traversed backwards from the same start (lines only).
asset::OutlineContour reversedLines(const asset::OutlineContour &contour) {
  std::vector<Point> points{contour.start};
  for (const asset::OutlineSegment &segment : contour.segments) {
    points.push_back(segment.end);
  }
  asset::OutlineContour out;
  out.start = contour.start;
  out.closed = contour.closed;
  for (std::size_t i = points.size() - 1; i >= 1; --i) {
    out.segments.push_back(lineSegment(points[i]));
  }
  return out;
}

void testCffOutlineGolden() {
  ft::FontRasterizer rasterizer = openFixture(fx::buildCff());

  // A: the rectangle as four points: a start and three lines; the closing line is implicit. The
  // CFF outer contour is counter-clockwise in the font's y-up plane: after the y flip S < 0.
  {
    const auto result = outlineOf(rasterizer, cff::glyph_a);
    const asset::GlyphOutline *a = outlineValue(result, "CFF A has an outline");
    if (a != nullptr) {
      check(outlineIs(*a, cff::glyph_a, {polygonContour(cff::a_contour)}),
            "CFF A: the rectangle, y flipped, no stored closing line");
      check(a->contours.size() == 1 && signedArea(a->contours.front()) == std::int64_t{-786'432},
            "CFF A: an outer CFF contour has S < 0 in the contract's y down coordinates");
      check(asset::validate(*a, asset::defaultOutlineLimits(), rasterizer.face()).has_value(),
            "CFF A validates");
    }
  }
  {
    const auto result = outlineOf(rasterizer, cff::glyph_b);
    const asset::GlyphOutline *b = outlineValue(result, "CFF B has an outline");
    if (b != nullptr) {
      check(outlineIs(*b, cff::glyph_b, {polygonContour(cff::b_contour)}),
            "CFF B: the triangle is a start and two lines");
      check(b->contours.size() == 1 && signedArea(b->contours.front()) == std::int64_t{-491'520},
            "CFF B: S < 0");
    }
  }
  // C: line, cubic, cubic, line: the exact control points, y flipped; the closing line to the
  // start is implicit.
  {
    const auto result = outlineOf(rasterizer, cff::glyph_c);
    const asset::GlyphOutline *c = outlineValue(result, "CFF C has an outline");
    if (c != nullptr) {
      const std::span<const fx::Point> points = cff::c_contour;
      check(outlineIs(*c, cff::glyph_c,
                      {{downOf(points[0]),
                        {lineSegment(downOf(points[1])), cubicAt(points, 2), cubicAt(points, 5),
                         lineSegment(downOf(points[8]))}}}),
            "CFF C: cubic segments with the exact control points (y flipped), lines around them");
      // The literal numbers, so that a wrong conversion of the builder's table is also caught.
      check(c->contours.size() == 1 && c->contours[0].start == Point{128, 0} &&
                c->contours[0].segments.size() == 4 &&
                c->contours[0].segments[1] == asset::OutlineSegment{Kind::cubic, Point{653, 0},
                                                                    Point{768, -172},
                                                                    Point{768, -384}} &&
                c->contours[0].segments[2] == asset::OutlineSegment{Kind::cubic, Point{768, -596},
                                                                    Point{653, -768},
                                                                    Point{512, -768}},
            "CFF C: the cubics are (653,0) (768,-172) (768,-384) and (768,-596) (653,-768) "
            "(512,-768)");
      check(c->contours.size() == 1 && signedArea(c->contours.front()) < 0,
            "CFF C: S < 0 (the control polygon of a counter-clockwise outer contour)");
      check(asset::validate(*c, asset::defaultOutlineLimits(), rasterizer.face()).has_value(),
            "CFF C validates");
    }
  }
  // D: the outer contour and the hole in the font's order; outer S < 0, hole S > 0.
  {
    const auto result = outlineOf(rasterizer, cff::glyph_d);
    const asset::GlyphOutline *d = outlineValue(result, "CFF D has an outline");
    if (d != nullptr) {
      check(
          outlineIs(*d, cff::glyph_d, {polygonContour(cff::d_outer), polygonContour(cff::d_hole)}),
          "CFF D: the outer contour and the hole, in order");
      check(d->contours.size() == 2 && signedArea(d->contours[0]) == std::int64_t{-1'179'648} &&
                signedArea(d->contours[1]) == std::int64_t{819'200},
            "CFF D: outer S < 0, hole S > 0 (the opposite signs of TrueType)");
    }
  }
  {
    const auto result = outlineOf(rasterizer, cff::glyph_e);
    const asset::GlyphOutline *e = outlineValue(result, "CFF E has an outline");
    if (e != nullptr) {
      check(outlineIs(*e, cff::glyph_e, {polygonContour(cff::e_contour)}),
            "CFF E: the L, five lines (alternating hlineto / vlineto)");
      check(e->contours.size() == 1 && signedArea(e->contours.front()) == std::int64_t{-524'288},
            "CFF E: S < 0");
    }
  }
  {
    const auto result = outlineOf(rasterizer, cff::glyph_f);
    const asset::GlyphOutline *f = outlineValue(result, "CFF F has an outline");
    if (f != nullptr) {
      check(outlineIs(*f, cff::glyph_f, {polygonContour(cff::f_contour)}),
            "CFF F: the bar (vmoveto, width operand, 16-bit numbers)");
      check(f->contours.size() == 1 && signedArea(f->contours.front()) == std::int64_t{-655'360},
            "CFF F: S < 0");
    }
  }
  // G: four cubics, the last one ends at the start: no closing line exists to drop and none is
  // left over.
  {
    const auto result = outlineOf(rasterizer, cff::glyph_g);
    const asset::GlyphOutline *g = outlineValue(result, "CFF G has an outline");
    if (g != nullptr) {
      const std::span<const fx::Point> points = cff::g_contour;
      check(outlineIs(*g, cff::glyph_g,
                      {{downOf(points[0]),
                        {cubicAt(points, 1), cubicAt(points, 4), cubicAt(points, 7),
                         cubicAt(points, 10)}}}),
            "CFF G: four cubic segments, the last one ends at the start point");
      check(g->contours.size() == 1 && g->contours[0].segments.size() == 4 &&
                g->contours[0].segments.back().kind == Kind::cubic &&
                g->contours[0].segments.back().end == g->contours[0].start,
            "CFF G: a contour that ends with a curve to its start has no closing line");
      check(g->contours.size() == 1 && signedArea(g->contours.front()) < 0, "CFF G: S < 0");
    }
  }
  {
    const auto result = outlineOf(rasterizer, cff::glyph_notdef);
    const asset::GlyphOutline *n = outlineValue(result, "CFF .notdef has an outline");
    if (n != nullptr) {
      check(outlineIs(*n, cff::glyph_notdef, {polygonContour(cff::notdef_contour)}),
            "CFF .notdef: the box");
      check(n->contours.size() == 1 && signedArea(n->contours.front()) == std::int64_t{-1'179'648},
            "CFF .notdef: S < 0");
    }
  }
  {
    const auto result = outlineOf(rasterizer, cff::glyph_space);
    const asset::GlyphOutline *space = outlineValue(result, "the CFF space has an outline");
    if (space != nullptr) {
      check(outlineIs(*space, cff::glyph_space, {}), "the CFF space: zero contours");
    }
  }
  // The control box of the outline is the metrics' box (the cubics' extrema are on-curve points).
  for (std::uint16_t glyph = 0; glyph < cff::glyph_count; ++glyph) {
    if (glyph == cff::glyph_space) {
      continue;
    }
    const auto result = outlineOf(rasterizer, glyph);
    const auto metrics = rasterizer.metrics(asset::GlyphId{glyph});
    if (!check(result.has_value() && metrics.has_value(), "CFF outline and metrics of a glyph")) {
      continue;
    }
    const auto box = asset::outlineControlBox(*result);
    check(box.has_value() && box->x == metrics->bearing_x && box->y == metrics->bearing_y &&
              box->width == metrics->width && box->height == metrics->height,
          "CFF: the control box of the outline is the metrics' box");
    check(metrics->has_outline, "CFF metrics say has_outline");
    check(asset::validate(*result, asset::defaultOutlineLimits(), rasterizer.face()).has_value(),
          "the outline of every CFF glyph passes validate");
    check(std::ranges::all_of(result->contours,
                              [](const asset::OutlineContour &contour) {
                                return contour.closed && !contour.segments.empty();
                              }),
          "every CFF contour is closed and has segments");
  }
}

void testCffOutlineProperties() {
  const fx::Bytes font = fx::buildCff();
  ft::FontRasterizer rasterizer = openFixture(font);
  ft::FontRasterizer other = openFixture(font);
  for (std::uint16_t glyph = 0; glyph < cff::glyph_count; ++glyph) {
    const auto first = outlineOf(rasterizer, glyph);
    const auto sized = rasterizer.rasterize(asset::GlyphId{cff::glyph_a}, rasterOptions(37.5F));
    check(sized.has_value(), "rasterize between CFF outline calls");
    const auto again = outlineOf(rasterizer, glyph);
    const auto from_other = outlineOf(other, glyph);
    check(first.has_value() && again.has_value() && from_other.has_value() && *first == *again &&
              *first == *from_other,
          "CFF outline is deterministic across calls and rasterizers");
  }
  const auto before = rasterizeGlyph(other, cff::glyph_c, 16.0F);
  const auto between = outlineOf(other, cff::glyph_c);
  const auto after = rasterizeGlyph(other, cff::glyph_c, 16.0F);
  check(between.has_value() && before.has_value() && after.has_value() && before->has_value() &&
            after->has_value() && sameBitmap(**before, **after),
        "CFF outline does not change what rasterize returns");
  failedWithCode(outlineOf(rasterizer, cff::glyph_count),
                 asset::make_error_code(asset::FontError::glyph_out_of_range),
                 "a CFF glyph at the glyph count");

  // The TrueType rectangle and the CFF rectangle: the same outline up to the direction. The CFF
  // contour is the TrueType contour read backwards from the same start, and its signed area is the
  // negative one. The same holds for the triangle and for the box with a hole.
  ft::FontRasterizer truetype = openFixture(fx::build());
  const auto reversed_equal = [&](std::uint16_t tt_glyph, std::uint16_t cff_glyph) {
    const auto tt = outlineOf(truetype, tt_glyph);
    const auto cf = outlineOf(rasterizer, cff_glyph);
    if (!tt.has_value() || !cf.has_value() || tt->contours.size() != cf->contours.size()) {
      return false;
    }
    bool equal = true;
    for (std::size_t i = 0; i < tt->contours.size(); ++i) {
      const asset::OutlineContour back = reversedLines(tt->contours[i]);
      equal = equal && back == cf->contours[i] &&
              signedArea(tt->contours[i]) == -signedArea(cf->contours[i]);
    }
    return equal;
  };
  check(reversed_equal(fx::glyph_a, cff::glyph_a),
        "the rectangle A: the CFF outline is the TrueType outline reversed, S negated");
  check(reversed_equal(fx::glyph_c, cff::glyph_b),
        "the triangle: the CFF outline is the TrueType outline reversed, S negated");
  check(reversed_equal(fx::glyph_notdef, cff::glyph_d),
        "the box with a hole: the CFF outline is the TrueType outline reversed, S negated");
}

void testCffOutlineLimitChecks() {
  const fx::Bytes font = fx::buildCff();
  const auto freetype_limit = ft::make_error_code(ft::FreetypeError::limit_exceeded);
  const auto outline_limit = asset::make_error_code(asset::FontError::outline_limit_exceeded);
  // FreetypeLimits count FreeType's points: C has 9, G has 12 (its closing point is not repeated),
  // D has 8 in 2 contours.
  {
    auto options = optionsFor();
    options.ft_limits.max_outline_points = 8;
    ft::FontRasterizer rasterizer = openFixture(font, options);
    failedWithCode(outlineOf(rasterizer, cff::glyph_c), freetype_limit,
                   "CFF C: 9 points with FreetypeLimits::max_outline_points 8");
    check(outlineOf(rasterizer, cff::glyph_d).has_value(), "CFF D: exactly 8 points");
    options.ft_limits.max_outline_points = 9;
    ft::FontRasterizer exact = openFixture(font, options);
    check(outlineOf(exact, cff::glyph_c).has_value(), "CFF C: exactly max_outline_points 9");
    failedWithCode(outlineOf(exact, cff::glyph_g), freetype_limit,
                   "CFF G: 12 points with 9 allowed");
    options.ft_limits.max_outline_points = 12;
    ft::FontRasterizer twelve = openFixture(font, options);
    check(outlineOf(twelve, cff::glyph_g).has_value(),
          "CFF G: exactly 12 FreeType points (the repeated start is not a point)");
  }
  {
    auto options = optionsFor();
    options.ft_limits.max_contours = 1;
    ft::FontRasterizer rasterizer = openFixture(font, options);
    failedWithCode(outlineOf(rasterizer, cff::glyph_d), freetype_limit,
                   "CFF D: 2 contours with FreetypeLimits::max_contours 1");
    check(outlineOf(rasterizer, cff::glyph_c).has_value(), "CFF C: one contour");
  }
  // OutlineLimits count the contract's points: start 1, line 1, cubic 3. C: 1 + 1 + 3 + 3 + 1 = 9;
  // G: 1 + 4 * 3 = 13 (one more than FreeType's 12: the start is also the last cubic's end).
  ft::FontRasterizer rasterizer = openFixture(font);
  failedWithCode(outlineOf(rasterizer, cff::glyph_c, asset::OutlineLimits{1024, 8}), outline_limit,
                 "CFF C: 9 points with OutlineLimits::max_points 8");
  check(outlineOf(rasterizer, cff::glyph_c, asset::OutlineLimits{1024, 9}).has_value(),
        "CFF C: exactly max_points 9");
  failedWithCode(outlineOf(rasterizer, cff::glyph_g, asset::OutlineLimits{1024, 12}), outline_limit,
                 "CFF G: 13 contract points with max_points 12");
  check(outlineOf(rasterizer, cff::glyph_g, asset::OutlineLimits{1024, 13}).has_value(),
        "CFF G: exactly max_points 13");
  failedWithCode(outlineOf(rasterizer, cff::glyph_d, asset::OutlineLimits{1, 1024}), outline_limit,
                 "CFF D: 2 contours with OutlineLimits::max_contours 1");
  check(outlineOf(rasterizer, cff::glyph_d, asset::OutlineLimits{2, 8}).has_value(),
        "CFF D: exactly 2 contours and 8 points");
  check(outlineOf(rasterizer, cff::glyph_space, asset::OutlineLimits{}).has_value(),
        "zero limits accept the CFF space");
  failedWithCode(outlineOf(rasterizer, cff::glyph_a, asset::OutlineLimits{}), outline_limit,
                 "zero limits refuse a CFF glyph with a contour");
}

// ---- CFF: the outline filled by the test against FreeType's bitmap
// ---------------------------------

// The outline with every cubic replaced by 64 lines (rounded to font units), so that windingAt,
// which looks at the segment ends only, can fill it.
asset::GlyphOutline flattenedCubics(const asset::GlyphOutline &outline) {
  asset::GlyphOutline out = outline;
  constexpr int pieces = 64;
  for (asset::OutlineContour &contour : out.contours) {
    std::vector<asset::OutlineSegment> segments;
    Point from = contour.start;
    for (const asset::OutlineSegment &segment : contour.segments) {
      if (segment.kind == Kind::cubic) {
        for (int k = 1; k <= pieces; ++k) {
          const double t = static_cast<double>(k) / pieces;
          const double m = 1.0 - t;
          const double w0 = m * m * m;
          const double w1 = 3.0 * m * m * t;
          const double w2 = 3.0 * m * t * t;
          const double w3 = t * t * t;
          const auto at = [&](std::int32_t p0, std::int32_t p1, std::int32_t p2, std::int32_t p3) {
            return static_cast<std::int32_t>(std::llround(w0 * p0 + w1 * p1 + w2 * p2 + w3 * p3));
          };
          segments.push_back(
              lineSegment(Point{at(from.x, segment.c1.x, segment.c2.x, segment.end.x),
                                at(from.y, segment.c1.y, segment.c2.y, segment.end.y)}));
        }
      } else {
        segments.push_back(segment);
      }
      from = segment.end;
    }
    contour.segments = std::move(segments);
  }
  return out;
}

struct FillComparison {
  std::size_t pixels = 0;
  std::size_t binary_mismatches = 0; // the sample's inside against coverage >= 128
  std::size_t hard_violations = 0;   // inside with coverage < 64, or outside with coverage > 192
};

struct PixelOffset {
  std::int32_t x = 0;
  std::int32_t y = 0;
};

// Samples the outline's winding at every pixel centre of the bitmap (shifted by `offset` pixels)
// and compares it with FreeType's coverage.
FillComparison compareFill(const asset::GlyphOutline &outline, const asset::GlyphBitmap &bitmap,
                           std::int64_t units_per_pixel, PixelOffset offset) {
  const asset::GlyphOutline lines = flattenedCubics(outline);
  FillComparison out;
  for (std::uint32_t y = 0; y < heightOf(bitmap); ++y) {
    for (std::uint32_t x = 0; x < widthOf(bitmap); ++x) {
      const std::int64_t sample_x =
          (static_cast<std::int64_t>(bitmap.bearing_x_px) + x + offset.x) * units_per_pixel +
          units_per_pixel / 2;
      const std::int64_t sample_y =
          (static_cast<std::int64_t>(bitmap.bearing_y_px) + y + offset.y) * units_per_pixel +
          units_per_pixel / 2;
      const bool inside = windingAt(lines, sample_x, sample_y) != 0;
      const int coverage = pixelAt(bitmap, x, y);
      ++out.pixels;
      out.binary_mismatches += inside != (coverage >= 128) ? 1U : 0U;
      out.hard_violations += (inside && coverage < 64) || (!inside && coverage > 192) ? 1U : 0U;
    }
  }
  return out;
}

// The conventions (y flip, scale, direction handling) end to end for the CFF path: filling the
// outline gives the pixels FreeType rendered. Pixel exact where the geometry is pixel aligned (A,
// E, F, D with its hole, .notdef: lines only), within the sampling bound for the cubic glyphs.
void testCffOutlineMatchesRasterization() {
  ft::FontRasterizer rasterizer = openFixture(fx::buildCff());
  const std::int64_t upp16 = rasterizer.face().units.units_per_em / 16;
  check(upp16 == 64, "the CFF fixture is pixel aligned at 16 px/em: 64 units per pixel");
  struct Target {
    std::uint16_t glyph;
    float em;
  };
  for (const Target &target :
       {Target{cff::glyph_a, 16.0F}, Target{cff::glyph_a, 32.0F}, Target{cff::glyph_e, 16.0F},
        Target{cff::glyph_e, 32.0F}, Target{cff::glyph_f, 16.0F}, Target{cff::glyph_d, 16.0F},
        Target{cff::glyph_d, 32.0F}, Target{cff::glyph_notdef, 16.0F}}) {
    const auto outline = outlineOf(rasterizer, target.glyph);
    const auto bitmap = rasterizeGlyph(rasterizer, target.glyph, target.em);
    const asset::GlyphBitmap *raster = bitmapOf(bitmap, "the CFF glyph rasterizes");
    if (!check(outline.has_value(), "the CFF glyph has an outline") || raster == nullptr) {
      continue;
    }
    const std::int64_t upp =
        rasterizer.face().units.units_per_em / static_cast<std::int64_t>(target.em);
    const FillComparison fill = compareFill(*outline, *raster, upp, {});
    check(fill.pixels > 0 && fill.binary_mismatches == 0 && fill.hard_violations == 0,
          "the CFF outline filled by the test equals FreeType's bitmap pixel for pixel");
    const auto box = asset::outlineControlBox(*outline);
    check(box.has_value() && box->x == raster->bearing_x_px * upp &&
              box->y == raster->bearing_y_px * upp &&
              box->width == static_cast<std::int64_t>(widthOf(*raster)) * upp &&
              box->height == static_cast<std::int64_t>(heightOf(*raster)) * upp,
          "the CFF outline's control box scaled to pixels is the bitmap's box");
    if (target.glyph == cff::glyph_e || target.glyph == cff::glyph_f) {
      // The comparison can fail: one pixel to the right is not the bitmap.
      check(compareFill(*outline, *raster, upp, {1, 0}).binary_mismatches > 0,
            "a one-pixel shift of the CFF outline is detected");
    }
    if (target.glyph == cff::glyph_e) {
      // ... and neither is the outline with y not flipped (the L would have its bar on top).
      asset::GlyphOutline mirrored = *outline;
      for (asset::OutlineContour &contour : mirrored.contours) {
        contour.start.y = -contour.start.y;
        for (asset::OutlineSegment &segment : contour.segments) {
          segment.end.y = -segment.end.y;
        }
      }
      check(compareFill(mirrored, *raster, upp, {}).binary_mismatches > 0,
            "a mirrored CFF outline is detected");
    }
  }
  // The cubic glyphs: the sample at a pixel centre agrees with FreeType's coverage wherever the
  // coverage is not in the anti-aliased middle (inside: at least a quarter, outside: at most
  // three quarters), and the binarised results differ only at a minority of the edge pixels.
  for (const std::uint16_t glyph : {cff::glyph_c, cff::glyph_g}) {
    for (const float em : {16.0F, 32.0F}) {
      const auto outline = outlineOf(rasterizer, glyph);
      const auto bitmap = rasterizeGlyph(rasterizer, glyph, em);
      const asset::GlyphBitmap *raster = bitmapOf(bitmap, "the CFF cubic glyph rasterizes");
      if (!check(outline.has_value(), "the CFF cubic glyph has an outline") || raster == nullptr) {
        continue;
      }
      const std::int64_t upp = rasterizer.face().units.units_per_em / static_cast<std::int64_t>(em);
      const FillComparison fill = compareFill(*outline, *raster, upp, {});
      std::printf("%s: CFF fill glyph=%u em=%.1f: %zu pixels, %zu binarised mismatches, %zu hard\n",
                  test_name, static_cast<unsigned>(glyph), static_cast<double>(em), fill.pixels,
                  fill.binary_mismatches, fill.hard_violations);
      check(fill.hard_violations == 0,
            "the CFF cubic outline filled by the test agrees with FreeType's coverage");
      check(fill.binary_mismatches * 10 <= fill.pixels,
            "at most a tenth of the pixels binarise differently (the edge pixels)");
      check(compareFill(*outline, *raster, upp, {1, 0}).hard_violations > 0,
            "a one-pixel shift of the cubic outline is detected");
    }
  }
}

void testCffHostile() {
  // Byte flips through open, metrics, outline and rasterize. The truncations of this font are in
  // testHostile (open level).
  rasterizeHostile(fx::buildCff(), "every flipped CFF font gives named errors or valid values");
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
  // The same for the CFF font (cubic glyphs and the hole), to compare releases in the log.
  ft::FontRasterizer cff_rasterizer = openFixture(fx::buildCff());
  for (const std::uint16_t glyph : {cff::glyph_b, cff::glyph_c, cff::glyph_d, cff::glyph_g}) {
    for (const float em : {16.0F, 23.7F}) {
      const auto result = rasterizeGlyph(cff_rasterizer, glyph, em);
      if (result.has_value() && result->has_value()) {
        std::printf("%s: cff glyph=%u em=%.1f size=%ux%u sum=%llu fnv=%016llx\n", test_name,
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
    testOutlineGolden();
    testOutlineContourRules();
    testOutlineConsistency();
    testOutlineRejections();
    testOutlineLimitChecks();
    testOutlineMatchesRasterization();
    testCffNumberEncoding();
    testCffBuilderStructure();
    testCffOpenValues();
    testCffMetrics();
    testCffGlyphIndex();
    testCffRasterizeGolden();
    testCffRasterizeDeterminism();
    testCffHinting();
    testCffOutlineGolden();
    testCffOutlineProperties();
    testCffOutlineLimitChecks();
    testCffOutlineMatchesRasterization();
    testCffHostile();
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
