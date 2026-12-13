# Meshes drawn with the baseline mesh shaders (#287): a primitive mesh uploaded through the
# Asset-Graphics Integration and drawn unlit and lit through the Rendering-Graphics Integration's
# draw recorder. Built with the Platform-Graphics Integration (TERREATE_BUILD_EXAMPLES), the
# Asset-Graphics Integration and the Rendering-Graphics Integration; not installed. The scene
# (mesh_scene.hpp) is also drawn offscreen by the CTest example.mesh_scene
# (tests/test_example_mesh_scene.cpp).
add_executable(terreate_example_mesh main.cpp mesh_scene.hpp)
target_link_libraries(terreate_example_mesh PRIVATE
  Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics
  Terreate::IntegrationRenderingGraphics)
target_include_directories(terreate_example_mesh PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
terreate_configure_target(terreate_example_mesh)

# The scripted run, with the same conventions as example.text: 90 frames, a resize at frame 30
# that must happen, the validation layer required present and silent; SKIP, never PASS, without a
# window system or when the window system does not resize the window.
add_test(NAME example.mesh
  COMMAND terreate_example_mesh --frames 90 --resize-at 30 --require-validation --require-resize)
set_tests_properties(example.mesh PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.mesh: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.mesh: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.mesh: error"
  TIMEOUT 60)
