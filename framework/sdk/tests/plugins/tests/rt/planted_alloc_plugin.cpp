// A DELIBERATELY BROKEN plugin: a plain gsdf::Gain whose process() makes an audio-thread allocation. Built
// only into GSDFTestRtPlanted, never as a bundle, to show the audio-thread guard fails on one (REQ-09).
#define GSDF_NUM_PARAMS 1
#include <gsdf/dsp.h>
#include <gsdf/shaping.h>

#include <vector>

struct GsdfDsp {
  gsdf::Gain gain;

  void prepare(const gsdf::ProcessSpec& spec) { gain.prepare(spec); }
  void reset() { gain.reset(); }
  int latencySamples() const { return 0; }
  // +60 dBFS: 48 dB above the hottest legitimate output (0 dBFS through the +12 dB gain); the SDK's guard
  // silences a finite blow-up beyond this (the same limit as test/plugin.cpp).
  float outputLimit() const { return 1000.0f; }
  // Denormals: every SDK entry path (runDsp*) already holds a ScopedNoDenormals.
  void process(gsdf::AudioBlock<float>& io, const float* p) {
    // The planted violation: a heap allocation sized to the block, on the audio thread.
    std::vector<float> planted(io.getNumSamples(), 0.5f);
    static volatile float sink;  // keeps the allocation from being optimised away
    sink = planted[0];
    gain.setGainDecibels(p[0]);
    gain.process(io);
  }
};

#include <gsdf/plugin.h>

// POSITIONAL: a parameter's index is its identity in every saved session.
static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0, nullptr, nullptr, 0, true, false, false, 1.0f, false, false},
};

static const gsdf::PluginDescriptor kDesc = {
    // Never a bundle, so this id is never installed anywhere.
    "com.daftsins.gsdftest.planted", "GSDF Test (planted allocation)", "Daftsins", GSDF_TEST_PLUGINS_VERSION,
    "Test plugin: a gain.",
    "",
    false,  // an effect
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0,  // no factory presets
    "utility",   // the category hosts file it under
};

#include <gsdf/formats.h>  // CLAP, and every format this target is built as
