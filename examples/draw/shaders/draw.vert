#version 450

// One vertex from the vertex Buffer: a position in clip space (x to the right, y down, both
// from -1 to 1) and a color. The locations match vertexAttribute<...>(location, ...) in the C++.
layout(location = 0) in vec2 position;
layout(location = 1) in vec3 color;

layout(location = 0) out vec3 out_color;

void main() {
  gl_Position = vec4(position, 0.0, 1.0);
  out_color = color;
}
