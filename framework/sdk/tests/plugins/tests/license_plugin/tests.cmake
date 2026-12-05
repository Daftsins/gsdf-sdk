# The licensing slot inside the real plugin, with a slot that blocks. The test registers its slot in its own
# translation unit and includes the plugin source there.
add_executable(gsdftest_license_plugin "${CMAKE_CURRENT_LIST_DIR}/license_plugin_test.cpp")
target_link_libraries(gsdftest_license_plugin PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_license_plugin)
add_test(NAME plugin_license COMMAND gsdftest_license_plugin "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
