#include <terreate/asset/glyph_pack.hpp>

#include <algorithm>
#include <cstring>
#include <exception>
#include <limits>
#include <new>
#include <string>

namespace terreate::asset {
namespace {

class PackErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.glyph_pack"; }
  std::string message(int value) const override {
    switch (static_cast<PackError>(value)) {
    case PackError::atlas_full:
      return "the items need more pages than the policy allows";
    case PackError::glyph_too_large:
      return "an item with its padding does not fit an empty page";
    case PackError::mixed_format:
      return "the bitmaps differ in pixel format, interpretation or alpha mode";
    case PackError::mixed_distance_field_info:
      return "the bitmaps differ in their distance-field info, or from the options";
    case PackError::invalid_option:
      return "a pack option breaks a rule";
    case PackError::invalid_pack_item:
      return "a pack item breaks a rule or does not match its bitmap";
    case PackError::duplicate_item:
      return "two items have the same raster key";
    case PackError::invalid_pack_result:
      return "the atlas a packer returned does not conform";
    case PackError::kind_mismatch:
      return "a glyph kind differs from the pack options or its raster key";
    case PackError::limit_exceeded:
      return "a count is above its limit";
    case PackError::invalid_plan:
      return "the plan cannot be blitted with these bitmaps and options";
    case PackError::packer_not_bound:
      return "no atlas packer is bound";
    case PackError::packer_failed:
      return "the atlas packer threw an exception";
    case PackError::size_overflow:
      return "a computed size does not fit its type";
    }
    return "unknown glyph_pack error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
Error makeError(PackError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(PackError error, const char *operation, const std::string &detail) {
  return std::unexpected(makeError(error, operation, detail));
}

std::string str(std::uint64_t value) { return std::to_string(value); }

std::string describe(const RasterKey &key) {
  return "font " + str(key.glyph.font.value) + " glyph " + str(key.glyph.glyph.value) + " em_q6 " +
         str(key.em_q6);
}

std::string itemName(std::size_t index, const RasterKey &key) {
  return "item " + str(index) + " (" + describe(key) + ")";
}

// "category: message: detail" of an underlying error, for a wrapped failure.
std::string cause(const Error &error) {
  std::string text = error.code().category().name();
  text += ": ";
  text += error.code().message();
  if (!error.detail().empty()) {
    text += ": ";
    text += error.detail();
  }
  return text;
}

bool isKindEnumerator(GlyphRasterKind kind) noexcept {
  switch (kind) {
  case GlyphRasterKind::coverage:
  case GlyphRasterKind::sdf:
  case GlyphRasterKind::psdf:
  case GlyphRasterKind::msdf:
  case GlyphRasterKind::mtsdf:
  case GlyphRasterKind::color_bgra:
    return true;
  }
  return false;
}

bool fitsInt32(std::int64_t value) noexcept {
  return value >= std::numeric_limits<std::int32_t>::min() &&
         value <= std::numeric_limits<std::int32_t>::max();
}

// The checks of PackOptions shared by every entry point.
terreate::Result<void> checkOptions(const PackOptions &options) {
  constexpr const char *op = "PackOptions";
  if (options.algorithm != PackAlgorithm::shelf)
    return fail(PackError::invalid_option, op, "algorithm is not an enumerator");
  if (options.fill != PadFill::zero && options.fill != PadFill::replicate_edge)
    return fail(PackError::invalid_option, op, "fill is not an enumerator");
  if (!isKindEnumerator(options.kind))
    return fail(PackError::invalid_option, op, "kind is not an enumerator");
  if (isDistanceFieldKind(options.kind) && !options.df)
    return fail(PackError::invalid_option, op, "df is missing for a distance-field kind");
  if (!isDistanceFieldKind(options.kind) && options.df)
    return fail(PackError::invalid_option, op, "df is present for a kind without a field");
  if (const auto &df = options.df; df) {
    if (auto info = validate(*df); !info)
      return info;
  }
  return validate(options.policy, options.limits);
}

terreate::Result<void> checkItems(std::span<const PackItem> items, const PackOptions &options) {
  constexpr const char *op = "PackItem";
  if (items.size() > options.limits.max_entries)
    return fail(PackError::limit_exceeded, op,
                "items (" + str(items.size()) + ") are above max_entries " +
                    str(options.limits.max_entries));
  for (std::size_t i = 0; i < items.size(); ++i) {
    const PackItem &item = items[i];
    const std::string name = itemName(i, item.raster);
    if (!item.raster.glyph.font.valid())
      return fail(PackError::invalid_pack_item, op, name + ": font id is 0");
    if (item.raster.em_q6 == 0)
      return fail(PackError::invalid_pack_item, op, name + ": em_q6 is 0");
    if (item.raster.kind != options.kind)
      return fail(PackError::kind_mismatch, op, name + ": kind differs from options.kind");
    if (item.width == 0 || item.height == 0)
      return fail(PackError::invalid_pack_item, op, name + ": width or height is 0");
    if (!fitsInt32(std::int64_t{item.bearing_x_px} + std::int64_t{item.width}))
      return fail(PackError::invalid_pack_item, op,
                  name + ": bearing_x_px + width does not fit 32 bits");
    if (!fitsInt32(std::int64_t{item.bearing_y_px} + std::int64_t{item.height}))
      return fail(PackError::invalid_pack_item, op,
                  name + ": bearing_y_px + height does not fit 32 bits");
  }
  return {};
}

// Item indices ordered by (RasterKey, index).
std::vector<std::size_t> orderByKey(std::span<const PackItem> items) {
  std::vector<std::size_t> order(items.size());
  for (std::size_t i = 0; i < order.size(); ++i)
    order[i] = i;
  std::ranges::sort(order, [&items](std::size_t a, std::size_t b) {
    if (items[a].raster != items[b].raster)
      return items[a].raster < items[b].raster;
    return a < b;
  });
  return order;
}

terreate::Result<void> checkDuplicates(std::span<const PackItem> items,
                                       const std::vector<std::size_t> &by_key) {
  for (std::size_t k = 1; k < by_key.size(); ++k) {
    const std::size_t a = by_key[k - 1];
    const std::size_t b = by_key[k];
    if (items[a].raster == items[b].raster)
      return fail(PackError::duplicate_item, "PackItem",
                  "items " + str(a) + " and " + str(b) + " have the same raster key (" +
                      describe(items[a].raster) + ")");
  }
  return {};
}

// Whether the item, with its padding on four sides, is larger than the page; its rect size.
struct RectSize {
  std::uint64_t w;
  std::uint64_t h;
};

RectSize rectSize(const PackItem &item, std::uint32_t padding) {
  return {std::uint64_t{item.width} + (std::uint64_t{2} * padding),
          std::uint64_t{item.height} + (std::uint64_t{2} * padding)};
}

// All the input checks of planAtlas, in the documented order.
terreate::Result<void> validateInputs(std::span<const PackItem> items, const PackOptions &options) {
  if (auto checked = checkOptions(options); !checked)
    return checked;
  if (auto checked = checkItems(items, options); !checked)
    return checked;
  if (auto checked = checkDuplicates(items, orderByKey(items)); !checked)
    return checked;
  const AtlasExtent page = options.policy.page_extent;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const RectSize size = rectSize(items[i], options.policy.padding_px);
    if (size.w > page.width || size.h > page.height)
      return fail(PackError::glyph_too_large, "PackItem",
                  itemName(i, items[i].raster) + ": " + str(size.w) + "x" + str(size.h) +
                      " with padding does not fit a " + str(page.width) + "x" + str(page.height) +
                      " page");
  }
  return {};
}

struct Shelf {
  std::uint32_t y;
  std::uint32_t height;
  std::uint32_t cursor;
};

struct ShelfPage {
  std::vector<Shelf> shelves;
  std::uint32_t next_y = 0;
};

struct Placement {
  std::uint32_t page;
  std::uint32_t x;
  std::uint32_t y;
};

// First fit by page; on a page the topmost shelf with room, else a new shelf. `rw` and `rh` are
// at most the page size.
std::optional<Placement> placeOnPages(std::vector<ShelfPage> &pages, const AtlasExtent &extent,
                                      const RectSize &size) {
  const auto rw = static_cast<std::uint32_t>(size.w);
  const auto rh = static_cast<std::uint32_t>(size.h);
  for (std::size_t p = 0; p < pages.size(); ++p) {
    ShelfPage &page = pages[p];
    for (Shelf &shelf : page.shelves) {
      if (shelf.height >= rh && extent.width - shelf.cursor >= rw) {
        const Placement placed{static_cast<std::uint32_t>(p), shelf.cursor, shelf.y};
        shelf.cursor += rw;
        return placed;
      }
    }
    if (extent.height - page.next_y >= rh) {
      const Placement placed{static_cast<std::uint32_t>(p), 0, page.next_y};
      page.shelves.push_back(Shelf{page.next_y, rh, rw});
      page.next_y += rh;
      return placed;
    }
  }
  return std::nullopt;
}

// The shelf algorithm on validated inputs.
terreate::Result<GlyphAtlas> placeShelf(std::span<const PackItem> items,
                                        const PackOptions &options) {
  const AtlasPackPolicy &policy = options.policy;
  std::vector<std::size_t> order(items.size());
  for (std::size_t i = 0; i < order.size(); ++i)
    order[i] = i;
  std::ranges::sort(order, [&items](std::size_t a, std::size_t b) {
    const PackItem &left = items[a];
    const PackItem &right = items[b];
    if (left.height != right.height)
      return left.height > right.height;
    if (left.width != right.width)
      return left.width > right.width;
    return left.raster < right.raster;
  });

  GlyphAtlas atlas;
  atlas.kind = options.kind;
  atlas.page_extent = policy.page_extent;
  atlas.df = options.df;
  atlas.entries.reserve(items.size());
  std::vector<ShelfPage> pages;
  for (const std::size_t index : order) {
    const PackItem &item = items[index];
    const RectSize size = rectSize(item, policy.padding_px);
    std::optional<Placement> placed = placeOnPages(pages, policy.page_extent, size);
    if (!placed) {
      if (pages.size() >= policy.max_pages)
        return fail(PackError::atlas_full, "packShelf",
                    itemName(index, item.raster) + " does not fit in " + str(policy.max_pages) +
                        " page(s) of " + str(policy.page_extent.width) + "x" +
                        str(policy.page_extent.height));
      pages.emplace_back();
      placed = placeOnPages(pages, policy.page_extent, size);
    }
    if (!placed)
      return fail(PackError::atlas_full, "packShelf",
                  itemName(index, item.raster) + " could not be placed on an empty page");
    const Placement at = *placed;
    GlyphAtlasEntry entry;
    entry.raster = item.raster;
    entry.page = at.page;
    entry.rect = AtlasRect{at.x, at.y, static_cast<std::uint32_t>(size.w),
                           static_cast<std::uint32_t>(size.h)};
    entry.content =
        AtlasRect{at.x + policy.padding_px, at.y + policy.padding_px, item.width, item.height};
    entry.bearing_x_px = item.bearing_x_px;
    entry.bearing_y_px = item.bearing_y_px;
    atlas.entries.push_back(std::move(entry));
  }
  return atlas;
}

terreate::Result<GlyphAtlas> checked(terreate::Result<GlyphAtlas> atlas,
                                     std::span<const PackItem> items, const PackOptions &options) {
  if (!atlas)
    return atlas;
  if (auto result = checkPackResult(*atlas, items, options); !result)
    return std::unexpected(result.error());
  return atlas;
}

} // namespace

auto glyph_pack_error_category() noexcept -> const std::error_category & {
  static const PackErrorCategory category;
  return category;
}

auto make_error_code(PackError error) noexcept -> std::error_code {
  return {static_cast<int>(error), glyph_pack_error_category()};
}

auto AtlasPackerView::pack(std::span<const PackItem> items, const PackOptions &options) const
    -> terreate::Result<GlyphAtlas> {
  constexpr const char *op = "AtlasPackerView::pack";
  if (callback_ == nullptr)
    return fail(PackError::packer_not_bound, op, "the view has no bound packer");
  try {
    return callback_(items, options, state_);
  } catch (const std::bad_alloc &) {
    throw;
  } catch (const std::exception &error) {
    return fail(PackError::packer_failed, op, error.what());
  } catch (...) {
    return fail(PackError::packer_failed, op, "unknown exception");
  }
}

auto makePackItems(std::span<const GlyphBitmap> bitmaps, std::span<const RasterKey> rasters)
    -> terreate::Result<std::vector<PackItem>> {
  constexpr const char *op = "makePackItems";
  if (bitmaps.size() != rasters.size())
    return fail(PackError::invalid_pack_item, op,
                "bitmaps (" + str(bitmaps.size()) + ") and rasters (" + str(rasters.size()) +
                    ") differ in length");
  std::vector<PackItem> items;
  items.reserve(bitmaps.size());
  for (std::size_t i = 0; i < bitmaps.size(); ++i) {
    const GlyphBitmap &bitmap = bitmaps[i];
    const std::string name = "bitmap " + str(i);
    if (auto valid = validate(bitmap); !valid)
      return std::unexpected(valid.error());
    if (!(rasters[i].glyph == bitmap.key))
      return fail(PackError::invalid_pack_item, op,
                  name + ": rasters[" + str(i) + "].glyph is not the key of the bitmap");
    if (rasters[i].kind != bitmap.kind)
      return fail(PackError::kind_mismatch, op,
                  name + ": rasters[" + str(i) + "].kind differs from the bitmap kind");
    const GlyphBitmap &first = bitmaps.front();
    if (bitmap.image.format != first.image.format ||
        bitmap.image.interpretation != first.image.interpretation ||
        bitmap.image.alpha != first.image.alpha)
      return fail(PackError::mixed_format, op,
                  name + ": format, interpretation or alpha differs from bitmap 0");
    if (bitmap.df != first.df)
      return fail(PackError::mixed_distance_field_info, op, name + ": df differs from bitmap 0");
    items.push_back(PackItem{rasters[i], bitmap.image.extent.width, bitmap.image.extent.height,
                             bitmap.bearing_x_px, bitmap.bearing_y_px});
  }
  if (auto dup = checkDuplicates(items, orderByKey(items)); !dup)
    return std::unexpected(dup.error());
  return items;
}

auto packShelf(std::span<const PackItem> items, const PackOptions &options)
    -> terreate::Result<GlyphAtlas> {
  if (auto inputs = validateInputs(items, options); !inputs)
    return std::unexpected(inputs.error());
  return placeShelf(items, options);
}

auto checkPackResult(const GlyphAtlas &atlas, std::span<const PackItem> items,
                     const PackOptions &options) -> terreate::Result<void> {
  constexpr const char *op = "checkPackResult";
  const auto bad = [](const std::string &detail) {
    return fail(PackError::invalid_pack_result, op, detail);
  };
  if (auto valid = checkOptions(options); !valid)
    return valid;
  const std::vector<std::size_t> by_key = orderByKey(items);
  if (auto dup = checkDuplicates(items, by_key); !dup)
    return dup;

  const AtlasPackPolicy &policy = options.policy;
  if (atlas.kind != options.kind)
    return bad("atlas.kind differs from options.kind");
  if (atlas.page_extent != policy.page_extent)
    return bad("atlas.page_extent differs from policy.page_extent");
  if (atlas.df != options.df)
    return bad("atlas.df differs from options.df");
  if (!atlas.pages.empty())
    return bad("a pack plan has no pixels, but atlas.pages is not empty");
  if (atlas.entries.size() != items.size())
    return bad("entries (" + str(atlas.entries.size()) + ") and items (" + str(items.size()) +
               ") differ in count");

  const std::uint64_t padding = policy.padding_px;
  std::vector<bool> seen(items.size(), false);
  for (std::size_t e = 0; e < atlas.entries.size(); ++e) {
    const GlyphAtlasEntry &entry = atlas.entries[e];
    const std::string where = "entries[" + str(e) + "]";
    const auto found = std::ranges::lower_bound(
        by_key, entry.raster, std::ranges::less{},
        [&items](std::size_t index) -> const RasterKey & { return items[index].raster; });
    if (found == by_key.end() || items[*found].raster != entry.raster)
      return bad(where + " (" + describe(entry.raster) + ") has a raster key no item has");
    const std::size_t index = *found;
    if (seen[index])
      return bad(where + " repeats the raster key of item " + str(index));
    seen[index] = true;
    const PackItem &item = items[index];
    const std::string which = where + " (item " + str(index) + ")";
    if (entry.content.w != item.width || entry.content.h != item.height)
      return bad(which + ": content size is not the item's size");
    if (entry.bearing_x_px != item.bearing_x_px || entry.bearing_y_px != item.bearing_y_px)
      return bad(which + ": bearings differ from the item's");
    if (std::uint64_t{entry.rect.x} + padding != entry.content.x ||
        std::uint64_t{entry.rect.y} + padding != entry.content.y ||
        std::uint64_t{entry.rect.w} != std::uint64_t{item.width} + (2 * padding) ||
        std::uint64_t{entry.rect.h} != std::uint64_t{item.height} + (2 * padding))
      return bad(which + ": rect is not content grown by padding_px " + str(padding) +
                 " on all sides");
    if (entry.page >= policy.max_pages)
      return bad(which + ": page " + str(entry.page) + " is not below policy.max_pages " +
                 str(policy.max_pages));
  }
  if (auto valid = validate(atlas, AtlasValidateOptions{options.limits, true}); !valid)
    return bad("validate(GlyphAtlas) failed: " + cause(valid.error()));
  return {};
}

auto planAtlas(std::span<const PackItem> items, const PackOptions &options)
    -> terreate::Result<GlyphAtlas> {
  if (auto inputs = validateInputs(items, options); !inputs)
    return std::unexpected(inputs.error());
  switch (options.algorithm) {
  case PackAlgorithm::shelf:
    return checked(placeShelf(items, options), items, options);
  }
  return fail(PackError::invalid_option, "planAtlas", "algorithm is not an enumerator");
}

auto planAtlas(std::span<const PackItem> items, const PackOptions &options, AtlasPackerView packer)
    -> terreate::Result<GlyphAtlas> {
  if (auto inputs = validateInputs(items, options); !inputs)
    return std::unexpected(inputs.error());
  return checked(packer.pack(items, options), items, options);
}

namespace {

// Copies one pixel of `px` bytes inside a page.
void copyPixel(std::vector<std::byte> &data, std::size_t from, std::size_t to, std::size_t px) {
  std::memcpy(data.data() + to, data.data() + from, px);
}

// Fills the gutter of `entry` on `page` with the nearest content pixel.
void replicateEdges(ImageData &page, const ImageSubresource &sub, const GlyphAtlasEntry &entry) {
  const std::size_t px = byteSize(page.format);
  const auto at = [&sub, px](std::uint32_t x, std::uint32_t y) {
    return sub.offset + (static_cast<std::size_t>(y) * sub.row_pitch) +
           (static_cast<std::size_t>(x) * px);
  };
  const AtlasRect &rect = entry.rect;
  const AtlasRect &content = entry.content;
  const auto last_x = static_cast<std::uint32_t>(content.right() - 1);
  const auto last_y = static_cast<std::uint32_t>(content.bottom() - 1);
  const auto rect_end_x = static_cast<std::uint32_t>(rect.right());
  const auto rect_end_y = static_cast<std::uint32_t>(rect.bottom());
  for (std::uint32_t y = rect.y; y < rect_end_y; ++y) {
    const std::uint32_t sy = std::clamp(y, content.y, last_y);
    for (std::uint32_t x = rect.x; x < rect_end_x; ++x) {
      if (y == sy && x >= content.x && x <= last_x)
        continue; // a content pixel
      const std::uint32_t sx = std::clamp(x, content.x, last_x);
      copyPixel(page.data, at(sx, sy), at(x, y), px);
    }
  }
}

} // namespace

// The entry limit, checked on the bitmaps before anything is built from them.
static terreate::Result<void> checkBitmapCount(std::size_t count, const PackOptions &options) {
  if (count > options.limits.max_entries)
    return fail(PackError::limit_exceeded, "makePackItems",
                "bitmaps (" + str(count) + ") are above max_entries " +
                    str(options.limits.max_entries));
  return {};
}

auto blitAtlas(GlyphAtlas plan, std::span<const GlyphBitmap> bitmaps,
               std::span<const RasterKey> rasters, const PackOptions &options)
    -> terreate::Result<GlyphAtlas> {
  constexpr const char *op = "blitAtlas";
  if (auto valid = checkOptions(options); !valid)
    return std::unexpected(valid.error());
  if (auto count = checkBitmapCount(bitmaps.size(), options); !count)
    return std::unexpected(count.error());
  auto made = makePackItems(bitmaps, rasters);
  if (!made)
    return std::unexpected(made.error());
  const std::vector<PackItem> &items = *made;
  for (std::size_t i = 0; i < bitmaps.size(); ++i)
    if (bitmaps[i].kind != options.kind)
      return fail(PackError::kind_mismatch, op,
                  "bitmap " + str(i) + ": kind differs from options.kind");
  if (!bitmaps.empty()) {
    // makePackItems made every df equal to bitmap 0's.
    if (bitmaps.front().df != options.df)
      return fail(PackError::mixed_distance_field_info, op,
                  "the bitmaps' df differs from options.df");
  }
  if (!plan.pages.empty())
    return fail(PackError::invalid_plan, op, "the plan already has pixels (pages is not empty)");
  if (auto conforming = checkPackResult(plan, items, options); !conforming)
    return fail(PackError::invalid_plan, op, cause(conforming.error()));
  if (plan.entries.empty())
    return plan;

  // Pair every entry with its bitmap.
  const std::vector<std::size_t> by_key = orderByKey(items);
  std::vector<std::size_t> bitmap_of(plan.entries.size(), 0);
  std::uint32_t max_page = 0;
  for (std::size_t e = 0; e < plan.entries.size(); ++e) {
    const auto found = std::ranges::lower_bound(
        by_key, plan.entries[e].raster, std::ranges::less{},
        [&items](std::size_t index) -> const RasterKey & { return items[index].raster; });
    if (found == by_key.end())
      return fail(PackError::invalid_plan, op,
                  "entries[" + str(e) + "] has no bitmap"); // checkPackResult rules this out
    bitmap_of[e] = *found;
    max_page = std::max(max_page, plan.entries[e].page);
  }

  // Page layout and sizes, checked before the allocation.
  const GlyphBitmap &first = bitmaps.front();
  const std::uint64_t page_count = std::uint64_t{max_page} + 1;
  auto layout = packedLayout(first.image.format,
                             ImageExtent{plan.page_extent.width, plan.page_extent.height, 1}, 1, 1);
  if (!layout)
    return fail(PackError::size_overflow, op,
                "a page does not fit std::size_t: " + cause(layout.error()));
  const auto max_bytes = std::numeric_limits<std::size_t>::max();
  if (layout->byte_size != 0 && page_count > max_bytes / layout->byte_size)
    return fail(PackError::size_overflow, op, "the pages do not fit std::size_t");

  plan.pages.reserve(static_cast<std::size_t>(page_count));
  for (std::uint64_t p = 0; p < page_count; ++p) {
    ImageData page;
    page.format = first.image.format;
    page.interpretation = first.image.interpretation;
    page.alpha = first.image.alpha;
    page.extent = ImageExtent{plan.page_extent.width, plan.page_extent.height, 1};
    page.array_layers = 1;
    page.mip_levels = 1;
    page.data.assign(layout->byte_size, std::byte{0});
    page.subresources = layout->subresources;
    plan.pages.push_back(std::move(page));
  }

  const std::size_t px = byteSize(first.image.format);
  const ImageSubresource &dst_sub = layout->subresources.front();
  for (std::size_t e = 0; e < plan.entries.size(); ++e) {
    const GlyphAtlasEntry &entry = plan.entries[e];
    const std::size_t b = bitmap_of[e];
    const GlyphBitmap &bitmap = bitmaps[b];
    ImageData &page = plan.pages[entry.page];
    const ImageSubresource *src_sub = bitmap.image.find(0, 0);
    auto src = bitmap.image.bytes(0, 0);
    if (src_sub == nullptr || !src)
      return fail(PackError::invalid_pack_item, op,
                  "bitmap " + str(b) + " has no readable pixels at mip 0 layer 0");
    const std::size_t row_bytes = static_cast<std::size_t>(entry.content.w) * px;
    for (std::uint32_t row = 0; row < entry.content.h; ++row) {
      const std::byte *from = src->data() + (static_cast<std::size_t>(row) * src_sub->row_pitch);
      const std::size_t to = dst_sub.offset +
                             (static_cast<std::size_t>(entry.content.y + row) * dst_sub.row_pitch) +
                             (static_cast<std::size_t>(entry.content.x) * px);
      std::memcpy(page.data.data() + to, from, row_bytes);
    }
    if (options.fill == PadFill::replicate_edge)
      replicateEdges(page, dst_sub, entry);
  }

  if (auto valid = validate(plan, AtlasValidateOptions{options.limits, false}); !valid)
    return fail(PackError::invalid_pack_result, op,
                "the blitted atlas failed validate(): " + cause(valid.error()));
  return plan;
}

auto packAtlas(std::span<const GlyphBitmap> bitmaps, std::span<const RasterKey> rasters,
               const PackOptions &options) -> terreate::Result<GlyphAtlas> {
  if (auto count = checkBitmapCount(bitmaps.size(), options); !count)
    return std::unexpected(count.error());
  auto items = makePackItems(bitmaps, rasters);
  if (!items)
    return std::unexpected(items.error());
  auto plan = planAtlas(*items, options);
  if (!plan)
    return plan;
  return blitAtlas(std::move(*plan), bitmaps, rasters, options);
}

auto packAtlas(std::span<const GlyphBitmap> bitmaps, std::span<const RasterKey> rasters,
               const PackOptions &options, AtlasPackerView packer) -> terreate::Result<GlyphAtlas> {
  if (auto count = checkBitmapCount(bitmaps.size(), options); !count)
    return std::unexpected(count.error());
  auto items = makePackItems(bitmaps, rasters);
  if (!items)
    return std::unexpected(items.error());
  auto plan = planAtlas(*items, options, packer);
  if (!plan)
    return plan;
  return blitAtlas(std::move(*plan), bitmaps, rasters, options);
}

} // namespace terreate::asset
