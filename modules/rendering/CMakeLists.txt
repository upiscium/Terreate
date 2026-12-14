if(NOT TARGET terreate_core)
  message(FATAL_ERROR
    "Terreate Rendering requires Terreate Core; refusing to create an "
    "upward or implicit component dependency")
endif()
if(NOT TARGET terreate_geometry)
  message(FATAL_ERROR
    "Terreate Rendering requires Terreate Geometry; refusing to create an "
    "upward or implicit component dependency")
endif()

# Rendering is CPU-only in this part: it has no native dependency (no Vulkan, no GLFW) and links
# neither Asset, Graphics nor Platform, so a consumer of Rendering alone receives Geometry and
# Core and nothing else (#286). The Asset bridge is a later, separate Integration.
add_library(terreate_rendering STATIC
  src/rendering_error.cpp
  src/light.cpp
  src/material.cpp
  src/transform.cpp
  src/view.cpp
  src/depth_sort.cpp
  include/terreate/rendering/depth_sort.hpp
  include/terreate/rendering/light.hpp
  include/terreate/rendering/material.hpp
  include/terreate/rendering/rendering_error.hpp
  include/terreate/rendering/transform.hpp
  include/terreate/rendering/view.hpp)
target_include_directories(terreate_rendering
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(terreate_rendering PUBLIC Terreate::Geometry Terreate::Core)
# The results are specified to be reproducible (same mechanism as Geometry and Asset): the
# compiler must not fuse a * b + c into an FMA. -ffast-math is never used.
target_compile_options(terreate_rendering PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_rendering)

set_target_properties(terreate_rendering PROPERTIES
  EXPORT_NAME Rendering)
add_library(Terreate::Rendering ALIAS terreate_rendering)

install(TARGETS terreate_rendering
  EXPORT TerreateRenderingTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
