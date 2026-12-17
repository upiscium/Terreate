#include <terreate/integration/rendering_graphics/pbr_shaders.hpp>

#include <terreate/geometry/matrix_ops.hpp>

#include <cmath>
#include <cstring>
#include <new>
#include <optional>
#include <string>
#include <vector>

namespace terreate::integration::rendering_graphics {
namespace {

class PbrErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.rendering_graphics.pbr";
  }
  std::string message(int value) const override {
    switch (static_cast<PbrError>(value)) {
    case PbrError::invalid_request:
      return "the request or an argument is not usable";
    case PbrError::unsupported_placement:
      return "the PBR preset supports the uniform placement of the per-draw data only";
    case PbrError::unsupported_texcoord_set:
      return "a texture slot reads a texture coordinate set the preset does not provide";
    case PbrError::missing_attribute:
      return "the mesh lacks an attribute the PBR preset reads, or has it in another format";
    case PbrError::null_resource:
      return "a resource is null or moved-from";
    case PbrError::invalid_texture_index:
      return "a texture slot names an index outside the texture table";
    case PbrError::layout_mismatch:
      return "the pipeline layout is not the one of the PBR descriptions";
    case PbrError::buffer_range_out_of_bounds:
      return "a buffer is too small for the block";
    case PbrError::pipeline_mismatch:
      return "the pipeline is not a PBR pipeline";
    case PbrError::lighting_mismatch:
      return "the lighting mode does not agree with the sets or the pipeline given with it";
    }
    return "unknown PBR error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
terreate::Error fail(PbrError error, const char *operation, const std::string &detail) {
  try {
    return terreate::Error{make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(error)};
  }
}

terreate::Error fail(rendering::RenderingError error, const char *operation,
                     const std::string &detail) {
  try {
    return terreate::Error{rendering::make_error_code(error), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{rendering::make_error_code(error)};
  }
}

bool validAlphaMode(rendering::AlphaMode mode) noexcept {
  return mode == rendering::AlphaMode::opaque || mode == rendering::AlphaMode::mask ||
         mode == rendering::AlphaMode::blend;
}

void appendU32(std::vector<std::byte> &data, std::uint32_t value) {
  const auto offset = data.size();
  data.resize(offset + sizeof(value));
  std::memcpy(data.data() + offset, &value, sizeof(value));
}

} // namespace

auto pbr_error_category() noexcept -> const std::error_category & {
  static const PbrErrorCategory category;
  return category;
}
auto make_error_code(PbrError error) noexcept -> std::error_code {
  return {static_cast<int>(error), pbr_error_category()};
}

auto pbrSpecialization(const PbrVariant &variant)
    -> terreate::Result<graphics::SpecializationDescription> {
  if (!validAlphaMode(variant.alpha_mode))
    return std::unexpected(fail(PbrError::invalid_request, "pbrSpecialization",
                                "alpha_mode is not an enumerator: say how the alpha is used"));
  if (!validPbrLighting(variant.lighting))
    return std::unexpected(fail(PbrError::invalid_request, "pbrSpecialization",
                                "lighting is not an enumerator: say how the surface is lit"));
  graphics::SpecializationDescription description;
  constexpr std::uint32_t size = sizeof(std::uint32_t);
  const std::array<std::uint32_t, 5> ids{pbr_spec_alpha_mode, pbr_spec_double_sided, pbr_spec_unlit,
                                         pbr_spec_has_tangent, pbr_spec_lighting};
  const std::array<std::uint32_t, 5> values{static_cast<std::uint32_t>(variant.alpha_mode),
                                            variant.double_sided ? 1U : 0U, variant.unlit ? 1U : 0U,
                                            variant.tangent ? 1U : 0U,
                                            static_cast<std::uint32_t>(variant.lighting)};
  for (std::size_t i = 0; i < ids.size(); ++i) {
    description.map_entries.push_back(
        vk::SpecializationMapEntry{ids[i], static_cast<std::uint32_t>(i) * size, size});
    appendU32(description.data, values[i]);
  }
  return description;
}

auto pbrFrameUniforms(const rendering::View &view, const rendering::DirectionalLight &light,
                      const geometry::Vec3 &ambient) -> terreate::Result<PbrFrameUniforms> {
  const auto mesh = meshFrameUniforms(view, light, ambient);
  if (!mesh)
    return std::unexpected(mesh.error());
  const auto camera_to_world = geometry::invertAffine(view.view);
  if (!camera_to_world)
    return std::unexpected(camera_to_world.error());
  PbrFrameUniforms uniforms;
  uniforms.mesh = *mesh;
  // Column-major: the translation is the fourth column (elements 12, 13 and 14).
  uniforms.camera_position = {(*camera_to_world)[12], (*camera_to_world)[13],
                              (*camera_to_world)[14], 1.0F};
  return uniforms;
}

namespace {

PbrSlotUniforms packSlot(const std::optional<rendering::TextureSlot> &slot) {
  PbrSlotUniforms packed;
  if (!slot)
    return packed;
  packed.info = {1U, rendering::effectiveTexcoord(*slot), 0U, 0U};
  if (slot->transform) {
    const rendering::TextureTransform &t = *slot->transform;
    const double c = std::cos(static_cast<double>(t.rotation));
    const double s = std::sin(static_cast<double>(t.rotation));
    const double sx = t.scale[0];
    const double sy = t.scale[1];
    packed.row0 = {static_cast<float>(c * sx), static_cast<float>(-s * sy), t.offset[0], 0.0F};
    packed.row1 = {static_cast<float>(s * sx), static_cast<float>(c * sy), t.offset[1], 0.0F};
  }
  return packed;
}

} // namespace

auto packPbrMaterial(const rendering::Material &material, const PbrPackOptions &options)
    -> terreate::Result<PbrMaterialUniforms> {
  constexpr const char *operation = "packPbrMaterial";
  if (const auto valid = rendering::validate(material); !valid)
    return std::unexpected(valid.error());
  const std::array<const std::optional<rendering::TextureSlot> *, pbr_slot_count> slots{
      &material.base_color_texture, &material.metallic_roughness_texture, &material.normal_texture,
      &material.occlusion_texture, &material.emissive_texture};
  for (std::size_t i = 0; i < slots.size(); ++i) {
    const std::optional<rendering::TextureSlot> &slot = *slots[i];
    if (!slot.has_value())
      continue;
    const std::uint32_t set = rendering::effectiveTexcoord(*slot);
    if (set >= options.texcoord_set_count)
      return std::unexpected(fail(PbrError::unsupported_texcoord_set, operation,
                                  "texture slot " + std::to_string(i) + " reads texcoord set " +
                                      std::to_string(set) + ", the shader reads " +
                                      std::to_string(options.texcoord_set_count) +
                                      " set(s) (see PbrPackOptions::texcoord_set_count)"));
  }
  PbrMaterialUniforms uniforms;
  uniforms.base_color_factor = material.base_color_factor;
  uniforms.emissive = {material.emissive_factor[0] * material.emissive_strength,
                       material.emissive_factor[1] * material.emissive_strength,
                       material.emissive_factor[2] * material.emissive_strength, 0.0F};
  uniforms.factors = {material.metallic_factor, material.roughness_factor, material.normal_scale,
                      material.occlusion_strength};
  uniforms.alpha = {material.alpha_cutoff, 0.0F, 0.0F, 0.0F};
  uniforms.modes = {static_cast<std::uint32_t>(material.alpha_mode),
                    material.double_sided ? 1U : 0U, material.unlit ? 1U : 0U, 0U};
  for (std::size_t i = 0; i < slots.size(); ++i)
    uniforms.slots[i] = packSlot(*slots[i]);
  return uniforms;
}

auto pbrIblUniforms(const std::array<std::array<float, 4>, 9> &sh,
                    const std::array<double, 9> &rotation, double intensity,
                    std::uint32_t specular_mip_count) -> terreate::Result<PbrIblUniforms> {
  constexpr const char *operation = "pbrIblUniforms";
  for (const auto &coefficient : sh) {
    for (const float component : coefficient) {
      if (!std::isfinite(component))
        return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                    "an SH coefficient is NaN or infinite"));
    }
  }
  for (const double value : rotation) {
    if (!std::isfinite(value))
      return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                  "the rotation has a NaN or infinity"));
  }
  if (!std::isfinite(intensity))
    return std::unexpected(fail(rendering::RenderingError::non_finite_input, operation,
                                "the intensity is NaN or infinite"));
  if (intensity < 0.0)
    return std::unexpected(fail(PbrError::invalid_request, operation, "the intensity is negative"));
  if (specular_mip_count == 0)
    return std::unexpected(
        fail(PbrError::invalid_request, operation, "the specular cube has no mip level"));
  PbrIblUniforms uniforms;
  uniforms.sh = sh;
  const auto row = [&](std::size_t r) {
    return std::array<float, 4>{static_cast<float>(rotation[(3 * r) + 0]),
                                static_cast<float>(rotation[(3 * r) + 1]),
                                static_cast<float>(rotation[(3 * r) + 2]), 0.0F};
  };
  uniforms.rotation0 = row(0);
  uniforms.rotation1 = row(1);
  uniforms.rotation2 = row(2);
  uniforms.params = {static_cast<float>(intensity), static_cast<float>(specular_mip_count), 0.0F,
                     0.0F};
  return uniforms;
}

} // namespace terreate::integration::rendering_graphics
