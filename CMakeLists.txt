cmake_minimum_required(VERSION 3.28)
project(Terreate VERSION 0.3.1 LANGUAGES CXX)

# The repository build is intentionally GCC-only.  clangd/clang-tidy may still
# consume the generated compilation database, but they are not the build
# compiler.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  message(FATAL_ERROR
    "Terreate must be built with GCC/g++; got ${CMAKE_CXX_COMPILER_ID} "
    "(${CMAKE_CXX_COMPILER})")
endif()

if(PROJECT_IS_TOP_LEVEL)
  set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Export the compilation database for clangd and clang-tidy" FORCE)
endif()

# BUILD_* is the sole public option spelling.  In particular, a module never
# turns Core on implicitly.
option(TERREATE_BUILD_CORE
  "Build the dependency-free Terreate Core component" ON)
option(TERREATE_BUILD_ASSET
  "Build the independently selectable, CPU-only Terreate Asset component" ON)
option(TERREATE_BUILD_GEOMETRY
  "Build the independently selectable, CPU-only Terreate Geometry component (bounds, culling and picking math)" ON)
# Rendering requires Geometry, so its default follows Geometry: a configuration that turns Geometry
# OFF keeps configuring. Asking for Rendering explicitly without Geometry is a configure error.
if(TERREATE_BUILD_GEOMETRY)
  set(_terreate_rendering_default ON)
else()
  set(_terreate_rendering_default OFF)
endif()
option(TERREATE_BUILD_RENDERING
  "Build the independently selectable, CPU-only Terreate Rendering component (transform, view and projection data; requires Geometry)" ${_terreate_rendering_default})
# Ui requires Core only, so its default follows Core: a configuration that turns Core OFF keeps
# configuring. Asking for Ui explicitly without Core is a configure error.
if(TERREATE_BUILD_CORE)
  set(_terreate_ui_default ON)
else()
  set(_terreate_ui_default OFF)
endif()
option(TERREATE_BUILD_UI
  "Build the independently selectable, CPU-only Terreate Ui component (layout tree, anchors, stack and clip metadata; requires Core only)" ${_terreate_ui_default})
option(TERREATE_BUILD_PLATFORM
  "Build the independently selectable Terreate Platform component" ON)
option(TERREATE_BUILD_GRAPHICS
  "Build the independently selectable Terreate Graphics component" ON)
# The Platform-Graphics Integration (#363) connects the two public APIs. It is
# on by default only when both of its dependencies are; asking for it without
# one of them is a configure error below, never a silent correction.
if(TERREATE_BUILD_PLATFORM AND TERREATE_BUILD_GRAPHICS)
  set(_terreate_integration_platform_graphics_default ON)
else()
  set(_terreate_integration_platform_graphics_default OFF)
endif()
option(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS
  "Build the optional Terreate Platform-Graphics Integration component"
  ${_terreate_integration_platform_graphics_default})
# The Asset-Graphics Integration (#279) turns a MeshData into Graphics buffers
# and upload items. Same rule: on by default only when both of its dependencies
# are, and a configure error when asked for without one of them. Asset and
# Graphics never depend on each other or on it.
if(TERREATE_BUILD_ASSET AND TERREATE_BUILD_GRAPHICS)
  set(_terreate_integration_asset_graphics_default ON)
else()
  set(_terreate_integration_asset_graphics_default OFF)
endif()
option(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS
  "Build the optional Terreate Asset-Graphics Integration component"
  ${_terreate_integration_asset_graphics_default})
# The Asset-Rendering Integration (#286, part 3) converts Asset node transforms and lights into
# Rendering values on the CPU. Same rule: on by default only when both of its dependencies are, and
# a configure error when asked for without one of them. Asset and Rendering never depend on each
# other or on it.
if(TERREATE_BUILD_ASSET AND TERREATE_BUILD_RENDERING)
  set(_terreate_integration_asset_rendering_default ON)
else()
  set(_terreate_integration_asset_rendering_default OFF)
endif()
option(TERREATE_BUILD_INTEGRATION_ASSET_RENDERING
  "Build the optional, CPU-only Terreate Asset-Rendering Integration component"
  ${_terreate_integration_asset_rendering_default})
# The Asset-Ui Integration (#590) measures shaped text for the Ui measure callback on the CPU. Same
# rule: on by default only when both of its dependencies are, and a configure error when asked for
# without one of them. Asset and Ui never depend on each other or on it.
if(TERREATE_BUILD_ASSET AND TERREATE_BUILD_UI)
  set(_terreate_integration_asset_ui_default ON)
else()
  set(_terreate_integration_asset_ui_default OFF)
endif()
option(TERREATE_BUILD_INTEGRATION_ASSET_UI
  "Build the optional, CPU-only Terreate Asset-Ui Integration component (text measurement for the Ui layout)"
  ${_terreate_integration_asset_ui_default})
# The Platform-Ui Integration (#300) converts raw Platform events into Ui input events on the CPU
# (window coordinates to physical pixels, GLFW keys to Ui keys). Same rule: on by default only when
# both of its dependencies are, and a configure error when asked for without one of them. Platform
# and Ui never depend on each other or on it. It links Platform and Ui only; its tests need no
# window.
if(TERREATE_BUILD_PLATFORM AND TERREATE_BUILD_UI)
  set(_terreate_integration_platform_ui_default ON)
else()
  set(_terreate_integration_platform_ui_default OFF)
endif()
option(TERREATE_BUILD_INTEGRATION_PLATFORM_UI
  "Build the optional Terreate Platform-Ui Integration component (raw Platform events to Ui input events)"
  ${_terreate_integration_platform_ui_default})
# The Rendering-Graphics Integration (#287, part 1) draws Rendering's values (transforms, lights) with
# Graphics: the baseline mesh shaders and one validated draw recorder. Same rule: on by default only
# when both of its dependencies are, and a configure error when asked for without one of them.
# Rendering and Graphics never depend on each other or on it, and it needs no Asset.
if(TERREATE_BUILD_RENDERING AND TERREATE_BUILD_GRAPHICS)
  set(_terreate_integration_rendering_graphics_default ON)
else()
  set(_terreate_integration_rendering_graphics_default OFF)
endif()
option(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS
  "Build the optional Terreate Rendering-Graphics Integration component"
  ${_terreate_integration_rendering_graphics_default})
# The stb_image Adapter (#277) decodes baseline image formats from memory into an
# Asset ImageData. stb_image is a single header compiled into the Adapter's static
# library only: it is a build-time input, never a package dependency. Where the
# header comes from, in order: the cache variable TERREATE_STB_INCLUDE_DIR, the
# environment variable STB_INCLUDE (the project devShell sets it, like
# VULKAN_HEADERS_INCLUDE), then a standard search for stb_image.h (also below an
# `stb` directory). The first one that is set decides: a set but wrong value is an
# error, never a fall-through to another stb.
set(TERREATE_STB_INCLUDE_DIR "" CACHE PATH
  "Directory that contains stb_image.h (AdapterAssetImageStb build input)")
set(_terreate_stb_include_dir "")
if(NOT "${TERREATE_STB_INCLUDE_DIR}" STREQUAL "")
  set(_terreate_stb_include_source "TERREATE_STB_INCLUDE_DIR")
  set(_terreate_stb_include_dir "${TERREATE_STB_INCLUDE_DIR}")
elseif(DEFINED ENV{STB_INCLUDE} AND NOT "$ENV{STB_INCLUDE}" STREQUAL "")
  set(_terreate_stb_include_source "STB_INCLUDE")
  set(_terreate_stb_include_dir "$ENV{STB_INCLUDE}")
endif()
if(NOT "${_terreate_stb_include_dir}" STREQUAL "")
  if(NOT EXISTS "${_terreate_stb_include_dir}/stb_image.h")
    set(_terreate_stb_include_dir "")
    set(_terreate_stb_invalid_source "${_terreate_stb_include_source}")
  endif()
else()
  unset(_terreate_stb_include_dir)
  find_path(_terreate_stb_include_dir NAMES stb_image.h PATH_SUFFIXES stb NO_CACHE)
  if(NOT _terreate_stb_include_dir)
    set(_terreate_stb_include_dir "")
  endif()
endif()
# On by default only when Asset is on and a stb_image.h was found. Asking for it
# without Asset, or without stb, is a configure error below, never a silent
# correction.
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_stb_include_dir}" STREQUAL "")
  set(_terreate_adapter_asset_image_stb_default ON)
else()
  set(_terreate_adapter_asset_image_stb_default OFF)
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB
  "Build the optional Terreate stb_image Adapter (decodes PNG/JPEG/BMP/TGA/HDR to Asset ImageData)"
  ${_terreate_adapter_asset_image_stb_default})
# The cgltf Adapter (#278) decodes glTF 2.0 and GLB from memory into an Asset
# ModelData. cgltf is a single header compiled into the Adapter's static library
# only: a build-time input, never a package dependency, never vendored and never
# downloaded by CMake. Where the header comes from, in order: the cache variable
# TERREATE_CGLTF_INCLUDE_DIR, the environment variable CGLTF_INCLUDE (the project
# devShell sets it to the pinned source tree, like STB_INCLUDE), then a standard
# search for cgltf.h (also below a `cgltf` directory). The first one that is set
# decides: a set but wrong value is an error, never a fall-through to another cgltf.
set(TERREATE_CGLTF_INCLUDE_DIR "" CACHE PATH
  "Directory that contains cgltf.h (AdapterAssetGltfCgltf build input)")
set(_terreate_cgltf_include_dir "")
if(NOT "${TERREATE_CGLTF_INCLUDE_DIR}" STREQUAL "")
  set(_terreate_cgltf_include_source "TERREATE_CGLTF_INCLUDE_DIR")
  set(_terreate_cgltf_include_dir "${TERREATE_CGLTF_INCLUDE_DIR}")
elseif(DEFINED ENV{CGLTF_INCLUDE} AND NOT "$ENV{CGLTF_INCLUDE}" STREQUAL "")
  set(_terreate_cgltf_include_source "CGLTF_INCLUDE")
  set(_terreate_cgltf_include_dir "$ENV{CGLTF_INCLUDE}")
endif()
if(NOT "${_terreate_cgltf_include_dir}" STREQUAL "")
  if(NOT EXISTS "${_terreate_cgltf_include_dir}/cgltf.h")
    set(_terreate_cgltf_include_dir "")
    set(_terreate_cgltf_invalid_source "${_terreate_cgltf_include_source}")
  endif()
else()
  unset(_terreate_cgltf_include_dir)
  find_path(_terreate_cgltf_include_dir NAMES cgltf.h PATH_SUFFIXES cgltf NO_CACHE)
  if(NOT _terreate_cgltf_include_dir)
    set(_terreate_cgltf_include_dir "")
  endif()
endif()
# On by default only when Asset is on and a cgltf.h was found. Asking for it
# without Asset, or without cgltf, is a configure error below, never a silent
# correction.
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_cgltf_include_dir}" STREQUAL "")
  set(_terreate_adapter_asset_gltf_cgltf_default ON)
else()
  set(_terreate_adapter_asset_gltf_cgltf_default OFF)
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF
  "Build the optional Terreate cgltf Adapter (decodes glTF 2.0 and GLB to Asset ModelData)"
  ${_terreate_adapter_asset_gltf_cgltf_default})
# The Draco Adapter (#475) decodes Draco-compressed triangle meshes into an Asset MeshData.
# Unlike stb_image and cgltf, Draco is a compiled library: it is linked privately into the
# Adapter's static library, and the installed package therefore needs it again when the
# Adapter is requested (see TerreateConfig.cmake.in). Where it comes from, in order: the cache
# variable TERREATE_DRACO_DIR, the environment variable DRACO_DIR (the project devShell sets
# it; both name the directory that contains draco-config.cmake), then a standard
# find_package(draco CONFIG) search (CMAKE_PREFIX_PATH, system prefixes). The first one that
# is set decides: a set but wrong value is an error, never a fall-through to another Draco.
set(TERREATE_DRACO_DIR "" CACHE PATH
  "Directory that contains draco-config.cmake (AdapterAssetDraco build input)")
set(_terreate_draco_target "")
if(NOT "${TERREATE_DRACO_DIR}" STREQUAL "")
  set(_terreate_draco_source "TERREATE_DRACO_DIR")
  set(_terreate_draco_dir "${TERREATE_DRACO_DIR}")
elseif(DEFINED ENV{DRACO_DIR} AND NOT "$ENV{DRACO_DIR}" STREQUAL "")
  set(_terreate_draco_source "DRACO_DIR")
  set(_terreate_draco_dir "$ENV{DRACO_DIR}")
endif()
if(DEFINED _terreate_draco_dir)
  if(EXISTS "${_terreate_draco_dir}/draco-config.cmake")
    find_package(draco CONFIG QUIET NO_DEFAULT_PATH PATHS "${_terreate_draco_dir}")
  else()
    set(_terreate_draco_invalid_source "${_terreate_draco_source}")
  endif()
else()
  find_package(draco CONFIG QUIET)
endif()
# The static library is preferred: the Adapter's decode guard derives from Draco's decoder
# classes, whose symbols a shared library need not export.
if(TARGET draco::draco_static)
  set(_terreate_draco_target draco::draco_static)
elseif(TARGET draco::draco)
  set(_terreate_draco_target draco::draco)
endif()
# The Adapter requires Draco >= 1.5.8: Draco 1.5.7 and older have an unbounded orientation
# count in the texture-coordinate prediction decoder, so a few hundred hostile bytes make the
# decoder allocate up to 256 MiB and loop for seconds, which no Adapter limit can bound. The
# version comes from the Draco package version (draco_VERSION, set by find_package) or, when
# the package has no version file, from the kDracoVersion/DRACO_VERSION constant of
# draco/core/draco_version.h; a version that cannot be determined is refused too.
set(TERREATE_MINIMUM_DRACO_VERSION "1.5.8")
set(_terreate_draco_version "")
set(_terreate_draco_too_old FALSE)
if(NOT "${_terreate_draco_target}" STREQUAL "")
  if(DEFINED draco_VERSION AND NOT "${draco_VERSION}" STREQUAL "")
    set(_terreate_draco_version "${draco_VERSION}")
  else()
    get_target_property(_terreate_draco_include_dirs ${_terreate_draco_target}
      INTERFACE_INCLUDE_DIRECTORIES)
    if(DEFINED draco_INCLUDE_DIRS)
      list(APPEND _terreate_draco_include_dirs ${draco_INCLUDE_DIRS})
    endif()
    foreach(_terreate_draco_include_dir IN LISTS _terreate_draco_include_dirs)
      if(EXISTS "${_terreate_draco_include_dir}/draco/core/draco_version.h")
        file(STRINGS "${_terreate_draco_include_dir}/draco/core/draco_version.h"
          _terreate_draco_version_lines REGEX "(kDracoVersion|DRACO_VERSION)")
        foreach(_terreate_draco_version_line IN LISTS _terreate_draco_version_lines)
          if(_terreate_draco_version_line MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
            set(_terreate_draco_version "${CMAKE_MATCH_1}")
          endif()
        endforeach()
        break()
      endif()
    endforeach()
  endif()
  if("${_terreate_draco_version}" STREQUAL "" OR
     "${_terreate_draco_version}" VERSION_LESS "${TERREATE_MINIMUM_DRACO_VERSION}")
    set(_terreate_draco_too_old TRUE)
  endif()
endif()
# On by default only when Asset is on and a sufficient Draco was found. Asking for it without
# Asset, without Draco or with a too old Draco is a configure error below, never a silent
# correction (the default only stays OFF).
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_draco_target}" STREQUAL "" AND
   NOT _terreate_draco_too_old)
  set(_terreate_adapter_asset_draco_default ON)
else()
  set(_terreate_adapter_asset_draco_default OFF)
  if(TERREATE_BUILD_ASSET AND _terreate_draco_too_old)
    message(STATUS "AdapterAssetDraco is off by default: found Draco \"${_terreate_draco_version}\" is older than ${TERREATE_MINIMUM_DRACO_VERSION} (unbounded orientation count; see TERREATE_DRACO_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_DRACO
  "Build the optional Terreate Draco Adapter (decodes Draco-compressed meshes to Asset MeshData)"
  ${_terreate_adapter_asset_draco_default})
# The meshoptimizer Adapter (#476) decodes meshopt-compressed buffers (glTF EXT_meshopt_compression).
# Like Draco it is a compiled library: it is linked privately into the Adapter's static library
# and the installed package needs it again when the Adapter is requested (see
# TerreateConfig.cmake.in). Where it comes from, in order: the cache variable
# TERREATE_MESHOPT_DIR, the environment variable MESHOPT_DIR (the project devShell sets it; both
# name the directory that contains meshoptimizerConfig.cmake), then a standard
# find_package(meshoptimizer CONFIG) search (CMAKE_PREFIX_PATH, system prefixes). The first one
# that is set decides: a set but wrong value is an error, never a fall-through to another copy.
set(TERREATE_MESHOPT_DIR "" CACHE PATH
  "Directory that contains meshoptimizerConfig.cmake (AdapterAssetMeshopt build input)")
set(_terreate_meshopt_target "")
if(NOT "${TERREATE_MESHOPT_DIR}" STREQUAL "")
  set(_terreate_meshopt_source "TERREATE_MESHOPT_DIR")
  set(_terreate_meshopt_dir "${TERREATE_MESHOPT_DIR}")
elseif(DEFINED ENV{MESHOPT_DIR} AND NOT "$ENV{MESHOPT_DIR}" STREQUAL "")
  set(_terreate_meshopt_source "MESHOPT_DIR")
  set(_terreate_meshopt_dir "$ENV{MESHOPT_DIR}")
endif()
if(DEFINED _terreate_meshopt_dir)
  if(EXISTS "${_terreate_meshopt_dir}/meshoptimizerConfig.cmake")
    find_package(meshoptimizer CONFIG QUIET NO_DEFAULT_PATH PATHS "${_terreate_meshopt_dir}")
  else()
    set(_terreate_meshopt_invalid_source "${_terreate_meshopt_source}")
  endif()
else()
  find_package(meshoptimizer CONFIG QUIET)
endif()
if(TARGET meshoptimizer::meshoptimizer)
  set(_terreate_meshopt_target meshoptimizer::meshoptimizer)
endif()
# The Adapter requires meshoptimizer >= 1.2, the version it is tested with and the one the devShell
# and tools/fetch-deps.sh provide; older versions are not supported (Debian 13's 0.22 cannot even
# decode vertex format version 1). The version is the package version (meshoptimizer_VERSION, set
# by find_package) or, when the package has none, derived from MESHOPTIMIZER_VERSION (major * 1000
# + minor * 10) in meshoptimizer.h; a version that cannot be determined is refused too.
set(TERREATE_MINIMUM_MESHOPT_VERSION "1.2")
set(_terreate_meshopt_version "")
set(_terreate_meshopt_too_old FALSE)
if(NOT "${_terreate_meshopt_target}" STREQUAL "")
  if(DEFINED meshoptimizer_VERSION AND NOT "${meshoptimizer_VERSION}" STREQUAL "")
    set(_terreate_meshopt_version "${meshoptimizer_VERSION}")
  else()
    get_target_property(_terreate_meshopt_include_dirs ${_terreate_meshopt_target}
      INTERFACE_INCLUDE_DIRECTORIES)
    foreach(_terreate_meshopt_include_dir IN LISTS _terreate_meshopt_include_dirs)
      if(EXISTS "${_terreate_meshopt_include_dir}/meshoptimizer.h")
        file(STRINGS "${_terreate_meshopt_include_dir}/meshoptimizer.h"
          _terreate_meshopt_version_lines REGEX "^#define MESHOPTIMIZER_VERSION [0-9]+")
        foreach(_terreate_meshopt_version_line IN LISTS _terreate_meshopt_version_lines)
          if(_terreate_meshopt_version_line MATCHES "MESHOPTIMIZER_VERSION ([0-9]+)")
            math(EXPR _terreate_meshopt_major "${CMAKE_MATCH_1} / 1000")
            math(EXPR _terreate_meshopt_minor "(${CMAKE_MATCH_1} % 1000) / 10")
            set(_terreate_meshopt_version "${_terreate_meshopt_major}.${_terreate_meshopt_minor}")
          endif()
        endforeach()
        break()
      endif()
    endforeach()
  endif()
  if("${_terreate_meshopt_version}" STREQUAL "" OR
     "${_terreate_meshopt_version}" VERSION_LESS "${TERREATE_MINIMUM_MESHOPT_VERSION}")
    set(_terreate_meshopt_too_old TRUE)
  endif()
endif()
# On by default only when Asset is on and a sufficient meshoptimizer was found. Asking for it
# without Asset, without meshoptimizer or with a too old one is a configure error below, never a
# silent correction (the default only stays OFF).
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_meshopt_target}" STREQUAL "" AND
   NOT _terreate_meshopt_too_old)
  set(_terreate_adapter_asset_meshopt_default ON)
else()
  set(_terreate_adapter_asset_meshopt_default OFF)
  if(TERREATE_BUILD_ASSET AND _terreate_meshopt_too_old)
    message(STATUS "AdapterAssetMeshopt is off by default: found meshoptimizer \"${_terreate_meshopt_version}\" is older than ${TERREATE_MINIMUM_MESHOPT_VERSION} (see TERREATE_MESHOPT_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_MESHOPT
  "Build the optional Terreate meshoptimizer Adapter (decodes EXT_meshopt_compression buffers)"
  ${_terreate_adapter_asset_meshopt_default})
# The Basis Universal Adapter (#325) transcodes the Basis Universal data of a KTX2 file into a GPU
# block format the application chooses. Basis Universal installs no CMake package and is meant to
# be compiled into its user: the transcoder is two source files (transcoder/basisu_transcoder.cpp
# and, for Zstandard supercompression, zstd/zstddeclib.c) of its source tree. Like stb_image and
# cgltf, and unlike Draco and meshoptimizer, it is therefore compiled into the Adapter's static
# library from a source directory, and the installed package needs nothing from it again (see
# TerreateConfig.cmake.in). The directory is the root of a Basis Universal source tree (the one
# that contains transcoder/basisu_transcoder.cpp). Where it comes from, in order: the cache
# variable TERREATE_BASISU_DIR, the environment variable BASISU_DIR (the project devShell sets it).
# There is no search of system prefixes: the first one that is set decides, and a set but wrong
# value is an error, never a fall-through to another copy.
set(TERREATE_BASISU_DIR "" CACHE PATH
  "Root of a Basis Universal source tree (AdapterAssetBasisu build input)")
set(_terreate_basisu_dir "")
if(NOT "${TERREATE_BASISU_DIR}" STREQUAL "")
  set(_terreate_basisu_source "TERREATE_BASISU_DIR")
  set(_terreate_basisu_candidate "${TERREATE_BASISU_DIR}")
elseif(DEFINED ENV{BASISU_DIR} AND NOT "$ENV{BASISU_DIR}" STREQUAL "")
  set(_terreate_basisu_source "BASISU_DIR")
  set(_terreate_basisu_candidate "$ENV{BASISU_DIR}")
endif()
if(DEFINED _terreate_basisu_candidate)
  if(EXISTS "${_terreate_basisu_candidate}/transcoder/basisu_transcoder.cpp" AND
     EXISTS "${_terreate_basisu_candidate}/transcoder/basisu_transcoder_internal.h" AND
     EXISTS "${_terreate_basisu_candidate}/zstd/zstddeclib.c")
    set(_terreate_basisu_dir "${_terreate_basisu_candidate}")
  else()
    set(_terreate_basisu_invalid_source "${_terreate_basisu_source}")
  endif()
endif()
# The Adapter requires Basis Universal >= 2.50, the version it is tested with and the one the
# devShell and tools/fetch-deps.sh provide. The version is the string BASISD_VERSION_STRING ("02.50") in transcoder/basisu_transcoder_internal.h, which is what is read;
# a version that cannot be determined is refused too.
set(TERREATE_MINIMUM_BASISU_VERSION "2.50")
set(_terreate_basisu_version "")
set(_terreate_basisu_too_old FALSE)
if(NOT "${_terreate_basisu_dir}" STREQUAL "")
  file(STRINGS "${_terreate_basisu_dir}/transcoder/basisu_transcoder_internal.h"
    _terreate_basisu_version_lines REGEX "^#define BASISD_VERSION_STRING \"[0-9]+\\.[0-9]+\"")
  foreach(_terreate_basisu_version_line IN LISTS _terreate_basisu_version_lines)
    if(_terreate_basisu_version_line MATCHES "BASISD_VERSION_STRING \"([0-9]+)\\.([0-9]+)\"")
      # "02.50" is major 2, minor 50: strip the leading zeros so that CMake does not read octal.
      set(_terreate_basisu_major_text "${CMAKE_MATCH_1}")
      set(_terreate_basisu_minor_text "${CMAKE_MATCH_2}")
      string(REGEX REPLACE "^0+([0-9])" "\\1" _terreate_basisu_major "${_terreate_basisu_major_text}")
      string(REGEX REPLACE "^0+([0-9])" "\\1" _terreate_basisu_minor "${_terreate_basisu_minor_text}")
      set(_terreate_basisu_version "${_terreate_basisu_major}.${_terreate_basisu_minor}")
    endif()
  endforeach()
  if("${_terreate_basisu_version}" STREQUAL "" OR
     "${_terreate_basisu_version}" VERSION_LESS "${TERREATE_MINIMUM_BASISU_VERSION}")
    set(_terreate_basisu_too_old TRUE)
  endif()
endif()
# On by default only when Asset is on and a sufficient Basis Universal source tree was found.
# Asking for it without Asset, without the sources or with a too old tree is a configure error
# below, never a silent correction (the default only stays OFF).
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_basisu_dir}" STREQUAL "" AND
   NOT _terreate_basisu_too_old)
  set(_terreate_adapter_asset_basisu_default ON)
else()
  set(_terreate_adapter_asset_basisu_default OFF)
  if(TERREATE_BUILD_ASSET AND _terreate_basisu_too_old)
    message(STATUS "AdapterAssetBasisu is off by default: found Basis Universal \"${_terreate_basisu_version}\" is older than ${TERREATE_MINIMUM_BASISU_VERSION} (see TERREATE_BASISU_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_BASISU
  "Build the optional Terreate Basis Universal Adapter (transcodes KTX2 Basis data to a GPU block format)"
  ${_terreate_adapter_asset_basisu_default})
# The SPIR-V reflection Adapter (#262) reads the entry points, descriptor bindings, push constants,
# specialization constants and vertex inputs of a SPIR-V binary into Graphics' ShaderReflection.
# Its backend is SPIRV-Reflect (KhronosGroup, Apache-2.0): a small C library of one source file
# (spirv_reflect.c, which ships the SPIR-V definitions it needs in the same tree). It installs no
# CMake package outside the Vulkan SDK and is meant to be compiled into its user, so, like Basis
# Universal, stb_image and cgltf, it is compiled into the Adapter's static library from a source
# directory, and the installed package needs nothing from it again (see TerreateConfig.cmake.in).
# The directory is the root of a SPIRV-Reflect source tree (the one that contains spirv_reflect.c
# and spirv_reflect.h). Where it comes from, in order: the cache variable
# TERREATE_SPIRV_REFLECT_DIR, the environment variable SPIRV_REFLECT_DIR (the project devShell
# sets it). There is no search of system prefixes: the first one that is set decides, and a set
# but wrong value is an error, never a fall-through to another copy.
set(TERREATE_SPIRV_REFLECT_DIR "" CACHE PATH
  "Root of a SPIRV-Reflect source tree (AdapterGraphicsSpirvReflect build input)")
set(_terreate_spirv_reflect_dir "")
if(NOT "${TERREATE_SPIRV_REFLECT_DIR}" STREQUAL "")
  set(_terreate_spirv_reflect_source "TERREATE_SPIRV_REFLECT_DIR")
  set(_terreate_spirv_reflect_candidate "${TERREATE_SPIRV_REFLECT_DIR}")
elseif(DEFINED ENV{SPIRV_REFLECT_DIR} AND NOT "$ENV{SPIRV_REFLECT_DIR}" STREQUAL "")
  set(_terreate_spirv_reflect_source "SPIRV_REFLECT_DIR")
  set(_terreate_spirv_reflect_candidate "$ENV{SPIRV_REFLECT_DIR}")
endif()
if(DEFINED _terreate_spirv_reflect_candidate)
  if(EXISTS "${_terreate_spirv_reflect_candidate}/spirv_reflect.c" AND
     EXISTS "${_terreate_spirv_reflect_candidate}/spirv_reflect.h")
    set(_terreate_spirv_reflect_dir "${_terreate_spirv_reflect_candidate}")
  else()
    set(_terreate_spirv_reflect_invalid_source "${_terreate_spirv_reflect_source}")
  endif()
endif()
# The Adapter requires the SPIRV-Reflect of the release it is tested with and pinned to
# (Vulkan SDK 1.4.363.0) or newer, the one the devShell and tools/fetch-deps.sh provide. SPIRV-Reflect
# has no version number in its sources (the header's VERSION HISTORY stops at 1.0 of 2018), so the
# minimum is enforced as the API the Adapter uses: every name below must be declared in
# spirv_reflect.h. It is a proxy, not a version comparison: all of them are in the pinned release
# (the specialization constant ones, the youngest part of the API, only recently), and a tree that
# lacks any is refused; no older release was tested.
set(TERREATE_MINIMUM_SPIRV_REFLECT_RELEASE "vulkan-sdk-1.4.363.0")
set(_terreate_spirv_reflect_required_names
  "SPV_REFLECT_MODULE_FLAG_NO_COPY"
  "spvReflectCreateShaderModule2"
  "spvReflectEnumerateEntryPointPushConstantBlocks"
  "SPV_REFLECT_DECORATION_NON_READABLE"
  "SPV_REFLECT_SHADER_STAGE_MESH_BIT_EXT"
  "spec_constant_op_ids"
  "SpvReflectSpecializationConstant"
  "default_value_size"
  "SPV_REFLECT_RESULT_ERROR_SPIRV_MAX_RECURSIVE_EXCEEDED")
set(_terreate_spirv_reflect_missing_names "")
set(_terreate_spirv_reflect_too_old FALSE)
if(NOT "${_terreate_spirv_reflect_dir}" STREQUAL "")
  file(READ "${_terreate_spirv_reflect_dir}/spirv_reflect.h" _terreate_spirv_reflect_header)
  foreach(_terreate_spirv_reflect_name IN LISTS _terreate_spirv_reflect_required_names)
    string(FIND "${_terreate_spirv_reflect_header}" "${_terreate_spirv_reflect_name}"
      _terreate_spirv_reflect_position)
    if(_terreate_spirv_reflect_position EQUAL -1)
      list(APPEND _terreate_spirv_reflect_missing_names "${_terreate_spirv_reflect_name}")
    endif()
  endforeach()
  unset(_terreate_spirv_reflect_header)
  if(_terreate_spirv_reflect_missing_names)
    set(_terreate_spirv_reflect_too_old TRUE)
  endif()
endif()
# The same Adapter also needs the SPIRV-Tools validator. SPIRV-Reflect "assumes valid SPIR-V is being
# passed in" and crashes on truncated or mutated modules (also in its own clean-up after a failure),
# which the Adapter must not do with hostile input, so every module is validated before SPIRV-Reflect
# sees it. Unlike SPIRV-Reflect the validator is a large compiled library: it is an installed package
# (find_package(SPIRV-Tools CONFIG)) that the Adapter links, like Draco and meshoptimizer, and that the
# installed package finds again for this component only. Where it comes from, in order: the cache
# variable TERREATE_SPIRV_TOOLS_DIR, the environment variable SPIRV_TOOLS_DIR (the project devShell sets
# it; both name the directory that contains SPIRV-ToolsConfig.cmake), then a standard
# find_package(SPIRV-Tools CONFIG) search (CMAKE_PREFIX_PATH, system prefixes). The first one that is
# set decides; a set but wrong value is an error, never a fall-through to another copy.
set(TERREATE_SPIRV_TOOLS_DIR "" CACHE PATH
  "Directory that contains SPIRV-ToolsConfig.cmake (AdapterGraphicsSpirvReflect build input: the validator)")
set(_terreate_spirv_tools_target "")
if(NOT "${TERREATE_SPIRV_TOOLS_DIR}" STREQUAL "")
  set(_terreate_spirv_tools_source "TERREATE_SPIRV_TOOLS_DIR")
  set(_terreate_spirv_tools_dir "${TERREATE_SPIRV_TOOLS_DIR}")
elseif(DEFINED ENV{SPIRV_TOOLS_DIR} AND NOT "$ENV{SPIRV_TOOLS_DIR}" STREQUAL "")
  set(_terreate_spirv_tools_source "SPIRV_TOOLS_DIR")
  set(_terreate_spirv_tools_dir "$ENV{SPIRV_TOOLS_DIR}")
endif()
if(DEFINED _terreate_spirv_tools_dir)
  if(EXISTS "${_terreate_spirv_tools_dir}/SPIRV-ToolsConfig.cmake")
    find_package(SPIRV-Tools CONFIG QUIET NO_DEFAULT_PATH PATHS "${_terreate_spirv_tools_dir}")
  else()
    set(_terreate_spirv_tools_invalid_source "${_terreate_spirv_tools_source}")
  endif()
else()
  find_package(SPIRV-Tools CONFIG QUIET)
endif()
# The static library target (the package names it SPIRV-Tools-static; older packages SPIRV-Tools).
if(TARGET SPIRV-Tools-static)
  set(_terreate_spirv_tools_target SPIRV-Tools-static)
elseif(TARGET SPIRV-Tools)
  set(_terreate_spirv_tools_target SPIRV-Tools)
endif()
# SPIRV-Tools has no version in its package or its headers, so, like for SPIRV-Reflect, the minimum is
# the API the Adapter uses: libspirv.h must declare the SPIR-V 1.6 universal environment (the newest
# version Graphics' SpirvBinary accepts) and the validator options and entry point used. The version the
# Adapter is tested with and pinned to is the one of the devShell (1.4.363.0).
set(_terreate_spirv_tools_required_names
  "SPV_ENV_UNIVERSAL_1_6"
  "spvValidateWithOptions"
  "spvValidatorOptionsSetScalarBlockLayout")
set(_terreate_spirv_tools_missing_names "")
set(_terreate_spirv_tools_too_old FALSE)
if(NOT "${_terreate_spirv_tools_target}" STREQUAL "")
  get_target_property(_terreate_spirv_tools_include_dirs ${_terreate_spirv_tools_target}
    INTERFACE_INCLUDE_DIRECTORIES)
  set(_terreate_spirv_tools_header_text "")
  foreach(_terreate_spirv_tools_include_dir IN LISTS _terreate_spirv_tools_include_dirs)
    if(EXISTS "${_terreate_spirv_tools_include_dir}/spirv-tools/libspirv.h")
      file(READ "${_terreate_spirv_tools_include_dir}/spirv-tools/libspirv.h"
        _terreate_spirv_tools_header_text)
      break()
    endif()
  endforeach()
  foreach(_terreate_spirv_tools_name IN LISTS _terreate_spirv_tools_required_names)
    string(FIND "${_terreate_spirv_tools_header_text}" "${_terreate_spirv_tools_name}"
      _terreate_spirv_tools_position)
    if(_terreate_spirv_tools_position EQUAL -1)
      list(APPEND _terreate_spirv_tools_missing_names "${_terreate_spirv_tools_name}")
    endif()
  endforeach()
  unset(_terreate_spirv_tools_header_text)
  if(_terreate_spirv_tools_missing_names)
    set(_terreate_spirv_tools_too_old TRUE)
  endif()
endif()
# On by default only when Graphics is on and sufficient SPIRV-Reflect sources and a sufficient
# SPIRV-Tools were found. Asking for it without Graphics, without either, or with a too old one is a
# configure error below, never a silent correction (the default only stays OFF).
if(TERREATE_BUILD_GRAPHICS AND NOT "${_terreate_spirv_reflect_dir}" STREQUAL "" AND
   NOT _terreate_spirv_reflect_too_old AND NOT "${_terreate_spirv_tools_target}" STREQUAL "" AND
   NOT _terreate_spirv_tools_too_old)
  set(_terreate_adapter_graphics_spirv_reflect_default ON)
else()
  set(_terreate_adapter_graphics_spirv_reflect_default OFF)
  if(TERREATE_BUILD_GRAPHICS AND _terreate_spirv_reflect_too_old)
    message(STATUS "AdapterGraphicsSpirvReflect is off by default: the SPIRV-Reflect tree lacks ${_terreate_spirv_reflect_missing_names} (needs ${TERREATE_MINIMUM_SPIRV_REFLECT_RELEASE} or newer; see TERREATE_SPIRV_REFLECT_DIR)")
  endif()
  if(TERREATE_BUILD_GRAPHICS AND _terreate_spirv_tools_too_old)
    message(STATUS "AdapterGraphicsSpirvReflect is off by default: the SPIRV-Tools headers lack ${_terreate_spirv_tools_missing_names} (see TERREATE_SPIRV_TOOLS_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT
  "Build the optional Terreate SPIR-V reflection Adapter (entry points, bindings, push constants, specialization constants, vertex inputs)"
  ${_terreate_adapter_graphics_spirv_reflect_default})

# The shader compiler Adapter (#521) is the first real backend of Graphics' shader compiler
# contract (#261). Its backend is shaderc (Google, Apache-2.0): a compiled library that the Adapter
# links PRIVATELY (no public header includes a shaderc header, and the Adapter is the only
# component that owns it). shaderc publishes NO CMake package (verified on nixpkgs 2026.1 and on
# Debian 13 libshaderc-dev 2025.2-1: only shaderc.pc, headers and libraries), so it is found by
# files, like cgltf and stb, never by find_package: the headers (shaderc/shaderc.hpp) and the shared
# library (libshaderc_shared on nixpkgs, libshaderc on Debian). Where it comes from, in order: the
# cache variable TERREATE_SHADERC_DIR, the environment variable SHADERC_DIR (the project devShell
# sets it): the ROOT of an installation that holds include/shaderc/shaderc.hpp and the library
# below lib (lib64, lib/<multiarch>); then the standard search of the compiler and CMAKE_PREFIX_PATH
# (Debian's /usr). The first one that is set decides; a set but unusable value is an error when the
# Adapter is asked for, never a fall-through to another location.
#
# shaderc has no version macro and no usable version at run time (Debian's shaderc.pc says 2023.8.1
# for the 2025.2-1 package), so, like for SPIRV-Tools, the minimum is an API proxy: the Adapter is
# built and tested with shaderc 2025.2 (Debian 13) and 2026.1 (nixpkgs); the oldest one tested, 2025.2,
# is the minimum. The names below are the ones the Adapter uses that a release without the Vulkan 1.4
# environment (added after 2023) does not declare; the headers of the two tested releases differ only
# in shaderc_compile_options_set_max_id_bound, which the Adapter does not use.
set(TERREATE_SHADERC_DIR "" CACHE PATH
  "Root of a shaderc installation: include/shaderc/shaderc.hpp and the shared library below lib (AdapterGraphicsShaderc build input)")
set(TERREATE_MINIMUM_SHADERC_RELEASE "2025.2")
set(_terreate_shaderc_include_dir "")
set(_terreate_shaderc_library "")
set(_terreate_shaderc_invalid_source "")
set(_terreate_shaderc_required_names
  "shaderc_env_version_vulkan_1_4"
  "shaderc_spirv_version_1_6"
  "shaderc_mesh_shader"
  "shaderc_callable_shader"
  "shaderc_compile_options_set_nan_clamp"
  "shaderc_compile_options_set_vulkan_rules_relaxed"
  "shaderc_compile_options_set_include_callbacks"
  "shaderc_get_spv_version"
  "IncluderInterface")
set(_terreate_shaderc_missing_names "")
set(_terreate_shaderc_too_old FALSE)
set(_terreate_shaderc_root "")
set(_terreate_shaderc_root_source "")
if(NOT "${TERREATE_SHADERC_DIR}" STREQUAL "")
  set(_terreate_shaderc_root_source "TERREATE_SHADERC_DIR")
  set(_terreate_shaderc_root "${TERREATE_SHADERC_DIR}")
elseif(DEFINED ENV{SHADERC_DIR} AND NOT "$ENV{SHADERC_DIR}" STREQUAL "")
  set(_terreate_shaderc_root_source "SHADERC_DIR")
  set(_terreate_shaderc_root "$ENV{SHADERC_DIR}")
endif()
if(NOT "${_terreate_shaderc_root}" STREQUAL "")
  if(EXISTS "${_terreate_shaderc_root}/include/shaderc/shaderc.hpp")
    set(_terreate_shaderc_include_dir "${_terreate_shaderc_root}/include")
    find_library(_terreate_shaderc_library_candidate NAMES shaderc_shared shaderc
      HINTS "${_terreate_shaderc_root}" PATH_SUFFIXES lib lib64 "lib/${CMAKE_LIBRARY_ARCHITECTURE}"
      NO_DEFAULT_PATH NO_CACHE)
  else()
    set(_terreate_shaderc_invalid_source "${_terreate_shaderc_root_source}")
  endif()
else()
  find_path(_terreate_shaderc_include_dir_candidate NAMES shaderc/shaderc.hpp NO_CACHE)
  find_library(_terreate_shaderc_library_candidate NAMES shaderc_shared shaderc NO_CACHE)
  if(_terreate_shaderc_include_dir_candidate)
    set(_terreate_shaderc_include_dir "${_terreate_shaderc_include_dir_candidate}")
  endif()
endif()
if(_terreate_shaderc_library_candidate)
  set(_terreate_shaderc_library "${_terreate_shaderc_library_candidate}")
endif()
# Only the shared library is self-contained (libshaderc.a needs libshaderc_util.a): a static archive
# of that name is not accepted.
if(_terreate_shaderc_library MATCHES "\\.a$")
  set(_terreate_shaderc_library "")
endif()
if(NOT "${_terreate_shaderc_include_dir}" STREQUAL "" AND
   NOT "${_terreate_shaderc_library}" STREQUAL "")
  set(_terreate_shaderc_header_text "")
  foreach(_terreate_shaderc_header IN ITEMS shaderc.h env.h shaderc.hpp)
    if(EXISTS "${_terreate_shaderc_include_dir}/shaderc/${_terreate_shaderc_header}")
      file(READ "${_terreate_shaderc_include_dir}/shaderc/${_terreate_shaderc_header}"
        _terreate_shaderc_one_header)
      string(APPEND _terreate_shaderc_header_text "${_terreate_shaderc_one_header}")
    endif()
  endforeach()
  unset(_terreate_shaderc_one_header)
  foreach(_terreate_shaderc_name IN LISTS _terreate_shaderc_required_names)
    string(FIND "${_terreate_shaderc_header_text}" "${_terreate_shaderc_name}"
      _terreate_shaderc_position)
    if(_terreate_shaderc_position EQUAL -1)
      list(APPEND _terreate_shaderc_missing_names "${_terreate_shaderc_name}")
    endif()
  endforeach()
  unset(_terreate_shaderc_header_text)
  if(_terreate_shaderc_missing_names)
    set(_terreate_shaderc_too_old TRUE)
  endif()
endif()
# On by default only when Graphics is on and a sufficient shaderc was found. Asking for it without
# Graphics, without shaderc or with a too old one is a configure error below, never a silent
# correction (the default only stays OFF).
if(TERREATE_BUILD_GRAPHICS AND NOT "${_terreate_shaderc_include_dir}" STREQUAL "" AND
   NOT "${_terreate_shaderc_library}" STREQUAL "" AND NOT _terreate_shaderc_too_old)
  set(_terreate_adapter_graphics_shaderc_default ON)
else()
  set(_terreate_adapter_graphics_shaderc_default OFF)
  if(TERREATE_BUILD_GRAPHICS AND _terreate_shaderc_too_old)
    message(STATUS "AdapterGraphicsShaderc is off by default: the shaderc headers lack ${_terreate_shaderc_missing_names} (needs shaderc ${TERREATE_MINIMUM_SHADERC_RELEASE} or newer; see TERREATE_SHADERC_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC
  "Build the optional Terreate shaderc shader compiler Adapter (GLSL/HLSL to SPIR-V behind Graphics' compiler contract)"
  ${_terreate_adapter_graphics_shaderc_default})

# The FreeType Adapter (#527) opens font files (TrueType and OpenType/TrueType collections) from
# memory behind Asset's font contracts. Its backend is FreeType (FTL, or GPLv2: this project uses it
# under the FreeType License), a compiled library that the Adapter links PRIVATELY (no public header
# includes a FreeType header, and the Adapter is the only component that owns it). FreeType is NOT
# bundled. Its CMake package (FreetypeConfig.cmake) is not always installed and pulls in transitive
# targets, so, like shaderc, it is found by files, never by find_package: the headers (below
# include/freetype2: ft2build.h and freetype/freetype.h) and the SHARED library libfreetype. Where it
# comes from, in order: the cache variable TERREATE_FREETYPE_DIR, the environment variable
# FREETYPE_DIR (the project devShell sets it): the ROOT of an installation that holds
# include/freetype2/freetype/freetype.h and the library below lib (lib64, lib/<multiarch>); then the
# standard search of the compiler and CMAKE_PREFIX_PATH (Debian's /usr). The first one that is set
# decides; a set but unusable value is an error when the Adapter is asked for, never a fall-through
# to another location. A static libfreetype.a alone is "not found" (its own dependencies, zlib,
# bzip2, brotli, libpng, would have to be linked by name).
#
# The version is read from the FREETYPE_MAJOR/MINOR/PATCH macros of freetype/freetype.h: the
# pkg-config Version of FreeType is a libtool number (Debian 13's 2.13.3 says 26.2.20), not a
# release. The Adapter is built and tested with FreeType 2.13.3 (Debian 13) and 2.14.3 (nixpkgs);
# the oldest one tested, 2.13.3, is the minimum. A header that has no readable version is refused.
set(TERREATE_FREETYPE_DIR "" CACHE PATH
  "Root of a FreeType installation: include/freetype2/freetype/freetype.h and the shared library below lib (AdapterAssetFreetype build input)")
set(TERREATE_MINIMUM_FREETYPE_VERSION "2.13.3")
set(_terreate_freetype_include_dir "")
set(_terreate_freetype_library "")
set(_terreate_freetype_invalid_source "")
set(_terreate_freetype_root "")
set(_terreate_freetype_root_source "")
set(_terreate_freetype_version "")
set(_terreate_freetype_too_old FALSE)
if(NOT "${TERREATE_FREETYPE_DIR}" STREQUAL "")
  set(_terreate_freetype_root_source "TERREATE_FREETYPE_DIR")
  set(_terreate_freetype_root "${TERREATE_FREETYPE_DIR}")
elseif(DEFINED ENV{FREETYPE_DIR} AND NOT "$ENV{FREETYPE_DIR}" STREQUAL "")
  set(_terreate_freetype_root_source "FREETYPE_DIR")
  set(_terreate_freetype_root "$ENV{FREETYPE_DIR}")
endif()
if(NOT "${_terreate_freetype_root}" STREQUAL "")
  if(EXISTS "${_terreate_freetype_root}/include/freetype2/freetype/freetype.h")
    set(_terreate_freetype_include_dir "${_terreate_freetype_root}/include/freetype2")
    find_library(_terreate_freetype_library_candidate NAMES freetype
      HINTS "${_terreate_freetype_root}" PATH_SUFFIXES lib lib64 "lib/${CMAKE_LIBRARY_ARCHITECTURE}"
      NO_DEFAULT_PATH NO_CACHE)
  else()
    set(_terreate_freetype_invalid_source "${_terreate_freetype_root_source}")
  endif()
else()
  find_path(_terreate_freetype_include_dir_candidate NAMES freetype/freetype.h
    PATH_SUFFIXES freetype2 NO_CACHE)
  find_library(_terreate_freetype_library_candidate NAMES freetype NO_CACHE)
  if(_terreate_freetype_include_dir_candidate)
    set(_terreate_freetype_include_dir "${_terreate_freetype_include_dir_candidate}")
  endif()
endif()
if(_terreate_freetype_library_candidate)
  set(_terreate_freetype_library "${_terreate_freetype_library_candidate}")
endif()
# Only the shared library is accepted: a static archive of that name is "not found".
if(_terreate_freetype_library MATCHES "\\.a$")
  set(_terreate_freetype_library "")
endif()
if(NOT "${_terreate_freetype_include_dir}" STREQUAL "" AND
   NOT "${_terreate_freetype_library}" STREQUAL "")
  set(_terreate_freetype_parts "")
  foreach(_terreate_freetype_part IN ITEMS MAJOR MINOR PATCH)
    set(_terreate_freetype_part_value "")
    if(EXISTS "${_terreate_freetype_include_dir}/freetype/freetype.h")
      file(STRINGS "${_terreate_freetype_include_dir}/freetype/freetype.h"
        _terreate_freetype_part_lines REGEX "^#[ \t]*define[ \t]+FREETYPE_${_terreate_freetype_part}[ \t]+[0-9]+")
      if(_terreate_freetype_part_lines MATCHES "FREETYPE_${_terreate_freetype_part}[ \t]+([0-9]+)")
        set(_terreate_freetype_part_value "${CMAKE_MATCH_1}")
      endif()
    endif()
    list(APPEND _terreate_freetype_parts "${_terreate_freetype_part_value}")
  endforeach()
  unset(_terreate_freetype_part)
  unset(_terreate_freetype_part_value)
  unset(_terreate_freetype_part_lines)
  if("" IN_LIST _terreate_freetype_parts)
    set(_terreate_freetype_too_old TRUE)
  else()
    list(JOIN _terreate_freetype_parts "." _terreate_freetype_version)
    if("${_terreate_freetype_version}" VERSION_LESS "${TERREATE_MINIMUM_FREETYPE_VERSION}")
      set(_terreate_freetype_too_old TRUE)
    endif()
  endif()
  unset(_terreate_freetype_parts)
endif()
# On by default only when Asset is on and a sufficient FreeType was found. Asking for it without
# Asset, without FreeType or with a too old one is a configure error below, never a silent
# correction (the default only stays OFF).
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_freetype_include_dir}" STREQUAL "" AND
   NOT "${_terreate_freetype_library}" STREQUAL "" AND NOT _terreate_freetype_too_old)
  set(_terreate_adapter_asset_freetype_default ON)
else()
  set(_terreate_adapter_asset_freetype_default OFF)
  if(TERREATE_BUILD_ASSET AND _terreate_freetype_too_old)
    message(STATUS "AdapterAssetFreetype is off by default: found FreeType \"${_terreate_freetype_version}\" is older than ${TERREATE_MINIMUM_FREETYPE_VERSION} or has no readable version (see TERREATE_FREETYPE_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE
  "Build the optional Terreate FreeType Adapter (opens TrueType/OpenType font faces from memory behind Asset's font contracts)"
  ${_terreate_adapter_asset_freetype_default})

# The HarfBuzz Adapter (#301 part 5) shapes text behind Asset's ShaperView. Its backend is HarfBuzz
# (MIT), a compiled library the Adapter links PRIVATELY (no public header includes a HarfBuzz
# header, and the Adapter is the only component that owns it). HarfBuzz is NOT bundled and is found
# by files like FreeType (never by find_package, whose package is not always installed): the headers
# (include/harfbuzz/hb.h) and the SHARED library libharfbuzz. Where it comes from, in order: the
# cache variable TERREATE_HARFBUZZ_DIR, the environment variable HARFBUZZ_DIR (the project devShell
# sets it): the ROOT of an installation; then the standard search of the compiler and
# CMAKE_PREFIX_PATH (Debian's /usr). The first one that is set decides; a set but unusable value is
# an error when the Adapter is asked for, never a fall-through. A static libharfbuzz.a alone is
# "not found" (its C++ runtime and optional dependencies would have to be linked by name).
#
# The version is read from the HB_VERSION_MAJOR/MINOR/MICRO macros of harfbuzz/hb-version.h. The
# Adapter is built and tested with HarfBuzz 13.2.1 (nixpkgs), which is the minimum: older releases
# were not run. Debian 13's 10.2.0 is therefore too old, and the Adapter is off there unless a
# newer HarfBuzz is given with TERREATE_HARFBUZZ_DIR (docs/architecture/asset_harfbuzz.md). A
# header that has no readable version is refused.
set(TERREATE_HARFBUZZ_DIR "" CACHE PATH
  "Root of a HarfBuzz installation: include/harfbuzz/hb.h and the shared library below lib (AdapterAssetHarfbuzz build input)")
set(TERREATE_MINIMUM_HARFBUZZ_VERSION "13.2.1")
set(_terreate_harfbuzz_include_dir "")
set(_terreate_harfbuzz_library "")
set(_terreate_harfbuzz_invalid_source "")
set(_terreate_harfbuzz_root "")
set(_terreate_harfbuzz_root_source "")
set(_terreate_harfbuzz_version "")
set(_terreate_harfbuzz_too_old FALSE)
if(NOT "${TERREATE_HARFBUZZ_DIR}" STREQUAL "")
  set(_terreate_harfbuzz_root_source "TERREATE_HARFBUZZ_DIR")
  set(_terreate_harfbuzz_root "${TERREATE_HARFBUZZ_DIR}")
elseif(DEFINED ENV{HARFBUZZ_DIR} AND NOT "$ENV{HARFBUZZ_DIR}" STREQUAL "")
  set(_terreate_harfbuzz_root_source "HARFBUZZ_DIR")
  set(_terreate_harfbuzz_root "$ENV{HARFBUZZ_DIR}")
endif()
if(NOT "${_terreate_harfbuzz_root}" STREQUAL "")
  if(EXISTS "${_terreate_harfbuzz_root}/include/harfbuzz/hb.h")
    set(_terreate_harfbuzz_include_dir "${_terreate_harfbuzz_root}/include/harfbuzz")
    find_library(_terreate_harfbuzz_library_candidate NAMES harfbuzz
      HINTS "${_terreate_harfbuzz_root}" PATH_SUFFIXES lib lib64 "lib/${CMAKE_LIBRARY_ARCHITECTURE}"
      NO_DEFAULT_PATH NO_CACHE)
  else()
    set(_terreate_harfbuzz_invalid_source "${_terreate_harfbuzz_root_source}")
  endif()
else()
  find_path(_terreate_harfbuzz_include_dir_candidate NAMES hb.h
    PATH_SUFFIXES harfbuzz NO_CACHE)
  find_library(_terreate_harfbuzz_library_candidate NAMES harfbuzz NO_CACHE)
  if(_terreate_harfbuzz_include_dir_candidate)
    set(_terreate_harfbuzz_include_dir "${_terreate_harfbuzz_include_dir_candidate}")
  endif()
endif()
if(_terreate_harfbuzz_library_candidate)
  set(_terreate_harfbuzz_library "${_terreate_harfbuzz_library_candidate}")
endif()
if(_terreate_harfbuzz_library MATCHES "\\.a$")
  set(_terreate_harfbuzz_library "")
endif()
if(NOT "${_terreate_harfbuzz_include_dir}" STREQUAL "" AND
   NOT "${_terreate_harfbuzz_library}" STREQUAL "")
  set(_terreate_harfbuzz_parts "")
  foreach(_terreate_harfbuzz_part IN ITEMS MAJOR MINOR MICRO)
    set(_terreate_harfbuzz_part_value "")
    if(EXISTS "${_terreate_harfbuzz_include_dir}/hb-version.h")
      file(STRINGS "${_terreate_harfbuzz_include_dir}/hb-version.h"
        _terreate_harfbuzz_part_lines REGEX "^#[ \t]*define[ \t]+HB_VERSION_${_terreate_harfbuzz_part}[ \t]+[0-9]+")
      if(_terreate_harfbuzz_part_lines MATCHES "HB_VERSION_${_terreate_harfbuzz_part}[ \t]+([0-9]+)")
        set(_terreate_harfbuzz_part_value "${CMAKE_MATCH_1}")
      endif()
    endif()
    list(APPEND _terreate_harfbuzz_parts "${_terreate_harfbuzz_part_value}")
  endforeach()
  unset(_terreate_harfbuzz_part)
  unset(_terreate_harfbuzz_part_value)
  unset(_terreate_harfbuzz_part_lines)
  if("" IN_LIST _terreate_harfbuzz_parts)
    set(_terreate_harfbuzz_too_old TRUE)
  else()
    list(JOIN _terreate_harfbuzz_parts "." _terreate_harfbuzz_version)
    if("${_terreate_harfbuzz_version}" VERSION_LESS "${TERREATE_MINIMUM_HARFBUZZ_VERSION}")
      set(_terreate_harfbuzz_too_old TRUE)
    endif()
  endif()
  unset(_terreate_harfbuzz_parts)
endif()
# On by default only when Asset is on and a sufficient HarfBuzz was found. Asking for it without
# Asset, without HarfBuzz or with a too old one is a configure error below, never a silent
# downgrade.
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_harfbuzz_include_dir}" STREQUAL "" AND
   NOT "${_terreate_harfbuzz_library}" STREQUAL "" AND NOT _terreate_harfbuzz_too_old)
  set(_terreate_adapter_asset_harfbuzz_default ON)
else()
  set(_terreate_adapter_asset_harfbuzz_default OFF)
  if(TERREATE_BUILD_ASSET AND _terreate_harfbuzz_too_old)
    message(STATUS "AdapterAssetHarfbuzz is off by default: found HarfBuzz \"${_terreate_harfbuzz_version}\" is older than ${TERREATE_MINIMUM_HARFBUZZ_VERSION} or has no readable version (see TERREATE_HARFBUZZ_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ
  "Build the optional Terreate HarfBuzz Adapter (a ShaperView over HarfBuzz for Asset's text shaping contract)"
  ${_terreate_adapter_asset_harfbuzz_default})
# The ICU Adapter (#561) makes UAX #14 line break opportunities for Asset's BreakOpportunity list.
# Its backend is ICU4C (Unicode License v3), a compiled library the Adapter links PRIVATELY (no
# public header includes an ICU header, and the Adapter is the only component that owns it; the
# bidi stage of #560 is meant to join it). ICU is NOT bundled and is found by files like HarfBuzz
# (never by find_package or pkg-config, which not every installation provides): the headers
# (include/unicode/ubrk.h) and the SHARED library libicuuc (the common library, which holds the
# break iterators; its data library libicudata is a dependency of it). Where it comes from, in
# order: the cache variable TERREATE_ICU_DIR, the environment variable ICU_DIR (the project
# devShell sets it): the ROOT of an installation; then the standard search of the compiler and
# CMAKE_PREFIX_PATH (Debian's /usr). The first one that is set decides; a set but unusable value
# is an error when the Adapter is asked for, never a fall-through. A static libicuuc.a alone is
# "not found" (its data and C++ runtime would have to be linked by name).
#
# The version is read from the U_ICU_VERSION_MAJOR_NUM/MINOR_NUM macros of unicode/uvernum.h. The
# Adapter is built and tested with ICU 78.3 (nixpkgs; Unicode 17.0), which is the minimum: older
# releases were not run. Debian 13's 76.1 is therefore below the minimum, and the Adapter is off
# there unless a sufficient ICU is given with TERREATE_ICU_DIR (docs/architecture/asset_icu.md).
# A header that has no readable version is refused.
set(TERREATE_ICU_DIR "" CACHE PATH
  "Root of an ICU installation: include/unicode/ubrk.h and the shared library libicuuc below lib (AdapterAssetIcu build input)")
set(TERREATE_MINIMUM_ICU_VERSION "78.3")
set(_terreate_icu_include_dir "")
set(_terreate_icu_library "")
set(_terreate_icu_invalid_source "")
set(_terreate_icu_root "")
set(_terreate_icu_root_source "")
set(_terreate_icu_version "")
set(_terreate_icu_too_old FALSE)
if(NOT "${TERREATE_ICU_DIR}" STREQUAL "")
  set(_terreate_icu_root_source "TERREATE_ICU_DIR")
  set(_terreate_icu_root "${TERREATE_ICU_DIR}")
elseif(DEFINED ENV{ICU_DIR} AND NOT "$ENV{ICU_DIR}" STREQUAL "")
  set(_terreate_icu_root_source "ICU_DIR")
  set(_terreate_icu_root "$ENV{ICU_DIR}")
endif()
if(NOT "${_terreate_icu_root}" STREQUAL "")
  if(EXISTS "${_terreate_icu_root}/include/unicode/ubrk.h")
    set(_terreate_icu_include_dir "${_terreate_icu_root}/include")
    find_library(_terreate_icu_library_candidate NAMES icuuc
      HINTS "${_terreate_icu_root}" PATH_SUFFIXES lib lib64 "lib/${CMAKE_LIBRARY_ARCHITECTURE}"
      NO_DEFAULT_PATH NO_CACHE)
  else()
    set(_terreate_icu_invalid_source "${_terreate_icu_root_source}")
  endif()
else()
  find_path(_terreate_icu_include_dir_candidate NAMES unicode/ubrk.h NO_CACHE)
  find_library(_terreate_icu_library_candidate NAMES icuuc NO_CACHE)
  if(_terreate_icu_include_dir_candidate)
    set(_terreate_icu_include_dir "${_terreate_icu_include_dir_candidate}")
  endif()
endif()
if(_terreate_icu_library_candidate)
  set(_terreate_icu_library "${_terreate_icu_library_candidate}")
endif()
if(_terreate_icu_library MATCHES "\\.a$")
  set(_terreate_icu_library "")
endif()
if(NOT "${_terreate_icu_include_dir}" STREQUAL "" AND
   NOT "${_terreate_icu_library}" STREQUAL "")
  set(_terreate_icu_parts "")
  foreach(_terreate_icu_part IN ITEMS MAJOR MINOR)
    set(_terreate_icu_part_value "")
    if(EXISTS "${_terreate_icu_include_dir}/unicode/uvernum.h")
      file(STRINGS "${_terreate_icu_include_dir}/unicode/uvernum.h"
        _terreate_icu_part_lines REGEX "^#[ \t]*define[ \t]+U_ICU_VERSION_${_terreate_icu_part}_NUM[ \t]+[0-9]+")
      if(_terreate_icu_part_lines MATCHES "U_ICU_VERSION_${_terreate_icu_part}_NUM[ \t]+([0-9]+)")
        set(_terreate_icu_part_value "${CMAKE_MATCH_1}")
      endif()
    endif()
    list(APPEND _terreate_icu_parts "${_terreate_icu_part_value}")
  endforeach()
  unset(_terreate_icu_part)
  unset(_terreate_icu_part_value)
  unset(_terreate_icu_part_lines)
  if("" IN_LIST _terreate_icu_parts)
    set(_terreate_icu_too_old TRUE)
  else()
    list(JOIN _terreate_icu_parts "." _terreate_icu_version)
    if("${_terreate_icu_version}" VERSION_LESS "${TERREATE_MINIMUM_ICU_VERSION}")
      set(_terreate_icu_too_old TRUE)
    endif()
  endif()
  if(NOT _terreate_icu_too_old)
    list(GET _terreate_icu_parts 0 TERREATE_BUILT_ICU_MAJOR)
  endif()
  unset(_terreate_icu_parts)
endif()
# On by default only when Asset is on and a sufficient ICU was found. Asking for it without Asset,
# without ICU or with a too old one is a configure error below, never a silent downgrade.
if(TERREATE_BUILD_ASSET AND NOT "${_terreate_icu_include_dir}" STREQUAL "" AND
   NOT "${_terreate_icu_library}" STREQUAL "" AND NOT _terreate_icu_too_old)
  set(_terreate_adapter_asset_icu_default ON)
else()
  set(_terreate_adapter_asset_icu_default OFF)
  if(TERREATE_BUILD_ASSET AND _terreate_icu_too_old)
    message(STATUS "AdapterAssetIcu is off by default: found ICU \"${_terreate_icu_version}\" is older than ${TERREATE_MINIMUM_ICU_VERSION} or has no readable version (see TERREATE_ICU_DIR)")
  endif()
endif()
option(TERREATE_BUILD_ADAPTER_ASSET_ICU
  "Build the optional Terreate ICU Adapter (UAX #14 line break opportunities for Asset's text layout contract)"
  ${_terreate_adapter_asset_icu_default})
# The tests (and the CTests of the examples) are built only when Terreate is the top-level
# project: on by default there, so the gate compiles them, and off by default when Terreate is
# added as a subdirectory (add_subdirectory, FetchContent), where they are never built. A
# top-level build that only installs the package (the flake's packages) turns them off.
option(TERREATE_BUILD_TESTS
  "Build the Terreate tests (top-level project only)" ${PROJECT_IS_TOP_LEVEL})
# The examples use the Integration and follow its actual setting by default (so
# the gate compiles them, and turning the Integration off turns them off); they
# are not installed. They are registered as CTests, so they also follow
# TERREATE_BUILD_TESTS. Asking for them without the Integration or without the
# tests is a configure error below.
if(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS AND TERREATE_BUILD_TESTS)
  set(_terreate_examples_default ON)
else()
  set(_terreate_examples_default OFF)
endif()
option(TERREATE_BUILD_EXAMPLES
  "Build the Terreate examples (needs the Platform-Graphics Integration and TERREATE_BUILD_TESTS)"
  ${_terreate_examples_default})

# API reference generation (#360): documentation tooling only, never installed or
# exported, so no package consumer receives a docs dependency. Off by default; the
# development preset turns it on. Asking for it without doxygen is a configure error.
option(TERREATE_BUILD_DOCS
  "Build the Terreate API reference with Doxygen (development only)" OFF)

set(TERREATE_MINIMUM_VULKAN_API_VERSION "1.3")

# The directory that contains vulkan/vulkan.hpp and vulkan/vulkan_raii.hpp
# (Vulkan-Hpp).  It is always given explicitly, never searched for: in order, the
# cache variable TERREATE_VULKAN_HEADERS_INCLUDE_DIR (for builds outside Nix, for
# example -DTERREATE_VULKAN_HEADERS_INCLUDE_DIR=/usr/include on Debian), then the
# environment variable VULKAN_HEADERS_INCLUDE (the project devShell sets it).  The
# first one that is set decides; a set but incomplete value is an error below, never
# a fall-through to another directory.
set(TERREATE_VULKAN_HEADERS_INCLUDE_DIR "" CACHE PATH
  "Directory that contains vulkan/vulkan.hpp and vulkan/vulkan_raii.hpp (Vulkan-Hpp); wins over the environment variable VULKAN_HEADERS_INCLUDE")
set(_terreate_vulkan_headers_include_dir "")
set(_terreate_vulkan_headers_include_source "")
if(NOT "${TERREATE_VULKAN_HEADERS_INCLUDE_DIR}" STREQUAL "")
  set(_terreate_vulkan_headers_include_source "TERREATE_VULKAN_HEADERS_INCLUDE_DIR")
  set(_terreate_vulkan_headers_include_dir "${TERREATE_VULKAN_HEADERS_INCLUDE_DIR}")
elseif(DEFINED ENV{VULKAN_HEADERS_INCLUDE} AND
       NOT "$ENV{VULKAN_HEADERS_INCLUDE}" STREQUAL "")
  set(_terreate_vulkan_headers_include_source "VULKAN_HEADERS_INCLUDE")
  set(_terreate_vulkan_headers_include_dir "$ENV{VULKAN_HEADERS_INCLUDE}")
endif()

# Keep the explicit Hpp root available when Terreate is added as a source
# subdirectory.  The Graphics target publishes this same value through its
# BUILD_INTERFACE; the top-level path is validated below before any target is
# created, while the source-subdirectory path is validated by Graphics' probe.
if(TERREATE_BUILD_GRAPHICS AND
   NOT "${_terreate_vulkan_headers_include_dir}" STREQUAL "")
  set(PROJECT_VULKAN_HPP_INCLUDE_DIR "${_terreate_vulkan_headers_include_dir}")
endif()

# Check the header-only part of Vulkan before any Graphics source is compiled.
# FindVulkan is intentionally not used for this check: a loader-only package
# can provide Vulkan::Vulkan while omitting Vulkan-Hpp entirely.
function(terreate_vulkan_headers_legacy include_directory result_variable)
  set(_satisfies FALSE)
  set(_has_version_header FALSE)
  set(_has_required_api FALSE)

  if(EXISTS "${include_directory}/vulkan/vulkan_raii.hpp")
    foreach(_vulkan_header IN ITEMS
        "${include_directory}/vulkan/vulkan_core.h"
        "${include_directory}/vulkan/vulkan.hpp"
        "${include_directory}/vulkan/vulkan_raii.hpp")
      if(EXISTS "${_vulkan_header}")
        if(NOT "${_vulkan_header}" MATCHES "/vulkan_raii\\.hpp$")
          set(_has_version_header TRUE)
        endif()
        file(STRINGS "${_vulkan_header}" _vulkan_version_lines
          REGEX "VK_API_VERSION_1_3|VK_HEADER_VERSION_COMPLETE")
        foreach(_vulkan_version_line IN LISTS _vulkan_version_lines)
          if(_vulkan_version_line MATCHES
             "#[ \t]*define[ \t]+VK_API_VERSION_1_3([ \t]|$)")
            set(_has_required_api TRUE)
          elseif(_vulkan_version_line MATCHES
                 "VK_MAKE_API_VERSION\\([^,]*,[ \t]*([0-9]+),[ \t]*([0-9]+),")
            if("${CMAKE_MATCH_1}.${CMAKE_MATCH_2}" VERSION_GREATER_EQUAL
               "${TERREATE_MINIMUM_VULKAN_API_VERSION}")
              set(_has_required_api TRUE)
            endif()
          endif()
        endforeach()
      endif()
    endforeach()

    # A config-package fixture may expose the RAII header without shipping the
    # complete Vulkan C header set.  In that case the package's declared
    # version is the only trustworthy version evidence available.
    if(NOT _has_version_header AND DEFINED Vulkan_VERSION AND
       NOT "${Vulkan_VERSION}" STREQUAL "" AND
       NOT "${Vulkan_VERSION}" MATCHES "-NOTFOUND$" AND
       NOT "${Vulkan_VERSION}" VERSION_LESS
           "${TERREATE_MINIMUM_VULKAN_API_VERSION}")
      set(_has_required_api TRUE)
    endif()
  endif()

  if(_has_required_api)
    set(_satisfies TRUE)
  endif()
  set(${result_variable} "${_satisfies}" PARENT_SCOPE)
endfunction()

function(terreate_vulkan_headers_complete include_directory result_variable)
  set(_satisfies FALSE)
  set(_core_header "${include_directory}/vulkan/vulkan_core.h")
  set(_hpp_header "${include_directory}/vulkan/vulkan.hpp")
  set(_raii_header "${include_directory}/vulkan/vulkan_raii.hpp")

  if(EXISTS "${_core_header}" AND EXISTS "${_hpp_header}" AND
     EXISTS "${_raii_header}")
    file(READ "${_core_header}" _core_contents)
    file(READ "${_raii_header}" _raii_contents)
    set(_hpp_contents)
    foreach(_hpp_declaration_header IN ITEMS
        "${_hpp_header}"
        "${include_directory}/vulkan/vulkan_enums.hpp")
      if(EXISTS "${_hpp_declaration_header}")
        file(READ "${_hpp_declaration_header}" _hpp_declaration_contents)
        string(APPEND _hpp_contents "${_hpp_declaration_contents}")
      endif()
    endforeach()
    set(_complete TRUE)

    # Graphics uses the common C Vulkan declarations directly in its native
    # adapter. Device Address Binding remains an optional raw extension bit;
    # it is deliberately not part of the public header compile contract.
    foreach(_declaration IN ITEMS
        VK_API_VERSION_1_3
        VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT
        VkDebugUtilsMessageTypeFlagsEXT)
      string(FIND "${_core_contents}" "${_declaration}" _declaration_position)
      if(_declaration_position EQUAL -1)
        set(_complete FALSE)
      endif()
    endforeach()

    # Vulkan-Hpp and its RAII layer are separate generated surfaces. Merely
    # finding a file with the right name is not sufficient: a loader package
    # or a decoy header can otherwise make package configuration succeed and
    # fail only when the public instance header is compiled.
    foreach(_declaration IN ITEMS
        DebugUtilsMessageTypeFlagBitsEXT
        eGeneral
        eValidation
        ePerformance)
      string(FIND "${_hpp_contents}" "${_declaration}" _declaration_position)
      if(_declaration_position EQUAL -1)
        set(_complete FALSE)
      endif()
    endforeach()
    foreach(_declaration IN ITEMS
        Context
        Instance
        DebugUtilsMessengerEXT)
      string(FIND "${_raii_contents}" "${_declaration}" _declaration_position)
      if(_declaration_position EQUAL -1)
        set(_complete FALSE)
      endif()
    endforeach()

    if(_complete)
      set(_satisfies TRUE)
    endif()
  endif()

  set(${result_variable} "${_satisfies}" PARENT_SCOPE)
endfunction()

function(terreate_require_vulkan_headers include_directory description)
  terreate_vulkan_headers_complete("${include_directory}" _headers_satisfy)
  if(NOT _headers_satisfy)
    message(FATAL_ERROR
      "Terreate Graphics requires complete Vulkan >= "
      "${TERREATE_MINIMUM_VULKAN_API_VERSION} declarations in "
      "${description}/vulkan/vulkan_core.h, "
      "${description}/vulkan/vulkan.hpp, and "
      "${description}/vulkan/vulkan_raii.hpp, including the required "
      "Debug Utils declarations; refusing a loader-only, "
      "partial, or decoy header package at ${include_directory}")
  endif()
endfunction()

# Validate the headers that a source-subdirectory consumer will actually see.
# Inspecting each directory in isolation is insufficient: an earlier partial
# Vulkan directory can shadow a later complete transitive header directory.
# Keep this probe local to configure time and remove all generated state before
# returning so it cannot become part of a consumer's build or install output.
function(terreate_probe_vulkan_headers include_directories result_variable)
  set(_probe_root
    "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/TerreateVulkanHeadersProbe")
  set(_probe_source_dir "${_probe_root}/source")
  set(_probe_binary_dir "${_probe_root}/build")
  file(REMOVE_RECURSE "${_probe_root}")
  file(MAKE_DIRECTORY "${_probe_source_dir}")

  file(WRITE "${_probe_source_dir}/probe.cpp" [=[
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_raii.hpp>

#include <cstdint>

static_assert(VK_API_VERSION_1_3 != 0);
static_assert(sizeof(vk::raii::Context) > 0);
static_assert(sizeof(vk::raii::Instance) > 0);
static_assert(sizeof(vk::raii::DebugUtilsMessengerEXT) > 0);
static_assert(sizeof(vk::raii::PhysicalDevice) > 0);
static_assert(sizeof(vk::raii::Device) > 0);

int main() { return 0; }
]=])
  file(WRITE "${_probe_source_dir}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateVulkanHeadersProbe LANGUAGES CXX)
# Keep the explicitly supplied probe paths in target include order even when a
# toolchain reports one of them as an implicit compiler directory.
set(CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
add_library(terreate_vulkan_headers_probe STATIC probe.cpp)
set_target_properties(terreate_vulkan_headers_probe PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  CXX_SCAN_FOR_MODULES OFF)
]=])

  set(_probe_sentinel_dir "${_probe_root}/ambient-header-sentinel")
  file(MAKE_DIRECTORY "${_probe_sentinel_dir}/vulkan")
  foreach(_sentinel_header IN ITEMS
      vulkan_core.h vulkan.hpp vulkan_raii.hpp)
    file(WRITE "${_probe_sentinel_dir}/vulkan/${_sentinel_header}"
      "#error Terreate Vulkan header probe reached an ambient header path\n")
  endforeach()

  # Use CMake's portable SYSTEM include abstraction rather than emitting a
  # compiler-specific -isystem option.  Keep the target-provided directories
  # in their effective order, then place the sentinel before implicit compiler
  # directories so an ambient Vulkan header cannot satisfy the probe.
  #
  # One exception: a requested directory that is itself one of the compiler's
  # implicit directories (/usr/include, when Vulkan-Hpp comes from the
  # distribution's libvulkan-dev) must stay at the compiler's own position.
  # Placed first it would precede the C++ standard library directories and
  # break their #include_next of the C headers.  The user named that ambient
  # directory explicitly, so the sentinel, whose job is to stop an ambient
  # directory from standing in for a different explicit one, is not emitted
  # in that case; directories before it in the closure still shadow it as usual.
  set(_requested_implicit_directories)
  set(_ambient_directory_requested FALSE)
  file(APPEND "${_probe_source_dir}/CMakeLists.txt"
    "target_include_directories(terreate_vulkan_headers_probe SYSTEM PRIVATE\n")
  foreach(_include_directory IN LISTS include_directories)
    if("${_include_directory}" STREQUAL "")
      continue()
    endif()
    get_filename_component(_include_directory_real "${_include_directory}" REALPATH)
    set(_include_directory_is_implicit FALSE)
    foreach(_implicit_include_directory IN LISTS
        CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
      get_filename_component(_implicit_real "${_implicit_include_directory}" REALPATH)
      if("${_include_directory_real}" STREQUAL "${_implicit_real}")
        set(_include_directory_is_implicit TRUE)
        list(APPEND _requested_implicit_directories
          "${_implicit_include_directory}")
      endif()
    endforeach()
    if(_include_directory_is_implicit)
      set(_ambient_directory_requested TRUE)
    else()
      file(APPEND "${_probe_source_dir}/CMakeLists.txt"
        "  \"${_include_directory}\"\n")
    endif()
  endforeach()
  if(NOT _ambient_directory_requested)
    file(APPEND "${_probe_source_dir}/CMakeLists.txt"
      "  \"${_probe_sentinel_dir}\"\n")
  endif()
  foreach(_implicit_include_directory IN LISTS
      CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
    if(NOT "${_implicit_include_directory}" MATCHES "[Vv]ulkan" OR
       "${_implicit_include_directory}" IN_LIST _requested_implicit_directories)
      file(APPEND "${_probe_source_dir}/CMakeLists.txt"
        "  \"${_implicit_include_directory}\"\n")
    endif()
  endforeach()
  file(APPEND "${_probe_source_dir}/CMakeLists.txt" ")\n")
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND
     CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
    file(APPEND "${_probe_source_dir}/CMakeLists.txt"
      "target_compile_options(terreate_vulkan_headers_probe PRIVATE -nostdinc)\n")
  endif()

  try_compile(_probe_succeeded
    "${_probe_binary_dir}"
    "${_probe_source_dir}"
    TerreateVulkanHeadersProbe
    NO_CACHE
    OUTPUT_VARIABLE _probe_output)
  file(REMOVE_RECURSE "${_probe_root}")
  set(${result_variable} "${_probe_succeeded}" PARENT_SCOPE)
endfunction()

if(PROJECT_IS_TOP_LEVEL)
  # CMake deliberately omits compiler-provided include directories from a
  # compilation command.  clang-tidy uses those commands, however, and must be
  # able to see the GCC/Nix standard library headers without a hard-coded store
  # path or an invocation-specific compiler argument.  CMake also filters
  # implicit directories back out of target_include_directories(), so publish
  # them as compiler options instead.  The selected compiler determines these
  # paths during CMake's toolchain detection.
  add_library(project_compiler_context INTERFACE)
  set(PROJECT_COMPILER_INCLUDE_OPTIONS)
  foreach(project_include_directory IN LISTS CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
    list(APPEND PROJECT_COMPILER_INCLUDE_OPTIONS
      "SHELL:-isystem \"${project_include_directory}\"")
  endforeach()
  target_compile_options(project_compiler_context INTERFACE
    ${PROJECT_COMPILER_INCLUDE_OPTIONS})

  if(TERREATE_BUILD_GRAPHICS)
    # Vulkan-Hpp is a header-only development surface here.  It must come from
    # the pinned project devShell rather than an inherited SDK or host search path.
    # Keep the compiler's dynamically discovered implicit directories above for
    # clang-tidy/compiler context only; they are not Vulkan dependency discovery.
    if("${_terreate_vulkan_headers_include_dir}" STREQUAL "")
      message(FATAL_ERROR
        "Terreate requires an explicit Vulkan-Hpp include directory: "
        "VULKAN_HEADERS_INCLUDE (the project devShell sets it; run `nix develop`) "
        "or the CMake cache variable TERREATE_VULKAN_HEADERS_INCLUDE_DIR "
        "(outside Nix, for example -DTERREATE_VULKAN_HEADERS_INCLUDE_DIR=/usr/include "
        "on Debian) must be set before configuring Graphics. "
        "See docs/development/non-nix-build.md.")
    endif()

    set(PROJECT_VULKAN_HPP_INCLUDE_DIR "${_terreate_vulkan_headers_include_dir}")
    terreate_require_vulkan_headers("${PROJECT_VULKAN_HPP_INCLUDE_DIR}"
      "${_terreate_vulkan_headers_include_source}")
    message(STATUS "Vulkan-Hpp include directory: ${PROJECT_VULKAN_HPP_INCLUDE_DIR}")

    add_library(project_vulkan_headers INTERFACE)
    target_include_directories(project_vulkan_headers SYSTEM INTERFACE
      "${PROJECT_VULKAN_HPP_INCLUDE_DIR}")
  endif()

  # Keep the editor entrypoint at the repository root while retaining the
  # canonical Ninja build tree.  The generated symlink is ignored by Git.  Do
  # not replace an existing entrypoint: a regular file or a link to another
  # database must not silently change the commands consumed by tooling.
  set(PROJECT_COMPILE_COMMANDS_ENTRYPOINT
    "${PROJECT_SOURCE_DIR}/compile_commands.json")
  set(PROJECT_COMPILE_COMMANDS_TARGET
    ".build/default/compile_commands.json")
  if(EXISTS "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT}" OR
     IS_SYMLINK "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT}")
    if(NOT IS_SYMLINK "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT}")
      message(FATAL_ERROR
        "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT} must be a symlink to "
        "${PROJECT_COMPILE_COMMANDS_TARGET}; refusing to use a conflicting "
        "regular entry")
    endif()
    file(READ_SYMLINK "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT}"
      PROJECT_COMPILE_COMMANDS_LINK_TARGET)
    if(NOT PROJECT_COMPILE_COMMANDS_LINK_TARGET STREQUAL
       PROJECT_COMPILE_COMMANDS_TARGET)
      message(FATAL_ERROR
        "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT} points to "
        "${PROJECT_COMPILE_COMMANDS_LINK_TARGET}, expected "
        "${PROJECT_COMPILE_COMMANDS_TARGET}")
    endif()
  else()
    file(CREATE_LINK "${PROJECT_COMPILE_COMMANDS_TARGET}"
      "${PROJECT_COMPILE_COMMANDS_ENTRYPOINT}" SYMBOLIC)
  endif()
endif()

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

set(TERREATE_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/Terreate"
  CACHE PATH "Installation directory for Terreate's CMake package")

# Each component that needs Core reports its own requirement by name, so a request without Core is
# told which component needs it (and a test can tell them apart). None turns Core on implicitly.
foreach(_terreate_core_dependent Rendering Ui Asset Geometry Platform Graphics)
  string(TOUPPER "${_terreate_core_dependent}" _terreate_core_dependent_upper)
  if(TERREATE_BUILD_${_terreate_core_dependent_upper} AND NOT TERREATE_BUILD_CORE)
    message(FATAL_ERROR
      "Terreate ${_terreate_core_dependent} requires Terreate Core; set TERREATE_BUILD_CORE=ON "
      "instead of enabling Core implicitly")
  endif()
endforeach()

if(TERREATE_BUILD_RENDERING AND NOT TERREATE_BUILD_GEOMETRY)
  message(FATAL_ERROR
    "Terreate Rendering requires Terreate Geometry; set TERREATE_BUILD_GEOMETRY=ON "
    "instead of enabling Geometry implicitly")
endif()

if(TERREATE_BUILD_EXAMPLES AND NOT TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS)
  message(FATAL_ERROR
    "TERREATE_BUILD_EXAMPLES=ON requires "
    "TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=ON; Terreate does not enable a "
    "component implicitly. Enable it, or set TERREATE_BUILD_EXAMPLES=OFF")
endif()
if(TERREATE_BUILD_EXAMPLES AND NOT TERREATE_BUILD_TESTS)
  message(FATAL_ERROR
    "TERREATE_BUILD_EXAMPLES=ON requires TERREATE_BUILD_TESTS=ON (the examples are "
    "CTests of the top-level build). Enable it, or set TERREATE_BUILD_EXAMPLES=OFF")
endif()

if(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS)
  foreach(_terreate_integration_dependency IN ITEMS PLATFORM GRAPHICS)
    if(NOT TERREATE_BUILD_${_terreate_integration_dependency})
      message(FATAL_ERROR
        "TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=ON requires "
        "TERREATE_BUILD_${_terreate_integration_dependency}=ON; Terreate does "
        "not enable a component implicitly. Enable it, or set "
        "TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS=OFF")
    endif()
  endforeach()
endif()

if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
  foreach(_terreate_integration_dependency IN ITEMS ASSET GRAPHICS)
    if(NOT TERREATE_BUILD_${_terreate_integration_dependency})
      message(FATAL_ERROR
        "TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=ON requires "
        "TERREATE_BUILD_${_terreate_integration_dependency}=ON; Terreate does "
        "not enable a component implicitly. Enable it, or set "
        "TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS=OFF")
    endif()
  endforeach()
endif()

if(TERREATE_BUILD_INTEGRATION_ASSET_RENDERING)
  foreach(_terreate_integration_dependency IN ITEMS ASSET RENDERING)
    if(NOT TERREATE_BUILD_${_terreate_integration_dependency})
      message(FATAL_ERROR
        "TERREATE_BUILD_INTEGRATION_ASSET_RENDERING=ON requires "
        "TERREATE_BUILD_${_terreate_integration_dependency}=ON; Terreate does "
        "not enable a component implicitly. Enable it, or set "
        "TERREATE_BUILD_INTEGRATION_ASSET_RENDERING=OFF")
    endif()
  endforeach()
endif()

if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
  foreach(_terreate_integration_dependency IN ITEMS ASSET UI)
    if(NOT TERREATE_BUILD_${_terreate_integration_dependency})
      message(FATAL_ERROR
        "TERREATE_BUILD_INTEGRATION_ASSET_UI=ON requires "
        "TERREATE_BUILD_${_terreate_integration_dependency}=ON; Terreate does "
        "not enable a component implicitly. Enable it, or set "
        "TERREATE_BUILD_INTEGRATION_ASSET_UI=OFF")
    endif()
  endforeach()
endif()

if(TERREATE_BUILD_INTEGRATION_PLATFORM_UI)
  foreach(_terreate_integration_dependency IN ITEMS PLATFORM UI)
    if(NOT TERREATE_BUILD_${_terreate_integration_dependency})
      message(FATAL_ERROR
        "TERREATE_BUILD_INTEGRATION_PLATFORM_UI=ON requires "
        "TERREATE_BUILD_${_terreate_integration_dependency}=ON; Terreate does "
        "not enable a component implicitly. Enable it, or set "
        "TERREATE_BUILD_INTEGRATION_PLATFORM_UI=OFF")
    endif()
  endforeach()
endif()

if(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS)
  foreach(_terreate_integration_dependency IN ITEMS RENDERING GRAPHICS)
    if(NOT TERREATE_BUILD_${_terreate_integration_dependency})
      message(FATAL_ERROR
        "TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=ON requires "
        "TERREATE_BUILD_${_terreate_integration_dependency}=ON; Terreate does "
        "not enable a component implicitly. Enable it, or set "
        "TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS=OFF")
    endif()
  endforeach()
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON requires "
      "TERREATE_BUILD_ASSET=ON; Terreate does not enable a component implicitly. "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF")
  endif()
  if(DEFINED _terreate_stb_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON needs stb_image.h, but "
      "${_terreate_stb_invalid_source} does not name a directory that contains it. "
      "Fix it, or set TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF")
  endif()
  if("${_terreate_stb_include_dir}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=ON needs stb_image.h, which was not "
      "found. Set TERREATE_STB_INCLUDE_DIR (or the environment variable STB_INCLUDE) "
      "to the directory that contains it, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB=OFF")
  endif()
  message(STATUS "stb_image include directory: ${_terreate_stb_include_dir}")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON requires "
      "TERREATE_BUILD_ASSET=ON; Terreate does not enable a component implicitly. "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF")
  endif()
  if(DEFINED _terreate_cgltf_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON needs cgltf.h, but "
      "${_terreate_cgltf_invalid_source} does not name a directory that contains it. "
      "Fix it, or set TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF")
  endif()
  if("${_terreate_cgltf_include_dir}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=ON needs cgltf.h, which was not "
      "found. Set TERREATE_CGLTF_INCLUDE_DIR (or the environment variable CGLTF_INCLUDE) "
      "to the directory that contains it, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF=OFF")
  endif()
  message(STATUS "cgltf include directory: ${_terreate_cgltf_include_dir}")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_DRACO)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_DRACO=ON requires "
      "TERREATE_BUILD_ASSET=ON; Terreate does not enable a component implicitly. "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF")
  endif()
  if(DEFINED _terreate_draco_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_DRACO=ON needs draco-config.cmake, but "
      "${_terreate_draco_invalid_source} does not name a directory that contains it. "
      "Fix it, or set TERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF")
  endif()
  if("${_terreate_draco_target}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_DRACO=ON needs Draco (find_package(draco CONFIG)), "
      "which was not found. Set TERREATE_DRACO_DIR (or the environment variable DRACO_DIR) "
      "to the directory that contains draco-config.cmake, add Draco's prefix to "
      "CMAKE_PREFIX_PATH, or set TERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF")
  endif()
  if(_terreate_draco_too_old)
    if("${_terreate_draco_version}" STREQUAL "")
      set(_terreate_draco_found_text "its version could not be determined")
    else()
      set(_terreate_draco_found_text "found Draco ${_terreate_draco_version}")
    endif()
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_DRACO=ON requires Draco >= ${TERREATE_MINIMUM_DRACO_VERSION} "
      "(${_terreate_draco_found_text}, ${draco_DIR}): Draco 1.5.7 and older have an unbounded "
      "orientation count in the texture-coordinate prediction decoder, so a small hostile "
      "input makes them allocate hundreds of MiB and loop for seconds. Point "
      "TERREATE_DRACO_DIR (or DRACO_DIR, CMAKE_PREFIX_PATH) at Draco "
      "${TERREATE_MINIMUM_DRACO_VERSION} or newer, or set TERREATE_BUILD_ADAPTER_ASSET_DRACO=OFF")
  endif()
  message(STATUS "Draco: ${_terreate_draco_target} ${_terreate_draco_version} (${draco_DIR})")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_MESHOPT)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON requires "
      "TERREATE_BUILD_ASSET=ON; Terreate does not enable a component implicitly. "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF")
  endif()
  if(DEFINED _terreate_meshopt_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON needs meshoptimizerConfig.cmake, but "
      "${_terreate_meshopt_invalid_source} does not name a directory that contains it. "
      "Fix it, or set TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF")
  endif()
  if("${_terreate_meshopt_target}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON needs meshoptimizer "
      "(find_package(meshoptimizer CONFIG)), which was not found. Set TERREATE_MESHOPT_DIR "
      "(or the environment variable MESHOPT_DIR) to the directory that contains "
      "meshoptimizerConfig.cmake, add meshoptimizer's prefix to CMAKE_PREFIX_PATH, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF")
  endif()
  if(_terreate_meshopt_too_old)
    if("${_terreate_meshopt_version}" STREQUAL "")
      set(_terreate_meshopt_found_text "its version could not be determined")
    else()
      set(_terreate_meshopt_found_text "found meshoptimizer ${_terreate_meshopt_version}")
    endif()
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=ON requires meshoptimizer >= ${TERREATE_MINIMUM_MESHOPT_VERSION} "
      "(${_terreate_meshopt_found_text}, ${meshoptimizer_DIR}): older versions are not supported "
      "(1.2 is the version tested and pinned; Debian 13's 0.22 cannot decode vertex format "
      "version 1). Point TERREATE_MESHOPT_DIR (or MESHOPT_DIR, CMAKE_PREFIX_PATH) at meshoptimizer "
      "${TERREATE_MINIMUM_MESHOPT_VERSION} or newer, or set TERREATE_BUILD_ADAPTER_ASSET_MESHOPT=OFF")
  endif()
  message(STATUS "meshoptimizer:${_terreate_meshopt_target} ${meshoptimizer_VERSION} (${meshoptimizer_DIR})")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_BASISU)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_BASISU=ON requires "
      "TERREATE_BUILD_ASSET=ON; Terreate does not enable a component implicitly. "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF")
  endif()
  if(DEFINED _terreate_basisu_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_BASISU=ON needs the root of a Basis Universal source tree "
      "(transcoder/basisu_transcoder.cpp, transcoder/basisu_transcoder_internal.h and "
      "zstd/zstddeclib.c), but ${_terreate_basisu_invalid_source} does not name a directory "
      "that contains it. Fix it, or set TERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF")
  endif()
  if("${_terreate_basisu_dir}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_BASISU=ON needs a Basis Universal source tree, which was "
      "not given. Set TERREATE_BASISU_DIR (or the environment variable BASISU_DIR) to its root "
      "(tools/fetch-deps.sh fetches the pinned one), or set "
      "TERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF")
  endif()
  if(_terreate_basisu_too_old)
    if("${_terreate_basisu_version}" STREQUAL "")
      set(_terreate_basisu_found_text "its version could not be determined")
    else()
      set(_terreate_basisu_found_text "found Basis Universal ${_terreate_basisu_version}")
    endif()
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_BASISU=ON requires Basis Universal >= ${TERREATE_MINIMUM_BASISU_VERSION} "
      "(${_terreate_basisu_found_text}, ${_terreate_basisu_dir}): older versions are not supported "
      "(2.50 is the version tested and pinned). Point TERREATE_BASISU_DIR (or BASISU_DIR) at "
      "Basis Universal ${TERREATE_MINIMUM_BASISU_VERSION} or newer, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_BASISU=OFF")
  endif()
  message(STATUS "Basis Universal: ${_terreate_basisu_version} (${_terreate_basisu_dir})")
  # The Zstandard decoder of the transcoder is a C file.
  enable_language(C)
endif()

if(TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT)
  if(NOT TERREATE_BUILD_GRAPHICS)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON requires "
      "TERREATE_BUILD_GRAPHICS=ON; Terreate does not enable a component implicitly. "
      "Enable it, or set TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  if(DEFINED _terreate_spirv_reflect_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON needs the root of a SPIRV-Reflect source "
      "tree (spirv_reflect.c and spirv_reflect.h), but ${_terreate_spirv_reflect_invalid_source} "
      "does not name a directory that contains it. Fix it, or set "
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  if("${_terreate_spirv_reflect_dir}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON needs a SPIRV-Reflect source tree, which "
      "was not given. Set TERREATE_SPIRV_REFLECT_DIR (or the environment variable "
      "SPIRV_REFLECT_DIR) to its root (tools/fetch-deps.sh fetches the pinned one), or set "
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  if(_terreate_spirv_reflect_too_old)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON requires SPIRV-Reflect of release "
      "${TERREATE_MINIMUM_SPIRV_REFLECT_RELEASE} or newer (its spirv_reflect.h in "
      "${_terreate_spirv_reflect_dir} lacks ${_terreate_spirv_reflect_missing_names}): older "
      "versions are not supported (that release is the version tested and pinned). Point "
      "TERREATE_SPIRV_REFLECT_DIR (or SPIRV_REFLECT_DIR) at SPIRV-Reflect "
      "${TERREATE_MINIMUM_SPIRV_REFLECT_RELEASE} or newer, or set "
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  if(DEFINED _terreate_spirv_tools_invalid_source)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON needs SPIRV-ToolsConfig.cmake, but "
      "${_terreate_spirv_tools_invalid_source} does not name a directory that contains it. Fix "
      "it, or set TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  if("${_terreate_spirv_tools_target}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON needs the SPIRV-Tools validator "
      "(find_package(SPIRV-Tools CONFIG), static library), which was not found. Set "
      "TERREATE_SPIRV_TOOLS_DIR (or the environment variable SPIRV_TOOLS_DIR) to the directory "
      "that contains SPIRV-ToolsConfig.cmake, add SPIRV-Tools' prefix to CMAKE_PREFIX_PATH, or set "
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  if(_terreate_spirv_tools_too_old)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=ON requires a SPIRV-Tools whose libspirv.h "
      "declares ${_terreate_spirv_tools_required_names} (SPIR-V 1.6 validation); "
      "${_terreate_spirv_tools_target} lacks ${_terreate_spirv_tools_missing_names}: older "
      "versions are not supported. Point TERREATE_SPIRV_TOOLS_DIR (or SPIRV_TOOLS_DIR, "
      "CMAKE_PREFIX_PATH) at a newer SPIRV-Tools, or set "
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT=OFF")
  endif()
  message(STATUS "SPIRV-Reflect: ${_terreate_spirv_reflect_dir} (>= ${TERREATE_MINIMUM_SPIRV_REFLECT_RELEASE} API); SPIRV-Tools: ${_terreate_spirv_tools_target} (${SPIRV-Tools_DIR})")
  # The backend is a C file.
  enable_language(C)
endif()

if(TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC)
  if(NOT TERREATE_BUILD_GRAPHICS)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON requires "
      "TERREATE_BUILD_GRAPHICS=ON (the Adapter implements Graphics' shader compiler contract). "
      "Enable it, or set TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF")
  endif()
  if(NOT "${_terreate_shaderc_invalid_source}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON needs the root of a shaderc installation "
      "(include/shaderc/shaderc.hpp), but ${_terreate_shaderc_invalid_source} "
      "(${_terreate_shaderc_root}) does not contain it. Fix it, or set "
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF")
  endif()
  if("${_terreate_shaderc_include_dir}" STREQUAL "" OR "${_terreate_shaderc_library}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON needs shaderc (include/shaderc/shaderc.hpp and "
      "the shared library libshaderc_shared or libshaderc), which was not found "
      "(include directory: '${_terreate_shaderc_include_dir}', library: "
      "'${_terreate_shaderc_library}'). Install it (Debian: libshaderc-dev), set "
      "TERREATE_SHADERC_DIR (or the environment variable SHADERC_DIR) to its root, add its prefix to "
      "CMAKE_PREFIX_PATH, or set TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF")
  endif()
  if(_terreate_shaderc_too_old)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=ON requires shaderc "
      "${TERREATE_MINIMUM_SHADERC_RELEASE} or newer (its headers in "
      "${_terreate_shaderc_include_dir}/shaderc lack ${_terreate_shaderc_missing_names}): older "
      "releases are not supported. Point TERREATE_SHADERC_DIR (or SHADERC_DIR) at a newer shaderc, "
      "or set TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC=OFF")
  endif()
  message(STATUS "shaderc: ${_terreate_shaderc_library} (headers ${_terreate_shaderc_include_dir}; >= ${TERREATE_MINIMUM_SHADERC_RELEASE} API)")
  # The imported target the Adapter links PRIVATELY. A static library exports a private link
  # dependency as a link-only requirement, so the installed package defines the same target again
  # (see TerreateConfig.cmake.in).
  add_library(terreate_shaderc_backend SHARED IMPORTED GLOBAL)
  set_target_properties(terreate_shaderc_backend PROPERTIES
    IMPORTED_LOCATION "${_terreate_shaderc_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${_terreate_shaderc_include_dir}")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON requires "
      "TERREATE_BUILD_ASSET=ON (the Adapter implements Asset's font contracts). "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF")
  endif()
  if(NOT "${_terreate_freetype_invalid_source}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON needs the root of a FreeType installation "
      "(include/freetype2/freetype/freetype.h), but ${_terreate_freetype_invalid_source} "
      "(${_terreate_freetype_root}) does not contain it. Fix it, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF")
  endif()
  if("${_terreate_freetype_include_dir}" STREQUAL "" OR "${_terreate_freetype_library}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON needs FreeType (include/freetype2/freetype/freetype.h "
      "and the shared library libfreetype; a static libfreetype.a alone is not accepted), which was "
      "not found (include directory: '${_terreate_freetype_include_dir}', library: "
      "'${_terreate_freetype_library}'). Install it (Debian: libfreetype-dev), set "
      "TERREATE_FREETYPE_DIR (or the environment variable FREETYPE_DIR) to its root, add its prefix "
      "to CMAKE_PREFIX_PATH, or set TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF")
  endif()
  if(_terreate_freetype_too_old)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=ON requires FreeType "
      "${TERREATE_MINIMUM_FREETYPE_VERSION} or newer, but the headers in "
      "${_terreate_freetype_include_dir}/freetype have version '${_terreate_freetype_version}' "
      "(empty: no readable FREETYPE_MAJOR/MINOR/PATCH): older releases are not supported. Point "
      "TERREATE_FREETYPE_DIR (or FREETYPE_DIR) at a newer FreeType, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_FREETYPE=OFF")
  endif()
  message(STATUS "FreeType: ${_terreate_freetype_library} (headers ${_terreate_freetype_include_dir}; ${_terreate_freetype_version}, >= ${TERREATE_MINIMUM_FREETYPE_VERSION})")
  # The imported target the Adapter links PRIVATELY. A static library exports a private link
  # dependency as a link-only requirement, so the installed package defines the same target again
  # (see TerreateConfig.cmake.in).
  add_library(terreate_freetype_backend SHARED IMPORTED GLOBAL)
  set_target_properties(terreate_freetype_backend PROPERTIES
    IMPORTED_LOCATION "${_terreate_freetype_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${_terreate_freetype_include_dir}")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON requires "
      "TERREATE_BUILD_ASSET=ON (the Adapter implements Asset's shaper contract). "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF")
  endif()
  if(NOT "${_terreate_harfbuzz_invalid_source}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON needs the root of a HarfBuzz installation "
      "(include/harfbuzz/hb.h), but ${_terreate_harfbuzz_invalid_source} "
      "(${_terreate_harfbuzz_root}) does not contain it. Fix it, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF")
  endif()
  if("${_terreate_harfbuzz_include_dir}" STREQUAL "" OR "${_terreate_harfbuzz_library}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON needs HarfBuzz (include/harfbuzz/hb.h and the "
      "shared library libharfbuzz; a static libharfbuzz.a alone is not accepted), which was not "
      "found (include directory: '${_terreate_harfbuzz_include_dir}', library: "
      "'${_terreate_harfbuzz_library}'). Install it (Debian: libharfbuzz-dev), set "
      "TERREATE_HARFBUZZ_DIR (or the environment variable HARFBUZZ_DIR) to its root, add its "
      "prefix to CMAKE_PREFIX_PATH, or set TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF")
  endif()
  if(_terreate_harfbuzz_too_old)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=ON requires HarfBuzz "
      "${TERREATE_MINIMUM_HARFBUZZ_VERSION} or newer, but the headers in "
      "${_terreate_harfbuzz_include_dir}/harfbuzz have version '${_terreate_harfbuzz_version}' "
      "(empty: no readable HB_VERSION_MAJOR/MINOR/MICRO): older releases are not supported. Point "
      "TERREATE_HARFBUZZ_DIR (or HARFBUZZ_DIR) at a newer HarfBuzz, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ=OFF")
  endif()
  message(STATUS "HarfBuzz: ${_terreate_harfbuzz_library} (headers ${_terreate_harfbuzz_include_dir}; ${_terreate_harfbuzz_version}, >= ${TERREATE_MINIMUM_HARFBUZZ_VERSION})")
  # The imported target the Adapter links PRIVATELY (see the FreeType one above).
  add_library(terreate_harfbuzz_backend SHARED IMPORTED GLOBAL)
  set_target_properties(terreate_harfbuzz_backend PROPERTIES
    IMPORTED_LOCATION "${_terreate_harfbuzz_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${_terreate_harfbuzz_include_dir}")
endif()

if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
  if(NOT TERREATE_BUILD_ASSET)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_ICU=ON requires "
      "TERREATE_BUILD_ASSET=ON (the Adapter fills Asset's BreakOpportunity list). "
      "Enable it, or set TERREATE_BUILD_ADAPTER_ASSET_ICU=OFF")
  endif()
  if(NOT "${_terreate_icu_invalid_source}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_ICU=ON needs the root of an ICU installation "
      "(include/unicode/ubrk.h), but ${_terreate_icu_invalid_source} "
      "(${_terreate_icu_root}) does not contain it. Fix it, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_ICU=OFF")
  endif()
  if("${_terreate_icu_include_dir}" STREQUAL "" OR "${_terreate_icu_library}" STREQUAL "")
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_ICU=ON needs ICU (include/unicode/ubrk.h and the shared "
      "library libicuuc; a static libicuuc.a alone is not accepted), which was not found "
      "(include directory: '${_terreate_icu_include_dir}', library: "
      "'${_terreate_icu_library}'). Install it (Debian: libicu-dev, which is older than the "
      "minimum), set TERREATE_ICU_DIR (or the environment variable ICU_DIR) to its root, add its "
      "prefix to CMAKE_PREFIX_PATH, or set TERREATE_BUILD_ADAPTER_ASSET_ICU=OFF")
  endif()
  if(_terreate_icu_too_old)
    message(FATAL_ERROR
      "TERREATE_BUILD_ADAPTER_ASSET_ICU=ON requires ICU "
      "${TERREATE_MINIMUM_ICU_VERSION} or newer, but the headers in "
      "${_terreate_icu_include_dir}/unicode have version '${_terreate_icu_version}' "
      "(empty: no readable U_ICU_VERSION_MAJOR_NUM/MINOR_NUM): older releases are not supported. Point "
      "TERREATE_ICU_DIR (or ICU_DIR) at a newer ICU, or set "
      "TERREATE_BUILD_ADAPTER_ASSET_ICU=OFF")
  endif()
  message(STATUS "ICU: ${_terreate_icu_library} (headers ${_terreate_icu_include_dir}; ${_terreate_icu_version}, >= ${TERREATE_MINIMUM_ICU_VERSION})")
  # The imported target the Adapter links PRIVATELY (see the HarfBuzz one above).
  add_library(terreate_icu_backend SHARED IMPORTED GLOBAL)
  set_target_properties(terreate_icu_backend PROPERTIES
    IMPORTED_LOCATION "${_terreate_icu_library}"
    INTERFACE_INCLUDE_DIRECTORIES "${_terreate_icu_include_dir}")
endif()

# Keep C++ policy on every component target, including when Terreate is added
# as a subdirectory by a consumer.  The private compiler context is applied as
# compile options rather than a link dependency, so it can never leak into an
# installed component's usage requirements.
function(terreate_configure_target target)
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF)
  target_compile_features(${target} PUBLIC cxx_std_23)
  set_property(TARGET ${target} PROPERTY CXX_SCAN_FOR_MODULES OFF)

  if(PROJECT_IS_TOP_LEVEL AND DEFINED PROJECT_COMPILER_INCLUDE_OPTIONS)
    target_compile_options(${target} PRIVATE
      ${PROJECT_COMPILER_INCLUDE_OPTIONS})
  endif()
endfunction()

if(TERREATE_BUILD_CORE)
  add_subdirectory(core)
endif()
if(TERREATE_BUILD_ASSET)
  add_subdirectory(modules/asset)
endif()
if(TERREATE_BUILD_GEOMETRY)
  add_subdirectory(modules/geometry)
endif()
if(TERREATE_BUILD_RENDERING)
  add_subdirectory(modules/rendering)
endif()
if(TERREATE_BUILD_UI)
  add_subdirectory(modules/ui)
endif()
if(TERREATE_BUILD_PLATFORM)
  add_subdirectory(modules/platform)
endif()
if(TERREATE_BUILD_GRAPHICS)
  add_subdirectory(modules/graphics)
endif()
if(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS)
  add_subdirectory(integrations/platform-graphics)
endif()
if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
  add_subdirectory(integrations/asset-graphics)
endif()
if(TERREATE_BUILD_INTEGRATION_ASSET_RENDERING)
  add_subdirectory(integrations/asset-rendering)
endif()
if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
  add_subdirectory(integrations/asset-ui)
endif()
if(TERREATE_BUILD_INTEGRATION_PLATFORM_UI)
  add_subdirectory(integrations/platform-ui)
endif()
if(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS)
  add_subdirectory(integrations/rendering-graphics)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
  add_subdirectory(adapters/asset-image-stb)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
  add_subdirectory(adapters/asset-gltf-cgltf)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_DRACO)
  add_subdirectory(adapters/asset-draco)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_MESHOPT)
  add_subdirectory(adapters/asset-meshopt)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_BASISU)
  add_subdirectory(adapters/asset-basisu)
endif()
if(TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT)
  add_subdirectory(adapters/graphics-spirv-reflect)
endif()
if(TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC)
  add_subdirectory(adapters/graphics-shaderc)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
  add_subdirectory(adapters/asset-freetype)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ)
  add_subdirectory(adapters/asset-harfbuzz)
endif()
if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
  add_subdirectory(adapters/asset-icu)
endif()

if(PROJECT_IS_TOP_LEVEL AND TERREATE_BUILD_TESTS AND TERREATE_BUILD_CORE)
  add_executable(terreate_app src/main.cpp)
  target_link_libraries(terreate_app PRIVATE Terreate::Core)
  terreate_configure_target(terreate_app)

  enable_testing()
  add_executable(terreate_tests tests/test_smoke.cpp)
  target_link_libraries(terreate_tests PRIVATE Terreate::Core)
  terreate_configure_target(terreate_tests)
  add_test(NAME smoke COMMAND terreate_tests)

  add_executable(terreate_core_result_tests tests/test_core_result.cpp)
  target_link_libraries(terreate_core_result_tests PRIVATE Terreate::Core)
  terreate_configure_target(terreate_core_result_tests)
  add_test(NAME core.error_result COMMAND terreate_core_result_tests)

  add_executable(terreate_core_diagnostics_tests tests/test_core_diagnostics.cpp)
  target_link_libraries(terreate_core_diagnostics_tests PRIVATE Terreate::Core)
  terreate_configure_target(terreate_core_diagnostics_tests)
  add_test(NAME core.diagnostics COMMAND terreate_core_diagnostics_tests)

  # #345: the CPU-only MeshData contract. The test links Asset alone: no
  # Vulkan, no Graphics, no Platform, and no OS- or linker-specific behavior.
  if(TERREATE_BUILD_ASSET)
    add_executable(terreate_asset_mesh_data_tests tests/test_asset_mesh_data.cpp)
    target_link_libraries(terreate_asset_mesh_data_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_mesh_data_tests)
    add_test(NAME asset.mesh_data COMMAND terreate_asset_mesh_data_tests)
    set_tests_properties(asset.mesh_data PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.mesh_data: mesh-data=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.mesh_data: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_image_data_tests tests/test_asset_image_data.cpp)
    target_link_libraries(terreate_asset_image_data_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_image_data_tests)
    add_test(NAME asset.image_data COMMAND terreate_asset_image_data_tests)
    set_tests_properties(asset.image_data PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.image_data: image-data=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.image_data: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_ktx2_tests tests/test_asset_ktx2.cpp)
    target_link_libraries(terreate_asset_ktx2_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_ktx2_tests)
    add_test(NAME asset.ktx2 COMMAND terreate_asset_ktx2_tests)
    set_tests_properties(asset.ktx2 PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.ktx2: ktx2=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.ktx2: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_compressed_image_tests tests/test_asset_compressed_image.cpp)
    target_link_libraries(terreate_asset_compressed_image_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_compressed_image_tests)
    add_test(NAME asset.compressed_image COMMAND terreate_asset_compressed_image_tests)
    set_tests_properties(asset.compressed_image PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.compressed_image: compressed-image=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.compressed_image: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_mip_chain_tests tests/test_asset_mip_chain.cpp)
    target_link_libraries(terreate_asset_mip_chain_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_mip_chain_tests)
    add_test(NAME asset.mip_chain COMMAND terreate_asset_mip_chain_tests)
    set_tests_properties(asset.mip_chain PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.mip_chain: mip-chain=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.mip_chain: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_image_resize_tests tests/test_asset_image_resize.cpp)
    target_link_libraries(terreate_asset_image_resize_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_image_resize_tests)
    add_test(NAME asset.image_resize COMMAND terreate_asset_image_resize_tests)
    set_tests_properties(asset.image_resize PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.image_resize: image-resize=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.image_resize: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_font_tests tests/test_asset_font.cpp)
    target_link_libraries(terreate_asset_font_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_font_tests)
    add_test(NAME asset.font COMMAND terreate_asset_font_tests)
    set_tests_properties(asset.font PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.font: font=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.font: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_glyph_atlas_tests tests/test_asset_glyph_atlas.cpp)
    target_link_libraries(terreate_asset_glyph_atlas_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_glyph_atlas_tests)
    add_test(NAME asset.glyph_atlas COMMAND terreate_asset_glyph_atlas_tests)
    set_tests_properties(asset.glyph_atlas PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.glyph_atlas: glyph-atlas=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.glyph_atlas: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_glyph_outline_tests tests/test_asset_glyph_outline.cpp)
    target_link_libraries(terreate_asset_glyph_outline_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_glyph_outline_tests)
    add_test(NAME asset.glyph_outline COMMAND terreate_asset_glyph_outline_tests)
    set_tests_properties(asset.glyph_outline PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.glyph_outline: glyph-outline=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.glyph_outline: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_glyph_field_tests tests/test_asset_glyph_field.cpp)
    target_link_libraries(terreate_asset_glyph_field_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_glyph_field_tests)
    add_test(NAME asset.glyph_field COMMAND terreate_asset_glyph_field_tests)
    set_tests_properties(asset.glyph_field PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.glyph_field: glyph-field=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.glyph_field: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_glyph_pack_tests tests/test_asset_glyph_pack.cpp)
    target_link_libraries(terreate_asset_glyph_pack_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_glyph_pack_tests)
    add_test(NAME asset.glyph_pack COMMAND terreate_asset_glyph_pack_tests)
    set_tests_properties(asset.glyph_pack PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.glyph_pack: glyph-pack=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.glyph_pack: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_text_shape_tests tests/test_asset_text_shape.cpp)
    target_link_libraries(terreate_asset_text_shape_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_shape_tests)
    add_test(NAME asset.text_shape COMMAND terreate_asset_text_shape_tests)
    set_tests_properties(asset.text_shape PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_shape: text-shape=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_shape: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_text_itemize_tests tests/test_asset_text_itemize.cpp)
    target_link_libraries(terreate_asset_text_itemize_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_itemize_tests)
    add_test(NAME asset.text_itemize COMMAND terreate_asset_text_itemize_tests)
    set_tests_properties(asset.text_itemize PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_itemize: text-itemize=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_itemize: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_text_bidi_tests tests/test_asset_text_bidi.cpp)
    target_link_libraries(terreate_asset_text_bidi_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_bidi_tests)
    add_test(NAME asset.text_bidi COMMAND terreate_asset_text_bidi_tests)
    set_tests_properties(asset.text_bidi PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_bidi: bidi=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_bidi: assertion=FAIL")

    add_executable(terreate_asset_text_shaper_tests tests/test_asset_text_shaper.cpp)
    target_link_libraries(terreate_asset_text_shaper_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_shaper_tests)
    add_test(NAME asset.text_shaper COMMAND terreate_asset_text_shaper_tests)
    set_tests_properties(asset.text_shaper PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_shaper: text-shaper=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_shaper: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_text_layout_tests tests/test_asset_text_layout.cpp)
    target_link_libraries(terreate_asset_text_layout_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_layout_tests)
    add_test(NAME asset.text_layout COMMAND terreate_asset_text_layout_tests)
    set_tests_properties(asset.text_layout PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_layout: text-layout=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_layout: (assertion=FAIL|.*BLOCKED)")

    # #560 part 2: layoutBidiLines (rules L1 and L2 of UAX #9 per line, breaking inside right to
    # left runs), CPU only, hand-built fonts and shaped text.
    add_executable(terreate_asset_text_bidi_layout_tests tests/test_asset_text_bidi_layout.cpp)
    target_link_libraries(terreate_asset_text_bidi_layout_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_bidi_layout_tests)
    add_test(NAME asset.text_bidi_layout COMMAND terreate_asset_text_bidi_layout_tests)
    set_tests_properties(asset.text_bidi_layout PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_bidi_layout: text-bidi-layout=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_bidi_layout: (assertion=FAIL|.*BLOCKED)")

    # #298 part 2: caret and selection mapping over laid-out bidi text (text_caret.hpp), CPU only,
    # hand-built fonts and shaped text.
    add_executable(terreate_asset_text_caret_tests tests/test_asset_text_caret.cpp)
    target_link_libraries(terreate_asset_text_caret_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_caret_tests)
    add_test(NAME asset.text_caret COMMAND terreate_asset_text_caret_tests)
    set_tests_properties(asset.text_caret PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.text_caret: text-caret=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_caret: (assertion=FAIL|.*BLOCKED)")

    # The official BidiTest.txt (levels and visual order, rules L1 and L2) and DerivedBidiClass.txt
    # (the table of bidiResetClass); found next to the file TERREATE_LINE_BREAK_TEST names (the
    # Nix devShell sets it), SKIP without it.
    add_executable(terreate_asset_text_bidi_conformance_tests
      tests/test_asset_text_bidi_conformance.cpp)
    target_link_libraries(terreate_asset_text_bidi_conformance_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_text_bidi_conformance_tests)
    add_test(NAME asset.text_bidi_conformance COMMAND terreate_asset_text_bidi_conformance_tests)
    set_tests_properties(asset.text_bidi_conformance PROPERTIES
      SKIP_RETURN_CODE 77
      PASS_REGULAR_EXPRESSION "asset\\.text_bidi_conformance: conformance=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.text_bidi_conformance: assertion=FAIL"
      TIMEOUT 900)

    add_executable(terreate_asset_image_convert_tests tests/test_asset_image_convert.cpp)
    target_link_libraries(terreate_asset_image_convert_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_image_convert_tests)
    add_test(NAME asset.image_convert COMMAND terreate_asset_image_convert_tests)
    set_tests_properties(asset.image_convert PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.image_convert: image-convert=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.image_convert: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_image_cube_tests tests/test_asset_image_cube.cpp)
    target_link_libraries(terreate_asset_image_cube_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_image_cube_tests)
    add_test(NAME asset.image_cube COMMAND terreate_asset_image_cube_tests)
    set_tests_properties(asset.image_cube PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.image_cube: image-cube=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.image_cube: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_ibl_sh_tests tests/test_asset_ibl_sh.cpp)
    target_link_libraries(terreate_asset_ibl_sh_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_ibl_sh_tests)
    add_test(NAME asset.ibl_sh COMMAND terreate_asset_ibl_sh_tests)
    set_tests_properties(asset.ibl_sh PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.ibl_sh: ibl-sh=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.ibl_sh: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_ibl_specular_tests tests/test_asset_ibl_specular.cpp)
    target_link_libraries(terreate_asset_ibl_specular_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_ibl_specular_tests)
    add_test(NAME asset.ibl_specular COMMAND terreate_asset_ibl_specular_tests)
    set_tests_properties(asset.ibl_specular PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.ibl_specular: ibl-specular=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.ibl_specular: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_ibl_brdf_tests tests/test_asset_ibl_brdf.cpp)
    target_link_libraries(terreate_asset_ibl_brdf_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_ibl_brdf_tests)
    add_test(NAME asset.ibl_brdf COMMAND terreate_asset_ibl_brdf_tests)
    set_tests_properties(asset.ibl_brdf PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.ibl_brdf: ibl-brdf=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.ibl_brdf: (assertion=FAIL|.*BLOCKED)")

    # #290 part 4: IblData (the consumption contract), its validate and buildIblData. CPU only.
    add_executable(terreate_asset_ibl_data_tests tests/test_asset_ibl_data.cpp)
    target_link_libraries(terreate_asset_ibl_data_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_ibl_data_tests)
    add_test(NAME asset.ibl_data COMMAND terreate_asset_ibl_data_tests)
    set_tests_properties(asset.ibl_data PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.ibl_data: ibl-data=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.ibl_data: (assertion=FAIL|.*BLOCKED)")

    # The sampling building blocks are private to Asset (documented exception in
    # tests/cmake/include_boundary_rules.cmake); the test compiles them, so it also needs no FMA
    # contraction.
    add_executable(terreate_asset_ibl_sampling_tests tests/test_asset_ibl_sampling.cpp)
    target_link_libraries(terreate_asset_ibl_sampling_tests PRIVATE Terreate::Asset)
    target_include_directories(terreate_asset_ibl_sampling_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/modules/asset/src")
    target_compile_options(terreate_asset_ibl_sampling_tests PRIVATE
      "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
    terreate_configure_target(terreate_asset_ibl_sampling_tests)
    add_test(NAME asset.ibl_sampling COMMAND terreate_asset_ibl_sampling_tests)
    set_tests_properties(asset.ibl_sampling PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.ibl_sampling: ibl-sampling=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.ibl_sampling: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_primitives_tests tests/test_asset_primitives.cpp)
    target_link_libraries(terreate_asset_primitives_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_primitives_tests)
    add_test(NAME asset.primitives COMMAND terreate_asset_primitives_tests)
    set_tests_properties(asset.primitives PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.primitives: primitives=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.primitives: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_model_data_tests tests/test_asset_model_data.cpp)
    target_link_libraries(terreate_asset_model_data_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_model_data_tests)
    add_test(NAME asset.model_data COMMAND terreate_asset_model_data_tests)
    set_tests_properties(asset.model_data PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.model_data: model-data=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.model_data: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_asset_resource_resolver_tests tests/test_asset_resource_resolver.cpp)
    target_link_libraries(terreate_asset_resource_resolver_tests PRIVATE Terreate::Asset)
    terreate_configure_target(terreate_asset_resource_resolver_tests)
    add_test(NAME asset.resource_resolver COMMAND terreate_asset_resource_resolver_tests)
    set_tests_properties(asset.resource_resolver PROPERTIES
      PASS_REGULAR_EXPRESSION "asset\\.resource_resolver: resource-resolver=PASS"
      FAIL_REGULAR_EXPRESSION "asset\\.resource_resolver: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #326/#327: the CPU-only Geometry types. The test links Geometry alone (no Asset, Graphics,
  # Platform, Vulkan or GLFW). Its own compile uses -ffp-contract=off like the library, so that
  # the golden hash does not depend on the contraction default of the compiler.
  if(TERREATE_BUILD_GEOMETRY)
    add_executable(terreate_geometry_types_tests tests/test_geometry_types.cpp)
    target_link_libraries(terreate_geometry_types_tests PRIVATE Terreate::Geometry)
    target_compile_options(terreate_geometry_types_tests PRIVATE
      "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
    terreate_configure_target(terreate_geometry_types_tests)
    add_test(NAME geometry.types COMMAND terreate_geometry_types_tests)
    set_tests_properties(geometry.types PROPERTIES
      PASS_REGULAR_EXPRESSION "geometry\\.types: types=PASS"
      FAIL_REGULAR_EXPRESSION "geometry\\.types: (assertion=FAIL|.*BLOCKED)")

    # #327: bounds computation, merge and transform, and the matrix inverse (CPU-only; compiled
    # with -ffp-contract=off like the library).
    add_executable(terreate_geometry_bounds_tests tests/test_geometry_bounds.cpp)
    target_link_libraries(terreate_geometry_bounds_tests PRIVATE Terreate::Geometry)
    target_compile_options(terreate_geometry_bounds_tests PRIVATE
      "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
    terreate_configure_target(terreate_geometry_bounds_tests)
    add_test(NAME geometry.bounds COMMAND terreate_geometry_bounds_tests)
    set_tests_properties(geometry.bounds PROPERTIES
      PASS_REGULAR_EXPRESSION "geometry\\.bounds: bounds=PASS"
      FAIL_REGULAR_EXPRESSION "geometry\\.bounds: (assertion=FAIL|.*BLOCKED)")

    # #327: frustum extraction, tri-state classification and batch culling (CPU-only; compiled
    # with -ffp-contract=off like the library, the golden hash of geometry.cull depends on it).
    foreach(_terreate_geometry_cull_test IN ITEMS frustum cull ray pick)
      add_executable(terreate_geometry_${_terreate_geometry_cull_test}_tests
        tests/test_geometry_${_terreate_geometry_cull_test}.cpp)
      target_link_libraries(terreate_geometry_${_terreate_geometry_cull_test}_tests PRIVATE Terreate::Geometry)
      target_compile_options(terreate_geometry_${_terreate_geometry_cull_test}_tests PRIVATE
        "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
      terreate_configure_target(terreate_geometry_${_terreate_geometry_cull_test}_tests)
      add_test(NAME geometry.${_terreate_geometry_cull_test}
        COMMAND terreate_geometry_${_terreate_geometry_cull_test}_tests)
      set_tests_properties(geometry.${_terreate_geometry_cull_test} PROPERTIES
        PASS_REGULAR_EXPRESSION "geometry\\.${_terreate_geometry_cull_test}: ${_terreate_geometry_cull_test}=PASS"
        FAIL_REGULAR_EXPRESSION "geometry\\.${_terreate_geometry_cull_test}: (assertion=FAIL|.*BLOCKED)")
    endforeach()

    # Header self-containment: every public header compiles alone as the first and only include.
    set(_terreate_geometry_header_sources "")
    foreach(_terreate_geometry_header IN ITEMS geometry_error vector matrix matrix_ops shapes bounds intersection frustum cull ray pick)
      set(_terreate_geometry_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/geometry_header_check/${_terreate_geometry_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_geometry_header_source}"
        CONTENT "#include <terreate/geometry/${_terreate_geometry_header}.hpp>\n")
      list(APPEND _terreate_geometry_header_sources "${_terreate_geometry_header_source}")
    endforeach()
    add_library(terreate_geometry_header_check OBJECT ${_terreate_geometry_header_sources})
    target_link_libraries(terreate_geometry_header_check PRIVATE Terreate::Geometry)
    terreate_configure_target(terreate_geometry_header_check)
  endif()

  # #286 part 1: the CPU-only Rendering data (Transform, View, projection). The tests link
  # Rendering (and through it Geometry and Core) and nothing else: no Asset, Graphics, Platform,
  # Vulkan or GLFW. They are compiled with -ffp-contract=off like the library, so that the golden
  # hashes do not depend on the contraction default of the compiler.
  if(TERREATE_BUILD_RENDERING)
    foreach(_terreate_rendering_test IN ITEMS transform view integration light depth_sort material)
      add_executable(terreate_rendering_${_terreate_rendering_test}_tests
        tests/test_rendering_${_terreate_rendering_test}.cpp)
      target_link_libraries(terreate_rendering_${_terreate_rendering_test}_tests PRIVATE Terreate::Rendering)
      target_compile_options(terreate_rendering_${_terreate_rendering_test}_tests PRIVATE
        "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
      terreate_configure_target(terreate_rendering_${_terreate_rendering_test}_tests)
      add_test(NAME rendering.${_terreate_rendering_test}
        COMMAND terreate_rendering_${_terreate_rendering_test}_tests)
      set_tests_properties(rendering.${_terreate_rendering_test} PROPERTIES
        PASS_REGULAR_EXPRESSION "rendering\\.${_terreate_rendering_test}: ${_terreate_rendering_test}=PASS"
        FAIL_REGULAR_EXPRESSION "rendering\\.${_terreate_rendering_test}: (assertion=FAIL|.*BLOCKED)")
    endforeach()

    # Header self-containment: every public header compiles alone as the first and only include.
    set(_terreate_rendering_header_sources "")
    foreach(_terreate_rendering_header IN ITEMS rendering_error transform view light depth_sort material)
      set(_terreate_rendering_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/rendering_header_check/${_terreate_rendering_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_rendering_header_source}"
        CONTENT "#include <terreate/rendering/${_terreate_rendering_header}.hpp>\n")
      list(APPEND _terreate_rendering_header_sources "${_terreate_rendering_header_source}")
    endforeach()
    add_library(terreate_rendering_header_check OBJECT ${_terreate_rendering_header_sources})
    target_link_libraries(terreate_rendering_header_check PRIVATE Terreate::Rendering)
    terreate_configure_target(terreate_rendering_header_check)
  endif()

  # #299 part 1: the CPU-only Ui layout. The tests link Ui (and through it Core) and nothing
  # else: no Asset, Geometry, Graphics, Platform, Vulkan or GLFW. Their own compile uses
  # -ffp-contract=off like the library, so the golden hash does not depend on the contraction
  # default of the compiler.
  if(TERREATE_BUILD_UI)
    foreach(_terreate_ui_test IN ITEMS nodes anchors stack measure scale hit pointer focus session scroll scroll_input scroll_property semantics)
      add_executable(terreate_ui_${_terreate_ui_test}_tests tests/test_ui_${_terreate_ui_test}.cpp)
      target_link_libraries(terreate_ui_${_terreate_ui_test}_tests PRIVATE Terreate::Ui)
      target_compile_options(terreate_ui_${_terreate_ui_test}_tests PRIVATE
        "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
      terreate_configure_target(terreate_ui_${_terreate_ui_test}_tests)
      add_test(NAME ui.${_terreate_ui_test} COMMAND terreate_ui_${_terreate_ui_test}_tests)
      set_tests_properties(ui.${_terreate_ui_test} PROPERTIES
        PASS_REGULAR_EXPRESSION "ui\\.${_terreate_ui_test}: ${_terreate_ui_test}=PASS"
        FAIL_REGULAR_EXPRESSION "ui\\.${_terreate_ui_test}: (assertion=FAIL|.*BLOCKED)")
    endforeach()

    # Header self-containment: every public header compiles alone as the first and only include.
    set(_terreate_ui_header_sources "")
    foreach(_terreate_ui_header IN ITEMS ui_error types node layout input interaction semantics)
      set(_terreate_ui_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/ui_header_check/${_terreate_ui_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_ui_header_source}"
        CONTENT "#include <terreate/ui/${_terreate_ui_header}.hpp>\n")
      list(APPEND _terreate_ui_header_sources "${_terreate_ui_header_source}")
    endforeach()
    add_library(terreate_ui_header_check OBJECT ${_terreate_ui_header_sources})
    target_link_libraries(terreate_ui_header_check PRIVATE Terreate::Ui)
    terreate_configure_target(terreate_ui_header_check)
  endif()

  # #286 part 3: the CPU-only Asset-Rendering Integration. The test links the Integration (Asset,
  # Rendering, Geometry, Core) and nothing else: no Graphics, Platform, Vulkan or GLFW.
  if(TERREATE_BUILD_INTEGRATION_ASSET_RENDERING)
    add_executable(terreate_integration_asset_rendering_tests
      tests/test_integration_asset_rendering.cpp)
    target_link_libraries(terreate_integration_asset_rendering_tests PRIVATE
      Terreate::IntegrationAssetRendering)
    terreate_configure_target(terreate_integration_asset_rendering_tests)
    add_test(NAME integration.asset_rendering
      COMMAND terreate_integration_asset_rendering_tests)
    set_tests_properties(integration.asset_rendering PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_rendering: asset_rendering=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_rendering: (assertion=FAIL|.*BLOCKED)")

    set(_terreate_asset_rendering_header_sources "")
    foreach(_terreate_asset_rendering_header IN ITEMS transform light material world)
      set(_terreate_asset_rendering_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/asset_rendering_header_check/${_terreate_asset_rendering_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_asset_rendering_header_source}"
        CONTENT "#include <terreate/integration/asset_rendering/${_terreate_asset_rendering_header}.hpp>\n")
      list(APPEND _terreate_asset_rendering_header_sources
        "${_terreate_asset_rendering_header_source}")
    endforeach()
    add_library(terreate_asset_rendering_header_check OBJECT
      ${_terreate_asset_rendering_header_sources})
    target_link_libraries(terreate_asset_rendering_header_check PRIVATE
      Terreate::IntegrationAssetRendering)
    terreate_configure_target(terreate_asset_rendering_header_check)
  endif()

  # #590: the CPU-only Asset-Ui Integration. The test links the Integration (Asset, Ui, Core) and
  # nothing else: no Adapter, Graphics, Vulkan or GLFW; the text is shaped by the reference shapers
  # over a programmatic font. -ffp-contract=off like Ui, so the golden hash does not depend on the
  # contraction default of the compiler.
  if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
    add_executable(terreate_integration_asset_ui_tests tests/test_integration_asset_ui.cpp)
    target_link_libraries(terreate_integration_asset_ui_tests PRIVATE
      Terreate::IntegrationAssetUi)
    target_compile_options(terreate_integration_asset_ui_tests PRIVATE
      "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
    terreate_configure_target(terreate_integration_asset_ui_tests)
    add_test(NAME integration.asset_ui COMMAND terreate_integration_asset_ui_tests)
    set_tests_properties(integration.asset_ui PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_ui: asset_ui=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_ui: (assertion=FAIL|.*BLOCKED)")

    # Header self-containment: every public header compiles alone as the first and only include.
    set(_terreate_asset_ui_header_sources "")
    foreach(_terreate_asset_ui_header IN ITEMS asset_ui_error text_measure)
      set(_terreate_asset_ui_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/asset_ui_header_check/${_terreate_asset_ui_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_asset_ui_header_source}"
        CONTENT "#include <terreate/integration/asset_ui/${_terreate_asset_ui_header}.hpp>\n")
      list(APPEND _terreate_asset_ui_header_sources "${_terreate_asset_ui_header_source}")
    endforeach()
    add_library(terreate_asset_ui_header_check OBJECT ${_terreate_asset_ui_header_sources})
    target_link_libraries(terreate_asset_ui_header_check PRIVATE Terreate::IntegrationAssetUi)
    terreate_configure_target(terreate_asset_ui_header_check)
  endif()

  # #300 part 1b: the Platform-Ui Integration. The test links the Integration (Platform, Ui, Core)
  # and builds Platform events by hand: no window, no GLFW call, no display.
  if(TERREATE_BUILD_INTEGRATION_PLATFORM_UI)
    add_executable(terreate_integration_platform_ui_tests tests/test_integration_platform_ui.cpp)
    target_link_libraries(terreate_integration_platform_ui_tests PRIVATE
      Terreate::IntegrationPlatformUi)
    terreate_configure_target(terreate_integration_platform_ui_tests)
    add_test(NAME integration.platform_ui COMMAND terreate_integration_platform_ui_tests)
    set_tests_properties(integration.platform_ui PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.platform_ui: platform_ui=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.platform_ui: (assertion=FAIL|.*BLOCKED)")

    # Header self-containment: every public header compiles alone as the first and only include.
    set(_terreate_platform_ui_header_sources "")
    foreach(_terreate_platform_ui_header IN ITEMS platform_ui_error convert)
      set(_terreate_platform_ui_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/platform_ui_header_check/${_terreate_platform_ui_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_platform_ui_header_source}"
        CONTENT "#include <terreate/integration/platform_ui/${_terreate_platform_ui_header}.hpp>\n")
      list(APPEND _terreate_platform_ui_header_sources "${_terreate_platform_ui_header_source}")
    endforeach()
    add_library(terreate_platform_ui_header_check OBJECT ${_terreate_platform_ui_header_sources})
    target_link_libraries(terreate_platform_ui_header_check PRIVATE Terreate::IntegrationPlatformUi)
    terreate_configure_target(terreate_platform_ui_header_check)
  endif()

  # #287 part 1: the Rendering-Graphics Integration (Rendering, Graphics, Geometry, Core; no Asset).
  # The shaders test is CPU only (blobs validated and pinned, descriptions, push constant packing);
  # the drift test compares the GLSL SHA-256 recorded in src/mesh_spirv.cpp with the GLSL files and
  # needs no shader compiler; the GPU test draws offscreen and reads back.
  if(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS)
    add_executable(terreate_integration_rendering_graphics_mesh_shaders_tests
      tests/test_integration_rendering_graphics_mesh_shaders.cpp)
    target_link_libraries(terreate_integration_rendering_graphics_mesh_shaders_tests PRIVATE
      Terreate::IntegrationRenderingGraphics)
    terreate_configure_target(terreate_integration_rendering_graphics_mesh_shaders_tests)
    add_test(NAME integration.rendering_graphics.mesh_shaders
      COMMAND terreate_integration_rendering_graphics_mesh_shaders_tests)
    set_tests_properties(integration.rendering_graphics.mesh_shaders PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.rendering_graphics\\.mesh_shaders: mesh_shaders=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.rendering_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_test(NAME integration.rendering_graphics.mesh_shader_drift
      COMMAND ${CMAKE_COMMAND}
        -DTERREATE_MESH_RENDERING_GRAPHICS_DIR=${PROJECT_SOURCE_DIR}/integrations/rendering-graphics
        -P ${PROJECT_SOURCE_DIR}/integrations/rendering-graphics/shaders/check_mesh_spirv.cmake)
    set_tests_properties(integration.rendering_graphics.mesh_shader_drift PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.rendering_graphics\\.mesh_shader_drift: mesh_shader_drift=PASS")

    add_executable(terreate_integration_rendering_graphics_mesh_draw_tests
      tests/test_integration_rendering_graphics_mesh_draw.cpp)
    target_link_libraries(terreate_integration_rendering_graphics_mesh_draw_tests PRIVATE
      Terreate::IntegrationRenderingGraphics)
    terreate_configure_target(terreate_integration_rendering_graphics_mesh_draw_tests)
    add_test(NAME integration.rendering_graphics.mesh_draw
      COMMAND terreate_integration_rendering_graphics_mesh_draw_tests)
    set_tests_properties(integration.rendering_graphics.mesh_draw PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.rendering_graphics\\.mesh_draw: mesh_draw=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION
        "integration\\.rendering_graphics\\.mesh_draw: mesh_draw=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.rendering_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    add_executable(terreate_integration_rendering_graphics_pbr_shaders_tests
      tests/test_integration_rendering_graphics_pbr_shaders.cpp)
    target_link_libraries(terreate_integration_rendering_graphics_pbr_shaders_tests PRIVATE
      Terreate::IntegrationRenderingGraphics)
    terreate_configure_target(terreate_integration_rendering_graphics_pbr_shaders_tests)
    add_test(NAME integration.rendering_graphics.pbr_shaders
      COMMAND terreate_integration_rendering_graphics_pbr_shaders_tests)
    set_tests_properties(integration.rendering_graphics.pbr_shaders PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.rendering_graphics\\.pbr_shaders: pbr_shaders=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.rendering_graphics.*: (assertion=FAIL|.*BLOCKED)")

    # #289 part 2: the PBR preset drawn offscreen and read back, compared with a CPU twin of the
    # shader (needs the Asset-Graphics Integration for the meshes, textures and the IBL upload, and
    # examples/ibl/ibl_content.hpp for the procedural environment).
    if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
      add_executable(terreate_integration_rendering_graphics_pbr_draw_tests
        tests/test_integration_rendering_graphics_pbr_draw.cpp)
      target_link_libraries(terreate_integration_rendering_graphics_pbr_draw_tests PRIVATE
        Terreate::IntegrationRenderingGraphics Terreate::IntegrationAssetGraphics)
      target_include_directories(terreate_integration_rendering_graphics_pbr_draw_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/ibl")
      terreate_configure_target(terreate_integration_rendering_graphics_pbr_draw_tests)
      add_test(NAME integration.rendering_graphics.pbr_draw
        COMMAND terreate_integration_rendering_graphics_pbr_draw_tests)
      set_tests_properties(integration.rendering_graphics.pbr_draw PROPERTIES
        PASS_REGULAR_EXPRESSION
          "integration\\.rendering_graphics\\.pbr_draw: pbr_draw=PASS validation-layer=PASS"
        SKIP_REGULAR_EXPRESSION
          "integration\\.rendering_graphics\\.pbr_draw: pbr_draw=SKIP"
        FAIL_REGULAR_EXPRESSION
          "integration\\.rendering_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    endif()

    # The scene of examples/mesh (mesh upload through the Asset-Graphics Integration, the mesh
    # shaders and the draw recorder) drawn offscreen with the example's own header and read back.
    if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
      add_executable(terreate_example_mesh_scene_tests tests/test_example_mesh_scene.cpp)
      target_link_libraries(terreate_example_mesh_scene_tests PRIVATE
        Terreate::IntegrationRenderingGraphics Terreate::IntegrationAssetGraphics)
      target_include_directories(terreate_example_mesh_scene_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/mesh")
      terreate_configure_target(terreate_example_mesh_scene_tests)
      add_test(NAME example.mesh_scene COMMAND terreate_example_mesh_scene_tests)
      set_tests_properties(example.mesh_scene PROPERTIES
        PASS_REGULAR_EXPRESSION "example\\.mesh_scene: mesh_scene=PASS validation-layer=PASS"
        SKIP_REGULAR_EXPRESSION "example\\.mesh_scene: mesh_scene=SKIP"
        FAIL_REGULAR_EXPRESSION
          "example\\.mesh_scene: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    endif()

    # The scene of examples/pbr (the PBR preset: a grid of spheres and a glTF-like material, the
    # environment of examples/ibl) drawn offscreen with the example's own header and read back.
    if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
      add_executable(terreate_example_pbr_scene_tests tests/test_example_pbr_scene.cpp)
      target_link_libraries(terreate_example_pbr_scene_tests PRIVATE
        Terreate::IntegrationRenderingGraphics Terreate::IntegrationAssetGraphics)
      target_include_directories(terreate_example_pbr_scene_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/pbr" "${PROJECT_SOURCE_DIR}/examples/ibl")
      terreate_configure_target(terreate_example_pbr_scene_tests)
      add_test(NAME example.pbr_scene COMMAND terreate_example_pbr_scene_tests)
      set_tests_properties(example.pbr_scene PROPERTIES
        PASS_REGULAR_EXPRESSION "example\\.pbr_scene: pbr_scene=PASS validation-layer=PASS"
        SKIP_REGULAR_EXPRESSION "example\\.pbr_scene: pbr_scene=SKIP"
        FAIL_REGULAR_EXPRESSION
          "example\\.pbr_scene: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    endif()

    # The glTF viewer (examples/gltf, refs #286 #287 #289 #290): its CPU half (the model generated
    # in code, decoding, the plan with the world matrices, the camera and the reporting) needs no
    # device, and its scene drawn offscreen with the example's own header is read back.
    if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS AND TERREATE_BUILD_INTEGRATION_ASSET_RENDERING
       AND TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF AND TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
      add_executable(terreate_example_gltf_plan_tests tests/test_example_gltf_plan.cpp)
      target_link_libraries(terreate_example_gltf_plan_tests PRIVATE
        Terreate::IntegrationAssetRendering Terreate::AdapterAssetGltfCgltf
        Terreate::AdapterAssetImageStb)
      target_include_directories(terreate_example_gltf_plan_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/gltf")
      terreate_configure_target(terreate_example_gltf_plan_tests)
      add_test(NAME example.gltf_plan COMMAND terreate_example_gltf_plan_tests)
      set_tests_properties(example.gltf_plan PROPERTIES
        PASS_REGULAR_EXPRESSION "example\\.gltf_plan: gltf_plan=PASS"
        FAIL_REGULAR_EXPRESSION "example\\.gltf_plan: assertion=FAIL")

      add_executable(terreate_example_gltf_scene_tests tests/test_example_gltf_scene.cpp)
      target_link_libraries(terreate_example_gltf_scene_tests PRIVATE
        Terreate::IntegrationRenderingGraphics Terreate::IntegrationAssetGraphics
        Terreate::IntegrationAssetRendering Terreate::AdapterAssetGltfCgltf
        Terreate::AdapterAssetImageStb)
      target_include_directories(terreate_example_gltf_scene_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/gltf" "${PROJECT_SOURCE_DIR}/examples/pbr"
        "${PROJECT_SOURCE_DIR}/examples/ibl")
      terreate_configure_target(terreate_example_gltf_scene_tests)
      add_test(NAME example.gltf_scene COMMAND terreate_example_gltf_scene_tests)
      set_tests_properties(example.gltf_scene PROPERTIES
        PASS_REGULAR_EXPRESSION "example\\.gltf_scene: gltf_scene=PASS validation-layer=PASS"
        SKIP_REGULAR_EXPRESSION "example\\.gltf_scene: gltf_scene=SKIP"
        FAIL_REGULAR_EXPRESSION
          "example\\.gltf_scene: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    endif()

    set(_terreate_rendering_graphics_header_sources "")
    foreach(_terreate_rendering_graphics_header IN ITEMS mesh_shaders mesh_draw pbr_shaders pbr_draw)
      set(_terreate_rendering_graphics_header_source
        "${CMAKE_CURRENT_BINARY_DIR}/rendering_graphics_header_check/${_terreate_rendering_graphics_header}.cpp")
      file(GENERATE OUTPUT "${_terreate_rendering_graphics_header_source}"
        CONTENT "#include <terreate/integration/rendering_graphics/${_terreate_rendering_graphics_header}.hpp>\n")
      list(APPEND _terreate_rendering_graphics_header_sources
        "${_terreate_rendering_graphics_header_source}")
    endforeach()
    add_library(terreate_rendering_graphics_header_check OBJECT
      ${_terreate_rendering_graphics_header_sources})
    target_link_libraries(terreate_rendering_graphics_header_check PRIVATE
      Terreate::IntegrationRenderingGraphics)
    terreate_configure_target(terreate_rendering_graphics_header_check)
  endif()

  if(TERREATE_BUILD_GRAPHICS)
    add_executable(terreate_graphics_diagnostics_tests
      tests/test_graphics_diagnostics.cpp)
    target_link_libraries(terreate_graphics_diagnostics_tests
      PRIVATE Terreate::Graphics)
    target_include_directories(terreate_graphics_diagnostics_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/modules/graphics/src")
    terreate_configure_target(terreate_graphics_diagnostics_tests)
    add_test(NAME graphics.diagnostics COMMAND terreate_graphics_diagnostics_tests)

    add_executable(terreate_graphics_instance_tests
      tests/test_graphics_instance.cpp)
    target_link_libraries(terreate_graphics_instance_tests
      PRIVATE Terreate::Graphics)
    target_include_directories(terreate_graphics_instance_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/modules/graphics/src")
    terreate_configure_target(terreate_graphics_instance_tests)
    add_test(NAME graphics.instance COMMAND terreate_graphics_instance_tests)
    set_tests_properties(graphics.instance PROPERTIES
      PASS_REGULAR_EXPRESSION
        "graphics\\.instance: headless-instance=PASS")

    add_executable(terreate_graphics_physical_device_tests
      tests/test_graphics_physical_device.cpp)
    target_link_libraries(terreate_graphics_physical_device_tests
      PRIVATE Terreate::Graphics)
    target_include_directories(terreate_graphics_physical_device_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/modules/graphics/src")
    terreate_configure_target(terreate_graphics_physical_device_tests)
    add_test(NAME graphics.physical_device
      COMMAND terreate_graphics_physical_device_tests)
    set_tests_properties(graphics.physical_device PROPERTIES
      PASS_REGULAR_EXPRESSION
        "graphics\\.physical-device: headless-query=PASS")

    add_executable(terreate_graphics_device_tests
      tests/test_graphics_device.cpp)
    target_link_libraries(terreate_graphics_device_tests
      PRIVATE Terreate::Graphics)
    target_include_directories(terreate_graphics_device_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/modules/graphics/src")
    terreate_configure_target(terreate_graphics_device_tests)
    add_test(NAME graphics.device COMMAND terreate_graphics_device_tests)
    set_tests_properties(graphics.device PROPERTIES
      PASS_REGULAR_EXPRESSION
        "graphics\\.device: headless-device=PASS"
      FAIL_REGULAR_EXPRESSION
        "graphics\\.device: assertion=FAIL")

    add_executable(terreate_graphics_allocator_tests tests/test_graphics_allocator.cpp)
    target_link_libraries(terreate_graphics_allocator_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_allocator_tests PRIVATE
      "-Wl,--wrap=vmaCreateAllocator" "-Wl,--wrap=vmaDestroyAllocator")
    terreate_configure_target(terreate_graphics_allocator_tests)
    add_test(NAME graphics.allocator COMMAND terreate_graphics_allocator_tests)
    set_tests_properties(graphics.allocator PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.allocator: headless-allocator=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.allocator: assertion=FAIL")

    add_executable(terreate_graphics_buffer_tests tests/test_graphics_buffer.cpp)
    target_link_libraries(terreate_graphics_buffer_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_buffer_tests PRIVATE
      "-Wl,--wrap=vmaCreateBuffer" "-Wl,--wrap=vmaDestroyBuffer"
      "-Wl,--wrap=vmaMapMemory" "-Wl,--wrap=vmaFlushAllocation"
      "-Wl,--wrap=vmaInvalidateAllocation")
    terreate_configure_target(terreate_graphics_buffer_tests)
    add_test(NAME graphics.buffer COMMAND terreate_graphics_buffer_tests)
    set_tests_properties(graphics.buffer PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.buffer: headless-buffer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.buffer: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_command_tests tests/test_graphics_command.cpp)
    target_link_libraries(terreate_graphics_command_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_command_tests PRIVATE
      "-Wl,--wrap=vkCreateCommandPool" "-Wl,--wrap=vkDestroyCommandPool"
      "-Wl,--wrap=vkAllocateCommandBuffers"
      "-Wl,--wrap=vkBeginCommandBuffer" "-Wl,--wrap=vkEndCommandBuffer"
      "-Wl,--wrap=vkResetCommandBuffer" "-Wl,--wrap=vkResetCommandPool"
      "-Wl,--wrap=vkDeviceWaitIdle")
    terreate_configure_target(terreate_graphics_command_tests)
    add_test(NAME graphics.command COMMAND terreate_graphics_command_tests)
    set_tests_properties(graphics.command PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.command: headless-command=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.command: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_submission_tests tests/test_graphics_submission.cpp)
    target_link_libraries(terreate_graphics_submission_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_submission_tests PRIVATE
      "-Wl,--wrap=vkQueueSubmit2" "-Wl,--wrap=vkGetFenceStatus"
      "-Wl,--wrap=vkWaitForFences" "-Wl,--wrap=vkGetSemaphoreCounterValue"
      "-Wl,--wrap=vkWaitSemaphores")
    terreate_configure_target(terreate_graphics_submission_tests)
    add_test(NAME graphics.submission COMMAND terreate_graphics_submission_tests)
    set_tests_properties(graphics.submission PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.submission: headless-fence=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.submission: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.submission.timeline COMMAND terreate_graphics_submission_tests timeline)
    set_tests_properties(graphics.submission.timeline PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.submission: headless-timeline=PASS"
      SKIP_RETURN_CODE 77
      FAIL_REGULAR_EXPRESSION "graphics\\.submission: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_blit_image_tests tests/test_graphics_blit_image.cpp)
    target_link_libraries(terreate_graphics_blit_image_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_blit_image_tests PRIVATE
      "-Wl,--wrap=vkCmdBlitImage2" "-Wl,--wrap=vkDeviceWaitIdle")
    terreate_configure_target(terreate_graphics_blit_image_tests)
    add_test(NAME graphics.blit_image COMMAND terreate_graphics_blit_image_tests)
    set_tests_properties(graphics.blit_image PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.blit_image: headless-blit=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.blit_image: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_transfer_commands_tests tests/test_graphics_transfer_commands.cpp)
    target_link_libraries(terreate_graphics_transfer_commands_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_transfer_commands_tests PRIVATE
      "-Wl,--wrap=vkCmdPipelineBarrier2" "-Wl,--wrap=vkCmdCopyBuffer2"
      "-Wl,--wrap=vkCmdCopyImage2" "-Wl,--wrap=vkCmdCopyBufferToImage2"
      "-Wl,--wrap=vkCmdCopyImageToBuffer2" "-Wl,--wrap=vkDeviceWaitIdle")
    terreate_configure_target(terreate_graphics_transfer_commands_tests)
    add_test(NAME graphics.transfer_commands COMMAND terreate_graphics_transfer_commands_tests)
    set_tests_properties(graphics.transfer_commands PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.transfer_commands: headless-transfer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.transfer_commands: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_upload_batch_tests tests/test_graphics_upload_batch.cpp)
    target_link_libraries(terreate_graphics_upload_batch_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_upload_batch_tests PRIVATE
      "-Wl,--wrap=vkCmdCopyBuffer2" "-Wl,--wrap=vkQueueSubmit2"
      "-Wl,--wrap=vkGetFenceStatus" "-Wl,--wrap=vkDeviceWaitIdle"
      "-Wl,--wrap=vmaMapMemory" "-Wl,--wrap=vmaFlushAllocation"
      "-Wl,--wrap=vmaDestroyBuffer")
    terreate_configure_target(terreate_graphics_upload_batch_tests)
    add_test(NAME graphics.upload_batch COMMAND terreate_graphics_upload_batch_tests)
    set_tests_properties(graphics.upload_batch PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.upload_batch: headless-buffer-upload=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.upload_batch: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_readback_batch_tests tests/test_graphics_readback_batch.cpp)
    target_link_libraries(terreate_graphics_readback_batch_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_readback_batch_tests PRIVATE
      "-Wl,--wrap=vkCmdCopyBuffer2" "-Wl,--wrap=vkQueueSubmit2"
      "-Wl,--wrap=vkGetFenceStatus" "-Wl,--wrap=vkDeviceWaitIdle"
      "-Wl,--wrap=vmaMapMemory" "-Wl,--wrap=vmaInvalidateAllocation"
      "-Wl,--wrap=vmaDestroyBuffer")
    terreate_configure_target(terreate_graphics_readback_batch_tests)
    add_test(NAME graphics.readback_batch COMMAND terreate_graphics_readback_batch_tests)
    set_tests_properties(graphics.readback_batch PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.readback_batch: headless-buffer-readback=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.readback_batch: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_buffer_roundtrip_tests
      tests/test_graphics_buffer_roundtrip.cpp)
    target_link_libraries(terreate_graphics_buffer_roundtrip_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_buffer_roundtrip_tests PRIVATE
      "-Wl,--wrap=vkCmdCopyBuffer2" "-Wl,--wrap=vkCmdPipelineBarrier2"
      "-Wl,--wrap=vkQueueSubmit2" "-Wl,--wrap=vkGetFenceStatus"
      "-Wl,--wrap=vkDeviceWaitIdle" "-Wl,--wrap=vmaMapMemory"
      "-Wl,--wrap=vmaFlushAllocation" "-Wl,--wrap=vmaInvalidateAllocation"
      "-Wl,--wrap=vmaDestroyBuffer")
    terreate_configure_target(terreate_graphics_buffer_roundtrip_tests)
    add_test(NAME graphics.buffer_roundtrip COMMAND terreate_graphics_buffer_roundtrip_tests)
    set_tests_properties(graphics.buffer_roundtrip PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.buffer_roundtrip: headless-buffer-roundtrip=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.buffer_roundtrip: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_image_upload_batch_tests
      tests/test_graphics_image_upload_batch.cpp)
    target_link_libraries(terreate_graphics_image_upload_batch_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_image_upload_batch_tests PRIVATE
      "-Wl,--wrap=vkCmdCopyBufferToImage2" "-Wl,--wrap=vkCmdCopyImageToBuffer2"
      "-Wl,--wrap=vkCmdCopyBuffer2" "-Wl,--wrap=vkCmdPipelineBarrier2"
      "-Wl,--wrap=vkQueueSubmit2" "-Wl,--wrap=vkGetFenceStatus"
      "-Wl,--wrap=vmaDestroyBuffer" "-Wl,--wrap=vkDeviceWaitIdle")
    terreate_configure_target(terreate_graphics_image_upload_batch_tests)
    add_test(NAME graphics.image_upload_batch COMMAND terreate_graphics_image_upload_batch_tests)
    set_tests_properties(graphics.image_upload_batch PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.image_upload_batch: headless-rgba8-image=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.image_upload_batch: (assertion=FAIL|.*BLOCKED)")

    # The upload batch's Image upload covers the uncompressed single-plane color
    # formats. Per format SKIP lines name the reason; only "no format tested" is SKIP.
    add_executable(terreate_graphics_image_upload_formats_tests
      tests/test_graphics_image_upload_formats.cpp)
    target_link_libraries(terreate_graphics_image_upload_formats_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_image_upload_formats_tests)
    add_test(NAME graphics.image_upload_formats COMMAND terreate_graphics_image_upload_formats_tests)
    set_tests_properties(graphics.image_upload_formats PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.image_upload_formats: formats=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.image_upload_formats: formats=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.image_upload_formats: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_image_readback_batch_tests
      tests/test_graphics_image_readback_batch.cpp)
    target_link_libraries(terreate_graphics_image_readback_batch_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_image_readback_batch_tests PRIVATE
      "-Wl,--wrap=vkCmdCopyBufferToImage2" "-Wl,--wrap=vkCmdCopyImageToBuffer2"
      "-Wl,--wrap=vkCmdCopyBuffer2" "-Wl,--wrap=vkCmdPipelineBarrier2"
      "-Wl,--wrap=vkQueueSubmit2" "-Wl,--wrap=vkGetFenceStatus"
      "-Wl,--wrap=vkDeviceWaitIdle" "-Wl,--wrap=vmaMapMemory"
      "-Wl,--wrap=vmaInvalidateAllocation" "-Wl,--wrap=vmaDestroyBuffer")
    terreate_configure_target(terreate_graphics_image_readback_batch_tests)
    add_test(NAME graphics.image_readback_batch COMMAND terreate_graphics_image_readback_batch_tests)
    set_tests_properties(graphics.image_readback_batch PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.image_readback_batch: headless-rgba8-image-readback=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.image_readback_batch: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_retirement_tests tests/test_graphics_retirement.cpp)
    target_link_libraries(terreate_graphics_retirement_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_retirement_tests PRIVATE
      "-Wl,--wrap=vkGetFenceStatus"
      "-Wl,--wrap=vmaDestroyBuffer"
      "-Wl,--wrap=vkGetSemaphoreCounterValue"
      "-Wl,--wrap=vkDeviceWaitIdle")
    terreate_configure_target(terreate_graphics_retirement_tests)
    add_test(NAME graphics.retirement COMMAND terreate_graphics_retirement_tests)
    set_tests_properties(graphics.retirement PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.retirement: headless-fence=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.retirement: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.retirement.timeline
      COMMAND terreate_graphics_retirement_tests timeline)
    set_tests_properties(graphics.retirement.timeline PROPERTIES
      SKIP_RETURN_CODE 77
      PASS_REGULAR_EXPRESSION "graphics\\.retirement: headless-timeline=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.retirement: (assertion=FAIL|.*BLOCKED)")

    add_test(NAME graphics.retirement.multiqueue
      COMMAND terreate_graphics_retirement_tests multiqueue)
    set_tests_properties(graphics.retirement.multiqueue PROPERTIES
      SKIP_RETURN_CODE 77
      PASS_REGULAR_EXPRESSION "graphics\\.retirement: true-multi-queue=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.retirement: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_shader_module_tests
      tests/test_graphics_shader_module.cpp)
    target_link_libraries(terreate_graphics_shader_module_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_shader_module_tests PRIVATE
      "-Wl,--wrap=vkCreateShaderModule" "-Wl,--wrap=vkDestroyShaderModule")
    terreate_configure_target(terreate_graphics_shader_module_tests)
    add_test(NAME graphics.spirv_binary COMMAND terreate_graphics_shader_module_tests cpu)
    set_tests_properties(graphics.spirv_binary PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.spirv_binary: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.shader_module: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.shader_module COMMAND terreate_graphics_shader_module_tests gpu)
    set_tests_properties(graphics.shader_module PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.shader_module: headless-native=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.shader_module: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_descriptor_set_layout_tests
      tests/test_graphics_descriptor_set_layout.cpp)
    target_link_libraries(terreate_graphics_descriptor_set_layout_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_descriptor_set_layout_tests PRIVATE
      "-Wl,--wrap=vkCreateDescriptorSetLayout" "-Wl,--wrap=vkDestroyDescriptorSetLayout")
    terreate_configure_target(terreate_graphics_descriptor_set_layout_tests)
    add_test(NAME graphics.descriptor_set_layout.cpu
      COMMAND terreate_graphics_descriptor_set_layout_tests cpu)
    set_tests_properties(graphics.descriptor_set_layout.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.descriptor_set_layout\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_set_layout.*: (assertion=FAIL|.*BLOCKED|.*SKIP)")
    add_test(NAME graphics.descriptor_set_layout
      COMMAND terreate_graphics_descriptor_set_layout_tests gpu)
    set_tests_properties(graphics.descriptor_set_layout PROPERTIES
      PASS_REGULAR_EXPRESSION
        "graphics\\.descriptor_set_layout: headless-native=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_set_layout.*: (assertion=FAIL|.*BLOCKED|.*SKIP)")

    add_executable(terreate_graphics_descriptor_pool_tests tests/test_graphics_descriptor_pool.cpp)
    target_link_libraries(terreate_graphics_descriptor_pool_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_descriptor_pool_tests PRIVATE
      "-Wl,--wrap=vkCreateDescriptorPool" "-Wl,--wrap=vkDestroyDescriptorPool"
      "-Wl,--wrap=vkAllocateDescriptorSets" "-Wl,--wrap=vkFreeDescriptorSets"
      "-Wl,--wrap=vkResetDescriptorPool")
    terreate_configure_target(terreate_graphics_descriptor_pool_tests)
    add_test(NAME graphics.descriptor_pool.cpu COMMAND terreate_graphics_descriptor_pool_tests cpu)
    set_tests_properties(graphics.descriptor_pool.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.descriptor_pool\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_pool.*: (assertion=FAIL|.*BLOCKED|.*SKIP)")
    add_test(NAME graphics.descriptor_pool COMMAND terreate_graphics_descriptor_pool_tests gpu)
    set_tests_properties(graphics.descriptor_pool PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.descriptor_pool: headless-native=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_pool.*: (assertion=FAIL|.*BLOCKED|.*SKIP)")

    add_executable(terreate_graphics_descriptor_write_tests tests/test_graphics_descriptor_write.cpp)
    target_link_libraries(terreate_graphics_descriptor_write_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_descriptor_write_tests PRIVATE
      "-Wl,--wrap=vkUpdateDescriptorSets")
    terreate_configure_target(terreate_graphics_descriptor_write_tests)
    add_test(NAME graphics.descriptor_write.cpu COMMAND terreate_graphics_descriptor_write_tests cpu)
    set_tests_properties(graphics.descriptor_write.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.descriptor_write\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_write.*: (assertion=FAIL|.*BLOCKED|.*SKIP)")
    add_test(NAME graphics.descriptor_write COMMAND terreate_graphics_descriptor_write_tests gpu)
    set_tests_properties(graphics.descriptor_write PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.descriptor_write: headless-native=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_write.*: (assertion=FAIL|.*BLOCKED|.*SKIP)")

    add_executable(terreate_graphics_pipeline_tests tests/test_graphics_pipeline.cpp)
    target_link_libraries(terreate_graphics_pipeline_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_pipeline_tests PRIVATE
      "-Wl,--wrap=vkCreatePipelineLayout" "-Wl,--wrap=vkDestroyPipelineLayout"
      "-Wl,--wrap=vkCreateComputePipelines" "-Wl,--wrap=vkDestroyPipeline")
    terreate_configure_target(terreate_graphics_pipeline_tests)
    add_test(NAME graphics.pipeline.cpu COMMAND terreate_graphics_pipeline_tests cpu)
    set_tests_properties(graphics.pipeline.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.pipeline\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.pipeline\\.cpu: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.pipeline_layout COMMAND terreate_graphics_pipeline_tests layout)
    set_tests_properties(graphics.pipeline_layout PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.pipeline_layout: headless-native=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.pipeline_layout: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.compute_pipeline COMMAND terreate_graphics_pipeline_tests compute)
    set_tests_properties(graphics.compute_pipeline PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.compute_pipeline: headless-native=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.compute_pipeline: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_graphics_pipeline_tests
      tests/test_graphics_graphics_pipeline.cpp)
    target_link_libraries(terreate_graphics_graphics_pipeline_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_graphics_pipeline_tests PRIVATE
      "-Wl,--wrap=vkCreateGraphicsPipelines" "-Wl,--wrap=vkDestroyPipeline")
    terreate_configure_target(terreate_graphics_graphics_pipeline_tests)
    add_test(NAME graphics.graphics_pipeline.cpu
      COMMAND terreate_graphics_graphics_pipeline_tests cpu)
    set_tests_properties(graphics.graphics_pipeline.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.graphics_pipeline\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.graphics_pipeline.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.graphics_pipeline
      COMMAND terreate_graphics_graphics_pipeline_tests gpu)
    set_tests_properties(graphics.graphics_pipeline PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.graphics_pipeline: headless-native=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.graphics_pipeline.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_pipeline_commands_tests
      tests/test_graphics_pipeline_commands.cpp)
    target_link_libraries(terreate_graphics_pipeline_commands_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_pipeline_commands_tests PRIVATE
      "-Wl,--wrap=vkCmdBindPipeline" "-Wl,--wrap=vkCmdBindDescriptorSets"
      "-Wl,--wrap=vkCmdPushConstants" "-Wl,--wrap=vkCmdDispatch")
    terreate_configure_target(terreate_graphics_pipeline_commands_tests)
    add_test(NAME graphics.pipeline_commands.cpu
      COMMAND terreate_graphics_pipeline_commands_tests cpu)
    set_tests_properties(graphics.pipeline_commands.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.pipeline_commands\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.pipeline_commands.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.pipeline_commands
      COMMAND terreate_graphics_pipeline_commands_tests gpu)
    set_tests_properties(graphics.pipeline_commands PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.pipeline_commands: headless-dispatch=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.pipeline_commands.*: (assertion=FAIL|.*BLOCKED)")

    # #340: the Debug Utils entry points are loaded through vkGetInstanceProcAddr,
    # so the test wraps that loader symbol to count the native calls.
    add_executable(terreate_graphics_debug_utils_tests
      tests/test_graphics_debug_utils.cpp)
    target_link_libraries(terreate_graphics_debug_utils_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_debug_utils_tests PRIVATE
      "-Wl,--wrap=vkGetInstanceProcAddr")
    terreate_configure_target(terreate_graphics_debug_utils_tests)
    add_test(NAME graphics.debug_utils.cpu
      COMMAND terreate_graphics_debug_utils_tests cpu)
    set_tests_properties(graphics.debug_utils.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.debug_utils\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.debug_utils.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.debug_utils
      COMMAND terreate_graphics_debug_utils_tests gpu)
    set_tests_properties(graphics.debug_utils PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.debug_utils: debug-utils=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.debug_utils: debug-utils=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.debug_utils.*: (assertion=FAIL|.*BLOCKED)")

    # #363: Surface ownership with no Platform and no Device. Destruction is
    # observed through the SurfaceDestroyer the test supplies, so no linker
    # interception is needed.
    add_executable(terreate_graphics_surface_tests tests/test_graphics_surface.cpp)
    target_link_libraries(terreate_graphics_surface_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_surface_tests)
    add_test(NAME graphics.surface.cpu COMMAND terreate_graphics_surface_tests cpu)
    set_tests_properties(graphics.surface.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.surface\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.surface.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.surface COMMAND terreate_graphics_surface_tests gpu)
    set_tests_properties(graphics.surface PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.surface: surface=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.surface: surface=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.surface.*: (assertion=FAIL|.*BLOCKED)")

    # #364: presentation support and requirements, with no Platform and no window.
    add_executable(terreate_graphics_presentation_tests tests/test_graphics_presentation.cpp)
    target_link_libraries(terreate_graphics_presentation_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_presentation_tests)
    add_test(NAME graphics.presentation.cpu COMMAND terreate_graphics_presentation_tests cpu)
    set_tests_properties(graphics.presentation.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.presentation\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.presentation.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.presentation COMMAND terreate_graphics_presentation_tests gpu)
    set_tests_properties(graphics.presentation PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.presentation: presentation=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.presentation: presentation=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.presentation.*: (assertion=FAIL|.*BLOCKED)")
    # #273: explicit Swapchain creation, with no Platform and no window.
    add_executable(terreate_graphics_swapchain_tests tests/test_graphics_swapchain.cpp)
    target_link_libraries(terreate_graphics_swapchain_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_swapchain_tests)
    add_test(NAME graphics.swapchain.cpu COMMAND terreate_graphics_swapchain_tests cpu)
    set_tests_properties(graphics.swapchain.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.swapchain COMMAND terreate_graphics_swapchain_tests gpu)
    set_tests_properties(graphics.swapchain PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain: swapchain=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.swapchain: swapchain=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain.*: (assertion=FAIL|.*BLOCKED)")
    # #274: explicit swapchain image acquire and present, with no Platform and no window.
    add_executable(terreate_graphics_swapchain_frame_tests tests/test_graphics_swapchain_frame.cpp)
    target_link_libraries(terreate_graphics_swapchain_frame_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_swapchain_frame_tests)
    add_test(NAME graphics.swapchain_frame.cpu COMMAND terreate_graphics_swapchain_frame_tests cpu)
    set_tests_properties(graphics.swapchain_frame.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain_frame\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain_frame.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.swapchain_frame COMMAND terreate_graphics_swapchain_frame_tests gpu)
    set_tests_properties(graphics.swapchain_frame PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain_frame: frames=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.swapchain_frame: frames=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain_frame.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    # #275: rendering into Swapchain images, with no Platform and no window.
    add_executable(terreate_graphics_swapchain_rendering_tests
      tests/test_graphics_swapchain_rendering.cpp)
    target_link_libraries(terreate_graphics_swapchain_rendering_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_swapchain_rendering_tests)
    add_test(NAME graphics.swapchain_rendering
      COMMAND terreate_graphics_swapchain_rendering_tests gpu)
    set_tests_properties(graphics.swapchain_rendering PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain_rendering: rendering=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.swapchain_rendering: rendering=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain_rendering.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    # #275: Swapchain recreation and multi-window independence, with no Platform and no window.
    add_executable(terreate_graphics_swapchain_recreation_tests
      tests/test_graphics_swapchain_recreation.cpp)
    target_link_libraries(terreate_graphics_swapchain_recreation_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_swapchain_recreation_tests)
    add_test(NAME graphics.swapchain_recreation
      COMMAND terreate_graphics_swapchain_recreation_tests gpu)
    set_tests_properties(graphics.swapchain_recreation PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain_recreation: recreation=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.swapchain_recreation: recreation=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain_recreation.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    # #275: old-generation Swapchain retirement with present fences, no Platform and no window.
    add_executable(terreate_graphics_swapchain_retirement_tests
      tests/test_graphics_swapchain_retirement.cpp)
    target_link_libraries(terreate_graphics_swapchain_retirement_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_swapchain_retirement_tests)
    add_test(NAME graphics.swapchain_retirement
      COMMAND terreate_graphics_swapchain_retirement_tests gpu)
    set_tests_properties(graphics.swapchain_retirement PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.swapchain_retirement: retirement=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.swapchain_retirement: retirement=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.swapchain_retirement.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    # #439: buffer memory intents (CPU and headless).
    add_executable(terreate_graphics_buffer_intent_tests tests/test_graphics_buffer_intent.cpp)
    target_link_libraries(terreate_graphics_buffer_intent_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_buffer_intent_tests)
    add_test(NAME graphics.buffer_intent.cpu COMMAND terreate_graphics_buffer_intent_tests cpu)
    set_tests_properties(graphics.buffer_intent.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.buffer_intent\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.buffer_intent.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.buffer_intent COMMAND terreate_graphics_buffer_intent_tests gpu)
    set_tests_properties(graphics.buffer_intent PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.buffer_intent: buffer_intent=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.buffer_intent.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #440: descriptor write builders and the pool description helper (headless).
    add_executable(terreate_graphics_descriptor_builders_tests tests/test_graphics_descriptor_builders.cpp)
    target_link_libraries(terreate_graphics_descriptor_builders_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_descriptor_builders_tests)
    add_test(NAME graphics.descriptor_builders COMMAND terreate_graphics_descriptor_builders_tests)
    set_tests_properties(graphics.descriptor_builders PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.descriptor_builders: descriptor_builders=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.descriptor_builders.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #438: format properties (CPU and headless).
    add_executable(terreate_graphics_format_properties_tests tests/test_graphics_format_properties.cpp)
    target_link_libraries(terreate_graphics_format_properties_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_format_properties_tests)
    add_test(NAME graphics.format_properties.cpu COMMAND terreate_graphics_format_properties_tests cpu)
    set_tests_properties(graphics.format_properties.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.format_properties\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.format_properties.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.format_properties COMMAND terreate_graphics_format_properties_tests gpu)
    set_tests_properties(graphics.format_properties PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.format_properties: format_properties=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.format_properties.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #341: QueryPool, timestamps, pipeline statistics, query results and memory statistics.
    # The CPU mode needs no device; the GPU mode requires the validation layer and prints
    # `note=SKIP` lines (never a silent pass) for a capability the device lacks.
    add_executable(terreate_graphics_query_pool_tests tests/test_graphics_query_pool.cpp)
    target_link_libraries(terreate_graphics_query_pool_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_query_pool_tests)
    add_test(NAME graphics.query_pool.cpu COMMAND terreate_graphics_query_pool_tests cpu)
    set_tests_properties(graphics.query_pool.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.query_pool\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.query_pool.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.query_pool COMMAND terreate_graphics_query_pool_tests gpu)
    set_tests_properties(graphics.query_pool PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.query_pool: query-pool=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.query_pool.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #329: application-owned transient Buffer/Image pools (CPU contract and headless GPU reuse).
    add_executable(terreate_graphics_transient_allocator_tests
      tests/test_graphics_transient_allocator.cpp)
    target_link_libraries(terreate_graphics_transient_allocator_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_transient_allocator_tests PRIVATE
      "-Wl,--wrap=vkGetFenceStatus" "-Wl,--wrap=vmaCreateBuffer" "-Wl,--wrap=vmaCreateImage")
    terreate_configure_target(terreate_graphics_transient_allocator_tests)
    add_test(NAME graphics.transient_allocator.cpu
      COMMAND terreate_graphics_transient_allocator_tests cpu)
    set_tests_properties(graphics.transient_allocator.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.transient_allocator\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.transient_allocator.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.transient_allocator
      COMMAND terreate_graphics_transient_allocator_tests gpu)
    set_tests_properties(graphics.transient_allocator PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.transient_allocator: transient-allocator=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.transient_allocator.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    # #330: PipelineCache, header compatibility, export/import and merge. The CPU mode needs no
    # device; the GPU mode requires the validation layer and prints `note=SKIP` lines (never a
    # silent pass) for a capability the device lacks.
    add_executable(terreate_graphics_pipeline_cache_tests tests/test_graphics_pipeline_cache.cpp)
    target_link_libraries(terreate_graphics_pipeline_cache_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_pipeline_cache_tests)
    add_test(NAME graphics.pipeline_cache.cpu COMMAND terreate_graphics_pipeline_cache_tests cpu)
    set_tests_properties(graphics.pipeline_cache.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.pipeline_cache\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.pipeline_cache.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.pipeline_cache COMMAND terreate_graphics_pipeline_cache_tests gpu)
    set_tests_properties(graphics.pipeline_cache PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.pipeline_cache: pipeline-cache=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.pipeline_cache.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #262: the pure functions that turn reflected metadata into the explicit builders' input,
    # and the ShaderReflection value type. CPU-only (no Vulkan device): hand-built reflections.
    add_executable(terreate_graphics_reflection_conversion_tests
      tests/test_graphics_reflection_conversion.cpp)
    target_link_libraries(terreate_graphics_reflection_conversion_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_reflection_conversion_tests)
    add_test(NAME graphics.reflection_conversion COMMAND terreate_graphics_reflection_conversion_tests)
    set_tests_properties(graphics.reflection_conversion PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.reflection_conversion: reflection-conversion=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.reflection_conversion: (assertion=FAIL|.*BLOCKED)")

    # #261: the shader compiler adapter contract, proven by a FAKE reference backend that lives only
    # in the test (no compiler library). The default mode is CPU-only; `gpu` passes the words of a
    # compile to createShaderModule on every usable device.
    add_executable(terreate_graphics_shader_compiler_tests
      tests/test_graphics_shader_compiler.cpp)
    target_link_libraries(terreate_graphics_shader_compiler_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_shader_compiler_tests)
    add_test(NAME graphics.shader_compiler COMMAND terreate_graphics_shader_compiler_tests)
    set_tests_properties(graphics.shader_compiler PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.shader_compiler: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.shader_compiler: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.shader_compiler.gpu COMMAND terreate_graphics_shader_compiler_tests gpu)
    set_tests_properties(graphics.shader_compiler.gpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.shader_compiler: shader-compiler-gpu=(PASS|SKIP)"
      FAIL_REGULAR_EXPRESSION "graphics\\.shader_compiler: (assertion=FAIL|.*BLOCKED)")

    # #448: vertex layouts built from a struct (CPU and headless).
    add_executable(terreate_graphics_vertex_layout_tests tests/test_graphics_vertex_layout.cpp)
    target_link_libraries(terreate_graphics_vertex_layout_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_vertex_layout_tests)
    add_test(NAME graphics.vertex_layout.cpu COMMAND terreate_graphics_vertex_layout_tests cpu)
    set_tests_properties(graphics.vertex_layout.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.vertex_layout\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.vertex_layout.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.vertex_layout COMMAND terreate_graphics_vertex_layout_tests gpu)
    set_tests_properties(graphics.vertex_layout PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.vertex_layout: vertex_layout=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.vertex_layout.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #437: image barrier builders (CPU and headless).
    add_executable(terreate_graphics_barriers_tests tests/test_graphics_barriers.cpp)
    target_link_libraries(terreate_graphics_barriers_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_barriers_tests)
    add_test(NAME graphics.barriers.cpu COMMAND terreate_graphics_barriers_tests cpu)
    set_tests_properties(graphics.barriers.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.barriers\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.barriers.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.barriers COMMAND terreate_graphics_barriers_tests gpu)
    set_tests_properties(graphics.barriers PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.barriers: barriers=PASS validation-layer=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.barriers.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #441: fenced submission helpers (headless).
    add_executable(terreate_graphics_submit_fenced_tests tests/test_graphics_submit_fenced.cpp)
    target_link_libraries(terreate_graphics_submit_fenced_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_submit_fenced_tests)
    add_test(NAME graphics.submit_fenced COMMAND terreate_graphics_submit_fenced_tests)
    set_tests_properties(graphics.submit_fenced PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.submit_fenced: submit_fenced=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.submit_fenced: submit_fenced=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.submit_fenced.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #230: Fence and Semaphore objects, headless.
    add_executable(terreate_graphics_synchronization_tests tests/test_graphics_synchronization.cpp)
    target_link_libraries(terreate_graphics_synchronization_tests PRIVATE Terreate::Graphics)
    terreate_configure_target(terreate_graphics_synchronization_tests)
    add_test(NAME graphics.synchronization COMMAND terreate_graphics_synchronization_tests gpu)
    set_tests_properties(graphics.synchronization PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.synchronization: synchronization=PASS"
      SKIP_REGULAR_EXPRESSION "graphics\\.synchronization: synchronization=SKIP"
      FAIL_REGULAR_EXPRESSION "graphics\\.synchronization.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    add_executable(terreate_graphics_rendering_commands_tests
      tests/test_graphics_rendering_commands.cpp)
    target_link_libraries(terreate_graphics_rendering_commands_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_rendering_commands_tests PRIVATE
      "-Wl,--wrap=vkCmdBeginRendering" "-Wl,--wrap=vkCmdEndRendering"
      "-Wl,--wrap=vkCmdSetViewport" "-Wl,--wrap=vkCmdSetScissor" "-Wl,--wrap=vkCmdDraw"
      "-Wl,--wrap=vkCmdBindVertexBuffers" "-Wl,--wrap=vkCmdBindIndexBuffer"
      "-Wl,--wrap=vkCmdDrawIndexed")
    terreate_configure_target(terreate_graphics_rendering_commands_tests)
    add_test(NAME graphics.rendering_commands.cpu
      COMMAND terreate_graphics_rendering_commands_tests cpu)
    set_tests_properties(graphics.rendering_commands.cpu PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.rendering_commands\\.cpu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.rendering_commands.*: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME graphics.rendering_commands
      COMMAND terreate_graphics_rendering_commands_tests gpu)
    set_tests_properties(graphics.rendering_commands PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.rendering_commands: headless-triangle=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.rendering_commands.*: (assertion=FAIL|.*BLOCKED)")

    # #283: end-to-end headless triangle through the public Graphics APIs only.
    add_executable(terreate_graphics_headless_triangle_tests
      tests/test_graphics_headless_triangle.cpp)
    target_link_libraries(terreate_graphics_headless_triangle_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_headless_triangle_tests PRIVATE
      "-Wl,--wrap=vkQueueSubmit2" "-Wl,--wrap=vkGetFenceStatus" "-Wl,--wrap=vkDeviceWaitIdle"
      "-Wl,--wrap=vkCmdDraw" "-Wl,--wrap=vkCmdBindDescriptorSets"
      "-Wl,--wrap=vmaDestroyBuffer")
    terreate_configure_target(terreate_graphics_headless_triangle_tests)
    add_test(NAME graphics.headless_triangle COMMAND terreate_graphics_headless_triangle_tests)
    set_tests_properties(graphics.headless_triangle PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.headless_triangle: headless-triangle-readback=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.headless_triangle: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_graphics_image_tests tests/test_graphics_image.cpp)
    target_link_libraries(terreate_graphics_image_tests PRIVATE Terreate::Graphics)
    target_link_options(terreate_graphics_image_tests PRIVATE
      "-Wl,--wrap=vmaCreateImage" "-Wl,--wrap=vmaDestroyImage"
      "-Wl,--wrap=vkCreateImageView" "-Wl,--wrap=vkDestroyImageView"
      "-Wl,--wrap=vkCreateSampler" "-Wl,--wrap=vkDestroySampler")
    terreate_configure_target(terreate_graphics_image_tests)
    add_test(NAME graphics.image COMMAND terreate_graphics_image_tests)
    set_tests_properties(graphics.image PROPERTIES
      PASS_REGULAR_EXPRESSION "graphics\\.image: headless-image=PASS"
      FAIL_REGULAR_EXPRESSION "graphics\\.image: (assertion=FAIL|.*BLOCKED)"
      SKIP_RETURN_CODE 77
      SKIP_REGULAR_EXPRESSION "graphics\\.image: capability-unavailable=SKIP")
  endif()

  # #347: GLFW Runtime and Window. The null backend needs no display; the
  # native case reports SKIP when no display is configured. The test needs no
  # linker-specific interception, so it builds with any toolchain.
  if(TERREATE_BUILD_PLATFORM)
    add_executable(terreate_platform_runtime_tests tests/test_platform_runtime.cpp)
    target_link_libraries(terreate_platform_runtime_tests PRIVATE Terreate::Platform)
    if(TERREATE_BUILD_GRAPHICS)
      # Exercises the hand-off of the Platform's extension list to an Instance.
      target_link_libraries(terreate_platform_runtime_tests PRIVATE Terreate::Graphics)
      target_compile_definitions(terreate_platform_runtime_tests PRIVATE
        TERREATE_TEST_WITH_GRAPHICS=1)
    endif()
    terreate_configure_target(terreate_platform_runtime_tests)
    add_test(NAME platform.runtime COMMAND terreate_platform_runtime_tests null)
    set_tests_properties(platform.runtime PROPERTIES
      PASS_REGULAR_EXPRESSION "platform\\.runtime: null-backend=PASS"
      FAIL_REGULAR_EXPRESSION "platform\\.runtime: (assertion=FAIL|.*BLOCKED)")
    # #348: event processing. Window events come from native calls the null
    # backend reports; input runs Terreate's own callbacks read back from GLFW.
    add_executable(terreate_platform_events_tests tests/test_platform_events.cpp)
    target_link_libraries(terreate_platform_events_tests PRIVATE Terreate::Platform)
    terreate_configure_target(terreate_platform_events_tests)
    add_test(NAME platform.events COMMAND terreate_platform_events_tests null)
    set_tests_properties(platform.events PROPERTIES
      PASS_REGULAR_EXPRESSION "platform\\.events: null-events=PASS"
      FAIL_REGULAR_EXPRESSION "platform\\.events: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME platform.native_events COMMAND terreate_platform_events_tests native)
    set_tests_properties(platform.native_events PROPERTIES
      PASS_REGULAR_EXPRESSION "platform\\.native_events: native-events=PASS"
      SKIP_REGULAR_EXPRESSION "platform\\.native_events: native-events=SKIP"
      FAIL_REGULAR_EXPRESSION "platform\\.native_events: (assertion=FAIL|.*BLOCKED)")
    # #601: text input capabilities per backend; no window or display.
    add_executable(terreate_platform_text_input_tests tests/test_platform_text_input.cpp)
    target_link_libraries(terreate_platform_text_input_tests PRIVATE Terreate::Platform)
    terreate_configure_target(terreate_platform_text_input_tests)
    add_test(NAME platform.text_input COMMAND terreate_platform_text_input_tests)
    set_tests_properties(platform.text_input PROPERTIES
      PASS_REGULAR_EXPRESSION "platform\\.text_input: PASS"
      FAIL_REGULAR_EXPRESSION "platform\\.text_input: FAIL")
    # Wayland committed-text path: the pure UTF-8 decoder (no Wayland, no display).
    add_executable(terreate_platform_utf8_decode_tests tests/test_platform_utf8_decode.cpp)
    target_include_directories(terreate_platform_utf8_decode_tests PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/modules/platform/src")
    terreate_configure_target(terreate_platform_utf8_decode_tests)
    add_test(NAME platform.utf8_decode COMMAND terreate_platform_utf8_decode_tests)
    set_tests_properties(platform.utf8_decode PROPERTIES
      PASS_REGULAR_EXPRESSION "platform\\.utf8_decode: PASS"
      FAIL_REGULAR_EXPRESSION "platform\\.utf8_decode: FAIL")
    add_test(NAME platform.native_window COMMAND terreate_platform_runtime_tests native)
    set_tests_properties(platform.native_window PROPERTIES
      PASS_REGULAR_EXPRESSION "platform\\.native_window: native-window=PASS"
      SKIP_REGULAR_EXPRESSION "platform\\.native_window: native-window=SKIP"
      FAIL_REGULAR_EXPRESSION "platform\\.native_window: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #363 part 2: a Surface from a Platform Window. The null backend checks the
  # explicit error paths; the native case needs a display and reports SKIP
  # without one.
  if(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS)
    add_executable(terreate_integration_platform_graphics_tests
      tests/test_integration_platform_graphics.cpp)
    target_link_libraries(terreate_integration_platform_graphics_tests PRIVATE
      Terreate::IntegrationPlatformGraphics)
    terreate_configure_target(terreate_integration_platform_graphics_tests)
    add_test(NAME integration.platform_graphics
      COMMAND terreate_integration_platform_graphics_tests null)
    set_tests_properties(integration.platform_graphics PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.platform_graphics: null-integration=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.platform_graphics: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME integration.native_platform_graphics
      COMMAND terreate_integration_platform_graphics_tests native)
    set_tests_properties(integration.native_platform_graphics PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.native_platform_graphics: native-integration=PASS"
      SKIP_REGULAR_EXPRESSION
        "integration\\.native_platform_graphics: native-integration=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.native_platform_graphics: (assertion=FAIL|.*BLOCKED)")

    # #351: two real windows with independent Surfaces and Swapchains on one shared
    # Device. Needs a window system and reports SKIP without one.
    add_executable(terreate_integration_two_window_swapchain_tests
      tests/test_integration_two_window_swapchain.cpp)
    target_link_libraries(terreate_integration_two_window_swapchain_tests PRIVATE
      Terreate::IntegrationPlatformGraphics)
    terreate_configure_target(terreate_integration_two_window_swapchain_tests)
    add_test(NAME integration.two_window_swapchain
      COMMAND terreate_integration_two_window_swapchain_tests native)
    set_tests_properties(integration.two_window_swapchain PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.two_window_swapchain: two-window=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.two_window_swapchain: two-window=SKIP"
      FAIL_REGULAR_EXPRESSION "integration\\.two_window_swapchain.*: (assertion=FAIL|.*BLOCKED)")

    # The examples (and their CTests) are built with the Integration: the minimal
    # getting-started program, the triangle and quad of its "Draw something" section, and the
    # windowed triangle.
    if(TERREATE_BUILD_EXAMPLES)
      add_subdirectory(examples/getting_started)
      add_subdirectory(examples/draw)
      add_subdirectory(examples/triangle)
      add_subdirectory(examples/textured_quad)
      # The text example draws glyphs: it needs the Asset-Graphics Integration as well (its glyph
      # renderer, #344). Without it the other examples are unchanged.
      if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
        add_subdirectory(examples/text)
        # The mesh example draws with the Rendering-Graphics Integration as well (#287).
        if(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS)
          add_subdirectory(examples/mesh)
          # The PBR example (#289) too: the PBR preset of the same Integration.
          add_subdirectory(examples/pbr)
          # The glTF viewer (#286, #287, #289, #290): the same, with the glTF decoder, the stb
          # image decoder and the Asset-Rendering Integration (world matrices, materials).
          if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF AND TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB
             AND TERREATE_BUILD_INTEGRATION_ASSET_RENDERING)
            add_subdirectory(examples/gltf)
          endif()
        endif()
        # The IBL example samples an uploaded IblData (#290): the same Integration.
        add_subdirectory(examples/ibl)
      endif()
    endif()
  endif()

  # #277: the stb_image Adapter decodes in-memory bytes into an ImageData. The test is
  # CPU-only: it links the Adapter (and so Asset) alone, with no Vulkan, no Graphics, no
  # Platform, no display, no file system and no OS-, compiler- or linker-specific
  # mechanism.
  if(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
    add_executable(terreate_adapter_asset_image_stb_tests
      tests/test_adapter_asset_image_stb.cpp)
    target_link_libraries(terreate_adapter_asset_image_stb_tests PRIVATE
      Terreate::AdapterAssetImageStb)
    terreate_configure_target(terreate_adapter_asset_image_stb_tests)
    add_test(NAME adapter.asset_image_stb COMMAND terreate_adapter_asset_image_stb_tests)
    set_tests_properties(adapter.asset_image_stb PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_image_stb: image-stb=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_image_stb: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #278: the cgltf Adapter decodes in-memory glTF and GLB bytes into a ModelData. The tests are
  # CPU-only: the first links the Adapter (and so Asset) alone; the second links both Adapters
  # and decodes a GLB with an embedded PNG through the stb Adapter wrapped as the image
  # decoder. No Vulkan, no Graphics, no Platform, no display, no file system and no OS-,
  # compiler- or linker-specific mechanism.
  if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
    add_executable(terreate_adapter_asset_gltf_cgltf_tests
      tests/test_adapter_asset_gltf_cgltf.cpp)
    target_link_libraries(terreate_adapter_asset_gltf_cgltf_tests PRIVATE
      Terreate::AdapterAssetGltfCgltf)
    terreate_configure_target(terreate_adapter_asset_gltf_cgltf_tests)
    add_test(NAME adapter.asset_gltf_cgltf COMMAND terreate_adapter_asset_gltf_cgltf_tests)
    set_tests_properties(adapter.asset_gltf_cgltf PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf: gltf-cgltf=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf: (assertion=FAIL|.*BLOCKED)")
    if(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
      add_executable(terreate_adapter_asset_gltf_cgltf_stb_tests
        tests/test_adapter_asset_gltf_cgltf_stb.cpp)
      target_link_libraries(terreate_adapter_asset_gltf_cgltf_stb_tests PRIVATE
        Terreate::AdapterAssetGltfCgltf Terreate::AdapterAssetImageStb)
      terreate_configure_target(terreate_adapter_asset_gltf_cgltf_stb_tests)
      add_test(NAME adapter.asset_gltf_cgltf_stb COMMAND terreate_adapter_asset_gltf_cgltf_stb_tests)
      set_tests_properties(adapter.asset_gltf_cgltf_stb PROPERTIES
        PASS_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_stb: gltf-stb=PASS"
        FAIL_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_stb: (assertion=FAIL|.*BLOCKED)")
    endif()
  endif()

  # #325 step 2: the Basis Universal Adapter transcodes the Basis data of KTX2 files. The fixtures
  # are tiny files made once with the upstream `basisu` tool (see tests/basisu_fixtures.hpp). The
  # test is CPU-only (no Vulkan, no file system, no display) and links the Adapter alone: the
  # backend is compiled into the Adapter and no public header includes it.
  if(TERREATE_BUILD_ADAPTER_ASSET_BASISU)
    add_executable(terreate_adapter_asset_basisu_tests
      tests/test_adapter_asset_basisu.cpp)
    target_link_libraries(terreate_adapter_asset_basisu_tests PRIVATE
      Terreate::AdapterAssetBasisu)
    terreate_configure_target(terreate_adapter_asset_basisu_tests)
    add_test(NAME adapter.asset_basisu COMMAND terreate_adapter_asset_basisu_tests)
    set_tests_properties(adapter.asset_basisu PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_basisu: basisu=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_basisu: (assertion=FAIL|.*BLOCKED)")

    # #325 step 4: a glTF with KHR_texture_basisu textures is decoded by the glTF Adapter (which
    # only parses the KTX2 files) and the result is transcoded by the Basis Adapter. CPU-only.
    if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
      add_executable(terreate_adapter_asset_gltf_cgltf_basisu_tests
        tests/test_adapter_asset_gltf_cgltf_basisu.cpp)
      target_link_libraries(terreate_adapter_asset_gltf_cgltf_basisu_tests PRIVATE
        Terreate::AdapterAssetGltfCgltf Terreate::AdapterAssetBasisu)
      terreate_configure_target(terreate_adapter_asset_gltf_cgltf_basisu_tests)
      add_test(NAME adapter.asset_gltf_cgltf_basisu
        COMMAND terreate_adapter_asset_gltf_cgltf_basisu_tests)
      set_tests_properties(adapter.asset_gltf_cgltf_basisu PROPERTIES
        PASS_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_basisu: gltf-basisu=PASS"
        FAIL_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_basisu: (assertion=FAIL|.*BLOCKED)")
    endif()
  endif()

  # #262: the SPIR-V reflection Adapter. The fixtures are tiny SPIR-V binaries made once with
  # glslangValidator and spirv-as (see tests/spirv_reflect_fixtures.hpp). The test is CPU-only (no
  # Vulkan device, no file system, no display) and links the Adapter alone: the backend is compiled
  # into the Adapter and no public header includes it.
  if(TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT)
    add_executable(terreate_adapter_graphics_spirv_reflect_tests
      tests/test_adapter_graphics_spirv_reflect.cpp)
    target_link_libraries(terreate_adapter_graphics_spirv_reflect_tests PRIVATE
      Terreate::AdapterGraphicsSpirvReflect)
    terreate_configure_target(terreate_adapter_graphics_spirv_reflect_tests)
    add_test(NAME adapter.graphics_spirv_reflect
      COMMAND terreate_adapter_graphics_spirv_reflect_tests)
    set_tests_properties(adapter.graphics_spirv_reflect PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.graphics_spirv_reflect: spirv_reflect=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.graphics_spirv_reflect: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #521: the shaderc shader compiler Adapter compiles real GLSL and HLSL sources. CPU-only in the
  # default mode (no Vulkan device, no file system, no display); the `gpu` mode creates a
  # ShaderModule from every compile result on every usable device. The test links the Adapter
  # alone (shaderc is a private backend), plus the SPIR-V reflection Adapter when it is built to
  # compare what the source declares with what the compiled module declares.
  if(TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC)
    add_executable(terreate_adapter_graphics_shaderc_tests
      tests/test_adapter_graphics_shaderc.cpp)
    target_link_libraries(terreate_adapter_graphics_shaderc_tests PRIVATE
      Terreate::AdapterGraphicsShaderc)
    if(TARGET Terreate::AdapterGraphicsSpirvReflect)
      target_link_libraries(terreate_adapter_graphics_shaderc_tests PRIVATE
        Terreate::AdapterGraphicsSpirvReflect)
      target_compile_definitions(terreate_adapter_graphics_shaderc_tests PRIVATE
        TERREATE_TEST_WITH_SPIRV_REFLECT)
    endif()
    terreate_configure_target(terreate_adapter_graphics_shaderc_tests)
    add_test(NAME adapter.graphics_shaderc COMMAND terreate_adapter_graphics_shaderc_tests)
    set_tests_properties(adapter.graphics_shaderc PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.graphics_shaderc: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.graphics_shaderc: (assertion=FAIL|.*BLOCKED)")
    add_test(NAME adapter.graphics_shaderc.gpu COMMAND terreate_adapter_graphics_shaderc_tests gpu)
    set_tests_properties(adapter.graphics_shaderc.gpu PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.graphics_shaderc: shaderc-gpu=(PASS|SKIP)"
      FAIL_REGULAR_EXPRESSION "adapter\\.graphics_shaderc: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #527: the FreeType Adapter opens in-memory fonts (the fixtures are built by the test itself, no
  # file system, no display). CPU-only and deterministic. The test links the Adapter alone: FreeType
  # is a private backend. The `FREETYPE_PROPERTIES` independence case sets the variable itself.
  if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
    add_executable(terreate_adapter_asset_freetype_tests
      tests/test_adapter_asset_freetype.cpp)
    target_link_libraries(terreate_adapter_asset_freetype_tests PRIVATE
      Terreate::AdapterAssetFreetype)
    terreate_configure_target(terreate_adapter_asset_freetype_tests)
    add_test(NAME adapter.asset_freetype COMMAND terreate_adapter_asset_freetype_tests)
    set_tests_properties(adapter.asset_freetype PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_freetype: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_freetype: (assertion=FAIL|.*BLOCKED)")

    # #343: the CPU distance field against the FreeType coverage bitmap of the same fixture glyph.
    add_executable(terreate_adapter_asset_freetype_field_tests
      tests/test_adapter_asset_freetype_field.cpp)
    target_link_libraries(terreate_adapter_asset_freetype_field_tests PRIVATE
      Terreate::AdapterAssetFreetype)
    terreate_configure_target(terreate_adapter_asset_freetype_field_tests)
    add_test(NAME adapter.asset_freetype_field COMMAND terreate_adapter_asset_freetype_field_tests)
    set_tests_properties(adapter.asset_freetype_field PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_freetype_field: field=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_freetype_field: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #301 part 5: the HarfBuzz Adapter, a ShaperView over HarfBuzz, with the fixture fonts (a
  # TrueType font, an OpenType/CFF font and a collection, plus small GPOS/GSUB/cmap tables added by
  # the test). CPU-only and deterministic; the test links the Adapter alone: HarfBuzz is a private
  # backend.
  if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ)
    add_executable(terreate_adapter_asset_harfbuzz_tests
      tests/test_adapter_asset_harfbuzz.cpp)
    target_link_libraries(terreate_adapter_asset_harfbuzz_tests PRIVATE
      Terreate::AdapterAssetHarfbuzz)
    terreate_configure_target(terreate_adapter_asset_harfbuzz_tests)
    add_test(NAME adapter.asset_harfbuzz COMMAND terreate_adapter_asset_harfbuzz_tests)
    set_tests_properties(adapter.asset_harfbuzz PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_harfbuzz: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_harfbuzz: (assertion=FAIL|.*BLOCKED)")

    # The glyph ids, advances and units of the HarfBuzz Adapter are those of the FreeType Adapter
    # (needs both; the Adapters themselves do not depend on each other).
    if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
      add_executable(terreate_integration_asset_harfbuzz_freetype_tests
        tests/test_integration_asset_harfbuzz_freetype.cpp)
      target_link_libraries(terreate_integration_asset_harfbuzz_freetype_tests PRIVATE
        Terreate::AdapterAssetHarfbuzz Terreate::AdapterAssetFreetype)
      terreate_configure_target(terreate_integration_asset_harfbuzz_freetype_tests)
      add_test(NAME integration.asset_harfbuzz_freetype
        COMMAND terreate_integration_asset_harfbuzz_freetype_tests)
      set_tests_properties(integration.asset_harfbuzz_freetype PROPERTIES
        PASS_REGULAR_EXPRESSION "integration\\.asset_harfbuzz_freetype: identity=PASS"
        FAIL_REGULAR_EXPRESSION "integration\\.asset_harfbuzz_freetype: (assertion=FAIL|.*BLOCKED)")
    endif()
  endif()

  # #561: the ICU Adapter, UAX #14 line break opportunities (with kinsoku) for Asset's
  # BreakOpportunity list. CPU-only and deterministic; the test links the Adapter alone: ICU is a
  # private backend. A second test feeds the opportunities to Asset's layoutLines.
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
    add_executable(terreate_adapter_asset_icu_tests
      tests/test_adapter_asset_icu.cpp)
    target_link_libraries(terreate_adapter_asset_icu_tests PRIVATE
      Terreate::AdapterAssetIcu)
    terreate_configure_target(terreate_adapter_asset_icu_tests)
    add_test(NAME adapter.asset_icu COMMAND terreate_adapter_asset_icu_tests)
    set_tests_properties(adapter.asset_icu PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_icu: cpu=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_icu: (assertion=FAIL|.*BLOCKED)")

    # The conformance test against the official LineBreakTest.txt. The file is NOT vendored: the
    # Nix devShell provides it (unicode-character-database) and sets TERREATE_LINE_BREAK_TEST to its
    # path, so the test runs in the gate; outside Nix the variable is unset and the test exits with
    # 77 (CTest: skipped, never passed). A set variable with an unreadable file is a failure.
    add_executable(terreate_adapter_asset_icu_conformance_tests
      tests/test_adapter_asset_icu_conformance.cpp)
    target_link_libraries(terreate_adapter_asset_icu_conformance_tests PRIVATE
      Terreate::AdapterAssetIcu)
    terreate_configure_target(terreate_adapter_asset_icu_conformance_tests)
    add_test(NAME adapter.asset_icu.conformance
      COMMAND terreate_adapter_asset_icu_conformance_tests)
    set_tests_properties(adapter.asset_icu.conformance PROPERTIES
      SKIP_RETURN_CODE 77
      PASS_REGULAR_EXPRESSION "adapter\\.asset_icu\\.conformance: conformance=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_icu\\.conformance: assertion=FAIL")
  endif()

  # #560: the same Adapter, the bidi levels (UAX #9). The conformance test reads BidiCharacterTest.txt
  # and BidiTest.txt next to the file TERREATE_LINE_BREAK_TEST names (the same package), so it needs no
  # variable of its own; SKIP (77) when the variable is unset, a failure when it is set and the files
  # cannot be read.
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
    add_executable(terreate_adapter_asset_icu_bidi_tests
      tests/test_adapter_asset_icu_bidi.cpp)
    target_link_libraries(terreate_adapter_asset_icu_bidi_tests PRIVATE
      Terreate::AdapterAssetIcu)
    terreate_configure_target(terreate_adapter_asset_icu_bidi_tests)
    add_test(NAME adapter.asset_icu.bidi COMMAND terreate_adapter_asset_icu_bidi_tests)
    set_tests_properties(adapter.asset_icu.bidi PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_icu\\.bidi: bidi=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_icu\\.bidi: assertion=FAIL")

    add_executable(terreate_adapter_asset_icu_bidi_conformance_tests
      tests/test_adapter_asset_icu_bidi_conformance.cpp)
    target_link_libraries(terreate_adapter_asset_icu_bidi_conformance_tests PRIVATE
      Terreate::AdapterAssetIcu)
    terreate_configure_target(terreate_adapter_asset_icu_bidi_conformance_tests)
    add_test(NAME adapter.asset_icu.bidi_conformance
      COMMAND terreate_adapter_asset_icu_bidi_conformance_tests)
    set_tests_properties(adapter.asset_icu.bidi_conformance PROPERTIES
      SKIP_RETURN_CODE 77
      PASS_REGULAR_EXPRESSION "adapter\\.asset_icu\\.bidi_conformance: conformance=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_icu\\.bidi_conformance: assertion=FAIL")
  endif()

  # #560: the levels of the ICU Adapter used for shaping (asset::shapeBidiText), CPU only.
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
    add_executable(terreate_integration_asset_icu_bidi_shaping_tests
      tests/test_integration_asset_icu_bidi_shaping.cpp)
    target_link_libraries(terreate_integration_asset_icu_bidi_shaping_tests PRIVATE
      Terreate::AdapterAssetIcu)
    terreate_configure_target(terreate_integration_asset_icu_bidi_shaping_tests)
    add_test(NAME integration.asset_icu.bidi_shaping
      COMMAND terreate_integration_asset_icu_bidi_shaping_tests)
    set_tests_properties(integration.asset_icu.bidi_shaping PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_icu\\.bidi_shaping: bidi_shaping=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_icu\\.bidi_shaping: assertion=FAIL")
  endif()

  # #560: the levels of the ICU Adapter shaped with the HarfBuzz Adapter (needs both; the Adapters
  # themselves do not depend on each other).
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU AND TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ)
    add_executable(terreate_integration_asset_icu_harfbuzz_bidi_tests
      tests/test_integration_asset_icu_harfbuzz_bidi.cpp)
    target_link_libraries(terreate_integration_asset_icu_harfbuzz_bidi_tests PRIVATE
      Terreate::AdapterAssetIcu Terreate::AdapterAssetHarfbuzz)
    terreate_configure_target(terreate_integration_asset_icu_harfbuzz_bidi_tests)
    add_test(NAME integration.asset_icu_harfbuzz.bidi_shaping
      COMMAND terreate_integration_asset_icu_harfbuzz_bidi_tests)
    set_tests_properties(integration.asset_icu_harfbuzz.bidi_shaping PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_icu_harfbuzz\\.bidi_shaping: bidi_shaping=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_icu_harfbuzz\\.bidi_shaping: assertion=FAIL")
  endif()

  # #561: Japanese text with kinsoku from the ICU Adapter through layoutLines to placeLayout (CPU
  # only, hand-built shaped text).
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU AND TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
    add_executable(terreate_integration_asset_icu_placed_layout_tests
      tests/test_integration_asset_icu_placed_layout.cpp)
    target_link_libraries(terreate_integration_asset_icu_placed_layout_tests PRIVATE
      Terreate::AdapterAssetIcu Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_icu_placed_layout_tests)
    add_test(NAME integration.asset_icu.placed_layout
      COMMAND terreate_integration_asset_icu_placed_layout_tests)
    set_tests_properties(integration.asset_icu.placed_layout PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_icu\\.placed_layout: placed_layout=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_icu\\.placed_layout: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #560 part 2: ICU levels and line breaks, HarfBuzz shaping (it mirrors the right to left runs),
  # layoutBidiLines and placeBidiLayout on a fixture font with Hebrew letters (CPU only).
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU AND TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ AND
     TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
    add_executable(terreate_integration_asset_icu_harfbuzz_bidi_layout_tests
      tests/test_integration_asset_icu_harfbuzz_bidi_layout.cpp)
    target_link_libraries(terreate_integration_asset_icu_harfbuzz_bidi_layout_tests PRIVATE
      Terreate::AdapterAssetIcu Terreate::AdapterAssetHarfbuzz Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_icu_harfbuzz_bidi_layout_tests)
    add_test(NAME integration.asset_icu_harfbuzz.bidi_layout
      COMMAND terreate_integration_asset_icu_harfbuzz_bidi_layout_tests)
    set_tests_properties(integration.asset_icu_harfbuzz.bidi_layout PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_icu_harfbuzz\\.bidi_layout: bidi_layout=PASS"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_icu_harfbuzz\\.bidi_layout: (assertion=FAIL|.*BLOCKED)")
  endif()

  # #475: the Draco Adapter decodes in-memory Draco meshes into a MeshData; the second test links
  # it with the glTF Adapter and wraps its function as the Draco decode callable. CPU-only, with
  # the compressed fixtures embedded as byte arrays: no file system, no display, no OS-, compiler-
  # or linker-specific mechanism.
  if(TERREATE_BUILD_ADAPTER_ASSET_DRACO)
    add_executable(terreate_adapter_asset_draco_tests
      tests/test_adapter_asset_draco.cpp)
    target_link_libraries(terreate_adapter_asset_draco_tests PRIVATE
      Terreate::AdapterAssetDraco)
    terreate_configure_target(terreate_adapter_asset_draco_tests)
    add_test(NAME adapter.asset_draco COMMAND terreate_adapter_asset_draco_tests)
    set_tests_properties(adapter.asset_draco PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_draco: draco=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_draco: (assertion=FAIL|.*BLOCKED)")
    if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
      add_executable(terreate_adapter_asset_gltf_cgltf_draco_tests
        tests/test_adapter_asset_gltf_cgltf_draco.cpp)
      target_link_libraries(terreate_adapter_asset_gltf_cgltf_draco_tests PRIVATE
        Terreate::AdapterAssetGltfCgltf Terreate::AdapterAssetDraco)
      terreate_configure_target(terreate_adapter_asset_gltf_cgltf_draco_tests)
      add_test(NAME adapter.asset_gltf_cgltf_draco
        COMMAND terreate_adapter_asset_gltf_cgltf_draco_tests)
      set_tests_properties(adapter.asset_gltf_cgltf_draco PROPERTIES
        PASS_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_draco: gltf-draco=PASS"
        FAIL_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_draco: (assertion=FAIL|.*BLOCKED)")
    endif()
  endif()

  # #476: the meshoptimizer Adapter decodes meshopt-compressed buffers from memory; the second test
  # links it with the glTF Adapter and wraps its function as the meshopt decode callable. The
  # fixtures are encoded at test time with meshoptimizer's own encoder (the tests link
  # meshoptimizer privately, like the Adapter). CPU-only: no file system, no display.
  if(TERREATE_BUILD_ADAPTER_ASSET_MESHOPT)
    add_executable(terreate_adapter_asset_meshopt_tests
      tests/test_adapter_asset_meshopt.cpp)
    target_link_libraries(terreate_adapter_asset_meshopt_tests PRIVATE
      Terreate::AdapterAssetMeshopt ${_terreate_meshopt_target})
    terreate_configure_target(terreate_adapter_asset_meshopt_tests)
    add_test(NAME adapter.asset_meshopt COMMAND terreate_adapter_asset_meshopt_tests)
    set_tests_properties(adapter.asset_meshopt PROPERTIES
      PASS_REGULAR_EXPRESSION "adapter\\.asset_meshopt: meshopt=PASS"
      FAIL_REGULAR_EXPRESSION "adapter\\.asset_meshopt: (assertion=FAIL|.*BLOCKED)")
    if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
      add_executable(terreate_adapter_asset_gltf_cgltf_meshopt_tests
        tests/test_adapter_asset_gltf_cgltf_meshopt.cpp)
      target_link_libraries(terreate_adapter_asset_gltf_cgltf_meshopt_tests PRIVATE
        Terreate::AdapterAssetGltfCgltf Terreate::AdapterAssetMeshopt ${_terreate_meshopt_target})
      terreate_configure_target(terreate_adapter_asset_gltf_cgltf_meshopt_tests)
      add_test(NAME adapter.asset_gltf_cgltf_meshopt
        COMMAND terreate_adapter_asset_gltf_cgltf_meshopt_tests)
      set_tests_properties(adapter.asset_gltf_cgltf_meshopt PROPERTIES
        PASS_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_meshopt: gltf-meshopt=PASS"
        FAIL_REGULAR_EXPRESSION "adapter\\.asset_gltf_cgltf_meshopt: (assertion=FAIL|.*BLOCKED)")
    endif()
  endif()

  # #279 part 1: a MeshData becomes Graphics buffers and upload items. `plan` is
  # CPU only; the GPU test needs the validation layer and a device, and fails
  # (never passes) without the layer. No linker or platform mechanism is used.
  if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
    add_executable(terreate_integration_asset_graphics_plan_tests
      tests/test_integration_asset_graphics_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_plan_tests)
    add_test(NAME integration.asset_graphics.plan
      COMMAND terreate_integration_asset_graphics_plan_tests)
    set_tests_properties(integration.asset_graphics.plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.plan: plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    # #344 part 1: glyph quad data (GlyphIndex, GlyphInstance, buildGlyphInstances) is CPU only: no
    # Vulkan instance or device is created. The FreeType consistency test needs the optional
    # FreeType Adapter and is registered only with it.
    add_executable(terreate_integration_asset_graphics_glyph_instances_tests
      tests/test_integration_asset_graphics_glyph_instances.cpp)
    target_link_libraries(terreate_integration_asset_graphics_glyph_instances_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_glyph_instances_tests)
    add_test(NAME integration.asset_graphics.glyph_instances
      COMMAND terreate_integration_asset_graphics_glyph_instances_tests)
    set_tests_properties(integration.asset_graphics.glyph_instances PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.glyph_instances: glyph_instances=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")
    # #301 part 3: placeShaped (ShapeResult in font units -> GlyphPlacement in pixels), CPU only.
    add_executable(terreate_integration_asset_graphics_shaped_placement_tests
      tests/test_integration_asset_graphics_shaped_placement.cpp)
    target_link_libraries(terreate_integration_asset_graphics_shaped_placement_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_shaped_placement_tests)
    add_test(NAME integration.asset_graphics.shaped_placement
      COMMAND terreate_integration_asset_graphics_shaped_placement_tests)
    set_tests_properties(integration.asset_graphics.shaped_placement PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.shaped_placement: shaped_placement=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")
    # #301 part 4: placeLayout (a TextLayout of lines -> GlyphPlacement in pixels), CPU only.
    add_executable(terreate_integration_asset_graphics_placed_layout_tests
      tests/test_integration_asset_graphics_placed_layout.cpp)
    target_link_libraries(terreate_integration_asset_graphics_placed_layout_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_placed_layout_tests)
    add_test(NAME integration.asset_graphics.placed_layout
      COMMAND terreate_integration_asset_graphics_placed_layout_tests)
    set_tests_properties(integration.asset_graphics.placed_layout PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.placed_layout: placed_layout=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")
    # #560 part 2: placeBidiLayout (a BidiTextLayout of visually ordered segments ->
    # GlyphPlacement in pixels), CPU only.
    add_executable(terreate_integration_asset_graphics_placed_bidi_layout_tests
      tests/test_integration_asset_graphics_placed_bidi_layout.cpp)
    target_link_libraries(terreate_integration_asset_graphics_placed_bidi_layout_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_placed_bidi_layout_tests)
    add_test(NAME integration.asset_graphics.placed_bidi_layout
      COMMAND terreate_integration_asset_graphics_placed_bidi_layout_tests)
    set_tests_properties(integration.asset_graphics.placed_bidi_layout PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.placed_bidi_layout: placed_bidi_layout=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")
    if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
      # #301 part 3: shapeText (SimpleShaper over FreeType) -> placeShaped -> glyph instances, with
      # the fixture fonts. The FreeType GlyphSourceView is the one of examples/text.
      add_executable(terreate_integration_asset_graphics_shaped_freetype_tests
        tests/test_integration_asset_graphics_shaped_freetype.cpp)
      target_link_libraries(terreate_integration_asset_graphics_shaped_freetype_tests PRIVATE
        Terreate::IntegrationAssetGraphics Terreate::AdapterAssetFreetype)
      target_include_directories(terreate_integration_asset_graphics_shaped_freetype_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/text")
      terreate_configure_target(terreate_integration_asset_graphics_shaped_freetype_tests)
      add_test(NAME integration.asset_graphics.shaped_freetype
        COMMAND terreate_integration_asset_graphics_shaped_freetype_tests)
      set_tests_properties(integration.asset_graphics.shaped_freetype PROPERTIES
        PASS_REGULAR_EXPRESSION
          "integration\\.asset_graphics\\.shaped_freetype: shaped_freetype=PASS"
        FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

      add_executable(terreate_integration_asset_graphics_glyph_freetype_tests
        tests/test_integration_asset_graphics_glyph_freetype.cpp)
      target_link_libraries(terreate_integration_asset_graphics_glyph_freetype_tests PRIVATE
        Terreate::IntegrationAssetGraphics Terreate::AdapterAssetFreetype)
      terreate_configure_target(terreate_integration_asset_graphics_glyph_freetype_tests)
      add_test(NAME integration.asset_graphics.glyph_freetype
        COMMAND terreate_integration_asset_graphics_glyph_freetype_tests)
      set_tests_properties(integration.asset_graphics.glyph_freetype PROPERTIES
        PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.glyph_freetype: glyph_freetype=PASS"
        FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

      # #344 part 3: the same fixture glyph drawn on a GPU (needs the FreeType Adapter and, like
      # glyph_render, the validation layer and a device; SKIP, never PASS, without dynamic rendering).
      add_executable(terreate_integration_asset_graphics_glyph_render_freetype_tests
        tests/test_integration_asset_graphics_glyph_render_freetype.cpp)
      target_link_libraries(terreate_integration_asset_graphics_glyph_render_freetype_tests PRIVATE
        Terreate::IntegrationAssetGraphics Terreate::AdapterAssetFreetype)
      terreate_configure_target(terreate_integration_asset_graphics_glyph_render_freetype_tests)
      add_test(NAME integration.asset_graphics.glyph_render_freetype
        COMMAND terreate_integration_asset_graphics_glyph_render_freetype_tests)
      set_tests_properties(integration.asset_graphics.glyph_render_freetype PROPERTIES
        PASS_REGULAR_EXPRESSION
          "integration\\.asset_graphics\\.glyph_render_freetype: glyph_render_freetype=PASS validation-layer=PASS"
        SKIP_REGULAR_EXPRESSION
          "integration\\.asset_graphics\\.glyph_render_freetype: glyph_render_freetype=SKIP"
        FAIL_REGULAR_EXPRESSION
          "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    endif()

    # #344 part 2: the glyph atlas becomes ONE array image. The plan test is CPU only (every
    # legal kind x format combination, the layer-major bytes, the errors, synthetic device
    # support); the GPU test needs the validation layer and a device, uploads a two page atlas in
    # every format the device supports and reads it back (SKIP per format, never PASS, when the
    # device lacks one).
    add_executable(terreate_integration_asset_graphics_glyph_atlas_plan_tests
      tests/test_integration_asset_graphics_glyph_atlas_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_glyph_atlas_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_glyph_atlas_plan_tests)
    add_test(NAME integration.asset_graphics.glyph_atlas_plan
      COMMAND terreate_integration_asset_graphics_glyph_atlas_plan_tests)
    set_tests_properties(integration.asset_graphics.glyph_atlas_plan PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_atlas_plan: glyph_atlas_plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_integration_asset_graphics_glyph_atlas_upload_tests
      tests/test_integration_asset_graphics_glyph_atlas_upload.cpp)
    target_link_libraries(terreate_integration_asset_graphics_glyph_atlas_upload_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_glyph_atlas_upload_tests)
    add_test(NAME integration.asset_graphics.glyph_atlas_upload
      COMMAND terreate_integration_asset_graphics_glyph_atlas_upload_tests)
    set_tests_properties(integration.asset_graphics.glyph_atlas_upload PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_atlas_upload: glyph_atlas_upload=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_atlas_upload: glyph_atlas_upload=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #290 part 4: the GPU half of IblData. The plan test is CPU only (formats, mip structure, cube
    # flag, views, samplers, the packed SH9 and its pinned bytes, synthetic device support, the
    # errors); the GPU test needs the validation layer and a device, uploads a small environment
    # (three-level specular cube, irradiance cube, LUT), creates the eCube views and reads every
    # (layer, mip) back bit for bit through an array view (SKIP, never PASS, when the device lacks
    # the float formats or their linear filtering).
    add_executable(terreate_integration_asset_graphics_ibl_plan_tests
      tests/test_integration_asset_graphics_ibl_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_ibl_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_ibl_plan_tests)
    add_test(NAME integration.asset_graphics.ibl_plan
      COMMAND terreate_integration_asset_graphics_ibl_plan_tests)
    set_tests_properties(integration.asset_graphics.ibl_plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.ibl_plan: ibl_plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_integration_asset_graphics_ibl_upload_tests
      tests/test_integration_asset_graphics_ibl_upload.cpp)
    target_link_libraries(terreate_integration_asset_graphics_ibl_upload_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_ibl_upload_tests)
    add_test(NAME integration.asset_graphics.ibl_upload
      COMMAND terreate_integration_asset_graphics_ibl_upload_tests)
    set_tests_properties(integration.asset_graphics.ibl_upload PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.ibl_upload: ibl_upload=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.ibl_upload: ibl_upload=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #290 part 5: the scene of examples/ibl (a procedural sky through buildIblData, uploaded with
    # uploadIblBlocking, sampled by the example's own shader) drawn offscreen into a float image
    # with the example's own headers on every usable device and compared with CPU expectations of
    # the sampling contract. The example needs a window system; this is what runs its IBL code in
    # the gate. The include directory is the example's (the test includes it by file name).
    add_executable(terreate_example_ibl_scene_tests tests/test_example_ibl_scene.cpp)
    target_link_libraries(terreate_example_ibl_scene_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    target_include_directories(terreate_example_ibl_scene_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/examples/ibl")
    terreate_configure_target(terreate_example_ibl_scene_tests)
    add_test(NAME example.ibl_scene COMMAND terreate_example_ibl_scene_tests)
    set_tests_properties(example.ibl_scene PROPERTIES
      PASS_REGULAR_EXPRESSION "example\\.ibl_scene: ibl_scene=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "example\\.ibl_scene: ibl_scene=SKIP"
      FAIL_REGULAR_EXPRESSION
        "example\\.ibl_scene: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #344 part 3: the baseline glyph shaders (offline SPIR-V) and the description and draw helpers.
    # The shaders test is CPU only (every blob validated and pinned by a golden hash, the
    # description helpers, the shader formulas against the CPU function, the draw arguments that
    # need no device); the drift test compares the GLSL SHA-256 recorded in src/glyph_spirv.cpp
    # with the GLSL files and needs no shader compiler; the GPU tests draw offscreen and read back.
    add_executable(terreate_integration_asset_graphics_glyph_shaders_tests
      tests/test_integration_asset_graphics_glyph_shaders.cpp)
    target_link_libraries(terreate_integration_asset_graphics_glyph_shaders_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_glyph_shaders_tests)
    add_test(NAME integration.asset_graphics.glyph_shaders
      COMMAND terreate_integration_asset_graphics_glyph_shaders_tests)
    set_tests_properties(integration.asset_graphics.glyph_shaders PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_shaders: glyph_shaders=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_test(NAME integration.asset_graphics.glyph_shader_drift
      COMMAND ${CMAKE_COMMAND}
        -DTERREATE_GLYPH_ASSET_GRAPHICS_DIR=${PROJECT_SOURCE_DIR}/integrations/asset-graphics
        -P ${PROJECT_SOURCE_DIR}/integrations/asset-graphics/shaders/check_glyph_spirv.cmake)
    set_tests_properties(integration.asset_graphics.glyph_shader_drift PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_shader_drift: glyph_shader_drift=PASS")

    # #344 part 4: the scene of examples/text (hand-built shapes, two atlases, static and dynamic
    # lines, the pipelines, the draw recording) drawn offscreen with the example's own headers on
    # every usable device and read back. The example needs a window system; this is what runs its
    # glyph code in the gate. With the FreeType Adapter it also draws the optional font path from
    # the test font. The include directory is the example's (the test includes it by file name).
    add_executable(terreate_example_text_scene_tests tests/test_example_text_scene.cpp)
    target_link_libraries(terreate_example_text_scene_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    target_include_directories(terreate_example_text_scene_tests PRIVATE
      "${PROJECT_SOURCE_DIR}/examples/text")
    if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
      target_link_libraries(terreate_example_text_scene_tests PRIVATE
        Terreate::AdapterAssetFreetype)
      target_compile_definitions(terreate_example_text_scene_tests PRIVATE
        TERREATE_EXAMPLE_TEXT_FREETYPE=1)
      # The bidirectional paragraph path (#560, text_bidi.hpp) needs HarfBuzz and ICU as well.
      if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ AND TERREATE_BUILD_ADAPTER_ASSET_ICU)
        target_link_libraries(terreate_example_text_scene_tests PRIVATE
          Terreate::AdapterAssetHarfbuzz Terreate::AdapterAssetIcu)
        target_compile_definitions(terreate_example_text_scene_tests PRIVATE
          TERREATE_EXAMPLE_TEXT_BIDI=1)
      endif()
    endif()
    # The `--ui` path (#590, text_ui.hpp) needs the Asset-Ui Integration only.
    if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
      target_link_libraries(terreate_example_text_scene_tests PRIVATE
        Terreate::IntegrationAssetUi)
      target_compile_definitions(terreate_example_text_scene_tests PRIVATE
        TERREATE_EXAMPLE_TEXT_UI=1)
    endif()
    terreate_configure_target(terreate_example_text_scene_tests)
    add_test(NAME example.text_scene COMMAND terreate_example_text_scene_tests)
    set_tests_properties(example.text_scene PROPERTIES
      PASS_REGULAR_EXPRESSION "example\\.text_scene: text_scene=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "example\\.text_scene: text_scene=SKIP"
      FAIL_REGULAR_EXPRESSION
        "example\\.text_scene: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #590: the CPU half of `examples/text --ui`: the UI laid out by Ui, its text measured by the
    # Asset-Ui Integration and placed by placeLayout, the placements checked against the rectangles.
    # No device and no window: it always runs. The pixels are example.text_scene (uiCase).
    if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
      add_executable(terreate_example_text_ui_tests tests/test_example_text_ui.cpp)
      target_link_libraries(terreate_example_text_ui_tests PRIVATE
        Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetUi)
      target_include_directories(terreate_example_text_ui_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/examples/text")
      terreate_configure_target(terreate_example_text_ui_tests)
      add_test(NAME example.text_ui COMMAND terreate_example_text_ui_tests)
      set_tests_properties(example.text_ui PROPERTIES
        PASS_REGULAR_EXPRESSION "example\\.text_ui: text_ui=PASS"
        FAIL_REGULAR_EXPRESSION "example\\.text_ui: assertion=FAIL")

      # #618: the live input of `examples/text --ui` (text_ui_input.hpp) on the CPU: hand-made
      # Platform events through the Platform-Ui Integration and Ui's interaction to the output
      # lines. No device and no window: it always runs.
      if(TERREATE_BUILD_INTEGRATION_PLATFORM_UI)
        add_executable(terreate_example_text_ui_input_tests tests/test_example_text_ui_input.cpp)
        target_link_libraries(terreate_example_text_ui_input_tests PRIVATE
          Terreate::IntegrationAssetGraphics Terreate::IntegrationAssetUi
          Terreate::IntegrationPlatformUi)
        target_include_directories(terreate_example_text_ui_input_tests PRIVATE
          "${PROJECT_SOURCE_DIR}/examples/text")
        terreate_configure_target(terreate_example_text_ui_input_tests)
        add_test(NAME example.text_ui_input COMMAND terreate_example_text_ui_input_tests)
        set_tests_properties(example.text_ui_input PROPERTIES
          PASS_REGULAR_EXPRESSION "example\\.text_ui_input: text_ui_input=PASS"
          FAIL_REGULAR_EXPRESSION "example\\.text_ui_input: assertion=FAIL")
      endif()
    endif()

    add_executable(terreate_integration_asset_graphics_glyph_render_tests
      tests/test_integration_asset_graphics_glyph_render.cpp)
    target_link_libraries(terreate_integration_asset_graphics_glyph_render_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_glyph_render_tests)
    add_test(NAME integration.asset_graphics.glyph_render
      COMMAND terreate_integration_asset_graphics_glyph_render_tests)
    set_tests_properties(integration.asset_graphics.glyph_render PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_render: glyph_render=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.glyph_render: glyph_render=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    add_executable(terreate_integration_asset_graphics_tests
      tests/test_integration_asset_graphics.cpp)
    target_link_libraries(terreate_integration_asset_graphics_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_tests)
    add_test(NAME integration.asset_graphics
      COMMAND terreate_integration_asset_graphics_tests)
    set_tests_properties(integration.asset_graphics PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics: asset_graphics=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics: asset_graphics=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #463: the beginner mesh upload convenience. The plan test is CPU only; the GPU
    # test needs the validation layer and a device, and fails (never passes) without
    # the layer.
    add_executable(terreate_integration_asset_graphics_convenience_plan_tests
      tests/test_integration_asset_graphics_convenience_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_convenience_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_convenience_plan_tests)
    add_test(NAME integration.asset_graphics.convenience_plan
      COMMAND terreate_integration_asset_graphics_convenience_plan_tests)
    set_tests_properties(integration.asset_graphics.convenience_plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.convenience_plan: plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_integration_asset_graphics_convenience_tests
      tests/test_integration_asset_graphics_convenience.cpp)
    target_link_libraries(terreate_integration_asset_graphics_convenience_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_convenience_tests)
    add_test(NAME integration.asset_graphics.convenience
      COMMAND terreate_integration_asset_graphics_convenience_tests)
    set_tests_properties(integration.asset_graphics.convenience PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.convenience: convenience=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.convenience: convenience=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #463 (images): the beginner image upload convenience. The plan test is CPU
    # only; the GPU test follows the conventions of the image transition test below.
    add_executable(terreate_integration_asset_graphics_image_convenience_plan_tests
      tests/test_integration_asset_graphics_image_convenience_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_image_convenience_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_image_convenience_plan_tests)
    add_test(NAME integration.asset_graphics.image_convenience_plan
      COMMAND terreate_integration_asset_graphics_image_convenience_plan_tests)
    set_tests_properties(integration.asset_graphics.image_convenience_plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.image_convenience_plan: plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_integration_asset_graphics_image_convenience_tests
      tests/test_integration_asset_graphics_image_convenience.cpp)
    target_link_libraries(terreate_integration_asset_graphics_image_convenience_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_image_convenience_tests)
    add_test(NAME integration.asset_graphics.image_convenience
      COMMAND terreate_integration_asset_graphics_image_convenience_tests)
    set_tests_properties(integration.asset_graphics.image_convenience PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.image_convenience: convenience=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.image_convenience: convenience=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #279 part 2: an ImageData becomes a Graphics image and upload items. The plan
    # test is CPU only; the GPU test needs the validation layer and a device, and a
    # format the device cannot use is SKIP per format (the whole test is SKIP only if
    # no format could be tested), never PASS.
    add_executable(terreate_integration_asset_graphics_image_plan_tests
      tests/test_integration_asset_graphics_image_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_image_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_image_plan_tests)
    add_test(NAME integration.asset_graphics.image_plan
      COMMAND terreate_integration_asset_graphics_image_plan_tests)
    set_tests_properties(integration.asset_graphics.image_plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.image_plan: plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    # #289 part 2: texture roles and sampler descriptions (CPU only).
    add_executable(terreate_integration_asset_graphics_texture_tests
      tests/test_integration_asset_graphics_texture.cpp)
    target_link_libraries(terreate_integration_asset_graphics_texture_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_texture_tests)
    add_test(NAME integration.asset_graphics.texture
      COMMAND terreate_integration_asset_graphics_texture_tests)
    set_tests_properties(integration.asset_graphics.texture PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.texture: texture=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_integration_asset_graphics_image_tests
      tests/test_integration_asset_graphics_image.cpp)
    target_link_libraries(terreate_integration_asset_graphics_image_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_image_tests)
    add_test(NAME integration.asset_graphics.image
      COMMAND terreate_integration_asset_graphics_image_tests)
    set_tests_properties(integration.asset_graphics.image PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.image: image=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.image: image=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #468: the explicit, opt-in layout transition after the image upload. Same
    # conventions as the image test above.
    add_executable(terreate_integration_asset_graphics_image_transition_tests
      tests/test_integration_asset_graphics_image_transition.cpp)
    target_link_libraries(terreate_integration_asset_graphics_image_transition_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_image_transition_tests)
    add_test(NAME integration.asset_graphics.image_transition
      COMMAND terreate_integration_asset_graphics_image_transition_tests)
    set_tests_properties(integration.asset_graphics.image_transition PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.image_transition: transition=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.image_transition: transition=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #467: the explicit, opt-in CPU mip generation of the image upload. The plan test is
    # CPU only; the GPU test follows the conventions of the image convenience test above.
    add_executable(terreate_integration_asset_graphics_mip_plan_tests
      tests/test_integration_asset_graphics_mip_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_mip_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_mip_plan_tests)
    add_test(NAME integration.asset_graphics.mip_plan
      COMMAND terreate_integration_asset_graphics_mip_plan_tests)
    set_tests_properties(integration.asset_graphics.mip_plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.mip_plan: plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    add_executable(terreate_integration_asset_graphics_mip_tests
      tests/test_integration_asset_graphics_mip.cpp)
    target_link_libraries(terreate_integration_asset_graphics_mip_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_mip_tests)
    add_test(NAME integration.asset_graphics.mip
      COMMAND terreate_integration_asset_graphics_mip_tests)
    set_tests_properties(integration.asset_graphics.mip PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.mip: mip=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.mip: mip=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    add_executable(terreate_integration_asset_graphics_mip_blit_tests
      tests/test_integration_asset_graphics_mip_blit.cpp)
    target_link_libraries(terreate_integration_asset_graphics_mip_blit_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_mip_blit_tests)
    add_test(NAME integration.asset_graphics.mip_blit
      COMMAND terreate_integration_asset_graphics_mip_blit_tests)
    set_tests_properties(integration.asset_graphics.mip_blit PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.mip_blit: mip_blit=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.mip_blit: mip_blit=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #325 step 3: a block-compressed CompressedImageData is uploaded through the explicit steps.
    # The plan test is CPU only; the GPU test follows the conventions of the mip blit test above
    # (validation layer required and silent, a format the device cannot use is SKIP with its
    # reason, never PASS). When the Basis Universal Adapter is built, the GPU test also uploads
    # real transcoder output made from the fixtures of tests/basisu_fixtures.hpp.
    add_executable(terreate_integration_asset_graphics_compressed_plan_tests
      tests/test_integration_asset_graphics_compressed_plan.cpp)
    target_link_libraries(terreate_integration_asset_graphics_compressed_plan_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_compressed_plan_tests)
    add_test(NAME integration.asset_graphics.compressed_plan
      COMMAND terreate_integration_asset_graphics_compressed_plan_tests)
    set_tests_properties(integration.asset_graphics.compressed_plan PROPERTIES
      PASS_REGULAR_EXPRESSION "integration\\.asset_graphics\\.compressed_plan: plan=PASS"
      FAIL_REGULAR_EXPRESSION "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED)")

    # #520: the optional submit hook of the blocking upload helpers.
    add_executable(terreate_integration_asset_graphics_submit_hook_tests
      tests/test_integration_asset_graphics_submit_hook.cpp)
    target_link_libraries(terreate_integration_asset_graphics_submit_hook_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    terreate_configure_target(terreate_integration_asset_graphics_submit_hook_tests)
    add_test(NAME integration.asset_graphics.submit_hook
      COMMAND terreate_integration_asset_graphics_submit_hook_tests)
    set_tests_properties(integration.asset_graphics.submit_hook PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.submit_hook: submit_hook=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.submit_hook: submit_hook=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    add_executable(terreate_integration_asset_graphics_compressed_tests
      tests/test_integration_asset_graphics_compressed.cpp)
    target_link_libraries(terreate_integration_asset_graphics_compressed_tests PRIVATE
      Terreate::IntegrationAssetGraphics)
    if(TARGET Terreate::AdapterAssetBasisu)
      target_link_libraries(terreate_integration_asset_graphics_compressed_tests PRIVATE
        Terreate::AdapterAssetBasisu)
      target_compile_definitions(terreate_integration_asset_graphics_compressed_tests PRIVATE
        TERREATE_TEST_WITH_BASISU)
    endif()
    terreate_configure_target(terreate_integration_asset_graphics_compressed_tests)
    add_test(NAME integration.asset_graphics.compressed
      COMMAND terreate_integration_asset_graphics_compressed_tests)
    set_tests_properties(integration.asset_graphics.compressed PROPERTIES
      PASS_REGULAR_EXPRESSION
        "integration\\.asset_graphics\\.compressed: compressed=PASS validation-layer=PASS"
      SKIP_REGULAR_EXPRESSION "integration\\.asset_graphics\\.compressed: compressed=SKIP"
      FAIL_REGULAR_EXPRESSION
        "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")

    # #325: pixel-level verification. Every fixture of tests/basisu_fixtures.hpp is transcoded to
    # each block format the device can sample and to rgba8 (the reference), both are uploaded
    # through the explicit steps, a compute shader texelFetches every texel of every level and
    # layer, and the two are compared per channel (with negative controls that must fail). It
    # needs the Basis Universal Adapter for the fixtures. Like the test above it runs on every
    # usable device. ETC2 and ASTC are SKIP, never PASS, on a device that cannot sample them.
    if(TARGET Terreate::AdapterAssetBasisu)
      add_executable(terreate_integration_asset_graphics_compressed_pixels_tests
        tests/test_integration_asset_graphics_compressed_pixels.cpp)
      target_link_libraries(terreate_integration_asset_graphics_compressed_pixels_tests PRIVATE
        Terreate::IntegrationAssetGraphics Terreate::AdapterAssetBasisu)
      terreate_configure_target(terreate_integration_asset_graphics_compressed_pixels_tests)
      add_test(NAME integration.asset_graphics.compressed_pixels
        COMMAND terreate_integration_asset_graphics_compressed_pixels_tests)
      set_tests_properties(integration.asset_graphics.compressed_pixels PROPERTIES
        PASS_REGULAR_EXPRESSION
          "integration\\.asset_graphics\\.compressed_pixels: pixels=PASS validation-layer=PASS"
        SKIP_REGULAR_EXPRESSION
          "integration\\.asset_graphics\\.compressed_pixels: pixels=SKIP"
        FAIL_REGULAR_EXPRESSION
          "integration\\.asset_graphics.*: (assertion=FAIL|.*BLOCKED|.*validation-layer=SKIP)")
    endif()
  endif()

  # Both CMake-driven tests start child configures; hand them the Vulkan-Hpp, stb and cgltf
  # directories this build was configured with (also when they came from cache variables or
  # a search, not from the environment, as outside Nix).
  set(_terreate_cmake_test_input_args)
  if(DEFINED PROJECT_VULKAN_HPP_INCLUDE_DIR AND
     NOT "${PROJECT_VULKAN_HPP_INCLUDE_DIR}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR=${PROJECT_VULKAN_HPP_INCLUDE_DIR}")
  endif()
  if(NOT "${_terreate_stb_include_dir}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_STB_INCLUDE_DIR=${_terreate_stb_include_dir}")
  endif()
  if(NOT "${_terreate_cgltf_include_dir}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_CGLTF_INCLUDE_DIR=${_terreate_cgltf_include_dir}")
  endif()
  if(DEFINED draco_DIR AND NOT "${draco_DIR}" STREQUAL "" AND NOT "${_terreate_draco_target}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_DRACO_DIR=${draco_DIR}")
  endif()
  if(DEFINED meshoptimizer_DIR AND NOT "${meshoptimizer_DIR}" STREQUAL "" AND NOT "${_terreate_meshopt_target}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_MESHOPT_DIR=${meshoptimizer_DIR}")
  endif()
  if(NOT "${_terreate_basisu_dir}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_BASISU_DIR=${_terreate_basisu_dir}")
  endif()
  if(NOT "${_terreate_spirv_reflect_dir}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_SPIRV_REFLECT_DIR=${_terreate_spirv_reflect_dir}")
  endif()
  if(DEFINED SPIRV-Tools_DIR AND NOT "${SPIRV-Tools_DIR}" STREQUAL "" AND
     NOT "${_terreate_spirv_tools_target}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_SPIRV_TOOLS_DIR=${SPIRV-Tools_DIR}")
  endif()
  # The shaderc root only when it was named; a default search is repeated by the child configure.
  if(NOT "${_terreate_shaderc_root}" STREQUAL "" AND NOT "${_terreate_shaderc_library}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_SHADERC_DIR=${_terreate_shaderc_root}")
  endif()
  # The FreeType root only when it was named; a default search is repeated by the child configure.
  if(NOT "${_terreate_freetype_root}" STREQUAL "" AND NOT "${_terreate_freetype_library}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_FREETYPE_DIR=${_terreate_freetype_root}")
  endif()
  # The HarfBuzz root only when it was named; a default search is repeated by the child configure.
  if(NOT "${_terreate_harfbuzz_root}" STREQUAL "" AND NOT "${_terreate_harfbuzz_library}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_HARFBUZZ_DIR=${_terreate_harfbuzz_root}")
  endif()
  # The same for ICU.
  if(NOT "${_terreate_icu_root}" STREQUAL "" AND NOT "${_terreate_icu_library}" STREQUAL "")
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_ICU_DIR=${_terreate_icu_root}")
  endif()
  # #622: whether the build under test has the HarfBuzz and ICU Adapters. Both tests check the
  # Adapters against real libraries only when they are ON (a build without HarfBuzz >= 13.2.1 or
  # ICU >= 78.3, such as Debian 13, has them OFF and the tests skip just those parts, printing a
  # SKIP line). The root the build was told about (a cache variable or the environment) is passed
  # too, so that a named but unused library fails the tests instead of being skipped silently.
  foreach(_terreate_text_adapter IN ITEMS HARFBUZZ ICU)
    if(TERREATE_BUILD_ADAPTER_ASSET_${_terreate_text_adapter})
      set(_terreate_text_adapter_state ON)
    else()
      set(_terreate_text_adapter_state OFF)
    endif()
    string(TOLOWER "${_terreate_text_adapter}" _terreate_text_adapter_lower)
    list(APPEND _terreate_cmake_test_input_args
      "-DTERREATE_TEST_BUILD_ADAPTER_ASSET_${_terreate_text_adapter}=${_terreate_text_adapter_state}"
      "-DTERREATE_TEST_${_terreate_text_adapter}_NAMED_ROOT=${_terreate_${_terreate_text_adapter_lower}_root}")
  endforeach()
  add_test(
    NAME cmake.component_matrix
    COMMAND ${CMAKE_COMMAND}
      ${_terreate_cmake_test_input_args}
      -DTERREATE_SOURCE_DIR=${PROJECT_SOURCE_DIR}
      -DTERREATE_MATRIX_BINARY_ROOT=${CMAKE_CURRENT_BINARY_DIR}/component-matrix
      -DTERREATE_CMAKE_GENERATOR=${CMAKE_GENERATOR}
      -DTERREATE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
      -P ${PROJECT_SOURCE_DIR}/tests/cmake/component_matrix.cmake)
  add_test(
    NAME cmake.package_smoke
    COMMAND ${CMAKE_COMMAND}
      ${_terreate_cmake_test_input_args}
      -DTERREATE_SOURCE_DIR=${PROJECT_SOURCE_DIR}
      -DTERREATE_PACKAGE_BINARY_ROOT=${CMAKE_CURRENT_BINARY_DIR}/package-smoke-no-public-headers
      -DTERREATE_CMAKE_GENERATOR=${CMAKE_GENERATOR}
      -DTERREATE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
      -P ${PROJECT_SOURCE_DIR}/tests/cmake/package_smoke.cmake)
  # Terreate as a FetchContent subproject (Getting Started, way B): no tests or examples, the
  # component targets link, and the getting-started program built against them runs.
  add_test(
    NAME cmake.fetchcontent_consumer
    COMMAND ${CMAKE_COMMAND}
      ${_terreate_cmake_test_input_args}
      -DTERREATE_SOURCE_DIR=${PROJECT_SOURCE_DIR}
      -DTERREATE_FETCHCONTENT_BINARY_ROOT=${CMAKE_CURRENT_BINARY_DIR}/fetchcontent-consumer
      -DTERREATE_CMAKE_GENERATOR=${CMAKE_GENERATOR}
      -DTERREATE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
      -P ${PROJECT_SOURCE_DIR}/tests/cmake/fetchcontent_consumer.cmake)
  add_test(
    NAME cmake.test_outcomes
    COMMAND ${CMAKE_COMMAND}
      -DTERREATE_CTEST_COMMAND=${CMAKE_CTEST_COMMAND}
      -DTERREATE_BUILD_DIR=${CMAKE_BINARY_DIR}
      -P ${PROJECT_SOURCE_DIR}/tests/cmake/test_outcomes.cmake)
  set_tests_properties(cmake.test_outcomes PROPERTIES
    PASS_REGULAR_EXPRESSION "cmake\\.test_outcomes: outcome-rule=PASS")
  # #227: the include boundary (dependency direction, private headers, third-party leakage) is
  # scanned textually, and its negative controls prove the scanner can fail. Neither needs a compiler.
  add_test(
    NAME cmake.include_boundary
    COMMAND ${CMAKE_COMMAND}
      -DTERREATE_SOURCE_DIR=${PROJECT_SOURCE_DIR}
      -P ${PROJECT_SOURCE_DIR}/tests/cmake/include_boundary.cmake)
  add_test(
    NAME cmake.include_boundary_selftest
    COMMAND ${CMAKE_COMMAND}
      -DTERREATE_SOURCE_DIR=${PROJECT_SOURCE_DIR}
      -DTERREATE_BOUNDARY_MODE=selftest
      -DTERREATE_BOUNDARY_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/include-boundary-selftest
      -P ${PROJECT_SOURCE_DIR}/tests/cmake/include_boundary.cmake)
  set_tests_properties(cmake.include_boundary PROPERTIES
    PASS_REGULAR_EXPRESSION
      "include_boundary: dependency-direction=PASS private-reach=PASS third-party=PASS")
  set_tests_properties(cmake.include_boundary_selftest PROPERTIES
    PASS_REGULAR_EXPRESSION "include_boundary selftest: negative-controls=PASS")
  # #285: the external-consumer checks print this marker as the script's last line.
  # The three CMake-driven tests compile whole projects: `just project::check-fast` skips them
  # unless the change touches the build or the package surface; `check` always runs them.
  set_tests_properties(cmake.component_matrix PROPERTIES LABELS heavy)
  set_tests_properties(cmake.fetchcontent_consumer PROPERTIES
    LABELS heavy
    PASS_REGULAR_EXPRESSION "cmake\\.fetchcontent_consumer: subproject=PASS bootstrap=PASS")
  set_tests_properties(cmake.package_smoke PROPERTIES
    LABELS heavy
    PASS_REGULAR_EXPRESSION
      "package\\.external_consumer: disabled-diagnostic=PASS source-independence=PASS no-glfw=PASS")
endif()

if(TERREATE_BUILD_DOCS AND PROJECT_IS_TOP_LEVEL)
  enable_testing()
  add_subdirectory(docs)
endif()

# Each component registers its own install target in the shared export set.
# The export is intentionally created only when at least one component exists;
# this keeps an explicit all-disabled configuration valid while making a
# package with no usable targets fail clearly at find_package time.
set(_terreate_has_components FALSE)
if(TERREATE_BUILD_CORE OR TERREATE_BUILD_ASSET OR TERREATE_BUILD_GEOMETRY OR
   TERREATE_BUILD_RENDERING OR TERREATE_BUILD_UI OR TERREATE_BUILD_PLATFORM OR
   TERREATE_BUILD_GRAPHICS)
  set(_terreate_has_components TRUE)
endif()

if(_terreate_has_components)
  if(TERREATE_BUILD_CORE)
    export(TARGETS terreate_core
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateCoreTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ASSET)
    export(TARGETS terreate_asset
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAssetTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_GEOMETRY)
    export(TARGETS terreate_geometry
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateGeometryTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_RENDERING)
    export(TARGETS terreate_rendering
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateRenderingTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_UI)
    export(TARGETS terreate_ui
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateUiTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_PLATFORM)
    export(TARGETS terreate_platform
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreatePlatformTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_GRAPHICS)
    export(TARGETS terreate_graphics
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateGraphicsTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS)
    export(TARGETS terreate_integration_platform_graphics
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateIntegrationPlatformGraphicsTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
    export(TARGETS terreate_integration_asset_graphics
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateIntegrationAssetGraphicsTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_INTEGRATION_ASSET_RENDERING)
    export(TARGETS terreate_integration_asset_rendering
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateIntegrationAssetRenderingTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
    export(TARGETS terreate_integration_asset_ui
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateIntegrationAssetUiTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_INTEGRATION_PLATFORM_UI)
    export(TARGETS terreate_integration_platform_ui
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateIntegrationPlatformUiTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS)
    export(TARGETS terreate_integration_rendering_graphics
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateIntegrationRenderingGraphicsTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
    export(TARGETS terreate_adapter_asset_image_stb
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetImageStbTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
    export(TARGETS terreate_adapter_asset_gltf_cgltf
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetGltfCgltfTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_DRACO)
    export(TARGETS terreate_adapter_asset_draco
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetDracoTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_MESHOPT)
    export(TARGETS terreate_adapter_asset_meshopt
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetMeshoptTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_BASISU)
    export(TARGETS terreate_adapter_asset_basisu
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetBasisuTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT)
    export(TARGETS terreate_adapter_graphics_spirv_reflect
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterGraphicsSpirvReflectTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC)
    export(TARGETS terreate_adapter_graphics_shaderc
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterGraphicsShadercTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
    export(TARGETS terreate_adapter_asset_freetype
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetFreetypeTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ)
    export(TARGETS terreate_adapter_asset_harfbuzz
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetHarfbuzzTargets.cmake"
      NAMESPACE Terreate::)
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
    export(TARGETS terreate_adapter_asset_icu
      FILE "${CMAKE_CURRENT_BINARY_DIR}/TerreateAdapterAssetIcuTargets.cmake"
      NAMESPACE Terreate::)
  endif()

  set(_terreate_build_config "${CMAKE_CURRENT_BINARY_DIR}/TerreateConfig.cmake")
  set(_terreate_install_config
    "${CMAKE_CURRENT_BINARY_DIR}/generated/TerreateConfig.cmake")
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")

  # The build-tree package must probe the headers in their source locations;
  # an installed package instead resolves its public headers below the saved
  # install prefix.  Keep the roots distinct so a build-tree consumer cannot
  # accidentally validate against an installed or ambient header set.
  set(_terreate_build_config_header_roots
    "${PROJECT_SOURCE_DIR}/core/include"
    "${PROJECT_SOURCE_DIR}/modules/graphics/include")
  if(TERREATE_BUILD_GRAPHICS AND
     DEFINED PROJECT_VULKAN_HPP_INCLUDE_DIR AND
     NOT "${PROJECT_VULKAN_HPP_INCLUDE_DIR}" STREQUAL "")
    list(APPEND _terreate_build_config_header_roots
      "${PROJECT_VULKAN_HPP_INCLUDE_DIR}")
  endif()
  set(_terreate_install_config_header_roots
    "${CMAKE_INSTALL_INCLUDEDIR}")

  set(TERREATE_CONFIG_HEADER_ROOTS "${_terreate_build_config_header_roots}")
  configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/TerreateConfig.cmake.in"
    "${_terreate_build_config}"
    INSTALL_DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")

  set(TERREATE_CONFIG_HEADER_ROOTS "${_terreate_install_config_header_roots}")
  configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/TerreateConfig.cmake.in"
    "${_terreate_install_config}"
    INSTALL_DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  unset(TERREATE_CONFIG_HEADER_ROOTS)
  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/TerreateConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    # Before 1.0 a minor version may break the API: only the same MAJOR.MINOR is compatible.
    COMPATIBILITY SameMinorVersion)

  if(TERREATE_BUILD_CORE)
    install(EXPORT TerreateCoreTargets
      FILE TerreateCoreTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ASSET)
    install(EXPORT TerreateAssetTargets
      FILE TerreateAssetTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_GEOMETRY)
    install(EXPORT TerreateGeometryTargets
      FILE TerreateGeometryTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_RENDERING)
    install(EXPORT TerreateRenderingTargets
      FILE TerreateRenderingTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_UI)
    install(EXPORT TerreateUiTargets
      FILE TerreateUiTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_PLATFORM)
    install(EXPORT TerreatePlatformTargets
      FILE TerreatePlatformTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_GRAPHICS)
    install(EXPORT TerreateGraphicsTargets
      FILE TerreateGraphicsTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_INTEGRATION_PLATFORM_GRAPHICS)
    install(EXPORT TerreateIntegrationPlatformGraphicsTargets
      FILE TerreateIntegrationPlatformGraphicsTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS)
    install(EXPORT TerreateIntegrationAssetGraphicsTargets
      FILE TerreateIntegrationAssetGraphicsTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_INTEGRATION_ASSET_RENDERING)
    install(EXPORT TerreateIntegrationAssetRenderingTargets
      FILE TerreateIntegrationAssetRenderingTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_INTEGRATION_ASSET_UI)
    install(EXPORT TerreateIntegrationAssetUiTargets
      FILE TerreateIntegrationAssetUiTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_INTEGRATION_PLATFORM_UI)
    install(EXPORT TerreateIntegrationPlatformUiTargets
      FILE TerreateIntegrationPlatformUiTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS)
    install(EXPORT TerreateIntegrationRenderingGraphicsTargets
      FILE TerreateIntegrationRenderingGraphicsTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB)
    install(EXPORT TerreateAdapterAssetImageStbTargets
      FILE TerreateAdapterAssetImageStbTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF)
    install(EXPORT TerreateAdapterAssetGltfCgltfTargets
      FILE TerreateAdapterAssetGltfCgltfTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_DRACO)
    install(EXPORT TerreateAdapterAssetDracoTargets
      FILE TerreateAdapterAssetDracoTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_MESHOPT)
    install(EXPORT TerreateAdapterAssetMeshoptTargets
      FILE TerreateAdapterAssetMeshoptTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_BASISU)
    install(EXPORT TerreateAdapterAssetBasisuTargets
      FILE TerreateAdapterAssetBasisuTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT)
    install(EXPORT TerreateAdapterGraphicsSpirvReflectTargets
      FILE TerreateAdapterGraphicsSpirvReflectTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC)
    install(EXPORT TerreateAdapterGraphicsShadercTargets
      FILE TerreateAdapterGraphicsShadercTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
    install(EXPORT TerreateAdapterAssetFreetypeTargets
      FILE TerreateAdapterAssetFreetypeTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ)
    install(EXPORT TerreateAdapterAssetHarfbuzzTargets
      FILE TerreateAdapterAssetHarfbuzzTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  if(TERREATE_BUILD_ADAPTER_ASSET_ICU)
    install(EXPORT TerreateAdapterAssetIcuTargets
      FILE TerreateAdapterAssetIcuTargets.cmake
      NAMESPACE Terreate::
      DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  endif()
  install(FILES
    "${_terreate_install_config}"
    "${CMAKE_CURRENT_BINARY_DIR}/TerreateConfigVersion.cmake"
    DESTINATION "${TERREATE_INSTALL_CMAKEDIR}")
  # The license travels with the package (BSD-3-Clause requires the notice in redistributions).
  install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DOCDIR}")
endif()
