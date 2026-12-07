#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_ATLAS_UPLOAD_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_ATLAS_UPLOAD_HPP

#include <cstdint>
#include <system_error>
#include <vector>

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/core/result.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/upload_batch.hpp>
#include <terreate/integration/asset_graphics/image_upload.hpp>

/// The GPU half of the glyph atlas of #344 (part 2; part 1 is `glyph_index.hpp`): an
/// `asset::GlyphAtlas` becomes ONE 2D array `graphics::Image` (one array layer per atlas page), in
/// the same explicit steps as `image_upload.hpp`, which it is built on. Nothing here records a
/// command, submits work, waits, creates an `ImageView` or a `Sampler` object (the
/// `...Description` functions only describe them), generates mips or transitions a layout unless
/// `LayoutTransition` is named. There is no shader, pipeline, descriptor or draw call here (they
/// are `glyph_shaders.hpp` and `glyph_render.hpp`, part 3) and no example (part 4).
///
/// 1. `planGlyphAtlasUpload` describes everything on the CPU (the observable effective state).
/// 2. `createGlyphAtlasImage` creates the image of the plan.
/// 3. `glyphAtlasUploadItems` gives the items for `graphics::prepareUploadBatch`.
/// 4. `glyphAtlasViewDescription` and `glyphAtlasSamplerDescription` say what the application
///    creates with `graphics::createImageView` and `graphics::createSampler`.
/// 5. `checkGlyphAtlasSupport` and `checkGlyphAtlasLimits` ask whether the device can do it.
///
/// The beginner layer over these steps is `glyph_atlas_upload_convenience.hpp`.
///
/// Decisions (details in docs/architecture/asset_graphics_glyph.md):
/// - ONE array image, always, even for one page: the shader is always a `sampler2DArray` and
///   the page index of `GlyphInstance` is the layer.
/// - No mip levels, ever: a distance field or a coverage mask averaged into a lower level is
///   not a distance field or a mask any more, and `color_bgra` stays unmipped in v1.
/// - Distance fields are never sRGB views (linear UNORM or SFLOAT); only `color_bgra` may be.
namespace terreate::integration::asset_graphics {

/// What to do with a three-component atlas (`msdf` with `rgb8` pages): three-component 8-bit
/// formats have no portable Vulkan format. EXPLICIT: no default.
enum class Rgb8Policy : std::uint8_t {
  /// Expand the pages on the CPU to `rgba8` with alpha 255 (opaque; an `msdf` ignores alpha).
  /// Recommended: the shader then reads the same three channels. The plan records
  /// `source_was_rgb8 = true`.
  expand_to_rgba8,
  /// Refuse: `GlyphAtlasUploadError::unsupported_format`, as `planImageUpload` refuses `rgb8`.
  reject,
};

/// What to create and how. EXPLICIT choices (`rgb8`, `uv_inset_texels`) are constructor
/// arguments; the other members are plain data with the documented defaults.
struct GlyphAtlasUploadDescription {
  /// Usage added to the image (`eTransferDst` and `eSampled` are always set); add for example
  /// `eTransferSrc` to read it back.
  vk::ImageUsageFlags extra_usage{};
  /// Memory of the image (see `ImageUploadDescription::allocation`).
  graphics::ImageAllocationDescription allocation{};
  /// How a three-component atlas is handled. Recommended: `Rgb8Policy::expand_to_rgba8`. Only
  /// `msdf` atlases can have `rgb8` pages; for every other kind the value is not used (but it
  /// must still be an enumerator).
  Rgb8Policy rgb8;
  /// The layout transition the plan states after the upload (see
  /// `ImageUploadDescription::layout_transition`). Default `none`.
  LayoutTransition layout_transition = LayoutTransition::none;
  /// Only with `shader_read_only`: the stages that read the atlas afterwards. Default: the
  /// fragment shader. Empty is `invalid_description` when a transition is requested.
  vk::PipelineStageFlags2 consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;
  /// The UV inset (in texels) the atlas lookup uses: pass the same value to
  /// `GlyphIndex::build`. The plan carries it so that the two cannot disagree silently. Finite,
  /// at least 0 and, for every entry, `2 * inset` below the entry's content width and height
  /// (the rule of `asset::uvFromRect`), else `invalid_description`. 0.5 keeps bilinear filtering
  /// off the neighbouring glyph. The upload itself does not use it.
  float uv_inset_texels;

  /// `rgb8` and `uv_inset_texels` are required.
  constexpr GlyphAtlasUploadDescription(Rgb8Policy rgb8_policy, float inset_texels) noexcept
      : rgb8(rgb8_policy), uv_inset_texels(inset_texels) {}
};

/// The numbers a glyph shader needs about the atlas, computed once from the atlas. Plain data,
/// trivially copyable (the application puts it in a uniform buffer or push constants as it
/// likes; no layout is imposed here).
struct GlyphAtlasParams {
  /// The width of the distance field's ramp in bake pixels: `2 * df.range_px` (see
  /// `screenPxRange`). 0 for `coverage` and `color_bgra`.
  float px_range = 0.0F;
  /// The stored value at the outline (`df.edge_value`). 0 for `coverage` and `color_bgra`.
  float edge_value = 0.0F;
  /// The size the glyphs were baked at in pixels per em: `df.em_pixels` for a distance field; for
  /// `coverage` and `color_bgra` the raster size of the entries when they all share one, and 0
  /// when the atlas has no entry or entries of several sizes.
  float bake_em = 0.0F;
  /// The page width in texels.
  float page_w = 0.0F;
  /// The page height in texels.
  float page_h = 0.0F;
  /// The number of pages: the number of array layers of the image.
  std::uint32_t page_count = 0;
  /// Whether the distance field is signed (always true in a plan: unsigned fields are refused);
  /// false for `coverage` and `color_bgra`.
  bool signed_field = false;
  /// Only `color_bgra`: the pages hold premultiplied colour (`AlphaMode::premultiplied`). The
  /// blend state and the shader must agree with it. False for every other kind.
  bool premultiplied = false;
};

/// The result of `planGlyphAtlasUpload`: everything that will be created and uploaded, as plain
/// values the application can inspect, copy and edit before the next step. No Vulkan object
/// exists yet.
///
/// The plan OWNS the layer-major pixels (`pixels`), unlike `ImageUploadPlan`: the pages of an
/// atlas are separate images, so they are concatenated once. The upload items borrow from
/// `pixels`; keep the plan alive and in place (do not copy it: a copy has other storage) until
/// `graphics::prepareUploadBatch` has returned. Editing a member so that they disagree is
/// `GlyphAtlasUploadError::plan_mismatch`.
struct GlyphAtlasUploadPlan {
  /// What the pixels of the atlas mean.
  asset::GlyphRasterKind kind = asset::GlyphRasterKind::coverage;
  /// The Vulkan format (see `planGlyphAtlasUpload` for the mapping); equal to `upload.format`.
  vk::Format format = vk::Format::eUndefined;
  /// True when the atlas had three-component pages that were expanded to four components.
  bool source_was_rgb8 = false;
  /// The component mapping of the view: identity, except for `color_bgra`, where the image is
  /// RGBA but the bytes are B, G, R, A, so R and B are swapped (`r = B`, `g = G`, `b = R`,
  /// `a = A`).
  vk::ComponentMapping view_swizzle{};
  /// The numbers for the shader.
  GlyphAtlasParams params{};
  /// The inset the description named (pass it to `GlyphIndex::build`).
  float uv_inset_texels = 0.0F;
  /// All pages concatenated layer-major (page 0 first), tightly packed, one mip level, in the
  /// effective pixel format (so `rgba8` after an `rgb8` expansion).
  asset::ImageData pixels;
  /// The image plan: the `ImageUploadPlan` `planImageUpload` made for `pixels` with no mip
  /// generation. `upload.image` is the image that is created (2D, `array_layers` = page count),
  /// `upload.subresources` has one entry per page, `upload.copy_layout`, `upload.final_layout` and
  /// `upload.transition_barriers` state the layouts.
  ImageUploadPlan upload;

  /// Equal to `upload.final_layout`: the layout the image is in once the upload (and the
  /// transition, if requested) has executed.
  [[nodiscard]] vk::ImageLayout finalLayout() const noexcept { return upload.final_layout; }
};

/// The failures of this part of the Integration. Failures of the delegated validators are
/// returned unchanged: an atlas that fails `asset::validate` gives its `asset::FontError`, a
/// failed `convertImage` its `asset::ImageProcessError`, `planImageUpload` its
/// `ImageUploadError` or `asset::ImageDataError`, and `graphics::createImage` its
/// `graphics::ImageError`. Values start at 1; new values are appended.
enum class GlyphAtlasUploadError : std::uint8_t {
  /// The atlas has no pixel pages (a pack plan): there is nothing to upload.
  no_pixels = 1,
  /// A distance-field atlas is not signed (`df.is_signed == false`). The baseline shader needs a
  /// signed field; a custom shader may read an unsigned one from an image the application makes
  /// with `planImageUpload` directly.
  unsupported_distance_field,
  /// The atlas has `rgb8` pages and the description says `Rgb8Policy::reject`.
  unsupported_format,
  /// The device cannot sample the format with a linear filter, which the sampler needs (float
  /// formats only; the 8-bit formats are required to).
  linear_filter_unsupported,
  /// The device cannot sample the image or use it as a transfer destination in this format with
  /// optimal tiling.
  device_format_unsupported,
  /// The page count is above the device's `maxImageArrayLayers`.
  array_layers_exceeded,
  /// A page is wider or higher than the device's `maxImageDimension2D`.
  image_dimension_exceeded,
  /// A plan is not self-consistent, or the `Image`, the `ImageView` parent or the format
  /// properties are not those of the plan.
  plan_mismatch,
  /// A size does not fit its type (a total byte count above `std::size_t`, or `2 * df.range_px`
  /// beyond float). Defensive: unreachable through a validated atlas on a 64-bit platform. A row
  /// beyond the Vulkan limit is the `ImageUploadError::size_overflow` of the image plan.
  size_overflow,
  /// A description holds a value that is not defined: `rgb8` or `layout_transition` is not an
  /// enumerator, `consumer_stages` is empty with a transition, or `uv_inset_texels` is not valid
  /// for the atlas.
  invalid_description,
  /// `uploadGlyphAtlasBlocking` (glyph_atlas_upload_convenience.hpp): the fence did not signal
  /// within the timeout. The GPU may still use the resources, so they were deliberately not
  /// destroyed.
  wait_timeout,
};

/// The category of GlyphAtlasUploadError codes (name
/// "terreate.integration.asset_graphics.glyph_atlas_upload").
[[nodiscard]] auto glyph_atlas_upload_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a GlyphAtlasUploadError.
[[nodiscard]] auto make_error_code(GlyphAtlasUploadError error) noexcept -> std::error_code;

/// Step 1, CPU only: describes how `atlas` becomes one Vulkan array image. Nothing is created and
/// no Vulkan function is called. Allocation failure throws `std::bad_alloc`.
///
/// Checks run in this order, nothing is repaired: `asset::validate(atlas, {defaultAtlasLimits(),
/// check_overlap = false})` (its `asset::FontError` is returned unchanged; the overlap check is the
/// packer's, it cannot make an upload wrong); no pages (`no_pixels`); the description
/// (`invalid_description`); an unsigned distance field (`unsupported_distance_field`); `rgb8`
/// pages with `Rgb8Policy::reject` (`unsupported_format`); the pixel assembly and
/// `planImageUpload` (their errors unchanged).
///
/// The image has `array_layers` = the page count (always an array, also for one page), the page
/// extent, one mip level, and the pages concatenated layer-major (page `i` is layer `i`). The
/// page row pitch of the atlas is irrelevant: the plan repacks tightly. The format mapping:
///
/// | atlas kind | page format | Vulkan format | view swizzle |
/// | --- | --- | --- | --- |
/// | coverage | r8 | R8_UNORM | identity |
/// | sdf, psdf | r8 | R8_UNORM | identity |
/// | sdf, psdf | r32f | R32_SFLOAT | identity |
/// | msdf | rgb8 (expanded) | R8G8B8A8_UNORM, alpha 255 | identity |
/// | msdf, mtsdf | rgba8 | R8G8B8A8_UNORM | identity |
/// | msdf, mtsdf | rgba32f | R32G32B32A32_SFLOAT | identity |
/// | color_bgra | rgba8, linear | R8G8B8A8_UNORM | R and B swapped |
/// | color_bgra | rgba8, srgb | R8G8B8A8_SRGB | R and B swapped |
///
/// The sRGB decode of a `color_bgra` image happens when the texel is read, before the view
/// swizzle, so swapping the channels of the stored bytes is safe. No distance field is ever an
/// sRGB view.
[[nodiscard]] auto planGlyphAtlasUpload(const asset::GlyphAtlas &atlas,
                                        const GlyphAtlasUploadDescription &description)
    -> terreate::Result<GlyphAtlasUploadPlan>;

/// Step 2: creates the image the plan describes (`createImage` of the image plan). No data is
/// copied, no GPU work is recorded and no view or sampler is created; the image is in
/// `eUndefined`. `GlyphAtlasUploadError::plan_mismatch` for a plan that is not self-consistent;
/// creation errors are returned unchanged.
[[nodiscard]] auto createGlyphAtlasImage(const graphics::Allocator &allocator,
                                         const GlyphAtlasUploadPlan &plan)
    -> terreate::Result<graphics::Image>;

/// Step 3: the upload items for `graphics::prepareUploadBatch`, one per page (layer-major), each
/// with the plan's copy layout. The items borrow `plan.pixels` and `destination` (see
/// `imageUploadItems`): keep the plan alive and in place until `graphics::prepareUploadBatch` has
/// returned and `destination` alive and in place through every GPU use. `plan_mismatch` when the
/// plan is not self-consistent or `destination` is not the image created from it. No command is
/// recorded and nothing is submitted. Before `graphics::recordUploadBatch` the application moves
/// every layer from `eUndefined` to `plan.upload.copy_layout` (see `ImageUploadPlan::copy_layout`).
[[nodiscard]] auto glyphAtlasUploadItems(const GlyphAtlasUploadPlan &plan,
                                         const graphics::Image &destination)
    -> terreate::Result<std::vector<graphics::ImageUploadItem>>;

/// Optional, recording only: the transition barrier of the plan (see
/// `recordImageUploadTransition`, to which this is a checked wrapper). `no_transition` of
/// `ImageUploadError` for a plan made with `LayoutTransition::none`; `plan_mismatch` for a plan or
/// image that is not consistent.
[[nodiscard]] auto recordGlyphAtlasUploadTransition(const graphics::Device &device,
                                                    const graphics::CommandBuffer &command,
                                                    const GlyphAtlasUploadPlan &plan,
                                                    const graphics::Image &image)
    -> terreate::Result<void>;

/// The view the shader samples: `e2DArray` over layer 0..page_count-1 and the one mip level, in
/// the plan's format with `plan.view_swizzle`. Pass it to `graphics::createImageView` with the
/// image of the plan. Pure; no object is created.
[[nodiscard]] auto glyphAtlasViewDescription(const GlyphAtlasUploadPlan &plan)
    -> graphics::ImageViewDescription;

/// The sampler of the baseline glyph shader: minification and magnification linear, mipmap mode
/// nearest (there is one level), every address mode clamp to edge, no anisotropy, no compare, no
/// unnormalized coordinates, LOD range 0. Linear filtering of a float format needs a device
/// feature, see `checkGlyphAtlasSupport`. Pure; no object is created.
[[nodiscard]] auto glyphAtlasSamplerDescription(const GlyphAtlasUploadPlan &plan)
    -> graphics::SamplerDescription;

/// Whether the device can use the plan's format: `properties` (from
/// `graphics::queryFormatProperties` for `plan.format`) must list, for optimal tiling, sampled
/// image and transfer destination (`device_format_unsupported`), and for a float format also
/// linear sampling filter (`linear_filter_unsupported`: the sampler of this header is linear).
/// `plan_mismatch` when `properties` are those of another format. CPU only. The usage in
/// `GlyphAtlasUploadDescription::extra_usage` is not checked.
[[nodiscard]] auto checkGlyphAtlasSupport(const GlyphAtlasUploadPlan &plan,
                                          const graphics::FormatProperties &properties)
    -> terreate::Result<void>;

/// Whether the device limits allow the image: the page size is at most `maxImageDimension2D` in
/// both dimensions (`image_dimension_exceeded`) and the page count at most `maxImageArrayLayers`
/// (`array_layers_exceeded`). `limits` is `vk::PhysicalDeviceLimits` of the device (as the
/// pipeline checks take it; `graphics::FormatProperties` does not carry limits). The
/// format-specific limits of `vkGetPhysicalDeviceImageFormatProperties` are not queried here.
[[nodiscard]] auto checkGlyphAtlasLimits(const GlyphAtlasUploadPlan &plan,
                                         const vk::PhysicalDeviceLimits &limits)
    -> terreate::Result<void>;

} // namespace terreate::integration::asset_graphics

namespace std {
/// Lets GlyphAtlasUploadError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::GlyphAtlasUploadError>
    : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_ATLAS_UPLOAD_HPP
