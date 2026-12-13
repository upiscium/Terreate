#version 450
// The fragment shader of the `lambert` mesh preset (#287): the base colour (times the vertex
// colour) lit by ONE directional light and a constant ambient term:
//
//   rgb = color.rgb * (ambient + light_color * intensity * max(dot(N, -light_direction), 0))
//   a   = color.a
//
// N is the interpolated world-space normal, normalised here. The light is single sided (a surface
// that faces away is lit by the ambient term only: the normal is not flipped for a back face), has
// no distance falloff, no specular, no shadow and no 1/pi: `intensity` is a plain scale of the
// light colour (the lux of rendering::DirectionalLight, so scale it to your exposure). The output
// is linear: write it to an sRGB attachment to get the transfer function from the hardware.

layout(set = 0, binding = 0, std140) uniform Frame {
  mat4 view_projection;
  vec4 light_direction; // xyz: the direction the light travels (world), w: 0
  vec4 light_color;     // rgb: linear colour, w: intensity
  vec4 ambient;         // rgb: linear colour, w: 0
} frame;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec3 v_normal;
layout(location = 0) out vec4 out_color;

void main() {
  vec3 n = normalize(v_normal);
  float n_dot_l = max(dot(n, -frame.light_direction.xyz), 0.0);
  vec3 light = frame.ambient.rgb + frame.light_color.rgb * frame.light_color.w * n_dot_l;
  out_color = vec4(v_color.rgb * light, v_color.a);
}
