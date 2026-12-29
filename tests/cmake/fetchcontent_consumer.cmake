cmake_minimum_required(VERSION 3.28)

# A consumer that adds Terreate with FetchContent, the way Getting Started shows (way B): the
# declaration names the repository, and FETCHCONTENT_SOURCE_DIR_TERREATE points it at this source
# tree, so the test needs no network and sees uncommitted changes. It checks that Terreate as a
# subproject builds no tests and no examples, that the Terreate::<Component> targets link, and that
# the getting-started program built against them runs.

foreach(_terreate_required IN ITEMS TERREATE_SOURCE_DIR TERREATE_FETCHCONTENT_BINARY_ROOT)
  if(NOT DEFINED ${_terreate_required} OR "${${_terreate_required}}" STREQUAL "")
    message(FATAL_ERROR "${_terreate_required} is required")
  endif()
endforeach()

# The Vulkan-Hpp directory of the build under test (a cache variable outside Nix); the subproject
# reads the environment variable.
if(DEFINED TERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR AND
   NOT "${TERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR}" STREQUAL "")
  set(ENV{VULKAN_HEADERS_INCLUDE} "${TERREATE_TEST_VULKAN_HEADERS_INCLUDE_DIR}")
endif()

get_filename_component(_terreate_source_dir "${TERREATE_SOURCE_DIR}" ABSOLUTE)
get_filename_component(_root "${TERREATE_FETCHCONTENT_BINARY_ROOT}" ABSOLUTE)
set(_consumer "${_root}/consumer")
set(_build "${_root}/consumer-build")
file(REMOVE_RECURSE "${_consumer}" "${_build}")
file(MAKE_DIRECTORY "${_consumer}")
file(COPY "${_terreate_source_dir}/examples/getting_started/main.cpp" DESTINATION "${_consumer}")
file(WRITE "${_consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.28)
project(TerreateFetchContentConsumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(FetchContent)
FetchContent_Declare(terreate
  GIT_REPOSITORY https://github.com/upiscium/Terreate.git
  GIT_TAG        main
  EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(terreate)

if(TERREATE_BUILD_TESTS OR TERREATE_BUILD_EXAMPLES)
  message(FATAL_ERROR "a subproject Terreate turned its tests or examples on")
endif()
foreach(_target IN ITEMS terreate_app terreate_tests terreate_example_getting_started)
  if(TARGET ${_target})
    message(FATAL_ERROR "a subproject Terreate defined the test or example target ${_target}")
  endif()
endforeach()

# Getting Started (way B) links Graphics only; Platform is linked as well so that both components are
# checked as subproject targets (the getting-started program does not call Platform).
add_executable(fetchcontent_consumer main.cpp)
target_link_libraries(fetchcontent_consumer PRIVATE Terreate::Graphics Terreate::Platform)
]=])

set(_configure_command
  "${CMAKE_COMMAND}" -S "${_consumer}" -B "${_build}"
  "-DFETCHCONTENT_SOURCE_DIR_TERREATE:PATH=${_terreate_source_dir}")
if(DEFINED TERREATE_CMAKE_GENERATOR AND NOT "${TERREATE_CMAKE_GENERATOR}" STREQUAL "")
  list(APPEND _configure_command -G "${TERREATE_CMAKE_GENERATOR}")
endif()
if(DEFINED TERREATE_CXX_COMPILER AND NOT "${TERREATE_CXX_COMPILER}" STREQUAL "")
  list(APPEND _configure_command "-DCMAKE_CXX_COMPILER=${TERREATE_CXX_COMPILER}")
endif()
execute_process(
  COMMAND ${_configure_command}
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
  message(FATAL_ERROR "fetchcontent consumer configuration failed\n${_output}\n${_error}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${_build}"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
  message(FATAL_ERROR "fetchcontent consumer build failed\n${_output}\n${_error}")
endif()
message(STATUS "cmake.fetchcontent_consumer: subproject=PASS")

execute_process(
  COMMAND "${_build}/fetchcontent_consumer"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _error)
if(NOT _result EQUAL 0 OR NOT _output MATCHES "example\\.getting_started: bootstrap=PASS")
  message(FATAL_ERROR
    "fetchcontent consumer run failed (exit ${_result})\n${_output}\n${_error}")
endif()
message(STATUS "cmake.fetchcontent_consumer: subproject=PASS bootstrap=PASS")
