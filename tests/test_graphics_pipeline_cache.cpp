// PipelineCache, header compatibility, export/import and merge (#330).
//
// `cpu` needs no device: the error category, the pure description validation, and the header
// parser/compatibility check over hand-built blobs (every mismatch kind, truncations, the header
// version, the size limit, lengths near the 32-bit and size_t extremes, the metadata copy).
//
// `gpu` runs on headless Instances, requires the validation layer (without it the test fails, it
// never passes) and, per physical device with a compute queue family: creates an empty cache,
// creates a compute pipeline through the explicit cache hook, exports the data, checks it against
// the same device, creates a second cache from it and a pipeline through that, refuses tampered
// headers by name (and recovers with an empty cache), merges two caches with the parent/self
// validation, rejects the externally-synchronized flag on a Device that did not enable
// pipelineCreationCacheControl and exercises it on one that did. A capability the device lacks
// is a printed `note=SKIP` line with its reason, never a silent pass.
#include <terreate/graphics/pipeline_cache.hpp>

#include <terreate/graphics/compute_pipeline.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>

#include <algorithm>
#include <array>
#include <atomic>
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
using Error = PipelineCacheError;
using Kind = PipelineCacheCompatibilityKind;

// Offline-compiled and validated (spirv-val --target-env vulkan1.3) fixture; no compiler at run
// time. 63 words, the same empty compute shader as the query pool test:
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

const char *test_name = "graphics.pipeline_cache.cpu";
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

void note(const char *message) { std::printf("graphics.pipeline_cache: note=SKIP %s\n", message); }

template <typename T> bool hasError(const terreate::Result<T> &result, Error error) {
  return !result && result.error().code() == make_error_code(error);
}

static_assert(std::is_error_code_enum_v<PipelineCacheError>);
static_assert(!std::is_default_constructible_v<PipelineCache>);
static_assert(!std::is_copy_constructible_v<PipelineCache>);
static_assert(!std::is_copy_assignable_v<PipelineCache>);
static_assert(std::is_nothrow_move_constructible_v<PipelineCache>);
static_assert(std::is_nothrow_move_assignable_v<PipelineCache>);
static_assert(pipeline_cache_header_size == 32);

constexpr PipelineCacheIdentity expected_identity{
    0x10DE, 0x2704, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}};

void putWord(std::vector<std::byte> &bytes, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8)
    bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}

// A version-one header as the Vulkan specification lays it out (little-endian), plus a payload.
std::vector<std::byte> makeBlob(std::uint32_t header_size, std::uint32_t version,
                                const PipelineCacheIdentity &identity, std::size_t payload) {
  std::vector<std::byte> bytes;
  putWord(bytes, header_size);
  putWord(bytes, version);
  putWord(bytes, identity.vendor_id);
  putWord(bytes, identity.device_id);
  for (const auto byte : identity.uuid)
    bytes.push_back(static_cast<std::byte>(byte));
  bytes.insert(bytes.end(), payload, std::byte{0x5A});
  return bytes;
}

std::vector<std::byte> goodBlob(std::size_t payload = 8) {
  return makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, payload);
}

Kind kindOf(std::span<const std::byte> data) {
  return checkPipelineCacheData(data, expected_identity).kind;
}

int cpuTest() {
  // Error enum and category.
  const std::error_code first = Error::invalid_device;
  const std::error_code last = Error::native_null_handle;
  check(first.category() == pipeline_cache_error_category() && first != last &&
            std::string_view{pipeline_cache_error_category().name()} ==
                "terreate.graphics.pipeline_cache" &&
            first.message() == "invalid pipeline cache device" &&
            std::error_code{static_cast<int>(Error::uuid_mismatch),
                            pipeline_cache_error_category()} ==
                make_error_code(Error::uuid_mismatch),
        "named category and messages");
  check(std::error_code{99, pipeline_cache_error_category()}.message() ==
            "unknown pipeline cache error",
        "an unknown value has a fallback message");

  // Compatible data.
  const auto good = goodBlob();
  const auto matched = checkPipelineCacheData(good, expected_identity);
  check(matched.compatible() && matched.kind == Kind::matches && matched.data_size == good.size() &&
            matched.observed.header_size == 32 &&
            matched.observed.header_version == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
            matched.observed.vendor_id == 0x10DE && matched.observed.device_id == 0x2704 &&
            matched.observed.uuid == expected_identity.uuid &&
            matched.expected == expected_identity,
        "a matching header is decoded little-endian with observed and expected values");
  check(kindOf(goodBlob(0)) == Kind::matches, "a header-only blob matches");
  // A header larger than 32 bytes (size field 40, 40 bytes present) is tolerated.
  check(kindOf(makeBlob(40, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 8)) ==
            Kind::matches,
        "a larger header size within the data is tolerated");

  // Mismatch kinds with observed and expected values.
  auto other = expected_identity;
  other.vendor_id = 0x1002;
  auto result = checkPipelineCacheData(makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, other, 4),
                                       expected_identity);
  check(result.kind == Kind::vendor_mismatch && !result.compatible() &&
            result.observed.vendor_id == 0x1002 && result.expected.vendor_id == 0x10DE,
        "vendor mismatch reports both values");
  other = expected_identity;
  other.device_id = 0x2705;
  result = checkPipelineCacheData(makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, other, 4),
                                  expected_identity);
  check(result.kind == Kind::device_mismatch && result.observed.device_id == 0x2705 &&
            result.expected.device_id == 0x2704,
        "device mismatch reports both values");
  other = expected_identity;
  other.uuid[15] ^= 0x01U;
  result = checkPipelineCacheData(makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, other, 4),
                                  expected_identity);
  check(result.kind == Kind::uuid_mismatch && result.observed.uuid == other.uuid &&
            result.expected.uuid == expected_identity.uuid,
        "a one-bit uuid difference in the last byte is a uuid mismatch");
  other = expected_identity;
  other.uuid[0] ^= 0x80U;
  check(kindOf(makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, other, 4)) == Kind::uuid_mismatch,
        "a one-bit uuid difference in the first byte is a uuid mismatch");
  // Check order: vendor, then device, then uuid.
  other = {0x1002, 0x9999, {}};
  check(kindOf(makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, other, 0)) ==
            Kind::vendor_mismatch,
        "vendor is checked before device and uuid");
  other = {expected_identity.vendor_id, 0x9999, {}};
  check(kindOf(makeBlob(32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, other, 0)) ==
            Kind::device_mismatch,
        "device is checked before uuid");

  // Header version: any value other than version one, even with a matching identity.
  for (const std::uint32_t version : {0U, 2U, 0xFFFFFFFFU}) {
    result = checkPipelineCacheData(makeBlob(32, version, expected_identity, 4), expected_identity);
    check(result.kind == Kind::unsupported_header_version &&
              result.observed.header_version == version,
          "an unsupported header version is named and observed");
  }
  // The version is judged before the identity.
  other = {0x1002, 0, {}};
  check(kindOf(makeBlob(32, 7, other, 0)) == Kind::unsupported_header_version,
        "version is checked before vendor");

  // Truncation: every prefix of a good blob shorter than the header.
  for (std::size_t length = 0; length < pipeline_cache_header_size; ++length) {
    const std::span<const std::byte> prefix{good.data(), length};
    const auto truncated = checkPipelineCacheData(prefix, expected_identity);
    check(truncated.kind == Kind::header_truncated && truncated.data_size == length,
          "every prefix shorter than the header is header_truncated");
  }
  // Fewer than 8 bytes: nothing is decoded.
  result = checkPipelineCacheData(std::span<const std::byte>{good.data(), 7}, expected_identity);
  check(result.observed == PipelineCacheHeader{}, "fewer than 8 bytes decode nothing");
  // Empty data and a null span.
  check(kindOf({}) == Kind::header_truncated, "empty data is header_truncated");
  // Header size field smaller than version one, and larger than the data.
  check(kindOf(makeBlob(31, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 8)) ==
            Kind::header_truncated,
        "a header size field below 32 is header_truncated");
  check(kindOf(makeBlob(0, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 8)) ==
            Kind::header_truncated,
        "a zero header size field is header_truncated");
  check(kindOf(makeBlob(41, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 8)) ==
            Kind::header_truncated,
        "a header size field beyond the data is header_truncated (32 + 8 = 40 bytes present)");
  // Overflow-safe: the largest 32-bit sizes never wrap or read beyond the data.
  check(kindOf(makeBlob(0xFFFFFFFFU, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 8)) ==
            Kind::header_truncated,
        "a header size of 0xFFFFFFFF is header_truncated without overflow");
  check(kindOf(makeBlob(0xFFFFFFE0U, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 0)) ==
            Kind::header_truncated,
        "a header size near the 32-bit limit is header_truncated");
  // A truncated header still decodes the words that are present.
  result = checkPipelineCacheData(std::span<const std::byte>{good.data(), 14}, expected_identity);
  check(result.kind == Kind::header_truncated && result.observed.vendor_id == 0x10DE &&
            result.observed.device_id == 0,
        "words present in a truncated header are decoded, the rest is zero");
  // A short blob with a bad version is judged by the version; a 40-byte blob with a bad size field
  // still decodes the uuid.
  check(
      kindOf(std::span<const std::byte>{makeBlob(32, 9, expected_identity, 0).data(), 12}) ==
          Kind::unsupported_header_version,
      "a 12-byte blob with a bad version is unsupported_header_version (version is judged first)");
  result = checkPipelineCacheData(
      makeBlob(41, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, expected_identity, 8), expected_identity);
  check(result.kind == Kind::header_truncated && result.observed.uuid == expected_identity.uuid,
        "a bad size field still decodes the uuid that is present");

  // Physical device properties overload and identity extraction.
  vk::PhysicalDeviceProperties properties{};
  properties.vendorID = 0x10DE;
  properties.deviceID = 0x2704;
  for (std::size_t index = 0; index < VK_UUID_SIZE; ++index)
    properties.pipelineCacheUUID[index] = static_cast<std::uint8_t>(index + 1);
  check(pipelineCacheIdentity(properties) == expected_identity &&
            checkPipelineCacheData(good, properties).compatible(),
        "the properties overload uses vendorID, deviceID and pipelineCacheUUID");
  properties.pipelineCacheUUID[3] = 0;
  check(checkPipelineCacheData(good, properties).kind == Kind::uuid_mismatch,
        "changed properties change the verdict");

  // Metadata copy from capabilities.
  PhysicalDeviceCapabilities capabilities;
  capabilities.properties = properties;
  capabilities.properties.apiVersion = VK_API_VERSION_1_3;
  capabilities.properties.driverVersion = 0x1234;
  capabilities.driver_id = 4;
  capabilities.driver_name = "name";
  capabilities.driver_info = "info";
  auto metadata = pipelineCacheMetadata(capabilities);
  check(!metadata.driver_properties_available && metadata.driver_id == 0 &&
            metadata.driver_name.empty() && metadata.api_version == VK_API_VERSION_1_3 &&
            metadata.driver_version == 0x1234 && metadata.identity.vendor_id == 0x10DE,
        "driver fields are empty when driver properties were not available");
  capabilities.driver_properties_available = true;
  metadata = pipelineCacheMetadata(capabilities);
  check(metadata.driver_properties_available && metadata.driver_id == 4 &&
            metadata.driver_name == "name" && metadata.driver_info == "info",
        "driver fields are copied when available");

  // Description validation and the size limit.
  PipelineCacheDescription description;
  check(validatePipelineCacheDescription(description).has_value(),
        "a default description is valid");
  description.initial_data = good;
  description.max_initial_data_bytes = good.size();
  check(validatePipelineCacheDescription(description).has_value(),
        "data exactly at the limit is valid");
  description.max_initial_data_bytes = good.size() - 1;
  check(hasError(validatePipelineCacheDescription(description), Error::initial_data_too_large),
        "one byte above the limit is initial_data_too_large");
  description.max_initial_data_bytes = 0;
  check(hasError(validatePipelineCacheDescription(description), Error::initial_data_too_large),
        "a zero limit refuses any data");
  description.initial_data = {};
  check(validatePipelineCacheDescription(description).has_value(),
        "no data is valid even with a zero limit");
  static_assert(default_max_pipeline_cache_data_bytes == (std::size_t{256} << 20));

  if (failures == 0)
    std::puts("graphics.pipeline_cache.cpu: cpu=PASS");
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
        std::fprintf(stderr, "graphics.pipeline_cache: validation message: %s\n",
                     event.message.c_str());
        warnings_or_errors.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

// `rich` optionally asks for pipelineCreationCacheControl; the other Device asks for nothing.
std::optional<Device> makeDevice(const Instance &instance, const PhysicalDeviceCandidate &candidate,
                                 std::size_t family, bool rich) {
  DeviceDescription description;
  if (rich)
    description.optional_features_13.pipelineCreationCacheControl = VK_TRUE;
  DeviceQueueRequest request;
  request.caller_id = "pipeline-cache";
  request.required_flags = vk::QueueFlagBits::eCompute;
  request.allowed_family_indices = {family};
  description.queue_requests.push_back(request);
  const auto plan = resolveDevice(candidate, description);
  if (!plan) {
    std::fprintf(stderr, "graphics.pipeline_cache: resolveDevice: %s\n",
                 plan.error().code().message().c_str());
    return std::nullopt;
  }
  auto device = createDevice(instance, *plan);
  if (!device)
    return std::nullopt;
  return std::move(*device);
}

// The shader and layout of one Device, and a compute pipeline created through a cache.
struct Fixture {
  PipelineLayout layout;
  ShaderModule shader;
};
std::optional<Fixture> makeFixture(const Device &device) {
  auto layout = createPipelineLayout(device, PipelineLayoutDescription{});
  const auto binary = SpirvBinary::fromWords(empty_words);
  if (!layout || !binary)
    return std::nullopt;
  auto shader = createShaderModule(device, *binary);
  if (!shader)
    return std::nullopt;
  return Fixture{std::move(*layout), std::move(*shader)};
}

std::vector<std::byte> tamperedCopy(const std::vector<std::byte> &data, std::size_t offset,
                                    std::uint8_t xor_mask) {
  auto copy = data;
  copy[offset] ^= static_cast<std::byte>(xor_mask);
  return copy;
}

int exercise(const Instance &instance, const PhysicalDeviceCandidate &candidate,
             std::size_t family) {
  auto device_value = makeDevice(instance, candidate, family, true);
  auto plain_value = makeDevice(instance, candidate, family, false);
  if (!device_value || !plain_value)
    return blocked("a rich and a plain logical Device");
  const Device &device = *device_value;
  const Device &plain = *plain_value;
  auto fixture = makeFixture(device);
  if (!fixture)
    return blocked("PipelineLayout and the empty compute shader");
  const ComputePipelineDescription compute{"main"};
  const auto &properties = candidate.capabilities().properties;

  // Empty cache and the hook.
  auto cache = createPipelineCache(device);
  if (!check(cache.has_value(), "an empty pipeline cache is created"))
    return blocked("an empty PipelineCache");
  check(cache->valid() && cache->correlatedWith(device) && !cache->correlatedWith(plain) &&
            cache->nativeHandle() != vk::PipelineCache{} && cache->configuration() != nullptr &&
            cache->configuration()->initial_data_size == 0 &&
            !cache->configuration()->externally_synchronized &&
            cache->configuration()->identity == pipelineCacheIdentity(properties),
        "cache state, parent correlation and configuration");
  auto without_cache = createComputePipeline(device, fixture->shader, fixture->layout, compute);
  check(without_cache.has_value(), "a pipeline is created without any cache");
  auto pipeline = createComputePipeline(device, fixture->shader, fixture->layout, compute,
                                        cache->nativeHandle());
  if (!check(pipeline.has_value() && pipeline->configuration() != nullptr &&
                 pipeline->configuration()->pipeline_cache == cache->nativePipelineCache(),
             "a pipeline is created through the explicit cache hook with the wrapper's handle"))
    return blocked("a ComputePipeline through the cache");

  // Moved-from behavior.
  auto source = createPipelineCache(device);
  if (!source)
    return blocked("a PipelineCache to move");
  const PipelineCache target = std::move(*source);
  check(!source->valid() && source->configuration() == nullptr && !source->correlatedWith(device) &&
            source->nativeHandle() == vk::PipelineCache{} && target.valid() &&
            target.correlatedWith(device) && hasError(source->getData(), Error::invalid_cache) &&
            hasError(source->info(), Error::invalid_cache),
        "a moved-from PipelineCache is empty, named on use, and the target is intact");

  // Export.
  const auto exported = cache->getData();
  if (!check(exported.has_value() && exported->size() >= pipeline_cache_header_size,
             "the cache exports at least a header after one pipeline was created"))
    return EXIT_FAILURE;
  const auto &data = *exported;
  const auto compatibility = checkPipelineCacheData(data, properties);
  check(compatibility.compatible() && compatibility.data_size == data.size() &&
            compatibility.observed.vendor_id == properties.vendorID &&
            compatibility.observed.device_id == properties.deviceID &&
            compatibility.observed.header_version == VK_PIPELINE_CACHE_HEADER_VERSION_ONE,
        "the exported data matches the same device");
  const auto info = cache->info();
  check(info && info->compatibility.compatible() && info->data_size >= pipeline_cache_header_size,
        "info() reports the header observation against the device");
  check(hasError(cache->getData(data.size() - 1), Error::data_too_large),
        "an export above max_bytes is data_too_large");
  check(cache->getData(data.size()).has_value(), "an export exactly at max_bytes succeeds");
  const auto metadata = pipelineCacheMetadata(candidate.capabilities());
  check(metadata.identity == pipelineCacheIdentity(properties) &&
            metadata.driver_version == properties.driverVersion,
        "metadata carries the identity and driver version");
  std::printf("graphics.pipeline_cache: note=exported %zu bytes (driver %s)\n", data.size(),
              metadata.driver_name.c_str());

  // Import into a second cache and use it.
  PipelineCacheDescription import;
  import.initial_data = data;
  auto second = createPipelineCache(device, import);
  if (!check(second.has_value() && second->configuration() &&
                 second->configuration()->initial_data_size == data.size(),
             "a cache is created from the exported data"))
    return blocked("a PipelineCache from exported data");
  auto reused = createComputePipeline(device, fixture->shader, fixture->layout, compute,
                                      second->nativeHandle());
  check(reused.has_value(), "the pipeline is created again through the imported cache");
  // Data of one Device is valid on another Device of the same physical device.
  check(createPipelineCache(plain, import).has_value(),
        "the data is accepted by a second Device of the same physical device");

  // Size limit before the native call.
  PipelineCacheDescription limited = import;
  limited.max_initial_data_bytes = data.size() - 1;
  check(hasError(createPipelineCache(device, limited), Error::initial_data_too_large),
        "data above max_initial_data_bytes is refused");

  // Tampered and malformed data: a named error, never success.
  const auto refused = [&](const std::vector<std::byte> &bytes, Error expected, const char *what) {
    PipelineCacheDescription tampered;
    tampered.initial_data = bytes;
    check(hasError(createPipelineCache(device, tampered), expected), what);
  };
  refused(tamperedCopy(data, 16, 0x01), Error::uuid_mismatch, "a flipped first uuid byte");
  refused(tamperedCopy(data, 31, 0x80), Error::uuid_mismatch, "a flipped last uuid byte");
  refused(tamperedCopy(data, 8, 0x01), Error::vendor_mismatch, "a flipped vendor id");
  refused(tamperedCopy(data, 12, 0x01), Error::device_mismatch, "a flipped device id");
  refused(tamperedCopy(data, 4, 0x04), Error::unsupported_header_version,
          "a changed header version");
  refused(std::vector<std::byte>(data.begin(), data.begin() + 31), Error::header_truncated,
          "a header truncated by one byte");
  refused(tamperedCopy(data, 3, 0xFF), Error::header_truncated,
          "a header size field far above the data");
  {
    const auto observed = checkPipelineCacheData(tamperedCopy(data, 16, 0x01), properties);
    check(observed.kind == Kind::uuid_mismatch &&
              observed.observed.uuid != observed.expected.uuid &&
              observed.expected == pipelineCacheIdentity(properties),
          "the application can read the structured observation of the refused data");
    // The application decides to start empty, explicitly.
    check(createPipelineCache(device).has_value(), "an empty cache is created after the refusal");
  }

  // Merge.
  auto destination = createPipelineCache(device);
  auto other = createPipelineCache(device);
  if (!destination || !other)
    return blocked("merge PipelineCaches");
  auto other_pipeline = createComputePipeline(device, fixture->shader, fixture->layout, compute,
                                              other->nativeHandle());
  check(other_pipeline.has_value(), "a pipeline fills the merge source");
  const std::array<const PipelineCache *, 2> both{&*other, &*cache};
  check(mergePipelineCaches(device, *destination, both).has_value(), "two caches are merged");
  const std::array<const PipelineCache *, 2> duplicated{&*other, &*other};
  check(mergePipelineCaches(device, *destination, duplicated).has_value(),
        "duplicate sources are accepted");
  const std::vector<const PipelineCache *> many(max_pipeline_cache_merge_sources + 1, &*other);
  check(hasError(mergePipelineCaches(device, *destination, many), Error::invalid_merge),
        "more than max_pipeline_cache_merge_sources sources are refused");
  const std::vector<const PipelineCache *> at_cap(max_pipeline_cache_merge_sources, &*other);
  check(mergePipelineCaches(device, *destination, at_cap).has_value(),
        "exactly max_pipeline_cache_merge_sources sources are accepted");
  const auto merged = destination->getData();
  check(merged && merged->size() >= pipeline_cache_header_size &&
            checkPipelineCacheData(*merged, properties).compatible(),
        "the merged cache exports compatible data");
  const std::array<const PipelineCache *, 1> self{&*destination};
  const std::array<const PipelineCache *, 2> contains_self{&*other, &*destination};
  const std::array<const PipelineCache *, 1> with_null{nullptr};
  const std::array<const PipelineCache *, 1> moved_from{&*source};
  const auto foreign = createPipelineCache(plain);
  if (!foreign)
    return blocked("a PipelineCache of the plain Device");
  const std::array<const PipelineCache *, 1> foreign_source{&*foreign};
  check(
      hasError(mergePipelineCaches(device, *destination, self), Error::invalid_merge) &&
          hasError(mergePipelineCaches(device, *destination, contains_self),
                   Error::invalid_merge) &&
          hasError(mergePipelineCaches(device, *destination, {}), Error::invalid_merge) &&
          hasError(mergePipelineCaches(device, *destination, with_null), Error::invalid_cache) &&
          hasError(mergePipelineCaches(device, *destination, moved_from), Error::invalid_cache) &&
          hasError(mergePipelineCaches(device, *destination, foreign_source),
                   Error::parent_mismatch) &&
          hasError(mergePipelineCaches(plain, *destination, both), Error::parent_mismatch) &&
          hasError(mergePipelineCaches(device, *source, both), Error::invalid_cache),
      "self merge, empty, null, moved-from, foreign sources and a foreign destination are refused");

  // The externally synchronized flag.
  PipelineCacheDescription synchronized;
  synchronized.externally_synchronized = true;
  check(hasError(createPipelineCache(plain, synchronized),
                 Error::externally_synchronized_not_enabled),
        "the flag on a Device without pipelineCreationCacheControl is a named error");
  if (device.plan()->enabledFeatures13().pipelineCreationCacheControl) {
    auto unsynchronized = createPipelineCache(device, synchronized);
    if (!check(unsynchronized.has_value() && unsynchronized->configuration() &&
                   unsynchronized->configuration()->externally_synchronized,
               "the flag is accepted when pipelineCreationCacheControl is enabled"))
      return EXIT_FAILURE;
    // Single-threaded use is the synchronization.
    check(createComputePipeline(device, fixture->shader, fixture->layout, compute,
                                unsynchronized->nativeHandle())
                  .has_value() &&
              unsynchronized->getData().has_value(),
          "an externally synchronized cache works when the application synchronizes it");
  } else {
    note("externally synchronized creation: pipelineCreationCacheControl is not supported by this "
         "device");
  }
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
  description.application_name = "terreate-pipeline-cache";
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
  probe.pMessageIdName = "terreate-pipeline-cache-validation-probe";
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
          (families[index].queueFlags & vk::QueueFlagBits::eCompute))
        chosen = index;
    if (!chosen) {
      std::printf("graphics.pipeline_cache: note=SKIP %s has no compute queue family\n",
                  properties.deviceName.data());
      continue;
    }
    std::printf("graphics.pipeline_cache: note=device %s, queue family %zu\n",
                properties.deviceName.data(), chosen.value_or(0));
    if (const auto status = exercise(*instance, candidate, chosen.value_or(0));
        status != EXIT_SUCCESS)
      return status;
    ++exercised;
  }
  if (exercised == 0)
    return blocked("no physical device with a compute queue family");
  if (!check(recorder.warnings_or_errors.load() == 0,
             "no validation warnings/errors including teardown"))
    return EXIT_FAILURE;
  if (failures != 0)
    return EXIT_FAILURE;
  std::puts("graphics.pipeline_cache: validation-layer=PASS");
  std::puts("graphics.pipeline_cache: pipeline-cache=PASS");
  return EXIT_SUCCESS;
}
} // namespace

int main(int argc, char **argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "gpu";
  if (mode == "cpu")
    return cpuTest();
  if (mode == "gpu") {
    test_name = "graphics.pipeline_cache";
    return gpuTest();
  }
  std::fprintf(stderr, "usage: terreate_graphics_pipeline_cache_tests [cpu|gpu]\n");
  return EXIT_FAILURE;
}
