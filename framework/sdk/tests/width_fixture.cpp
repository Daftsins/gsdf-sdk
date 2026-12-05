// SPDX-License-Identifier: Apache-2.0
// GSDF SDK test fixture: an effect that is ONLY one width.
//
// Every example is stereo-capable, so every LV2 test ran two channels, and
// the port wiring had only ever been exercised at width 2. At width 1 the
// right-input slot in connectPort WAS the output port, so a mono-only effect
// never got its output connected and run() returned on its first line; at
// width 4 the wrapper's two-wide pointer arrays were indexed at 2 and 3.
//
// Built at GSDF_FIXTURE_WIDTH channels, minimum and maximum both, so the
// wrapper has no stereo to fall back on. The DSP passes each channel through
// untouched: lv2_host_test --expect-width feeds every input a different level
// and asserts each output carries its OWN input's, which is what proves each
// port reached the right channel.
#define GSDF_NUM_PARAMS 1

#ifndef GSDF_FIXTURE_WIDTH
#define GSDF_FIXTURE_WIDTH 1
#endif

#include <gsdf/dsp.h>

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec&) {}
  void process(gsdf::AudioBlock<float>&, const float*) {}
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"unused", "Unused", "", 0.0f, 1.0f, 0.0f, 0},
};

static const gsdf::PluginDescriptor kDesc = {
#if GSDF_FIXTURE_WIDTH == 1
    "dev.gsdf.test.width1",
    "GSDF Width Fixture (mono)",
#else
    "dev.gsdf.test.width4",
    "GSDF Width Fixture (quad)",
#endif
    "GSDF",
    "1.0.0",
    "A passthrough that is only one width, for the port-wiring tests.",
    "https://github.com/Daftsins/gsdf",
    false, // effect
    kParamTable,
    GSDF_NUM_PARAMS,
    nullptr,
    0,
    "utility",
    nullptr,
    nullptr,
    GSDF_FIXTURE_WIDTH, // minChannels
    GSDF_FIXTURE_WIDTH, // maxChannels: no stereo to fall back on
};

#include <gsdf/clap_wrapper.h>

#if defined(GSDF_BUILD_LV2)
#include <gsdf/lv2_wrapper.h>
#endif
