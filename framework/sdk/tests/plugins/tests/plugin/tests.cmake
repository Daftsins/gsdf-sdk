# GSDF Test through the real CLAP wrapper: latency, blend, offline, layouts, sidechain, licence-free, and the
# two-block form. The real plugin source and the shared test host in one executable. The licence test with a
# blocking slot is tests/license_plugin. Picked up by tests/CMakeLists.txt.
set(_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
set(_plugin_src "${CMAKE_CURRENT_LIST_DIR}/../../test/plugin.cpp")

add_executable(gsdftest_plugin_test ${CMAKE_CURRENT_LIST_DIR}/plugin_test.cpp "${_plugin_src}")
target_link_libraries(gsdftest_plugin_test PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_plugin_test)

# The two-block process(io, key, params), called directly on the plugin's glue.
add_executable(gsdftest_plugin_two_block_test ${CMAKE_CURRENT_LIST_DIR}/two_block_test.cpp)
target_link_libraries(gsdftest_plugin_two_block_test PRIVATE gsdf_test_plugins_common)
add_test(NAME plugin_two_block COMMAND gsdftest_plugin_two_block_test "${_thr}")

# The x86_64 slice ships too; it runs under Rosetta where the machine has it.
set(_rosetta_plugin ${GSDF_TEST_X86_64})

foreach(_mode latency blend offline layouts sidechain sidechain_unplugged license-free)
  string(REPLACE "-" "_" _tn ${_mode})
  add_test(NAME plugin_${_tn} COMMAND gsdftest_plugin_test ${_mode} "${_thr}")
  if(_rosetta_plugin)
    add_test(NAME plugin_${_tn}_x86_64
      COMMAND /usr/bin/arch -x86_64 $<TARGET_FILE:gsdftest_plugin_test> ${_mode} "${_thr}")
  endif()
endforeach()
if(_rosetta_plugin)
  add_test(NAME plugin_two_block_x86_64 COMMAND /usr/bin/arch -x86_64 $<TARGET_FILE:gsdftest_plugin_two_block_test> "${_thr}")
endif()
