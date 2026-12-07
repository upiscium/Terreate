// #344 part 1: the CPU glyph quad data of the Asset-Graphics Integration (GlyphIndex,
// GlyphInstance, buildGlyphInstances, screenPxRange). Nothing here creates a Vulkan instance or a
// device, and no font file is read: the atlases are packed by asset::packAtlas from hand-made
// bitmaps, and every expected number is computed by hand from the rules documented in
// glyph_index.hpp (the pen origin is on the baseline, y grows down, the quad is the entry's content
// rectangle placed by the bearings, scaled by k about the pen origin).
#include <terreate/integration/asset_graphics/glyph_index.hpp>

#include <terreate/asset/glyph_pack.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;

const char *test_name = "integration.asset_graphics.glyph_instances";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

static_assert(std::is_error_code_enum_v<ag::GlyphInstanceError>);
static_assert(sizeof(ag::GlyphInstance) == 40);
static_assert(offsetof(ag::GlyphInstance, position) == 0);
static_assert(offsetof(ag::GlyphInstance, size) == 8);
static_assert(offsetof(ag::GlyphInstance, uv) == 16);
static_assert(offsetof(ag::GlyphInstance, color) == 32);
static_assert(offsetof(ag::GlyphInstance, page) == 36);
static_assert(std::is_trivially_copyable_v<ag::GlyphInstance>);
static_assert(std::is_standard_layout_v<ag::GlyphInstance>);
static_assert(!std::is_default_constructible_v<ag::GlyphQuadOptions>);

// ---------------------------------------------------------------------------------------------
// Fixtures

constexpr std::uint32_t kEm16 = 1024; // 16 px per em in 26.6
constexpr std::uint32_t kEm32 = 2048;

const asset::DistanceFieldInfo kField{
    .range_px = 4.0F, .em_pixels = 16.0F, .is_signed = true, .edge_value = 0.5F, .pad_px = 1};

asset::GlyphKey keyOf(std::uint32_t glyph, std::uint32_t font = 1) {
  return asset::GlyphKey{asset::FontId{font}, asset::GlyphId{glyph}};
}

struct Spec {
  std::uint32_t glyph;
  std::uint32_t width;
  std::uint32_t height;
  std::int32_t bearing_x;
  std::int32_t bearing_y;
  std::uint32_t em_q6;
};

struct Packed {
  std::vector<asset::GlyphBitmap> bitmaps;
  std::vector<asset::RasterKey> rasters;
};

asset::PixelFormat formatOf(asset::GlyphRasterKind kind) {
  return kind == asset::GlyphRasterKind::msdf ? asset::PixelFormat::rgb8 : asset::PixelFormat::r8;
}

Packed makeGlyphs(std::span<const Spec> specs, asset::GlyphRasterKind kind) {
  Packed packed;
  for (const Spec &spec : specs) {
    asset::GlyphBitmap bitmap;
    bitmap.key = keyOf(spec.glyph);
    bitmap.kind = kind;
    bitmap.image.format = formatOf(kind);
    bitmap.image.interpretation = asset::ColorInterpretation::linear;
    bitmap.image.alpha = asset::AlphaMode::none;
    bitmap.image.extent = asset::ImageExtent{spec.width, spec.height, 1};
    bitmap.bearing_x_px = spec.bearing_x;
    bitmap.bearing_y_px = spec.bearing_y;
    if (asset::isDistanceFieldKind(kind))
      bitmap.df = kField;
    const auto layout = asset::packedLayout(bitmap.image.format, bitmap.image.extent, 1, 1);
    if (!layout) {
      check(false, "packedLayout of a fixture failed");
      continue;
    }
    bitmap.image.subresources = layout->subresources;
    bitmap.image.data.assign(layout->byte_size, std::byte{0x80});
    packed.rasters.push_back(asset::RasterKey{bitmap.key, kind, spec.em_q6});
    packed.bitmaps.push_back(std::move(bitmap));
  }
  return packed;
}

struct AtlasSpec {
  std::uint32_t page = 64;
  std::uint32_t padding = 1;
  asset::GlyphRasterKind kind = asset::GlyphRasterKind::coverage;
};

asset::GlyphAtlas packOf(std::span<const Spec> specs, const AtlasSpec &atlas_spec) {
  const Packed packed = makeGlyphs(specs, atlas_spec.kind);
  std::optional<asset::DistanceFieldInfo> field;
  if (asset::isDistanceFieldKind(atlas_spec.kind))
    field = kField;
  const asset::AtlasPackPolicy policy{.padding_px = atlas_spec.padding,
                                      .allow_rotate = false,
                                      .page_extent = {atlas_spec.page, atlas_spec.page},
                                      .max_pages = 8};
  const asset::PackOptions options{policy,
                                   asset::defaultAtlasLimits(),
                                   asset::PackAlgorithm::shelf,
                                   asset::PadFill::replicate_edge,
                                   atlas_spec.kind,
                                   field};
  auto atlas = asset::packAtlas(packed.bitmaps, packed.rasters, options);
  if (!atlas) {
    check(false, "packAtlas of a fixture failed: " + atlas.error().detail());
    return {};
  }
  return std::move(*atlas);
}

// Glyph 0 is .notdef, 2 is "A", 3 is "B". Bearings: A sits above the baseline (y up is negative),
// B below it.
constexpr std::array<Spec, 3> kCoverageSpecs{
    {{0, 5, 7, 0, -7, kEm16}, {2, 8, 12, 1, -12, kEm16}, {3, 6, 4, -2, 3, kEm16}}};
constexpr std::array<Spec, 2> kNoNotdefSpecs{{{2, 8, 12, 1, -12, kEm16}, {3, 6, 4, -2, 3, kEm16}}};
// The field bitmap includes its pad_px = 1 border: 10 x 14 with the bearing of the padded bitmap.
constexpr std::array<Spec, 2> kFieldSpecs{{{0, 9, 9, 0, -8, kEm16}, {2, 10, 14, 0, -13, kEm16}}};

ag::GlyphQuadOptions optionsOf(ag::MissingGlyphPolicy missing, ag::CoverageScalePolicy scale,
                               bool snap = false, std::span<const asset::GlyphKey> blank = {}) {
  return ag::GlyphQuadOptions{missing, scale, snap, blank};
}

ag::GlyphIndex indexOf(const asset::GlyphAtlas &atlas, float inset = 0.0F) {
  auto index = ag::GlyphIndex::build(atlas, inset);
  if (!index) {
    check(false, "GlyphIndex::build failed: " + index.error().detail());
    return {};
  }
  return std::move(*index);
}

ag::GlyphPlacement placeOf(asset::GlyphKey glyph, std::array<float, 2> pen, float em) {
  ag::GlyphPlacement placement;
  placement.glyph = glyph;
  placement.x = pen[0];
  placement.y = pen[1];
  placement.em_pixels = em;
  return placement;
}

bool near(float a, float b) { return a == b; } // the chosen numbers are exact in binary

bool sameInstances(std::span<const ag::GlyphInstance> a, std::span<const ag::GlyphInstance> b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].position != b[i].position || a[i].size != b[i].size || a[i].uv != b[i].uv ||
        a[i].color != b[i].color || a[i].page != b[i].page)
      return false;
  }
  return true;
}

bool instanceIs(const ag::GlyphInstance &instance, std::array<float, 2> position,
                std::array<float, 2> size) {
  return near(instance.position[0], position[0]) && near(instance.position[1], position[1]) &&
         near(instance.size[0], size[0]) && near(instance.size[1], size[1]);
}

template <typename T> T enumFromByte(std::uint8_t raw) {
  T value{};
  static_assert(sizeof(T) == 1);
  std::memcpy(&value, &raw, 1);
  return value;
}

// ---------------------------------------------------------------------------------------------
// GlyphIndex

void indexTests() {
  const asset::GlyphAtlas atlas = packOf(kCoverageSpecs, {});
  ag::GlyphIndex index = indexOf(atlas);
  check(index.size() == 3, "the index holds the three glyphs");
  check(index.kind() == asset::GlyphRasterKind::coverage, "kind propagates");
  check(!index.df().has_value(), "coverage has no df");
  check(index.bakeEmQ6() == std::optional<std::uint32_t>{kEm16}, "one coverage size is the bake");
  check(index.pageCount() == 1, "one page is used");
  check(index.pageExtent() == asset::AtlasExtent{64, 64}, "the page extent propagates");

  const asset::RasterKey a{keyOf(2), asset::GlyphRasterKind::coverage, kEm16};
  const ag::GlyphQuadInfo *info = index.find(a);
  const asset::GlyphAtlasEntry *entry = atlas.find(a);
  if (check(info != nullptr && entry != nullptr, "A is found in the index and the atlas")) {
    const auto uv = asset::uvFromRect(entry->content, atlas.page_extent, 0.0F);
    check(uv.has_value() && info->u0 == uv->u0 && info->v0 == uv->v0 && info->u1 == uv->u1 &&
              info->v1 == uv->v1,
          "the uv is uvFromRect of the CONTENT rectangle");
    check(info->bearing_x == 1 && info->bearing_y == -12 && info->w == 8 && info->h == 12 &&
              info->page == entry->page,
          "bearings, content size and page are the entry's");
  }
  // Misses: another glyph, another size, another kind, another font.
  check(index.find({keyOf(9), asset::GlyphRasterKind::coverage, kEm16}) == nullptr,
        "an unknown glyph is not found");
  check(index.find({keyOf(2), asset::GlyphRasterKind::coverage, kEm32}) == nullptr,
        "another size is not found");
  check(index.find({keyOf(2), asset::GlyphRasterKind::sdf, kEm16}) == nullptr,
        "another kind is not found");
  check(index.find({keyOf(2, 2), asset::GlyphRasterKind::coverage, kEm16}) == nullptr,
        "another font is not found");

  // The index owns its data: the atlas can go away, and a copy works.
  ag::GlyphIndex copy = index;
  const ag::GlyphIndex moved = std::move(copy);
  check(moved.find(a) != nullptr && moved.size() == 3, "a copy finds the glyph");
  const ag::GlyphIndex empty;
  check(empty.find(a) == nullptr && empty.size() == 0, "a default index is empty");

  // An inset is applied to the uv only.
  const ag::GlyphIndex inset = indexOf(atlas, 0.5F);
  const ag::GlyphQuadInfo *inset_info = inset.find(a);
  const auto inset_uv = asset::uvFromRect(entry->content, atlas.page_extent, 0.5F);
  check(inset_info != nullptr && inset_uv.has_value() && inset_info->u0 == inset_uv->u0 &&
            inset_info->v1 == inset_uv->v1 && inset_info->w == 8,
        "the inset changes the uv, not the size");
  check(hasError(ag::GlyphIndex::build(atlas, -1.0F), asset::FontError::invalid_scale),
        "a negative inset is the uvFromRect error");

  // Several sizes: no single bake size.
  const std::array<Spec, 2> sizes{{{2, 8, 12, 1, -12, kEm16}, {2, 16, 24, 2, -24, kEm32}}};
  const asset::GlyphAtlas multi = packOf(sizes, {});
  check(!indexOf(multi).bakeEmQ6().has_value(), "two sizes have no single bake size");
}

void indexErrorTests() {
  asset::GlyphAtlas empty;
  empty.page_extent = {16, 16};
  check(hasError(ag::GlyphIndex::build(empty, 0.0F), ag::GlyphInstanceError::empty_atlas),
        "an atlas without entries is empty_atlas");
  asset::GlyphAtlas invalid;
  check(hasError(ag::GlyphIndex::build(invalid, 0.0F), asset::FontError::invalid_atlas_page),
        "an invalid atlas is its validation error");

  asset::GlyphAtlas duplicated = packOf(kNoNotdefSpecs, {});
  if (duplicated.entries.size() == 2) {
    duplicated.entries.push_back(duplicated.entries.front());
    check(
        hasError(ag::GlyphIndex::build(duplicated, 0.0F), asset::FontError::duplicate_atlas_entry),
        "a duplicate entry cannot be indexed");
  }

  // A plan without pixel pages is accepted.
  asset::GlyphAtlas plan = packOf(kNoNotdefSpecs, {});
  plan.pages.clear();
  check(ag::GlyphIndex::build(plan, 0.0F).has_value(), "an atlas without pixels is indexable");

  // Limits: an atlas above the default page size needs the overload.
  const asset::GlyphAtlas big = packOf(kNoNotdefSpecs, {.page = 32, .padding = 0});
  asset::GlyphAtlas large = big;
  large.page_extent = {20000, 20000};
  large.pages.clear();
  check(hasError(ag::GlyphIndex::build(large, 0.0F), asset::FontError::invalid_atlas_page),
        "a page above the default limit is refused");
  asset::AtlasLimits limits = asset::defaultAtlasLimits();
  limits.max_page_dimension = 32768;
  check(ag::GlyphIndex::build(large, 0.0F, limits).has_value(),
        "the limits overload accepts a larger page");

  const asset::GlyphAtlas sdf =
      packOf(kFieldSpecs, {.page = 64, .padding = 1, .kind = asset::GlyphRasterKind::sdf});
  const ag::GlyphIndex field_index = indexOf(sdf);
  check(field_index.kind() == asset::GlyphRasterKind::sdf && field_index.df() == kField &&
            field_index.bakeEmQ6() == std::optional<std::uint32_t>{kEm16},
        "sdf kind, df and the bake size propagate");
}

// ---------------------------------------------------------------------------------------------
// Quad maths

void coverageQuadTests() {
  const asset::GlyphAtlas atlas = packOf(kCoverageSpecs, {});
  const ag::GlyphIndex index = indexOf(atlas);
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  const asset::RasterKey a{keyOf(2), asset::GlyphRasterKind::coverage, kEm16};
  const asset::GlyphAtlasEntry *entry = atlas.find(a);
  const auto uv = asset::uvFromRect(entry->content, atlas.page_extent, 0.0F);

  // k = 1: position = pen + bearings, size = the content.
  {
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 2> placements{placeOf(keyOf(2), {10.25F, 20.5F}, 16.0F),
                                                       placeOf(keyOf(3), {10.25F, 20.5F}, 16.0F)};
    const auto report = ag::buildGlyphInstances(index, placements, exact, out);
    if (check(report.has_value() && out.size() == 2, "two glyphs are built")) {
      check(report->emitted == 2 && report->skipped_blank == 0 && report->skipped_missing == 0 &&
                report->notdef_substituted == 0,
            "the report counts two emitted");
      // A: (10.25 + 1, 20.5 - 12) = (11.25, 8.5); B: (10.25 - 2, 20.5 + 3) = (8.25, 23.5)
      check(instanceIs(out[0], {11.25F, 8.5F}, {8.0F, 12.0F}), "A quad at k = 1");
      check(instanceIs(out[1], {8.25F, 23.5F}, {6.0F, 4.0F}),
            "B quad at k = 1 (below the baseline)");
      check(uv.has_value() && out[0].uv[0] == uv->u0 && out[0].uv[1] == uv->v0 &&
                out[0].uv[2] == uv->u1 && out[0].uv[3] == uv->v1,
            "the instance uv is uvFromRect of the content");
      check(out[0].page == entry->page, "the page is the entry's");
      check(out[0].color == std::array<std::uint8_t, 4>{255, 255, 255, 255},
            "the default colour is passed through");
    }
  }
  // The colour is passed through unconverted.
  {
    std::vector<ag::GlyphInstance> out;
    ag::GlyphPlacement placement = placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F);
    placement.color = {1, 2, 3, 4};
    const std::array<ag::GlyphPlacement, 1> placements{placement};
    check(ag::buildGlyphInstances(index, placements, exact, out).has_value() && out.size() == 1 &&
              out[0].color == std::array<std::uint8_t, 4>{1, 2, 3, 4},
          "the colour is unconverted");
  }
  // pixel_snap rounds the position half up and never the size.
  {
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 1> placements{placeOf(keyOf(2), {10.25F, 20.5F}, 16.0F)};
    const auto snapped =
        optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact, true);
    check(ag::buildGlyphInstances(index, placements, snapped, out).has_value() && out.size() == 1,
          "a snapped glyph is built");
    // (11.25, 8.5) snaps to (11, 9)
    check(out.size() == 1 && instanceIs(out[0], {11.0F, 9.0F}, {8.0F, 12.0F}),
          "pixel_snap rounds half up");
  }
  // Exact: another draw size has no entry; the glyph is missing.
  {
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 1> placements{placeOf(keyOf(2), {0.0F, 0.0F}, 32.0F)};
    check(hasError(ag::buildGlyphInstances(index, placements, exact, out),
                   ag::GlyphInstanceError::missing_glyph) &&
              out.empty(),
          "exact: another size is a missing glyph");
  }
  // Scale: k = em / raster em, about the pen origin.
  {
    const auto scaled = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::scale);
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 3> placements{placeOf(keyOf(2), {10.25F, 20.5F}, 32.0F),
                                                       placeOf(keyOf(2), {10.25F, 20.5F}, 8.0F),
                                                       placeOf(keyOf(3), {10.25F, 20.5F}, 32.0F)};
    check(ag::buildGlyphInstances(index, placements, scaled, out).has_value() && out.size() == 3,
          "scaled glyphs are built");
    if (out.size() == 3) {
      // k = 2: (10.25 + 2, 20.5 - 24) = (12.25, -3.5), size (16, 24)
      check(instanceIs(out[0], {12.25F, -3.5F}, {16.0F, 24.0F}), "A at k = 2");
      // k = 0.5: (10.25 + 0.5, 20.5 - 6) = (10.75, 14.5), size (4, 6)
      check(instanceIs(out[1], {10.75F, 14.5F}, {4.0F, 6.0F}), "A at k = 0.5");
      // B at k = 2: (10.25 - 4, 20.5 + 6) = (6.25, 26.5), size (12, 8)
      check(instanceIs(out[2], {6.25F, 26.5F}, {12.0F, 8.0F}), "B at k = 2");
    }
  }
  // Scale needs one raster size.
  {
    const std::array<Spec, 2> sizes{{{2, 8, 12, 1, -12, kEm16}, {2, 16, 24, 2, -24, kEm32}}};
    const ag::GlyphIndex multi = indexOf(packOf(sizes, {}));
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 1> placements{placeOf(keyOf(2), {0.0F, 0.0F}, 32.0F)};
    check(
        hasError(ag::buildGlyphInstances(
                     multi, placements,
                     optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::scale), out),
                 ag::GlyphInstanceError::invalid_options),
        "scale with two sizes is invalid_options");
    // exact finds the 32 px entry of the same atlas: k = 1 at its own size.
    check(ag::buildGlyphInstances(multi, placements, exact, out).has_value() && out.size() == 1 &&
              instanceIs(out[0], {2.0F, -24.0F}, {16.0F, 24.0F}),
          "exact picks the entry of the draw size");
  }
}

void fieldQuadTests() {
  const asset::GlyphAtlas atlas =
      packOf(kFieldSpecs, {.page = 64, .padding = 1, .kind = asset::GlyphRasterKind::sdf});
  const ag::GlyphIndex index = indexOf(atlas);
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  std::vector<ag::GlyphInstance> out;
  // A (10 x 14 bitmap, bearing (0, -13)), pen (3.5, 40) at 16 / 32 / 8 / 24 px per em:
  // k = 1: (3.5, 27) size (10, 14); k = 2: (3.5, 14) size (20, 28); k = 0.5: (3.5, 33.5) size
  // (5, 7); k = 1.5: (3.5, 20.5) size (15, 21).
  const std::array<ag::GlyphPlacement, 4> placements{
      placeOf(keyOf(2), {3.5F, 40.0F}, 16.0F), placeOf(keyOf(2), {3.5F, 40.0F}, 32.0F),
      placeOf(keyOf(2), {3.5F, 40.0F}, 8.0F), placeOf(keyOf(2), {3.5F, 40.0F}, 24.0F)};
  check(ag::buildGlyphInstances(index, placements, exact, out).has_value() && out.size() == 4,
        "a field is drawn at four sizes from one entry");
  if (out.size() == 4) {
    check(instanceIs(out[0], {3.5F, 27.0F}, {10.0F, 14.0F}), "field at k = 1");
    check(instanceIs(out[1], {3.5F, 14.0F}, {20.0F, 28.0F}), "field at k = 2");
    check(instanceIs(out[2], {3.5F, 33.5F}, {5.0F, 7.0F}), "field at k = 0.5");
    check(instanceIs(out[3], {3.5F, 20.5F}, {15.0F, 21.0F}), "field at k = 1.5");
    check(out[0].uv == out[1].uv && out[1].uv == out[3].uv, "the uv does not depend on the size");
  }
  // The scale policy does not matter for a field.
  std::vector<ag::GlyphInstance> again;
  check(ag::buildGlyphInstances(
            index, placements,
            optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::scale), again)
                .has_value() &&
            again.size() == out.size() && sameInstances(again, out),
        "the coverage scale policy does not change a field");

  // msdf is a distance-field kind too.
  const asset::GlyphAtlas msdf =
      packOf(kFieldSpecs, {.page = 64, .padding = 1, .kind = asset::GlyphRasterKind::msdf});
  const ag::GlyphIndex msdf_index = indexOf(msdf);
  std::vector<ag::GlyphInstance> multi;
  check(ag::buildGlyphInstances(msdf_index, std::span(placements).subspan(1, 1), exact, multi)
                .has_value() &&
            multi.size() == 1 && instanceIs(multi[0], {3.5F, 14.0F}, {20.0F, 28.0F}),
        "an msdf atlas is drawn at any size");

  // A position that does not fit a float is size_overflow, and `out` is unchanged.
  const std::array<Spec, 1> far_specs{{{2, 10, 14, 8, -13, kEm16}}};
  const ag::GlyphIndex far =
      indexOf(packOf(far_specs, {.page = 64, .padding = 1, .kind = asset::GlyphRasterKind::sdf}));
  const std::array<ag::GlyphPlacement, 1> huge{placeOf(keyOf(2), {3.0e38F, 0.0F}, 3.2e38F)};
  std::vector<ag::GlyphInstance> untouched;
  check(hasError(ag::buildGlyphInstances(far, huge, exact, untouched),
                 ag::GlyphInstanceError::size_overflow) &&
            untouched.empty(),
        "a quad beyond the float range is size_overflow");
}

// ---------------------------------------------------------------------------------------------
// Missing glyphs, blank glyphs, placements, append

void missingTests() {
  const asset::GlyphAtlas atlas = packOf(kCoverageSpecs, {});
  const ag::GlyphIndex index = indexOf(atlas);
  const asset::GlyphAtlas bare_atlas = packOf(kNoNotdefSpecs, {});
  const ag::GlyphIndex bare = indexOf(bare_atlas);
  const std::array<ag::GlyphPlacement, 3> placements{placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F),
                                                     placeOf(keyOf(99), {0.0F, 0.0F}, 16.0F),
                                                     placeOf(keyOf(3), {0.0F, 0.0F}, 16.0F)};
  const auto exact = [](ag::MissingGlyphPolicy policy,
                        std::span<const asset::GlyphKey> blank = {}) {
    return optionsOf(policy, ag::CoverageScalePolicy::exact, false, blank);
  };

  {
    std::vector<ag::GlyphInstance> out;
    const auto result =
        ag::buildGlyphInstances(index, placements, exact(ag::MissingGlyphPolicy::error), out);
    check(hasError(result, ag::GlyphInstanceError::missing_glyph) && out.empty(),
          "error: the build fails and appends nothing");
    check(!result && result.error().detail().find("glyph 99") != std::string::npos &&
              result.error().detail().find("placement 1") != std::string::npos,
          "error: the detail names the first missing glyph and the placement");
  }
  {
    std::vector<ag::GlyphInstance> out;
    const auto result =
        ag::buildGlyphInstances(index, placements, exact(ag::MissingGlyphPolicy::skip), out);
    check(result.has_value() && out.size() == 2 && result->emitted == 2 &&
              result->skipped_missing == 1 && result->notdef_substituted == 0,
          "skip: the glyph is counted and left out");
  }
  {
    std::vector<ag::GlyphInstance> out;
    const auto result =
        ag::buildGlyphInstances(index, placements, exact(ag::MissingGlyphPolicy::use_notdef), out);
    check(result.has_value() && out.size() == 3 && result->emitted == 3 &&
              result->notdef_substituted == 1,
          "use_notdef: .notdef is drawn in place");
    // .notdef is 5 x 7 with bearing (0, -7): the second instance is its quad at the pen origin.
    check(out.size() == 3 && instanceIs(out[1], {0.0F, -7.0F}, {5.0F, 7.0F}),
          "use_notdef: the quad is that of .notdef");
  }
  {
    std::vector<ag::GlyphInstance> out;
    check(hasError(ag::buildGlyphInstances(bare, placements,
                                           exact(ag::MissingGlyphPolicy::use_notdef), out),
                   ag::GlyphInstanceError::missing_glyph) &&
              out.empty(),
          "use_notdef without .notdef is an error");
  }
  {
    // .notdef of ANOTHER font is not a substitute.
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 1> other{placeOf(keyOf(99, 2), {0.0F, 0.0F}, 16.0F)};
    check(hasError(
              ag::buildGlyphInstances(index, other, exact(ag::MissingGlyphPolicy::use_notdef), out),
              ag::GlyphInstanceError::missing_glyph),
          "use_notdef looks in the same font only");
  }
  // Blank glyphs are legal to be absent whatever the policy; another font's key does not count.
  {
    const std::array<asset::GlyphKey, 2> blank{keyOf(99), keyOf(7, 2)};
    std::vector<ag::GlyphInstance> out;
    const auto result = ag::buildGlyphInstances(index, placements,
                                                exact(ag::MissingGlyphPolicy::error, blank), out);
    check(result.has_value() && out.size() == 2 && result->skipped_blank == 1 &&
              result->skipped_missing == 0 && result->emitted == 2,
          "a blank glyph is skipped and counted, with the error policy");
    std::vector<ag::GlyphInstance> notdef_out;
    const auto with_notdef = ag::buildGlyphInstances(
        index, placements, exact(ag::MissingGlyphPolicy::use_notdef, blank), notdef_out);
    check(with_notdef.has_value() && notdef_out.size() == 2 && with_notdef->notdef_substituted == 0,
          "a blank glyph is not replaced by .notdef");
    const std::array<ag::GlyphPlacement, 1> wrong_font{placeOf(keyOf(99, 3), {0.0F, 0.0F}, 16.0F)};
    check(hasError(ag::buildGlyphInstances(index, wrong_font,
                                           exact(ag::MissingGlyphPolicy::error, blank), out),
                   ag::GlyphInstanceError::missing_glyph),
          "a blank key of another font does not match");
    // A blank glyph that is in the index is drawn.
    const std::array<asset::GlyphKey, 1> present{keyOf(2)};
    std::vector<ag::GlyphInstance> drawn;
    const std::array<ag::GlyphPlacement, 1> a_only{placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F)};
    const auto drawn_report = ag::buildGlyphInstances(
        index, a_only, exact(ag::MissingGlyphPolicy::error, present), drawn);
    check(drawn_report.has_value() && drawn.size() == 1 && drawn_report->skipped_blank == 0,
          "a blank key that has an entry is drawn");
  }
}

void placementTests() {
  const asset::GlyphAtlas atlas = packOf(kCoverageSpecs, {});
  const ag::GlyphIndex index = indexOf(atlas);
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  constexpr float inf = std::numeric_limits<float>::infinity();
  struct Case {
    ag::GlyphPlacement placement;
    ag::GlyphInstanceError error;
    const char *name;
  };
  const std::array<Case, 10> cases{{
      {placeOf(keyOf(2), {nan, 0.0F}, 16.0F), ag::GlyphInstanceError::invalid_placement, "x NaN"},
      {placeOf(keyOf(2), {inf, 0.0F}, 16.0F), ag::GlyphInstanceError::invalid_placement, "x inf"},
      {placeOf(keyOf(2), {0.0F, nan}, 16.0F), ag::GlyphInstanceError::invalid_placement, "y NaN"},
      {placeOf(keyOf(2), {0.0F, -inf}, 16.0F), ag::GlyphInstanceError::invalid_placement, "y -inf"},
      {placeOf(keyOf(2), {0.0F, 0.0F}, nan), ag::GlyphInstanceError::invalid_placement, "em NaN"},
      {placeOf(keyOf(2), {0.0F, 0.0F}, inf), ag::GlyphInstanceError::invalid_placement, "em inf"},
      {placeOf(keyOf(2), {0.0F, 0.0F}, 0.0F), ag::GlyphInstanceError::invalid_placement, "em 0"},
      {placeOf(keyOf(2), {0.0F, 0.0F}, -16.0F), ag::GlyphInstanceError::invalid_placement,
       "em < 0"},
      {placeOf(keyOf(2), {0.0F, 0.0F}, 0.001F), ag::GlyphInstanceError::invalid_placement,
       "em below 1/128"},
      {placeOf(keyOf(2), {0.0F, 0.0F}, 1.0e9F), ag::GlyphInstanceError::size_overflow,
       "em above the raster range"},
  }};
  for (std::size_t i = 0; i < cases.size(); ++i) {
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 2> placements{placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F),
                                                       cases.at(i).placement};
    check(hasError(ag::buildGlyphInstances(index, placements, exact, out), cases.at(i).error) &&
              out.empty(),
          std::string("placement ") + cases.at(i).name + " is refused and out is empty");
  }

  // Options that are not enumerators.
  std::vector<ag::GlyphInstance> out;
  const std::array<ag::GlyphPlacement, 1> one{placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F)};
  check(hasError(ag::buildGlyphInstances(index, one,
                                         optionsOf(enumFromByte<ag::MissingGlyphPolicy>(9),
                                                   ag::CoverageScalePolicy::exact),
                                         out),
                 ag::GlyphInstanceError::invalid_options),
        "an unknown missing policy is invalid_options");
  check(hasError(ag::buildGlyphInstances(index, one,
                                         optionsOf(ag::MissingGlyphPolicy::error,
                                                   enumFromByte<ag::CoverageScalePolicy>(9)),
                                         out),
                 ag::GlyphInstanceError::invalid_options),
        "an unknown scale policy is invalid_options");
  check(hasError(ag::buildGlyphInstances(ag::GlyphIndex{}, one, exact, out),
                 ag::GlyphInstanceError::empty_atlas),
        "an empty index is empty_atlas");
}

void appendTests() {
  const asset::GlyphAtlas atlas = packOf(kCoverageSpecs, {});
  const ag::GlyphIndex index = indexOf(atlas);
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  std::vector<ag::GlyphInstance> out;
  const std::array<ag::GlyphPlacement, 1> first{placeOf(keyOf(2), {1.0F, 2.0F}, 16.0F)};
  check(ag::buildGlyphInstances(index, first, exact, out).has_value() && out.size() == 1,
        "the first call appends one");
  const std::vector<ag::GlyphInstance> before = out;
  const std::array<ag::GlyphPlacement, 2> second{placeOf(keyOf(3), {5.0F, 6.0F}, 16.0F),
                                                 placeOf(keyOf(2), {7.0F, 8.0F}, 16.0F)};
  check(ag::buildGlyphInstances(index, second, exact, out).has_value() && out.size() == 3 &&
            sameInstances(std::span(out).first(before.size()), before),
        "a second call appends after the existing instances");
  const std::vector<ag::GlyphInstance> after_two = out;
  const std::array<ag::GlyphPlacement, 3> failing{placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F),
                                                  placeOf(keyOf(3), {0.0F, 0.0F}, 16.0F),
                                                  placeOf(keyOf(99), {0.0F, 0.0F}, 16.0F)};
  check(!ag::buildGlyphInstances(index, failing, exact, out).has_value() &&
            out.size() == after_two.size() && sameInstances(out, after_two),
        "a failure leaves out as it was");
  check(ag::buildGlyphInstances(index, {}, exact, out).has_value() && out.size() == 3,
        "no placements append nothing");
}

void pageTests() {
  // 16 x 16 pages and 10 x 10 glyphs: one glyph per page.
  const std::array<Spec, 3> specs{
      {{2, 10, 10, 0, -10, kEm16}, {3, 10, 10, 0, -10, kEm16}, {4, 10, 10, 0, -10, kEm16}}};
  const asset::GlyphAtlas atlas = packOf(specs, {.page = 16, .padding = 0});
  const ag::GlyphIndex index = indexOf(atlas);
  check(index.pageCount() == 3, "three pages are used");
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  std::vector<ag::GlyphInstance> out;
  const std::array<ag::GlyphPlacement, 3> placements{placeOf(keyOf(2), {0.0F, 0.0F}, 16.0F),
                                                     placeOf(keyOf(3), {0.0F, 0.0F}, 16.0F),
                                                     placeOf(keyOf(4), {0.0F, 0.0F}, 16.0F)};
  check(ag::buildGlyphInstances(index, placements, exact, out).has_value() && out.size() == 3,
        "three glyphs on three pages");
  bool pages_ok = out.size() == 3;
  for (std::size_t i = 0; pages_ok && i < out.size(); ++i) {
    const asset::GlyphAtlasEntry *entry = atlas.find(
        asset::RasterKey{placements.at(i).glyph, asset::GlyphRasterKind::coverage, kEm16});
    pages_ok = entry != nullptr && out[i].page == entry->page;
  }
  check(pages_ok, "each instance carries its entry's page");
  check(out.size() == 3 && out[0].page != out[1].page && out[1].page != out[2].page &&
            out[0].page != out[2].page,
        "the pages differ");
}
void rollbackAndSnapTests() {
  // pixel_snap is half up for negative values too: -3.5 -> -3, -0.5 -> 0.
  const asset::GlyphAtlas atlas = packOf(kCoverageSpecs, {});
  const ag::GlyphIndex index = indexOf(atlas);
  {
    std::vector<ag::GlyphInstance> out;
    const std::array<ag::GlyphPlacement, 1> placements{placeOf(keyOf(2), {-4.5F, 11.5F}, 16.0F)};
    const auto snapped =
        optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact, true);
    check(ag::buildGlyphInstances(index, placements, snapped, out).has_value() && out.size() == 1 &&
              instanceIs(out[0], {-3.0F, 0.0F}, {8.0F, 12.0F}),
          "pixel_snap rounds negative halves up");
  }
  // A quad that fails in the middle of a batch rolls back the instances already appended, and the
  // instances that were in `out` before the call stay.
  const std::array<Spec, 1> far_specs{{{2, 10, 14, 8, -13, kEm16}}};
  const ag::GlyphIndex far =
      indexOf(packOf(far_specs, {.page = 64, .padding = 1, .kind = asset::GlyphRasterKind::sdf}));
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  std::vector<ag::GlyphInstance> out(2);
  out[0].page = 7;
  out[1].page = 9;
  const std::array<ag::GlyphPlacement, 3> placements{placeOf(keyOf(2), {1.0F, 1.0F}, 16.0F),
                                                     placeOf(keyOf(2), {2.0F, 2.0F}, 16.0F),
                                                     placeOf(keyOf(2), {3.0e38F, 0.0F}, 3.2e38F)};
  check(hasError(ag::buildGlyphInstances(far, placements, exact, out),
                 ag::GlyphInstanceError::size_overflow) &&
            out.size() == 2 && out[0].page == 7 && out[1].page == 9,
        "a quad failing mid-batch rolls back to the previous contents");
}

// ---------------------------------------------------------------------------------------------
// screenPxRange

void screenPxRangeTests() {
  const auto range = [](float draw) { return ag::screenPxRange(kField, draw); };
  // 2 * 4 * (draw / 16)
  check(range(16.0F).has_value() && *range(16.0F) == 8.0F,
        "range at the bake size is 2 * range_px");
  check(range(32.0F).has_value() && *range(32.0F) == 16.0F, "range doubles with the size");
  check(range(8.0F).has_value() && *range(8.0F) == 4.0F, "range halves with the size");
  check(range(1.0F).has_value() && *range(1.0F) == 0.5F, "the pure function is not clamped to 1");
  check(hasError(range(0.0F), ag::GlyphInstanceError::invalid_placement), "draw 0 is refused");
  check(hasError(range(-1.0F), ag::GlyphInstanceError::invalid_placement), "draw < 0 is refused");
  check(hasError(range(std::numeric_limits<float>::quiet_NaN()),
                 ag::GlyphInstanceError::invalid_placement),
        "draw NaN is refused");
  check(hasError(range(std::numeric_limits<float>::infinity()),
                 ag::GlyphInstanceError::invalid_placement),
        "draw inf is refused");
  check(hasError(ag::screenPxRange(asset::DistanceFieldInfo{}, 16.0F),
                 asset::FontError::invalid_distance_field_info),
        "an invalid df is its validation error");
  asset::DistanceFieldInfo wide = kField;
  wide.range_px = 3.0e38F;
  check(hasError(ag::screenPxRange(wide, 16.0F), ag::GlyphInstanceError::size_overflow),
        "a range beyond the float is size_overflow");
}

// ---------------------------------------------------------------------------------------------
// Determinism

std::uint64_t fnv1a(const void *data, std::size_t size) {
  std::uint64_t hash = 0xcbf29ce484222325ULL;
  const auto *bytes = static_cast<const unsigned char *>(data);
  for (std::size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= 0x100000001b3ULL;
  }
  return hash;
}

// A fixed pseudo-random batch of non-dyadic positions and sizes, in a field atlas (so the draw
// scale k = em / 16 is not a power of two), once unsnapped and once with pixel_snap.
std::uint64_t goldenHash() {
  const asset::GlyphAtlas atlas =
      packOf(kFieldSpecs, {.page = 64, .padding = 1, .kind = asset::GlyphRasterKind::sdf});
  const ag::GlyphIndex index = indexOf(atlas, 0.5F);
  std::vector<ag::GlyphPlacement> placements;
  std::uint64_t state = 0x9E3779B97F4A7C15ULL;
  const auto next = [&state]() {
    state ^= state << 13U;
    state ^= state >> 7U;
    state ^= state << 17U;
    return static_cast<double>(state >> 11U) / 9007199254740992.0; // 0 .. 1
  };
  for (int i = 0; i < 64; ++i) {
    // Separate statements: the order of the draws must not depend on argument evaluation order.
    const auto px = static_cast<float>(next() * 1000.0 - 500.0);
    const auto py = static_cast<float>(next() * 1000.0 - 500.0);
    const auto em = static_cast<float>(5.0 + next() * 90.0);
    ag::GlyphPlacement placement = placeOf(keyOf(i % 2 == 0 ? 2U : 0U), {px, py}, em);
    placement.color = {static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i * 3),
                       static_cast<std::uint8_t>(255 - i), 255};
    placements.push_back(placement);
  }
  std::vector<ag::GlyphInstance> out;
  const auto exact = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact);
  const auto snap = optionsOf(ag::MissingGlyphPolicy::error, ag::CoverageScalePolicy::exact, true);
  if (!ag::buildGlyphInstances(index, placements, exact, out) ||
      !ag::buildGlyphInstances(index, placements, snap, out)) {
    check(false, "the golden batch failed to build");
    return 0;
  }
  return fnv1a(out.data(), out.size() * sizeof(ag::GlyphInstance));
}

void determinismTests() {
  const std::uint64_t first = goldenHash();
  check(first == goldenHash(), "the same inputs give the same bytes");
  // Captured under Nix GCC; the Debian GCC run must give the same value.
  constexpr std::uint64_t kGolden = 0xcfc5fd57867d958eULL;
  std::printf("%s: golden=0x%016llx\n", test_name, static_cast<unsigned long long>(first));
  check(first == kGolden, "the golden FNV-1a hash of the generated instances");
}

} // namespace

int main() {
  indexTests();
  indexErrorTests();
  coverageQuadTests();
  fieldQuadTests();
  missingTests();
  placementTests();
  appendTests();
  rollbackAndSnapTests();
  pageTests();
  screenPxRangeTests();
  determinismTests();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph_instances=PASS\n", test_name);
  return EXIT_SUCCESS;
}
