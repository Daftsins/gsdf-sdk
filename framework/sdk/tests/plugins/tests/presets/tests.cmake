# Presets as readable files in the Music folder, exact values back, presets from every version: the real plugin
# source (included by preset_test.cpp) and the shared test host.
add_executable(gsdftest_presets "${CMAKE_CURRENT_LIST_DIR}/preset_test.cpp")
target_link_libraries(gsdftest_presets PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_presets)
add_test(NAME preset_folder COMMAND gsdftest_presets folder)
add_test(NAME preset_text COMMAND gsdftest_presets text)
add_test(NAME preset_groups COMMAND gsdftest_presets groups)
add_test(NAME preset_roundtrip COMMAND gsdftest_presets roundtrip)
add_test(NAME preset_fixtures COMMAND gsdftest_presets fixtures "${PROJECT_SOURCE_DIR}/presets/fixtures")
add_test(NAME preset_edge COMMAND gsdftest_presets edge "${CMAKE_CURRENT_LIST_DIR}/fixtures")
