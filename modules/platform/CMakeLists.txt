if(NOT TARGET terreate_core)
  message(FATAL_ERROR
    "Terreate Platform requires Terreate Core; refusing to create an "
    "upward or implicit component dependency")
endif()

# GLFW is Platform's only native dependency. Graphics and Core never search
# for it, so consumers that do not request Platform need no GLFW (#285).
# 3.4 is the first release with the null backend and glfwGetPlatform.
find_package(glfw3 3.4 CONFIG REQUIRED)
if(NOT TARGET glfw)
  message(FATAL_ERROR "Terreate Platform requires the glfw target from glfw3 3.4")
endif()

add_library(terreate_platform STATIC
  src/runtime.cpp
  src/runtime_impl.hpp
  include/terreate/platform/runtime.hpp
  include/terreate/platform/events.hpp
  src/window.cpp
  include/terreate/platform/window.hpp)
target_include_directories(terreate_platform
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
# Public because the static archive's references to GLFW resolve in the
# consumer's link; the public headers themselves never include GLFW.
target_link_libraries(terreate_platform PUBLIC Terreate::Core glfw)

# Wayland IME committed text (zwp_text_input_v3): GLFW 3.4's Wayland backend has no
# text-input protocol, so Platform speaks it itself (src/wayland_text_input.cpp).
# libwayland-client is loaded with dlopen at run time, like GLFW does, and is never
# linked: only its headers, wayland-scanner and the wayland-protocols XML are needed
# to build, and consumers of the installed package need nothing but the dl library.
#   AUTO (default): on for Linux when all three are found, otherwise off (STATUS)
#   ON            : a missing piece is a configure error, never a silent correction
#   OFF           : none of it is compiled (committed text then only comes from xkb)
set(TERREATE_PLATFORM_WAYLAND_TEXT_INPUT "AUTO" CACHE STRING
  "Wayland IME committed text for Platform (AUTO, ON or OFF)")
set_property(CACHE TERREATE_PLATFORM_WAYLAND_TEXT_INPUT PROPERTY STRINGS AUTO ON OFF)
set(_terreate_wayland_text_input OFF)
if(TERREATE_PLATFORM_WAYLAND_TEXT_INPUT STREQUAL "AUTO" OR
   TERREATE_PLATFORM_WAYLAND_TEXT_INPUT STREQUAL "ON")
  set(_terreate_wayland_missing "")
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND _terreate_wayland_missing "a Linux target")
  else()
    # pkg-config is asked directly (not pkg_check_modules): that also queries the static
    # link line, which needs libffi's .pc and would only print noise here.
    find_package(PkgConfig QUIET)
    set(_terreate_wayland_xml "")
    set(_terreate_wayland_client_include_dirs "")
    if(PKG_CONFIG_FOUND)
      execute_process(
        COMMAND "${PKG_CONFIG_EXECUTABLE}" --variable=pkgdatadir wayland-protocols
        OUTPUT_VARIABLE _terreate_wayland_protocols_dir
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _terreate_wayland_rc)
      if(_terreate_wayland_rc EQUAL 0 AND EXISTS
         "${_terreate_wayland_protocols_dir}/unstable/text-input/text-input-unstable-v3.xml")
        set(_terreate_wayland_xml
          "${_terreate_wayland_protocols_dir}/unstable/text-input/text-input-unstable-v3.xml")
      endif()
      execute_process(
        COMMAND "${PKG_CONFIG_EXECUTABLE}" --cflags-only-I wayland-client
        OUTPUT_VARIABLE _terreate_wayland_cflags
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _terreate_wayland_rc)
      if(_terreate_wayland_rc EQUAL 0)
        string(REGEX REPLACE "(^| )-I" "\\1" _terreate_wayland_cflags "${_terreate_wayland_cflags}")
        separate_arguments(_terreate_wayland_client_include_dirs NATIVE_COMMAND
          "${_terreate_wayland_cflags}")
        # No -I means the headers are on the compiler's default path.
        if(NOT _terreate_wayland_client_include_dirs)
          find_path(_terreate_wayland_client_default_dir wayland-client-core.h NO_CACHE)
          set(_terreate_wayland_client_include_dirs "${_terreate_wayland_client_default_dir}")
        endif()
      endif()
    endif()
    find_program(TERREATE_WAYLAND_SCANNER wayland-scanner)
    if(NOT _terreate_wayland_xml)
      list(APPEND _terreate_wayland_missing
        "wayland-protocols (unstable/text-input/text-input-unstable-v3.xml, found through pkg-config)")
    endif()
    if(NOT _terreate_wayland_client_include_dirs)
      list(APPEND _terreate_wayland_missing "the wayland-client headers (pkg-config wayland-client)")
    endif()
    if(NOT TERREATE_WAYLAND_SCANNER)
      list(APPEND _terreate_wayland_missing "wayland-scanner")
    endif()
  endif()
  if(_terreate_wayland_missing)
    list(JOIN _terreate_wayland_missing ", " _terreate_wayland_missing_text)
    if(TERREATE_PLATFORM_WAYLAND_TEXT_INPUT STREQUAL "ON")
      message(FATAL_ERROR
        "TERREATE_PLATFORM_WAYLAND_TEXT_INPUT=ON needs: ${_terreate_wayland_missing_text}")
    endif()
    message(STATUS
      "Terreate Platform: Wayland IME committed text is off; not found: ${_terreate_wayland_missing_text}")
  else()
    set(_terreate_wayland_text_input ON)
  endif()
elseif(NOT TERREATE_PLATFORM_WAYLAND_TEXT_INPUT STREQUAL "OFF")
  message(FATAL_ERROR
    "TERREATE_PLATFORM_WAYLAND_TEXT_INPUT must be AUTO, ON or OFF; got "
    "'${TERREATE_PLATFORM_WAYLAND_TEXT_INPUT}'")
endif()

if(_terreate_wayland_text_input)
  enable_language(C) # the generated protocol code is C
  # Outside modules/: the generated header is not ours to lint (.clang-tidy HeaderFilterRegex).
  set(_terreate_wayland_gen "${PROJECT_BINARY_DIR}/generated/wayland_text_input")
  set(_terreate_wayland_header
    "${_terreate_wayland_gen}/text-input-unstable-v3-client-protocol.h")
  set(_terreate_wayland_code "${_terreate_wayland_gen}/text-input-unstable-v3-protocol.c")
  # Generated at configure time, not build time: clang-tidy (`just project::lint`, the CI lint
  # jobs) runs after configure without a build and must find the header.
  file(MAKE_DIRECTORY "${_terreate_wayland_gen}")
  foreach(_terreate_wayland_mode client-header private-code)
    if(_terreate_wayland_mode STREQUAL "client-header")
      set(_terreate_wayland_out "${_terreate_wayland_header}")
    else()
      set(_terreate_wayland_out "${_terreate_wayland_code}")
    endif()
    execute_process(
      COMMAND "${TERREATE_WAYLAND_SCANNER}" ${_terreate_wayland_mode}
        "${_terreate_wayland_xml}" "${_terreate_wayland_out}"
      RESULT_VARIABLE _terreate_wayland_rc ERROR_VARIABLE _terreate_wayland_err)
    if(NOT _terreate_wayland_rc EQUAL 0)
      message(FATAL_ERROR
        "wayland-scanner ${_terreate_wayland_mode} failed: ${_terreate_wayland_err}")
    endif()
  endforeach()
  # Re-run the configure step (and so the generation) when the protocol XML changes.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_terreate_wayland_xml}")
  target_sources(terreate_platform PRIVATE
    src/wayland_text_input.cpp
    src/wayland_text_input.hpp
    "${_terreate_wayland_code}")
  target_include_directories(terreate_platform SYSTEM PRIVATE
    ${_terreate_wayland_client_include_dirs})
  target_include_directories(terreate_platform PRIVATE "${_terreate_wayland_gen}")
  target_compile_definitions(terreate_platform PRIVATE TERREATE_PLATFORM_WAYLAND_TEXT_INPUT=1)
  # Symbol isolation: the generated code and this component's glue use the
  # protocol interfaces under terreate_ names, hidden, so they cannot clash with a
  # statically linked GLFW or anything else that defines wl_seat_interface etc.
  # The two core interfaces are defined by wayland_text_input.cpp itself.
  set_source_files_properties(
    src/wayland_text_input.cpp "${_terreate_wayland_code}"
    PROPERTIES
      COMPILE_DEFINITIONS
        "zwp_text_input_v3_interface=terreate_zwp_text_input_v3_interface;zwp_text_input_manager_v3_interface=terreate_zwp_text_input_manager_v3_interface;wl_seat_interface=terreate_wl_seat_interface;wl_surface_interface=terreate_wl_surface_interface"
      COMPILE_OPTIONS "-fvisibility=hidden")
  # dlopen/dlsym; public because terreate_platform is a static archive.
  target_link_libraries(terreate_platform PUBLIC ${CMAKE_DL_LIBS})
endif()
terreate_configure_target(terreate_platform)

set_target_properties(terreate_platform PROPERTIES
  EXPORT_NAME Platform)
add_library(Terreate::Platform ALIAS terreate_platform)

install(TARGETS terreate_platform
  EXPORT TerreatePlatformTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
