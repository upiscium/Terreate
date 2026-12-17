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

# Culling and picking (refs #326 #327 #328), through the window: a camera that sees part of the model
# (`--zoom 6`) reports draws culled, `--no-cull` reports none (and draws all), and `--pick X,Y` picks
# once at the first frame and prints a hit or a miss (the exact nodes and distances are the CPU test
# example.gltf_plan and the GPU test example.gltf_scene; the window size here is the window system's).
add_test(NAME example.gltf_cull
  COMMAND terreate_example_gltf --zoom 6 --frames 5 --require-validation)
set_tests_properties(example.gltf_cull PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.gltf: cull=on draws=8 visible=[0-9]+ culled=[1-9][0-9]*\n.*example\\.gltf: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.gltf: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.gltf: error"
  TIMEOUT 120)

add_test(NAME example.gltf_nocull
  COMMAND terreate_example_gltf --zoom 6 --no-cull --frames 5 --require-validation)
set_tests_properties(example.gltf_nocull PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.gltf: cull=off draws=8 visible=8 culled=0\n.*example\\.gltf: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.gltf: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.gltf: error"
  TIMEOUT 120)

add_test(NAME example.gltf_pick
  COMMAND terreate_example_gltf --pick 320,330 --frames 5 --require-validation)
set_tests_properties(example.gltf_pick PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.gltf: pick source=option x=320\\.0 y=330\\.0 (hit node [0-9]+ |miss\n).*example\\.gltf: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.gltf: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.gltf: error"
  TIMEOUT 120)
