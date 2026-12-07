cmake_minimum_required(VERSION 3.28)

# The drift check of the glyph SPIR-V (#344, part 3): src/glyph_spirv.cpp records the SHA-256 of
# glyph.vert and glyph.frag it was generated from; this fails when a GLSL file changed and
# shaders/make_glyph_spirv.sh was not run. It cannot tell whether the SPIR-V itself matches (that
# needs glslangValidator, which the build does not need); the golden hashes in
# tests/test_integration_asset_graphics_glyph_shaders.cpp pin the words.
#
# Input: TERREATE_GLYPH_ASSET_GRAPHICS_DIR (integrations/asset-graphics).
if(NOT DEFINED TERREATE_GLYPH_ASSET_GRAPHICS_DIR)
  message(FATAL_ERROR "glyph_shader_drift: TERREATE_GLYPH_ASSET_GRAPHICS_DIR is required")
endif()

set(_spirv "${TERREATE_GLYPH_ASSET_GRAPHICS_DIR}/src/glyph_spirv.cpp")
file(READ "${_spirv}" _text)
set(_failures "")
foreach(_name IN ITEMS glyph.vert glyph.frag)
  file(SHA256 "${TERREATE_GLYPH_ASSET_GRAPHICS_DIR}/shaders/${_name}" _actual)
  string(REGEX MATCH "// ${_name} SHA-256: ([0-9a-f]+)" _match "${_text}")
  if(NOT _match)
    string(APPEND _failures "  ${_name}: no recorded SHA-256 in glyph_spirv.cpp\n")
  elseif(NOT CMAKE_MATCH_1 STREQUAL _actual)
    string(APPEND _failures
      "  ${_name}: recorded ${CMAKE_MATCH_1} but the file is ${_actual}\n")
  endif()
endforeach()
if(NOT "${_failures}" STREQUAL "")
  message(FATAL_ERROR
    "glyph_shader_drift: the GLSL changed since glyph_spirv.cpp was generated; run "
    "integrations/asset-graphics/shaders/make_glyph_spirv.sh:\n${_failures}")
endif()
message("integration.asset_graphics.glyph_shader_drift: glyph_shader_drift=PASS")
