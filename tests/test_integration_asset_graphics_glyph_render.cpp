// #344 part 3 (GPU half): the baseline glyph shaders, the pipeline made from the description
// helpers and recordGlyphDraw, drawn offscreen into a 64 x 64 R8G8B8A8_UNORM target and read back.
//
// Atlases are built by hand from analytic fields (a disc on page 0, a rounded square on page 1;
// tests/glyph_render_kit.hpp), uploaded with the part 2 path (uploadGlyphAtlasBlocking), indexed
// with GlyphIndex and placed with buildGlyphInstances, for every kind (coverage, sdf, msdf with
// three different channel fields, mtsdf with a different alpha field, color_bgra straight and
// premultiplied) at draw scales k = 0.5, 1 and 2. Every readback is compared with a CPU reference
// of the same maths (bilinear fetch, the screenPxRange and opacity formulas, premultiplied output,
// the blend equation) under a PROVISIONAL tolerance, plus structural checks (an interior pixel is
// opaque with exactly the instance colour, an exterior pixel is untouched) and a negative control
// that proves the comparison can fail. Then: blending over a non-clear background, the argument
// checks of recordGlyphDraw with a device, and the dynamic text recipe with a TransientBufferPool
// across three frames.
//
// The tolerance is provisional: it was MEASURED on lavapipe and on an NVIDIA device (the numbers
// are printed per case as `measure ...` lines and recorded in
// docs/architecture/asset_graphics_glyph.md) and set with margin. Real-hardware verification across
// vendors is tracked in #539. The test runs on EVERY usable device (tests/gpu_device_loop.hpp), the
// validation layer must be available and stay silent, and a device without dynamic rendering is
// SKIP with the reason.
#include <terreate/graphics/transient_allocator.hpp>

#include "glyph_render_kit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace gk = glyph_kit;
namespace asset = terreate::asset;
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;
using gk::Image8;
using gk::Rgba8;

const char *test_name = "integration.asset_graphics.glyph_render";
gk::Context context{test_name, 0};

// PROVISIONAL tolerances in 1/255 units. Measured maxima (the `measure` lines this test prints and
// docs/architecture/asset_graphics_glyph.md records): NVIDIA GeForce RTX 4080 1 for every case;
// lavapipe 0 for 1:1 coverage, 1 for colour, 3 for fields at k = 0.5 and 1, 8 for fields at k = 2
// (consistent with 8-bit filtering inside lavapipe: the opacity ramp multiplies a one-LSB
// filtering difference by screenPxRange = 16 at k = 2). The thresholds keep a margin over the
// worst measurement; the means (about 0.1 at most) have a much larger one. Real-hardware
// verification across vendors is #539.
//   exact_*: the 1:1 coverage case (texel centres, no filtering).
//   color_*: colour glyphs (bilinear, no ramp).
//   field_*: sdf, msdf, mtsdf and everything else drawn through the distance ramp.
constexpr float exact_max_tolerance = 1.0F;
constexpr float color_max_tolerance = 3.0F;
constexpr float field_max_tolerance = 12.0F;
constexpr float mean_tolerance = 0.25F;

constexpr std::array<float, 3> scales{0.5F, 1.0F, 2.0F};
constexpr std::array<std::uint8_t, 4> white{255, 255, 255, 255};
constexpr std::array<std::uint8_t, 4> orange{255, 160, 32, 255};

std::string label(const std::string &device, const char *name, float k) {
  return device + ": " + name + " k=" + std::to_string(k);
}

void measure(const std::string &device, const std::string &name, const gk::Difference &d) {
  std::printf("%s: measure device=%s case=%s max=%.3f/255 mean=%.4f/255 worst=(%u,%u)\n", test_name,
              device.c_str(), name.c_str(), static_cast<double>(d.max_abs),
              static_cast<double>(d.mean_abs), d.worst_x, d.worst_y);
}

using Images = std::map<std::string, Image8>;

struct Rig {
  gk::Kit &kit;
  const std::string &device;
  /// The pixels of every scene of this placement by name, to compare the placements afterwards.
  Images &images;
};

struct Scene {
  const gk::AtlasResources &atlas;
  std::vector<ag::GlyphInstance> instances;
  Rgba8 clear{0, 0, 0, 0};
};

Image8 expected(const Scene &scene) {
  Image8 image = gk::filled(scene.clear);
  gk::drawReference(image, scene.atlas.reference, scene.instances);
  return image;
}

// The reference of the same scene with the quads moved one pixel right: the comparison must see
// it (a negative control: the thresholds are not so loose that anything passes).
bool negativeControl(const Scene &scene, const Image8 &actual, float tolerance,
                     const std::string &name) {
  Scene moved{scene.atlas, scene.instances, scene.clear};
  for (auto &instance : moved.instances)
    instance.position[0] += 1.0F;
  const auto difference = gk::compare(actual, expected(moved));
  return context.check(difference.max_abs > 4.0F * tolerance,
                       name + ": a one pixel shift is far above the tolerance (negative control, " +
                           std::to_string(difference.max_abs) + ")");
}

struct Limits {
  float max = field_max_tolerance;
  float mean = mean_tolerance;
};

// Draws `scene`, compares with the reference, prints the measurement.
std::optional<Image8> runScene(Rig &rig, const Scene &scene, const std::string &name,
                               const Limits &limits) {
  gk::FrameDescription frame;
  frame.clear = scene.clear;
  frame.draws.push_back({&scene.atlas, scene.instances, nullptr, 0, {}});
  auto result = gk::renderFrame(rig.kit, frame);
  if (!result)
    return std::nullopt;
  const auto difference = gk::compare(result->pixels, expected(scene));
  measure(rig.device, name, difference);
  context.check(difference.max_abs <= limits.max,
                rig.device + ": " + name + ": max difference " +
                    std::to_string(difference.max_abs) + "/255 at (" +
                    std::to_string(difference.worst_x) + "," + std::to_string(difference.worst_y) +
                    ") is above " + std::to_string(limits.max));
  context.check(difference.mean_abs <= limits.mean,
                rig.device + ": " + name + ": mean difference " +
                    std::to_string(difference.mean_abs) + "/255 is above " +
                    std::to_string(limits.mean));
  negativeControl(scene, result->pixels, limits.max, rig.device + ": " + name);
  rig.images[name] = result->pixels;
  return std::move(result->pixels);
}

bool near(const Rgba8 &a, const Rgba8 &b, int tolerance) {
  for (std::size_t c = 0; c < 4; ++c) {
    if (std::abs(static_cast<int>(a[c]) - static_cast<int>(b[c])) > tolerance)
      return false;
  }
  return true;
}

std::string text(const Rgba8 &v) {
  return "(" + std::to_string(v[0]) + "," + std::to_string(v[1]) + "," + std::to_string(v[2]) +
         "," + std::to_string(v[3]) + ")";
}

// ---- The cases
// --------------------------------------------------------------------------------------

struct AtlasCase {
  const char *name;
  gk::AtlasSpec spec;
  /// The centre of glyph 1's quad is texel (14, 14) of the bitmap: its expected pixel at k = 1.
  Rgba8 centre_at_one;
};

// The structural expectations at k = 1, glyph 1: the pixel (16, 16) is the centre of the disc
// (texel 14, 14): opaque with the instance colour for the shape kinds; the pixel (60, 60) is
// outside every quad: untouched.
void structural(Rig &rig, const AtlasCase &atlas_case, float k, const Image8 &pixels,
                const Rgba8 &colour) {
  const std::string name = label(rig.device, atlas_case.name, k);
  const Rgba8 clear{0, 0, 0, 0};
  context.check(gk::pixelAt(pixels, 60, 60) == clear, name + ": the exterior pixel is untouched");
  const auto centre = static_cast<std::uint32_t>(2.0F + (14.0F * k));
  const Rgba8 got = gk::pixelAt(pixels, centre, centre);
  Rgba8 want{colour[0], colour[1], colour[2], colour[3]};
  if (atlas_case.spec.kind == asset::GlyphRasterKind::color_bgra) {
    if (k != 1.0F) {
      context.check(got[3] + 1 >= colour[3],
                    name + ": the interior of the colour glyph is opaque " + text(got));
      return;
    }
    want = atlas_case.centre_at_one;
  }
  context.check(near(got, want, 1),
                name + ": the interior pixel is " + text(want) + ", got " + text(got));
}

void runAtlasCase(Rig &rig, const AtlasCase &atlas_case, ag::CoverageScalePolicy scale,
                  std::span<const float> draw_scales, const std::array<std::uint8_t, 4> &colour) {
  auto resources = gk::makeResources(rig.kit, gk::makeAtlas(atlas_case.spec));
  if (!resources)
    return;
  for (const float k : draw_scales) {
    const auto placed = gk::placements(k, colour);
    auto instances = gk::buildInstances(context, *resources, placed, scale);
    if (!instances)
      continue;
    const Scene scene{*resources, std::move(*instances), {0, 0, 0, 0}};
    const bool exact = atlas_case.spec.kind == asset::GlyphRasterKind::coverage;
    const bool colour_kind = atlas_case.spec.kind == asset::GlyphRasterKind::color_bgra;
    const Limits limits =
        exact ? Limits{exact_max_tolerance, mean_tolerance}
              : Limits{colour_kind ? color_max_tolerance : field_max_tolerance, mean_tolerance};
    const auto pixels =
        runScene(rig, scene, std::string(atlas_case.name) + "-k" + std::to_string(k), limits);
    if (pixels)
      structural(rig, atlas_case, k, *pixels, colour);
  }
}

// ---- Blending over a background
// -----------------------------------------------------------------------

void blendingCase(Rig &rig) {
  auto resources = gk::makeResources(rig.kit, gk::makeAtlas({asset::GlyphRasterKind::sdf, {}}));
  if (!resources)
    return;
  const std::array<std::uint8_t, 4> colour{255, 64, 0, 128};
  const auto placed = gk::placements(1.0F, colour);
  auto instances = gk::buildInstances(context, *resources, placed, ag::CoverageScalePolicy::exact);
  if (!instances)
    return;
  const Scene scene{*resources, std::move(*instances), {51, 102, 153, 255}};
  const auto pixels = runScene(rig, scene, "blend-over-background", Limits{});
  if (!pixels)
    return;
  // By hand: the glyph is opaque at its centre, so the result there is the colour at 128/255
  // coverage over the background: out = c * a + bg * (1 - a), premultiplied ONE, ONE_MINUS_SRC.
  const float a = 128.0F / 255.0F;
  const auto mix = [a](float c, float bg) { return (c * a) + (bg * (1.0F - a)); };
  const Rgba8 want{static_cast<std::uint8_t>(std::lround(mix(255.0F, 51.0F))),
                   static_cast<std::uint8_t>(std::lround(mix(64.0F, 102.0F))),
                   static_cast<std::uint8_t>(std::lround(mix(0.0F, 153.0F))), 255};
  const Rgba8 got = gk::pixelAt(*pixels, 16, 16);
  context.check(near(got, want, 2), rig.device + ": blend: the half transparent centre is " +
                                        text(want) + " over the background, got " + text(got));
  context.check(gk::pixelAt(*pixels, 60, 60) == Rgba8{51, 102, 153, 255},
                rig.device + ": blend: the exterior keeps the background");
}

// ---- recordGlyphDraw with a device
// --------------------------------------------------------------------------

void drawArgumentsCase(Rig &rig) {
  auto resources = gk::makeResources(rig.kit, gk::makeAtlas({asset::GlyphRasterKind::sdf, {}}));
  if (!resources)
    return;
  const auto placed = gk::placements(1.0F, white);
  auto instances = gk::buildInstances(context, *resources, placed, ag::CoverageScalePolicy::exact);
  if (!instances)
    return;

  // A buffer that is not a vertex buffer, and a pipeline whose vertex input is not the glyph one.
  graphics::BufferDescription uniform;
  uniform.size = 1024;
  uniform.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  const auto sdf_shader =
      ag::glyphFragmentShaderFor(asset::GlyphRasterKind::sdf, rig.kit.placement);
  if (gk::pipelineFor(rig.kit, sdf_shader) == nullptr)
    return;
  auto not_vertex = graphics::createBuffer(rig.kit.gpu->allocator, uniform);
  if (!context.succeeded(not_vertex, "uniform Buffer"))
    return;
  ag::GlyphPipelineRequest request;
  request.placement = rig.kit.placement;
  request.color_format = gk::target_format;
  auto description = ag::glyphPipelineDescription(request);
  if (!context.succeeded(description, "glyphPipelineDescription"))
    return;
  description->vertex_bindings[0].stride += 4;
  auto wrong_stride = graphics::createGraphicsPipeline(
      rig.kit.gpu->device, *rig.kit.pipeline_layout, *rig.kit.vertex,
      rig.kit.fragments.at(sdf_shader), *description);
  if (!context.succeeded(wrong_stride, "a pipeline with another stride"))
    return;

  using Error = ag::GlyphRenderError;
  gk::DrawItem draw{resources.get(), *instances, nullptr, 0, {}};
  const auto count = static_cast<std::uint32_t>(instances->size());
  draw.rejected.push_back(
      {[](ag::GlyphDrawParams &p) { p.pipeline = nullptr; }, Error::null_resource, false});
  draw.rejected.push_back(
      {[](ag::GlyphDrawParams &p) { p.instance_buffer = nullptr; }, Error::null_resource, false});
  draw.rejected.push_back({[count](ag::GlyphDrawParams &p) { p.instance_count = count + 1; },
                           Error::instance_range_out_of_bounds, false});
  draw.rejected.push_back({[](ag::GlyphDrawParams &p) { p.instance_offset = 40; },
                           Error::instance_range_out_of_bounds, false});
  draw.rejected.push_back({[](ag::GlyphDrawParams &p) { p.instance_offset = 2; },
                           Error::misaligned_instance_offset, false});
  draw.rejected.push_back(
      {[&not_vertex](ag::GlyphDrawParams &p) { p.instance_buffer = &*not_vertex; },
       Error::instance_buffer_usage, false});
  draw.rejected.push_back({[&wrong_stride](ag::GlyphDrawParams &p) { p.pipeline = &*wrong_stride; },
                           Error::pipeline_vertex_input_mismatch, false});
  const bool is_uniform = rig.kit.placement == ag::GlyphDataPlacement::uniform;
  if (!is_uniform) {
    // The push placement reads the numbers from the params; the uniform one reads them from the
    // slot, so these two edits are refused only for `push`.
    draw.rejected.push_back({[](ag::GlyphDrawParams &p) { p.viewport_px = {0.0F, 64.0F}; },
                             Error::invalid_viewport, false});
    draw.rejected.push_back({[](ag::GlyphDrawParams &p) { p.atlas.page_w = 0.0F; },
                             Error::invalid_atlas_params, false});
  }
  // The placement is required, and the layout must fit it: the other placement is refused with
  // `layout_mismatch` (the layout of this kit has the other one's bindings and ranges).
  draw.rejected.push_back(
      {[](ag::GlyphDrawParams &p) { p.placement = {}; }, Error::invalid_request, false});
  draw.rejected.push_back({[is_uniform](ag::GlyphDrawParams &p) {
                             p.placement = is_uniform ? ag::GlyphDataPlacement::push
                                                      : ag::GlyphDataPlacement::uniform;
                             // Usable numbers, so that the refusal is the layout's and not the
                             // numbers'.
                             p.atlas.page_w = 64.0F;
                             p.atlas.page_h = 64.0F;
                             p.viewport_px = {64.0F, 64.0F};
                           },
                           Error::layout_mismatch, false});
  if (is_uniform) {
    const std::uint32_t slot_bytes = rig.kit.slot_bytes;
    draw.rejected.push_back({[](ag::GlyphDrawParams &p) { p.draw_uniform_buffer = nullptr; },
                             Error::null_resource, false});
    draw.rejected.push_back(
        {[](ag::GlyphDrawParams &p) { p.draw_uniform_buffer = p.instance_buffer; },
         Error::draw_uniform_buffer_usage, false});
    draw.rejected.push_back({[](ag::GlyphDrawParams &p) { p.draw_uniform_offset = 8; },
                             Error::draw_uniform_out_of_bounds, false});
    draw.rejected.push_back({[slot_bytes](ag::GlyphDrawParams &p) {
                               p.draw_uniform_offset = slot_bytes * (gk::max_draws_per_frame + 1);
                             },
                             Error::draw_uniform_out_of_bounds, false});
  }
  draw.rejected.push_back(
      {[](ag::GlyphDrawParams &p) { p.instance_count = 0; }, Error::null_resource, true});
  gk::FrameDescription frame;
  frame.draws.push_back(std::move(draw));
  const auto result = gk::renderFrame(rig.kit, frame);
  if (!result)
    return;
  Image8 reference = gk::filled({0, 0, 0, 0});
  gk::drawReference(reference, resources->reference, *instances);
  const auto difference = gk::compare(result->pixels, reference);
  context.check(difference.max_abs <= field_max_tolerance,
                rig.device + ": the valid draw after the refused ones is the reference");
}

// ---- The application's own push constants next to the `uniform` placement
// ------------------------------------------------------------------------------------------

// `uniform` uses no push constants, so the application's range sits in the pipeline layout (the
// free push space is the whole budget) and the draw is accepted and unchanged. No shader reads the
// range: this checks the layout, the pipeline, the validation and the recorder, not a read.
void applicationPushRangeCase(Rig &rig) {
  if (rig.kit.placement != ag::GlyphDataPlacement::uniform)
    return;
  const auto &limits = rig.kit.gpu->candidate.capabilities().properties.limits;
  const auto space = ag::glyphFreePushConstantSpace(rig.kit.placement, limits.maxPushConstantsSize);
  if (!context.succeeded(space, "glyphFreePushConstantSpace"))
    return;
  context.check(space->offset == 0 && space->size == limits.maxPushConstantsSize,
                rig.device + ": uniform leaves the whole push-constant budget");
  auto resources = gk::makeResources(rig.kit, gk::makeAtlas({asset::GlyphRasterKind::sdf, {}}));
  if (!resources)
    return;
  const auto placed = gk::placements(1.0F, orange);
  auto instances = gk::buildInstances(context, *resources, placed, ag::CoverageScalePolicy::exact);
  if (!instances)
    return;
  const std::array<vk::PushConstantRange, 1> application{vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, space->offset, 16}};
  const auto layout_description = ag::glyphPipelineLayoutDescription(rig.kit.placement, application,
                                                                     limits.maxPushConstantsSize);
  if (!context.succeeded(layout_description, "glyphPipelineLayoutDescription with a range"))
    return;
  const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*rig.kit.set_layout};
  auto layout =
      graphics::createPipelineLayout(rig.kit.gpu->device, set_layouts, *layout_description);
  if (!context.succeeded(layout, "a PipelineLayout with an application push-constant range"))
    return;
  ag::GlyphPipelineRequest request;
  request.placement = rig.kit.placement;
  request.color_format = gk::target_format;
  const auto description = ag::glyphPipelineDescription(request);
  if (!context.succeeded(description, "glyphPipelineDescription"))
    return;
  const auto shader = ag::glyphFragmentShaderFor(asset::GlyphRasterKind::sdf, rig.kit.placement);
  if (gk::pipelineFor(rig.kit, shader) == nullptr)
    return;
  auto pipeline = graphics::createGraphicsPipeline(rig.kit.gpu->device, *layout, *rig.kit.vertex,
                                                   rig.kit.fragments.at(shader), *description);
  if (!context.succeeded(pipeline, "a pipeline with the application's layout"))
    return;
  gk::DrawItem draw{resources.get(), *instances, nullptr, 0, {}, &*pipeline, &*layout};
  gk::FrameDescription frame;
  frame.draws.push_back(std::move(draw));
  const auto result = gk::renderFrame(rig.kit, frame);
  if (!result)
    return;
  Image8 reference = gk::filled({0, 0, 0, 0});
  gk::drawReference(reference, resources->reference, *instances);
  const auto difference = gk::compare(result->pixels, reference);
  measure(rig.device, "uniform-application-push-range", difference);
  context.check(difference.max_abs <= field_max_tolerance && difference.mean_abs <= mean_tolerance,
                rig.device + ": a draw with an application push-constant range is the reference");
  rig.images["application-push-range"] = result->pixels;
}

// ---- The dynamic text recipe
// -----------------------------------------------------------------------------------

void writeInstances(graphics::Buffer &buffer, std::span<const ag::GlyphInstance> data) {
  if (!buffer.mapped() && !context.succeeded(buffer.map(), "map the leased Buffer"))
    return;
  std::memcpy(buffer.mappedData(), data.data(), data.size_bytes());
  (void)context.succeeded(buffer.flush(), "flush the leased Buffer");
}

// The recipe of the docs, as the test: per frame acquire a buffer of the maximum size from a
// TransientBufferPool (host visible, sequential write), write the frame's instances, draw, then
// release it with the receipt of the frame's submission and collect; from frame 2 on the pool
// serves the same buffer again.
void dynamicTextCase(Rig &rig) {
  auto resources = gk::makeResources(rig.kit, gk::makeAtlas({asset::GlyphRasterKind::sdf, {}}));
  if (!resources)
    return;
  auto pool = graphics::createTransientBufferPool(rig.kit.gpu->allocator, {});
  if (!context.succeeded(pool, "TransientBufferPool"))
    return;
  const auto description =
      ag::glyphInstanceBufferDescription(4, graphics::BufferMemoryIntent::host_sequential_write);
  if (!context.succeeded(description, "glyphInstanceBufferDescription"))
    return;
  struct Frame {
    float k;
    bool second_glyph_only;
  };
  const std::array<Frame, 3> frames{{{1.0F, false}, {1.0F, true}, {0.5F, false}}};
  std::uint64_t generation = 0;
  for (const Frame &spec : frames) {
    auto placed = gk::placements(spec.k, white);
    if (spec.second_glyph_only && placed.size() > 1)
      placed.erase(placed.begin());
    auto instances =
        gk::buildInstances(context, *resources, placed, ag::CoverageScalePolicy::exact);
    if (!instances)
      return;
    auto lease = pool->acquire(*description);
    if (!context.succeeded(lease, "acquire a leased instance Buffer"))
      return;
    context.check(lease->reused() == (generation > 0),
                  rig.device + ": frame " + std::to_string(generation) +
                      ": the pool serves a buffer again from the second frame on");
    writeInstances(*lease->buffer(), *instances);
    gk::FrameDescription frame;
    frame.draws.push_back({resources.get(), *instances, lease->buffer(), 0, {}});
    auto result = gk::renderFrame(rig.kit, frame);
    if (!result)
      return;
    Image8 reference = gk::filled({0, 0, 0, 0});
    gk::drawReference(reference, resources->reference, *instances);
    const auto difference = gk::compare(result->pixels, reference);
    measure(rig.device, "dynamic-text-frame" + std::to_string(generation), difference);
    rig.images["dynamic-text-frame" + std::to_string(generation)] = result->pixels;
    context.check(difference.max_abs <= field_max_tolerance &&
                      difference.mean_abs <= mean_tolerance,
                  rig.device + ": dynamic text frame " + std::to_string(generation));
    const std::array<graphics::SubmissionReceipt, 1> uses{result->receipt};
    context.succeeded(pool->release(*lease, uses), "release the lease with the frame's receipt");
    const auto collected = pool->collect(++generation);
    if (context.succeeded(collected, "collect")) {
      context.check(collected->freed == 1 && collected->still_parked == 0,
                    rig.device + ": the completed frame's buffer is free again");
    }
  }
  const auto statistics = pool->statistics();
  context.check(statistics.created_count == 1 && statistics.reused_count == 2 &&
                    statistics.leased_count == 0 && statistics.free_count == 1,
                rig.device + ": one buffer created and reused for the other two frames");
}

// ---- The device
// ----------------------------------------------------------------------------------------------------

// Every case of the file, with the per-draw data in `placement`. False when the kit could not be
// made (a failure is recorded).
bool runPlacement(gpu_loop::DeviceRun &run, ag::GlyphDataPlacement placement, Images &images) {
  gk::Kit kit;
  if (!gk::initKit(kit, run, context, placement))
    return false;
  Rig rig{kit, run.device_name, images};

  using asset::AlphaMode;
  using asset::GlyphRasterKind;
  // Coverage is drawn 1:1 only: the exact policy has one size per raster (a different scale would
  // need CoverageScalePolicy::scale, which is blurry by design and is the colour glyphs' case).
  const AtlasCase coverage{"coverage", {GlyphRasterKind::coverage, {}}, {}};
  const std::array<float, 1> one{1.0F};
  runAtlasCase(rig, coverage, ag::CoverageScalePolicy::exact, one, orange);
  runAtlasCase(rig, {"sdf", {GlyphRasterKind::sdf, {}}, {}}, ag::CoverageScalePolicy::exact, scales,
               orange);
  runAtlasCase(rig, {"msdf", {GlyphRasterKind::msdf, {}}, {}}, ag::CoverageScalePolicy::exact,
               scales, orange);
  runAtlasCase(rig, {"mtsdf", {GlyphRasterKind::mtsdf, {}}, {}}, ag::CoverageScalePolicy::exact,
               scales, orange);
  // The colour glyph at (14, 14): R = 30 + 7 * 14, G = 30 + 7 * 14, B = 210 - 3 * 14.
  const Rgba8 centre{128, 128, 168, 255};
  runAtlasCase(rig, {"color-straight", {GlyphRasterKind::color_bgra, AlphaMode::straight}, centre},
               ag::CoverageScalePolicy::scale, scales, white);
  runAtlasCase(
      rig, {"color-premultiplied", {GlyphRasterKind::color_bgra, AlphaMode::premultiplied}, centre},
      ag::CoverageScalePolicy::scale, scales, white);
  // Tinted, half transparent colour glyphs: out = texel * colour.rgb * colour.a, alpha texel.a *
  // colour.a (R = 128 * 1 * 0.502, G = 128 * 0.627 * 0.502, B = 168 * 0.125 * 0.502, A = 128).
  constexpr std::array<std::uint8_t, 4> tint{255, 160, 32, 128};
  const Rgba8 tinted_centre{64, 40, 11, 128};
  runAtlasCase(
      rig,
      {"color-straight-tint", {GlyphRasterKind::color_bgra, AlphaMode::straight}, tinted_centre},
      ag::CoverageScalePolicy::scale, scales, tint);
  runAtlasCase(rig,
               {"color-premultiplied-tint",
                {GlyphRasterKind::color_bgra, AlphaMode::premultiplied},
                tinted_centre},
               ag::CoverageScalePolicy::scale, scales, tint);
  // Non-square pages (32 x 64): page_w and page_h differ, so a swapped pair or a wrong uv axis
  // shows in the ramp width and the sampling.
  runAtlasCase(rig, {"sdf-tall", {GlyphRasterKind::sdf, {}, 64}, {}},
               ag::CoverageScalePolicy::exact, scales, orange);
  runAtlasCase(rig, {"msdf-tall", {GlyphRasterKind::msdf, {}, 64}, {}},
               ag::CoverageScalePolicy::exact, scales, orange);
  blendingCase(rig);
  drawArgumentsCase(rig);
  dynamicTextCase(rig);
  applicationPushRangeCase(rig);
  return true;
}

// The two placements draw the SAME pixels: the shaders do the same arithmetic on the same
// numbers, only the memory they read them from differs, so on one device the readbacks must be
// identical, byte for byte (the CPU reference is checked per placement above, with a tolerance;
// this is the exact comparison between the placements).
void comparePlacements(const std::string &device, const Images &push, const Images &uniform) {
  std::size_t matched = 0;
  const auto same = [&](const std::string &name, const Image8 &a, const Image8 &b) {
    const auto difference = gk::compare(a, b);
    measure(device, "push-vs-uniform-" + name, difference);
    context.check(difference.max_abs == 0.0F, device + ": " + name +
                                                  ": push and uniform give identical pixels (max " +
                                                  std::to_string(difference.max_abs) + "/255 at (" +
                                                  std::to_string(difference.worst_x) + "," +
                                                  std::to_string(difference.worst_y) + "))");
  };
  for (const auto &[name, image] : push) {
    if (const auto found = uniform.find(name); found != uniform.end()) {
      ++matched;
      same(name, image, found->second);
    }
  }
  // The scene with an application push-constant range (uniform only) is the plain sdf scene.
  const auto application = uniform.find("application-push-range");
  const auto plain = push.find("sdf-k1.000000");
  if (application != uniform.end() && plain != push.end())
    same("application-push-range", plain->second, application->second);
  context.check(matched == push.size() && !push.empty(),
                device + ": every scene of the push placement has a uniform counterpart");
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  const auto *plan = run.device.plan();
  if (plan == nullptr || !plan->enabledFeatures13().dynamicRendering) {
    std::printf("%s: device=%s SKIP reason=dynamicRendering is not available\n", test_name,
                run.device_name.c_str());
    return gpu_loop::DeviceOutcome::skipped;
  }
  const int failures_before = context.failures;
  Images push_images;
  Images uniform_images;
  if (!runPlacement(run, ag::GlyphDataPlacement::push, push_images) ||
      !runPlacement(run, ag::GlyphDataPlacement::uniform, uniform_images))
    return gpu_loop::DeviceOutcome::failed;
  comparePlacements(run.device_name, push_images, uniform_images);
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}
} // namespace

int main() {
  const int status =
      gpu_loop::runOnEveryDevice({test_name, "glyph_render", "terreate-glyph-render"}, exercise);
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
