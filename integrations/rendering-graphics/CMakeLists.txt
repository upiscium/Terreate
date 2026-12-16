# The Rendering-Graphics Integration (#287, part 1): optional glue that draws with Rendering's
# values through Graphics: the baseline mesh shader presets (unlit and Lambert), the pipeline and
# descriptor descriptions that fit them, the per-draw push constants and per-frame uniform
# packing, and one validated draw recorder, through the public APIs only. Rendering and Graphics
# stay independent of each other; neither depends on this target. It needs no Asset.
if(NOT TARGET terreate_rendering OR NOT TARGET terreate_graphics)
  message(FATAL_ERROR
    "Terreate IntegrationRenderingGraphics requires both Rendering and Graphics; "
    "refusing to create an implicit component dependency")
endif()

add_library(terreate_integration_rendering_graphics STATIC
  src/mesh_shaders.cpp
  src/mesh_spirv.cpp
  src/mesh_draw.cpp
  src/pbr_shaders.cpp
  src/pbr_spirv.cpp
  src/pbr_draw.cpp
  include/terreate/integration/rendering_graphics/mesh_shaders.hpp
  include/terreate/integration/rendering_graphics/mesh_draw.hpp
  include/terreate/integration/rendering_graphics/pbr_shaders.hpp
  include/terreate/integration/rendering_graphics/pbr_draw.hpp)
target_include_directories(terreate_integration_rendering_graphics
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Exactly Rendering and Graphics (Geometry and Core, and Vulkan, come through them), as correct
# usage requirements for this static archive's own references.
target_link_libraries(terreate_integration_rendering_graphics PUBLIC
  Terreate::Rendering Terreate::Graphics)
# The packing of the push constants and the uniform is specified to be exact and reproducible
# (same mechanism as Rendering): no FMA.
target_compile_options(terreate_integration_rendering_graphics PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_integration_rendering_graphics)

set_target_properties(terreate_integration_rendering_graphics PROPERTIES
  EXPORT_NAME IntegrationRenderingGraphics)
add_library(Terreate::IntegrationRenderingGraphics ALIAS terreate_integration_rendering_graphics)

install(TARGETS terreate_integration_rendering_graphics
  EXPORT TerreateIntegrationRenderingGraphicsTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")

# The mesh shaders (#287, part 1): shaders/mesh.vert, mesh_unlit.frag and mesh_lambert.frag are
# compiled OFFLINE by shaders/make_mesh_spirv.sh into src/mesh_spirv.cpp (and pbr.vert and pbr.frag,
# #289 part 2, into src/pbr_spirv.cpp by the same script); no shader compiler is
# needed to build. The GLSL sources are NOT installed: the installed library carries the SPIR-V,
# and an application that wants a custom shader takes the GLSL from the source tree (it is the
# documented starting point) and builds its own pipeline from the description helpers. The drift
# check CTest (integration.rendering_graphics.mesh_shader_drift) is registered in the top-level
# CMakeLists.txt.
