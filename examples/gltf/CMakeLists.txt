# The glTF viewer (refs #286, #287, #289, #290): decodes a glTF (a model generated in code by
# default, `--model` for a file), converts it to Rendering values with the Asset-Rendering
# Integration and draws it with the PBR preset. Built with the Platform-Graphics Integration
# (TERREATE_BUILD_EXAMPLES), the Asset-Graphics, Asset-Rendering and Rendering-Graphics
# Integrations and the cgltf and stb_image Adapters; not installed. The scene (gltf_scene.hpp) is
# also drawn offscreen by the CTest example.gltf_scene (tests/test_example_gltf_scene.cpp) and the
# CPU half (gltf_plan.hpp) is tested by example.gltf_plan. The PBR helpers and the procedural sky
# are those of examples/pbr and examples/ibl (included from there).
add_executable(terreate_example_gltf main.cpp gltf_builder.hpp gltf_plan.hpp gltf_scene.hpp)
target_link_libraries(terreate_example_gltf PRIVATE
  Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics
  Terreate::IntegrationAssetRendering Terreate::IntegrationRenderingGraphics
  Terreate::AdapterAssetGltfCgltf Terreate::AdapterAssetImageStb)
target_include_directories(terreate_example_gltf PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
  "${PROJECT_SOURCE_DIR}/examples/pbr" "${PROJECT_SOURCE_DIR}/examples/ibl")
terreate_configure_target(terreate_example_gltf)

# The scripted run, with the same conventions as example.pbr: 90 frames, a resize at frame 30 that
# must happen, the validation layer required present and silent; SKIP, never PASS, without a window
# system, when the window system does not resize the window, or when the device cannot filter
# 32-bit float images linearly.
add_test(NAME example.gltf
  COMMAND terreate_example_gltf --frames 90 --resize-at 30 --require-validation --require-resize)
set_tests_properties(example.gltf PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.gltf: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.gltf: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.gltf: error"
  TIMEOUT 120)

# The same with --strict: the generated model has nothing unsupported, ignored or refused, so
# --strict must pass (the loading and reporting are done before the window, so this also fails
# when the generated model starts to report something).
add_test(NAME example.gltf_strict
  COMMAND terreate_example_gltf --strict --frames 3 --require-validation)
set_tests_properties(example.gltf_strict PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.gltf: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.gltf: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.gltf: error"
  TIMEOUT 120)
