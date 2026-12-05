// #527: the FreeType Adapter opens in-memory TrueType fonts. CPU-only: it links the Adapter (and so
// Asset) alone, with no Vulkan, no Graphics and no file system. The fixtures are built at test time
// by tests/font_fixture_builder.hpp (no FreeType in the builder); the Adapter's public header does
// not include FreeType either, so this test does not.
#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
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
