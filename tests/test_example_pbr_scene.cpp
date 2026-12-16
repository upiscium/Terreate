// The GPU half of examples/pbr without a window: the SAME scene code the example runs
// (examples/pbr/pbr_scene.hpp) drawn into a 640 x 480 R16G16B16A16_SFLOAT image with a depth buffer
// on every usable device and read back. The example itself needs a window system and is SKIPped in
// the gate (example.pbr); this test is what exercises its sphere, its textures, its environment,
// its default textures, its pipelines, its frame and per-draw uniforms and its draw recording where
// there is none. What it cannot cover is the window path: the Swapchain, the resize, the
// presentation, the per-frame fences of the loop. The target is half float so that no radiance is
// clipped: the shader writes linear radiance and the sun in the sky is far above 1.
//
// Checked, per device, with robust facts and no exact values (tests/
// test_integration_rendering_graphics_pbr_draw.cpp compares the shader with a CPU twin); the pixel
// of each sphere is found by projecting its centre on the CPU with the same View:
//   - the corners are the clear colour (no sphere covers them);
//   - the centre of every one of the 26 spheres is finite and is not the clear colour;
//   - along the roughness axis the highlight gets weaker: the brightest pixel of the smoothest
//     metal sphere (and of the smoothest dielectric) is brighter than that of the roughest one;
//   - the glTF-like sphere shows two distinct brightness levels (the checker's light and dark
//     cells), and no pixel of any sphere is NaN;
//   - along the metallic axis the rough spheres change colour (a metal reflects with its base
//     colour, a dielectric does not): the metallic sphere is not the colour of the dielectric.
// The validation layer must be available and stay silent (tests/gpu_device_loop.hpp). A device
// that cannot sample 32-bit float images with linear filtering (the environment's format) is
// SKIPped with the reason, never PASSed.
#include <terreate/geometry/matrix.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/transfer_commands.hpp>

#include "gpu_device_loop.hpp"
#include "pbr_scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace pe = pbr_example;
namespace rendering = terreate::rendering;

const char *test_name = "example.pbr_scene";

constexpr std::uint32_t width = 640;
constexpr std::uint32_t height = 480;
constexpr vk::Format target_format = vk::Format::eR16G16B16A16Sfloat;
constexpr std::uint64_t wait_ns = 10'000'000'000;

using Rgba = std::array<float, 4>;

struct Context {
  int failures = 0;
  bool check(bool condition, const std::string &message) {
    if (!condition) {
      ++failures;
      std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
    }
    return condition;
  }
  template <typename T> bool succeeded(const terreate::Result<T> &result, const std::string &what) {
    if (result)
      return true;
    return check(false, what + ": " + result.error().code().message() + " " +
                            result.error().context() + " " + result.error().detail());
  }
};
Context context;

float halfToFloat(std::uint16_t h) {
  const int sign = (h >> 15) & 1;
  const int exponent = (h >> 10) & 31;
  const int mantissa = h & 1023;
  float value = 0.0F;
  if (exponent == 0)
    value = std::ldexp(static_cast<float>(mantissa), -24);
  else if (exponent == 31)
    value = mantissa == 0 ? INFINITY : NAN;
  else
    value = std::ldexp(static_cast<float>(mantissa + 1024), exponent - 25);
  return sign != 0 ? -value : value;
}

struct Image {
  std::vector<Rgba> pixels = std::vector<Rgba>(std::size_t{width} * height);
  [[nodiscard]] const Rgba &at(std::uint32_t x, std::uint32_t y) const {
    return pixels[(std::size_t{y} * width) + x];
  }
};

/// Everything per device that is not the scene: the offscreen targets and a command pool.
struct Rig {
  gpu_loop::DeviceRun &gpu;
  vk::Format depth_format = vk::Format::eUndefined;
  std::unique_ptr<graphics::CommandPool> command_pool{};
  std::unique_ptr<graphics::Image> target{};
  std::unique_ptr<graphics::ImageView> view{};
  std::unique_ptr<graphics::Image> depth{};
  std::unique_ptr<graphics::ImageView> depth_view{};
  std::optional<pe::Scene> scene{};
  std::uint64_t serial = 0;
  int identity = 0;
};

const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
const vk::ImageSubresourceRange depth_range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

bool initRig(Rig &rig) {
  auto &gpu = rig.gpu;
  // The depth format is the application's policy, asked of the device (as examples/mesh).
  constexpr std::array<vk::Format, 3> depth_preferences{
      vk::Format::eD32Sfloat, vk::Format::eX8D24UnormPack32, vk::Format::eD16Unorm};
  const auto depth_choice = graphics::firstSupportedFormat(
      gpu.instance, gpu.candidate, vk::ImageTiling::eOptimal,
      vk::FormatFeatureFlagBits2::eDepthStencilAttachment, depth_preferences);
  if (!context.succeeded(depth_choice, "firstSupportedFormat"))
    return false;
  if (!depth_choice->has_value()) {
    context.check(false, "the device supports none of the depth formats");
    return false;
  }
  rig.depth_format = depth_choice->value();

  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(gpu.queue.familyIndex());
  auto pool = graphics::createCommandPool(gpu.device, pool_description);
  if (!context.succeeded(pool, "CommandPool"))
    return false;
  rig.command_pool = std::make_unique<graphics::CommandPool>(std::move(*pool));

  graphics::ImageDescription image_description;
  image_description.format = target_format;
  image_description.extent = vk::Extent3D{width, height, 1};
  image_description.usage =
      vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
  auto target = graphics::createImage(gpu.allocator, image_description);
  if (!context.succeeded(target, "target Image"))
    return false;
  rig.target = std::make_unique<graphics::Image>(std::move(*target));
  graphics::ImageViewDescription view_description;
  view_description.format = target_format;
  view_description.subresource_range = color_range;
  auto view = graphics::createImageView(gpu.device, *rig.target, view_description);
  if (!context.succeeded(view, "target ImageView"))
    return false;
  rig.view = std::make_unique<graphics::ImageView>(std::move(*view));

  graphics::ImageDescription depth_description;
  depth_description.format = rig.depth_format;
  depth_description.extent = vk::Extent3D{width, height, 1};
  depth_description.usage = vk::ImageUsageFlagBits::eDepthStencilAttachment;
  auto depth = graphics::createImage(gpu.allocator, depth_description);
  if (!context.succeeded(depth, "depth Image"))
    return false;
  rig.depth = std::make_unique<graphics::Image>(std::move(*depth));
  graphics::ImageViewDescription depth_view_description;
  depth_view_description.format = rig.depth_format;
  depth_view_description.subresource_range = depth_range;
  auto depth_view = graphics::createImageView(gpu.device, *rig.depth, depth_view_description);
  if (!context.succeeded(depth_view, "depth ImageView"))
    return false;
  rig.depth_view = std::make_unique<graphics::ImageView>(std::move(*depth_view));
  return true;
}

/// Records one frame of the example's scene into the target and the copy to `readback`.
bool recordFrame(Rig &rig, const graphics::CommandBuffer &command, graphics::Buffer &readback,
                 const VkBufferImageCopy2 &region) {
  auto &device = rig.gpu.device;
  if (!context.succeeded(graphics::recordImageBarrier(
                             device, command, *rig.target,
                             {.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                              .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                              .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                              .old_layout = vk::ImageLayout::eUndefined,
                              .new_layout = vk::ImageLayout::eColorAttachmentOptimal,
                              .subresource_range = color_range}),
                         "barrier to colour attachment") ||
      !context.succeeded(graphics::recordImageBarrier(
                             device, command, *rig.depth,
                             {.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                              .dst_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                           vk::PipelineStageFlagBits2::eLateFragmentTests,
                              .dst_access = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                            vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                              .old_layout = vk::ImageLayout::eUndefined,
                              .new_layout = vk::ImageLayout::eDepthAttachmentOptimal,
                              .subresource_range = depth_range}),
                         "barrier to depth attachment"))
    return false;
  graphics::RenderingDescription rendering_description;
  rendering_description.render_area = vk::Rect2D{{0, 0}, {width, height}};
  const vk::ClearValue clear{vk::ClearColorValue{pe::clear_color}};
  rendering_description.color_attachments = {
      {&*rig.target, &*rig.view, vk::ImageLayout::eColorAttachmentOptimal,
       vk::AttachmentLoadOp::eClear, vk::AttachmentStoreOp::eStore, clear}};
  graphics::RenderingAttachmentDescription depth_attachment;
  depth_attachment.image = &*rig.depth;
  depth_attachment.view = &*rig.depth_view;
  depth_attachment.layout = vk::ImageLayout::eDepthAttachmentOptimal;
  depth_attachment.load_op = vk::AttachmentLoadOp::eClear;
  depth_attachment.store_op = vk::AttachmentStoreOp::eDontCare;
  depth_attachment.clear_value = vk::ClearValue{vk::ClearDepthStencilValue{1.0F, 0}};
  rendering_description.depth_attachment = depth_attachment;
  auto scope = graphics::recordBeginRendering(device, command, rendering_description);
  if (!context.succeeded(scope, "recordBeginRendering"))
    return false;
  const bool set =
      context.succeeded(
          graphics::recordSetViewport(device, command,
                                      vk::Viewport{0.0F, 0.0F, static_cast<float>(width),
                                                   static_cast<float>(height), 0.0F, 1.0F}),
          "viewport") &&
      context.succeeded(
          graphics::recordSetScissor(device, command, vk::Rect2D{{0, 0}, {width, height}}),
          "scissor");
  const bool drawn =
      set && rig.scene.has_value() &&
      context.succeeded(rig.scene->recordDraws(device, command, *scope, 0), "Scene::recordDraws");
  if (!context.succeeded(graphics::recordEndRendering(device, command, std::move(*scope)),
                         "recordEndRendering") ||
      !drawn)
    return false;
  if (!context.succeeded(graphics::recordImageBarrier(
                             device, command, *rig.target,
                             {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                              .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                              .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                              .dst_access = vk::AccessFlagBits2::eTransferRead,
                              .old_layout = vk::ImageLayout::eColorAttachmentOptimal,
                              .new_layout = vk::ImageLayout::eTransferSrcOptimal,
                              .subresource_range = color_range}),
                         "barrier to transfer source"))
    return false;
  return context.succeeded(graphics::recordCopyImageToBuffer(device, command, *rig.target,
                                                             vk::ImageLayout::eTransferSrcOptimal,
                                                             readback, std::span{&region, 1}),
                           "copy to the readback buffer");
}

/// One frame of the example's per-frame flow: write the frame uniforms, record, submit with a fence
/// of the frame's own, wait, read back.
std::optional<Image> renderFrame(Rig &rig, const rendering::View &view) {
  auto &device = rig.gpu.device;
  if (!rig.scene.has_value() ||
      !context.succeeded(rig.scene->updateFrame(0, view), "Scene::updateFrame"))
    return std::nullopt;
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = VkExtent3D{width, height, 1};
  // The readback batch is RGBA8 only: a half-float image is copied into a host buffer (tightly
  // packed rows, as the region says) with recordCopyImageToBuffer.
  graphics::BufferDescription readback_description;
  readback_description.size = std::uint64_t{width} * height * 8;
  readback_description.usage = vk::BufferUsageFlagBits::eTransferDst;
  readback_description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_random_access);
  auto readback = graphics::createBuffer(rig.gpu.allocator, readback_description);
  if (!context.succeeded(readback, "readback buffer"))
    return std::nullopt;
  auto command = rig.command_pool->allocatePrimary();
  if (!context.succeeded(command, "allocate a command buffer") ||
      !context.succeeded(command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
                         "begin the command buffer"))
    return std::nullopt;
  if (!recordFrame(rig, *command, *readback, region) ||
      !context.succeeded(command->end(), "end the command buffer"))
    return std::nullopt;
  auto fence = graphics::createFence(device, {});
  if (!context.succeeded(fence, "Fence"))
    return std::nullopt;
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  auto receipt = graphics::submitFenced(
      device, rig.gpu.queue, *fence, {&rig.identity, ++rig.serial}, {.command_buffers = commands});
  if (!context.succeeded(receipt, "submitFenced"))
    return std::nullopt;
  const auto waited = fence->wait(wait_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    // The GPU may still use the resources: do not destroy them.
    std::fprintf(stderr, "%s: validation=BLOCKED: the frame fence did not signal\n", test_name);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
  }
  if (!context.succeeded(readback->map(), "map") ||
      !context.succeeded(readback->invalidate(), "invalidate"))
    return std::nullopt;
  const auto *bytes = static_cast<const std::byte *>(readback->mappedData());
  Image image;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      std::array<std::uint16_t, 4> half{};
      std::memcpy(half.data(), bytes + (((std::size_t{y} * width) + x) * 8), 8);
      Rgba &pixel = image.pixels[(std::size_t{y} * width) + x];
      for (std::size_t k = 0; k < 4; ++k)
        pixel[k] = halfToFloat(half[k]);
    }
  }
  const auto unmapped = readback->unmap();
  context.succeeded(unmapped, "unmap");
  return image;
}

// ---- Looking at the picture -----------------------------------------------------------------

using Vec3 = terreate::geometry::Vec3;
using Mat4 = terreate::geometry::Mat4;

struct Pixel {
  float x = 0.0F;
  float y = 0.0F;
};

/// The pixel (as floats) a world-space point lands on: the clip coordinates of `view_projection`
/// (Vulkan: y down, the pixel row 0 at the top), or nothing when the point is not in front of the
/// camera.
std::optional<Pixel> project(const Mat4 &view_projection, const Vec3 &point) {
  std::array<float, 4> clip{};
  const std::array<float, 4> p{point[0], point[1], point[2], 1.0F};
  for (std::size_t row = 0; row < 4; ++row) {
    for (std::size_t column = 0; column < 4; ++column)
      clip[row] += view_projection[(column * 4) + row] * p[column];
  }
  if (!(clip[3] > 0.0F))
    return std::nullopt;
  return Pixel{((clip[0] / clip[3] * 0.5F) + 0.5F) * static_cast<float>(width),
               ((clip[1] / clip[3] * 0.5F) + 0.5F) * static_cast<float>(height)};
}

std::string show(const Rgba &p) {
  char text[96];
  std::snprintf(text, sizeof text, "(%.4f,%.4f,%.4f,%.4f)", static_cast<double>(p[0]),
                static_cast<double>(p[1]), static_cast<double>(p[2]), static_cast<double>(p[3]));
  return text;
}

/// The brightness of a pixel: its largest colour channel (infinity stays infinity).
float brightness(const Rgba &p) { return std::max({p[0], p[1], p[2]}); }

/// A sphere in the picture: the pixel of its centre and its radius in pixels.
struct Disc {
  float x = 0.0F;
  float y = 0.0F;
  float radius = 0.0F;
};

std::optional<Disc> discOf(const Mat4 &vp, const pe::Item &item) {
  const Vec3 centre = item.transform.translation;
  const float radius_world = pe::sphere_radius * item.transform.scale[0];
  const auto c = project(vp, centre);
  const auto edge = project(vp, {centre[0] + radius_world, centre[1], centre[2]});
  if (!c || !edge)
    return std::nullopt;
  return Disc{c->x, c->y, std::abs(edge->x - c->x)};
}

/// The pixels of `image` within `fraction` of the radius of `disc` from its centre.
std::vector<Rgba> pixelsIn(const Image &image, const Disc &disc, float fraction) {
  std::vector<Rgba> out;
  const float reach = disc.radius * fraction;
  const int x0 = static_cast<int>(std::floor(disc.x - reach));
  const int x1 = static_cast<int>(std::ceil(disc.x + reach));
  const int y0 = static_cast<int>(std::floor(disc.y - reach));
  const int y1 = static_cast<int>(std::ceil(disc.y + reach));
  for (int y = std::max(y0, 0); y <= std::min(y1, static_cast<int>(height) - 1); ++y) {
    for (int x = std::max(x0, 0); x <= std::min(x1, static_cast<int>(width) - 1); ++x) {
      const float dx = (static_cast<float>(x) + 0.5F) - disc.x;
      const float dy = (static_cast<float>(y) + 0.5F) - disc.y;
      if ((dx * dx) + (dy * dy) <= reach * reach)
        out.push_back(image.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)));
    }
  }
  return out;
}

bool isClear(const Rgba &p) {
  for (std::size_t k = 0; k < 3; ++k) {
    if (!(std::abs(p[k] - pe::clear_color[k]) <= 0.002F))
      return false;
  }
  return true;
}

float maxBrightness(const std::vector<Rgba> &pixels) {
  float best = 0.0F;
  for (const Rgba &p : pixels)
    best = std::max(best, brightness(p));
  return best;
}

bool anyNan(const std::vector<Rgba> &pixels) {
  return std::ranges::any_of(pixels, [](const Rgba &p) {
    return std::isnan(p[0]) || std::isnan(p[1]) || std::isnan(p[2]) || std::isnan(p[3]);
  });
}

void checkPicture(const Image &image, const pe::Scene &scene, const rendering::View &view,
                  const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  // The corners are the clear colour.
  for (const auto &[x, y] : {std::pair<std::uint32_t, std::uint32_t>{0, 0},
                             {width - 1, 0},
                             {0, height - 1},
                             {width - 1, height - 1}}) {
    context.check(isClear(image.at(x, y)), device + ": the corner (" + std::to_string(x) + "," +
                                               std::to_string(y) + ") is the clear colour, got " +
                                               show(image.at(x, y)));
  }

  // Every sphere: on the image, the centre finite and not the clear colour, no NaN in the disc.
  std::vector<std::optional<Disc>> discs;
  for (std::size_t i = 0; i < scene.items().size(); ++i) {
    const auto disc = discOf(vp, scene.items()[i]);
    discs.push_back(disc);
    if (!disc.has_value() ||
        !context.check(disc->radius > 8.0F,
                       device + ": sphere " + std::to_string(i) + " is in front of the camera"))
      continue;
    const std::vector<Rgba> middle = pixelsIn(image, *disc, 0.15F);
    context.check(!middle.empty(), device + ": sphere " + std::to_string(i) + " has centre pixels");
    for (const Rgba &p : middle) {
      context.check(std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) &&
                        !isClear(p),
                    device + ": the centre of sphere " + std::to_string(i) +
                        " is lit (finite, not the clear colour), got " + show(p));
      break; // one report per sphere
    }
    context.check(!anyNan(pixelsIn(image, *disc, 1.0F)),
                  device + ": sphere " + std::to_string(i) + " has no NaN pixel");
  }
  if (discs.size() != pe::item_count)
    return;

  // Along the roughness axis the highlight weakens: column `i` (the same metallic factor), the
  // smoothest sphere's brightest pixel against the roughest one's. The metal and the dielectric
  // (the first column) both.
  for (const std::uint32_t i : {pe::grid_size - 1, std::uint32_t{0}}) {
    const auto &smooth = discs[(std::size_t{0} * pe::grid_size) + i];
    const auto &rough = discs[(std::size_t{pe::grid_size - 1} * pe::grid_size) + i];
    if (!smooth || !rough)
      continue;
    const float smooth_max = maxBrightness(pixelsIn(image, *smooth, 0.95F));
    const float rough_max = maxBrightness(pixelsIn(image, *rough, 0.95F));
    std::printf("%s: measure device=%s column=%u brightest smooth=%g rough=%g\n", test_name,
                device.c_str(), i, static_cast<double>(smooth_max), static_cast<double>(rough_max));
    context.check(rough_max > 0.0F && smooth_max > rough_max * 1.05F,
                  device + ": column " + std::to_string(i) +
                      ": the smoothest sphere's brightest pixel (" + std::to_string(smooth_max) +
                      ") is brighter than the roughest one's (" + std::to_string(rough_max) + ")");
  }

  // Along the metallic axis, at the roughest row: the metal (a metal's specular is its base
  // colour, here orange: red above blue) is not the dielectric (grey-ish reflection of a bluish
  // sky and a diffuse orange): compare the red to blue ratio of the centre pixels.
  {
    const auto &dielectric = discs[std::size_t{pe::grid_size - 1} * pe::grid_size];
    const auto &metal = discs[(std::size_t{pe::grid_size - 1} * pe::grid_size) + pe::grid_size - 1];
    if (dielectric && metal) {
      const auto d = pixelsIn(image, *dielectric, 0.3F);
      const auto m = pixelsIn(image, *metal, 0.3F);
      const auto mean = [](const std::vector<Rgba> &pixels) {
        Rgba sum{};
        for (const Rgba &p : pixels) {
          for (std::size_t k = 0; k < 3; ++k)
            sum[k] += p[k];
        }
        const float n = pixels.empty() ? 1.0F : static_cast<float>(pixels.size());
        return Rgba{sum[0] / n, sum[1] / n, sum[2] / n, 1.0F};
      };
      const Rgba dm = mean(d);
      const Rgba mm = mean(m);
      context.check(std::abs(dm[0] - mm[0]) + std::abs(dm[1] - mm[1]) + std::abs(dm[2] - mm[2]) >
                        0.02F,
                    device + ": the rough metal " + show(mm) +
                        " differs from the rough dielectric " + show(dm));
    }
  }

  // The glTF-like sphere: the checker's light and dark cells make two distinct brightness levels.
  if (const auto &gltf = discs[pe::gltf_index]; gltf) {
    std::vector<float> levels;
    for (const Rgba &p : pixelsIn(image, *gltf, 0.7F))
      levels.push_back(brightness(p));
    if (context.check(levels.size() > 100, device + ": the glTF-like sphere has pixels")) {
      std::ranges::sort(levels);
      const float dark = levels[levels.size() / 10];
      const float light = levels[(levels.size() * 9) / 10];
      std::printf("%s: measure device=%s checker dark(p10)=%g light(p90)=%g\n", test_name,
                  device.c_str(), static_cast<double>(dark), static_cast<double>(light));
      context.check(std::isfinite(light) && dark > 0.0F && light > dark * 2.0F,
                    device + ": the glTF-like sphere shows two distinct levels, dark " +
                        std::to_string(dark) + " and light " + std::to_string(light));
    }
  }
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run, const terreate::asset::IblData &data) {
  const auto *plan = run.device.plan();
  if (plan == nullptr || !plan->enabledFeatures13().dynamicRendering) {
    std::printf("%s: device=%s SKIP reason=dynamicRendering is not available\n", test_name,
                run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  // The device must filter 32-bit floats linearly (optional in Vulkan) and render to
  // R16G16B16A16_SFLOAT: otherwise SKIP with the reason, never PASS.
  namespace ag = terreate::integration::asset_graphics;
  if (const auto support = pe::checkIblDeviceSupport(run.instance, run.candidate, data); !support) {
    const std::error_code code = support.error().code();
    const bool capability =
        code == make_error_code(ag::IblUploadError::device_format_unsupported) ||
        code == make_error_code(ag::IblUploadError::linear_filter_unsupported) ||
        code == make_error_code(ag::IblUploadError::array_layers_exceeded) ||
        code == make_error_code(ag::IblUploadError::image_dimension_exceeded);
    if (!capability) {
      context.succeeded(support, "checkIblDeviceSupport");
      return gpu_loop::DeviceOutcome::failed;
    }
    std::printf("%s: device=%s SKIP reason=%s (%s)\n", test_name, run.device_name.c_str(),
                code.message().c_str(), support.error().detail().c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const auto target_properties =
      graphics::queryFormatProperties(run.instance, run.candidate, target_format);
  if (!target_properties ||
      !target_properties->supports(vk::ImageTiling::eOptimal,
                                   vk::FormatFeatureFlagBits2::eColorAttachment |
                                       vk::FormatFeatureFlagBits2::eTransferSrc)) {
    std::printf("%s: device=%s SKIP reason=R16G16B16A16_SFLOAT is not a colour attachment\n",
                test_name, run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const int failures_before = context.failures;
  Rig rig{run};
  if (!initRig(rig))
    return gpu_loop::DeviceOutcome::failed;
  const auto &limits = run.candidate.capabilities().properties.limits;
  pe::SceneOptions options;
  options.uniform_offset_alignment =
      static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment);
  options.max_push_constants_size = limits.maxPushConstantsSize;
  auto scene = pe::Scene::create(run.device, run.allocator, run.queue, target_format,
                                 rig.depth_format, 1, options, data);
  if (!context.succeeded(scene, "Scene::create"))
    return gpu_loop::DeviceOutcome::failed;
  rig.scene.emplace(std::move(*scene));
  std::printf("%s: device=%s items=%zu pipelines=%zu\n", test_name, run.device_name.c_str(),
              rig.scene->items().size(), rig.scene->pipelineCount());
  context.check(rig.scene->items().size() == pe::item_count,
                run.device_name + ": the scene has " + std::to_string(pe::item_count) + " spheres");
  context.check(rig.scene->pipelineCount() == 2,
                run.device_name + ": two pipelines (opaque, double sided)");

  rig.scene->setTime(0.0F);
  const auto view = pe::sceneView(static_cast<float>(width) / static_cast<float>(height));
  if (!context.succeeded(view, "sceneView"))
    return gpu_loop::DeviceOutcome::failed;
  if (const auto image = renderFrame(rig, *view))
    checkPicture(*image, *rig.scene, *view, run.device_name);
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() try {
  // The environment is built once, on the CPU, and uploaded on every device.
  const auto environment = pe::environment();
  if (!environment) {
    std::fprintf(stderr, "%s: assertion=FAIL: the environment: %s\n", test_name,
                 environment.error().code().message().c_str());
    return EXIT_FAILURE;
  }
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "pbr_scene", "terreate-example-pbr-scene"},
      [&](gpu_loop::DeviceRun &run) { return exercise(run, *environment); });
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
} catch (...) {
  std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped main\n", test_name);
  return EXIT_FAILURE;
}
