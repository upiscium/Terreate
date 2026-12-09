#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_IBL_UPLOAD_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_IBL_UPLOAD_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <system_error>
#include <type_traits>
#include <vector>

#include <terreate/asset/ibl_data.hpp>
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

/// The GPU half of `asset::IblData` (#290, part 4): the specular cube with all its mip levels,
/// the optional irradiance cube and the BRDF LUT become `graphics::Image` objects, in the same
/// explicit steps as `image_upload.hpp`, which they are built on, and the SH9 coefficients are
/// packed for a uniform or storage buffer. Nothing here records a command (except
/// `recordIblUploadTransition`, the opt-in barrier), submits work, waits, creates an
/// `ImageView` or a `Sampler` (the `...Description` functions only describe them), generates
/// mips or transitions a layout unless `LayoutTransition` is named. There is NO shader, NO
/// pipeline, NO descriptor and NO lighting model here: they belong to the renderer (#289); this
/// header documents the sampling contract the shader author needs.
///
/// 1. `planIblUpload` describes everything on the CPU (the observable effective state).
/// 2. `createIblImages` creates the images of the plan.
/// 3. `iblUploadItems` gives the items for `graphics::prepareUploadBatch`.
/// 4. `iblSpecularViewDescription` ... and `iblSpecularSamplerDescription` ... say what the
///    application creates with `graphics::createImageView` and `graphics::createSampler`.
/// 5. `checkIblSupport` and `checkIblLimits` ask whether the device can do it.
///
/// The beginner layer over these steps is `ibl_upload_convenience.hpp` (`IblGpu`).
///
/// CUBE UPLOAD. `planImageUpload` does not set `ImageUploadPlan::image.flags` (it is empty), and
/// it accepts a six-layer 2D `ImageData` with mips and float formats without further ado. The
/// cube images of this header are made from it by naming `eCubeCompatible` in the plain-data
/// `image.flags` of the plan (the same flag `planCompressedImageUpload` sets for six faces);
/// `createImage` forwards it, and `graphics::createImageView` then accepts an `eCube` view of the
/// six layers and any mip range. Layer `i` is the face `+X, -X, +Y, -Y, +Z, -Z` (the Vulkan cube
/// map layer order). The pixel upload is the unchanged one, one copy region per (mip, layer).
///
/// SAMPLING CONTRACT (for the shader author; nothing here enforces it):
///
/// ```glsl
/// // d_world: the normal (diffuse) or the reflection vector R (specular), in world space.
/// // rotation: the row-major rows of IblData::rotation as three vec3 (row0, row1, row2).
/// vec3 d_env = vec3(dot(row0, d_world), dot(row1, d_world), dot(row2, d_world));
/// // Specular: trilinear, roughness maps to a mip with RoughnessMipMapping::linear_in_mip.
/// vec3 prefiltered = textureLod(specular_cube, d_env, roughness * float(mip_count - 1)).rgb;
/// // Split sum: x = NdotV, y = roughness, R = A (scale), G = B (bias), no flip of y.
/// vec2 ab = texture(brdf_lut, vec2(NdotV, roughness)).rg;
/// vec3 specular_weight = F0 * ab.x + ab.y;
/// vec3 specular = intensity * prefiltered * specular_weight;
/// // Diffuse from SH9 (the IRRADIANCE E(n), not E / pi): the basis of ibl_sh.hpp, in this
/// // order, with n = normalize(d_env), on the coefficients c[k] = sh[k].rgb of GpuSh9:
/// //   Y0 = 0.282095, Y1 = 0.488603 * n.y, Y2 = 0.488603 * n.z, Y3 = 0.488603 * n.x,
/// //   Y4 = 1.092548 * n.x * n.y, Y5 = 1.092548 * n.y * n.z,
/// //   Y6 = 0.315392 * (3 * n.z * n.z - 1), Y7 = 1.092548 * n.x * n.z,
/// //   Y8 = 0.546274 * (n.x * n.x - n.y * n.y)
/// //   E = sum_k c[k] * Y_k;  diffuse = intensity * albedo / pi * E   (negative E clamped to 0
/// //   is the shader's choice; the band-limited irradiance can dip slightly below 0)
/// ```
///
/// The direction space is that of `cubeDirection` (`image_cube.hpp`, the Vulkan cube map
/// convention: +X right, +Y up and +Z forward on the side faces, a left-handed frame, which is
/// what a Vulkan or GLSL `samplerCube` expects: the direction needs no conversion). The cube
/// filtering is seamless across faces (core Vulkan). Linear filtering of `R32G32B32A32_SFLOAT`
/// and `R32G32_SFLOAT` is an OPTIONAL device capability (`checkIblSupport`).
///
/// Decisions (details in docs/architecture/asset_graphics_ibl.md):
/// - The specular cube is ONE image of six layers and `specular_mip_count` levels; the view
///   covers all levels (the roughness lookup needs trilinear filtering across them).
/// - The images are always `rgba32f` (cubes) and `rg32f` (LUT): there is no half-float path.
/// - No mip generation, ever: the levels are the prefilter's.
namespace terreate::integration::asset_graphics {

/// The SH9 coefficients as the GPU reads them. LAYOUT: nine consecutive `vec4`, element `k` is
/// `(red_k, green_k, blue_k, 0)` for the coefficient `k` of `asset::Sh9Coefficients::rgb` (the
/// basis order of `ibl_sh.hpp`), converted from `double` to `float` by `static_cast` (round to
/// nearest). It is 144 bytes with the 4-byte alignment of `float`, and it fits `vec4 sh[9]` in a
/// std140 uniform block (array stride 16, no padding between elements) and in a std430 or
/// scalar storage buffer. The values are the ones of the `irradiance_sh` member of `IblData`:
/// the IRRADIANCE `E(n)`, not `E / pi`. The application copies the struct into its own buffer.
struct GpuSh9 {
  /// `coefficients[k] = {r, g, b, 0}`.
  std::array<std::array<float, 4>, 9> coefficients{};
};
static_assert(sizeof(GpuSh9) == 9 * 4 * sizeof(float), "GpuSh9 is nine tightly packed vec4");
static_assert(alignof(GpuSh9) == alignof(float), "GpuSh9 has the alignment of float");
static_assert(std::is_standard_layout_v<GpuSh9> && std::is_trivially_copyable_v<GpuSh9>,
              "GpuSh9 is plain data that can be memcpy'd into a buffer");
static_assert(offsetof(GpuSh9, coefficients) == 0, "the coefficients start the struct");

/// Packs `coefficients` into the layout of `GpuSh9`: pure, no allocation. A value outside the
/// range of `float` becomes an infinity (`planIblUpload` refuses it before it gets here).
[[nodiscard]] auto packSh9ForGpu(const asset::Sh9Coefficients &coefficients) noexcept -> GpuSh9;

/// What to create and how. Plain data with documented defaults.
struct IblUploadDescription {
  /// Usage added to every image (`eTransferDst` and `eSampled` are always set); add for example
  /// `eTransferSrc` to read it back.
  vk::ImageUsageFlags extra_usage{};
  /// Memory of the images (see `ImageUploadDescription::allocation`).
  graphics::ImageAllocationDescription allocation{};
  /// The layout transition the plan states after the upload (see
  /// `ImageUploadDescription::layout_transition`), the same for every image. Default `none`.
  LayoutTransition layout_transition = LayoutTransition::none;
  /// Only with `shader_read_only`: the stages that read the images afterwards. Default: the
  /// fragment shader. Empty is `invalid_description` when a transition is requested.
  vk::PipelineStageFlags2 consumer_stages = vk::PipelineStageFlagBits2::eFragmentShader;
};

/// The result of `planIblUpload`: everything that will be created and uploaded, as plain values
/// the application can inspect, copy and edit before the next step. No Vulkan object exists yet.
///
/// Like `ImageUploadPlan` with `MipGeneration::none`, the plan holds no pixels: the upload items
/// borrow them from the `asset::IblData` the plan was made from (see `iblUploadItems`). Editing
/// a member so that the plan disagrees with itself is `IblUploadError::plan_mismatch`.
struct IblUploadPlan {
  /// The specular cube: `rgba32f` (`R32G32B32A32_SFLOAT`), six layers, `specular_mip_count`
  /// levels, `image.flags == eCubeCompatible`, every level uploaded as it is.
  ImageUploadPlan specular;
  /// The irradiance cube, when `IblData::irradiance_cube` is present: as `specular` with the
  /// mip levels of that cube.
  std::optional<ImageUploadPlan> irradiance;
  /// The BRDF LUT: `rg32f` (`R32G32_SFLOAT`), a 2D image of one layer and one level, no flags.
  ImageUploadPlan brdf_lut;
  /// The SH9 coefficients, when `IblData::irradiance_sh` is present (see `GpuSh9`).
  std::optional<GpuSh9> irradiance_sh;
  /// `IblData::specular_mip_count`: the sampler's `maxLod` is this minus 1.
  std::uint32_t specular_mip_count = 0;
  /// `IblData::roughness_mapping`.
  asset::RoughnessMipMapping roughness_mapping{};
  /// `IblData::intensity`: the application's own scalar (not uploaded by anything here).
  double intensity = 0.0;
  /// `IblData::rotation`, row-major (see `asset::IblData`); not uploaded by anything here.
  std::array<double, 9> rotation = asset::kIdentityRotation;

  /// The layout every image is in once the upload (and the transition, if requested) has
  /// executed: `brdf_lut.final_layout` (all the images have the same).
  [[nodiscard]] vk::ImageLayout finalLayout() const noexcept { return brdf_lut.final_layout; }
};

/// The images of an `IblUploadPlan`. Move-only. No ordering constraint among them (they are
/// independent); views and samplers made from them must be destroyed first (`IblGpu` does).
struct IblImages {
  /// The cube of all specular mip levels.
  graphics::Image specular;
  /// The irradiance cube, present exactly when the plan has one.
  std::optional<graphics::Image> irradiance;
  /// The BRDF LUT.
  graphics::Image brdf_lut;
};

/// The failures of this part of the Integration. Failures of the delegated steps are returned
/// unchanged: an `IblData` that fails `asset::validate` gives its `asset::IblError` or
/// `asset::ImageDataError`, `planImageUpload` its `ImageUploadError`, `graphics::createImage` its
/// `graphics::ImageError`. Values start at 1; new values are appended.
enum class IblUploadError : std::uint8_t {
  /// The description holds a value that is not defined: `layout_transition` is not an
  /// enumerator, or `consumer_stages` is empty with a transition.
  invalid_description = 1,
  /// An SH9 coefficient does not fit a `float` (its magnitude is above the largest finite
  /// `float`), so `GpuSh9` would hold an infinity.
  sh_out_of_float_range,
  /// The device cannot sample the format with a linear filter, which the samplers need (the
  /// float formats: linear filtering is optional).
  linear_filter_unsupported,
  /// The device cannot sample the image or use it as a transfer destination in its format with
  /// optimal tiling.
  device_format_unsupported,
  /// A cube has more array layers than the device's `maxImageArrayLayers` allows (a cube needs 6).
  array_layers_exceeded,
  /// An image is larger than the device's `maxImageDimension2D` (the LUT) or
  /// `maxImageDimensionCube` (the cubes).
  image_dimension_exceeded,
  /// A plan is not self-consistent, or the data, the `IblImages` or the format properties are
  /// not those of the plan.
  plan_mismatch,
  /// `uploadIblBlocking` (`ibl_upload_convenience.hpp`): the fence did not signal within the
  /// timeout. The GPU may still use the resources, so they were deliberately not destroyed.
  wait_timeout,
};

/// The category of IblUploadError codes (name "terreate.integration.asset_graphics.ibl_upload").
[[nodiscard]] auto ibl_upload_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of an IblUploadError.
[[nodiscard]] auto make_error_code(IblUploadError error) noexcept -> std::error_code;

/// Step 1, CPU only: describes how `data` becomes the images and the packed SH9. Nothing is
/// created and no Vulkan function is called. Allocation failure throws `std::bad_alloc`.
///
/// Checks run in this order, nothing is repaired: `asset::validate(data)` (its error is
/// returned unchanged), the description (`invalid_description`), `planImageUpload` of the
/// specular cube, the irradiance cube and the LUT (their errors unchanged, for example
/// `ImageUploadError::unaligned_row_pitch`), the SH9 range (`sh_out_of_float_range`).
///
/// Format mapping: specular and irradiance cubes `R32G32B32A32_SFLOAT`, the LUT
/// `R32G32_SFLOAT`. The cubes are 2D images of 6 layers with `eCubeCompatible`; every mip
/// level of `data` is uploaded as it is.
[[nodiscard]] auto planIblUpload(const asset::IblData &data,
                                 const IblUploadDescription &description)
    -> terreate::Result<IblUploadPlan>;

/// Step 2: creates the images the plan describes (`createImage` of each image plan, in the
/// order specular, irradiance, LUT). No data is copied, no GPU work is recorded and no view or
/// sampler is created; the images are in `eUndefined`. `plan_mismatch` for a plan that is not
/// self-consistent; creation errors are returned unchanged and the images made before the
/// failure are destroyed.
[[nodiscard]] auto createIblImages(const graphics::Allocator &allocator, const IblUploadPlan &plan)
    -> terreate::Result<IblImages>;

/// Step 3: the upload items for `graphics::prepareUploadBatch`: those of the specular cube (layer
/// major, every mip), then the irradiance cube, then the LUT, each with the plan's copy layout.
/// The items borrow the pixels of `data` and the images in `images` (see `imageUploadItems`):
/// keep `data` alive and unchanged until `graphics::prepareUploadBatch` has returned, and
/// `images` alive and in place through every GPU use. `plan_mismatch` when the plan is not
/// self-consistent, `data` is not the one the plan was made from (a different extent, mip
/// count, format, or a different presence of the irradiance cube), or `images` are not the
/// ones created from the plan. Before `graphics::recordUploadBatch` the application moves every
/// subresource of every image from `eUndefined` to `plan.specular.copy_layout`.
[[nodiscard]] auto iblUploadItems(const IblUploadPlan &plan, const asset::IblData &data,
                                  const IblImages &images)
    -> terreate::Result<std::vector<graphics::ImageUploadItem>>;

/// Optional, recording only: the transition barrier of every image of the plan (see
/// `recordImageUploadTransition`, to which this is a checked wrapper: one barrier per image).
/// `ImageUploadError::no_transition` for a plan made with `LayoutTransition::none`;
/// `plan_mismatch` for a plan or images that are not consistent.
[[nodiscard]] auto recordIblUploadTransition(const graphics::Device &device,
                                             const graphics::CommandBuffer &command,
                                             const IblUploadPlan &plan, const IblImages &images)
    -> terreate::Result<void>;

/// The view the shader samples the specular environment with: `eCube` over the six layers and
/// EVERY mip level (`baseMipLevel` 0, `levelCount` = `specular_mip_count`), in the plan's format,
/// identity swizzle. Pass it to `graphics::createImageView` with the specular image. Pure.
[[nodiscard]] auto iblSpecularViewDescription(const IblUploadPlan &plan)
    -> graphics::ImageViewDescription;

/// The view of the irradiance cube (`eCube`, six layers, every level of that cube), or empty when
/// the plan has none. Pure.
[[nodiscard]] auto iblIrradianceViewDescription(const IblUploadPlan &plan)
    -> std::optional<graphics::ImageViewDescription>;

/// The view of the BRDF LUT: `e2D`, the one level and layer, `R32G32_SFLOAT`. Pure.
[[nodiscard]] auto iblBrdfViewDescription(const IblUploadPlan &plan)
    -> graphics::ImageViewDescription;

/// The sampler of the specular cube: magnification and minification linear, mipmap mode LINEAR
/// (trilinear: the lookup `roughness * (mip_count - 1)` falls between two levels), every address
/// mode clamp to edge, no anisotropy, no compare, no LOD bias, normalized coordinates,
/// `minLod` 0 and `maxLod` = `specular_mip_count - 1`. Pure.
[[nodiscard]] auto iblSpecularSamplerDescription(const IblUploadPlan &plan)
    -> graphics::SamplerDescription;

/// The sampler of the irradiance cube: as the specular sampler with `maxLod` = the cube's levels
/// minus 1; empty when the plan has none. Pure.
[[nodiscard]] auto iblIrradianceSamplerDescription(const IblUploadPlan &plan)
    -> std::optional<graphics::SamplerDescription>;

/// The sampler of the BRDF LUT: linear filtering, mipmap mode nearest (one level), clamp to edge
/// (the first and last half texel are extrapolated: see `integrateBrdfLut`), `minLod` and `maxLod`
/// 0. Pure.
[[nodiscard]] auto iblBrdfSamplerDescription(const IblUploadPlan &plan)
    -> graphics::SamplerDescription;

/// The `graphics::FormatProperties` of the two formats of an IBL upload, from
/// `graphics::queryFormatProperties` for `vk::Format::eR32G32B32A32Sfloat` and
/// `vk::Format::eR32G32Sfloat`.
struct IblFormatProperties {
  /// For `R32G32B32A32_SFLOAT` (the cubes).
  graphics::FormatProperties rgba32f;
  /// For `R32G32_SFLOAT` (the LUT).
  graphics::FormatProperties rg32f;
};

/// Whether the device can use the plan's formats: each used format must list, for optimal tiling,
/// sampled image and transfer destination (`device_format_unsupported`) and linear sampling
/// filter (`linear_filter_unsupported`; the samplers are linear and trilinear, and float linear
/// filtering is optional). The specular cube is checked first, then the irradiance cube, then
/// the LUT; the detail names the format. `plan_mismatch` when `properties` carry another format.
/// CPU only. `IblUploadDescription::extra_usage` is not checked.
[[nodiscard]] auto checkIblSupport(const IblUploadPlan &plan, const IblFormatProperties &properties)
    -> terreate::Result<void>;

/// Whether the device limits allow the images: each cube has at most `maxImageDimensionCube`
/// texels per side (`image_dimension_exceeded`) and the device allows at least 6 array layers
/// (`array_layers_exceeded`); the LUT at most `maxImageDimension2D`. `limits` is
/// `vk::PhysicalDeviceLimits` of the device. The format-specific limits of
/// `vkGetPhysicalDeviceImageFormatProperties` are not queried; `imageCubeArray` is not needed
/// (the views are `eCube`).
[[nodiscard]] auto checkIblLimits(const IblUploadPlan &plan, const vk::PhysicalDeviceLimits &limits)
    -> terreate::Result<void>;

} // namespace terreate::integration::asset_graphics

namespace std {
/// Lets IblUploadError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::IblUploadError> : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_IBL_UPLOAD_HPP
