# Clean-render matrix: the real plugin source and the shared test host, in one executable.
add_executable(gsdftest_render_matrix
  "${CMAKE_CURRENT_LIST_DIR}/render_matrix.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/../../test/plugin.cpp")
target_link_libraries(gsdftest_render_matrix PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_matrix)
add_test(NAME render_matrix COMMAND gsdftest_render_matrix "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")

# Prove it where it ships: the x86_64 slice runs under Rosetta where the machine has it.
if(GSDF_TEST_X86_64)
  add_test(NAME render_matrix_x86_64
    COMMAND /usr/bin/arch -x86_64 $<TARGET_FILE:gsdftest_render_matrix> "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
endif()
