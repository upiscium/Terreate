# Asset: MeshData (#345), primitive generators (#346), ImageData and ModelData (#276), decode contracts (#280), mip chain generation (#467), image resize, format conversion and cubemap conversion (#324), image-based lighting (#290), font and glyph data contracts (#342), text shaping contract (#301)

`Terreate::Asset` (`terreate::asset`) holds CPU-side asset data that primitive
generators, model decoders and rendering code share. Its types are `MeshData`, declared in
`<terreate/asset/mesh_data.hpp>`, and `ImageData` ([below](#imagedata-276-part-1)), declared in
`<terreate/asset/image_data.hpp>`, and `ModelData` ([below](#modeldata-276-part-2)), declared in
`<terreate/asset/model_data.hpp>`.

## Responsibility and non-goals

Asset defines what geometry looks like in memory before any GPU exists, and
checks that it is consistent.

- `MeshData` is one glTF "primitive" or one generated shape: a topology, a set
  of attribute streams (position, normal, tangent, texture coordinates, vertex
  colors, named custom streams), an optional index buffer and optional bounds.
- `validate`, `computeBounds`, `layoutOf` and `interleave` are the operations
  on it.
- `convertTopology(mesh, target)` is the explicit, never implicit conversion to a topology a platform
  can draw (see below).
- Non-goals: no GPU handle, no `Buffer`, no Vulkan type, no file or image
  decoding, no materials, nodes or submesh ranges (those belong to the
  `ModelData` of #276), no GPU upload or
  `VertexLayout` conversion (the [Asset-Graphics Integration](asset_graphics.md), #279), no
  repair of malformed data.

## Public dependencies

Asset's only public dependency is `Terreate::Core` (`Result` and `Error`). It
never links Graphics, Platform or an Integration, and it needs neither Vulkan
nor GLFW: a consumer that requests only `Asset` is never asked for them. The
component matrix and the package smoke test check this.

## Ownership, borrowing and lifetime

`MeshData` is an owning, copyable value. It is plain data (public members), so
a decoder or generator fills it directly, and copying CPU data is explicit and
legitimate. Nothing borrows from it except the pointers returned by `find` and
`positions`, which are valid until the mesh is changed or destroyed.
Attribute bytes are stored in host byte order as IEEE 754 binary32 floats; the
typed accessors read through a byte copy and assume no alignment.

## Execution authority and threading

Asset owns no thread, loop or wait. Every function is a pure function of its
arguments, so independent meshes can be used from different threads; one mesh
must not be modified while another thread reads it.

The callables Asset defines are non-owning views of an application object (`ResourceResolverView`, and the diagnostic sink of Core).
A `ResolveSession` calls its resolver synchronously, on the thread that calls `resolve`, one call at a time, and never after
the call returns; the session itself is **not thread-safe** (it counts bytes and records every call), so one session is
used by one thread at a time, and a decoder creates its own. `MemoryResolver`'s `operator()`, `contains` and `size` are `const`
member functions over a `std::map` of `shared_ptr<const ...>` and write nothing, so one `MemoryResolver` may be bound by
several concurrent decodes as long as nobody calls `add` at the same time (the standard-library rule for `const` member
functions; not tested concurrently). A file-system or network resolver written by the application must be reentrant for the
same reason if one object is shared. The `static const` tables and error categories in Asset (`mip_chain.cpp` keeps one
immutable sRGB lookup table) are initialized once, thread-safely, and never written afterwards. Functions that take
`ImageData`, `MeshData`, `ModelData` by `const` reference only read them; a value must not be modified while another thread
reads it.

## Requested, supported and effective configuration

Not applicable: Asset has no device or backend to negotiate with. The only
"effective" description is `layoutOf` / `interleave`, which state exactly how
the bytes are laid out.

## Errors and diagnostics

Fallible functions return `terreate::Result` with an `Error` whose code is a
`MeshDataError` in the category `terreate.asset.mesh_data`. The Error's context
is the operation and its detail names the offending stream or index.

| `MeshDataError` | Meaning |
| --- | --- |
| `missing_position` | no position stream (`computeBounds`: none or empty) |
| `count_mismatch` | a stream's count differs from the position count |
| `format_not_allowed` | the format does not suit the semantic (position x3, normal x3, tangent x4, texcoord x2, color x3 or x4, custom any) |
| `index_out_of_range` | an index is not below the vertex count |
| `invalid_index_count` | the element count (indices, or vertices when not indexed) does not suit the topology |
| `duplicate_attribute` | two streams (or two `interleave` order entries) have the same semantic, set and name |
| `bounds_not_enclosing` | present bounds do not enclose every position (a NaN position is not enclosed) |
| `data_size_mismatch` | a stream's bytes differ from `count * element size`, or float values do not fill whole elements |
| `invalid_attribute_key` | a set index above 0 on position, normal or tangent, a custom attribute without a name, or a name on another semantic |
| `non_finite_position` | `computeBounds` met NaN or infinity |
| `attribute_not_found` | `interleave` was asked for an attribute the mesh lacks |
| `unsupported_conversion` | `convertTopology` was asked for a conversion that does not exist, or for a value that is no `PrimitiveTopology` |

`validate` reports the first violation in the order: stream keys, duplicates,
formats and sizes, position presence, counts, element count for the topology,
indices, bounds. It never repairs anything. Allocation failure throws
`std::bad_alloc`, as for any standard container.

## Topology conversion

`convertTopology(const MeshData&, PrimitiveTopology target) -> Result<MeshData>` changes only the index
buffer and the topology; streams and bounds are copied unchanged. Nothing converts implicitly: a fan is
drawn as a fan, and the application calls this when its platform lacks one (for example Vulkan portability
subsets do not offer triangle fans).

| From | To | Rule |
| --- | --- | --- |
| `triangle_strip` | `triangle_list` | triangle k is `(e[k], e[k+1], e[k+2])` for even k and `(e[k+1], e[k], e[k+2])` for odd k, so the winding alternation is undone and every triangle faces as the strip draws it |
| `triangle_fan` | `triangle_list` | triangle k is `(e[0], e[k+1], e[k+2])`, winding kept |
| `line_strip` | `line_list` | segment k is `(e[k], e[k+1])` |
| a topology | itself | a copy |

Any other pair (a list to a strip, triangles to lines, anything to a fan, points) is
`MeshDataError::unsupported_conversion`. The mesh is validated first and its error is returned unchanged.

**Degenerate primitives are dropped**: a triangle in which two indices are equal (strips use them to join
pieces; they cover no area) and a segment with two equal indices. Only equal index values are detected, not
equal positions. The strip parity counts input positions, so dropping a triangle does not flip the winding of
the next ones. A mesh with only degenerate primitives gives an indexed mesh with zero indices. The result is
always indexed: it keeps the index type of an indexed input, and a non-indexed input gets `uint16` when it has
at most 65535 vertices and `uint32` otherwise. The conversion is deterministic and its result validates.

## Optional and required dependencies

Core only, required. There is no optional dependency.

## Native or backend escape hatch

There is no backend. The stored bytes are the escape hatch: `AttributeStream::data`
and the typed index vectors can be handed to any API unchanged.

## Conventions

These are the conventions of the data in a `MeshData`. Asset states them and
never converts between them silently; the generators (#346) produce them and decoders
convert into them.

- **Position space** (positions, normals, tangents): right-handed, +Y up.
- **Winding**: a front-facing triangle is counter-clockwise when seen from
  outside the surface, so its normal points toward the viewer.
- **Texture coordinates** are a different space from positions: the origin is the
  top-left of the image, `u` grows to the right and `v` grows downward, like image
  rows. The application flips `v` or the clip space where its sampler or API
  expects the opposite.
- **Storage** is deinterleaved: one tightly packed stream per attribute. `interleave`
  packs a chosen set of attributes, in a chosen order, into one vertex buffer with
  no padding.
- **Formats**: float32 with 1 to 4 components for now; indices are `uint16` or
  `uint32`. Further formats (for example normalized 8/16-bit) are added as enum
  values later.
- **Topologies** (`PrimitiveTopology`, new values are appended so the earlier numbers stay stable):

  | Topology | Elements | Valid element count |
  | --- | --- | --- |
  | `triangle_list` | every 3 form a triangle | a multiple of 3 |
  | `triangle_strip` | each element after the first two forms a triangle with the previous two | 0 or at least 3 |
  | `triangle_fan` | each element after the first two forms a triangle with the first and the previous one | 0 or at least 3 |
  | `line_list` | every 2 form a segment | a multiple of 2 |
  | `line_strip` | each element after the first forms a segment with the previous one | 0 or at least 2 |
  | `point_list` | each element is a point | any |

  The element count is the index count, or the vertex count when not indexed. No primitive restart value is
  defined. A glTF line loop has no topology of its own: the decoder stores it as a `line_strip` whose last
  index repeats the first (the *loop closing rule*; a non-indexed loop gets the indices `0..n-1, 0`).

## Relation to ModelData (#276) and GPU conversion (#279)

A `ModelData` (#276, [below](#modeldata-276-part-2)) holds a list of `MeshData` plus materials, nodes and
metadata about unsupported features; a glTF primitive maps to one `MeshData`.
`MeshData` stays usable alone, which is how generators use it.

Converting a mesh for the GPU is the job of the [Asset-Graphics Integration](asset_graphics.md)
(#279), not of this component. `layoutOf(mesh)` and
`interleave(mesh, order)` return everything it needs without a Vulkan type:
topology, index type and counts, and for each attribute its semantic, set,
format, offset and stride. Mapping them to `vk::` structs, creating the buffers and producing the
upload items is done there, through the public APIs of both components; Asset itself has no
Graphics dependency.

## Minimal explicit example

```cpp
#include <terreate/asset/mesh_data.hpp>

#include <cstdint>
#include <vector>

namespace asset = terreate::asset;

asset::MeshData triangle() {
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  asset::MeshData mesh;
  mesh.attributes.push_back(terreate::unwrap(asset::makeAttributeStream(
      {asset::AttributeSemantic::position, 0, {}},
      asset::AttributeFormat::float32x3, positions)));
  mesh.indices = std::vector<std::uint16_t>{0, 1, 2};
  mesh.bounds = terreate::unwrap(asset::computeBounds(mesh));
  terreate::unwrap(asset::validate(mesh));
  return mesh;
}
```

The installed-package consumer in `cmake.package_smoke` does the same against an
installed Asset with Vulkan and GLFW disabled.

## Convenience API and its lower-level equivalent

`makeAttributeStream` and `computeBounds` are conveniences. The same result is
reached by filling `AttributeStream::count` and `data` and `MeshData::bounds`
directly; `validate` then checks it.

## Primitive generators (#346)

`<terreate/asset/primitives.hpp>` produces common shapes as `MeshData` on the CPU:
`triangle`, `quad`, `box`, `plane` (a grid), `uvSphere` and `cylinder` (a cone is a
cylinder whose `radiusTop` is 0). Each takes a plain description struct and returns
`terreate::Result<MeshData>`:

```cpp
#include <terreate/asset/primitives.hpp>

namespace asset = terreate::asset;

auto sphere = asset::uvSphere({.radius = 1.0F, .segments = 24, .rings = 12, .tangents = true});
auto cone = asset::cylinder({.radiusTop = 0.0F, .radiusBottom = 0.5F, .height = 1.0F});
```

Every returned mesh is a `triangle_list` with an index buffer, passes `validate` and has
`bounds` computed. Each description has the flags `normals` (default true), `uvs`
(default true) and `tangents` (default false); the returned streams are position,
normal (float32x3), texcoord set 0 (float32x2) and tangent (float32x4) as requested, so
presence and layout are read from the mesh (`find`, `layoutOf`). Generated meshes are
deterministic: equal descriptions give equal bytes.

| Generator | Description members (defaults) | Vertices | Indices |
| --- | --- | --- | --- |
| `triangle` | `width` 1, `height` 1 | 3 | 3 |
| `quad` | `width` 1, `height` 1 | 4 | 6 |
| `box` | `width`, `height`, `depth` 1 | 24 | 36 |
| `plane` | `width` 1, `depth` 1, `segmentsX` 1, `segmentsZ` 1 | (sx+1)(sz+1) | 6 sx sz |
| `uvSphere` | `radius` 0.5, `segments` 32, `rings` 16 | (s+1)(r+1) | 6 s (r-1) |
| `cylinder` | `radiusTop` 0.5, `radiusBottom` 0.5, `height` 1, `segments` 32, `heightSegments` 1, `capTop`, `capBottom` true | (s+1)(h+1) + (s+2) per cap | 6 s h - 3 s per zero radius, + 3 s per cap |

A cap whose radius is 0 is not generated, and triangles collapsed by a zero radius (the
poles of a sphere, a cone's apex) are not emitted, so no generated triangle is degenerate.
Defaults for the default sphere: 561 vertices and 2880 indices; for the default cylinder:
134 vertices and 384 indices.

### Geometry conventions of the generators

These are the conventions of `MeshData`, checked by the `asset.primitives` test against the
triangle data of every shape (geometric normal from positions, agreement with the normal
stream, unit normals, UV range and orientation, tangent frame, bounds, and, for the box,
sphere, cylinder and cone, that every edge is shared by exactly two consistently oriented
triangles):

- Right-handed, +Y up; triangles wind counter-clockwise seen from outside.
- Every shape is centered on the origin. `triangle` and `quad` lie in the XY plane facing
  +Z, `plane` in the XZ plane at y = 0 facing +Y, `cylinder` and `uvSphere` stand on the Y axis.
- Texture coordinates start at the top-left (v grows downward). `quad`: the +Y edge has
  v = 0. `plane`: u follows +X and v follows +Z. Spheres and cylinders: v = 0 at the +Y end,
  u = 0 and u = 1 meet at the +Z meridian, with the seam vertices duplicated. Box faces map
  the whole 0..1 square each. Caps map a planar disc.
- Flat shapes use one normal per face; sphere and cylinder side use smooth normals (the
  cylinder's follow the slope).
- Tangents point toward increasing u and have w = +1; `cross(normal, tangent.xyz) * w` points
  toward decreasing v (the glTF convention). No generated shape is mirrored.
- The index type is `uint16` when the vertex count is at most 65536 and `uint32` otherwise.

### Generator errors

Failures return `PrimitiveError` in the category `terreate.asset.primitives`; the Error's
context is the generator and its detail names the offending description member. Parameters
are checked in this order: sizes, attribute combination, segment counts, element counts.

| `PrimitiveError` | Meaning |
| --- | --- |
| `invalid_size` | a size or radius is zero, negative, NaN or infinite (a cylinder radius may be 0, not both) |
| `invalid_attribute_combination` | `tangents` requested without both `normals` and `uvs` |
| `too_few_segments` | `plane` segments below 1, sphere `segments` below 3 or `rings` below 2, cylinder `segments` below 3 or `heightSegments` below 1 |
| `too_many_elements` | the vertex count or the index count would exceed 2^32 - 1 (checked without wrapping, before any allocation) |

Allocation failure throws `std::bad_alloc`, as elsewhere in Asset.

## ImageData (#276 part 1)

`<terreate/asset/image_data.hpp>` holds one decoded image on the CPU, the way `MeshData`
holds geometry: an owning, copyable value with public members, a `validate` that returns a
`Result` with a named error category, no repair and no GPU type. It is what image decoders
(#277, #278) produce and what the GPU conversion of #279 part 2 consumes.

- **Format**: `PixelFormat` is Asset's own enum: `r8`, `rg8`, `rgb8`, `rgba8`, `r16`, `rg16`,
  `rgba16` (unsigned normalized) and `r32f`, `rg32f`, `rgba32f` (binary32 floats). Components
  are stored r, g, b, a, in host byte order, tightly packed per pixel. Compressed formats are
  added as enumerators later. `componentCount`, `componentSize`, `byteSize`, `isFloat` and
  `hasAlpha` describe a format.
- **Interpretation** is a separate field, `ColorInterpretation`, so the same bytes can be a
  color or a data texture: `srgb` (a color texture; sRGB-encoded color, linear alpha),
  `linear` (a data texture or linear color, values used as stored) and `normal_map` (a
  tangent-space normal remapped from -1..1 to 0..1, stored linearly). `AlphaMode` is `none`,
  `straight` or `premultiplied`.
- **Shape**: `extent` (width, height, depth), `array_layers` and `mip_levels`. 1D is height 1
  and depth 1, 2D is depth 1, 3D has depth above 1 and exactly one layer. `mip_levels` is
  the number of levels present: 1 is valid, and a partial chain is valid up to
  `maxMipLevels(extent)`. Each level halves every dimension, rounding down, never below 1
  (`mipExtent`).
- **Storage**: one `data` byte vector and a `subresources` table of `{mip, layer, offset,
  row_pitch, slice_pitch}`. `packedLayout(format, extent, mips, layers)` builds the tightly
  packed table and the total size (layer-major, contiguous, `row_pitch` the tight row size,
  `slice_pitch = row_pitch * height`). A decoder may use larger pitches (row padding, for
  example); the table order is free and offsets may leave gaps.
- **Access**: `find(mip, layer)` returns the table entry; `bytes(mip, layer)` returns a
  `std::span` over the subresource, from its first pixel to the end of its last row
  (`(depth-1)*slice_pitch + (height-1)*row_pitch + width*pixel size`; trailing padding is not
  part of the span). It checks that the entry fits `data` and its pitches (the pitch and bounds
  checks of `validate`), so it is safe on an image that was never validated; it does not check
  the rest of the image.
- **Custom and unsupported lists**: `custom` is a list of `{key, string-or-bytes}` entries for
  format-specific information a decoder wants to keep (keys are non-empty and unique).
  `unsupported` is a list of `{kind, name, detail}` for things the decoder could not
  represent. The rule is that a decoder never drops such a thing silently: it lists it, and
  validate only requires a non-empty `kind`.
- **Cube maps** are left out of this part. A cube map is a 2D image with a multiple of 6
  layers; the consumer decides at GPU conversion. A flag can be added later without changing
  the layout.

### ImageData conventions

- **Row order** is top-first: row 0 is the top row of the image, matching the top-left origin
  of texture coordinates in `MeshData` (`v` grows downward like rows). Asset never flips rows;
  a decoder of a bottom-up format reorders rows into this order, and the application flips for
  its own convention.
- **Color interpretation** is only a statement; Asset never converts values between sRGB and
  linear. `srgb` is allowed for the 8-bit formats only (there is no 16-bit sRGB storage
  format to map to), `normal_map` for integer formats with two or more components, and
  float formats are `linear` only.
- **Alpha mode** `straight` and `premultiplied` need an rgba format; `none` is allowed
  everywhere (an alpha channel of an rgba format is then ignored).
- **Byte order** is host order; no alignment of `data` is assumed by Asset.

### ImageData errors

Failures return `ImageDataError` in the category `terreate.asset.image_data`; the Error's
context is the operation and its detail names the offending field or subresource.

| `ImageDataError` | Meaning |
| --- | --- |
| `zero_extent` | a dimension of the extent is 0 |
| `invalid_layer_count` | `array_layers` is 0, or a 3D image has more than one layer |
| `invalid_mip_count` | `mip_levels` is 0 or exceeds `maxMipLevels(extent)` |
| `interpretation_not_allowed` | float formats allow `linear` only; `srgb` needs an 8-bit format; `normal_map` needs an integer format with at least two components |
| `alpha_mode_not_allowed` | `straight` or `premultiplied` on a format without alpha |
| `invalid_subresource` | a table entry names a mip or layer outside the image |
| `duplicate_subresource` | two entries name the same (mip, layer) |
| `missing_subresource` | a (mip, layer) has no entry (`bytes`: the entry is absent) |
| `pitch_too_small` | a row pitch below the tight row size, or (3D only) a slice pitch below `row_pitch * height` |
| `data_out_of_bounds` | a subresource reaches past the end of `data` |
| `size_overflow` | a size or offset computation does not fit `std::size_t` (all arithmetic is checked, also for the extent alone) |
| `invalid_custom_entry` | a custom key is empty or repeated |
| `invalid_unsupported_entry` | an unsupported entry has an empty `kind` |

`validate` reports the first violation in the order: extent, layer count, mip count,
interpretation, alpha mode, tight size of the whole image, custom entries, unsupported
entries, each table entry in order (range, pitches, bounds), duplicates, missing entries. It
never repairs anything. Overlap between subresources is not checked. Allocation failure
throws `std::bad_alloc`.

### Relation to ModelData and GPU conversion

A `ModelData` ([#276 part 2](#modeldata-276-part-2)) holds its images as a list of `ImageData`,
with samplers, textures and materials referring to them by index; the decoders #277 and #278
produce both. Converting an image for the GPU (format mapping, staging, mip upload) is the
job of the [Asset-Graphics Integration](asset_graphics.md), #279 part 2, through the public
APIs of both components. Asset has no Graphics dependency, and `ImageData` stays usable alone.

```cpp
#include <terreate/asset/image_data.hpp>

#include <cstddef>
#include <utility>

namespace asset = terreate::asset;

asset::ImageData whiteTexture() {
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.interpretation = asset::ColorInterpretation::srgb;
  image.extent = {2, 2, 1};
  auto layout = terreate::unwrap(asset::packedLayout(image.format, image.extent, 1, 1));
  image.data.assign(layout.byte_size, std::byte{255});
  image.subresources = std::move(layout.subresources);
  terreate::unwrap(asset::validate(image));
  return image;
}
```

### KTX2 container parsing (#325)

`<terreate/asset/ktx2.hpp>`: `parseKtx2(input, limits) -> Result<CompressedImageSource>` reads the container of a KTX2
file **without decoding any level**. It is the first, dependency-free step of compressed texture support: it says what is in
the file and where, so that a later, explicit step can turn it into a GPU format. It decides nothing about GPU formats.

- **What is kept.** `vk_format` (0 for Basis Universal data) and `type_size`; the extent (a height of 0 is a 1D
  texture, a depth of 0 a texture that is not 3D); `layers` and `faces` (1 or 6); `generate_mips` (the file's
  `levelCount` 0, which stores one level and asks the reader to generate the chain); the supercompression (`none`,
  `basis_lz`, `zstd`, `zlib`); from the basic block of the data format descriptor the color model (`rgbsda`, `etc1s`,
  `uastc`, `other`), the transfer function and primaries, the premultiplied flag and the texel block size; one
  `Ktx2Level` per level (offset, stored length, uncompressed length); the ranges of the descriptor, the key/value data and the
  global data; and one copy of the whole file (`data`), which every range points into. `levelBytes(i)` and `bytes(range)`
  give the views.
- **What is checked** (before anything is allocated from a declared count): the input size and the extent against the
  `DecodeLimits` (`input_too_large`, `dimension_exceeded`, `pixel_count_exceeded`); the identifier and header size; face
  count 1 or 6, a square 2D cube, no array of 3D textures; a level count of at most 32 and at most the extent's full
  chain; every level, the descriptor, the key/value data and the global data lie inside the file and after the level
  index (overflow-safe arithmetic); no level of length 0 (the uncompressed length may be 0 only for BasisLZ, as in real files); stored and uncompressed sizes equal without supercompression;
  the descriptor's total size equals its length and its first block is a basic block of the Khronos vendor that fits;
  BasisLZ has global data. Failures are `DecodeError::malformed_input` with the field in the detail; an unknown
  supercompression scheme is `unsupported_input`.
- **What is not checked** (later steps do it): that a level's length equals the size its `vk_format` and block size
  imply, anything inside a level or the global data, the key/value data's structure, and the data's alignment. A result is
  structurally consistent, not decoded.
- **Why an own parser.** The container is fixed and small (an 80-byte header, a 24-byte entry per level, one basic
  descriptor block), has no dependency, and the hostile-input checks stay in the repository's own tests. The parser
  does not decompress (Zstandard, zlib) or transcode (Basis Universal); those need libraries and belong in an Adapter
  that is not built into Asset.

Checked against real files too (not in the repository): the Khronos glTF sample assets `AnisotropyBarnLamp_normalbump.ktx2` (UASTC, Zstandard) and `Dash_E.ktx2` (ETC1S, BasisLZ) parse. The BasisLZ file is what showed that its uncompressed length is 0.

Tests: `asset.ktx2` builds KTX2 files by hand (Basis ETC1S, a native BC7, Zstandard UASTC, `levelCount` 0, cube arrays, 1D, 3D),
checks every parsed field, refuses every truncation of a file, each malformed field listed above, the limits, and
checks that every single-byte mutation of the header, index and descriptor either fails or gives a consistent result.

### Compressed images: the result of a transcode (#325)

`<terreate/asset/compressed_image.hpp>`: the CPU-side types of GPU block formats. They are **separate from `ImageData`**
(which is pixels: pitches, mip generation, read-back) and carry no Vulkan type and no dependency; the code that makes
them from a parsed KTX2 file is the [Basis Universal Adapter](asset_basisu.md), and the application, not the library,
chooses the format.

- `CompressedFormat`: `rgba8` (uncompressed, an explicit target that the application may choose; never an automatic
  fallback), `bc1_rgb`, `bc3_rgba`, `bc4_r`, `bc5_rg`, `bc7_rgba`, `etc2_rgb`, `etc2_rgba`, `astc_4x4_rgba`.
  `blockWidth`, `blockHeight`, `bytesPerBlock`, `componentCount`, `hasAlpha`, `isBlockCompressed` and
  `interpretationAllowed` are `constexpr`; `imageByteSize(format, width, height)` is the size of one image padded to whole
  blocks and is `nullopt` on overflow (checked before any allocation that depends on it).
- `CompressedImageData`: format, `ColorInterpretation` and `AlphaMode` (the same enums as `ImageData`; sRGB needs a format
  with three or four components, a normal map two or more, so `bc4_r` and `bc5_rg` are never sRGB), extent (depth 1),
  `layers`, `faces` (1 or 6, a cube is square), `levels` (offset and byte length per mip level into the one owning `data`
  vector), `levelExtent`, `blockWidth()` / `blockHeight()` and `imageBytes(level, layer, face)`. A level holds its images
  in the order of KTX2: layer by layer, face by face inside a layer; each image is a tight grid of whole blocks,
  rows of blocks top-first.
- `validate(CompressedImageData)` reports the first violation with a named `CompressedImageError`: `zero_extent`,
  `invalid_depth`, `invalid_layer_count`, `invalid_face_count`, `cube_not_square`, `invalid_level_count`,
  `interpretation_not_allowed`, `alpha_mode_not_allowed`, `level_size_mismatch` (a level's byte length is not
  `layers * faces * imageByteSize` of its level extent), `level_out_of_bounds`, `size_overflow` (nothing wraps),
  `invalid_image_index` (`imageBytes`). Overlap between levels is not checked, as for `ImageData`.
- `TranscodeRequest` (target, optional interpretation override, `discard_alpha`, limits) and `TranscodeLimits` (input,
  output and working-memory byte limits, dimension, pixel count, image count) are the inputs of a transcode. They live
  here so that a later Integration or glTF layer can name them without depending on the Adapter.

Tests: `asset.compressed_image` (the helper tables, the size arithmetic including overflow, image lookup in a cube array,
every validation error).

### Mip chain generation (#467)

`<terreate/asset/mip_chain.hpp>`: `generateMipChain(image, options) -> Result<ImageData>` makes the mip levels of an
image on the CPU and returns a new, tightly packed, validated `ImageData`. It is explicit: nothing in Terreate calls
it for you, and there is no Graphics dependency. Input: a valid image with `mip_levels == 1` (any layers, depth or
pitches). Output: the same format, interpretation, alpha mode, extent, layers, `custom` and `unsupported` lists;
`mip_levels` as requested; the table from `packedLayout`; level 0 holds the input pixels.

**An input that already has more than one level is refused** with `MipChainError::already_has_mips`: the chain is
never completed or overwritten, so the caller decides what a pre-made chain means.

**The filter.** Level k is computed from level k-1 of the result, so each level is quantized to the format before the
next one is derived. Per axis a source extent n becomes `m = max(1, n / 2)` (the `mipExtent` rule). Destination
texel `i` covers the source interval `[i*n/m, (i+1)*n/m)` where source texel `j` covers `[j, j+1)`; the weight of
source texel `j` is the length of the overlap. The weight of a texel is the product of its three axis weights. So:

- an even n: every destination texel is the plain mean of 2 texels (a 2x2 box);
- n = 1: the axis is copied;
- n = 3 -> 1: weights 1, 1, 1; n = 5 -> 2: weights (1, 1, 0.5) and (0.5, 1, 1), divided by their sum 2.5;
- depth above 1 (a 3D image): the same rule on the third axis, a 2x2x2 box; nothing is refused for depth.

Sums are accumulated in IEEE double in a fixed order, so the result is deterministic on one platform (results on
other platforms may differ only where a value lies within floating-point error of a rounding boundary).

**Color handling**, by format and `ColorInterpretation`:

| Data | What is averaged |
| --- | --- |
| integer formats, `linear` or `normal_map` | the raw integer values |
| 8-bit `srgb` (color components: all but component 3 of an rgba format) | decoded with the exact sRGB transfer function (`c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055)^2.4`, `c = raw / 255`), averaged linearly, encoded again (`l <= 0.0031308 ? 12.92 l : 1.055 l^(1/2.4) - 0.055`); alpha is linear and averaged as stored |
| float formats | the float values as they are (always linear); NaN and infinity propagate, no clamping |
| `AlphaMode::straight` | colors weighted by alpha, `sum(w a c) / sum(w a)`; alpha is the plain mean; when `sum(w a)` is 0 the color is the plain mean |
| `AlphaMode::premultiplied`, `none` | every component is the plain mean (for `none` the alpha component of an rgba format is just another component) |
| `normal_map` with at least 3 components | after averaging, `x y z` is taken as a vector (`2 * value / max - 1`), scaled to length 1 and encoded (`renormalize_normals`, default true); a vector shorter than 1e-6 is left as it is; with 2 components (implied z) nothing is renormalized |

Integer results are rounded to nearest, ties up (`floor(x + 0.5)`), and clamped to `0..max`; so 0 and 255 in sRGB give
188 (the linear mean 0.5 encodes to 187.5...), and 0 and 255 as linear data give 128. Float results are converted by
the default conversion.

`MipChainOptions`: `levels` (0, the default, is the full chain down to 1x1x1; otherwise 1 to `maxMipLevels(extent)`,
more is `invalid_level_count`) and `renormalize_normals`.

| `MipChainError` | Meaning |
| --- | --- |
| `already_has_mips` | the input has more than one mip level |
| `invalid_level_count` | `options.levels` exceeds `maxMipLevels(extent)` |

An input that fails `validate` returns its `ImageDataError` unchanged. The result is validated before it is returned.

**Limits.** The size of the result is computed by `packedLayout` before anything is allocated
(`ImageDataError::size_overflow`; allocation failure throws `std::bad_alloc`); the temporary memory beyond the result
is linear in the largest extent, never the image size. The filter is a box: it is simple and deterministic, not the
best quality (no Lanczos or Kaiser, no gamma-aware alpha). The Asset-Graphics Integration offers it through
`MipGeneration::cpu_box` ([asset_graphics.md](asset_graphics.md)).

```cpp
#include <terreate/asset/mip_chain.hpp>

namespace asset = terreate::asset;

// `base` has mip_levels == 1; chain has the full chain of 5x3 -> 2x1 -> 1x1.
auto chain = terreate::unwrap(asset::generateMipChain(base));
auto two = terreate::unwrap(asset::generateMipChain(base, {.levels = 2}));
```

Tests: `asset.mip_chain` checks hand-computed results (2x2, 4x4, odd extents 3x3, 5x3, 7x1, 1xN, sRGB value pairs,
straight alpha, normal renormalization, every format family, layers, padding, fewer levels, 3D, errors, determinism)
and that every output validates.

### CPU image processing (#324)

Besides `generateMipChain`, Asset has an explicit, CPU-only family of image processing functions. Step 1 of #324 is
`resizeImage` ([below](#image-resize-324)), step 2 is `convertImage` ([format conversion](#format-conversion-324)) and step 3 is cubemap face/environment conversion ([cubemap conversion](#cubemap-conversion-324)). They share one model, so that the second and
third function look like the first.

- **Value semantics.** A processing function takes `const ImageData &` and an options struct and returns
  `Result<ImageData>`: a new, tightly packed, validated image. The input is only read. Nothing in Terreate calls one
  implicitly (the upload does not resize), and none depends on Graphics or a GPU.
- **No policy.** Asset does not choose a quality or filter policy. Where a choice affects the result (the resize
  filter), the options struct has no usable default: leaving it unset is a named error. Where a rule is data
  correctness rather than taste (alpha weighting, normal renormalization), the rule is documented and has an explicit
  switch where a caller could reasonably want the other behavior.
- **Working space.** Values are computed in IEEE double. `srgb` color components are decoded to linear light, filtered
  and encoded again (an explicit option filters the stored values instead); alpha is always linear. `AlphaMode::straight`
  images are filtered as premultiplied and un-premultiplied afterwards; `premultiplied` and `none` are filtered as they
  are. `normal_map` images can be renormalized after filtering. These are the rules of the mip chain, restated for
  filters with negative lobes in the resize section.
- **Metadata.** `ColorInterpretation` and `AlphaMode` are carried over unchanged unless a function is a documented
  conversion of them (format conversion states its rules in tables). `custom` and `unsupported` are
  copied.
- **Errors.** `ImageProcessError` (`<terreate/asset/image_process.hpp>`, category `terreate.asset.image_process`) names the
  failures that belong to processing: `invalid_extent`, `invalid_filter`, `filter_not_selected`, `unsupported_format`,
  `unsupported_volume`, `intermediate_too_large`, `size_overflow`, and for format conversion `format_not_selected`,
  `invalid_target`, `fill_not_selected`, `invalid_fill`, `unsupported_conversion`, `output_too_large`, and for cubemap conversion `invalid_cube_layers`, `cube_not_square`,
  `invalid_layout`, `face_mismatch`. Everything else keeps its own category, unchanged: an
  invalid input is its `ImageDataError`, an excessive requested size is `DecodeError::dimension_exceeded` or
  `pixel_count_exceeded` (the limits of `DecodeLimits`, checked with `checkImageSize`) and a result that does not fit
  `std::size_t` is `ImageDataError::size_overflow` (from `packedLayout`). All size checks run before the result or any
  temporary buffer is allocated.
- **Determinism.** The CPU function is the specification: the same input and options give the same bytes on every
  platform (how: see [Determinism](#determinism-of-the-cpu-baseline)).
- **GPU.** A GPU implementation may later be offered by the Asset-Graphics Integration for speed (as `gpu_blit` is for
  mip chains). It would be an opt-in with its own documented tolerance; nothing here requires it, and the CPU function
  stays the reference it is tested against.

### Image resize (#324)

`<terreate/asset/image_resize.hpp>`: `resizeImage(image, options) -> Result<ImageData>` resizes the base level of every
layer of an image to `options.width x options.height` with a filter the caller names.

```cpp
#include <terreate/asset/image_resize.hpp>

namespace asset = terreate::asset;

auto small = terreate::unwrap(asset::resizeImage(
    image, {.width = 256, .height = 128, .filter = asset::ResizeFilter::lanczos3}));
```

**Input and output.** Input: a valid image of any `PixelFormat`, interpretation, alpha mode and pitches (read through the
subresource table), with depth 1. Output: the same format, interpretation, alpha mode, `array_layers`, `custom` and
`unsupported`; extent `width x height x 1`; **one mip level**; the table from `packedLayout`.

- **3D is unsupported**: an input with depth above 1 is `ImageProcessError::unsupported_volume`, and the target depth is
  always 1. (A volume filter needs a third axis and a memory model of its own; it can be added without changing this
  function.)
- **Mip levels are dropped.** An input with `mip_levels > 1` is accepted: only level 0 of each layer is read, the result
  has one level, and the caller regenerates levels with `generateMipChain` if wanted. (Resizing an existing chain level by
  level would silently give a chain that does not match its base.)
- **Layers** are resized independently; every layer equals the result of resizing it as a single image.
- **The same size** is not short-circuited: the filter runs. `nearest`, `box`, `triangle`, `catmull_rom` and `lanczos3`
  are interpolating (their weight is 1 at distance 0 and 0 at every other integer) and reproduce the input exactly.
  `mitchell` is **not** interpolating (weights 1/18, 16/18, 1/18): a same-size Mitchell resize blurs slightly, which is
  what the caller asked for by choosing it. A caller who wants a copy copies the image.

**Options.** `ResizeOptions`:

| Field | Meaning |
| --- | --- |
| `width`, `height` | the target size, at least 1 each; 0 (the unset value) is `invalid_extent` |
| `filter` | `std::optional<ResizeFilter>`, **required**; empty is `filter_not_selected`, a value that is no enumerator is `invalid_filter`. There is no default and no enumerator is "the" default |
| `renormalize_normals` | default true, as for the mip chain (see below) |
| `filter_in_stored_space` | default false: `srgb` colors are filtered in linear light; true filters the stored codes as plain numbers |
| `limits` | `DecodeLimits`; the target is checked with `checkImageSize` (default 16384 per side, 67108864 pixels) |
| `max_intermediate_bytes` | the limit of the temporary memory, default 256 MiB (below) |

**Axis mapping and the kernels.** Each axis is processed on its own (the filter is separable). For an axis with source
size `n` and target size `m`, let `s = n / m`. Destination pixel `i` maps to the source position

    c = (i + 0.5) * s - 0.5            (computed as ((2i + 1) * n - m) / (2m), one rounding)

where source pixel `j` has its centre at position `j`. The filter scale is `f = max(1, s)`: when shrinking, the kernel
is widened by the scale factor (so every source pixel contributes: area-aware), when enlarging it keeps its own size.
The tap of source pixel `j` has the weight `k((j - c) / f)` for the kernel `k` below (with `k(x) = 0` outside its support
radius `r`, so `j` runs over `c - r f < j < c + r f`). **Edge rule: clamp to edge**: a `j` outside `0 .. n-1` reads pixel
0 or n-1, so its weight is added to the edge pixel. The weights of one destination pixel are **normalized to sum 1** (each
divided by their sum, taps in increasing `j`); taps with weight exactly 0 are dropped (so a NaN or infinity in a source
pixel only reaches destination pixels that weigh it). In the unreachable case that the sum is not positive the single tap
`floor(c + 0.5)` is used.

| Filter | Kernel `k(x)`, `a = abs(x)` | Support radius | Interpolating |
| --- | --- | --- | --- |
| `nearest` | not a kernel: the source pixel `floor((2i + 1) * n / (2m))` (integer arithmetic), weight 1 | - | yes |
| `box` | the mean of the source image over the footprint `[i s, (i + 1) s)` of the destination pixel: the weight of pixel `j` is its overlap length with the footprint, `[j, j + 1)`, computed in exact integer arithmetic (the rule of the mip chain) | `s / 2` | yes at the same size |
| `triangle` | `1 - a` for `a < 1`, else 0 | 1 | yes |
| `catmull_rom` | `(3a^3 - 5a^2 + 2) / 2` for `a < 1`; `(-a^3 + 5a^2 - 8a + 4) / 2` for `1 <= a < 2`; else 0 (Keys cubic, `a = -0.5`) | 2 | yes |
| `mitchell` | `(21a^3 - 36a^2 + 16) / 18` for `a < 1`; `(-7a^3 + 36a^2 - 60a + 32) / 18` for `1 <= a < 2`; else 0 (Mitchell-Netravali, `B = C = 1/3`) | 2 | **no** |
| `lanczos3` | `sinc(a) sinc(a / 3)` for `0 < a < 3` with `sinc(t) = sin(pi t) / (pi t)`; `k(0) = 1`; else 0 | 3 | yes |

`box` is area-exact, not a point-sampled window: for an exact 2:1 reduction every destination pixel is the plain mean of
a 2x2 block, and for every reduction by the `mipExtent` rule (including odd sizes) it has the weights of
`generateMipChain`. (When enlarging, an aligned `box` replicates pixels; a footprint that crosses a source boundary blends
the two pixels by overlap.) `catmull_rom`, `mitchell` and `lanczos3` have negative lobes: results may overshoot the data
range.

**Values, in order.** For each layer the horizontal pass runs first (every source row to the target width, all
channels), writing a double intermediate image; the vertical pass then reads it and writes the destination pixel. Per
destination pixel the sums run over the taps in increasing source order.

| Data | What is filtered |
| --- | --- |
| integer formats, `linear` or `normal_map` | the raw integer values |
| 8-bit `srgb` (color components: all but component 3 of an rgba format) | decoded with the exact sRGB transfer function (as in the mip chain), filtered linearly, encoded again; with `filter_in_stored_space` the raw codes |
| alpha component (always linear) | as stored |
| float formats | the float values (always linear) |
| `AlphaMode::straight` | filtered as premultiplied: `color * alpha` and `alpha` are filtered, then `color = filtered(color * alpha) / filtered(alpha)` when `filtered(alpha) > 0`; otherwise (alpha 0, or negative through ringing) the color is the plain filtered color (the rule of the mip chain, which has weights >= 0 only) |
| `AlphaMode::premultiplied`, `none` | every component as it is (for `none` the alpha component of an rgba format is just another component); a premultiplied color is not clamped to alpha afterwards |
| `normal_map` with at least 3 components and `renormalize_normals` | after filtering, `x y z` is taken as a vector (`2 * value / max - 1`), scaled to length 1 and encoded; a vector shorter than 1e-6 is left as it is; with 2 components nothing is renormalized |

**Rounding and range.** Integer results are rounded to nearest, ties up (`floor(x + 0.5)`: the same rule as the mip chain, so
0 and 255 as sRGB codes give 188 and as linear data 128) and then **clamped to `0..max`** (negative lobes and overshoot are
cut; NaN becomes 0). Float results are **not clamped**: negative values and values above 1 stay; NaN and infinity follow
IEEE (a NaN or infinite source value spreads to every destination pixel whose kernel reaches it with non-zero weight;
infinities of opposite sign give NaN); a finite result above the float range becomes infinity (an explicit rule, never an
undefined conversion).

**Intermediate precision and memory.** The intermediate image is IEEE binary64 per channel (channels: the component
count, or `2 * colors + 1 = 7` for straight alpha: `color * alpha`, `alpha` and the plain colors for the zero-alpha rule).
Its size is `width * source height * channels * 8` bytes. Together with a worst-case bound of the tap tables
(`target * (6 * ceil(n / m) + 1)` taps of 16 bytes per axis when shrinking, 7 taps per target pixel when enlarging, counted twice for container growth) it
must not exceed `ResizeOptions::max_intermediate_bytes` (default 256 MiB), else `intermediate_too_large`; the check
precedes every allocation. Choosing a smaller target or splitting an image into strips keeps a very large resize below
the limit; raising the limit is the application's explicit act. A dimension above 2^30 is `size_overflow` (the index
arithmetic is 64-bit and stays far from overflow below that).

**Errors, in the order checked:** the `ImageDataError` of `validate(image)`; `filter_not_selected`; `invalid_filter`;
`invalid_extent`; `unsupported_volume`; `DecodeError::dimension_exceeded` / `pixel_count_exceeded`; `size_overflow`;
`ImageDataError::size_overflow` for a result that does not fit `std::size_t`; `intermediate_too_large`. Allocation failure
throws `std::bad_alloc`.

#### Determinism of the CPU baseline

The claim: the same input and options give the same bytes on every platform and compiler. What makes it hold, and what it
assumes:

1. **Fixed evaluation order**: passes, taps (increasing source index), channels and sums are in the order written in the
   code; nothing is reordered, vectorized across a sum, or run in parallel.
2. **Double accumulation**, with IEEE binary64 basic operations only (`+ - * /`, `sqrt`, `floor`, `frexp`,
   `ldexp`), which are exactly specified.
3. **No libm transcendental functions** in `resizeImage`, `convertImage` and the cubemap functions (one shared private header, `image_math.hpp`): `sin` (Lanczos), `pow` (sRGB transfer function) and `log`/`exp`
   are implemented with fixed series of basic operations in the source, because the results of the library functions may
   differ in the last bit between C libraries. (`generateMipChain` still calls `std::pow`; it is not changed here.) The
   series are accurate to about 1e-15 relative; accuracy matters less than that they are identical everywhere.
4. **No FMA contraction.** GCC's default is `-ffp-contract=fast` outside ISO C modes, so on a target with FMA
   (AArch64, x86-64 with `-mfma` or `-march=native`) `a * b + c` would be fused and the last bits would change. The Asset
   library is therefore compiled with `-ffp-contract=off` on GCC, Clang and AppleClang (`modules/asset/CMakeLists.txt`).
   Measured with the test `asset.image_resize` (golden hashes below): the same source built `-O2 -mfma
   -ffp-contract=off` and `-O0` and `-O3 -mavx2 -mfma -ffp-contract=off` gives identical hashes, while `-O2 -mfma
   -ffp-contract=fast` changes the `triangle` result.
5. **No `-ffast-math`** (none of the project's flags enables it; do not add it to Asset). On x86-64 doubles are SSE2 doubles;
   a 32-bit x87 build with excess precision is outside the claim (use `-msse2 -mfpmath=sse`).
6. **Integer arithmetic for positions** (`nearest`, `box` overlaps, the centre numerator) is exact in 64 bits.

The test `asset.image_resize` pins this with FNV-1a hashes of whole results (all six filters, an sRGB straight-alpha
RGBA8 image and a float image, enlarging and shrinking); the same hashes must hold on the Nix GCC and on the Debian GCC
build of the verification container.

Tests: `asset.image_resize` checks hand-computed values of every filter (4x1 -> 2x1, 2x1 -> 4x1, 2x2 -> 4x4, 3x3 -> 2x2,
1xN), the interpolating and non-interpolating identity, sRGB linear light vs stored space, straight, premultiplied and
no alpha, normal-map renormalization, every `PixelFormat` family, NaN/infinity and overflow rules, layers, dropping mips,
pitch padding, every error, an independent double-precision reference with libm, box against `generateMipChain` level 1
for the same options (they coincide, odd sizes included), run-to-run determinism and the golden hashes; and that every
output validates.

### Format conversion (#324)

`<terreate/asset/image_convert.hpp>`: `convertImage(image, options) -> Result<ImageData>` converts every pixel of every layer and
mip level of an image to a pixel format, color interpretation and alpha mode the caller names. It follows the
[model above](#cpu-image-processing-324): a new, tightly packed, validated image; the input is only read; nothing is chosen for
the caller.

```cpp
#include <terreate/asset/image_convert.hpp>

namespace asset = terreate::asset;

// 8-bit sRGB color to linear float, e.g. to filter or light it.
auto lin = terreate::unwrap(asset::convertImage(
    image, {.format = asset::PixelFormat::rgba32f, .interpretation = asset::ColorInterpretation::linear}));
// Gray to RGB: adding components needs an explicit rule.
auto rgb = terreate::unwrap(asset::convertImage(
    gray, {.format = asset::PixelFormat::rgb8, .added_color = asset::AddedColor::copy_red}));
```

**Input and output.** Input: a valid image of any format, interpretation, alpha mode and pitches (read through the subresource
table), any layers, any mip levels, depth 1 or more (a conversion is pointwise). Output: the same `extent`, `array_layers`,
`mip_levels`, `custom` and `unsupported`; the target `format`, `interpretation` and `alpha`; the table from `packedLayout` (tight
rows and slices, whatever the input pitches). **Every subresource is converted**: unlike `resizeImage` the mip structure is kept,
because a conversion has no reason to discard levels the caller made (regenerating them from a converted base would
compute them from rounded data, which a caller can still ask for with `generateMipChain`).

**Options.** `ConvertOptions`:

| Field | Meaning |
| --- | --- |
| `format` | `std::optional<PixelFormat>`, **required**; empty is `format_not_selected`, a non-enumerator is `invalid_target` |
| `interpretation` | the target; **empty keeps the source's** (metadata preserved, never guessed). A change `srgb` <-> `linear` converts values; to or from `normal_map` is `unsupported_conversion` |
| `alpha` | the target alpha mode; **empty keeps the source's, except that it becomes `none` when the target has no alpha component** (see "Alpha") |
| `added_color` | `std::optional<AddedColor>` (`zero`, `copy_red`); **required when the target has more components than the source**, else `fill_not_selected`; a non-enumerator is `invalid_fill` |
| `max_output_bytes` | the largest result, default 1 GiB; above it `output_too_large`, before any allocation |

**Target validity.** A target (format, interpretation, alpha) that `validate` would refuse is `unsupported_format`; Asset never
produces an invalid `ImageData`. Concretely: `srgb` needs an 8-bit format (16-bit and float have no sRGB storage), `normal_map`
needs an integer format with at least two components, `straight` and `premultiplied` need an rgba format. A kept
interpretation can therefore make a conversion fail: `rgba8` `srgb` to `rgba16` must say `interpretation = linear`.

**The value model.** Each component is a number: an unsigned normalized integer `x` of an N-bit format is `x / (2^N - 1)`
(255 or 65535), a float is itself. The conversion is: load, (decode sRGB), (alpha conversion), (encode sRGB), store.

| Step | Rule |
| --- | --- |
| widening or narrowing of unorm | `round_half_up(x * max_to / max_from)`: 8 -> 16 is `x * 257` exactly (so 8 -> 16 -> 8 is the identity), 16 -> 8 is `x / 257` rounded half up (there is no tie: `x / 257` is never a half integer). Evaluated in binary64 as `x / max_from * max_to`, then `floor(v + 0.5)`; the error (about 1e-13) is far from any tie, so the result is the exact rule |
| unorm -> float | `x / max` computed in binary64, then rounded to binary32 (to nearest, ties to even): exact for 0 and 1 |
| float -> unorm | clamp to [0, 1], NaN -> 0 (-infinity -> 0, +infinity -> max), then `round_half_up(v * max)`: 0.5 -> 128 (8 bit), 32768 (16 bit) |
| float -> float | the value, **never clamped** (HDR keeps its range); a finite result of arithmetic above the float range becomes infinity, as in `resizeImage`; NaN stays NaN. Without arithmetic (same format) rows are copied byte for byte, NaN payloads included |
| removing components | the trailing components are dropped: `rgba -> rgb -> rg -> r` keep the first n components. Alpha is dropped like any other trailing component; the colors are **not** composited (a premultiplied image gives its premultiplied colors, which is the image over black; a straight image gives its colors unchanged). The target alpha mode is `none` |
| adding components | an added **alpha** is the maximum of the target (255, 65535, 1.0). An added **green or blue** is 0 (`AddedColor::zero`) or a copy of the stored red component of the result (`copy_red`; for `rg -> rgb` the blue copies red, not green). Components that exist in the source are converted as above first; the copy is of the converted, stored red, so a gray stays gray in any interpretation |
| channel order | **never changes**: component `i` of the target is component `i` of the source (no swizzle in this API) |
| interpretation `srgb` <-> `linear` | see "sRGB" |
| alpha mode | see "Alpha" |

**sRGB** (8-bit formats only, because `validate` forbids it elsewhere). It is applied **only when the interpretation changes**
(and in linear light for an alpha conversion, below). `srgb -> srgb` copies the codes (also when components are dropped),
`linear -> linear` never touches values. The color components are all components except component 3 of an rgba format; **alpha
is always linear** and is never decoded or encoded. The exact transfer functions are those of the mip chain, evaluated with the
deterministic functions of `resizeImage` (a fixed series for the power function, see [Determinism](#determinism-of-the-cpu-baseline)):

    decode(c) = c <= 0.04045  ? c / 12.92 : ((c + 0.055) / 1.055)^2.4          c = code / 255
    encode(l) = l <= 0.0031308 ? 12.92 l  : 1.055 l^(1/2.4) - 0.055

- **Decoding** uses a 256-entry table: `table[code] = decode(code / 255)` in binary64, computed once with the deterministic
  function (an immutable function-local static). `srgb -> linear` stores that value: to a float format as binary32, to a
  16-bit format as `round_half_up(v * 65535)`, to an 8-bit linear format as `round_half_up(v * 255)`.
- **Encoding** (`linear -> srgb`): the linear value is clamped to [0, 1] (NaN -> 0; so HDR floats saturate at 255), then
  `round_half_up(encode(l) * 255)`.
- **Hand values**: linear 128 -> sRGB 188 (the mip chain value); sRGB 128 -> linear 0.2158605; sRGB 10 -> 0.0030353; linear
  8-bit 1 -> sRGB 13; sRGB 255 -> exactly 1.0.
- **Round trips, measured and tested.** sRGB 8-bit -> linear **float** -> sRGB 8-bit is the identity for all 256 codes, and so
  is sRGB 8-bit -> linear **16-bit** -> sRGB 8-bit. sRGB 8-bit -> linear **8-bit** -> sRGB 8-bit is **not** (the dark linear
  steps are coarser than sRGB codes: codes 0 to 6 all give linear 0, code 7 the first 1): 183 of the 256 codes come back and
  the largest error is 6 codes. linear 8-bit -> sRGB 8-bit -> linear 8-bit is not the identity either: 183 values come back,
  the largest error is 1. The test pins these numbers.

**Alpha.** Only a change between `straight` and `premultiplied` computes; every other change of the label relabels without
changing a value (the caller declares what the data is). The table, for source -> target mode:

| Source -> target | Values |
| --- | --- |
| same mode | unchanged |
| `straight` -> `premultiplied` | `color = color * alpha` (alpha 0 gives color 0) |
| `premultiplied` -> `straight` | `color = color / alpha`, alpha 0 gives color 0 (the color is lost with the alpha; an exact 0 is the rule, also for NaN or infinity colors) |
| `none` -> `straight`/`premultiplied`, `straight`/`premultiplied` -> `none` | relabel only: values are unchanged |
| a format without an alpha component | the target is `none` when `alpha` is empty; an explicit `straight`/`premultiplied` is `unsupported_format` |

The arithmetic follows the rule of the mip chain and `resizeImage`: it is **in linear light**. For an `srgb` source or target
the color is decoded, multiplied or divided, and encoded again, so a premultiplied `srgb` image stores the encoded
premultiplied *linear* color (the form `resizeImage` filters as it is). Example: `(255, 255, 255, 128)` straight sRGB becomes
`(188, 188, 188, 128)` premultiplied sRGB, or `(128, 128, 128, 128)` when the interpretation changes to `linear` in the same
call. Integer results are rounded half up and clamped (a premultiplied color above its alpha, which is invalid data, clamps to
the maximum when un-premultiplied); floats are exact, unclamped. `straight -> premultiplied -> straight` is exact only for
floats up to rounding; for 8 bits it loses precision, and alpha 255 is exact (also for every sRGB code: decode and encode
round trip the 256 codes), alpha 0 loses the color. `normal_map` data is treated as linear numbers. A change of interpretation between `srgb` and `linear` of a `premultiplied` image, without an alpha change, applies the transfer function to the stored premultiplied color as it is (no un-premultiplication): the result is exact only when the stored color is meant as a plain color value; convert through `straight` (two calls) if the premultiplied linear value must be preserved.

**Normal maps.** `normal_map` -> `normal_map` converts width and components like linear data (a normal map is stored linearly:
no transfer function). A conversion between `normal_map` and **any other interpretation** is `unsupported_conversion`
(checked before the target combination). It can be added later with an explicit renormalization rule; until then the caller
changes the `interpretation` field of the image by hand, which makes the claim of the data explicit.

**Errors, in the order checked:** the `ImageDataError` of `validate(image)`; `format_not_selected`; `invalid_target`;
`unsupported_conversion`; `unsupported_format`; `fill_not_selected`; `invalid_fill`; `ImageDataError::size_overflow` for a result
that does not fit `std::size_t` (from `packedLayout`); `output_too_large`. The extent is not limited by `DecodeLimits`: the input
already exists in memory and the extent does not change; what a conversion can multiply is the byte size (`r8` to `rgba32f` is
16 times), and that is `max_output_bytes`. The input's own size is bounded by `validate` (the table must lie inside `data`).

**Determinism.** Same rules as [resize](#determinism-of-the-cpu-baseline): binary64 values, fixed order, the shared
series-based `pow` (no libm), no FMA contraction (`-ffp-contract=off`). The 256-entry decode table and every conversion are
bit-reproducible; the test `asset.image_convert` pins FNV-1a hashes of ten whole results (sRGB and float sources to 8-bit,
16-bit, float, with and without alpha conversion), taken on the Nix GCC and checked on the Debian GCC.

Tests: `asset.image_convert` checks hand-computed values of every width change (all 8/16/float pairs), component removal and
addition (every rule, every format family), the transfer functions against a libm oracle and the hand values, the round trips
above (8 -> 16 -> 8, 8 -> float -> 8, 16 -> float -> 16 for all 65536 values, sRGB round trips), alpha conversions
(8/16-bit, float, sRGB, with a simultaneous interpretation change, alpha 0 and 255), normal maps, layers, mip levels, padded
pitches and slices, metadata, identity copies including NaN payloads, every error, and the golden hashes.

### Cubemap conversion (#324)

`<terreate/asset/image_cube.hpp>`: conversions between the layouts of a cube map, and between a cube map and an
equirectangular (latitude-longitude) panorama. A cube map stays what `ImageData` says it is: **a 2D image with a multiple of 6
layers**, layer `c * 6 + f` being face `f` of cube `c` (a cube array has several cubes; the compressed upload documents
the same order). The functions follow the [model above](#cpu-image-processing-324): new, tightly packed, validated images, the
input only read, no default for anything that is a policy.

```cpp
#include <terreate/asset/image_cube.hpp>

namespace asset = terreate::asset;

// A horizontal cross image (4N x 3N) -> a cube of six N x N layers, byte for byte.
auto cube = terreate::unwrap(asset::facesToCube(cross, asset::CubeLayout::cross_horizontal));
// A panorama -> a cube, then back; the filter is the application's choice.
auto faces = terreate::unwrap(asset::equirectangularToCube(
    panorama, {.face_size = 512, .filter = asset::ResizeFilter::lanczos3}));
auto pano = terreate::unwrap(asset::cubeToEquirectangular(
    faces, {.width = 2048, .height = 1024, .filter = asset::ResizeFilter::catmull_rom}));
```

**Face order and orientation: the Vulkan convention.** Faces are `+X, -X, +Y, -Y, +Z, -Z` = layers 0..5 (`CubeFace`).
Image rows run top to bottom, columns left to right; the pixel `(x, y)` of an `N x N` face has its centre at
`u = (x + 0.5) / N`, `v = (y + 0.5) / N`. The direction `(rx, ry, rz)` selects the face of its largest component and the
position by the cube map face selection of the Vulkan specification (`cubeFaceCoordinate` computes it, `cubeDirection`
inverts it):

| Face | selected when | `sc` | `tc` | `ma` |
| --- | --- | --- | --- | --- |
| `+X` | `rx` largest, `rx >= 0` | `-rz` | `-ry` | `rx` |
| `-X` | `rx` largest, `rx < 0` | `+rz` | `-ry` | `rx` |
| `+Y` | `ry` largest, `ry >= 0` | `+rx` | `+rz` | `ry` |
| `-Y` | `ry` largest, `ry < 0` | `+rx` | `-rz` | `ry` |
| `+Z` | `rz` largest, `rz >= 0` | `+rx` | `-ry` | `rz` |
| `-Z` | `rz` largest, `rz < 0` | `-rx` | `-ry` | `rz` |

    u = (sc / |ma| + 1) / 2        v = (tc / |ma| + 1) / 2

"Largest" is by magnitude; **ties prefer x, then y, then z** (the Vulkan specification leaves ties open; this is the rule
here). The inverse, for `sc = 2u - 1`, `tc = 2v - 1`: `+X (1, -tc, -sc)`, `-X (-1, -tc, sc)`, `+Y (sc, 1, tc)`,
`-Y (sc, -1, -tc)`, `+Z (sc, -tc, 1)`, `-Z (-sc, -tc, -1)`. The side faces `+X -X +Z -Z` have `+Y` at the top of the image;
the view is left-handed (looking at `+Z`, `+X` is on the right), as in Vulkan, OpenGL and KTX2. Hand-computed examples (all in
the test): `(1, 0.5, -0.5)` is `+X` at `u = 0.75, v = 0.25`; `(0.5, -0.25, -2)` is `-Z` at `u = 0.375, v = 0.5625`;
`(1, 1, 1)` is `+X` at `(0, 0)`; the zero vector and non-finite directions have no face (`nullopt`).

#### Layouts (pure rearrangement)

`facesToCube(image, layout)`, `facesToCube(span<ImageData>)` (a list of separate faces), `cubeToFaces(cube, layout)` and
`cubeToFaces(cube) -> vector<ImageData>` move pixels without reading them: **byte-exact**, no filtering, no conversion, every
`PixelFormat`. Each face keeps the orientation of its layer: it is copied as it is, with one exception below. Cells (column,
row, counted from the top left; `N` is the face size):

| `CubeLayout` | Extent | Cells |
| --- | --- | --- |
| `cross_horizontal` | `4N x 3N` | `+Y` (1,0); `-X` (0,1), `+Z` (1,1), `+X` (2,1), `-Z` (3,1); `-Y` (1,2) |
| `cross_vertical` | `3N x 4N` | `+Y` (1,0); `-X` (0,1), `+Z` (1,1), `+X` (2,1); `-Y` (1,2); `-Z` (1,3) **rotated by 180 degrees** |
| `strip_horizontal` | `6N x N` | face `f` at (f, 0) |
| `strip_vertical` | `N x 6N` | face `f` at (0, f) |

With the faces in the orientation of the face table, the horizontal cross is a proper net: the edge between two neighbouring
cells is the edge the two faces share, so no face is flipped. In the vertical cross the `-Z` cell attaches to the bottom
of `-Y` and is stored upside down (rotated by 180 degrees: face pixel `(x, y)` is cell pixel `(N-1-x, N-1-y)`), as every
tool writes it. The cells that a cross does not use are **written as zero bytes** and ignored when reading.

- A layout image with `n` layers is `n` cubes (`6n` layers); `cubeToFaces` gives one layout image per cube. The list form takes a
  positive multiple of 6 images (`faces[6c + f]` is face `f` of cube `c`) and the list result has `6n` single-layer images.
- **Mip levels are dropped**: only level 0 is read, the result has one level (as in `resizeImage`); the result has the format,
  interpretation, alpha mode, `custom` and `unsupported` of the input (of `faces[0]` for a list).
- Round trips are byte exact for every layout (tested for several formats, a cube array, and padded pitches on input):
  `cubeToFaces` then `facesToCube` gives back the pixels of level 0.
- Errors: `invalid_layout` (the extent is not that of the layout: `9 x 6` is no cross; or a layout that is no enumerator),
  `invalid_cube_layers` (not a positive multiple of 6 layers or faces), `cube_not_square`, `face_mismatch` (list faces that differ in
  format, interpretation, alpha mode or extent, or have several layers), `unsupported_volume` (depth above 1), the
  `ImageDataError` of `validate`, `ImageDataError::size_overflow` (a result that does not fit `std::size_t` is reported before any
  allocation; the result has at most twice the pixels of the input, which already exists in memory, so these functions have no
  size limit option).

#### Equirectangular panoramas (resampling)

`equirectangularToCube(image, EquirectToCubeOptions)` and `cubeToEquirectangular(cube, CubeToEquirectOptions)` resample.
**Exactly one sample per output pixel, at the pixel centre** (no supersampling option): the result of every output pixel is the
source image evaluated at one continuous position with the filter. There is no area average over the output pixel; when the
source is much larger than the result the result aliases (resize the source first with `resizeImage` and a `box` or other
area-aware filter if that matters).

**Direction convention.** The panorama has column `x` of `W` and row `y` of `H` (top row 0); the pixel centre is
`u = (x + 0.5) / W`, `v = (y + 0.5) / H`. Longitude `lambda = (2u - 1) pi`, latitude `phi = (0.5 - v) pi`; the direction is

    d = (sin lambda cos phi, sin phi, cos lambda cos phi)

So the **centre of the panorama (`u = 0.5`) looks at `+Z`, `+X` is at `u = 0.75` (to the right), `-X` at `u = 0.25`, `-Z` at the
left and right edges, `+Y` (up) at the top row and `-Y` at the bottom row** (the same left-handed view as the face table; a
horizontal sweep from left to right is `-Z, -X, +Z, +X, -Z`). The inverse is `lambda = atan2(rx, rz)`, `phi = atan2(ry, sqrt(rx^2 + rz^2))`,
with `atan2(0, 0) = 0` (the poles). A panorama need not be 2:1. Hand-computed examples (in the test): the equator row of an `8 x 3` panorama of a
cube with constant faces is `-Z, -X, -X, +Z, +Z, +X, +X, -Z`; the top row is `+Y` and the bottom row `-Y`; for a `7 x 3`
panorama the six one-pixel faces take the pixels `(5,1) (1,1) (3,0) (3,2) (3,1) (0,1)` (`+X -X +Y -Y +Z -Z`).

**Output pixel to source position.**

- `equirectangularToCube`: face pixel `(x, y)` has `sc = (2x + 1 - N) / N`, `tc = (2y + 1 - N) / N`; its direction is the inverse
  table above; the panorama is evaluated at the continuous pixel position `p = (lambda / 2pi + 0.5) W - 0.5`,
  `q = (0.5 - phi / pi) H - 0.5` (the centre of panorama pixel `i` is at `p = i`).
- `cubeToEquirectangular`: the direction of the pixel centre is converted with the face table to a face and
  `(s, t) = (sc / |ma|, tc / |ma|)` in [-1, 1]; the face (side `N`) is evaluated at `p = (s + 1) N / 2 - 0.5`,
  `q = (t + 1) N / 2 - 0.5` (the centre of face pixel `i` is at `p = i`).

**Evaluating a filter at a point.** The filters are those of `resizeImage` (the same kernels, the `nearest`, `box`, `triangle`,
`catmull_rom`, `mitchell` and `lanczos3` formulas), but **point-evaluated, without area scaling**: at the position `p` the taps are
the integers `j` with `|j - p| < radius` and the weight `k(j - p)`, the kernel is never widened by a scale factor, weights of exactly 0 are
dropped and the rest are normalized to sum 1 per axis (taps in increasing `j`); the 2D result is the sum over the `y` taps of
`wy` times the sum over the `x` taps of `wx` times the texel (inner sum first, in this order, in binary64). So `triangle` is bilinear
interpolation and `catmull_rom` is bicubic. `nearest` and `box` coincide when sampling at a point (a box has no area to
average): the texel containing `p`, which is `floor(p + 0.5)`, ties (an exact half position) going to the higher index. On a cube face a position exactly on an edge (`p + 0.5 = N`) is such a tie: the tap is the first texel of the neighbouring face, not the edge texel. The filter
is **required**: empty is `filter_not_selected`, a non-enumerator `invalid_filter`. Colors are handled as in `resizeImage`: `srgb` in
linear light unless `filter_in_stored_space`, straight alpha filtered premultiplied (alpha <= 0 uses the plain filtered color),
normal maps renormalized unless `renormalize_normals` is false (the vectors are resampled, **not rotated** into the
new frame), integer results rounded half up and clamped, **float results never clamped** (HDR environments keep their range, kernels with
negative lobes may overshoot); NaN and infinity follow IEEE and reach every output pixel whose taps weigh them with non-zero
weight.

**Edges of the panorama.** Longitude **wraps around** (`x` taps are taken modulo `W`); latitude is **clamped** (a `y` tap outside
`0 .. H-1` reads the first or last row; a simple rule that the poles of a panorama, whose rows are
single points stretched over `W` pixels, do not need to be better than).

**Edges of a cube face: the neighbouring face is read.** A tap `(ix, iy)` of a face that lies outside `0 .. N-1` in one coordinate
does not clamp to the face: it reads the neighbouring face at the same position along the shared edge, `k` texels beyond it,
so a seam is not a boundary. `k` is the depth beyond the edge (0 for the first texel beyond it), `a` the index along the edge
(the row `iy` for the left and right sides, the column `ix` for top and bottom). The texel of the neighbour is `(x', y')`:

| Face | Side | Neighbour | `x'` | `y'` |
| --- | --- | --- | --- | --- |
| `+X` | left | `+Z` | `N-1-k` | `a` |
| `+X` | right | `-Z` | `k` | `a` |
| `+X` | top | `+Y` | `N-1-k` | `N-1-a` |
| `+X` | bottom | `-Y` | `N-1-k` | `a` |
| `-X` | left | `-Z` | `N-1-k` | `a` |
| `-X` | right | `+Z` | `k` | `a` |
| `-X` | top | `+Y` | `k` | `a` |
| `-X` | bottom | `-Y` | `k` | `N-1-a` |
| `+Y` | left | `-X` | `a` | `k` |
| `+Y` | right | `+X` | `N-1-a` | `k` |
| `+Y` | top | `-Z` | `N-1-a` | `k` |
| `+Y` | bottom | `+Z` | `a` | `k` |
| `-Y` | left | `-X` | `N-1-a` | `N-1-k` |
| `-Y` | right | `+X` | `a` | `N-1-k` |
| `-Y` | top | `+Z` | `a` | `N-1-k` |
| `-Y` | bottom | `-Z` | `N-1-a` | `N-1-k` |
| `+Z` | left | `-X` | `N-1-k` | `a` |
| `+Z` | right | `+X` | `k` | `a` |
| `+Z` | top | `+Y` | `a` | `N-1-k` |
| `+Z` | bottom | `-Y` | `a` | `k` |
| `-Z` | left | `+X` | `N-1-k` | `a` |
| `-Z` | right | `-X` | `k` | `a` |
| `-Z` | top | `+Y` | `N-1-a` | `k` |
| `-Z` | bottom | `-Y` | `N-1-a` | `N-1-k` |

Each row follows from the face table: the two faces of an edge share two components of the direction, the third runs along
the edge, and each face's own coordinate along the edge is a signed copy of it (for example `+Z` right and `+X` left: both
have `ry = -tc`, so the row is kept, and the depth `k` beyond `+Z`'s right edge is the column `k` of `+X`). The table is the
unfolding of the cube into the plane of the sampled face: a neighbour's texels continue the face's own grid, at the same spacing.
Two rules complete it:

- **A tap beyond two sides** (a corner: `ix` and `iy` both outside) has no texel in the unfolding (three faces meet at a cube vertex, the
  fourth quadrant is missing). It reads the **mean of two texels**: the texel across the `x` side with the along index clamped to `0 .. N-1`, and
  the texel across the `y` side with its along index clamped, each with weight 1/2.
- **A face smaller than the reach** (`k >= N`) reads the far edge of the neighbour (`k` is limited to `N-1`).

**Continuity at the seams, measured.** The kernels are continuous (except `nearest` and `box`, which are step functions and have
no seam behavior to speak of), the table makes the taps on both sides of an edge the same texels with the same weights, so the sampled function is
continuous across an edge, also when the data are not (a bilinear sample exactly on an edge is half of each face's edge
texel). Test `asset.image_cube`: a cube whose faces have different offsets (0, 0.2 .. 1.0, so the data jump by 0.2 to 1.0 across edges) and
gradients is converted to a `1536 x 768` panorama with `triangle`, `catmull_rom`, `mitchell` and `lanczos3`; the largest difference between
adjacent output pixels on the two faces of each of the 12 edges (all 12 are crossed), away from cube vertices, is at most 0.25 of the jump of the data
at that edge (bounded by the test; measured 0.157 to 0.195); a clamp-to-edge sampler gives 1 or more. Within four texels of a cube vertex the unfolding is missing a quadrant, so the
continuity is approximate: the largest step is at most 0.3 of the data range there (bounded by the test; measured 0.157 to 0.205) and still no
jump of the data size. A smooth function of the direction sampled into a `32 x 32` cube comes back in the `256 x 128` panorama with a
largest error of 0.0048 (`triangle`), 0.0034 (`catmull_rom`), 0.0040 (`mitchell`), 0.0034 (`lanczos3`), also at edges and corners (the error
of the unfolding itself: a neighbour's texel is at net distance `k` where the sphere would put it at a slightly different angle; second
order in `k / N`). Changing one entry of the table by hand (a manual mutation, not a test) raised that error above 0.08.

**Round trips, measured.** A smooth panorama (`128 x 64`) to a `64 x 64` cube and back with the same filter: largest error 0.0015
(`triangle`), 0.0010 (`catmull_rom`), 0.0012 (`lanczos3`) for data in [-1, 1]; bounded in the test with a margin. A round trip
through the cube is not the identity for real, detailed images (one sample per pixel centre, a cube of another resolution); it
is the identity of the *function* up to the interpolation error of the filters used twice. `nearest` only produces values that exist in the source.

**Cube arrays and panorama layers.** A cube (array) with `6n` layers gives `n` panoramas, cube `c` from layers `6c .. 6c+5`;
a panorama image with `n` layers gives `6n` layers, layer `c` becoming cube `c`. Each cube is converted on its own and equals
the conversion of that cube as a single image. A layer count that is not a positive multiple of 6 is `invalid_cube_layers`; a
cube that is not square is `cube_not_square`; depth above 1 is `unsupported_volume`. Mip levels of the input are dropped
(level 0 is read, the result has one level; regenerate with `generateMipChain`).

**Limits and errors.** `face_size`, `width` and `height` are at least 1 (`invalid_extent`) and are checked with `checkImageSize`
and `options.limits` before anything is allocated (`DecodeError::dimension_exceeded` / `pixel_count_exceeded`; a dimension of the source above
2^30 is `size_overflow`); the whole result (all faces of all cubes) must not exceed `max_output_bytes` (default 1 GiB:
`output_too_large`); `ImageDataError::size_overflow` for a result that does not fit `std::size_t`. There is no intermediate buffer
(every output pixel is computed on its own), so there is no other temporary memory limit. Errors are checked in this order: `validate`;
`filter_not_selected`; `invalid_filter`; `invalid_extent`; the `DecodeLimits`; the cube shape
(`unsupported_volume`, `invalid_cube_layers`, `cube_not_square`); a dimension above 2^30 (`ImageProcessError::size_overflow`);
`ImageDataError::size_overflow`; `output_too_large`.

**Not part of this function: environment filtering.** Radiance, irradiance and prefiltered-specular filtering of an environment
(IBL: convolutions over the hemisphere, importance sampling, roughness mip chains) are *not* part of the cubemap conversion; they are the subject of #290 and live in [Image-based lighting (#290)](#image-based-lighting-290) (`ibl_sh.hpp`: the diffuse irradiance, and `ibl_specular.hpp`: the specular prefilter). These
functions only change the representation of an environment: layout, projection and resolution.

**Determinism.** Same rules as [resize](#determinism-of-the-cpu-baseline): binary64, fixed order, **no libm transcendental
function**. The directions need `sin`, `cos` and `atan2`, which are not exactly specified across C libraries: the source has
`sin(pi x)` and `cos(pi x)` (the series of resize with exact argument reduction, exactly 0 where the true value is 0) and
`atan2` (two argument halvings and a series, using only `+ - * /` and `sqrt`, which is correctly rounded), accurate to about 1e-15.
The golden hashes of the test (all six filters, an 8-bit sRGB straight-alpha panorama and a float one, both directions) come from the Nix GCC build and must hold on the
Debian GCC build of the verification container.

Tests: `asset.image_cube` checks the face table against hand-computed `(face, u, v)` and its inverse, every layout (cells, the
rotation of the vertical cross, unused cells, round trips for four formats and a cube array, padded input, mips dropped, lists),
every layout and shape error, the panorama mapping against hand-computed pixels and an `atan2` oracle, bilinear sampling with wrap-around and pole
clamping by hand, the hand-computed use of the neighbour table, the seam and smooth-function measurements above, round trips, cube arrays and
panorama layers, sRGB / alpha / HDR / NaN handling, every option error and limit, the golden hashes, and that the input is not changed.

`asset.text_layout` (CPU only, hand-built results at 10 px per em with exact advances): `simpleBreakOpportunities` on words, runs of spaces, tabs, hyphens, every terminator (LF, CR, CR LF, VT, FF, NEL, LS, PS), ZWSP, CJK (kana, ideographs, Extension B, Hangul and Latin neighbours), multibyte offsets and ill-formed UTF-8 with replacement; `layoutLines` with no wrap, the exact-fit boundary (equal fits, one float step less wraps), hanging spaces and terminators, emergency breaks and both overflow policies, a ligature cluster that is never split (a break inside it is ignored), empty lines, runs with different units per em, an rtl run as one unit, alignment offsets, baselines of several lines with fonts mixed and with a fixed height, limits, and every error; a fixed-seed property test of 400 random multi-run texts compared line by line with a slow reference of the same rules (consecutive glyph ranges, no split cluster, every line fits unless it is one cluster); a golden FNV-1a hash of 60 layouts at a non-exact size, captured under Nix GCC and identical under Debian GCC. `integration.asset_graphics.placed_layout`: `placeLayout` with hand-computed positions for centre, right and left lines, both roundings, a break inside a second-font run, equality with `placeShaped` for one line, appending, the strong guarantee on every failure, and a golden hash of layouts and placements.

## Image-based lighting (#290)

#290 asks for utilities that turn an environment into the inputs of image-based lighting (IBL): a diffuse irradiance, a prefiltered specular environment, a BRDF lookup, and the description of an environment. Asset implements the **CPU reference** of these, as stateless functions of the same kind as the [cubemap conversion](#cubemap-conversion-324): explicit options, no default for any policy, deterministic, the input only read, every failure named before the heavy work. The plan was delivered in five steps, all implemented; each has a section below or in the linked page:

| Step | Content | State |
| --- | --- | --- |
| 1 | Diffuse irradiance as 9 spherical harmonics coefficients (`ibl_sh.hpp`, below) | implemented |
| 2 | The split-sum BRDF lookup table (`ibl_brdf.hpp`, [below](#split-sum-brdf-integration-lut)) | implemented |
| 3 | The prefiltered specular environment: a roughness mip chain of a cube (`ibl_specular.hpp`, [below](#specular-prefilter)) | implemented |
| 4 | `IblData`: the environment, its irradiance and its LUT as one value (`ibl_data.hpp`, [below](#ibldata-the-consumption-contract)), and its GPU upload (`ibl_upload.hpp`, [Image-based lighting on the GPU](asset_graphics_ibl.md)) | implemented |
| 5 | An example: `examples/ibl` samples the uploaded cube, the SH9 and the LUT in a shader and is the end-to-end reference of the contract ([Using the IBL data in a shader](asset_graphics_ibl.md#using-the-ibl-data-in-a-shader); a demonstration, not a renderer) | implemented |

**What is not included.** Colour management, exposure and tone mapping are #291 (radiance is used as stored, in the unit of the image; Asset has no exposure). Generation on the GPU (compute shaders) is a later, separate change: the CPU functions are the reference that a GPU version is tested against, and are also what runs offline or in a tool. Consuming the data in a shader (the lighting model, the sampling of the cube and the LUT) is the application's or a renderer's: `examples/ibl` only demonstrates the sampling contract, it is not a renderer. No external tool is needed. Asset does not own a scene's lighting: an environment is a value the application creates, keeps and passes.

The failures of this family are `IblError` (`ibl_error.hpp`, category `terreate.asset.ibl`, values from 1, new values appended at the end). Failures of an input image are the `ImageDataError` of `validate`; a size above the `DecodeLimits` is `DecodeError::dimension_exceeded` / `pixel_count_exceeded`, both unchanged.

### Diffuse irradiance: spherical harmonics (SH9)

`<terreate/asset/ibl_sh.hpp>`. A diffuse (Lambertian) surface sees the environment only through a very smooth function of its normal, which nine numbers per colour channel (spherical harmonics of bands 0 to 2) reproduce to a few percent (Ramamoorthi and Hanrahan, "An Efficient Representation for Irradiance Environment Maps", 2001). Three steps, each its own function so that radiance and irradiance cannot be confused:

```cpp
#include <terreate/asset/ibl_sh.hpp>

namespace asset = terreate::asset;

// environment: an rgba32f, linear, six-layer cube (for example from equirectangularToCube).
// The clamp decision and the limits are explicit: std::nullopt = no clamp.
auto radiance = terreate::unwrap(asset::projectRadianceSh9(
    environment, asset::IrradianceSh9Options(std::nullopt, asset::DecodeLimits{})));
auto irradiance = asset::convolveCosineSh9(radiance);
// The irradiance E(n) for a unit or non-unit normal n:
auto e = terreate::unwrap(asset::evaluateSh9(irradiance, {nx, ny, nz}));
// Lambertian outgoing radiance: albedo / pi * E.
```

**Basis, ordering and sign.** `Sh9Coefficients::rgb[k][c]` holds coefficient `k` of channel `c`, with the real basis functions of the unit direction `(x, y, z)`:

| `k` | name | function | constant |
| --- | --- | --- | --- |
| 0 | L00 | `c0` | `c0 = 1 / (2 sqrt(pi))` = 0.282095 |
| 1 | L1-1 | `c1 y` | `c1 = sqrt(3) / (2 sqrt(pi))` = 0.488603 |
| 2 | L10 | `c1 z` | |
| 3 | L11 | `c1 x` | |
| 4 | L2-2 | `c2 x y` | `c2 = sqrt(15) / (2 sqrt(pi))` = 1.092548 |
| 5 | L2-1 | `c2 y z` | |
| 6 | L20 | `c3 (3 z^2 - 1)` | `c3 = sqrt(5) / (4 sqrt(pi))` = 0.315392 |
| 7 | L21 | `c2 x z` | |
| 8 | L22 | `c4 (x^2 - y^2)` | `c4 = sqrt(15) / (4 sqrt(pi))` = 0.546274 |

This is the ordering and the sign convention of Ramamoorthi and Hanrahan and of Sloan's "Stupid Spherical Harmonics Tricks": **no Condon-Shortley phase** (every constant is positive, `Y(1,-1) = y`, `Y(1,0) = z`, `Y(1,1) = x`), real functions, orthonormal on the unit sphere. The constants are literals with 17 digits in the source (computed in extended precision); the test compares them with the expressions in `sqrt` and `pi`, and checks orthonormality numerically (`sh9Basis` is also public, for code that wants to evaluate the basis, for example to compare with a shader).

**Direction space.** The functions use the direction space of `cubeDirection` (the [Vulkan cube map convention](#cubemap-conversion-324)): `+X` to the right of the `+Z` face, `+Y` up in the side faces, `+Z` forward, so the frame is left-handed as the cube map faces are. The directions you pass to `evaluateSh9` must be in the SAME space as the cube you projected, i.e. the space in which you would sample that cube map in a shader (the sampling direction of a Vulkan or GLSL `samplerCube`). A renderer with another handedness converts its normal into that space before evaluating (for a mirrored frame that is the negation of one axis: that reflects the function, and the coefficients with an odd power of that axis change sign). Nothing in Asset rotates an environment; a rotation of the environment is the application's rotation of the direction.

**Projection.** `projectRadianceSh9(cube, IrradianceSh9Options)` computes `L_k = integral L(w) Y_k(w) dw` as the sum over every texel of every face, in the fixed order face `+X ... -Z`, row top to bottom, column left to right, accumulated in `binary64`:

    L_k = sum  dOmega(t) * L(t) * Y_k(w(t))

where `w(t)` is the direction of the texel *centre* (`cubeDirection(face, (x + 0.5) / N, (y + 0.5) / N)`, normalized with one `sqrt`) and `L(t)` is the stored RGB value of the texel (a point sample at the centre, not an integral over the texel: the cube map is taken as the function that its texels sample). The result is **radiance** coefficients: a uniform environment `L` gives `L00 = 2 sqrt(pi) L` (that is `L * 3.5449`; with the basis constant `c0`, the function `c0 * L00` is `L` again) and all other coefficients 0.

*Solid angle: exact.* The weight `dOmega(t)` is the exact solid angle of the texel, not the centre approximation `(2/N)^2 / (1 + u^2 + v^2)^(3/2)`: with `F(a, b) = atan2(a b, sqrt(1 + a^2 + b^2))` and the texel edges `a0, a1`, `b0, b1` on `[-1, 1]` (`a_i = (2 i - N) / N`, exact), `dOmega = F(a1, b1) - F(a0, b1) - F(a1, b0) + F(a0, b0)`. The corner terms are shared by neighbouring texels, so the sum over a face telescopes and the sum over the sphere is `4 pi` to rounding: **measured `|sum - 4 pi| = 2.8e-14` (2e-15 relative) for `N = 1, 2, 3, 16, 64`** (the test requires 1e-12), whereas the centre approximation is off by up to 0.38 % per texel at `N = 16` (measured; the largest at the face corners) and does not sum to `4 pi` exactly. `atan2` is the private series of the [cubemap conversion](#cubemap-conversion-324) (no libm). The exact formula subtracts nearly equal numbers: the relative error of one weight is about `1e-16 / dOmega`, about `1e-9` at `N = 4096`, which is far below the other errors there; the weights are recomputed per face with two rows of `N + 1` values of temporary memory (no `N x N` table), which costs one `atan2` per texel and face. `cubeTexelSolidAngle(N, {x, y})` returns the same weight (public, O(1)), for code that needs it (for example the prefilter of step 3).

*Quadrature error.* The sum is a midpoint rule on the cube, so it is exact for a constant, and for the six cube faces' symmetries it gives exactly zero for the odd functions and for `x^2 - y^2`, `3 z^2 - 1` of a uniform environment (measured: all eight other coefficients `< 1e-13`). For a general smooth function the error falls with `1 / N^2`. Measured with the test: the orthonormality (projection of `Y_j` onto `Y_k`, nine by nine) is wrong by `1.6e-3` at `N = 16` and `1.0e-4` at `N = 64`; a linear gradient `a + b y + c x` is exact to the float rounding of the texels (`2e-9` at `N = 64`); a panorama of the same gradient resampled by `equirectangularToCube` (triangle filter, 32 x 32 faces) is within `6e-5` of the analytic coefficients. A step-function environment (the upper hemisphere) is the hard case for SH itself: the test measures the irradiance up/side/down as `3.1417 / 1.5708 / -0.0001` against the exact `pi / pi/2 / 0`, so band-limiting error is visible only for very sharp environments (a sun).

*Input.* `cube` must be ONE cube: depth 1 (a volume is refused by `validate` as `ImageDataError::invalid_layer_count`), **exactly 6 layers** (a cube array is `IblError::invalid_cube`: take the layers of one cube, `cubeToFaces` gives them), square, **format `rgba32f`** (RGB is read; the alpha channel is not read and the alpha mode is ignored, so premultiplied data is used as stored), **interpretation `linear`** (`invalid_interpretation` for `srgb` or `normal_map`; an 8-bit or 16-bit image is `unsupported_format`: convert it first with `convertImage`, which decodes sRGB exactly, and choose the exposure yourself). Only mip level 0 is read. The restriction to `rgba32f` is deliberate: it is the only float format of `ImageData` with three colour components (`r32f` and `rg32f` have fewer, there is no half-float format), so an HDR environment is an `rgba32f` cube and nothing needs guessing. NaN or infinite R, G or B texels are `non_finite_input` (first one in the fixed order; nothing is returned): an infinite texel is not clamped, because a clamp cannot say what it was.

*Clamp policy.* `IrradianceSh9Options` has no default constructor: `IrradianceSh9Options(std::optional<double> clamp, DecodeLimits)`. `std::nullopt` uses the stored values. A value `m` (finite and above 0, otherwise `invalid_option`) replaces **each colour channel** of each texel by `min(channel, m)` before projection; it is per channel and not per luminance, so a clamped texel changes its hue (a very bright warm sun becomes the largest colour that `m` allows per channel), and negative stored values are not changed. Why: a few extremely bright texels (the sun, 1e5 times the sky) dominate the nine coefficients and make the irradiance ring; many pipelines clamp the sun for the diffuse term and add it as a direct light. Asset does not pick `m`: it depends on the unit and exposure of the image. The limits are checked with `checkImageSize` (one face, depth 1: `max_pixels` counts one face, not six) before any texel is read.

**Convolution with the cosine lobe.** `convolveCosineSh9` multiplies band `l` by `A_l`: `A_0 = pi`, `A_1 = 2 pi / 3`, `A_2 = pi / 4`, computed as `pi`, `2 * pi / 3`, `pi / 4` in `binary64`. After it, `evaluateSh9` returns the **irradiance** `E(n) = integral over the hemisphere around n of L(w) max(n . w, 0) dw`; for a uniform environment `L` that is `E = pi L` (test: every one of 26 directions, to `1e-12`). **The library returns `E(n)`, not `E / pi`.** The outgoing radiance of a Lambertian surface with albedo `rho` is `rho / pi * E(n)` (so a white `rho = 1` surface under a uniform environment `L` shows `L`); some engines bake the division by `pi` into the coefficients and so store `E / pi`: here it is the caller's (or the shader's) factor, applied once, and the documentation of a stored array must say which one it holds. `Sh9Coefficients` is the same type before and after the convolution, so the variable name is the only marker; the convolution is not idempotent (applying it twice is a bug, not an error that can be detected).

**Evaluation.** `evaluateSh9(coefficients, direction)` computes `sum_k c_k Y_k(n)` per channel in the order `k = 0 ... 8` with `n = direction / |direction|`. The direction need not be normalized: it is divided by its largest component before the `sqrt`, so vectors of length `1e-300` or `1e300` work (test). The zero vector and any NaN or infinite component are `IblError::invalid_direction`. The result is not clamped: a band-limited irradiance of a very contrasty environment can be slightly negative (the test shows `-1e-4` for the hemisphere).

**Determinism.** Same rules as the [CPU baseline](#determinism-of-the-cpu-baseline): `binary64` `+ - * / sqrt` in a fixed order, the series `atan2` of the private math header (no libm transcendental function), no parallelism, and Asset is compiled with `-ffp-contract=off`. `asset.ibl_sh` pins FNV-1a hashes of the bit patterns of the 27 projected coefficients, the 27 convolved ones and one evaluated irradiance, for four LCG-filled cubes (`N = 5, 8` with a clamp, `13` with values up to 1e6, `1`); they must hold on the Nix GCC and on the Debian GCC of the verification container. Built `-O2 -mfma -ffp-contract=off`, `-O3 -mavx2 -mfma -ffp-contract=off` and `-O0` they gave the same hashes. As a control, `-O2 -mfma -ffp-contract=fast` **changed all four hashes**: unlike the image tests of #324, whose 8-bit and float results quantize the last binary64 bit away, these hashes cover the full binary64 coefficients, so contraction is visible and `-ffp-contract=off` is demonstrably required here.

**Cost.** One `atan2`, nine basis evaluations and 27 multiply-adds per texel: about 40 ns per texel measured (`6 x 128^2` texels in 4 ms with an optimized build), proportional to `6 N^2`. The limits bound `N` (the default 8192-pixel-square face is 6 x 67 M texels, a few seconds to tens of seconds); a 64 or 128 px face is plenty for an input of nine coefficients and is what an application normally passes (resize the cube first: the projection reads level 0 only).

**Errors**, checked in this order: `ImageDataError` (`validate`); `invalid_option`; `DecodeError` (limits); `invalid_cube`; `invalid_interpretation`; `unsupported_format`; `size_overflow` (a dimension above 2^30); `non_finite_input`. `convolveCosineSh9` cannot fail; `evaluateSh9` reports `invalid_direction`.

Tests: `asset.ibl_sh` checks the basis constants against the `sqrt` expressions and its signs, the solid angle (sum `4 pi` for `N = 1, 2, 3, 16, 64`, a hand-computed texel, symmetry, the centre approximation's error), the uniform environment (coefficients and `E = pi L` in 26 directions), the single bright centre texel of every face against hand-written basis values (the conventions end to end), a corner texel, a linear gradient against its analytic projection (resolutions 8 to 64), orthonormality and its convergence, the mirror, 90-degree rotation and negation of a smooth function (the sign and mixing rules of the coefficients), the convolution constants and a hemisphere, the evaluation (scale invariance, tiny and huge directions, every error), the clamp (per channel, identity above, errors), every input error and limit order, mips and alpha ignored, an analytic panorama through `equirectangularToCube`, a loose performance bound, the golden hashes, and that the input is not changed.

## ModelData (#276 part 2)

`<terreate/asset/model_data.hpp>` holds one decoded model on the CPU: the meshes, images, samplers,
textures, materials and node hierarchy that a glTF or similar decoder (#277, #278) produces. Like
`MeshData` and `ImageData` it is an owning, copyable value with public members, a `validate` that returns
a `Result` with a named error category and no repair, and no GPU type. It adds no dependency: the same
`terreate_asset` target, Core only.

### Structure and ownership

`ModelData` owns every list by value; all cross references are indices into sibling lists of the same
`ModelData`, never pointers, so a copy or a move keeps them valid and a copy is fully independent.

| List | Element | References |
| --- | --- | --- |
| `meshes` | `MeshData` | none |
| `primitives` | `ModelPrimitive {mesh, material?}` | `meshes`, `materials` |
| `model_meshes` | `ModelMesh {name, primitives}` (at least one primitive) | `primitives` |
| `images` | `ImageData` | none |
| `compressed_images` | `CompressedImageSource` (a parsed KTX2 file, not transcoded; #325) | none |
| `samplers` | `SamplerData {min_filter, mag_filter, mipmap_mode, wrap_u, wrap_v}` | none |
| `textures` | `TextureData {image?, sampler?, compressed_image?}` | `images`, `samplers`, `compressed_images` |
| `materials` | `MaterialData` (below) | `textures` through `TextureRef {texture, texcoord}` |
| `nodes` | `ModelNode {name, children, transform, mesh?}` | `nodes`, `model_meshes` |
| `scenes` | `ModelScene {name, roots}` | `nodes` |
| `default_scene` | optional index | `scenes` |
| `custom`, `unsupported` | `CustomEntry`, `UnsupportedFeature` (the types of `ImageData`) | none |

Unused entries are valid (an unreferenced mesh, material or node is not an error). Sampler enumerators are
Asset's own (`SamplerFilter`, `SamplerMipmapMode` with a `none` value, `SamplerWrap`) and name no Vulkan
value; mapping them is the consumer's job. Vectors are plain `std::array<float, N>`; there is no math
dependency.

**Texture sources (#325).** A `TextureData` has up to two sources: `image` (an index into `images`, decoded pixels) and
`compressed_image` (an index into `compressed_images`, a KTX2 file that was parsed and **not** transcoded, for example the
`KHR_texture_basisu` source of a glTF). *A valid texture has an image, a compressed image, or both* (`validate` reports
`texture_without_source` otherwise). With both, the image is the file's fallback and the compressed image is the
preferred source; which one to use is the application's choice, because it depends on the device (a GPU that supports a
block-compressed format takes the compressed source, any other takes the image). A texture with a compressed image only
has no `ImageData`: the application picks a GPU format, transcodes (the [Basis Universal Adapter](asset_basisu.md)) and
uploads (the [compressed upload](asset_graphics.md)); the library never does it implicitly. `TextureData::image` is an
`std::optional` since #325 (it was mandatory), so code that read `texture.image` as an index now reads `*texture.image`
after checking it, and `compressed_image` is the third member (aggregate initialization `{image, sampler}` still works).
The `image` of a decoded texture can also be empty when the decoder skipped the fallback image and said so in
`unsupported` (the glTF Adapter does this when no image decoder is bound and the texture has a compressed source).

### The glTF structure, mirrored

glTF places geometry through four levels, and `ModelData` has the same four:

```text
glTF:       scene -> node -> mesh      -> primitive      -> geometry + material
Terreate:   scene -> node -> ModelMesh -> ModelPrimitive -> MeshData + material
            (ModelScene, ModelNode::mesh, ModelData::model_meshes, ModelMesh::primitives,
             ModelPrimitive{mesh, material?})
```

- **Naming.** `MeshData` is the geometry of one glTF *primitive* (vertex attributes and indices), not a
  glTF *mesh*; it is the shared geometry type of Asset and also describes generated shapes. The glTF mesh
  (a group of primitives) is `ModelMesh`, stored in `ModelData::model_meshes`; the name differs from
  `ModelData::meshes` (the `MeshData` list) so the two cannot be confused. `ModelPrimitive::mesh` indexes
  `meshes` (a `MeshData`), while `ModelNode::mesh` indexes `model_meshes` (a `ModelMesh`).
- **Instancing.** Two or more nodes may name the same `ModelMesh`, and several `ModelMesh` entries may list
  the same `ModelPrimitive`. Each node places the whole mesh with its own transform; the geometry is stored
  once.
- **Decoders map 1:1.** A glTF mesh becomes one `ModelMesh` with one `ModelPrimitive` per glTF primitive,
  and a glTF node with a mesh becomes one `ModelNode` whose `mesh` names it. A decoder invents no nodes
  (no node per primitive) and no extra mesh level.

### Node and transform conventions

- The space is right-handed with +Y up, as for `MeshData`; Asset converts nothing.
- A transform is relative to the parent and is a `std::variant<TrsTransform, MatrixTransform>`, like glTF.
  `TrsTransform` holds a translation, a rotation quaternion in (x, y, z, w) order (the identity is
  `0, 0, 0, 1`) and a scale; the matrix it stands for is `T * R * S`. `MatrixTransform` holds 16 floats in
  column-major order (element `4 * c + r`, translation in elements 12 to 14). The default node transform is
  the identity TRS.
- The hierarchy is a forest: a node has at most one parent, and `scenes[i].roots` lists parentless nodes.
  A node that no scene reaches is valid.

### Lights

`ModelData::lights` holds punctual lights (glTF `KHR_lights_punctual`, #476) and a node places one with
`ModelNode::light`. A `LightData` has a `type` (`directional`, `point`, `spot`), a linear RGB `color` (each component in 0..1,
default white), an `intensity` (lux for a directional light, candela for point and spot lights; at least 0, default 1), an
optional `range` (above 0; none means no limit; a directional light has none) and, for a spot light, `inner_cone_angle`
(default 0) and `outer_cone_angle` (default pi/4) in radians with `0 <= inner < outer <= pi/2`. A light shines along the
**negative Z axis of its node**; the node's world transform orients and places it. Bad values are
`ModelDataError::invalid_light_value`, a node naming a missing light is `index_out_of_range`; nothing is clamped. The data holds
no shadow, falloff or shading model: how a light is evaluated is the consumer's.

### Materials

`MaterialData` is the glTF 2.0 metallic-roughness model, with the glTF defaults: `base_color_factor` and
optional `base_color_texture`, `metallic_factor` and `roughness_factor` with an optional
`metallic_roughness_texture`, an optional `normal_texture` with `normal_scale`, `emissive_factor` with an
optional `emissive_texture`, an optional `occlusion_texture` with `occlusion_strength`, `alpha_mode`
(`opaque`, `mask`, `blend`) with `alpha_cutoff`, and `double_sided`. A `TextureRef` is a texture index plus
the texcoord set that samples it (`TEXCOORD_n` is the `MeshData` attribute `texcoord` with set `n`) and an
optional `TextureTransform` (#476).

Thirteen glTF extensions have a representation (#476, #506), each with the default of a file that does not use it:

| Extension | Representation | Meaning and validation |
| --- | --- | --- |
| `KHR_texture_transform` | `TextureRef::transform`, a `std::optional<TextureTransform>` (`offset`, `rotation`, `scale`; none is the identity) | applied to the coordinates of the reference's set before sampling: scaled, rotated counter-clockwise about the origin (radians), then translated. An own `texCoord` of the extension replaces `TextureRef::texcoord`. Every value must be finite (`invalid_material_value`) |
| `KHR_materials_emissive_strength` | `MaterialData::emissive_strength` (default 1) | multiplies the emissive color (`emissive_factor` times `emissive_texture`), so emission can exceed 1. Finite and at least 0 (`invalid_material_value`) |
| `KHR_materials_unlit` | `MaterialData::unlit` (default false) | the surface shows its base color without lighting. The glTF extension does not say more, so alpha and the other fields stay the consumer's decision |
| `KHR_materials_ior` | `MaterialData::ior`, a `std::optional<float>` | the index of refraction. **Empty means the extension is absent, which glTF defines as 1.5** (consumers read `ior.value_or(1.5F)`); the glTF adapter stores 1.5 explicitly when the extension is present without a value (cgltf's `has_ior`), so presence is not lost. Finite and at least 1 (`invalid_material_value`); the extension's schema minimum is 1, and no special value (such as 0) is accepted |
| `KHR_materials_specular` | `MaterialData::specular`, a `std::optional<SpecularData>`; present means the extension is used | `factor` (0..1, default 1) with `texture` (linear; strength in the alpha channel), `color_factor` (each component finite and at least 0, default white; **may exceed 1**) with `color_texture` (sRGB). The textures are checked like the core ones: index range (`index_out_of_range`) and texcoord sets (`missing_texcoord_set`). The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_transmission` | `MaterialData::transmission`, a `std::optional<TransmissionData>`; present means the extension is used | `factor` (0..1, default 0; the extension without a value stores 0) with `texture` (linear; the fraction is in the red channel): the share of light that passes through the surface. Factor finite and in 0..1 (`invalid_material_value`); the texture is checked like the core ones (`index_out_of_range`, `missing_texcoord_set`). The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_volume` | `MaterialData::volume`, a `std::optional<VolumeData>`; present means the extension is used | `thickness_factor` (finite, at least 0, default 0) with `thickness_texture` (linear; thickness in the green channel), `attenuation_distance` (`std::optional<float>`, finite and above 0; **empty means infinite**, the extension default, so no attenuation) and `attenuation_color` (each component in 0..1, default white). cgltf stores an absent distance as `FLT_MAX`; the adapter maps that to empty, and a distance of 0 or below is `invalid_material_value`, never clamped. **`volume` is only meaningful together with `transmission` (or diffuse transmission)**; each is read on its own and the pair is **not cross-validated**, which is the consumer's concern. The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_clearcoat` | `MaterialData::clearcoat`, a `std::optional<ClearcoatData>`; present means the extension is used | `factor` (0..1, default 0) with `texture` (linear; red channel), `roughness_factor` (0..1, default 0) with `roughness_texture` (linear; green channel), and a coat `normal_texture` (a tangent-space normal map) with `normal_scale` (finite, default 1). The glTF adapter reads the scale only when the coat normal texture is in the file, as it does for the base `normal_scale`. Factors out of 0..1 or a non-finite scale are `invalid_material_value`, never clamped; the three textures are checked like the core ones (`index_out_of_range`, `missing_texcoord_set`). The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_sheen` | `MaterialData::sheen`, a `std::optional<SheenData>`; present means the extension is used | `color_factor` (each component 0..1, default black, so the extension without values has no visible sheen) with `color_texture` (sRGB), `roughness_factor` (0..1, default 0) with `roughness_texture` (linear; alpha channel). Out-of-range values are `invalid_material_value`; the textures are checked like the core ones. The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_iridescence` | `MaterialData::iridescence`, a `std::optional<IridescenceData>`; present means the extension is used | `factor` (0..1, default 0) with `texture` (linear; red channel), `ior` (the thin-film layer's index of refraction, finite and at least 1, default 1.3), `thickness_min` and `thickness_max` (nanometers, each finite and at least 0, defaults 100 and 400) with `thickness_texture` (linear; green channel, interpolates between the two). The extension states no order between the thicknesses, so a maximum below the minimum is kept, not refused. Out-of-range values are `invalid_material_value`; the textures are checked like the core ones. The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_dispersion` | `MaterialData::dispersion`, a `std::optional<float>`; present means the extension is used | the extension's dispersion value, finite and at least 0 (default 0: the extension without a value stores 0; Asset adds no physics to the number). No texture. A negative or non-finite value is `invalid_material_value`. It matters only with `volume` or `transmission`; the pair is not cross-validated. The value is kept on an `unlit` material but has no effect there |
| `KHR_materials_anisotropy` | `MaterialData::anisotropy`, a `std::optional<AnisotropyData>`; present means the extension is used | `strength` (0..1, default 0: an isotropic highlight) and `rotation` (radians, finite, default 0; any finite angle is kept, not normalized). The rotation turns the anisotropy direction **counter-clockwise relative to the tangent direction** in the tangent plane, as the extension defines it. `texture` (**linear** data; **not** a normal map): its red and green channels are a 2D direction in tangent space (each mapped from [0,1] to [-1,1]) that `rotation` then turns, and its blue channel multiplies `strength`. Out-of-range values are `invalid_material_value`; the texture is checked like the core ones. The data is kept on an `unlit` material but has no effect there |
| `KHR_materials_diffuse_transmission` | `MaterialData::diffuse_transmission`, a `std::optional<DiffuseTransmissionData>`; present means the extension is used | `factor` (0..1, default 0) with `texture` (linear; the factor is in the alpha channel), `color_factor` (each component 0..1, default white) with `color_texture` (sRGB). Out-of-range values are `invalid_material_value`; the textures are checked like the core ones. It is related to `transmission` and `volume` but the combination is not cross-validated. The data is kept on an `unlit` material but has no effect there |

#### Reference: represented material extensions

This is the complete list of what `MaterialData` represents beyond core glTF (the series of #476 plus the second set of #506: iridescence, dispersion, anisotropy and diffuse transmission, with
it; thirteen extensions in all), in one place. It is the reference the Rendering/PBR work (#289, #250) maps from: Asset only holds the data;
the shading model, the lights and the GPU binding are not part of it. Every value is linear unless the
interpretation column says `srgb`; a texture channel is the glTF-defined channel of the image, and the factor and
the texture multiply. Absent means the member is empty (the extension is not used), and the defaults below are
those of an extension that is present without values.

| Extension | `MaterialData` member | Fields (range, default) | Texture (channel, interpretation) |
| --- | --- | --- | --- |
| `KHR_texture_transform` | `TextureRef::transform` | `offset` (finite, 0,0), `rotation` (finite, 0), `scale` (finite, 1,1) | on any texture reference; no channel |
| `KHR_materials_emissive_strength` | `emissive_strength` | 0 or more, finite; 1 | none |
| `KHR_materials_unlit` | `unlit` | bool; false | none; extension data below is kept but has no effect on an unlit material |
| `KHR_materials_ior` | `ior` (`optional<float>`) | 1 or more, finite; absent means 1.5 | none |
| `KHR_materials_specular` | `specular` | `factor` 0..1 (1); `color_factor` each 0 or more, may exceed 1 (white) | `texture`: A, linear; `color_texture`: RGB, srgb |
| `KHR_materials_transmission` | `transmission` | `factor` 0..1 (0) | `texture`: R, linear |
| `KHR_materials_volume` | `volume` | `thickness_factor` 0 or more (0); `attenuation_distance` above 0, empty is infinite; `attenuation_color` each 0..1 (white) | `thickness_texture`: G, linear |
| `KHR_materials_clearcoat` | `clearcoat` | `factor` 0..1 (0); `roughness_factor` 0..1 (0); `normal_scale` finite (1) | `texture`: R, linear; `roughness_texture`: G, linear; `normal_texture`: tangent-space normal map, `normal_map` |
| `KHR_materials_sheen` | `sheen` | `color_factor` each 0..1 (black); `roughness_factor` 0..1 (0) | `color_texture`: RGB, srgb; `roughness_texture`: A, linear |
| `KHR_materials_iridescence` | `iridescence` | `factor` 0..1 (0); `ior` 1 or more (1.3); `thickness_min`, `thickness_max` nm, each 0 or more (100, 400; no order is required) | `texture`: R, linear; `thickness_texture`: G, linear |
| `KHR_materials_dispersion` | `dispersion` (`optional<float>`) | 0 or more, finite; 0 when the extension has no value | none |
| `KHR_materials_anisotropy` | `anisotropy` | `strength` 0..1 (0); `rotation` radians, finite, counter-clockwise from the tangent (0) | `texture`: RG direction in [0,1] to [-1,1], B strength, linear (not a normal map) |
| `KHR_materials_diffuse_transmission` | `diffuse_transmission` | `factor` 0..1 (0); `color_factor` each 0..1 (white) | `texture`: A, linear; `color_texture`: RGB, srgb |

Notes for the mapping: a value outside its range is `invalid_material_value`, never clamped; `volume` is meaningful
only with `transmission` (or diffuse transmission), `dispersion` only with `volume` or `transmission`, and `iridescence`
interacts with `ior` and `specular` in a shading model; each is read independently and the combinations are not
cross-validated; the extension data of an `unlit` material is kept. Not represented (reported by a decoder as unsupported, and refused when a file requires
them): only the legacy `KHR_materials_pbrSpecularGlossiness`.

- **Mapping**: core glTF 2.0 PBR (no extensions) maps to these fields without loss: every core material property has a
  field with the same meaning, and the factor ranges follow core glTF.
- **Deliberately out of scope**: the remaining out-of-scope list is exactly the legacy
  `KHR_materials_pbrSpecularGlossiness` model (it is deprecated, and converting it to metallic-roughness would fix a
  quality policy); a decoder lists it in `unsupported` when it meets it, and refuses a file that requires it. Rendering the material (shaders, lighting) is the PBR work
  of #250, not part of Asset.
- The color interpretation of a texture image (`srgb` for base color and emissive, `linear` or
  `normal_map` otherwise) belongs to the `ImageData` and is not checked against how a material uses it,
  because one image may legitimately serve several roles.

### What is not represented

Animation, skins, cameras and lights are not represented in `ModelData`. A decoder that meets any of them
must record it in `unsupported` (for example `{"animation", "Walk", "..."}`) rather than drop it silently.
The same holds for anything else it cannot represent. `custom` keeps format-specific data (for example the
generator name) as key/value entries with non-empty, unique keys.

### ModelData errors

Failures return `ModelDataError` in the category `terreate.asset.model_data`; the Error's context is
`validate(ModelData)` and its detail names the offending list and index. An invalid `MeshData` or
`ImageData` is reported as `invalid_mesh` or `invalid_image` with the inner error's category, message and
detail in the detail text (for example `meshes[2]: terreate.asset.mesh_data: ...`); the inner error code
itself is not passed through, so test a model with `ModelDataError`.

| `ModelDataError` | Meaning |
| --- | --- |
| `index_out_of_range` | any index past the end of its list, including a default scene without scenes |
| `invalid_mesh` / `invalid_image` | a mesh or image fails its own `validate` |
| `invalid_enum` | a sampler or alpha-mode enumerator is not a declared value |
| `invalid_material_value` | base color, metallic, roughness, emissive or occlusion strength outside 0..1 or not finite; `normal_scale` not finite; `alpha_cutoff` negative or not finite; `ior` below 1 or not finite; a specular factor outside 0..1 or a specular color component negative or not finite; a transmission factor or a volume attenuation color component outside 0..1 or not finite; a volume thickness negative or not finite; an attenuation distance that is not finite or not above 0; a clearcoat factor or roughness outside 0..1 or a clearcoat normal scale not finite; a sheen color component or roughness outside 0..1; an iridescence factor outside 0..1, an iridescence ior below 1, an iridescence thickness negative or not finite, a dispersion negative or not finite, an anisotropy strength outside 0..1 or a rotation not finite, or a diffuse transmission factor or color component outside 0..1 or not finite |
| `invalid_transform` | a non-finite TRS or matrix value, or a quaternion whose length is not within 1e-3 of 1 |
| `node_cycle` | a node is its own ancestor |
| `multiple_parents` | a node is a child more than once (of two nodes or twice of one) |
| `invalid_scene_root` | a scene root has a parent or is listed twice in a scene |
| `empty_model_mesh` | a `ModelMesh` lists no primitive |
| `missing_texcoord_set` | a material used by a primitive that a node's mesh reaches samples a texcoord set that the primitive's `MeshData` lacks |
| `invalid_custom_entry` / `invalid_unsupported_entry` | an empty or repeated custom key, an empty unsupported kind |
| `texture_without_source` | a texture has neither an `image` nor a `compressed_image` (#325) |

`validate` reports the first violation in the order: meshes, images, samplers, textures (the image, compressed image and sampler indices, then at least one source), materials,
primitives, model meshes (not empty, primitive indices), nodes (mesh index, transforms, child lists), cycles, scenes and default scene, texcoord sets,
custom entries, unsupported entries. The texcoord rule applies to the primitives that a node's mesh reaches and
to the materials they use; a `MeshData` may lack a texcoord set that an unused material, or a primitive no
node reaches, names. A matrix transform is only checked for finiteness;
whether it decomposes into translation, rotation and scale is not. `validate` is iterative with memory
linear in the node count, so a very long node chain cannot overflow the stack. Allocation failure throws
`std::bad_alloc`.

### Relation to decoders, GPU conversion and rendering

The decoders #277 and #278 produce `ImageData` and `ModelData`. Converting an image or a mesh for the GPU
is the job of the [Asset-Graphics Integration](asset_graphics.md) (#279: `MeshData` in part 1, `ImageData`
in part 2); converting a whole `ModelData` to GPU resources is not defined here or by that part, and an
application walks the lists with the public APIs of both components. Resolving external files a model
refers to is the [resolver of #280](#decode-contracts-and-the-resource-resolver-280). Material rendering and PBR shading are #250. Asset has no Graphics
dependency, and `ModelData` stays usable on the CPU alone.

```cpp
#include <terreate/asset/model_data.hpp>
#include <terreate/asset/primitives.hpp>

namespace asset = terreate::asset;

asset::ModelData oneBox() {
  asset::ModelData model;
  model.meshes.push_back(terreate::unwrap(asset::box({})));
  model.materials.emplace_back();
  model.primitives.push_back({0, 0});
  model.model_meshes.push_back({"box", {0}});
  model.nodes.resize(1);
  model.nodes[0].mesh = 0;
  model.scenes.push_back({"main", {0}});
  model.default_scene = 0;
  terreate::unwrap(asset::validate(model));
  return model;
}
```

## Decode contracts and the resource resolver (#280)

Decoders (the image decoder #277 and the glTF decoder #278) are adapters outside Asset, but the contracts
they share live here, in `<terreate/asset/decode.hpp>` and `<terreate/asset/resource_resolver.hpp>`. They
are CPU-only, add no dependency, and give a decoder no authority: **a decoder never opens a file, a socket
or an archive**. Everything it needs beyond its input comes through an application-provided resolver.

### Byte-source rule

A decoder takes its input as `ByteView` (`std::span<const std::byte>`) plus a `SourceIdentity`
(`DecodeInput` bundles the two). The caller owns the bytes and keeps them alive for the call; a decoder
that needs them later copies them. Bytes obtained from an external reference come back from the resolver
as a `ResolvedResource` and are then decoded under the same rule, so there is one input convention.

`SourceIdentity` is metadata: `name` is what the application calls the source (a path, an archive entry, a
URL) and `base` is the root-less directory against which the source's relative references resolve. It
grants no access and is used for provenance and for resolving references.

### Resolver

A reference found in an asset (a glTF `uri`) becomes a `ResourceRequest`: the reference exactly as written,
the `SourceIdentity` that contains it, a `ResourceKind` (`buffer`, `image`, `other`) and an optional
declared size and media type (untrusted hints). The application answers with a `ResolvedResource`: owned or
shared bytes plus the identity they were resolved to.

`ResourceResolverView` is a type-erased, non-owning, synchronous view bound to an application object or
callable with `ResourceResolverView::bind(target)`, the same pattern as `DiagnosticSinkView` (the target is
an object lvalue that outlives every call; binding allocates nothing). An unbound view fails with
`ResolveError::no_resolver`. `MemoryResolver` is the reference resolver: a map from a normalized reference to
bytes, for tests and for archive-like use (the application adds the entries of an archive it has read).
A resolver backed by a file system or a network is application code written against the same signature,
`Result<ResolvedResource>(const ResourceRequest &)`.

**Sync and async.** The contract is synchronous: the call returns bytes or an error. An application that
fetches asynchronously resolves ahead of time (it can read the asset, ask a decoder or its own code for the
reference list, fetch everything) and gives the decoder a `MemoryResolver` that already holds the bytes.
Asset starts no thread and never waits.

### Limits

`DecodeLimits` bounds a decode; `defaultDecodeLimits()` returns the conservative defaults below. Raising a
limit is the application's explicit act (assign the field). Exceeding a limit is a named error, never
truncation; a limit of 0 allows none of the thing.

| Field | Default | Enforced by |
| --- | --- | --- |
| `max_input_bytes` | 256 MiB | `checkInputSize` (`DecodeError::input_too_large`) |
| `max_pixels` | 67108864 (8192 x 8192) | `checkImageSize` (`pixel_count_exceeded`) |
| `max_dimension` | 16384 | `checkImageSize` (`dimension_exceeded`) |
| `max_nodes` | 65536 | the glTF decoder (`DecodeError::count_exceeded`) |
| `max_meshes` | 16384 | the glTF decoder (`count_exceeded`) |
| `max_primitives` | 65536 | the glTF decoder (`count_exceeded`) |
| `max_hierarchy_depth` | 256 | the glTF decoder (`DecodeError::hierarchy_too_deep`) |
| `max_external_resources` | 256 | `ResolveSession` (`ResolveError::limit_exceeded`) |
| `max_resource_bytes` | 256 MiB | `ResolveSession` (`limit_exceeded`) |
| `max_total_resource_bytes` | 1 GiB | `ResolveSession` (`limit_exceeded`) |
| `max_resolve_depth` | 4 | `ResolveSession` (`ResolveError::depth_exceeded`) |

The size checks run before the decoder allocates or decodes, and use overflow-safe arithmetic.

### Reference rules

`normalizeReference(reference, base_directory, options)` is the path-traversal information for a reference
from an untrusted asset. It is lexical (no file system, no network) and returns the normalized reference
(a root-less `/`-separated path) or a `ReferenceError` (category `terreate.asset.reference`).

- Rejected: empty reference; longer than `ReferenceOptions::max_length` (2048); NUL or another control
  character, raw or percent-encoded; a leading `/` (absolute, `//host`); `\` raw or `%5C`; a drive letter
  (`C:`); an unencoded `?` or `#` and any `:` in a path; a `%2F`; a malformed `%` escape; a reference naming
  a directory (ending in `/`, `.` or `..`); a `..` that would leave the root.
- Percent-decoding: each path segment is decoded exactly once, before the `.`/`..` handling. `%2e%2e` is
  `..` (rejected when it escapes); `%252e` is the literal name `%2e`. Non-ASCII bytes pass unchanged.
- Normalization: empty and `.` segments are dropped, `..` pops. The reference is applied to the source's
  `base` directory, so `../textures/a.png` from `models/` is `textures/a.png`, while `../../x` is rejected.
- URI schemes are rejected unless `ReferenceOptions::allowed_schemes` lists them. An allowed URI keeps its
  remainder as written (only a `..` segment, control characters and `\` are refused) and is the resolver's
  responsibility. `data:` URIs carry their bytes inline; a decoder either decodes them itself, without
  I/O, or the application allows `data` and handles it in the resolver.

This does not make a file system lookup safe alone. Symbolic links, case-insensitive or
Unicode-normalizing file systems and operating-system device names are the resolver's concern; a
file-system resolver should resolve the normalized path under a fixed root and re-check the result.

### ResolveSession and provenance

A decoder resolves every external reference through one `ResolveSession(resolver, limits, source, options)`,
so the limits are enforced centrally. `session.makeRequest(reference, kind)` builds a request whose base is
the source; for a reference inside a resolved resource, set `request.base = resource.identity()` and pass
`depth + 1`. `resolve(request, depth)` checks, in order: the request count and depth limits, the resolver
(`no_resolver`), the reference (`reference_rejected`, the detail names the reason), a declared size against
the per-resource and remaining-total limits, then calls the resolver and checks the actual size.

Errors: a failure from the resolver that already carries a `ResolveError` code (for example `not_found`) is
returned unchanged; any other failure, or an exception, is wrapped as `ResolveError::resolver_failed`
with the original category, value and message in the detail.

| `ResolveError` | Meaning |
| --- | --- |
| `no_resolver` | an external resource is needed and no resolver is bound |
| `reference_rejected` | `normalizeReference` refused the reference |
| `not_found` | the resolver has no resource for it |
| `limit_exceeded` | the request count, a resource size or the total size is over its limit |
| `resolver_failed` | the resolver failed with another error (wrapped) |
| `depth_exceeded` | the request is nested too deeply |

`session.provenance()` (`DecodeProvenance`) holds the source identity and one `ResolveRecord` per request,
including refused and failed ones: the request (reference as written and the normalized reference), the
depth, the identity it resolved to, the size and the outcome code.

### Diagnostics

`DecodeDiagnostic` is `{severity (info, warning, error), code, message, location}` with a `DecodeLocation`
(source name, a format-specific path such as `/nodes/3`, an optional byte offset). Decoders fill them for
what they could not represent, next to the `unsupported` lists of `ModelData` and `ImageData`; nothing is
dropped silently. `DecodeError` (category `terreate.asset.decode`) names the shared decode failures
(`input_too_large`, `dimension_exceeded`, `pixel_count_exceeded`, `count_exceeded`,
`hierarchy_too_deep`, `malformed_input`, `unsupported_input`).

### Security notes for untrusted input

Treat every reference, declared size and media type as attacker-controlled. Keep the default limits unless
the application has a reason and a trusted source; do not bind a resolver that reads outside a root you
chose; allow URI schemes only deliberately; check sizes before allocating (the session does so with the
declared size and again with the real size); and keep the provenance of what was loaded.

### How the adapters use it

The image decoder (#277) takes `DecodeInput` and `DecodeLimits`, calls `checkInputSize` and `checkImageSize`
before decoding, and needs no resolver. The glTF decoder (#278) takes `DecodeInput`, `DecodeLimits` and a
`ResourceResolverView`, builds a `ResolveSession` for the external buffers and images, resolves a
reference once and shares the result, reports diagnostics and the `DecodeProvenance` to the caller, and does
no I/O of its own. An application that already has the bytes passes a `MemoryResolver`.

### Further notes

- `ResourceRequest::max_bytes` is filled by the session with the smaller of the per-resource limit and the
  remaining total. A resolver that reads a file or stream should stop there; the session checks the real size
  again, but only after the resolver has allocated the bytes.
- A URI reference is returned undecoded. A resolver for it decodes exactly once. `%2F` in a URI is refused
  and the length limit (default 2048) also applies, so a long `data:` URI needs a larger `max_length` or is
  better decoded by the decoder itself. `file` in `allowed_schemes` would allow `file:///...`: that is the
  application's explicit choice.
- The reference is untrusted text; error details contain only a short printable prefix of it. The reason a
  reference was refused is in the detail (the message of the `ReferenceError`); call `normalizeReference`
  directly to branch on the code.
- The base directory must not start with `/`, may not escape with `..`, and may not contain control
  characters, `\` or `:`; it is normalized again with each reference.
- Windows ignores trailing dots and spaces, reserves device names and treats some non-ASCII forms
  specially; a file-system resolver on such a system must handle that itself.

## Font and glyph data contracts (#342)

`<terreate/asset/font.hpp>` defines what a font face and a glyph look like in memory, before any
parser, rasterizer, shaper or GPU exists. It includes no third-party and no Graphics header: every type
is CPU data, tested with hand-built values and no font file. This is part 1 of #342; the glyph bitmap and atlas
types (part 2) are in a separate header and are described in
[Glyph bitmaps and atlas contracts](#glyph-bitmaps-and-atlas-contracts-342).

### Types

| Type | What it is |
| --- | --- |
| `FontId`, `GlyphId`, `GlyphKey` | Strong `uint32_t` ids and the pair `{font, glyph}` (equality, ordering, `std::hash`). `FontId` 0 is invalid and assigned by the application (no global counter, no registry); `GlyphId` 0 is `.notdef` by convention and valid. |
| `FontUnits`, `FontMetrics` | `units_per_em` (at least 1) and the vertical metrics in font units, y UP, font-file convention: `ascender`, `descender` (normally negative), `line_gap`, optional `cap_height`, `x_height`, `underline_position`, `underline_thickness`. |
| `FontScale` | `em_pixels` (finite, above 0) and `hinting_hint`, the pixel size a font is used at; a request value, not a face property. |
| `FontContainer`, `FontSource` | `unknown, ttf, otf, ttc, woff, woff2, bdf, custom`, and the parser input `{identity, bytes, face_index, container}`. |
| `FontFlags`, `CodepointRange`, `FontCoverage` | `scalable, color, variable, vertical`; an inclusive code point range; a sorted, non-overlapping vector of ranges with `covers(char32_t)` (binary search). |
| `FontFace` | `id`, `family`, `style`, `units`, `metrics`, `glyph_count`, `flags`, `coverage`, `custom`, `unsupported`. Plain data a parser fills. |
| `GlyphMetrics` | In font units: `glyph`, `advance_x/y`, `bearing_x/y`, `width/height`, `has_outline`, `is_color`, `custom`. **Top-left origin, y DOWN**: the box's top-left corner is at `(bearing_x, bearing_y)` from the pen origin on the baseline, so a glyph above the baseline has a negative `bearing_y` (`bearing_y = -top` of a font file). `FontMetrics` keeps the font file's y UP convention; a line's top in y-down terms is `-ascender`. |
| `FontSet` | Owning `faces` and a flat `fallback_chain` of `FontId`; `find(FontId)` returns a pointer or nullptr. It holds no glyph metrics: those are per (face, size, rasterizer) data, produced by a parser or rasterizer and checked against their face with `validate(GlyphMetrics, FontFace)`. |
| `FallbackSelector` | A non-owning, type-erased view of an application callable `Result<FontId>(char32_t, FontId requested, const FontSet &)`, bound with `FallbackSelector::bind(callable)` like `ResourceResolverView`. |
| `FontLimits` | `max_faces` (256), `max_glyphs_per_face` (65536), `max_coverage_ranges` (65536), all used by `validate`; passed explicitly, `defaultFontLimits()` returns these numbers. |

### Ownership and threading

`FontFace`, `FontSet`, `GlyphMetrics` and the rest are owning, copyable values. A `FontFace` holds no pointer to the
font bytes and no backend object; backend- or format-specific facts go into `custom` (`CustomEntry`, strings or
bytes), what could not be represented into `unsupported` (`UnsupportedFeature`), never into a `std::any` or
`shared_ptr<void>`. `FontSource` and `FallbackSelector` are the only borrowed values: the caller keeps the bytes
(for the parse call) and the callable (for as long as the selector is used) alive. Const reads are thread-safe; there
are no hidden threads, statics or caches. See [ownership](ownership.md#cpu-only-asset-data).

### Validation

`validate(const FontFace &, const FontLimits &)`, `validate(const FontSet &, const FontLimits &)`,
`validate(const GlyphMetrics &, const FontFace &)`, `validate(const FontScale &)` and
`validate(const FontCoverage &, const FontLimits &)` return `Result<void>`, report the first violation with the
offending field in the message and never repair or clamp. Order of checks for a face: id, units per em, metrics, glyph
count, coverage, custom keys. A `FontSet` checks the face count, then each face in order (its validity, then that its id differs from the earlier faces), then the chain. A cycle cannot occur in a flat
list, so a chain that returns to an earlier entry, or names the same face again, is reported as a repeated entry.

| `FontError` (category `terreate.asset.font`, values from 1, appended only) | Raised for |
| --- | --- |
| `invalid_font_id` | id 0, a repeated face id, an unknown requested id |
| `zero_units_per_em` | `units_per_em == 0` |
| `invalid_font_metrics` | `descender > ascender`, `ascender - descender` above `INT32_MAX` (`size_overflow`), negative `line_gap`, `cap_height`, `x_height` or `underline_thickness` |
| `invalid_coverage` | a range with `first > last`, `last` above U+10FFFF, or not above the previous range's end |
| `invalid_fallback_chain` | an entry 0, not in the set, or repeated |
| `glyph_out_of_range` | a glyph id not below `glyph_count` |
| `invalid_glyph_metrics` | negative `width` or `height`; `is_color` in a face without `FontFlags::color` |
| `invalid_scale` | `em_pixels` not finite or not above 0 |
| `invalid_custom_entry` | an empty or repeated `custom` key, an `unsupported` entry with an empty kind |
| `size_overflow` | a box edge (`bearing_x + width`, `bearing_y + height`) or a converted length that does not fit its type |
| `invalid_glyph_count` | `glyph_count == 0` (a face has at least `.notdef`) |
| `limit_exceeded` | face, glyph or coverage-range count above its `FontLimits` value; page, entry or policy page count above its `AtlasLimits` value |
| `selector_not_bound` | `FallbackSelector::select` on an unbound selector |
| `no_font_covers_codepoint` | `selectFallbackByCoverage` found no covering face |

### Units to pixels

`fontUnitsToPixels(units, FontUnits, FontScale) -> Result<float>` is `units * em_pixels / units_per_em` in IEEE
binary64 (one multiplication, one division, no libm call, no fused multiply-add: the library is compiled with
`-ffp-contract=off`) rounded once to float (exact multiplication for `|units| <= 2^29`; beyond that the product is rounded too, still deterministic). `fontUnitsToPixelsRounded` rounds the binary64 value to an `int32_t`
**half up** (toward positive infinity: 0.5 becomes 1, -0.5 becomes 0, -1.5 becomes -1). `hinting_hint` is ignored by both.
A zero `units_per_em` or an invalid scale is refused; a result that does not fit gives `size_overflow`. All
backends therefore get the same layout numbers whatever they rasterize.

### Fallback

The library has no default fallback policy. The application binds a `FallbackSelector` to its own policy;
`select` on an unbound selector fails with `selector_not_bound`, and the callable's result is returned as produced
(not checked against the set). The one reference policy is the free function `selectFallbackByCoverage(codepoint,
requested, set)`: the requested face if it is in the set and covers the code point, otherwise the first face of
`fallback_chain`, in order, that covers it; `no_font_covers_codepoint` when none does. What to draw then (`.notdef`
of the requested face, a replacement character) is the application's decision. It does not validate the set and
skips unknown chain entries.

### Line wrapping and alignment (part 4)

`<terreate/asset/text_layout.hpp>` is a MINIMAL, explicit helper, not a layout engine: it breaks a `ShapeResult` into lines at caller-supplied break opportunities and aligns each line in a maximum width. CPU only, deterministic, no hidden state, owning results. [#299](https://github.com/upiscium/Terreate/issues/299) (UI layout) may supersede it; it does not do UAX #14 line breaking, kinsoku, hyphenation, justification or bidi reordering, and it never moves a glyph inside a run. For mixed or right-to-left text use the bidi counterpart [`layoutBidiLines`](#bidirectional-lines-560-part-2), which does break inside rtl runs and reorders each line.

```cpp
std::vector<asset::BreakOpportunity> breaks;
auto made = asset::simpleBreakOpportunities(text, asset::Utf8Policy::replace_fffd, limits, breaks);
const asset::LayoutOptions options(/*max_width_px*/ 320.0F, asset::TextAlignment::center, /*em_pixels*/ 16.0F,
                                   asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, /*max_lines*/ 256);
auto layout = asset::layoutLines(shaped, breaks, fontSet, options, limits);   // lines of glyph ranges
// then ag::placeLayout(shaped, *layout, fontSet, ag::PlaceLayoutOptions(origin, color, rounding), out)
```

**Break opportunities.** A `BreakOpportunity` is `{text_offset, kind, hang_begin}`: a line MAY (`optional`) or MUST (`mandatory`) break BEFORE the character at the UTF-8 byte offset `text_offset` of the original text (the offsets of `ShapedGlyph::cluster`). The caller supplies a list sorted by strictly increasing offset, every offset in `[1, end of the text of the runs]`. `hang_begin` names the hanging characters of the line the break ends: clusters whose text lies in `[hang_begin, text_offset)` do not count toward that line's width but stay in its glyph range; it must lie between the previous opportunity's offset and the offset, so hang ranges never overlap (and the algorithm stays linear). It is a field and not derived inside `layoutLines` because the layout does not see the text: the [ICU Adapter](asset_icu.md) (#561) fills the same list from UAX #14, with kinsoku.

**`simpleBreakOpportunities`** makes a small documented SUBSET (it is NOT UAX #14 and needs no Unicode database; the full algorithm is `lineBreakOpportunities` of the optional [ICU Adapter](asset_icu.md)): a mandatory break after LF, VT, FF, CR (CR LF is one), NEL U+0085, LS U+2028 and PS U+2029; an optional break after a run of SPACE, TAB and ZERO WIDTH SPACE U+200B (the run hangs; other spaces such as U+00A0 are not breaking); an optional break after HYPHEN-MINUS only between ASCII letters or digits (`well-known`, `x-1`; not `-5`, `a--b`, `a- b`); and between two CJK characters, exactly U+3040..U+30FF (Hiragana, Katakana), U+3400..U+4DBF, U+4E00..U+9FFF, U+F900..U+FAFF and U+20000..U+323AF, plus after U+3001, U+3002, U+FF0C and U+FF0E when a CJK character follows. Hangul is not broken between syllables (Korean wraps at spaces), there is no break between a CJK character and a Latin one, and kinsoku (small kana, the prolonged sound mark, brackets and closing punctuation at a line start or end) is NOT implemented. Offsets index the ORIGINAL bytes, also where ill-formed UTF-8 was replaced (`Utf8Policy` as `decodeUtf8`). Spaces at the end of the text, and a terminator at the end, give an opportunity at `text.size()` so they hang too.

**Greedy line breaking.** Candidates are the cluster boundaries where an opportunity applies (offset equal to the cluster's `text_begin`, or to the run's `text_begin` for the first cluster of a run) and the end of the text. A line ends at the LAST candidate whose width fits (`width <= max_width_px`, an exact binary64 comparison: a line equal to the maximum fits), but not beyond the first mandatory candidate. The width of a candidate excludes the hanging clusters of its opportunity (trailing spaces and the line terminator: they are in the line's glyph range, not in its `width_px`, and not in the alignment). An opportunity that matches no cluster boundary, for example one inside a ligature cluster or in a gap between the text ranges of runs, is IGNORED. A cluster is never split. If no candidate fits, the line takes as many clusters as fit and breaks BETWEEN clusters even without an opportunity (the unsafe_to_break flag is not consulted); if not even one cluster fits it gets its own line, wider than the maximum (`OverflowPolicy::allow`) or `layout_overflow` (`OverflowPolicy::error`). The maximum width is a finite value above 0, or `kNoWrap` (infinity: lines end only at mandatory breaks and every offset is 0); NaN and values not above 0 are `invalid_layout_options`.

**Lines and glyphs.** A line is a glyph range `[glyph_begin, glyph_end)` of the result with the text range hull of its clusters; the ranges are consecutive and partition the glyphs. Every line has at least one glyph, so an empty line is a terminator's glyph alone: a shaper must produce a glyph for the terminator (the SimpleShaper makes `.notdef` for U+000A when the font lacks it; do not draw it, `MissingGlyphPolicy::skip`), and text after the last mandatory break makes no line (`"a\n"` is one line; an empty `ShapeResult` has no lines). Widths: per RUN SEGMENT of the line the exact `int64` advance sum is converted ONCE with `units * em / units_per_em` in binary64 (the formula of `measureShaped` and `placeShaped`, the run's own `units_per_em`) and the segments are added in run order; every output is rounded once to float (`size_overflow` if it does not fit).

**Runs and direction.** Runs are taken in run order (hanging does not apply inside a right-to-left run; a mandatory break that matches no cluster boundary is ignored like an optional one, so keep a terminator in a cluster of its own); a line with runs of both directions is NOT reordered. A right-to-left run is ONE UNBREAKABLE UNIT: no optional or emergency break is made inside it (it overflows if wider than the maximum) and a mandatory break inside it is `invalid_break_opportunity`. A break before and after it is allowed. **This is deliberate and unchanged: use the Bidi functions (`layoutBidiLines`, [below](#bidirectional-lines-560-part-2)) for mixed or right-to-left text.**

**Vertical.** The top of the first line is 0 and y points down. A line takes the tallest ascent, the deepest descent (`-descender`) and the largest line gap of the runs that have glyphs on it (the `measureShaped` rule, per line); its height is `ascent + descent + line_gap` (`LineHeight::fromFonts()`) or the fixed value (`LineHeight::fixedPx(v)`). The next line's top is the previous top plus the previous height; the baseline is `top + ascent`. `TextLayout::height_px` is the sum of the heights (the last line's gap included).

**Alignment.** `x_offset_px` is 0 (left), `(max_width - width) / 2` (center) or `max_width - width` (right) from the width without hanging glyphs; it is 0 for every alignment when the maximum is `kNoWrap` and for a line wider than the maximum (never negative).

**Errors** (append-only `TextShapeError` values 15 to 18): `invalid_layout_options` (width, size, line height, `max_lines`, an enumerator), `invalid_break_opportunity` (unsorted, out of range, bad `hang_begin`, a mandatory break inside an rtl run), `layout_overflow` and `invalid_text_layout` (`placeLayout`, below), plus the existing `limit_exceeded` (`max_runs`, `max_glyphs`, more breaks than `max_text_bytes`, more lines than `max_lines`), `unknown_font`, `invalid_run`, `invalid_shape_result`.


#### Bidirectional lines (#560, part 2)

`<terreate/asset/text_bidi_layout.hpp>` (CPU only, no third-party include) is the bidi counterpart of `layoutLines`: it breaks shaped text that has bidi levels into lines, applies rules L1 and L2 of UAX #9 to each line and returns every line as segments in VISUAL order. **`layoutLines`, `TextLine`, `TextLayout` and `placeLayout` are unchanged**: an rtl run stays ONE unbreakable unit there and nothing is reordered; for mixed or right-to-left text use the functions below. Asset does not run the bidirectional algorithm: the paragraphs and levels come from the [ICU Adapter](asset_icu.md) (`resolveBidi`) or the caller, and the break opportunities from `simpleBreakOpportunities` or the ICU Adapter's `lineBreakOpportunities`.

```cpp
auto levels  = icu::resolveBidi(text, bidi_options, limits, resolved);                       // paragraphs and level runs
auto shaped  = asset::shapeBidiText(request, resolved.runs, fontSet, selector, shaper, caps, limits);   // runs in logical order
std::vector<asset::BidiParagraph> paragraphs;   // {text_begin, text_end, base_level} from resolved.paragraphs
const asset::BidiLayoutOptions options(/*max_width_px*/ 320.0F, asset::BidiAlignment::start, /*em_pixels*/ 16.0F,
                                       asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, /*max_lines*/ 256);
auto layout = asset::layoutBidiLines(*shaped, text, asset::Utf8Policy::error, paragraphs, breaks, fontSet, options, limits);   // BidiTextLayout
// then ag::placeBidiLayout(*shaped, *layout, fontSet, ag::PlaceLayoutOptions(origin, color, rounding), out)
```

**Types.** `BidiParagraph {text_begin, text_end, base_level}` (the paragraphs partition the text, base level 0 or 1). `BidiLayoutOptions` is `LayoutOptions` with `BidiAlignment {left, center, right, start, end}` (all required, no default; `start` is left in a paragraph of level 0 and right in level 1, `end` the other side, so an rtl paragraph is aligned to the right only when the caller chooses `start` or `right`). `LineSegment {run, glyph_begin, glyph_end, level, x_px, width_px}` is a maximal piece of one line that belongs to one run and has one level. `BidiLine {segments, width_px, hang_width_px, x_offset_px, baseline_y_px, ascent_px, descent_px, text_begin, text_end, paragraph_level}`; `BidiTextLayout {em_pixels, lines, width_px, height_px}`.

**Breaking in logical order, also inside right-to-left runs.** Lines are decided on the text in LOGICAL order: the runs in run order and, inside an rtl run, the clusters in reverse glyph order (clusters decrease along it). The algorithm and the arithmetic are those of `layoutLines` (it is the same code: the greedy decision, the exact `int64` advance sum per run piece converted once with `units * em / units_per_em` in binary64, the exact-fit comparison, hanging, emergency breaks, `OverflowPolicy`, `max_lines`), with these differences: (1) an rtl run is NOT one unit: optional, emergency and mandatory breaks are valid between any two clusters of it (a mandatory break there is not `invalid_break_opportunity`); a break matching no cluster boundary, for example inside a ligature cluster, is still ignored; (2) hanging applies inside rtl runs too; (3) every paragraph end is a mandatory break (an opportunity of the list there is made mandatory; its `hang_begin` is limited to its paragraph), and a cluster that crosses a paragraph boundary is `invalid_run`; (4) the reported `width_px` is the logical sum (the number the fit test used), the visual positions of the segments are sums in visual order, so a position may differ in the last bit from the logical sum. **A line that holds a logical part of an rtl run holds a contiguous range of its glyph array**: the FIRST line of a broken rtl run holds the glyph TAIL (the logically first words have the highest glyph indices), the next line the glyphs before it; the segment's `glyph_begin..glyph_end` says so.

**L1 and the inputs it needs.** The layout does not see characters, so the caller passes the original `text` (and its `Utf8Policy`) and Asset decides rule L1 with a small internal table, `bidiResetClass`: the bidi classes WS, S, B, BN, LRE, RLE, LRO, RLO, PDF, LRI, RLI, FSI and PDI of Unicode 17.0 (verified against `DerivedBidiClass.txt` by `asset.text_bidi_conformance`). In each line the characters of a sequence of white space, isolate formatting characters, explicit embedding and override controls and boundary neutrals (the "retaining BNs" practice of UAX #9 section 5.2) that ends the line or precedes a segment or paragraph separator, and every separator, get the PARAGRAPH level. A cluster counts as such only when all its code points do (a space with a combining mark does not). A hanging cluster that is not of that kind is `invalid_break_opportunity`: `hang_begin` must name characters L1 resets (the lists of `simpleBreakOpportunities` and of the ICU Adapter hang only spaces, tabs, ZWSP and terminators). This is the smallest honest input: the alternative, per-character flags from the caller, would make every caller redo the table.

**L2 and the segments.** The clusters of a line that follow each other, belong to one run and have one level after L1 form a segment. When a segment's level has the other parity than its run's direction (L1 made trailing white space of a level-1 run level 0, or white space of a level-2 run level 1) it is one segment per cluster, because the glyph order of its run is the wrong way for it. The segments are reversed in sequences from the highest level of the line down to the lowest odd level (rule L2); the glyphs inside a segment are not touched (the shaper wrote them in the visual order of the run's direction). The level of the segment is the one after L1.

**Hanging and alignment.** The ink of a line is the line without its hanging glyphs (`width_px`, the value fitted and aligned). The hanging glyphs are the logical end of the line and have the paragraph level after L1, so they lie at the visual END side: right of the ink in a paragraph of level 0, LEFT of it in level 1 (`hang_width_px` is their width). `x_offset_px` is the left edge of the whole line, hanging glyphs included; the ink starts at `x_offset_px + hang_width_px` in level 1 and at `x_offset_px` in level 0. The ink is aligned in `max_width_px` as `layoutLines` aligns a line (`left` 0, `center` `(max - width) / 2`, `right` `max - width`, `start`/`end` by the paragraph level; 0 for every alignment with `kNoWrap` and for an ink wider than the maximum), so in a level-1 paragraph `x_offset_px` is `-hang_width_px` when the ink starts at 0: the hang protrudes outside the box on the left.

**Mirroring (L4) and L3.** Not done here. Mirroring is the SHAPER's job: HarfBuzz mirrors the paired characters of an rtl run (checked by `integration.asset_icu_harfbuzz.bidi_layout`: `(` in a level-1 run has the glyph of `)` in the fixture font); `SimpleShaper` refuses rtl runs, so it cannot show a mirrored glyph and a shaper that does not mirror shows the unmirrored glyphs. Combining marks (L3) are the shaper's cluster work.

**Checks** (in this order, the first violation is reported): the options (`invalid_layout_options`), `max_runs` and `max_glyphs` (`limit_exceeded`), the text length (`text_too_long`), the `Utf8Policy` (`invalid_policy`), the paragraphs (`invalid_run`: they must partition the text, levels 0 or 1), the break list as `layoutLines` checks it, the text (`invalid_utf8`, `limit_exceeded`), the result (`buildClusters`, fonts and units as `layoutLines`), then every run: its text is inside the text, `bidi_level` at most 125, with the parity of its direction and not below its paragraph's base level (`invalid_run`). No error value was added.

**Placement.** `placeBidiLayout` (Asset-Graphics, [Placing bidirectional lines](asset_graphics_glyph.md#placing-bidirectional-lines-560-part-2)) places the segments of each line left to right with the maths and options of `placeLayout`.

**Tests.** `asset.text_bidi_layout` (hand-computed cases: mixed ltr/rtl with numbers and three levels, two lines of Hebrew in one rtl run with the glyph tail first, a mandatory and an emergency break inside an rtl run, a break inside a ligature, trailing white space of both parities and a tab (L1), the hang at the left of an rtl line, `start`/`end` alignment, paragraphs, every error; a fixed-seed property test of 3000 random multi-paragraph, multi-level, two-font texts compared line by line with a slow character-by-character reference of the breaking, L1 and L2 (visual order, levels after L1, widths and offsets); a golden FNV-1a hash of those layouts). `asset.text_bidi_conformance`: the official `BidiTest.txt` (found next to the file `TERREATE_LINE_BREAK_TEST` names, SKIP when unset, FAIL when set but unreadable or for another Unicode version than 17.0): for every case and paragraph level (770241) the levels of the file are given to `layoutBidiLines` for one line, once with one run per character and once with runs per level group; the visual order of `@Reorder` and the levels after L1 match in all cases, and `DerivedBidiClass.txt` equals `bidiResetClass` for every code point. `integration.asset_icu_harfbuzz.bidi_layout`: ICU levels and line breaks, HarfBuzz shaping, `layoutBidiLines` and `placeBidiLayout` on a fixture font with Hebrew letters (mirroring, a 5-word rtl paragraph in three lines, an ltr paragraph with an rtl piece broken across lines, two paragraphs). `integration.asset_graphics.placed_bidi_layout`: hand-computed positions, equality with `placeLayout` for ltr text, the strong guarantee, a golden hash.

**Not covered.** Caret and selection mapping (a visual position to a text offset and back), justification, vertical text, UAX #9 rules L3, mirroring by a shaper other than HarfBuzz, line breaking by anything but the supplied list, and a bidi-aware `layoutLines` (it is unchanged).

### How other work plugs in

- **#527 (font parsing and rasterization)** takes a `FontSource` (borrowed bytes) and returns a `FontFace` and
  `GlyphMetrics`; backend facts go into `custom`. It validates what it builds with the functions above and appends
  its own errors to its own category. Nothing here depends on FreeType or any other library. Its first parts, opening a
  face into a `FontFace`, looking up a glyph, reading `GlyphMetrics`, rasterizing a coverage `GlyphBitmap` and reading a `GlyphOutline`, are the optional
  [FreeType Adapter](asset_freetype.md) (distance fields are #343).
- **#301 (text shaping; its contract is `text_shape.hpp`, [below](#text-shaping-contract-301), the itemization, the shaper view and the reference simple shaper are [part 2](#itemization-the-shaper-view-and-the-simple-shaper-part-2), the rest follows in later parts)** reports glyphs as `GlyphKey` (`FontId` + `GlyphId`) and positions in font units; the
  renderer converts with `fontUnitsToPixels` and looks glyphs up by key. A shaper that needs a fallback face asks a
  `FallbackSelector`.
- **#343 (SDF/MSDF)** generators consume glyph data by `GlyphKey` and `GlyphMetrics`; they add no type here.
- **#344 (GPU glyph atlas)** is the Asset-Graphics side (implemented: [Glyph quads](asset_graphics_glyph.md)). It uploads what
  the atlas types (`glyph_atlas.hpp`) describe; this header holds no GPU handle.

### Out of scope

Reading font files and rasterizing glyphs (#527), glyph outlines (`GlyphOutline`, added append-only in [Glyph outline contract](#glyph-outline-contract-527)),
shaping (#301; the shaping contract is [below](#text-shaping-contract-301), the shaper is not part of it), GPU resources (#344), SDF/MSDF generation (#343). The glyph bitmap and atlas types are part 2 of
#342 (`glyph_atlas.hpp`, below). Names are not validated beyond what is listed; `family` and `style` may be empty.

## Glyph bitmaps and atlas contracts (#342)

`<terreate/asset/glyph_atlas.hpp>` completes #342: what a rasterized glyph and a glyph atlas look like in
memory. Like `font.hpp` it is CPU-only (no Vulkan, Graphics or third-party include), tested with hand-built values,
and reports failures as `FontError` (category `terreate.asset.font`, new values appended after the existing ones).
It is a contract, not an implementation: there is no packer, no rasterizer and no SDF generator here.

### Types

| Type | What it is |
| --- | --- |
| `GlyphRasterKind` | What pixels MEAN: `coverage` (A8-like mask), `sdf`, `psdf`, `msdf`, `mtsdf`, `color_bgra`. Separate from `PixelFormat`. |
| `DistanceFieldInfo` | EXPLICIT, no plausible defaults: `range_px` (distance that saturates, finite, above 0), `em_pixels` (generation size, finite, above 0), `is_signed`, `edge_value` (0..1, finite; 0.5 is the usual outline), `pad_px` (border of the bitmap that holds field values outside the glyph box). A value-initialized one is invalid (`edge_value` defaults to NaN). |
| `GlyphBitmap` | `key` (`GlyphKey`), `kind`, `image` (an `ImageData`, one 2D layer, one mip), `bearing_x_px`, `bearing_y_px` (bitmap top-left from the pen origin, y DOWN, like `GlyphMetrics`), `df` (required for the four distance-field kinds), `custom`. A glyph without ink has no bitmap. |
| `AtlasExtent`, `AtlasRect` | A page size and an integer pixel rectangle `{x, y, w, h}`, top-left origin, half-open (`x <= px < x + w`). `right()`/`bottom()` are 64-bit. `contains` and `overlaps` are free functions (touching rectangles do not overlap). **The rectangle is the source of truth.** |
| `AtlasUv`, `uvFromRect` | Texture coordinates derived from a rectangle; stored nowhere (see below). |
| `RasterKey` | `{GlyphKey glyph, GlyphRasterKind kind, uint32 em_q6}`: what names one rasterized glyph. All integers, so `==`, `<=>` and `std::hash` never depend on float bits. `makeRasterKey(glyph, kind, em_pixels)` builds one. |
| `GlyphAtlasEntry` | `raster`, `rect` (the whole reserved area, padding included), `content` (the glyph's own pixels, inside `rect`), `page`, `bearing_x_px`/`bearing_y_px` (of `content`), `custom`. No advance: the advance is shaping/metrics data, not bitmap data. |
| `GlyphAtlas` | `kind` (one kind per atlas), `page_extent`, `pages` (owning `ImageData`, may be EMPTY), `entries`, `df`, `custom`, and `find(const RasterKey &) const -> const GlyphAtlasEntry *`. |
| `AtlasPackPolicy` | `padding_px`, `allow_rotate` (must be false), `page_extent`, `max_pages`. A type and a `validate` only. |
| `AtlasLimits`, `AtlasValidateOptions` | Explicit bounds (`max_pages` 64, `max_entries` 1048576, `max_page_dimension` 16384, `defaultAtlasLimits()`) and the validation options `{limits, check_overlap}`. |

`AtlasLimits` is a separate struct and not new members of `FontLimits`: `FontLimits` is a merged public type
describing faces, and adding members would change it for every font check. `AtlasValidateOptions` has no default
constructor: the cost of the overlap check is always the caller's decision.

### Kind and format

Kind and storage are separate, so the legal combinations are listed; `rasterKindAllows(kind, format, interpretation,
alpha)` and `validate` refuse everything else (`invalid_raster_kind`).

| Kind | `PixelFormat` | Interpretation | Alpha |
| --- | --- | --- | --- |
| `coverage` | `r8` | `linear` | `none` |
| `sdf`, `psdf` | `r8`, `r32f` | `linear` | `none` |
| `msdf` | `rgb8`, `rgba8`, `rgba32f` | `linear` | `none` |
| `mtsdf` | `rgba8`, `rgba32f` | `linear` | `none` |
| `color_bgra` | `rgba8`, bytes in memory order B, G, R, A | `srgb` or `linear` | `straight` or `premultiplied` |

`PixelFormat` has no BGRA enumerator, so for `color_bgra` the first component slot of `rgba8` holds blue and the
third holds red; the Asset-Graphics side maps the bytes to a BGRA format or swizzles. There is no `rgb32f` format, so
`msdf` in floats uses `rgba32f`. Fourteen combinations are legal in total.

The reference reading of a distance value for a signed distance `d` in bitmap pixels (positive inside) is
`v = clamp(edge_value + d / (2 * range_px), 0, 1)`; for edge 0.5 the field saturates at `+-range_px`. For an unsigned field `d`
is `|d|`. The library never evaluates it: it is the meaning a generator (#343) and a shader agree on.

### Atlas rectangles and UV

Positions are integers (`AtlasRect`); UV is derived by the pure function
`uvFromRect(rect, page_extent, inset_texels) -> Result<AtlasUv>`:

```text
u0 = (x + inset) / W        v0 = (y + inset) / H
u1 = (x + w - inset) / W    v1 = (y + h - inset) / H
```

W and H are the page size and `inset` is `inset_texels`. These are pixel EDGES: no half-texel offset unless the
caller passes one, and there is no default for `inset_texels` (0 is the exact rectangle; 0.5 keeps bilinear filtering
off the neighbour). `v` runs top to bottom, like `ImageData` rows, so `v = 0` is the first row. Numerators and the
division are evaluated in IEEE binary64 and each coordinate is rounded once to float (to nearest, ties to even): the
result is the same on every platform, with inset 0 a rectangle on the page border gives exactly 0 or 1, and a rectangle that fills the page gives
`{0, 0, 1, 1}`. Failures: a zero page dimension (`invalid_atlas_page`), an empty rectangle, one that reaches past the page or
an inset that empties it (`atlas_rect_out_of_bounds`), a negative or non-finite inset (`invalid_scale`). Padding: the sample
area of an entry is its `content`; `uvFromRect(entry.content, ...)` equals `uvFromRect(entry.rect, ..., padding)` when the
padding is uniform.

### RasterKey and em_q6

`em_q6` is the pixels-per-em in 26.6 fixed point: `quantizeEmPixels(em) = floor(em * 64 + 0.5)` (half up, evaluated
in binary64, where the product is exact). 16.0 is 1024, 12.5 is 800, and `16 + 1/128` (1024.5) rounds up to 1025. Two sizes
less than 1/64 px apart usually share a key. It fails with `invalid_scale` (not finite, not above 0, or below
1/128 so the result would be 0) and `size_overflow` (above 2^32 - 1, em of 2^26 or more). `dequantizeEmPixels(q6)` is `q6 / 64`
rounded once to float. For distance-field atlases `em_q6` is by convention the generation size, `df.em_pixels` quantized;
that is documented, not checked.

### Validation

`validate(const DistanceFieldInfo &)`, `validate(const GlyphBitmap &)`, `validate(const AtlasPackPolicy &, const
AtlasLimits &)` and `validate(const GlyphAtlas &, const AtlasValidateOptions &)` return `Result<void>`, report the
first violation with the field or entry index in the message, and never repair. The `ImageData` of a bitmap or a
page is checked by the existing `validate(ImageData)`; its error is reported as `invalid_bitmap` or `invalid_atlas_page` with the
underlying message and detail inside the text.

| `FontError` (added by this part, values 15 to 23, in this order) | Raised for |
| --- | --- |
| `invalid_raster_kind` | an unknown kind; kind x format x interpretation x alpha not in the table; an entry whose kind differs from its atlas |
| `missing_distance_field_info` | a distance-field kind without `df` (bitmap or atlas) |
| `invalid_distance_field_info` | `range_px`, `em_pixels` or `edge_value` out of range; `pad_px` with `2 * pad_px >= width` or `height`; `df` on a kind without a field |
| `invalid_bitmap` | an invalid image; more than one layer, mip level or depth |
| `atlas_rect_out_of_bounds` | an empty `rect` or `content`; `rect` past the page; `content` not inside `rect` |
| `atlas_rect_overlap` | two `rect`s of one page share a pixel (only with `check_overlap`) |
| `invalid_atlas_page` | a page extent of 0 or above the limit; an invalid, layered or mipped page image; a page whose extent or format differs from `page_extent` / page 0; an entry's `page` past the page count (without pixels: past `max_pages`); a policy whose padding fills the page or whose `max_pages` is 0 |
| `duplicate_atlas_entry` | two entries with the same `RasterKey` (the message names both) |
| `rotation_not_supported` | `AtlasPackPolicy::allow_rotate` is true |

The existing values are reused: `invalid_font_id` (an entry or bitmap font id of 0), `invalid_scale` (`em_q6` 0, a bad inset),
`invalid_custom_entry` (an empty or repeated key), `size_overflow` (bearing plus size past `int32`), `limit_exceeded`
(too many pages or entries). Order of checks for an atlas: kind, page extent, `df`, custom keys, page and entry counts, each page,
each entry in index order, duplicates, then (when requested) overlap.

**Overlap** is checked per page on the reserved `rect`s with a sweep line: events are sorted by left edge (ends before starts at
an equal x, because rectangles are half-open), and the rectangles crossing the sweep line are kept in an ordered set by top edge. While no overlap
has been found those rectangles are pairwise disjoint in y, so a new rectangle only needs to be compared with its two neighbours. That
is O(n log n) in time and O(n) in memory. It reports the first overlap the sweep meets (the later-starting entry and the earlier one it hits,
both by index), deterministically; this is not necessarily the lowest index pair. `AtlasValidateOptions::check_overlap` is a required
option: with it off, the other rules (bounds, duplicates, pages) are still checked.

### Ownership and threading

`GlyphBitmap`, `GlyphAtlas`, `GlyphAtlasEntry` and the rest are owning, copyable plain data: no pointer, no GPU type, no hidden
cache. `GlyphAtlas::pages` owns its pixels and may be empty, so a pack plan without pixels is legal. `find` returns a pointer to the stored
entry (nothing is copied), valid until the atlas is changed; it is a linear search, so an application with many lookups builds
its own `std::unordered_map<RasterKey, std::size_t>` with the provided hash. Const reads and `validate` are thread-safe; writing needs
external synchronization. See [ownership](ownership.md#cpu-only-asset-data).

### How other work plugs in

- **#343 (SDF/MSDF and packing)** produces `GlyphBitmap` values ([generator](#glyph-distance-fields-343): `sdf`, `psdf`, `msdf`, `mtsdf`) (any distance-field kind with its `DistanceFieldInfo`) and a packer reads
  an `AtlasPackPolicy` and returns a `GlyphAtlas`; it validates the result with `validate(GlyphAtlas)`. A packer needs no type change: pack
  results are `entries` with `rect`/`content`, backend facts go into `custom`. Rotation needs a new, append-only field later.
- **#344 (GPU glyph atlas)** uploads the `pages` (`ImageData`) as one array image (see [Glyph quads](asset_graphics_glyph.md)) and samples with
  `uvFromRect(entry.content, page_extent, inset)`. The `kind` and the `ImageData` format tell it the Vulkan format and the shader, `df` the shader constants.
- **#527 (rasterization and decoding)** returns `GlyphBitmap` values and checks them with `validate(GlyphBitmap)`.
- **#301 (shaping, [contract](#text-shaping-contract-301))** reports `GlyphKey` values; the renderer builds a `RasterKey` with `makeRasterKey(key, kind, em_pixels)` and calls
  `GlyphAtlas::find`.

### Not covered

The packing algorithm, SDF/MSDF generation (#343), rasterization and font decoding (#527), GPU upload and glyph quads (#344), and the shaper of #301 (only its [contract](#text-shaping-contract-301) exists). There
is no atlas index type, no eviction or growth policy, no rotation, and `validate` does not check that the padding of entries matches an `AtlasPackPolicy` (glyph packing, below, does: `checkPackResult`).

## Glyph atlas packing (#343)

`<terreate/asset/glyph_pack.hpp>` is the packing part of #343: it turns glyph sizes (or glyph bitmaps) into a `GlyphAtlas` of the
contract above. Like the contract it is CPU-only (no Vulkan, Graphics or third-party include), tested with hand-built values, and
needs only Core and Asset. Distance-field generation is a separate part (`glyph_field.hpp`); this header packs bitmaps of any
`GlyphRasterKind`. The new error category is `PackError` (`terreate.asset.glyph_pack`, values from 1, append-only); `FontError` is not extended.

### API

| Function | What it does |
| --- | --- |
| `makePackItems(bitmaps, rasters)` | Items (`RasterKey` + content size + bearings) of rasterized glyphs. A `GlyphBitmap` has no pixel size, so `rasters[i]` (which carries `em_q6`) names `bitmaps[i]`. |
| `planAtlas(items, options)` / `planAtlas(items, options, packer)` | A plan: entry positions, `pages` EMPTY (a legal atlas without pixels). Built-in algorithm or an `AtlasPackerView`. |
| `blitAtlas(plan, bitmaps, rasters, options)` | Writes the pixels of a plan: pages, content, gutter. |
| `packAtlas(bitmaps, rasters, options[, packer])` | `makePackItems` + `planAtlas` + `blitAtlas`. |
| `packShelf(items, options)` | The built-in shelf packer alone (no result check; `planAtlas` is the checked entry point). |
| `checkPackResult(atlas, items, options)` | The conformance check below, usable on its own. |

`PackOptions` is constructed with every value (no default policy, algorithm, fill or kind): `AtlasPackPolicy policy`, `AtlasLimits limits`,
`PackAlgorithm algorithm` (only `shelf`), `PadFill fill`, `GlyphRasterKind kind`, `std::optional<DistanceFieldInfo> df` (present exactly for
the distance-field kinds). `allow_rotate` must be false (`FontError::rotation_not_supported`); rotation is not implemented.

### Padding: two different things

- `AtlasPackPolicy::padding_px` is OUTSIDE padding BETWEEN glyphs. An entry's `rect` is its `content` grown by `padding_px` on all four sides:
  `rect.w = width + 2 * padding_px`, `content = {rect.x + padding_px, rect.y + padding_px, width, height}`. The content lies inside the rect;
  the ring between them is the gutter.
- `DistanceFieldInfo::pad_px` is padding INSIDE the bitmap's field: the border of the bitmap that holds field values outside the glyph box.
  It is part of the bitmap, so it is part of `content` and of `PackItem::width/height`.

They are independent: a distance-field atlas normally has both. Bearings are copied from the item or bitmap to the entry unchanged
(they are those of the bitmap including its own `pad_px` border).

### Algorithm and determinism

Shelf packing. Items are sorted by (content height descending, content width descending, `RasterKey` ascending). RasterKeys are unique, so
the order is total and **the atlas does not depend on the order of the input** (a duplicate key is `duplicate_item` before any
placement). Items are then placed in that order, FIRST FIT by page: for each page from 0, the topmost shelf whose height is at least the
item's rect height and which has room (items go left to right, so the leftmost free position); otherwise a new shelf below the last one,
if the page has the height; otherwise the next page. A new page is opened when the item fits no open page, up to `policy.max_pages`.
A shelf has the height of its first (tallest) item. `GlyphAtlas::entries` are ordered in PLACEMENT order, which is the sort order, not the
input order.

Failures are whole-call: no partial atlas. An item that cannot fit an empty page, with its padding, is `glyph_too_large` (checked for all
items, lowest input index first, before any placement); items that need more than `max_pages` pages are `atlas_full`. Both messages name the
item index in the input.

Complexity: n items, s shelves over all pages: O(n log n) for the sort, the duplicate check and the result check, plus O(n * s) for the
shelf search (s is bounded by `max_pages * page_height / smallest item rect height`). Nothing is allocated before the options, the entry
limit and the sizes are checked, all in 64-bit arithmetic.

### Pixels

`blitAtlas` produces one `ImageData` per page index the plan uses (`max(entry.page) + 1`; none for an empty plan), each of exactly
`policy.page_extent`, one 2D layer, one mip level, tightly packed, with the PixelFormat, interpretation and alpha of the bitmaps. **The last
page is not trimmed** (the contract says every page matches `page_extent`; a consumer that wants a smaller upload copies a sub-rectangle). The
background is ZERO (all bytes 0, which is 0.0 for the float formats). Bitmaps are copied row by row through their own subresource layout (a padded
row pitch is honoured, padding bytes are never copied). All bitmaps must agree in format, interpretation and alpha (`mixed_format`), in
`df` (`mixed_distance_field_info`, also against `options.df`; a `GlyphAtlas` has exactly one), and in kind with `options.kind` (`kind_mismatch`).
Memory is `pages * width * height * pixel size` with `pages = max(entry.page) + 1` (pages a custom packer skips are allocated too; an application that cares sets a small `max_pages`), bounded only by the limits (`max_pages`, `max_page_dimension`); allocation failure throws `std::bad_alloc`
like the rest of Asset, and size products that do not fit `std::size_t` are `size_overflow` before allocation.

`PadFill` is required, no default:

| Fill | Gutter (the ring of `rect` around `content`) |
| --- | --- |
| `zero` | stays 0. For an UNSIGNED distance field zero means "on the edge" and for a signed one "far outside", which can leak a halo into a neighbouring glyph with filtering. |
| `replicate_edge` | gutter pixel `(x, y)` takes the content pixel `(clamp(x, content.x, content.right - 1), clamp(y, content.y, content.bottom - 1))`: a side pixel copies the content pixel of its own row or column at that edge, and a CORNER gutter pixel (diagonal to the content) copies the content corner pixel. Recommended for distance fields. |

Example: content `[[10, 20], [30, 40]]`, padding 1, replicate_edge gives the 4x4 block `10 10 20 20 / 10 10 20 20 / 30 30 40 40 / 30 30 40 40`.

### Injecting a packer

`AtlasPackerView` is a non-owning, synchronous, type-erased view of a callable `Result<GlyphAtlas>(std::span<const PackItem>, const PackOptions &)`,
modelled on `ResourceResolverView` (bind an object lvalue; the target outlives the view; no allocation). The packer receives items and options that
already passed the input checks (valid, unique, each fits an empty page) in the caller's order and returns a plan. **Whatever packer produced the
atlas, `planAtlas` and `packAtlas` run `checkPackResult` before returning**, so an application packer cannot return an atlas that later fails
or corrupts a blit. The rule, reported as `invalid_pack_result` (the message names the entry or item; the failure of `validate` is wrapped, with its
FontError text inside the message, the same way `invalid_bitmap` wraps an image error): `kind`, `page_extent` and `df` equal the options'; `pages` empty;
the entries and items pair one to one by RasterKey; each entry's content size and bearings are the item's; `rect` is `content` grown by `padding_px`
(the padding conformance check); `page < policy.max_pages`; then `validate(atlas, {limits, check_overlap = true})`. The order of entries and `custom`
entries are not constrained. An unbound view is `packer_not_bound`; an exception of the packer is `packer_failed` (a `std::bad_alloc` propagates).
Failures of the delegated validators are the `FontError` they raise, unchanged (`validate(policy)`: `rotation_not_supported`, `invalid_atlas_page`,
`limit_exceeded`; `validate(DistanceFieldInfo)`; `validate(GlyphBitmap)`).

### PackError

| Value | Raised for |
| --- | --- |
| `atlas_full` (1) | more than `policy.max_pages` pages needed |
| `glyph_too_large` (2) | an item with padding does not fit an empty page |
| `mixed_format` (3) | bitmaps differ in format, interpretation or alpha |
| `mixed_distance_field_info` (4) | bitmaps differ in `df`, or from `options.df` |
| `invalid_option` (5) | an unknown enumerator; `df` missing for a distance-field kind or present for another |
| `invalid_pack_item` (6) | font 0, `em_q6` 0, a size of 0, a bearing plus size past int32; a bitmap that does not match its plan entry or raster key |
| `duplicate_item` (7) | two items with one RasterKey (names both indices) |
| `invalid_pack_result` (8) | a non-conforming atlas from a packer (see above) |
| `kind_mismatch` (9) | an item or bitmap whose kind differs from `options.kind` or from its raster key |
| `limit_exceeded` (10) | more items than `limits.max_entries` |
| `invalid_plan` (11) | a plan given to `blitAtlas` that has pixels, does not conform, or does not pair with the bitmaps |
| `packer_not_bound` (12), `packer_failed` (13), `size_overflow` (14) | an unbound view; an exception of the packer; a size that does not fit `std::size_t` |

### Ownership and threading

`PackItem`, `PackOptions` and the atlas are owning plain data. `AtlasPackerView` is the only borrowed type: the bound target must outlive it.
All functions are pure (no global state); const inputs may be shared between threads, one call is single-threaded. See
[ownership](ownership.md#cpu-only-asset-data).

### How other work plugs in

- **#344 (GPU glyph atlas)** takes a `GlyphAtlas` with pages (`packAtlas`) or builds one from a plan and its own bitmaps (`planAtlas` then `blitAtlas`),
  uploads the pages and samples with `uvFromRect(entry.content, page_extent, inset)` (implemented, and drawn by `examples/text`: [Glyph quads](asset_graphics_glyph.md)). A page is never trimmed, so its size is `page_extent`.
- The distance-field generator (`glyph_field.hpp`) produces `GlyphBitmap` values with a `DistanceFieldInfo`; `makePackItems` + `packAtlas` consume them.
  Use `PadFill::replicate_edge` for distance fields.

### Not covered

Skyline and max-rects packing (a later `PackAlgorithm` value or an `AtlasPackerView`), rotation, incremental packing, glyph eviction or atlas growth (the
packer is a one-shot function: adding a glyph later means packing again), page trimming, GPU upload, any rasterization or SDF generation, and a
memory budget beyond the `AtlasLimits` bounds.

## Glyph outline contract (#527)

`<terreate/asset/glyph_outline.hpp>` is the Asset part of #527: what the vector outline of one glyph looks like in memory. It is the
append-only addition that the font contracts announced. Like `font.hpp` it is CPU-only (no Vulkan, Graphics or third-party
include), tested with hand-built outlines, and reports failures as `FontError` (category `terreate.asset.font`, two values appended).
The decoder that fills it (a FreeType adapter) and the generator that consumes it (SDF/MSDF, #343) are separate work; neither the
header nor its consumers need FreeType.

### Types

| Type | What it is |
| --- | --- |
| `OutlinePoint` | `int32_t x, y` in font units of the face, **y DOWN**, the space of `GlyphMetrics`. |
| `OutlineSegmentKind`, `OutlineSegment` | `line`, `quadratic`, `cubic`; one fixed record `{kind, c1, c2, end}` that starts at the previous `end`. A line uses `end`; a quadratic `c1`, `end`; a cubic `c1`, `c2`, `end`. Unused points must be `{0, 0}`, so each curve has one representation and `==` compares by meaning. |
| `OutlineContour` | `start`, a non-empty `segments` vector and `closed`. A closed contour ends with an **implicit** straight line from the last `end` back to `start`: it is not stored, and is absent when the last `end` already equals `start`. An open contour encloses nothing (font files produce none). |
| `OutlineFillRule` | `non_zero` (TrueType, CFF) or `even_odd`. The planned adapter does not produce `even_odd`; the enumerator exists for sources that need it. |
| `GlyphOutline` | `glyph` (a `GlyphId`), `contours` (may be empty: a glyph with an outline but no ink), `fill_rule`, `custom`. Owning, copyable, `==`. |
| `OutlineLimits` | `max_contours`, `max_points` (every contour's `start` plus each control and end point: line 1, quadratic 2, cubic 3). No member defaults: a value-initialized `OutlineLimits` is all zero; `defaultOutlineLimits()` returns 1024 contours and 65536 points. |
| `OutlineBox` | `{x, y, width, height}` in the `GlyphMetrics` layout (top-left corner, y down, size not negative). |

### Coordinates and direction

Coordinates are font units with y down: the baseline is `y = 0` and a point above it is negative, so the top of a glyph box in
`GlyphMetrics` is `bearing_y = -top` of the font file and a point's `y` is minus its font-file `y`. A font file stores y UP, so an
adapter negates `y` and keeps the order of points and contours. **The flip reverses the direction of every contour.**

Direction is stated through the signed area `S = sum(x[i] * y[i+1] - x[i+1] * y[i])` of the raw numbers (closing line included).
`S > 0` is counter-clockwise in a y-up plane, and the opposite in this y-down space.

| Source | In the font file (y up) | In this contract (y down) |
| --- | --- | --- |
| TrueType, `non_zero` | outer clockwise (`S < 0`), holes counter-clockwise | outer `S > 0`, holes `S < 0` |
| CFF / PostScript, `non_zero` | outer counter-clockwise (`S > 0`), holes clockwise | outer `S < 0`, holes `S > 0` (measured, #534: the FreeType Adapter on a programmatic OpenType/CFF font) |

On a screen whose y axis points down the picture is the same as the font file in a y-up plane: a TrueType outer contour reads clockwise, a CFF outer contour counter-clockwise. `S` is taken over the polygon through `start` and every control and end point (closing line included): exact for lines, a control-polygon estimate for curves whose sign matches the true direction for ordinary glyph contours (flatten first when a guarantee is needed). `validate` does **not** check direction: a
source may be either, and `even_odd` does not depend on it. A consumer that needs one direction (the MSDF generator needs a
consistent one) reads `fill_rule` and the signed area and normalizes by reversing contours itself; the contract is what lets it do so
without knowing which font format the outline came from.

### Validation

`validate(const GlyphOutline &, const OutlineLimits &, const FontFace &)` follows `validate(GlyphMetrics, FontFace)`: the face is
the one the glyph belongs to (it should itself be valid), the limits are explicit, the first violation is reported with the contour and
segment index in the message, nothing is repaired. Order: glyph below `glyph_count`; `fill_rule` an enumerator; contour count; then
each contour in order (at least one segment, `start` and every used point within `outline_coordinate_limit` = 2^29, `kind` an
enumerator, unused points `{0, 0}`, the running point count); then the custom keys.

| `FontError` (appended: values 24, 25) | Raised for |
| --- | --- |
| `glyph_out_of_range` (existing) | `glyph` not below `glyph_count` |
| `invalid_outline` | an empty contour, an unknown kind or fill rule, a nonzero unused point, a coordinate beyond +-2^29 |
| `outline_limit_exceeded` | more contours than `max_contours`, or a running point total above `max_points` |
| `invalid_custom_entry` (existing) | an empty or repeated `custom` key |

The bound 2^29 is the exact range of `fontUnitsToPixels`; it also keeps the difference of two coordinates (a box width) within
`int32_t` and a sum of two coordinates too, so a consumer's integer arithmetic on a few points cannot overflow. Real fonts use a few
thousand units. The relation of an outline to its `GlyphMetrics` (box, `has_outline`) is not checked.

`outlineControlBox(outline)` returns the integer box of all start, control and end points. It is **conservative**: a Bezier curve lies
inside the hull of its control points, so the box contains the whole outline, equals the exact ink box when there are only lines, and is
larger when a control point lies outside the curve's extent (a rasterizer's exact box lies inside it). It uses no floating point and no
curve math. It does not validate; an outline without a point is `invalid_outline` and a width or height beyond 32 bits is `size_overflow`.

### Ownership and threading

`GlyphOutline` and its parts are owning, copyable plain data: vectors of values, no pointer, no backend object, no reference to the font
bytes. Const reads and `validate` are thread-safe; writing needs external synchronization. See [ownership](ownership.md#cpu-only-asset-data).

### How other work plugs in

- **Decoder adapter (#527)**: the [FreeType Adapter](asset_freetype.md#outlines) fills it with `FontRasterizer::outline(GlyphId,
  OutlineOptions)`. FreeType's outline tags (on-curve, conic off-curve, cubic off-curve) become `line`, `quadratic` and `cubic` segments
  (implied midpoints between consecutive off-curve points, FreeType's start-point rule), `y` is negated, `fill_rule` is `non_zero`, and
  `GlyphMetrics::has_outline` says whether an outline exists (`outline` fails with `unsupported_glyph` otherwise). It validates what it builds with
  `validate` and the caller gives the `OutlineLimits` explicitly; FreeType stays private to the adapter. Measured on its TrueType
  fixture: outer `S > 0`, holes `S < 0`; on its OpenType/CFF fixture (#534): cubic segments with the exact control points, outer `S < 0`, holes `S > 0`.
- **Distance-field generator (#343, [below](#glyph-distance-fields-343))**: `generateGlyphField` takes a `GlyphOutline` and the face's `FontUnits` and produces a
  `GlyphBitmap` (`sdf`, `psdf`, `msdf`, `mtsdf`; the pseudo-distance kinds read the direction convention only as a fallback, see below); it needs no FreeType. Its tests use hand-built outlines.

### Not covered

Font decoding and rasterization, the generator, the direction check or normalization, curve flattening, exact curve extrema, hole detection,
a relation check against `GlyphMetrics`, hinting, and color or variable-font layers. Adding any of them needs a new, append-only member.

## Glyph distance fields (#343)

`<terreate/asset/glyph_field.hpp>` turns a `GlyphOutline` into a distance-field `GlyphBitmap` on the CPU. Part 1 of #343 is the
request/result contract, the foundation (flattening, extent, sampling, limits, overlap detection) and the true single-channel
field (`GlyphRasterKind::sdf`); part 3a adds the pseudo-distance field `psdf` and the multi-channel fields `msdf` and `mtsdf`
([below](#pseudo-distance-and-multi-channel-fields-part-3a)), and part 3b the error corrections `sign_fallback` and `interpolation_clash`
([below](#error-correction-part-3b)). It is CPU-only and dependency free: no Vulkan, Graphics, FreeType or msdfgen include, and a consumer of
Asset alone needs nothing else.

### Why this is inside Asset, not an adapter

#343 was written as "an optional SDF/MSDF backend adapter". It is re-scoped: the generator is a stateless function **inside Asset**,
because the contract (outline in, `GlyphBitmap` out) is already CPU-only data, the arithmetic is small enough to be written once with
a documented, bit-reproducible evaluation order, and no third-party code is needed to test it. A future msdfgen adapter may reuse the
same `FieldRequest` and `FieldResult` types (its own `FieldBackendOption` names are the escape hatch). The atlas packer is
separate ([part 2](#glyph-atlas-packing-343)); error correction of the multi-channel fields is part 3b ([below](#error-correction-part-3b)).

### API

`generateGlyphField(const FieldRequest &) -> Result<FieldResult>` is a free function: no state, no allocation outside the call,
thread-safe. Every policy member of `FieldRequest` is explicit; a value-initialized request is rejected (`invalid_option`) because
every member has an invalid default where one exists (a null pointer, NaN, 0, an enumerator value 0, zero limits). `is_signed` and
`pad_px` have no invalid state, so use designated initializers.

| Member | Meaning |
| --- | --- |
| `outline` | borrowed `const GlyphOutline *`; not null |
| `units` | the face's `FontUnits`; only `units_per_em` is used (the box comes from the outline, so no `GlyphMetrics` is needed) |
| `key` | the `GlyphKey` of the bitmap; font not 0, `glyph` equal to `outline->glyph` |
| `kind` | `sdf`, `psdf`, `msdf` or `mtsdf`; `coverage` and `color_bgra` are `invalid_option` |
| `em_pixels` | quantized with `quantizeEmPixels`; the effective size is `em_q6 / 64` |
| `range_px`, `edge_value`, `is_signed`, `pad_px` | the `DistanceFieldInfo` of the result |
| `format` | `r8` or `r32f` for `sdf`/`psdf`, `rgb8`, `rgba8` or `rgba32f` for `msdf`, `rgba8` or `rgba32f` for `mtsdf` (checked with `rasterKindAllows`; else `format_not_allowed`) |
| `flatten_tolerance_px` | the largest distance between a curve and its polyline, in output pixels |
| `contour_direction` | `outer_area_positive`, `outer_area_negative` or `from_largest_contour`; the enumerators start at 1 so that an unset value is rejected |
| `overlap_policy` | `reject` or `accept_artifacts` (also from 1) |
| `limits` | `FieldLimits`; no member default, `defaultFieldLimits()` is explicit |
| `backend_options` | `span<const FieldBackendOption>` of name/value pairs. The built-in generator defines none: any entry is `unknown_option` (never ignored) |
| `corner_turn_rad` | (part 3a, appended) the corner threshold, a TURN angle in radians; 0 for `sdf`, in `(0, pi/2]` for the other kinds |
| `edge_coloring` | (appended) `EdgeColoring::simple` for `msdf`/`mtsdf`, 0 (not applicable) for `sdf`/`psdf` |
| `edge_color_seed` | (appended) any value for `msdf`/`mtsdf`, 0 for `sdf`/`psdf` |
| `error_correction` | (appended) `ErrorCorrection::none`, `sign_fallback` or `interpolation_clash` for `msdf`/`mtsdf` (part 3b), 0 for `sdf`/`psdf` |

`FieldResult::bitmap` is a `std::optional<GlyphBitmap>`: `std::nullopt` for a glyph without ink (no contours, or a control box of zero
width or height), like `FontRasterizer::rasterize`. The bitmap is a valid `GlyphBitmap` (`validate` succeeds): one layer, one mip level,
linear, no alpha, `df` filled from the request with `df.em_pixels` the effective size. `FieldResult::effective` reports the backend
(`"terreate.asset.reference"`, version 1: the version changes when output bytes may change), `em_q6` and the effective em, the
requested flatten tolerance and the guaranteed `flatten_error_bound_px` with `curves_capped`, the contour direction actually used
(absent when no contour was examined), `overlap_detected`, `segments_flattened` and `work`; for the run kinds also `corner_sin2`, `corners`, `runs`, `teardrops`, `contour_sign_fallbacks` and the three `texels_*` counters of the corrections (0 unless a correction ran).

### Units, extent and placement

A font unit becomes `x * em / units_per_em` pixels (`em = em_q6 / 64`), a multiplication and a division in binary64. The y axis stays
DOWN. The bitmap covers the control box of the outline in pixels, grown by `pad_px` on all four sides and rounded outward: its left edge is
`floor(min x) - pad_px`, its top `floor(min y) - pad_px`, its right and bottom `ceil(max) + pad_px`. `bearing_x_px` and `bearing_y_px` are
exactly the left and top (the `GlyphBitmap` contract: the padded bitmap, y down), which is, up to the 1/64 px rounding FreeType applies before rounding outward, the placement of a FreeType coverage
bitmap (`bitmap_left`, `-bitmap_top`) grown by the padding; a test compares the two for the fixture glyphs A and D. Pixel `(c, r)` is
sampled at its centre `(left + c + 0.5, top + r + 0.5)`.

### Value mapping

The reading of `DistanceFieldInfo`, applied exactly:

```
s = +d inside, -d outside      (is_signed)        s = d   (unsigned)
v = clamp(edge_value + s / (2 * range_px), 0, 1)
r8:   floor(v * 255 + 0.5)          r32f:  v rounded once from binary64 to float
```

`d` is the distance in bitmap pixels from the sample point to the nearest flattened segment. With `edge_value` 0.5 the stored value
saturates at `s = +-range_px`; for another `edge_value` the value reaches 0 and 1 at `s = -2 * range_px * edge_value` and
`2 * range_px * (1 - edge_value)`. An unsigned field uses `|d|` with the same formula, so an unsigned field with `edge_value` 0 rises from
0 at the outline and saturates at `2 * range_px`: that is the contract's formula in `DistanceFieldInfo`, not a choice of the generator.

### Algorithm

1. **Flatten** (binary64, `+ - * / sqrt floor ceil` only, in the written order). Lines stay. A quadratic with control points `P0, P1, P2` gets
   `n = ceil(sqrt(|P0 - 2 P1 + P2| / (4 tol)))` chords, a cubic `n = ceil(sqrt(3 M / (4 tol)))` with `M` the larger of
   `|P0 - 2 P1 + P2|` and `|P1 - 2 P2 + P3|` (at least 1, at most `max_segments_per_curve`). The chord error of uniform parameters is at most
   `h^2 / 8` times the maximum second derivative (`|B''| = 2 |D|` for a quadratic, at most `6 M` for a cubic), so these `n` keep every curve within
   `tol` of its polyline; the points are the Bernstein polynomial at `t = i / n`. A curve that hits the cap is flattened with the cap and
   `flatten_error_bound_px` reports the looser bound and `curves_capped` how many curves. The distance function is 1-Lipschitz, so
   the field differs from the field of the true outline by at most `tol` in distance; the sign can differ only within `tol` of the outline.
   Closed contours get their implicit closing line. An open contour is `invalid_outline`. Zero-length chords are dropped.
2. **Distance**: the smallest point-segment distance over all segments, ties broken by (contour index, segment index) (the first wins).
   Inside a segment's slab the squared distance is `cross^2 / length^2`, so pixel-aligned axis-parallel geometry gives exact values.
3. **Sign**: the winding number (`non_zero`) or the crossing parity (`even_odd`) of the flattened polygon at the sample point, using the
   outline's `fill_rule`. It does not depend on the direction of contours: reversing every contour gives the same field. A hole is a contour
   running against its outer contour under `non_zero`; two contours with the same direction fill the inner area (winding 2).
4. **Direction**: `contour_direction` is validated and recorded in `FieldEffective`; `from_largest_contour` reads the sign of the signed area of
   the flattened contour of the largest absolute area (the lowest index on a tie) and fails with `invalid_outline` if no contour has area.
   The `sdf` kind does not use it; the pseudo-distance kinds use it only as the fallback of the per-contour probe (see above).
5. **Overlap**: every pair of flattened segments of different contours, and every non-neighbouring pair of one contour (a contour
   that crosses itself), is tested with a deterministic orientation predicate (bounding box first); touching counts. The first hit sets
   `overlap_detected`. `reject` fails with `overlap_detected`; `accept_artifacts` continues. **What the field means under overlap**: the sign is
   right everywhere (the winding number or parity), and the distance outside the union of the shapes is exact, but inside an overlap the
   distance is to the nearest flattened segment including interior ones, so under `non_zero` the magnitude is an underestimate (under `even_odd` every segment is a true boundary, so it is exact; the sign and the
   saturated values are right). The overlap test is O(n^2) pair tests bounded by `max_work` (a pair test costs more than a distance evaluation, so the time bound is about twice `max_work` evaluations), and two neighbouring chords that fold back onto each other (a cusp) are not tested. The name `accept_artifacts` is that.

### Pseudo-distance and multi-channel fields (part 3a)

In plain terms. The true distance field (`sdf`) rounds off a sharp corner: the stored distance to a convex corner is the distance to
the corner point, so the reconstructed outline (the 0.5 level of a bilinear texture sample) bends away from the corner. A
**pseudo-distance** field (`psdf`) measures, for a point whose nearest point on the outline is the end of a straight or curved piece,
the distance to the *tangent line* there instead (the signed distance to the extension of the piece). Its zero level keeps the corner
sharp. `msdf` stores three such values, one per colour channel, so that at a corner the median of the three still points at a sharp
corner; `mtsdf` adds the true `sdf` value in alpha. All four kinds share the extent, the placement, the value mapping and the flattened
outline of the true field; only what is stored differs.

**Terms.** A *chord* is a flattened line piece (the existing `Seg`); a *segment* is an original outline line, quadratic or cubic; a *run*
(the colour unit, msdfgen's "spline") is a continuous sequence of segments between two corners. Colour is per run, never per chord or
segment, so a flattened curve's joints cannot create false corners.

**Corners** (per contour, from the ORIGINAL integer control points, exact in int64, never from chords):

1. The edge list is the contour's segments in order, plus the implicit closing line when the last end differs from the start; zero-length
   segments are dropped (so a repeated vertex or an explicit closing point adds no edge).
2. Tangents: a line has `end - from` at both ends; a quadratic starts with `c1 - p0` (`end - p0` if that is zero) and ends with `end - c1`
   (`end - p0` if zero); a cubic starts with the first non-zero of `c1 - p0`, `c2 - p0`, `end - p0` and ends with the first non-zero of
   `end - c2`, `end - c1`, `end - p0`.
3. The joint of two adjacent edges (cyclic) with the end tangent `a` of the first and the start tangent `b` of the second is a corner iff
   `dot(a, b) <= 0` (a turn of 90 degrees or more) **or** `cross(a, b)^2 > S2 * |a|^2 * |b|^2`, with dot and cross in int64 (every component
   is at most 2^30, so the products fit 2^61), the three products in binary64, and `S2 = sin^2(corner_turn_rad)` computed once with the
   repository's series `sinPi(t / pi)` (no libm; reported as `FieldEffective::corner_sin2`). `corner_turn_rad` is a **turn** angle (0 =
   straight on); msdfgen's `angleThreshold` of 3.0 rad is an interior angle, a turn of `pi - 3.0 = 0.1416` rad.
4. Runs are cut at corners. A contour with no corner is one closed white run (all three channels, no extension, so `msdf` equals `sdf` there).
   Per run the generator keeps the chord range, the colour, whether each end is a corner (the pseudo-distance may extend there), the unit
   tangents at the two ends (scaled to pixels and normalised with `sqrt`) and the side factor of the contour.

**Colouring** (`EdgeColoring::simple`). Colours are sets of channels (R = 1, G = 2, B = 4): cyan = G+B, magenta = R+B, yellow = R+G, so the
union of any two *different* colours covers red, green and blue. The random choice is SplitMix64 on `uint64` (wrap-around arithmetic, no
`rand()`): `h0 = splitmix(seed ^ (contour_index * 0x9E3779B97F4A7C15))`, then `h = splitmix(h)` per run. With `m` runs counted from the first
corner (the run after the first corner of the contour, in outline order), `colour_0 = palette[h0 % 3]`; for `k = 1 .. m-1` the candidates are the
palette without `colour_(k-1)` (and, for the last run when `m >= 3`, also without `colour_0`) and `colour_k = candidates[h_k % count]`. Adjacent
runs, the last and the first included, therefore always differ; two corners give two different colours. Special case, a **teardrop** (exactly one
corner): its single run is split into three at the chords `k` with `floor(3 k / m) = 0, 1, 2` (`m` chords; when the contour has fewer than 3
chords every chord is first subdivided in thirds) with the colours `[X, white, Y]`, `X != Y` from the same seed rule; the two artificial joints
are extension points that take the direction of the chord of their own part next to the joint. A contour of one segment is two edges (the line and
its closing line, two 180 degree corners); zero-area degenerate contours are outside the guarantee (they are counted, they do not crash).
Not implemented: ink traps and distance-based colouring (a later enumerator would add it). `simple` cannot prevent two distant runs with the
same colour from clashing, as in a thin stem (the two sides of a stem narrower than about a pixel).

**Per pixel.** For the pixel centre `p` one pass over the chords updates the true squared distance, the winding number and crossing count
(as for `sdf`) and, for every run, its nearest chord: the smaller squared distance, and at an equal squared distance the larger perpendicular
distance (`cross^2 / len2`, compared without a division), then the earlier chord. The nearest point is classified by
`along = dx*ex + dy*ey` as the chord's start vertex (`along <= 0`), end vertex (`along >= len2`) or an interior point.

- The run's *true signed distance* is `sigma_c * (cross >= 0 ? +1 : -1) * sqrt(d2)`.
- *Pseudo replacement*: when the nearest point is the start vertex of the run's FIRST chord (the end vertex of the LAST chord) and that end is a
  corner (or an artificial teardrop joint), and `p` lies behind the tangent (`(p - a) . u_start < 0`, `(p - b) . u_end > 0`), the run's value is
  `sigma_c * cross2(u, w)` with `w = p - vertex` and `cross2(u, w) = u.x*w.y - u.y*w.x` (the same orientation as `cross`). No guard
  `|pseudo| <= |true|` is needed: `u` is a unit vector and the nearest point is the vertex, so `|cross2(u, w)| <= |w| = d`.
- *Channel `k`*: among the runs whose colour contains `k`, the nearest run by the rule above (true squared distance, then larger perpendicular
  distance, then the earlier run in (contour, run) order) gives the value. The perpendicular tie-break matters at a vertex shared by two runs:
  there both runs have the same true distance in the whole normal cone, and at an acute corner the point can be on the *inner* side of one
  run's line; the more perpendicular run is then always the outer-side one (the difference of the two magnitudes is `(alpha + beta)(1 - |c|)`
  for the normal-cone coordinates `alpha, beta` and `c = n1 . n2`), which is msdfgen's orthogonality rule. Measured without it (ties to the
  earlier run): a 6% wrong-sign region far from an acute triangle's vertex.
- `psdf` is the value of the globally nearest run (one value, no colour); `msdf` is R, G, B as above; `mtsdf` is R, G, B plus A = the `sdf`
  signed value (winding or parity sign, not the run's local sign). Because every colour has two or three channels, the median of an `msdf`
  pixel is always the `psdf` value (the nearest run wins its own channels); a test asserts it at every pixel.

**Which side is material (`sigma_c`).** The sign of a run is set per contour by a fill-rule *probe*: take `q`, the midpoint of the contour's first
chord; `W_o` is the winding number (non_zero) or the crossing parity (even_odd) at `q` of all OTHER contours; if the contour's signed area is
positive, the cross-positive (left) side is inside it, so the left value is `W_o + 1` and the right `W_o`; for a negative area the inside is the right
side: left `W_o`, right `W_o - 1`. The material test is `w != 0` (non_zero) or `w` odd (even_odd). Material only on the left gives `sigma_c = +1`,
only on the right `-1`. When both or neither side is material (an overlap, or a contour without area) the declared `ContourDirection` decides
(`outer_area_positive` = +1, `outer_area_negative` = -1, `from_largest_contour` resolved to the direction of the largest contour, an error
`invalid_outline` if no contour has area) and `contour_sign_fallbacks` counts the contour. Consequence: **when the probe answers, the declared
direction does not change the bytes** (CFF and TrueType conventions of the same shape, a wrong declaration, even_odd, all give the same output); it
matters only for an ambiguous overlap accepted with `accept_artifacts`. No contour is reversed (the request is const); the generator multiplies by
`sigma_c`. The true `sdf` sign and the `mtsdf` alpha never depend on the direction. The probe assumes a simple contour: a contour that crosses itself
is an overlap and its `sigma_c` can be wrong under `accept_artifacts`.

**Overlap.** `OverlapPolicy::reject` stays the recommended choice. With `accept_artifacts` the alpha (true `sdf`) sign is right, but RGB can show
false lines inside a union under `non_zero` (an interior contour edge is a boundary for the colours). There is no median replacement; a later
error correction (part 3b) replaces by the true `sdf`, never by a median ([below](#error-correction-part-3b)).

**Quantisation.** `psdf` uses the same direct path as `sdf` (`r8`: `floor(v * 255 + 0.5)` of the binary64 value, `r32f`: one rounding). `msdf`
and `mtsdf` compute a float working surface (`v` rounded once to float) and the 8-bit formats are quantised from that float, so `rgba8` equals the
quantised `rgba32f`; this may differ by one step from the direct path of `sdf`/`psdf` at a rounding boundary. `msdf` in `rgba8`/`rgba32f` has alpha
255 / 1.0 (`AlphaMode::none`); `rgb8` is three tightly packed bytes per pixel. The working surface is 16 bytes per pixel (64 MB at the 4,194,304
pixel default limit); the corrections of part 3b work on it.

**Work and limits.** `work = pixels * segments * w` with `w = 1` for `sdf` and `2` for `psdf`, `msdf`, `mtsdf` (a pixel also tracks the nearest
chord of every run), bounded by `max_work` with the segments bounded from above (the run kinds also reserve 4 chords per contour for the teardrop
subdivision); the second bound is the segment pairs of the overlap check plus, for the run kinds, `contours * segments` of the sign probe.
`FieldEffective::work` reports `pixels * segments * w` of the segments actually flattened. `FieldLimits` gained no member.

**Validation.** `sdf`: `corner_turn_rad`, `edge_coloring`, `edge_color_seed` and `error_correction` must be 0. `psdf`: turn in `(0, pi/2]`,
the others 0, `is_signed` true. `msdf`/`mtsdf`: turn in `(0, pi/2]`, `edge_coloring == simple`, any seed, `error_correction` one of the three enumerators (any other value, 0 included, is `invalid_option`), `is_signed`
true. Every violation is `invalid_option` and the message names the member. `unsupported_kind` stays in `FieldError` but the built-in generator
never returns it.

**Known limits.** `simple` colouring cannot avoid distant same-colour clashes; overlapping contours under `non_zero` give false lines in RGB;
zero-area contours are outside the guarantee; the probe assumes simple contours; and `ErrorCorrection::none` is an explicit choice, not a quality
guarantee: interpolation speckles (a texel whose bilinear neighbours disagree on the nearest run) can occur. The corrections of
[part 3b](#error-correction-part-3b) reduce them; they do not remove every one.

### Error correction (part 3b)

In plain terms. A multi-channel field is good at every texel centre, but a shader samples *between* texels, where the three channels are
interpolated separately and the median can be wrong even though both texels are fine (a speckle or a false line). A correction finds such
places and replaces the colour channels of the texels involved by the **true** signed distance of the texel (all three channels get the same
value, so there the field degrades to a plain `sdf`: the corner is rounded, the speckle is gone). The replacement is always the true value
(`mtsdf` alpha, the `sdf` of the same request), never a median of the channels.

`FieldRequest::error_correction` for `msdf` and `mtsdf` (any other value is `invalid_option`; `psdf` and `sdf` keep requiring 0):

| value | does |
| --- | --- |
| `none` | nothing; every byte is as in part 3a. Explicit, not a quality promise |
| `sign_fallback` | the sign step below |
| `interpolation_clash` | the sign step, then the clash step with protection |

The correction runs on the float working surface between the fill and the packing, so `rgb8`, `rgba8` and `rgba32f` get the same corrected
values (the 8-bit formats are quantised afterwards). The alpha of `mtsdf` is never changed. The generator keeps next to the surface, for the
correcting modes only, the true mapped value of every texel as a float (the value the alpha holds, rounded once) and one flag byte (the true
inside by winding number or parity, protected, in a clash): **5 more bytes per pixel, 21 in total** (about 88 MB at the 4,194,304 pixel
default limit) instead of 16; nothing is re-scanned.

**Sign step (`sign_fallback`, also the first step of `interpolation_clash`).** A texel is inside when `median(R, G, B) > edge_value`. Where that
disagrees with the true inside (the winding number or crossing parity of the sample, the same sign as the true `sdf`) and the true value can
express the true side (`true_value > edge_value` exactly when the texel is truly inside), the three channels become the true value. The second
condition only skips replacements that would change nothing: a true value that rounds to `edge_value` (a centre exactly on the outline), or an
`edge_value` of 0 or 1, cannot say "inside". Texels are independent. Counter `texels_sign_corrected`.

**Clash step (`interpolation_clash`).** For every horizontally and vertically adjacent texel pair `A -> B` (computed on the surface after
the sign step) the bilinear interpolation along the pair gives `x_k(t) = a_k + (b_k - a_k) t` per channel and the median
`m(t)` is piecewise linear in `t`. It can only bend where two channels are equal, at `t_ij = (a_i - a_j) / ((a_i - a_j) - (b_i - b_j))` for the
channel pairs `(i, j)` with `0 < t_ij < 1` (a zero denominator means parallel: no kink; at most three points). The test evaluates
`u(t) = m(t) - edge_value` at `t = 0`, the kinks in ascending order and `t = 1` with exact arithmetic (`+ - * /` and comparisons in
binary64; `u > 0` is "+", else "-"); the pair is a **clash** when the number of sign changes along the sequence is larger than the allowance,
**0** when the signs of `u(0)` and `u(1)` are equal and **1** when they differ. Both texels of a clashing pair are marked. Detection reads only
the surface as it was before this step (marks go to the flag byte); then ONE pass replaces every marked texel that is not protected and does not
already hold the true value in all three channels. Counter `texels_clash_corrected` (texels that changed).

**Protection.** The sharp corner of a multi-channel field IS a region where the median bends, so a clash test alone would undo it. Every *run
seam* (the point where the colour changes between consecutive runs of a contour: the start vertex of every run of a contour with two or more
runs, teardrop joints included) protects the texels around it: in texel space (the centre of texel `(c, r)` is at `(c, r)`, so the seam is at
`(px - left - 0.5, py - top - 0.5)`), with `l = floor(x)`, `t = floor(y)`, the **4 x 4** texels `l - 1 .. l + 2` by `t - 1 .. t + 2` that are inside
the bitmap. `texels_protected` is the number of distinct protected texels. Rules:

- A protected texel is **never replaced by the clash step**, whichever texel of the pair it is; the unprotected texel of the same pair is still
  replaced.
- **The sign step is not blocked by protection.** A protected texel whose median sign disagrees with the true side genuinely has the wrong side
  (at a convex corner the median is right), so it takes the true value; a protected texel with the right sign is left alone. Both directions are
  tested (the overlap case below has protected texels with a false sign).
- The reach is 4 x 4, not the 2 x 2 that is the minimum: at the acute vertex of a triangle the legitimate bump of the median that makes the corner
  sharp reaches the next texel, and with 2 x 2 the clash step replaced it (measured on the 4x reconstruction test: 3 mismatching samples became 12
  and the farthest mismatch went from 0 to 0.31 px, the plain `sdf` rounding). With 4 x 4 the triangle is identical to `none`. One constant in
  the source (`protect_reach`).

**Work.** `pixels * 4` is added to the work when a correction is enabled (the planes and the pair checks): the bound is
`pixels * (segments * 2 + 4) <= max_work`, checked before anything is allocated, and `FieldEffective::work` reports `pixels * segments * 2 +
pixels * 4`. The memory above is not in `max_work`; `max_bitmap_pixels` bounds it.

**Overlap.** With `accept_artifacts` and `non_zero` unions the sign step replaces the texel centres whose RGB sign disagrees with the winding
(the false interior lines at the centres), which the test shows on two overlapping rectangles (30 false signs before, none after, and the 4x
reconstruction of the field goes from 466 mismatching samples up to 1.9 px from the outline to 2 samples within 0.125 px). Between texels nothing
is guaranteed; `OverlapPolicy::reject` stays the recommended policy.

**Measured cost.** A feature thinner than a texel (the test's sliver, a triangle 1 to 2 px thick at its end) is reconstructed well by the plain
`msdf`; its interpolation looks like a clash, and the replacement by the true value, which cannot hold such a feature, loses some of it (82 of
12288 samples differ, at most 0.35 px from the outline, against none). The correction cannot tell a thin feature from a speckle.

**Remaining artefacts (not done).** Diagonal texel pairs and the 2 x 2 centre check of msdfgen are not tested; a clash that only shows on a
diagonal or inside a 2 x 2 cell remains. Clashes of two distant same-colour runs are found only where an adjacent texel pair shows them; the
simple colouring still cannot avoid them. The protection covers run seams, not the edges between them. A texel replaced by the true value stays a
true-`sdf` texel (a rounded corner) there. No correction makes the interior magnitude correct under overlap.

### Determinism

The same request gives the same bytes on every platform and compiler: only `+ - * / sqrt floor ceil` on binary64 are used (no libm
transcendental function; the one sine needed, of the corner threshold, is the repository's series `sinPi`, and there is no `pow` or `atan2`), in a fixed order, with no parallelism, and Asset is
compiled with `-ffp-contract=off` ([Determinism of the CPU baseline](#determinism-of-the-cpu-baseline)). `asset.glyph_field` pins
FNV-1a hashes of seven whole bitmaps (square, quadratic, cubic, hole at a fractional size, a pentagram under both fill rules, an unsigned
cubic; r8 and r32f) and six of the part 3a kinds (psdf r8, msdf rgb8 and rgba32f, mtsdf rgba8, a teardrop, a hole) and three of part 3b (msdf rgb8 with `sign_fallback`, mtsdf rgba8 and msdf rgba32f with `interpolation_clash`), which must hold on the Nix GCC and on the Debian GCC of the verification container. The same test built `-O2 -mfma
-ffp-contract=off`, `-O3 -mavx2 -mfma -ffp-contract=off` and, as a control, `-O2 -mfma -ffp-contract=fast` gave the same hashes: the
last does not prove that contraction is harmless (the quantization to 8 bits or to float hides differences of the last binary64 bit),
only that these cases are robust; `-ffp-contract=off` stays the rule.

### Limits and errors

Everything is checked before any allocation, with checked integer arithmetic: the request members, then the outline, then the extent
(`limit_exceeded` for `max_bitmap_dimension` and `max_bitmap_pixels`, `size_overflow` when a bearing does not fit int32), then the work
(`work_limit_exceeded`: pixels times flattened segments, and separately the number of segment pairs of the overlap check, are each
at most `max_work`; the segment count is bounded from the curves' chord counts, so nothing is allocated for a request that fails). The
outline is checked with the rules of `validate(GlyphOutline)` that need no `FontFace` (fill rule and kind enumerators, at least one segment,
closed, unused points `{0, 0}`, coordinates within +-2^29) as `invalid_outline`, and its contour and point counts (`FieldLimits::outline`,
`OutlineLimits`) as `limit_exceeded`. `FieldError` (category `terreate.asset.glyph_field`, values from 1, append only; `FontError` is not extended):

| `FieldError` | Raised for |
| --- | --- |
| `invalid_option` | a NaN, zero or negative number, a null outline, font id 0, a key whose glyph differs from the outline's, an enumerator that is not set, a kind that is not a distance-field kind, zero limits |
| `unsupported_kind` | reserved: the built-in generator never returns it (a future backend may) |
| `invalid_outline` | see above; also `from_largest_contour` without any area |
| `overlap_detected` | an overlap with `OverlapPolicy::reject` |
| `work_limit_exceeded` | distance evaluations or overlap pair tests above `max_work` |
| `unknown_option` | a `backend_options` entry (the built-in generator defines none) |
| `limit_exceeded` | bitmap dimension or pixel count, outline contours or points |
| `format_not_allowed` | kind x format not allowed by `rasterKindAllows` |
| `size_overflow` | a bearing outside int32 |
| `out_of_memory` | an allocation failed |

### Tests

`asset.glyph_field` uses hand-built outlines and analytic expectations: a pixel-aligned square (exact bytes), a rectangle with
non-integer edges, triangles (an independent point-segment reference with libm and angle-sum winding), holes in both orientations and with
the same direction under both fill rules, an L shape (reflex vertex), a quadratic and a cubic against a dense de Casteljau polyline (within
`tol / range`), the effect of the cap, overlapping rectangles and a pentagram (reject / accept, both rules), no-ink cases, signed and
unsigned, `r8` and `r32f`, `pad_px` and bearings (y down), `edge_value` positions, em quantization, every option rejection, every limit
at its boundary, hostile outlines and the golden hashes. `adapter.asset_freetype_field` (built with the FreeType Adapter) runs the fixture
glyphs A and D through `FontRasterizer::outline` and `generateGlyphField` and compares the result with `FontRasterizer::rasterize`:
the field bitmap has the coverage bitmap's placement plus the padding; for A (pixel aligned) the binarized field equals the binarized
coverage at every pixel; for D every pixel whose centre is more than 0.75 px from the outline (the pixel square, whose points lie within
0.7071 of the centre, then does not meet the outline) agrees, and the edge-band pixels are not asserted exactly (a tenth of them at most may disagree;
the test measured 0 or 1).

The multi-channel kinds add, to `asset.glyph_field`: the whole validation matrix (every kind against every new member and every format);
the square `[2.25, 10.25]^2` at `range_px` 4, whose pixel centred at `(10.5, 10.5)` has the msdf median `edge_value - 0.25 / 8` exactly (`sdf`: the
rounded `-0.3536 / 8`), for the seeds 0, 1, 2 and 12345; acute, obtuse and right triangles, an L shape and holes in both orientations against an
independent per-edge reference; a quadratic and a cubic-plus-line run against a dense polyline with the exact tangents; a closed contour of four
cubics and a 32-gon (no corner, msdf equals sdf in all channels); a teardrop (a 12-gon with one tip) whose 12 edges read back as `[X, white, Y]`,
and a two-chord teardrop that is first subdivided; the colour rules of contours with 2, 3, 4, 5 and 6 corners read back from the pixels and
compared with an independent re-derivation of the SplitMix64 sequence (also the contour index); the declared direction and the fill rules
(pentagram under even_odd, reversed contours, wrong declarations); overlap (`reject`, `accept_artifacts`, the ambiguous nested contour that follows
the declared direction); the work formula at its boundary; relations that hold for every outline and seed (the median is the psdf, the mtsdf RGB is the
msdf RGB, the alpha is the sdf, `rgba8` and `rgb8` are the quantised `rgba32f`, `|psdf| <= |sdf|`); the reconstruction test (bilinear samples on a grid 4 times
finer than the pixels, thresholded at the median, against the exact coverage of a square, a triangle and an L shape with fractional and with
texel-aligned vertices); and six golden hashes. Measured reconstruction: at most 3 of 5632 samples differ (the triangle, closer than 1e-4 px to
the outline) and none for the other shapes, where the plain `sdf` control differs at 4 to 19 samples as far as 0.125 px (right-angle corners
at a texel corner; analytically about 0.18) and 0.307 px (the acute vertex). `adapter.asset_freetype_field` binarises the median of the `mtsdf` of the glyphs A and D
(16, 32 and 13.5 px, `corner_turn_rad` 0.1416) against the FreeType coverage (`>= 128`): every mismatch must be within 1 px of the boundary
(by the alpha) and at most 2% of the pixels may disagree; measured: 0 for A at every size and for D at 16 and 32 px, 1 of 210 pixels (0.017 px from the
boundary) for D at 13.5 px.

### Not covered

Diagonal and 2 x 2 clash checks of the multi-channel fields (the corrections of part 3b test horizontal and vertical pairs only), a correction that tells a thin feature from a speckle,
ink-trap and distance-based edge colouring, distant same-colour clashes of `simple` colouring, correct RGB under overlapping contours with
`non_zero`, zero-area contours, a self-crossing contour's sign probe, distance fields from a bitmap (an Euclidean distance transform of a coverage
bitmap), hinting, color glyphs, and any approach to making the interior magnitude correct under overlap. The atlas packer is
[part 2](#glyph-atlas-packing-343) (this generator returns one bitmap per call and packs nothing). Image-based lighting (IBL) is unrelated. The
cubic path is tested with hand-built outlines and, end to end, with a programmatic OpenType/CFF font through the FreeType Adapter (`adapter.asset_freetype_field`; hinting operators, subroutines, CID-keyed CFF and real fonts are not covered).

## Text shaping contract (#301)

`<terreate/asset/text_shape.hpp>` is part 1 of #301: the CONTRACT between a text shaper and everything that uses its output. It holds the
request, the result, the UTF-8 helpers, the cluster and measurement helpers and the validation of all of it. Like the font contracts it is
CPU-only, deterministic, free of hidden state and of any third-party include, and tested with hand-built values (no font file). It contains no
shaper (part 1): the glue to `GlyphPlacement`, wrapping and the HarfBuzz adapter are later
parts. The error category is `TextShapeError` (`terreate.asset.text_shape`, values from 1, append-only: `invalid_utf8`, `text_too_long`,
`limit_exceeded`, `invalid_run`, `unknown_font`, `unsupported_direction`, `unsupported_script`, `invalid_language`, `invalid_feature`,
`shaper_not_bound`, `invalid_shape_result`, `invalid_policy`, `size_overflow`, `glyph_source_not_bound` since part 2, `invalid_layout_options`, `invalid_break_opportunity`, `layout_overflow`, `invalid_text_layout` since part 4, `invalid_caret_offset` since #298 part 2); `FontError` is not extended, and its errors (for example
`invalid_scale`) are returned unchanged where a font function is used.

### Plan of #301

| Part | Content | Needs |
| --- | --- | --- |
| 1 (implemented) | the contract: types, UTF-8, validation, clusters, measurement | Asset |
| 2 | `itemizeFonts` (split a text into runs by font fallback), `ShaperView` (a non-owning view of an application shaper, as `FallbackSelector`), `shapeText`, the simple shaper (one glyph per code point from an application-supplied glyph lookup, no ligatures or kerning), `GlyphSourceView` | Asset (implemented, [below](#itemization-the-shaper-view-and-the-simple-shaper-part-2)) |
| 3 (implemented) | `placeShaped`: a `ShapeResult` to `GlyphPlacement` values (Asset-Graphics integration), a FreeType-backed consistency test, `examples/text --text` | Asset-Graphics ([Placing shaped text](asset_graphics_glyph.md#placing-shaped-text-301-part-3)) |
| 4 (implemented) | `simpleBreakOpportunities`, `layoutLines`: a minimal line wrap and alignment helper, and `placeLayout` in the Asset-Graphics integration | Asset ([below](#line-wrapping-and-alignment-part-4)), Asset-Graphics ([Placing laid-out text](asset_graphics_glyph.md#placing-laid-out-text-301-part-4)) |
| 5 (implemented) | `AdapterAssetHarfbuzz`: a `ShaperView` over HarfBuzz (kerning, ligatures, complex scripts, rtl in visual order) | a new third-party dependency (approved), the optional component [HarfBuzz Adapter](asset_harfbuzz.md) |
| 6 (implemented: line break, bidi levels and visual layout) | UAX #14 line break opportunities with kinsoku: `AdapterAssetIcu` (ICU, [ICU Adapter](asset_icu.md), #561). The bidi stage (UAX #9, #560) in two parts: **part 1 (implemented)**, the paragraph direction and embedding levels in the same Adapter (`resolveBidi`) and their use for shaping in Asset (`<terreate/asset/text_bidi.hpp>`: `BidiLevelRun`, `itemizeBidiRuns`, `shapeBidiText`, [below](#bidi-levels-560-part-1)); **part 2 (implemented)**, `<terreate/asset/text_bidi_layout.hpp>` ([below](#bidirectional-lines-560-part-2)): `layoutBidiLines` breaks the lines in logical order (also inside right-to-left runs) and orders each line visually (rules L1 and L2), `placeBidiLayout` places it in the Asset-Graphics integration; `layoutLines` is unchanged; mirroring (L4) is the shaper's job (HarfBuzz does it) | the optional component [ICU Adapter](asset_icu.md) (already approved); part 2: none new |
| 7 (implemented) | `caretRect`, `hitTestText`, `selectionRects`, `nextCaretOffset`, `previousCaretOffset` (`<terreate/asset/text_caret.hpp>`, #298 part 2): caret and selection mapping over laid-out bidi text, cluster granularity | Asset ([below](#caret-and-selection-mapping-298-part-2)) |

### Identity and units

A glyph is named by `GlyphKey` (`FontId` plus `GlyphId`), the same key the glyph atlas and the renderer use. Because a `ShapedGlyph` carries the
face it was shaped with, a glyph that came from a FALLBACK face is just a key with another `FontId`: a renderer looks it up in the atlas with
`makeRasterKey(key, kind, em_pixels)` like any other glyph and needs no knowledge of the fallback. All lengths of a `ShapedGlyph` are in the font
units of the run's face (`ShapedRun::units`, equal to `FontFace::units`), with y pointing DOWN and the pen on the baseline: the convention of
`GlyphMetrics`. A run uses one face, so one run has one unit; the conversion to pixels is `fontUnitsToPixels` (or `measureShaped`) at a `FontScale`.
Positions are not in pixels because the same shaping serves every size.

### Request

`ShapeRequest` is one piece of text with ONE face request, direction, script and language. Its constructor takes every member, so no policy can be
forgotten: `Utf8Policy` (`error`, `replace_fffd`) and `MissingCoverage` (`notdef`, `error`) are required, and their enumerators start at 1, so a
zero-initialized value is `invalid_policy` instead of a silent default. `text` and the feature span are BORROWED for the call. `ScriptTag` is an
ISO 15924 code in the canonical case (`Latn`; constants `kScriptLatn`, `kScriptZyyy` for common and `kScriptZinh` for inherited), `LanguageTag` an owning,
validated BCP 47 style string (the empty tag is "unspecified"; syntax in the header), `ShapeFeature` an OpenType feature setting with a byte range of
the text. `validate(ShapeRequest, FontSet, ShapeLimits)` checks the font, direction, script, policies, language, text length and features, in that
order, and does not decode the text. Vertical directions are rejected (`unsupported_direction`).

`ShapeLimits` has six explicit members (text bytes, code points, runs, glyphs, features, language bytes) with no default for a caller who builds one
by hand (a value-initialized one is all zero and permits nothing); `defaultShapeLimits()` returns 65536 / 65536 / 1024 / 262144 / 32 / 35. No function
picks limits itself.

### Result: visual order, clusters and the pen

A `ShapeResult` is plain, owning data: `glyphs` and `runs` that partition them. The rules, all checked by `validate` and never repaired:

- **Visual order.** Within a run the glyphs are in VISUAL order, left to right on the screen, for both directions: drawing walks the glyphs in index
  order. For an rtl run the visual order is the reverse of the logical order, so `cluster` values DEcrease along the run.
- **Pen.** Draw a glyph at `pen + (x_offset, y_offset)`, then `pen += (x_advance, y_advance)`. Offsets move the drawing only. `x_advance >= 0` and
  `y_advance == 0` (horizontal text only).
- **Cluster.** `cluster` is the UTF-8 byte offset, into the ORIGINAL text, of the first byte of the text the glyph stands for. A cluster is a maximal
  group of consecutive glyphs of a run with the same value; its text ends where the next cluster in LOGICAL order starts (or at the run's `text_end`).
  A ligature ("fi" as one glyph) is one cluster of two characters; one character that makes two glyphs is one cluster with two glyphs. The logically first
  cluster starts at the run's `text_begin`, so the clusters of a run cover its text range exactly once. Cluster values must be monotone along the run
  (non-decreasing for ltr, non-increasing for rtl); a shaper whose output is not monotone (some reordering Indic shapers) must regroup before it returns.
  That a value is on a UTF-8 character boundary cannot be checked without the text; the shaper's tests do.
- **Runs.** A run has at least one glyph and a non-empty text range; its `font`, `units`, `direction` and `script` are those it was shaped with. Run
  glyph ranges are contiguous from glyph 0 to the end. Run order is the order the producer chose: this contract never reorders runs, and a cross-direction
  VISUAL reordering of runs (UAX #9 rule L2) is the job of a bidi stage: part 1 of #560 (the levels, [below](#bidi-levels-560-part-1)) is implemented, the reordering (part 2) is `layoutBidiLines` ([below](#bidirectional-lines-560-part-2)). Text ranges of runs may not overlap but need not
  be sorted or cover the whole text.
- **`bidi_level`** is the UAX #9 embedding level of the run. `shapeText` writes 0 for ltr and 1 for rtl (one request is one direction); `shapeBidiText` ([below](#bidi-levels-560-part-1)) writes the real level of the level run a piece was shaped for (levels come from a bidi stage such as the [ICU Adapter](asset_icu.md); Asset only carries and checks them). `validate` requires at most 125 and
  the parity of the direction (even ltr, odd rtl), so the output of a bidi stage is valid.
- **Flags.** `ShapedGlyphFlags::unsafe_to_break` (breaking before this glyph's cluster could change the shaping of neighbours) and `notdef` (the glyph stands
  for a code point no face covers). `validate` rejects other bits and does not tie `notdef` to glyph 0.

`validate(ShapeResult, FontSet, ShapeLimits)` (and the overload that also takes the text length) checks, and reports the first violation with the index of
the run or glyph: limits, per-run fields and ranges, contiguity, overlap, the run's face and units, per glyph the face, the glyph id (below the face's
`glyph_count`), advances and flags, and the cluster rules.

### UTF-8

`decodeUtf8` is strict: only the well-formed sequences of the Unicode Standard (Table 3-7) decode; overlong forms, surrogates, values above U+10FFFF,
truncated sequences and stray continuation bytes are ill-formed. `Utf8Policy::error` fails at the first one (`invalid_utf8`, naming the byte offset).
`Utf8Policy::replace_fffd` follows the Unicode recommendation (section 3.9, "U+FFFD Substitution of Maximal Subparts", the WHATWG practice): each
MAXIMAL SUBPART of an ill-formed subsequence, that is the longest prefix of a well-formed sequence found at that position, becomes ONE U+FFFD. So a
truncated euro sign `E2 82` is one replacement, `ED A0 80` (an encoded surrogate) three, and `61 F1 80 80 E1 80 C2 62 80 63 80 BF 64` decodes to
`a`, FFFD (3 bytes), FFFD (2), FFFD (1), `b`, FFFD, `c`, FFFD, FFFD, `d`. Every `DecodedCodepoint` carries the offset and length of the ORIGINAL bytes it came
from, so a replacement still maps back into the text. `max_text_bytes` and `max_codepoints` are checked here. `encodeUtf8` appends one scalar value.

### Clusters and measurement

`buildClusters` groups the glyphs of every run into `ShapedCluster` values (run index, text range, glyph range, summed `x_advance` as `std::int64_t`),
run after run, each run in glyph (visual) order; for rtl runs the text ranges descend. It checks only the structure it relies on. This is the data for caret
and selection mapping (#298) and for line breaking at cluster boundaries.

`measureShaped(result, set, scale)` returns `TextMetrics { width, ascent, descent, line_height }` in pixels, y DOWN from the baseline: `ascent` is the distance
from the baseline UP to the top of the line (the top edge is at `y = -ascent`), `descent` the distance DOWN to the bottom (`y = +descent`; it is
`-FontMetrics::descender`, so it is positive for the usual negative descender), and `line_height = ascent + descent + line_gap`. Per run the advance is
summed in `std::int64_t` font units; each quantity is converted with the formula of `fontUnitsToPixels` (`units * em_pixels / units_per_em` in binary64, no
fused multiply-add) but kept in binary64 so an advance sum above `INT32_MAX` is exact; the width is the binary64 sum over the runs in order, ascent, descent
and gap are the maxima over the runs of the per-run pixel values, and every output is rounded ONCE to float (`size_overflow` if it does not fit). For a single
run whose advance sum fits `int32` the width equals `fontUnitsToPixels` exactly. Offsets do not count. No value is clamped.

### Itemization, the shaper view and the simple shaper (part 2)

Part 2 adds `<terreate/asset/text_itemize.hpp>` and `<terreate/asset/text_shaper.hpp>`. It is still pure Asset: no font parser and no third-party include. The one change to the part 1 header is an appended error value, `TextShapeError::glyph_source_not_bound` (14).

#### Itemization: `itemizeFonts`

`itemizeFonts(codepoints, set, requested, selector, missing, limits) -> Result<std::vector<TextRun>>` splits the decoded code points into runs of ONE face each. A `TextRun` is `{ font, text_begin, text_end, cp_begin, cp_end }`: the byte offsets index the ORIGINAL text (also after U+FFFD replacement), the code point indices index the `decodeUtf8` output. The runs partition the text, are maximal (two neighbouring runs never share a face) and cost O(n) plus the selector calls, at most one per code point. The `FallbackSelector` is a required argument: the reference policy `selectFallbackByCoverage` is passed by the caller, there is no hidden default, and an unbound selector fails with `FontError::selector_not_bound` at once, also for a text that would never consult it.

The rule, per code point (the "current" face is the face of the previous code point, the requested face before the first):

1. **Inheriting code points.** A code point of the table below takes the current face, is never sent to the selector and is not checked against the coverage (so `MissingCoverage::error` does not apply to it either; a shaper shows `.notdef` if the face has no glyph for it). At the start of the text the current face is the requested face.
2. **Sticky runs.** Otherwise, if the current face covers the code point, it stays. The selector is NOT asked while the current face covers, even if another face would be "better": a run is as long as the face allows.
3. **Selector.** Otherwise the selector is called with the code point, the requested face and the set. Its answer is used as given, but a face that is not in the set (or 0) is `unknown_font`; it is not required to cover the code point (the policy decides). Another selector error is returned unchanged.
4. **Nothing covers** (`FontError::no_font_covers_codepoint`): with `MissingCoverage::notdef` the REQUESTED face takes the code point (a shaper then gives its `.notdef`, glyph 0, flagged `notdef`; when the current run is a fallback face this ends that run); with `MissingCoverage::error` the error is returned unchanged.

Runs stay in LOGICAL order for both directions: an rtl text with several runs is not reordered visually (`layoutBidiLines` of part 2 of #560 does that, per line). An empty text is zero runs, not an error (`shapeText` then returns an empty `ShapeResult`). `limits.max_runs` is checked before a run is added (`limit_exceeded`). Nothing partial is returned on failure.

The inheriting code points (`isFontInheritingCodepoint`) are exactly: U+0300..U+036F, U+1AB0..U+1AFF, U+1DC0..U+1DFF, U+20D0..U+20FF and U+FE20..U+FE2F (combining marks), U+200B..U+200F (zero width space, ZWNJ U+200C, ZWJ U+200D, LRM, RLM), U+202A..U+202E (bidi embedding and override controls), U+2060..U+206F (word joiner, invisible operators, deprecated format controls), U+FEFF, U+FE00..U+FE0F and U+E0100..U+E01EF (variation selectors) and U+E0020..U+E007F (tag characters). What is NOT handled, on purpose: there is no Unicode character database (the general categories Mn, Me and Cf and Grapheme_Extend need Unicode-version-dependent data, and a small fixed table is predictable), so combining marks of other blocks (Indic, Hebrew, Arabic, Thai, Hangul jamo), emoji modifiers (U+1F3FB..U+1F3FF) and regional indicators are ordinary code points that the selector may place in another face than their base; there is no script itemization (a request has ONE script, see `ShapeRequest`), no bidi and no grapheme clusters.

#### The shaper view and capabilities

`ShaperView` is a non-owning view of a callable `Result<void>(const TextRun &run, std::span<const DecodedCodepoint> codepoints, const RunShapeHints &hints, ShapedRunOut &out)`, bound like `FallbackSelector` (`ShaperView::bind(object)` takes a non-const lvalue: a temporary or a const object does not compile; an unbound view fails with `TextShapeError::shaper_not_bound`). `codepoints` is the WHOLE decoded text (context), the run is `codepoints[run.cp_begin, run.cp_end)`. `RunShapeHints` holds the request's direction, script, language (`std::string_view`) and ALL features (their byte ranges refer to the original text). The shaper APPENDS glyphs to `out.glyphs` in the visual order of the contract with `cluster` values that are original byte offsets and keys of `run.font`; the framework fills the `ShapedRun` (font, the face's units, direction, script, `bidi_level` 0 for ltr and 1 for rtl, text and glyph ranges). A shaper's own error is returned unchanged.

`ShaperCapabilities { kerning, ligatures, complex_scripts, bidi, script_itemize }` is reported by the shaper object (`SimpleShaper::capabilities()` is all false; the [HarfBuzz Adapter](asset_harfbuzz.md) reports `kerning`, `ligatures`, `complex_scripts` and `bidi` true) and handed to `shapeText`. Two of the flags GATE: `Direction::rtl` needs `bidi` (else `unsupported_direction`) and a script outside `isSimpleScript` (`Latn`, `Cyrl`, `Grek`, `Zyyy`, `Zinh`) needs `complex_scripts` (else `unsupported_script`); the gate runs before any decoding or shaping. `bidi` means "shapes rtl runs with decreasing clusters in visual order", NOT "runs UAX #9": one request is one direction. `kerning` and `ligatures` are informational (features are never rejected; a shaper without the feature ignores them), `script_itemize` is reserved.

#### The glyph source and the simple shaper

`GlyphSourceView` is the borrowed bundle through which a shaper without a font parser reads a font: an object with `Result<GlyphId> glyphIndex(FontId, char32_t)` (glyph 0 is `.notdef` for an unmapped code point) and `Result<std::int32_t> glyphAdvance(FontId, GlyphId)` (x advance in the font units of that face). It binds like the other views (a non-const lvalue; unbound functions fail with `glyph_source_not_bound`). Kerning is NOT part of this version: a pair-adjustment callable can be added later without changing these two. Part 3 binds it to FreeType in `examples/text/text_shaped.hpp` (`FreetypeGlyphSource`, reused by the consistency test; no library component may do it, see the dependency rules); the part 2 tests use a fake table.

`SimpleShaper` (the reference shaper, `ShaperView`-compatible) makes ONE glyph per code point of the run: `glyph = glyphIndex`, `x_advance = glyphAdvance`, `cluster` the code point's byte offset, no offsets, flag `notdef` for glyph 0. Control characters and zero-width code points go through the character map like any other (the font decides). It serves only `Direction::ltr` and the scripts `Latn`, `Cyrl`, `Grek`, `Zyyy` and `Zinh` and fails with `unsupported_direction` or `unsupported_script` for anything else (also when called directly), so it never returns silently wrong output. It has no ligatures, kerning, mark positioning (a combining mark is a glyph of its own drawn at the pen), default-ignorable removal or mirroring. A negative advance from the source is not repaired: the validation in `shapeText` rejects it.

#### `shapeText`

`shapeText(request, set, selector, shaper, capabilities, limits) -> Result<ShapeResult>` runs, in order: `validate(request)`; the shaper is bound (`shaper_not_bound`); the capability gate; `decodeUtf8` with the request's policy; `itemizeFonts` with `request.font` and `request.missing`; each run through the shaper (`max_glyphs` is enforced after each run, so later runs are not shaped once it is exceeded); and finally `validate(result, text size, set, limits)`. Any violation found there (a run without glyphs, a glyph of another face or outside its face, a negative advance, clusters off the rules) is `TextShapeError::invalid_shape_result` with the underlying code and detail in the message: the shaper is at fault. The function allocates only what the limits and the shaper allow, uses no hidden state and no thread, and returns an error with no partial result (allocation failure is `size_overflow`).

#### How the later parts plug in

Part 3 (implemented: `placeShaped`, in the Asset-Graphics integration) consumes a `ShapeResult`; a FreeType-backed `GlyphSourceView` (in `examples/text`) is checked against `SimpleShaper` by `integration.asset_graphics.shaped_freetype`, and `examples/text --text` draws the chain (see [Placing shaped text](asset_graphics_glyph.md#placing-shaped-text-301-part-3)); the glyph key of a fallback glyph already carries the fallback `FontId`. Part 5 (implemented: the optional [HarfBuzz Adapter](asset_harfbuzz.md), `terreate::adapter::asset_harfbuzz::HarfbuzzShaper`) is a `ShaperView` callable with capabilities set to true; it receives the same `TextRun`, hints and decoded code points, and hands back glyphs that `shapeText` validates in the same way. A glyph that HarfBuzz would return with a negative advance is not repaired: the run fails with the Adapter's `unrepresentable_output`.

### Bidi levels (#560, part 1)

`<terreate/asset/text_bidi.hpp>` (CPU only, no third-party include) is how a text with several embedding levels is shaped. **Asset does not run the
bidirectional algorithm (UAX #9)**: the levels come from a bidi stage, the [ICU Adapter](asset_icu.md) (`resolveBidi`) or a list the caller writes, and Asset
only checks and carries them. The reserved `ShapedRun::bidi_level` becomes the real level; nothing existing changes (`shapeText`, `ShapeRequest`, the shaper
contract and `validate` are as before; the new functions are additions in a new header).

```cpp
std::vector<asset::BidiLevelRun> levels = ...;          // text_begin, text_end (bytes of the ORIGINAL text), level 0..125, in LOGICAL order
auto pieces = asset::itemizeBidiRuns(codepoints, levels, fontSet, requested, selector, missing, limits);   // font runs cut at the level boundaries
auto shaped = asset::shapeBidiText(request, levels, fontSet, selector, shaper, capabilities, limits);     // ShapeResult, runs in logical order
```

- **`BidiLevelRun`** is a byte range with a level; `validate(levels, text_size)` requires non-empty runs that partition `[0, text_size)` in order, levels at most
  125 (`kMaxBidiLevel`), and no runs for an empty text (`invalid_run` otherwise). The boundaries must be on code point boundaries (checked where the text is
  decoded: a boundary inside a character or inside a replaced ill-formed subsequence is `invalid_run`).
- **`itemizeBidiRuns`** is the helper that gives the pieces to shape: the font runs of `itemizeFonts` (same rules, same selector, sticky fonts) cut at every level
  run boundary, in logical order. A piece is a `BidiTextRun`: a `TextRun` (font, byte and code point ranges), the `level` and the `direction` of its parity
  (`directionOfLevel`). It is in Asset (not in the Adapter) because it needs fonts and the shaper, which the Adapter does not know.
- **`shapeBidiText`** shapes each piece in order with the shaper, in the direction of its level (the shaper gets that direction in `RunShapeHints::direction`;
  script, language and features are the request's: a request has one script, Asset does not itemize by script), and writes the piece's level into
  `ShapedRun::bidi_level`. `request.direction` is not used (each piece takes its direction from its level; keep a valid value because the request is
  validated). The capability gate asks `capabilities.bidi` only when some level is odd, so the reference `SimpleShaper` can shape a text whose levels are all
  even (for example a Latin text in an rtl paragraph, level 2). A single level run of level 0 or 1 gives exactly what `shapeText` gives for that direction.
- **The result keeps the runs in LOGICAL order.** Glyphs inside a run are in the visual order of the run's direction, as always. The runs are NOT reordered
  visually by it: that is `layoutBidiLines` (part 2 of #560, [Bidirectional lines](#bidirectional-lines-560-part-2): a line is broken first, also inside an rtl run, and its
  segments are then reordered per line by rules L1 and L2), and mirroring (L4) is the shaper's. `layoutLines` is unchanged (an rtl run is still ONE unbreakable unit
  there): do not give it a multi-level `ShapeResult` and expect a visual order.
- The levels reach 126 only for a text with more than 62 nested embeddings (a strong character of the opposite direction inside the deepest one); the ICU Adapter
  fails such a text with `limit_exceeded` because `ShapedRun::bidi_level` is limited to 125.

### Caret and selection mapping (#298, part 2)

`<terreate/asset/text_caret.hpp>` lets a text field draw a caret, find the text position of a click and paint a selection without solving bidi itself. Five pure functions; the inputs are a `ShapeResult` and the `BidiTextLayout` that `layoutBidiLines` made from it (the result of `shapeText` can be passed to `layoutBidiLines` too, so a single-direction text is handled the same way; there is no version for `TextLayout`). No state: the text field owns the text, the caret offset and the selection and passes them on every call. CPU only, no new dependency, no ICU.

- **One table.** All functions read the same internal table: for every line, in visual order, the clusters of `buildClusters` with their text range and their pixel interval (`line.x_offset_px + segment.x_px` plus the running sum of the glyph advances, `units * em / units_per_em` in binary64, rounded once to float). Direction of a cluster is the parity of its segment's level (after rule L1), so a trailing space in a right to left paragraph is placed correctly.
- **Caret positions** are the cluster starts (`ShapedCluster::text_begin`) and the end of the text (the largest cluster end). Any other offset (inside a cluster, inside a UTF-8 character, above the end) is `TextShapeError::invalid_caret_offset` (a new enumerator at the end of the enum, value 19); it is never rounded to a neighbouring boundary (D6). A layout without lines has no caret position.
- **`caretRect(shaped, layout, offset, affinity)`** returns `{line, x_px, top_px, bottom_px}`, origin at the top left of the layout box, y down. `downstream` is the logical START of the cluster that begins at `offset` (its left edge in a left to right cluster, its right edge in a right to left one); `upstream` is the logical END of the cluster that ends at `offset`. Inside a run both give the same x; at a change of direction inside a line they differ (in "ab ABC" the offset of the A is at the end of "ab " upstream and at the right end of the reversed ABC downstream); at a line wrap `upstream` is the end of the earlier line (hanging spaces included) and `downstream` the start of the next line. At offset 0 and at the end of the text only one side exists and is used. The bar spans the line from `baseline - ascent_px` to `baseline + descent_px`: the line gap is NOT included, so the bars of two lines do not touch.
- **`hitTestText(shaped, layout, x_px, y_px)`** picks the line whose vertical extent is nearest to `y` (the first or last line for a point above or below the layout) and in it the caret nearest to `x` (a point beyond the ends gives the end caret); ties go to the earlier line, then to the left caret. It returns `{offset, affinity, line}`. The position of a caret from `caretRect` gives back that offset, except where two different offsets have their caret at the same point (this happens at a direction change: the end of "ab " and the logical end of the right to left run can touch); then the visually first is returned.
- **`selectionRects(shaped, layout, begin, end)`** returns, line by line and in visual order, the rectangles `{line, x_px, width_px, top_px, bottom_px}` that paint the logical range `[begin, end)`; parts that touch within 1/1024 px are merged. A line of mixed direction can give several rectangles for one range (selecting "b A" in "ab ABC cd" gives the rectangle of "b " and the rectangle of the A, which is at the right end of the reversed ABC). `begin == end` is empty; `begin > end` is `invalid_caret_offset`.
- **`nextCaretOffset` / `previousCaretOffset(shaped, offset)`** return the neighbouring cluster boundary in LOGICAL order; at the end (start) of the text the offset is returned unchanged. Movement to the visually next caret (arrow keys in a right to left run) is NOT provided: it is a policy the application builds from `caretRect`.
- **Errors**: `invalid_caret_offset` as above, `invalid_policy` for an affinity that is not an enumerator, `invalid_layout_options` for a point that is not finite, `invalid_text_layout` for a layout that does not fit `shaped` (a segment outside its run, a cluster split between segments, a value that is not finite, `em_pixels` not above 0), and what `buildClusters` reports (`invalid_run`, `invalid_shape_result`).

**Limit: the granularity is the shaper's cluster.** A cluster that holds several graphemes (a ligature such as "fi", or whatever the shaper joined) has no caret inside it, and a base with combining marks is one step. Splitting a cluster into graphemes needs Unicode grapheme data (ICU), which Asset does not depend on; an application that needs it can run the ICU Adapter and handle the finer boundaries itself. Also not provided: IME composition ranges, a caret blink or scroll policy, visual caret movement.

### How other work plugs in

- Part 2 (above) produces `ShapeResult` values that pass `validate`; the simple shaper and the later HarfBuzz adapter are interchangeable behind the same view.
- #299 (layout): Ui's measure callback is `layoutLines` / `layoutBidiLines`, through the [Asset-Ui Integration](asset_ui.md) (#590), which returns the widest line and the sum of the line heights; `measureShaped` stays the measure of a single line. Asset and Ui do not include each other.
- #298 (text input, IME, caret) uses the cluster ranges; Asset owns no text field state. Caret, hit test and selection over laid-out text are [Caret and selection mapping](#caret-and-selection-mapping-298-part-2).

### Not covered

Ligatures, kerning and complex scripts in the Asset module itself (they are in the optional [HarfBuzz Adapter](asset_harfbuzz.md)), a Unicode character database (the inheriting table is small and fixed), script itemization, the UAX #14 line breaking and kinsoku, hyphenation, justification, bidi reordering inside `layoutLines` (it is `layoutBidiLines`, part 2 of #560, [Bidirectional lines](#bidirectional-lines-560-part-2); the levels are in [part 1](#bidi-levels-560-part-1)), the bidirectional algorithm itself (it is in the ICU Adapter), vertical text (`unsupported_direction`), variable and colour fonts, and grapheme or word boundaries.

### Tests

`asset.text_shape` (CPU only, no font file): valid and invalid UTF-8 with both policies (exact replacement counts and offsets, the Unicode example, a round
trip of every scalar value, limits); tag and request rules; hand-built results (ltr `abc`, an rtl run with decreasing clusters, a ligature, one character
with two glyphs) and `validate` positive and negative for every rule; `buildClusters` on those and its properties (cover, no overlap, monotone) on 400
random results from a fixed-seed generator; `measureShaped` with hand-computed numbers (units per em 1000 and 2048 at 16 px); and golden FNV-1a hashes of
the bytes of a fixed result, its clusters and its metrics.

`asset.text_itemize` (CPU only, hand-built coverage ranges): a single covering face, a middle run in a second face, a three-way switch, the selector never asked while the current face covers (and asked exactly at the switch points), combining marks, ZWJ and variation selectors inheriting the previous face (also at the text start and under `MissingCoverage::error`), every boundary of the inherit table, both `MissingCoverage` policies, a selector answering an unknown face or failing, adjacent same-face merging, byte offsets of 2-, 3- and 4-byte characters and of U+FFFD-replaced bytes, an empty text, `max_runs`, and a fixed-seed property test of the partition invariants. `asset.text_shaper` (CPU only, a fake character map and advance table): the binding rules of both views (`static_assert` on temporaries and const objects, unbound errors), capabilities and the gate, the `SimpleShaper` glyph ids, advances, clusters and `notdef` flags with exact numbers, its refusals (rtl, a script outside the set, a bad run range, a failing source), `shapeText` end to end with two fallback faces (keys carry the fallback `FontId`, the result validates, the clusters cover the text exactly, `measureShaped` width equals the converted sum of the fake advances), an rtl-capable shaper, eight deliberately misbehaving shapers (each `invalid_shape_result`), limits, a fixed-seed property test, and golden FNV-1a hashes of a fixed result and its clusters.

## Image-based lighting (#290)

Image-based lighting on the CPU is a series of small parts in Asset (the GPU upload and the example that samples the result are in [Image-based lighting on the GPU](asset_graphics_ibl.md)). This page documents each part under its own subsection; this one has the split-sum BRDF integration LUT, the private importance-sampling blocks that the LUT and the specular prefilter share, the specular prefilter and `IblData`.

### Split-sum BRDF integration LUT

`<terreate/asset/ibl_brdf.hpp>`: `integrateBrdfLut(options) -> Result<ImageData>` computes the second table of the split-sum approximation of the specular image-based lighting integral (Karis 2013), on the CPU, deterministically, with no Graphics dependency. `integrateBrdfTexel(texel, sample_count) -> std::array<double, 2>` is the same integral at one point (for tests and CPU consumers).

```cpp
#include <terreate/asset/ibl_brdf.hpp>

namespace asset = terreate::asset;

// Both members are required (0 is refused: no default size, no default sample count).
auto lut = terreate::unwrap(asset::integrateBrdfLut({.size = 256, .sample_count = 1024}));
// lut: 256 x 256, rg32f, linear, one layer, one mip. R = A (scale), G = B (bias).
const auto [a, b] = asset::integrateBrdfTexel({.ndotv = 0.5, .roughness = 0.5}, 4096);
```

#### Conventions (fixed; changing one changes every consumer)

| Item | Definition |
| --- | --- |
| NDF | GGX (Trowbridge-Reitz): `D(h) = alpha^2 / (pi ((alpha^2 - 1) (n.h)^2 + 1)^2)` |
| Roughness | `alpha = roughness^2` (perceptual roughness squared) |
| Visibility | Smith-GGX, HEIGHT-CORRELATED: `G2 = 2 NdotV NdotL / (NdotL sqrt(alpha^2 + (1 - alpha^2) NdotV^2) + NdotV sqrt(alpha^2 + (1 - alpha^2) NdotL^2))` (the form `1 / (1 + Lambda(V) + Lambda(L))`) |
| Fresnel | Schlick: `F = F0 + (1 - F0) Fc`, `Fc = (1 - VdotH)^5` |
| Approximation | Karis split sum; the prefiltered environment is assumed to be integrated with `N = V = R` |
| LUT image | `size x size`, `rg32f`, `ColorInterpretation::linear`, `AlphaMode::none`, one layer, one mip level |
| X axis | `NdotV`: texel column `x` is `NdotV = (x + 0.5) / size` |
| Y axis | roughness: texel row `y` is `roughness = (y + 0.5) / size`; ROW 0 (first in memory, the TOP of the image) is the LOWEST roughness |
| Channels | R = `A` (scale), G = `B` (bias) |

The shader contract is `vec2 ab = texture(lut, vec2(NdotV, roughness)).rg; vec3 specular_weight = F0 * ab.x + ab.y;` with `uv = (NdotV, roughness)` and no flip: image row 0 is the first row in memory as everywhere in Asset, and a Vulkan texture's `v = 0` addresses that first row. Sample with a linear filter and clamp-to-edge addressing (the texel centres are the sample points, so the first and last half texel are extrapolated by the clamp). Unlike some OpenGL tutorials that flip the V axis, no flip is needed; a consumer that stores roughness the other way round must flip itself.

#### The integral

With `V = (sqrt(1 - NdotV^2), 0, NdotV)`, `N = (0, 0, 1)`, half vector `H` and `L = 2 (V.H) H - V`:

```text
specular(V) = integral over L of f_r(L, V) NdotL dL,    f_r = D F G2 / (4 NdotL NdotV)
            = F0 * A + B
A = integral of (1 - Fc) f_r' NdotL dL      B = integral of Fc f_r' NdotL dL      f_r' = D G2 / (4 NdotL NdotV)
```

(`F = F0 + (1 - F0) Fc = F0 (1 - Fc) + Fc`: the part that multiplies `F0` is `1 - Fc`, the rest is `Fc`.) Sampling `H` from `pdf_H = D (n.h)` gives `pdf_L = D (n.h) / (4 V.H)`, so one sample contributes `f_r' NdotL / pdf_L = G2 VdotH / (NdotH NdotV)`:

```text
G_vis = G2 * VdotH / (NdotH * NdotV)
A = mean over the samples with NdotL > 0 of (1 - Fc) G_vis
B = mean over the samples with NdotL > 0 of Fc       G_vis
```

The sample loop (`integrateBrdfTexel`) visits `i = 0 .. sample_count - 1` in order: Hammersley point `(i / n, radicalInverse(i))`, `H` by `importanceSampleGgx`, `VdotH` (clamped to at most 1), `NdotL = 2 VdotH NdotH - NdotV`; a sample with `NdotL <= 0` (or `NdotH <= 0`, which cannot happen for `u2 < 1`) contributes 0 but still counts in the divisor `n` (the mean is over all samples). The sums are accumulated in binary64 in sample order and divided by `n`; each of `A` and `B` is rounded once to `float` when the texel is stored.

**Singularities.** The divisions are by `NdotH`, `NdotV`, and `NdotL sqrt(...) + NdotV sqrt(...)`. `u2 < 1` and the largest `u2` is `1 - 2^-32`, so `1 - u2 >= 2^-32` is exact and `cos^2(theta) = (1 - u2) / ((1 - u2) + alpha^2 u2)` is positive and at least about `2^-32 / (2^-32 + alpha^2)`: `NdotH > 0` (the code still skips a sample whose `NdotH` is not positive). `integrateBrdfTexel` clamps `NdotV` to `[kBrdfMinNdotV, 1]` and `roughness` to `[kBrdfMinRoughness, 1]` (both `2^-16`; NaN becomes the minimum), so `NdotV >= 2^-16`, `alpha >= 2^-32` and the denominator is at least `NdotV alpha > 0`. The first texel centre of a LUT of fewer than 32768 texels is `0.5 / size > 2^-16`, so the library's own LUT never reaches either clamp (the default `max_dimension` is 16384); the clamps matter only for direct calls of `integrateBrdfTexel`. `NdotV = 1` is exact (`sin = sqrt(max(0, 1 - NdotV^2)) = 0`).

#### Sampling definitions (private header `src/ibl_sampling.hpp`, shared with the specular prefilter)

All binary64; only `+ - * / sqrt floor` and the `sinPi`/`cosPi` series of `image_math.hpp` (no libm transcendental function).

* **Radical inverse (van der Corput)** `radicalInverseVdc(bits)`: the 32 bits reversed (the usual five-step swap network), times `2^-32`. Exact: the result is the binary fraction `0.b0 b1 ... b31`, for example `vdc(1) = 1/2`, `vdc(3) = 3/4`, `vdc(2^31) = 2^-32`, `vdc(2^32 - 1) = 1 - 2^-32`.
* **Hammersley** `hammersley({index, count})`: `(index / count, radicalInverse(index))`, both in `[0, 1)`; the division is correctly rounded. For `count = 8`: `u2 = 0, 1/2, 1/4, 3/4, 1/8, 5/8, 3/8, 7/8`.
* **GGX half vector** `importanceSampleGgxTangent(xi, alpha)` (tangent frame, normal `(0, 0, 1)`):
  `cos(theta) = sqrt((1 - u2) / (1 + (alpha^2 - 1) u2))`, `sin(theta) = sqrt(1 - cos^2(theta))`, `phi = 2 pi u1` with `cos(phi) = cosPi(2 u1)` and `sin(phi) = sinPi(2 u1)`, `H = (sin(theta) cos(phi), sin(theta) sin(phi), cos(theta))`. The expression inverts the cumulative distribution of `pdf = D cos(theta)` (the test integrates `D cos sin 2 pi` numerically with libm and finds `CDF(theta(u2)) = u2` to 1e-6). `alpha = 1` gives `cos(theta) = sqrt(1 - u2)`: `u = (1/4, 3/4)` gives `H = (0, sqrt(3)/2, 1/2)`.
* **Tangent frame** `makeTangentFrame(n)` for a unit `n`: the helper axis is `+x` when `|n.z| >= 0.999` and `+z` otherwise (a comparison of binary64 values: exact, no libm), `tangent = normalize(helper x n)`, `bitangent = n x tangent`; `tangent x bitangent = n`. For `n = (0, 0, 1)` the tangent is `(0, -1, 0)` and the bitangent `(1, 0, 0)`. `importanceSampleGgx(xi, alpha, n)` is `tangentToWorld(frame, importanceSampleGgxTangent(xi, alpha))`. The LUT uses the tangent form (its normal is fixed), so the frame rule does not affect the LUT bytes.

#### Accuracy and cost (measured)

Reference: an independent midpoint quadrature in the test, `4096 x 1024` points over `(u2, phi)` with libm (converged to 3e-4 against a `1024 x 256` grid), at the 16 points `NdotV, roughness in {0.25, 0.5, 0.75, 1}`. Maximum absolute error of `A` and `B` of the Hammersley estimator: 16 samples 0.096, 64 samples 0.035, 256 samples 0.0145, 1024 samples 0.0048, 4096 samples 0.0009. The error is not monotone point by point (the integrand has a kink where `NdotL` reaches 0); at `NdotV = 0.05`, `roughness = 0.5` it is still 0.004 at 1024 and 4096 samples and 2e-5 to 7e-4 from 16384 samples on, so 1024 samples are good to about 0.01 except near grazing angles, where more samples (or a larger LUT sampled with filtering) are advisable. Closed forms: at `roughness = 1/1024` the library is within 7e-8 of `(1 - (1 - NdotV)^5, (1 - NdotV)^5)` (the `alpha -> 0` limit, `G2 -> 1`, `H = N`); at `NdotV = 1`, `roughness = 1` (`alpha = 1`, `D = 1/pi`) the integral is exactly `A + B = 1 - ln 2 = 0.306853` and the library gives 0.306883 at 16384 samples. The comparison with published tables of the Karis LUT was NOT done: the tables of the original Karis and tutorial LUTs use a Schlick-GGX visibility (`k = alpha / 2`), a different `G` that this height-correlated one does not reproduce, and no table of the height-correlated form was at hand to copy values from; the quadrature (which uses the independent `1 / (1 + Lambda(V) + Lambda(L))` form of `G2`) and the closed forms are the reference.

Range: `A, B >= 0` exactly (every term is a product of non-negative numbers); `A + B` is the mean of `G_vis` and so at most 1 up to the estimator error. A single `G_vis` can exceed 1, so the test asserts `A + B <= 1 + 5e-3`; measured over sizes 1 to 32 and 1 to 1024 samples (16 or more): at most `1.00095`. No NaN or Inf was found in any texel.

Cost: `size^2 * sample_count` integrand evaluations, single threaded, about 50 to 55 ns each (optimised GCC): 64 x 64 x 128 takes 0.02 s, 128 x 128 x 512 0.34 s, 256 x 256 x 1024 2.7 s (one core of the development machine; unoptimised builds are several times slower). The result is `size^2 * 8` bytes (512 KiB at 256). There is no cancellation and no work limit: the size is limited by `BrdfLutOptions::limits`, the work is the application's choice.

#### Determinism

Designed to give the same bytes on every platform and compiler (only `+ - * / sqrt floor` and the fixed series; no parallelism; Asset is built with `-ffp-contract=off`; verified on x86-64 GCC only, not on Clang, AArch64 or 32-bit x87). `asset.ibl_brdf` pins FNV-1a hashes of three whole LUTs (16 x 16 with 64 samples, 32 x 32 with 128, 8 x 8 with 1024), which hold on the Nix GCC and on the Debian GCC of the verification container. The test built `-O2 -mfma -ffp-contract=off`, `-O3 -mavx2 -mfma -ffp-contract=off`, `-O0 -ffp-contract=off` and, as a control, `-O2 -mfma -ffp-contract=fast` gave the same hashes (as for the earlier CPU image functions the control does NOT differ, which only shows these cases are robust: the final rounding to float hides last-bit differences of the binary64 sums; `-ffp-contract=off` stays the rule).

#### Errors

`BrdfLutError` (category `terreate.asset.ibl_brdf`; values start at 1, append-only): `invalid_size` (size 0), `invalid_sample_count` (0). A size beyond `BrdfLutOptions::limits` is `DecodeError::dimension_exceeded` or `pixel_count_exceeded` (from `checkImageSize`, unchanged); a byte size that does not fit `std::size_t` is `ImageDataError::size_overflow`. All are reported before the result is allocated. Allocation failure throws `std::bad_alloc`.

#### Tests

`asset.ibl_brdf` (public API only): errors, the image properties, the texel and axis conventions (row 0 lowest roughness, column = NdotV, R = A, G = B), ranges for six sizes and five sample counts, the closed forms, convergence against the quadrature, input clamping, three golden hashes, a loose performance bound. `asset.ibl_sampling` (the private header, a documented exception of the include boundary check): the first values of the van der Corput sequence and bit reversal against the bit-by-bit definition, Hammersley for `count = 8`, the half vector for `alpha = 1` and `alpha = 1/2` at known points, unit length within `1e-15` and the hemisphere (down to `alpha = 2^-32`), the CDF check, orthonormal right-handed frames for axis-aligned, pole-near and random normals.

#### Not covered

The specular prefilter of environment maps, the irradiance (SH) part, the GPU upload of the LUT and of environments and the example are the other parts of #290 (all implemented, see the table at the top of this section). The LUT is for a single-scattering GGX with Schlick Fresnel: no multiple-scattering compensation (Kulla-Conty), no anisotropy, no clear coat or sheen, no Fresnel model other than Schlick, no LUT for a different `NdotV` or roughness mapping, no 16-bit or compressed output (convert with `convertImage`), no cancellation and no work limit, and no GPU-side generation. A shader that wants the LUT as a texture needs the (later) upload part or `asset_graphics` image upload of the `rg32f` image.

### Specular prefilter

`<terreate/asset/ibl_specular.hpp>`: `prefilterSpecular(cube, options) -> Result<ImageData>` computes the first sum of the split-sum approximation (Karis 2013): the environment convolved with a GGX lobe, stored as a roughness mip chain of one cube. It is the CPU reference (single threaded, deterministic); the BRDF part is [the LUT](#split-sum-brdf-integration-lut).

```cpp
#include <terreate/asset/ibl_specular.hpp>

namespace asset = terreate::asset;

const std::array<std::uint32_t, 6> samples{0, 64, 128, 256, 256, 512}; // entry 0 is not used
asset::SpecularPrefilterOptions options(std::nullopt /* no clamp */, asset::DecodeLimits{});
options.mip_count = 6;
options.base_face_size = 128;
options.sample_counts = samples;
options.roughness_mapping = asset::RoughnessMipMapping::linear_in_mip;
options.sequence_offset = 0;
options.max_output_bytes = 64ULL << 20;
options.max_total_samples = 1ULL << 28;
auto prefiltered = asset::prefilterSpecular(environment_cube, options); // Result<ImageData>
```

**Input and output.** The input is ONE cube (6 layers, depth 1, square, `rgba32f`, `linear`; a cube array is `invalid_cube`, `convertImage` first for other formats); only level 0 is read and the alpha is ignored. The result is `rgba32f`, `linear`, `AlphaMode::none`, `base_face_size` squared, 6 layers (order +X, -X, +Y, -Y, +Z, -Z, layer = face), `mip_count` levels, tightly packed with `packedLayout` (so it passes `validate`), alpha 1 in every texel, empty `custom` and `unsupported`. Level `m` has the side `max(1, base_face_size >> m)`: the `mipExtent` rule of `ImageData` (floor, never below 1), not a power-of-two rule; `mip_count` is at most `maxMipLevels`. `base_face_size` is independent of the input size.

**Roughness and mip (D3, D5).** `RoughnessMipMapping::linear_in_mip` (the only mapping; it is an enumeration so that others, for example a perceptual one, can be appended): `roughness = mip / (mip_count - 1)`, so level 0 is roughness 0, the last level is roughness 1, and `mip_count = 2` gives roughness 1 for level 1; `mip_count = 1` has only level 0. The GGX parameter is `alpha = roughness^2` (Karis; fixed, not an option). A shader that knows `mip_count` samples the result with `textureLod(prefiltered, R, roughness * float(mip_count - 1))`, which is the inverse of the mapping (the trilinear filter between two levels is the shader's choice of interpolation between two roughnesses).

**Level 0.** The input itself. If `base_face_size` equals the input's face size, level 0 is a byte-exact copy of the RGB (with the clamp below, `min(channel, m)`); otherwise the input is resampled by one bilinear evaluation of the input at the direction of every texel centre (point evaluation, with the neighbour addressing below; there is no prefiltering, so a large reduction aliases: reduce the environment first with a resize filter if that matters). Alpha is 1 in both cases.

**Level `m >= 1`, for every texel (formulas).** `N` is the unit direction of the texel centre (`cubeDirection` at `((x + 0.5) / size, (y + 0.5) / size)`, normalized with one `sqrt`), and `V = R = N` (the standard split-sum assumption: the lobe is not stretched at grazing angles and the view direction equals the normal). For the sample `i` of `sample_counts[m]` (the Hammersley index `k = sequence_offset + i` of a set of `n = sample_counts[m]` points: `xi = (k / n, radicalInverse(k))`, the same sequence as the BRDF LUT):

```
H = importanceSampleGgx(xi, alpha, N)        (GGX half vector in the tangent frame of N, see "Sampling definitions")
L = 2 (V.H) H - V                            (the reflection of V about H)
w = N.L                                      (samples with N.L <= 0 are skipped)
result = sum(c(L_i) w_i) / sum(w_i)
```

`c(L)` is the radiance of the INPUT cube at `L`: level 0 only (a bilinear evaluation, below). The half vectors are drawn from `pdf(H) = D(H) (N.H)` and the reflection maps that to a density `p(L)` of `L` that is symmetric about `N`, so the sample positions already carry `p`: the plain weighted average `sum(c w) / sum(w)` estimates `integral c(L) N.L p(L) dL / integral N.L p(L) dL` and no division by a pdf appears. The denominator is part of the estimator (it is not 1 in general). If every sample of a texel is skipped, the sum of weights is 0 and the result is the bilinear radiance at `N` itself (a defined, finite fallback; with `sequence_offset = 0` the first sample is `H = N` and always counts, so it only occurs with an offset and few samples).

**The estimator and its bias.** This is a ratio of two Monte Carlo (quasi Monte Carlo, Hammersley) sums, a self-normalized estimator: it is consistent and has an O(1/n) bias, but it reproduces a constant environment EXACTLY (`sum(L w) / sum(w) = L` whatever the samples; measured: the maximum deviation over every texel of every mip, four configurations, is exactly 0 after the rounding to float, independent of the sample counts and the offset). Two further sources of error exist and are not corrected: the bilinear fetch of level 0 of the input (an O(h^2) smoothing of the environment, of the order of 1e-3 relative for a smooth function at 32 texels; measured in the test) and the point sampling of a source that is much sharper than the sample spacing (noise, below). There is NO source mip selection: Krivanek and Colbert's PDF based selection of the source level (which removes most of the noise of small sample counts and of bright sharp features) is a later option; the initial version samples level 0 only, so the cost is `6 size^2 n` samples per level and a small `n` on a high contrast environment is noisy (see convergence).

**Clamp (`max_radiance`).** `std::nullopt` or a finite value above 0 (the choice is explicit, as for the SH projection). Every colour channel of every texel READ FROM THE INPUT is replaced by `min(channel, max)` before use, at every level including level 0 (one rule: level 0 is the clamped copy). It is per channel, so the hue of a clamped texel changes; negative stored values are not changed. The clamp is the usual remedy for a firefly (a sun texel of 1e4 makes the rough levels speckle); without a source mip selection a single bright texel is visible in every texel whose lobe reaches it.

**Seams.** The bilinear evaluation uses `cubeFaceCoordinate` for the face and position of `L` and takes a tap beyond a face edge from the neighbouring face by the table of the [cubemap conversion](#cubemap-conversion-324) (`src/cube_addressing.hpp`, the same table that `cubeToEquirectangular` uses; moved out of `image_cube.cpp` unchanged so that both share one copy), the two texels of a corner tap with weight 1/2 each. The result is continuous across the seams: the tests compare every texel including the edges with the function the cube was sampled from.

**Limits and errors.** Everything is checked before the result is allocated or any filtering starts: `validate(cube)` (its `ImageDataError`), `invalid_option` (`base_face_size` 0, a `roughness_mapping` that is not an enumerator, a `max_radiance` that is not finite and above 0), `invalid_mip_count` (0, or above `maxMipLevels` of the base size), `invalid_sample_counts` (the size is not `mip_count`), then level by level from 1 up `invalid_sample_counts` (an entry of 0; entry 0 is not used) or `invalid_option` (`sequence_offset + sample_counts[m] - 1` above 2^32 - 1), the `DecodeLimits` for the base size and for the input size (`DecodeError`), `invalid_cube`, `invalid_interpretation`, `unsupported_format`, `size_overflow` (a face above 2^30, a total sample count that does not fit 64 bits), `ImageDataError::size_overflow` (a result that does not fit `std::size_t`), `output_too_large` (the bytes of the result, `16` per texel, above `max_output_bytes`), `sample_limit_exceeded` (the sum over the levels `m >= 1` of `6 size_m^2 sample_counts[m]` above `max_total_samples`; the `6 base^2` fetches of the resampling of level 0 are bounded by `max_output_bytes` and not counted), `non_finite_input` (a NaN or infinite R, G or B texel of level 0; the whole level is scanned first, in the order of the faces, nothing is returned). `max_output_bytes` and `max_total_samples` have no defaults (they start at 0, which allows nothing). The four IblError values added are `invalid_mip_count`, `invalid_sample_counts`, `output_too_large` and `sample_limit_exceeded`, appended at the end of the enumeration.

**Determinism.** As the other CPU parts: binary64, only `+ - * / sqrt floor` and the series of `image_math.hpp` (no libm transcendental function), the fixed order level, face, row, column, sample, no threads, `-ffp-contract=off` (Asset). The result is rounded once to `float` per channel. `asset.ibl_specular` pins FNV-1a hashes of the full output bytes of three configurations (an 8 texel input to a base of 8 with four levels; a 13 texel input to a base of 6 with a clamp and an offset; a 5 texel input of values up to 1e6 to a base of 10 with four levels); they hold on the Nix GCC and on the Debian GCC of the verification container. Built `-O2 -mfma -ffp-contract=off`, `-O3 -mavx2 -mfma -ffp-contract=off` and `-O0` they gave the same hashes; as a control, `-O2 -mfma -ffp-contract=fast` ALSO gave the same hashes (the output is rounded to float, which hides the last bits of the binary64 sums, as in the glyph and image tests; unlike the SH hashes, which cover binary64 values and changed). The rule stays `-ffp-contract=off`; this control only shows that these three cases are robust to it. Verified on x86-64 GCC only.

**Measured (one core of the development machine, GCC `-O2`).** About 60 ns per sample (a sample is one GGX half vector, one reflection, one bilinear fetch of four taps): a filtered level of `128 x 128 x 6` texels takes 0.38 s with 64 samples and 1.5 s with 256 samples; `256 x 256 x 6` takes 1.6 s with 64 and 6.4 s with 256. A whole chain is dominated by its first filtered level (level 1 has a quarter of the texels of level 0 and every further level a quarter of the previous one), so with equal sample counts the chain costs about 4/3 of level 1: base 256 (level 1 is `128^2`) with 64 samples at every level is about 0.5 s. Unoptimised builds are several times slower. The memory is the result (`16` bytes per texel, about `4/3 x 6 x base^2 x 16`: 8.4 MiB at base 256) and no other buffer.

**Convergence and noise (measured in `asset.ibl_specular`).** The error of the estimator against the same function with 8192 samples (a spot of radiance 31 on a floor of 1, a 16 texel cube, levels of roughness 0.5 and 1, rms over all texels and channels): 16 samples 0.41 (largest texel error 3.7), 64 samples 0.113 (0.92), 256 samples 0.017 (0.22), 1024 samples 0.0030 (0.040): a factor 4 to 7 per factor 4 in samples, better than the factor 2 of plain Monte Carlo, as expected from a low discrepancy sequence on an integrand that is smooth apart from the spot. The consequence is that a small `sample_counts` is not a cheaper version of the same image: on a sharp, bright feature 64 samples leave visible lumps. A rule of thumb from these numbers: use at least 256 samples for the rough levels of a high dynamic range environment and 64 is acceptable only for a smooth sky; the counts of the low-roughness levels can be smaller (the lobe is narrow and the samples concentrate in it) but that is a trade-off the library does not decide.

**Energy (measured).** A bright spot (`50 cos^400`, about 3 degrees wide, 32 texel cube; `asset.ibl_specular`): the sum of `value * solid angle` of level `m` divided by that of the input is 1.004, 0.984, 1.009, 0.916 for roughness 0.25, 0.5, 0.75, 1 with 512 samples; with 4096 samples 1.0007, 1.0003, 1.0001, 0.987, and with 32768 samples 1.0000, 1.0013, 1.0005, 0.989. So the filter conserves energy (the lobe about `N` is symmetric, and the quotient above normalizes it); the deviation at 512 samples is the noise of a narrow source, and the remaining 1% at roughness 1 is the quadrature of a 2 x 2 texel level (24 texels for the whole sphere), not the estimator. The test asserts 3% for roughness up to 0.75 and 12% at roughness 1 (512 samples) and that the maximum texel decreases with every level (8.55, 1.30, 0.39, 0.29 for an input maximum of about 50).

**Symmetry.** With one sample per texel the result is the bilinear fetch at `N` and is exactly symmetric (mirror deviation 0, permutation of axes 2e-7). With 256 samples the tangent frame of a texel is built from its own `N` (the sample set is not mirrored with the environment), so the symmetry holds up to the estimator noise: a mirror symmetric environment deviates by at most 0.028, one symmetric under `x <-> z` by 0.071 (values up to about 6), and a +X/-X mirrored input gives the mirrored output within 0.017 (values up to about 5). The test bounds these by 0.1.

**Not covered.** Source level selection (Krivanek and Colbert) and any variance reduction (the first version is plain importance sampling of level 0); the stretching of the lobe at grazing angles and the view dependent lobe (`N = V = R`); GPU generation (a compute version is a later change; this function is the reference); `rgba16f` or RGB9E5 output (the result is `rgba32f`, 16 bytes per texel; convert with `convertImage` for 16-bit); cube arrays and a more efficient fixed set of sample counts per mip (the counts are the caller's, one per level); multiple-scattering compensation; the diffuse term (use the [SH9 irradiance](#diffuse-irradiance-spherical-harmonics-sh9)); colour management and exposure (#291); the upload of the cube to the GPU (a later part of #290). Roughness mappings other than linear in the mip index (the enumeration is open for them).

#### Tests

`asset.ibl_specular` (public API only; it links Asset alone): a uniform environment is reproduced exactly in every texel of every level for four configurations (different counts, offsets, a clamp); level 0 (byte-exact copy of RGB for equal sizes, the clamped copy, bilinear resampling to 8, 16, 32 and 48 texels of a smooth function: at most 9.4e-4, and a uniform upsampling); the result structure (`validate`, format, extent, tight table, the floor rule for an odd base, input unchanged, only level 0 of the input read); every option and shape error with the error order, exact limits (`max_total_samples` and `max_output_bytes` by one), overflow, the NaN/Inf texels; a padded, reordered input layout; the roughness mapping (`mip_count = 2` has roughness 1 at level 1, and a libm oracle that re-implements the formulas and tells a roughness 30% smaller apart: maximum deviation 4e-4 at 256 samples for the smooth function); the energy and maximum of a bright spot; the symmetry and mirror tests; the convergence against an 8192-sample reference; the zero-weight fallback; the clamp (a firefly of 5000 with and without; per channel; negative values); three golden hashes; a loose performance bound.

### IblData: the consumption contract

`<terreate/asset/ibl_data.hpp>`: `IblData` is the whole input of image-based lighting as GPU-free plain data, so that a renderer, a tool or a test passes one value instead of five. Nothing else depends on it: `projectRadianceSh9`, `prefilterSpecular` and `integrateBrdfLut` stay usable without it, and an application that makes its own lighting data can fill the struct or skip it. The upload is in [Image-based lighting on the GPU](asset_graphics_ibl.md).

```cpp
#include <terreate/asset/ibl_data.hpp>

namespace asset = terreate::asset;

// By hand: the required members are constructor arguments (no default intensity or rotation).
asset::IblData data(std::move(specular_cube), asset::RoughnessMipMapping::linear_in_mip,
                    std::move(brdf_lut), /*intensity*/ 1.0, asset::kIdentityRotation);
data.irradiance_sh = convolved;          // the IRRADIANCE E(n) (see below)
auto ok = asset::validate(data);         // named errors, nothing repaired

// Or from an environment cube with the CPU functions of this section, options as they are:
const asset::IblBuildOptions options(sh_options, specular_options, brdf_options, 1.0,
                                     asset::kIdentityRotation);
auto built = asset::buildIblData(environment, options);
```

| Member | Meaning |
| --- | --- |
| `irradiance_sh` (optional) | `Sh9Coefficients` of the cosine-convolved IRRADIANCE: `evaluateSh9(*irradiance_sh, n) = E(n)`, not `E / pi`, not radiance. The type is the same for the three, so `validate` cannot tell them apart: the member name is the contract (a value that is a projection without `convolveCosineSh9` is accepted and wrong). |
| `irradiance_cube` (optional) | The same `E(n)` as an `rgba32f` linear six-layer cube, any mip count, kept as given. Asset has no function that makes one; it comes from the application. |
| `specular_cube`, `specular_mip_count` | The result of `prefilterSpecular`; the count must equal the cube's `mip_levels` (it is recorded so that a consumer maps roughness to a level without opening the image; the constructor takes it from the cube). |
| `roughness_mapping` | `RoughnessMipMapping`: with `linear_in_mip`, `lod = roughness * (specular_mip_count - 1)`. |
| `brdf_lut` | The result of `integrateBrdfLut`: `rg32f`, linear, square, one layer, one level, R = A, G = B. |
| `intensity` | An application-owned scalar, finite and at least 0, multiplied into BOTH the diffuse and the specular environment light. No default (a constructor argument): Asset has no exposure (#291). |
| `rotation` | A proper rotation, 3x3, row-major (see below). |

At least one of `irradiance_sh` and `irradiance_cube` is required (`IblError::missing_irradiance`); both may be present, and which one a shader reads is the application's choice.

**Rotation convention.** `rotation` is a matrix `R` stored row-major: `rotation[3 * i + j]` is row `i`, column `j`. The shader computes `d_env = R * d_world` (`rotateDirection` does it on the CPU) from the world direction (the normal for the diffuse term, the reflection vector for the specular term) and looks up the environment with `d_env`, in the direction space of the cube (the Vulkan cube map space of `cubeDirection`, the same as for `evaluateSh9`). So `R` maps world directions into the environment's own frame, the identity leaves the environment as stored, and the environment as seen from the world is rotated by `R^T`. The rule is the same for the cube lookups and for `evaluateSh9(*irradiance_sh, R * n)`. Asset never rotates any stored data: the cubes and the coefficients stay in the environment's own frame, which is why the rotation is a value that an application can change every frame at no cost. Validity: every entry finite, `|R R^T - I| <= kRotationTolerance` per entry and `|det R - 1| <= kRotationTolerance` with `kRotationTolerance = 1e-6` (a rotation stored in `float` has an error of about 1e-7 and passes; a scale, a shear or a mirror, determinant -1, is `IblError::invalid_rotation`). A mirror is refused on purpose: it would flip the handedness of the lookup silently.

**`validate(const IblData&)`** reports the first violation, in this order: `specular_cube` (its `ImageDataError`, then `invalid_cube` for a layer count other than 6, a non-square face or depth above 1; `unsupported_format` unless `rgba32f`; `invalid_interpretation` unless linear (a float image cannot be anything else, so this one is a second line of defence, tested only through the order)); `mip_count_mismatch`; `invalid_option` for a `roughness_mapping` that is not an enumerator; `missing_irradiance`; the irradiance cube (the same rules, any mip count); non-finite SH coefficients (`non_finite_input`); `brdf_lut` (`ImageDataError`, then `invalid_brdf_lut` for anything but a square linear `rg32f`, one layer, one level); `invalid_intensity`; `invalid_rotation`; and last a scan of every texel component of the cubes and the LUT (`non_finite_input`; row padding is not read). The detail of the error names the member. It reads every texel once, so it is a function for load time, not for a frame.

**`buildIblData(environment, IblBuildOptions)`** runs the three functions of this section with the option structures it is given and nothing else: `projectRadianceSh9` then `convolveCosineSh9` (the result is `irradiance_sh`), `prefilterSpecular` (its `roughness_mapping` is recorded) and `integrateBrdfLut`; `irradiance_cube` stays empty. `IblBuildOptions` has no default constructor: the SH, prefilter and LUT options (each with its own required members), `intensity` and `rotation` are all arguments. Their errors are returned unchanged; `intensity` and `rotation` are checked FIRST, before the expensive steps, and `validate` of the result last. It adds no policy, it is a convenience (about the length of the code an application would write) and it is included because the three calls plus the matching of `mip_count` and `roughness_mapping` is where a consumer would otherwise make a mismatch. Cost: the sum of the three functions (the projection reads level 0 only; pass a 64 or 128 px cube, see the SH9 cost note).

**Errors added to `IblError`** (appended, values 12 to 16): `missing_irradiance`, `mip_count_mismatch`, `invalid_brdf_lut`, `invalid_intensity`, `invalid_rotation`.

Tests: `asset.ibl_data` (public API only; it links Asset alone): the constructor and `kIdentityRotation`; the rotation convention by hand (`x` goes to `y` for the 90 degree rotation about `z`, rows are rows) and the validity rules (identity, rotations, a float-rounded one, one inside and one outside the tolerance, a scale, zero, a mirror, a permutation mirror, a shear, NaN, infinity); intensity (0, 1, 1e30; negative, NaN, infinity); every rule of the specular cube, the irradiance cube, the SH coefficients and the LUT, positive and negative; NaN and infinite texels in every image (the last mip of the last face, a padded row with NaN in the padding, which is valid, and NaN inside it, which is not); the order of the checks; `buildIblData` against the three functions it forwards to (byte-exact), the uniform environment of radiance 2 giving `E = 2 pi`, a rotation recorded without changing any data, and every error path including the check order; the error values.
