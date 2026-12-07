#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <utility>

#include <terreate/asset/image_convert.hpp>

namespace terreate::integration::asset_graphics {
namespace {

class GlyphAtlasUploadErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.glyph_atlas_upload";
  }
  std::string message(int value) const override {
    switch (static_cast<GlyphAtlasUploadError>(value)) {
    case GlyphAtlasUploadError::no_pixels:
      return "the glyph atlas has no pixel pages";
    case GlyphAtlasUploadError::unsupported_distance_field:
      return "the distance field is not signed";
    case GlyphAtlasUploadError::unsupported_format:
      return "the atlas has three-component pages and Rgb8Policy::reject was chosen";
    case GlyphAtlasUploadError::linear_filter_unsupported:
      return "the device cannot sample the format with a linear filter";
    case GlyphAtlasUploadError::device_format_unsupported:
      return "the device cannot sample or transfer into the format";
    case GlyphAtlasUploadError::array_layers_exceeded:
      return "the page count is above the device's maxImageArrayLayers";
    case GlyphAtlasUploadError::image_dimension_exceeded:
      return "a page is larger than the device's maxImageDimension2D";
    case GlyphAtlasUploadError::plan_mismatch:
      return "the plan, the image or the format properties are not consistent with each other";
    case GlyphAtlasUploadError::size_overflow:
      return "a size does not fit its type";
    case GlyphAtlasUploadError::invalid_description:
      return "the description holds an undefined or invalid value";
    case GlyphAtlasUploadError::wait_timeout:
      return "the fence did not signal within the timeout";
    }
    return "unknown glyph atlas upload error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(GlyphAtlasUploadError error, const char *operation,
                     const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

// The Vulkan format of an atlas of `kind` whose pages (after any rgb8 expansion) have `format`
// and `interpretation`; nothing for a combination the atlas contract does not allow. This is the
// table of the documentation, kept apart from planImageUpload's own mapping so that the plan is
// checked against it.
std::optional<vk::Format> formatOf(asset::GlyphRasterKind kind, asset::PixelFormat format,
                                   asset::ColorInterpretation interpretation) noexcept {
  using asset::GlyphRasterKind;
  using asset::PixelFormat;
  switch (kind) {
  case GlyphRasterKind::coverage:
    if (format == PixelFormat::r8)
      return vk::Format::eR8Unorm;
    break;
  case GlyphRasterKind::sdf:
  case GlyphRasterKind::psdf:
    if (format == PixelFormat::r8)
      return vk::Format::eR8Unorm;
    if (format == PixelFormat::r32f)
      return vk::Format::eR32Sfloat;
    break;
  case GlyphRasterKind::msdf:
  case GlyphRasterKind::mtsdf:
    if (format == PixelFormat::rgba8)
      return vk::Format::eR8G8B8A8Unorm;
    if (format == PixelFormat::rgba32f)
      return vk::Format::eR32G32B32A32Sfloat;
    break;
  case GlyphRasterKind::color_bgra:
    if (format == PixelFormat::rgba8)
      return interpretation == asset::ColorInterpretation::srgb ? vk::Format::eR8G8B8A8Srgb
                                                                : vk::Format::eR8G8B8A8Unorm;
    break;
  }
  return std::nullopt;
}

vk::ComponentMapping swizzleOf(asset::GlyphRasterKind kind) noexcept {
  vk::ComponentMapping mapping; // identity
  if (kind == asset::GlyphRasterKind::color_bgra) {
    mapping.r = vk::ComponentSwizzle::eB;
    mapping.g = vk::ComponentSwizzle::eG;
    mapping.b = vk::ComponentSwizzle::eR;
    mapping.a = vk::ComponentSwizzle::eA;
  }
  return mapping;
}

bool sameMapping(const vk::ComponentMapping &a, const vk::ComponentMapping &b) noexcept {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

bool isEnumerator(Rgb8Policy policy) noexcept {
  return policy == Rgb8Policy::expand_to_rgba8 || policy == Rgb8Policy::reject;
}
bool isEnumerator(LayoutTransition transition) noexcept {
  return transition == LayoutTransition::none || transition == LayoutTransition::shader_read_only;
}

bool isFloatFormat(vk::Format format) noexcept {
  return format == vk::Format::eR32Sfloat || format == vk::Format::eR32G32B32A32Sfloat;
}

bool hasUsage(vk::ImageUsageFlags usage, vk::ImageUsageFlags needed) noexcept {
  return (usage & needed) == needed;
}

// The pages of `atlas`, validated, concatenated layer-major into one tightly packed image of the
// pages' format (no expansion yet).
terreate::Result<asset::ImageData> concatenate(const asset::GlyphAtlas &atlas) {
  constexpr const char *operation = "planGlyphAtlasUpload";
  const auto &first = atlas.pages.front();
  const auto layers = static_cast<std::uint32_t>(atlas.pages.size());
  const asset::ImageExtent extent{atlas.page_extent.width, atlas.page_extent.height, 1};
  auto layout = asset::packedLayout(first.format, extent, 1, layers);
  if (!layout) {
    if (layout.error().code() == make_error_code(asset::ImageDataError::size_overflow))
      return std::unexpected(fail(GlyphAtlasUploadError::size_overflow, operation,
                                  "the pages do not fit in one image"));
    return std::unexpected(std::move(layout.error()));
  }
  asset::ImageData packed;
  packed.format = first.format;
  packed.interpretation = first.interpretation;
  packed.alpha = first.alpha;
  packed.extent = extent;
  packed.array_layers = layers;
  packed.mip_levels = 1;
  packed.data.resize(layout->byte_size);
  packed.subresources = layout->subresources;
  const std::size_t tight = static_cast<std::size_t>(extent.width) * asset::byteSize(first.format);
  for (std::size_t page = 0; page < atlas.pages.size(); ++page) {
    const auto *source = atlas.pages[page].find(0, 0);
    const auto *target = packed.find(0, static_cast<std::uint32_t>(page));
    if (source == nullptr || target == nullptr)
      return std::unexpected(
          fail(GlyphAtlasUploadError::plan_mismatch, operation, "a page has no subresource"));
    for (std::uint32_t row = 0; row < extent.height; ++row) {
      std::memcpy(packed.data.data() + target->offset + static_cast<std::size_t>(row) * tight,
                  atlas.pages[page].data.data() + source->offset +
                      static_cast<std::size_t>(row) * source->row_pitch,
                  tight);
    }
  }
  return packed;
}

// A description of what is wrong with `plan` on its own, or an empty string when it is
// consistent: the format table, the layer count, the extent, the view mapping, the parameters.
std::string planProblem(const GlyphAtlasUploadPlan &plan) {
  const auto &image = plan.upload.image;
  const auto &pixels = plan.pixels;
  const auto expected = formatOf(plan.kind, pixels.format, pixels.interpretation);
  if (!expected || plan.format != *expected)
    return "the format is not the one the atlas kind and the pixels imply";
  if (plan.upload.format != plan.format || image.format != plan.format)
    return "the image plan has another format than the plan";
  if (plan.upload.mip_generation != MipGeneration::none || plan.upload.generated.has_value())
    return "the image plan generates mips";
  if (image.dimensions != vk::ImageType::e2D || image.mip_levels != 1 || pixels.mip_levels != 1)
    return "the image is not a 2D image with one mip level";
  if (image.array_layers == 0 || image.array_layers != pixels.array_layers ||
      plan.params.page_count != image.array_layers)
    return "the page count, the pixel layers and the image layers differ";
  if (pixels.extent.depth != 1 || image.extent.depth != 1 ||
      image.extent.width != pixels.extent.width || image.extent.height != pixels.extent.height)
    return "the image extent differs from the pixels";
  if (plan.params.page_w != static_cast<float>(pixels.extent.width) ||
      plan.params.page_h != static_cast<float>(pixels.extent.height))
    return "params.page_w and page_h differ from the page extent";
  if (!sameMapping(plan.view_swizzle, swizzleOf(plan.kind)))
    return "the view swizzle is not the one the atlas kind implies";
  if (plan.source_was_rgb8 && plan.kind != asset::GlyphRasterKind::msdf)
    return "source_was_rgb8 is set for an atlas that is not msdf";
  if (isDistanceFieldKind(plan.kind)) {
    const auto &p = plan.params;
    if (!p.signed_field || !(p.px_range > 0.0F) || !std::isfinite(p.px_range) ||
        !std::isfinite(p.edge_value) || !(p.bake_em > 0.0F) || !std::isfinite(p.bake_em))
      return "the distance field parameters are not those of a signed field";
  } else if (plan.params.signed_field || plan.params.px_range != 0.0F ||
             plan.params.edge_value != 0.0F) {
    return "a coverage or colour atlas has distance field parameters";
  }
  if (plan.params.premultiplied != (plan.kind == asset::GlyphRasterKind::color_bgra &&
                                    pixels.alpha == asset::AlphaMode::premultiplied))
    return "params.premultiplied is not the alpha mode of the pixels";
  if (!std::isfinite(plan.uv_inset_texels) || plan.uv_inset_texels < 0.0F)
    return "uv_inset_texels is not finite and at least 0";
  if (!hasUsage(image.usage,
                vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled))
    return "image.usage lacks eTransferDst or eSampled";
  return {};
}

} // namespace

const std::error_category &glyph_atlas_upload_error_category() noexcept {
  static const GlyphAtlasUploadErrorCategory category;
  return category;
}
std::error_code make_error_code(GlyphAtlasUploadError error) noexcept {
  return {static_cast<int>(error), glyph_atlas_upload_error_category()};
}

auto planGlyphAtlasUpload(const asset::GlyphAtlas &atlas,
                          const GlyphAtlasUploadDescription &description)
    -> terreate::Result<GlyphAtlasUploadPlan> {
  constexpr const char *operation = "planGlyphAtlasUpload";
  if (const auto valid =
          asset::validate(atlas, asset::AtlasValidateOptions{asset::defaultAtlasLimits(), false});
      !valid)
    return std::unexpected(valid.error());
  if (atlas.pages.empty())
    return std::unexpected(fail(GlyphAtlasUploadError::no_pixels, operation,
                                "the atlas has no pages: it is a pack plan without pixels"));
  if (!isEnumerator(description.rgb8))
    return std::unexpected(fail(GlyphAtlasUploadError::invalid_description, operation,
                                "rgb8 is not a Rgb8Policy enumerator"));
  if (!isEnumerator(description.layout_transition))
    return std::unexpected(fail(GlyphAtlasUploadError::invalid_description, operation,
                                "layout_transition is not a LayoutTransition enumerator"));
  if (description.layout_transition == LayoutTransition::shader_read_only &&
      !description.consumer_stages)
    return std::unexpected(fail(GlyphAtlasUploadError::invalid_description, operation,
                                "shader_read_only needs at least one consumer stage"));
  const float inset = description.uv_inset_texels;
  if (!std::isfinite(inset) || inset < 0.0F)
    return std::unexpected(fail(GlyphAtlasUploadError::invalid_description, operation,
                                "uv_inset_texels is not finite and at least 0"));
  for (std::size_t i = 0; i < atlas.entries.size(); ++i) {
    const auto &content = atlas.entries[i].content;
    if (!(2.0 * static_cast<double>(inset) < static_cast<double>(content.w)) ||
        !(2.0 * static_cast<double>(inset) < static_cast<double>(content.h)))
      return std::unexpected(fail(GlyphAtlasUploadError::invalid_description, operation,
                                  "uv_inset_texels leaves nothing of entry " + std::to_string(i)));
  }
  if (isDistanceFieldKind(atlas.kind) && (!atlas.df || !atlas.df->is_signed))
    return std::unexpected(
        fail(GlyphAtlasUploadError::unsupported_distance_field, operation,
             "the distance field is unsigned; the baseline glyph shader needs a signed field"));
  const bool rgb8 = atlas.pages.front().format == asset::PixelFormat::rgb8;
  if (rgb8 && description.rgb8 == Rgb8Policy::reject)
    return std::unexpected(fail(GlyphAtlasUploadError::unsupported_format, operation,
                                "the pages are rgb8; use Rgb8Policy::expand_to_rgba8"));

  auto packed = concatenate(atlas);
  if (!packed)
    return std::unexpected(std::move(packed.error()));
  asset::ImageData pixels = std::move(*packed);
  if (rgb8) {
    // Only an alpha component is added, which is always the maximum (opaque) value; `added_color`
    // names the choice for added green and blue, which there are none of.
    asset::ConvertOptions options;
    options.format = asset::PixelFormat::rgba8;
    options.interpretation = asset::ColorInterpretation::linear;
    options.alpha = asset::AlphaMode::none;
    options.added_color = asset::AddedColor::zero;
    auto expanded = asset::convertImage(pixels, options);
    if (!expanded)
      return std::unexpected(std::move(expanded.error()));
    pixels = std::move(*expanded);
  }

  ImageUploadDescription upload_description;
  upload_description.extra_usage = description.extra_usage;
  upload_description.allocation = description.allocation;
  upload_description.mip_generation = MipGeneration::none;
  upload_description.layout_transition = description.layout_transition;
  upload_description.consumer_stages = description.consumer_stages;
  auto upload = planImageUpload(pixels, upload_description);
  if (!upload)
    return std::unexpected(std::move(upload.error()));

  GlyphAtlasUploadPlan plan;
  plan.kind = atlas.kind;
  plan.format = upload->format;
  plan.source_was_rgb8 = rgb8;
  plan.view_swizzle = swizzleOf(atlas.kind);
  plan.uv_inset_texels = inset;
  plan.params.page_w = static_cast<float>(atlas.page_extent.width);
  plan.params.page_h = static_cast<float>(atlas.page_extent.height);
  plan.params.page_count = static_cast<std::uint32_t>(atlas.pages.size());
  if (isDistanceFieldKind(atlas.kind) && atlas.df) {
    const asset::DistanceFieldInfo &field = *atlas.df;
    const double range = 2.0 * static_cast<double>(field.range_px);
    if (!(range <= static_cast<double>(FLT_MAX)))
      return std::unexpected(fail(GlyphAtlasUploadError::size_overflow, operation,
                                  "2 * df.range_px does not fit a float"));
    plan.params.px_range = static_cast<float>(range);
    plan.params.edge_value = field.edge_value;
    plan.params.bake_em = field.em_pixels;
    plan.params.signed_field = true;
  } else if (!atlas.entries.empty()) {
    const auto size = atlas.entries.front().raster.em_q6;
    const bool same = std::ranges::all_of(
        atlas.entries, [size](const auto &entry) { return entry.raster.em_q6 == size; });
    plan.params.bake_em = same ? asset::dequantizeEmPixels(size) : 0.0F;
  }
  plan.params.premultiplied = atlas.kind == asset::GlyphRasterKind::color_bgra &&
                              pixels.alpha == asset::AlphaMode::premultiplied;
  plan.pixels = std::move(pixels);
  plan.upload = std::move(*upload);
  return plan;
}

auto createGlyphAtlasImage(const graphics::Allocator &allocator, const GlyphAtlasUploadPlan &plan)
    -> terreate::Result<graphics::Image> {
  if (const auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(
        fail(GlyphAtlasUploadError::plan_mismatch, "createGlyphAtlasImage", problem));
  return createImage(allocator, plan.upload);
}

auto glyphAtlasUploadItems(const GlyphAtlasUploadPlan &plan, const graphics::Image &destination)
    -> terreate::Result<std::vector<graphics::ImageUploadItem>> {
  constexpr const char *operation = "glyphAtlasUploadItems";
  if (const auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(fail(GlyphAtlasUploadError::plan_mismatch, operation, problem));
  if (const auto valid = asset::validate(plan.pixels); !valid)
    return std::unexpected(fail(GlyphAtlasUploadError::plan_mismatch, operation,
                                "the plan's pixels are not a valid image"));
  return imageUploadItems(plan.upload, plan.pixels, destination);
}

auto recordGlyphAtlasUploadTransition(const graphics::Device &device,
                                      const graphics::CommandBuffer &command,
                                      const GlyphAtlasUploadPlan &plan,
                                      const graphics::Image &image) -> terreate::Result<void> {
  if (const auto problem = planProblem(plan); !problem.empty())
    return std::unexpected(
        fail(GlyphAtlasUploadError::plan_mismatch, "recordGlyphAtlasUploadTransition", problem));
  return recordImageUploadTransition(device, command, plan.upload, image);
}

auto glyphAtlasViewDescription(const GlyphAtlasUploadPlan &plan) -> graphics::ImageViewDescription {
  graphics::ImageViewDescription view;
  view.view_type = vk::ImageViewType::e2DArray;
  view.format = plan.format;
  view.components = plan.view_swizzle;
  view.subresource_range = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0,
                                                     plan.upload.image.array_layers};
  return view;
}

auto glyphAtlasSamplerDescription(const GlyphAtlasUploadPlan & /*plan*/)
    -> graphics::SamplerDescription {
  graphics::SamplerDescription sampler;
  sampler.mag_filter = vk::Filter::eLinear;
  sampler.min_filter = vk::Filter::eLinear;
  sampler.mipmap_mode = vk::SamplerMipmapMode::eNearest;
  sampler.address_mode_u = vk::SamplerAddressMode::eClampToEdge;
  sampler.address_mode_v = vk::SamplerAddressMode::eClampToEdge;
  sampler.address_mode_w = vk::SamplerAddressMode::eClampToEdge;
  sampler.anisotropy_enable = false;
  sampler.compare_enable = false;
  sampler.min_lod = 0.0F;
  sampler.max_lod = 0.0F;
  sampler.unnormalized_coordinates = false;
  return sampler;
}

auto checkGlyphAtlasSupport(const GlyphAtlasUploadPlan &plan,
                            const graphics::FormatProperties &properties)
    -> terreate::Result<void> {
  constexpr const char *operation = "checkGlyphAtlasSupport";
  if (properties.format != plan.format)
    return std::unexpected(fail(GlyphAtlasUploadError::plan_mismatch, operation,
                                "the format properties are those of another format"));
  if (!properties.supports(vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits2::eSampledImage |
                                                          vk::FormatFeatureFlagBits2::eTransferDst))
    return std::unexpected(
        fail(GlyphAtlasUploadError::device_format_unsupported, operation,
             "the format lacks sampled image or transfer destination with optimal tiling"));
  if (isFloatFormat(plan.format) &&
      !properties.supports(vk::ImageTiling::eOptimal,
                           vk::FormatFeatureFlagBits2::eSampledImageFilterLinear))
    return std::unexpected(fail(GlyphAtlasUploadError::linear_filter_unsupported, operation,
                                "the float format cannot be sampled with a linear filter"));
  return {};
}

auto checkGlyphAtlasLimits(const GlyphAtlasUploadPlan &plan, const vk::PhysicalDeviceLimits &limits)
    -> terreate::Result<void> {
  constexpr const char *operation = "checkGlyphAtlasLimits";
  const auto &image = plan.upload.image;
  if (image.extent.width > limits.maxImageDimension2D ||
      image.extent.height > limits.maxImageDimension2D)
    return std::unexpected(fail(GlyphAtlasUploadError::image_dimension_exceeded, operation,
                                "a page is larger than maxImageDimension2D"));
  if (image.array_layers > limits.maxImageArrayLayers)
    return std::unexpected(fail(GlyphAtlasUploadError::array_layers_exceeded, operation,
                                "the page count is above maxImageArrayLayers"));
  return {};
}

} // namespace terreate::integration::asset_graphics
