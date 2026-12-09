# Image-based lighting, first sampled (#290, part 5): a procedural HDR sky becomes an
# asset::IblData (SH9, prefiltered specular cube, BRDF LUT), is uploaded with uploadIblBlocking and
# is read by one fragment shader in a window: roughness bands of the cube, metal and dielectric
# sphere impostors, and the BRDF LUT. Built with the Platform-Graphics Integration
# (TERREATE_BUILD_EXAMPLES) and the Asset-Graphics Integration (the IBL upload); not installed. The
# scene (ibl_content.hpp, ibl_layout.hpp, ibl_scene.hpp) is also drawn offscreen by the CTest
# example.ibl_scene (tests/test_example_ibl_scene.cpp). The SPIR-V (ibl_spirv.hpp) is made offline
# by shaders/make_ibl_spirv.sh; the CTest example.ibl_shader_drift checks the GLSL against it.
add_executable(terreate_example_ibl main.cpp ibl_content.hpp ibl_layout.hpp ibl_scene.hpp
  ibl_spirv.hpp)
target_link_libraries(terreate_example_ibl PRIVATE
  Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics)
target_include_directories(terreate_example_ibl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
terreate_configure_target(terreate_example_ibl)

# The scripted run, with the same conventions as example.triangle: 90 frames, a resize at frame
# 30 that must happen, the validation layer required present and silent; SKIP, never PASS,
# without a window system, when the window system does not resize the window, or when the device
# cannot filter 32-bit float images linearly.
add_test(NAME example.ibl
  COMMAND terreate_example_ibl --frames 90 --resize-at 30 --require-validation --require-resize)
set_tests_properties(example.ibl PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.ibl: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.ibl: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.ibl: error"
  TIMEOUT 120)

# The GLSL against the SHA-256 recorded in ibl_spirv.hpp (no shader compiler needed).
add_test(NAME example.ibl_shader_drift
  COMMAND ${CMAKE_COMMAND} -DTERREATE_IBL_EXAMPLE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/shaders/check_ibl_spirv.cmake)
set_tests_properties(example.ibl_shader_drift PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.ibl_shader_drift: ibl_shader_drift=PASS")
