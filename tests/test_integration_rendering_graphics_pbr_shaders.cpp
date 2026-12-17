// #289 part 2 (CPU half): the PBR preset's SPIR-V blobs, data blocks and descriptions. Nothing here
// creates a Vulkan instance or a device.
//   1. Every blob is a well-formed module (the magic number, an instruction stream that ends
//   exactly
//      at the end), declares only the Shader capability (in particular NOT
//      DemoteToHelperInvocation, which would need a device feature), has one `main` entry point of
//      the right stage, and reads exactly the vertex input locations of its variant; the fragment
//      blob has the four specialization constants of PbrVariant. The words are pinned with golden
//      hashes (they change with the GLSL AND with the glslang version; regenerate with
//      integrations/rendering-graphics/shaders/make_mesh_spirv.sh and read the new values here).
//   2. The packing of the material, environment and frame blocks, byte by byte, and the
//      specialization data.
//   3. The descriptions: the three set layouts, the pipeline layout, the pipeline description, the
//      default textures, and the argument checks of the recorder that need no device.
#include <terreate/geometry/matrix.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/integration/rendering_graphics/pbr_draw.hpp>
#include <terreate/integration/rendering_graphics/pbr_shaders.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/view.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace rendering = terreate::rendering;
namespace rg = terreate::integration::rendering_graphics;

const char *test_name = "integration.rendering_graphics.pbr_shaders";
int failures = 0;

rg::PbrShader rawShader(std::uint8_t value) {
  rg::PbrShader shader{};
  std::memcpy(&shader, &value, sizeof(shader));
  return shader;
}

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

std::uint64_t fnv1a(std::span<const std::uint32_t> words) {
  std::uint64_t hash = 1469598103934665603ULL;
  for (const std::uint32_t word : words) {
    for (int shift = 0; shift < 32; shift += 8) {
      hash ^= (word >> shift) & 0xFFU;
      hash *= 1099511628211ULL;
    }
  }
  return hash;
}

struct Module {
  std::set<std::uint32_t> input_locations;
  std::set<std::uint32_t> spec_ids;
  std::set<std::uint32_t> descriptor_sets; // the sets the module declares resources in
  std::set<std::uint32_t> capabilities;
  std::vector<std::string> entry_names;
  std::vector<std::uint32_t> entry_models;
  bool well_formed = false;
};

std::string wordsToString(const std::uint32_t *begin, std::size_t count) {
  std::string text;
  for (std::size_t i = 0; i < count; ++i) {
    for (int b = 0; b < 4; ++b) {
      const char c = static_cast<char>((begin[i] >> (8 * b)) & 0xFFU);
      if (c == 0)
        return text;
      text.push_back(c);
    }
  }
  return text;
}

Module parse(std::span<const std::uint32_t> words) {
  Module module;
  if (words.size() < 5 || words[0] != 0x07230203U)
    return module;
  std::map<std::uint32_t, std::uint32_t> locations;
  std::set<std::uint32_t> builtins;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> variables; // id, storage class
  std::size_t at = 5;
  while (at < words.size()) {
    const std::uint32_t count = words[at] >> 16;
    const std::uint32_t op = words[at] & 0xFFFFU;
    if (count == 0 || at + count > words.size())
      return module;
    const std::uint32_t *w = &words[at];
    if (op == 17) // OpCapability
      module.capabilities.insert(w[1]);
    if (op == 15) { // OpEntryPoint
      module.entry_models.push_back(w[1]);
      module.entry_names.push_back(wordsToString(w + 3, count - 3));
    }
    if (op == 71) { // OpDecorate
      if (w[2] == 30)
        locations[w[1]] = w[3];
      if (w[2] == 11)
        builtins.insert(w[1]);
      if (w[2] == 34) // DescriptorSet
        module.descriptor_sets.insert(w[3]);
      if (w[2] == 1)
        module.spec_ids.insert(w[3]);
    }
    if (op == 59) // OpVariable: result type, result id, storage class
      variables.emplace_back(w[2], w[3]);
    at += count;
  }
  for (const auto &[id, storage] : variables) {
    if (storage == 1 && !builtins.contains(id) && locations.contains(id))
      module.input_locations.insert(locations[id]);
  }
  module.well_formed = at == words.size();
  return module;
}

void checkBlob(rg::PbrShader shader, const char *name, std::uint32_t model,
               const std::set<std::uint32_t> &inputs, std::uint64_t golden,
               const std::set<std::uint32_t> &sets = {}) {
  const auto words = rg::pbrShaderSpirv(shader);
  if (!check(!words.empty(), std::string(name) + ": the blob is not empty"))
    return;
  const Module module = parse(words);
  check(module.well_formed, std::string(name) + ": the instruction stream is well formed");
  check(module.capabilities == std::set<std::uint32_t>{1},
        std::string(name) + ": only the Shader capability (no DemoteToHelperInvocation)");
  check(module.entry_names == std::vector<std::string>{"main"} &&
            module.entry_models == std::vector<std::uint32_t>{model},
        std::string(name) + ": one entry point `main` of the right stage");
  if (model == 0)
    check(module.input_locations == inputs, std::string(name) + ": the vertex input locations");
  else
    check(module.spec_ids == std::set<std::uint32_t>{0, 1, 2, 3} && module.descriptor_sets == sets,
          std::string(name) + ": the four specialization constants and the declared sets");
  const std::uint64_t hash = fnv1a(words);
  check(hash == golden, std::string(name) + ": golden hash is " + std::to_string(hash));
  const auto binary = graphics::SpirvBinary::fromWords(words);
  check(static_cast<bool>(binary), std::string(name) + ": SpirvBinary accepts the words");
}

// ---- 1. the blobs
// ---------------------------------------------------------------------------------

void testBlobs() {
  checkBlob(rg::PbrShader::vertex_pbr, "vertex_pbr", 0, {0, 1, 2}, 17008012885883084469ULL);
  checkBlob(rg::PbrShader::vertex_pbr_color, "vertex_pbr_color", 0, {0, 1, 2, 3},
            9826635519973132051ULL);
  checkBlob(rg::PbrShader::vertex_pbr_tangent, "vertex_pbr_tangent", 0, {0, 1, 2, 4},
            6515404542096527883ULL);
  checkBlob(rg::PbrShader::vertex_pbr_tangent_color, "vertex_pbr_tangent_color", 0, {0, 1, 2, 3, 4},
            17756204809533171023ULL);
  checkBlob(rg::PbrShader::fragment_pbr, "fragment_pbr", 4, {}, 17572480207436133308ULL, {0, 1, 2});
  // The no-IBL blob declares no resource in set 2 (a constant could not remove it).
  checkBlob(rg::PbrShader::fragment_pbr_ambient, "fragment_pbr_ambient", 4, {},
            15856158078792577966ULL, {0, 1});
  check(rg::pbrShaderSpirv(rawShader(99)).empty(), "an unknown shader has no words");
  check(rg::pbrVertexShaderFor(false, false) == rg::PbrShader::vertex_pbr &&
            rg::pbrVertexShaderFor(true, false) == rg::PbrShader::vertex_pbr_color &&
            rg::pbrVertexShaderFor(false, true) == rg::PbrShader::vertex_pbr_tangent &&
            rg::pbrVertexShaderFor(true, true) == rg::PbrShader::vertex_pbr_tangent_color,
        "pbrVertexShaderFor");
}

// ---- 2. the blocks
// --------------------------------------------------------------------------------

void testMaterialPacking() {
  const auto defaults = rg::packPbrMaterial(rendering::defaultMaterial());
  if (check(static_cast<bool>(defaults), "the default material packs")) {
    check(defaults->base_color_factor == std::array<float, 4>{1, 1, 1, 1}, "default base colour");
    check(defaults->factors == std::array<float, 4>{1, 1, 1, 1}, "default factors");
    check(defaults->alpha[0] == 0.5F, "default cutoff");
    check(defaults->modes == std::array<std::uint32_t, 4>{1, 0, 0, 0}, "default modes");
    for (const auto &slot : defaults->slots)
      check(slot.info == std::array<std::uint32_t, 4>{0, 0, 0, 0} &&
                slot.row0 == std::array<float, 4>{1, 0, 0, 0} &&
                slot.row1 == std::array<float, 4>{0, 1, 0, 0},
            "an empty slot: not present, identity transform");
  }

  rendering::Material m = rendering::defaultMaterial();
  m.base_color_factor = {0.1F, 0.2F, 0.3F, 0.4F};
  m.metallic_factor = 0.25F;
  m.roughness_factor = 0.75F;
  m.normal_scale = 2.0F;
  m.occlusion_strength = 0.5F;
  m.emissive_factor = {0.5F, 0.25F, 0.125F};
  m.emissive_strength = 4.0F;
  m.alpha_mode = rendering::AlphaMode::mask;
  m.alpha_cutoff = 0.3F;
  m.double_sided = true;
  m.unlit = true;
  rendering::TextureTransform transform;
  transform.offset = {0.25F, 0.5F};
  transform.rotation = 1.5707963267948966F; // 90 degrees
  transform.scale = {2.0F, 3.0F};
  m.normal_texture = rendering::TextureSlot{7, 0, transform, rendering::TextureRole::normal_map};
  m.emissive_texture =
      rendering::TextureSlot{1, 0, std::nullopt, rendering::TextureRole::srgb_color};
  const auto packed = rg::packPbrMaterial(m);
  if (check(static_cast<bool>(packed), "a full material packs")) {
    check(packed->base_color_factor == m.base_color_factor, "base colour");
    check(packed->emissive == std::array<float, 4>{2.0F, 1.0F, 0.5F, 0.0F},
          "emissive is factor * strength");
    check(packed->factors == std::array<float, 4>{0.25F, 0.75F, 2.0F, 0.5F}, "factors");
    check(packed->alpha[0] == 0.3F, "alpha cutoff");
    check(packed->modes == std::array<std::uint32_t, 4>{2, 1, 1, 0}, "modes");
    const auto &normal = packed->slots[static_cast<std::size_t>(rg::PbrSlot::normal)];
    check(normal.info[0] == 1 && normal.info[1] == 0, "normal slot present");
    // R(90) S(2, 3): row0 = (cos * sx, -sin * sy, tx) = (0, -3, 0.25), row1 = (sin * sx, cos * sy,
    // ty) = (2, 0, 0.5).
    check(std::fabs(normal.row0[0]) < 1e-6F && std::fabs(normal.row0[1] + 3.0F) < 1e-6F &&
              normal.row0[2] == 0.25F,
          "row 0 of the transform");
    check(std::fabs(normal.row1[0] - 2.0F) < 1e-6F && std::fabs(normal.row1[1]) < 1e-6F &&
              normal.row1[2] == 0.5F,
          "row 1 of the transform");
    check(packed->slots[static_cast<std::size_t>(rg::PbrSlot::emissive)].info[0] == 1,
          "emissive slot present");
    check(packed->slots[static_cast<std::size_t>(rg::PbrSlot::base_color)].info[0] == 0,
          "base colour slot absent");
  }

  // The texture coordinate set: the transform's override wins; the preset reads set 0 only.
  rendering::Material set1 = rendering::defaultMaterial();
  set1.base_color_texture =
      rendering::TextureSlot{0, 1, std::nullopt, rendering::TextureRole::srgb_color};
  check(hasError(rg::packPbrMaterial(set1), rg::PbrError::unsupported_texcoord_set),
        "texcoord set 1 is refused by default");
  check(static_cast<bool>(rg::packPbrMaterial(set1, {.texcoord_set_count = 2})),
        "texcoord set 1 is accepted when the shader has two sets");
  rendering::TextureTransform override_set;
  override_set.texcoord = 1U;
  set1.base_color_texture =
      rendering::TextureSlot{0, 0, override_set, rendering::TextureRole::srgb_color};
  check(hasError(rg::packPbrMaterial(set1), rg::PbrError::unsupported_texcoord_set),
        "the transform's texcoord override is the set that is read");

  rendering::Material bad = rendering::defaultMaterial();
  bad.alpha_mode = rendering::AlphaMode{};
  check(!rg::packPbrMaterial(bad) &&
            rg::packPbrMaterial(bad).error().code() == rendering::validate(bad).error().code(),
        "rendering::validate's error is returned unchanged");
}

void testOtherBlocks() {
  const rendering::PerspectiveFov fov{0.8F, 1.0F, 0.1F, 50.0F};
  const rendering::ProjectionOptions options{.depth = terreate::geometry::DepthRange::zero_to_one,
                                             .reversed_z = false,
                                             .infinite_far = false};
  const auto view_matrix = rendering::lookAt({1.0F, 2.0F, 5.0F}, {0, 0, 0}, {0, 1, 0});
  const auto projection = rendering::perspectiveFov(fov, options);
  const auto view = rendering::makeView(*view_matrix, *projection, options);
  const auto frame = rg::pbrFrameUniforms(*view, rendering::DirectionalLight{}, {0.1F, 0.1F, 0.1F});
  if (check(static_cast<bool>(frame), "pbrFrameUniforms")) {
    check(std::fabs(frame->camera_position[0] - 1.0F) < 1e-5F &&
              std::fabs(frame->camera_position[1] - 2.0F) < 1e-5F &&
              std::fabs(frame->camera_position[2] - 5.0F) < 1e-5F &&
              frame->camera_position[3] == 1.0F,
          "the camera position is the eye");
    const auto mesh =
        rg::meshFrameUniforms(*view, rendering::DirectionalLight{}, {0.1F, 0.1F, 0.1F});
    check(frame->mesh.view_projection == mesh->view_projection &&
              frame->mesh.light_direction == mesh->light_direction &&
              frame->mesh.light_color == mesh->light_color && frame->mesh.ambient == mesh->ambient,
          "the prefix is MeshFrameUniforms");
  }

  std::array<std::array<float, 4>, 9> sh{};
  for (std::size_t k = 0; k < 9; ++k)
    sh[k] = {static_cast<float>(k), static_cast<float>(k) + 0.5F, -static_cast<float>(k), 0.0F};
  const std::array<double, 9> rotation{0, 1, 0, -1, 0, 0, 0, 0, 1};
  const auto ibl = rg::pbrIblUniforms(sh, rotation, 2.0, 6);
  if (check(static_cast<bool>(ibl), "pbrIblUniforms")) {
    check(ibl->sh == sh, "SH9");
    check(ibl->rotation0 == std::array<float, 4>{0, 1, 0, 0} &&
              ibl->rotation1 == std::array<float, 4>{-1, 0, 0, 0} &&
              ibl->rotation2 == std::array<float, 4>{0, 0, 1, 0},
          "the rotation rows (row-major, d_env = R * d)");
    check(ibl->params[0] == 2.0F && ibl->params[1] == 6.0F, "intensity and mip count");
  }
  check(hasError(rg::pbrIblUniforms(sh, rotation, -1.0, 6), rg::PbrError::invalid_request),
        "negative intensity");
  check(hasError(rg::pbrIblUniforms(sh, rotation, 1.0, 0), rg::PbrError::invalid_request),
        "zero mips");
  auto nan_sh = sh;
  nan_sh[3][1] = std::nanf("");
  check(hasError(rg::pbrIblUniforms(nan_sh, rotation, 1.0, 6),
                 rendering::RenderingError::non_finite_input),
        "non-finite SH");

  const auto spec = rg::pbrSpecialization(rg::PbrVariant{
      rendering::AlphaMode::blend, true, false, true, false, rg::PbrLighting::directional_ambient});
  if (check(static_cast<bool>(spec), "pbrSpecialization")) {
    check(spec->map_entries.size() == 5 && spec->data.size() == 20, "five 4-byte constants");
    std::array<std::uint32_t, 5> values{};
    std::memcpy(values.data(), spec->data.data(), 20);
    check(values == std::array<std::uint32_t, 5>{3, 1, 0, 1, 2},
          "alpha mode, double sided, unlit, tangent, lighting");
    for (std::size_t i = 0; i < 5; ++i)
      check(spec->map_entries[i].constantID == i && spec->map_entries[i].offset == 4 * i &&
                spec->map_entries[i].size == 4,
            "map entry " + std::to_string(i));
    check(static_cast<bool>(graphics::validateSpecializationDescription(*spec)),
          "the description validates");
  }
  check(hasError(rg::pbrSpecialization(rg::PbrVariant{}), rg::PbrError::invalid_request),
        "alpha_mode 0 is refused");
  check(hasError(rg::pbrSpecialization(rg::PbrVariant{rendering::AlphaMode::opaque}),
                 rg::PbrError::invalid_request),
        "lighting 0 is refused: no default lighting");
  check(hasError(rg::pbrSpecialization(rg::PbrVariant{rendering::AlphaMode::opaque, false, false,
                                                      false, false, rg::PbrLighting{9}}),
                 rg::PbrError::invalid_request),
        "a lighting that is not an enumerator is refused");

  // The mode choices: the fragment blob, the set count, the variant.
  check(rg::pbrFragmentShader(rg::PbrLighting::directional_ibl) == rg::PbrShader::fragment_pbr &&
            rg::pbrFragmentShader(rg::PbrLighting::directional_ambient) ==
                rg::PbrShader::fragment_pbr_ambient &&
            rg::pbrShaderSpirv(rg::pbrFragmentShader(rg::PbrLighting{})).empty(),
        "pbrFragmentShader picks the blob and gives no blob for no mode");
  check(rg::pbrDescriptorSetCount(rg::PbrLighting::directional_ibl) == 3 &&
            rg::pbrDescriptorSetCount(rg::PbrLighting::directional_ambient) == 2 &&
            rg::pbrDescriptorSetCount(rg::PbrLighting{}) == 0,
        "pbrDescriptorSetCount");
  check(!rg::validPbrLighting(rg::PbrLighting{}) &&
            rg::validPbrLighting(rg::PbrLighting::directional_ibl) &&
            rg::validPbrLighting(rg::PbrLighting::directional_ambient),
        "validPbrLighting: zero is invalid");
  check(rg::pbrVariantOf(rendering::defaultMaterial(), true, false,
                         rg::PbrLighting::directional_ambient)
                .lighting == rg::PbrLighting::directional_ambient,
        "pbrVariantOf carries the lighting");
}

// ---- 3. the descriptions
// ----------------------------------------------------------------------------

graphics::MeshDrawInfo makeInfo(bool tangent, bool color) {
  graphics::MeshDrawInfo info;
  info.vertex_count = 4;
  info.index_count = 6;
  info.index_type = vk::IndexType::eUint16;
  info.binding = {0, 64, vk::VertexInputRate::eVertex};
  info.attributes = {{0, 0, vk::Format::eR32G32B32Sfloat, 0},
                     {1, 0, vk::Format::eR32G32B32Sfloat, 12},
                     {2, 0, vk::Format::eR32G32Sfloat, 24}};
  if (color)
    info.attributes.push_back({3, 0, vk::Format::eR32G32B32A32Sfloat, 32});
  if (tangent)
    info.attributes.push_back({4, 0, vk::Format::eR32G32B32A32Sfloat, 48});
  return info;
}

void testDescriptions() {
  const auto frame = rg::pbrFrameDescriptorSetLayoutDescription();
  const auto mesh_frame =
      rg::meshFrameDescriptorSetLayoutDescription(rg::MeshDataPlacement::uniform);
  check(frame && mesh_frame && frame->bindings == mesh_frame->bindings,
        "set 0 is the uniform-placement frame layout");
  const auto material = rg::pbrMaterialDescriptorSetLayoutDescription();
  check(material.bindings.size() == 6 &&
            material.bindings[0].descriptor_type == vk::DescriptorType::eUniformBuffer,
        "set 1: a uniform buffer and five textures");
  for (std::size_t i = 1; i < 6; ++i)
    check(material.bindings[i].binding == i &&
              material.bindings[i].descriptor_type == vk::DescriptorType::eCombinedImageSampler &&
              material.bindings[i].stage_flags == vk::ShaderStageFlagBits::eFragment,
          "set 1 texture binding " + std::to_string(i));
  const auto ibl = rg::pbrIblDescriptorSetLayoutDescription();
  check(ibl.bindings.size() == 3 &&
            ibl.bindings[1].descriptor_type == vk::DescriptorType::eCombinedImageSampler &&
            ibl.bindings[2].binding == rg::pbr_ibl_brdf_binding,
        "set 2");

  const auto ibl_sets = rg::pbrDescriptorSetLayoutDescriptions(rg::PbrLighting::directional_ibl);
  const auto ambient_sets =
      rg::pbrDescriptorSetLayoutDescriptions(rg::PbrLighting::directional_ambient);
  check(ibl_sets && ibl_sets->size() == 3 && (*ibl_sets)[0].bindings == frame->bindings &&
            (*ibl_sets)[1].bindings == material.bindings && (*ibl_sets)[2].bindings == ibl.bindings,
        "the IBL mode has the sets 0, 1 and 2");
  check(ambient_sets && ambient_sets->size() == 2 &&
            (*ambient_sets)[0].bindings == frame->bindings &&
            (*ambient_sets)[1].bindings == material.bindings,
        "the no-IBL mode has the sets 0 and 1 and no set 2");
  check(hasError(rg::pbrDescriptorSetLayoutDescriptions(rg::PbrLighting{}),
                 rg::PbrError::invalid_request),
        "the set layouts of no lighting mode");

  const auto layout = rg::pbrPipelineLayoutDescription();
  check(layout && layout->push_constant_ranges.empty(), "no push constants of the preset");
  const std::array<vk::PushConstantRange, 1> own{vk::PushConstantRange{
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, 128}};
  const auto with_own = rg::pbrPipelineLayoutDescription(own);
  check(with_own && with_own->push_constant_ranges.size() == 1,
        "the whole budget is the application's");

  // The pipeline description.
  rg::PbrPipelineRequest request;
  request.placement = rg::MeshDataPlacement::uniform;
  request.color_format = vk::Format::eR8G8B8A8Unorm;
  request.depth_format = vk::Format::eD32Sfloat;
  request.variant = rg::PbrVariant{rendering::AlphaMode::opaque,    false, false, true, true,
                                   rg::PbrLighting::directional_ibl};
  const auto info = makeInfo(true, true);
  const auto opaque = rg::pbrPipelineDescription(info, request);
  if (check(static_cast<bool>(opaque), "an opaque pipeline description")) {
    check(opaque->cull_mode == vk::CullModeFlagBits::eBack, "back faces culled");
    check(opaque->depth_write_enable && opaque->depth_test_enable, "depth on");
    check(!opaque->color_blend_attachments[0].blendEnable, "no blending");
    check(opaque->fragment_specialization.map_entries.size() == 5 &&
              opaque->vertex_specialization.empty(),
          "the fragment stage is specialized");
    check(opaque->vertex_entry_point == "main" && opaque->fragment_entry_point == "main",
          "entry points");
  }
  request.variant = rg::PbrVariant{rendering::AlphaMode::blend,         true, false, true, true,
                                   rg::PbrLighting::directional_ambient};
  const auto blend = rg::pbrPipelineDescription(info, request);
  if (check(static_cast<bool>(blend), "a blended double-sided pipeline description")) {
    check(blend->cull_mode == vk::CullModeFlags{}, "double sided: no culling");
    check(blend->color_blend_attachments[0].blendEnable && !blend->depth_write_enable,
          "blend: no depth write");
  }
  check(hasError(rg::pbrPipelineDescription(makeInfo(false, true), request),
                 rg::PbrError::missing_attribute),
        "a tangent variant needs the tangent");
  request.variant.tangent = false;
  check(hasError(rg::pbrPipelineDescription(makeInfo(false, false), request),
                 rg::MeshDrawError::missing_attribute),
        "a colour variant needs the colour");
  auto no_uv = makeInfo(false, false);
  no_uv.attributes.erase(no_uv.attributes.begin() + 2);
  request.variant.vertex_color = false;
  check(hasError(rg::pbrPipelineDescription(no_uv, request), rg::PbrError::missing_attribute),
        "the texcoord is required");
  for (const auto placement : {rg::MeshDataPlacement::push_full,
                               rg::MeshDataPlacement::push_compact, rg::MeshDataPlacement{}}) {
    request.placement = placement;
    check(hasError(rg::pbrPipelineDescription(info, request), rg::PbrError::unsupported_placement),
          "placement other than uniform is refused");
  }
  request.placement = rg::MeshDataPlacement::uniform;
  request.color_format = vk::Format::eUndefined;
  check(hasError(rg::pbrPipelineDescription(info, request), rg::PbrError::invalid_request),
        "undefined colour format");

  // The recorder's CPU checks.
  check(hasError(rg::validatePbrDraw({}), rg::PbrError::unsupported_placement),
        "an empty PbrDrawParams");
  rg::PbrDrawParams uniform;
  uniform.draw.placement = rg::MeshDataPlacement::uniform;
  check(hasError(rg::validatePbrDraw(uniform), rg::PbrError::invalid_request),
        "a uniform draw without a lighting mode");
  uniform.lighting = rg::PbrLighting::directional_ibl;
  check(hasError(rg::validatePbrDraw(uniform), rg::PbrError::null_resource),
        "a uniform draw without sets");
  uniform.lighting = rg::PbrLighting::directional_ambient;
  check(hasError(rg::validatePbrDraw(uniform), rg::PbrError::null_resource),
        "a uniform no-IBL draw without the material set");

  // The default textures.
  check(rg::pbrDefaultTexel(rg::PbrDefaultTexture::white).value() ==
                std::array<std::uint8_t, 4>{255, 255, 255, 255} &&
            rg::pbrDefaultTexel(rg::PbrDefaultTexture::flat_normal).value() ==
                std::array<std::uint8_t, 4>{128, 128, 255, 255} &&
            rg::pbrDefaultTexel(rg::PbrDefaultTexture::black).value() ==
                std::array<std::uint8_t, 4>{0, 0, 0, 255},
        "default texels");
  check(hasError(rg::pbrDefaultTexel(rg::PbrDefaultTexture{}), rg::PbrError::invalid_request),
        "texel of nothing");
  check(rg::pbrDefaultTextureFor(rg::PbrSlot::base_color) == rg::PbrDefaultTexture::white &&
            rg::pbrDefaultTextureFor(rg::PbrSlot::metallic_roughness) ==
                rg::PbrDefaultTexture::white &&
            rg::pbrDefaultTextureFor(rg::PbrSlot::normal) == rg::PbrDefaultTexture::flat_normal &&
            rg::pbrDefaultTextureFor(rg::PbrSlot::occlusion) == rg::PbrDefaultTexture::white &&
            rg::pbrDefaultTextureFor(rg::PbrSlot::emissive) == rg::PbrDefaultTexture::black,
        "the default of each slot");
  const auto image = rg::pbrDefaultTextureImageDescription();
  check(image.extent.width == 1 && image.extent.height == 1 &&
            image.format == vk::Format::eR8G8B8A8Unorm &&
            (image.usage & vk::ImageUsageFlagBits::eSampled) &&
            (image.usage & vk::ImageUsageFlagBits::eTransferDst),
        "the default texture image description");
  check(rg::pbrFrameBufferDescription().size == 128 &&
            rg::pbrMaterialBufferDescription().size == 320 &&
            rg::pbrIblBufferDescription().size == 208,
        "the buffer sizes are the block sizes");
}

} // namespace

int main() {
  testBlobs();
  testMaterialPacking();
  testOtherBlocks();
  testDescriptions();
  if (failures != 0)
    return EXIT_FAILURE;
  std::printf("%s: pbr_shaders=PASS\n", test_name);
  return EXIT_SUCCESS;
}
