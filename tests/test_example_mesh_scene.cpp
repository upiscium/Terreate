// The GPU half of examples/mesh without a window: the SAME scene code the example runs
// (examples/mesh/mesh_scene.hpp) drawn into a 320 x 240 R8G8B8A8_UNORM image with a depth buffer on
// every usable device and read back. The example itself needs a window system and is SKIPped in the
// gate (example.mesh); this test is what exercises its meshes, its pipelines, its frame uniforms
// and its draw recording where there is none. What it cannot cover is the window path: the
// Swapchain, the resize, the presentation, the per-frame fences of the loop.
//
// Checked, per device, from numbers the scene states (examples/mesh/mesh_scene.hpp), with the
// pixel of each point found by projecting it on the CPU with the same View:
//   - the corner is the clear colour (no item covers it);
//   - the UNLIT sphere's centre is exactly its base colour (no light, no vertex colour);
//   - every front-facing face of the LAMBERT box is the colour that meshLambertColor (the CPU twin
//     of the shader) gives for that face's world-space normal: the box turns, so the faces have
//     different normals, and the unit light direction, colour, intensity and the ambient colour of
//     the frame uniforms are all in the number;
//   - the lambert ground (a different normal again) is the colour of its normal, and the BOX is not
//     overwritten by the ground, which is drawn after it: the depth test works;
//   - the alpha-blended quad is the straight-alpha blend of its colour over the lit ground behind
//     it (the depth write of the blended pass is checked on the description, not by a pixel);
//   - the vertex-colour quad: each corner is dominated by its own vertex colour.
// The validation layer must be available and stay silent (tests/gpu_device_loop.hpp).
#include <terreate/geometry/matrix.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>

#include "gpu_device_loop.hpp"
#include "mesh_scene.hpp"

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
#include <string>
#include <utility>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace me = mesh_example;
namespace rendering = terreate::rendering;

const char *test_name = "example.mesh_scene";

constexpr std::uint32_t width = 320;
constexpr std::uint32_t height = 240;
constexpr vk::Format target_format = vk::Format::eR8G8B8A8Unorm;
constexpr std::uint64_t wait_ns = 10'000'000'000;
/// One 8-bit step is 1/255 of the range; the GPU rounds the float result and the CPU twin rounds
/// differently in the last bit at worst, so two steps cover both.
constexpr float tolerance = 2.5F;

using Rgba8 = std::array<std::uint8_t, 4>;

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

struct Image {
  std::vector<Rgba8> pixels = std::vector<Rgba8>(std::size_t{width} * height);
  [[nodiscard]] Rgba8 at(std::uint32_t x, std::uint32_t y) const {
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
  std::unique_ptr<me::Scene> scene{};
  std::uint64_t serial = 0;
  int identity = 0;
};

const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
const vk::ImageSubresourceRange depth_range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

bool initRig(Rig &rig) {
  auto &gpu = rig.gpu;
  // The depth format is the application's policy, asked of the device (as examples/textured_quad).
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

/// Records one frame of the example's scene into the target and the copy to the readback batch.
bool recordFrame(Rig &rig, const graphics::CommandBuffer &command,
                 const graphics::PreparedReadbackBatch &readback) {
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
  const vk::ClearValue clear{vk::ClearColorValue{me::clear_color}};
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
  const bool drawn = set && context.succeeded(rig.scene->recordDraws(device, command, *scope, 0),
                                              "Scene::recordDraws");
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
  return context.succeeded(graphics::recordReadbackBatch(device, command, readback),
                           "recordReadbackBatch");
}

/// One frame of the example's per-frame flow: write the frame uniforms, record, submit with a fence
/// of the frame's own, wait, read back.
std::optional<Image> renderFrame(Rig &rig, const rendering::View &view) {
  auto &device = rig.gpu.device;
  if (!context.succeeded(rig.scene->updateFrame(0, view), "Scene::updateFrame"))
    return std::nullopt;
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = VkExtent3D{width, height, 1};
  const std::array<graphics::ImageReadbackItem, 1> reads{
      {{&*rig.target, vk::ImageLayout::eTransferSrcOptimal, region}}};
  auto readback = graphics::prepareReadbackBatch(
      rig.gpu.allocator, graphics::ReadbackBatchDescription{.images = reads});
  if (!context.succeeded(readback, "prepareReadbackBatch"))
    return std::nullopt;
  auto command = rig.command_pool->allocatePrimary();
  if (!context.succeeded(command, "allocate a command buffer") ||
      !context.succeeded(command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
                         "begin the command buffer"))
    return std::nullopt;
  if (!recordFrame(rig, *command, *readback) ||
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
  const std::array<graphics::SubmissionReceipt, 1> uses{*receipt};
  auto copied = graphics::tryCopyCompletedReadbackBatch(device, *readback, uses);
  if (!context.succeeded(copied, "tryCopyCompletedReadbackBatch") || copied->images().size() != 1)
    return std::nullopt;
  const auto pitch = copied->images()[0].row_pitch_bytes;
  Image image;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      std::memcpy(image.pixels[(std::size_t{y} * width) + x].data(),
                  copied->imageDataFor(0).data() + (std::size_t{y} * pitch) + (std::size_t{x} * 4),
                  4);
    }
  }
  return image;
}

// ---- Looking at the picture -----------------------------------------------------------------

using Vec3 = terreate::geometry::Vec3;
using Mat4 = terreate::geometry::Mat4;

struct Pixel {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
};

/// The pixel a world-space point lands on: the clip coordinates of `view_projection` (Vulkan: y
/// down, the pixel row 0 at the top), or nothing when the point is not in front of the camera or
/// outside the image.
std::optional<Pixel> project(const Mat4 &view_projection, const Vec3 &point) {
  std::array<float, 4> clip{};
  const std::array<float, 4> p{point[0], point[1], point[2], 1.0F};
  for (std::size_t row = 0; row < 4; ++row) {
    for (std::size_t column = 0; column < 4; ++column)
      clip[row] += view_projection[(column * 4) + row] * p[column];
  }
  if (!(clip[3] > 0.0F))
    return std::nullopt;
  const float x = (clip[0] / clip[3] * 0.5F + 0.5F) * static_cast<float>(width);
  const float y = (clip[1] / clip[3] * 0.5F + 0.5F) * static_cast<float>(height);
  if (x < 0.0F || y < 0.0F || x >= static_cast<float>(width) || y >= static_cast<float>(height))
    return std::nullopt;
  return Pixel{static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)};
}

std::string show(const Rgba8 &p) {
  return "(" + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]) +
         "," + std::to_string(p[3]) + ")";
}

std::array<float, 4> scaled(const std::array<float, 4> &color) {
  return {color[0] * 255.0F, color[1] * 255.0F, color[2] * 255.0F, color[3] * 255.0F};
}

bool near(const Rgba8 &a, const std::array<float, 4> &expected_255, float tol = tolerance) {
  for (std::size_t c = 0; c < 4; ++c) {
    if (std::fabs(static_cast<float>(a[c]) - expected_255[c]) > tol)
      return false;
  }
  return true;
}

std::string show(const std::array<float, 4> &p) {
  return "(" + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]) +
         "," + std::to_string(p[3]) + ")";
}

/// Checks the pixel of `point` against `expected` (linear 0..1) with `what` in the message.
void expectAt(const Image &image, const Mat4 &view_projection, const Vec3 &point,
              const std::array<float, 4> &expected, const std::string &what) {
  const auto pixel = project(view_projection, point);
  if (!pixel) {
    context.check(false, what + ": the point is not on the image");
    return;
  }
  const Rgba8 got = image.at(pixel->x, pixel->y);
  context.check(near(got, scaled(expected)), what + ": pixel (" + std::to_string(pixel->x) + "," +
                                                 std::to_string(pixel->y) + ") is " + show(got) +
                                                 ", expected " + show(scaled(expected)));
}

Vec3 normalized(const Vec3 &v) {
  const float length = std::sqrt((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
  return {v[0] / length, v[1] / length, v[2] / length};
}

/// The world-space unit normal of a model-space direction under `transform` (the shader's
/// normalize(N * n) with N the normal matrix).
Vec3 worldNormal(const rendering::Transform &transform, const Vec3 &local) {
  const auto normal_matrix = rendering::normalMatrix(rendering::toMatrix(transform));
  context.succeeded(normal_matrix, "normalMatrix");
  if (!normal_matrix)
    return local;
  return normalized(rendering::transformVector(*normal_matrix, local));
}

const me::Item &itemOf(const me::Scene &scene, me::Shape shape) {
  for (const me::Item &item : scene.items()) {
    if (item.shape == shape)
      return item;
  }
  std::fprintf(stderr, "%s: the scene has no item of that shape\n", test_name);
  std::_Exit(EXIT_FAILURE);
}

std::array<float, 4> multiplied(const std::array<float, 4> &a, const std::array<float, 4> &b) {
  return {a[0] * b[0], a[1] * b[1], a[2] * b[2], a[3] * b[3]};
}

/// The CPU twin of the lambert shader, through the library's own function.
std::array<float, 4> rg_lambert(const me::rg::MeshFrameUniforms &frame,
                                const std::array<float, 4> &base, const Vec3 &unit_normal) {
  return me::rg::meshLambertColor(frame, base, unit_normal);
}

// ---- The checks -----------------------------------------------------------------------------

void checkPicture(const Image &image, const me::Scene &scene, const rendering::View &view,
                  const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  const auto uniforms = me::Scene::frameUniforms(view);
  if (!context.succeeded(uniforms, "frameUniforms"))
    return;

  // The corner: no item covers it.
  context.check(near(image.at(0, 0), scaled(me::clear_color)),
                device + ": the corner is the clear colour, got " + show(image.at(0, 0)));

  // The unlit sphere: its base colour, whatever the light.
  const me::Item &sphere = itemOf(scene, me::Shape::sphere);
  expectAt(image, vp, sphere.transform.translation, sphere.base_color, device + ": unlit sphere");

  // The lambert box: every face that looks at the camera has its own normal and so its own shade.
  const me::Item &box = itemOf(scene, me::Shape::box);
  const std::array<Vec3, 6> face_normals{
      {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
  const auto model = rendering::toMatrix(box.transform);
  std::size_t visible = 0;
  std::vector<float> shades;
  for (const Vec3 &local : face_normals) {
    const Vec3 normal = worldNormal(box.transform, local);
    // The centre of the face is half the box (an edge of 1) along the local normal.
    const Vec3 centre = terreate::geometry::transformPoint(
        model, {local[0] * 0.5F, local[1] * 0.5F, local[2] * 0.5F});
    const Vec3 to_eye{me::camera_eye[0] - centre[0], me::camera_eye[1] - centre[1],
                      me::camera_eye[2] - centre[2]};
    const float facing =
        (normal[0] * to_eye[0]) + (normal[1] * to_eye[1]) + (normal[2] * to_eye[2]);
    if (facing <= 0.2F)
      continue; // a back face, or one seen at too grazing an angle to pick a pixel safely
    ++visible;
    const auto expected = rg_lambert(*uniforms, box.base_color, normal);
    shades.push_back(expected[0]);
    expectAt(image, vp, centre, expected,
             device + ": lambert box face " + std::to_string(local[0]) + "," +
                 std::to_string(local[1]) + "," + std::to_string(local[2]));
  }
  context.check(visible >= 2, device + ": at least two faces of the box face the camera");
  // The faces are different shades: the light is in the number, not only the ambient term.
  if (shades.size() >= 2) {
    const auto [low, high] = std::minmax_element(shades.begin(), shades.end());
    context.check(*high - *low > 0.05F, device + ": the box's faces are lit differently");
  }

  // The lambert ground, drawn AFTER the box: seen in front of it, and the box not overwritten
  // above.
  const me::Item &ground = itemOf(scene, me::Shape::plane);
  const Vec3 ground_normal = worldNormal(ground.transform, {0.0F, 1.0F, 0.0F});
  const auto ground_color = rg_lambert(*uniforms, ground.base_color, ground_normal);
  expectAt(image, vp, {0.9F, ground.transform.translation[1], 1.0F}, ground_color,
           device + ": lambert ground");

  // The alpha-blended quad over the ground behind it: src * a + dst * (1 - a), alpha 1.
  const me::Item &quad = itemOf(scene, me::Shape::quad);
  const float alpha = quad.base_color[3];
  std::array<float, 4> blended{};
  for (std::size_t c = 0; c < 3; ++c)
    blended[c] = (quad.base_color[c] * alpha) + (ground_color[c] * (1.0F - alpha));
  blended[3] = alpha + (1.0F * (1.0F - alpha));
  expectAt(image, vp, quad.transform.translation, blended, device + ": alpha-blended quad");

  // The vertex-colour quad: a point close to each corner is dominated by that vertex's colour.
  const me::Item &coloured = itemOf(scene, me::Shape::colored_quad);
  const std::array<Vec3, 4> corners{
      {{-0.4F, 0.3F, 0.0F}, {0.4F, 0.3F, 0.0F}, {-0.4F, -0.3F, 0.0F}, {0.4F, -0.3F, 0.0F}}};
  const Vec3 centroid{0.0F, 0.0F, 0.0F};
  for (std::size_t i = 0; i < corners.size(); ++i) {
    const Vec3 near_vertex{(corners[i][0] * 0.85F) + (centroid[0] * 0.15F),
                           (corners[i][1] * 0.85F) + (centroid[1] * 0.15F), 0.0F};
    const Vec3 world =
        terreate::geometry::transformPoint(rendering::toMatrix(coloured.transform), near_vertex);
    const auto pixel = project(vp, world);
    if (!pixel) {
      context.check(false, device + ": quad corner is on the image");
      continue;
    }
    const Rgba8 got = image.at(pixel->x, pixel->y);
    const auto &color = me::corner_colors[i];
    bool dominated = true;
    for (std::size_t c = 0; c < 3; ++c) {
      const float want = multiplied(color, coloured.base_color)[c];
      dominated = dominated && (want > 0.5F ? got[c] >= 170 : got[c] <= 70);
    }
    context.check(dominated, device + ": quad vertex " + std::to_string(i) +
                                 " is dominated by its colour, got " + show(got));
  }
}

// ---- The device -----------------------------------------------------------------------------

/// The scene drawn with `options` at t = 0 and t = 2, each checked against the numbers computed on
/// the CPU; returns the image of t = 0 so that the placements can be compared with each other.
std::optional<Image> sceneCase(Rig &rig, const me::SceneOptions &options,
                               const std::string &label) {
  auto scene = me::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, target_format,
                                 rig.depth_format, 1, options);
  if (!context.succeeded(scene, "Scene::create " + label))
    return std::nullopt;
  rig.scene = std::make_unique<me::Scene>(std::move(*scene));
  rig.scene->setTime(0.0F);
  const auto view = me::sceneView(static_cast<float>(width) / static_cast<float>(height));
  if (!context.succeeded(view, "sceneView"))
    return std::nullopt;
  const std::string device = rig.gpu.device_name + " [" + label + "]";
  auto image = renderFrame(rig, *view);
  if (image)
    checkPicture(*image, *rig.scene, *view, device);
  // A later time turns the box: the same flow, the faces change shade, and the checks hold again.
  rig.scene->setTime(2.0F);
  const auto later = renderFrame(rig, *view);
  if (later)
    checkPicture(*later, *rig.scene, *view, device + " (t=2)");
  rig.scene.reset();
  return image;
}

/// The largest difference of one channel of one pixel between two images.
int maxDifference(const Image &a, const Image &b) {
  int largest = 0;
  for (std::size_t i = 0; i < a.pixels.size(); ++i) {
    for (std::size_t c = 0; c < 4; ++c)
      largest = std::max(
          largest, std::abs(static_cast<int>(a.pixels[i][c]) - static_cast<int>(b.pixels[i][c])));
  }
  return largest;
}

// ---- Instancing and the draw order of see-through panes ---------------------------------------

/// The centres of the faces of a grid cell that look at the camera, and the top face, checked
/// against the CPU twin of the lambert shader: the colour of each cell, and the per-instance
/// normal matrix (the box has a non-uniform scale and a yaw), are in the numbers.
void checkGrid(const Image &image, const rendering::View &view, float seconds,
               const std::string &device) {
  const Mat4 vp = rendering::viewProjection(view);
  const auto uniforms = me::Scene::frameUniforms(view);
  if (!context.succeeded(uniforms, "frameUniforms"))
    return;
  const auto cells = me::gridCells(seconds);
  context.check(cells.size() == me::grid_count, device + ": the grid has its cells");
  const std::array<Vec3, 5> faces{{{0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}}};
  std::size_t checked = 0;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    const auto model = rendering::toMatrix(cells[i].transform);
    for (const Vec3 &local : faces) {
      const Vec3 normal = worldNormal(cells[i].transform, local);
      const Vec3 centre = terreate::geometry::transformPoint(
          model, {local[0] * 0.5F, local[1] * 0.5F, local[2] * 0.5F});
      const Vec3 to_eye{me::camera_eye[0] - centre[0], me::camera_eye[1] - centre[1],
                        me::camera_eye[2] - centre[2]};
      const float length =
          std::sqrt((to_eye[0] * to_eye[0]) + (to_eye[1] * to_eye[1]) + (to_eye[2] * to_eye[2]));
      const float facing =
          ((normal[0] * to_eye[0]) + (normal[1] * to_eye[1]) + (normal[2] * to_eye[2])) / length;
      if (facing <= 0.35F)
        continue; // a back face, or one seen too edge-on to pick a pixel safely
      ++checked;
      expectAt(image, vp, centre, rg_lambert(*uniforms, cells[i].base_color, normal),
               device + ": grid cell " + std::to_string(i) + " face " + std::to_string(local[0]) +
                   "," + std::to_string(local[1]) + "," + std::to_string(local[2]));
    }
  }
  context.check(checked >= me::grid_count,
                device + ": at least the top face of every cell was checked");
}

/// The scene with a grid, drawn at `seconds`, checked as the scene is (the other items) and for
/// the grid; returns the image.
std::optional<Image> gridCase(Rig &rig, const me::SceneOptions &options, const std::string &label,
                              float seconds) {
  auto scene = me::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, target_format,
                                 rig.depth_format, 1, options);
  if (!context.succeeded(scene, "Scene::create " + label))
    return std::nullopt;
  rig.scene = std::make_unique<me::Scene>(std::move(*scene));
  rig.scene->setTime(seconds);
  const auto view = me::sceneView(static_cast<float>(width) / static_cast<float>(height));
  if (!context.succeeded(view, "sceneView"))
    return std::nullopt;
  const std::string device =
      rig.gpu.device_name + " [" + label + ", t=" + std::to_string(seconds) + "]";
  auto image = renderFrame(rig, *view);
  if (image) {
    checkPicture(*image, *rig.scene, *view, device);
    checkGrid(*image, *view, seconds, device);
  }
  rig.scene.reset();
  return image;
}

/// ONE instanced draw of twelve boxes against the same twelve boxes as twelve separate draws, in
/// the standard `uniform` placement and in `push_full`, with and without an application push
/// range, at two times (so the per-frame instance upload is exercised). The per-instance normal
/// matrix is computed per vertex on the GPU and the separate draws use the CPU's, so the two agree
/// within the tolerance of push_compact against push_full, not exactly.
void instancingCases(Rig &rig, const me::SceneOptions &uniform, const Image &without_grid) {
  using Placement = terreate::integration::rendering_graphics::MeshDataPlacement;
  me::SceneOptions separate = uniform;
  separate.grid = me::GridDraw::separate;
  me::SceneOptions instanced = uniform;
  instanced.grid = me::GridDraw::instanced;
  me::SceneOptions instanced_full = instanced;
  instanced_full.placement = Placement::push_full;
  me::SceneOptions instanced_own = instanced;
  instanced_own.application_push_range = vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 32};

  for (const float seconds : {0.0F, 2.0F}) {
    const auto reference = gridCase(rig, separate, "separate draws", seconds);
    const auto one_draw = gridCase(rig, instanced, "one instanced draw", seconds);
    const auto with_push = gridCase(rig, instanced_full, "one instanced draw, push_full", seconds);
    const auto with_own =
        gridCase(rig, instanced_own, "one instanced draw + application range", seconds);
    if (!reference || !one_draw)
      continue;
    const int difference = maxDifference(*reference, *one_draw);
    std::printf("%s: measure device=%s t=%.0f instanced-vs-separate max-difference=%d/255\n",
                test_name, rig.gpu.device_name.c_str(), seconds, difference);
    context.check(difference <= 3, rig.gpu.device_name +
                                       ": one instanced draw agrees with twelve separate draws "
                                       "within 3/255, the largest difference is " +
                                       std::to_string(difference));
    if (seconds == 0.0F)
      context.check(maxDifference(*one_draw, without_grid) > 40,
                    rig.gpu.device_name + ": the grid is on the picture (it differs from the "
                                          "scene without it)");
    if (with_push)
      context.check(maxDifference(*one_draw, *with_push) == 0,
                    rig.gpu.device_name +
                        ": the placement of the other items does not change the instanced "
                        "boxes");
    if (with_own)
      context.check(maxDifference(*one_draw, *with_own) == 0,
                    rig.gpu.device_name +
                        ": an application push range does not change the picture (instanced)");
  }
}

struct Corner {
  float x;
  float y;
};

/// The pixel (as floats) a point projects to, or nothing behind the camera.
std::optional<Corner> projectF(const Mat4 &view_projection, const Vec3 &point) {
  std::array<float, 4> clip{};
  const std::array<float, 4> p{point[0], point[1], point[2], 1.0F};
  for (std::size_t row = 0; row < 4; ++row)
    for (std::size_t column = 0; column < 4; ++column)
      clip[row] += view_projection[(column * 4) + row] * p[column];
  if (!(clip[3] > 0.0F))
    return std::nullopt;
  return Corner{(clip[0] / clip[3] * 0.5F + 0.5F) * static_cast<float>(width),
                (clip[1] / clip[3] * 0.5F + 0.5F) * static_cast<float>(height)};
}

/// The smallest distance of (x, y) to the edges of the convex quad `quad`, positive inside.
float insideDistance(const std::array<Corner, 4> &quad, float x, float y) {
  // The quad is convex; the sign of the orientation tells which side is inside.
  float area = 0.0F;
  for (std::size_t i = 0; i < 4; ++i) {
    const Corner &a = quad[i];
    const Corner &b = quad[(i + 1) % 4];
    area += (a.x * b.y) - (b.x * a.y);
  }
  const float orientation = area >= 0.0F ? 1.0F : -1.0F;
  float smallest = 1.0e9F;
  for (std::size_t i = 0; i < 4; ++i) {
    const Corner &a = quad[i];
    const Corner &b = quad[(i + 1) % 4];
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float length = std::sqrt((dx * dx) + (dy * dy));
    const float cross = ((dx * (y - a.y)) - (dy * (x - a.x))) * orientation;
    smallest = std::min(smallest, cross / length);
  }
  return smallest;
}

std::array<float, 4> overOpaque(const std::array<float, 4> &source,
                                const std::array<float, 4> &destination_255) {
  // Straight alpha over an 8-bit destination, rounded to 8 bits as the UNORM target does.
  std::array<float, 4> out{};
  for (std::size_t c = 0; c < 3; ++c)
    out[c] =
        std::round((source[c] * source[3] * 255.0F) + (destination_255[c] * (1.0F - source[3])));
  out[3] = 255.0F;
  return out;
}

/// Three overlapping see-through panes, listed in an order that is NOT their depth order: the
/// picture is the blend far to near that the per-frame sort computes, not the listed order.
/// What lies behind them comes from the same scene without any pane (read back, so the ground's
/// own shading is not recomputed here).
void panesCases(Rig &rig, const me::SceneOptions &uniform) {
  me::SceneOptions none = uniform;
  none.panes = me::Panes::none;
  me::SceneOptions three = uniform;
  three.panes = me::Panes::three;
  const auto view = me::sceneView(static_cast<float>(width) / static_cast<float>(height));
  if (!context.succeeded(view, "sceneView"))
    return;
  const auto render = [&](const me::SceneOptions &options, const char *label) {
    auto scene = me::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, target_format,
                                   rig.depth_format, 1, options);
    std::optional<Image> image;
    if (context.succeeded(scene, std::string("Scene::create ") + label)) {
      rig.scene = std::make_unique<me::Scene>(std::move(*scene));
      rig.scene->setTime(0.0F);
      image = renderFrame(rig, *view);
      if (image && options.panes == me::Panes::three) {
        // The order the scene drew them in: far to near by the view-space depth.
        const auto order = rig.scene->alphaOrder();
        context.check(order.size() == 3, "three see-through items");
        if (order.size() == 3) {
          const auto &items = rig.scene->items();
          const auto depth = [&](std::uint32_t i) {
            return rendering::viewDepth(*view, items[i].transform.translation);
          };
          context.check(depth(order[0]) >= depth(order[1]) && depth(order[1]) >= depth(order[2]),
                        "the see-through items are drawn far to near");
          // blue (z 0.9), red (z 1.5), green (z 2.0): the listed order is red, blue, green.
          context.check(items[order[0]].base_color[2] == 1.0F &&
                            items[order[1]].base_color[0] == 1.0F &&
                            items[order[2]].base_color[1] == 0.90F,
                        "the order is blue, red, green although the items are listed red, blue, "
                        "green");
        }
      }
      rig.scene.reset();
    }
    return image;
  };
  const auto behind = render(none, "no panes");
  const auto panes = render(three, "three panes");
  if (!behind || !panes)
    return;

  // The panes as the scene lists them (red first, then blue, then green).
  const auto items = me::sceneItems(0.0F, me::Panes::three, false);
  std::vector<me::Item> listed;
  for (const me::Item &item : items) {
    if (item.look == me::Look::unlit_alpha)
      listed.push_back(item);
  }
  if (!context.check(listed.size() == 3, "three panes are listed"))
    return;
  const Mat4 vp = rendering::viewProjection(*view);
  std::array<std::array<Corner, 4>, 3> quads{};
  for (std::size_t i = 0; i < 3; ++i) {
    const Vec3 c = listed[i].transform.translation;
    const std::array<Vec3, 4> corners{{{c[0] - 0.4F, c[1] + 0.3F, c[2]},
                                       {c[0] + 0.4F, c[1] + 0.3F, c[2]},
                                       {c[0] + 0.4F, c[1] - 0.3F, c[2]},
                                       {c[0] - 0.4F, c[1] - 0.3F, c[2]}}};
    for (std::size_t k = 0; k < 4; ++k) {
      const auto p = projectF(vp, corners[k]);
      if (!p) {
        context.check(false, "a pane corner is in front of the camera");
        return;
      }
      quads[i][k] = *p;
    }
  }
  // The pixel deepest inside all three.
  float best = -1.0e9F;
  std::uint32_t best_x = 0;
  std::uint32_t best_y = 0;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      const float px = static_cast<float>(x) + 0.5F;
      const float py = static_cast<float>(y) + 0.5F;
      const float depth =
          std::min({insideDistance(quads[0], px, py), insideDistance(quads[1], px, py),
                    insideDistance(quads[2], px, py)});
      if (depth > best) {
        best = depth;
        best_x = x;
        best_y = y;
      }
    }
  }
  if (!context.check(best > 3.0F, "the three panes overlap on the image by more than 3 pixels (" +
                                      std::to_string(best) + ")"))
    return;

  const Rgba8 behind_pixel = behind->at(best_x, best_y);
  const std::array<float, 4> behind_255{static_cast<float>(behind_pixel[0]),
                                        static_cast<float>(behind_pixel[1]),
                                        static_cast<float>(behind_pixel[2]), 255.0F};
  // far to near: blue (listed 1), red (listed 0), green (listed 2); and the listed order.
  const auto composite = [&](const std::array<std::size_t, 3> &order) {
    std::array<float, 4> colour = behind_255;
    for (const std::size_t i : order)
      colour = overOpaque(listed[i].base_color, colour);
    return colour;
  };
  const auto sorted = composite({1, 0, 2});
  const auto unsorted = composite({0, 1, 2});
  const Rgba8 got = panes->at(best_x, best_y);
  std::printf("%s: measure device=%s pane-pixel=(%u,%u) got=%s sorted=%s unsorted=%s\n", test_name,
              rig.gpu.device_name.c_str(), best_x, best_y, show(got).c_str(), show(sorted).c_str(),
              show(unsorted).c_str());
  context.check(near(got, sorted), rig.gpu.device_name + ": three panes at (" +
                                       std::to_string(best_x) + "," + std::to_string(best_y) +
                                       ") are the far-to-near blend " + show(sorted) + ", got " +
                                       show(got));
  context.check(!near(got, unsorted), rig.gpu.device_name +
                                          ": the picture is not the blend in the listed order " +
                                          show(unsorted) + " (the sort is what makes it right)");
  // Nothing else changed: far from the panes the two pictures are identical.
  context.check(panes->at(0, 0) == behind->at(0, 0),
                "the corner is the same with and without panes");
}

/// The same scene in the three placements of the per-draw data: every one is correct on its own,
/// push_full and uniform (the same arithmetic, the same shader code) give identical pixels, and
/// push_compact (the normal matrix computed per vertex on the GPU) agrees within a small tolerance.
/// With the application's own push-constant range next to the helper's (push_compact: 16 bytes of
/// the fragment stage after the 80; uniform: 32 bytes from 0) the scene still draws the same
/// picture. No shader reads the application's range here: it shows that the layout, the pipeline
/// and the recorder accept it with the validation layer on, not that a shader can read it.
void sceneCases(Rig &rig) {
  const auto &limits = rig.gpu.candidate.capabilities().properties.limits;
  me::SceneOptions base;
  base.uniform_offset_alignment =
      static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment);
  base.max_push_constants_size = limits.maxPushConstantsSize;

  me::SceneOptions full = base;
  full.placement = terreate::integration::rendering_graphics::MeshDataPlacement::push_full;
  me::SceneOptions compact = base;
  compact.placement = terreate::integration::rendering_graphics::MeshDataPlacement::push_compact;
  me::SceneOptions uniform = base;
  uniform.placement = terreate::integration::rendering_graphics::MeshDataPlacement::uniform;

  const auto full_image = sceneCase(rig, full, "push_full");
  const auto compact_image = sceneCase(rig, compact, "push_compact");
  const auto uniform_image = sceneCase(rig, uniform, "uniform");
  if (full_image && uniform_image) {
    const int difference = maxDifference(*full_image, *uniform_image);
    context.check(difference == 0, rig.gpu.device_name +
                                       ": push_full and uniform give identical "
                                       "pixels, the largest difference is " +
                                       std::to_string(difference));
  }
  if (full_image && compact_image) {
    const int difference = maxDifference(*full_image, *compact_image);
    std::printf("%s: measure device=%s push_compact-vs-push_full max-difference=%d/255\n",
                test_name, rig.gpu.device_name.c_str(), difference);
    context.check(difference <= 3, rig.gpu.device_name +
                                       ": push_compact agrees with push_full "
                                       "within 3/255, the largest difference is " +
                                       std::to_string(difference));
  }

  // The application's own push-constant range next to the helper's.
  me::SceneOptions compact_own = compact;
  compact_own.application_push_range =
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 80, 16};
  const auto compact_own_image = sceneCase(rig, compact_own, "push_compact + application range");
  me::SceneOptions uniform_own = uniform;
  uniform_own.application_push_range = vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 32};
  const auto uniform_own_image = sceneCase(rig, uniform_own, "uniform + application range");
  if (compact_image && compact_own_image)
    context.check(maxDifference(*compact_image, *compact_own_image) == 0,
                  rig.gpu.device_name +
                      ": an application range does not change the picture (compact)");
  if (uniform_image && uniform_own_image)
    context.check(maxDifference(*uniform_image, *uniform_own_image) == 0,
                  rig.gpu.device_name +
                      ": an application range does not change the picture (uniform)");

  // Instancing and the sorted see-through panes, with the standard placement.
  if (uniform_image)
    instancingCases(rig, uniform, *uniform_image);
  panesCases(rig, uniform);
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  const auto *plan = run.device.plan();
  if (plan == nullptr || !plan->enabledFeatures13().dynamicRendering) {
    std::printf("%s: device=%s SKIP reason=dynamicRendering is not available\n", test_name,
                run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const int failures_before = context.failures;
  Rig rig{run};
  if (!initRig(rig))
    return gpu_loop::DeviceOutcome::failed;
  sceneCases(rig);
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "mesh_scene", "terreate-example-mesh-scene"}, exercise);
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
