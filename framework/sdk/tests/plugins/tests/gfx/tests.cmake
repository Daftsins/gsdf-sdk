# The SDK's component tree under a zoom, the wheel's axes and the pinch, and the zoomable canvas (plan 03-03).
# Each a plain executable driving components through a MouseRouter with no window around them, as
# bench_editor_test does. Picked up by tests/CMakeLists.txt.
add_executable(gsdftest_gfx_zoom "${CMAKE_CURRENT_LIST_DIR}/zoom_test.cpp")
target_link_libraries(gsdftest_gfx_zoom PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_gfx_zoom)  # the CLAP wrapper's sizes, through the test host
add_test(NAME gfx_zoom COMMAND gsdftest_gfx_zoom)

add_executable(gsdftest_gfx_scroll "${CMAKE_CURRENT_LIST_DIR}/scroll_test.cpp")
target_link_libraries(gsdftest_gfx_scroll PRIVATE gsdf_test_plugins_common)
add_test(NAME gfx_scroll COMMAND gsdftest_gfx_scroll)

add_executable(gsdftest_gfx_canvas "${CMAKE_CURRENT_LIST_DIR}/canvas_test.cpp")
target_link_libraries(gsdftest_gfx_canvas PRIVATE gsdf_test_plugins_common)
add_test(NAME gfx_canvas COMMAND gsdftest_gfx_canvas)
