# The Draco Adapter (#475): decodes Draco-compressed triangle meshes from memory into an
# Asset MeshData. It is an Adapter in the architecture sense: it depends on its contract
# (Asset) and its backend (libdraco) only, and Asset, Graphics, the glTF and stb Adapters and
# every other component stay free of it and of Draco.
if(NOT TARGET terreate_asset)
  message(FATAL_ERROR
    "Terreate AdapterAssetDraco requires Asset; refusing to create an "
    "implicit component dependency")
endif()
if("${_terreate_draco_target}" STREQUAL "")
  message(FATAL_ERROR
    "Terreate AdapterAssetDraco needs Draco; the top-level project resolves it "
    "(TERREATE_DRACO_DIR, DRACO_DIR or find_package(draco CONFIG))")
endif()

add_library(terreate_adapter_asset_draco STATIC
  src/decoder.cpp
  src/draco_backend.hpp
  include/terreate/adapter/asset_draco/decoder.hpp)
target_include_directories(terreate_adapter_asset_draco
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Draco is a private implementation detail: no public header includes it. It is a compiled
# library, so it is linked (PRIVATE: for a static library CMake exports it as a link-only
# requirement) and the installed package finds it again for this component only. Its include
# directories come from the imported target, which CMake treats as SYSTEM, so the
# third-party headers produce no diagnostics of their own (nor for clang-tidy).
target_link_libraries(terreate_adapter_asset_draco
  PUBLIC Terreate::Asset
  PRIVATE ${_terreate_draco_target})
terreate_configure_target(terreate_adapter_asset_draco)

set_target_properties(terreate_adapter_asset_draco PROPERTIES
  EXPORT_NAME AdapterAssetDraco)
add_library(Terreate::AdapterAssetDraco ALIAS terreate_adapter_asset_draco)

install(TARGETS terreate_adapter_asset_draco
  EXPORT TerreateAdapterAssetDracoTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
