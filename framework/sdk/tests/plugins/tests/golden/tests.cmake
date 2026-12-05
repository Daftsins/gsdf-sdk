# The reference recordings, re-rendered from the SDK classes. The golden files are written once and never regenerated.
add_executable(gsdftest_golden ${CMAKE_CURRENT_LIST_DIR}/golden.cpp)
target_link_libraries(gsdftest_golden PRIVATE gsdf_test_plugins_common)

set(_gdir "${CMAKE_CURRENT_LIST_DIR}")
set(_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
# The x86_64 slice ships too; it runs under Rosetta where the machine has it.
set(_rosetta_golden ${GSDF_TEST_X86_64})

foreach(_mod gain/v1 gain/v2 shape/v1 duck/v1 synth/v1 sampler/v1)
  string(REPLACE "/" "_" _tn ${_mod})
  add_test(NAME golden_${_tn} COMMAND gsdftest_golden check "${_gdir}" "${_thr}" ${_mod})
  if(_rosetta_golden)
    add_test(NAME golden_${_tn}_x86_64
      COMMAND /usr/bin/arch -x86_64 $<TARGET_FILE:gsdftest_golden> check "${_gdir}" "${_thr}" ${_mod})
  endif()
endforeach()
add_test(NAME golden_selftest COMMAND gsdftest_golden selftest "${_gdir}" "${_thr}")

# The manifest checker lives with the GSDF repo's checks (it holds no SDK code): tests/checks/ at the repo root.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(_checks "${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tests/checks" ABSOLUTE)
add_test(NAME golden_manifest
  COMMAND Python3::Interpreter "${_checks}/check_golden_manifest.py" --check "${_gdir}")
add_test(NAME golden_manifest_selftest
  COMMAND Python3::Interpreter "${_checks}/check_golden_manifest.py" --self-test)
