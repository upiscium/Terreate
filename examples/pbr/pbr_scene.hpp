// The GPU side of examples/pbr, without a window: everything that does not depend on the size of
// the Swapchain. It is shared by the example (main.cpp, which owns the window, the Swapchain and
// the frame loop) and by an offscreen CTest that draws the same scene into an image on every
// device, so that the gate runs this code even where no window system exists.
//
// What a Scene does, in the order of docs/architecture/rendering_graphics.md ("The PBR preset"):
//   1. makes ONE procedural mesh (asset::uvSphere with tangents) and uploads it
//      (asset_graphics::uploadMeshBlocking), keeping the buffers and the MeshDrawInfo;
//   2. uploads the environment (`asset::IblData`, built by the caller: environment() below makes
//      the procedural sky of examples/ibl) with asset_graphics::uploadIblBlocking and binds it
//      through `PbrIblBindings`: one uniform block and one set, for every draw;
//   3. creates the three 1x1 default textures with the EXPLICIT steps (createPbrDefaultTextures,
//      preparePbrDefaultTextureUpload, recordPbrDefaultTextureUpload), records and submits that
//      upload itself with a fence of its own and keeps the staging until the fence is signaled;
//   4. makes the materials: 25 spheres of one base colour whose metallic factor grows along one
//   axis
//      and whose roughness grows along the other (no textures: every slot is bound to a default
//      texture), and one sphere with a "glTF-like" `rendering::Material` made from values only (no
//      file): a procedural checker base colour, a procedural bump normal map, an emissive factor, a
//      texture transform (scale 2) and `double_sided`. The textures are uploaded with
//      asset_graphics::withTextureRole + uploadImageBlocking, and `resolvePbrTextures` turns the
//      material's slots into bindings with the small texture table and the default textures;
//   5. creates the shader modules, the three descriptor set layouts, the pipeline layout, a
//      descriptor pool, per frame slot a frame uniform buffer and a per-draw uniform buffer (one
//      aligned slot per draw), per material a uniform block and a set, and one pipeline per
//      distinct `PbrVariant` (the grid is opaque; the glTF-like sphere is double sided);
//   6. per frame, writes the frame uniforms (`pbrFrameUniforms`: a View, one directional light, the
//      camera position) and the per-draw blocks into the slot's buffers, and records one
//      `recordPbrDraw` per sphere into the application's own rendering scope.
// It never begins rendering, sets no viewport or scissor, records no barrier for the frame, submits
// nothing for the frame and waits for nothing except the uploads of Scene::create: those stay with
// the caller.
#ifndef TERREATE_EXAMPLES_PBR_PBR_SCENE_HPP
#define TERREATE_EXAMPLES_PBR_PBR_SCENE_HPP

#include <terreate/asset/ibl_data.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/asset/mesh_data.hpp>
#include <terreate/asset/primitives.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/mesh_draw_info.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/integration/asset_graphics/ibl_upload.hpp>
#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/mesh_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/texture_upload.hpp>
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/pbr_draw.hpp>
#include <terreate/integration/rendering_graphics/pbr_shaders.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

#include "ibl_content.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <functional>
#include <iostream>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pbr_example {
namespace graphics = terreate::graphics;
namespace asset = terreate::asset;
namespace ag = terreate::integration::asset_graphics;
namespace rg = terreate::integration::rendering_graphics;
namespace rendering = terreate::rendering;

/// The same error with the step that failed added as context.
template <typename T>
[[nodiscard]] std::unexpected<terreate::Error> failed(const terreate::Result<T> &result,
                                                      std::string_view step) {
  return std::unexpected(
      terreate::Error(result.error().code(), std::string(step), result.error().detail()));
}

// ---- What the scene looks like: plain numbers, so that a test can compute what it must see -----

/// The clear colour of the colour attachment (linear radiance).
inline constexpr std::array<float, 4> clear_color{0.04F, 0.045F, 0.06F, 1.0F};

/// The camera: a perspective view straight at the middle of the picture (the grid of spheres and
/// the glTF-like sphere next to it), `eLess` depth in 0..1.
inline constexpr rendering::Vec3 camera_eye{1.15F, 0.0F, 7.8F};
inline constexpr rendering::Vec3 camera_target{1.15F, 0.0F, 0.0F};
inline constexpr float camera_fov_y = 0.7853981634F; // 45 degrees
inline constexpr float camera_near = 0.1F;
inline constexpr float camera_far = 50.0F;

/// The one directional light: colour, intensity (the radiance a surface facing it receives times
/// pi) and the rotation speed of its direction about +Y (radians per second).
inline constexpr rendering::Vec3 light_color{1.0F, 0.95F, 0.9F};
inline constexpr float light_intensity = 3.0F;
inline constexpr float light_turn_per_second = 0.6F;
/// The ambient colour of the frame uniforms: none (the environment is the ambient light).
inline constexpr rendering::Vec3 ambient_color{0.0F, 0.0F, 0.0F};

/// The grid: `grid_size` x `grid_size` spheres, `grid_pitch` apart, centred on x = 0 and y = 0.
/// Metallic grows from 0 to 1 along +x (column `i`), roughness from `roughness_min` to 1 downwards
/// (row `j`, 0 at the top).
inline constexpr std::uint32_t grid_size = 5;
inline constexpr float grid_pitch = 1.12F;
inline constexpr float roughness_min = 0.05F;
inline constexpr std::array<float, 3> base_color{0.9F, 0.55F, 0.25F};
/// The glTF-like sphere, to the right of the grid.
inline constexpr rendering::Vec3 gltf_position{4.1F, 0.0F, 0.0F};
inline constexpr float gltf_scale = 2.0F;
/// Indices of the draws: the grid (row-major, `j * grid_size + i`), then the glTF-like sphere.
inline constexpr std::size_t grid_count = std::size_t{grid_size} * grid_size;
inline constexpr std::size_t gltf_index = grid_count;
inline constexpr std::size_t item_count = grid_count + 1;
/// The radius of the unit sphere mesh (a transform scales it).
inline constexpr float sphere_radius = 0.5F;

/// The metallic factor of column `i` and the roughness factor of row `j`.
[[nodiscard]] inline auto gridMetallic(std::uint32_t i) -> float {
  return static_cast<float>(i) / static_cast<float>(grid_size - 1);
}
[[nodiscard]] inline auto gridRoughness(std::uint32_t j) -> float {
  return roughness_min +
         ((1.0F - roughness_min) * static_cast<float>(j) / static_cast<float>(grid_size - 1));
}
/// The centre of the sphere of column `i`, row `j`.
[[nodiscard]] inline auto gridPosition(std::uint32_t i, std::uint32_t j) -> rendering::Vec3 {
  const float half = 0.5F * static_cast<float>(grid_size - 1);
  return {(static_cast<float>(i) - half) * grid_pitch, (half - static_cast<float>(j)) * grid_pitch,
          0.0F};
}

/// The light at `seconds`: travelling from the upper left in front of the spheres, turning about
/// +Y (unit direction).
[[nodiscard]] inline auto sceneLight(float seconds) -> rendering::DirectionalLight {
  const float angle = 0.6F + (light_turn_per_second * seconds);
  const float x = 0.8F * std::sin(angle);
  const float y = -0.5F;
  const float z = -0.8F * std::cos(angle);
  const float length = std::sqrt((x * x) + (y * y) + (z * z));
  rendering::DirectionalLight light;
  light.color = light_color;
  light.intensity = light_intensity;
  light.direction = {x / length, y / length, z / length};
  return light;
}

/// The camera for a render area of `aspect` (width / height).
[[nodiscard]] inline auto sceneView(float aspect) -> terreate::Result<rendering::View> {
  const auto view = rendering::lookAt(camera_eye, camera_target, {0.0F, 1.0F, 0.0F});
  if (!view)
    return std::unexpected(view.error());
  const rendering::ProjectionOptions options{.depth = terreate::geometry::DepthRange::zero_to_one,
                                             .reversed_z = false,
                                             .infinite_far = false};
  const auto projection =
      rendering::perspectiveFov({camera_fov_y, aspect, camera_near, camera_far}, options);
  if (!projection)
    return std::unexpected(projection.error());
  return rendering::makeView(*view, *projection, options);
}

/// One draw: where the sphere is and which material it uses (the index of `Scene::materials()`).
struct Item {
  rendering::Transform transform{};
  std::size_t material = 0;
};

/// The material of the grid sphere of column `i`, row `j`: a base colour factor, metallic and
/// roughness, no textures.
[[nodiscard]] inline auto gridMaterial(std::uint32_t i, std::uint32_t j) -> rendering::Material {
  rendering::Material material = rendering::defaultMaterial();
  material.base_color_factor = {base_color[0], base_color[1], base_color[2], 1.0F};
  material.metallic_factor = gridMetallic(i);
  material.roughness_factor = gridRoughness(j);
  return material;
}

/// The indices of the glTF-like material's two textures in the application's texture table.
inline constexpr std::size_t checker_texture = 0;
inline constexpr std::size_t bump_texture = 1;
inline constexpr std::uint32_t texture_size = 64;
inline constexpr std::uint32_t checker_cells = 8;
/// The two colours of the checker (sRGB-encoded 8-bit, a light and a dark one).
inline constexpr std::array<std::uint8_t, 4> checker_light{235, 220, 200, 255};
inline constexpr std::array<std::uint8_t, 4> checker_dark{40, 32, 28, 255};

/// The glTF-like material, from `rendering::Material` values alone: the checker as base colour, the
/// bump as normal map (both with a texture transform that repeats them twice), an emissive factor,
/// a dielectric of middle roughness, `double_sided`.
[[nodiscard]] inline auto gltfMaterial() -> rendering::Material {
  rendering::Material material = rendering::defaultMaterial();
  rendering::TextureTransform transform;
  transform.scale = {2.0F, 2.0F};
  material.base_color_texture =
      rendering::TextureSlot{checker_texture, 0, transform, rendering::TextureRole::srgb_color};
  material.normal_texture =
      rendering::TextureSlot{bump_texture, 0, transform, rendering::TextureRole::normal_map};
  material.normal_scale = 1.0F;
  material.metallic_factor = 0.0F;
  material.roughness_factor = 0.45F;
  material.emissive_factor = {0.02F, 0.03F, 0.05F};
  material.double_sided = true;
  return material;
}

/// The checker as an `asset::ImageData` (rgba8, sRGB, `texture_size` square, `checker_cells` cells
/// a side).
[[nodiscard]] inline auto checkerImage() -> terreate::Result<asset::ImageData> {
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.interpretation = asset::ColorInterpretation::srgb;
  image.alpha = asset::AlphaMode::none;
  image.extent = {texture_size, texture_size, 1};
  auto layout = asset::packedLayout(image.format, image.extent, 1, 1);
  if (!layout)
    return std::unexpected(layout.error());
  image.data.resize(layout->byte_size);
  image.subresources = std::move(layout->subresources);
  const std::uint32_t cell = texture_size / checker_cells;
  for (std::uint32_t y = 0; y < texture_size; ++y) {
    for (std::uint32_t x = 0; x < texture_size; ++x) {
      const bool light = (((x / cell) + (y / cell)) % 2) == 0;
      const auto &texel = light ? checker_light : checker_dark;
      std::ranges::copy(std::as_bytes(std::span{texel}),
                        image.data.data() + ((std::size_t{y} * texture_size + x) * 4));
    }
  }
  return image;
}

/// A bump normal map as an `asset::ImageData` (rgba8, linear): the height field
/// `sin(4 pi u) * sin(4 pi v)`, its tangent-space normal encoded as `0.5 * n + 0.5`.
[[nodiscard]] inline auto bumpImage() -> terreate::Result<asset::ImageData> {
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.interpretation = asset::ColorInterpretation::linear;
  image.alpha = asset::AlphaMode::none;
  image.extent = {texture_size, texture_size, 1};
  auto layout = asset::packedLayout(image.format, image.extent, 1, 1);
  if (!layout)
    return std::unexpected(layout.error());
  image.data.resize(layout->byte_size);
  image.subresources = std::move(layout->subresources);
  constexpr double two_pi = 2.0 * std::numbers::pi;
  constexpr double frequency = 2.0; // bumps per texture side
  constexpr double strength = 0.9;  // the slope of the height field, before normalisation
  for (std::uint32_t y = 0; y < texture_size; ++y) {
    for (std::uint32_t x = 0; x < texture_size; ++x) {
      const double u = (static_cast<double>(x) + 0.5) / texture_size;
      const double v = (static_cast<double>(y) + 0.5) / texture_size;
      const double dh_du = frequency * two_pi * std::cos(frequency * two_pi * u) *
                           std::sin(frequency * two_pi * v) / two_pi;
      const double dh_dv = frequency * two_pi * std::sin(frequency * two_pi * u) *
                           std::cos(frequency * two_pi * v) / two_pi;
      double nx = -strength * dh_du;
      double ny = -strength * dh_dv;
      double nz = 1.0;
      const double length = std::sqrt((nx * nx) + (ny * ny) + (nz * nz));
      nx /= length;
      ny /= length;
      nz /= length;
      const std::array<std::uint8_t, 4> texel{
          static_cast<std::uint8_t>(std::lround((0.5 * nx + 0.5) * 255.0)),
          static_cast<std::uint8_t>(std::lround((0.5 * ny + 0.5) * 255.0)),
          static_cast<std::uint8_t>(std::lround((0.5 * nz + 0.5) * 255.0)), 255};
      std::ranges::copy(std::as_bytes(std::span{texel}),
                        image.data.data() + ((std::size_t{y} * texture_size + x) * 4));
    }
  }
  return image;
}

/// The environment: the procedural HDR sky of examples/ibl (`ibl_example::skyEnvironment`) turned
/// into an `asset::IblData` by `ibl_example::buildContent`. Small settings (a 64 texel face, six
/// mip levels); nothing is read from a file.
[[nodiscard]] inline auto environment() -> terreate::Result<asset::IblData> {
  const ibl_example::IblSettings settings{};
  const auto sky = ibl_example::skyEnvironment(settings);
  if (!sky)
    return failed(sky, "the procedural sky");
  auto content = ibl_example::buildContent(*sky, settings);
  if (!content)
    return failed(content, "build the IblData");
  return std::move(content->data);
}

/// Whether `data` can be sampled on `candidate`: R32G32B32A32_SFLOAT and R32G32_SFLOAT must support
/// sampling with linear filtering (an OPTIONAL capability) and the images must fit the limits.
/// The error is `IblUploadError::device_format_unsupported`, `linear_filter_unsupported`,
/// `array_layers_exceeded` or `image_dimension_exceeded` for a device that cannot (the caller
/// reports it: nothing here substitutes another format), any other error is a failed query or
/// plan.
[[nodiscard]] inline auto checkIblDeviceSupport(const graphics::Instance &instance,
                                                const graphics::PhysicalDeviceCandidate &candidate,
                                                const asset::IblData &data)
    -> terreate::Result<void> {
  const auto plan = ag::planIblUpload(data, {});
  if (!plan)
    return failed(plan, "plan the IBL upload");
  const auto rgba =
      graphics::queryFormatProperties(instance, candidate, vk::Format::eR32G32B32A32Sfloat);
  const auto rg32 = graphics::queryFormatProperties(instance, candidate, vk::Format::eR32G32Sfloat);
  if (!rgba)
    return failed(rgba, "query R32G32B32A32_SFLOAT");
  if (!rg32)
    return failed(rg32, "query R32G32_SFLOAT");
  if (auto support = ag::checkIblSupport(*plan, {*rgba, *rg32}); !support)
    return support;
  return ag::checkIblLimits(*plan, candidate.capabilities().properties.limits);
}

/// What the application decides when it makes a Scene.
struct SceneOptions {
  /// `VkPhysicalDeviceLimits::minUniformBufferOffsetAlignment` of the device: the size of a slot of
  /// the per-draw buffer is rounded up to it.
  std::uint32_t uniform_offset_alignment = 0;
  /// `VkPhysicalDeviceLimits::maxPushConstantsSize` of the device (128 is guaranteed).
  std::uint32_t max_push_constants_size = 128;
};

/// A texture of the application's table: the image, its view and its sampler.
struct GpuTexture {
  std::optional<graphics::Image> image{};
  std::optional<graphics::ImageView> view{};
  std::optional<graphics::Sampler> sampler{};
  [[nodiscard]] auto binding() const -> rg::PbrTextureBinding {
    return {&*image, &*view, &*sampler};
  }
};

/// A material on the GPU: the `rendering::Material` it came from, its uniform block and its set.
struct GpuMaterial {
  rendering::Material material{};
  std::size_t pipeline = 0;
  std::optional<graphics::Buffer> buffer{};
  std::optional<graphics::DescriptorSet> set{};
};

class Scene {
public:
  Scene(const Scene &) = delete;
  Scene &operator=(const Scene &) = delete;
  Scene(Scene &&) noexcept = default;
  Scene &operator=(Scene &&) noexcept = default;
  ~Scene() = default;

  /// Everything that depends on the device but not on the Swapchain, for a colour attachment of
  /// `color_format` and a depth attachment of `depth_format`, with `frame_slots` uniform buffers
  /// (one per frame in flight), lit by `environment` (`environment()`; the device must have passed
  /// `checkIblDeviceSupport`). The allocator, the device and the queue must outlive the scene. The
  /// uploads (the mesh, the textures, the environment, the default textures) are blocking: they
  /// happen once, before the frame loop.
  [[nodiscard]] static auto create(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, vk::Format color_format,
                                   vk::Format depth_format, std::uint32_t frame_slots,
                                   const SceneOptions &options, const asset::IblData &environment)
      -> terreate::Result<Scene>;

  /// The pipelines depend on the attachment formats only: rebuild them when the format of the
  /// Swapchain (or of the depth image) changes. No frame that uses the old ones may be in flight.
  [[nodiscard]] auto rebuildPipelines(const graphics::Device &device, vk::Format color_format,
                                      vk::Format depth_format) -> terreate::Result<void>;

  /// Sets the time of the animation (the turn of the light). Call it BEFORE `updateFrame`.
  void setTime(float seconds) { seconds_ = seconds; }

  /// Writes the frame uniforms of `view`, the scene's light at the current time and the per-draw
  /// blocks into the buffers of `slot`. The GPU must not be reading them (wait for the fence of the
  /// frame that used the slot last).
  [[nodiscard]] auto updateFrame(std::uint32_t slot, const rendering::View &view)
      -> terreate::Result<void>;

  /// Records the draws of every sphere into `scope` (the caller's rendering scope, with its
  /// viewport and scissor set), reading the frame uniforms of `slot`.
  [[nodiscard]] auto recordDraws(const graphics::Device &device,
                                 const graphics::CommandBuffer &command,
                                 const graphics::RenderingScope &scope, std::uint32_t slot) const
      -> terreate::Result<void>;

  [[nodiscard]] auto items() const noexcept -> std::span<const Item> { return items_; }
  [[nodiscard]] auto materials() const noexcept -> std::span<const GpuMaterial> {
    return materials_;
  }
  [[nodiscard]] auto pipelineCount() const noexcept -> std::size_t { return variants_.size(); }

private:
  Scene() = default;

  [[nodiscard]] auto submitBlocking(
      const graphics::Device &device, graphics::Queue queue, graphics::CommandPool &pool,
      const std::function<terreate::Result<void>(const graphics::CommandBuffer &)> &record,
      std::string_view what) -> terreate::Result<void>;
  [[nodiscard]] auto uploadMesh(const graphics::Device &device,
                                const graphics::Allocator &allocator, graphics::Queue queue)
      -> terreate::Result<void>;
  [[nodiscard]] auto uploadTexture(const graphics::Device &device,
                                   const graphics::Allocator &allocator, graphics::Queue queue,
                                   asset::ImageData image, ag::TextureRole role)
      -> terreate::Result<GpuTexture>;
  [[nodiscard]] auto uploadContent(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, const asset::IblData &environment)
      -> terreate::Result<void>;
  [[nodiscard]] auto createState(graphics::Device &device, const graphics::Allocator &allocator,
                                 std::uint32_t frame_slots, const SceneOptions &options)
      -> terreate::Result<void>;

  float seconds_ = 0.0F;
  std::vector<Item> items_{};
  graphics::MeshDrawInfo mesh_info_{};
  std::optional<ag::MeshBuffers> mesh_buffers_{};
  // The application's texture table of the glTF-like material (see checker_texture, bump_texture).
  std::vector<GpuTexture> textures_{};
  std::optional<rg::PbrDefaultTextures> defaults_{};
  std::optional<ag::IblGpu> ibl_{};
  std::vector<GpuMaterial> materials_{};
  // The distinct PbrVariants of the materials, one pipeline each.
  std::vector<rg::PbrVariant> variants_{};
  // Declared so that destruction goes from the pipelines to the layouts and modules they were made
  // from, and from the sets to their pool.
  std::optional<graphics::ShaderModule> vertex_module_{};
  std::optional<graphics::ShaderModule> fragment_module_{};
  std::optional<graphics::DescriptorSetLayout> frame_layout_{};
  std::optional<graphics::DescriptorSetLayout> material_layout_{};
  std::optional<graphics::DescriptorSetLayout> ibl_layout_{};
  std::optional<graphics::PipelineLayout> pipeline_layout_{};
  std::optional<graphics::DescriptorPool> descriptor_pool_{};
  std::vector<graphics::Buffer> frame_buffers_{};
  std::vector<graphics::Buffer> draw_buffers_{};
  std::vector<graphics::DescriptorSet> frame_sets_{};
  std::optional<graphics::Buffer> ibl_buffer_{};
  std::optional<graphics::DescriptorSet> ibl_set_{};
  std::uint32_t slot_bytes_ = 0;
  std::vector<std::optional<graphics::GraphicsPipeline>> pipelines_{};
};

inline auto Scene::submitBlocking(
    const graphics::Device &device, graphics::Queue queue, graphics::CommandPool &pool,
    const std::function<terreate::Result<void>(const graphics::CommandBuffer &)> &record,
    std::string_view what) -> terreate::Result<void> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  auto command = pool.allocatePrimary();
  if (!command)
    return failed(command, "allocate a command buffer");
  if (const auto begun = command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit); !begun)
    return failed(begun, "begin a command buffer");
  if (const auto recorded = record(*command); !recorded)
    return recorded;
  if (const auto ended = command->end(); !ended)
    return failed(ended, "end a command buffer");
  auto fence = graphics::createFence(device, {});
  if (!fence)
    return failed(fence, "a fence");
  const std::array<const graphics::CommandBuffer *, 1> commands{&*command};
  int identity = 0;
  const auto receipt =
      graphics::submitFenced(device, queue, *fence, {&identity, 1}, {.command_buffers = commands});
  if (!receipt)
    return failed(receipt, "submit " + std::string{what});
  const auto waited = fence->wait(timeout_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    // The GPU may still use the staging memory and the images: nothing can be destroyed safely.
    std::cerr << "pbr example: the upload fence of " << what << " did not signal\n" << std::flush;
    std::_Exit(1);
  }
  return {};
}

inline auto Scene::uploadMesh(const graphics::Device &device, const graphics::Allocator &allocator,
                              graphics::Queue queue) -> terreate::Result<void> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  auto cpu = asset::uvSphere({.radius = sphere_radius,
                              .segments = 64,
                              .rings = 32,
                              .normals = true,
                              .uvs = true,
                              .tangents = true});
  if (!cpu)
    return failed(cpu, "make the sphere");
  auto uploaded = ag::uploadMeshBlocking(device, allocator, queue, *cpu, timeout_ns);
  if (!uploaded)
    return failed(uploaded, "upload the sphere");
  mesh_info_ = ag::meshDrawInfo(uploaded->plan);
  mesh_buffers_.emplace(std::move(uploaded->buffers));
  return {};
}

inline auto Scene::uploadTexture(const graphics::Device &device,
                                 const graphics::Allocator &allocator, graphics::Queue queue,
                                 asset::ImageData image, ag::TextureRole role)
    -> terreate::Result<GpuTexture> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  // The role picks the format: sRGB for the colour, UNORM for the normal map.
  auto adjusted = ag::withTextureRole(std::move(image), role);
  if (!adjusted)
    return failed(adjusted, "give a texture its role");
  auto uploaded = ag::uploadImageBlocking(device, allocator, queue, *adjusted, timeout_ns, {});
  if (!uploaded)
    return failed(uploaded, "upload a texture");
  GpuTexture texture;
  texture.image.emplace(std::move(uploaded->image));
  graphics::ImageViewDescription view_description;
  view_description.format = uploaded->plan.format;
  view_description.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  auto view = graphics::createImageView(device, *texture.image, view_description);
  if (!view)
    return failed(view, "a texture view");
  texture.view.emplace(std::move(*view));
  // glTF's default sampler: linear, repeat. One level (the example uploads no mip chain).
  asset::SamplerData sampler_data;
  sampler_data.mipmap_mode = asset::SamplerMipmapMode::none;
  auto sampler = graphics::createSampler(device, ag::samplerDescription(sampler_data, 1));
  if (!sampler)
    return failed(sampler, "a texture sampler");
  texture.sampler.emplace(std::move(*sampler));
  return texture;
}

inline auto Scene::uploadContent(graphics::Device &device, const graphics::Allocator &allocator,
                                 graphics::Queue queue, const asset::IblData &environment)
    -> terreate::Result<void> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  if (const auto uploaded = uploadMesh(device, allocator, queue); !uploaded)
    return uploaded;

  // The textures of the glTF-like material, in the order of checker_texture and bump_texture.
  auto checker = checkerImage();
  auto bump = bumpImage();
  if (!checker)
    return failed(checker, "the checker image");
  if (!bump)
    return failed(bump, "the bump image");
  auto checker_texture_gpu =
      uploadTexture(device, allocator, queue, std::move(*checker), ag::TextureRole::srgb_color);
  if (!checker_texture_gpu)
    return std::unexpected(checker_texture_gpu.error());
  auto bump_texture_gpu =
      uploadTexture(device, allocator, queue, std::move(*bump), ag::TextureRole::normal_map);
  if (!bump_texture_gpu)
    return std::unexpected(bump_texture_gpu.error());
  textures_.push_back(std::move(*checker_texture_gpu));
  textures_.push_back(std::move(*bump_texture_gpu));

  // The environment.
  auto ibl = ag::uploadIblBlocking(device, allocator, queue, environment, timeout_ns, {});
  if (!ibl)
    return failed(ibl, "upload the environment");
  ibl_.emplace(std::move(ibl->gpu));

  // The default textures, with the explicit steps: create, prepare the staging, record and submit
  // with a fence of our own, keep the staging until the fence is signaled (here: until the end of
  // this scope, after the wait inside submitBlocking).
  auto defaults = rg::createPbrDefaultTextures(device, allocator);
  if (!defaults)
    return failed(defaults, "create the default textures");
  defaults_.emplace(std::move(*defaults));
  auto staging = rg::preparePbrDefaultTextureUpload(allocator, *defaults_);
  if (!staging)
    return failed(staging, "prepare the default texture upload");
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(queue.familyIndex());
  auto pool = graphics::createCommandPool(device, pool_description);
  if (!pool)
    return failed(pool, "a command pool");
  return submitBlocking(
      device, queue, *pool,
      [&](const graphics::CommandBuffer &command) -> terreate::Result<void> {
        return rg::recordPbrDefaultTextureUpload(device, command, *defaults_, *staging);
      },
      "the default textures");
}

inline auto Scene::createState(graphics::Device &device, const graphics::Allocator &allocator,
                               std::uint32_t frame_slots, const SceneOptions &options)
    -> terreate::Result<void> {
  // The draws and their materials: the grid, then the glTF-like sphere.
  for (std::uint32_t j = 0; j < grid_size; ++j) {
    for (std::uint32_t i = 0; i < grid_size; ++i) {
      Item item;
      item.transform.translation = gridPosition(i, j);
      item.material = items_.size();
      items_.push_back(item);
      materials_.push_back({gridMaterial(i, j)});
    }
  }
  Item gltf;
  gltf.transform.translation = gltf_position;
  gltf.transform.scale = {gltf_scale, gltf_scale, gltf_scale};
  gltf.material = materials_.size();
  items_.push_back(gltf);
  materials_.push_back({gltfMaterial()});
  // One pipeline per distinct variant (the mesh has a tangent and no vertex colour).
  for (GpuMaterial &entry : materials_) {
    const rg::PbrVariant variant =
        rg::pbrVariantOf(entry.material, true, false, rg::PbrLighting::directional_ibl);
    auto found = std::ranges::find(variants_, variant);
    if (found == variants_.end()) {
      variants_.push_back(variant);
      found = variants_.end() - 1;
    }
    entry.pipeline = static_cast<std::size_t>(found - variants_.begin());
  }

  auto vertex = rg::createPbrShaderModule(device, rg::pbrVertexShaderFor(false, true));
  if (!vertex)
    return failed(vertex, "the vertex shader module");
  vertex_module_.emplace(std::move(*vertex));
  auto fragment =
      rg::createPbrShaderModule(device, rg::pbrFragmentShader(rg::PbrLighting::directional_ibl));
  if (!fragment)
    return failed(fragment, "the fragment shader module");
  fragment_module_.emplace(std::move(*fragment));

  const auto frame_description = rg::pbrFrameDescriptorSetLayoutDescription();
  if (!frame_description)
    return failed(frame_description, "describe the frame set layout");
  auto frame_layout = graphics::createDescriptorSetLayout(device, *frame_description);
  auto material_layout =
      graphics::createDescriptorSetLayout(device, rg::pbrMaterialDescriptorSetLayoutDescription());
  auto ibl_layout =
      graphics::createDescriptorSetLayout(device, rg::pbrIblDescriptorSetLayoutDescription());
  if (!frame_layout)
    return failed(frame_layout, "the frame set layout");
  if (!material_layout)
    return failed(material_layout, "the material set layout");
  if (!ibl_layout)
    return failed(ibl_layout, "the environment set layout");
  frame_layout_.emplace(std::move(*frame_layout));
  material_layout_.emplace(std::move(*material_layout));
  ibl_layout_.emplace(std::move(*ibl_layout));
  const std::array<const graphics::DescriptorSetLayout *, 3> layouts{
      &*frame_layout_, &*material_layout_, &*ibl_layout_};
  const auto layout_description =
      rg::pbrPipelineLayoutDescription({}, options.max_push_constants_size);
  if (!layout_description)
    return failed(layout_description, "describe the pipeline layout");
  auto pipeline_layout = graphics::createPipelineLayout(device, layouts, *layout_description);
  if (!pipeline_layout)
    return failed(pipeline_layout, "the pipeline layout");
  pipeline_layout_.emplace(std::move(*pipeline_layout));

  // One pool for every set: a frame set per slot, a material set per material, one environment
  // set. The description is sized for the largest of the three counts of each layout (a few sets
  // more than needed, which is harmless).
  const std::uint32_t sets_per_layout =
      std::max<std::uint32_t>({frame_slots, static_cast<std::uint32_t>(materials_.size()), 1U});
  const auto pool_description = graphics::descriptorPoolDescriptionFor(layouts, sets_per_layout);
  if (!pool_description)
    return failed(pool_description, "describe the descriptor pool");
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!pool)
    return failed(pool, "the descriptor pool");
  descriptor_pool_.emplace(std::move(*pool));

  // The environment: its block, its set. Written once.
  auto ibl_buffer = graphics::createBuffer(allocator, rg::pbrIblBufferDescription());
  if (!ibl_buffer)
    return failed(ibl_buffer, "the environment buffer");
  ibl_buffer_.emplace(std::move(*ibl_buffer));
  const auto ibl_uniforms = rg::pbrIblUniforms(ibl_->irradiance_sh->coefficients, ibl_->rotation,
                                               ibl_->intensity, ibl_->specular_mip_count);
  if (!ibl_uniforms)
    return failed(ibl_uniforms, "the environment block");
  if (const auto written = rg::writePbrIblUniforms(*ibl_buffer_, *ibl_uniforms); !written)
    return failed(written, "write the environment block");
  auto ibl_set = descriptor_pool_->allocate(*ibl_layout_);
  if (!ibl_set)
    return failed(ibl_set, "the environment set");
  ibl_set_.emplace(std::move(*ibl_set));
  const rg::PbrIblBindings ibl_bindings{
      &*ibl_buffer_,
      {&ibl_->images.specular, &ibl_->specular_view, &ibl_->specular_sampler},
      {&ibl_->images.brdf_lut, &ibl_->brdf_view, &ibl_->brdf_sampler}};
  if (const auto written =
          rg::updatePbrIblDescriptor(device, *ibl_layout_, *ibl_set_, ibl_bindings);
      !written)
    return failed(written, "write the environment set");

  // The materials: a block and a set each, the textures resolved against the table and the
  // default textures.
  std::vector<rg::PbrTextureBinding> table;
  for (const GpuTexture &texture : textures_)
    table.push_back(texture.binding());
  for (GpuMaterial &entry : materials_) {
    auto buffer = graphics::createBuffer(allocator, rg::pbrMaterialBufferDescription());
    if (!buffer)
      return failed(buffer, "a material buffer");
    entry.buffer.emplace(std::move(*buffer));
    const auto packed = rg::packPbrMaterial(entry.material);
    if (!packed)
      return failed(packed, "pack a material");
    if (const auto written = rg::writePbrMaterialUniforms(*entry.buffer, *packed); !written)
      return failed(written, "write a material block");
    const auto resolved = rg::resolvePbrTextures(entry.material, table, *defaults_);
    if (!resolved)
      return failed(resolved, "resolve the textures of a material");
    auto set = descriptor_pool_->allocate(*material_layout_);
    if (!set)
      return failed(set, "a material set");
    entry.set.emplace(std::move(*set));
    if (const auto written = rg::updatePbrMaterialDescriptor(device, *material_layout_, *entry.set,
                                                             *entry.buffer, *resolved);
        !written)
      return failed(written, "write a material set");
  }

  // Per frame slot: the frame block and the per-draw buffer (one aligned slot per draw), and the
  // frame set that binds both.
  const auto slot_bytes = rg::meshDrawUniformSlotBytes(options.uniform_offset_alignment);
  if (!slot_bytes)
    return failed(slot_bytes, "the size of a per-draw slot");
  slot_bytes_ = *slot_bytes;
  const auto draw_description =
      rg::meshDrawUniformBufferDescription(static_cast<std::uint32_t>(items_.size()), slot_bytes_);
  if (!draw_description)
    return failed(draw_description, "describe the per-draw uniform buffer");
  for (std::uint32_t slot = 0; slot < frame_slots; ++slot) {
    auto frame_buffer = graphics::createBuffer(allocator, rg::pbrFrameBufferDescription());
    if (!frame_buffer)
      return failed(frame_buffer, "a frame uniform buffer");
    frame_buffers_.push_back(std::move(*frame_buffer));
    auto draw_buffer = graphics::createBuffer(allocator, *draw_description);
    if (!draw_buffer)
      return failed(draw_buffer, "a per-draw uniform buffer");
    draw_buffers_.push_back(std::move(*draw_buffer));
    auto set = descriptor_pool_->allocate(*frame_layout_);
    if (!set)
      return failed(set, "a frame set");
    frame_sets_.push_back(std::move(*set));
    if (const auto written = rg::updateMeshFrameDescriptor(
            device, *frame_layout_, frame_sets_.back(), frame_buffers_.back());
        !written)
      return failed(written, "write a frame set");
    if (const auto written = rg::updateMeshDrawDescriptor(device, *frame_layout_,
                                                          frame_sets_.back(), draw_buffers_.back());
        !written)
      return failed(written, "write a per-draw descriptor");
  }
  return {};
}

inline auto Scene::rebuildPipelines(const graphics::Device &device, vk::Format color_format,
                                    vk::Format depth_format) -> terreate::Result<void> {
  std::vector<std::optional<graphics::GraphicsPipeline>> made;
  for (const rg::PbrVariant &variant : variants_) {
    rg::PbrPipelineRequest request;
    request.placement = rg::MeshDataPlacement::uniform;
    request.variant = variant;
    request.color_format = color_format;
    request.depth_format = depth_format;
    const auto description = rg::pbrPipelineDescription(mesh_info_, request);
    if (!description)
      return failed(description, "describe a PBR pipeline");
    auto pipeline = graphics::createGraphicsPipeline(device, *pipeline_layout_, *vertex_module_,
                                                     *fragment_module_, *description);
    if (!pipeline)
      return failed(pipeline, "a PBR pipeline");
    made.emplace_back(std::move(*pipeline));
  }
  for (auto &pipeline : pipelines_)
    pipeline.reset();
  pipelines_ = std::move(made);
  return {};
}

inline auto Scene::create(graphics::Device &device, const graphics::Allocator &allocator,
                          graphics::Queue queue, vk::Format color_format, vk::Format depth_format,
                          std::uint32_t frame_slots, const SceneOptions &options,
                          const asset::IblData &environment) -> terreate::Result<Scene> {
  if (frame_slots == 0)
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::create", "frame_slots is 0"));
  Scene scene;
  if (auto uploaded = scene.uploadContent(device, allocator, queue, environment); !uploaded)
    return std::unexpected(uploaded.error());
  if (auto state = scene.createState(device, allocator, frame_slots, options); !state)
    return std::unexpected(state.error());
  if (auto pipelines = scene.rebuildPipelines(device, color_format, depth_format); !pipelines)
    return std::unexpected(pipelines.error());
  return scene;
}

inline auto Scene::updateFrame(std::uint32_t slot, const rendering::View &view)
    -> terreate::Result<void> {
  if (slot >= frame_buffers_.size())
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::updateFrame", "no such frame slot"));
  const auto uniforms = rg::pbrFrameUniforms(view, sceneLight(seconds_), ambient_color);
  if (!uniforms)
    return std::unexpected(uniforms.error());
  if (const auto written = rg::writePbrFrameUniforms(frame_buffers_[slot], *uniforms); !written)
    return written;
  // The per-draw blocks: the model and normal matrices; the base colour tint is white (the base
  // colour is the material's), the draw's alpha 1.
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const auto block = rg::meshPushConstants(items_[i].transform, {1.0F, 1.0F, 1.0F, 1.0F});
    if (!block)
      return failed(block, "the draw block of a sphere");
    if (const auto written = rg::writeMeshDrawUniforms(
            draw_buffers_[slot], static_cast<std::uint32_t>(i), slot_bytes_, *block);
        !written)
      return written;
  }
  return {};
}

inline auto Scene::recordDraws(const graphics::Device &device,
                               const graphics::CommandBuffer &command,
                               const graphics::RenderingScope &scope, std::uint32_t slot) const
    -> terreate::Result<void> {
  if (slot >= frame_sets_.size())
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::recordDraws", "no such frame slot"));
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const GpuMaterial &material = materials_[items_[i].material];
    rg::PbrDrawParams params;
    params.draw.pipeline = &*pipelines_[material.pipeline];
    params.draw.layout = &*pipeline_layout_;
    params.draw.frame_set = &frame_sets_[slot];
    params.draw.mesh = &mesh_info_;
    params.draw.vertex_buffer = &mesh_buffers_->vertex;
    params.draw.index_buffer = mesh_buffers_->index ? &*mesh_buffers_->index : nullptr;
    params.draw.placement = rg::MeshDataPlacement::uniform;
    params.draw.draw_uniform_buffer = &draw_buffers_[slot];
    params.draw.draw_uniform_offset = static_cast<std::uint32_t>(i * slot_bytes_);
    params.material_set = &*material.set;
    params.lighting = rg::PbrLighting::directional_ibl;
    params.ibl_set = &*ibl_set_;
    if (const auto drawn = rg::recordPbrDraw(device, command, scope, params); !drawn)
      return failed(drawn, "recordPbrDraw");
  }
  return {};
}

} // namespace pbr_example

#endif // TERREATE_EXAMPLES_PBR_PBR_SCENE_HPP
