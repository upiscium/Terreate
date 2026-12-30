#version 450

// The color of the vertex, interpolated across the triangle.
layout(location = 0) in vec3 color;
layout(location = 0) out vec4 out_color;

void main() { out_color = vec4(color, 1.0); }
