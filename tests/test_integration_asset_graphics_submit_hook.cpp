// #520: the optional submit hook of the blocking upload helpers (uploadMeshBlocking,
// uploadImageBlocking, uploadCompressedImageBlocking), on a real device.
//
// For each helper:
//  (a) with a hook, the hook is called exactly once with the submit the helper would have made
//      (the Device and Queue of the call, one command buffer, an unsignaled fence, a valid
//      identity), the application's mutex is HELD by the hook while it submits (another thread
//      cannot take it) and is free again when the helper returns, and the upload is complete;
//  (b) a hook that returns an error: the error comes back unchanged, the hook was called once,
//      nothing leaks (the validation layer stays silent) and the same helper without a hook
//      succeeds afterwards on the same queue;
//  (c) a hook that throws: UploadSubmitHookError::hook_threw, the same afterwards;
//  (d) an unbound hook is the old behavior (the existing convenience tests cover its bytes).
// The test cannot observe the helper's own fence wait, so it shows "not held during the wait"
// only as far as the helper never takes a lock and calls the hook once, before the wait.
//
// GPU test; SKIP (never PASS) when no device qualifies. The validation layer must be available
// and silent.
#include <terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/upload_submit_hook.hpp>

#include <terreate/asset/primitives.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/synchronization.hpp>

#include "gpu_device_loop.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>

namespace {
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

const char *test_name = "integration.asset_graphics.submit_hook";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

constexpr std::uint64_t wait_ns = 10'000'000'000;

static_assert(std::is_trivially_copyable_v<ag::UploadSubmitHookView>);
static_assert(!static_cast<bool>(ag::UploadSubmitHookView{}));

enum class Mode : std::uint8_t { submit, fail, throw_exception };

// The application's side: a queue lock and a callable that submits under it.
struct Probe {
  Mode mode = Mode::submit;
  std::mutex queue_lock;
  const graphics::Device *expected_device = nullptr;
  std::size_t expected_family = 0;

  int calls = 0;
  bool request_ok = false;
  bool fence_unsignaled = false;
  bool lock_unavailable_to_other_thread = false;

  auto operator()(const ag::UploadSubmitRequest &request)
      -> terreate::Result<graphics::SubmissionReceipt> {
    const std::lock_guard lock(queue_lock);
    ++calls;
    request_ok =
        &request.device == expected_device && request.queue.familyIndex() == expected_family &&
        request.command_buffers.size() == 1 && request.command_buffers.front() != nullptr &&
        request.fence.valid() && request.identity.valid();
    const auto status = request.fence.wait(0);
    fence_unsignaled = status && *status == graphics::WaitStatus::timeout;
    // Another thread cannot take the lock while the hook submits.
    bool acquired = true;
    std::thread other([&] {
      acquired = queue_lock.try_lock();
      if (acquired)
        queue_lock.unlock();
    });
    other.join();
    lock_unavailable_to_other_thread = !acquired;
    if (mode == Mode::fail)
      return std::unexpected(terreate::Error{std::make_error_code(std::errc::operation_canceled),
                                             "test hook", "refused by the application"});
    if (mode == Mode::throw_exception)
      throw std::runtime_error("hook exploded");
    return ag::submitUploadRequest(request);
  }

  [[nodiscard]] bool lockFree() {
    if (!queue_lock.try_lock())
      return false;
    queue_lock.unlock();
    return true;
  }
};

// One helper, driven three ways. `call(hook)` runs the blocking helper and returns whether it
// succeeded together with its error code (when it failed).
template <class Call>
void exercise(gpu_loop::DeviceRun &run, const std::string &name, Call &&call) {
  // (a) the hook performs the submit under the application's lock.
  {
    Probe probe;
    probe.expected_device = &run.device;
    probe.expected_family = run.queue.familyIndex();
    auto hook = ag::UploadSubmitHookView::bind(probe);
    const auto result = call(hook);
    check(result.ok, name + ": the upload with a hook succeeds");
    check(probe.calls == 1, name + ": the hook is called exactly once");
    check(probe.request_ok, name + ": the request names the Device, the Queue, one command buffer, "
                                   "a fence and a valid identity");
    check(probe.fence_unsignaled, name + ": the fence is unsignaled when the hook is called");
    check(probe.lock_unavailable_to_other_thread,
          name + ": the lock is held while the hook submits");
    check(probe.lockFree(), name + ": the lock is free when the helper returns");
  }
  // (b) a hook that reports an error: nothing was submitted, the error is returned unchanged.
  {
    Probe probe;
    probe.mode = Mode::fail;
    probe.expected_device = &run.device;
    probe.expected_family = run.queue.familyIndex();
    auto hook = ag::UploadSubmitHookView::bind(probe);
    const auto result = call(hook);
    check(!result.ok && result.code == std::make_error_code(std::errc::operation_canceled),
          name + ": the hook's error is returned unchanged");
    check(probe.calls == 1 && probe.lockFree(),
          name + ": a failing hook is called once and its lock is released");
    const auto again = call(ag::UploadSubmitHookView{});
    check(again.ok, name + ": the helper works on the same queue after a hook error");
  }
  // (c) a hook that throws.
  {
    Probe probe;
    probe.mode = Mode::throw_exception;
    probe.expected_device = &run.device;
    probe.expected_family = run.queue.familyIndex();
    auto hook = ag::UploadSubmitHookView::bind(probe);
    const auto result = call(hook);
    check(!result.ok && result.code == make_error_code(ag::UploadSubmitHookError::hook_threw),
          name + ": an exception of the hook is UploadSubmitHookError::hook_threw");
    check(probe.calls == 1 && probe.lockFree(),
          name + ": a throwing hook is called once and its lock is released");
    const auto again = call(ag::UploadSubmitHookView{});
    check(again.ok, name + ": the helper works on the same queue after a hook exception");
  }
  // (d) no hook: the helper submits itself, as before.
  check(call(ag::UploadSubmitHookView{}).ok, name + ": no hook still works");
}

struct Outcome {
  bool ok = false;
  std::error_code code;
};

template <class T> Outcome outcomeOf(const terreate::Result<T> &result) {
  return result ? Outcome{true, {}} : Outcome{false, result.error().code()};
}

asset::ImageData tinyImage() {
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.interpretation = asset::ColorInterpretation::srgb;
  image.extent = {4, 4, 1};
  image.mip_levels = 1;
  image.array_layers = 1;
  image.subresources.push_back({0, 0, 0, 16, 64});
  image.data.resize(64);
  for (std::size_t i = 0; i < image.data.size(); ++i)
    image.data[i] = static_cast<std::byte>(i * 7U);
  return image;
}

asset::CompressedImageData tinyCompressed() {
  asset::CompressedImageData data;
  data.format = asset::CompressedFormat::bc7_rgba;
  data.interpretation = asset::ColorInterpretation::srgb;
  data.alpha = asset::AlphaMode::straight;
  data.extent = {4, 4, 1};
  data.layers = 1;
  data.faces = 1;
  data.levels.push_back({0, 16});
  data.data.resize(16);
  for (std::size_t i = 0; i < data.data.size(); ++i)
    data.data[i] = static_cast<std::byte>(i * 13U + 1U);
  return data;
}

gpu_loop::DeviceOutcome body(gpu_loop::DeviceRun &run) {
  const int before = failures;
  const auto mesh = terreate::unwrap(asset::box({}));
  exercise(run, "uploadMeshBlocking", [&](ag::UploadSubmitHookView hook) {
    return outcomeOf(
        ag::uploadMeshBlocking(run.device, run.allocator, run.queue, mesh, wait_ns, {}, hook));
  });

  const auto image = tinyImage();
  exercise(run, "uploadImageBlocking", [&](ag::UploadSubmitHookView hook) {
    return outcomeOf(
        ag::uploadImageBlocking(run.device, run.allocator, run.queue, image, wait_ns, {}, hook));
  });

  const auto compressed = tinyCompressed();
  const auto plan = ag::planCompressedImageUploadWithDefaults(compressed, {});
  if (!check(bool(plan), "the compressed plan"))
    return gpu_loop::DeviceOutcome::failed;
  const auto properties =
      graphics::queryFormatProperties(run.instance, run.candidate, plan->format);
  const bool usable =
      properties &&
      properties->supports(vk::ImageTiling::eOptimal, vk::FormatFeatureFlagBits2::eSampledImage |
                                                          vk::FormatFeatureFlagBits2::eTransferDst);
  if (usable) {
    exercise(run, "uploadCompressedImageBlocking", [&](ag::UploadSubmitHookView hook) {
      return outcomeOf(ag::uploadCompressedImageBlocking(
          run.device, run.allocator, run.queue, compressed, *properties, wait_ns, {}, hook));
    });
  } else {
    std::printf(
        "%s: device=%s uploadCompressedImageBlocking SKIP reason=no BC7 sampled/transfer-dst "
        "support\n",
        test_name, run.device_name.c_str());
  }
  return failures == before ? gpu_loop::DeviceOutcome::passed : gpu_loop::DeviceOutcome::failed;
}

} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "submit_hook", "terreate-asset-graphics-submit-hook"}, body);
  return failures == 0 ? status : EXIT_FAILURE;
}
