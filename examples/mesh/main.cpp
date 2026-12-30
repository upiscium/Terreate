// Meshes drawn with the baseline mesh shaders (#287), in a window: a box lit by one directional
// light turning in front of a ground plane, an unlit sphere, a vertex-coloured quad and an
// alpha-blended quad drawn last. It is the reference for the walk-through "Drawing meshes" in
// docs/architecture/rendering_graphics.md, and it is built with the Platform-Graphics Integration
// (the window and its Surface), the Asset-Graphics Integration (procedural meshes uploaded to
// vertex and index buffers) and the Rendering-Graphics Integration (the baseline mesh shaders,
// the frame uniforms of a View and a light, and the draw recorder).
//
// What is drawn, in the order of the draws, on a dark blue-grey background:
//   box           lambert, orange, turning (lit by the directional light; the ambient colour
//                 lifts the faces turned away from it), at the left;
//   sphere        unlit, blue, at the right: no light reaches it, so it is one flat colour;
//   ground plane  lambert, grey, below the box: drawn AFTER the box, so that it is the depth test
//                 that hides the ground behind the box;
//   colour quad   unlit with a vertex colour (red, green, blue, yellow corners), above the middle;
//   alpha quad    unlit, red at half alpha, drawn LAST in front of the others: the pipeline blends
//                 and does not write depth, so what is behind it shows through.
//
// The file is one application: a window, a Swapchain and an application-owned frame loop, as in
// examples/triangle, examples/textured_quad and examples/text (which this file follows: the same
// options, output and error conventions; one frame in flight). The GPU scene is in mesh_scene.hpp
// (shared with an offscreen CTest that draws the same scene without a window). The application
// owns the depth image of every Swapchain generation, the barriers, the rendering scope with its
// viewport and scissor, the submission and the presentation; the scene only records the draws.
//
// Native calls this file still makes (see examples/textured_quad/README.md, G7):
//   - vkQueueWaitIdle where no present fence proves the presents are done: a generation dropped
//     behind an out_of_date present or on a device without present fences, a pipeline rebuild after
//     a format change, and shutdown, plus the Queue::nativeHandle it needs;
//   - glfwSetWindowSize on Window::nativeHandle (scripted resize only).
// The image layout transitions use imageBarrier and recordBarriers. The mesh draws themselves need
// none of them: the meshes are uploaded before the frame loop, and the frame uniforms are written
// by the host before the submission. The per-draw data lives in a uniform buffer bound with a
// dynamic offset (`uniform`, the standard placement; the push constants stay free for the
// application); `push_full` and `push_compact` are selected in SceneOptions and drawn by the CTest
// example.mesh_scene.
//
// Modes: no arguments runs until the window is closed. For tests:
//   --frames N            present N frames, then exit
//   --resize-at K         ask the window system to resize the window at frame K
//   --require-validation  fail unless the validation layer is present and silent
//   --require-resize      needs --resize-at; reports SKIP, never PASS, when the window system does
//                         not resize the window
// Scene options (any run):
//   --instances           add a grid of twelve boxes drawn with ONE instanced draw
//   --glass               add two see-through panes; the three panes are drawn far to near, sorted
//                         each frame by rendering::viewDepth and rendering::sortByDepth
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/completion.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/presentation.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/surface.hpp>
#include <terreate/graphics/swapchain.hpp>
#include <terreate/graphics/swapchain_frame.hpp>
#include <terreate/graphics/swapchain_retirement.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/integration/platform_graphics/surface.hpp>
#include <terreate/platform/events.hpp>
#include <terreate/platform/runtime.hpp>
#include <terreate/platform/window.hpp>

#include "mesh_scene.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace platform = terreate::platform;
namespace integration = terreate::integration::platform_graphics;
namespace me = mesh_example;
namespace rg = terreate::integration::rendering_graphics;

struct Options {
  bool instances = false;
  bool glass = false;
  bool require_validation = false;
  bool require_resize = false;
  std::optional<std::size_t> frames{};
  std::optional<std::size_t> resize_at{};
};

int fail(std::string_view what) {
  std::cerr << "example.mesh: error: " << what << '\n';
  return 1;
}

template <typename T> int fail(std::string_view what, const terreate::Result<T> &result) {
  std::cerr << "example.mesh: error: " << what << ": " << result.error().code().message()
            << (result.error().context().empty() ? "" : " in ") << result.error().context() << '\n';
  return 1;
}

bool hasName(const std::vector<std::string> &names, std::string_view wanted) {
  return std::ranges::any_of(names, [&](const auto &name) { return name == wanted; });
}

// Counts validation warnings and errors and prints them.
struct ValidationSink {
  std::atomic<std::size_t> messages{0};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    if (event.severity != terreate::DiagnosticSeverity::warning &&
        event.severity != terreate::DiagnosticSeverity::error)
      return;
    for (const auto &category : event.categories) {
      if (category == "VALIDATION") {
        std::cerr << "example.mesh: validation: " << event.message << '\n';
        messages.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

// What the run actually did, counted where each path is taken (nothing is
// inferred), and printed on one line at the end so a green run says what it covered.
struct Paths {
  std::size_t acquire_out_of_date = 0;
  std::size_t acquire_suboptimal = 0;
  std::size_t acquire_no_image = 0; // timeout or not_ready
  std::size_t present_out_of_date = 0;
  std::size_t present_suboptimal = 0;
  std::size_t zero_size_waits = 0;
  std::size_t deferred_zero_extent = 0;
  std::size_t recreations = 0;
  std::size_t retired_via_queue = 0;
  std::size_t retired_via_queue_idle = 0;
};

struct Outcome {
  std::size_t presented = 0;
  // --require-resize was given and the window system did not resize the window.
  bool resize_skipped = false;
};

// Everything that belongs to one Swapchain generation. It is dropped (or handed
// to the retirement queue) as a whole when the Swapchain is recreated. The pipelines depend on the
// attachment formats only; the depth image depends on the extent, so it belongs here.
struct Generation {
  /// One present semaphore per image index: reused only when that index is
  /// acquired again from this same Swapchain.
  std::vector<graphics::Semaphore> render_done{};
  /// One present fence per image index (VK_KHR_swapchain_maintenance1 only).
  std::vector<graphics::Fence> present_fences{};
  /// Which present fences were handed to a present that succeeded.
  std::vector<bool> armed{};
  /// A present returned an error or out_of_date: its fence may never signal, so
  /// this generation is dropped behind a queue idle instead.
  bool tainted = false;
  /// The depth target of this generation (one frame in flight, so one image). The view is
  /// declared after the image: it is destroyed first.
  std::optional<graphics::Image> depth_image{};
  std::optional<graphics::ImageView> depth_view{};
  /// Declared last, so it is destroyed first: before the semaphores and fences
  /// of its images.
  graphics::Swapchain swapchain;
};

// What stays alive behind a Swapchain that went to the retirement queue.
struct Retired {
  std::vector<graphics::Semaphore> render_done{};
  std::vector<graphics::Fence> present_fences{};
  std::optional<graphics::Image> depth_image{};
  std::optional<graphics::ImageView> depth_view{};
};

// The whole first mip level and array layer of a color image and of a depth image.
const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
const vk::ImageSubresourceRange depth_range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

// The frames in flight of this loop: one (the previous frame is waited for before the next is
// recorded), so the scene has one uniform buffer.
constexpr std::uint32_t frame_slots = 1;

// The seconds of the animation per presented frame: the scripted run is deterministic.
constexpr float seconds_per_frame = 1.0F / 60.0F;

bool parseOptions(int argc, char **argv, Options &options) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument{argv[i]};
    const auto number = [&](std::optional<std::size_t> &out) {
      if (i + 1 >= argc)
        return false;
      const std::string_view text{argv[++i]};
      std::size_t value = 0;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
      if (error != std::errc{} || end != text.data() + text.size())
        return false;
      out = value;
      return true;
    };
    if (argument == "--frames") {
      if (!number(options.frames))
        return false;
    } else if (argument == "--resize-at") {
      if (!number(options.resize_at))
        return false;
    } else if (argument == "--instances") {
      options.instances = true;
    } else if (argument == "--glass") {
      options.glass = true;
    } else if (argument == "--require-validation") {
      options.require_validation = true;
    } else if (argument == "--require-resize") {
      options.require_resize = true;
    } else {
      return false;
    }
  }
  // Requiring a resize needs one to be asked for.
  if (options.require_resize && !options.resize_at)
    return false;
  // A resize that is asked for after the last frame would never happen.
  if (options.frames && options.resize_at && *options.resize_at >= *options.frames)
    return false;
  return true;
}

int runApplication(const Options &options, ValidationSink &validation, Outcome &outcome) {
  // ---- Platform: a Runtime and a Window ----
  auto runtime = platform::createRuntime();
  if (!runtime)
    return fail("create the Platform Runtime (is a window system available?)", runtime);
  auto window = platform::createWindow(
      *runtime,
      {.width = 640, .height = 480, .title = "terreate mesh: lit, unlit, vertex colour and alpha"});
  if (!window)
    return fail("create the Window", window);
  const auto surface_extensions = runtime->requiredInstanceExtensions();
  if (!surface_extensions)
    return fail("ask GLFW for its Vulkan Instance extensions", surface_extensions);

  // ---- Instance, Surface ----
  const auto loader = graphics::queryInstanceCapabilities();
  if (!loader)
    return fail("query the Vulkan loader", loader);
  const bool has_validation = hasName(loader->available_layers, "VK_LAYER_KHRONOS_validation") &&
                              hasName(loader->available_extensions, vk::EXTDebugUtilsExtensionName);
  if (options.require_validation && !has_validation)
    return fail("--require-validation: the validation layer or VK_EXT_debug_utils is missing");
  // Present fences (VK_KHR_swapchain_maintenance1) are used when the loader has
  // the Instance extensions they depend on; otherwise the example falls back.
  const bool loader_has_maintenance =
      hasName(loader->available_extensions, vk::KHRSurfaceMaintenance1ExtensionName) &&
      hasName(loader->available_extensions, vk::KHRGetSurfaceCapabilities2ExtensionName);
  graphics::InstanceDescription instance_description;
  instance_description.api_version = vk::ApiVersion13;
  instance_description.application_name = "terreate-mesh";
  instance_description.required_extensions = *surface_extensions;
  if (loader_has_maintenance)
    instance_description.optional_extensions = {vk::KHRSurfaceMaintenance1ExtensionName,
                                                vk::KHRGetSurfaceCapabilities2ExtensionName};
  if (has_validation) {
    instance_description.required_layers = {"VK_LAYER_KHRONOS_validation"};
    instance_description.debug_utils = graphics::DebugUtilsMode::required;
  }
  const auto instance_plan = graphics::resolveInstance(instance_description, *loader);
  if (!instance_plan)
    return fail("resolve the Instance", instance_plan);
  auto instance =
      graphics::createInstance(*instance_plan, terreate::DiagnosticSinkView::bind(validation));
  if (!instance)
    return fail("create the Instance", instance);
  auto surface = integration::createWindowSurface(*instance, *runtime, *window);
  if (!surface)
    return fail("create the Surface from the Window", surface);

  // ---- Physical device and Device ----
  // The application's own policy: the first device that can present to this
  // Surface and satisfies the Device request below, preferring a discrete GPU.
  auto inventory = graphics::queryPhysicalDevices(*instance);
  if (!inventory)
    return fail("enumerate physical devices", inventory);
  graphics::PhysicalDeviceRequirements requirements;
  graphics::requirePresentationDevice(requirements);
  const auto evaluations = graphics::evaluateSurfaceCandidates(
      *instance, inventory->candidates(), *surface, requirements, graphics::PresentationRequest{});
  if (!evaluations)
    return fail("evaluate the devices for the Surface", evaluations);

  const graphics::PhysicalDeviceCandidate *chosen = nullptr;
  const graphics::SurfaceCandidateEvaluation *chosen_evaluation = nullptr;
  std::optional<graphics::DevicePlan> device_plan;
  bool use_present_fences = false;
  for (const bool want_fences : {true, false}) {
    for (const bool discrete_only : {true, false}) {
      for (const auto &evaluation : *evaluations) {
        if (!evaluation.selectable() || chosen != nullptr)
          continue;
        const graphics::PhysicalDeviceCandidate *candidate = nullptr;
        for (const auto &entry : *inventory)
          if (entry.enumerationIndex() == evaluation.enumeration_index)
            candidate = &entry;
        if (candidate == nullptr)
          continue;
        if (discrete_only &&
            candidate->capabilities().properties.deviceType != vk::PhysicalDeviceType::eDiscreteGpu)
          continue;
        const auto &caps = candidate->capabilities();
        if (want_fences && !(caps.swapchain_maintenance1_available &&
                             caps.swapchain_maintenance1.swapchainMaintenance1 == vk::True))
          continue;
        graphics::DeviceDescription description;
        description.required_features_13.dynamicRendering = vk::True;
        description.required_features_13.synchronization2 = vk::True;
        if (want_fences) {
          description.required_extensions = {vk::KHRSwapchainMaintenance1ExtensionName};
          description.required_swapchain_maintenance1.swapchainMaintenance1 = vk::True;
        }
        if (!evaluation.resolution ||
            !graphics::applyPresentation(description, *evaluation.resolution))
          continue;
        auto resolved = graphics::resolveDevice(*candidate, description);
        if (!resolved)
          continue;
        chosen = candidate;
        chosen_evaluation = &evaluation;
        device_plan = std::move(*resolved);
        use_present_fences = want_fences;
      }
    }
  }
  if (chosen == nullptr || !device_plan || chosen_evaluation == nullptr)
    return fail("no device can present to the window with dynamic rendering and synchronization2");
  auto device = graphics::createDevice(*instance, *device_plan);
  if (!device)
    return fail("create the Device", device);
  const graphics::Queue queue = device->queue("present");
  if (!queue.valid())
    return fail("the present Queue is missing");
  const auto native_queue = static_cast<VkQueue>(queue.nativeHandle());
  std::cout << "example.mesh: device="
            << std::string_view{chosen->capabilities().properties.deviceName}
            << " present-fences=" << (use_present_fences ? "yes" : "no (queue idle)") << '\n';

  // The depth format is the application's policy, asked of the device: the first of this list
  // that supports the depth-stencil attachment in optimal tiling. Depth-only formats only, so the
  // barriers and the view below can name the depth aspect alone.
  constexpr std::array<vk::Format, 3> depth_preferences{
      vk::Format::eD32Sfloat, vk::Format::eX8D24UnormPack32, vk::Format::eD16Unorm};
  const auto depth_choice = graphics::firstSupportedFormat(
      *instance, *chosen, vk::ImageTiling::eOptimal,
      vk::FormatFeatureFlagBits2::eDepthStencilAttachment, depth_preferences);
  if (!depth_choice)
    return fail("ask the device for a depth format", depth_choice);
  if (!*depth_choice)
    return fail("the device supports none of the depth formats in the list");
  const vk::Format depth_format = **depth_choice;

  // The Allocator is declared first, so everything created from it is destroyed before it.
  auto allocator = graphics::createAllocator(*instance, *chosen, *device);
  if (!allocator)
    return fail("create the Allocator", allocator);

  // ---- The Swapchain generations: the semaphores, fences and depth image of one Swapchain ----
  const auto make_generation = [&](graphics::Swapchain swapchain) -> std::optional<Generation> {
    Generation generation{.swapchain = std::move(swapchain)};
    const std::size_t images = generation.swapchain.images().size();
    generation.render_done.reserve(images);
    generation.present_fences.reserve(images);
    for (std::size_t i = 0; i < images; ++i) {
      auto semaphore = graphics::createSemaphore(*device, {});
      if (!semaphore)
        return std::nullopt;
      generation.render_done.push_back(std::move(*semaphore));
      if (use_present_fences) {
        auto fence = graphics::createFence(*device, {});
        if (!fence)
          return std::nullopt;
        generation.present_fences.push_back(std::move(*fence));
      }
    }
    generation.armed.assign(images, false);
    const vk::Extent2D extent = generation.swapchain.configuration()->extent;
    graphics::ImageDescription depth_description;
    depth_description.format = depth_format;
    depth_description.extent = vk::Extent3D{extent.width, extent.height, 1};
    depth_description.usage = vk::ImageUsageFlagBits::eDepthStencilAttachment;
    auto depth_image = graphics::createImage(*allocator, depth_description);
    if (!depth_image)
      return std::nullopt;
    graphics::ImageViewDescription depth_view_description;
    depth_view_description.format = depth_format;
    depth_view_description.subresource_range = depth_range;
    auto depth_view = graphics::createImageView(*device, *depth_image, depth_view_description);
    if (!depth_view)
      return std::nullopt;
    generation.depth_image.emplace(std::move(*depth_image));
    generation.depth_view.emplace(std::move(*depth_view));
    return std::optional<Generation>{std::move(generation)};
  };

  if (!chosen_evaluation->resolution)
    return fail("the chosen device has no presentation resolution");
  const graphics::PresentationResolution &presentation = *chosen_evaluation->resolution;
  const auto framebuffer = window->framebufferSize();
  if (!framebuffer || framebuffer->width == 0 || framebuffer->height == 0)
    return fail("the window has no framebuffer extent to start with");
  graphics::SwapchainRequest first_request;
  first_request.extent = vk::Extent2D{framebuffer->width, framebuffer->height};
  const auto swapchain_description =
      graphics::resolveSwapchain(chosen_evaluation->support, presentation, first_request);
  if (!swapchain_description)
    return fail("resolve the Swapchain", swapchain_description);
  auto first_swapchain =
      graphics::createSwapchain(*instance, *device, *surface, *swapchain_description);
  if (!first_swapchain)
    return fail("create the Swapchain", first_swapchain);
  vk::Format pipeline_format = first_swapchain->configuration()->format;
  std::optional<Generation> current = make_generation(std::move(*first_swapchain));
  if (!current)
    return fail("create the per-image synchronization objects");

  // ---- The mesh scene: meshes uploaded, pipelines for the formats, one uniform buffer per slot
  // ----
  // The application chooses where the per-draw data lives. This example uses `uniform`, the
  // standard placement: one aligned slot per draw in a uniform buffer bound with a dynamic offset,
  // so the whole push-constant range stays free for the application. `push_full` (all 128 bytes
  // of push constants) and `push_compact` (80 bytes, the vertex shader derives the normal matrix)
  // are the alternatives; see MeshDataPlacement.
  me::SceneOptions scene_options;
  scene_options.placement = rg::MeshDataPlacement::uniform;
  const auto &limits = chosen->capabilities().properties.limits;
  scene_options.max_push_constants_size = limits.maxPushConstantsSize;
  scene_options.uniform_offset_alignment =
      static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment);
  // Instancing and the sorted see-through panes are options of the scene: one instanced draw of a
  // grid of boxes (a second vertex binding, per-instance), and three panes sorted far to near.
  if (options.instances)
    scene_options.grid = me::GridDraw::instanced;
  if (options.glass)
    scene_options.panes = me::Panes::three;
  auto scene = me::Scene::create(*device, *allocator, queue, pipeline_format, depth_format,
                                 frame_slots, scene_options);
  if (!scene)
    return fail("create the mesh scene", scene);
  std::cout << "example.mesh: color-format=" << vk::to_string(pipeline_format)
            << " depth-format=" << vk::to_string(depth_format) << " items=" << scene->items().size()
            << '\n';

  std::vector<Retired> retired;
  graphics::SwapchainRetirementQueue retirement;

  // ---- Frame objects: one frame in flight ----
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(queue.familyIndex());
  pool_description.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
  auto command_pool = graphics::createCommandPool(*device, pool_description);
  if (!command_pool)
    return fail("create the command pool", command_pool);
  auto command = command_pool->allocatePrimary();
  if (!command)
    return fail("allocate the command buffer", command);
  auto acquire_semaphore = graphics::createSemaphore(*device, {});
  if (!acquire_semaphore)
    return fail("create the acquire semaphore", acquire_semaphore);

  // The fence of the last frame's submission: waited for and reset before the frame's objects (the
  // command buffer and the uniform buffer of slot 0) are used again.
  auto frame_fence = graphics::createFence(*device, {});
  if (!frame_fence)
    return fail("create the frame fence", frame_fence);
  bool frame_pending = false;

  std::size_t frame_serial = 0;
  int identity_domain = 0;
  Paths paths;

  // Whatever happens next, including an early return on an error, this runs
  // before anything it covers is destroyed (it is declared after them): no GPU
  // work may still use the objects, and the retirement queue must be empty
  // (destroying a non-empty queue is a contract violation).
  struct ScopeExit {
    std::function<void()> fn;
    ScopeExit() = default;
    ScopeExit(const ScopeExit &) = delete;
    ScopeExit &operator=(const ScopeExit &) = delete;
    ~ScopeExit() {
      if (fn)
        fn();
    }
  } finish;
  finish.fn = [&] {
    vkQueueWaitIdle(native_queue);
    // After the idle every submission is complete: the retirement queue drains (every present
    // fence is signaled, so one collect does it; a lost device is the only reason it may not).
    const bool collected = retirement.collect(*device).has_value();
    if (!collected) [[maybe_unused]]
      const auto reclaimed = retirement.reclaimAfterDeviceLoss(*device);
    std::cout << "example.mesh: shutdown retirement=queue-idle drained="
              << (collected ? "by-collect" : "by-device-loss-reclaim") << '\n';
    retired.clear();
  };

  // Retire the current generation: behind the retirement queue when its present
  // fences prove the presents are done, else behind a queue idle (one native call).
  const auto drop_current = [&]() {
    if (!current)
      return;
    std::string_view fallback_reason = "no present fences on this device";
    if (use_present_fences && !current->tainted) {
      fallback_reason = "the retirement queue refused the generation";
      std::vector<vk::Fence> fences;
      for (std::size_t i = 0; i < current->present_fences.size(); ++i)
        if (current->armed[i])
          fences.push_back(current->present_fences[i].nativeHandle());
      graphics::SwapchainRetirementUses uses;
      uses.present_fences = fences;
      uses.no_pending_present = fences.empty();
      if (retirement.retire(*device, current->swapchain, uses)) {
        ++paths.retired_via_queue;
        std::cout << "example.mesh: retired generation=queue\n";
        retired.push_back(Retired{std::move(current->render_done),
                                  std::move(current->present_fences),
                                  std::move(current->depth_image), std::move(current->depth_view)});
        current.reset();
        return;
      }
    }
    if (use_present_fences && current->tainted)
      fallback_reason = "a present was out_of_date, its fence may never signal";
    ++paths.retired_via_queue_idle;
    std::cout << "example.mesh: retired generation=queue-idle reason=" << fallback_reason << '\n';
    vkQueueWaitIdle(native_queue);
    current.reset();
  };

  enum class Recreated : std::uint8_t { failed, deferred, done };
  // Recreate the Swapchain for the window's current framebuffer. `deferred`:
  // the window has no extent now (the caller waits for events and retries).
  const auto recreate = [&]() -> Recreated {
    const auto size = window->framebufferSize();
    if (!size)
      return Recreated::failed;
    graphics::SwapchainRequest request;
    request.extent = vk::Extent2D{size->width, size->height};
    auto result =
        graphics::recreateSwapchain(*instance, *device, *chosen, *surface, current->swapchain,
                                    graphics::PresentationRequest{}, request);
    if (!result.has_value()) {
      std::cerr << "example.mesh: error: recreate the Swapchain: "
                << result.error().code().message() << '\n';
      return Recreated::failed;
    }
    if (result->status == graphics::RecreationStatus::deferred_zero_extent)
      return Recreated::deferred;
    // The extent changed: the depth image is made with the generation. The format may have changed
    // too: a pipeline is built for one format, so only then are the pipelines rebuilt (no frame in
    // flight may use the old ones).
    const vk::Format format = result->swapchain->configuration()->format;
    if (format != pipeline_format) {
      vkQueueWaitIdle(native_queue);
      if (!scene->rebuildPipelines(*device, format, depth_format))
        return Recreated::failed;
      pipeline_format = format;
    }
    // The old generation goes away; the new one is ready to render.
    auto next = make_generation(std::move(*result->swapchain));
    if (!next)
      return Recreated::failed;
    drop_current();
    current = std::move(next);
    return Recreated::done;
  };

  // ---- The frame loop ----
  std::size_t presented = 0;
  std::size_t recreations = 0;
  bool resize_requested = false;
  std::size_t frames_since_resize_request = 0;
  std::size_t recreations_at_resize_request = 0;
  vk::Extent2D size_at_resize_request{};
  bool close_requested = false;
  bool needs_recreation = false;
  bool resize_event_after_request = false;

  // Events, from poll or wait alike: nothing the window reports is dropped.
  const auto handle_events = [&](const platform::EventBatch &batch) {
    for (const auto &event : batch.events) {
      if (std::holds_alternative<platform::CloseRequested>(event.data))
        close_requested = true;
      else if (std::holds_alternative<platform::FramebufferResized>(event.data)) {
        needs_recreation = true;
        if (resize_requested)
          resize_event_after_request = true;
      }
    }
  };
  // A suboptimal status only asks for a recreation when the Swapchain really has
  // another extent than the window (some systems report it permanently).
  const auto extent_differs = [&]() {
    const auto size = window->framebufferSize();
    const auto extent = current->swapchain.configuration()->extent;
    return size && (size->width != extent.width || size->height != extent.height);
  };
  // The scripted resize is over once it was seen (a recreation followed) or the
  // window system had enough frames to answer.
  const auto resize_pending = [&]() {
    return resize_requested && recreations == recreations_at_resize_request &&
           frames_since_resize_request < 60;
  };

  while (!close_requested) {
    // 1. Events: the application decides when and how to wait for them.
    const auto batch = runtime->pollEvents();
    if (!batch)
      return fail("poll events", batch);
    handle_events(*batch);
    if (close_requested || window->shouldClose().value_or(false))
      break;
    if (options.frames && presented >= *options.frames && !resize_pending())
      break;

    // Scripted resize: ask the window system once, at the requested frame.
    if (options.resize_at && !resize_requested && presented >= *options.resize_at) {
      resize_requested = true;
      recreations_at_resize_request = recreations;
      const auto before = window->framebufferSize();
      size_at_resize_request =
          vk::Extent2D{before ? before->width : 0, before ? before->height : 0};
      glfwSetWindowSize(window->nativeHandle(), 400, 300);
    }
    if (resize_requested)
      ++frames_since_resize_request;

    // Free what the retirement queue has let go of.
    if (retirement.pendingCount() > 0 || !retired.empty()) {
      const auto collected = retirement.collect(*device);
      if (!collected)
        return fail("collect the retired Swapchains", collected);
      if (retirement.pendingCount() == 0)
        retired.clear();
    }

    // 2. A window with no extent (minimized): do not render, wait for events.
    const auto size = window->framebufferSize();
    if (!size)
      return fail("framebuffer size", size);
    if (size->width == 0 || size->height == 0) {
      needs_recreation = true; // the size will differ when the window comes back
      ++paths.zero_size_waits;
      const auto waited = runtime->waitEvents(std::chrono::milliseconds(100));
      if (!waited)
        return fail("wait for events", waited);
      handle_events(*waited);
      continue;
    }
    if (needs_recreation) {
      const Recreated done = recreate();
      if (done == Recreated::failed)
        return fail("recreate the Swapchain");
      if (done == Recreated::deferred) {
        ++paths.deferred_zero_extent;
        const auto waited = runtime->waitEvents(std::chrono::milliseconds(100));
        if (!waited)
          return fail("wait for events", waited);
        handle_events(*waited);
        continue;
      }
      needs_recreation = false;
      ++recreations;
      ++paths.recreations;
    }

    // 3. The previous frame must be done before its objects are reused: the command buffer and the
    // uniform buffer of the slot, which the GPU reads until that frame completes.
    if (frame_pending) {
      if (!frame_fence->wait(std::numeric_limits<std::uint64_t>::max()) || !frame_fence->reset())
        return fail("wait for the previous frame");
      frame_pending = false;
    }

    // 4. Acquire. out_of_date acquired nothing: recreate and try again. The
    // timeout is explicit: a compositor that stops presenting must not hang the
    // example for ever, so the wait is bounded and a timeout is just a retry.
    graphics::AcquireDescription acquire;
    acquire.timeout_ns = 1'000'000'000;
    acquire.semaphore = acquire_semaphore->nativeHandle();
    const auto acquired = graphics::acquireNextImage(*device, current->swapchain, acquire);
    if (!acquired)
      return fail("acquire an image", acquired);
    if (!acquired->image) {
      if (acquired->status == graphics::AcquireStatus::out_of_date) {
        ++paths.acquire_out_of_date;
        needs_recreation = true;
      } else {
        ++paths.acquire_no_image;
      }
      continue; // out_of_date, timeout or not_ready: nothing was acquired
    }
    if (acquired->status == graphics::AcquireStatus::acquired_suboptimal) {
      ++paths.acquire_suboptimal;
      if (extent_differs())
        needs_recreation = true;
    }
    const graphics::SwapchainImage image = *acquired->image;
    const std::size_t index = image.index();

    // 4b. The scene of this frame: the box's turn follows the frame number, so a scripted run is
    // deterministic. The slot's uniform buffer is free (step 3). The aspect is never taken from a
    // zero extent.
    const vk::Extent2D extent = image.extent();
    if (extent.width == 0 || extent.height == 0)
      return fail("the acquired image has no extent");
    scene->setTime(static_cast<float>(presented) * seconds_per_frame);
    const auto view =
        me::sceneView(static_cast<float>(extent.width) / static_cast<float>(extent.height));
    if (!view)
      return fail("build the view", view);
    constexpr std::uint32_t slot = 0;
    if (const auto updated = scene->updateFrame(slot, *view); !updated)
      return fail("write the frame uniforms", updated);

    // 5. Record: barriers, rendering into the Swapchain image with a depth attachment, the mesh
    // draws, barrier.
    if (!command->reset() || !command->begin())
      return fail("begin the command buffer");
    const std::array<VkImageMemoryBarrier2, 2> attachment_barriers{
        graphics::imageBarrier(image,
                               {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                                .old_layout = vk::ImageLayout::eUndefined,
                                .new_layout = vk::ImageLayout::eColorAttachmentOptimal,
                                .subresource_range = color_range}),
        graphics::imageBarrier(*current->depth_image,
                               {.src_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                             vk::PipelineStageFlagBits2::eLateFragmentTests,
                                .dst_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                             vk::PipelineStageFlagBits2::eLateFragmentTests,
                                .dst_access = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                              vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                                .old_layout = vk::ImageLayout::eUndefined,
                                .new_layout = vk::ImageLayout::eDepthAttachmentOptimal,
                                .subresource_range = depth_range})};
    if (!graphics::recordBarriers(*device, *command, {.images = attachment_barriers}))
      return fail("record the barriers to the attachment layouts");

    graphics::RenderingDescription rendering;
    rendering.render_area = vk::Rect2D{{0, 0}, image.extent()};
    graphics::RenderingAttachmentDescription attachment;
    attachment.layout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.load_op = vk::AttachmentLoadOp::eClear;
    attachment.store_op = vk::AttachmentStoreOp::eStore;
    attachment.clear_value = vk::ClearValue{vk::ClearColorValue{me::clear_color}};
    attachment.swapchain = &current->swapchain;
    attachment.swapchain_image = &image;
    rendering.color_attachments = {attachment};
    graphics::RenderingAttachmentDescription depth_attachment;
    depth_attachment.image = &*current->depth_image;
    depth_attachment.view = &*current->depth_view;
    depth_attachment.layout = vk::ImageLayout::eDepthAttachmentOptimal;
    depth_attachment.load_op = vk::AttachmentLoadOp::eClear;
    depth_attachment.store_op = vk::AttachmentStoreOp::eDontCare;
    depth_attachment.clear_value = vk::ClearValue{vk::ClearDepthStencilValue{1.0F, 0}};
    rendering.depth_attachment = depth_attachment;
    auto scope = graphics::recordBeginRendering(*device, *command, rendering);
    if (!scope)
      return fail("begin rendering into the Swapchain image", scope);
    const vk::Rect2D area{{0, 0}, image.extent()};
    // The viewport and the scissor are the application's: the mesh draws set neither.
    if (!graphics::recordSetViewport(*device, *command,
                                     vk::Viewport{0.0F, 0.0F, static_cast<float>(area.extent.width),
                                                  static_cast<float>(area.extent.height), 0.0F,
                                                  1.0F}) ||
        !graphics::recordSetScissor(*device, *command, area))
      return fail("set the viewport and the scissor");
    if (const auto drawn = scene->recordDraws(*device, *command, *scope, slot); !drawn)
      return fail("record the mesh draws", drawn);
    if (!graphics::recordEndRendering(*device, *command, std::move(*scope)))
      return fail("end rendering");

    if (!graphics::recordImageBarrier(
            *device, *command, image,
            {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
             .old_layout = vk::ImageLayout::eColorAttachmentOptimal,
             .new_layout = vk::ImageLayout::ePresentSrcKHR,
             .subresource_range = color_range}) ||
        !command->end())
      return fail("record the barrier to the present layout");

    // 6. Submit with the frame fence: wait for the acquire semaphore, signal this image's
    // semaphore.
    ++frame_serial;
    const std::array<const graphics::CommandBuffer *, 1> buffers{&*command};
    const std::array<graphics::SubmissionSemaphore, 1> waits{graphics::submissionWait(
        *acquire_semaphore, vk::PipelineStageFlagBits2::eColorAttachmentOutput, 0)};
    const std::array<graphics::SubmissionSemaphore, 1> signals{graphics::submissionSignal(
        current->render_done[index], vk::PipelineStageFlagBits2::eAllCommands, 0)};
    const auto receipt =
        graphics::submitFenced(*device, queue, *frame_fence, {&identity_domain, frame_serial},
                               {.command_buffers = buffers, .waits = waits, .signals = signals});
    if (!receipt)
      return fail("submit the frame", receipt);
    frame_pending = true;

    // 7. Present. A present fence is reused for the same image index only after
    // that index was acquired again, which proves the earlier present finished.
    graphics::PresentDescription present;
    present.image = image;
    const std::array<vk::Semaphore, 1> present_waits{current->render_done[index].nativeHandle()};
    present.wait_semaphores = present_waits;
    if (use_present_fences) {
      if (current->armed[index]) {
        if (!current->present_fences[index].wait(std::numeric_limits<std::uint64_t>::max()) ||
            !current->present_fences[index].reset())
          return fail("reuse the present fence");
        current->armed[index] = false;
      }
      present.fence = current->present_fences[index].nativeHandle();
    }
    const auto result = graphics::presentImage(*device, queue, current->swapchain, present);
    if (!result)
      return fail("present", result);
    if (result->status == graphics::PresentStatus::out_of_date) {
      ++paths.present_out_of_date;
      current->tainted = true;
      needs_recreation = true;
    } else {
      if (use_present_fences)
        current->armed[index] = true;
      if (result->status == graphics::PresentStatus::presented_suboptimal)
        ++paths.present_suboptimal;
      if (result->recreationNeeded() && extent_differs())
        needs_recreation = true;
    }
    ++presented;
  }

  // ---- Shutdown: the armed present fences first (the evidence the retirement
  // path relies on), then the scope guard idles the Queue and drains the queue.
  if (current && use_present_fences)
    for (std::size_t i = 0; i < current->present_fences.size(); ++i)
      if (current->armed[i] &&
          !current->present_fences[i].wait(std::numeric_limits<std::uint64_t>::max()))
        return fail("wait for a present fence at shutdown");

  outcome.presented = presented;
  int status = 0;
  if (options.frames && presented < *options.frames) {
    std::cerr << "example.mesh: error: presented " << presented << " of " << *options.frames
              << " frames\n";
    status = 1;
  }
  if (options.resize_at && resize_requested) {
    const auto after = window->framebufferSize();
    // The window system accepted the resize if the size differs from the one at the
    // request or it reported a framebuffer-resized event after the request.
    const bool changed =
        resize_event_after_request || (after && (after->width != size_at_resize_request.width ||
                                                 after->height != size_at_resize_request.height));
    const std::size_t recreated = recreations - recreations_at_resize_request;
    if (changed && recreated == 0) {
      std::cerr << "example.mesh: error: the window was resized but the Swapchain was not "
                   "recreated\n";
      status = 1;
    }
    if (changed) {
      std::cout << "example.mesh: resize=observed recreations-since-request=" << recreated << '\n';
    } else if (options.require_resize) {
      // The window system did not resize the window (a tiling compositor, for
      // one): this run did not test a resize. run() reports it as SKIP, but only
      // when nothing else failed.
      outcome.resize_skipped = true;
    } else {
      std::cout << "example.mesh: resize=refused-by-the-window-system\n";
    }
  }
  if (options.require_resize && !resize_requested) {
    std::cerr << "example.mesh: error: --require-resize but no resize was requested\n";
    status = 1;
  }
  // Counted where each path is taken. Shutdown always idles the Queue first (the
  // scope guard, which reports its own path), so it never exercises the retirement
  // queue on its own. A queue idle before a pipeline rebuild is not counted here.
  std::cout << "example.mesh: paths acquire_out_of_date=" << paths.acquire_out_of_date
            << " acquire_suboptimal=" << paths.acquire_suboptimal
            << " acquire_no_image=" << paths.acquire_no_image
            << " present_out_of_date=" << paths.present_out_of_date
            << " present_suboptimal=" << paths.present_suboptimal
            << " zero_size_waits=" << paths.zero_size_waits
            << " deferred_zero_extent=" << paths.deferred_zero_extent
            << " recreations=" << paths.recreations
            << " retired_via_queue=" << paths.retired_via_queue
            << " retired_via_queue_idle=" << paths.retired_via_queue_idle << '\n';
  return status;
}

// Runs the application, lets every Terreate object go, and only then judges the
// validation messages, so those of the destruction count too (the sink is
// declared before anything that reports to it).
int run(const Options &options) {
  ValidationSink validation;
  Outcome outcome;
  int status = runApplication(options, validation, outcome);
  if (options.require_validation && validation.messages.load() != 0) {
    std::cerr << "example.mesh: error: the validation layer reported messages\n";
    status = 1;
  }
  if (status == 0 && outcome.resize_skipped)
    std::cout << "example.mesh: resize=SKIP reason=the window system did not resize the window\n";
  else if (status == 0)
    std::cout << "example.mesh: frames=PASS presented=" << outcome.presented << '\n';
  return status;
}
} // namespace

int main(int argc, char **argv) {
  Options options;
  if (!parseOptions(argc, argv, options)) {
    std::cerr << "usage: terreate_example_mesh [--frames N] [--resize-at K] "
                 "[--require-validation] [--require-resize] [--instances] [--glass]"
                 "   (K must be smaller than N)\n";
    return 1;
  }
  // A scripted run without a window system is reported as SKIP, never PASS.
  // (With a display configured, a failure to use it is a real failure, as in the
  // native tests.)
#if !defined(_WIN32) && !defined(__APPLE__)
  const char *display = std::getenv("DISPLAY");
  const char *wayland = std::getenv("WAYLAND_DISPLAY");
  if (options.frames &&
      !((display != nullptr && *display != '\0') || (wayland != nullptr && *wayland != '\0'))) {
    std::cout << "example.mesh: frames=SKIP reason=no DISPLAY or WAYLAND_DISPLAY\n";
    return 0;
  }
#endif
  return run(options);
}
