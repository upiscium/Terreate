# meshoptimizer Adapter: decoding meshopt-compressed buffers (#476)

`Terreate::AdapterAssetMeshopt` (`terreate::adapter::asset_meshopt`) turns the bytes of one
meshopt-compressed buffer, the data of a glTF `EXT_meshopt_compression` (or `KHR_meshopt_compression`) buffer
view, into the bytes that stand in for that buffer view. Its header is
`<terreate/adapter/asset_meshopt/decoder.hpp>`. It is what an application wraps as the **meshopt decoder of the
[cgltf Adapter](asset_gltf_cgltf.md)**; the two Adapters do not depend on each other. The backend is
[meshoptimizer](https://github.com/zeux/meshoptimizer) (MIT), a private implementation detail.

## Responsibility and non-goals

One function does the job: `decodeMeshoptBuffer(request)` takes an `asset::MeshoptBufferRequest` (the compressed
bytes, the mode, the filter, the element count and stride, the limits) and returns an
`asset::MeshoptBufferResult` (exactly `count * stride` decoded bytes and diagnostics).

The request and the result are **Asset types** (`<terreate/asset/compressed_mesh.hpp>`), not meshoptimizer's and
not the glTF Adapter's, for the same reason as for Draco: the glTF Adapter calls a callable of type
`Result<MeshoptBufferResult>(const MeshoptBufferRequest &)`, this Adapter's function has exactly that signature,
and neither includes the other's header.

Non-goals:

- **No file system, no network, no path.** The input is a borrowed span of bytes plus a source identity.
- **No encoder, no simplifier, no optimizer, no meshlets.** Only the three decoders and the decode filters of
  the glTF extension are used.
- **No glTF knowledge.** The caller says which mode, filter, count and stride the bytes have; the Adapter reads no
  glTF. It does not know which buffer view the bytes belong to or what accessors read them.
- No hidden loader, cache, thread or global state. The call decodes on the calling thread and returns.

## Public dependencies

`Terreate::Asset` (and Core through it) publicly. meshoptimizer is **private**: no public header includes a
meshoptimizer header and no usage requirement names a meshoptimizer include directory. Like Draco it is a
*compiled* library linked into the Adapter's static library, so the installed package finds it again for this
component only (`find_dependency(meshoptimizer CONFIG)`, or a quiet `find_package` for an optional request); the
exported target lists it as a link-only requirement, and a request for any other component never searches for it.
The component matrix and the package smoke test check these properties (the target links exactly Asset publicly and
meshoptimizer link-only, no meshoptimizer header or library is installed, no public header includes
`<meshoptimizer.h>`, no other component, Integration or Adapter, the Draco Adapter included, links it).

## What is decoded

| glTF `mode` | `asset::MeshoptMode` | meshoptimizer | Constraints (checked before anything is allocated) |
| --- | --- | --- | --- |
| `ATTRIBUTES` | `attributes` | `meshopt_decodeVertexBuffer` | `stride` a multiple of 4 and at most 256 |
| `TRIANGLES` | `triangles` | `meshopt_decodeIndexBuffer` | `count` a multiple of 3, `stride` 2 or 4 |
| `INDICES` | `indices` | `meshopt_decodeIndexSequence` | `stride` 2 or 4 |

| glTF `filter` | `asset::MeshoptFilter` | Applied after decoding | Constraint |
| --- | --- | --- | --- |
| `NONE` | `none` | nothing | |
| `OCTAHEDRAL` | `octahedral` | `meshopt_decodeFilterOct` | mode `ATTRIBUTES`, `stride` 4 or 8 |
| `QUATERNION` | `quaternion` | `meshopt_decodeFilterQuat` | mode `ATTRIBUTES`, `stride` 8 |
| `EXPONENTIAL` | `exponential` | `meshopt_decodeFilterExp` | mode `ATTRIBUTES` (the stride is a multiple of 4) |
| `COLOR` | `color` | `meshopt_decodeFilterColor` | mode `ATTRIBUTES`, `stride` 4 or 8 |

`COLOR` is named by `KHR_meshopt_compression`; it is accepted for both spellings. A filter on `TRIANGLES` or
`INDICES` is refused. A count of 0 and a stride of 0 are refused. The result of a `TRIANGLES` decode keeps the
order of the triangles but the codec may rotate the corners of each one; the indices are not checked against any
vertex count here (the glTF Adapter checks every index against the accessor's vertex range).

## Ownership, borrowing and lifetime

`decodeMeshoptBuffer` borrows `request.input.bytes` for the call only. The result owns its bytes.

## Execution authority and threading

The Adapter owns no thread, queue or cache. `decodeMeshoptBuffer` is a pure function of its argument and uses no
global state, so calls on different inputs may run concurrently. It decodes synchronously on the calling thread.
When an application wraps `decodeMeshoptBuffer` in a `MeshoptDecoderView` for the glTF decoder, it is called by `decodeGltf` on
the calling thread of `decodeGltf`, one call at a time ([cgltf Adapter](asset_gltf_cgltf.md#execution-authority-and-threading));
the Adapter itself calls no callable and keeps no state between calls.

## Requested, supported and effective configuration

| Field | Default | Effect |
| --- | --- | --- |
| `input` | none | the compressed bytes and their identity |
| `mode`, `filter` | `attributes`, `none` | see the tables above; an unknown value fails with `unsupported_meshopt` |
| `count`, `stride` | 0 | the element count and the element size in bytes |
| `limits` | `asset::defaultDecodeLimits()` | `max_input_bytes` against the size of the bytes |
| `max_output_bytes` | 512 MiB | the most decoded bytes; `count * stride` is checked against it |

## Limits and security notes

The meshoptimizer decoders are documented as safe for untrusted input: they never read outside the compressed
buffer or write outside the destination, and may produce garbage values (for example out-of-range indices). Their
cost is linear in `count * stride`, and the destination is allocated by the caller. The Adapter therefore bounds
what the *request* declares, in this fixed order:

1. the input size (`asset::checkInputSize`, `DecodeError::input_too_large`);
2. the mode, filter, stride and count combination (`malformed_meshopt`), and unknown mode or filter values
   (`unsupported_meshopt`);
3. the output size: `count * stride` computed without overflow, against `max_output_bytes` and the address space
   (`limit_exceeded`). Nothing is allocated before this check passes, so a declared count of 2^40 elements costs
   nothing;
4. the allocation (zero-initialized), then the decode (a meshoptimizer error code becomes `malformed_meshopt`
   with the code in the detail) and the filter.

The tests decode every truncation of a vertex stream and a triangle stream, every single-byte mutation of real
streams (the result must be a named error or exactly `count * stride` bytes), garbage, lying counts, wrong strides,
every mode, filter and stride combination, and hostile declared sizes. That is not a fuzzing campaign: **the version
of meshoptimizer is part of your attack surface**. As defense in depth, run the decoder on untrusted input with the
smallest limits that fit your assets, and decode untrusted data in a process of its own that has a memory limit and
a time limit. The Adapter cannot cut a call short (it starts no thread and installs no timer); the decode time is
linear in the declared size, which the limits bound.

## Errors and diagnostics

Failures are `terreate::Result` errors. The input size is the shared `asset::DecodeError::input_too_large`,
returned unchanged. The Adapter's category `MeshoptDecodeError` (name `terreate.adapter.asset_meshopt`) has
`malformed_meshopt` (empty, truncated or corrupt input, an invalid combination, a count or stride of 0),
`unsupported_meshopt` (an unknown mode or filter), `limit_exceeded` (the detail names the numbers) and
`out_of_memory`. `MeshoptBufferResult::diagnostics` is empty today.

## Optional and required dependencies

- Required: Asset (and Core).
- Build input: meshoptimizer, found with `find_package(meshoptimizer CONFIG)`. The option
  `TERREATE_BUILD_ADAPTER_ASSET_MESHOPT` is **on by default only when Asset is built and meshoptimizer is found**;
  asking for it without Asset, or without meshoptimizer, is a configure error that names what is missing, never a
  silent correction. meshoptimizer is looked up in this order, and the first source that is set decides: the cache
  variable `TERREATE_MESHOPT_DIR`, the environment variable `MESHOPT_DIR` (both name the directory that contains
  `meshoptimizerConfig.cmake`; the project devShell sets it), then the standard
  `find_package(meshoptimizer CONFIG)` search (`CMAKE_PREFIX_PATH`, system prefixes). A set but wrong directory
  turns the default OFF; an explicit `ON` then fails with an error that names the variable. CMake holds no
  Nix-specific logic.
- Versions: the devShell has the nixpkgs meshoptimizer (1.2 in the pinned flake lock) and `tools/fetch-deps.sh
  meshoptimizer` builds the pinned 1.2 into a prefix you choose. **meshoptimizer 1.2 or newer is required**: 1.2 is the
  version the Adapter is tested with and pins, and older ones are not supported. CMake enforces it at configure time,
  in the source tree (the option is then off by default and an explicit `ON` is a configure error naming the found
  version and the minimum) and in the installed package (a required `AdapterAssetMeshopt` fails, an optional one is
  reported as not found). The version is the package version or, without one, `MESHOPTIMIZER_VERSION` of
  `meshoptimizer.h`; a version that cannot be determined is refused too. Debian 13's 0.22 is below the minimum (it
  also cannot decode vertex format version 1, `meshopt_encodeVertexVersion`: "decodable by 0.23+"); `tools/fetch-deps.sh
  meshoptimizer` builds 1.2. See [Building without Nix](../development/non-nix-build.md).
- A consumer writes `find_package(Terreate REQUIRED COMPONENTS AdapterAssetMeshopt)` and links
  `Terreate::AdapterAssetMeshopt`; that imports Asset and Core and searches for meshoptimizer. With
  `OPTIONAL_COMPONENTS` a missing meshoptimizer leaves the other components usable.
- meshoptimizer's header is third-party code: it comes through its imported target, which CMake treats as a system
  include, so project warnings and clang-tidy do not apply to it.

## Native or backend escape hatch

meshoptimizer itself is not exposed: no meshoptimizer type or handle is in any header. An application that needs more
of it (the encoder, the simplifier, meshlets) uses meshoptimizer directly.

## Minimal explicit example

```cpp
#include <terreate/adapter/asset_meshopt/decoder.hpp>

namespace asset = terreate::asset;
namespace meshopt_adapter = terreate::adapter::asset_meshopt;

asset::MeshoptBufferRequest request;
request.input = asset::DecodeInput{compressed_bytes, asset::makeSourceIdentity("positions.bin")};
request.mode = asset::MeshoptMode::attributes;
request.filter = asset::MeshoptFilter::none;
request.count = 1000;                       // vertices
request.stride = 12;                        // bytes per vertex
request.max_output_bytes = 1 << 20;         // the smallest limit that fits your assets
auto decoded = meshopt_adapter::decodeMeshoptBuffer(request);
if (!decoded) { /* decoded.error(): MeshoptDecodeError, asset::DecodeError */ }
const std::vector<std::byte> &bytes = decoded->bytes;   // exactly 12000 bytes
```

## Composing with the cgltf Adapter

The glTF Adapter does not depend on this Adapter: the application passes the callable. The wrapping is a one-liner
because the request and result are Asset types (the same wrapping is built and run by the test that links both
Adapters):

```cpp
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>
#include <terreate/adapter/asset_meshopt/decoder.hpp>

struct MeshoptDecoder {
  auto operator()(const asset::MeshoptBufferRequest &request) const
      -> terreate::Result<asset::MeshoptBufferResult> {
    return meshopt_adapter::decodeMeshoptBuffer(request);   // errors are returned unchanged by decodeGltf
  }
};

MeshoptDecoder meshopt_decoder;
auto meshopt = gltf::MeshoptDecoderView::bind(meshopt_decoder);
auto decoded = gltf::decodeGltf(input, resolver, images, options, {}, meshopt);   // {} = no Draco decoder
```

With a bound decoder every buffer view that carries the extension is decoded the first time an accessor reads it,
once, and the accessors read the decoded bytes instead of the view's own (fallback) data; the decoded size counts
against `GltfDecodeOptions::max_decoded_bytes`. Without a bound decoder the fallback data is read, the compressed
views and the extension are reported as unsupported, and a file that *requires* the extension is refused.

## Convenience API and its lower-level equivalent

There is none: `decodeMeshoptBuffer` is the lower-level function. A path-based convenience is composed outside (read
the bytes, call it), as for the other decoders.
