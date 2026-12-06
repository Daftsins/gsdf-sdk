# Applying a Bench version (the gsdf-sdk skill, "Tuning in the Bench"): GSDF Apply Scratch (plugin.cpp here), written
# from version.gsdf (a format-2 graph: a split, a bypassed gain, a keyed ducker, two branches of different latency
# meeting at out) by those steps, renders exactly like GSDF Bench running version.gsdf (check_null.py, with the key so
# the ducker's key path is heard). Test-only: the scratch plugin is built with the render driver, never as a bundle.
# Picked up by tests/CMakeLists.txt.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(_ap_script "${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tests/checks/check_null.py" ABSOLUTE)
set(_ap_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
set(_ap_version "${CMAKE_CURRENT_LIST_DIR}/version.gsdf")
# gsdftest_render_bench is made in tests/render/tests.cmake.
set(_ap_common --bench-exe $<TARGET_FILE:gsdftest_render_bench> --thresholds "${_ap_thr}" --chain "${_ap_version}"
  --key burst)

add_executable(gsdftest_render_apply "${CMAKE_CURRENT_LIST_DIR}/../render/render_plugin.cpp"
  "${CMAKE_CURRENT_LIST_DIR}/plugin.cpp")
target_link_libraries(gsdftest_render_apply PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_apply)
add_test(NAME null_apply COMMAND Python3::Interpreter "${_ap_script}" ${_ap_common} --name "GSDF Apply Scratch"
  --plugin-exe $<TARGET_FILE:gsdftest_render_apply>)

# The same plugin with its fixed -12 dB tone gain changed to -13 dB in a configure-time copy: the null check must
# catch it. A plugin.cpp without the text fails the configure, so the plant cannot silently stop being planted.
set(_ap_src "${CMAKE_CURRENT_LIST_DIR}/plugin.cpp")
file(READ "${_ap_src}" _ap_text)
set(_ap_from "kToneDb[1] = {-12.0f}")
string(REPLACE "${_ap_from}" "kToneDb[1] = {-13.0f}" _ap_planted "${_ap_text}")
if(_ap_planted STREQUAL _ap_text)
  message(FATAL_ERROR "null_planted_setting: ${_ap_src} has no \"${_ap_from}\" to change")
endif()
set(_ap_planted_src "${CMAKE_BINARY_DIR}/null_planted_setting/plugin.cpp")
# Through configure_file, which rewrites the copy only when it changes: no rebuild on every configure.
file(WRITE "${_ap_planted_src}.in" "${_ap_planted}")
configure_file("${_ap_planted_src}.in" "${_ap_planted_src}" COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ap_src}")
add_executable(gsdftest_render_apply_planted "${CMAKE_CURRENT_LIST_DIR}/../render/render_plugin.cpp"
  "${_ap_planted_src}")
target_link_libraries(gsdftest_render_apply_planted PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_apply_planted)
add_test(NAME null_planted_setting COMMAND Python3::Interpreter "${_ap_script}" ${_ap_common}
  --name "GSDF Apply Scratch" --plugin-exe $<TARGET_FILE:gsdftest_render_apply_planted>)
set_tests_properties(null_planted_setting PROPERTIES PASS_REGULAR_EXPRESSION "FAIL GSDF Apply Scratch .*differs at sample")
