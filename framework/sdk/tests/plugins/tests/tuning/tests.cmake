# GSDF Test's tuning values (plan 03-02, REQ-60): a value written to the tuning file while rendering is heard with no
# rebuild, a change is click-free, and nothing touches the audio thread. The dev reader is compiled in with a file of
# the test's own in the build tree (the real source folder's file is never touched by a test).
add_executable(gsdftest_tuning_live
  "${CMAKE_CURRENT_LIST_DIR}/tuning_live_test.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../../test/plugin.cpp")
target_link_libraries(gsdftest_tuning_live PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_tuning_live)
target_compile_definitions(gsdftest_tuning_live PRIVATE
  GSDF_TUNING_FILE="${CMAKE_CURRENT_BINARY_DIR}/tuning_live/tuning/values.json")
add_test(NAME tuning_live COMMAND gsdftest_tuning_live "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" change)
# The same harness with a 1-sample step planted at the change: the click rule must report it (rule 8).
add_test(NAME tuning_live_click_selftest COMMAND gsdftest_tuning_live "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" click_selftest)
set_tests_properties(tuning_live_click_selftest PROPERTIES PASS_REGULAR_EXPRESSION "FAIL [^\n]*click")
# Both use the one folder.
set_tests_properties(tuning_live tuning_live_click_selftest PROPERTIES RESOURCE_LOCK tuning_live_file)

# The audio-thread guard is macOS-only (gsdf_use_rtguard), as in rt/tests.cmake.
if(APPLE)
  add_executable(gsdftest_tuning_live_rt "${CMAKE_CURRENT_LIST_DIR}/tuning_live_rt.cpp")
  target_link_libraries(gsdftest_tuning_live_rt PRIVATE gsdf_test_plugins_common)
  gsdf_use_test_host(gsdftest_tuning_live_rt)
  gsdf_use_rtguard(gsdftest_tuning_live_rt)
  target_compile_definitions(gsdftest_tuning_live_rt PRIVATE
    GSDF_TUNING_FILE="${CMAKE_CURRENT_BINARY_DIR}/tuning_live_rt/tuning/values.json")
  add_test(NAME tuning_live_rt COMMAND gsdftest_tuning_live_rt "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
  # One file read made ON the audio thread inside the armed region: the guard must report it (rule 8).
  add_test(NAME tuning_live_rt_catches COMMAND gsdftest_tuning_live_rt "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" planted)
  set_tests_properties(tuning_live_rt_catches PROPERTIES PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: [^\n]*file=[1-9]")
  set_tests_properties(tuning_live_rt tuning_live_rt_catches PROPERTIES RESOURCE_LOCK tuning_live_rt_file)
endif()

# The release build of a baked plugin renders like the dev build that played those values (plan 03-03, REQ-62):
# tests/checks/check_tuning_bake.py bakes a scratch copy of GSDF Test's plugin.cpp with bin/gsdf's own bake and
# renders dev, baked and untouched builds over rates_hz x block_sizes x live/offline. Each runs a nested CMake build
# of its own, so neither runs beside another test. Python3 and the script as checks/tests.cmake locates them.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(_tb_script "${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tests/checks/check_tuning_bake.py" ABSOLUTE)
get_filename_component(_tb_root "${_tb_script}/../../.." ABSOLUTE)
add_test(NAME tuning_bake
  COMMAND Python3::Interpreter "${_tb_script}" --root "${_tb_root}" --thresholds "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
# A planted break must be reported: the baked constant one float32 step off, and the release 10 % off.
add_test(NAME tuning_bake_selftest
  COMMAND Python3::Interpreter "${_tb_script}" --root "${_tb_root}" --thresholds "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" --self-test)
set_tests_properties(tuning_bake_selftest PROPERTIES PASS_REGULAR_EXPRESSION "self-test passed")
set_tests_properties(tuning_bake tuning_bake_selftest PROPERTIES RUN_SERIAL TRUE)
