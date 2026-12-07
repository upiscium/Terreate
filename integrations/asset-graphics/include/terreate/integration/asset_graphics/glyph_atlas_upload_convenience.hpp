#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_ATLAS_UPLOAD_CONVENIENCE_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_ATLAS_UPLOAD_CONVENIENCE_HPP

#include <cstdint>

#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/core/result.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/completion.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/upload_batch.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>

/// The beginner-oriented layer over the explicit glyph atlas steps (#344, part 2), in the shape
/// of `image_upload_convenience.hpp`, which it mirrors: the same two ways to use it and the same
/// things owned.
///
/// Everything here is written with the public steps (`planGlyphAtlasUpload`,
/// `createGlyphAtlasImage`, `glyphAtlasUploadItems`, `recordGlyphAtlasUploadTransition`,
/// `glyphAtlasViewDescription`, `glyphAtlasSamplerDescription`), the Graphics barrier and upload
/// batch helpers and `graphics::submitFenced`. It is a separate header so that code that only
/// wants the explicit steps does not see it.
///
/// - `submitGlyphAtlasUpload` does not wait. The application owns the command buffer, the queue,
///   the fence and the retirement.
/// - `uploadGlyphAtlasBlocking` waits for the GPU, and its name says so. It owns its own command
///   pool, command buffer and fence, and returns the atlas and its plan.
///
/// Unlike the plain image convenience, both also create the `ImageView` and the `Sampler` of the
/// atlas (the shader needs exactly those two and the plan states them), bundled in
/// `GlyphAtlasGpu`. Neither checks the device (`checkGlyphAtlasSupport` and
/// `checkGlyphAtlasLimits` need the physical device, which the convenience does not have): a
/// device that refuses the image gives the `graphics::ImageError`.
namespace terreate::integration::asset_graphics {

/// What to create and how, for the convenience: the choices of `GlyphAtlasUploadDescription`
/// with one documented default that differs: `layout_transition` is
/// `LayoutTransition::shader_read_only` here (the explicit steps keep `none`), so that the atlas
/// can be sampled after the fence. `rgb8` and `uv_inset_texels` are constructor arguments.
struct GlyphAtlasUploadConvenienceDescription {
  /// Usage added to the image (`eTransferDst` and `eSampled` are always set).
  vk::ImageUsageFlags extra_usage{};
  /// Memory of the image.
  graphics::ImageAllocationDescription allocation{};
  /// How a three-component atlas is handled (see `GlyphAtlasUploadDescription::rgb8`).
  Rgb8Policy rgb8;
  /// The layout the image is left in. Default `shader_read_only`.
  LayoutTransition layout_transition = LayoutTransition::shader_read_only;
  /// Only with `shader_read_only`: the stages that read the image afterwards. Default: the
  /// fragment shader.
  vk::PipelineStageFlags2 consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;
  /// The UV inset of the atlas lookup (see `GlyphAtlasUploadDescription::uv_inset_texels`).
  float uv_inset_texels;

  /// `rgb8` and `uv_inset_texels` are required.
  constexpr GlyphAtlasUploadConvenienceDescription(Rgb8Policy rgb8_policy,
                                                   float inset_texels) noexcept
      : rgb8(rgb8_policy), uv_inset_texels(inset_texels) {}
};

/// The `GlyphAtlasUploadDescription` the convenience description means (the same fields). Plain
/// data; edit it and call the explicit steps when you need more control.
[[nodiscard]] auto
toGlyphAtlasUploadDescription(const GlyphAtlasUploadConvenienceDescription &description)
    -> GlyphAtlasUploadDescription;

/// A glyph atlas on the GPU: the image, a view of every page and the sampler of the baseline
/// shader, with the numbers the shader needs. Move-only (its members are).
///
/// The members are declared Image, ImageView, Sampler so that they are destroyed in the order
/// Sampler, ImageView, Image: Graphics requires a view to be destroyed before its image. Moving
/// the whole value keeps that order; moving a single member out is the application's care.
///
/// OWNERSHIP AND LIFETIME: the application owns this value. Destroying it (or move-assigning over
/// it) does not wait for the GPU: complete or retire every GPU use first. Pass the members to a
/// `graphics::RetirementQueue` with the receipts of the submissions that used them, as the
/// other examples do, and destroy the Device and the Allocator after. In
/// `GlyphAtlasUploadSubmission` the upload is not complete until its fence has signaled.
struct GlyphAtlasGpu {
  /// The array image, one layer per atlas page. In `plan.upload.final_layout` once the upload has
  /// completed.
  graphics::Image image;
  /// `e2DArray` over every page, in the plan's format and swizzle.
  graphics::ImageView view;
  /// Linear, clamp to edge, no mips (`glyphAtlasSamplerDescription`).
  graphics::Sampler sampler;
  /// The numbers for the shader.
  GlyphAtlasParams params;
  /// The inset the plan carries (pass it to `GlyphIndex::build`).
  float uv_inset_texels = 0.0F;
};

/// What `submitGlyphAtlasUpload` returns. Move-only.
///
/// The GPU has been given work that reads `staging` and writes `atlas.image`, and nothing has
/// proved it complete. Keep all of it alive until the fence is signaled, then hand `staging` to a
/// `graphics::RetirementQueue` with `receipt` (`retirement.retire(submission.staging,
/// {&submission.receipt, 1})`) and retire or keep the atlas as for any image. Destroying this
/// value early is a contract violation that nothing tracks.
struct GlyphAtlasUploadSubmission {
  /// What was planned (the effective state: format, swizzle, params, layouts). Owns the pixels
  /// the staging was filled from: once the staging is prepared, `plan.pixels.data` may be cleared
  /// to free the memory, but the plan is then no longer valid input for the explicit steps.
  GlyphAtlasUploadPlan plan;
  /// The image, view and sampler.
  GlyphAtlasGpu atlas;
  /// The staging owner. Ready for `RetirementQueue::retire` with `receipt`.
  graphics::PreparedUploadBatch staging;
  /// The evidence of the one successful submission, for `retire`. Not a completion claim.
  graphics::SubmissionReceipt receipt;
};

/// Non-blocking upload of `atlas`: plans (`planGlyphAtlasUpload` with
/// `toGlyphAtlasUploadDescription(description)`), creates the image, the view and the sampler,
/// prepares the staging batch, then records into `command`
///
/// 1. a barrier from `eUndefined` to the copy layout for every layer (top of pipe to transfer
///    write: the image has no earlier use),
/// 2. the upload batch (`graphics::recordUploadBatch`),
/// 3. unless `layout_transition` is `none`, `recordGlyphAtlasUploadTransition` (transfer write to
///    sampled reads in `consumer_stages`),
///
/// ends `command` and submits it once with `fence` (`graphics::submitFenced`). It never waits,
/// resets or reuses anything, and hides no other submit.
///
/// Preconditions, all the application's: as for `submitImageUpload` (a command buffer in the
/// recording state from a pool of `queue`'s family, which must support transfer, and graphics or
/// compute for the default transition; an unsignaled fence not in use elsewhere and a valid,
/// never reused `identity`; `device` and `allocator` belong together; synchronization2).
///
/// Lifetimes: `atlas` and `description` are only read during the call (the pixels are copied into
/// the plan, then into staging). `device`, `allocator`, `command`'s pool and `fence` must outlive
/// every GPU use of the result; the command buffer and the fence stay alive and untouched until
/// the fence is signaled and the staging retired.
///
/// Errors are those of the explicit steps, unchanged (`asset::FontError`,
/// `GlyphAtlasUploadError`, `ImageUploadError`, `graphics::ImageError`, `graphics::ImageViewError`,
/// `graphics::SamplerError`, `graphics::UploadError`, `graphics::CommandError`,
/// `graphics::SubmissionError`, native errors). On any error everything this call created is
/// destroyed before returning, which is right for every failure before the native submit and for
/// a rejected submit; a submit that failed with a lost device is the application's lost-device
/// case. After an error `command` is left as it was reached.
[[nodiscard]] auto
submitGlyphAtlasUpload(const graphics::Device &device, const graphics::Allocator &allocator,
                       graphics::Queue queue, graphics::CommandBuffer &command,
                       const graphics::Fence &fence, graphics::CompletionIdentity identity,
                       const asset::GlyphAtlas &atlas,
                       const GlyphAtlasUploadConvenienceDescription &description)
    -> terreate::Result<GlyphAtlasUploadSubmission>;

/// What `uploadGlyphAtlasBlocking` returns: the plan and the atlas. The upload is complete and
/// the image is in `plan.upload.final_layout`.
struct GlyphAtlasUploadResult {
  GlyphAtlasUploadPlan plan;
  GlyphAtlasGpu atlas;
};

/// BLOCKING upload of `atlas`: creates its own command pool (on `queue`'s family), command buffer
/// and fence, performs `submitGlyphAtlasUpload`, then waits on the fence for at most `timeout_ns`
/// (`UINT64_MAX` waits without limit, 0 only polls and so abandons the resources unless the copy
/// already finished; there is no default), then destroys the helper objects, the staging
/// included. It returns only when the copies and the transition have completed.
///
/// Use it for start-up code where stalling is acceptable. It owns the submission on `queue`: the
/// application externally synchronizes `queue` and its family as for any `graphics::submit`, and
/// holds its queue lock for the whole call, including the wait. `atlas` and `description` are only
/// read during the call; `device`, `allocator` and `queue` must outlive the returned atlas.
///
/// Errors before the submit are those of `submitGlyphAtlasUpload`. A fence wait that returns a
/// native error is returned unchanged; one that times out returns
/// `GlyphAtlasUploadError::wait_timeout`. In both cases the GPU may still be using the staging
/// memory, the image and the helper objects, so none of them is destroyed: they are deliberately
/// leaked and the application should treat the device as lost or hung.
[[nodiscard]] auto
uploadGlyphAtlasBlocking(const graphics::Device &device, const graphics::Allocator &allocator,
                         graphics::Queue queue, const asset::GlyphAtlas &atlas,
                         std::uint64_t timeout_ns,
                         const GlyphAtlasUploadConvenienceDescription &description)
    -> terreate::Result<GlyphAtlasUploadResult>;

} // namespace terreate::integration::asset_graphics

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_GLYPH_ATLAS_UPLOAD_CONVENIENCE_HPP
