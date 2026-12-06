# GSDF Bench (sdk/tools/bench/plugin.cpp) through the real CLAP wrapper: what it promises, one ctest per mode
# (bench_test.cpp's header lists them), its audio thread under the guard, and its window driven by the mouse.
# The Bench's own source and the shared test host in one executable. Picked up by tests/CMakeLists.txt.
set(_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
set(_fix "${CMAKE_CURRENT_LIST_DIR}/fixtures")

add_executable(gsdftest_bench "${CMAKE_CURRENT_LIST_DIR}/bench_test.cpp")
target_link_libraries(gsdftest_bench PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_bench)

foreach(_mode passthrough open setting click click_selftest refuse wire_refuse bypass latency session session_format1
    saveas format1_save map_save map_layout map_session map_bad_companion map_renamed undo_steps undo_limit undo_reset tidy copy_paste paste_refuse duplicate cut note_save note_session note_undo)
  add_test(NAME bench_${_mode} COMMAND gsdftest_bench ${_mode} "${_thr}" "${_fix}")
endforeach()
# The same harness with the hard cut passed as the edit: it must report the step over the bound.
set_tests_properties(bench_click_selftest PROPERTIES PASS_REGULAR_EXPRESSION "FAIL [^\n]*over the bound")

# The audio-thread guard is macOS-only (gsdf_use_rtguard). Named *_rt and *_rt_catches: labelled realtime and run
# alone by the rule in tests/CMakeLists.txt.
if(APPLE)
  add_executable(gsdftest_bench_rt "${CMAKE_CURRENT_LIST_DIR}/bench_rt.cpp")
  target_link_libraries(gsdftest_bench_rt PRIVATE gsdf_test_plugins_common)
  gsdf_use_test_host(gsdftest_bench_rt)
  gsdf_use_rtguard(gsdftest_bench_rt)
  add_test(NAME bench_rt COMMAND gsdftest_bench_rt "${_thr}" "${_fix}")
  # One openFile made ON the audio thread inside the armed region: the guard must report it.
  add_test(NAME bench_rt_catches COMMAND gsdftest_bench_rt "${_thr}" "${_fix}" planted)
  set_tests_properties(bench_rt_catches PROPERTIES PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: malloc=[1-9]")
endif()

# The window, driven by the mouse and the keys with no window around it, at its smallest, 100 %, 2.5x and largest
# sizes, GSDF Test's current.gsdf open; writes the screenshots the look check judges (<build>/bench_shot_min.ppm,
# bench_shot_100.ppm, bench_shot_100_hint.ppm with a hint showing, bench_shot_max.ppm).
add_executable(gsdftest_bench_editor "${CMAKE_CURRENT_LIST_DIR}/bench_editor_test.cpp")
target_link_libraries(gsdftest_bench_editor PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_bench_editor)
add_test(NAME bench_editor COMMAND gsdftest_bench_editor "${_fix}"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/tuning/current.gsdf" "${CMAKE_BINARY_DIR}/bench_shot")

# Every command in the map's table reached by the mouse (a right-click menu item, or the block's switch) and doing what
# its key does: the test reads the table itself, so a command added without a menu item fails it.
add_test(NAME bench_commands COMMAND gsdftest_bench_editor "${_fix}"
    "${CMAKE_CURRENT_LIST_DIR}/../../test/tuning/current.gsdf" "${CMAKE_BINARY_DIR}/bench_shot_commands" commands)
