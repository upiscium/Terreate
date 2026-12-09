# Image-based lighting on the GPU: uploading `IblData` (#290)

This page describes part 4 of #290 in `Terreate::IntegrationAssetGraphics`: an `asset::IblData` (the CPU data of [Image-based lighting (#290)](asset.md#image-based-lighting-290): the prefiltered specular cube, the optional irradiance cube, the BRDF LUT and the SH9 irradiance) becomes up to three `graphics::Image` objects, the descriptions of their views and samplers, and the SH9 coefficients packed for a uniform or storage buffer.

It is the same explicit sequence as the other uploads of the Integration, and it is built on `image_upload.hpp`; the only step that creates objects is `createIblImages` (the images), the only one that records is the opt-in `recordIblUploadTransition`; nothing submits, waits, creates a view or a sampler (the `...Description` functions only describe them), generates mips or transitions a layout unless `LayoutTransition` is named. The consumer stages and the transition are checked to be the same for the three images, and a plan whose `intensity` or `rotation` was edited to a non-finite or negative value is `plan_mismatch` (the orthonormality of an edited rotation is checked only by `asset::validate`). There is **no shader, no pipeline, no descriptor set and no lighting model** here: a PBR shader belongs to the renderer (#289); this page states the sampling contract that a shader author needs.

```cpp
#include <terreate/integration/asset_graphics/ibl_upload.hpp>

namespace ag = terreate::integration::asset_graphics;

auto plan = terreate::unwrap(ag::planIblUpload(data, {}));                // 1. the observable effective state
auto images = terreate::unwrap(ag::createIblImages(allocator, plan));     // 2. the images
auto items = terreate::unwrap(ag::iblUploadItems(plan, data, images));    // 3. for graphics::prepareUploadBatch
// ... barrier eUndefined -> plan.specular.copy_layout for every image, record the batch,
//     ag::recordIblUploadTransition(...) if you named LayoutTransition::shader_read_only
auto view = graphics::createImageView(device, images.specular, ag::iblSpecularViewDescription(plan));
auto sampler = graphics::createSampler(device, ag::iblSpecularSamplerDescription(plan));
const ag::GpuSh9 sh = *plan.irradiance_sh;                               // copy into your own buffer
```

The beginner layer is `<terreate/integration/asset_graphics/ibl_upload_convenience.hpp>`: `uploadIblBlocking` (waits, says so in the name) and `submitIblUpload` (does not wait; you own the command buffer, the fence and the retirement) create the images, the views and the samplers and return them in the move-only `IblGpu`, which carries `GpuSh9`, `specular_mip_count`, `roughness_mapping`, `intensity` and `rotation` for the shader. `IblGpu` declares the images, then the views, then the samplers, so that they are destroyed in the order Graphics requires (a view before its image); like `GlyphAtlasGpu` it does not wait for the GPU when destroyed.

## What was found about cube uploads

The question was whether the existing uncompressed `ImageUploadPlan` can create a cube-compatible image with mip levels and float formats. Reading the code:

- `planImageUpload` accepts a six-layer 2D `ImageData` with any number of mip levels and `rg32f` / `rgba32f` (`R32G32_SFLOAT`, `R32G32B32A32_SFLOAT`), and plans one copy region per (mip, layer), layer-major. The pixel path needs nothing new.
- It does **not** set `ImageUploadPlan::image.flags`: the field stays empty, so the image it describes is not cube compatible and `graphics::createImageView` refuses an `eCube` view of it (`graphics::createImageView` requires `eCubeCompatible`; `e2DArray` views of the same image work either way).
- `graphics::ImageDescription::flags` exists and `graphics::createImage` accepts exactly `eCubeCompatible` (2D, square, layers a multiple of six, one sample). `planCompressedImageUpload` sets it when the data has six faces (the approach reused here).
- `ImageUploadPlan` is plain data, `createImage(allocator, ImageUploadPlan)` forwards `plan.image` (flags included) and none of the plan checks (`planProblem`, `configurationMatches`) looks at `flags`.

So **nothing in the merged public API had to change**: `planIblUpload` calls `planImageUpload` for each image and then names `image.flags = eCubeCompatible` in the plan of the two cubes, which is the same value the compressed path writes; the plan checks of `ibl_upload.hpp` (not those of `image_upload.hpp`) refuse a cube plan without the flag or a LUT with it (`plan_mismatch`). The only change next to the merged code is documentation: `ImageUploadPlan::image` states that `flags` is empty from `planImageUpload` and is forwarded by `createImage`. A direct user of `planImageUpload` who wants a cube image can do the same two-line edit; a dedicated cube option in `ImageUploadDescription` was not added (it would be a second way to say what the plan already states, and `ImageUploadDescription` is a merged public struct).

## What is created

| Image | Format | Shape | Flags | Source |
| --- | --- | --- | --- | --- |
| `plan.specular` | `R32G32B32A32_SFLOAT` | 2D, square, 6 layers, `specular_mip_count` levels | `eCubeCompatible` | `IblData::specular_cube` |
| `plan.irradiance` (optional) | `R32G32B32A32_SFLOAT` | 2D, square, 6 layers, the levels of that cube | `eCubeCompatible` | `IblData::irradiance_cube` |
| `plan.brdf_lut` | `R32G32_SFLOAT` | 2D, square, 1 layer, 1 level | none | `IblData::brdf_lut` |

Layer `i` is the face `+X, -X, +Y, -Y, +Z, -Z` (the Vulkan cube map order, which is also the layer order of `prefilterSpecular`). Every mip level of the data is uploaded as it is (`MipGeneration::none`, never generated here). Usage is `eTransferDst | eSampled` plus `IblUploadDescription::extra_usage`; the layout transition (`none` or `shader_read_only` with `consumer_stages`) is the same for the three images and the plan's `finalLayout()` says where they end up. Each `ImageUploadPlan` can be inspected and edited before `createIblImages` (an inconsistent edit is `IblUploadError::plan_mismatch`).

**Views** (descriptions only): `iblSpecularViewDescription` is `eCube` over layers 0 to 5 and **every mip level** (`baseMipLevel` 0, `levelCount` = `specular_mip_count`), identity swizzle, in the image's format; `iblIrradianceViewDescription` the same for the irradiance cube (empty when the plan has none); `iblBrdfViewDescription` is `e2D`. `eCubeArray` needs the `imageCubeArray` feature and is not used.

**Samplers** (descriptions only): the specular cube is sampled **trilinearly**: `magFilter` and `minFilter` linear, `mipmapMode` LINEAR (the lookup `roughness * (mip_count - 1)` falls between two levels), every address mode clamp-to-edge, `minLod` 0, `maxLod` = `specular_mip_count - 1`, no anisotropy, no compare, no bias, normalized coordinates. The irradiance cube has the same sampler with `maxLod` = its levels - 1. The LUT is linear with `mipmapMode` nearest, clamp-to-edge and `maxLod` 0 (the first and last half texel are extrapolated by the clamp, as `integrateBrdfLut` documents). Cube filtering is seamless across faces in core Vulkan.

## The packed SH9 (`GpuSh9`)

```cpp
struct GpuSh9 { std::array<std::array<float, 4>, 9> coefficients; };   // 144 bytes, alignment 4
```

Layout: nine consecutive `vec4`; element `k` is `(red_k, green_k, blue_k, 0)` for the coefficient `k` of `Sh9Coefficients::rgb` (the order L00, L1-1, L10, L11, L2-2, L2-1, L20, L21, L22 of [the SH9 section](asset.md#diffuse-irradiance-spherical-harmonics-sh9)), each converted from `double` by `static_cast<float>`. That is `vec4 sh[9]` in a std140 uniform block (array stride 16, no padding between elements; give the member a 16-byte-aligned offset) and in a std430 or scalar storage buffer. The C++ struct is asserted: size 144, alignment 4, standard layout, trivially copyable, `coefficients` at offset 0 (`static_assert` in the header, repeated in `integration.asset_graphics.ibl_plan`, which also pins an FNV-1a hash of the bytes of a known packing). The values are those of `IblData::irradiance_sh`: the IRRADIANCE `E(n)`, not `E / pi`. `packSh9ForGpu` is a pure function; the application copies the struct into its own buffer: there is no uniform buffer object here. A coefficient that does not fit a `float` is refused by `planIblUpload` (`IblUploadError::sh_out_of_float_range`); NaN and infinity were refused by `asset::validate`.

## The sampling contract

For the shader author; nothing here enforces it, there is no shader. `d_world` is the normal (diffuse) or the reflection vector `R = reflect(-V, N)` (specular).

```glsl
// rotation: IblData::rotation row-major, as three vec3 rows (row0, row1, row2) of the application's
// own uniform data. (A GLSL mat3 is column-major: building one from the rows needs a transpose.)
vec3 d_env = vec3(dot(row0, d_world), dot(row1, d_world), dot(row2, d_world));

// Specular environment: trilinear; RoughnessMipMapping::linear_in_mip.
vec3 prefiltered = textureLod(specular_cube, d_env, roughness * float(mip_count - 1)).rgb;
// Split sum: x = NdotV, y = roughness, R = A (scale), G = B (bias); no flip of y (row 0 = roughness 0).
vec2 ab = texture(brdf_lut, vec2(NdotV, roughness)).rg;
vec3 specular = intensity * prefiltered * (F0 * ab.x + ab.y);

// Diffuse from SH9 (the irradiance E, not E / pi), n = normalize(d_env), c[k] = sh[k].rgb:
//   Y0 = 0.282095
//   Y1 = 0.488603 * n.y   Y2 = 0.488603 * n.z   Y3 = 0.488603 * n.x
//   Y4 = 1.092548 * n.x * n.y   Y5 = 1.092548 * n.y * n.z
//   Y6 = 0.315392 * (3 * n.z * n.z - 1)
//   Y7 = 1.092548 * n.x * n.z   Y8 = 0.546274 * (n.x * n.x - n.y * n.y)
vec3 E = c[0] * Y0 + c[1] * Y1 + ... + c[8] * Y8;
vec3 diffuse = intensity * albedo / PI * max(E, 0.0);   // the clamp is the shader's choice
```

Everything the contract fixes: `roughness * (mip_count - 1)` is the level for `linear_in_mip` (`mip_count` is `IblGpu::specular_mip_count`); `alpha = roughness^2` was applied by the prefilter and the LUT, so the shader passes the perceptual roughness to both; the LUT is indexed `(NdotV, roughness)`; `intensity` multiplies both terms; the rotation applies to the lookup direction (also for the SH evaluation); the direction space is that of `cubeDirection` (`image_cube.hpp`, the Vulkan cube map convention: +X right, +Y up and +Z forward on the side faces, a left-handed frame), which is exactly what a Vulkan or GLSL `samplerCube` takes, so a renderer in another handedness converts its normals (negating one axis) before the rotation. The split sum assumes `N = V = R` (see the prefilter section of `asset.md`); a multiple-scattering term, a specular occlusion or horizon term, and a tone mapping are not part of this contract.

## Device checks

CPU only, like `checkGlyphAtlasSupport`:

- `checkIblSupport(plan, {rgba32f_properties, rg32f_properties})` with the `graphics::FormatProperties` of `R32G32B32A32_SFLOAT` and `R32G32_SFLOAT` (from `graphics::queryFormatProperties`): each format must support, for optimal tiling, sampled image and transfer destination (`device_format_unsupported`) and **linear sampling filter** (`linear_filter_unsupported`). Linear filtering of 32-bit float formats is OPTIONAL in Vulkan (the format feature `SAMPLED_IMAGE_FILTER_LINEAR`); trilinear filtering of the specular cube needs it as well. A device without it cannot use the samplers of this header: nearest sampling with a manual interpolation, or a half-float path, are not provided (see below). `plan_mismatch` when the properties are those of another format.
- `checkIblLimits(plan, limits)` with `vk::PhysicalDeviceLimits`: a cube at most `maxImageDimensionCube` texels per side (`image_dimension_exceeded`), at least six allowed layers (`array_layers_exceeded`), the LUT at most `maxImageDimension2D`. `imageCubeArray` is not needed.

The convenience layer does not call them (it has no physical device); a refused image is the `graphics::ImageError`.

## Errors

`IblUploadError` (category `terreate.integration.asset_graphics.ibl_upload`; values from 1, append-only): `invalid_description`, `sh_out_of_float_range`, `linear_filter_unsupported`, `device_format_unsupported`, `array_layers_exceeded`, `image_dimension_exceeded`, `plan_mismatch`, `wait_timeout`. Failures of the delegated steps are returned unchanged: `asset::IblError` and `asset::ImageDataError` from `asset::validate(data)` (checked first, so an invalid value is reported before a bad description), `ImageUploadError` from `planImageUpload` and from the transition record (`no_transition`), `graphics::ImageError`, `graphics::ImageViewError`, `graphics::SamplerError`, `graphics::UploadError`.

## Tests and what is verified

- `asset.ibl_data` (CPU, Asset only): see [IblData](asset.md#ibldata-the-consumption-contract).
- `integration.asset_graphics.ibl_plan` (CPU, no device): the formats, the cube flag, the mip structure and the offset, size, pitch and copy region of all 18 subresources of a three-level cube, the carried members, the transitions, every view and sampler description, the packing of `GpuSh9` (hand-written bytes and a pinned hash) and its layout asserts, the support and limit checks with synthetic `FormatProperties` (every named error and the order), and the errors.
- `integration.asset_graphics.ibl_upload` (GPU, every usable device, the validation layer required and silent): a 4x4 specular cube with three levels, a 2x2 irradiance cube with two levels and an 8x8 LUT, each (layer, mip) with its own float pattern, are uploaded through the explicit steps and through both convenience paths (with and without the irradiance cube); the `eCube` views of every level, the `e2D` view of the LUT and the samplers are created (the specular sampler is checked to be trilinear with the full LOD range, a cube view of the LUT is refused); and **every texel of every (layer, mip) of every image is read back with `texelFetch` through an `e2DArray` view of the same image and compared bit for bit** with the pattern, with a negative control (a layer is not another layer). The repository has no shader that samples a cube (`tests/texel_fetch_shader.hpp` reads a `sampler2DArray`) and none was added, so the `eCube` view itself is created and checked but **not sampled**, and the filtering (trilinear lookup) is not exercised. A device without the format features or the linear filtering is SKIP with the reason, never PASS. The plan_mismatch rules are checked with a device (a cube without the flag, a LUT with it, a wrong mip count or layer count, images that lack the irradiance cube, data that is not the plan's).

## Not covered

- **Shaders and PBR**: no shader, pipeline, descriptor layout or lighting model (#289, Rendering). The contract above is documentation.
- **GPU generation** of the irradiance, the prefilter or the LUT (compute shaders): later and separate; the CPU functions are the reference.
- **`rgba16f` or any half-float format**: `ImageData` has none, so there is no path; a device that cannot filter 32-bit floats linearly is refused by name.
- **The example** (part 5 of #290).
- **Real hardware**: the GPU test ran on the devices of the development machine (an NVIDIA GeForce RTX 4080 and the llvmpipe software renderer). Linear filtering and trilinear lookups of float cube maps on other vendors' devices (AMD, Intel, mobile) and the actual numerical result of a trilinear cube lookup are not verified; that belongs to the owner's hardware verification and is not tracked in an Issue by this change.
- **Cube array** (`eCubeArray`), a spherical-harmonics upload to a texture, and updating `intensity` or `rotation` on the GPU: those are the application's own buffers.
