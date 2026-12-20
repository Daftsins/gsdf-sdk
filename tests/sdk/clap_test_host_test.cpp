// The in-process CLAP test host (<gsdf/testing/clap_test_host.h>). One translation unit: a tiny effect
// (a gain parameter, a latency of 5 samples) built as a CLAP with <gsdf/plugin.h> and <gsdf/formats.h>,
// and the host's own source included below, so the host drives a plugin whose allocator and wrapper it
// shares. Plain main, exit 0 = pass. Run by tests/test_sdk.sh.
#include <cmath>
#include <cstdio>
#include <vector>

#define GSDF_NUM_PARAMS 1
#include <gsdf/dsp.h>

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec&) {}
  // The gain is applied as given, with no smoothing, so the output changes on the exact sample the
  // wrapper hands the DSP the new value.
  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>& io, const float* p) {
    for (size_t c = 0; c < io.getNumChannels(); ++c)
      for (size_t i = 0; i < io.getNumSamples(); ++i) io.getChannelPointer(c)[i] *= (Sample) p[0];
  }
  int latencySamples() const { return 5; }
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "", 0.0f, 2.0f, 1.0f, 0},
};
// automationGranularity 1 asks the wrapper to cut a block where a parameter moves (plugin.h): without it
// a parameter change takes effect for the whole block, and the offset of an event would prove nothing.
static const gsdf::PluginDescriptor kDesc = [] {
  gsdf::PluginDescriptor d{"dev.gsdf.test.host", "Host Test", "Host Vendor", "1.0.0", "", "", false, kParamTable,
                           GSDF_NUM_PARAMS};
  d.automationGranularity = 1;
  return d;
}();

#include <gsdf/formats.h>

#include "../../framework/sdk/tests/host/clap_test_host.cpp"

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

// The header's channel bound is a copy of the wrapper's: they must not drift apart.
static_assert(ClapTestHost::kMaxChannels == gsdf::clapwrap::kMaxAudioChannels, "host channel bound must be the wrapper's");

int main() {
  ClapTestHost host;
  check(host.open(), "open: entry, factory, create, init");
  check(host.activate(48000.0, 1, 512), "activate(48000, 1, 512)");
  check(host.startProcessing(), "startProcessing");
  check(host.latency() == 5, "latency() is the DSP's 5 samples");

  const uint32_t n = 512;
  std::vector<float> inL(n, 1.0f), inR(n, 1.0f), outL(n, 0.0f), outR(n, 0.0f);
  float* in[2] = {inL.data(), inR.data()};
  float* out[2] = {outL.data(), outR.data()};

  const ParamEvent ev{100, 0, 0.5};  // gain 0.5 from sample 100
  check(host.process(in, out, 2, n, &ev, 1), "process with a parameter event at offset 100");
  bool before = true, after = true;
  for (uint32_t i = 0; i < n; ++i) {
    if (i < 100 && std::fabs(outL[i] - 1.0f) > 1e-6f) before = false;
    if (i >= 100 && std::fabs(outL[i] - 0.5f) > 1e-6f) after = false;
  }
  check(before, "samples 0..99 still carry the old gain (unity)");
  check(after, "the event takes effect from sample 100 exactly");
  check(std::fabs(host.paramValue(0) - 0.5) < 1e-9, "paramValue() reads the new gain");

  std::vector<uint8_t> state;
  check(host.saveState(state) && !state.empty(), "saveState");
  const ParamEvent back{0, 0, 1.0};
  check(host.process(in, out, 2, n, &back, 1) && std::fabs(host.paramValue(0) - 1.0) < 1e-9, "gain set back to 1");
  check(host.loadState(state), "loadState");
  check(std::fabs(host.paramValue(0) - 0.5) < 1e-9, "loadState keeps the saved gain");

  host.stopProcessing();
  host.close();
  check(host.plugin() == nullptr, "close leaves no plugin");
  host.close();  // a second close is harmless
  check(true, "a second close is clean");
  std::printf("%s\n", g_failed ? "FAILED" : "PASSED");
  return g_failed ? 1 : 0;
}
