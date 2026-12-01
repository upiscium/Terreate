# The SPIR-V reflection Adapter (#262): reads the entry points, descriptor bindings, push
# constants, specialization constants and vertex inputs a SPIR-V binary declares into Graphics'
# plain ShaderReflection values, on the CPU and without a Device. It is an Adapter in the
# architecture sense: it depends on its contract (Graphics' SpirvBinary and ShaderReflection) and
# its backends (SPIRV-Reflect to read the module, SPIRV-Tools to validate it first) only, and
# Graphics, Asset and every other component stay free of it and of both. Graphics itself needs no
# reflection: nothing there calls this Adapter.
if(NOT TARGET terreate_graphics)
  message(FATAL_ERROR
    "Terreate AdapterGraphicsSpirvReflect requires Graphics; refusing to create an "
    "implicit component dependency")
endif()
if("${_terreate_spirv_tools_target}" STREQUAL "")
  message(FATAL_ERROR
    "Terreate AdapterGraphicsSpirvReflect needs the SPIRV-Tools validator; the top-level project "
    "resolves it (TERREATE_SPIRV_TOOLS_DIR, SPIRV_TOOLS_DIR or find_package(SPIRV-Tools CONFIG))")
endif()
if("${_terreate_spirv_reflect_dir}" STREQUAL "")
  message(FATAL_ERROR
    "Terreate AdapterGraphicsSpirvReflect needs a SPIRV-Reflect source tree; the top-level project "
    "resolves it (TERREATE_SPIRV_REFLECT_DIR or SPIRV_REFLECT_DIR)")
endif()

# The backend: one C file of the SPIRV-Reflect source tree, compiled into this Adapter. It is
# third-party code outside this repository: an OBJECT library of its own, so that no project
# warning flag or analysis applies to it (its include directory is SYSTEM, and the file is not part
# of the repository's lint list), and so that the object can be added to the Adapter's archive
# without becoming an exported dependency of it (the installed package needs nothing from
# SPIRV-Reflect).
#  - NDEBUG and no SPIRV_REFLECT_ENABLE_ASSERTS: its assert()s are developer checks that a hostile
#    module could reach; a bad module must fail with an error, never abort.
#  - Position independent: the archive may be linked into a position independent executable.
add_library(terreate_spirv_reflect_backend OBJECT
  "${_terreate_spirv_reflect_dir}/spirv_reflect.c")
target_include_directories(terreate_spirv_reflect_backend SYSTEM PRIVATE
  "${_terreate_spirv_reflect_dir}")
target_compile_definitions(terreate_spirv_reflect_backend PRIVATE NDEBUG)
set_target_properties(terreate_spirv_reflect_backend PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_STANDARD 99
  C_STANDARD_REQUIRED ON)
target_compile_options(terreate_spirv_reflect_backend PRIVATE -w)

add_library(terreate_adapter_graphics_spirv_reflect STATIC
  src/reflect.cpp
  src/spirv_reflect_backend.hpp
  include/terreate/adapter/graphics_spirv_reflect/reflect.hpp
  $<TARGET_OBJECTS:terreate_spirv_reflect_backend>)
target_include_directories(terreate_adapter_graphics_spirv_reflect
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# The SPIRV-Reflect header is a SYSTEM include of this target only (not a usage requirement), so the
# third-party header produces no diagnostics of its own (nor for clang-tidy), and a consumer sees
# nothing of SPIRV-Reflect. SPIRV-Tools is a compiled library: it is linked PRIVATE (for a static
# library CMake exports that as a link-only requirement, so the installed package finds it again for
# this component only), and its include directories come from the imported target, which CMake treats
# as SYSTEM.
target_include_directories(terreate_adapter_graphics_spirv_reflect SYSTEM PRIVATE
  "${_terreate_spirv_reflect_dir}")
target_link_libraries(terreate_adapter_graphics_spirv_reflect
  PUBLIC Terreate::Graphics
  PRIVATE ${_terreate_spirv_tools_target})
terreate_configure_target(terreate_adapter_graphics_spirv_reflect)

set_target_properties(terreate_adapter_graphics_spirv_reflect PROPERTIES
  EXPORT_NAME AdapterGraphicsSpirvReflect)
add_library(Terreate::AdapterGraphicsSpirvReflect ALIAS terreate_adapter_graphics_spirv_reflect)

install(TARGETS terreate_adapter_graphics_spirv_reflect
  EXPORT TerreateAdapterGraphicsSpirvReflectTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
