# PBR material (#289)

A window that draws the PBR preset of #289: a 5 x 5 grid of procedural spheres whose metallic factor
grows to the right and whose roughness grows downwards (one base colour, one environment), and next to
it one sphere with a "glTF-like" `rendering::Material` made from values only (no glTF file). It is
built with the Platform-Graphics Integration (the window and its Surface), the Asset-Graphics
Integration (the sphere, the textures and the environment, uploaded) and the Rendering-Graphics
Integration (the PBR shaders, the descriptions, the uniform blocks and the draw recorder). The
walk-through of the code is "The PBR preset" in
[`docs/architecture/rendering_graphics.md`](../../docs/architecture/rendering_graphics.md).

```sh
terreate_example_pbr                      # run until the window is closed
terreate_example_pbr --frames 90 --resize-at 30 --require-validation --require-resize
```

The options are those of the other examples: `--frames N` presents N frames and exits, `--resize-at K`
asks the window system to resize the window at frame K (K must be smaller than N),
`--require-validation` fails unless the validation layer is present and silent, and `--require-resize`
(needs `--resize-at`) reports SKIP, never PASS, when the window system does not resize the window.

The scripted form is the CTest `example.pbr`: SKIP, never PASS, without a window system, when the
window system does not resize the window, or when the device cannot filter 32-bit float images
linearly (the environment's format, an optional capability). The same scene is drawn offscreen,
without a window, by the CTest `example.pbr_scene` (`tests/test_example_pbr_scene.cpp`), which is the
one the gate runs, because `example.pbr` needs a window system and SKIPs without one.

## What you see

On a dark background, all lit by ONE directional light (turning slowly) and by image-based lighting
from the procedural HDR sky of `examples/ibl` (built on the CPU at start-up, no file is read):

| Item | What it is |
| --- | --- |
| grid, 5 x 5 | one sphere mesh (with tangents), one base colour (orange), one pipeline (opaque): metallic 0 to 1 from left to right, roughness 0.05 to 1 from top to bottom; one material buffer and set per sphere, one dynamic-offset slot of the per-draw buffer per draw |
| sphere on the right | a `rendering::Material` built from values: a procedural 64 x 64 checker as base colour (`srgb_color`), a procedural bump normal map (`normal_map`), an emissive factor, a texture transform (scale 2, 2), `double_sided`. A second pipeline (the variant is double sided) |

The shader writes linear radiance and the example does no tone mapping: with an 8-bit Swapchain the
reflection of the sun in the smoothest metal spheres is clipped (the offscreen test draws to half
float, where it is not).

## Files

| File | |
| --- | --- |
| `main.cpp` | the application: window, Swapchain generations with their depth images, frame loop, per-frame fence, resize, retirement |
| `pbr_scene.hpp` | the GPU scene without a window: the mesh, the textures, the environment, the default textures, the pipelines, the sets, the frame and per-draw uniforms per slot, `recordDraws` (shared with the offscreen CTest) |

The sky comes from `examples/ibl/ibl_content.hpp` (`ibl_example::skyEnvironment`, `buildContent`). The
examples are not installed. Output lines follow the other examples: `example.pbr: device=...`,
`color-format=... depth-format=... items=<n>`, the `paths` line, and
`example.pbr: frames=PASS presented=N`.

## The steps in `pbr_scene.hpp`

1. The sphere is uploaded once (`uploadMeshBlocking`) and only its buffers and `MeshDrawInfo` are kept.
2. The environment (`asset::IblData`) is uploaded with `uploadIblBlocking`, written as one uniform
   block (`pbrIblUniforms`, `writePbrIblUniforms`) and bound through `PbrIblBindings` in set 2.
3. The three 1x1 default textures are made with the explicit steps: `createPbrDefaultTextures`,
   `preparePbrDefaultTextureUpload`, then `recordPbrDefaultTextureUpload` into a command buffer the
   scene submits with a fence of its own; the staging is kept until the fence is signaled.
4. The two textures of the glTF-like material are uploaded with `withTextureRole` and
   `uploadImageBlocking`; `resolvePbrTextures` turns the material's slots into bindings from the small
   texture table and the default textures (every other material has no texture: all five slots are a
   default texture).
5. One pipeline per distinct `PbrVariant` (`pbrVariantOf`, lighting `directional_ibl`: this example lights with the
   environment; the no-IBL mode `directional_ambient` has no set 2 and is covered by the tests): opaque, and opaque double sided. Rebuilt by
   `rebuildPipelines` when the Swapchain's format changes.
6. Per frame: `pbrFrameUniforms` (the View, the light, the camera position) and the per-draw blocks
   (`meshPushConstants`) are written into the slot's buffers, then one `recordPbrDraw` per sphere.

## Native calls

`vkQueueWaitIdle` where no present fence proves the presents are done (see
`examples/textured_quad/README.md`, G7), and `glfwSetWindowSize` for the scripted resize. The image
layout transitions of the colour and depth attachments are the application's (`imageBarrier`,
`recordBarriers`); the scene records none for the frame, sets no viewport or scissor and submits
nothing for the frame.
