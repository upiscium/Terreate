#ifndef TERREATE_ADAPTER_ASSET_MESHOPT_DECODER_HPP
#define TERREATE_ADAPTER_ASSET_MESHOPT_DECODER_HPP

#include <cstdint>
#include <system_error>

#include <terreate/asset/compressed_mesh.hpp>
#include <terreate/asset/decode.hpp>
#include <terreate/core/result.hpp>

/// The meshoptimizer Adapter (#476): decodes one meshopt-compressed buffer (the data of a glTF
/// `EXT_meshopt_compression` / `KHR_meshopt_compression` buffer view) from memory into the
/// bytes that stand in for the buffer view. meshoptimizer is a private backend: no public header
/// includes a meshoptimizer header and the Adapter depends on Asset (and Core) only, not on the
/// glTF Adapter. It is what an application wraps as the meshopt decode callable of the glTF
/// Adapter (`asset_gltf_cgltf::MeshoptDecoderView`); both use the `asset::MeshoptBuffer*` types.
///
/// The input is treated as hostile. The meshoptimizer decoders are documented as safe for
/// untrusted input (they never read or write outside the given buffers, and may produce garbage
/// data), but they cannot know the limits of the application, so this Adapter checks the input
/// size, the mode, filter, stride and count combination, and the output size
/// (`count * stride`, computed without overflow) against `asset::MeshoptBufferRequest`'s limits
/// before it allocates anything.
///
/// Supported: the modes ATTRIBUTES, TRIANGLES and INDICES, and the filters NONE, OCTAHEDRAL,
/// QUATERNION, EXPONENTIAL and COLOR (the last is named by `KHR_meshopt_compression`).
namespace terreate::adapter::asset_meshopt {

/// The failures specific to this Adapter. A too large input is the shared
/// `asset::DecodeError::input_too_large`. Values start at 1; new values are appended. The
/// `Error::detail` names the reason.
enum class MeshoptDecodeError : std::uint8_t {
  /// The input is empty or truncated, meshoptimizer's decoder rejected it, or the mode, filter,
  /// stride and count do not go together (for example a stride that is not a multiple of 4 for
  /// ATTRIBUTES, a triangle count that is not a multiple of 3, a filter on an index buffer, a
  /// count of 0).
  malformed_meshopt = 1,
  /// The mode or filter is not one this Adapter knows.
  unsupported_meshopt,
  /// `count * stride` is larger than `asset::MeshoptBufferRequest::max_output_bytes` (or does
  /// not fit 64 bits or the address space). Nothing was allocated.
  limit_exceeded,
  /// An allocation failed.
  out_of_memory,
};

/// The category of MeshoptDecodeError codes (name "terreate.adapter.asset_meshopt").
[[nodiscard]] auto meshopt_decode_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a MeshoptDecodeError.
[[nodiscard]] auto make_error_code(MeshoptDecodeError error) noexcept -> std::error_code;

/// Decodes the compressed bytes in `request.input.bytes` into exactly `count * stride` bytes.
///
/// The order is fixed: the input size (`asset::checkInputSize`), the mode, filter, stride and
/// count combination, the output size against `request.max_output_bytes`, then the allocation,
/// the decode and the filter. A hostile, truncated or corrupt input fails with a named error;
/// it never reads outside the input. The indices of a TRIANGLES or INDICES result are not
/// checked against any vertex count (the caller does that). Thread-safe: no global state.
[[nodiscard]] auto decodeMeshoptBuffer(const asset::MeshoptBufferRequest &request)
    -> terreate::Result<asset::MeshoptBufferResult>;

} // namespace terreate::adapter::asset_meshopt

namespace std {
/// Lets MeshoptDecodeError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::adapter::asset_meshopt::MeshoptDecodeError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_MESHOPT_DECODER_HPP
