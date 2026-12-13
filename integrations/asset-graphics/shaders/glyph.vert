#version 450
// The vertex shader of the baseline glyph renderer (#344, part 3). One instance is one glyph quad
// (the 40-byte GlyphInstance of glyph_index.hpp); the quad is a 4-vertex triangle strip made from
// gl_VertexIndex, so there is no vertex buffer, only the instance buffer (binding 0, per instance).
//
// Pixel coordinates are y DOWN with the origin at the top-left of the viewport, which is Vulkan's
// own NDC orientation (y down), so there is no flip: ndc = px * (2 / viewport) - 1.
//
// The per-draw block is shared with glyph.frag and must keep this exact layout. Where it lives is
// chosen at build time by the macro GLYPH_UNIFORM (one SPIR-V per placement, GlyphDataPlacement):
//   not defined   `push`: a push-constant block (stages vertex and fragment, offset 0), the C++
//                 struct GlyphPushConstants of glyph_shaders.hpp, 28 bytes
//   GLYPH_UNIFORM `uniform`: a std140 uniform block at set 0, binding 1 (a DYNAMIC uniform buffer,
//                 stages vertex and fragment), the C++ struct GlyphDrawUniforms, 32 bytes: the
//                 same members and offsets plus a trailing `reserved` that pads it to 32
// The members:
//   offset  0  vec2  viewport_px
//   offset  8  float px_range
//   offset 12  float edge_value
//   offset 16  float page_w
//   offset 20  float page_h
//   offset 24  uint  premultiplied
//   offset 28  uint  reserved       (GLYPH_UNIFORM only)
layout(location = 0) in vec2 i_position; // pixel position of the top-left corner
layout(location = 1) in vec2 i_size;     // width and height in pixels
layout(location = 2) in vec4 i_uv;       // u0, v0, u1, v1 (v grows down the page)
layout(location = 3) in vec4 i_color;    // R8G8B8A8_UNORM: straight colour, 0..1
layout(location = 4) in uint i_page;     // the atlas page (array layer)

#ifdef GLYPH_UNIFORM
layout(set = 0, binding = 1, std140) uniform Draw {
  vec2 viewport_px;
  float px_range;
  float edge_value;
  float page_w;
  float page_h;
  uint premultiplied;
  uint reserved;
} pc;
#else
layout(push_constant) uniform Push {
  vec2 viewport_px;
  float px_range;
  float edge_value;
  float page_w;
  float page_h;
  uint premultiplied;
} pc;
#endif

layout(location = 0) out vec2 v_uv;
layout(location = 1) flat out uint v_page;
layout(location = 2) flat out vec4 v_color;

void main() {
  // The strip order (0,0) (1,0) (0,1) (1,1): corner = (i & 1, i >> 1).
  vec2 corner = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));
  vec2 px = i_position + corner * i_size;
  gl_Position = vec4(px * (2.0 / pc.viewport_px) - 1.0, 0.0, 1.0);
  v_uv = mix(i_uv.xy, i_uv.zw, corner);
  v_page = i_page;
  v_color = i_color;
}
