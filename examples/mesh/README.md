# Meshes with the baseline mesh shaders

A window that draws five procedural meshes with the baseline mesh shaders of #287: a box lit by one
directional light turning in front of a ground plane, an unlit sphere, a vertex-coloured quad and an
alpha-blended quad drawn last. It is built with the Platform-Graphics Integration (the window and
its Surface), the Asset-Graphics Integration (the meshes, uploaded to vertex and index buffers) and
the Rendering-Graphics Integration (the mesh shaders, the frame uniforms of a `View` and a light,
and the draw recorder). The walk-through of the code is "Drawing meshes" in
[`docs/architecture/rendering_graphics.md`](../../docs/architecture/rendering_graphics.md).

```sh
terreate_example_mesh                      # run until the window is closed
terreate_example_mesh --instances --glass  # + a grid of boxes in one instanced draw, + sorted panes
terreate_example_mesh --frames 90 --resize-at 30 --require-validation --require-resize
```

`--instances` adds a grid of twelve boxes drawn with ONE instanced draw, and `--glass` adds two more see-through panes
to the one in front; neither changes the default scene. The options below are those of the other examples: `--frames N` presents N frames and exits,
`--resize-at K` asks the window system to resize the window at frame K (K must be smaller than N),
`--require-validation` fails unless the validation layer is present and silent, and
`--require-resize` (needs `--resize-at`) reports SKIP, never PASS, when the window system does not
resize the window.

The scripted form is the CTest `example.mesh`: SKIP, never PASS, without a window system or when the
window system does not resize the window (see `examples/triangle`). The same scene is drawn
offscreen, without a window, by the CTest `example.mesh_scene` (`tests/test_example_mesh_scene.cpp`),
which is the one the gate runs, because `example.mesh` needs a window system and SKIPs without one.

## What you see

On a dark blue-grey background, in the order of the draws:

| Item | What it is |
| --- | --- |
| box (left) | lambert shading, orange, turning in the light of one directional light; the ambient colour lifts the faces turned away from it |
| sphere (right) | unlit, blue: one flat colour |
| ground plane | lambert, grey, drawn after the box: the depth test is what hides the ground behind the box |
| quad (above the middle) | unlit with a vertex colour: red, green, blue and yellow corners |
| quad (in front) | unlit, red at half alpha, drawn last: alpha-blended, no depth write, so what is behind it shows through |
| grid (`--instances`) | twelve lambert boxes (two rows, three on each side) in ONE instanced draw: the model matrix and colour of each travel in a second vertex binding with per-instance rate, packed with `meshInstance` and rewritten every frame (they turn with the time) |
| panes (`--glass`) | the red pane plus a blue one behind it and a green one in front, listed out of depth order: each frame the application computes `rendering::viewDepth` of each and `rendering::sortByDepth` (back to front) and draws them in that order |

The box turns by the frame number (1/60 s per presented frame), so a scripted run is deterministic.
Resize the window: the aspect of the camera follows the new extent.

## Files

| File | |
| --- | --- |
| `main.cpp` | the application: window, Swapchain generations with their depth images, frame loop, per-frame fence, resize, retirement |
| `mesh_scene.hpp` | the GPU scene without a window: meshes, pipelines, frame uniforms per slot, `recordDraws` (shared with the offscreen CTest) |

The examples are not installed. Output lines follow the other examples: `example.mesh: device=...`,
`color-format=... depth-format=... items=<n>`, the `paths` line, and
`example.mesh: frames=PASS presented=N`.

## Native calls

`vkQueueWaitIdle` where no present fence proves the presents are done (see
`examples/textured_quad/README.md`, G7), and `glfwSetWindowSize` for the scripted resize. The mesh
draws themselves need neither: the scene records no barrier, sets no viewport or scissor, submits
nothing and waits for nothing except the one upload before the frame loop. The image layout
transitions of the colour and depth attachments are the application's (`imageBarrier`,
`recordBarriers`).

## Instancing and the draw order

The instanced grid and the sorted panes are the whole of #287 part 2 in this example: `Scene::updateFrame` packs one `MeshInstance` per cell and writes them with `writeMeshInstances`, sorts the see-through items by view-space depth, and `Scene::recordDraws` draws the opaque items, then the grid with one `recordMeshInstancedDraw`, then the panes far to near. The grid has its own set layout and pipeline layout (an instanced draw has no per-draw data of the placement), over the same frame uniform buffer. `SceneOptions::grid = GridDraw::separate` draws the same boxes as twelve ordinary draws; the offscreen CTest compares the two. Grouping draws into instanced draws is the application's job (there is no batching API); see "Instanced draws" in [Rendering-Graphics Integration](../../docs/architecture/rendering_graphics.md).

## Where the per-draw data lives

The helper offers three placements of the model matrix, the normal matrix and the base colour
(`MeshDataPlacement`, chosen by the application, no default): `uniform` (the standard: a dynamic-offset uniform buffer,
one aligned slot per draw, no push constants used), `push_full` (128 bytes of push constants) and `push_compact` (80
bytes; the vertex shader computes the normal matrix, 48 bytes stay free). This example uses `uniform`;
`mesh_scene.hpp` implements all three through `SceneOptions`, and the offscreen CTest `example.mesh_scene` draws the
scene in each of them and compares the pixels. See "Where the per-draw data lives" in
[Rendering-Graphics Integration](../../docs/architecture/rendering_graphics.md).
