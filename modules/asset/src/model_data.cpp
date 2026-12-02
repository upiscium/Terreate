#include <terreate/asset/model_data.hpp>

#include <cmath>
#include <new>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace terreate::asset {
namespace {

// NOLINTBEGIN(bugprone-easily-swappable-parameters)
constexpr const char *kOp = "validate(ModelData)";
constexpr double kQuaternionTolerance = 1e-3;

class ModelDataErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.model_data"; }
  std::string message(int value) const override {
    switch (static_cast<ModelDataError>(value)) {
    case ModelDataError::index_out_of_range:
      return "an index refers past the end of its list";
    case ModelDataError::invalid_mesh:
      return "a mesh is not valid";
    case ModelDataError::invalid_image:
      return "an image is not valid";
    case ModelDataError::invalid_enum:
      return "an enumerator is not a declared value";
    case ModelDataError::invalid_material_value:
      return "a material value is not finite or is out of range";
    case ModelDataError::invalid_transform:
      return "a transform is not finite or its quaternion is not near unit length";
    case ModelDataError::node_cycle:
      return "the node hierarchy contains a cycle";
    case ModelDataError::multiple_parents:
      return "a node is the child of more than one parent";
    case ModelDataError::invalid_scene_root:
      return "a scene root has a parent or is listed twice";
    case ModelDataError::missing_texcoord_set:
      return "a material samples a texcoord set its primitive's mesh does not have";
    case ModelDataError::invalid_custom_entry:
      return "a custom entry has an empty or repeated key";
    case ModelDataError::invalid_unsupported_entry:
      return "an unsupported-feature entry has an empty kind";
    case ModelDataError::empty_model_mesh:
      return "a model mesh lists no primitive";
    case ModelDataError::invalid_light_value:
      return "a light value is not finite or is out of range";
    case ModelDataError::texture_without_source:
      return "a texture has neither an image nor a compressed image";
    }
    return "unknown ModelData error";
  }
};

// Error construction allocates; if only the Error itself cannot allocate, a code-only Error is
// returned, which does not allocate.
Error makeError(ModelDataError error, const std::string &detail) {
  try {
    return Error{make_error_code(error), kOp, detail};
  } catch (const std::bad_alloc &) {
    return Error{make_error_code(error)};
  }
}

std::unexpected<Error> fail(ModelDataError error, const std::string &detail) {
  return std::unexpected(makeError(error, detail));
}

std::string at(const char *list, std::size_t index) {
  return std::string(list) + "[" + std::to_string(index) + "]";
}

// "meshes[2]: terreate.asset.mesh_data: <message> (<detail>)"
std::string wrapInner(const std::string &where, const Error &inner) {
  std::string text = where + ": " + inner.code().category().name() + ": " + inner.code().message();
  if (!inner.detail().empty())
    text += " (" + inner.detail() + ")";
  return text;
}

bool finite(float value) noexcept { return std::isfinite(value); }

template <std::size_t N> bool allFinite(const std::array<float, N> &values) noexcept {
  for (const float value : values)
    if (!finite(value))
      return false;
  return true;
}

bool inUnit(float value) noexcept { return finite(value) && value >= 0.0F && value <= 1.0F; }

template <std::size_t N> bool allInUnit(const std::array<float, N> &values) noexcept {
  for (const float value : values)
    if (!inUnit(value))
      return false;
  return true;
}

// Every texture reference of a material, with the field name for diagnostics. The index check and
// the texcoord check both walk this list, so a material extension adds its references here only
// (#476).
struct NamedTextureRef {
  const std::optional<TextureRef> *ref;
  const char *field;
};

std::vector<NamedTextureRef> textureRefs(const MaterialData &m) {
  std::vector<NamedTextureRef> refs{
      {&m.base_color_texture, "base_color_texture"},
      {&m.metallic_roughness_texture, "metallic_roughness_texture"},
      {&m.normal_texture, "normal_texture"},
      {&m.emissive_texture, "emissive_texture"},
      {&m.occlusion_texture, "occlusion_texture"},
  };
  if (m.specular) {
    refs.push_back({&m.specular->texture, "specular.texture"});
    refs.push_back({&m.specular->color_texture, "specular.color_texture"});
  }
  if (m.transmission)
    refs.push_back({&m.transmission->texture, "transmission.texture"});
  if (m.volume)
    refs.push_back({&m.volume->thickness_texture, "volume.thickness_texture"});
  if (m.clearcoat) {
    refs.push_back({&m.clearcoat->texture, "clearcoat.texture"});
    refs.push_back({&m.clearcoat->roughness_texture, "clearcoat.roughness_texture"});
    refs.push_back({&m.clearcoat->normal_texture, "clearcoat.normal_texture"});
  }
  if (m.sheen) {
    refs.push_back({&m.sheen->color_texture, "sheen.color_texture"});
    refs.push_back({&m.sheen->roughness_texture, "sheen.roughness_texture"});
  }
  if (m.iridescence) {
    refs.push_back({&m.iridescence->texture, "iridescence.texture"});
    refs.push_back({&m.iridescence->thickness_texture, "iridescence.thickness_texture"});
  }
  if (m.anisotropy)
    refs.push_back({&m.anisotropy->texture, "anisotropy.texture"});
  if (m.diffuse_transmission) {
    refs.push_back({&m.diffuse_transmission->texture, "diffuse_transmission.texture"});
    refs.push_back({&m.diffuse_transmission->color_texture, "diffuse_transmission.color_texture"});
  }
  return refs;
}

terreate::Result<void> checkTextureRef(const ModelData &model, const std::optional<TextureRef> &ref,
                                       std::size_t material, const char *field) {
  if (ref && ref->texture >= model.textures.size())
    return fail(ModelDataError::index_out_of_range,
                at("materials", material) + "." + field + ".texture " +
                    std::to_string(ref->texture) + " is not below " +
                    std::to_string(model.textures.size()) + " textures");
  if (ref && ref->transform) {
    const TextureTransform &t = *ref->transform;
    if (!finite(t.offset[0]) || !finite(t.offset[1]) || !finite(t.rotation) ||
        !finite(t.scale[0]) || !finite(t.scale[1]))
      return fail(ModelDataError::invalid_material_value,
                  at("materials", material) + "." + field + ".transform");
  }
  return {};
}

terreate::Result<void> checkLight(const LightData &l, std::size_t index) {
  const std::string where = at("lights", index);
  switch (l.type) {
  case LightType::directional:
  case LightType::point:
  case LightType::spot:
    break;
  default:
    return fail(ModelDataError::invalid_enum, where + ".type");
  }
  if (!allInUnit(l.color))
    return fail(ModelDataError::invalid_light_value, where + ".color");
  if (!finite(l.intensity) || l.intensity < 0.0F)
    return fail(ModelDataError::invalid_light_value, where + ".intensity");
  if (l.range && (!finite(*l.range) || !(*l.range > 0.0F)))
    return fail(ModelDataError::invalid_light_value, where + ".range");
  if (l.type == LightType::spot) {
    constexpr float half_pi = 1.57079632679489661923F;
    if (!finite(l.inner_cone_angle) || !finite(l.outer_cone_angle) || l.inner_cone_angle < 0.0F ||
        !(l.outer_cone_angle > l.inner_cone_angle) || l.outer_cone_angle > half_pi)
      return fail(ModelDataError::invalid_light_value, where + ".cone angles");
  }
  return {};
}

terreate::Result<void> checkMaterial(const ModelData &model, std::size_t index) {
  const MaterialData &m = model.materials[index];
  const std::string where = at("materials", index);
  if (!allInUnit(m.base_color_factor))
    return fail(ModelDataError::invalid_material_value, where + ".base_color_factor");
  if (!inUnit(m.metallic_factor))
    return fail(ModelDataError::invalid_material_value, where + ".metallic_factor");
  if (!inUnit(m.roughness_factor))
    return fail(ModelDataError::invalid_material_value, where + ".roughness_factor");
  if (!finite(m.normal_scale))
    return fail(ModelDataError::invalid_material_value, where + ".normal_scale");
  if (!allInUnit(m.emissive_factor))
    return fail(ModelDataError::invalid_material_value, where + ".emissive_factor");
  if (!finite(m.emissive_strength) || m.emissive_strength < 0.0F)
    return fail(ModelDataError::invalid_material_value, where + ".emissive_strength");
  if (!inUnit(m.occlusion_strength))
    return fail(ModelDataError::invalid_material_value, where + ".occlusion_strength");
  if (!finite(m.alpha_cutoff) || m.alpha_cutoff < 0.0F)
    return fail(ModelDataError::invalid_material_value, where + ".alpha_cutoff");
  switch (m.alpha_mode) {
  case MaterialAlphaMode::opaque:
  case MaterialAlphaMode::mask:
  case MaterialAlphaMode::blend:
    break;
  default:
    return fail(ModelDataError::invalid_enum, where + ".alpha_mode");
  }
  if (m.ior && (!finite(*m.ior) || *m.ior < 1.0F))
    return fail(ModelDataError::invalid_material_value, where + ".ior");
  if (m.specular) {
    const SpecularData &specular = *m.specular;
    if (!inUnit(specular.factor))
      return fail(ModelDataError::invalid_material_value, where + ".specular.factor");
    for (const float c : specular.color_factor)
      if (!finite(c) || c < 0.0F)
        return fail(ModelDataError::invalid_material_value, where + ".specular.color_factor");
  }
  if (m.transmission && !inUnit(m.transmission->factor))
    return fail(ModelDataError::invalid_material_value, where + ".transmission.factor");
  if (m.volume) {
    const VolumeData &volume = *m.volume;
    if (!finite(volume.thickness_factor) || volume.thickness_factor < 0.0F)
      return fail(ModelDataError::invalid_material_value, where + ".volume.thickness_factor");
    if (volume.attenuation_distance &&
        (!finite(*volume.attenuation_distance) || *volume.attenuation_distance <= 0.0F))
      return fail(ModelDataError::invalid_material_value, where + ".volume.attenuation_distance");
    if (!allInUnit(volume.attenuation_color))
      return fail(ModelDataError::invalid_material_value, where + ".volume.attenuation_color");
  }
  if (m.clearcoat) {
    const ClearcoatData &coat = *m.clearcoat;
    if (!inUnit(coat.factor))
      return fail(ModelDataError::invalid_material_value, where + ".clearcoat.factor");
    if (!inUnit(coat.roughness_factor))
      return fail(ModelDataError::invalid_material_value, where + ".clearcoat.roughness_factor");
    if (!finite(coat.normal_scale))
      return fail(ModelDataError::invalid_material_value, where + ".clearcoat.normal_scale");
  }
  if (m.sheen) {
    const SheenData &sheen = *m.sheen;
    if (!allInUnit(sheen.color_factor))
      return fail(ModelDataError::invalid_material_value, where + ".sheen.color_factor");
    if (!inUnit(sheen.roughness_factor))
      return fail(ModelDataError::invalid_material_value, where + ".sheen.roughness_factor");
  }
  if (m.iridescence) {
    const IridescenceData &film = *m.iridescence;
    if (!inUnit(film.factor))
      return fail(ModelDataError::invalid_material_value, where + ".iridescence.factor");
    if (!finite(film.ior) || film.ior < 1.0F)
      return fail(ModelDataError::invalid_material_value, where + ".iridescence.ior");
    if (!finite(film.thickness_min) || film.thickness_min < 0.0F)
      return fail(ModelDataError::invalid_material_value, where + ".iridescence.thickness_min");
    if (!finite(film.thickness_max) || film.thickness_max < 0.0F)
      return fail(ModelDataError::invalid_material_value, where + ".iridescence.thickness_max");
  }
  if (m.anisotropy) {
    if (!inUnit(m.anisotropy->strength))
      return fail(ModelDataError::invalid_material_value, where + ".anisotropy.strength");
    if (!finite(m.anisotropy->rotation))
      return fail(ModelDataError::invalid_material_value, where + ".anisotropy.rotation");
  }
  if (m.diffuse_transmission) {
    const DiffuseTransmissionData &diffuse = *m.diffuse_transmission;
    if (!inUnit(diffuse.factor))
      return fail(ModelDataError::invalid_material_value, where + ".diffuse_transmission.factor");
    if (!allInUnit(diffuse.color_factor))
      return fail(ModelDataError::invalid_material_value,
                  where + ".diffuse_transmission.color_factor");
  }
  if (m.dispersion && (!finite(*m.dispersion) || *m.dispersion < 0.0F))
    return fail(ModelDataError::invalid_material_value, where + ".dispersion");
  for (const NamedTextureRef &named : textureRefs(m))
    if (auto r = checkTextureRef(model, *named.ref, index, named.field); !r)
      return r;
  return {};
}

bool validFilter(SamplerFilter value) noexcept {
  return value == SamplerFilter::nearest || value == SamplerFilter::linear;
}
bool validMipmap(SamplerMipmapMode value) noexcept {
  return value == SamplerMipmapMode::none || value == SamplerMipmapMode::nearest ||
         value == SamplerMipmapMode::linear;
}
bool validWrap(SamplerWrap value) noexcept {
  return value == SamplerWrap::repeat || value == SamplerWrap::mirrored_repeat ||
         value == SamplerWrap::clamp_to_edge;
}

terreate::Result<void> checkTransform(const NodeTransform &transform, std::size_t node) {
  const std::string where = at("nodes", node) + ".transform";
  if (const auto *trs = std::get_if<TrsTransform>(&transform)) {
    if (!allFinite(trs->translation) || !allFinite(trs->scale))
      return fail(ModelDataError::invalid_transform, where + " is not finite");
    if (!allFinite(trs->rotation))
      return fail(ModelDataError::invalid_transform, where + ".rotation is not finite");
    // Components are finite floats, so the double sum cannot overflow.
    double sum = 0.0;
    for (const float c : trs->rotation)
      sum += static_cast<double>(c) * static_cast<double>(c);
    if (std::abs(std::sqrt(sum) - 1.0) > kQuaternionTolerance)
      return fail(ModelDataError::invalid_transform,
                  where + ".rotation is not within 1e-3 of unit length");
  } else if (!allFinite(std::get<MatrixTransform>(transform).matrix)) {
    return fail(ModelDataError::invalid_transform, where + ".matrix is not finite");
  }
  return {};
}

// Checks the child lists; fills `parents` with the parent count of each node
// (at most 1 on success).
terreate::Result<void> checkNodes(const ModelData &model, std::vector<std::uint8_t> &parents) {
  const std::size_t count = model.nodes.size();
  parents.assign(count, 0);
  for (std::size_t i = 0; i < count; ++i) {
    const ModelNode &node = model.nodes[i];
    if (node.mesh && *node.mesh >= model.model_meshes.size())
      return fail(ModelDataError::index_out_of_range,
                  at("nodes", i) + ".mesh " + std::to_string(*node.mesh) + " is not below " +
                      std::to_string(model.model_meshes.size()) + " model_meshes");
    if (node.light && *node.light >= model.lights.size())
      return fail(ModelDataError::index_out_of_range,
                  at("nodes", i) + ".light " + std::to_string(*node.light) + " is not below " +
                      std::to_string(model.lights.size()) + " lights");
    if (auto r = checkTransform(node.transform, i); !r)
      return r;
    for (const std::size_t child : node.children) {
      if (child >= count)
        return fail(ModelDataError::index_out_of_range, at("nodes", i) + ".children has " +
                                                            std::to_string(child) + ", not below " +
                                                            std::to_string(count) + " nodes");
      if (parents[child] != 0)
        return fail(ModelDataError::multiple_parents,
                    "node " + std::to_string(child) + " is a child more than once");
      parents[child] = 1;
    }
  }
  return {};
}

// With at most one parent per node, a node is on or below a cycle exactly when
// no parentless node reaches it. The walk uses an explicit stack.
terreate::Result<void> checkAcyclic(const ModelData &model,
                                    const std::vector<std::uint8_t> &parents) {
  const std::size_t count = model.nodes.size();
  std::vector<std::size_t> stack;
  std::size_t reached = 0;
  for (std::size_t root = 0; root < count; ++root) {
    if (parents[root] != 0)
      continue;
    stack.push_back(root);
    while (!stack.empty()) {
      const std::size_t node = stack.back();
      stack.pop_back();
      ++reached;
      for (const std::size_t child : model.nodes[node].children)
        stack.push_back(child);
    }
  }
  if (reached == count)
    return {};
  return fail(ModelDataError::node_cycle,
              std::to_string(count - reached) + " node(s) are on or below a cycle");
}

terreate::Result<void> checkScenes(const ModelData &model,
                                   const std::vector<std::uint8_t> &parents) {
  for (std::size_t s = 0; s < model.scenes.size(); ++s) {
    std::unordered_set<std::size_t> seen;
    for (const std::size_t root : model.scenes[s].roots) {
      if (root >= model.nodes.size())
        return fail(ModelDataError::index_out_of_range,
                    at("scenes", s) + ".roots has " + std::to_string(root) + ", not below " +
                        std::to_string(model.nodes.size()) + " nodes");
      if (parents[root] != 0)
        return fail(ModelDataError::invalid_scene_root,
                    at("scenes", s) + " root " + std::to_string(root) + " has a parent");
      if (!seen.insert(root).second)
        return fail(ModelDataError::invalid_scene_root,
                    at("scenes", s) + " lists root " + std::to_string(root) + " twice");
    }
  }
  if (model.default_scene && *model.default_scene >= model.scenes.size())
    return fail(ModelDataError::index_out_of_range,
                "default_scene " + std::to_string(*model.default_scene) + " is not below " +
                    std::to_string(model.scenes.size()) + " scenes");
  return {};
}

terreate::Result<void> checkTexcoord(const ModelData &model, std::size_t primitive,
                                     std::size_t material, const std::optional<TextureRef> &ref,
                                     const char *field) {
  if (!ref)
    return {};
  const ModelPrimitive &p = model.primitives[primitive];
  const AttributeKey key{AttributeSemantic::texcoord, ref->texcoord, {}};
  if (model.meshes[p.mesh].find(key) == nullptr)
    return fail(ModelDataError::missing_texcoord_set,
                at("primitives", primitive) + ": material " + std::to_string(material) + " " +
                    field + " samples texcoord set " + std::to_string(ref->texcoord) +
                    " that meshes[" + std::to_string(p.mesh) + "] does not have");
  return {};
}

terreate::Result<void> checkPrimitiveTexcoords(const ModelData &model, std::size_t i) {
  const ModelPrimitive &p = model.primitives[i];
  if (!p.material)
    return {};
  const std::size_t material = *p.material;
  const MaterialData &m = model.materials[material];
  for (const NamedTextureRef &named : textureRefs(m))
    if (auto r = checkTexcoord(model, i, material, *named.ref, named.field); !r)
      return r;
  return {};
}

// Only the primitives that a node's mesh reaches are checked; each model mesh and each primitive
// is checked once however many nodes or meshes share it.
terreate::Result<void> checkTexcoords(const ModelData &model) {
  std::vector<std::uint8_t> meshDone(model.model_meshes.size(), 0);
  std::vector<std::uint8_t> primitiveDone(model.primitives.size(), 0);
  for (const ModelNode &node : model.nodes) {
    if (!node.mesh || meshDone[*node.mesh] != 0)
      continue;
    meshDone[*node.mesh] = 1;
    for (const std::size_t primitive : model.model_meshes[*node.mesh].primitives) {
      if (primitiveDone[primitive] != 0)
        continue;
      primitiveDone[primitive] = 1;
      if (auto r = checkPrimitiveTexcoords(model, primitive); !r)
        return r;
    }
  }
  return {};
}
// NOLINTEND(bugprone-easily-swappable-parameters)

} // namespace

auto model_data_error_category() noexcept -> const std::error_category & {
  static const ModelDataErrorCategory category;
  return category;
}

auto make_error_code(ModelDataError error) noexcept -> std::error_code {
  return {static_cast<int>(error), model_data_error_category()};
}

auto validate(const ModelData &model) -> terreate::Result<void> {
  for (std::size_t i = 0; i < model.meshes.size(); ++i)
    if (auto r = validate(model.meshes[i]); !r)
      return fail(ModelDataError::invalid_mesh, wrapInner(at("meshes", i), r.error()));
  for (std::size_t i = 0; i < model.images.size(); ++i)
    if (auto r = validate(model.images[i]); !r)
      return fail(ModelDataError::invalid_image, wrapInner(at("images", i), r.error()));

  for (std::size_t i = 0; i < model.samplers.size(); ++i) {
    const SamplerData &s = model.samplers[i];
    if (!validFilter(s.min_filter) || !validFilter(s.mag_filter) || !validMipmap(s.mipmap_mode) ||
        !validWrap(s.wrap_u) || !validWrap(s.wrap_v))
      return fail(ModelDataError::invalid_enum, at("samplers", i));
  }
  for (std::size_t i = 0; i < model.textures.size(); ++i) {
    const TextureData &t = model.textures[i];
    if (t.image && *t.image >= model.images.size())
      return fail(ModelDataError::index_out_of_range,
                  at("textures", i) + ".image " + std::to_string(*t.image) + " is not below " +
                      std::to_string(model.images.size()) + " images");
    if (t.compressed_image && *t.compressed_image >= model.compressed_images.size())
      return fail(ModelDataError::index_out_of_range,
                  at("textures", i) + ".compressed_image " + std::to_string(*t.compressed_image) +
                      " is not below " + std::to_string(model.compressed_images.size()) +
                      " compressed images");
    if (!t.image && !t.compressed_image)
      return fail(ModelDataError::texture_without_source,
                  at("textures", i) + " has neither an image nor a compressed image");
    if (t.sampler && *t.sampler >= model.samplers.size())
      return fail(ModelDataError::index_out_of_range,
                  at("textures", i) + ".sampler " + std::to_string(*t.sampler) + " is not below " +
                      std::to_string(model.samplers.size()) + " samplers");
  }
  for (std::size_t i = 0; i < model.materials.size(); ++i)
    if (auto r = checkMaterial(model, i); !r)
      return r;
  for (std::size_t i = 0; i < model.lights.size(); ++i)
    if (auto r = checkLight(model.lights[i], i); !r)
      return r;
  for (std::size_t i = 0; i < model.primitives.size(); ++i) {
    const ModelPrimitive &p = model.primitives[i];
    if (p.mesh >= model.meshes.size())
      return fail(ModelDataError::index_out_of_range,
                  at("primitives", i) + ".mesh " + std::to_string(p.mesh) + " is not below " +
                      std::to_string(model.meshes.size()) + " meshes");
    if (p.material && *p.material >= model.materials.size())
      return fail(ModelDataError::index_out_of_range,
                  at("primitives", i) + ".material " + std::to_string(*p.material) +
                      " is not below " + std::to_string(model.materials.size()) + " materials");
  }
  for (std::size_t i = 0; i < model.model_meshes.size(); ++i) {
    const ModelMesh &mesh = model.model_meshes[i];
    if (mesh.primitives.empty())
      return fail(ModelDataError::empty_model_mesh, at("model_meshes", i) + " lists no primitive");
    for (const std::size_t primitive : mesh.primitives)
      if (primitive >= model.primitives.size())
        return fail(ModelDataError::index_out_of_range,
                    at("model_meshes", i) + ".primitives has " + std::to_string(primitive) +
                        ", not below " + std::to_string(model.primitives.size()) + " primitives");
  }

  std::vector<std::uint8_t> parents;
  if (auto r = checkNodes(model, parents); !r)
    return r;
  if (auto r = checkAcyclic(model, parents); !r)
    return r;
  if (auto r = checkScenes(model, parents); !r)
    return r;
  if (auto r = checkTexcoords(model); !r)
    return r;

  std::unordered_set<std::string_view> keys;
  for (std::size_t i = 0; i < model.custom.size(); ++i) {
    if (model.custom[i].key.empty())
      return fail(ModelDataError::invalid_custom_entry, at("custom", i) + " has an empty key");
    if (!keys.insert(model.custom[i].key).second)
      return fail(ModelDataError::invalid_custom_entry,
                  at("custom", i) + " repeats the key \"" + model.custom[i].key + "\"");
  }
  for (std::size_t i = 0; i < model.unsupported.size(); ++i)
    if (model.unsupported[i].kind.empty())
      return fail(ModelDataError::invalid_unsupported_entry,
                  at("unsupported", i) + " has an empty kind");
  return {};
}

} // namespace terreate::asset
