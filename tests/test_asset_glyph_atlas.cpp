// #342 part 2: CPU-side glyph bitmap and atlas contracts of Asset. This test links
// Terreate::Asset alone; it needs no Vulkan, no Graphics, no Platform, no display and no font
// file: every fixture is built by hand and every expected number was computed by hand from the
// rules documented in glyph_atlas.hpp and docs/architecture/asset.md "Glyph bitmaps and atlas
// contracts".
#include <terreate/asset/glyph_atlas.hpp>

#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.glyph_atlas";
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

struct ImageSpec {
  PixelFormat format;
  ColorInterpretation interpretation;
  AlphaMode alpha;
  std::uint32_t width;
  std::uint32_t height;
};

ImageData makeImage(const ImageSpec &spec) {
  ImageData image;
  image.format = spec.format;
  image.interpretation = spec.interpretation;
  image.alpha = spec.alpha;
  image.extent = {spec.width, spec.height, 1};
  auto layout = packedLayout(spec.format, image.extent, 1, 1);
  if (!layout) {
    check(false, "packedLayout of a fixture failed");
    return image;
  }
  image.subresources = layout->subresources;
  image.data.assign(layout->byte_size, std::byte{0});
  return image;
}

ImageData r8Image(std::uint32_t width, std::uint32_t height) {
  return makeImage({PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none, width, height});
}

DistanceFieldInfo goodInfo() {
  return {.range_px = 4.0F, .em_pixels = 32.0F, .is_signed = true, .edge_value = 0.5F, .pad_px = 2};
}

GlyphBitmap coverageBitmap() {
  GlyphBitmap bitmap;
  bitmap.key = {{1}, {7}};
  bitmap.kind = GlyphRasterKind::coverage;
  bitmap.image = r8Image(5, 6);
  bitmap.bearing_x_px = 1;
  bitmap.bearing_y_px = -6;
  return bitmap;
}

GlyphBitmap sdfBitmap() {
  GlyphBitmap bitmap = coverageBitmap();
  bitmap.kind = GlyphRasterKind::sdf;
  bitmap.image = r8Image(12, 12);
  bitmap.df = goodInfo();
  return bitmap;
}

// --- Kinds and formats -------------------------------------------------------------------

void kindFormatTable() {
  using K = GlyphRasterKind;
  using F = PixelFormat;
  using C = ColorInterpretation;
  using A = AlphaMode;
  // The documented table, written out one tuple per legal combination.
  const std::vector<std::tuple<K, F, C, A>> legal = {
      {K::coverage, F::r8, C::linear, A::none},
      {K::sdf, F::r8, C::linear, A::none},
      {K::sdf, F::r32f, C::linear, A::none},
      {K::psdf, F::r8, C::linear, A::none},
      {K::psdf, F::r32f, C::linear, A::none},
      {K::msdf, F::rgb8, C::linear, A::none},
      {K::msdf, F::rgba8, C::linear, A::none},
      {K::msdf, F::rgba32f, C::linear, A::none},
      {K::mtsdf, F::rgba8, C::linear, A::none},
      {K::mtsdf, F::rgba32f, C::linear, A::none},
      {K::color_bgra, F::rgba8, C::srgb, A::straight},
      {K::color_bgra, F::rgba8, C::srgb, A::premultiplied},
      {K::color_bgra, F::rgba8, C::linear, A::straight},
      {K::color_bgra, F::rgba8, C::linear, A::premultiplied},
  };
  const K kinds[] = {K::coverage, K::sdf, K::psdf, K::msdf, K::mtsdf, K::color_bgra};
  const F formats[] = {F::r8,   F::rg8,    F::rgb8, F::rgba8, F::r16,
                       F::rg16, F::rgba16, F::r32f, F::rg32f, F::rgba32f};
  const C interps[] = {C::srgb, C::linear, C::normal_map};
  const A alphas[] = {A::none, A::straight, A::premultiplied};
  std::size_t allowed = 0;
  for (const K kind : kinds)
    for (const F format : formats)
      for (const C interp : interps)
        for (const A alpha : alphas) {
          bool expected = false;
          for (const auto &row : legal)
            if (row == std::tuple{kind, format, interp, alpha})
              expected = true;
          const bool actual = rasterKindAllows(kind, format, interp, alpha);
          if (actual)
            ++allowed;
          check(actual == expected, "rasterKindAllows matches the documented table for kind " +
                                        std::to_string(static_cast<int>(kind)) + " format " +
                                        std::to_string(static_cast<int>(format)) + " interp " +
                                        std::to_string(static_cast<int>(interp)) + " alpha " +
                                        std::to_string(static_cast<int>(alpha)));
        }
  check(allowed == legal.size(), "exactly the 14 documented combinations are allowed");
  check(!rasterKindAllows(std::bit_cast<K>(std::uint8_t{200}), F::r8, C::linear, A::none),
        "an unknown kind allows nothing");
  check(isDistanceFieldKind(K::sdf) && isDistanceFieldKind(K::psdf) &&
            isDistanceFieldKind(K::msdf) && isDistanceFieldKind(K::mtsdf) &&
            !isDistanceFieldKind(K::coverage) && !isDistanceFieldKind(K::color_bgra),
        "distance-field kinds");
}

void errorValuesAppended() {
  check(static_cast<int>(FontError::no_font_covers_codepoint) == 14,
        "the PR 1 values are unchanged");
  check(static_cast<int>(FontError::invalid_raster_kind) == 15 &&
            static_cast<int>(FontError::missing_distance_field_info) == 16 &&
            static_cast<int>(FontError::invalid_distance_field_info) == 17 &&
            static_cast<int>(FontError::invalid_bitmap) == 18 &&
            static_cast<int>(FontError::atlas_rect_out_of_bounds) == 19 &&
            static_cast<int>(FontError::atlas_rect_overlap) == 20 &&
            static_cast<int>(FontError::invalid_atlas_page) == 21 &&
            static_cast<int>(FontError::duplicate_atlas_entry) == 22 &&
            static_cast<int>(FontError::rotation_not_supported) == 23,
        "the new values are appended in order");
  for (int value = 15; value <= 23; ++value) {
    const std::error_code code = make_error_code(static_cast<FontError>(value));
    check(std::string(code.category().name()) == "terreate.asset.font" && !code.message().empty() &&
              code.message() != "unknown font error",
          "category and message of font error " + std::to_string(value));
  }
}

// --- DistanceFieldInfo and GlyphBitmap ------------------------------------------------------

void distanceFieldInfo() {
  check(validate(goodInfo()).has_value(), "a complete info is valid");
  const DistanceFieldInfo unset{};
  check(hasError(validate(unset), FontError::invalid_distance_field_info),
        "a value-initialized info is invalid");
  check(std::isnan(unset.edge_value) && unset.range_px == 0.0F && unset.em_pixels == 0.0F,
        "the unset values are invalid markers");
  auto info = goodInfo();
  info.range_px = 0.0F;
  failsWith(validate(info), FontError::invalid_distance_field_info, "range_px", "range 0");
  info.range_px = -1.0F;
  failsWith(validate(info), FontError::invalid_distance_field_info, "range_px", "range negative");
  info.range_px = std::numeric_limits<float>::infinity();
  failsWith(validate(info), FontError::invalid_distance_field_info, "range_px", "range infinite");
  info = goodInfo();
  info.em_pixels = std::numeric_limits<float>::quiet_NaN();
  failsWith(validate(info), FontError::invalid_distance_field_info, "em_pixels", "em NaN");
  info.em_pixels = 0.0F;
  failsWith(validate(info), FontError::invalid_distance_field_info, "em_pixels", "em 0");
  info = goodInfo();
  info.edge_value = 1.5F;
  failsWith(validate(info), FontError::invalid_distance_field_info, "edge_value", "edge above 1");
  info.edge_value = -0.1F;
  failsWith(validate(info), FontError::invalid_distance_field_info, "edge_value", "edge below 0");
  info.edge_value = std::numeric_limits<float>::quiet_NaN();
  failsWith(validate(info), FontError::invalid_distance_field_info, "edge_value", "edge NaN");
  info.edge_value = 0.0F;
  check(validate(info).has_value(), "edge 0 is valid");
  info.edge_value = 1.0F;
  check(validate(info).has_value(), "edge 1 is valid");
}

void glyphBitmap() {
  check(validate(coverageBitmap()).has_value(), "a coverage bitmap is valid");
  check(validate(sdfBitmap()).has_value(), "an sdf bitmap with info is valid");
  // The other distance-field kinds and the color kind are valid in their own formats.
  for (const auto &[kind, format] : {std::pair{GlyphRasterKind::psdf, PixelFormat::r32f},
                                     std::pair{GlyphRasterKind::msdf, PixelFormat::rgb8},
                                     std::pair{GlyphRasterKind::msdf, PixelFormat::rgba32f},
                                     std::pair{GlyphRasterKind::mtsdf, PixelFormat::rgba8}}) {
    GlyphBitmap other = sdfBitmap();
    other.kind = kind;
    other.image = makeImage({format, ColorInterpretation::linear, AlphaMode::none, 12, 12});
    check(validate(other).has_value(), "a valid distance-field bitmap of another kind");
    other.df.reset();
    check(hasError(validate(other), FontError::missing_distance_field_info),
          "every distance-field kind needs df");
  }
  {
    GlyphBitmap huge_pad = sdfBitmap();
    auto info = goodInfo();
    info.pad_px = std::numeric_limits<std::uint32_t>::max();
    huge_pad.df = info;
    check(hasError(validate(huge_pad), FontError::invalid_distance_field_info),
          "a huge pad_px does not wrap");
  }

  auto bitmap = coverageBitmap();
  bitmap.key.font = {};
  failsWith(validate(bitmap), FontError::invalid_font_id, "key.font", "font 0");

  bitmap = coverageBitmap();
  bitmap.image.extent.width = 0;
  failsWith(validate(bitmap), FontError::invalid_bitmap, "dimension of the extent",
            "an invalid image is wrapped");
  // The wrapped error names the underlying category message.
  auto wrapped = validate(bitmap);
  check(!wrapped && wrapped.error().detail().find("extent") != std::string::npos,
        "the underlying ImageData error is in the message");
  bitmap = coverageBitmap();
  bitmap.image.data.resize(3);
  failsWith(validate(bitmap), FontError::invalid_bitmap, "image is invalid",
            "image data too short");

  bitmap = coverageBitmap();
  bitmap.image = makeImage({PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none, 4, 4});
  bitmap.image.array_layers = 2;
  bitmap.image.subresources =
      packedLayout(PixelFormat::r8, bitmap.image.extent, 1, 2)->subresources;
  bitmap.image.data.assign(32, std::byte{0});
  failsWith(validate(bitmap), FontError::invalid_bitmap, "one 2D layer", "two layers");
  bitmap = coverageBitmap();
  bitmap.image = makeImage({PixelFormat::r8, ColorInterpretation::linear, AlphaMode::none, 4, 4});
  bitmap.image.extent.depth = 2;
  bitmap.image.subresources =
      packedLayout(PixelFormat::r8, bitmap.image.extent, 1, 1)->subresources;
  bitmap.image.data.assign(32, std::byte{0});
  failsWith(validate(bitmap), FontError::invalid_bitmap, "one 2D layer", "depth 2");

  bitmap = coverageBitmap();
  bitmap.kind = std::bit_cast<GlyphRasterKind>(std::uint8_t{99});
  failsWith(validate(bitmap), FontError::invalid_raster_kind, "kind", "unknown kind");
  bitmap = coverageBitmap();
  bitmap.image = makeImage({PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::none, 4, 4});
  failsWith(validate(bitmap), FontError::invalid_raster_kind, "coverage", "coverage on rgba8");
  bitmap = coverageBitmap();
  bitmap.kind = GlyphRasterKind::color_bgra;
  bitmap.image =
      makeImage({PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::straight, 4, 4});
  check(validate(bitmap).has_value(), "a color_bgra bitmap is valid");
  bitmap.image.alpha = AlphaMode::none;
  failsWith(validate(bitmap), FontError::invalid_raster_kind, "color_bgra", "color without alpha");

  bitmap = sdfBitmap();
  bitmap.df.reset();
  failsWith(validate(bitmap), FontError::missing_distance_field_info, "needs df", "sdf without df");
  bitmap = sdfBitmap();
  {
    auto info = goodInfo();
    info.edge_value = 2.0F;
    bitmap.df = info;
  }
  failsWith(validate(bitmap), FontError::invalid_distance_field_info, "edge_value", "bad df");
  bitmap = sdfBitmap();
  {
    auto info = goodInfo();
    info.pad_px = 6; // 2 * 6 == 12 leaves nothing
    bitmap.df = info;
  }
  failsWith(validate(bitmap), FontError::invalid_distance_field_info, "pad_px", "pad too large");
  {
    auto info = goodInfo();
    info.pad_px = 5; // 2 * 5 == 10 < 12
    bitmap.df = info;
  }
  check(validate(bitmap).has_value(), "pad below half the extent is valid");
  bitmap = coverageBitmap();
  bitmap.df = goodInfo();
  failsWith(validate(bitmap), FontError::invalid_distance_field_info, "present", "df on coverage");

  bitmap = coverageBitmap();
  bitmap.custom = {{"a", std::string("x")}, {"a", std::string("y")}};
  failsWith(validate(bitmap), FontError::invalid_custom_entry, "'a'", "repeated custom key");
  bitmap.custom = {{"", std::string("x")}};
  failsWith(validate(bitmap), FontError::invalid_custom_entry, "key is empty", "empty custom key");

  bitmap = coverageBitmap();
  bitmap.bearing_x_px = std::numeric_limits<std::int32_t>::max();
  failsWith(validate(bitmap), FontError::size_overflow, "bearing_x_px", "bearing x overflow");
  bitmap = coverageBitmap();
  bitmap.bearing_y_px = std::numeric_limits<std::int32_t>::max() - 5; // + height 6
  failsWith(validate(bitmap), FontError::size_overflow, "bearing_y_px", "bearing y overflow");
  bitmap.bearing_y_px = std::numeric_limits<std::int32_t>::max() - 6;
  check(validate(bitmap).has_value(), "bearing + height exactly INT32_MAX is valid");
  bitmap = coverageBitmap();
  bitmap.bearing_x_px = std::numeric_limits<std::int32_t>::min();
  bitmap.bearing_y_px = std::numeric_limits<std::int32_t>::min();
  check(validate(bitmap).has_value(), "the most negative bearings are valid");
}

// --- Rectangles and UV -----------------------------------------------------------------------

void rectHelpers() {
  const AtlasRect a{0, 0, 10, 10};
  check(a.right() == 10 && a.bottom() == 10, "right and bottom are exclusive edges");
  const AtlasRect huge{std::numeric_limits<std::uint32_t>::max(), 1, 5, 1};
  check(huge.right() == 4294967300ULL, "right() does not wrap");
  check(overlaps(a, {9, 9, 5, 5}), "one shared pixel overlaps");
  check(!overlaps(a, {10, 0, 5, 5}), "touching on x does not overlap");
  check(!overlaps(a, {0, 10, 5, 5}), "touching on y does not overlap");
  check(!overlaps(a, {3, 3, 0, 4}), "an empty rect overlaps nothing");
  check(overlaps({2, 2, 2, 2}, a) && overlaps(a, {2, 2, 2, 2}), "containment overlaps both ways");
  check(contains(a, {0, 0, 10, 10}) && contains(a, {2, 3, 4, 5}), "contains");
  check(!contains(a, {5, 5, 6, 1}) && !contains(a, {5, 5, 1, 6}) && !contains({1, 1, 5, 5}, a),
        "does not contain what reaches out");
}

void uvValues() {
  const AtlasExtent page{256, 128};
  auto whole = uvFromRect({0, 0, 256, 128}, page, 0.0F);
  check(whole && *whole == AtlasUv{0.0F, 0.0F, 1.0F, 1.0F}, "the whole page is 0,0,1,1");
  // x 64 / 256 = 0.25, y 32 / 128 = 0.25, (64 + 32) / 256 = 0.375, (32 + 16) / 128 = 0.375.
  auto inner = uvFromRect({64, 32, 32, 16}, page, 0.0F);
  check(inner && *inner == AtlasUv{0.25F, 0.25F, 0.375F, 0.375F}, "an inner rect at pixel edges");
  // inset 0.5: 64.5 / 256 = 0.251953125, 32.5 / 128 = 0.25390625, 95.5 / 256 = 0.373046875,
  // 47.5 / 128 = 0.37109375 (all dyadic, so exact in float).
  auto inset = uvFromRect({64, 32, 32, 16}, page, 0.5F);
  check(inset && *inset == AtlasUv{0.251953125F, 0.25390625F, 0.373046875F, 0.37109375F},
        "a half texel inset");
  // The last pixel of the page: 255 / 256 = 0.99609375 and 127 / 128 = 0.9921875.
  auto last = uvFromRect({255, 127, 1, 1}, page, 0.0F);
  check(last && *last == AtlasUv{0.99609375F, 0.9921875F, 1.0F, 1.0F}, "the last pixel");
  auto first = uvFromRect({0, 0, 1, 1}, page, 0.0F);
  check(first && *first == AtlasUv{0.0F, 0.0F, 0.00390625F, 0.0078125F}, "the first pixel");
  // Non-dyadic: 10 / 100 = 0.1, 20 / 100 = 0.2, 40 / 100 = 0.4, 60 / 100 = 0.6, each rounded once.
  auto decimal = uvFromRect({10, 20, 30, 40}, {100, 100}, 0.0F);
  check(decimal && *decimal == AtlasUv{0.1F, 0.2F, 0.4F, 0.6F}, "decimal fractions round once");
  // Padding: the entry's rect has a 2 px gutter; the content's own UV equals the rect's UV inset
  // by the padding. Page 128x128, rect {32,32,20,20}, content {34,34,16,16}:
  // 34 / 128 = 0.265625 and 50 / 128 = 0.390625.
  const AtlasExtent square{128, 128};
  auto content = uvFromRect({34, 34, 16, 16}, square, 0.0F);
  auto padded = uvFromRect({32, 32, 20, 20}, square, 2.0F);
  check(content && padded && *content == *padded &&
            *content == AtlasUv{0.265625F, 0.265625F, 0.390625F, 0.390625F},
        "content uv equals the padded rect inset by the padding");
  // Determinism: the same call gives the same bits.
  auto again = uvFromRect({10, 20, 30, 40}, {100, 100}, 0.0F);
  check(again && decimal && *again == *decimal, "uvFromRect is a pure function");

  check(hasError(uvFromRect({0, 0, 1, 1}, {0, 8}, 0.0F), FontError::invalid_atlas_page),
        "zero page width");
  check(hasError(uvFromRect({0, 0, 1, 1}, {8, 0}, 0.0F), FontError::invalid_atlas_page),
        "zero page height");
  check(hasError(uvFromRect({0, 0, 0, 1}, page, 0.0F), FontError::atlas_rect_out_of_bounds),
        "empty rect");
  check(hasError(uvFromRect({250, 0, 7, 1}, page, 0.0F), FontError::atlas_rect_out_of_bounds),
        "rect past the right edge");
  check(hasError(uvFromRect({0, 120, 1, 9}, page, 0.0F), FontError::atlas_rect_out_of_bounds),
        "rect past the bottom edge");
  check(uvFromRect({250, 120, 6, 8}, page, 0.0F).has_value(), "rect ending exactly at the edge");
  check(hasError(uvFromRect({0, 0, 32, 32}, page, 16.0F), FontError::atlas_rect_out_of_bounds),
        "inset that empties the rect");
  check(uvFromRect({0, 0, 33, 33}, page, 16.0F).has_value(), "inset that leaves 1 texel");
  check(hasError(uvFromRect({0, 0, 4, 4}, page, -0.5F), FontError::invalid_scale),
        "negative inset");
  check(hasError(uvFromRect({0, 0, 4, 4}, page, std::numeric_limits<float>::quiet_NaN()),
                 FontError::invalid_scale),
        "NaN inset");
  check(hasError(uvFromRect({std::numeric_limits<std::uint32_t>::max(), 0, 2, 1}, page, 0.0F),
                 FontError::atlas_rect_out_of_bounds),
        "x + w above 32 bits is out of bounds, not wrapped");
}

// --- RasterKey and quantisation ---------------------------------------------------------------

void quantisation() {
  const auto q = [](float em) { return quantizeEmPixels(em); };
  check(q(16.0F) && *q(16.0F) == 1024U, "16 px is 1024 in 26.6");
  check(q(0.5F) && *q(0.5F) == 32U, "0.5 px is 32");
  check(q(12.5F) && *q(12.5F) == 800U, "12.5 px is 800");
  check(q(0.0078125F) && *q(0.0078125F) == 1U, "1/128 px rounds up to 1");
  // 16 + 1/128 is 1024.5 in 26.6: half up gives 1025; the float just below gives 1024.
  check(q(16.0078125F) && *q(16.0078125F) == 1025U, "a half rounds up");
  const float below = std::nextafter(16.0078125F, 0.0F);
  check(q(below) && *q(below) == 1024U, "just below the half rounds down");
  check(q(16.0F) && q(16.005F) && *q(16.0F) == *q(16.005F),
        "sizes within the quantum share a value");
  check(q(16.0F) && q(16.02F) && *q(16.0F) != *q(16.02F), "sizes a quantum apart differ");
  check(hasError(q(std::numeric_limits<float>::quiet_NaN()), FontError::invalid_scale), "NaN");
  check(hasError(q(std::numeric_limits<float>::infinity()), FontError::invalid_scale), "infinity");
  check(hasError(q(0.0F), FontError::invalid_scale), "zero");
  check(hasError(q(-3.0F), FontError::invalid_scale), "negative");
  check(hasError(q(0.007F), FontError::invalid_scale), "below 1/128 quantizes to 0");
  check(hasError(q(1.0e-30F), FontError::invalid_scale), "tiny");
  check(hasError(q(67108864.0F), FontError::size_overflow), "2^26 px overflows");
  check(hasError(q(1.0e9F), FontError::size_overflow), "huge");
  const float largest = std::nextafter(67108864.0F, 0.0F); // 67108860
  check(q(largest) && *q(largest) == 4294967040U, "the largest representable size");
  check(dequantizeEmPixels(1024) == 16.0F && dequantizeEmPixels(1) == 0.015625F &&
            dequantizeEmPixels(800) == 12.5F,
        "dequantize");
  for (const float em : {8.0F, 12.5F, 16.0F, 33.25F})
    check(q(em) && dequantizeEmPixels(*q(em)) == em, "round trip of an exact size");
}

void rasterKey() {
  const GlyphKey glyph{{1}, {5}};
  const auto a = makeRasterKey(glyph, GlyphRasterKind::sdf, 16.0F);
  const auto b = makeRasterKey(glyph, GlyphRasterKind::sdf, 16.005F);
  const auto c = makeRasterKey(glyph, GlyphRasterKind::sdf, 16.02F);
  const auto d = makeRasterKey(glyph, GlyphRasterKind::msdf, 16.0F);
  const auto e = makeRasterKey({{2}, {5}}, GlyphRasterKind::sdf, 16.0F);
  const auto f = makeRasterKey({{1}, {6}}, GlyphRasterKind::sdf, 16.0F);
  if (!(a && b && c && d && e && f)) {
    check(false, "makeRasterKey of valid sizes");
    return;
  }
  check(*a == *b && std::hash<RasterKey>{}(*a) == std::hash<RasterKey>{}(*b),
        "sizes in one quantum give equal keys with equal hashes");
  check(*a != *c && *a != *d && *a != *e && *a != *f, "size, kind, font and glyph all matter");
  check(a->em_q6 == 1024U && a->kind == GlyphRasterKind::sdf && a->glyph == glyph, "key members");
  check(hasError(makeRasterKey(glyph, GlyphRasterKind::sdf, -1.0F), FontError::invalid_scale),
        "makeRasterKey fails like quantizeEmPixels");
  check((*a <=> *c) < 0 && (*e <=> *a) > 0 && (*a <=> *d) < 0, "ordering: glyph, kind, size");
  std::unordered_set<RasterKey> set;
  set.insert(*a);
  set.insert(*b);
  set.insert(*c);
  set.insert(*d);
  set.insert(*e);
  set.insert(*f);
  check(set.size() == 5, "equal keys collapse in an unordered_set");
  // The hash is a function of integers: a hand-built key hashes like the made one.
  const RasterKey manual{glyph, GlyphRasterKind::sdf, 1024};
  check(manual == *a && std::hash<RasterKey>{}(manual) == std::hash<RasterKey>{}(*a),
        "hash depends on integers only");
}

// --- Pack policy and limits ---------------------------------------------------------------------

void policyAndLimits() {
  const AtlasLimits defaults = defaultAtlasLimits();
  const AtlasLimits value{};
  check(value.max_pages == defaults.max_pages && value.max_entries == defaults.max_entries &&
            value.max_page_dimension == defaults.max_page_dimension,
        "defaultAtlasLimits is the value-initialized struct");
  check(defaults.max_pages == 64 && defaults.max_entries == 1048576 &&
            defaults.max_page_dimension == 16384,
        "documented default numbers");

  const AtlasPackPolicy good{
      .padding_px = 2, .allow_rotate = false, .page_extent = {512, 256}, .max_pages = 4};
  check(validate(good, defaults).has_value(), "a good policy");
  auto policy = good;
  policy.allow_rotate = true;
  failsWith(validate(policy, defaults), FontError::rotation_not_supported, "allow_rotate",
            "rotation is refused");
  policy = good;
  policy.page_extent = {0, 256};
  check(hasError(validate(policy, defaults), FontError::invalid_atlas_page), "zero width");
  policy.page_extent = {512, 0};
  check(hasError(validate(policy, defaults), FontError::invalid_atlas_page), "zero height");
  policy.page_extent = {16385, 256};
  check(hasError(validate(policy, defaults), FontError::invalid_atlas_page), "width above limit");
  policy.page_extent = {16384, 16384};
  check(validate(policy, defaults).has_value(), "the limit itself is valid");
  policy = good;
  policy.padding_px = 128; // 2 * 128 == 256 == height
  failsWith(validate(policy, defaults), FontError::invalid_atlas_page, "padding_px",
            "padding fills the page");
  policy.padding_px = 127;
  check(validate(policy, defaults).has_value(), "padding that leaves 2 px");
  policy.padding_px = std::numeric_limits<std::uint32_t>::max();
  check(hasError(validate(policy, defaults), FontError::invalid_atlas_page),
        "huge padding does not wrap");
  policy = good;
  policy.max_pages = 0;
  check(hasError(validate(policy, defaults), FontError::invalid_atlas_page), "max_pages 0");
  policy.max_pages = 65;
  check(hasError(validate(policy, defaults), FontError::limit_exceeded), "max_pages above limit");
  policy.max_pages = 64;
  check(validate(policy, defaults).has_value(), "max_pages at the limit");
}

// --- Atlas --------------------------------------------------------------------------------------

AtlasValidateOptions strict() { return {defaultAtlasLimits(), true}; }

GlyphAtlasEntry makeEntry(std::uint32_t glyph, const AtlasRect &rect, std::uint32_t page) {
  GlyphAtlasEntry entry;
  entry.raster = {{{1}, {glyph}}, GlyphRasterKind::coverage, 1024};
  entry.rect = rect;
  entry.content = {rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4};
  entry.page = page;
  entry.bearing_x_px = 1;
  entry.bearing_y_px = -10;
  return entry;
}

// A hand-written two-page 64x64 coverage atlas.
//   page 0: A {0,0,20,20}, B {20,0,20,20} (touches A), C {0,20,30,40}
//   page 1: D {0,0,64,64}
GlyphAtlas twoPageAtlas() {
  GlyphAtlas atlas;
  atlas.kind = GlyphRasterKind::coverage;
  atlas.page_extent = {64, 64};
  atlas.pages = {r8Image(64, 64), r8Image(64, 64)};
  atlas.entries = {makeEntry(10, {0, 0, 20, 20}, 0), makeEntry(11, {20, 0, 20, 20}, 0),
                   makeEntry(12, {0, 20, 30, 40}, 0), makeEntry(13, {0, 0, 64, 64}, 1)};
  return atlas;
}

void handWrittenAtlas() {
  const GlyphAtlas atlas = twoPageAtlas();
  check(validate(atlas, strict()).has_value(), "the two-page atlas is valid");
  const RasterKey key_c{{{1}, {12}}, GlyphRasterKind::coverage, 1024};
  const GlyphAtlasEntry *found = atlas.find(key_c);
  check(found != nullptr && found == &atlas.entries[2] && found->rect == AtlasRect{0, 20, 30, 40} &&
            found->content == AtlasRect{2, 22, 26, 36} && found->page == 0,
        "find returns the entry without copying it");
  const RasterKey key_d{{{1}, {13}}, GlyphRasterKind::coverage, 1024};
  check(atlas.find(key_d) == &atlas.entries[3] && atlas.find(key_d)->page == 1, "find on page 1");
  check(atlas.find({{{1}, {99}}, GlyphRasterKind::coverage, 1024}) == nullptr, "unknown glyph");
  check(atlas.find({{{1}, {12}}, GlyphRasterKind::coverage, 1088}) == nullptr, "other size");
  check(atlas.find({{{1}, {12}}, GlyphRasterKind::sdf, 1024}) == nullptr, "other kind");
  check(atlas.find({{{2}, {12}}, GlyphRasterKind::coverage, 1024}) == nullptr, "other font");
  // The UV of C's content on its page: x 2/64, y 22/64, right 28/64, bottom 58/64.
  auto uv = uvFromRect(found->content, atlas.page_extent, 0.0F);
  check(uv && *uv == AtlasUv{0.03125F, 0.34375F, 0.4375F, 0.90625F}, "uv of a stored entry");

  // Copies are independent owning values.
  GlyphAtlas copy = atlas;
  copy.entries[0].rect.x = 5;
  copy.pages[0].data[0] = std::byte{9};
  check(atlas.entries[0].rect.x == 0 && atlas.pages[0].data[0] == std::byte{0},
        "a copy shares nothing with the original");
  static_assert(std::is_copy_constructible_v<GlyphAtlas> &&
                std::is_copy_constructible_v<GlyphBitmap>);
  static_assert(std::is_nothrow_move_constructible_v<GlyphAtlas>);
  static_assert(!std::is_default_constructible_v<AtlasValidateOptions>);
}

void planWithoutPixels() {
  GlyphAtlas plan = twoPageAtlas();
  plan.pages.clear();
  check(validate(plan, strict()).has_value(), "an atlas without pages is a legal plan");
  // Without pixels the page index is bounded by the limits.
  plan.entries[3].page = 63;
  check(validate(plan, strict()).has_value(), "page 63 is below the default max_pages");
  plan.entries[3].page = 64;
  failsWith(validate(plan, strict()), FontError::invalid_atlas_page, "entries[3].page",
            "page at the limit");
  GlyphAtlas empty;
  empty.page_extent = {16, 16};
  check(validate(empty, strict()).has_value(), "an atlas without entries or pages");
}

void atlasRules() {
  const AtlasValidateOptions options = strict();
  GlyphAtlas atlas = twoPageAtlas();
  atlas.kind = std::bit_cast<GlyphRasterKind>(std::uint8_t{77});
  failsWith(validate(atlas, options), FontError::invalid_raster_kind, "kind", "unknown atlas kind");

  atlas = twoPageAtlas();
  atlas.page_extent = {0, 64};
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "page_extent", "zero extent");
  atlas.page_extent = {16385, 64};
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "page_extent",
            "extent above limit");

  atlas = twoPageAtlas();
  atlas.df = goodInfo();
  failsWith(validate(atlas, options), FontError::invalid_distance_field_info, "present",
            "df on a coverage atlas");
  atlas.kind = GlyphRasterKind::sdf;
  atlas.df.reset();
  failsWith(validate(atlas, options), FontError::missing_distance_field_info, "needs df",
            "sdf atlas without df");
  atlas.df = goodInfo();
  {
    auto info = goodInfo();
    info.range_px = 0.0F;
    atlas.df = info;
  }
  failsWith(validate(atlas, options), FontError::invalid_distance_field_info, "range_px",
            "bad atlas df");

  atlas = twoPageAtlas();
  atlas.custom = {{"k", std::string("1")}, {"k", std::string("2")}};
  failsWith(validate(atlas, options), FontError::invalid_custom_entry, "'k'", "atlas custom key");

  atlas = twoPageAtlas();
  atlas.pages[1].extent.width = 0;
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "pages[1]", "invalid page");
  atlas = twoPageAtlas();
  atlas.pages[1] = r8Image(64, 32);
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "pages[1].extent",
            "page extent mismatch");
  atlas = twoPageAtlas();
  atlas.pages[1] =
      makeImage({PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none, 64, 64});
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "pages[0]", "mixed formats");
  atlas = twoPageAtlas();
  atlas.pages = {
      makeImage({PixelFormat::rgba8, ColorInterpretation::srgb, AlphaMode::none, 64, 64})};
  atlas.entries.pop_back();
  failsWith(validate(atlas, options), FontError::invalid_raster_kind, "pages[0]",
            "format not allowed for the kind");
  atlas = twoPageAtlas();
  atlas.pages[0].array_layers = 2;
  atlas.pages[0].subresources =
      packedLayout(PixelFormat::r8, atlas.pages[0].extent, 1, 2)->subresources;
  atlas.pages[0].data.assign(std::size_t{64} * 64 * 2, std::byte{0});
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "one 2D layer",
            "layered page");

  // An sdf atlas with r32f pages is legal.
  atlas = twoPageAtlas();
  atlas.kind = GlyphRasterKind::sdf;
  atlas.df = goodInfo();
  atlas.pages = {
      makeImage({PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none, 64, 64}),
      makeImage({PixelFormat::r32f, ColorInterpretation::linear, AlphaMode::none, 64, 64})};
  for (GlyphAtlasEntry &entry : atlas.entries)
    entry.raster.kind = GlyphRasterKind::sdf;
  check(validate(atlas, options).has_value(), "a valid sdf atlas with r32f pages");
}

void entryRules() {
  const AtlasValidateOptions options = strict();
  GlyphAtlas atlas = twoPageAtlas();
  atlas.entries[1].raster.glyph.font = {};
  failsWith(validate(atlas, options), FontError::invalid_font_id, "entries[1]", "font 0");
  atlas = twoPageAtlas();
  atlas.entries[2].raster.kind = GlyphRasterKind::msdf;
  failsWith(validate(atlas, options), FontError::invalid_raster_kind, "entries[2]",
            "entry kind differs from the atlas");
  atlas = twoPageAtlas();
  atlas.entries[0].raster.em_q6 = 0;
  failsWith(validate(atlas, options), FontError::invalid_scale, "entries[0].raster.em_q6",
            "em_q6 0");
  atlas = twoPageAtlas();
  atlas.entries[3].page = 2;
  failsWith(validate(atlas, options), FontError::invalid_atlas_page, "entries[3].page",
            "page past the pages");
  atlas = twoPageAtlas();
  atlas.entries[1].content = {22, 2, 0, 16};
  failsWith(validate(atlas, options), FontError::atlas_rect_out_of_bounds, "entries[1].content",
            "empty content");
  atlas = twoPageAtlas();
  atlas.entries[1].rect = {20, 0, 0, 20};
  atlas.entries[1].content = {20, 0, 0, 20};
  failsWith(validate(atlas, options), FontError::atlas_rect_out_of_bounds, "entries[1]",
            "empty rect");
  atlas = twoPageAtlas();
  atlas.entries[3].rect = {1, 0, 64, 64};
  atlas.entries[3].content = {1, 0, 64, 64};
  failsWith(validate(atlas, options), FontError::atlas_rect_out_of_bounds, "entries[3].rect",
            "rect past the page");
  atlas = twoPageAtlas();
  atlas.entries[0].rect = {std::numeric_limits<std::uint32_t>::max(), 0, 2, 20};
  atlas.entries[0].content = atlas.entries[0].rect;
  failsWith(validate(atlas, options), FontError::atlas_rect_out_of_bounds, "entries[0].rect",
            "x + w beyond 32 bits is not wrapped");
  atlas = twoPageAtlas();
  atlas.entries[0].content = {0, 0, 21, 20};
  failsWith(validate(atlas, options), FontError::atlas_rect_out_of_bounds, "not inside",
            "content wider than rect");
  atlas.entries[0].content = {19, 19, 2, 2};
  failsWith(validate(atlas, options), FontError::atlas_rect_out_of_bounds, "not inside",
            "content crossing the rect edge");
  atlas.entries[0].content = {0, 0, 20, 20};
  check(validate(atlas, options).has_value(), "content equal to rect (no padding) is valid");
  atlas = twoPageAtlas();
  atlas.entries[0].bearing_x_px = std::numeric_limits<std::int32_t>::max();
  failsWith(validate(atlas, options), FontError::size_overflow, "bearing_x_px", "bearing overflow");
  atlas = twoPageAtlas();
  atlas.entries[0].custom = {{"", std::string("v")}};
  failsWith(validate(atlas, options), FontError::invalid_custom_entry, "entries[0]",
            "entry custom key");
  // Duplicates: same RasterKey; the same glyph at another size or kind is not a duplicate.
  atlas = twoPageAtlas();
  atlas.entries[3].raster = atlas.entries[0].raster;
  failsWith(validate(atlas, options), FontError::duplicate_atlas_entry, "entries[3]",
            "duplicate raster key");
  auto dup = validate(atlas, options);
  check(!dup && dup.error().detail().find("entries[0]") != std::string::npos,
        "the duplicate message names both entries");
  atlas = twoPageAtlas();
  atlas.entries[3].raster = atlas.entries[0].raster;
  atlas.entries[3].raster.em_q6 = 1025;
  check(validate(atlas, options).has_value(), "the same glyph at another size is not a duplicate");
  // Duplicates are reported even with the overlap check off.
  atlas = twoPageAtlas();
  atlas.entries[3].raster = atlas.entries[0].raster;
  check(hasError(validate(atlas, {defaultAtlasLimits(), false}), FontError::duplicate_atlas_entry),
        "duplicates are checked without check_overlap");
}

void limitRules() {
  GlyphAtlas atlas = twoPageAtlas();
  AtlasLimits limits = defaultAtlasLimits();
  limits.max_pages = 1;
  failsWith(validate(atlas, {limits, true}), FontError::limit_exceeded, "pages", "too many pages");
  limits = defaultAtlasLimits();
  limits.max_entries = 3;
  failsWith(validate(atlas, {limits, true}), FontError::limit_exceeded, "entries",
            "too many entries");
  limits.max_entries = 4;
  check(validate(atlas, {limits, true}).has_value(), "entry count at the limit");
  limits = defaultAtlasLimits();
  limits.max_page_dimension = 63;
  failsWith(validate(atlas, {limits, true}), FontError::invalid_atlas_page, "page_extent",
            "page dimension above the limit");
  limits = defaultAtlasLimits();
  limits.max_entries = 0;
  check(hasError(validate(atlas, {limits, true}), FontError::limit_exceeded), "limit 0");
}

// --- Overlap ------------------------------------------------------------------------------------

GlyphAtlas bigPageAtlas() {
  GlyphAtlas atlas;
  atlas.page_extent = {64, 64};
  return atlas;
}

void addRect(GlyphAtlas &atlas, const AtlasRect &rect, std::uint32_t page) {
  const auto glyph = static_cast<std::uint32_t>(atlas.entries.size()) + 1U;
  GlyphAtlasEntry entry;
  entry.raster = {{{1}, {glyph}}, GlyphRasterKind::coverage, 1024};
  entry.rect = rect;
  entry.content = rect;
  entry.page = page;
  atlas.entries.push_back(std::move(entry));
}

void overlapRules() {
  const AtlasValidateOptions options = strict();
  const AtlasValidateOptions off{defaultAtlasLimits(), false};
  // Partial overlap, identical rects, containment, one-pixel overlap and a cross shape.
  struct Case {
    AtlasRect first;
    AtlasRect second;
    const char *name;
  };
  const Case overlapping[] = {
      {{0, 0, 10, 10}, {5, 5, 10, 10}, "corner overlap"},
      {{0, 0, 10, 10}, {0, 0, 10, 10}, "identical"},
      {{0, 0, 30, 30}, {10, 10, 5, 5}, "contained"},
      {{10, 10, 5, 5}, {0, 0, 30, 30}, "containing"},
      {{0, 0, 10, 10}, {9, 9, 5, 5}, "one shared pixel"},
      {{0, 10, 30, 4}, {10, 0, 4, 30}, "cross"},
  };
  for (const Case &c : overlapping) {
    GlyphAtlas atlas = bigPageAtlas();
    addRect(atlas, c.first, 0);
    addRect(atlas, c.second, 0);
    check(hasError(validate(atlas, options), FontError::atlas_rect_overlap),
          std::string("overlap detected: ") + c.name);
    check(validate(atlas, off).has_value(), std::string("not checked when off: ") + c.name);
  }
  const Case touching[] = {
      {{0, 0, 10, 10}, {10, 0, 10, 10}, "right neighbour"},
      {{0, 0, 10, 10}, {0, 10, 10, 10}, "bottom neighbour"},
      {{0, 0, 10, 10}, {10, 10, 10, 10}, "diagonal"},
      {{0, 0, 10, 10}, {20, 3, 4, 4}, "apart"},
  };
  for (const Case &c : touching) {
    GlyphAtlas atlas = bigPageAtlas();
    addRect(atlas, c.first, 0);
    addRect(atlas, c.second, 0);
    check(validate(atlas, options).has_value(), std::string("no overlap: ") + c.name);
  }
  // The same area on different pages is fine.
  GlyphAtlas pages = bigPageAtlas();
  addRect(pages, {0, 0, 10, 10}, 0);
  addRect(pages, {0, 0, 10, 10}, 1);
  addRect(pages, {0, 0, 10, 10}, 2);
  check(validate(pages, options).has_value(), "equal rects on different pages");
  addRect(pages, {5, 5, 10, 10}, 1);
  auto result = validate(pages, options);
  check(hasError(result, FontError::atlas_rect_overlap) &&
            result.error().detail().find("entries[3]") != std::string::npos &&
            result.error().detail().find("entries[1]") != std::string::npos &&
            result.error().detail().find("page 1") != std::string::npos,
        "the overlap message names both entries and the page");
  // A later rect that overlaps an early wide one far away in the sweep.
  GlyphAtlas wide = bigPageAtlas();
  addRect(wide, {0, 0, 64, 2}, 0);
  for (std::uint32_t i = 0; i < 8; ++i)
    addRect(wide, {i * 8U, 2, 8, 8}, 0);
  check(validate(wide, options).has_value(), "a wide strip over a row of blocks");
  addRect(wide, {60, 1, 2, 2}, 0);
  check(hasError(validate(wide, options), FontError::atlas_rect_overlap),
        "overlap with the wide strip");
}

// The sweep agrees with the O(n^2) definition on many small pseudo-random layouts.
void overlapCrossCheck() {
  std::uint32_t state = 12345;
  const auto next = [&state](std::uint32_t bound) {
    state = state * 1664525U + 1013904223U;
    return (state >> 8U) % bound;
  };
  int overlapping = 0;
  int clean = 0;
  for (int trial = 0; trial < 400; ++trial) {
    GlyphAtlas atlas = bigPageAtlas();
    const std::uint32_t count = 2 + next(10);
    for (std::uint32_t i = 0; i < count; ++i) {
      const std::uint32_t w = 1 + next(12);
      const std::uint32_t h = 1 + next(12);
      addRect(atlas, {next(64 - w + 1), next(64 - h + 1), w, h}, next(2));
    }
    bool expected = false;
    for (std::size_t i = 0; i < atlas.entries.size(); ++i)
      for (std::size_t j = i + 1; j < atlas.entries.size(); ++j)
        if (atlas.entries[i].page == atlas.entries[j].page &&
            overlaps(atlas.entries[i].rect, atlas.entries[j].rect))
          expected = true;
    const auto result = validate(atlas, strict());
    const bool actual = hasError(result, FontError::atlas_rect_overlap);
    check(actual == expected, "sweep agrees with brute force in trial " + std::to_string(trial));
    check(actual || result.has_value() || hasError(result, FontError::duplicate_atlas_entry),
          "no other error in trial " + std::to_string(trial));
    (expected ? overlapping : clean) += 1;
  }
  check(overlapping > 50 && clean > 50, "the random layouts cover both outcomes");
}

void largeAtlasSanity() {
  // 20000 non-overlapping 8x8 cells (padded) on one 1600 x 800 page.
  GlyphAtlas atlas;
  atlas.kind = GlyphRasterKind::coverage;
  atlas.page_extent = {1600, 800};
  atlas.entries.reserve(20000);
  for (std::uint32_t i = 0; i < 20000; ++i) {
    const std::uint32_t column = i % 200U;
    const std::uint32_t row = i / 200U;
    GlyphAtlasEntry entry = makeEntry(i, {column * 8U, row * 8U, 8, 8}, 0);
    entry.content = {column * 8U + 1U, row * 8U + 1U, 6, 6};
    atlas.entries.push_back(std::move(entry));
  }
  const auto start = std::chrono::steady_clock::now();
  const auto ok = validate(atlas, strict());
  const auto elapsed = std::chrono::steady_clock::now() - start;
  check(ok.has_value(), "20000 non-overlapping entries are valid");
  check(elapsed < std::chrono::seconds(20), "20000 entries validate well under 20 s (not O(n^2))");
  // One overlap hidden at the very end is found.
  atlas.entries.back().rect.x -= 1;
  atlas.entries.back().content.x -= 1;
  check(hasError(validate(atlas, strict()), FontError::atlas_rect_overlap),
        "an overlap among 20000 entries is found");
}

} // namespace

int main() {
  kindFormatTable();
  errorValuesAppended();
  distanceFieldInfo();
  glyphBitmap();
  rectHelpers();
  uvValues();
  quantisation();
  rasterKey();
  policyAndLimits();
  handWrittenAtlas();
  planWithoutPixels();
  atlasRules();
  entryRules();
  limitRules();
  overlapRules();
  overlapCrossCheck();
  largeAtlasSanity();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph-atlas=PASS\n", test_name);
  return EXIT_SUCCESS;
}
