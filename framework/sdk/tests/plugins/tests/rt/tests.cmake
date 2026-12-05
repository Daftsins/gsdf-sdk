# The audio-thread guard is macOS-only for now: the SDK's guard interposes with dyld
# (<gsdf/testing/rtguard.h>, gsdf_use_rtguard). The SDK's own `realtime` test (an operator-new counter)
# stays in test/CMakeLists.txt.
if(APPLE)
  # The audit runs the grid read from the one protected source: rates_hz and block_sizes in
  # tests/thresholds.json (string(JSON) exists since CMake 3.19, the minimum here is 3.21).
  file(READ "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" _thr_json)
  foreach(_name rates_hz block_sizes)
    string(JSON _n LENGTH "${_thr_json}" ${_name} value)
    math(EXPR _last "${_n} - 1")
    set(_list_${_name} "")
    foreach(_i RANGE ${_last})
      string(JSON _v GET "${_thr_json}" ${_name} value ${_i})
      list(APPEND _list_${_name} "${_v}")
    endforeach()
    string(REPLACE ";" "," _list_${_name} "${_list_${_name}}")
  endforeach()

  # GSDF Test and GSDF Test Instrument, each under the guard over the whole grid (REQ-09: on both plugins).
  gsdf_add_rt_test(GSDFTestRtGrid SOURCES "${CMAKE_CURRENT_LIST_DIR}/../../test/plugin.cpp")
  target_link_libraries(GSDFTestRtGrid PRIVATE gsdf_test_plugins_common)
  add_test(NAME rtguard COMMAND GSDFTestRtGrid --rates ${_list_rates_hz} --blocks ${_list_block_sizes})

  gsdf_add_rt_test(GSDFTestInstrumentRtGrid SOURCES "${CMAKE_CURRENT_LIST_DIR}/../../test_instrument/plugin.cpp")
  target_link_libraries(GSDFTestInstrumentRtGrid PRIVATE gsdf_test_plugins_common)
  add_test(NAME rtguard_instrument COMMAND GSDFTestInstrumentRtGrid --rates ${_list_rates_hz} --blocks ${_list_block_sizes})

  # The guard shown failing once, against a deliberate allocation. Never a bundle.
  gsdf_add_rt_test(GSDFTestRtPlanted SOURCES "${CMAKE_CURRENT_LIST_DIR}/planted_alloc_plugin.cpp")
  target_link_libraries(GSDFTestRtPlanted PRIVATE gsdf_test_plugins_common)
  add_test(NAME rtguard_catches_planted_alloc
    COMMAND GSDFTestRtPlanted --rates ${_list_rates_hz} --blocks ${_list_block_sizes})
  set_tests_properties(rtguard_catches_planted_alloc PROPERTIES
    PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: malloc=[1-9]")

  # The sample file hand-over under the guard: 50 loads from the main thread while an audio thread plays, 9 rate x
  # block runs, every load heard. Never a bundle.
  add_executable(gsdftest_sampler_file_rt "${CMAKE_CURRENT_LIST_DIR}/sampler_file_rt.cpp")
  target_link_libraries(gsdftest_sampler_file_rt PRIVATE gsdf_test_plugins_common)
  gsdf_use_rtguard(gsdftest_sampler_file_rt)
  add_test(NAME sampler_file_rt COMMAND gsdftest_sampler_file_rt "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
  # The same harness with a bank deleted on the audio thread: the guard must report it (rule 8).
  add_test(NAME sampler_file_rt_catches COMMAND gsdftest_sampler_file_rt "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json" planted)
  set_tests_properties(sampler_file_rt_catches PROPERTIES PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: malloc=[0-9]+ free=[1-9]")
endif()
