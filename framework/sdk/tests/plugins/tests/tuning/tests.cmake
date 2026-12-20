# Tuning controls (<gsdf/tuning.h>, <gsdf/tuning_controls.h>): GSDF Tuning Test (tuning_plugin.cpp) as the tuning build,
# compiled into the test with the in-process CLAP host, against two release builds loaded as .clap files: the release
# itself, and the release with trim_db's constant moved to _const_trim. Picked up by tests/CMakeLists.txt.
set(_tuning_src "${CMAKE_CURRENT_LIST_DIR}/tuning_plugin.cpp")
# The value the const build plays as its constant, and the test moves the tuning build's control to: any value inside
# trim_db's range other than the table's -6 (tuning_plugin.cpp).
set(_const_trim -12)

# Release builds, never tuning builds: gsdf_add_clap with SOURCES is not touched by GSDF_TUNING_CONTROLS.
gsdf_add_clap(GSDFTuningRelease SOURCES "${_tuning_src}")
gsdf_add_clap(GSDFTuningConst SOURCES "${_tuning_src}")
target_compile_definitions(GSDFTuningConst PRIVATE "GSDF_TUNING_TEST_TRIM_DB=${_const_trim}.0f")

# The tuning build, its kept.txt in this build's folder rather than the source tree.
add_executable(gsdf_tuning_test "${CMAKE_CURRENT_LIST_DIR}/tuning_test.cpp" "${_tuning_src}")
target_link_libraries(gsdf_tuning_test PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdf_tuning_test)
gsdf_enable_hosting(gsdf_tuning_test)
_gsdf_tuning_controls_dir(gsdf_tuning_test "${CMAKE_CURRENT_BINARY_DIR}/tuning_kept")
add_dependencies(gsdf_tuning_test GSDFTuningRelease GSDFTuningConst)

# A .clap is a bundle folder on macOS and a file elsewhere; gsdf::host::describeFile takes either.
if(APPLE)
  set(_release "$<TARGET_BUNDLE_DIR:GSDFTuningRelease>")
  set(_const "$<TARGET_BUNDLE_DIR:GSDFTuningConst>")
else()
  set(_release "$<TARGET_FILE:GSDFTuningRelease>")
  set(_const "$<TARGET_FILE:GSDFTuningConst>")
endif()
foreach(_mode params release render kept state)
  add_test(NAME tuning_controls_${_mode} COMMAND gsdf_tuning_test ${_mode} "${_release}" "${_const}" ${_const_trim})
  # One kept.txt for all of them (every mode that moves a control writes it): never two at once.
  set_tests_properties(tuning_controls_${_mode} PROPERTIES RESOURCE_LOCK gsdf_tuning_kept)
endforeach()

# The tuning panel (<gsdf/tuning_panel.h>): the same tuning build, compiled into the test's own file so it reaches the
# instance's page plumbing, its kept.txt in the same folder (so under the same lock).
add_executable(gsdf_tuning_panel_test "${CMAKE_CURRENT_LIST_DIR}/tuning_panel_test.cpp")
target_link_libraries(gsdf_tuning_panel_test PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdf_tuning_panel_test)
gsdf_enable_hosting(gsdf_tuning_panel_test)
_gsdf_tuning_controls_dir(gsdf_tuning_panel_test "${CMAKE_CURRENT_BINARY_DIR}/tuning_kept")
add_dependencies(gsdf_tuning_panel_test GSDFTuningRelease GSDFTuningConst)
foreach(_mode panel move host readouts)
  add_test(NAME tuning_panel_${_mode} COMMAND gsdf_tuning_panel_test ${_mode} "${_release}" "${_const}" ${_const_trim})
  set_tests_properties(tuning_panel_${_mode} PROPERTIES RESOURCE_LOCK gsdf_tuning_kept)
endforeach()
