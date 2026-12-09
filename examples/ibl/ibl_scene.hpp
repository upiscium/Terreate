// The GPU side of examples/ibl, without a window: everything that does not depend on the size of
// the Swapchain. It is shared by the example (main.cpp, which owns the window, the Swapchain and
// the frame loop) and by an offscreen CTest that draws the same scene into a float image on every
// device (tests/test_example_ibl_scene.cpp), so that the gate runs this code even where no window
// system exists.
//
// What a Scene does, in the order of docs/architecture/asset_graphics_ibl.md ("Using the IBL data
// in a shader"):
//   1. uploads an asset::IblData with uploadIblBlocking (the upload happens once, before the
//      frame loop, so waiting for it is the simple choice); the specular cube is then an `eCube`
//      view with a trilinear sampler, the BRDF LUT a `e2D` view with a linear sampler, and the
//      images are in shader-read-only layout;
//   2. copies the SH9 (GpuSh9, nine vec4) into one uniform buffer, written once;
//   3. creates the descriptor set (the SH9 buffer, the cube, the LUT), the shader modules from the
//      offline SPIR-V (ibl_spirv.hpp), the pipeline layout (one push-constant range with the
//      rotation, the intensity and the materials) and the pipeline;
//   4. per frame, records one draw (a full-screen triangle) into the application's own rendering
//      scope. The rotation and the output mode are push constants, so nothing is rewritten in a
//      buffer while a frame may still read it.
// It never begins rendering, sets no viewport or scissor, records no barrier, submits nothing and
// waits for nothing except the one upload: those stay with the caller.
//
// The shader (shaders/ibl.frag) is an example-local DEMONSTRATION of the sampling contract of
// asset_graphics_ibl.md. It is not a renderer, not a PBR model and not a library feature.
#ifndef TERREATE_EXAMPLES_IBL_IBL_SCENE_HPP
#define TERREATE_EXAMPLES_IBL_IBL_SCENE_HPP

#include "ibl_layout.hpp"
#include "ibl_spirv.hpp"

#include <terreate/asset/ibl_data.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/descriptor_write.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/format_properties.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/integration/asset_graphics/ibl_upload.hpp>
#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ibl_example {
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;

/// The same error with the step that failed added as context.
template <typename T>
[[nodiscard]] std::unexpected<terreate::Error> failed(const terreate::Result<T> &result,
                                                      std::string_view step) {
  return std::unexpected(
      terreate::Error(result.error().code(), std::string(step), result.error().detail()));
}

/// Whether `data` can be sampled on `candidate`: the formats `rgba32f` and `rg32f` must support
/// sampling with linear filtering (an OPTIONAL capability for 32-bit floats) and the images must
/// fit the limits. The error is `IblUploadError::device_format_unsupported`,
/// `linear_filter_unsupported`, `array_layers_exceeded` or `image_dimension_exceeded` for a
/// device that cannot (the caller reports it: nothing here substitutes another format), any other
/// error is a failed query or plan.
[[nodiscard]] inline auto checkDeviceSupport(const graphics::Instance &instance,
                                             const graphics::PhysicalDeviceCandidate &candidate,
                                             const terreate::asset::IblData &data)
    -> terreate::Result<void> {
  const auto plan = ag::planIblUpload(data, {});
  if (!plan)
    return failed(plan, "plan the IBL upload");
  const auto rgba =
      graphics::queryFormatProperties(instance, candidate, vk::Format::eR32G32B32A32Sfloat);
  const auto rg = graphics::queryFormatProperties(instance, candidate, vk::Format::eR32G32Sfloat);
  if (!rgba)
    return failed(rgba, "query R32G32B32A32_SFLOAT");
  if (!rg)
    return failed(rg, "query R32G32_SFLOAT");
  if (auto support = ag::checkIblSupport(*plan, {*rgba, *rg}); !support)
    return support;
  return ag::checkIblLimits(*plan, candidate.capabilities().properties.limits);
}

/// What a dielectric and a metal are made of in the demonstration.
struct Materials {
  /// The F0 of the metal (a gold-like colour; the metal has no diffuse term).
  std::array<float, 3> metal_f0{1.0F, 0.78F, 0.34F};
  /// The albedo of the dielectric (a red-like colour) and its F0 (0.04: a plastic).
  std::array<float, 3> albedo{0.8F, 0.2F, 0.15F};
  float dielectric_f0 = 0.04F;
};

/// What one frame needs besides the scene: the target size, the rotation of the environment
/// (`IblData::rotation` convention: row-major, `d_env = R * d_world`), how the colour is written
/// and the materials.
struct FrameParams {
  TargetSize viewport{};
  std::array<double, 9> rotation = terreate::asset::kIdentityRotation;
  OutputMode output = OutputMode::reinhard;
  Materials materials{};
};

class Scene {
public:
  Scene(const Scene &) = delete;
  Scene &operator=(const Scene &) = delete;
  Scene(Scene &&) noexcept = default;
  Scene &operator=(Scene &&) noexcept = default;
  ~Scene() = default;

  /// Uploads `data` (it needs its `irradiance_sh`) and creates everything that depends on the
  /// device but not on the Swapchain, for a colour attachment of `color_format`. The allocator,
  /// the device and the queue must outlive the scene. Waits for the upload (10 s at most).
  [[nodiscard]] static auto create(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, const terreate::asset::IblData &data,
                                   vk::Format color_format) -> terreate::Result<Scene>;

  /// The pipeline depends on the colour format only: rebuild it when the format of the
  /// Swapchain changes. No frame that uses the old one may be in flight.
  [[nodiscard]] auto rebuildPipeline(const graphics::Device &device, vk::Format color_format)
      -> terreate::Result<void>;

  /// Records the draw into `scope` (the caller's rendering scope, with its viewport and scissor
  /// set to `params.viewport`).
  [[nodiscard]] auto recordDraw(const graphics::Device &device,
                                const graphics::CommandBuffer &command,
                                const graphics::RenderingScope &scope,
                                const FrameParams &params) const -> terreate::Result<void>;

  [[nodiscard]] auto upload() const noexcept -> const ag::IblUploadResult & { return *upload_; }
  /// One line about what was uploaded.
  [[nodiscard]] auto summary() const -> std::string;

private:
  Scene() = default;

  std::optional<ag::IblUploadResult> upload_{};
  std::optional<graphics::Buffer> sh_buffer_{};
  std::optional<graphics::ShaderModule> vertex_module_{};
  std::optional<graphics::ShaderModule> fragment_module_{};
  // Declared so that destruction goes from the pipeline to the layouts and modules it was made
  // from, and from the set to its pool.
  std::optional<graphics::DescriptorSetLayout> set_layout_{};
  std::optional<graphics::PipelineLayout> pipeline_layout_{};
  std::optional<graphics::DescriptorPool> descriptor_pool_{};
  std::optional<graphics::DescriptorSet> set_{};
  std::optional<graphics::GraphicsPipeline> pipeline_{};
};

namespace detail {

[[nodiscard]] inline auto makeModule(const graphics::Device &device,
                                     std::span<const std::uint32_t> words, std::string_view what)
    -> terreate::Result<graphics::ShaderModule> {
  const auto binary = graphics::SpirvBinary::fromWords(words);
  if (!binary)
    return failed(binary, what);
  return graphics::createShaderModule(device, *binary);
}

inline constexpr std::uint32_t sh_binding = 0;
inline constexpr std::uint32_t cube_binding = 1;
inline constexpr std::uint32_t lut_binding = 2;

} // namespace detail

inline auto Scene::create(graphics::Device &device, const graphics::Allocator &allocator,
                          graphics::Queue queue, const terreate::asset::IblData &data,
                          vk::Format color_format) -> terreate::Result<Scene> {
  Scene scene;
  // 1. The upload: waits (the name says so). The default description leaves the three images in
  // shader-read-only layout for the fragment stage.
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  auto uploaded = ag::uploadIblBlocking(device, allocator, queue, data, timeout_ns, {});
  if (!uploaded)
    return failed(uploaded, "upload the IblData");
  scene.upload_.emplace(std::move(*uploaded));
  const ag::IblGpu &gpu = scene.upload_->gpu;
  if (!gpu.irradiance_sh)
    return std::unexpected(
        terreate::Error(std::make_error_code(std::errc::invalid_argument),
                        "the IblData has no irradiance_sh (this example needs the SH9)"));

  // 2. The SH9 in a uniform buffer, written once through its mapping and flushed. The layout of
  // GpuSh9 is exactly `vec4 sh[9]` of std140 (asset_graphics_ibl.md, "The packed SH9").
  graphics::BufferDescription sh_description;
  sh_description.size = sizeof(ag::GpuSh9);
  sh_description.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  sh_description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  auto sh_buffer = graphics::createBuffer(allocator, sh_description);
  if (!sh_buffer)
    return failed(sh_buffer, "create the SH9 uniform buffer");
  auto mapped = sh_buffer->map();
  if (!mapped)
    return failed(mapped, "map the SH9 uniform buffer");
  std::memcpy(*mapped, &*gpu.irradiance_sh, sizeof(ag::GpuSh9));
  if (auto flushed = sh_buffer->flush(); !flushed)
    return failed(flushed, "flush the SH9 uniform buffer");
  scene.sh_buffer_.emplace(std::move(*sh_buffer));

  // 3. Shader modules, layouts, the set.
  auto vertex = detail::makeModule(device, spirv::vertex_words, "the embedded vertex SPIR-V");
  if (!vertex)
    return std::unexpected(vertex.error());
  scene.vertex_module_.emplace(std::move(*vertex));
  auto fragment = detail::makeModule(device, spirv::fragment_words, "the embedded fragment SPIR-V");
  if (!fragment)
    return std::unexpected(fragment.error());
  scene.fragment_module_.emplace(std::move(*fragment));

  graphics::DescriptorSetLayoutDescription set_description;
  set_description.bindings = {{.binding = detail::sh_binding,
                               .descriptor_type = vk::DescriptorType::eUniformBuffer,
                               .descriptor_count = 1,
                               .stage_flags = vk::ShaderStageFlagBits::eFragment},
                              {.binding = detail::cube_binding,
                               .descriptor_type = vk::DescriptorType::eCombinedImageSampler,
                               .descriptor_count = 1,
                               .stage_flags = vk::ShaderStageFlagBits::eFragment},
                              {.binding = detail::lut_binding,
                               .descriptor_type = vk::DescriptorType::eCombinedImageSampler,
                               .descriptor_count = 1,
                               .stage_flags = vk::ShaderStageFlagBits::eFragment}};
  auto set_layout = graphics::createDescriptorSetLayout(device, set_description);
  if (!set_layout)
    return failed(set_layout, "the descriptor set layout");
  scene.set_layout_.emplace(std::move(*set_layout));
  const std::array<const graphics::DescriptorSetLayout *, 1> layouts{&*scene.set_layout_};
  graphics::PipelineLayoutDescription layout_description;
  layout_description.push_constant_ranges = {vk::PushConstantRange{
      vk::ShaderStageFlagBits::eFragment, 0, static_cast<std::uint32_t>(sizeof(PushConstants))}};
  auto pipeline_layout = graphics::createPipelineLayout(device, layouts, layout_description);
  if (!pipeline_layout)
    return failed(pipeline_layout, "the pipeline layout");
  scene.pipeline_layout_.emplace(std::move(*pipeline_layout));
  const auto pool_description = graphics::descriptorPoolDescriptionFor(layouts, 1);
  if (!pool_description)
    return failed(pool_description, "describe the descriptor pool");
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!pool)
    return failed(pool, "the descriptor pool");
  scene.descriptor_pool_.emplace(std::move(*pool));
  auto set = scene.descriptor_pool_->allocate(*scene.set_layout_);
  if (!set)
    return failed(set, "allocate the descriptor set");
  scene.set_.emplace(std::move(*set));
  // The images were left in shader-read-only layout by the upload (the default description).
  const std::array<graphics::DescriptorWriteDescription, 3> writes{
      graphics::uniformBufferWrite(detail::sh_binding, *scene.sh_buffer_),
      graphics::combinedImageSamplerWrite(detail::cube_binding, gpu.images.specular,
                                          gpu.specular_view, gpu.specular_sampler,
                                          vk::ImageLayout::eShaderReadOnlyOptimal),
      graphics::combinedImageSamplerWrite(detail::lut_binding, gpu.images.brdf_lut, gpu.brdf_view,
                                          gpu.brdf_sampler,
                                          vk::ImageLayout::eShaderReadOnlyOptimal)};
  if (auto written = graphics::updateDescriptorSet(device, *scene.set_layout_, *scene.set_, writes);
      !written)
    return failed(written, "write the descriptor set");

  if (auto pipeline = scene.rebuildPipeline(device, color_format); !pipeline)
    return std::unexpected(pipeline.error());
  return scene;
}

inline auto Scene::rebuildPipeline(const graphics::Device &device, vk::Format color_format)
    -> terreate::Result<void> {
  graphics::GraphicsPipelineDescription description;
  description.vertex_entry_point = "main";
  description.fragment_entry_point = "main";
  // No vertex input: the vertex shader makes the full-screen triangle from gl_VertexIndex.
  description.cull_mode = vk::CullModeFlagBits::eNone;
  description.color_attachment_formats = {color_format};
  vk::PipelineColorBlendAttachmentState blend{};
  blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                         vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
  description.color_blend_attachments = {blend};
  auto created = graphics::createGraphicsPipeline(device, *pipeline_layout_, *vertex_module_,
                                                  *fragment_module_, description);
  if (!created)
    return failed(created, "the pipeline");
  pipeline_.reset();
  pipeline_.emplace(std::move(*created));
  return {};
}

namespace detail {

[[nodiscard]] inline auto row(const std::array<double, 9> &m, std::size_t i)
    -> std::array<float, 4> {
  return {static_cast<float>(m[(3 * i) + 0]), static_cast<float>(m[(3 * i) + 1]),
          static_cast<float>(m[(3 * i) + 2]), 0.0F};
}

} // namespace detail

inline auto Scene::recordDraw(const graphics::Device &device,
                              const graphics::CommandBuffer &command,
                              const graphics::RenderingScope &scope,
                              const FrameParams &params) const -> terreate::Result<void> {
  const ag::IblGpu &gpu = upload_->gpu;
  PushConstants constants;
  constants.rotation_row0 = detail::row(params.rotation, 0);
  constants.rotation_row1 = detail::row(params.rotation, 1);
  constants.rotation_row2 = detail::row(params.rotation, 2);
  constants.environment = {static_cast<float>(gpu.intensity),
                           static_cast<float>(gpu.specular_mip_count),
                           static_cast<float>(static_cast<std::uint32_t>(params.output)), 0.0F};
  constants.viewport = {static_cast<float>(params.viewport.width),
                        static_cast<float>(params.viewport.height), 0.0F, 0.0F};
  constants.metal = {params.materials.metal_f0[0], params.materials.metal_f0[1],
                     params.materials.metal_f0[2], 0.0F};
  constants.dielectric = {params.materials.albedo[0], params.materials.albedo[1],
                          params.materials.albedo[2], params.materials.dielectric_f0};

  graphics::GraphicsBindingState state;
  if (auto bound = graphics::recordBindPipeline(device, command, *pipeline_, state); !bound)
    return bound;
  const std::array<const graphics::DescriptorSet *, 1> sets{&*set_};
  if (auto bound = graphics::recordBindDescriptorSets(
          device, command, vk::PipelineBindPoint::eGraphics, *pipeline_layout_, 0, sets, {});
      !bound)
    return bound;
  if (auto pushed = graphics::recordPushConstants(device, command, *pipeline_layout_,
                                                  vk::ShaderStageFlagBits::eFragment, 0,
                                                  std::as_bytes(std::span{&constants, 1}));
      !pushed)
    return pushed;
  return graphics::recordDraw(device, command, scope, state, 3, 1, 0, 0);
}

inline auto Scene::summary() const -> std::string {
  const ag::IblGpu &gpu = upload_->gpu;
  const auto &cube = upload_->plan.specular;
  return "cube=" + std::to_string(cube.image.extent.width) +
         "x6 mips=" + std::to_string(gpu.specular_mip_count) +
         " sh9=" + (gpu.irradiance_sh ? "yes" : "no") +
         " lut=" + std::to_string(upload_->plan.brdf_lut.image.extent.width);
}

} // namespace ibl_example

#endif // TERREATE_EXAMPLES_IBL_IBL_SCENE_HPP
