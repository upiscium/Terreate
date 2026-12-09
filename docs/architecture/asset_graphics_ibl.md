# Image-based lighting on the GPU: uploading `IblData` (#290)

This page describes part 4 of #290 in `Terreate::IntegrationAssetGraphics`: an `asset::IblData` (the CPU data of [Image-based lighting (#290)](asset.md#image-based-lighting-290): the prefiltered specular cube, the optional irradiance cube, the BRDF LUT and the SH9 irradiance) becomes up to three `graphics::Image` objects, the descriptions of their views and samplers, and the SH9 coefficients packed for a uniform or storage buffer.

It is the same explicit sequence as the other uploads of the Integration, and it is built on `image_upload.hpp`; the only step that creates objects is `createIblImages` (the images), the only one that records is the opt-in `recordIblUploadTransition`; nothing submits, waits, creates a view or a sampler (the `...Description` functions only describe them), generates mips or transitions a layout unless `LayoutTransition` is named. The consumer stages and the transition are checked to be the same for the three images, and a plan whose `intensity` or `rotation` was edited to a non-finite or negative value is `plan_mismatch` (the orthonormality of an edited rotation is checked only by `asset::validate`). There is **no shader, no pipeline, no descriptor set and no lighting model** here: a PBR shader belongs to the renderer (#289); this page states the sampling contract that a shader author needs, and [Using the IBL data in a shader](#using-the-ibl-data-in-a-shader) shows it read end to end by the shaders of `examples/ibl` (demonstrations of the contract, not a supported renderer).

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

## Using the IBL data in a shader

`examples/ibl` is the end-to-end reference of the contract above: one procedural HDR sky is turned into an `IblData`, uploaded with `uploadIblBlocking` and read by one fragment shader that shows the contract three ways. **It is a demonstration of the contract, not a renderer**: the shader (`examples/ibl/shaders/ibl.frag`) is not a PBR model, it has no materials system, no shadows and no tone mapping beyond a two-line Reinhard so that an 8-bit window can show HDR, and nothing of it is installed or part of the library API. A renderer is #289.

The steps, with the file where each one is done (`examples/ibl/ibl_scene.hpp` unless stated):

1. **The data** (`ibl_content.hpp`, no Vulkan). `makeEnvironmentCube` fills the six faces of an `rgba32f` cube with `asset::cubeDirection` (a sky function of the *unit* direction: `cubeDirection` returns a point on the face plane, normalize it first), and `buildContent` calls `asset::buildIblData` with every option stated: a 64-texel cube, 6 levels (64 down to 2 texels, so roughness 1 is not six flat colours), 1024 GGX samples per texel at every level, a 32 x 32 LUT with 256 samples, `intensity` and `rotation`. The reason for each number is a comment in `IblSettings`. Measured: about 0.8 to 1.1 s in a Debug build (it is printed as `build_ms` by the example and by the test), well under that in an optimised one.
2. **The upload** (`Scene::create`). `uploadIblBlocking(device, allocator, queue, data, timeout, {})` with the default description leaves the three images in `ShaderReadOnlyOptimal` for the fragment stage. Before it, the example asks `checkDeviceSupport` (`planIblUpload`, `checkIblSupport`, `checkIblLimits` with the `FormatProperties` of the two formats): a device that cannot filter 32-bit floats linearly is reported as such (`frames=SKIP reason=...`, never PASS) and nothing substitutes another format.
3. **The SH9 buffer.** `IblGpu::irradiance_sh` (a `GpuSh9`) is copied with `memcpy` into one host-visible uniform buffer of 144 bytes, written once and flushed. The shader declares it as `layout(std140) uniform ShBlock { vec4 sh[9]; }`.
4. **The descriptor set**: binding 0 the SH9 buffer, binding 1 a `samplerCube` (the specular `eCube` view with the trilinear sampler of `IblGpu`), binding 2 a `sampler2D` (the LUT view with its linear sampler), all for the fragment stage. The rotation rows, the intensity, the mip count, the target size and the materials are push constants (112 bytes, `PushConstants` in `ibl_layout.hpp`), so nothing is rewritten in a buffer while a frame may read it.
5. **The shader** (the same functions as the contract, with `pc.env.y` the mip count and `pc.env.x` the intensity):

```glsl
vec3 toEnvironment(vec3 d_world) {                       // d_env = R * d_world, rows from the push constants
  return vec3(dot(pc.rot0.xyz, d_world), dot(pc.rot1.xyz, d_world), dot(pc.rot2.xyz, d_world));
}
vec3 prefiltered(vec3 d_world, float roughness) {        // linear_in_mip: lod = roughness * (mip_count - 1)
  return textureLod(specular_cube, toEnvironment(d_world), roughness * (pc.env.y - 1.0)).rgb;
}
vec3 specularTerm(vec3 reflection, float n_dot_v, float roughness, vec3 f0) {
  const vec2 ab = texture(brdf_lut, vec2(n_dot_v, roughness)).rg;   // x = NdotV, y = roughness, no flip
  return pc.env.x * prefiltered(reflection, roughness) * ((f0 * ab.x) + vec3(ab.y));
}
// irradiance(n): the nine coefficients with the constants and the order of ibl_sh.hpp; the diffuse term is
//   pc.env.x * albedo / PI * max(irradiance(n), 0)        (E, not E / pi; the clamp is this shader's choice)
```

What is drawn, from the top (the layout is `ibl_layout.hpp` in C++ and the constants at the top of the shader, which the test checks against each other):

| Part | What it shows | Contract point |
| --- | --- | --- |
| five bands | the environment in view direction at roughness 0, 0.25, 0.5, 0.75 and 1 (the front hemisphere as a plate carree: yaw -90 to +90 degrees across a band, pitch +90 to -90 down it) | `textureLod(cube, R * dir, roughness * (mip_count - 1))`: the sky blurs with roughness, the sun disc is a spot in band 0 and almost gone in band 4 |
| metal spheres | five ray-traced sphere impostors (an orthographic sphere per fragment, the camera looks along +Z, no mesh), F0 gold-like, no diffuse | the specular term with `R = reflect(-V, N)`, `NdotV` into the LUT |
| dielectric spheres | the same five roughness values, albedo red-like, F0 0.04 | the diffuse SH9 term plus the specular term |
| LUT strip | `texture(lut, uv)` as colour (R = A, G = B) | x = `NdotV` (left is grazing), y = roughness, the top row is row 0 = roughness 0: a green corner at the top left |

The environment turns about +Y over the frames (`rotation` is a push constant, row-major as `IblData::rotation`); `--rotate <degrees>` fixes it. The window is created with the same conventions as `examples/text` (frame loop, Swapchain recreation, retirement); the swapchain format decides the output mode (`reinhard` for an sRGB format, `reinhard+gamma` for a UNORM one).

**What the example found out about the contract** (nothing needed changing): the contract as written in the previous section is consistent end to end: the SH order and the layout of `GpuSh9`, the rotation direction (`d_env = R * d_world`), the LUT orientation, `roughness * (mip_count - 1)` and the cube direction space all agreed with the CPU functions on every device tried (the table in "Verification of part 5"). Two things a shader author trips over, both documented here only because they were met while writing the example: `asset::cubeDirection` is not normalized, so a CPU-built environment needs a normalization before a radiance function; and the Vulkan *world* of the cube is left-handed, so a camera looking along +Z has +X on its right (a mirror ball then shows the environment behind the camera at its centre: the CPU expectation of the test is the direction `(0, 0, -1)` rotated by `R`).

## Verification of part 5: the example

`example.ibl_scene` (`tests/test_example_ibl_scene.cpp`, GPU, every usable device, the validation layer required and silent) draws the scene of `examples/ibl` with the example's own headers and SPIR-V into a 640 x 480 `R32G32B32A32_SFLOAT` image (output mode `linear`, so the pixels are radiances), reads it back and compares it with CPU expectations computed in the test from the same `IblData`: a seamless trilinear cube lookup, a bilinear clamped LUT lookup and `evaluateSh9`. It needs the float formats, their linear filtering and `R32G32B32A32_SFLOAT` as a colour attachment; a device without them is SKIP with the reason, never PASS. Checks and the **provisional** tolerance of each (absolute + relative, stated in the test and printed with every measurement):

| Check | What is compared | Tolerance | Measured (NVIDIA RTX 4080 / llvmpipe) |
| --- | --- | --- | --- |
| flat environment, bands | every sampled pixel of the five bands equals the flat colour times the intensity (the cube view, the sampler and the LOD path work) | 1e-4 + 1e-4 rel | 0 / 1.2e-7 abs |
| flat environment, spheres | the centre pixel of every metal and dielectric sphere after a quarter turn about Y equals the contract formula (`E = pi L` from the SH9) | 1e-4 + 1e-3 rel | 2e-7 abs, 6e-7 rel / 2e-7, 6e-7 |
| sky, bands | the sun is a bright spot at roughness 0 and spread out at roughness 1: peak of the band 27.4, 15.1, 2.8, 1.1, 0.8 (falls from band to band, band 0 over 10, band 4 under 3, ratio over 5), area above half the peak 96 px at roughness 0 (under 5 % of the band) and 8966 px at roughness 1 (over 30 %) | thresholds, not tolerances | the same numbers on every device (area differs by up to 5 px) |
| sky, LUT strip | pixels of the strip equal the CPU bilinear lookup of the LUT (axes and orientation); negative control: the flipped and the transposed table differ from the real one by 0.82 and 0.47 at the sampled points | 2e-3 abs | 1.9e-4 / 7.7e-7 |
| sky, metal and dielectric centres, quarter turn about Y | the centre pixel (NdotV about 1) of all ten spheres equals `intensity * prefiltered(R, roughness) * (F0 * A + B)` (+ the diffuse term for the dielectric); negative control: the transposed rotation gives a clearly different picture (largest relative difference over 0.1) | 5e-3 abs + 1e-2 rel | 4.9e-4 abs, 1.7e-3 rel / 1.7e-6, 6e-6 |
| sky, mirror direction on the sun | a general rotation that maps the mirror direction of the sphere centre onto the sun: the first two columns equal the contract and the centre of the first metal sphere is over 10 (the sun) | 5e-3 abs + 1e-2 rel | 1.5e-4 abs, 8.7e-6 rel / 2e-6, 1e-7 |
| sky, diffuse | two renders that differ only in the albedo differ, at five normals of a dielectric sphere, by `(albedo difference) / pi * max(E, 0) * intensity` with `E = evaluateSh9(irradiance_sh, R n)` (the specular term cancels; all nine SH terms take part); for the quarter turn and for the sun rotation | 1e-4 abs + 1e-3 rel | 4.4e-7 abs, 1.5e-6 rel / 6e-7, 1.6e-6 |
| output modes | `reinhard` is `c / (1 + c)` and `reinhard+gamma` its `pow(., 1 / 2.2)` of the linear value | 1e-4 / 1e-3 abs | 5e-8 / 5e-8 |

What it cannot cover: the window path (Swapchain, resize, presentation, per-frame fences, the 8-bit output a viewer sees), which `example.ibl` covers on a machine with a window system (it is SKIP in the gate without one), the picture being *pleasant* (a human check, see `docs/development/release-verification.md`), and any device that is neither lavapipe nor the NVIDIA RTX 4080 of the development machine. The measured deviation is far below the tolerances because both sides evaluate the same few-term formulas in float and double; the tolerances are kept roughly six to ten times (or more) above the measurement because other vendors' hardware filters 32-bit float cubes with its own (at least 8 fractional bit) weights, which is also why they are provisional.

**The window run** (`example.ibl --frames 90 --resize-at 30 --require-validation --require-resize`) was done on this machine under Xvfb (X11), on the NVIDIA RTX 4080 (UNORM swapchain, `reinhard+gamma`, one `out_of_date` present and a queue-idle retirement) and on llvmpipe (sRGB swapchain, `reinhard`, retirement through the queue): both `frames=PASS presented=90`, resize observed, no validation line. That is not the owner's Wayland run on real hardware: `docs/development/release-verification.md` steps 3 and 4 and 3c list what the owner runs.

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
- `integration.asset_graphics.ibl_upload` (GPU, every usable device, the validation layer required and silent): a 4x4 specular cube with three levels, a 2x2 irradiance cube with two levels and an 8x8 LUT, each (layer, mip) with its own float pattern, are uploaded through the explicit steps and through both convenience paths (with and without the irradiance cube); the `eCube` views of every level, the `e2D` view of the LUT and the samplers are created (the specular sampler is checked to be trilinear with the full LOD range, a cube view of the LUT is refused); and **every texel of every (layer, mip) of every image is read back with `texelFetch` through an `e2DArray` view of the same image and compared bit for bit** with the pattern, with a negative control (a layer is not another layer). This test has no shader that samples a cube (`tests/texel_fetch_shader.hpp` reads a `sampler2DArray`), so the `eCube` view is created and checked here but not sampled: sampling the cube, the trilinear lookup and the LUT through the real views and samplers is checked by `example.ibl_scene` (see [Verification of part 5](#verification-of-part-5-the-example)). A device without the format features or the linear filtering is SKIP with the reason, never PASS. The plan_mismatch rules are checked with a device (a cube without the flag, a LUT with it, a wrong mip count or layer count, images that lack the irradiance cube, data that is not the plan's).
- `example.ibl_scene` (GPU, every usable device, the validation layer required and silent) and `example.ibl_shader_drift` (CMake script, no device): the first end-to-end check of the sampling contract through a shader, see [Verification of part 5](#verification-of-part-5-the-example). The drift test compares the SHA-256 of `ibl.vert` and `ibl.frag` with the ones recorded in the generated `examples/ibl/ibl_spirv.hpp` (`examples/ibl/shaders/make_ibl_spirv.sh` regenerates it with glslangValidator and spirv-val from the Nix devShell; no shader compiler runs in the build or the tests).
- `example.ibl` (the window, scripted: 90 frames, a resize at frame 30, the validation layer required): SKIP, never PASS, without a window system or on a device that cannot filter 32-bit floats linearly.

## Not covered

- **Shaders and PBR**: the library has no shader, pipeline, descriptor layout or lighting model (#289, Rendering). The contract above is documentation; the only shaders are the demonstrations of `examples/ibl` ([Using the IBL data in a shader](#using-the-ibl-data-in-a-shader)), which are not installed.
- **GPU generation** of the irradiance, the prefilter or the LUT (compute shaders): later and separate; the CPU functions are the reference.
- **`rgba16f` or any half-float format**: `ImageData` has none, so there is no path; a device that cannot filter 32-bit floats linearly is refused by name.
- **The example** is part 5 of #290 and is described above; what it does not cover is stated in "Verification of part 5".
- **Real hardware**: the GPU test ran on the devices of the development machine (an NVIDIA GeForce RTX 4080 and the llvmpipe software renderer). Linear filtering and trilinear lookups of float cube maps on other vendors' devices (AMD, Intel, mobile) are not verified (the numerical result of a trilinear cube lookup is now measured on those two devices by `example.ibl_scene`); that belongs to the owner's hardware verification and is not tracked in an Issue by this change.
- **Cube array** (`eCubeArray`), a spherical-harmonics upload to a texture, and updating `intensity` or `rotation` on the GPU: those are the application's own buffers.
