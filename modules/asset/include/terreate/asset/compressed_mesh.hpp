#ifndef TERREATE_ASSET_COMPRESSED_MESH_HPP
#define TERREATE_ASSET_COMPRESSED_MESH_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/asset/mesh_data.hpp>

namespace terreate::asset {

/// The geometry limits of one compressed-mesh decode. They are checked before the
/// geometry is decoded or allocated, from what the compressed header declares, so a few
/// hostile bytes cannot ask for gigabytes. Raising a limit is the application's explicit act.
struct CompressedMeshLimits {
  /// The most vertices (points) one compressed mesh may declare: 4194304.
  std::uint64_t max_vertices = 4'194'304ULL;
  /// The most indices (3 per triangle) one compressed mesh may declare: 25165824.
  std::uint64_t max_indices = 25'165'824ULL;
  /// The most attributes a compressed mesh may contain (decoded or not): 16.
  std::uint32_t max_attributes = 16;
  /// The most bytes of decoded attribute data and indices, as estimated from the declared
  /// counts and attribute formats before decoding: 512 MiB.
  std::uint64_t max_decoded_bytes = 512ULL * 1024 * 1024;
};

/// One attribute the caller wants from a compressed mesh.
struct CompressedMeshAttribute {
  /// The key the decoded stream gets in the MeshData.
  AttributeKey key{};
  /// The identifier of the attribute inside the compressed data (for Draco: its unique id;
  /// for glTF KHR_draco_mesh_compression: the value in the extension's `attributes` map).
  std::uint32_t id = 0;
  /// The name the source format gives it (for example `TEXCOORD_0`), for messages only.
  std::string source_name{};
};

/// What a glTF decoder asks of an application-provided compressed-mesh decoder. Valid for the
/// duration of the call only.
struct CompressedMeshRequest {
  /// The compressed bytes (borrowed for the call) and their identity.
  DecodeInput input{};
  /// The topology of the result. The decoder produces the triangles of the compressed mesh as
  /// a triangle list (`PrimitiveTopology::triangle_list`); other values are refused.
  PrimitiveTopology topology = PrimitiveTopology::triangle_list;
  /// The attributes to decode; others in the data are not returned.
  std::vector<CompressedMeshAttribute> attributes{};
  /// The decode limits in force (the input size is checked against them).
  DecodeLimits limits{};
  /// The geometry limits in force.
  CompressedMeshLimits geometry_limits{};
};

/// The result of a compressed-mesh decode.
struct CompressedMeshResult {
  /// The decoded mesh: the requested streams (float32), indices, topology. Not validated
  /// against any accessor; the caller does that.
  MeshData mesh{};
  /// Notes about the decode (for example that a quantized attribute was dequantized).
  std::vector<DecodeDiagnostic> diagnostics{};
  /// Parts of the data that were not represented.
  std::vector<UnsupportedFeature> unsupported{};
};

/// The compression mode of a meshopt-compressed buffer view (glTF `EXT_meshopt_compression`,
/// also spelled `KHR_meshopt_compression`).
enum class MeshoptMode : std::uint8_t {
  /// Vertex attribute data: `count` elements of `stride` bytes (`stride` a multiple of 4, at
  /// most 256).
  attributes,
  /// A triangle index list: `count` indices (a multiple of 3) of `stride` 2 or 4 bytes.
  triangles,
  /// An index sequence: `count` indices of `stride` 2 or 4 bytes.
  indices,
};

/// The filter applied to the decoded bytes of a meshopt-compressed buffer view (modes
/// `attributes` only).
enum class MeshoptFilter : std::uint8_t {
  /// No filter.
  none,
  /// Octahedral unit vectors (`stride` 4 or 8).
  octahedral,
  /// Quaternions (`stride` 8).
  quaternion,
  /// Exponential floating-point data (`stride` a multiple of 4).
  exponential,
  /// YCoCg colors (`stride` 4 or 8; named by `KHR_meshopt_compression`, accepted for both
  /// spellings).
  color,
};

/// What a glTF decoder asks of an application-provided meshopt decoder: decode ONE compressed
/// buffer view into the `count * stride` bytes that stand in for the view's own data. Valid for
/// the duration of the call only.
struct MeshoptBufferRequest {
  /// The compressed bytes (borrowed for the call) and their identity.
  DecodeInput input{};
  /// How the bytes are compressed.
  MeshoptMode mode = MeshoptMode::attributes;
  /// The filter applied after decoding.
  MeshoptFilter filter = MeshoptFilter::none;
  /// The number of elements (vertices or indices) the data decodes to.
  std::uint64_t count = 0;
  /// The size in bytes of one element.
  std::uint32_t stride = 0;
  /// The decode limits in force (the input size is checked against them).
  DecodeLimits limits{};
  /// The most decoded bytes the decoder may allocate (`count * stride` is checked against it
  /// before anything is allocated).
  std::uint64_t max_output_bytes = 512ULL * 1024 * 1024;
};

/// The result of a meshopt buffer decode.
struct MeshoptBufferResult {
  /// The decoded bytes: exactly `count * stride` of them, filtered.
  std::vector<std::byte> bytes{};
  /// Notes about the decode.
  std::vector<DecodeDiagnostic> diagnostics{};
};

} // namespace terreate::asset

#endif // TERREATE_ASSET_COMPRESSED_MESH_HPP
