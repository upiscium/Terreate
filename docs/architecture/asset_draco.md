# Draco Adapter: decoding Draco-compressed meshes to MeshData (#475)

`Terreate::AdapterAssetDraco` (`terreate::adapter::asset_draco`) turns the bytes of one Draco-compressed
triangle mesh into an Asset `MeshData`. Its header is `<terreate/adapter/asset_draco/decoder.hpp>`. It is
what an application wraps as the **Draco decoder of the [cgltf Adapter](asset_gltf_cgltf.md)**, which reads
`KHR_draco_mesh_compression`; the two Adapters do not depend on each other. The backend is
[Draco](https://github.com/google/draco) (libdraco, Apache-2.0), a private implementation detail.

## Responsibility and non-goals

One function does the job: `decodeDracoMesh(request)` takes an `asset::CompressedMeshRequest` (the bytes, the
attributes wanted, the limits) and returns an `asset::CompressedMeshResult` (a `MeshData`, diagnostics,
unsupported entries). `inspectDracoHeader(bytes)` reads the declared counts without decoding.

The request, the result and the geometry limits (`asset::CompressedMeshLimits`) are **Asset types**
(`<terreate/asset/compressed_mesh.hpp>`), not Draco's and not the glTF Adapter's. That is the one choice that
keeps both Adapters independent: the glTF Adapter calls a callable of type
`Result<CompressedMeshResult>(const CompressedMeshRequest &)`, the Draco Adapter's function has exactly that
signature, and neither includes the other's header. The names are codec-neutral (another compressed-mesh codec
could use them).

Non-goals:

- **No file system, no network, no path.** The input is a borrowed span of bytes plus a source identity.
- **No encoder, no point clouds, no scene or material.** Only triangle meshes are decoded. A Draco point cloud is
  refused (`unsupported_draco`).
- **No GPU resource.** The result is CPU data.
- **No glTF knowledge.** The caller says which Draco attribute id becomes which `AttributeKey`; the Adapter does
  not read glTF.
- No hidden loader, cache, thread or global state. The call decodes on the calling thread and returns.

## Public dependencies

`Terreate::Asset` (and Core through it) publicly. Draco is **private**: no public header includes a Draco header
and no usage requirement names a Draco include directory. Unlike stb_image and cgltf, Draco is a *compiled*
library: it is linked into the Adapter's static library, so a consumer's link needs it again. The installed
package therefore finds it for this component only (`find_dependency(draco CONFIG)`, or a quiet
`find_package` for an optional request, exactly like `glfw3` for Platform); the exported target lists it as a
link-only requirement, and a request for any other component never searches for Draco. The component matrix and
the package smoke test check these properties: the target links exactly Asset (publicly) and Draco (link-only),
no Draco header or library is installed, no public header includes `<draco/...>`, a consumer with the Vulkan and
GLFW searches disabled links, and no other component, Integration or Adapter links Draco or the Adapter. Asset
never depends on the Adapter.

## What is decoded

| Draco | Result in `MeshData` |
| --- | --- |
| triangle mesh, sequential or edgebreaker encoding, bitstream 2.0 to 2.2 | a `triangle_list` with `uint16` indices (up to 65536 points) or `uint32` |
| a requested attribute of any numeric type and 1 to 4 components | a float32 stream (`float32x1` to `x4`), converted as Draco defines it (normalized integers are scaled) |
| a quantized attribute | returned **dequantized as float32**, with the `info` diagnostic `draco.attribute.dequantized` |
| an integer attribute | converted to float32, with the `info` diagnostic `draco.attribute.converted` |
| an attribute in the data that was not requested | not returned, with the `info` diagnostic `draco.attribute.not_requested` (the glTF Adapter reports `JOINTS_n`, `WEIGHTS_n` and custom attributes as unsupported itself, so nothing is reported twice) |

The points of the result are Draco's points: Draco may reorder vertices and duplicates those with seams, so
the vertex count of the result can be larger than the number of positions in the source mesh. Not decoded, with
a named error: a Draco **point cloud**, a bitstream older than 2.0 or newer than 2.2, geometry **metadata**
(a header flag; refused instead of parsed), a topology other than a triangle list, and attributes with more than
16 components.

## Ownership, borrowing and lifetime

- `decodeDracoMesh` borrows `request.input.bytes` for the call only. The result owns everything.
- Draco's decoder and mesh live inside the call and are freed before it returns, on every path (including
  failures and exceptions).

## Execution authority and threading

The Adapter owns no thread, queue or cache. `decodeDracoMesh` is a pure function of its argument and uses no
global state, so calls on different inputs may run concurrently. It decodes synchronously on the calling thread.
When an application wraps `decodeDracoMesh` in a `DracoDecoderView` for the glTF decoder, it is called by `decodeGltf` on the
calling thread of `decodeGltf`, one call at a time ([cgltf Adapter](asset_gltf_cgltf.md#execution-authority-and-threading)); the
Adapter itself calls no callable and keeps no state between calls.

## Requested, supported and effective configuration

The request is `asset::CompressedMeshRequest`; the effective state is the result.

| Field | Default | Effect |
| --- | --- | --- |
| `input` | none | the compressed bytes and their identity |
| `topology` | `triangle_list` | the only supported value; another one fails with `unsupported_draco` |
| `attributes` | none | each `CompressedMeshAttribute` is a key, the Draco attribute id (its unique id) and a name for messages. Ids must be unique |
| `limits` | `asset::defaultDecodeLimits()` | `max_input_bytes` against the size of the bytes |
| `geometry_limits.max_vertices` | 4194304 | declared vertices (and, after the decode, points) |
| `geometry_limits.max_indices` | 25165824 | declared triangles times three |
| `geometry_limits.max_attributes` | 16 | attributes in the data, decoded or not |
| `geometry_limits.max_decoded_bytes` | 512 MiB | the estimate of Draco's working memory plus the attribute data and the output |

## Limits and security notes

Draco has a history of vulnerabilities on hostile input, so the Adapter treats every input as hostile and does
not rely on Draco to refuse it. Draco has no public API that reports the counts without decoding, so the
Adapter reads the header and the counts that follow it itself
(`inspectDracoHeader`): 11 bytes of header, then the encoding-specific counts as varints, with every read
bounds-checked and at most 5 bytes per varint. The order is fixed:

**Before any decoding or allocation by Draco**

1. the topology requested (a triangle list);
2. the input size (`asset::checkInputSize`, `DecodeError::input_too_large`);
3. the header: the magic, the geometry type (a point cloud is refused), the bitstream version (2.0 to 2.2),
   the metadata flag (refused) and the encoding method;
4. the declared **triangle count** (times three) against `max_indices`, and the declared **vertex count**
   (sequential: points; edgebreaker: encoded vertices) against `max_vertices` (`limit_exceeded`);
5. an estimate of Draco's connectivity working memory (128 bytes per triangle) plus the index output against
   `max_decoded_bytes` (`limit_exceeded`);
6. the request: duplicate attribute ids.

**Between the connectivity and the attribute data** (a check inside Draco's decode, through a thin subclass of
its mesh decoders that is called after the attribute descriptors are decoded and before any attribute buffer is
allocated)

7. the number of attributes against `max_attributes`, the components of each against 16, and the **estimated
   attribute bytes** (values per attribute times the attribute's stored size, its portable integer form and the
   float32 output; the values are the points for a sequential mesh and at most three per triangle for an
   edgebreaker mesh) added to the estimate of step 5, against `max_decoded_bytes`.

**After decoding**

8. the decoded point and triangle counts against the limits again (an edgebreaker mesh can have more points than
   encoded vertices);
9. each requested id is present and has a component count its key allows;
10. every index of the result is below the point count (`malformed_draco` otherwise).

What this bounds: the allocations of Draco's connectivity and attribute buffers are bounded by the counts and
formats the stream *declares*, checked before they are made; the estimate is deliberately conservative (three
values per triangle) and may refuse a legal mesh near the limit, which a larger `max_decoded_bytes` allows.

What is **not** bounded by the Adapter, because it happens inside Draco: the prediction data that follows the
attribute descriptors is parsed by Draco, and its counts are fields of the stream that the Adapter cannot see before
Draco acts on them. The one found by running mutated fixtures under the sanitizers is the **orientation count** of
the texture-coordinate predictor (`MeshPredictionSchemeTexCoordsPortableDecoder::DecodePredictionData`). In libdraco
1.5.7 and older it is a raw `int32` read from the stream, so a stream of about 190 bytes made Draco allocate a bit
vector of up to 256 MiB and loop over all of it (about 3.6 s of CPU in an optimized build), outside every limit of the
Adapter. Draco **1.5.8** bounds it (the count is checked against the number of predicted values), so the Adapter
**requires Draco 1.5.8 or newer**, and the build refuses an older one: CMake reports a configure error that names the
found version, the minimum and this reason, both when the Adapter is configured in the source tree (the option is
then off by default and an explicit `ON` is the error) and in the installed package (a required
`AdapterAssetDraco` fails, an optional one is reported as not found). The version is read from the Draco package
version (`draco-config-version.cmake`) or, without one, from `draco/core/draco_version.h`; a version that cannot be
determined is refused too. The project provides Draco 1.5.9 (see below). The header offers no compile-time version
macro (only a `static const char[]`, which cannot be evaluated in a constant expression), so the check is a
configure-time check, not a `static_assert`.

With 1.5.9 the 188-byte input that took seconds is rejected in milliseconds, and the same mutation run found nothing
slow: about 2.8 million mutated inputs (random one to four edits of the four real fixtures) and every value at every
byte position of the fixtures plus runs of repeated `0x00`, `0x7f`, `0x80` and `0xFF` bytes (about 166 thousand
inputs), decoded under tight limits with libdraco and the Adapter built with the address and undefined-behavior
sanitizers, took at most 8 ms per input (under the sanitizers), about 57 MiB peak resident memory with the sanitizer
quarantine off, and produced no sanitizer report. That is evidence, not a proof: a mutation fuzz of four small
fixtures does not exercise every path of Draco (large meshes, other encoder settings, other predictors), and the
Adapter still cannot cut a call short (it starts no thread and installs no timer) or bound what Draco allocates
beyond the declared counts it checks. Also not bounded before Draco acts: the metadata of a stream (refused by its
header flag, never parsed). A boolean attribute is refused when it is requested, because Draco's conversion reads its
bytes as `bool`, which is undefined behavior for other byte values (this was found the same way and is fixed here).
Draco's own sanity checks (for example that the vertex count is plausible for the face count) stay in force on top.

The tests decode every truncation and many byte flips of the real fixtures under tight limits, a header that
declares four billion points or faces, and lying counts under tight limits. That is not a fuzzing campaign and does
not replace updating libdraco when it publishes a security fix: **the version of libdraco is part of your attack
surface**. As defense in depth, run the decoder on untrusted input with the smallest limits that fit your assets, and
decode untrusted Draco in a process of its own that has a memory limit and a time limit.

## Errors and diagnostics

Failures are `terreate::Result` errors. The input size is the shared `asset::DecodeError::input_too_large`,
returned unchanged. The Adapter's category `DracoDecodeError` (name `terreate.adapter.asset_draco`) has
`malformed_draco` (empty, truncated, not Draco, or rejected by Draco: the detail has Draco's reason),
`unsupported_draco`, `limit_exceeded` (the detail names the limit and the numbers), `missing_attribute`,
`invalid_attribute` and `out_of_memory`.

Diagnostics (`asset::DecodeDiagnostic`) are stable codes with the source name: `draco.attribute.dequantized`,
`draco.attribute.converted` and `draco.attribute.not_requested`, all `info`. `CompressedMeshResult::unsupported`
is empty today.

## Optional and required dependencies

- Required: Asset (and Core).
- Build input: Draco, found with `find_package(draco CONFIG)`. The option `TERREATE_BUILD_ADAPTER_ASSET_DRACO`
  is **on by default only when Asset is built and a sufficient Draco is found**; asking for it without Asset, or without
  Draco, is a configure error that names what is missing, never a silent correction. Draco is looked up in this
  order, and the first source that is set decides: the cache variable `TERREATE_DRACO_DIR`, the environment
  variable `DRACO_DIR` (both name the directory that contains `draco-config.cmake`; the project devShell sets
  it), then the standard `find_package(draco CONFIG)` search (`CMAKE_PREFIX_PATH`, system prefixes). A set but
  wrong directory turns the default OFF; an explicit `ON` then fails with an error that names the variable.
  A found Draco older than 1.5.8 is refused the same way (the default turns OFF, an explicit `ON` is a configure
  error that names the found version, the minimum and the reason).
  CMake holds no Nix-specific logic. The static library `draco::draco_static` is preferred when the package has
  it, because the Adapter's decode guard derives from Draco's decoder classes; otherwise `draco::draco`.
- Versions: **Draco 1.5.8 or newer is required** (see Limits and security notes; enforced at configure time, in the
  source tree and in the installed package). The devShell has Draco 1.5.9: nixpkgs' 1.5.7 is overridden in `flake.nix`
  with the pinned 1.5.9 release. Debian 13's `libdraco-dev` is 1.5.6 and is too old: `tools/fetch-deps.sh draco`
  builds the pinned 1.5.9 into a prefix you choose. See
  [Building without Nix](../development/non-nix-build.md).
- A consumer writes `find_package(Terreate REQUIRED COMPONENTS AdapterAssetDraco)` and links
  `Terreate::AdapterAssetDraco`; that imports Asset and Core and searches for Draco. With `OPTIONAL_COMPONENTS`
  a missing Draco leaves the other components usable.
- Draco's headers are third-party code: they come through Draco's imported target, which CMake treats as a
  system include, so project warnings and clang-tidy do not apply to them (the Adapter's own files are linted
  and formatted like all other code).

## Native or backend escape hatch

Draco itself is not exposed: no Draco type or handle is in any header. `inspectDracoHeader` returns the
bitstream version, the encoding method and the declared counts (`DracoHeaderInfo`). An application that needs
more of Draco (an encoder, point clouds, metadata) uses libdraco directly and builds a `MeshData` itself.

## Minimal explicit example

```cpp
#include <terreate/adapter/asset_draco/decoder.hpp>

namespace asset = terreate::asset;
namespace draco_adapter = terreate::adapter::asset_draco;

asset::CompressedMeshRequest request;
request.input = asset::DecodeInput{compressed_bytes, asset::makeSourceIdentity("mesh.drc")};
request.attributes = {
    {asset::AttributeKey{asset::AttributeSemantic::position, 0, {}}, 0, "POSITION"},
    {asset::AttributeKey{asset::AttributeSemantic::texcoord, 0, {}}, 1, "TEXCOORD_0"},
    {asset::AttributeKey{asset::AttributeSemantic::normal, 0, {}}, 2, "NORMAL"}};
request.geometry_limits.max_vertices = 100'000;   // the smallest limits that fit your assets
auto decoded = draco_adapter::decodeDracoMesh(request);
if (!decoded) { /* decoded.error(): DracoDecodeError, asset::DecodeError */ }
const asset::MeshData &mesh = decoded->mesh;      // validated geometry, float32 streams
```

## Composing with the cgltf Adapter

The glTF Adapter does not depend on this Adapter: the application passes the callable. The wrapping is a
one-liner because the request and result are Asset types (the same wrapping is built and run by the test that
links both Adapters):

```cpp
#include <terreate/adapter/asset_draco/decoder.hpp>
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

struct DracoDecoder {
  auto operator()(const asset::CompressedMeshRequest &request) const
      -> terreate::Result<asset::CompressedMeshResult> {
    return draco_adapter::decodeDracoMesh(request);   // errors are returned unchanged by decodeGltf
  }
};

DracoDecoder draco_decoder;
auto draco = gltf::DracoDecoderView::bind(draco_decoder);
auto decoded = gltf::decodeGltf(input, resolver, images, options, draco);
```

Set the limits through `GltfDecodeOptions::compressed_mesh_limits`; they travel in the request. Without a bound
decoder a Draco-compressed primitive is skipped and reported as unsupported, and a file that *requires*
`KHR_draco_mesh_compression` is refused.

## Convenience API and its lower-level equivalent

There is none: `decodeDracoMesh` is the lower-level function. A path-based convenience is composed outside
(read the bytes, call it), as for the other decoders.
