# Rendering-Graphics Integration: drawing meshes (#287 parts 1 and 2) and the PBR preset (#289 part 2)

`Terreate::IntegrationRenderingGraphics` (`terreate::integration::rendering_graphics`) draws a mesh that is already
on the GPU with [Rendering](rendering.md)'s values (`Transform`, `View`, `DirectionalLight`) through
[Graphics](graphics_pipeline.md). Its headers are `<terreate/integration/rendering_graphics/mesh_shaders.hpp>` (the
baseline shaders and the two data blocks they read) and `<terreate/integration/rendering_graphics/mesh_draw.hpp>` (the
descriptions of the pipeline state, the frame uniform buffer and one validated draw recorder).

It is the explicit counterpart of the glyph draw helper of [Glyph quads](asset_graphics_glyph.md): functions that
return **editable descriptions**, a pipeline the **application** creates, and **one recorder** with borrowed
arguments. It owns no object, keeps no state, creates no pipeline, begins and ends no rendering, records no barrier,
submits nothing, waits for nothing, and decides no draw order. There is no scene, no material system and no global
renderer; native Vulkan stays available at every step.

## Responsibility and non-goals

| It does | It does not |
| --- | --- |
| Three shader presets as offline SPIR-V (`unlit`, `lambert`, and the `pbr` preset of #289, see "The PBR preset") | Compile shaders at build or run time; a scene or material system, load a model, upload a texture implicitly |
| Describe the descriptor set layout, the push-constant range, the pipeline layout and the pipeline for a mesh | Create a layout, pipeline, pool, set or buffer except `createMeshShaderModule` |
| Pack the per-draw push constants and the per-frame uniform block from `Transform`/`Mat4`, `View` and `DirectionalLight` | Own a camera, a scene graph, an ECS or a transform hierarchy |
| Record one mesh, or ONE instanced draw of many copies of it, into the application's own rendering scope | Batch, cull or choose the draw order |
| Offer a blend and depth-write preset for opaque and for alpha-blended draws | Sort transparent draws: the application draws them far to near, with the key and sort of Rendering (`viewDepth`, `sortByDepth`) if it likes |
| Describe the instance stream and pack instances (`MeshInstance`, `MeshInstanceSource`) | Group draws into instanced draws (no batching API; indirect batching is #357) |

Part 2 of #287 adds instanced draws (a second vertex binding for per-instance data; see "Instanced draws"), the CPU
sorting keys for the draw order (in [Rendering](rendering.md), "Draw order") and states that batching is the
application's job. Indirect-draw batching is #357.

## Public dependencies

Exactly `Terreate::Rendering` and `Terreate::Graphics` (and, through them, Geometry, Core and Vulkan). **Not Asset**:
a mesh arrives as a vertex buffer, an optional index buffer and a `graphics::MeshDrawInfo`, whatever made them. The
include-boundary rules allow this component to include `rendering`, `graphics`, `geometry` and `core` and nothing
else, and Rendering and Graphics may not include it. The option is `TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS`: on
by default only when Rendering and Graphics are, and a configure error when asked for without one of them. Request it
with `find_package(Terreate REQUIRED COMPONENTS IntegrationRenderingGraphics)`.

### Where `MeshDrawInfo` lives

`graphics::MeshDrawInfo` (`<terreate/graphics/mesh_draw_info.hpp>`) is plain Graphics data: the vertex and index counts,
the index type, the topology, the one vertex binding and its attributes. Graphics defines it so that **both** sides can
use it without knowing each other: the Asset-Graphics Integration fills it from a plan
(`asset_graphics::meshDrawInfo(const MeshUploadPlan &)`, which copies the plan's fields one to one and does not refer
to the plan afterwards), and this Integration reads it. An Integration may not include another Integration, and
defining the type here would force Asset-Graphics to depend on Rendering-Graphics; defining it in Asset-Graphics
would force a drawing application to depend on Asset. A mesh that does not come from Asset fills the struct by hand.

## Drawing meshes

The walk-through of `examples/mesh` (the application) and `examples/mesh/mesh_scene.hpp` (everything that does not
depend on the window; the same code is drawn offscreen by the CTest `example.mesh_scene`).

1. **The mesh on the GPU.** With Asset: `asset_graphics::uploadMeshBlocking` (or `submitMeshUpload`) with the default
   attribute bindings (position 0, normal 1, texcoord set 0 2, colour set 0 3, tangent 4) gives the buffers and a plan;
   keep `meshDrawInfo(plan)` next to the buffers and drop the plan (its CPU bytes).
2. **Choose the placement of the per-draw data** (`MeshDataPlacement`: `push_full`, `push_compact` or `uniform`,
   see "Where the per-draw data lives"), then the shader modules:
   `createMeshShaderModule(device, meshVertexShaderFor(shading, vertex_color, placement))` and
   `createMeshShaderModule(device, meshFragmentShaderFor(shading))`. (`meshShaderSpirv` plus `graphics::SpirvBinary`
   and `createShaderModule` is what it calls.)
3. **Layouts.** `meshFrameDescriptorSetLayoutDescription(placement)` to `graphics::createDescriptorSetLayout`;
   `meshPipelineLayoutDescription(placement, own_ranges, device_limit)` with that set layout to
   `graphics::createPipelineLayout` (your own push-constant ranges, where the placement leaves room, go in here).
4. **The pipeline.** `meshPipelineDescription(info, request)` returns a `graphics::GraphicsPipelineDescription` (edit it
   if needed), and `graphics::createGraphicsPipeline` takes it with the two modules and the layout. One pipeline per
   vertex layout, preset, blend mode and attachment format. Viewport and scissor are dynamic.
5. **The frame uniforms.** One uniform buffer per frame in flight (`meshFrameBufferDescription()`), a descriptor set
   written once with `updateMeshFrameDescriptor`, and each frame
   `writeMeshFrameUniforms(buffer, meshFrameUniforms(view, light, ambient))`. The GPU must not be reading the buffer
   you rewrite: the fence of the frame that used the slot is the application's.
6. **Per frame**, inside the application's own Dynamic Rendering scope with the viewport and scissor set: for every
   mesh `meshPushConstants` (or `meshCompactPushConstants`, or a slot of the per-draw buffer written with
   `writeMeshDrawUniforms`) and `recordMeshDraw`, in the application's order.

`recordMeshDraw(device, command, scope, params)` records, in this order and nothing else, `graphics::recordBindPipeline`,
`recordBindDescriptorSets` (set 0 is the frame set; for `uniform` with the draw's dynamic offset), `recordPushConstants` (the block of the placement: 128 bytes for `push_full`, 80 for `push_compact`, none for `uniform`),
`recordBindVertexBuffers`, and for an indexed mesh `recordBindIndexBuffer` and `recordDrawIndexed` (all indices, one
instance), otherwise `recordDraw`. It runs through the stateful Graphics recorders (`GraphicsBindingState`, which lives
for the call), so Graphics checks the bound pipeline's vertex input against the bound buffers. `validateMeshDraw`
runs first, with no device, and refuses a null object, a mesh info that is not self-consistent, a vertex or index
buffer without its usage or too small for the counts, an index buffer that is missing (or extra), a pipeline whose
effective vertex input or topology is not the mesh's, and a layout that is not the helper's. Errors of the Graphics
recorders are returned unchanged; after one of those the command buffer should not be submitted.

## The shader presets

There are two presets and no material system. A preset is a vertex shader and a fragment shader chosen by
`MeshShading` and by whether the mesh's colour attribute is read.

| | `MeshShading::unlit` | `MeshShading::lambert` |
| --- | --- | --- |
| Output | `base_color * vertex colour`, alpha included | that colour times `ambient + light_color * intensity * max(dot(N, -light_direction), 0)`, alpha = the colour's alpha |
| Mesh must have | position at location 0, float32 with 3 or 4 components | position (0) and normal (1), both float32 with 3 or 4 components |
| Light | none (the frame block's light is not read) | one `rendering::DirectionalLight`, single sided, no falloff, no specular, no shadow, no 1/pi |
| Texcoord, tangent | not read (a stream that carries them is fine) | not read |

Attribute locations are those of `asset_graphics::defaultMeshAttributeBindings`, and a mesh from the default plan
needs no remapping. The **vertex colour is explicit**, never guessed: `MeshPipelineRequest::vertex_color == true` selects
the shader that reads location 3 and multiplies it into the base colour, and the mesh MUST have it: a vertex input a
pipeline does not provide has no defined value, so `meshPipelineDescription` refuses a mesh without it
(`MeshDrawError::missing_attribute`). With `false` the shader does not declare location 3 and ignores it even if the
mesh has it. The same check refuses a lambert pipeline for a mesh without normals. The normal is transformed by the
normal matrix of the model and normalised in the fragment shader; the surface is lit on the side the normal faces (a
back face is not flipped, so draw lit meshes with back-face culling, the default).

The output is linear: with an sRGB colour attachment the hardware applies the transfer function; with an `UNORM` one
the numbers are written as they are (the offscreen test compares them directly). `light_color * intensity` is a plain
scale: the lux of a `DirectionalLight` is not converted, so choose the intensity for the exposure you want.

Topologies: triangle list, strip and fan, and line list and strip. Point lists are refused (the shader writes no
point size), as are adjacency topologies and patch lists (`MeshDrawError::unsupported_topology`).

### Offline SPIR-V and the drift check

`shaders/mesh.vert` (one source; the macros `MESH_NORMAL` and `MESH_COLOR` switch the normal and colour inputs, so the
sixteen vertex blobs read exactly the attributes they name and fetch the per-draw data from the placement the macros `MESH_PLACEMENT_COMPACT` and `MESH_PLACEMENT_UNIFORM` select, `MESH_PLACEMENT_PUSH_FULL` being the default, or, with `MESH_INSTANCE_VERTEX`, from the per-instance attributes), `mesh_unlit.frag` and `mesh_lambert.frag` are compiled by
`integrations/rendering-graphics/shaders/make_mesh_spirv.sh` (glslangValidator and spirv-val, both in the Nix devShell)
into `src/mesh_spirv.cpp`, which records the SHA-256 of the three GLSL files. No compiler is needed to build or to
run. The CTest `integration.rendering_graphics.mesh_shader_drift` fails when a GLSL file changed and the script was not
run; `integration.rendering_graphics.mesh_shaders` pins every blob with a golden hash, checks that each is a well-formed
module with one `main` entry point and the documented vertex input locations, and that its uniform and push-constant
blocks have the offsets of the C++ structs. The GLSL is not installed: the installed library carries the SPIR-V, and a
custom shader starts from the GLSL in the source tree and uses the description helpers unchanged.

## Data blocks

### Where the per-draw data lives: `MeshDataPlacement`

The model matrix, the normal matrix and the base colour of one draw go to the shader in one of three ways. The
application chooses, with no default (the value 0 is invalid): `MeshPipelineRequest::placement`,
`MeshDrawParams::placement`, and the placement argument of `meshVertexShaderFor`,
`meshFrameDescriptorSetLayoutDescription`, `meshPushConstantRanges`, `meshFreePushConstantSpace` and
`meshPipelineLayoutDescription`. Each placement has its own vertex shader variants (the fragment shaders do not
depend on it), its own descriptor set layout and its own push-constant range.

**`uniform` is the standard choice.** Terreate's helpers pass per-draw data through a uniform buffer and leave the
push constants to the application; `examples/mesh` uses it. `push_full` and `push_compact` are the alternatives
for an application that prefers push constants (no per-draw buffer to write, no dynamic offset to bind).

| `MeshDataPlacement` | Per-draw data | Push constants it uses | Free for the application | Cost |
| --- | --- | --- | --- | --- |
| `uniform` | `MeshDrawUniforms` (the same 128 bytes as `push_full`, std140: model 0, normal columns 64, base colour 112) in a uniform buffer at set 0, binding 1, bound with a DYNAMIC offset | none | the whole range | one aligned slot per draw in a host-written buffer, one descriptor bind with a dynamic offset per draw |
| `push_full` | `MeshPushConstants`: model (offset 0), normal matrix as three `vec4` columns with `w = 0` (64), base colour (112): 128 bytes | bytes 0 to 128, vertex and fragment stages | nothing | the cheapest per draw; the normal matrix is computed on the CPU (`rendering::normalMatrix`), so a singular model is refused |
| `push_compact` | `MeshCompactPushConstants`: model (0), base colour (64): 80 bytes | bytes 0 to 80, vertex stage | bytes 80 to `maxPushConstantsSize`: 48 of the guaranteed 128 | the vertex shader computes `transpose(inverse(mat3(model)))` for EVERY VERTEX of a lambert draw (the unlit presets do not compute it), a measurable cost on meshes with many vertices; the result can differ from the CPU normal matrix in the last bits, and a singular model gives a non-finite normal instead of an error (`meshCompactPushConstants` checks finiteness only) |

`push_full` is exactly the 128 bytes every device guarantees as `maxPushConstantsSize`: with it a pipeline layout
leaves no push-constant space for the application's own ranges. Choose `push_compact` or `uniform` when the
application has push constants of its own. Data that varies per instance belongs in a second vertex binding (see
"Instanced draws"), not in more push constants.

**The application's own ranges.** `meshFreePushConstantSpace(placement, max_push_constants_size)` gives the free bytes
(`{128, 0}`, `{80, 48}`, `{0, 128}` for a device with the guaranteed 128; pass the device's
`maxPushConstantsSize` to see more), and `meshPipelineLayoutDescription(placement, application_ranges,
max_push_constants_size)` returns the helper's range followed by yours after checking them: a non-empty stage mask,
a size above 0, offset and size multiples of 4, `offset + size <= max_push_constants_size`, no byte shared with the
helper's range (whatever the stages), and no stage in common with the helper's range or another application range
(Vulkan allows one push-constant range per stage: for `push_compact`, whose range has the vertex stage, yours may name
the fragment stage but not the vertex stage; `push_full` takes none at all, it uses both stages). Anything
else is `MeshDrawError::invalid_push_range`. `recordMeshDraw` accepts a layout that contains the helper's range (and
any other ranges); it records only the helper's push constants, so the application records its own with
`graphics::recordPushConstants` before or after the draw (the draw leaves the push-constant state of other ranges
untouched).

**The per-draw uniform buffer (`uniform`).** A draw's block is read from the offset `draw_uniform_offset` of the
buffer written to binding 1. Every offset must be a multiple of the device's `minUniformBufferOffsetAlignment`, so
a slot is the block (`mesh_draw_uniform_bytes`, 128) rounded up to that alignment:
`meshDrawUniformSlotBytes(minUniformBufferOffsetAlignment)` (an alignment of 0 or one that is not a power of two is
refused), the buffer is `meshDrawUniformBufferDescription(slot_count, slot_bytes)`, draw `i` uses the offset
`i * slot_bytes`, and `packMeshDrawUniformSlot` (into any memory) or `writeMeshDrawUniforms` (into the mapped buffer,
then flushed) writes a slot. `meshPushConstants` builds the block (`MeshDrawUniforms` is `MeshPushConstants`). One
per-draw buffer per frame in flight, like the frame buffer: the GPU must not be reading what you rewrite.
`updateMeshDrawDescriptor` writes binding 1 (the range is one block; the dynamic offset moves it), next to
`updateMeshFrameDescriptor` for binding 0 of the same set. The alignment of the dynamic offset is checked by Graphics:
`recordBindDescriptorSets` refuses an offset that is not a multiple of the device's `minUniformBufferOffsetAlignment`
(`PipelineCommandError::dynamic_offset_misaligned`, `validateDynamicOffsets` in `pipeline_commands.cpp`), and
`recordMeshDraw` returns that error unchanged (the pipeline bind before it stays recorded, as for any recorder error: do
not submit). `validateMeshDraw` has no device limits, so it checks only that the slot lies inside the buffer and is a
multiple of 16; `meshDrawUniformSlotBytes` gives offsets that satisfy the device limit by construction.
`writeMeshDrawUniforms` flushes the slot through `Buffer::flush`, which calls `vmaFlushAllocation`; VMA rounds the
range to `nonCoherentAtomSize` itself (and does nothing on coherent memory), so slots need no atom alignment, and a
rounded range that reaches a neighbouring slot only flushes bytes the host already wrote.

`recordMeshDraw` checks that the layout fits the placement of the params (`layout_mismatch`: the helper's range for
the push placements, binding 1 as a dynamic uniform buffer for `uniform`, and no binding 1 for the push placements). It
cannot see which shaders a pipeline was made with: building the shader modules and the pipeline for the placement
that the layout and the params name is the application's.

### `push_full` blocks

`MeshPushConstants` (vertex and fragment stages, offset 0): the model matrix (`mat4`, column-major, offset 0), the normal
matrix as three `vec4` columns with `w = 0` (offset 64: `rendering::normalMatrix(model)`, the inverse transpose of the
3x3, so a non-uniform scale is handled; it is not normalised), and the base colour (`vec4`, linear RGBA with straight
alpha, offset 112). `meshPushConstants(Mat4 or Transform, base_color)` fills it; a `Transform` is validated first. A
singular model has no normal matrix and is refused with Rendering's `singular_matrix`, also for the unlit preset.

### Per frame: a std140 uniform buffer, 112 bytes

`MeshFrameUniforms` (set 0, binding 0, stages vertex and fragment): `view_projection` (`mat4`, offset 0, `P * V` of
`rendering::viewProjection(view)`), `light_direction` (`vec4`, offset 64: xyz is the direction the light TRAVELS, the
value of `DirectionalLight::direction`, `w = 0`), `light_color` (`vec4`, offset 80: rgb colour, `w` the intensity) and
`ambient` (`vec4`, offset 96: rgb, `w = 0`). `static_assert`s pin the size and every offset to this std140 layout, the
SPIR-V test checks the same offsets in the compiled blocks, and `meshLambertColor` is the formula of the lambert shader
on the CPU, in the same order of float operations, so a test or a custom shader can be compared with it.
`meshFrameUniforms(view, light, ambient)` validates the light (`rendering::validate`), the matrices and the ambient
colour (finite, not negative) and returns Rendering's errors unchanged.

`writeMeshFrameUniforms` copies the block through the buffer's host mapping and flushes it; a buffer the application
mapped is used as it is and stays mapped, otherwise it is mapped and unmapped for the call. One uniform buffer per frame
in flight keeps a write from racing a draw that is still running.

## Blend and depth presets

| `MeshBlend` | Blend state | Depth (when the request has a depth format) |
| --- | --- | --- |
| `opaque` | off, write mask RGBA | test on, write on |
| `alpha_blended` | straight alpha: colour `SRC_ALPHA`, `ONE_MINUS_SRC_ALPHA`, `ADD`; alpha `ONE`, `ONE_MINUS_SRC_ALPHA`, `ADD` | test on, write **off** |

A see-through surface is hidden by opaque ones but does not hide what is behind it. The result depends on the draw
order, which stays the application's: draw the opaque meshes first, then the alpha-blended ones sorted far to near.
`MeshPipelineRequest::reversed_z` (the `ProjectionOptions` of the View) selects `eGreater` instead of `eLess`;
`cull_mode` defaults to back faces with counter-clockwise front faces, as the procedural shapes and glTF wind their
triangles (the Vulkan `y` flip is in the projections of Rendering, so the winding is not inverted). Both are plain
members of the returned description.

## Instanced draws (#287 part 2)

ONE draw of many copies of a mesh, each with its own model matrix and base colour. Per-draw data that varies per
instance does not go through `MeshDataPlacement`; it travels in a SECOND VERTEX BINDING with per-instance input rate.
The per-frame data (view-projection, light, ambient) is the frame uniform block exactly as before, so
`meshFrameUniforms`, `meshFrameBufferDescription`, `updateMeshFrameDescriptor` and `writeMeshFrameUniforms` are used
unchanged. The vertex shader of an instanced draw reads no push constants and no per-draw block, so the whole
push-constant range is free for the application.

| Step | Call |
| --- | --- |
| Choose where the per-instance data comes from (REQUIRED, no default, 0 invalid) | `MeshInstanceSource::vertex_buffer` (the only value today) |
| Shader modules | `meshInstancedVertexShaderFor(shading, vertex_color, source)` and `meshFragmentShaderFor(shading)` |
| Layouts | `meshInstancedFrameDescriptorSetLayoutDescription(source)` (binding 0 only) and `meshInstancedPipelineLayoutDescription(source, own_ranges, device_limit)` (no range of the helper's) |
| Pipeline | `meshInstancedPipelineDescription(mesh, MeshInstancedPipelineRequest)` then `graphics::createGraphicsPipeline` |
| Instance buffer | `meshInstanceBufferDescription(source, capacity)` then `graphics::createBuffer`; `meshInstance(Transform or Mat4, colour)` and `writeMeshInstances(buffer, first, instances)` (or `packMeshInstances` into any memory) |
| Draw | `recordMeshInstancedDraw(device, command, scope, MeshInstancedDrawParams)` |

An instanced pipeline is a SEPARATE pipeline (the choice is a separate request, `MeshInstancedPipelineRequest`, rather
than a flag of `MeshPipelineRequest`): its vertex shader blob, vertex input and layouts differ, and the request has no
`placement` to state, since an instanced draw has none. A non-instanced pipeline cannot draw instances and the other way
round; `validateMeshInstancedDraw` says so with `pipeline_vertex_input_mismatch` or `layout_mismatch`.

**The instance stream.** `MeshInstance` is 80 bytes: the model matrix (column-major, offset 0) and the base colour (linear
RGBA, straight alpha, offset 64). The vertex input is binding `instance_binding` (default 1; it must differ from the
mesh's binding, which is 0 for the default asset plan), stride 80, per-INSTANCE rate, with five `R32G32B32A32_SFLOAT`
attributes:

| Location | Member | Offset |
| --- | --- | --- |
| 5, 6, 7, 8 | the four columns of `model` | 0, 16, 32, 48 |
| 9 | `base_color` | 64 |

The mesh's own attributes use 0 to 4 for the default bindings (position 0, normal 1, texcoord 2, colour 3, tangent 4);
a mesh with an attribute at a location from 5 to 9 is refused (`invalid_mesh_info`). `meshInstanceVertexLayout(source,
binding)` returns the stream as a `graphics::VertexLayout` for an application that builds its own pipeline (combine it
with the mesh's layout, like the glyph helper's per-instance binding).

**The normal matrix is computed in the vertex shader**, per vertex, as `transpose(inverse(mat3(model)))` (what
`MeshDataPlacement::push_compact` does), not stored per instance. Reason: it keeps the stream at 80 instead of 128 bytes
per instance, which is what a large instance count pays for in memory bandwidth, and it makes `meshInstance` check
finiteness only. The costs are those of `push_compact`: a 3x3 inverse per vertex for a lambert draw (the unlit presets do
not compute it), a result that can differ from `rendering::normalMatrix` in the last bits, and a singular model that gives
a non-finite normal instead of an error. An application that wants the CPU normal matrix per instance writes its own
shader and layout (the instance description is plain data).

**The draw.** `MeshInstancedDrawParams` has the mesh, its buffers and the pipeline, layout and frame set as `MeshDrawParams`
does, and `source`, `instance_buffer`, `instance_offset` (byte offset of ELEMENT 0, a multiple of 4), `instance_binding`,
`first_instance` and `instance_count` (at least 1: an empty draw is refused, `invalid_request`).
`recordMeshInstancedDraw` records, in order and nothing else, `recordBindPipeline`, `recordBindDescriptorSets` (set 0, no
dynamic offset), `recordBindVertexBuffers` for the mesh's binding and for the instance binding, then for an indexed mesh
`recordBindIndexBuffer` and `recordDrawIndexed` (all indices, `instance_count` instances, `first_instance`) or `recordDraw`.
`first_instance` is an ELEMENT index (Vulkan's `firstInstance`): the draw reads the elements `first_instance` to
`first_instance + instance_count - 1` counted from `instance_offset`, so the buffer must hold all of them, the ones before
`first_instance` included. `validateMeshInstancedDraw` (no device) checks, before anything is recorded: every pointer
(`null_resource`), `source` and `instance_count` (`invalid_request`), the mesh and its buffers as `validateMeshDraw` does,
the instance buffer's `eVertexBuffer` usage (`buffer_usage`), the offset's alignment and
`instance_offset + (first_instance + instance_count) * 80 <= size` without overflow (`buffer_range_out_of_bounds`), that
the instance binding differs from the mesh's (`invalid_request`), that the pipeline's effective vertex input is the mesh's
binding and attributes followed by the instance stream of the same binding and its topology the mesh's
(`pipeline_vertex_input_mismatch`: stride, rate, formats and locations), and that the layout has set 0 binding 0 as the
frame uniform buffer and no binding 1 (`layout_mismatch`; the layout of the `uniform` placement does not fit, the layout of
a push placement does, and the application's own push-constant ranges are fine).

**What the application still owns.** Which meshes share an instanced draw, the instance buffer's lifetime and
synchronisation (one buffer per frame in flight when the instances change every frame, as `examples/mesh` does for its
grid), and the draw order. There is NO batching API: grouping the draws of one mesh and one pipeline into one instance
buffer and one `recordMeshInstancedDraw` is the application's job; a draw of different meshes is several calls.
Indirect-draw batching (several meshes from one draw-indirect buffer) belongs to #357 and is out of #287.

**Draw order.** The application decides it. For see-through draws the helpers of Rendering compute the key and sort an
index array (`rendering::viewDepth`, `rendering::sortByDepth`, see [Rendering](rendering.md), "Draw order"): draw the opaque
items first (an instanced draw of opaque boxes is one of them), then the `alpha_blended` ones far to near. An instanced
draw of see-through copies has ONE position in that order: the copies inside it are drawn in instance order, so a
see-through instanced draw is right only when its copies do not overlap or when the application sorts the instance array
itself (the same `sortByDepth` over an index array into its instances).

### Future: storage-buffer instances

The owner of the library intends to move instance data from vertex attributes to a storage buffer indexed by
`gl_InstanceIndex`. The API is built so that this is an ADDITION:

- `MeshInstanceSource` is a required argument of every instanced entry point (shader selection, layouts, pipeline request,
  buffer description, draw params), so a second value changes no existing call. The value 2 is reserved for
  `storage_buffer`; it is not an enumerator yet, so a `switch` over the enum is exhaustive today and every function
  already refuses an unknown value with `invalid_request` (a test pins that 2 is refused).
- `MeshInstance` is 80 bytes of `{ mat4 model; vec4 base_color; }`, 16-byte aligned with no padding, which is also a
  std430 (and std140) array element: `packMeshInstances` and `writeMeshInstances` write bytes and do not know how the
  shader reads them. The vertex attribute layout (`meshInstanceVertexLayout`, locations 5 to 9) is a separate description,
  not part of the struct.
- `first_instance` and `instance_count` mean the same thing in both sources: with a storage buffer `gl_InstanceIndex`
  starts at `first_instance`, so a draw that uses `first_instance` today keeps its meaning.
- `meshInstanceBufferDescription(source, capacity)` takes the source because the usage differs (`eVertexBuffer` today,
  `eStorageBuffer` later).

What the new value would add (and what would not change): four more vertex blobs (`vertex_*_instanced_storage`, the
macro `MESH_INSTANCE_STORAGE` of `mesh.vert` changing only the `DRAW_*` macros to `instances[gl_InstanceIndex]`); a
storage-buffer binding in the descriptor set (set 0, binding 1, vertex stage), so
`meshInstancedFrameDescriptorSetLayoutDescription(storage_buffer)` returns two bindings, plus `updateMeshInstanceDescriptor`
(like `updateMeshDrawDescriptor`); a pipeline description WITHOUT the instance binding and attributes (the vertex input is
the mesh's alone); `MeshInstancedDrawParams` would use `instance_buffer` as the storage buffer (its `instance_binding`
and `instance_offset` unused or replaced by a descriptor range), and `validateMeshInstancedDraw` would check `eStorageBuffer`
usage and the layout's binding 1 instead of the instance stream. Not covered by that switch: the shaders must only read
what the descriptor range covers, so `first_instance + instance_count` elements must lie inside the bound range, the same
rule as today. Nothing of this is implemented.

## The PBR preset (#289 part 2)

`pbr_shaders.hpp` and `pbr_draw.hpp` add a third shader preset: the glTF metallic-roughness material lit by ONE
directional light and, as a required choice, image-based lighting or a constant ambient colour (see "Lighting modes"), drawn with the same explicit style as the two presets above (editable
descriptions, a pipeline the application creates, ONE validated recorder, no owner, no implicit upload). The CPU value
that describes the material is `rendering::Material` ([Rendering](rendering.md#materials-289-part-1)); this Integration
packs it into a uniform block (`packPbrMaterial`) and binds textures the application made. It includes no Asset header:
the textures arrive as Graphics objects (see "Textures from Asset" for the helpers that make them).

### What it does and what it leaves out

| Supported | Not shaded (the Asset-Rendering bridge reports them as ignored) |
| --- | --- |
| base colour, metallic, roughness, normal (with scale), occlusion (with strength), emissive (with `emissive_strength`) and their factors | `clearcoat`, `sheen`, `transmission`, `volume`, `ior`, `specular`, `iridescence`, `anisotropy`, `dispersion`, `diffuse_transmission` |
| `KHR_texture_transform` (offset, rotation, scale) on every slot, `KHR_materials_emissive_strength`, `KHR_materials_unlit` | more than one light, punctual lights other than the directional one, shadows |
| alpha modes `opaque`, `mask` (discard below the cutoff) and `blend` (the straight-alpha blend preset; sorting stays the application's job) | texture coordinate sets above 0 (the shader reads `TEXCOORD_0`; `packPbrMaterial` refuses a slot that names another set instead of sampling it wrongly) |
| `double_sided` (no culling and the normal of a back face is flipped), vertex colour (explicit, as for the other presets) | the `push_full` and `push_compact` placements and instancing (see below) |

**Placement.** The preset supports `MeshDataPlacement::uniform` ONLY: the vertex shaders read the per-draw block
(`MeshDrawUniforms`: model, normal matrix, a base-colour tint) from set 0, binding 1 with a dynamic offset, and the
push constants stay entirely the application's. `push_full`, `push_compact` and the value 0 are refused with
`PbrError::unsupported_placement` by `pbrPipelineDescription` and `validatePbrDraw`. Instancing is not offered for the
preset (no instanced vertex blob, no instance attributes): it does not fall out of the design for free, because the
shader reads the per-draw block from a uniform buffer.

### Lighting modes

The lighting mode is an explicit, REQUIRED choice with no default (`PbrLighting`, 0 is invalid): it is
`PbrVariant::lighting` (so it is in `PbrPipelineRequest::variant` and `pbrVariantOf(material, tangent, vertex_color,
lighting)`) and `PbrDrawParams::lighting`. Both modes have the one directional light.

| | `directional_ibl` | `directional_ambient` |
| --- | --- | --- |
| environment | the SH9 irradiance and the prefiltered specular cube plus the BRDF table (set 2) | none: no set 2, no environment buffer, no texture; the application never creates IBL resources |
| fragment blob | `PbrShader::fragment_pbr` | `PbrShader::fragment_pbr_ambient` (`pbrFragmentShader(lighting)`) |
| descriptor sets of the layout | 3: frame, material, environment | 2: frame, material (`pbrDescriptorSetLayoutDescriptions(lighting)`, `pbrDescriptorSetCount`) |
| `PbrDrawParams::ibl_set` | required | MUST be null |
| colour | `directional + ibl + ambient * diffuse_color * occlusion + emissive` | `directional + ambient * diffuse_color * occlusion + emissive` |

`directional_ambient` shades with the frame block's `ambient` colour (`MeshFrameUniforms::ambient`, which exists in both
modes: no field was added) and nothing else. In terms of the shading model below, with `l = -light_direction`:

```
directional = ((1 - F) diffuse_color / pi + D Vis F) * light_color * intensity * max(n.l, 0)      (zero when n.l <= 0)
color       = directional + ambient * diffuse_color * occlusion + emissive
```

- **Diffuse and ambient** use `diffuse_color = base.rgb (1 - metallic)`: the ambient colour is a constant radiance
  seen from every direction, applied as `ambient * diffuse_color` (no `1/pi`: it is the colour of the diffuse light, as in
  the IBL mode, where the same term is added). It is occluded by the occlusion texture; the direct light and the emission
  are not.
- **Specular** comes from the directional light only (GGX, height-correlated Smith, Schlick Fresnel, as for the direct
  light of the other mode). There is NO environment reflection and no split-sum term: the ambient colour does not reflect.
- **Metals.** A metal has `diffuse_color = 0`, so the ambient colour does nothing to it and only the light's specular lobe
  lights it: it looks black wherever that lobe is absent (the light behind the surface, `n.l <= 0`, or a rough metal away
  from the lobe's direction). That is the model, not a bug: there is nothing for a metal to reflect. A scene with metals
  that must not turn black needs `directional_ibl` (or a material with a lower metallic value).
- The direct term is identical in both modes, so a draw in `directional_ibl` with `IblData::intensity` 0 equals the same
  draw in `directional_ambient` (tested).

**One blob per mode, not a specialization constant.** The mode decides which resources the shader declares, and a
constant cannot remove a declaration: a variable present in the SPIR-V is statically used whatever the branch, so a
layout without set 2 would not match a shader that declares it. `pbr.frag` is therefore compiled twice, the second time
with `-DPBR_NO_IBL` (no set 2, no image-based code), and the `directional_ibl` blob is unchanged. The mode IS recorded in the
specialization description (id 4, `pbr_spec_lighting`), though no shader declares that constant (Vulkan ignores a map
entry for an id the shader lacks), so that `validatePbrDraw` can compare it with `PbrDrawParams::lighting`.


**The one-blob alternative was tried and does not work.** `pbr.frag` was changed to ONE module that declares set 2 and has a
specialization constant `LIGHTING` (id 4: 1 `directional_ibl`, 2 `directional_ambient`) guarding the image-based block with
`if (LIGHTING == 1u)`; the specialization entry set to 2 and a pipeline layout WITHOUT set 2 (two set layouts), drawn with two
sets bound (`pbr_draw` on the RTX 4080; the harness stopped after the first device, so llvmpipe was not reached). The
validation layer rejected it at `vkCreateGraphicsPipelines` for each of the three set-2 bindings: "SPIR-V
([VK_SHADER_STAGE_FRAGMENT_BIT]) uses descriptor [Set 2, Binding 1] but the binding was not declared in the
VkPipelineLayoutCreateInfo::pSetLayouts[2]" (VUID-VkGraphicsPipelineCreateInfo-layout-07988, "If a resource variable is declared
in a shader and layout is not VK_NULL_HANDLE, the corresponding descriptor set in layout must match the shader stage"), and at
`vkCmdDrawIndexed`: "The VkPipeline ... statically uses descriptor set 2, but all sets 0 to 2 are not compatible ... The set (2)
is out of bounds for the number of sets bound (2)" (VUID for sets a bound shader statically uses). So the layer counts a declared
resource as statically used whatever the specialization-constant branch, as the module is not specialized before this check.
The experiment was reverted; the two-blob design stays.
### Descriptor sets

Set 2 exists in the `directional_ibl` mode only; the table is the `directional_ibl` one, `directional_ambient` has sets 0
and 1 as listed.

| set | binding | type | stages | content |
| --- | --- | --- | --- | --- |
| 0 | 0 | uniform buffer | vertex, fragment | `PbrFrameUniforms`, 128 bytes: `MeshFrameUniforms` (view-projection, light, ambient) and the camera position |
| 0 | 1 | dynamic uniform buffer | vertex | `MeshDrawUniforms` (128 bytes per draw) |
| 1 | 0 | uniform buffer | fragment | `PbrMaterialUniforms`, 320 bytes |
| 1 | 1 to 5 | combined image sampler | fragment | base colour, metallic-roughness, normal, occlusion, emissive (`PbrSlot` order) |
| 2 | 0 | uniform buffer | fragment | `PbrIblUniforms`, 208 bytes |
| 2 | 1 | combined image sampler | fragment | the prefiltered specular cube (an `eCube` view over every mip) |
| 2 | 2 | combined image sampler | fragment | the BRDF lookup table |

**Edited layouts.** `validatePbrDraw` requires every binding of the three descriptions to be in the layout with the same type and count and at least the same stages; extra bindings and wider stages are accepted (a custom shader may add some). It cannot see whether `layout` is the layout the pipeline was created with.

**The normal map and its transform.** The tangent frame is built from the untransformed `TEXCOORD_0`; a texture transform on the normal slot moves the sampling position only and does not rotate the frame.

Set 0 is the layout of the `uniform` placement of the other presets, unchanged: only the frame buffer is larger because
the specular term needs the eye (`pbrFrameBufferDescription`; the buffer of a `MeshFrameUniforms` is too small for the
block). The material set is one per material, the environment set one per environment, the frame set one per frame in
flight. Everything is data the application edits: `pbrMaterialDescriptorSetLayoutDescription()` and the others return
plain `graphics::DescriptorSetLayoutDescription` values, `pbrPipelineLayoutDescription` has NO push-constant range of
its own, and a custom shader may add bindings or sets and keep using the blocks and the writes. The shader data goes in
uniform blocks (the repository's rule); there are no push constants.

### The blocks (std140)

`PbrMaterialUniforms` (set 1, binding 0), 320 bytes; the offsets are `static_assert`ed and the GPU test reads them back
through the shader:

| offset | member | content |
| --- | --- | --- |
| 0 | `vec4 base_color_factor` | `Material::base_color_factor` |
| 16 | `vec4 emissive` | `emissive_factor * emissive_strength` (rgb, so it can exceed 1) |
| 32 | `vec4 factors` | metallic, roughness, normal scale, occlusion strength |
| 48 | `vec4 alpha` | x: `alpha_cutoff` |
| 64 | `uvec4 modes` | alpha mode (1, 2, 3), `double_sided`, `unlit`: information for a custom shader; the preset reads the specialization constants |
| 80 + 48 i | `Slot slots[5]` | `uvec4 info` (x: has a texture, y: texcoord set), `vec4 row0`, `vec4 row1` |

A slot's texture transform is the 2x3 matrix `M = T(offset) R(rotation) S(scale)` of `KHR_texture_transform` (the
rotation is counter-clockwise about the origin, as `rendering::TextureTransform` defines it): `row0 = (cos r * sx, -sin r
* sy, tx)`, `row1 = (sin r * sx, cos r * sy, ty)`, and the shader samples at `(row0 . (u, v, 1), row1 . (u, v, 1))`. The
"has a texture" flags are in this block and not in specialization constants on purpose: a material that has or lacks a
texture needs no other pipeline (the default texture a slot without one is bound to is correct to sample anyway, and the
flag lets the shader skip the fetch and the tangent frame), so the number of pipelines is the number of `PbrVariant`s,
not 2^5 times that.

`PbrIblUniforms` (set 2, binding 0), 208 bytes: `vec4 sh[9]` at 0 (the cosine-convolved irradiance `E(n)`, the layout of
`asset_graphics::GpuSh9`), the three rows of `IblData::rotation` at 144, 160, 176 (`d_env = R * d_world`), and at 192
`vec4 params`: x the intensity, y the number of specular mips. `PbrFrameUniforms` is `MeshFrameUniforms` (0 to 112) and
`vec4 camera_position` at 112.

### Specialization constants and variants

Two fragment blobs (one per lighting mode, see "Lighting modes") and four vertex blobs (the colour at location 3 and the tangent at location 4 each switch an input
declaration, and a vertex input the pipeline does not provide has no defined value, which a specialization constant cannot
fix: this is the one place where the preset has more than one blob per stage). The fragment shader's variants are
specialization constants, set in `GraphicsPipelineDescription::fragment_specialization` by `pbrSpecialization` (editable
data):

| id | name | meaning |
| --- | --- | --- |
| 0 | `ALPHA_MODE` | 1 opaque (alpha written as 1), 2 mask (discard below the cutoff, alpha 1), 3 blend (alpha written as it is) |
| 1 | `DOUBLE_SIDED` | flip the normal and the tangent frame of a back face (the pipeline description also removes culling) |
| 2 | `UNLIT` | write base colour times vertex colour, no lighting, no emission |
| 3 | `HAS_TANGENT` | the normal map's tangent frame comes from the vertex tangent; otherwise from screen-space derivatives |
| 4 | (not declared) | the lighting mode (`PbrLighting`, 1 or 2): read by `validatePbrDraw` only |

`PbrVariant` (`pbrVariantOf(material, tangent, vertex_color, lighting)`) is the first four plus the vertex colour and the lighting mode. **Unlit** is an
in-shader branch on a constant, not the existing unlit preset: an unlit glTF material still samples its base colour
texture, which the unlit preset does not. A pipeline is needed per distinct variant, vertex layout and attachment
format; whether a material fits the pipeline's variant is the application's to keep (`recordPbrDraw` cannot see it).
The generated SPIR-V is SPIR-V 1.5 (`glslangValidator --target-env vulkan1.2`) for the fragment shader: with `vulkan1.3`
glslang turns `discard` into `OpDemoteToHelperInvocation`, which needs a device feature, and the alpha mask must not ask the
application to enable one. The vertex blobs stay at 1.3. `pbr.vert`/`pbr.frag` are in the same script and drift check
as the other presets: `shaders/make_mesh_spirv.sh` writes `src/pbr_spirv.cpp` too and
`integration.rendering_graphics.mesh_shader_drift` compares the GLSL hashes of both files.

### The shading model

All colours are linear. With `base` = factor x texture x vertex colour x the per-draw tint, `metallic` m and perceptual
`roughness` r (each factor times its texture channel: roughness from green, metallic from blue; r is clamped to 0.045..1),
`alpha_g = r^2`, `a2 = alpha_g^2`, `F0 = mix(0.04, base.rgb, m)` and `diffuse_color = base.rgb (1 - m)`:

- **Specular BRDF** (one directional light): GGX distribution `D = a2 / (pi ((n.h)^2 (a2 - 1) + 1)^2)`, Smith joint
  masking-shadowing for GGX in its height-correlated form divided by `4 (n.l)(n.v)`, `Vis = 0.5 / (n.l sqrt((n.v)^2 (1 -
  a2) + a2) + n.v sqrt((n.l)^2 (1 - a2) + a2))`, and Schlick's Fresnel `F = F0 + (1 - F0)(1 - v.h)^5`.
- **Diffuse**: Lambert, `diffuse_color / pi`, times `(1 - F)` so the two terms do not add up to more than the light.
- **The light**: `L_o = (diffuse + D Vis F) * light_color * intensity * max(n.l, 0)`. Unlike the lambert preset this is a
  physical BRDF: `intensity` is an illuminance (lux) and the `1/pi` is in the diffuse term.
- **IBL** (the split sum of [Image-based lighting on the GPU](asset_graphics_ibl.md)): `w = F0 A + B` with `(A, B)` from
  the BRDF table sampled at `(n.v, r)`; the diffuse term is `(1 - w) diffuse_color / pi E(R n)` with `E` the SH9
  irradiance (negative values clamped to 0), the specular term is `w` times the prefiltered cube sampled at
  `R reflect(-v, n)` with LOD `r (mip_count - 1)`; both are multiplied by `IblData::intensity` and by the occlusion
  `1 + strength (o - 1)` (`o` the texture's red channel).
- **Ambient and emission**: the frame's constant ambient colour lights `diffuse_color` (also occluded), and the emission
  `emissive_factor * strength * texture` is added unlit. The occlusion does not touch the direct light or the emission,
  as in glTF.
- **Normal map**: the tangent-space normal `2 t - 1` with xy times `normal_scale`, in the frame `(T, B, N)` where `B`
  points towards DECREASING v (green is up in the image; the asset primitives' tangents follow this). The tangent frame is
  the vertex tangent with its sign, or, without a tangent, derived from the screen-space derivatives of the position and
  the texture coordinate (solved for dp/du and dp/dv, so it holds with Vulkan's y-down window axes).
  **Mirrored nodes** (a model matrix whose 3x3 has a NEGATIVE determinant, e.g. scale -1 on one axis): `N` follows the normal
  matrix (the inverse transpose), `T` the model matrix, and a reflection turns `cross(N, T)` into the opposite of the
  cross product of the transformed vectors, so the bitangent sign must change with it. `pbr.vert` therefore passes
  `w * sign(det(mat3(model)))` (the sign of the scalar triple product of the columns, computed per vertex: no extra
  uniform, no API change) and the fragment shader uses it as before. The derivative frame needs nothing: it is built from
  the world-space positions, which are already mirrored. The pipeline of a mirrored draw has the opposite front face
  (glTF reverses the winding); the application owns that choice (the glTF viewer does it, `examples/gltf`), and
  `gl_FrontFacing`, hence the double sided flip, follows it. Tested: the same quad and normal map drawn plain and
  reflected in a plane (model, camera, light and front face) gives the flipped picture, with a tangent and from derivatives.

The CPU reimplementation of this model in `integration.rendering_graphics.pbr_draw` is the executable form of the
formulas.

### Future: multiple texcoord sets

The preset reads `TEXCOORD_0` only today (location 2, one `vec2` varying), and `packPbrMaterial` refuses a slot that names another set (`PbrPackOptions::texcoord_set_count`, default 1) instead of sampling it with the wrong coordinates. Multi-set support is wanted later and is an addition, not a change: the material block already carries the set index per slot (`PbrSlotUniforms::info.y`), so it needs a second texcoord attribute (a new location, a new vertex blob variant or a second input), a second varying, and in `pbr.frag` a select of the coordinate per slot by that index (the tangent frame and the derivative path stay on the set of the normal slot), with `texcoord_set_count` raised by the caller that provides them. No existing value, offset or binding changes.

### Textures from Asset

The Asset-Graphics Integration has the helpers that make the Graphics objects the preset binds
(`<terreate/integration/asset_graphics/texture_upload.hpp>`, see [Asset-Graphics](asset_graphics.md)): `TextureRole`,
`withTextureRole` (the ROLE wins over `ImageData::interpretation`: an sRGB-decoded PNG used as a metallic-roughness texture
becomes a UNORM image), `textureFormat` and `samplerDescription(asset::SamplerData)`. Walking a `ModelData` (materials,
textures, images, samplers) to build `rendering::Material`s, textures and descriptor sets is NOT a library function (the world matrices are: `worldPlacements`, [Asset-Rendering](asset_rendering.md)):
`examples/pbr` shows the assembly for values and `examples/gltf` for a whole glTF model (decoded, planned, drawn), and `resolvePbrTextures` maps a material's slot indices through the application's
texture table (and fills the empty slots with the defaults).

**Default textures.** A slot without a texture is bound to a 1x1 default so the set stays complete: white for the base
colour, metallic-roughness and occlusion, the flat normal `(0.5, 0.5, 1)` (`(128, 128, 255)` in 8 bits) and black for
the emissive. `createPbrDefaultTextures` creates the images, views and one sampler (no data);
`preparePbrDefaultTextureUpload` fills a staging buffer; `recordPbrDefaultTextureUpload` records the barriers and the
copy into the application's command buffer, which the application submits and whose staging it retires: nothing is
uploaded implicitly. The texels are inspectable (`pbrDefaultTexel`) and any binding can be replaced.

### Drawing

`recordPbrDraw(device, command, scope, PbrDrawParams)` records `graphics::recordBindPipeline`, ONE
`recordBindDescriptorSets` for sets 0, 1 and (`directional_ibl` only) 2 (with the dynamic offset of the per-draw slot), the vertex buffer, and the
indexed or plain draw: no push constants, no rendering scope, no barrier, no submit. `validatePbrDraw` first (no device):
the placement, the lighting mode (`PbrError::invalid_request` for 0), null sets, an `ibl_set` given with `directional_ambient`
or missing with `directional_ibl` (`PbrError::lighting_mismatch`), everything `validateMeshDraw` checks for set 0 and the mesh, the
layout's sets 1 and 2 (`PbrError::layout_mismatch`; a `directional_ambient` layout must have exactly two sets), that the pipeline's fragment stage carries the
preset's specialization constants (`PbrError::pipeline_mismatch`) and that the mode recorded in them is the draw's
(`PbrError::lighting_mismatch`). It cannot see which module the pipeline was created with. Graphics' own `recordBindDescriptorSets` additionally refuses a set that was not
allocated from the layout at its number.

### Tests

`integration.rendering_graphics.pbr_shaders` (CPU: blobs, golden hashes, blocks byte by byte, specialization data, the
descriptions and their errors), `integration.rendering_graphics.pbr_draw` (GPU: the shader against the CPU reimplementation
at the middle pixel of a flat quad under a UNIFORM environment, which makes the IBL analytic: a dielectric and a metal under
one light, roughness 0 and 1 with the environment alone, a normal map from a vertex tangent and from derivatives, the same normal map on a mirrored (negative determinant) model against the flipped plain picture, emissive,
occlusion, alpha mask and blend, the texture-transform offset and scale, a double-sided quad seen from behind and its
single-sided culled twin; the IBL ORIENTATION with a non-uniform sky: the diffuse term facing each of +X, -X, +Y, -Y, +Z and -Z against `asset::evaluateSh9` (which is itself compared with a numeric integral of the analytic sky), surfaces facing five diagonals (the SH terms xy, yz, xz), a smooth metal reflecting each axis and one seen obliquely (R is not the normal, and the lookup is far from a face centre), a rough metal at four roughness levels against a CPU trilinear lookup of the prefiltered cube at `roughness * (mip_count - 1)` (the LOD is fixed to about a level: half a level changes the value by less than the 6% tolerance; the CPU lookup clamps inside a face while the hardware filters across faces, so the 2 x 2 and 1 x 1 levels towards a cube corner are compared loosely), and a quarter-turn `IblData::rotation`; and the validation errors with real objects), the `directional_ambient` mode (the same quad and CPU twin with the environment switched off: a dielectric and a metal under an oblique light, the light behind the surface (the dielectric is its ambient colour times the base colour, the metal is black), a closed form with the light along the view at roughness 0, 0.5 and 1 (half vector = normal), the normal map from a tangent and from derivatives, emissive, occlusion of the ambient light, equality with the IBL mode at intensity 0, and the mode/set/layout/pipeline mismatches), `example.pbr_scene` (the sphere grid drawn offscreen).
The GPU tests run on every usable device, with the validation layer required and silent, and report SKIP, never PASS,
without one.

## Ownership, lifetime and threading

The recorder borrows every pointer in `MeshDrawParams` for the call only; the resources must outlive the GPU work. It
holds no state between calls (the `GraphicsBindingState` it uses lives for the call) and leaves the pipeline, set, push
constants and buffers bound; several meshes in a row are several calls that each bind what they need. The functions of
this Integration have no thread affinity: building a description or a block is pure, and recording is externally
synchronized with every other use of the command buffer and its pool, like the Graphics recorders it calls.

## Errors

`MeshDrawError` (category `terreate.integration.rendering_graphics.mesh_draw`): `invalid_request`, `invalid_mesh_info`,
`unsupported_topology`, `missing_attribute`, `null_resource`, `buffer_usage`, `buffer_range_out_of_bounds`,
`index_buffer_mismatch`, `pipeline_vertex_input_mismatch`, `layout_mismatch`, `invalid_push_range`. The instanced entry points use the same codes (`invalid_request` for a source that is not an enumerator, an instance count of 0 or an instance binding equal to the mesh's; `buffer_usage` and `buffer_range_out_of_bounds` for the instance buffer). The packing functions
return `rendering::RenderingError` values unchanged; the Graphics recorders, `createShaderModule`, `updateDescriptorSet`
and `Buffer::map`/`flush` return their own errors unchanged.

## Native escape

Every description is plain data and every function a thin sequence of public calls: edit the pipeline description
(another cull mode or compare op, specialization constants), replace a shader module with your own
(the descriptor and push-constant layout is the documented one), build the layouts by hand, or record the draw with
the Graphics or native Vulkan calls and use only `meshPushConstants` and `meshFrameUniforms` for the numbers.
`recordMeshDraw` refuses a pipeline layout that is not the helper's for the placement (set 0 with the uniform buffer at binding 0 and the
helper's push-constant range, plus binding 1 for `uniform`; ranges of your own are fine): a draw with another layout uses the Graphics recorders directly.

## Tests

`integration.rendering_graphics.mesh_shaders` (CPU: blobs, packing byte by byte, the lambert formula, the descriptions
and their errors), `integration.rendering_graphics.mesh_shader_drift`, `integration.rendering_graphics.mesh_draw` (GPU:
the modules and pipelines (the instanced ones included) are accepted with the validation layer on, every `validateMeshInstancedDraw` error with real objects, the instance buffer round trip, the uniform buffer round trip, every
`validateMeshDraw` error with real objects) and `example.mesh_scene` (GPU: the scene of the example is drawn offscreen (also with a grid of twelve boxes in ONE instanced draw against the same boxes as twelve separate draws, identical pixels on the devices tried, tolerance 3/255 because the instanced normal matrix is computed on the GPU, and with three see-through panes listed out of depth order, whose pixel is the far-to-near blend that the per-frame sort computes and not the listed order)
into an `R8G8B8A8_UNORM` image with a depth buffer on every usable device and read back; the unlit colour, the shade of
every visible face of a turning lit box, a lit ground, the depth test, the alpha blend and the vertex colours are
compared with numbers computed on the CPU from the same View; the same scene is drawn in all three placements: `push_full` and `uniform` give identical pixels, `push_compact` agrees within 3/255 (0 on the devices tried), and with an application push-constant range next to the helper's the picture is unchanged. No shader reads the application's range in that test: it shows that the layout, the pipeline and the recorder accept it with the validation layer on, not that a shader can read it; `integration.rendering_graphics.mesh_draw` checks the layout validation of each placement with real objects). The GPU tests report SKIP, never PASS, on a machine
without a usable device. The window path (`example.mesh`) needs a window system and reports SKIP without one.

## What is not covered

Batching (grouping draws into instanced draws is the application's job), a storage-buffer instance source (designed for, see "Future: storage-buffer instances", not implemented), a per-instance CPU normal matrix, per-instance material data beyond the base colour, sorting of the copies inside one instanced draw, indirect draws (#357) and bindless (Graphics has neither),
the PBR preset beyond its documented scope (see "The PBR preset": the extensions it does not shade, texture coordinate sets above 0, other placements and instancing, punctual lights other than one directional light), more than one light, shadows, skinning and morph targets, a `MeshDrawInfo` with
more than one vertex binding, and point lists. (A mesh of 16-bit indices with an odd index count uploads since #567: the
index buffer is padded to a multiple of 4 bytes.)
