// #343 parts 1, 3a and 3b: the end-to-end consistency of the CPU distance fields with the FreeType
// coverage bitmap. The outline of a fixture glyph (FontRasterizer::outline) goes through
// generateGlyphField (sdf, r32f, edge_value 0.5) and the result is compared with
// FontRasterizer::rasterize of the same glyph at the same size. CPU-only; the fixture font is built
// in memory (no FreeType in the builder), and this test, like the adapter's public header, does not
// include FreeType.
//
// What is provable. Coverage is the area of the pixel square under the outline. A pixel centre at
// distance |s| from the outline has the whole square (every point within sqrt(2) / 2 = 0.7071 of
// the centre) on one side of the outline when |s| > 0.7071, so its coverage is 0 or 1 and the sign
// of the field tells which. FreeType rounds the outline to 26.6 (1/64 px) and renders with 256
// levels, so the test accepts coverage >= 250 and <= 5 and keeps a margin: it checks the pixels
// with |s| > 0.75. The pixels nearer than that are not asserted (only counted for the report).
//   * A is a pixel-aligned rectangle at 16 px per em (8 x 12 px at integer positions): every pixel
//     is entirely inside or outside, so the binarized field equals the binarized coverage at EVERY
//     pixel, edge pixels included (the test asserts exactly that).
//   * D has quadratic curves: the pixels with |s| > 0.75 agree, and so does the placement: the
//   field
//     bitmap is the coverage bitmap grown by pad_px on every side (same bearings minus the pad).
#include <terreate/adapter/asset_freetype/rasterizer.hpp>
#include <terreate/asset/glyph_field.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <string>

#include "font_fixture_builder.hpp"

namespace {
namespace asset = terreate::asset;
namespace ft = terreate::adapter::asset_freetype;
namespace fx = terreate::tests::fontfixture;

const char *test_name = "adapter.asset_freetype_field";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

struct Pixel {
  std::int32_t x; // outline pixel coordinates: bearing + column
  std::int32_t y;
};

// The coverage of the pixel at `at` (0 outside the coverage bitmap).
int coverageAt(const asset::GlyphBitmap &coverage, Pixel at) {
  const std::int64_t col = std::int64_t{at.x} - coverage.bearing_x_px;
  const std::int64_t row = std::int64_t{at.y} - coverage.bearing_y_px;
  if (col < 0 || row < 0 || col >= coverage.image.extent.width ||
      row >= coverage.image.extent.height)
    return 0;
  const std::size_t index =
      static_cast<std::size_t>(row) * coverage.image.extent.width + static_cast<std::size_t>(col);
  return std::to_integer<int>(coverage.image.data[index]);
}

float fieldAt(const asset::GlyphBitmap &field, std::uint32_t col, std::uint32_t row) {
  const std::size_t index = (std::size_t{row} * field.image.extent.width + col) * sizeof(float);
  float value = 0.0F;
  std::memcpy(&value, field.image.data.data() + index, sizeof(float));
  return value;
}

struct Compared {
  bool ran = false;
  std::size_t clear_pixels = 0;
  std::size_t clear_mismatches = 0;
  std::size_t band_pixels = 0;
  std::size_t band_mismatches = 0;
};

Compared compare(ft::FontRasterizer &rasterizer, std::uint16_t glyph, float em, std::uint32_t pad,
                 const std::string &name) {
  Compared out;
  asset::FontScale scale;
  scale.em_pixels = em;
  const ft::RasterizeOptions raster_options{scale, ft::HintingMode::none,
                                            ft::defaultRasterLimits()};
  const auto raster = rasterizer.rasterize(asset::GlyphId{glyph}, raster_options);
  const auto outline =
      rasterizer.outline(asset::GlyphId{glyph}, ft::OutlineOptions(asset::defaultOutlineLimits()));
  if (!raster.has_value() || !raster->has_value()) {
    check(false, name + ": the glyph rasterizes");
    return out;
  }
  if (!outline.has_value()) {
    check(false, name + ": the glyph has an outline");
    return out;
  }
  const asset::GlyphBitmap &coverage = **raster;

  const asset::FieldRequest request{
      .outline = &*outline,
      .units = rasterizer.face().units,
      .key = asset::GlyphKey{rasterizer.face().id, asset::GlyphId{glyph}},
      .kind = asset::GlyphRasterKind::sdf,
      .em_pixels = em,
      .range_px = 4.0F,
      .pad_px = pad,
      .edge_value = 0.5F,
      .is_signed = true,
      .format = asset::PixelFormat::r32f,
      .flatten_tolerance_px = 0.005F,
      .contour_direction = asset::ContourDirection::outer_area_positive,
      .overlap_policy = asset::OverlapPolicy::reject,
      .limits = asset::defaultFieldLimits(),
      .backend_options = {}};
  const auto result = asset::generateGlyphField(request);
  if (!result.has_value() || !result->bitmap.has_value()) {
    check(false, name + ": the field is generated");
    return out;
  }
  const asset::GlyphBitmap &field = *result->bitmap;
  check(asset::validate(field).has_value(), name + ": the field validates");

  // Placement: the field bitmap is the coverage bitmap grown by the padding on every side.
  const auto grown = [&](std::int32_t value, std::int32_t sign) {
    return value + sign * static_cast<std::int32_t>(pad);
  };
  check(field.bearing_x_px == grown(coverage.bearing_x_px, -1) &&
            field.bearing_y_px == grown(coverage.bearing_y_px, -1) &&
            field.image.extent.width == coverage.image.extent.width + 2 * pad &&
            field.image.extent.height == coverage.image.extent.height + 2 * pad,
        name + ": the field has the coverage placement plus the padding");

  out.ran = true;
  for (std::uint32_t row = 0; row < field.image.extent.height; ++row) {
    for (std::uint32_t col = 0; col < field.image.extent.width; ++col) {
      const double s = (static_cast<double>(fieldAt(field, col, row)) - 0.5) * 2.0 * 4.0;
      const Pixel at{field.bearing_x_px + static_cast<std::int32_t>(col),
                     field.bearing_y_px + static_cast<std::int32_t>(row)};
      const int cover = coverageAt(coverage, at);
      if (std::fabs(s) > 0.75) {
        ++out.clear_pixels;
        const bool agree = s > 0.0 ? cover >= 250 : cover <= 5;
        if (!agree)
          ++out.clear_mismatches;
      } else {
        ++out.band_pixels;
        // The binarization at the edge: inside when the value is above edge_value and coverage
        // above one half. Not asserted for curves; counted.
        if ((s > 0.0) != (cover >= 128))
          ++out.band_mismatches;
      }
    }
  }
  return out;
}

void glyphA(ft::FontRasterizer &rasterizer) {
  for (const std::uint32_t pad : {0U, 2U}) {
    const Compared c = compare(rasterizer, fx::glyph_a, 16.0F, pad, "A at 16 px");
    if (!c.ran)
      continue;
    check(c.clear_mismatches == 0, "A: every pixel with |s| > 0.75 agrees with the coverage");
    // The rectangle is pixel aligned: no pixel centre is within 0.75 of the outline except the
    // ones 0.5 away, and those are entirely inside or outside, so the binarization is exact.
    check(
        c.band_mismatches == 0,
        "A: pixel-aligned geometry, the binarized field equals the binarized coverage everywhere");
    check(c.clear_pixels + c.band_pixels > 0 && c.band_pixels > 0,
          "A: the edge pixels were compared");
  }
}

void glyphD(ft::FontRasterizer &rasterizer) {
  for (const float em : {16.0F, 32.0F, 13.5F}) {
    const Compared c = compare(rasterizer, fx::glyph_d, em, 2,
                               "D at " + std::to_string(static_cast<int>(em)) + " px");
    if (!c.ran)
      continue;
    check(c.clear_mismatches == 0,
          "D: every pixel with |s| > 0.75 agrees with the coverage (curves included)");
    // Informative: the band pixels are the anti-aliased edge; require that the field and the
    // coverage rarely disagree on which side of one half they are. The curve's coverage differs
    // from the centre test by area, so allow a small fraction.
    check(c.band_mismatches * 10 <= c.band_pixels,
          "D: at most a tenth of the edge-band pixels binarize differently");
    std::printf("%s: D %.1f px: %zu clear pixels, %zu band pixels, %zu band mismatches\n",
                test_name, static_cast<double>(em), c.clear_pixels, c.band_pixels,
                c.band_mismatches);
  }
}

// The multi-channel field (mtsdf, rgba32f) of the same glyph against the FreeType coverage: the
// binarised median of the RGB channels (above edge_value) must agree with the binarised coverage
// (>= 128) everywhere except within 1 px of the boundary (the alpha is the true signed distance),
// and at most 2% of the pixels may disagree at all.
struct MultiCompared {
  bool ran = false;
  std::size_t pixels = 0;
  std::size_t mismatches = 0;
  std::size_t far_mismatches = 0; // mismatches more than 1 px from the boundary
  double farthest = 0.0;
};

float channelAt(const asset::GlyphBitmap &field, std::uint32_t col, std::uint32_t row,
                std::size_t channel) {
  const std::size_t index =
      ((std::size_t{row} * field.image.extent.width + col) * 4 + channel) * sizeof(float);
  float value = 0.0F;
  std::memcpy(&value, field.image.data.data() + index, sizeof(float));
  return value;
}

MultiCompared compareMulti(ft::FontRasterizer &rasterizer, std::uint16_t glyph, float em,
                           asset::ErrorCorrection correction, const std::string &name) {
  MultiCompared out;
  asset::FontScale scale;
  scale.em_pixels = em;
  const ft::RasterizeOptions raster_options{scale, ft::HintingMode::none,
                                            ft::defaultRasterLimits()};
  const auto raster = rasterizer.rasterize(asset::GlyphId{glyph}, raster_options);
  const auto outline =
      rasterizer.outline(asset::GlyphId{glyph}, ft::OutlineOptions(asset::defaultOutlineLimits()));
  if (!raster.has_value() || !raster->has_value() || !outline.has_value()) {
    check(false, name + ": the glyph rasterizes and has an outline");
    return out;
  }
  const asset::GlyphBitmap &coverage = **raster;
  const asset::FieldRequest request{
      .outline = &*outline,
      .units = rasterizer.face().units,
      .key = asset::GlyphKey{rasterizer.face().id, asset::GlyphId{glyph}},
      .kind = asset::GlyphRasterKind::mtsdf,
      .em_pixels = em,
      .range_px = 4.0F,
      .pad_px = 2,
      .edge_value = 0.5F,
      .is_signed = true,
      .format = asset::PixelFormat::rgba32f,
      .flatten_tolerance_px = 0.005F,
      .contour_direction = asset::ContourDirection::outer_area_positive,
      .overlap_policy = asset::OverlapPolicy::reject,
      .limits = asset::defaultFieldLimits(),
      .backend_options = {},
      .corner_turn_rad = 0.1416F, // msdfgen's 3.0 rad interior angle
      .edge_coloring = asset::EdgeColoring::simple,
      .edge_color_seed = 0,
      .error_correction = correction};
  const auto result = asset::generateGlyphField(request);
  if (!result.has_value() || !result->bitmap.has_value()) {
    check(false, name + ": the multi-channel field is generated");
    return out;
  }
  const asset::GlyphBitmap &field = *result->bitmap;
  check(field.kind == asset::GlyphRasterKind::mtsdf && asset::validate(field).has_value(),
        name + ": an mtsdf bitmap that validates");
  out.ran = true;
  for (std::uint32_t row = 0; row < field.image.extent.height; ++row) {
    for (std::uint32_t col = 0; col < field.image.extent.width; ++col) {
      const float r = channelAt(field, col, row, 0);
      const float g = channelAt(field, col, row, 1);
      const float b = channelAt(field, col, row, 2);
      const float median = std::max(std::min(r, g), std::min(std::max(r, g), b));
      const double s = (static_cast<double>(channelAt(field, col, row, 3)) - 0.5) * 2.0 * 4.0;
      const Pixel at{field.bearing_x_px + static_cast<std::int32_t>(col),
                     field.bearing_y_px + static_cast<std::int32_t>(row)};
      const bool inside_field = median > 0.5F;
      const bool inside_coverage = coverageAt(coverage, at) >= 128;
      ++out.pixels;
      if (inside_field != inside_coverage) {
        ++out.mismatches;
        out.farthest = std::max(out.farthest, std::fabs(s));
        if (std::fabs(s) > 1.0)
          ++out.far_mismatches;
      }
    }
  }
  return out;
}

void multiChannel(ft::FontRasterizer &rasterizer) {
  std::map<std::string, std::size_t> none_mismatches;
  struct Mode {
    asset::ErrorCorrection correction;
    const char *label;
  };
  for (const Mode mode :
       {Mode{asset::ErrorCorrection::none, "none"},
        Mode{asset::ErrorCorrection::sign_fallback, "sign_fallback"},
        Mode{asset::ErrorCorrection::interpolation_clash, "interpolation_clash"}}) {
    for (const std::uint16_t glyph : {fx::glyph_a, fx::glyph_d}) {
      const std::string letter = glyph == fx::glyph_a ? "A" : "D";
      for (const float em : {16.0F, 32.0F, 13.5F}) {
        const std::string name = std::string("msdf ") + mode.label + " " + letter + " at " +
                                 std::to_string(static_cast<int>(em)) +
                                 (em != std::floor(em) ? ".5" : "") + " px";
        const MultiCompared c = compareMulti(rasterizer, glyph, em, mode.correction, name);
        if (!c.ran)
          continue;
        check(c.far_mismatches == 0, name + ": every mismatch is within 1 px of the boundary");
        check(c.mismatches * 50 <= c.pixels, name + ": at most 2% of the pixels disagree");
        const std::string key = letter + std::to_string(em);
        if (mode.correction == asset::ErrorCorrection::none)
          none_mismatches[key] = c.mismatches;
        else
          check(c.mismatches <= none_mismatches[key], name + ": no more mismatches than none");
        if (glyph == fx::glyph_a && em == 16.0F)
          check(c.mismatches == 0,
                name + ": A is pixel aligned: the binarised median equals the coverage");
        std::printf("%s: %s: %zu of %zu pixels disagree, farthest %.3f px from the boundary\n",
                    test_name, name.c_str(), c.mismatches, c.pixels, c.farthest);
      }
    }
  }
}

} // namespace

int main() {
  const fx::Bytes font = fx::build();
  asset::FontSource source;
  source.identity = asset::makeSourceIdentity("fixture.ttf");
  source.bytes = fx::view(font);
  ft::FontOpenOptions options;
  options.id = asset::FontId{7};
  auto opened = ft::FontRasterizer::open(source, options);
  if (!opened.has_value()) {
    std::fprintf(stderr, "%s: assertion=FAIL: the fixture does not open\n", test_name);
    return EXIT_FAILURE;
  }
  glyphA(*opened);
  glyphD(*opened);
  multiChannel(*opened);
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: field=PASS\n", test_name);
  return EXIT_SUCCESS;
}
