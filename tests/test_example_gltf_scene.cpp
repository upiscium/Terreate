// The GPU half of examples/gltf without a window: the SAME scene code the viewer runs
// (examples/gltf/gltf_scene.hpp) draws the model generated in code (gltf_builder.hpp) and a crafted
// one into a 640 x 480 R16G16B16A16_SFLOAT image with a depth buffer on every usable device and
// reads it back (the structure of example.pbr_scene). The window path (Swapchain, resize,
// presentation) is example.gltf, which is SKIPped without a window system.
//
// Checked per device, with facts and no exact lighting values; every position is computed from the
// node hierarchy written BY HAND in gltf_builder.hpp, not read from the plan, so a wrong world
// matrix (the matrix node, the chain of TRS nodes, the instancing) puts a sphere elsewhere:
//   - the corners are the clear colour;
//   - the three spheres are drawn exactly where the hierarchy puts them (ball_a: TRS under TRS
//   under
//     TRS; ball_b: a matrix node, scale 0.8; plain_ball), the box and the double sided ground too;
//   - textured against untextured: the two instances of the textured mesh show the checker's two
//     brightness levels, the untextured box face is flat;
//   - the alpha mask quad shows about half green and half background (the transparent cells are
//     discarded);
//   - alpha blend ordering: the near pane (listed FIRST in the file) over the far pane gives the
//     colour computed from the blend equation, so the draws are sorted back to front;
//   - the draw order: opaque, mask, then blend; the pipeline count (one per variant and layout);
//   - the crafted model (a camera node, a clearcoat material, a mesh without NORMAL and one without
//     TEXCOORD_0) draws only its box and reports the rest (the reporting itself is
//     example.gltf_plan).
// The validation layer must be available and stay silent (tests/gpu_device_loop.hpp). A device that
// cannot sample 32-bit float images with linear filtering is SKIPped with the reason, never PASSed.
// TERREATE_GLTF_DUMP=<prefix> writes the pictures as <prefix>-<model>.png for a look.
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/transfer_commands.hpp>

#include "gltf_builder.hpp"
#include "gltf_scene.hpp"
#include "gpu_device_loop.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace ge = gltf_example;
namespace rendering = terreate::rendering;

const char *test_name = "example.gltf_scene";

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
  std::optional<ge::Scene> scene{};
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
  const vk::ClearValue clear{vk::ClearColorValue{ge::clear_color}};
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

/// The pixel (as floats) a world-space point lands on (Vulkan: y down, row 0 at the top), or
/// nothing when the point is not in front of the camera.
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

float brightness(const Rgba &p) { return std::max({p[0], p[1], p[2]}); }

bool isClear(const Rgba &p) {
  for (std::size_t k = 0; k < 3; ++k) {
    if (!(std::abs(p[k] - ge::clear_color[k]) <= 0.002F))
      return false;
  }
  return true;
}

bool anyNan(const std::vector<Rgba> &pixels) {
  return std::ranges::any_of(pixels, [](const Rgba &p) {
    return std::isnan(p[0]) || std::isnan(p[1]) || std::isnan(p[2]) || std::isnan(p[3]);
  });
}

/// A sphere in the picture: the pixel of its centre and its radius in pixels.
struct Disc {
  float x = 0.0F;
  float y = 0.0F;
  float radius = 0.0F;
};

std::optional<Disc> discOf(const Mat4 &vp, const std::array<float, 3> &centre, float radius) {
  const auto c = project(vp, {centre[0], centre[1], centre[2]});
  const auto edge = project(vp, {centre[0] + radius, centre[1], centre[2]});
  if (!c || !edge)
    return std::nullopt;
  return Disc{c->x, c->y, std::abs(edge->x - c->x)};
}

std::vector<Rgba> pixelsIn(const Image &image, const Disc &disc, float fraction) {
  std::vector<Rgba> out;
  const float reach = disc.radius * fraction;
  for (int y = std::max(static_cast<int>(std::floor(disc.y - reach)), 0);
       y <= std::min(static_cast<int>(std::ceil(disc.y + reach)), static_cast<int>(height) - 1);
       ++y) {
    for (int x = std::max(static_cast<int>(std::floor(disc.x - reach)), 0);
         x <= std::min(static_cast<int>(std::ceil(disc.x + reach)), static_cast<int>(width) - 1);
         ++x) {
      const float dx = (static_cast<float>(x) + 0.5F) - disc.x;
      const float dy = (static_cast<float>(y) + 0.5F) - disc.y;
      if ((dx * dx) + (dy * dy) <= reach * reach)
        out.push_back(image.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)));
    }
  }
  return out;
}

/// The light and dark ends of the brightness of `pixels` (the 90th and the 10th percentile).
std::pair<float, float> spread(const std::vector<Rgba> &pixels) {
  std::vector<float> levels;
  levels.reserve(pixels.size());
  for (const Rgba &p : pixels)
    levels.push_back(brightness(p));
  std::ranges::sort(levels);
  if (levels.empty())
    return {0.0F, 0.0F};
  return {levels[(levels.size() * 9) / 10], levels[levels.size() / 10]};
}

/// The pixel rectangle of an upright quad (centre, size in x and y) facing the camera.
struct Rect {
  float x0 = 0.0F, y0 = 0.0F, x1 = 0.0F, y1 = 0.0F;
  [[nodiscard]] float cx() const { return 0.5F * (x0 + x1); }
  [[nodiscard]] float cy() const { return 0.5F * (y0 + y1); }
  [[nodiscard]] float w() const { return x1 - x0; }
  [[nodiscard]] float h() const { return y1 - y0; }
};

std::optional<Rect> rectOf(const Mat4 &vp, const std::array<float, 3> &centre,
                           const std::array<float, 2> &size) {
  Rect r{1e9F, 1e9F, -1e9F, -1e9F};
  for (const float sx : {-0.5F, 0.5F}) {
    for (const float sy : {-0.5F, 0.5F}) {
      const auto p =
          project(vp, {centre[0] + (sx * size[0]), centre[1] + (sy * size[1]), centre[2]});
      if (!p)
        return std::nullopt;
      r.x0 = std::min(r.x0, p->x);
      r.x1 = std::max(r.x1, p->x);
      r.y0 = std::min(r.y0, p->y);
      r.y1 = std::max(r.y1, p->y);
    }
  }
  return r;
}

const Rgba &at(const Image &image, float x, float y) {
  return image.at(static_cast<std::uint32_t>(std::clamp(x, 0.0F, static_cast<float>(width - 1))),
                  static_cast<std::uint32_t>(std::clamp(y, 0.0F, static_cast<float>(height - 1))));
}

bool near(const Rgba &p, float r, float g, float b, float tolerance) {
  return std::abs(p[0] - r) <= tolerance && std::abs(p[1] - g) <= tolerance &&
         std::abs(p[2] - b) <= tolerance;
}

void checkCorners(const Image &image, const std::string &device) {
  for (const auto &[x, y] : {std::pair<std::uint32_t, std::uint32_t>{0, 0},
                             {width - 1, 0},
                             {0, height - 1},
                             {width - 1, height - 1}}) {
    context.check(isClear(image.at(x, y)), device + ": the corner (" + std::to_string(x) + "," +
                                               std::to_string(y) + ") is the clear colour, " +
                                               show(image.at(x, y)));
  }
}

void checkDemo(const Image &image, const ge::Scene &scene, const rendering::View &view,
               const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  checkCorners(image, device);
  context.check(scene.plan().draws.size() == ge::demo::draw_count, device + ": 8 draws");
  // One pipeline per (variant, layout): single sided opaque, double sided opaque (the ground), the
  // double sided unlit mask, the unlit blend (both glass panes).
  context.check(scene.pipelineCount() == 4,
                device + ": four pipelines, " + std::to_string(scene.pipelineCount()));

  // 1. The spheres are where the node hierarchy says (the centres are written by hand in
  // gltf_builder.hpp, not read from the plan): the disc around the projected centre is drawn.
  struct Ball {
    const char *name;
    std::array<float, 3> centre;
    float radius;
  };
  const std::array<Ball, 3> balls{
      Ball{"ball_a (TRS chain)", ge::demo::ball_a_center, ge::demo::ball_a_radius},
      Ball{"ball_b (matrix node)", ge::demo::ball_b_center, ge::demo::ball_b_radius},
      Ball{"plain_ball", ge::demo::plain_ball_center, 0.5F}};
  std::array<std::pair<float, float>, 3> spreads{};
  for (std::size_t i = 0; i < balls.size(); ++i) {
    const auto disc = discOf(vp, balls[i].centre, balls[i].radius);
    if (!disc) {
      context.check(false, device + ": " + balls[i].name + " is in front of the camera");
      continue;
    }
    context.check(disc->x > 0 && disc->x < width && disc->y > 0 && disc->y < height,
                  device + ": " + balls[i].name + " is in the picture");
    const auto inside = pixelsIn(image, *disc, 0.6F);
    context.check(inside.size() > 40, device + ": " + balls[i].name + " covers pixels");
    context.check(!anyNan(inside), device + ": " + balls[i].name + " has no NaN");
    const auto clear = std::ranges::count_if(inside, isClear);
    context.check(clear == 0, device + ": " + balls[i].name +
                                  " is drawn where the hierarchy puts it (" +
                                  std::to_string(clear) + " of " + std::to_string(inside.size()) +
                                  " pixels are the clear colour)");
    spreads[i] = spread(inside);
    std::printf("%s: measure device=%s %s radius=%gpx light=%g dark=%g\n", test_name,
                device.c_str(), balls[i].name, static_cast<double>(disc->radius),
                static_cast<double>(spreads[i].first), static_cast<double>(spreads[i].second));
  }
  // 2. Textured against untextured: both checker balls (one mesh, two nodes) show the checker's two
  // levels; the untextured box face and the metal ball do not.
  for (std::size_t i = 0; i < 2; ++i) {
    context.check(spreads[i].second > 0.0F && spreads[i].first > 6.0F * spreads[i].second,
                  device + ": " + balls[i].name + " shows the checker, light " +
                      std::to_string(spreads[i].first) + " dark " +
                      std::to_string(spreads[i].second));
  }
  {
    // The front face of the box (z = 1.6), a small disc at its middle.
    const auto face = project(vp, {0.0F, 0.4F, 1.6F});
    if (!face) {
      context.check(false, device + ": the box face is in front of the camera");
    } else {
      const Disc patch{face->x, face->y, 10.0F};
      const auto pixels = pixelsIn(image, patch, 1.0F);
      const auto [light, dark] = spread(pixels);
      std::printf("%s: measure device=%s box face light=%g dark=%g\n", test_name, device.c_str(),
                  static_cast<double>(light), static_cast<double>(dark));
      context.check(dark > 0.0F && light < 1.3F * dark,
                    device + ": the untextured box face is flat, light " + std::to_string(light) +
                        " dark " + std::to_string(dark));
      context.check(std::ranges::count_if(pixels, isClear) == 0, device + ": the box is drawn");
    }
  }
  // The ground (double sided) is drawn where nothing else is.
  if (const auto g = project(vp, {2.5F, 0.0F, 2.5F})) {
    context.check(!isClear(at(image, g->x, g->y)), device + ": the double sided ground is drawn");
  }

  // 3. The alpha mask: half the cells of the texture are transparent (alpha 0), the other half
  // opaque green (unlit): about half of the quad is green, the rest shows the background.
  if (const auto rect = rectOf(vp, ge::demo::mask_center, ge::demo::mask_size)) {
    std::size_t green = 0;
    std::size_t clear = 0;
    std::size_t total = 0;
    const int y_begin = static_cast<int>(std::ceil(rect->y0 + (0.05F * rect->h())));
    const int y_end = static_cast<int>(std::floor(rect->y1 - (0.05F * rect->h())));
    const int x_begin = static_cast<int>(std::ceil(rect->x0 + (0.05F * rect->w())));
    const int x_end = static_cast<int>(std::floor(rect->x1 - (0.05F * rect->w())));
    for (int yi = y_begin; yi < y_end; ++yi) {
      for (int xi = x_begin; xi < x_end; ++xi) {
        const Rgba &p = at(image, static_cast<float>(xi), static_cast<float>(yi));
        ++total;
        if (isClear(p))
          ++clear;
        else if (p[1] > 0.15F && p[1] > 2.0F * p[0] && p[1] > 2.0F * p[2])
          ++green;
      }
    }
    const float green_fraction =
        static_cast<float>(green) / static_cast<float>(std::max<std::size_t>(total, 1));
    const float clear_fraction =
        static_cast<float>(clear) / static_cast<float>(std::max<std::size_t>(total, 1));
    std::printf("%s: measure device=%s mask rect=%gx%gpx green=%g clear=%g\n", test_name,
                device.c_str(), static_cast<double>(rect->w()), static_cast<double>(rect->h()),
                static_cast<double>(green_fraction), static_cast<double>(clear_fraction));
    context.check(total > 400, device + ": the mask quad covers pixels");
    context.check(green_fraction > 0.3F && green_fraction < 0.7F &&
                      green_fraction + clear_fraction > 0.9F,
                  device + ": the alpha mask discards the transparent cells (green " +
                      std::to_string(green_fraction) + ", background " +
                      std::to_string(clear_fraction) + ")");
  } else {
    context.check(false, device + ": the mask quad is in front of the camera");
  }

  // 4. Alpha blend, sorted: the near green pane (alpha 0.5) over the far red pane (alpha 0.5) over
  // the clear colour. The node list has the near pane FIRST, so file order would be wrong. With
  // c the clear colour: far alone (0.5+0.5cr, 0.5cg, 0.5cb), near alone (0.5cr, 0.5+0.5cg, 0.5cb),
  // both with the near one in front (0.25+0.25cr, 0.5+0.25cg, 0.25cb) (green over red: the far
  // one first).
  const auto far_rect = rectOf(vp, ge::demo::glass_far_center, ge::demo::glass_size);
  const auto near_rect = rectOf(vp, ge::demo::glass_near_center, ge::demo::glass_size);
  if (far_rect && near_rect) {
    const float cr = ge::clear_color[0];
    const float cg = ge::clear_color[1];
    const float cb = ge::clear_color[2];
    const float left = std::min(far_rect->x0, near_rect->x0);
    context.check(isClear(at(image, left - 8.0F, far_rect->cy())),
                  device + ": the background behind the panes is the clear colour");
    // Only the far pane: its left end, left of the near pane.
    const float far_only_x = far_rect->x0 + (0.08F * far_rect->w());
    const bool far_only_ok = far_only_x < near_rect->x0 - 2.0F;
    // Only the near pane: its right end, right of the far pane.
    const float near_only_x = near_rect->x1 - (0.08F * near_rect->w());
    const bool near_only_ok = near_only_x > far_rect->x1 + 2.0F;
    context.check(far_only_ok && near_only_ok, device + ": the panes overlap only partly");
    // Both: the middle of the overlap.
    const float both_x =
        0.5F * (std::max(far_rect->x0, near_rect->x0) + std::min(far_rect->x1, near_rect->x1));
    const float both_y =
        0.5F * (std::max(far_rect->y0, near_rect->y0) + std::min(far_rect->y1, near_rect->y1));
    const Rgba far_pixel = at(image, far_only_x, far_rect->cy());
    const Rgba near_pixel = at(image, near_only_x, near_rect->cy());
    const Rgba both_pixel = at(image, both_x, both_y);
    std::printf("%s: measure device=%s blend far=%s near=%s both=%s\n", test_name, device.c_str(),
                show(far_pixel).c_str(), show(near_pixel).c_str(), show(both_pixel).c_str());
    context.check(near(far_pixel, 0.5F + (0.5F * cr), 0.5F * cg, 0.5F * cb, 0.02F),
                  device + ": the far pane alone is red over the background, " + show(far_pixel));
    context.check(near(near_pixel, 0.5F * cr, 0.5F + (0.5F * cg), 0.5F * cb, 0.02F),
                  device + ": the near pane alone is green over the background, " +
                      show(near_pixel));
    context.check(near(both_pixel, 0.25F + (0.25F * cr), 0.5F + (0.25F * cg), 0.25F * cb, 0.02F),
                  device +
                      ": where they overlap the near (green) pane is blended over the far one, " +
                      show(both_pixel));
  } else {
    context.check(false, device + ": the glass panes are in front of the camera");
  }

  // 5. The draw order the scene chose: opaque, then mask, then blend, the far pane before the near.
  const auto &draws = scene.plan().draws;
  const auto position = [&](std::size_t node) -> std::size_t {
    const auto order = scene.drawOrder();
    for (std::size_t i = 0; i < order.size(); ++i)
      if (draws[order[i]].node == node)
        return i;
    return order.size();
  };
  const auto file_index = [&](std::size_t node) -> std::size_t {
    for (std::size_t i = 0; i < draws.size(); ++i)
      if (draws[i].node == node)
        return i;
    return draws.size();
  };
  context.check(file_index(ge::demo::glass_near) < file_index(ge::demo::glass_far),
                device + ": the near pane comes first in the file (the sort is what fixes it)");
  context.check(position(ge::demo::glass_far) < position(ge::demo::glass_near),
                device + ": the far pane is drawn before the near one");
  context.check(position(ge::demo::mask) < position(ge::demo::glass_far) &&
                    position(ge::demo::ground) < position(ge::demo::mask) &&
                    position(ge::demo::box) < position(ge::demo::mask),
                device + ": opaque, then mask, then blend");
  // Opaque front to back: the box (nearest) before the plain ball (farthest of the opaque ones).
  context.check(position(ge::demo::box) < position(ge::demo::plain_ball),
                device + ": opaque draws go front to back");
}

void checkCrafted(const Image &image, const ge::Scene &scene, const rendering::View &view,
                  const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  checkCorners(image, device);
  context.check(scene.plan().draws.size() == 2,
                device + ": the box and the mesh without TEXCOORD_0 are drawn");
  context.check(scene.pipelineCount() == 1, device + ": one pipeline");
  const auto centre = project(vp, {0.0F, 0.0F, 0.0F});
  if (!centre) {
    context.check(false, device + ": the box is in front of the camera");
  } else {
    const auto pixels = pixelsIn(image, Disc{centre->x, centre->y, 6.0F}, 1.0F);
    context.check(std::ranges::count_if(pixels, isClear) == 0 && !anyNan(pixels),
                  device + ": the drawn box is there");
    // The clearcoat material is shaded as a plain dielectric (the extension is ignored): the red
    // base colour (0.8, 0.2, 0.2) makes the face red, not grey.
    float r = 0.0F;
    float g = 0.0F;
    for (const Rgba &p : pixels) {
      r += p[0];
      g += p[1];
    }
    context.check(r > 1.5F * g,
                  device + ": the box is red (the base colour of the coated material)");
  }
  // The mesh without TEXCOORD_0 (zero UVs) is drawn at x = -2, red like the box.
  if (const auto uv = project(vp, {-2.0F, 0.0F, 0.0F})) {
    const auto pixels = pixelsIn(image, Disc{uv->x, uv->y, 6.0F}, 1.0F);
    float r = 0.0F;
    float g = 0.0F;
    for (const Rgba &p : pixels) {
      r += p[0];
      g += p[1];
    }
    context.check(!pixels.empty() && std::ranges::count_if(pixels, isClear) == 0 && r > 1.5F * g,
                  device + ": the mesh without TEXCOORD_0 is drawn (zero UVs)");
  }
  // The mesh without NORMAL (x = +2) is not drawn: its place is the clear colour (when in frame).
  if (const auto p = project(vp, {2.0F, 0.0F, 0.0F});
      p && p->x >= 0 && p->x < width && p->y >= 0 && p->y < height) {
    context.check(isClear(at(image, p->x, p->y)),
                  device + ": the mesh without NORMAL is not drawn");
  }
}

/// The mean colour of a small patch around the pixel of a world point.
std::optional<Rgba> patchMean(const Image &image, const Mat4 &vp, const std::array<float, 3> &point,
                              float radius) {
  const auto p = project(vp, {point[0], point[1], point[2]});
  if (!p)
    return std::nullopt;
  const auto pixels = pixelsIn(image, Disc{p->x, p->y, radius}, 1.0F);
  if (pixels.empty() || std::ranges::any_of(pixels, isClear) || anyNan(pixels))
    return std::nullopt;
  Rgba sum{};
  for (const Rgba &q : pixels)
    for (std::size_t k = 0; k < 4; ++k)
      sum[k] += q[k];
  const float n = static_cast<float>(pixels.size());
  return Rgba{sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n};
}

void checkOrm(const Image &image, const ge::Scene &scene, const rendering::View &view,
              const std::string &device, bool mixed) {
  const Mat4 vp = rendering::viewProjection(view);
  checkCorners(image, device);
  // One image for occlusion and metallic-roughness: ONE GPU texture (two with the sRGB colour).
  context.check(scene.textureUploadCount() == (mixed ? 2U : 1U),
                device + ": texture uploads " + std::to_string(scene.textureUploadCount()));
  // Both boxes differ by the occlusion only (R = 0 of the shared image: the ambient light is
  // occluded). If the occlusion slot were replaced by the white default texture, A and B would
  // match.
  const auto a = patchMean(image, vp, {-1.0F, 0.0F, 0.5F}, 8.0F);
  const auto b = patchMean(image, vp, {1.0F, 0.0F, 0.5F}, 8.0F);
  if (!a || !b) {
    context.check(false, device + ": both boxes are drawn");
    return;
  }
  const float brightness_a = brightness(*a);
  const float brightness_b = brightness(*b);
  std::printf("%s: measure device=%s orm mixed=%d occluded=%g unoccluded=%g\n", test_name,
              device.c_str(), mixed ? 1 : 0, static_cast<double>(brightness_a),
              static_cast<double>(brightness_b));
  context.check(brightness_a < 0.8F * brightness_b, device + ": the occlusion darkens box A (" +
                                                        std::to_string(brightness_a) + " against " +
                                                        std::to_string(brightness_b) + ")");
}

void checkMirrored(const Image &image, const ge::Scene &scene, const rendering::View &view,
                   const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  checkCorners(image, device);
  // Single and double sided, mirrored and not: four pipelines (variant x front face).
  context.check(scene.pipelineCount() == 4,
                device + ": mirrored model pipelines " + std::to_string(scene.pipelineCount()));
  std::size_t mirrored_draws = 0;
  for (const ge::Draw &draw : scene.plan().draws)
    mirrored_draws += draw.mirrored ? 1U : 0U;
  context.check(mirrored_draws == 2, device + ": two mirrored draws");
  // A mirrored node and a plain node put the same box in the world (a box is symmetric under the
  // mirror), so they must look alike: the same colours within a tolerance for the place (the view
  // direction differs a little). A wrong winding culls the wrong faces (single sided) and a wrong
  // front face flips the normals of a double sided material: both change the colours a lot.
  const std::array<std::pair<std::size_t, std::size_t>, 2> pairs{
      std::pair<std::size_t, std::size_t>{ge::mirrored::single_plain,
                                          ge::mirrored::single_mirrored},
      {ge::mirrored::double_plain, ge::mirrored::double_mirrored}};
  for (const auto &[plain, mirror] : pairs) {
    // The middle of the face that looks towards +Z (turned 30 degrees about Y: its centre is
    // 0.5 along (sin 30, 0, cos 30) from the box centre), where the colour is uniform.
    const auto face = [](const std::array<float, 3> &c) {
      return std::array<float, 3>{c[0] + 0.25F, c[1], c[2] + 0.4330127F};
    };
    const auto p = patchMean(image, vp, face(ge::mirrored::centers[plain]), 8.0F);
    const auto m = patchMean(image, vp, face(ge::mirrored::centers[mirror]), 8.0F);
    if (!p || !m) {
      context.check(false, device + ": both boxes of a pair are drawn");
      continue;
    }
    std::printf("%s: measure device=%s mirrored plain=%s mirrored=%s\n", test_name, device.c_str(),
                show(*p).c_str(), show(*m).c_str());
    for (std::size_t k = 0; k < 3; ++k) {
      context.check(std::abs((*p)[k] - (*m)[k]) <= 0.1F * std::max((*p)[k], 0.05F),
                    device + ": the mirrored box looks like the plain one, channel " +
                        std::to_string(k) + " " + show(*p) + " against " + show(*m));
    }
  }
}

void checkMirroredNormal(const Image &image, const ge::Scene &scene, const rendering::View &view,
                         const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  checkCorners(image, device);
  // Single sided, mirrored and not: two pipelines (front face) for each of the two variants.
  context.check(scene.pipelineCount() == 4, device + ": mirrored normal map pipelines " +
                                                std::to_string(scene.pipelineCount()));
  // The normal map tilts along Y only, so a quad and its mirror image (a quad with scale
  // (-1, 1, 1)) must shade alike, with a vertex tangent and with the derivative frame. The
  // bitangent used to be inverted on the mirrored node with a tangent: the tilt then went the other
  // way and the light, which travels down, found a different normal.
  const std::array<std::pair<std::size_t, std::size_t>, 2> pairs{
      std::pair<std::size_t, std::size_t>{ge::mirrored_normal::tangent_plain,
                                          ge::mirrored_normal::tangent_mirrored},
      {ge::mirrored_normal::derived_plain, ge::mirrored_normal::derived_mirrored}};
  for (const auto &[plain, mirror] : pairs) {
    const auto p = patchMean(image, vp, ge::mirrored_normal::centers[plain], 8.0F);
    const auto m = patchMean(image, vp, ge::mirrored_normal::centers[mirror], 8.0F);
    if (!p || !m) {
      context.check(false, device + ": both quads of a pair are drawn");
      continue;
    }
    std::printf("%s: measure device=%s mirrored normal map %s plain=%s mirrored=%s\n", test_name,
                device.c_str(), plain == ge::mirrored_normal::tangent_plain ? "tangent" : "derived",
                show(*p).c_str(), show(*m).c_str());
    for (std::size_t k = 0; k < 3; ++k) {
      context.check(std::abs((*p)[k] - (*m)[k]) <= 0.1F * std::max((*p)[k], 0.05F),
                    device + ": the mirrored normal mapped quad looks like the plain one (" +
                        (plain == ge::mirrored_normal::tangent_plain ? "tangent" : "derived") +
                        "), channel " + std::to_string(k) + " " + show(*p) + " against " +
                        show(*m));
    }
  }
}

/// Makes the scene of `glb`, draws one frame and runs `check` on the picture.
template <class Check>
gpu_loop::DeviceOutcome drawModel(Rig &rig, const ge::Bytes &glb, const char *name,
                                  const terreate::asset::IblData &data, Check &&check,
                                  const std::function<bool(const ge::Plan &)> &plan_ok) {
  auto loaded = ge::decode(glb, name);
  if (!context.succeeded(loaded, std::string("decode ") + name))
    return gpu_loop::DeviceOutcome::failed;
  auto plan = ge::prepare(std::move(*loaded));
  if (!context.succeeded(plan, std::string("prepare ") + name))
    return gpu_loop::DeviceOutcome::failed;
  if (!plan_ok(*plan))
    return gpu_loop::DeviceOutcome::failed;
  const auto &limits = rig.gpu.candidate.capabilities().properties.limits;
  ge::SceneOptions options;
  options.uniform_offset_alignment =
      static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment);
  options.max_push_constants_size = limits.maxPushConstantsSize;
  rig.scene.reset();
  auto scene = ge::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, target_format,
                                 rig.depth_format, 1, options, data, std::move(*plan));
  if (!context.succeeded(scene, std::string("Scene::create ") + name))
    return gpu_loop::DeviceOutcome::failed;
  rig.scene.emplace(std::move(*scene));
  std::printf("%s: device=%s model=%s draws=%zu pipelines=%zu\n", test_name,
              rig.gpu.device_name.c_str(), name, rig.scene->plan().draws.size(),
              rig.scene->pipelineCount());
  for (const std::string &note : rig.scene->notes())
    context.check(false, std::string("the GPU stage went without: ") + note);
  const auto view = rig.scene->view(static_cast<float>(width) / static_cast<float>(height));
  if (!context.succeeded(view, "the camera"))
    return gpu_loop::DeviceOutcome::failed;
  if (const auto image = renderFrame(rig, *view)) {
    check(*image, *rig.scene, *view, rig.gpu.device_name);
    if (const char *dump = std::getenv("TERREATE_GLTF_DUMP")) {
      std::vector<std::uint8_t> rgba;
      for (const Rgba &p : image->pixels) {
        for (std::size_t k = 0; k < 3; ++k) {
          const float c = std::clamp(p[k], 0.0F, 1.0F);
          const float s =
              c <= 0.0031308F ? 12.92F * c : (1.055F * std::pow(c, 1.0F / 2.4F)) - 0.055F;
          rgba.push_back(static_cast<std::uint8_t>(std::lround(s * 255.0F)));
        }
        rgba.push_back(255);
      }
      const ge::Bytes png = ge::encodePng(rgba, width, height);
      std::ofstream(std::string(dump) + "-" + name + ".png", std::ios::binary)
          .write(reinterpret_cast<const char *>(png.data()),
                 static_cast<std::streamsize>(png.size()));
    }
  }
  return gpu_loop::DeviceOutcome::passed;
}

/// Makes the scene of the generated model for `rig` (the part of `drawModel` before the picture).
bool makeDemoScene(Rig &rig, const terreate::asset::IblData &data) {
  auto loaded = ge::decode(ge::demoGlb(), "demo");
  if (!context.succeeded(loaded, "decode demo"))
    return false;
  auto plan = ge::prepare(std::move(*loaded));
  if (!context.succeeded(plan, "prepare demo"))
    return false;
  const auto &limits = rig.gpu.candidate.capabilities().properties.limits;
  ge::SceneOptions options;
  options.uniform_offset_alignment =
      static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment);
  options.max_push_constants_size = limits.maxPushConstantsSize;
  rig.scene.reset();
  auto scene = ge::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, target_format,
                                 rig.depth_format, 1, options, data, std::move(*plan));
  if (!context.succeeded(scene, "Scene::create demo"))
    return false;
  rig.scene.emplace(std::move(*scene));
  return true;
}

std::size_t differingPixels(const Image &a, const Image &b) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < a.pixels.size(); ++i)
    if (a.pixels[i] != b.pixels[i])
      ++count;
  return count;
}

bool contains(std::span<const std::uint32_t> draws, const ge::Plan &plan, std::size_t node) {
  return std::ranges::any_of(draws, [&](std::uint32_t i) { return plan.draws[i].node == node; });
}

/// Frustum culling and picking in the GPU scene (#326, #327, #328): a camera that sees only part of
/// the scene (`--zoom 6`) culls ball_a and the mask quad; their draws are NOT in the recorded draw
/// list, and the picture is bit for bit the one of the same camera with culling off (every draw
/// recorded): the culled draws were entirely outside the frustum. A pick then tints the draw it
/// found, which changes pixels inside that draw's bounds only.
gpu_loop::DeviceOutcome exerciseCulling(Rig &rig, const terreate::asset::IblData &data) {
  if (!makeDemoScene(rig, data))
    return gpu_loop::DeviceOutcome::failed;
  if (!rig.scene)
    return gpu_loop::DeviceOutcome::failed;
  ge::Scene &scene = *rig.scene;
  const float aspect = static_cast<float>(width) / static_cast<float>(height);
  const auto zoomed = scene.view(aspect, {0.0F, 0.0F, 6.0F});
  const auto whole = scene.view(aspect);
  if (!context.succeeded(zoomed, "the zoomed camera") || !context.succeeded(whole, "the camera"))
    return gpu_loop::DeviceOutcome::failed;
  const ge::Plan &plan = scene.plan();
  const std::string device = rig.gpu.device_name;

  // Culling on (the default).
  scene.setCulling(true);
  const auto culled = renderFrame(rig, *zoomed);
  if (!culled)
    return gpu_loop::DeviceOutcome::failed;
  const std::vector<std::uint32_t> culled_order(scene.drawOrder().begin(), scene.drawOrder().end());
  const auto culled_stats = scene.cullStats();
  // Culling off: every draw is recorded.
  scene.setCulling(false);
  const auto full = renderFrame(rig, *zoomed);
  if (!full)
    return gpu_loop::DeviceOutcome::failed;
  const std::vector<std::uint32_t> full_order(scene.drawOrder().begin(), scene.drawOrder().end());
  const auto full_stats = scene.cullStats();

  context.check(culled_stats.draws == 8 && culled_stats.visible == 6 && culled_stats.culled == 2,
                device + ": --zoom 6 keeps 6 of 8 draws (visible " +
                    std::to_string(culled_stats.visible) + ", culled " +
                    std::to_string(culled_stats.culled) + ")");
  context.check(culled_order.size() == 6 && !contains(culled_order, plan, ge::demo::ball_a) &&
                    !contains(culled_order, plan, ge::demo::mask),
                device + ": the culled draws (ball_a, mask) are not in the recorded draw list");
  for (const std::size_t node : {ge::demo::ball_b, ge::demo::plain_ball, ge::demo::box,
                                 ge::demo::ground, ge::demo::glass_near, ge::demo::glass_far})
    context.check(contains(culled_order, plan, node),
                  device + ": the visible draw of node " + std::to_string(node) + " is recorded");
  context.check(full_order.size() == 8 && full_stats.visible == 8 && full_stats.culled == 0,
                device + ": with culling off all 8 draws are recorded");
  // The visible draws keep their relative order (the same sorting of the same depths).
  std::vector<std::uint32_t> full_without_culled;
  for (const std::uint32_t i : full_order)
    if (plan.draws[i].node != ge::demo::ball_a && plan.draws[i].node != ge::demo::mask)
      full_without_culled.push_back(i);
  context.check(full_without_culled == culled_order,
                device + ": culling does not reorder the draws that remain");

  const std::size_t different = differingPixels(*culled, *full);
  std::printf("%s: measure device=%s cull on=%zu draws off=%zu draws, differing pixels %zu\n",
              test_name, device.c_str(), culled_order.size(), full_order.size(), different);
  context.check(different == 0, device + ": the culled picture is identical to the full one (" +
                                    std::to_string(different) + " pixels differ)");
  const auto some_geometry =
      std::ranges::count_if(culled->pixels, [](const Rgba &p) { return !isClear(p); });
  context.check(some_geometry > 20000, device + ": the zoomed picture shows the scene (" +
                                           std::to_string(some_geometry) + " pixels)");

  // The whole-model camera culls nothing and so cannot change the picture either.
  scene.setCulling(true);
  const auto whole_on = renderFrame(rig, *whole);
  const auto whole_stats = scene.cullStats();
  scene.setCulling(false);
  const auto whole_off = renderFrame(rig, *whole);
  if (!whole_on || !whole_off)
    return gpu_loop::DeviceOutcome::failed;
  context.check(whole_stats.culled == 0 && differingPixels(*whole_on, *whole_off) == 0,
                device + ": the camera that frames the model culls nothing and draws the same");

  // The pick: the pixel through the box's centre finds the box, tints it, and only pixels inside
  // the box's bounds change.
  scene.setCulling(true);
  const Mat4 vp = rendering::viewProjection(*zoomed);
  const auto centre = project(vp, {0.0F, 0.4F, 1.0F});
  if (!centre) {
    context.check(false, device + ": the box centre is in front of the camera");
    return gpu_loop::DeviceOutcome::failed;
  }
  const auto picked =
      scene.pick(*zoomed, {0.0F, 0.0F, static_cast<float>(width), static_cast<float>(height)},
                 {centre->x, centre->y});
  if (!context.succeeded(picked, "pick"))
    return gpu_loop::DeviceOutcome::failed;
  if (!*picked) {
    context.check(false, device + ": the pixel through the box's centre picks something");
    return gpu_loop::DeviceOutcome::failed;
  }
  const std::size_t picked_draw = (*picked)->draw;
  if (!context.check(plan.draws[picked_draw].node == ge::demo::box,
                     device + ": the pixel through the box's centre picks the box"))
    return gpu_loop::DeviceOutcome::failed;
  scene.setHighlight(picked_draw);
  const auto tinted = renderFrame(rig, *zoomed);
  scene.setHighlight(std::nullopt);
  if (!tinted)
    return gpu_loop::DeviceOutcome::failed;
  // How many pixels of `image` differ from the untinted picture, inside and outside the screen
  // bounds of the box of draw `draw` (the world box projected, one pixel of margin).
  const auto changedAround = [&](const Image &image, std::size_t draw) {
    const terreate::geometry::Aabb &box = plan.draws[draw].world_bounds;
    float min_x = 1e9F, min_y = 1e9F, max_x = -1e9F, max_y = -1e9F;
    for (int corner = 0; corner < 8; ++corner) {
      const auto px = project(vp, {(corner & 1) != 0 ? box.max[0] : box.min[0],
                                   (corner & 2) != 0 ? box.max[1] : box.min[1],
                                   (corner & 4) != 0 ? box.max[2] : box.min[2]});
      if (!px)
        continue;
      min_x = std::min(min_x, px->x);
      max_x = std::max(max_x, px->x);
      min_y = std::min(min_y, px->y);
      max_y = std::max(max_y, px->y);
    }
    std::pair<std::size_t, std::size_t> counts{0, 0}; // inside, outside
    for (std::uint32_t y = 0; y < height; ++y)
      for (std::uint32_t x = 0; x < width; ++x) {
        if (culled->at(x, y) == image.at(x, y))
          continue;
        const bool in_box =
            static_cast<float>(x) + 1.0F >= min_x && static_cast<float>(x) <= max_x + 1.0F &&
            static_cast<float>(y) + 1.0F >= min_y && static_cast<float>(y) <= max_y + 1.0F;
        (in_box ? counts.first : counts.second) += 1;
      }
    return counts;
  };
  const auto [inside, outside] = changedAround(*tinted, picked_draw);
  std::printf(
      "%s: measure device=%s highlight changed %zu pixels inside the box bounds, %zu outside\n",
      test_name, device.c_str(), inside, outside);
  context.check(inside > 500 && outside == 0,
                device + ": the highlight tints the picked box and nothing else");

  // A second pick moves the highlight: plain_ball is tinted, the box is not any more (the pixels
  // that differ from the untinted picture are all inside plain_ball's bounds); clearing it gives
  // the untinted picture again, bit for bit.
  std::size_t second_draw = plan.draws.size();
  for (std::size_t i = 0; i < plan.draws.size(); ++i)
    if (plan.draws[i].node == ge::demo::plain_ball)
      second_draw = i;
  if (!context.check(second_draw < plan.draws.size(), device + ": plain_ball is a draw"))
    return gpu_loop::DeviceOutcome::failed;
  scene.setHighlight(second_draw);
  const auto moved = renderFrame(rig, *zoomed);
  scene.setHighlight(std::nullopt);
  const auto cleared = renderFrame(rig, *zoomed);
  if (!moved || !cleared)
    return gpu_loop::DeviceOutcome::failed;
  const auto [second_inside, second_outside] = changedAround(*moved, second_draw);
  context.check(second_inside > 200 && second_outside == 0,
                device + ": the moved highlight tints plain_ball only (" +
                    std::to_string(second_inside) + " inside, " + std::to_string(second_outside) +
                    " outside)");
  context.check(differingPixels(*moved, *tinted) > 0, device + ": the highlight moved");
  context.check(differingPixels(*cleared, *culled) == 0,
                device + ": clearing the highlight gives the untinted picture");
  return gpu_loop::DeviceOutcome::passed;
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
  if (const auto support = pbr_example::checkIblDeviceSupport(run.instance, run.candidate, data);
      !support) {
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

  // The generated model, then the crafted one (the reporting and the refusing, drawn).
  const auto demo_outcome = drawModel(
      rig, ge::demoGlb(), "demo", data,
      [](const Image &image, const ge::Scene &scene, const rendering::View &view,
         const std::string &device) { checkDemo(image, scene, view, device); },
      [](const ge::Plan &p) {
        return context.check(p.report.problemCount() == 0 && p.draws.size() == ge::demo::draw_count,
                             "the generated model reports nothing and draws 8 primitives");
      });
  if (demo_outcome != gpu_loop::DeviceOutcome::passed)
    return demo_outcome;
  const auto crafted_outcome = drawModel(
      rig, ge::craftedGlb(), "crafted", data,
      [](const Image &image, const ge::Scene &scene, const rendering::View &view,
         const std::string &device) { checkCrafted(image, scene, view, device); },
      [](const ge::Plan &p) {
        return context.check(
            !p.report.unsupported.empty() && !p.report.ignored.empty() &&
                p.report.refused.size() == 2 && p.draws.size() == 2,
            "the crafted model reports unsupported, ignored, a refusal and zero UVs");
      });
  if (crafted_outcome != gpu_loop::DeviceOutcome::passed)
    return crafted_outcome;
  for (const bool mixed : {false, true}) {
    const auto orm_outcome = drawModel(
        rig, ge::ormGlb(mixed), mixed ? "orm_mixed" : "orm", data,
        [mixed](const Image &image, const ge::Scene &scene, const rendering::View &view,
                const std::string &device) { checkOrm(image, scene, view, device, mixed); },
        [](const ge::Plan &) { return true; });
    if (orm_outcome != gpu_loop::DeviceOutcome::passed)
      return orm_outcome;
  }
  const auto mirrored_outcome = drawModel(
      rig, ge::mirroredGlb(), "mirrored", data,
      [](const Image &image, const ge::Scene &scene, const rendering::View &view,
         const std::string &device) { checkMirrored(image, scene, view, device); },
      [](const ge::Plan &p) {
        return context.check(p.report.problemCount() == 0 && p.draws.size() == 4,
                             "the mirrored model draws four boxes and reports nothing");
      });
  if (mirrored_outcome != gpu_loop::DeviceOutcome::passed)
    return mirrored_outcome;
  const auto mirrored_normal_outcome = drawModel(
      rig, ge::mirroredNormalMapGlb(), "mirrored_normal", data,
      [](const Image &image, const ge::Scene &scene, const rendering::View &view,
         const std::string &device) { checkMirroredNormal(image, scene, view, device); },
      [](const ge::Plan &p) {
        return context.check(p.report.problemCount() == 0 && p.draws.size() == 4,
                             "the mirrored normal map model draws four quads and reports nothing");
      });
  if (mirrored_normal_outcome != gpu_loop::DeviceOutcome::passed)
    return mirrored_normal_outcome;
  const auto culling_outcome = exerciseCulling(rig, data);
  if (culling_outcome != gpu_loop::DeviceOutcome::passed)
    return culling_outcome;
  rig.scene.reset();
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() try {
  // The environment is built once, on the CPU, and uploaded on every device.
  const auto environment = pbr_example::environment();
  if (!environment) {
    std::fprintf(stderr, "%s: assertion=FAIL: the environment: %s\n", test_name,
                 environment.error().code().message().c_str());
    return EXIT_FAILURE;
  }
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "gltf_scene", "terreate-example-gltf-scene"},
      [&](gpu_loop::DeviceRun &run) { return exercise(run, *environment); });
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
} catch (...) {
  std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped main\n", test_name);
  return EXIT_FAILURE;
}
