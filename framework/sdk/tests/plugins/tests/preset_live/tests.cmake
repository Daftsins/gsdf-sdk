# A preset change during playback is click-free and never touches the audio thread.
add_executable(gsdftest_preset_live "${CMAKE_CURRENT_LIST_DIR}/preset_live_test.cpp")
target_link_libraries(gsdftest_preset_live PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_preset_live)
add_test(NAME preset_click COMMAND gsdftest_preset_live "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" click)
# The same harness with the hard cut passed as the preset change: it must report the failure.
add_test(NAME preset_click_selftest COMMAND gsdftest_preset_live "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" click_selftest)
set_tests_properties(preset_click_selftest PROPERTIES PASS_REGULAR_EXPRESSION "FAIL [^\n]*differs from automation")

# The audio-thread guard is macOS-only (gsdf_use_rtguard).
if(APPLE)
  add_executable(gsdftest_preset_live_rt "${CMAKE_CURRENT_LIST_DIR}/preset_live_rt.cpp")
  target_link_libraries(gsdftest_preset_live_rt PRIVATE gsdf_test_plugins_common)
  gsdf_use_test_host(gsdftest_preset_live_rt)
  gsdf_use_rtguard(gsdftest_preset_live_rt)
  add_test(NAME preset_rt COMMAND gsdftest_preset_live_rt "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
  # One load made ON the audio thread inside the armed region: the guard must report it.
  add_test(NAME preset_rt_catches COMMAND gsdftest_preset_live_rt "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" planted)
  set_tests_properties(preset_rt_catches PROPERTIES PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: malloc=[1-9]")
endif()
