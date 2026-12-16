# The Asset-Graphics Integration (#279): optional glue that turns an Asset
# MeshData into Graphics buffers and upload items through the public APIs only.
# Asset stays Vulkan-free and Graphics stays independent of Asset; neither
# depends on this target.
if(NOT TARGET terreate_asset OR NOT TARGET terreate_graphics)
  message(FATAL_ERROR
    "Terreate IntegrationAssetGraphics requires both Asset and Graphics; "
    "refusing to create an implicit component dependency")
endif()

add_library(terreate_integration_asset_graphics STATIC
  src/upload_submit_hook.cpp
  src/mesh_upload.cpp
  src/image_upload.cpp
  src/texture_upload.cpp
  src/compressed_image_upload.cpp
  src/compressed_image_upload_convenience.cpp
  src/mesh_upload_convenience.cpp
  src/image_upload_convenience.cpp
  src/glyph_instances.cpp
  src/shaped_placement.cpp
  src/glyph_atlas_upload.cpp
  src/glyph_atlas_upload_convenience.cpp
  src/glyph_render.cpp
  src/glyph_spirv.cpp
  src/ibl_upload.cpp
  src/ibl_upload_convenience.cpp
  include/terreate/integration/asset_graphics/upload_submit_hook.hpp
  include/terreate/integration/asset_graphics/mesh_upload.hpp
  include/terreate/integration/asset_graphics/image_upload.hpp
  include/terreate/integration/asset_graphics/texture_upload.hpp
  include/terreate/integration/asset_graphics/compressed_image_upload.hpp
  include/terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp
  include/terreate/integration/asset_graphics/mesh_upload_convenience.hpp
  include/terreate/integration/asset_graphics/image_upload_convenience.hpp
  include/terreate/integration/asset_graphics/glyph_placement.hpp
  include/terreate/integration/asset_graphics/glyph_index.hpp
  include/terreate/integration/asset_graphics/shaped_placement.hpp
  include/terreate/integration/asset_graphics/glyph_atlas_upload.hpp
  include/terreate/integration/asset_graphics/glyph_atlas_upload_convenience.hpp
  include/terreate/integration/asset_graphics/glyph_shaders.hpp
  include/terreate/integration/asset_graphics/glyph_render.hpp
  include/terreate/integration/asset_graphics/ibl_upload.hpp
  include/terreate/integration/asset_graphics/ibl_upload_convenience.hpp)
target_include_directories(terreate_integration_asset_graphics
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Exactly Asset and Graphics (Core and Vulkan come through them), as correct
# usage requirements for this static archive's own references.
target_link_libraries(terreate_integration_asset_graphics PUBLIC
  Terreate::Asset Terreate::Graphics)
terreate_configure_target(terreate_integration_asset_graphics)

set_target_properties(terreate_integration_asset_graphics PROPERTIES
  EXPORT_NAME IntegrationAssetGraphics)
add_library(Terreate::IntegrationAssetGraphics ALIAS terreate_integration_asset_graphics)

install(TARGETS terreate_integration_asset_graphics
  EXPORT TerreateIntegrationAssetGraphicsTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")

# The glyph shaders (#344, part 3): shaders/glyph.vert and glyph.frag are compiled OFFLINE by
# shaders/make_glyph_spirv.sh into src/glyph_spirv.cpp; no shader compiler is needed to build. The
# GLSL sources are NOT installed: the installed library carries the SPIR-V, and an application
# that wants a custom shader takes the GLSL from the source tree (it is the documented starting
# point) and builds its own pipeline from the description helpers. The drift check CTest
# (integration.asset_graphics.glyph_shader_drift) is registered in the top-level CMakeLists.txt.
