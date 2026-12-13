#version 450
// The fragment shader of the `unlit` mesh preset (#287): the colour is the base colour times the
// vertex colour (when the vertex shader was the MESH_COLOR one), with its alpha, unchanged. No
// light, no normal, no frame data. The output is written as it is: a straight (not premultiplied)
// alpha, which the alpha-blended blend preset (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) expects.

layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
  out_color = v_color;
}
