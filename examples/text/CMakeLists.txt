# Text drawn with the baseline glyph renderer (#344): hand-built glyph atlases (a distance field
# and a coverage raster) drawn at several sizes in a window, with a line rebuilt every frame
# through a TransientBufferPool. Built with the Platform-Graphics Integration
# (TERREATE_BUILD_EXAMPLES) and the Asset-Graphics Integration (the glyph renderer); not
# installed. The scene (text_content.hpp, text_scene.hpp) is also drawn offscreen by the CTest
# example.text_scene (tests/test_example_text_scene.cpp).
add_executable(terreate_example_text main.cpp text_content.hpp text_scene.hpp text_font.hpp
  text_shaped.hpp text_bidi.hpp)
target_link_libraries(terreate_example_text PRIVATE
  Terreate::IntegrationPlatformGraphics Terreate::IntegrationAssetGraphics)
target_include_directories(terreate_example_text PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# `--font <file>` and text_font.hpp need the optional FreeType Adapter; without it the example
# is the hand-built shapes only.
if(TERREATE_BUILD_ADAPTER_ASSET_FREETYPE)
  target_link_libraries(terreate_example_text PRIVATE Terreate::AdapterAssetFreetype)
  target_compile_definitions(terreate_example_text PRIVATE TERREATE_EXAMPLE_TEXT_FREETYPE=1)
  # `--bidi` and text_bidi.hpp (#560) add the HarfBuzz Adapter (shaping) and the ICU Adapter (the
  # bidi levels and the line break opportunities) to the FreeType one (the glyph bitmaps).
  if(TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ AND TERREATE_BUILD_ADAPTER_ASSET_ICU)
    target_link_libraries(terreate_example_text PRIVATE
      Terreate::AdapterAssetHarfbuzz Terreate::AdapterAssetIcu)
    target_compile_definitions(terreate_example_text PRIVATE TERREATE_EXAMPLE_TEXT_BIDI=1)
  endif()
endif()
terreate_configure_target(terreate_example_text)

# The scripted run, with the same conventions as example.triangle: 90 frames, a resize at frame
# 30 that must happen, the validation layer required present and silent; SKIP, never PASS,
# without a window system or when the window system does not resize the window.
add_test(NAME example.text
  COMMAND terreate_example_text --frames 90 --resize-at 30 --require-validation --require-resize)
set_tests_properties(example.text PROPERTIES
  PASS_REGULAR_EXPRESSION "example\\.text: frames=PASS"
  SKIP_REGULAR_EXPRESSION "example\\.text: (frames|resize)=SKIP"
  FAIL_REGULAR_EXPRESSION "example\\.text: error"
  TIMEOUT 60)
