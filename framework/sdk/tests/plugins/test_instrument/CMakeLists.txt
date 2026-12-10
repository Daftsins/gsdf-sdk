# "GSDF Test Instrument": a synth and a sampler layered, one plugin.cpp that calls the SDK's DSP.
# The project one level up has already added the SDK.

# The same source as an app with its own window and audio, and an offline self-check that needs
# neither: `GSDFTestInstrumentApp --verify`.
# The bundle ids below, here and further down, are frozen saved identity: never changed once shipped.
gsdf_add_standalone(GSDFTestInstrumentApp SOURCES plugin.cpp
  NAME "GSDF Test Instrument"  BUNDLE_ID com.daftsins.gsdfcoretestinstrument  VERSION ${PROJECT_VERSION})

# CLAP, VST3 and AU. The AU codes are how macOS registers it; ids and codes are frozen saved identity
# (sessions and presets carry them): never changed once shipped.
gsdf_add_plugin(GSDFTestInstrument SOURCES plugin.cpp
  CLAP GSDFTestInstrument
  VST3 GSDFTestInstrumentVST3
  AU   GSDFTestInstrumentAU
  AU_TYPE aumu  AU_SUBTYPE "G00s"
  AU_MANUFACTURER "Daft"  AU_VENDOR "Daftsins"
  AU_NAME "GSDF Test Instrument"  AU_BUNDLE_ID com.daftsins.gsdfcoretestinstrument
  VERSION ${PROJECT_VERSION})

# The SDK defaults the CLAP and VST3 bundle ids to its own vendor prefix; these are ours (frozen saved identity).
if(APPLE)
  set_target_properties(GSDFTestInstrument PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.daftsins.gsdfcoretestinstrument.clap)
  set_target_properties(GSDFTestInstrumentVST3 PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.daftsins.gsdfcoretestinstrument.vst3)
  set_target_properties(GSDFTestInstrumentApp PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.daftsins.gsdfcoretestinstrument.app)
endif()

add_test(NAME verify_instrument COMMAND GSDFTestInstrumentApp --verify)
# The real-time audit (every allocation on the audio thread, across rates and block sizes) compiles the
# plugin's own source, so it needs the SDK's test sources.
gsdf_add_rt_test(GSDFTestInstrumentRt SOURCES plugin.cpp)
add_test(NAME realtime_instrument COMMAND GSDFTestInstrumentRt)

# A time limit from the measured durations, the rule written in that file (gsdf_test_timeouts).
gsdf_test_timeouts(DURATIONS "${CMAKE_CURRENT_SOURCE_DIR}/../test_durations.json")
