#version 450
// examples/ibl: the image-based lighting CONTRACT of docs/architecture/asset_graphics_ibl.md
// ("The sampling contract") shown three ways. This is an example-local demonstration of how a
// shader reads the data of asset::IblData after uploadIblBlocking; it is NOT a renderer, a PBR
// model or a library feature (a renderer is #289).
//
// The target is split by fractions of its size (y from the top; ibl_layout.hpp is the same
// layout in C++, which the CTest example.ibl_scene uses to find its pixels):
//   y in [0.00, 0.30)  five vertical bands, the environment seen in view direction at the
//                      roughness 0, 0.25, 0.5, 0.75, 1 of the band (textureLod of the specular
//                      cube at roughness * (mip_count - 1))
//   y in [0.30, 0.58)  five sphere impostors of a METAL (F0 given, no diffuse), the same
//   y in [0.58, 0.86)  five sphere impostors of a DIELECTRIC (diffuse from the SH9 + specular)
//   y in [0.86, 1.00)  the BRDF LUT itself: x = NdotV, y = roughness (top = row 0 = roughness 0),
//                      shown as colour (R = scale A, G = bias B, B = 0)
// The world is the direction space of the cube (the Vulkan cube map convention, left-handed:
// +X right, +Y up, +Z forward); the camera looks along +Z, spheres are orthographic.

layout(push_constant) uniform Push {
  // IblData::rotation, row-major: the rows are three vec4 (xyz used).
  vec4 rot0;
  vec4 rot1;
  vec4 rot2;
  // x: intensity, y: specular mip count, z: output mode (0 linear, 1 Reinhard, 2 Reinhard and
  // gamma 1/2.2).
  vec4 env;
  // x, y: the size of the target in pixels.
  vec4 viewport;
  // rgb: F0 of the metal.
  vec4 metal;
  // rgb: albedo of the dielectric, a: its F0 (a grey value).
  vec4 dielectric;
}
pc;

// GpuSh9: nine vec4, element k = (red_k, green_k, blue_k, 0), the IRRADIANCE E(n) (not E / pi).
layout(set = 0, binding = 0, std140) uniform ShBlock { vec4 sh[9]; }
sh_block;
layout(set = 0, binding = 1) uniform samplerCube specular_cube;
layout(set = 0, binding = 2) uniform sampler2D brdf_lut;

layout(location = 0) out vec4 out_color;

const float PI = 3.14159265358979323846;
const float SKY_END = 0.30;
const float ROW_HEIGHT = 0.28;
const float LUT_BEGIN = 0.86;
const float COLUMNS = 5.0;
const vec3 CELL_BACKGROUND = vec3(0.03, 0.03, 0.04);

// The rotation of the contract: d_env = R * d_world, with the rows as given.
vec3 toEnvironment(vec3 d_world) {
  return vec3(dot(pc.rot0.xyz, d_world), dot(pc.rot1.xyz, d_world), dot(pc.rot2.xyz, d_world));
}

// The specular environment: trilinear, roughness * (mip_count - 1) is the level.
vec3 prefiltered(vec3 d_world, float roughness) {
  return textureLod(specular_cube, toEnvironment(d_world), roughness * (pc.env.y - 1.0)).rgb;
}

// The irradiance E(n) of the nine coefficients, in the order and with the constants of
// ibl_sh.hpp (L00, L1-1, L10, L11, L2-2, L2-1, L20, L21, L22).
vec3 irradiance(vec3 d_world) {
  const vec3 n = normalize(toEnvironment(d_world));
  vec3 e = sh_block.sh[0].rgb * 0.282095;
  e += sh_block.sh[1].rgb * (0.488603 * n.y);
  e += sh_block.sh[2].rgb * (0.488603 * n.z);
  e += sh_block.sh[3].rgb * (0.488603 * n.x);
  e += sh_block.sh[4].rgb * (1.092548 * n.x * n.y);
  e += sh_block.sh[5].rgb * (1.092548 * n.y * n.z);
  e += sh_block.sh[6].rgb * (0.315392 * ((3.0 * n.z * n.z) - 1.0));
  e += sh_block.sh[7].rgb * (1.092548 * n.x * n.z);
  e += sh_block.sh[8].rgb * (0.546274 * ((n.x * n.x) - (n.y * n.y)));
  return e;
}

// intensity * prefiltered * (F0 * A + B), (A, B) from the LUT at (NdotV, roughness).
vec3 specularTerm(vec3 reflection, float n_dot_v, float roughness, vec3 f0) {
  const vec2 ab = texture(brdf_lut, vec2(n_dot_v, roughness)).rg;
  return pc.env.x * prefiltered(reflection, roughness) * ((f0 * ab.x) + vec3(ab.y));
}

vec3 encode(vec3 radiance) {
  if (pc.env.z < 0.5)
    return radiance;
  const vec3 mapped = radiance / (vec3(1.0) + radiance);
  return pc.env.z < 1.5 ? mapped : pow(mapped, vec3(1.0 / 2.2));
}

vec3 skyBand(vec2 frag, vec2 size) {
  const float cell_w = size.x / COLUMNS;
  const float column = min(floor(frag.x / cell_w), COLUMNS - 1.0);
  const float u = (frag.x / cell_w) - column;
  const float v = frag.y / (SKY_END * size.y);
  // The front hemisphere as a plate carree: yaw from -90 to +90 degrees, pitch from +90 down.
  const float yaw = (u - 0.5) * PI;
  const float pitch = (0.5 - v) * PI;
  const vec3 view = vec3(sin(yaw) * cos(pitch), sin(pitch), cos(yaw) * cos(pitch));
  const float roughness = column / (COLUMNS - 1.0);
  return pc.env.x * prefiltered(view, roughness);
}

vec3 sphereCell(vec2 frag, vec2 size) {
  const float cell_w = size.x / COLUMNS;
  const float row_h = ROW_HEIGHT * size.y;
  const float column = min(floor(frag.x / cell_w), COLUMNS - 1.0);
  const float row = min(floor((frag.y - (SKY_END * size.y)) / row_h), 1.0);
  const vec2 centre = vec2((column + 0.5) * cell_w, (SKY_END * size.y) + ((row + 0.5) * row_h));
  const float radius = 0.45 * min(cell_w, row_h);
  const vec2 p = (frag - centre) / radius;
  const float r2 = dot(p, p);
  if (r2 > 1.0)
    return CELL_BACKGROUND;
  // The normal of an orthographic sphere seen along +Z: facing the camera is -Z.
  const vec3 n = vec3(p.x, -p.y, -sqrt(1.0 - r2));
  const vec3 v = vec3(0.0, 0.0, -1.0);
  const float n_dot_v = dot(n, v);
  const vec3 r = (2.0 * n_dot_v * n) - v;
  const float roughness = column / (COLUMNS - 1.0);
  if (row < 0.5)
    return specularTerm(r, n_dot_v, roughness, pc.metal.rgb);
  const vec3 diffuse =
      pc.env.x * pc.dielectric.rgb / PI * max(irradiance(n), vec3(0.0));
  return diffuse + specularTerm(r, n_dot_v, roughness, vec3(pc.dielectric.a));
}

vec3 lutStrip(vec2 frag, vec2 size) {
  const vec2 uv = vec2(frag.x / size.x, (frag.y - (LUT_BEGIN * size.y)) / ((1.0 - LUT_BEGIN) * size.y));
  return vec3(texture(brdf_lut, uv).rg, 0.0);
}

void main() {
  const vec2 size = pc.viewport.xy;
  const vec2 frag = gl_FragCoord.xy;
  vec3 radiance;
  if (frag.y < SKY_END * size.y)
    radiance = skyBand(frag, size);
  else if (frag.y < LUT_BEGIN * size.y)
    radiance = sphereCell(frag, size);
  else
    radiance = lutStrip(frag, size);
  out_color = vec4(encode(radiance), 1.0);
}
