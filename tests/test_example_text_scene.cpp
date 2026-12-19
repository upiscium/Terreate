// The GPU half of examples/text without a window: the SAME scene code the example runs
// (examples/text/text_content.hpp and text_scene.hpp) drawn into a 640 x 480 R8G8B8A8_UNORM image
// on every usable device and read back. The example itself needs a window system and is SKIPped in
// the gate (example.text); this test is what exercises its atlases, its static and dynamic
// instances, its pipelines and its draw recording where there is none. What it cannot cover is the
// window path: the Swapchain, the resize, the presentation, the per-frame fences of the loop.
//
// Checked, per device:
//   - the content: five shapes, two atlases of two pages, the glyph count of the lines;
//   - the picture: the corner is the clear colour (mid grey); the centre of a solid glyph of every
//     static line is exactly the line's colour; the hole of a ring is the clear colour;
//   - sharpness (the point of the example): at 96 px the edge of a distance-field disc (baked at 32
//     px) is about one pixel wide, and the edge of the coverage disc stretched from the same bake
//     is clearly wider (it is blurred). The measure is the "edge spread" of one scan line over the
//     disc only: the sum of 4 t (1 - t) over its pixels (sdf 0.2 to 0.5, coverage about 2);
//   - the dynamic line: for three frame numbers every bit cell is a bar (1) or a ring (0), blended
//     with the alpha of the line's colour over the grey; the pool serves ONE buffer for every
//     frame;
//   - the UI path (#590, `--ui`): a UI laid out by Ui whose text is measured by the Asset-Ui
//     bridge and drawn by the same Scene; ink only inside the rectangles (see uiCase);
//   - with the FreeType Adapter: the fixture font through fontContent (msdf from the outlines,
//     advances from the metrics) drawn by the same Scene, with ink in every line;
//   - with the FreeType Adapter, the SHAPED path (#301 part 3, `--text`): "ABFG" shaped over the
//     TrueType fixture with the CFF fixture as fallback, placed by placeShaped and drawn by the
//     same Scene; the first glyph's quad is where placeShaped puts it, checked by pixel columns.
//   - with the FreeType, HarfBuzz and ICU Adapters, the BIDIRECTIONAL path (#560, `--bidi`): a
//   right
//     to left paragraph of a fixture font with Hebrew code points, wrapped inside the Hebrew run,
//     placed by placeBidiLayout and drawn by the same Scene (see bidiCase).
// The validation layer must be available and stay silent (tests/gpu_device_loop.hpp).
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>

#include "gpu_device_loop.hpp"
#include "text_scene.hpp"
#if defined(TERREATE_EXAMPLE_TEXT_UI)
#include "text_ui.hpp"
#endif
#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
#include "font_fixture_builder.hpp"
#include "text_font.hpp"
#include "text_shaped.hpp"
#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
#include "bidi_example_fixture.hpp"
#include "text_bidi.hpp"
#endif
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace te = text_example;

const char *test_name = "example.text_scene";

constexpr std::uint32_t width = 640;
constexpr std::uint32_t height = 480;
constexpr vk::Format target_format = vk::Format::eR8G8B8A8Unorm;
constexpr std::uint64_t wait_ns = 10'000'000'000;
constexpr float grey = 127.5F; // the clear colour 0.5 in 1/255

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

/// Everything per device that is not the scene: the offscreen target and a command pool.
struct Rig {
  gpu_loop::DeviceRun &gpu;
  std::unique_ptr<graphics::CommandPool> command_pool{};
  std::unique_ptr<graphics::Image> target{};
  std::unique_ptr<graphics::ImageView> view{};
  std::unique_ptr<te::Scene> scene{};
  /// Where the per-draw data lives for this rig (every case runs once per placement).
  te::ag::GlyphDataPlacement placement{};
  /// The name of the running case and every frame it read back, to compare the placements.
  std::string case_name;
  std::map<std::string, Image> images;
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
  return true;
}

te::SceneOptions sceneOptions(const Rig &rig) {
  te::SceneOptions options;
  options.placement = rig.placement;
  options.uniform_offset_alignment = static_cast<std::uint32_t>(
      rig.gpu.candidate.capabilities().properties.limits.minUniformBufferOffsetAlignment);
  return options;
}

const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

/// Records one frame of the example's scene into the target and the copy to the readback batch.
bool recordFrame(Rig &rig, const graphics::CommandBuffer &command, const te::DynamicLine &dynamic,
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
  const vk::ClearValue clear{vk::ClearColorValue{std::array<float, 4>{0.5F, 0.5F, 0.5F, 1.0F}}};
  rendering.color_attachments = {
      {&*rig.target, &*rig.view, vk::ImageLayout::eColorAttachmentOptimal,
       vk::AttachmentLoadOp::eClear, vk::AttachmentStoreOp::eStore, clear}};
  auto scope = graphics::recordBeginRendering(device, command, rendering);
  if (!context.succeeded(scope, "recordBeginRendering"))
    return false;
  const std::array<float, 2> viewport_px{static_cast<float>(width), static_cast<float>(height)};
  const bool set =
      context.succeeded(graphics::recordSetViewport(
                            device, command,
                            vk::Viewport{0.0F, 0.0F, viewport_px[0], viewport_px[1], 0.0F, 1.0F}),
                        "viewport") &&
      context.succeeded(
          graphics::recordSetScissor(device, command, vk::Rect2D{{0, 0}, {width, height}}),
          "scissor");
  // `uniform`: the per-draw numbers of this frame (the previous frame was waited for).
  const bool updated =
      set && context.succeeded(rig.scene->updateFrame(viewport_px), "Scene::updateFrame");
  const bool drawn = updated && context.succeeded(rig.scene->recordDraws(device, command, *scope,
                                                                         viewport_px, dynamic),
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

/// One frame of the example's per-frame flow: prepare the dynamic line, record, submit with a
/// fence of the frame's own, hand the buffer back with the receipt, wait, collect, read back.
std::optional<Image> renderFrame(Rig &rig, std::uint64_t frame) {
  auto &device = rig.gpu.device;
  auto dynamic = rig.scene->prepareDynamic(frame);
  if (!context.succeeded(dynamic, "prepareDynamic"))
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
  if (!recordFrame(rig, *command, *dynamic, *readback) ||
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
  if (!context.succeeded(rig.scene->releaseDynamic(*dynamic, *receipt), "releaseDynamic"))
    return std::nullopt;
  const auto waited = fence->wait(wait_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    // The GPU may still use the resources: do not destroy them.
    std::fprintf(stderr, "%s: validation=BLOCKED: the frame fence did not signal\n", test_name);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
  }
  const auto collected = rig.scene->collectDynamic(rig.serial);
  if (context.succeeded(collected, "collectDynamic"))
    context.check(collected->freed == 1 && collected->still_parked == 0,
                  "the completed frame's dynamic buffer is free again");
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
  rig.images[rig.case_name + "#" + std::to_string(frame)] = image;
  return image;
}

// ---- Looking at the picture -------------------------------------------------------------------

bool near(const Rgba8 &a, const std::array<float, 4> &expected, float tolerance) {
  for (std::size_t c = 0; c < 4; ++c) {
    if (std::fabs(static_cast<float>(a[c]) - expected[c]) > tolerance)
      return false;
  }
  return true;
}

std::string show(const Rgba8 &p) {
  return "(" + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]) +
         "," + std::to_string(p[3]) + ")";
}

/// Where the centre of a glyph pen-placed at `pen` (all shapes are centred in their 32 pixel
/// bitmap, 16 pixels from its left edge and 12 above the baseline at the bake size) lies in pixels.
struct Spot {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
};

/// A pen position: x along the line, y on the baseline.
struct Pen {
  float x = 0.0F;
  float y = 0.0F;
};

Spot centreOf(const Pen &pen, float em_pixels) {
  const float k = em_pixels / te::bake_em;
  return {static_cast<std::uint32_t>(std::floor(pen.x + (16.0F * k))),
          static_cast<std::uint32_t>(std::floor(pen.y - (12.0F * k)))};
}

float penOf(const te::TextRow &row, std::size_t index) {
  float pen = row.x;
  for (std::size_t i = 0; i < index; ++i)
    pen += row.glyphs[i].advance_em * row.em_pixels;
  return pen;
}

/// The expected pixel of an opaque glyph of `colour` over the grey.
std::array<float, 4> opaque(const std::array<std::uint8_t, 4> &colour) {
  return {static_cast<float>(colour[0]), static_cast<float>(colour[1]),
          static_cast<float>(colour[2]), 255.0F};
}

/// How spread out the edge of a disc is along one scan line, in pixels: the sum over the pixels
/// between the two x limits of 4 t (1 - t), where t is the pixel between the grey (0) and the line
/// colour (1) by the channel that differs most. A pixel half way is worth 1, a pixel that is grey
/// or the full colour is worth 0: a perfectly sharp edge is worth at most 1, a ramp over n pixels
/// about 2n/3.
float edgeSpread(const Image &image, std::uint32_t y, std::pair<std::uint32_t, std::uint32_t> xs,
                 const std::array<std::uint8_t, 4> &colour) {
  std::size_t channel = 0;
  for (std::size_t c = 1; c < 3; ++c) {
    if (std::fabs(static_cast<float>(colour[c]) - grey) >
        std::fabs(static_cast<float>(colour[channel]) - grey))
      channel = c;
  }
  const float span = static_cast<float>(colour[channel]) - grey;
  float spread = 0.0F;
  for (std::uint32_t x = xs.first; x < xs.second; ++x) {
    const float t =
        std::clamp((static_cast<float>(image.at(x, y)[channel]) - grey) / span, 0.0F, 1.0F);
    spread += 4.0F * t * (1.0F - t);
  }
  return spread;
}

// ---- The checks -------------------------------------------------------------------------------

void checkContent(const te::Scene &scene) {
  const te::SceneContent &content = scene.content();
  context.check(content.field.pages.size() == 2 && content.coverage.pages.size() == 2,
                "five 34 x 34 entries need two 104 x 40 pages");
  context.check(content.field.entries.size() == 5 && content.coverage.entries.size() == 5,
                "five shapes in each atlas");
  context.check(scene.glyphCount() == 6 * 5 + 8, "six lines of five glyphs and eight bits");
  context.check(scene.atlasCount() == 2 && scene.kinds() == "sdf,coverage",
                "two atlases, sdf and coverage");
}

/// The static lines: a solid glyph is the line's colour at its centre, a ring is a hole.
void checkStaticLines(const Image &image, const te::SceneContent &content) {
  context.check(near(image.at(0, 0), {grey, grey, grey, 255.0F}, 1.5F),
                "the corner is the clear colour, " + show(image.at(0, 0)));
  for (const te::TextRow &row : content.rows) {
    for (std::size_t g = 0; g < row.glyphs.size(); ++g) {
      const Spot spot = centreOf({penOf(row, g), row.y}, row.em_pixels);
      const Rgba8 pixel = image.at(spot.x, spot.y);
      const bool ring = row.glyphs[g].glyph == te::shapeKey(te::Shape::ring);
      const std::string where = "row at y=" + std::to_string(static_cast<int>(row.y)) + " em " +
                                std::to_string(static_cast<int>(row.em_pixels)) + " glyph " +
                                std::to_string(g) + " " + show(pixel);
      if (ring)
        context.check(near(pixel, {grey, grey, grey, 255.0F}, 1.5F),
                      "the hole of a ring: " + where);
      else
        context.check(near(pixel, opaque(row.color), 1.5F),
                      "the glyph is the line colour: " + where);
    }
  }
}

/// The point of the example: a distance field stays sharp when it is magnified, a raster blurs.
void checkSharpness(const Image &image, const te::SceneContent &content,
                    const std::string &device) {
  const te::TextRow *field = nullptr;
  const te::TextRow *coverage = nullptr;
  for (const te::TextRow &row : content.rows) {
    if (row.em_pixels != 96.0F)
      continue;
    (row.atlas == te::AtlasSlot::field ? field : coverage) = &row;
  }
  if (!context.check(field != nullptr && coverage != nullptr, "a field and a coverage line at 96"))
    return;
  // The disc is glyph 2; its radius is 12 bake pixels, 36 at 96 px per em.
  const auto width_of = [&](const te::TextRow &row) {
    const Spot spot = centreOf({penOf(row, 2), row.y}, row.em_pixels);
    return edgeSpread(image, spot.y, {spot.x + 20, spot.x + 50}, row.color);
  };
  const float sharp = width_of(*field);
  const float blurred = width_of(*coverage);
  std::printf("%s: measure device=%s edge-spread sdf96=%.2f coverage96=%.2f\n", test_name,
              device.c_str(), static_cast<double>(sharp), static_cast<double>(blurred));
  context.check(sharp <= 1.5F, device + ": the distance field edge is about one pixel wide: " +
                                   std::to_string(sharp));
  context.check(blurred >= 1.5F * sharp && blurred >= 1.5F,
                device + ": the stretched coverage edge is wider: " + std::to_string(blurred));
}

/// The dynamic line: bit cell i is a bar (1) or a ring (0) blended with the alpha of the colour.
void checkCounter(const Image &image, const te::CounterLine &line, std::uint64_t frame) {
  const float alpha = static_cast<float>(line.color[3]) / 255.0F;
  const std::array<float, 4> ink{
      (static_cast<float>(line.color[0]) * alpha) + (grey * (1.0F - alpha)),
      (static_cast<float>(line.color[1]) * alpha) + (grey * (1.0F - alpha)),
      (static_cast<float>(line.color[2]) * alpha) + (grey * (1.0F - alpha)), 255.0F};
  float pen = line.x;
  for (std::uint32_t i = 0; i < line.bits; ++i) {
    const bool set = (((frame >> (line.bits - 1U - i)) & 1U) != 0U);
    const Spot spot = centreOf({pen, line.y}, line.em_pixels);
    const Rgba8 pixel = image.at(spot.x, spot.y);
    context.check(near(pixel, set ? ink : std::array<float, 4>{grey, grey, grey, 255.0F}, 3.0F),
                  "frame " + std::to_string(frame) + " bit " + std::to_string(i) +
                      (set ? " is a bar " : " is a ring ") + show(pixel));
    pen += line.advance_em * line.em_pixels;
  }
}

/// A line drawn from a font has ink in its band.
void checkInk(const Image &image, const te::TextRow &row, const std::string &device) {
  std::size_t ink = 0;
  const auto top = static_cast<std::uint32_t>(std::max(0.0F, row.y - row.em_pixels));
  const auto bottom = static_cast<std::uint32_t>(std::min(static_cast<float>(height - 1U), row.y));
  for (std::uint32_t y = top; y <= bottom; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      if (!near(image.at(x, y), {grey, grey, grey, 255.0F}, 8.0F))
        ++ink;
    }
  }
  context.check(ink > 100, device + ": the line at y=" + std::to_string(static_cast<int>(row.y)) +
                               " has ink: " + std::to_string(ink));
}

// ---- The device -------------------------------------------------------------------------------

void handBuiltCase(Rig &rig) {
  rig.case_name = "hand-built";
  auto content = te::handBuiltContent();
  if (!context.succeeded(content, "handBuiltContent"))
    return;
  auto scene = te::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue,
                                 std::move(*content), target_format, sceneOptions(rig));
  if (!context.succeeded(scene, "Scene::create"))
    return;
  rig.scene = std::make_unique<te::Scene>(std::move(*scene));
  checkContent(*rig.scene);
  // Frames 5, 6 and 170 (10101010): the pool must serve one buffer for all of them.
  const std::array<std::uint64_t, 3> frames{5, 6, 170};
  for (const std::uint64_t frame : frames) {
    const auto image = renderFrame(rig, frame);
    if (!image)
      return;
    checkCounter(*image, rig.scene->content().counter, frame);
    if (frame == frames[0]) {
      checkStaticLines(*image, rig.scene->content());
      checkSharpness(*image, rig.scene->content(), rig.gpu.device_name);
    }
  }
  const auto statistics = rig.scene->poolStatistics();
  context.check(statistics.created_count == 1 && statistics.reused_count == 2 &&
                    statistics.leased_count == 0,
                "one dynamic buffer created and reused for the other two frames");
  rig.scene.reset();
}

#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
// The optional font path of the example: the test font of the FreeType Adapter tests, with the
// glyphs A to E, goes through fontContent and the same Scene.
void fontCase(Rig &rig) {
  rig.case_name = "font";
  namespace fx = terreate::tests::fontfixture;
  const fx::Bytes font = fx::build();
  auto content = te::fontContent(fx::view(font), "fixture.ttf", "ABCDE");
  if (!context.succeeded(content, "fontContent"))
    return;
  context.check(content->field.kind == terreate::asset::GlyphRasterKind::msdf &&
                    content->coverage.kind == terreate::asset::GlyphRasterKind::coverage,
                "the font path makes an msdf atlas and a coverage atlas");
  auto scene = te::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue,
                                 std::move(*content), target_format, sceneOptions(rig));
  if (!context.succeeded(scene, "Scene::create (font)"))
    return;
  rig.scene = std::make_unique<te::Scene>(std::move(*scene));
  context.check(rig.scene->kinds() == "msdf,coverage", "the font scene draws msdf and coverage");
  const auto image = renderFrame(rig, 1);
  if (image) {
    for (const te::TextRow &row : rig.scene->content().rows)
      checkInk(*image, row, rig.gpu.device_name);
  }
  rig.scene.reset();
}

/// The first glyph of a shaped line: a solid rectangle (the 'A' of the fixture) whose quad is where
/// placeShaped put it. The quad is the pen plus the bearings of the atlas entry, as wide and tall
/// as its content; the pixels just outside are the clear colour, the first and last inside are the
/// line colour. The fixture's 'A' is 128..640 by 0..768 of 1024 units: 4 px right of the pen,
/// 16 px wide and 24 px tall at 32 px per em.
void checkFirstQuad(const Image &image, const te::TextRow &row,
                    const terreate::integration::asset_graphics::GlyphPlacement &first,
                    const te::SceneContent &content) {
  const terreate::asset::GlyphKey key = first.glyph;
  const terreate::asset::GlyphAtlasEntry *entry = nullptr;
  for (const auto &candidate : content.coverage.entries) {
    if (candidate.raster.glyph == key)
      entry = &candidate;
  }
  if (!context.check(entry != nullptr, "the first glyph has an atlas entry"))
    return;
  context.check(entry->bearing_x_px == 4 && entry->bearing_y_px == -24 && entry->content.w == 16 &&
                    entry->content.h == 24,
                "the fixture 'A' is 16 x 24 px at 4 px from the pen at 32 px per em");
  const auto left = static_cast<std::int64_t>(first.x) + entry->bearing_x_px;
  const auto top = static_cast<std::int64_t>(first.y) + entry->bearing_y_px;
  const auto right = left + static_cast<std::int64_t>(entry->content.w);
  const auto bottom = top + static_cast<std::int64_t>(entry->content.h);
  const auto pixel = [&](std::int64_t x, std::int64_t y) {
    return image.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
  };
  const std::int64_t mid_x = (left + right) / 2;
  const std::int64_t mid_y = (top + bottom) / 2;
  const std::array<float, 4> clear{grey, grey, grey, 255.0F};
  const std::array<float, 4> ink = opaque(row.color);
  context.check(near(pixel(left - 1, mid_y), clear, 1.5F), "the column left of the quad is clear");
  context.check(near(pixel(left, mid_y), ink, 1.5F), "the first column of the quad is the ink");
  context.check(near(pixel(right - 1, mid_y), ink, 1.5F), "the last column of the quad is the ink");
  context.check(near(pixel(right, mid_y), clear, 1.5F), "the column right of the quad is clear");
  context.check(near(pixel(mid_x, top - 1), clear, 1.5F), "the row above the quad is clear");
  context.check(near(pixel(mid_x, top), ink, 1.5F), "the first row of the quad is the ink");
  context.check(near(pixel(mid_x, bottom - 1), ink, 1.5F), "the last row of the quad is the ink");
  context.check(near(pixel(mid_x, bottom), clear, 1.5F), "the row below the quad is clear");
}

// The shaped path of the example (--text): "ABFG" shaped over the TrueType fixture (requested) with
// the CFF fixture as the fallback for F and G (text_shaped.hpp), drawn by the same Scene. The
// checks: the rows hold the placements of placeShaped as an independent call makes them; every
// shaped line has ink; and the FIRST glyph of the exact coverage line (rounded pen) is a solid
// quad whose pixel columns and rows are where placeShaped says: the pen x plus the 'A' bearing
// (4 px at 32 px per em) for the width of the bitmap (16 px), 24 px tall above the baseline.
void shapedCase(Rig &rig) {
  rig.case_name = "shaped";
  namespace fx = terreate::tests::fontfixture;
  namespace ag = terreate::integration::asset_graphics;
  const fx::Bytes truetype = fx::build();
  const fx::Bytes cff = fx::buildCff();
  te::Shaping shaping;
  const std::array<te::FontFile, 2> files{
      {{fx::view(truetype), "fixture.ttf"}, {fx::view(cff), "fixture.otf"}}};
  if (!context.succeeded(te::openShaping(files, shaping), "openShaping"))
    return;
  constexpr std::string_view text = "ABFG";
  auto content = te::shapedContent(shaping, text, terreate::asset::kScriptLatn, 48.0F, "fixtures");
  if (!context.succeeded(content, "shapedContent"))
    return;
  const auto shaped = te::shapeWith(shaping, text, terreate::asset::kScriptLatn);
  if (!context.succeeded(shaped, "shapeWith"))
    return;
  // The exact coverage row: its placements are rounded to whole pixels (half up).
  const te::TextRow *exact = nullptr;
  for (const te::TextRow &row : content->rows) {
    if (row.atlas == te::AtlasSlot::coverage && row.em_pixels == te::bake_em)
      exact = &row;
  }
  if (!context.check(exact != nullptr && exact->placed && exact->placed->size() == 4,
                     "the shaped content has an exact coverage row of four placements"))
    return;
  const std::vector<ag::GlyphPlacement> placed =
      exact->placed.value_or(std::vector<ag::GlyphPlacement>{});
  std::vector<ag::GlyphPlacement> expected;
  const ag::PlaceOptions options(ag::PenOrigin{exact->x, exact->y}, te::bake_em, exact->color,
                                 ag::PenRounding::round_pen_to_pixel);
  if (!context.succeeded(ag::placeShaped(*shaped, shaping.set, options, expected), "placeShaped"))
    return;
  context.check(expected.size() == 4 && std::equal(expected.begin(), expected.end(), placed.begin(),
                                                   [](const auto &a, const auto &b) {
                                                     return a.glyph == b.glyph && a.x == b.x &&
                                                            a.y == b.y &&
                                                            a.em_pixels == b.em_pixels &&
                                                            a.color == b.color;
                                                   }),
                "the example's placements are those of placeShaped");
  context.check(expected[2].glyph.font == terreate::asset::FontId{2} &&
                    expected[0].glyph.font == terreate::asset::FontId{1},
                "F is drawn from the fallback font, A from the requested one");
  const te::SceneContent saved = *content;
  auto scene = te::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue,
                                 std::move(*content), target_format, sceneOptions(rig));
  if (!context.succeeded(scene, "Scene::create (shaped)"))
    return;
  rig.scene = std::make_unique<te::Scene>(std::move(*scene));
  const auto image = renderFrame(rig, 1);
  if (image) {
    for (const te::TextRow &row : saved.rows)
      checkInk(*image, row, rig.gpu.device_name);
    checkFirstQuad(*image, *exact, placed.front(), saved);
  }
  rig.scene.reset();
}

#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
/// The pixels of a glyph quad that is a solid box (a fixture glyph): the pen plus the bearings of
/// the atlas entry, its content wide and tall. The first and last pixel inside are the ink, the
/// pixels just outside are the clear colour.
void checkQuad(const Image &image, const std::array<std::uint8_t, 4> &colour,
               const terreate::integration::asset_graphics::GlyphPlacement &glyph,
               const te::SceneContent &content) {
  const terreate::asset::GlyphAtlasEntry *entry = nullptr;
  for (const auto &candidate : content.coverage.entries) {
    if (candidate.raster.glyph == glyph.glyph)
      entry = &candidate;
  }
  if (!context.check(entry != nullptr, "the glyph has an atlas entry"))
    return;
  const auto left = static_cast<std::int64_t>(glyph.x) + entry->bearing_x_px;
  const auto top = static_cast<std::int64_t>(glyph.y) + entry->bearing_y_px;
  const auto right = left + static_cast<std::int64_t>(entry->content.w);
  const auto bottom = top + static_cast<std::int64_t>(entry->content.h);
  const auto pixel = [&](std::int64_t x, std::int64_t y) {
    return image.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
  };
  const std::int64_t mid_x = (left + right) / 2;
  const std::int64_t mid_y = (top + bottom) / 2;
  const std::array<float, 4> clear{grey, grey, grey, 255.0F};
  const std::array<float, 4> ink = opaque(colour);
  context.check(near(pixel(left - 1, mid_y), clear, 1.5F), "the column left of the quad is clear");
  context.check(near(pixel(left, mid_y), ink, 1.5F), "the first column of the quad is the ink");
  context.check(near(pixel(right - 1, mid_y), ink, 1.5F), "the last column of the quad is the ink");
  context.check(near(pixel(right, mid_y), clear, 1.5F), "the column right of the quad is clear");
  context.check(near(pixel(mid_x, top - 1), clear, 1.5F), "the row above the quad is clear");
  context.check(near(pixel(mid_x, top), ink, 1.5F), "the first row of the quad is the ink");
  context.check(near(pixel(mid_x, bottom - 1), ink, 1.5F), "the last row of the quad is the ink");
  context.check(near(pixel(mid_x, bottom), clear, 1.5F), "the row below the quad is clear");
}

/// One glyph of a laid-out paragraph in placement order (line after line, segments in visual
/// order): the line, the glyph's cluster (a byte offset of the text) and its glyph id.
struct Placed {
  std::size_t line = 0;
  std::uint32_t cluster = 0;
  std::uint32_t glyph = 0;
};

std::vector<Placed> placementOrder(const terreate::asset::ShapeResult &shaped,
                                   const terreate::asset::BidiTextLayout &layout) {
  std::vector<Placed> order;
  for (std::size_t line = 0; line < layout.lines.size(); ++line) {
    for (const auto &segment : layout.lines[line].segments) {
      for (std::uint32_t g = segment.glyph_begin; g < segment.glyph_end; ++g)
        order.push_back({line, shaped.glyphs[g].cluster, shaped.glyphs[g].glyph.glyph.value});
    }
  }
  return order;
}

/// The glyphs of one line with the given cluster, ordered by the x of their placement, left to
/// right. `skip` leaves out one cluster (the hanging space).
struct Visual {
  std::vector<std::uint32_t> clusters{};
  std::vector<std::uint32_t> glyphs{};
};

Visual visualOrder(const std::vector<Placed> &order,
                   const std::vector<terreate::integration::asset_graphics::GlyphPlacement> &placed,
                   std::size_t line, std::uint32_t skip) {
  std::vector<std::size_t> indices;
  for (std::size_t i = 0; i < order.size(); ++i) {
    if (order[i].line == line && order[i].cluster != skip)
      indices.push_back(i);
  }
  std::ranges::sort(indices,
                    [&](std::size_t a, std::size_t b) { return placed[a].x < placed[b].x; });
  Visual visual;
  for (const std::size_t i : indices) {
    visual.clusters.push_back(order[i].cluster);
    visual.glyphs.push_back(order[i].glyph);
  }
  return visual;
}

// The bidirectional path of the example (--bidi, text_bidi.hpp): a right to left paragraph of
// three Hebrew words (with a bracket pair in the second) and "AB", wrapped at 320 px, drawn by the
// same Scene. THE FONT IS THE FIXTURE FONT because no font file with Hebrew or Arabic glyphs is
// available to the tests (tests/bidi_example_fixture.hpp: a replacement cmap onto the boxes of the
// fixture). What is checked, at the placement level (the example's rows against an independent
// call of the library functions the example chains) and in the picture:
//   - the paragraph is right to left (level 1) and wraps INSIDE the Hebrew run: the first line
//     holds the first two words (the logically first ones), the second the third word and "AB";
//   - visual order: the first Hebrew letter is the rightmost glyph of the first line and ends at
//     the right edge of the box (BidiAlignment::start), the glyph ids of the second word run the
//     way mirroring and rule L2 say (the brackets swap), the hanging space is LEFT of the ink; in
//     the second line "AB" (level 2) is left of the rest and keeps its own order;
//   - the rows hold exactly the placements of an independent resolveBidi, shapeBidiText,
//     lineBreakOpportunities, layoutBidiLines and placeBidiLayout;
//   - every line of both rows has ink, and the quad of the first letter in the exact coverage row
//     is a solid box where the placement says;
//   - `--rtl` changes the paragraph level of a text that begins with a Latin letter.
// What this cannot cover: a real font (joining, marks, other scripts), a wrap width that no word
// fits, the window path.
void bidiCase(Rig &rig) {
  rig.case_name = "bidi";
  namespace fx = terreate::tests::fontfixture;
  namespace ag = terreate::integration::asset_graphics;
  namespace asset = terreate::asset;
  namespace icu = terreate::adapter::asset_icu;
  namespace hbz = terreate::adapter::asset_harfbuzz;
  const fx::Bytes font = bidi_example_fixture::font();
  te::BidiShaping shaping;
  const std::array<te::FontFile, 1> files{{{fx::view(font), "bidi-fixture.ttf"}}};
  if (!context.succeeded(te::openBidiShaping(files, shaping), "openBidiShaping"))
    return;
  const std::string_view text = bidi_example_fixture::paragraph;
  constexpr float em = 24.0F;
  constexpr float wrap = 320.0F;
  auto content = te::bidiContent(shaping, text, false, {em, wrap}, "fixture");
  if (!context.succeeded(content, "bidiContent"))
    return;
  if (!context.check(content->rows.size() == 2 && content->rows[0].atlas == te::AtlasSlot::field &&
                         content->rows[1].atlas == te::AtlasSlot::coverage &&
                         content->rows[0].placed && content->rows[1].placed,
                     "the bidi content is a field row and a coverage row with placements"))
    return;

  // The independent chain: the same library functions called here, with the example's inputs.
  if (!shaping.harfbuzz) {
    context.check(false, "the bidi shaping has a HarfBuzz shaper");
    return;
  }
  const asset::ShapeLimits limits = asset::defaultShapeLimits();
  icu::BidiResult levels;
  if (!context.succeeded(
          icu::resolveBidi(text,
                           {icu::ParagraphDirection::auto_first_strong, asset::Utf8Policy::error},
                           limits, levels),
          "resolveBidi"))
    return;
  std::vector<asset::BidiParagraph> paragraphs;
  paragraphs.reserve(levels.paragraphs.size());
  for (const icu::BidiParagraph &paragraph : levels.paragraphs)
    paragraphs.push_back({paragraph.text_begin, paragraph.text_end, paragraph.base_level});
  const auto hebrew = asset::makeScriptTag("Hebr");
  if (!context.succeeded(hebrew, "makeScriptTag"))
    return;
  const asset::ShapeRequest request(text, asset::FontId{1}, asset::Direction::ltr, *hebrew,
                                    asset::LanguageTag{}, {}, asset::Utf8Policy::error,
                                    asset::MissingCoverage::notdef);
  auto selector = [](char32_t codepoint, asset::FontId requested, const asset::FontSet &set) {
    return asset::selectFallbackByCoverage(codepoint, requested, set);
  };
  const auto shaped = asset::shapeBidiText(
      request, levels.runs, shaping.base.set, asset::FallbackSelector::bind(selector),
      asset::ShaperView::bind(*shaping.harfbuzz), hbz::HarfbuzzShaper::capabilities(), limits);
  if (!context.succeeded(shaped, "shapeBidiText"))
    return;
  std::vector<asset::BreakOpportunity> breaks;
  if (!context.succeeded(
          icu::lineBreakOpportunities(
              text,
              {asset::LanguageTag{}, icu::LineBreakStrictness::normal, asset::Utf8Policy::error},
              limits, breaks),
          "lineBreakOpportunities"))
    return;
  const auto layoutAt = [&](float size) {
    return asset::layoutBidiLines(
        *shaped, text, asset::Utf8Policy::error, paragraphs, breaks, shaping.base.set,
        {wrap, asset::BidiAlignment::start, size, asset::LineHeight::fromFonts(),
         asset::OverflowPolicy::allow, 1024},
        limits);
  };
  const auto field_layout = layoutAt(em);
  const auto exact_layout = layoutAt(te::bake_em);
  if (!context.succeeded(field_layout, "layoutBidiLines (field)") ||
      !context.succeeded(exact_layout, "layoutBidiLines (exact)"))
    return;
  const auto expectedAt = [&](const asset::BidiTextLayout &layout, const te::TextRow &row,
                              ag::PenRounding rounding) {
    std::vector<ag::GlyphPlacement> out;
    const ag::PlaceLayoutOptions options(ag::LayoutOrigin{row.x, row.y}, row.color, rounding);
    context.succeeded(ag::placeBidiLayout(*shaped, layout, shaping.base.set, options, out),
                      "placeBidiLayout");
    return out;
  };
  const te::TextRow &field_row = content->rows[0];
  const te::TextRow &exact_row = content->rows[1];
  context.check(field_row.y == 10.0F && exact_row.y == 10.0F + field_layout->height_px + 20.0F,
                "the exact row starts below the field row's layout box");
  const auto same = [](const std::vector<ag::GlyphPlacement> &a,
                       const std::vector<ag::GlyphPlacement> &b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](const auto &x, const auto &y) {
             return x.glyph == y.glyph && x.x == y.x && x.y == y.y && x.em_pixels == y.em_pixels &&
                    x.color == y.color;
           });
  };
  const auto expected_field = expectedAt(*field_layout, field_row, ag::PenRounding::none);
  const auto expected_exact =
      expectedAt(*exact_layout, exact_row, ag::PenRounding::round_pen_to_pixel);
  context.check(same(expected_field, field_row.placed.value_or(std::vector<ag::GlyphPlacement>{})),
                "the example's field row is the placeBidiLayout of the independent chain");
  context.check(same(expected_exact, exact_row.placed.value_or(std::vector<ag::GlyphPlacement>{})),
                "the example's exact row is the placeBidiLayout of the independent chain");

  // The structure of the exact layout (32 px per em: a letter 32 px, a space 16 px).
  const std::vector<ag::GlyphPlacement> placed =
      exact_row.placed.value_or(std::vector<ag::GlyphPlacement>{});
  const auto order = placementOrder(*shaped, *exact_layout);
  if (!context.check(
          exact_layout->lines.size() == 2 && order.size() == placed.size() &&
              shaped->runs.size() == 2 && shaped->runs[0].bidi_level == 1 &&
              shaped->runs[1].bidi_level == 2,
          "two lines; a level 1 run of Hebrew and spaces and a level 2 run of Latin: lines " +
              std::to_string(exact_layout->lines.size()) + " order " +
              std::to_string(order.size()) + "/" + std::to_string(placed.size()) + " runs " +
              std::to_string(shaped->runs.size())))
    return;
  const asset::BidiLine &first = exact_layout->lines[0];
  const asset::BidiLine &second = exact_layout->lines[1];
  context.check(first.paragraph_level == 1 && second.paragraph_level == 1,
                "the paragraph is right to left (the first strong character is Hebrew)");
  context.check(
      first.text_begin == 0 && first.text_end == 18 && second.text_begin == 18 &&
          second.text_end == text.size(),
      "the line breaks inside the Hebrew run: the first two words, then the third and AB");
  context.check(first.segments.size() == 1 && first.segments[0].level == 1 &&
                    second.segments.size() == 2 && second.segments[0].level == 2 &&
                    second.segments[1].level == 1,
                "the first line is one segment; in the second the level 2 'AB' comes first (left)");
  const float right_edge = exact_row.x + wrap;
  const auto nearly = [](float a, float b) { return std::fabs(a - b) < 0.01F; };
  const auto glyph_at = [&](std::size_t line, std::uint32_t cluster) -> const ag::GlyphPlacement * {
    for (std::size_t i = 0; i < order.size(); ++i) {
      if (order[i].line == line && order[i].cluster == cluster)
        return &placed[i];
    }
    return nullptr;
  };
  // Line 1: the clusters of the ink, left to right, decrease (rule L2 for an all level 1 line), and
  // the glyph ids of the second word (clusters 7 to 16) are, left to right, bet, the mirrored ')'
  // (the glyph of '('), gimel, the mirrored '(' (the glyph of ')'), alef, bet.
  const Visual line1 = visualOrder(order, placed, 0, 17);
  const std::vector<std::uint32_t> clusters1{15, 14, 12, 11, 9, 7, 6, 4, 2, 0};
  context.check(
      line1.clusters == clusters1,
      "line 1: the logically first word is the rightmost, clusters decrease to the right");
  const std::vector<std::uint32_t> word2{
      bidi_example_fixture::glyph_bet,   bidi_example_fixture::glyph_open,
      bidi_example_fixture::glyph_gimel, bidi_example_fixture::glyph_close,
      bidi_example_fixture::glyph_alef,  bidi_example_fixture::glyph_bet};
  context.check(line1.glyphs.size() == 10 &&
                    std::equal(word2.begin(), word2.end(), line1.glyphs.begin()),
                "line 1: the brackets of the right to left word are mirrored by the shaper");
  const ag::GlyphPlacement *alef = glyph_at(0, 0);
  const ag::GlyphPlacement *hang = glyph_at(0, 17);
  if (context.check(alef != nullptr && hang != nullptr,
                    "line 1 has its first letter and its space")) {
    context.check(
        nearly(alef->x + te::bake_em, right_edge),
        "line 1 is aligned to the right edge: the first letter ends at the box's right edge");
    context.check(nearly(first.width_px, 304.0F) && nearly(first.hang_width_px, 16.0F),
                  "line 1: 304 px of ink and a 16 px hanging space");
    const ag::GlyphPlacement *leftmost = glyph_at(0, 15);
    context.check(leftmost != nullptr && nearly(leftmost->x - hang->x, 16.0F),
                  "the hanging space is LEFT of the ink in a right to left paragraph");
  }
  // Line 2: A, B, the space, then the third word from its last letter to its first.
  const Visual line2 = visualOrder(order, placed, 1, UINT32_MAX);
  const std::vector<std::uint32_t> clusters2{25, 26, 24, 22, 20, 18};
  context.check(
      line2.clusters == clusters2,
      "line 2: AB (level 2) keeps its order at the left, the Hebrew word is at the right");
  const ag::GlyphPlacement *gimel = glyph_at(1, 18);
  context.check(gimel != nullptr && nearly(gimel->x + te::bake_em, right_edge),
                "line 2 is aligned to the right edge too");

  // The picture.
  const te::SceneContent saved = *content;
  auto scene = te::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue,
                                 std::move(*content), target_format, sceneOptions(rig));
  if (!context.succeeded(scene, "Scene::create (bidi)"))
    return;
  rig.scene = std::make_unique<te::Scene>(std::move(*scene));
  const auto image = renderFrame(rig, 1);
  if (image) {
    // Every line of both rows has ink in its band (the fixture glyphs stand above the baseline).
    const std::array<std::pair<const te::TextRow *, const asset::BidiTextLayout *>, 2> rows{
        {{&saved.rows[0], &*field_layout}, {&saved.rows[1], &*exact_layout}}};
    for (const auto &[row, layout] : rows) {
      for (const asset::BidiLine &line : layout->lines) {
        te::TextRow band;
        band.y = row->y + line.baseline_y_px;
        band.em_pixels = layout->em_pixels;
        checkInk(*image, band, rig.gpu.device_name);
      }
    }
    // The first letter of the exact row (a solid box) is where its placement says.
    if (alef != nullptr)
      checkQuad(*image, exact_row.color, *alef, saved);
  }
  rig.scene.reset();

  // `--rtl`: a text that starts with a Latin letter is left to right by itself and right to left
  // when forced.
  constexpr std::string_view latin_first = "AB אבג";
  const auto automatic = te::shapeBidiParagraphs(shaping, latin_first, false);
  const auto forced = te::shapeBidiParagraphs(shaping, latin_first, true);
  if (context.succeeded(automatic, "shapeBidiParagraphs (auto)") &&
      context.succeeded(forced, "shapeBidiParagraphs (rtl)")) {
    context.check(automatic->paragraphs.size() == 1 && automatic->paragraphs[0].base_level == 0 &&
                      forced->paragraphs.size() == 1 && forced->paragraphs[0].base_level == 1,
                  "the first strong character decides, and --rtl forces level 1");
  }
}
#endif

#endif

/// Every case with the per-draw data in `placement`; the frames read back are left in `rig.images`.
#if defined(TERREATE_EXAMPLE_TEXT_UI)
// `--ui` (#590): the UI laid out by Ui, its text measured by the Asset-Ui bridge and drawn by the
// same Scene. The ink of every box is inside its rectangle, the rest of the UI area is the clear
// colour, and every line of text has ink (the CPU half is example.text_ui).
void uiCase(Rig &rig) {
  rig.case_name = "ui";
  auto built = te::uiContent();
  if (!context.succeeded(built, "uiContent"))
    return;
  const std::vector<te::UiBox> boxes = built->boxes;
  auto scene = te::Scene::create(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue,
                                 std::move(built->content), target_format, sceneOptions(rig));
  if (!context.succeeded(scene, "Scene::create (ui)"))
    return;
  rig.scene = std::make_unique<te::Scene>(std::move(*scene));
  const auto image = renderFrame(rig, 1);
  if (image) {
    // The counter line of the Scene is below the UI; look only above it.
    const std::uint32_t area_bottom = 430;
    std::vector<std::size_t> ink(boxes.size(), 0);
    std::size_t outside = 0;
    for (std::uint32_t y = 0; y < area_bottom; ++y) {
      for (std::uint32_t x = 0; x < width; ++x) {
        if (near(image->at(x, y), {grey, grey, grey, 255.0F}, 8.0F))
          continue;
        bool in_a_box = false;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
          const auto &r = boxes[i].rect;
          if (static_cast<float>(x) >= r.min.x && static_cast<float>(x) < r.max.x &&
              static_cast<float>(y) >= r.min.y && static_cast<float>(y) < r.max.y) {
            ++ink[i];
            in_a_box = true;
          }
        }
        if (!in_a_box)
          ++outside;
      }
    }
    context.check(outside == 0, rig.gpu.device_name +
                                    ": no ink outside the rectangles of the UI: " +
                                    std::to_string(outside) + " pixels");
    for (std::size_t i = 0; i < boxes.size(); ++i)
      context.check(ink[i] > 100 * boxes[i].lines,
                    rig.gpu.device_name + ": the box " + boxes[i].name + " has ink in " +
                        std::to_string(boxes[i].lines) + " line(s): " + std::to_string(ink[i]));
    // Each line of the paragraph has ink in its own band of the rectangle.
    const te::UiBox &paragraph = boxes[1];
    for (std::size_t line = 0; line < paragraph.lines; ++line) {
      const auto top = static_cast<std::uint32_t>(paragraph.rect.min.y) +
                       (24U * static_cast<std::uint32_t>(line));
      std::size_t in_band = 0;
      for (std::uint32_t y = top; y < top + 24U; ++y)
        for (std::uint32_t x = 0; x < width; ++x)
          if (!near(image->at(x, y), {grey, grey, grey, 255.0F}, 8.0F))
            ++in_band;
      context.check(in_band > 100, rig.gpu.device_name + ": line " + std::to_string(line) +
                                       " of the paragraph has ink: " + std::to_string(in_band));
    }
  }
  rig.scene.reset();
}
#endif

bool runPlacement(te::ag::GlyphDataPlacement placement, Rig &rig) {
  rig.placement = placement;
  if (!initRig(rig))
    return false;
  handBuiltCase(rig);
#if defined(TERREATE_EXAMPLE_TEXT_UI)
  uiCase(rig);
#endif
#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
  fontCase(rig);
  shapedCase(rig);
#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
  bidiCase(rig);
#endif
#endif
  return true;
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  const auto *plan = run.device.plan();
  if (plan == nullptr || !plan->enabledFeatures13().dynamicRendering) {
    std::printf("%s: device=%s SKIP reason=dynamicRendering is not available\n", test_name,
                run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const int failures_before = context.failures;
  // The standard placement (`uniform`, which examples/text uses) and the push-constant one: every
  // case is checked against its expectations in both, and the frames of the two must be the same
  // image, pixel for pixel (the shaders do the same arithmetic on the same numbers).
  Rig uniform_rig{run};
  Rig push_rig{run};
  if (!runPlacement(te::ag::GlyphDataPlacement::uniform, uniform_rig) ||
      !runPlacement(te::ag::GlyphDataPlacement::push, push_rig))
    return gpu_loop::DeviceOutcome::failed;
  context.check(!uniform_rig.images.empty() && uniform_rig.images.size() == push_rig.images.size(),
                run.device_name + ": both placements read back the same frames");
  for (const auto &[name, uniform_image] : uniform_rig.images) {
    const auto push_image = push_rig.images.find(name);
    if (!context.check(push_image != push_rig.images.end(),
                       run.device_name + ": " + name + ": the push placement has this frame"))
      continue;
    std::size_t differing = 0;
    int worst = 0;
    for (std::size_t i = 0; i < uniform_image.pixels.size(); ++i) {
      for (std::size_t c = 0; c < 4; ++c) {
        const int d = std::abs(static_cast<int>(uniform_image.pixels[i][c]) -
                               static_cast<int>(push_image->second.pixels[i][c]));
        if (d != 0)
          ++differing;
        worst = std::max(worst, d);
      }
    }
    std::printf("%s: measure device=%s case=push-vs-uniform-%s differing-samples=%zu max=%d/255\n",
                test_name, run.device_name.c_str(), name.c_str(), differing, worst);
    context.check(differing == 0, run.device_name + ": " + name +
                                      ": push and uniform give identical pixels (" +
                                      std::to_string(differing) + " samples differ, max " +
                                      std::to_string(worst) + "/255)");
  }
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "text_scene", "terreate-example-text-scene"}, exercise);
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
