# The Asset-Rendering Integration (#286, part 3): optional CPU-only glue that converts Asset's node
# transforms and punctual lights into Rendering's Transform, Mat4 and Light through the public APIs
# only. Asset and Rendering stay independent of each other; neither depends on this target. It has
# no Vulkan, no GPU and no third-party dependency.
if(NOT TARGET terreate_asset OR NOT TARGET terreate_rendering)
  message(FATAL_ERROR
    "Terreate IntegrationAssetRendering requires both Asset and Rendering; "
    "refusing to create an implicit component dependency")
endif()

add_library(terreate_integration_asset_rendering STATIC
  src/transform.cpp
  src/light.cpp
  src/material.cpp
  src/world.cpp
  include/terreate/integration/asset_rendering/transform.hpp
  include/terreate/integration/asset_rendering/light.hpp
  include/terreate/integration/asset_rendering/material.hpp
  include/terreate/integration/asset_rendering/world.hpp)
target_include_directories(terreate_integration_asset_rendering
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Exactly Asset and Rendering (Geometry and Core come through them), as correct usage requirements
# for this static archive's own references.
target_link_libraries(terreate_integration_asset_rendering PUBLIC
  Terreate::Asset Terreate::Rendering)
# The conversions are specified to be exact and reproducible (same mechanism as Rendering): no FMA.
target_compile_options(terreate_integration_asset_rendering PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_integration_asset_rendering)

set_target_properties(terreate_integration_asset_rendering PROPERTIES
  EXPORT_NAME IntegrationAssetRendering)
add_library(Terreate::IntegrationAssetRendering ALIAS terreate_integration_asset_rendering)

install(TARGETS terreate_integration_asset_rendering
  EXPORT TerreateIntegrationAssetRenderingTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
