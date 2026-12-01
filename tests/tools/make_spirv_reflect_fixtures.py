#!/usr/bin/env python3
"""Makes tests/spirv_reflect_fixtures.hpp: tiny SPIR-V binaries for the SPIR-V reflection tests.

The sources are the strings below (GLSL for glslangValidator, SPIR-V assembly for spirv-as). They are
compiled once; the binaries are embedded, so the tests need no shader compiler. Needs
`glslangValidator`, `spirv-as` and `spirv-val` (the Nix devShell has them: glslang 16.3.0 and
SPIRV-Tools v2026.2 made the committed header):

  nix develop --command python3 -I tests/tools/make_spirv_reflect_fixtures.py \\
      > tests/spirv_reflect_fixtures.hpp
  nix develop --command clang-format -i tests/spirv_reflect_fixtures.hpp

Every binary is checked with `spirv-val --target-env vulkan1.3` (vulkan1.1 for the SPIR-V 1.3 assembly)
before it is embedded, except the Kernel module, which is an OpenCL module by design.
"""
import os
import subprocess
import sys
import tempfile

COMPUTE = """#version 450
layout(local_size_x = 8, local_size_y = 4, local_size_z = 2) in;
layout(constant_id = 3) const uint kScale = 7u;
layout(constant_id = 5) const bool kFlag = true;
layout(constant_id = 9) const float kBias = 1.5;
layout(set = 0, binding = 0) uniform Params { vec4 scale; } params;
layout(set = 0, binding = 1) readonly buffer InBuf { uint data[]; } in_buf;
layout(set = 0, binding = 2) writeonly buffer OutBuf { uint data[]; } out_buf;
layout(set = 1, binding = 0, rgba8) uniform image2D target_image;
layout(push_constant) uniform Push { uint count; uint offset; float k; } pc;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i < pc.count) {
    out_buf.data[i + pc.offset] =
        in_buf.data[i] * kScale + uint(params.scale.x * kBias) + (kFlag ? 1u : 0u);
    imageStore(target_image, ivec2(int(i), 0), vec4(pc.k));
  }
}
"""

VERTEX = """#version 450
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 3) in uvec4 in_joints;
layout(location = 4) in vec4 in_color;
layout(set = 0, binding = 0) uniform Camera { mat4 view_proj; } camera;
layout(push_constant) uniform Push { layout(offset = 16) vec4 tint; } pc;
layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_tint;
void main() {
  gl_Position = camera.view_proj * vec4(in_position, 1.0);
  out_uv = in_uv;
  out_tint = pc.tint * in_color * float(in_joints.x);
}
"""

FRAGMENT = """#version 450
#extension GL_EXT_nonuniform_qualifier : enable
layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_tint;
layout(set = 0, binding = 0) uniform sampler2D albedo;
layout(set = 0, binding = 1) uniform Material { vec4 base; } material;
layout(set = 0, binding = 2) uniform sampler2D albedo_array[4];
layout(set = 1, binding = 0) uniform texture2D tex;
layout(set = 1, binding = 1) uniform sampler smp;
layout(set = 1, binding = 2) uniform samplerBuffer texels;
layout(set = 1, binding = 3, input_attachment_index = 0) uniform subpassInput prev;
layout(set = 2, binding = 0) uniform texture2D bindless[];
layout(push_constant) uniform Push { layout(offset = 16) vec4 tint; } pc;
layout(location = 0) out vec4 out_color;
void main() {
  vec4 c = texture(albedo, in_uv) * material.base + texture(albedo_array[2], in_uv);
  c += texture(sampler2D(tex, smp), in_uv) + texelFetch(texels, 0) + subpassLoad(prev);
  c += texture(sampler2D(bindless[nonuniformEXT(int(in_tint.x))], smp), in_uv);
  out_color = c * pc.tint * in_tint;
}
"""

SPEC_LOCAL = """#version 450
layout(local_size_x_id = 1, local_size_y_id = 2) in;
layout(constant_id = 4) const int kCount = 4;
layout(set = 0, binding = 0) uniform sampler2D arr[kCount];
layout(set = 0, binding = 1, std430) buffer Out { vec4 v; } out_buf;
void main() { out_buf.v = texture(arr[0], vec2(0.0)); }
"""

MATRIX_VERTEX = """#version 450
#extension GL_ARB_gpu_shader_fp64 : enable
layout(location = 0) in mat4 in_m;
layout(location = 4) in dvec3 in_d;
layout(location = 6) in vec4 in_p;
layout(location = 7) in vec2 in_pair[2];
void main() { gl_Position = in_m * in_p + vec4(float(in_d.x)) + vec4(in_pair[1], in_pair[0]); }
"""

PUSH_LAYOUT = """#version 450
layout(local_size_x = 1) in;
layout(push_constant) uniform P { layout(offset = 16) float a; float arr[3]; vec3 c; mat3 m; } pc;
layout(set = 0, binding = 0) buffer B { float o; } b;
void main() { b.o = pc.a + pc.arr[1] + pc.c.x + pc.m[0][0]; }
"""

# Two entry points (a vertex and a fragment one) of one SPIR-V 1.3 module. Set 0 binding 0 is a
# uniform buffer in "vmain" and a storage buffer in "fmain" (ambiguous); set 0 binding 1 is the same
# uniform buffer in both.
MULTI = """               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint Vertex %vmain "vmain" %pos
               OpEntryPoint Fragment %fmain "fmain"
               OpExecutionMode %fmain OriginUpperLeft
               OpName %vmain "vmain"
               OpName %fmain "fmain"
               OpName %ubo_a "ubo_a"
               OpName %ssbo_b "ssbo_b"
               OpName %ubo_shared "ubo_shared"
               OpDecorate %UboBlock Block
               OpMemberDecorate %UboBlock 0 Offset 0
               OpDecorate %SsboBlock Block
               OpMemberDecorate %SsboBlock 0 Offset 0
               OpDecorate %ubo_a DescriptorSet 0
               OpDecorate %ubo_a Binding 0
               OpDecorate %ssbo_b DescriptorSet 0
               OpDecorate %ssbo_b Binding 0
               OpDecorate %ubo_shared DescriptorSet 0
               OpDecorate %ubo_shared Binding 1
               OpDecorate %pos BuiltIn Position
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
      %float = OpTypeFloat 32
    %v4float = OpTypeVector %float 4
        %int = OpTypeInt 32 1
       %zero = OpConstant %int 0
   %UboBlock = OpTypeStruct %v4float
  %SsboBlock = OpTypeStruct %v4float
    %ptr_ubo = OpTypePointer Uniform %UboBlock
   %ptr_ssbo = OpTypePointer StorageBuffer %SsboBlock
   %ptr_u_v4 = OpTypePointer Uniform %v4float
   %ptr_s_v4 = OpTypePointer StorageBuffer %v4float
   %ptr_o_v4 = OpTypePointer Output %v4float
      %ubo_a = OpVariable %ptr_ubo Uniform
     %ssbo_b = OpVariable %ptr_ssbo StorageBuffer
 %ubo_shared = OpVariable %ptr_ubo Uniform
        %pos = OpVariable %ptr_o_v4 Output
      %vmain = OpFunction %void None %fn
         %v0 = OpLabel
         %a0 = OpAccessChain %ptr_u_v4 %ubo_a %zero
         %a1 = OpLoad %v4float %a0
         %s0 = OpAccessChain %ptr_u_v4 %ubo_shared %zero
         %s1 = OpLoad %v4float %s0
        %sum = OpFAdd %v4float %a1 %s1
               OpStore %pos %sum
               OpReturn
               OpFunctionEnd
      %fmain = OpFunction %void None %fn
         %f0 = OpLabel
         %b0 = OpAccessChain %ptr_s_v4 %ssbo_b %zero
         %b1 = OpLoad %v4float %b0
         %t0 = OpAccessChain %ptr_u_v4 %ubo_shared %zero
         %t1 = OpLoad %v4float %t0
               OpReturn
               OpFunctionEnd
"""

# An OpenCL kernel: its execution model has no Vulkan shader stage.
KERNEL = """               OpCapability Addresses
               OpCapability Kernel
               OpMemoryModel Physical32 OpenCL
               OpEntryPoint Kernel %k "kern"
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
          %k = OpFunction %void None %fn
         %l0 = OpLabel
               OpReturn
               OpFunctionEnd
"""

# name, kind, source text, glslangValidator suffix or spirv-as target, validation environment
FIXTURES = [
    ("compute", "glsl", COMPUTE, "comp", "vulkan1.3"),
    ("vertex", "glsl", VERTEX, "vert", "vulkan1.3"),
    ("fragment", "glsl", FRAGMENT, "frag", "vulkan1.3"),
    ("spec_local", "glsl", SPEC_LOCAL, "comp", "vulkan1.3"),
    ("matrix_vertex", "glsl", MATRIX_VERTEX, "vert", "vulkan1.3"),
    ("push_layout", "glsl", PUSH_LAYOUT, "comp", "vulkan1.3"),
    ("multi_entry", "asm", MULTI, "spv1.3", "vulkan1.1"),
    ("kernel", "asm", KERNEL, "spv1.3", None),
]


def run(args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL)


def version(args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout.splitlines()[0]


def build(work, name, kind, text, option, env):
    source = os.path.join(work, name + (".glsl." + option if kind == "glsl" else ".spvasm"))
    binary = os.path.join(work, name + ".spv")
    with open(source, "w") as handle:
        handle.write(text)
    if kind == "glsl":
        run(["glslangValidator", "-V", "--target-env", "vulkan1.3", source, "-o", binary])
    else:
        run(["spirv-as", "--target-env", option, source, "-o", binary])
    if env is not None:
        run(["spirv-val", "--target-env", env, binary])
    with open(binary, "rb") as handle:
        data = handle.read()
    return [int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data), 4)]


def main():
    glslang = version(["glslangValidator", "--version"])
    spirv_tools = version(["spirv-as", "--version"])
    out = sys.stdout
    out.write("""#ifndef TERREATE_TESTS_SPIRV_REFLECT_FIXTURES_HPP
#define TERREATE_TESTS_SPIRV_REFLECT_FIXTURES_HPP

// Generated by tests/tools/make_spirv_reflect_fixtures.py; do not edit by hand. Each array is a tiny
// SPIR-V binary made once from the source text above it with %s
// (`glslangValidator -V --target-env vulkan1.3`) or spirv-as (%s),
// and checked with spirv-val. They are embedded so that the tests need no shader compiler.

#include <array>
#include <cstdint>

namespace spirv_reflect_fixtures {
""" % (glslang.replace("\n", " "), spirv_tools))
    with tempfile.TemporaryDirectory() as work:
        for name, kind, text, option, env in FIXTURES:
            words = build(work, name, kind, text, option, env)
            how = "glslangValidator (stage .%s)" % option if kind == "glsl" else "spirv-as --target-env %s" % option
            out.write("\n// %s: %s. Source:\n" % (name, how))
            for line in text.splitlines():
                out.write("//   %s\n" % line.rstrip())
            out.write("inline constexpr std::array<std::uint32_t, %d> %s{\n" % (len(words), name))
            for i in range(0, len(words), 8):
                out.write("    " + ", ".join("0x%08x" % w for w in words[i:i + 8]) + ",\n")
            out.write("};\n")
    out.write("\n} // namespace spirv_reflect_fixtures\n\n#endif // TERREATE_TESTS_SPIRV_REFLECT_FIXTURES_HPP\n")


if __name__ == "__main__":
    main()
