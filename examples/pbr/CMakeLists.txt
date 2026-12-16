# The PBR preset (#289): a grid of spheres of rising metallic and roughness and a glTF-like
# rendering::Material sphere, lit by one directional light and by an environment built on the CPU,
# drawn with the PBR shaders and the draw recorder of the Rendering-Graphics Integration. Built with
# the Platform-Graphics Integration (TERREATE_BUILD_EXAMPLES), the Asset-Graphics Integration and the
# Rendering-Graphics Integration; not installed. The scene (pbr_scene.hpp) is also drawn offscreen by
# the CTest example.pbr_scene (tests/test_example_pbr_scene.cpp). The procedural sky is that of
# examples/ibl (ibl_content.hpp, included from there).
add_executable(terreate_example_pbr main.cpp pbr_scene.hpp)
target_link_libraries(terreate_example_pbr PRIVATE
  Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics
  Terreate::IntegrationRenderingGraphics)
target_include_directories(terreate_example_pbr PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
  "${PROJECT_SOURCE_DIR}/examples/ibl")
terreate_configure_target(terreate_example_pbr)

# The scripted run, with the same conventions as example.mesh: 90 frames, a resize at frame 30 that
# must happen, the validation layer required present and silent; SKIP, never PASS, without a window
# system, when the window system does not resize the window, or when the device cannot filter
# 32-bit float images linearly.
add_test(NAME example.pbr
  COMMAND terreate_example_pbr --frames 90 --resize-at 30 --require-validation --require-resize)
set_tests_properties(example.pbr PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.pbr: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.pbr: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.pbr: error"
  TIMEOUT 120)
