if(NOT TARGET terreate_core)
  message(FATAL_ERROR
    "Terreate Graphics requires Terreate Core; refusing to create an "
    "upward or implicit component dependency")
endif()

find_package(Vulkan REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
if(NOT TARGET GPUOpen::VulkanMemoryAllocator)
  message(FATAL_ERROR "Terreate Graphics requires GPUOpen::VulkanMemoryAllocator")
endif()
if(NOT TARGET Vulkan::Vulkan)
  message(FATAL_ERROR
    "Terreate Graphics requires Vulkan::Vulkan from a Vulkan >= 1.3 package")
endif()

if(DEFINED Vulkan_VERSION AND NOT "${Vulkan_VERSION}" STREQUAL "" AND
   NOT "${Vulkan_VERSION}" MATCHES "-NOTFOUND$" AND
   "${Vulkan_VERSION}" VERSION_LESS "${TERREATE_MINIMUM_VULKAN_API_VERSION}")
  message(FATAL_ERROR
    "Terreate Graphics requires Vulkan >= "
    "${TERREATE_MINIMUM_VULKAN_API_VERSION}; found Vulkan ${Vulkan_VERSION}")
endif()

# A Vulkan package may split the loader and header targets.  Walk the complete
# usage closure of Vulkan::Vulkan so a source build rejects a loader/basic-only
# package during configure, before an instance.cpp translation unit is built.
set(_terreate_vulkan_include_dirs)
set(_terreate_vulkan_usage_targets Vulkan::Vulkan)
set(_terreate_vulkan_usage_seen)
while(_terreate_vulkan_usage_targets)
  list(POP_FRONT _terreate_vulkan_usage_targets
    _terreate_vulkan_usage_target)
  if(NOT TARGET "${_terreate_vulkan_usage_target}" OR
     "${_terreate_vulkan_usage_target}" IN_LIST _terreate_vulkan_usage_seen)
    continue()
  endif()
  list(APPEND _terreate_vulkan_usage_seen "${_terreate_vulkan_usage_target}")

  foreach(_terreate_vulkan_include_property IN ITEMS
      INTERFACE_INCLUDE_DIRECTORIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
    get_target_property(_terreate_target_include_dirs
      "${_terreate_vulkan_usage_target}"
      ${_terreate_vulkan_include_property})
    if(_terreate_target_include_dirs AND
       NOT "${_terreate_target_include_dirs}" MATCHES "-NOTFOUND$")
      foreach(_terreate_target_include_dir IN LISTS _terreate_target_include_dirs)
        set(_terreate_stripped_include_dir
          "${_terreate_target_include_dir}")
        string(REGEX REPLACE
          "^\\$<BUILD_INTERFACE:(.*)>$" "\\1"
          _terreate_stripped_include_dir "${_terreate_stripped_include_dir}")
        string(REGEX REPLACE
          "^\\$<INSTALL_INTERFACE:(.*)>$" "\\1"
          _terreate_stripped_include_dir "${_terreate_stripped_include_dir}")
        string(GENEX_STRIP "${_terreate_stripped_include_dir}"
          _terreate_stripped_include_dir)
        if(NOT "${_terreate_stripped_include_dir}" STREQUAL "")
          list(APPEND _terreate_vulkan_include_dirs
            "${_terreate_stripped_include_dir}")
        endif()
      endforeach()
    endif()
  endforeach()

  get_target_property(_terreate_vulkan_linked_targets
    "${_terreate_vulkan_usage_target}" INTERFACE_LINK_LIBRARIES)
  if(_terreate_vulkan_linked_targets AND
     NOT "${_terreate_vulkan_linked_targets}" MATCHES "-NOTFOUND$")
    foreach(_terreate_vulkan_linked_target IN LISTS
        _terreate_vulkan_linked_targets)
      set(_terreate_stripped_linked_target
        "${_terreate_vulkan_linked_target}")
      string(REGEX REPLACE
        "^\\$<LINK_ONLY:([^>]+)>$" "\\1"
        _terreate_stripped_linked_target "${_terreate_stripped_linked_target}")
      string(GENEX_STRIP "${_terreate_stripped_linked_target}"
        _terreate_stripped_linked_target)
      if(TARGET "${_terreate_stripped_linked_target}")
        list(APPEND _terreate_vulkan_usage_targets
          "${_terreate_stripped_linked_target}")
      endif()
    endforeach()
  endif()
endwhile()
list(REMOVE_DUPLICATES _terreate_vulkan_include_dirs)

set(_terreate_vulkan_explicit_include_dir)
if(DEFINED PROJECT_VULKAN_HPP_INCLUDE_DIR AND
   NOT "${PROJECT_VULKAN_HPP_INCLUDE_DIR}" STREQUAL "")
  set(_terreate_vulkan_explicit_include_dir
    "${PROJECT_VULKAN_HPP_INCLUDE_DIR}")
elseif(DEFINED ENV{VULKAN_HEADERS_INCLUDE} AND
       NOT "$ENV{VULKAN_HEADERS_INCLUDE}" STREQUAL "")
  set(_terreate_vulkan_explicit_include_dir
    "$ENV{VULKAN_HEADERS_INCLUDE}")
endif()

# Validate the effective source-consumer order rather than selecting the first
# directory that looks complete in isolation.  A partial directory earlier in
# Vulkan::Vulkan's usage closure must shadow the later Headers directory and
# therefore fail this compile probe.
set(_terreate_vulkan_probe_include_dirs
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../core/include")
if(NOT "${_terreate_vulkan_explicit_include_dir}" STREQUAL "")
  list(APPEND _terreate_vulkan_probe_include_dirs
    "${_terreate_vulkan_explicit_include_dir}")
elseif(DEFINED Vulkan_LIBRARY AND NOT "${Vulkan_LIBRARY}" STREQUAL "" AND
       DEFINED Vulkan_INCLUDE_DIR AND NOT "${Vulkan_INCLUDE_DIR}" STREQUAL "")
  # FindVulkan may expose its headers as a variable while relying on the
  # compiler's implicit include path instead of publishing them on the target.
  # The source target receives this same direct include path below, so it must
  # be probed before Vulkan::Vulkan's transitive closure.
  list(APPEND _terreate_vulkan_probe_include_dirs "${Vulkan_INCLUDE_DIR}")
  set(_terreate_vulkan_hpp_include_dir "${Vulkan_INCLUDE_DIR}")
endif()
list(APPEND _terreate_vulkan_probe_include_dirs
  ${_terreate_vulkan_include_dirs})
list(REMOVE_DUPLICATES _terreate_vulkan_probe_include_dirs)

terreate_probe_vulkan_headers("${_terreate_vulkan_probe_include_dirs}"
  _terreate_vulkan_headers_available)
if(NOT _terreate_vulkan_headers_available)
  message(FATAL_ERROR
    "Terreate Graphics requires Vulkan >= "
    "${TERREATE_MINIMUM_VULKAN_API_VERSION} with a compileable "
    "vulkan/vulkan_core.h, vulkan/vulkan.hpp, and "
    "vulkan/vulkan_raii.hpp usage closure through the effective "
    "Vulkan::Vulkan include order; refusing a loader/basic-only, "
    "partial, or decoy package before compile")
endif()

if(NOT "${_terreate_vulkan_explicit_include_dir}" STREQUAL "")
  set(_terreate_vulkan_hpp_include_dir
    "${_terreate_vulkan_explicit_include_dir}")
endif()

# VMA implementation is one dedicated object, compiled from allocator.cpp
# with a private macro. This preserves a testable external VMA call boundary
# and prevents two definitions of any vma* symbol in the public STATIC archive.
add_library(terreate_graphics_vma_impl OBJECT src/allocator.cpp)
target_compile_definitions(terreate_graphics_vma_impl PRIVATE
  TERREATE_GRAPHICS_VMA_IMPLEMENTATION_ONLY=1)
target_link_libraries(terreate_graphics_vma_impl PRIVATE
  GPUOpen::VulkanMemoryAllocator Vulkan::Vulkan)
terreate_configure_target(terreate_graphics_vma_impl)

# Graphics is intentionally independent of Platform.  Vulkan is the first
# Graphics-owned native dependency; Window/GLFW remain outside this component, while Surface
# ownership and presentation-support queries (loaded at run time, no extra link
# dependency) belong to Graphics; explicit VMA Allocator, Buffer, Image, ImageView and
# Sampler ownership belong to Graphics. The Graphics API below owns
# logical devices; physical devices remain borrowed from their parent Instance
# and queues remain borrowed from Device.
add_library(terreate_graphics STATIC
  $<TARGET_OBJECTS:terreate_graphics_vma_impl>
  src/allocator.cpp
  src/buffer.cpp
  include/terreate/graphics/buffer.hpp
  src/command_pool.cpp
  include/terreate/graphics/command_pool.hpp
  src/command_buffer.cpp
  include/terreate/graphics/command_buffer.hpp
  src/transfer_commands.cpp
  include/terreate/graphics/transfer_commands.hpp
  src/upload_batch.cpp
  include/terreate/graphics/upload_batch.hpp
  src/readback_batch.cpp
  include/terreate/graphics/readback_batch.hpp
  src/spirv_binary.cpp
  include/terreate/graphics/spirv_binary.hpp
  src/shader_module.cpp
  include/terreate/graphics/shader_module.hpp
  src/shader_compiler.cpp
  include/terreate/graphics/shader_compiler.hpp
  src/shader_reflection.cpp
  include/terreate/graphics/shader_reflection.hpp
  src/reflection_conversion.cpp
  include/terreate/graphics/reflection_conversion.hpp
  src/descriptor_set_layout.cpp
  include/terreate/graphics/descriptor_set_layout.hpp
  src/descriptor_pool.cpp
  include/terreate/graphics/descriptor_pool.hpp
  include/terreate/graphics/descriptor_set.hpp
  src/descriptor_write.cpp
  include/terreate/graphics/descriptor_write.hpp
  src/specialization.cpp
  include/terreate/graphics/specialization.hpp
  src/pipeline_layout.cpp
  include/terreate/graphics/pipeline_layout.hpp
  src/compute_pipeline.cpp
  include/terreate/graphics/compute_pipeline.hpp
  src/pipeline_cache.cpp
  include/terreate/graphics/pipeline_cache.hpp
  src/graphics_pipeline.cpp
  include/terreate/graphics/graphics_pipeline.hpp
  src/pipeline_commands.cpp
  include/terreate/graphics/pipeline_commands.hpp
  src/rendering_commands.cpp
  include/terreate/graphics/rendering_commands.hpp
  src/submission.cpp
  include/terreate/graphics/submission.hpp
  src/retirement.cpp
  include/terreate/graphics/retirement.hpp
  src/transient_allocator.cpp
  include/terreate/graphics/transient_allocator.hpp
  src/image.cpp
  include/terreate/graphics/image.hpp
  src/image_view.cpp
  include/terreate/graphics/image_view.hpp
  src/sampler.cpp
  include/terreate/graphics/sampler.hpp
  src/debug_utils.cpp
  include/terreate/graphics/debug_utils.hpp
  src/surface.cpp
  include/terreate/graphics/surface.hpp
  src/presentation.cpp
  include/terreate/graphics/presentation.hpp
  src/swapchain.cpp
  include/terreate/graphics/swapchain.hpp
  src/swapchain_frame.cpp
  include/terreate/graphics/swapchain_frame.hpp
  src/swapchain_retirement.cpp
  include/terreate/graphics/swapchain_retirement.hpp
  src/synchronization.cpp
  include/terreate/graphics/synchronization.hpp
  src/barriers.cpp
  include/terreate/graphics/barriers.hpp
  src/vertex_layout.cpp
  include/terreate/graphics/vertex_layout.hpp
  include/terreate/graphics/mesh_draw_info.hpp
  src/format_properties.cpp
  include/terreate/graphics/format_properties.hpp
  src/query_pool.cpp
  include/terreate/graphics/query_pool.hpp
  src/memory_statistics.cpp
  include/terreate/graphics/memory_statistics.hpp
  include/terreate/graphics/measurement.hpp
  src/graphics.cpp
  src/graphics_diagnostics.cpp
  src/device.cpp
  src/instance.cpp
  src/physical_device.cpp)
target_include_directories(terreate_graphics
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(terreate_graphics
  PUBLIC
    Terreate::Core
    Vulkan::Vulkan
    GPUOpen::VulkanMemoryAllocator)

terreate_configure_target(terreate_graphics)

set_target_properties(terreate_graphics PROPERTIES
  EXPORT_NAME Graphics)
add_library(Terreate::Graphics ALIAS terreate_graphics)

install(TARGETS terreate_graphics
  EXPORT TerreateGraphicsTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

# Builds must compile against the explicitly pinned Vulkan-Hpp include directory
# established by the root project (or its dev-shell environment when Graphics is
# added as a source subdirectory).  Publish that path only to source consumers:
# BUILD_INTERFACE keeps the development-only path out of installed exports,
# while the public Vulkan target remains the installed consumer dependency.
if(NOT "${_terreate_vulkan_hpp_include_dir}" STREQUAL "")
  target_include_directories(terreate_graphics SYSTEM PUBLIC
    "$<BUILD_INTERFACE:${_terreate_vulkan_hpp_include_dir}>")
endif()

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING PATTERN "*.hpp")
