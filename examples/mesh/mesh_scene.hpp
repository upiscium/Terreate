// The GPU side of examples/mesh, without a window: everything that does not depend on the size of
// the Swapchain. It is shared by the example (main.cpp, which owns the window, the Swapchain and
// the frame loop) and by an offscreen CTest that draws the same scene into an image on every
// device, so that the gate runs this code even where no window system exists.
//
// What a Scene does, in the order of docs/architecture/rendering_graphics.md ("Drawing meshes"):
//   1. makes five procedural meshes with Asset's generators (a box, a sphere, a plane, a quad and a
//      quad that carries a vertex colour) and uploads them (asset_graphics::uploadMeshBlocking:
//      the upload happens once, before the frame loop, so waiting for it is the simple choice;
//      textured_quad's retirement-queue upload is the non-blocking alternative), keeping only the
//      buffers and the small graphics::MeshDrawInfo (asset_graphics::meshDrawInfo) of each;
//   2. creates the shader modules, the descriptor set layout, the pipeline layout, a descriptor
//      pool with one set and one uniform buffer per frame slot (updateMeshFrameDescriptor) and the
//      four pipelines (meshPipelineDescription + graphics::createGraphicsPipeline): unlit, unlit
//      with the vertex colour, lambert, and unlit alpha-blended;
//   3. per frame, writes the frame uniforms of a rendering::View, the directional light and the
//      ambient colour into the slot's buffer (writeMeshFrameUniforms) and records one
//      recordMeshDraw per item into the application's own rendering scope, in the application's
//      order: opaque items first, the see-through one last.
//   4. optionally (SceneOptions): a grid of twelve boxes drawn with ONE instanced draw
//      (recordMeshInstancedDraw; the per-instance model matrix and colour travel in a second vertex
//      binding, packed with meshInstance and written with writeMeshInstances), or, as a reference,
//      the same boxes as twelve separate non-instanced draws; and up to three see-through panes
//      whose draw order the application computes each frame: the view-space depth of each pane
//      (rendering::viewDepth) and a stable back-to-front sort of the indices
//      (rendering::sortByDepth).
// It never begins rendering, sets no viewport or scissor, records no barrier, submits nothing and
// waits for nothing except the one upload: those stay with the caller.
#ifndef TERREATE_EXAMPLES_MESH_MESH_SCENE_HPP
#define TERREATE_EXAMPLES_MESH_MESH_SCENE_HPP

#include <terreate/asset/mesh_data.hpp>
#include <terreate/asset/primitives.hpp>
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/mesh_draw_info.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/integration/asset_graphics/mesh_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>
#include <terreate/rendering/depth_sort.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mesh_example {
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

/// The clear colour of the colour attachment (linear, as written to an UNORM target).
inline constexpr std::array<float, 4> clear_color{0.10F, 0.12F, 0.16F, 1.0F};

/// The camera: a perspective view of the origin from above and in front, `eLess` depth in 0..1.
inline constexpr rendering::Vec3 camera_eye{0.0F, 2.2F, 5.0F};
inline constexpr rendering::Vec3 camera_target{0.0F, 0.0F, 0.0F};
inline constexpr float camera_fov_y = 0.7853981634F; // 45 degrees
inline constexpr float camera_near = 0.1F;
inline constexpr float camera_far = 50.0F;

/// The one directional light and the ambient colour of every lambert item.
inline constexpr rendering::Vec3 light_color{1.0F, 0.9F, 0.8F};
inline constexpr float light_intensity = 0.8F;
inline constexpr rendering::Vec3 ambient_color{0.12F, 0.12F, 0.14F};

/// The light, travelling from the upper right front towards the lower left back (unit length).
[[nodiscard]] inline auto sceneLight() -> rendering::DirectionalLight {
  const float x = -0.5F;
  const float y = -1.0F;
  const float z = -0.6F;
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

/// Which pipeline draws an item.
enum class Look : std::uint8_t {
  unlit,       ///< `MeshShading::unlit`, opaque, the mesh's colour not read.
  unlit_color, ///< `MeshShading::unlit` with `vertex_color`, opaque.
  lambert,     ///< `MeshShading::lambert`, opaque.
  unlit_alpha, ///< `MeshShading::unlit`, `MeshBlend::alpha_blended`.
};
inline constexpr std::size_t look_count = 4;

/// Which mesh an item draws.
enum class Shape : std::uint8_t { box, sphere, plane, quad, colored_quad };
inline constexpr std::size_t shape_count = 5;

/// One draw: a mesh, how it is drawn, where it is and its base colour.
struct Item {
  Shape shape = Shape::box;
  Look look = Look::unlit;
  rendering::Transform transform{};
  std::array<float, 4> base_color{1.0F, 1.0F, 1.0F, 1.0F};
};

/// A quaternion (x, y, z, w) of a rotation of `yaw` about +Y followed by `pitch` about +X
/// (the pitch is applied first to the model).
[[nodiscard]] inline auto yawPitch(float yaw, float pitch) -> rendering::Quat {
  const float sy = std::sin(yaw * 0.5F);
  const float cy = std::cos(yaw * 0.5F);
  const float sp = std::sin(pitch * 0.5F);
  const float cp = std::cos(pitch * 0.5F);
  // q = qy * qx with qy = (0, sy, 0, cy) and qx = (sp, 0, 0, cp).
  return {cy * sp, sy * cp, -sy * sp, cy * cp};
}

/// How many see-through panes the scene has (SceneOptions::panes).
enum class Panes : std::uint8_t {
  none,  ///< none at all: the reference for what lies behind them.
  one,   ///< the single red pane in front (the scene as it was).
  three, ///< three overlapping panes, drawn far to near by the per-frame sort.
};

/// How the grid of boxes is drawn (SceneOptions::grid).
enum class GridDraw : std::uint8_t {
  none,      ///< no grid: the scene is the five items only.
  instanced, ///< twelve boxes in ONE instanced draw (MeshInstanceSource::vertex_buffer).
  separate,  ///< the same twelve boxes as twelve separate non-instanced draws (the reference).
};

inline constexpr std::size_t grid_columns = 6;
inline constexpr std::size_t grid_rows = 2;
inline constexpr std::size_t grid_count = grid_columns * grid_rows;

/// One box of the grid: where it is and its base colour.
struct GridCell {
  rendering::Transform transform{};
  std::array<float, 4> base_color{1.0F, 1.0F, 1.0F, 1.0F};
};

/// The grid at `seconds`: two rows (z = 1.3 and 2.0) of six boxes on the ground (y = -0.5), three
/// on each side of the middle (|x| from 1.1 to 1.9), where nothing else of the scene is in front of
/// them and the see-through panes (|x| < 0.6) are not: the cells have different heights, a
/// non-uniform scale (so that the normal matrix is not the model's rotation), different colours
/// and a yaw that follows the time. The same numbers feed the instance buffer and the separate
/// draws.
[[nodiscard]] inline auto gridCells(float seconds) -> std::vector<GridCell> {
  constexpr std::array<std::array<float, 3>, 6> palette{{{0.90F, 0.30F, 0.20F},
                                                         {0.20F, 0.70F, 0.30F},
                                                         {0.30F, 0.40F, 0.90F},
                                                         {0.90F, 0.80F, 0.20F},
                                                         {0.70F, 0.30F, 0.80F},
                                                         {0.20F, 0.80F, 0.80F}}};
  std::vector<GridCell> cells;
  for (std::size_t row = 0; row < grid_rows; ++row) {
    for (std::size_t column = 0; column < grid_columns; ++column) {
      const float height = 0.25F + (0.06F * static_cast<float>(column));
      const float shade = row == 0 ? 1.0F : 0.75F;
      GridCell cell;
      constexpr std::array<float, grid_columns> columns_x{-1.9F, -1.5F, -1.1F, 1.1F, 1.5F, 1.9F};
      cell.transform.translation = {columns_x[column], -0.5F + (0.5F * height),
                                    row == 0 ? 1.3F : 2.0F};
      cell.transform.rotation =
          yawPitch((0.35F * static_cast<float>(column)) + (0.6F * seconds), 0.0F);
      cell.transform.scale = {0.25F, height, 0.25F};
      cell.base_color = {palette[column][0] * shade, palette[column][1] * shade,
                         palette[column][2] * shade, 1.0F};
      cells.push_back(cell);
    }
  }
  return cells;
}

/// The items of the scene at `seconds`: the lit box turns, everything else stands still. The order
/// is the draw order of the opaque items (the box BEFORE the ground it stands on, so that it is
/// the depth test that hides the ground behind it); the alpha-blended items are drawn after all of
/// them, in the order the Scene sorts them each frame (far to near). `Panes::three` adds two more
/// see-through quads next to the one in front, listed in an order that is NOT the depth order, so
/// that the sort is what makes the picture right; `Panes::none` leaves out the one in front too;
/// `separate_grid` adds the grid as separate non-instanced items.
[[nodiscard]] inline auto sceneItems(float seconds, Panes panes, bool separate_grid)
    -> std::vector<Item> {
  std::vector<Item> items;
  items.push_back(
      {Shape::box,
       Look::lambert,
       {{-1.3F, 0.0F, 0.0F}, yawPitch(0.5F + (0.8F * seconds), 0.4F), {1.0F, 1.0F, 1.0F}},
       {0.80F, 0.45F, 0.20F, 1.0F}});
  items.push_back({Shape::sphere,
                   Look::unlit,
                   {{1.3F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.2F, 1.2F, 1.2F}},
                   {0.20F, 0.60F, 0.90F, 1.0F}});
  items.push_back({Shape::plane,
                   Look::lambert,
                   {{0.0F, -0.5F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
                   {0.75F, 0.75F, 0.75F, 1.0F}});
  items.push_back({Shape::colored_quad,
                   Look::unlit_color,
                   {{0.0F, 1.2F, 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
                   {1.0F, 1.0F, 1.0F, 1.0F}});
  if (panes != Panes::none)
    items.push_back({Shape::quad,
                     Look::unlit_alpha,
                     {{0.0F, 0.2F, 1.5F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
                     {1.0F, 0.20F, 0.20F, 0.5F}});
  if (panes == Panes::three) {
    // Listed after the red pane although it is farther: the sort, not this order, decides.
    items.push_back({Shape::quad,
                     Look::unlit_alpha,
                     {{0.20F, -0.143F, 0.9F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
                     {0.20F, 0.30F, 1.0F, 0.5F}});
    // The nearest one, listed last: an unsorted order would blend it in the right place by luck.
    // (The red pane is the middle one, so the unsorted order is red, blue, green.)
    items.push_back({Shape::quad,
                     Look::unlit_alpha,
                     {{-0.20F, 0.486F, 2.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {1.0F, 1.0F, 1.0F}},
                     {0.20F, 0.90F, 0.20F, 0.5F}});
  }
  if (separate_grid) {
    for (const GridCell &cell : gridCells(seconds))
      items.push_back({Shape::box, Look::lambert, cell.transform, cell.base_color});
  }
  return items;
}

/// The vertex colours of the coloured quad, in the vertex order of `asset::quad` (top-left,
/// top-right, bottom-left, bottom-right), before the base colour multiplies them.
inline constexpr std::array<std::array<float, 4>, 4> corner_colors{{
    {1.0F, 0.0F, 0.0F, 1.0F},
    {0.0F, 1.0F, 0.0F, 1.0F},
    {0.0F, 0.0F, 1.0F, 1.0F},
    {1.0F, 1.0F, 0.0F, 1.0F},
}};

/// A mesh on the GPU: what a draw needs, nothing of the CPU mesh it came from.
struct GpuMesh {
  graphics::MeshDrawInfo info{};
  std::optional<ag::MeshBuffers> buffers{};
};

/// What the application decides when it makes a Scene (nothing here has a default that hides a
/// decision: the placement is required).
struct SceneOptions {
  /// Where the per-draw data lives (`MeshDataPlacement`): REQUIRED, 0 is invalid. `push_full` is
  /// the simplest; `push_compact` leaves 48 push-constant bytes to the application (the vertex
  /// shader computes the normal matrix); `uniform` leaves all of them (a dynamic uniform buffer
  /// holds the per-draw data).
  rg::MeshDataPlacement placement{};
  /// `VkPhysicalDeviceLimits::minUniformBufferOffsetAlignment` of the device: the size of a slot of
  /// the per-draw buffer is rounded up to it (read only for `uniform`).
  std::uint32_t uniform_offset_alignment = 0;
  /// `VkPhysicalDeviceLimits::maxPushConstantsSize` of the device (128 is guaranteed).
  std::uint32_t max_push_constants_size = 128;
  /// A push-constant range of the APPLICATION's own, added to the pipeline layout next to the
  /// helper's (for `push_compact`, in a stage the helper's range does not have, and `uniform`;
  /// `push_full` has no room). The scene writes zeros
  /// to it before each draw only to show the two coexist; a custom shader would read it.
  std::optional<vk::PushConstantRange> application_push_range{};
  /// The grid of boxes: `none` (the five items only), `instanced` (one instanced draw of twelve
  /// boxes) or `separate` (the same boxes as twelve non-instanced draws, for comparison).
  GridDraw grid = GridDraw::none;
  /// The see-through panes: `one` (the scene as it was), `three` (they overlap and are drawn far to
  /// near by the per-frame sort) or `none` (the reference for what is behind them).
  Panes panes = Panes::one;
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
  /// (one per frame in flight). The allocator, the device and the queue must outlive the scene.
  [[nodiscard]] static auto create(graphics::Device &device, const graphics::Allocator &allocator,
                                   graphics::Queue queue, vk::Format color_format,
                                   vk::Format depth_format, std::uint32_t frame_slots,
                                   const SceneOptions &options) -> terreate::Result<Scene>;

  /// The pipelines depend on the attachment formats only: rebuild them when the format of the
  /// Swapchain (or of the depth image) changes. No frame that uses the old ones may be in flight.
  [[nodiscard]] auto rebuildPipelines(const graphics::Device &device, vk::Format color_format,
                                      vk::Format depth_format) -> terreate::Result<void>;

  /// Sets the time of the animation (the box's turn); the draw order never changes. Call it BEFORE
  /// `updateFrame` of the frame: for the `uniform` placement the per-draw blocks are written there.
  void setTime(float seconds) { rebuildItems(seconds); }

  /// The frame uniforms of `view`, the scene's light and its ambient colour.
  [[nodiscard]] static auto frameUniforms(const rendering::View &view)
      -> terreate::Result<rg::MeshFrameUniforms> {
    return rg::meshFrameUniforms(view, sceneLight(), ambient_color);
  }

  /// Writes the frame uniforms of `view` into the buffer of `slot`. The GPU must not be reading
  /// that buffer (wait for the fence of the frame that used the slot last).
  [[nodiscard]] auto updateFrame(std::uint32_t slot, const rendering::View &view)
      -> terreate::Result<void>;

  /// Records the draws of every item into `scope` (the caller's rendering scope, with its viewport
  /// and scissor set), reading the frame uniforms of `slot`.
  [[nodiscard]] auto recordDraws(const graphics::Device &device,
                                 const graphics::CommandBuffer &command,
                                 const graphics::RenderingScope &scope, std::uint32_t slot) const
      -> terreate::Result<void>;

  [[nodiscard]] auto items() const noexcept -> std::span<const Item> { return items_; }
  /// The indices of `items()` in the order `recordDraws` draws them: the opaque ones in item
  /// order, then (after the instanced grid, if any) the alpha-blended ones, far to near as of the
  /// last `updateFrame`.
  [[nodiscard]] auto opaqueOrder() const noexcept -> std::span<const std::uint32_t> {
    return opaque_;
  }
  [[nodiscard]] auto alphaOrder() const noexcept -> std::span<const std::uint32_t> {
    return alpha_;
  }
  [[nodiscard]] auto gridDraw() const noexcept -> GridDraw { return grid_; }
  [[nodiscard]] auto mesh(Shape shape) const noexcept -> const GpuMesh & {
    return meshes_[static_cast<std::size_t>(shape)];
  }

private:
  Scene() = default;

  void rebuildItems(float seconds);
  [[nodiscard]] auto recordItem(const graphics::Device &device,
                                const graphics::CommandBuffer &command,
                                const graphics::RenderingScope &scope, std::uint32_t slot,
                                std::uint32_t index) const -> terreate::Result<void>;
  [[nodiscard]] auto recordGrid(const graphics::Device &device,
                                const graphics::CommandBuffer &command,
                                const graphics::RenderingScope &scope, std::uint32_t slot) const
      -> terreate::Result<void>;
  [[nodiscard]] auto uploadMeshes(const graphics::Device &device,
                                  const graphics::Allocator &allocator, graphics::Queue queue)
      -> terreate::Result<void>;
  [[nodiscard]] auto createPipelineState(graphics::Device &device,
                                         const graphics::Allocator &allocator,
                                         std::uint32_t frame_slots, const SceneOptions &options)
      -> terreate::Result<void>;

  GridDraw grid_ = GridDraw::none;
  Panes panes_ = Panes::one;
  std::vector<Item> items_{sceneItems(0.0F, Panes::one, false)};
  std::vector<GridCell> cells_{};
  // The draw order: opaque items, then the grid (instanced), then the see-through items far to
  // near.
  std::vector<std::uint32_t> opaque_{};
  std::vector<std::uint32_t> alpha_{};
  std::array<GpuMesh, shape_count> meshes_{};
  // Declared so that destruction goes from the pipelines to the layouts and modules they were made
  // from, and from the sets to their pool.
  std::optional<graphics::ShaderModule> vertex_unlit_{};
  std::optional<graphics::ShaderModule> vertex_unlit_color_{};
  std::optional<graphics::ShaderModule> vertex_lambert_{};
  std::optional<graphics::ShaderModule> vertex_lambert_instanced_{};
  std::optional<graphics::ShaderModule> fragment_unlit_{};
  std::optional<graphics::ShaderModule> fragment_lambert_{};
  std::optional<graphics::DescriptorSetLayout> set_layout_{};
  std::optional<graphics::PipelineLayout> pipeline_layout_{};
  std::optional<graphics::DescriptorPool> descriptor_pool_{};
  std::vector<graphics::Buffer> frame_buffers_{};
  std::vector<graphics::DescriptorSet> frame_sets_{};
  // The `uniform` placement: one per-draw buffer per frame slot, a slot of `slot_bytes_` per item.
  std::vector<graphics::Buffer> draw_buffers_{};
  rg::MeshDataPlacement placement_{};
  std::uint32_t slot_bytes_ = 0;
  std::optional<vk::PushConstantRange> application_push_range_{};
  std::array<std::optional<graphics::GraphicsPipeline>, look_count> pipelines_{};
  // The instanced grid: its own set layout (the frame uniforms only), pipeline layout, one set per
  // frame slot over the SAME frame uniform buffer, one instance buffer per frame slot (the
  // instances turn with the time, so they are rewritten each frame) and one pipeline.
  std::optional<graphics::DescriptorSetLayout> instanced_set_layout_{};
  std::optional<graphics::PipelineLayout> instanced_pipeline_layout_{};
  std::vector<graphics::DescriptorSet> instanced_frame_sets_{};
  std::vector<graphics::Buffer> instance_buffers_{};
  std::optional<graphics::GraphicsPipeline> instanced_pipeline_{};
};

namespace detail {

[[nodiscard]] inline auto makeShape(Shape shape) -> terreate::Result<asset::MeshData> {
  switch (shape) {
  case Shape::box:
    return asset::box({.width = 1.0F, .height = 1.0F, .depth = 1.0F});
  case Shape::sphere:
    return asset::uvSphere({.radius = 0.5F, .segments = 48, .rings = 24});
  case Shape::plane:
    return asset::plane({.width = 6.0F, .depth = 6.0F});
  case Shape::quad:
    return asset::quad({.width = 0.8F, .height = 0.6F});
  case Shape::colored_quad: {
    // The quad of Asset's generators has no colour: add one stream, a different colour per
    // vertex. The default attribute bindings then put it at location 3.
    auto colored = asset::quad({.width = 0.8F, .height = 0.6F});
    if (!colored)
      return colored;
    std::vector<float> colors;
    for (const auto &color : corner_colors)
      colors.insert(colors.end(), color.begin(), color.end());
    auto stream = asset::makeAttributeStream({asset::AttributeSemantic::color, 0, {}},
                                             asset::AttributeFormat::float32x4, colors);
    if (!stream)
      return std::unexpected(stream.error());
    colored->attributes.push_back(std::move(*stream));
    return colored;
  }
  }
  return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument)));
}

[[nodiscard]] inline auto makeModule(const graphics::Device &device, rg::MeshShader shader)
    -> terreate::Result<graphics::ShaderModule> {
  return rg::createMeshShaderModule(device, shader);
}

} // namespace detail

inline void Scene::rebuildItems(float seconds) {
  items_ = sceneItems(seconds, panes_, grid_ == GridDraw::separate);
  cells_ = grid_ == GridDraw::none ? std::vector<GridCell>{} : gridCells(seconds);
  // The default draw order, before any View is known: item order. `updateFrame` sorts the
  // see-through ones.
  opaque_.clear();
  alpha_.clear();
  for (std::size_t i = 0; i < items_.size(); ++i)
    (items_[i].look == Look::unlit_alpha ? alpha_ : opaque_)
        .push_back(static_cast<std::uint32_t>(i));
}

inline auto Scene::uploadMeshes(const graphics::Device &device,
                                const graphics::Allocator &allocator, graphics::Queue queue)
    -> terreate::Result<void> {
  constexpr std::uint64_t timeout_ns = 10'000'000'000;
  for (std::size_t i = 0; i < shape_count; ++i) {
    const auto cpu = detail::makeShape(static_cast<Shape>(i));
    if (!cpu)
      return failed(cpu, "make a procedural mesh");
    // An empty attribute list is the default mapping: position 0, normal 1, texcoord 2, colour 3.
    auto uploaded = ag::uploadMeshBlocking(device, allocator, queue, *cpu, timeout_ns);
    if (!uploaded)
      return failed(uploaded, "upload a mesh");
    // The plan (the CPU bytes) is dropped here: a draw needs the buffers and the draw info only.
    meshes_[i].info = ag::meshDrawInfo(uploaded->plan);
    meshes_[i].buffers.emplace(std::move(uploaded->buffers));
  }
  return {};
}

inline auto Scene::createPipelineState(graphics::Device &device,
                                       const graphics::Allocator &allocator,
                                       std::uint32_t frame_slots, const SceneOptions &options)
    -> terreate::Result<void> {
  placement_ = options.placement;
  application_push_range_ = options.application_push_range;
  const std::array<std::pair<std::optional<graphics::ShaderModule> *, rg::MeshShader>, 5> modules{{
      {&vertex_unlit_, rg::meshVertexShaderFor(rg::MeshShading::unlit, false, placement_)},
      {&vertex_unlit_color_, rg::meshVertexShaderFor(rg::MeshShading::unlit, true, placement_)},
      {&vertex_lambert_, rg::meshVertexShaderFor(rg::MeshShading::lambert, false, placement_)},
      {&fragment_unlit_, rg::meshFragmentShaderFor(rg::MeshShading::unlit)},
      {&fragment_lambert_, rg::meshFragmentShaderFor(rg::MeshShading::lambert)},
  }};
  for (const auto &[slot, shader] : modules) {
    auto module = detail::makeModule(device, shader);
    if (!module)
      return failed(module, "a mesh shader module");
    slot->emplace(std::move(*module));
  }
  constexpr auto instance_source = rg::MeshInstanceSource::vertex_buffer;
  if (grid_ == GridDraw::instanced) {
    // The instanced vertex shader: the model matrix and the colour come from the instance stream,
    // not from the per-draw data of the placement. The fragment shader is the same.
    auto module = detail::makeModule(
        device, rg::meshInstancedVertexShaderFor(rg::MeshShading::lambert, false, instance_source));
    if (!module)
      return failed(module, "the instanced vertex shader module");
    vertex_lambert_instanced_.emplace(std::move(*module));
  }

  const auto set_layout_description = rg::meshFrameDescriptorSetLayoutDescription(placement_);
  if (!set_layout_description)
    return failed(set_layout_description, "describe the descriptor set layout");
  auto set_layout = graphics::createDescriptorSetLayout(device, *set_layout_description);
  if (!set_layout)
    return failed(set_layout, "the descriptor set layout");
  set_layout_.emplace(std::move(*set_layout));
  const std::array<const graphics::DescriptorSetLayout *, 1> layouts{&*set_layout_};
  std::vector<vk::PushConstantRange> application_ranges;
  if (options.application_push_range)
    application_ranges.push_back(*options.application_push_range);
  const auto layout_description = rg::meshPipelineLayoutDescription(
      placement_, application_ranges, options.max_push_constants_size);
  if (!layout_description)
    return failed(layout_description, "describe the pipeline layout");
  auto pipeline_layout = graphics::createPipelineLayout(device, layouts, *layout_description);
  if (!pipeline_layout)
    return failed(pipeline_layout, "the pipeline layout");
  pipeline_layout_.emplace(std::move(*pipeline_layout));

  // The instanced grid has its own layouts: the frame uniform buffer at binding 0 and no per-draw
  // binding, whatever the placement of the other items is.
  if (grid_ == GridDraw::instanced) {
    const auto instanced_set_description =
        rg::meshInstancedFrameDescriptorSetLayoutDescription(instance_source);
    if (!instanced_set_description)
      return failed(instanced_set_description, "describe the instanced set layout");
    auto instanced_set_layout =
        graphics::createDescriptorSetLayout(device, *instanced_set_description);
    if (!instanced_set_layout)
      return failed(instanced_set_layout, "the instanced descriptor set layout");
    instanced_set_layout_.emplace(std::move(*instanced_set_layout));
    const std::array<const graphics::DescriptorSetLayout *, 1> instanced_layouts{
        &*instanced_set_layout_};
    // The application's own push-constant range is free here: the helper has none.
    const auto instanced_layout_description = rg::meshInstancedPipelineLayoutDescription(
        instance_source, application_ranges, options.max_push_constants_size);
    if (!instanced_layout_description)
      return failed(instanced_layout_description, "describe the instanced pipeline layout");
    auto instanced_layout =
        graphics::createPipelineLayout(device, instanced_layouts, *instanced_layout_description);
    if (!instanced_layout)
      return failed(instanced_layout, "the instanced pipeline layout");
    instanced_pipeline_layout_.emplace(std::move(*instanced_layout));
  }

  // One set and one uniform buffer per frame slot, the pool sized from the layouts it serves.
  std::vector<const graphics::DescriptorSetLayout *> pool_layouts{&*set_layout_};
  if (instanced_set_layout_)
    pool_layouts.push_back(&*instanced_set_layout_);
  const auto pool_description = graphics::descriptorPoolDescriptionFor(pool_layouts, frame_slots);
  if (!pool_description)
    return failed(pool_description, "describe the descriptor pool");
  auto pool = graphics::createDescriptorPool(device, *pool_description);
  if (!pool)
    return failed(pool, "the descriptor pool");
  descriptor_pool_.emplace(std::move(*pool));
  // The `uniform` placement: one slot per item, the size of a slot rounded up to the device's
  // minUniformBufferOffsetAlignment.
  graphics::BufferDescription draw_description;
  if (placement_ == rg::MeshDataPlacement::uniform) {
    const auto slot_bytes = rg::meshDrawUniformSlotBytes(options.uniform_offset_alignment);
    if (!slot_bytes)
      return failed(slot_bytes, "the size of a per-draw slot");
    slot_bytes_ = *slot_bytes;
    const auto description = rg::meshDrawUniformBufferDescription(
        static_cast<std::uint32_t>(items_.size()), slot_bytes_);
    if (!description)
      return failed(description, "describe the per-draw uniform buffer");
    draw_description = *description;
  }
  for (std::uint32_t slot = 0; slot < frame_slots; ++slot) {
    auto buffer = graphics::createBuffer(allocator, rg::meshFrameBufferDescription());
    if (!buffer)
      return failed(buffer, "a frame uniform buffer");
    frame_buffers_.push_back(std::move(*buffer));
    if (placement_ == rg::MeshDataPlacement::uniform) {
      auto draw_buffer = graphics::createBuffer(allocator, draw_description);
      if (!draw_buffer)
        return failed(draw_buffer, "a per-draw uniform buffer");
      draw_buffers_.push_back(std::move(*draw_buffer));
    }
    auto set = descriptor_pool_->allocate(*set_layout_);
    if (!set)
      return failed(set, "a frame descriptor set");
    frame_sets_.push_back(std::move(*set));
    if (const auto written = rg::updateMeshFrameDescriptor(device, *set_layout_, frame_sets_.back(),
                                                           frame_buffers_.back());
        !written)
      return failed(written, "write a frame descriptor set");
    if (placement_ == rg::MeshDataPlacement::uniform) {
      if (const auto written = rg::updateMeshDrawDescriptor(
              device, *set_layout_, frame_sets_.back(), draw_buffers_.back());
          !written)
        return failed(written, "write a per-draw descriptor");
    }
    if (grid_ == GridDraw::instanced) {
      // The same frame uniform buffer, a second set made from the instanced layout.
      auto instanced_set = descriptor_pool_->allocate(*instanced_set_layout_);
      if (!instanced_set)
        return failed(instanced_set, "an instanced frame descriptor set");
      instanced_frame_sets_.push_back(std::move(*instanced_set));
      if (const auto written = rg::updateMeshFrameDescriptor(
              device, *instanced_set_layout_, instanced_frame_sets_.back(), frame_buffers_.back());
          !written)
        return failed(written, "write an instanced frame descriptor set");
      const auto instance_description =
          rg::meshInstanceBufferDescription(instance_source, grid_count);
      if (!instance_description)
        return failed(instance_description, "describe the instance buffer");
      auto instance_buffer = graphics::createBuffer(allocator, *instance_description);
      if (!instance_buffer)
        return failed(instance_buffer, "an instance buffer");
      instance_buffers_.push_back(std::move(*instance_buffer));
    }
  }
  return {};
}

inline auto Scene::rebuildPipelines(const graphics::Device &device, vk::Format color_format,
                                    vk::Format depth_format) -> terreate::Result<void> {
  // One description per look, from the mesh it will draw (a pipeline is made for a vertex input).
  // The box, the sphere, the plane and the quad share one stream layout, so one pipeline per look
  // serves them; the coloured quad has the colour as well and has its own look.
  struct Wanted {
    Look look;
    Shape shape;
    rg::MeshShading shading;
    bool vertex_color;
    rg::MeshBlend blend;
    const std::optional<graphics::ShaderModule> *vertex;
    const std::optional<graphics::ShaderModule> *fragment;
  };
  const std::array<Wanted, look_count> wanted{{
      {Look::unlit, Shape::sphere, rg::MeshShading::unlit, false, rg::MeshBlend::opaque,
       &vertex_unlit_, &fragment_unlit_},
      {Look::unlit_color, Shape::colored_quad, rg::MeshShading::unlit, true, rg::MeshBlend::opaque,
       &vertex_unlit_color_, &fragment_unlit_},
      {Look::lambert, Shape::box, rg::MeshShading::lambert, false, rg::MeshBlend::opaque,
       &vertex_lambert_, &fragment_lambert_},
      {Look::unlit_alpha, Shape::quad, rg::MeshShading::unlit, false, rg::MeshBlend::alpha_blended,
       &vertex_unlit_, &fragment_unlit_},
  }};
  std::array<std::optional<graphics::GraphicsPipeline>, look_count> made{};
  for (const Wanted &entry : wanted) {
    rg::MeshPipelineRequest request;
    request.placement = placement_;
    request.shading = entry.shading;
    request.vertex_color = entry.vertex_color;
    request.color_format = color_format;
    request.depth_format = depth_format;
    request.blend = entry.blend;
    const auto description =
        rg::meshPipelineDescription(meshes_[static_cast<std::size_t>(entry.shape)].info, request);
    if (!description)
      return failed(description, "describe a mesh pipeline");
    auto pipeline = graphics::createGraphicsPipeline(device, *pipeline_layout_, **entry.vertex,
                                                     **entry.fragment, *description);
    if (!pipeline)
      return failed(pipeline, "a mesh pipeline");
    made[static_cast<std::size_t>(entry.look)].emplace(std::move(*pipeline));
  }
  std::optional<graphics::GraphicsPipeline> instanced{};
  if (grid_ == GridDraw::instanced) {
    // The grid's boxes: lambert, opaque, from the box's vertex input plus the instance stream.
    rg::MeshInstancedPipelineRequest request;
    request.source = rg::MeshInstanceSource::vertex_buffer;
    request.shading = rg::MeshShading::lambert;
    request.color_format = color_format;
    request.depth_format = depth_format;
    const auto description = rg::meshInstancedPipelineDescription(
        meshes_[static_cast<std::size_t>(Shape::box)].info, request);
    if (!description)
      return failed(description, "describe the instanced pipeline");
    auto pipeline = graphics::createGraphicsPipeline(device, *instanced_pipeline_layout_,
                                                     *vertex_lambert_instanced_, *fragment_lambert_,
                                                     *description);
    if (!pipeline)
      return failed(pipeline, "the instanced pipeline");
    instanced.emplace(std::move(*pipeline));
  }
  for (auto &pipeline : pipelines_)
    pipeline.reset();
  pipelines_ = std::move(made);
  instanced_pipeline_ = std::move(instanced);
  return {};
}

inline auto Scene::create(graphics::Device &device, const graphics::Allocator &allocator,
                          graphics::Queue queue, vk::Format color_format, vk::Format depth_format,
                          std::uint32_t frame_slots, const SceneOptions &options)
    -> terreate::Result<Scene> {
  if (frame_slots == 0)
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "Scene::create", "frame_slots is 0"));
  Scene scene;
  scene.grid_ = options.grid;
  scene.panes_ = options.panes;
  scene.rebuildItems(0.0F);
  if (auto uploaded = scene.uploadMeshes(device, allocator, queue); !uploaded)
    return std::unexpected(uploaded.error());
  if (auto state = scene.createPipelineState(device, allocator, frame_slots, options); !state)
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
  const auto uniforms = frameUniforms(view);
  if (!uniforms)
    return std::unexpected(uniforms.error());
  if (const auto written = rg::writeMeshFrameUniforms(frame_buffers_[slot], *uniforms); !written)
    return written;

  // The draw order of the see-through items: the application's job, every frame, from the View.
  // The view-space depth of each item's position (larger = farther) and a stable sort of the
  // indices, farthest first, so that each pane is blended over the ones behind it.
  std::vector<float> depth(items_.size());
  for (std::size_t i = 0; i < items_.size(); ++i)
    depth[i] = rendering::viewDepth(view, items_[i].transform.translation);
  alpha_.clear();
  for (std::size_t i = 0; i < items_.size(); ++i) {
    if (items_[i].look == Look::unlit_alpha)
      alpha_.push_back(static_cast<std::uint32_t>(i));
  }
  if (const auto sorted =
          rendering::sortByDepth(alpha_, depth, rendering::DepthSortOrder::back_to_front);
      !sorted)
    return std::unexpected(sorted.error());

  if (grid_ == GridDraw::instanced) {
    // The instances of this frame: model matrix and colour of every cell, packed and written.
    std::vector<rg::MeshInstance> instances;
    for (const GridCell &cell : cells_) {
      const auto instance = rg::meshInstance(cell.transform, cell.base_color);
      if (!instance)
        return failed(instance, "the instance of a grid cell");
      instances.push_back(*instance);
    }
    if (const auto written = rg::writeMeshInstances(instance_buffers_[slot], 0, instances);
        !written)
      return written;
  }
  if (placement_ != rg::MeshDataPlacement::uniform)
    return {};
  // The `uniform` placement: every item's block into its own slot of this frame slot's buffer.
  for (std::size_t i = 0; i < items_.size(); ++i) {
    const auto block = rg::meshPushConstants(items_[i].transform, items_[i].base_color);
    if (!block)
      return failed(block, "the draw block of an item");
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
  // Opaque items first, then the instanced grid (also opaque: the depth test orders it), then the
  // see-through items far to near.
  for (const std::uint32_t index : opaque_) {
    if (const auto drawn = recordItem(device, command, scope, slot, index); !drawn)
      return drawn;
  }
  if (grid_ == GridDraw::instanced) {
    if (const auto drawn = recordGrid(device, command, scope, slot); !drawn)
      return drawn;
  }
  for (const std::uint32_t index : alpha_) {
    if (const auto drawn = recordItem(device, command, scope, slot, index); !drawn)
      return drawn;
  }
  return {};
}

inline auto Scene::recordGrid(const graphics::Device &device,
                              const graphics::CommandBuffer &command,
                              const graphics::RenderingScope &scope, std::uint32_t slot) const
    -> terreate::Result<void> {
  // ONE draw of every box of the grid: the box's vertex and index buffer, the instance buffer of
  // this frame slot, `grid_count` instances starting at instance 0.
  const GpuMesh &mesh = meshes_[static_cast<std::size_t>(Shape::box)];
  rg::MeshInstancedDrawParams params;
  params.pipeline = &*instanced_pipeline_;
  params.layout = &*instanced_pipeline_layout_;
  params.frame_set = &instanced_frame_sets_[slot];
  params.mesh = &mesh.info;
  params.vertex_buffer = &mesh.buffers->vertex;
  params.index_buffer = mesh.buffers->index ? &*mesh.buffers->index : nullptr;
  params.source = rg::MeshInstanceSource::vertex_buffer;
  params.instance_buffer = &instance_buffers_[slot];
  params.first_instance = 0;
  params.instance_count = static_cast<std::uint32_t>(grid_count);
  if (const auto drawn = rg::recordMeshInstancedDraw(device, command, scope, params); !drawn)
    return failed(drawn, "recordMeshInstancedDraw");
  return {};
}

inline auto Scene::recordItem(const graphics::Device &device,
                              const graphics::CommandBuffer &command,
                              const graphics::RenderingScope &scope, std::uint32_t slot,
                              std::uint32_t index) const -> terreate::Result<void> {
  const Item &item = items_[index];
  const GpuMesh &mesh = meshes_[static_cast<std::size_t>(item.shape)];
  rg::MeshDrawParams params;
  params.placement = placement_;
  if (placement_ == rg::MeshDataPlacement::push_full) {
    const auto constants = rg::meshPushConstants(item.transform, item.base_color);
    if (!constants)
      return failed(constants, "the push constants of an item");
    params.constants = *constants;
  } else if (placement_ == rg::MeshDataPlacement::push_compact) {
    const auto constants = rg::meshCompactPushConstants(item.transform, item.base_color);
    if (!constants)
      return failed(constants, "the compact push constants of an item");
    params.compact_constants = *constants;
  } else {
    params.draw_uniform_buffer = &draw_buffers_[slot];
    params.draw_uniform_offset = static_cast<std::uint32_t>(index * slot_bytes_);
  }
  if (application_push_range_) {
    // The application's own push constants, next to the helper's range: here zeros.
    const std::vector<std::byte> own(application_push_range_->size);
    if (const auto pushed = graphics::recordPushConstants(device, command, *pipeline_layout_,
                                                          application_push_range_->stageFlags,
                                                          application_push_range_->offset, own);
        !pushed)
      return failed(pushed, "the application's push constants");
  }
  params.pipeline = &*pipelines_[static_cast<std::size_t>(item.look)];
  params.layout = &*pipeline_layout_;
  params.frame_set = &frame_sets_[slot];
  params.mesh = &mesh.info;
  params.vertex_buffer = &mesh.buffers->vertex;
  params.index_buffer = mesh.buffers->index ? &*mesh.buffers->index : nullptr;
  if (const auto drawn = rg::recordMeshDraw(device, command, scope, params); !drawn)
    return failed(drawn, "recordMeshDraw");
  return {};
}

} // namespace mesh_example

#endif // TERREATE_EXAMPLES_MESH_MESH_SCENE_HPP
