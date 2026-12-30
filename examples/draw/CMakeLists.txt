# The two programs of docs/getting-started.md, "3. Draw something": a triangle (triangle.cpp)
# and the same program turned into a quad (quad.cpp). Both draw with the SPIR-V in
# draw_spirv.hpp, made offline from shaders/draw.vert and shaders/draw.frag by
# shaders/make_draw_spirv.sh. Built with the Platform-Graphics Integration
# (TERREATE_BUILD_EXAMPLES); not installed. The page includes these files, so it cannot drift
# from code that is built and run here.
foreach(_shape IN ITEMS triangle quad)
  add_executable(terreate_example_draw_${_shape} ${_shape}.cpp draw_spirv.hpp)
  target_link_libraries(terreate_example_draw_${_shape} PRIVATE
    Terreate::IntegrationPlatformGraphics)
  target_include_directories(terreate_example_draw_${_shape} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}")
  terreate_configure_target(terreate_example_draw_${_shape})

  # 60 frames; SKIP, never PASS, without a window system. The run must have the validation layer
  # (validation=on) and print no validation message.
  add_test(NAME example.draw_${_shape} COMMAND terreate_example_draw_${_shape} --frames 60)
  set_tests_properties(example.draw_${_shape} PROPERTIES
    PASS_REGULAR_EXPRESSION "example\\.draw_${_shape}: frames=PASS presented=60 validation=on"
    SKIP_REGULAR_EXPRESSION "example\\.draw_${_shape}: frames=SKIP"
    FAIL_REGULAR_EXPRESSION "example\\.draw_${_shape}: (error|validation):"
    TIMEOUT 60)
endforeach()

# The GLSL against the SHA-256 recorded in draw_spirv.hpp (no shader compiler needed).
add_test(NAME example.draw_shader_drift
  COMMAND ${CMAKE_COMMAND} -DTERREATE_DRAW_EXAMPLE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/shaders/check_draw_spirv.cmake)
set_tests_properties(example.draw_shader_drift PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.draw_shader_drift: draw_shader_drift=PASS")
