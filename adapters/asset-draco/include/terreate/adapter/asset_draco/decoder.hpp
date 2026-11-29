#ifndef TERREATE_ADAPTER_ASSET_DRACO_DECODER_HPP
#define TERREATE_ADAPTER_ASSET_DRACO_DECODER_HPP

#include <cstdint>
#include <string_view>
#include <system_error>

#include <terreate/asset/compressed_mesh.hpp>
#include <terreate/asset/decode.hpp>
#include <terreate/core/result.hpp>

/// The Draco Adapter (#475): decodes a Draco-compressed triangle mesh from a byte source into
/// a CPU-side `asset::MeshData`. libdraco is a private backend: no public header includes a
/// Draco header and the Adapter depends on Asset (and Core) only, not on the glTF Adapter. It
/// is what an application wraps as the Draco decode callable of the glTF Adapter
/// (`asset_gltf_cgltf::DracoDecoderView`); both use the `asset::CompressedMesh*` types.
///
/// Draco has a history of hostile-input vulnerabilities, so the input is treated as hostile:
/// the geometry limits (`asset::CompressedMeshLimits`) are checked before the geometry is
/// decoded, from the counts the header declares, and again, per attribute, before the
/// attribute data is allocated. The architecture page lists exactly what is bounded before
/// and what only after decoding.
///
/// The Adapter is built only against Draco 1.5.8 or newer (older versions have an unbounded
/// orientation count in the texture-coordinate prediction decoder that no limit can bound);
/// CMake refuses an older Draco.
///
/// Supported: triangle meshes (sequential and edgebreaker encodings, bitstream 2.0 to 2.2),
/// returned as a triangle list; attributes of any numeric type, converted to float32 (a
/// quantized attribute is returned dequantized, with a diagnostic). Not supported (named
/// errors): point clouds, bitstreams older than 2.0, geometry with Draco metadata.
namespace terreate::adapter::asset_draco {

/// The mesh encoding method named in a Draco header.
enum class DracoMethod : std::uint8_t {
  /// Sequential encoding (faces stored as an index list).
  sequential = 0,
  /// Edgebreaker encoding (the usual one).
  edgebreaker = 1,
};

/// What the header of a Draco mesh declares, read without decoding or allocating.
struct DracoHeaderInfo {
  /// The bitstream version.
  std::uint8_t version_major = 0;
  /// The bitstream minor version.
  std::uint8_t version_minor = 0;
  /// The encoding method.
  DracoMethod method = DracoMethod::edgebreaker;
  /// The number of triangles declared.
  std::uint32_t faces = 0;
  /// The number of points (sequential) or encoded vertices (edgebreaker) declared. A decoded
  /// mesh may have more points than encoded vertices (attribute seams duplicate vertices).
  std::uint32_t points = 0;
};

/// Reads the header of a Draco triangle mesh and the counts that follow it, from at most the
/// first few dozen bytes; allocates nothing and never reads past `bytes`.
///
/// Fails with DracoDecodeError::malformed_draco (not Draco, truncated) or
/// DracoDecodeError::unsupported_draco (point cloud, unknown method, bitstream older than 2.0
/// or newer than 2.2, metadata).
[[nodiscard]] auto inspectDracoHeader(asset::ByteView bytes) -> terreate::Result<DracoHeaderInfo>;

/// The failures specific to this Adapter. Limit failures on the input size are the shared
/// `asset::DecodeError::input_too_large`. Values start at 1; new values are appended. The
/// `Error::detail` names the reason.
enum class DracoDecodeError : std::uint8_t {
  /// The input is empty, truncated, not Draco, or Draco's decoder rejected it.
  malformed_draco = 1,
  /// The input is valid Draco that this Adapter does not decode: a point cloud, an unknown
  /// encoding method or bitstream version, geometry with metadata, or a topology other than
  /// a triangle list was requested.
  unsupported_draco,
  /// A geometry limit (`asset::CompressedMeshLimits`) is exceeded: vertices, indices,
  /// attributes or the estimated decoded bytes. Nothing was decoded or allocated beyond it.
  limit_exceeded,
  /// A requested attribute id is not in the data, or an id is requested twice.
  missing_attribute,
  /// A requested attribute has a component count its key does not allow, or an attribute has
  /// more than 16 components.
  invalid_attribute,
  /// An allocation failed, or Draco's decoder threw.
  out_of_memory,
};

/// The category of DracoDecodeError codes (name "terreate.adapter.asset_draco").
[[nodiscard]] auto draco_decode_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a DracoDecodeError.
[[nodiscard]] auto make_error_code(DracoDecodeError error) noexcept -> std::error_code;

/// Decodes the Draco triangle mesh in `request.input.bytes` into a mesh with the attributes
/// `request.attributes` asks for.
///
/// The order is fixed: the input size (`asset::checkInputSize`), the header and the declared
/// counts against `request.geometry_limits` (and an estimate of the decoder's own working
/// memory), the decode, in which the attribute count, component counts and the estimated
/// attribute bytes are checked before any attribute data is allocated, and last the
/// conversion of the requested attributes to float32 streams and the index buffer (16-bit
/// when the point count allows, otherwise 32-bit). Every index of the result is below the
/// point count. The result is a triangle list; the point count is the decoded mesh's, which
/// may differ from the number of vertices of the source mesh.
///
/// A hostile, truncated or corrupt input fails with a named error; it never reads outside
/// the input. Thread-safe: no global state.
[[nodiscard]] auto decodeDracoMesh(const asset::CompressedMeshRequest &request)
    -> terreate::Result<asset::CompressedMeshResult>;

} // namespace terreate::adapter::asset_draco

namespace std {
/// Lets DracoDecodeError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::adapter::asset_draco::DracoDecodeError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_DRACO_DECODER_HPP
