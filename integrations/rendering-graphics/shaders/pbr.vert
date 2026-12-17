#version 450
// The vertex shader of the `pbr` mesh preset (#289, part 2). One source, four SPIR-V blobs chosen
// by macros (see make_mesh_spirv.sh):
//   PBR_COLOR    reads the vertex colour (location 3) and multiplies it into the base colour;
//   PBR_TANGENT  reads the tangent (location 4, a vec4: xyz and the sign of the bitangent) and
//                gives the fragment shader a world-space tangent and the bitangent sign (the vertex
//                sign times the sign of the determinant of the model matrix: mirrored nodes).
// WITHOUT a macro the shader does not declare, and so does not read, that attribute: a vertex input
// that the pipeline does not provide has no defined value, and a specialization constant cannot
// remove a declaration, so these two (and only these two) stay separate blobs. Everything else the
// preset varies (alpha mode, double sided, unlit, tangent frame) is a specialization constant of the
// FRAGMENT shader (pbr.frag), one blob.
//
// Inputs, the locations of defaultMeshAttributeBindings: position 0, normal 1, texcoord set 0 2,
// colour 3 (PBR_COLOR), tangent 4 (PBR_TANGENT). The preset reads texcoord set 0 only.
//
// Per frame (set 0, binding 0, std140, PbrFrameUniforms): view_projection, the light, the ambient
// colour, the camera position. Per draw (set 0, binding 1, a uniform buffer bound with a DYNAMIC
// offset, std140, MeshDrawUniforms): model, the normal matrix, a base colour tint. The PBR preset
// supports the `uniform` placement of the per-draw data only (see MeshDataPlacement).

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv0;
#ifdef PBR_COLOR
layout(location = 3) in vec4 in_color;
#endif
#ifdef PBR_TANGENT
layout(location = 4) in vec4 in_tangent;
#endif

layout(set = 0, binding = 0, std140) uniform Frame {
  mat4 view_projection;
  vec4 light_direction;  // xyz: the direction the light travels (world), w: 0
  vec4 light_color;      // rgb: linear colour, w: intensity
  vec4 ambient;          // rgb: linear colour, w: 0
  vec4 camera_position;  // xyz: the eye in world space, w: 1
} frame;

layout(set = 0, binding = 1, std140) uniform Draw {
  mat4 model;
  vec4 normal_column0; // xyz: column 0 of the normal matrix, w: 0
  vec4 normal_column1;
  vec4 normal_column2;
  vec4 base_color;     // a per-draw tint, multiplied into the material's base colour
} draw;

layout(location = 0) out vec3 v_world_position;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec2 v_uv0;
layout(location = 3) out vec4 v_color;
layout(location = 4) out vec4 v_tangent; // xyz: world-space tangent, w: the bitangent sign times sign(det model); 0 without PBR_TANGENT

void main() {
  vec4 world = draw.model * vec4(in_position, 1.0);
  gl_Position = frame.view_projection * world;
  v_world_position = world.xyz;
  mat3 normal_matrix =
      mat3(draw.normal_column0.xyz, draw.normal_column1.xyz, draw.normal_column2.xyz);
  v_normal = normal_matrix * in_normal;
  v_uv0 = in_uv0;
  vec4 color = draw.base_color;
#ifdef PBR_COLOR
  color *= in_color;
#endif
  v_color = color;
#ifdef PBR_TANGENT
  // A tangent is a direction ALONG the surface: it follows the model's linear part, not the normal
  // matrix. The fragment shader builds the bitangent as cross(N, T) * sign: N follows the normal
  // matrix (the inverse transpose) and T the model matrix, and the cross product of two vectors that
  // a REFLECTION has mirrored is the mirror image of the cross product with the opposite sign. So
  // when the determinant of the model's 3x3 is negative (a mirrored node: a negative scale) the
  // handedness sign must be flipped, or the bitangent (the green channel of the normal map) is
  // inverted. The determinant is the scalar triple product of the columns.
  mat3 linear = mat3(draw.model);
  float handedness = dot(cross(linear[0], linear[1]), linear[2]) < 0.0 ? -1.0 : 1.0;
  v_tangent = vec4(linear * in_tangent.xyz, in_tangent.w * handedness);
#else
  v_tangent = vec4(0.0);
#endif
}
