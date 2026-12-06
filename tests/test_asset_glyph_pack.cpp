// #343 (part 2): the CPU-side glyph atlas packer. This test links Terreate::Asset alone; it needs
// no Vulkan, no Graphics, no Platform, no display and no font file: every item and bitmap is built
// by hand and every layout and gutter pixel asserted below was computed by hand from the rules
// documented in glyph_pack.hpp and docs/architecture/asset.md "Glyph atlas packing (#343)".
#include <terreate/asset/glyph_pack.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.glyph_pack";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, PackError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T> bool hasFontError(const terreate::Result<T> &result, FontError error) {
  return !result && result.error().code() == make_error_code(error);
}

template <typename T>
bool failsWith(const terreate::Result<T> &result, PackError error, const std::string &text,
               const std::string &what) {
  const bool ok =
      hasError(result, error) && result.error().detail().find(text) != std::string::npos;
  return check(ok, what + " (expected '" + text + "', detail '" +
                       (result ? std::string("<success>") : result.error().detail()) + "')");
}

// ---------------------------------------------------------------------------------------------
// Fixtures

const DistanceFieldInfo kField{
    .range_px = 4.0F, .em_pixels = 16.0F, .is_signed = true, .edge_value = 0.5F, .pad_px = 1};

// kField with another range_px.
DistanceFieldInfo withRange(float range_px) {
  DistanceFieldInfo info = kField;
  info.range_px = range_px;
  return info;
}

struct OptionSpec {
  std::uint32_t padding = 0;
  std::uint32_t page_width = 16;
  std::uint32_t page_height = 16;
  std::uint32_t max_pages = 4;
  GlyphRasterKind kind = GlyphRasterKind::coverage;
  PadFill fill = PadFill::zero;
};

PackOptions makeOptions(const OptionSpec &spec) {
  const AtlasPackPolicy policy{.padding_px = spec.padding,
                               .allow_rotate = false,
                               .page_extent = {spec.page_width, spec.page_height},
                               .max_pages = spec.max_pages};
  std::optional<DistanceFieldInfo> field;
  if (isDistanceFieldKind(spec.kind))
    field = kField;
  return PackOptions{policy, defaultAtlasLimits(), PackAlgorithm::shelf, spec.fill, spec.kind,
                     field};
}

RasterKey keyOf(std::uint32_t glyph, GlyphRasterKind kind) {
  return RasterKey{GlyphKey{FontId{1}, GlyphId{glyph}}, kind, 1024};
}

PackItem itemOf(std::uint32_t glyph, std::uint32_t width, std::uint32_t height,
                GlyphRasterKind kind = GlyphRasterKind::coverage) {
  return PackItem{.raster = keyOf(glyph, kind),
                  .width = width,
                  .height = height,
                  .bearing_x_px = static_cast<std::int32_t>(glyph),
                  .bearing_y_px = -static_cast<std::int32_t>(height)};
}

struct GlyphSpec {
  std::uint32_t glyph = 1;
  std::uint32_t width = 2;
  std::uint32_t height = 2;
  std::uint32_t seed = 0;
  GlyphRasterKind kind = GlyphRasterKind::coverage;
  PixelFormat format = PixelFormat::r8;
  std::size_t extra_pitch = 0;
};

struct Glyph {
  GlyphBitmap bitmap;
  RasterKey raster;
};

// A bitmap whose pixel (x, y) component k is 1 + (seed * 31 + y * 17 + x * 5 + k * 3) % 200 (as a
// byte, or that number over 64 as a float): never 0, so a missing copy and a zero gutter show.
// Rows are `extra_pitch` bytes longer than their pixels; those bytes hold 0xEE.
Glyph makeGlyph(const GlyphSpec &spec) {
  Glyph glyph;
  GlyphBitmap &bitmap = glyph.bitmap;
  bitmap.key = GlyphKey{FontId{1}, GlyphId{spec.glyph}};
  bitmap.kind = spec.kind;
  bitmap.image.format = spec.format;
  bitmap.image.interpretation = ColorInterpretation::linear;
  bitmap.image.alpha = AlphaMode::none;
  bitmap.image.extent = ImageExtent{spec.width, spec.height, 1};
  bitmap.bearing_x_px = static_cast<std::int32_t>(spec.glyph);
  bitmap.bearing_y_px = -static_cast<std::int32_t>(spec.height);
  if (isDistanceFieldKind(spec.kind))
    bitmap.df = kField;
  auto layout = packedLayout(spec.format, bitmap.image.extent, 1, 1);
  if (!layout) {
    check(false, "packedLayout of a fixture failed");
    return glyph;
  }
  const std::size_t px = byteSize(spec.format);
  const std::size_t comps = componentCount(spec.format);
  const std::size_t pitch = (static_cast<std::size_t>(spec.width) * px) + spec.extra_pitch;
  bitmap.image.subresources = layout->subresources;
  bitmap.image.subresources[0].row_pitch = pitch;
  bitmap.image.subresources[0].slice_pitch = pitch * spec.height;
  bitmap.image.data.assign(pitch * spec.height, std::byte{0xEE});
  for (std::uint32_t y = 0; y < spec.height; ++y) {
    for (std::uint32_t x = 0; x < spec.width; ++x) {
      for (std::size_t k = 0; k < comps; ++k) {
        const std::size_t number =
            1 + ((static_cast<std::size_t>(spec.seed) * 31 + static_cast<std::size_t>(y) * 17 +
                  static_cast<std::size_t>(x) * 5 + (k * 3)) %
                 200);
        std::byte *at = bitmap.image.data.data() + (static_cast<std::size_t>(y) * pitch) +
                        (static_cast<std::size_t>(x) * px) + (k * componentSize(spec.format));
        if (isFloat(spec.format)) {
          const float value = static_cast<float>(number) / 64.0F;
          std::memcpy(at, &value, sizeof value);
        } else {
          *at = static_cast<std::byte>(number);
        }
      }
    }
  }
  glyph.raster = keyOf(spec.glyph, spec.kind);
  return glyph;
}

std::vector<GlyphBitmap> bitmapsOf(const std::vector<Glyph> &glyphs) {
  std::vector<GlyphBitmap> out;
  out.reserve(glyphs.size());
  for (const Glyph &glyph : glyphs)
    out.push_back(glyph.bitmap);
  return out;
}

std::vector<RasterKey> rastersOf(const std::vector<Glyph> &glyphs) {
  std::vector<RasterKey> out;
  out.reserve(glyphs.size());
  for (const Glyph &glyph : glyphs)
    out.push_back(glyph.raster);
  return out;
}

using Bytes = std::vector<std::byte>;

Bytes bitmapPixel(const GlyphBitmap &bitmap, std::uint32_t x, std::uint32_t y) {
  const std::size_t px = byteSize(bitmap.image.format);
  const std::size_t pitch = bitmap.image.subresources[0].row_pitch;
  const std::byte *at = bitmap.image.data.data() + (static_cast<std::size_t>(y) * pitch) +
                        (static_cast<std::size_t>(x) * px);
  return Bytes(at, at + px);
}

Bytes pagePixel(const ImageData &page, std::uint32_t x, std::uint32_t y) {
  const std::size_t px = byteSize(page.format);
  const std::size_t pitch = page.subresources[0].row_pitch;
  const std::byte *at = page.data.data() + page.subresources[0].offset +
                        (static_cast<std::size_t>(y) * pitch) + (static_cast<std::size_t>(x) * px);
  return Bytes(at, at + px);
}

bool inside(const AtlasRect &rect, std::uint32_t x, std::uint32_t y) {
  return x >= rect.x && y >= rect.y && x < rect.right() && y < rect.bottom();
}

// The oracle: every pixel of every page, from the entries, the bitmaps and the fill rule only.
bool checkPixels(const GlyphAtlas &atlas, const std::vector<Glyph> &glyphs, PadFill fill,
                 const std::string &what) {
  bool ok = check(!atlas.pages.empty(), what + ": has pages");
  for (std::size_t p = 0; ok && p < atlas.pages.size(); ++p) {
    const ImageData &page = atlas.pages[p];
    for (std::uint32_t y = 0; ok && y < page.extent.height; ++y) {
      for (std::uint32_t x = 0; ok && x < page.extent.width; ++x) {
        Bytes expected(byteSize(page.format), std::byte{0});
        for (const GlyphAtlasEntry &entry : atlas.entries) {
          if (entry.page != p || !inside(entry.rect, x, y))
            continue;
          const auto glyph = std::ranges::find_if(glyphs, [&entry](const Glyph &candidate) {
            return candidate.raster == entry.raster;
          });
          if (glyph == glyphs.end())
            continue;
          if (inside(entry.content, x, y)) {
            expected = bitmapPixel(glyph->bitmap, x - entry.content.x, y - entry.content.y);
          } else if (fill == PadFill::replicate_edge) {
            const auto sx = static_cast<std::uint32_t>(
                std::clamp<std::uint64_t>(x, entry.content.x, entry.content.right() - 1));
            const auto sy = static_cast<std::uint32_t>(
                std::clamp<std::uint64_t>(y, entry.content.y, entry.content.bottom() - 1));
            expected = bitmapPixel(glyph->bitmap, sx - entry.content.x, sy - entry.content.y);
          }
        }
        ok = check(pagePixel(page, x, y) == expected, what + ": page " + std::to_string(p) +
                                                          " pixel (" + std::to_string(x) + "," +
                                                          std::to_string(y) + ")");
      }
    }
  }
  return ok;
}

bool sameRect(const AtlasRect &a, const AtlasRect &b) { return a == b; }

bool sameAtlas(const GlyphAtlas &a, const GlyphAtlas &b) {
  if (a.kind != b.kind || a.page_extent != b.page_extent || a.df != b.df ||
      a.entries.size() != b.entries.size() || a.pages.size() != b.pages.size())
    return false;
  for (std::size_t i = 0; i < a.entries.size(); ++i) {
    const GlyphAtlasEntry &x = a.entries[i];
    const GlyphAtlasEntry &y = b.entries[i];
    if (x.raster != y.raster || !sameRect(x.rect, y.rect) || !sameRect(x.content, y.content) ||
        x.page != y.page || x.bearing_x_px != y.bearing_x_px || x.bearing_y_px != y.bearing_y_px)
      return false;
  }
  for (std::size_t i = 0; i < a.pages.size(); ++i)
    if (a.pages[i].data != b.pages[i].data || a.pages[i].format != b.pages[i].format)
      return false;
  return true;
}

std::uint64_t fnv1a(std::uint64_t hash, const Bytes &bytes) {
  for (const std::byte value : bytes) {
    hash ^= static_cast<std::uint64_t>(value);
    hash *= 1099511628211ULL;
  }
  return hash;
}

// `ids` is {glyph id, page}.
bool entryIs(const GlyphAtlasEntry &entry, const std::array<std::uint32_t, 2> &ids,
             const AtlasRect &rect, const AtlasRect &content) {
  return entry.raster.glyph.glyph.value == ids[0] && entry.page == ids[1] && entry.rect == rect &&
         entry.content == content;
}

// ---------------------------------------------------------------------------------------------
// Tests

void errorValues() {
  check(static_cast<int>(PackError::atlas_full) == 1, "atlas_full is 1");
  check(static_cast<int>(PackError::glyph_too_large) == 2, "glyph_too_large is 2");
  check(static_cast<int>(PackError::mixed_format) == 3, "mixed_format is 3");
  check(static_cast<int>(PackError::mixed_distance_field_info) == 4,
        "mixed_distance_field_info is 4");
  check(static_cast<int>(PackError::invalid_option) == 5, "invalid_option is 5");
  check(static_cast<int>(PackError::invalid_pack_item) == 6, "invalid_pack_item is 6");
  check(static_cast<int>(PackError::duplicate_item) == 7, "duplicate_item is 7");
  check(static_cast<int>(PackError::invalid_pack_result) == 8, "invalid_pack_result is 8");
  check(static_cast<int>(PackError::kind_mismatch) == 9, "kind_mismatch is 9");
  check(static_cast<int>(PackError::limit_exceeded) == 10, "limit_exceeded is 10");
  check(static_cast<int>(PackError::invalid_plan) == 11, "invalid_plan is 11");
  check(static_cast<int>(PackError::packer_not_bound) == 12, "packer_not_bound is 12");
  check(static_cast<int>(PackError::packer_failed) == 13, "packer_failed is 13");
  check(static_cast<int>(PackError::size_overflow) == 14, "size_overflow is 14");
  const std::error_code code = make_error_code(PackError::atlas_full);
  check(std::string(code.category().name()) == "terreate.asset.glyph_pack",
        "the category is terreate.asset.glyph_pack");
  check(code == PackError::atlas_full, "a PackError converts to an error_code");
  check(!code.message().empty() && code.message() != "unknown glyph_pack error",
        "every value has a message");
}

// Hand-computed: padding 1, page 16x16. Rect sizes: glyph 1 (4x6) 6x8, glyph 2 (5x6) 7x8, glyph 3
// (3x3) 5x5, glyph 4 (4x3) 6x5. Sort: height desc, width desc -> 2, 1, 4, 3.
//   2: shelf 0 (y 0, h 8): rect (0,0,7,8)   content (1,1,5,6)
//   1: shelf 0, cursor 7:  rect (7,0,6,8)   content (8,1,4,6)      cursor 13
//   4: 16-13 = 3 < 6 no room, new shelf 1 (y 8, h 5): rect (0,8,6,5) content (1,9,4,3)  cursor 6
//   3: shelf 0 no room (3 < 5), shelf 1 (h 5, 16-6 = 10 >= 5): rect (6,8,5,5) content (7,9,3,3)
void exactSinglePageLayout() {
  const PackOptions options = makeOptions({.padding = 1});
  const std::vector<PackItem> items{itemOf(1, 4, 6), itemOf(2, 5, 6), itemOf(3, 3, 3),
                                    itemOf(4, 4, 3)};
  const auto atlas = planAtlas(items, options);
  if (!check(atlas.has_value(), "the four-glyph plan succeeds"))
    return;
  check(atlas->pages.empty(), "a plan has no pixels");
  check(atlas->kind == GlyphRasterKind::coverage, "the plan has the options' kind");
  check(atlas->page_extent == AtlasExtent(16, 16), "the plan has the policy's page extent");
  check(!atlas->df.has_value(), "a coverage plan has no df");
  if (!check(atlas->entries.size() == 4, "four entries"))
    return;
  check(entryIs(atlas->entries[0], {2, 0}, {0, 0, 7, 8}, {1, 1, 5, 6}), "entry 0 is glyph 2");
  check(entryIs(atlas->entries[1], {1, 0}, {7, 0, 6, 8}, {8, 1, 4, 6}), "entry 1 is glyph 1");
  check(entryIs(atlas->entries[2], {4, 0}, {0, 8, 6, 5}, {1, 9, 4, 3}), "entry 2 is glyph 4");
  check(entryIs(atlas->entries[3], {3, 0}, {6, 8, 5, 5}, {7, 9, 3, 3}), "entry 3 is glyph 3");
  check(atlas->entries[0].bearing_x_px == 2 && atlas->entries[0].bearing_y_px == -6,
        "bearings are copied unchanged");
  check(atlas->find(keyOf(3, GlyphRasterKind::coverage)) == &atlas->entries[3],
        "find locates an entry");
  check(validate(*atlas, AtlasValidateOptions{defaultAtlasLimits(), true}).has_value(),
        "a plan without pixels passes validate with the overlap check");
  const auto direct = packShelf(items, options);
  check(direct && sameAtlas(*direct, *atlas), "packShelf returns the same plan");
}

void permutationInvariance() {
  const PackOptions options = makeOptions({.padding = 1});
  std::vector<PackItem> items{itemOf(1, 4, 6), itemOf(2, 5, 6), itemOf(3, 3, 3), itemOf(4, 4, 3)};
  const auto reference = planAtlas(items, options);
  if (!check(reference.has_value(), "the reference plan succeeds"))
    return;
  std::array<std::size_t, 4> order{0, 1, 2, 3};
  const std::vector<PackItem> base = items;
  int permutations = 0;
  do {
    for (std::size_t i = 0; i < order.size(); ++i)
      items[i] = base[order[i]];
    const auto atlas = planAtlas(items, options);
    if (!(atlas && sameAtlas(*atlas, *reference)))
      check(false, "permutation " + std::to_string(permutations) + " gives an identical atlas");
    ++permutations;
  } while (std::ranges::next_permutation(order).found);
  check(permutations == 24, "all 24 permutations were tried");

  // A larger set with many ties (equal sizes decided by the key) under pseudo-random shuffles.
  std::vector<PackItem> many;
  for (std::uint32_t i = 1; i <= 40; ++i)
    many.push_back(itemOf(i, 2 + (i % 4), 3 + (i % 3)));
  const PackOptions wide = makeOptions({.padding = 1, .page_width = 24, .page_height = 24});
  const auto expected = planAtlas(many, wide);
  if (!check(expected.has_value(), "the 40-item plan succeeds"))
    return;
  std::uint64_t state = 0x1234'5678'9ABC'DEF0ULL;
  for (int round = 0; round < 200; ++round) {
    for (std::size_t i = many.size() - 1; i > 0; --i) {
      state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
      std::swap(many[i], many[(state >> 33U) % (i + 1)]);
    }
    const auto atlas = planAtlas(many, wide);
    if (!(atlas && sameAtlas(*atlas, *expected))) {
      check(false, "shuffle " + std::to_string(round) + " gives an identical atlas");
      break;
    }
  }
}

void multiPage() {
  // 8x8 pages, no padding, 8x4 items: two shelves of one item per page.
  const PackOptions options = makeOptions({.page_width = 8, .page_height = 8, .max_pages = 3});
  std::vector<PackItem> items;
  for (std::uint32_t i = 1; i <= 5; ++i)
    items.push_back(itemOf(i, 8, 4));
  const auto atlas = planAtlas(items, options);
  if (!check(atlas.has_value(), "five 8x4 items fit three 8x8 pages"))
    return;
  check(atlas->entries.size() == 5, "five entries");
  const std::array<std::array<std::uint32_t, 3>, 5> expected{
      {{0, 0, 0}, {0, 0, 4}, {1, 0, 0}, {1, 0, 4}, {2, 0, 0}}};
  for (std::size_t i = 0; i < expected.size() && i < atlas->entries.size(); ++i) {
    const GlyphAtlasEntry &entry = atlas->entries[i];
    check(entry.raster.glyph.glyph.value == i + 1 && entry.page == expected[i][0] &&
              entry.rect == AtlasRect{expected[i][1], expected[i][2], 8, 4},
          "entry " + std::to_string(i) + " is on its page at its shelf");
  }

  // A sixth item still fits (3 pages x 2), a seventh is atlas_full and names its index.
  items.push_back(itemOf(6, 8, 4));
  check(planAtlas(items, options).has_value(), "six items exactly fill three pages");
  items.push_back(itemOf(7, 8, 4));
  failsWith(planAtlas(items, options), PackError::atlas_full, "item 6 (",
            "a seventh item is atlas_full and the message names item 6");

  // First fit by page: a narrow item goes back to the earlier page's free shelf.
  const PackOptions fit = makeOptions({.page_width = 8, .page_height = 4, .max_pages = 2});
  const std::vector<PackItem> mixed{itemOf(1, 6, 4), itemOf(2, 6, 4), itemOf(3, 2, 4)};
  const auto fitted = planAtlas(mixed, fit);
  if (check(fitted.has_value(), "first-fit set packs") && fitted->entries.size() == 3) {
    // Sort: height 4 all, width desc: 1 (6), 2 (6), 3 (2). 1 -> page 0 x0; 2 -> page 1 x0;
    // 3 -> page 0 x6 (first fit by page).
    check(entryIs(fitted->entries[0], {1, 0}, {0, 0, 6, 4}, {0, 0, 6, 4}), "first fit: glyph 1");
    check(entryIs(fitted->entries[1], {2, 1}, {0, 0, 6, 4}, {0, 0, 6, 4}), "first fit: glyph 2");
    check(entryIs(fitted->entries[2], {3, 0}, {6, 0, 2, 4}, {6, 0, 2, 4}),
          "first fit: glyph 3 returns to page 0");
  }
}

void exactFitAndTooLarge() {
  // padding 1, page 8x8: a 6x6 item fills the page exactly.
  const PackOptions options =
      makeOptions({.padding = 1, .page_width = 8, .page_height = 8, .max_pages = 1});
  const auto exact = planAtlas(std::array{itemOf(1, 6, 6)}, options);
  if (check(exact.has_value() && exact->entries.size() == 1, "an item that fills the page fits"))
    check(entryIs(exact->entries[0], {1, 0}, {0, 0, 8, 8}, {1, 1, 6, 6}),
          "the exact-fit rect is the page");
  // 7 wide + 2 padding = 9 > 8
  const std::vector<PackItem> items{itemOf(1, 6, 6), itemOf(2, 7, 2), itemOf(3, 2, 2)};
  failsWith(planAtlas(items, options), PackError::glyph_too_large, "item 1",
            "a glyph too wide with its padding is glyph_too_large and names item 1");
  failsWith(planAtlas(std::array{itemOf(1, 2, 7)}, options), PackError::glyph_too_large, "item 0",
            "a glyph too tall with its padding is glyph_too_large");
  // glyph_too_large wins over atlas_full: it is checked before any placement.
  failsWith(planAtlas(std::array{itemOf(1, 6, 6), itemOf(2, 6, 6), itemOf(3, 9, 9)}, options),
            PackError::glyph_too_large, "item 2", "glyph_too_large is reported before atlas_full");
  failsWith(planAtlas(std::array{itemOf(1, 6, 6), itemOf(2, 6, 6)}, options), PackError::atlas_full,
            "item 1 (", "one page is not enough for two full pages: atlas_full");
  // A huge width cannot wrap around 32 bits.
  PackItem huge = itemOf(1, 2'147'483'647U, 1);
  huge.bearing_x_px = 0;
  failsWith(planAtlas(std::array{huge}, options), PackError::glyph_too_large, "item 0",
            "a width of 2^31 - 1 is too large and does not wrap");
  failsWith(planAtlas(std::array{itemOf(1, 0xFFFFFFFFU, 1)}, options), PackError::invalid_pack_item,
            "bearing_x_px", "a width past int32 is refused by the bearing rule");
}

void duplicatesAndInvalidInput() {
  const PackOptions options = makeOptions({});
  failsWith(planAtlas(std::array{itemOf(1, 2, 2), itemOf(2, 2, 2), itemOf(1, 3, 3)}, options),
            PackError::duplicate_item, "items 0 and 2", "a duplicate key names both indices");
  // The duplicate is reported before any placement: it wins over a too-large item.
  failsWith(planAtlas(std::array{itemOf(1, 2, 2), itemOf(1, 3, 3), itemOf(9, 99, 99)}, options),
            PackError::duplicate_item, "items 0 and 1", "duplicates are checked first");

  PackItem bad = itemOf(1, 2, 2);
  bad.raster.glyph.font = FontId{0};
  failsWith(planAtlas(std::array{bad}, options), PackError::invalid_pack_item, "font id is 0",
            "font 0 is refused");
  bad = itemOf(1, 2, 2);
  bad.raster.em_q6 = 0;
  failsWith(planAtlas(std::array{bad}, options), PackError::invalid_pack_item, "em_q6 is 0",
            "em_q6 0 is refused");
  failsWith(planAtlas(std::array{itemOf(1, 0, 2)}, options), PackError::invalid_pack_item,
            "width or height is 0", "a zero width is refused");
  failsWith(planAtlas(std::array{itemOf(1, 2, 0)}, options), PackError::invalid_pack_item,
            "width or height is 0", "a zero height is refused");
  bad = itemOf(1, 2, 2);
  bad.bearing_x_px = 2'147'483'647;
  failsWith(planAtlas(std::array{bad}, options), PackError::invalid_pack_item, "bearing_x_px",
            "a bearing plus width past int32 is refused");
  failsWith(planAtlas(std::array{itemOf(1, 2, 2, GlyphRasterKind::sdf)}, options),
            PackError::kind_mismatch, "item 0", "an item of another kind is a kind mismatch");
  check(planAtlas(std::span<const PackItem>{}, options).has_value(),
        "no items give an empty atlas");
  const auto empty = planAtlas(std::span<const PackItem>{}, options);
  check(empty && empty->entries.empty() && empty->pages.empty(), "the empty atlas has nothing");
}

void optionRules() {
  const std::vector<PackItem> items{itemOf(1, 2, 2)};
  PackOptions options = makeOptions({});
  options.policy.allow_rotate = true;
  check(hasFontError(planAtlas(items, options), FontError::rotation_not_supported),
        "allow_rotate is rotation_not_supported");
  options = makeOptions({.padding = 8});
  check(hasFontError(planAtlas(items, options), FontError::invalid_atlas_page),
        "a padding that fills the page is invalid_atlas_page");
  options = makeOptions({.max_pages = 0});
  check(hasFontError(planAtlas(items, options), FontError::invalid_atlas_page),
        "max_pages 0 is invalid_atlas_page");
  options = makeOptions({.max_pages = 65});
  check(hasFontError(planAtlas(items, options), FontError::limit_exceeded),
        "max_pages above the limit is limit_exceeded");
  options = makeOptions({.page_width = 20'000});
  check(hasFontError(planAtlas(items, options), FontError::invalid_atlas_page),
        "a page above the dimension limit is invalid_atlas_page");

  options = makeOptions({});
  options.df = kField;
  failsWith(planAtlas(items, options), PackError::invalid_option, "df is present",
            "df on a coverage atlas is invalid_option");
  options = makeOptions({.kind = GlyphRasterKind::sdf});
  options.df.reset();
  failsWith(planAtlas(std::array{itemOf(1, 4, 4, GlyphRasterKind::sdf)}, options),
            PackError::invalid_option, "df is missing", "a distance field without df is refused");
  options = makeOptions({.kind = GlyphRasterKind::sdf});
  options.df = DistanceFieldInfo{};
  check(hasFontError(planAtlas(std::array{itemOf(1, 4, 4, GlyphRasterKind::sdf)}, options),
                     FontError::invalid_distance_field_info),
        "an invalid df is invalid_distance_field_info");
  options = makeOptions({});
  options.kind = static_cast<GlyphRasterKind>(static_cast<std::uint8_t>(77));
  failsWith(planAtlas(items, options), PackError::invalid_option, "kind",
            "an unknown kind is invalid_option");
  options = makeOptions({});
  options.algorithm = static_cast<PackAlgorithm>(static_cast<std::uint8_t>(9));
  failsWith(planAtlas(items, options), PackError::invalid_option, "algorithm",
            "an unknown algorithm is invalid_option");
  options = makeOptions({});
  options.fill = static_cast<PadFill>(static_cast<std::uint8_t>(9));
  failsWith(planAtlas(items, options), PackError::invalid_option, "fill",
            "an unknown fill is invalid_option");

  // limits are checked before anything is placed
  options = makeOptions({});
  options.limits.max_entries = 2;
  failsWith(planAtlas(std::array{itemOf(1, 2, 2), itemOf(2, 2, 2), itemOf(3, 2, 2)}, options),
            PackError::limit_exceeded, "max_entries", "more items than max_entries");
  check(planAtlas(std::array{itemOf(1, 2, 2), itemOf(2, 2, 2)}, options).has_value(),
        "exactly max_entries items are accepted");
}

void paddingArithmetic() {
  const PackOptions options = makeOptions({.padding = 3, .page_width = 32, .page_height = 16});
  const auto atlas = planAtlas(std::array{itemOf(1, 5, 7)}, options);
  if (!check(atlas.has_value() && atlas->entries.size() == 1, "a padded plan"))
    return;
  const GlyphAtlasEntry &entry = atlas->entries[0];
  check(entry.rect == AtlasRect{0, 0, 11, 13}, "rect = content grown by padding: 5+6 by 7+6");
  check(entry.content == AtlasRect{3, 3, 5, 7}, "content sits at (padding, padding)");
  check(contains(entry.rect, entry.content), "content is inside rect");
  const auto uv = uvFromRect(entry.content, atlas->page_extent, 0.0F);
  check(uv && uv->u0 == 0.09375F && uv->v0 == 0.1875F && uv->u1 == 0.25F && uv->v1 == 0.625F,
        "uvFromRect(content) is (3/32, 3/16, 8/32, 10/16)");
  const auto inset = uvFromRect(entry.rect, atlas->page_extent, 3.0F);
  check(uv && inset && *inset == *uv, "uvFromRect(rect, padding) equals uvFromRect(content)");

  // Two glyphs on one shelf keep padding between them: rects touch, contents are 2 * padding apart.
  const auto two = planAtlas(std::array{itemOf(1, 4, 4), itemOf(2, 3, 4)}, options);
  if (check(two && two->entries.size() == 2, "two padded glyphs")) {
    check(two->entries[0].rect == AtlasRect{0, 0, 10, 10} &&
              two->entries[1].rect == AtlasRect{10, 0, 9, 10},
          "rects touch");
    check(two->entries[1].content.x - two->entries[0].content.right() == 6,
          "the gap between contents is 2 * padding");
  }
}

void blitHandComputed() {
  // 2x2 bitmap [[10,20],[30,40]], padding 1, page 4x4: rect (0,0,4,4), content (1,1,2,2).
  Glyph glyph = makeGlyph({.glyph = 1, .width = 2, .height = 2});
  const std::array<std::uint8_t, 4> values{10, 20, 30, 40};
  for (std::size_t i = 0; i < values.size(); ++i)
    glyph.bitmap.image.data[((i / 2) * glyph.bitmap.image.subresources[0].row_pitch) + (i % 2)] =
        static_cast<std::byte>(values[i]);
  const std::vector<Glyph> glyphs{glyph};
  const std::vector<GlyphBitmap> bitmaps = bitmapsOf(glyphs);
  const std::vector<RasterKey> rasters = rastersOf(glyphs);

  const auto zero =
      packAtlas(bitmaps, rasters, makeOptions({.padding = 1, .page_width = 4, .page_height = 4}));
  if (check(zero.has_value() && zero->pages.size() == 1, "zero fill packs")) {
    const std::array<std::uint8_t, 16> expected{0, 0,  0,  0, //
                                                0, 10, 20, 0, //
                                                0, 30, 40, 0, //
                                                0, 0,  0,  0};
    Bytes want;
    for (const std::uint8_t value : expected)
      want.push_back(static_cast<std::byte>(value));
    check(zero->pages[0].data == want, "zero fill: only the content is nonzero");
  }
  const auto replicate = packAtlas(
      bitmaps, rasters,
      makeOptions(
          {.padding = 1, .page_width = 4, .page_height = 4, .fill = PadFill::replicate_edge}));
  if (check(replicate.has_value() && replicate->pages.size() == 1, "replicate fill packs")) {
    const std::array<std::uint8_t, 16> expected{10, 10, 20, 20, // corners take the corner pixel
                                                10, 10, 20, 20, //
                                                30, 30, 40, 40, //
                                                30, 30, 40, 40};
    Bytes want;
    for (const std::uint8_t value : expected)
      want.push_back(static_cast<std::byte>(value));
    check(replicate->pages[0].data == want,
          "replicate_edge: edges copy the nearest content pixel, corners the corner pixel");
  }
  // padding 2 on a 6x6 page: the top-left 2x2 gutter block is all the corner pixel.
  const auto wide = packAtlas(
      bitmaps, rasters,
      makeOptions(
          {.padding = 2, .page_width = 6, .page_height = 6, .fill = PadFill::replicate_edge}));
  if (check(wide.has_value() && wide->pages.size() == 1, "padding 2 replicate packs")) {
    const ImageData &page = wide->pages[0];
    bool corners = true;
    for (std::uint32_t y = 0; y < 2; ++y)
      for (std::uint32_t x = 0; x < 2; ++x)
        corners = corners && pagePixel(page, x, y) == Bytes{std::byte{10}} &&
                  pagePixel(page, 5 - x, y) == Bytes{std::byte{20}} &&
                  pagePixel(page, x, 5 - y) == Bytes{std::byte{30}} &&
                  pagePixel(page, 5 - x, 5 - y) == Bytes{std::byte{40}};
    check(corners, "every corner gutter pixel is the nearest corner pixel");
    check(pagePixel(page, 0, 2) == Bytes{std::byte{10}} &&
              pagePixel(page, 0, 3) == Bytes{std::byte{30}} &&
              pagePixel(page, 3, 0) == Bytes{std::byte{20}} &&
              pagePixel(page, 5, 3) == Bytes{std::byte{40}},
          "side gutter pixels copy the content pixel of their own row or column");
  }
}

void blitFormats() {
  struct Case {
    GlyphRasterKind kind;
    PixelFormat format;
    const char *name;
  };
  const std::array<Case, 6> cases{{
      {GlyphRasterKind::coverage, PixelFormat::r8, "coverage r8"},
      {GlyphRasterKind::sdf, PixelFormat::r8, "sdf r8"},
      {GlyphRasterKind::sdf, PixelFormat::r32f, "sdf r32f"},
      {GlyphRasterKind::psdf, PixelFormat::r32f, "psdf r32f"},
      {GlyphRasterKind::msdf, PixelFormat::rgba8, "msdf rgba8"},
      {GlyphRasterKind::mtsdf, PixelFormat::rgba32f, "mtsdf rgba32f"},
  }};
  for (const Case &testcase : cases) {
    for (const PadFill fill : {PadFill::zero, PadFill::replicate_edge}) {
      std::vector<Glyph> glyphs;
      for (std::uint32_t i = 1; i <= 5; ++i)
        glyphs.push_back(makeGlyph({.glyph = i,
                                    .width = 3 + (i % 3),
                                    .height = 3 + (i % 2),
                                    .seed = i,
                                    .kind = testcase.kind,
                                    .format = testcase.format}));
      const PackOptions options = makeOptions({.padding = 2,
                                               .page_width = 16,
                                               .page_height = 12,
                                               .max_pages = 4,
                                               .kind = testcase.kind,
                                               .fill = fill});
      const auto atlas = packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options);
      const std::string what =
          std::string(testcase.name) + (fill == PadFill::zero ? " zero" : " replicate");
      if (!check(atlas.has_value(), what + ": packs"))
        continue;
      check(atlas->entries.size() == 5, what + ": five entries");
      check(atlas->pages.size() >= 1, what + ": has pixels");
      check(atlas->kind == testcase.kind && atlas->df == options.df, what + ": kind and df");
      bool pages_ok = true;
      for (const ImageData &page : atlas->pages)
        pages_ok = pages_ok && page.format == testcase.format &&
                   page.interpretation == ColorInterpretation::linear &&
                   page.alpha == AlphaMode::none && page.extent == ImageExtent{16, 12, 1} &&
                   page.mip_levels == 1 && page.array_layers == 1 && validate(page).has_value();
      check(pages_ok, what + ": pages have the bitmaps' format and the policy extent");
      check(validate(*atlas, AtlasValidateOptions{defaultAtlasLimits(), true}).has_value(),
            what + ": the atlas validates");
      checkPixels(*atlas, glyphs, fill, what);
    }
  }
}

void paddedPitchInput() {
  std::vector<Glyph> glyphs;
  glyphs.push_back(makeGlyph({.glyph = 1, .width = 5, .height = 4, .seed = 3, .extra_pitch = 7}));
  glyphs.push_back(makeGlyph({.glyph = 2,
                              .width = 3,
                              .height = 5,
                              .seed = 4,
                              .kind = GlyphRasterKind::sdf,
                              .format = PixelFormat::r32f,
                              .extra_pitch = 9}));
  // One atlas holds one kind: pack the two groups separately.
  const std::vector<Glyph> first{glyphs[0]};
  const auto a = packAtlas(bitmapsOf(first), rastersOf(first),
                           makeOptions({.padding = 1, .fill = PadFill::replicate_edge}));
  if (check(a.has_value(), "a padded-pitch r8 bitmap packs"))
    checkPixels(*a, first, PadFill::replicate_edge, "padded pitch r8");
  const std::vector<Glyph> second{glyphs[1]};
  const auto b = packAtlas(
      bitmapsOf(second), rastersOf(second),
      makeOptions({.padding = 1, .kind = GlyphRasterKind::sdf, .fill = PadFill::replicate_edge}));
  if (check(b.has_value(), "a padded-pitch r32f bitmap packs"))
    checkPixels(*b, second, PadFill::replicate_edge, "padded pitch r32f");
}

void mixedInputs() {
  const auto options = [](GlyphRasterKind kind) { return makeOptions({.kind = kind}); };
  {
    std::vector<Glyph> glyphs{
        makeGlyph({.glyph = 1, .width = 4, .height = 4, .kind = GlyphRasterKind::sdf}),
        makeGlyph({.glyph = 2,
                   .width = 4,
                   .height = 4,
                   .kind = GlyphRasterKind::sdf,
                   .format = PixelFormat::r32f})};
    failsWith(packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options(GlyphRasterKind::sdf)),
              PackError::mixed_format, "bitmap 1", "r8 and r32f bitmaps are mixed_format");
    // color_bgra allows srgb and linear, straight and premultiplied: they must still agree.
    for (std::size_t i = 0; i < 2; ++i) {
      glyphs[i] = makeGlyph({.glyph = static_cast<std::uint32_t>(i + 1),
                             .width = 4,
                             .height = 4,
                             .kind = GlyphRasterKind::color_bgra,
                             .format = PixelFormat::rgba8});
      glyphs[i].bitmap.image.alpha = AlphaMode::straight;
    }
    glyphs[1].bitmap.image.interpretation = ColorInterpretation::srgb;
    failsWith(makePackItems(bitmapsOf(glyphs), rastersOf(glyphs)), PackError::mixed_format,
              "bitmap 1", "an interpretation that differs is mixed_format");
    glyphs[1].bitmap.image.interpretation = ColorInterpretation::linear;
    glyphs[1].bitmap.image.alpha = AlphaMode::premultiplied;
    failsWith(makePackItems(bitmapsOf(glyphs), rastersOf(glyphs)), PackError::mixed_format,
              "bitmap 1", "an alpha mode that differs is mixed_format");
    glyphs[1].bitmap.image.alpha = AlphaMode::straight;
    check(makePackItems(bitmapsOf(glyphs), rastersOf(glyphs)).has_value(),
          "color_bgra bitmaps that agree make items");
  }
  {
    std::vector<Glyph> glyphs{
        makeGlyph({.glyph = 1, .width = 4, .height = 4, .kind = GlyphRasterKind::sdf}),
        makeGlyph({.glyph = 2, .width = 4, .height = 4, .kind = GlyphRasterKind::sdf})};
    glyphs[1].bitmap.df = withRange(8.0F);
    failsWith(packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options(GlyphRasterKind::sdf)),
              PackError::mixed_distance_field_info, "bitmap 1", "two different dfs are mixed");
    glyphs[1].bitmap.df = kField;
    glyphs[0].bitmap.df = withRange(8.0F);
    glyphs[1].bitmap.df = withRange(8.0F);
    failsWith(packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options(GlyphRasterKind::sdf)),
              PackError::mixed_distance_field_info, "options.df",
              "bitmaps whose df differs from options.df are refused");
  }
  {
    const std::vector<Glyph> glyphs{makeGlyph({.glyph = 1, .width = 4, .height = 4})};
    failsWith(packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options(GlyphRasterKind::sdf)),
              PackError::kind_mismatch, "item 0", "coverage bitmaps in an sdf atlas are refused");
    std::vector<RasterKey> wrong = rastersOf(glyphs);
    wrong[0].kind = GlyphRasterKind::sdf;
    failsWith(packAtlas(bitmapsOf(glyphs), wrong, options(GlyphRasterKind::coverage)),
              PackError::kind_mismatch, "bitmap 0", "a raster key of another kind is refused");
    wrong = rastersOf(glyphs);
    wrong[0].glyph.glyph = GlyphId{99};
    failsWith(packAtlas(bitmapsOf(glyphs), wrong, options(GlyphRasterKind::coverage)),
              PackError::invalid_pack_item, "bitmap 0", "a raster key of another glyph is refused");
    failsWith(packAtlas(bitmapsOf(glyphs), std::span<const RasterKey>{},
                        options(GlyphRasterKind::coverage)),
              PackError::invalid_pack_item, "differ in length", "spans of unequal length");
    const std::vector<Glyph> twice{glyphs[0], glyphs[0]};
    failsWith(packAtlas(bitmapsOf(twice), rastersOf(twice), options(GlyphRasterKind::coverage)),
              PackError::duplicate_item, "items 0 and 1", "the same raster key twice");
    GlyphBitmap invalid = glyphs[0].bitmap;
    invalid.image.data.clear();
    const std::vector<GlyphBitmap> broken{invalid};
    check(hasFontError(packAtlas(broken, rastersOf(glyphs), options(GlyphRasterKind::coverage)),
                       FontError::invalid_bitmap),
          "an invalid bitmap is the FontError of validate(GlyphBitmap)");
  }
}

void blitPlanRules() {
  const std::vector<Glyph> glyphs{makeGlyph({.glyph = 1, .width = 4, .height = 4}),
                                  makeGlyph({.glyph = 2, .width = 3, .height = 5, .seed = 1})};
  const PackOptions options = makeOptions({.padding = 1});
  const auto plan = planAtlas(makePackItems(bitmapsOf(glyphs), rastersOf(glyphs)).value(), options);
  if (!check(plan.has_value(), "plan for blit rules"))
    return;
  const auto done = blitAtlas(*plan, bitmapsOf(glyphs), rastersOf(glyphs), options);
  if (check(done.has_value(), "blitting a plan succeeds"))
    check(hasError(blitAtlas(*done, bitmapsOf(glyphs), rastersOf(glyphs), options),
                   PackError::invalid_plan),
          "a plan that already has pixels is invalid_plan");
  // a plan for other bitmaps
  const std::vector<Glyph> other{makeGlyph({.glyph = 1, .width = 4, .height = 4}),
                                 makeGlyph({.glyph = 3, .width = 3, .height = 5})};
  failsWith(blitAtlas(*plan, bitmapsOf(other), rastersOf(other), options), PackError::invalid_plan,
            "raster key", "bitmaps that do not pair with the entries");
  const std::vector<Glyph> bigger{makeGlyph({.glyph = 1, .width = 5, .height = 4}),
                                  makeGlyph({.glyph = 2, .width = 3, .height = 5})};
  failsWith(blitAtlas(*plan, bitmapsOf(bigger), rastersOf(bigger), options),
            PackError::invalid_plan, "content size", "a bitmap of another size than its entry");
  failsWith(blitAtlas(*plan, bitmapsOf(glyphs), rastersOf(glyphs), makeOptions({.padding = 2})),
            PackError::invalid_plan, "padding", "a plan made with other padding");
  const std::vector<Glyph> one{glyphs[0]};
  failsWith(blitAtlas(*plan, bitmapsOf(one), rastersOf(one), options), PackError::invalid_plan,
            "count", "fewer bitmaps than entries");
  // blitAtlas on its own checks the kind of every bitmap, not only the first.
  const PackOptions sdf_options = makeOptions({.padding = 1, .kind = GlyphRasterKind::sdf});
  std::vector<Glyph> wrong_kind{
      makeGlyph({.glyph = 1, .width = 4, .height = 4, .kind = GlyphRasterKind::sdf}),
      makeGlyph({.glyph = 2, .width = 4, .height = 4, .kind = GlyphRasterKind::sdf})};
  const auto sdf_plan =
      planAtlas(makePackItems(bitmapsOf(wrong_kind), rastersOf(wrong_kind)).value(), sdf_options);
  wrong_kind[1].bitmap.kind = GlyphRasterKind::psdf;
  wrong_kind[1].raster.kind = GlyphRasterKind::psdf;
  failsWith(blitAtlas(sdf_plan.value(), bitmapsOf(wrong_kind), rastersOf(wrong_kind), sdf_options),
            PackError::kind_mismatch, "bitmap 1",
            "blitAtlas refuses a later bitmap of another kind");
  // The entry limit applies to bitmaps before items are built.
  PackOptions tight = options;
  tight.limits.max_entries = 1;
  check(hasError(packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), tight), PackError::limit_exceeded),
        "packAtlas checks max_entries on the bitmaps");
  // An empty plan blits to an empty atlas.
  const auto empty =
      blitAtlas(GlyphAtlas{.kind = GlyphRasterKind::coverage, .page_extent = {16, 16}},
                std::span<const GlyphBitmap>{}, std::span<const RasterKey>{}, options);
  check(empty && empty->pages.empty() && empty->entries.empty(), "an empty plan stays empty");
}

void inputOrderAndPages() {
  // pixels do not depend on the input order either, over several pages
  std::vector<Glyph> glyphs;
  for (std::uint32_t i = 1; i <= 14; ++i)
    glyphs.push_back(
        makeGlyph({.glyph = i, .width = 2 + (i % 5), .height = 2 + (i % 4), .seed = i}));
  const PackOptions options = makeOptions({.padding = 1,
                                           .page_width = 12,
                                           .page_height = 12,
                                           .max_pages = 8,
                                           .fill = PadFill::replicate_edge});
  const auto reference = packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options);
  if (!check(reference.has_value() && reference->pages.size() >= 2, "a multi-page atlas packs"))
    return;
  checkPixels(*reference, glyphs, PadFill::replicate_edge, "multi page");
  std::uint64_t state = 99;
  for (int round = 0; round < 30; ++round) {
    for (std::size_t i = glyphs.size() - 1; i > 0; --i) {
      state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
      std::swap(glyphs[i], glyphs[(state >> 33U) % (i + 1)]);
    }
    const auto again = packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options);
    if (!(again && sameAtlas(*again, *reference))) {
      check(false, "shuffled bitmaps give identical pages (round " + std::to_string(round) + ")");
      break;
    }
  }
  check(reference->pages.back().extent == ImageExtent{12, 12, 1}, "the last page is not trimmed");
}

// A packer that stacks the items in one column, in input order.
struct ColumnPacker {
  int mode = 0;
  GlyphAtlas operator()(std::span<const PackItem> items, const PackOptions &options) const {
    return build(items, options);
  }
  [[nodiscard]] GlyphAtlas build(std::span<const PackItem> items,
                                 const PackOptions &options) const {
    GlyphAtlas atlas;
    atlas.kind = options.kind;
    atlas.page_extent = options.policy.page_extent;
    atlas.df = options.df;
    const std::uint32_t pad = options.policy.padding_px;
    std::uint32_t y = 0;
    for (const PackItem &item : items) {
      GlyphAtlasEntry entry;
      entry.raster = item.raster;
      entry.bearing_x_px = item.bearing_x_px;
      entry.bearing_y_px = item.bearing_y_px;
      const std::uint32_t rect_w = item.width + (2 * pad);
      const std::uint32_t rect_h = item.height + (2 * pad);
      entry.rect = AtlasRect{mode == 2 ? options.policy.page_extent.width : 0U, y, rect_w, rect_h};
      entry.content = AtlasRect{entry.rect.x + pad, y + pad, item.width, item.height};
      if (mode == 3)
        entry.rect = entry.content; // padding ignored
      if (mode == 6)
        entry.bearing_x_px += 1;
      if (mode != 1)
        y += rect_h;
      atlas.entries.push_back(entry);
    }
    if (mode == 4)
      atlas.entries.pop_back();
    if (mode == 5)
      atlas.pages.emplace_back();
    if (mode == 7 && atlas.entries.size() > 1)
      atlas.entries.back() = atlas.entries.front();
    if (mode == 8)
      atlas.entries.back().raster.glyph.glyph = GlyphId{4242};
    if (mode == 9)
      atlas.entries.back().page = 99;
    if (mode == 10)
      atlas.kind = GlyphRasterKind::sdf;
    if (mode == 11)
      atlas.page_extent.width += 1;
    return atlas;
  }
};

void injectedPacker() {
  const PackOptions options = makeOptions({.padding = 1, .page_width = 32, .page_height = 32});
  const std::vector<PackItem> items{itemOf(1, 4, 4), itemOf(2, 3, 5), itemOf(3, 6, 2)};

  ColumnPacker good;
  const auto accepted = planAtlas(items, options, AtlasPackerView::bind(good));
  if (check(accepted.has_value(), "a conforming custom packer is accepted")) {
    check(accepted->entries.size() == 3 && accepted->entries[0].raster == items[0].raster,
          "the custom packer's order is kept");
    check(validate(*accepted, AtlasValidateOptions{defaultAtlasLimits(), true}).has_value(),
          "the accepted atlas validates");
  }

  // through packAtlas with pixels, the custom plan is blitted
  const std::vector<Glyph> glyphs{makeGlyph({.glyph = 1, .width = 4, .height = 4}),
                                  makeGlyph({.glyph = 2, .width = 3, .height = 5, .seed = 2})};
  const auto packed =
      packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options, AtlasPackerView::bind(good));
  if (check(packed.has_value(), "packAtlas with a custom packer"))
    checkPixels(*packed, glyphs, PadFill::zero, "custom packer");

  struct Mode {
    int mode;
    const char *name;
    const char *text;
  };
  const std::array<Mode, 11> rejected{{
      {1, "overlapping entries", "validate(GlyphAtlas) failed"},
      {2, "entries outside the page", "validate(GlyphAtlas) failed"},
      {3, "a rect without padding", "rect is not content grown by padding_px"},
      {4, "a missing entry", "differ in count"},
      {5, "pixels in a plan", "pages is not empty"},
      {6, "changed bearings", "bearings differ"},
      {7, "a repeated entry", "repeats the raster key"},
      {8, "an unknown raster key", "no item has"},
      {9, "a page past max_pages", "max_pages"},
      {10, "another kind", "atlas.kind"},
      {11, "another page extent", "page_extent"},
  }};
  for (const Mode &testcase : rejected) {
    ColumnPacker bad{testcase.mode};
    const auto result = planAtlas(items, options, AtlasPackerView::bind(bad));
    check(hasError(result, PackError::invalid_pack_result) &&
              result.error().detail().find(testcase.text) != std::string::npos,
          std::string("a custom packer with ") + testcase.name +
              " is invalid_pack_result (detail '" +
              (result ? std::string("<success>") : result.error().detail()) + "')");
  }

  // The inputs are checked before the packer sees them.
  int calls = 0;
  auto counting = [&calls](std::span<const PackItem> given, const PackOptions &opts) {
    ++calls;
    return terreate::Result<GlyphAtlas>(ColumnPacker{}.build(given, opts));
  };
  const auto refused = planAtlas(std::array{itemOf(1, 2, 2), itemOf(1, 3, 3)}, options,
                                 AtlasPackerView::bind(counting));
  check(hasError(refused, PackError::duplicate_item) && calls == 0,
        "duplicates never reach the packer");

  AtlasPackerView unbound;
  check(!unbound, "a default view is unbound");
  check(hasError(planAtlas(items, options, unbound), PackError::packer_not_bound),
        "an unbound view is packer_not_bound");
  auto thrower = [](std::span<const PackItem>,
                    const PackOptions &) -> terreate::Result<GlyphAtlas> {
    throw std::runtime_error("boom");
  };
  failsWith(planAtlas(items, options, AtlasPackerView::bind(thrower)), PackError::packer_failed,
            "boom", "a throwing packer is packer_failed");
  auto failing = [](std::span<const PackItem>,
                    const PackOptions &) -> terreate::Result<GlyphAtlas> {
    return std::unexpected(terreate::Error{make_error_code(PackError::atlas_full), "mine", "x"});
  };
  check(hasError(planAtlas(items, options, AtlasPackerView::bind(failing)), PackError::atlas_full),
        "an error of the packer is returned as it is");

  check(checkPackResult(*accepted, items, options).has_value(),
        "checkPackResult accepts a conforming atlas on its own");
}

void performance() {
  std::vector<PackItem> items;
  std::uint64_t state = 7;
  for (std::uint32_t i = 1; i <= 20'000; ++i) {
    state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
    const auto width = static_cast<std::uint32_t>(4 + ((state >> 33U) % 17));
    const auto height = static_cast<std::uint32_t>(4 + ((state >> 45U) % 17));
    items.push_back(itemOf(i, width, height));
  }
  const PackOptions options =
      makeOptions({.padding = 1, .page_width = 512, .page_height = 512, .max_pages = 64});
  const auto start = std::chrono::steady_clock::now();
  const auto atlas = planAtlas(items, options);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  if (!check(atlas.has_value(), "20000 items pack"))
    return;
  check(atlas->entries.size() == 20'000, "20000 entries");
  check(elapsed < std::chrono::seconds(20), "20000 items pack within a generous bound");
  std::uint32_t last_page = 0;
  for (const GlyphAtlasEntry &entry : atlas->entries)
    last_page = std::max(last_page, entry.page);
  std::fprintf(stderr, "%s: info: 20000 items packed into %u page(s) in %lld ms\n", test_name,
               last_page + 1U,
               static_cast<long long>(
                   std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
}

// FNV-1a of the pages of a fixed pack, so that a change of the layout or of the pixels (and any
// difference between compilers or platforms) is noticed. The constant was captured under Nix GCC
// and must be the same under Debian GCC.
void goldenHash() {
  std::vector<Glyph> glyphs;
  for (std::uint32_t i = 1; i <= 40; ++i)
    glyphs.push_back(makeGlyph({.glyph = i,
                                .width = 3 + ((i * 7) % 9),
                                .height = 3 + ((i * 5) % 8),
                                .seed = i,
                                .kind = GlyphRasterKind::sdf,
                                .format = PixelFormat::r8,
                                .extra_pitch = i % 3}));
  const PackOptions options = makeOptions({.padding = 1,
                                           .page_width = 48,
                                           .page_height = 48,
                                           .max_pages = 4,
                                           .kind = GlyphRasterKind::sdf,
                                           .fill = PadFill::replicate_edge});
  const auto atlas = packAtlas(bitmapsOf(glyphs), rastersOf(glyphs), options);
  if (!check(atlas.has_value(), "the golden pack succeeds"))
    return;
  std::uint64_t hash = 14695981039346656037ULL;
  for (const ImageData &page : atlas->pages)
    hash = fnv1a(hash, page.data);
  for (const GlyphAtlasEntry &entry : atlas->entries) {
    const std::array<std::uint32_t, 9> numbers{entry.raster.glyph.glyph.value,
                                               entry.page,
                                               entry.rect.x,
                                               entry.rect.y,
                                               entry.rect.w,
                                               entry.rect.h,
                                               entry.content.x,
                                               entry.content.y,
                                               static_cast<std::uint32_t>(entry.bearing_x_px)};
    for (const std::uint32_t number : numbers) {
      Bytes bytes;
      for (std::uint32_t shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::byte>((number >> shift) & 0xFFU));
      hash = fnv1a(hash, bytes);
    }
  }
  constexpr std::uint64_t golden = 0xe95e42ecc25294fcULL;
  std::fprintf(stderr, "%s: info: golden hash 0x%016llx pages %zu\n", test_name,
               static_cast<unsigned long long>(hash), atlas->pages.size());
  check(hash == golden, "the golden hash of the fixed pack");
}

} // namespace

static int run() {
  errorValues();
  exactSinglePageLayout();
  permutationInvariance();
  multiPage();
  exactFitAndTooLarge();
  duplicatesAndInvalidInput();
  optionRules();
  paddingArithmetic();
  blitHandComputed();
  blitFormats();
  paddedPitchInput();
  mixedInputs();
  blitPlanRules();
  inputOrderAndPages();
  injectedPacker();
  performance();
  goldenHash();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: glyph-pack=PASS\n", test_name);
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
