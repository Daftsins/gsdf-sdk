# Licensing slot tests. Each mode is its own process: the cache is one per process.
add_executable(gsdftest_license ${CMAKE_CURRENT_LIST_DIR}/license_test.cpp)
target_link_libraries(gsdftest_license PRIVATE gsdf_test_plugins_common)
foreach(_m free never_blocks once answers registered)
  add_test(NAME license_${_m} COMMAND gsdftest_license ${_m})
  set_tests_properties(license_${_m} PROPERTIES TIMEOUT 60)
endforeach()

# The audio hook under the allocation guard (macOS only: gsdf_use_rtguard).
if(APPLE)
  add_executable(gsdftest_license_hook ${CMAKE_CURRENT_LIST_DIR}/license_test.cpp)
  target_compile_definitions(gsdftest_license_hook PRIVATE GSDF_TEST_HAVE_RTGUARD)
  target_link_libraries(gsdftest_license_hook PRIVATE gsdf_test_plugins_common)
  gsdf_use_rtguard(gsdftest_license_hook)
  add_test(NAME license_hook_rt COMMAND gsdftest_license_hook hook_rt)
  # The guard shown failing once on this very path: a hook that allocates must be caught.
  add_test(NAME license_hook_rt_catches_alloc COMMAND gsdftest_license_hook hook_rt_planted)
  set_tests_properties(license_hook_rt license_hook_rt_catches_alloc PROPERTIES TIMEOUT 60)
  set_tests_properties(license_hook_rt_catches_alloc PROPERTIES PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: malloc=[1-9]")
endif()
