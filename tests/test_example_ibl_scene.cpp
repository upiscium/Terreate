// The GPU half of examples/ibl without a window: the SAME scene code the example runs
// (examples/ibl/ibl_content.hpp, ibl_layout.hpp and ibl_scene.hpp, and the example's own SPIR-V)
// drawn into a 640 x 480 R32G32B32A32_SFLOAT image on every usable device and read back. The
// example itself needs a window system and is SKIPped in the gate (example.ibl); this test is what
// exercises its upload, its descriptor set, its pipeline and its shader where there is none. What
// it cannot cover is the window path: the Swapchain, the resize, the presentation, the fences of
// the loop, the tone-mapped 8-bit output a viewer sees.
//
// It is the first END-TO-END check of the sampling contract of
// docs/architecture/asset_graphics_ibl.md: the SH order, the layout of GpuSh9, the rotation
// direction, the LUT orientation and the mip mapping are checked through the shader against CPU
// expectations computed here from the same IblData (a trilinear cube lookup, a bilinear LUT
// lookup and evaluateSh9). The target is a float image and the output mode is `linear`, so the
// numbers compared are radiances; the tolerances are PROVISIONAL (stated per check) and the
// measured deviation of every check is printed per device.
//
// Checked, per device (validation layer required and silent, tests/gpu_device_loop.hpp):
//   uniform environment (a flat cube):
//     1. every pixel of the five roughness bands is the environment colour (the cube view, the
//        sampler and the LOD path work), at every sampled pixel;
//   procedural sky:
//     2. the bands at roughness 0 and 1 differ in a known way: the sun is a bright, small spot in
//        band 0 and spread out in band 4 (peak and area above half the peak), and the peak falls
//        from band to band;
//     3. the LUT strip equals the CPU bilinear lookup of the LUT texels (axes and orientation:
//        x = NdotV, y = roughness, top row = roughness 0), with a negative control (the flipped
//        table is clearly different);
//     4. the centre pixel of the metal spheres (NdotV = 1) equals the contract formula
//        intensity * prefiltered(R, roughness) * (F0 * A + B) computed here, for two rotations: a
//        90 degree turn about Y (the environment colour differs on the two sides, so a rotation
//        applied the wrong way round fails: negative control) and a general rotation that maps
//        the mirror direction onto the sun (the sphere centre must be the sun);
//     5. the diffuse term: two renders that differ only in the albedo of the dielectric differ
//        by (albedo difference) / pi * max(E, 0) * intensity, E = evaluateSh9 of the convolved
//        coefficients at the rotated normal, at several normals of the sphere (all nine SH terms
//        take part; the specular term cancels in the difference);
//     6. the output modes: reinhard and reinhard+gamma are the documented functions of the
//        linear value.
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/transfer_commands.hpp>

#include "gpu_device_loop.hpp"
#include "ibl_content.hpp"
#include "ibl_scene.hpp"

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
namespace asset = terreate::asset;
namespace ibl = ibl_example;

const char *test_name = "example.ibl_scene";

constexpr std::uint32_t width = 640;
constexpr std::uint32_t height = 480;
constexpr ibl::TargetSize target_size{width, height};
constexpr vk::Format target_format = vk::Format::eR32G32B32A32Sfloat;
constexpr std::uint64_t wait_ns = 10'000'000'000;
constexpr std::size_t copy_bytes = std::size_t{width} * height * 16;
constexpr double pi = 3.14159265358979323846;

using Rgb = std::array<double, 3>;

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
  std::vector<std::array<float, 4>> pixels =
      std::vector<std::array<float, 4>>(std::size_t{width} * height);
  [[nodiscard]] Rgb at(std::uint32_t x, std::uint32_t y) const {
    const auto &p = pixels[(std::size_t{y} * width) + x];
    return {static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])};
  }
};

// ---- The rig: an offscreen target and a command pool ---------------------------------------

struct Rig {
  gpu_loop::DeviceRun &gpu;
  std::unique_ptr<graphics::CommandPool> command_pool{};
  std::unique_ptr<graphics::Image> target{};
  std::unique_ptr<graphics::ImageView> view{};
  /// The target is copied here (tightly packed, 16 bytes a pixel) and read back from it.
  std::unique_ptr<graphics::Buffer> copy_buffer{};
  std::uint64_t serial = 0;
  int identity = 0;
};

bool initRig(Rig &rig) {
  auto &gpu = rig.gpu;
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
  view_description.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  auto view = graphics::createImageView(gpu.device, *rig.target, view_description);
  if (!context.succeeded(view, "target ImageView"))
    return false;
  rig.view = std::make_unique<graphics::ImageView>(std::move(*view));
  graphics::BufferDescription buffer_description;
  buffer_description.size = copy_bytes;
  buffer_description.usage =
      vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc;
  auto buffer = graphics::createBuffer(gpu.allocator, buffer_description);
  if (!context.succeeded(buffer, "copy Buffer"))
    return false;
  rig.copy_buffer = std::make_unique<graphics::Buffer>(std::move(*buffer));
  return true;
}

const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

/// Records one frame of the example's scene into the target and the copy to the readback batch.
bool recordFrame(Rig &rig, const ibl::Scene &scene, const ibl::FrameParams &params,
                 const graphics::CommandBuffer &command,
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
                         "barrier to colour attachment"))
    return false;
  graphics::RenderingDescription rendering;
  rendering.render_area = vk::Rect2D{{0, 0}, {width, height}};
  // Magenta: a pixel the draw did not write would show.
  const vk::ClearValue clear{vk::ClearColorValue{std::array<float, 4>{1.0F, 0.0F, 1.0F, 1.0F}}};
  rendering.color_attachments = {
      {&*rig.target, &*rig.view, vk::ImageLayout::eColorAttachmentOptimal,
       vk::AttachmentLoadOp::eClear, vk::AttachmentStoreOp::eStore, clear}};
  auto scope = graphics::recordBeginRendering(device, command, rendering);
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
      set && context.succeeded(scene.recordDraw(device, command, *scope, params), "recordDraw");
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
  // The readback batch copies RGBA8 images only: a float target goes to a buffer first.
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = VkExtent3D{width, height, 1};
  if (!context.succeeded(graphics::recordCopyImageToBuffer(device, command, *rig.target,
                                                           vk::ImageLayout::eTransferSrcOptimal,
                                                           *rig.copy_buffer, std::span{&region, 1}),
                         "copy the target to the buffer"))
    return false;
  VkMemoryBarrier2 to_readback{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_readback.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_readback.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  to_readback.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_readback.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
  if (!context.succeeded(
          graphics::recordBarriers(device, command, {.memory = std::span{&to_readback, 1}}),
          "image copy -> readback barrier") ||
      !context.succeeded(graphics::recordReadbackBatch(device, command, readback),
                         "recordReadbackBatch"))
    return false;
  VkMemoryBarrier2 to_host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  to_host.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
  to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
  return context.succeeded(
      graphics::recordBarriers(device, command, {.memory = std::span{&to_host, 1}}),
      "readback -> host barrier");
}

/// One frame: record, submit with a fence of its own, wait, read the target back.
std::optional<Image> renderFrame(Rig &rig, const ibl::Scene &scene,
                                 const ibl::FrameParams &params) {
  auto &device = rig.gpu.device;
  const std::array<graphics::BufferReadbackItem, 1> reads{
      graphics::BufferReadbackItem{&*rig.copy_buffer, 0, copy_bytes}};
  auto readback = graphics::prepareReadbackBatch(
      rig.gpu.allocator, graphics::ReadbackBatchDescription{.buffers = reads});
  if (!context.succeeded(readback, "prepareReadbackBatch"))
    return std::nullopt;
  auto command = rig.command_pool->allocatePrimary();
  if (!context.succeeded(command, "allocate a command buffer") ||
      !context.succeeded(command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit),
                         "begin the command buffer"))
    return std::nullopt;
  if (!recordFrame(rig, scene, params, *command, *readback) ||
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
  if (!context.succeeded(copied, "tryCopyCompletedReadbackBatch") ||
      !context.check(copied->dataFor(0).size() == copy_bytes, "the readback holds the image"))
    return std::nullopt;
  Image image;
  std::memcpy(image.pixels.data(), copied->dataFor(0).data(), copy_bytes);
  return image;
}

// ---- The CPU side of the contract -----------------------------------------------------------

/// One float of an image: the channel `channel` of a texel (of `channels` floats) of a level and
/// layer.
struct FloatRef {
  std::uint32_t level = 0;
  std::uint32_t layer = 0;
  std::uint32_t texel = 0;
  std::size_t channels = 0;
  std::size_t channel = 0;
};

float floatAt(const asset::ImageData &image, const FloatRef &ref) {
  const asset::ImageSubresource *sub = image.find(ref.level, ref.layer);
  if (!context.check(sub != nullptr, "the subresource exists"))
    return 0.0F;
  float value = 0.0F;
  std::memcpy(&value,
              image.data.data() + sub->offset +
                  (((std::size_t{ref.texel} * ref.channels) + ref.channel) * 4),
              sizeof value);
  return value;
}

/// The irradiance SH of the data (the example's data always has it).
const asset::Sh9Coefficients &irradianceSh(const asset::IblData &data) {
  static const asset::Sh9Coefficients none{};
  if (!data.irradiance_sh) {
    context.check(false, "the IblData has an irradiance_sh");
    return none;
  }
  return *data.irradiance_sh;
}

/// `abs + rel * |expected|`.
struct Tolerance {
  double abs = 0.0;
  double rel = 0.0;
};

asset::CubeFaceCoordinate faceCoordinate(const ibl::Vec3 &d) {
  const auto coordinate = asset::cubeFaceCoordinate(d[0], d[1], d[2]);
  if (!coordinate) {
    context.check(false, "cubeFaceCoordinate of a finite direction");
    return {};
  }
  return *coordinate;
}

/// The texel at integer position (ix, iy) of `face` at `level`; a position beyond an edge reads
/// the neighbouring face (the seamless addressing of Vulkan cube maps), found by the direction
/// of the virtual texel centre.
Rgb cubeTexel(const asset::ImageData &cube, std::uint32_t level, asset::CubeFace face, long ix,
              long iy) {
  const auto size = static_cast<long>(cube.mipExtent(level).width);
  double u = (static_cast<double>(ix) + 0.5) / static_cast<double>(size);
  double v = (static_cast<double>(iy) + 0.5) / static_cast<double>(size);
  asset::CubeFace use = face;
  if (ix < 0 || iy < 0 || ix >= size || iy >= size) {
    const asset::CubeFaceCoordinate coordinate = faceCoordinate(asset::cubeDirection(face, u, v));
    use = coordinate.face;
    u = coordinate.u;
    v = coordinate.v;
  }
  const auto clampIndex = [&](double t) {
    return static_cast<std::uint32_t>(
        std::clamp(static_cast<long>(std::floor(t * static_cast<double>(size))), 0L, size - 1));
  };
  const std::uint32_t texel = (clampIndex(v) * static_cast<std::uint32_t>(size)) + clampIndex(u);
  const auto layer = static_cast<std::uint32_t>(use);
  return {static_cast<double>(floatAt(cube, {level, layer, texel, 4, 0})),
          static_cast<double>(floatAt(cube, {level, layer, texel, 4, 1})),
          static_cast<double>(floatAt(cube, {level, layer, texel, 4, 2}))};
}

Rgb mix(const Rgb &a, const Rgb &b, double t) {
  return {a[0] + ((b[0] - a[0]) * t), a[1] + ((b[1] - a[1]) * t), a[2] + ((b[2] - a[2]) * t)};
}

/// Bilinear lookup of one level of the cube in direction `d`.
Rgb cubeBilinear(const asset::ImageData &cube, std::uint32_t level, const ibl::Vec3 &d) {
  const asset::CubeFaceCoordinate coordinate = faceCoordinate(d);
  const auto size = static_cast<double>(cube.mipExtent(level).width);
  const double fx = (coordinate.u * size) - 0.5;
  const double fy = (coordinate.v * size) - 0.5;
  const double x0 = std::floor(fx);
  const double y0 = std::floor(fy);
  const double tx = fx - x0;
  const double ty = fy - y0;
  const auto tap = [&](double dx, double dy) {
    return cubeTexel(cube, level, coordinate.face, static_cast<long>(x0 + dx),
                     static_cast<long>(y0 + dy));
  };
  return mix(mix(tap(0, 0), tap(1, 0), tx), mix(tap(0, 1), tap(1, 1), tx), ty);
}

/// `textureLod(cube, d, roughness * (mips - 1))`: linear between two levels.
Rgb prefiltered(const asset::IblData &data, const ibl::Vec3 &d, double roughness) {
  const double lod = roughness * static_cast<double>(data.specular_mip_count - 1);
  const double floor_lod = std::floor(lod);
  const auto level0 = static_cast<std::uint32_t>(floor_lod);
  const std::uint32_t level1 = std::min(level0 + 1, data.specular_mip_count - 1);
  return mix(cubeBilinear(data.specular_cube, level0, d),
             cubeBilinear(data.specular_cube, level1, d), lod - floor_lod);
}

/// `texture(lut, vec2(x, y)).rg` with clamp-to-edge and linear filtering. `flip_y` reads the
/// table upside down (the negative control).
std::array<double, 2> lutAt(const asset::ImageData &lut, ibl::Point uv, bool flip_y = false) {
  const auto size = static_cast<long>(lut.extent.width);
  if (flip_y)
    uv.y = 1.0 - uv.y;
  const double fx = (uv.x * static_cast<double>(size)) - 0.5;
  const double fy = (uv.y * static_cast<double>(size)) - 0.5;
  const double x0 = std::floor(fx);
  const double y0 = std::floor(fy);
  const auto texel = [&](ibl::Point offset, std::size_t channel) {
    const long ix = std::clamp(static_cast<long>(x0 + offset.x), 0L, size - 1);
    const long iy = std::clamp(static_cast<long>(y0 + offset.y), 0L, size - 1);
    return static_cast<double>(
        floatAt(lut, {0, 0, static_cast<std::uint32_t>((iy * size) + ix), 2, channel}));
  };
  std::array<double, 2> out{};
  for (std::size_t c = 0; c < 2; ++c) {
    const double top = texel({0, 0}, c) + ((texel({1, 0}, c) - texel({0, 0}, c)) * (fx - x0));
    const double bottom = texel({0, 1}, c) + ((texel({1, 1}, c) - texel({0, 1}, c)) * (fx - x0));
    out[c] = top + ((bottom - top) * (fy - y0));
  }
  return out;
}

/// The expected linear radiance of one sphere pixel by the contract, from the data alone.
struct SphereExpectation {
  Rgb diffuse{};
  Rgb specular{};
  [[nodiscard]] Rgb total() const {
    return {diffuse[0] + specular[0], diffuse[1] + specular[1], diffuse[2] + specular[2]};
  }
};

SphereExpectation expectSphere(const asset::IblData &data, const ibl::Materials &materials,
                               const std::array<double, 9> &rotation, const ibl::Vec3 &n,
                               double roughness, bool metal) {
  const ibl::Vec3 v{0.0, 0.0, -1.0};
  const double n_dot_v = (n[0] * v[0]) + (n[1] * v[1]) + (n[2] * v[2]);
  const ibl::Vec3 r{(2.0 * n_dot_v * n[0]) - v[0], (2.0 * n_dot_v * n[1]) - v[1],
                    (2.0 * n_dot_v * n[2]) - v[2]};
  const Rgb env = prefiltered(data, asset::rotateDirection(rotation, r), roughness);
  const auto ab = lutAt(data.brdf_lut, {n_dot_v, roughness});
  SphereExpectation e;
  for (std::size_t c = 0; c < 3; ++c) {
    const double f0 = metal ? static_cast<double>(materials.metal_f0[c])
                            : static_cast<double>(materials.dielectric_f0);
    e.specular[c] = data.intensity * env[c] * ((f0 * ab[0]) + ab[1]);
  }
  if (!metal) {
    const auto irradiance =
        asset::evaluateSh9(irradianceSh(data), asset::rotateDirection(rotation, n));
    for (std::size_t c = 0; c < 3; ++c)
      e.diffuse[c] = data.intensity * static_cast<double>(materials.albedo[c]) / pi *
                     std::max((*irradiance)[c], 0.0);
  }
  return e;
}

// ---- Looking at the picture -------------------------------------------------------------------

struct Deviation {
  double max_abs = 0.0;
  double max_rel = 0.0;
  void add(const Rgb &actual, const Rgb &expected) {
    for (std::size_t c = 0; c < 3; ++c) {
      const double d = std::fabs(actual[c] - expected[c]);
      max_abs = std::max(max_abs, d);
      max_rel = std::max(max_rel, d / std::max(std::fabs(expected[c]), 1e-3));
    }
  }
};

std::string show(const Rgb &p) {
  char text[96];
  std::snprintf(text, sizeof text, "(%.5f, %.5f, %.5f)", p[0], p[1], p[2]);
  return text;
}

/// Whether `actual` is `expected` within `tolerance.abs + tolerance.rel * |expected|` in every
/// channel.
bool near(const Rgb &actual, const Rgb &expected, const Tolerance &tolerance) {
  for (std::size_t c = 0; c < 3; ++c) {
    if (!(std::fabs(actual[c] - expected[c]) <=
          tolerance.abs + (tolerance.rel * std::fabs(expected[c]))))
      return false;
  }
  return true;
}

/// The pixel whose centre is nearest to the centre of a sphere cell.
struct Spot {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
};

Spot pixelOf(const ibl::Point &p) {
  return {static_cast<std::uint32_t>(std::floor(p.x)), static_cast<std::uint32_t>(std::floor(p.y))};
}

ibl::Point centreOfPixel(const Spot &s) {
  return {static_cast<double>(s.x) + 0.5, static_cast<double>(s.y) + 0.5};
}

/// A proper rotation (row-major) with `d_env = R * d_world`, mapping `from` onto `to`
/// (both unit): a rotation about the axis `from x to`. Used for "the mirror direction at the
/// sphere centre is the sun" and for transposes.
std::array<double, 9> rotationTaking(const ibl::Vec3 &from, const ibl::Vec3 &to) {
  const ibl::Vec3 axis{(from[1] * to[2]) - (from[2] * to[1]), (from[2] * to[0]) - (from[0] * to[2]),
                       (from[0] * to[1]) - (from[1] * to[0])};
  const double s = std::sqrt((axis[0] * axis[0]) + (axis[1] * axis[1]) + (axis[2] * axis[2]));
  const double c = (from[0] * to[0]) + (from[1] * to[1]) + (from[2] * to[2]);
  const ibl::Vec3 k{axis[0] / s, axis[1] / s, axis[2] / s};
  // Rodrigues: R = c I + s [k]x + (1 - c) k k^T.
  const double t = 1.0 - c;
  return {(c + (t * k[0] * k[0])),          ((t * k[0] * k[1]) - (s * k[2])),
          ((t * k[0] * k[2]) + (s * k[1])), ((t * k[0] * k[1]) + (s * k[2])),
          (c + (t * k[1] * k[1])),          ((t * k[1] * k[2]) - (s * k[0])),
          ((t * k[0] * k[2]) - (s * k[1])), ((t * k[1] * k[2]) + (s * k[0])),
          (c + (t * k[2] * k[2]))};
}

std::array<double, 9> transpose(const std::array<double, 9> &m) {
  return {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]};
}

/// A rotation of 90 degrees about +Y, row-major: the mirror direction (0, 0, -1) goes to -X.
constexpr std::array<double, 9> turn_about_y{0.0, 0.0, 1.0, 0.0, 1.0, 0.0, -1.0, 0.0, 0.0};

// ---- The checks -------------------------------------------------------------------------------

/// What the checks of one scene on one device need.
struct Case {
  Rig &rig;
  const ibl::Scene &scene;
  const asset::IblData &data;
  std::string device;
  std::string label;
};

std::optional<Image> render(const Case &c, const std::array<double, 9> &rotation,
                            const ibl::Materials &materials = {},
                            ibl::OutputMode mode = ibl::OutputMode::linear) {
  ibl::FrameParams params;
  params.viewport = target_size;
  params.rotation = rotation;
  params.output = mode;
  params.materials = materials;
  return renderFrame(c.rig, c.scene, params);
}

/// 1. A flat environment: every pixel of every band is the colour (times the intensity).
void checkUniformBands(const Case &c, const Image &image, const Rgb &colour) {
  Deviation deviation;
  for (std::uint32_t column = 0; column < ibl::column_count; ++column) {
    const ibl::PixelRect band = ibl::skyBand(target_size, column);
    for (std::uint32_t y = band.y_first; y < band.y_last; y += 7) {
      for (std::uint32_t x = band.x_first; x < band.x_last; x += 5) {
        const Rgb expected{colour[0] * c.data.intensity, colour[1] * c.data.intensity,
                           colour[2] * c.data.intensity};
        deviation.add(image.at(x, y), expected);
        context.check(near(image.at(x, y), expected, {1e-4, 1e-4}),
                      c.device + ": band " + std::to_string(column) + " pixel " +
                          std::to_string(x) + "," + std::to_string(y) +
                          " is the flat colour: " + show(image.at(x, y)));
      }
    }
  }
  std::printf("%s: measure device=%s %s uniform-bands max-abs=%.2e max-rel=%.2e (tolerance 1e-4 "
              "abs + 1e-4 rel)\n",
              test_name, c.device.c_str(), c.label.c_str(), deviation.max_abs, deviation.max_rel);
}

/// The peak and the area above half the peak of the luminance (mean of the channels) of a band.
struct BandStats {
  double peak = 0.0;
  std::size_t above_half = 0;
};

BandStats bandStats(const Image &image, std::uint32_t column) {
  const ibl::PixelRect band = ibl::skyBand(target_size, column);
  const auto luminance = [&](std::uint32_t x, std::uint32_t y) {
    const Rgb p = image.at(x, y);
    return (p[0] + p[1] + p[2]) / 3.0;
  };
  BandStats stats;
  for (std::uint32_t y = band.y_first; y < band.y_last; ++y)
    for (std::uint32_t x = band.x_first; x < band.x_last; ++x)
      stats.peak = std::max(stats.peak, luminance(x, y));
  for (std::uint32_t y = band.y_first; y < band.y_last; ++y)
    for (std::uint32_t x = band.x_first; x < band.x_last; ++x)
      stats.above_half += luminance(x, y) > 0.5 * stats.peak ? 1 : 0;
  return stats;
}

/// 2. The sun is a small bright spot at roughness 0 and spread out at roughness 1.
void checkSharpness(const Case &c, const Image &image) {
  std::array<BandStats, ibl::column_count> stats{};
  for (std::uint32_t column = 0; column < ibl::column_count; ++column)
    stats[column] = bandStats(image, column);
  std::printf("%s: measure device=%s %s band-peaks", test_name, c.device.c_str(), c.label.c_str());
  for (const BandStats &s : stats)
    std::printf(" %.3f", s.peak);
  std::printf(" area-above-half-peak");
  for (const BandStats &s : stats)
    std::printf(" %zu", s.above_half);
  std::printf("\n");
  context.check(stats[0].peak > 10.0, c.device + ": the sun is a bright spot in band 0 (peak " +
                                          std::to_string(stats[0].peak) + " > 10)");
  context.check(stats[4].peak < 3.0, c.device + ": the sun is gone in band 4 (peak " +
                                         std::to_string(stats[4].peak) + " < 3)");
  context.check(stats[0].peak > 5.0 * stats[4].peak,
                c.device + ": the peak falls by more than 5 from band 0 to band 4");
  for (std::uint32_t column = 0; column + 1 < ibl::column_count; ++column)
    context.check(stats[column].peak > stats[column + 1].peak,
                  c.device + ": the peak falls from band " + std::to_string(column) + " to " +
                      std::to_string(column + 1));
  // The sun is a small area at roughness 0 and a large one at roughness 1 (where the band is
  // smooth: more than 30 percent of the band is above half its peak, against less than 5 percent
  // for the sun at roughness 0).
  const ibl::PixelRect band_zero = ibl::skyBand(target_size, 0);
  const std::size_t band_area =
      std::size_t{band_zero.x_last - band_zero.x_first} * band_zero.y_last;
  context.check(stats[0].above_half * 20 < band_area,
                c.device + ": the sun covers less than 5 percent of band 0 (" +
                    std::to_string(stats[0].above_half) + " pixels)");
  context.check(stats[4].above_half * 10 > band_area * 3,
                c.device + ": band 4 is smooth, over 30 percent of it is above half its peak (" +
                    std::to_string(stats[4].above_half) + " pixels)");
}

/// 3. The LUT strip is the LUT, in the orientation of the contract.
void checkLutStrip(const Case &c, const Image &image) {
  const std::uint32_t top = ibl::lutStripTop(target_size);
  const double strip_top = ibl::lut_begin * static_cast<double>(height);
  const double strip_height = (1.0 - ibl::lut_begin) * static_cast<double>(height);
  Deviation deviation;
  double flipped_difference = 0.0;
  double transposed_difference = 0.0;
  const std::array<std::uint32_t, 8> xs{0, 1, 40, 160, 320, 480, 638, 639};
  for (std::uint32_t y = top; y < height; y += 6) {
    for (const std::uint32_t x : xs) {
      const double u = (static_cast<double>(x) + 0.5) / static_cast<double>(width);
      const double v = ((static_cast<double>(y) + 0.5) - strip_top) / strip_height;
      const auto expected = lutAt(c.data.brdf_lut, {u, v});
      const Rgb expected_rgb{expected[0], expected[1], 0.0};
      const Rgb actual = image.at(x, y);
      deviation.add(actual, expected_rgb);
      context.check(near(actual, expected_rgb, {2e-3, 0.0}),
                    c.device + ": LUT strip pixel " + std::to_string(x) + "," + std::to_string(y) +
                        " is " + show(actual) + ", the table says " + show(expected_rgb));
      const auto flipped = lutAt(c.data.brdf_lut, {u, v}, true);
      flipped_difference = std::max(flipped_difference, std::fabs(flipped[0] - actual[0]));
      const auto transposed = lutAt(c.data.brdf_lut, {v, u});
      transposed_difference = std::max(transposed_difference, std::fabs(transposed[0] - actual[0]));
    }
  }
  // The negative controls: the sampled positions tell the orientation (a flipped or a
  // transposed table is clearly different somewhere, by more than ten tolerances).
  context.check(flipped_difference > 0.05 && transposed_difference > 0.05,
                c.device + ": the flipped and the transposed table differ from the real one");
  std::printf("%s: measure device=%s %s lut-strip max-abs=%.2e (tolerance 2e-3 abs) "
              "flipped-control=%.3f transposed-control=%.3f\n",
              test_name, c.device.c_str(), c.label.c_str(), deviation.max_abs, flipped_difference,
              transposed_difference);
}

/// 4. The centre of a sphere cell: NdotV is about 1 (the pixel nearest to the centre).
struct SphereCheck {
  std::string what;
  /// How many columns (from roughness 0) are checked.
  std::uint32_t columns = 0;
  Tolerance tolerance{};
};

void checkSphereCentres(const Case &c, const Image &image, const std::array<double, 9> &rotation,
                        const SphereCheck &check) {
  const ibl::Materials materials;
  Deviation metal_deviation;
  Deviation dielectric_deviation;
  for (std::uint32_t column = 0; column < check.columns; ++column) {
    const double roughness = ibl::columnRoughness(column);
    for (std::uint32_t row = 0; row < 2; ++row) {
      const ibl::SphereCell cell = ibl::sphereCell(target_size, column, row);
      const Spot spot = pixelOf(cell.centre);
      const auto normal = ibl::sphereNormal(cell, centreOfPixel(spot));
      if (!context.check(normal.inside, "the centre pixel is inside its sphere"))
        continue;
      const auto expected =
          expectSphere(c.data, materials, rotation, normal.n, roughness, row == 0);
      const Rgb actual = image.at(spot.x, spot.y);
      (row == 0 ? metal_deviation : dielectric_deviation).add(actual, expected.total());
      context.check(near(actual, expected.total(), check.tolerance),
                    c.device + ": " + check.what + " " + (row == 0 ? "metal" : "dielectric") +
                        " sphere, roughness " + std::to_string(roughness) + " centre is " +
                        show(actual) + ", the contract says " + show(expected.total()));
    }
  }
  std::printf("%s: measure device=%s %s %s metal max-abs=%.2e max-rel=%.2e dielectric "
              "max-abs=%.2e max-rel=%.2e (tolerance %.0e abs + %.0e rel)\n",
              test_name, c.device.c_str(), c.label.c_str(), check.what.c_str(),
              metal_deviation.max_abs, metal_deviation.max_rel, dielectric_deviation.max_abs,
              dielectric_deviation.max_rel, check.tolerance.abs, check.tolerance.rel);
}

/// The negative control of the rotation direction: the same centres with the transposed matrix
/// (the rotation applied the wrong way round) must NOT be what the picture shows.
void checkRotationControl(const Case &c, const Image &image,
                          const std::array<double, 9> &rotation) {
  const ibl::Materials materials;
  const auto wrong = transpose(rotation);
  double largest = 0.0;
  for (std::uint32_t column = 0; column < ibl::column_count; ++column) {
    const ibl::SphereCell cell = ibl::sphereCell(target_size, column, 0);
    const Spot spot = pixelOf(cell.centre);
    const auto normal = ibl::sphereNormal(cell, centreOfPixel(spot));
    const auto other =
        expectSphere(c.data, materials, wrong, normal.n, ibl::columnRoughness(column), true)
            .total();
    const Rgb actual = image.at(spot.x, spot.y);
    for (std::size_t k = 0; k < 3; ++k)
      largest = std::max(largest, std::fabs(actual[k] - other[k]) / std::max(other[k], 1e-3));
  }
  context.check(largest > 0.1, c.device +
                                   ": the picture is not the one of the transposed "
                                   "rotation (largest relative difference " +
                                   std::to_string(largest) + ")");
}

/// 5. The diffuse term, isolated by two albedos.
void checkDiffuse(const Case &c, const std::array<double, 9> &rotation) {
  ibl::Materials first;
  ibl::Materials second;
  second.albedo = {0.2F, 0.7F, 0.9F};
  const auto image_first = render(c, rotation, first);
  const auto image_second = render(c, rotation, second);
  if (!image_first || !image_second)
    return;
  const std::array<ibl::Point, 5> offsets{
      {{0.0, 0.0}, {0.5, -0.5}, {-0.6, 0.3}, {0.2, 0.8}, {-0.3, -0.7}}};
  const std::uint32_t column = 2;
  const ibl::SphereCell cell = ibl::sphereCell(target_size, column, 1);
  Deviation deviation;
  double smallest_signal = 1e30;
  for (const ibl::Point &offset : offsets) {
    const Spot spot = pixelOf(
        {cell.centre.x + (offset.x * cell.radius), cell.centre.y + (offset.y * cell.radius)});
    const auto normal = ibl::sphereNormal(cell, centreOfPixel(spot));
    if (!context.check(normal.inside, "the diffuse sample pixel is inside the sphere"))
      continue;
    const auto irradiance =
        asset::evaluateSh9(irradianceSh(c.data), asset::rotateDirection(rotation, normal.n));
    const Rgb a = image_first->at(spot.x, spot.y);
    const Rgb b = image_second->at(spot.x, spot.y);
    Rgb actual{};
    Rgb expected{};
    for (std::size_t k = 0; k < 3; ++k) {
      actual[k] = a[k] - b[k];
      expected[k] = c.data.intensity *
                    (static_cast<double>(first.albedo[k]) - static_cast<double>(second.albedo[k])) /
                    pi * std::max((*irradiance)[k], 0.0);
      smallest_signal = std::min(smallest_signal, std::fabs(expected[k]));
    }
    deviation.add(actual, expected);
    context.check(near(actual, expected, {1e-4, 1e-3}),
                  c.device + ": the diffuse difference at pixel " + std::to_string(spot.x) + "," +
                      std::to_string(spot.y) + " is " + show(actual) + ", albedo / pi * E says " +
                      show(expected));
  }
  std::printf("%s: measure device=%s %s diffuse max-abs=%.2e max-rel=%.2e smallest-signal=%.3f "
              "(tolerance 1e-4 abs + 1e-3 rel)\n",
              test_name, c.device.c_str(), c.label.c_str(), deviation.max_abs, deviation.max_rel,
              smallest_signal);
  context.check(smallest_signal > 0.02,
                c.device + ": every sampled diffuse signal is far above the tolerance: " +
                    std::to_string(smallest_signal));
}

/// 6. The output modes are functions of the linear value.
void checkOutputModes(const Case &c, const Image &linear, const std::array<double, 9> &rotation) {
  const auto reinhard = render(c, rotation, {}, ibl::OutputMode::reinhard);
  const auto gamma = render(c, rotation, {}, ibl::OutputMode::reinhard_gamma);
  if (!reinhard || !gamma)
    return;
  const std::array<Spot, 3> spots{{{20, 20}, {300, 100}, {200, 211}}};
  Deviation deviation;
  for (const Spot &spot : spots) {
    const Rgb l = linear.at(spot.x, spot.y);
    Rgb mapped{};
    Rgb encoded{};
    for (std::size_t k = 0; k < 3; ++k) {
      mapped[k] = l[k] / (1.0 + l[k]);
      encoded[k] = std::pow(mapped[k], 1.0 / 2.2);
    }
    deviation.add(reinhard->at(spot.x, spot.y), mapped);
    deviation.add(gamma->at(spot.x, spot.y), encoded);
    context.check(near(reinhard->at(spot.x, spot.y), mapped, {1e-4, 0.0}),
                  c.device + ": reinhard output at " + std::to_string(spot.x) + "," +
                      std::to_string(spot.y));
    context.check(near(gamma->at(spot.x, spot.y), encoded, {1e-3, 0.0}),
                  c.device + ": reinhard+gamma output at " + std::to_string(spot.x) + "," +
                      std::to_string(spot.y));
  }
  std::printf("%s: measure device=%s %s output-modes max-abs=%.2e (tolerance 1e-4 / 1e-3 abs)\n",
              test_name, c.device.c_str(), c.label.c_str(), deviation.max_abs);
}

// ---- The device -------------------------------------------------------------------------------

const Rgb flat_colour{0.30, 0.55, 0.20};
constexpr ibl::Vec3 mirror_direction{0.0, 0.0, -1.0};

struct Contents {
  asset::IblData sky;
  asset::IblData flat;
  double sky_build_ms = 0.0;
};

std::optional<Contents> buildContents() {
  ibl::IblSettings sky_settings;
  sky_settings.intensity = 0.8;
  auto sky_environment = ibl::skyEnvironment(sky_settings);
  if (!context.succeeded(sky_environment, "the procedural sky"))
    return std::nullopt;
  auto sky = ibl::buildContent(*sky_environment, sky_settings);
  if (!context.succeeded(sky, "buildIblData of the sky"))
    return std::nullopt;
  ibl::IblSettings flat_settings;
  flat_settings.intensity = 1.25;
  auto flat_environment = ibl::makeEnvironmentCube(flat_settings.face_size,
                                                   [](const ibl::Vec3 &) { return flat_colour; });
  if (!context.succeeded(flat_environment, "the flat environment"))
    return std::nullopt;
  auto flat = ibl::buildContent(*flat_environment, flat_settings);
  if (!context.succeeded(flat, "buildIblData of the flat environment"))
    return std::nullopt;
  return Contents{std::move(sky->data), std::move(flat->data), sky->build_ms};
}

void flatCase(Rig &rig, const Contents &contents) {
  auto scene = ibl::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, contents.flat,
                                  target_format);
  if (!context.succeeded(scene, "Scene::create (flat)"))
    return;
  const Case c{rig, *scene, contents.flat, rig.gpu.device_name, "flat"};
  const auto image = render(c, asset::kIdentityRotation);
  if (!image)
    return;
  checkUniformBands(c, *image, flat_colour);
  // The spheres of a flat environment: the contract with E = pi * L (the SH of a constant) and
  // the LUT, with the cube lookup reduced to a constant: a rotation that is not the identity.
  const auto turned = render(c, turn_about_y);
  if (turned)
    checkSphereCentres(c, *turned, turn_about_y,
                       {"flat env, 90 degrees about Y", ibl::column_count, {1e-4, 1e-3}});
  checkLutStrip(c, *image);
}

void skyCase(Rig &rig, const Contents &contents) {
  auto scene = ibl::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, contents.sky,
                                  target_format);
  if (!context.succeeded(scene, "Scene::create (sky)"))
    return;
  const Case c{rig, *scene, contents.sky, rig.gpu.device_name, "sky"};
  std::printf("%s: device=%s %s\n", test_name, c.device.c_str(), scene->summary().c_str());
  const auto identity = render(c, asset::kIdentityRotation);
  if (!identity)
    return;
  checkSharpness(c, *identity);
  checkLutStrip(c, *identity);
  checkOutputModes(c, *identity, asset::kIdentityRotation);
  // The environment turned a quarter about +Y: the centre of every sphere looks at -X.
  const auto quarter = render(c, turn_about_y);
  if (quarter) {
    checkSphereCentres(c, *quarter, turn_about_y,
                       {"90 degrees about Y", ibl::column_count, {5e-3, 1e-2}});
    checkRotationControl(c, *quarter, turn_about_y);
  }
  // The mirror direction at the centre of every sphere is the sun: the first two columns (a
  // trilinear lookup of the sun at fine levels) are the sun's radiance.
  const auto sun_rotation = rotationTaking(mirror_direction, ibl::sun_direction);
  const auto sun = render(c, sun_rotation);
  if (sun) {
    checkSphereCentres(c, *sun, sun_rotation, {"mirror direction on the sun", 2, {5e-3, 1e-2}});
    const ibl::SphereCell cell = ibl::sphereCell(target_size, 0, 0);
    const Spot spot = pixelOf(cell.centre);
    const Rgb centre = sun->at(spot.x, spot.y);
    context.check(centre[0] > 10.0, c.device +
                                        ": the metal mirror ball shows the sun at its "
                                        "centre: " +
                                        show(centre));
  }
  checkDiffuse(c, sun_rotation);
  checkDiffuse(c, turn_about_y);
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run, const Contents &contents) {
  const auto *plan = run.device.plan();
  if (plan == nullptr || !plan->enabledFeatures13().dynamicRendering) {
    std::printf("%s: device=%s SKIP reason=dynamicRendering is not available\n", test_name,
                run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  // The device must filter 32-bit floats linearly (optional in Vulkan) and render to
  // R32G32B32A32_SFLOAT: otherwise SKIP with the reason, never PASS.
  namespace ag = terreate::integration::asset_graphics;
  for (const asset::IblData *data : {&contents.sky, &contents.flat}) {
    const auto support = ibl::checkDeviceSupport(run.instance, run.candidate, *data);
    if (!support) {
      const bool capability =
          support.error().code() ==
              make_error_code(ag::IblUploadError::device_format_unsupported) ||
          support.error().code() ==
              make_error_code(ag::IblUploadError::linear_filter_unsupported) ||
          support.error().code() == make_error_code(ag::IblUploadError::array_layers_exceeded) ||
          support.error().code() == make_error_code(ag::IblUploadError::image_dimension_exceeded);
      if (!capability) {
        context.succeeded(support, "checkDeviceSupport");
        return gpu_loop::DeviceOutcome::failed;
      }
      std::printf("%s: device=%s SKIP reason=%s (%s)\n", test_name, run.device_name.c_str(),
                  support.error().code().message().c_str(), support.error().detail().c_str());
      return gpu_loop::DeviceOutcome::skipped;
    }
  }
  const auto target_properties =
      graphics::queryFormatProperties(run.instance, run.candidate, target_format);
  if (!target_properties ||
      !target_properties->supports(vk::ImageTiling::eOptimal,
                                   vk::FormatFeatureFlagBits2::eColorAttachment |
                                       vk::FormatFeatureFlagBits2::eTransferSrc)) {
    std::printf("%s: device=%s SKIP reason=R32G32B32A32_SFLOAT is not a colour attachment\n",
                test_name, run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const int failures_before = context.failures;
  Rig rig{run};
  if (!initRig(rig))
    return gpu_loop::DeviceOutcome::failed;
  flatCase(rig, contents);
  skyCase(rig, contents);
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() {
  const auto contents = buildContents();
  if (!contents)
    return EXIT_FAILURE;
  std::printf("%s: build_ms sky=%.1f (faces %u, %u levels)\n", test_name, contents->sky_build_ms,
              ibl::IblSettings{}.face_size, ibl::IblSettings{}.mip_count);
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "ibl_scene", "terreate-example-ibl-scene"},
      [&](gpu_loop::DeviceRun &run) { return exercise(run, *contents); });
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
