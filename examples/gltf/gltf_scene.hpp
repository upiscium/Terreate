// The GPU side of examples/gltf, without a window: everything that does not depend on the size of
// the Swapchain. It is shared by the example (main.cpp, which owns the window, the Swapchain and
// the frame loop) and by an offscreen CTest that draws the same scene into an image, as
// examples/pbr does (pbr_scene.hpp, whose helpers this file reuses: the environment, the device
// check, the texture holder).
//
// What a Scene does, from a `Plan` (gltf_plan.hpp: the decoded model, its materials as
// rendering::Material, the world matrix of every drawn primitive):
//   1. uploads the meshes the plan draws (asset_graphics::uploadMeshBlocking), keeping the
//      buffers and the MeshDrawInfo of each;
//   2. uploads the textures the plan gives a role to, with asset_graphics::withTextureRole (the
//      role of the slot decides sRGB or linear, not what the decoder guessed) and a CPU box mip
//      chain, with the sampler of the glTF texture (or glTF's default sampler);
//   3. uploads the environment (the procedural sky of examples/ibl, built by the caller) and makes
//      the three 1x1 default textures with the explicit steps;
//   4. makes ONE GPU material per MaterialData of the model (a block and a set; the texture table
//      is indexed by ModelData::textures index, which is what toMaterial puts in a slot; a slot
//      without a texture gets the library's default texture) and one more for the default material;
//   5. creates the shader modules, the layouts, the descriptor pool, per frame slot a frame buffer
//      and a per-draw buffer, and ONE PIPELINE PER (PbrVariant, vertex layout): the variant is
//      `pbrVariantOf(material, mesh has a tangent, mesh has a colour)`, so a double sided material
//      is a pipeline with no culling, a blend material one with the alpha blend state;
//   6. per frame (`updateFrame`) culls the draws against the camera frustum (Culler: Geometry's
//      extractFrustum and cullAabbs; `setCulling(false)` keeps every draw), writes the frame
//      uniforms and the per-draw blocks of the draws that remain, and sorts those draws: opaque
//      front to back, then alpha-mask front to back, then blend BACK TO FRONT (the view depth of
//      the centre of each draw's world bounds, `rendering::viewDepth` and
//      `rendering::sortByDepth`); `recordDraws` records them in that order.
// It never begins rendering, sets no viewport or scissor, records no barrier for the frame, submits
// nothing for the frame and waits for nothing except the uploads of Scene::create.
#ifndef TERREATE_EXAMPLES_GLTF_GLTF_SCENE_HPP
#define TERREATE_EXAMPLES_GLTF_GLTF_SCENE_HPP

#include "gltf_plan.hpp"
#include "pbr_scene.hpp"

#include <terreate/rendering/depth_sort.hpp>

namespace gltf_example {
namespace graphics = terreate::graphics;
namespace ag = terreate::integration::asset_graphics;
namespace rg = terreate::integration::rendering_graphics;
namespace pe = pbr_example;

using pe::failed;
using pe::GpuTexture;
using pe::SceneOptions;

/// The clear colour of the colour attachment (the one of examples/pbr).
inline constexpr auto clear_color = pe::clear_color;

/// A mesh on the GPU.
struct GpuMesh {
  graphics::MeshDrawInfo info{};
  std::optional<ag::MeshBuffers> buffers{};
  /// Index into `Scene::layouts_`: meshes with the same vertex input share pipelines.
  std::size_t layout = 0;
};

/// A material on the GPU: the `rendering::Material` it was made from, its block and its set.
struct GpuMaterial {
  rendering::Material material{};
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
  /// `color_format` and a depth attachment of `depth_format`, with `frame_slots` uniform buffers.
  /// `plan` must have something to draw (`plan.draws` not empty). `environment` is
  /// `pe::environment()`; the device must have passed `pe::checkIblDeviceSupport`. The uploads are
  /// blocking: they happen once, before the frame loop. A texture that cannot be uploaded is NOT an
  /// error: its slots use the default texture and `notes()` says so.
  [[nodiscard]] static auto create(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, vk::Format color_format,
                                   vk::Format depth_format, std::uint32_t frame_slots,
                                   const SceneOptions &options, const asset::IblData &environment,
                                   Plan plan) -> terreate::Result<Scene>;

  /// The pipelines depend on the attachment formats only: rebuild them when a format changes. No
  /// frame that uses the old ones may be in flight.
  [[nodiscard]] auto rebuildPipelines(const graphics::Device &device, vk::Format color_format,
                                      vk::Format depth_format) -> terreate::Result<void>;

  /// The camera that frames the model for a render area of `aspect` (width / height), turned and
  /// moved by `camera` (the default is the one that frames all of it).
  [[nodiscard]] auto view(float aspect, const CameraOptions &camera = {}) const
      -> terreate::Result<rendering::View> {
    return frameView(*plan_.bounds, aspect, camera);
  }

  /// Frustum culling on (the default) or off (every draw is recorded). The application's choice per
  /// frame: it takes effect at the next `updateFrame`.
  void setCulling(bool enabled) noexcept { culling_ = enabled; }
  [[nodiscard]] auto culling() const noexcept -> bool { return culling_; }

  /// What the last `updateFrame` kept: the draws of the plan, the ones it recorded, and the ones
  /// the frustum culled (`draws == visible + culled`; with culling off `culled` is 0).
  struct CullStats {
    std::size_t draws = 0;
    std::size_t visible = 0;
    std::size_t culled = 0;
  };
  [[nodiscard]] auto cullStats() const noexcept -> const CullStats & { return stats_; }

  /// Tints one draw (the base colour tint of its per-draw block, multiplied into the material's
  /// base colour) so a pick can be seen; none removes it. Takes effect at the next `updateFrame`.
  void setHighlight(std::optional<std::size_t> draw) noexcept { highlight_ = draw; }

  /// The draw under `point` (pixels of `viewport`, origin top left) for `view`: `Picker::pick`
  /// over the plan's draws. The same boxes and meshes as the drawing, whatever was culled.
  [[nodiscard]] auto pick(const rendering::View &view, const geometry::Viewport &viewport,
                          const geometry::ScreenPoint &point) const
      -> terreate::Result<std::optional<PickHit>> {
    return picker_->pick(plan_, view, viewport, point);
  }

  /// Culls the draws with `view` (unless culling is off), writes the frame uniforms of `view` and
  /// the per-draw blocks of the draws that are kept, and sorts them for `view`. Call it, then
  /// `recordDraws` with the same `slot`; the GPU must not be reading the slot's buffers. A culled
  /// draw is not in `drawOrder()`, so `recordDraws` does not record it.
  [[nodiscard]] auto updateFrame(std::uint32_t slot, const rendering::View &view)
      -> terreate::Result<void>;

  /// Records the draws in the order `updateFrame` chose, into `scope` (the caller's rendering scope
  /// with its viewport and scissor set), reading the frame uniforms of `slot`.
  [[nodiscard]] auto recordDraws(const graphics::Device &device,
                                 const graphics::CommandBuffer &command,
                                 const graphics::RenderingScope &scope, std::uint32_t slot) const
      -> terreate::Result<void>;

  [[nodiscard]] auto plan() const noexcept -> const Plan & { return plan_; }
  [[nodiscard]] auto materials() const noexcept -> std::span<const GpuMaterial> {
    return materials_;
  }
  [[nodiscard]] auto pipelineCount() const noexcept -> std::size_t { return keys_.size(); }
  /// The number of GPU textures made (after sharing and failures).
  [[nodiscard]] auto textureUploadCount() const noexcept -> std::size_t {
    return static_cast<std::size_t>(std::ranges::count_if(
        textures_, [](const GpuTexture &texture) { return texture.image.has_value(); }));
  }
  /// The indices of `plan().draws` that were kept (not culled), in the order of the last
  /// `updateFrame`.
  [[nodiscard]] auto drawOrder() const noexcept -> std::span<const std::uint32_t> { return order_; }
  /// What the GPU stage did without (a texture that failed to upload).
  [[nodiscard]] auto notes() const noexcept -> const std::vector<std::string> & { return notes_; }

private:
  Scene() = default;

  [[nodiscard]] auto submitBlocking(
      const graphics::Device &device, graphics::Queue queue, graphics::CommandPool &pool,
      const std::function<terreate::Result<void>(const graphics::CommandBuffer &)> &record,
      const char *what) -> terreate::Result<void>;
  [[nodiscard]] auto uploadContent(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, const asset::IblData &environment)
      -> terreate::Result<void>;
  [[nodiscard]] auto uploadTexture(const graphics::Device &device,
                                   const graphics::Allocator &allocator, graphics::Queue queue,
                                   std::size_t entry) -> terreate::Result<GpuTexture>;
  [[nodiscard]] auto createState(graphics::Device &device, const graphics::Allocator &allocator,
                                 std::uint32_t frame_slots, const SceneOptions &options)
      -> terreate::Result<void>;

  struct PipelineKey {
    rg::PbrVariant variant{};
    std::size_t layout = 0;
    /// The world matrix mirrors: glTF reverses the winding, so the front face is clockwise.
    bool mirrored = false;
    [[nodiscard]] friend bool operator==(const PipelineKey &, const PipelineKey &) = default;
  };

  Plan plan_{};
  std::vector<PipelineKey> keys_{};
  std::vector<graphics::MeshDrawInfo> layouts_{};
  /// Per draw: the GpuMesh index and the pipeline index.
  std::vector<std::size_t> draw_mesh_{};
  std::vector<std::size_t> draw_pipeline_{};
  std::vector<std::uint32_t> order_{};
  std::optional<Culler> culler_{};
  std::optional<Picker> picker_{};
  bool culling_ = true;
  CullStats stats_{};
  std::optional<std::size_t> highlight_{};
  std::vector<std::string> notes_{};
  std::vector<GpuMesh> meshes_{};
  std::vector<GpuTexture> textures_{};
  std::vector<rg::PbrTextureBinding> table_{};
  std::optional<rg::PbrDefaultTextures> defaults_{};
  std::optional<ag::IblGpu> ibl_{};
  std::vector<GpuMaterial> materials_{};
  // The four vertex shader blobs are made on demand: index = vertex_color * 2 + tangent.
  std::array<std::optional<graphics::ShaderModule>, 4> vertex_modules_{};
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
  std::vector<std::optional<graphics::GraphicsPipeline>> gpu_pipelines_{};
};

inline auto Scene::submitBlocking(
    const graphics::Device &device, graphics::Queue queue, graphics::CommandPool &pool,
    const std::function<terreate::Result<void>(const graphics::CommandBuffer &)> &record,
    const char *what) -> terreate::Result<void> {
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
    return failed(receipt, std::string("submit ") + what);
  const auto waited = fence->wait(timeout_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    // The GPU may still use the staging memory and the images: nothing can be destroyed safely.
    std::fprintf(stderr, "gltf example: the upload fence of %s did not signal\n", what);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
  }
  return {};
}

[[nodiscard]] inline auto textureRole(rendering::TextureRole role) -> ag::TextureRole {
  switch (role) {
  case rendering::TextureRole::srgb_color:
    return ag::TextureRole::srgb_color;
  case rendering::TextureRole::linear_data:
    return ag::TextureRole::linear_data;
  case rendering::TextureRole::normal_map:
    return ag::TextureRole::normal_map;
  }
  return ag::TextureRole::linear_data;
}

inline auto Scene::uploadTexture(const graphics::Device &device,
                                 const graphics::Allocator &allocator, graphics::Queue queue,
                                 std::size_t entry) -> terreate::Result<GpuTexture> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  const TextureUpload &upload = *plan_.uploads[entry];
  const asset::TextureData &data = plan_.model.textures[upload.texture];
  // The role picks the format: sRGB for colour, UNORM for data and normal maps.
  auto adjusted = ag::withTextureRole(plan_.model.images[*data.image], textureRole(upload.role));
  if (!adjusted)
    return failed(adjusted, "give a texture its role");
  ag::ImageUploadConvenienceDescription description;
  description.mip_generation = ag::MipGeneration::cpu_box;
  auto uploaded =
      ag::uploadImageBlocking(device, allocator, queue, *adjusted, timeout_ns, description);
  if (!uploaded)
    return failed(uploaded, "upload a texture");
  GpuTexture gpu;
  gpu.image.emplace(std::move(uploaded->image));
  graphics::ImageViewDescription view_description;
  view_description.format = uploaded->plan.format;
  view_description.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, uploaded->plan.image.mip_levels, 0, 1};
  auto view = graphics::createImageView(device, *gpu.image, view_description);
  if (!view)
    return failed(view, "a texture view");
  gpu.view.emplace(std::move(*view));
  // The glTF sampler of the texture, or glTF's default (linear, mip linear, repeat).
  const asset::SamplerData sampler_data =
      data.sampler ? plan_.model.samplers[*data.sampler] : asset::SamplerData{};
  auto sampler = graphics::createSampler(device, ag::samplerDescription(sampler_data, 0));
  if (!sampler)
    return failed(sampler, "a texture sampler");
  gpu.sampler.emplace(std::move(*sampler));
  return gpu;
}

inline auto Scene::uploadContent(graphics::Device &device, const graphics::Allocator &allocator,
                                 graphics::Queue queue, const asset::IblData &environment)
    -> terreate::Result<void> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  const asset::ModelData &model = plan_.model;

  // 1. The meshes the plan draws, once each, and their pipeline layout groups.
  std::vector<std::optional<std::size_t>> gpu_index(model.meshes.size());
  for (const Draw &draw : plan_.draws) {
    if (!gpu_index[draw.mesh]) {
      auto uploaded =
          ag::uploadMeshBlocking(device, allocator, queue, model.meshes[draw.mesh], timeout_ns);
      if (!uploaded)
        return failed(uploaded, "upload a mesh");
      GpuMesh mesh;
      mesh.info = ag::meshDrawInfo(uploaded->plan);
      mesh.buffers.emplace(std::move(uploaded->buffers));
      const auto same_layout = [&](const graphics::MeshDrawInfo &other) {
        return other.binding == mesh.info.binding && other.attributes == mesh.info.attributes &&
               other.topology == mesh.info.topology;
      };
      const auto found = std::ranges::find_if(layouts_, same_layout);
      mesh.layout = static_cast<std::size_t>(found - layouts_.begin());
      if (found == layouts_.end())
        layouts_.push_back(mesh.info);
      gpu_index[draw.mesh] = meshes_.size();
      meshes_.push_back(std::move(mesh));
    }
    draw_mesh_.push_back(*gpu_index[draw.mesh]);
  }

  // 2. The textures: the table is indexed like ModelData::textures. A texture without a role is not
  // uploaded; entries after them are second formats of one texture; one that fails is reported and
  // its slots fall back to the default texture.
  table_.assign(plan_.uploads.size(), rg::PbrTextureBinding{});
  textures_.resize(plan_.uploads.size());
  for (std::size_t t = 0; t < plan_.uploads.size(); ++t) {
    if (!plan_.uploads[t])
      continue;
    auto texture = uploadTexture(device, allocator, queue, t);
    if (!texture) {
      notes_.push_back("table entry " + std::to_string(t) + ": " +
                       texture.error().code().message() + " (" + texture.error().context() +
                       "); its slots use the default texture");
      plan_.uploads[t].reset();
      continue;
    }
    textures_[t] = std::move(*texture);
    table_[t] = textures_[t].binding();
  }
  // A slot of a texture that failed is dropped (it would index an empty binding).
  for (MaterialPlan &entry : plan_.materials) {
    for (const auto &[slot_name, slot] : detail::slots(entry.material)) {
      if (slot->has_value() && !plan_.uploads[(*slot)->texture])
        slot->reset();
    }
  }

  // 3. The environment.
  auto ibl = ag::uploadIblBlocking(device, allocator, queue, environment, timeout_ns, {});
  if (!ibl)
    return failed(ibl, "upload the environment");
  ibl_.emplace(std::move(ibl->gpu));

  // 4. The default textures, with the explicit steps (see examples/pbr).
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
  // One pipeline per distinct (variant, vertex layout) of the draws.
  for (std::size_t i = 0; i < plan_.draws.size(); ++i) {
    const Draw &draw = plan_.draws[i];
    const PipelineKey key{rg::pbrVariantOf(plan_.materials[draw.material].material, draw.tangent,
                                           draw.vertex_color, rg::PbrLighting::directional_ibl),
                          meshes_[draw_mesh_[i]].layout, draw.mirrored};
    auto found = std::ranges::find(keys_, key);
    if (found == keys_.end()) {
      keys_.push_back(key);
      found = keys_.end() - 1;
    }
    draw_pipeline_.push_back(static_cast<std::size_t>(found - keys_.begin()));
    if (const auto valid = rg::validateMeshForPbr(layouts_[key.layout], key.variant); !valid)
      return failed(valid, "the mesh of " + detail::nodeLabel(plan_.model, draw.node) +
                               " does not fit the PBR preset");
    const std::size_t blob = (key.variant.vertex_color ? 2U : 0U) + (key.variant.tangent ? 1U : 0U);
    if (!vertex_modules_[blob]) {
      auto vertex = rg::createPbrShaderModule(
          device, rg::pbrVertexShaderFor(key.variant.vertex_color, key.variant.tangent));
      if (!vertex)
        return failed(vertex, "a vertex shader module");
      vertex_modules_[blob].emplace(std::move(*vertex));
    }
  }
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

  const std::uint32_t sets_per_layout = std::max<std::uint32_t>(
      {frame_slots, static_cast<std::uint32_t>(plan_.materials.size()), 1U});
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

  // The materials: one block and one set per MaterialData (and the default material), the textures
  // resolved against the table (indexed like ModelData::textures) and the default textures.
  for (const MaterialPlan &entry : plan_.materials) {
    GpuMaterial gpu;
    gpu.material = entry.material;
    auto buffer = graphics::createBuffer(allocator, rg::pbrMaterialBufferDescription());
    if (!buffer)
      return failed(buffer, "a material buffer");
    gpu.buffer.emplace(std::move(*buffer));
    const auto packed = rg::packPbrMaterial(gpu.material);
    if (!packed)
      return failed(packed, "pack a material");
    if (const auto written = rg::writePbrMaterialUniforms(*gpu.buffer, *packed); !written)
      return failed(written, "write a material block");
    const auto resolved = rg::resolvePbrTextures(gpu.material, table_, *defaults_);
    if (!resolved)
      return failed(resolved, "resolve the textures of a material");
    auto set = descriptor_pool_->allocate(*material_layout_);
    if (!set)
      return failed(set, "a material set");
    gpu.set.emplace(std::move(*set));
    if (const auto written = rg::updatePbrMaterialDescriptor(device, *material_layout_, *gpu.set,
                                                             *gpu.buffer, *resolved);
        !written)
      return failed(written, "write a material set");
    materials_.push_back(std::move(gpu));
  }

  // Per frame slot: the frame block and the per-draw buffer (one aligned slot per draw).
  const auto slot_bytes = rg::meshDrawUniformSlotBytes(options.uniform_offset_alignment);
  if (!slot_bytes)
    return failed(slot_bytes, "the size of a per-draw slot");
  slot_bytes_ = *slot_bytes;
  const auto draw_description = rg::meshDrawUniformBufferDescription(
      static_cast<std::uint32_t>(plan_.draws.size()), slot_bytes_);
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
  for (const PipelineKey &key : keys_) {
    rg::PbrPipelineRequest request;
    request.placement = rg::MeshDataPlacement::uniform;
    request.variant = key.variant;
    request.color_format = color_format;
    request.depth_format = depth_format;
    auto description = rg::pbrPipelineDescription(layouts_[key.layout], request);
    if (!description)
      return failed(description, "describe a PBR pipeline");
    // glTF: a mirrored world matrix reverses the winding. The front face is part of the pipeline,
    // so a mirrored draw has its own pipeline; gl_FrontFacing then follows the flipped state and
    // the double sided normal flip stays right.
    description->front_face =
        key.mirrored ? vk::FrontFace::eClockwise : vk::FrontFace::eCounterClockwise;
    const std::size_t blob = (key.variant.vertex_color ? 2U : 0U) + (key.variant.tangent ? 1U : 0U);
    auto pipeline = graphics::createGraphicsPipeline(
        device, *pipeline_layout_, *vertex_modules_[blob], *fragment_module_, *description);
    if (!pipeline)
      return failed(pipeline, "a PBR pipeline");
    made.emplace_back(std::move(*pipeline));
  }
  for (auto &pipeline : gpu_pipelines_)
    pipeline.reset();
  gpu_pipelines_ = std::move(made);
  return {};
}

inline auto Scene::create(graphics::Device &device, const graphics::Allocator &allocator,
                          graphics::Queue queue, vk::Format color_format, vk::Format depth_format,
                          std::uint32_t frame_slots, const SceneOptions &options,
                          const asset::IblData &environment, Plan plan) -> terreate::Result<Scene> {
  if (frame_slots == 0)
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::create", "frame_slots is 0"));
  if (plan.draws.empty() || !plan.bounds)
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::create", "the plan has nothing to draw"));
  Scene scene;
  scene.plan_ = std::move(plan);
  if (auto uploaded = scene.uploadContent(device, allocator, queue, environment); !uploaded)
    return std::unexpected(uploaded.error());
  if (auto state = scene.createState(device, allocator, frame_slots, options); !state)
    return std::unexpected(state.error());
  if (auto pipelines = scene.rebuildPipelines(device, color_format, depth_format); !pipelines)
    return std::unexpected(pipelines.error());
  scene.order_.resize(scene.plan_.draws.size());
  for (std::size_t i = 0; i < scene.order_.size(); ++i)
    scene.order_[i] = static_cast<std::uint32_t>(i);
  scene.culler_.emplace(scene.plan_);
  scene.picker_.emplace(Picker::create(scene.plan_));
  scene.stats_ = {scene.plan_.draws.size(), scene.plan_.draws.size(), 0};
  return scene;
}

inline auto Scene::updateFrame(std::uint32_t slot, const rendering::View &view)
    -> terreate::Result<void> {
  if (slot >= frame_buffers_.size())
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::updateFrame", "no such frame slot"));
  // Culling first: the application's per-frame decision, with this frame's camera. The draws that
  // are outside get no block and no place in the draw order, so recordDraws does not record them.
  std::vector<std::uint32_t> everything;
  std::span<const std::uint32_t> visible;
  if (culling_) {
    const auto culled = culler_->cull(view);
    if (!culled)
      return std::unexpected(culled.error());
    visible = *culled;
  } else {
    everything.resize(plan_.draws.size());
    for (std::size_t i = 0; i < everything.size(); ++i)
      everything[i] = static_cast<std::uint32_t>(i);
    visible = everything;
  }
  stats_ = {plan_.draws.size(), visible.size(), plan_.draws.size() - visible.size()};

  const rendering::DirectionalLight light = plan_.light ? *plan_.light : defaultLight();
  const auto uniforms = rg::pbrFrameUniforms(view, light, pe::ambient_color);
  if (!uniforms)
    return std::unexpected(uniforms.error());
  if (const auto written = rg::writePbrFrameUniforms(frame_buffers_[slot], *uniforms); !written)
    return written;
  // The per-draw blocks: the model and normal matrices; the base colour tint is white (the base
  // colour is the material's) except for the highlighted draw, the draw's alpha 1.
  constexpr std::array<float, 4> highlight_tint{2.0F, 0.7F, 0.2F, 1.0F};
  for (const std::uint32_t i : visible) {
    const auto block = rg::meshPushConstants(plan_.draws[i].world,
                                             highlight_ && *highlight_ == i
                                                 ? highlight_tint
                                                 : std::array<float, 4>{1.0F, 1.0F, 1.0F, 1.0F});
    if (!block)
      return failed(block,
                    "the draw block of " + detail::nodeLabel(plan_.model, plan_.draws[i].node));
    if (const auto written = rg::writeMeshDrawUniforms(
            draw_buffers_[slot], static_cast<std::uint32_t>(i), slot_bytes_, *block);
        !written)
      return written;
  }

  // The draw order: opaque front to back (early depth rejection), then alpha mask front to back,
  // then blend BACK to FRONT (it does not write depth, so the order is the picture).
  std::vector<float> depth(plan_.draws.size());
  std::array<std::vector<std::uint32_t>, 3> groups; // opaque, mask, blend
  for (const std::uint32_t i : visible) {
    depth[i] = rendering::viewDepth(view, plan_.draws[i].world_bounds);
    switch (plan_.draws[i].alpha) {
    case rendering::AlphaMode::opaque:
      groups[0].push_back(i);
      break;
    case rendering::AlphaMode::mask:
      groups[1].push_back(i);
      break;
    case rendering::AlphaMode::blend:
      groups[2].push_back(i);
      break;
    }
  }
  order_.clear();
  for (std::size_t g = 0; g < groups.size(); ++g) {
    const auto sorted = rendering::sortByDepth(groups[g], depth,
                                               g == 2 ? rendering::DepthSortOrder::back_to_front
                                                      : rendering::DepthSortOrder::front_to_back);
    if (!sorted)
      return std::unexpected(sorted.error());
    order_.insert(order_.end(), groups[g].begin(), groups[g].end());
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
  for (const std::uint32_t i : order_) {
    const Draw &draw = plan_.draws[i];
    const GpuMesh &mesh = meshes_[draw_mesh_[i]];
    rg::PbrDrawParams params;
    params.draw.pipeline = &*gpu_pipelines_[draw_pipeline_[i]];
    params.draw.layout = &*pipeline_layout_;
    params.draw.frame_set = &frame_sets_[slot];
    params.draw.mesh = &mesh.info;
    params.draw.vertex_buffer = &mesh.buffers->vertex;
    params.draw.index_buffer = mesh.buffers->index ? &*mesh.buffers->index : nullptr;
    params.draw.placement = rg::MeshDataPlacement::uniform;
    params.draw.draw_uniform_buffer = &draw_buffers_[slot];
    params.draw.draw_uniform_offset = static_cast<std::uint32_t>(i * slot_bytes_);
    params.material_set = &*materials_[draw.material].set;
    params.lighting = rg::PbrLighting::directional_ibl;
    params.ibl_set = &*ibl_set_;
    if (const auto drawn = rg::recordPbrDraw(device, command, scope, params); !drawn)
      return failed(drawn, "recordPbrDraw");
  }
  return {};
}

} // namespace gltf_example

#endif // TERREATE_EXAMPLES_GLTF_GLTF_SCENE_HPP
