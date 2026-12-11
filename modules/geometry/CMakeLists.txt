if(NOT TARGET terreate_core)
  message(FATAL_ERROR
    "Terreate Geometry requires Terreate Core; refusing to create an "
    "upward or implicit component dependency")
endif()

# Geometry is CPU-only: it has no native dependency (no Vulkan, no GLFW) and links neither Asset,
# Graphics nor Platform, so a consumer of Geometry alone receives nothing but Core (#326, #327).
add_library(terreate_geometry STATIC
  src/bounds.cpp
  src/cull.cpp
  src/frustum.cpp
  src/geometry_error.cpp
  src/matrix_ops.cpp
  src/pick.cpp
  src/ray.cpp
  src/ray_mesh.cpp
  src/shapes.cpp
  src/vector.cpp
  include/terreate/geometry/bounds.hpp
  include/terreate/geometry/cull.hpp
  include/terreate/geometry/frustum.hpp
  include/terreate/geometry/geometry_error.hpp
  include/terreate/geometry/intersection.hpp
  include/terreate/geometry/matrix.hpp
  include/terreate/geometry/matrix_ops.hpp
  include/terreate/geometry/pick.hpp
  include/terreate/geometry/ray.hpp
  include/terreate/geometry/shapes.hpp
  include/terreate/geometry/vector.hpp)
target_include_directories(terreate_geometry
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(terreate_geometry PUBLIC Terreate::Core)
# The geometry results are specified to be reproducible: the compiler must not fuse a * b + c into
# an FMA (GCC contracts by default outside ISO C modes where the target has FMA, for example
# AArch64). -ffast-math is never used. Same mechanism as Asset.
target_compile_options(terreate_geometry PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_geometry)

set_target_properties(terreate_geometry PROPERTIES
  EXPORT_NAME Geometry)
add_library(Terreate::Geometry ALIAS terreate_geometry)

install(TARGETS terreate_geometry
  EXPORT TerreateGeometryTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
