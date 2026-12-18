# The ICU Adapter (#561): UAX #14 line break opportunities (with kinsoku) for Asset's
# BreakOpportunity list (terreate/asset/text_layout.hpp), computed with ICU's line break iterator.
# It is an Adapter in the architecture sense: it depends on its contract (Asset, and Core through
# it) and its backend (ICU) only, and Asset and every other component stay free of it and of ICU.
# The bidirectional algorithm (UAX #9, #560: paragraph direction and embedding levels, part 1) is in
# this component too, over the same backend (ubidi), in terreate/adapter/asset_icu/bidi.hpp.
# Asset itself ships no UAX #14 or UAX #9 implementation: nothing there calls this Adapter.
if(NOT TARGET terreate_asset)
  message(FATAL_ERROR
    "Terreate AdapterAssetIcu requires Asset; refusing to create an implicit component "
    "dependency")
endif()
if(NOT TARGET terreate_icu_backend)
  message(FATAL_ERROR
    "Terreate AdapterAssetIcu needs ICU; the top-level project resolves it "
    "(TERREATE_ICU_DIR, ICU_DIR or a standard install that is new enough)")
endif()

add_library(terreate_adapter_asset_icu STATIC
  src/errors.cpp
  src/bidi.cpp
  src/line_break.cpp
  src/icu_backend.hpp
  src/icu_support.hpp
  include/terreate/adapter/asset_icu/bidi.hpp
  include/terreate/adapter/asset_icu/line_break.hpp)
target_include_directories(terreate_adapter_asset_icu
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# ICU is a private implementation detail: only src/icu_backend.hpp includes an ICU header, and no
# public header does. It is linked PRIVATE (for a static library CMake exports that as a link-only
# requirement, so the installed package defines the same imported target again for this component
# only). Its include directory comes from the imported target, which CMake treats as SYSTEM, so the
# third-party headers produce no diagnostics of their own (nor for clang-tidy). The imported
# library is libicuuc, which holds the break iterators; libicudata and the other ICU libraries it
# needs are found by the dynamic loader through it.
target_link_libraries(terreate_adapter_asset_icu
  PUBLIC Terreate::Asset
  PRIVATE terreate_icu_backend)
terreate_configure_target(terreate_adapter_asset_icu)

set_target_properties(terreate_adapter_asset_icu PROPERTIES
  EXPORT_NAME AdapterAssetIcu)
add_library(Terreate::AdapterAssetIcu ALIAS terreate_adapter_asset_icu)

install(TARGETS terreate_adapter_asset_icu
  EXPORT TerreateAdapterAssetIcuTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
