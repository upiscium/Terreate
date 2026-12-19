cmake_minimum_required(VERSION 3.28)

# Verifies the public/internal boundary and the dependency direction of docs/architecture/index.md
# by scanning the `#include` lines of the repository's sources and headers (#227). It needs no
# compiler. The rules live in tests/cmake/include_boundary_rules.cmake.
#
# Inputs:
#   TERREATE_SOURCE_DIR   the repository root
#   TERREATE_BOUNDARY_MODE  `scan` (default): scan the real tree.
#                           `selftest`: the negative controls. Run the scanner over small
#                           synthetic trees in TERREATE_BOUNDARY_WORK_DIR and require each
#                           violation to be reported, and a clean tree to pass.
#
# Rules (see the rules file for the data and the reasons):
#   dependency-direction  `#include <terreate/<component>/...>` of a component the including
#                         component is not allowed to depend on, or of an unknown component.
#   private-reach         an include with a `src/` path segment, a relative include that leaves
#                         the including component's directory, a bare name that resolves to a
#                         private header of another component, or a public header that includes a
#                         private header. Exceptions are explicit.
#   third-party           a third-party backend header included by a component that does not own
#                         it, or by a public header of a component that keeps it private.
#   table                 a component directory without a row in the table, or an exception that
#                         matches nothing.
#
# It checks `#include` lines textually: a line that starts with `#include` counts even inside a block
# comment or `#if 0` (it cannot be excluded). It does NOT check macros or computed includes,
# generated headers, transitive link dependencies or the
# installed surface (cmake.component_matrix and cmake.package_smoke check those), nor which
# components a test or example uses (they are consumers and may include any public header).

if(NOT DEFINED TERREATE_BOUNDARY_MODE OR "${TERREATE_BOUNDARY_MODE}" STREQUAL "")
  set(TERREATE_BOUNDARY_MODE scan)
endif()
if(NOT DEFINED TERREATE_SOURCE_DIR OR "${TERREATE_SOURCE_DIR}" STREQUAL "")
  message(FATAL_ERROR "include_boundary: TERREATE_SOURCE_DIR is required")
endif()
get_filename_component(_terreate_source_dir "${TERREATE_SOURCE_DIR}" ABSOLUTE)

include("${CMAKE_CURRENT_LIST_DIR}/include_boundary_rules.cmake")

set(_nl "\n")

# Reads every include directive of one file into <prefix>_SPECS / <prefix>_LINES / <prefix>_QUOTED
# (parallel lists; QUOTED is 1 for `"..."` and 0 for `<...>`).
function(_terreate_read_includes file prefix)
  file(READ "${file}" _content)
  set(_specs "")
  set(_lines "")
  set(_quoted "")
  set(_base 0)
  set(_regex "(^|${_nl})[ \t]*#[ \t]*include[ \t]*[<\"][^>\"${_nl}]+[>\"]")
  while(TRUE)
    string(REGEX MATCH "${_regex}" _match "${_content}")
    if("${_match}" STREQUAL "")
      break()
    endif()
    string(FIND "${_content}" "${_match}" _at)
    string(LENGTH "${_match}" _match_length)
    math(EXPR _end "${_at} + ${_match_length}")
    string(SUBSTRING "${_content}" 0 ${_end} _consumed)
    string(REGEX REPLACE "[^${_nl}]" "" _newlines "${_consumed}")
    string(LENGTH "${_newlines}" _newline_count)
    math(EXPR _line "${_base} + ${_newline_count} + 1")
    math(EXPR _base "${_base} + ${_newline_count}")
    string(SUBSTRING "${_content}" ${_end} -1 _content)
    string(REGEX REPLACE "^[^<\"]+" "" _spec "${_match}")
    string(SUBSTRING "${_spec}" 0 1 _open)
    string(LENGTH "${_spec}" _spec_length)
    math(EXPR _inner "${_spec_length} - 2")
    string(SUBSTRING "${_spec}" 1 ${_inner} _spec)
    if(_open STREQUAL "\"")
      list(APPEND _quoted 1)
    else()
      list(APPEND _quoted 0)
    endif()
    list(APPEND _specs "${_spec}")
    list(APPEND _lines "${_line}")
  endwhile()
  set(${prefix}_SPECS "${_specs}" PARENT_SCOPE)
  set(${prefix}_LINES "${_lines}" PARENT_SCOPE)
  set(${prefix}_QUOTED "${_quoted}" PARENT_SCOPE)
endfunction()

# The component id and kind of a root-relative path. Sets <prefix>_ID (a component id, or
# `@tests`, `@examples`, `@app`), <prefix>_DIR (the directory it owns) and <prefix>_PUBLIC.
function(_terreate_classify rel prefix)
  set(_id "")
  set(_dir "")
  if(rel MATCHES "^core/")
    set(_id core)
    set(_dir core)
  elseif(rel MATCHES "^modules/([^/]+)/")
    set(_id "${CMAKE_MATCH_1}")
    set(_dir "modules/${CMAKE_MATCH_1}")
  elseif(rel MATCHES "^adapters/([^/]+)/")
    string(REPLACE "-" "_" _name "${CMAKE_MATCH_1}")
    set(_id "adapter/${_name}")
    set(_dir "adapters/${CMAKE_MATCH_1}")
  elseif(rel MATCHES "^integrations/([^/]+)/")
    string(REPLACE "-" "_" _name "${CMAKE_MATCH_1}")
    set(_id "integration/${_name}")
    set(_dir "integrations/${CMAKE_MATCH_1}")
  elseif(rel MATCHES "^tests/")
    set(_id "@tests")
    set(_dir tests)
  elseif(rel MATCHES "^examples/")
    set(_id "@examples")
    set(_dir examples)
  elseif(rel MATCHES "^src/")
    set(_id "@app")
    set(_dir src)
  endif()
  set(_public FALSE)
  if(NOT "${_dir}" STREQUAL "" AND rel MATCHES "^${_dir}/include/")
    set(_public TRUE)
  endif()
  set(${prefix}_ID "${_id}" PARENT_SCOPE)
  set(${prefix}_DIR "${_dir}" PARENT_SCOPE)
  set(${prefix}_PUBLIC ${_public} PARENT_SCOPE)
endfunction()

function(_terreate_mangle id out)
  string(REPLACE "/" "_" _mangled "${id}")
  set(${out} "${_mangled}" PARENT_SCOPE)
endfunction()

# The detail may be given as several arguments, which are joined. No argument contains `;`.
function(_terreate_violation rule rel line)
  set(_detail "")
  foreach(_part IN LISTS ARGN)
    string(APPEND _detail "${_part}")
  endforeach()
  set(_text "include_boundary: ${rule}: ${rel}:${line}: ${_detail}")
  list(APPEND _terreate_violations "${_text}")
  set(_terreate_violations "${_terreate_violations}" PARENT_SCOPE)
endfunction()

# Scans ROOT and sets <out> to the list of violations. With CHECK_STALE_EXCEPTIONS an exception
# that matched nothing is a violation too (the real scan; the synthetic trees do not use it).
function(terreate_boundary_scan root out)
  cmake_parse_arguments(PARSE_ARGV 2 _opt "CHECK_STALE_EXCEPTIONS" "" "")
  set(_terreate_violations "")

  # Component directories must have a row in the table.
  set(_known_dirs "core")
  foreach(_id IN LISTS TERREATE_BOUNDARY_COMPONENTS)
    if(_id MATCHES "^adapter/(.*)$")
      string(REPLACE "_" "-" _d "${CMAKE_MATCH_1}")
      list(APPEND _known_dirs "adapters/${_d}")
    elseif(_id MATCHES "^integration/(.*)$")
      string(REPLACE "_" "-" _d "${CMAKE_MATCH_1}")
      list(APPEND _known_dirs "integrations/${_d}")
    elseif(NOT _id STREQUAL "core")
      list(APPEND _known_dirs "modules/${_id}")
    endif()
  endforeach()
  foreach(_group IN ITEMS modules adapters integrations)
    file(GLOB _children LIST_DIRECTORIES TRUE RELATIVE "${root}" "${root}/${_group}/*")
    foreach(_child IN LISTS _children)
      if(IS_DIRECTORY "${root}/${_child}" AND NOT _child IN_LIST _known_dirs)
        _terreate_violation(table "${_child}" 0
          "component directory has no row in tests/cmake/include_boundary_rules.cmake")
      endif()
    endforeach()
  endforeach()

  # The private headers of every component, by file name.
  set(_private_names "")
  foreach(_dir IN LISTS _known_dirs)
    file(GLOB_RECURSE _privates RELATIVE "${root}" "${root}/${_dir}/src/*.hpp" "${root}/${_dir}/src/*.h")
    foreach(_private IN LISTS _privates)
      get_filename_component(_name "${_private}" NAME)
      string(MAKE_C_IDENTIFIER "${_name}" _key)
      _terreate_classify("${_private}" _p)
      list(APPEND _private_owners_${_key} "${_p_ID}")
      list(APPEND _private_names "${_name}")
    endforeach()
  endforeach()

  set(_files "")
  foreach(_top IN ITEMS core modules adapters integrations tests examples src)
    foreach(_ext IN ITEMS hpp h hh hxx cpp cc cxx c inl ipp)
      file(GLOB_RECURSE _found RELATIVE "${root}" "${root}/${_top}/*.${_ext}")
      list(APPEND _files ${_found})
    endforeach()
  endforeach()
  list(SORT _files)

  set(_used_exceptions "")
  foreach(_rel IN LISTS _files)
    _terreate_classify("${_rel}" _f)
    _terreate_read_includes("${root}/${_rel}" _inc)
    get_filename_component(_file_dir "${_rel}" DIRECTORY)
    set(_index 0)
    foreach(_spec IN LISTS _inc_SPECS)
      list(GET _inc_LINES ${_index} _line)
      list(GET _inc_QUOTED ${_index} _quoted)
      math(EXPR _index "${_index} + 1")
      _terreate_mangle("${_f_ID}" _f_key)

      # 1. Dependency direction.
      if(_spec MATCHES "^terreate/")
        if(_spec MATCHES "^terreate/(adapter|integration)/([a-z0-9_]+)/")
          set(_target "${CMAKE_MATCH_1}/${CMAKE_MATCH_2}")
        elseif(_spec MATCHES "^terreate/([a-z0-9_]+)/")
          set(_target "${CMAKE_MATCH_1}")
        else()
          set(_target "")
        endif()
        if(NOT _target IN_LIST TERREATE_BOUNDARY_COMPONENTS)
          _terreate_violation(dependency-direction "${_rel}" "${_line}"
            "component '${_f_ID}' includes <${_spec}>, which belongs to no known component")
        elseif(NOT _f_ID MATCHES "^@" AND NOT _target STREQUAL _f_ID AND
               NOT _target IN_LIST TERREATE_BOUNDARY_ALLOW_${_f_key})
          string(REPLACE ";" ", " _allowed_text "${TERREATE_BOUNDARY_ALLOW_${_f_key}}")
          _terreate_violation(dependency-direction "${_rel}" "${_line}"
            "component '${_f_ID}' includes component '${_target}' (<${_spec}>), "
            "which it may not depend on (allowed: ${_allowed_text})")
        endif()
      endif()

      # 2. Private reach.
      set(_reach "")
      if(_spec MATCHES "(^|/)src/")
        set(_reach "the include path names a src/ directory")
      elseif(_spec MATCHES "(^|/)\\.\\./")
        get_filename_component(_resolved "${root}/${_file_dir}/${_spec}" ABSOLUTE)
        string(FIND "${_resolved}" "${root}/${_f_DIR}/" _inside)
        if(NOT _inside EQUAL 0)
          set(_reach "the relative include leaves the directory '${_f_DIR}'")
        endif()
      elseif(NOT _spec MATCHES "/")
        string(MAKE_C_IDENTIFIER "${_spec}" _key)
        if(_spec IN_LIST _private_names AND NOT EXISTS "${root}/${_file_dir}/${_spec}")
          foreach(_owner IN LISTS _private_owners_${_key})
            if(NOT _owner STREQUAL _f_ID)
              set(_reach "'${_spec}' is a private header of '${_owner}'")
            elseif(_f_PUBLIC)
              set(_reach "a public header includes its private header '${_spec}'")
            endif()
          endforeach()
        endif()
      endif()
      if(NOT "${_reach}" STREQUAL "")
        set(_exception "${_rel}|${_spec}")
        if(_exception IN_LIST TERREATE_BOUNDARY_PRIVATE_REACH_EXCEPTIONS)
          list(APPEND _used_exceptions "${_exception}")
        else()
          _terreate_violation(private-reach "${_rel}" "${_line}"
            "'${_f_ID}' includes \"${_spec}\": ${_reach}")
        endif()
      endif()

      # 3. Third-party headers.
      foreach(_name IN LISTS TERREATE_BOUNDARY_THIRD_PARTY)
        if(_spec MATCHES "${TERREATE_BOUNDARY_TP_REGEX_${_name}}" AND NOT _f_ID MATCHES "^@")
          string(REPLACE ";" ", " _owners_text "${TERREATE_BOUNDARY_TP_SRC_${_name}}")
          string(REPLACE ";" ", " _public_text "${TERREATE_BOUNDARY_TP_PUBLIC_${_name}}")
          if(NOT _f_ID IN_LIST TERREATE_BOUNDARY_TP_SRC_${_name})
            _terreate_violation(third-party "${_rel}" "${_line}"
              "component '${_f_ID}' includes the ${_name} header '${_spec}', which only "
              "'${_owners_text}' may")
          elseif(_f_PUBLIC AND NOT _f_ID IN_LIST TERREATE_BOUNDARY_TP_PUBLIC_${_name})
            _terreate_violation(third-party "${_rel}" "${_line}"
              "public header of '${_f_ID}' includes the ${_name} header '${_spec}', "
              "which must stay private (public allowed for: '${_public_text}')")
          endif()
        endif()
      endforeach()
    endforeach()
  endforeach()

  if(_opt_CHECK_STALE_EXCEPTIONS)
    foreach(_exception IN LISTS TERREATE_BOUNDARY_PRIVATE_REACH_EXCEPTIONS)
      if(NOT _exception IN_LIST _used_exceptions)
        _terreate_violation(table "${_exception}" 0
          "private-reach exception matches no include: remove it from the table")
      endif()
    endforeach()
  endif()

  list(LENGTH _files _file_count)
  set(_terreate_scanned_files ${_file_count} PARENT_SCOPE)
  set(${out} "${_terreate_violations}" PARENT_SCOPE)
endfunction()

# --- real scan ----------------------------------------------------------------------------------
if(TERREATE_BOUNDARY_MODE STREQUAL "scan")
  terreate_boundary_scan("${_terreate_source_dir}" _violations CHECK_STALE_EXCEPTIONS)
  if(NOT "${_violations}" STREQUAL "")
    list(LENGTH _violations _count)
    string(REPLACE ";" "\n  " _report "${_violations}")
    message(FATAL_ERROR
      "include_boundary: ${_count} violation(s):\n  ${_report}\n"
      "See docs/architecture/index.md (Rules) and tests/cmake/include_boundary_rules.cmake.")
  endif()
  message(STATUS "include_boundary: scanned ${_terreate_scanned_files} files")
  message(STATUS "include_boundary: dependency-direction=PASS private-reach=PASS third-party=PASS")
  return()
endif()

# --- negative controls --------------------------------------------------------------------------
if(NOT TERREATE_BOUNDARY_MODE STREQUAL "selftest")
  message(FATAL_ERROR "include_boundary: unknown TERREATE_BOUNDARY_MODE '${TERREATE_BOUNDARY_MODE}'")
endif()
if(NOT DEFINED TERREATE_BOUNDARY_WORK_DIR OR "${TERREATE_BOUNDARY_WORK_DIR}" STREQUAL "")
  message(FATAL_ERROR "include_boundary: TERREATE_BOUNDARY_WORK_DIR is required for selftest")
endif()
get_filename_component(_work "${TERREATE_BOUNDARY_WORK_DIR}" ABSOLUTE)

set(_case_count 0)

# Builds a fresh tree from (relative path, content) pairs, scans it and compares the report with
# `expect`: an empty expectation means "no violation"; otherwise every listed regex must match
# exactly one violation and no other violation may remain.
function(_terreate_case name expect_regexes)
  set(_tree "${_work}/${name}")
  file(REMOVE_RECURSE "${_tree}")
  file(MAKE_DIRECTORY "${_tree}")
  set(_pairs ${ARGN})
  list(LENGTH _pairs _length)
  math(EXPR _last "${_length} - 1")
  foreach(_i RANGE 0 ${_last} 2)
    math(EXPR _j "${_i} + 1")
    list(GET _pairs ${_i} _path)
    list(GET _pairs ${_j} _body)
    get_filename_component(_parent "${_tree}/${_path}" DIRECTORY)
    file(MAKE_DIRECTORY "${_parent}")
    file(WRITE "${_tree}/${_path}" "${_body}\n")
  endforeach()
  terreate_boundary_scan("${_tree}" _report ${_terreate_case_options})
  list(LENGTH _report _found)
  set(_remaining "${_report}")
  foreach(_regex IN LISTS expect_regexes)
    set(_hit "")
    foreach(_violation IN LISTS _remaining)
      if(_violation MATCHES "${_regex}")
        set(_hit "${_violation}")
        break()
      endif()
    endforeach()
    if("${_hit}" STREQUAL "")
      message(FATAL_ERROR
        "include_boundary selftest '${name}': expected a violation matching '${_regex}', got:\n  ${_report}")
    endif()
    list(REMOVE_ITEM _remaining "${_hit}")
  endforeach()
  if(NOT "${_remaining}" STREQUAL "")
    message(FATAL_ERROR "include_boundary selftest '${name}': unexpected violation(s):\n  ${_remaining}")
  endif()
  math(EXPR _n "${_case_count} + 1")
  set(_case_count ${_n} PARENT_SCOPE)
  message(STATUS "include_boundary selftest: ${name}: ok (${_found} violation(s) as expected)")
endfunction()

set(_fx_core "core/include/terreate/core/result.hpp" "// core")
set(_fx_asset "modules/asset/include/terreate/asset/image.hpp" "#include <terreate/core/result.hpp>")
set(_fx_graphics_private "modules/graphics/src/instance_query.hpp" "// private")

# A clean tree passes, including the legal shapes of every rule.
_terreate_case(clean ""
  ${_fx_core} ${_fx_asset} ${_fx_graphics_private}
  "modules/graphics/include/terreate/graphics/device.hpp"
  "#include <terreate/core/result.hpp>\n#include <vulkan/vulkan.hpp>\n#include <vk_mem_alloc.h>"
  "modules/graphics/src/instance.cpp" "#include \"instance_query.hpp\"\n#include <terreate/graphics/device.hpp>"
  "modules/platform/src/runtime.cpp" "#include <GLFW/glfw3.h>\n#include <terreate/platform/runtime.hpp>"
  "modules/rendering/src/view.cpp" "#include <terreate/core/result.hpp>\n#include <terreate/geometry/matrix.hpp>"
  "modules/ui/src/layout.cpp" "#include <terreate/core/result.hpp>\n#include <terreate/ui/node.hpp>"
  "adapters/asset-draco/src/draco_backend.cpp" "#include <draco/mesh/mesh.h>\n#include <terreate/asset/image.hpp>"
  "adapters/graphics-spirv-reflect/src/reflect.cpp" "#include <spirv_reflect.h>\n#include <terreate/graphics/device.hpp>"
  "adapters/graphics-shaderc/src/compiler.cpp" "#include <shaderc/shaderc.hpp>\n#include <terreate/graphics/shader_compiler.hpp>"
  "adapters/asset-freetype/src/freetype_backend.hpp" "#include <ft2build.h>\n#include <freetype/freetype.h>\n#include <terreate/adapter/asset_freetype/rasterizer.hpp>\n#include <terreate/asset/font.hpp>"
  "adapters/asset-freetype/include/terreate/adapter/asset_freetype/rasterizer.hpp" "#include <terreate/asset/font.hpp>"
  "adapters/asset-harfbuzz/src/harfbuzz_backend.hpp" "#include <hb.h>\n#include <hb-ot.h>\n#include <terreate/adapter/asset_harfbuzz/shaper.hpp>\n#include <terreate/asset/text_shaper.hpp>"
  "adapters/asset-harfbuzz/include/terreate/adapter/asset_harfbuzz/shaper.hpp" "#include <terreate/asset/text_shaper.hpp>"
  "adapters/asset-icu/src/icu_backend.hpp" "#include <unicode/ubrk.h>\n#include <unicode/utext.h>\n#include <terreate/adapter/asset_icu/line_break.hpp>\n#include <terreate/asset/text_layout.hpp>"
  "adapters/asset-icu/include/terreate/adapter/asset_icu/line_break.hpp" "#include <terreate/asset/text_layout.hpp>"
  "integrations/asset-graphics/src/upload.cpp" "#include <terreate/asset/image.hpp>\n#include <terreate/graphics/device.hpp>"
  "tests/test_a.cpp" "#include <terreate/graphics/device.hpp>\n#include <terreate/asset/image.hpp>\n#include \"fixture.hpp\"\n#include <vulkan/vulkan.hpp>"
  "tests/fixture.hpp" "// local")

# Rule 1: dependency direction.
_terreate_case(asset_includes_graphics
  "dependency-direction: modules/asset/src/a\\.cpp:2: component 'asset' includes component 'graphics'"
  ${_fx_core} ${_fx_asset}
  "modules/asset/src/a.cpp" "#include <terreate/asset/image.hpp>\n#include <terreate/graphics/device.hpp>")
_terreate_case(geometry_includes_asset
  "dependency-direction: modules/geometry/src/a\\.cpp:2: component 'geometry' includes component 'asset'"
  ${_fx_core} ${_fx_asset}
  "modules/geometry/src/a.cpp" "#include <terreate/core/result.hpp>\n#include <terreate/asset/image.hpp>")
_terreate_case(geometry_includes_vulkan
  "third-party: modules/geometry/src/v\\.cpp:1: component 'geometry' includes the vulkan header"
  "modules/geometry/src/v.cpp" "#include <vulkan/vulkan.hpp>")
_terreate_case(rendering_includes_asset
  "dependency-direction: modules/rendering/src/a\\.cpp:2: component 'rendering' includes component 'asset'"
  ${_fx_core} ${_fx_asset}
  "modules/rendering/src/a.cpp" "#include <terreate/core/result.hpp>\n#include <terreate/asset/image.hpp>")
_terreate_case(rendering_includes_vulkan
  "third-party: modules/rendering/src/v\\.cpp:1: component 'rendering' includes the vulkan header"
  "modules/rendering/src/v.cpp" "#include <vulkan/vulkan.hpp>")
_terreate_case(ui_includes_asset
  "dependency-direction: modules/ui/src/a\\.cpp:2: component 'ui' includes component 'asset'"
  ${_fx_core} ${_fx_asset}
  "modules/ui/src/a.cpp" "#include <terreate/core/result.hpp>\n#include <terreate/asset/text_shape.hpp>")
_terreate_case(ui_includes_geometry
  "dependency-direction: modules/ui/src/g\\.cpp:2: component 'ui' includes component 'geometry'"
  ${_fx_core}
  "modules/ui/src/g.cpp" "#include <terreate/core/result.hpp>\n#include <terreate/geometry/matrix.hpp>")
_terreate_case(ui_includes_vulkan
  "third-party: modules/ui/src/v\\.cpp:1: component 'ui' includes the vulkan header"
  "modules/ui/src/v.cpp" "#include <vulkan/vulkan.hpp>")
_terreate_case(graphics_includes_asset
  "dependency-direction: modules/graphics/include/terreate/graphics/x\\.hpp:1: component 'graphics' includes component 'asset'"
  ${_fx_core} ${_fx_asset}
  "modules/graphics/include/terreate/graphics/x.hpp" "#include <terreate/asset/image.hpp>")
_terreate_case(gltf_includes_draco_adapter
  "dependency-direction: adapters/asset-gltf-cgltf/src/g\\.cpp:3: component 'adapter/asset_gltf_cgltf' includes component 'adapter/asset_draco'"
  ${_fx_core} ${_fx_asset}
  "adapters/asset-gltf-cgltf/src/g.cpp"
  "#include <terreate/asset/image.hpp>\n\n#include <terreate/adapter/asset_draco/decoder.hpp>")
_terreate_case(module_includes_adapter
  "dependency-direction: modules/asset/src/m\\.cpp:1: component 'asset' includes component 'adapter/asset_basisu'"
  ${_fx_core}
  "modules/asset/src/m.cpp" "#include <terreate/adapter/asset_basisu/transcoder.hpp>")
_terreate_case(platform_includes_graphics
  "dependency-direction: modules/platform/src/p\\.cpp:1: component 'platform' includes component 'graphics'"
  ${_fx_core}
  "modules/platform/src/p.cpp" "#include <terreate/graphics/surface.hpp>")
_terreate_case(unknown_component
  "dependency-direction: modules/asset/src/u\\.cpp:1: .*belongs to no known component"
  ${_fx_core}
  "modules/asset/src/u.cpp" "#include <terreate/audio/engine.hpp>")

# Rule 2: private reach.
_terreate_case(src_path
  "private-reach: modules/asset/src/s\\.cpp:1: 'asset' includes \"graphics/src/x\\.hpp\": the include path names a src/"
  ${_fx_core}
  "modules/asset/src/s.cpp" "#include \"graphics/src/x.hpp\"")
_terreate_case(src_path_angle
  "private-reach: tests/t\\.cpp:1: '@tests' includes \"modules/graphics/src/x\\.hpp\""
  "tests/t.cpp" "#include <modules/graphics/src/x.hpp>")
_terreate_case(relative_escape
  "private-reach: modules/asset/src/r\\.cpp:1: 'asset' includes \"../../graphics/include/terreate/graphics/device\\.hpp\": the relative include leaves the directory 'modules/asset'"
  "modules/asset/src/r.cpp" "#include \"../../graphics/include/terreate/graphics/device.hpp\"")
_terreate_case(relative_inside_is_fine ""
  "modules/asset/src/a/b.hpp" "// b"
  "modules/asset/src/a/c.cpp" "#include \"../a/b.hpp\"")
_terreate_case(test_reads_private_header
  "private-reach: tests/t\\.cpp:2: '@tests' includes \"instance_query\\.hpp\": 'instance_query\\.hpp' is a private header of 'graphics'"
  ${_fx_graphics_private}
  "tests/t.cpp" "// t\n#include \"instance_query.hpp\"")
_terreate_case(component_reads_other_private_header
  "private-reach: modules/asset/src/o\\.cpp:1: 'asset' includes \"instance_query\\.hpp\": 'instance_query\\.hpp' is a private header of 'graphics'"
  ${_fx_graphics_private}
  "modules/asset/src/o.cpp" "#include \"instance_query.hpp\"")
_terreate_case(public_header_includes_private_header
  "private-reach: modules/graphics/include/terreate/graphics/d\\.hpp:1: 'graphics' includes \"instance_query\\.hpp\": a public header includes its private header"
  ${_fx_graphics_private}
  "modules/graphics/include/terreate/graphics/d.hpp" "#include \"instance_query.hpp\"")

# An exception is honored; without CHECK_STALE_EXCEPTIONS a listed exception is not reported.
set(_saved_exceptions "${TERREATE_BOUNDARY_PRIVATE_REACH_EXCEPTIONS}")
set(TERREATE_BOUNDARY_PRIVATE_REACH_EXCEPTIONS "tests/t.cpp|instance_query.hpp")
_terreate_case(exception_is_honored ""
  ${_fx_graphics_private}
  "tests/t.cpp" "#include \"instance_query.hpp\"")
_terreate_case(exception_is_per_file
  "private-reach: tests/other\\.cpp:1: "
  ${_fx_graphics_private}
  "tests/t.cpp" "#include \"instance_query.hpp\""
  "tests/other.cpp" "#include \"instance_query.hpp\"")
set(_terreate_case_options CHECK_STALE_EXCEPTIONS)
_terreate_case(stale_exception_fails
  "table: tests/t\\.cpp\\|instance_query\\.hpp:0: private-reach exception matches no include"
  ${_fx_graphics_private}
  "tests/t.cpp" "// no include any more")
set(_terreate_case_options "")
set(TERREATE_BOUNDARY_PRIVATE_REACH_EXCEPTIONS "${_saved_exceptions}")

# Rule 3: third-party headers.
_terreate_case(public_header_leaks_draco
  "third-party: adapters/asset-draco/include/terreate/adapter/asset_draco/d\\.hpp:1: public header of 'adapter/asset_draco' includes the draco header"
  "adapters/asset-draco/include/terreate/adapter/asset_draco/d.hpp" "#include <draco/mesh/mesh.h>")
_terreate_case(public_header_leaks_glfw
  "third-party: modules/platform/include/terreate/platform/w\\.hpp:1: public header of 'platform' includes the glfw header"
  "modules/platform/include/terreate/platform/w.hpp" "#include <GLFW/glfw3.h>")
_terreate_case(asset_includes_vulkan
  "third-party: modules/asset/src/v\\.cpp:1: component 'asset' includes the vulkan header"
  "modules/asset/src/v.cpp" "#include <vulkan/vulkan.hpp>")
_terreate_case(asset_includes_glfw
  "third-party: modules/asset/src/v\\.cpp:1: component 'asset' includes the glfw header"
  "modules/asset/src/v.cpp" "#include <GLFW/glfw3.h>")
_terreate_case(adapter_includes_foreign_backend
  "third-party: adapters/asset-gltf-cgltf/src/c\\.cpp:1: component 'adapter/asset_gltf_cgltf' includes the meshopt header"
  "adapters/asset-gltf-cgltf/src/c.cpp" "#include <meshoptimizer.h>")
_terreate_case(public_header_leaks_stb_and_cgltf
  "third-party: adapters/asset-gltf-cgltf/include/terreate/adapter/asset_gltf_cgltf/d\\.hpp:1: public header .* the cgltf header;third-party: adapters/asset-image-stb/include/terreate/adapter/asset_image_stb/d\\.hpp:1: public header .* the stb header"
  "adapters/asset-gltf-cgltf/include/terreate/adapter/asset_gltf_cgltf/d.hpp" "#include <cgltf.h>"
  "adapters/asset-image-stb/include/terreate/adapter/asset_image_stb/d.hpp" "#include <stb_image.h>")

# The scan covers every root and extension, and the other shapes of an include.
_terreate_case(core_includes_asset
  "dependency-direction: core/src/c\\.h:1: component 'core' includes component 'asset'"
  ${_fx_asset}
  "core/src/c.h" "#include <terreate/asset/image.hpp>")
_terreate_case(integration_includes_other_integration
  "dependency-direction: integrations/asset-graphics/src/i\\.cc:1: component 'integration/asset_graphics' includes component 'integration/platform_graphics'"
  ${_fx_core}
  "integrations/asset-graphics/src/i.cc" "#include <terreate/integration/platform_graphics/surface.hpp>")
# The Asset-Rendering Integration (#286) sees exactly Asset and Rendering (plus Geometry and Core);
# Asset and Rendering never see each other or the bridge.
set(_fx_rendering "modules/rendering/include/terreate/rendering/transform.hpp" "#include <terreate/geometry/matrix.hpp>")
_terreate_case(asset_rendering_legal_includes ""
  ${_fx_core} ${_fx_asset} ${_fx_rendering}
  "integrations/asset-rendering/src/ok.cpp"
  "#include <terreate/asset/model_data.hpp>\n#include <terreate/rendering/light.hpp>\n#include <terreate/geometry/matrix.hpp>\n#include <terreate/core/result.hpp>")
_terreate_case(asset_rendering_includes_graphics
  "dependency-direction: integrations/asset-rendering/src/g\\.cpp:2: component 'integration/asset_rendering' includes component 'graphics'"
  ${_fx_core} ${_fx_asset} ${_fx_rendering}
  "integrations/asset-rendering/src/g.cpp" "#include <terreate/asset/model_data.hpp>\n#include <terreate/graphics/device.hpp>")
_terreate_case(asset_rendering_includes_asset_graphics
  "dependency-direction: integrations/asset-rendering/src/i\\.cpp:1: component 'integration/asset_rendering' includes component 'integration/asset_graphics'"
  ${_fx_core}
  "integrations/asset-rendering/src/i.cpp" "#include <terreate/integration/asset_graphics/mesh_upload.hpp>")
_terreate_case(asset_includes_rendering
  "dependency-direction: modules/asset/src/r\\.cpp:2: component 'asset' includes component 'rendering'"
  ${_fx_core} ${_fx_asset} ${_fx_rendering}
  "modules/asset/src/r.cpp" "#include <terreate/asset/image.hpp>\n#include <terreate/rendering/transform.hpp>")
_terreate_case(rendering_includes_asset_rendering
  "dependency-direction: modules/rendering/src/b\\.cpp:1: component 'rendering' includes component 'integration/asset_rendering'"
  ${_fx_core} ${_fx_rendering}
  "modules/rendering/src/b.cpp" "#include <terreate/integration/asset_rendering/light.hpp>")
# The Rendering-Graphics Integration (#287) sees exactly Rendering and Graphics (plus Geometry and
# Core); no Asset, no other Integration; Asset, Rendering and Graphics never see it.
set(_fx_graphics "modules/graphics/include/terreate/graphics/device.hpp" "#include <terreate/core/result.hpp>")
_terreate_case(rendering_graphics_legal_includes ""
  ${_fx_core} ${_fx_rendering} ${_fx_graphics}
  "integrations/rendering-graphics/src/ok.cpp"
  "#include <terreate/rendering/light.hpp>\n#include <terreate/graphics/device.hpp>\n#include <terreate/geometry/matrix.hpp>\n#include <terreate/core/result.hpp>")
_terreate_case(rendering_graphics_includes_asset
  "dependency-direction: integrations/rendering-graphics/src/a\\.cpp:2: component 'integration/rendering_graphics' includes component 'asset'"
  ${_fx_core} ${_fx_asset} ${_fx_rendering} ${_fx_graphics}
  "integrations/rendering-graphics/src/a.cpp" "#include <terreate/rendering/light.hpp>\n#include <terreate/asset/image.hpp>")
_terreate_case(rendering_graphics_includes_asset_graphics
  "dependency-direction: integrations/rendering-graphics/src/i\\.cpp:1: component 'integration/rendering_graphics' includes component 'integration/asset_graphics'"
  ${_fx_core}
  "integrations/rendering-graphics/src/i.cpp" "#include <terreate/integration/asset_graphics/mesh_upload.hpp>")
_terreate_case(asset_includes_rendering_graphics
  "dependency-direction: modules/asset/src/r\\.cpp:1: component 'asset' includes component 'integration/rendering_graphics'"
  ${_fx_core} ${_fx_asset}
  "modules/asset/src/r.cpp" "#include <terreate/integration/rendering_graphics/mesh_draw.hpp>")
_terreate_case(rendering_includes_rendering_graphics
  "dependency-direction: modules/rendering/src/b\\.cpp:1: component 'rendering' includes component 'integration/rendering_graphics'"
  ${_fx_core} ${_fx_rendering}
  "modules/rendering/src/b.cpp" "#include <terreate/integration/rendering_graphics/mesh_shaders.hpp>")
_terreate_case(graphics_includes_rendering_graphics
  "dependency-direction: modules/graphics/src/b\\.cpp:1: component 'graphics' includes component 'integration/rendering_graphics'"
  ${_fx_core} ${_fx_graphics}
  "modules/graphics/src/b.cpp" "#include <terreate/integration/rendering_graphics/mesh_draw.hpp>")

# The Asset-Ui Integration (#590) sees exactly Asset and Ui (plus Core); Geometry, Graphics, Vulkan and
# the other Integrations are out; Asset and Ui never see each other or the bridge.
set(_fx_ui "modules/ui/include/terreate/ui/layout.hpp" "#include <terreate/core/result.hpp>")
_terreate_case(asset_ui_legal_includes ""
  ${_fx_core} ${_fx_asset} ${_fx_ui}
  "integrations/asset-ui/src/ok.cpp"
  "#include <terreate/asset/text_layout.hpp>\n#include <terreate/ui/layout.hpp>\n#include <terreate/core/result.hpp>")
_terreate_case(asset_ui_includes_geometry
  "dependency-direction: integrations/asset-ui/src/g\\.cpp:2: component 'integration/asset_ui' includes component 'geometry'"
  ${_fx_core} ${_fx_asset} ${_fx_ui}
  "integrations/asset-ui/src/g.cpp" "#include <terreate/ui/layout.hpp>\n#include <terreate/geometry/matrix.hpp>")
_terreate_case(asset_ui_includes_graphics
  "dependency-direction: integrations/asset-ui/src/g\\.cpp:2: component 'integration/asset_ui' includes component 'graphics'"
  ${_fx_core} ${_fx_asset} ${_fx_ui}
  "integrations/asset-ui/src/g.cpp" "#include <terreate/asset/text_layout.hpp>\n#include <terreate/graphics/device.hpp>")
_terreate_case(asset_ui_includes_asset_graphics
  "dependency-direction: integrations/asset-ui/src/i\\.cpp:1: component 'integration/asset_ui' includes component 'integration/asset_graphics'"
  ${_fx_core}
  "integrations/asset-ui/src/i.cpp" "#include <terreate/integration/asset_graphics/shaped_placement.hpp>")
_terreate_case(asset_ui_includes_adapter
  "dependency-direction: integrations/asset-ui/src/h\\.cpp:1: component 'integration/asset_ui' includes component 'adapter/asset_harfbuzz'"
  ${_fx_core}
  "integrations/asset-ui/src/h.cpp" "#include <terreate/adapter/asset_harfbuzz/shaper.hpp>")
_terreate_case(asset_ui_includes_vulkan
  "third-party: integrations/asset-ui/src/v\\.cpp:1: component 'integration/asset_ui' includes the vulkan header"
  "integrations/asset-ui/src/v.cpp" "#include <vulkan/vulkan.hpp>")
_terreate_case(ui_includes_asset_ui
  "dependency-direction: modules/ui/src/b\\.cpp:1: component 'ui' includes component 'integration/asset_ui'"
  ${_fx_core}
  "modules/ui/src/b.cpp" "#include <terreate/integration/asset_ui/text_measure.hpp>")
_terreate_case(asset_includes_asset_ui
  "dependency-direction: modules/asset/src/b\\.cpp:1: component 'asset' includes component 'integration/asset_ui'"
  ${_fx_core} ${_fx_asset}
  "modules/asset/src/b.cpp" "#include <terreate/integration/asset_ui/text_measure.hpp>")

# The Platform-Ui Integration (#300) sees exactly Platform and Ui (plus Core); Asset, Graphics, GLFW, Vulkan and
# the other Integrations are out; Platform and Ui never see each other or the bridge.
set(_fx_platform "modules/platform/include/terreate/platform/events.hpp" "#include <cstdint>")
_terreate_case(platform_ui_legal_includes ""
  ${_fx_core} ${_fx_platform} ${_fx_ui}
  "integrations/platform-ui/src/ok.cpp"
  "#include <terreate/platform/events.hpp>\n#include <terreate/ui/layout.hpp>\n#include <terreate/core/result.hpp>")
_terreate_case(platform_ui_includes_asset
  "dependency-direction: integrations/platform-ui/src/g\\.cpp:2: component 'integration/platform_ui' includes component 'asset'"
  ${_fx_core} ${_fx_asset} ${_fx_platform} ${_fx_ui}
  "integrations/platform-ui/src/g.cpp" "#include <terreate/ui/layout.hpp>\n#include <terreate/asset/image.hpp>")
_terreate_case(platform_ui_includes_graphics
  "dependency-direction: integrations/platform-ui/src/g\\.cpp:2: component 'integration/platform_ui' includes component 'graphics'"
  ${_fx_core} ${_fx_graphics} ${_fx_platform} ${_fx_ui}
  "integrations/platform-ui/src/g.cpp" "#include <terreate/platform/events.hpp>\n#include <terreate/graphics/device.hpp>")
_terreate_case(platform_ui_includes_platform_graphics
  "dependency-direction: integrations/platform-ui/src/i\\.cpp:1: component 'integration/platform_ui' includes component 'integration/platform_graphics'"
  ${_fx_core}
  "integrations/platform-ui/src/i.cpp" "#include <terreate/integration/platform_graphics/surface.hpp>")
_terreate_case(platform_ui_includes_glfw
  "third-party: integrations/platform-ui/src/v\\.cpp:1: component 'integration/platform_ui' includes the glfw header"
  "integrations/platform-ui/src/v.cpp" "#include <GLFW/glfw3.h>")
_terreate_case(ui_includes_platform_ui
  "dependency-direction: modules/ui/src/b\\.cpp:1: component 'ui' includes component 'integration/platform_ui'"
  ${_fx_core}
  "modules/ui/src/b.cpp" "#include <terreate/integration/platform_ui/convert.hpp>")
_terreate_case(platform_includes_platform_ui
  "dependency-direction: modules/platform/src/b\\.cpp:1: component 'platform' includes component 'integration/platform_ui'"
  ${_fx_core}
  "modules/platform/src/b.cpp" "#include <terreate/integration/platform_ui/convert.hpp>")
_terreate_case(example_reaches_private_header
  "private-reach: examples/e/main\\.cpp:1: '@examples' includes \"instance_query\\.hpp\""
  ${_fx_graphics_private}
  "examples/e/main.cpp" "#include \"instance_query.hpp\"")
_terreate_case(app_reaches_src_path
  "private-reach: src/main\\.cpp:1: '@app' includes \"modules/graphics/src/x\\.hpp\""
  "src/main.cpp" "#include \"modules/graphics/src/x.hpp\"")
_terreate_case(spacing_and_directory_prefixed_third_party
  "third-party: modules/asset/src/w\\.cpp:2: component 'asset' includes the stb header 'stb/stb_image\\.h';third-party: modules/asset/src/w\\.cpp:3: component 'asset' includes the cgltf header 'cgltf/cgltf\\.h'"
  "modules/asset/src/w.cpp" "// w\n  #  include <stb/stb_image.h>\n#include\t<cgltf/cgltf.h>")
_terreate_case(vma_and_spirv_tools_leak
  "third-party: modules/asset/src/x\\.cpp:1: component 'asset' includes the vma header;third-party: modules/graphics/src/y\\.cpp:1: component 'graphics' includes the spirv_tools header"
  "modules/asset/src/x.cpp" "#include <vk_mem_alloc.h>"
  "modules/graphics/src/y.cpp" "#include <spirv-tools/libspirv.h>")
_terreate_case(shaderc_leaks
  "third-party: modules/graphics/src/z\\.cpp:1: component 'graphics' includes the shaderc header;third-party: adapters/graphics-shaderc/include/terreate/adapter/graphics_shaderc/c\\.hpp:1: public header of 'adapter/graphics_shaderc' includes the shaderc header"
  "modules/graphics/src/z.cpp" "#include <shaderc/shaderc.hpp>"
  "adapters/graphics-shaderc/include/terreate/adapter/graphics_shaderc/c.hpp" "#include <shaderc/shaderc.h>")
_terreate_case(freetype_leaks
  "third-party: modules/asset/src/f\\.cpp:1: component 'asset' includes the freetype header;third-party: modules/graphics/src/g\\.cpp:1: component 'graphics' includes the freetype header;third-party: adapters/asset-freetype/include/terreate/adapter/asset_freetype/c\\.hpp:1: public header of 'adapter/asset_freetype' includes the freetype header"
  "modules/asset/src/f.cpp" "#include <freetype/freetype.h>"
  "modules/graphics/src/g.cpp" "#include <ft2build.h>"
  "adapters/asset-freetype/include/terreate/adapter/asset_freetype/c.hpp" "#include <freetype/ftoutln.h>")
_terreate_case(harfbuzz_leaks
  "third-party: modules/asset/src/f\\.cpp:1: component 'asset' includes the harfbuzz header;third-party: modules/graphics/src/g\\.cpp:1: component 'graphics' includes the harfbuzz header;third-party: adapters/asset-harfbuzz/include/terreate/adapter/asset_harfbuzz/c\\.hpp:1: public header of 'adapter/asset_harfbuzz' includes the harfbuzz header;third-party: adapters/asset-freetype/src/h\\.cpp:1: component 'adapter/asset_freetype' includes the harfbuzz header"
  "modules/asset/src/f.cpp" "#include <hb.h>"
  "modules/graphics/src/g.cpp" "#include <hb-ot.h>"
  "adapters/asset-harfbuzz/include/terreate/adapter/asset_harfbuzz/c.hpp" "#include <harfbuzz/hb-ft.h>"
  "adapters/asset-freetype/src/h.cpp" "#include <harfbuzz/hb.h>")
# The two backends do not match each other's regex: FreeType in the HarfBuzz Adapter's sources is a
# third-party leak, and HarfBuzz in the FreeType Adapter's was one above.
_terreate_case(harfbuzz_adapter_includes_freetype
  "third-party: adapters/asset-harfbuzz/src/s\\.cpp:1: component 'adapter/asset_harfbuzz' includes the freetype header"
  "adapters/asset-harfbuzz/src/s.cpp" "#include <ft2build.h>")
_terreate_case(icu_leaks
  "third-party: modules/asset/src/f\\.cpp:1: component 'asset' includes the icu header;third-party: adapters/asset-icu/include/terreate/adapter/asset_icu/c\\.hpp:1: public header of 'adapter/asset_icu' includes the icu header;third-party: adapters/asset-harfbuzz/src/h\\.cpp:1: component 'adapter/asset_harfbuzz' includes the icu header"
  "modules/asset/src/f.cpp" "#include <unicode/ubrk.h>"
  "adapters/asset-icu/include/terreate/adapter/asset_icu/c.hpp" "#include <unicode/utext.h>"
  "adapters/asset-harfbuzz/src/h.cpp" "#include <unicode/uloc.h>")
# Neither backend's regex matches the other's: HarfBuzz in the ICU Adapter's sources is a leak.
_terreate_case(icu_adapter_includes_harfbuzz
  "third-party: adapters/asset-icu/src/s\\.cpp:1: component 'adapter/asset_icu' includes the harfbuzz header"
  "adapters/asset-icu/src/s.cpp" "#include <hb.h>")

# The table covers every component directory.
_terreate_case(component_without_table_row
  "table: adapters/new-backend:0: component directory has no row"
  "adapters/new-backend/src/x.cpp" "// new")

message(STATUS "include_boundary selftest: negative-controls=PASS (${_case_count} cases)")
