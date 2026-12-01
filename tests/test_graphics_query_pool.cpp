// QueryPool, timestamps, pipeline statistics, query results and memory statistics (#341).
//
// `cpu` needs no device: the pure description validation, the error category, the timestamp
// conversion math (hand-computed values, including a wrap with fewer than 64 valid bits and a
// period that is not 1), the pipeline statistics mapping order, the result accessors and the
// capability observation over a synthetic snapshot.
//
// `gpu` runs on headless Instances, requires the validation layer (without it the test fails, it
// never passes) and exercises, per physical device that qualifies: two timestamps around a
// vkCmdFillBuffer in one submission read after a fence wait, `not_ready` for queries that were
// reset and never written, a host reset when hostQueryReset is enabled, a compute-shader-invocation
// pipeline statistic when pipelineStatisticsQuery is enabled, the named errors of a Device that
// enabled none of those features, and the Allocator memory budget and statistics. A capability
// the device lacks is a printed `note=SKIP` line with its reason, never a silent pass.
#include <terreate/graphics/query_pool.hpp>

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/compute_pipeline.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/memory_statistics.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
using namespace terreate::graphics;
using Error = QueryPoolError;

// Offline-compiled and validated (spirv-val --target-env vulkan1.3) fixture; no compiler at run
// time. 63 words, SHA-256 of the .spv:
// 1232bd2258e11b185964a2ff786631677b87a2c800e82ec894e11aa57f0c353e
//   glslangValidator -V -g0 --target-env vulkan1.3 -S comp -o empty.spv empty.comp
// GLSL: #version 450
//       layout(local_size_x = 64) in;
//       void main() {}
constexpr std::array<std::uint32_t, 63> empty_words{
    0x07230203, 0x00010600, 0x0008000b, 0x0000000b, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0005000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x00060010, 0x00000004, 0x00000011,
    0x00000040, 0x00000001, 0x00000001, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002,
    0x00040015, 0x00000006, 0x00000020, 0x00000000, 0x00040017, 0x00000007, 0x00000006, 0x00000003,
    0x0004002b, 0x00000006, 0x00000008, 0x00000040, 0x0004002b, 0x00000006, 0x00000009, 0x00000001,
    0x0006002c, 0x00000007, 0x0000000a, 0x00000008, 0x00000009, 0x00000009, 0x00050036, 0x00000002,
    0x00000004, 0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x000100fd, 0x00010038,
};
constexpr std::uint32_t dispatch_groups = 2;
constexpr std::uint64_t dispatch_invocations = std::uint64_t{dispatch_groups} * 64;
constexpr vk::DeviceSize fill_bytes = 1U << 20;

const char *test_name = "graphics.query_pool.cpu";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

int blocked(const char *message) {
  std::fprintf(stderr, "%s: validation=BLOCKED: %s\n", test_name, message);
  std::fflush(stderr);
  return EXIT_FAILURE;
}

void note(const char *message) { std::printf("graphics.query_pool: note=SKIP %s\n", message); }

template <typename T> bool hasError(const terreate::Result<T> &result, Error error) {
  return !result && result.error().code() == make_error_code(error);
}

// Exact comparison is intended: every expected value below is an exact multiple of a power-of-two
// fraction, so the double arithmetic is exact.
bool equals(const terreate::Result<double> &result, double expected) {
  return result && result.value() == expected;
}

static_assert(std::is_error_code_enum_v<QueryPoolError>);
static_assert(!std::is_default_constructible_v<QueryPool>);
static_assert(!std::is_copy_constructible_v<QueryPool>);
static_assert(!std::is_copy_assignable_v<QueryPool>);
static_assert(std::is_nothrow_move_constructible_v<QueryPool>);
static_assert(std::is_nothrow_move_assignable_v<QueryPool>);

int cpuTest() {
  // Error enum and category.
  const std::error_code first = Error::invalid_device;
  const std::error_code last = Error::invalid_queue_family;
  check(first.category() == query_pool_error_category() && first != last &&
            std::string_view{query_pool_error_category().name()} ==
                "terreate.graphics.query_pool" &&
            first.message() == "invalid logical Device" &&
            last.message() == "queue family index outside the capability snapshot" &&
            std::error_code{static_cast<int>(Error::timestamp_not_supported),
                            query_pool_error_category()} ==
                make_error_code(Error::timestamp_not_supported),
        "named category and messages");
  check(std::error_code{99, query_pool_error_category()}.message() == "unknown query pool error",
        "an unknown value has a fallback message");

  // Description validation (pure).
  QueryPoolDescription description;
  check(hasError(validateQueryPoolDescription(description), Error::invalid_description),
        "a default description (count 0) is invalid");
  description.count = 8;
  check(validateQueryPoolDescription(description).has_value(), "a timestamp pool of 8 is valid");
  description.count = max_query_pool_query_count;
  check(validateQueryPoolDescription(description).has_value(), "the documented bound is valid");
  description.count = max_query_pool_query_count + 1;
  check(hasError(validateQueryPoolDescription(description), Error::query_count_limit),
        "one above the bound is query_count_limit");
  description.count = 4;
  description.pipeline_statistics = vk::QueryPipelineStatisticFlagBits::eComputeShaderInvocations;
  check(hasError(validateQueryPoolDescription(description), Error::invalid_description),
        "statistic flags on a timestamp pool are refused");
  description.type = QueryType::pipeline_statistics;
  check(validateQueryPoolDescription(description).has_value(), "a statistics pool with a flag");
  description.pipeline_statistics = {};
  check(hasError(validateQueryPoolDescription(description), Error::invalid_description),
        "a statistics pool without flags is refused");
  description.pipeline_statistics = vk::QueryPipelineStatisticFlags{0x800U};
  check(hasError(validateQueryPoolDescription(description), Error::invalid_description),
        "a non-core statistic bit is refused");
  description.type = static_cast<QueryType>(7);
  check(hasError(validateQueryPoolDescription(description), Error::invalid_description),
        "an unknown type is refused");

  // Timestamp conversion, hand computed.
  const TimestampCapabilities plain{64, 1.0F, true};
  const TimestampCapabilities scaled{64, 2.5F, true};
  const TimestampCapabilities narrow{36, 2.5F, false};
  const TimestampCapabilities tiny{8, 2.0F, false};
  check(equals(timestampToNanoseconds(1000, plain), 1000.0), "period 1: 1000 ticks = 1000 ns");
  check(equals(timestampToNanoseconds(4, scaled), 10.0), "period 2.5: 4 ticks = 10 ns");
  check(equals(timestampToNanoseconds(0, scaled), 0.0), "zero ticks = 0 ns");
  check(equals(timestampToNanoseconds((std::uint64_t{1} << 40) | 7, narrow), 17.5),
        "bits above the 36 valid ones are masked: 7 ticks * 2.5 = 17.5 ns");
  check(equals(timestampDeltaNanoseconds({100, 350}, scaled), 625.0),
        "no wrap: 250 ticks * 2.5 = 625 ns");
  // 36 valid bits: begin = 2^36 - 10, end = 5 wraps; delta = 15 ticks * 2.5 = 37.5 ns.
  check(equals(timestampDeltaNanoseconds({(std::uint64_t{1} << 36) - 10, 5}, narrow), 37.5),
        "one wrap of a 36-bit counter: 15 ticks * 2.5 = 37.5 ns");
  // 8 valid bits: begin = 250, end = 4 wraps; delta = 10 ticks * 2.0 = 20 ns.
  check(equals(timestampDeltaNanoseconds({250, 4}, tiny), 20.0),
        "one wrap of an 8-bit counter: 10 ticks * 2 = 20 ns");
  // 64 valid bits: the unsigned subtraction wraps by itself.
  check(equals(timestampDeltaNanoseconds({std::numeric_limits<std::uint64_t>::max() - 1, 3}, plain),
               5.0),
        "one wrap of a 64-bit counter: 5 ticks");
  check(equals(timestampDeltaNanoseconds({7, 7}, narrow), 0.0), "equal timestamps are 0 ns");
  check(hasError(timestampToNanoseconds(1, {0, 1.0F, true}), Error::invalid_timestamp_bits) &&
            hasError(timestampToNanoseconds(1, {65, 1.0F, true}), Error::invalid_timestamp_bits) &&
            hasError(timestampDeltaNanoseconds({1, 2}, {0, 1.0F, true}),
                     Error::invalid_timestamp_bits),
        "valid bits outside 1..64 are refused");
  check(
      hasError(timestampToNanoseconds(1, {64, 0.0F, true}), Error::invalid_timestamp_period) &&
          hasError(timestampToNanoseconds(1, {64, -1.0F, true}), Error::invalid_timestamp_period) &&
          hasError(timestampToNanoseconds(1, {64, std::nanf(""), true}),
                   Error::invalid_timestamp_period) &&
          hasError(
              timestampDeltaNanoseconds({1, 2}, {64, std::numeric_limits<float>::infinity(), true}),
              Error::invalid_timestamp_period),
      "a zero, negative, NaN or infinite period is refused");

  // Pipeline statistics mapping: ascending bit order.
  using Flag = vk::QueryPipelineStatisticFlagBits;
  const std::array<std::uint64_t, 3> three{11, 22, 33};
  const auto partial =
      toPipelineStatistics(Flag::eInputAssemblyVertices | Flag::eVertexShaderInvocations |
                               Flag::eComputeShaderInvocations,
                           three);
  check(partial && partial->input_assembly_vertices == 11 &&
            partial->vertex_shader_invocations == 22 && partial->compute_shader_invocations == 33 &&
            !partial->input_assembly_primitives && !partial->geometry_shader_invocations &&
            !partial->geometry_shader_primitives && !partial->clipping_invocations &&
            !partial->clipping_primitives && !partial->fragment_shader_invocations &&
            !partial->tessellation_control_shader_patches &&
            !partial->tessellation_evaluation_shader_invocations,
        "three flags map to three named counters in bit order; the rest are absent");
  const std::array<std::uint64_t, 11> all{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
  const auto every = toPipelineStatistics(vk::QueryPipelineStatisticFlags{0x7FFU}, all);
  check(every && every->input_assembly_vertices == 1 && every->input_assembly_primitives == 2 &&
            every->vertex_shader_invocations == 3 && every->geometry_shader_invocations == 4 &&
            every->geometry_shader_primitives == 5 && every->clipping_invocations == 6 &&
            every->clipping_primitives == 7 && every->fragment_shader_invocations == 8 &&
            every->tessellation_control_shader_patches == 9 &&
            every->tessellation_evaluation_shader_invocations == 10 &&
            every->compute_shader_invocations == 11,
        "all 11 core flags map to the 11 counters in Vulkan's order");
  check(hasError(toPipelineStatistics(Flag::eVertexShaderInvocations, three),
                 Error::invalid_result_values) &&
            hasError(toPipelineStatistics({}, three), Error::invalid_result_values) &&
            hasError(toPipelineStatistics(vk::QueryPipelineStatisticFlags{0x800U},
                                          std::span<const std::uint64_t>{three}.first(1)),
                     Error::invalid_result_values),
        "a value count that does not match the flags, or a non-core bit, is refused");

  // Result accessors.
  QueryResults results;
  results.values_per_query = 2;
  results.availability = {QueryAvailability::available, QueryAvailability::not_ready,
                          QueryAvailability::available};
  results.values = {5, 6, 0, 0, 7, 8};
  check(results.size() == 3 && results.available(0) && !results.available(1) &&
            results.available(2) && !results.available(3) && !results.allAvailable(),
        "availability per query; an index outside the results is not available");
  check(results.valuesOf(0).size() == 2 && results.valuesOf(0)[1] == 6 &&
            results.valuesOf(1).empty() && results.valuesOf(2)[0] == 7 &&
            results.valuesOf(3).empty(),
        "values of an available query, an empty span otherwise");
  results.availability[1] = QueryAvailability::available;
  check(results.allAvailable(), "allAvailable when every query is");
  check(QueryResults{}.allAvailable() && QueryResults{}.valuesOf(0).empty(),
        "empty results are trivially all available and have no values");

  // Capability observation over a synthetic snapshot.
  PhysicalDeviceCapabilities capabilities;
  capabilities.properties.limits.timestampPeriod = 2.0F;
  capabilities.properties.limits.timestampComputeAndGraphics = VK_TRUE;
  capabilities.queue_families.resize(2);
  capabilities.queue_families[0].timestampValidBits = 0;
  capabilities.queue_families[1].timestampValidBits = 36;
  const auto none = queryTimestampCapabilities(capabilities, 0);
  const auto some = queryTimestampCapabilities(capabilities, 1);
  check(none && !none->supported() && none->valid_bits == 0 && none->period_ns == 2.0F &&
            none->compute_and_graphics,
        "valid bits 0 is an explicit 'not supported' observation, not an error");
  check(some && some->supported() && some->valid_bits == 36, "valid bits of the second family");
  check(hasError(queryTimestampCapabilities(capabilities, 2), Error::invalid_queue_family),
        "an index outside the snapshot is a named error");
  if (failures == 0)
    std::puts("graphics.query_pool.cpu: cpu=PASS");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

// ---------------------------------------------------------------------------------------------
// GPU

bool hasName(const std::vector<std::string> &names, std::string_view wanted) {
  return std::ranges::any_of(names, [&](const auto &name) { return name == wanted; });
}

struct ValidationRecorder {
  std::atomic<std::size_t> warnings_or_errors{0};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    if (event.severity != terreate::DiagnosticSeverity::warning &&
        event.severity != terreate::DiagnosticSeverity::error)
      return;
    for (const auto &category : event.categories) {
      if (category == "VALIDATION") {
        std::fprintf(stderr, "graphics.query_pool: validation message: %s\n",
                     event.message.c_str());
        warnings_or_errors.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

int identity_domain = 0;

// Submit one command buffer with a fence and wait for it. The recorders never do this; the
// application does, and decides when.
bool submitAndWait(const Device &device, Queue queue, const CommandBuffer &command,
                   std::uint64_t serial) {
  auto fence = createFence(device, {});
  if (!fence)
    return false;
  const std::array<const CommandBuffer *, 1> buffers{&command};
  const auto receipt =
      submitFenced(device, queue, *fence, CompletionIdentity{&identity_domain, serial},
                   {.command_buffers = buffers});
  if (!receipt)
    return false;
  const auto waited = fence->wait(std::numeric_limits<std::uint64_t>::max());
  return waited && *waited == WaitStatus::satisfied;
}

// `rich` asks for the features and extension the query primitives can use, all optional except
// synchronization2 (which submission needs); the other Device asks for nothing at all.
std::optional<Device> makeDevice(const Instance &instance, const PhysicalDeviceCandidate &candidate,
                                 std::size_t family, bool rich) {
  DeviceDescription description;
  if (rich) {
    description.required_features_13.synchronization2 = VK_TRUE;
    description.optional_features.pipelineStatisticsQuery = VK_TRUE;
    description.optional_features_12.hostQueryReset = VK_TRUE;
    description.optional_extensions = {"VK_EXT_memory_budget"};
  }
  DeviceQueueRequest request;
  request.caller_id = "query-pool";
  request.required_flags = vk::QueueFlagBits::eCompute;
  request.allowed_family_indices = {family};
  description.queue_requests.push_back(request);
  const auto plan = resolveDevice(candidate, description);
  if (!plan) {
    std::fprintf(stderr, "graphics.query_pool: resolveDevice: %s\n",
                 plan.error().code().message().c_str());
    return std::nullopt;
  }
  auto device = createDevice(instance, *plan);
  if (!device)
    return std::nullopt;
  return std::move(*device);
}

struct Recording {
  CommandPool pool;
  CommandBuffer command;
};
// A pool and one primary CommandBuffer, optionally already recording.
std::optional<Recording> makeRecording(const Device &device, std::size_t family, bool begin) {
  CommandPoolDescription description;
  description.queue_family_index = static_cast<std::uint32_t>(family);
  auto pool = createCommandPool(device, description);
  if (!pool)
    return std::nullopt;
  auto command = pool->allocatePrimary();
  if (!command || (begin && !command->begin()))
    return std::nullopt;
  return Recording{std::move(*pool), std::move(*command)};
}

struct Context {
  const Instance &instance;
  const PhysicalDeviceCandidate &candidate;
  const Device &device;
  const Device &plain;
  std::size_t family;
  Queue queue;
  const Allocator &allocator;
};

constexpr vk::PipelineStageFlags2 all_commands = vk::PipelineStageFlagBits2::eAllCommands;

int timestampTest(const Context &ctx) {
  const auto &device = ctx.device;
  const auto capabilities =
      queryTimestampCapabilities(device, static_cast<std::uint32_t>(ctx.family));
  if (!check(capabilities && capabilities->supported() && capabilities->period_ns > 0.0F &&
                 capabilities->valid_bits <= 64,
             "the queue family reports timestamp support, a period and valid bits"))
    return EXIT_FAILURE;
  check(equals(timestampToNanoseconds(1, *capabilities),
               static_cast<double>(capabilities->period_ns)),
        "one tick converts to exactly the device period");
  check(hasError(queryTimestampCapabilities(device, 4096), Error::invalid_queue_family),
        "a queue family outside the device is a named error");

  QueryPoolDescription description;
  description.type = QueryType::timestamp;
  description.count = 4;
  description.identity = {"fill", "pass-7"};
  auto pool = createQueryPool(device, description);
  auto idle = createQueryPool(device, {QueryType::timestamp, 2, {}, {"idle", "pass-8"}});
  auto foreign = createQueryPool(ctx.plain, {QueryType::timestamp, 2, {}, {}});
  if (!pool || !idle || !foreign)
    return blocked("timestamp QueryPools");
  check(pool->valid() && pool->correlatedWith(device) && !pool->correlatedWith(ctx.plain) &&
            pool->valuesPerQuery() == 1 && pool->description() != nullptr &&
            pool->description()->count == 4 && pool->description()->identity.name == "fill" &&
            pool->nativeHandle() != vk::QueryPool{},
        "pool state, parent correlation and description");
  check(hasError(
            createQueryPool(device, {QueryType::timestamp, max_query_pool_query_count + 1, {}, {}}),
            Error::query_count_limit) &&
            hasError(createQueryPool(device, {}), Error::invalid_description),
        "an invalid description is refused before the native call");

  // Moved-from behavior.
  auto source = createQueryPool(device, {QueryType::timestamp, 1, {}, {}});
  if (!source)
    return blocked("a QueryPool to move");
  const QueryPool target = std::move(*source);
  check(!source->valid() && source->description() == nullptr && source->valuesPerQuery() == 0 &&
            !source->correlatedWith(device) && source->nativeHandle() == vk::QueryPool{} &&
            target.valid() && target.correlatedWith(device),
        "a moved-from QueryPool is empty and the target is intact");

  BufferDescription buffer_description;
  buffer_description.size = fill_bytes;
  buffer_description.usage = vk::BufferUsageFlagBits::eTransferDst;
  buffer_description.allocation = bufferAllocationFor(BufferMemoryIntent::device_local);
  auto buffer = createBuffer(ctx.allocator, buffer_description);
  auto idle_recording = makeRecording(device, ctx.family, false);
  auto foreign_recording = makeRecording(ctx.plain, ctx.family, true);
  auto recording = makeRecording(device, ctx.family, false);
  if (!buffer || !idle_recording || !foreign_recording || !recording)
    return blocked("Buffer and CommandBuffers");
  const auto &command = recording->command;
  const QueryRange everything{0, 4};

  check(hasError(recordResetQueryPool(device, idle_recording->command, *pool, everything),
                 Error::not_recording) &&
            hasError(recordWriteTimestamp(device, idle_recording->command, *pool, 0, all_commands),
                     Error::not_recording),
        "an initial CommandBuffer rejects the recorders");
  if (!recording->command.begin())
    return blocked("begin the CommandBuffer");
  check(
      hasError(recordResetQueryPool(device, foreign_recording->command, *pool, everything),
               Error::parent_mismatch) &&
          hasError(recordResetQueryPool(ctx.plain, foreign_recording->command, *pool, everything),
                   Error::parent_mismatch) &&
          hasError(recordResetQueryPool(device, command, *source, everything),
                   Error::invalid_query_pool) &&
          hasError(recordResetQueryPool(device, command, *pool, {2, 3}),
                   Error::invalid_query_range) &&
          hasError(recordResetQueryPool(device, command, *pool, {0, 0}),
                   Error::invalid_query_range) &&
          hasError(recordResetQueryPool(device, command, *pool, {4, 1}),
                   Error::invalid_query_range),
      "Device and pool parents, a moved-from pool and a bad range are refused before native calls");
  check(hasError(recordWriteTimestamp(device, command, *pool, 4, all_commands),
                 Error::invalid_query_range) &&
            hasError(recordWriteTimestamp(device, command, *pool, 0, vk::PipelineStageFlagBits2{}),
                     Error::invalid_stage) &&
            hasError(recordWriteTimestamp(device, command, *pool, 0,
                                          vk::PipelineStageFlagBits2::eAllTransfer |
                                              vk::PipelineStageFlagBits2::eComputeShader),
                     Error::invalid_stage) &&
            hasError(recordWriteTimestamp(device, command, *foreign, 0, all_commands),
                     Error::parent_mismatch) &&
            hasError(recordBeginQuery(device, command, *pool, 0), Error::wrong_query_type) &&
            hasError(recordEndQuery(device, command, *pool, 0), Error::wrong_query_type),
        "index, stage, parent and query type are validated before native calls");

  // The application decides every step: reset, begin timestamp, work, end timestamp.
  if (!recordResetQueryPool(device, command, *pool, everything) ||
      !recordResetQueryPool(device, command, *idle, {0, 2}) ||
      !recordWriteTimestamp(device, command, *pool, 0, all_commands))
    return blocked("record reset and the first timestamp");
  vkCmdFillBuffer(static_cast<VkCommandBuffer>(command.nativeHandle()), buffer->nativeBuffer(), 0,
                  VK_WHOLE_SIZE, 0x5A5A5A5AU);
  if (!recordWriteTimestamp(device, command, *pool, 1, all_commands) || !recording->command.end())
    return blocked("record the second timestamp and end");
  if (!submitAndWait(device, ctx.queue, command, 1))
    return blocked("submit and wait for the timestamp CommandBuffer");

  const auto read = getQueryResults(device, *pool, {everything, false});
  if (!check(read && read->size() == 4, "one result entry per requested query"))
    return EXIT_FAILURE;
  check(read->available(0) && read->available(1) && !read->available(2) && !read->available(3) &&
            !read->allAvailable() && read->valuesOf(2).empty() && read->valuesOf(3).empty() &&
            read->availability[2] == QueryAvailability::not_ready,
        "written queries are available, reset and never written queries are not_ready");
  check(read->identity.name == "fill" && read->identity.caller_id == "pass-7" &&
            read->type == QueryType::timestamp && read->first_query == 0 &&
            read->values_per_query == 1,
        "the result carries the pool identity, type and layout");
  if (!check(read->valuesOf(0).size() == 1 && read->valuesOf(1).size() == 1,
             "one 64-bit value per available timestamp"))
    return EXIT_FAILURE;
  const auto begin_ticks = read->valuesOf(0)[0];
  const auto end_ticks = read->valuesOf(1)[0];
  const auto delta = timestampDeltaNanoseconds({begin_ticks, end_ticks}, *capabilities);
  check(delta && delta.value() >= 0.0 && delta.value() < 1.0e10,
        "end minus begin is a small non-negative number of nanoseconds");
  if (capabilities->valid_bits == 64)
    check(end_ticks >= begin_ticks, "end >= begin in raw ticks");
  std::printf("graphics.query_pool: note=timestamp delta %.0f ns (valid bits %u, period %g ns)\n",
              delta.value_or(-1.0), capabilities->valid_bits,
              static_cast<double>(capabilities->period_ns));

  const auto waited = getQueryResults(device, *pool, {{0, 2}, true});
  check(waited && waited->allAvailable() && waited->valuesOf(0)[0] == begin_ticks &&
            waited->valuesOf(1)[0] == end_ticks,
        "a waiting read of the written range is all available with the same values");
  const auto untouched = getQueryResults(device, *idle, {{0, 2}, false});
  check(untouched && untouched->size() == 2 && !untouched->available(0) &&
            !untouched->available(1) && untouched->identity.caller_id == "pass-8",
        "a pool that was reset and never written reads not_ready without waiting");
  const auto offset = getQueryResults(device, *pool, {{1, 1}, false});
  check(offset && offset->size() == 1 && offset->first_query == 1 && offset->available(0) &&
            offset->valuesOf(0)[0] == end_ticks,
        "a read starting at query 1 returns that query only");
  check(hasError(getQueryResults(device, *pool, {{3, 2}, false}), Error::invalid_query_range) &&
            hasError(getQueryResults(device, *pool, {{0, 0}, false}), Error::invalid_query_range) &&
            hasError(getQueryResults(ctx.plain, *pool, {everything, false}),
                     Error::parent_mismatch) &&
            hasError(getQueryResults(device, *source, {everything, false}),
                     Error::invalid_query_pool),
        "a bad range, a foreign Device and a moved-from pool are refused");

  if (device.plan()->enabledFeatures12().hostQueryReset) {
    const auto reset = resetQueryPoolHost(device, *pool, everything);
    const auto after = getQueryResults(device, *pool, {everything, false});
    check(reset && after && !after->available(0) && !after->available(1),
          "a host reset returns written queries to not_ready");
    check(hasError(resetQueryPoolHost(device, *pool, {3, 2}), Error::invalid_query_range),
          "a host reset range is validated");
  } else {
    note("host query reset: hostQueryReset is not supported or not enabled on this device");
  }

  // A Device that enabled nothing: the capability errors are named, not silent.
  check(hasError(resetQueryPoolHost(ctx.plain, *foreign, {0, 1}),
                 Error::host_query_reset_not_enabled),
        "host reset without hostQueryReset is a named error");
  auto plain_recording = makeRecording(ctx.plain, ctx.family, true);
  if (!plain_recording)
    return blocked("a CommandBuffer on the plain Device");
  check(
      hasError(recordWriteTimestamp(ctx.plain, plain_recording->command, *foreign, 0, all_commands),
               Error::synchronization2_not_enabled),
      "a timestamp without synchronization2 is a named error");
  return EXIT_SUCCESS;
}

int statisticsTest(const Context &ctx) {
  const auto &device = ctx.device;
  constexpr auto flags = vk::QueryPipelineStatisticFlagBits::eVertexShaderInvocations |
                         vk::QueryPipelineStatisticFlagBits::eComputeShaderInvocations;
  check(hasError(createQueryPool(ctx.plain, {QueryType::pipeline_statistics, 1, flags, {}}),
                 Error::pipeline_statistics_not_enabled),
        "pipeline statistics without the enabled feature is a named error");
  if (!device.plan()->enabledFeatures10().pipelineStatisticsQuery) {
    note("pipeline statistics: pipelineStatisticsQuery is not supported by this device");
    return EXIT_SUCCESS;
  }
  auto pool =
      createQueryPool(device, {QueryType::pipeline_statistics, 2, flags, {"dispatch", "s-1"}});
  if (!pool)
    return blocked("pipeline statistics QueryPool");
  check(pool->valuesPerQuery() == 2, "two enabled counters give two values per query");

  auto layout = createPipelineLayout(device, PipelineLayoutDescription{});
  const auto binary = SpirvBinary::fromWords(empty_words);
  if (!layout || !binary)
    return blocked("PipelineLayout and the empty compute shader");
  auto shader = createShaderModule(device, *binary);
  if (!shader)
    return blocked("ShaderModule");
  auto pipeline =
      createComputePipeline(device, *shader, *layout, ComputePipelineDescription{"main"});
  auto recording = makeRecording(device, ctx.family, true);
  if (!pipeline || !recording)
    return blocked("ComputePipeline and CommandBuffer");
  const auto &command = recording->command;

  check(hasError(recordBeginQuery(device, command, *pool, 2), Error::invalid_query_range) &&
            hasError(recordWriteTimestamp(device, command, *pool, 0, all_commands),
                     Error::wrong_query_type),
        "a statistics pool refuses an out-of-range query and a timestamp write");
  if (!recordResetQueryPool(device, command, *pool, {0, 2}) ||
      !recordBindPipeline(device, command, *pipeline) ||
      !recordBeginQuery(device, command, *pool, 0) ||
      !recordDispatch(device, command, dispatch_groups, 1, 1) ||
      !recordEndQuery(device, command, *pool, 0) || !recording->command.end())
    return blocked("record the statistics dispatch");
  if (!submitAndWait(device, ctx.queue, command, 2))
    return blocked("submit and wait for the statistics CommandBuffer");

  const auto read = getQueryResults(device, *pool, {{0, 2}, false});
  if (!check(read && read->available(0) && !read->available(1) && read->valuesOf(0).size() == 2,
             "the dispatched query is available, the unused one is not_ready"))
    return EXIT_FAILURE;
  const auto statistics = toPipelineStatistics(read->pipeline_statistics, read->valuesOf(0));
  if (!check(statistics.has_value(), "the values map to named counters"))
    return EXIT_FAILURE;
  check(statistics->compute_shader_invocations ==
                std::optional<std::uint64_t>{dispatch_invocations} &&
            statistics->vertex_shader_invocations == std::optional<std::uint64_t>{0} &&
            !statistics->fragment_shader_invocations && !statistics->clipping_primitives,
        "128 compute shader invocations, 0 vertex shader invocations, other counters absent");
  return EXIT_SUCCESS;
}

bool sumsMatch(const MemoryStatistics &stats) {
  std::uint64_t heap_bytes = 0;
  std::uint64_t type_bytes = 0;
  std::uint32_t heap_count = 0;
  std::uint32_t type_count = 0;
  for (const auto &heap : stats.heaps) {
    heap_bytes += heap.detail.statistics.allocation_bytes;
    heap_count += heap.detail.statistics.allocation_count;
  }
  for (const auto &type : stats.types) {
    type_bytes += type.detail.statistics.allocation_bytes;
    type_count += type.detail.statistics.allocation_count;
  }
  const auto &total = stats.total.statistics;
  return heap_bytes == total.allocation_bytes && type_bytes == total.allocation_bytes &&
         heap_count == total.allocation_count && type_count == total.allocation_count;
}

int memoryTest(const Context &ctx) {
  const auto &allocator = ctx.allocator;
  const auto before = queryMemoryStatistics(allocator, {"memory", "before"});
  if (!check(before && before->heaps.size() == allocator.memoryHeaps().size() &&
                 before->types.size() == allocator.memoryTypes().size() &&
                 before->identity.caller_id == "before" && sumsMatch(*before),
             "statistics cover every heap and type, carry the identity and add up"))
    return EXIT_FAILURE;
  for (std::size_t index = 0; index < before->types.size(); ++index)
    check(before->types[index].heap_index == allocator.memoryTypes()[index].heapIndex &&
              before->types[index].property_flags == allocator.memoryTypes()[index].propertyFlags,
          "a type entry names its heap and property flags");

  {
    BufferDescription description;
    description.size = fill_bytes;
    description.usage = vk::BufferUsageFlagBits::eTransferDst;
    description.allocation = bufferAllocationFor(BufferMemoryIntent::device_local);
    auto buffer = createBuffer(allocator, description);
    if (!buffer)
      return blocked("a Buffer for the memory statistics");
    const auto during = queryMemoryStatistics(allocator);
    if (!check(during.has_value() && sumsMatch(*during), "statistics while the Buffer lives"))
      return EXIT_FAILURE;
    check(during->total.statistics.allocation_count ==
                  before->total.statistics.allocation_count + 1 &&
              during->total.statistics.allocation_bytes >=
                  before->total.statistics.allocation_bytes + fill_bytes &&
              during->total.statistics.block_bytes >= before->total.statistics.block_bytes &&
              during->total.allocation_size_max >= fill_bytes &&
              during->total.allocation_size_min <= during->total.allocation_size_max,
          "one more allocation of at least the Buffer size while it lives");

    const auto budgets = queryMemoryBudgets(allocator, {"memory", "budget"});
    if (!check(budgets && budgets->heaps.size() == allocator.memoryHeaps().size() &&
                   budgets->identity.caller_id == "budget",
               "one budget per heap"))
      return EXIT_FAILURE;
    check(budgets->source == MemoryBudgetSource::vma_estimate,
          "an Allocator without the budget flag reports VMA's estimate");
    std::uint32_t allocations = 0;
    for (std::size_t index = 0; index < budgets->heaps.size(); ++index) {
      const auto &heap = budgets->heaps[index];
      allocations += heap.statistics.allocation_count;
      check(heap.heap_index == index && heap.heap_size == allocator.memoryHeaps()[index].size &&
                heap.heap_size > 0 && heap.budget <= heap.heap_size && heap.budget > 0 &&
                heap.usage <= heap.budget && heap.usage == heap.statistics.block_bytes,
            "estimate: usage is the block bytes, budget is at most the heap size, usage <= budget");
    }
    check(allocations == during->total.statistics.allocation_count,
          "the budget statistics and the totals count the same allocations");
  }
  const auto after = queryMemoryStatistics(allocator);
  check(after &&
            after->total.statistics.allocation_count == before->total.statistics.allocation_count &&
            after->total.statistics.allocation_bytes == before->total.statistics.allocation_bytes &&
            sumsMatch(*after),
        "allocation count and bytes return to the starting values after the Buffer is destroyed");

  if (hasName(ctx.device.plan()->enabledExtensions(), "VK_EXT_memory_budget")) {
    AllocatorDescription description;
    description.flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    description.api_version = VK_API_VERSION_1_3;
    auto budgeted = createAllocator(ctx.instance, ctx.candidate, ctx.device, description);
    if (!budgeted)
      return blocked("an Allocator with VK_EXT_memory_budget");
    const auto budgets = queryMemoryBudgets(*budgeted);
    if (!check(budgets && budgets->source == MemoryBudgetSource::memory_budget_extension &&
                   budgets->heaps.size() == budgeted->memoryHeaps().size(),
               "with the extension enabled the source is the extension"))
      return EXIT_FAILURE;
    for (const auto &heap : budgets->heaps)
      check(heap.heap_size > 0 && heap.budget <= heap.heap_size &&
                (heap.budget == 0 || heap.usage <= heap.budget),
            "extension: the budget is at most the heap size and usage <= budget");
  } else {
    note("memory budget extension: VK_EXT_memory_budget is not available on this device");
  }

  auto spare = createAllocator(ctx.instance, ctx.candidate, ctx.device);
  if (!spare)
    return blocked("a spare Allocator");
  const Allocator taken = std::move(*spare);
  const auto stale_budgets = queryMemoryBudgets(*spare);
  const auto stale_statistics = queryMemoryStatistics(*spare);
  check(!stale_budgets && !stale_statistics &&
            stale_budgets.error().code() == make_error_code(AllocatorError::invalid_allocator) &&
            stale_statistics.error().code() == make_error_code(AllocatorError::invalid_allocator) &&
            taken.valid() && queryMemoryBudgets(taken).has_value(),
        "a moved-from Allocator is a named error and the target still answers");
  return EXIT_SUCCESS;
}

int exercise(const Instance &instance, const PhysicalDeviceCandidate &candidate,
             std::size_t family) {
  auto device = makeDevice(instance, candidate, family, true);
  auto plain = makeDevice(instance, candidate, family, false);
  if (!device || !plain)
    return blocked("a rich and a plain logical Device");
  auto allocator = createAllocator(instance, candidate, *device);
  if (!allocator)
    return blocked("VMA Allocator");
  const Context ctx{instance,  candidate, *device, *plain, family, device->queue("query-pool"),
                    *allocator};
  if (!ctx.queue.valid())
    return blocked("the planned queue");
  if (const auto status = timestampTest(ctx); status != EXIT_SUCCESS)
    return status;
  if (const auto status = statisticsTest(ctx); status != EXIT_SUCCESS)
    return status;
  if (const auto status = memoryTest(ctx); status != EXIT_SUCCESS)
    return status;

  // A family without timestamps: the pool is refused by name (only if the device has one).
  const auto &families = candidate.capabilities().queue_families;
  for (std::size_t index = 0; index < families.size(); ++index) {
    if (families[index].queueCount == 0 || families[index].timestampValidBits != 0)
      continue;
    auto no_timestamps = makeDevice(instance, candidate, index, false);
    if (!no_timestamps)
      continue;
    check(hasError(createQueryPool(*no_timestamps, {QueryType::timestamp, 1, {}, {}}),
                   Error::timestamp_not_supported),
          "a timestamp pool on a Device whose only queue family has no timestamps is refused");
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  note("timestamp_not_supported: this device has no queue family with timestampValidBits == 0");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int gpuTest() {
  const auto capabilities = queryInstanceCapabilities();
  if (!capabilities)
    return blocked("Vulkan loader capability query");
  if (!hasName(capabilities->available_layers, "VK_LAYER_KHRONOS_validation") ||
      !hasName(capabilities->available_extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
    return blocked("VK_LAYER_KHRONOS_validation and Debug Utils required");
  InstanceDescription description;
  description.api_version = VK_API_VERSION_1_3;
  description.application_name = "terreate-query-pool";
  description.required_layers = {"VK_LAYER_KHRONOS_validation"};
  description.debug_utils = DebugUtilsMode::required;
  const auto plan = resolveInstance(description, *capabilities);
  if (!plan || !plan->debugUtilsEnabled())
    return blocked("Vulkan 1.3 Instance with Debug Utils");
  ValidationRecorder recorder;
  auto instance = createInstance(*plan, terreate::DiagnosticSinkView::bind(recorder));
  if (!instance)
    return blocked("headless Vulkan Instance");

  // Prove that validation messages actually reach the recorder.
  const auto native_instance = static_cast<VkInstance>(instance->nativeHandle());
  const auto emit = reinterpret_cast<PFN_vkSubmitDebugUtilsMessageEXT>(
      vkGetInstanceProcAddr(native_instance, "vkSubmitDebugUtilsMessageEXT"));
  if (!emit)
    return blocked("Debug Utils callback cannot be probed");
  VkDebugUtilsMessengerCallbackDataEXT probe{
      VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT};
  probe.pMessageIdName = "terreate-query-pool-validation-probe";
  probe.pMessage = "test-only validation warning sent through Vulkan Debug Utils";
  emit(native_instance, VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT,
       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, &probe);
  if (!check(recorder.warnings_or_errors.load() == 1, "validation sink receives native probe"))
    return EXIT_FAILURE;
  recorder.warnings_or_errors.store(0);

  const auto candidates = queryPhysicalDevices(*instance);
  if (!candidates || candidates->empty())
    return blocked("headless PhysicalDevice inventory");
  std::size_t exercised = 0;
  for (const auto &candidate : *candidates) {
    const auto &properties = candidate.capabilities().properties;
    const auto &families = candidate.capabilities().queue_families;
    std::optional<std::size_t> chosen;
    for (std::size_t index = 0; index < families.size() && !chosen; ++index)
      if (families[index].queueCount != 0 &&
          (families[index].queueFlags & vk::QueueFlagBits::eCompute) &&
          families[index].timestampValidBits != 0)
        chosen = index;
    if (!chosen) {
      std::printf("graphics.query_pool: note=SKIP %s has no compute queue family with timestamps\n",
                  properties.deviceName.data());
      continue;
    }
    std::printf("graphics.query_pool: note=device %s, queue family %zu\n",
                properties.deviceName.data(), chosen.value_or(0));
    if (const auto status = exercise(*instance, candidate, chosen.value_or(0));
        status != EXIT_SUCCESS)
      return status;
    ++exercised;
  }
  if (exercised == 0)
    return blocked("no physical device with a compute queue family that supports timestamps");
  if (!check(recorder.warnings_or_errors.load() == 0,
             "no validation warnings/errors including teardown"))
    return EXIT_FAILURE;
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("graphics.query_pool: validation-layer=PASS");
  std::puts("graphics.query_pool: query-pool=PASS");
  return EXIT_SUCCESS;
}
} // namespace

int main(int argc, char **argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "gpu";
  if (mode == "cpu")
    return cpuTest();
  if (mode == "gpu") {
    test_name = "graphics.query_pool";
    return gpuTest();
  }
  std::fprintf(stderr, "usage: terreate_graphics_query_pool_tests [cpu|gpu]\n");
  return EXIT_FAILURE;
}
