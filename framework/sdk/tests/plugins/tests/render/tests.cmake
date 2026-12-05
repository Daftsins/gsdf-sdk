# Output safety: the real plugin source and the shared test host, in one executable.
add_executable(gsdftest_sanitize
  "${CMAKE_CURRENT_LIST_DIR}/sanitize.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../../test/plugin.cpp")
target_link_libraries(gsdftest_sanitize PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_sanitize)
add_test(NAME sanitize COMMAND gsdftest_sanitize "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")

# Prove it where it ships: the x86_64 slice runs under Rosetta where the machine has it.
if(GSDF_TEST_X86_64)
  add_test(NAME sanitize_x86_64
    COMMAND /usr/bin/arch -x86_64 $<TARGET_FILE:gsdftest_sanitize> "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
endif()
