// Draw a quad: triangle.cpp with four vertices and an index Buffer. A quad is two triangles that
// share two corners; the indices name the corners of each triangle, so the shared vertices are
// stored once. docs/getting-started.md ("3. Draw something") shows how this file differs from
// triangle.cpp; everything else is the same.
//
// `--frames N` presents N frames and exits; the CTest example.draw_quad runs it that way.
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/presentation.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/swapchain.hpp>
#include <terreate/graphics/swapchain_frame.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/vertex_layout.hpp>
#include <terreate/integration/platform_graphics/surface.hpp>
#include <terreate/platform/events.hpp>
#include <terreate/platform/runtime.hpp>
#include <terreate/platform/window.hpp>

#include "draw_spirv.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace graphics = terreate::graphics;
namespace platform = terreate::platform;

namespace {

// What this program's lines start with.
constexpr std::string_view name = "example.draw_quad";

// The Instance reports here: the validation layer's messages, and the loader's. Warnings and
// errors are printed; a correct program causes no `validation:` line.
struct PrintingSink {
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    if (event.severity != terreate::DiagnosticSeverity::warning &&
        event.severity != terreate::DiagnosticSeverity::error)
      return;
    const bool validation = std::ranges::contains(event.categories, "VALIDATION");
    std::cerr << name << (validation ? ": validation: " : ": diagnostic: ") << event.message
              << '\n';
  }
};

int fail(std::string_view what) {
  std::cerr << name << ": error: " << what << '\n';
  return 1;
}

// One vertex, as shaders/draw.vert reads it.
struct Vertex {
  std::array<float, 2> position; // clip space: x to the right, y down, from -1 to 1
  std::array<float, 3> color;    // red, green, blue
};

// A Buffer the GPU reads `bytes` from. The memory is host visible: the CPU writes it once, here,
// and no upload step is needed (examples/textured_quad uploads to device-local memory instead).
std::optional<graphics::Buffer> createFilledBuffer(const graphics::Allocator &allocator,
                                                   vk::BufferUsageFlags usage,
                                                   std::span<const std::byte> bytes) {
  graphics::BufferDescription request;
  request.size = bytes.size();
  request.usage = usage;
  request.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  auto buffer = graphics::createBuffer(allocator, request);
  if (!buffer)
    return std::nullopt;
  const auto mapped = buffer->map();
  if (!mapped)
    return std::nullopt;
  std::memcpy(*mapped, bytes.data(), bytes.size());
  if (!buffer->flush() || !buffer->unmap())
    return std::nullopt;
  return std::optional<graphics::Buffer>{std::move(*buffer)};
}

// The Swapchain and one semaphore per Swapchain image: the present of an image waits for it.
struct Target {
  graphics::Swapchain swapchain;
  std::vector<graphics::Semaphore> rendering_done{};
};

int run(std::optional<std::size_t> frames) {
  // ---- 1. A window, an Instance that can present to it, and the window's Surface ----
  auto runtime = platform::createRuntime();
  if (!runtime)
    return fail("create the Platform Runtime (is a window system available?)");
  auto window =
      platform::createWindow(*runtime, {.width = 640, .height = 480, .title = "Terreate"});
  const auto surface_extensions = runtime->requiredInstanceExtensions();
  const auto loader = graphics::queryInstanceCapabilities();
  if (!window || !surface_extensions || !loader)
    return fail("create the window and ask the Vulkan loader what it offers");

  graphics::InstanceDescription instance_request;
  instance_request.api_version = vk::ApiVersion13;
  instance_request.application_name = "terreate-draw";
  instance_request.required_extensions = *surface_extensions; // what the window system needs
  instance_request.optional_layers = {"VK_LAYER_KHRONOS_validation"}; // used when installed
  instance_request.debug_utils = graphics::DebugUtilsMode::optional;  // its messages reach `sink`
  const auto instance_plan = graphics::resolveInstance(instance_request, *loader);
  if (!instance_plan)
    return fail("resolve the Instance");
  const bool validation =
      instance_plan->debugUtilsEnabled() && !instance_plan->enabledLayers().empty();
  PrintingSink sink; // declared before the Instance, so it outlives it
  auto instance =
      graphics::createInstance(*instance_plan, terreate::DiagnosticSinkView::bind(sink));
  if (!instance)
    return fail("create the Instance");
  auto surface =
      terreate::integration::platform_graphics::createWindowSurface(*instance, *runtime, *window);
  if (!surface)
    return fail("create the Surface of the window");

  // ---- 2. A physical device that can present to the Surface, and a Device on it ----
  const auto inventory = graphics::queryPhysicalDevices(*instance);
  if (!inventory)
    return fail("list the physical devices");
  graphics::PhysicalDeviceRequirements requirements;
  graphics::requirePresentationDevice(requirements);
  const auto evaluations = graphics::evaluateSurfaceCandidates(
      *instance, inventory->candidates(), *surface, requirements, graphics::PresentationRequest{});
  if (!evaluations)
    return fail("ask the physical devices about the Surface");
  // evaluations[i] is about candidates()[i]. This program takes the first device that can present
  // and has the two Vulkan 1.3 features it records with; the policy is yours to write.
  std::optional<std::size_t> chosen;
  std::optional<graphics::DevicePlan> device_plan;
  for (std::size_t i = 0; i < evaluations->size() && !chosen; ++i) {
    const auto &evaluation = (*evaluations)[i];
    if (!evaluation.selectable())
      continue;
    graphics::DeviceDescription device_request;
    device_request.required_features_13.dynamicRendering = vk::True;
    device_request.required_features_13.synchronization2 = vk::True;
    // Adds VK_KHR_swapchain and a Queue, named "present", that can draw and present.
    if (!graphics::applyPresentation(device_request, *evaluation.resolution))
      continue;
    auto plan = graphics::resolveDevice(inventory->candidates()[i], device_request);
    if (!plan)
      continue;
    chosen = i;
    device_plan.emplace(std::move(*plan));
  }
  if (!chosen || !device_plan)
    return fail("no device can present to the window with dynamic rendering and synchronization2");
  const graphics::PhysicalDeviceCandidate &candidate = inventory->candidates()[*chosen];
  const graphics::SurfaceCandidateEvaluation &evaluation = (*evaluations)[*chosen];
  auto device = graphics::createDevice(*instance, *device_plan);
  if (!device)
    return fail("create the Device");
  const graphics::Queue queue = device->queue("present");
  std::cout << name
            << ": device=" << std::string_view{candidate.capabilities().properties.deviceName}
            << '\n';

  // ---- 3. The vertices and the indices, in Buffers ----
  auto allocator = graphics::createAllocator(*instance, candidate, *device);
  if (!allocator)
    return fail("create the Allocator");
  constexpr std::array<Vertex, 4> vertices{{
      {{-0.6F, -0.6F}, {1.0F, 0.0F, 0.0F}}, // 0: top left, red
      {{0.6F, -0.6F}, {0.0F, 1.0F, 0.0F}},  // 1: top right, green
      {{0.6F, 0.6F}, {0.0F, 0.0F, 1.0F}},   // 2: bottom right, blue
      {{-0.6F, 0.6F}, {1.0F, 1.0F, 1.0F}},  // 3: bottom left, white
  }};
  // Two triangles, three indices each: 0-1-2 and 2-3-0.
  constexpr std::array<std::uint16_t, 6> indices{0, 1, 2, 2, 3, 0};
  auto vertex_buffer = createFilledBuffer(*allocator, vk::BufferUsageFlagBits::eVertexBuffer,
                                          std::as_bytes(std::span{vertices}));
  auto index_buffer = createFilledBuffer(*allocator, vk::BufferUsageFlagBits::eIndexBuffer,
                                         std::as_bytes(std::span{indices}));
  if (!vertex_buffer || !index_buffer)
    return fail("create the vertex and index Buffers");

  // ---- 4. The pipeline: shaders, vertex layout, and the format of the images it draws into ----
  const auto vertex_spirv = graphics::SpirvBinary::fromWords(draw_spirv::vertex_words);
  const auto fragment_spirv = graphics::SpirvBinary::fromWords(draw_spirv::fragment_words);
  if (!vertex_spirv || !fragment_spirv)
    return fail("read the embedded SPIR-V");
  auto vertex_shader = graphics::createShaderModule(*device, *vertex_spirv);
  auto fragment_shader = graphics::createShaderModule(*device, *fragment_spirv);
  // How the shader reads a Vertex: the formats are stated; offsets and stride come from the struct.
  const auto vertex_layout = graphics::vertexLayout(
      graphics::vertexAttribute<&Vertex::position>(0, vk::Format::eR32G32Sfloat),
      graphics::vertexAttribute<&Vertex::color>(1, vk::Format::eR32G32B32Sfloat));
  auto pipeline_layout =
      graphics::createPipelineLayout(*device, graphics::PipelineLayoutDescription{});
  if (!vertex_shader || !fragment_shader || !vertex_layout || !pipeline_layout)
    return fail("create the shader modules, the vertex layout and the pipeline layout");
  const auto make_pipeline = [&](vk::Format format) {
    graphics::GraphicsPipelineDescription description;
    description.vertex_entry_point = "main";
    description.fragment_entry_point = "main";
    vertex_layout->applyTo(description);
    description.color_attachment_formats = {format};
    vk::PipelineColorBlendAttachmentState no_blending{};
    no_blending.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                 vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    description.color_blend_attachments = {no_blending};
    return graphics::createGraphicsPipeline(*device, *pipeline_layout, *vertex_shader,
                                            *fragment_shader, description);
  };

  // ---- 5. The Swapchain: the images the window shows ----
  const auto make_target = [&](graphics::Swapchain swapchain) -> std::optional<Target> {
    Target target{.swapchain = std::move(swapchain)};
    for (std::size_t i = 0; i < target.swapchain.images().size(); ++i) {
      auto semaphore = graphics::createSemaphore(*device, {});
      if (!semaphore)
        return std::nullopt;
      target.rendering_done.push_back(std::move(*semaphore));
    }
    return std::optional<Target>{std::move(target)};
  };
  const auto size = window->framebufferSize();
  if (!size)
    return fail("read the size of the window");
  graphics::SwapchainRequest swapchain_request;
  swapchain_request.extent = vk::Extent2D{size->width, size->height};
  const auto swapchain_plan =
      graphics::resolveSwapchain(evaluation.support, *evaluation.resolution, swapchain_request);
  if (!swapchain_plan)
    return fail("resolve the Swapchain");
  auto swapchain = graphics::createSwapchain(*instance, *device, *surface, *swapchain_plan);
  if (!swapchain)
    return fail("create the Swapchain");
  vk::Format format = swapchain->configuration()->format;
  auto pipeline = make_pipeline(format);
  std::optional<Target> target = make_target(std::move(*swapchain));
  if (!pipeline || !target)
    return fail("create the pipeline and the Swapchain's semaphores");

  // ---- 6. What one frame needs: a command buffer, a semaphore for the acquire, a fence ----
  graphics::CommandPoolDescription pool_request;
  pool_request.queue_family_index = static_cast<std::uint32_t>(queue.familyIndex());
  pool_request.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
  auto command_pool = graphics::createCommandPool(*device, pool_request);
  if (!command_pool)
    return fail("create the command pool");
  auto command = command_pool->allocatePrimary();
  auto image_acquired = graphics::createSemaphore(*device, {});
  auto frame_done = graphics::createFence(*device, {.signaled = true});
  if (!command || !image_acquired || !frame_done)
    return fail("create the command buffer and the frame's semaphore and fence");

  // Destroying an object never waits for the GPU. On every way out of this function from here on,
  // this waits for the Queue to be idle first (declared last, so it is destroyed first).
  const auto native_queue = static_cast<VkQueue>(queue.nativeHandle());
  struct IdleOnExit {
    VkQueue queue;
    ~IdleOnExit() { vkQueueWaitIdle(queue); }
  } idle_on_exit{native_queue};

  // ---- 7. The frame loop: it is yours ----
  const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  std::size_t presented = 0;
  std::uint64_t submissions = 0;
  bool resized = false;
  bool minimized = false;
  while (!frames || presented < *frames) {
    // Events. A minimized window draws nothing, so it waits for them instead of polling.
    const auto events =
        minimized ? runtime->waitEvents(std::chrono::milliseconds(100)) : runtime->pollEvents();
    if (!events)
      return fail("read the window events");
    bool close = false;
    for (const auto &event : events->events) {
      close = close || std::holds_alternative<platform::CloseRequested>(event.data);
      resized = resized || std::holds_alternative<platform::FramebufferResized>(event.data);
    }
    if (close)
      break;

    // A new size needs a new Swapchain. The old one, and its semaphores, may go only when the GPU
    // is done with them: the wait for the idle Queue proves it.
    if (resized) {
      const auto new_size = window->framebufferSize();
      if (!new_size)
        return fail("read the size of the window");
      swapchain_request.extent = vk::Extent2D{new_size->width, new_size->height};
      auto recreated =
          graphics::recreateSwapchain(*instance, *device, candidate, *surface, target->swapchain,
                                      graphics::PresentationRequest{}, swapchain_request);
      if (!recreated)
        return fail("recreate the Swapchain");
      minimized = recreated->status == graphics::RecreationStatus::deferred_zero_extent;
      if (minimized)
        continue; // the window has no extent: try again after the next events
      vkQueueWaitIdle(native_queue);
      if (recreated->swapchain->configuration()->format != format) {
        format = recreated->swapchain->configuration()->format;
        pipeline = make_pipeline(format); // a pipeline is made for one image format
      }
      target = make_target(std::move(*recreated->swapchain));
      if (!pipeline || !target)
        return fail("create the pipeline and the semaphores for the new Swapchain");
      resized = false;
    }

    // Wait until the previous frame is done: its command buffer and semaphore are reused.
    if (!frame_done->wait(std::numeric_limits<std::uint64_t>::max()))
      return fail("wait for the previous frame");

    // Acquire the image to draw into. Out of date: the Swapchain must be replaced first.
    graphics::AcquireDescription acquire;
    acquire.timeout_ns = 1'000'000'000;
    acquire.semaphore = image_acquired->nativeHandle();
    const auto acquired = graphics::acquireNextImage(*device, target->swapchain, acquire);
    if (!acquired)
      return fail("acquire a Swapchain image");
    if (!acquired->image) {
      resized = resized || acquired->status == graphics::AcquireStatus::out_of_date;
      continue; // out of date, or no image within the timeout: nothing was acquired
    }
    const graphics::SwapchainImage image = *acquired->image;

    // Record: make the image a color attachment, clear it, draw, make it presentable.
    if (!command->reset() || !command->begin() ||
        !graphics::recordImageBarrier(
            *device, *command, image,
            {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
             .old_layout = vk::ImageLayout::eUndefined,
             .new_layout = vk::ImageLayout::eColorAttachmentOptimal,
             .subresource_range = color_range}))
      return fail("begin recording");
    graphics::RenderingAttachmentDescription attachment;
    attachment.swapchain = &target->swapchain;
    attachment.swapchain_image = &image;
    attachment.layout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.load_op = vk::AttachmentLoadOp::eClear;
    attachment.store_op = vk::AttachmentStoreOp::eStore;
    attachment.clear_value =
        vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{0.05F, 0.05F, 0.08F, 1.0F}}};
    graphics::RenderingDescription rendering;
    rendering.render_area = vk::Rect2D{{0, 0}, image.extent()};
    rendering.color_attachments = {attachment};
    auto scope = graphics::recordBeginRendering(*device, *command, rendering);
    if (!scope)
      return fail("begin rendering");
    const vk::Extent2D extent = image.extent();
    const std::array<graphics::VertexBufferBinding, 1> vertex_bindings{{{&*vertex_buffer, 0}}};
    graphics::GraphicsBindingState bindings; // checks the draw against what is bound
    if (!graphics::recordSetViewport(*device, *command,
                                     vk::Viewport{0.0F, 0.0F, static_cast<float>(extent.width),
                                                  static_cast<float>(extent.height), 0.0F, 1.0F}) ||
        !graphics::recordSetScissor(*device, *command, vk::Rect2D{{0, 0}, extent}) ||
        !graphics::recordBindPipeline(*device, *command, *pipeline, bindings) ||
        !graphics::recordBindVertexBuffers(*device, *command, 0, vertex_bindings, bindings) ||
        !graphics::recordBindIndexBuffer(*device, *command, *index_buffer, 0,
                                         vk::IndexType::eUint16, bindings) ||
        !graphics::recordDrawIndexed(*device, *command, *scope, bindings, 6, 1, 0, 0, 0) ||
        !graphics::recordEndRendering(*device, *command, std::move(*scope)) ||
        !graphics::recordImageBarrier(
            *device, *command, image,
            {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
             .old_layout = vk::ImageLayout::eColorAttachmentOptimal,
             .new_layout = vk::ImageLayout::ePresentSrcKHR,
             .subresource_range = color_range}) ||
        !command->end())
      return fail("record the draw");

    // Submit: wait for the acquire, signal the image's semaphore and the frame's fence.
    if (!frame_done->reset())
      return fail("reset the frame fence");
    const std::array<const graphics::CommandBuffer *, 1> command_buffers{&*command};
    const std::array<graphics::SubmissionSemaphore, 1> waits{graphics::submissionWait(
        *image_acquired, vk::PipelineStageFlagBits2::eColorAttachmentOutput, 0)};
    const std::array<graphics::SubmissionSemaphore, 1> signals{graphics::submissionSignal(
        target->rendering_done[image.index()], vk::PipelineStageFlagBits2::eAllCommands, 0)};
    if (!graphics::submitFenced(
            *device, queue, *frame_done, {&*frame_done, ++submissions},
            {.command_buffers = command_buffers, .waits = waits, .signals = signals}))
      return fail("submit the frame");

    // Present, once the image's semaphore is signaled.
    graphics::PresentDescription present;
    present.image = image;
    const std::array<vk::Semaphore, 1> present_waits{
        target->rendering_done[image.index()].nativeHandle()};
    present.wait_semaphores = present_waits;
    const auto presented_result =
        graphics::presentImage(*device, queue, target->swapchain, present);
    if (!presented_result)
      return fail("present");
    resized = resized || presented_result->status == graphics::PresentStatus::out_of_date;
    ++presented;
  }

  std::cout << name << ": frames=PASS presented=" << presented
            << " validation=" << (validation ? "on" : "off") << '\n';
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  // No arguments: run until the window is closed. `--frames N`: present N frames, then exit.
  std::optional<std::size_t> frames;
  if (argc == 3 && std::string_view{argv[1]} == "--frames") {
    const std::string_view text{argv[2]};
    std::size_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error == std::errc{} && end == text.data() + text.size())
      frames = value;
  }
  if (argc != 1 && !frames) {
    std::cerr << "usage: " << argv[0] << " [--frames N]\n";
    return 1;
  }
  // A test run without a window system is reported as SKIP, never as PASS.
  const char *x11 = std::getenv("DISPLAY");
  const char *wayland = std::getenv("WAYLAND_DISPLAY");
  if (frames && (x11 == nullptr || *x11 == '\0') && (wayland == nullptr || *wayland == '\0')) {
    std::cout << name << ": frames=SKIP reason=no DISPLAY or WAYLAND_DISPLAY\n";
    return 0;
  }
  return run(frames);
}
