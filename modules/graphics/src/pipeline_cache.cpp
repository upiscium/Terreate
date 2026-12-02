#include <terreate/graphics/pipeline_cache.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace terreate::graphics {
namespace {
class PipelineCacheErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.graphics.pipeline_cache"; }
  std::string message(int value) const override {
    switch (static_cast<PipelineCacheError>(value)) {
    case PipelineCacheError::invalid_device:
      return "invalid pipeline cache device";
    case PipelineCacheError::invalid_description:
      return "invalid pipeline cache description";
    case PipelineCacheError::initial_data_too_large:
      return "pipeline cache initial data exceeds the size bound";
    case PipelineCacheError::header_truncated:
      return "pipeline cache data header is truncated or malformed";
    case PipelineCacheError::unsupported_header_version:
      return "pipeline cache data header version is not supported";
    case PipelineCacheError::vendor_mismatch:
      return "pipeline cache data was produced for another vendor";
    case PipelineCacheError::device_mismatch:
      return "pipeline cache data was produced for another device";
    case PipelineCacheError::uuid_mismatch:
      return "pipeline cache data was produced by another driver or device UUID";
    case PipelineCacheError::externally_synchronized_not_enabled:
      return "externally synchronized pipeline cache requires pipelineCreationCacheControl";
    case PipelineCacheError::invalid_cache:
      return "invalid pipeline cache";
    case PipelineCacheError::parent_mismatch:
      return "pipeline cache belongs to another device";
    case PipelineCacheError::invalid_merge:
      return "invalid pipeline cache merge";
    case PipelineCacheError::data_too_large:
      return "pipeline cache data exceeds the size bound";
    case PipelineCacheError::data_unstable:
      return "pipeline cache kept growing while its data was read";
    case PipelineCacheError::native_null_handle:
      return "native pipeline cache creation returned a null handle";
    }
    return "unknown pipeline cache error";
  }
};

auto failure(PipelineCacheError error, const char *operation, const char *detail) {
  return std::unexpected(terreate::Error{make_error_code(error), operation, detail});
}

auto nativeFailure(VkResult result, const char *operation, const char *detail) {
  return std::unexpected(
      terreate::Error{vk::make_error_code(static_cast<vk::Result>(result)), operation, detail});
}

std::uint32_t readWord(std::span<const std::byte> data, std::size_t offset) noexcept {
  std::uint32_t value = 0;
  for (std::size_t index = 0; index < 4; ++index)
    value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + index]))
             << (8U * index);
  return value;
}

PipelineCacheError errorOf(PipelineCacheCompatibilityKind kind) noexcept {
  switch (kind) {
  case PipelineCacheCompatibilityKind::unsupported_header_version:
    return PipelineCacheError::unsupported_header_version;
  case PipelineCacheCompatibilityKind::vendor_mismatch:
    return PipelineCacheError::vendor_mismatch;
  case PipelineCacheCompatibilityKind::device_mismatch:
    return PipelineCacheError::device_mismatch;
  case PipelineCacheCompatibilityKind::uuid_mismatch:
    return PipelineCacheError::uuid_mismatch;
  case PipelineCacheCompatibilityKind::matches:
  case PipelineCacheCompatibilityKind::header_truncated:
    break;
  }
  return PipelineCacheError::header_truncated;
}

constexpr int max_get_data_attempts = 4;
} // namespace

const std::error_category &pipeline_cache_error_category() noexcept {
  static const PipelineCacheErrorCategory category;
  return category;
}
std::error_code make_error_code(PipelineCacheError error) noexcept {
  return {static_cast<int>(error), pipeline_cache_error_category()};
}

PipelineCacheIdentity
pipelineCacheIdentity(const vk::PhysicalDeviceProperties &properties) noexcept {
  PipelineCacheIdentity identity;
  identity.vendor_id = properties.vendorID;
  identity.device_id = properties.deviceID;
  std::copy(properties.pipelineCacheUUID.begin(), properties.pipelineCacheUUID.end(),
            identity.uuid.begin());
  return identity;
}

PipelineCacheMetadata pipelineCacheMetadata(const PhysicalDeviceCapabilities &capabilities) {
  PipelineCacheMetadata metadata;
  metadata.identity = pipelineCacheIdentity(capabilities.properties);
  metadata.api_version = capabilities.properties.apiVersion;
  metadata.driver_version = capabilities.properties.driverVersion;
  metadata.driver_properties_available = capabilities.driver_properties_available;
  if (capabilities.driver_properties_available) {
    metadata.driver_id = capabilities.driver_id;
    metadata.driver_name = capabilities.driver_name;
    metadata.driver_info = capabilities.driver_info;
  }
  return metadata;
}

PipelineCacheCompatibility checkPipelineCacheData(std::span<const std::byte> data,
                                                  const PipelineCacheIdentity &expected) noexcept {
  PipelineCacheCompatibility result;
  result.data_size = data.size();
  result.expected = expected;
  const auto finish = [&result](PipelineCacheCompatibilityKind kind) {
    result.kind = kind;
    return result;
  };
  if (data.size() < 8)
    return finish(PipelineCacheCompatibilityKind::header_truncated);
  result.observed.header_size = readWord(data, 0);
  result.observed.header_version = readWord(data, 4);
  if (result.observed.header_version !=
      static_cast<std::uint32_t>(VK_PIPELINE_CACHE_HEADER_VERSION_ONE))
    return finish(PipelineCacheCompatibilityKind::unsupported_header_version);
  if (data.size() < pipeline_cache_header_size ||
      result.observed.header_size < pipeline_cache_header_size ||
      result.observed.header_size > data.size()) {
    // Decode what is present so the observation stays useful.
    if (data.size() >= 12)
      result.observed.vendor_id = readWord(data, 8);
    if (data.size() >= 16)
      result.observed.device_id = readWord(data, 12);
    if (data.size() >= pipeline_cache_header_size)
      std::transform(data.begin() + 16, data.begin() + 32, result.observed.uuid.begin(),
                     [](std::byte byte) { return std::to_integer<std::uint8_t>(byte); });
    return finish(PipelineCacheCompatibilityKind::header_truncated);
  }
  result.observed.vendor_id = readWord(data, 8);
  result.observed.device_id = readWord(data, 12);
  for (std::size_t index = 0; index < VK_UUID_SIZE; ++index)
    result.observed.uuid[index] = std::to_integer<std::uint8_t>(data[16 + index]);
  if (result.observed.vendor_id != expected.vendor_id)
    return finish(PipelineCacheCompatibilityKind::vendor_mismatch);
  if (result.observed.device_id != expected.device_id)
    return finish(PipelineCacheCompatibilityKind::device_mismatch);
  if (result.observed.uuid != expected.uuid)
    return finish(PipelineCacheCompatibilityKind::uuid_mismatch);
  return finish(PipelineCacheCompatibilityKind::matches);
}

PipelineCacheCompatibility
checkPipelineCacheData(std::span<const std::byte> data,
                       const vk::PhysicalDeviceProperties &properties) noexcept {
  return checkPipelineCacheData(data, pipelineCacheIdentity(properties));
}

auto validatePipelineCacheDescription(const PipelineCacheDescription &description)
    -> terreate::Result<void> {
  if (description.initial_data.size() > description.max_initial_data_bytes)
    return failure(PipelineCacheError::initial_data_too_large, "validatePipelineCacheDescription",
                   "initial data is larger than max_initial_data_bytes");
  return {};
}

struct PipelineCache::Impl {
  VkDevice device = VK_NULL_HANDLE;
  VkPipelineCache cache = VK_NULL_HANDLE;
  PipelineCacheConfiguration configuration{};
  ~Impl() {
    if (cache != VK_NULL_HANDLE)
      vkDestroyPipelineCache(device, cache, nullptr);
  }
};
PipelineCache::PipelineCache(std::unique_ptr<Impl> impl) noexcept
    : implementation_(std::move(impl)) {}
PipelineCache::PipelineCache(PipelineCache &&) noexcept = default;
PipelineCache &PipelineCache::operator=(PipelineCache &&) noexcept = default;
PipelineCache::~PipelineCache() = default;
bool PipelineCache::valid() const noexcept { return nativePipelineCache() != VK_NULL_HANDLE; }
vk::PipelineCache PipelineCache::nativeHandle() const noexcept {
  return vk::PipelineCache{nativePipelineCache()};
}
VkPipelineCache PipelineCache::nativePipelineCache() const noexcept {
  return implementation_ ? implementation_->cache : VK_NULL_HANDLE;
}
vk::Device PipelineCache::nativeDevice() const noexcept {
  return vk::Device{implementation_ ? implementation_->device : VK_NULL_HANDLE};
}
bool PipelineCache::correlatedWith(const Device &device) const noexcept {
  return valid() && device.valid() && nativeDevice() == device.nativeHandle();
}
const PipelineCacheConfiguration *PipelineCache::configuration() const noexcept {
  return implementation_ ? &implementation_->configuration : nullptr;
}

auto PipelineCache::getData(std::size_t max_bytes) const
    -> terreate::Result<std::vector<std::byte>> {
  constexpr const char *operation = "PipelineCache::getData";
  if (!valid())
    return failure(PipelineCacheError::invalid_cache, operation, "live pipeline cache required");
  const auto device = implementation_->device;
  const auto cache = implementation_->cache;
  std::vector<std::byte> bytes;
  for (int attempt = 0; attempt < max_get_data_attempts; ++attempt) {
    std::size_t size = 0;
    auto result = vkGetPipelineCacheData(device, cache, &size, nullptr);
    if (result != VK_SUCCESS)
      return nativeFailure(result, "vkGetPipelineCacheData", "size query failed");
    if (size > max_bytes)
      return failure(PipelineCacheError::data_too_large, operation,
                     "cache data is larger than max_bytes");
    bytes.assign(size, std::byte{0});
    result = vkGetPipelineCacheData(device, cache, &size, size == 0 ? nullptr : bytes.data());
    if (result == VK_SUCCESS) {
      bytes.resize(std::min(size, bytes.size()));
      return bytes;
    }
    if (result != VK_INCOMPLETE)
      return nativeFailure(result, "vkGetPipelineCacheData", "data query failed");
    // The cache grew between the two calls: query the size again.
  }
  return failure(PipelineCacheError::data_unstable, operation,
                 "VK_INCOMPLETE on every attempt; stop concurrent pipeline creation and retry");
}

auto PipelineCache::info() const -> terreate::Result<PipelineCacheInfo> {
  auto data = getData();
  if (!data)
    return std::unexpected(data.error());
  PipelineCacheInfo info;
  info.data_size = data->size();
  info.compatibility = checkPipelineCacheData(*data, implementation_->configuration.identity);
  return info;
}

auto createPipelineCache(const Device &device, const PipelineCacheDescription &description)
    -> terreate::Result<PipelineCache> {
  constexpr const char *operation = "createPipelineCache";
  if (!device.valid() || !device.plan())
    return failure(PipelineCacheError::invalid_device, operation, "live borrowed Device required");
  if (const auto valid = validatePipelineCacheDescription(description); !valid)
    return std::unexpected(valid.error());
  const auto &plan = *device.plan();
  if (description.externally_synchronized && !plan.enabledFeatures13().pipelineCreationCacheControl)
    return failure(PipelineCacheError::externally_synchronized_not_enabled, operation,
                   "enable Vulkan 1.3 pipelineCreationCacheControl in the DeviceDescription");
  const auto identity = pipelineCacheIdentity(plan.capabilities().properties);
  if (!description.initial_data.empty()) {
    const auto compatibility = checkPipelineCacheData(description.initial_data, identity);
    if (!compatibility.compatible())
      return failure(errorOf(compatibility.kind), operation,
                     "initial data header does not match this device; call "
                     "checkPipelineCacheData for the observation and start with an empty cache");
  }
  auto impl = std::make_unique<PipelineCache::Impl>();
  impl->device = static_cast<VkDevice>(device.nativeHandle());
  impl->configuration.initial_data_size = description.initial_data.size();
  impl->configuration.externally_synchronized = description.externally_synchronized;
  impl->configuration.identity = identity;
  VkPipelineCacheCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
  if (description.externally_synchronized)
    info.flags = VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT;
  info.initialDataSize = description.initial_data.size();
  info.pInitialData = description.initial_data.empty() ? nullptr : description.initial_data.data();
  VkPipelineCache cache = VK_NULL_HANDLE;
  const auto result = vkCreatePipelineCache(impl->device, &info, nullptr, &cache);
  if (result != VK_SUCCESS)
    return nativeFailure(result, "vkCreatePipelineCache", "native pipeline cache creation failed");
  if (cache == VK_NULL_HANDLE)
    return failure(PipelineCacheError::native_null_handle, operation,
                   "native success returned a null pipeline cache");
  impl->cache = cache;
  return PipelineCache{std::move(impl)};
}

auto mergePipelineCaches(const Device &device, PipelineCache &destination,
                         std::span<const PipelineCache *const> sources) -> terreate::Result<void> {
  constexpr const char *operation = "mergePipelineCaches";
  if (!device.valid() || !device.plan())
    return failure(PipelineCacheError::invalid_device, operation, "live borrowed Device required");
  if (!destination.valid())
    return failure(PipelineCacheError::invalid_cache, operation, "live destination required");
  if (!destination.correlatedWith(device))
    return failure(PipelineCacheError::parent_mismatch, operation,
                   "destination belongs to another Device");
  if (sources.empty() || sources.size() > max_pipeline_cache_merge_sources)
    return failure(PipelineCacheError::invalid_merge, operation,
                   "between 1 and max_pipeline_cache_merge_sources sources required");
  std::vector<VkPipelineCache> native;
  native.reserve(sources.size());
  for (const auto *source : sources) {
    if (source == nullptr || !source->valid())
      return failure(PipelineCacheError::invalid_cache, operation,
                     "every source must be a live pipeline cache");
    if (!source->correlatedWith(device))
      return failure(PipelineCacheError::parent_mismatch, operation,
                     "a source belongs to another Device");
    if (source->nativePipelineCache() == destination.nativePipelineCache())
      return failure(PipelineCacheError::invalid_merge, operation,
                     "the destination must not be one of the sources");
    native.push_back(source->nativePipelineCache());
  }
  const auto result = vkMergePipelineCaches(
      static_cast<VkDevice>(device.nativeHandle()), destination.nativePipelineCache(),
      static_cast<std::uint32_t>(native.size()), native.data());
  if (result != VK_SUCCESS)
    return nativeFailure(result, "vkMergePipelineCaches", "native merge failed");
  return {};
}
} // namespace terreate::graphics
