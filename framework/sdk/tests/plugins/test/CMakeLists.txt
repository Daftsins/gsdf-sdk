# "GSDF Test": a dry/wet saturator with a sidechain ducker, one plugin.cpp that calls the SDK's DSP.
# The project one level up has already added the SDK.

# The same source as an app with its own window and audio, and an offline self-check that needs
# neither: `GSDFTestApp --verify`.
# The bundle ids below, here and further down, are frozen saved identity: never changed once shipped.
gsdf_add_standalone(GSDFTestApp SOURCES plugin.cpp
  NAME "GSDF Test"  BUNDLE_ID com.daftsins.gsdfcoretest  VERSION ${PROJECT_VERSION})

# CLAP, VST3 and AU. The AU codes are how macOS registers it; ids and codes are frozen saved identity
# (sessions and presets carry them): never changed once shipped.
gsdf_add_plugin(GSDFTest SOURCES plugin.cpp
  CLAP GSDFTest
  VST3 GSDFTestVST3
  AU   GSDFTestAU
  AU_TYPE aufx  AU_SUBTYPE "G00i"
  AU_MANUFACTURER "Daft"  AU_VENDOR "Daftsins"
  AU_NAME "GSDF Test"  AU_BUNDLE_ID com.daftsins.gsdfcoretest
  VERSION ${PROJECT_VERSION})

# The SDK defaults the CLAP and VST3 bundle ids to its own vendor prefix; these are ours (frozen saved identity).
if(APPLE)
  set_target_properties(GSDFTest PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.daftsins.gsdfcoretest.clap)
  set_target_properties(GSDFTestVST3 PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.daftsins.gsdfcoretest.vst3)
  set_target_properties(GSDFTestApp PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER com.daftsins.gsdfcoretest.app)
endif()

add_test(NAME verify COMMAND GSDFTestApp --verify)
# The real-time audit (every allocation on the audio thread, across rates and block sizes) compiles the
# plugin's own source, so it needs the SDK's test sources.
gsdf_add_rt_test(GSDFTestRt SOURCES plugin.cpp)
add_test(NAME realtime COMMAND GSDFTestRt)

# A time limit from the measured durations, the rule written in that file (gsdf_test_timeouts).
gsdf_test_timeouts(DURATIONS "${CMAKE_CURRENT_SOURCE_DIR}/../test_durations.json")
