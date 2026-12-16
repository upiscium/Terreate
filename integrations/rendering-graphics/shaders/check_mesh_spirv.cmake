cmake_minimum_required(VERSION 3.28)

# The drift check of the mesh and PBR SPIR-V (#287, #289): src/mesh_spirv.cpp and
# src/pbr_spirv.cpp record the SHA-256 of mesh.vert,
# mesh_unlit.frag and mesh_lambert.frag it was generated from; this fails when a GLSL file changed
# and shaders/make_mesh_spirv.sh was not run. It cannot tell whether the SPIR-V itself matches (that
# needs glslangValidator, which the build does not need); the golden hashes in
# tests/test_integration_rendering_graphics_mesh_shaders.cpp pin the words.
#
# Input: TERREATE_MESH_RENDERING_GRAPHICS_DIR (integrations/rendering-graphics).
if(NOT DEFINED TERREATE_MESH_RENDERING_GRAPHICS_DIR)
  message(FATAL_ERROR "mesh_shader_drift: TERREATE_MESH_RENDERING_GRAPHICS_DIR is required")
endif()

file(READ "${TERREATE_MESH_RENDERING_GRAPHICS_DIR}/src/mesh_spirv.cpp" _mesh_text)
file(READ "${TERREATE_MESH_RENDERING_GRAPHICS_DIR}/src/pbr_spirv.cpp" _pbr_text)
set(_failures "")
foreach(_name IN ITEMS mesh.vert mesh_unlit.frag mesh_lambert.frag pbr.vert pbr.frag)
  if(_name MATCHES "^pbr")
    set(_text "${_pbr_text}")
  else()
    set(_text "${_mesh_text}")
  endif()
  file(SHA256 "${TERREATE_MESH_RENDERING_GRAPHICS_DIR}/shaders/${_name}" _actual)
  string(REPLACE "." "\\." _pattern "${_name}")
  string(REGEX MATCH "// ${_pattern} SHA-256: ([0-9a-f]+)" _match "${_text}")
  if(NOT _match)
    string(APPEND _failures "  ${_name}: no recorded SHA-256 in the generated SPIR-V source\n")
  elseif(NOT CMAKE_MATCH_1 STREQUAL _actual)
    string(APPEND _failures
      "  ${_name}: recorded ${CMAKE_MATCH_1} but the file is ${_actual}\n")
  endif()
endforeach()
if(NOT "${_failures}" STREQUAL "")
  message(FATAL_ERROR
    "mesh_shader_drift: the GLSL changed since mesh_spirv.cpp was generated; run "
    "integrations/rendering-graphics/shaders/make_mesh_spirv.sh:\n${_failures}")
endif()
message("integration.rendering_graphics.mesh_shader_drift: mesh_shader_drift=PASS")
