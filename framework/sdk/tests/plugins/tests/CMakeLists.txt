# The x86_64 slice is tested (under Rosetta) only when this build makes it: CMAKE_OSX_ARCHITECTURES
# holds x86_64 (the universal build, REQ-08) and the machine can run it. A native-only build
# has no x86_64 slice, so it registers no *_x86_64 test. One place for every test area.
set(GSDF_TEST_X86_64 FALSE)
if(APPLE AND "x86_64" IN_LIST CMAKE_OSX_ARCHITECTURES)
  execute_process(COMMAND /usr/bin/arch -x86_64 /usr/bin/true RESULT_VARIABLE _rosetta OUTPUT_QUIET ERROR_QUIET)
  if(_rosetta EQUAL 0)
    set(GSDF_TEST_X86_64 TRUE)
  else()
    message(STATUS "Rosetta not present, the x86_64 slice is not tested on this machine")
  endif()
endif()

# A test area is tests/<area>/tests.cmake; picked up here without editing this file.
file(GLOB _areas CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*/tests.cmake")
list(SORT _areas)
foreach(_area IN LISTS _areas)
  include("${_area}")
endforeach()

# Tests that drive a real audio thread (named *_rt, *_rt_catches, *_rt_x86_64...) are labelled
# "realtime" and run alone: under ctest -j a starved audio thread fails them.
get_property(_all_tests DIRECTORY PROPERTY TESTS)
foreach(_t IN LISTS _all_tests)
  if(_t MATCHES "_rt(_|$)")
    set_tests_properties(${_t} PROPERTIES LABELS realtime RUN_SERIAL TRUE)
  endif()
endforeach()

# A time limit on every test the areas registered, rt tests included, from the measured durations; the rule is
# written in that file (gsdf_test_timeouts). A new test: tests/checks/measure_test_durations.py --only-missing.
gsdf_test_timeouts(DURATIONS "${CMAKE_CURRENT_SOURCE_DIR}/../test_durations.json")
