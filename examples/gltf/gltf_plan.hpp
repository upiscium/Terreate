// The CPU half of examples/gltf: from glTF bytes to a plan of what is drawn. No Vulkan, no window
// (the GPU side is gltf_scene.hpp). It is the chain the example exists to show:
//
//   glTF bytes --decodeGltf--> asset::ModelData
//                 --toMaterial--> rendering::Material (+ the extensions it ignored)
//                 --worldPlacements--> one world Mat4 per node's mesh primitive
//                 --transformAabb--> the world bounds the camera frames
//                 --extractFrustum, cullAabbs--> the draws a camera can see      (Culler)
//                 --screenToRay, pickSortedAabbs, rayMesh--> the draw under a pixel (Picker)
//
// Culling and picking are this example's use of the Geometry module (#326, #327, #328): the
// application owns the collection (the plan's draws and their world boxes) and decides when to
// cull and to pick; there is no scene index.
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
#include <terreate/geometry/cull.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/pick.hpp>
#include <terreate/geometry/ray.hpp>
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

/// How the camera of `frameView` differs from the one that frames the whole model: the example's
/// small way to look at PART of the scene, so that culling has something to cull. The defaults are
/// the framing camera exactly.
struct CameraOptions {
  /// Radians: turns the eye about the vertical axis through the centre of the model.
  float yaw = 0.0F;
  /// Radians: raises the eye above its default elevation (negative lowers it).
  float pitch = 0.0F;
  /// The distance of the eye from the centre is divided by this: above 1 comes closer (the picture
  /// then shows the middle of the model only), below 1 moves away. Finite and positive.
  float zoom = 1.0F;
};

/// The camera that frames `bounds`: it looks at the centre of the box from `camera_offset` (turned
/// by `camera`), far enough that the bounding sphere of the box fits in the narrower of the two
/// fields of view (the distance divided by `camera.zoom`), with the near and far planes just around
/// it. `eLess` depth in 0..1, finite far plane.
[[nodiscard]] inline auto frameView(const geometry::Aabb &bounds, float aspect,
                                    const CameraOptions &camera = {})
    -> terreate::Result<rendering::View> {
  if (!(std::isfinite(camera.zoom) && camera.zoom > 0.0F && std::isfinite(camera.yaw) &&
        std::isfinite(camera.pitch))) {
    return std::unexpected(terreate::Error(std::make_error_code(std::errc::invalid_argument),
                                           "frameView", "the camera options are not usable"));
  }
  const geometry::Vec3 centre = geometry::aabbCenter(bounds);
  const geometry::Vec3 half = geometry::aabbHalfExtent(bounds);
  const float radius =
      std::max(std::sqrt((half[0] * half[0]) + (half[1] * half[1]) + (half[2] * half[2])), 1e-3F);
  const float tan_half_y = std::tan(0.5F * camera_fov_y);
  const float tan_half = tan_half_y * std::min(1.0F, aspect); // the narrower field of view
  const float distance =
      (1.05F * radius) * std::sqrt(1.0F + (1.0F / (tan_half * tan_half))) / camera.zoom;
  std::array<float, 3> direction{camera_offset[0], camera_offset[1], camera_offset[2]};
  if (camera.yaw != 0.0F || camera.pitch != 0.0F) {
    // The elevation and azimuth of the default offset plus the options; the elevation stays inside
    // (-pi/2, pi/2) so the up vector is never parallel to the view direction.
    const float elevation = std::clamp(
        std::atan2(camera_offset[1], std::hypot(camera_offset[0], camera_offset[2])) + camera.pitch,
        -1.5F, 1.5F);
    const float azimuth = std::atan2(camera_offset[0], camera_offset[2]) + camera.yaw;
    direction = {std::cos(elevation) * std::sin(azimuth), std::sin(elevation),
                 std::cos(elevation) * std::cos(azimuth)};
  }
  const float length = std::sqrt((direction[0] * direction[0]) + (direction[1] * direction[1]) +
                                 (direction[2] * direction[2]));
  const rendering::Vec3 eye{centre[0] + (distance * direction[0] / length),
                            centre[1] + (distance * direction[1] / length),
                            centre[2] + (distance * direction[2] / length)};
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

// ---- Frustum culling (#327) ---------------------------------------------------------------------

/// The frustum culling of the plan's draws by one camera. The COLLECTION is the application's: the
/// world boxes are the plan's (`Draw::world_bounds`, `geometry::transformAabb` of each primitive's
/// local bounds), copied once because the world matrices of this viewer never change; when they
/// move, the application updates the boxes it hands to Geometry. There is no scene index, and the
/// application decides when `cull` runs (once per frame here). Geometry does the test only:
/// `extractFrustum` of the view-projection with the options that describe the View's projection
/// (`rendering::frustumOptions`: depth range and reversed Z, so they are stated once, in the View),
/// then `cullAabbs` over the boxes in order.
class Culler {
public:
  explicit Culler(const Plan &plan) {
    boxes_.reserve(plan.draws.size());
    for (const Draw &draw : plan.draws)
      boxes_.push_back(draw.world_bounds);
    visible_.resize(boxes_.size());
  }

  /// The indices (into `Plan::draws`, ascending) of the draws whose box is not outside the frustum
  /// of `view`: `intersecting` and `inside`. The span is valid until the next call. A box that
  /// straddles a plane is kept (the test is conservative: a box near a corner of the frustum may be
  /// kept although no part of its primitive is seen); a box that is outside is never kept.
  [[nodiscard]] auto cull(const rendering::View &view)
      -> terreate::Result<std::span<const std::uint32_t>> {
    const auto frustum = geometry::extractFrustum(rendering::viewProjection(view),
                                                  rendering::frustumOptions(view.options, true));
    if (!frustum)
      return std::unexpected(frustum.error());
    const auto count = geometry::cullAabbs(*frustum, boxes_, visible_);
    if (!count)
      return std::unexpected(count.error());
    return std::span<const std::uint32_t>(visible_.data(), *count);
  }

  [[nodiscard]] auto size() const noexcept -> std::size_t { return boxes_.size(); }

private:
  std::vector<geometry::Aabb> boxes_{};
  std::vector<std::uint32_t> visible_{};
};

// ---- Picking (#328) -----------------------------------------------------------------------------

/// What is under a pixel.
struct PickHit {
  /// The draw (index into `Plan::draws`); `node`, `mesh` (geometry) and `material` are its fields,
  /// repeated for the report.
  std::size_t draw = 0;
  std::size_t node = 0;
  std::size_t mesh = 0;
  std::size_t material = 0;
  /// The parameter of the ray `screenToRay` made, normalised so it is a DISTANCE from the point of
  /// the ray on the near plane; `point` is the world point it names.
  float t = 0.0F;
  geometry::Vec3 point{};
  /// The distance from the eye of the View to `point`.
  float distance = 0.0F;
  /// The triangle (of the primitive's list; a strip is converted to a list first) the ray crossed.
  /// Meaningful only when `exact`.
  std::uint32_t triangle = 0;
  /// `true`: the surface was hit (`rayMesh`). `false`: only the box was, because the primitive
  /// cannot be refined (its topology or positions cannot be read as triangles); `point` is then
  /// where the ray enters the box.
  bool exact = true;
  /// How many boxes the ray crossed, and how many of them were refined with `rayMesh` before the
  /// nearest surface hit settled the answer (the rest were nearer-than-best skipped).
  std::size_t box_hits = 0;
  std::size_t refined = 0;
};

/// The picking of the plan's draws: the coarse phase over the world boxes (`screenToRay`,
/// `pickSortedAabbs`), then the exact phase per candidate in order of entry (`transformRay` with
/// the inverse of the draw's world matrix and `rayMesh` over the primitive's triangles), which
/// keeps the nearest surface hit. Both sides of a triangle are hit (`CullMode::none`): the ground
/// is double sided, and a mirrored node has reversed winding. The alpha mode is not looked at: a
/// blend or a mask primitive is picked like an opaque one (the cells of a mask texture that are
/// discarded when drawing still count as the surface here).
///
/// The application owns the identity: the id of a target is the draw index.
class Picker {
public:
  /// Reads the positions and the indices of the meshes the plan draws once (a copy; a strip is
  /// converted to a triangle list), so a pick does no conversion. A mesh that cannot be read is
  /// picked by its box only (`PickHit::exact` false), never missed.
  [[nodiscard]] static auto create(const Plan &plan) -> Picker {
    Picker picker;
    picker.targets_.reserve(plan.draws.size());
    picker.meshes_.resize(plan.model.meshes.size());
    for (std::size_t i = 0; i < plan.draws.size(); ++i) {
      const Draw &draw = plan.draws[i];
      picker.targets_.push_back({static_cast<std::uint64_t>(i), draw.world_bounds});
      if (picker.meshes_[draw.mesh])
        continue;
      picker.meshes_[draw.mesh] = readMesh(plan.model.meshes[draw.mesh]);
    }
    return picker;
  }

  /// The nearest draw under `point` (in the pixels of `viewport`, origin top left, as a window
  /// cursor), or none. An error only for an unusable view or viewport (Geometry's error codes).
  [[nodiscard]] auto pick(const Plan &plan, const rendering::View &view,
                          const geometry::Viewport &viewport,
                          const geometry::ScreenPoint &point) const
      -> terreate::Result<std::optional<PickHit>> {
    const auto inverse = rendering::inverseViewProjection(view);
    if (!inverse)
      return std::unexpected(inverse.error());
    const auto unnormalised =
        geometry::screenToRay(viewport, point, *inverse, rendering::unprojectOptions(view.options));
    if (!unnormalised)
      return std::unexpected(unnormalised.error());
    // Distances rather than parameters of the near-to-far segment: normalisation is explicit.
    const auto ray = geometry::normalizedRay(*unnormalised);
    if (!ray)
      return std::unexpected(ray.error());
    const auto eye_matrix = geometry::invertAffine(view.view);
    if (!eye_matrix)
      return std::unexpected(eye_matrix.error());
    const geometry::Vec3 eye{(*eye_matrix)[12], (*eye_matrix)[13], (*eye_matrix)[14]};

    // Coarse: every box the ray enters, nearest entry first.
    std::vector<geometry::PickHit> boxes(targets_.size());
    const auto count = geometry::pickSortedAabbs(*ray, targets_, boxes);
    if (!count)
      return std::unexpected(count.error());
    std::optional<PickHit> best;
    PickHit counters;
    counters.box_hits = *count;
    const geometry::MeshRayOptions options{.triangle = {geometry::CullMode::none, 1e-12},
                                           .validate_input = false};
    for (std::size_t k = 0; k < *count; ++k) {
      const geometry::PickHit &candidate = boxes[k];
      // The box entry is a lower bound of every hit inside the box: nothing later can be nearer.
      if (best && candidate.t_near > best->t)
        break;
      const Draw &draw = plan.draws[candidate.index];
      const auto &mesh = meshes_[draw.mesh];
      float t = candidate.t_near;
      std::uint32_t triangle = 0;
      bool exact = false;
      if (mesh && mesh->exact) {
        // A candidate that cannot be refined (a singular world matrix, a malformed index buffer)
        // is picked by its box, like a mesh that cannot be read: one bad draw must not make every
        // pick of the scene an error. Only the view and the viewport are errors of the pick.
        const auto local_from_world = geometry::invertAffine(draw.world);
        const auto local =
            local_from_world
                ? geometry::transformRay(*local_from_world, *ray)
                : terreate::Result<geometry::Ray>(std::unexpected(local_from_world.error()));
        const auto hit = local ? mesh->query(*local, options)
                               : terreate::Result<std::optional<geometry::MeshHit>>(
                                     std::unexpected(local.error()));
        if (hit) {
          ++counters.refined;
          if (!*hit)
            continue; // the ray passed the box and missed the triangles
          t = (*hit)->t;
          triangle = (*hit)->triangle_index;
          exact = true;
        }
      }
      if (best && !(t < best->t))
        continue;
      PickHit result;
      result.draw = candidate.index;
      result.node = draw.node;
      result.mesh = draw.mesh;
      result.material = draw.material;
      result.t = t;
      result.triangle = triangle;
      result.exact = exact;
      result.point = {ray->origin[0] + (t * ray->direction[0]),
                      ray->origin[1] + (t * ray->direction[1]),
                      ray->origin[2] + (t * ray->direction[2])};
      const float dx = result.point[0] - eye[0];
      const float dy = result.point[1] - eye[1];
      const float dz = result.point[2] - eye[2];
      result.distance = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
      best = result;
    }
    if (best) {
      best->box_hits = counters.box_hits;
      best->refined = counters.refined;
    }
    return best;
  }

private:
  struct MeshTriangles {
    std::vector<float> positions{};
    std::vector<std::uint16_t> indices16{};
    std::vector<std::uint32_t> indices32{};
    bool exact = false;

    [[nodiscard]] auto query(const geometry::Ray &local,
                             const geometry::MeshRayOptions &options) const
        -> terreate::Result<std::optional<geometry::MeshHit>> {
      if (!indices16.empty())
        return geometry::rayMesh(local, positions, 3, geometry::IndexSpan{std::span(indices16)},
                                 options);
      if (!indices32.empty())
        return geometry::rayMesh(local, positions, 3, geometry::IndexSpan{std::span(indices32)},
                                 options);
      return geometry::rayMesh(local, positions, 3, options);
    }
  };

  static auto readMesh(const asset::MeshData &source) -> std::optional<MeshTriangles> {
    asset::MeshData converted;
    const asset::MeshData *mesh = &source;
    if (source.topology == asset::PrimitiveTopology::triangle_strip) {
      auto list = asset::convertTopology(source, asset::PrimitiveTopology::triangle_list);
      if (!list)
        return MeshTriangles{};
      converted = std::move(*list);
      mesh = &converted;
    }
    const asset::AttributeStream *positions = mesh->positions();
    if (mesh->topology != asset::PrimitiveTopology::triangle_list || positions == nullptr ||
        positions->format != asset::AttributeFormat::float32x3)
      return MeshTriangles{};
    auto floats = positions->toFloats();
    if (!floats)
      return MeshTriangles{};
    MeshTriangles result;
    result.positions = std::move(*floats);
    if (const auto *narrow = std::get_if<std::vector<std::uint16_t>>(&mesh->indices))
      result.indices16 = *narrow;
    else if (const auto *wide = std::get_if<std::vector<std::uint32_t>>(&mesh->indices))
      result.indices32 = *wide;
    // An indexed mesh with no index is not a list of its vertices: box only.
    result.exact = !std::holds_alternative<std::monostate>(mesh->indices)
                       ? (!result.indices16.empty() || !result.indices32.empty())
                       : true;
    return result;
  }

  std::vector<geometry::PickTarget> targets_{};
  std::vector<std::optional<MeshTriangles>> meshes_{};
};

/// "node 3 'ball_a' mesh 0 'ball' material 0 'checker'" for a draw (the default material is named
/// so), the line the viewer prints for a pick.
[[nodiscard]] inline auto describe(const Plan &plan, const Draw &draw) -> std::string {
  const asset::ModelNode &node = plan.model.nodes[draw.node];
  std::string text = "node " + std::to_string(draw.node) + " '" + node.name + "'";
  if (node.mesh && *node.mesh < plan.model.model_meshes.size()) {
    text += " mesh " + std::to_string(*node.mesh) + " '" +
            plan.model.model_meshes[*node.mesh].name + "'";
  }
  text += draw.material < plan.model.materials.size()
              ? " material " + std::to_string(draw.material) + " '" +
                    plan.model.materials[draw.material].name + "'"
              : std::string(" material default");
  return text;
}

} // namespace gltf_example

#endif // TERREATE_EXAMPLES_GLTF_GLTF_PLAN_HPP
