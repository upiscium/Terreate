# The meshoptimizer Adapter (#476): decodes one meshopt-compressed buffer (the data of a glTF
# EXT_meshopt_compression buffer view) from memory into the bytes that stand in for the buffer
# view. It is an Adapter in the architecture sense: it depends on its contract (Asset) and its
# backend (meshoptimizer) only, and Asset, Graphics, the glTF, stb and Draco Adapters and every
# other component stay free of it and of meshoptimizer.
if(NOT TARGET terreate_asset)
  message(FATAL_ERROR
    "Terreate AdapterAssetMeshopt requires Asset; refusing to create an "
    "implicit component dependency")
endif()
if("${_terreate_meshopt_target}" STREQUAL "")
  message(FATAL_ERROR
    "Terreate AdapterAssetMeshopt needs meshoptimizer; the top-level project resolves it "
    "(TERREATE_MESHOPT_DIR, MESHOPT_DIR or find_package(meshoptimizer CONFIG))")
endif()

add_library(terreate_adapter_asset_meshopt STATIC
  src/decoder.cpp
  src/meshopt_backend.hpp
  include/terreate/adapter/asset_meshopt/decoder.hpp)
target_include_directories(terreate_adapter_asset_meshopt
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# meshoptimizer is a private implementation detail: no public header includes it. It is a
# compiled library, so it is linked (PRIVATE: for a static library CMake exports it as a
# link-only requirement) and the installed package finds it again for this component only. Its
# include directories come from the imported target, which CMake treats as SYSTEM, so the
# third-party header produces no diagnostics of its own (nor for clang-tidy).
target_link_libraries(terreate_adapter_asset_meshopt
  PUBLIC Terreate::Asset
  PRIVATE ${_terreate_meshopt_target})
terreate_configure_target(terreate_adapter_asset_meshopt)

set_target_properties(terreate_adapter_asset_meshopt PROPERTIES
  EXPORT_NAME AdapterAssetMeshopt)
add_library(Terreate::AdapterAssetMeshopt ALIAS terreate_adapter_asset_meshopt)

install(TARGETS terreate_adapter_asset_meshopt
  EXPORT TerreateAdapterAssetMeshoptTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
