#include <terreate/asset/glyph_atlas.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace terreate::asset {
namespace {

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
Error makeError(FontError error, const char *operation, const std::string &detail) {
  try {
    return Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(FontError error, const char *operation, const std::string &detail) {
  return std::unexpected(makeError(error, operation, detail));
}

std::string str(std::uint64_t value) { return std::to_string(value); }
std::string str(std::int64_t value) { return std::to_string(value); }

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

const char *kindName(GlyphRasterKind kind) noexcept {
  switch (kind) {
  case GlyphRasterKind::coverage:
    return "coverage";
  case GlyphRasterKind::sdf:
    return "sdf";
  case GlyphRasterKind::psdf:
    return "psdf";
  case GlyphRasterKind::msdf:
    return "msdf";
  case GlyphRasterKind::mtsdf:
    return "mtsdf";
  case GlyphRasterKind::color_bgra:
    return "color_bgra";
  }
  return "<unknown kind>";
}

// The rule used by rasterKindAllows for the storage format alone (interpretation and alpha are
// checked next to it).
bool formatAllowed(GlyphRasterKind kind, PixelFormat format) noexcept {
  switch (kind) {
  case GlyphRasterKind::coverage:
    return format == PixelFormat::r8;
  case GlyphRasterKind::sdf:
  case GlyphRasterKind::psdf:
    return format == PixelFormat::r8 || format == PixelFormat::r32f;
  case GlyphRasterKind::msdf:
    return format == PixelFormat::rgb8 || format == PixelFormat::rgba8 ||
           format == PixelFormat::rgba32f;
  case GlyphRasterKind::mtsdf:
    return format == PixelFormat::rgba8 || format == PixelFormat::rgba32f;
  case GlyphRasterKind::color_bgra:
    return format == PixelFormat::rgba8;
  }
  return false;
}

terreate::Result<void> validateCustom(const std::vector<CustomEntry> &custom, const char *operation,
                                      const std::string &prefix) {
  std::unordered_set<std::string_view> seen;
  seen.reserve(custom.size());
  for (std::size_t i = 0; i < custom.size(); ++i) {
    if (custom[i].key.empty())
      return fail(FontError::invalid_custom_entry, operation,
                  prefix + "custom[" + str(std::uint64_t{i}) + "].key is empty");
    if (!seen.insert(custom[i].key).second)
      return fail(FontError::invalid_custom_entry, operation,
                  prefix + "custom key '" + custom[i].key + "' is repeated");
  }
  return {};
}

// Describes an ImageData error for a message: "<category message> (<detail>)".
std::string describe(const Error &error) {
  std::string text = error.code().message();
  if (!error.detail().empty())
    text += " (" + error.detail() + ")";
  return text;
}

// The part of the image checks shared by bitmaps and pages: one 2D layer, one mip level.
bool isSingleSurface(const ImageData &image) noexcept {
  return image.array_layers == 1 && image.mip_levels == 1 && image.extent.depth == 1;
}

bool fitsInt32(std::int64_t value) noexcept {
  return value >= std::numeric_limits<std::int32_t>::min() &&
         value <= std::numeric_limits<std::int32_t>::max();
}

// The 26.6 product `em * 64` is exact in binary64, `x + 0.5` is exact for every x that can
// still round to a non-zero result, so floor(x + 0.5) is the exact half-up rounding.
constexpr double kQ6Scale = 64.0;

// Sweep-line overlap detection for the rectangles of one page; see validate(GlyphAtlas).
// Returns the pair (later, earlier) of entry indices of the first overlap found.
struct OverlapPair {
  std::size_t later;
  std::size_t earlier;
};

struct ActiveRect {
  std::uint32_t top;
  std::uint64_t bottom;
  std::size_t index;
};

struct ByTop {
  bool operator()(const ActiveRect &a, const ActiveRect &b) const noexcept {
    return a.top != b.top ? a.top < b.top : a.index < b.index;
  }
};

std::optional<OverlapPair> findOverlap(const std::vector<GlyphAtlasEntry> &entries,
                                       const std::vector<std::size_t> &indices) {
  // Events: a rectangle starts at rect.x and ends (exclusive) at rect.right(). At an equal x the
  // ends are processed first, because rectangles are half-open and touching ones do not overlap.
  struct Event {
    std::uint64_t x;
    bool is_start;
    std::size_t index;
  };
  std::vector<Event> events;
  events.reserve(indices.size() * 2);
  for (const std::size_t i : indices) {
    events.push_back({entries[i].rect.x, true, i});
    events.push_back({entries[i].rect.right(), false, i});
  }
  std::ranges::sort(events, [](const Event &a, const Event &b) {
    if (a.x != b.x)
      return a.x < b.x;
    if (a.is_start != b.is_start)
      return !a.is_start; // ends first
    return a.index < b.index;
  });
  // While no overlap was found, the rectangles crossing the sweep line are pairwise disjoint in
  // y, so the set ordered by top edge is also ordered by bottom edge and only the two
  // neighbours of a new rectangle can overlap it.
  std::set<ActiveRect, ByTop> active;
  for (const Event &event : events) {
    const AtlasRect &rect = entries[event.index].rect;
    const ActiveRect self{rect.y, rect.bottom(), event.index};
    if (!event.is_start) {
      active.erase(self);
      continue;
    }
    const auto next = active.lower_bound(self);
    if (next != active.end() && next->top < self.bottom)
      return OverlapPair{event.index, next->index};
    if (next != active.begin()) {
      const auto previous = std::prev(next);
      if (previous->bottom > self.top)
        return OverlapPair{event.index, previous->index};
    }
    active.insert(self);
  }
  return std::nullopt;
}

} // namespace

auto defaultAtlasLimits() noexcept -> AtlasLimits { return AtlasLimits{}; }

auto rasterKindAllows(GlyphRasterKind kind, PixelFormat format, ColorInterpretation interpretation,
                      AlphaMode alpha) noexcept -> bool {
  if (!isKindEnumerator(kind) || !formatAllowed(kind, format))
    return false;
  if (kind == GlyphRasterKind::color_bgra)
    return (interpretation == ColorInterpretation::srgb ||
            interpretation == ColorInterpretation::linear) &&
           (alpha == AlphaMode::straight || alpha == AlphaMode::premultiplied);
  return interpretation == ColorInterpretation::linear && alpha == AlphaMode::none;
}

auto validate(const DistanceFieldInfo &info) -> terreate::Result<void> {
  constexpr const char *op = "validate(DistanceFieldInfo)";
  if (!std::isfinite(info.range_px) || info.range_px <= 0.0F)
    return fail(FontError::invalid_distance_field_info, op,
                "df.range_px is not finite and above 0");
  if (!std::isfinite(info.em_pixels) || info.em_pixels <= 0.0F)
    return fail(FontError::invalid_distance_field_info, op,
                "df.em_pixels is not finite and above 0");
  if (!std::isfinite(info.edge_value) || info.edge_value < 0.0F || info.edge_value > 1.0F)
    return fail(FontError::invalid_distance_field_info, op,
                "df.edge_value is not finite and within 0..1");
  return {};
}

auto validate(const GlyphBitmap &bitmap) -> terreate::Result<void> {
  constexpr const char *op = "validate(GlyphBitmap)";
  const std::string prefix = "glyph " + str(std::uint64_t{bitmap.key.font.value}) + "/" +
                             str(std::uint64_t{bitmap.key.glyph.value}) + ": ";
  if (!bitmap.key.font.valid())
    return fail(FontError::invalid_font_id, op, prefix + "key.font is 0");
  if (auto image = validate(bitmap.image); !image)
    return fail(FontError::invalid_bitmap, op,
                prefix + "image is invalid: " + describe(image.error()));
  if (!isSingleSurface(bitmap.image))
    return fail(FontError::invalid_bitmap, op,
                prefix + "image must be one 2D layer with one mip level");
  if (!isKindEnumerator(bitmap.kind))
    return fail(FontError::invalid_raster_kind, op, prefix + "kind is not an enumerator");
  if (!rasterKindAllows(bitmap.kind, bitmap.image.format, bitmap.image.interpretation,
                        bitmap.image.alpha))
    return fail(FontError::invalid_raster_kind, op,
                prefix + "kind " + kindName(bitmap.kind) +
                    " does not allow the image's format, interpretation and alpha mode");
  if (isDistanceFieldKind(bitmap.kind)) {
    if (!bitmap.df)
      return fail(FontError::missing_distance_field_info, op,
                  prefix + "kind " + kindName(bitmap.kind) + " needs df");
    if (auto info = validate(*bitmap.df); !info)
      return fail(FontError::invalid_distance_field_info, op, prefix + info.error().detail());
    const std::uint64_t twice_pad = std::uint64_t{2} * bitmap.df->pad_px;
    if (twice_pad >= bitmap.image.extent.width || twice_pad >= bitmap.image.extent.height)
      return fail(FontError::invalid_distance_field_info, op,
                  prefix + "df.pad_px (" + str(std::uint64_t{bitmap.df->pad_px}) +
                      ") leaves no glyph area in the bitmap");
  } else if (bitmap.df) {
    return fail(FontError::invalid_distance_field_info, op,
                prefix + "df is present for kind " + kindName(bitmap.kind));
  }
  if (auto custom = validateCustom(bitmap.custom, op, prefix); !custom)
    return custom;
  if (!fitsInt32(std::int64_t{bitmap.bearing_x_px} + std::int64_t{bitmap.image.extent.width}))
    return fail(FontError::size_overflow, op, prefix + "bearing_x_px + width does not fit 32 bits");
  if (!fitsInt32(std::int64_t{bitmap.bearing_y_px} + std::int64_t{bitmap.image.extent.height}))
    return fail(FontError::size_overflow, op,
                prefix + "bearing_y_px + height does not fit 32 bits");
  return {};
}

auto uvFromRect(const AtlasRect &rect, const AtlasExtent &page, float inset_texels)
    -> terreate::Result<AtlasUv> {
  constexpr const char *op = "uvFromRect";
  if (page.width == 0 || page.height == 0)
    return fail(FontError::invalid_atlas_page, op, "page extent has a zero dimension");
  if (!std::isfinite(inset_texels) || inset_texels < 0.0F)
    return fail(FontError::invalid_scale, op, "inset_texels is not finite and non-negative");
  if (rect.w == 0 || rect.h == 0)
    return fail(FontError::atlas_rect_out_of_bounds, op, "rect is empty");
  if (rect.right() > page.width || rect.bottom() > page.height)
    return fail(FontError::atlas_rect_out_of_bounds, op, "rect reaches past the page");
  const double inset = static_cast<double>(inset_texels);
  if (2.0 * inset >= static_cast<double>(rect.w) || 2.0 * inset >= static_cast<double>(rect.h))
    return fail(FontError::atlas_rect_out_of_bounds, op, "twice the inset is not below the rect");
  const double width = static_cast<double>(page.width);
  const double height = static_cast<double>(page.height);
  return AtlasUv{
      static_cast<float>((static_cast<double>(rect.x) + inset) / width),
      static_cast<float>((static_cast<double>(rect.y) + inset) / height),
      static_cast<float>((static_cast<double>(rect.right()) - inset) / width),
      static_cast<float>((static_cast<double>(rect.bottom()) - inset) / height),
  };
}

auto quantizeEmPixels(float em_pixels) -> terreate::Result<std::uint32_t> {
  constexpr const char *op = "quantizeEmPixels";
  if (!std::isfinite(em_pixels) || em_pixels <= 0.0F)
    return fail(FontError::invalid_scale, op, "em_pixels is not finite and above 0");
  const double rounded = std::floor(static_cast<double>(em_pixels) * kQ6Scale + 0.5);
  if (rounded > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
    return fail(FontError::size_overflow, op, "em_pixels * 64 does not fit 32 bits");
  if (rounded < 1.0)
    return fail(FontError::invalid_scale, op, "em_pixels is below 1/128 and quantizes to 0");
  return static_cast<std::uint32_t>(rounded);
}

auto dequantizeEmPixels(std::uint32_t em_q6) noexcept -> float {
  return static_cast<float>(static_cast<double>(em_q6) / kQ6Scale);
}

auto makeRasterKey(GlyphKey glyph, GlyphRasterKind kind, float em_pixels)
    -> terreate::Result<RasterKey> {
  auto q6 = quantizeEmPixels(em_pixels);
  if (!q6)
    return std::unexpected(q6.error());
  return RasterKey{glyph, kind, *q6};
}

auto validate(const AtlasPackPolicy &policy, const AtlasLimits &limits) -> terreate::Result<void> {
  constexpr const char *op = "validate(AtlasPackPolicy)";
  if (policy.allow_rotate)
    return fail(FontError::rotation_not_supported, op, "allow_rotate must be false");
  const AtlasExtent &page = policy.page_extent;
  if (page.width == 0 || page.height == 0 || page.width > limits.max_page_dimension ||
      page.height > limits.max_page_dimension)
    return fail(FontError::invalid_atlas_page, op,
                "page_extent is not within 1.." + str(std::uint64_t{limits.max_page_dimension}));
  const std::uint64_t twice_padding = std::uint64_t{2} * policy.padding_px;
  if (twice_padding >= page.width || twice_padding >= page.height)
    return fail(FontError::invalid_atlas_page, op,
                "padding_px (" + str(std::uint64_t{policy.padding_px}) +
                    ") leaves no room in the page");
  if (policy.max_pages == 0)
    return fail(FontError::invalid_atlas_page, op, "max_pages is 0");
  if (policy.max_pages > limits.max_pages)
    return fail(FontError::limit_exceeded, op,
                "max_pages (" + str(std::uint64_t{policy.max_pages}) + ") is above the limit " +
                    str(std::uint64_t{limits.max_pages}));
  return {};
}

auto GlyphAtlas::find(const RasterKey &key) const noexcept -> const GlyphAtlasEntry * {
  for (const GlyphAtlasEntry &entry : entries)
    if (entry.raster == key)
      return &entry;
  return nullptr;
}

namespace {

terreate::Result<void> validatePages(const GlyphAtlas &atlas) {
  constexpr const char *op = "validate(GlyphAtlas)";
  for (std::size_t p = 0; p < atlas.pages.size(); ++p) {
    const ImageData &page = atlas.pages[p];
    const std::string where = "pages[" + str(std::uint64_t{p}) + "]";
    if (auto image = validate(page); !image)
      return fail(FontError::invalid_atlas_page, op,
                  where + " is an invalid image: " + describe(image.error()));
    if (!isSingleSurface(page))
      return fail(FontError::invalid_atlas_page, op,
                  where + " must be one 2D layer with one mip level");
    if (page.extent.width != atlas.page_extent.width ||
        page.extent.height != atlas.page_extent.height)
      return fail(FontError::invalid_atlas_page, op, where + ".extent differs from page_extent");
    if (page.format != atlas.pages[0].format ||
        page.interpretation != atlas.pages[0].interpretation || page.alpha != atlas.pages[0].alpha)
      return fail(FontError::invalid_atlas_page, op,
                  where + " has a different format, interpretation or alpha mode than pages[0]");
    if (!rasterKindAllows(atlas.kind, page.format, page.interpretation, page.alpha))
      return fail(FontError::invalid_raster_kind, op,
                  where + ": kind " + kindName(atlas.kind) +
                      " does not allow the page's format, interpretation and alpha mode");
  }
  return {};
}

terreate::Result<void> validateEntry(const GlyphAtlas &atlas, std::size_t index,
                                     const AtlasLimits &limits) {
  constexpr const char *op = "validate(GlyphAtlas)";
  const GlyphAtlasEntry &entry = atlas.entries[index];
  const std::string where = "entries[" + str(std::uint64_t{index}) + "]";
  if (!entry.raster.glyph.font.valid())
    return fail(FontError::invalid_font_id, op, where + ".raster.glyph.font is 0");
  if (entry.raster.kind != atlas.kind)
    return fail(FontError::invalid_raster_kind, op,
                where + ".raster.kind differs from the atlas kind " + kindName(atlas.kind));
  if (entry.raster.em_q6 == 0)
    return fail(FontError::invalid_scale, op, where + ".raster.em_q6 is 0");
  const std::uint64_t page_count = atlas.pages.empty() ? limits.max_pages : atlas.pages.size();
  if (entry.page >= page_count)
    return fail(FontError::invalid_atlas_page, op,
                where + ".page (" + str(std::uint64_t{entry.page}) + ") is not below " +
                    str(page_count));
  if (entry.content.w == 0 || entry.content.h == 0)
    return fail(FontError::atlas_rect_out_of_bounds, op, where + ".content is empty");
  if (entry.rect.w == 0 || entry.rect.h == 0)
    return fail(FontError::atlas_rect_out_of_bounds, op, where + ".rect is empty");
  if (entry.rect.right() > atlas.page_extent.width ||
      entry.rect.bottom() > atlas.page_extent.height)
    return fail(FontError::atlas_rect_out_of_bounds, op, where + ".rect reaches past the page");
  if (!contains(entry.rect, entry.content))
    return fail(FontError::atlas_rect_out_of_bounds, op, where + ".content is not inside .rect");
  if (!fitsInt32(std::int64_t{entry.bearing_x_px} + std::int64_t{entry.content.w}))
    return fail(FontError::size_overflow, op,
                where + ".bearing_x_px + content.w does not fit 32 bits");
  if (!fitsInt32(std::int64_t{entry.bearing_y_px} + std::int64_t{entry.content.h}))
    return fail(FontError::size_overflow, op,
                where + ".bearing_y_px + content.h does not fit 32 bits");
  return validateCustom(entry.custom, op, where + ": ");
}

} // namespace

auto validate(const GlyphAtlas &atlas, const AtlasValidateOptions &options)
    -> terreate::Result<void> {
  constexpr const char *op = "validate(GlyphAtlas)";
  const AtlasLimits &limits = options.limits;
  if (!isKindEnumerator(atlas.kind))
    return fail(FontError::invalid_raster_kind, op, "kind is not an enumerator");
  const AtlasExtent &extent = atlas.page_extent;
  if (extent.width == 0 || extent.height == 0 || extent.width > limits.max_page_dimension ||
      extent.height > limits.max_page_dimension)
    return fail(FontError::invalid_atlas_page, op,
                "page_extent is not within 1.." + str(std::uint64_t{limits.max_page_dimension}));
  if (isDistanceFieldKind(atlas.kind)) {
    if (!atlas.df)
      return fail(FontError::missing_distance_field_info, op,
                  std::string("kind ") + kindName(atlas.kind) + " needs df");
    if (auto info = validate(*atlas.df); !info)
      return fail(FontError::invalid_distance_field_info, op, info.error().detail());
  } else if (atlas.df) {
    return fail(FontError::invalid_distance_field_info, op,
                std::string("df is present for kind ") + kindName(atlas.kind));
  }
  if (auto custom = validateCustom(atlas.custom, op, "atlas: "); !custom)
    return custom;
  if (atlas.pages.size() > limits.max_pages)
    return fail(FontError::limit_exceeded, op,
                "pages has " + str(std::uint64_t{atlas.pages.size()}) + " pages, at most " +
                    str(std::uint64_t{limits.max_pages}));
  if (atlas.entries.size() > limits.max_entries)
    return fail(FontError::limit_exceeded, op,
                "entries has " + str(std::uint64_t{atlas.entries.size()}) + " entries, at most " +
                    str(std::uint64_t{limits.max_entries}));
  if (auto pages = validatePages(atlas); !pages)
    return pages;
  for (std::size_t i = 0; i < atlas.entries.size(); ++i)
    if (auto entry = validateEntry(atlas, i, limits); !entry)
      return entry;
  {
    std::unordered_map<RasterKey, std::size_t> first_index;
    first_index.reserve(atlas.entries.size());
    for (std::size_t i = 0; i < atlas.entries.size(); ++i) {
      const auto inserted = first_index.emplace(atlas.entries[i].raster, i);
      if (!inserted.second)
        return fail(FontError::duplicate_atlas_entry, op,
                    "entries[" + str(std::uint64_t{i}) + "] has the same raster key as entries[" +
                        str(std::uint64_t{inserted.first->second}) + "]");
    }
  }
  if (!options.check_overlap)
    return {};
  // Group the entries by page (stable, so the sweep order depends on the data only), then sweep
  // each page.
  std::vector<std::size_t> order(atlas.entries.size());
  for (std::size_t i = 0; i < order.size(); ++i)
    order[i] = i;
  std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
    return atlas.entries[a].page < atlas.entries[b].page;
  });
  for (std::size_t begin = 0; begin < order.size();) {
    std::size_t end = begin;
    while (end < order.size() && atlas.entries[order[end]].page == atlas.entries[order[begin]].page)
      ++end;
    const std::vector<std::size_t> group(order.begin() + static_cast<std::ptrdiff_t>(begin),
                                         order.begin() + static_cast<std::ptrdiff_t>(end));
    if (const auto overlap = findOverlap(atlas.entries, group))
      return fail(FontError::atlas_rect_overlap, op,
                  "entries[" + str(std::uint64_t{overlap->later}) + "].rect overlaps entries[" +
                      str(std::uint64_t{overlap->earlier}) + "].rect on page " +
                      str(std::uint64_t{atlas.entries[overlap->later].page}));
    begin = end;
  }
  return {};
}

} // namespace terreate::asset
