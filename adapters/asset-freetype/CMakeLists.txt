# The FreeType Adapter (#527): opens TrueType/OpenType font faces from memory behind Asset's font
# contracts (terreate/asset/font.hpp) on the calling thread. It is an Adapter in the architecture
# sense: it depends on its contract (Asset, and Core through it) and its backend (FreeType) only,
# and Asset and every other component stay free of it and of FreeType. Asset itself ships no font
# parser: nothing there calls this Adapter.
if(NOT TARGET terreate_asset)
  message(FATAL_ERROR
    "Terreate AdapterAssetFreetype requires Asset; refusing to create an implicit component "
    "dependency")
endif()
if(NOT TARGET terreate_freetype_backend)
  message(FATAL_ERROR
    "Terreate AdapterAssetFreetype needs FreeType; the top-level project resolves it "
    "(TERREATE_FREETYPE_DIR, FREETYPE_DIR or a standard install such as Debian's libfreetype-dev)")
endif()

add_library(terreate_adapter_asset_freetype STATIC
  src/container.cpp
  src/errors.cpp
  src/rasterizer.cpp
  src/freetype_backend.hpp
  include/terreate/adapter/asset_freetype/rasterizer.hpp)
target_include_directories(terreate_adapter_asset_freetype
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# FreeType is a private implementation detail: only src/freetype_backend.hpp includes a FreeType
# header, and no public header does. It is linked PRIVATE (for a static library CMake exports that as
# a link-only requirement, so the installed package defines the same imported target again for this
# component only). Its include directory comes from the imported target, which CMake treats as
# SYSTEM, so the third-party headers produce no diagnostics of their own (nor for clang-tidy).
target_link_libraries(terreate_adapter_asset_freetype
  PUBLIC Terreate::Asset
  PRIVATE terreate_freetype_backend)
terreate_configure_target(terreate_adapter_asset_freetype)

set_target_properties(terreate_adapter_asset_freetype PROPERTIES
  EXPORT_NAME AdapterAssetFreetype)
add_library(Terreate::AdapterAssetFreetype ALIAS terreate_adapter_asset_freetype)

install(TARGETS terreate_adapter_asset_freetype
  EXPORT TerreateAdapterAssetFreetypeTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
