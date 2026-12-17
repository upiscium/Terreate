#version 450
// The fragment shader of the `pbr` mesh preset (#289, part 2): the glTF metallic-roughness
// material lit by ONE directional light and, as the lighting mode (see "Lighting modes" below),
// image-based lighting or a constant ambient colour (docs/architecture/rendering_graphics.md, "The
// PBR preset", has the formulas and the tables). Two SPIR-V blobs, one per lighting mode; what
// differs between draws is a specialization constant (the pipeline) or data in the material block.
//
// Specialization constants (PbrVariant, one 4-byte value each, in the FRAGMENT stage):
//   0 ALPHA_MODE   1 opaque (the output alpha is 1), 2 mask (discard below the cutoff, alpha 1),
//                  3 blend (the alpha is written as it is, for the straight-alpha blend preset)
//   1 DOUBLE_SIDED the normal (and the tangent frame) of a back face is flipped
//   2 UNLIT        KHR_materials_unlit: the output is the base colour, no lighting, no emission
//   3 HAS_TANGENT  the vertex shader provides a tangent (location 4): use it for the normal map;
//                  otherwise the frame is derived from screen-space derivatives
//
// set 0  the frame block of pbr.vert (the fragment stage reads the light, the ambient colour and
//        the camera position) and the per-draw block (vertex stage only)
// set 1  the material: binding 0 a uniform block (PbrMaterialUniforms), bindings 1 to 5 the base
//        colour, metallic-roughness, normal, occlusion and emissive textures (combined image
//        samplers). The shader reads texcoord set 0 only; the per-slot present flag selects between
//        the texture and the factor alone (a slot without a texture is bound to a default texture,
//        which the flag lets the shader skip).
// set 2  the environment: binding 0 a uniform block (the SH9 irradiance, the rotation, the
//        intensity, the number of specular mips), binding 1 the prefiltered specular cube, binding 2
//        the BRDF lookup table (the sampling contract of docs/architecture/asset_graphics_ibl.md).
//
// Lighting modes (PbrLighting): the default build of this file is `directional_ibl` (the text
// above). Built with -DPBR_NO_IBL it is the `directional_ambient` blob: the same file without the
// declarations of set 2 and without the image-based term, so the shader has no resource in set 2
// and the pipeline layout has no third set. It is a second blob and NOT a specialization constant
// because a constant does not remove a resource declaration: a variable that is in the SPIR-V is
// statically used whatever the branch, and the layout must then contain its set. The colour of
// that blob is
//   directional(l) + ambient * diffuse_color * occlusion + emissive
// (the terms of the first mode without the image-based term).

layout(constant_id = 0) const uint ALPHA_MODE = 1u;
layout(constant_id = 1) const bool DOUBLE_SIDED = false;
layout(constant_id = 2) const bool UNLIT = false;
layout(constant_id = 3) const bool HAS_TANGENT = false;

layout(set = 0, binding = 0, std140) uniform Frame {
  mat4 view_projection;
  vec4 light_direction;  // xyz: the direction the light travels (world), w: 0
  vec4 light_color;      // rgb: linear colour, w: intensity
  vec4 ambient;          // rgb: linear colour, w: 0
  vec4 camera_position;  // xyz: the eye in world space, w: 1
} frame;

struct Slot {
  uvec4 info; // x: 1 when the slot has a texture, y: the texcoord set, zw: 0
  vec4 row0;  // the first row of the 2x3 texture transform: (m00, m01, tx, 0)
  vec4 row1;  // the second row: (m10, m11, ty, 0)
};

layout(set = 1, binding = 0, std140) uniform Material {
  vec4 base_color_factor;
  vec4 emissive;        // rgb: emissive_factor * emissive_strength
  vec4 factors;         // x metallic, y roughness, z normal scale, w occlusion strength
  vec4 alpha;           // x alpha cutoff
  uvec4 modes;          // x alpha mode, y double sided, z unlit (informational: the pipeline decides)
  Slot slots[5];        // base colour, metallic-roughness, normal, occlusion, emissive
} material;

layout(set = 1, binding = 1) uniform sampler2D base_color_texture;
layout(set = 1, binding = 2) uniform sampler2D metallic_roughness_texture;
layout(set = 1, binding = 3) uniform sampler2D normal_texture;
layout(set = 1, binding = 4) uniform sampler2D occlusion_texture;
layout(set = 1, binding = 5) uniform sampler2D emissive_texture;

#ifndef PBR_NO_IBL
layout(set = 2, binding = 0, std140) uniform Environment {
  vec4 sh[9];    // element k = (red_k, green_k, blue_k, 0): the IRRADIANCE E(n), not E / pi
  vec4 rotation0; // IblData::rotation, row-major, xyz used
  vec4 rotation1;
  vec4 rotation2;
  vec4 params;   // x: intensity, y: the number of mips of the specular cube
} environment;
layout(set = 2, binding = 1) uniform samplerCube specular_cube;
layout(set = 2, binding = 2) uniform sampler2D brdf_lut;
#endif

layout(location = 0) in vec3 v_world_position;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv0;
layout(location = 3) in vec4 v_color;
layout(location = 4) in vec4 v_tangent;
layout(location = 0) out vec4 out_color;

const float PI = 3.14159265358979323846;
// The smallest perceptual roughness the shader uses: below it the GGX lobe is a spike that 16-bit
// float and the lookup table cannot represent.
const float MIN_ROUGHNESS = 0.045;

const uint SLOT_BASE_COLOR = 0u;
const uint SLOT_METALLIC_ROUGHNESS = 1u;
const uint SLOT_NORMAL = 2u;
const uint SLOT_OCCLUSION = 3u;
const uint SLOT_EMISSIVE = 4u;

// KHR_texture_transform: uv' = M * (u, v, 1), the rows of M in the slot.
vec2 slotUv(uint slot) {
  const vec3 uv = vec3(v_uv0, 1.0);
  return vec2(dot(material.slots[slot].row0.xyz, uv), dot(material.slots[slot].row1.xyz, uv));
}

bool slotPresent(uint slot) { return material.slots[slot].info.x != 0u; }

#ifndef PBR_NO_IBL
// The rotation of the contract: d_env = R * d_world.
vec3 toEnvironment(vec3 d_world) {
  return vec3(dot(environment.rotation0.xyz, d_world), dot(environment.rotation1.xyz, d_world),
              dot(environment.rotation2.xyz, d_world));
}

// The irradiance E(n) of the nine coefficients, in the order and with the constants of ibl_sh.hpp.
vec3 irradiance(vec3 n_world) {
  const vec3 n = normalize(toEnvironment(n_world));
  vec3 e = environment.sh[0].rgb * 0.282095;
  e += environment.sh[1].rgb * (0.488603 * n.y);
  e += environment.sh[2].rgb * (0.488603 * n.z);
  e += environment.sh[3].rgb * (0.488603 * n.x);
  e += environment.sh[4].rgb * (1.092548 * n.x * n.y);
  e += environment.sh[5].rgb * (1.092548 * n.y * n.z);
  e += environment.sh[6].rgb * (0.315392 * ((3.0 * n.z * n.z) - 1.0));
  e += environment.sh[7].rgb * (1.092548 * n.x * n.z);
  e += environment.sh[8].rgb * (0.546274 * ((n.x * n.x) - (n.y * n.y)));
  return max(e, vec3(0.0));
}
#endif

// GGX normal distribution, alpha = roughness^2.
float distributionGgx(float n_dot_h, float a2) {
  const float d = (n_dot_h * n_dot_h * (a2 - 1.0)) + 1.0;
  return a2 / (PI * d * d);
}

// Smith joint masking-shadowing for GGX divided by 4 NdotL NdotV (the height-correlated form).
float visibilitySmithGgx(float n_dot_l, float n_dot_v, float a2) {
  const float ggx_v = n_dot_l * sqrt((n_dot_v * n_dot_v * (1.0 - a2)) + a2);
  const float ggx_l = n_dot_v * sqrt((n_dot_l * n_dot_l * (1.0 - a2)) + a2);
  return 0.5 / max(ggx_v + ggx_l, 1e-5);
}

vec3 fresnelSchlick(vec3 f0, float v_dot_h) {
  return f0 + ((vec3(1.0) - f0) * pow(clamp(1.0 - v_dot_h, 0.0, 1.0), 5.0));
}

// The tangent frame of the normal map: columns T, B (towards DECREASING v, the glTF convention:
// green is up in the image), N. `n` is the unit geometric normal before the back-face flip.
mat3 tangentFrame(vec3 n) {
  vec3 t;
  vec3 b;
  if (HAS_TANGENT) {
    t = normalize(v_tangent.xyz - (n * dot(n, v_tangent.xyz)));
    b = cross(n, t) * (v_tangent.w < 0.0 ? -1.0 : 1.0);
  } else {
    // The screen-space derivative frame: dp = T_u du + T_v dv for the two screen directions, solved
    // for dp/du and dp/dv. Dividing by the determinant keeps the result right whatever the
    // orientation of the screen axes (Vulkan's window y points down). dp/dv points towards
    // INCREASING v, so B, which points towards decreasing v, is its negative.
    const vec3 dp1 = dFdx(v_world_position);
    const vec3 dp2 = dFdy(v_world_position);
    const vec2 duv1 = dFdx(v_uv0);
    const vec2 duv2 = dFdy(v_uv0);
    const float det = (duv1.x * duv2.y) - (duv1.y * duv2.x);
    const float inverse_det = det == 0.0 ? 0.0 : 1.0 / det;
    t = ((dp1 * duv2.y) - (dp2 * duv1.y)) * inverse_det;
    b = -(((dp2 * duv1.x) - (dp1 * duv2.x)) * inverse_det);
    t -= n * dot(n, t);
    b -= n * dot(n, b);
    if (dot(t, t) < 1e-20 || dot(b, b) < 1e-20) {
      // Degenerate texture coordinates (no area): any frame, the flat normal stays right.
      t = cross(abs(n.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n);
      b = cross(n, t);
    }
    t = normalize(t);
    b = normalize(b);
  }
  return mat3(t, b, n);
}

void main() {
  // ---- the textures and factors (no discard before the last derivative is taken) --------------
  vec4 base = material.base_color_factor * v_color;
  if (slotPresent(SLOT_BASE_COLOR))
    base *= texture(base_color_texture, slotUv(SLOT_BASE_COLOR));

  // Opaque and mask surfaces write alpha 1; only blend writes the alpha it has.
  const float alpha = ALPHA_MODE == 3u ? base.a : 1.0;

  if (UNLIT) {
    if (ALPHA_MODE == 2u && base.a < material.alpha.x)
      discard;
    out_color = vec4(base.rgb, alpha);
    return;
  }

  float roughness = material.factors.y;
  float metallic = material.factors.x;
  if (slotPresent(SLOT_METALLIC_ROUGHNESS)) {
    const vec4 mr = texture(metallic_roughness_texture, slotUv(SLOT_METALLIC_ROUGHNESS));
    roughness *= mr.g;
    metallic *= mr.b;
  }
  roughness = clamp(roughness, MIN_ROUGHNESS, 1.0);
  metallic = clamp(metallic, 0.0, 1.0);

  float occlusion = 1.0;
  if (slotPresent(SLOT_OCCLUSION)) {
    const float o = texture(occlusion_texture, slotUv(SLOT_OCCLUSION)).r;
    occlusion = 1.0 + (material.factors.w * (o - 1.0));
  }

  vec3 emissive = material.emissive.rgb;
  if (slotPresent(SLOT_EMISSIVE))
    emissive *= texture(emissive_texture, slotUv(SLOT_EMISSIVE)).rgb;

  // ---- the normal ----------------------------------------------------------------------------
  const vec3 geometric_normal = normalize(v_normal);
  const float face = (DOUBLE_SIDED && !gl_FrontFacing) ? -1.0 : 1.0;
  vec3 n = geometric_normal;
  if (slotPresent(SLOT_NORMAL)) {
    const mat3 frame_tbn = tangentFrame(geometric_normal);
    vec3 tangent_space = (texture(normal_texture, slotUv(SLOT_NORMAL)).xyz * 2.0) - vec3(1.0);
    tangent_space.xy *= material.factors.z;
    n = normalize(frame_tbn * tangent_space);
  }
  n *= face;

  // ---- lighting ------------------------------------------------------------------------------
  const vec3 v = normalize(frame.camera_position.xyz - v_world_position);
  const float n_dot_v = clamp(dot(n, v), 1e-4, 1.0);
  const float a = roughness * roughness;
  const float a2 = a * a;
  const vec3 f0 = mix(vec3(0.04), base.rgb, metallic);
  const vec3 diffuse_color = base.rgb * (1.0 - metallic);

  vec3 color = vec3(0.0);

  // One directional light: Lambert diffuse and the GGX specular lobe, times the irradiance
  // light_color * intensity * NdotL.
  const vec3 l = -frame.light_direction.xyz;
  const float n_dot_l = clamp(dot(n, l), 0.0, 1.0);
  if (n_dot_l > 0.0) {
    const vec3 h = normalize(l + v);
    const float n_dot_h = clamp(dot(n, h), 0.0, 1.0);
    const float v_dot_h = clamp(dot(v, h), 0.0, 1.0);
    const vec3 fresnel = fresnelSchlick(f0, v_dot_h);
    const vec3 specular = fresnel * distributionGgx(n_dot_h, a2) *
                          visibilitySmithGgx(n_dot_l, n_dot_v, a2);
    const vec3 diffuse = (vec3(1.0) - fresnel) * diffuse_color / PI;
    color += (diffuse + specular) * frame.light_color.rgb * frame.light_color.w * n_dot_l;
  }

#ifndef PBR_NO_IBL
  // Image-based lighting: the split sum. The weight of the specular term is F0 * A + B, the
  // diffuse term gets what is left of it.
  const vec2 ab = texture(brdf_lut, vec2(n_dot_v, roughness)).rg;
  const vec3 specular_weight = (f0 * ab.x) + vec3(ab.y);
  const vec3 reflection = reflect(-v, n);
  const vec3 prefiltered =
      textureLod(specular_cube, toEnvironment(reflection), roughness * (environment.params.y - 1.0)).rgb;
  const float intensity = environment.params.x;
  const vec3 ibl_diffuse = (vec3(1.0) - specular_weight) * diffuse_color / PI * irradiance(n);
  const vec3 ibl_specular = prefiltered * specular_weight;
  color += intensity * occlusion * (ibl_diffuse + ibl_specular);
#endif

  // The constant ambient colour of the frame block lights the diffuse colour (and is occluded).
  color += frame.ambient.rgb * diffuse_color * occlusion;

  color += emissive;

  // The discard comes last: the derivatives above are taken in uniform control flow.
  if (ALPHA_MODE == 2u && base.a < material.alpha.x)
    discard;
  out_color = vec4(color, alpha);
}
