#ifndef TERREATE_ADAPTER_ASSET_BASISU_TRANSCODER_HPP
#define TERREATE_ADAPTER_ASSET_BASISU_TRANSCODER_HPP

#include <cstdint>
#include <system_error>

#include <terreate/asset/compressed_image.hpp>
#include <terreate/asset/ktx2.hpp>
#include <terreate/core/result.hpp>

/// The Basis Universal Adapter (#325 step 2): transcodes the Basis Universal data of a parsed
/// KTX2 file (`asset::CompressedImageSource`, from `asset::parseKtx2`) into the GPU block format
/// the **application** chooses (`asset::CompressedImageData`). Basis Universal is a private
/// backend: no public header includes a Basis Universal header, the installed package needs
/// nothing from it, and the Adapter depends on Asset (and Core) only.
///
/// The application picks the target, normally from what the device supports
/// (`graphics::firstSupportedFormat` / `queryFormatProperties`), and picks the time: nothing is
/// transcoded while a file is parsed or loaded. The Adapter never falls back to another format:
/// a target that does not fit the source is `BasisuTranscodeError::unsupported_target`, and the
/// uncompressed `rgba8` target exists only when the application asks for it.
///
/// The input is treated as hostile (the source may come straight from `parseKtx2`, or have been
/// assembled or edited by anyone). Before anything is allocated the Adapter checks the file
/// against the limits (`asset::TranscodeLimits`), the extent, layer, face and level counts against
/// each other, every level's declared sizes against the sizes the format implies, and the target
/// against the source; the result size is computed per level without overflow and checked against
/// the output limit. The architecture page lists exactly what is bounded before and what only
/// after decoding.
///
/// The Adapter is built only against Basis Universal 2.50 or newer; CMake refuses an older source
/// tree.
///
/// Supported sources: 2D textures, arrays and cube maps of Basis Universal ETC1S (BasisLZ) and
/// UASTC LDR 4x4 (no supercompression or Zstandard), with or without alpha, with the mip levels
/// the file stores. Supported targets: every `asset::CompressedFormat`. Not supported (named
/// errors): 3D textures, KTX2 files that hold a GPU format instead of Basis Universal data, HDR
/// and XUASTC data, zlib supercompression, files that ask the reader to generate the mip levels.
namespace terreate::adapter::asset_basisu {

/// The failures specific to this Adapter. Values start at 1; new values are appended. The
/// `Error::detail` names the reason.
enum class BasisuTranscodeError : std::uint8_t {
  /// The source is empty, truncated or inconsistent (its declared extent, counts or level
  /// ranges do not fit each other or its data), or the transcoder rejected the data.
  malformed_basisu = 1,
  /// The source is valid but this Adapter does not transcode it: a 3D texture, a file that holds
  /// a GPU format (`vk_format` not 0) or another color model than ETC1S/UASTC, HDR or XUASTC data,
  /// zlib supercompression, a file whose mip levels are to be generated.
  unsupported_basisu,
  /// The requested target does not fit the source or the request: a target without an alpha
  /// channel for a source with alpha (unless `discard_alpha` is set), `bc5_rg` for a source
  /// without a second channel, or an interpretation the target format does not allow. Nothing was
  /// transcoded; the application chooses another target.
  unsupported_target,
  /// A limit of `asset::TranscodeLimits` is exceeded (input size, dimension, pixel count, image
  /// count, output size, working memory). Nothing was allocated beyond it.
  limit_exceeded,
  /// An allocation failed.
  out_of_memory,
};

/// The category of BasisuTranscodeError codes (name "terreate.adapter.asset_basisu").
[[nodiscard]] auto basisu_transcode_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a BasisuTranscodeError.
[[nodiscard]] auto make_error_code(BasisuTranscodeError error) noexcept -> std::error_code;

/// Transcodes every level, layer and face of `source` into `request.target`.
///
/// The order is fixed: the source against `request.limits` (input size, dimension, pixel count,
/// image count), the source's own consistency and the kinds this Adapter supports, the size of
/// every level of the result (without overflow) and of the Zstandard working memory against the
/// limits, the backend's reading of the file header against the source, the target against the
/// source and the request, and only then the allocation, the transcode and the self-check
/// (`asset::validate` of the result). A hostile, truncated or corrupt source fails with a named
/// error; the backend, which bounds-checks its reads of `source.data`, does the reading.
///
/// The result's interpretation is `request.interpretation` or, when empty, `srgb` for a source
/// with the sRGB transfer function and `linear` otherwise; its alpha mode is the source's
/// (straight, or premultiplied when the descriptor says so) when both source and target have
/// alpha and `none` otherwise. Thread-safe: the one-time backend initialization is guarded and
/// nothing else is shared.
[[nodiscard]] auto transcodeKtx2(const asset::CompressedImageSource &source,
                                 const asset::TranscodeRequest &request)
    -> terreate::Result<asset::CompressedImageData>;

} // namespace terreate::adapter::asset_basisu

namespace std {
/// Lets BasisuTranscodeError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::adapter::asset_basisu::BasisuTranscodeError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_BASISU_TRANSCODER_HPP
