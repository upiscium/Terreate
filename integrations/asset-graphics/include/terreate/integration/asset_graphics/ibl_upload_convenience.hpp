#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_IBL_UPLOAD_CONVENIENCE_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_IBL_UPLOAD_CONVENIENCE_HPP

#include <array>
#include <cstdint>
#include <optional>

#include <terreate/asset/ibl_data.hpp>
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
#include <terreate/integration/asset_graphics/ibl_upload.hpp>

/// The beginner-oriented layer over the explicit IBL steps (#290, part 4), in the shape of
/// `glyph_atlas_upload_convenience.hpp`, which it mirrors: the same two ways to use it and the
/// same things owned.
///
/// Everything here is written with the public steps (`planIblUpload`, `createIblImages`,
/// `iblUploadItems`, `recordIblUploadTransition`, the view and sampler descriptions), the
/// Graphics barrier and upload batch helpers and `graphics::submitFenced`. It is a separate
/// header so that code that only wants the explicit steps does not see it.
///
/// - `submitIblUpload` does not wait. The application owns the command buffer, the queue, the
///   fence and the retirement.
/// - `uploadIblBlocking` waits for the GPU, and its name says so. It owns its own command pool,
///   command buffer and fence, and returns the plan and the GPU objects.
///
/// Both also create the `ImageView` and the `Sampler` of every image (the shader needs exactly
/// those and the plan states them), bundled in `IblGpu`. Neither checks the device
/// (`checkIblSupport` and `checkIblLimits` need the physical device, which the convenience does
/// not have): a device that refuses an image gives the `graphics::ImageError`, one that refuses
/// a linear sampler of a float format gives the `graphics::SamplerError` or, with validation, a
/// message when the sampler is used.
namespace terreate::integration::asset_graphics {

/// What to create and how, for the convenience: the choices of `IblUploadDescription` with one
/// documented default that differs: `layout_transition` is `LayoutTransition::shader_read_only`
/// here (the explicit steps keep `none`), so that the images can be sampled after the fence.
struct IblUploadConvenienceDescription {
  /// Usage added to every image (`eTransferDst` and `eSampled` are always set).
  vk::ImageUsageFlags extra_usage{};
  /// Memory of the images.
  graphics::ImageAllocationDescription allocation{};
  /// The layout the images are left in. Default `shader_read_only`.
  LayoutTransition layout_transition = LayoutTransition::shader_read_only;
  /// Only with `shader_read_only`: the stages that read the images afterwards. Default: the
  /// fragment shader.
  vk::PipelineStageFlags2 consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;
};

/// The `IblUploadDescription` the convenience description means (the same fields). Plain data;
/// edit it and call the explicit steps when you need more control.
[[nodiscard]] auto toIblUploadDescription(const IblUploadConvenienceDescription &description)
    -> IblUploadDescription;

/// An environment on the GPU: the images, a view of each and the samplers, with the numbers the
/// shader needs. Move-only (its members are).
///
/// The members are declared images, views, samplers so that they are destroyed in the order
/// samplers, views, images: Graphics requires a view to be destroyed before its image. Moving the
/// whole value keeps that order; moving a single member out is the application's care.
///
/// OWNERSHIP AND LIFETIME: the application owns this value. Destroying it (or move-assigning over
/// it) does not wait for the GPU: complete or retire every GPU use first. Pass the members to a
/// `graphics::RetirementQueue` with the receipts of the submissions that used them, as the other
/// examples do, and destroy the Device and the Allocator after. In `IblUploadSubmission` the
/// upload is not complete until its fence has signaled.
///
/// The shader contract (what to compute with these) is in `ibl_upload.hpp`.
struct IblGpu {
  /// The images (in `plan.finalLayout()` once the upload has completed).
  IblImages images;
  /// `eCube` over the six layers and every mip level of the specular cube.
  graphics::ImageView specular_view;
  /// `eCube` view of the irradiance cube, present exactly when `images.irradiance` is.
  std::optional<graphics::ImageView> irradiance_view;
  /// `e2D` view of the BRDF LUT.
  graphics::ImageView brdf_view;
  /// Trilinear, clamp to edge, `maxLod` = `specular_mip_count - 1`
  /// (`iblSpecularSamplerDescription`).
  graphics::Sampler specular_sampler;
  /// The sampler of the irradiance cube, present exactly when `images.irradiance` is.
  std::optional<graphics::Sampler> irradiance_sampler;
  /// Linear, clamp to edge, one level (`iblBrdfSamplerDescription`).
  graphics::Sampler brdf_sampler;
  /// The packed SH9 irradiance coefficients, present when `IblData::irradiance_sh` was. The
  /// application copies it into its own uniform or storage buffer.
  std::optional<GpuSh9> irradiance_sh;
  /// `IblData::specular_mip_count`: the shader needs `mip_count - 1` for the lookup.
  std::uint32_t specular_mip_count = 0;
  /// `IblData::roughness_mapping`.
  asset::RoughnessMipMapping roughness_mapping{};
  /// `IblData::intensity`: the application's own multiplier (nothing here applies it).
  double intensity = 0.0;
  /// `IblData::rotation`, row-major (see `asset::IblData`): nothing here applies it.
  std::array<double, 9> rotation = asset::kIdentityRotation;
};

/// What `submitIblUpload` returns. Move-only.
///
/// The GPU has been given work that reads `staging` and writes the images, and nothing has proved
/// it complete. Keep all of it alive until the fence is signaled, then hand `staging` to a
/// `graphics::RetirementQueue` with `receipt` (`retirement.retire(submission.staging,
/// {&submission.receipt, 1})`) and retire or keep the environment as for any image. Destroying this
/// value early is a contract violation that nothing tracks.
struct IblUploadSubmission {
  /// What was planned (the effective state: formats, layouts, mip count). The plan holds no
  /// pixels.
  IblUploadPlan plan;
  /// The images, views and samplers.
  IblGpu gpu;
  /// The staging owner. Ready for `RetirementQueue::retire` with `receipt`.
  graphics::PreparedUploadBatch staging;
  /// The evidence of the one successful submission, for `retire`. Not a completion claim.
  graphics::SubmissionReceipt receipt;
};

/// Non-blocking upload of `data`: plans (`planIblUpload` with `toIblUploadDescription`), creates
/// the images, views and samplers, prepares the staging batch, then records into `command`
///
/// 1. a barrier from `eUndefined` to the copy layout for every subresource of every image (top
///    of pipe to transfer write: the images have no earlier use),
/// 2. the upload batch (`graphics::recordUploadBatch`),
/// 3. unless `layout_transition` is `none`, `recordIblUploadTransition` (transfer write to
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
/// Lifetimes: `data` and `description` are only read during the call (the pixels are copied into
/// staging). `device`, `allocator`, `command`'s pool and `fence` must outlive every GPU use of the
/// result; the command buffer and the fence stay alive and untouched until the fence is signaled
/// and the staging retired.
///
/// Errors are those of the explicit steps, unchanged (`asset::IblError`, `asset::ImageDataError`,
/// `IblUploadError`, `ImageUploadError`, `graphics::ImageError`, `graphics::ImageViewError`,
/// `graphics::SamplerError`, `graphics::UploadError`, `graphics::CommandError`,
/// `graphics::SubmissionError`, native errors). On any error everything this call created is
/// destroyed before returning, which is right for every failure before the native submit and for a
/// rejected submit; a submit that failed with a lost device is the application's lost-device case.
/// After an error `command` is left as it was reached.
[[nodiscard]] auto
submitIblUpload(const graphics::Device &device, const graphics::Allocator &allocator,
                graphics::Queue queue, graphics::CommandBuffer &command,
                const graphics::Fence &fence, graphics::CompletionIdentity identity,
                const asset::IblData &data, const IblUploadConvenienceDescription &description)
    -> terreate::Result<IblUploadSubmission>;

/// What `uploadIblBlocking` returns: the plan and the environment. The upload is complete and the
/// images are in `plan.finalLayout()`.
struct IblUploadResult {
  IblUploadPlan plan;
  IblGpu gpu;
};

/// BLOCKING upload of `data`: creates its own command pool (on `queue`'s family), command buffer
/// and fence, performs `submitIblUpload`, then waits on the fence for at most `timeout_ns`
/// (`UINT64_MAX` waits without limit, 0 only polls and so abandons the resources unless the copy
/// already finished; there is no default), then destroys the helper objects, the staging
/// included. It returns only when the copies and the transition have completed.
///
/// Use it for start-up code where stalling is acceptable. It owns the submission on `queue`: the
/// application externally synchronizes `queue` and its family as for any `graphics::submit`, and
/// holds its queue lock for the whole call, including the wait. `data` and `description` are only
/// read during the call; `device`, `allocator` and `queue` must outlive the returned value.
///
/// Errors before the submit are those of `submitIblUpload`. A fence wait that returns a native
/// error is returned unchanged; one that times out returns `IblUploadError::wait_timeout`. In both
/// cases the GPU may still be using the staging memory, the images and the helper objects, so none
/// of them is destroyed: they are deliberately leaked and the application should treat the device
/// as lost or hung.
[[nodiscard]] auto uploadIblBlocking(const graphics::Device &device,
                                     const graphics::Allocator &allocator, graphics::Queue queue,
                                     const asset::IblData &data, std::uint64_t timeout_ns,
                                     const IblUploadConvenienceDescription &description)
    -> terreate::Result<IblUploadResult>;

} // namespace terreate::integration::asset_graphics

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_IBL_UPLOAD_CONVENIENCE_HPP
