cmake_minimum_required(VERSION 3.28)
project(TerreateComponentMatrix LANGUAGES CXX)

foreach(_required_variable IN ITEMS TERREATE_SOURCE_DIR TERREATE_MATRIX_COMPONENT)
  if(NOT DEFINED ${_required_variable} OR
     "${${_required_variable}}" STREQUAL "")
    message(FATAL_ERROR "${_required_variable} is required")
  endif()
endforeach()

add_subdirectory("${TERREATE_SOURCE_DIR}" terreate)

set(_component "${TERREATE_MATRIX_COMPONENT}")
if(NOT TARGET Terreate::${_component})
  message(FATAL_ERROR "expected Terreate::${_component} to be configured")
endif()

foreach(_component_name IN ITEMS Core Asset Geometry Rendering Ui Platform Graphics)
  string(TOUPPER "${_component_name}" _component_upper)
  if(TERREATE_EXPECT_${_component_upper})
    if(NOT TARGET Terreate::${_component_name})
      message(FATAL_ERROR
        "expected enabled target Terreate::${_component_name}")
    endif()
  elseif(TARGET Terreate::${_component_name})
    message(FATAL_ERROR
      "disabled component unexpectedly created Terreate::${_component_name}")
  endif()
endforeach()

# Geometry (#326) is CPU-only: its only public dependency is Core, so it receives neither Asset,
# Graphics, Platform, Vulkan nor GLFW through it.
if(TERREATE_EXPECT_GEOMETRY)
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_geometry_links terreate_geometry ${_link_property})
    if(NOT "${_geometry_links}" STREQUAL "Terreate::Core")
      message(FATAL_ERROR
        "Geometry must publicly link exactly Core in ${_link_property}: ${_geometry_links}")
    endif()
  endforeach()
endif()

# Rendering is CPU-only: its only public dependencies are Geometry and Core (compared without
# regard to order), so it receives neither Asset, Graphics, Platform, Vulkan nor GLFW through it.
if(TERREATE_EXPECT_RENDERING)
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_rendering_links terreate_rendering ${_link_property})
    set(_rendering_sorted ${_rendering_links})
    list(SORT _rendering_sorted)
    if(NOT "${_rendering_sorted}" STREQUAL "Terreate::Core;Terreate::Geometry")
      message(FATAL_ERROR
        "Rendering must publicly link exactly Geometry and Core in ${_link_property}: ${_rendering_links}")
    endif()
  endforeach()
endif()

# Ui (#299) is CPU-only: its only public dependency is Core, so it receives neither Asset, Geometry,
# Graphics, Platform, Vulkan nor GLFW through it.
if(TERREATE_EXPECT_UI)
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_ui_links terreate_ui ${_link_property})
    if(NOT "${_ui_links}" STREQUAL "Terreate::Core")
      message(FATAL_ERROR
        "Ui must publicly link exactly Core in ${_link_property}: ${_ui_links}")
    endif()
  endforeach()
endif()

# The Platform-Graphics Integration (#363): present exactly when expected, and
# it connects Platform and Graphics, never the other way around.
if(TERREATE_EXPECT_INTEGRATION_PLATFORM_GRAPHICS)
  if(NOT TARGET Terreate::IntegrationPlatformGraphics)
    message(FATAL_ERROR "expected enabled target Terreate::IntegrationPlatformGraphics")
  endif()
  get_target_property(_integration_links terreate_integration_platform_graphics
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_integration_links}" MATCHES "Platform" OR
     NOT "${_integration_links}" MATCHES "Graphics")
    message(FATAL_ERROR
      "the Integration must publicly link Platform and Graphics: ${_integration_links}")
  endif()
elseif(TARGET Terreate::IntegrationPlatformGraphics)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::IntegrationPlatformGraphics")
endif()

# The Asset-Graphics Integration (#279): present exactly when expected, and its
# public dependencies are exactly Asset and Graphics (Core and Vulkan reach it
# through them). Nothing links Platform, and no module links it.
if(TERREATE_EXPECT_INTEGRATION_ASSET_GRAPHICS)
  if(NOT TARGET Terreate::IntegrationAssetGraphics)
    message(FATAL_ERROR "expected enabled target Terreate::IntegrationAssetGraphics")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_ag_links terreate_integration_asset_graphics ${_link_property})
    list(SORT _ag_links)
    if(NOT "${_ag_links}" STREQUAL "Terreate::Asset;Terreate::Graphics")
      message(FATAL_ERROR
        "the Asset-Graphics Integration must publicly link exactly Asset and Graphics "
        "in ${_link_property}: ${_ag_links}")
    endif()
  endforeach()
elseif(TARGET Terreate::IntegrationAssetGraphics)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::IntegrationAssetGraphics")
endif()

# The Asset-Rendering Integration (#286): present exactly when expected, CPU-only, and its public
# dependencies are exactly Asset and Rendering (Geometry and Core reach it through them); it links
# neither Graphics nor Platform, and no module links it (the module loop below checks that).
if(TERREATE_EXPECT_INTEGRATION_ASSET_RENDERING)
  if(NOT TARGET Terreate::IntegrationAssetRendering)
    message(FATAL_ERROR "expected enabled target Terreate::IntegrationAssetRendering")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_ar_links terreate_integration_asset_rendering ${_link_property})
    list(SORT _ar_links)
    if(NOT "${_ar_links}" STREQUAL "Terreate::Asset;Terreate::Rendering")
      message(FATAL_ERROR
        "the Asset-Rendering Integration must publicly link exactly Asset and Rendering "
        "in ${_link_property}: ${_ar_links}")
    endif()
  endforeach()
elseif(TARGET Terreate::IntegrationAssetRendering)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::IntegrationAssetRendering")
endif()

# The Asset-Ui Integration (#590): present exactly when expected, CPU-only, and its public
# dependencies are exactly Asset and Ui (Core reaches it through them); it links neither Geometry,
# Graphics nor Platform, and no module links it (the module loop checks that).
if(TERREATE_EXPECT_INTEGRATION_ASSET_UI)
  if(NOT TARGET Terreate::IntegrationAssetUi)
    message(FATAL_ERROR "expected enabled target Terreate::IntegrationAssetUi")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_au_links terreate_integration_asset_ui ${_link_property})
    list(SORT _au_links)
    if(NOT "${_au_links}" STREQUAL "Terreate::Asset;Terreate::Ui")
      message(FATAL_ERROR
        "the Asset-Ui Integration must publicly link exactly Asset and Ui "
        "in ${_link_property}: ${_au_links}")
    endif()
  endforeach()
elseif(TARGET Terreate::IntegrationAssetUi)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::IntegrationAssetUi")
endif()

# The Platform-Ui Integration (#300): present exactly when expected, and its public dependencies are
# exactly Platform and Ui (Core and GLFW reach it through them); it links neither Asset, Geometry,
# Graphics nor GLFW itself, and no module links it (the module loop checks that).
if(TERREATE_EXPECT_INTEGRATION_PLATFORM_UI)
  if(NOT TARGET Terreate::IntegrationPlatformUi)
    message(FATAL_ERROR "expected enabled target Terreate::IntegrationPlatformUi")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_pu_links terreate_integration_platform_ui ${_link_property})
    list(SORT _pu_links)
    if(NOT "${_pu_links}" STREQUAL "Terreate::Platform;Terreate::Ui")
      message(FATAL_ERROR
        "the Platform-Ui Integration must publicly link exactly Platform and Ui "
        "in ${_link_property}: ${_pu_links}")
    endif()
  endforeach()
elseif(TARGET Terreate::IntegrationPlatformUi)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::IntegrationPlatformUi")
endif()

# The Rendering-Graphics Integration (#287): present exactly when expected, and its public
# dependencies are exactly Rendering and Graphics (Geometry, Core and Vulkan reach it through them);
# it links neither Asset nor Platform, and no module links it (the module loop below checks that).
if(TERREATE_EXPECT_INTEGRATION_RENDERING_GRAPHICS)
  if(NOT TARGET Terreate::IntegrationRenderingGraphics)
    message(FATAL_ERROR "expected enabled target Terreate::IntegrationRenderingGraphics")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_rg_links terreate_integration_rendering_graphics ${_link_property})
    list(SORT _rg_links)
    if(NOT "${_rg_links}" STREQUAL "Terreate::Graphics;Terreate::Rendering")
      message(FATAL_ERROR
        "the Rendering-Graphics Integration must publicly link exactly Rendering and Graphics "
        "in ${_link_property}: ${_rg_links}")
    endif()
  endforeach()
elseif(TARGET Terreate::IntegrationRenderingGraphics)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::IntegrationRenderingGraphics")
endif()

# The stb_image Adapter (#277): present exactly when expected. Its only public
# dependency is Asset (Core comes through it); stb is a private build input, so
# it appears in neither its link interface nor its public include directories,
# and it never links Graphics, Platform or an Integration. No module links it.
if(TERREATE_EXPECT_ADAPTER_ASSET_IMAGE_STB)
  if(NOT TARGET Terreate::AdapterAssetImageStb)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetImageStb")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_stb_links terreate_adapter_asset_image_stb ${_link_property})
    if(NOT "${_stb_links}" STREQUAL "Terreate::Asset")
      message(FATAL_ERROR
        "the stb_image Adapter must publicly link exactly Asset in ${_link_property}: "
        "${_stb_links}")
    endif()
  endforeach()
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_stb_interface terreate_adapter_asset_image_stb ${_interface_property})
    if("${_stb_interface}" MATCHES "stb_image|stb-[0-9]|STB_")
      message(FATAL_ERROR
        "stb_image leaked into the public ${_interface_property} of the Adapter: "
        "${_stb_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetImageStb)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::AdapterAssetImageStb")
endif()

# The cgltf Adapter (#278): present exactly when expected. Like the stb_image Adapter its only
# public dependency is Asset (Core comes through it), not the stb_image Adapter; cgltf is a
# private build input, so it appears in neither its link interface nor its public include
# directories, and it never links Graphics, Platform, an Integration or another Adapter. No
# module links it.
if(TERREATE_EXPECT_ADAPTER_ASSET_GLTF_CGLTF)
  if(NOT TARGET Terreate::AdapterAssetGltfCgltf)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetGltfCgltf")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_gltf_links terreate_adapter_asset_gltf_cgltf ${_link_property})
    if(NOT "${_gltf_links}" STREQUAL "Terreate::Asset")
      message(FATAL_ERROR
        "the cgltf Adapter must publicly link exactly Asset in ${_link_property}: "
        "${_gltf_links}")
    endif()
  endforeach()
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_gltf_interface terreate_adapter_asset_gltf_cgltf ${_interface_property})
    if("${_gltf_interface}" MATCHES "cgltf\\.h|CGLTF_")
      message(FATAL_ERROR
        "cgltf leaked into the public ${_interface_property} of the Adapter: "
        "${_gltf_interface}")
    endif()
  endforeach()
  if(TARGET terreate_adapter_asset_image_stb)
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_stb_links terreate_adapter_asset_image_stb ${_link_property})
      if("${_stb_links}" MATCHES "[Gg]ltf")
        message(FATAL_ERROR
          "the stb_image Adapter must not link the cgltf Adapter in ${_link_property}: "
          "${_stb_links}")
      endif()
    endforeach()
  endif()
elseif(TARGET Terreate::AdapterAssetGltfCgltf)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::AdapterAssetGltfCgltf")
endif()

# The Draco Adapter (#475): present exactly when expected. Its only public dependency is Asset
# (Core comes through it), not the glTF or the stb_image Adapter. Draco is a compiled library
# that the Adapter links privately, so it appears only as a link-only requirement of the
# Adapter (a static library needs it at consumer link time) and never in a public include
# directory, definition or option; no other component, module, Integration or Adapter links it.
if(TERREATE_EXPECT_ADAPTER_ASSET_DRACO)
  if(NOT TARGET Terreate::AdapterAssetDraco)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetDraco")
  endif()
  get_target_property(_draco_links terreate_adapter_asset_draco LINK_LIBRARIES)
  if(NOT "${_draco_links}" MATCHES "^Terreate::Asset;draco::draco(_static)?$")
    message(FATAL_ERROR
      "the Draco Adapter must link exactly Asset publicly and Draco privately in "
      "LINK_LIBRARIES: ${_draco_links}")
  endif()
  get_target_property(_draco_interface_links terreate_adapter_asset_draco INTERFACE_LINK_LIBRARIES)
  if(NOT "${_draco_interface_links}" MATCHES
     "^Terreate::Asset;\\$<LINK_ONLY:draco::draco(_static)?>$")
    message(FATAL_ERROR
      "the Draco Adapter must expose exactly Asset and a link-only Draco in "
      "INTERFACE_LINK_LIBRARIES: ${_draco_interface_links}")
  endif()
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_draco_interface terreate_adapter_asset_draco ${_interface_property})
    if("${_draco_interface}" MATCHES "draco::|draco_static|libdraco|/draco/|draco_types")
      message(FATAL_ERROR
        "Draco leaked into the public ${_interface_property} of the Adapter: "
        "${_draco_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetDraco)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::AdapterAssetDraco")
endif()
# Nothing else receives Draco, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Dd]raco")
        message(FATAL_ERROR
          "${_other_target} must not link Draco or the Draco Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()

# The meshoptimizer Adapter (#476): present exactly when expected. Like the Draco Adapter its only
# public dependency is Asset (Core comes through it), and meshoptimizer is a compiled library that
# the Adapter links privately, so it appears only as a link-only requirement and never in a public
# include directory, definition or option; no other component links it.
if(TERREATE_EXPECT_ADAPTER_ASSET_MESHOPT)
  if(NOT TARGET Terreate::AdapterAssetMeshopt)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetMeshopt")
  endif()
  get_target_property(_meshopt_links terreate_adapter_asset_meshopt LINK_LIBRARIES)
  if(NOT "${_meshopt_links}" MATCHES "^Terreate::Asset;meshoptimizer::meshoptimizer$")
    message(FATAL_ERROR
      "the meshoptimizer Adapter must link exactly Asset publicly and meshoptimizer privately "
      "in LINK_LIBRARIES: ${_meshopt_links}")
  endif()
  get_target_property(_meshopt_interface_links terreate_adapter_asset_meshopt
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_meshopt_interface_links}" MATCHES
     "^Terreate::Asset;\\$<LINK_ONLY:meshoptimizer::meshoptimizer>$")
    message(FATAL_ERROR
      "the meshoptimizer Adapter must expose exactly Asset and a link-only meshoptimizer in "
      "INTERFACE_LINK_LIBRARIES: ${_meshopt_interface_links}")
  endif()
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_meshopt_interface terreate_adapter_asset_meshopt ${_interface_property})
    if("${_meshopt_interface}" MATCHES "meshoptimizer|MESHOPTIMIZER")
      message(FATAL_ERROR
        "meshoptimizer leaked into the public ${_interface_property} of the Adapter: "
        "${_meshopt_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetMeshopt)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::AdapterAssetMeshopt")
endif()
# Nothing else receives meshoptimizer, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Mm]eshopt")
        message(FATAL_ERROR
          "${_other_target} must not link meshoptimizer or its Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()

# The Basis Universal Adapter (#325): present exactly when expected. Its only dependency is Asset
# (Core comes through it). The transcoder is compiled into the Adapter's static library from a
# source tree, so unlike Draco and meshoptimizer it appears in no link requirement at all, and in
# no public include directory, definition or option; no other component sees it.
if(TERREATE_EXPECT_ADAPTER_ASSET_BASISU)
  if(NOT TARGET Terreate::AdapterAssetBasisu)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetBasisu")
  endif()
  foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_basisu_links terreate_adapter_asset_basisu ${_link_property})
    if(NOT "${_basisu_links}" STREQUAL "Terreate::Asset")
      message(FATAL_ERROR
        "the Basis Universal Adapter must link exactly Asset in ${_link_property}: ${_basisu_links}")
    endif()
  endforeach()
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_basisu_interface terreate_adapter_asset_basisu ${_interface_property})
    # The Adapter's own include directory is named asset-basisu; what must not appear is the
    # third-party source tree (given by TERREATE_BASISU_DIR or BASISU_DIR) or its names.
    set(_basisu_tree "${TERREATE_BASISU_DIR}")
    if("${_basisu_tree}" STREQUAL "" AND DEFINED ENV{BASISU_DIR})
      set(_basisu_tree "$ENV{BASISU_DIR}")
    endif()
    set(_basisu_leaked FALSE)
    if(NOT "${_basisu_tree}" STREQUAL "")
      string(FIND "${_basisu_interface}" "${_basisu_tree}" _basisu_tree_position)
      if(NOT _basisu_tree_position EQUAL -1)
        set(_basisu_leaked TRUE)
      endif()
    endif()
    if(_basisu_leaked OR "${_basisu_interface}" MATCHES "basis_universal|basisu_transcoder|zstd|BASISD")
      message(FATAL_ERROR
        "Basis Universal leaked into the public ${_interface_property} of the Adapter: "
        "${_basisu_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetBasisu)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::AdapterAssetBasisu")
endif()
# Nothing else receives Basis Universal, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco terreate_adapter_asset_meshopt)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Bb]asisu")
        message(FATAL_ERROR
          "${_other_target} must not link Basis Universal or its Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()
# The SPIR-V reflection Adapter (#262): present exactly when expected. Its public dependency is
# Graphics (Core and Vulkan come through it), never Asset or Platform. SPIRV-Reflect is compiled into
# the Adapter's static library from a source tree, so it appears in no link requirement and in no
# public include directory, definition or option. SPIRV-Tools is a compiled library that the Adapter
# links privately, so it appears only as a link-only requirement of the Adapter (a static library
# needs it at consumer link time); no other component, module, Integration or Adapter sees either.
if(TERREATE_EXPECT_ADAPTER_GRAPHICS_SPIRV_REFLECT)
  if(NOT TARGET Terreate::AdapterGraphicsSpirvReflect)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterGraphicsSpirvReflect")
  endif()
  get_target_property(_spirv_reflect_links terreate_adapter_graphics_spirv_reflect LINK_LIBRARIES)
  if(NOT "${_spirv_reflect_links}" MATCHES "^Terreate::Graphics;SPIRV-Tools(-static)?$")
    message(FATAL_ERROR
      "the SPIR-V reflection Adapter must link exactly Graphics publicly and SPIRV-Tools privately "
      "in LINK_LIBRARIES: ${_spirv_reflect_links}")
  endif()
  get_target_property(_spirv_reflect_interface_links terreate_adapter_graphics_spirv_reflect
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_spirv_reflect_interface_links}" MATCHES
     "^Terreate::Graphics;\\$<LINK_ONLY:SPIRV-Tools(-static)?>$")
    message(FATAL_ERROR
      "the SPIR-V reflection Adapter must expose exactly Graphics and a link-only SPIRV-Tools in "
      "INTERFACE_LINK_LIBRARIES: ${_spirv_reflect_interface_links}")
  endif()
  # The Adapter's own directories are named graphics-spirv-reflect; what must not appear is the
  # third-party source tree (given by TERREATE_SPIRV_REFLECT_DIR or SPIRV_REFLECT_DIR), the names of
  # SPIRV-Reflect and SPIRV-Tools, or their macros.
  set(_spirv_reflect_tree "${TERREATE_SPIRV_REFLECT_DIR}")
  if("${_spirv_reflect_tree}" STREQUAL "" AND DEFINED ENV{SPIRV_REFLECT_DIR})
    set(_spirv_reflect_tree "$ENV{SPIRV_REFLECT_DIR}")
  endif()
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_spirv_reflect_interface terreate_adapter_graphics_spirv_reflect
      ${_interface_property})
    set(_spirv_reflect_leaked FALSE)
    if(NOT "${_spirv_reflect_tree}" STREQUAL "")
      string(FIND "${_spirv_reflect_interface}" "${_spirv_reflect_tree}" _spirv_reflect_position)
      if(NOT _spirv_reflect_position EQUAL -1)
        set(_spirv_reflect_leaked TRUE)
      endif()
    endif()
    if(_spirv_reflect_leaked OR
       "${_spirv_reflect_interface}" MATCHES
         "spirv_reflect\\.[ch]|SPIRV-Reflect|SPIRV_REFLECT|SPV_REFLECT|SPIRV-Tools|spirv-tools|spirv_tools|SPIRV_TOOLS")
      message(FATAL_ERROR
        "SPIRV-Reflect or SPIRV-Tools leaked into the public ${_interface_property} of the "
        "Adapter: ${_spirv_reflect_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterGraphicsSpirvReflect)
  message(FATAL_ERROR
    "disabled component unexpectedly created Terreate::AdapterGraphicsSpirvReflect")
endif()
# The shaderc shader compiler Adapter (#521): present exactly when expected. Its public dependency is
# Graphics (Core and Vulkan come through it), never Asset or Platform. shaderc is linked privately
# through the imported target terreate_shaderc_backend, which a static library exports as a
# link-only requirement (so a consumer's link finds it) and which appears in no public include
# directory, definition or option: no consumer compiles against a shaderc header.
if(TERREATE_EXPECT_ADAPTER_GRAPHICS_SHADERC)
  if(NOT TARGET Terreate::AdapterGraphicsShaderc)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterGraphicsShaderc")
  endif()
  get_target_property(_shaderc_links terreate_adapter_graphics_shaderc LINK_LIBRARIES)
  if(NOT "${_shaderc_links}" STREQUAL "Terreate::Graphics;terreate_shaderc_backend")
    message(FATAL_ERROR
      "the shaderc Adapter must link exactly Graphics publicly and shaderc privately in "
      "LINK_LIBRARIES: ${_shaderc_links}")
  endif()
  get_target_property(_shaderc_interface_links terreate_adapter_graphics_shaderc
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_shaderc_interface_links}" STREQUAL
     "Terreate::Graphics;$<LINK_ONLY:terreate_shaderc_backend>")
    message(FATAL_ERROR
      "the shaderc Adapter must expose exactly Graphics and a link-only shaderc in "
      "INTERFACE_LINK_LIBRARIES: ${_shaderc_interface_links}")
  endif()
  get_target_property(_shaderc_backend_includes terreate_shaderc_backend INTERFACE_INCLUDE_DIRECTORIES)
  get_target_property(_shaderc_backend_library terreate_shaderc_backend IMPORTED_LOCATION)
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_shaderc_interface terreate_adapter_graphics_shaderc ${_interface_property})
    set(_shaderc_leaked FALSE)
    foreach(_shaderc_path IN ITEMS "${_shaderc_backend_includes}" "${_shaderc_backend_library}")
      if(NOT "${_shaderc_path}" STREQUAL "" AND NOT "${_shaderc_interface}" STREQUAL "" AND
         NOT "${_shaderc_interface}" MATCHES "NOTFOUND")
        string(FIND "${_shaderc_interface}" "${_shaderc_path}" _shaderc_position)
        if(NOT _shaderc_position EQUAL -1)
          set(_shaderc_leaked TRUE)
        endif()
      endif()
    endforeach()
    if(_shaderc_leaked OR "${_shaderc_interface}" MATCHES "libshaderc|shaderc_combined|SHADERC_EXPORT")
      message(FATAL_ERROR
        "shaderc leaked into the public ${_interface_property} of the Adapter: ${_shaderc_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterGraphicsShaderc)
  message(FATAL_ERROR "disabled component unexpectedly created Terreate::AdapterGraphicsShaderc")
endif()
# Nothing else receives shaderc, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco terreate_adapter_asset_meshopt terreate_adapter_asset_basisu
    terreate_adapter_graphics_spirv_reflect)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Ss]haderc")
        message(FATAL_ERROR
          "${_other_target} must not link shaderc or the shaderc Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()
# The FreeType Adapter (#527): present exactly when expected. Its public dependency is Asset (Core
# comes through it), never Graphics or Platform. FreeType is linked privately through the imported
# target terreate_freetype_backend, which a static library exports as a link-only requirement (so a
# consumer's link finds it) and which appears in no public include directory, definition or option:
# no consumer compiles against a FreeType header.
if(TERREATE_EXPECT_ADAPTER_ASSET_FREETYPE)
  if(NOT TARGET Terreate::AdapterAssetFreetype)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetFreetype")
  endif()
  get_target_property(_freetype_links terreate_adapter_asset_freetype LINK_LIBRARIES)
  if(NOT "${_freetype_links}" STREQUAL "Terreate::Asset;terreate_freetype_backend")
    message(FATAL_ERROR
      "the FreeType Adapter must link exactly Asset publicly and FreeType privately in "
      "LINK_LIBRARIES: ${_freetype_links}")
  endif()
  get_target_property(_freetype_interface_links terreate_adapter_asset_freetype
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_freetype_interface_links}" STREQUAL
     "Terreate::Asset;$<LINK_ONLY:terreate_freetype_backend>")
    message(FATAL_ERROR
      "the FreeType Adapter must expose exactly Asset and a link-only FreeType in "
      "INTERFACE_LINK_LIBRARIES: ${_freetype_interface_links}")
  endif()
  get_target_property(_freetype_backend_includes terreate_freetype_backend INTERFACE_INCLUDE_DIRECTORIES)
  get_target_property(_freetype_backend_library terreate_freetype_backend IMPORTED_LOCATION)
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_freetype_interface terreate_adapter_asset_freetype ${_interface_property})
    set(_freetype_leaked FALSE)
    foreach(_freetype_path IN ITEMS "${_freetype_backend_includes}" "${_freetype_backend_library}")
      if(NOT "${_freetype_path}" STREQUAL "" AND NOT "${_freetype_interface}" STREQUAL "" AND
         NOT "${_freetype_interface}" MATCHES "NOTFOUND")
        string(FIND "${_freetype_interface}" "${_freetype_path}" _freetype_position)
        if(NOT _freetype_position EQUAL -1)
          set(_freetype_leaked TRUE)
        endif()
      endif()
    endforeach()
    if(_freetype_leaked OR "${_freetype_interface}" MATCHES "libfreetype|freetype2|FT2_BUILD")
      message(FATAL_ERROR
        "FreeType leaked into the public ${_interface_property} of the Adapter: ${_freetype_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetFreetype)
  message(FATAL_ERROR "disabled component unexpectedly created Terreate::AdapterAssetFreetype")
endif()
# Nothing else receives FreeType, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco terreate_adapter_asset_meshopt terreate_adapter_asset_basisu
    terreate_adapter_graphics_spirv_reflect terreate_adapter_graphics_shaderc terreate_adapter_asset_harfbuzz
    terreate_adapter_asset_icu)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Ff]ree[Tt]ype")
        message(FATAL_ERROR
          "${_other_target} must not link FreeType or the FreeType Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()
# The HarfBuzz Adapter (#301): present exactly when expected. Its public dependency is Asset (Core
# comes through it), never Graphics or Platform. HarfBuzz is linked privately through the imported
# target terreate_harfbuzz_backend, which a static library exports as a link-only requirement (so a
# consumer's link finds it) and which appears in no public include directory, definition or option:
# no consumer compiles against a HarfBuzz header.
if(TERREATE_EXPECT_ADAPTER_ASSET_HARFBUZZ)
  if(NOT TARGET Terreate::AdapterAssetHarfbuzz)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetHarfbuzz")
  endif()
  get_target_property(_harfbuzz_links terreate_adapter_asset_harfbuzz LINK_LIBRARIES)
  if(NOT "${_harfbuzz_links}" STREQUAL "Terreate::Asset;terreate_harfbuzz_backend")
    message(FATAL_ERROR
      "the HarfBuzz Adapter must link exactly Asset publicly and HarfBuzz privately in "
      "LINK_LIBRARIES: ${_harfbuzz_links}")
  endif()
  get_target_property(_harfbuzz_interface_links terreate_adapter_asset_harfbuzz
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_harfbuzz_interface_links}" STREQUAL
     "Terreate::Asset;$<LINK_ONLY:terreate_harfbuzz_backend>")
    message(FATAL_ERROR
      "the HarfBuzz Adapter must expose exactly Asset and a link-only HarfBuzz in "
      "INTERFACE_LINK_LIBRARIES: ${_harfbuzz_interface_links}")
  endif()
  get_target_property(_harfbuzz_backend_includes terreate_harfbuzz_backend INTERFACE_INCLUDE_DIRECTORIES)
  get_target_property(_harfbuzz_backend_library terreate_harfbuzz_backend IMPORTED_LOCATION)
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_harfbuzz_interface terreate_adapter_asset_harfbuzz ${_interface_property})
    set(_harfbuzz_leaked FALSE)
    foreach(_harfbuzz_path IN ITEMS "${_harfbuzz_backend_includes}" "${_harfbuzz_backend_library}")
      if(NOT "${_harfbuzz_path}" STREQUAL "" AND NOT "${_harfbuzz_interface}" STREQUAL "" AND
         NOT "${_harfbuzz_interface}" MATCHES "NOTFOUND")
        string(FIND "${_harfbuzz_interface}" "${_harfbuzz_path}" _harfbuzz_position)
        if(NOT _harfbuzz_position EQUAL -1)
          set(_harfbuzz_leaked TRUE)
        endif()
      endif()
    endforeach()
    if(_harfbuzz_leaked OR "${_harfbuzz_interface}" MATCHES "libharfbuzz|include/harfbuzz")
      message(FATAL_ERROR
        "HarfBuzz leaked into the public ${_interface_property} of the Adapter: ${_harfbuzz_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetHarfbuzz)
  message(FATAL_ERROR "disabled component unexpectedly created Terreate::AdapterAssetHarfbuzz")
endif()
# Nothing else receives HarfBuzz, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco terreate_adapter_asset_meshopt terreate_adapter_asset_basisu
    terreate_adapter_graphics_spirv_reflect terreate_adapter_graphics_shaderc
    terreate_adapter_asset_freetype)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Hh]arf[Bb]uzz")
        message(FATAL_ERROR
          "${_other_target} must not link HarfBuzz or the HarfBuzz Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()
# The ICU Adapter (#561): present exactly when expected. Its public dependency is Asset (Core
# comes through it), never Graphics or Platform. ICU is linked privately through the imported
# target terreate_icu_backend, which a static library exports as a link-only requirement (so a
# consumer's link finds it) and which appears in no public include directory, definition or option:
# no consumer compiles against an ICU header.
if(TERREATE_EXPECT_ADAPTER_ASSET_ICU)
  if(NOT TARGET Terreate::AdapterAssetIcu)
    message(FATAL_ERROR "expected enabled target Terreate::AdapterAssetIcu")
  endif()
  get_target_property(_icu_links terreate_adapter_asset_icu LINK_LIBRARIES)
  if(NOT "${_icu_links}" STREQUAL "Terreate::Asset;terreate_icu_backend")
    message(FATAL_ERROR
      "the ICU Adapter must link exactly Asset publicly and ICU privately in "
      "LINK_LIBRARIES: ${_icu_links}")
  endif()
  get_target_property(_icu_interface_links terreate_adapter_asset_icu
    INTERFACE_LINK_LIBRARIES)
  if(NOT "${_icu_interface_links}" STREQUAL
     "Terreate::Asset;$<LINK_ONLY:terreate_icu_backend>")
    message(FATAL_ERROR
      "the ICU Adapter must expose exactly Asset and a link-only ICU in "
      "INTERFACE_LINK_LIBRARIES: ${_icu_interface_links}")
  endif()
  get_target_property(_icu_backend_includes terreate_icu_backend INTERFACE_INCLUDE_DIRECTORIES)
  get_target_property(_icu_backend_library terreate_icu_backend IMPORTED_LOCATION)
  foreach(_interface_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
      INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
    get_target_property(_icu_interface terreate_adapter_asset_icu ${_interface_property})
    set(_icu_leaked FALSE)
    foreach(_icu_path IN ITEMS "${_icu_backend_includes}" "${_icu_backend_library}")
      if(NOT "${_icu_path}" STREQUAL "" AND NOT "${_icu_interface}" STREQUAL "" AND
         NOT "${_icu_interface}" MATCHES "NOTFOUND")
        string(FIND "${_icu_interface}" "${_icu_path}" _icu_position)
        if(NOT _icu_position EQUAL -1)
          set(_icu_leaked TRUE)
        endif()
      endif()
    endforeach()
    if(_icu_leaked OR "${_icu_interface}" MATCHES "libicu|include/unicode")
      message(FATAL_ERROR
        "ICU leaked into the public ${_interface_property} of the Adapter: ${_icu_interface}")
    endif()
  endforeach()
elseif(TARGET Terreate::AdapterAssetIcu)
  message(FATAL_ERROR "disabled component unexpectedly created Terreate::AdapterAssetIcu")
endif()
# Nothing else receives ICU, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco terreate_adapter_asset_meshopt terreate_adapter_asset_basisu
    terreate_adapter_graphics_spirv_reflect terreate_adapter_graphics_shaderc
    terreate_adapter_asset_freetype terreate_adapter_asset_harfbuzz)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "[Ii][Cc][Uu]")
        message(FATAL_ERROR
          "${_other_target} must not link ICU or the ICU Adapter in ${_link_property}: "
          "${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()
# Nothing else receives SPIRV-Reflect or SPIRV-Tools, and no Adapter links another Adapter.
foreach(_other_target IN ITEMS terreate_core terreate_asset terreate_platform terreate_graphics
    terreate_integration_platform_graphics terreate_integration_asset_graphics
    terreate_adapter_asset_image_stb terreate_adapter_asset_gltf_cgltf
    terreate_adapter_asset_draco terreate_adapter_asset_meshopt terreate_adapter_asset_basisu)
  if(TARGET ${_other_target})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_other_links ${_other_target} ${_link_property})
      if("${_other_links}" MATCHES "SpirvReflect|spirv_reflect|SPIRV-Reflect|SPIRV-Tools|spirv-tools")
        message(FATAL_ERROR
          "${_other_target} must not link SPIRV-Reflect, SPIRV-Tools or the SPIR-V reflection "
          "Adapter in ${_link_property}: ${_other_links}")
      endif()
    endforeach()
  endif()
endforeach()
foreach(_module IN ITEMS core asset geometry rendering ui platform graphics)
  if(TARGET terreate_${_module})
    foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_module_links terreate_${_module} ${_link_property})
      if("${_module_links}" MATCHES "[Ii]ntegration|[Aa]dapter|[Ss]tb|[Dd]raco")
        message(FATAL_ERROR
          "module ${_module} depends upward on an Integration or Adapter in ${_link_property}: "
          "${_module_links}")
      endif()
    endforeach()
  endif()
endforeach()

foreach(_target_name IN ITEMS Core Asset Geometry Rendering Ui Platform Graphics)
  string(TOLOWER "${_target_name}" _target_lower)
  if(TARGET terreate_${_target_lower})
    foreach(_interface_property IN ITEMS
        INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
      get_target_property(_interface_includes terreate_${_target_lower}
        ${_interface_property})
      # Look for a private `src` directory of the project, not for a `/src/` that is
      # merely part of where the source tree lives (for example /work/src).
      string(REPLACE "${TERREATE_SOURCE_DIR}" "<source-dir>" _interface_includes_relative
        "${_interface_includes}")
      if("${_interface_includes_relative}" MATCHES "(^|;)[^;]*/src(;|$)" OR
         "${_interface_includes_relative}" MATCHES "/src/")
        message(FATAL_ERROR
          "private ${_target_name} include directory leaked into its public "
          "${_interface_property}: ${_interface_includes}")
      endif()
    endforeach()
    get_target_property(_module_scanning terreate_${_target_lower}
      CXX_SCAN_FOR_MODULES)
    if(NOT "${_module_scanning}" STREQUAL "OFF")
      message(FATAL_ERROR
        "C++ module scanning must be OFF for Terreate::${_target_name}")
    endif()
  endif()
endforeach()

foreach(_link_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
  if(TARGET terreate_core)
    get_target_property(_core_links terreate_core ${_link_property})
    if("${_core_links}" MATCHES "[Aa]sset|[Gg]eometry|[Pp]latform|[Gg]raphics")
      message(FATAL_ERROR
        "Core has an upward component dependency in ${_link_property}: "
        "${_core_links}")
    endif()
  endif()
  # Asset is CPU-only: Core is its only dependency. It never links Graphics,
  # Platform, an Integration, Vulkan or GLFW, in either direction of usage.
  if(TARGET terreate_asset)
    get_target_property(_asset_links terreate_asset ${_link_property})
    if(NOT "${_asset_links}" MATCHES "[Cc]ore")
      message(FATAL_ERROR
        "Asset must retain its public Core dependency in "
        "${_link_property}: ${_asset_links}")
    endif()
    if("${_asset_links}" MATCHES "[Gg]raphics|[Pp]latform|[Ii]ntegration|[Vv]ulkan|glfw")
      message(FATAL_ERROR
        "Asset has an invalid dependency in ${_link_property}: ${_asset_links}")
    endif()
  endif()
  if(TARGET terreate_platform)
    get_target_property(_platform_links terreate_platform ${_link_property})
    if(NOT "${_platform_links}" MATCHES "[Cc]ore")
      message(FATAL_ERROR
        "Platform must retain its public Core dependency in "
        "${_link_property}: ${_platform_links}")
    endif()
    if("${_platform_links}" MATCHES "[Gg]raphics")
      message(FATAL_ERROR
        "Platform has an invalid Graphics dependency in ${_link_property}: "
        "${_platform_links}")
    endif()
  endif()
  if(TARGET terreate_graphics)
    get_target_property(_graphics_links terreate_graphics ${_link_property})
    if(NOT "${_graphics_links}" MATCHES "[Cc]ore")
      message(FATAL_ERROR
        "Graphics must retain its public Core dependency in "
        "${_link_property}: ${_graphics_links}")
    endif()
    if("${_graphics_links}" MATCHES "[Aa]sset")
      message(FATAL_ERROR
        "Graphics must not depend on Asset in ${_link_property}: "
        "${_graphics_links}")
    endif()
    if("${_graphics_links}" MATCHES "[Pp]latform")
      message(FATAL_ERROR
        "Graphics must not depend on Platform in ${_link_property}: "
        "${_graphics_links}")
    endif()
  endif()
endforeach()

if(NOT _component MATCHES "^(Core|Asset|Geometry|Rendering|Ui|Platform|Graphics|IntegrationPlatformGraphics|IntegrationAssetGraphics|IntegrationAssetRendering|IntegrationAssetUi|IntegrationPlatformUi|IntegrationRenderingGraphics|AdapterAssetImageStb|AdapterAssetGltfCgltf|AdapterAssetDraco|AdapterAssetMeshopt|AdapterAssetBasisu|AdapterGraphicsSpirvReflect|AdapterGraphicsShaderc|AdapterAssetFreetype|AdapterAssetHarfbuzz|AdapterAssetIcu)$")
  message(FATAL_ERROR "unknown matrix component ${_component}")
endif()

if(_component STREQUAL "Graphics")
  set(_consumer_source [=[
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/allocator.hpp>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_raii.hpp>

#include <cstdint>
#include <type_traits>

static_assert(VK_API_VERSION_1_3 != 0);
static_assert(sizeof(vk::raii::Context) > 0);
static_assert(sizeof(vk::raii::Device) > 0);
static_assert(!std::is_copy_constructible_v<terreate::graphics::Allocator>);
static_assert(std::is_move_constructible_v<terreate::graphics::Allocator>);

int main() {
  const auto capabilities = terreate::graphics::queryInstanceCapabilities();
  return capabilities.has_value() ? 0 : 1;
}
]=])
elseif(_component STREQUAL "Geometry")
  # One include per header proves the Geometry usage requirements reach a consumer, that the
  # consumer sees no Vulkan or GLFW header through them, and (the call) that the archive links.
  set(_consumer_source [=[
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/shapes.hpp>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry must not expose Vulkan or GLFW"
#endif

int main() {
  const auto unit = terreate::geometry::normalize({0.0F, 0.0F, 0.0F});
  return unit.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "Rendering")
  # One include per header proves the Rendering usage requirements reach a consumer (Geometry's
  # header comes through it), that the consumer sees no Vulkan or GLFW header, and (the calls)
  # that the archive links.
  set(_consumer_source [=[
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Rendering must not expose Vulkan or GLFW"
#endif

int main() {
  const terreate::rendering::Transform transform{.translation = {1.0F, 2.0F, 3.0F}};
  const auto matrix = terreate::rendering::toMatrix(transform);
  const auto view = terreate::rendering::lookAt({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F},
                                                {0.0F, 1.0F, 0.0F});
  return (matrix[12] == 1.0F && !view.has_value()) ? 0 : 1;
}
]=])
elseif(_component STREQUAL "Ui")
  # One include per header proves the Ui usage requirements reach a consumer, that the consumer
  # sees no Vulkan or GLFW header through them, and (the call) that the archive links.
  set(_consumer_source [=[
#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Ui must not expose Vulkan or GLFW"
#endif

int main() {
  using namespace terreate::ui;
  const Node nodes[] = {makeAnchored(no_parent, HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0})};
  const auto result = layout(nodes, {{64.0F, 32.0F}, Direction::ltr, 1.0F, SnapPolicy::none}, {});
  return (result.has_value() && result->size() == 1 && (*result)[0].rect.max.x == 64.0F) ? 0 : 1;
}
]=])
elseif(_component STREQUAL "Asset")
  # One include proves the Asset usage requirements reach a consumer, and the
  # consumer sees no Vulkan or GLFW header through them.
  set(_consumer_source [=[
#include <terreate/asset/mesh_data.hpp>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Asset must not expose Vulkan or GLFW"
#endif

int main() {
  const terreate::asset::MeshData mesh;
  return terreate::asset::validate(mesh).has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "IntegrationPlatformGraphics")
  # The public header of the Integration pulls in Platform and Graphics, so one
  # include proves all three usage requirements reach a consumer.
  set(_consumer_source [=[
#include <terreate/integration/platform_graphics/surface.hpp>

#include <type_traits>
#include <utility>

static_assert(std::is_same_v<
    decltype(terreate::integration::platform_graphics::createWindowSurface(
        std::declval<const terreate::graphics::Instance &>(),
        std::declval<const terreate::platform::Runtime &>(),
        std::declval<const terreate::platform::Window &>())),
    terreate::Result<terreate::graphics::Surface>>);

int main() { return 0; }
]=])
elseif(_component STREQUAL "AdapterAssetImageStb")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, and
  # that the consumer sees neither stb_image, Vulkan nor GLFW through them.
  set(_consumer_source [=[
#include <terreate/adapter/asset_image_stb/decoder.hpp>

#include <type_traits>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR) || \
    defined(STBI_INCLUDE_STB_IMAGE_H)
#error "the stb_image Adapter must not expose stb_image, Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_image_stb::decodeImage(
        std::declval<const terreate::asset::DecodeInput &>())),
    terreate::Result<terreate::adapter::asset_image_stb::ImageDecodeResult>>);

int main() {
  // The header needs no stb: an empty input is refused by name.
  const auto result = terreate::adapter::asset_image_stb::decodeImage({});
  return result.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "AdapterAssetGltfCgltf")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, and that
  # the consumer sees neither cgltf, stb_image, Vulkan nor GLFW through them.
  set(_consumer_source [=[
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

#include <type_traits>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR) || \
    defined(CGLTF_H_INCLUDED__) || defined(STBI_INCLUDE_STB_IMAGE_H)
#error "the cgltf Adapter must not expose cgltf, stb_image, Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_gltf_cgltf::decodeGltf(
        std::declval<const terreate::asset::DecodeInput &>())),
    terreate::Result<terreate::adapter::asset_gltf_cgltf::GltfDecodeResult>>);

int main() {
  // The header needs no cgltf: an empty input is refused by name.
  const auto result = terreate::adapter::asset_gltf_cgltf::decodeGltf({});
  return result.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "AdapterAssetDraco")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, and that
  # the consumer sees neither Draco, cgltf, stb_image, Vulkan nor GLFW through them.
  set(_consumer_source [=[
#include <terreate/adapter/asset_draco/decoder.hpp>

#include <type_traits>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR) || \
    defined(CGLTF_H_INCLUDED__) || defined(STBI_INCLUDE_STB_IMAGE_H) || defined(DRACO_CORE_DRACO_TYPES_H_)
#error "the Draco Adapter must not expose Draco, cgltf, stb_image, Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_draco::decodeDracoMesh(
        std::declval<const terreate::asset::CompressedMeshRequest &>())),
    terreate::Result<terreate::asset::CompressedMeshResult>>);

int main() {
  // An empty input is refused by name (this links Draco, which the target brings).
  const auto result = terreate::adapter::asset_draco::decodeDracoMesh({});
  return result.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "AdapterAssetMeshopt")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, and that
  # the consumer sees neither meshoptimizer, Draco, cgltf, stb_image, Vulkan nor GLFW through them.
  set(_consumer_source [=[
#include <terreate/adapter/asset_meshopt/decoder.hpp>

#include <type_traits>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR) || \
    defined(CGLTF_H_INCLUDED__) || defined(STBI_INCLUDE_STB_IMAGE_H) || \
    defined(MESHOPTIMIZER_VERSION) || defined(DRACO_CORE_DRACO_TYPES_H_)
#error "the meshoptimizer Adapter must not expose meshoptimizer, Draco, cgltf, stb_image, Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_meshopt::decodeMeshoptBuffer(
        std::declval<const terreate::asset::MeshoptBufferRequest &>())),
    terreate::Result<terreate::asset::MeshoptBufferResult>>);

int main() {
  // An empty input is refused by name (this links meshoptimizer, which the target brings).
  const auto result = terreate::adapter::asset_meshopt::decodeMeshoptBuffer({});
  return result.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "AdapterAssetBasisu")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, that the
  # consumer sees no Basis Universal, Draco, meshoptimizer, cgltf, stb_image, Vulkan or GLFW through
  # them, and (by linking and running) that the Adapter's archive carries the transcoder itself.
  set(_consumer_source [=[
#include <terreate/adapter/asset_basisu/transcoder.hpp>

#include <type_traits>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR) || \
    defined(CGLTF_H_INCLUDED__) || defined(STBI_INCLUDE_STB_IMAGE_H) || \
    defined(MESHOPTIMIZER_VERSION) || defined(DRACO_CORE_DRACO_TYPES_H_) || \
    defined(BASISD_VERSION_STRING) || defined(BASISU_LIB_VERSION_KEY_NAME)
#error "the Basis Universal Adapter must not expose Basis Universal, meshoptimizer, Draco, cgltf, stb_image, Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_basisu::transcodeKtx2(
        std::declval<const terreate::asset::CompressedImageSource &>(),
        std::declval<const terreate::asset::TranscodeRequest &>())),
    terreate::Result<terreate::asset::CompressedImageData>>);

int main() {
  // An empty source is refused by name (this links the transcoder, which the target carries).
  const auto result = terreate::adapter::asset_basisu::transcodeKtx2({}, {});
  return result.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "AdapterGraphicsSpirvReflect")
  # One include proves the Adapter's and Graphics' usage requirements reach a consumer, that the
  # consumer sees neither SPIRV-Reflect, SPIRV-Tools, Asset nor GLFW through them, and (by linking
  # and running) that the Adapter's archive carries SPIRV-Reflect itself and links the validator.
  set(_consumer_source [=[
#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>

#include <cstdint>
#include <span>
#include <type_traits>

#if defined(SPIRV_REFLECT_H) || defined(INCLUDE_SPIRV_TOOLS_LIBSPIRV_H_) || \
    defined(SPV_REFLECT_RESULT_SUCCESS) || defined(GLFW_VERSION_MAJOR)
#error "the SPIR-V reflection Adapter must not expose SPIRV-Reflect, SPIRV-Tools or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::adapter::graphics_spirv_reflect::reflectSpirv(
        std::declval<std::span<const std::uint32_t>>(),
        std::declval<const terreate::adapter::graphics_spirv_reflect::ReflectionRequest &>())),
    terreate::Result<terreate::graphics::ShaderReflection>>);

int main() {
  // An empty module is refused by name (this links SPIRV-Reflect and SPIRV-Tools, which the target
  // carries).
  const auto result = terreate::adapter::graphics_spirv_reflect::reflectSpirv(
      std::span<const std::uint32_t>{});
  return result.has_value() ? 1 : 0;
}
]=])
elseif(_component STREQUAL "AdapterGraphicsShaderc")
  # One include proves the Adapter's and Graphics' usage requirements reach a consumer, that the
  # consumer sees neither shaderc, Asset nor GLFW through them, and (by linking) that the
  # Adapter's archive finds shaderc at link time: the program refuses an unsupported language, which
  # needs nothing but an initialized shaderc.
  set(_consumer_source [=[
#include <terreate/adapter/graphics_shaderc/compiler.hpp>

#include <type_traits>
#include <utility>

#if defined(SHADERC_SHADERC_H_) || defined(SHADERC_SHADERC_HPP_) || defined(GLFW_VERSION_MAJOR)
#error "the shaderc Adapter must not expose shaderc or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(std::declval<const terreate::adapter::graphics_shaderc::ShadercCompiler &>().compile(
        std::declval<const terreate::graphics::ShaderCompileRequest &>())),
    terreate::Result<terreate::graphics::ShaderCompileResult>>);

int main() {
  terreate::adapter::graphics_shaderc::ShadercCompiler compiler;
  if (!compiler.valid())
    return 2;
  terreate::graphics::ShaderCompileRequest request;
  request.source = terreate::graphics::shaderSourceBytes("void main() {}");
  request.name = "matrix.glsl";
  request.language = terreate::graphics::ShaderSourceLanguage::wgsl;
  const auto result = compiler.compile(request);
  return !result.has_value() &&
                 result.error().code() ==
                     terreate::graphics::make_error_code(
                         terreate::graphics::ShaderCompileError::unsupported_language)
             ? 0
             : 1;
}
]=])
elseif(_component STREQUAL "AdapterAssetFreetype")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, that the
  # consumer sees no FreeType (neither the macro form FT_FREETYPE_H nor FREETYPE_MAJOR nor FT_Face),
  # no Graphics and no GLFW through them, and (by linking) that the Adapter's archive finds FreeType
  # at link time. The program (built here, run by nothing in the matrix) refuses garbage bytes that
  # only look like a WOFF container with the Adapter's own error, which needs an initialized FreeType.
  set(_consumer_source [=[
#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <array>
#include <cstddef>
#include <type_traits>
#include <utility>

#if defined(FT_FREETYPE_H) || defined(FREETYPE_MAJOR) || \
    defined(FT_FREETYPE_H_) || defined(GLFW_VERSION_MAJOR) || defined(VK_VERSION_1_0)
#error "the FreeType Adapter must not expose FreeType, Vulkan or GLFW"
#endif

// FT_Face is a typedef of FreeType: declaring a struct of that name at global scope fails to compile
// when the Adapter's public headers declared it.
struct FT_Face {};

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_freetype::FontRasterizer::open(
        std::declval<const terreate::asset::FontSource &>(),
        std::declval<const terreate::adapter::asset_freetype::FontOpenOptions &>())),
    terreate::Result<terreate::adapter::asset_freetype::FontRasterizer>>);

int main() {
  const std::array<std::byte, 4> garbage{std::byte{'w'}, std::byte{'O'}, std::byte{'F'},
                                         std::byte{'F'}};
  terreate::asset::FontSource source;
  source.bytes = terreate::asset::ByteView{garbage.data(), garbage.size()};
  const auto opened = terreate::adapter::asset_freetype::FontRasterizer::open(
      source, terreate::adapter::asset_freetype::FontOpenOptions{.id = {1}});
  if (opened.has_value() ||
      opened.error().code() !=
          terreate::adapter::asset_freetype::make_error_code(
              terreate::adapter::asset_freetype::FreetypeError::unsupported_container))
    return 1;
  const auto container = terreate::adapter::asset_freetype::inspectFontContainer(source.bytes);
  return container.has_value() &&
                 container->container == terreate::asset::FontContainer::woff
             ? 0
             : 2;
}
]=])
elseif(_component STREQUAL "AdapterAssetHarfbuzz")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, that the
  # consumer sees no HarfBuzz (neither the include guards HB_H and HB_OT_H nor HB_VERSION_MAJOR nor
  # hb_buffer_t), no Graphics and no GLFW through them, and (by linking) that the Adapter's archive
  # finds HarfBuzz at link time. The program (built here, run by nothing in the matrix) creates a
  # shaper, which needs HarfBuzz at run time to report its version.
  set(_consumer_source [=[
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

#include <type_traits>
#include <utility>

#if defined(HB_H) || defined(HB_OT_H) || defined(HB_VERSION_MAJOR) || \
    defined(GLFW_VERSION_MAJOR) || defined(VK_VERSION_1_0)
#error "the HarfBuzz Adapter must not expose HarfBuzz, Vulkan or GLFW"
#endif

// hb_buffer_t is a typedef of HarfBuzz: declaring a struct of that name at global scope fails to
// compile when the Adapter's public headers declared it.
struct hb_buffer_t {};

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_harfbuzz::HarfbuzzShaper::create()),
    terreate::Result<terreate::adapter::asset_harfbuzz::HarfbuzzShaper>>);

int main() {
  auto shaper = terreate::adapter::asset_harfbuzz::HarfbuzzShaper::create();
  return shaper.has_value() && shaper->valid() && shaper->faceCount() == 0 ? 0 : 1;
}
]=])

elseif(_component STREQUAL "AdapterAssetIcu")
  # One include proves the Adapter's and Asset's usage requirements reach a consumer, that the
  # consumer sees no ICU (neither the include guards of its headers nor U_ICU_VERSION nor the types
  # UBreakIterator and UText), no Graphics and no GLFW through them, and (by linking) that the
  # Adapter's archive finds ICU at link time. The program (built here, run by nothing in the
  # matrix) calls the Adapter's version function, which needs ICU at run time.
  set(_consumer_source [=[
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/adapter/asset_icu/line_break.hpp>

#include <string_view>
#include <type_traits>
#include <utility>

#if defined(UBRK_H) || defined(UBIDI_H) || defined(UTEXT_H) || defined(U_ICU_VERSION) || defined(U_ICU_VERSION_MAJOR_NUM) || \
    defined(GLFW_VERSION_MAJOR) || defined(VK_VERSION_1_0)
#error "the ICU Adapter must not expose ICU, Vulkan or GLFW"
#endif

// UBreakIterator is a typedef of ICU: declaring a struct of that name at global scope fails to
// compile when the Adapter's public headers declared it.
struct UBreakIterator {};

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_icu::lineBreakOpportunities(
        std::declval<std::string_view>(),
        std::declval<const terreate::adapter::asset_icu::LineBreakOptions &>(),
        std::declval<const terreate::asset::ShapeLimits &>(),
        std::declval<std::vector<terreate::asset::BreakOpportunity> &>())),
    terreate::Result<void>>);

static_assert(std::is_same_v<
    decltype(terreate::adapter::asset_icu::resolveBidi(
        std::declval<std::string_view>(),
        std::declval<const terreate::adapter::asset_icu::BidiOptions &>(),
        std::declval<const terreate::asset::ShapeLimits &>(),
        std::declval<terreate::adapter::asset_icu::BidiResult &>())),
    terreate::Result<void>>);

int main() { return terreate::adapter::asset_icu::backendVersion().empty() ? 1 : 0; }
]=])

elseif(_component STREQUAL "IntegrationAssetGraphics")
  # The public header of the Integration pulls in Asset and Graphics, so one
  # include proves both usage requirements reach a consumer (and no Platform).
  set(_consumer_source [=[
#include <terreate/integration/asset_graphics/image_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>

#include <type_traits>
#include <utility>

#if defined(GLFW_VERSION_MAJOR)
#error "the Asset-Graphics Integration must not expose GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::integration::asset_graphics::planMeshUpload(
        std::declval<const terreate::asset::MeshData &>(),
        std::declval<const terreate::integration::asset_graphics::MeshUploadDescription &>())),
    terreate::Result<terreate::integration::asset_graphics::MeshUploadPlan>>);

int main() { return 0; }
]=])
elseif(_component STREQUAL "IntegrationAssetRendering")
  # The public headers pull in Asset and Rendering (and Geometry), so one include of each proves the
  # usage requirements reach a consumer, and no Vulkan or GLFW comes with them.
  set(_consumer_source [=[
#include <terreate/integration/asset_rendering/light.hpp>
#include <terreate/integration/asset_rendering/material.hpp>
#include <terreate/integration/asset_rendering/transform.hpp>
#include <terreate/integration/asset_rendering/world.hpp>

#include <type_traits>
#include <utility>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Asset-Rendering Integration must not expose Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::integration::asset_rendering::toLight(
        std::declval<const terreate::asset::LightData &>(),
        std::declval<const terreate::geometry::Mat4 &>())),
    terreate::Result<terreate::rendering::Light>>);
static_assert(std::is_same_v<
    decltype(terreate::integration::asset_rendering::worldPlacements(
        std::declval<const terreate::asset::ModelData &>())),
    terreate::Result<terreate::integration::asset_rendering::WorldPlacements>>);

int main() { return 0; }
]=])
elseif(_component STREQUAL "IntegrationAssetUi")
  # The public headers pull in Asset and Ui, so one include of each proves the usage requirements
  # reach a consumer, and no Vulkan, GLFW or Geometry comes with them.
  set(_consumer_source [=[
#include <terreate/integration/asset_ui/asset_ui_error.hpp>
#include <terreate/integration/asset_ui/text_measure.hpp>

#include <type_traits>
#include <utility>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Asset-Ui Integration must not expose Vulkan or GLFW"
#endif

static_assert(std::is_same_v<
    decltype(std::declval<const terreate::integration::asset_ui::TextMeasurer &>()(
        std::declval<const terreate::ui::MeasureRequest &>())),
    terreate::Result<terreate::ui::Size2>>);

int main() {
  const auto empty = terreate::integration::asset_ui::fitWidth(0.0F);
  return empty.has_value() ? 0 : 1;
}
]=])
elseif(_component STREQUAL "IntegrationPlatformUi")
  # The public headers pull in Platform's events and Ui's input, so one include of each proves the
  # usage requirements reach a consumer; no Vulkan or GLFW header comes with them.
  set(_consumer_source [=[
#include <terreate/integration/platform_ui/convert.hpp>
#include <terreate/integration/platform_ui/platform_ui_error.hpp>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Platform-Ui Integration must not expose Vulkan or GLFW"
#endif

int main() {
  namespace pu = terreate::integration::platform_ui;
  const pu::SurfaceMetrics metrics{100, 100, 200, 200};
  const auto point = pu::toPhysical(metrics, 10.0, 20.0);
  return point && point->x == 20.0F && point->y == 40.0F ? 0 : 1;
}
]=])
elseif(_component STREQUAL "IntegrationRenderingGraphics")
  # The public headers pull in Rendering, Graphics (and Geometry), so one include of each proves the
  # usage requirements reach a consumer, and no Platform, Asset or GLFW comes with them.
  set(_consumer_source [=[
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>

#include <type_traits>
#include <utility>

#if defined(GLFW_VERSION_MAJOR)
#error "the Rendering-Graphics Integration must not expose GLFW"
#endif

static_assert(std::is_same_v<
    decltype(terreate::integration::rendering_graphics::meshPushConstants(
        std::declval<const terreate::geometry::Mat4 &>(),
        std::declval<const std::array<float, 4> &>())),
    terreate::Result<terreate::integration::rendering_graphics::MeshPushConstants>>);

int main() { return 0; }
]=])
else()
  set(_consumer_source [=[
int main() { return 0; }
]=])
endif()

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/matrix_consumer.cpp"
  "${_consumer_source}")
add_executable(matrix_consumer
  "${CMAKE_CURRENT_BINARY_DIR}/matrix_consumer.cpp")
target_link_libraries(matrix_consumer PRIVATE Terreate::${_component})
set_target_properties(matrix_consumer PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF)
set_property(TARGET matrix_consumer PROPERTY CXX_SCAN_FOR_MODULES OFF)
