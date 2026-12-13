#version 450
// The fragment shader of the baseline glyph renderer (#344, part 3). Exactly one of these macros
// selects the variant (the build script compiles one SPIR-V per variant):
//   GLYPH_COVERAGE   the page holds anti-aliased coverage in .r (R8_UNORM)
//   GLYPH_SDF        a signed distance field in .r (sdf and psdf)
//   GLYPH_MSDF       a multi-channel field in .rgb: the distance is median(r, g, b)
//   GLYPH_MTSDF      msdf plus a true signed distance in .a; the baseline uses median(r, g, b)
//                    only (the true distance for outline and shadow effects is a later change)
//   GLYPH_COLOR_BGRA colour pixels; the BGRA order is undone by the ImageView swizzle, so .rgba
//                    here are already R, G, B, A
//
// THE OUTPUT IS ALWAYS PREMULTIPLIED: vec4(rgb * a, a), with rgb the instance colour passed
// through unconverted and a = opacity * colour.a. The pipeline blends with src = ONE and
// dst = ONE_MINUS_SRC_ALPHA (colour and alpha).
//
// screenPxRange (distance variants), the factor 2: the field stores
//   v = clamp(edge_value + d / (2 * range_px), 0, 1)
// so the whole 0..1 ramp is px_range = 2 * range_px bake pixels wide. With the quad drawn k times
// larger than the bake size, one uv unit spans page_w * k pixels horizontally, so
//   unitRange        = px_range / vec2(page_w, page_h)           (ramp width in uv units)
//   screenTexSize    = 1 / fwidth(uv) = (page_w, page_h) * k     (pixels per uv unit)
//   dot(unitRange, screenTexSize) = 2 * px_range * k             (two components)
//   screenPxRange    = max(0.5 * dot(...), 1) = max(px_range * k, 1)
// and px_range * k is the CPU function screenPxRange(df, draw_em_pixels) = 2 * range_px * k. The
// clamp to 1 keeps the anti-aliasing from becoming sharper than one pixel.
//
// The per-draw block is shared with glyph.vert (see there): a push-constant block, or, with the
// macro GLYPH_UNIFORM in addition to the one kind macro, a std140 uniform block at set 0, binding 1.
#if (defined(GLYPH_COVERAGE) + defined(GLYPH_SDF) + defined(GLYPH_MSDF) + defined(GLYPH_MTSDF) + \
     defined(GLYPH_COLOR_BGRA)) != 1
#error "define exactly one of GLYPH_COVERAGE, GLYPH_SDF, GLYPH_MSDF, GLYPH_MTSDF, GLYPH_COLOR_BGRA"
#endif

layout(set = 0, binding = 0) uniform sampler2DArray atlas;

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

layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in uint v_page;
layout(location = 2) flat in vec4 v_color;

layout(location = 0) out vec4 o_color;

float median(float a, float b, float c) { return max(min(a, b), min(max(a, b), c)); }

float screenPxRange() {
  vec2 unitRange = vec2(pc.px_range) / vec2(pc.page_w, pc.page_h);
  vec2 screenTexSize = vec2(1.0) / fwidth(v_uv);
  return max(0.5 * dot(unitRange, screenTexSize), 1.0);
}

float fieldOpacity(float sd) {
  return clamp((sd - pc.edge_value) * screenPxRange() + 0.5, 0.0, 1.0);
}

void main() {
  vec4 t = texture(atlas, vec3(v_uv, float(v_page)));
#if defined(GLYPH_COVERAGE)
  float a = t.r * v_color.a;
  o_color = vec4(v_color.rgb * a, a);
#elif defined(GLYPH_SDF)
  float a = fieldOpacity(t.r) * v_color.a;
  o_color = vec4(v_color.rgb * a, a);
#elif defined(GLYPH_MSDF) || defined(GLYPH_MTSDF)
  float a = fieldOpacity(median(t.r, t.g, t.b)) * v_color.a;
  o_color = vec4(v_color.rgb * a, a);
#else
  // The texel as premultiplied colour, tinted by the instance colour (white leaves it unchanged).
  vec3 pm = (pc.premultiplied != 0u) ? t.rgb : t.rgb * t.a;
  o_color = vec4(pm * v_color.rgb * v_color.a, t.a * v_color.a);
#endif
}
