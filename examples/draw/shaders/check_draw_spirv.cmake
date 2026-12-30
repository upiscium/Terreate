cmake_minimum_required(VERSION 3.28)

# The drift check of the SPIR-V of examples/draw: draw_spirv.hpp records the SHA-256 of draw.vert
# and draw.frag it was generated from; this fails when a GLSL file changed and
# shaders/make_draw_spirv.sh was not run. It cannot tell whether the words themselves
# match (that needs glslangValidator, which the build does not need).
#
# Input: TERREATE_DRAW_EXAMPLE_DIR (examples/draw).
if(NOT DEFINED TERREATE_DRAW_EXAMPLE_DIR)
  message(FATAL_ERROR "draw_shader_drift: TERREATE_DRAW_EXAMPLE_DIR is required")
endif()

set(_spirv "${TERREATE_DRAW_EXAMPLE_DIR}/draw_spirv.hpp")
file(READ "${_spirv}" _text)
set(_failures "")
foreach(_name IN ITEMS draw.vert draw.frag)
  file(SHA256 "${TERREATE_DRAW_EXAMPLE_DIR}/shaders/${_name}" _actual)
  string(REGEX MATCH "// ${_name} SHA-256: ([0-9a-f]+)" _match "${_text}")
  if(NOT _match)
    string(APPEND _failures "  ${_name}: no recorded SHA-256 in draw_spirv.hpp\n")
  elseif(NOT CMAKE_MATCH_1 STREQUAL _actual)
    string(APPEND _failures
      "  ${_name}: recorded ${CMAKE_MATCH_1} but the file is ${_actual}\n")
  endif()
endforeach()
if(NOT "${_failures}" STREQUAL "")
  message(FATAL_ERROR
    "draw_shader_drift: the GLSL changed since draw_spirv.hpp was generated; run "
    "examples/draw/shaders/make_draw_spirv.sh:\n${_failures}")
endif()
message("example.draw_shader_drift: draw_shader_drift=PASS")
