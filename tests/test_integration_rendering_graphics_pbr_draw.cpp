// #289 part 2 (GPU half): the PBR preset drawn offscreen into a 64 x 64 R16G16B16A16_SFLOAT image
// on every usable device and read back, compared with a CPU reimplementation of the shader's maths
// (below: `shade`) for analytic cases. The environment is a UNIFORM sky (a constant radiance L0 in
// every direction), which makes the image-based light analytic: the irradiance is `pi * L0` and
// every level of the prefiltered cube is `L0`; the BRDF table is read from the very `IblData` that
// was uploaded (bilinear, clamp, as the sampler does). A flat quad faces the camera (an
// orthographic view, so every pixel's position, view vector and normal are known exactly), and the
// pixel at the middle of the image is the one compared.
//
// Cases: a dielectric and a metal under one directional light plus the environment; the extremes of
// roughness with the environment alone; a normal map (tangent frame from a vertex tangent, and from
// derivatives: both must give the same normal); emissive; occlusion; alpha mask (discard below the
// cutoff) and alpha blend; the KHR_texture_transform offset and scale on an unlit material; a
// double-sided quad seen from behind and a single-sided one (culled). Validation tests: the
// placement refusal, the layout and pipeline mismatches, null descriptor resources.
// The validation layer must be available and stay silent (tests/gpu_device_loop.hpp).
#include <terreate/asset/ibl_data.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/asset/mesh_data.hpp>
#include <terreate/asset/primitives.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/graphics/transfer_commands.hpp>
#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/mesh_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/texture_upload.hpp>
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/pbr_draw.hpp>
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/view.hpp>

#include "gpu_device_loop.hpp"
#include "ibl_content.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The optionals of the rig are filled by initRig, which every check is gated on; a missing one
// would already have failed the test. NOLINTBEGIN(bugprone-unchecked-optional-access)

namespace {
namespace graphics = terreate::graphics;
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;
namespace rg = terreate::integration::rendering_graphics;
namespace rendering = terreate::rendering;

const char *test_name = "integration.rendering_graphics.pbr_draw";

constexpr std::uint32_t size = 64;
constexpr vk::Format target_format = vk::Format::eR16G16B16A16Sfloat;
constexpr std::uint64_t wait_ns = 10'000'000'000;
constexpr std::array<float, 4> clear_color{0.10F, 0.20F, 0.30F, 1.0F};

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

using V3 = std::array<double, 3>;
V3 operator+(const V3 &a, const V3 &b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V3 operator*(const V3 &a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
V3 operator*(const V3 &a, const V3 &b) { return {a[0] * b[0], a[1] * b[1], a[2] * b[2]}; }
double dot(const V3 &a, const V3 &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3 normalize(const V3 &a) { return a * (1.0 / std::sqrt(dot(a, a))); }

float halfToFloat(std::uint16_t h) {
  const int sign = (h >> 15) & 1;
  const int exponent = (h >> 10) & 31;
  const int mantissa = h & 1023;
  float value;
  if (exponent == 0)
    value = std::ldexp(static_cast<float>(mantissa), -24);
  else if (exponent == 31)
    value = mantissa == 0 ? INFINITY : NAN;
  else
    value = std::ldexp(static_cast<float>(mantissa + 1024), exponent - 25);
  return sign ? -value : value;
}

using Rgba = std::array<float, 4>;

// ---- The CPU twin of pbr.frag ---------------------------------------------------------------

struct Surface {
  V3 base{1, 1, 1};
  double alpha = 1.0;
  double metallic = 1.0;
  double roughness = 1.0;
  V3 emissive{0, 0, 0};
  double occlusion = 1.0;
  V3 normal{0, 0, 1};
  V3 position{0, 0, 0};
  V3 eye{0, 0, 3};
};
struct Lighting {
  V3 light_travel{0, 0, -1};
  V3 light_color{1, 1, 1};
  double light_intensity = 0.0;
  V3 ambient{0, 0, 0};
  V3 sky{0.5, 0.4, 0.3}; // L0
  double ibl_intensity = 1.0;
};

// Bilinear, clamp-to-edge sample of the rg32f BRDF table at (x = NdotV, y = roughness).
std::array<double, 2> sampleLut(const asset::ImageData &lut, double x, double y) {
  const double n = static_cast<double>(lut.extent.width);
  const auto texel = [&](long ix, long iy) {
    ix = std::clamp<long>(ix, 0, static_cast<long>(lut.extent.width) - 1);
    iy = std::clamp<long>(iy, 0, static_cast<long>(lut.extent.height) - 1);
    std::array<float, 2> rg{};
    std::memcpy(
        rg.data(),
        lut.data.data() +
            ((static_cast<std::size_t>(iy) * lut.extent.width + static_cast<std::size_t>(ix)) * 8),
        8);
    return std::array<double, 2>{rg[0], rg[1]};
  };
  const double fx = std::clamp(x, 0.0, 1.0) * n - 0.5;
  const double fy = std::clamp(y, 0.0, 1.0) * n - 0.5;
  const long x0 = static_cast<long>(std::floor(fx));
  const long y0 = static_cast<long>(std::floor(fy));
  const double tx = fx - static_cast<double>(x0);
  const double ty = fy - static_cast<double>(y0);
  std::array<double, 2> out{};
  for (int c = 0; c < 2; ++c) {
    const double top = texel(x0, y0)[c] * (1 - tx) + texel(x0 + 1, y0)[c] * tx;
    const double bottom = texel(x0, y0 + 1)[c] * (1 - tx) + texel(x0 + 1, y0 + 1)[c] * tx;
    out[c] = top * (1 - ty) + bottom * ty;
  }
  return out;
}

V3 shade(const Surface &s, const Lighting &l, const asset::ImageData &lut) {
  constexpr double pi = 3.14159265358979323846;
  const double roughness = std::clamp(s.roughness, 0.045, 1.0);
  const double metallic = std::clamp(s.metallic, 0.0, 1.0);
  const V3 n = normalize(s.normal);
  const V3 v = normalize(s.eye + s.position * -1.0);
  const double n_dot_v = std::clamp(dot(n, v), 1e-4, 1.0);
  const double a = roughness * roughness;
  const double a2 = a * a;
  const V3 f0 = V3{0.04, 0.04, 0.04} * (1 - metallic) + s.base * metallic;
  const V3 diffuse_color = s.base * (1 - metallic);
  V3 color{0, 0, 0};
  const V3 light = l.light_travel * -1.0;
  const double n_dot_l = std::clamp(dot(n, light), 0.0, 1.0);
  if (n_dot_l > 0.0) {
    const V3 h = normalize(light + v);
    const double n_dot_h = std::clamp(dot(n, h), 0.0, 1.0);
    const double v_dot_h = std::clamp(dot(v, h), 0.0, 1.0);
    const double w = std::pow(std::clamp(1 - v_dot_h, 0.0, 1.0), 5.0);
    const V3 fresnel = f0 + (V3{1, 1, 1} + f0 * -1.0) * w;
    const double d = n_dot_h * n_dot_h * (a2 - 1) + 1;
    const double distribution = a2 / (pi * d * d);
    const double ggx_v = n_dot_l * std::sqrt(n_dot_v * n_dot_v * (1 - a2) + a2);
    const double ggx_l = n_dot_v * std::sqrt(n_dot_l * n_dot_l * (1 - a2) + a2);
    const double visibility = 0.5 / std::max(ggx_v + ggx_l, 1e-5);
    const V3 specular = fresnel * (distribution * visibility);
    const V3 diffuse = (V3{1, 1, 1} + fresnel * -1.0) * diffuse_color * (1.0 / pi);
    color = color + (diffuse + specular) * l.light_color * (l.light_intensity * n_dot_l);
  }
  const auto ab = sampleLut(lut, n_dot_v, roughness);
  const V3 spec_weight = f0 * ab[0] + V3{ab[1], ab[1], ab[1]};
  const V3 irradiance = l.sky * pi;
  const V3 ibl_diffuse =
      (V3{1, 1, 1} + spec_weight * -1.0) * diffuse_color * (1.0 / pi) * irradiance;
  const V3 ibl_specular = l.sky * spec_weight;
  color = color + (ibl_diffuse + ibl_specular) * (l.ibl_intensity * s.occlusion);
  color = color + l.ambient * diffuse_color * s.occlusion;
  return color + s.emissive;
}

// ---- Objects of one device ------------------------------------------------------------------

struct GpuMesh {
  graphics::MeshDrawInfo info{};
  std::optional<ag::MeshBuffers> buffers{};
};

struct GpuTexture {
  std::optional<graphics::Image> image{};
  std::optional<graphics::ImageView> view{};
  std::optional<graphics::Sampler> sampler{};
  [[nodiscard]] rg::PbrTextureBinding binding() const { return {&*image, &*view, &*sampler}; }
};

struct Rig {
  gpu_loop::DeviceRun &gpu;
  std::unique_ptr<graphics::CommandPool> command_pool{};
  std::unique_ptr<graphics::Image> target{};
  std::unique_ptr<graphics::ImageView> view{};
  std::optional<asset::IblData> ibl_data{};
  std::optional<ag::IblGpu> ibl{};
  std::optional<rg::PbrDefaultTextures> defaults{};
  std::optional<graphics::PreparedUploadBatch> defaults_staging{};
  GpuMesh quad_tangents{};
  GpuMesh quad_plain{};
  std::uint64_t serial = 0;
  int identity = 0;
};

const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

std::optional<graphics::SubmissionReceipt>
submitBlocking(Rig &rig, graphics::CommandBuffer &command, const char *what) {
  auto fence = graphics::createFence(rig.gpu.device, {});
  if (!context.succeeded(fence, "Fence"))
    return std::nullopt;
  const std::array<const graphics::CommandBuffer *, 1> commands{&command};
  auto receipt =
      graphics::submitFenced(rig.gpu.device, rig.gpu.queue, *fence, {&rig.identity, ++rig.serial},
                             {.command_buffers = commands});
  if (!context.succeeded(receipt, std::string("submitFenced ") + what))
    return std::nullopt;
  const auto waited = fence->wait(wait_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    std::fprintf(stderr, "%s: validation=BLOCKED: the fence did not signal\n", test_name);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
  }
  return *receipt;
}

bool makeMesh(Rig &rig, bool tangents, GpuMesh &out) {
  asset::QuadDesc desc;
  desc.width = 2.0F;
  desc.height = 2.0F;
  desc.tangents = tangents;
  auto mesh = asset::quad(desc);
  if (!context.succeeded(mesh, "quad"))
    return false;
  auto uploaded =
      ag::uploadMeshBlocking(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue, *mesh, wait_ns, {});
  if (!context.succeeded(uploaded, "uploadMeshBlocking"))
    return false;
  out.info = ag::meshDrawInfo(uploaded->plan);
  out.buffers.emplace(std::move(uploaded->buffers));
  return true;
}

asset::ImageData makeRgba8(std::uint32_t width, std::uint32_t height,
                           const std::vector<std::array<std::uint8_t, 4>> &texels,
                           bool straight_alpha = false) {
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.interpretation = asset::ColorInterpretation::srgb;
  image.alpha = straight_alpha ? asset::AlphaMode::straight : asset::AlphaMode::none;
  image.extent = {width, height, 1};
  auto layout = asset::packedLayout(image.format, image.extent, 1, 1);
  image.data.resize(layout->byte_size);
  image.subresources = std::move(layout->subresources);
  for (std::size_t i = 0; i < texels.size(); ++i)
    std::memcpy(image.data.data() + (i * 4), texels[i].data(), 4);
  return image;
}

// A texture the way an application makes it: the role picks the format, the sampler is nearest.
bool makeTexture(Rig &rig, asset::ImageData image, ag::TextureRole role, GpuTexture &out,
                 bool nearest = true) {
  auto adjusted = ag::withTextureRole(std::move(image), role);
  if (!context.succeeded(adjusted, "withTextureRole"))
    return false;
  auto uploaded = ag::uploadImageBlocking(rig.gpu.device, rig.gpu.allocator, rig.gpu.queue,
                                          *adjusted, wait_ns, {});
  if (!context.succeeded(uploaded, "uploadImageBlocking"))
    return false;
  out.image.emplace(std::move(uploaded->image));
  graphics::ImageViewDescription view_description;
  view_description.format = uploaded->plan.format;
  view_description.subresource_range = color_range;
  auto view = graphics::createImageView(rig.gpu.device, *out.image, view_description);
  if (!context.succeeded(view, "texture view"))
    return false;
  out.view.emplace(std::move(*view));
  asset::SamplerData sampler_data;
  if (nearest) {
    sampler_data.min_filter = asset::SamplerFilter::nearest;
    sampler_data.mag_filter = asset::SamplerFilter::nearest;
  }
  sampler_data.mipmap_mode = asset::SamplerMipmapMode::none;
  sampler_data.wrap_u = asset::SamplerWrap::repeat;
  sampler_data.wrap_v = asset::SamplerWrap::repeat;
  auto sampler = graphics::createSampler(rig.gpu.device, ag::samplerDescription(sampler_data, 1));
  if (!context.succeeded(sampler, "texture sampler"))
    return false;
  out.sampler.emplace(std::move(*sampler));
  return true;
}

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
  image_description.extent = vk::Extent3D{size, size, 1};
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

  // The uniform sky: L0 = (0.5, 0.4, 0.3) in every direction, 32 texels a face, 6 mips.
  ibl_example::IblSettings settings;
  settings.face_size = 32;
  settings.mip_count = 6;
  settings.sample_counts = {0, 64, 64, 64, 64, 64};
  settings.lut_size = 32;
  settings.lut_sample_count = 256;
  const auto environment =
      ibl_example::makeEnvironmentCube(settings.face_size, [](const ibl_example::Vec3 &) {
        return ibl_example::Vec3{0.5, 0.4, 0.3};
      });
  if (!context.succeeded(environment, "environment cube"))
    return false;
  auto content = ibl_example::buildContent(*environment, settings);
  if (!context.succeeded(content, "buildIblData"))
    return false;
  rig.ibl_data.emplace(std::move(content->data));
  auto ibl =
      ag::uploadIblBlocking(gpu.device, gpu.allocator, gpu.queue, *rig.ibl_data, wait_ns, {});
  if (!context.succeeded(ibl, "uploadIblBlocking"))
    return false;
  rig.ibl.emplace(std::move(ibl->gpu));

  // The default textures: created, prepared, recorded and submitted by explicit calls.
  auto defaults = rg::createPbrDefaultTextures(gpu.device, gpu.allocator);
  if (!context.succeeded(defaults, "createPbrDefaultTextures"))
    return false;
  rig.defaults.emplace(std::move(*defaults));
  auto staging = rg::preparePbrDefaultTextureUpload(gpu.allocator, *rig.defaults);
  if (!context.succeeded(staging, "preparePbrDefaultTextureUpload"))
    return false;
  rig.defaults_staging.emplace(std::move(*staging));
  auto command = rig.command_pool->allocatePrimary();
  if (!context.succeeded(command, "allocate") ||
      !context.succeeded(command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit), "begin"))
    return false;
  if (!context.succeeded(rg::recordPbrDefaultTextureUpload(gpu.device, *command, *rig.defaults,
                                                           *rig.defaults_staging),
                         "recordPbrDefaultTextureUpload") ||
      !context.succeeded(command->end(), "end"))
    return false;
  if (!submitBlocking(rig, *command, "default textures"))
    return false;

  return makeMesh(rig, true, rig.quad_tangents) && makeMesh(rig, false, rig.quad_plain);
}

// ---- One case -------------------------------------------------------------------------------

struct Case {
  std::string name;
  rendering::Material material = rendering::defaultMaterial();
  bool tangent = true;
  std::vector<GpuTexture *> table{};
  std::array<float, 3> eye{0.0F, 0.0F, 3.0F};
  rendering::DirectionalLight light{{1, 1, 1}, 0.0F, {0, 0, -1}};
  float ibl_intensity = 1.0F;
  std::array<float, 3> ambient{0, 0, 0};
  float tint_alpha = 1.0F;
};

struct Frame {
  std::vector<Rgba> pixels = std::vector<Rgba>(std::size_t{size} * size);
  [[nodiscard]] const Rgba &center() const {
    return pixels[(std::size_t{size / 2} * size) + size / 2];
  }
  [[nodiscard]] const Rgba &at(std::uint32_t x, std::uint32_t y) const {
    return pixels[(std::size_t{y} * size) + x];
  }
};

// The ortho view of the quad: the half extent of the view is 1, the quad is 2 x 2.
rendering::View orthoView(const std::array<float, 3> &eye) {
  const auto view = rendering::lookAt({eye[0], eye[1], eye[2]}, {0, 0, 0}, {0, 1, 0});
  const rendering::ProjectionOptions options{.depth = terreate::geometry::DepthRange::zero_to_one,
                                             .reversed_z = false,
                                             .infinite_far = false};
  const auto projection = rendering::orthographic({-1, 1, -1, 1, 0.1F, 10.0F}, options);
  return *rendering::makeView(*view, *projection, options);
}

// The world position of the centre of the middle pixel for the camera on +Z (x right, y up).
V3 centerPosition(const std::array<float, 3> &eye) {
  const double ndc =
      ((static_cast<double>(size) / 2.0 + 0.5) / static_cast<double>(size)) * 2.0 - 1.0;
  // Looking along -Z from +Z: view x is world x; looking along +Z from -Z: view x is world -x.
  const double flip = eye[2] > 0 ? 1.0 : -1.0;
  return {ndc * flip, -ndc, 0.0};
}

struct Inspect {
  graphics::Device &device;
  const graphics::DescriptorSetLayout &frame_layout;
  const graphics::PipelineLayout &layout;
  const graphics::MeshDrawInfo &mesh;
};
using InspectFn = std::function<void(rg::PbrDrawParams &, Inspect &)>;

std::optional<Frame> render(Rig &rig, const Case &c, const InspectFn &inspect = {}) {
  auto &gpu = rig.gpu;
  auto &device = gpu.device;
  const GpuMesh &mesh = c.tangent ? rig.quad_tangents : rig.quad_plain;

  // Shaders, layouts, pipeline.
  const rg::PbrVariant variant = rg::pbrVariantOf(c.material, c.tangent, false);
  auto vertex = rg::createPbrShaderModule(device, rg::pbrVertexShaderFor(false, c.tangent));
  auto fragment = rg::createPbrShaderModule(device, rg::pbrFragmentShader());
  if (!context.succeeded(vertex, c.name + ": vertex module") ||
      !context.succeeded(fragment, c.name + ": fragment module"))
    return std::nullopt;
  const auto frame_description = rg::pbrFrameDescriptorSetLayoutDescription();
  if (!context.succeeded(frame_description, "frame layout description"))
    return std::nullopt;
  auto frame_layout = graphics::createDescriptorSetLayout(device, *frame_description);
  auto material_layout =
      graphics::createDescriptorSetLayout(device, rg::pbrMaterialDescriptorSetLayoutDescription());
  auto ibl_layout =
      graphics::createDescriptorSetLayout(device, rg::pbrIblDescriptorSetLayoutDescription());
  if (!context.succeeded(frame_layout, "frame layout") ||
      !context.succeeded(material_layout, "material layout") ||
      !context.succeeded(ibl_layout, "ibl layout"))
    return std::nullopt;
  const auto layout_description = rg::pbrPipelineLayoutDescription();
  if (!context.succeeded(layout_description, "layout description"))
    return std::nullopt;
  const std::array<const graphics::DescriptorSetLayout *, 3> set_layouts{
      &*frame_layout, &*material_layout, &*ibl_layout};
  auto pipeline_layout = graphics::createPipelineLayout(device, set_layouts, *layout_description);
  if (!context.succeeded(pipeline_layout, "pipeline layout"))
    return std::nullopt;
  rg::PbrPipelineRequest request;
  request.placement = rg::MeshDataPlacement::uniform;
  request.variant = variant;
  request.color_format = target_format;
  const auto pipeline_description = rg::pbrPipelineDescription(mesh.info, request);
  if (!context.succeeded(pipeline_description, c.name + ": pipeline description"))
    return std::nullopt;
  auto pipeline = graphics::createGraphicsPipeline(device, *pipeline_layout, *vertex, *fragment,
                                                   *pipeline_description);
  if (!context.succeeded(pipeline, c.name + ": pipeline"))
    return std::nullopt;

  // Buffers and sets.
  auto frame_buffer = graphics::createBuffer(gpu.allocator, rg::pbrFrameBufferDescription());
  const auto slot_bytes = rg::meshDrawUniformSlotBytes(
      gpu.candidate.capabilities().properties.limits.minUniformBufferOffsetAlignment);
  if (!context.succeeded(slot_bytes, "slot bytes"))
    return std::nullopt;
  const auto draw_description = rg::meshDrawUniformBufferDescription(1, *slot_bytes);
  if (!context.succeeded(draw_description, "draw buffer description"))
    return std::nullopt;
  auto draw_buffer = graphics::createBuffer(gpu.allocator, *draw_description);
  auto material_buffer = graphics::createBuffer(gpu.allocator, rg::pbrMaterialBufferDescription());
  auto ibl_buffer = graphics::createBuffer(gpu.allocator, rg::pbrIblBufferDescription());
  if (!context.succeeded(frame_buffer, "frame buffer") ||
      !context.succeeded(draw_buffer, "draw buffer") ||
      !context.succeeded(material_buffer, "material buffer") ||
      !context.succeeded(ibl_buffer, "ibl buffer"))
    return std::nullopt;
  const std::array<const graphics::DescriptorSetLayout *, 3> pool_layouts{
      &*frame_layout, &*material_layout, &*ibl_layout};
  const auto pool_description = graphics::descriptorPoolDescriptionFor(pool_layouts, 1);
  if (!context.succeeded(pool_description, "pool description"))
    return std::nullopt;
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!context.succeeded(pool, "descriptor pool"))
    return std::nullopt;
  auto frame_set = pool->allocate(*frame_layout);
  auto material_set = pool->allocate(*material_layout);
  auto ibl_set = pool->allocate(*ibl_layout);
  if (!context.succeeded(frame_set, "frame set") ||
      !context.succeeded(material_set, "material set") || !context.succeeded(ibl_set, "ibl set"))
    return std::nullopt;

  const auto resolved = [&]() {
    std::vector<rg::PbrTextureBinding> table(c.table.size());
    std::ranges::transform(c.table, table.begin(), [](GpuTexture *t) { return t->binding(); });
    return rg::resolvePbrTextures(c.material, table, *rig.defaults);
  }();
  if (!context.succeeded(resolved, c.name + ": resolvePbrTextures"))
    return std::nullopt;
  const auto packed = rg::packPbrMaterial(c.material);
  if (!context.succeeded(packed, c.name + ": packPbrMaterial"))
    return std::nullopt;
  const rg::PbrIblBindings ibl_bindings{
      &*ibl_buffer,
      {&rig.ibl->images.specular, &rig.ibl->specular_view, &rig.ibl->specular_sampler},
      {&rig.ibl->images.brdf_lut, &rig.ibl->brdf_view, &rig.ibl->brdf_sampler}};
  const auto ibl_uniforms =
      rg::pbrIblUniforms(rig.ibl->irradiance_sh->coefficients, rig.ibl->rotation, c.ibl_intensity,
                         rig.ibl->specular_mip_count);
  if (!context.succeeded(ibl_uniforms, "pbrIblUniforms"))
    return std::nullopt;
  const rendering::View view = orthoView(c.eye);
  const auto frame_uniforms =
      rg::pbrFrameUniforms(view, c.light, {c.ambient[0], c.ambient[1], c.ambient[2]});
  if (!context.succeeded(frame_uniforms, "pbrFrameUniforms"))
    return std::nullopt;
  const auto draw_uniforms =
      rg::meshPushConstants(rendering::Transform{}, {1.0F, 1.0F, 1.0F, c.tint_alpha});
  if (!context.succeeded(draw_uniforms, "draw uniforms"))
    return std::nullopt;
  if (!context.succeeded(rg::writePbrFrameUniforms(*frame_buffer, *frame_uniforms),
                         "write frame") ||
      !context.succeeded(rg::writeMeshDrawUniforms(*draw_buffer, 0, *slot_bytes, *draw_uniforms),
                         "write draw") ||
      !context.succeeded(rg::writePbrMaterialUniforms(*material_buffer, *packed),
                         "write material") ||
      !context.succeeded(rg::writePbrIblUniforms(*ibl_buffer, *ibl_uniforms), "write ibl") ||
      !context.succeeded(
          rg::updateMeshFrameDescriptor(device, *frame_layout, *frame_set, *frame_buffer),
          "frame descriptor") ||
      !context.succeeded(
          rg::updateMeshDrawDescriptor(device, *frame_layout, *frame_set, *draw_buffer),
          "draw descriptor") ||
      !context.succeeded(rg::updatePbrMaterialDescriptor(device, *material_layout, *material_set,
                                                         *material_buffer, *resolved),
                         "material descriptor") ||
      !context.succeeded(rg::updatePbrIblDescriptor(device, *ibl_layout, *ibl_set, ibl_bindings),
                         "ibl descriptor"))
    return std::nullopt;

  // Record, submit, read back.
  VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
  region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = VkExtent3D{size, size, 1};
  graphics::BufferDescription readback_description;
  readback_description.size = std::uint64_t{size} * size * 8;
  readback_description.usage = vk::BufferUsageFlagBits::eTransferDst;
  readback_description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_random_access);
  auto readback = graphics::createBuffer(gpu.allocator, readback_description);
  if (!context.succeeded(readback, "readback buffer"))
    return std::nullopt;
  auto command = rig.command_pool->allocatePrimary();
  if (!context.succeeded(command, "allocate") ||
      !context.succeeded(command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit), "begin"))
    return std::nullopt;
  if (!context.succeeded(graphics::recordImageBarrier(
                             device, *command, *rig.target,
                             {.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                              .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                              .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                              .old_layout = vk::ImageLayout::eUndefined,
                              .new_layout = vk::ImageLayout::eColorAttachmentOptimal,
                              .subresource_range = color_range}),
                         "barrier 1"))
    return std::nullopt;
  graphics::RenderingDescription rendering_description;
  rendering_description.render_area = vk::Rect2D{{0, 0}, {size, size}};
  rendering_description.color_attachments = {
      {&*rig.target, &*rig.view, vk::ImageLayout::eColorAttachmentOptimal,
       vk::AttachmentLoadOp::eClear, vk::AttachmentStoreOp::eStore,
       vk::ClearValue{vk::ClearColorValue{clear_color}}}};
  auto scope = graphics::recordBeginRendering(device, *command, rendering_description);
  if (!context.succeeded(scope, "recordBeginRendering"))
    return std::nullopt;
  const bool set = context.succeeded(graphics::recordSetViewport(
                                         device, *command,
                                         vk::Viewport{0.0F, 0.0F, static_cast<float>(size),
                                                      static_cast<float>(size), 0.0F, 1.0F}),
                                     "viewport") &&
                   context.succeeded(graphics::recordSetScissor(device, *command,
                                                                vk::Rect2D{{0, 0}, {size, size}}),
                                     "scissor");
  rg::PbrDrawParams params;
  params.draw.pipeline = &*pipeline;
  params.draw.layout = &*pipeline_layout;
  params.draw.frame_set = &*frame_set;
  params.draw.mesh = &mesh.info;
  params.draw.vertex_buffer = &mesh.buffers->vertex;
  params.draw.index_buffer = mesh.buffers->index ? &*mesh.buffers->index : nullptr;
  params.draw.placement = rg::MeshDataPlacement::uniform;
  params.draw.draw_uniform_buffer = &*draw_buffer;
  params.draw.draw_uniform_offset = 0;
  params.material_set = &*material_set;
  params.ibl_set = &*ibl_set;
  if (inspect) {
    Inspect context_for_inspect{device, *frame_layout, *pipeline_layout, mesh.info};
    inspect(params, context_for_inspect);
  }
  const bool drawn = set && context.succeeded(rg::recordPbrDraw(device, *command, *scope, params),
                                              c.name + ": recordPbrDraw");
  if (!context.succeeded(graphics::recordEndRendering(device, *command, std::move(*scope)),
                         "end") ||
      !drawn)
    return std::nullopt;
  if (!context.succeeded(graphics::recordImageBarrier(
                             device, *command, *rig.target,
                             {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                              .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
                              .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                              .dst_access = vk::AccessFlagBits2::eTransferRead,
                              .old_layout = vk::ImageLayout::eColorAttachmentOptimal,
                              .new_layout = vk::ImageLayout::eTransferSrcOptimal,
                              .subresource_range = color_range}),
                         "barrier 2") ||
      !context.succeeded(graphics::recordCopyImageToBuffer(device, *command, *rig.target,
                                                           vk::ImageLayout::eTransferSrcOptimal,
                                                           *readback, std::span{&region, 1}),
                         "copy to the readback buffer") ||
      !context.succeeded(command->end(), "end command"))
    return std::nullopt;
  const auto receipt = submitBlocking(rig, *command, c.name.c_str());
  if (!receipt)
    return std::nullopt;
  if (!context.succeeded(readback->map(), "map") ||
      !context.succeeded(readback->invalidate(), "invalidate"))
    return std::nullopt;
  const auto *bytes = static_cast<const std::byte *>(readback->mappedData());
  Frame frame;
  for (std::uint32_t y = 0; y < size; ++y) {
    for (std::uint32_t x = 0; x < size; ++x) {
      std::array<std::uint16_t, 4> half{};
      std::memcpy(half.data(), bytes + ((std::size_t{y} * size + x) * 8), 8);
      for (std::size_t k = 0; k < 4; ++k)
        frame.pixels[(std::size_t{y} * size) + x][k] = halfToFloat(half[k]);
    }
  }
  const auto unmapped = readback->unmap();
  context.succeeded(unmapped, "unmap");
  return frame;
}

// ---- Looking at the picture -----------------------------------------------------------------

double srgbToLinear(double c) {
  return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

std::string show(const Rgba &p) {
  return "(" + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]) +
         "," + std::to_string(p[3]) + ")";
}

void expectColor(const Frame &frame, const V3 &expected, double alpha, const std::string &what,
                 double relative = 0.025) {
  const Rgba &got = frame.center();
  bool ok = std::fabs(got[3] - alpha) < 0.01;
  for (std::size_t c = 0; c < 3; ++c)
    ok = ok && std::fabs(got[c] - expected[c]) <= 0.003 + relative * std::fabs(expected[c]);
  context.check(ok, what + ": centre pixel " + show(got) + ", expected (" +
                        std::to_string(expected[0]) + "," + std::to_string(expected[1]) + "," +
                        std::to_string(expected[2]) + "," + std::to_string(alpha) + ")");
}

void expectClear(const Frame &frame, const std::string &what) {
  const Rgba &got = frame.center();
  bool ok = true;
  for (std::size_t c = 0; c < 4; ++c)
    ok = ok && std::fabs(got[c] - clear_color[c]) < 0.002;
  context.check(ok, what + ": centre pixel " + show(got) + " is not the clear colour");
}

rendering::DirectionalLight obliqueLight(float intensity) {
  const double x = -0.3;
  const double y = -0.2;
  const double z = -0.9;
  const double length = std::sqrt(x * x + y * y + z * z);
  return {{1.0F, 0.9F, 0.8F},
          intensity,
          {static_cast<float>(x / length), static_cast<float>(y / length),
           static_cast<float>(z / length)}};
}

Lighting lightingOf(const Case &c, const Rig &rig) {
  (void)rig;
  Lighting l;
  l.light_travel = {c.light.direction[0], c.light.direction[1], c.light.direction[2]};
  l.light_color = {c.light.color[0], c.light.color[1], c.light.color[2]};
  l.light_intensity = c.light.intensity;
  l.ambient = {c.ambient[0], c.ambient[1], c.ambient[2]};
  l.ibl_intensity = c.ibl_intensity;
  return l;
}

Surface surfaceOf(const Case &c) {
  const rendering::Material &m = c.material;
  Surface s;
  s.base = {m.base_color_factor[0], m.base_color_factor[1], m.base_color_factor[2]};
  s.alpha = m.base_color_factor[3];
  s.metallic = m.metallic_factor;
  s.roughness = m.roughness_factor;
  s.emissive = {m.emissive_factor[0] * m.emissive_strength,
                m.emissive_factor[1] * m.emissive_strength,
                m.emissive_factor[2] * m.emissive_strength};
  s.position = centerPosition(c.eye);
  s.eye = {c.eye[0], c.eye[1], c.eye[2]};
  return s;
}

struct Pbr {
  float metallic;
  float roughness;
};
rendering::Material lit(const std::array<float, 3> &base, Pbr pbr) {
  const float metallic = pbr.metallic;
  const float roughness = pbr.roughness;
  rendering::Material m = rendering::defaultMaterial();
  m.base_color_factor = {base[0], base[1], base[2], 1.0F};
  m.metallic_factor = metallic;
  m.roughness_factor = roughness;
  return m;
}

void checkLit(Rig &rig, const std::string &device) {
  const asset::ImageData &lut = rig.ibl_data->brdf_lut;
  struct Row {
    const char *name;
    rendering::Material material;
    float light;
  };
  const std::vector<Row> rows{
      {"dielectric, one light and the environment", lit({0.8F, 0.5F, 0.2F}, {0.0F, 0.6F}), 2.0F},
      {"metal, one light and the environment", lit({0.9F, 0.6F, 0.3F}, {1.0F, 0.3F}), 2.0F},
      {"dielectric, roughness 0, environment only", lit({0.8F, 0.5F, 0.2F}, {0.0F, 0.0F}), 0.0F},
      {"dielectric, roughness 1, environment only", lit({0.8F, 0.5F, 0.2F}, {0.0F, 1.0F}), 0.0F},
      {"metal, roughness 0, environment only", lit({0.9F, 0.6F, 0.3F}, {1.0F, 0.0F}), 0.0F},
      {"metal, roughness 1, environment only", lit({0.9F, 0.6F, 0.3F}, {1.0F, 1.0F}), 0.0F},
  };
  for (const Row &row : rows) {
    Case c;
    c.name = device + ": " + row.name;
    c.material = row.material;
    c.light = obliqueLight(row.light);
    const auto frame = render(rig, c);
    if (!frame)
      continue;
    expectColor(*frame, shade(surfaceOf(c), lightingOf(c, rig), lut), 1.0, c.name);
  }
}

void checkNormalMap(Rig &rig, const std::string &device) {
  const asset::ImageData &lut = rig.ibl_data->brdf_lut;
  GpuTexture normal_texture;
  if (!makeTexture(
          rig, makeRgba8(2, 2, std::vector<std::array<std::uint8_t, 4>>(4, {200, 190, 230, 255})),
          ag::TextureRole::normal_map, normal_texture))
    return;
  for (const bool tangent : {true, false}) {
    for (const float scale : {1.0F, 0.5F}) {
      Case c;
      c.name = device + ": normal map " + (tangent ? "with a vertex tangent" : "from derivatives") +
               ", scale " + std::to_string(scale);
      c.material = lit({0.6F, 0.6F, 0.6F}, {0.0F, 0.8F});
      c.material.normal_texture =
          rendering::TextureSlot{0, 0, std::nullopt, rendering::TextureRole::normal_map};
      c.material.normal_scale = scale;
      c.tangent = tangent;
      c.table = {&normal_texture};
      c.light = obliqueLight(3.0F);
      c.ibl_intensity = 0.0F;
      const auto frame = render(rig, c);
      if (!frame)
        continue;
      Surface s = surfaceOf(c);
      // tangent space x along +X (increasing u), y along +Y (decreasing v), z along the normal.
      s.normal = {(200.0 / 255.0 * 2 - 1) * scale, (190.0 / 255.0 * 2 - 1) * scale,
                  230.0 / 255.0 * 2 - 1};
      expectColor(*frame, shade(s, lightingOf(c, rig), lut), 1.0, c.name, 0.03);
    }
  }
}

void checkOthers(Rig &rig, const std::string &device) {
  const asset::ImageData &lut = rig.ibl_data->brdf_lut;
  {
    // Emissive: factor * strength * texture, nothing else (black base, no light).
    GpuTexture emissive;
    if (makeTexture(rig, makeRgba8(1, 1, {{{128, 255, 0, 255}}}), ag::TextureRole::srgb_color,
                    emissive)) {
      Case c;
      c.name = device + ": emissive";
      c.material = lit({0.0F, 0.0F, 0.0F}, {0.0F, 0.5F});
      c.material.emissive_factor = {0.2F, 0.1F, 0.05F};
      c.material.emissive_strength = 3.0F;
      c.material.emissive_texture =
          rendering::TextureSlot{0, 0, std::nullopt, rendering::TextureRole::srgb_color};
      c.table = {&emissive};
      c.ibl_intensity = 0.0F;
      if (const auto frame = render(rig, c)) {
        const V3 expected{0.6 * srgbToLinear(128.0 / 255.0), 0.3, 0.0};
        expectColor(*frame, expected, 1.0, c.name, 0.01);
      }
    }
  }
  {
    // Occlusion scales the indirect light (environment and ambient) only.
    GpuTexture occlusion;
    if (makeTexture(rig, makeRgba8(1, 1, {{{128, 0, 0, 255}}}), ag::TextureRole::linear_data,
                    occlusion)) {
      for (const float strength : {1.0F, 0.5F}) {
        Case c;
        c.name = device + ": occlusion, strength " + std::to_string(strength);
        c.material = lit({0.7F, 0.7F, 0.7F}, {0.0F, 0.5F});
        c.material.occlusion_texture =
            rendering::TextureSlot{0, 0, std::nullopt, rendering::TextureRole::linear_data};
        c.material.occlusion_strength = strength;
        c.table = {&occlusion};
        c.ambient = {0.1F, 0.1F, 0.1F};
        if (const auto frame = render(rig, c)) {
          Surface s = surfaceOf(c);
          s.occlusion = 1.0 + strength * (128.0 / 255.0 - 1.0);
          expectColor(*frame, shade(s, lightingOf(c, rig), lut), 1.0, c.name);
        }
      }
    }
  }
  {
    // Alpha mask (unlit, so the colour is the texture): below the cutoff the pixel is discarded.
    for (const std::uint8_t alpha :
         {static_cast<std::uint8_t>(77), static_cast<std::uint8_t>(191)}) {
      GpuTexture texture;
      if (!makeTexture(rig, makeRgba8(1, 1, {{{255, 128, 0, alpha}}}, true),
                       ag::TextureRole::srgb_color, texture))
        continue;
      Case c;
      c.name = device + ": alpha mask, alpha " + std::to_string(alpha) + "/255, cutoff 0.5";
      c.material = rendering::defaultMaterial();
      c.material.unlit = true;
      c.material.alpha_mode = rendering::AlphaMode::mask;
      c.material.base_color_texture =
          rendering::TextureSlot{0, 0, std::nullopt, rendering::TextureRole::srgb_color};
      c.table = {&texture};
      const auto frame = render(rig, c);
      if (!frame)
        continue;
      if (alpha < 128)
        expectClear(*frame, c.name);
      else
        expectColor(*frame, {1.0, srgbToLinear(128.0 / 255.0), 0.0}, 1.0, c.name, 0.01);
    }
  }
  {
    // Alpha blend (unlit): straight alpha over the clear colour.
    Case c;
    c.name = device + ": alpha blend";
    c.material = rendering::defaultMaterial();
    c.material.unlit = true;
    c.material.alpha_mode = rendering::AlphaMode::blend;
    c.material.base_color_factor = {1.0F, 0.5F, 0.0F, 0.25F};
    if (const auto frame = render(rig, c)) {
      const V3 expected{1.0 * 0.25 + clear_color[0] * 0.75, 0.5 * 0.25 + clear_color[1] * 0.75,
                        0.0 + clear_color[2] * 0.75};
      expectColor(*frame, expected, 0.25 + 1.0 * 0.75, c.name, 0.01);
    }
  }
  {
    // KHR_texture_transform on an unlit material: a 2 x 1 texture, left red, right green.
    GpuTexture texture;
    if (makeTexture(rig, makeRgba8(2, 1, {{{255, 0, 0, 255}}, {{0, 255, 0, 255}}}),
                    ag::TextureRole::srgb_color, texture)) {
      struct T {
        const char *name;
        std::optional<rendering::TextureTransform> transform;
        bool green;
      };
      rendering::TextureTransform offset;
      offset.offset = {-0.5F, 0.0F};
      rendering::TextureTransform scale;
      scale.scale = {0.5F, 1.0F};
      rendering::TextureTransform rotate;
      rotate.rotation = 1.5707963267948966F;
      rotate.offset = {1.0F, 0.0F};
      const std::vector<T> rows{{"none", std::nullopt, true},
                                {"offset -0.5", offset, false},
                                {"scale 0.5", scale, false},
                                {"rotation 90 degrees and offset (1, 0)", rotate, false}};
      for (const T &row : rows) {
        Case c;
        c.name = device + ": texture transform " + row.name;
        c.material = rendering::defaultMaterial();
        c.material.unlit = true;
        c.material.base_color_texture =
            rendering::TextureSlot{0, 0, row.transform, rendering::TextureRole::srgb_color};
        c.table = {&texture};
        if (const auto frame = render(rig, c))
          expectColor(*frame, row.green ? V3{0, 1, 0} : V3{1, 0, 0}, 1.0, c.name, 0.01);
      }
    }
  }
  {
    // Double sided: seen from behind the normal is flipped (environment only); single sided is
    // culled.
    for (const bool double_sided : {true, false}) {
      Case c;
      c.name = device + std::string(": quad seen from behind, ") +
               (double_sided ? "double sided" : "single sided");
      c.material = lit({0.7F, 0.7F, 0.7F}, {0.0F, 0.5F});
      c.material.double_sided = double_sided;
      c.eye = {0.0F, 0.0F, -3.0F};
      c.light = obliqueLight(0.0F);
      const auto frame = render(rig, c);
      if (!frame)
        continue;
      if (double_sided) {
        Surface s = surfaceOf(c);
        s.normal = {0, 0, -1};
        expectColor(*frame, shade(s, lightingOf(c, rig), lut), 1.0, c.name);
      } else {
        expectClear(*frame, c.name);
      }
    }
  }
}

void checkValidation(Rig &rig, const std::string &device) {
  const auto bad = [&](const auto &result, auto error, const std::string &what) {
    context.check(!result && result.error().code() == make_error_code(error),
                  device + ": " + what + ": expected " + make_error_code(error).message());
  };
  rg::PbrPipelineRequest request;
  request.color_format = target_format;
  request.variant = rg::pbrVariantOf(rendering::defaultMaterial(), true, false);
  for (const rg::MeshDataPlacement placement :
       {rg::MeshDataPlacement::push_full, rg::MeshDataPlacement::push_compact,
        rg::MeshDataPlacement{}}) {
    request.placement = placement;
    bad(rg::pbrPipelineDescription(rig.quad_tangents.info, request),
        rg::PbrError::unsupported_placement, "pipeline description for a push placement or none");
  }
  request.placement = rg::MeshDataPlacement::uniform;
  context.succeeded(rg::pbrPipelineDescription(rig.quad_tangents.info, request),
                    "uniform placement is accepted");
  bad(rg::pbrPipelineDescription(rig.quad_plain.info, request), rg::PbrError::missing_attribute,
      "a tangent variant for a mesh without a tangent");
  request.variant.tangent = false;
  request.variant.vertex_color = true;
  bad(rg::pbrPipelineDescription(rig.quad_plain.info, request),
      rg::MeshDrawError::missing_attribute, "a vertex colour variant for a mesh without a colour");
  request.variant.vertex_color = false;
  request.color_format = vk::Format::eUndefined;
  bad(rg::pbrPipelineDescription(rig.quad_plain.info, request), rg::PbrError::invalid_request,
      "an undefined colour format");

  {
    const rg::PbrDrawParams params;
    bad(rg::validatePbrDraw(params), rg::PbrError::unsupported_placement,
        "a default PbrDrawParams");
    rg::PbrDrawParams uniform;
    uniform.draw.placement = rg::MeshDataPlacement::uniform;
    bad(rg::validatePbrDraw(uniform), rg::PbrError::null_resource,
        "a uniform PbrDrawParams without sets");
  }

  // The recorder-time mismatches, found by validatePbrDraw before anything is recorded.
  Case c;
  c.name = device + ": validation fixture";
  c.material = lit({0.5F, 0.5F, 0.5F}, {0.0F, 0.5F});
  render(rig, c, [&](rg::PbrDrawParams &params, Inspect &inspect) {
    context.succeeded(rg::validatePbrDraw(params), "the fixture's draw is valid");
    {
      // A layout with the frame set only.
      const auto description = rg::pbrPipelineLayoutDescription();
      const std::array<const graphics::DescriptorSetLayout *, 1> frame_only{&inspect.frame_layout};
      auto layout = graphics::createPipelineLayout(inspect.device, frame_only, *description);
      if (context.succeeded(layout, "frame only layout")) {
        rg::PbrDrawParams wrong = params;
        wrong.draw.layout = &*layout;
        bad(rg::validatePbrDraw(wrong), rg::PbrError::layout_mismatch,
            "a layout without sets 1 and 2");
      }
    }
    {
      // A lambert pipeline (no PBR specialization constants) with the PBR layout.
      auto vertex = rg::createMeshShaderModule(
          inspect.device,
          rg::meshVertexShaderFor(rg::MeshShading::lambert, false, rg::MeshDataPlacement::uniform));
      auto fragment = rg::createMeshShaderModule(
          inspect.device, rg::meshFragmentShaderFor(rg::MeshShading::lambert));
      rg::MeshPipelineRequest mesh_request;
      mesh_request.placement = rg::MeshDataPlacement::uniform;
      mesh_request.shading = rg::MeshShading::lambert;
      mesh_request.color_format = target_format;
      const auto description = rg::meshPipelineDescription(inspect.mesh, mesh_request);
      if (context.succeeded(vertex, "lambert vertex") &&
          context.succeeded(fragment, "lambert fragment") &&
          context.succeeded(description, "lambert description")) {
        auto pipeline = graphics::createGraphicsPipeline(inspect.device, inspect.layout, *vertex,
                                                         *fragment, *description);
        if (context.succeeded(pipeline, "lambert pipeline")) {
          rg::PbrDrawParams wrong = params;
          wrong.draw.pipeline = &*pipeline;
          bad(rg::validatePbrDraw(wrong), rg::PbrError::pipeline_mismatch,
              "a pipeline that is not a PBR pipeline");
        }
      }
    }
    {
      rg::PbrDrawParams wrong = params;
      wrong.draw.placement = rg::MeshDataPlacement::push_compact;
      bad(rg::validatePbrDraw(wrong), rg::PbrError::unsupported_placement,
          "the recorder refuses push_compact");
    }
  });

  // Descriptor writes: an empty slot, an invalid buffer.
  const auto buffer = graphics::createBuffer(rig.gpu.allocator, rg::pbrMaterialBufferDescription());
  if (context.succeeded(buffer, "buffer")) {
    rg::PbrMaterialTextures empty;
    bad(rg::pbrMaterialDescriptorWrites(*buffer, empty), rg::PbrError::null_resource,
        "a material slot without a texture");
    rg::PbrIblBindings none;
    bad(rg::pbrIblDescriptorWrites(none), rg::PbrError::null_resource,
        "empty environment bindings");
  }
  rendering::Material material = rendering::defaultMaterial();
  material.base_color_texture =
      rendering::TextureSlot{3, 0, std::nullopt, rendering::TextureRole::srgb_color};
  bad(rg::resolvePbrTextures(material, {}, *rig.defaults), rg::PbrError::invalid_texture_index,
      "a texture index outside the table");
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &gpu) {
  Rig rig{gpu};
  const int before = context.failures;
  if (initRig(rig)) {
    checkLit(rig, gpu.device_name);
    checkNormalMap(rig, gpu.device_name);
    checkOthers(rig, gpu.device_name);
    checkValidation(rig, gpu.device_name);
  }
  return context.failures == before ? gpu_loop::DeviceOutcome::passed
                                    : gpu_loop::DeviceOutcome::failed;
}

} // namespace
// NOLINTEND(bugprone-unchecked-optional-access)

int main() {
  const int status =
      gpu_loop::runOnEveryDevice({test_name, "pbr_draw", "terreate-pbr-draw"}, exercise);
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
