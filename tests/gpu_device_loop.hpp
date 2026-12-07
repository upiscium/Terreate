// A loop over every usable Vulkan device for the GPU tests of the compressed texture path
// (#325): the Instance (Vulkan 1.3, validation layer required) is made once, and the test body
// runs on EVERY device that has a graphics queue and synchronization2, not only on the first one.
// A format one device cannot use is then exercised on another that can. The result is PASS when
// every device that was used passed and at least one exercised something, FAIL when any failed
// (or the validation layer said anything), and SKIP only when no device could exercise anything.
//
// Which device a run uses can be chosen from outside, for experiments, with the Vulkan loader's
// `VK_LOADER_DRIVERS_SELECT` (for example `VK_LOADER_DRIVERS_SELECT='lvp*'` for llvmpipe).
#ifndef TERREATE_TESTS_GPU_DEVICE_LOOP_HPP
#define TERREATE_TESTS_GPU_DEVICE_LOOP_HPP

#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace gpu_loop {
namespace graphics = terreate::graphics;

enum class DeviceOutcome : std::uint8_t { passed, skipped, failed };

/// Counts the warnings and errors of the validation layer (and prints them).
struct ValidationRecorder {
  const char *test_name = "";
  std::atomic<std::size_t> warnings_or_errors{0};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    if (event.severity != terreate::DiagnosticSeverity::warning &&
        event.severity != terreate::DiagnosticSeverity::error)
      return;
    for (const auto &category : event.categories) {
      if (category == "VALIDATION") {
        std::fprintf(stderr, "%s: validation message: %s\n", test_name, event.message.c_str());
        warnings_or_errors.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

inline int blockedBy(const char *test_name, const char *message) {
  std::fprintf(stderr, "%s: validation=BLOCKED: %s\n", test_name, message);
  std::fflush(stderr);
  return EXIT_FAILURE;
}

inline bool hasName(const std::vector<std::string> &names, const char *wanted) {
  return std::ranges::any_of(names, [&](const auto &name) { return name == wanted; });
}

/// What the body of a test receives for one device.
struct DeviceRun {
  graphics::Instance &instance;
  const graphics::PhysicalDeviceCandidate &candidate;
  graphics::Device &device;
  graphics::Allocator &allocator;
  graphics::Queue queue;
  std::string device_name;
};

/// Runs `exercise(DeviceRun &) -> DeviceOutcome` on every usable device. `key` names the summary
/// (`<test>: <key>=PASS validation-layer=PASS` or `<test>: <key>=SKIP reason=...`). The validation
/// layer must be available (without it the test is BLOCKED, which fails) and must stay silent.
struct LoopNames {
  const char *test_name;
  const char *key;
  const char *application_name;
};

template <class Exercise> int runOnEveryDevice(const LoopNames &names, Exercise &&exercise) {
  const char *test_name = names.test_name;
  const char *key = names.key;
  const char *application_name = names.application_name;
  const auto capabilities = graphics::queryInstanceCapabilities();
  if (!capabilities)
    return blockedBy(test_name, "Vulkan loader capability query");
  if (!hasName(capabilities->available_layers, "VK_LAYER_KHRONOS_validation") ||
      !hasName(capabilities->available_extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
    return blockedBy(test_name, "the validation layer and VK_EXT_debug_utils are required");
  graphics::InstanceDescription description;
  description.api_version = VK_API_VERSION_1_3;
  description.application_name = application_name;
  description.required_layers = {"VK_LAYER_KHRONOS_validation"};
  description.debug_utils = graphics::DebugUtilsMode::required;
  const auto plan = graphics::resolveInstance(description, *capabilities);
  if (!plan)
    return blockedBy(test_name, "Vulkan 1.3 Instance");
  ValidationRecorder recorder;
  recorder.test_name = test_name;
  auto instance = graphics::createInstance(*plan, terreate::DiagnosticSinkView::bind(recorder));
  if (!instance)
    return blockedBy(test_name, "Vulkan Instance");
  auto inventory = graphics::queryPhysicalDevices(*instance);
  if (!inventory)
    return blockedBy(test_name, "physical device enumeration");

  int passed = 0;
  int skipped = 0;
  int failed = 0;
  std::size_t used = 0;
  for (const auto &candidate : *inventory) {
    graphics::DeviceDescription request;
    graphics::DeviceQueueRequest queue_request;
    queue_request.caller_id = "main";
    queue_request.strength = graphics::RequirementStrength::required;
    queue_request.required_flags = vk::QueueFlagBits::eGraphics;
    request.queue_requests = {queue_request};
    request.required_features_13.synchronization2 = VK_TRUE;
    request.optional_features_13.dynamicRendering =
        VK_TRUE; // the glyph render tests (#344) SKIP without
    request.optional_features.imageCubeArray = VK_TRUE; // for the eCubeArray view, when present
    const auto &capabilities_of = candidate.capabilities();
    std::string name(capabilities_of.properties.deviceName.data());
    name.append(" [").append(capabilities_of.driver_name).append("]");
    const auto device_plan = graphics::resolveDevice(candidate, request);
    if (!device_plan) {
      std::printf("%s: device=%s SKIP reason=no graphics queue with synchronization2\n", test_name,
                  name.c_str());
      continue;
    }
    ++used;
    DeviceOutcome outcome = DeviceOutcome::failed;
    const std::size_t messages_before = recorder.warnings_or_errors.load();
    {
      // A device that resolves but cannot be set up is a FAIL of that device (named), and the
      // other devices still run.
      auto device = graphics::createDevice(*instance, *device_plan);
      const graphics::Queue queue = device ? device->queue("main") : graphics::Queue{};
      bool ready = device && queue.valid();
      if (ready) {
        auto allocator = graphics::createAllocator(*instance, candidate, *device);
        if (allocator) {
          DeviceRun run{*instance, candidate, *device, *allocator, queue, name};
          std::printf("%s: device=%s begin\n", test_name, name.c_str());
          outcome = exercise(run);
        } else {
          ready = false;
        }
      }
      if (!ready) {
        std::fprintf(stderr,
                     "%s: assertion=FAIL: device=%s: Device, graphics Queue or Allocator could not "
                     "be created\n",
                     test_name, name.c_str());
      }
    }
    const bool silent = recorder.warnings_or_errors.load() == messages_before;
    if (!silent) {
      std::fprintf(stderr,
                   "%s: assertion=FAIL: device=%s: the validation layer reported messages\n",
                   test_name, name.c_str());
      outcome = DeviceOutcome::failed;
    }
    const char *word = outcome == DeviceOutcome::passed    ? "PASS"
                       : outcome == DeviceOutcome::skipped ? "SKIP"
                                                           : "FAIL";
    std::printf("%s: device=%s result=%s\n", test_name, name.c_str(), word);
    (outcome == DeviceOutcome::passed    ? passed
     : outcome == DeviceOutcome::skipped ? skipped
                                         : failed) += 1;
  }
  std::printf("%s: devices-used=%zu passed=%d skipped=%d failed=%d\n", test_name, used, passed,
              skipped, failed);
  if (failed != 0)
    return EXIT_FAILURE;
  if (used == 0) {
    std::printf("%s: %s=SKIP reason=no device with a graphics queue and synchronization2\n",
                test_name, key);
    return EXIT_SUCCESS;
  }
  if (passed == 0) {
    std::printf("%s: %s=SKIP reason=no device could exercise anything\n", test_name, key);
    return EXIT_SUCCESS;
  }
  std::printf("%s: %s=PASS validation-layer=PASS\n", test_name, key);
  return EXIT_SUCCESS;
}

} // namespace gpu_loop

#endif // TERREATE_TESTS_GPU_DEVICE_LOOP_HPP
