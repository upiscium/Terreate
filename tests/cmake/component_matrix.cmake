cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED TERREATE_SOURCE_DIR OR "${TERREATE_SOURCE_DIR}" STREQUAL "")
  message(FATAL_ERROR "TERREATE_SOURCE_DIR is required")
endif()
if(NOT DEFINED TERREATE_MATRIX_BINARY_ROOT OR
   "${TERREATE_MATRIX_BINARY_ROOT}" STREQUAL "")
  message(FATAL_ERROR "TERREATE_MATRIX_BINARY_ROOT is required")
endif()

get_filename_component(_terreate_source_dir "${TERREATE_SOURCE_DIR}" ABSOLUTE)

# The directories the build under test was configured with are passed as
# TERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR, TERREATE_TEST_STB_INCLUDE_DIR and
# TERREATE_TEST_CGLTF_INCLUDE_DIR, TERREATE_TEST_DRACO_DIR, TERREATE_TEST_MESHOPT_DIR, TERREATE_TEST_BASISU_DIR,
# TERREATE_TEST_SPIRV_REFLECT_DIR, TERREATE_TEST_SPIRV_TOOLS_DIR and (when it was named, not found by a search) TERREATE_TEST_SHADERC_DIR, TERREATE_TEST_FREETYPE_DIR, TERREATE_TEST_HARFBUZZ_DIR and TERREATE_TEST_ICU_DIR. They may come from CMake cache variables (a build
# outside Nix, which has no devShell environment); the cases below and their child
# configures read the environment variables VULKAN_HEADERS_INCLUDE, STB_INCLUDE,
# CGLTF_INCLUDE, DRACO_DIR, MESHOPT_DIR, BASISU_DIR, SPIRV_REFLECT_DIR, SPIRV_TOOLS_DIR, SHADERC_DIR, FREETYPE_DIR, HARFBUZZ_DIR and ICU_DIR, so publish each passed value there. Under Nix they are the values
# the devShell already set.
foreach(_terreate_test_input IN ITEMS
    "VULKAN_HEADERS_INCLUDE;TERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR"
    "STB_INCLUDE;TERREATE_TEST_STB_INCLUDE_DIR"
    "CGLTF_INCLUDE;TERREATE_TEST_CGLTF_INCLUDE_DIR"
    "DRACO_DIR;TERREATE_TEST_DRACO_DIR"
    "MESHOPT_DIR;TERREATE_TEST_MESHOPT_DIR"
    "BASISU_DIR;TERREATE_TEST_BASISU_DIR"
    "SPIRV_REFLECT_DIR;TERREATE_TEST_SPIRV_REFLECT_DIR"
    "SPIRV_TOOLS_DIR;TERREATE_TEST_SPIRV_TOOLS_DIR"
    "SHADERC_DIR;TERREATE_TEST_SHADERC_DIR"
    "FREETYPE_DIR;TERREATE_TEST_FREETYPE_DIR"
    "HARFBUZZ_DIR;TERREATE_TEST_HARFBUZZ_DIR"
    "ICU_DIR;TERREATE_TEST_ICU_DIR")
  list(GET _terreate_test_input 0 _terreate_test_env)
  list(GET _terreate_test_input 1 _terreate_test_variable)
  if(DEFINED ${_terreate_test_variable} AND NOT "${${_terreate_test_variable}}" STREQUAL "")
    set(ENV{${_terreate_test_env}} "${${_terreate_test_variable}}")
  endif()
endforeach()
# #622: which of the HarfBuzz and ICU Adapters the build under test has (see the include).
set(_terreate_text_adapter_test_name "component_matrix")
include("${CMAKE_CURRENT_LIST_DIR}/text_adapter_inputs.cmake")
get_filename_component(_terreate_matrix_binary_root
  "${TERREATE_MATRIX_BINARY_ROOT}" ABSOLUTE)
# The caller supplies a parent for generated state.  Recreate only this fixed
# child so an accidental non-empty parent cannot be deleted.
set(_terreate_matrix_root
  "${_terreate_matrix_binary_root}/generated")
file(REMOVE_RECURSE "${_terreate_matrix_root}")
file(MAKE_DIRECTORY "${_terreate_matrix_root}")

# `ARGV5` overrides the expected presence of the Platform-Graphics Integration
# (default: present when Platform and Graphics are), and `ARGV6` is one extra
# -D definition, for explicit option cases. `ARGV7` overrides whether Asset is
# built and expected (default: when Core is, since Asset defaults to ON), and
# `ARGV8` overrides the expected presence of the Asset-Graphics Integration
# (default: present when Asset and Graphics are both built). `ARGV9` overrides the
# expected presence of the stb_image Adapter (default: present when Asset is built; the
# case passes the option explicitly), and `ARGV10` = DEFAULT_OPTION leaves the Adapter's
# option unset so that its own default decides. `ARGV11` and `ARGV12` do the same for the cgltf
# Adapter (#278): its expected presence (default: present when Asset is built) and
# DEFAULT_OPTION. `ARGV13` and `ARGV14` do the same for the Draco Adapter (#475). `ARGV15` and
# `ARGV16` do the same for the meshoptimizer Adapter (#476). `ARGV17` and `ARGV18` do the
# same for the Basis Universal Adapter (#325). `ARGV19` and `ARGV20` do the same for the SPIR-V
# reflection Adapter (#262). `ARGV21` and `ARGV22` do the same for the shaderc Adapter (#521). `ARGV23` and `ARGV24` do the same for the FreeType Adapter (#527).
# `ARGV25` overrides whether Geometry (#326) is built and expected (default: when Core is, since Geometry
# defaults to ON). It is independent of Asset.
# `ARGV26` and `ARGV27` do the same for the HarfBuzz Adapter (#301). `ARGV31` and `ARGV32` do the
# same for the ICU Adapter (#561).
# `ARGV28` overrides whether Rendering is built and expected (default: when Geometry is, since Rendering
# defaults to ON and requires Geometry). It is independent of Asset.
# `ARGV29` overrides the expected presence of the Asset-Rendering Integration (#286; default: present
# when Asset and Rendering are both built).
# `ARGV30` overrides the expected presence of the Rendering-Graphics Integration (#287; default: present
# when Rendering and Graphics are both built).
# `ARGV33` overrides whether Ui (#299) is built and expected (default: when Core is, since Ui defaults to ON
# with Core and requires nothing else). It is independent of Asset, Geometry and Rendering.
# `ARGV34` overrides the expected presence of the Asset-Ui Integration (#590; default: present when Asset
# and Ui are both built).
# `ARGV35` overrides the expected presence of the Platform-Ui Integration (#300; default: present when
# Platform and Ui are both built).
function(terreate_matrix_case name component core platform graphics)
  if("${core}" STREQUAL "ON")
    set(_asset ON)
  else()
    set(_asset OFF)
  endif()
  if(NOT "${ARGV7}" STREQUAL "")
    set(_asset "${ARGV7}")
  endif()
  # Geometry (#326) is CPU-only and independent of Asset: it defaults to ON with Core.
  if("${core}" STREQUAL "ON")
    set(_geometry ON)
  else()
    set(_geometry OFF)
  endif()
  if(NOT "${ARGV25}" STREQUAL "")
    set(_geometry "${ARGV25}")
  endif()
  # Rendering is CPU-only and requires Geometry: it defaults to ON whenever Geometry is, and OFF otherwise.
  if("${_geometry}" STREQUAL "ON")
    set(_rendering ON)
  else()
    set(_rendering OFF)
  endif()
  if(NOT "${ARGV28}" STREQUAL "")
    set(_rendering "${ARGV28}")
  endif()
  # Ui (#299) is CPU-only and needs only Core: it defaults to ON with Core.
  if("${core}" STREQUAL "ON")
    set(_ui ON)
  else()
    set(_ui OFF)
  endif()
  if(NOT "${ARGV33}" STREQUAL "")
    set(_ui "${ARGV33}")
  endif()
  if("${platform}" STREQUAL "ON" AND "${graphics}" STREQUAL "ON")
    set(_expect_integration ON)
  else()
    set(_expect_integration OFF)
  endif()
  if(NOT "${ARGV5}" STREQUAL "")
    set(_expect_integration "${ARGV5}")
  endif()
  if("${_asset}" STREQUAL "ON" AND "${graphics}" STREQUAL "ON")
    set(_expect_asset_graphics ON)
  else()
    set(_expect_asset_graphics OFF)
  endif()
  if(NOT "${ARGV8}" STREQUAL "")
    set(_expect_asset_graphics "${ARGV8}")
  endif()
  if("${_asset}" STREQUAL "ON")
    set(_expect_adapter ON)
  else()
    set(_expect_adapter OFF)
  endif()
  if("${_asset}" STREQUAL "ON" AND "${_rendering}" STREQUAL "ON")
    set(_expect_asset_rendering ON)
  else()
    set(_expect_asset_rendering OFF)
  endif()
  if(NOT "${ARGV29}" STREQUAL "")
    set(_expect_asset_rendering "${ARGV29}")
  endif()
  if("${_asset}" STREQUAL "ON" AND "${_ui}" STREQUAL "ON")
    set(_expect_asset_ui ON)
  else()
    set(_expect_asset_ui OFF)
  endif()
  if(NOT "${ARGV34}" STREQUAL "")
    set(_expect_asset_ui "${ARGV34}")
  endif()
  if("${platform}" STREQUAL "ON" AND "${_ui}" STREQUAL "ON")
    set(_expect_platform_ui ON)
  else()
    set(_expect_platform_ui OFF)
  endif()
  if(NOT "${ARGV35}" STREQUAL "")
    set(_expect_platform_ui "${ARGV35}")
  endif()
  if("${_rendering}" STREQUAL "ON" AND "${graphics}" STREQUAL "ON")
    set(_expect_rendering_graphics ON)
  else()
    set(_expect_rendering_graphics OFF)
  endif()
  if(NOT "${ARGV30}" STREQUAL "")
    set(_expect_rendering_graphics "${ARGV30}")
  endif()
  if(NOT "${ARGV9}" STREQUAL "")
    set(_expect_adapter "${ARGV9}")
  endif()
  if("${_asset}" STREQUAL "ON")
    set(_expect_gltf ON)
  else()
    set(_expect_gltf OFF)
  endif()
  if(NOT "${ARGV11}" STREQUAL "")
    set(_expect_gltf "${ARGV11}")
  endif()
  if("${_asset}" STREQUAL "ON")
    set(_expect_draco ON)
  else()
    set(_expect_draco OFF)
  endif()
  if(NOT "${ARGV13}" STREQUAL "")
    set(_expect_draco "${ARGV13}")
  endif()
  if("${_asset}" STREQUAL "ON")
    set(_expect_meshopt ON)
  else()
    set(_expect_meshopt OFF)
  endif()
  if(NOT "${ARGV15}" STREQUAL "")
    set(_expect_meshopt "${ARGV15}")
  endif()
  # Off unless the case says otherwise: the transcoder is compiled from source into the Adapter, which
  # would add that compile to every case; the Basis Universal cases below ask for it.
  set(_expect_basisu OFF)
  if(NOT "${ARGV17}" STREQUAL "")
    set(_expect_basisu "${ARGV17}")
  endif()
  # Off unless the case says otherwise: it needs a SPIRV-Reflect tree and SPIRV-Tools and compiles
  # the backend; the SPIR-V reflection cases below ask for it.
  set(_expect_spirv_reflect OFF)
  if(NOT "${ARGV19}" STREQUAL "")
    set(_expect_spirv_reflect "${ARGV19}")
  endif()
  # Off unless the case says otherwise: it needs shaderc and compiles the Adapter; the shaderc cases
  # below ask for it.
  set(_expect_shaderc OFF)
  if(NOT "${ARGV21}" STREQUAL "")
    set(_expect_shaderc "${ARGV21}")
  endif()
  # Off unless the case says otherwise: it needs FreeType and compiles the Adapter; the FreeType cases
  # below ask for it.
  set(_expect_freetype OFF)
  if(NOT "${ARGV23}" STREQUAL "")
    set(_expect_freetype "${ARGV23}")
  endif()
  # Off unless the case says otherwise: it needs HarfBuzz and compiles the Adapter; the HarfBuzz cases
  # below ask for it.
  set(_expect_harfbuzz OFF)
  if(NOT "${ARGV26}" STREQUAL "")
    set(_expect_harfbuzz "${ARGV26}")
  endif()
  # Off unless the case says otherwise: it needs ICU and compiles the Adapter; the ICU cases below
  # ask for it.
  set(_expect_icu OFF)
  if(NOT "${ARGV31}" STREQUAL "")
    set(_expect_icu "${ARGV31}")
  endif()
  set(_binary_dir "${_terreate_matrix_root}/${name}")
  set(_configure_command
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary_dir}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _configure_command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _configure_command
      "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _configure_command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    "-DTERREATE_MATRIX_COMPONENT=${component}"
    "-DTERREATE_EXPECT_CORE=${core}"
    "-DTERREATE_EXPECT_ASSET=${_asset}"
    "-DTERREATE_EXPECT_GEOMETRY=${_geometry}"
    "-DTERREATE_EXPECT_RENDERING=${_rendering}"
    "-DTERREATE_EXPECT_UI=${_ui}"
    "-DTERREATE_EXPECT_PLATFORM=${platform}"
    "-DTERREATE_EXPECT_GRAPHICS=${graphics}"
    "-DTERREATE_EXPECT_INTEGRATION_PLATFORM_GRAPHICS=${_expect_integration}"
    "-DTERREATE_EXPECT_INTEGRATION_ASSET_GRAPHICS=${_expect_asset_graphics}"
    "-DTERREATE_EXPECT_INTEGRATION_ASSET_RENDERING=${_expect_asset_rendering}"
    "-DTERREATE_EXPECT_INTEGRATION_ASSET_UI=${_expect_asset_ui}"
    "-DTERREATE_EXPECT_INTEGRATION_PLATFORM_UI=${_expect_platform_ui}"
    "-DTERREATE_EXPECT_INTEGRATION_RENDERING_GRAPHICS=${_expect_rendering_graphics}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_IMAGE_STB=${_expect_adapter}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_GLTF_CGLTF=${_expect_gltf}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_DRACO=${_expect_draco}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_MESHOPT=${_expect_meshopt}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_BASISU=${_expect_basisu}"
    "-DTERREATE_EXPECT_ADAPTER_GRAPHICS_SPIRV_REFLECT=${_expect_spirv_reflect}"
    "-DTERREATE_EXPECT_ADAPTER_GRAPHICS_SHADERC=${_expect_shaderc}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_FREETYPE=${_expect_freetype}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_HARFBUZZ=${_expect_harfbuzz}"
    "-DTERREATE_EXPECT_ADAPTER_ASSET_ICU=${_expect_icu}"
    "-DTERREATE_BUILD_CORE=${core}"
    "-DTERREATE_BUILD_ASSET=${_asset}"
    "-DTERREATE_BUILD_GEOMETRY=${_geometry}"
    "-DTERREATE_BUILD_RENDERING=${_rendering}"
    "-DTERREATE_BUILD_UI=${_ui}"
    "-DTERREATE_BUILD_PLATFORM=${platform}"
    "-DTERREATE_BUILD_GRAPHICS=${graphics}")
  if(NOT "${ARGV10}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command "-DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=${_expect_adapter}")
  endif()
  if(NOT "${ARGV12}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command "-DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=${_expect_gltf}")
  endif()
  if(NOT "${ARGV14}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command "-DTERREATE_BUILD_ADAPTER_ASSET_DRACO=${_expect_draco}")
  endif()
  if(NOT "${ARGV16}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command "-DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=${_expect_meshopt}")
  endif()
  if(NOT "${ARGV18}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command "-DTERREATE_BUILD_ADAPTER_ASSET_BASISU=${_expect_basisu}")
  endif()
  if(NOT "${ARGV20}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command
      "-DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=${_expect_spirv_reflect}")
  endif()
  if(NOT "${ARGV22}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command
      "-DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=${_expect_shaderc}")
  endif()
  if(NOT "${ARGV24}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command
      "-DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=${_expect_freetype}")
  endif()
  if(NOT "${ARGV27}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command
      "-DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=${_expect_harfbuzz}")
  endif()
  if(NOT "${ARGV32}" STREQUAL "DEFAULT_OPTION")
    list(APPEND _configure_command
      "-DTERREATE_BUILD_ADAPTER_ASSET_ICU=${_expect_icu}")
  endif()
  if(NOT "${ARGV6}" STREQUAL "")
    list(APPEND _configure_command "${ARGV6}")
  endif()

  execute_process(
    COMMAND ${_configure_command}
    RESULT_VARIABLE _configure_result
    OUTPUT_VARIABLE _configure_output
    ERROR_VARIABLE _configure_error)
  if(NOT _configure_result EQUAL 0)
    message(FATAL_ERROR
      "${name} configuration failed (${_configure_result})\n"
      "${_configure_output}\n${_configure_error}")
  endif()

  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_binary_dir}"
    RESULT_VARIABLE _build_result
    OUTPUT_VARIABLE _build_output
    ERROR_VARIABLE _build_error)
  if(NOT _build_result EQUAL 0)
    message(FATAL_ERROR
      "${name} build failed (${_build_result})\n"
      "${_build_output}\n${_build_error}")
  endif()
endfunction()

# Configure the real source tree as a top-level Core-only project while CMake
# is instructed to make Vulkan discovery unavailable.  This is distinct from
# the add_subdirectory matrix below: it proves the public top-level boundary
# does not require Vulkan-Hpp or a Vulkan package when Graphics is OFF.
set(_direct_binary_dir "${_terreate_matrix_root}/direct_core_only")
set(_direct_configure_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}"
  -B "${_direct_binary_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _direct_configure_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _direct_configure_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _direct_configure_command
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE)
execute_process(
  COMMAND ${_direct_configure_command}
  RESULT_VARIABLE _direct_configure_result
  OUTPUT_VARIABLE _direct_configure_output
  ERROR_VARIABLE _direct_configure_error)
if(NOT _direct_configure_result EQUAL 0)
  message(FATAL_ERROR
    "direct Core-only source configuration failed (${_direct_configure_result})\n"
    "${_direct_configure_output}\n${_direct_configure_error}")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_direct_binary_dir}"
  RESULT_VARIABLE _direct_build_result
  OUTPUT_VARIABLE _direct_build_output
  ERROR_VARIABLE _direct_build_error)
if(NOT _direct_build_result EQUAL 0)
  message(FATAL_ERROR
    "direct Core-only source build failed (${_direct_build_result})\n"
    "${_direct_build_output}\n${_direct_build_error}")
endif()

# Asset (#345) is CPU-only: Core plus Asset configures and builds with neither
# Vulkan nor GLFW discoverable (the direct top-level case below), and an
# explicit OFF removes the target instead of leaving a stale one.
# Geometry (#326) is CPU-only and independent of Asset: Core plus Geometry configures and builds
# with neither Asset, Graphics, Platform, Vulkan nor GLFW, and the Core-only and Asset-only cases
# below keep their meaning by turning it OFF explicitly (ARGV25); Geometry with Asset (both default
# ON) builds both, each without the other.
terreate_matrix_case(core_only Core ON OFF OFF "" "" OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)
terreate_matrix_case(asset_only Asset ON OFF OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)
terreate_matrix_case(geometry_only Geometry ON OFF OFF "" "" OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)
terreate_matrix_case(geometry_with_asset Geometry ON OFF OFF)
# Rendering is CPU-only and needs only Core and Geometry (Asset OFF).
terreate_matrix_case(rendering_only Rendering ON OFF OFF "" "" OFF)
# Ui (#299) is CPU-only and needs only Core: Core plus Ui configures and builds with neither Asset,
# Geometry, Rendering, Graphics nor Platform (the matrix project checks that Ui links exactly Core),
# and an explicit OFF removes the target (ARGV33).
terreate_matrix_case(ui_only Ui ON OFF OFF "" "" OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)
terreate_matrix_case(ui_off Core ON OFF OFF "" "" OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF "" "" "" "" "" "" "" OFF)
terreate_matrix_case(platform_only Platform ON ON OFF)
terreate_matrix_case(graphics_only Graphics ON OFF ON)
# The Integration (#363): on by default when both dependencies are, and an
# explicit OFF is respected.
terreate_matrix_case(integration IntegrationPlatformGraphics ON ON ON)
terreate_matrix_case(integration_off Graphics ON ON ON OFF
  -DTERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=OFF)

# The Asset-Graphics Integration (#279): on by default when Asset and Graphics
# are both built (the Platform need not be), an explicit OFF is respected, and
# each of its two dependencies stays free of the other. Graphics without Asset
# has no Asset target (and so no Integration); Asset alone has no Graphics
# target and no Vulkan (the direct top-level Asset-only case below also hides
# the Vulkan package).
terreate_matrix_case(integration_asset_graphics IntegrationAssetGraphics ON OFF ON)
terreate_matrix_case(integration_asset_graphics_off Graphics ON OFF ON ""
  -DTERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=OFF "" OFF)
terreate_matrix_case(graphics_without_asset Graphics ON OFF ON "" "" OFF)

# The Asset-Rendering Integration (#286): CPU-only, on by default when Asset and Rendering are both
# built (Graphics and Platform are not needed), and an explicit OFF is respected. Asset and Rendering
# stay free of it and of each other. Rendering alone (Asset OFF) has no Asset target and no
# Integration.
terreate_matrix_case(integration_asset_rendering IntegrationAssetRendering ON OFF OFF)
terreate_matrix_case(integration_asset_rendering_off Rendering ON OFF OFF "" -DTERREATE_BUILD_INTEGRATION_ASSET_RENDERING=OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)

# The Asset-Ui Integration (#590): CPU-only, on by default when Asset and Ui are both built (Graphics,
# Platform, Geometry and Rendering are not needed), and an explicit OFF is respected. Asset and Ui stay
# free of it and of each other. Ui alone (Asset OFF) has no Asset target and no Integration (the case
# ui_only above), and Asset alone has no Ui and no Integration (ui_off above).
terreate_matrix_case(integration_asset_ui IntegrationAssetUi ON OFF OFF)
terreate_matrix_case(integration_asset_ui_off Ui ON OFF OFF "" -DTERREATE_BUILD_INTEGRATION_ASSET_UI=OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)

# The Platform-Ui Integration (#300): on by default when Platform and Ui are both built (Asset, Graphics,
# Geometry and Rendering are not needed), and an explicit OFF is respected. Platform and Ui stay free of it
# and of each other. Platform alone (Ui OFF) has no Ui target and no Integration; Ui alone has no Platform.
terreate_matrix_case(integration_platform_ui IntegrationPlatformUi ON ON OFF)
terreate_matrix_case(integration_platform_ui_off Ui ON ON OFF "" -DTERREATE_BUILD_INTEGRATION_PLATFORM_UI=OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)

# The Rendering-Graphics Integration (#287): on by default when Rendering and Graphics are both built
# (Asset and Platform are not needed), and an explicit OFF is respected. Rendering and Graphics stay
# free of it and of each other. Graphics without Rendering (Rendering OFF, ARGV28) has no Integration.
terreate_matrix_case(integration_rendering_graphics IntegrationRenderingGraphics ON OFF ON)
terreate_matrix_case(integration_rendering_graphics_off Graphics ON OFF ON "" -DTERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=OFF "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)
terreate_matrix_case(graphics_without_rendering Graphics ON OFF ON "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" OFF)

# The stb_image Adapter (#277): the build input is the project devShell's stb (STB_INCLUDE).
if(NOT DEFINED ENV{STB_INCLUDE} OR "$ENV{STB_INCLUDE}" STREQUAL "" OR
   NOT EXISTS "$ENV{STB_INCLUDE}/stb_image.h")
  message(FATAL_ERROR
    "the stb_image Adapter cases require the pinned stb headers (STB_INCLUDE)")
endif()
# With Asset it is built, and Asset, Graphics and Platform stay free of it. An explicit
# OFF is respected. Left unset, its default is ON when Asset is on and stb_image.h is found
# (here through STB_INCLUDE), and OFF when the stb directory that was asked for is wrong:
# a default never turns into an error, an explicit ON does (below).
terreate_matrix_case(adapter_asset_image_stb AdapterAssetImageStb ON OFF OFF)
terreate_matrix_case(adapter_asset_image_stb_with_graphics AdapterAssetImageStb ON ON ON)
terreate_matrix_case(adapter_off Asset ON OFF OFF "" -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
  "" "" OFF)
terreate_matrix_case(adapter_default_on AdapterAssetImageStb ON OFF OFF "" "" "" "" ON
  DEFAULT_OPTION)
terreate_matrix_case(adapter_default_without_stb Asset ON OFF OFF ""
  "-DTERREATE_STB_INCLUDE_DIR=${_terreate_matrix_root}/no-such-stb" "" "" OFF DEFAULT_OPTION)
terreate_matrix_case(adapter_default_without_asset Core ON OFF OFF "" "" OFF "" OFF DEFAULT_OPTION)

# The cgltf Adapter (#278): the build input is the pinned cgltf of the project devShell
# (CGLTF_INCLUDE, a flake input; the matrix never fetches anything).
if(NOT DEFINED ENV{CGLTF_INCLUDE} OR "$ENV{CGLTF_INCLUDE}" STREQUAL "" OR
   NOT EXISTS "$ENV{CGLTF_INCLUDE}/cgltf.h")
  message(FATAL_ERROR
    "the cgltf Adapter cases require the pinned cgltf header (CGLTF_INCLUDE)")
endif()
# The same rules as for the stb_image Adapter, and the two Adapters are independent of each
# other: either one builds with the other off, and neither is linked by the other.
terreate_matrix_case(adapter_asset_gltf_cgltf AdapterAssetGltfCgltf ON OFF OFF)
terreate_matrix_case(adapter_asset_gltf_cgltf_with_graphics AdapterAssetGltfCgltf ON ON ON)
terreate_matrix_case(gltf_adapter_off Asset ON OFF OFF "" "" "" "" "" "" OFF)
terreate_matrix_case(gltf_adapter_without_stb_adapter AdapterAssetGltfCgltf ON OFF OFF ""
  "" "" "" OFF "" ON)
terreate_matrix_case(stb_adapter_without_gltf_adapter AdapterAssetImageStb ON OFF OFF ""
  "" "" "" "" "" OFF)
terreate_matrix_case(gltf_adapter_default_on AdapterAssetGltfCgltf ON OFF OFF "" "" "" "" "" ""
  ON DEFAULT_OPTION)
terreate_matrix_case(gltf_adapter_default_without_cgltf Asset ON OFF OFF ""
  "-DTERREATE_CGLTF_INCLUDE_DIR=${_terreate_matrix_root}/no-such-cgltf" "" "" "" "" OFF
  DEFAULT_OPTION)
terreate_matrix_case(gltf_adapter_default_without_asset Core ON OFF OFF "" "" OFF "" "" "" OFF
  DEFAULT_OPTION)

# Top-level Core + Asset with neither Vulkan nor GLFW discoverable: the Asset
# boundary needs no native dependency.
set(_direct_asset_binary_dir "${_terreate_matrix_root}/direct_asset_only")
set(_direct_asset_configure_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}"
  -B "${_direct_asset_binary_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _direct_asset_configure_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _direct_asset_configure_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _direct_asset_configure_command
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_ASSET=ON
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE
  -DCMAKE_DISABLE_FIND_PACKAGE_glfw3=TRUE)
execute_process(
  COMMAND ${_direct_asset_configure_command}
  RESULT_VARIABLE _direct_asset_configure_result
  OUTPUT_VARIABLE _direct_asset_configure_output
  ERROR_VARIABLE _direct_asset_configure_error)
if(NOT _direct_asset_configure_result EQUAL 0)
  message(FATAL_ERROR
    "direct Asset-only source configuration failed (${_direct_asset_configure_result})\n"
    "${_direct_asset_configure_output}\n${_direct_asset_configure_error}")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_direct_asset_binary_dir}"
  RESULT_VARIABLE _direct_asset_build_result
  OUTPUT_VARIABLE _direct_asset_build_output
  ERROR_VARIABLE _direct_asset_build_error)
if(NOT _direct_asset_build_result EQUAL 0)
  message(FATAL_ERROR
    "direct Asset-only source build failed (${_direct_asset_build_result})\n"
    "${_direct_asset_build_output}\n${_direct_asset_build_error}")
endif()

# Top-level Core + Geometry (no Asset) with neither Vulkan nor GLFW discoverable: Geometry needs no
# native dependency and no Asset (#326).
set(_direct_geometry_binary_dir "${_terreate_matrix_root}/direct_geometry_only")
set(_direct_geometry_configure_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}"
  -B "${_direct_geometry_binary_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _direct_geometry_configure_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _direct_geometry_configure_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _direct_geometry_configure_command
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=ON
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE
  -DCMAKE_DISABLE_FIND_PACKAGE_glfw3=TRUE)
execute_process(
  COMMAND ${_direct_geometry_configure_command}
  RESULT_VARIABLE _direct_geometry_configure_result
  OUTPUT_VARIABLE _direct_geometry_configure_output
  ERROR_VARIABLE _direct_geometry_configure_error)
if(NOT _direct_geometry_configure_result EQUAL 0)
  message(FATAL_ERROR
    "direct Geometry-only source configuration failed (${_direct_geometry_configure_result})\n"
    "${_direct_geometry_configure_output}\n${_direct_geometry_configure_error}")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_direct_geometry_binary_dir}"
  RESULT_VARIABLE _direct_geometry_build_result
  OUTPUT_VARIABLE _direct_geometry_build_output
  ERROR_VARIABLE _direct_geometry_build_error)
if(NOT _direct_geometry_build_result EQUAL 0)
  message(FATAL_ERROR
    "direct Geometry-only source build failed (${_direct_geometry_build_result})\n"
    "${_direct_geometry_build_output}\n${_direct_geometry_build_error}")
endif()

# Top-level Core + Geometry + Rendering (no Asset) with neither Vulkan nor GLFW discoverable:
# Rendering is CPU-only and needs only Geometry and Core.
set(_direct_rendering_binary_dir "${_terreate_matrix_root}/direct_rendering_only")
set(_direct_rendering_configure_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}"
  -B "${_direct_rendering_binary_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _direct_rendering_configure_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _direct_rendering_configure_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _direct_rendering_configure_command
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=ON
  -DTERREATE_BUILD_RENDERING=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE
  -DCMAKE_DISABLE_FIND_PACKAGE_glfw3=TRUE)
execute_process(
  COMMAND ${_direct_rendering_configure_command}
  RESULT_VARIABLE _direct_rendering_configure_result
  OUTPUT_VARIABLE _direct_rendering_configure_output
  ERROR_VARIABLE _direct_rendering_configure_error)
if(NOT _direct_rendering_configure_result EQUAL 0)
  message(FATAL_ERROR
    "direct Rendering-only source configuration failed (${_direct_rendering_configure_result})\n"
    "${_direct_rendering_configure_output}\n${_direct_rendering_configure_error}")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_direct_rendering_binary_dir}"
  RESULT_VARIABLE _direct_rendering_build_result
  OUTPUT_VARIABLE _direct_rendering_build_output
  ERROR_VARIABLE _direct_rendering_build_error)
if(NOT _direct_rendering_build_result EQUAL 0)
  message(FATAL_ERROR
    "direct Rendering-only source build failed (${_direct_rendering_build_result})\n"
    "${_direct_rendering_build_output}\n${_direct_rendering_build_error}")
endif()

# Top-level Core + Ui (no Asset, Geometry or Rendering) with neither Vulkan nor GLFW discoverable:
# Ui is CPU-only and needs only Core.
set(_direct_ui_binary_dir "${_terreate_matrix_root}/direct_ui_only")
set(_direct_ui_configure_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}"
  -B "${_direct_ui_binary_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _direct_ui_configure_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _direct_ui_configure_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _direct_ui_configure_command
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_UI=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE
  -DCMAKE_DISABLE_FIND_PACKAGE_glfw3=TRUE)
execute_process(
  COMMAND ${_direct_ui_configure_command}
  RESULT_VARIABLE _direct_ui_configure_result
  OUTPUT_VARIABLE _direct_ui_configure_output
  ERROR_VARIABLE _direct_ui_configure_error)
if(NOT _direct_ui_configure_result EQUAL 0)
  message(FATAL_ERROR
    "direct Ui-only source configuration failed (${_direct_ui_configure_result})\n"
    "${_direct_ui_configure_output}\n${_direct_ui_configure_error}")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_direct_ui_binary_dir}"
  RESULT_VARIABLE _direct_ui_build_result
  OUTPUT_VARIABLE _direct_ui_build_output
  ERROR_VARIABLE _direct_ui_build_error)
if(NOT _direct_ui_build_result EQUAL 0)
  message(FATAL_ERROR
    "direct Ui-only source build failed (${_direct_ui_build_result})\n"
    "${_direct_ui_build_output}\n${_direct_ui_build_error}")
endif()

# Source-subdirectory consumers must validate the effective Vulkan include
# order.  The partial directory intentionally appears before a complete
# transitive Headers directory; textual per-directory checks would select the
# later directory and defer the failure until a consumer compile.
if(NOT DEFINED ENV{VULKAN_HEADERS_INCLUDE} OR
   "$ENV{VULKAN_HEADERS_INCLUDE}" STREQUAL "" OR
   NOT EXISTS "$ENV{VULKAN_HEADERS_INCLUDE}/vulkan/vulkan_raii.hpp")
  message(FATAL_ERROR
    "source partial-shadow fixture requires the pinned Vulkan-Hpp headers")
endif()
set(_source_partial_vulkan_root
  "${_terreate_matrix_root}/source-partial-shadow-vulkan")
set(_source_partial_vulkan_include
  "${_source_partial_vulkan_root}/partial/include")
set(_source_partial_vulkan_config_dir
  "${_source_partial_vulkan_root}/lib/cmake/Vulkan")
file(MAKE_DIRECTORY "${_source_partial_vulkan_include}/vulkan"
  "${_source_partial_vulkan_config_dir}")
file(WRITE "${_source_partial_vulkan_include}/vulkan/vulkan_core.h" [=[
#pragma once

#include <cstdint>

#define VK_API_VERSION_1_3 4202496U
#define VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT 0x00000001U
#define VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT 0x00000002U
#define VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT 0x00000004U

using VkDebugUtilsMessageTypeFlagsEXT = std::uint32_t;
]=])
file(WRITE "${_source_partial_vulkan_include}/vulkan/vulkan.hpp" [=[
#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace vk {

enum class DebugUtilsMessageTypeFlagBitsEXT : std::uint32_t {
  eGeneral = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
  eValidation = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
  ePerformance = VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
};

} // namespace vk
]=])
file(WRITE "${_source_partial_vulkan_include}/vulkan/vulkan_raii.hpp" [=[
#pragma once

#include <vulkan/vulkan.hpp>

namespace vk::raii {

class Context {};
class Instance {};
class DebugUtilsMessengerEXT {};

} // namespace vk::raii
]=])
file(WRITE "${_source_partial_vulkan_config_dir}/VulkanConfig.cmake"
  "set(Vulkan_VERSION 1.3.0)\n"
  "set(Vulkan_FOUND TRUE)\n"
  "add_library(Vulkan::Headers INTERFACE IMPORTED)\n"
  "set_property(TARGET Vulkan::Headers PROPERTY INTERFACE_INCLUDE_DIRECTORIES\n"
  "  \"$ENV{VULKAN_HEADERS_INCLUDE}\")\n"
  "add_library(Vulkan::Vulkan INTERFACE IMPORTED)\n"
  "set_property(TARGET Vulkan::Vulkan PROPERTY INTERFACE_INCLUDE_DIRECTORIES\n"
  "  \"${_source_partial_vulkan_include}\")\n"
  "set_property(TARGET Vulkan::Vulkan PROPERTY INTERFACE_LINK_LIBRARIES\n"
  "  Vulkan::Headers)\n")
file(WRITE "${_source_partial_vulkan_config_dir}/VulkanConfigVersion.cmake"
  "set(PACKAGE_VERSION \"1.3.0\")\n"
  "if(PACKAGE_FIND_VERSION VERSION_LESS_EQUAL PACKAGE_VERSION)\n"
  "  set(PACKAGE_VERSION_COMPATIBLE TRUE)\n"
  "endif()\n")

set(_source_partial_binary_dir
  "${_terreate_matrix_root}/source-partial-shadow")
set(_source_partial_cmake_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_source_partial_binary_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _source_partial_cmake_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _source_partial_cmake_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _source_partial_cmake_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Graphics
  -DTERREATE_EXPECT_CORE=ON
  -DTERREATE_EXPECT_ASSET=ON
  -DTERREATE_EXPECT_PLATFORM=OFF
  -DTERREATE_EXPECT_GRAPHICS=ON
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=ON
  "-DVulkan_DIR:PATH=${_source_partial_vulkan_config_dir}"
  -DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE
  -DCMAKE_FIND_PACKAGE_NO_MODULE=TRUE)
set(_source_partial_configure
  "${CMAKE_COMMAND}" -E env --unset=VULKAN_HEADERS_INCLUDE)
list(APPEND _source_partial_configure ${_source_partial_cmake_command})
execute_process(
  COMMAND ${_source_partial_configure}
  RESULT_VARIABLE _source_partial_result
  OUTPUT_VARIABLE _source_partial_output
  ERROR_VARIABLE _source_partial_error)
if(_source_partial_result EQUAL 0)
  message(FATAL_ERROR
    "source-subdirectory partial Vulkan include order was accepted\n"
    "${_source_partial_output}\n${_source_partial_error}")
endif()
string(TOLOWER "${_source_partial_output}\n${_source_partial_error}"
  _source_partial_diagnostics)
if(NOT _source_partial_diagnostics MATCHES
     "effective|compile|partial|declaration|usage closure")
  message(FATAL_ERROR
    "source-subdirectory partial Vulkan rejection was not actionable\n"
    "${_source_partial_output}\n${_source_partial_error}")
endif()

# Reconfiguring an existing tree with changed BUILD_* options must update the
# cached component selection without stale compatibility state.
terreate_matrix_case(reconfigure Core ON OFF OFF)
# The Platform-Ui option keeps the default computed at the first configure (Platform was OFF), so the
# reconfigure turns it on explicitly with the other options.
terreate_matrix_case(reconfigure Platform ON ON OFF "" -DTERREATE_BUILD_INTEGRATION_PLATFORM_UI=ON)

set(_contradictory_binary "${_terreate_matrix_root}/contradictory")
set(_contradictory_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_contradictory_binary}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _contradictory_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _contradictory_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _contradictory_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Core
  -DTERREATE_BUILD_CORE=OFF
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_PLATFORM=ON
  -DTERREATE_BUILD_GRAPHICS=OFF)
execute_process(
  COMMAND ${_contradictory_command}
  RESULT_VARIABLE _contradictory_result
  OUTPUT_VARIABLE _contradictory_output
  ERROR_VARIABLE _contradictory_error)
if(_contradictory_result EQUAL 0)
  message(FATAL_ERROR
    "contradictory Core/Platform options unexpectedly configured")
endif()
set(_contradictory_diagnostics
  "${_contradictory_output}\n${_contradictory_error}")
if(NOT _contradictory_diagnostics MATCHES
   "Terreate Platform requires Terreate Core")
  message(FATAL_ERROR
    "contradictory options did not report the Core dependency:\n"
    "${_contradictory_diagnostics}")
endif()

# The Integration needs Platform and Graphics. Asking for it without one of
# them is a configure error that names the missing dependency, never a silent
# correction (#227).
function(terreate_matrix_expect_integration_error name missing_option)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=ON)
  foreach(_option IN ITEMS PLATFORM GRAPHICS)
    if(_option STREQUAL missing_option)
      list(APPEND _command "-DTERREATE_BUILD_${_option}=OFF")
    else()
      list(APPEND _command "-DTERREATE_BUILD_${_option}=ON")
    endif()
  endforeach()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the contradictory options unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES
     "TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=ON requires TERREATE_BUILD_${missing_option}=ON")
    message(FATAL_ERROR
      "${name}: the diagnostic did not name TERREATE_BUILD_${missing_option}:\n"
      "${_output}\n${_error}")
  endif()
endfunction()

# Asset needs Core; asking for it without Core is a configure error, never an
# implicit Core (#345).
set(_asset_no_core_binary "${_terreate_matrix_root}/asset_without_core")
set(_asset_no_core_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_asset_no_core_binary}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _asset_no_core_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _asset_no_core_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _asset_no_core_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Core
  -DTERREATE_BUILD_CORE=OFF
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_ASSET=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF)
execute_process(
  COMMAND ${_asset_no_core_command}
  RESULT_VARIABLE _asset_no_core_result
  OUTPUT_VARIABLE _asset_no_core_output
  ERROR_VARIABLE _asset_no_core_error)
if(_asset_no_core_result EQUAL 0)
  message(FATAL_ERROR "Asset without Core unexpectedly configured")
endif()
string(REGEX REPLACE "[ \n]+" " " _asset_no_core_diagnostics
  "${_asset_no_core_output} ${_asset_no_core_error}")
if(NOT _asset_no_core_diagnostics MATCHES "Terreate Asset requires Terreate Core")
  message(FATAL_ERROR
    "Asset without Core did not report the Core dependency:\n"
    "${_asset_no_core_diagnostics}")
endif()

# Geometry without Core is the same configure error (#326): it never turns Core on implicitly.
set(_geometry_no_core_binary "${_terreate_matrix_root}/geometry_without_core")
set(_geometry_no_core_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_geometry_no_core_binary}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _geometry_no_core_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _geometry_no_core_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _geometry_no_core_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Core
  -DTERREATE_BUILD_CORE=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF)
execute_process(
  COMMAND ${_geometry_no_core_command}
  RESULT_VARIABLE _geometry_no_core_result
  OUTPUT_VARIABLE _geometry_no_core_output
  ERROR_VARIABLE _geometry_no_core_error)
if(_geometry_no_core_result EQUAL 0)
  message(FATAL_ERROR "Geometry without Core unexpectedly configured")
endif()
string(REGEX REPLACE "[ \n]+" " " _geometry_no_core_diagnostics
  "${_geometry_no_core_output} ${_geometry_no_core_error}")
if(NOT _geometry_no_core_diagnostics MATCHES "Terreate Geometry requires Terreate Core")
  message(FATAL_ERROR
    "Geometry without Core did not report the Core dependency:\n"
    "${_geometry_no_core_diagnostics}")
endif()

# Rendering without Core is the same configure error: it never turns Core on implicitly. Geometry is
# left ON so that only the Core requirement is violated.
set(_rendering_no_core_binary "${_terreate_matrix_root}/rendering_without_core")
set(_rendering_no_core_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_rendering_no_core_binary}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _rendering_no_core_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _rendering_no_core_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _rendering_no_core_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Core
  -DTERREATE_BUILD_CORE=OFF
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=ON
  -DTERREATE_BUILD_RENDERING=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF)
execute_process(
  COMMAND ${_rendering_no_core_command}
  RESULT_VARIABLE _rendering_no_core_result
  OUTPUT_VARIABLE _rendering_no_core_output
  ERROR_VARIABLE _rendering_no_core_error)
if(_rendering_no_core_result EQUAL 0)
  message(FATAL_ERROR "Rendering without Core unexpectedly configured")
endif()
string(REGEX REPLACE "[ \n]+" " " _rendering_no_core_diagnostics
  "${_rendering_no_core_output} ${_rendering_no_core_error}")
if(NOT _rendering_no_core_diagnostics MATCHES "Terreate Rendering requires Terreate Core")
  message(FATAL_ERROR
    "Rendering without Core did not report the Core dependency:\n"
    "${_rendering_no_core_diagnostics}")
endif()

# Ui without Core is the same configure error: it never turns Core on implicitly. Everything else is
# OFF so that only the Core requirement is violated.
set(_ui_no_core_binary "${_terreate_matrix_root}/ui_without_core")
set(_ui_no_core_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_ui_no_core_binary}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _ui_no_core_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _ui_no_core_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _ui_no_core_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Core
  -DTERREATE_BUILD_CORE=OFF
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=OFF
  -DTERREATE_BUILD_UI=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF)
execute_process(
  COMMAND ${_ui_no_core_command}
  RESULT_VARIABLE _ui_no_core_result
  OUTPUT_VARIABLE _ui_no_core_output
  ERROR_VARIABLE _ui_no_core_error)
if(_ui_no_core_result EQUAL 0)
  message(FATAL_ERROR "Ui without Core unexpectedly configured")
endif()
string(REGEX REPLACE "[ \n]+" " " _ui_no_core_diagnostics
  "${_ui_no_core_output} ${_ui_no_core_error}")
if(NOT _ui_no_core_diagnostics MATCHES "Terreate Ui requires Terreate Core")
  message(FATAL_ERROR
    "Ui without Core did not report the Core dependency:\n"
    "${_ui_no_core_diagnostics}")
endif()

# Rendering needs Geometry: asking for it with Geometry OFF is a configure error that names the
# missing option, never a silent correction.
set(_rendering_no_geometry_binary "${_terreate_matrix_root}/rendering_without_geometry")
set(_rendering_no_geometry_command
  "${CMAKE_COMMAND}"
  -S "${_terreate_source_dir}/tests/cmake/matrix-project"
  -B "${_rendering_no_geometry_binary}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND
   NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _rendering_no_geometry_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND
   NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _rendering_no_geometry_command
    "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
list(APPEND _rendering_no_geometry_command
  "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
  -DTERREATE_MATRIX_COMPONENT=Core
  -DTERREATE_BUILD_CORE=ON
  -DTERREATE_BUILD_ASSET=OFF
  -DTERREATE_BUILD_GEOMETRY=OFF
  -DTERREATE_BUILD_RENDERING=ON
  -DTERREATE_BUILD_PLATFORM=OFF
  -DTERREATE_BUILD_GRAPHICS=OFF)
execute_process(
  COMMAND ${_rendering_no_geometry_command}
  RESULT_VARIABLE _rendering_no_geometry_result
  OUTPUT_VARIABLE _rendering_no_geometry_output
  ERROR_VARIABLE _rendering_no_geometry_error)
if(_rendering_no_geometry_result EQUAL 0)
  message(FATAL_ERROR "Rendering without Geometry unexpectedly configured")
endif()
string(REGEX REPLACE "[ \n]+" " " _rendering_no_geometry_diagnostics
  "${_rendering_no_geometry_output} ${_rendering_no_geometry_error}")
if(NOT _rendering_no_geometry_diagnostics MATCHES "Terreate Rendering requires Terreate Geometry")
  message(FATAL_ERROR
    "Rendering without Geometry did not report the Geometry dependency:\n"
    "${_rendering_no_geometry_diagnostics}")
endif()

terreate_matrix_expect_integration_error(integration_without_platform PLATFORM)
terreate_matrix_expect_integration_error(integration_without_graphics GRAPHICS)

# The Asset-Graphics Integration needs Asset and Graphics: asking for it without
# one of them is a configure error that names the missing option, never a silent
# correction (#279).
function(terreate_matrix_expect_asset_graphics_error name missing_option)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=ON)
  foreach(_option IN ITEMS ASSET GRAPHICS)
    if(_option STREQUAL missing_option)
      list(APPEND _command "-DTERREATE_BUILD_${_option}=OFF")
    else()
      list(APPEND _command "-DTERREATE_BUILD_${_option}=ON")
    endif()
  endforeach()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the contradictory options unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES
     "TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=ON requires TERREATE_BUILD_${missing_option}=ON")
    message(FATAL_ERROR
      "${name}: the diagnostic did not name TERREATE_BUILD_${missing_option}:\n"
      "${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_asset_graphics_error(asset_graphics_without_asset ASSET)
terreate_matrix_expect_asset_graphics_error(asset_graphics_without_graphics GRAPHICS)

# The Asset-Rendering Integration asked for without Asset or without Rendering is a configure error
# that names what is missing, never a silent correction.
function(terreate_matrix_expect_asset_rendering_error name missing_option)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_GEOMETRY=ON
    -DTERREATE_BUILD_INTEGRATION_ASSET_RENDERING=ON)
  foreach(_option IN ITEMS ASSET RENDERING)
    if(_option STREQUAL missing_option)
      list(APPEND _command "-DTERREATE_BUILD_${_option}=OFF")
    else()
      list(APPEND _command "-DTERREATE_BUILD_${_option}=ON")
    endif()
  endforeach()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the contradictory options unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES
     "TERREATE_BUILD_INTEGRATION_ASSET_RENDERING=ON requires TERREATE_BUILD_${missing_option}=ON")
    message(FATAL_ERROR
      "${name}: the diagnostic did not name TERREATE_BUILD_${missing_option}:\n"
      "${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_asset_rendering_error(asset_rendering_without_asset ASSET)
terreate_matrix_expect_asset_rendering_error(asset_rendering_without_rendering RENDERING)

# The Asset-Ui Integration asked for without Asset or without Ui is a configure error that names what
# is missing, never a silent correction.
function(terreate_matrix_expect_asset_ui_error name missing_option)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_GEOMETRY=ON
    -DTERREATE_BUILD_RENDERING=ON
    -DTERREATE_BUILD_INTEGRATION_ASSET_UI=ON)
  foreach(_option IN ITEMS ASSET UI)
    if(_option STREQUAL missing_option)
      list(APPEND _command "-DTERREATE_BUILD_${_option}=OFF")
    else()
      list(APPEND _command "-DTERREATE_BUILD_${_option}=ON")
    endif()
  endforeach()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the contradictory options unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES
     "TERREATE_BUILD_INTEGRATION_ASSET_UI=ON requires TERREATE_BUILD_${missing_option}=ON")
    message(FATAL_ERROR
      "${name}: the diagnostic did not name TERREATE_BUILD_${missing_option}:\n"
      "${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_asset_ui_error(asset_ui_without_asset ASSET)
terreate_matrix_expect_asset_ui_error(asset_ui_without_ui UI)

# The Platform-Ui Integration asked for without Platform or without Ui is a configure error that names
# what is missing, never a silent correction.
function(terreate_matrix_expect_platform_ui_error name missing_option)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_GEOMETRY=ON
    -DTERREATE_BUILD_RENDERING=ON
    -DTERREATE_BUILD_INTEGRATION_PLATFORM_UI=ON)
  foreach(_option IN ITEMS PLATFORM UI)
    if(_option STREQUAL missing_option)
      list(APPEND _command "-DTERREATE_BUILD_${_option}=OFF")
    else()
      list(APPEND _command "-DTERREATE_BUILD_${_option}=ON")
    endif()
  endforeach()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the contradictory options unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES
     "TERREATE_BUILD_INTEGRATION_PLATFORM_UI=ON requires TERREATE_BUILD_${missing_option}=ON")
    message(FATAL_ERROR
      "${name}: the diagnostic did not name TERREATE_BUILD_${missing_option}:\n"
      "${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_platform_ui_error(platform_ui_without_platform PLATFORM)
terreate_matrix_expect_platform_ui_error(platform_ui_without_ui UI)

# The Rendering-Graphics Integration asked for without Rendering or without Graphics is a configure
# error that names what is missing, never a silent correction.
function(terreate_matrix_expect_rendering_graphics_error name missing_option)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_GEOMETRY=ON
    -DTERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=ON)
  foreach(_option IN ITEMS RENDERING GRAPHICS)
    if(_option STREQUAL missing_option)
      list(APPEND _command "-DTERREATE_BUILD_${_option}=OFF")
    else()
      list(APPEND _command "-DTERREATE_BUILD_${_option}=ON")
    endif()
  endforeach()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the contradictory options unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES
     "TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=ON requires TERREATE_BUILD_${missing_option}=ON")
    message(FATAL_ERROR
      "${name}: the diagnostic did not name TERREATE_BUILD_${missing_option}:\n"
      "${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_rendering_graphics_error(rendering_graphics_without_rendering RENDERING)
terreate_matrix_expect_rendering_graphics_error(rendering_graphics_without_graphics GRAPHICS)

# The stb_image Adapter needs Asset and a stb_image.h: asking for it without one of them is
# a configure error that names what is missing, never a silent correction or a silent
# switch-off (#277). `extra_environment` is passed to the configure step as `NAME=value`.
function(terreate_matrix_expect_adapter_error name asset stb_dir expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command "${CMAKE_COMMAND}" -E env ${ARGN}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON)
  if(NOT "${stb_dir}" STREQUAL "")
    list(APPEND _command "-DTERREATE_STB_INCLUDE_DIR=${stb_dir}")
  endif()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the unsatisfiable Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_adapter_error(adapter_without_asset OFF ""
  "TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_adapter_error(adapter_without_stb ON
  "${_terreate_matrix_root}/no-such-stb"
  "needs stb_image.h, but TERREATE_STB_INCLUDE_DIR does not name a directory that contains it")
terreate_matrix_expect_adapter_error(adapter_bad_environment ON ""
  "needs stb_image.h, but STB_INCLUDE does not name a directory that contains it"
  "STB_INCLUDE=${_terreate_matrix_root}/no-such-stb")

# The same for the cgltf Adapter (#278): the options and the diagnostics name cgltf.
function(terreate_matrix_expect_gltf_adapter_error name asset cgltf_dir expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  set(_command "${CMAKE_COMMAND}" -E env ${ARGN}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON)
  if(NOT "${cgltf_dir}" STREQUAL "")
    list(APPEND _command "-DTERREATE_CGLTF_INCLUDE_DIR=${cgltf_dir}")
  endif()
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the unsatisfiable cgltf Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_gltf_adapter_error(gltf_adapter_without_asset OFF ""
  "TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_gltf_adapter_error(gltf_adapter_without_cgltf ON
  "${_terreate_matrix_root}/no-such-cgltf"
  "needs cgltf.h, but TERREATE_CGLTF_INCLUDE_DIR does not name a directory that contains it")
terreate_matrix_expect_gltf_adapter_error(gltf_adapter_bad_environment ON ""
  "needs cgltf.h, but CGLTF_INCLUDE does not name a directory that contains it"
  "CGLTF_INCLUDE=${_terreate_matrix_root}/no-such-cgltf")
terreate_matrix_expect_gltf_adapter_error(gltf_adapter_cgltf_not_found ON ""
  "needs cgltf.h, which was not found" --unset=CGLTF_INCLUDE)

# The Draco Adapter (#475): the build input is the Draco of the project devShell (DRACO_DIR, the
# directory of draco-config.cmake; the matrix never fetches anything). Unlike stb_image and
# cgltf, Draco is a compiled library, so the cases also check that the Adapter links it
# privately and that no other component sees it.
if(NOT DEFINED ENV{DRACO_DIR} OR "$ENV{DRACO_DIR}" STREQUAL "" OR
   NOT EXISTS "$ENV{DRACO_DIR}/draco-config.cmake")
  message(FATAL_ERROR
    "the Draco Adapter cases require Draco's package directory (DRACO_DIR)")
endif()
terreate_matrix_case(adapter_asset_draco AdapterAssetDraco ON OFF OFF)
terreate_matrix_case(adapter_asset_draco_with_graphics AdapterAssetDraco ON ON ON)
# The trailing arguments are, in order: integration expectation (ARGV5), extra definition,
# Asset, Asset-Graphics expectation, stb expectation (ARGV9), stb DEFAULT_OPTION, cgltf
# expectation (ARGV11), cgltf DEFAULT_OPTION, Draco expectation (ARGV13), Draco DEFAULT_OPTION.
set(_s "")
terreate_matrix_case(draco_adapter_off Asset ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF)
terreate_matrix_case(draco_adapter_without_gltf_adapter AdapterAssetDraco ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF)
terreate_matrix_case(gltf_adapter_without_draco_adapter AdapterAssetGltfCgltf ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF)
terreate_matrix_case(draco_adapter_default_on AdapterAssetDraco ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" ON DEFAULT_OPTION)
terreate_matrix_case(draco_adapter_default_without_draco Asset ON OFF OFF
  "${_s}" "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/no-such-draco" "${_s}" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
# Fake Draco packages that are too old (a tiny draco-config.cmake that defines the target, and
# either a version file or only the draco_version.h header): the Adapter requires Draco >= 1.5.8
# (an unbounded orientation count in older texture-coordinate prediction decoders). The default
# option stays OFF with them and an explicit ON is a configure error naming the found version.
function(terreate_matrix_write_fake_draco name version with_version_file with_header)
  set(_dir "${_terreate_matrix_root}/${name}")
  file(MAKE_DIRECTORY "${_dir}")
  file(WRITE "${_dir}/draco-config.cmake"
    "if(NOT TARGET draco::draco_static)\n  add_library(draco::draco_static INTERFACE IMPORTED)\n")
  if(with_header)
    file(MAKE_DIRECTORY "${_dir}/include/draco/core")
    file(WRITE "${_dir}/include/draco/core/draco_version.h"
      "namespace draco {\nstatic const char kDracoVersion[] = \"${version}\";\n}\n")
    file(APPEND "${_dir}/draco-config.cmake"
      "  set_target_properties(draco::draco_static PROPERTIES\n    INTERFACE_INCLUDE_DIRECTORIES \"${_dir}/include\")\n")
  endif()
  file(APPEND "${_dir}/draco-config.cmake" "endif()\n")
  if(with_version_file)
    file(WRITE "${_dir}/draco-config-version.cmake"
      "set(PACKAGE_VERSION \"${version}\")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
  endif()
endfunction()
terreate_matrix_write_fake_draco(fake-draco-1.5.7 1.5.7 TRUE FALSE)
terreate_matrix_write_fake_draco(fake-draco-header-1.5.6 1.5.6 FALSE TRUE)
terreate_matrix_write_fake_draco(fake-draco-unversioned 1.5.9 FALSE FALSE)
terreate_matrix_case(draco_adapter_default_with_old_draco Asset ON OFF OFF
  "${_s}" "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/fake-draco-1.5.7" "${_s}" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
terreate_matrix_case(draco_adapter_default_with_old_header_draco Asset ON OFF OFF
  "${_s}" "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/fake-draco-header-1.5.6" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)

terreate_matrix_case(draco_adapter_default_without_asset Core ON OFF OFF
  "${_s}" "${_s}" OFF "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)

# The options and the diagnostics of an unsatisfiable Draco Adapter request name Draco.
function(terreate_matrix_expect_draco_adapter_error name asset expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME), -D definitions, or
  # the marker NO_PACKAGE_SEARCH, which disables find_package(draco).
  set(_environment)
  set(_disable_search)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _disable_search "${_extra}")
    elseif("${_extra}" STREQUAL "NO_PACKAGE_SEARCH")
      list(APPEND _disable_search -DCMAKE_DISABLE_FIND_PACKAGE_draco=ON)
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=ON
    ${_disable_search})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR "${name}: the unsatisfiable Draco Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_draco_adapter_error(draco_adapter_without_asset OFF
  "TERREATE_BUILD_ADAPTER_ASSET_DRACO=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_draco_adapter_error(draco_adapter_without_draco ON
  "needs draco-config.cmake, but TERREATE_DRACO_DIR does not name a directory that contains it"
  "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/no-such-draco")
terreate_matrix_expect_draco_adapter_error(draco_adapter_bad_environment ON
  "needs draco-config.cmake, but DRACO_DIR does not name a directory that contains it"
  "DRACO_DIR=${_terreate_matrix_root}/no-such-draco")
# Not found at all: the variable is unset and the package search is disabled, so no ambient
# Draco (a system prefix, CMAKE_PREFIX_PATH) can satisfy it.
terreate_matrix_expect_draco_adapter_error(draco_adapter_draco_not_found ON
  "needs Draco \\(find_package\\(draco CONFIG\\)\\), which was not found"
  --unset=DRACO_DIR NO_PACKAGE_SEARCH)
terreate_matrix_expect_draco_adapter_error(draco_adapter_old_draco ON
  "requires Draco >= 1\\.5\\.8 \\(found Draco 1\\.5\\.7, .*unbounded orientation count"
  "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/fake-draco-1.5.7")
terreate_matrix_expect_draco_adapter_error(draco_adapter_old_draco_environment ON
  "requires Draco >= 1\\.5\\.8 \\(found Draco 1\\.5\\.7, .*unbounded orientation count"
  "DRACO_DIR=${_terreate_matrix_root}/fake-draco-1.5.7")
# No version file: the version comes from draco/core/draco_version.h.
terreate_matrix_expect_draco_adapter_error(draco_adapter_old_draco_header ON
  "requires Draco >= 1\\.5\\.8 \\(found Draco 1\\.5\\.6, .*unbounded orientation count"
  "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/fake-draco-header-1.5.6")
# Neither a version file nor a header: the version cannot be determined, which is refused too.
terreate_matrix_expect_draco_adapter_error(draco_adapter_unversioned_draco ON
  "requires Draco >= 1\\.5\\.8 \\(its version could not be determined"
  "-DTERREATE_DRACO_DIR=${_terreate_matrix_root}/fake-draco-unversioned")

# The meshoptimizer Adapter (#476): the build input is the meshoptimizer of the project devShell
# (MESHOPT_DIR, the directory of meshoptimizerConfig.cmake; the matrix never fetches anything).
# Like Draco it is a compiled library, so the cases also check that the Adapter links it
# privately and that no other component sees it.
if(NOT DEFINED ENV{MESHOPT_DIR} OR "$ENV{MESHOPT_DIR}" STREQUAL "" OR
   NOT EXISTS "$ENV{MESHOPT_DIR}/meshoptimizerConfig.cmake")
  message(FATAL_ERROR
    "the meshoptimizer Adapter cases require meshoptimizer's package directory (MESHOPT_DIR)")
endif()
terreate_matrix_case(adapter_asset_meshopt AdapterAssetMeshopt ON OFF OFF)
terreate_matrix_case(adapter_asset_meshopt_with_graphics AdapterAssetMeshopt ON ON ON)
# The meshoptimizer expectation is ARGV15 and its DEFAULT_OPTION ARGV16 (see the Draco cases above
# for the leading positions).
terreate_matrix_case(meshopt_adapter_off Asset ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF)
terreate_matrix_case(meshopt_adapter_without_gltf_adapter AdapterAssetMeshopt ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF)
terreate_matrix_case(gltf_adapter_without_meshopt_adapter AdapterAssetGltfCgltf ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF)
terreate_matrix_case(meshopt_adapter_default_on AdapterAssetMeshopt ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" ON DEFAULT_OPTION)
terreate_matrix_case(meshopt_adapter_default_without_meshopt Asset ON OFF OFF
  "${_s}" "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/no-such-meshopt" "${_s}" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
terreate_matrix_case(meshopt_adapter_default_without_asset Core ON OFF OFF
  "${_s}" "${_s}" OFF "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)

# The options and the diagnostics of an unsatisfiable meshoptimizer Adapter request name
# meshoptimizer.
function(terreate_matrix_expect_meshopt_adapter_error name asset expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME), -D definitions, or
  # the marker NO_PACKAGE_SEARCH, which disables find_package(meshoptimizer).
  set(_environment)
  set(_disable_search)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _disable_search "${_extra}")
    elseif("${_extra}" STREQUAL "NO_PACKAGE_SEARCH")
      list(APPEND _disable_search -DCMAKE_DISABLE_FIND_PACKAGE_meshoptimizer=ON)
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON
    ${_disable_search})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable meshoptimizer Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_without_asset OFF
  "TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_without_meshopt ON
  "needs meshoptimizerConfig.cmake, but TERREATE_MESHOPT_DIR does not name a directory that contains it"
  "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/no-such-meshopt")
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_bad_environment ON
  "needs meshoptimizerConfig.cmake, but MESHOPT_DIR does not name a directory that contains it"
  "MESHOPT_DIR=${_terreate_matrix_root}/no-such-meshopt")
# With neither variable set only a standard find_package search (a system prefix,
# CMAKE_PREFIX_PATH) can satisfy it.
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_meshopt_not_found ON
  "needs meshoptimizer \\(find_package\\(meshoptimizer CONFIG\\)\\), which was not found"
  --unset=MESHOPT_DIR NO_PACKAGE_SEARCH)

# Fake meshoptimizer packages that are too old (a tiny meshoptimizerConfig.cmake that defines the
# target, and either a version file or only the MESHOPTIMIZER_VERSION define of meshoptimizer.h):
# the Adapter requires meshoptimizer >= 1.2. The default option stays OFF with them and an explicit
# ON is a configure error naming the found version.
function(terreate_matrix_write_fake_meshopt name version with_version_file header_value)
  set(_dir "${_terreate_matrix_root}/${name}")
  file(MAKE_DIRECTORY "${_dir}")
  file(WRITE "${_dir}/meshoptimizerConfig.cmake"
    "if(NOT TARGET meshoptimizer::meshoptimizer)\n  add_library(meshoptimizer::meshoptimizer INTERFACE IMPORTED)\n")
  if(NOT "${header_value}" STREQUAL "")
    file(MAKE_DIRECTORY "${_dir}/include")
    file(WRITE "${_dir}/include/meshoptimizer.h"
      "#define MESHOPTIMIZER_VERSION ${header_value} /* fake */\n")
    file(APPEND "${_dir}/meshoptimizerConfig.cmake"
      "  set_target_properties(meshoptimizer::meshoptimizer PROPERTIES\n    INTERFACE_INCLUDE_DIRECTORIES \"${_dir}/include\")\n")
  endif()
  file(APPEND "${_dir}/meshoptimizerConfig.cmake" "endif()\n")
  if(with_version_file)
    file(WRITE "${_dir}/meshoptimizerConfigVersion.cmake"
      "set(PACKAGE_VERSION \"${version}\")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
  endif()
endfunction()
terreate_matrix_write_fake_meshopt(fake-meshopt-1.1 1.1 TRUE "")
terreate_matrix_write_fake_meshopt(fake-meshopt-header-0.22 0.22 FALSE 220)
terreate_matrix_write_fake_meshopt(fake-meshopt-unversioned 1.2 FALSE "")
terreate_matrix_case(meshopt_adapter_default_with_old_meshopt Asset ON OFF OFF
  "${_s}" "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/fake-meshopt-1.1" "${_s}" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
terreate_matrix_case(meshopt_adapter_default_with_old_header_meshopt Asset ON OFF OFF
  "${_s}" "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/fake-meshopt-header-0.22" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_old_meshopt ON
  "requires meshoptimizer >= 1\\.2 \\(found meshoptimizer 1\\.1, .*older versions are not supported"
  "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/fake-meshopt-1.1")
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_old_meshopt_environment ON
  "requires meshoptimizer >= 1\\.2 \\(found meshoptimizer 1\\.1, .*older versions are not supported"
  "MESHOPT_DIR=${_terreate_matrix_root}/fake-meshopt-1.1")
# No version file: the version comes from MESHOPTIMIZER_VERSION in meshoptimizer.h (220 is 0.22).
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_old_meshopt_header ON
  "requires meshoptimizer >= 1\\.2 \\(found meshoptimizer 0\\.22, .*older versions are not supported"
  "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/fake-meshopt-header-0.22")
# Neither a version file nor a header: the version cannot be determined, which is refused too.
terreate_matrix_expect_meshopt_adapter_error(meshopt_adapter_unversioned_meshopt ON
  "requires meshoptimizer >= 1\\.2 \\(its version could not be determined"
  "-DTERREATE_MESHOPT_DIR=${_terreate_matrix_root}/fake-meshopt-unversioned")

# The Basis Universal Adapter (#325): the build input is the Basis Universal source tree of the
# project devShell (BASISU_DIR, the root of the tree; the matrix never fetches anything). Unlike
# Draco and meshoptimizer the transcoder is compiled into the Adapter, so the cases also check that
# the Adapter links Asset only and that no other component sees Basis Universal.
if(NOT DEFINED ENV{BASISU_DIR} OR "$ENV{BASISU_DIR}" STREQUAL "" OR
   NOT EXISTS "$ENV{BASISU_DIR}/transcoder/basisu_transcoder.cpp")
  message(FATAL_ERROR
    "the Basis Universal Adapter cases require a Basis Universal source tree (BASISU_DIR)")
endif()
terreate_matrix_case(adapter_asset_basisu AdapterAssetBasisu ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" ON)
terreate_matrix_case(adapter_asset_basisu_with_graphics AdapterAssetBasisu ON ON ON
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" ON)
# The default of the option follows the presence of the sources: ON with them, OFF without. (The
# expectation ARGV17 and DEFAULT_OPTION ARGV18; see above for the leading positions.)
terreate_matrix_case(basisu_adapter_default_on AdapterAssetBasisu ON OFF OFF
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}"
  ON DEFAULT_OPTION)
terreate_matrix_case(basisu_adapter_default_without_basisu Asset ON OFF OFF
  "${_s}" "-DTERREATE_BASISU_DIR=${_terreate_matrix_root}/no-such-basisu" "${_s}" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
terreate_matrix_case(basisu_adapter_default_without_asset Core ON OFF OFF
  "${_s}" "${_s}" OFF "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}"
  OFF DEFAULT_OPTION)

# The options and the diagnostics of an unsatisfiable Basis Universal Adapter request name Basis
# Universal.
function(terreate_matrix_expect_basisu_adapter_error name asset expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME) or -D definitions.
  set(_environment)
  set(_definitions)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _definitions "${_extra}")
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=ON
    ${_definitions})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable Basis Universal Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_basisu_adapter_error(basisu_adapter_without_asset OFF
  "TERREATE_BUILD_ADAPTER_ASSET_BASISU=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_without_basisu ON
  "needs the root of a Basis Universal source tree .* but TERREATE_BASISU_DIR does not name a directory that contains it"
  "-DTERREATE_BASISU_DIR=${_terreate_matrix_root}/no-such-basisu")
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_bad_environment ON
  "needs the root of a Basis Universal source tree .* but BASISU_DIR does not name a directory that contains it"
  "BASISU_DIR=${_terreate_matrix_root}/no-such-basisu")
# With neither variable set there is nothing to search: sources are an explicit input.
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_basisu_not_given ON
  "needs a Basis Universal source tree, which was not given"
  --unset=BASISU_DIR)

# Fake source trees that are too old (the three files the configure step looks for, and a
# BASISD_VERSION_STRING of the transcoder): the Adapter requires Basis Universal >= 2.50. The
# default option stays OFF with them and an explicit ON is a configure error naming the found
# version. The files are empty apart from the version line: the configure step stops before any of
# them is compiled.
function(terreate_matrix_write_fake_basisu name version_line)
  set(_dir "${_terreate_matrix_root}/${name}")
  file(MAKE_DIRECTORY "${_dir}/transcoder" "${_dir}/zstd")
  file(WRITE "${_dir}/transcoder/basisu_transcoder.cpp" "// fake\n")
  file(WRITE "${_dir}/zstd/zstddeclib.c" "/* fake */\n")
  file(WRITE "${_dir}/transcoder/basisu_transcoder_internal.h" "${version_line}\n")
endfunction()
terreate_matrix_write_fake_basisu(fake-basisu-2.49 "#define BASISD_VERSION_STRING \"02.49\"")
terreate_matrix_write_fake_basisu(fake-basisu-1.60 "#define BASISD_VERSION_STRING \"01.60\"")
terreate_matrix_write_fake_basisu(fake-basisu-unversioned "// no version here")
terreate_matrix_case(basisu_adapter_default_with_old_basisu Asset ON OFF OFF
  "${_s}" "-DTERREATE_BASISU_DIR=${_terreate_matrix_root}/fake-basisu-2.49" "${_s}" "${_s}" "${_s}"
  "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" "${_s}" OFF DEFAULT_OPTION)
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_old_basisu ON
  "requires Basis Universal >= 2\\.50 \\(found Basis Universal 2\\.49, .*older versions are not supported"
  "-DTERREATE_BASISU_DIR=${_terreate_matrix_root}/fake-basisu-2.49")
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_old_basisu_environment ON
  "requires Basis Universal >= 2\\.50 \\(found Basis Universal 2\\.49, .*older versions are not supported"
  "BASISU_DIR=${_terreate_matrix_root}/fake-basisu-2.49")
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_old_basisu_1_60 ON
  "requires Basis Universal >= 2\\.50 \\(found Basis Universal 1\\.60, .*older versions are not supported"
  "-DTERREATE_BASISU_DIR=${_terreate_matrix_root}/fake-basisu-1.60")
terreate_matrix_expect_basisu_adapter_error(basisu_adapter_unversioned_basisu ON
  "requires Basis Universal >= 2\\.50 \\(its version could not be determined"
  "-DTERREATE_BASISU_DIR=${_terreate_matrix_root}/fake-basisu-unversioned")

# The SPIR-V reflection Adapter (#262): the build inputs are the SPIRV-Reflect source tree
# (SPIRV_REFLECT_DIR) and the installed SPIRV-Tools package (SPIRV_TOOLS_DIR) of the project devShell
# (the matrix never fetches anything). SPIRV-Reflect is compiled into the Adapter; SPIRV-Tools is
# linked privately. The cases also check that the Adapter links Graphics (and SPIRV-Tools) only and
# that no other component sees either.
if(NOT DEFINED ENV{SPIRV_REFLECT_DIR} OR "$ENV{SPIRV_REFLECT_DIR}" STREQUAL "" OR
   NOT EXISTS "$ENV{SPIRV_REFLECT_DIR}/spirv_reflect.c")
  message(FATAL_ERROR
    "the SPIR-V reflection Adapter cases require a SPIRV-Reflect source tree (SPIRV_REFLECT_DIR)")
endif()
if(NOT DEFINED ENV{SPIRV_TOOLS_DIR} OR "$ENV{SPIRV_TOOLS_DIR}" STREQUAL "" OR
   NOT EXISTS "$ENV{SPIRV_TOOLS_DIR}/SPIRV-ToolsConfig.cmake")
  message(FATAL_ERROR
    "the SPIR-V reflection Adapter cases require a SPIRV-Tools package (SPIRV_TOOLS_DIR)")
endif()
# The expectation of this Adapter is ARGV19 and its DEFAULT_OPTION ARGV20 (see above for the leading
# positions); this wrapper names only what the cases below vary: Asset (empty: its default),
# one extra -D definition, the expectation and the DEFAULT_OPTION flag.
function(terreate_matrix_spirv_reflect_case name component core platform graphics asset extra
         expect default_option)
  terreate_matrix_case("${name}" "${component}" "${core}" "${platform}" "${graphics}"
    "" "${extra}" "${asset}" "" "" "" "" "" "" "" "" "" "" "" "${expect}" "${default_option}")
endfunction()

# Core and Graphics (no Asset, no Platform).
terreate_matrix_spirv_reflect_case(adapter_graphics_spirv_reflect AdapterGraphicsSpirvReflect
  ON OFF ON OFF "" ON "")
# With Asset and Platform too.
terreate_matrix_spirv_reflect_case(adapter_graphics_spirv_reflect_full AdapterGraphicsSpirvReflect
  ON ON ON "" "" ON "")
# The default of the option follows Graphics and the presence of both backends: ON with them, OFF
# without.
terreate_matrix_spirv_reflect_case(spirv_reflect_adapter_default_on AdapterGraphicsSpirvReflect
  ON OFF ON OFF "" ON DEFAULT_OPTION)
terreate_matrix_spirv_reflect_case(spirv_reflect_adapter_default_without_graphics Core
  ON OFF OFF OFF "" OFF DEFAULT_OPTION)
terreate_matrix_spirv_reflect_case(spirv_reflect_adapter_default_without_reflect Graphics
  ON OFF ON OFF "-DTERREATE_SPIRV_REFLECT_DIR=${_terreate_matrix_root}/no-such-spirv-reflect"
  OFF DEFAULT_OPTION)
terreate_matrix_spirv_reflect_case(spirv_reflect_adapter_default_without_spirv_tools Graphics
  ON OFF ON OFF "-DTERREATE_SPIRV_TOOLS_DIR=${_terreate_matrix_root}/no-such-spirv-tools"
  OFF DEFAULT_OPTION)

# The options and the diagnostics of an unsatisfiable SPIR-V reflection Adapter request name what
# is missing. `graphics` is whether Graphics is built.
function(terreate_matrix_expect_spirv_reflect_adapter_error name graphics expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME) or -D definitions.
  set(_environment)
  set(_definitions)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _definitions "${_extra}")
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=OFF
    -DTERREATE_BUILD_GEOMETRY=OFF
    -DTERREATE_BUILD_RENDERING=OFF
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=${graphics}
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON
    ${_definitions})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable SPIR-V reflection Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_without_graphics OFF
  "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON requires TERREATE_BUILD_GRAPHICS=ON")
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_without_reflect ON
  "needs the root of a SPIRV-Reflect source tree .* but TERREATE_SPIRV_REFLECT_DIR does not name a directory that contains it"
  "-DTERREATE_SPIRV_REFLECT_DIR=${_terreate_matrix_root}/no-such-spirv-reflect")
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_bad_environment ON
  "needs the root of a SPIRV-Reflect source tree .* but SPIRV_REFLECT_DIR does not name a directory that contains it"
  "SPIRV_REFLECT_DIR=${_terreate_matrix_root}/no-such-spirv-reflect")
# With neither variable set there is nothing to search: the source tree is an explicit input.
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_reflect_not_given ON
  "needs a SPIRV-Reflect source tree, which was not given"
  --unset=SPIRV_REFLECT_DIR)

# A fake SPIRV-Reflect tree whose header lacks the API the Adapter uses: the default option stays OFF
# with it and an explicit ON is a configure error naming the minimum release. The C file is empty:
# the configure step stops before it is compiled.
set(_fake_reflect "${_terreate_matrix_root}/fake-spirv-reflect-old")
file(MAKE_DIRECTORY "${_fake_reflect}")
file(WRITE "${_fake_reflect}/spirv_reflect.c" "/* fake */\n")
file(WRITE "${_fake_reflect}/spirv_reflect.h" "#ifndef SPIRV_REFLECT_H\n#define SPIRV_REFLECT_H\n#endif\n")
terreate_matrix_spirv_reflect_case(spirv_reflect_adapter_default_with_old_reflect Graphics
  ON OFF ON OFF "-DTERREATE_SPIRV_REFLECT_DIR=${_fake_reflect}"
  OFF DEFAULT_OPTION)
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_old_reflect ON
  "requires SPIRV-Reflect of release vulkan-sdk-1\\.4\\.363\\.0 or newer .*lacks SPV_REFLECT_MODULE_FLAG_NO_COPY"
  "-DTERREATE_SPIRV_REFLECT_DIR=${_fake_reflect}")
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_old_reflect_environment ON
  "requires SPIRV-Reflect of release vulkan-sdk-1\\.4\\.363\\.0 or newer"
  "SPIRV_REFLECT_DIR=${_fake_reflect}")

# SPIRV-Tools: a directory without SPIRV-ToolsConfig.cmake is an error naming the variable ...
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_bad_spirv_tools ON
  "needs SPIRV-ToolsConfig\\.cmake, but TERREATE_SPIRV_TOOLS_DIR does not name a directory that contains it"
  "-DTERREATE_SPIRV_TOOLS_DIR=${_terreate_matrix_root}/no-such-spirv-tools")
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_bad_spirv_tools_environment ON
  "needs SPIRV-ToolsConfig\\.cmake, but SPIRV_TOOLS_DIR does not name a directory that contains it"
  "SPIRV_TOOLS_DIR=${_terreate_matrix_root}/no-such-spirv-tools")
# ... with nothing given the package search decides (made to find nothing here) ...
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_spirv_tools_not_found ON
  "needs the SPIRV-Tools validator"
  --unset=SPIRV_TOOLS_DIR "-DCMAKE_DISABLE_FIND_PACKAGE_SPIRV-Tools=TRUE")
# ... and a package whose libspirv.h lacks the SPIR-V 1.6 validation API is refused.
set(_fake_tools "${_terreate_matrix_root}/fake-spirv-tools-old")
file(MAKE_DIRECTORY "${_fake_tools}" "${_fake_tools}/include/spirv-tools")
file(WRITE "${_fake_tools}/include/spirv-tools/libspirv.h" "/* fake: no validation API */\n")
file(WRITE "${_fake_tools}/SPIRV-ToolsConfig.cmake"
  "if(NOT TARGET SPIRV-Tools-static)\n"
  "  add_library(SPIRV-Tools-static INTERFACE IMPORTED)\n"
  "  set_target_properties(SPIRV-Tools-static PROPERTIES\n"
  "    INTERFACE_INCLUDE_DIRECTORIES \"${_fake_tools}/include\")\n"
  "endif()\n")
terreate_matrix_spirv_reflect_case(spirv_reflect_adapter_default_with_old_spirv_tools Graphics
  ON OFF ON OFF "-DTERREATE_SPIRV_TOOLS_DIR=${_fake_tools}"
  OFF DEFAULT_OPTION)
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_old_spirv_tools ON
  "requires a SPIRV-Tools whose libspirv\\.h declares"
  "-DTERREATE_SPIRV_TOOLS_DIR=${_fake_tools}")
terreate_matrix_expect_spirv_reflect_adapter_error(spirv_reflect_adapter_old_spirv_tools_environment ON
  "requires a SPIRV-Tools whose libspirv\\.h declares"
  "SPIRV_TOOLS_DIR=${_fake_tools}")

# The shaderc shader compiler Adapter (#521): its build input is a shaderc installation (headers and
# the shared library), named by SHADERC_DIR in the project devShell and found by the standard search
# elsewhere (Debian's libshaderc-dev); the matrix never fetches anything. shaderc is linked privately,
# so the cases also check that the Adapter links Graphics (and shaderc) only and that no other component
# sees shaderc. The expectation of this Adapter is ARGV21 and its DEFAULT_OPTION ARGV22 (see above for the
# leading positions); this wrapper names only what the cases below vary.
function(terreate_matrix_shaderc_case name component core platform graphics asset extra expect
         default_option)
  terreate_matrix_case("${name}" "${component}" "${core}" "${platform}" "${graphics}"
    "" "${extra}" "${asset}" "" "" "" "" "" "" "" "" "" "" "" "" "" "${expect}" "${default_option}")
endfunction()

# Core and Graphics (no Asset, no Platform).
terreate_matrix_shaderc_case(adapter_graphics_shaderc AdapterGraphicsShaderc ON OFF ON OFF "" ON "")
# With Asset and Platform too.
terreate_matrix_shaderc_case(adapter_graphics_shaderc_full AdapterGraphicsShaderc ON ON ON "" "" ON "")
# The default of the option follows Graphics and the presence of shaderc: ON with both, OFF without.
terreate_matrix_shaderc_case(shaderc_adapter_default_on AdapterGraphicsShaderc
  ON OFF ON OFF "" ON DEFAULT_OPTION)
terreate_matrix_shaderc_case(shaderc_adapter_default_without_graphics Core
  ON OFF OFF OFF "" OFF DEFAULT_OPTION)
terreate_matrix_shaderc_case(shaderc_adapter_default_without_shaderc Graphics
  ON OFF ON OFF "-DTERREATE_SHADERC_DIR=${_terreate_matrix_root}/no-such-shaderc"
  OFF DEFAULT_OPTION)

# A shaderc installation whose headers lack the API the Adapter uses (and, in another tree, only a
# static archive of the library): the default option stays OFF with it and an explicit ON is a
# configure error. Both trees are fakes: the configure step stops before anything is compiled.
set(_fake_shaderc_old "${_terreate_matrix_root}/fake-shaderc-old")
file(MAKE_DIRECTORY "${_fake_shaderc_old}/include/shaderc" "${_fake_shaderc_old}/lib")
file(WRITE "${_fake_shaderc_old}/include/shaderc/shaderc.hpp" "// fake: no includer, no Vulkan 1.4\n")
file(WRITE "${_fake_shaderc_old}/include/shaderc/shaderc.h" "// fake\n")
file(WRITE "${_fake_shaderc_old}/include/shaderc/env.h" "// fake\n")
file(WRITE "${_fake_shaderc_old}/lib/libshaderc_shared.so" "fake\n")
set(_fake_shaderc_static "${_terreate_matrix_root}/fake-shaderc-static")
file(MAKE_DIRECTORY "${_fake_shaderc_static}/include/shaderc" "${_fake_shaderc_static}/lib")
file(WRITE "${_fake_shaderc_static}/include/shaderc/shaderc.hpp" "// fake\n")
file(WRITE "${_fake_shaderc_static}/lib/libshaderc.a" "fake\n")
terreate_matrix_shaderc_case(shaderc_adapter_default_with_old_shaderc Graphics
  ON OFF ON OFF "-DTERREATE_SHADERC_DIR=${_fake_shaderc_old}" OFF DEFAULT_OPTION)
terreate_matrix_shaderc_case(shaderc_adapter_default_with_static_only_shaderc Graphics
  ON OFF ON OFF "-DTERREATE_SHADERC_DIR=${_fake_shaderc_static}" OFF DEFAULT_OPTION)

# The diagnostics of an unsatisfiable shaderc Adapter request name what is missing. `graphics` is
# whether Graphics is built.
function(terreate_matrix_expect_shaderc_adapter_error name graphics expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME) or -D definitions.
  set(_environment)
  set(_definitions)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _definitions "${_extra}")
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=OFF
    -DTERREATE_BUILD_GEOMETRY=OFF
    -DTERREATE_BUILD_RENDERING=OFF
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=${graphics}
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON
    ${_definitions})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable shaderc Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_shaderc_adapter_error(shaderc_adapter_without_graphics OFF
  "TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON requires TERREATE_BUILD_GRAPHICS=ON")
terreate_matrix_expect_shaderc_adapter_error(shaderc_adapter_without_shaderc ON
  "needs the root of a shaderc installation .* but TERREATE_SHADERC_DIR .* does not contain it"
  "-DTERREATE_SHADERC_DIR=${_terreate_matrix_root}/no-such-shaderc")
terreate_matrix_expect_shaderc_adapter_error(shaderc_adapter_bad_environment ON
  "needs the root of a shaderc installation .* but SHADERC_DIR .* does not contain it"
  "SHADERC_DIR=${_terreate_matrix_root}/no-such-shaderc")
terreate_matrix_expect_shaderc_adapter_error(shaderc_adapter_old_shaderc ON
  "requires shaderc 2025\\.2 or newer .*lack shaderc_env_version_vulkan_1_4"
  "-DTERREATE_SHADERC_DIR=${_fake_shaderc_old}")
terreate_matrix_expect_shaderc_adapter_error(shaderc_adapter_old_shaderc_environment ON
  "requires shaderc 2025\\.2 or newer"
  "SHADERC_DIR=${_fake_shaderc_old}")
terreate_matrix_expect_shaderc_adapter_error(shaderc_adapter_static_only_shaderc ON
  "needs shaderc .* which was not found"
  "-DTERREATE_SHADERC_DIR=${_fake_shaderc_static}")

# The FreeType Adapter (#527): its build input is a FreeType installation (the headers below
# include/freetype2 and the shared library), named by FREETYPE_DIR in the project devShell and found
# by the standard search elsewhere (Debian's libfreetype-dev); the matrix never fetches anything.
# FreeType is linked privately, so the cases also check that the Adapter links Asset (and FreeType)
# only and that no other component sees FreeType. The expectation of this Adapter is ARGV23 and its
# DEFAULT_OPTION ARGV24 (see above for the leading positions); this wrapper names only what the cases
# below vary. The consumer program of the matrix project is built (compiled and linked), not run.
function(terreate_matrix_freetype_case name component core platform graphics asset extra expect
         default_option)
  terreate_matrix_case("${name}" "${component}" "${core}" "${platform}" "${graphics}"
    "" "${extra}" "${asset}" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "${expect}"
    "${default_option}")
endfunction()

# Core and Asset only (no Graphics, no Platform).
terreate_matrix_freetype_case(adapter_asset_freetype AdapterAssetFreetype ON OFF OFF ON "" ON "")
# With Platform and Graphics too.
terreate_matrix_freetype_case(adapter_asset_freetype_full AdapterAssetFreetype ON ON ON ON "" ON "")
# Isolation: a consumer of Asset alone, or of Graphics, in a build that also holds the Adapter links
# no FreeType (the matrix project checks the link properties of every other target).
terreate_matrix_freetype_case(freetype_adapter_asset_only_consumer Asset ON OFF OFF ON "" ON "")
terreate_matrix_freetype_case(freetype_adapter_graphics_consumer Graphics ON OFF ON ON "" ON "")
# The default of the option follows Asset and the presence of FreeType: ON with both, OFF without.
terreate_matrix_freetype_case(freetype_adapter_default_on AdapterAssetFreetype
  ON OFF OFF ON "" ON DEFAULT_OPTION)
terreate_matrix_freetype_case(freetype_adapter_default_without_asset Core
  ON OFF OFF OFF "" OFF DEFAULT_OPTION)
terreate_matrix_freetype_case(freetype_adapter_default_without_freetype Asset
  ON OFF OFF ON "-DTERREATE_FREETYPE_DIR=${_terreate_matrix_root}/no-such-freetype"
  OFF DEFAULT_OPTION)

# FreeType installations that cannot be used. Fakes: the configure step stops before anything is
# compiled. `old` holds a header that says 2.13.2 (one patch release below the minimum) and a shared
# library, `static` holds only a static archive (and a header that is new enough), `good` is
# sufficient on paper and is used only where a case fails before the build.
function(terreate_matrix_fake_freetype root major minor patch library)
  file(MAKE_DIRECTORY "${root}/include/freetype2/freetype" "${root}/lib")
  file(WRITE "${root}/include/freetype2/ft2build.h" "// fake\n")
  file(WRITE "${root}/include/freetype2/freetype/freetype.h"
    "#define FREETYPE_MAJOR ${major}\n#define FREETYPE_MINOR ${minor}\n#define FREETYPE_PATCH ${patch}\n")
  file(WRITE "${root}/lib/${library}" "fake\n")
endfunction()
set(_fake_freetype_old "${_terreate_matrix_root}/fake-freetype-old")
terreate_matrix_fake_freetype("${_fake_freetype_old}" 2 13 2 libfreetype.so)
set(_fake_freetype_static "${_terreate_matrix_root}/fake-freetype-static")
terreate_matrix_fake_freetype("${_fake_freetype_static}" 2 14 0 libfreetype.a)
set(_fake_freetype_good "${_terreate_matrix_root}/fake-freetype-good")
terreate_matrix_fake_freetype("${_fake_freetype_good}" 2 13 3 libfreetype.so)
terreate_matrix_freetype_case(freetype_adapter_default_with_old_freetype Asset
  ON OFF OFF ON "-DTERREATE_FREETYPE_DIR=${_fake_freetype_old}" OFF DEFAULT_OPTION)
terreate_matrix_freetype_case(freetype_adapter_default_with_static_only_freetype Asset
  ON OFF OFF ON "-DTERREATE_FREETYPE_DIR=${_fake_freetype_static}" OFF DEFAULT_OPTION)
terreate_matrix_freetype_case(freetype_adapter_default_with_wrong_directory Asset
  ON OFF OFF ON "-DTERREATE_FREETYPE_DIR=${_terreate_matrix_root}/no-such-freetype"
  OFF DEFAULT_OPTION)

# The diagnostics of an unsatisfiable FreeType Adapter request name what is missing. `asset` is
# whether Asset is built.
function(terreate_matrix_expect_freetype_adapter_error name asset expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME) or -D definitions.
  set(_environment)
  set(_definitions)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _definitions "${_extra}")
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON
    -DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF
    ${_definitions})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable FreeType Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_freetype_adapter_error(freetype_adapter_without_asset OFF
  "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_without_freetype ON
  "needs the root of a FreeType installation .* but TERREATE_FREETYPE_DIR .* does not contain it"
  "-DTERREATE_FREETYPE_DIR=${_terreate_matrix_root}/no-such-freetype")
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_bad_environment ON
  "needs the root of a FreeType installation .* but FREETYPE_DIR .* does not contain it"
  "FREETYPE_DIR=${_terreate_matrix_root}/no-such-freetype")
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_old_freetype ON
  "requires FreeType 2\\.13\\.3 or newer, but .*version '2\\.13\\.2'"
  "-DTERREATE_FREETYPE_DIR=${_fake_freetype_old}")
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_old_freetype_environment ON
  "requires FreeType 2\\.13\\.3 or newer, but .*version '2\\.13\\.2'"
  "FREETYPE_DIR=${_fake_freetype_old}")
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_static_only_freetype ON
  "needs FreeType .*which was not found"
  "-DTERREATE_FREETYPE_DIR=${_fake_freetype_static}")
# The first value that is set decides: the cache variable beats the environment variable, in both
# directions (a bad cache value is not rescued by a good environment value, and a too old cache value
# is not replaced by a good one).
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_cache_beats_environment_missing ON
  "but TERREATE_FREETYPE_DIR .* does not contain it"
  "-DTERREATE_FREETYPE_DIR=${_terreate_matrix_root}/no-such-freetype"
  "FREETYPE_DIR=${_fake_freetype_good}")
terreate_matrix_expect_freetype_adapter_error(freetype_adapter_cache_beats_environment_old ON
  "requires FreeType 2\\.13\\.3 or newer, but .*version '2\\.13\\.2'"
  "-DTERREATE_FREETYPE_DIR=${_fake_freetype_old}"
  "FREETYPE_DIR=${_fake_freetype_good}")

# The HarfBuzz Adapter (#301): its build input is a HarfBuzz installation (the headers below
# include/harfbuzz and the shared library), named by HARFBUZZ_DIR in the project devShell and found
# by the standard search elsewhere (Debian's libharfbuzz-dev); the matrix never fetches anything.
# HarfBuzz is linked privately, so the cases also check that the Adapter links Asset (and HarfBuzz)
# only and that no other component sees HarfBuzz. The expectation of this Adapter is ARGV26 and its
# DEFAULT_OPTION ARGV27 (see above for the leading positions); this wrapper names only what the cases
# below vary. The consumer program of the matrix project is built (compiled and linked), not run.
function(terreate_matrix_harfbuzz_case name component core platform graphics asset extra expect
         default_option)
  terreate_matrix_case("${name}" "${component}" "${core}" "${platform}" "${graphics}"
    "" "${extra}" "${asset}" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "${expect}"
    "${default_option}")
endfunction()

if(_terreate_harfbuzz_adapter)
# Core and Asset only (no Graphics, no Platform).
terreate_matrix_harfbuzz_case(adapter_asset_harfbuzz AdapterAssetHarfbuzz ON OFF OFF ON "" ON "")
# With Platform and Graphics too.
terreate_matrix_harfbuzz_case(adapter_asset_harfbuzz_full AdapterAssetHarfbuzz ON ON ON ON "" ON "")
# Isolation: a consumer of Asset alone, or of Graphics, in a build that also holds the Adapter links
# no HarfBuzz (the matrix project checks the link properties of every other target).
terreate_matrix_harfbuzz_case(harfbuzz_adapter_asset_only_consumer Asset ON OFF OFF ON "" ON "")
terreate_matrix_harfbuzz_case(harfbuzz_adapter_graphics_consumer Graphics ON OFF ON ON "" ON "")
# The default of the option follows Asset and the presence of HarfBuzz: ON with both, OFF without.
terreate_matrix_harfbuzz_case(harfbuzz_adapter_default_on AdapterAssetHarfbuzz
  ON OFF OFF ON "" ON DEFAULT_OPTION)
endif()
terreate_matrix_harfbuzz_case(harfbuzz_adapter_default_without_asset Core
  ON OFF OFF OFF "" OFF DEFAULT_OPTION)
terreate_matrix_harfbuzz_case(harfbuzz_adapter_default_without_harfbuzz Asset
  ON OFF OFF ON "-DTERREATE_HARFBUZZ_DIR=${_terreate_matrix_root}/no-such-harfbuzz"
  OFF DEFAULT_OPTION)

# HarfBuzz installations that cannot be used. Fakes: the configure step stops before anything is
# compiled. `old` holds a header that says 13.2.0 (one patch release below the minimum) and a shared
# library, `static` holds only a static archive (and a header that is new enough), `good` is
# sufficient on paper and is used only where a case fails before the build.
function(terreate_matrix_fake_harfbuzz root major minor micro library)
  file(MAKE_DIRECTORY "${root}/include/harfbuzz" "${root}/lib")
  file(WRITE "${root}/include/harfbuzz/hb.h" "// fake\n")
  file(WRITE "${root}/include/harfbuzz/hb-version.h"
    "#define HB_VERSION_MAJOR ${major}\n#define HB_VERSION_MINOR ${minor}\n#define HB_VERSION_MICRO ${micro}\n")
  file(WRITE "${root}/lib/${library}" "fake\n")
endfunction()
set(_fake_harfbuzz_old "${_terreate_matrix_root}/fake-harfbuzz-old")
terreate_matrix_fake_harfbuzz("${_fake_harfbuzz_old}" 13 2 0 libharfbuzz.so)
set(_fake_harfbuzz_static "${_terreate_matrix_root}/fake-harfbuzz-static")
terreate_matrix_fake_harfbuzz("${_fake_harfbuzz_static}" 13 3 0 libharfbuzz.a)
set(_fake_harfbuzz_good "${_terreate_matrix_root}/fake-harfbuzz-good")
terreate_matrix_fake_harfbuzz("${_fake_harfbuzz_good}" 13 2 1 libharfbuzz.so)
terreate_matrix_harfbuzz_case(harfbuzz_adapter_default_with_old_harfbuzz Asset
  ON OFF OFF ON "-DTERREATE_HARFBUZZ_DIR=${_fake_harfbuzz_old}" OFF DEFAULT_OPTION)
terreate_matrix_harfbuzz_case(harfbuzz_adapter_default_with_static_only_harfbuzz Asset
  ON OFF OFF ON "-DTERREATE_HARFBUZZ_DIR=${_fake_harfbuzz_static}" OFF DEFAULT_OPTION)
terreate_matrix_harfbuzz_case(harfbuzz_adapter_default_with_wrong_directory Asset
  ON OFF OFF ON "-DTERREATE_HARFBUZZ_DIR=${_terreate_matrix_root}/no-such-harfbuzz"
  OFF DEFAULT_OPTION)

# The diagnostics of an unsatisfiable HarfBuzz Adapter request name what is missing. `asset` is
# whether Asset is built.
function(terreate_matrix_expect_harfbuzz_adapter_error name asset expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME) or -D definitions.
  set(_environment)
  set(_definitions)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _definitions "${_extra}")
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON
    -DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF
    ${_definitions})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable HarfBuzz Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_without_asset OFF
  "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_without_harfbuzz ON
  "needs the root of a HarfBuzz installation .* but TERREATE_HARFBUZZ_DIR .* does not contain it"
  "-DTERREATE_HARFBUZZ_DIR=${_terreate_matrix_root}/no-such-harfbuzz")
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_bad_environment ON
  "needs the root of a HarfBuzz installation .* but HARFBUZZ_DIR .* does not contain it"
  "HARFBUZZ_DIR=${_terreate_matrix_root}/no-such-harfbuzz")
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_old_harfbuzz ON
  "requires HarfBuzz 13\\.2\\.1 or newer, but .*version '13\\.2\\.0'"
  "-DTERREATE_HARFBUZZ_DIR=${_fake_harfbuzz_old}")
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_old_harfbuzz_environment ON
  "requires HarfBuzz 13\\.2\\.1 or newer, but .*version '13\\.2\\.0'"
  "HARFBUZZ_DIR=${_fake_harfbuzz_old}")
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_static_only_harfbuzz ON
  "needs HarfBuzz .*which was not found"
  "-DTERREATE_HARFBUZZ_DIR=${_fake_harfbuzz_static}")
# The first value that is set decides: the cache variable beats the environment variable, in both
# directions (a bad cache value is not rescued by a good environment value, and a too old cache value
# is not replaced by a good one).
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_cache_beats_environment_missing ON
  "but TERREATE_HARFBUZZ_DIR .* does not contain it"
  "-DTERREATE_HARFBUZZ_DIR=${_terreate_matrix_root}/no-such-harfbuzz"
  "HARFBUZZ_DIR=${_fake_harfbuzz_good}")
terreate_matrix_expect_harfbuzz_adapter_error(harfbuzz_adapter_cache_beats_environment_old ON
  "requires HarfBuzz 13\\.2\\.1 or newer, but .*version '13\\.2\\.0'"
  "-DTERREATE_HARFBUZZ_DIR=${_fake_harfbuzz_old}"
  "HARFBUZZ_DIR=${_fake_harfbuzz_good}")
# The ICU Adapter (#561): its build input is an ICU installation (the headers below
# include/unicode and the shared library libicuuc), named by ICU_DIR in the project devShell and found
# by the standard search elsewhere (Debian's libicu-dev); the matrix never fetches anything.
# ICU is linked privately, so the cases also check that the Adapter links Asset (and ICU)
# only and that no other component sees ICU. The expectation of this Adapter is ARGV31 and its
# DEFAULT_OPTION ARGV32 (see above for the leading positions); this wrapper names only what the cases
# below vary. The consumer program of the matrix project is built (compiled and linked), not run.
function(terreate_matrix_icu_case name component core platform graphics asset extra expect
         default_option)
  terreate_matrix_case("${name}" "${component}" "${core}" "${platform}" "${graphics}"
    "" "${extra}" "${asset}" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "" "${expect}"
    "${default_option}")
endfunction()

if(_terreate_icu_adapter)
# Core and Asset only (no Graphics, no Platform).
terreate_matrix_icu_case(adapter_asset_icu AdapterAssetIcu ON OFF OFF ON "" ON "")
# With Platform and Graphics too.
terreate_matrix_icu_case(adapter_asset_icu_full AdapterAssetIcu ON ON ON ON "" ON "")
# Isolation: a consumer of Asset alone, or of Graphics, in a build that also holds the Adapter links
# no ICU (the matrix project checks the link properties of every other target).
terreate_matrix_icu_case(icu_adapter_asset_only_consumer Asset ON OFF OFF ON "" ON "")
terreate_matrix_icu_case(icu_adapter_graphics_consumer Graphics ON OFF ON ON "" ON "")
# The default of the option follows Asset and the presence of ICU: ON with both, OFF without.
terreate_matrix_icu_case(icu_adapter_default_on AdapterAssetIcu
  ON OFF OFF ON "" ON DEFAULT_OPTION)
endif()
terreate_matrix_icu_case(icu_adapter_default_without_asset Core
  ON OFF OFF OFF "" OFF DEFAULT_OPTION)
terreate_matrix_icu_case(icu_adapter_default_without_icu Asset
  ON OFF OFF ON "-DTERREATE_ICU_DIR=${_terreate_matrix_root}/no-such-icu"
  OFF DEFAULT_OPTION)

# ICU installations that cannot be used. Fakes: the configure step stops before anything is
# compiled. `old` holds a header that says 78.2 (one minor release below the minimum) and a shared
# library, `static` holds only a static archive (and a header that is new enough), `good` is
# sufficient on paper and is used only where a case fails before the build.
function(terreate_matrix_fake_icu root major minor library)
  file(MAKE_DIRECTORY "${root}/include/unicode" "${root}/lib")
  file(WRITE "${root}/include/unicode/ubrk.h" "// fake\n")
  file(WRITE "${root}/include/unicode/uvernum.h"
    "#define U_ICU_VERSION_MAJOR_NUM ${major}\n#define U_ICU_VERSION_MINOR_NUM ${minor}\n")
  file(WRITE "${root}/lib/${library}" "fake\n")
endfunction()
set(_fake_icu_old "${_terreate_matrix_root}/fake-icu-old")
terreate_matrix_fake_icu("${_fake_icu_old}" 78 2 libicuuc.so)
set(_fake_icu_static "${_terreate_matrix_root}/fake-icu-static")
terreate_matrix_fake_icu("${_fake_icu_static}" 78 4 libicuuc.a)
set(_fake_icu_good "${_terreate_matrix_root}/fake-icu-good")
terreate_matrix_fake_icu("${_fake_icu_good}" 78 3 libicuuc.so)
terreate_matrix_icu_case(icu_adapter_default_with_old_icu Asset
  ON OFF OFF ON "-DTERREATE_ICU_DIR=${_fake_icu_old}" OFF DEFAULT_OPTION)
terreate_matrix_icu_case(icu_adapter_default_with_static_only_icu Asset
  ON OFF OFF ON "-DTERREATE_ICU_DIR=${_fake_icu_static}" OFF DEFAULT_OPTION)
terreate_matrix_icu_case(icu_adapter_default_with_wrong_directory Asset
  ON OFF OFF ON "-DTERREATE_ICU_DIR=${_terreate_matrix_root}/no-such-icu"
  OFF DEFAULT_OPTION)

# The diagnostics of an unsatisfiable ICU Adapter request name what is missing. `asset` is
# whether Asset is built.
function(terreate_matrix_expect_icu_adapter_error name asset expected_message)
  set(_binary "${_terreate_matrix_root}/${name}")
  # The extra arguments are environment settings (NAME=value, --unset=NAME) or -D definitions.
  set(_environment)
  set(_definitions)
  foreach(_extra IN LISTS ARGN)
    if("${_extra}" MATCHES "^-D")
      list(APPEND _definitions "${_extra}")
    else()
      list(APPEND _environment "${_extra}")
    endif()
  endforeach()
  set(_command "${CMAKE_COMMAND}" -E env ${_environment}
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/matrix-project"
    -B "${_binary}")
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND _command -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND _command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  list(APPEND _command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    -DTERREATE_MATRIX_COMPONENT=Core
    -DTERREATE_BUILD_CORE=ON
    -DTERREATE_BUILD_ASSET=${asset}
    -DTERREATE_BUILD_PLATFORM=OFF
    -DTERREATE_BUILD_GRAPHICS=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF
    -DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF
    -DTERREATE_BUILD_ADAPTER_ASSET_ICU=ON
    -DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF
    ${_definitions})
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  if(_result EQUAL 0)
    message(FATAL_ERROR
      "${name}: the unsatisfiable ICU Adapter request unexpectedly configured")
  endif()
  string(REGEX REPLACE "[ \n]+" " " _diagnostics "${_output} ${_error}")
  if(NOT _diagnostics MATCHES "${expected_message}")
    message(FATAL_ERROR
      "${name}: the diagnostic did not match '${expected_message}':\n${_output}\n${_error}")
  endif()
endfunction()

terreate_matrix_expect_icu_adapter_error(icu_adapter_without_asset OFF
  "TERREATE_BUILD_ADAPTER_ASSET_ICU=ON requires TERREATE_BUILD_ASSET=ON")
terreate_matrix_expect_icu_adapter_error(icu_adapter_without_icu ON
  "needs the root of an ICU installation .* but TERREATE_ICU_DIR .* does not contain it"
  "-DTERREATE_ICU_DIR=${_terreate_matrix_root}/no-such-icu")
terreate_matrix_expect_icu_adapter_error(icu_adapter_bad_environment ON
  "needs the root of an ICU installation .* but ICU_DIR .* does not contain it"
  "ICU_DIR=${_terreate_matrix_root}/no-such-icu")
terreate_matrix_expect_icu_adapter_error(icu_adapter_old_icu ON
  "requires ICU 78\\.3 or newer, but .*version '78\\.2'"
  "-DTERREATE_ICU_DIR=${_fake_icu_old}")
terreate_matrix_expect_icu_adapter_error(icu_adapter_old_icu_environment ON
  "requires ICU 78\\.3 or newer, but .*version '78\\.2'"
  "ICU_DIR=${_fake_icu_old}")
terreate_matrix_expect_icu_adapter_error(icu_adapter_static_only_icu ON
  "needs ICU .*which was not found"
  "-DTERREATE_ICU_DIR=${_fake_icu_static}")
# The first value that is set decides: the cache variable beats the environment variable, in both
# directions (a bad cache value is not rescued by a good environment value, and a too old cache value
# is not replaced by a good one).
terreate_matrix_expect_icu_adapter_error(icu_adapter_cache_beats_environment_missing ON
  "but TERREATE_ICU_DIR .* does not contain it"
  "-DTERREATE_ICU_DIR=${_terreate_matrix_root}/no-such-icu"
  "ICU_DIR=${_fake_icu_good}")
terreate_matrix_expect_icu_adapter_error(icu_adapter_cache_beats_environment_old ON
  "requires ICU 78\\.3 or newer, but .*version '78\\.2'"
  "-DTERREATE_ICU_DIR=${_fake_icu_old}"
  "ICU_DIR=${_fake_icu_good}")
