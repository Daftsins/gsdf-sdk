// SPDX-License-Identifier: Apache-2.0
// GSDF SDK test fixture: a plugin whose interface is a FOLDER (gsdf_add_ui).
//
// Built with gsdf_add_plugin(... UI_DIR tests/data/ui_folder UI_ENTRY
// index.html): no GSDF_UI_HTML at all, so the page itself comes out of the
// folder, and the page proves the rest of it before it moves anything. It
// imports an ES module that imports another, fetches 256 bytes holding every
// byte value and checks them, and draws with WebGL2 and reads the pixel back.
// Only when all of that holds does it set the parameter to 0.777;
// clap_host_test --expect-page-sets 0=0.777 watches for it. A folder that was
// not compiled in, not registered, or not served leaves it at its default.
#define GSDF_NUM_PARAMS 1

#include <gsdf/dsp.h>

// A gain the parameter turns down, so the host's generic checks -- releasing
// the bypass must change the sound -- have something to hear.
struct GsdfDsp {
  gsdf::Smooth gain;
  void prepare(const gsdf::ProcessSpec& spec) {
    gain.setup((float) spec.sampleRate, 10.0f);
    gain.snap(1.0f);
  }
  void process(gsdf::AudioBlock<float>& io, const float* p) {
    for (size_t i = 0; i < io.getNumSamples(); ++i) {
      const float g = gain.next(1.0f - 0.5f * p[0]);
      for (size_t c = 0; c < io.getNumChannels(); ++c) io.getChannelPointer(c)[i] *= g;
    }
  }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"proof", "Proof", "", 0.0f, 1.0f, 0.0f, 0},
};

static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.ui-folder",
    "GSDF UI Folder Probe",
    "GSDF",
    "1.0.0",
    "A page served from a folder compiled into the plugin.",
    "https://github.com/Daftsins/gsdf",
    false,
    kParamTable,
    GSDF_NUM_PARAMS,
    nullptr,
    0,
    "utility",
};

#include <gsdf/formats.h>
