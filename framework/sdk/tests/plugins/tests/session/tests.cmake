# Sessions that always reopen: the real plugin source (included by session_test.cpp) and the shared test host.
add_executable(gsdftest_session "${CMAKE_CURRENT_LIST_DIR}/session_test.cpp")
target_link_libraries(gsdftest_session PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_session)
add_test(NAME session_roundtrip COMMAND gsdftest_session roundtrip)
add_test(NAME session_fixtures COMMAND gsdftest_session fixtures "${PROJECT_SOURCE_DIR}/session/fixtures")
add_test(NAME session_param_lock COMMAND gsdftest_session lock "${PROJECT_SOURCE_DIR}/session/params.lock.json")
add_test(NAME session_lock_selftest COMMAND gsdftest_session lock-selftest "${PROJECT_SOURCE_DIR}/session/params.lock.json")
