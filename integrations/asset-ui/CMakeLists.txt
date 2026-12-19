# The Asset-Ui Integration (#590): optional, CPU-only glue that makes Asset's text layout
# (layoutLines, layoutBidiLines) the measure callback of the Ui layout, through the public APIs
# only. Asset and Ui stay independent of each other; neither depends on this target. It has no
# Vulkan, no Graphics, no Adapter and no third-party dependency.
if(NOT TARGET terreate_asset OR NOT TARGET terreate_ui)
  message(FATAL_ERROR
    "Terreate IntegrationAssetUi requires both Asset and Ui; "
    "refusing to create an implicit component dependency")
endif()

add_library(terreate_integration_asset_ui STATIC
  src/asset_ui_error.cpp
  src/text_measure.cpp
  include/terreate/integration/asset_ui/asset_ui_error.hpp
  include/terreate/integration/asset_ui/text_measure.hpp)
target_include_directories(terreate_integration_asset_ui
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Exactly Asset and Ui (Core comes through them), as correct usage requirements for this static
# archive's own references.
target_link_libraries(terreate_integration_asset_ui PUBLIC
  Terreate::Asset Terreate::Ui)
# The width mapping is specified to be exact and reproducible: no FMA (same mechanism as Ui).
target_compile_options(terreate_integration_asset_ui PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_integration_asset_ui)

set_target_properties(terreate_integration_asset_ui PROPERTIES
  EXPORT_NAME IntegrationAssetUi)
add_library(Terreate::IntegrationAssetUi ALIAS terreate_integration_asset_ui)

install(TARGETS terreate_integration_asset_ui
  EXPORT TerreateIntegrationAssetUiTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
