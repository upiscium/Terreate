#ifndef TERREATE_GRAPHICS_QUERY_POOL_HPP
#define TERREATE_GRAPHICS_QUERY_POOL_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <vector>

#include <terreate/core/result.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/measurement.hpp>

namespace terreate::graphics {

/// Largest `QueryPoolDescription::count` accepted (a documented, deterministic
/// bound; Vulkan itself states none). A larger request is `query_count_limit`.
inline constexpr std::uint32_t max_query_pool_query_count = 65536;

enum class QueryPoolError : std::uint8_t {
  invalid_device = 1,
  invalid_command_buffer,
  invalid_query_pool,
  not_recording,
  parent_mismatch,
  /// Zero or too many queries (see `query_count_limit`), an unknown type, or
  /// pipeline statistic flags that do not match the type.
  invalid_description,
  query_count_limit,
  /// The `pipelineStatisticsQuery` feature is not enabled on the Device.
  pipeline_statistics_not_enabled,
  /// The queue family (or, at creation, every planned queue family) has
  /// `timestampValidBits == 0`.
  timestamp_not_supported,
  synchronization2_not_enabled,
  /// The Vulkan 1.2 `hostQueryReset` feature is not enabled on the Device.
  host_query_reset_not_enabled,
  /// The command's queue family has neither graphics nor compute capability.
  unsupported_queue_family,
  wrong_query_type,
  invalid_query_range,
  invalid_stage,
  invalid_timestamp_bits,
  invalid_timestamp_period,
  /// The values handed to a mapping do not match the statistic flags.
  invalid_result_values,
  invalid_queue_family,
};
[[nodiscard]] const std::error_category &query_pool_error_category() noexcept;
[[nodiscard]] std::error_code make_error_code(QueryPoolError error) noexcept;

enum class QueryType : std::uint8_t {
  timestamp,
  pipeline_statistics,
};

/// `count` has no default: zero is `invalid_description`. For
/// `pipeline_statistics`, `pipeline_statistics` names the counters (the 11
/// core Vulkan 1.0 bits) and must be non-empty; for `timestamp` it must be
/// empty. `identity` is optional metadata copied into every result.
struct QueryPoolDescription {
  QueryType type = QueryType::timestamp;
  std::uint32_t count = 0;
  vk::QueryPipelineStatisticFlags pipeline_statistics{};
  MeasurementIdentity identity{};
};

/// Pure CPU validation of a description (no Device, no native call):
/// `invalid_description` for an unknown type, a zero count, statistic flags on a
/// timestamp pool, or empty / non-core statistic flags on a statistics pool;
/// `query_count_limit` above `max_query_pool_query_count`. `createQueryPool`
/// repeats it, then checks the Device's capabilities.
[[nodiscard]] auto validateQueryPoolDescription(const QueryPoolDescription &description)
    -> terreate::Result<void>;

/// A half-open range `[first, first + count)` of query indices.
struct QueryRange {
  std::uint32_t first = 0;
  std::uint32_t count = 0;
};

/// Move-only RAII owner of exactly one `VkQueryPool`. The Device is borrowed
/// and must outlive it. The application proves that no submitted command buffer
/// still uses the pool before destroying it or move-assigning over it (nothing
/// is tracked or waited for); host access is externally synchronized. The pool
/// performs no work of its own: no query is reset, written or read unless the
/// application calls the functions below.
class QueryPool final {
public:
  QueryPool() = delete;
  QueryPool(const QueryPool &) = delete;
  QueryPool &operator=(const QueryPool &) = delete;
  QueryPool(QueryPool &&) noexcept;
  QueryPool &operator=(QueryPool &&) noexcept;
  ~QueryPool();

  [[nodiscard]] bool valid() const noexcept;
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
  [[nodiscard]] vk::QueryPool nativeHandle() const noexcept;
  [[nodiscard]] VkQueryPool nativeQueryPool() const noexcept;
  [[nodiscard]] vk::Device nativeDevice() const noexcept;
  [[nodiscard]] bool correlatedWith(const Device &) const noexcept;
  /// The description the pool was created with. Null for moved-from values.
  [[nodiscard]] const QueryPoolDescription *description() const noexcept;
  /// The number of 64-bit values one query yields: 1 for a timestamp, the
  /// number of enabled statistic bits otherwise. 0 for moved-from values.
  [[nodiscard]] std::uint32_t valuesPerQuery() const noexcept;

private:
  struct Impl;
  explicit QueryPool(std::unique_ptr<Impl>) noexcept;
  std::unique_ptr<Impl> implementation_;
  friend auto createQueryPool(const Device &, const QueryPoolDescription &)
      -> terreate::Result<QueryPool>;
};

/// Validate, then issue one `vkCreateQueryPool`. Rejected before the native
/// call: an invalid Device, a zero or too large count, an unknown type or
/// mismatched statistic flags, `pipeline_statistics_not_enabled` when the
/// feature was not enabled on the Device, and `timestamp_not_supported` when no
/// planned queue family has timestamp support. Nothing is enabled implicitly.
[[nodiscard]] auto createQueryPool(const Device &device, const QueryPoolDescription &description)
    -> terreate::Result<QueryPool>;

/// What the application needs to record and convert timestamps for one queue
/// family. `valid_bits == 0` means the family cannot write timestamps (an
/// observation, not an error). `period_ns` is `limits.timestampPeriod`, the
/// nanoseconds per tick. `compute_and_graphics` is
/// `limits.timestampComputeAndGraphics` (every graphics and compute family then
/// supports timestamps).
struct TimestampCapabilities {
  std::uint32_t valid_bits = 0;
  float period_ns = 0.0F;
  bool compute_and_graphics = false;

  [[nodiscard]] bool supported() const noexcept { return valid_bits != 0; }
};

/// Pure observations of an already captured snapshot; `invalid_queue_family`
/// when the index is outside the snapshot's queue family list.
[[nodiscard]] auto queryTimestampCapabilities(const PhysicalDeviceCapabilities &capabilities,
                                              std::uint32_t queue_family_index)
    -> terreate::Result<TimestampCapabilities>;
/// The same, from the Device's plan (`invalid_device` for a moved-from Device).
[[nodiscard]] auto queryTimestampCapabilities(const Device &device,
                                              std::uint32_t queue_family_index)
    -> terreate::Result<TimestampCapabilities>;

/// Record exactly one `vkCmdResetQueryPool` for the range. Queries must be
/// reset before they are written; the application decides when (outside a
/// render pass, which is not tracked). Needs a recording CommandBuffer of this
/// Device and a graphics or compute queue family. No barriers, submission or
/// waits are performed and no state is inferred.
[[nodiscard]] terreate::Result<void> recordResetQueryPool(const Device &device,
                                                          const CommandBuffer &command,
                                                          const QueryPool &pool, QueryRange range);

/// Reset a range from the host with one `vkResetQueryPool`; needs the Vulkan 1.2
/// `hostQueryReset` feature enabled (`host_query_reset_not_enabled` otherwise).
/// The application guarantees that no pending GPU work uses those queries.
[[nodiscard]] terreate::Result<void> resetQueryPoolHost(const Device &device, const QueryPool &pool,
                                                        QueryRange range);

/// Record exactly one `vkCmdWriteTimestamp2` (needs `synchronization2`
/// enabled, as submission does). `stage` is exactly one stage bit (a mask is accepted only to be
/// refused as `invalid_stage`). The pool must be a timestamp pool of this Device, `query < count`,
/// and the command's queue family must have `timestampValidBits > 0`. The query must be in the
/// reset state. Nothing is submitted or waited for.
[[nodiscard]] terreate::Result<void>
recordWriteTimestamp(const Device &device, const CommandBuffer &command, const QueryPool &pool,
                     std::uint32_t query, vk::PipelineStageFlags2 stage);

/// Record exactly one `vkCmdBeginQuery` / `vkCmdEndQuery` (flags are zero) on a
/// pipeline statistics pool. Same validation as the other recorders; the
/// command's queue family needs graphics or compute capability. Begin and end
/// pairing and the reset state are the application's.
[[nodiscard]] terreate::Result<void> recordBeginQuery(const Device &device,
                                                      const CommandBuffer &command,
                                                      const QueryPool &pool, std::uint32_t query);
[[nodiscard]] terreate::Result<void> recordEndQuery(const Device &device,
                                                    const CommandBuffer &command,
                                                    const QueryPool &pool, std::uint32_t query);

/// Whether one query had a result when it was read. A query that was reset and
/// not yet written (or whose work has not completed) is `not_ready`.
enum class QueryAvailability : std::uint8_t { not_ready, available };

/// A value snapshot of `vkGetQueryPoolResults`. Entry `i` describes query
/// `first_query + i`. `values` always holds `values_per_query` entries per query;
/// entries of a `not_ready` query are zero and must not be read as measurements
/// (`valuesOf` returns an empty span for them).
struct QueryResults {
  MeasurementIdentity identity{};
  QueryType type = QueryType::timestamp;
  std::uint32_t first_query = 0;
  std::uint32_t values_per_query = 1;
  vk::QueryPipelineStatisticFlags pipeline_statistics{};
  std::vector<QueryAvailability> availability{};
  std::vector<std::uint64_t> values{};

  [[nodiscard]] std::size_t size() const noexcept { return availability.size(); }
  [[nodiscard]] bool available(std::size_t index) const noexcept;
  [[nodiscard]] bool allAvailable() const noexcept;
  [[nodiscard]] std::span<const std::uint64_t> valuesOf(std::size_t index) const noexcept;
};

struct QueryReadDescription {
  QueryRange range{};
  /// False: one `vkGetQueryPoolResults` without `VK_QUERY_RESULT_WAIT_BIT`;
  /// unfinished queries are reported `not_ready`. True: the host blocks until
  /// every query is available. Waiting on a query that was reset and never
  /// submitted for writing blocks forever: that is the application's contract.
  bool wait = false;
};

/// One `vkGetQueryPoolResults` with 64-bit values and the availability flag, so
/// availability is always explicit. A not-ready query is a normal result
/// (`VK_NOT_READY` is not an error); any other native failure is an error.
/// Partial results are not offered.
[[nodiscard]] auto getQueryResults(const Device &device, const QueryPool &pool,
                                   const QueryReadDescription &description)
    -> terreate::Result<QueryResults>;

/// Timestamp ticks to nanoseconds: `(ticks & mask(valid_bits)) * period_ns`.
/// `valid_bits` must be 1..64 and `period_ns` finite and positive; otherwise
/// `invalid_timestamp_bits` / `invalid_timestamp_period`. The result is a
/// `double`; an absolute timestamp has no meaning across queues or devices.
[[nodiscard]] auto timestampToNanoseconds(std::uint64_t ticks,
                                          const TimestampCapabilities &capabilities)
    -> terreate::Result<double>;

struct TimestampInterval {
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
};
/// The elapsed nanoseconds between two timestamps of one queue family. The
/// difference is taken modulo `2^valid_bits`, so one wrap of a counter with
/// fewer than 64 valid bits is handled; an interval longer than one wrap cannot
/// be told apart and is the application's to avoid. Same validation as above.
[[nodiscard]] auto timestampDeltaNanoseconds(TimestampInterval interval,
                                             const TimestampCapabilities &capabilities)
    -> terreate::Result<double>;

/// The 11 core pipeline statistics counters. A counter is present only when its
/// flag was part of the query.
struct PipelineStatistics {
  std::optional<std::uint64_t> input_assembly_vertices{};
  std::optional<std::uint64_t> input_assembly_primitives{};
  std::optional<std::uint64_t> vertex_shader_invocations{};
  std::optional<std::uint64_t> geometry_shader_invocations{};
  std::optional<std::uint64_t> geometry_shader_primitives{};
  std::optional<std::uint64_t> clipping_invocations{};
  std::optional<std::uint64_t> clipping_primitives{};
  std::optional<std::uint64_t> fragment_shader_invocations{};
  std::optional<std::uint64_t> tessellation_control_shader_patches{};
  std::optional<std::uint64_t> tessellation_evaluation_shader_invocations{};
  std::optional<std::uint64_t> compute_shader_invocations{};
};

/// Map the values of one query to named counters. Vulkan stores the counters
/// of the enabled bits in ascending bit order, which is the member order above.
/// `invalid_result_values` unless `values.size()` equals the number of bits in
/// `flags` and `flags` holds only the 11 core bits.
[[nodiscard]] auto toPipelineStatistics(vk::QueryPipelineStatisticFlags flags,
                                        std::span<const std::uint64_t> values)
    -> terreate::Result<PipelineStatistics>;

} // namespace terreate::graphics

namespace std {
template <> struct is_error_code_enum<terreate::graphics::QueryPoolError> : true_type {};
} // namespace std

#endif // TERREATE_GRAPHICS_QUERY_POOL_HPP
