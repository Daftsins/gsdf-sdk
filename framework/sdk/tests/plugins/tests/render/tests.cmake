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
# The instrument's driver includes its plugin.cpp (GSDF_RENDER_VOICES) so it can also render the voices alone.
add_executable(gsdftest_render_instrument "${CMAKE_CURRENT_LIST_DIR}/render_plugin.cpp")
target_compile_definitions(gsdftest_render_instrument PRIVATE GSDF_RENDER_VOICES)
target_link_libraries(gsdftest_render_instrument PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_instrument)
# GSDF Bench's driver (GSDF_RENDER_BENCH: it includes sdk/tools/bench/plugin.cpp and opens --chain before activate).
add_executable(gsdftest_render_bench "${CMAKE_CURRENT_LIST_DIR}/render_plugin.cpp")
target_compile_definitions(gsdftest_render_bench PRIVATE GSDF_RENDER_BENCH)
target_link_libraries(gsdftest_render_bench PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_render_bench)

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

# GSDF Bench's sound of every format-1 .gsdf in the repo, hashed from the Bench as it was before the block graph
# (3a433fc): the three Bench fixtures, and in format1/ byte-for-byte copies of the files that change to format 2
# (GSDF Test's and the instrument's current.gsdf, the apply test's version.gsdf) plus nested.gsdf, every shape format
# 1 holds. Each with the burst key, so every ducker is heard (bench_hashes_<arch>.json, made once, never regenerated).
set(_rh_bench_fx "${CMAKE_CURRENT_LIST_DIR}/../bench/fixtures")
set(_rh_bench --plugin "bench=$<TARGET_FILE:gsdftest_render_bench>")
foreach(_rh_f test_chain moved with_notes)
  list(APPEND _rh_bench --case "bench/${_rh_f}=--chain '${_rh_bench_fx}/${_rh_f}.gsdf' --key burst")
endforeach()
foreach(_rh_f test_current instrument_current apply_version nested)
  list(APPEND _rh_bench --case "bench/${_rh_f}=--chain '${_rh_bench_fx}/format1/${_rh_f}.gsdf' --key burst")
endforeach()
add_test(NAME render_hashes_bench COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_bench}
  --arch ${_rh_native} --check "${CMAKE_CURRENT_LIST_DIR}/bench_hashes_${_rh_native}.json")
if(GSDF_TEST_X86_64 AND NOT _rh_native STREQUAL "x86_64")
  add_test(NAME render_hashes_bench_x86_64 COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_bench}
    --arch x86_64 --check "${CMAKE_CURRENT_LIST_DIR}/bench_hashes_x86_64.json")
endif()
set(_rh_bench_write_cmds
  COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_bench}
    --arch ${_rh_native} --write-missing "${CMAKE_CURRENT_LIST_DIR}/bench_hashes_${_rh_native}.json")
if(GSDF_TEST_X86_64 AND NOT _rh_native STREQUAL "x86_64")
  list(APPEND _rh_bench_write_cmds
    COMMAND Python3::Interpreter "${_rh_script}" ${_rh_common} ${_rh_bench}
      --arch x86_64 --write-missing "${CMAKE_CURRENT_LIST_DIR}/bench_hashes_x86_64.json")
endif()
add_custom_target(render_hashes_bench_write ${_rh_bench_write_cmds} DEPENDS gsdftest_render_bench VERBATIM)

# The null check: each plugin renders exactly like GSDF Bench running its tuning/current.gsdf, every sample and the
# latency, over rates_hz x block_sizes x {live, offline} (check_null.py). The plugin's own render feeds the Bench:
# GSDF Test its stimulus (with the same key), the instrument the sum of its voices.
get_filename_component(_null_script "${CMAKE_CURRENT_LIST_DIR}/../../../../../../../tests/checks/check_null.py" ABSOLUTE)
set(_null_common --bench-exe $<TARGET_FILE:gsdftest_render_bench> --thresholds "${_rh_thr}")
set(_null_test_chain "${CMAKE_CURRENT_LIST_DIR}/../../test/tuning/current.gsdf")
add_test(NAME null_test COMMAND Python3::Interpreter "${_null_script}" ${_null_common} --name "GSDF Test"
  --plugin-exe $<TARGET_FILE:gsdftest_render_test> --chain "${_null_test_chain}" --key burst)
add_test(NAME null_instrument COMMAND Python3::Interpreter "${_null_script}" ${_null_common}
  --name "GSDF Test Instrument" --plugin-exe $<TARGET_FILE:gsdftest_render_instrument>
  --chain "${CMAKE_CURRENT_LIST_DIR}/../../test_instrument/tuning/current.gsdf" --midi "${_rh_phrase}")
add_test(NAME null_selftest COMMAND Python3::Interpreter "${_null_script}" --self-test)
# GSDF Test against a copy of its current.gsdf whose saturator is a block no Bench has: it must fail by name. The copy
# is made here, at configure time; a current.gsdf without the saturator's type fails the configure.
file(READ "${_null_test_chain}" _null_text)
string(REPLACE "\"block\": \"tanh_saturator\"" "\"block\": \"planted_missing_block\"" _null_planted "${_null_text}")
if(_null_planted STREQUAL _null_text)
  message(FATAL_ERROR "null_planted_block: ${_null_test_chain} has no \"block\": \"tanh_saturator\" to replace")
endif()
set(_null_planted_file "${CMAKE_BINARY_DIR}/null_planted/current.gsdf")
file(WRITE "${_null_planted_file}" "${_null_planted}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_null_test_chain}")
add_test(NAME null_planted_block COMMAND Python3::Interpreter "${_null_script}" ${_null_common} --name "GSDF Test"
  --plugin-exe $<TARGET_FILE:gsdftest_render_test> --chain "${_null_planted_file}" --key burst)
set_tests_properties(null_planted_block PROPERTIES PASS_REGULAR_EXPRESSION "FAIL GSDF Test: .*planted_missing_block")
