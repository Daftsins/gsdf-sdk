// SPDX-License-Identifier: Apache-2.0
// GSDF Tuning Test: the smallest plugin with a tuning table that opts in to tuning controls. One control of its own
// (Gain) and two rows tuned by ear: a trim added to the gain, and a bend that adds a little x^2. Built three ways by
// tests.cmake: as the release (GSDFTuningRelease.clap), as the release with trim_db's constant moved to another value
// (GSDFTuningConst.clap, GSDF_TUNING_TEST_TRIM_DB), and as the tuning build inside the test (tuning_test.cpp).
#define GSDF_NUM_PARAMS 1

#include <iterator>

#include <gsdf/dsp.h>
#include <gsdf/tuning.h>

// The trim's value as the table ships it; the const build passes another to play that value as the constant.
#ifndef GSDF_TUNING_TEST_TRIM_DB
#define GSDF_TUNING_TEST_TRIM_DB -6.0f
#endif

// What is tuned by ear. Values and ranges: chosen for this test (a trim within a gain's usual reach, a bend of at
// most one x^2 term), nothing measured.
static constexpr gsdf::TuningValue kTuning[] = {
    {"trim_db", GSDF_TUNING_TEST_TRIM_DB, -24.0f, 6.0f, "dB"},
    {"bend", 0.0f, -1.0f, 1.0f, ""},
};
#define GSDF_TUNING_TABLE kTuning  // tuning controls: one host parameter per row in a tuning build

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec& spec) { tuning_.prepare(spec.sampleRate); }

  void process(gsdf::AudioBlock<float>& io, const float* p) {
    tuning_.advance(io.getNumSamples());
    const float gain = gsdf::dbToGain(p[0] + tuning_[0]);
    const float bend = tuning_[1];
    for (size_t c = 0; c < io.getNumChannels(); ++c) {
      float* d = io.getChannelPointer(c);
      for (size_t i = 0; i < io.getNumSamples(); ++i) d[i] = (d[i] + bend * d[i] * d[i]) * gain;
    }
  }

  gsdf::Tuning<std::size(kTuning)> tuning_{kTuning};
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -24.0f, 24.0f, 0.0f, 0},
};

static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.tuning", "GSDF Tuning Test", "GSDF", "1.0.0",
    "Test plugin: a gain with two numbers tuned by ear, shown as controls in a tuning build.",
    "",
    false,  // an effect
    kParamTable, GSDF_NUM_PARAMS,
    nullptr, 0,  // no factory presets
    "utility",
    nullptr, nullptr,
    1, 2,  // mono and stereo
};

#include <gsdf/formats.h>
