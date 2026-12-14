// #287 (GPU half): the objects the mesh helper describes, made on every usable device with the
// validation layer on, and the checks of validateMeshDraw / writeMeshFrameUniforms that need real
// objects. What gets DRAWN (the pixels) is the test example.mesh_scene.
//   - all six SPIR-V blobs are accepted as shader modules (createMeshShaderModule), and the three
//     pipelines built from the descriptions are accepted;
//   - the frame uniform buffer: description, descriptor set, and writeMeshFrameUniforms through a
//     mapping the call makes itself and through one the application made, read back from the
//     buffer;
//   - validateMeshDraw accepts the matching arguments and refuses, each with its own code, a
//   pipeline
//     of another vertex input or topology, a layout without the push-constant range or the uniform
//     binding, buffers without their usage, too small or misaligned, and an index buffer that is
//     missing or extra.
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>

#include "gpu_device_loop.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace rg = terreate::integration::rendering_graphics;

const char *test_name = "integration.rendering_graphics.mesh_draw";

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
  template <typename T, typename Code>
  bool failedWith(const terreate::Result<T> &result, Code error, const std::string &what) {
    if (result)
      return check(false, what + ": unexpectedly succeeded");
    return check(result.error().code() == make_error_code(error),
                 what + ": wrong error " + result.error().code().message());
  }
};
Context context;

// A mesh of 4 vertices of 32 bytes (position, normal, texcoord) drawn as 6 indices of 16 bits.
graphics::MeshDrawInfo quadInfo() {
  graphics::MeshDrawInfo info;
  info.vertex_count = 4;
  info.index_count = 6;
  info.index_type = vk::IndexType::eUint16;
  info.topology = vk::PrimitiveTopology::eTriangleList;
  info.binding = vk::VertexInputBindingDescription{0, 32, vk::VertexInputRate::eVertex};
  info.attributes = {{0, 0, vk::Format::eR32G32B32Sfloat, 0},
                     {1, 0, vk::Format::eR32G32B32Sfloat, 12},
                     {2, 0, vk::Format::eR32G32Sfloat, 24}};
  return info;
}

std::optional<graphics::Buffer> makeBuffer(gpu_loop::DeviceRun &gpu, vk::DeviceSize size,
                                           vk::BufferUsageFlags usage,
                                           graphics::BufferMemoryIntent intent) {
  graphics::BufferDescription description;
  description.size = size;
  description.usage = usage;
  description.allocation = graphics::bufferAllocationFor(intent);
  auto buffer = graphics::createBuffer(gpu.allocator, description);
  if (!context.succeeded(buffer, "createBuffer"))
    return std::nullopt;
  return std::move(*buffer);
}

void shaderModules(gpu_loop::DeviceRun &gpu) {
  const std::array<rg::MeshShader, 6> all{
      rg::MeshShader::vertex_unlit,   rg::MeshShader::vertex_unlit_color,
      rg::MeshShader::vertex_lambert, rg::MeshShader::vertex_lambert_color,
      rg::MeshShader::fragment_unlit, rg::MeshShader::fragment_lambert};
  for (const rg::MeshShader shader : all) {
    const auto module = rg::createMeshShaderModule(gpu.device, shader);
    context.succeeded(module, "createMeshShaderModule " + std::to_string(static_cast<int>(shader)));
  }
  context.failedWith(
      rg::createMeshShaderModule(gpu.device, std::bit_cast<rg::MeshShader>(std::uint8_t{77})),
      rg::MeshDrawError::invalid_request, "a value that is not a MeshShader");
}

void frameUniformBuffer(gpu_loop::DeviceRun &gpu) {
  auto buffer =
      makeBuffer(gpu, rg::mesh_frame_uniform_bytes, vk::BufferUsageFlagBits::eUniformBuffer,
                 graphics::BufferMemoryIntent::host_sequential_write);
  // The description of the helper is the one the buffer above is made with.
  const auto description = rg::meshFrameBufferDescription();
  context.check(description.size == rg::mesh_frame_uniform_bytes, "the description's size");
  auto described = graphics::createBuffer(gpu.allocator, description);
  if (!context.succeeded(described, "a buffer from meshFrameBufferDescription") || !buffer)
    return;

  rg::MeshFrameUniforms uniforms;
  for (std::size_t i = 0; i < uniforms.view_projection.size(); ++i)
    uniforms.view_projection[i] = static_cast<float>(i) + 0.5F;
  uniforms.light_direction = {0.0F, -1.0F, 0.0F, 0.0F};
  uniforms.light_color = {1.0F, 0.9F, 0.8F, 2.0F};
  uniforms.ambient = {0.1F, 0.2F, 0.3F, 0.0F};

  // The call maps and unmaps by itself.
  context.check(!described->mapped(), "the new buffer is not mapped");
  if (context.succeeded(rg::writeMeshFrameUniforms(*described, uniforms), "write (unmapped)")) {
    context.check(!described->mapped(), "a buffer that was not mapped is unmapped again");
    const auto mapped = described->map();
    if (context.succeeded(mapped, "map to read back")) {
      rg::MeshFrameUniforms read{};
      std::memcpy(&read, *mapped, sizeof(read));
      context.check(read.view_projection == uniforms.view_projection &&
                        read.light_direction == uniforms.light_direction &&
                        read.light_color == uniforms.light_color &&
                        read.ambient == uniforms.ambient,
                    "the bytes written are the uniforms");
      context.succeeded(described->unmap(), "unmap");
    }
  }
  // A buffer the application mapped stays mapped.
  const auto mapped = buffer->map();
  if (context.succeeded(mapped, "map the second buffer")) {
    uniforms.ambient[0] = 0.75F;
    if (context.succeeded(rg::writeMeshFrameUniforms(*buffer, uniforms), "write (mapped)")) {
      context.check(buffer->mapped(), "a buffer the application mapped stays mapped");
      rg::MeshFrameUniforms read{};
      std::memcpy(&read, *mapped, sizeof(read));
      context.check(read.ambient[0] == 0.75F, "the mapped write is visible through the mapping");
    }
    context.succeeded(buffer->unmap(), "unmap the second buffer");
  }

  // Too small, and not host visible.
  if (auto small = makeBuffer(gpu, 64, vk::BufferUsageFlagBits::eUniformBuffer,
                              graphics::BufferMemoryIntent::host_sequential_write))
    context.failedWith(rg::writeMeshFrameUniforms(*small, uniforms),
                       rg::MeshDrawError::buffer_range_out_of_bounds, "a 64-byte buffer");
  if (auto device_local = makeBuffer(gpu, rg::mesh_frame_uniform_bytes,
                                     vk::BufferUsageFlagBits::eUniformBuffer |
                                         vk::BufferUsageFlagBits::eTransferDst,
                                     graphics::BufferMemoryIntent::device_local)) {
    const auto result = rg::writeMeshFrameUniforms(*device_local, uniforms);
    // The device-local intent asks for no host access, so the buffer cannot be mapped (on any
    // device, including those whose memory happens to be host visible): the Graphics error of
    // map() is returned unchanged.
    context.check(
        !result && (result.error().code() ==
                        graphics::make_error_code(graphics::BufferError::not_host_visible) ||
                    result.error().code() == graphics::make_error_code(
                                                 graphics::BufferError::unsupported_configuration)),
        "a buffer without host access is refused by map(): " +
            (result ? std::string("it was written") : result.error().code().message()));
  }
}

void drawValidation(gpu_loop::DeviceRun &gpu) {
  auto &device = gpu.device;
  const graphics::MeshDrawInfo info = quadInfo();

  // The objects of one correct draw.
  auto vertex_module = rg::createMeshShaderModule(device, rg::MeshShader::vertex_unlit);
  auto fragment_module = rg::createMeshShaderModule(device, rg::MeshShader::fragment_unlit);
  auto lambert_vertex = rg::createMeshShaderModule(device, rg::MeshShader::vertex_lambert);
  auto lambert_fragment = rg::createMeshShaderModule(device, rg::MeshShader::fragment_lambert);
  if (!context.succeeded(vertex_module, "vertex module") ||
      !context.succeeded(fragment_module, "fragment module") ||
      !context.succeeded(lambert_vertex, "lambert vertex module") ||
      !context.succeeded(lambert_fragment, "lambert fragment module"))
    return;
  auto set_layout = graphics::createDescriptorSetLayout(
      device, *rg::meshFrameDescriptorSetLayoutDescription(rg::MeshDataPlacement::push_full));
  if (!context.succeeded(set_layout, "set layout"))
    return;
  const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*set_layout};
  auto layout = graphics::createPipelineLayout(
      device, set_layouts, *rg::meshPipelineLayoutDescription(rg::MeshDataPlacement::push_full));
  if (!context.succeeded(layout, "pipeline layout"))
    return;
  auto pool_description = graphics::descriptorPoolDescriptionFor(set_layouts, 1);
  if (!context.succeeded(pool_description, "pool description"))
    return;
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!context.succeeded(pool, "descriptor pool"))
    return;
  auto set = pool->allocate(*set_layout);
  if (!context.succeeded(set, "descriptor set"))
    return;
  auto uniforms =
      makeBuffer(gpu, rg::mesh_frame_uniform_bytes, vk::BufferUsageFlagBits::eUniformBuffer,
                 graphics::BufferMemoryIntent::host_sequential_write);
  if (!uniforms ||
      !context.succeeded(rg::updateMeshFrameDescriptor(device, *set_layout, *set, *uniforms),
                         "updateMeshFrameDescriptor"))
    return;

  rg::MeshPipelineRequest request;
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  request.placement = rg::MeshDataPlacement::push_full;
  auto description = rg::meshPipelineDescription(info, request);
  if (!context.succeeded(description, "meshPipelineDescription"))
    return;
  auto pipeline = graphics::createGraphicsPipeline(device, *layout, *vertex_module,
                                                   *fragment_module, *description);
  if (!context.succeeded(pipeline, "the unlit pipeline"))
    return;
  // The alpha-blended one, with a depth format, and the lambert one: accepted by the device.
  rg::MeshPipelineRequest blended = request;
  blended.blend = rg::MeshBlend::alpha_blended;
  blended.depth_format = vk::Format::eD16Unorm;
  if (auto blended_description = rg::meshPipelineDescription(info, blended);
      context.succeeded(blended_description, "alpha-blended description"))
    context.succeeded(graphics::createGraphicsPipeline(device, *layout, *vertex_module,
                                                       *fragment_module, *blended_description),
                      "the alpha-blended pipeline");
  rg::MeshPipelineRequest lit = request;
  lit.shading = rg::MeshShading::lambert;
  if (auto lit_description = rg::meshPipelineDescription(info, lit);
      context.succeeded(lit_description, "lambert description"))
    context.succeeded(graphics::createGraphicsPipeline(device, *layout, *lambert_vertex,
                                                       *lambert_fragment, *lit_description),
                      "the lambert pipeline");

  auto vertex =
      makeBuffer(gpu, 4 * 32 + 16,
                 vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst,
                 graphics::BufferMemoryIntent::device_local);
  auto index = makeBuffer(
      gpu, 6 * 2 + 4, vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst,
      graphics::BufferMemoryIntent::device_local);
  if (!vertex || !index)
    return;

  rg::MeshDrawParams params;
  params.placement = rg::MeshDataPlacement::push_full;
  params.pipeline = &*pipeline;
  params.layout = &*layout;
  params.frame_set = &*set;
  params.mesh = &info;
  params.vertex_buffer = &*vertex;
  params.index_buffer = &*index;
  context.succeeded(rg::validateMeshDraw(params), "the matching arguments");

  // Offsets inside the slack of the buffers are fine.
  rg::MeshDrawParams shifted = params;
  shifted.vertex_offset = 16;
  shifted.index_offset = 4;
  context.succeeded(rg::validateMeshDraw(shifted), "offsets that still fit");

  // Nulls.
  for (std::size_t i = 0; i < 5; ++i) {
    rg::MeshDrawParams missing = params;
    switch (i) {
    case 0:
      missing.pipeline = nullptr;
      break;
    case 1:
      missing.layout = nullptr;
      break;
    case 2:
      missing.frame_set = nullptr;
      break;
    case 3:
      missing.mesh = nullptr;
      break;
    default:
      missing.vertex_buffer = nullptr;
      break;
    }
    context.failedWith(rg::validateMeshDraw(missing), rg::MeshDrawError::null_resource,
                       "a null member " + std::to_string(i));
  }

  // Buffers.
  rg::MeshDrawParams range = params;
  range.vertex_offset = 17;
  context.failedWith(rg::validateMeshDraw(range), rg::MeshDrawError::buffer_range_out_of_bounds,
                     "a vertex offset that is not a multiple of 4");
  range.vertex_offset = 20;
  context.failedWith(rg::validateMeshDraw(range), rg::MeshDrawError::buffer_range_out_of_bounds,
                     "vertices that run past the buffer");
  range = params;
  range.index_offset = 3;
  context.failedWith(rg::validateMeshDraw(range), rg::MeshDrawError::buffer_range_out_of_bounds,
                     "an index offset that is not a multiple of the index size");
  range.index_offset = 6;
  context.failedWith(rg::validateMeshDraw(range), rg::MeshDrawError::buffer_range_out_of_bounds,
                     "indices that run past the buffer");
  if (auto no_usage = makeBuffer(gpu, 256, vk::BufferUsageFlagBits::eTransferDst,
                                 graphics::BufferMemoryIntent::device_local)) {
    rg::MeshDrawParams usage = params;
    usage.vertex_buffer = &*no_usage;
    context.failedWith(rg::validateMeshDraw(usage), rg::MeshDrawError::buffer_usage,
                       "a vertex buffer without eVertexBuffer");
    usage = params;
    usage.index_buffer = &*no_usage;
    context.failedWith(rg::validateMeshDraw(usage), rg::MeshDrawError::buffer_usage,
                       "an index buffer without eIndexBuffer");
  }
  rg::MeshDrawParams no_index = params;
  no_index.index_buffer = nullptr;
  context.failedWith(rg::validateMeshDraw(no_index), rg::MeshDrawError::index_buffer_mismatch,
                     "an indexed mesh without an index buffer");
  graphics::MeshDrawInfo plain = info;
  plain.index_count = 0;
  plain.index_type = vk::IndexType::eNoneKHR;
  rg::MeshDrawParams extra_index = params;
  extra_index.mesh = &plain;
  context.failedWith(rg::validateMeshDraw(extra_index), rg::MeshDrawError::index_buffer_mismatch,
                     "an index buffer for a mesh that is not indexed");
  extra_index.index_buffer = nullptr;
  context.succeeded(rg::validateMeshDraw(extra_index),
                    "a mesh that is not indexed with no index buffer");
}

void pipelineAndLayoutMismatch(gpu_loop::DeviceRun &gpu) {
  auto &device = gpu.device;
  const graphics::MeshDrawInfo info = quadInfo();
  auto vertex_module = rg::createMeshShaderModule(device, rg::MeshShader::vertex_unlit);
  auto fragment_module = rg::createMeshShaderModule(device, rg::MeshShader::fragment_unlit);
  auto set_layout = graphics::createDescriptorSetLayout(
      device, *rg::meshFrameDescriptorSetLayoutDescription(rg::MeshDataPlacement::push_full));
  if (!context.succeeded(vertex_module, "vertex module") ||
      !context.succeeded(fragment_module, "fragment module") ||
      !context.succeeded(set_layout, "set layout"))
    return;
  const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*set_layout};
  auto layout = graphics::createPipelineLayout(
      device, set_layouts, *rg::meshPipelineLayoutDescription(rg::MeshDataPlacement::push_full));
  auto pool_description = graphics::descriptorPoolDescriptionFor(set_layouts, 1);
  if (!context.succeeded(layout, "pipeline layout") ||
      !context.succeeded(pool_description, "pool description"))
    return;
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!context.succeeded(pool, "descriptor pool"))
    return;
  auto set = pool->allocate(*set_layout);
  auto vertex = makeBuffer(gpu, 128, vk::BufferUsageFlagBits::eVertexBuffer,
                           graphics::BufferMemoryIntent::device_local);
  auto index = makeBuffer(gpu, 12, vk::BufferUsageFlagBits::eIndexBuffer,
                          graphics::BufferMemoryIntent::device_local);
  if (!context.succeeded(set, "descriptor set") || !vertex || !index)
    return;

  rg::MeshPipelineRequest request;
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  request.placement = rg::MeshDataPlacement::push_full;
  const auto description = rg::meshPipelineDescription(info, request);
  if (!context.succeeded(description, "description"))
    return;

  // A pipeline whose vertex input is another one (the position only, 12 bytes) is refused.
  graphics::MeshDrawInfo position_only = info;
  position_only.binding.stride = 12;
  position_only.attributes = {{0, 0, vk::Format::eR32G32B32Sfloat, 0}};
  const auto other_description = rg::meshPipelineDescription(position_only, request);
  if (context.succeeded(other_description, "position-only description")) {
    auto other = graphics::createGraphicsPipeline(device, *layout, *vertex_module, *fragment_module,
                                                  *other_description);
    if (context.succeeded(other, "the position-only pipeline")) {
      rg::MeshDrawParams params;
      params.placement = rg::MeshDataPlacement::push_full;
      params.pipeline = &*other;
      params.layout = &*layout;
      params.frame_set = &*set;
      params.mesh = &info;
      params.vertex_buffer = &*vertex;
      params.index_buffer = &*index;
      context.failedWith(rg::validateMeshDraw(params),
                         rg::MeshDrawError::pipeline_vertex_input_mismatch,
                         "a pipeline of another vertex input");
      params.mesh = &position_only;
      params.index_buffer = &*index; // the copy is still indexed
      context.succeeded(rg::validateMeshDraw(params), "the matching position-only mesh");
    }
  }
  // A pipeline of another topology is refused.
  graphics::MeshDrawInfo lines = info;
  lines.topology = vk::PrimitiveTopology::eLineList;
  const auto line_description = rg::meshPipelineDescription(lines, request);
  if (context.succeeded(line_description, "line description")) {
    auto line_pipeline = graphics::createGraphicsPipeline(device, *layout, *vertex_module,
                                                          *fragment_module, *line_description);
    if (context.succeeded(line_pipeline, "the line pipeline")) {
      rg::MeshDrawParams params;
      params.placement = rg::MeshDataPlacement::push_full;
      params.pipeline = &*line_pipeline;
      params.layout = &*layout;
      params.frame_set = &*set;
      params.mesh = &info;
      params.vertex_buffer = &*vertex;
      params.index_buffer = &*index;
      context.failedWith(rg::validateMeshDraw(params),
                         rg::MeshDrawError::pipeline_vertex_input_mismatch,
                         "a pipeline of another topology");
    }
  }

  // A layout without the 128-byte range, and one without the uniform binding.
  auto pipeline = graphics::createGraphicsPipeline(device, *layout, *vertex_module,
                                                   *fragment_module, *description);
  if (!context.succeeded(pipeline, "the pipeline"))
    return;
  graphics::PipelineLayoutDescription half;
  half.push_constant_ranges = {vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 64}};
  auto small_layout = graphics::createPipelineLayout(device, set_layouts, half);
  if (context.succeeded(small_layout, "a pipeline layout with 64 bytes")) {
    rg::MeshDrawParams params;
    params.placement = rg::MeshDataPlacement::push_full;
    params.pipeline = &*pipeline;
    params.layout = &*small_layout;
    params.frame_set = &*set;
    params.mesh = &info;
    params.vertex_buffer = &*vertex;
    params.index_buffer = &*index;
    context.failedWith(rg::validateMeshDraw(params), rg::MeshDrawError::layout_mismatch,
                       "a layout with another push-constant range");
  }
  graphics::DescriptorSetLayoutDescription storage;
  storage.bindings = {{0, vk::DescriptorType::eStorageBuffer, 1,
                       vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment}};
  auto storage_layout = graphics::createDescriptorSetLayout(device, storage);
  if (context.succeeded(storage_layout, "a storage-buffer set layout")) {
    const std::array<const graphics::DescriptorSetLayout *, 1> storage_layouts{&*storage_layout};
    auto other_layout = graphics::createPipelineLayout(
        device, storage_layouts,
        *rg::meshPipelineLayoutDescription(rg::MeshDataPlacement::push_full));
    if (context.succeeded(other_layout, "a pipeline layout with a storage buffer at set 0")) {
      rg::MeshDrawParams params;
      params.placement = rg::MeshDataPlacement::push_full;
      params.pipeline = &*pipeline;
      params.layout = &*other_layout;
      params.frame_set = &*set;
      params.mesh = &info;
      params.vertex_buffer = &*vertex;
      params.index_buffer = &*index;
      context.failedWith(rg::validateMeshDraw(params), rg::MeshDrawError::layout_mismatch,
                         "a layout whose set 0 binding 0 is not a uniform buffer");
    }
  }
}

// The other two placements with real objects: layouts with and without the application's own
// push-constant range are accepted by the device, validateMeshDraw accepts the matching params and
// refuses params whose placement the layout does not fit, and the per-draw uniform buffer is
// checked.
void placementValidation(gpu_loop::DeviceRun &gpu) {
  using rg::MeshDataPlacement;
  using rg::MeshDrawError;
  auto &device = gpu.device;
  const graphics::MeshDrawInfo info = quadInfo();
  const auto &limits = gpu.candidate.capabilities().properties.limits;
  auto vertex = makeBuffer(gpu, 128, vk::BufferUsageFlagBits::eVertexBuffer,
                           graphics::BufferMemoryIntent::device_local);
  auto index = makeBuffer(gpu, 12, vk::BufferUsageFlagBits::eIndexBuffer,
                          graphics::BufferMemoryIntent::device_local);
  const auto slot_bytes = rg::meshDrawUniformSlotBytes(
      static_cast<std::uint32_t>(limits.minUniformBufferOffsetAlignment));
  if (!vertex || !index || !context.succeeded(slot_bytes, "the slot size"))
    return;
  auto draw_buffer =
      graphics::createBuffer(gpu.allocator, *rg::meshDrawUniformBufferDescription(4, *slot_bytes));
  if (!context.succeeded(draw_buffer, "the per-draw buffer"))
    return;

  struct Rig {
    std::optional<graphics::ShaderModule> vertex_module;
    std::optional<graphics::ShaderModule> fragment_module;
    std::optional<graphics::DescriptorSetLayout> set_layout;
    std::optional<graphics::PipelineLayout> layout;
    std::optional<graphics::DescriptorPool> pool;
    std::optional<graphics::DescriptorSet> set;
    std::optional<graphics::GraphicsPipeline> pipeline;
    std::optional<graphics::Buffer> frame_buffer;
  };
  const auto build = [&](MeshDataPlacement placement,
                         std::span<const vk::PushConstantRange> application,
                         const std::string &what) -> std::optional<Rig> {
    Rig rig;
    auto vertex_module = rg::createMeshShaderModule(
        device, rg::meshVertexShaderFor(rg::MeshShading::unlit, false, placement));
    auto fragment_module = rg::createMeshShaderModule(device, rg::MeshShader::fragment_unlit);
    const auto set_description = rg::meshFrameDescriptorSetLayoutDescription(placement);
    const auto layout_description =
        rg::meshPipelineLayoutDescription(placement, application, limits.maxPushConstantsSize);
    if (!context.succeeded(vertex_module, what + ": vertex module") ||
        !context.succeeded(fragment_module, what + ": fragment module") ||
        !context.succeeded(set_description, what + ": set description") ||
        !context.succeeded(layout_description, what + ": layout description"))
      return std::nullopt;
    rig.vertex_module.emplace(std::move(*vertex_module));
    rig.fragment_module.emplace(std::move(*fragment_module));
    auto set_layout = graphics::createDescriptorSetLayout(device, *set_description);
    if (!context.succeeded(set_layout, what + ": set layout"))
      return std::nullopt;
    rig.set_layout.emplace(std::move(*set_layout));
    const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*rig.set_layout};
    auto layout = graphics::createPipelineLayout(device, set_layouts, *layout_description);
    auto pool_description = graphics::descriptorPoolDescriptionFor(set_layouts, 1);
    if (!context.succeeded(layout, what + ": pipeline layout") ||
        !context.succeeded(pool_description, what + ": pool description"))
      return std::nullopt;
    rig.layout.emplace(std::move(*layout));
    auto pool = graphics::createDescriptorPool(device, *pool_description);
    if (!context.succeeded(pool, what + ": pool"))
      return std::nullopt;
    rig.pool.emplace(std::move(*pool));
    auto set = rig.pool->allocate(*rig.set_layout);
    if (!context.succeeded(set, what + ": set"))
      return std::nullopt;
    rig.set.emplace(std::move(*set));
    auto frame =
        makeBuffer(gpu, rg::mesh_frame_uniform_bytes, vk::BufferUsageFlagBits::eUniformBuffer,
                   graphics::BufferMemoryIntent::host_sequential_write);
    if (!frame ||
        !context.succeeded(rg::updateMeshFrameDescriptor(device, *rig.set_layout, *rig.set, *frame),
                           what + ": frame descriptor"))
      return std::nullopt;
    rig.frame_buffer.emplace(std::move(*frame));
    if (placement == MeshDataPlacement::uniform &&
        !context.succeeded(
            rg::updateMeshDrawDescriptor(device, *rig.set_layout, *rig.set, *draw_buffer),
            what + ": draw descriptor"))
      return std::nullopt;
    rg::MeshPipelineRequest request;
    request.color_format = vk::Format::eR8G8B8A8Unorm;
    request.placement = placement;
    const auto description = rg::meshPipelineDescription(info, request);
    if (!context.succeeded(description, what + ": pipeline description"))
      return std::nullopt;
    auto pipeline = graphics::createGraphicsPipeline(device, *rig.layout, *rig.vertex_module,
                                                     *rig.fragment_module, *description);
    if (!context.succeeded(pipeline, what + ": pipeline"))
      return std::nullopt;
    rig.pipeline.emplace(std::move(*pipeline));
    return rig;
  };
  const auto params_for = [&](const Rig &rig, MeshDataPlacement placement) {
    rg::MeshDrawParams params;
    params.placement = placement;
    params.pipeline = &*rig.pipeline;
    params.layout = &*rig.layout;
    params.frame_set = &*rig.set;
    params.mesh = &info;
    params.vertex_buffer = &*vertex;
    params.index_buffer = &*index;
    params.draw_uniform_buffer = &*draw_buffer;
    return params;
  };

  // The application's own range next to the helper's: 16 bytes of the fragment stage after the
  // compact block, and anywhere for `uniform`.
  const std::array<vk::PushConstantRange, 1> own_compact{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 80, 16}};
  const std::array<vk::PushConstantRange, 1> own_uniform{vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 32}};
  auto compact = build(MeshDataPlacement::push_compact, own_compact, "push_compact with a range");
  auto compact_plain = build(MeshDataPlacement::push_compact, {}, "push_compact");
  auto uniform = build(MeshDataPlacement::uniform, own_uniform, "uniform with a range");
  auto full = build(MeshDataPlacement::push_full, {}, "push_full");
  if (!compact || !compact_plain || !uniform || !full)
    return;
  context.succeeded(rg::validateMeshDraw(params_for(*compact, MeshDataPlacement::push_compact)),
                    "push_compact params with the application's range in the layout");
  context.succeeded(
      rg::validateMeshDraw(params_for(*compact_plain, MeshDataPlacement::push_compact)),
      "push_compact params");
  context.succeeded(rg::validateMeshDraw(params_for(*uniform, MeshDataPlacement::uniform)),
                    "uniform params with the application's range in the layout");
  context.succeeded(rg::validateMeshDraw(params_for(*full, MeshDataPlacement::push_full)),
                    "push_full params");

  // Params whose placement the layout does not fit.
  context.failedWith(rg::validateMeshDraw(params_for(*full, MeshDataPlacement::push_compact)),
                     MeshDrawError::layout_mismatch, "push_compact params on a push_full layout");
  context.failedWith(rg::validateMeshDraw(params_for(*compact_plain, MeshDataPlacement::push_full)),
                     MeshDrawError::layout_mismatch, "push_full params on a push_compact layout");
  context.failedWith(rg::validateMeshDraw(params_for(*full, MeshDataPlacement::uniform)),
                     MeshDrawError::layout_mismatch, "uniform params on a push layout");
  context.failedWith(rg::validateMeshDraw(params_for(*uniform, MeshDataPlacement::push_full)),
                     MeshDrawError::layout_mismatch, "push_full params on a uniform layout");
  context.failedWith(rg::validateMeshDraw(params_for(*uniform, MeshDataPlacement{})),
                     MeshDrawError::invalid_request, "the placement 0");

  // A push_full layout that also has binding 1 (a dynamic uniform buffer at set 0) is not the
  // push_full layout: the extra binding is refused, so the placement cannot be mistaken.
  {
    const auto uniform_set =
        rg::meshFrameDescriptorSetLayoutDescription(MeshDataPlacement::uniform);
    const auto full_layout = rg::meshPipelineLayoutDescription(MeshDataPlacement::push_full);
    if (context.succeeded(uniform_set, "the uniform set description") &&
        context.succeeded(full_layout, "the push_full layout description")) {
      auto set_layout = graphics::createDescriptorSetLayout(device, *uniform_set);
      if (context.succeeded(set_layout, "a set layout with binding 1")) {
        const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*set_layout};
        auto layout = graphics::createPipelineLayout(device, set_layouts, *full_layout);
        if (context.succeeded(layout, "a push_full pipeline layout with binding 1")) {
          rg::MeshDrawParams odd = params_for(*full, MeshDataPlacement::push_full);
          odd.layout = &*layout;
          context.failedWith(rg::validateMeshDraw(odd), MeshDrawError::layout_mismatch,
                             "push_full params on a layout that has binding 1");
        }
      }
    }
  }

  // The per-draw buffer of the uniform placement.
  rg::MeshDrawParams params = params_for(*uniform, MeshDataPlacement::uniform);
  params.draw_uniform_offset = *slot_bytes * 3;
  context.succeeded(rg::validateMeshDraw(params), "the last slot");
  params.draw_uniform_offset = *slot_bytes * 4;
  context.failedWith(rg::validateMeshDraw(params), MeshDrawError::buffer_range_out_of_bounds,
                     "a slot beyond the buffer");
  params.draw_uniform_offset = 8;
  context.failedWith(rg::validateMeshDraw(params), MeshDrawError::buffer_range_out_of_bounds,
                     "an offset that is not a multiple of 16");
  params = params_for(*uniform, MeshDataPlacement::uniform);
  params.draw_uniform_buffer = nullptr;
  context.failedWith(rg::validateMeshDraw(params), MeshDrawError::null_resource,
                     "no per-draw buffer");
  if (auto not_uniform = makeBuffer(gpu, 1024, vk::BufferUsageFlagBits::eVertexBuffer,
                                    graphics::BufferMemoryIntent::device_local)) {
    params.draw_uniform_buffer = &*not_uniform;
    context.failedWith(rg::validateMeshDraw(params), MeshDrawError::buffer_usage,
                       "a per-draw buffer without eUniformBuffer");
  }

  // writeMeshDrawUniforms: a slot at its offset, read back through the mapping.
  rg::MeshDrawUniforms block;
  block.base_color = {0.5F, 0.25F, 0.125F, 1.0F};
  if (context.succeeded(rg::writeMeshDrawUniforms(*draw_buffer, 2, *slot_bytes, block),
                        "writeMeshDrawUniforms")) {
    const auto mapped = draw_buffer->map();
    if (context.succeeded(mapped, "map the per-draw buffer")) {
      rg::MeshDrawUniforms read{};
      std::memcpy(&read, static_cast<const std::byte *>(*mapped) + (std::size_t{2} * *slot_bytes),
                  sizeof(read));
      context.check(read.base_color == block.base_color, "slot 2 holds the block");
      context.succeeded(draw_buffer->unmap(), "unmap");
    }
  }
  context.failedWith(rg::writeMeshDrawUniforms(*draw_buffer, 4, *slot_bytes, block),
                     MeshDrawError::buffer_range_out_of_bounds, "a slot beyond the buffer");
}

// Instanced draws with real objects: the four instanced vertex blobs and the pipelines made from
// the descriptions are accepted by the device (validation layer on), the instance buffer round
// trip, and every validateMeshInstancedDraw check. What gets drawn is the test example.mesh_scene.
void instancedValidation(gpu_loop::DeviceRun &gpu) {
  auto &device = gpu.device;
  constexpr auto source = rg::MeshInstanceSource::vertex_buffer;
  const graphics::MeshDrawInfo info = quadInfo();

  for (const rg::MeshShader shader :
       {rg::MeshShader::vertex_unlit_instanced, rg::MeshShader::vertex_unlit_color_instanced,
        rg::MeshShader::vertex_lambert_instanced, rg::MeshShader::vertex_lambert_color_instanced})
    context.succeeded(rg::createMeshShaderModule(device, shader),
                      "createMeshShaderModule instanced " +
                          std::to_string(static_cast<int>(shader)));

  auto vertex_module = rg::createMeshShaderModule(
      device, rg::meshInstancedVertexShaderFor(rg::MeshShading::unlit, false, source));
  auto fragment_module =
      rg::createMeshShaderModule(device, rg::meshFragmentShaderFor(rg::MeshShading::unlit));
  auto lambert_vertex = rg::createMeshShaderModule(
      device, rg::meshInstancedVertexShaderFor(rg::MeshShading::lambert, false, source));
  auto lambert_fragment =
      rg::createMeshShaderModule(device, rg::meshFragmentShaderFor(rg::MeshShading::lambert));
  auto plain_vertex = rg::createMeshShaderModule(device, rg::MeshShader::vertex_unlit);
  if (!context.succeeded(vertex_module, "instanced vertex module") ||
      !context.succeeded(fragment_module, "fragment module") ||
      !context.succeeded(lambert_vertex, "instanced lambert vertex module") ||
      !context.succeeded(lambert_fragment, "lambert fragment module") ||
      !context.succeeded(plain_vertex, "plain vertex module"))
    return;

  auto set_layout = graphics::createDescriptorSetLayout(
      device, *rg::meshInstancedFrameDescriptorSetLayoutDescription(source));
  if (!context.succeeded(set_layout, "instanced set layout"))
    return;
  const std::array<const graphics::DescriptorSetLayout *, 1> set_layouts{&*set_layout};
  auto layout = graphics::createPipelineLayout(device, set_layouts,
                                               *rg::meshInstancedPipelineLayoutDescription(source));
  if (!context.succeeded(layout, "instanced pipeline layout"))
    return;
  // The application's own push constants next to the (absent) helper range: a layout the device
  // accepts and the recorder will take.
  const std::array<vk::PushConstantRange, 2> own{
      vk::PushConstantRange{vk::ShaderStageFlagBits::eVertex, 0, 64},
      vk::PushConstantRange{vk::ShaderStageFlagBits::eFragment, 64, 64}};
  auto own_layout = graphics::createPipelineLayout(
      device, set_layouts, *rg::meshInstancedPipelineLayoutDescription(source, own));
  context.succeeded(own_layout, "instanced pipeline layout with the application's ranges");
  auto pool_description = graphics::descriptorPoolDescriptionFor(set_layouts, 1);
  if (!context.succeeded(pool_description, "pool description"))
    return;
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!context.succeeded(pool, "descriptor pool"))
    return;
  auto set = pool->allocate(*set_layout);
  if (!context.succeeded(set, "descriptor set"))
    return;
  auto frame =
      makeBuffer(gpu, rg::mesh_frame_uniform_bytes, vk::BufferUsageFlagBits::eUniformBuffer,
                 graphics::BufferMemoryIntent::host_sequential_write);
  if (!frame || !context.succeeded(rg::updateMeshFrameDescriptor(device, *set_layout, *set, *frame),
                                   "updateMeshFrameDescriptor"))
    return;

  rg::MeshInstancedPipelineRequest request;
  request.source = source;
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  const auto description = rg::meshInstancedPipelineDescription(info, request);
  if (!context.succeeded(description, "meshInstancedPipelineDescription"))
    return;
  auto pipeline = graphics::createGraphicsPipeline(device, *layout, *vertex_module,
                                                   *fragment_module, *description);
  if (!context.succeeded(pipeline, "the instanced unlit pipeline"))
    return;
  // Other presets are accepted by the device: lambert, alpha-blended with depth, another binding.
  rg::MeshInstancedPipelineRequest lit = request;
  lit.shading = rg::MeshShading::lambert;
  lit.blend = rg::MeshBlend::alpha_blended;
  lit.depth_format = vk::Format::eD16Unorm;
  if (const auto lit_description = rg::meshInstancedPipelineDescription(info, lit);
      context.succeeded(lit_description, "lambert instanced description"))
    context.succeeded(graphics::createGraphicsPipeline(device, *layout, *lambert_vertex,
                                                       *lambert_fragment, *lit_description),
                      "the lambert alpha-blended instanced pipeline");
  rg::MeshInstancedPipelineRequest elsewhere = request;
  elsewhere.instance_binding = 3;
  auto elsewhere_pipeline = [&]() -> std::optional<graphics::GraphicsPipeline> {
    const auto elsewhere_description = rg::meshInstancedPipelineDescription(info, elsewhere);
    if (!context.succeeded(elsewhere_description, "description with instance binding 3"))
      return std::nullopt;
    auto made = graphics::createGraphicsPipeline(device, *layout, *vertex_module, *fragment_module,
                                                 *elsewhere_description);
    if (!context.succeeded(made, "the pipeline with instance binding 3"))
      return std::nullopt;
    return std::move(*made);
  }();

  // The instance buffer: description, then the round trip.
  const auto instance_description = rg::meshInstanceBufferDescription(source, 10);
  if (!context.succeeded(instance_description, "meshInstanceBufferDescription"))
    return;
  auto instances = graphics::createBuffer(gpu.allocator, *instance_description);
  if (!context.succeeded(instances, "an instance buffer"))
    return;
  std::array<rg::MeshInstance, 3> three{};
  for (std::size_t i = 0; i < three.size(); ++i) {
    three[i].model[12] = static_cast<float>(i) + 0.5F;
    three[i].base_color = {static_cast<float>(i), 0.5F, 0.25F, 1.0F};
  }
  context.check(!instances->mapped(), "the new instance buffer is not mapped");
  if (context.succeeded(rg::writeMeshInstances(*instances, 2, three), "write instances 2 to 4")) {
    context.check(!instances->mapped(), "a buffer that was not mapped is unmapped again");
    const auto mapped = instances->map();
    if (context.succeeded(mapped, "map to read back")) {
      std::array<rg::MeshInstance, 3> read{};
      std::memcpy(read.data(), static_cast<const std::byte *>(*mapped) + (std::size_t{2} * 80),
                  sizeof(read));
      context.check(read[0].model == three[0].model && read[1].base_color == three[1].base_color &&
                        read[2].model == three[2].model,
                    "the bytes written are the instances, from element 2");
      context.succeeded(instances->unmap(), "unmap");
    }
    // A buffer the application mapped stays mapped.
    if (context.succeeded(instances->map(), "map")) {
      context.succeeded(rg::writeMeshInstances(*instances, 0, std::span{three}.first(1)),
                        "write into a mapped buffer");
      context.check(instances->mapped(), "a buffer the application mapped stays mapped");
      context.succeeded(instances->unmap(), "unmap");
    }
  }
  context.failedWith(rg::writeMeshInstances(*instances, 8, three),
                     rg::MeshDrawError::buffer_range_out_of_bounds, "instances beyond the buffer");
  context.succeeded(rg::writeMeshInstances(*instances, 10, {}), "an empty write at the end");
  graphics::Buffer moved = std::move(*instances);
  context.failedWith(rg::writeMeshInstances(*instances, 0, three), rg::MeshDrawError::null_resource,
                     "a moved-from instance buffer");
  instances.emplace(std::move(moved));

  auto vertex =
      makeBuffer(gpu, 4 * 32 + 16,
                 vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst,
                 graphics::BufferMemoryIntent::device_local);
  auto index = makeBuffer(
      gpu, 6 * 2 + 4, vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst,
      graphics::BufferMemoryIntent::device_local);
  if (!vertex || !index)
    return;

  rg::MeshInstancedDrawParams params;
  params.pipeline = &*pipeline;
  params.layout = &*layout;
  params.frame_set = &*set;
  params.mesh = &info;
  params.vertex_buffer = &*vertex;
  params.index_buffer = &*index;
  params.source = source;
  params.instance_buffer = &*instances;
  params.instance_count = 10;
  context.succeeded(rg::validateMeshInstancedDraw(params), "the matching arguments");

  // Ranges: the elements first_instance .. first_instance + count - 1 counted from the offset.
  rg::MeshInstancedDrawParams ranged = params;
  ranged.instance_offset = 4;
  ranged.instance_count = 9;
  context.succeeded(rg::validateMeshInstancedDraw(ranged), "nine instances from offset 4 fit");
  ranged.instance_count = 10;
  context.failedWith(rg::validateMeshInstancedDraw(ranged),
                     rg::MeshDrawError::buffer_range_out_of_bounds,
                     "ten instances from offset 4 run past the buffer");
  ranged = params;
  ranged.instance_count = 11;
  context.failedWith(rg::validateMeshInstancedDraw(ranged),
                     rg::MeshDrawError::buffer_range_out_of_bounds, "eleven instances of ten");
  ranged.first_instance = 5;
  ranged.instance_count = 5;
  context.succeeded(rg::validateMeshInstancedDraw(ranged), "first_instance 5 and five instances");
  ranged.instance_count = 6;
  context.failedWith(rg::validateMeshInstancedDraw(ranged),
                     rg::MeshDrawError::buffer_range_out_of_bounds,
                     "first_instance 5 and six instances: the elements before it must exist");
  ranged.first_instance = 0xFFFFFFFFU;
  ranged.instance_count = 0xFFFFFFFFU;
  context.failedWith(rg::validateMeshInstancedDraw(ranged),
                     rg::MeshDrawError::buffer_range_out_of_bounds,
                     "the largest first_instance and count do not overflow the check");
  ranged = params;
  ranged.instance_offset = 2;
  context.failedWith(rg::validateMeshInstancedDraw(ranged),
                     rg::MeshDrawError::buffer_range_out_of_bounds,
                     "an instance offset that is not a multiple of 4");
  ranged = params;
  ranged.instance_count = 0;
  context.failedWith(rg::validateMeshInstancedDraw(ranged), rg::MeshDrawError::invalid_request,
                     "no instances");
  ranged = params;
  ranged.source = std::bit_cast<rg::MeshInstanceSource>(std::uint8_t{0});
  context.failedWith(rg::validateMeshInstancedDraw(ranged), rg::MeshDrawError::invalid_request,
                     "no instance source");
  ranged.source = std::bit_cast<rg::MeshInstanceSource>(std::uint8_t{2});
  context.failedWith(rg::validateMeshInstancedDraw(ranged), rg::MeshDrawError::invalid_request,
                     "the reserved storage_buffer value");

  // Nulls.
  for (std::size_t i = 0; i < 6; ++i) {
    rg::MeshInstancedDrawParams missing = params;
    switch (i) {
    case 0:
      missing.pipeline = nullptr;
      break;
    case 1:
      missing.layout = nullptr;
      break;
    case 2:
      missing.frame_set = nullptr;
      break;
    case 3:
      missing.mesh = nullptr;
      break;
    case 4:
      missing.vertex_buffer = nullptr;
      break;
    default:
      missing.instance_buffer = nullptr;
      break;
    }
    context.failedWith(rg::validateMeshInstancedDraw(missing), rg::MeshDrawError::null_resource,
                       "a null member " + std::to_string(i));
  }
  context.failedWith(rg::validateMeshInstancedDraw({}), rg::MeshDrawError::null_resource,
                     "a default MeshInstancedDrawParams");

  // The instance buffer's usage, and the mesh's own buffers as for a non-instanced draw.
  if (auto no_usage = makeBuffer(gpu, 800, vk::BufferUsageFlagBits::eTransferDst,
                                 graphics::BufferMemoryIntent::device_local)) {
    rg::MeshInstancedDrawParams usage = params;
    usage.instance_buffer = &*no_usage;
    context.failedWith(rg::validateMeshInstancedDraw(usage), rg::MeshDrawError::buffer_usage,
                       "an instance buffer without eVertexBuffer");
    usage = params;
    usage.vertex_buffer = &*no_usage;
    context.failedWith(rg::validateMeshInstancedDraw(usage), rg::MeshDrawError::buffer_usage,
                       "a vertex buffer without eVertexBuffer");
  }
  rg::MeshInstancedDrawParams no_index = params;
  no_index.index_buffer = nullptr;
  context.failedWith(rg::validateMeshInstancedDraw(no_index),
                     rg::MeshDrawError::index_buffer_mismatch,
                     "an indexed mesh without an index buffer");

  // The instance binding.
  rg::MeshInstancedDrawParams binding = params;
  binding.instance_binding = 0;
  context.failedWith(rg::validateMeshInstancedDraw(binding), rg::MeshDrawError::invalid_request,
                     "the instance binding is the mesh's binding");
  binding.instance_binding = 3;
  context.failedWith(rg::validateMeshInstancedDraw(binding),
                     rg::MeshDrawError::pipeline_vertex_input_mismatch,
                     "the pipeline's instance binding is 1, the params say 3");
  if (elsewhere_pipeline) {
    binding.pipeline = &*elsewhere_pipeline;
    context.succeeded(rg::validateMeshInstancedDraw(binding),
                      "a pipeline made for instance binding 3");
    binding.instance_binding = 1;
    context.failedWith(rg::validateMeshInstancedDraw(binding),
                       rg::MeshDrawError::pipeline_vertex_input_mismatch,
                       "a pipeline made for binding 3 with params saying 1");
  }

  // The pipeline: a non-instanced pipeline, or one for another mesh, is refused.
  rg::MeshPipelineRequest plain_request;
  plain_request.placement = rg::MeshDataPlacement::push_full;
  plain_request.color_format = vk::Format::eR8G8B8A8Unorm;
  const auto plain_description = rg::meshPipelineDescription(info, plain_request);
  auto plain_set_layout = graphics::createDescriptorSetLayout(
      device, *rg::meshFrameDescriptorSetLayoutDescription(rg::MeshDataPlacement::push_full));
  if (context.succeeded(plain_description, "plain description") &&
      context.succeeded(plain_set_layout, "plain set layout")) {
    const std::array<const graphics::DescriptorSetLayout *, 1> plain_layouts{&*plain_set_layout};
    auto plain_layout = graphics::createPipelineLayout(
        device, plain_layouts,
        *rg::meshPipelineLayoutDescription(rg::MeshDataPlacement::push_full));
    if (context.succeeded(plain_layout, "plain pipeline layout")) {
      auto plain_pipeline = graphics::createGraphicsPipeline(device, *plain_layout, *plain_vertex,
                                                             *fragment_module, *plain_description);
      if (context.succeeded(plain_pipeline, "a non-instanced pipeline")) {
        rg::MeshInstancedDrawParams plain = params;
        plain.pipeline = &*plain_pipeline;
        context.failedWith(rg::validateMeshInstancedDraw(plain),
                           rg::MeshDrawError::pipeline_vertex_input_mismatch,
                           "a pipeline without the instance stream");
        // The layout of the push_full placement has only binding 0 in set 0, so it is accepted
        // (its push-constant range is the application's business here).
        plain = params;
        plain.layout = &*plain_layout;
        context.succeeded(rg::validateMeshInstancedDraw(plain),
                          "a layout with binding 0 and a push-constant range");
      }
    }
  }
  graphics::MeshDrawInfo other = info;
  other.attributes.pop_back();
  rg::MeshInstancedDrawParams other_mesh = params;
  other_mesh.mesh = &other;
  context.failedWith(rg::validateMeshInstancedDraw(other_mesh),
                     rg::MeshDrawError::pipeline_vertex_input_mismatch,
                     "a mesh whose vertex input is not the pipeline's");
  graphics::MeshDrawInfo clashing = info;
  clashing.attributes.push_back({7, 0, vk::Format::eR32Sfloat, 28});
  other_mesh.mesh = &clashing;
  context.failedWith(rg::validateMeshInstancedDraw(other_mesh),
                     rg::MeshDrawError::invalid_mesh_info,
                     "a mesh attribute at location 7, which the instance stream uses");

  // The layout: the one of the `uniform` placement has binding 1; the application's ranges are
  // fine.
  auto uniform_set_layout = graphics::createDescriptorSetLayout(
      device, *rg::meshFrameDescriptorSetLayoutDescription(rg::MeshDataPlacement::uniform));
  if (context.succeeded(uniform_set_layout, "uniform set layout")) {
    const std::array<const graphics::DescriptorSetLayout *, 1> uniform_layouts{
        &*uniform_set_layout};
    auto uniform_layout = graphics::createPipelineLayout(
        device, uniform_layouts,
        *rg::meshPipelineLayoutDescription(rg::MeshDataPlacement::uniform));
    if (context.succeeded(uniform_layout, "uniform pipeline layout")) {
      rg::MeshInstancedDrawParams uniform = params;
      uniform.layout = &*uniform_layout;
      context.failedWith(rg::validateMeshInstancedDraw(uniform), rg::MeshDrawError::layout_mismatch,
                         "the layout of the uniform placement (binding 1) is not an instanced one");
    }
  }
  auto empty_layout = graphics::createPipelineLayout(device, {}, {});
  if (context.succeeded(empty_layout, "a pipeline layout without sets")) {
    rg::MeshInstancedDrawParams empty = params;
    empty.layout = &*empty_layout;
    context.failedWith(rg::validateMeshInstancedDraw(empty), rg::MeshDrawError::layout_mismatch,
                       "a layout without set 0");
  }
  if (own_layout) {
    rg::MeshInstancedDrawParams with_own = params;
    with_own.layout = &*own_layout;
    context.succeeded(rg::validateMeshInstancedDraw(with_own),
                      "a layout with the application's own push-constant ranges");
  }
}

gpu_loop::DeviceOutcome exercise(gpu_loop::DeviceRun &run) {
  const int failures_before = context.failures;
  shaderModules(run);
  frameUniformBuffer(run);
  drawValidation(run);
  pipelineAndLayoutMismatch(run);
  placementValidation(run);
  instancedValidation(run);
  return context.failures == failures_before ? gpu_loop::DeviceOutcome::passed
                                             : gpu_loop::DeviceOutcome::failed;
}

} // namespace

int main() {
  const int status = gpu_loop::runOnEveryDevice(
      {test_name, "mesh_draw", "terreate-rendering-graphics-mesh-draw"}, exercise);
  if (status == EXIT_SUCCESS && context.failures != 0)
    return EXIT_FAILURE;
  return status;
}
