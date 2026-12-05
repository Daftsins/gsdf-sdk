# The test instrument: a fixed MIDI phrase played through the real CLAP wrapper, bend and mod wheel at their
# sample, a sample file reaching the sampler, and the audio-thread guard over all of it.
set(_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")
set(_phrase "${CMAKE_CURRENT_LIST_DIR}/fixtures/test_phrase.mid")

# Writes tests/instrument/fixtures/test_phrase.mid. Run once by hand; never part of the build or a test.
add_executable(make_test_midi EXCLUDE_FROM_ALL "${CMAKE_CURRENT_LIST_DIR}/../../tools/make_test_midi.cpp")
target_link_libraries(make_test_midi PRIVATE gsdf_sdk)
set_target_properties(make_test_midi PROPERTIES OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# The x86_64 slice ships too; it runs under Rosetta where the machine has it.
set(_rosetta_instrument ${GSDF_TEST_X86_64})

set(_src "${CMAKE_CURRENT_LIST_DIR}/instrument_test.cpp")

# The plugin's source with its CLAP entry, played through the real wrapper.
add_executable(gsdftest_instrument_test "${_src}")
target_link_libraries(gsdftest_instrument_test PRIVATE gsdf_test_plugins_common)
gsdf_use_test_host(gsdftest_instrument_test)

# GSDF_TEST_DSP_ONLY: the plugin's GsdfDsp driven directly, no formats header (the SDK sampler example's pattern).
add_executable(gsdftest_instrument_dsp_test "${_src}")
target_compile_definitions(gsdftest_instrument_dsp_test PRIVATE GSDF_TEST_DSP_ONLY)
target_link_libraries(gsdftest_instrument_dsp_test PRIVATE gsdf_test_plugins_common)

macro(_instrument_ctest name exe)
  add_test(NAME ${name} COMMAND ${exe} ${ARGN})
  if(_rosetta_instrument)
    add_test(NAME ${name}_x86_64 COMMAND /usr/bin/arch -x86_64 $<TARGET_FILE:${exe}> ${ARGN})
  endif()
endmacro()
_instrument_ctest(instrument_render gsdftest_instrument_test render "${_thr}" "${_phrase}")
_instrument_ctest(instrument_bend_wheel gsdftest_instrument_dsp_test bend_wheel "${_thr}")
_instrument_ctest(instrument_file gsdftest_instrument_dsp_test file "${_thr}")

# Not a ctest: the phrase as WAVs to listen to (build/tests/listen), made when the test binary changes.
set(_listen_dir "${CMAKE_BINARY_DIR}/tests/listen")
set(_listen_wavs)
foreach(_r 44100 48000 96000)
  foreach(_b 0 100)
    list(APPEND _listen_wavs "${_listen_dir}/instrument_${_r}_${_b}.wav")
  endforeach()
endforeach()
add_custom_command(OUTPUT ${_listen_wavs}
  COMMAND gsdftest_instrument_test listen "${_thr}" "${_phrase}" "${_listen_dir}"
  DEPENDS gsdftest_instrument_test "${_phrase}"
  COMMENT "Rendering the instrument phrase to ${_listen_dir}"
  VERBATIM)
add_custom_target(instrument_listen ALL DEPENDS ${_listen_wavs})

# The audio-thread guard (macOS): the instrument under it, then the sample hand-over under it.
if(APPLE)
  add_executable(gsdftest_instrument_rt "${_src}")
  target_compile_definitions(gsdftest_instrument_rt PRIVATE INSTRUMENT_TEST_RT)
  target_link_libraries(gsdftest_instrument_rt PRIVATE gsdf_test_plugins_common)
  gsdf_use_test_host(gsdftest_instrument_rt)
  gsdf_use_rtguard(gsdftest_instrument_rt)
  add_test(NAME instrument_rt COMMAND gsdftest_instrument_rt rt "${_thr}" "${_phrase}")
  # Rule 8: the same harness with an object freed on the audio thread must report it.
  add_test(NAME instrument_rt_catches COMMAND gsdftest_instrument_rt rt "${_thr}" "${_phrase}" planted)
  set_tests_properties(instrument_rt_catches PROPERTIES PASS_REGULAR_EXPRESSION "RTGUARD VIOLATION: malloc=[0-9]+ free=[1-9]")
endif()
