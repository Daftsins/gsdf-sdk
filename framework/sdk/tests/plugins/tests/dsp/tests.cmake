# Behaviour tests of the SDK DSP classes the test plugins play: gsdf::Gain, SidechainDucker,
# OversampledTanhSaturator, SawLadderSynth, PolySampler, and the note-voice parts they share.
set(_thr "${CMAKE_CURRENT_LIST_DIR}/../thresholds.json")

# gain_test judges one fixed block and needs no thresholds file; the others take it as their argument.
add_executable(gsdftest_dsp_gain ${CMAKE_CURRENT_LIST_DIR}/gain_test.cpp)
target_link_libraries(gsdftest_dsp_gain PRIVATE gsdf_test_plugins_common)
add_test(NAME dsp_gain COMMAND gsdftest_dsp_gain)

foreach(_t fader tanh_saturator ducker saw_ladder_synth poly_sampler note_voices)
  add_executable(gsdftest_dsp_${_t} ${CMAKE_CURRENT_LIST_DIR}/${_t}_test.cpp)
  target_link_libraries(gsdftest_dsp_${_t} PRIVATE gsdf_test_plugins_common)
  add_test(NAME dsp_${_t} COMMAND gsdftest_dsp_${_t} "${_thr}")
endforeach()
