cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED TERREATE_SOURCE_DIR OR "${TERREATE_SOURCE_DIR}" STREQUAL "")
  message(FATAL_ERROR "TERREATE_SOURCE_DIR is required")
endif()
if(NOT DEFINED TERREATE_PACKAGE_BINARY_ROOT OR
   "${TERREATE_PACKAGE_BINARY_ROOT}" STREQUAL "")
  message(FATAL_ERROR "TERREATE_PACKAGE_BINARY_ROOT is required")
endif()

get_filename_component(_terreate_source_dir "${TERREATE_SOURCE_DIR}" ABSOLUTE)

# The directories the build under test was configured with are passed as
# TERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR, TERREATE_TEST_STB_INCLUDE_DIR and
# TERREATE_TEST_CGLTF_INCLUDE_DIR, TERREATE_TEST_DRACO_DIR, TERREATE_TEST_MESHOPT_DIR, TERREATE_TEST_BASISU_DIR,
# TERREATE_TEST_SPIRV_REFLECT_DIR, TERREATE_TEST_SPIRV_TOOLS_DIR and, when it was named rather than found by a search, TERREATE_TEST_SHADERC_DIR, TERREATE_TEST_FREETYPE_DIR, TERREATE_TEST_HARFBUZZ_DIR and TERREATE_TEST_ICU_DIR. They may come from CMake
# cache variables (a build outside Nix, which has no devShell environment); the cases below
# and their child configures read the environment variables VULKAN_HEADERS_INCLUDE,
# STB_INCLUDE, CGLTF_INCLUDE, DRACO_DIR, MESHOPT_DIR, BASISU_DIR, SPIRV_REFLECT_DIR, SPIRV_TOOLS_DIR, SHADERC_DIR, FREETYPE_DIR, HARFBUZZ_DIR and ICU_DIR, so publish each passed value there. Under Nix
# they are the values the devShell already set.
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
set(_terreate_text_adapter_test_name "package_smoke")
include("${CMAKE_CURRENT_LIST_DIR}/text_adapter_inputs.cmake")
get_filename_component(_terreate_package_binary_root
  "${TERREATE_PACKAGE_BINARY_ROOT}" ABSOLUTE)
set(_terreate_package_root "${_terreate_package_binary_root}/generated")
file(REMOVE_RECURSE "${_terreate_package_root}")
file(MAKE_DIRECTORY "${_terreate_package_root}")

function(terreate_append_generator_and_compiler command_variable)
  if(DEFINED TERREATE_CMAKE_GENERATOR AND
     NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND ${command_variable} -G "${TERREATE_CMAKE_GENERATOR}")
  endif()
  if(DEFINED TERREATE_CXX_COMPILER AND
     NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
    list(APPEND ${command_variable}
      "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
  endif()
  set(${command_variable} "${${command_variable}}" PARENT_SCOPE)
endfunction()

# A consumer of the installed package finds Draco the way it finds GLFW: through the package
# search. When the build under test was given a Draco directory (a private prefix outside Nix),
# hand it to the consumers as `draco_DIR` so that they find the same one; under Nix and on
# Debian the search finds it without a hint.
function(terreate_append_draco_hint command_variable)
  if(DEFINED TERREATE_TEST_DRACO_DIR AND NOT "${TERREATE_TEST_DRACO_DIR}" STREQUAL "")
    list(APPEND ${command_variable} "-Ddraco_DIR:PATH=${TERREATE_TEST_DRACO_DIR}")
  endif()
  set(${command_variable} "${${command_variable}}" PARENT_SCOPE)
endfunction()

# The same for meshoptimizer (#476): a hint as `meshoptimizer_DIR` when the build was given a
# directory, otherwise the package search finds it.
function(terreate_append_meshopt_hint command_variable)
  if(DEFINED TERREATE_TEST_MESHOPT_DIR AND NOT "${TERREATE_TEST_MESHOPT_DIR}" STREQUAL "")
    list(APPEND ${command_variable} "-Dmeshoptimizer_DIR:PATH=${TERREATE_TEST_MESHOPT_DIR}")
  endif()
  set(${command_variable} "${${command_variable}}" PARENT_SCOPE)
endfunction()

# The same for SPIRV-Tools (#262), which only the SPIR-V reflection Adapter's link needs: a hint as
# `SPIRV-Tools_DIR` when the build was given a directory, otherwise the package search finds it.
function(terreate_append_spirv_tools_hint command_variable)
  if(DEFINED TERREATE_TEST_SPIRV_TOOLS_DIR AND NOT "${TERREATE_TEST_SPIRV_TOOLS_DIR}" STREQUAL "")
    list(APPEND ${command_variable} "-DSPIRV-Tools_DIR:PATH=${TERREATE_TEST_SPIRV_TOOLS_DIR}")
  endif()
  set(${command_variable} "${${command_variable}}" PARENT_SCOPE)
endfunction()

function(terreate_assert_install_boundary prefix name)
  foreach(_public_header IN ITEMS
      "include/terreate/core/error.hpp"
      "include/terreate/core/result.hpp"
      "include/terreate/core/diagnostics.hpp")
    if(NOT EXISTS "${prefix}/${_public_header}")
      message(FATAL_ERROR
        "${name} install is missing public Core header: ${_public_header}")
    endif()
  endforeach()

  file(GLOB_RECURSE _installed_paths LIST_DIRECTORIES true "${prefix}/*")
  foreach(_installed_path IN LISTS _installed_paths)
    file(RELATIVE_PATH _installed_relative "${prefix}" "${_installed_path}")
    if("${_installed_relative}" MATCHES "(^|/)(private|detail)(/|$)")
      message(FATAL_ERROR
        "${name} install leaked a private/detail path: ${_installed_relative}")
    endif()
    if("${_installed_relative}" MATCHES
          "\\.(h|hh|hpp|hxx|c|cc|cpp|cxx)$" AND
       NOT "${_installed_relative}" MATCHES
            "^include/terreate/(core/(diagnostics|error|result)|asset/(decode|text_shape|text_bidi|text_bidi_layout|text_caret|text_itemize|text_layout|text_shaper|ibl_data|ibl_error|ibl_sh|ibl_specular|ibl_brdf|font|glyph_atlas|glyph_field|glyph_pack|glyph_outline|compressed_image|compressed_mesh|image_convert|image_cube|image_data|image_process|image_resize|ktx2|mip_chain|mesh_data|model_data|primitives|resource_resolver)|geometry/(geometry_error|vector|matrix|matrix_ops|shapes|bounds|intersection|frustum|cull|ray|pick)|rendering/(rendering_error|transform|view|light|depth_sort|material)|ui/(ui_error|types|node|layout|input|interaction|semantics)|adapter/((asset_image_stb|asset_gltf_cgltf|asset_draco|asset_meshopt)/decoder|asset_basisu/transcoder|graphics_spirv_reflect/reflect|graphics_shaderc/(compiler|messages)|asset_freetype/rasterizer|asset_harfbuzz/shaper|asset_icu/(line_break|bidi))|platform/(runtime|window|events)|integration/(platform_graphics/surface|asset_rendering/(transform|light|material|world)|asset_ui/(asset_ui_error|text_measure)|platform_ui/(platform_ui_error|convert)|rendering_graphics/(mesh_shaders|mesh_draw|pbr_shaders|pbr_draw)|asset_graphics/(upload_submit_hook|mesh_upload|mesh_upload_convenience|image_upload|image_upload_convenience|texture_upload|compressed_image_upload|compressed_image_upload_convenience|glyph_placement|glyph_index|shaped_placement|glyph_atlas_upload|glyph_atlas_upload_convenience|glyph_shaders|glyph_render|ibl_upload|ibl_upload_convenience))|graphics/(allocator|buffer|command_pool|command_buffer|transfer_commands|upload_batch|readback_batch|spirv_binary|shader_module|descriptor_set_layout|descriptor_pool|descriptor_set|descriptor_write|specialization|pipeline_layout|compute_pipeline|graphics_pipeline|pipeline_cache|transient_allocator|pipeline_commands|rendering_commands|completion|submission|retirement|image|image_view|sampler|debug_utils|surface|presentation|swapchain|swapchain_frame|swapchain_retirement|synchronization|barriers|vertex_layout|mesh_draw_info|format_properties|query_pool|memory_statistics|measurement|shader_reflection|shader_compiler|reflection_conversion|device|instance|physical_device))\\.hpp$")
      message(FATAL_ERROR
        "${name} install unexpectedly contains a source/header file: "
        "${_installed_relative}")
    endif()
  endforeach()

  foreach(_forbidden_path IN ITEMS
      "include/error.hpp"
      "include/result.hpp"
      "include/terreate.hpp"
      "include/terreate/error.hpp"
      "include/terreate/result.hpp"
      "include/project/lib.hpp"
      "include/terreate/core.hpp"
      "include/terreate/asset.hpp"
      "include/terreate/geometry.hpp"
      "include/terreate/rendering.hpp"
      "include/terreate/ui.hpp"
      "include/terreate/platform.hpp"
      "include/terreate/graphics.hpp")
    if(EXISTS "${prefix}/${_forbidden_path}")
      message(FATAL_ERROR
        "${name} install contains forbidden compatibility/API header: "
        "${_forbidden_path}")
    endif()
  endforeach()
endfunction()

# `ARGV3` overrides whether Asset is built and installed. Without it Asset is
# installed only in the full configuration, so the Core-only, Platform-only and
# Graphics-only installs keep their meaning. `ARGV4` does the same for Geometry (#326), which is
# independent of Asset. `ARGV5` overrides whether Rendering is built and installed (default: when
# Geometry is, since Rendering defaults to ON and requires Geometry).
# `ARGV6` overrides whether Ui (#299) is built and installed (default: only in the full configuration, like Geometry;
# Ui needs Core only and is independent of Asset, Geometry and Rendering).
function(terreate_package_configure_and_install name platform graphics)
  if(platform AND graphics)
    set(_asset ON)
    set(_geometry ON)
  else()
    set(_asset OFF)
    set(_geometry OFF)
  endif()
  if(NOT "${ARGV3}" STREQUAL "")
    set(_asset "${ARGV3}")
  endif()
  if(NOT "${ARGV4}" STREQUAL "")
    set(_geometry "${ARGV4}")
  endif()
  if(_geometry)
    set(_rendering ON)
  else()
    set(_rendering OFF)
  endif()
  if(NOT "${ARGV5}" STREQUAL "")
    set(_rendering "${ARGV5}")
  endif()
  if(platform AND graphics)
    set(_ui ON)
  else()
    set(_ui OFF)
  endif()
  if(NOT "${ARGV6}" STREQUAL "")
    set(_ui "${ARGV6}")
  endif()
  # The HarfBuzz and ICU Adapters need Asset and the libraries of the build under test (#622).
  set(_harfbuzz_adapter OFF)
  if(_asset AND _terreate_harfbuzz_adapter)
    set(_harfbuzz_adapter ON)
  endif()
  set(_icu_adapter OFF)
  if(_asset AND _terreate_icu_adapter)
    set(_icu_adapter ON)
  endif()
  set(_fixture_build "${_terreate_package_root}/${name}/fixture-build")
  set(_prefix "${_terreate_package_root}/${name}/prefix")
  file(REMOVE_RECURSE "${_fixture_build}" "${_prefix}")
  file(MAKE_DIRECTORY "${_terreate_package_root}/${name}")

  set(_configure_command
    "${CMAKE_COMMAND}"
    -S "${_terreate_source_dir}/tests/cmake/package-project"
    -B "${_fixture_build}")
  terreate_append_generator_and_compiler(_configure_command)
  list(APPEND _configure_command
    "-DTERREATE_SOURCE_DIR:PATH=${_terreate_source_dir}"
    "-DCMAKE_INSTALL_PREFIX:PATH=${_prefix}"
    -DTERREATE_BUILD_CORE=ON
    "-DTERREATE_BUILD_ASSET=${_asset}"
    "-DTERREATE_BUILD_GEOMETRY=${_geometry}"
    "-DTERREATE_BUILD_RENDERING=${_rendering}"
    "-DTERREATE_BUILD_UI=${_ui}"
    "-DTERREATE_BUILD_PLATFORM=${platform}"
    "-DTERREATE_BUILD_GRAPHICS=${graphics}")
  if(platform AND graphics)
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=OFF)
  endif()
  if(_asset AND graphics)
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=OFF)
  endif()
  if(_asset AND _rendering)
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_ASSET_RENDERING=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_ASSET_RENDERING=OFF)
  endif()
  if(_asset AND _ui)
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_ASSET_UI=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_ASSET_UI=OFF)
  endif()
  if(platform AND _ui)
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_PLATFORM_UI=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_PLATFORM_UI=OFF)
  endif()
  if(_rendering AND graphics)
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=OFF)
  endif()
  # The stb_image Adapter (#277) follows Asset here, explicitly; its stb_image.h comes from
  # the project devShell (STB_INCLUDE), which is a build input of the fixture only.
  if(_asset)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF)
  endif()
  # The cgltf Adapter (#278) too; its cgltf.h comes from the project devShell (CGLTF_INCLUDE).
  if(_asset)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF)
  endif()
  # The Draco Adapter (#475) too; Draco comes from the project devShell (DRACO_DIR). Unlike
  # stb_image and cgltf it is a compiled library the installed package finds again.
  if(_asset)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF)
  endif()
  # The meshoptimizer Adapter (#476) too; meshoptimizer comes from the project devShell
  # (MESHOPT_DIR) and, like Draco, is a compiled library the installed package finds again.
  if(_asset)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF)
  endif()
  # The Basis Universal Adapter (#325) too; its source tree comes from the project devShell
  # (BASISU_DIR) and is compiled into the Adapter, so the installed package needs nothing from it.
  if(_asset)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF)
  endif()
  # The SPIR-V reflection Adapter (#262) follows Graphics; its SPIRV-Reflect tree and SPIRV-Tools
  # come from the project devShell (SPIRV_REFLECT_DIR, SPIRV_TOOLS_DIR). SPIRV-Reflect is compiled
  # into the Adapter; SPIRV-Tools is a compiled library the installed package finds again.
  if(graphics)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF)
  endif()
  # The shaderc Adapter (#521) follows Graphics too; shaderc comes from the project devShell
  # (SHADERC_DIR) or the standard search. It is a compiled shared library the installed package
  # finds again.
  if(graphics)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF)
  endif()
  # The FreeType Adapter (#527) follows Asset; FreeType comes from the project devShell
  # (FREETYPE_DIR) or the standard search. It is a compiled shared library the installed package
  # finds again, never installs and never names by a build path.
  if(_asset)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF)
  endif()
  # The HarfBuzz Adapter (#301) follows Asset too; HarfBuzz comes from the project devShell
  # (HARFBUZZ_DIR) or the standard search. It is a compiled shared library the installed package
  # finds again, never installs and never names by a build path.
  if(_harfbuzz_adapter)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF)
  endif()
  # The ICU Adapter (#561) follows Asset too; ICU comes from the project devShell (ICU_DIR) or the
  # standard search. It is a compiled shared library the installed package finds again, never
  # installs and never names by a build path.
  if(_icu_adapter)
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_ICU=ON)
  else()
    list(APPEND _configure_command -DTERREATE_BUILD_ADAPTER_ASSET_ICU=OFF)
  endif()

  execute_process(
    COMMAND ${_configure_command}
    RESULT_VARIABLE _configure_result
    OUTPUT_VARIABLE _configure_output
    ERROR_VARIABLE _configure_error)
  if(NOT _configure_result EQUAL 0)
    message(FATAL_ERROR
      "${name} package fixture configuration failed\n"
      "${_configure_output}\n${_configure_error}")
  endif()

  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_fixture_build}"
    RESULT_VARIABLE _build_result
    OUTPUT_VARIABLE _build_output
    ERROR_VARIABLE _build_error)
  if(NOT _build_result EQUAL 0)
    message(FATAL_ERROR
      "${name} package fixture build failed\n"
      "${_build_output}\n${_build_error}")
  endif()

  execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${_fixture_build}"
    RESULT_VARIABLE _install_result
    OUTPUT_VARIABLE _install_output
    ERROR_VARIABLE _install_error)
  if(NOT _install_result EQUAL 0)
    message(FATAL_ERROR
      "${name} package fixture install failed\n"
      "${_install_output}\n${_install_error}")
  endif()

  terreate_assert_install_boundary("${_prefix}" "${name}")
  if(_asset)
    foreach(_asset_header IN ITEMS decode text_shape text_bidi text_bidi_layout text_caret text_itemize text_layout text_shaper ibl_data ibl_error ibl_sh ibl_specular ibl_brdf font glyph_atlas glyph_field glyph_pack glyph_outline compressed_image compressed_mesh image_convert image_cube image_data image_process image_resize ktx2 mip_chain mesh_data model_data primitives resource_resolver)
      if(NOT EXISTS "${_prefix}/include/terreate/asset/${_asset_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Asset ${_asset_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/asset")
    message(FATAL_ERROR "${name} install has Asset headers although Asset is not built")
  endif()
  if(_geometry)
    foreach(_geometry_header IN ITEMS geometry_error vector matrix matrix_ops shapes bounds intersection frustum cull ray pick)
      if(NOT EXISTS "${_prefix}/include/terreate/geometry/${_geometry_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Geometry ${_geometry_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/geometry")
    message(FATAL_ERROR "${name} install has Geometry headers although Geometry is not built")
  endif()
  if(_rendering)
    foreach(_rendering_header IN ITEMS rendering_error transform view light)
      if(NOT EXISTS "${_prefix}/include/terreate/rendering/${_rendering_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Rendering ${_rendering_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/rendering")
    message(FATAL_ERROR "${name} install has Rendering headers although Rendering is not built")
  endif()
  if(_ui)
    foreach(_ui_header IN ITEMS ui_error types node layout input interaction semantics)
      if(NOT EXISTS "${_prefix}/include/terreate/ui/${_ui_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Ui ${_ui_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/ui")
    message(FATAL_ERROR "${name} install has Ui headers although Ui is not built")
  endif()
  if(platform)
    foreach(_resource IN ITEMS runtime window events)
      if(NOT EXISTS "${_prefix}/include/terreate/platform/${_resource}.hpp")
        message(FATAL_ERROR "${name} install is missing public Platform ${_resource} header")
      endif()
    endforeach()
  endif()
  if(platform AND graphics)
    if(NOT EXISTS "${_prefix}/include/terreate/integration/platform_graphics/surface.hpp")
      message(FATAL_ERROR "${name} install is missing the public Integration surface header")
    endif()
  elseif(EXISTS "${_prefix}/include/terreate/integration/platform_graphics")
    message(FATAL_ERROR "${name} install has Platform-Graphics headers without both dependencies")
  endif()
  if(_asset AND graphics)
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/mesh_upload.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics mesh_upload header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/image_upload.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics image_upload header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/mesh_upload_convenience.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics mesh_upload_convenience header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/image_upload_convenience.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics image_upload_convenience header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/texture_upload.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics texture_upload header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/compressed_image_upload.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics compressed_image_upload header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics compressed_image_upload_convenience header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/glyph_placement.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics glyph_placement header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/glyph_index.hpp")
      message(FATAL_ERROR "${name} install is missing the public Asset-Graphics glyph_index header")
    endif()
    foreach(_glyph_upload_header IN ITEMS shaped_placement glyph_atlas_upload glyph_atlas_upload_convenience glyph_shaders glyph_render ibl_upload ibl_upload_convenience)
      if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_graphics/${_glyph_upload_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Asset-Graphics ${_glyph_upload_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/integration/asset_graphics")
    message(FATAL_ERROR "${name} install has Asset-Graphics headers without both dependencies")
  endif()
  if(_asset AND _rendering)
    foreach(_asset_rendering_header IN ITEMS transform light material world)
      if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_rendering/${_asset_rendering_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Asset-Rendering ${_asset_rendering_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/integration/asset_rendering")
    message(FATAL_ERROR "${name} install has Asset-Rendering headers without both dependencies")
  endif()
  if(_asset AND _ui)
    foreach(_asset_ui_header IN ITEMS asset_ui_error text_measure)
      if(NOT EXISTS "${_prefix}/include/terreate/integration/asset_ui/${_asset_ui_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Asset-Ui ${_asset_ui_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/integration/asset_ui")
    message(FATAL_ERROR "${name} install has Asset-Ui headers without both dependencies")
  endif()
  if(platform AND _ui)
    foreach(_platform_ui_header IN ITEMS platform_ui_error convert)
      if(NOT EXISTS "${_prefix}/include/terreate/integration/platform_ui/${_platform_ui_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Platform-Ui ${_platform_ui_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/integration/platform_ui")
    message(FATAL_ERROR "${name} install has Platform-Ui headers without both dependencies")
  endif()
  if(_rendering AND graphics)
    foreach(_rendering_graphics_header IN ITEMS mesh_shaders mesh_draw pbr_shaders pbr_draw)
      if(NOT EXISTS "${_prefix}/include/terreate/integration/rendering_graphics/${_rendering_graphics_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public Rendering-Graphics ${_rendering_graphics_header} header")
      endif()
    endforeach()
    if(NOT EXISTS "${_prefix}/include/terreate/graphics/mesh_draw_info.hpp")
      message(FATAL_ERROR "${name} install is missing the public Graphics mesh_draw_info header")
    endif()
  elseif(EXISTS "${_prefix}/include/terreate/integration/rendering_graphics")
    message(FATAL_ERROR "${name} install has Rendering-Graphics headers without both dependencies")
  endif()
  if(_asset)
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_image_stb/decoder.hpp")
      message(FATAL_ERROR "${name} install is missing the public stb_image Adapter decoder header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_gltf_cgltf/decoder.hpp")
      message(FATAL_ERROR "${name} install is missing the public cgltf Adapter decoder header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_draco/decoder.hpp")
      message(FATAL_ERROR "${name} install is missing the public Draco Adapter decoder header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_meshopt/decoder.hpp")
      message(FATAL_ERROR "${name} install is missing the public meshoptimizer Adapter decoder header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_basisu/transcoder.hpp")
      message(FATAL_ERROR "${name} install is missing the public Basis Universal Adapter transcoder header")
    endif()
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_freetype/rasterizer.hpp")
      message(FATAL_ERROR "${name} install is missing the public FreeType Adapter rasterizer header")
    endif()
    if(_harfbuzz_adapter)
      if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_harfbuzz/shaper.hpp")
        message(FATAL_ERROR "${name} install is missing the public HarfBuzz Adapter shaper header")
      endif()
    elseif(EXISTS "${_prefix}/include/terreate/adapter/asset_harfbuzz")
      message(FATAL_ERROR "${name} install has HarfBuzz Adapter headers although the Adapter is off")
    endif()
    if(_icu_adapter)
      if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_icu/line_break.hpp")
        message(FATAL_ERROR "${name} install is missing the public ICU Adapter line break header")
      endif()
      if(NOT EXISTS "${_prefix}/include/terreate/adapter/asset_icu/bidi.hpp")
        message(FATAL_ERROR "${name} install is missing the public ICU Adapter bidi header")
      endif()
    elseif(EXISTS "${_prefix}/include/terreate/adapter/asset_icu")
      message(FATAL_ERROR "${name} install has ICU Adapter headers although the Adapter is off")
    endif()
  else()
    file(GLOB _asset_adapter_dirs "${_prefix}/include/terreate/adapter/asset_*")
    if(_asset_adapter_dirs)
      message(FATAL_ERROR "${name} install has Asset Adapter headers without Asset")
    endif()
  endif()
  if(graphics)
    if(NOT EXISTS "${_prefix}/include/terreate/adapter/graphics_spirv_reflect/reflect.hpp")
      message(FATAL_ERROR "${name} install is missing the public SPIR-V reflection Adapter reflect header")
    endif()
  elseif(EXISTS "${_prefix}/include/terreate/adapter/graphics_spirv_reflect")
    message(FATAL_ERROR "${name} install has SPIR-V reflection Adapter headers without Graphics")
  endif()
  if(graphics)
    foreach(_shaderc_header IN ITEMS compiler messages)
      if(NOT EXISTS "${_prefix}/include/terreate/adapter/graphics_shaderc/${_shaderc_header}.hpp")
        message(FATAL_ERROR "${name} install is missing the public shaderc Adapter ${_shaderc_header} header")
      endif()
    endforeach()
  elseif(EXISTS "${_prefix}/include/terreate/adapter/graphics_shaderc")
    message(FATAL_ERROR "${name} install has shaderc Adapter headers without Graphics")
  endif()
  # shaderc (#521) is a compiled library the Adapter links: its headers and libraries are not
  # installed by Terreate, and no public header includes them.
  if(EXISTS "${_prefix}/include/shaderc")
    message(FATAL_ERROR "${name} install contains shaderc headers")
  endif()
  file(GLOB_RECURSE _installed_shaderc_files "${_prefix}/*libshaderc*" "${_prefix}/*/shaderc.h" "${_prefix}/*/shaderc.hpp")
  if(_installed_shaderc_files)
    message(FATAL_ERROR "${name} install contains shaderc files: ${_installed_shaderc_files}")
  endif()
  # FreeType (#527) is a compiled library the Adapter links: its headers and libraries are not
  # installed by Terreate, and no public header includes them. (The Adapter's own names contain
  # `freetype`, so the check is for FreeType's file names and directories, not for the word.)
  if(EXISTS "${_prefix}/include/freetype" OR EXISTS "${_prefix}/include/freetype2" OR
     EXISTS "${_prefix}/include/ft2build.h")
    message(FATAL_ERROR "${name} install contains FreeType headers")
  endif()
  file(GLOB_RECURSE _installed_freetype_files "${_prefix}/*libfreetype*" "${_prefix}/*/ft2build.h"
    "${_prefix}/*/freetype/freetype.h" "${_prefix}/*/FreetypeConfig.cmake")
  if(_installed_freetype_files)
    message(FATAL_ERROR "${name} install contains FreeType files: ${_installed_freetype_files}")
  endif()
  # The build's FreeType (its library and its include directory), as the configure step printed them
  # ("FreeType: <library> (headers <dir>; ...)"), must appear in no package file below.
  set(_build_freetype_paths)
  if(_configure_output MATCHES "FreeType: ([^ \n]+) \\(headers ([^;\n]+);")
    list(APPEND _build_freetype_paths "${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
  endif()
  if(_asset AND NOT _build_freetype_paths)
    message(FATAL_ERROR "${name} fixture configure did not report the FreeType it used")
  endif()
  # HarfBuzz (#301) is a compiled library the Adapter links: its headers and libraries are not
  # installed by Terreate, and no public header includes them. (The Adapter's own names contain
  # `harfbuzz`, so the check is for HarfBuzz's file names and directories, not for the word.)
  if(EXISTS "${_prefix}/include/harfbuzz" OR EXISTS "${_prefix}/include/hb.h")
    message(FATAL_ERROR "${name} install contains HarfBuzz headers")
  endif()
  file(GLOB_RECURSE _installed_harfbuzz_files "${_prefix}/*libharfbuzz*" "${_prefix}/*/hb.h"
    "${_prefix}/*/hb-version.h" "${_prefix}/*/harfbuzz/hb.h" "${_prefix}/*/harfbuzz-config.cmake")
  if(_installed_harfbuzz_files)
    message(FATAL_ERROR "${name} install contains HarfBuzz files: ${_installed_harfbuzz_files}")
  endif()
  # The build's HarfBuzz (its library and its include directory), as the configure step printed them
  # ("HarfBuzz: <library> (headers <dir>; ...)"), must appear in no package file below.
  set(_build_harfbuzz_paths)
  if(_configure_output MATCHES "HarfBuzz: ([^ \n]+) \\(headers ([^;\n]+);")
    list(APPEND _build_harfbuzz_paths "${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
  endif()
  if(_harfbuzz_adapter AND NOT _build_harfbuzz_paths)
    message(FATAL_ERROR "${name} fixture configure did not report the HarfBuzz it used")
  endif()
  # ICU (#561) is a compiled library the Adapter links: its headers and libraries are not
  # installed by Terreate, and no public header includes them. (The Adapter's own names contain
  # `icu`, so the check is for ICU's file names and directories, not for the word.)
  if(EXISTS "${_prefix}/include/unicode")
    message(FATAL_ERROR "${name} install contains ICU headers")
  endif()
  file(GLOB_RECURSE _installed_icu_files "${_prefix}/*libicu*" "${_prefix}/*/unicode/ubrk.h"
    "${_prefix}/*/unicode/uvernum.h" "${_prefix}/*/icu-config.cmake")
  if(_installed_icu_files)
    message(FATAL_ERROR "${name} install contains ICU files: ${_installed_icu_files}")
  endif()
  # The build's ICU (its library and its include directory), as the configure step printed them
  # ("ICU: <library> (headers <dir>; ...)"), must appear in no package file below.
  set(_build_icu_paths)
  if(_configure_output MATCHES "ICU: ([^ \n]+) \\(headers ([^;\n]+);")
    list(APPEND _build_icu_paths "${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
  endif()
  if(_icu_adapter AND NOT _build_icu_paths)
    message(FATAL_ERROR "${name} fixture configure did not report the ICU it used")
  endif()
  # stb_image is a build input of the Adapter's static library, never installed and never
  # named by the package: no stb header in the install tree, and no package file that refers
  # to it (by header, by variable or by its Nix store path).
  file(GLOB_RECURSE _installed_stb "${_prefix}/*stb_image*")
  if(_installed_stb)
    message(FATAL_ERROR "${name} install contains stb_image files: ${_installed_stb}")
  endif()
  # The same for cgltf (#278): its header is a build input of the Adapter's static library, never
  # installed and never named by the package. (The Adapter's own names contain `cgltf`, so the
  # check is for the header and the build variables.)
  file(GLOB_RECURSE _installed_cgltf "${_prefix}/*/cgltf.h" "${_prefix}/*/cgltf_write.h")
  if(_installed_cgltf)
    message(FATAL_ERROR "${name} install contains cgltf files: ${_installed_cgltf}")
  endif()
  # Draco (#475) is a compiled library the Adapter links: its headers and libraries are not
  # installed by Terreate, and no public header includes them.
  if(EXISTS "${_prefix}/include/draco")
    message(FATAL_ERROR "${name} install contains Draco headers")
  endif()
  file(GLOB_RECURSE _installed_draco_files "${_prefix}/*libdraco*" "${_prefix}/*draco_types.h")
  if(_installed_draco_files)
    message(FATAL_ERROR "${name} install contains Draco files: ${_installed_draco_files}")
  endif()
  # meshoptimizer (#476) likewise: a compiled library, not installed by Terreate, and no public
  # header includes it.
  file(GLOB_RECURSE _installed_meshopt_files "${_prefix}/*libmeshoptimizer*" "${_prefix}/*/meshoptimizer.h")
  if(_installed_meshopt_files)
    message(FATAL_ERROR "${name} install contains meshoptimizer files: ${_installed_meshopt_files}")
  endif()
  # Basis Universal (#325) is compiled into the Adapter: its sources and headers are not installed
  # by Terreate and no public header includes them.
  file(GLOB_RECURSE _installed_basisu_files "${_prefix}/*/basisu_transcoder*" "${_prefix}/*/zstd.h" "${_prefix}/*/zstddeclib.c")
  if(_installed_basisu_files)
    message(FATAL_ERROR "${name} install contains Basis Universal files: ${_installed_basisu_files}")
  endif()
  # SPIRV-Reflect (#262) is compiled into the Adapter and SPIRV-Tools is a compiled library: neither
  # is installed by Terreate, and no public header includes either.
  file(GLOB_RECURSE _installed_spirv_files "${_prefix}/*/spirv_reflect.*" "${_prefix}/*/libspirv.h"
    "${_prefix}/*/libSPIRV-Tools*" "${_prefix}/*/libspirv-reflect*")
  if(_installed_spirv_files)
    message(FATAL_ERROR "${name} install contains SPIRV-Reflect or SPIRV-Tools files: ${_installed_spirv_files}")
  endif()
  file(GLOB_RECURSE _installed_headers "${_prefix}/include/*.hpp")
  foreach(_installed_header IN LISTS _installed_headers)
    file(READ "${_installed_header}" _installed_header_contents)
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"](spirv_reflect|spirv-tools|spirv/|spirv\\.h)")
      message(FATAL_ERROR "${name} public header includes a SPIRV-Reflect or SPIRV-Tools header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"]shaderc/")
      message(FATAL_ERROR "${name} public header includes a shaderc header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*([<\"](ft2build\\.h|freetype/)|FT_[A-Z0-9_]+_H)")
      message(FATAL_ERROR "${name} public header includes a FreeType header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"](hb\\.h|hb-[a-z0-9-]*\\.h|harfbuzz/)")
      message(FATAL_ERROR "${name} public header includes a HarfBuzz header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"]unicode/")
      message(FATAL_ERROR "${name} public header includes an ICU header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"]draco/")
      message(FATAL_ERROR "${name} public header includes a Draco header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"]meshoptimizer")
      message(FATAL_ERROR "${name} public header includes a meshoptimizer header: ${_installed_header}")
    endif()
    if("${_installed_header_contents}" MATCHES "#include[ \t]*[<\"]basisu")
      message(FATAL_ERROR "${name} public header includes a Basis Universal header: ${_installed_header}")
    endif()
  endforeach()
  file(GLOB_RECURSE _installed_cmake_files "${_prefix}/*.cmake")
  foreach(_installed_cmake_file IN LISTS _installed_cmake_files)
    file(READ "${_installed_cmake_file}" _installed_cmake_contents)
    if("${_installed_cmake_contents}" MATCHES "stb_image|STB_INCLUDE|TERREATE_STB|stb-[0-9]")
      message(FATAL_ERROR
        "${name} package file refers to stb_image: ${_installed_cmake_file}")
    endif()
    if("${_installed_cmake_contents}" MATCHES "cgltf\\.h|CGLTF_INCLUDE|TERREATE_CGLTF")
      message(FATAL_ERROR
        "${name} package file refers to the cgltf header: ${_installed_cmake_file}")
    endif()
    # The package may name the Draco target (it links it) but never the build's Draco paths.
    if("${_installed_cmake_contents}" MATCHES "DRACO_DIR|TERREATE_DRACO|draco-config|draco-[0-9]|/draco/")
      message(FATAL_ERROR
        "${name} package file refers to the build's Draco: ${_installed_cmake_file}")
    endif()
    # The same for meshoptimizer: the target name is fine, the build's paths are not.
    if("${_installed_cmake_contents}" MATCHES "MESHOPT_DIR|TERREATE_MESHOPT|meshoptimizerConfig|meshoptimizer-[0-9]|lib/cmake/meshoptimizer")
      message(FATAL_ERROR
        "${name} package file refers to the build's meshoptimizer: ${_installed_cmake_file}")
    endif()
    # Basis Universal is compiled into the Adapter: the package names none of it, not even a target.
    if("${_installed_cmake_contents}" MATCHES "BASISU_DIR|TERREATE_BASISU|basisu_transcoder|zstddeclib|basis_universal|BASISD_")
      message(FATAL_ERROR
        "${name} package file refers to Basis Universal: ${_installed_cmake_file}")
    endif()
    # SPIRV-Reflect is compiled into the Adapter: the package names none of it as a dependency, not a build
    # variable. (SPIRV-Tools-static may be named: the Adapter links it, like meshoptimizer's target.)
    if("${_installed_cmake_contents}" MATCHES "SPIRV_REFLECT_DIR|TERREATE_SPIRV_REFLECT|spirv_reflect\\.[ch]|SPV_REFLECT|terreate_spirv_reflect_backend")
      message(FATAL_ERROR
        "${name} package file refers to SPIRV-Reflect: ${_installed_cmake_file}")
    endif()
    if("${_installed_cmake_contents}" MATCHES "SPIRV_TOOLS_DIR|TERREATE_SPIRV_TOOLS|SPIRV-ToolsConfig|lib/cmake/SPIRV-Tools")
      message(FATAL_ERROR
        "${name} package file refers to the build's SPIRV-Tools: ${_installed_cmake_file}")
    endif()
    # shaderc is found again by the consumer (a root it names, or the standard search): the package
    # may name the imported target, never the build's shaderc paths.
    if(DEFINED TERREATE_TEST_SHADERC_DIR AND NOT "${TERREATE_TEST_SHADERC_DIR}" STREQUAL "")
      string(FIND "${_installed_cmake_contents}" "${TERREATE_TEST_SHADERC_DIR}" _shaderc_build_path)
      if(NOT _shaderc_build_path EQUAL -1)
        message(FATAL_ERROR
          "${name} package file refers to the build's shaderc: ${_installed_cmake_file}")
      endif()
    endif()
    if("${_installed_cmake_contents}" MATCHES "libshaderc[a-z_]*\\.(a|so)")
      message(FATAL_ERROR
        "${name} package file names a shaderc library file: ${_installed_cmake_file}")
    endif()
    # FreeType is found again by the consumer the same way: the package may name the imported target
    # terreate_freetype_backend, never the build's FreeType paths (the root the test named, the
    # library or the include directory the build used) nor a FreeType library file.
    foreach(_build_freetype_path IN LISTS _build_freetype_paths TERREATE_TEST_FREETYPE_DIR)
      if(NOT "${_build_freetype_path}" STREQUAL "")
        string(FIND "${_installed_cmake_contents}" "${_build_freetype_path}" _freetype_build_path)
        if(NOT _freetype_build_path EQUAL -1)
          message(FATAL_ERROR
            "${name} package file refers to the build's FreeType (${_build_freetype_path}): ${_installed_cmake_file}")
        endif()
      endif()
    endforeach()
    if("${_installed_cmake_contents}" MATCHES "libfreetype[a-z_0-9.]*\\.(a|so)")
      message(FATAL_ERROR
        "${name} package file names a FreeType library file: ${_installed_cmake_file}")
    endif()
    # HarfBuzz is found again by the consumer the same way: the package may name the imported target
    # terreate_harfbuzz_backend, never the build's HarfBuzz paths (the root the test named, the
    # library or the include directory the build used) nor a HarfBuzz library file.
    foreach(_build_harfbuzz_path IN LISTS _build_harfbuzz_paths TERREATE_TEST_HARFBUZZ_DIR)
      if(NOT "${_build_harfbuzz_path}" STREQUAL "")
        string(FIND "${_installed_cmake_contents}" "${_build_harfbuzz_path}" _harfbuzz_build_path)
        if(NOT _harfbuzz_build_path EQUAL -1)
          message(FATAL_ERROR
            "${name} package file refers to the build's HarfBuzz (${_build_harfbuzz_path}): ${_installed_cmake_file}")
        endif()
      endif()
    endforeach()
    if("${_installed_cmake_contents}" MATCHES "libharfbuzz[a-z_0-9.-]*\\.(a|so)")
      message(FATAL_ERROR
        "${name} package file names a HarfBuzz library file: ${_installed_cmake_file}")
    endif()
    # ICU is found again by the consumer the same way: the package may name the imported target
    # terreate_icu_backend, never the build's ICU paths (the root the test named, the
    # library or the include directory the build used) nor an ICU library file.
    foreach(_build_icu_path IN LISTS _build_icu_paths TERREATE_TEST_ICU_DIR)
      if(NOT "${_build_icu_path}" STREQUAL "")
        string(FIND "${_installed_cmake_contents}" "${_build_icu_path}" _icu_build_path)
        if(NOT _icu_build_path EQUAL -1)
          message(FATAL_ERROR
            "${name} package file refers to the build's ICU (${_build_icu_path}): ${_installed_cmake_file}")
        endif()
      endif()
    endforeach()
    if("${_installed_cmake_contents}" MATCHES "libicu[a-z_0-9.-]*\\.(a|so)")
      message(FATAL_ERROR
        "${name} package file names an ICU library file: ${_installed_cmake_file}")
    endif()
  endforeach()
  if(graphics)
    foreach(_resource IN ITEMS buffer command_pool command_buffer transfer_commands upload_batch readback_batch spirv_binary shader_module descriptor_set_layout descriptor_pool descriptor_set descriptor_write specialization pipeline_layout compute_pipeline graphics_pipeline pipeline_cache transient_allocator pipeline_commands rendering_commands submission retirement image image_view sampler debug_utils surface presentation swapchain swapchain_frame swapchain_retirement synchronization)
      if(NOT EXISTS "${_prefix}/include/terreate/graphics/${_resource}.hpp")
        message(FATAL_ERROR "${name} install is missing public Graphics ${_resource} header")
      endif()
    endforeach()
    foreach(_resource IN ITEMS shader_reflection shader_compiler reflection_conversion)
      if(NOT EXISTS "${_prefix}/include/terreate/graphics/${_resource}.hpp")
        message(FATAL_ERROR "${name} install is missing public Graphics ${_resource} header")
      endif()
    endforeach()
    # The sibling #257 Completion API is optional in the standalone #263
    # checkout, but MUST be present in an installed combined Wave A package.
    if(EXISTS "${TERREATE_SOURCE_DIR}/modules/graphics/include/terreate/graphics/completion.hpp")
      if(NOT EXISTS "${_prefix}/include/terreate/graphics/completion.hpp")
        message(FATAL_ERROR "${name} install is missing public Graphics completion header")
      endif()
    endif()
  endif()
  set(${name}_PREFIX "${_prefix}" PARENT_SCOPE)
  set(${name}_BUILD_CONFIG_DIR
    "${_fixture_build}/terreate" PARENT_SCOPE)
endfunction()

function(terreate_build_consumer name prefix component source)
  set(_consumer "${_terreate_package_root}/${name}/consumer")
  set(_build "${_terreate_package_root}/${name}/consumer-build")
  file(REMOVE_RECURSE "${_consumer}" "${_build}")
  file(MAKE_DIRECTORY "${_consumer}")
  # `component` may name several components (a list): all are requested and linked.
  set(_link_targets)
  foreach(_component IN LISTS component)
    list(APPEND _link_targets "Terreate::${_component}")
  endforeach()
  string(REPLACE ";" " " _components "${component}")
  string(REPLACE ";" " " _link_targets_text "${_link_targets}")
  # The consumers that decode the Draco fixtures include them.
  file(COPY "${_terreate_source_dir}/tests/draco_fixtures.hpp" DESTINATION "${_consumer}")
  file(COPY "${_terreate_source_dir}/tests/basisu_fixtures.hpp" DESTINATION "${_consumer}")
  file(COPY "${_terreate_source_dir}/tests/spirv_reflect_fixtures.hpp" DESTINATION "${_consumer}")
  file(WRITE "${_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreatePackageConsumer LANGUAGES CXX)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)
set(CMAKE_FIND_PACKAGE_NO_MODULE TRUE)
find_package(Terreate REQUIRED COMPONENTS ]=] "${_components}" [=[)
add_executable(package_consumer main.cpp)
target_link_libraries(package_consumer PRIVATE ]=] "${_link_targets_text}" [=[)
set_target_properties(package_consumer PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF)
]=])
  file(WRITE "${_consumer}/main.cpp" "${source}")

  set(_configure_command
    "${CMAKE_COMMAND}" -S "${_consumer}" -B "${_build}"
    "-DCMAKE_PREFIX_PATH:PATH=${prefix}")
  terreate_append_draco_hint(_configure_command)
  terreate_append_meshopt_hint(_configure_command)
  terreate_append_spirv_tools_hint(_configure_command)
  terreate_append_generator_and_compiler(_configure_command)
  execute_process(
    COMMAND ${_configure_command}
    RESULT_VARIABLE _configure_result
    OUTPUT_VARIABLE _configure_output
    ERROR_VARIABLE _configure_error)
  if(NOT _configure_result EQUAL 0)
    message(FATAL_ERROR
      "${name} consumer configuration failed\n"
      "${_configure_output}\n${_configure_error}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_build}"
    RESULT_VARIABLE _build_result
    OUTPUT_VARIABLE _build_output
    ERROR_VARIABLE _build_error)
  if(NOT _build_result EQUAL 0)
    message(FATAL_ERROR
      "${name} consumer build failed\n"
      "${_build_output}\n${_build_error}")
  endif()
  execute_process(
    COMMAND "${_build}/package_consumer"
    RESULT_VARIABLE _run_result
    OUTPUT_VARIABLE _run_output
    ERROR_VARIABLE _run_error)
  if(NOT _run_result EQUAL 0)
    message(FATAL_ERROR
      "${name} consumer failed at runtime\n"
      "${_run_output}\n${_run_error}")
  endif()
  # An optional fifth argument names the one marker a consumer must print; the
  # per-component checks below are for the large runtime fixtures.
  if(NOT "${ARGV4}" STREQUAL "")
    if(NOT "${_run_output}" MATCHES "${ARGV4}")
      message(FATAL_ERROR
        "${name} consumer did not print the expected marker ${ARGV4}\n"
        "${_run_output}\n${_run_error}")
    endif()
    return()
  endif()
  if("${component}" STREQUAL "Platform" AND
     NOT "${_run_output}" MATCHES "package\\.platform: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed Platform Runtime and Window\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "IntegrationPlatformGraphics" AND
     NOT "${_run_output}" MATCHES "package\\.integration: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed Platform-Graphics Integration\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.descriptor_write: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise installed descriptor writes\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.pipeline_layout_descriptors: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise installed descriptor-referencing pipeline layouts\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.graphics_pipeline: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise installed graphics pipeline creation\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.pipeline_commands: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise installed pipeline command recording\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.rendering_commands: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise installed Dynamic Rendering recording\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.specialization: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise installed specialization constants\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.debug_utils: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed Debug Utils API\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.query_pool: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed query primitives\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.surface: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed Surface API\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.presentation: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed presentation API\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.pipeline_cache: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed explicit pipeline cache hook\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.pipeline_cache_wrapper: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed PipelineCache wrapper\n"
      "${_run_output}\n${_run_error}")
  endif()
  if("${component}" STREQUAL "Graphics" AND
     NOT "${_run_output}" MATCHES "package\\.binding_state: runtime=PASS")
    message(FATAL_ERROR
      "${name} consumer did not exercise the installed explicit binding state\n"
      "${_run_output}\n${_run_error}")
  endif()
endfunction()

function(terreate_expect_compile_failure name source diagnostics)
  set(_consumer "${_terreate_package_root}/all_components/${name}-consumer")
  set(_build "${_terreate_package_root}/all_components/${name}-consumer-build")
  file(REMOVE_RECURSE "${_consumer}" "${_build}")
  file(MAKE_DIRECTORY "${_consumer}")
  file(WRITE "${_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateForgeRegression LANGUAGES CXX)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)
set(CMAKE_FIND_PACKAGE_NO_MODULE TRUE)
find_package(Terreate REQUIRED COMPONENTS Graphics)
add_executable(forge_regression main.cpp)
target_link_libraries(forge_regression PRIVATE Terreate::Graphics)
set_target_properties(forge_regression PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF)
]=])
  file(WRITE "${_consumer}/main.cpp" "${source}")
  set(_configure_command
    "${CMAKE_COMMAND}" -S "${_consumer}" -B "${_build}"
    "-DCMAKE_PREFIX_PATH:PATH=${all_components_PREFIX}")
  terreate_append_generator_and_compiler(_configure_command)
  execute_process(
    COMMAND ${_configure_command}
    RESULT_VARIABLE _configure_result
    OUTPUT_VARIABLE _configure_output
    ERROR_VARIABLE _configure_error)
  if(NOT _configure_result EQUAL 0)
    message(FATAL_ERROR
      "${name} forge regression configuration failed\n"
      "${_configure_output}\n${_configure_error}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${_build}"
    RESULT_VARIABLE _build_result
    OUTPUT_VARIABLE _build_output
    ERROR_VARIABLE _build_error)
  if(_build_result EQUAL 0)
    message(FATAL_ERROR
      "${name} forge regression unexpectedly compiled\n"
      "${_build_output}")
  endif()
  string(TOLOWER "${_build_output}\n${_build_error}" _diagnostics)
  if(NOT _diagnostics MATCHES "${diagnostics}")
    message(FATAL_ERROR
      "${name} forge regression failed for an unexpected reason\n"
      "${_build_output}\n${_build_error}")
  endif()
endfunction()

# The installed package is compatible only within the same MAJOR.MINOR (SameMinorVersion), and only with a
# request that is not newer than the installed version: evaluate the installed version file the way
# find_package does, for the installed version and for neighbours of it.
function(terreate_check_version_compatibility prefix)
  file(GLOB_RECURSE _version_files "${prefix}/*/TerreateConfigVersion.cmake")
  list(LENGTH _version_files _version_file_count)
  if(NOT _version_file_count EQUAL 1)
    message(FATAL_ERROR "expected one installed TerreateConfigVersion.cmake under ${prefix}, found ${_version_file_count}")
  endif()
  list(GET _version_files 0 _version_file)
  file(STRINGS "${_version_file}" _version_line REGEX "^set\\(PACKAGE_VERSION \"[0-9.]+\"\\)")
  if(NOT _version_line MATCHES "PACKAGE_VERSION \"([0-9]+)\\.([0-9]+)\\.([0-9]+)\"")
    message(FATAL_ERROR "cannot read the installed package version from ${_version_file}")
  endif()
  set(_major ${CMAKE_MATCH_1})
  set(_minor ${CMAKE_MATCH_2})
  set(_patch ${CMAKE_MATCH_3})
  math(EXPR _next_patch "${_patch} + 1")
  math(EXPR _next_minor "${_minor} + 1")
  math(EXPR _next_major "${_major} + 1")
  # requested version, expected compatibility
  set(_cases "${_major}.${_minor}.${_patch}=TRUE"
             "${_major}.${_minor}.${_next_patch}=FALSE"
             "${_major}.${_next_minor}.0=FALSE"
             "${_next_major}.0.0=FALSE")
  if(_minor GREATER 0)
    math(EXPR _previous_minor "${_minor} - 1")
    list(APPEND _cases "${_major}.${_previous_minor}.0=FALSE")
  endif()
  foreach(_case IN LISTS _cases)
    string(REPLACE "=" ";" _parts "${_case}")
    list(GET _parts 0 _request)
    list(GET _parts 1 _expected)
    string(REPLACE "." ";" _request_parts "${_request}")
    list(GET _request_parts 0 _request_major)
    list(GET _request_parts 1 _request_minor)
    list(GET _request_parts 2 _request_patch)
    set(_script "${prefix}/version-check.cmake")
    file(WRITE "${_script}"
      "set(PACKAGE_FIND_VERSION ${_request})\n"
      "set(PACKAGE_FIND_VERSION_MAJOR ${_request_major})\n"
      "set(PACKAGE_FIND_VERSION_MINOR ${_request_minor})\n"
      "set(PACKAGE_FIND_VERSION_PATCH ${_request_patch})\n"
      "set(PACKAGE_FIND_VERSION_COUNT 3)\n"
      "include(\"${_version_file}\")\n"
      "message(STATUS \"compatible=\${PACKAGE_VERSION_COMPATIBLE}\")\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -P "${_script}"
      OUTPUT_VARIABLE _version_output ERROR_VARIABLE _version_error RESULT_VARIABLE _version_result)
    file(REMOVE "${_script}")
    if(NOT _version_result EQUAL 0 OR NOT "${_version_output}${_version_error}" MATCHES "compatible=${_expected}")
      message(FATAL_ERROR
        "installed package ${_major}.${_minor}.${_patch}: a request for ${_request} should be "
        "compatible=${_expected}, got: ${_version_output}${_version_error}")
    endif()
  endforeach()
endfunction()

terreate_package_configure_and_install(all_components ON ON)
set(_all_prefix "${all_components_PREFIX}")
terreate_check_version_compatibility("${all_components_PREFIX}")

# BSD-3-Clause requires the notice in redistributions: the license is installed with the package.
file(GLOB_RECURSE _installed_licenses "${all_components_PREFIX}/*/LICENSE")
list(LENGTH _installed_licenses _installed_license_count)
if(NOT _installed_license_count EQUAL 1)
  message(FATAL_ERROR "expected the license installed once under ${all_components_PREFIX}, found ${_installed_license_count}")
endif()
file(STRINGS "${_terreate_source_dir}/LICENSE" _license_first_line LIMIT_COUNT 1)
file(STRINGS "${_installed_licenses}" _installed_first_line LIMIT_COUNT 1)
if(NOT "${_license_first_line}" STREQUAL "BSD 3-Clause License" OR NOT "${_installed_first_line}" STREQUAL "BSD 3-Clause License")
  message(FATAL_ERROR "the license is not the BSD 3-Clause License")
endif()

if(NOT DEFINED ENV{VULKAN_HEADERS_INCLUDE} OR
   "$ENV{VULKAN_HEADERS_INCLUDE}" STREQUAL "")
  message(FATAL_ERROR
    "static Graphics package regression requires an explicit Vulkan-Hpp root")
endif()

file(GLOB_RECURSE _installed_graphics_archives
  "${_all_prefix}/*/libterreate_graphics.a")
list(LENGTH _installed_graphics_archives _installed_graphics_archive_count)
if(NOT _installed_graphics_archive_count EQUAL 1)
  message(FATAL_ERROR
    "installed package did not provide exactly one Graphics archive: "
    "${_installed_graphics_archives}")
endif()
file(GLOB_RECURSE _installed_graphics_shared
  "${_all_prefix}/*/libterreate_graphics.so*"
  "${_all_prefix}/*/libterreate_graphics.dylib"
  "${_all_prefix}/*/terreate_graphics.dll")
if(_installed_graphics_shared)
  message(FATAL_ERROR
    "installed static Graphics package exposed a shared artifact: "
    "${_installed_graphics_shared}")
endif()

set(_installed_config_candidates)
file(GLOB_RECURSE _installed_config_candidates
  "${_all_prefix}/*/TerreateConfig.cmake")
if(NOT _installed_config_candidates)
  message(FATAL_ERROR "installed package config is missing")
endif()
list(GET _installed_config_candidates 0 _installed_config)
file(READ "${_installed_config}" _installed_config_contents)
if(_installed_config_contents MATCHES "VULKAN_HEADERS_INCLUDE" OR
   _installed_config_contents MATCHES "${_terreate_source_dir}")
  message(FATAL_ERROR
    "installed package config leaked a build-only Vulkan/source path")
endif()
file(GLOB_RECURSE _installed_graphics_targets
  "${_all_prefix}/*/TerreateGraphicsTargets.cmake")
if(NOT _installed_graphics_targets)
  message(FATAL_ERROR "installed Graphics target export is missing")
endif()
list(GET _installed_graphics_targets 0 _installed_graphics_target)
file(READ "${_installed_graphics_target}" _installed_graphics_target_contents)
foreach(_forbidden_graphics_marker IN ITEMS
    "SHARED_LIBRARY" ".so" "Bsymbolic" "z,defs" "exclude-libs")
  string(FIND "${_installed_graphics_target_contents}"
    "${_forbidden_graphics_marker}" _forbidden_graphics_offset)
  if(NOT _forbidden_graphics_offset EQUAL -1)
    message(FATAL_ERROR
      "installed Graphics export retained a DSO-only selection boundary: "
      "${_forbidden_graphics_marker}")
  endif()
endforeach()

set(_graphics_consumer_source [=[
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/transfer_commands.hpp>
#include <terreate/graphics/upload_batch.hpp>
#include <terreate/graphics/readback_batch.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/retirement.hpp>
#include <terreate/graphics/transient_allocator.hpp>
// Optional sibling Wave A #257 public Completion header, present in combined verification.
#if __has_include(<terreate/graphics/completion.hpp>)
#include <terreate/graphics/completion.hpp>
static_assert(std::is_trivially_copyable_v<terreate::graphics::Completion>);
#endif
#include <terreate/graphics/image.hpp>
#include <terreate/graphics/image_view.hpp>
#include <terreate/graphics/sampler.hpp>
#include <terreate/graphics/debug_utils.hpp>
#include <terreate/graphics/pipeline_cache.hpp>
#include <terreate/graphics/query_pool.hpp>
#include <terreate/graphics/memory_statistics.hpp>
#include <terreate/graphics/surface.hpp>
#include <terreate/graphics/presentation.hpp>
#include <terreate/graphics/spirv_binary.hpp>
#include <terreate/graphics/shader_module.hpp>
#include <terreate/graphics/shader_compiler.hpp>
#include <terreate/graphics/descriptor_set_layout.hpp>
#include <terreate/graphics/descriptor_pool.hpp>
#include <terreate/graphics/descriptor_set.hpp>
#include <terreate/graphics/descriptor_write.hpp>
#include <terreate/graphics/pipeline_layout.hpp>
#include <terreate/graphics/compute_pipeline.hpp>
#include <terreate/graphics/graphics_pipeline.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <vulkan/vulkan_raii.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

static_assert(!std::is_default_constructible_v<terreate::graphics::Allocator>);
static_assert(!std::is_copy_constructible_v<terreate::graphics::Allocator>);
static_assert(std::is_move_constructible_v<terreate::graphics::Allocator>);
static_assert(!std::is_copy_constructible_v<terreate::graphics::Buffer>);
static_assert(!std::is_copy_assignable_v<terreate::graphics::Buffer>);
static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::Buffer>);
static_assert(std::is_nothrow_move_assignable_v<terreate::graphics::Buffer>);
static_assert(!std::is_default_constructible_v<terreate::graphics::Image>);
static_assert(!std::is_copy_constructible_v<terreate::graphics::Image>);
static_assert(!std::is_copy_assignable_v<terreate::graphics::Image>);
static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::Image>);
static_assert(std::is_nothrow_move_assignable_v<terreate::graphics::Image>);
static_assert(!std::is_default_constructible_v<terreate::graphics::ImageView>);
static_assert(!std::is_copy_constructible_v<terreate::graphics::ImageView>);
static_assert(!std::is_copy_assignable_v<terreate::graphics::ImageView>);
static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::ImageView>);
static_assert(std::is_nothrow_move_assignable_v<terreate::graphics::ImageView>);
static_assert(!std::is_default_constructible_v<terreate::graphics::Sampler>);
static_assert(!std::is_copy_constructible_v<terreate::graphics::Sampler>);
static_assert(!std::is_copy_assignable_v<terreate::graphics::Sampler>);
static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::Sampler>);
static_assert(std::is_nothrow_move_assignable_v<terreate::graphics::Sampler>);
static_assert(!std::is_default_constructible_v<terreate::graphics::Device>);
static_assert(!std::is_copy_constructible_v<terreate::graphics::Device>);
static_assert(std::is_move_constructible_v<terreate::graphics::Device>);
static_assert(std::is_copy_constructible_v<terreate::graphics::Queue>);
static_assert(std::is_trivially_copyable_v<terreate::graphics::Queue>);
static_assert(!std::is_constructible_v<terreate::graphics::Queue,
                                      vk::Queue, const void *>);
static_assert(std::is_copy_constructible_v<terreate::graphics::PhysicalDevice>);
static_assert(std::is_trivially_copyable_v<terreate::graphics::PhysicalDevice>);
static_assert(sizeof(terreate::graphics::PhysicalDevice) <= 2 * sizeof(void *));
static_assert(!std::is_constructible_v<terreate::graphics::PhysicalDevice,
                                      vk::PhysicalDevice, const void *>);
static_assert(!std::is_convertible_v<terreate::graphics::PhysicalDevice,
                                     vk::PhysicalDevice>);
static_assert(std::is_copy_constructible_v<terreate::graphics::PhysicalDeviceCandidate>);
static_assert(std::is_move_constructible_v<terreate::graphics::PhysicalDeviceCandidate>);
static_assert(!std::is_copy_assignable_v<terreate::graphics::PhysicalDeviceCandidate>);
static_assert(!std::is_move_assignable_v<terreate::graphics::PhysicalDeviceCandidate>);
static_assert(!std::is_default_constructible_v<terreate::graphics::PhysicalDeviceCandidate>);
static_assert(!std::is_constructible_v<terreate::graphics::PhysicalDeviceCandidate,
                                       terreate::graphics::PhysicalDevice,
                                       terreate::graphics::PhysicalDeviceCapabilities,
                                       std::size_t>);
static_assert(!std::is_constructible_v<terreate::graphics::PhysicalDeviceCandidate,
                                       vk::PhysicalDevice,
                                       terreate::graphics::PhysicalDeviceCapabilities,
                                       std::size_t>);
static_assert(
    std::is_same_v<decltype(std::declval<terreate::graphics::PhysicalDeviceCandidate &>().device()),
                   const terreate::graphics::PhysicalDevice &>);
static_assert(std::is_same_v<
              decltype(std::declval<terreate::graphics::PhysicalDeviceCandidate &>().capabilities()),
              const terreate::graphics::PhysicalDeviceCapabilities &>);
static_assert(!std::is_assignable_v<
              decltype(std::declval<terreate::graphics::PhysicalDeviceCandidate &>().device()),
              terreate::graphics::PhysicalDevice>);
static_assert(!std::is_assignable_v<
              decltype(std::declval<terreate::graphics::PhysicalDeviceCandidate &>().capabilities()),
              terreate::graphics::PhysicalDeviceCapabilities>);

// Selection is only an explicit test-consumer choice; Terreate does not choose
// a Device, request features or own queue scheduling on behalf of applications.
struct ComputeQueueSelection {
  std::size_t candidate_index;
  std::size_t family_index;
};
template <typename GetFamilies>
std::optional<ComputeQueueSelection> firstComputeQueue(std::size_t candidate_count,
                                                       GetFamilies &&families_for_candidate) {
  for (std::size_t candidate_index = 0; candidate_index < candidate_count; ++candidate_index) {
    const auto &families = families_for_candidate(candidate_index);
    for (std::size_t family_index = 0; family_index < families.size(); ++family_index) {
      const auto &family = families[family_index];
      if (family.queueCount > 0 && (family.queueFlags & vk::QueueFlagBits::eCompute))
        return ComputeQueueSelection{candidate_index, family_index};
    }
  }
  return std::nullopt;
}

int main() {
  // Verify public, installed ShaderModule and CPU-only SPIR-V symbols link
  // without a runtime shader compiler or reflection backend.
  using terreate::graphics::SpirvBinary;
  using terreate::graphics::ShaderModule;
  static_assert(!std::is_default_constructible_v<SpirvBinary>);
  static_assert(std::is_copy_constructible_v<SpirvBinary>);
  static_assert(!std::is_copy_constructible_v<ShaderModule>);
  static_assert(std::is_nothrow_move_constructible_v<ShaderModule>);
  const std::array<std::uint32_t, 5> spirv_words{
      0x07230203U, 0x00010000U, 0, 1, 0};
  auto spirv = SpirvBinary::fromWords(spirv_words);
  if (!spirv || !spirv->valid() || spirv->byteSize() != 20) return 40;
  auto spirv_bytes = spirv->toBytes();
  if (!spirv_bytes || !SpirvBinary::fromBytes(*spirv_bytes)) return 41;
  const auto create_module = &terreate::graphics::createShaderModule;
  if (!create_module ||
      terreate::graphics::make_error_code(
          terreate::graphics::ShaderModuleError::invalid_device).value() == 0) return 42;

  // The shader compiler adapter contract (#261) is installed with Graphics and needs no compiler
  // library: an unbound view is the "no compiler" state, and a request is validated on the CPU.
  {
    using namespace terreate::graphics;
    static_assert(std::is_trivially_copyable_v<ShaderCompilerView>);
    const ShaderCompilerView no_compiler;
    constexpr std::string_view glsl_text = "void main() {}";
    ShaderCompileRequest compile_request;
    compile_request.source = shaderSourceBytes(glsl_text);
    compile_request.name = "smoke.vert";
    if (no_compiler || !validateShaderCompileRequest(compile_request)) return 96;
    const auto no_backend = compileShader(no_compiler, compile_request);
    if (no_backend || no_backend.error().code() != make_error_code(ShaderCompileError::no_backend))
      return 97;
    compile_request.entry_point = {};
    if (validateShaderCompileRequest(compile_request)) return 98;
    // The caller's choice for source errors (#521) is part of the contract and of the install: the
    // policy and the out argument exist, and without a backend the error is still no_backend.
    compile_request.entry_point = "main";
    compile_request.source_error_policy = ShaderSourceErrorPolicy::as_error;
    ShaderCompileResult source_error_result;
    const auto no_backend_as_error = compileShader(no_compiler, compile_request, {}, &source_error_result);
    if (no_backend_as_error ||
        no_backend_as_error.error().code() != make_error_code(ShaderCompileError::no_backend) ||
        source_error_result.succeeded)
      return 99;
    if (make_error_code(ShaderCompileError::compile_failed).value() != 11) return 100;
  }

  using terreate::graphics::PipelineLayout;
  using terreate::graphics::ComputePipeline;
  using terreate::graphics::DescriptorSetLayout;
  static_assert(!std::is_default_constructible_v<DescriptorSetLayout>);
  static_assert(!std::is_copy_constructible_v<DescriptorSetLayout>);
  static_assert(!std::is_copy_assignable_v<DescriptorSetLayout>);
  static_assert(std::is_nothrow_move_constructible_v<DescriptorSetLayout>);
  static_assert(std::is_nothrow_move_assignable_v<DescriptorSetLayout>);
  static_assert(std::is_nothrow_destructible_v<DescriptorSetLayout>);
  if (!terreate::graphics::validateDescriptorSetLayoutDescription({}, {}) ||
      terreate::graphics::make_error_code(
          terreate::graphics::DescriptorSetLayoutError::invalid_description).value() == 0) return 50;
  static_assert(!std::is_default_constructible_v<PipelineLayout>);
  static_assert(!std::is_copy_constructible_v<PipelineLayout>);
  static_assert(!std::is_copy_assignable_v<PipelineLayout>);
  static_assert(std::is_nothrow_move_constructible_v<PipelineLayout>);
  static_assert(std::is_nothrow_move_assignable_v<PipelineLayout>);
  static_assert(!std::is_default_constructible_v<ComputePipeline>);
  static_assert(!std::is_copy_constructible_v<ComputePipeline>);
  static_assert(!std::is_copy_assignable_v<ComputePipeline>);
  static_assert(std::is_nothrow_move_constructible_v<ComputePipeline>);
  static_assert(std::is_nothrow_move_assignable_v<ComputePipeline>);
  if (!terreate::graphics::validatePipelineLayoutDescription({}, 0) ||
      !terreate::graphics::validateComputePipelineDescription({"main"}) ||
      terreate::graphics::validateComputePipelineDescription({}) ||
      terreate::graphics::make_error_code(
          terreate::graphics::PipelineLayoutError::invalid_description).value() == 0 ||
      terreate::graphics::make_error_code(
          terreate::graphics::ComputePipelineError::invalid_entry_point).value() == 0) return 43;

  // Verify installed upload preparation/recording signatures without GPU work.
  // Phase A public Readback convenience API is usable by installed consumers.
  static_assert(!std::is_copy_constructible_v<terreate::graphics::PreparedReadbackBatch>);
  static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::PreparedReadbackBatch>);
  const auto readback_prepare = &terreate::graphics::prepareReadbackBatch;
  const auto readback_record = &terreate::graphics::recordReadbackBatch;
  const auto readback_copy = &terreate::graphics::tryCopyCompletedReadbackBatch;
  if (!readback_prepare || !readback_record || !readback_copy) return 28;
  // Phase B public Image Readback is compatible with the installed Graphics package.
  static_assert(std::is_standard_layout_v<terreate::graphics::ImageReadbackItem>);
  static_assert(std::is_trivially_copyable_v<terreate::graphics::PreparedImageReadback>);
  static_assert(std::is_trivially_copyable_v<terreate::graphics::CompletedImageReadback>);
  using ReadbackPreparedImages =
      decltype(std::declval<const terreate::graphics::PreparedReadbackBatch &>().images());
  using ReadbackCompletedImages =
      decltype(std::declval<const terreate::graphics::CompletedReadbackBatch &>().images());
  using ImageReadbackCPUBytes =
      decltype(std::declval<const terreate::graphics::CompletedReadbackBatch &>().imageDataFor(0));
  static_assert(std::is_same_v<ReadbackPreparedImages,
                               std::span<const terreate::graphics::PreparedImageReadback>>);
  static_assert(std::is_same_v<ReadbackCompletedImages,
                               std::span<const terreate::graphics::CompletedImageReadback>>);
  static_assert(std::is_same_v<ImageReadbackCPUBytes, std::span<const std::byte>>);
  if (terreate::graphics::make_error_code(
          terreate::graphics::ReadbackError::invalid_image_footprint).value() == 0) return 29;
  const auto upload_prepare = &terreate::graphics::prepareUploadBatch;
  const auto upload_record = &terreate::graphics::recordUploadBatch;
  static_assert(!std::is_copy_constructible_v<terreate::graphics::PreparedUploadBatch>);
  static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::PreparedUploadBatch>);
  if (!upload_prepare || !upload_record ||
      terreate::graphics::make_error_code(
          terreate::graphics::UploadError::invalid_batch).value() == 0) return 26;
  // Phase B public Image upload surface is usable by installed consumers.
  static_assert(std::is_standard_layout_v<terreate::graphics::ImageUploadItem>);
  static_assert(std::is_trivially_copyable_v<terreate::graphics::PreparedImageUpload>);
  using PhaseBImages = decltype(std::declval<const terreate::graphics::PreparedUploadBatch &>().images());
  static_assert(std::is_same_v<PhaseBImages, std::span<const terreate::graphics::PreparedImageUpload>>);
  if (terreate::graphics::make_error_code(
          terreate::graphics::UploadError::invalid_image_footprint).value() == 0) return 27;
  // Verify installed transfer recording API links without command execution.
  const auto transfer_barriers = &terreate::graphics::recordBarriers;
  const auto transfer_copy_buffer = &terreate::graphics::recordCopyBuffer;
  const auto transfer_copy_image = &terreate::graphics::recordCopyImage;
  const auto transfer_to_image = &terreate::graphics::recordCopyBufferToImage;
  const auto transfer_from_image = &terreate::graphics::recordCopyImageToBuffer;
  const auto transfer_blit_image = &terreate::graphics::recordBlitImage;
  if (!transfer_barriers || !transfer_copy_buffer || !transfer_copy_image ||
      !transfer_to_image || !transfer_from_image || !transfer_blit_image ||
      terreate::graphics::make_error_code(
          terreate::graphics::TransferCommandError::invalid_region).value() == 0) return 25;
  // Exercise an installed, linked submission entry point without native work.
  const auto submit_entry = &terreate::graphics::submit;
  const auto poll_entry = &terreate::graphics::SubmissionReceipt::poll;
  const auto wait_entry = &terreate::graphics::SubmissionReceipt::wait;
  static_assert(!std::is_copy_constructible_v<terreate::graphics::RetirementQueue>);
  static_assert(!std::is_move_constructible_v<terreate::graphics::RetirementQueue>);
  terreate::graphics::RetirementQueue retirement;
  if (!retirement.requireEmpty() || retirement.pendingCount() != 0) return 24;
  // Exercise the installed, linked transient pool entry points without native work.
  static_assert(!std::is_copy_constructible_v<terreate::graphics::TransientBufferPool>);
  static_assert(!std::is_copy_constructible_v<terreate::graphics::TransientImagePool>);
  const auto transient_buffer_pool = &terreate::graphics::createTransientBufferPool;
  const auto transient_image_pool = &terreate::graphics::createTransientImagePool;
  const terreate::graphics::TransientBuffer empty_transient_lease;
  if (!transient_buffer_pool || !transient_image_pool || empty_transient_lease.valid() ||
      terreate::graphics::make_error_code(
          terreate::graphics::TransientAllocatorError::budget_exceeded).value() == 0) return 95;
  static_assert(!std::is_default_constructible_v<terreate::graphics::SubmissionReceipt>);
  if (!submit_entry || !poll_entry || !wait_entry ||
      terreate::graphics::make_error_code(
          terreate::graphics::SubmissionError::invalid_batch).value() == 0) return 23;
  // Deterministic regression: GPU[0] has no compute queue, while GPU[1]
  // does. A family advertising compute with queueCount=0 is not usable.
  // Check the selector without requiring multiple physical GPUs on CI.
  std::array<std::array<vk::QueueFamilyProperties, 2>, 3> synthetic_families{};
  synthetic_families[0][0].queueCount = 1;
  synthetic_families[0][0].queueFlags = vk::QueueFlagBits::eTransfer;
  synthetic_families[0][1].queueCount = 0;
  synthetic_families[0][1].queueFlags = vk::QueueFlagBits::eCompute;
  synthetic_families[1][0].queueCount = 1;
  synthetic_families[1][0].queueFlags = vk::QueueFlagBits::eTransfer;
  synthetic_families[1][1].queueCount = 1;
  synthetic_families[1][1].queueFlags = vk::QueueFlagBits::eCompute;
  synthetic_families[2][0].queueCount = 1;
  synthetic_families[2][0].queueFlags = vk::QueueFlagBits::eCompute;
  const auto synthetic_queues = [&](std::size_t index) -> const auto & {
    return synthetic_families[index];
  };
  const auto selected = firstComputeQueue(synthetic_families.size(), synthetic_queues);
  if (!selected || selected->candidate_index != 1 || selected->family_index != 1) return 55;
  // If the earlier usable compute queue disappears, the next GPU must win.
  synthetic_families[1][1].queueCount = 0;
  const auto later = firstComputeQueue(synthetic_families.size(), synthetic_queues);
  if (!later || later->candidate_index != 2 || later->family_index != 0) return 56;
  synthetic_families[2][0].queueFlags = vk::QueueFlagBits::eTransfer;
  if (firstComputeQueue(synthetic_families.size(), synthetic_queues)) return 57;

  const auto capabilities = terreate::graphics::queryInstanceCapabilities();
  if (!capabilities) {
    return 1;
  }
  terreate::graphics::InstanceDescription description;
  description.api_version = capabilities->loader_api_version;
  const auto plan = terreate::graphics::resolveInstance(description, *capabilities);
  if (!plan) {
    return 2;
  }
  const auto instance = terreate::graphics::createInstance(*plan);
  if (!instance || !instance->valid()) {
    return 3;
  }
  const auto devices = terreate::graphics::queryPhysicalDevices(*instance);
  if (!devices || devices->empty()) {
    return devices.has_value() ? 5 : 4;
  }

  const auto &candidate = devices->front();
  if (!candidate.device().valid() || !candidate.device().correlatedWith(*instance)) {
    return 6;
  }
  const auto copied_candidate = candidate;
  if (copied_candidate.enumerationIndex() != candidate.enumerationIndex() ||
      copied_candidate.capabilities().properties.deviceName[0] == '\0') {
    return 7;
  }
  const auto selection = terreate::graphics::selectPhysicalDevice(
      candidate, terreate::graphics::PhysicalDeviceRequirements{});
  if (!selection) {
    return 8;
  }

  std::size_t queue_family_index = 0;
  vk::QueueFlags queue_flags{};
  for (std::size_t index = 0; index < candidate.capabilities().queue_families.size(); ++index) {
    const auto family = candidate.capabilities().queue_families[index];
    if (family.queueCount == 0 || static_cast<VkQueueFlags>(family.queueFlags) == 0) {
      continue;
    }
    queue_family_index = index;
    queue_flags = (static_cast<VkQueueFlags>(family.queueFlags) &
                   static_cast<VkQueueFlags>(vk::QueueFlagBits::eGraphics)) != 0
                      ? vk::QueueFlagBits::eGraphics
                      : ((static_cast<VkQueueFlags>(family.queueFlags) &
                          static_cast<VkQueueFlags>(vk::QueueFlagBits::eCompute)) != 0
                             ? vk::QueueFlagBits::eCompute
                             : vk::QueueFlagBits::eTransfer);
    break;
  }
  if (static_cast<VkQueueFlags>(queue_flags) == 0) {
    return 9;
  }
  terreate::graphics::DeviceDescription device_description;
  // Pipeline creation below requires explicit enablement, not just feature support.
  device_description.required_features_13.dynamicRendering = VK_TRUE;
  device_description.queue_requests.push_back(terreate::graphics::DeviceQueueRequest{
      .caller_id = "package-main",
      .strength = terreate::graphics::RequirementStrength::required,
      .required_flags = queue_flags,
      .allowed_family_indices = {queue_family_index},
      .preferred_family_indices = {queue_family_index},
      .priority = 1.0F,
  });
  const auto device_plan = terreate::graphics::resolveDevice(candidate, device_description);
  if (!device_plan) {
    return 10;
  }
  auto device = terreate::graphics::createDevice(*instance, *device_plan);
  if (!device || !device->valid() || !device->queue("package-main")) {
    return 11;
  }
  {
    // This Instance does not enable VK_EXT_debug_utils: the installed Debug
    // Utils API reports that explicitly, and a disabled value never calls Vulkan.
    static_assert(std::is_trivially_copyable_v<terreate::graphics::DebugUtils>);
    const auto debug = terreate::graphics::createDebugUtils(*instance, *device);
    const terreate::graphics::DebugUtils disabled;
    const auto not_enabled = terreate::graphics::make_error_code(
        terreate::graphics::DebugUtilsError::not_enabled);
    const auto label = terreate::graphics::insertQueueDebugLabel(
        disabled, device->queue("package-main"), {"package"});
    const auto named = terreate::graphics::setObjectName(
        disabled, device->queue("package-main"), "package-main");
    if (debug || debug.error().code() !=
                     terreate::graphics::make_error_code(
                         terreate::graphics::DebugUtilsError::extension_not_enabled) ||
        label || label.error().code() != not_enabled || named ||
        named.error().code() != not_enabled)
      return 71;
    std::puts("package.debug_utils: runtime=PASS");
  }
  {
    // #363: this Instance does not enable VK_KHR_surface, so the installed
    // Surface API refuses before it looks at the creator; no Device is needed.
    static_assert(std::is_nothrow_move_constructible_v<terreate::graphics::Surface>);
    const auto surface = terreate::graphics::createSurface(*instance, {});
    const auto adopted = terreate::graphics::adoptSurface(*instance, vk::SurfaceKHR{});
    const auto refused = terreate::graphics::make_error_code(
        terreate::graphics::SurfaceError::surface_extension_not_enabled);
    if (surface || surface.error().code() != refused || adopted ||
        adopted.error().code() != refused)
      return 72;
    std::puts("package.surface: runtime=PASS");
  }
  {
    // #364: the installed presentation API resolves a synthetic observation with
    // no Surface, window or Device; a device that cannot present is explicit.
    terreate::graphics::SurfaceSupport support;
    support.present_queue_families = {{0, vk::QueueFlagBits::eGraphics}};
    support.formats = {{vk::Format::eB8G8R8A8Unorm, vk::ColorSpaceKHR::eSrgbNonlinear}};
    support.present_modes = {vk::PresentModeKHR::eFifo};
    support.swapchain_extension_available = true;
    const auto resolved = terreate::graphics::resolvePresentation(support, {});
    terreate::graphics::DeviceDescription description;
    terreate::graphics::SurfaceSupport none;
    const auto refused = terreate::graphics::resolvePresentation(none, {});
    if (!resolved || resolved->present_mode.effective != vk::PresentModeKHR::eFifo ||
        !terreate::graphics::applyPresentation(description, *resolved) ||
        description.required_extensions.size() != 1 || refused ||
        refused.error().code() != terreate::graphics::make_error_code(
            terreate::graphics::PresentationError::no_present_queue_family))
      return 73;
    std::puts("package.presentation: runtime=PASS");
  }
  auto allocator = terreate::graphics::createAllocator(*instance, candidate, *device);
  if (!allocator || !allocator->valid() ||
      allocator->nativeHandle() == VK_NULL_HANDLE ||
      allocator->configuration() == nullptr ||
      allocator->effectiveFlags() != 0) return 12;
  const auto budgets = allocator->budgets();
  const auto statistics = allocator->statistics();
  terreate::graphics::BufferDescription buffer_description;
  buffer_description.size = 256;
  buffer_description.usage = vk::BufferUsageFlagBits::eTransferSrc;
  auto buffer = terreate::graphics::createBuffer(*allocator, buffer_description);
  if (!buffer || !buffer->valid() || buffer->nativeHandle() == vk::Buffer{}) return 14;
  terreate::graphics::BufferDescription uniform_description;
  uniform_description.size = 256;
  uniform_description.usage = vk::BufferUsageFlagBits::eUniformBuffer;
  auto uniform_buffer = terreate::graphics::createBuffer(*allocator, uniform_description);
  if (!uniform_buffer || !uniform_buffer->valid() ||
      uniform_buffer->nativeDevice() != device->nativeHandle()) return 61;
  terreate::graphics::ImageDescription image_description;
  image_description.format = vk::Format::eR8G8B8A8Unorm;
  image_description.extent = vk::Extent3D{4, 4, 1};
  image_description.usage = vk::ImageUsageFlagBits::eSampled;
  auto image = terreate::graphics::createImage(*allocator, image_description);
  if (!image || !image->valid() || image->nativeHandle() == vk::Image{} ||
      !image->configuration() || !image->allocationInfo()) return 15;
  terreate::graphics::ImageViewDescription view_description;
  view_description.format = image_description.format;
  view_description.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, VK_REMAINING_MIP_LEVELS,
      0, VK_REMAINING_ARRAY_LAYERS};
  auto view = terreate::graphics::createImageView(*device, *image, view_description);
  if (!view || !view->valid() || view->nativeImageView() == VK_NULL_HANDLE ||
      !view->correlatedWith(*image) || !view->correlatedWith(*device) ||
      !view->configuration() || view->configuration()->effective.subresource_range.levelCount != 1)
    return 16;
  auto sampler = terreate::graphics::createSampler(*device);
  if (!sampler || !sampler->valid() || sampler->nativeSampler() == VK_NULL_HANDLE ||
      !sampler->configuration() || !sampler->correlatedWith(*device)) return 17;
  auto moved_view = std::move(*view);
  auto moved_sampler = std::move(*sampler);
  if (view->valid() || view->configuration() || sampler->valid() || sampler->configuration() ||
      !moved_view.valid() || !moved_sampler.valid()) return 18;

  // Exercise the installed factory, borrowed handles and owned configuration,
  // not merely declarations or function addresses. Layout creation is host work
  // and does not require this Device's selected queue to support shader stages.
  {
    terreate::graphics::DescriptorSetLayoutDescription layout_description{
        {{3, vk::DescriptorType::eUniformBuffer, 1,
          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eCompute},
         {0, vk::DescriptorType::eCombinedImageSampler, 2,
          vk::ShaderStageFlagBits::eFragment}}};
    const auto requested = layout_description;
    const auto &limits = device->plan()->capabilities().properties.limits;
    if (!terreate::graphics::validateDescriptorSetLayoutDescription(layout_description, limits))
      return 51;
    auto descriptor_layout = terreate::graphics::createDescriptorSetLayout(*device, layout_description);
    if (!descriptor_layout || !descriptor_layout->valid() || !static_cast<bool>(*descriptor_layout) ||
        descriptor_layout->nativeDescriptorSetLayout() == VK_NULL_HANDLE ||
        descriptor_layout->nativeHandle() !=
            vk::DescriptorSetLayout{descriptor_layout->nativeDescriptorSetLayout()} ||
        descriptor_layout->nativeDevice() != device->nativeHandle() ||
        descriptor_layout->nativeVkDevice() != static_cast<VkDevice>(device->nativeHandle()) ||
        !descriptor_layout->correlatedWith(*device)) return 52;
    layout_description.bindings.clear();
    const auto *configuration = descriptor_layout->configuration();
    if (!configuration || configuration->requested.bindings != requested.bindings ||
        configuration->effective.bindings != requested.bindings || configuration->limits != limits)
      return 53;
    auto moved_descriptor_layout = std::move(*descriptor_layout);
    if (descriptor_layout->valid() || descriptor_layout->configuration() ||
        descriptor_layout->nativeDescriptorSetLayout() != VK_NULL_HANDLE ||
        descriptor_layout->nativeVkDevice() != VK_NULL_HANDLE ||
        !moved_descriptor_layout.correlatedWith(*device) || !moved_descriptor_layout.configuration())
      return 54;
    const std::array<const DescriptorSetLayout *, 1> pipeline_sets{&moved_descriptor_layout};
    auto referencing_pipeline_layout = terreate::graphics::createPipelineLayout(
        *device, pipeline_sets,
        {{vk::PushConstantRange{vk::ShaderStageFlagBits::eCompute, 0, 16}}});
    if (!referencing_pipeline_layout || !referencing_pipeline_layout->valid() ||
        !referencing_pipeline_layout->correlatedWith(*device) ||
        !referencing_pipeline_layout->configuration() ||
        referencing_pipeline_layout->configuration()->set_layout_handles !=
            std::vector<VkDescriptorSetLayout>{moved_descriptor_layout.nativeDescriptorSetLayout()} ||
        referencing_pipeline_layout->configuration()->set_layout_descriptions.size() != 1 ||
        referencing_pipeline_layout->configuration()->set_layout_descriptions[0].bindings !=
            requested.bindings ||
        referencing_pipeline_layout->configuration()->limits != limits) return 63;
    std::puts("package.pipeline_layout_descriptors: runtime=PASS");
    terreate::graphics::DescriptorPoolDescription descriptor_pool_description{
        1, vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
        {{vk::DescriptorType::eUniformBuffer, 1},
         {vk::DescriptorType::eCombinedImageSampler, 2}}};
    auto descriptor_pool = terreate::graphics::createDescriptorPool(*device, descriptor_pool_description);
    if (!descriptor_pool || !descriptor_pool->correlatedWith(*device) ||
        !descriptor_pool->configuration() ||
        descriptor_pool->configuration()->effective != descriptor_pool_description) return 58;
    auto descriptor_set = descriptor_pool->allocate(moved_descriptor_layout);
    if (!descriptor_set || !descriptor_set->valid() ||
        !descriptor_set->correlatedWith(*descriptor_pool) ||
        descriptor_set->nativeLayout() != moved_descriptor_layout.nativeHandle()) return 59;
    const std::array<terreate::graphics::DescriptorWriteDescription, 2> writes{{
        {3, 0, vk::DescriptorType::eUniformBuffer,
         std::vector<terreate::graphics::DescriptorBufferWriteElement>{{&*uniform_buffer, 0, 256}}},
        {0, 0, vk::DescriptorType::eCombinedImageSampler,
         std::vector<terreate::graphics::DescriptorImageWriteElement>{
             {&*image, &moved_view, &moved_sampler, vk::ImageLayout::eShaderReadOnlyOptimal},
             {&*image, &moved_view, &moved_sampler, vk::ImageLayout::eGeneral}}}
    }};
    // Declares access-time layouts only; no GPU access or transition occurs.
    if (!terreate::graphics::updateDescriptorSet(
            *device, moved_descriptor_layout, *descriptor_set, writes)) return 62;
    std::puts("package.descriptor_write: runtime=PASS");
    if (!descriptor_pool->free(*descriptor_set) || descriptor_set->valid() ||
        !descriptor_pool->reset() ||
        descriptor_pool->state() != terreate::graphics::DescriptorPoolState::ready) return 60;
    // Pool and layout die here before Device; no GPU work or implicit waits.
  }

  // Offline, hand-encoded minimal SPIR-V 1.0, with no runtime compiler dependency.
  // Equivalent GLSL sources (the vertex output is encoded as a standalone BuiltIn):
  // package.vert: #version 450
  //              void main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }
  // package.frag: #version 450
  //              void main() {}
  // Compiler commands for equivalent modules (not byte-identical hand encoding):
  // glslangValidator -V --target-env vulkan1.0 -S vert package.vert -o package.vert.spv
  // glslangValidator -V --target-env vulkan1.0 -S frag package.frag -o package.frag.spv
  // No attachments or shader resources are used; no draw or submission occurs.
  {
    using terreate::graphics::GraphicsPipeline;
    static_assert(!std::is_default_constructible_v<GraphicsPipeline>);
    static_assert(!std::is_copy_constructible_v<GraphicsPipeline>);
    static_assert(!std::is_copy_assignable_v<GraphicsPipeline>);
    static_assert(std::is_nothrow_move_constructible_v<GraphicsPipeline>);
    static_assert(std::is_nothrow_move_assignable_v<GraphicsPipeline>);
    constexpr std::uint32_t vertex_words[]{
        0x07230203, 0x00010000, 0, 12, 0,
        0x00020011, 1,                         // OpCapability Shader
        0x0003000e, 0, 1,                      // Logical GLSL450
        0x0006000f, 0, 10, 0x6e69616d, 0, 6,   // Vertex main, Position interface
        0x00040047, 6, 11, 0,                  // BuiltIn Position
        0x00020013, 1,                         // void
        0x00030021, 2, 1,                      // function type
        0x00030016, 3, 32,                     // float
        0x00040017, 4, 3, 4,                   // vec4
        0x00040020, 5, 3, 4,                   // Output pointer
        0x0004003b, 5, 6, 3,                   // Output variable
        0x0004002b, 3, 7, 0,                   // 0.0
        0x0004002b, 3, 8, 0x3f800000,           // 1.0
        0x0007002c, 4, 9, 7, 7, 7, 8,          // constant position
        0x00050036, 1, 10, 0, 2,               // main
        0x000200f8, 11,                        // label
        0x0003003e, 6, 9,                      // store Position
        0x000100fd, 0x00010038};                // return, function end
    constexpr std::uint32_t fragment_words[]{
        0x07230203, 0x00010000, 0, 5, 0,
        0x00020011, 1,                         // OpCapability Shader
        0x0003000e, 0, 1,                      // Logical GLSL450
        0x0005000f, 4, 3, 0x6e69616d, 0,       // Fragment main
        0x00030010, 3, 7,                      // OriginUpperLeft
        0x00020013, 1,
        0x00030021, 2, 1,
        0x00050036, 1, 3, 0, 2,
        0x000200f8, 4,
        0x000100fd, 0x00010038};
    auto vertex_binary = SpirvBinary::fromWords(vertex_words);
    auto fragment_binary = SpirvBinary::fromWords(fragment_words);
    if (!vertex_binary || !fragment_binary) return 64;
    auto graphics_layout = terreate::graphics::createPipelineLayout(*device, {});
    auto vertex_shader = terreate::graphics::createShaderModule(*device, *vertex_binary);
    auto fragment_shader = terreate::graphics::createShaderModule(*device, *fragment_binary);
    if (!graphics_layout || !vertex_shader || !fragment_shader ||
        !device->plan()->enabledFeatures13().dynamicRendering) return 65;
    terreate::graphics::GraphicsPipelineDescription graphics_description;
    graphics_description.vertex_entry_point = "main";
    graphics_description.fragment_entry_point = "main";
    auto graphics_pipeline = terreate::graphics::createGraphicsPipeline(
        *device, *graphics_layout, *vertex_shader, *fragment_shader, graphics_description);
    if (!graphics_pipeline || !graphics_pipeline->valid() ||
        graphics_pipeline->nativePipeline() == VK_NULL_HANDLE ||
        graphics_pipeline->nativeDevice() != device->nativeHandle() ||
        graphics_pipeline->nativeLayout() != graphics_layout->nativeHandle() ||
        !graphics_pipeline->correlatedWith(*device) ||
        !graphics_pipeline->correlatedWith(*graphics_layout) ||
        !graphics_pipeline->configuration() ||
        graphics_pipeline->configuration()->requested.vertex_entry_point != "main" ||
        graphics_pipeline->configuration()->effective.fragment_entry_point != "main") return 66;
    std::puts("package.graphics_pipeline: runtime=PASS");
    // Pipeline dies before its retained layout and Device; no GPU work needs waiting.
  }

  // Exercise installed pipeline factories and observers, not just header
  // declarations or optimizable function-address checks. The fixture is the
  // same offline-compiled SPIR-V 1.0 compute main used by the native tests.
  // Resolve an explicit compute Device independently from the full discovered
  // PhysicalDevice inventory: the first candidate may be transfer-only.
  // The earlier package-main Device and its queue request remain unchanged.
  const auto compute_selection = firstComputeQueue(
      devices->size(), [&](std::size_t index) -> const auto & {
        return (*devices)[index].capabilities().queue_families;
      });
  if (!compute_selection) return 48;
  const auto &compute_candidate = (*devices)[compute_selection->candidate_index];
  terreate::graphics::DeviceDescription pipeline_device_description;
  pipeline_device_description.queue_requests.push_back(terreate::graphics::DeviceQueueRequest{
      .caller_id = "package-compute",
      .required_flags = vk::QueueFlagBits::eCompute,
      .allowed_family_indices = {compute_selection->family_index},
  });
  const auto pipeline_device_plan =
      terreate::graphics::resolveDevice(compute_candidate, pipeline_device_description);
  if (!pipeline_device_plan) return 49;
  auto pipeline_device = terreate::graphics::createDevice(*instance, *pipeline_device_plan);
  if (!pipeline_device || !pipeline_device->queue("package-compute")) return 49;
  const std::array<std::uint32_t, 70> compute_words{
      0x07230203, 0x00010000, 0x0008000b, 0x0000000a, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
      0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
      0x0005000f, 0x00000005, 0x00000004, 0x6e69616d, 0x00000000, 0x00060010, 0x00000004, 0x00000011,
      0x00000001, 0x00000001, 0x00000001, 0x00030003, 0x00000002, 0x000001c2, 0x00040005, 0x00000004,
      0x6e69616d, 0x00000000, 0x00040047, 0x00000009, 0x0000000b, 0x00000019, 0x00020013, 0x00000002,
      0x00030021, 0x00000003, 0x00000002, 0x00040015, 0x00000006, 0x00000020, 0x00000000, 0x00040017,
      0x00000007, 0x00000006, 0x00000003, 0x0004002b, 0x00000006, 0x00000008, 0x00000001, 0x0006002c,
      0x00000007, 0x00000009, 0x00000008, 0x00000008, 0x00000008, 0x00050036, 0x00000002, 0x00000004,
      0x00000000, 0x00000003, 0x000200f8, 0x00000005, 0x000100fd, 0x00010038,
  };
  auto compute_binary = SpirvBinary::fromWords(compute_words);
  if (!compute_binary) return 44;
  auto pipeline_layout = terreate::graphics::createPipelineLayout(
      *pipeline_device, {{vk::PushConstantRange{vk::ShaderStageFlagBits::eCompute, 0, 16}}});
  auto compute_shader = terreate::graphics::createShaderModule(*pipeline_device, *compute_binary);
  if (!pipeline_layout || !compute_shader || !pipeline_layout->configuration() ||
      pipeline_layout->nativePipelineLayout() == VK_NULL_HANDLE ||
      pipeline_layout->nativeHandle() == vk::PipelineLayout{} ||
      pipeline_layout->nativeDevice() != pipeline_device->nativeHandle() ||
      pipeline_layout->nativeVkDevice() != static_cast<VkDevice>(pipeline_device->nativeHandle()) ||
      !pipeline_layout->correlatedWith(*pipeline_device)) return 45;
  auto compute_pipeline = terreate::graphics::createComputePipeline(
      *pipeline_device, *compute_shader, *pipeline_layout, {"main"});
  if (!compute_pipeline || !compute_pipeline->configuration() ||
      compute_pipeline->nativePipeline() == VK_NULL_HANDLE ||
      compute_pipeline->nativeHandle() == vk::Pipeline{} ||
      compute_pipeline->nativeDevice() != pipeline_device->nativeHandle() ||
      compute_pipeline->nativeVkDevice() != static_cast<VkDevice>(pipeline_device->nativeHandle()) ||
      compute_pipeline->nativeLayout() != pipeline_layout->nativeHandle() ||
      !compute_pipeline->correlatedWith(*pipeline_device) ||
      !compute_pipeline->correlatedWith(*pipeline_layout) ||
      compute_pipeline->configuration()->requested.entry_point != "main" ||
      compute_pipeline->configuration()->effective.entry_point != "main" ||
      compute_pipeline->configuration()->stage != vk::ShaderStageFlagBits::eCompute) return 46;
  auto moved_pipeline = std::move(*compute_pipeline);
  if (compute_pipeline->valid() || compute_pipeline->configuration() ||
      !moved_pipeline.valid()) return 47;
  {
    // Installed specialization constants (#399 D0). The constant ID is absent
    // from the shader, which Vulkan allows; invalid input is rejected first.
    terreate::graphics::ComputePipelineDescription specialized_description{"main"};
    specialized_description.specialization.map_entries = {vk::SpecializationMapEntry{3, 0, 4}};
    specialized_description.specialization.data.resize(4);
    auto invalid_description = specialized_description;
    invalid_description.specialization.map_entries.clear();
    const auto invalid = terreate::graphics::createComputePipeline(
        *pipeline_device, *compute_shader, *pipeline_layout, invalid_description);
    auto specialized = terreate::graphics::createComputePipeline(
        *pipeline_device, *compute_shader, *pipeline_layout, specialized_description);
    if (invalid || invalid.error().code() !=
                       terreate::graphics::make_error_code(
                           terreate::graphics::SpecializationError::data_without_entries) ||
        !specialized || !specialized->configuration() ||
        specialized->configuration()->effective.specialization.map_entries !=
            specialized_description.specialization.map_entries ||
        !moved_pipeline.configuration()->effective.specialization.empty())
      return 47;
    std::puts("package.specialization: runtime=PASS");
  }
  {
    // Installed explicit pipeline cache hook (#399 D1): the consumer owns the
    // native cache; Terreate only borrows it during creation.
    const auto native_device = static_cast<VkDevice>(pipeline_device->nativeHandle());
    const VkPipelineCacheCreateInfo cache_info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    VkPipelineCache cache = VK_NULL_HANDLE;
    if (vkCreatePipelineCache(native_device, &cache_info, nullptr, &cache) != VK_SUCCESS)
      return 47;
    bool cache_ok = false;
    {
      const auto rejected = terreate::graphics::createComputePipeline(
          *pipeline_device, *compute_shader, *pipeline_layout, {"main"}, vk::PipelineCache{});
      auto cached = terreate::graphics::createComputePipeline(
          *pipeline_device, *compute_shader, *pipeline_layout, {"main"}, vk::PipelineCache{cache});
      cache_ok = !rejected &&
                 rejected.error().code() ==
                     terreate::graphics::make_error_code(
                         terreate::graphics::ComputePipelineError::invalid_pipeline_cache) &&
                 cached && cached->configuration() &&
                 cached->configuration()->pipeline_cache == cache &&
                 moved_pipeline.configuration()->pipeline_cache == VK_NULL_HANDLE;
    }
    vkDestroyPipelineCache(native_device, cache, nullptr);
    if (!cache_ok) return 47;
    std::puts("package.pipeline_cache: runtime=PASS");
  }
  {
    // Installed PipelineCache wrapper (#330): create, use through the hook, export, check
    // against the physical device, re-import, and refuse a tampered header by name.
    namespace g = terreate::graphics;
    static_assert(!std::is_copy_constructible_v<g::PipelineCache>);
    auto wrapped = g::createPipelineCache(*pipeline_device);
    if (!wrapped || !wrapped->correlatedWith(*pipeline_device)) return 74;
    auto through = g::createComputePipeline(*pipeline_device, *compute_shader, *pipeline_layout,
                                            {"main"}, wrapped->nativeHandle());
    if (!through) return 74;
    const auto exported = wrapped->getData();
    const auto &properties = pipeline_device->plan()->capabilities().properties;
    if (!exported || !g::checkPipelineCacheData(*exported, properties).compatible()) return 75;
    g::PipelineCacheDescription import;
    import.initial_data = *exported;
    if (!g::createPipelineCache(*pipeline_device, import)) return 76;
    auto tampered = *exported;
    tampered[16] ^= std::byte{1};
    import.initial_data = tampered;
    const auto refused = g::createPipelineCache(*pipeline_device, import);
    if (refused || refused.error().code() != g::make_error_code(g::PipelineCacheError::uuid_mismatch))
      return 77;
    std::puts("package.pipeline_cache_wrapper: runtime=PASS");
  }
  {
    // Record installed pipeline commands into a caller-owned CommandBuffer.
    // Recording only: the application decides whether to submit; nothing is.
    terreate::graphics::CommandPoolDescription compute_pool_description;
    compute_pool_description.queue_family_index = compute_selection->family_index;
    auto compute_pool =
        terreate::graphics::createCommandPool(*pipeline_device, compute_pool_description);
    if (!compute_pool) return 67;
    auto compute_command = compute_pool->allocatePrimary();
    if (!compute_command || !compute_command->begin()) return 67;
    const std::array<std::uint32_t, 4> push_values{1, 2, 3, 4};
    if (!terreate::graphics::recordBindPipeline(*pipeline_device, *compute_command,
                                                moved_pipeline) ||
        !terreate::graphics::recordPushConstants(*pipeline_device, *compute_command,
                                                 *pipeline_layout,
                                                 vk::ShaderStageFlagBits::eCompute, 0,
                                                 std::as_bytes(std::span{push_values})) ||
        !terreate::graphics::recordDispatch(*pipeline_device, *compute_command, 1, 1, 1) ||
        terreate::graphics::recordPushConstants(*pipeline_device, *compute_command,
                                                *pipeline_layout,
                                                vk::ShaderStageFlagBits::eVertex, 0,
                                                std::as_bytes(std::span{push_values})) ||
        !compute_command->end() ||
        compute_command->state() != terreate::graphics::CommandBufferState::executable)
      return 68;
    std::puts("package.pipeline_commands: runtime=PASS");
  }
  // Pipeline dies before its layout; no compute work is submitted.

  // The installed Graphics archive also exposes the explicit CommandPool /
  // CommandBuffer API. The application controls recording and no submit occurs.
  terreate::graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(queue_family_index);
  pool_description.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
  auto command_pool = terreate::graphics::createCommandPool(*device, pool_description);
  if (!command_pool || !command_pool->valid() ||
      command_pool->nativeHandle() == vk::CommandPool{} ||
      !command_pool->effective() ||
      command_pool->effective()->queue_family_index != pool_description.queue_family_index)
    return 19;
  auto command_buffer = command_pool->allocatePrimary();
  if (!command_buffer || !command_buffer->valid() ||
      command_buffer->nativeHandle() == vk::CommandBuffer{} ||
      command_buffer->state() != terreate::graphics::CommandBufferState::initial)
    return 20;
  if (!command_buffer->begin() || !command_buffer->end() ||
      command_buffer->state() != terreate::graphics::CommandBufferState::executable)
    return 21;
  if (!command_buffer->reset() ||
      command_buffer->state() != terreate::graphics::CommandBufferState::initial)
    return 22;
  {
    // Record an installed Dynamic Rendering instance. Recording only: nothing
    // is submitted, and the application would transition layouts explicitly.
    terreate::graphics::ImageDescription target_description;
    target_description.format = vk::Format::eR8G8B8A8Unorm;
    target_description.extent = vk::Extent3D{4, 4, 1};
    target_description.usage = vk::ImageUsageFlagBits::eColorAttachment;
    auto target = terreate::graphics::createImage(*allocator, target_description);
    if (!target) return 69;
    terreate::graphics::ImageViewDescription target_view_description;
    target_view_description.format = target_description.format;
    target_view_description.subresource_range =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    auto target_view = terreate::graphics::createImageView(*device, *target, target_view_description);
    terreate::graphics::BufferDescription geometry_description;
    geometry_description.size = 64;
    geometry_description.usage =
        vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eIndexBuffer;
    auto geometry = terreate::graphics::createBuffer(*allocator, geometry_description);
    if (!target_view || !geometry || !command_buffer->begin()) return 69;
    const std::array<terreate::graphics::VertexBufferBinding, 1> vertex_bindings{{{&*geometry, 16}}};
    terreate::graphics::RenderingDescription rendering;
    rendering.render_area = vk::Rect2D{{0, 0}, {4, 4}};
    rendering.color_attachments = {{&*target, &*target_view,
                                    vk::ImageLayout::eColorAttachmentOptimal,
                                    vk::AttachmentLoadOp::eClear,
                                    vk::AttachmentStoreOp::eStore}};
    auto scope = terreate::graphics::recordBeginRendering(*device, *command_buffer, rendering);
    if (queue_flags & vk::QueueFlagBits::eGraphics) {
      if (!scope || !scope->active() || scope->state().color_attachments.size() != 1 ||
          scope->state().color_attachments[0].view != target_view->nativeImageView() ||
          !terreate::graphics::recordSetViewport(*device, *command_buffer,
                                                 vk::Viewport{0.0F, 0.0F, 4.0F, 4.0F, 0.0F, 1.0F}) ||
          !terreate::graphics::recordSetScissor(*device, *command_buffer, vk::Rect2D{{0, 0}, {4, 4}}) ||
          !terreate::graphics::recordBindVertexBuffers(*device, *command_buffer, 0, vertex_bindings) ||
          !terreate::graphics::recordBindIndexBuffer(*device, *command_buffer, *geometry, 0,
                                                     vk::IndexType::eUint16))
        return 70;
      // Installed explicit binding state (#403): binds update the caller-owned
      // value; without a pipeline bound through it, a draw is rejected.
      terreate::graphics::GraphicsBindingState binding_state;
      if (!terreate::graphics::recordBindVertexBuffers(*device, *command_buffer, 0,
                                                       vertex_bindings, binding_state) ||
          !terreate::graphics::recordBindIndexBuffer(*device, *command_buffer, *geometry, 0,
                                                     vk::IndexType::eUint16, binding_state) ||
          binding_state.command != command_buffer->nativeHandle() ||
          binding_state.vertex_bytes != std::vector<vk::DeviceSize>{48} ||
          !binding_state.index || binding_state.index->available_indices != 32)
        return 70;
      const auto unbound = terreate::graphics::recordDrawIndexed(
          *device, *command_buffer, *scope, binding_state, 6, 1, 0, 0, 0);
      if (unbound || unbound.error().code() !=
                         terreate::graphics::make_error_code(
                             terreate::graphics::RenderingCommandError::binding_state_mismatch))
        return 70;
      std::puts("package.binding_state: runtime=PASS");
      if (!terreate::graphics::recordEndRendering(*device, *command_buffer, std::move(*scope)) ||
          scope->active())
        return 70;
      // No pipeline is bound, so no draw is recorded; a consumed scope is rejected.
      const auto draw = terreate::graphics::recordDrawIndexed(*device, *command_buffer, *scope, 6,
                                                              1, 0, 0, 0);
      if (draw || draw.error().code() !=
                      terreate::graphics::make_error_code(
                          terreate::graphics::RenderingCommandError::invalid_rendering_scope))
        return 70;
    } else if (scope || scope.error().code() !=
                            terreate::graphics::make_error_code(
                                terreate::graphics::RenderingCommandError::unsupported_queue)) {
      return 70;
    }
    if (!(queue_flags & vk::QueueFlagBits::eGraphics)) {
      // No rendering instance on this queue: exercise the installed pure check.
      terreate::graphics::GraphicsBindingState seam_state;
      seam_state.pipeline_bound = true;
      seam_state.index = terreate::graphics::IndexBufferState{vk::IndexType::eUint16, 6};
      const auto over = terreate::graphics::validateIndexedDrawBindings(seam_state, 7, 0);
      if (!terreate::graphics::validateIndexedDrawBindings(seam_state, 6, 0) || over ||
          over.error().code() !=
              terreate::graphics::make_error_code(
                  terreate::graphics::RenderingCommandError::index_range_out_of_bounds))
        return 70;
      std::puts("package.binding_state: runtime=PASS");
    }
    if (!command_buffer->end()) return 70;
    std::puts("package.rendering_commands: runtime=PASS");
  }
  {
    // #341: the installed query primitives link and answer on the CPU, and the memory
    // statistics read the consumer's Allocator. No query is recorded and nothing is submitted.
    namespace g = terreate::graphics;
    static_assert(!std::is_copy_constructible_v<g::QueryPool>);
    const auto ticks = g::timestampDeltaNanoseconds({250, 4}, {8, 2.0F, false});
    const std::array<std::uint64_t, 1> counter{5};
    const auto mapped = g::toPipelineStatistics(
        vk::QueryPipelineStatisticFlagBits::eComputeShaderInvocations, counter);
    const g::QueryPoolDescription no_count;
    const auto refused = g::validateQueryPoolDescription(no_count);
    const auto memory = g::queryMemoryStatistics(*allocator, {"package", "memory"});
    const auto heaps = g::queryMemoryBudgets(*allocator);
    if (!ticks || ticks.value() != 20.0 || !mapped ||
        mapped->compute_shader_invocations != std::optional<std::uint64_t>{5} || refused ||
        refused.error().code() != g::make_error_code(g::QueryPoolError::invalid_description) ||
        !memory || memory->identity.caller_id != "memory" || !heaps ||
        heaps->heaps.size() != allocator->memoryHeaps().size() ||
        heaps->source != g::MemoryBudgetSource::vma_estimate)
      return 72;
    if (!device->plan()->enabledFeatures10().pipelineStatisticsQuery) {
      const auto no_feature = g::createQueryPool(
          *device, {g::QueryType::pipeline_statistics, 1,
                    vk::QueryPipelineStatisticFlagBits::eComputeShaderInvocations, {}});
      if (no_feature || no_feature.error().code() !=
                            g::make_error_code(g::QueryPoolError::pipeline_statistics_not_enabled))
        return 73;
    }
    std::puts("package.query_pool: runtime=PASS");
  }
  // No GPU work is submitted. View dies before Image; resources precede Allocator/Device/Instance.
  // CPU ownership does not stand in for application-owned GPU completion.
  return budgets && statistics && device->plan() != nullptr &&
         device->queues().size() == 1 ? 0 : 13;
}
]=])
terreate_build_consumer(all_components_runtime "${_all_prefix}" Graphics
  "${_graphics_consumer_source}")

set(_candidate_assignment_source [=[
#include <terreate/graphics/physical_device.hpp>

void reject_candidate_assignment(terreate::graphics::PhysicalDeviceCandidate &target,
                                 const terreate::graphics::PhysicalDeviceCandidate &source) {
  target = source;
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(candidate_assignment "${_candidate_assignment_source}"
  "deleted|implicitly-deleted|read-only|const")

set(_candidate_construction_source [=[
#include <terreate/graphics/physical_device.hpp>

terreate::graphics::PhysicalDeviceCandidate reject_candidate_construction() {
  return {terreate::graphics::PhysicalDevice{},
          terreate::graphics::PhysicalDeviceCapabilities{}, 0};
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(candidate_construction "${_candidate_construction_source}"
  "private|inaccessible|no matching|constructible")

set(_candidate_device_splice_source [=[
#include <terreate/graphics/physical_device.hpp>

void reject_device_splice(terreate::graphics::PhysicalDeviceCandidate &candidate,
                          terreate::graphics::PhysicalDevice replacement) {
  candidate.device() = replacement;
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(candidate_device_splice "${_candidate_device_splice_source}"
  "read-only|const|discard|assignment")

set(_candidate_capability_splice_source [=[
#include <terreate/graphics/physical_device.hpp>

void reject_capability_splice(terreate::graphics::PhysicalDeviceCandidate &candidate,
                              terreate::graphics::PhysicalDeviceCapabilities replacement) {
  candidate.capabilities() = replacement;
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(candidate_capability_splice "${_candidate_capability_splice_source}"
  "read-only|const|discard|assignment")

set(_candidate_capability_member_source [=[
#include <terreate/graphics/physical_device.hpp>

void reject_capability_member_mutation(
    terreate::graphics::PhysicalDeviceCandidate &candidate) {
  candidate.capabilities().properties.deviceID = 0;
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(candidate_capability_member_mutation
  "${_candidate_capability_member_source}" "read-only|const|discard|assignment")

set(_inventory_construction_source [=[
#include <terreate/graphics/physical_device.hpp>

terreate::graphics::PhysicalDeviceInventory reject_inventory_construction() {
  return terreate::graphics::PhysicalDeviceInventory{
      std::vector<terreate::graphics::PhysicalDeviceCandidate>{}};
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(inventory_construction "${_inventory_construction_source}"
  "private|inaccessible|no matching|constructible")

set(_inventory_mutation_source [=[
#include <terreate/graphics/physical_device.hpp>

void reject_inventory_mutation(terreate::graphics::PhysicalDeviceInventory &inventory,
                               const terreate::graphics::PhysicalDeviceCandidate &candidate) {
  inventory[0] = candidate;
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(inventory_mutation "${_inventory_mutation_source}"
  "read-only|const|discard|assignment|deleted")

set(_forged_raw_source [=[
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>

terreate::graphics::PhysicalDevice forge(
    const terreate::graphics::Instance &instance) {
  const auto native = vk::PhysicalDevice{};
  return terreate::graphics::PhysicalDevice{
      native, static_cast<const void *>(instance.plan())};
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(forged_public_constructor "${_forged_raw_source}"
  "private|inaccessible|no matching|constructible")

set(_physical_device_private_member_source [=[
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>

int main() {
  const terreate::graphics::PhysicalDevice device;
  return device.parent_identity_ == nullptr ? 0 : 1;
}
]=])
terreate_expect_compile_failure(physical_device_private_member
  "${_physical_device_private_member_source}"
  "no member|private|inaccessible")

set(_physical_device_mutation_source [=[
#include <terreate/graphics/physical_device.hpp>

void reject_physical_device_mutation(terreate::graphics::PhysicalDevice &device) {
  device.native_handle_ = {};
}

int main() { return 0; }
]=])
terreate_expect_compile_failure(physical_device_mutation "${_physical_device_mutation_source}"
  "no member|private|inaccessible|read-only|const")

set(_all_component_config_consumer
  "${_terreate_package_root}/all_components/config-consumer")
set(_all_component_config_build
  "${_terreate_package_root}/all_components/config-consumer-build")
file(MAKE_DIRECTORY "${_all_component_config_consumer}")
file(WRITE "${_all_component_config_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreatePackageConfigConsumer LANGUAGES CXX)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)
set(CMAKE_FIND_PACKAGE_NO_MODULE TRUE)
find_package(Terreate REQUIRED COMPONENTS Core Graphics OPTIONAL_COMPONENTS Future)
if(NOT TARGET Terreate::Core OR NOT TARGET Terreate::Graphics)
  message(FATAL_ERROR "Core+Graphics package request omitted a requested target")
endif()
if(TARGET Terreate::Platform)
  message(FATAL_ERROR "Core+Graphics package request imported Platform")
endif()
if(TARGET Terreate::IntegrationPlatformGraphics)
  message(FATAL_ERROR "Core+Graphics package request imported the Integration")
endif()
if(DEFINED Terreate_Future_FOUND AND Terreate_Future_FOUND)
  message(FATAL_ERROR "unknown optional component was reported as found")
endif()
get_target_property(_graphics_type Terreate::Graphics TYPE)
if(NOT "${_graphics_type}" STREQUAL "STATIC_LIBRARY")
  message(FATAL_ERROR "Graphics package target is not STATIC_LIBRARY: ${_graphics_type}")
endif()
get_target_property(_graphics_links Terreate::Graphics INTERFACE_LINK_LIBRARIES)
if(NOT "${_graphics_links}" MATCHES "Core" OR
   NOT "${_graphics_links}" MATCHES "Vulkan::Vulkan" OR
   NOT "${_graphics_links}" MATCHES "GPUOpen::VulkanMemoryAllocator" OR
   "${_graphics_links}" MATCHES "Platform")
  message(FATAL_ERROR "Graphics package dependency closure is invalid: ${_graphics_links}")
endif()
]=])
set(_config_command
  "${CMAKE_COMMAND}" -S "${_all_component_config_consumer}"
  -B "${_all_component_config_build}"
  "-DCMAKE_PREFIX_PATH:PATH=${_all_prefix}")
terreate_append_generator_and_compiler(_config_command)
execute_process(
  COMMAND ${_config_command}
  RESULT_VARIABLE _config_result
  OUTPUT_VARIABLE _config_output
  ERROR_VARIABLE _config_error)
if(NOT _config_result EQUAL 0)
  message(FATAL_ERROR
    "installed package configuration closure failed\n"
    "${_config_output}\n${_config_error}")
endif()

terreate_package_configure_and_install(core_only OFF OFF)
set(_core_source [=[
#include <terreate/core/result.hpp>
int main() {
  terreate::Result<int> result = 11;
  return terreate::unwrap(result) == 11 ? 0 : 1;
}
]=])
terreate_build_consumer(core_only_runtime "${core_only_PREFIX}" Core
  "${_core_source}")

# Asset (#345) alone: CPU-only, so the install needs no Vulkan and no GLFW. The
# consumer below is configured with both searches disabled, links only Core
# and Asset, and exercises the installed MeshData.
terreate_package_configure_and_install(asset_only OFF OFF ON)
set(_asset_source [=[
#include <terreate/asset/decode.hpp>
#include <terreate/asset/font.hpp>
#include <terreate/asset/glyph_atlas.hpp>
#include <terreate/asset/glyph_field.hpp>
#include <terreate/asset/glyph_outline.hpp>
#include <terreate/asset/glyph_pack.hpp>
#include <terreate/asset/ibl_data.hpp>
#include <terreate/asset/ibl_sh.hpp>
#include <terreate/asset/ibl_brdf.hpp>
#include <terreate/asset/ibl_specular.hpp>
#include <terreate/asset/image_convert.hpp>
#include <terreate/asset/image_cube.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/asset/image_process.hpp>
#include <terreate/asset/image_resize.hpp>
#include <terreate/asset/ktx2.hpp>
#include <terreate/asset/mesh_data.hpp>
#include <terreate/asset/mip_chain.hpp>
#include <terreate/asset/model_data.hpp>
#include <terreate/asset/primitives.hpp>
#include <terreate/asset/resource_resolver.hpp>
#include <terreate/asset/text_bidi.hpp>
#include <terreate/asset/text_bidi_layout.hpp>
#include <terreate/asset/text_itemize.hpp>
#include <terreate/asset/text_layout.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/asset/text_shaper.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Asset must not expose Vulkan or GLFW"
#endif

// #301 (shaper): a fake glyph source and a fallback policy for the installed shapeText.
struct ShapeSmokeSource {
  terreate::Result<terreate::asset::GlyphId> glyphIndex(terreate::asset::FontId, char32_t cp) {
    return terreate::asset::GlyphId{static_cast<std::uint32_t>(cp) - 0x60U};
  }
  terreate::Result<std::int32_t> glyphAdvance(terreate::asset::FontId, terreate::asset::GlyphId glyph) {
    return static_cast<std::int32_t>(glyph.value) * 100;
  }
};
struct ShapeSmokeSelector {
  terreate::Result<terreate::asset::FontId> operator()(char32_t cp, terreate::asset::FontId requested,
                                                       const terreate::asset::FontSet &set) {
    return terreate::asset::selectFallbackByCoverage(cp, requested, set);
  }
};

int main() {
  namespace asset = terreate::asset;
  const std::array<float, 9> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
  auto stream = asset::makeAttributeStream({asset::AttributeSemantic::position, 0, {}},
                                           asset::AttributeFormat::float32x3, positions);
  if (!stream) return 1;
  asset::MeshData mesh;
  mesh.attributes.push_back(std::move(*stream));
  mesh.indices = std::vector<std::uint16_t>{0, 1, 2};
  if (!asset::validate(mesh)) return 2;
  auto bounds = asset::computeBounds(mesh);
  if (!bounds || bounds->max[0] != 1.0F) return 3;
  mesh.bounds = *bounds;
  auto packed = asset::interleave(mesh);
  if (!packed || packed->vertices.size() != 36) return 4;
  mesh.indices = std::vector<std::uint16_t>{0, 1, 3};
  const auto invalid = asset::validate(mesh);
  if (invalid || invalid.error().code() != asset::make_error_code(asset::MeshDataError::index_out_of_range))
    return 5;
  // #346: an installed generator returns a validated mesh with bounds.
  auto sphere = asset::uvSphere({.radius = 1.0F, .segments = 8, .rings = 4});
  if (!sphere || !asset::validate(*sphere) || !sphere->bounds || sphere->vertexCount() != 45) return 6;
  const auto bad = asset::box({.width = -1.0F});
  if (bad || bad.error().code() != asset::make_error_code(asset::PrimitiveError::invalid_size)) return 7;
  // #276: an installed ImageData is built from the packed layout and validated.
  asset::ImageData image;
  image.format = asset::PixelFormat::rgba8;
  image.extent = {4, 2, 1};
  image.mip_levels = 3;
  auto layout = asset::packedLayout(image.format, image.extent, image.mip_levels, 1);
  if (!layout || layout->byte_size != 4 * 2 * 4 + 2 * 1 * 4 + 1 * 1 * 4) return 8;
  image.data.resize(layout->byte_size);
  image.subresources = std::move(layout->subresources);
  if (!asset::validate(image)) return 9;
  const auto top = image.bytes(0, 0);
  if (!top || top->size() != 32) return 10;
  image.data.pop_back();
  const auto truncated = asset::validate(image);
  if (truncated ||
      truncated.error().code() != asset::make_error_code(asset::ImageDataError::data_out_of_bounds))
    return 11;
  // #467: an installed generateMipChain makes the 2x1 chain of a 2x2 linear image, and an image
  // that already has mips is refused with the named category.
  asset::ImageData base;
  base.format = asset::PixelFormat::r8;
  base.interpretation = asset::ColorInterpretation::linear;
  base.extent = {2, 2, 1};
  base.data = {std::byte{0}, std::byte{255}, std::byte{255}, std::byte{0}};
  auto base_layout = asset::packedLayout(base.format, base.extent, 1, 1);
  if (!base_layout) return 30;
  base.subresources = std::move(base_layout->subresources);
  const auto chain = asset::generateMipChain(base);
  if (!chain || chain->mip_levels != 2 || chain->data.size() != 5 ||
      chain->data[4] != std::byte{128} || !asset::validate(*chain)) return 31;
  const auto again = asset::generateMipChain(*chain);
  if (again || again.error().code() != asset::make_error_code(asset::MipChainError::already_has_mips))
    return 32;
  // #324: an installed resizeImage halves the 2x2 image with an explicit filter (a box mean),
  // and a missing filter is refused with the named category.
  const auto resized = asset::resizeImage(base, {.width = 1, .height = 1, .filter = asset::ResizeFilter::box});
  if (!resized || resized->extent.width != 1 || resized->data.size() != 1 ||
      resized->data[0] != std::byte{128} || !asset::validate(*resized)) return 33;
  const auto unselected = asset::resizeImage(base, {.width = 1, .height = 1});
  if (unselected ||
      unselected.error().code() != asset::make_error_code(asset::ImageProcessError::filter_not_selected))
    return 34;
  // #324: an installed convertImage widens 8-bit to 16-bit (x * 257) and a missing format is refused.
  const auto widened = asset::convertImage(base, {.format = asset::PixelFormat::r16});
  if (!widened || widened->format != asset::PixelFormat::r16 || widened->data.size() != 2 * base.data.size() ||
      !asset::validate(*widened)) return 35;
  const auto no_format = asset::convertImage(base, {});
  if (no_format ||
      no_format.error().code() != asset::make_error_code(asset::ImageProcessError::format_not_selected))
    return 36;
  // #324: an installed cubemap conversion: a 6 x 1 strip of 1 x 1 faces becomes a cube of six layers,
  // and a panorama is resampled to a cube with an explicit filter (a missing one is refused).
  asset::ImageData strip;
  strip.format = asset::PixelFormat::r8;
  strip.interpretation = asset::ColorInterpretation::linear;
  strip.extent = {6, 1, 1};
  strip.data = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}, std::byte{6}};
  auto strip_layout = asset::packedLayout(strip.format, strip.extent, 1, 1);
  if (!strip_layout) return 37;
  strip.subresources = std::move(strip_layout->subresources);
  const auto cube = asset::facesToCube(strip, asset::CubeLayout::strip_horizontal);
  if (!cube || cube->array_layers != 6 || cube->data.size() != 6 || cube->data[4] != std::byte{5} ||
      !asset::validate(*cube)) return 38;
  const auto panorama = asset::equirectangularToCube(base, {.face_size = 1, .filter = asset::ResizeFilter::nearest});
  if (!panorama || panorama->array_layers != 6 || !asset::validate(*panorama)) return 39;
  const auto no_filter = asset::equirectangularToCube(base, {.face_size = 1});
  if (no_filter ||
      no_filter.error().code() != asset::make_error_code(asset::ImageProcessError::filter_not_selected))
    return 40;
  // #290: an installed SH9 irradiance: a uniform 1 x 1 cube (six rgba32f texels of value 2) has
  // L00 = 2 * 2 sqrt(pi) and, after the cosine convolution, E = 2 pi in every direction; an
  // sRGB image is refused with the named category.
  asset::ImageData environment;
  environment.format = asset::PixelFormat::rgba32f;
  environment.interpretation = asset::ColorInterpretation::linear;
  environment.extent = {1, 1, 1};
  environment.array_layers = 6;
  auto environment_layout = asset::packedLayout(environment.format, environment.extent, 1, 6);
  if (!environment_layout) return 190;
  environment.subresources = std::move(environment_layout->subresources);
  environment.data.resize(environment_layout->byte_size);
  for (std::size_t texel = 0; texel < 6; ++texel) {
    const float rgba[4] = {2.0F, 2.0F, 2.0F, 1.0F};
    std::memcpy(environment.data.data() + texel * sizeof rgba, rgba, sizeof rgba);
  }
  const auto sh = asset::projectRadianceSh9(
      environment, asset::IrradianceSh9Options(std::nullopt, asset::DecodeLimits{}));
  if (!sh || std::fabs(sh->rgb[0][0] - 4.0 * std::sqrt(3.14159265358979323846)) > 1e-12) return 191;
  const auto irradiance = asset::evaluateSh9(asset::convolveCosineSh9(*sh), {0.0, 1.0, 0.0});
  if (!irradiance || std::fabs((*irradiance)[1] - 2.0 * 3.14159265358979323846) > 1e-12) return 192;
  asset::ImageData srgb_environment = environment;
  srgb_environment.format = asset::PixelFormat::rgba8;
  srgb_environment.interpretation = asset::ColorInterpretation::srgb;
  auto srgb_layout = asset::packedLayout(srgb_environment.format, srgb_environment.extent, 1, 6);
  if (!srgb_layout) return 193;
  srgb_environment.subresources = std::move(srgb_layout->subresources);
  srgb_environment.data.assign(srgb_layout->byte_size, std::byte{0});
  const auto refused_srgb = asset::projectRadianceSh9(
      srgb_environment, asset::IrradianceSh9Options(std::nullopt, asset::DecodeLimits{}));
  if (refused_srgb ||
      refused_srgb.error().code() != asset::make_error_code(asset::IblError::invalid_interpretation))
    return 194;
  // #290: an installed specular prefilter: the uniform cube of value 2 prefiltered to 2 x 2 with
  // two levels is 2 in the rough level, with alpha 1; a missing sample count is refused with the
  // named category.
  const std::array<std::uint32_t, 2> prefilter_samples{0, 8};
  asset::SpecularPrefilterOptions prefilter_options(std::nullopt, asset::DecodeLimits{});
  prefilter_options.mip_count = 2;
  prefilter_options.base_face_size = 2;
  prefilter_options.sample_counts = prefilter_samples;
  prefilter_options.roughness_mapping = asset::RoughnessMipMapping::linear_in_mip;
  prefilter_options.max_output_bytes = 1U << 20;
  prefilter_options.max_total_samples = 1000;
  const auto prefiltered = asset::prefilterSpecular(environment, prefilter_options);
  if (!prefiltered || prefiltered->mip_levels != 2 || prefiltered->array_layers != 6) return 195;
  const auto *rough_level = prefiltered->find(1, 5);
  float rough_texel[4] = {};
  if (rough_level == nullptr) return 196;
  std::memcpy(rough_texel, prefiltered->data.data() + rough_level->offset, sizeof rough_texel);
  if (rough_texel[0] != 2.0F || rough_texel[2] != 2.0F || rough_texel[3] != 1.0F) return 197;
  prefilter_options.sample_counts = std::span<const std::uint32_t>(prefilter_samples).first(1);
  const auto refused_counts = asset::prefilterSpecular(environment, prefilter_options);
  if (refused_counts ||
      refused_counts.error().code() != asset::make_error_code(asset::IblError::invalid_sample_counts))
    return 198;
  // #290 part 4: an installed IblData built from the same environment (one mip level, a 2 x 2
  // LUT) validates and holds the irradiance E = 2 pi; a scaled rotation is refused by name before
  // any work, and an IblData without a diffuse term is refused by name. All of it is Asset only.
  const std::array<std::uint32_t, 1> single_sample{0};
  asset::SpecularPrefilterOptions single_options(std::nullopt, asset::DecodeLimits{});
  single_options.mip_count = 1;
  single_options.base_face_size = 1;
  single_options.sample_counts = single_sample;
  single_options.roughness_mapping = asset::RoughnessMipMapping::linear_in_mip;
  single_options.max_output_bytes = 1U << 20;
  single_options.max_total_samples = 1000;
  asset::BrdfLutOptions lut_options;
  lut_options.size = 2;
  lut_options.sample_count = 8;
  const asset::IblBuildOptions build_options(
      asset::IrradianceSh9Options(std::nullopt, asset::DecodeLimits{}), single_options,
      lut_options, 1.0, asset::kIdentityRotation);
  auto ibl = asset::buildIblData(environment, build_options);
  if (!ibl || !ibl->irradiance_sh || ibl->specular_mip_count != 1 || !asset::validate(*ibl)) return 199;
  const auto ibl_irradiance = asset::evaluateSh9(*ibl->irradiance_sh, {0.0, 1.0, 0.0});
  if (!ibl_irradiance || std::fabs((*ibl_irradiance)[1] - 2.0 * 3.14159265358979323846) > 1e-12) return 200;
  ibl->irradiance_sh.reset();
  const auto no_diffuse = asset::validate(*ibl);
  if (no_diffuse || no_diffuse.error().code() != asset::make_error_code(asset::IblError::missing_irradiance))
    return 201;
  const asset::IblBuildOptions scaled_options(
      asset::IrradianceSh9Options(std::nullopt, asset::DecodeLimits{}), single_options,
      lut_options, 1.0, std::array<double, 9>{2, 0, 0, 0, 2, 0, 0, 0, 2});
  const auto scaled_rotation = asset::buildIblData(environment, scaled_options);
  if (scaled_rotation ||
      scaled_rotation.error().code() != asset::make_error_code(asset::IblError::invalid_rotation))
    return 202;
  // #342: an installed FontSet validates, the reference fallback selects the second face for a
  // code point only it covers, and a zero face id is refused with the named category.
  asset::FontFace latin;
  latin.id = {1};
  latin.units = {1000};
  latin.glyph_count = 2;
  latin.coverage.ranges = {{0x20, 0x7E}};
  asset::FontFace kana = latin;
  kana.id = {2};
  kana.coverage.ranges = {{0x3040, 0x309F}};
  asset::FontSet fonts;
  fonts.faces = {latin, kana};
  fonts.fallback_chain = {{2}};
  if (!asset::validate(fonts, asset::defaultFontLimits())) return 41;
  const auto chosen = asset::selectFallbackByCoverage(0x3042, {1}, fonts);
  if (!chosen || chosen->value != 2) return 42;
  const auto scaled = asset::fontUnitsToPixelsRounded(500, latin.units, {.em_pixels = 16.0F});
  if (!scaled || *scaled != 8) return 43;
  latin.id = {};
  const auto no_id = asset::validate(latin, asset::defaultFontLimits());
  if (no_id || no_id.error().code() != asset::make_error_code(asset::FontError::invalid_font_id))
    return 44;
  // #342 part 2: an installed two-entry atlas validates with an explicit overlap option, the UV
  // of a content rect is derived from integers, a 26.6 key is built, and an overlap is reported
  // with the named category.
  asset::GlyphAtlas atlas;
  atlas.kind = asset::GlyphRasterKind::coverage;
  atlas.page_extent = {64, 64};
  const auto key_a = asset::makeRasterKey({{1}, {10}}, asset::GlyphRasterKind::coverage, 16.0F);
  const auto key_b = asset::makeRasterKey({{1}, {11}}, asset::GlyphRasterKind::coverage, 16.0F);
  if (!key_a || !key_b || key_a->em_q6 != 1024) return 45;
  asset::GlyphAtlasEntry first;
  first.raster = *key_a;
  first.rect = {0, 0, 20, 20};
  first.content = {2, 2, 16, 16};
  asset::GlyphAtlasEntry second = first;
  second.raster = *key_b;
  second.rect = {20, 0, 20, 20};
  second.content = {22, 2, 16, 16};
  atlas.entries = {first, second};
  const asset::AtlasValidateOptions strict{asset::defaultAtlasLimits(), true};
  if (!asset::validate(atlas, strict)) return 46;
  const asset::GlyphAtlasEntry *found = atlas.find(*key_b);
  if (found == nullptr || found->page != 0) return 47;
  const auto uv = asset::uvFromRect(found->content, atlas.page_extent, 0.0F);
  if (!uv || uv->u0 != 0.34375F || uv->v1 != 0.28125F) return 48;
  atlas.entries[1].rect = {19, 0, 20, 20};
  const auto overlap = asset::validate(atlas, strict);
  if (overlap || overlap.error().code() != asset::make_error_code(asset::FontError::atlas_rect_overlap))
    return 49;
  // #527 (outline contract): an installed hand-built triangle validates, its control box is
  // computed, and a coordinate beyond the safe range is reported with the named category.
  latin.id = {1};
  asset::GlyphOutline outline;
  outline.glyph = {1};
  asset::OutlineContour contour;
  contour.start = {0, 0};
  contour.segments = {{asset::OutlineSegmentKind::line, {}, {}, {100, 0}},
                      {asset::OutlineSegmentKind::line, {}, {}, {0, -100}}};
  outline.contours = {contour};
  if (!asset::validate(outline, asset::defaultOutlineLimits(), latin)) return 61;
  const auto outline_box = asset::outlineControlBox(outline);
  if (!outline_box || outline_box->width != 100 || outline_box->y != -100) return 62;
  outline.contours[0].segments[1].end.x = asset::outline_coordinate_limit + 1;
  const auto bad_outline = asset::validate(outline, asset::defaultOutlineLimits(), latin);
  if (bad_outline ||
      bad_outline.error().code() != asset::make_error_code(asset::FontError::invalid_outline))
    return 63;
  // #343 (distance field): the installed generator makes a valid sdf bitmap of the same outline and
  // refuses a request member it does not accept with the named category.
  outline.contours[0].segments[1].end.x = 0;
  const asset::FieldRequest field_request{.outline = &outline,
                                          .units = asset::FontUnits{100},
                                          .key = asset::GlyphKey{asset::FontId{1}, outline.glyph},
                                          .kind = asset::GlyphRasterKind::sdf,
                                          .em_pixels = 10.0F,
                                          .range_px = 2.0F,
                                          .pad_px = 1,
                                          .edge_value = 0.5F,
                                          .is_signed = true,
                                          .format = asset::PixelFormat::r8,
                                          .flatten_tolerance_px = 0.01F,
                                          .contour_direction = asset::ContourDirection::outer_area_positive,
                                          .overlap_policy = asset::OverlapPolicy::reject,
                                          .limits = asset::defaultFieldLimits(),
                                          .backend_options = {}};
  const auto field = asset::generateGlyphField(field_request);
  if (!field || !field->bitmap || !asset::validate(*field->bitmap)) return 81;
  if (field->effective.backend != "terreate.asset.reference" || field->effective.em_q6 != 640) return 82;
  // The multi-channel kinds are generated: an msdf bitmap of the same outline (four corners, the
  // simple colouring), and an msdf request without its own members is refused by name.
  asset::FieldRequest msdf_request = field_request;
  msdf_request.kind = asset::GlyphRasterKind::msdf;
  msdf_request.format = asset::PixelFormat::rgba8;
  msdf_request.corner_turn_rad = 0.5F;
  msdf_request.edge_coloring = asset::EdgeColoring::simple;
  msdf_request.error_correction = asset::ErrorCorrection::none;
  const auto msdf = asset::generateGlyphField(msdf_request);
  if (!msdf || !msdf->bitmap || msdf->bitmap->kind != asset::GlyphRasterKind::msdf ||
      !asset::validate(*msdf->bitmap) || msdf->effective.corners == 0)
    return 84;
  asset::FieldRequest unsupported_request = field_request;
  unsupported_request.kind = asset::GlyphRasterKind::msdf;
  const auto refused = asset::generateGlyphField(unsupported_request);
  if (refused || refused.error().code() != asset::make_error_code(asset::FieldError::invalid_option))
    return 83;

  // #343 (packing): an installed planAtlas packs two items into a validated plan and
  // packAtlas writes its pixels; a duplicate key is reported with the named category.
  const asset::PackOptions pack_options{
      asset::AtlasPackPolicy{.padding_px = 1, .allow_rotate = false, .page_extent = {8, 8}, .max_pages = 1},
      asset::defaultAtlasLimits(), asset::PackAlgorithm::shelf, asset::PadFill::replicate_edge,
      asset::GlyphRasterKind::coverage, std::nullopt};
  const asset::RasterKey pack_a{{{1}, {1}}, asset::GlyphRasterKind::coverage, 1024};
  const asset::RasterKey pack_b{{{1}, {2}}, asset::GlyphRasterKind::coverage, 1024};
  const std::array<asset::PackItem, 2> pack_items{asset::PackItem{pack_a, 2, 2, 0, -2},
                                                  asset::PackItem{pack_b, 2, 2, 0, -2}};
  const auto pack_plan = asset::planAtlas(pack_items, pack_options);
  if (!pack_plan || !pack_plan->pages.empty() || pack_plan->entries.size() != 2 ||
      pack_plan->entries[0].content.x != 1)
    return 64;
  const std::array<asset::PackItem, 2> pack_twice{pack_items[0], pack_items[0]};
  const auto pack_dup = asset::planAtlas(pack_twice, pack_options);
  if (pack_dup || pack_dup.error().code() != asset::make_error_code(asset::PackError::duplicate_item))
    return 65;
  asset::GlyphBitmap pack_bitmap;
  pack_bitmap.key = pack_a.glyph;
  pack_bitmap.image.format = asset::PixelFormat::r8;
  pack_bitmap.image.interpretation = asset::ColorInterpretation::linear;
  pack_bitmap.image.extent = {2, 2, 1};
  auto pack_layout = asset::packedLayout(pack_bitmap.image.format, pack_bitmap.image.extent, 1, 1);
  if (!pack_layout) return 66;
  pack_bitmap.image.data.assign(pack_layout->byte_size, std::byte{7});
  pack_bitmap.image.subresources = std::move(pack_layout->subresources);
  const std::array<asset::GlyphBitmap, 1> pack_bitmaps{pack_bitmap};
  const std::array<asset::RasterKey, 1> pack_rasters{pack_a};
  const auto packed_atlas = asset::packAtlas(pack_bitmaps, pack_rasters, pack_options);
  if (!packed_atlas || packed_atlas->pages.size() != 1 || packed_atlas->pages[0].data.size() != 64 ||
      packed_atlas->pages[0].data[0] != std::byte{7})
    return 67;
  // #276 part 2: an installed ModelData with a two-node hierarchy validates, and
  // a cycle is reported with the named category.
  asset::ModelData model;
  auto box = asset::box({});
  if (!box) return 12;
  model.meshes.push_back(std::move(*box));
  model.materials.emplace_back();
  model.primitives.push_back({0, 0});
  model.model_meshes.push_back({"mesh", {0}});
  model.nodes.resize(2);
  model.nodes[0].children = {1};
  model.nodes[1].mesh = 0;
  model.scenes.push_back({"main", {0}});
  model.default_scene = 0;
  if (!asset::validate(model)) return 13;
  model.nodes[1].children = {0};
  const auto cyclic = asset::validate(model);
  if (cyclic || cyclic.error().code() != asset::make_error_code(asset::ModelDataError::node_cycle))
    return 14;
  // #325: an installed KTX2 parser refuses an input that is not KTX2 with the named category.
  const std::vector<std::byte> not_ktx2(80, std::byte{0});
  const auto ktx = asset::parseKtx2({not_ktx2, asset::makeSourceIdentity("a.ktx2")});
  if (ktx || ktx.error().code() != asset::make_error_code(asset::DecodeError::malformed_input))
    return 60;
  // #280: an installed MemoryResolver resolves through a bounded ResolveSession
  // and records provenance; an absent resolver and a bad reference fail with
  // the named categories.
  asset::MemoryResolver memory;
  if (!memory.add("models/a.bin", std::vector<std::byte>(4, std::byte{1}))) return 15;
  asset::ResolveSession session{asset::ResourceResolverView::bind(memory),
                                asset::defaultDecodeLimits(),
                                asset::makeSourceIdentity("models/scene.gltf")};
  const auto resolved = session.resolve(session.makeRequest("a.bin", asset::ResourceKind::buffer));
  if (!resolved || resolved->size() != 4 || session.provenance().resources.size() != 1 ||
      session.provenance().resources[0].request.normalized != "models/a.bin")
    return 16;
  const auto escaped = session.resolve(session.makeRequest("../../x", asset::ResourceKind::buffer));
  if (escaped ||
      escaped.error().code() != asset::make_error_code(asset::ResolveError::reference_rejected))
    return 17;
  asset::ResolveSession bare{asset::ResourceResolverView{}, asset::defaultDecodeLimits(), {}};
  const auto none = bare.resolve(bare.makeRequest("a.bin", asset::ResourceKind::buffer));
  if (none || none.error().code() != asset::make_error_code(asset::ResolveError::no_resolver))
    return 18;
  // #290: an installed integrateBrdfLut makes a 2x2 rg32f LUT whose values are in [0, 1], an
  // unselected size is refused with the named category, and integrateBrdfTexel runs.
  const auto brdf = asset::integrateBrdfLut({.size = 2, .sample_count = 16});
  if (!brdf || brdf->format != asset::PixelFormat::rg32f || brdf->data.size() != 2 * 2 * 8 ||
      !asset::validate(*brdf)) return 120;
  const auto brdf_none = asset::integrateBrdfLut({.sample_count = 16});
  if (brdf_none ||
      brdf_none.error().code() != asset::make_error_code(asset::BrdfLutError::invalid_size))
    return 121;
  const auto brdf_texel = asset::integrateBrdfTexel({.ndotv = 1.0, .roughness = 1.0 / 65536.0}, 4);
  if (brdf_texel[0] < 0.99 || brdf_texel[1] > 0.01) return 122;
  // #301 (shaping contract): an installed ShapeResult of two glyphs validates against a hand-built
  // font set, clusters and measures; ill-formed UTF-8 is replaced by one U+FFFD.
  const asset::ShapeLimits shape_limits = asset::defaultShapeLimits();
  std::vector<asset::DecodedCodepoint> decoded;
  if (!asset::decodeUtf8("a\xE2\x82", asset::Utf8Policy::replace_fffd, decoded, shape_limits) ||
      decoded.size() != 2 || decoded[1].cp != 0xFFFD || decoded[1].byte_length != 2)
    return 130;
  asset::FontFace shape_face;
  shape_face.id = asset::FontId{1};
  shape_face.units = asset::FontUnits{1000};
  shape_face.metrics = {.ascender = 800, .descender = -200, .line_gap = 0};
  shape_face.glyph_count = 8;
  asset::FontSet shape_set;
  shape_set.faces.push_back(shape_face);
  const asset::ShapeRequest shape_request("ab", asset::FontId{1}, asset::Direction::ltr,
                                          asset::kScriptLatn, asset::LanguageTag{}, {},
                                          asset::Utf8Policy::error, asset::MissingCoverage::notdef);
  if (!asset::validate(shape_request, shape_set, shape_limits)) return 131;
  asset::ShapeResult shaped;
  shaped.glyphs.push_back({{asset::FontId{1}, asset::GlyphId{3}}, 500, 0, 0, 0, 0,
                           asset::ShapedGlyphFlags::none});
  shaped.glyphs.push_back({{asset::FontId{1}, asset::GlyphId{4}}, 500, 0, 0, 0, 1,
                           asset::ShapedGlyphFlags::none});
  shaped.runs.push_back({asset::FontId{1}, asset::FontUnits{1000}, asset::Direction::ltr,
                         asset::kScriptLatn, 0, 0, 2, 0, 2});
  if (!asset::validate(shaped, 2, shape_set, shape_limits)) return 132;
  const auto shape_clusters = asset::buildClusters(shaped);
  if (!shape_clusters || shape_clusters->size() != 2 || (*shape_clusters)[1].text_begin != 1) return 133;
  const auto shape_metrics = asset::measureShaped(shaped, shape_set, asset::FontScale{16.0F, false});
  if (!shape_metrics || shape_metrics->width != 16.0F || shape_metrics->ascent != 12.8F) return 134;
  shaped.glyphs[1].cluster = 5;
  const auto shape_bad = asset::validate(shaped, 2, shape_set, shape_limits);
  if (shape_bad || shape_bad.error().code() !=
                       asset::make_error_code(asset::TextShapeError::invalid_shape_result))
    return 135;
  // #301 (shaper): an installed shapeText shapes "ab" with the SimpleShaper, an unbound shaper is
  // named, and an empty selector is refused by itemizeFonts.
  shape_set.faces[0].coverage.ranges = {{0x61, 0x62}};
  ShapeSmokeSource shape_source;
  ShapeSmokeSelector shape_selector;
  asset::SimpleShaper simple{asset::GlyphSourceView::bind(shape_source)};
  const auto shape_done =
      asset::shapeText(shape_request, shape_set, asset::FallbackSelector::bind(shape_selector),
                       asset::ShaperView::bind(simple), asset::SimpleShaper::capabilities(), shape_limits);
  if (!shape_done || shape_done->glyphs.size() != 2 || shape_done->glyphs[1].x_advance != 200 ||
      shape_done->glyphs[1].cluster != 1 || shape_done->runs.size() != 1)
    return 136;
  const auto shape_unbound =
      asset::shapeText(shape_request, shape_set, asset::FallbackSelector::bind(shape_selector),
                       asset::ShaperView{}, asset::SimpleShaper::capabilities(), shape_limits);
  if (shape_unbound ||
      shape_unbound.error().code() != asset::make_error_code(asset::TextShapeError::shaper_not_bound))
    return 137;
  const auto shape_runs = asset::itemizeFonts(decoded, shape_set, asset::FontId{1},
                                              asset::FallbackSelector{}, asset::MissingCoverage::notdef,
                                              shape_limits);
  if (shape_runs || !asset::isFontInheritingCodepoint(0x0301)) return 138;
  // #301 (layout): the installed simpleBreakOpportunities and layoutLines break "ab cd" after the
  // space and lay the shaped "ab" out in one line.
  std::vector<asset::BreakOpportunity> smoke_breaks;
  if (!asset::simpleBreakOpportunities("ab cd", asset::Utf8Policy::error, shape_limits, smoke_breaks) ||
      smoke_breaks.size() != 1 || smoke_breaks[0].text_offset != 3 || smoke_breaks[0].hang_begin != 2)
    return 139;
  const asset::LayoutOptions smoke_layout_options(asset::kNoWrap, asset::TextAlignment::center,
                                                  16.0F, asset::LineHeight::fromFonts(),
                                                  asset::OverflowPolicy::allow, 8);
  const auto smoke_layout =
      asset::layoutLines(*shape_done, {}, shape_set, smoke_layout_options, shape_limits);
  if (!smoke_layout || smoke_layout->lines.size() != 1 || smoke_layout->lines[0].glyph_end != 2 ||
      smoke_layout->lines[0].baseline_y_px != 12.8F)
    return 140;
  const asset::LayoutOptions smoke_bad_options(0.0F, asset::TextAlignment::left, 16.0F,
                                               asset::LineHeight::fromFonts(),
                                               asset::OverflowPolicy::allow, 8);
  const auto smoke_bad = asset::layoutLines(*shape_done, {}, shape_set, smoke_bad_options, shape_limits);
  if (smoke_bad || smoke_bad.error().code() !=
                       asset::make_error_code(asset::TextShapeError::invalid_layout_options))
    return 141;
  // #560 part 2: layoutBidiLines puts the shaped "ab" in one line of one segment (the same
  // baseline as layoutLines), and the rule L1 table knows the space.
  const std::vector<asset::BidiParagraph> smoke_paragraphs{{0, 2, 0}};
  const asset::BidiLayoutOptions smoke_bidi_options(asset::kNoWrap, asset::BidiAlignment::start,
                                                    16.0F, asset::LineHeight::fromFonts(),
                                                    asset::OverflowPolicy::allow, 8);
  const auto smoke_bidi = asset::layoutBidiLines(*shape_done, "ab", asset::Utf8Policy::error,
                                                 smoke_paragraphs, {}, shape_set,
                                                 smoke_bidi_options, shape_limits);
  if (!smoke_bidi || smoke_bidi->lines.size() != 1 || smoke_bidi->lines[0].segments.size() != 1 ||
      smoke_bidi->lines[0].baseline_y_px != 12.8F ||
      asset::bidiResetClass(U' ') != asset::BidiResetClass::whitespace)
    return 142;
  std::puts("package.asset: mesh=PASS");
  return 0;
}
]=])
terreate_build_consumer(asset_only_runtime "${asset_only_PREFIX}" Asset
  "${_asset_source}" "package\\.asset: mesh=PASS")

# Geometry (#326) alone: CPU-only and independent of Asset, so the install has no Asset, no Vulkan
# and no GLFW. The consumer includes every installed public header and calls the installed symbols.
terreate_package_configure_and_install(geometry_only OFF OFF OFF ON OFF)
set(_geometry_source [=[
#include <terreate/geometry/bounds.hpp>
#include <terreate/geometry/cull.hpp>
#include <terreate/geometry/frustum.hpp>
#include <terreate/geometry/geometry_error.hpp>
#include <terreate/geometry/intersection.hpp>
#include <terreate/geometry/matrix.hpp>
#include <terreate/geometry/matrix_ops.hpp>
#include <terreate/geometry/pick.hpp>
#include <terreate/geometry/ray.hpp>
#include <terreate/geometry/shapes.hpp>
#include <terreate/geometry/vector.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Geometry must not expose Vulkan or GLFW"
#endif

int main() {
  namespace geometry = terreate::geometry;
  if (geometry::dot({1.0F, 2.0F, 3.0F}, {4.0F, 5.0F, 6.0F}) != 32.0F) return 1;
  if (geometry::cross({1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F}) != geometry::Vec3{0.0F, 0.0F, 1.0F}) return 2;
  if (geometry::length({3.0F, 4.0F, 12.0F}) != 13.0F) return 3;
  const auto unit = geometry::normalize({0.0F, 0.0F, 2.0F});
  if (!unit || *unit != geometry::Vec3{0.0F, 0.0F, 1.0F}) return 4;
  const auto zero = geometry::normalize({0.0F, 0.0F, 0.0F});
  if (zero || zero.error().code() != geometry::make_error_code(geometry::GeometryError::zero_length_vector)) return 5;
  // Column-major: the translation of a glTF matrix is in elements 12..14.
  geometry::Mat4 translate = geometry::identity();
  translate[12] = 10.0F;
  translate[13] = 20.0F;
  translate[14] = 30.0F;
  if (geometry::transformPoint(geometry::multiply(translate, geometry::identity()), {1.0F, 2.0F, 3.0F}) !=
      geometry::Vec3{11.0F, 22.0F, 33.0F}) return 6;
  const auto box = geometry::makeAabb({{0.0F, 0.0F, 0.0F}, {1.0F, 2.0F, 3.0F}});
  if (!box) return 7;
  const auto inverted = geometry::makeAabb({{1.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 1.0F}});
  if (inverted || inverted.error().code() != geometry::make_error_code(geometry::GeometryError::invalid_extent)) return 8;
  if (!geometry::makeSphere({{0.0F, 0.0F, 0.0F}, 1.0F}) || geometry::makeSphere({{0.0F, 0.0F, 0.0F}, -1.0F})) return 9;
  const geometry::Obb obb{{0.0F, 0.0F, 0.0F},
                          {geometry::Vec3{1.0F, 0.0F, 0.0F}, geometry::Vec3{0.0F, 1.0F, 0.0F}, geometry::Vec3{0.0F, 0.0F, 1.0F}},
                          {1.0F, 1.0F, 1.0F}};
  if (!geometry::makeObb(obb)) return 10;
  const auto plane = geometry::makePlane({{0.0F, 2.0F, 0.0F}, -4.0F});
  if (!plane || plane->d != -2.0F || !geometry::validate(*plane)) return 11;
  if (geometry::Intersection::intersecting == geometry::Intersection::outside) return 12;
  // Bounds (#327): the installed symbols of bounds.hpp and matrix_ops.hpp.
  const std::array<float, 6> positions{0.0F, 1.0F, 2.0F, 3.0F, -1.0F, 5.0F};
  const auto bounds = geometry::computeAabb(positions, 3);
  if (!bounds || bounds->min != geometry::Vec3{0.0F, -1.0F, 2.0F} ||
      bounds->max != geometry::Vec3{3.0F, 1.0F, 5.0F}) return 13;
  const auto moved = geometry::transformAabb(translate, *bounds);
  if (!moved || moved->min != geometry::Vec3{10.0F, 19.0F, 32.0F}) return 14;
  const auto inverse = geometry::invert(translate);
  if (!inverse || geometry::transformPoint(*inverse, {10.0F, 20.0F, 30.0F}) != geometry::Vec3{0.0F, 0.0F, 0.0F}) return 15;
  geometry::Mat4 singular{};
  const auto none = geometry::invert(singular);
  if (none || none.error().code() != geometry::make_error_code(geometry::GeometryError::singular_matrix)) return 16;
  // Frustum and culling (#327): the installed symbols of frustum.hpp and cull.hpp.
  geometry::Mat4 ortho{};
  ortho[0] = 0.5F;   // x in [-2, 2]
  ortho[5] = -1.0F;  // y in [-1, 1] (Vulkan: clip y points down)
  ortho[10] = -0.25F; // depth 1..5, zero to one
  ortho[14] = -0.25F;
  ortho[15] = 1.0F;
  const auto frustum = geometry::extractFrustum(
      ortho, {.depth = geometry::DepthRange::zero_to_one, .reversed_z = false, .normalize_planes = true});
  if (!frustum || frustum->plane_count != 6 || !frustum->normalized) return 17;
  if (frustum->planes[static_cast<std::size_t>(geometry::FrustumPlane::left)].d != 2.0F) return 18;
  if (geometry::extractFrustum(ortho, geometry::FrustumOptions{})) return 19;
  const std::array<geometry::Aabb, 2> boxes{geometry::Aabb{{-0.5F, -0.5F, -4.0F}, {0.5F, 0.5F, -2.0F}},
                                            geometry::Aabb{{5.0F, 0.0F, -4.0F}, {6.0F, 1.0F, -2.0F}}};
  if (geometry::classify(*frustum, boxes[0]) != geometry::Intersection::inside) return 20;
  if (geometry::classify(*frustum, boxes[1]) != geometry::Intersection::outside) return 21;
  std::array<std::uint32_t, 2> visible{};
  const auto visible_count = geometry::cullAabbs(*frustum, boxes, visible);
  if (!visible_count || *visible_count != 1 || visible[0] != 0) return 22;
  std::array<std::uint32_t, 1> too_small{};
  const auto refused = geometry::cullAabbs(*frustum, boxes, too_small);
  if (refused || refused.error().code() != geometry::make_error_code(geometry::GeometryError::output_too_small)) return 23;
  const auto ray = geometry::makeRay({{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F}, 0.0F, 100.0F});
  if (!ray || geometry::makeRay({{0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 0.0F, 1.0F})) return 24;
  const auto slab = geometry::rayAabb(*ray, boxes[0]);
  if (!slab || slab->t_near != 2.0F || slab->t_far != 4.0F) return 25;
  const geometry::TriangleOptions triangle_options{geometry::CullMode::back, 1.0e-12};
  const auto triangle_hit = geometry::rayTriangle(
      *ray, {{-1.0F, -1.0F, -3.0F}, {1.0F, -1.0F, -3.0F}, {0.0F, 1.0F, -3.0F}}, triangle_options);
  if (!triangle_hit || triangle_hit->t != 3.0F || !triangle_hit->front_face) return 26;
  const std::array<geometry::PickTarget, 2> targets{geometry::PickTarget{7, boxes[1]}, geometry::PickTarget{9, boxes[0]}};
  const auto picked = geometry::pickNearestAabb(*ray, targets);
  if (!picked || picked->id != 9) return 27;
  const auto screen_ray = geometry::screenToRay({0.0F, 0.0F, 100.0F, 100.0F}, {50.0F, 50.0F}, geometry::identity(),
      {.depth = geometry::DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false});
  if (!screen_ray || screen_ray->direction != geometry::Vec3{0.0F, 0.0F, 1.0F}) return 28;
  std::puts("package.geometry: types=PASS");
  return 0;
}
]=])
terreate_build_consumer(geometry_only_runtime "${geometry_only_PREFIX}" Geometry
  "${_geometry_source}" "package\\.geometry: types=PASS")

# Rendering alone (with its dependencies Geometry and Core): CPU-only, so the install has no Asset,
# no Vulkan and no GLFW. The consumer includes every installed public header and calls the
# installed symbols.
terreate_package_configure_and_install(rendering_only OFF OFF OFF ON ON)
set(_rendering_source [=[
#include <terreate/rendering/rendering_error.hpp>
#include <terreate/rendering/depth_sort.hpp>
#include <terreate/rendering/light.hpp>
#include <terreate/rendering/material.hpp>
#include <terreate/rendering/transform.hpp>
#include <terreate/rendering/view.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <system_error>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Rendering must not expose Vulkan or GLFW"
#endif

int main() {
  namespace rendering = terreate::rendering;
  const rendering::Transform transform{.translation = {1.0F, 2.0F, 3.0F}};
  const terreate::geometry::Mat4 matrix = rendering::toMatrix(transform);
  if (matrix[12] != 1.0F || matrix[13] != 2.0F || matrix[14] != 3.0F) return 1;
  const auto look = rendering::lookAt({0.0F, 0.0F, 5.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
  if (!look) return 2;
  const auto degenerate = rendering::lookAt({0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F});
  if (degenerate || degenerate.error().code() != rendering::make_error_code(rendering::RenderingError::degenerate_view)) return 3;
  const auto spot = rendering::makeSpotLight(transform, {1.0F, 1.0F, 1.0F}, 10.0F, std::nullopt, 0.1F, 0.5F);
  if (!spot || spot->position[2] != 3.0F || spot->direction[2] != -1.0F) return 4;
  const auto bad_light = rendering::makePointLight(transform, {2.0F, 1.0F, 1.0F}, 1.0F, std::nullopt);
  if (bad_light || bad_light.error().code() != rendering::make_error_code(rendering::RenderingError::invalid_light_value)) return 5;
  const auto depth_view = rendering::makeView(*look, terreate::geometry::identity(), {.depth = terreate::geometry::DepthRange::zero_to_one, .reversed_z = false, .infinite_far = false});
  if (!depth_view || rendering::viewDepth(*depth_view, terreate::geometry::Vec3{0.0F, 0.0F, 0.0F}) != 5.0F) return 6;
  std::array<std::uint32_t, 2> order{0, 1};
  const std::array<float, 2> depths{1.0F, 2.0F};
  const auto nan_keys = rendering::sortByDepth(order, depths, rendering::DepthSortOrder::back_to_front);
  if (!nan_keys || *nan_keys != 0 || order[0] != 1) return 7;
  std::puts("package.rendering: types=PASS");
  return 0;
}
]=])
terreate_build_consumer(rendering_only_runtime "${rendering_only_PREFIX}" Rendering
  "${_rendering_source}" "package\\.rendering: types=PASS")

# Ui alone (with its only dependency Core): CPU-only, so the install has no Asset, Geometry, Rendering,
# no Vulkan and no GLFW. The consumer includes every installed public header and calls the installed
# symbols (a stack with a measured label).
terreate_package_configure_and_install(ui_only OFF OFF OFF OFF OFF ON)
set(_ui_source [=[
#include <terreate/ui/input.hpp>
#include <terreate/ui/interaction.hpp>
#include <terreate/ui/semantics.hpp>
#include <terreate/ui/layout.hpp>
#include <terreate/ui/node.hpp>
#include <terreate/ui/types.hpp>
#include <terreate/ui/ui_error.hpp>

#include <cstdio>
#include <string>
#include <system_error>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Ui must not expose Vulkan or GLFW"
#endif

namespace ui = terreate::ui;

struct FixedMeasurer {
  terreate::Result<ui::Size2> operator()(const ui::MeasureRequest &request) const {
    return ui::Size2{request.width_constrained ? request.available_width_px : 40.0F, 20.0F};
  }
};

int main() {
  ui::Node root = ui::makeAnchored(ui::no_parent, ui::HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
  root.container = ui::Container::stack;
  root.stack = {ui::StackDirection::start_to_end, ui::MainAlign::start, 0.0F, {0, 0, 0, 0}};
  ui::Node a = ui::makeFlow(0, ui::HorizontalMode::logical, {10, 0}, 0.0F, ui::CrossAlign::stretch);
  ui::Node b = ui::makeFlow(0, ui::HorizontalMode::logical, {0, 0}, 1.0F, ui::CrossAlign::stretch);
  b.content_sized = true;
  const ui::Node nodes[] = {root, a, b};
  FixedMeasurer measurer;
  const auto result = ui::layout(nodes, {{100.0F, 30.0F}, ui::Direction::rtl, 1.0F, ui::SnapPolicy::edges},
                                 ui::MeasureView::bind(measurer));
  if (!result || result->size() != 3) return 1;
  const auto &laid = *result;
  // Right to left: the fixed child is at the right edge, the weighted one takes the rest.
  if (laid[1].rect.min.x != 90.0F || laid[1].rect.max.x != 100.0F) return 2;
  if (laid[2].rect.min.x != 0.0F || laid[2].rect.max.x != 90.0F || !laid[2].measured) return 3;
  if (!ui::validate(laid) || ui::dump(laid).empty()) return 4;
  const ui::Node broken[] = {root, ui::makeAnchored(1, ui::HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0})};
  const auto cycle = ui::layout(broken, {{1.0F, 1.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none}, {});
  if (cycle || cycle.error().code() != ui::make_error_code(ui::UiError::invalid_parent)) return 5;
  if (std::string(ui::ui_error_category().name()) != "terreate.ui") return 6;
  // Interaction (#300): the installed hit test and state machine, no window, no Platform.
  {
    std::vector<ui::Node> tree = {root, ui::makeAbsolute(0, ui::HorizontalMode::physical, {10, 10}, {40, 20})};
    tree[0].container = ui::Container::none;
    const auto laid_tree = ui::layout(tree, {{100.0F, 100.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none}, {});
    if (!laid_tree) return 7;
    const std::vector<ui::NodeInteraction> flags = {ui::inert_node, ui::focusable_node};
    const ui::InteractionView view{tree, *laid_tree, flags};
    const auto hit = ui::hitTest(*laid_tree, flags, {20.5F, 15.5F});
    if (!hit || hit->target != 1 || ui::hitTest(*laid_tree, flags, {50.0F, 15.5F})->node != ui::no_node) return 8;
    ui::InteractionState state;
    std::vector<ui::InteractionEvent> events;
    const ui::InteractionOptions options{ui::CapturePolicy::automatic_while_pressed,
                                         ui::FocusOnPress::primary_press, ui::TabWrap::wrap, 40.0F, 4.0F};
    const ui::InputEvent script[] = {
        ui::PointerMoved{{20.5F, 15.5F}},
        ui::ButtonPressed{ui::primary_button, {false, false, false, false}},
        ui::ButtonReleased{ui::primary_button, {false, false, false, false}},
        ui::TextInput{U'a'}};
    for (const ui::InputEvent &event : script) {
      if (!ui::processEvent(state, view, options, event, events)) return 9;
    }
    // hover_enter, pointer_down, capture_began, focus_gained, pointer_up, click, capture_ended, text_forwarded
    if (events.size() != 8 || events[5].kind != ui::InteractionEventKind::click || state.focused != 1) return 10;
    const auto refused = ui::processEvent(state, view, ui::InteractionOptions{}, script[0], events);
    if (refused || events.size() != 8) return 11;
    if (!ui::revalidate(state, view, events) || events.size() != 8) return 12;
    if (ui::dump(events).empty()) return 13;
  }
  // Scrolling (#300 part 2): a scroll container, the offset array, the wheel and scrollIntoView
  // through the installed headers.
  {
    ui::Node plain_root = ui::makeAnchored(ui::no_parent, ui::HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0});
    const std::vector<ui::Node> list = {
        plain_root,
        ui::makeScrollContainer(ui::makeAbsolute(0, ui::HorizontalMode::physical, {0, 0}, {100, 50}),
                                ui::ScrollAxes::vertical),
        ui::makeAbsolute(1, ui::HorizontalMode::physical, {0, 0}, {100, 200})};
    std::vector<ui::ScrollOffset> offsets(list.size(), ui::ScrollOffset{0.0F, 0.0F});
    const ui::LayoutOptions list_options{{200.0F, 100.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none};
    if (ui::layout(list, list_options, {})) return 14;  // no offset array: refused
    const auto scrolled = ui::layout(list, list_options, offsets, {});
    if (!scrolled || (*scrolled)[1].scroll.max_offset.y != 150.0F) return 15;
    const std::vector<ui::NodeInteraction> list_flags(list.size(), ui::inert_node);
    const ui::InteractionOptions list_interaction{ui::CapturePolicy::none, ui::FocusOnPress::never,
                                                  ui::TabWrap::wrap, 20.0F, 4.0F};
    ui::InteractionState list_state;
    std::vector<ui::InteractionEvent> list_events;
    const ui::InteractionView list_view{list, *scrolled, list_flags, offsets};
    if (!ui::processEvent(list_state, list_view, list_interaction, ui::PointerMoved{{10.5F, 10.5F}}, list_events)) return 16;
    if (!ui::processEvent(list_state, list_view, list_interaction,
                          ui::Scrolled{{0.0F, 2.0F}, ui::ScrollUnit::lines}, list_events)) return 17;
    if (list_events.size() != 1 || list_events[0].kind != ui::InteractionEventKind::scroll_changed ||
        list_events[0].scroll_offset.y != 40.0F) return 18;
    const auto into = ui::scrollIntoView(list, *scrolled, offsets, 1, 2, ui::ScrollIntoViewOptions{0.0F});
    if (!into || into->y != 0.0F) return 19;
  }
  std::puts("package.ui: layout=PASS");
  return 0;
}
]=])
terreate_build_consumer(ui_only_runtime "${ui_only_PREFIX}" Ui
  "${_ui_source}" "package\\.ui: layout=PASS")

terreate_package_configure_and_install(platform_only ON OFF)
# The installed Platform runs on GLFW's null backend, which needs no display.
set(_platform_source [=[
#include <terreate/platform/runtime.hpp>
#include <terreate/platform/window.hpp>

#include <cstdio>
#include <type_traits>

int main() {
  static_assert(!std::is_copy_constructible_v<terreate::platform::Runtime>);
  auto runtime = terreate::platform::createRuntime(
      {.backend = terreate::platform::PlatformBackend::null});
  if (!runtime || runtime->backend() != terreate::platform::PlatformBackend::null) return 1;
  {
    auto window = terreate::platform::createWindow(
        *runtime, {.width = 64, .height = 32, .title = "package"});
    if (!window || window->nativeHandle() == nullptr || runtime->liveWindowCount() != 1) return 2;
    const auto size = window->size();
    if (!size || size->width != 64 || size->height != 32) return 3;
    // #348: the installed event surface. A quiet poll hands over nothing.
    if (!window->id() || !runtime->pollEvents()) return 5;
    const auto quiet = runtime->pollEvents();
    if (!quiet || !quiet->events.empty() || quiet->dropped != 0) return 6;
  }
  if (runtime->liveWindowCount() != 0) return 4;
  std::puts("package.platform: runtime=PASS");
  return 0;
}
]=])
terreate_build_consumer(platform_only_runtime "${platform_only_PREFIX}" Platform
  "${_platform_source}")

# The installed Integration (#363) on GLFW's null backend, which names no surface
# extensions, so every refusal is explicit.
set(_integration_source [=[
#include <terreate/integration/platform_graphics/surface.hpp>

#include <cstdio>
#include <utility>

int main() {
  namespace integration = terreate::integration::platform_graphics;
  namespace platform = terreate::platform;
  auto runtime = platform::createRuntime({.backend = platform::PlatformBackend::null});
  if (!runtime) return 1;
  auto window = platform::createWindow(*runtime, {.width = 64, .height = 32, .title = "package"});
  if (!window) return 2;
  const auto capabilities = terreate::graphics::queryInstanceCapabilities();
  if (!capabilities) return 3;
  terreate::graphics::InstanceDescription description;
  description.api_version = capabilities->loader_api_version;
  const auto plan = terreate::graphics::resolveInstance(description, *capabilities);
  if (!plan) return 4;
  const auto instance = terreate::graphics::createInstance(*plan);
  if (!instance) return 5;
  const auto refused = integration::createWindowSurface(*instance, *runtime, *window);
  if (refused || refused.error().code() !=
                     platform::make_error_code(platform::PlatformError::vulkan_unavailable))
    return 6;
  platform::Window moved = std::move(*window);
  const auto mismatch = integration::createWindowSurface(*instance, *runtime, *window);
  if (mismatch || mismatch.error().code() !=
                      integration::make_error_code(integration::SurfaceError::parent_mismatch))
    return 7;
  std::puts("package.integration: runtime=PASS");
  return 0;
}
]=])
terreate_build_consumer(integration_runtime "${all_components_PREFIX}"
  IntegrationPlatformGraphics "${_integration_source}")

# The installed Asset-Graphics Integration (#279): a consumer that includes only
# its header plans a generated mesh on the CPU, applies the plan to a pipeline
# description and sees the named errors. No device is needed.
set(_asset_graphics_source [=[
#include <terreate/integration/asset_graphics/compressed_image_upload.hpp>
#include <terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/glyph_index.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload.hpp>
#include <terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/glyph_placement.hpp>
#include <terreate/integration/asset_graphics/glyph_render.hpp>
#include <terreate/integration/asset_graphics/glyph_shaders.hpp>
#include <terreate/integration/asset_graphics/ibl_upload.hpp>
#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/image_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload.hpp>
#include <terreate/integration/asset_graphics/mesh_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/image_upload_convenience.hpp>
#include <terreate/integration/asset_graphics/texture_upload.hpp>
#include <terreate/integration/asset_graphics/shaped_placement.hpp>

#include <terreate/asset/primitives.hpp>

#include <cstdio>
#include <vector>

int main() {
  namespace asset = terreate::asset;
  namespace ag = terreate::integration::asset_graphics;
  auto box = asset::box({});
  if (!box) return 1;
  const asset::AttributeKey position{asset::AttributeSemantic::position, 0, {}};
  const asset::AttributeKey texcoord{asset::AttributeSemantic::texcoord, 0, {}};
  ag::MeshUploadDescription description;
  description.attributes = {{position, 0}, {texcoord, 1}};
  const auto plan = ag::planMeshUpload(*box, description);
  if (!plan) return 2;
  if (plan->binding.stride != 20 || plan->vertex_count != 24 || plan->index_count != 36 ||
      plan->index_type != vk::IndexType::eUint16 || plan->unmapped.size() != 1 ||
      plan->vertex_bytes.size() != 24 * 20 || !plan->index_buffer)
    return 3;
  terreate::graphics::GraphicsPipelineDescription pipeline;
  plan->applyTo(pipeline);
  if (pipeline.vertex_attributes.size() != 2 || pipeline.vertex_bindings.size() != 1 ||
      pipeline.topology != vk::PrimitiveTopology::eTriangleList)
    return 4;
  const auto refused = ag::planMeshUpload(*box, {});
  if (refused || refused.error().code() != ag::make_error_code(ag::MeshUploadError::no_attributes))
    return 5;
  // Part 2: an ImageData is planned on the CPU (sRGB maps to the sRGB format, rgb8 is refused).
  terreate::asset::ImageData image;
  image.format = terreate::asset::PixelFormat::rgba8;
  image.extent = {2, 2, 1};
  auto layout = terreate::asset::packedLayout(image.format, image.extent, 1, 1);
  if (!layout) return 6;
  image.data.assign(layout->byte_size, std::byte{0});
  image.subresources = layout->subresources;
  const auto image_plan = ag::planImageUpload(image);
  if (!image_plan || image_plan->format != vk::Format::eR8G8B8A8Srgb ||
      image_plan->subresources.size() != 1 ||
      image_plan->copy_layout != vk::ImageLayout::eTransferDstOptimal)
    return 7;
  image.format = terreate::asset::PixelFormat::rgb8;
  const auto refused_image = ag::planImageUpload(image);
  if (refused_image || refused_image.error().code() != ag::make_error_code(ag::ImageUploadError::unsupported_format))
    return 8;
  // #463: the default mapping and the plan that reports it, on the CPU.
  const auto defaulted = ag::planMeshUploadWithDefaults(*box, {});
  if (!defaulted || !defaulted->used_default_attributes || defaulted->attributes.size() != 3 ||
      ag::defaultMeshAttributeBindings(*box).size() != 3)
    return 9;
  // #463 images: the convenience description asks for the sampled layout by default.
  image.format = terreate::asset::PixelFormat::rgba8;
  const auto image_defaulted = ag::planImageUploadWithDefaults(image, {});
  if (!image_defaulted || image_defaulted->layout_transition != ag::LayoutTransition::shader_read_only ||
      image_defaulted->final_layout != vk::ImageLayout::eShaderReadOnlyOptimal)
    return 10;
  // #325 step 3: a block-compressed image is planned on the CPU (sRGB maps to the sRGB block
  // format, a format without an sRGB variant refuses sRGB by name), and the support check reports
  // a device that lacks the format.
  terreate::asset::CompressedImageData compressed;
  compressed.format = terreate::asset::CompressedFormat::bc7_rgba;
  compressed.interpretation = terreate::asset::ColorInterpretation::srgb;
  compressed.alpha = terreate::asset::AlphaMode::straight;
  compressed.extent = {5, 3, 1};
  compressed.levels.push_back({0, 2 * 16});
  compressed.data.assign(2 * 16, std::byte{0});
  const auto compressed_plan = ag::planCompressedImageUpload(compressed);
  if (!compressed_plan || compressed_plan->format != vk::Format::eBc7SrgbBlock ||
      compressed_plan->subresources.size() != 1 ||
      compressed_plan->subresources[0].region.bufferRowLength != 8 ||
      compressed_plan->subresources[0].region.imageExtent.width != 5)
    return 11;
  terreate::graphics::FormatProperties no_features;
  no_features.format = compressed_plan->format;
  if (ag::checkCompressedFormatSupport(*compressed_plan, no_features) ||
      ag::checkCompressedFormatSupport(*compressed_plan, no_features).error().code() !=
          ag::make_error_code(ag::CompressedImageUploadError::format_unsupported))
    return 12;
  // Follow-up of #325: the compressed convenience plans with the sampled layout by default and
  // refuses, before it creates anything, properties that do not support the format (the same
  // check, through the one required parameter of the convenience).
  const auto compressed_defaulted = ag::planCompressedImageUploadWithDefaults(compressed, {});
  if (!compressed_defaulted ||
      compressed_defaulted->layout_transition != ag::LayoutTransition::shader_read_only ||
      compressed_defaulted->final_layout != vk::ImageLayout::eShaderReadOnlyOptimal ||
      ag::checkCompressedFormatSupport(*compressed_defaulted, no_features))
    return 13;
  // The two entry points link (they need a device, which a consumer without one cannot make).
  auto *const submit_compressed = &ag::submitCompressedImageUpload;
  auto *const upload_compressed_blocking = &ag::uploadCompressedImageBlocking;
  if (submit_compressed == nullptr || upload_compressed_blocking == nullptr)
    return 14;
  // #344 part 1: glyph quads are CPU only (an atlas without pixels is enough to index and place).
  asset::GlyphAtlas glyph_atlas;
  glyph_atlas.page_extent = {16, 16};
  asset::GlyphAtlasEntry glyph_entry;
  glyph_entry.raster = {{asset::FontId{1}, asset::GlyphId{2}}, asset::GlyphRasterKind::coverage, 1024};
  glyph_entry.rect = {0, 0, 8, 8};
  glyph_entry.content = {0, 0, 8, 8};
  glyph_entry.bearing_x_px = 1;
  glyph_entry.bearing_y_px = -8;
  glyph_atlas.entries.push_back(glyph_entry);
  const auto glyph_index = ag::GlyphIndex::build(glyph_atlas, 0.0F);
  if (!glyph_index || glyph_index->size() != 1) return 15;
  ag::GlyphPlacement placement;
  placement.glyph = glyph_entry.raster.glyph;
  placement.x = 10.0F;
  placement.y = 20.0F;
  placement.em_pixels = 16.0F;
  const std::vector<ag::GlyphPlacement> placements{placement};
  const ag::GlyphQuadOptions quad_options{ag::MissingGlyphPolicy::error,
                                          ag::CoverageScalePolicy::exact, false, {}};
  std::vector<ag::GlyphInstance> glyph_instances;
  const auto glyph_report =
      ag::buildGlyphInstances(*glyph_index, placements, quad_options, glyph_instances);
  if (!glyph_report || glyph_report->emitted != 1 || glyph_instances.size() != 1 ||
      glyph_instances[0].position[0] != 11.0F || glyph_instances[0].position[1] != 12.0F ||
      glyph_instances[0].size[0] != 8.0F || sizeof(ag::GlyphInstance) != 40)
    return 16;
  const asset::DistanceFieldInfo glyph_field{
      .range_px = 4.0F, .em_pixels = 16.0F, .is_signed = true, .edge_value = 0.5F, .pad_px = 1};
  const auto px_range = ag::screenPxRange(glyph_field, 32.0F);
  if (!px_range || *px_range != 16.0F) return 17;
  // #344 part 2: the glyph atlas upload plan is CPU only as well (its Vulkan headers compile in
  // this consumer, no device is created): an atlas without pixels is refused by name and one r8
  // page becomes a one layer array image.
  const ag::GlyphAtlasUploadConvenienceDescription upload_description{
      ag::Rgb8Policy::expand_to_rgba8, 0.5F};
  const auto no_pixels = ag::planGlyphAtlasUpload(
      glyph_atlas, ag::toGlyphAtlasUploadDescription(upload_description));
  if (no_pixels ||
      no_pixels.error().code() != make_error_code(ag::GlyphAtlasUploadError::no_pixels))
    return 18;
  asset::ImageData glyph_page;
  glyph_page.format = asset::PixelFormat::r8;
  glyph_page.interpretation = asset::ColorInterpretation::linear;
  glyph_page.extent = {16, 16, 1};
  glyph_page.data.assign(256, std::byte{7});
  glyph_page.subresources.push_back({0, 0, 0, 16, 256});
  glyph_atlas.pages.push_back(glyph_page);
  const auto atlas_plan = ag::planGlyphAtlasUpload(
      glyph_atlas, ag::toGlyphAtlasUploadDescription(upload_description));
  if (!atlas_plan || atlas_plan->format != vk::Format::eR8Unorm ||
      atlas_plan->upload.image.array_layers != 1 || atlas_plan->params.page_count != 1 ||
      ag::glyphAtlasViewDescription(*atlas_plan).view_type != vk::ImageViewType::e2DArray)
    return 19;
  // #344 part 3: the shaders (offline SPIR-V inside the installed static library, no GLSL), the
  // per-draw blocks and the description helpers are CPU only and compile and link here, for both
  // placements of the per-draw data (`uniform`, the standard, and `push`).
  for (const auto shader :
       {ag::GlyphShader::vertex, ag::GlyphShader::fragment_coverage, ag::GlyphShader::fragment_sdf,
        ag::GlyphShader::fragment_msdf, ag::GlyphShader::fragment_mtsdf,
        ag::GlyphShader::fragment_color_bgra, ag::GlyphShader::vertex_uniform,
        ag::GlyphShader::fragment_coverage_uniform, ag::GlyphShader::fragment_sdf_uniform,
        ag::GlyphShader::fragment_msdf_uniform, ag::GlyphShader::fragment_mtsdf_uniform,
        ag::GlyphShader::fragment_color_bgra_uniform}) {
    const auto words = ag::glyphShaderSpirv(shader);
    if (words.size() < 5 || words[0] != 0x07230203U) return 20;
  }
  constexpr auto glyph_uniform = ag::GlyphDataPlacement::uniform;
  constexpr auto glyph_push = ag::GlyphDataPlacement::push;
  if (ag::glyphFragmentShaderFor(asset::GlyphRasterKind::psdf, glyph_push) !=
          ag::GlyphShader::fragment_sdf ||
      ag::glyphFragmentShaderFor(asset::GlyphRasterKind::psdf, glyph_uniform) !=
          ag::GlyphShader::fragment_sdf_uniform ||
      ag::glyphVertexShaderFor(glyph_uniform) != ag::GlyphShader::vertex_uniform ||
      sizeof(ag::GlyphPushConstants) != 28 || sizeof(ag::GlyphDrawUniforms) != 32)
    return 21;
  const auto glyph_vertex_layout = ag::glyphVertexLayout();
  ag::GlyphPipelineRequest glyph_request;
  glyph_request.placement = glyph_uniform;
  glyph_request.color_format = vk::Format::eR8G8B8A8Unorm;
  const auto glyph_pipeline = ag::glyphPipelineDescription(glyph_request);
  const auto glyph_uniform_set = ag::glyphDescriptorSetLayoutDescription(glyph_uniform);
  const auto glyph_push_set = ag::glyphDescriptorSetLayoutDescription(glyph_push);
  const auto glyph_push_ranges = ag::glyphPushConstantRanges(glyph_push);
  const auto glyph_uniform_ranges = ag::glyphPushConstantRanges(glyph_uniform);
  if (!glyph_vertex_layout || !glyph_pipeline ||
      glyph_pipeline->topology != vk::PrimitiveTopology::eTriangleStrip ||
      glyph_pipeline->vertex_attributes.size() != 5 || !glyph_uniform_set || !glyph_push_set ||
      glyph_uniform_set->bindings.size() != 2 || glyph_push_set->bindings.size() != 1 ||
      !glyph_push_ranges || glyph_push_ranges->size() != 1 || !glyph_uniform_ranges ||
      !glyph_uniform_ranges->empty())
    return 22;
  // The placement is required: a request without one, and the value 0 anywhere, are refused.
  const auto no_glyph_pipeline = ag::glyphPipelineDescription({});
  const auto no_glyph_placement = ag::glyphDescriptorSetLayoutDescription({});
  if (no_glyph_pipeline ||
      no_glyph_pipeline.error().code() != make_error_code(ag::GlyphRenderError::invalid_request) ||
      no_glyph_placement ||
      no_glyph_placement.error().code() != make_error_code(ag::GlyphRenderError::invalid_request))
    return 23;
  const auto no_glyph_draw = ag::validateGlyphDraw({});
  if (no_glyph_draw || no_glyph_draw.error().code() !=
      make_error_code(ag::GlyphRenderError::null_resource))
    return 24;
  // #290 part 4: an IblData is planned on the CPU (a cube-compatible six-layer image with every
  // mip level, the LUT, the packed SH9 of 144 bytes); the Vulkan headers compile here and the
  // convenience entry points link. No device is created.
  asset::ImageData ibl_cube;
  ibl_cube.format = asset::PixelFormat::rgba32f;
  ibl_cube.interpretation = asset::ColorInterpretation::linear;
  ibl_cube.extent = {2, 2, 1};
  ibl_cube.array_layers = 6;
  ibl_cube.mip_levels = 2;
  auto ibl_cube_layout = asset::packedLayout(ibl_cube.format, ibl_cube.extent, 2, 6);
  if (!ibl_cube_layout) return 25;
  ibl_cube.data.assign(ibl_cube_layout->byte_size, std::byte{0});
  ibl_cube.subresources = ibl_cube_layout->subresources;
  asset::ImageData ibl_lut;
  ibl_lut.format = asset::PixelFormat::rg32f;
  ibl_lut.interpretation = asset::ColorInterpretation::linear;
  ibl_lut.extent = {2, 2, 1};
  auto ibl_lut_layout = asset::packedLayout(ibl_lut.format, ibl_lut.extent, 1, 1);
  if (!ibl_lut_layout) return 26;
  ibl_lut.data.assign(ibl_lut_layout->byte_size, std::byte{0});
  ibl_lut.subresources = ibl_lut_layout->subresources;
  asset::IblData ibl_data(ibl_cube, asset::RoughnessMipMapping::linear_in_mip, ibl_lut, 1.0,
                          asset::kIdentityRotation);
  ibl_data.irradiance_sh = asset::Sh9Coefficients{};
  ibl_data.irradiance_sh->rgb[0][0] = 0.5;
  const auto ibl_plan = ag::planIblUpload(ibl_data, {});
  if (!ibl_plan || ibl_plan->specular.image.array_layers != 6 ||
      ibl_plan->specular.image.mip_levels != 2 ||
      ibl_plan->specular.image.flags != vk::ImageCreateFlagBits::eCubeCompatible ||
      ibl_plan->specular.format != vk::Format::eR32G32B32A32Sfloat ||
      ibl_plan->brdf_lut.format != vk::Format::eR32G32Sfloat || !ibl_plan->irradiance_sh ||
      ibl_plan->irradiance_sh->coefficients[0][0] != 0.5F || sizeof(ag::GpuSh9) != 144 ||
      ag::iblSpecularViewDescription(*ibl_plan).view_type != vk::ImageViewType::eCube ||
      ag::iblSpecularSamplerDescription(*ibl_plan).max_lod != 1.0F)
    return 27;
  ibl_data.irradiance_sh.reset();
  const auto no_ibl_diffuse = ag::planIblUpload(ibl_data, {});
  if (no_ibl_diffuse ||
      no_ibl_diffuse.error().code() != asset::make_error_code(asset::IblError::missing_irradiance))
    return 28;
  auto *const submit_ibl = &ag::submitIblUpload;
  auto *const upload_ibl_blocking = &ag::uploadIblBlocking;
  if (submit_ibl == nullptr || upload_ibl_blocking == nullptr) return 29;
  // #301 part 3: a shaped text becomes placements on the CPU (font units to pixels with the
  // run's own units per em), and an unknown font is refused by name with the vector unchanged.
  asset::FontSet shaped_fonts;
  asset::FontFace shaped_face;
  shaped_face.id = asset::FontId{1};
  shaped_face.units = asset::FontUnits{1000};
  shaped_face.glyph_count = 8;
  shaped_fonts.faces.push_back(shaped_face);
  asset::ShapeResult shaped_text;
  asset::ShapedGlyph shaped_glyph;
  shaped_glyph.glyph = {asset::FontId{1}, asset::GlyphId{3}};
  shaped_glyph.x_advance = 500;
  shaped_text.glyphs = {shaped_glyph, shaped_glyph};
  asset::ShapedRun shaped_run;
  shaped_run.font = asset::FontId{1};
  shaped_run.units = asset::FontUnits{1000};
  shaped_run.script = asset::kScriptLatn;
  shaped_run.glyph_end = 2;
  shaped_run.text_end = 2;
  shaped_text.runs = {shaped_run};
  std::vector<ag::GlyphPlacement> shaped_placements;
  const ag::PlaceOptions place_options(ag::PenOrigin{4.0F, 20.0F}, 20.0F, {1, 2, 3, 4},
                                       ag::PenRounding::none);
  const auto placed_text =
      ag::placeShaped(shaped_text, shaped_fonts, place_options, shaped_placements);
  if (!placed_text || shaped_placements.size() != 2 || shaped_placements[0].x != 4.0F ||
      shaped_placements[1].x != 14.0F || shaped_placements[1].y != 20.0F ||
      shaped_placements[1].glyph != shaped_glyph.glyph)
    return 30;
  // #301 part 4: a laid-out text: right aligned in 30 px, the 20 px line is offset by 10, and
  // placeLayout puts the glyphs at the origin plus the line's offset and baseline.
  const asset::LayoutOptions layout_options(30.0F, asset::TextAlignment::right, 20.0F,
                                            asset::LineHeight::fixedPx(24.0F),
                                            asset::OverflowPolicy::allow, 4);
  const auto laid_out = asset::layoutLines(shaped_text, {}, shaped_fonts, layout_options,
                                           asset::defaultShapeLimits());
  if (!laid_out || laid_out->lines.size() != 1 || laid_out->lines[0].x_offset_px != 10.0F) return 32;
  std::vector<ag::GlyphPlacement> laid_placements;
  const ag::PlaceLayoutOptions layout_place(ag::LayoutOrigin{1.0F, 2.0F}, {1, 2, 3, 4},
                                            ag::PenRounding::none);
  const auto placed_layout =
      ag::placeLayout(shaped_text, *laid_out, shaped_fonts, layout_place, laid_placements);
  if (!placed_layout || laid_placements.size() != 2 || laid_placements[0].x != 11.0F ||
      laid_placements[1].x != 21.0F || laid_placements[0].y != 2.0F)
    return 33;
  // #560 part 2: the same text laid out with layoutBidiLines (`end` is the right edge in a paragraph
  // of level 0) and placed by placeBidiLayout at the same positions.
  const asset::BidiLayoutOptions bidi_options(30.0F, asset::BidiAlignment::end, 20.0F,
                                              asset::LineHeight::fixedPx(24.0F),
                                              asset::OverflowPolicy::allow, 4);
  const std::vector<asset::BidiParagraph> bidi_paragraphs{{0, 2, 0}};
  const auto bidi_laid =
      asset::layoutBidiLines(shaped_text, "ab", asset::Utf8Policy::error, bidi_paragraphs, {},
                             shaped_fonts, bidi_options, asset::defaultShapeLimits());
  if (!bidi_laid || bidi_laid->lines.size() != 1 || bidi_laid->lines[0].x_offset_px != 10.0F)
    return 34;
  std::vector<ag::GlyphPlacement> bidi_placements;
  const auto placed_bidi =
      ag::placeBidiLayout(shaped_text, *bidi_laid, shaped_fonts, layout_place, bidi_placements);
  if (!placed_bidi || bidi_placements.size() != 2 || bidi_placements[0].x != 11.0F ||
      bidi_placements[1].x != 21.0F || bidi_placements[0].y != 2.0F)
    return 35;
  shaped_text.runs[0].font = asset::FontId{9};
  const auto unknown_font = ag::placeShaped(shaped_text, shaped_fonts, place_options, shaped_placements);
  if (unknown_font || shaped_placements.size() != 2 ||
      unknown_font.error().code() != asset::make_error_code(asset::TextShapeError::unknown_font))
    return 31;
  std::puts("package.asset_graphics: plan=PASS");
  return 0;
}
]=])
terreate_build_consumer(asset_graphics_runtime "${all_components_PREFIX}"
  IntegrationAssetGraphics "${_asset_graphics_source}" "package\\.asset_graphics: plan=PASS")

# The installed Asset-Rendering Integration (#286 part 3): a consumer converts a glTF-like node (a
# TRS and a spot light) into Rendering values with the installed headers and library.
set(_asset_rendering_source [=[
#include <terreate/integration/asset_rendering/light.hpp>
#include <terreate/integration/asset_rendering/material.hpp>
#include <terreate/integration/asset_rendering/transform.hpp>
#include <terreate/integration/asset_rendering/world.hpp>

#include <cstdio>
#include <variant>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Asset-Rendering Integration must not expose Vulkan or GLFW"
#endif

int main() {
  namespace ar = terreate::integration::asset_rendering;
  namespace asset = terreate::asset;
  namespace rendering = terreate::rendering;
  asset::TrsTransform node;
  node.translation = {1.0F, 2.0F, 3.0F};
  node.rotation = {0.0F, 1.0F, 0.0F, 0.0F};
  const auto matrix = ar::toMat4(asset::NodeTransform{node});
  if (matrix != rendering::toMatrix(ar::toTransform(node)) || matrix[12] != 1.0F) return 1;
  if (ar::toMat4(asset::NodeTransform{asset::MatrixTransform{}}) != terreate::geometry::identity()) return 2;
  if (!ar::exactTransform(asset::NodeTransform{node}) ||
      ar::exactTransform(asset::NodeTransform{asset::MatrixTransform{}}))
    return 3;
  asset::LightData light;
  light.type = asset::LightType::spot;
  light.intensity = 5.0F;
  light.range = 10.0F;
  const auto placed = ar::toLight(light, matrix);
  if (!placed) return 4;
  const auto *spot = std::get_if<rendering::SpotLight>(&*placed);
  if (spot == nullptr || spot->position != rendering::Vec3{1.0F, 2.0F, 3.0F} ||
      spot->direction != rendering::Vec3{0.0F, 0.0F, 1.0F})
    return 5;
  light.color = {2.0F, 0.0F, 0.0F};
  const auto bad = ar::toLight(light, matrix);
  if (bad || bad.error().code() != rendering::make_error_code(rendering::RenderingError::invalid_light_value))
    return 6;
  asset::ModelData scene_model;
  scene_model.nodes.resize(2);
  scene_model.nodes[0].children = {1};
  scene_model.nodes[0].transform = node;
  const auto walked = ar::worldPlacements(scene_model);
  if (!walked || !walked->primitives.empty() || walked->scene) return 7;
  std::puts("package.asset_rendering: convert=PASS");
  return 0;
}
]=])
terreate_build_consumer(asset_rendering_runtime "${all_components_PREFIX}"
  IntegrationAssetRendering "${_asset_rendering_source}" "package\\.asset_rendering: convert=PASS")

# The installed Asset-Ui Integration (#590): a consumer lays out a column with a content-sized text
# node measured by the bridge, over a shaped text made by hand (no font file, no Adapter), and checks
# the natural size and the wrapped size.
set(_asset_ui_source [=[
#include <terreate/integration/asset_ui/asset_ui_error.hpp>
#include <terreate/integration/asset_ui/text_measure.hpp>

#include <cstdio>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Asset-Ui Integration must not expose Vulkan or GLFW"
#endif

int main() {
  namespace au = terreate::integration::asset_ui;
  namespace asset = terreate::asset;
  namespace ui = terreate::ui;
  asset::FontFace face;
  face.id = asset::FontId{1};
  face.units = asset::FontUnits{1000};
  face.metrics.ascender = 800;
  face.metrics.descender = -200;
  face.glyph_count = 256;
  asset::FontSet set;
  set.faces.push_back(face);
  // "ab cd": five glyphs of 500 units, 5 px each at 10 px per em, one line 10 px high.
  const char text[] = "ab cd";
  asset::ShapeResult shaped;
  asset::ShapedRun run;
  run.font = asset::FontId{1};
  run.units = asset::FontUnits{1000};
  run.direction = asset::Direction::ltr;
  run.script = asset::kScriptLatn;
  run.bidi_level = 0;
  run.text_begin = 0;
  run.text_end = 5;
  run.glyph_begin = 0;
  run.glyph_end = 5;
  shaped.runs.push_back(run);
  for (unsigned i = 0; i < 5; ++i) {
    asset::ShapedGlyph glyph;
    glyph.glyph = {asset::FontId{1}, asset::GlyphId{static_cast<unsigned>(text[i])}};
    glyph.x_advance = 500;
    glyph.cluster = i;
    shaped.glyphs.push_back(glyph);
  }
  const auto limits = asset::defaultShapeLimits();
  std::vector<asset::BreakOpportunity> breaks;
  if (!asset::simpleBreakOpportunities(text, asset::Utf8Policy::error, limits, breaks)) return 1;
  const std::vector<au::TextBinding> table{{1, au::makeLinesSource(shaped, set, breaks)}};
  auto measurer = au::TextMeasurer::create(
      table, {10.0F, asset::LineHeight::fromFonts(), asset::OverflowPolicy::allow, 16, limits,
              asset::TextAlignment::left, asset::BidiAlignment::start});
  if (!measurer) return 2;
  ui::Node root = ui::makeAnchored(ui::no_parent, ui::HorizontalMode::physical, {{0, 0}, {1, 1}},
                                   {0, 0, 0, 0});
  ui::Node label = ui::makeAnchored(0, ui::HorizontalMode::physical, {{0, 0}, {0, 0}}, {0, 0, 0, 0});
  label.content_sized = true;
  const ui::Node nodes[] = {root, label};
  const auto natural = ui::layout(nodes, {{200.0F, 100.0F}, ui::Direction::ltr, 1.0F, ui::SnapPolicy::none},
                                  ui::MeasureView::bind(*measurer));
  if (!natural || (*natural)[1].rect.max.x != 25.0F || (*natural)[1].rect.max.y != 10.0F) return 3;
  const auto wrapped = (*measurer)({1, true, 15.0F});
  if (!wrapped || wrapped->width != 10.0F || wrapped->height != 20.0F) return 4;
  const auto drawn = measurer->layoutInRect(1, (*natural)[1], au::RectWidth::natural);
  if (!drawn || drawn->kind != au::TextKind::lines || drawn->lines.lines.size() != 1) return 5;
  const auto missing = measurer->layout(2, 10.0F);
  if (missing || missing.error().code() != au::make_error_code(au::AssetUiError::missing_text)) return 6;
  std::puts("package.asset_ui: measure=PASS");
  return 0;
}
]=])
terreate_build_consumer(asset_ui_runtime "${all_components_PREFIX}"
  IntegrationAssetUi "${_asset_ui_source}" "package\\.asset_ui: measure=PASS")

# The installed Platform-Ui Integration (#300): a consumer converts hand-built Platform events (plain
# structs; no window, no GLFW call) into Ui input events and runs them through the Ui interaction.
set(_platform_ui_source [=[
#include <terreate/integration/platform_ui/convert.hpp>
#include <terreate/integration/platform_ui/platform_ui_error.hpp>
#include <terreate/ui/interaction.hpp>

#include <cstdio>
#include <optional>
#include <vector>

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "the Platform-Ui Integration must not expose Vulkan or GLFW"
#endif

int main() {
  namespace pu = terreate::integration::platform_ui;
  namespace plat = terreate::platform;
  namespace ui = terreate::ui;
  // A 2x display: the window is 100 x 100 screen coordinates, the framebuffer 200 x 200 pixels.
  pu::SurfaceMetrics metrics{100, 100, 200, 200};
  const auto moved = pu::toUiInput(metrics, plat::CursorMoved{10.0, 20.0});
  if (!moved || !moved->has_value()) return 1;
  const auto *pointer = std::get_if<ui::PointerMoved>(&**moved);
  if (pointer == nullptr || pointer->position.x != 20.0F || pointer->position.y != 40.0F) return 2;
  const auto tab = pu::toUiInput(metrics, plat::KeyInput{pu::glfw_key_tab, 15, plat::InputAction::press, 1});
  if (!tab || !tab->has_value()) return 3;
  const auto *key = std::get_if<ui::KeyEvent>(&**tab);
  if (key == nullptr || key->key != ui::UiKey::tab || !key->modifiers.shift) return 4;
  // GLFW's wheel y 1 (away from the user) is a Ui delta of -1 line (the view moves up).
  const auto wheel = pu::toUiInput(metrics, plat::Scrolled{0.0, 1.0});
  if (!wheel || !wheel->has_value()) return 5;
  const auto *scrolled = std::get_if<ui::Scrolled>(&**wheel);
  if (scrolled == nullptr || scrolled->unit != ui::ScrollUnit::lines || scrolled->delta.x != 0.0F ||
      scrolled->delta.y != -1.0F) return 9;
  const auto ignored = pu::toUiInput(metrics, plat::CloseRequested{});
  if (!ignored || ignored->has_value()) return 10;
  const auto bad = pu::toUiInput(metrics, plat::MouseButtonInput{-1, plat::InputAction::press, 0});
  if (bad || bad.error().code() != pu::make_error_code(pu::PlatformUiError::invalid_button)) return 6;
  if (!pu::updateMetrics(metrics, plat::FramebufferResized{300, 300})) return 7;
  const auto grown = pu::toPhysical(metrics, 10.0, 20.0);
  if (!grown || grown->x != 30.0F) return 8;
  std::puts("package.platform_ui: convert=PASS");
  return 0;
}
]=])
terreate_build_consumer(platform_ui_runtime "${all_components_PREFIX}"
  IntegrationPlatformUi "${_platform_ui_source}" "package\\.platform_ui: convert=PASS")

# The installed Rendering-Graphics Integration (#287 part 1), compile only: both public headers
# compile together against the installed Rendering, Graphics, Geometry and Core headers, and the
# layout contracts hold at compile time. Nothing needs a device.
set(_rendering_graphics_compile_source [=[
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>
#include <terreate/integration/rendering_graphics/pbr_draw.hpp>
#include <terreate/integration/rendering_graphics/pbr_shaders.hpp>

#include <array>
#include <cstdio>
#include <type_traits>
#include <utility>

#if defined(GLFW_VERSION_MAJOR)
#error "the Rendering-Graphics Integration must not expose GLFW"
#endif

namespace rg = terreate::integration::rendering_graphics;

static_assert(sizeof(rg::MeshPushConstants) == 128);
static_assert(sizeof(rg::MeshFrameUniforms) == 112);
static_assert(std::is_trivially_copyable_v<rg::MeshPushConstants>);
static_assert(std::is_trivially_copyable_v<rg::MeshFrameUniforms>);
static_assert(sizeof(rg::PbrFrameUniforms) == 128);
static_assert(sizeof(rg::PbrMaterialUniforms) == 320);
static_assert(sizeof(rg::PbrIblUniforms) == 208);
static_assert(std::is_same_v<decltype(rg::packPbrMaterial(std::declval<const terreate::rendering::Material &>())),
                             terreate::Result<rg::PbrMaterialUniforms>>);
static_assert(std::is_same_v<decltype(rg::validatePbrDraw(std::declval<const rg::PbrDrawParams &>())),
                             terreate::Result<void>>);
static_assert(std::is_same_v<
    decltype(rg::meshPushConstants(std::declval<const terreate::geometry::Mat4 &>(),
                                   std::declval<const std::array<float, 4> &>())),
    terreate::Result<rg::MeshPushConstants>>);
static_assert(std::is_same_v<decltype(rg::meshShaderSpirv(rg::MeshShader::vertex_unlit)),
                             std::span<const std::uint32_t>>);
static_assert(std::is_same_v<
    decltype(rg::validateMeshDraw(std::declval<const rg::MeshDrawParams &>())),
    terreate::Result<void>>);

int main() {
  std::puts("package.rendering_graphics_compile: compile=PASS");
  return 0;
}
]=])
terreate_build_consumer(rendering_graphics_compile "${all_components_PREFIX}"
  IntegrationRenderingGraphics "${_rendering_graphics_compile_source}"
  "package\\.rendering_graphics_compile: compile=PASS")

# The installed Rendering-Graphics Integration at runtime: the offline SPIR-V is in the installed
# library (the GLSL is not installed), the layouts are the documented sizes and the push constants of
# an identity model build. Nothing needs a device.
set(_rendering_graphics_source [=[
#include <terreate/integration/rendering_graphics/mesh_draw.hpp>
#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>
#include <terreate/integration/rendering_graphics/pbr_shaders.hpp>

#include <cstdio>

int main() {
  namespace rg = terreate::integration::rendering_graphics;
  if (sizeof(rg::MeshPushConstants) != 128) return 1;
  if (sizeof(rg::MeshFrameUniforms) != 112) return 2;
  const auto words = rg::meshShaderSpirv(rg::MeshShader::vertex_unlit);
  if (words.empty() || words.front() != 0x07230203U) return 3;
  const auto push = rg::meshPushConstants(terreate::geometry::identity(), {1.0F, 1.0F, 1.0F, 1.0F});
  if (!push) return 4;
  const auto pbr_words = rg::pbrShaderSpirv(rg::PbrShader::fragment_pbr);
  if (pbr_words.empty() || pbr_words.front() != 0x07230203U) return 5;
  const auto material = rg::packPbrMaterial(terreate::rendering::defaultMaterial());
  if (!material || material->factors[0] != 1.0F) return 6;
  std::puts("package.rendering_graphics: mesh=PASS");
  return 0;
}
]=])
terreate_build_consumer(rendering_graphics_runtime "${all_components_PREFIX}"
  IntegrationRenderingGraphics "${_rendering_graphics_source}" "package\\.rendering_graphics: mesh=PASS")

# The installed stb_image Adapter (#277): a consumer that links only the Adapter decodes a
# tiny embedded PNG into an ImageData and sees the named errors. No Vulkan, no GLFW, no stb
# on the consumer side: the Adapter's static library carries stb_image.
set(_image_stb_source [=[
#include <terreate/adapter/asset_image_stb/decoder.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#if defined(STBI_INCLUDE_STB_IMAGE_H)
#error "the Adapter's header must not expose stb_image"
#endif

namespace {
constexpr std::uint8_t png[] = { 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xe0, 0x12, 0x91, 0xd3, 0x00, 0x00, 0x00, 0xcd, 0x00, 0x65, 0xb5, 0xc7, 0x96, 0x52, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82 };
}

int main() {
  namespace asset = terreate::asset;
  namespace stb = terreate::adapter::asset_image_stb;
  const asset::DecodeInput input{std::as_bytes(std::span{png}), asset::makeSourceIdentity("embedded.png")};
  const auto decoded = stb::decodeImage(input);
  if (!decoded) return 1;
  const asset::ImageData &image = decoded->image;
  if (image.format != asset::PixelFormat::rgba8 || image.extent.width != 1 || image.extent.height != 1 ||
      image.alpha != asset::AlphaMode::straight || image.data.size() != 4 ||
      std::to_integer<int>(image.data[0]) != 10 || std::to_integer<int>(image.data[3]) != 40 ||
      !asset::validate(image).has_value() || decoded->source.name != "embedded.png" ||
      decoded->native.container != stb::ImageContainer::png)
    return 2;
  const auto refused = stb::decodeImage({});
  if (refused || refused.error().code() != stb::make_error_code(stb::ImageDecodeError::malformed_image))
    return 3;
  asset::DecodeLimits limits;
  limits.max_input_bytes = 8;
  stb::ImageDecodeOptions options;
  options.limits = limits;
  const auto too_large = stb::decodeImage(input, options);
  if (too_large || too_large.error().code() != asset::make_error_code(asset::DecodeError::input_too_large))
    return 4;
  std::puts("package.adapter_asset_image_stb: decode=PASS");
  return 0;
}
]=])
foreach(_image_stb_prefix_name IN ITEMS asset_only all_components)
  terreate_build_consumer(image_stb_${_image_stb_prefix_name}_runtime
    "${${_image_stb_prefix_name}_PREFIX}" AdapterAssetImageStb "${_image_stb_source}"
    "package\\.adapter_asset_image_stb: decode=PASS")
endforeach()

# The installed cgltf Adapter (#278): a consumer that links only the Adapter decodes a tiny
# embedded GLB, then a glTF with an external buffer through a memory resolver and an image
# through a stub image decoder (the stb_image Adapter is not involved), and sees the named
# errors. No Vulkan, no GLFW, no cgltf on the consumer side: the Adapter's static library
# carries cgltf.
set(_gltf_cgltf_source [=[
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#if defined(CGLTF_H_INCLUDED__)
#error "the Adapter's header must not expose cgltf"
#endif

namespace {
constexpr std::uint8_t triangle_glb[] = { 0x67,0x6c,0x54,0x46,0x02,0x00,0x00,0x00,0xbc,0x01,0x00,0x00,0x7c,0x01,0x00,0x00,0x4a,0x53,0x4f,0x4e,0x7b,0x22,0x61,0x73,0x73,0x65,0x74,0x22,0x3a,0x7b,0x22,0x76,0x65,0x72,0x73,0x69,0x6f,0x6e,0x22,0x3a,0x22,0x32,0x2e,0x30,0x22,0x2c,0x22,0x67,0x65,0x6e,0x65,0x72,0x61,0x74,0x6f,0x72,0x22,0x3a,0x22,0x74,0x65,0x72,0x72,0x65,0x61,0x74,0x65,0x2d,0x66,0x69,0x78,0x74,0x75,0x72,0x65,0x22,0x7d,0x2c,0x22,0x73,0x63,0x65,0x6e,0x65,0x22,0x3a,0x30,0x2c,0x22,0x73,0x63,0x65,0x6e,0x65,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x6e,0x6f,0x64,0x65,0x73,0x22,0x3a,0x5b,0x30,0x5d,0x7d,0x5d,0x2c,0x22,0x6e,0x6f,0x64,0x65,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x6d,0x65,0x73,0x68,0x22,0x3a,0x30,0x2c,0x22,0x6e,0x61,0x6d,0x65,0x22,0x3a,0x22,0x74,0x72,0x69,0x22,0x7d,0x5d,0x2c,0x22,0x6d,0x65,0x73,0x68,0x65,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x70,0x72,0x69,0x6d,0x69,0x74,0x69,0x76,0x65,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x61,0x74,0x74,0x72,0x69,0x62,0x75,0x74,0x65,0x73,0x22,0x3a,0x7b,0x22,0x50,0x4f,0x53,0x49,0x54,0x49,0x4f,0x4e,0x22,0x3a,0x30,0x7d,0x7d,0x5d,0x7d,0x5d,0x2c,0x22,0x61,0x63,0x63,0x65,0x73,0x73,0x6f,0x72,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x62,0x75,0x66,0x66,0x65,0x72,0x56,0x69,0x65,0x77,0x22,0x3a,0x30,0x2c,0x22,0x63,0x6f,0x6d,0x70,0x6f,0x6e,0x65,0x6e,0x74,0x54,0x79,0x70,0x65,0x22,0x3a,0x35,0x31,0x32,0x36,0x2c,0x22,0x63,0x6f,0x75,0x6e,0x74,0x22,0x3a,0x33,0x2c,0x22,0x74,0x79,0x70,0x65,0x22,0x3a,0x22,0x56,0x45,0x43,0x33,0x22,0x2c,0x22,0x6d,0x69,0x6e,0x22,0x3a,0x5b,0x30,0x2c,0x30,0x2c,0x30,0x5d,0x2c,0x22,0x6d,0x61,0x78,0x22,0x3a,0x5b,0x31,0x2c,0x31,0x2c,0x30,0x5d,0x7d,0x5d,0x2c,0x22,0x62,0x75,0x66,0x66,0x65,0x72,0x56,0x69,0x65,0x77,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x62,0x75,0x66,0x66,0x65,0x72,0x22,0x3a,0x30,0x2c,0x22,0x62,0x79,0x74,0x65,0x4f,0x66,0x66,0x73,0x65,0x74,0x22,0x3a,0x30,0x2c,0x22,0x62,0x79,0x74,0x65,0x4c,0x65,0x6e,0x67,0x74,0x68,0x22,0x3a,0x33,0x36,0x7d,0x5d,0x2c,0x22,0x62,0x75,0x66,0x66,0x65,0x72,0x73,0x22,0x3a,0x5b,0x7b,0x22,0x62,0x79,0x74,0x65,0x4c,0x65,0x6e,0x67,0x74,0x68,0x22,0x3a,0x33,0x36,0x7d,0x5d,0x7d,0x20,0x24,0x00,0x00,0x00,0x42,0x49,0x4e,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x3f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x3f,0x00,0x00,0x00,0x00 };
constexpr std::string_view textured_gltf = R"json({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"textures":[{"source":0}],"images":[{"uri":"data:image/png;base64,YWJj"}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}],"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24}],"buffers":[{"byteLength":60,"uri":"tri.bin"}]})json";
}

int main() {
  namespace asset = terreate::asset;
  namespace gltf = terreate::adapter::asset_gltf_cgltf;

  // A GLB: no resolver, no image decoder.
  const asset::DecodeInput glb{std::as_bytes(std::span{triangle_glb}), asset::makeSourceIdentity("tri.glb")};
  const auto from_glb = gltf::decodeGltf(glb);
  if (!from_glb) return 1;
  if (from_glb->model.meshes.size() != 1 || from_glb->model.nodes.size() != 1 ||
      from_glb->model.meshes[0].vertexCount() != 3 || from_glb->native.container != gltf::GltfContainer::glb ||
      !asset::validate(from_glb->model).has_value() || from_glb->provenance.source.name != "tri.glb")
    return 2;

  // A glTF with an external buffer (memory resolver) and an image (stub image decoder).
  const float geometry[15] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1};
  std::vector<std::byte> bin(sizeof geometry);
  std::memcpy(bin.data(), geometry, sizeof geometry);
  asset::MemoryResolver memory;
  if (!memory.add("models/tri.bin", std::move(bin))) return 3;
  auto resolver = asset::ResourceResolverView::bind(memory);
  int decoded_images = 0;
  auto stub = [&decoded_images](const gltf::ImageDecodeRequest &request) -> terreate::Result<asset::ImageData> {
    ++decoded_images;
    asset::ImageData image;
    image.format = asset::PixelFormat::rgba8;
    image.interpretation = request.interpretation;
    image.extent = {1, 1, 1};
    image.data.assign(4, std::byte{255});
    image.subresources = asset::packedLayout(image.format, image.extent, 1, 1)->subresources;
    return image;
  };
  auto images = gltf::ImageDecoderView::bind(stub);
  const std::string_view text = textured_gltf;
  const asset::DecodeInput gltf_input{std::as_bytes(std::span{text.data(), text.size()}),
                                      asset::makeSourceIdentity("models/tri.gltf")};
  const auto textured = gltf::decodeGltf(gltf_input, resolver, images);
  if (!textured) return 4;
  const asset::ModelData &model = textured->model;
  if (model.images.size() != 1 || decoded_images != 1 || model.textures.size() != 1 ||
      model.materials.size() != 1 || !model.materials[0].base_color_texture ||
      model.images[0].interpretation != asset::ColorInterpretation::srgb ||
      textured->provenance.resources.size() != 1 ||
      textured->provenance.resources[0].request.normalized != "models/tri.bin" ||
      !asset::validate(model).has_value())
    return 5;

  // Named errors.
  const auto refused = gltf::decodeGltf({});
  if (refused || refused.error().code() != gltf::make_error_code(gltf::GltfDecodeError::malformed_gltf))
    return 6;
  const auto no_resolver = gltf::decodeGltf(gltf_input, {}, images);
  if (no_resolver || no_resolver.error().code() != gltf::make_error_code(gltf::GltfDecodeError::missing_resolver))
    return 7;
  const auto no_decoder = gltf::decodeGltf(gltf_input, resolver);
  if (no_decoder || no_decoder.error().code() != gltf::make_error_code(gltf::GltfDecodeError::missing_image_decoder))
    return 8;
  gltf::GltfDecodeOptions options;
  options.limits.max_input_bytes = 8;
  const auto too_large = gltf::decodeGltf(glb, {}, {}, options);
  if (too_large || too_large.error().code() != asset::make_error_code(asset::DecodeError::input_too_large))
    return 9;
  std::puts("package.adapter_asset_gltf_cgltf: decode=PASS");
  return 0;
}
]=])
foreach(_gltf_cgltf_prefix_name IN ITEMS asset_only all_components)
  terreate_build_consumer(gltf_cgltf_${_gltf_cgltf_prefix_name}_runtime
    "${${_gltf_cgltf_prefix_name}_PREFIX}" AdapterAssetGltfCgltf "${_gltf_cgltf_source}"
    "package\\.adapter_asset_gltf_cgltf: decode=PASS")
endforeach()

# The installed Draco Adapter (#475): a consumer that links only the Adapter decodes a real
# embedded Draco mesh and refuses hostile ones, and a second consumer wraps the Adapter's
# function as the glTF Adapter's Draco decoder and decodes a tiny Draco GLB. Draco is a compiled
# library: the consumer finds it again through the package (find_dependency), and it is the
# only thing besides Asset that the Adapter's static library needs at link time. No Vulkan, no
# GLFW.
set(_draco_source [=[
#include <terreate/adapter/asset_draco/decoder.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "draco_fixtures.hpp"

#if defined(DRACO_CORE_DRACO_TYPES_H_)
#error "the Adapter's header must not expose Draco"
#endif

namespace asset = terreate::asset;
namespace dr = terreate::adapter::asset_draco;

int main() {
  std::vector<std::byte> bytes(draco_fixtures::quad_float.size());
  std::memcpy(bytes.data(), draco_fixtures::quad_float.data(), bytes.size());
  asset::CompressedMeshRequest request;
  request.input = asset::DecodeInput{bytes, asset::makeSourceIdentity("quad.drc")};
  request.attributes = {
      {asset::AttributeKey{asset::AttributeSemantic::position, 0, {}}, 0, "POSITION"},
      {asset::AttributeKey{asset::AttributeSemantic::texcoord, 0, {}}, 1, "TEXCOORD_0"},
      {asset::AttributeKey{asset::AttributeSemantic::normal, 0, {}}, 2, "NORMAL"}};
  const auto decoded = dr::decodeDracoMesh(request);
  if (!decoded || decoded->mesh.vertexCount() != 4 || decoded->mesh.indexCount() != 6 ||
      !asset::validate(decoded->mesh))
    return 1;
  // Truncated and wrong data are refused by name.
  const std::vector<std::byte> truncated(bytes.begin(), bytes.begin() + 40);
  request.input.bytes = truncated;
  const auto cut = dr::decodeDracoMesh(request);
  if (cut || cut.error().code().category() != dr::draco_decode_error_category())
    return 2;
  // A header that declares far more than the limits allow is refused before any decoding.
  std::vector<std::byte> lie(bytes.begin(), bytes.begin() + 11);
  for (const unsigned char b : {1U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x0FU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x0FU})
    lie.push_back(static_cast<std::byte>(b));
  request.input.bytes = lie;
  const auto huge = dr::decodeDracoMesh(request);
  if (huge || huge.error().code() != dr::make_error_code(dr::DracoDecodeError::limit_exceeded))
    return 3;
  std::puts("package.adapter_asset_draco: decode=PASS");
  return 0;
}
]=])
set(_draco_gltf_source [=[
#include <terreate/adapter/asset_draco/decoder.hpp>
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "draco_fixtures.hpp"

namespace asset = terreate::asset;
namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace dr = terreate::adapter::asset_draco;

namespace {
// The documented wrapping: the Draco Adapter's function is the glTF Adapter's Draco decoder.
struct DracoDecoder {
  auto operator()(const asset::CompressedMeshRequest &request) const
      -> terreate::Result<asset::CompressedMeshResult> {
    return dr::decodeDracoMesh(request);
  }
};
} // namespace

int main() {
  std::vector<std::byte> glb(draco_fixtures::glb_quad_float.size());
  std::memcpy(glb.data(), draco_fixtures::glb_quad_float.data(), glb.size());
  const asset::DecodeInput input{glb, asset::makeSourceIdentity("quad.glb")};
  DracoDecoder wrapper;
  const auto result = gltf::decodeGltf(input, {}, {}, {}, gltf::DracoDecoderView::bind(wrapper));
  if (!result || !asset::validate(result->model) || result->model.meshes.size() != 1 ||
      result->model.meshes[0].vertexCount() != 4 || result->model.meshes[0].indexCount() != 6)
    return 1;
  for (const auto &feature : result->model.unsupported) {
    if (feature.name == "KHR_draco_mesh_compression")
      return 2;
  }
  // Without the decoder the required extension is refused.
  const auto refused = gltf::decodeGltf(input);
  if (refused || refused.error().code() !=
                     gltf::make_error_code(gltf::GltfDecodeError::unsupported_required_extension))
    return 3;
  std::puts("package.adapter_asset_draco_gltf: decode=PASS");
  return 0;
}
]=])
foreach(_draco_prefix_name IN ITEMS asset_only all_components)
  terreate_build_consumer(draco_${_draco_prefix_name}_runtime
    "${${_draco_prefix_name}_PREFIX}" AdapterAssetDraco "${_draco_source}"
    "package\\.adapter_asset_draco: decode=PASS")
  terreate_build_consumer(draco_gltf_${_draco_prefix_name}_runtime
    "${${_draco_prefix_name}_PREFIX}" "AdapterAssetGltfCgltf;AdapterAssetDraco"
    "${_draco_gltf_source}" "package\\.adapter_asset_draco_gltf: decode=PASS")
endforeach()

# The installed meshoptimizer Adapter (#476): a consumer that links only the Adapter decodes an
# embedded meshopt vertex stream (made with meshoptimizer's own encoder) and refuses hostile ones,
# and a second consumer wraps the Adapter's function as the glTF Adapter's meshopt decoder and
# decodes a tiny GLB whose only copy of the positions is the compressed one. meshoptimizer is a
# compiled library: the consumer finds it again through the package (find_dependency). No Vulkan,
# no GLFW.
set(_meshopt_source [=[
#include <terreate/adapter/asset_meshopt/decoder.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#if defined(MESHOPTIMIZER_VERSION)
#error "the Adapter's header must not expose meshoptimizer"
#endif

namespace asset = terreate::asset;
namespace mo = terreate::adapter::asset_meshopt;

int main() {
  // Three float3 vertices (0,0,0) (1,0,0) (0,1,0), encoded by meshopt_encodeVertexBuffer.
  const std::array<unsigned char, 37> compressed = {
      0xA1, 0xFA, 0xEA, 0xAA, 0x00, 0x00, 0xFF, 0x00, 0x7F, 0x7E, 0x00, 0x00, 0x7F, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00};
  std::vector<std::byte> bytes(compressed.size());
  std::memcpy(bytes.data(), compressed.data(), bytes.size());
  asset::MeshoptBufferRequest request;
  request.input = asset::DecodeInput{bytes, asset::makeSourceIdentity("positions.bin")};
  request.mode = asset::MeshoptMode::attributes;
  request.count = 3;
  request.stride = 12;
  const auto decoded = mo::decodeMeshoptBuffer(request);
  if (!decoded || decoded->bytes.size() != 36)
    return 1;
  float positions[9] = {};
  std::memcpy(positions, decoded->bytes.data(), sizeof positions);
  const float expected[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  for (int i = 0; i < 9; ++i) {
    if (positions[i] != expected[i])
      return 2;
  }
  // Truncated data and a wrong stride are refused by name.
  const std::vector<std::byte> truncated(bytes.begin(), bytes.begin() + 20);
  request.input.bytes = truncated;
  const auto cut = mo::decodeMeshoptBuffer(request);
  if (cut || cut.error().code().category() != mo::meshopt_decode_error_category())
    return 3;
  request.input.bytes = bytes;
  request.stride = 6;
  const auto stride = mo::decodeMeshoptBuffer(request);
  if (stride || stride.error().code() != mo::make_error_code(mo::MeshoptDecodeError::malformed_meshopt))
    return 4;
  // A declared size far beyond the output limit is refused before anything is allocated.
  request.stride = 12;
  request.count = 1ULL << 40;
  const auto huge = mo::decodeMeshoptBuffer(request);
  if (huge || huge.error().code() != mo::make_error_code(mo::MeshoptDecodeError::limit_exceeded))
    return 5;
  std::puts("package.adapter_asset_meshopt: decode=PASS");
  return 0;
}
]=])
set(_meshopt_gltf_source [=[
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>
#include <terreate/adapter/asset_meshopt/decoder.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace asset = terreate::asset;
namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace mo = terreate::adapter::asset_meshopt;

namespace {
// The documented wrapping: the meshoptimizer Adapter's function is the glTF Adapter's meshopt
// decoder.
struct MeshoptDecoder {
  auto operator()(const asset::MeshoptBufferRequest &request) const
      -> terreate::Result<asset::MeshoptBufferResult> {
    return mo::decodeMeshoptBuffer(request);
  }
};

void putLe32(std::vector<std::byte> &out, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8)
    out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
}
} // namespace

int main() {
  const std::array<unsigned char, 37> compressed = {
      0xA1, 0xFA, 0xEA, 0xAA, 0x00, 0x00, 0xFF, 0x00, 0x7F, 0x7E, 0x00, 0x00, 0x7F, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00};
  // The BIN chunk: 36 zero bytes (the fallback copy of the positions) and the compressed data.
  std::vector<std::byte> bin(36, std::byte{0});
  for (const unsigned char b : compressed)
    bin.push_back(static_cast<std::byte>(b));
  while (bin.size() % 4 != 0)
    bin.push_back(std::byte{0});
  std::string json =
      R"({"asset":{"version":"2.0"},"extensionsUsed":["EXT_meshopt_compression"],)"
      R"("extensionsRequired":["EXT_meshopt_compression"],"scene":0,"scenes":[{"nodes":[0]}],)"
      R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
      R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],)"
      R"("bufferViews":[{"buffer":0,"byteLength":36,"byteStride":12,"extensions":)"
      R"({"EXT_meshopt_compression":{"buffer":0,"byteOffset":36,"byteLength":37,"byteStride":12,)"
      R"("mode":"ATTRIBUTES","count":3,"filter":"NONE"}}}],)"
      R"("buffers":[{"byteLength":)" + std::to_string(bin.size()) + "}]}";
  while (json.size() % 4 != 0)
    json.push_back(' ');
  std::vector<std::byte> glb;
  putLe32(glb, 0x46546C67U);
  putLe32(glb, 2);
  putLe32(glb, static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
  putLe32(glb, static_cast<std::uint32_t>(json.size()));
  putLe32(glb, 0x4E4F534AU);
  for (const char c : json)
    glb.push_back(static_cast<std::byte>(c));
  putLe32(glb, static_cast<std::uint32_t>(bin.size()));
  putLe32(glb, 0x004E4942U);
  glb.insert(glb.end(), bin.begin(), bin.end());

  const asset::DecodeInput input{glb, asset::makeSourceIdentity("triangle.glb")};
  MeshoptDecoder wrapper;
  const auto result =
      gltf::decodeGltf(input, {}, {}, {}, {}, gltf::MeshoptDecoderView::bind(wrapper));
  if (!result || !asset::validate(result->model) || result->model.meshes.size() != 1 ||
      result->model.meshes[0].vertexCount() != 3)
    return 1;
  const asset::AttributeStream *position = result->model.meshes[0].positions();
  if (position == nullptr || position->data.size() != 36)
    return 2;
  float values[9] = {};
  std::memcpy(values, position->data.data(), sizeof values);
  const float expected[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  for (int i = 0; i < 9; ++i) {
    if (values[i] != expected[i])
      return 3; // the fallback zeros would give 0 everywhere
  }
  for (const auto &feature : result->model.unsupported) {
    if (feature.name == "EXT_meshopt_compression")
      return 4;
  }
  // Without the decoder the required extension is refused.
  const auto refused = gltf::decodeGltf(input);
  if (refused || refused.error().code() !=
                     gltf::make_error_code(gltf::GltfDecodeError::unsupported_required_extension))
    return 5;
  std::puts("package.adapter_asset_meshopt_gltf: decode=PASS");
  return 0;
}
]=])
foreach(_meshopt_prefix_name IN ITEMS asset_only all_components)
  terreate_build_consumer(meshopt_${_meshopt_prefix_name}_runtime
    "${${_meshopt_prefix_name}_PREFIX}" AdapterAssetMeshopt "${_meshopt_source}"
    "package\\.adapter_asset_meshopt: decode=PASS")
  terreate_build_consumer(meshopt_gltf_${_meshopt_prefix_name}_runtime
    "${${_meshopt_prefix_name}_PREFIX}" "AdapterAssetGltfCgltf;AdapterAssetMeshopt"
    "${_meshopt_gltf_source}" "package\\.adapter_asset_meshopt_gltf: decode=PASS")
endforeach()

# The installed Basis Universal Adapter (#325): a consumer that links only the Adapter parses two
# embedded KTX2 files (the real ETC1S and UASTC fixtures of tests/basisu_fixtures.hpp), transcodes
# them to rgba8 and BC7, and is refused where it must be (a target that does not fit the source, a
# limit). The transcoder is compiled into the Adapter's archive, so the consumer needs no Basis
# Universal source tree: the environment variable that pointed the fixture build at it is removed
# here, before any consumer is configured, and the consumers find nothing to search for. No Vulkan,
# no GLFW.
unset(ENV{BASISU_DIR})
set(_basisu_source [=[
#include <terreate/adapter/asset_basisu/transcoder.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#include "basisu_fixtures.hpp"

#if defined(BASISD_VERSION_STRING) || defined(BASISU_LIB_VERSION_KEY_NAME)
#error "the Adapter's header must not expose Basis Universal"
#endif

namespace asset = terreate::asset;
namespace bu = terreate::adapter::asset_basisu;

template <std::size_t N>
static terreate::Result<asset::CompressedImageSource> parse(const std::array<std::uint8_t, N> &bytes) {
  asset::DecodeInput input;
  input.bytes = std::as_bytes(std::span(bytes));
  return asset::parseKtx2(input);
}

int main() {
  // UASTC with Zstandard, 16x16, 5 levels, linear: rgba8 and BC7.
  const auto uastc = parse(basisu_fixtures::uastc_rgb_16x16);
  // ETC1S with BasisLZ, 16x16 with alpha, 5 levels, sRGB.
  const auto etc1s = parse(basisu_fixtures::etc1s_rgba_16x16);
  if (!uastc || !etc1s)
    return 1;

  asset::TranscodeRequest request;
  request.target = asset::CompressedFormat::rgba8;
  const auto rgba = bu::transcodeKtx2(*uastc, request);
  if (!rgba || rgba->levels.size() != 5 || rgba->levels[0].byte_length != 16 * 16 * 4 ||
      !asset::validate(*rgba) || rgba->interpretation != asset::ColorInterpretation::linear)
    return 2;
  const auto base = rgba->imageBytes(0, 0, 0);
  // Pixel (0, 0) of the source is (0, 0, 64) and pixel (15, 0) is (255, 0, ~70): red grows to the right.
  if (!base || std::to_integer<int>((*base)[0]) > 40 ||
      std::to_integer<int>((*base)[15 * 4]) < 215)
    return 3;

  request.target = asset::CompressedFormat::bc7_rgba;
  const auto bc7 = bu::transcodeKtx2(*etc1s, request);
  if (!bc7 || bc7->levels[0].byte_length != 16 * 16 || bc7->alpha != asset::AlphaMode::straight ||
      bc7->interpretation != asset::ColorInterpretation::srgb || !asset::validate(*bc7))
    return 4;

  // A source with alpha is never silently turned into a target without it.
  request.target = asset::CompressedFormat::bc1_rgb;
  const auto bc1 = bu::transcodeKtx2(*etc1s, request);
  if (bc1 || bc1.error().code() != bu::make_error_code(bu::BasisuTranscodeError::unsupported_target))
    return 5;
  // The output limit is checked before anything is allocated.
  request.target = asset::CompressedFormat::rgba8;
  request.limits.max_output_bytes = 1000;
  const auto limited = bu::transcodeKtx2(*uastc, request);
  if (limited || limited.error().code() != bu::make_error_code(bu::BasisuTranscodeError::limit_exceeded))
    return 6;
  // An empty source is malformed, by name.
  const auto empty = bu::transcodeKtx2({}, {});
  if (empty || empty.error().code().category() != bu::basisu_transcode_error_category())
    return 7;
  std::puts("package.adapter_asset_basisu: transcode=PASS");
  return 0;
}
]=])
foreach(_basisu_prefix_name IN ITEMS asset_only all_components)
  terreate_build_consumer(basisu_${_basisu_prefix_name}_runtime
    "${${_basisu_prefix_name}_PREFIX}" AdapterAssetBasisu "${_basisu_source}"
    "package\\.adapter_asset_basisu: transcode=PASS")
endforeach()

terreate_package_configure_and_install(graphics_only OFF ON)
terreate_build_consumer(graphics_only_runtime "${graphics_only_PREFIX}" Graphics
  "${_graphics_consumer_source}")

# #362: the getting-started example is also an external consumer of the installed
# package, built against the Graphics-only install (the minimal configuration the
# documentation recommends): it is the documented program, not a copy.
file(READ "${TERREATE_SOURCE_DIR}/examples/getting_started/main.cpp" _getting_started_source)
terreate_build_consumer(getting_started_runtime "${graphics_only_PREFIX}" Graphics
  "${_getting_started_source}" "example\\.getting_started: bootstrap=PASS")

# The installed SPIR-V reflection Adapter (#262): a consumer that links only the Adapter reflects two
# embedded modules (the real fixtures of tests/spirv_reflect_fixtures.hpp), reads entry points, a
# descriptor binding, the push constant range, the specialization constants and an ambiguity finding,
# and gets an error of the Adapter's category for a mutated module. SPIRV-Reflect is compiled into the
# Adapter's archive, so the consumer needs no SPIRV-Reflect source tree: the environment variable
# that pointed the fixture build at it is removed here, before any consumer is configured, and the
# consumers find nothing to search for. SPIRV-Tools, which the Adapter's archive links, is found
# again by the package (and by the consumers' hint, as meshoptimizer is). No GLFW.
unset(ENV{SPIRV_REFLECT_DIR})
set(_spirv_reflect_source [=[
#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "spirv_reflect_fixtures.hpp"

#if defined(SPIRV_REFLECT_H) || defined(INCLUDE_SPIRV_TOOLS_LIBSPIRV_H_) || \
    defined(SPV_REFLECT_RESULT_SUCCESS)
#error "the Adapter's header must not expose SPIRV-Reflect or SPIRV-Tools"
#endif

namespace gfx = terreate::graphics;
namespace sr = terreate::adapter::graphics_spirv_reflect;
namespace fx = spirv_reflect_fixtures;

int main() {
  const auto compute = sr::reflectSpirv(std::span<const std::uint32_t>(fx::compute));
  if (!compute || compute->entry_points.size() != 1)
    return 1;
  const auto &entry = compute->entry_points[0];
  if (entry.name != "main" || entry.stage != vk::ShaderStageFlagBits::eCompute)
    return 2;
  // set 0 binding 1 is a read-only storage buffer named in_buf.
  bool found_binding = false;
  for (const auto &binding : entry.descriptor_bindings) {
    if (binding.set == 0 && binding.binding == 1) {
      found_binding = binding.descriptor_type == vk::DescriptorType::eStorageBuffer &&
                      binding.access == gfx::ReflectedAccess::read_only && binding.name == "in_buf" &&
                      binding.stages == vk::ShaderStageFlagBits::eCompute;
    }
  }
  if (!found_binding || entry.descriptor_bindings.size() != 4)
    return 3;
  if (entry.push_constant_ranges.size() != 1 || entry.push_constant_ranges[0].offset != 0 ||
      entry.push_constant_ranges[0].size != 12)
    return 4;
  if (compute->specialization_constants.size() != 3 ||
      compute->specialization_constants[0].constant_id != 3 ||
      compute->specialization_constants[1].constant_id != 5 ||
      compute->specialization_constants[2].constant_id != 9 || !compute->findings.empty())
    return 5;

  const auto multi = sr::reflectSpirv(std::span<const std::uint32_t>(fx::multi_entry));
  if (!multi || multi->entry_points.size() != 2 || multi->entry_points[0].name != "vmain" ||
      multi->entry_points[1].name != "fmain")
    return 6;
  // set 0 binding 0 is a uniform buffer in one entry point and a storage buffer in the other.
  if (!multi->hasFindings(gfx::ReflectionFindingKind::ambiguous))
    return 7;

  // A mutated instruction word is invalid SPIR-V: refused by the Adapter's own category.
  std::vector<std::uint32_t> mutated(fx::compute.begin(), fx::compute.end());
  mutated[5] = 0;
  const auto bad = sr::reflectSpirv(std::span<const std::uint32_t>(mutated));
  if (bad || bad.error().code().category() != sr::spirv_reflect_error_category())
    return 8;
  std::puts("package.adapter_graphics_spirv_reflect: reflect=PASS");
  return 0;
}
]=])
foreach(_spirv_reflect_prefix_name IN ITEMS graphics_only all_components)
  terreate_build_consumer(spirv_reflect_${_spirv_reflect_prefix_name}_runtime
    "${${_spirv_reflect_prefix_name}_PREFIX}" AdapterGraphicsSpirvReflect "${_spirv_reflect_source}"
    "package\\.adapter_graphics_spirv_reflect: reflect=PASS")
endforeach()

# The installed shaderc Adapter (#521): a consumer that links only the Adapter compiles a real
# compute shader through compileShader, checks the SPIR-V and the structured result, gets a located
# source error both as a result (the default) and as a compile_failed error (the caller's choice, with
# the complete result in the out argument), and sees an unsupported language refused by name. shaderc
# itself is found again by the consumer's configure (the environment variable SHADERC_DIR or the
# standard search); no consumer source includes a shaderc header.
set(_shaderc_source [=[
#include <terreate/adapter/graphics_shaderc/compiler.hpp>

#include <cstdio>
#include <string_view>

#if defined(SHADERC_SHADERC_H_) || defined(SHADERC_SHADERC_HPP_) || defined(GLFW_VERSION_MAJOR)
#error "the Adapter's header must not expose shaderc or GLFW"
#endif

namespace gfx = terreate::graphics;
namespace sc = terreate::adapter::graphics_shaderc;

int main() {
  sc::ShadercCompiler compiler;
  if (!compiler.valid())
    return 1;
  const auto view = gfx::ShaderCompilerView::bind(compiler);

  constexpr std::string_view good = "#version 450\n"
                                    "layout(local_size_x = 4) in;\n"
                                    "layout(std430, binding = 0) buffer B { uint v[]; } b;\n"
                                    "void main() { b.v[gl_GlobalInvocationID.x] = 1u; }\n";
  gfx::ShaderCompileRequest request;
  request.source = gfx::shaderSourceBytes(good);
  request.name = "smoke.comp";
  request.stage = vk::ShaderStageFlagBits::eCompute;
  const auto compiled = gfx::compileShader(view, request);
  if (!compiled || !compiled->succeeded || !compiled->spirv() || compiled->backend.name != "shaderc")
    return 2;

  constexpr std::string_view broken = "#version 450\nvoid main() { int x = ; }\n";
  request.source = gfx::shaderSourceBytes(broken);
  request.name = "broken.vert";
  request.stage = vk::ShaderStageFlagBits::eVertex;
  const auto as_result = gfx::compileShader(view, request);
  if (!as_result || as_result->succeeded || as_result->diagnostics.empty() ||
      as_result->diagnostics[0].location.source != "broken.vert" ||
      as_result->diagnostics[0].location.line != 2)
    return 3;

  request.source_error_policy = gfx::ShaderSourceErrorPolicy::as_error;
  gfx::ShaderCompileResult kept;
  const auto as_error = gfx::compileShader(view, request, {}, &kept);
  if (as_error || as_error.error().code() != gfx::make_error_code(gfx::ShaderCompileError::compile_failed) ||
      kept.diagnostics.empty() || kept.diagnostics[0].location.line != 2)
    return 4;

  request.language = gfx::ShaderSourceLanguage::slang;
  const auto unsupported = gfx::compileShader(view, request);
  if (unsupported ||
      unsupported.error().code() != gfx::make_error_code(gfx::ShaderCompileError::unsupported_language))
    return 5;
  std::puts("package.adapter_graphics_shaderc: shaderc=PASS");
  return 0;
}
]=])
foreach(_shaderc_prefix_name IN ITEMS graphics_only all_components)
  terreate_build_consumer(shaderc_${_shaderc_prefix_name}_runtime
    "${${_shaderc_prefix_name}_PREFIX}" AdapterGraphicsShaderc "${_shaderc_source}"
    "package\\.adapter_graphics_shaderc: shaderc=PASS")
endforeach()

# The installed FreeType Adapter (#527): a consumer that links only the Adapter refuses bytes that
# only look like a WOFF container with the Adapter's own error and names the container with
# inspectFontContainer. That needs the installed archive and an initialized FreeType, which the
# consumer's configure finds again (the environment variable FREETYPE_DIR or the standard search);
# no consumer source includes a FreeType header, and none of FreeType's names is visible.
set(_freetype_source [=[
#include <terreate/adapter/asset_freetype/rasterizer.hpp>

#include <array>
#include <cstddef>
#include <cstdio>

#if defined(FT_FREETYPE_H) || defined(FT_FREETYPE_H_) || defined(FREETYPE_MAJOR) || \
    defined(GLFW_VERSION_MAJOR) || defined(VK_VERSION_1_0)
#error "the Adapter's header must not expose FreeType, Vulkan or GLFW"
#endif

// FT_Face is a FreeType typedef: this fails to compile if the Adapter's headers declared it.
struct FT_Face {};

namespace ft = terreate::adapter::asset_freetype;

int main() {
  const std::array<std::byte, 4> garbage{std::byte{'w'}, std::byte{'O'}, std::byte{'F'},
                                         std::byte{'F'}};
  terreate::asset::FontSource source;
  source.bytes = terreate::asset::ByteView{garbage.data(), garbage.size()};
  const auto opened = ft::FontRasterizer::open(source, ft::FontOpenOptions{.id = {1}});
  if (opened ||
      opened.error().code() != ft::make_error_code(ft::FreetypeError::unsupported_container))
    return 1;
  const auto container = ft::inspectFontContainer(source.bytes);
  if (!container || container->container != terreate::asset::FontContainer::woff)
    return 2;
  std::puts("package.adapter_asset_freetype: freetype=PASS");
  return 0;
}
]=])
foreach(_freetype_prefix_name IN ITEMS asset_only all_components)
  terreate_build_consumer(freetype_${_freetype_prefix_name}_runtime
    "${${_freetype_prefix_name}_PREFIX}" AdapterAssetFreetype "${_freetype_source}"
    "package\\.adapter_asset_freetype: freetype=PASS")
endforeach()

# The installed HarfBuzz Adapter (#301): a consumer that links only the Adapter creates a shaper,
# which needs the installed archive and an initialized HarfBuzz, which the consumer's configure finds
# again (the environment variable HARFBUZZ_DIR or the standard search); no consumer source includes
# a HarfBuzz header, and none of HarfBuzz's names is visible.
set(_harfbuzz_source [=[
#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

#include <cstdio>

#if defined(HB_H) || defined(HB_OT_H) || defined(HB_VERSION_MAJOR) || \
    defined(GLFW_VERSION_MAJOR) || defined(VK_VERSION_1_0)
#error "the Adapter's header must not expose HarfBuzz, Vulkan or GLFW"
#endif

// hb_buffer_t is a HarfBuzz typedef: this fails to compile if the Adapter's headers declared it.
struct hb_buffer_t {};

namespace hbs = terreate::adapter::asset_harfbuzz;

int main() {
  auto shaper = hbs::HarfbuzzShaper::create();
  if (!shaper || !shaper->valid())
    return 1;
  if (shaper->faceCount() != 0)
    return 2;
  std::puts("package.adapter_asset_harfbuzz: harfbuzz=PASS");
  return 0;
}
]=])
if(_terreate_harfbuzz_adapter)
  foreach(_harfbuzz_prefix_name IN ITEMS asset_only all_components)
    terreate_build_consumer(harfbuzz_${_harfbuzz_prefix_name}_runtime
      "${${_harfbuzz_prefix_name}_PREFIX}" AdapterAssetHarfbuzz "${_harfbuzz_source}"
      "package\\.adapter_asset_harfbuzz: harfbuzz=PASS")
  endforeach()
endif()

# The installed ICU Adapter (#561): a consumer that links only the Adapter breaks a text into lines,
# which needs the installed archive and ICU, which the consumer's configure finds again (the
# environment variable ICU_DIR or the standard search); no consumer source includes an ICU header, and
# none of ICU's names is visible.
set(_icu_source [=[
#include <terreate/adapter/asset_icu/bidi.hpp>
#include <terreate/adapter/asset_icu/line_break.hpp>

#include <cstdio>
#include <string>
#include <vector>

#if defined(UBRK_H) || defined(UBIDI_H) || defined(UTEXT_H) || defined(U_ICU_VERSION) || defined(U_ICU_VERSION_MAJOR_NUM) || \
    defined(GLFW_VERSION_MAJOR) || defined(VK_VERSION_1_0)
#error "the Adapter's header must not expose ICU, Vulkan or GLFW"
#endif

// UBreakIterator is an ICU typedef: this fails to compile if the Adapter's headers declared it.
struct UBreakIterator {};

namespace icu = terreate::adapter::asset_icu;
namespace asset = terreate::asset;

int main() {
  const auto language = asset::makeLanguageTag("ja", asset::defaultShapeLimits());
  if (!language)
    return 1;
  const icu::LineBreakOptions options(*language, icu::LineBreakStrictness::strict,
                                      asset::Utf8Policy::error);
  std::vector<asset::BreakOpportunity> breaks;
  // "ab cd": one opportunity, after the space (offset 3), hanging from byte 2.
  if (!icu::lineBreakOpportunities("ab cd", options, asset::defaultShapeLimits(), breaks))
    return 2;
  if (breaks.size() != 1 || breaks[0].text_offset != 3 || breaks[0].hang_begin != 2)
    return 3;
  // The bidi levels of the same Adapter: "ab" then a Hebrew letter (2 bytes) in an ltr paragraph
  // are two level runs, 0 and 1.
  icu::BidiResult levels;
  const icu::BidiOptions bidi_options(icu::ParagraphDirection::ltr, asset::Utf8Policy::error);
  if (!icu::resolveBidi("ab\xD7\x90", bidi_options, asset::defaultShapeLimits(), levels))
    return 4;
  if (levels.runs.size() != 2 || levels.runs[1].level != 1 || levels.paragraphs.size() != 1)
    return 5;
  std::puts("package.adapter_asset_icu: icu=PASS");
  return 0;
}
]=])
if(_terreate_icu_adapter)
  foreach(_icu_prefix_name IN ITEMS asset_only all_components)
    terreate_build_consumer(icu_${_icu_prefix_name}_runtime
      "${${_icu_prefix_name}_PREFIX}" AdapterAssetIcu "${_icu_source}"
      "package\\.adapter_asset_icu: icu=PASS")
  endforeach()
endif()

set(_core_isolation_consumer
  "${_terreate_package_root}/all_components/core-isolation-consumer")
set(_core_isolation_build
  "${_terreate_package_root}/all_components/core-isolation-consumer-build")
file(MAKE_DIRECTORY "${_core_isolation_consumer}")
file(WRITE "${_core_isolation_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateCoreIsolationConsumer LANGUAGES CXX)
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
find_package(Terreate REQUIRED COMPONENTS Core)
if(TARGET Terreate::Platform OR TARGET Terreate::Graphics OR
   TARGET Vulkan::Vulkan OR Vulkan_FOUND)
  message(FATAL_ERROR "Core-only package imported an optional/Vulkan target")
endif()
add_executable(core_isolation main.cpp)
target_link_libraries(core_isolation PRIVATE Terreate::Core)
]=])
file(WRITE "${_core_isolation_consumer}/main.cpp" "int main() { return 0; }\n")
set(_core_isolation_command
  "${CMAKE_COMMAND}" -S "${_core_isolation_consumer}"
  -B "${_core_isolation_build}"
  "-DCMAKE_PREFIX_PATH:PATH=${_all_prefix}"
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE)
terreate_append_generator_and_compiler(_core_isolation_command)
execute_process(
  COMMAND ${_core_isolation_command}
  RESULT_VARIABLE _core_isolation_result
  OUTPUT_VARIABLE _core_isolation_output
  ERROR_VARIABLE _core_isolation_error)
if(NOT _core_isolation_result EQUAL 0)
  message(FATAL_ERROR
    "Core package isolation configuration failed\n"
    "${_core_isolation_output}\n${_core_isolation_error}")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_core_isolation_build}"
  RESULT_VARIABLE _core_isolation_build_result
  OUTPUT_VARIABLE _core_isolation_build_output
  ERROR_VARIABLE _core_isolation_build_error)
if(NOT _core_isolation_build_result EQUAL 0)
  message(FATAL_ERROR
    "Core package isolation build failed\n"
    "${_core_isolation_build_output}\n${_core_isolation_build_error}")
endif()

set(_optional_no_vulkan_consumer
  "${_terreate_package_root}/all_components/optional-no-vulkan-consumer")
set(_optional_no_vulkan_build
  "${_terreate_package_root}/all_components/optional-no-vulkan-consumer-build")
file(MAKE_DIRECTORY "${_optional_no_vulkan_consumer}")
file(WRITE "${_optional_no_vulkan_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateOptionalGraphicsWithoutVulkan LANGUAGES CXX)
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS Graphics)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_Graphics_FOUND OR TARGET Terreate::Graphics)
  message(FATAL_ERROR "optional Graphics changed Core-only package resolution")
endif()
if(NOT DEFINED Terreate_NOT_FOUND_MESSAGE OR
   NOT "${Terreate_NOT_FOUND_MESSAGE}" MATCHES "Vulkan")
  message(FATAL_ERROR "optional Graphics did not preserve the Vulkan diagnostic")
endif()
]=])
set(_optional_no_vulkan_command
  "${CMAKE_COMMAND}" -S "${_optional_no_vulkan_consumer}"
  -B "${_optional_no_vulkan_build}"
  "-DCMAKE_PREFIX_PATH:PATH=${_all_prefix}"
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE)
terreate_append_generator_and_compiler(_optional_no_vulkan_command)
execute_process(
  COMMAND ${_optional_no_vulkan_command}
  RESULT_VARIABLE _optional_no_vulkan_result
  OUTPUT_VARIABLE _optional_no_vulkan_output
  ERROR_VARIABLE _optional_no_vulkan_error)
if(NOT _optional_no_vulkan_result EQUAL 0)
  message(FATAL_ERROR
    "optional Graphics without Vulkan configuration failed\n"
    "${_optional_no_vulkan_output}\n${_optional_no_vulkan_error}")
endif()

set(_required_no_vulkan_consumer
  "${_terreate_package_root}/all_components/required-no-vulkan-consumer")
set(_required_no_vulkan_build
  "${_terreate_package_root}/all_components/required-no-vulkan-consumer-build")
file(MAKE_DIRECTORY "${_required_no_vulkan_consumer}")
file(WRITE "${_required_no_vulkan_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateRequiredGraphicsWithoutVulkan LANGUAGES CXX)
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
find_package(Terreate REQUIRED COMPONENTS Graphics)
]=])
set(_required_no_vulkan_command
  "${CMAKE_COMMAND}" -S "${_required_no_vulkan_consumer}"
  -B "${_required_no_vulkan_build}"
  "-DCMAKE_PREFIX_PATH:PATH=${_all_prefix}"
  -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=TRUE)
terreate_append_generator_and_compiler(_required_no_vulkan_command)
execute_process(
  COMMAND ${_required_no_vulkan_command}
  RESULT_VARIABLE _required_no_vulkan_result
  OUTPUT_VARIABLE _required_no_vulkan_output
  ERROR_VARIABLE _required_no_vulkan_error)
if(_required_no_vulkan_result EQUAL 0)
  message(FATAL_ERROR "required Graphics unexpectedly configured without Vulkan")
endif()
string(TOLOWER "${_required_no_vulkan_output}\n${_required_no_vulkan_error}"
  _required_no_vulkan_diagnostics)
if(NOT _required_no_vulkan_diagnostics MATCHES "vulkan")
  message(FATAL_ERROR
    "required Graphics failure did not identify Vulkan\n"
    "${_required_no_vulkan_output}\n${_required_no_vulkan_error}")
endif()

# A partial Vulkan package must not satisfy the installed Graphics header
# contract, even when it also publishes a complete transitive Headers target.
# The partial directory is intentionally first in the effective target include
# order, so a probe that checks each directory in isolation would accept the
# package and defer the failure to a consumer compile.
set(_decoy_vulkan_root "${_terreate_package_root}/decoy-vulkan")
set(_decoy_vulkan_include "${_decoy_vulkan_root}/include")
set(_decoy_vulkan_config "${_decoy_vulkan_root}/lib/cmake/Vulkan")
file(MAKE_DIRECTORY "${_decoy_vulkan_include}/vulkan"
  "${_decoy_vulkan_config}")
file(WRITE "${_decoy_vulkan_include}/vulkan/vulkan_core.h"
  "#pragma once\n"
  "#define VK_API_VERSION_1_3 4202496U\n")
file(WRITE "${_decoy_vulkan_include}/vulkan/vulkan.hpp"
  "#pragma once\n"
  "// Deliberately partial Hpp declarations.\n")
file(WRITE "${_decoy_vulkan_include}/vulkan/vulkan_raii.hpp"
  "#pragma once\n"
  "// Deliberately partial RAII declarations; Device is absent.\n")
file(WRITE "${_decoy_vulkan_config}/VulkanConfig.cmake"
  "set(Vulkan_VERSION 1.3.0)\n"
  "set(Vulkan_FOUND TRUE)\n"
  "add_library(Vulkan::Headers INTERFACE IMPORTED)\n"
  "set_property(TARGET Vulkan::Headers PROPERTY INTERFACE_INCLUDE_DIRECTORIES\n"
  "  \"$ENV{VULKAN_HEADERS_INCLUDE}\")\n"
  "add_library(Vulkan::Vulkan INTERFACE IMPORTED)\n"
  "set_property(TARGET Vulkan::Vulkan PROPERTY INTERFACE_INCLUDE_DIRECTORIES\n"
  "  \"${_decoy_vulkan_include}\")\n"
  "set_property(TARGET Vulkan::Vulkan PROPERTY INTERFACE_LINK_LIBRARIES\n"
  "  Vulkan::Headers)\n")
file(WRITE "${_decoy_vulkan_config}/VulkanConfigVersion.cmake"
  "set(PACKAGE_VERSION \"1.3.0\")\n"
  "if(PACKAGE_FIND_VERSION VERSION_LESS_EQUAL PACKAGE_VERSION)\n"
  "  set(PACKAGE_VERSION_COMPATIBLE TRUE)\n"
  "endif()\n")

set(_decoy_consumer "${_terreate_package_root}/all_components/decoy-consumer")
set(_decoy_build "${_terreate_package_root}/all_components/decoy-consumer-build")
file(MAKE_DIRECTORY "${_decoy_consumer}")
file(WRITE "${_decoy_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateDecoyVulkan LANGUAGES CXX)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)
set(CMAKE_FIND_PACKAGE_NO_MODULE TRUE)
find_package(Terreate REQUIRED COMPONENTS Graphics)
]=])
set(_decoy_command
  "${CMAKE_COMMAND}" -S "${_decoy_consumer}" -B "${_decoy_build}"
  "-DCMAKE_PREFIX_PATH:PATH=${_all_prefix}"
  "-DVulkan_DIR:PATH=${_decoy_vulkan_config}")
terreate_append_generator_and_compiler(_decoy_command)
execute_process(
  COMMAND ${_decoy_command}
  RESULT_VARIABLE _decoy_result
  OUTPUT_VARIABLE _decoy_output
  ERROR_VARIABLE _decoy_error)
if(_decoy_result EQUAL 0)
  message(FATAL_ERROR "incomplete Vulkan package unexpectedly enabled Graphics")
endif()
string(TOLOWER "${_decoy_output}\n${_decoy_error}" _decoy_diagnostics)
if(NOT _decoy_diagnostics MATCHES "compile|declaration|vulkan")
  message(FATAL_ERROR
    "incomplete Vulkan rejection was not actionable\n"
    "${_decoy_output}\n${_decoy_error}")
endif()

# #285: the installed package as an external consumer sees it.
# Configure-only consumer projects; each takes only CMAKE_PREFIX_PATH.
function(terreate_configure_consumer name prefix body result_variable output_variable)
  set(_consumer "${_terreate_package_root}/external/${name}")
  set(_build "${_terreate_package_root}/external/${name}-build")
  file(REMOVE_RECURSE "${_consumer}" "${_build}")
  file(MAKE_DIRECTORY "${_consumer}")
  file(WRITE "${_consumer}/CMakeLists.txt"
    "cmake_minimum_required(VERSION 3.28)\n"
    "project(TerreateExternalConsumer LANGUAGES CXX)\n"
    "set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)\n"
    "set(CMAKE_FIND_PACKAGE_NO_MODULE TRUE)\n"
    "${body}")
  set(_command "${CMAKE_COMMAND}" -S "${_consumer}" -B "${_build}"
    "-DCMAKE_PREFIX_PATH:PATH=${prefix}"
    "-DTERREATE_TEST_PREFIX:PATH=${prefix}"
    "-DTERREATE_TEST_SOURCE_DIR:PATH=${_terreate_source_dir}"
    # Whether the installed packages hold the HarfBuzz and ICU Adapters (#622); a body that needs
    # one tests these variables.
    "-DTERREATE_TEST_HARFBUZZ_ADAPTER=${_terreate_harfbuzz_adapter}"
    "-DTERREATE_TEST_ICU_ADAPTER=${_terreate_icu_adapter}")
  terreate_append_draco_hint(_command)
  terreate_append_meshopt_hint(_command)
  terreate_append_spirv_tools_hint(_command)
  terreate_append_generator_and_compiler(_command)
  execute_process(
    COMMAND ${_command}
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error)
  set(${result_variable} "${_result}" PARENT_SCOPE)
  set(${output_variable} "${_output}\n${_error}" PARENT_SCOPE)
endfunction()

# 1. Requesting a component that was not built is a clear configure error
#    naming the component and the option to enable it.
foreach(_disabled_case IN ITEMS "core_only;Graphics;GRAPHICS" "core_only;Platform;PLATFORM"
                                "core_only;Asset;ASSET"
                                "core_only;Geometry;GEOMETRY"
                                "asset_only;Geometry;GEOMETRY"
                                "core_only;Rendering;RENDERING"
                                "geometry_only;Rendering;RENDERING"
                                "core_only;Ui;UI"
                                "geometry_only;Ui;UI"
                                "graphics_only;Asset;ASSET"
                                "graphics_only;Platform;PLATFORM"
                                "core_only;IntegrationPlatformGraphics;INTEGRATION_PLATFORM_GRAPHICS"
                                "platform_only;IntegrationPlatformGraphics;INTEGRATION_PLATFORM_GRAPHICS"
                                "graphics_only;IntegrationPlatformGraphics;INTEGRATION_PLATFORM_GRAPHICS"
                                "core_only;IntegrationAssetGraphics;INTEGRATION_ASSET_GRAPHICS"
                                "asset_only;IntegrationAssetGraphics;INTEGRATION_ASSET_GRAPHICS"
                                "graphics_only;IntegrationAssetGraphics;INTEGRATION_ASSET_GRAPHICS"
                                "core_only;IntegrationAssetRendering;INTEGRATION_ASSET_RENDERING"
                                "asset_only;IntegrationAssetRendering;INTEGRATION_ASSET_RENDERING"
                                "geometry_only;IntegrationAssetRendering;INTEGRATION_ASSET_RENDERING"
                                "rendering_only;IntegrationAssetRendering;INTEGRATION_ASSET_RENDERING"
                                "core_only;IntegrationAssetUi;INTEGRATION_ASSET_UI"
                                "asset_only;IntegrationAssetUi;INTEGRATION_ASSET_UI"
                                "ui_only;IntegrationAssetUi;INTEGRATION_ASSET_UI"
                                "core_only;IntegrationPlatformUi;INTEGRATION_PLATFORM_UI"
                                "platform_only;IntegrationPlatformUi;INTEGRATION_PLATFORM_UI"
                                "ui_only;IntegrationPlatformUi;INTEGRATION_PLATFORM_UI"
                                "core_only;IntegrationRenderingGraphics;INTEGRATION_RENDERING_GRAPHICS"
                                "rendering_only;IntegrationRenderingGraphics;INTEGRATION_RENDERING_GRAPHICS"
                                "geometry_only;IntegrationRenderingGraphics;INTEGRATION_RENDERING_GRAPHICS"
                                "graphics_only;IntegrationRenderingGraphics;INTEGRATION_RENDERING_GRAPHICS"
                                "core_only;AdapterAssetImageStb;ADAPTER_ASSET_IMAGE_STB"
                                "platform_only;AdapterAssetImageStb;ADAPTER_ASSET_IMAGE_STB"
                                "graphics_only;AdapterAssetImageStb;ADAPTER_ASSET_IMAGE_STB"
                                "core_only;AdapterAssetGltfCgltf;ADAPTER_ASSET_GLTF_CGLTF"
                                "platform_only;AdapterAssetGltfCgltf;ADAPTER_ASSET_GLTF_CGLTF"
                                "graphics_only;AdapterAssetGltfCgltf;ADAPTER_ASSET_GLTF_CGLTF"
                                "core_only;AdapterAssetDraco;ADAPTER_ASSET_DRACO"
                                "platform_only;AdapterAssetDraco;ADAPTER_ASSET_DRACO"
                                "graphics_only;AdapterAssetDraco;ADAPTER_ASSET_DRACO"
                                "core_only;AdapterAssetMeshopt;ADAPTER_ASSET_MESHOPT"
                                "platform_only;AdapterAssetMeshopt;ADAPTER_ASSET_MESHOPT"
                                "graphics_only;AdapterAssetMeshopt;ADAPTER_ASSET_MESHOPT"
                                "core_only;AdapterAssetBasisu;ADAPTER_ASSET_BASISU"
                                "platform_only;AdapterAssetBasisu;ADAPTER_ASSET_BASISU"
                                "graphics_only;AdapterAssetBasisu;ADAPTER_ASSET_BASISU"
                                "core_only;AdapterGraphicsSpirvReflect;ADAPTER_GRAPHICS_SPIRV_REFLECT"
                                "platform_only;AdapterGraphicsSpirvReflect;ADAPTER_GRAPHICS_SPIRV_REFLECT"
                                "core_only;AdapterGraphicsShaderc;ADAPTER_GRAPHICS_SHADERC"
                                "platform_only;AdapterGraphicsShaderc;ADAPTER_GRAPHICS_SHADERC"
                                "core_only;AdapterAssetFreetype;ADAPTER_ASSET_FREETYPE"
                                "platform_only;AdapterAssetFreetype;ADAPTER_ASSET_FREETYPE"
                                "graphics_only;AdapterAssetFreetype;ADAPTER_ASSET_FREETYPE"
                                "core_only;AdapterAssetHarfbuzz;ADAPTER_ASSET_HARFBUZZ"
                                "platform_only;AdapterAssetHarfbuzz;ADAPTER_ASSET_HARFBUZZ"
                                "graphics_only;AdapterAssetHarfbuzz;ADAPTER_ASSET_HARFBUZZ"
                                "core_only;AdapterAssetIcu;ADAPTER_ASSET_ICU"
                                "platform_only;AdapterAssetIcu;ADAPTER_ASSET_ICU"
                                "graphics_only;AdapterAssetIcu;ADAPTER_ASSET_ICU")
  list(GET _disabled_case 0 _disabled_prefix_name)
  list(GET _disabled_case 1 _disabled_component)
  list(GET _disabled_case 2 _disabled_option)
  terreate_configure_consumer(
    "disabled-${_disabled_prefix_name}-${_disabled_component}"
    "${${_disabled_prefix_name}_PREFIX}"
    "find_package(Terreate REQUIRED COMPONENTS ${_disabled_component})\n"
    _disabled_result _disabled_output)
  if(_disabled_result EQUAL 0)
    message(FATAL_ERROR
      "${_disabled_prefix_name} package accepted the disabled component "
      "${_disabled_component}\n${_disabled_output}")
  endif()
  string(REGEX REPLACE "[ \t\r\n]+" " " _disabled_flat "${_disabled_output}")
  if(NOT _disabled_flat MATCHES
       "component '${_disabled_component}' is disabled in this installation" OR
     NOT _disabled_flat MATCHES "reconfigure Terreate with TERREATE_BUILD_${_disabled_option}=ON")
    message(FATAL_ERROR
      "${_disabled_prefix_name} package did not explain the disabled component "
      "${_disabled_component}\n${_disabled_output}")
  endif()
endforeach()
# Without the HarfBuzz or ICU library the build under test leaves that Adapter out of the
# packages that have Asset (#622): asking for it is the same clear error.
foreach(_off_adapter IN ITEMS HARFBUZZ ICU)
  string(TOLOWER "${_off_adapter}" _off_adapter_lower)
  if(_terreate_${_off_adapter_lower}_adapter)
    continue()
  endif()
  if("${_off_adapter}" STREQUAL "HARFBUZZ")
    set(_off_component AdapterAssetHarfbuzz)
  else()
    set(_off_component AdapterAssetIcu)
  endif()
  foreach(_off_prefix_name IN ITEMS asset_only all_components)
    terreate_configure_consumer(
      "disabled-${_off_prefix_name}-${_off_component}"
      "${${_off_prefix_name}_PREFIX}"
      "find_package(Terreate REQUIRED COMPONENTS ${_off_component})\n"
      _off_result _off_output)
    if(_off_result EQUAL 0)
      message(FATAL_ERROR
        "${_off_prefix_name} package accepted the disabled component ${_off_component}\n${_off_output}")
    endif()
    string(REGEX REPLACE "[ \t\r\n]+" " " _off_flat "${_off_output}")
    if(NOT _off_flat MATCHES "component '${_off_component}' is disabled in this installation" OR
       NOT _off_flat MATCHES "reconfigure Terreate with TERREATE_BUILD_ADAPTER_ASSET_${_off_adapter}=ON")
      message(FATAL_ERROR
        "${_off_prefix_name} package did not explain the disabled component ${_off_component}\n${_off_output}")
    endif()
  endforeach()
endforeach()
terreate_configure_consumer(disabled-optional "${core_only_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS Graphics)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_Graphics_FOUND OR TARGET Terreate::Graphics)
  message(FATAL_ERROR "an optional disabled Graphics changed Core resolution")
endif()
]=] _disabled_optional_result _disabled_optional_output)
if(NOT _disabled_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional disabled component failed configuration\n${_disabled_optional_output}")
endif()

# 2. Installed package files and the include directories a consumer receives
#    must not refer to the source tree or the fixture build trees. The install
#    prefixes live under the build tree, so paths inside a prefix are allowed.
foreach(_prefix_name IN ITEMS all_components core_only asset_only geometry_only rendering_only ui_only platform_only graphics_only)
  file(GLOB_RECURSE _package_files "${${_prefix_name}_PREFIX}/*.cmake")
  if(NOT _package_files)
    message(FATAL_ERROR "${_prefix_name} install has no CMake package files")
  endif()
  foreach(_package_file IN LISTS _package_files)
    file(READ "${_package_file}" _package_contents)
    string(FIND "${_package_contents}" "${_terreate_source_dir}" _source_reference)
    string(FIND "${_package_contents}" "fixture-build" _build_reference)
    if(NOT _source_reference EQUAL -1 OR NOT _build_reference EQUAL -1)
      message(FATAL_ERROR
        "${_prefix_name} package file refers to the source or build tree: "
        "${_package_file}")
    endif()
  endforeach()
endforeach()
terreate_configure_consumer(source-independence "${_all_prefix}" [=[
set(_text_adapter_components)
if(TERREATE_TEST_HARFBUZZ_ADAPTER)
  list(APPEND _text_adapter_components AdapterAssetHarfbuzz)
endif()
if(TERREATE_TEST_ICU_ADAPTER)
  list(APPEND _text_adapter_components AdapterAssetIcu)
endif()
find_package(Terreate REQUIRED COMPONENTS Core Asset Geometry Rendering Ui Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi IntegrationRenderingGraphics AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu
                                          AdapterGraphicsSpirvReflect AdapterGraphicsShaderc AdapterAssetFreetype ${_text_adapter_components})
foreach(_target IN ITEMS Terreate::Core Terreate::Asset Terreate::Geometry Terreate::Rendering Terreate::Ui Terreate::Platform Terreate::Graphics
                         Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                         Terreate::AdapterAssetImageStb)
  foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
    get_target_property(_includes ${_target} ${_property})
    if(NOT _includes)
      continue()
    endif()
    foreach(_include IN LISTS _includes)
      # A generator expression is not a path, so it cannot be compared below.
      if(_include MATCHES [[\$<]])
        message(FATAL_ERROR
          "${_target} ${_property} has an unresolved generator expression: ${_include}")
      endif()
      cmake_path(IS_PREFIX TERREATE_TEST_PREFIX "${_include}" NORMALIZE _in_prefix)
      cmake_path(IS_PREFIX TERREATE_TEST_SOURCE_DIR "${_include}" NORMALIZE _in_source)
      if(_in_source AND NOT _in_prefix)
        message(FATAL_ERROR
          "${_target} ${_property} exposes a source/build-tree include: ${_include}")
      endif()
    endforeach()
  endforeach()
endforeach()
]=] _source_independence_result _source_independence_output)
if(NOT _source_independence_result EQUAL 0)
  message(FATAL_ERROR
    "installed include directories are not source-tree independent\n"
    "${_source_independence_output}")
endif()

# 3. Core and Graphics consumers never receive a GLFW (windowing) dependency.
#    Only a Platform request (#347) searches for GLFW; the all_components cases
#    below have Platform installed, so this checks a real boundary.
set(_no_glfw_check [=[
get_property(_imported DIRECTORY PROPERTY IMPORTED_TARGETS)
foreach(_target IN LISTS _imported)
  string(TOLOWER "${_target}" _target_lower)
  if(_target_lower MATCHES "glfw")
    message(FATAL_ERROR "consumer imported a GLFW target: ${_target}")
  endif()
endforeach()
foreach(_target IN ITEMS Terreate::Core Terreate::Graphics)
  if(TARGET ${_target})
    get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
    string(TOLOWER "${_links}" _links_lower)
    if(_links_lower MATCHES "glfw")
      message(FATAL_ERROR "${_target} links GLFW: ${_links}")
    endif()
  endif()
endforeach()
]=])
foreach(_glfw_case IN ITEMS "core_only;Core" "graphics_only;Graphics" "all_components;Core"
                            "all_components;Core Graphics")
  list(GET _glfw_case 0 _glfw_prefix_name)
  list(GET _glfw_case 1 _glfw_components)
  string(REPLACE " " "-" _glfw_suffix "${_glfw_components}")
  terreate_configure_consumer("no-glfw-${_glfw_prefix_name}-${_glfw_suffix}"
    "${${_glfw_prefix_name}_PREFIX}"
    "find_package(Terreate REQUIRED COMPONENTS ${_glfw_components})\n${_no_glfw_check}"
    _no_glfw_result _no_glfw_output)
  if(NOT _no_glfw_result EQUAL 0)
    message(FATAL_ERROR
      "${_glfw_prefix_name} ${_glfw_components} consumer saw GLFW\n${_no_glfw_output}")
  endif()
endforeach()

# 3b. An Asset consumer receives neither Vulkan nor GLFW nor Graphics nor
#     Platform: the package is configured and built with both searches
#     disabled, and Terreate::Asset links Core only (#345).
foreach(_asset_prefix_name IN ITEMS asset_only all_components)
  terreate_configure_consumer("asset-isolation-${_asset_prefix_name}"
    "${${_asset_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS Asset)
if(NOT TARGET Terreate::Asset OR NOT TARGET Terreate::Core)
  message(FATAL_ERROR "an Asset request did not import Asset and Core")
endif()
# Only the Draco Adapter request searches for Draco (#475).
if(TARGET draco::draco OR TARGET draco::draco_static)
  message(FATAL_ERROR "an Asset request imported Draco")
endif()
# And only the meshoptimizer Adapter request searches for meshoptimizer (#476).
if(TARGET meshoptimizer::meshoptimizer)
  message(FATAL_ERROR "an Asset request imported meshoptimizer")
endif()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an Asset request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::Asset INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" MATCHES "Core" OR
   "${_links}" MATCHES "[Vv]ulkan|[Gg]lfw|[Gg]raphics|[Pp]latform|[Ii]ntegration")
  message(FATAL_ERROR "Terreate::Asset has an invalid link closure: ${_links}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/asset/mesh_data.hpp>\nint main() { return terreate::asset::validate({}) ? 1 : 0; }\n")
add_executable(asset_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(asset_isolation PRIVATE Terreate::Asset)
set_target_properties(asset_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _asset_isolation_result _asset_isolation_output)
  if(NOT _asset_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_asset_prefix_name} Asset consumer needed more than Core\n${_asset_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/asset-isolation-${_asset_prefix_name}-build"
    RESULT_VARIABLE _asset_isolation_build_result
    OUTPUT_VARIABLE _asset_isolation_build_output
    ERROR_VARIABLE _asset_isolation_build_error)
  if(NOT _asset_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_asset_prefix_name} Asset consumer failed to build without Vulkan or GLFW\n"
      "${_asset_isolation_build_output}\n${_asset_isolation_build_error}")
  endif()
endforeach()

# 3c. A Geometry consumer receives neither Vulkan nor GLFW nor Asset nor Graphics nor Platform: the
#     package is configured and built with both searches disabled, and Terreate::Geometry links Core
#     only (#326). An Asset-only install has no Geometry, and a Geometry request does not search for
#     any external package.
foreach(_geometry_prefix_name IN ITEMS geometry_only all_components)
  terreate_configure_consumer("geometry-isolation-${_geometry_prefix_name}"
    "${${_geometry_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS Geometry)
if(NOT TARGET Terreate::Geometry OR NOT TARGET Terreate::Core)
  message(FATAL_ERROR "a Geometry request did not import Geometry and Core")
endif()
foreach(_unexpected IN ITEMS Terreate::Asset Terreate::Rendering Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             glfw Vulkan::Vulkan draco::draco meshoptimizer::meshoptimizer)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Geometry request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::Geometry INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Core")
  message(FATAL_ERROR "Terreate::Geometry must link Core only: ${_links}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/geometry/vector.hpp>\nint main() { return terreate::geometry::length({3.0F, 4.0F, 0.0F}) == 5.0F ? 0 : 1; }\n")
add_executable(geometry_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(geometry_isolation PRIVATE Terreate::Geometry)
set_target_properties(geometry_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _geometry_isolation_result _geometry_isolation_output)
  if(NOT _geometry_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_geometry_prefix_name} Geometry consumer needed more than Core\n${_geometry_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/geometry-isolation-${_geometry_prefix_name}-build"
    RESULT_VARIABLE _geometry_isolation_build_result
    OUTPUT_VARIABLE _geometry_isolation_build_output
    ERROR_VARIABLE _geometry_isolation_build_error)
  if(NOT _geometry_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_geometry_prefix_name} Geometry consumer failed to build without Vulkan or GLFW\n"
      "${_geometry_isolation_build_output}\n${_geometry_isolation_build_error}")
  endif()
endforeach()

# 3d. A Rendering consumer receives Geometry and Core and nothing else: no Vulkan, GLFW, Asset,
#     Graphics or Platform. The package is configured and built with both searches disabled, and
#     Terreate::Rendering links Geometry and Core only. A Rendering request does not search for any
#     external package.
foreach(_rendering_prefix_name IN ITEMS rendering_only all_components)
  terreate_configure_consumer("rendering-isolation-${_rendering_prefix_name}"
    "${${_rendering_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS Rendering)
if(NOT TARGET Terreate::Rendering OR NOT TARGET Terreate::Geometry OR NOT TARGET Terreate::Core)
  message(FATAL_ERROR "a Rendering request did not import Rendering, Geometry and Core")
endif()
foreach(_unexpected IN ITEMS Terreate::Asset Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             glfw Vulkan::Vulkan draco::draco meshoptimizer::meshoptimizer)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Rendering request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::Rendering INTERFACE_LINK_LIBRARIES)
list(SORT _links)
if(NOT "${_links}" STREQUAL "Terreate::Core;Terreate::Geometry")
  message(FATAL_ERROR "Terreate::Rendering must link Geometry and Core only: ${_links}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/rendering/transform.hpp>\nint main() { const terreate::rendering::Transform t{.translation = {1.0F, 2.0F, 3.0F}}; return terreate::rendering::toMatrix(t)[12] == 1.0F ? 0 : 1; }\n")
add_executable(rendering_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(rendering_isolation PRIVATE Terreate::Rendering)
set_target_properties(rendering_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _rendering_isolation_result _rendering_isolation_output)
  if(NOT _rendering_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_rendering_prefix_name} Rendering consumer needed more than Geometry and Core\n${_rendering_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/rendering-isolation-${_rendering_prefix_name}-build"
    RESULT_VARIABLE _rendering_isolation_build_result
    OUTPUT_VARIABLE _rendering_isolation_build_output
    ERROR_VARIABLE _rendering_isolation_build_error)
  if(NOT _rendering_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_rendering_prefix_name} Rendering consumer failed to build without Vulkan or GLFW\n"
      "${_rendering_isolation_build_output}\n${_rendering_isolation_build_error}")
  endif()
endforeach()

# 3e. A Ui consumer receives Core and nothing else: no Vulkan, GLFW, Asset, Geometry, Rendering,
#     Graphics or Platform. The package is configured and built with both searches disabled, and
#     Terreate::Ui links Core only. A Ui request does not search for any external package.
foreach(_ui_prefix_name IN ITEMS ui_only all_components)
  terreate_configure_consumer("ui-isolation-${_ui_prefix_name}"
    "${${_ui_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS Ui)
if(NOT TARGET Terreate::Ui OR NOT TARGET Terreate::Core)
  message(FATAL_ERROR "a Ui request did not import Ui and Core")
endif()
foreach(_unexpected IN ITEMS Terreate::Asset Terreate::Geometry Terreate::Rendering Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             glfw Vulkan::Vulkan draco::draco meshoptimizer::meshoptimizer)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Ui request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::Ui INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Core")
  message(FATAL_ERROR "Terreate::Ui must link Core only: ${_links}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/ui/layout.hpp>\nint main() { const terreate::ui::Node n[] = {terreate::ui::makeAnchored(terreate::ui::no_parent, terreate::ui::HorizontalMode::physical, {{0, 0}, {1, 1}}, {0, 0, 0, 0})}; const auto r = terreate::ui::layout(n, {{8.0F, 4.0F}, terreate::ui::Direction::ltr, 1.0F, terreate::ui::SnapPolicy::none}, {}); return r && (*r)[0].rect.max.x == 8.0F ? 0 : 1; }\n")
add_executable(ui_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(ui_isolation PRIVATE Terreate::Ui)
set_target_properties(ui_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _ui_isolation_result _ui_isolation_output)
  if(NOT _ui_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_ui_prefix_name} Ui consumer needed more than Core\n${_ui_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/ui-isolation-${_ui_prefix_name}-build"
    RESULT_VARIABLE _ui_isolation_build_result
    OUTPUT_VARIABLE _ui_isolation_build_output
    ERROR_VARIABLE _ui_isolation_build_error)
  if(NOT _ui_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_ui_prefix_name} Ui consumer failed to build without Vulkan or GLFW\n"
      "${_ui_isolation_build_output}\n${_ui_isolation_build_error}")
  endif()
endforeach()

# 4. A Platform consumer does receive GLFW, as Terreate::Platform's link
#    dependency, from the package lookup alone (#347).
foreach(_platform_prefix_name IN ITEMS platform_only all_components)
  terreate_configure_consumer("platform-glfw-${_platform_prefix_name}"
    "${${_platform_prefix_name}_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS Platform)
if(NOT TARGET glfw)
  message(FATAL_ERROR "a Platform request did not import the glfw target")
endif()
get_target_property(_links Terreate::Platform INTERFACE_LINK_LIBRARIES)
if(NOT "glfw" IN_LIST _links)
  message(FATAL_ERROR "Terreate::Platform does not link glfw: ${_links}")
endif()
if(TARGET Terreate::Graphics)
  message(FATAL_ERROR "a Platform request imported Graphics")
endif()
]=] _platform_glfw_result _platform_glfw_output)
  if(NOT _platform_glfw_result EQUAL 0)
    message(FATAL_ERROR
      "${_platform_prefix_name} Platform consumer did not receive GLFW\n${_platform_glfw_output}")
  endif()
endforeach()

# 5. An Integration consumer receives both dependencies of the components it
#    connects: GLFW through Platform and Vulkan through Graphics, from the
#    package lookup alone (#363).
terreate_configure_consumer("integration-dependencies" "${all_components_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS IntegrationPlatformGraphics)
foreach(_needed IN ITEMS glfw Vulkan::Vulkan Terreate::Core Terreate::Platform
                         Terreate::Graphics Terreate::IntegrationPlatformGraphics)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an Integration request did not import ${_needed}")
  endif()
endforeach()
get_target_property(_links Terreate::IntegrationPlatformGraphics INTERFACE_LINK_LIBRARIES)
if(NOT "Terreate::Platform" IN_LIST _links OR NOT "Terreate::Graphics" IN_LIST _links)
  message(FATAL_ERROR "the Integration does not link Platform and Graphics: ${_links}")
endif()
]=] _integration_dependency_result _integration_dependency_output)
if(NOT _integration_dependency_result EQUAL 0)
  message(FATAL_ERROR
    "an Integration consumer did not receive its dependencies\n${_integration_dependency_output}")
endif()

# 6. The Asset-Graphics Integration (#279) receives exactly Asset and Graphics
#    (and Core and Vulkan through them) and no GLFW or Platform; the two
#    components it connects stay free of each other: a Graphics consumer gets
#    no Asset, and an Asset consumer gets no Graphics (3b above).
terreate_configure_consumer("asset-graphics-dependencies" "${all_components_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS IntegrationAssetGraphics)
foreach(_needed IN ITEMS Vulkan::Vulkan Terreate::Core Terreate::Asset
                         Terreate::Graphics Terreate::IntegrationAssetGraphics)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an Asset-Graphics request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS glfw Terreate::Platform Terreate::IntegrationPlatformGraphics)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an Asset-Graphics request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::IntegrationAssetGraphics INTERFACE_LINK_LIBRARIES)
list(SORT _links)
if(NOT "${_links}" STREQUAL "Terreate::Asset;Terreate::Graphics")
  message(FATAL_ERROR "the Integration must link exactly Asset and Graphics: ${_links}")
endif()
]=] _asset_graphics_dependency_result _asset_graphics_dependency_output)
if(NOT _asset_graphics_dependency_result EQUAL 0)
  message(FATAL_ERROR
    "an Asset-Graphics consumer did not receive exactly its dependencies\n"
    "${_asset_graphics_dependency_output}")
endif()
foreach(_graphics_prefix_name IN ITEMS graphics_only all_components)
  terreate_configure_consumer("graphics-without-asset-${_graphics_prefix_name}"
    "${${_graphics_prefix_name}_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS Graphics)
foreach(_unexpected IN ITEMS Terreate::Asset Terreate::IntegrationAssetGraphics)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Graphics request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::Graphics INTERFACE_LINK_LIBRARIES)
if("${_links}" MATCHES "[Aa]sset")
  message(FATAL_ERROR "Terreate::Graphics links Asset: ${_links}")
endif()
]=] _graphics_no_asset_result _graphics_no_asset_output)
  if(NOT _graphics_no_asset_result EQUAL 0)
    message(FATAL_ERROR
      "${_graphics_prefix_name} Graphics consumer received Asset\n${_graphics_no_asset_output}")
  endif()
endforeach()

# 6b. The Asset-Rendering Integration (#286) receives exactly Asset, Rendering, Geometry and Core: no
#     Vulkan, GLFW, Graphics or Platform. The package is configured with both searches disabled,
#     and the Integration links exactly Asset and Rendering.
terreate_configure_consumer("asset-rendering-dependencies" "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS IntegrationAssetRendering)
foreach(_needed IN ITEMS Terreate::Core Terreate::Geometry Terreate::Asset Terreate::Rendering
                         Terreate::IntegrationAssetRendering)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an Asset-Rendering request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS glfw Vulkan::Vulkan Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an Asset-Rendering request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::IntegrationAssetRendering INTERFACE_LINK_LIBRARIES)
list(SORT _links)
if(NOT "${_links}" STREQUAL "Terreate::Asset;Terreate::Rendering")
  message(FATAL_ERROR "the Integration must link exactly Asset and Rendering: ${_links}")
endif()
]=] _asset_rendering_dependency_result _asset_rendering_dependency_output)
if(NOT _asset_rendering_dependency_result EQUAL 0)
  message(FATAL_ERROR
    "an Asset-Rendering consumer did not receive exactly its dependencies\n"
    "${_asset_rendering_dependency_output}")
endif()

# 6b2. The Asset-Ui Integration (#590) receives exactly Asset, Ui and Core: no Vulkan, GLFW,
#      Geometry, Rendering, Graphics, Platform or Adapter. The package is configured with both
#      searches disabled, and the Integration links exactly Asset and Ui.
terreate_configure_consumer("asset-ui-dependencies" "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS IntegrationAssetUi)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::Ui Terreate::IntegrationAssetUi)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an Asset-Ui request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS glfw Vulkan::Vulkan Terreate::Geometry Terreate::Rendering
                             Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics
                             Terreate::IntegrationAssetRendering Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetHarfbuzz Terreate::AdapterAssetIcu
                             Terreate::AdapterAssetFreetype)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an Asset-Ui request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::IntegrationAssetUi INTERFACE_LINK_LIBRARIES)
list(SORT _links)
if(NOT "${_links}" STREQUAL "Terreate::Asset;Terreate::Ui")
  message(FATAL_ERROR "the Integration must link exactly Asset and Ui: ${_links}")
endif()
]=] _asset_ui_dependency_result _asset_ui_dependency_output)
if(NOT _asset_ui_dependency_result EQUAL 0)
  message(FATAL_ERROR
    "an Asset-Ui consumer did not receive exactly its dependencies\n"
    "${_asset_ui_dependency_output}")
endif()

# 6b3. The Platform-Ui Integration (#300) receives exactly Platform, Ui and Core: no Vulkan, Asset,
#      Geometry, Rendering, Graphics or Adapter, and it links exactly Platform and Ui.
terreate_configure_consumer("platform-ui-dependencies" "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
find_package(Terreate REQUIRED COMPONENTS IntegrationPlatformUi)
foreach(_needed IN ITEMS Terreate::Core Terreate::Platform Terreate::Ui Terreate::IntegrationPlatformUi)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a Platform-Ui request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Vulkan::Vulkan Terreate::Asset Terreate::Geometry Terreate::Rendering
                             Terreate::Graphics
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics
                             Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi
                             Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetHarfbuzz Terreate::AdapterAssetIcu
                             Terreate::AdapterAssetFreetype)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Platform-Ui request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::IntegrationPlatformUi INTERFACE_LINK_LIBRARIES)
list(SORT _links)
if(NOT "${_links}" STREQUAL "Terreate::Platform;Terreate::Ui")
  message(FATAL_ERROR "the Integration must link exactly Platform and Ui: ${_links}")
endif()
]=] _platform_ui_dependency_result _platform_ui_dependency_output)
if(NOT _platform_ui_dependency_result EQUAL 0)
  message(FATAL_ERROR
    "a Platform-Ui consumer did not receive exactly its dependencies\n"
    "${_platform_ui_dependency_output}")
endif()

# 6c. The Rendering-Graphics Integration (#287) receives exactly Rendering, Graphics, Geometry and
#     Core (and Vulkan through Graphics): no Asset and no Platform, and the Integration links
#     exactly Rendering and Graphics.
terreate_configure_consumer("rendering-graphics-dependencies" "${all_components_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS IntegrationRenderingGraphics)
foreach(_needed IN ITEMS Terreate::Core Terreate::Geometry Terreate::Rendering Terreate::Graphics
                         Terreate::IntegrationRenderingGraphics)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a Rendering-Graphics request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS glfw Terreate::Asset Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics
                             Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Rendering-Graphics request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::IntegrationRenderingGraphics INTERFACE_LINK_LIBRARIES)
list(SORT _links)
if(NOT "${_links}" STREQUAL "Terreate::Graphics;Terreate::Rendering")
  message(FATAL_ERROR "the Integration must link exactly Rendering and Graphics: ${_links}")
endif()
]=] _rendering_graphics_dependency_result _rendering_graphics_dependency_output)
if(NOT _rendering_graphics_dependency_result EQUAL 0)
  message(FATAL_ERROR
    "a Rendering-Graphics consumer did not receive exactly its dependencies\n"
    "${_rendering_graphics_dependency_output}")
endif()

# 7. The stb_image Adapter (#277) receives exactly Asset (and Core through it): no Vulkan,
#    no GLFW, no Graphics, no Platform, no Integration, and no stb (the consumer is
#    configured and built with the Vulkan and GLFW searches disabled and sees no stb
#    anywhere in the usage requirements). The reverse holds too: no other component links
#    the Adapter.
foreach(_stb_prefix_name IN ITEMS asset_only all_components)
  terreate_configure_consumer("image-stb-isolation-${_stb_prefix_name}"
    "${${_stb_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetImageStb)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetImageStb)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             glfw Vulkan::Vulkan stb)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetImageStb INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Asset")
  message(FATAL_ERROR "the Adapter must link exactly Asset: ${_links}")
endif()
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS
                           INTERFACE_LINK_LIBRARIES)
  get_target_property(_value Terreate::AdapterAssetImageStb ${_property})
  if("${_value}" MATCHES "stb_image|stb-[0-9]|STB_")
    message(FATAL_ERROR "stb_image leaked into the Adapter's ${_property}: ${_value}")
  endif()
endforeach()
foreach(_target IN ITEMS Terreate::Core Terreate::Asset)
  get_target_property(_other_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_other_links}" MATCHES "[Aa]dapter|[Ss]tb")
    message(FATAL_ERROR "${_target} links the Adapter: ${_other_links}")
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_image_stb/decoder.hpp>\nint main() { return terreate::adapter::asset_image_stb::decodeImage({}) ? 1 : 0; }\n")
add_executable(image_stb_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(image_stb_isolation PRIVATE Terreate::AdapterAssetImageStb)
set_target_properties(image_stb_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _image_stb_isolation_result _image_stb_isolation_output)
  if(NOT _image_stb_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_stb_prefix_name} Adapter consumer needed more than Asset\n${_image_stb_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/image-stb-isolation-${_stb_prefix_name}-build"
    RESULT_VARIABLE _image_stb_isolation_build_result
    OUTPUT_VARIABLE _image_stb_isolation_build_output
    ERROR_VARIABLE _image_stb_isolation_build_error)
  if(NOT _image_stb_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_stb_prefix_name} Adapter consumer failed to build without Vulkan, GLFW or stb\n"
      "${_image_stb_isolation_build_output}\n${_image_stb_isolation_build_error}")
  endif()
endforeach()

# 8. The cgltf Adapter (#278) receives exactly Asset (and Core through it): no Vulkan, no GLFW,
#    no Graphics, no Platform, no Integration, no cgltf, and not the stb_image Adapter (the
#    glTF Adapter takes an application-provided image decoder). The Adapters do not link each
#    other.
foreach(_gltf_prefix_name IN ITEMS asset_only all_components)
  terreate_configure_consumer("gltf-cgltf-isolation-${_gltf_prefix_name}"
    "${${_gltf_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetGltfCgltf)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetGltfCgltf)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb glfw Vulkan::Vulkan stb cgltf)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetGltfCgltf INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Asset")
  message(FATAL_ERROR "the Adapter must link exactly Asset: ${_links}")
endif()
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS
                           INTERFACE_LINK_LIBRARIES)
  get_target_property(_value Terreate::AdapterAssetGltfCgltf ${_property})
  if("${_value}" MATCHES "cgltf\\.h|CGLTF_|stb_image|STB_|AdapterAssetImageStb")
    message(FATAL_ERROR "cgltf leaked into the Adapter's ${_property}: ${_value}")
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>\nint main() { return terreate::adapter::asset_gltf_cgltf::decodeGltf({}) ? 1 : 0; }\n")
add_executable(gltf_cgltf_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(gltf_cgltf_isolation PRIVATE Terreate::AdapterAssetGltfCgltf)
set_target_properties(gltf_cgltf_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _gltf_isolation_result _gltf_isolation_output)
  if(NOT _gltf_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_gltf_prefix_name} Adapter consumer needed more than Asset\n${_gltf_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/gltf-cgltf-isolation-${_gltf_prefix_name}-build"
    RESULT_VARIABLE _gltf_isolation_build_result
    OUTPUT_VARIABLE _gltf_isolation_build_output
    ERROR_VARIABLE _gltf_isolation_build_error)
  if(NOT _gltf_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_gltf_prefix_name} Adapter consumer failed to build without Vulkan, GLFW, cgltf or stb\n"
      "${_gltf_isolation_build_output}\n${_gltf_isolation_build_error}")
  endif()
endforeach()
# 9. The Draco Adapter (#475) receives Asset (and Core through it) and Draco, which the package
#    finds for this request only: no Vulkan, no GLFW, no Graphics, no Platform, no Integration, no
#    other Adapter, and no Draco include directory in its usage requirements (the headers are
#    private). Requests for any other component never search for Draco.
foreach(_draco_isolation_prefix_name IN ITEMS asset_only all_components)
  terreate_configure_consumer("draco-isolation-${_draco_isolation_prefix_name}"
    "${${_draco_isolation_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetDraco)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetDraco)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a Draco Adapter request did not import ${_needed}")
  endif()
endforeach()
if(NOT TARGET draco::draco AND NOT TARGET draco::draco_static)
  message(FATAL_ERROR "a Draco Adapter request did not find Draco")
endif()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Draco Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetDraco INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" MATCHES "^Terreate::Asset;\\$<LINK_ONLY:draco::draco(_static)?>$")
  message(FATAL_ERROR "the Draco Adapter must link Asset and a link-only Draco: ${_links}")
endif()
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterAssetDraco ${_property})
  if("${_value}" MATCHES "draco::|draco_static|libdraco|/draco/|draco_types")
    message(FATAL_ERROR "Draco leaked into the Adapter's ${_property}: ${_value}")
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_draco/decoder.hpp>\nint main() { return terreate::adapter::asset_draco::decodeDracoMesh({}) ? 1 : 0; }\n")
add_executable(draco_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(draco_isolation PRIVATE Terreate::AdapterAssetDraco)
set_target_properties(draco_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _draco_isolation_result _draco_isolation_output)
  if(NOT _draco_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_draco_isolation_prefix_name} Draco Adapter consumer needed more than Asset and Draco\n"
      "${_draco_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/draco-isolation-${_draco_isolation_prefix_name}-build"
    RESULT_VARIABLE _draco_isolation_build_result
    OUTPUT_VARIABLE _draco_isolation_build_output
    ERROR_VARIABLE _draco_isolation_build_error)
  if(NOT _draco_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_draco_isolation_prefix_name} Draco Adapter consumer failed to build\n"
      "${_draco_isolation_build_output}\n${_draco_isolation_build_error}")
  endif()
endforeach()
# A request for every component except the Draco Adapter never searches for Draco.
terreate_configure_consumer(no-draco-without-the-adapter "${all_components_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf)
if(TARGET draco::draco OR TARGET draco::draco_static OR TARGET Terreate::AdapterAssetDraco)
  message(FATAL_ERROR "a request without the Draco Adapter reached Draco")
endif()
]=] _no_draco_result _no_draco_output)
if(NOT _no_draco_result EQUAL 0)
  message(FATAL_ERROR "a request without the Draco Adapter reached Draco\n${_no_draco_output}")
endif()
# The optional request: with Draco unfindable, an optional Draco Adapter leaves Core usable.
terreate_configure_consumer(draco-optional "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_draco TRUE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetDraco)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetDraco_FOUND OR TARGET Terreate::AdapterAssetDraco)
  message(FATAL_ERROR "an optional Draco Adapter without Draco changed Core resolution")
endif()
]=] _draco_optional_result _draco_optional_output)
if(NOT _draco_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional Draco Adapter without Draco failed configuration\n${_draco_optional_output}")
endif()
# The required request names Draco in the failure.
terreate_configure_consumer(draco-required-missing "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_draco TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetDraco)
]=] _draco_required_result _draco_required_output)
if(_draco_required_result EQUAL 0)
  message(FATAL_ERROR "a required Draco Adapter without Draco unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _draco_required_flat "${_draco_required_output}")
if(NOT _draco_required_flat MATCHES "[Dd]raco")
  message(FATAL_ERROR
    "the failure of a required Draco Adapter does not name Draco\n${_draco_required_output}")
endif()

# The installed config also rejects a Draco that is too old (an unbounded orientation count in
# older versions): a tiny fake Draco package with version 1.5.7 stands in for it. A required
# request fails naming the found version and the minimum; an optional one leaves Core usable.
set(_draco_old_dir "${_terreate_package_root}/fake-draco-1.5.7")
file(MAKE_DIRECTORY "${_draco_old_dir}")
file(WRITE "${_draco_old_dir}/draco-config.cmake"
  "if(NOT TARGET draco::draco_static)\n  add_library(draco::draco_static INTERFACE IMPORTED)\nendif()\nif(NOT TARGET draco::draco)\n  add_library(draco::draco INTERFACE IMPORTED)\nendif()\n")
file(WRITE "${_draco_old_dir}/draco-config-version.cmake"
  "set(PACKAGE_VERSION \"1.5.7\")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
terreate_configure_consumer(draco-old-required "${all_components_PREFIX}" "
set(draco_DIR \"${_draco_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetDraco)
" _draco_old_required_result _draco_old_required_output)
if(_draco_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required Draco Adapter with Draco 1.5.7 unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _draco_old_required_flat "${_draco_old_required_output}")
if(NOT _draco_old_required_flat MATCHES
   "requires Draco >= 1\\.5\\.8 \\(found Draco 1\\.5\\.7\\).*unbounded orientation count")
  message(FATAL_ERROR
    "the failure with Draco 1.5.7 does not name the version and the minimum\n${_draco_old_required_output}")
endif()
terreate_configure_consumer(draco-old-optional "${all_components_PREFIX}" "
set(draco_DIR \"${_draco_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetDraco)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetDraco_FOUND OR TARGET Terreate::AdapterAssetDraco)
  message(FATAL_ERROR \"an optional Draco Adapter with Draco 1.5.7 was accepted\")
endif()
" _draco_old_optional_result _draco_old_optional_output)
if(NOT _draco_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional Draco Adapter with Draco 1.5.7 failed configuration\n${_draco_old_optional_output}")
endif()

# 10. The meshoptimizer Adapter (#476) receives Asset (and Core through it) and meshoptimizer,
#     which the package finds for this request only: no Vulkan, no GLFW, no Graphics, no
#     Platform, no Integration, no other Adapter (the Draco Adapter included), and no
#     meshoptimizer include directory in its usage requirements (the header is private).
foreach(_meshopt_isolation_prefix_name IN ITEMS asset_only all_components)
  terreate_configure_consumer("meshopt-isolation-${_meshopt_isolation_prefix_name}"
    "${${_meshopt_isolation_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetMeshopt)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetMeshopt)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a meshoptimizer Adapter request did not import ${_needed}")
  endif()
endforeach()
if(NOT TARGET meshoptimizer::meshoptimizer)
  message(FATAL_ERROR "a meshoptimizer Adapter request did not find meshoptimizer")
endif()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco draco::draco draco::draco_static
                             glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a meshoptimizer Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetMeshopt INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" MATCHES "^Terreate::Asset;\\$<LINK_ONLY:meshoptimizer::meshoptimizer>$")
  message(FATAL_ERROR
    "the meshoptimizer Adapter must link Asset and a link-only meshoptimizer: ${_links}")
endif()
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterAssetMeshopt ${_property})
  if("${_value}" MATCHES "meshoptimizer|MESHOPTIMIZER")
    message(FATAL_ERROR "meshoptimizer leaked into the Adapter's ${_property}: ${_value}")
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_meshopt/decoder.hpp>\nint main() { return terreate::adapter::asset_meshopt::decodeMeshoptBuffer({}) ? 1 : 0; }\n")
add_executable(meshopt_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(meshopt_isolation PRIVATE Terreate::AdapterAssetMeshopt)
set_target_properties(meshopt_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _meshopt_isolation_result _meshopt_isolation_output)
  if(NOT _meshopt_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_meshopt_isolation_prefix_name} meshoptimizer Adapter consumer needed more than Asset and meshoptimizer\n"
      "${_meshopt_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/meshopt-isolation-${_meshopt_isolation_prefix_name}-build"
    RESULT_VARIABLE _meshopt_isolation_build_result
    OUTPUT_VARIABLE _meshopt_isolation_build_output
    ERROR_VARIABLE _meshopt_isolation_build_error)
  if(NOT _meshopt_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_meshopt_isolation_prefix_name} meshoptimizer Adapter consumer failed to build\n"
      "${_meshopt_isolation_build_output}\n${_meshopt_isolation_build_error}")
  endif()
endforeach()
# A request for every component except the meshoptimizer Adapter never searches for meshoptimizer.
terreate_configure_consumer(no-meshopt-without-the-adapter "${all_components_PREFIX}" [=[
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco)
if(TARGET meshoptimizer::meshoptimizer OR TARGET Terreate::AdapterAssetMeshopt)
  message(FATAL_ERROR "a request without the meshoptimizer Adapter reached meshoptimizer")
endif()
]=] _no_meshopt_result _no_meshopt_output)
if(NOT _no_meshopt_result EQUAL 0)
  message(FATAL_ERROR
    "a request without the meshoptimizer Adapter reached meshoptimizer\n${_no_meshopt_output}")
endif()
# The optional request: with meshoptimizer unfindable, an optional meshoptimizer Adapter leaves
# Core usable.
terreate_configure_consumer(meshopt-optional "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_meshoptimizer TRUE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetMeshopt)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetMeshopt_FOUND OR TARGET Terreate::AdapterAssetMeshopt)
  message(FATAL_ERROR "an optional meshoptimizer Adapter without meshoptimizer changed Core resolution")
endif()
]=] _meshopt_optional_result _meshopt_optional_output)
if(NOT _meshopt_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional meshoptimizer Adapter without meshoptimizer failed configuration\n${_meshopt_optional_output}")
endif()
# The required request names meshoptimizer in the failure.
terreate_configure_consumer(meshopt-required-missing "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_meshoptimizer TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetMeshopt)
]=] _meshopt_required_result _meshopt_required_output)
if(_meshopt_required_result EQUAL 0)
  message(FATAL_ERROR "a required meshoptimizer Adapter without meshoptimizer unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _meshopt_required_flat "${_meshopt_required_output}")
if(NOT _meshopt_required_flat MATCHES "meshoptimizer")
  message(FATAL_ERROR
    "the failure of a required meshoptimizer Adapter does not name meshoptimizer\n${_meshopt_required_output}")
endif()

# The installed config also rejects a meshoptimizer that is too old: a tiny fake package with
# version 1.1 stands in for it. A required request fails naming the found version and the minimum;
# an optional one leaves Core usable.
set(_meshopt_old_dir "${_terreate_package_root}/fake-meshopt-1.1")
file(MAKE_DIRECTORY "${_meshopt_old_dir}")
file(WRITE "${_meshopt_old_dir}/meshoptimizerConfig.cmake"
  "if(NOT TARGET meshoptimizer::meshoptimizer)\n  add_library(meshoptimizer::meshoptimizer INTERFACE IMPORTED)\nendif()\n")
file(WRITE "${_meshopt_old_dir}/meshoptimizerConfigVersion.cmake"
  "set(PACKAGE_VERSION \"1.1\")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
terreate_configure_consumer(meshopt-old-required "${all_components_PREFIX}" "
set(meshoptimizer_DIR \"${_meshopt_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetMeshopt)
" _meshopt_old_required_result _meshopt_old_required_output)
if(_meshopt_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required meshoptimizer Adapter with meshoptimizer 1.1 unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _meshopt_old_required_flat "${_meshopt_old_required_output}")
if(NOT _meshopt_old_required_flat MATCHES
   "requires meshoptimizer >= 1\\.2 \\(found meshoptimizer 1\\.1\\).*older versions are not supported")
  message(FATAL_ERROR
    "the failure with meshoptimizer 1.1 does not name the version and the minimum\n${_meshopt_old_required_output}")
endif()
terreate_configure_consumer(meshopt-old-optional "${all_components_PREFIX}" "
set(meshoptimizer_DIR \"${_meshopt_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetMeshopt)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetMeshopt_FOUND OR TARGET Terreate::AdapterAssetMeshopt)
  message(FATAL_ERROR \"an optional meshoptimizer Adapter with meshoptimizer 1.1 was accepted\")
endif()
" _meshopt_old_optional_result _meshopt_old_optional_output)
if(NOT _meshopt_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional meshoptimizer Adapter with meshoptimizer 1.1 failed configuration\n${_meshopt_old_optional_output}")
endif()

# 11. The Basis Universal Adapter (#325) receives Asset (and Core through it) and nothing else: the
#     transcoder is compiled into its archive, so the package searches for no library for it
#     (BASISU_DIR is not even set here), imports no Vulkan, no GLFW, no Graphics, no Platform, no
#     Integration, no other Adapter, and no Basis Universal include directory is in its usage
#     requirements.
foreach(_basisu_isolation_prefix_name IN ITEMS asset_only all_components)
  terreate_configure_consumer("basisu-isolation-${_basisu_isolation_prefix_name}"
    "${${_basisu_isolation_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetBasisu)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetBasisu)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a Basis Universal Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                             draco::draco draco::draco_static meshoptimizer::meshoptimizer
                             glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a Basis Universal Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetBasisu INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Asset")
  message(FATAL_ERROR "the Basis Universal Adapter must link exactly Asset: ${_links}")
endif()
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterAssetBasisu ${_property})
  if("${_value}" MATCHES "basis_universal|basisu_transcoder|zstd|BASISD")
    message(FATAL_ERROR "Basis Universal leaked into the Adapter's ${_property}: ${_value}")
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_basisu/transcoder.hpp>\nint main() { return terreate::adapter::asset_basisu::transcodeKtx2({}, {}) ? 1 : 0; }\n")
add_executable(basisu_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(basisu_isolation PRIVATE Terreate::AdapterAssetBasisu)
set_target_properties(basisu_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _basisu_isolation_result _basisu_isolation_output)
  if(NOT _basisu_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_basisu_isolation_prefix_name} Basis Universal Adapter consumer needed more than Asset\n"
      "${_basisu_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/basisu-isolation-${_basisu_isolation_prefix_name}-build"
    RESULT_VARIABLE _basisu_isolation_build_result
    OUTPUT_VARIABLE _basisu_isolation_build_output
    ERROR_VARIABLE _basisu_isolation_build_error)
  if(NOT _basisu_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_basisu_isolation_prefix_name} Basis Universal Adapter consumer failed to build\n"
      "${_basisu_isolation_build_output}\n${_basisu_isolation_build_error}")
  endif()
endforeach()

# 12. The SPIR-V reflection Adapter (#262) receives Graphics (and Core through it) and SPIRV-Tools,
#     which the package finds for this request only: no GLFW, no Asset, no Platform, no Integration,
#     no other Adapter, and no SPIRV-Reflect or SPIRV-Tools include directory, definition or option
#     in its usage requirements. Vulkan is found (Graphics needs it).
foreach(_spirv_reflect_isolation_prefix_name IN ITEMS graphics_only all_components)
  terreate_configure_consumer("spirv-reflect-isolation-${_spirv_reflect_isolation_prefix_name}"
    "${${_spirv_reflect_isolation_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsSpirvReflect)
foreach(_needed IN ITEMS Terreate::Core Terreate::Graphics Terreate::AdapterGraphicsSpirvReflect)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a SPIR-V reflection Adapter request did not import ${_needed}")
  endif()
endforeach()
if(NOT TARGET SPIRV-Tools-static)
  message(FATAL_ERROR "a SPIR-V reflection Adapter request did not find SPIRV-Tools")
endif()
foreach(_unexpected IN ITEMS Terreate::Asset Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                             Terreate::AdapterAssetBasisu
                             draco::draco draco::draco_static meshoptimizer::meshoptimizer
                             glfw)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a SPIR-V reflection Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterGraphicsSpirvReflect INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" MATCHES "^Terreate::Graphics;\\$<LINK_ONLY:SPIRV-Tools(-static)?>$")
  message(FATAL_ERROR
    "the SPIR-V reflection Adapter must link Graphics and a link-only SPIRV-Tools: ${_links}")
endif()
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterGraphicsSpirvReflect ${_property})
  if("${_value}" MATCHES "spirv_reflect\\.[ch]|SPIRV-Reflect|SPIRV_REFLECT|SPV_REFLECT|SPIRV-Tools|spirv-tools|spirv_tools|SPIRV_TOOLS")
    message(FATAL_ERROR
      "SPIRV-Reflect or SPIRV-Tools leaked into the Adapter's ${_property}: ${_value}")
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/graphics_spirv_reflect/reflect.hpp>\nint main() { return terreate::adapter::graphics_spirv_reflect::reflectSpirv(std::span<const std::uint32_t>{}) ? 1 : 0; }\n")
add_executable(spirv_reflect_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(spirv_reflect_isolation PRIVATE Terreate::AdapterGraphicsSpirvReflect)
set_target_properties(spirv_reflect_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _spirv_reflect_isolation_result _spirv_reflect_isolation_output)
  if(NOT _spirv_reflect_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_spirv_reflect_isolation_prefix_name} SPIR-V reflection Adapter consumer needed more than Graphics and SPIRV-Tools\n"
      "${_spirv_reflect_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/spirv-reflect-isolation-${_spirv_reflect_isolation_prefix_name}-build"
    RESULT_VARIABLE _spirv_reflect_isolation_build_result
    OUTPUT_VARIABLE _spirv_reflect_isolation_build_output
    ERROR_VARIABLE _spirv_reflect_isolation_build_error)
  if(NOT _spirv_reflect_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_spirv_reflect_isolation_prefix_name} SPIR-V reflection Adapter consumer failed to build\n"
      "${_spirv_reflect_isolation_build_output}\n${_spirv_reflect_isolation_build_error}")
  endif()
endforeach()
# A request for every component except the SPIR-V reflection Adapter never searches for SPIRV-Tools.
terreate_configure_consumer(no-spirv-tools-without-the-adapter "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_SPIRV-Tools TRUE)
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu)
if(TARGET SPIRV-Tools-static OR TARGET SPIRV-Tools OR TARGET Terreate::AdapterGraphicsSpirvReflect)
  message(FATAL_ERROR "a request without the SPIR-V reflection Adapter reached SPIRV-Tools")
endif()
]=] _no_spirv_tools_result _no_spirv_tools_output)
if(NOT _no_spirv_tools_result EQUAL 0)
  message(FATAL_ERROR
    "a request without the SPIR-V reflection Adapter reached SPIRV-Tools\n${_no_spirv_tools_output}")
endif()
# The optional request: with SPIRV-Tools unfindable, an optional SPIR-V reflection Adapter leaves
# Core usable.
terreate_configure_consumer(spirv-tools-optional "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_SPIRV-Tools TRUE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterGraphicsSpirvReflect)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterGraphicsSpirvReflect_FOUND OR TARGET Terreate::AdapterGraphicsSpirvReflect)
  message(FATAL_ERROR "an optional SPIR-V reflection Adapter without SPIRV-Tools changed Core resolution")
endif()
]=] _spirv_tools_optional_result _spirv_tools_optional_output)
if(NOT _spirv_tools_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional SPIR-V reflection Adapter without SPIRV-Tools failed configuration\n${_spirv_tools_optional_output}")
endif()
# The required request names SPIRV-Tools in the failure.
terreate_configure_consumer(spirv-tools-required-missing "${all_components_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_SPIRV-Tools TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsSpirvReflect)
]=] _spirv_tools_required_result _spirv_tools_required_output)
if(_spirv_tools_required_result EQUAL 0)
  message(FATAL_ERROR "a required SPIR-V reflection Adapter without SPIRV-Tools unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _spirv_tools_required_flat "${_spirv_tools_required_output}")
if(NOT _spirv_tools_required_flat MATCHES "SPIRV-Tools")
  message(FATAL_ERROR
    "the failure of a required SPIR-V reflection Adapter does not name SPIRV-Tools\n${_spirv_tools_required_output}")
endif()

# The installed config also rejects a SPIRV-Tools whose libspirv.h lacks the SPIR-V 1.6 validation API
# (SPIRV-Tools has no version): a tiny fake package stands in for it. A required request fails naming
# what is required; an optional one leaves Core usable.
set(_spirv_tools_old_dir "${_terreate_package_root}/fake-spirv-tools-old")
file(MAKE_DIRECTORY "${_spirv_tools_old_dir}/include/spirv-tools")
file(WRITE "${_spirv_tools_old_dir}/include/spirv-tools/libspirv.h" "/* fake: no validation API */\n")
file(WRITE "${_spirv_tools_old_dir}/SPIRV-ToolsConfig.cmake"
  "if(NOT TARGET SPIRV-Tools-static)\n"
  "  add_library(SPIRV-Tools-static INTERFACE IMPORTED)\n"
  "  set_target_properties(SPIRV-Tools-static PROPERTIES\n"
  "    INTERFACE_INCLUDE_DIRECTORIES \"${_spirv_tools_old_dir}/include\")\n"
  "endif()\n")
terreate_configure_consumer(spirv-tools-old-required "${all_components_PREFIX}" "
set(SPIRV-Tools_DIR \"${_spirv_tools_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsSpirvReflect)
" _spirv_tools_old_required_result _spirv_tools_old_required_output)
if(_spirv_tools_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required SPIR-V reflection Adapter with an old SPIRV-Tools unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _spirv_tools_old_required_flat "${_spirv_tools_old_required_output}")
if(NOT _spirv_tools_old_required_flat MATCHES
   "requires a SPIRV-Tools that declares SPIR-V 1\\.6 validation .*older versions are not supported")
  message(FATAL_ERROR
    "the failure with an old SPIRV-Tools does not name what is required\n${_spirv_tools_old_required_output}")
endif()
terreate_configure_consumer(spirv-tools-old-optional "${all_components_PREFIX}" "
set(SPIRV-Tools_DIR \"${_spirv_tools_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterGraphicsSpirvReflect)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterGraphicsSpirvReflect_FOUND OR TARGET Terreate::AdapterGraphicsSpirvReflect)
  message(FATAL_ERROR \"an optional SPIR-V reflection Adapter with an old SPIRV-Tools was accepted\")
endif()
" _spirv_tools_old_optional_result _spirv_tools_old_optional_output)
if(NOT _spirv_tools_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional SPIR-V reflection Adapter with an old SPIRV-Tools failed configuration\n${_spirv_tools_old_optional_output}")
endif()

# 13. The shaderc Adapter (#521) receives Graphics (and Core through it) and shaderc, which the package
#     finds for this request only: no GLFW, no Asset, no Platform, no Integration, no other Adapter, no
#     shaderc include directory, definition or option in its usage requirements. Vulkan is found
#     (Graphics needs it).
foreach(_shaderc_isolation_prefix_name IN ITEMS graphics_only all_components)
  terreate_configure_consumer("shaderc-isolation-${_shaderc_isolation_prefix_name}"
    "${${_shaderc_isolation_prefix_name}_PREFIX}" [=[
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsShaderc)
foreach(_needed IN ITEMS Terreate::Core Terreate::Graphics Terreate::AdapterGraphicsShaderc
                         terreate_shaderc_backend)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a shaderc Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Asset Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                             Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                             SPIRV-Tools-static draco::draco draco::draco_static
                             meshoptimizer::meshoptimizer glfw)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a shaderc Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterGraphicsShaderc INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Graphics;$<LINK_ONLY:terreate_shaderc_backend>")
  message(FATAL_ERROR "the shaderc Adapter must link Graphics and a link-only shaderc: ${_links}")
endif()
get_target_property(_backend_includes terreate_shaderc_backend INTERFACE_INCLUDE_DIRECTORIES)
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterGraphicsShaderc ${_property})
  if(_value AND NOT _value MATCHES "NOTFOUND")
    foreach(_backend_include IN LISTS _backend_includes)
      string(FIND "${_value}" "${_backend_include}" _position)
      if(NOT _position EQUAL -1)
        message(FATAL_ERROR "shaderc leaked into the Adapter's ${_property}: ${_value}")
      endif()
    endforeach()
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/graphics_shaderc/compiler.hpp>\nint main() { terreate::adapter::graphics_shaderc::ShadercCompiler compiler; return compiler.valid() ? 0 : 1; }\n")
add_executable(shaderc_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(shaderc_isolation PRIVATE Terreate::AdapterGraphicsShaderc)
set_target_properties(shaderc_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _shaderc_isolation_result _shaderc_isolation_output)
  if(NOT _shaderc_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_shaderc_isolation_prefix_name} shaderc Adapter consumer needed more than Graphics and shaderc\n"
      "${_shaderc_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/shaderc-isolation-${_shaderc_isolation_prefix_name}-build"
    RESULT_VARIABLE _shaderc_isolation_build_result
    OUTPUT_VARIABLE _shaderc_isolation_build_output
    ERROR_VARIABLE _shaderc_isolation_build_error)
  if(NOT _shaderc_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_shaderc_isolation_prefix_name} shaderc Adapter consumer failed to build\n"
      "${_shaderc_isolation_build_output}\n${_shaderc_isolation_build_error}")
  endif()
endforeach()
# A request for every component except the shaderc Adapter never searches for shaderc.
terreate_configure_consumer(no-shaderc-without-the-adapter "${all_components_PREFIX}" [=[
set(TERREATE_SHADERC_DIR "${TERREATE_TEST_PREFIX}/no-such-shaderc" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu
                                          AdapterGraphicsSpirvReflect)
if(TARGET terreate_shaderc_backend OR TARGET Terreate::AdapterGraphicsShaderc)
  message(FATAL_ERROR "a request without the shaderc Adapter reached shaderc")
endif()
]=] _no_shaderc_result _no_shaderc_output)
if(NOT _no_shaderc_result EQUAL 0)
  message(FATAL_ERROR
    "a request without the shaderc Adapter reached shaderc\n${_no_shaderc_output}")
endif()
# With shaderc unfindable (no root named, nothing in the standard places) an optional shaderc Adapter
# leaves Core usable, and a required one names shaderc in the failure.
terreate_configure_consumer(shaderc-optional "${all_components_PREFIX}" [=[
set(TERREATE_SHADERC_DIR "${TERREATE_TEST_PREFIX}/no-such-shaderc" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterGraphicsShaderc)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterGraphicsShaderc_FOUND OR TARGET Terreate::AdapterGraphicsShaderc)
  message(FATAL_ERROR "an optional shaderc Adapter without shaderc changed Core resolution")
endif()
]=] _shaderc_optional_result _shaderc_optional_output)
if(NOT _shaderc_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional shaderc Adapter without shaderc failed configuration\n${_shaderc_optional_output}")
endif()
terreate_configure_consumer(shaderc-required-missing "${all_components_PREFIX}" [=[
set(TERREATE_SHADERC_DIR "${TERREATE_TEST_PREFIX}/no-such-shaderc" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsShaderc)
]=] _shaderc_required_result _shaderc_required_output)
if(_shaderc_required_result EQUAL 0)
  message(FATAL_ERROR "a required shaderc Adapter without shaderc unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _shaderc_required_flat "${_shaderc_required_output}")
if(NOT _shaderc_required_flat MATCHES "shaderc .*was not found")
  message(FATAL_ERROR
    "the failure of a required shaderc Adapter does not name shaderc\n${_shaderc_required_output}")
endif()

# The installed config also rejects a shaderc whose headers lack the API the Adapter uses (shaderc has
# no usable version): a tiny fake installation stands in for it. A required request fails naming what
# is required; an optional one leaves Core usable.
set(_shaderc_old_dir "${_terreate_package_root}/fake-shaderc-old")
file(MAKE_DIRECTORY "${_shaderc_old_dir}/include/shaderc" "${_shaderc_old_dir}/lib")
file(WRITE "${_shaderc_old_dir}/include/shaderc/shaderc.hpp" "// fake: no includer, no Vulkan 1.4\n")
file(WRITE "${_shaderc_old_dir}/include/shaderc/shaderc.h" "// fake\n")
file(WRITE "${_shaderc_old_dir}/include/shaderc/env.h" "// fake\n")
file(WRITE "${_shaderc_old_dir}/lib/libshaderc_shared.so" "fake\n")
terreate_configure_consumer(shaderc-old-required "${all_components_PREFIX}" "
set(TERREATE_SHADERC_DIR \"${_shaderc_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterGraphicsShaderc)
" _shaderc_old_required_result _shaderc_old_required_output)
if(_shaderc_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required shaderc Adapter with an old shaderc unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _shaderc_old_required_flat "${_shaderc_old_required_output}")
if(NOT _shaderc_old_required_flat MATCHES
   "requires shaderc 2025\\.2 or newer .*older releases are not supported")
  message(FATAL_ERROR
    "the failure with an old shaderc does not name what is required\n${_shaderc_old_required_output}")
endif()
terreate_configure_consumer(shaderc-old-optional "${all_components_PREFIX}" "
set(TERREATE_SHADERC_DIR \"${_shaderc_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterGraphicsShaderc)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterGraphicsShaderc_FOUND OR TARGET Terreate::AdapterGraphicsShaderc)
  message(FATAL_ERROR \"an optional shaderc Adapter with an old shaderc was accepted\")
endif()
" _shaderc_old_optional_result _shaderc_old_optional_output)
if(NOT _shaderc_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional shaderc Adapter with an old shaderc failed configuration\n${_shaderc_old_optional_output}")
endif()

# 14. The FreeType Adapter (#527) receives Asset (and Core through it) and FreeType, which the package
#     finds for this request only: no Vulkan, no GLFW, no Graphics, no Platform, no Integration, no
#     other Adapter, and no FreeType include directory, definition or option in its usage requirements.
#     The consumer finds FreeType in three ways: the root the build named (the cache variable
#     TERREATE_FREETYPE_DIR, when the test was given one or the environment names one), the environment
#     variable only (as the devShell sets it), and the standard search alone (no root named at all,
#     the root on CMAKE_PREFIX_PATH instead, like Debian's libfreetype-dev).
set(_freetype_named_root "")
if(DEFINED ENV{FREETYPE_DIR} AND NOT "$ENV{FREETYPE_DIR}" STREQUAL "")
  set(_freetype_named_root "$ENV{FREETYPE_DIR}")
endif()
set(_freetype_isolation_body [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetFreetype)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetFreetype
                         terreate_freetype_backend)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a FreeType Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                             Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                             Terreate::AdapterAssetHarfbuzz terreate_harfbuzz_backend
                             Terreate::AdapterGraphicsShaderc terreate_shaderc_backend
                             SPIRV-Tools-static draco::draco draco::draco_static
                             meshoptimizer::meshoptimizer glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a FreeType Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetFreetype INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Asset;$<LINK_ONLY:terreate_freetype_backend>")
  message(FATAL_ERROR "the FreeType Adapter must link Asset and a link-only FreeType: ${_links}")
endif()
get_target_property(_backend_includes terreate_freetype_backend INTERFACE_INCLUDE_DIRECTORIES)
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterAssetFreetype ${_property})
  if(_value AND NOT _value MATCHES "NOTFOUND")
    foreach(_backend_include IN LISTS _backend_includes)
      string(FIND "${_value}" "${_backend_include}" _position)
      if(NOT _position EQUAL -1)
        message(FATAL_ERROR "FreeType leaked into the Adapter's ${_property}: ${_value}")
      endif()
    endforeach()
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_freetype/rasterizer.hpp>\nint main() { terreate::asset::FontSource source; return terreate::adapter::asset_freetype::FontRasterizer::open(source, {}) ? 1 : 0; }\n")
add_executable(freetype_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(freetype_isolation PRIVATE Terreate::AdapterAssetFreetype)
set_target_properties(freetype_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=])
set(_freetype_isolation_cases)
foreach(_freetype_isolation_prefix_name IN ITEMS asset_only all_components)
  # Whatever the environment gives (the devShell's FREETYPE_DIR, or nothing and a standard install).
  list(APPEND _freetype_isolation_cases "${_freetype_isolation_prefix_name}|environment|")
  if(NOT "${_freetype_named_root}" STREQUAL "")
    # The cache variable names the root (it beats the environment variable).
    list(APPEND _freetype_isolation_cases
      "${_freetype_isolation_prefix_name}|named|set(TERREATE_FREETYPE_DIR \"${_freetype_named_root}\" CACHE PATH \"\" FORCE)\n")
    # No root named at all: the standard search, which finds the same installation through the prefix
    # path. (The environment variable is removed for this configure only.)
    list(APPEND _freetype_isolation_cases
      "${_freetype_isolation_prefix_name}|search|list(APPEND CMAKE_PREFIX_PATH \"${_freetype_named_root}\")\n")
  endif()
endforeach()
foreach(_freetype_isolation_case IN LISTS _freetype_isolation_cases)
  string(REPLACE "|" ";" _freetype_isolation_fields "${_freetype_isolation_case}")
  list(GET _freetype_isolation_fields 0 _freetype_isolation_prefix_name)
  list(GET _freetype_isolation_fields 1 _freetype_isolation_mode)
  string(REGEX REPLACE "^[^|]*\\|[^|]*\\|" "" _freetype_isolation_prelude "${_freetype_isolation_case}")
  if(_freetype_isolation_mode STREQUAL "search")
    unset(ENV{FREETYPE_DIR})
  endif()
  terreate_configure_consumer("freetype-isolation-${_freetype_isolation_prefix_name}-${_freetype_isolation_mode}"
    "${${_freetype_isolation_prefix_name}_PREFIX}"
    "${_freetype_isolation_prelude}${_freetype_isolation_body}"
    _freetype_isolation_result _freetype_isolation_output)
  if(_freetype_isolation_mode STREQUAL "search")
    set(ENV{FREETYPE_DIR} "${_freetype_named_root}")
  endif()
  if(NOT _freetype_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_freetype_isolation_prefix_name} (${_freetype_isolation_mode}) FreeType Adapter consumer needed more than Asset and FreeType\n"
      "${_freetype_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/freetype-isolation-${_freetype_isolation_prefix_name}-${_freetype_isolation_mode}-build"
    RESULT_VARIABLE _freetype_isolation_build_result
    OUTPUT_VARIABLE _freetype_isolation_build_output
    ERROR_VARIABLE _freetype_isolation_build_error)
  if(NOT _freetype_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_freetype_isolation_prefix_name} (${_freetype_isolation_mode}) FreeType Adapter consumer failed to build\n"
      "${_freetype_isolation_build_output}\n${_freetype_isolation_build_error}")
  endif()
endforeach()
# An Asset-only request works without FreeType: the package never searches for it, so a root that holds
# nothing is harmless, and neither the FreeType target nor the Adapter appears. The same request with
# FreeType hidden from the environment finds the same.
foreach(_freetype_hidden IN ITEMS visible hidden)
  if(_freetype_hidden STREQUAL "hidden")
    unset(ENV{FREETYPE_DIR})
  endif()
  terreate_configure_consumer(no-freetype-without-the-adapter-${_freetype_hidden}
    "${asset_only_PREFIX}" [=[
set(TERREATE_FREETYPE_DIR "${TERREATE_TEST_PREFIX}/no-such-freetype" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset)
if(NOT TARGET Terreate::Asset OR TARGET terreate_freetype_backend OR
   TARGET Terreate::AdapterAssetFreetype)
  message(FATAL_ERROR "an Asset request reached FreeType")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp" "int main() { return 0; }\n")
add_executable(asset_only_consumer "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(asset_only_consumer PRIVATE Terreate::Asset)
set_target_properties(asset_only_consumer PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _no_freetype_result _no_freetype_output)
  if(_freetype_hidden STREQUAL "hidden" AND NOT "${_freetype_named_root}" STREQUAL "")
    set(ENV{FREETYPE_DIR} "${_freetype_named_root}")
  endif()
  if(NOT _no_freetype_result EQUAL 0)
    message(FATAL_ERROR
      "an Asset request (FreeType ${_freetype_hidden}) reached FreeType\n${_no_freetype_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/no-freetype-without-the-adapter-${_freetype_hidden}-build"
    RESULT_VARIABLE _no_freetype_build_result
    OUTPUT_VARIABLE _no_freetype_build_output
    ERROR_VARIABLE _no_freetype_build_error)
  if(NOT _no_freetype_build_result EQUAL 0)
    message(FATAL_ERROR
      "an Asset-only consumer (FreeType ${_freetype_hidden}) failed to build\n"
      "${_no_freetype_build_output}\n${_no_freetype_build_error}")
  endif()
endforeach()
# A request for every component except the FreeType Adapter never searches for FreeType either.
terreate_configure_consumer(no-freetype-in-the-full-request "${all_components_PREFIX}" [=[
set(TERREATE_FREETYPE_DIR "${TERREATE_TEST_PREFIX}/no-such-freetype" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu
                                          AdapterGraphicsSpirvReflect AdapterGraphicsShaderc)
if(TARGET terreate_freetype_backend OR TARGET Terreate::AdapterAssetFreetype)
  message(FATAL_ERROR "a request without the FreeType Adapter reached FreeType")
endif()
]=] _no_freetype_full_result _no_freetype_full_output)
if(NOT _no_freetype_full_result EQUAL 0)
  message(FATAL_ERROR
    "a request without the FreeType Adapter reached FreeType\n${_no_freetype_full_output}")
endif()
# With FreeType unfindable an optional FreeType Adapter leaves Core usable, and a required one names
# FreeType in the failure.
terreate_configure_consumer(freetype-optional "${all_components_PREFIX}" [=[
set(TERREATE_FREETYPE_DIR "${TERREATE_TEST_PREFIX}/no-such-freetype" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetFreetype)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetFreetype_FOUND OR TARGET Terreate::AdapterAssetFreetype)
  message(FATAL_ERROR "an optional FreeType Adapter without FreeType changed Core resolution")
endif()
]=] _freetype_optional_result _freetype_optional_output)
if(NOT _freetype_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional FreeType Adapter without FreeType failed configuration\n${_freetype_optional_output}")
endif()
terreate_configure_consumer(freetype-required-missing "${all_components_PREFIX}" [=[
set(TERREATE_FREETYPE_DIR "${TERREATE_TEST_PREFIX}/no-such-freetype" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetFreetype)
]=] _freetype_required_result _freetype_required_output)
if(_freetype_required_result EQUAL 0)
  message(FATAL_ERROR "a required FreeType Adapter without FreeType unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _freetype_required_flat "${_freetype_required_output}")
if(NOT _freetype_required_flat MATCHES "FreeType .*was not found")
  message(FATAL_ERROR
    "the failure of a required FreeType Adapter does not name FreeType\n${_freetype_required_output}")
endif()

# The installed config also rejects a FreeType whose header says a release below the minimum, and a
# tree that holds only a static archive. Tiny fake installations stand in for them: a required request
# fails naming what is required (or what was not found), an optional one leaves Core usable.
function(terreate_package_fake_freetype root major minor patch library)
  file(MAKE_DIRECTORY "${root}/include/freetype2/freetype" "${root}/lib")
  file(WRITE "${root}/include/freetype2/ft2build.h" "// fake\n")
  file(WRITE "${root}/include/freetype2/freetype/freetype.h"
    "#define FREETYPE_MAJOR ${major}\n#define FREETYPE_MINOR ${minor}\n#define FREETYPE_PATCH ${patch}\n")
  file(WRITE "${root}/lib/${library}" "fake\n")
endfunction()
set(_freetype_old_dir "${_terreate_package_root}/fake-freetype-old")
terreate_package_fake_freetype("${_freetype_old_dir}" 2 13 2 libfreetype.so)
set(_freetype_static_dir "${_terreate_package_root}/fake-freetype-static")
terreate_package_fake_freetype("${_freetype_static_dir}" 2 14 0 libfreetype.a)
terreate_configure_consumer(freetype-old-required "${all_components_PREFIX}" "
set(TERREATE_FREETYPE_DIR \"${_freetype_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetFreetype)
" _freetype_old_required_result _freetype_old_required_output)
if(_freetype_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required FreeType Adapter with an old FreeType unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _freetype_old_required_flat "${_freetype_old_required_output}")
if(NOT _freetype_old_required_flat MATCHES
   "requires FreeType 2\\.13\\.3 or newer .*older releases are not supported")
  message(FATAL_ERROR
    "the failure with an old FreeType does not name what is required\n${_freetype_old_required_output}")
endif()
terreate_configure_consumer(freetype-old-optional "${all_components_PREFIX}" "
set(TERREATE_FREETYPE_DIR \"${_freetype_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetFreetype)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetFreetype_FOUND OR TARGET Terreate::AdapterAssetFreetype)
  message(FATAL_ERROR \"an optional FreeType Adapter with an old FreeType was accepted\")
endif()
" _freetype_old_optional_result _freetype_old_optional_output)
if(NOT _freetype_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional FreeType Adapter with an old FreeType failed configuration\n${_freetype_old_optional_output}")
endif()
terreate_configure_consumer(freetype-static-required "${all_components_PREFIX}" "
set(TERREATE_FREETYPE_DIR \"${_freetype_static_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetFreetype)
" _freetype_static_required_result _freetype_static_required_output)
if(_freetype_static_required_result EQUAL 0)
  message(FATAL_ERROR "a required FreeType Adapter with a static-only FreeType unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _freetype_static_required_flat "${_freetype_static_required_output}")
if(NOT _freetype_static_required_flat MATCHES "FreeType .*was not found")
  message(FATAL_ERROR
    "the failure with a static-only FreeType does not say it was not found\n${_freetype_static_required_output}")
endif()
terreate_configure_consumer(freetype-static-optional "${all_components_PREFIX}" "
set(TERREATE_FREETYPE_DIR \"${_freetype_static_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetFreetype)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetFreetype_FOUND OR TARGET Terreate::AdapterAssetFreetype)
  message(FATAL_ERROR \"an optional FreeType Adapter with a static-only FreeType was accepted\")
endif()
" _freetype_static_optional_result _freetype_static_optional_output)
if(NOT _freetype_static_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional FreeType Adapter with a static-only FreeType failed configuration\n${_freetype_static_optional_output}")
endif()

# 15. The HarfBuzz Adapter (#301) receives Asset (and Core through it) and HarfBuzz, which the package
#     finds for this request only: no Vulkan, no GLFW, no Graphics, no Platform, no Integration, no
#     other Adapter, and no HarfBuzz include directory, definition or option in its usage requirements.
#     The consumer finds HarfBuzz in three ways: the root the build named (the cache variable
#     TERREATE_HARFBUZZ_DIR, when the test was given one or the environment names one), the environment
#     variable only (as the devShell sets it), and the standard search alone (no root named at all,
#     the root on CMAKE_PREFIX_PATH instead, like Debian's libharfbuzz-dev).
set(_harfbuzz_named_root "")
if(DEFINED ENV{HARFBUZZ_DIR} AND NOT "$ENV{HARFBUZZ_DIR}" STREQUAL "")
  set(_harfbuzz_named_root "$ENV{HARFBUZZ_DIR}")
endif()
if(_terreate_harfbuzz_adapter)
set(_harfbuzz_isolation_body [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetHarfbuzz)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetHarfbuzz
                         terreate_harfbuzz_backend)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "a HarfBuzz Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                             Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                             Terreate::AdapterGraphicsShaderc terreate_shaderc_backend
                             Terreate::AdapterAssetFreetype terreate_freetype_backend
                             SPIRV-Tools-static draco::draco draco::draco_static
                             meshoptimizer::meshoptimizer glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "a HarfBuzz Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetHarfbuzz INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Asset;$<LINK_ONLY:terreate_harfbuzz_backend>")
  message(FATAL_ERROR "the HarfBuzz Adapter must link Asset and a link-only HarfBuzz: ${_links}")
endif()
get_target_property(_backend_includes terreate_harfbuzz_backend INTERFACE_INCLUDE_DIRECTORIES)
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterAssetHarfbuzz ${_property})
  if(_value AND NOT _value MATCHES "NOTFOUND")
    foreach(_backend_include IN LISTS _backend_includes)
      string(FIND "${_value}" "${_backend_include}" _position)
      if(NOT _position EQUAL -1)
        message(FATAL_ERROR "HarfBuzz leaked into the Adapter's ${_property}: ${_value}")
      endif()
    endforeach()
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_harfbuzz/shaper.hpp>\nint main() { return terreate::adapter::asset_harfbuzz::HarfbuzzShaper::create() ? 0 : 1; }\n")
add_executable(harfbuzz_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(harfbuzz_isolation PRIVATE Terreate::AdapterAssetHarfbuzz)
set_target_properties(harfbuzz_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=])
set(_harfbuzz_isolation_cases)
foreach(_harfbuzz_isolation_prefix_name IN ITEMS asset_only all_components)
  # Whatever the environment gives (the devShell's HARFBUZZ_DIR, or nothing and a standard install).
  list(APPEND _harfbuzz_isolation_cases "${_harfbuzz_isolation_prefix_name}|environment|")
  if(NOT "${_harfbuzz_named_root}" STREQUAL "")
    # The cache variable names the root (it beats the environment variable).
    list(APPEND _harfbuzz_isolation_cases
      "${_harfbuzz_isolation_prefix_name}|named|set(TERREATE_HARFBUZZ_DIR \"${_harfbuzz_named_root}\" CACHE PATH \"\" FORCE)\n")
    # No root named at all: the standard search, which finds the same installation through the prefix
    # path. (The environment variable is removed for this configure only.)
    list(APPEND _harfbuzz_isolation_cases
      "${_harfbuzz_isolation_prefix_name}|search|list(APPEND CMAKE_PREFIX_PATH \"${_harfbuzz_named_root}\")\n")
  endif()
endforeach()
foreach(_harfbuzz_isolation_case IN LISTS _harfbuzz_isolation_cases)
  string(REPLACE "|" ";" _harfbuzz_isolation_fields "${_harfbuzz_isolation_case}")
  list(GET _harfbuzz_isolation_fields 0 _harfbuzz_isolation_prefix_name)
  list(GET _harfbuzz_isolation_fields 1 _harfbuzz_isolation_mode)
  string(REGEX REPLACE "^[^|]*\\|[^|]*\\|" "" _harfbuzz_isolation_prelude "${_harfbuzz_isolation_case}")
  if(_harfbuzz_isolation_mode STREQUAL "search")
    unset(ENV{HARFBUZZ_DIR})
  endif()
  terreate_configure_consumer("harfbuzz-isolation-${_harfbuzz_isolation_prefix_name}-${_harfbuzz_isolation_mode}"
    "${${_harfbuzz_isolation_prefix_name}_PREFIX}"
    "${_harfbuzz_isolation_prelude}${_harfbuzz_isolation_body}"
    _harfbuzz_isolation_result _harfbuzz_isolation_output)
  if(_harfbuzz_isolation_mode STREQUAL "search")
    set(ENV{HARFBUZZ_DIR} "${_harfbuzz_named_root}")
  endif()
  if(NOT _harfbuzz_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_harfbuzz_isolation_prefix_name} (${_harfbuzz_isolation_mode}) HarfBuzz Adapter consumer needed more than Asset and HarfBuzz\n"
      "${_harfbuzz_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/harfbuzz-isolation-${_harfbuzz_isolation_prefix_name}-${_harfbuzz_isolation_mode}-build"
    RESULT_VARIABLE _harfbuzz_isolation_build_result
    OUTPUT_VARIABLE _harfbuzz_isolation_build_output
    ERROR_VARIABLE _harfbuzz_isolation_build_error)
  if(NOT _harfbuzz_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_harfbuzz_isolation_prefix_name} (${_harfbuzz_isolation_mode}) HarfBuzz Adapter consumer failed to build\n"
      "${_harfbuzz_isolation_build_output}\n${_harfbuzz_isolation_build_error}")
  endif()
endforeach()
endif()
# An Asset-only request works without HarfBuzz: the package never searches for it, so a root that holds
# nothing is harmless, and neither the HarfBuzz target nor the Adapter appears. The same request with
# HarfBuzz hidden from the environment finds the same.
foreach(_harfbuzz_hidden IN ITEMS visible hidden)
  if(_harfbuzz_hidden STREQUAL "hidden")
    unset(ENV{HARFBUZZ_DIR})
  endif()
  terreate_configure_consumer(no-harfbuzz-without-the-adapter-${_harfbuzz_hidden}
    "${asset_only_PREFIX}" [=[
set(TERREATE_HARFBUZZ_DIR "${TERREATE_TEST_PREFIX}/no-such-harfbuzz" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset)
if(NOT TARGET Terreate::Asset OR TARGET terreate_harfbuzz_backend OR
   TARGET Terreate::AdapterAssetHarfbuzz)
  message(FATAL_ERROR "an Asset request reached HarfBuzz")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp" "int main() { return 0; }\n")
add_executable(asset_only_consumer "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(asset_only_consumer PRIVATE Terreate::Asset)
set_target_properties(asset_only_consumer PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _no_harfbuzz_result _no_harfbuzz_output)
  if(_harfbuzz_hidden STREQUAL "hidden" AND NOT "${_harfbuzz_named_root}" STREQUAL "")
    set(ENV{HARFBUZZ_DIR} "${_harfbuzz_named_root}")
  endif()
  if(NOT _no_harfbuzz_result EQUAL 0)
    message(FATAL_ERROR
      "an Asset request (HarfBuzz ${_harfbuzz_hidden}) reached HarfBuzz\n${_no_harfbuzz_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/no-harfbuzz-without-the-adapter-${_harfbuzz_hidden}-build"
    RESULT_VARIABLE _no_harfbuzz_build_result
    OUTPUT_VARIABLE _no_harfbuzz_build_output
    ERROR_VARIABLE _no_harfbuzz_build_error)
  if(NOT _no_harfbuzz_build_result EQUAL 0)
    message(FATAL_ERROR
      "an Asset-only consumer (HarfBuzz ${_harfbuzz_hidden}) failed to build\n"
      "${_no_harfbuzz_build_output}\n${_no_harfbuzz_build_error}")
  endif()
endforeach()
# A request for every component except the HarfBuzz Adapter never searches for HarfBuzz either.
terreate_configure_consumer(no-harfbuzz-in-the-full-request "${all_components_PREFIX}" [=[
set(TERREATE_HARFBUZZ_DIR "${TERREATE_TEST_PREFIX}/no-such-harfbuzz" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu
                                          AdapterGraphicsSpirvReflect AdapterGraphicsShaderc)
if(TARGET terreate_harfbuzz_backend OR TARGET Terreate::AdapterAssetHarfbuzz)
  message(FATAL_ERROR "a request without the HarfBuzz Adapter reached HarfBuzz")
endif()
]=] _no_harfbuzz_full_result _no_harfbuzz_full_output)
if(NOT _no_harfbuzz_full_result EQUAL 0)
  message(FATAL_ERROR
    "a request without the HarfBuzz Adapter reached HarfBuzz\n${_no_harfbuzz_full_output}")
endif()
if(_terreate_harfbuzz_adapter)
# With HarfBuzz unfindable an optional HarfBuzz Adapter leaves Core usable, and a required one names
# HarfBuzz in the failure.
terreate_configure_consumer(harfbuzz-optional "${all_components_PREFIX}" [=[
set(TERREATE_HARFBUZZ_DIR "${TERREATE_TEST_PREFIX}/no-such-harfbuzz" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetHarfbuzz)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetHarfbuzz_FOUND OR TARGET Terreate::AdapterAssetHarfbuzz)
  message(FATAL_ERROR "an optional HarfBuzz Adapter without HarfBuzz changed Core resolution")
endif()
]=] _harfbuzz_optional_result _harfbuzz_optional_output)
if(NOT _harfbuzz_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional HarfBuzz Adapter without HarfBuzz failed configuration\n${_harfbuzz_optional_output}")
endif()
terreate_configure_consumer(harfbuzz-required-missing "${all_components_PREFIX}" [=[
set(TERREATE_HARFBUZZ_DIR "${TERREATE_TEST_PREFIX}/no-such-harfbuzz" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetHarfbuzz)
]=] _harfbuzz_required_result _harfbuzz_required_output)
if(_harfbuzz_required_result EQUAL 0)
  message(FATAL_ERROR "a required HarfBuzz Adapter without HarfBuzz unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _harfbuzz_required_flat "${_harfbuzz_required_output}")
if(NOT _harfbuzz_required_flat MATCHES "HarfBuzz .*was not found")
  message(FATAL_ERROR
    "the failure of a required HarfBuzz Adapter does not name HarfBuzz\n${_harfbuzz_required_output}")
endif()

# The installed config also rejects a HarfBuzz whose header says a release below the minimum, and a
# tree that holds only a static archive. Tiny fake installations stand in for them: a required request
# fails naming what is required (or what was not found), an optional one leaves Core usable.
function(terreate_package_fake_harfbuzz root major minor micro library)
  file(MAKE_DIRECTORY "${root}/include/harfbuzz" "${root}/lib")
  file(WRITE "${root}/include/harfbuzz/hb.h" "// fake\n")
  file(WRITE "${root}/include/harfbuzz/hb-version.h"
    "#define HB_VERSION_MAJOR ${major}\n#define HB_VERSION_MINOR ${minor}\n#define HB_VERSION_MICRO ${micro}\n")
  file(WRITE "${root}/lib/${library}" "fake\n")
endfunction()
set(_harfbuzz_old_dir "${_terreate_package_root}/fake-harfbuzz-old")
terreate_package_fake_harfbuzz("${_harfbuzz_old_dir}" 13 2 0 libharfbuzz.so)
set(_harfbuzz_static_dir "${_terreate_package_root}/fake-harfbuzz-static")
terreate_package_fake_harfbuzz("${_harfbuzz_static_dir}" 13 3 0 libharfbuzz.a)
terreate_configure_consumer(harfbuzz-old-required "${all_components_PREFIX}" "
set(TERREATE_HARFBUZZ_DIR \"${_harfbuzz_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetHarfbuzz)
" _harfbuzz_old_required_result _harfbuzz_old_required_output)
if(_harfbuzz_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required HarfBuzz Adapter with an old HarfBuzz unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _harfbuzz_old_required_flat "${_harfbuzz_old_required_output}")
if(NOT _harfbuzz_old_required_flat MATCHES
   "requires HarfBuzz 13\\.2\\.1 or newer .*older releases are not supported")
  message(FATAL_ERROR
    "the failure with an old HarfBuzz does not name what is required\n${_harfbuzz_old_required_output}")
endif()
terreate_configure_consumer(harfbuzz-old-optional "${all_components_PREFIX}" "
set(TERREATE_HARFBUZZ_DIR \"${_harfbuzz_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetHarfbuzz)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetHarfbuzz_FOUND OR TARGET Terreate::AdapterAssetHarfbuzz)
  message(FATAL_ERROR \"an optional HarfBuzz Adapter with an old HarfBuzz was accepted\")
endif()
" _harfbuzz_old_optional_result _harfbuzz_old_optional_output)
if(NOT _harfbuzz_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional HarfBuzz Adapter with an old HarfBuzz failed configuration\n${_harfbuzz_old_optional_output}")
endif()
terreate_configure_consumer(harfbuzz-static-required "${all_components_PREFIX}" "
set(TERREATE_HARFBUZZ_DIR \"${_harfbuzz_static_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetHarfbuzz)
" _harfbuzz_static_required_result _harfbuzz_static_required_output)
if(_harfbuzz_static_required_result EQUAL 0)
  message(FATAL_ERROR "a required HarfBuzz Adapter with a static-only HarfBuzz unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _harfbuzz_static_required_flat "${_harfbuzz_static_required_output}")
if(NOT _harfbuzz_static_required_flat MATCHES "HarfBuzz .*was not found")
  message(FATAL_ERROR
    "the failure with a static-only HarfBuzz does not say it was not found\n${_harfbuzz_static_required_output}")
endif()
terreate_configure_consumer(harfbuzz-static-optional "${all_components_PREFIX}" "
set(TERREATE_HARFBUZZ_DIR \"${_harfbuzz_static_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetHarfbuzz)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetHarfbuzz_FOUND OR TARGET Terreate::AdapterAssetHarfbuzz)
  message(FATAL_ERROR \"an optional HarfBuzz Adapter with a static-only HarfBuzz was accepted\")
endif()
" _harfbuzz_static_optional_result _harfbuzz_static_optional_output)
if(NOT _harfbuzz_static_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional HarfBuzz Adapter with a static-only HarfBuzz failed configuration\n${_harfbuzz_static_optional_output}")
endif()
endif()

# 16. The ICU Adapter (#561) receives Asset (and Core through it) and ICU, which the package
#     finds for this request only: no Vulkan, no GLFW, no Graphics, no Platform, no Integration, no
#     other Adapter, and no ICU include directory, definition or option in its usage requirements.
#     The consumer finds ICU in three ways: the root the build named (the cache variable
#     TERREATE_ICU_DIR, when the test was given one or the environment names one), the environment
#     variable only (as the devShell sets it), and the standard search alone (no root named at all,
#     the root on CMAKE_PREFIX_PATH instead, like a distribution's libicu-dev).
set(_icu_named_root "")
if(DEFINED ENV{ICU_DIR} AND NOT "$ENV{ICU_DIR}" STREQUAL "")
  set(_icu_named_root "$ENV{ICU_DIR}")
endif()
if(_terreate_icu_adapter)
set(_icu_isolation_body [=[
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_glfw3 TRUE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetIcu)
foreach(_needed IN ITEMS Terreate::Core Terreate::Asset Terreate::AdapterAssetIcu
                         terreate_icu_backend)
  if(NOT TARGET ${_needed})
    message(FATAL_ERROR "an ICU Adapter request did not import ${_needed}")
  endif()
endforeach()
foreach(_unexpected IN ITEMS Terreate::Graphics Terreate::Platform
                             Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                             Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                             Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                             Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                             Terreate::AdapterGraphicsShaderc terreate_shaderc_backend
                             Terreate::AdapterAssetFreetype terreate_freetype_backend
                             Terreate::AdapterAssetHarfbuzz terreate_harfbuzz_backend
                             SPIRV-Tools-static draco::draco draco::draco_static
                             meshoptimizer::meshoptimizer glfw Vulkan::Vulkan)
  if(TARGET ${_unexpected})
    message(FATAL_ERROR "an ICU Adapter request imported ${_unexpected}")
  endif()
endforeach()
get_target_property(_links Terreate::AdapterAssetIcu INTERFACE_LINK_LIBRARIES)
if(NOT "${_links}" STREQUAL "Terreate::Asset;$<LINK_ONLY:terreate_icu_backend>")
  message(FATAL_ERROR "the ICU Adapter must link Asset and a link-only ICU: ${_links}")
endif()
get_target_property(_backend_includes terreate_icu_backend INTERFACE_INCLUDE_DIRECTORIES)
foreach(_property IN ITEMS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
                           INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS)
  get_target_property(_value Terreate::AdapterAssetIcu ${_property})
  if(_value AND NOT _value MATCHES "NOTFOUND")
    foreach(_backend_include IN LISTS _backend_includes)
      string(FIND "${_value}" "${_backend_include}" _position)
      if(NOT _position EQUAL -1)
        message(FATAL_ERROR "ICU leaked into the Adapter's ${_property}: ${_value}")
      endif()
    endforeach()
  endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp"
  "#include <terreate/adapter/asset_icu/line_break.hpp>\nint main() { return terreate::adapter::asset_icu::backendVersion().empty() ? 1 : 0; }\n")
add_executable(icu_isolation "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(icu_isolation PRIVATE Terreate::AdapterAssetIcu)
set_target_properties(icu_isolation PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=])
set(_icu_isolation_cases)
foreach(_icu_isolation_prefix_name IN ITEMS asset_only all_components)
  # Whatever the environment gives (the devShell's ICU_DIR, or nothing and a standard install).
  list(APPEND _icu_isolation_cases "${_icu_isolation_prefix_name}|environment|")
  if(NOT "${_icu_named_root}" STREQUAL "")
    # The cache variable names the root (it beats the environment variable).
    list(APPEND _icu_isolation_cases
      "${_icu_isolation_prefix_name}|named|set(TERREATE_ICU_DIR \"${_icu_named_root}\" CACHE PATH \"\" FORCE)\n")
    # No root named at all: the standard search, which finds the same installation through the prefix
    # path. (The environment variable is removed for this configure only.)
    list(APPEND _icu_isolation_cases
      "${_icu_isolation_prefix_name}|search|list(APPEND CMAKE_PREFIX_PATH \"${_icu_named_root}\")\n")
  endif()
endforeach()
foreach(_icu_isolation_case IN LISTS _icu_isolation_cases)
  string(REPLACE "|" ";" _icu_isolation_fields "${_icu_isolation_case}")
  list(GET _icu_isolation_fields 0 _icu_isolation_prefix_name)
  list(GET _icu_isolation_fields 1 _icu_isolation_mode)
  string(REGEX REPLACE "^[^|]*\\|[^|]*\\|" "" _icu_isolation_prelude "${_icu_isolation_case}")
  if(_icu_isolation_mode STREQUAL "search")
    unset(ENV{ICU_DIR})
  endif()
  terreate_configure_consumer("icu-isolation-${_icu_isolation_prefix_name}-${_icu_isolation_mode}"
    "${${_icu_isolation_prefix_name}_PREFIX}"
    "${_icu_isolation_prelude}${_icu_isolation_body}"
    _icu_isolation_result _icu_isolation_output)
  if(_icu_isolation_mode STREQUAL "search")
    set(ENV{ICU_DIR} "${_icu_named_root}")
  endif()
  if(NOT _icu_isolation_result EQUAL 0)
    message(FATAL_ERROR
      "${_icu_isolation_prefix_name} (${_icu_isolation_mode}) ICU Adapter consumer needed more than Asset and ICU\n"
      "${_icu_isolation_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/icu-isolation-${_icu_isolation_prefix_name}-${_icu_isolation_mode}-build"
    RESULT_VARIABLE _icu_isolation_build_result
    OUTPUT_VARIABLE _icu_isolation_build_output
    ERROR_VARIABLE _icu_isolation_build_error)
  if(NOT _icu_isolation_build_result EQUAL 0)
    message(FATAL_ERROR
      "${_icu_isolation_prefix_name} (${_icu_isolation_mode}) ICU Adapter consumer failed to build\n"
      "${_icu_isolation_build_output}\n${_icu_isolation_build_error}")
  endif()
endforeach()
endif()
# An Asset-only request works without ICU: the package never searches for it, so a root that holds
# nothing is harmless, and neither the ICU target nor the Adapter appears. The same request with
# ICU hidden from the environment finds the same.
foreach(_icu_hidden IN ITEMS visible hidden)
  if(_icu_hidden STREQUAL "hidden")
    unset(ENV{ICU_DIR})
  endif()
  terreate_configure_consumer(no-icu-without-the-adapter-${_icu_hidden}
    "${asset_only_PREFIX}" [=[
set(TERREATE_ICU_DIR "${TERREATE_TEST_PREFIX}/no-such-icu" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset)
if(NOT TARGET Terreate::Asset OR TARGET terreate_icu_backend OR
   TARGET Terreate::AdapterAssetIcu)
  message(FATAL_ERROR "an Asset request reached ICU")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp" "int main() { return 0; }\n")
add_executable(asset_only_consumer "${CMAKE_CURRENT_BINARY_DIR}/main.cpp")
target_link_libraries(asset_only_consumer PRIVATE Terreate::Asset)
set_target_properties(asset_only_consumer PROPERTIES
  CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
]=] _no_icu_result _no_icu_output)
  if(_icu_hidden STREQUAL "hidden" AND NOT "${_icu_named_root}" STREQUAL "")
    set(ENV{ICU_DIR} "${_icu_named_root}")
  endif()
  if(NOT _no_icu_result EQUAL 0)
    message(FATAL_ERROR
      "an Asset request (ICU ${_icu_hidden}) reached ICU\n${_no_icu_output}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build
      "${_terreate_package_root}/external/no-icu-without-the-adapter-${_icu_hidden}-build"
    RESULT_VARIABLE _no_icu_build_result
    OUTPUT_VARIABLE _no_icu_build_output
    ERROR_VARIABLE _no_icu_build_error)
  if(NOT _no_icu_build_result EQUAL 0)
    message(FATAL_ERROR
      "an Asset-only consumer (ICU ${_icu_hidden}) failed to build\n"
      "${_no_icu_build_output}\n${_no_icu_build_error}")
  endif()
endforeach()
# A request for every component except the ICU Adapter never searches for ICU either.
terreate_configure_consumer(no-icu-in-the-full-request "${all_components_PREFIX}" [=[
set(TERREATE_ICU_DIR "${TERREATE_TEST_PREFIX}/no-such-icu" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core Asset Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu
                                          AdapterGraphicsSpirvReflect AdapterGraphicsShaderc)
if(TARGET terreate_icu_backend OR TARGET Terreate::AdapterAssetIcu)
  message(FATAL_ERROR "a request without the ICU Adapter reached ICU")
endif()
]=] _no_icu_full_result _no_icu_full_output)
if(NOT _no_icu_full_result EQUAL 0)
  message(FATAL_ERROR
    "a request without the ICU Adapter reached ICU\n${_no_icu_full_output}")
endif()
if(_terreate_icu_adapter)
# With ICU unfindable an optional ICU Adapter leaves Core usable, and a required one names
# ICU in the failure.
terreate_configure_consumer(icu-optional "${all_components_PREFIX}" [=[
set(TERREATE_ICU_DIR "${TERREATE_TEST_PREFIX}/no-such-icu" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetIcu)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetIcu_FOUND OR TARGET Terreate::AdapterAssetIcu)
  message(FATAL_ERROR "an optional ICU Adapter without ICU changed Core resolution")
endif()
]=] _icu_optional_result _icu_optional_output)
if(NOT _icu_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional ICU Adapter without ICU failed configuration\n${_icu_optional_output}")
endif()
terreate_configure_consumer(icu-required-missing "${all_components_PREFIX}" [=[
set(TERREATE_ICU_DIR "${TERREATE_TEST_PREFIX}/no-such-icu" CACHE PATH "" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetIcu)
]=] _icu_required_result _icu_required_output)
if(_icu_required_result EQUAL 0)
  message(FATAL_ERROR "a required ICU Adapter without ICU unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _icu_required_flat "${_icu_required_output}")
if(NOT _icu_required_flat MATCHES "ICU .*was not found")
  message(FATAL_ERROR
    "the failure of a required ICU Adapter does not name ICU\n${_icu_required_output}")
endif()

# The installed config also rejects an ICU whose header says a release below the minimum, and a
# tree that holds only a static archive. Tiny fake installations stand in for them: a required request
# fails naming what is required (or what was not found), an optional one leaves Core usable.
function(terreate_package_fake_icu root major minor library)
  file(MAKE_DIRECTORY "${root}/include/unicode" "${root}/lib")
  file(WRITE "${root}/include/unicode/ubrk.h" "// fake\n")
  file(WRITE "${root}/include/unicode/uvernum.h"
    "#define U_ICU_VERSION_MAJOR_NUM ${major}\n#define U_ICU_VERSION_MINOR_NUM ${minor}\n")
  file(WRITE "${root}/lib/${library}" "fake\n")
endfunction()
set(_icu_old_dir "${_terreate_package_root}/fake-icu-old")
terreate_package_fake_icu("${_icu_old_dir}" 78 2 libicuuc.so)
set(_icu_static_dir "${_terreate_package_root}/fake-icu-static")
terreate_package_fake_icu("${_icu_static_dir}" 78 4 libicuuc.a)
terreate_configure_consumer(icu-old-required "${all_components_PREFIX}" "
set(TERREATE_ICU_DIR \"${_icu_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetIcu)
" _icu_old_required_result _icu_old_required_output)
if(_icu_old_required_result EQUAL 0)
  message(FATAL_ERROR "a required ICU Adapter with an old ICU unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _icu_old_required_flat "${_icu_old_required_output}")
if(NOT _icu_old_required_flat MATCHES
   "requires ICU 78\\.3 or newer .*older releases are not supported")
  message(FATAL_ERROR
    "the failure with an old ICU does not name what is required\n${_icu_old_required_output}")
endif()
terreate_configure_consumer(icu-old-optional "${all_components_PREFIX}" "
set(TERREATE_ICU_DIR \"${_icu_old_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetIcu)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetIcu_FOUND OR TARGET Terreate::AdapterAssetIcu)
  message(FATAL_ERROR \"an optional ICU Adapter with an old ICU was accepted\")
endif()
" _icu_old_optional_result _icu_old_optional_output)
if(NOT _icu_old_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional ICU Adapter with an old ICU failed configuration\n${_icu_old_optional_output}")
endif()
terreate_configure_consumer(icu-static-required "${all_components_PREFIX}" "
set(TERREATE_ICU_DIR \"${_icu_static_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS AdapterAssetIcu)
" _icu_static_required_result _icu_static_required_output)
if(_icu_static_required_result EQUAL 0)
  message(FATAL_ERROR "a required ICU Adapter with a static-only ICU unexpectedly configured")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _icu_static_required_flat "${_icu_static_required_output}")
if(NOT _icu_static_required_flat MATCHES "ICU .*was not found")
  message(FATAL_ERROR
    "the failure with a static-only ICU does not say it was not found\n${_icu_static_required_output}")
endif()
terreate_configure_consumer(icu-static-optional "${all_components_PREFIX}" "
set(TERREATE_ICU_DIR \"${_icu_static_dir}\" CACHE PATH \"\" FORCE)
find_package(Terreate REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS AdapterAssetIcu)
if(NOT Terreate_Core_FOUND OR NOT TARGET Terreate::Core OR
   Terreate_AdapterAssetIcu_FOUND OR TARGET Terreate::AdapterAssetIcu)
  message(FATAL_ERROR \"an optional ICU Adapter with a static-only ICU was accepted\")
endif()
" _icu_static_optional_result _icu_static_optional_output)
if(NOT _icu_static_optional_result EQUAL 0)
  message(FATAL_ERROR
    "an optional ICU Adapter with a static-only ICU failed configuration\n${_icu_static_optional_output}")
endif()
endif()

# The components other than the Adapter never link it, in the full install.
terreate_configure_consumer(no-link-to-adapter "${_all_prefix}" [=[
set(_text_adapter_components)
if(TERREATE_TEST_HARFBUZZ_ADAPTER)
  list(APPEND _text_adapter_components AdapterAssetHarfbuzz)
endif()
if(TERREATE_TEST_ICU_ADAPTER)
  list(APPEND _text_adapter_components AdapterAssetIcu)
endif()
set(_harfbuzz_adapter_target)
if(TERREATE_TEST_HARFBUZZ_ADAPTER)
  set(_harfbuzz_adapter_target Terreate::AdapterAssetHarfbuzz)
endif()
find_package(Terreate REQUIRED COMPONENTS Core Asset Geometry Rendering Ui Platform Graphics IntegrationPlatformGraphics
                                          IntegrationAssetGraphics IntegrationAssetRendering IntegrationAssetUi IntegrationPlatformUi IntegrationRenderingGraphics AdapterAssetImageStb AdapterAssetGltfCgltf
                                          AdapterAssetDraco AdapterAssetMeshopt AdapterAssetBasisu
                                          AdapterGraphicsSpirvReflect AdapterGraphicsShaderc AdapterAssetFreetype ${_text_adapter_components})
foreach(_target IN ITEMS Terreate::Core Terreate::Asset Terreate::Geometry Terreate::Rendering Terreate::Ui Terreate::Platform Terreate::Graphics
                         Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics)
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "[Aa]dapter|[Ss]tb|[Dd]raco|[Mm]eshopt|[Bb]asisu|SpirvReflect|spirv_reflect|SPIRV-Tools")
    message(FATAL_ERROR "${_target} links the Adapter: ${_links}")
  endif()
endforeach()
# No other component, and no Adapter, links Draco; only the Draco Adapter does, and only as a
# link-only requirement beside Asset.
foreach(_target IN ITEMS Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf)
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "[Dd]raco")
    message(FATAL_ERROR "${_target} links Draco: ${_links}")
  endif()
endforeach()
get_target_property(_draco_links Terreate::AdapterAssetDraco INTERFACE_LINK_LIBRARIES)
if(NOT "${_draco_links}" MATCHES "^Terreate::Asset;\\$<LINK_ONLY:draco::draco(_static)?>$")
  message(FATAL_ERROR "the Draco Adapter must link Asset and a link-only Draco: ${_draco_links}")
endif()
# The same for meshoptimizer: only its Adapter links it, as a link-only requirement beside Asset.
foreach(_target IN ITEMS Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                         Terreate::AdapterAssetDraco)
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "[Mm]eshopt")
    message(FATAL_ERROR "${_target} links meshoptimizer: ${_links}")
  endif()
endforeach()
get_target_property(_meshopt_links Terreate::AdapterAssetMeshopt INTERFACE_LINK_LIBRARIES)
if(NOT "${_meshopt_links}" MATCHES
   "^Terreate::Asset;\\$<LINK_ONLY:meshoptimizer::meshoptimizer>$")
  message(FATAL_ERROR
    "the meshoptimizer Adapter must link Asset and a link-only meshoptimizer: ${_meshopt_links}")
endif()
# The same for SPIRV-Tools and the SPIR-V reflection Adapter: only that Adapter links SPIRV-Tools, as
# a link-only requirement beside Graphics, and no other Adapter links it.
foreach(_target IN ITEMS Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                         Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                         Terreate::AdapterAssetBasisu)
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "SpirvReflect|spirv_reflect|SPIRV-Tools")
    message(FATAL_ERROR "${_target} links SPIRV-Tools or the SPIR-V reflection Adapter: ${_links}")
  endif()
endforeach()
get_target_property(_spirv_reflect_links Terreate::AdapterGraphicsSpirvReflect INTERFACE_LINK_LIBRARIES)
if(NOT "${_spirv_reflect_links}" MATCHES "^Terreate::Graphics;\\$<LINK_ONLY:SPIRV-Tools(-static)?>$")
  message(FATAL_ERROR
    "the SPIR-V reflection Adapter must link Graphics and a link-only SPIRV-Tools: ${_spirv_reflect_links}")
endif()
foreach(_target IN ITEMS Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                         Terreate::AdapterAssetBasisu)
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if(NOT "${_links}" STREQUAL "Terreate::Asset")
    message(FATAL_ERROR "${_target} must link exactly Asset (the Adapters do not link each other): ${_links}")
  endif()
endforeach()
# The same for FreeType: only its Adapter links it, as a link-only requirement beside Asset, and no
# other component or Adapter does.
foreach(_target IN ITEMS Terreate::Core Terreate::Asset Terreate::Platform Terreate::Graphics
                         Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                         Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                         Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                         Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                         Terreate::AdapterGraphicsShaderc ${_harfbuzz_adapter_target})
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "[Ff]ree[Tt]ype")
    message(FATAL_ERROR "${_target} links FreeType or the FreeType Adapter: ${_links}")
  endif()
endforeach()
get_target_property(_freetype_links Terreate::AdapterAssetFreetype INTERFACE_LINK_LIBRARIES)
if(NOT "${_freetype_links}" STREQUAL "Terreate::Asset;$<LINK_ONLY:terreate_freetype_backend>")
  message(FATAL_ERROR
    "the FreeType Adapter must link Asset and a link-only FreeType: ${_freetype_links}")
endif()
# The same for HarfBuzz: only its Adapter links it, as a link-only requirement beside Asset, and no
# other component or Adapter does.
foreach(_target IN ITEMS Terreate::Core Terreate::Asset Terreate::Platform Terreate::Graphics
                         Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                         Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                         Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                         Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                         Terreate::AdapterGraphicsShaderc Terreate::AdapterAssetFreetype)
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "[Hh]arf[Bb]uzz")
    message(FATAL_ERROR "${_target} links HarfBuzz or the HarfBuzz Adapter: ${_links}")
  endif()
endforeach()
if(TERREATE_TEST_HARFBUZZ_ADAPTER)
  get_target_property(_harfbuzz_links Terreate::AdapterAssetHarfbuzz INTERFACE_LINK_LIBRARIES)
  if(NOT "${_harfbuzz_links}" STREQUAL "Terreate::Asset;$<LINK_ONLY:terreate_harfbuzz_backend>")
    message(FATAL_ERROR
      "the HarfBuzz Adapter must link Asset and a link-only HarfBuzz: ${_harfbuzz_links}")
  endif()
endif()
# The same for ICU: only its Adapter links it, as a link-only requirement beside Asset, and no other
# component or Adapter does.
foreach(_target IN ITEMS Terreate::Core Terreate::Asset Terreate::Platform Terreate::Graphics
                         Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetRendering Terreate::IntegrationAssetUi Terreate::IntegrationPlatformUi Terreate::IntegrationRenderingGraphics
                         Terreate::AdapterAssetImageStb Terreate::AdapterAssetGltfCgltf
                         Terreate::AdapterAssetDraco Terreate::AdapterAssetMeshopt
                         Terreate::AdapterAssetBasisu Terreate::AdapterGraphicsSpirvReflect
                         Terreate::AdapterGraphicsShaderc Terreate::AdapterAssetFreetype
                         ${_harfbuzz_adapter_target})
  get_target_property(_links ${_target} INTERFACE_LINK_LIBRARIES)
  if("${_links}" MATCHES "ICU|icu_backend|AdapterAssetIcu")
    message(FATAL_ERROR "${_target} links ICU or the ICU Adapter: ${_links}")
  endif()
endforeach()
if(TERREATE_TEST_ICU_ADAPTER)
  get_target_property(_icu_links Terreate::AdapterAssetIcu INTERFACE_LINK_LIBRARIES)
  if(NOT "${_icu_links}" STREQUAL "Terreate::Asset;$<LINK_ONLY:terreate_icu_backend>")
    message(FATAL_ERROR
      "the ICU Adapter must link Asset and a link-only ICU: ${_icu_links}")
  endif()
endif()
]=] _no_link_adapter_result _no_link_adapter_output)
if(NOT _no_link_adapter_result EQUAL 0)
  message(FATAL_ERROR "a component links an Adapter\n${_no_link_adapter_output}")
endif()

# Printed last: any failure above stops the script before this line.
message(STATUS "package.external_consumer: disabled-diagnostic=PASS "
  "source-independence=PASS no-glfw=PASS")
