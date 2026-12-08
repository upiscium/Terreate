# Basis Universal Adapter: transcoding KTX2 Basis data to a GPU format (#325)

`Terreate::AdapterAssetBasisu` (`terreate::adapter::asset_basisu`) turns the Basis Universal data of a parsed KTX2 file
(`asset::CompressedImageSource`, from [`asset::parseKtx2`](asset.md)) into the GPU block format the **application**
chooses (`asset::CompressedImageData`). Its header is `<terreate/adapter/asset_basisu/transcoder.hpp>`. The backend is
the transcoder of [Basis Universal](https://github.com/BinomialLLC/basis_universal) (Apache-2.0), a private
implementation detail. It is step 2 of the compressed texture work of #325 (step 1 is the KTX2 parser of Asset;
Integration upload is step 3 (`planCompressedImageUpload` in the [Asset-Graphics Integration](asset_graphics.md), part 3); glTF `KHR_texture_basisu` is step 4: the [glTF Adapter](asset_gltf_cgltf.md#composing-with-the-basis-universal-adapter) parses the KTX2 files into `ModelData::compressed_images` and the application transcodes them with this Adapter).

## The two stages and who decides what

1. **Read** (Asset, no dependency): `parseKtx2` says what the file holds, still compressed.
2. **Transcode** (this Adapter): `transcodeKtx2(source, request)` makes the blocks of one GPU format.

The Adapter never chooses the format. A device supports some formats and not others, and only the application can ask
it (`graphics::firstSupportedFormat` / `queryFormatProperties`), so the application passes the target in
`asset::TranscodeRequest::target`. If the target does not fit the source the Adapter says so with
`BasisuTranscodeError::unsupported_target` and does nothing else: **it never falls back to another format**, and the
uncompressed `rgba8` target exists only because the application can pick it (a device with no compressed format at all,
or pixels to inspect). Nothing is transcoded while a file is parsed or loaded: the time and the quality are the
application's.

The types are in Asset (`<terreate/asset/compressed_image.hpp>`, no dependency, no Vulkan) and are separate from
`ImageData` on purpose: `ImageData` is pixels (pitches, mip generation, read-back), and blocks would put a case in every
function that touches it.

| Type | Role |
| --- | --- |
| `asset::CompressedFormat` | the GPU block formats: `rgba8` (uncompressed, 1x1 "block" of 4 bytes), `bc1_rgb`, `bc3_rgba`, `bc4_r`, `bc5_rg`, `bc7_rgba`, `etc2_rgb`, `etc2_rgba`, `astc_4x4_rgba`. `blockWidth`, `blockHeight`, `bytesPerBlock`, `componentCount`, `hasAlpha`, `interpretationAllowed` are `constexpr`; `imageByteSize` is overflow-safe. No Vulkan type: the Asset-Graphics Integration maps them to `vk::Format` (`planCompressedImageUpload`). |
| `asset::CompressedImageData` | the result: format, color interpretation, alpha mode, extent (depth 1), layers, faces, one `CompressedImageLevel` (offset, length) per mip level into one owning byte vector. A level holds layers * faces images in KTX2 order (layer by layer, face by face), each a tight grid of whole blocks, rows top-first. `imageBytes(level, layer, face)` finds one. `validate` checks every level's length equals what the format, the level extent, the layers and the faces imply. |
| `asset::TranscodeRequest`, `asset::TranscodeLimits` | the target, the optional interpretation override, `discard_alpha`, and the limits |

## The targets and what each means

| Target | Source needs | Result |
| --- | --- | --- |
| `rgba8` | any | decoded texels, 4 bytes each, opaque alpha for a source without alpha. Exactly `w * h * 4` bytes per image (no padding) |
| `bc3_rgba`, `bc7_rgba`, `etc2_rgba`, `astc_4x4_rgba` | any | RGBA blocks; alpha is opaque for a source without alpha |
| `bc1_rgb`, `etc2_rgb` | no alpha, or `discard_alpha` | RGB blocks. A source **with** alpha is refused unless the application sets `discard_alpha`: dropping alpha is a change of meaning and is never silent |
| `bc4_r` | any | one channel, the red of the source (the choice of a one-channel target is the application's) |
| `bc5_rg` | alpha | two channels, **red and alpha** of the source (the Basis Universal convention for normal maps encoded as RRRG, where the second component is stored as alpha). A source without alpha is refused |

The color interpretation is carried from the source (the descriptor's transfer function: sRGB gives `srgb`, otherwise
`linear`) unless `request.interpretation` says otherwise. A value the target cannot hold is refused, not changed:
`srgb` needs three or four components, so sRGB data to `bc4_r` or `bc5_rg` is `unsupported_target` until the application
says what the data is (`linear`, or `normal_map` for `bc5_rg`). Basis Universal output values do not depend on the
transfer function; the interpretation is metadata for the sampler. The alpha mode is the source's (`premultiplied` when
the descriptor says so, else `straight`) when both source and target have alpha, otherwise `none`.

Sources: 2D textures, arrays and cube maps of **ETC1S with BasisLZ** and **UASTC LDR 4x4 without supercompression or with
Zstandard**, with the mip levels the file stores. Refused by name (`unsupported_basisu`): 3D textures, a file that holds
a GPU format (`vkFormat` not 0) or another color model, HDR and XUASTC data, zlib supercompression, a file whose
`levelCount` is 0 (the reader is asked to generate the mip levels; generate them after transcoding, or store them).

## Hostile input: what is bounded when

The input is treated as hostile. The source may come straight from `parseKtx2`, but it is a plain struct that anyone can
assemble or edit, and the backend reads `source.data` itself, so the Adapter checks the source against the data and never
trusts a count. The order is fixed (`transcodeKtx2`):

**Before the backend is touched and before anything is allocated** (from the source's own fields):

1. the file size against `TranscodeLimits::max_input_bytes`, and against the 4 GiB the transcoder addresses;
2. the kind: `vkFormat` 0, color model ETC1S or UASTC, depth 1, no `generate_mips`, 4x4x1 blocks, the supercompression
   that goes with the color model (ETC1S needs BasisLZ, UASTC none or Zstandard);
3. the extent against `max_dimension` (and the transcoder's own 16384), `max_pixels`; layers at least 1, faces 1 or 6
   (a cube square), levels at least 1 and within the full chain of the extent (and at most 16); the **image count**
   (levels * layers * faces) against `max_images`;
4. the size of every level of the result (`imageByteSize` per level times layers * faces, overflow-safe) and their
   total against `max_output_bytes` and the address space: a declared extent of 16384 x 16384 is refused here for its
   size, without allocating anything near it;
5. for UASTC, each level's declared byte length (the Zstandard-decompressed length when supercompressed) must equal
   what its extent implies (`blocks * 16 * layers * faces`); the backend allocates the *declared* decompressed length,
   so this equality plus `max_working_bytes` is what bounds the one allocation that a file header could otherwise ask
   for (the backend does not bound it itself). ETC1S levels carry no such length (BasisLZ levels declare 0).

**Then, still before the result is allocated:** the backend's own reading of the header (`init`: the header, level
index and descriptor, with its own overflow-safe range checks) must agree with the source (extent, level, layer and face
counts, the color model, and every level's offset and lengths), and the target is checked against the source's alpha
(`unsupported_target`).

**Then, before the result is allocated:** the supercompression global data is decoded (ETC1S codebooks: bounded by
16-bit entry counts, a few MiB at most; **not** metered against a limit); the file's supercompression scheme must also
agree with the source's. **Only after the result is allocated** (its size already within the limits) is each image
transcoded into its slot. A corrupt payload makes the backend return failure, mapped to `malformed_basisu` with
the level, layer and face; a corrupt payload that still decodes gives garbage blocks of the right size (the data inside a
level is not authenticated; do not rely on a transcode to tell a damaged texture from an intact one). The time is linear
in the output size, which the limits bound; the Adapter cannot cut a call short (no thread, no timer).

The backend is compiled with `NDEBUG`: its `assert`s are developer checks that corrupt data could reach, and a hostile
file must fail with an error, not abort a Debug build. Allocation failure is `out_of_memory`; any other exception from the backend or a container is `malformed_basisu` with its text. The one-time backend initialization (`basist::basisu_transcoder_init`, global tables) runs through
`std::call_once`, so the first transcodes on several threads are safe; after that `transcodeKtx2` uses no shared state
(each call owns its transcoder object) and calls may run concurrently.

The tests (`adapter.asset_basisu`) also run every truncation of every fixture (as a file and as a source whose data was
cut), about 13,000 one-byte mutations of the fixtures through `parseKtx2` and `transcodeKtx2` to every target (an accepted
result must `validate`), boundary values in every numeric field of the source, the output and working-memory limits one byte either side of their
boundary (the others just below it), and 8 threads racing on the first use. The suite was also run once under AddressSanitizer and
UndefinedBehaviorSanitizer (not part of the gate). That is not a fuzzing campaign: **the version of Basis Universal is
part of your attack surface**. Run untrusted textures through the smallest limits that fit your assets, and in a process
of its own with a memory and a time limit.

## Errors

`BasisuTranscodeError` (category `terreate.adapter.asset_basisu`): `malformed_basisu` (empty, truncated or inconsistent
source, a backend failure), `unsupported_basisu` (valid but not a kind this Adapter transcodes), `unsupported_target`,
`limit_exceeded` (the detail names the numbers), `out_of_memory`. The result of a successful transcode has passed
`asset::validate`, whose own category is `CompressedImageError` (`terreate.asset.compressed_image`).

## How the backend is built, and why

Basis Universal installs no CMake package, no distribution packages the transcoder, and upstream's own guidance is to
compile the two source files of the transcoder into the application: `transcoder/basisu_transcoder.cpp` (with the
KTX2 transcoder `basist::ktx2_transcoder`) and the Zstandard decoder `zstd/zstddeclib.c` (a decode-only
amalgamation). The Adapter does exactly that, from a **source tree** you give it, which makes it unlike Draco and
meshoptimizer (compiled libraries found with `find_package`) and like stb_image and cgltf (compiled into the Adapter):

- the two files are compiled into an object library of their own with project warnings and clang-tidy off (the
  sources are not in the repository and the include directory is a system include), `NDEBUG`, position independent
  code, and `-O1` in Debug builds (the transcoder is table driven and many times slower unoptimized, which would make
  the hostile-input tests take minutes);
- the objects are added to the Adapter's static archive, so the **installed package needs nothing from Basis Universal**:
  no library to find again, no link requirement, no header, and no variable in the package files. The component matrix and
  the package smoke test check that, and run an installed consumer with the build's `BASISU_DIR` removed;
- the build needs a **C compiler** as well as C++ (the Zstandard file is C): `enable_language(C)` is called when the
  Adapter is on;
- no public header includes a Basis Universal header; the private include is `src/basisu_backend.hpp`.

Where the sources come from, in order, and the first one that is set decides (no search of system prefixes, since there is
nothing to find): the cache variable `TERREATE_BASISU_DIR`, then the environment variable `BASISU_DIR` (the project devShell
sets it), each naming the **root of a Basis Universal source tree** (the directory that contains
`transcoder/basisu_transcoder.cpp`, `transcoder/basisu_transcoder_internal.h` and `zstd/zstddeclib.c`). A set but wrong
value turns the default OFF; an explicit `ON` then fails with an error naming the variable.

### The pinned version and the minimum

**Basis Universal 2.50 or newer is required**; 2.50 (tag `v2_50`, commit
`9bebe16726b3a61c8c213eeee3b7cffb462ef34e`) is the version the Adapter is tested with and pinned to, and older versions are
not supported. The version CMake reads is `BASISD_VERSION_STRING` ("02.50") in
`transcoder/basisu_transcoder_internal.h`. CMake enforces the minimum at configure
time: the option `TERREATE_BUILD_ADAPTER_ASSET_BASISU` is off by default with an older tree, and an explicit `ON` is a
configure error naming the found version and the minimum; a version that cannot be determined is refused too. The
component matrix tests this with fake older source trees (2.49, 1.60, no version). There is **nothing to enforce in the
installed package** (it contains the compiled transcoder and requires no Basis Universal at consume time), unlike Draco and
meshoptimizer.

- **Nix:** nixpkgs has no Basis Universal source tree that can be used here, so the devShell pins the upstream repository as
  a non-flake input, like cgltf: `flake.nix` input `basisu` (tag `v2_50`), locked by `flake.lock`, exported as
  `BASISU_DIR`. It is a build-time input only, never of the CMake package.
- **Without Nix:** `tools/fetch-deps.sh <dir> basisu` downloads the pinned commit's archive (about 190 MB: the repository
  carries test images and web assets), checks its SHA-256 and unpacks it; nothing is built there. See
  [Building without Nix](../development/non-nix-build.md).

## Public dependencies

`Terreate::Asset` (and Core through it) only; it links exactly Asset and no other Adapter, and no component links it.
`find_package(Terreate REQUIRED COMPONENTS AdapterAssetBasisu)` imports Asset and Core and searches for nothing else. The
option `TERREATE_BUILD_ADAPTER_ASSET_BASISU` is on by default only when Asset is built and a sufficient source tree is
given; asking for it without Asset or without the sources is a configure error that names what is missing.

## Ownership, threading, escape hatch

`transcodeKtx2` borrows its arguments for the call and returns an owning value. It decodes synchronously on the calling
thread and owns no thread, queue or cache; any thread may call it. Its only shared state, the one-time
backend initialization, is guarded by `std::call_once` (above), and each call owns its transcoder. Basis Universal itself is not exposed: no type or handle of it is in any header.
An application that needs more of it (the encoder, HDR, XUASTC, `.basis` files) uses Basis Universal directly.

## Minimal explicit example

```cpp
#include <terreate/adapter/asset_basisu/transcoder.hpp>
#include <terreate/asset/ktx2.hpp>

namespace asset = terreate::asset;
namespace basisu = terreate::adapter::asset_basisu;

auto source = asset::parseKtx2(asset::DecodeInput{file_bytes, asset::makeSourceIdentity("wall.ktx2")});
if (!source) { /* DecodeError */ }

// The application picks the target from what the device supports (for example the first of
// graphics::firstSupportedFormat over the candidates it can use), and the limits that fit its assets.
asset::TranscodeRequest request;
request.target = asset::CompressedFormat::bc7_rgba;
request.limits.max_output_bytes = 64ULL * 1024 * 1024;
auto image = basisu::transcodeKtx2(*source, request);
if (!image) { /* BasisuTranscodeError, e.g. unsupported_target: pick another target, or an explicit rgba8 */ }
auto top = image->imageBytes(0, 0, 0);   // level 0, layer 0, face 0: blocks, ready to upload
```

## What is not covered

- Uploading the result is step 3 of #325 and lives in the [Asset-Graphics Integration](asset_graphics.md) (part 3:
  `planCompressedImageUpload` maps `CompressedFormat` to `vk::Format`, with the sRGB variants, and uploads every level as it
  is; there is no GPU mip generation for blocks). glTF `KHR_texture_basisu` is a later step (#325 step 4, #476).
- The Zstandard/BasisLZ global data of ETC1S is not metered against a limit (it is bounded by constants of the format).
- The CPU tests compare `rgba8` output with the source pixels within a tolerance (the codecs are lossy) and decode BC1 and BC4
  against it. What the **GPU** decodes from the other block formats is checked at pixel level by
  `integration.asset_graphics.compressed_pixels`, see "Pixel-level verification (GPU)" below. ETC2
  RGB/RGBA and ASTC 4x4 are verified at pixel level on one device only (the Intel RPL-S, #505), and not on any other: the NVIDIA GPUs and llvmpipe do not support them (see below).
- The backend's symbols (`basist::`, and the Zstandard decoder's `ZSTD_*`) have external linkage in the Adapter's archive: an application that also links libzstd or another Basis Universal copy can see duplicate symbols.
- Fixtures (twelve, see the header of `tests/basisu_fixtures.hpp`): ETC1S and UASTC, 2D, array, cube map and cube map array (layers and faces together; twelve pairwise distinct pictures so any swap of faces or layers is detected), UASTC with and without Zstandard at several levels. Not covered: an ETC1S cube map array, 3D textures, HDR and XUASTC files (refused by name). BC1 to BC7 output is compared at pixel level on the GPU (below); `integration.asset_graphics.compressed` reads blocks back byte for byte only to prove the upload; ETC2 and ASTC output is not compared at pixel level at all.

## Pixel-level verification (GPU)

`integration.asset_graphics.compressed_pixels` (`tests/test_integration_asset_graphics_compressed_pixels.cpp`, built with the
Adapter) checks that the transcoded blocks **decode to the right pixels**, which the byte-exact readback of
`integration.asset_graphics.compressed` cannot. For every fixture of `tests/basisu_fixtures.hpp` (all twelve: ETC1S and UASTC,
with alpha, mip chains, an array, a cube map, a cube map array, 10x6) and every block format the device can sample, it
transcodes to the block format and to `rgba8` (the reference, the transcoder's own decode of the same source), uploads both with
the explicit steps, and runs a compute shader (`tests/texel_fetch_shader.hpp`, SPIR-V made once by
`tests/tools/make_texel_fetch_shader.sh`) that `texelFetch`es **every texel of every (level, array layer)** of each image through
an `e2DArray` view (one layer per face; the hardware's own block decode, no filtering). The values are read back and compared per
channel: RGB blocks r g b; BC3, BC7 (and ETC2 RGBA, ASTC): r g b a; BC4: r; BC5: r and g against the reference's r and **alpha**
(BC5 holds red and alpha of the source). sRGB data is fetched through the sRGB format for both images, so the comparison is in
linear space (an error in the table below is the difference of the linear floats times 255).

Measured on an NVIDIA GeForce RTX 4080 (proprietary driver) and on Mesa llvmpipe (the two differ by less than 1 everywhere), the
largest error of any texel / the largest per-fixture mean error, with the bounds the test asserts (a bound is broken when
either number is exceeded):

| Target (source codec) | max error, NVIDIA / llvmpipe | largest mean error, NVIDIA / llvmpipe | bound: max / mean |
| --- | --- | --- | --- |
| `bc7_rgba` (UASTC) | 5.98 / 5.95 (3.00 linear) | 0.57 / 0.63 | 8 / 1.0 |
| `bc5_rg` (UASTC) | 6.15 / 7.00 | 1.75 / 1.56 | 10 / 2.5 |
| `bc4_r` (UASTC) | 9.49 / 9.00 | 2.87 / 2.60 | 12 / 3.7 |
| `bc3_rgba` (UASTC) | 128.50 / 128.46 | 14.7 / 14.7 | 140 / 24 |
| `bc1_rgb` (UASTC) | 128.50 / 128.46 | 19.2 / 19.3 | 140 / 24 |
| `bc7_rgba` (ETC1S) | 69.73 / 69.58 | 7.84 / 7.81 | 90 / 10 |
| `bc5_rg` (ETC1S) | 3.34 / 3.00 | 1.14 / 0.59 | 6 / 2 |
| `bc4_r` (ETC1S) | 3.34 / 4.00 | 1.25 / 1.43 | 6 / 2 |
| `bc3_rgba` (ETC1S) | 7.97 / 7.91 | 1.04 / 0.77 | 12 / 2 |
| `bc1_rgb` (ETC1S) | 7.97 / 7.91 | 1.38 / 0.97 | 12 / 2 |

How to read it. UASTC to BC7 is near-lossless. BC1 and BC3 (whose color is BC1) are lossy from UASTC, because four colors per 4x4
block cannot follow the two-dimensional gradients of the fixtures. BC7 **from ETC1S** is far less exact than BC1 from ETC1S: the
upstream transcoder converts ETC1S to BC7 through precomputed mode-5 tables (an approximation, upstream's, not the Adapter's: the
Adapter only selects the target), so its bound is wide and the ETC1S rows prove less than the UASTC rows: a defect in them has to be
large to be seen. The values are not a quality claim about the codecs, only the bounds this path must stay within.

Negative controls (the test fails unless each breaks a bound of its format, on every device and for every format it exercises
with the fixtures they need, BC1 to BC7; each control that did not fire would mean the comparison cannot fail): a wrong channel
mapping (red against the reference's blue; for BC5 the second component against the reference's green instead of its alpha);
level `l` against level `l + 1`; **two layers swapped in the data before the upload** (`uastc_array2_8x8`,
`uastc_cubearray2_8x8`) and **two cube faces swapped** (`uastc_cube_8x8`), compared with the unswapped reference. They run on UASTC
fixtures with their tight bounds only. Measured (NVIDIA; llvmpipe within 1): wrong channel 142 to 234 max, level 126 to 180, layer
254 to 255, face 198 to 255, each above the max bound or with a mean far above the mean bound (for BC1/BC3 the margin on the
maximum alone is thin, for example 151 against 140; the mean, 46 against 24, carries it; BC7: mean 8.7 to 56 against 1.0).

What the controls do **not** prove: that the upload path orders layers and faces correctly relative to the *source*. The block image
and the reference go through the same plan, upload items and shader indexing, so an ordering bug common to both would be
invisible here; that order is covered by the CPU tests (each layer and face of the transcode is closest to its own picture) and
the byte-exact readback. The test proves that the blocks decode to the same pixels as the rgba8 transcode, texel for texel.
### What is verified, and what is not

- **Verified at pixel level, on the NVIDIA GeForce RTX 4080 and Mesa llvmpipe (lavapipe) only:** BC1 RGB, BC3, BC4, BC5 and BC7,
  from UASTC and ETC1S sources, sRGB and linear, every level, layer and face of the fixtures.
- **Verified at pixel level on one device, the Intel RPL-S: ETC2 RGB, ETC2 RGBA and ASTC 4x4 RGBA** (#505; 2026-12-08, commit
  `d003f1c`, Intel open-source Mesa driver 26.2.0 / 26.3.0, Vulkan instance 1.4.350, `textureCompressionETC2` and
  `textureCompressionASTC_LDR` true). The NVIDIA GPUs and llvmpipe do not support these formats (both features false), so the test
  reports them as `SKIP` with the reason there, and they are not counted. On the Intel device `graphics.image_upload_formats`,
  `integration.asset_graphics.compressed` and `integration.asset_graphics.compressed_pixels` all PASS; `compressed_pixels`
  pixel-verified `astc_4x4_rgba`, `etc2_rgb` and `etc2_rgba` (and bc1, bc3, bc4, bc5, bc7).
  Measured maximum and mean errors (8-bit units) against the `rgba8` transcode of the same fixtures, with the bounds of the test
  **unchanged**:

  | transcode | max | mean | bound (max / mean) |
  | --- | --- | --- | --- |
  | ETC1S to ASTC 4x4 | at most 5.59 | at most 1.68 | 90 / 10 |
  | ETC1S to ETC2 | at most 1.00 | at most 0.047 | 90 / 10 |
  | UASTC to ASTC 4x4 | at most 1.46 | at most 0.21 | 140 / 24 |
  | UASTC to ETC2 RGB / RGBA | at most 116 | at most 20.8 | 140 / 24 |

  The bounds are not tightened: only one device that supports these formats was measured, and UASTC to ETC2 (116 of 140, 20.8 of
  24) is close to its bound, so tightening needs measurements on more devices.
  Open observation: the log of `graphics.image_upload_formats` also contains `SKIP reason=no optimal-tiling transfer support` lines
  for the same formats (the result is `PASS tested=11 of 12`, and ETC2 RGB8 / RGBA8 and ASTC 4x4 sRGB and UNORM PASS); these lines
  were not attributed to a specific device and are not explained.
- **Not verified: ETC2 and ASTC on any other device** (AMD, Apple, mobile GPUs, other Mesa versions; the NVIDIA GPUs and llvmpipe do
  not support them). Their bounds were measured on one device only.
- **Not verified: other drivers for any format** (AMD, Apple, mobile GPUs, other Mesa versions) and other fixtures than the twelve tiny
  gradient images (no photographic content, no large images).
- **Not supported (refused by name):** HDR and XUASTC files, so nothing about them is verified.

The test runs on **every** usable device, not only the first (a format one device lacks is exercised on another that has it);
a summary line names each device. To run a test on one device: `VK_LOADER_DRIVERS_SELECT='lvp*' ctest -R
integration.asset_graphics.compressed_pixels` selects llvmpipe, and a vendor's driver name selects that device (do not use
`VK_ICD_FILENAMES`). `integration.asset_graphics.compressed_pixels` is PASS only when every used device passes, SKIP only when
no device could exercise a block format. The Debian container check has llvmpipe (lavapipe) only. The loader may list the same
llvmpipe twice (it did here: three devices, two of them llvmpipe); each listing is run.
