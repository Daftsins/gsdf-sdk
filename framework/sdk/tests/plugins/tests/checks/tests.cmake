# Tripwires over what GSDF builds and ships: no third-party mark in a bundle, no Apple- or Windows-only code in
# shared folders, every binary universal with a macOS 12 minimum, no network symbol imported, and the leak
# check's own self-test. The tools are python3, stdlib only, in tests/checks/ at the GSDF root (they hold no SDK
# code); each has a --self-test that shows it failing on a deliberate break.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(_checks "${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tests/checks" ABSOLUTE)
get_filename_component(_gsdf_root "${_checks}/../.." ABSOLUTE)

# Every bundle (CLAP, VST3, AU) of both test plugins, and both standalone executables.
set(_bundle_targets GSDFTest GSDFTestVST3 GSDFTestAU GSDFTestInstrument GSDFTestInstrumentVST3 GSDFTestInstrumentAU)
set(_app_targets GSDFTestApp GSDFTestInstrumentApp)
set(_binary_args)
foreach(_t IN LISTS _bundle_targets _app_targets)
  list(APPEND _binary_args --binary "$<TARGET_FILE:${_t}>")
endforeach()
set(_app_args)
foreach(_t IN LISTS _app_targets)
  list(APPEND _app_args --binary "$<TARGET_FILE:${_t}>")
endforeach()

# No third-party mark in any built bundle, outside the one notices file.
add_test(NAME branding COMMAND Python3::Interpreter "${_checks}/check_branding.py" --build-dir "${CMAKE_BINARY_DIR}")
add_test(NAME branding_selftest COMMAND Python3::Interpreter "${_checks}/check_branding.py" --self-test)

# No Apple- or Windows-only header or type in the shared folders.
add_test(NAME platform_shared COMMAND Python3::Interpreter "${_checks}/check_platform.py" --root "${_gsdf_root}")
add_test(NAME platform_selftest COMMAND Python3::Interpreter "${_checks}/check_platform.py" --self-test)

if(APPLE)
  # arm64 + x86_64 and minos 12.0, only when this build is universal: a native-only build has one slice.
  if("arm64" IN_LIST CMAKE_OSX_ARCHITECTURES AND "x86_64" IN_LIST CMAKE_OSX_ARCHITECTURES)
    add_test(NAME binaries_universal
      COMMAND Python3::Interpreter "${_checks}/check_binaries.py" --build-dir "${CMAKE_BINARY_DIR}" ${_app_args})
  endif()
  add_test(NAME binaries_selftest COMMAND Python3::Interpreter "${_checks}/check_binaries.py" --self-test)

  # No network symbol imported by any of the three plugins, in any format.
  add_test(NAME no_network COMMAND Python3::Interpreter "${_checks}/check_imports.py" ${_binary_args})
  add_test(NAME no_network_selftest COMMAND Python3::Interpreter "${_checks}/check_imports.py" --self-test)
endif()

# The leak check on a planted word, key and history; it is run over the real tree by `gsdf verify` (leaks).
add_test(NAME leakcheck_selftest COMMAND Python3::Interpreter "${_checks}/leakcheck.py" --self-test)

# No shipped plugin reads or carries a tuning file: no .gsdf, .extras.json, values.json, status.txt or tuning folder in
# any bundle, no shipped plugin source or SDK header names one, and no shipped binary holds the dev reader's tag or the
# tuning file's path (bin/gsdf's TUNING_MARKS). no_tuning_catches_dev shows it failing on a real dev-compiled GSDF Test.
add_test(NAME no_tuning COMMAND Python3::Interpreter "${_checks}/check_no_tuning.py" --build-dir "${CMAKE_BINARY_DIR}"
  --root "${_gsdf_root}" ${_binary_args})
add_test(NAME no_tuning_selftest COMMAND Python3::Interpreter "${_checks}/check_no_tuning.py" --self-test)
add_test(NAME no_tuning_catches_dev COMMAND Python3::Interpreter "${_checks}/check_no_tuning.py"
  --binary "$<TARGET_FILE:gsdftest_tuning_live>" --root "${_gsdf_root}")
set_tests_properties(no_tuning_catches_dev PROPERTIES PASS_REGULAR_EXPRESSION "FAIL [^\n]*holds gsdf-tuning-reader")

# A private core under a random name reaches a scratch plugin.cpp; with the core file pointing at nothing it builds on
# the SDK alone; the name is in no GSDF file and no byte of the no-core plugin (check_core.py). Two nested builds: run
# alone, with time for both.
add_test(NAME core_scratch COMMAND Python3::Interpreter "${_checks}/check_core.py" --root "${_gsdf_root}")
set_tests_properties(core_scratch PROPERTIES RUN_SERIAL TRUE)

# Every test of this build has a TIMEOUT (set by gsdf_test_timeouts from ../../test_durations.json); the check
# names any that has none. Its self-test plants a two-test project, one limited and one not.
add_test(NAME test_timeouts COMMAND Python3::Interpreter "${_checks}/check_test_timeouts.py" --build-dir "${CMAKE_BINARY_DIR}"
  --ctest "${CMAKE_CTEST_COMMAND}")
add_test(NAME test_timeouts_selftest COMMAND Python3::Interpreter "${_checks}/check_test_timeouts.py" --self-test
  --ctest "${CMAKE_CTEST_COMMAND}")
