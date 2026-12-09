cmake_minimum_required(VERSION 3.28)

# The drift check of the SPIR-V of examples/ibl (#290, part 5), like the glyph one: ibl_spirv.hpp
# records the SHA-256 of ibl.vert and ibl.frag it was generated from; this fails when a GLSL file
# changed and shaders/make_ibl_spirv.sh was not run. It cannot tell whether the words themselves
# match (that needs glslangValidator, which the build does not need).
#
# Input: TERREATE_IBL_EXAMPLE_DIR (examples/ibl).
if(NOT DEFINED TERREATE_IBL_EXAMPLE_DIR)
  message(FATAL_ERROR "ibl_shader_drift: TERREATE_IBL_EXAMPLE_DIR is required")
endif()

set(_spirv "${TERREATE_IBL_EXAMPLE_DIR}/ibl_spirv.hpp")
file(READ "${_spirv}" _text)
set(_failures "")
foreach(_name IN ITEMS ibl.vert ibl.frag)
  file(SHA256 "${TERREATE_IBL_EXAMPLE_DIR}/shaders/${_name}" _actual)
  string(REGEX MATCH "// ${_name} SHA-256: ([0-9a-f]+)" _match "${_text}")
  if(NOT _match)
    string(APPEND _failures "  ${_name}: no recorded SHA-256 in ibl_spirv.hpp\n")
  elseif(NOT CMAKE_MATCH_1 STREQUAL _actual)
    string(APPEND _failures
      "  ${_name}: recorded ${CMAKE_MATCH_1} but the file is ${_actual}\n")
  endif()
endforeach()
if(NOT "${_failures}" STREQUAL "")
  message(FATAL_ERROR
    "ibl_shader_drift: the GLSL changed since ibl_spirv.hpp was generated; run "
    "examples/ibl/shaders/make_ibl_spirv.sh:\n${_failures}")
endif()
message("example.ibl_shader_drift: ibl_shader_drift=PASS")
