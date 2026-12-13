#version 450
// The vertex shader of the baseline mesh presets (#287). One source, four SPIR-V blobs, chosen by
// two macros (see make_mesh_spirv.sh): MESH_NORMAL reads the normal (location 1) and gives the
// fragment shader a world-space normal; MESH_COLOR reads the colour (location 3) and multiplies it
// into the base colour. WITHOUT a macro the shader does not declare, and so does not read, that
// attribute: a mesh that has no such attribute needs the blob without it, because a vertex input
// that the pipeline does not provide has no defined value.
//
// The attribute locations are those of defaultMeshAttributeBindings (position 0, normal 1,
// texcoord0 2, color0 3, tangent 4). Texcoords and tangents are not read by these presets; a
// stream that carries them is fine.
//
// Per frame (set 0, binding 0, std140, MeshFrameUniforms): view_projection, the light, the ambient
// colour. Per draw (push constants, MeshPushConstants, 128 bytes): the model matrix, the three
// columns of the normal matrix (each padded to a vec4) and the base colour.

layout(location = 0) in vec3 in_position;
#ifdef MESH_NORMAL
layout(location = 1) in vec3 in_normal;
#endif
#ifdef MESH_COLOR
layout(location = 3) in vec4 in_color;
#endif

layout(set = 0, binding = 0, std140) uniform Frame {
  mat4 view_projection;
  vec4 light_direction; // xyz: the direction the light travels (world), w: 0
  vec4 light_color;     // rgb: linear colour, w: intensity
  vec4 ambient;         // rgb: linear colour, w: 0
} frame;

layout(push_constant) uniform Push {
  mat4 model;
  vec4 normal_column0; // xyz: column 0 of the normal matrix, w: 0
  vec4 normal_column1;
  vec4 normal_column2;
  vec4 base_color;
} pc;

layout(location = 0) out vec4 v_color;
#ifdef MESH_NORMAL
layout(location = 1) out vec3 v_normal;
#endif

void main() {
  gl_Position = frame.view_projection * (pc.model * vec4(in_position, 1.0));
  vec4 color = pc.base_color;
#ifdef MESH_COLOR
  color *= in_color;
#endif
  v_color = color;
#ifdef MESH_NORMAL
  v_normal = mat3(pc.normal_column0.xyz, pc.normal_column1.xyz, pc.normal_column2.xyz) * in_normal;
#endif
}
