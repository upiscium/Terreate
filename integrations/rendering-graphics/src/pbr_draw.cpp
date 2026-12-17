#include <terreate/integration/rendering_graphics/pbr_draw.hpp>

#include <algorithm>
#include <cstring>
#include <new>
#include <string>
#include <utility>

#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/transfer_commands.hpp>
#include <vulkan/vulkan_format_traits.hpp>

namespace terreate::integration::rendering_graphics {
namespace {

terreate::Error fail(PbrError error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

constexpr vk::ShaderStageFlags fragment_stage = vk::ShaderStageFlagBits::eFragment;

const vk::VertexInputAttributeDescription *findAttribute(const graphics::MeshDrawInfo &mesh,
                                                         std::uint32_t location) noexcept {
  const auto found = std::ranges::find_if(
      mesh.attributes, [&](const auto &attribute) { return attribute.location == location; });
  return found == mesh.attributes.end() ? nullptr : &*found;
}

bool isFloatN(vk::Format format, std::initializer_list<vk::Format> allowed) noexcept {
  return std::ranges::find(allowed, format) != allowed.end();
}

bool validAlpha(rendering::AlphaMode mode) noexcept {
  return mode == rendering::AlphaMode::opaque || mode == rendering::AlphaMode::mask ||
         mode == rendering::AlphaMode::blend;
}

// Copies `bytes` to the start of `buffer` through its mapping and flushes (the rules of
// writeMeshFrameUniforms).
terreate::Result<void> writeBlock(graphics::Buffer &buffer, const void *block, std::uint32_t bytes,
                                  const char *operation) {
  const auto *configuration = buffer.valid() ? buffer.configuration() : nullptr;
  if (configuration == nullptr)
    return std::unexpected(
        fail(PbrError::null_resource, operation, "the uniform buffer is null or moved-from"));
  if (configuration->size < bytes)
    return std::unexpected(fail(PbrError::buffer_range_out_of_bounds, operation,
                                "the buffer is " + std::to_string(configuration->size) +
                                    " bytes, the block needs " + std::to_string(bytes)));
  const bool was_mapped = buffer.mapped();
  void *target = buffer.mappedData();
  if (!was_mapped) {
    const auto mapped = buffer.map();
    if (!mapped)
      return std::unexpected(mapped.error());
    target = *mapped;
  }
  std::memcpy(target, block, bytes);
  const auto flushed = buffer.flush(0, bytes);
  if (!was_mapped) {
    const auto unmapped = buffer.unmap();
    if (flushed && !unmapped)
      return unmapped;
  }
  return flushed;
}

graphics::BufferDescription uniformBuffer(std::uint32_t bytes) {
  graphics::BufferDescription description;
  description.size = bytes;
  description.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  description.allocation =
      graphics::bufferAllocationFor(graphics::BufferMemoryIntent::host_sequential_write);
  return description;
}

bool usable(const PbrTextureBinding &t) noexcept {
  return t.image != nullptr && t.image->valid() && t.view != nullptr && t.view->valid() &&
         t.sampler != nullptr && t.sampler->valid();
}

} // namespace

auto createPbrShaderModule(const graphics::Device &device, PbrShader shader)
    -> terreate::Result<graphics::ShaderModule> {
  const auto words = pbrShaderSpirv(shader);
  if (words.empty())
    return std::unexpected(fail(PbrError::invalid_request, "createPbrShaderModule",
                                "the value is not a PbrShader enumerator"));
  const auto binary = graphics::SpirvBinary::fromWords(words);
  if (!binary)
    return std::unexpected(binary.error());
  return graphics::createShaderModule(device, *binary);
}

auto pbrFrameDescriptorSetLayoutDescription()
    -> terreate::Result<graphics::DescriptorSetLayoutDescription> {
  return meshFrameDescriptorSetLayoutDescription(MeshDataPlacement::uniform);
}

auto pbrMaterialDescriptorSetLayoutDescription() -> graphics::DescriptorSetLayoutDescription {
  graphics::DescriptorSetLayoutDescription description;
  description.bindings.push_back(
      {pbr_material_uniform_binding, vk::DescriptorType::eUniformBuffer, 1, fragment_stage});
  for (std::size_t slot = 0; slot < pbr_slot_count; ++slot)
    description.bindings.push_back({pbrTextureBinding(static_cast<PbrSlot>(slot)),
                                    vk::DescriptorType::eCombinedImageSampler, 1, fragment_stage});
  return description;
}

auto pbrIblDescriptorSetLayoutDescription() -> graphics::DescriptorSetLayoutDescription {
  graphics::DescriptorSetLayoutDescription description;
  description.bindings = {
      {pbr_ibl_uniform_binding, vk::DescriptorType::eUniformBuffer, 1, fragment_stage},
      {pbr_ibl_specular_binding, vk::DescriptorType::eCombinedImageSampler, 1, fragment_stage},
      {pbr_ibl_brdf_binding, vk::DescriptorType::eCombinedImageSampler, 1, fragment_stage}};
  return description;
}

auto pbrDescriptorSetLayoutDescriptions(PbrLighting lighting)
    -> terreate::Result<std::vector<graphics::DescriptorSetLayoutDescription>> {
  if (!validPbrLighting(lighting))
    return std::unexpected(fail(PbrError::invalid_request, "pbrDescriptorSetLayoutDescriptions",
                                "lighting is not an enumerator: say how the surface is lit"));
  auto frame = pbrFrameDescriptorSetLayoutDescription();
  if (!frame)
    return std::unexpected(frame.error());
  std::vector<graphics::DescriptorSetLayoutDescription> descriptions;
  descriptions.push_back(std::move(*frame));
  descriptions.push_back(pbrMaterialDescriptorSetLayoutDescription());
  if (lighting == PbrLighting::directional_ibl)
    descriptions.push_back(pbrIblDescriptorSetLayoutDescription());
  return descriptions;
}

auto pbrPipelineLayoutDescription(std::span<const vk::PushConstantRange> application_ranges,
                                  std::uint32_t max_push_constants_size)
    -> terreate::Result<graphics::PipelineLayoutDescription> {
  // The uniform placement has no helper range: this is meshPipelineLayoutDescription(uniform).
  return meshPipelineLayoutDescription(MeshDataPlacement::uniform, application_ranges,
                                       max_push_constants_size);
}

auto validateMeshForPbr(const graphics::MeshDrawInfo &mesh, const PbrVariant &variant)
    -> terreate::Result<void> {
  // Position and normal are checked by the unlit/lambert rule (float32 with three or four
  // components); colour too.
  if (const auto base = validateMeshForPreset(mesh, MeshShading::lambert, variant.vertex_color);
      !base)
    return base;
  const auto require = [&](std::uint32_t location, const char *name,
                           std::initializer_list<vk::Format> formats,
                           const char *wanted) -> terreate::Result<void> {
    const auto *attribute = findAttribute(mesh, location);
    if (attribute == nullptr)
      return std::unexpected(fail(PbrError::missing_attribute, "validateMeshForPbr",
                                  std::string("the mesh has no ") + name + " at location " +
                                      std::to_string(location)));
    if (!isFloatN(attribute->format, formats))
      return std::unexpected(fail(PbrError::missing_attribute, "validateMeshForPbr",
                                  std::string("the ") + name + " at location " +
                                      std::to_string(location) + " is " +
                                      vk::to_string(attribute->format) + ", not " + wanted));
    return {};
  };
  if (const auto uv = require(pbr_texcoord_location, "texcoord set 0",
                              {vk::Format::eR32G32Sfloat, vk::Format::eR32G32B32Sfloat,
                               vk::Format::eR32G32B32A32Sfloat},
                              "a float32 with two to four components");
      !uv)
    return uv;
  if (variant.tangent) {
    if (const auto tangent =
            require(pbr_tangent_location, "tangent", {vk::Format::eR32G32B32A32Sfloat},
                    "a float32 with four components");
        !tangent)
      return tangent;
  }
  return {};
}

auto pbrPipelineDescription(const graphics::MeshDrawInfo &mesh, const PbrPipelineRequest &request)
    -> terreate::Result<graphics::GraphicsPipelineDescription> {
  constexpr const char *operation = "pbrPipelineDescription";
  if (request.placement != MeshDataPlacement::uniform)
    return std::unexpected(fail(PbrError::unsupported_placement, operation,
                                "the PBR preset supports MeshDataPlacement::uniform only"));
  if (request.color_format == vk::Format::eUndefined)
    return std::unexpected(fail(PbrError::invalid_request, operation,
                                "color_format is undefined: say what the colour attachment is"));
  if (!validAlpha(request.variant.alpha_mode))
    return std::unexpected(
        fail(PbrError::invalid_request, operation, "alpha_mode is not an enumerator"));
  if (const auto valid = validateMeshForPbr(mesh, request.variant); !valid)
    return std::unexpected(valid.error());
  auto specialization = pbrSpecialization(request.variant);
  if (!specialization)
    return std::unexpected(specialization.error());

  graphics::GraphicsPipelineDescription description;
  description.vertex_entry_point = mesh_shader_entry_point;
  description.fragment_entry_point = mesh_shader_entry_point;
  mesh.applyTo(description);
  description.primitive_restart = false;
  description.cull_mode =
      request.variant.double_sided ? vk::CullModeFlags{} : vk::CullModeFlagBits::eBack;
  description.front_face = vk::FrontFace::eCounterClockwise;
  const bool blend = request.variant.alpha_mode == rendering::AlphaMode::blend;
  const bool has_depth = request.depth_format != vk::Format::eUndefined;
  description.depth_test_enable = has_depth;
  description.depth_write_enable = has_depth && !blend;
  description.depth_compare_op =
      request.reversed_z ? vk::CompareOp::eGreater : vk::CompareOp::eLess;
  description.depth_attachment_format = request.depth_format;
  description.color_attachment_formats = {request.color_format};
  description.color_blend_attachments = {blend ? meshAlphaBlendAttachmentState()
                                               : meshOpaqueBlendAttachmentState()};
  description.fragment_specialization = std::move(*specialization);
  return description;
}

auto pbrFrameBufferDescription() -> graphics::BufferDescription {
  return uniformBuffer(pbr_frame_uniform_bytes);
}
auto pbrMaterialBufferDescription() -> graphics::BufferDescription {
  return uniformBuffer(pbr_material_uniform_bytes);
}
auto pbrIblBufferDescription() -> graphics::BufferDescription {
  return uniformBuffer(pbr_ibl_uniform_bytes);
}

auto writePbrFrameUniforms(graphics::Buffer &buffer, const PbrFrameUniforms &uniforms)
    -> terreate::Result<void> {
  return writeBlock(buffer, &uniforms, sizeof(uniforms), "writePbrFrameUniforms");
}
auto writePbrMaterialUniforms(graphics::Buffer &buffer, const PbrMaterialUniforms &uniforms)
    -> terreate::Result<void> {
  return writeBlock(buffer, &uniforms, sizeof(uniforms), "writePbrMaterialUniforms");
}
auto writePbrIblUniforms(graphics::Buffer &buffer, const PbrIblUniforms &uniforms)
    -> terreate::Result<void> {
  return writeBlock(buffer, &uniforms, sizeof(uniforms), "writePbrIblUniforms");
}

auto pbrDefaultTextureFor(PbrSlot slot) -> PbrDefaultTexture {
  switch (slot) {
  case PbrSlot::normal:
    return PbrDefaultTexture::flat_normal;
  case PbrSlot::emissive:
    return PbrDefaultTexture::black;
  default:
    return PbrDefaultTexture::white;
  }
}

auto pbrDefaultTexel(PbrDefaultTexture texture) -> terreate::Result<std::array<std::uint8_t, 4>> {
  switch (texture) {
  case PbrDefaultTexture::white:
    return std::array<std::uint8_t, 4>{255, 255, 255, 255};
  case PbrDefaultTexture::flat_normal:
    return std::array<std::uint8_t, 4>{128, 128, 255, 255};
  case PbrDefaultTexture::black:
    return std::array<std::uint8_t, 4>{0, 0, 0, 255};
  }
  return std::unexpected(fail(PbrError::invalid_request, "pbrDefaultTexel",
                              "the value is not a PbrDefaultTexture enumerator"));
}

auto pbrDefaultTextureImageDescription() -> graphics::ImageDescription {
  graphics::ImageDescription description;
  description.format = vk::Format::eR8G8B8A8Unorm;
  description.extent = vk::Extent3D{1, 1, 1};
  description.usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
  return description;
}

auto pbrDefaultSamplerDescription() -> graphics::SamplerDescription {
  graphics::SamplerDescription description;
  description.mag_filter = vk::Filter::eNearest;
  description.min_filter = vk::Filter::eNearest;
  description.mipmap_mode = vk::SamplerMipmapMode::eNearest;
  description.address_mode_u = vk::SamplerAddressMode::eClampToEdge;
  description.address_mode_v = vk::SamplerAddressMode::eClampToEdge;
  description.address_mode_w = vk::SamplerAddressMode::eClampToEdge;
  description.min_lod = 0.0F;
  description.max_lod = 0.0F;
  return description;
}

auto PbrDefaultTextures::binding(PbrDefaultTexture texture) const noexcept -> PbrTextureBinding {
  switch (texture) {
  case PbrDefaultTexture::flat_normal:
    return {&flat_normal, &flat_normal_view, &sampler};
  case PbrDefaultTexture::black:
    return {&black, &black_view, &sampler};
  default:
    return {&white, &white_view, &sampler};
  }
}

auto createPbrDefaultTextures(const graphics::Device &device, const graphics::Allocator &allocator)
    -> terreate::Result<PbrDefaultTextures> {
  const auto image_description = pbrDefaultTextureImageDescription();
  auto white = graphics::createImage(allocator, image_description);
  if (!white)
    return std::unexpected(white.error());
  auto flat = graphics::createImage(allocator, image_description);
  if (!flat)
    return std::unexpected(flat.error());
  auto black = graphics::createImage(allocator, image_description);
  if (!black)
    return std::unexpected(black.error());
  graphics::ImageViewDescription view_description;
  view_description.format = image_description.format;
  view_description.subresource_range =
      vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  auto white_view = graphics::createImageView(device, *white, view_description);
  if (!white_view)
    return std::unexpected(white_view.error());
  auto flat_view = graphics::createImageView(device, *flat, view_description);
  if (!flat_view)
    return std::unexpected(flat_view.error());
  auto black_view = graphics::createImageView(device, *black, view_description);
  if (!black_view)
    return std::unexpected(black_view.error());
  auto sampler = graphics::createSampler(device, pbrDefaultSamplerDescription());
  if (!sampler)
    return std::unexpected(sampler.error());
  return PbrDefaultTextures{std::move(*white),      std::move(*flat),      std::move(*black),
                            std::move(*white_view), std::move(*flat_view), std::move(*black_view),
                            std::move(*sampler)};
}

namespace {

constexpr std::array<PbrDefaultTexture, 3> default_kinds{
    PbrDefaultTexture::white, PbrDefaultTexture::flat_normal, PbrDefaultTexture::black};

} // namespace

auto preparePbrDefaultTextureUpload(const graphics::Allocator &allocator,
                                    const PbrDefaultTextures &textures)
    -> terreate::Result<graphics::PreparedUploadBatch> {
  std::array<std::array<std::uint8_t, 4>, 3> texels{};
  std::array<graphics::ImageUploadItem, 3> items{};
  for (std::size_t i = 0; i < default_kinds.size(); ++i) {
    const auto binding = textures.binding(default_kinds[i]);
    if (binding.image == nullptr || !binding.image->valid())
      return std::unexpected(fail(PbrError::null_resource, "preparePbrDefaultTextureUpload",
                                  "a default texture is moved-from"));
    const auto texel = pbrDefaultTexel(default_kinds[i]);
    if (!texel)
      return std::unexpected(texel.error());
    texels[i] = *texel;
    items[i].destination = binding.image;
    items[i].copy_layout = vk::ImageLayout::eTransferDstOptimal;
    VkBufferImageCopy2 region{VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2};
    region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = VkExtent3D{1, 1, 1};
    items[i].region = region;
    items[i].bytes = std::as_bytes(std::span{texels[i]});
  }
  graphics::UploadBatchDescription description;
  description.images = items;
  return graphics::prepareUploadBatch(allocator, description);
}

auto recordPbrDefaultTextureUpload(const graphics::Device &device,
                                   const graphics::CommandBuffer &command,
                                   const PbrDefaultTextures &textures,
                                   const graphics::PreparedUploadBatch &batch)
    -> terreate::Result<void> {
  constexpr const char *operation = "recordPbrDefaultTextureUpload";
  const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
  std::array<VkImageMemoryBarrier2, 3> to_copy{};
  std::array<VkImageMemoryBarrier2, 3> to_read{};
  for (std::size_t i = 0; i < default_kinds.size(); ++i) {
    const auto binding = textures.binding(default_kinds[i]);
    if (binding.image == nullptr || !binding.image->valid())
      return std::unexpected(
          fail(PbrError::null_resource, operation, "a default texture is moved-from"));
    to_copy[i] =
        graphics::imageBarrier(*binding.image, {.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe,
                                                .dst_stage = vk::PipelineStageFlagBits2::eTransfer,
                                                .dst_access = vk::AccessFlagBits2::eTransferWrite,
                                                .old_layout = vk::ImageLayout::eUndefined,
                                                .new_layout = vk::ImageLayout::eTransferDstOptimal,
                                                .subresource_range = range});
    to_read[i] = graphics::imageBarrier(*binding.image,
                                        {.src_stage = vk::PipelineStageFlagBits2::eTransfer,
                                         .src_access = vk::AccessFlagBits2::eTransferWrite,
                                         .dst_stage = vk::PipelineStageFlagBits2::eFragmentShader,
                                         .dst_access = vk::AccessFlagBits2::eShaderSampledRead,
                                         .old_layout = vk::ImageLayout::eTransferDstOptimal,
                                         .new_layout = vk::ImageLayout::eShaderReadOnlyOptimal,
                                         .subresource_range = range});
  }
  if (const auto recorded = graphics::recordBarriers(device, command, {.images = to_copy});
      !recorded)
    return recorded;
  if (const auto recorded = graphics::recordUploadBatch(device, command, batch); !recorded)
    return recorded;
  return graphics::recordBarriers(device, command, {.images = to_read});
}

auto resolvePbrTextures(const rendering::Material &material,
                        std::span<const PbrTextureBinding> table,
                        const PbrDefaultTextures &defaults)
    -> terreate::Result<PbrMaterialTextures> {
  const std::array<const std::optional<rendering::TextureSlot> *, pbr_slot_count> slots{
      &material.base_color_texture, &material.metallic_roughness_texture, &material.normal_texture,
      &material.occlusion_texture, &material.emissive_texture};
  PbrMaterialTextures result;
  for (std::size_t i = 0; i < slots.size(); ++i) {
    const std::optional<rendering::TextureSlot> &slot = *slots[i];
    if (slot.has_value()) {
      const std::size_t index = slot->texture;
      if (index >= table.size())
        return std::unexpected(fail(PbrError::invalid_texture_index, "resolvePbrTextures",
                                    "slot " + std::to_string(i) + " names texture " +
                                        std::to_string(index) + ", the table has " +
                                        std::to_string(table.size())));
      result.slots[i] = table[index];
    } else {
      result.slots[i] = defaults.binding(pbrDefaultTextureFor(static_cast<PbrSlot>(i)));
    }
  }
  return result;
}

auto pbrMaterialDescriptorWrites(const graphics::Buffer &uniforms,
                                 const PbrMaterialTextures &textures)
    -> terreate::Result<std::vector<graphics::DescriptorWriteDescription>> {
  constexpr const char *operation = "pbrMaterialDescriptorWrites";
  if (!uniforms.valid())
    return std::unexpected(
        fail(PbrError::null_resource, operation, "the material buffer is null or moved-from"));
  if (uniforms.configuration()->size < pbr_material_uniform_bytes)
    return std::unexpected(fail(PbrError::buffer_range_out_of_bounds, operation,
                                "the material buffer is smaller than PbrMaterialUniforms"));
  std::vector<graphics::DescriptorWriteDescription> writes;
  writes.push_back(graphics::uniformBufferWrite(pbr_material_uniform_binding, uniforms));
  for (std::size_t i = 0; i < pbr_slot_count; ++i) {
    const PbrTextureBinding &t = textures.slots[i];
    if (!usable(t))
      return std::unexpected(fail(PbrError::null_resource, operation,
                                  "texture slot " + std::to_string(i) +
                                      " has no image, view or sampler (bind a default texture)"));
    writes.push_back(graphics::combinedImageSamplerWrite(pbrTextureBinding(static_cast<PbrSlot>(i)),
                                                         *t.image, *t.view, *t.sampler,
                                                         vk::ImageLayout::eShaderReadOnlyOptimal));
  }
  return writes;
}

auto updatePbrMaterialDescriptor(const graphics::Device &device,
                                 const graphics::DescriptorSetLayout &layout,
                                 const graphics::DescriptorSet &set,
                                 const graphics::Buffer &uniforms,
                                 const PbrMaterialTextures &textures) -> terreate::Result<void> {
  const auto writes = pbrMaterialDescriptorWrites(uniforms, textures);
  if (!writes)
    return std::unexpected(writes.error());
  return graphics::updateDescriptorSet(device, layout, set, *writes);
}

auto pbrIblDescriptorWrites(const PbrIblBindings &bindings)
    -> terreate::Result<std::vector<graphics::DescriptorWriteDescription>> {
  constexpr const char *operation = "pbrIblDescriptorWrites";
  if (bindings.uniforms == nullptr || !bindings.uniforms->valid() ||
      !usable(bindings.specular_cube) || !usable(bindings.brdf_lut))
    return std::unexpected(fail(PbrError::null_resource, operation,
                                "the environment buffer, specular cube and BRDF table must all be "
                                "non-null and valid"));
  if (bindings.uniforms->configuration()->size < pbr_ibl_uniform_bytes)
    return std::unexpected(fail(PbrError::buffer_range_out_of_bounds, operation,
                                "the environment buffer is smaller than PbrIblUniforms"));
  std::vector<graphics::DescriptorWriteDescription> writes;
  writes.push_back(graphics::uniformBufferWrite(pbr_ibl_uniform_binding, *bindings.uniforms));
  writes.push_back(graphics::combinedImageSamplerWrite(
      pbr_ibl_specular_binding, *bindings.specular_cube.image, *bindings.specular_cube.view,
      *bindings.specular_cube.sampler, vk::ImageLayout::eShaderReadOnlyOptimal));
  writes.push_back(graphics::combinedImageSamplerWrite(
      pbr_ibl_brdf_binding, *bindings.brdf_lut.image, *bindings.brdf_lut.view,
      *bindings.brdf_lut.sampler, vk::ImageLayout::eShaderReadOnlyOptimal));
  return writes;
}

auto updatePbrIblDescriptor(const graphics::Device &device,
                            const graphics::DescriptorSetLayout &layout,
                            const graphics::DescriptorSet &set, const PbrIblBindings &bindings)
    -> terreate::Result<void> {
  const auto writes = pbrIblDescriptorWrites(bindings);
  if (!writes)
    return std::unexpected(writes.error());
  return graphics::updateDescriptorSet(device, layout, set, *writes);
}

namespace {

// Every wanted binding is in the layout with the same type and count and at least the wanted
// stages; extra bindings and wider stages are fine (the descriptions are editable).
bool sameBindings(const std::vector<graphics::DescriptorSetLayoutBindingDescription> &actual,
                  std::span<const graphics::DescriptorSetLayoutBindingDescription> wanted) {
  return std::ranges::all_of(wanted, [&](const auto &w) {
    return std::ranges::any_of(actual, [&](const auto &a) {
      return a.binding == w.binding && a.descriptor_type == w.descriptor_type &&
             a.descriptor_count == w.descriptor_count &&
             (a.stage_flags & w.stage_flags) == w.stage_flags;
    });
  });
}

} // namespace

auto validatePbrDraw(const PbrDrawParams &params) -> terreate::Result<void> {
  constexpr const char *operation = "validatePbrDraw";
  if (params.draw.placement != MeshDataPlacement::uniform)
    return std::unexpected(fail(PbrError::unsupported_placement, operation,
                                "the PBR preset supports MeshDataPlacement::uniform only"));
  if (!validPbrLighting(params.lighting))
    return std::unexpected(fail(PbrError::invalid_request, operation,
                                "lighting is not an enumerator: say how the surface is lit"));
  const bool ibl = params.lighting == PbrLighting::directional_ibl;
  if (params.material_set == nullptr || !params.material_set->valid())
    return std::unexpected(
        fail(PbrError::null_resource, operation, "material_set must be non-null and valid"));
  if (ibl && params.ibl_set == nullptr)
    return std::unexpected(
        fail(PbrError::lighting_mismatch, operation,
             "directional_ibl needs the environment set (ibl_set), none is given"));
  if (!ibl && params.ibl_set != nullptr)
    return std::unexpected(fail(PbrError::lighting_mismatch, operation,
                                "directional_ambient has no environment: ibl_set must be null"));
  if (ibl && !params.ibl_set->valid())
    return std::unexpected(
        fail(PbrError::null_resource, operation, "ibl_set must be a valid descriptor set"));
  if (const auto shared = validateMeshDraw(params.draw); !shared)
    return shared;
  const auto &layout = params.draw.layout->configuration()->set_layout_descriptions;
  const bool layout_ok =
      ibl ? layout.size() >= pbrDescriptorSetCount(params.lighting) : layout.size() == 2;
  if (!layout_ok ||
      !sameBindings(layout[pbr_material_set].bindings,
                    pbrMaterialDescriptorSetLayoutDescription().bindings) ||
      (ibl && !sameBindings(layout[pbr_ibl_set].bindings,
                            pbrIblDescriptorSetLayoutDescription().bindings)))
    return std::unexpected(fail(
        PbrError::layout_mismatch, operation,
        ibl ? "the pipeline layout needs the set layouts of "
              "pbrFrameDescriptorSetLayoutDescription, pbrMaterialDescriptorSetLayoutDescription "
              "and pbrIblDescriptorSetLayoutDescription as sets 0, 1 and 2"
            : "directional_ambient needs exactly two sets, the layouts of "
              "pbrFrameDescriptorSetLayoutDescription and "
              "pbrMaterialDescriptorSetLayoutDescription (no environment set)"));
  const auto &specialization =
      params.draw.pipeline->configuration()->effective.fragment_specialization;
  const auto has = [&](std::uint32_t id) {
    return std::ranges::any_of(specialization.map_entries,
                               [&](const auto &entry) { return entry.constantID == id; });
  };
  if (!has(pbr_spec_alpha_mode) || !has(pbr_spec_double_sided) || !has(pbr_spec_unlit) ||
      !has(pbr_spec_has_tangent) || !has(pbr_spec_lighting))
    return std::unexpected(fail(PbrError::pipeline_mismatch, operation,
                                "the pipeline's fragment stage has no PBR specialization "
                                "constants: build it from pbrPipelineDescription"));
  // The mode the pipeline was made for (the entry that pbrSpecialization records).
  for (const auto &entry : specialization.map_entries) {
    if (entry.constantID != pbr_spec_lighting)
      continue;
    std::uint32_t recorded = 0;
    if (entry.size != sizeof(recorded) ||
        entry.offset + sizeof(recorded) > specialization.data.size())
      return std::unexpected(fail(PbrError::pipeline_mismatch, operation,
                                  "the lighting specialization entry is not 4 bytes in the data"));
    std::memcpy(&recorded, specialization.data.data() + entry.offset, sizeof(recorded));
    if (recorded != static_cast<std::uint32_t>(params.lighting))
      return std::unexpected(fail(PbrError::lighting_mismatch, operation,
                                  "the pipeline was made for another lighting mode than "
                                  "params.lighting"));
  }
  return {};
}

auto recordPbrDraw(const graphics::Device &device, const graphics::CommandBuffer &command,
                   const graphics::RenderingScope &scope, const PbrDrawParams &params)
    -> terreate::Result<void> {
  if (const auto valid = validatePbrDraw(params); !valid)
    return valid;
  const MeshDrawParams &draw = params.draw;
  const graphics::MeshDrawInfo &mesh = *draw.mesh;

  graphics::GraphicsBindingState state;
  if (const auto bound = graphics::recordBindPipeline(device, command, *draw.pipeline, state);
      !bound)
    return bound;
  // Two sets without an environment, three with it (validatePbrDraw made them agree).
  const std::array<const graphics::DescriptorSet *, 3> sets{draw.frame_set, params.material_set,
                                                            params.ibl_set};
  const std::span<const graphics::DescriptorSet *const> bound_sets{
      sets.data(), pbrDescriptorSetCount(params.lighting)};
  const std::array<std::uint32_t, 1> dynamic_offsets{draw.draw_uniform_offset};
  if (const auto bound =
          graphics::recordBindDescriptorSets(device, command, vk::PipelineBindPoint::eGraphics,
                                             *draw.layout, 0, bound_sets, dynamic_offsets);
      !bound)
    return bound;
  const std::array<graphics::VertexBufferBinding, 1> vertex_buffers{
      graphics::VertexBufferBinding{draw.vertex_buffer, draw.vertex_offset}};
  if (const auto bound = graphics::recordBindVertexBuffers(device, command, mesh.binding.binding,
                                                           vertex_buffers, state);
      !bound)
    return bound;
  if (!mesh.indexed())
    return graphics::recordDraw(device, command, scope, state, mesh.vertex_count, 1, 0, 0);
  if (const auto bound = graphics::recordBindIndexBuffer(device, command, *draw.index_buffer,
                                                         draw.index_offset, mesh.index_type, state);
      !bound)
    return bound;
  return graphics::recordDrawIndexed(device, command, scope, state, mesh.index_count, 1, 0, 0, 0);
}

} // namespace terreate::integration::rendering_graphics
