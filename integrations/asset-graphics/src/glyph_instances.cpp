#include <terreate/integration/asset_graphics/glyph_index.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <new>
#include <string>
#include <utility>

namespace terreate::integration::asset_graphics {
namespace {

class GlyphInstanceErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.glyph_instance";
  }
  std::string message(int value) const override {
    switch (static_cast<GlyphInstanceError>(value)) {
    case GlyphInstanceError::missing_glyph:
      return "a glyph has no entry in the glyph index";
    case GlyphInstanceError::invalid_placement:
      return "a glyph placement has a non-finite value or a size that is not above 0";
    case GlyphInstanceError::invalid_options:
      return "a glyph quad option is not valid for this index";
    case GlyphInstanceError::empty_atlas:
      return "the glyph atlas has no entry";
    case GlyphInstanceError::size_overflow:
      return "a position, size or count does not fit its type";
    }
    return "unknown glyph instance error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(GlyphInstanceError error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

constexpr double kQ6 = 64.0;

std::string describe(const asset::GlyphKey &glyph) {
  return "font " + std::to_string(glyph.font.value) + " glyph " + std::to_string(glyph.glyph.value);
}

std::string atIndex(std::size_t index) { return "placement " + std::to_string(index); }

// The double as a float, or nothing when it is not finite or beyond the float range (a plain
// conversion of such a value would be undefined).
std::optional<float> narrow(double value) noexcept {
  if (!(std::fabs(value) <= static_cast<double>(FLT_MAX)))
    return std::nullopt;
  return static_cast<float>(value);
}

bool isEnumerator(MissingGlyphPolicy policy) noexcept {
  return policy == MissingGlyphPolicy::error || policy == MissingGlyphPolicy::skip ||
         policy == MissingGlyphPolicy::use_notdef;
}
bool isEnumerator(CoverageScalePolicy policy) noexcept {
  return policy == CoverageScalePolicy::exact || policy == CoverageScalePolicy::scale;
}

// What one placement resolved to.
struct Resolved {
  enum class Outcome : std::uint8_t { emit, notdef, blank, skipped };
  Outcome outcome = Outcome::skipped;
  const GlyphQuadInfo *info = nullptr;
  double scale = 1.0;
};

// The draw-independent facts of one build.
struct Context {
  const GlyphIndex *index = nullptr;
  const GlyphQuadOptions *options = nullptr;
  const std::vector<asset::GlyphKey> *blank = nullptr; // sorted
  bool distance_field = false;
  std::uint32_t bake_em_q6 = 0; // the bake size; 0 when the atlas has several sizes
  double df_em_pixels = 1.0;    // the generation size of a distance field
};

// The lookup size and the draw scale of a placement; the placement is already checked finite.
struct Lookup {
  std::uint32_t em_q6 = 0;
  double scale = 1.0;
};

terreate::Result<Lookup> lookupFor(const Context &context, const GlyphPlacement &placement,
                                   std::size_t where) {
  const double em = static_cast<double>(placement.em_pixels);
  if (context.distance_field)
    return Lookup{context.bake_em_q6, em / context.df_em_pixels};
  if (context.options->coverage_scale == CoverageScalePolicy::scale)
    return Lookup{context.bake_em_q6, em / (static_cast<double>(context.bake_em_q6) / kQ6)};
  const auto quantized = asset::quantizeEmPixels(placement.em_pixels);
  if (!quantized) {
    const bool overflow =
        quantized.error().code() == asset::make_error_code(asset::FontError::size_overflow);
    return std::unexpected(
        fail(overflow ? GlyphInstanceError::size_overflow : GlyphInstanceError::invalid_placement,
             "buildGlyphInstances", atIndex(where) + ": em_pixels is not a usable raster size"));
  }
  return Lookup{*quantized, 1.0};
}

terreate::Result<void> checkPlacement(const GlyphPlacement &placement, std::size_t where) {
  if (!std::isfinite(placement.x) || !std::isfinite(placement.y))
    return std::unexpected(fail(GlyphInstanceError::invalid_placement, "buildGlyphInstances",
                                atIndex(where) + ": x or y is not finite"));
  if (!std::isfinite(placement.em_pixels) || !(placement.em_pixels > 0.0F))
    return std::unexpected(fail(GlyphInstanceError::invalid_placement, "buildGlyphInstances",
                                atIndex(where) + ": em_pixels is not finite and above 0"));
  return {};
}

terreate::Result<Resolved> resolve(const Context &context, const GlyphPlacement &placement,
                                   std::size_t where) {
  if (auto checked = checkPlacement(placement, where); !checked)
    return std::unexpected(checked.error());
  const auto lookup = lookupFor(context, placement, where);
  if (!lookup)
    return std::unexpected(lookup.error());
  const GlyphIndex &index = *context.index;
  const asset::RasterKey key{placement.glyph, index.kind(), lookup->em_q6};
  if (const GlyphQuadInfo *info = index.find(key); info != nullptr)
    return Resolved{Resolved::Outcome::emit, info, lookup->scale};
  if (std::binary_search(context.blank->begin(), context.blank->end(), placement.glyph))
    return Resolved{Resolved::Outcome::blank, nullptr, lookup->scale};
  switch (context.options->missing) {
  case MissingGlyphPolicy::skip:
    return Resolved{Resolved::Outcome::skipped, nullptr, lookup->scale};
  case MissingGlyphPolicy::use_notdef: {
    const asset::RasterKey notdef{asset::GlyphKey{placement.glyph.font, asset::GlyphId{0}},
                                  key.kind, key.em_q6};
    if (const GlyphQuadInfo *info = index.find(notdef); info != nullptr)
      return Resolved{Resolved::Outcome::notdef, info, lookup->scale};
    return std::unexpected(fail(GlyphInstanceError::missing_glyph, "buildGlyphInstances",
                                atIndex(where) + ": " + describe(placement.glyph) +
                                    " is missing, and so is .notdef of its font"));
  }
  case MissingGlyphPolicy::error:
    break;
  }
  return std::unexpected(fail(GlyphInstanceError::missing_glyph, "buildGlyphInstances",
                              atIndex(where) + ": " + describe(placement.glyph) + " is missing"));
}

// The quad of one resolved placement; the arithmetic is the documented one (binary64, one
// rounding to float).
terreate::Result<GlyphInstance> makeInstance(const Resolved &resolved,
                                             const GlyphPlacement &placement, bool pixel_snap,
                                             std::size_t where) {
  const GlyphQuadInfo &info = *resolved.info;
  double px = std::fma(static_cast<double>(info.bearing_x), resolved.scale,
                       static_cast<double>(placement.x));
  double py = std::fma(static_cast<double>(info.bearing_y), resolved.scale,
                       static_cast<double>(placement.y));
  if (pixel_snap) {
    px = std::floor(px + 0.5);
    py = std::floor(py + 0.5);
  }
  const auto fx = narrow(px);
  const auto fy = narrow(py);
  const auto fw = narrow(static_cast<double>(info.w) * resolved.scale);
  const auto fh = narrow(static_cast<double>(info.h) * resolved.scale);
  if (!fx || !fy || !fw || !fh)
    return std::unexpected(fail(GlyphInstanceError::size_overflow, "buildGlyphInstances",
                                atIndex(where) + ": the quad does not fit a float"));
  GlyphInstance instance;
  instance.position = {*fx, *fy};
  instance.size = {*fw, *fh};
  instance.uv = {info.u0, info.v0, info.u1, info.v1};
  instance.color = placement.color;
  instance.page = info.page;
  return instance;
}

void count(GlyphBuildReport &report, Resolved::Outcome outcome) noexcept {
  switch (outcome) {
  case Resolved::Outcome::emit:
    ++report.emitted;
    break;
  case Resolved::Outcome::notdef:
    ++report.emitted;
    ++report.notdef_substituted;
    break;
  case Resolved::Outcome::blank:
    ++report.skipped_blank;
    break;
  case Resolved::Outcome::skipped:
    ++report.skipped_missing;
    break;
  }
}

// Appends the instances of all placements to `out` (capacity already reserved). The caller rolls
// `out` back on an error or an exception.
terreate::Result<GlyphBuildReport> appendAll(const Context &context,
                                             std::span<const GlyphPlacement> placements,
                                             bool pixel_snap, std::vector<GlyphInstance> &out) {
  GlyphBuildReport report;
  for (std::size_t i = 0; i < placements.size(); ++i) {
    const auto resolved = resolve(context, placements[i], i);
    if (!resolved)
      return std::unexpected(resolved.error());
    count(report, resolved->outcome);
    if (resolved->info == nullptr)
      continue;
    const auto instance = makeInstance(*resolved, placements[i], pixel_snap, i);
    if (!instance)
      return std::unexpected(instance.error());
    out.push_back(*instance);
  }
  return report;
}

} // namespace

const std::error_category &glyph_instance_error_category() noexcept {
  static const GlyphInstanceErrorCategory category;
  return category;
}

std::error_code make_error_code(GlyphInstanceError error) noexcept {
  return {static_cast<int>(error), glyph_instance_error_category()};
}

auto GlyphIndex::build(const asset::GlyphAtlas &atlas, float uv_inset_texels)
    -> terreate::Result<GlyphIndex> {
  return build(atlas, uv_inset_texels, asset::defaultAtlasLimits());
}

auto GlyphIndex::build(const asset::GlyphAtlas &atlas, float uv_inset_texels,
                       const asset::AtlasLimits &limits) -> terreate::Result<GlyphIndex> {
  if (auto valid = asset::validate(atlas, asset::AtlasValidateOptions(limits, false)); !valid)
    return std::unexpected(valid.error());
  if (atlas.entries.empty())
    return std::unexpected(
        fail(GlyphInstanceError::empty_atlas, "GlyphIndex::build", "the atlas has no entry"));

  GlyphIndex index;
  index.kind_ = atlas.kind;
  index.df_ = atlas.df;
  index.page_extent_ = atlas.page_extent;
  index.infos_.reserve(atlas.entries.size());
  index.lookup_.reserve(atlas.entries.size());

  bool single_size = true;
  const std::uint32_t first_em = atlas.entries.front().raster.em_q6;
  std::uint32_t max_page = 0;
  for (const asset::GlyphAtlasEntry &entry : atlas.entries) {
    const auto uv = asset::uvFromRect(entry.content, atlas.page_extent, uv_inset_texels);
    if (!uv)
      return std::unexpected(uv.error());
    single_size = single_size && entry.raster.em_q6 == first_em;
    max_page = std::max(max_page, entry.page);
    index.lookup_.emplace(entry.raster, static_cast<std::uint32_t>(index.infos_.size()));
    index.infos_.push_back(GlyphQuadInfo{uv->u0, uv->v0, uv->u1, uv->v1, entry.bearing_x_px,
                                         entry.bearing_y_px, entry.content.w, entry.content.h,
                                         entry.page});
  }
  index.page_count_ = max_page + 1;
  if (atlas.df.has_value()) {
    const auto bake = asset::quantizeEmPixels(atlas.df->em_pixels);
    if (!bake)
      return std::unexpected(bake.error());
    index.bake_em_q6_ = *bake;
  } else if (single_size) {
    index.bake_em_q6_ = first_em;
  }
  return index;
}

auto GlyphIndex::find(const asset::RasterKey &key) const noexcept -> const GlyphQuadInfo * {
  const auto found = lookup_.find(key);
  return found == lookup_.end() ? nullptr : &infos_[found->second];
}

auto buildGlyphInstances(const GlyphIndex &index, std::span<const GlyphPlacement> placements,
                         const GlyphQuadOptions &options, std::vector<GlyphInstance> &out)
    -> terreate::Result<GlyphBuildReport> {
  constexpr const char *operation = "buildGlyphInstances";
  if (!isEnumerator(options.missing) || !isEnumerator(options.coverage_scale))
    return std::unexpected(
        fail(GlyphInstanceError::invalid_options, operation, "a policy is not an enumerator"));
  if (index.size() == 0)
    return std::unexpected(
        fail(GlyphInstanceError::empty_atlas, operation, "the glyph index is empty"));
  const bool distance_field = asset::isDistanceFieldKind(index.kind());
  const std::optional<std::uint32_t> bake = index.bakeEmQ6();
  if (!bake.has_value() && !distance_field && options.coverage_scale == CoverageScalePolicy::scale)
    return std::unexpected(fail(GlyphInstanceError::invalid_options, operation,
                                "CoverageScalePolicy::scale needs an atlas of one raster size"));
  if (placements.size() > out.max_size() - out.size())
    return std::unexpected(
        fail(GlyphInstanceError::size_overflow, operation, "the output would be too large"));

  std::vector<asset::GlyphKey> blank(options.blank_glyphs.begin(), options.blank_glyphs.end());
  std::sort(blank.begin(), blank.end());
  Context context{&index, &options, &blank, distance_field, bake.value_or(0), 1.0};
  if (distance_field && index.df().has_value())
    context.df_em_pixels = static_cast<double>(index.df()->em_pixels);

  const std::size_t original = out.size();
  const std::size_t needed = original + placements.size();
  // Amortized growth for callers that append a few instances per call; after this nothing
  // allocates for the instances (push_back stays inside the capacity).
  if (needed > out.capacity())
    out.reserve(std::max(needed, std::min(out.max_size(), out.capacity() * 2)));
  const auto rollback = [&out, original]() noexcept {
    out.erase(out.begin() + static_cast<std::ptrdiff_t>(original), out.end());
  };
  try {
    auto report = appendAll(context, placements, options.pixel_snap, out);
    if (!report)
      rollback();
    return report;
  } catch (...) {
    rollback();
    throw;
  }
}

auto screenPxRange(const asset::DistanceFieldInfo &df, float draw_em_pixels)
    -> terreate::Result<float> {
  if (auto valid = asset::validate(df); !valid)
    return std::unexpected(valid.error());
  if (!std::isfinite(draw_em_pixels) || !(draw_em_pixels > 0.0F))
    return std::unexpected(fail(GlyphInstanceError::invalid_placement, "screenPxRange",
                                "draw_em_pixels is not finite and above 0"));
  const double range = 2.0 * static_cast<double>(df.range_px) *
                       (static_cast<double>(draw_em_pixels) / static_cast<double>(df.em_pixels));
  const auto result = narrow(range);
  if (!result)
    return std::unexpected(
        fail(GlyphInstanceError::size_overflow, "screenPxRange", "the range does not fit a float"));
  return *result;
}

} // namespace terreate::integration::asset_graphics
