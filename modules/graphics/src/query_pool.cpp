#include <terreate/graphics/query_pool.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vulkan/vulkan.h>

namespace terreate::graphics {
namespace {
// The 11 core pipeline statistic bits (VK_QUERY_PIPELINE_STATISTIC_*).
constexpr std::uint32_t core_statistic_mask = 0x7FFU;

class QueryPoolErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.graphics.query_pool"; }
  std::string message(int value) const override {
    switch (static_cast<QueryPoolError>(value)) {
    case QueryPoolError::invalid_device:
      return "invalid logical Device";
    case QueryPoolError::invalid_command_buffer:
      return "invalid CommandBuffer";
    case QueryPoolError::invalid_query_pool:
      return "invalid QueryPool";
    case QueryPoolError::not_recording:
      return "CommandBuffer is not recording";
    case QueryPoolError::parent_mismatch:
      return "CommandBuffer or QueryPool Device mismatch";
    case QueryPoolError::invalid_description:
      return "invalid query pool description";
    case QueryPoolError::query_count_limit:
      return "query count above max_query_pool_query_count";
    case QueryPoolError::pipeline_statistics_not_enabled:
      return "pipelineStatisticsQuery feature not enabled";
    case QueryPoolError::timestamp_not_supported:
      return "queue family has no timestamp support";
    case QueryPoolError::synchronization2_not_enabled:
      return "synchronization2 not enabled";
    case QueryPoolError::host_query_reset_not_enabled:
      return "hostQueryReset feature not enabled";
    case QueryPoolError::unsupported_queue_family:
      return "queue family has neither graphics nor compute capability";
    case QueryPoolError::wrong_query_type:
      return "operation does not match the query pool type";
    case QueryPoolError::invalid_query_range:
      return "query index or range outside the pool";
    case QueryPoolError::invalid_stage:
      return "timestamp stage must be exactly one pipeline stage bit";
    case QueryPoolError::invalid_timestamp_bits:
      return "timestamp valid bits must be 1..64";
    case QueryPoolError::invalid_timestamp_period:
      return "timestamp period must be finite and positive";
    case QueryPoolError::invalid_result_values:
      return "result values do not match the statistic flags";
    case QueryPoolError::invalid_queue_family:
      return "queue family index outside the capability snapshot";
    }
    return "unknown query pool error";
  }
};

auto failure(QueryPoolError error, const char *operation, const char *detail) {
  return std::unexpected(terreate::Error{make_error_code(error), operation, detail});
}
terreate::Result<void> reject(QueryPoolError error, const char *operation) {
  return failure(error, operation, "rejected before native Vulkan call");
}

bool knownType(QueryType type) {
  return type == QueryType::timestamp || type == QueryType::pipeline_statistics;
}
std::uint32_t statisticBits(vk::QueryPipelineStatisticFlags flags) {
  return static_cast<std::uint32_t>(static_cast<VkQueryPipelineStatisticFlags>(flags));
}
const vk::QueueFamilyProperties *familyOf(const PhysicalDeviceCapabilities &capabilities,
                                          std::uint32_t index) {
  return index < capabilities.queue_families.size() ? &capabilities.queue_families[index] : nullptr;
}

// Shared checks of every recorder: live Device, recording CommandBuffer of that Device, and a
// QueryPool of that Device. Returns the command's queue family on success.
terreate::Result<const vk::QueueFamilyProperties *> validateRecording(const Device &device,
                                                                      const CommandBuffer &command,
                                                                      const QueryPool &pool,
                                                                      const char *operation) {
  if (!device.valid() || !device.plan())
    return failure(QueryPoolError::invalid_device, operation, "live Device required");
  if (!command.valid())
    return failure(QueryPoolError::invalid_command_buffer, operation,
                   "live CommandBuffer required");
  if (!pool.valid())
    return failure(QueryPoolError::invalid_query_pool, operation, "live QueryPool required");
  if (command.nativeDevice() != device.nativeHandle() || !pool.correlatedWith(device))
    return failure(QueryPoolError::parent_mismatch, operation,
                   "CommandBuffer and QueryPool must belong to the Device");
  if (command.state() != CommandBufferState::recording)
    return failure(QueryPoolError::not_recording, operation, "CommandBuffer must be recording");
  const auto *family = familyOf(device.plan()->capabilities(), command.queueFamilyIndex());
  if (family == nullptr)
    return failure(QueryPoolError::unsupported_queue_family, operation,
                   "queue family is not in the capability snapshot");
  return family;
}
bool graphicsOrCompute(const vk::QueueFamilyProperties &family) {
  return static_cast<bool>(family.queueFlags &
                           (vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute));
}
bool inRange(const QueryPool &pool, std::uint32_t first, std::uint32_t count) {
  const auto *description = pool.description();
  return description != nullptr && count != 0 &&
         static_cast<std::uint64_t>(first) + count <= description->count;
}
terreate::Result<void> validateHostRange(const Device &device, const QueryPool &pool,
                                         QueryRange range, const char *operation) {
  if (!device.valid() || !device.plan())
    return reject(QueryPoolError::invalid_device, operation);
  if (!pool.valid())
    return reject(QueryPoolError::invalid_query_pool, operation);
  if (!pool.correlatedWith(device))
    return reject(QueryPoolError::parent_mismatch, operation);
  if (!inRange(pool, range.first, range.count))
    return reject(QueryPoolError::invalid_query_range, operation);
  return {};
}
terreate::Error nativeError(VkResult result, const char *operation, const char *detail) {
  return terreate::Error{vk::make_error_code(static_cast<vk::Result>(result)), operation, detail};
}
bool validTimestampBits(std::uint32_t bits) { return bits >= 1 && bits <= 64; }
std::uint64_t timestampMask(std::uint32_t bits) {
  return bits >= 64 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{1} << bits) - 1;
}
terreate::Result<double> validateScale(const TimestampCapabilities &capabilities) {
  if (!validTimestampBits(capabilities.valid_bits))
    return failure(QueryPoolError::invalid_timestamp_bits, "timestamp conversion",
                   "valid bits must be 1..64");
  if (!std::isfinite(capabilities.period_ns) || capabilities.period_ns <= 0.0F)
    return failure(QueryPoolError::invalid_timestamp_period, "timestamp conversion",
                   "period must be finite and positive");
  return static_cast<double>(capabilities.period_ns);
}
} // namespace

const std::error_category &query_pool_error_category() noexcept {
  static const QueryPoolErrorCategory category;
  return category;
}
std::error_code make_error_code(QueryPoolError error) noexcept {
  return {static_cast<int>(error), query_pool_error_category()};
}

struct QueryPool::Impl {
  VkDevice device = VK_NULL_HANDLE;
  VkQueryPool pool = VK_NULL_HANDLE;
  QueryPoolDescription description{};
  std::uint32_t values_per_query = 0;
  ~Impl() {
    if (pool != VK_NULL_HANDLE)
      vkDestroyQueryPool(device, pool, nullptr);
  }
};
QueryPool::QueryPool(std::unique_ptr<Impl> impl) noexcept : implementation_(std::move(impl)) {}
QueryPool::QueryPool(QueryPool &&) noexcept = default;
QueryPool &QueryPool::operator=(QueryPool &&) noexcept = default;
QueryPool::~QueryPool() = default;
bool QueryPool::valid() const noexcept { return nativeQueryPool() != VK_NULL_HANDLE; }
vk::QueryPool QueryPool::nativeHandle() const noexcept { return vk::QueryPool{nativeQueryPool()}; }
VkQueryPool QueryPool::nativeQueryPool() const noexcept {
  return implementation_ ? implementation_->pool : VK_NULL_HANDLE;
}
vk::Device QueryPool::nativeDevice() const noexcept {
  return vk::Device{implementation_ ? implementation_->device : VK_NULL_HANDLE};
}
bool QueryPool::correlatedWith(const Device &device) const noexcept {
  return valid() && device.valid() && nativeDevice() == device.nativeHandle();
}
const QueryPoolDescription *QueryPool::description() const noexcept {
  return implementation_ ? &implementation_->description : nullptr;
}
std::uint32_t QueryPool::valuesPerQuery() const noexcept {
  return implementation_ ? implementation_->values_per_query : 0;
}

auto validateQueryPoolDescription(const QueryPoolDescription &description)
    -> terreate::Result<void> {
  constexpr const char *operation = "validateQueryPoolDescription";
  if (!knownType(description.type))
    return failure(QueryPoolError::invalid_description, operation, "unknown query type");
  if (description.count == 0)
    return failure(QueryPoolError::invalid_description, operation, "count must be at least 1");
  if (description.count > max_query_pool_query_count)
    return failure(QueryPoolError::query_count_limit, operation,
                   "count above max_query_pool_query_count");
  const auto statistics = statisticBits(description.pipeline_statistics);
  if (description.type == QueryType::timestamp && statistics != 0)
    return failure(QueryPoolError::invalid_description, operation,
                   "a timestamp pool takes no pipeline statistic flags");
  if (description.type == QueryType::pipeline_statistics &&
      (statistics == 0 || (statistics & ~core_statistic_mask) != 0))
    return failure(QueryPoolError::invalid_description, operation,
                   "pipeline statistics need a non-empty set of the 11 core flags");
  return {};
}

auto createQueryPool(const Device &device, const QueryPoolDescription &description)
    -> terreate::Result<QueryPool> {
  constexpr const char *operation = "createQueryPool";
  if (!device.valid() || !device.plan())
    return failure(QueryPoolError::invalid_device, operation, "live Device required");
  if (const auto valid = validateQueryPoolDescription(description); !valid)
    return std::unexpected(valid.error());
  const auto &plan = *device.plan();
  const auto statistics = statisticBits(description.pipeline_statistics);
  std::uint32_t values_per_query = 1;
  if (description.type == QueryType::timestamp) {
    bool supported = false;
    for (const auto &allocation : plan.queueAllocations()) {
      const auto *family =
          familyOf(plan.capabilities(), static_cast<std::uint32_t>(allocation.family_index));
      supported |= family != nullptr && family->timestampValidBits != 0;
    }
    if (!supported)
      return failure(QueryPoolError::timestamp_not_supported, operation,
                     "no planned queue family has timestampValidBits > 0");
  } else {
    if (!plan.enabledFeatures10().pipelineStatisticsQuery)
      return failure(QueryPoolError::pipeline_statistics_not_enabled, operation,
                     "enable the pipelineStatisticsQuery feature on the Device");
    values_per_query = static_cast<std::uint32_t>(std::popcount(statistics));
  }

  auto impl = std::make_unique<QueryPool::Impl>();
  impl->device = static_cast<VkDevice>(device.nativeHandle());
  impl->description = description;
  impl->values_per_query = values_per_query;
  VkQueryPoolCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  info.queryType = description.type == QueryType::timestamp ? VK_QUERY_TYPE_TIMESTAMP
                                                            : VK_QUERY_TYPE_PIPELINE_STATISTICS;
  info.queryCount = description.count;
  info.pipelineStatistics = statistics;
  VkQueryPool pool = VK_NULL_HANDLE;
  const auto result = vkCreateQueryPool(impl->device, &info, nullptr, &pool);
  if (result != VK_SUCCESS)
    return std::unexpected(
        nativeError(result, "vkCreateQueryPool", "native query pool creation failed"));
  if (pool == VK_NULL_HANDLE)
    return failure(QueryPoolError::invalid_query_pool, operation,
                   "native success returned a null query pool");
  impl->pool = pool;
  return QueryPool{std::move(impl)};
}

auto queryTimestampCapabilities(const PhysicalDeviceCapabilities &capabilities,
                                std::uint32_t queue_family_index)
    -> terreate::Result<TimestampCapabilities> {
  const auto *family = familyOf(capabilities, queue_family_index);
  if (family == nullptr)
    return failure(QueryPoolError::invalid_queue_family, "queryTimestampCapabilities",
                   "queue family index outside the snapshot");
  TimestampCapabilities result;
  result.valid_bits = family->timestampValidBits;
  result.period_ns = capabilities.properties.limits.timestampPeriod;
  result.compute_and_graphics =
      capabilities.properties.limits.timestampComputeAndGraphics != VK_FALSE;
  return result;
}
auto queryTimestampCapabilities(const Device &device, std::uint32_t queue_family_index)
    -> terreate::Result<TimestampCapabilities> {
  if (!device.valid() || !device.plan())
    return failure(QueryPoolError::invalid_device, "queryTimestampCapabilities",
                   "live Device required");
  return queryTimestampCapabilities(device.plan()->capabilities(), queue_family_index);
}

terreate::Result<void> recordResetQueryPool(const Device &device, const CommandBuffer &command,
                                            const QueryPool &pool, QueryRange range) {
  constexpr const char *operation = "recordResetQueryPool";
  const auto family = validateRecording(device, command, pool, operation);
  if (!family)
    return std::unexpected(family.error());
  if (!graphicsOrCompute(**family))
    return reject(QueryPoolError::unsupported_queue_family, operation);
  if (!inRange(pool, range.first, range.count))
    return reject(QueryPoolError::invalid_query_range, operation);
  vkCmdResetQueryPool(static_cast<VkCommandBuffer>(command.nativeHandle()), pool.nativeQueryPool(),
                      range.first, range.count);
  return {};
}

terreate::Result<void> resetQueryPoolHost(const Device &device, const QueryPool &pool,
                                          QueryRange range) {
  constexpr const char *operation = "resetQueryPoolHost";
  if (auto check = validateHostRange(device, pool, range, operation); !check)
    return check;
  if (!device.plan()->enabledFeatures12().hostQueryReset)
    return reject(QueryPoolError::host_query_reset_not_enabled, operation);
  vkResetQueryPool(static_cast<VkDevice>(device.nativeHandle()), pool.nativeQueryPool(),
                   range.first, range.count);
  return {};
}

terreate::Result<void> recordWriteTimestamp(const Device &device, const CommandBuffer &command,
                                            const QueryPool &pool, std::uint32_t query,
                                            vk::PipelineStageFlags2 stage) {
  constexpr const char *operation = "recordWriteTimestamp";
  const auto family = validateRecording(device, command, pool, operation);
  if (!family)
    return std::unexpected(family.error());
  if (!device.plan()->enabledFeatures13().synchronization2)
    return reject(QueryPoolError::synchronization2_not_enabled, operation);
  if (pool.description()->type != QueryType::timestamp)
    return reject(QueryPoolError::wrong_query_type, operation);
  if (!inRange(pool, query, 1))
    return reject(QueryPoolError::invalid_query_range, operation);
  if (!std::has_single_bit(static_cast<std::uint64_t>(static_cast<VkPipelineStageFlags2>(stage))))
    return reject(QueryPoolError::invalid_stage, operation);
  if ((*family)->timestampValidBits == 0)
    return reject(QueryPoolError::timestamp_not_supported, operation);
  vkCmdWriteTimestamp2(static_cast<VkCommandBuffer>(command.nativeHandle()),
                       static_cast<VkPipelineStageFlags2>(stage), pool.nativeQueryPool(), query);
  return {};
}

namespace {
terreate::Result<void> validateStatisticsQuery(const Device &device, const CommandBuffer &command,
                                               const QueryPool &pool, std::uint32_t query,
                                               const char *operation) {
  const auto family = validateRecording(device, command, pool, operation);
  if (!family)
    return std::unexpected(family.error());
  if (pool.description()->type != QueryType::pipeline_statistics)
    return reject(QueryPoolError::wrong_query_type, operation);
  if (!inRange(pool, query, 1))
    return reject(QueryPoolError::invalid_query_range, operation);
  if (!graphicsOrCompute(**family))
    return reject(QueryPoolError::unsupported_queue_family, operation);
  // Counters other than compute shader invocations need a graphics queue family; the compute
  // counter needs a compute one (VkQueryPipelineStatisticFlagBits valid usage).
  const auto bits = statisticBits(pool.description()->pipeline_statistics);
  const bool needs_graphics = (bits & ~0x400U) != 0;
  const bool needs_compute = (bits & 0x400U) != 0;
  if ((needs_graphics && !((*family)->queueFlags & vk::QueueFlagBits::eGraphics)) ||
      (needs_compute && !((*family)->queueFlags & vk::QueueFlagBits::eCompute)))
    return reject(QueryPoolError::unsupported_queue_family, operation);
  return {};
}
} // namespace

terreate::Result<void> recordBeginQuery(const Device &device, const CommandBuffer &command,
                                        const QueryPool &pool, std::uint32_t query) {
  if (auto check = validateStatisticsQuery(device, command, pool, query, "recordBeginQuery");
      !check)
    return check;
  vkCmdBeginQuery(static_cast<VkCommandBuffer>(command.nativeHandle()), pool.nativeQueryPool(),
                  query, 0);
  return {};
}
terreate::Result<void> recordEndQuery(const Device &device, const CommandBuffer &command,
                                      const QueryPool &pool, std::uint32_t query) {
  if (auto check = validateStatisticsQuery(device, command, pool, query, "recordEndQuery"); !check)
    return check;
  vkCmdEndQuery(static_cast<VkCommandBuffer>(command.nativeHandle()), pool.nativeQueryPool(),
                query);
  return {};
}

bool QueryResults::available(std::size_t index) const noexcept {
  return index < availability.size() && availability[index] == QueryAvailability::available;
}
bool QueryResults::allAvailable() const noexcept {
  for (const auto state : availability)
    if (state != QueryAvailability::available)
      return false;
  return true;
}
std::span<const std::uint64_t> QueryResults::valuesOf(std::size_t index) const noexcept {
  if (!available(index) || (index + 1) * values_per_query > values.size())
    return {};
  return std::span<const std::uint64_t>{values}.subspan(index * values_per_query, values_per_query);
}

auto getQueryResults(const Device &device, const QueryPool &pool,
                     const QueryReadDescription &description) -> terreate::Result<QueryResults> {
  constexpr const char *operation = "getQueryResults";
  if (auto check = validateHostRange(device, pool, description.range, operation); !check)
    return std::unexpected(check.error());
  const auto &pool_description = *pool.description();
  const std::size_t per_query = pool.valuesPerQuery();
  const std::size_t stride_words = per_query + 1;
  const std::size_t count = description.range.count;
  std::vector<std::uint64_t> raw(count * stride_words, 0);
  VkQueryResultFlags flags = VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT;
  if (description.wait)
    flags |= VK_QUERY_RESULT_WAIT_BIT;
  const auto result = vkGetQueryPoolResults(
      static_cast<VkDevice>(device.nativeHandle()), pool.nativeQueryPool(), description.range.first,
      description.range.count, raw.size() * sizeof(std::uint64_t), raw.data(),
      stride_words * sizeof(std::uint64_t), flags);
  if (result != VK_SUCCESS && result != VK_NOT_READY)
    return std::unexpected(
        nativeError(result, "vkGetQueryPoolResults", "native query result read failed"));
  QueryResults out;
  out.identity = pool_description.identity;
  out.type = pool_description.type;
  out.first_query = description.range.first;
  out.values_per_query = static_cast<std::uint32_t>(per_query);
  out.pipeline_statistics = pool_description.pipeline_statistics;
  out.availability.resize(count, QueryAvailability::not_ready);
  out.values.assign(count * per_query, 0);
  for (std::size_t index = 0; index < count; ++index) {
    const auto *entry = raw.data() + index * stride_words;
    if (entry[per_query] == 0)
      continue;
    out.availability[index] = QueryAvailability::available;
    for (std::size_t value = 0; value < per_query; ++value)
      out.values[index * per_query + value] = entry[value];
  }
  return out;
}

auto timestampToNanoseconds(std::uint64_t ticks, const TimestampCapabilities &capabilities)
    -> terreate::Result<double> {
  const auto period = validateScale(capabilities);
  if (!period)
    return period;
  return static_cast<double>(ticks & timestampMask(capabilities.valid_bits)) * *period;
}

auto timestampDeltaNanoseconds(TimestampInterval interval,
                               const TimestampCapabilities &capabilities)
    -> terreate::Result<double> {
  const auto period = validateScale(capabilities);
  if (!period)
    return period;
  const auto delta = (interval.end - interval.begin) & timestampMask(capabilities.valid_bits);
  return static_cast<double>(delta) * *period;
}

auto toPipelineStatistics(vk::QueryPipelineStatisticFlags flags,
                          std::span<const std::uint64_t> values)
    -> terreate::Result<PipelineStatistics> {
  const auto bits = statisticBits(flags);
  if ((bits & ~core_statistic_mask) != 0 ||
      values.size() != static_cast<std::size_t>(std::popcount(bits)))
    return failure(QueryPoolError::invalid_result_values, "toPipelineStatistics",
                   "values must match the core statistic flags");
  PipelineStatistics out;
  const std::array<std::optional<std::uint64_t> *, 11> slots{
      &out.input_assembly_vertices,
      &out.input_assembly_primitives,
      &out.vertex_shader_invocations,
      &out.geometry_shader_invocations,
      &out.geometry_shader_primitives,
      &out.clipping_invocations,
      &out.clipping_primitives,
      &out.fragment_shader_invocations,
      &out.tessellation_control_shader_patches,
      &out.tessellation_evaluation_shader_invocations,
      &out.compute_shader_invocations};
  std::size_t next = 0;
  for (std::uint32_t bit = 0; bit < 11; ++bit)
    if ((bits >> bit) & 1U)
      *slots[bit] = values[next++];
  return out;
}
} // namespace terreate::graphics
