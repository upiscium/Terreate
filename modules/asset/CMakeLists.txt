if(NOT TARGET terreate_core)
  message(FATAL_ERROR
    "Terreate Asset requires Terreate Core; refusing to create an "
    "upward or implicit component dependency")
endif()

# Asset is CPU-only: it has no native dependency (no Vulkan, no GLFW) and
# links neither Graphics nor Platform, so a consumer of Asset alone receives
# nothing but Core (#345).
add_library(terreate_asset STATIC
  src/compressed_image.cpp
  src/ibl_data.cpp
  src/ibl_error.cpp
  src/ibl_sh.cpp
  src/ibl_specular.cpp
  src/image_data.cpp
  src/image_process.cpp
  src/image_convert.cpp
  src/ibl_brdf.cpp
  src/image_cube.cpp
  src/image_resize.cpp
  src/ktx2.cpp
  src/mip_chain.cpp
  src/mesh_data.cpp
  src/decode.cpp
  src/font.cpp
  src/glyph_atlas.cpp
  src/glyph_field.cpp
  src/glyph_outline.cpp
  src/glyph_pack.cpp
  src/model_data.cpp
  src/primitives.cpp
  src/resource_resolver.cpp
  src/text_break.cpp
  src/text_bidi.cpp
  src/text_itemize.cpp
  src/text_layout.cpp
  src/text_layout_core.cpp
  src/text_layout_core.hpp
  src/text_bidi_layout.cpp
  src/text_caret.cpp
  src/text_shape.cpp
  src/text_shape_pieces.hpp
  src/text_shaper.cpp
  include/terreate/asset/compressed_image.hpp
  include/terreate/asset/compressed_mesh.hpp
  include/terreate/asset/decode.hpp
  include/terreate/asset/font.hpp
  include/terreate/asset/glyph_atlas.hpp
  include/terreate/asset/glyph_field.hpp
  include/terreate/asset/glyph_outline.hpp
  include/terreate/asset/glyph_pack.hpp
  include/terreate/asset/ibl_data.hpp
  include/terreate/asset/ibl_error.hpp
  include/terreate/asset/ibl_sh.hpp
  include/terreate/asset/ibl_specular.hpp

  include/terreate/asset/ibl_brdf.hpp
  include/terreate/asset/image_convert.hpp
  include/terreate/asset/image_cube.hpp
  include/terreate/asset/image_data.hpp
  include/terreate/asset/image_process.hpp
  include/terreate/asset/image_resize.hpp
  include/terreate/asset/ktx2.hpp
  include/terreate/asset/mip_chain.hpp
  include/terreate/asset/mesh_data.hpp
  include/terreate/asset/model_data.hpp
  include/terreate/asset/primitives.hpp
  include/terreate/asset/resource_resolver.hpp
  include/terreate/asset/text_bidi.hpp
  include/terreate/asset/text_bidi_layout.hpp
  include/terreate/asset/text_caret.hpp
  include/terreate/asset/text_itemize.hpp
  include/terreate/asset/text_layout.hpp
  include/terreate/asset/text_shape.hpp
  include/terreate/asset/text_shaper.hpp)
target_include_directories(terreate_asset
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(terreate_asset PUBLIC Terreate::Core)
# CPU image processing (#324) is specified to be bit-reproducible: the compiler must not
# fuse a * b + c into an FMA (GCC contracts by default outside ISO C modes where the
# target has FMA, for example AArch64). -ffast-math is never used.
target_compile_options(terreate_asset PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_asset)

set_target_properties(terreate_asset PROPERTIES
  EXPORT_NAME Asset)
add_library(Terreate::Asset ALIAS terreate_asset)

install(TARGETS terreate_asset
  EXPORT TerreateAssetTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
