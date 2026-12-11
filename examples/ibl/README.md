# Image-based lighting, first sampled

A window that samples an uploaded `asset::IblData` (#290): a procedural HDR sky (a blue gradient, a
warm band on the horizon that is cool towards one side, a dark ground and a bright sun disc, built on
the CPU in `ibl_content.hpp`, no file) goes through `asset::buildIblData` (SH9 irradiance, prefiltered
specular cube, BRDF LUT), is uploaded with `uploadIblBlocking` and is read by one small fragment shader.
It is the end-to-end reference of the sampling contract in
[`docs/architecture/asset_graphics_ibl.md`](../../docs/architecture/asset_graphics_ibl.md) ("Using the
IBL data in a shader").

**It is not a renderer.** The library has no PBR renderer or shading API (that is #289); the shader
(`shaders/ibl.frag`) is an example-local demonstration of how the documented contract is read, with a
simple Reinhard tone map so that an 8-bit window can show HDR values.

```sh
terreate_example_ibl                      # run until the window is closed
terreate_example_ibl --rotate 0           # keep the environment still
terreate_example_ibl --frames 90 --resize-at 30 --require-validation --require-resize
```

The scripted form is the CTest `example.ibl` (SKIP, never PASS, without a window system, when the
window system does not resize the window, or on a device that cannot filter 32-bit float images
linearly; see `examples/triangle`). The same scene is drawn offscreen, without a window, by the CTest
`example.ibl_scene` (`tests/test_example_ibl_scene.cpp`), which compares the picture with CPU
expectations of the contract and is what the gate runs.

## What you see

| Region | What it is |
| --- | --- |
| top, five bands | the environment seen in view direction at the roughness 0, 0.25, 0.5, 0.75 and 1 (`textureLod(cube, R * dir, roughness * (mip_count - 1))`): the sky blurs from left to right; the sun disc is a bright spot in the first band, a glow in the second and gone in the last |
| upper row of spheres | a gold-like metal (F0 given, no diffuse): the specular term `intensity * prefiltered * (F0 * A + B)`, roughness 0 to 1 |
| lower row of spheres | a red-like dielectric (F0 0.04): the SH9 diffuse term `albedo / pi * E(n)` plus the same specular term |
| bottom strip | the BRDF LUT itself, `(R, G) = (A, B)`: x is `NdotV`, y is roughness, the top row is roughness 0, so the green corner is at the top left |

The environment turns slowly about +Y (a quarter of a degree a frame; the rotation of `IblData` is a push
constant); `--rotate <degrees>` fixes it. Output: `example.ibl: device=...`, `color-format=... output=...`,
`ibl: cube=64x6 mips=6 sh9=yes lut=32 build_ms=<n>`, the `paths` line and `example.ibl: frames=PASS presented=N`.

## Files

| File | |
| --- | --- |
| `main.cpp` | the application: window, Swapchain, frame loop, per-frame fences, resize, retirement |
| `ibl_scene.hpp` | the GPU scene without a window: upload, SH9 buffer, descriptor set, pipeline, one draw |
| `ibl_content.hpp` | the procedural sky and the `buildIblData` options, each number explained (no Vulkan) |
| `ibl_layout.hpp` | where each part is drawn, the push constants, the output modes (no Vulkan; the shader repeats the constants) |
| `shaders/ibl.vert`, `shaders/ibl.frag` | the GLSL |
| `ibl_spirv.hpp` | the SPIR-V of the two, generated; no shader compiler runs when the example is built |

## Regenerating the shaders

```sh
nix develop --command examples/ibl/shaders/make_ibl_spirv.sh
```

The script runs `glslangValidator` and `spirv-val` (both are in the Nix devShell) and rewrites
`ibl_spirv.hpp` with the SHA-256 of the two GLSL files; the CTest `example.ibl_shader_drift` fails when
a GLSL file changed and the script was not run. A different glslang version may give different words
for the same GLSL.

The examples are not installed. Native calls: `vkQueueWaitIdle` where no present fence proves the
presents are done (see `examples/textured_quad/README.md`, G7), and `glfwSetWindowSize` for the scripted
resize.
