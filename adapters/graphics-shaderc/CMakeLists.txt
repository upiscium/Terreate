# The shaderc shader compiler Adapter (#521): the first real backend of Graphics' shader compiler
# contract (terreate/graphics/shader_compiler.hpp). It compiles GLSL and HLSL to SPIR-V on the calling
# thread, behind the contract's ShaderCompilerView. It is an Adapter in the architecture sense: it
# depends on its contract (Graphics, and Core through it) and its backend (shaderc) only, and
# Graphics, Asset and every other component stay free of it and of shaderc. Graphics itself ships no
# compiler: nothing there calls this Adapter.
if(NOT TARGET terreate_graphics)
  message(FATAL_ERROR
    "Terreate AdapterGraphicsShaderc requires Graphics; refusing to create an implicit component "
    "dependency")
endif()
if(NOT TARGET terreate_shaderc_backend)
  message(FATAL_ERROR
    "Terreate AdapterGraphicsShaderc needs shaderc; the top-level project resolves it "
    "(TERREATE_SHADERC_DIR, SHADERC_DIR or a standard install such as Debian's libshaderc-dev)")
endif()

add_library(terreate_adapter_graphics_shaderc STATIC
  src/compiler.cpp
  src/messages.cpp
  include/terreate/adapter/graphics_shaderc/compiler.hpp
  include/terreate/adapter/graphics_shaderc/messages.hpp)
target_include_directories(terreate_adapter_graphics_shaderc
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# shaderc is a private implementation detail: no public header includes a shaderc header. It is
# linked PRIVATE (for a static library CMake exports that as a link-only requirement, so the
# installed package defines the same imported target again for this component only) and its include
# directory comes from the imported target, which CMake treats as SYSTEM, so the third-party header
# produces no diagnostics of its own (nor for clang-tidy).
target_link_libraries(terreate_adapter_graphics_shaderc
  PUBLIC Terreate::Graphics
  PRIVATE terreate_shaderc_backend)
terreate_configure_target(terreate_adapter_graphics_shaderc)

set_target_properties(terreate_adapter_graphics_shaderc PROPERTIES
  EXPORT_NAME AdapterGraphicsShaderc)
add_library(Terreate::AdapterGraphicsShaderc ALIAS terreate_adapter_graphics_shaderc)

install(TARGETS terreate_adapter_graphics_shaderc
  EXPORT TerreateAdapterGraphicsShadercTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
