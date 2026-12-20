# The Platform-Ui Integration (#300): optional glue that converts raw Platform events (window
# coordinates, GLFW key and button numbers) into Ui input events (physical pixels, Ui's own key
# vocabulary), through the public APIs only. Platform and Ui stay independent of each other;
# neither depends on this target. It reads the event structs of Platform and never calls GLFW or
# creates a window.
if(NOT TARGET terreate_platform OR NOT TARGET terreate_ui)
  message(FATAL_ERROR
    "Terreate IntegrationPlatformUi requires both Platform and Ui; "
    "refusing to create an implicit component dependency")
endif()

add_library(terreate_integration_platform_ui STATIC
  src/convert.cpp
  src/platform_ui_error.cpp
  include/terreate/integration/platform_ui/convert.hpp
  include/terreate/integration/platform_ui/platform_ui_error.hpp)
target_include_directories(terreate_integration_platform_ui
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Exactly Platform and Ui (Core comes through them), as correct usage requirements for this static
# archive's own references.
target_link_libraries(terreate_integration_platform_ui PUBLIC
  Terreate::Platform Terreate::Ui)
# The coordinate conversion is specified to be reproducible: no FMA (same mechanism as Ui).
target_compile_options(terreate_integration_platform_ui PRIVATE
  "$<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-ffp-contract=off>")
terreate_configure_target(terreate_integration_platform_ui)

set_target_properties(terreate_integration_platform_ui PROPERTIES
  EXPORT_NAME IntegrationPlatformUi)
add_library(Terreate::IntegrationPlatformUi ALIAS terreate_integration_platform_ui)

install(TARGETS terreate_integration_platform_ui
  EXPORT TerreateIntegrationPlatformUiTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
