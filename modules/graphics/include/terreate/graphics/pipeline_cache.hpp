#ifndef TERREATE_GRAPHICS_PIPELINE_CACHE_HPP
#define TERREATE_GRAPHICS_PIPELINE_CACHE_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include <terreate/graphics/device.hpp>
#include <terreate/graphics/physical_device.hpp>

namespace terreate::graphics {

/// Size of the Vulkan pipeline cache header, version one: headerSize, headerVersion, vendorID,
/// deviceID (four little-endian 32-bit words) and the 16-byte pipelineCacheUUID.
inline constexpr std::size_t pipeline_cache_header_size = 16 + VK_UUID_SIZE;

/// Library bound, not a Vulkan limit: the default upper bound of imported (and exported) cache
/// data. A cache blob read from storage is untrusted input; the application may lower or raise
/// the bound per call.
inline constexpr std::size_t default_max_pipeline_cache_data_bytes = std::size_t{256} << 20;

/// Library bound on the number of source caches of one merge.
inline constexpr std::size_t max_pipeline_cache_merge_sources = 4096;

using PipelineCacheUuid = std::array<std::uint8_t, VK_UUID_SIZE>;

/// The fields of a pipeline cache header (VK_PIPELINE_CACHE_HEADER_VERSION_ONE), decoded from the
/// little-endian byte stream. Fields whose bytes are not present in the data are zero.
struct PipelineCacheHeader {
  std::uint32_t header_size = 0;
  std::uint32_t header_version = 0;
  std::uint32_t vendor_id = 0;
  std::uint32_t device_id = 0;
  PipelineCacheUuid uuid{};
  friend bool operator==(const PipelineCacheHeader &, const PipelineCacheHeader &) = default;
};

/// What a cache must have been produced by to be accepted: the identity of one physical device.
struct PipelineCacheIdentity {
  std::uint32_t vendor_id = 0;
  std::uint32_t device_id = 0;
  PipelineCacheUuid uuid{};
  friend bool operator==(const PipelineCacheIdentity &, const PipelineCacheIdentity &) = default;
};

/// Identity plus informational driver facts for the application to store next to a blob. Only
/// `identity` takes part in the compatibility check; the driver fields are not in the cache
/// header and are never compared by the library.
struct PipelineCacheMetadata {
  PipelineCacheIdentity identity{};
  std::uint32_t api_version = 0;
  std::uint32_t driver_version = 0;
  /// 0 and empty strings when VkPhysicalDeviceDriverProperties was not available.
  bool driver_properties_available = false;
  std::uint32_t driver_id = 0;
  std::string driver_name{};
  std::string driver_info{};
};

enum class PipelineCacheCompatibilityKind : std::uint8_t {
  matches = 0,
  /// Fewer than 8 bytes; or, with a valid version, a header size field below
  /// `pipeline_cache_header_size` or above the data size, or fewer than
  /// `pipeline_cache_header_size` bytes present.
  header_truncated,
  /// headerVersion is not VK_PIPELINE_CACHE_HEADER_VERSION_ONE.
  unsupported_header_version,
  vendor_mismatch,
  device_mismatch,
  uuid_mismatch,
};

/// The result of comparing cache data with the identity of a device. Not an error by itself:
/// the application decides (typically: discard the blob and start with an empty cache).
struct PipelineCacheCompatibility {
  PipelineCacheCompatibilityKind kind = PipelineCacheCompatibilityKind::header_truncated;
  std::size_t data_size = 0;
  PipelineCacheHeader observed{};
  PipelineCacheIdentity expected{};
  [[nodiscard]] bool compatible() const noexcept {
    return kind == PipelineCacheCompatibilityKind::matches;
  }
};

/// Plain inspection value; nothing is registered or recorded.
struct PipelineCacheInfo {
  std::size_t data_size = 0;
  /// The header observed in the data and the comparison with the owning device.
  PipelineCacheCompatibility compatibility{};
};

enum class PipelineCacheError : std::uint8_t {
  invalid_device = 1,
  invalid_description,
  initial_data_too_large,
  /// Incompatible initial data, one name per mismatch (never treated as success).
  header_truncated,
  unsupported_header_version,
  vendor_mismatch,
  device_mismatch,
  uuid_mismatch,
  /// externally_synchronized requested but Vulkan 1.3 pipelineCreationCacheControl is not enabled.
  externally_synchronized_not_enabled,
  invalid_cache,
  parent_mismatch,
  invalid_merge,
  data_too_large,
  data_unstable,
  native_null_handle,
};
[[nodiscard]] const std::error_category &pipeline_cache_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(PipelineCacheError error) noexcept;

struct PipelineCacheDescription {
  /// Optional borrowed bytes from an earlier getData(). Empty creates an empty cache. The bytes are
  /// checked against the device's header identity before the native call and copied by the driver
  /// during creation; the span need not outlive createPipelineCache.
  std::span<const std::byte> initial_data{};
  /// Upper bound of `initial_data.size()` (documented library limit).
  std::size_t max_initial_data_bytes = default_max_pipeline_cache_data_bytes;
  /// VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT. Requires the enabled Vulkan 1.3
  /// `pipelineCreationCacheControl` feature, otherwise `externally_synchronized_not_enabled`.
  /// The application then owns all synchronization of the cache.
  bool externally_synchronized = false;
};

struct PipelineCacheConfiguration {
  std::size_t initial_data_size = 0;
  bool externally_synchronized = false;
  /// The device identity the initial data was checked against.
  PipelineCacheIdentity identity{};
};

/// The identity a cache must carry for this physical device (vendorID, deviceID,
/// pipelineCacheUUID).
[[nodiscard]] PipelineCacheIdentity
pipelineCacheIdentity(const vk::PhysicalDeviceProperties &properties) noexcept;

/// Identity plus informational driver facts, for storing next to a blob.
[[nodiscard]] PipelineCacheMetadata
pipelineCacheMetadata(const PhysicalDeviceCapabilities &capabilities);

/// Pure CPU: parse the header (little-endian, overflow-safe) and compare it with `expected`.
/// The checks run in this order: fewer than 8 bytes (header_truncated), header version (judged as
/// soon as 8 bytes exist), header size and length (header_truncated), vendor, device, UUID. The
/// data is not parsed beyond the header; the driver remains the judge of the payload.
[[nodiscard]] PipelineCacheCompatibility
checkPipelineCacheData(std::span<const std::byte> data,
                       const PipelineCacheIdentity &expected) noexcept;
[[nodiscard]] PipelineCacheCompatibility
checkPipelineCacheData(std::span<const std::byte> data,
                       const vk::PhysicalDeviceProperties &properties) noexcept;

/// Pure CPU validation of the description (the size bound only; the device-dependent flag check
/// and the header check happen in createPipelineCache).
[[nodiscard]] auto validatePipelineCacheDescription(const PipelineCacheDescription &description)
    -> terreate::Result<void>;

/// Exclusive VkPipelineCache owner with a borrowed Device parent (it must outlive the cache).
/// Destroy it only when no pipeline creation uses it. Host synchronization is the application's;
/// nothing is tracked or locked here. The native handle is borrowed and never caller-destroyed;
/// it is accepted by the explicit cache overloads of createComputePipeline and
/// createGraphicsPipeline.
class PipelineCache final {
public:
  PipelineCache() = delete;
  PipelineCache(const PipelineCache &) = delete;
  PipelineCache &operator=(const PipelineCache &) = delete;
  PipelineCache(PipelineCache &&) noexcept;
  PipelineCache &operator=(PipelineCache &&) noexcept;
  ~PipelineCache();

  [[nodiscard]] bool valid() const noexcept;
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] vk::PipelineCache nativeHandle() const noexcept;
  [[nodiscard]] VkPipelineCache nativePipelineCache() const noexcept;
  [[nodiscard]] vk::Device nativeDevice() const noexcept;
  [[nodiscard]] bool correlatedWith(const Device &) const noexcept;
  /// Null for moved-from values.
  [[nodiscard]] const PipelineCacheConfiguration *configuration() const noexcept;

  /// Exports the cache with the two-call vkGetPipelineCacheData protocol. If the cache grows
  /// between the calls (VK_INCOMPLETE) the size is queried again, up to a small fixed number of
  /// attempts, then `data_unstable`. More than `max_bytes` is `data_too_large`. The bytes begin
  /// with the Vulkan header, so they carry their own compatibility observation. The application
  /// writes them wherever it chooses; the library does no I/O.
  [[nodiscard]] auto getData(std::size_t max_bytes = default_max_pipeline_cache_data_bytes) const
      -> terreate::Result<std::vector<std::byte>>;

  /// getData plus the header observation against this cache's device.
  [[nodiscard]] auto info() const -> terreate::Result<PipelineCacheInfo>;

private:
  struct Impl;
  explicit PipelineCache(std::unique_ptr<Impl>) noexcept;
  std::unique_ptr<Impl> implementation_;
  friend auto createPipelineCache(const Device &, const PipelineCacheDescription &)
      -> terreate::Result<PipelineCache>;
};

/// Creates one cache. Initial data is refused before vkCreatePipelineCache when its header does
/// not match the Device's physical device: the mismatch is a named PipelineCacheError
/// (`header_truncated`, `unsupported_header_version`, `vendor_mismatch`, `device_mismatch`,
/// `uuid_mismatch`), never success and never an automatic fallback. Call checkPipelineCacheData for
/// the structured observation, then createPipelineCache with empty data if the application decides
/// to start fresh. A cache is optional: pipelines are created without one.
[[nodiscard]] auto createPipelineCache(const Device &, const PipelineCacheDescription & = {})
    -> terreate::Result<PipelineCache>;

/// vkMergePipelineCaches: copies the entries of `sources` into `destination`. Both must be live
/// and belong to `device`; sources are non-empty (at most max_pipeline_cache_merge_sources),
/// non-null and distinct from the destination (`invalid_merge` / `invalid_cache` /
/// `parent_mismatch`). Duplicate sources are accepted (merging is idempotent). All caches of one
/// Device share the same header identity, so no data compatibility check applies. The
/// application synchronizes the caches.
[[nodiscard]] auto mergePipelineCaches(const Device &device, PipelineCache &destination,
                                       std::span<const PipelineCache *const> sources)
    -> terreate::Result<void>;

} // namespace terreate::graphics

namespace std {
template <> struct is_error_code_enum<terreate::graphics::PipelineCacheError> : true_type {};
} // namespace std

#endif // TERREATE_GRAPHICS_PIPELINE_CACHE_HPP
