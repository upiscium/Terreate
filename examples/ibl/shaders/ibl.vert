#version 450
// examples/ibl: one full-screen triangle from the vertex index (no vertex buffer). Pixel
// (0, 0) of the target is the top left corner, as gl_FragCoord reports it.
void main() {
  const vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4((corner * 2.0) - 1.0, 0.0, 1.0);
}
