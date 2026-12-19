# API reference

The reference is generated from the public headers by Doxygen. Every component's public namespace has a page
below. For the contract behind each part (what holds, ownership, lifetimes, errors), read the matching
[architecture page](../architecture/index.md); the reference gives the signatures and the doc comments.

```{toctree}
:maxdepth: 1

core
asset
geometry
rendering
ui
platform
graphics
integration
asset_graphics
asset_rendering
asset_ui
platform_ui
rendering_graphics
asset_image_stb
asset_gltf_cgltf
asset_draco
asset_meshopt
asset_basisu
graphics_spirv_reflect
graphics_shaderc
asset_freetype
asset_harfbuzz
asset_icu
```

## Components

| Component | CMake target | Namespace | Page |
| --- | --- | --- | --- |
| Core | `Terreate::Core` | `terreate` | [Core](core.md) |
| Asset | `Terreate::Asset` | `terreate::asset` | [Asset](asset.md) |
| Geometry | `Terreate::Geometry` | `terreate::geometry` | [Geometry](geometry.md) |
| Rendering | `Terreate::Rendering` | `terreate::rendering` | [Rendering](rendering.md) |
| Ui | `Terreate::Ui` | `terreate::ui` | [Ui](ui.md) |
| Platform | `Terreate::Platform` | `terreate::platform` | [Platform](platform.md) |
| Graphics | `Terreate::Graphics` | `terreate::graphics` | [Graphics](graphics.md) |
| Platform-Graphics Integration | `Terreate::IntegrationPlatformGraphics` | `terreate::integration` | [Integration](integration.md) |
| Asset-Graphics Integration | `Terreate::IntegrationAssetGraphics` | `terreate::integration::asset_graphics` | [Asset-Graphics Integration](asset_graphics.md) |
| Asset-Rendering Integration | `Terreate::IntegrationAssetRendering` | `terreate::integration::asset_rendering` | [Asset-Rendering Integration](asset_rendering.md) |
| Asset-Ui Integration | `Terreate::IntegrationAssetUi` | `terreate::integration::asset_ui` | [Asset-Ui Integration](asset_ui.md) |
| Platform-Ui Integration | `Terreate::IntegrationPlatformUi` | `terreate::integration::platform_ui` | [Platform-Ui Integration](platform_ui.md) |
| Rendering-Graphics Integration | `Terreate::IntegrationRenderingGraphics` | `terreate::integration::rendering_graphics` | [Rendering-Graphics Integration](rendering_graphics.md) |
| stb_image Adapter | `Terreate::AdapterAssetImageStb` | `terreate::adapter::asset_image_stb` | [stb_image Adapter](asset_image_stb.md) |
| cgltf Adapter | `Terreate::AdapterAssetGltfCgltf` | `terreate::adapter::asset_gltf_cgltf` | [cgltf Adapter](asset_gltf_cgltf.md) |
| Draco Adapter | `Terreate::AdapterAssetDraco` | `terreate::adapter::asset_draco` | [Draco Adapter](asset_draco.md) |
| meshoptimizer Adapter | `Terreate::AdapterAssetMeshopt` | `terreate::adapter::asset_meshopt` | [meshoptimizer Adapter](asset_meshopt.md) |
| Basis Universal Adapter | `Terreate::AdapterAssetBasisu` | `terreate::adapter::asset_basisu` | [Basis Universal Adapter](asset_basisu.md) |
| SPIR-V reflection Adapter | `Terreate::AdapterGraphicsSpirvReflect` | `terreate::adapter::graphics_spirv_reflect` | [SPIR-V reflection Adapter](graphics_spirv_reflect.md) |
| shaderc Adapter | `Terreate::AdapterGraphicsShaderc` | `terreate::adapter::graphics_shaderc` | [shaderc Adapter](graphics_shaderc.md) |
| FreeType Adapter | `Terreate::AdapterAssetFreetype` | `terreate::adapter::asset_freetype` | [FreeType Adapter](asset_freetype.md) |
| HarfBuzz Adapter | `Terreate::AdapterAssetHarfbuzz` | `terreate::adapter::asset_harfbuzz` | [HarfBuzz Adapter](asset_harfbuzz.md) |
| ICU Adapter | `Terreate::AdapterAssetIcu` | `terreate::adapter::asset_icu` | [ICU Adapter](asset_icu.md) |

## Graphics headers by topic

Include only the headers you use: `#include <terreate/graphics/buffer.hpp>`.

| Topic | Headers | Contract |
| --- | --- | --- |
| Instance, devices | `instance.hpp`, `physical_device.hpp`, `device.hpp`, `format_properties.hpp`, `debug_utils.hpp` | [Physical device](../architecture/physical-device.md), [Logical device](../architecture/logical-device.md), [Debug utils](../architecture/debug_utils.md) |
| Memory and resources | `allocator.hpp`, `buffer.hpp`, `image.hpp`, `image_view.hpp`, `sampler.hpp` | [Allocator](../architecture/allocator.md), [Buffer](../architecture/buffer.md), [Image](../architecture/image.md) |
| Queries and measurement | `query_pool.hpp`, `memory_statistics.hpp`, `measurement.hpp` | [Queries](../architecture/queries.md) |
| Upload and readback | `upload_batch.hpp`, `readback_batch.hpp`, `transfer_commands.hpp`, `vertex_layout.hpp` | [Upload](../architecture/upload_batch.md), [Readback](../architecture/readback_batch.md), [Transfer commands](../architecture/transfer_commands.md) |
| Shaders and descriptors | `shader_module.hpp`, `spirv_binary.hpp`, `shader_compiler.hpp`, `shader_reflection.hpp`, `reflection_conversion.hpp`, `specialization.hpp`, `descriptor_set_layout.hpp`, `descriptor_pool.hpp`, `descriptor_set.hpp`, `descriptor_write.hpp` | [Shader module](../architecture/shader_module.md), [Shader compiler contract](../architecture/shader_compiler.md), [Shader reflection](../architecture/shader_reflection.md), [Descriptors](../architecture/descriptor_api.md) |
| Pipelines | `pipeline_layout.hpp`, `compute_pipeline.hpp`, `graphics_pipeline.hpp`, `pipeline_cache.hpp` | [Pipeline](../architecture/pipeline.md), [Graphics pipeline](../architecture/graphics_pipeline.md), [Pipeline cache](../architecture/pipeline_cache.md) |
| Recording | `command_pool.hpp`, `command_buffer.hpp`, `pipeline_commands.hpp`, `rendering_commands.hpp`, `barriers.hpp` | [Command lifecycle](../architecture/command_lifecycle.md), [Pipeline commands](../architecture/pipeline_commands.md), [Rendering commands](../architecture/rendering_commands.md) |
| Submission and lifetime | `submission.hpp`, `synchronization.hpp`, `completion.hpp`, `retirement.hpp` | [Submission](../architecture/gpu_submission.md), [Completion](../architecture/gpu_completion.md), [Retirement](../architecture/gpu_retirement.md) |
| Transient resource reuse | `transient_allocator.hpp` | [Transient resource pools](../architecture/transient_allocator.md) |
| Presentation | `surface.hpp`, `swapchain.hpp`, `swapchain_frame.hpp`, `swapchain_retirement.hpp`, `presentation.hpp` | [Surface](../architecture/surface.md), [Presentation](../architecture/presentation.md) |

## Complete Doxygen output

The class hierarchy, file list and source browser are published beside these pages (not part of the Sphinx
navigation), as the Doxygen site below. Locally they are built by `just project::docs` under
`.build/default/docs/doxygen/html`.

```{raw} html
<p><a href="../doxygen/index.html">Open the complete Doxygen output</a> (on the published site)</p>
```
