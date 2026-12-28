# The data behind tests/cmake/include_boundary.cmake (#227): the allowed dependency direction,
# the third-party headers that stay private, and the explicit exceptions to the private-header
# rule. This is the ONE place to edit when a component is added or a rule changes.
#
# The dependency table MIRRORS docs/architecture/index.md ("Components and categories" and its
# dependency-direction rules) and the `target_link_libraries` of each component's
# CMakeLists.txt. If you change one, change the others in the same commit.
#
# A component id is the path that follows `terreate/` in its public include directory:
#   core                         core/                              (Terreate::Core)
#   asset, geometry, rendering, ui, platform, graphics  modules/<id>/ (Modules)
#   adapter/<name>               adapters/<name with - for _>/      (Adapters)
#   integration/<name>           integrations/<name with - for _>/  (Integrations)
# A `/` in an id becomes `_` in the variable names below.

set(TERREATE_BOUNDARY_COMPONENTS
  core
  asset
  geometry
  rendering
  ui
  platform
  graphics
  adapter/asset_image_stb
  adapter/asset_gltf_cgltf
  adapter/asset_draco
  adapter/asset_meshopt
  adapter/asset_basisu
  adapter/asset_freetype
  adapter/asset_harfbuzz
  adapter/asset_icu
  adapter/graphics_spirv_reflect
  adapter/graphics_shaderc
  integration/platform_graphics
  integration/asset_graphics
  integration/asset_rendering
  integration/asset_ui
  integration/platform_ui
  integration/rendering_graphics)

# --- Allowed dependencies (a component may always include its own headers). -------------------
# Core never depends on a higher category. A Module depends on Core only: Asset (CPU-only) must
# not see Vulkan, GLFW or Graphics, Graphics must not see Asset or Platform ("Graphics is
# intentionally independent of Platform"), Platform must not see Graphics.
set(TERREATE_BOUNDARY_ALLOW_core "")
set(TERREATE_BOUNDARY_ALLOW_asset core)
# Geometry (CPU-only, #326) depends on Core only: it never sees Asset (Asset data reaches it as spans of
# floats), Graphics, Platform, Vulkan or GLFW, and it includes no third-party header.
set(TERREATE_BOUNDARY_ALLOW_geometry core)
# Rendering (CPU-only) depends on Geometry and Core only: it never sees Asset, Graphics, Platform, Vulkan or GLFW,
# and it includes no third-party header.
set(TERREATE_BOUNDARY_ALLOW_rendering geometry core)
# Ui (CPU-only, #299) depends on Core only: it never sees Asset (the text bridge is the Asset-Ui Integration, #590),
# Geometry, Graphics, Platform, Vulkan or GLFW, and it includes no third-party header.
set(TERREATE_BOUNDARY_ALLOW_ui core)
set(TERREATE_BOUNDARY_ALLOW_platform core)
set(TERREATE_BOUNDARY_ALLOW_graphics core)
# An Adapter depends on the Module contract it connects (Core comes through it) and nothing else:
# no Adapter includes another Adapter's headers (the glTF adapter must not include the stb,
# Draco, meshoptimizer or Basis Universal adapters; the application composes them).
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_image_stb asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_gltf_cgltf asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_draco asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_meshopt asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_basisu asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_freetype asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_harfbuzz asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_asset_icu asset core)
set(TERREATE_BOUNDARY_ALLOW_adapter_graphics_spirv_reflect graphics core)
set(TERREATE_BOUNDARY_ALLOW_adapter_graphics_shaderc graphics core)
# An Integration depends only on the public APIs of the components it connects.
set(TERREATE_BOUNDARY_ALLOW_integration_platform_graphics platform graphics core)
set(TERREATE_BOUNDARY_ALLOW_integration_asset_graphics asset graphics core)
# The Asset-Rendering Integration (#286) sees exactly Asset and Rendering, plus Geometry (Mat4) and Core.
set(TERREATE_BOUNDARY_ALLOW_integration_asset_rendering asset rendering geometry core)
# The Asset-Ui Integration (#590) sees exactly Asset and Ui, plus Core: no Geometry, Graphics, Platform,
# Vulkan or any other Integration or Adapter; Asset and Ui never see each other or the bridge.
set(TERREATE_BOUNDARY_ALLOW_integration_asset_ui asset ui core)
# The Platform-Ui Integration (#300) sees exactly Platform and Ui, plus Core: no Asset, Geometry, Graphics,
# Vulkan, GLFW or any other Integration or Adapter; Platform and Ui never see each other or the bridge.
set(TERREATE_BOUNDARY_ALLOW_integration_platform_ui platform ui core)
# The Rendering-Graphics Integration (#287) sees exactly Rendering and Graphics, plus Geometry and Core.
set(TERREATE_BOUNDARY_ALLOW_integration_rendering_graphics rendering graphics geometry core)
# Tests, examples and src/main.cpp are consumers of the installed surface, not components: they
# may include any component's public header. The private-header and relative-include rules still
# apply to them.

# --- Third-party headers that must stay where the architecture puts them. --------------------
# Each entry: the regex of the include text, the components whose sources (any file) may include
# it, and the components whose PUBLIC headers (include/) may include it. Anything not listed in
# a component's SRC set is an error; a header that is not listed here is not checked.
# A regex matches the include text at its start or after any `/` (`<stb/stb_image.h>` counts).
#
# Evidence for the private entries: each CMakeLists.txt says "<backend> is a private
# implementation detail" (stb_image, cgltf, Draco, meshoptimizer, SPIRV-Reflect/SPIRV-Tools, shaderc,
# Basis Universal: compiled into or linked privately by the Adapter, never a usage requirement),
# docs/architecture/index.md "Do not leak the backend", and cmake.package_smoke (`no-glfw`).
# Vulkan-Hpp and VMA are Graphics' stated public backend (the Graphics API exposes vk:: types
# and a native escape hatch), so only Graphics' public headers carry them.
set(TERREATE_BOUNDARY_THIRD_PARTY
  vulkan vma glfw draco meshopt basisu spirv_reflect spirv_tools shaderc freetype harfbuzz icu cgltf stb)

set(TERREATE_BOUNDARY_TP_REGEX_vulkan "(^|/)vulkan/")
set(TERREATE_BOUNDARY_TP_SRC_vulkan
  graphics adapter/graphics_spirv_reflect adapter/graphics_shaderc integration/asset_graphics
  integration/platform_graphics integration/rendering_graphics)
set(TERREATE_BOUNDARY_TP_PUBLIC_vulkan graphics)

set(TERREATE_BOUNDARY_TP_REGEX_vma "(^|/)vk_mem_alloc\\.h$")
set(TERREATE_BOUNDARY_TP_SRC_vma graphics)
set(TERREATE_BOUNDARY_TP_PUBLIC_vma graphics)

# GLFW is Platform's backend; Platform does not expose it (no public header includes it).
set(TERREATE_BOUNDARY_TP_REGEX_glfw "(^|/)GLFW/")
set(TERREATE_BOUNDARY_TP_SRC_glfw platform integration/platform_graphics)
set(TERREATE_BOUNDARY_TP_PUBLIC_glfw "")

set(TERREATE_BOUNDARY_TP_REGEX_draco "(^|/)draco/")
set(TERREATE_BOUNDARY_TP_SRC_draco adapter/asset_draco)
set(TERREATE_BOUNDARY_TP_PUBLIC_draco "")

set(TERREATE_BOUNDARY_TP_REGEX_meshopt "(^|/)meshoptimizer\\.h$")
set(TERREATE_BOUNDARY_TP_SRC_meshopt adapter/asset_meshopt)
set(TERREATE_BOUNDARY_TP_PUBLIC_meshopt "")

set(TERREATE_BOUNDARY_TP_REGEX_basisu "(^|/)(basisu|basist)[a-z_]*\\.h$")
set(TERREATE_BOUNDARY_TP_SRC_basisu adapter/asset_basisu)
set(TERREATE_BOUNDARY_TP_PUBLIC_basisu "")

set(TERREATE_BOUNDARY_TP_REGEX_spirv_reflect "(^|/)spirv_reflect\\.h$")
set(TERREATE_BOUNDARY_TP_SRC_spirv_reflect adapter/graphics_spirv_reflect)
set(TERREATE_BOUNDARY_TP_PUBLIC_spirv_reflect "")

set(TERREATE_BOUNDARY_TP_REGEX_spirv_tools "(^|/)spirv-tools/")
set(TERREATE_BOUNDARY_TP_SRC_spirv_tools adapter/graphics_spirv_reflect)
set(TERREATE_BOUNDARY_TP_PUBLIC_spirv_tools "")

# shaderc (#521) is the backend of the shader compiler Adapter; the regex needs the directory, so the
# Adapter's own `terreate/adapter/graphics_shaderc/...` include does not match it.
set(TERREATE_BOUNDARY_TP_REGEX_shaderc "(^|/)shaderc/")
set(TERREATE_BOUNDARY_TP_SRC_shaderc adapter/graphics_shaderc)
set(TERREATE_BOUNDARY_TP_PUBLIC_shaderc "")

# FreeType (#527) is the backend of the font Adapter. Its sources include FreeType in the DIRECT form,
# `<ft2build.h>` and `<freetype/freetype.h>`, and never in the macro form `#include FT_FREETYPE_H`
# (FreeType's documented alternative): this check only sees literal include paths, so a macro include
# would be invisible to it and could leak FreeType unnoticed. The regex needs the directory (or the
# exact `ft2build.h`), so the Adapter's own `terreate/adapter/asset_freetype/...` include does not
# match it. Only the Adapter's private src/freetype_backend.hpp includes FreeType.
set(TERREATE_BOUNDARY_TP_REGEX_freetype "(^|/)(ft2build\\.h$|freetype/)")
set(TERREATE_BOUNDARY_TP_SRC_freetype adapter/asset_freetype)
set(TERREATE_BOUNDARY_TP_PUBLIC_freetype "")

# HarfBuzz (#301) is the backend of the shaping Adapter. Its sources include HarfBuzz in the DIRECT
# form, `<hb.h>` and `<hb-ot.h>` (the include directory the build gives is the one that holds
# them), and the same headers under the directory name (`<harfbuzz/hb.h>`) are the other form it
# can be reached by. The regex needs the exact `hb.h`, a `hb-*.h` name or the directory `harfbuzz/`
# as a whole path segment, so the Adapter's own `terreate/adapter/asset_harfbuzz/...` include (whose
# segment is `asset_harfbuzz`) does not match it, and the FreeType regex above does not match any of
# these. Only the Adapter's private src/harfbuzz_backend.hpp includes HarfBuzz.
set(TERREATE_BOUNDARY_TP_REGEX_harfbuzz "(^|/)(hb\\.h$|hb-[a-z0-9-]*\\.h$|harfbuzz/)")
set(TERREATE_BOUNDARY_TP_SRC_harfbuzz adapter/asset_harfbuzz)
set(TERREATE_BOUNDARY_TP_PUBLIC_harfbuzz "")

# ICU (#561) is the backend of the line breaking Adapter (and later the bidi stage, #560). Its
# headers are included as `<unicode/ubrk.h>` (the include directory the build gives is the one
# that holds the `unicode` directory). The regex needs the whole path segment `unicode/`, so the
# repository's own `terreate/...` includes never match it. Only the Adapter's private
# src/icu_backend.hpp includes ICU.
set(TERREATE_BOUNDARY_TP_REGEX_icu "(^|/)unicode/")
set(TERREATE_BOUNDARY_TP_SRC_icu adapter/asset_icu)
set(TERREATE_BOUNDARY_TP_PUBLIC_icu "")

set(TERREATE_BOUNDARY_TP_REGEX_cgltf"(^|/)cgltf\\.h$")
set(TERREATE_BOUNDARY_TP_SRC_cgltf adapter/asset_gltf_cgltf)
set(TERREATE_BOUNDARY_TP_PUBLIC_cgltf "")

set(TERREATE_BOUNDARY_TP_REGEX_stb "(^|/)stb_[a-z_]+\\.h$")
set(TERREATE_BOUNDARY_TP_SRC_stb adapter/asset_image_stb)
set(TERREATE_BOUNDARY_TP_PUBLIC_stb "")

# --- Documented exceptions to "no file reads another component's private headers". ------------
# Each entry is `<file relative to the repository root>|<the include text as written>`. The rule
# also rejects `src/` paths, relative includes that leave the component, and a public header that
# includes a private one; every exception is listed here with its reason, a NEW one fails the
# test, and an entry that no longer matches any include also fails (the table cannot rot).
#
# These three CPU/GPU tests exercise Graphics-internal query helpers that have no public
# surface. Their executables add `modules/graphics/src` to their private include path in the
# top-level CMakeLists.txt on purpose.
set(TERREATE_BOUNDARY_PRIVATE_REACH_EXCEPTIONS
  # Tests the diagnostic-formatting helpers (not part of the public API).
  "tests/test_graphics_diagnostics.cpp|graphics_diagnostics.hpp"
  # Tests the Vulkan instance query helper behind Instance creation.
  "tests/test_graphics_instance.cpp|instance_query.hpp"
  # Tests the physical-device query helper behind PhysicalDevice enumeration.
  "tests/test_graphics_physical_device.cpp|physical_device_query.hpp"
  # Tests the importance-sampling building blocks shared by the CPU IBL code of Asset (#290).
  "tests/test_asset_ibl_sampling.cpp|ibl_sampling.hpp"
  # Tests the pure UTF-8 decoder of the Wayland committed-text path (no Wayland or display needed).
  "tests/test_platform_utf8_decode.cpp|utf8_decode.hpp")
