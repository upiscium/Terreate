# The HarfBuzz Adapter (#301 part 5): a shaper for Asset's ShaperView (terreate/asset/text_shaper.hpp)
# that shapes one run with HarfBuzz. It is an Adapter in the architecture sense: it depends on its
# contract (Asset, and Core through it) and its backend (HarfBuzz) only, and Asset and every other
# component stay free of it and of HarfBuzz. It does NOT depend on the FreeType Adapter: both read
# the same font bytes. Asset itself ships no shaper backend: nothing there calls this Adapter.
if(NOT TARGET terreate_asset)
  message(FATAL_ERROR
    "Terreate AdapterAssetHarfbuzz requires Asset; refusing to create an implicit component "
    "dependency")
endif()
if(NOT TARGET terreate_harfbuzz_backend)
  message(FATAL_ERROR
    "Terreate AdapterAssetHarfbuzz needs HarfBuzz; the top-level project resolves it "
    "(TERREATE_HARFBUZZ_DIR, HARFBUZZ_DIR or a standard install such as Debian's libharfbuzz-dev)")
endif()

add_library(terreate_adapter_asset_harfbuzz STATIC
  src/errors.cpp
  src/shaper.cpp
  src/harfbuzz_backend.hpp
  include/terreate/adapter/asset_harfbuzz/shaper.hpp)
target_include_directories(terreate_adapter_asset_harfbuzz
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# HarfBuzz is a private implementation detail: only src/harfbuzz_backend.hpp includes a HarfBuzz
# header, and no public header does. It is linked PRIVATE (for a static library CMake exports that
# as a link-only requirement, so the installed package defines the same imported target again for
# this component only). Its include directory comes from the imported target, which CMake treats
# as SYSTEM, so the third-party headers produce no diagnostics of their own (nor for clang-tidy).
target_link_libraries(terreate_adapter_asset_harfbuzz
  PUBLIC Terreate::Asset
  PRIVATE terreate_harfbuzz_backend)
terreate_configure_target(terreate_adapter_asset_harfbuzz)

set_target_properties(terreate_adapter_asset_harfbuzz PROPERTIES
  EXPORT_NAME AdapterAssetHarfbuzz)
add_library(Terreate::AdapterAssetHarfbuzz ALIAS terreate_adapter_asset_harfbuzz)

install(TARGETS terreate_adapter_asset_harfbuzz
  EXPORT TerreateAdapterAssetHarfbuzzTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
