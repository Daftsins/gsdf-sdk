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

# Render hashes: both plugins rendered through the real CLAP wrapper over rates_hz x block_sizes x {live, offline},
# every render's sha256 and latency checked against a reference made once from the plugins BEFORE a change
# (hashes_<arch>.json, never regenerated: check_render_hashes.py --write-missing refuses a file that exists).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(_rh_script "${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tests/checks/check_render_hashes.py" ABSOLUTE)
set(_rh_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
set(_rh_phrase "${CMAKE_CURRENT_LIST_DIR}/../instrument/fixtures/test_phrase.mid")

add_executable(gsdftest_render_test "${CMAKE_CURRENT_LIST_DIR}/render_plugin.cpp" "${CMAKE_CURRENT_LIST_DIR}/../../test/plugin.cpp")
target_link_libraries(gsdftest_render_test PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_test)
add_executable(gsdftest_render_instrument "${CMAKE_CURRENT_LIST_DIR}/render_plugin.cpp" "${CMAKE_CURRENT_LIST_DIR}/../../test_instrument/plugin.cpp")
target_link_libraries(gsdftest_render_instrument PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_instrument)

# 1 s holds the key's first two bursts (first at 0.1 s, period 0.5 s: duck_burst.h).
set(_rh_common --thresholds "${_rh_thr}" --seconds 1)
# GSDF Test (rows: 0 gain dB, 1 mix %, 2 drive x, 3 duck %). `moved`: Gain -12, the Mix midpoint, mid-range drive, a
# duck deep enough to show.
set(_rh_test --plugin "test=$<TARGET_FILE:gsdftest_render_test>"
  --case "test/defaults=--key burst"
  --case "test/moved=--key burst --param 0=-12 --param 1=50 --param 2=10 --param 3=60")
# GSDF Test Instrument (rows: 0 gain dB, 1 blend %, 4 cutoff Hz), both on the test phrase.
set(_rh_instrument --plugin "instrument=$<TARGET_FILE:gsdftest_render_instrument>"
  --case "instrument/defaults=--midi '${_rh_phrase}'"
  --case "instrument/moved=--midi '${_rh_phrase}' --param 0=-6 --param 1=50 --param 4=1000")

# The native slice is arm64 on Apple silicon, x86_64 on an Intel Mac.
set(_rh_native ${CMAKE_HOST_SYSTEM_PROCESSOR})
add_test(NAME render_hashes_test COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_test}
  --arch ${_rh_native} --check "${CMAKE_CURRENT_LIST_DIR}/hashes_${_rh_native}.json")
add_test(NAME render_hashes_instrument COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_instrument}
  --arch ${_rh_native} --check "${CMAKE_CURRENT_LIST_DIR}/hashes_${_rh_native}.json")
if(GSDF_TEST_X86_64 AND NOT _rh_native STREQUAL "x86_64")
  add_test(NAME render_hashes_test_x86_64 COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_test}
    --arch x86_64 --check "${CMAKE_CURRENT_LIST_DIR}/hashes_x86_64.json")
  add_test(NAME render_hashes_instrument_x86_64 COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_instrument}
    --arch x86_64 --check "${CMAKE_CURRENT_LIST_DIR}/hashes_x86_64.json")
endif()
add_test(NAME render_hashes_selftest COMMAND Python3::Interpreter "${_rh_script}" --self-test)

# Not built by default: writes a missing reference (and refuses an existing one), from the same cases as the checks.
set(_rh_write_cmds
  COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_test} ${_rh_instrument}
    --arch ${_rh_native} --write-missing "${CMAKE_CURRENT_LIST_DIR}/hashes_${_rh_native}.json")
if(GSDF_TEST_X86_64 AND NOT _rh_native STREQUAL "x86_64")
  list(APPEND _rh_write_cmds
    COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_test} ${_rh_instrument}
      --arch x86_64 --write-missing "${CMAKE_CURRENT_LIST_DIR}/hashes_x86_64.json")
endif()
add_custom_target(render_hashes_write ${_rh_write_cmds}
  DEPENDS gsdftest_render_test gsdftest_render_instrument VERBATIM)
