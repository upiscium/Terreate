# Shared by component_matrix.cmake and package_smoke.cmake (#622). Include it after the
# TERREATE_TEST_*_DIR inputs were published to the environment.
#
# The two tests check the HarfBuzz and ICU Adapters against real libraries only when the build under
# test has them: the parent build passes TERREATE_TEST_BUILD_ADAPTER_ASSET_HARFBUZZ and
# TERREATE_TEST_BUILD_ADAPTER_ASSET_ICU (the values of its options) and
# TERREATE_TEST_HARFBUZZ_NAMED_ROOT and TERREATE_TEST_ICU_NAMED_ROOT (the root it was told about, from
# the cache variable or the environment). The two are independent. The tests never search for the
# libraries again.
#
# Inputs:  _terreate_text_adapter_test_name, the name printed in front of a SKIP line.
# Outputs: _terreate_harfbuzz_adapter and _terreate_icu_adapter (ON when the Adapter is built and
#          checked, OFF when its checks are skipped).
# A library that was named but whose Adapter is OFF fails the test: the devShell sets HARFBUZZ_DIR and
# ICU_DIR, so under Nix and in CI the Adapters cannot be skipped silently.

foreach(_terreate_text_adapter IN ITEMS HARFBUZZ ICU)
  if(NOT DEFINED TERREATE_TEST_BUILD_ADAPTER_ASSET_${_terreate_text_adapter})
    message(FATAL_ERROR
      "${_terreate_text_adapter_test_name}: TERREATE_TEST_BUILD_ADAPTER_ASSET_${_terreate_text_adapter} is required "
      "(the value of TERREATE_BUILD_ADAPTER_ASSET_${_terreate_text_adapter} in the build under test)")
  endif()
endforeach()

if(TERREATE_TEST_BUILD_ADAPTER_ASSET_HARFBUZZ)
  set(_terreate_harfbuzz_adapter ON)
else()
  set(_terreate_harfbuzz_adapter OFF)
endif()
if(TERREATE_TEST_BUILD_ADAPTER_ASSET_ICU)
  set(_terreate_icu_adapter ON)
else()
  set(_terreate_icu_adapter OFF)
endif()

foreach(_terreate_text_adapter_input IN ITEMS
    "HARFBUZZ;HarfBuzz;AdapterAssetHarfbuzz;13.2.1"
    "ICU;ICU;AdapterAssetIcu;78.3")
  list(GET _terreate_text_adapter_input 0 _terreate_text_key)
  list(GET _terreate_text_adapter_input 1 _terreate_text_library)
  list(GET _terreate_text_adapter_input 2 _terreate_text_component)
  list(GET _terreate_text_adapter_input 3 _terreate_text_minimum)
  string(TOLOWER "${_terreate_text_key}" _terreate_text_key_lower)
  if(NOT _terreate_${_terreate_text_key_lower}_adapter)
    set(_terreate_text_named "")
    foreach(_terreate_text_candidate IN ITEMS
        "$ENV{${_terreate_text_key}_DIR}"
        "${TERREATE_TEST_${_terreate_text_key}_DIR}"
        "${TERREATE_TEST_${_terreate_text_key}_NAMED_ROOT}")
      if(NOT "${_terreate_text_candidate}" STREQUAL "")
        set(_terreate_text_named "${_terreate_text_candidate}")
      endif()
    endforeach()
    if(NOT "${_terreate_text_named}" STREQUAL "")
      message(FATAL_ERROR
        "${_terreate_text_adapter_test_name}: ${_terreate_text_component}=FAIL "
        "(${_terreate_text_library} was named as '${_terreate_text_named}' "
        "(${_terreate_text_key}_DIR or TERREATE_${_terreate_text_key}_DIR), but "
        "TERREATE_BUILD_ADAPTER_ASSET_${_terreate_text_key} is OFF in the build under test, "
        "so the Adapter would be skipped silently; fix the build or unset the variable)")
    endif()
    message(STATUS
      "${_terreate_text_adapter_test_name}: ${_terreate_text_component}=SKIP "
      "(no ${_terreate_text_library} >= ${_terreate_text_minimum}: "
      "TERREATE_BUILD_ADAPTER_ASSET_${_terreate_text_key} is OFF)")
  endif()
endforeach()
