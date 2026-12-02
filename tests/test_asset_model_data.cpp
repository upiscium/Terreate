// #276 part 2: the CPU-only ModelData contract. This test links Terreate::Asset
// alone; it needs no Vulkan, no Graphics, no Platform, no display and no OS- or
// linker-specific mechanism.
#include <terreate/asset/model_data.hpp>
#include <terreate/asset/primitives.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.model_data";
int failures = 0;

bool check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message);
  }
  return condition;
}

template <typename T> bool hasError(const terreate::Result<T> &result, ModelDataError error) {
  return !result && result.error().code() == make_error_code(error);
}

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Asset public headers must not pull in Vulkan or GLFW"
#endif
static_assert(std::is_copy_constructible_v<ModelData> &&
              std::is_nothrow_move_constructible_v<ModelData>);
static_assert(std::is_error_code_enum_v<ModelDataError>);

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

// An enumerator value that no declared enumerator has (all these enums are
// one byte wide). bit_cast avoids an out-of-range static_cast.
template <typename E> E invalidEnum() { return std::bit_cast<E>(std::uint8_t{200}); }

ImageData whiteImage() {
  ImageData image;
  image.format = PixelFormat::rgba8;
  image.extent = {2, 2, 1};
  auto layout = terreate::unwrap(packedLayout(image.format, image.extent, 1, 1));
  image.data.assign(layout.byte_size, std::byte{255});
  image.subresources = std::move(layout.subresources);
  return image;
}

// A box with a material that uses a base color texture, one primitive and one
// model mesh, in a two-node hierarchy under one scene.
ModelData makeModel() {
  ModelData model;
  model.meshes.push_back(terreate::unwrap(box({})));
  model.images.push_back(whiteImage());
  model.samplers.emplace_back();
  model.textures.push_back({0, 0});
  MaterialData material;
  material.name = "paint";
  material.base_color_texture = TextureRef{0, 0};
  model.materials.push_back(material);
  model.primitives.push_back({0, 0});
  model.model_meshes.push_back({"mesh", {0}});
  model.nodes.resize(2);
  model.nodes[0].name = "root";
  model.nodes[0].children = {1};
  model.nodes[1].name = "leaf";
  model.nodes[1].mesh = 0;
  model.nodes[1].transform = TrsTransform{{1.0F, 2.0F, 3.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {2, 2, 2}};
  model.scenes.push_back({"main", {0}});
  model.default_scene = 0;
  return model;
}

// The specular data of the first material, set to the extension defaults (#476).
SpecularData &withSpecular(ModelData &model) { return model.materials[0].specular.emplace(); }
// The transmission and volume data of the first material, set to the extension defaults (#476).
TransmissionData &withTransmission(ModelData &model) {
  return model.materials[0].transmission.emplace();
}
VolumeData &withVolume(ModelData &model) { return model.materials[0].volume.emplace(); }
ClearcoatData &withClearcoat(ModelData &model) { return model.materials[0].clearcoat.emplace(); }
SheenData &withSheen(ModelData &model) { return model.materials[0].sheen.emplace(); }
IridescenceData &withIridescence(ModelData &model) {
  return model.materials[0].iridescence.emplace();
}
AnisotropyData &withAnisotropy(ModelData &model) { return model.materials[0].anisotropy.emplace(); }
DiffuseTransmissionData &withDiffuseTransmission(ModelData &model) {
  return model.materials[0].diffuse_transmission.emplace();
}

template <typename Edit> void expect(ModelDataError error, const char *message, Edit edit) {
  ModelData model = makeModel();
  edit(model);
  check(hasError(validate(model), error), message);
}

void validModels() {
  check(validate(ModelData{}).has_value(), "an empty model is valid");
  const ModelData model = makeModel();
  auto result = validate(model);
  check(result.has_value(), "box with material, texture and two nodes is valid");

  ModelData matrix = makeModel();
  matrix.nodes[1].transform = MatrixTransform{};
  check(validate(matrix).has_value(), "a matrix transform is valid");
  check(std::holds_alternative<TrsTransform>(ModelNode{}.transform), "the default is TRS");
  check(std::get<TrsTransform>(ModelNode{}.transform).rotation[3] == 1.0F, "identity rotation");

  ModelData unused = makeModel();
  unused.meshes.push_back(terreate::unwrap(quad({})));
  unused.materials.emplace_back();
  unused.nodes.emplace_back();
  check(validate(unused).has_value(), "unused entries and detached nodes are valid");

  ModelData noMaterial = makeModel();
  noMaterial.primitives[0].material.reset();
  noMaterial.textures[0].sampler.reset();
  check(validate(noMaterial).has_value(), "no material and no sampler are valid");

  ModelData noUv = makeModel();
  noUv.meshes[0] = terreate::unwrap(box({.uvs = false}));
  noUv.materials[0].base_color_texture.reset();
  check(validate(noUv).has_value(), "a mesh without uv is valid without a texture");
  noUv.materials[0].base_color_texture = TextureRef{0, 0};
  noUv.nodes[1].mesh.reset();
  check(validate(noUv).has_value(), "a texcoord of a primitive no node reaches is not checked");

  // The textures of KHR_materials_specular (#476) are checked for texcoord sets too, and the valid
  // extension values pass.
  ModelData spec = makeModel();
  spec.materials[0].ior = 1.0F;
  auto &specular = withSpecular(spec);
  specular.color_factor = {3.0F, 0.0F, 1.0F};
  specular.texture = TextureRef{0, 0};
  specular.color_texture = TextureRef{0, 0};
  check(validate(spec).has_value(), "ior 1, a specular color above 1 and set 0 textures are valid");
  specular.texture = TextureRef{0, 7};
  check(hasError(validate(spec), ModelDataError::missing_texcoord_set),
        "a specular texture samples a texcoord set the mesh lacks");
  specular.texture = TextureRef{0, 0};
  specular.color_texture = TextureRef{0, 7};
  check(hasError(validate(spec), ModelDataError::missing_texcoord_set),
        "a specular color texture samples a texcoord set the mesh lacks");
  spec.nodes[1].mesh.reset();
  check(validate(spec).has_value(), "an unreached material's specular textures are not checked");

  // KHR_materials_transmission and KHR_materials_volume (#476): the valid values pass, the
  // textures are checked for texcoord sets, and the pair is not cross-validated.
  ModelData glass = makeModel();
  auto &volume = withVolume(glass);
  check(validate(glass).has_value(),
        "a volume without transmission is valid (the pair is not cross-validated)");
  volume.thickness_factor = 2.5F;
  volume.attenuation_distance = 0.001F;
  volume.attenuation_color = {0.0F, 0.5F, 1.0F};
  volume.thickness_texture = TextureRef{0, 0};
  auto &transmission = withTransmission(glass);
  transmission.factor = 1.0F;
  transmission.texture = TextureRef{0, 0};
  check(validate(glass).has_value(), "transmission 1, a volume and set 0 textures are valid");
  transmission.texture = TextureRef{0, 7};
  check(hasError(validate(glass), ModelDataError::missing_texcoord_set),
        "a transmission texture samples a texcoord set the mesh lacks");
  transmission.texture = TextureRef{0, 0};
  volume.thickness_texture = TextureRef{0, 7};
  check(hasError(validate(glass), ModelDataError::missing_texcoord_set),
        "a thickness texture samples a texcoord set the mesh lacks");
  glass.nodes[1].mesh.reset();
  check(validate(glass).has_value(), "an unreached material's glass textures are not checked");

  // Equality: presence and every member count, and an empty attenuation distance (infinite)
  // differs from a set one.
  check(TransmissionData{} == TransmissionData{}, "default transmission data are equal");
  TransmissionData other_transmission;
  other_transmission.factor = 0.5F;
  check(!(TransmissionData{} == other_transmission), "a different transmission factor differs");
  check(VolumeData{} == VolumeData{} && !VolumeData{}.attenuation_distance,
        "default volume data are equal and have an infinite attenuation distance");
  VolumeData other_volume;
  other_volume.attenuation_distance = 1.0F;
  check(!(VolumeData{} == other_volume), "a set attenuation distance differs from infinity");
  MaterialData plain;
  MaterialData with_glass;
  with_glass.volume.emplace();
  check(!(plain == with_glass), "a material with the volume extension differs from one without");
  with_glass.volume.reset();
  with_glass.transmission.emplace();
  check(!(plain == with_glass),
        "a material with the transmission extension differs from one without");
  with_glass.transmission.reset();
  check(plain == with_glass, "materials without extensions are equal");

  // KHR_materials_clearcoat and KHR_materials_sheen (#476): valid values pass, every texture is
  // checked for texcoord sets, and equality counts presence and every member.
  ModelData coated = makeModel();
  auto &coat = withClearcoat(coated);
  auto &sheen = withSheen(coated);
  check(validate(coated).has_value(), "clearcoat and sheen with the extension defaults are valid");
  coat.factor = 1.0F;
  coat.roughness_factor = 1.0F;
  coat.normal_scale = -2.0F;
  coat.texture = TextureRef{0, 0};
  coat.roughness_texture = TextureRef{0, 0};
  coat.normal_texture = TextureRef{0, 0};
  sheen.color_factor = {1.0F, 0.5F, 0.0F};
  sheen.roughness_factor = 1.0F;
  sheen.color_texture = TextureRef{0, 0};
  sheen.roughness_texture = TextureRef{0, 0};
  check(validate(coated).has_value(), "boundary values and set 0 textures are valid");
  for (std::size_t which = 0; which < 5; ++which) {
    ModelData copy = coated;
    ClearcoatData &c = copy.materials[0].clearcoat.emplace(coat);
    SheenData &s = copy.materials[0].sheen.emplace(sheen);
    const std::array<std::optional<TextureRef> *, 5> targets{&c.texture, &c.roughness_texture,
                                                             &c.normal_texture, &s.color_texture,
                                                             &s.roughness_texture};
    *targets[which] = TextureRef{0, 7};
    check(hasError(validate(copy), ModelDataError::missing_texcoord_set),
          "a clearcoat or sheen texture samples a texcoord set the mesh lacks");
    copy.nodes[1].mesh.reset();
    check(validate(copy).has_value(),
          "an unreached material's clearcoat and sheen are not checked");
  }

  check(ClearcoatData{} == ClearcoatData{} && ClearcoatData{}.normal_scale == 1.0F,
        "default clearcoat data are equal and the normal scale is 1");
  ClearcoatData other_coat;
  other_coat.normal_scale = 2.0F;
  check(!(ClearcoatData{} == other_coat), "a different clearcoat normal scale differs");
  other_coat = ClearcoatData{};
  other_coat.roughness_factor = 0.5F;
  check(!(ClearcoatData{} == other_coat), "a different clearcoat roughness differs");
  check(SheenData{} == SheenData{} && SheenData{}.color_factor == std::array<float, 3>{},
        "default sheen data are equal and black");
  SheenData other_sheen;
  other_sheen.color_factor = {0.0F, 0.0F, 0.1F};
  check(!(SheenData{} == other_sheen), "a different sheen color differs");
  MaterialData plain_coat;
  MaterialData with_layers;
  with_layers.clearcoat.emplace();
  check(!(plain_coat == with_layers), "a material with clearcoat differs from one without");
  with_layers.clearcoat.reset();
  with_layers.sheen.emplace();
  check(!(plain_coat == with_layers), "a material with sheen differs from one without");
  with_layers.sheen.reset();
  check(plain_coat == with_layers, "materials without these extensions are equal");

  // KHR_materials_iridescence and KHR_materials_dispersion (#506): valid values pass (also a
  // thickness maximum below the minimum), both textures are checked for texcoord sets, and
  // equality counts presence and every member.
  ModelData filmed = makeModel();
  auto &film = withIridescence(filmed);
  filmed.materials[0].dispersion = 0.0F;
  check(validate(filmed).has_value(), "iridescence and dispersion with the defaults are valid");
  check(film.ior == 1.3F && film.thickness_min == 100.0F && film.thickness_max == 400.0F &&
            film.factor == 0.0F,
        "the iridescence defaults are those of the extension");
  film.factor = 1.0F;
  film.ior = 1.0F;
  film.thickness_min = 500.0F;
  film.thickness_max = 0.0F;
  film.texture = TextureRef{0, 0};
  film.thickness_texture = TextureRef{0, 0};
  filmed.materials[0].dispersion = 10.0F;
  check(validate(filmed).has_value(),
        "boundary values, an inverted thickness range and set 0 are valid");
  for (std::size_t which = 0; which < 2; ++which) {
    ModelData copy = filmed;
    IridescenceData &f = copy.materials[0].iridescence.emplace(film);
    (which == 0 ? f.texture : f.thickness_texture) = TextureRef{0, 7};
    check(hasError(validate(copy), ModelDataError::missing_texcoord_set),
          "an iridescence texture samples a texcoord set the mesh lacks");
    copy.nodes[1].mesh.reset();
    check(validate(copy).has_value(), "an unreached material's iridescence is not checked");
  }
  IridescenceData other_film;
  other_film.ior = 1.5F;
  check(IridescenceData{} == IridescenceData{} && !(IridescenceData{} == other_film),
        "iridescence data compare by value");
  other_film = IridescenceData{};
  other_film.thickness_max = 401.0F;
  check(!(IridescenceData{} == other_film), "a different thickness maximum differs");
  MaterialData plain_film;
  MaterialData with_film;
  with_film.iridescence.emplace();
  check(!(plain_film == with_film), "a material with iridescence differs from one without");
  with_film.iridescence.reset();
  with_film.dispersion = 0.0F;
  check(!(plain_film == with_film), "a material with dispersion 0 differs from one without");
  with_film.dispersion.reset();
  check(plain_film == with_film, "materials without these extensions are equal");

  // KHR_materials_anisotropy and KHR_materials_diffuse_transmission (#506): the defaults and the
  // boundary values are valid (any finite rotation, also beyond a full turn), the textures are
  // checked for texcoord sets, and equality counts presence and every member.
  ModelData aniso = makeModel();
  auto &an = withAnisotropy(aniso);
  auto &dt = withDiffuseTransmission(aniso);
  check(validate(aniso).has_value(), "anisotropy and diffuse transmission defaults are valid");
  check(an.strength == 0.0F && an.rotation == 0.0F && !an.texture && dt.factor == 0.0F &&
            dt.color_factor == std::array<float, 3>{1.0F, 1.0F, 1.0F} && !dt.texture &&
            !dt.color_texture,
        "the anisotropy and diffuse transmission defaults are those of the extensions");
  an.strength = 1.0F;
  an.rotation = -100.0F;
  an.texture = TextureRef{0, 0};
  dt.factor = 1.0F;
  dt.color_factor = {0.0F, 1.0F, 0.5F};
  dt.texture = TextureRef{0, 0};
  dt.color_texture = TextureRef{0, 0};
  check(validate(aniso).has_value(), "boundary values, a large rotation and set 0 are valid");
  for (std::size_t which = 0; which < 3; ++which) {
    ModelData copy = aniso;
    AnisotropyData &a = copy.materials[0].anisotropy.emplace(an);
    DiffuseTransmissionData &d = copy.materials[0].diffuse_transmission.emplace(dt);
    if (which == 0)
      a.texture = TextureRef{0, 7};
    else if (which == 1)
      d.texture = TextureRef{0, 7};
    else
      d.color_texture = TextureRef{0, 7};
    check(hasError(validate(copy), ModelDataError::missing_texcoord_set),
          "an anisotropy or diffuse transmission texture samples a texcoord set the mesh lacks");
    copy.nodes[1].mesh.reset();
    check(validate(copy).has_value(), "an unreached material's extension data is not checked");
  }
  AnisotropyData other_aniso;
  other_aniso.rotation = 0.5F;
  check(AnisotropyData{} == AnisotropyData{} && !(AnisotropyData{} == other_aniso),
        "anisotropy data compare by value");
  DiffuseTransmissionData other_dt;
  other_dt.color_factor = {1.0F, 1.0F, 0.0F};
  check(DiffuseTransmissionData{} == DiffuseTransmissionData{} &&
            !(DiffuseTransmissionData{} == other_dt),
        "diffuse transmission data compare by value");
  MaterialData plain_aniso;
  MaterialData with_aniso;
  with_aniso.anisotropy.emplace();
  check(!(plain_aniso == with_aniso), "a material with anisotropy differs from one without");
  with_aniso.anisotropy.reset();
  with_aniso.diffuse_transmission.emplace();
  check(!(plain_aniso == with_aniso),
        "a material with diffuse transmission differs from one without");
  with_aniso.diffuse_transmission.reset();
  check(plain_aniso == with_aniso, "materials without these extensions are equal");

  // glTF shape: one mesh with two primitives (two MeshData, two materials), used
  // by two instancing nodes; a primitive is also shared by a second mesh.
  ModelData shape = makeModel();
  shape.meshes.push_back(terreate::unwrap(quad({})));
  shape.materials.emplace_back();
  shape.primitives.push_back({1, 1});
  shape.model_meshes[0].primitives = {0, 1};
  shape.model_meshes.push_back({"shared", {1}});
  shape.nodes.emplace_back();
  shape.nodes[1].children = {2};
  shape.nodes[2].name = "instance";
  shape.nodes[2].mesh = 0;
  check(validate(shape).has_value(), "a two-primitive mesh used by two nodes is valid");
  check(shape.nodes[1].mesh == shape.nodes[2].mesh, "two nodes refer to the same mesh");
  shape.nodes[2].mesh = 1;
  check(validate(shape).has_value(), "a primitive shared by two meshes is valid");
  // A texcoord problem in the second primitive of a reached mesh is found.
  shape.meshes[1] = terreate::unwrap(quad({.uvs = false}));
  shape.materials[1].base_color_texture = TextureRef{0, 0};
  check(hasError(validate(shape), ModelDataError::missing_texcoord_set),
        "a texcoord is checked for the second primitive of a reached mesh");
  shape.nodes[1].mesh.reset();
  shape.nodes[2].mesh.reset();
  check(validate(shape).has_value(), "a mesh no node reaches is not checked for texcoords");
}

void everyError() {
  using E = ModelDataError;
  expect(E::invalid_mesh, "invalid mesh", [](ModelData &m) { m.meshes[0].attributes.clear(); });
  {
    ModelData m = makeModel();
    m.meshes[0].attributes.clear();
    const auto r = validate(m);
    check(!r && r.error().detail().find("meshes[0]") != std::string::npos &&
              r.error().detail().find("terreate.asset.mesh_data") != std::string::npos,
          "the mesh error is wrapped with its position");
  }
  expect(E::invalid_image, "invalid image", [](ModelData &m) { m.images[0].data.pop_back(); });
  {
    ModelData m = makeModel();
    m.images[0].data.pop_back();
    const auto r = validate(m);
    check(!r && r.error().detail().find("images[0]") != std::string::npos &&
              r.error().detail().find("terreate.asset.image_data") != std::string::npos,
          "the image error is wrapped with its position");
  }
  expect(E::invalid_enum, "sampler enum",
         [](ModelData &m) { m.samplers[0].wrap_u = invalidEnum<SamplerWrap>(); });
  expect(E::invalid_enum, "sampler filter enum",
         [](ModelData &m) { m.samplers[0].min_filter = invalidEnum<SamplerFilter>(); });
  expect(E::invalid_enum, "sampler mipmap enum",
         [](ModelData &m) { m.samplers[0].mipmap_mode = invalidEnum<SamplerMipmapMode>(); });
  expect(E::invalid_enum, "alpha mode enum",
         [](ModelData &m) { m.materials[0].alpha_mode = invalidEnum<MaterialAlphaMode>(); });

  expect(E::index_out_of_range, "texture image", [](ModelData &m) { m.textures[0].image = 1; });
  expect(E::index_out_of_range, "texture sampler", [](ModelData &m) { m.textures[0].sampler = 1; });
  expect(E::index_out_of_range, "texture compressed image",
         [](ModelData &m) { m.textures[0].compressed_image = 0; });
  expect(E::texture_without_source, "texture without any source",
         [](ModelData &m) { m.textures[0].image.reset(); });
  {
    // A compressed image alone is a valid source; both together are valid too.
    ModelData compressed = makeModel();
    compressed.compressed_images.emplace_back();
    compressed.textures[0].compressed_image = 0;
    check(validate(compressed).has_value(), "a texture with an image and a compressed image");
    compressed.textures[0].image.reset();
    check(validate(compressed).has_value(), "a texture with a compressed image only");
  }
  expect(E::index_out_of_range, "base color texture ref",
         [](ModelData &m) { m.materials[0].base_color_texture = TextureRef{1, 0}; });
  expect(E::index_out_of_range, "metallic roughness texture ref",
         [](ModelData &m) { m.materials[0].metallic_roughness_texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "normal texture ref",
         [](ModelData &m) { m.materials[0].normal_texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "emissive texture ref",
         [](ModelData &m) { m.materials[0].emissive_texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "occlusion texture ref",
         [](ModelData &m) { m.materials[0].occlusion_texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "specular texture ref", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "specular color texture ref", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.color_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "transmission texture ref", [](ModelData &m) {
    auto &transmission = withTransmission(m);
    transmission.texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "volume thickness texture ref", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.thickness_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "clearcoat texture ref", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "clearcoat roughness texture ref", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.roughness_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "clearcoat normal texture ref", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.normal_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "sheen color texture ref", [](ModelData &m) {
    auto &s = withSheen(m);
    s.color_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "sheen roughness texture ref", [](ModelData &m) {
    auto &s = withSheen(m);
    s.roughness_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "iridescence texture ref", [](ModelData &m) {
    auto &i = withIridescence(m);
    i.texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "iridescence thickness texture ref", [](ModelData &m) {
    auto &i = withIridescence(m);
    i.thickness_texture = TextureRef{5, 0};
  });
  expect(E::index_out_of_range, "anisotropy texture ref",
         [](ModelData &m) { withAnisotropy(m).texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "diffuse transmission texture ref",
         [](ModelData &m) { withDiffuseTransmission(m).texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "diffuse transmission color texture ref",
         [](ModelData &m) { withDiffuseTransmission(m).color_texture = TextureRef{5, 0}; });
  expect(E::index_out_of_range, "primitive mesh", [](ModelData &m) { m.primitives[0].mesh = 1; });
  expect(E::index_out_of_range, "primitive material",
         [](ModelData &m) { m.primitives[0].material = 1; });
  expect(E::index_out_of_range, "node mesh", [](ModelData &m) { m.nodes[1].mesh = 1; });
  expect(E::index_out_of_range, "mesh primitive",
         [](ModelData &m) { m.model_meshes[0].primitives = {0, 1}; });
  expect(E::empty_model_mesh, "empty mesh",
         [](ModelData &m) { m.model_meshes[0].primitives.clear(); });
  expect(E::empty_model_mesh, "empty mesh that no node uses", [](ModelData &m) {
    m.nodes[1].mesh.reset();
    m.model_meshes[0].primitives.clear();
  });
  expect(E::index_out_of_range, "mesh primitive that no node uses", [](ModelData &m) {
    m.nodes[1].mesh.reset();
    m.model_meshes[0].primitives = {7};
  });
  expect(E::index_out_of_range, "node child", [](ModelData &m) { m.nodes[1].children = {2}; });
  expect(E::index_out_of_range, "scene root", [](ModelData &m) { m.scenes[0].roots = {2}; });
  expect(E::index_out_of_range, "default scene", [](ModelData &m) { m.default_scene = 1; });
  expect(E::index_out_of_range, "default scene without scenes", [](ModelData &m) {
    m.scenes.clear();
    m.default_scene = 0;
  });

  expect(E::invalid_material_value, "base color above 1",
         [](ModelData &m) { m.materials[0].base_color_factor[3] = 1.5F; });
  expect(E::invalid_material_value, "base color NaN",
         [](ModelData &m) { m.materials[0].base_color_factor[0] = kNaN; });
  expect(E::invalid_material_value, "metallic below 0",
         [](ModelData &m) { m.materials[0].metallic_factor = -0.1F; });
  expect(E::invalid_material_value, "roughness infinite",
         [](ModelData &m) { m.materials[0].roughness_factor = kInf; });
  expect(E::invalid_material_value, "normal scale NaN",
         [](ModelData &m) { m.materials[0].normal_scale = kNaN; });
  expect(E::invalid_material_value, "emissive above 1",
         [](ModelData &m) { m.materials[0].emissive_factor[1] = 2.0F; });
  expect(E::invalid_material_value, "occlusion strength above 1",
         [](ModelData &m) { m.materials[0].occlusion_strength = 1.01F; });
  expect(E::invalid_material_value, "negative cutoff",
         [](ModelData &m) { m.materials[0].alpha_cutoff = -1.0F; });
  expect(E::invalid_material_value, "NaN cutoff",
         [](ModelData &m) { m.materials[0].alpha_cutoff = kNaN; });
  // KHR_materials_ior and KHR_materials_specular (#476).
  expect(E::invalid_material_value, "ior below 1",
         [](ModelData &m) { m.materials[0].ior = 0.99F; });
  expect(E::invalid_material_value, "ior zero", [](ModelData &m) { m.materials[0].ior = 0.0F; });
  expect(E::invalid_material_value, "ior NaN", [](ModelData &m) { m.materials[0].ior = kNaN; });
  expect(E::invalid_material_value, "ior infinite",
         [](ModelData &m) { m.materials[0].ior = kInf; });
  expect(E::invalid_material_value, "specular factor above 1", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.factor = 1.5F;
  });
  expect(E::invalid_material_value, "specular factor negative", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.factor = -0.1F;
  });
  expect(E::invalid_material_value, "specular factor NaN", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.factor = kNaN;
  });
  expect(E::invalid_material_value, "specular color negative", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.color_factor[2] = -1.0F;
  });
  expect(E::invalid_material_value, "specular color infinite", [](ModelData &m) {
    auto &specular = withSpecular(m);
    specular.color_factor[0] = kInf;
  });
  expect(E::invalid_material_value, "specular texture transform NaN", [](ModelData &m) {
    auto &specular = withSpecular(m);
    TextureTransform transform;
    transform.rotation = kNaN;
    specular.texture = TextureRef{0, 0, transform};
  });

  // KHR_materials_transmission and KHR_materials_volume (#476).
  expect(E::invalid_material_value, "transmission factor above 1", [](ModelData &m) {
    auto &transmission = withTransmission(m);
    transmission.factor = 1.5F;
  });
  expect(E::invalid_material_value, "transmission factor negative", [](ModelData &m) {
    auto &transmission = withTransmission(m);
    transmission.factor = -0.1F;
  });
  expect(E::invalid_material_value, "transmission factor NaN", [](ModelData &m) {
    auto &transmission = withTransmission(m);
    transmission.factor = kNaN;
  });
  expect(E::invalid_material_value, "thickness negative", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.thickness_factor = -1.0F;
  });
  expect(E::invalid_material_value, "thickness infinite", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.thickness_factor = kInf;
  });
  expect(E::invalid_material_value, "attenuation distance zero", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.attenuation_distance = 0.0F;
  });
  expect(E::invalid_material_value, "attenuation distance negative", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.attenuation_distance = -1.0F;
  });
  expect(E::invalid_material_value, "attenuation distance infinite (empty means infinite)",
         [](ModelData &m) {
           auto &volume = withVolume(m);
           volume.attenuation_distance = kInf;
         });
  expect(E::invalid_material_value, "attenuation distance NaN", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.attenuation_distance = kNaN;
  });
  expect(E::invalid_material_value, "attenuation color above 1", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.attenuation_color[1] = 1.5F;
  });
  expect(E::invalid_material_value, "attenuation color negative", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.attenuation_color[0] = -0.1F;
  });
  expect(E::invalid_material_value, "attenuation color NaN", [](ModelData &m) {
    auto &volume = withVolume(m);
    volume.attenuation_color[2] = kNaN;
  });
  expect(E::invalid_material_value, "thickness texture transform NaN", [](ModelData &m) {
    auto &volume = withVolume(m);
    TextureTransform transform;
    transform.rotation = kNaN;
    volume.thickness_texture = TextureRef{0, 0, transform};
  });

  // KHR_materials_clearcoat and KHR_materials_sheen (#476).
  expect(E::invalid_material_value, "clearcoat factor above 1", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.factor = 1.5F;
  });
  expect(E::invalid_material_value, "clearcoat factor negative", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.factor = -0.1F;
  });
  expect(E::invalid_material_value, "clearcoat factor NaN", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.factor = kNaN;
  });
  expect(E::invalid_material_value, "clearcoat roughness above 1", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.roughness_factor = 1.5F;
  });
  expect(E::invalid_material_value, "clearcoat roughness negative", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.roughness_factor = -0.1F;
  });
  expect(E::invalid_material_value, "clearcoat roughness NaN", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.roughness_factor = kNaN;
  });
  expect(E::invalid_material_value, "clearcoat normal scale NaN", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.normal_scale = kNaN;
  });
  expect(E::invalid_material_value, "clearcoat normal scale infinite", [](ModelData &m) {
    auto &c = withClearcoat(m);
    c.normal_scale = kInf;
  });
  expect(E::invalid_material_value, "sheen color above 1", [](ModelData &m) {
    auto &s = withSheen(m);
    s.color_factor[1] = 1.5F;
  });
  expect(E::invalid_material_value, "sheen color negative", [](ModelData &m) {
    auto &s = withSheen(m);
    s.color_factor[0] = -0.1F;
  });
  expect(E::invalid_material_value, "sheen color NaN", [](ModelData &m) {
    auto &s = withSheen(m);
    s.color_factor[2] = kNaN;
  });
  expect(E::invalid_material_value, "sheen roughness above 1", [](ModelData &m) {
    auto &s = withSheen(m);
    s.roughness_factor = 1.5F;
  });
  expect(E::invalid_material_value, "sheen roughness negative", [](ModelData &m) {
    auto &s = withSheen(m);
    s.roughness_factor = -0.1F;
  });
  expect(E::invalid_material_value, "sheen roughness NaN", [](ModelData &m) {
    auto &s = withSheen(m);
    s.roughness_factor = kNaN;
  });
  expect(E::invalid_material_value, "clearcoat normal texture transform NaN", [](ModelData &m) {
    auto &c = withClearcoat(m);
    TextureTransform transform;
    transform.rotation = kNaN;
    c.normal_texture = TextureRef{0, 0, transform};
  });

  // KHR_materials_iridescence and KHR_materials_dispersion (#506).
  expect(E::invalid_material_value, "iridescence factor above 1",
         [](ModelData &m) { withIridescence(m).factor = 1.5F; });
  expect(E::invalid_material_value, "iridescence factor negative",
         [](ModelData &m) { withIridescence(m).factor = -0.1F; });
  expect(E::invalid_material_value, "iridescence factor NaN",
         [](ModelData &m) { withIridescence(m).factor = kNaN; });
  expect(E::invalid_material_value, "iridescence ior below 1",
         [](ModelData &m) { withIridescence(m).ior = 0.99F; });
  expect(E::invalid_material_value, "iridescence ior NaN",
         [](ModelData &m) { withIridescence(m).ior = kNaN; });
  expect(E::invalid_material_value, "iridescence ior infinite",
         [](ModelData &m) { withIridescence(m).ior = kInf; });
  expect(E::invalid_material_value, "iridescence minimum thickness negative",
         [](ModelData &m) { withIridescence(m).thickness_min = -1.0F; });
  expect(E::invalid_material_value, "iridescence minimum thickness NaN",
         [](ModelData &m) { withIridescence(m).thickness_min = kNaN; });
  expect(E::invalid_material_value, "iridescence maximum thickness negative",
         [](ModelData &m) { withIridescence(m).thickness_max = -1.0F; });
  expect(E::invalid_material_value, "iridescence maximum thickness infinite",
         [](ModelData &m) { withIridescence(m).thickness_max = kInf; });
  expect(E::invalid_material_value, "dispersion negative",
         [](ModelData &m) { m.materials[0].dispersion = -0.1F; });
  expect(E::invalid_material_value, "dispersion NaN",
         [](ModelData &m) { m.materials[0].dispersion = kNaN; });
  expect(E::invalid_material_value, "dispersion infinite",
         [](ModelData &m) { m.materials[0].dispersion = kInf; });
  expect(E::invalid_material_value, "iridescence thickness texture transform NaN",
         [](ModelData &m) {
           TextureTransform transform;
           transform.rotation = kNaN;
           withIridescence(m).thickness_texture = TextureRef{0, 0, transform};
         });

  // KHR_materials_anisotropy and KHR_materials_diffuse_transmission (#506).
  expect(E::invalid_material_value, "anisotropy strength above 1",
         [](ModelData &m) { withAnisotropy(m).strength = 1.5F; });
  expect(E::invalid_material_value, "anisotropy strength negative",
         [](ModelData &m) { withAnisotropy(m).strength = -0.1F; });
  expect(E::invalid_material_value, "anisotropy strength NaN",
         [](ModelData &m) { withAnisotropy(m).strength = kNaN; });
  expect(E::invalid_material_value, "anisotropy rotation NaN",
         [](ModelData &m) { withAnisotropy(m).rotation = kNaN; });
  expect(E::invalid_material_value, "anisotropy rotation infinite",
         [](ModelData &m) { withAnisotropy(m).rotation = kInf; });
  expect(E::invalid_material_value, "diffuse transmission factor above 1",
         [](ModelData &m) { withDiffuseTransmission(m).factor = 1.5F; });
  expect(E::invalid_material_value, "diffuse transmission factor negative",
         [](ModelData &m) { withDiffuseTransmission(m).factor = -0.1F; });
  expect(E::invalid_material_value, "diffuse transmission factor NaN",
         [](ModelData &m) { withDiffuseTransmission(m).factor = kNaN; });
  expect(E::invalid_material_value, "diffuse transmission color above 1",
         [](ModelData &m) { withDiffuseTransmission(m).color_factor = {1.0F, 2.0F, 1.0F}; });
  expect(E::invalid_material_value, "diffuse transmission color negative",
         [](ModelData &m) { withDiffuseTransmission(m).color_factor = {-0.1F, 1.0F, 1.0F}; });
  expect(E::invalid_material_value, "diffuse transmission color NaN",
         [](ModelData &m) { withDiffuseTransmission(m).color_factor = {1.0F, kNaN, 1.0F}; });
  expect(E::invalid_material_value, "anisotropy texture transform NaN", [](ModelData &m) {
    TextureTransform transform;
    transform.rotation = kNaN;
    withAnisotropy(m).texture = TextureRef{0, 0, transform};
  });
  expect(E::invalid_material_value, "diffuse transmission color texture transform NaN",
         [](ModelData &m) {
           TextureTransform transform;
           transform.rotation = kNaN;
           withDiffuseTransmission(m).color_texture = TextureRef{0, 0, transform};
         });

  expect(E::invalid_transform, "NaN translation",
         [](ModelData &m) { std::get<TrsTransform>(m.nodes[1].transform).translation[1] = kNaN; });
  expect(E::invalid_transform, "infinite scale",
         [](ModelData &m) { std::get<TrsTransform>(m.nodes[1].transform).scale[0] = kInf; });
  expect(E::invalid_transform, "zero quaternion", [](ModelData &m) {
    std::get<TrsTransform>(m.nodes[1].transform).rotation = {0, 0, 0, 0};
  });
  expect(E::invalid_transform, "non-unit quaternion", [](ModelData &m) {
    std::get<TrsTransform>(m.nodes[1].transform).rotation = {0, 0, 0, 2};
  });
  expect(E::invalid_transform, "NaN quaternion", [](ModelData &m) {
    std::get<TrsTransform>(m.nodes[1].transform).rotation = {kNaN, 0, 0, 1};
  });
  expect(E::invalid_transform, "infinite matrix", [](ModelData &m) {
    MatrixTransform matrix;
    matrix.matrix[12] = kInf;
    m.nodes[1].transform = matrix;
  });

  expect(E::multiple_parents, "two parents", [](ModelData &m) {
    m.nodes.emplace_back();
    m.nodes[2].children = {1};
  });
  expect(E::multiple_parents, "a child listed twice",
         [](ModelData &m) { m.nodes[0].children = {1, 1}; });
  expect(E::node_cycle, "self child", [](ModelData &m) {
    m.nodes.emplace_back();
    m.nodes[2].children = {2};
  });
  expect(E::multiple_parents, "a child that is its own and another node's child",
         [](ModelData &m) { m.nodes[1].children = {1}; });
  expect(E::node_cycle, "two-node cycle", [](ModelData &m) { m.nodes[1].children = {0}; });
  expect(E::node_cycle, "a detached cycle", [](ModelData &m) {
    m.nodes.resize(4);
    m.nodes[2].children = {3};
    m.nodes[3].children = {2};
  });
  expect(E::node_cycle, "a node below a detached cycle", [](ModelData &m) {
    m.nodes.resize(4);
    m.nodes[2].children = {2, 3};
  });

  expect(E::invalid_scene_root, "a root with a parent",
         [](ModelData &m) { m.scenes[0].roots = {0, 1}; });
  expect(E::invalid_scene_root, "a root twice", [](ModelData &m) { m.scenes[0].roots = {0, 0}; });

  expect(E::missing_texcoord_set, "texcoord set missing on the mesh",
         [](ModelData &m) { m.materials[0].base_color_texture = TextureRef{0, 1}; });
  expect(E::missing_texcoord_set, "mesh without uv",
         [](ModelData &m) { m.meshes[0] = terreate::unwrap(box({.uvs = false})); });
  expect(E::missing_texcoord_set, "normal texture texcoord",
         [](ModelData &m) { m.materials[0].normal_texture = TextureRef{0, 3}; });
  expect(E::missing_texcoord_set, "metallic roughness texcoord",
         [](ModelData &m) { m.materials[0].metallic_roughness_texture = TextureRef{0, 3}; });
  expect(E::missing_texcoord_set, "emissive texcoord",
         [](ModelData &m) { m.materials[0].emissive_texture = TextureRef{0, 3}; });
  expect(E::missing_texcoord_set, "occlusion texcoord",
         [](ModelData &m) { m.materials[0].occlusion_texture = TextureRef{0, 3}; });

  expect(E::invalid_custom_entry, "empty custom key",
         [](ModelData &m) { m.custom.push_back({"", std::string("v")}); });
  expect(E::invalid_custom_entry, "repeated custom key", [](ModelData &m) {
    m.custom.push_back({"k", std::string("v")});
    m.custom.push_back({"k", std::vector<std::byte>{std::byte{1}}});
  });
  expect(E::invalid_unsupported_entry, "empty unsupported kind",
         [](ModelData &m) { m.unsupported.push_back({"", "Walk", ""}); });

  check(std::string(model_data_error_category().name()) == "terreate.asset.model_data",
        "category name");
  check(!model_data_error_category().message(static_cast<int>(ModelDataError::node_cycle)).empty(),
        "messages exist");
}

void hierarchy() {
  // A long chain: 300000 nodes, each the child of the previous one. The check
  // is iterative, so this neither overflows the stack nor takes long.
  constexpr std::size_t n = 300000;
  ModelData chain;
  chain.nodes.resize(n);
  for (std::size_t i = 0; i + 1 < n; ++i)
    chain.nodes[i].children = {i + 1};
  chain.scenes.push_back({"", {0}});
  check(validate(chain).has_value(), "a long chain is valid");
  chain.nodes[n - 1].children = {0};
  check(hasError(validate(chain), ModelDataError::node_cycle), "a long cycle is detected");
  chain.nodes[n - 1].children = {n / 2};
  check(hasError(validate(chain), ModelDataError::multiple_parents),
        "a long chain closing on a middle node has two parents");

  // A wide tree and a forest with several scenes.
  ModelData wide;
  wide.nodes.resize(1001);
  for (std::size_t i = 1; i < wide.nodes.size(); ++i)
    wide.nodes[0].children.push_back(i);
  wide.scenes.push_back({"a", {0}});
  wide.scenes.push_back({"b", {0}});
  check(validate(wide).has_value(), "a wide tree under two scenes is valid");
}

void copyIndependence() {
  const ModelData original = makeModel();
  ModelData copy = original;
  copy.meshes[0].attributes.clear();
  copy.images[0].data.clear();
  copy.nodes[0].children.clear();
  copy.materials[0].name = "changed";
  copy.custom.push_back({"k", std::string("v")});
  check(validate(original).has_value() && original.nodes[0].children.size() == 1 &&
            original.materials[0].name == "paint" && original.custom.empty(),
        "a copy owns its meshes, images, nodes, materials and lists");
  ModelData moved = makeModel();
  const ModelData taken = std::move(moved);
  check(validate(taken).has_value(), "a moved-to model is valid");
}

void metadata() {
  ModelData model = makeModel();
  model.custom.push_back({"generator", std::string("test")});
  model.custom.push_back({"blob", std::vector<std::byte>{std::byte{1}, std::byte{2}}});
  model.unsupported.push_back({"animation", "Walk", "3 channels"});
  model.unsupported.push_back({"skin", "", ""});
  model.unsupported.push_back({"camera", "main", ""});
  model.unsupported.push_back({"light", "sun", "KHR_lights_punctual"});
  check(validate(model).has_value(), "custom and unsupported entries are valid");
  const ModelData copy = model;
  check(copy.custom == model.custom && copy.unsupported == model.unsupported,
        "entries survive a copy unchanged");
  check(std::get<std::string>(copy.custom[0].value) == "test" &&
            std::get<std::vector<std::byte>>(copy.custom[1].value).size() == 2,
        "custom values keep their content");
  check(copy.unsupported[0].kind == "animation" && copy.unsupported[0].detail == "3 channels" &&
            copy.unsupported.size() == 4,
        "unsupported entries keep their content");
}

} // namespace

int main() noexcept {
  validModels();
  everyError();
  hierarchy();
  copyIndependence();
  metadata();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: model-data=PASS\n", test_name);
  return EXIT_SUCCESS;
}
