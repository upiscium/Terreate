# The Basis Universal Adapter (#325 step 2): transcodes the Basis Universal data of a parsed KTX2
# file into a GPU block format the application chooses. It is an Adapter in the architecture
# sense: it depends on its contract (Asset) and its backend (the Basis Universal transcoder)
# only, and Asset, Graphics, the other Adapters and every other component stay free of it and of
# Basis Universal.
if(NOT TARGET terreate_asset)
  message(FATAL_ERROR
    "Terreate AdapterAssetBasisu requires Asset; refusing to create an "
    "implicit component dependency")
endif()
if("${_terreate_basisu_dir}" STREQUAL "")
  message(FATAL_ERROR
    "Terreate AdapterAssetBasisu needs a Basis Universal source tree; the top-level project "
    "resolves it (TERREATE_BASISU_DIR or BASISU_DIR)")
endif()

# The backend: the transcoder and its Zstandard decoder, compiled from the source tree into this
# Adapter. They are third-party code outside this repository: an OBJECT library of its own, so
# that no project warning flag or analysis applies to them (its include directory is SYSTEM, and
# the files are not part of the repository's lint list), and so that the objects can be added to
# the Adapter's archive without becoming an exported dependency of it (the installed package
# needs nothing from Basis Universal).
#  - NDEBUG: the transcoder's assert()s are developer checks of its own invariants and some can be
#    reached by corrupt data; a hostile file must fail with an error, not abort a Debug build.
#  - Debug builds are optimized (-O1): the transcoder is table driven and about 20 times slower
#    unoptimized, which makes the tests' thousands of hostile files take minutes.
#  - -fno-strict-aliasing: the transcoder asks for it under GCC (basisu_transcoder_internal.h).
#  - Position independent: the archive may be linked into a position independent executable.
add_library(terreate_basisu_backend OBJECT
  "${_terreate_basisu_dir}/transcoder/basisu_transcoder.cpp"
  "${_terreate_basisu_dir}/zstd/zstddeclib.c")
target_include_directories(terreate_basisu_backend SYSTEM PRIVATE
  "${_terreate_basisu_dir}/transcoder")
target_compile_definitions(terreate_basisu_backend PRIVATE NDEBUG)
set_target_properties(terreate_basisu_backend PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  C_STANDARD 99)
set_property(TARGET terreate_basisu_backend PROPERTY CXX_SCAN_FOR_MODULES OFF)
target_compile_options(terreate_basisu_backend PRIVATE
  -w
  -fno-strict-aliasing
  $<$<CONFIG:Debug>:-O1>)

add_library(terreate_adapter_asset_basisu STATIC
  src/transcoder.cpp
  src/basisu_backend.hpp
  include/terreate/adapter/asset_basisu/transcoder.hpp
  $<TARGET_OBJECTS:terreate_basisu_backend>)
target_include_directories(terreate_adapter_asset_basisu
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# The transcoder header is a SYSTEM include of this target only (not a usage requirement), so the
# third-party header produces no diagnostics of its own (nor for clang-tidy), and a consumer sees
# nothing of Basis Universal.
target_include_directories(terreate_adapter_asset_basisu SYSTEM PRIVATE
  "${_terreate_basisu_dir}/transcoder")
target_link_libraries(terreate_adapter_asset_basisu PUBLIC Terreate::Asset)
terreate_configure_target(terreate_adapter_asset_basisu)

set_target_properties(terreate_adapter_asset_basisu PROPERTIES
  EXPORT_NAME AdapterAssetBasisu)
add_library(Terreate::AdapterAssetBasisu ALIAS terreate_adapter_asset_basisu)

install(TARGETS terreate_adapter_asset_basisu
  EXPORT TerreateAdapterAssetBasisuTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
