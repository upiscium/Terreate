// The CPU half of examples/gltf: from glTF bytes to a plan of what is drawn. No Vulkan, no window
// (the GPU side is gltf_scene.hpp). It is the chain the example exists to show:
//
//   glTF bytes --decodeGltf--> asset::ModelData
//                 --toMaterial--> rendering::Material (+ the extensions it ignored)
//                 --worldPlacements--> one world Mat4 per node's mesh primitive
//                 --transformAabb--> the world bounds the camera frames
//
// and everything the example does NOT do is reported, never dropped silently:
//   unsupported : what the decoder listed in ModelData::unsupported (animations, skins, cameras,
//                 unknown extensions, ...), printed with its diagnostics;
//   ignored     : the material extensions toMaterial recognised but the PBR preset does not shade
//                 (clearcoat, sheen, transmission, ...);
//   refused     : what this example decided not to draw or to do without: a primitive without
//                 NORMAL (flat normals are NOT generated), with a topology other than triangles,
//                 a texture slot whose image is not available (a KTX2-only texture, a second
//                 texcoord set); and, changed rather than refused, a mesh without TEXCOORD_0 is
//                 drawn with ZERO UVs (listed, so the user knows).
//   textures    : information only: which texture uploads are shared by several slots or made twice
//                 (one image in two formats).
// The viewer prints all of them and carries on; `--strict` turns any of them into a failure.
#ifndef TERREATE_EXAMPLES_GLTF_GLTF_PLAN_HPP
#define TERREATE_EXAMPLES_GLTF_GLTF_PLAN_HPP

#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>
#include <terreate/adapter/asset_image_stb/decoder.hpp>
#include <terreate/asset/model_data.hpp>
#include <terreate/asset/resource_resolver.hpp>
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/integration/asset_rendering/light.hpp>
#include <terreate/integration/asset_rendering/material.hpp>
#include <terreate/integration/asset_rendering/world.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/view.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace gltf_example {
namespace asset = terreate::asset;
namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace stb = terreate::adapter::asset_image_stb;
namespace ar = terreate::integration::asset_rendering;
namespace geometry = terreate::geometry;
namespace rendering = terreate::rendering;

// ---- Decoding: the stb image decoder and a file resolver
// -----------------------------------------

/// The wrapping of the stb Adapter as the image decoder of the glTF Adapter (see the architecture
/// page of the glTF Adapter): it honours the interpretation the model needs and asks for four
/// channels, because the Asset-Graphics Integration uploads four-component images only.
struct StbImageDecoder {
  auto operator()(const gltf::ImageDecodeRequest &request) const
      -> terreate::Result<asset::ImageData> {
    stb::ImageDecodeOptions options;
    options.limits = request.limits;
    options.interpretation = request.interpretation;
    options.channels = stb::ChannelRequest::four;
    auto decoded = stb::decodeImage(request.input, options);
    if (!decoded)
      return std::unexpected(std::move(decoded.error()));
    return std::move(decoded->image);
  }
};

/// Reads the files of the model's directory. This is the example's choice for `--model` (the
/// alternative, a `MemoryResolver` preloaded with every file, would need the example to know the
/// references in advance): the decoder asks for each external buffer or image by its reference,
/// the reference was already checked by the decoder (only relative paths without `..` that leave
/// the base pass `asset::normalizeReference`; no scheme, so no network), and the resolver reads
/// `directory / reference`. Nothing else is read, and a file larger than the request's
/// `max_bytes` is refused before it is read.
class FileResolver {
public:
  explicit FileResolver(std::filesystem::path directory) : directory_(std::move(directory)) {}

  auto operator()(const asset::ResourceRequest &request) const
      -> terreate::Result<asset::ResolvedResource> {
    const std::filesystem::path path = directory_ / std::filesystem::path(request.normalized);
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
      return std::unexpected(terreate::Error(make_error_code(asset::ResolveError::not_found),
                                             "FileResolver", path.string()));
    }
    if (size > request.max_bytes) {
      return std::unexpected(terreate::Error(make_error_code(asset::ResolveError::limit_exceeded),
                                             "FileResolver", path.string()));
    }
    std::ifstream file(path, std::ios::binary);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))) {
      return std::unexpected(terreate::Error(make_error_code(asset::ResolveError::resolver_failed),
                                             "FileResolver", path.string()));
    }
    return asset::ResolvedResource(asset::makeSourceIdentity(path.string()), std::move(bytes));
  }

private:
  std::filesystem::path directory_;
};

/// What the viewer tells the user about the model. Each line is one fact, with its origin.
struct Report {
  /// `ModelData::unsupported` (kind, name, detail), as the decoder listed it.
  std::vector<std::string> unsupported{};
  /// Every decoder diagnostic: `severity code: message`.
  std::vector<std::string> diagnostics{};
  /// The extensions `toMaterial` recognised and the PBR preset does not shade.
  std::vector<std::string> ignored{};
  /// What this example does not draw or does without.
  std::vector<std::string> refused{};
  /// What it did with textures: uploads shared by several slots, an image uploaded twice (two
  /// formats). Information, not a problem: `--strict` does not count it.
  std::vector<std::string> textures{};
  /// How many of `diagnostics` are warnings or errors (the info ones are decisions, not problems).
  std::size_t diagnostic_warnings = 0;

  /// The number of facts `--strict` fails on: unsupported, ignored, refused and the diagnostics
  /// that are warnings or errors.
  [[nodiscard]] auto problemCount() const noexcept -> std::size_t {
    return unsupported.size() + ignored.size() + refused.size() + diagnostic_warnings;
  }
};

inline void print(const Report &report, std::FILE *out = stdout) {
  const auto section = [&](const char *title, const std::vector<std::string> &lines) {
    if (lines.empty())
      return;
    std::fprintf(out, "%s (%zu):\n", title, lines.size());
    for (const std::string &line : lines)
      std::fprintf(out, "  %s\n", line.c_str());
  };
  section("unsupported by the decoder", report.unsupported);
  section("decoder diagnostics", report.diagnostics);
  section("material extensions ignored", report.ignored);
  section("not drawn or changed by this example", report.refused);
  section("texture uploads", report.textures);
  if (report.problemCount() == 0 && report.diagnostics.empty())
    std::fprintf(out, "model report: nothing unsupported, ignored or refused\n");
}

/// A decoded model with the decoder's report.
struct Loaded {
  asset::ModelData model{};
  Report report{};
};

[[nodiscard]] inline auto severityName(asset::DecodeSeverity severity) -> const char * {
  switch (severity) {
  case asset::DecodeSeverity::info:
    return "info";
  case asset::DecodeSeverity::warning:
    return "warning";
  case asset::DecodeSeverity::error:
    return "error";
  }
  return "?";
}

/// Decodes glTF or GLB `bytes` (named `name`). `resolver` may be unbound when the file has no
/// external resource.
[[nodiscard]] inline auto decode(std::span<const std::byte> bytes, std::string name,
                                 asset::ResourceResolverView resolver = {})
    -> terreate::Result<Loaded> {
  StbImageDecoder images;
  const asset::DecodeInput input{bytes, asset::makeSourceIdentity(std::move(name))};
  auto decoded = gltf::decodeGltf(input, resolver, gltf::ImageDecoderView::bind(images),
                                  gltf::GltfDecodeOptions{});
  if (!decoded)
    return std::unexpected(std::move(decoded.error()));
  Loaded loaded;
  loaded.model = std::move(decoded->model);
  for (const asset::UnsupportedFeature &feature : loaded.model.unsupported)
    loaded.report.unsupported.push_back(feature.kind + " '" + feature.name +
                                        "': " + feature.detail);
  for (const asset::DecodeDiagnostic &diagnostic : decoded->diagnostics) {
    loaded.report.diagnostics.push_back(std::string(severityName(diagnostic.severity)) + " " +
                                        diagnostic.code + ": " + diagnostic.message);
    if (diagnostic.severity != asset::DecodeSeverity::info)
      ++loaded.report.diagnostic_warnings;
  }
  return loaded;
}

/// Reads a `.gltf` or `.glb` file (the application reads the file, the decoder never does) and
/// decodes it with a `FileResolver` for the files next to it.
[[nodiscard]] inline auto loadFile(const std::filesystem::path &path) -> terreate::Result<Loaded> {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return std::unexpected(terreate::Error(
        std::make_error_code(std::errc::no_such_file_or_directory), "loadFile", path.string()));
  }
  std::error_code size_error;
  const auto file_bytes = std::filesystem::file_size(path, size_error);
  if (size_error || file_bytes > (256ULL << 20)) {
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::file_too_large),
                                           "loadFile", path.string()));
  }
  const std::vector<char> text((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(text.size());
  std::transform(text.begin(), text.end(), bytes.begin(),
                 [](char c) { return static_cast<std::byte>(c); });
  FileResolver files(path.parent_path());
  return decode(bytes, path.filename().string(), asset::ResourceResolverView::bind(files));
}

// ---- The plan ----------------------------------------------------------------------------------

/// A texture slot's role as the GPU upload needs it (`rendering::TextureRole`).
using Role = rendering::TextureRole;

/// One texture upload: the `ModelData::textures` entry it is made from and the role that picks its
/// format (sRGB colour, or UNORM for linear data and normal maps).
struct TextureUpload {
  std::size_t texture = 0;
  Role role = Role::srgb_color;
};

/// One primitive of one node, placed in the world.
struct Draw {
  /// The node (`ModelData::nodes`) and the primitive (`ModelData::primitives`); `mesh` is the
  /// geometry (`ModelData::meshes`).
  std::size_t node = 0;
  std::size_t primitive = 0;
  std::size_t mesh = 0;
  /// Index into `Plan::materials` (`ModelData::materials` index, or `Plan::materials.size() - 1`,
  /// the default material, for a primitive without one).
  std::size_t material = 0;
  geometry::Mat4 world = geometry::identity();
  /// The bounds of the mesh in world space (an axis-aligned box of the transformed box).
  geometry::Aabb world_bounds{};
  rendering::AlphaMode alpha = rendering::AlphaMode::opaque;
  /// The mesh has a tangent (float32x4) or a colour set 0: selects the vertex shader and variant.
  bool tangent = false;
  bool vertex_color = false;
  /// The world matrix mirrors (negative determinant of its 3x3): glTF says the winding is then
  /// reversed, so the draw uses a pipeline with the opposite front face.
  bool mirrored = false;
};

/// A material of the model as `rendering::Material`, with the texture slots this example can serve.
struct MaterialPlan {
  rendering::Material material{};
  /// False when `toMaterial` refused the material and the default material is used instead.
  bool converted = true;
};

struct Plan {
  /// The decoded model; the images are uploaded from it.
  asset::ModelData model{};
  /// One entry per `ModelData::materials`, then the default material (glTF's) for primitives
  /// without one.
  std::vector<MaterialPlan> materials{};
  /// The texture uploads, the application's texture table: entry `i` is the table index a material
  /// slot's `texture` names. The first `ModelData::textures.size()` entries are indexed like
  /// `ModelData::textures` (what `toMaterial` puts in a slot) and are empty when no slot uses that
  /// texture; entries after them exist only when one texture is needed in two formats. Slots that
  /// can share an upload (same image, same sampler, same Vulkan format class) all name one entry.
  std::vector<std::optional<TextureUpload>> uploads{};
  /// The primitives that are drawn, in the order of `worldPlacements`.
  std::vector<Draw> draws{};
  /// The first directional light of the model in world space, if it has one.
  std::optional<rendering::DirectionalLight> light{};
  /// The world bounds of everything drawn, or none when nothing is.
  std::optional<geometry::Aabb> bounds{};
  Report report{};
};

namespace detail {

inline auto nodeLabel(const asset::ModelData &model, std::size_t node) -> std::string {
  return "node " + std::to_string(node) + " '" + model.nodes[node].name + "'";
}

inline auto slots(rendering::Material &material)
    -> std::array<std::pair<const char *, std::optional<rendering::TextureSlot> *>, 5> {
  return {{{"baseColorTexture", &material.base_color_texture},
           {"metallicRoughnessTexture", &material.metallic_roughness_texture},
           {"normalTexture", &material.normal_texture},
           {"occlusionTexture", &material.occlusion_texture},
           {"emissiveTexture", &material.emissive_texture}}};
}

} // namespace detail

/// Plans the drawing of `loaded`: converts every material, walks the scene, refuses what the
/// example cannot draw, bounds the rest. `loaded.report` is carried over and extended.
[[nodiscard]] inline auto prepare(Loaded loaded) -> terreate::Result<Plan> {
  Plan plan;
  plan.model = std::move(loaded.model);
  plan.report = std::move(loaded.report);
  const asset::ModelData &model = plan.model;
  Report &report = plan.report;
  plan.uploads.assign(model.textures.size(), std::nullopt);
  // The uploads made so far: (image, sampler, sRGB or UNORM) -> table index.
  struct UploadKey {
    std::size_t image;
    std::optional<std::size_t> sampler;
    Role role; // not only the format class: normal-map mips are renormalised, data mips are not
    std::size_t table;
  };
  std::vector<UploadKey> upload_keys;

  // 1. Materials: toMaterial, then keep only the slots whose texture can be served.
  for (std::size_t i = 0; i < model.materials.size(); ++i) {
    const std::string label =
        "material " + std::to_string(i) + " '" + model.materials[i].name + "'";
    MaterialPlan entry;
    auto converted = ar::toMaterial(model.materials[i]);
    if (!converted) {
      report.refused.push_back(label + ": toMaterial failed (" +
                               converted.error().code().message() +
                               "); the default material is used");
      entry.material = rendering::defaultMaterial();
      entry.converted = false;
      plan.materials.push_back(std::move(entry));
      continue;
    }
    entry.material = converted->material;
    for (const ar::IgnoredExtension extension : ar::list(converted->ignored))
      report.ignored.push_back(label + ": " + std::string(ar::name(extension)) +
                               " is recognised but not shaded");
    for (const auto &[slot_name, slot] : detail::slots(entry.material)) {
      if (!slot->has_value())
        continue;
      const rendering::TextureSlot &use = **slot;
      const std::string where = label + " " + slot_name + ": ";
      std::string reason;
      if (use.texture >= model.textures.size()) {
        reason = "texture " + std::to_string(use.texture) + " does not exist";
      } else if (const asset::TextureData &texture = model.textures[use.texture]; !texture.image) {
        reason =
            "texture " + std::to_string(use.texture) +
            (texture.compressed_image
                 ? " has only a KTX2 (compressed) source, which this example does not transcode"
                 : " has no image");
      } else if (rendering::effectiveTexcoord(use) != 0) {
        reason = "texcoord set " + std::to_string(rendering::effectiveTexcoord(use)) +
                 " is not supported by the PBR preset (it reads set 0)";
      } else {
        // One upload per (image, sampler, format): normal maps and linear data are both UNORM.
        const asset::TextureData &texture = model.textures[use.texture];
        const Role srgb = use.role; // the key: srgb, linear and normal-map uploads differ
        const auto found = std::ranges::find_if(upload_keys, [&](const UploadKey &key) {
          return key.image == *texture.image && key.sampler == texture.sampler && key.role == srgb;
        });
        if (found != upload_keys.end()) {
          if (found->table != use.texture) {
            report.textures.push_back(where + "texture " + std::to_string(use.texture) +
                                      " shares the upload of table entry " +
                                      std::to_string(found->table) +
                                      " (same image, sampler and format)");
          }
          (*slot)->texture = found->table;
        } else {
          std::size_t table = use.texture;
          if (plan.uploads[table]) {
            // The texture is already uploaded in the other format: a second upload.
            table = plan.uploads.size();
            plan.uploads.emplace_back();
            report.textures.push_back(where + "texture " + std::to_string(use.texture) +
                                      " is uploaded twice (sRGB for colour, UNORM for data): " +
                                      "table entry " + std::to_string(table) + " is the " +
                                      (srgb == Role::srgb_color ? "sRGB" : "UNORM") + " copy");
          }
          plan.uploads[table] = TextureUpload{use.texture, use.role};
          upload_keys.push_back({*texture.image, texture.sampler, srgb, table});
          (*slot)->texture = table;
        }
        continue;
      }
      report.refused.push_back(where + reason + "; the default texture is used");
      slot->reset();
    }
    plan.materials.push_back(std::move(entry));
  }
  plan.materials.push_back({rendering::defaultMaterial(), true});

  // 2. The world placement of every primitive of the selected scene.
  const auto placed = ar::worldPlacements(model);
  if (!placed)
    return std::unexpected(placed.error());
  for (const ar::WorldPrimitive &entry : placed->primitives) {
    const asset::MeshData &mesh = model.meshes[entry.mesh];
    const std::string label = detail::nodeLabel(model, entry.node) + " mesh " +
                              std::to_string(entry.model_mesh) + " primitive " +
                              std::to_string(entry.primitive) + ": ";
    const auto has = [&](asset::AttributeSemantic semantic) {
      return mesh.find({semantic, 0, {}}) != nullptr;
    };
    std::string reason;
    if (mesh.topology != asset::PrimitiveTopology::triangle_list &&
        mesh.topology != asset::PrimitiveTopology::triangle_strip) {
      reason = "not drawn: the topology is not triangles";
    } else if (!has(asset::AttributeSemantic::normal)) {
      reason =
          "not drawn: the mesh has no NORMAL attribute (this example generates no flat normals)";
    } else {
      if (!has(asset::AttributeSemantic::texcoord)) {
        // The PBR preset reads TEXCOORD_0: give the mesh (this example's copy) zero UVs, so every
        // texture samples its first texel. Said in the report.
        std::vector<float> zeros(mesh.vertexCount() * 2, 0.0F);
        auto stream = asset::makeAttributeStream({asset::AttributeSemantic::texcoord, 0, {}},
                                                 asset::AttributeFormat::float32x2, zeros);
        if (!stream) {
          reason =
              "not drawn: zero UVs could not be made (" + stream.error().code().message() + ")";
        } else {
          plan.model.meshes[entry.mesh].attributes.push_back(std::move(*stream));
          report.refused.push_back(
              label +
              "has no TEXCOORD_0: drawn with ZERO UVs (every texture samples its first texel)");
        }
      }
      const auto components = [&](asset::AttributeSemantic semantic) {
        return mesh.find({semantic, 0, {}})->components();
      };
      if (reason.empty() && (components(asset::AttributeSemantic::normal) < 3 ||
                             components(asset::AttributeSemantic::texcoord) < 2)) {
        reason =
            "not drawn: NORMAL needs 3 components and TEXCOORD_0 at least 2 for the PBR preset";
      }
    }
    if (!reason.empty()) {
      report.refused.push_back(label + reason);
      continue;
    }
    // The bounds: the mesh's own when it has them, else computed from the positions.
    asset::Bounds local;
    if (mesh.bounds) {
      local = *mesh.bounds;
    } else if (auto computed = asset::computeBounds(mesh)) {
      local = *computed;
    } else {
      report.refused.push_back(label + "not drawn: bounds cannot be computed (" +
                               computed.error().code().message() + ")");
      continue;
    }
    const auto world_box = geometry::transformAabb(entry.world, {local.min, local.max});
    if (!world_box) {
      report.refused.push_back(label + "not drawn: the world bounds are not finite (" +
                               world_box.error().code().message() + ")");
      continue;
    }
    const geometry::Mat4 &m = entry.world;
    const float determinant = (m[0] * ((m[5] * m[10]) - (m[9] * m[6]))) -
                              (m[4] * ((m[1] * m[10]) - (m[9] * m[2]))) +
                              (m[8] * ((m[1] * m[6]) - (m[5] * m[2])));
    if (!rendering::normalMatrix(entry.world)) {
      report.refused.push_back(
          label +
          "not drawn: the world matrix is singular (a flat or zero scale has no normal matrix)");
      continue;
    }
    Draw draw;
    draw.node = entry.node;
    draw.primitive = entry.primitive;
    draw.mesh = entry.mesh;
    draw.material = entry.material ? *entry.material : plan.materials.size() - 1;
    draw.world = entry.world;
    draw.world_bounds = *world_box;
    draw.alpha = plan.materials[draw.material].material.alpha_mode;
    const auto *tangent = mesh.find({asset::AttributeSemantic::tangent, 0, {}});
    const auto *color = mesh.find({asset::AttributeSemantic::color, 0, {}});
    draw.mirrored = determinant < 0.0F;
    if (draw.mirrored && draw.tangent && plan.materials[draw.material].material.normal_texture) {
      report.refused.push_back(
          label + "mirrored node with a tangent and a normal map: the shader's bitangent sign is "
                  "not corrected, the normal map's green channel is inverted");
    }
    draw.tangent = tangent != nullptr && tangent->format == asset::AttributeFormat::float32x4;
    draw.vertex_color = color != nullptr && (color->format == asset::AttributeFormat::float32x3 ||
                                             color->format == asset::AttributeFormat::float32x4);
    plan.bounds = plan.bounds ? geometry::merge(*plan.bounds, *world_box) : *world_box;
    plan.draws.push_back(draw);
  }

  // 3. The light: the first directional one; the others are not used.
  for (const ar::WorldLight &entry : placed->lights) {
    const asset::LightData &data = model.lights[entry.light];
    const std::string label =
        detail::nodeLabel(model, entry.node) + " light " + std::to_string(entry.light) + ": ";
    if (data.type != asset::LightType::directional) {
      report.refused.push_back(label + "not used: the viewer has one directional light");
      continue;
    }
    if (plan.light) {
      report.refused.push_back(label + "not used: only the first directional light is");
      continue;
    }
    const auto light = ar::toLight(data, entry.world);
    if (!light) {
      report.refused.push_back(label + "not used: toLight failed (" +
                               light.error().code().message() + ")");
      continue;
    }
    plan.light = std::get<rendering::DirectionalLight>(*light);
  }
  return plan;
}

// ---- The camera
// ----------------------------------------------------------------------------------

inline constexpr float camera_fov_y = 0.7853981634F; // 45 degrees
/// The direction from the model to the eye (not normalised): in front, a little above.
inline constexpr rendering::Vec3 camera_offset{0.0F, 0.18F, 1.0F};

/// The camera that frames `bounds`: it looks at the centre of the box from `camera_offset`, far
/// enough that the bounding sphere of the box fits in the narrower of the two fields of view, with
/// the near and far planes just around it. `eLess` depth in 0..1.
[[nodiscard]] inline auto frameView(const geometry::Aabb &bounds, float aspect)
    -> terreate::Result<rendering::View> {
  const geometry::Vec3 centre = geometry::aabbCenter(bounds);
  const geometry::Vec3 half = geometry::aabbHalfExtent(bounds);
  const float radius =
      std::max(std::sqrt((half[0] * half[0]) + (half[1] * half[1]) + (half[2] * half[2])), 1e-3F);
  const float tan_half_y = std::tan(0.5F * camera_fov_y);
  const float tan_half = tan_half_y * std::min(1.0F, aspect); // the narrower field of view
  const float distance = (1.05F * radius) * std::sqrt(1.0F + (1.0F / (tan_half * tan_half)));
  const float length =
      std::sqrt((camera_offset[0] * camera_offset[0]) + (camera_offset[1] * camera_offset[1]) +
                (camera_offset[2] * camera_offset[2]));
  const rendering::Vec3 eye{centre[0] + (distance * camera_offset[0] / length),
                            centre[1] + (distance * camera_offset[1] / length),
                            centre[2] + (distance * camera_offset[2] / length)};
  const auto view = rendering::lookAt(eye, centre, {0.0F, 1.0F, 0.0F});
  if (!view)
    return std::unexpected(view.error());
  const rendering::ProjectionOptions options{.depth = terreate::geometry::DepthRange::zero_to_one,
                                             .reversed_z = false,
                                             .infinite_far = false};
  const float near_distance = std::max(0.02F * distance, distance - (1.5F * radius));
  const auto projection = rendering::perspectiveFov(
      {camera_fov_y, aspect, near_distance, distance + (1.5F * radius)}, options);
  if (!projection)
    return std::unexpected(projection.error());
  return rendering::makeView(*view, *projection, options);
}

/// The light of a model without one: from the upper left in front of the model, travelling away
/// from the camera and down (unit direction).
[[nodiscard]] inline auto defaultLight() -> rendering::DirectionalLight {
  rendering::DirectionalLight light;
  light.color = {1.0F, 0.95F, 0.9F};
  light.intensity = 3.0F;
  const float x = 0.4F;
  const float y = -0.7F;
  const float z = -0.6F;
  const float length = std::sqrt((x * x) + (y * y) + (z * z));
  light.direction = {x / length, y / length, z / length};
  return light;
}

} // namespace gltf_example

#endif // TERREATE_EXAMPLES_GLTF_GLTF_PLAN_HPP
