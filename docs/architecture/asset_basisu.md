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
thread and owns no thread, queue or cache. Basis Universal itself is not exposed: no type or handle of it is in any header.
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
- The tests compare `rgba8` output with the source pixels within a tolerance (the codecs are lossy) and decode BC1 and BC4
  against it; BC3, BC7, ETC2 and ASTC output is checked for size, layout and, for BC3 and ETC2 RGBA, equality of their
  color half with the BC1 and ETC2 RGB results, but is not decoded to pixels in the tests: the quality of those formats is
  upstream's.
- The backend's symbols (`basist::`, and the Zstandard decoder's `ZSTD_*`) have external linkage in the Adapter's archive: an application that also links libzstd or another Basis Universal copy can see duplicate symbols.
- Fixtures (twelve, see the header of `tests/basisu_fixtures.hpp`): ETC1S and UASTC, 2D, array, cube map and cube map array (layers and faces together; twelve pairwise distinct pictures so any swap of faces or layers is detected), UASTC with and without Zstandard at several levels. Not covered: an ETC1S cube map array, 3D textures, HDR and XUASTC files (refused by name). BC7, ETC2 and ASTC output is **not** compared at pixel level (no decoder in the tests); the GPU test reads it back byte for byte only to prove the upload, not the decoding quality.
