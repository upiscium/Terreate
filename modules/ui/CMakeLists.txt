if(NOT TARGET terreate_core)
  message(FATAL_ERROR
    "Terreate Ui requires Terreate Core; refusing to create an "
    "upward or implicit component dependency")
endif()

# Ui is CPU-only: it has no native dependency (no Vulkan, no GLFW) and links neither Asset,
# Geometry, Graphics nor Platform, so a consumer of Ui alone receives nothing but Core (#299).
add_library(terreate_ui STATIC
  src/hit_test.cpp
  src/input.cpp
  src/interaction.cpp
  src/layout.cpp
  src/scroll.cpp
  src/node.cpp
  src/semantics.cpp
  src/snapshot.cpp
  src/ui_error.cpp
  include/terreate/ui/input.hpp
  include/terreate/ui/interaction.hpp
  include/terreate/ui/layout.hpp
  include/terreate/ui/node.hpp
  include/terreate/ui/semantics.hpp
  include/terreate/ui/types.hpp
  include/terreate/ui/ui_error.hpp)
target_include_directories(terreate_ui
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(terreate_ui PUBLIC Terreate::Core)
# The layout results are specified to be reproducible: the compiler must not fuse a * b + c into
# an FMA (GCC contracts by default outside ISO C modes where the target has FMA, for example
# AArch64). -ffast-math is never used. Same mechanism as Geometry.
target_compile_options(terreate_ui PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_ui)

set_target_properties(terreate_ui PROPERTIES
  EXPORT_NAME Ui)
add_library(Terreate::Ui ALIAS terreate_ui)

install(TARGETS terreate_ui
  EXPORT TerreateUiTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
