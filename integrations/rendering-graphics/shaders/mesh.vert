#version 450
// The vertex shader of the baseline mesh presets (#287). One source, many SPIR-V blobs, chosen by
// macros (see make_mesh_spirv.sh):
//   MESH_NORMAL  reads the normal (location 1) and gives the fragment shader a world-space normal;
//   MESH_COLOR   reads the colour (location 3) and multiplies it into the base colour;
//   MESH_PLACEMENT_COMPACT / MESH_PLACEMENT_UNIFORM  where the per-draw data comes from (none of
//                the two: `push_full`, see MeshDataPlacement in mesh_shaders.hpp).
// WITHOUT a macro the shader does not declare, and so does not read, that attribute: a mesh that has
// no such attribute needs the blob without it, because a vertex input that the pipeline does not
// provide has no defined value.
//
// The attribute locations are those of defaultMeshAttributeBindings (position 0, normal 1,
// texcoord0 2, color0 3, tangent 4). Texcoords and tangents are not read.
//
// Per frame (set 0, binding 0, std140, MeshFrameUniforms): view_projection, the light, the ambient
// colour. Per draw, by placement:
//   push_full     push constants, 128 bytes (MeshPushConstants): model, the three columns of the
//                 normal matrix (each padded to a vec4), base colour;
//   push_compact  push constants, 80 bytes (MeshCompactPushConstants): model, base colour; the
//                 normal matrix is computed here, per vertex, as the inverse transpose of the
//                 upper 3x3 of the model matrix;
//   uniform       the same 128 bytes as push_full in a uniform buffer bound with a DYNAMIC offset
//                 (set 0, binding 1, MeshDrawUniforms); no push constants at all.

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

#if defined(MESH_PLACEMENT_UNIFORM)
layout(set = 0, binding = 1, std140) uniform Draw {
  mat4 model;
  vec4 normal_column0; // xyz: column 0 of the normal matrix, w: 0
  vec4 normal_column1;
  vec4 normal_column2;
  vec4 base_color;
} draw;
#define DRAW_MODEL draw.model
#define DRAW_BASE_COLOR draw.base_color
#define DRAW_NORMAL_MATRIX mat3(draw.normal_column0.xyz, draw.normal_column1.xyz, draw.normal_column2.xyz)
#elif defined(MESH_PLACEMENT_COMPACT)
layout(push_constant) uniform Push {
  mat4 model;
  vec4 base_color;
} pc;
#define DRAW_MODEL pc.model
#define DRAW_BASE_COLOR pc.base_color
#define DRAW_NORMAL_MATRIX transpose(inverse(mat3(pc.model)))
#else
layout(push_constant) uniform Push {
  mat4 model;
  vec4 normal_column0; // xyz: column 0 of the normal matrix, w: 0
  vec4 normal_column1;
  vec4 normal_column2;
  vec4 base_color;
} pc;
#define DRAW_MODEL pc.model
#define DRAW_BASE_COLOR pc.base_color
#define DRAW_NORMAL_MATRIX mat3(pc.normal_column0.xyz, pc.normal_column1.xyz, pc.normal_column2.xyz)
#endif

layout(location = 0) out vec4 v_color;
#ifdef MESH_NORMAL
layout(location = 1) out vec3 v_normal;
#endif

void main() {
  gl_Position = frame.view_projection * (DRAW_MODEL * vec4(in_position, 1.0));
  vec4 color = DRAW_BASE_COLOR;
#ifdef MESH_COLOR
  color *= in_color;
#endif
  v_color = color;
#ifdef MESH_NORMAL
  v_normal = DRAW_NORMAL_MATRIX * in_normal;
#endif
}
